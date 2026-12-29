/* workers.c: see workers.h. Part of vcol.c, which includes it behind the last module that a task calls (utils/partitions). usage.c: what is free on this computer.
 *
 * One lock for everything here. It is held for some hundred nanoseconds, never while a function of a task runs; a task is a read or a write of a file, not one number. */
#include "workers.h"
#include "usage.c"

enum { WK_THREADS = 256, WK_DEEP = 8, WK_LINES = 1024, WK_SIGNS = 8, WK_LEVELS = 16, WK_ORDINARY = 8 /* the level of priority 0 */ };
enum { WK_REST_S = 10 };                                             /* an idle thread ends after so many seconds */
enum { WK_LOOK_MS = 250 };
enum { WQ_WORK, WQ_WAITS, WQ_CARD, WQ_FIRST, WQ_N };
enum { WS_LINE, WS_READY, WS_RUNS, WS_PARKED, WS_DONE };

typedef struct { WkTask *first, *last; uint32_t n; } WkList;
typedef struct { WkList level[WK_LEVELS], stack; uint32_t n, turn; } WkHold;      /* the ready ones of one kind. Queues by priority; the stack has its newest in front */
typedef struct WkLine { char *file; const void *handle; struct WkLine *next; WkTask *has; WkList wait; uint32_t users; } WkLine;
struct WkTask {
    WkFn fn; void *ctx, *tag; void (*done)(void *, int64_t, const char *);
    WkTask *next, *prev; WkList *in;                                 /* the one list it is in: of its line, ready, of those who wait for something, or done in its group */
    WkTask *anext, *aprev;                                           /* all that are not done */
    WkTask *under;                                                   /* the task that waits on the same thread, while this one runs */
    WkLine *line; WkGroup *group; const Vdb *db;
    uint64_t seq, gen, change;                                       /* change: change_here of who started it */
    double due; int64_t at;                                          /* at: its place among the times, -1: none */
    int64_t rc; char *err;
    pthread_cond_t *cv;                                              /* it sleeps here */
    WkList parked; uint32_t sleepers;                                /* who waits for this task */
    int state, cls, begun, woke, slept, let, refs;                   /* let: threads that its caller may use */
    int held, order, level, back, nap;                               /* held: in a WkHold. nap: it sleeps, and wakes up by the clock */
    void (*over)(void *ctx);                                         /* frees ctx, or NULL */
    uint64_t bytes;
    volatile int stop;
};
struct WkGroup { WkList over, parked; uint32_t open, sleepers; uint64_t failed, gen; };
struct WkChan { uint32_t size, cap, n, head, sleepers; int closed; WkList readers, writers; uint8_t *buf; };

static struct {
    pthread_mutex_t lock; pthread_cond_t work, over, sign[WK_SIGNS];
    WkHold q[WQ_N]; int run[WQ_N], cap[WQ_N];
    uint32_t turn;
    int64_t looked; int looking, cards;                              /* usage.c: when (ms), somebody is at it, a task has asked for a card */
    uint32_t most_work, most_wait; uint64_t most_bytes, may, bytes;  /* wk_limits; how much may be held, and is */
    int64_t stood; uint32_t stood_turn; int extra;                   /* since when no task has begun though some wait; how many more may run therefore */
    struct { int n, step; double from, rate; uint64_t done, last; int use, quiet, blind; } card;      /* wk_card_try; what was read, and whether it can be believed */
    uint64_t calm; double weighed; int tight;                        /* wk_tight */
    int64_t end_ms; uint64_t back;                                   /* back: how many live tasks have WK_BACK */
    int n, idle, calls, coming, ending;                              /* threads; sleeping and not called; called and not awake; called or started, and not at work yet */
    pthread_t t[WK_THREADS]; uint8_t slot[WK_THREADS];               /* 0: free, 1: runs, 2: it has ended, and nobody joined it */
    WkTask *all; uint64_t live, seq, gen, done, failed;
    WkTask **due; uint32_t ndue, cdue;                               /* a heap: the first one is the next */
    WkLine *line[WK_LINES]; uint32_t nline;
} wk = {.lock = PTHREAD_MUTEX_INITIALIZER, .work = PTHREAD_COND_INITIALIZER, .over = PTHREAD_COND_INITIALIZER,
    .sign = {PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER,
        PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER}, .gen = 1, .end_ms = -1, .card = {.n = 2, .step = 1, .use = -1}};
static V9_THREAD_LOCAL WkTask *wk_me;                                /* the task that runs on this thread */
static V9_THREAD_LOCAL int wk_deep;                                  /* how many are under it */

#define WK_LOCK() VCOL_LOCK(&wk.lock, "workers")
#define WK_UNLOCK() VCOL_UNLOCK(&wk.lock)

/* ================================================================ lists, times, lines. The lock is held in all that follows, down to section 1 */

static void wk_put(WkList *l, WkTask *t) {
    t->in = l; t->next = NULL; t->prev = l->last;
    if (l->last) l->last->next = t; else l->first = t;
    l->last = t; l->n++;
}
static void wk_put_seq(WkList *l, WkTask *t) {                       /* who came first stands first, also one that had to wait for its line */
    WkTask *b = l->first;
    if (!l->last || l->last->seq < t->seq) { wk_put(l, t); return; }
    while (b->seq < t->seq) b = b->next;
    t->in = l; t->next = b; t->prev = b->prev;
    if (b->prev) b->prev->next = t; else l->first = t;
    b->prev = t; l->n++;
}
static void wk_cut(WkTask *t) {
    WkList *l = t->in;
    if (!l) return;
    if (t->prev) t->prev->next = t->next; else l->first = t->next;
    if (t->next) t->next->prev = t->prev; else l->last = t->prev;
    l->n--; t->in = NULL; t->next = t->prev = NULL;
    if (t->held) { t->held = 0; wk.q[t->cls].n--; }
}
static void wk_hold(WkTask *t) {
    WkHold *h = &wk.q[t->cls];
    if (t->order == WK_STACK) {
        WkList *l = &h->stack;
        t->in = l; t->prev = NULL; t->next = l->first;
        if (l->first) l->first->prev = t; else l->last = t;
        l->first = t; l->n++;
    } else wk_put_seq(&h->level[t->level], t);
    t->held = 1; h->n++;
}
static WkTask *wk_next(const WkHold *h) {                            /* the one that is next, still in its list */
    if (!h->n) return NULL;
    if (h->turn % 8 == 7) {                                          /* who waits longest. The first of every queue, the last of the stack */
        WkTask *old = h->stack.last;
        for (int k = 0; k < WK_LEVELS; k++) if (h->level[k].first && (!old || h->level[k].first->seq < old->seq)) old = h->level[k].first;
        return old;
    }
    for (int k = WK_LEVELS; k-- > WK_ORDINARY + 1;) if (h->level[k].first) return h->level[k].first;
    WkTask *a = h->level[WK_ORDINARY].first, *b = h->stack.first;
    if (a || b) return !b || (a && h->turn % 2 == 0) ? a : b;
    for (int k = WK_ORDINARY; k-- > 0;) if (h->level[k].first) return h->level[k].first;
    return NULL;
}
static void wk_due_set(uint32_t k, WkTask *t) { wk.due[k] = t; t->at = k; }
static void wk_due_move(uint32_t k, WkTask *t) {                     /* t belongs somewhere on the way through place k */
    while (k && wk.due[(k - 1) / 2]->due > t->due) { wk_due_set(k, wk.due[(k - 1) / 2]); k = (k - 1) / 2; }
    for (uint32_t c; (c = 2 * k + 1) < wk.ndue; k = c) {
        if (c + 1 < wk.ndue && wk.due[c + 1]->due < wk.due[c]->due) c++;
        if (wk.due[c]->due >= t->due) break;
        wk_due_set(k, wk.due[c]);
    }
    wk_due_set(k, t);
}
static void wk_due_cut(WkTask *t) {
    if (t->at < 0) return;
    const uint32_t k = (uint32_t)t->at;
    WkTask *last = wk.due[--wk.ndue];
    t->at = -1;
    if (last != t) wk_due_move(k, last);
}
static int wk_due_put(WkTask *t, double due) {
    if (wk.ndue == wk.cdue) {
        const uint32_t c = wk.cdue ? 2 * wk.cdue : 64;
        WkTask **p = (WkTask **)realloc(wk.due, c * sizeof *p);
        if (!p) return -1;
        wk.due = p; wk.cdue = c;
    }
    t->due = due;
    wk_due_move(wk.ndue++, t);
    pthread_cond_signal(&wk.work);                                   /* one idle thread looks at the clock again */
    return 0;
}
static pthread_cond_t *wk_sign(const void *of) { return &wk.sign[((uintptr_t)of >> 6) % WK_SIGNS]; }

static uint32_t wk_line_hash(const char *file, const void *handle) {
    uint64_t h = 14695981039346656037ull;
    if (file) for (const char *p = file; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    else h = (h ^ (uint64_t)(uintptr_t)handle >> 4) * 1099511628211ull;
    return (uint32_t)((h ^ h >> 32) % WK_LINES);
}
static WkLine *wk_line_of(const char *file, const void *handle, WkLine **own) {      /* own: memory for a new one; NULL afterwards when it was taken */
    WkLine **at = &wk.line[wk_line_hash(file, handle)], *l = *at;
    while (l && (file ? !l->file || strcmp(l->file, file) : l->handle != handle)) l = l->next;
    if (!l) { l = *own; *own = NULL; l->next = *at; *at = l; wk.nline++; }
    l->users++;
    return l;
}

/* ================================================================ threads */

static void *wk_thread(void *slot);
static double wk_least(double a, double b) { return a < b ? a : b; }
static int wk_held(void) { return (wk.q[WQ_WORK].n | wk.q[WQ_WAITS].n | wk.q[WQ_CARD].n | wk.q[WQ_FIRST].n) != 0; }
static uint32_t wk_wanted(void) {                                    /* how many ready tasks may begin now */
    uint32_t n = wk.q[WQ_FIRST].n;
    for (int k = 0; k < WQ_FIRST; k++) if (wk.run[k] < wk.cap[k]) n += (uint32_t)wk_least(wk.q[k].n, wk.cap[k] - wk.run[k]);
    return n;
}
#ifndef _WIN32
static void wk_forked(void) {                                        /* the child: no thread, no task. What the tasks had is lost, their memory too */
    pthread_mutex_init(&wk.lock, NULL); pthread_cond_init(&wk.work, NULL); pthread_cond_init(&wk.over, NULL);
    for (int k = 0; k < WK_SIGNS; k++) pthread_cond_init(&wk.sign[k], NULL);
    memset(wk.q, 0, sizeof wk.q); memset(wk.run, 0, sizeof wk.run); memset(wk.slot, 0, sizeof wk.slot); memset(wk.line, 0, sizeof wk.line);
    wk.n = wk.idle = wk.calls = wk.coming = wk.looking = wk.extra = 0; wk.looked = 0;
    wk.all = NULL; wk.live = wk.back = wk.bytes = 0; wk.ndue = 0; wk.nline = 0;
    wk.gen++;
    wk_me = NULL; wk_deep = 0;
}
#endif
static void wk_exit(void);
/* the lock is held. Nobody says how busy the card is: so many tasks at once as finish the most of them. A few more or fewer from time to time, while enough of them wait */
static int wk_card_try(void) {
    const double now = mono_now();
    if (!wk.q[WQ_CARD].n || wk.card.from <= 0) { wk.card.from = now; wk.card.last = wk.card.done; return wk.card.n; }
    const uint64_t n = wk.card.done - wk.card.last;
    if (n < 4u * (unsigned)wk.card.n || now <= wk.card.from) return wk.card.n;
    const double rate = (double)n / (now - wk.card.from);
    if (rate < wk.card.rate * 1.05) wk.card.step = -wk.card.step;    /* the last step was of no use */
    wk.card.n += wk.card.step;
    if (wk.card.n < 1) { wk.card.n = 1; wk.card.step = 1; }
    if (wk.card.n > 4) { wk.card.n = 4; wk.card.step = -1; }
    wk.card.rate = rate; wk.card.from = now; wk.card.last = wk.card.done;
    return wk.card.n;
}
/* what is free now, four times a second at most. Not under the lock: it reads files of the system, or asks a driver */
static void wk_look(void) {
    const int64_t now = (int64_t)sys_mono_ms();
    if (now - (int64_t)v9_atomic_load_u64((const uint64_t *)&wk.looked) < WK_LOOK_MS) return;
    WK_LOCK();
    if (wk.looking || now - wk.looked < WK_LOOK_MS) { WK_UNLOCK(); return; }
    wk.looking = 1;
    const int cards = wk.cards;
    WK_UNLOCK();
    const int cpus = cpus_allowed() > 64 ? 64 : cpus_allowed(), work = wk_free_cpus(cpus), said = cards ? wk_card_use() : -1;
    const uint64_t memory = v9_avail_mem();
    WK_LOCK();
    /* 2 at least: one long task never stops all others. Tasks that wait for the disk or a lock need few processors, but memory: 64 MiB each. 256 threads less 64, 128 and 4 are left for
     * WK_FIRST: whoever waits for a lock never keeps its owner from giving it back */
    uint64_t wait = memory >> 26;
    wait = wait > 128 ? 128 : wait;
    if (wait > 4u * (unsigned)cpus) wait = 4u * (unsigned)cpus;
    wk.cap[WQ_WORK] = work < 2 ? 2 : work;
    wk.cap[WQ_WAITS] = wait < 4 ? 4 : (int)wait;
    /* a reading that does not notice tasks of our own for two seconds is wrong: then it is tried out */
    if (said > 0) wk.card.quiet = wk.card.blind = 0; else if (!said && wk.run[WQ_CARD] > 0 && ++wk.card.quiet >= 8) wk.card.blind = 1;
    wk.card.use = said;
    const int use = wk.card.blind ? -1 : said;
    wk.cap[WQ_CARD] = use < 0 ? wk_card_try() : use > 90 ? 1 : use > 50 ? 2 : 4;  /* while one computes, the processor makes the data of the next one ready */
    /* all places are taken by tasks that seem to wait for others, which wait for a place (a task may call something that knows nothing of these workers): one more every second */
    if (!wk_held() || wk.turn != wk.stood_turn) { wk.stood_turn = wk.turn; wk.stood = now; if (!wk_held()) wk.extra = 0; }
    else if (now - wk.stood >= 1000 && wk.extra < 64 && wk_own_cpus >= 0 && wk_own_cpus < 0.5 * wk.cap[WQ_WORK]) { wk.extra++; wk.stood = now; }
    for (int k = 0; k < WQ_FIRST; k++) wk.cap[k] += wk.extra;
    if (wk.most_work && wk.cap[WQ_WORK] > (int)wk.most_work) wk.cap[WQ_WORK] = (int)wk.most_work;
    if (wk.most_wait && wk.cap[WQ_WAITS] > (int)wk.most_wait) wk.cap[WQ_WAITS] = (int)wk.most_wait;
    wk.may = memory / 4 + wk.bytes / 4 * 3;                          /* what is held already is missing in what is free: a quarter of both, and never less than now is of use */
    if (wk.may < 16u << 20) wk.may = 16u << 20;
    if (wk.most_bytes && wk.may > wk.most_bytes) wk.may = wk.most_bytes;
    v9_atomic_store_u64((uint64_t *)&wk.looked, sys_mono_ms());
    wk.looking = 0;
    WK_UNLOCK();
}
/* 1: the free memory has shrunk to a quarter of what it was before the tasks came. For data whose size nobody told (closures): however it got into the memory, it is missing here */
static int wk_tight(void) {
    const double now = mono_now();
    WK_LOCK();
    const int empty = wk.live == wk.back, ask = empty || now - wk.weighed >= 0.01;
    if (ask) wk.weighed = now;
    int tight = !empty && wk.tight;
    WK_UNLOCK();
    if (!ask) return tight;
    const uint64_t memory = v9_avail_mem();
    WK_LOCK();
    if (empty || !wk.calm) wk.calm = memory;
    tight = wk.tight = wk.live > wk.back && memory < wk.calm / 4;    /* one alone always gets in */
    WK_UNLOCK();
    return tight;
}
static void wk_first(void) {                                         /* once in a process */
    uint8_t d[32];
    Sha s;
    sha_init_big(&s); sha_final(&s, d);                              /* as in cln_watch: libcrypto ends after this, for tasks at the end still need it */
#ifndef _WIN32
    pthread_atfork(NULL, NULL, wk_forked);
#endif
    vos_at_end(wk_exit);
}
static int wk_start(void) {
    int k = 0;
    while (k < WK_THREADS && wk.slot[k] == 1) k++;
    if (k == WK_THREADS) return -1;
    if (wk.slot[k] == 2) { pthread_join(wk.t[k], NULL); wk.slot[k] = 0; }      /* it holds nothing any more, and has only to return */
#ifndef _WIN32
    sigset_t all, was;                                               /* as in pool_grow: signals of the program are for its own threads */
    sigfillset(&all); sigdelset(&all, SIGSEGV); sigdelset(&all, SIGBUS); sigdelset(&all, SIGFPE); sigdelset(&all, SIGILL); sigdelset(&all, SIGABRT); sigdelset(&all, SIGTRAP);
    pthread_sigmask(SIG_SETMASK, &all, &was);
#endif
    pthread_attr_t at;
    pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8u << 20);
    const int bad = pthread_create(&wk.t[k], &at, wk_thread, (void *)(uintptr_t)k);
    pthread_attr_destroy(&at);
#ifndef _WIN32
    pthread_sigmask(SIG_SETMASK, &was, NULL);
#endif
    if (bad) return -1;
    wk.slot[k] = 1; wk.n++; wk.coming++;
    return 0;
}
static void wk_more(void) {                                          /* somebody for every task that may begin */
    for (uint32_t want = wk_wanted(); want > (uint32_t)wk.coming;) {
        if (wk.idle) { wk.idle--; wk.calls++; wk.coming++; pthread_cond_signal(&wk.work); }
        else if (wk_start()) break;
    }
    if ((wk.ndue || wk_held()) && !wk.idle && !wk.coming) wk_start();      /* one looks at the clock, and whether there is more room by now */
}

/* ================================================================ the life of a task */

static void wk_ready(WkTask *t) {
    wk_cut(t); wk_due_cut(t);
    t->state = WS_READY;
    /* a transaction is open: others may wait for the lock that it holds, so it must not wait for a thread behind them. Its line is its own now, so nobody else uses the handle */
    if (t->db && t->db->in) t->cls = WQ_FIRST;
    wk_hold(t);
    wk_more();
}
static void wk_wake(WkTask *t) {
    if (t->state == WS_PARKED) wk_ready(t);
    else { wk_cut(t); wk_due_cut(t); t->woke = 1; }                  /* its function has not returned yet */
}
static void wk_wake_all(WkList *l) { while (l->first) wk_wake(l->first); }
static void wk_drop(WkTask *t) { if (!--t->refs) { free(t->err); free(t); } }
static void wk_leave(WkTask *t) {                                    /* its line, to the next one */
    WkLine *l = t->line;
    if (!l) return;
    t->line = NULL;
    if (l->has == t) { l->has = l->wait.first; if (l->has) wk_ready(l->has); }
    if (--l->users) return;
    WkLine **p = &wk.line[wk_line_hash(l->file, l->handle)];
    while (*p != l) p = &(*p)->next;
    *p = l->next; wk.nline--;
    free(l->file); free(l);
}
static void wk_finish(WkTask *t, int64_t rc, const char *err) {      /* it is in no list, and its state is WS_RUNS */
    if (rc < 0 && err && *err) t->err = v9_strdup(err);
    if (t->done || t->over) {
        WK_UNLOCK();
        if (t->over) t->over(t->ctx);
        if (t->done) t->done(t->tag, rc, rc < 0 && err ? err : "");
        WK_LOCK();
    }
    wk_cut(t); wk_due_cut(t);
    t->rc = rc; t->state = WS_DONE;
    if (t->aprev) t->aprev->anext = t->anext; else wk.all = t->anext;
    if (t->anext) t->anext->aprev = t->aprev;
    wk.live--; wk.back -= t->back; wk.bytes -= t->bytes; wk.done++; wk.failed += rc < 0;
    wk_leave(t);
    wk_wake_all(&t->parked);
    if (t->sleepers) pthread_cond_broadcast(wk_sign(t));
    WkGroup *g = t->group;
    if (g) {
        g->open--; g->failed += rc < 0;
        wk_put(&g->over, t);                                         /* its handle belongs to the group from here on */
        wk_wake_all(&g->parked);                                     /* some wait for the next one, some for the last */
        if (g->sleepers) pthread_cond_broadcast(wk_sign(g));
    }
    if (wk.live == wk.back) pthread_cond_broadcast(&wk.over);
    wk_drop(t);
}
static WkTask *wk_pick(void) {                                       /* the next one, out of its list */
    if (wk.ndue) for (const double now = mono_now(); wk.ndue && wk.due[0]->due <= now;) { WkTask *t = wk.due[0]; t->slept = 1; wk_wake(t); }
    WkTask *t = wk_next(&wk.q[WQ_FIRST]);
    if (!t) for (uint32_t i = 0; i < WQ_FIRST; i++) {                /* the kinds in turns, a higher priority before a lower one */
        const uint32_t k = (wk.turn + i) % WQ_FIRST;
        WkTask *x = wk.run[k] < wk.cap[k] ? wk_next(&wk.q[k]) : NULL;
        if (x && (!t || x->level > t->level)) t = x;
    }
    if (t) { wk.turn++; wk.q[t->cls].turn++; wk_cut(t); }
    return t;
}
static void wk_run(WkTask *t) {                                      /* t is in no list. Lets go of the lock meanwhile */
    char err[512] = "";
    int all = 0;
    t->state = WS_RUNS; t->begun = 1; t->woke = 0;
    wk.run[t->cls]++;
    for (int k = 0; k < WQ_N; k++) all += wk.run[k];
    wk_more();                                                       /* the others that are ready */
    int let = wk.cap[WQ_WORK] / all;                                 /* the processors, shared among all that run */
    let = let < 1 ? 1 : let < t->let ? let : t->let;
    t->under = wk_me; wk_me = t; wk_deep++;
    const int cls = t->cls;
    WK_UNLOCK();
    vlog_crash_worker();
    wk_look();
    const int was = threads_let(let);
    const uint64_t change = change_here;
    change_here = t->change;
    const int64_t rc = t->fn(t->ctx, err, sizeof err);
    (void)threads_let(was);
    change_here = change;
    WK_LOCK();
    if (t->gen != wk.gen) return;                                    /* the function has forked, and this is the child: nothing of this is here any more */
    wk_me = t->under; t->under = NULL; wk_deep--;
    wk.run[cls]--; wk.card.done += cls == WQ_CARD;
    if (rc == WK_PARK && !t->woke && (t->in || t->at >= 0)) { t->state = WS_PARKED; return; }
    if (rc == WK_PARK || rc == WK_AGAIN) { t->seq = ++wk.seq; wk_ready(t); return; }
    wk_cut(t); wk_due_cut(t);
    wk_finish(t, rc, err);
}
static void wk_timed(pthread_cond_t *cv, double until) {             /* 0: until there is a sign */
    if (until <= 0) { VCOL_COND_WAIT(cv, &wk.lock); return; }
    double left = until - mono_now();
    if (left <= 0) return;
    if (left > 3600) left = 3600;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    const long long ns = t.tv_nsec + (long long)(left * 1e9);
    t.tv_sec += (time_t)(ns / 1000000000); t.tv_nsec = (long)(ns % 1000000000);
    VCOL_COND_TIMEDWAIT(cv, &wk.lock, &t);
}
static void *wk_thread(void *slot) {
    const int me = (int)(uintptr_t)slot;
    WK_LOCK();
    wk.coming--;
    const uint64_t gen = wk.gen;
    for (;;) {
        WkTask *t = wk_pick();
        if (t) {
            wk_run(t);
            if (gen == wk.gen) continue;
            WK_UNLOCK();                                             /* in the child it is no worker */
            return NULL;
        }
        if (wk.ending > 1) break;
        const double since = mono_now();
        int leave = 0;
        for (wk.idle++;;) {
            if (wk.calls) { wk.calls--; wk.coming--; break; }        /* who called has taken it out of idle */
            const double now = mono_now();
            if (wk.ending > 1 || (wk.ndue && wk.due[0]->due <= now)) { wk.idle--; break; }
            const int held = wk_held();
            if (held && !wk.looking && (int64_t)sys_mono_ms() >= wk.looked + WK_LOOK_MS) { wk.idle--; WK_UNLOCK(); wk_look(); WK_LOCK(); break; }
            if (now >= since + WK_REST_S && ((!wk.ndue && !held) || wk.idle > 1)) { wk.idle--; leave = 1; break; }
            const double rest = held ? now + WK_LOOK_MS / 1000.0 : now >= since + WK_REST_S ? now + WK_REST_S : since + WK_REST_S;
            wk_timed(&wk.work, wk.ndue ? wk_least(rest, wk.due[0]->due) : rest);
        }
        if (leave) break;
    }
    wk.slot[me] = 2; wk.n--;
    pthread_cond_broadcast(&wk.over);
    WK_UNLOCK();
    vcol_crash_thread_end();
    return NULL;
}
/* sleeps until there is a sign for `of`, or something else happened: the caller looks again. until 0: no end. -> 1: the time is over. A task gives its place to another meanwhile */
static int wk_sleep(const void *of, uint32_t *sleepers, double until) {
    WkTask *const me = wk_me;
    double to = until;
    if (me) { wk.run[me->cls]--; wk_more(); }
    if (wk.live && (!wk.n || (me && wk.n >= WK_THREADS && !wk.idle))) {      /* nobody else can do anything: this thread does */
        WkTask *t = wk_deep < WK_DEEP ? wk_pick() : NULL;
        if (t) { wk_run(t); goto out; }
        const double soon = mono_now() + 0.02;
        to = until > 0 ? wk_least(until, soon) : soon;
    }
    pthread_cond_t *cv = wk_sign(of);
    (*sleepers)++;
    if (me) { me->cv = cv; me->nap = until > 0; }
    wk_timed(cv, to);
    if (me) me->cv = NULL;
    (*sleepers)--;
out:
    if (me) wk.run[me->cls]++;
    return until > 0 && mono_now() >= until;
}
static double wk_until(int64_t ms) { return ms > 0 ? mono_now() + (double)ms / 1000 : 0; }
static int64_t wk_park(WkList *l) {                                  /* the task of this thread waits in l */
    WkTask *t = wk_me;
    if (!t) return VU_E_ARG;
    wk_cut(t); wk_due_cut(t);
    wk_put(l, t);
    return WK_PARK;
}

/* ================================================================ 1. tasks */

static char *wk_file_key(const char *path) {                         /* the folder as the system names it, and the name: it is the same before the file is there and after. NULL: no memory */
    const size_t n = strcspn(path, "\x1f");                          /* a table of a database: its file */
    char full[PATH_MAX + 1], *dir = vu_dup(path, n), *key = NULL;
    if (!dir) return NULL;
    char *cut = strrchr(dir, '/');
#ifdef _WIN32
    char *other = strrchr(dir, '\\');
    if (other && (!cut || other > cut)) cut = other;
#endif
    const char *name = cut ? cut + 1 : dir;
    const char c = cut ? cut[1] : 0;
    int ok;
    if (cut) { cut[1] = 0; ok = v9_realpath(dir, full) != NULL; cut[1] = c; } else ok = v9_realpath(".", full) != NULL;
    if (ok) {
        const size_t f = strlen(full), m = strlen(name) + 1;
        if ((key = (char *)malloc(f + m + 1))) { memcpy(key, full, f); key[f] = '/'; memcpy(key + f + 1, name, m); }
        free(dir);
        return key;
    }
    return dir;                                                      /* there is no such folder: the function will say so */
}
static int wk_begin(const WkJob *j, const Vdb *db, void (*over)(void *), WkTask **out, char *err, size_t errlen) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (out) *out = NULL;
    if (!j || !j->fn || (j->file && j->handle)) return vu_fail(err, errlen, VU_E_ARG, "a task needs a function, and has one line at most");
    if (j->order < WK_QUEUE || j->order > WK_STACK || j->priority < -WK_ORDINARY || j->priority >= WK_LEVELS - WK_ORDINARY) return vu_fail(err, errlen, VU_E_ARG, "a priority is from -8 to 7, in a queue or on a stack");
    if (j->order == WK_STACK && j->priority) return vu_fail(err, errlen, VU_E_ARG, "on the stack the newest one is first: it takes no priority");
    pthread_once(&once, wk_first);
    wk_look();
    WkTask *t = (WkTask *)calloc(1, sizeof *t);
    WkLine *l = j->file || j->handle ? (WkLine *)calloc(1, sizeof *l) : NULL;
    if (l && j->file) l->file = wk_file_key(j->file);
    if (!t || ((j->file || j->handle) && !l) || (l && j->file && !l->file)) {
        if (l) free(l->file);
        free(l); free(t);
        return vu_fail(err, errlen, VU_E_LIMIT, "no memory for a task");
    }
    if (l) l->handle = j->handle;
    t->fn = j->fn; t->ctx = j->ctx; t->tag = j->tag; t->done = j->done; t->group = j->group; t->db = db; t->over = over;
    t->cls = j->flags & WK_FIRST ? WQ_FIRST : j->flags & WK_ON_CARD ? WQ_CARD : j->flags & WK_WAITS ? WQ_WAITS : WQ_WORK;
    t->order = j->order; t->level = WK_ORDINARY + j->priority; t->back = (j->flags & WK_BACK) != 0;
    t->bytes = j->bytes + sizeof *t + (l ? sizeof *l + 64 : 0);
    t->at = -1; t->let = threads_for(0); t->change = change_here;
    t->refs = 1 + (out != NULL) + (j->group != NULL);
    WK_LOCK();
    const int ending = wk.ending > 1 || (wk.ending && (!wk_me || t->back));      /* a task that is waited for may still start others */
    if (ending || (wk.live > wk.back && (t->bytes > wk.may || wk.bytes > wk.may - t->bytes))) {      /* one alone always gets in */
        const unsigned long long live = wk.live;
        WK_UNLOCK();
        if (l) free(l->file);
        free(l); free(t);
        if (ending) return vu_fail(err, errlen, VU_E_BUSY, "the program ends: no new tasks");
        return vu_fail(err, errlen, VU_E_BUSY, "%llu tasks are waiting, and the memory they may have is used up: try again when some are done", live);
    }
    t->gen = wk.gen; t->seq = ++wk.seq;
    t->anext = wk.all; if (wk.all) wk.all->aprev = t;
    wk.all = t; wk.live++; wk.back += t->back; wk.bytes += t->bytes;
    if (t->cls == WQ_CARD) wk.cards = 1;
    if (t->group) t->group->open++;
    if (out) *out = t;
    if (l) t->line = wk_line_of(l->file, l->handle, &l);
    if (!t->line || !t->line->has) { if (t->line) t->line->has = t; wk_ready(t); }
    else { t->state = WS_LINE; wk_put(&t->line->wait, t); }
    if (!wk.n && j->flags & WK_BACK) {                               /* its caller cannot do it: it goes on for ever, and may hold locks that it needs */
        if (out) *out = NULL;
        if (t->group) { t->group->open--; t->group = NULL; }
        t->refs = 1; t->over = NULL; t->done = NULL;
        wk_cut(t); t->state = WS_RUNS;
        wk_finish(t, WK_GONE, NULL);
        WK_UNLOCK();
        if (l) { free(l->file); free(l); }
        return vu_fail(err, errlen, VU_E_FULL, "no thread could be started");
    }
    while (!wk.n && wk_deep < WK_DEEP) {                             /* no thread can be started: now, then */
        WkTask *x = wk_pick();
        if (!x) break;
        wk_run(x);
    }
    WK_UNLOCK();
    if (l) { free(l->file); free(l); }                               /* the line was there already */
    return VU_OK;
}
int wk_go(const WkJob *j, WkTask **out, char *err, size_t errlen) { VU_ERR; return wk_begin(j, NULL, NULL, out, err, errlen); }

static int wk_told(void) { return wk_me && v9_told(&wk_me->stop); }
int64_t wk_wait(WkTask *t, int64_t ms, char *err, size_t errlen) {
    VU_ERR;
    if (!t) return vu_fail(err, errlen, VU_E_ARG, "no task");
    if (t->gen != wk.gen) return vu_fail(err, errlen, VU_E_OTHER, "the task belongs to the process that this one was forked from");
    const double until = wk_until(ms);
    int late = 0;
    int64_t rc = 0;
    WK_LOCK();
    while (t->state != WS_DONE) {
        for (const WkTask *m = wk_me; m; m = m->under) if (m == t || (m->line && m->line == t->line)) {
            WK_UNLOCK();
            return vu_fail(err, errlen, VU_E_ARG, "a task cannot wait for itself, nor for one that comes behind it in its line");
        }
        if (wk_told()) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
        else if (!ms || late) rc = WK_NOT_YET;
        else if (ms == WK_PARKS) rc = wk_park(&t->parked);
        if (rc) { WK_UNLOCK(); return rc; }
        if (t->state == WS_READY && ms < 0 && wk_deep < WK_DEEP) {   /* nobody has begun it: no other thread has to be woken for it */
            WkTask *const me = wk_me;
            wk_cut(t);
            if (me) wk.run[me->cls]--;
            wk_run(t);
            if (me) wk.run[me->cls]++;
            continue;
        }
        late = wk_sleep(t, &t->sleepers, until);
    }
    rc = t->rc;
    if (rc < 0) snprintf(err, errlen, "%s", t->err ? t->err : "");
    WK_UNLOCK();
    return rc;
}
int wk_poll(WkTask *t) {
    if (!t || t->gen != wk.gen) return 1;                            /* wk_wait says what is wrong, at once */
    WK_LOCK();
    const int yes = t->state == WS_DONE;
    WK_UNLOCK();
    return yes;
}
static int wk_end_one(WkTask *t) {                                   /* the lock is held. 1: it will not run */
    if (!t->begun && (t->state == WS_LINE || t->state == WS_READY)) {
        wk_cut(t);
        t->state = WS_RUNS;
        wk_finish(t, WK_GONE, "cancelled before it began");
        return 1;
    }
    if (t->state == WS_DONE) return 0;
    __atomic_store_n(&t->stop, 1, __ATOMIC_RELEASE);                 /* its function reads it without the lock */
    if (t->state != WS_RUNS) { wk_cut(t); t->cls = WQ_FIRST; }       /* somebody may wait for its end, and hold the places of its kind */
    if (t->state != WS_RUNS) wk_ready(t);                            /* its function hears it from the call that it repeats */
    else {
        t->woke = 1;                                                 /* it is about to wait, perhaps for long: not now */
        if (t->cv) pthread_cond_broadcast(t->cv);
    }
    return 0;
}
int wk_cancel(WkTask *t) {
    if (!t || t->gen != wk.gen) return 0;
    WK_LOCK();
    t->refs++;
    const int yes = wk_end_one(t);
    wk_drop(t);
    WK_UNLOCK();
    return yes;
}
void wk_free(WkTask *t) {
    if (!t || t->gen != wk.gen) return;                              /* of the parent process: its counts may have been in the middle of a change */
    WK_LOCK();
    wk_drop(t);
    WK_UNLOCK();
}
void *wk_tag(const WkTask *t) { return t ? t->tag : NULL; }
int wk_stopped(void) { return wk_told(); }
const volatile int *wk_stop_flag(void) { return wk_me ? &wk_me->stop : NULL; }
int64_t wk_pause(uint32_t ms) {
    WkTask *t = wk_me;
    if (!t) return VU_E_ARG;
    int64_t rc = WK_PARK;
    WK_LOCK();
    if (t->stop) rc = WK_GONE;
    else if (t->slept) { t->slept = 0; rc = 0; }
    else { wk_cut(t); wk_due_cut(t); if (wk_due_put(t, mono_now() + (double)ms / 1000)) rc = VU_E_LIMIT; else wk_more(); }
    WK_UNLOCK();
    return rc;
}
int64_t wk_later(uint32_t ms) {
    WkTask *t = wk_me;
    if (!t) return VU_E_ARG;
    int64_t rc = WK_PARK;
    WK_LOCK();
    wk_cut(t); wk_due_cut(t);
    if (t->stop) rc = WK_AGAIN;                                      /* the function sees it by wk_stopped */
    else if (wk_due_put(t, mono_now() + (double)ms / 1000)) rc = WK_AGAIN;
    else wk_more();
    WK_UNLOCK();
    return rc;
}
void wk_kick(WkTask *t) {
    if (!t || t->gen != wk.gen) return;
    WK_LOCK();
    if (t->state == WS_PARKED || t->state == WS_RUNS) wk_wake(t);
    WK_UNLOCK();
}
void wk_join(WkTask *t) {
    if (!t || t->gen != wk.gen || t == wk_me) return;
    WK_LOCK();
    wk_end_one(t);
    while (t->state != WS_DONE) wk_sleep(t, &t->sleepers, 0);
    wk_drop(t);
    WK_UNLOCK();
}
int64_t wk_rest(uint32_t ms) {
    uint32_t alone = 0;
    const double until = mono_now() + (double)ms / 1000;
    WK_LOCK();
    while (!wk_told() && !wk_sleep(&alone, &alone, until)) {}
    WK_UNLOCK();
    return wk_told() ? WK_GONE : 0;
}
uint64_t wk_drain(int64_t ms) {
    const double until = wk_until(ms);
    WK_LOCK();
    while (wk.live > wk.back && ms && (until <= 0 || mono_now() < until)) {
        WkTask *t = wk.n || wk_deep >= WK_DEEP ? NULL : wk_pick();
        if (t) { wk_run(t); continue; }
        wk_timed(&wk.over, wk.n ? until : until > 0 ? wk_least(until, mono_now() + 0.02) : mono_now() + 0.02);
    }
    const uint64_t left = wk.live - wk.back;
    WK_UNLOCK();
    return left;
}
void wk_end_most(int64_t ms) { WK_LOCK(); wk.end_ms = ms < 0 ? -1 : ms; WK_UNLOCK(); }
void wk_limits(uint32_t calculate, uint32_t wait, uint64_t bytes) {
    WK_LOCK();
    wk.most_work = calculate > 64 ? 64 : calculate; wk.most_wait = wait > 128 ? 128 : wait; wk.most_bytes = bytes;
    v9_atomic_store_u64((uint64_t *)&wk.looked, 0);                  /* they count from the next look on */
    WK_UNLOCK();
}
static void wk_tell(int back) {                                      /* the lock is held. Tells tasks to stop: those with WK_BACK, or the others */
    for (WkTask *t = wk.all; t;) {
        if (t->stop || t->back != back) { t = t->anext; continue; }
        t->refs++;                                                   /* wk_finish may let go of the lock: then the list begins again */
        const int gone = wk_end_one(t);
        WkTask *next = gone ? wk.all : t->anext;
        wk_drop(t);
        t = next;
    }
}
/* 0: something goes on. 2: all that are left wait for something that nobody will send. 1: only a task with WK_BACK could */
static int wk_stuck(void) {
    int r = 2;
    if (wk_held() || wk.coming) return 0;
    for (const WkTask *t = wk.all; t; t = t->anext) if (t->state == WS_READY || (t->state == WS_RUNS && (!t->cv || t->nap)) || (t->state == WS_PARKED && t->at >= 0)) { if (!t->back) return 0; r = 1; }
    return r;
}
/* everything that was started is done, or has been told to stop. last: the program ends */
static void wk_settle(int last) {
    const double from = mono_now();
    double quiet = 0, told = 0, backs = 0;
    int tells = 0;
    WK_LOCK();
    if (last) { wk.ending = 1; wk_tell(1); }
    while (wk.live > (last ? 0 : wk.back)) {
        WkTask *t = wk.n ? NULL : wk_pick();
        if (t) { wk_run(t); continue; }
        const double now = mono_now();
        if (wk.live == wk.back) {                                    /* they were told: ten seconds */
            if (backs <= 0) backs = now;
            if (now > backs + 10) break;
        } else {
            const int stuck = wk_stuck(), late = wk.end_ms >= 0 && now >= from + (double)wk.end_ms / 1000;
            if (!stuck) quiet = 0; else if (quiet <= 0) quiet = now;
            if ((late || (stuck == 2 && now > quiet + 0.2) || (stuck == 1 && now > quiet + 10)) && now >= told + 0.5) {
                if (++tells > 20) break;                             /* they do not listen */
                told = now;
                for (WkTask *x = wk.all; x; x = x->anext) if (!x->back) __atomic_store_n(&x->stop, 0, __ATOMIC_RELEASE);
                wk_tell(0);
            }
        }
        wk_timed(&wk.over, now + 0.05);
    }
    WK_UNLOCK();
}
void wk_end(void) { if (!wk_me) wk_settle(0); }
static void wk_exit(void) {
    if (wk_me) return;                                               /* a task called exit: it cannot wait for itself */
    WK_LOCK();
    const uint64_t did = wk.done;
    WK_UNLOCK();
    wk_settle(1);
    WK_LOCK();
    wk.ending = 2;
    pthread_cond_broadcast(&wk.work);
    for (const double until = mono_now() + 10; wk.n && mono_now() < until;) wk_timed(&wk.over, until);
    if (!wk.n) for (int k = 0; k < WK_THREADS; k++) if (wk.slot[k] == 2) { pthread_join(wk.t[k], NULL); wk.slot[k] = 0; }
    const int more = wk.done != did;
    WK_UNLOCK();
    if (more) cln_end();                                             /* old values of what was changed just now: the clean-up itself may have ended before */
}
void wk_state(WJBuf *out) {
    char b[800];
    WK_LOCK();
    if (!wk.cards) { wk.cards = 1; v9_atomic_store_u64((uint64_t *)&wk.looked, 0); }      /* who asks wants to know about the card too */
    WK_UNLOCK();
    wk_look();
    WK_LOCK();
    const int n = snprintf(b, sizeof b, "{\"threads\":%d,\"idle\":%d,\"running\":%d,\"ready\":%u,\"tasks\":%llu,\"lines\":%u,\"done\":%llu,\"failed\":%llu,\"held_bytes\":%llu,\"card_use\":%d,"
        "\"may\":{\"calculate\":%d,\"wait\":%d,\"card\":%d,\"bytes\":%llu}}", wk.n, wk.idle, wk.run[0] + wk.run[1] + wk.run[2] + wk.run[3], wk.q[0].n + wk.q[1].n + wk.q[2].n + wk.q[3].n,
        (unsigned long long)wk.live, wk.nline, (unsigned long long)wk.done, (unsigned long long)wk.failed, (unsigned long long)wk.bytes, wk.card.use, wk.cap[WQ_WORK], wk.cap[WQ_WAITS], wk.cap[WQ_CARD],
        (unsigned long long)wk.may);
    WK_UNLOCK();
    wjb_put(out, b, (size_t)n);
}

/* ================================================================ 2. groups */

WkGroup *wk_group_new(void) { WkGroup *g = (WkGroup *)calloc(1, sizeof *g); if (g) g->gen = wk.gen; return g; }
int64_t wk_group_next(WkGroup *g, WkTask **t, int64_t ms) {
    if (!g || !t || g->gen != wk.gen) return VU_E_ARG;
    const double until = wk_until(ms);
    int late = 0;
    int64_t rc = 0;
    *t = NULL;
    WK_LOCK();
    for (;;) {
        if (wk_told()) { rc = WK_GONE; break; }
        if (g->over.first) { *t = g->over.first; wk_cut(*t); (*t)->group = NULL; break; }
        if (!g->open) { rc = WK_CLOSED; break; }
        if (!ms || late) { rc = WK_NOT_YET; break; }
        if (ms == WK_PARKS) { rc = wk_park(&g->parked); break; }
        late = wk_sleep(g, &g->sleepers, until);
    }
    WK_UNLOCK();
    return rc;
}
int64_t wk_group_wait(WkGroup *g, int64_t ms) {
    if (!g || g->gen != wk.gen) return VU_E_ARG;
    const double until = wk_until(ms);
    int late = 0;
    int64_t rc = 0;
    WK_LOCK();
    while (g->open && !rc) {
        if (wk_told()) rc = WK_GONE;
        else if (!ms || late) rc = WK_NOT_YET;
        else if (ms == WK_PARKS) rc = wk_park(&g->parked);
        else late = wk_sleep(g, &g->sleepers, until);
    }
    if (!rc) rc = (int64_t)g->failed;
    WK_UNLOCK();
    return rc;
}
void wk_group_cancel(WkGroup *g) {
    if (!g || g->gen != wk.gen) return;
    WK_LOCK();
    for (WkTask *t = wk.all; t;) {
        if (t->group != g || t->stop) { t = t->anext; continue; }
        t->refs++;
        const int gone = wk_end_one(t);
        WkTask *next = gone ? wk.all : t->anext;                     /* others may have changed the list meanwhile. Those that run are marked: this comes to an end */
        wk_drop(t);
        t = next;
    }
    WK_UNLOCK();
}
void wk_group_free(WkGroup *g) {
    if (!g) return;
    if (g->gen == wk.gen) {
        WK_LOCK();
        while (g->open) wk_sleep(g, &g->sleepers, 0);
        while (g->over.first) { WkTask *t = g->over.first; wk_cut(t); t->group = NULL; wk_drop(t); }
        WK_UNLOCK();
    }
    free(g);
}

/* ================================================================ 3. channels */

WkChan *wk_chan_new(uint32_t size, uint32_t cap) {
    if (!cap) cap = 1;
    if ((uint64_t)size * cap > 1u << 30) return NULL;
    WkChan *c = (WkChan *)calloc(1, sizeof *c);
    if (!c) return NULL;
    c->size = size; c->cap = cap;
    if (!(c->buf = (uint8_t *)malloc((size_t)size * cap + 1))) { free(c); return NULL; }
    return c;
}
static int64_t wk_pass(WkChan *c, void *value, int send, int64_t ms) {
    if (!c || (!value && c->size)) return VU_E_ARG;
    const double until = wk_until(ms);
    WkList *mine = send ? &c->writers : &c->readers, *theirs = send ? &c->readers : &c->writers;
    int late = 0;
    int64_t rc = 0;
    WK_LOCK();
    for (;;) {
        if (wk_told()) { rc = WK_GONE; if (mine->first) wk_wake(mine->first); break; }      /* it may have been woken for a value: another one gets that */
        if (send && c->closed) { rc = WK_CLOSED; break; }
        if (send ? c->n < c->cap : c->n > 0) {
            uint8_t *at = c->buf + (size_t)c->size * ((c->head + (send ? c->n : 0)) % c->cap);
            if (c->size) { if (send) memcpy(at, value, c->size); else memcpy(value, at, c->size); }
            if (send) c->n++; else { c->n--; c->head = (c->head + 1) % c->cap; }
            if (theirs->first) wk_wake(theirs->first);
            if (c->sleepers) pthread_cond_broadcast(wk_sign(c));
            break;
        }
        if (c->closed) { rc = WK_CLOSED; break; }
        if (!ms || late) { rc = WK_NOT_YET; break; }
        if (ms == WK_PARKS) { rc = wk_park(mine); break; }
        late = wk_sleep(c, &c->sleepers, until);
    }
    WK_UNLOCK();
    return rc;
}
int64_t wk_send(WkChan *c, const void *value, int64_t ms) { return wk_pass(c, (void *)(uintptr_t)value, 1, ms); }
int64_t wk_recv(WkChan *c, void *value, int64_t ms) { return wk_pass(c, value, 0, ms); }
void wk_chan_close(WkChan *c) {
    if (!c) return;
    WK_LOCK();
    c->closed = 1;
    wk_wake_all(&c->readers); wk_wake_all(&c->writers);
    if (c->sleepers) pthread_cond_broadcast(wk_sign(c));
    WK_UNLOCK();
}
void wk_chan_free(WkChan *c) { if (c) { free(c->buf); free(c); } }

/* ================================================================ 4. kernels */

typedef struct { WkLoop *l; const VKernels *k; uint64_t piece, got[WK_PIECES + 1], lo[WK_PIECES + 1], hi[WK_PIECES + 1]; double flo[WK_PIECES + 1], fhi[WK_PIECES + 1]; int bad; } WkLoops;
static uint64_t wk_char(const WkLoop *l, uint64_t at) {              /* the first character that begins at or behind it. Four bytes that begin none are wrong in every piece */
    if (!at || at >= l->n) return at < l->n ? at : l->n;
    for (int k = 0; k < 3 && at < l->n && (l->x[at] & 0xC0) == 0x80; k++) at++;
    return at;
}
static void wk_loop_piece(uint64_t p, void *ctx) {
    WkLoops *s = (WkLoops *)ctx;
    WkLoop *l = s->l;
    const VKernels *k = s->k;
    const uint64_t b = p * s->piece, n = l->n - b < s->piece ? l->n - b : s->piece;
    const unsigned w = l->w;
    const uint8_t *x = l->x + b * w;
    uint64_t *rows = l->rows ? l->rows + b + 8 * p : NULL, got = 0;  /* a kernel writes up to 8 rows too many: every piece has room for them */
    switch (l->kind) {
    case WK_RANGE:
        got = w == 1 ? k->range8(rows, x, n, l->first + b, (uint8_t)l->lo, (uint8_t)l->span) : w == 2 ? k->range16(rows, x, n, l->first + b, (uint16_t)l->lo, (uint16_t)l->span)
            : w == 4 ? k->range32(rows, x, n, l->first + b, (uint32_t)l->lo, (uint32_t)l->span) : k->range64(rows, x, n, l->first + b, l->lo, l->span);
        break;
    case WK_RANGE_F: got = w == 4 ? k->rangef4(rows, x, n, l->first + b, (float)l->flo, (float)l->fhi) : k->rangef8(rows, x, n, l->first + b, l->flo, l->fhi); break;
    case WK_MARK: got = k->mark(rows, x, n, l->first + b, w, l->yes, l->nyes); break;
    case WK_MINMAX: k->minmax(x, n, w, l->sign, &s->lo[p], &s->hi[p]); break;
    case WK_MINMAX_F: k->minmaxf(x, n, w, &s->flo[p], &s->fhi[p]); break;
    case WK_TOTAL: got = k->total(x, n, w); break;
    case WK_NONZERO: got = k->nonzero(x, n, w); break;
    case WK_TURNS: got = b ? k->turns(x - w, n + 1, w) : k->turns(x, n, w); break;      /* with the last number of the piece before */
    case WK_COUNT: {
        uint32_t c[256] = {0};
        k->count(c, x, n);
        for (int q = 0; q < 256; q++) if (c[q]) v9_atomic_fetch_add_u64(&l->count[q], c[q]);
        break;
    }
    case WK_UTF8: { const uint64_t from = wk_char(l, b), to = wk_char(l, b + n); if (to > from && !k->utf8(l->x + from, to - from)) v9_atomic_store_i32(&s->bad, 1); break; }
    case WK_ADD: k->add(l->out + b * w, x, n, w, l->lo); break;
    case WK_TIMES: k->times(l->out + b * w, x, l->y + b * l->yw, n, w, l->yw); break;
    case WK_PATCH: k->patch(l->out + b * w, x, l->y + b * l->yw, n, w, l->yw, l->lo); break;
    case WK_RESIZE: k->resize(l->out + b * l->yw, l->yw, x, n, w); break;
    case WK_SCALE: k->scale(l->out + b * w, l->x + b * 8, n, l->by, w); break;
    case WK_CORRECT: k->correct(l->out + b, x, l->y, n); break;
    default: break;
    }
    s->got[p] = got;
}
int wk_loop(WkLoop *l, char *err, size_t errlen) {
    VU_ERR;
    static const uint8_t widths[] = {                                /* bit w: numbers of w bytes. The kernels test nothing */
        [WK_RANGE] = 0x16, [WK_RANGE_F] = 0x10, [WK_MARK] = 0x16, [WK_MINMAX] = 0x16, [WK_MINMAX_F] = 0x10, [WK_TOTAL] = 0x16, [WK_NONZERO] = 0x16, [WK_TURNS] = 0x16, [WK_COUNT] = 2,
        [WK_UTF8] = 2, [WK_ADD] = 0x16, [WK_TIMES] = 0x16, [WK_PATCH] = 0x16, [WK_RESIZE] = 0x16, [WK_SCALE] = 0x10, [WK_CORRECT] = 2};
    static const uint32_t eight = 1u << WK_RANGE | 1u << WK_RANGE_F | 1u << WK_MINMAX | 1u << WK_MINMAX_F | 1u << WK_NONZERO | 1u << WK_TURNS | 1u << WK_ADD | 1u << WK_TIMES | 1u << WK_PATCH
        | 1u << WK_RESIZE | 1u << WK_SCALE;                          /* those that take 8 bytes too */
    if (!l || l->kind < WK_RANGE || l->kind > WK_CORRECT) return vu_fail(err, errlen, VU_E_ARG, "no such loop");
    const int kind = l->kind, y8 = l->yw == 1 || l->yw == 2 || l->yw == 4 || l->yw == 8;
    if (l->w == 8 ? !(eight >> kind & 1) : l->w > 4 || !(widths[kind] >> l->w & 1)) return vu_fail(err, errlen, VU_E_ARG, "this loop does not take numbers of %u bytes", l->w);
    if ((l->n && !l->x) || (kind <= WK_MARK && !l->rows) || (kind == WK_MARK && l->nyes && !l->yes) || (kind == WK_COUNT && !l->count) || (kind >= WK_ADD && !l->out)
        || ((kind == WK_TIMES || kind == WK_PATCH) && (!l->y || !y8 || l->yw > l->w)) || (kind == WK_RESIZE && !y8) || (kind == WK_CORRECT && !l->y))
        return vu_fail(err, errlen, VU_E_ARG, "the loop has not all that it needs");
    if (l->n > UINT64_MAX / 16) return vu_fail(err, errlen, VU_E_ARG, "too many numbers");
    l->found = kind == WK_UTF8;
    if (!l->n) {
        if (kind == WK_MINMAX) return vu_fail(err, errlen, VU_E_ARG, "no numbers have no smallest one");
        if (kind == WK_MINMAX_F) { l->flo = INFINITY; l->fhi = -INFINITY; }
        return VU_OK;
    }
    WkLoops *s = (WkLoops *)calloc(1, sizeof *s);
    if (!s) return vu_fail(err, errlen, VU_E_LIMIT, "no memory");
    s->l = l; s->k = vk();
    s->piece = (l->n + WK_PIECES - 1) / WK_PIECES;
    s->piece = (s->piece < 65536 ? 65536 : s->piece + 7) & ~(uint64_t)7;
    const uint64_t np = (l->n + s->piece - 1) / s->piece, bytes = l->n * (kind == WK_SCALE ? 8 : l->w);
    w5_map(l->threads > 0 ? threads_for(l->threads) : bytes < 1u << 20 ? 1 : threads_for(0), np, wk_loop_piece, s);
    if (kind <= WK_MARK) for (uint64_t p = 0; p < np; p++) {         /* the rows of all pieces, one behind the other. Nothing moves to the right */
        memmove(l->rows + l->found, l->rows + p * s->piece + 8 * p, (size_t)s->got[p] * 8);
        l->found += s->got[p];
    }
    if (kind == WK_TOTAL || kind == WK_NONZERO || kind == WK_TURNS) for (uint64_t p = 0; p < np; p++) l->found += s->got[p];
    if (kind == WK_UTF8) l->found = !s->bad;
    if (kind == WK_MINMAX) for (uint64_t p = 0; p < np; p++) {
        if (!p || (l->sign ? (int64_t)s->lo[p] < (int64_t)l->lo : s->lo[p] < l->lo)) l->lo = s->lo[p];
        if (!p || (l->sign ? (int64_t)s->hi[p] > (int64_t)l->hi : s->hi[p] > l->hi)) l->hi = s->hi[p];
    }
    if (kind == WK_MINMAX_F) for (uint64_t p = 0; p < np; p++) { if (!p || s->flo[p] < l->flo) l->flo = s->flo[p]; if (!p || s->fhi[p] > l->fhi) l->fhi = s->fhi[p]; }
    free(s);
    return VU_OK;
}

/* ================================================================ 5. reads, writes and the rest */

/* the functions of vcol.h say 0 or -1 and a message: the class is in the message */
static int64_t wk_said(int bad, const char *err) { if (!bad) return 0; const int c = vu_classify(0, err); return c < 0 ? c : VU_E_OTHER; }
static int64_t wk_read(const WkCall *c, char *err, size_t errlen) {
    W5Many *s = c->version ? w5set_open_at(c->path, 2, c->version, err, errlen) : w5set_open(c->path, 2, err, errlen);
    if (!s) return wk_said(1, err);
    const uint64_t rows = w5set_rows(s), n = c->count ? c->count : c->start < rows ? rows - c->start : 0;
    if (c->op == WK_READ && w5set_read_columns(s, c->cols, c->nc, c->start, n, c->threads, c->outs, err, errlen)) { w5set_close(s); return wk_said(1, err); }
    *(W5Many **)c->out = s;                                          /* it stays open: names of labels in the values belong to it */
    return (int64_t)(c->op == WK_READ ? n : rows);
}
/* a command on a database ends when its task is cancelled, unless the handle has a flag of its own */
static const volatile int *wk_db_stop(Vdb *d) { const volatile int *was = d->stop; if (!was) d->stop = wk_stop_flag(); return was; }

static int64_t wk_do_call(void *ctx, char *err, size_t errlen) {
    const WkCall *c = (const WkCall *)ctx;
    W5Many *s = (W5Many *)c->h; Vdb *d = (Vdb *)c->h; W5StreamWriter *sw = (W5StreamWriter *)c->h; VptSet *v = (VptSet *)c->h;
#define WK_SAID(x) wk_said((x) != 0, err)
    switch (c->op) {
    case WK_LOOP: return wk_loop(c->loop, err, errlen);
    case WK_OPEN: case WK_READ: return wk_read(c, err, errlen);
    case WK_COLUMNS: return WK_SAID(w5set_read_columns(s, c->cols, c->nc, c->start, c->count, c->threads, c->outs, err, errlen));
    case WK_RANGES: return WK_SAID(w5set_read_ranges(s, c->cols, c->nc, c->ranges, c->nrows, c->threads, c->outs, err, errlen));
    case WK_TAKE: return WK_SAID(w5set_take(s, c->cols, c->nc, c->rows, c->nrows, c->outs, err, errlen));
    case WK_FILTER: return WK_SAID(w5set_filter(s, c->preds, c->n, c->all, c->found, c->nfound, err, errlen));
    case WK_FIND_MANY: return WK_SAID(w5set_find_many(s, c->cols[0], c->in, c->found, c->ends, err, errlen));
    case WK_VERIFY: return WK_SAID(w5set_verify(s, err, errlen));
    case WK_CARD: return WK_SAID(w5set_card_read(s, c->cols[0], c->start, c->count, (W5Card *)c->out, err, errlen));
    case WK_SCAN_NEXT: { const int r = w5scan_next((W5Scan *)c->sub, c->outs, c->nfound, err, errlen); return r < 0 ? wk_said(1, err) : r; }
    case WK_BLOB_READ: { const int64_t r = w5blob_read((W5Blob *)c->sub, (uint8_t *)c->out, c->count, err, errlen); return r < 0 ? wk_said(1, err) : r; }
    case WK_CLOSE: w5set_close(s); return 0;
    case WK_WRITE: return WK_SAID(w5_write(c->path, c->in, c->n, c->w, err, errlen));
    case WK_APPEND: return WK_SAID(w5_append(c->path, c->in, c->n, c->w, c->nfound, err, errlen));
    case WK_APPEND_COLUMNS: return WK_SAID(w5_append_columns(c->path, c->in, c->n, c->w, c->nfound, err, errlen));
    case WK_UPDATE: return WK_SAID(w5_update(c->path, c->start, c->in, c->n, c->w, err, errlen));
    case WK_UPDATE_ROWS: return WK_SAID(w5_update_rows(c->path, c->rows, c->nrows, c->in, c->n, c->w, err, errlen));
    case WK_DELETE: return WK_SAID(w5_delete(c->path, c->start, c->count, c->w, err, errlen));
    case WK_DELETE_ROWS: return WK_SAID(w5_delete_rows(c->path, c->rows, c->nrows, c->w, err, errlen));
    case WK_UPSERT: return WK_SAID(w5_upsert(c->path, c->text, c->in, c->n, c->w, err, errlen));
    case WK_APPLY: return WK_SAID(w5_apply(c->path, c->ops, c->n, c->w, err, errlen));
    case WK_DROP_COLUMNS: return WK_SAID(w5_drop_columns(c->path, c->names, c->n, c->w, err, errlen));
    case WK_RENAME_COLUMN: return WK_SAID(w5_rename_column(c->path, c->text, c->to, err, errlen));
    case WK_COMPACT: return WK_SAID(w5_compact(c->path, c->w, err, errlen));
    case WK_RESTORE: return WK_SAID(w5_restore(c->path, c->version, c->text, c->w, err, errlen));
    case WK_DROP_VERSIONS: return WK_SAID(w5_versions_drop(c->path, c->version, c->w, err, errlen));
    case WK_CLEAN: return cln_file(c->path, err, errlen);
    case WK_FEC_ADD: return WK_SAID(w5_fec_add(c->path, (uint8_t)c->what, err, errlen));
    case WK_FEC_REPAIR: { uint32_t n = 0; return w5_fec_repair(c->path, c->all, &n, err, errlen) ? wk_said(1, err) : (int64_t)n; }
    case WK_PUSH: return WK_SAID(w5sw_push(sw, c->in, c->n, err, errlen));
    case WK_PUSH_ROWS: return WK_SAID(w5sw_push_rows(sw, c->rows, c->nrows, c->in, c->n, err, errlen));
    case WK_FLUSH: return WK_SAID(w5sw_flush(sw, err, errlen));
    case WK_FINISH: return WK_SAID(w5sw_finish(sw, c->nfound, err, errlen));
    case WK_DB_OPEN: return vdb_open(c->path, c->opt, (Vdb **)c->out, err, errlen);
    case WK_DB_EXEC: case WK_DB_DOC: case WK_DB_CHANGE: case WK_DB_DO: {
        const volatile int *was = wk_db_stop(d);
        const int64_t r = c->op == WK_DB_EXEC ? vdb_exec(d, c->text, c->cells, c->n, NULL, (VdbResult **)c->out, err, errlen)
            : c->op == WK_DB_DOC ? vdb_doc(d, c->text, c->count, (WJBuf *)c->out, err, errlen) : c->op == WK_DB_CHANGE ? vdb_change(d, c->text, c->ops, c->n, err, errlen)
            : vdb_do(d, c->what, c->text, c->to, (WJBuf *)c->out, err, errlen);
        d->stop = was;
        return r;
    }
    case WK_DB_CLOSE: return vdb_close(d, err, errlen);
    case WK_DB_BACKUP: return vdb_backup(c->path, c->to, err, errlen);
    case WK_DB_MOVE: return vdb_move(c->path, c->to, err, errlen);
    case WK_DB_IMPORT: return vdb_import(c->text, c->path, c->conv, (WJBuf *)c->out, err, errlen);
    case WK_DB_EXPORT: return vdb_export(c->path, c->to, c->conv, (WJBuf *)c->out, err, errlen);
    case WK_SET_APPEND: return vpt_append(v, c->table, c->in, c->n, c->w, err, errlen);
    case WK_SET_UPDATE: return vpt_update(v, c->table, c->start, c->in, c->n, c->w, err, errlen);
    case WK_SET_DELETE: return vpt_delete(v, c->table, c->rows, c->nrows, c->w, err, errlen);
    case WK_SET_READ: return vpt_read_ids(v, c->table, c->names, c->n, c->start, c->count, c->threads, (VptRead *)c->out, err, errlen);
    case WK_SET_CLEAN: return vpt_clean(v, err, errlen);
    case WK_COPY: return vu_copy(c->path, c->to, c->what, err, errlen);
    case WK_CHECK: return vu_check_ends(c->path, err, errlen);
    case WK_DIGEST: return vu_digest(c->path, (char *)c->out, c->nfound, err, errlen);
    case WK_SIGN: { char at[PATH_MAX + 8]; return WK_SAID(w5_sign(c->path, c->text, c->to, c->pass, at, sizeof at, err, errlen)); }
    case WK_CHECK_SIGN: return WK_SAID(w5_check_sig(c->path, c->text, c->to, (char *)c->out, err, errlen));
    case WK_SEAL: return WK_SAID(w5_seal(c->path, c->to, c->secret, err, errlen));
    case WK_UNSEAL: return WK_SAID(w5_unseal(c->path, c->to, c->secret, err, errlen));
    default: return vu_fail(err, errlen, VU_E_ARG, "no such task");
    }
#undef WK_SAID
}

/* what an op needs, and its line. H: a handle, P: path in no line, W: path and its line, T: path and to, in the line of to; w: it may wait; o: out, t: text, c: cols, s: sub, 2: to, l: loop, d: a
 * database, k: secret, g: a graphics card, v: outs, f: nfound. A new op without a line in this table is refused */
static const char *const wk_needs[] = {
    [WK_LOOP] = "l", [WK_OPEN] = "Po", [WK_READ] = "Pocv", [WK_COLUMNS] = "Hcv", [WK_RANGES] = "Hcv", [WK_TAKE] = "Hcv", [WK_FILTER] = "Hf", [WK_FIND_MANY] = "Hc", [WK_VERIFY] = "H",
    [WK_CARD] = "Hcog", [WK_SCAN_NEXT] = "Hsvf", [WK_BLOB_READ] = "Hso", [WK_CLOSE] = "H", [WK_WRITE] = "Ww", [WK_APPEND] = "Ww", [WK_APPEND_COLUMNS] = "Ww", [WK_UPDATE] = "Ww",
    [WK_UPDATE_ROWS] = "Ww", [WK_DELETE] = "Ww", [WK_DELETE_ROWS] = "Ww", [WK_UPSERT] = "Wwt", [WK_APPLY] = "Ww", [WK_DROP_COLUMNS] = "Ww", [WK_RENAME_COLUMN] = "Wwt2", [WK_COMPACT] = "Ww",
    [WK_RESTORE] = "Ww", [WK_DROP_VERSIONS] = "Ww", [WK_CLEAN] = "Ww", [WK_FEC_ADD] = "Ww", [WK_FEC_REPAIR] = "Ww", [WK_PUSH] = "Hw", [WK_PUSH_ROWS] = "Hw", [WK_FLUSH] = "Hw",
    [WK_FINISH] = "Hw", [WK_DB_OPEN] = "Pwo", [WK_DB_EXEC] = "Hwdto", [WK_DB_DOC] = "Hwdto", [WK_DB_CHANGE] = "Hwdt", [WK_DB_DO] = "Hwd", [WK_DB_CLOSE] = "Hwd", [WK_DB_BACKUP] = "Pw2",
    [WK_DB_IMPORT] = "Wwto", [WK_DB_EXPORT] = "Pw2o", [WK_SET_APPEND] = "Hw", [WK_SET_UPDATE] = "Hw", [WK_SET_DELETE] = "Hw", [WK_SET_READ] = "Ho", [WK_SET_CLEAN] = "Hw", [WK_COPY] = "Tw2",
    [WK_CHECK] = "P", [WK_DIGEST] = "Pof", [WK_SIGN] = "Wwt", [WK_CHECK_SIGN] = "Pto", [WK_SEAL] = "Ww2k", [WK_UNSEAL] = "Pw2k", [WK_DB_MOVE] = "Ww2"};

/* ---- copies of what goes in. keep: everything that was taken */
typedef struct { WkCall c; W5Write w; VdbOpt opt; VdbConvert conv; W5Write cw; W5Scope scope; W5Keep keep; } WkOwn;
static void wk_own_end(void *p) { WkOwn *o = (WkOwn *)p; if (o->c.pass) OPENSSL_cleanse((void *)(uintptr_t)o->c.pass, strlen(o->c.pass)); w5b_keep_free(&o->keep); free(o); }
static const void *wk_dup(WkOwn *o, const void *p, uint64_t n) {     /* NULL stays NULL */
    if (!p) return NULL;
    void *q = kalloc(&o->keep, (size_t)n + 1);
    if (n) memcpy(q, p, (size_t)n);
    ((uint8_t *)q)[n] = 0;
    return q;
}
static const char *wk_dups(WkOwn *o, const char *s) { return (const char *)wk_dup(o, s, s ? strlen(s) : 0); }
static const char *const *wk_dup_names(WkOwn *o, const char *const *l, uint32_t n) {
    if (!l) return NULL;
    const char **q = (const char **)kalloc(&o->keep, (n + 1ull) * sizeof *q);
    for (uint32_t k = 0; k < n; k++) q[k] = wk_dups(o, l[k]);
    return q;
}
/* the library says what is wrong with columns that lack their values, but a copy must not read them */
static int wk_in_whole(const W5In *c) {
    if (!c->rows) return 1;
    switch (c->kind) {
    case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: return c->values != NULL;
    case W5I_CHAR: return c->codes != NULL;
    case W5I_BYTES: return c->nw ? c->values != NULL : c->ends && (c->bytes || !c->ends[c->rows - 1]);
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: for (uint32_t k = 0; k < c->nfield; k++) if (!c->field || c->field[k].rows != c->rows || !wk_in_whole(&c->field[k])) return 0; return c->nfield > 0;
    case W5I_LABELS: case W5I_ENUM: return c->codes && (!c->nlevels || c->lends);
    case W5I_ARRAY: return c->arr.shape || c->arr.shapes || !c->arr.ndim;
    case W5I_CLIPS: return (c->arr.shape || c->arr.shapes || !c->arr.ndim) && (c->audio.shape || c->audio.shapes || !c->audio.ndim);
    case W5I_TREE: return c->tree && c->ends;
    case W5I_GRAPH: return c->graph != NULL;
    case W5I_MACHINE: return c->machine != NULL;
    case W5I_CODE: return c->code != NULL;
    default: return c->ends && (c->bytes || !c->ends[c->rows - 1]);
    }
}
static int wk_size_in(const W5In *in, uint32_t n, uint64_t *size) {
    for (uint32_t k = 0; in && k < n; k++) { if (!wk_in_whole(&in[k])) return -1; *size += in_bytes(&in[k]) + in[k].rows / 4 + 256; }
    return 0;
}
static int wk_dup_in(WkOwn *o, const W5In **in, uint32_t n, char *err, size_t errlen) {
    if (!*in) return 0;
    W5In *q = (W5In *)kalloc(&o->keep, (n + 1ull) * sizeof *q);
    for (uint32_t k = 0; k < n; k++) if (w5b_copy(&(*in)[k], &q[k], &o->keep, err, errlen)) return -1;
    *in = q;
    return 0;
}
static void wk_dup_write(WkOwn *o, W5Write *w, W5Scope *scope, uint64_t rows) {      /* w: a copy already, whose pointers are still those of the caller */
    w->cluster_by = (const uint8_t *)wk_dup(o, w->cluster_by, w->cluster_len);
    w->scope_name = wk_dups(o, w->scope_name); w->version_label = wk_dups(o, w->version_label);
    w->seed = (const uint8_t *)wk_dup(o, w->seed, 16);
    w->order = (const uint64_t *)wk_dup(o, w->order, rows * 8);
    w->hash_dir = wk_dup_names(o, w->hash_dir, w->nhash_dir);
    if (w->ext) {
        W5Ext *e = (W5Ext *)(uintptr_t)wk_dup(o, w->ext, w->next * sizeof *e);
        for (uint32_t k = 0; k < w->next; k++) { e[k].name = (const uint8_t *)wk_dup(o, e[k].name, e[k].name_len); e[k].data = (const uint8_t *)wk_dup(o, e[k].data, e[k].len); }
        w->ext = e;
    }
    if (w->events) {
        W5Event *e = (W5Event *)(uintptr_t)wk_dup(o, w->events, w->nevents * sizeof *e);
        for (uint32_t k = 0; k < w->nevents; k++) e[k].name = (const uint8_t *)wk_dup(o, e[k].name, e[k].name_len);
        w->events = e;
    }
    if (w->scope) {
        *scope = *w->scope;
        W5ScopePart *p = (W5ScopePart *)(uintptr_t)wk_dup(o, scope->parts, scope->nparts * sizeof *p);
        for (uint32_t k = 0; p && k < scope->nparts; k++) {
            p[k].rows = (const uint64_t *)wk_dup(o, p[k].rows, p[k].nrows * 8);
            p[k].cols = wk_dup_names(o, p[k].cols, p[k].ncols);
            W5ScopeTest *t = (W5ScopeTest *)(uintptr_t)wk_dup(o, p[k].tests, p[k].ntests * sizeof *t);
            for (uint32_t q = 0; t && q < p[k].ntests; q++) {
                t[q].col = wk_dups(o, t[q].col);
                t[q].val = (const uint8_t *)wk_dup(o, t[q].val, t[q].val_len); t[q].val2 = (const uint8_t *)wk_dup(o, t[q].val2, t[q].val2_len);
            }
            p[k].tests = t;
        }
        scope->parts = p; w->scope = scope;
    }
}
/* what stands behind the pointers of a call; n counts different things for different ones */
static int wk_dup_call(WkOwn *o, char *err, size_t errlen) {
    WkCall *c = &o->c;
    const uint32_t nin = c->op == WK_FIND_MANY ? 1 : c->n;
    const uint64_t nrows = c->op == WK_RANGES ? 0 : c->nrows;
    if (wk_dup_in(o, &c->in, nin, err, errlen)) return -1;
    c->cols = (const uint32_t *)wk_dup(o, c->cols, (uint64_t)c->nc * 4);
    c->rows = (const uint64_t *)wk_dup(o, c->rows, nrows * 8);
    c->ranges = (const W5Range *)wk_dup(o, c->ranges, c->op == WK_RANGES ? c->nrows * sizeof *c->ranges : 0);
    c->names = wk_dup_names(o, c->names, c->n);
    c->secret = (const uint8_t *)wk_dup(o, c->secret, 32);
    if (c->ops) {
        W5Op *q = (W5Op *)(uintptr_t)wk_dup(o, c->ops, c->n * sizeof *q);
        for (uint32_t k = 0; k < c->n; k++) {
            q[k].rows = (const uint64_t *)wk_dup(o, q[k].rows, q[k].nrows * 8);
            q[k].key = wk_dups(o, q[k].key);
            if (wk_dup_in(o, &q[k].in, q[k].ncols, err, errlen)) return -1;
        }
        c->ops = q;
    }
    if (c->preds) {
        W5Pred *q = (W5Pred *)(uintptr_t)wk_dup(o, c->preds, c->n * sizeof *q);
        for (uint32_t k = 0; k < c->n; k++) { q[k].val = (const uint8_t *)wk_dup(o, q[k].val, q[k].val_len); q[k].val2 = (const uint8_t *)wk_dup(o, q[k].val2, q[k].val2_len); }
        c->preds = q;
    }
    if (c->cells) {
        VdbCell *q = (VdbCell *)(uintptr_t)wk_dup(o, c->cells, c->n * sizeof *q);
        for (uint32_t k = 0; k < c->n; k++) q[k].p = (const char *)wk_dup(o, q[k].p, q[k].p ? q[k].n : 0);
        c->cells = q;
    }
    wk_dup_write(o, &o->w, &o->scope, c->in && nin ? c->in[0].rows : 0);
    if (c->conv) {
        o->conv = *c->conv;
        o->conv.database = wk_dups(o, o->conv.database); o->conv.target = wk_dups(o, o->conv.target); o->conv.tables = wk_dup_names(o, o->conv.tables, o->conv.ntables);
        if (o->conv.w) {                                             /* a dump has no scope and no order of rows */
            o->cw = *o->conv.w; o->cw.scope = NULL; o->cw.order = NULL;
            wk_dup_write(o, &o->cw, NULL, 0);
            o->conv.w = &o->cw;
        }
        c->conv = &o->conv;
    }
    return 0;
}
int wk_call(const WkCall *c, WkTask **out, char *err, size_t errlen) {
    VU_ERR;
    if (out) *out = NULL;
    WkJob j = {0};
    if (c) { j.flags = c->flags; j.group = c->group; j.done = c->done; j.tag = c->tag; j.order = c->order; j.priority = c->priority; }
    if (c && c->op == WK_FN) {
        j.fn = c->fn; j.ctx = c->ctx; j.file = c->h ? NULL : c->path; j.handle = c->h;
        return wk_begin(&j, NULL, NULL, out, err, errlen);
    }
    const char *need = c && c->op > 0 && (size_t)c->op < sizeof wk_needs / sizeof *wk_needs ? wk_needs[c->op] : NULL;
    if (!need) return vu_fail(err, errlen, VU_E_ARG, "no such task");
    const Vdb *db = NULL;
    int ok = 1;
    for (const char *p = need; *p; p++) switch (*p) {
        case 'H': ok &= c->h != NULL; j.handle = c->h; break;
        case 'P': ok &= c->path != NULL; break;
        case 'W': ok &= c->path != NULL; j.file = c->path; break;
        case 'T': ok &= c->path != NULL; j.file = c->to; break;
        case 'w': j.flags |= WK_WAITS; break;
        case 'g': j.flags |= WK_ON_CARD; break;
        case 'd': db = (const Vdb *)c->h; break;
        case 'o': ok &= c->out != NULL; break;
        case 't': ok &= c->text != NULL; break;
        case '2': ok &= c->to != NULL; break;
        case 'c': ok &= c->cols != NULL && c->nc > 0; break;
        case 'v': ok &= c->outs != NULL; break;
        case 'f': ok &= c->nfound != NULL; break;
        case 's': ok &= c->sub != NULL; break;
        case 'l': ok &= c->loop != NULL; break;
        case 'k': ok &= c->secret != NULL; break;
        default: break;
    }
    if ((c->op == WK_FILTER || c->op == WK_FIND_MANY) && !c->found) ok = 0;
    if (c->op == WK_FIND_MANY && (!c->ends || !c->in)) ok = 0;
    if (!ok) return vu_fail(err, errlen, VU_E_ARG, "the task has not all that it needs");
    uint64_t size = sizeof(WkOwn) + 256;
    if (!(c->flags & WK_BORROW)) {
        int bad = wk_size_in(c->in, c->op == WK_FIND_MANY ? 1 : c->n, &size);
        for (uint32_t k = 0; c->ops && k < c->n && !bad; k++) { bad = wk_size_in(c->ops[k].in, c->ops[k].ncols, &size); size += c->ops[k].nrows * 8; }
        if (bad) return vu_fail(err, errlen, VU_E_ARG, "a column has no values");
        size += c->nrows * 16;
        wk_look();
        WK_LOCK();
        const int full = wk.live > wk.back && (size > wk.may || wk.bytes > wk.may - size);      /* before the copy is made, not after */
        WK_UNLOCK();
        if (full) return vu_fail(err, errlen, VU_E_BUSY, "what waits has all the memory it may have now: try again when some tasks are done");
    }
    WkOwn *o = (WkOwn *)calloc(1, sizeof *o);
    if (!o) return vu_fail(err, errlen, VU_E_LIMIT, "no memory for a task");
    o->c = *c;
    if (c->w) o->w = *c->w; else w5_write_defaults(&o->w);
    o->c.w = &o->w;
    if (c->opt) { o->opt = *c->opt; o->c.opt = &o->opt; }
    o->c.path = wk_dups(o, c->path); o->c.to = wk_dups(o, c->to); o->c.pass = wk_dups(o, c->pass);
    o->c.text = c->op == WK_DB_DOC ? (const char *)wk_dup(o, c->text, c->count) : wk_dups(o, c->text);
    if (!(c->flags & WK_BORROW) && wk_dup_call(o, err, errlen)) { wk_own_end(o); return VU_E_ARG; }
    j.fn = wk_do_call; j.ctx = o; j.bytes = size;
    const int rc = wk_begin(&j, db, wk_own_end, out, err, errlen);
    if (rc) wk_own_end(o);
    return rc;
}
int64_t wk_do(const WkCall *c, char *err, size_t errlen) {
    VU_ERR;
    WkTask *t = NULL;
    if (!c) return vu_fail(err, errlen, VU_E_ARG, "no task");
    WkCall own = *c;
    own.flags |= WK_BORROW;                                          /* the caller waits here: nothing changes meanwhile */
    int64_t rc = wk_call(&own, &t, err, errlen);
    if (rc) return rc;
    rc = wk_wait(t, WK_FOREVER, err, errlen);
    if (rc == WK_GONE || (rc == VU_E_ARG && !wk_poll(t))) {          /* this task was cancelled, or must not wait: what c points to is needed until the other one is done */
        WK_LOCK();
        wk_end_one(t);
        while (t->state != WS_DONE) wk_sleep(t, &t->sleepers, 0);
        WK_UNLOCK();
    }
    wk_free(t);
    return rc;
}
uint32_t wk_batch(const WkCall *c, uint32_t n, char *err, size_t errlen) {
    VU_ERR;
    for (uint32_t k = 0; k < n; k++) if (wk_call(&c[k], NULL, err, errlen)) return k;
    return n;
}
