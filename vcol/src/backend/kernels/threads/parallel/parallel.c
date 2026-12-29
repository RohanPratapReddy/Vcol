/* kernels/threads/parallel/parallel.c: see parallel.h. Part of vcol.c, which includes it. */

typedef struct Job {
    void (*f)(uint64_t, void *); void *ctx; uint64_t n;
    uint64_t next;                                                   /* atomic: the piece that nobody has */
    int most, in, let;                                               /* helpers it may have, helpers inside it now, what they may use (threads_let) */
    uint64_t change;                                                 /* change_here of its owner */
    struct Job *outer, *link;                                        /* the job around all of these (itself, when there is none); the job before it in the list */
    int all, room;                                                   /* outer only: helpers in it and in all jobs inside it, and how many that may be */
    pthread_cond_t left;
} Job;

static struct { pthread_mutex_t lock; pthread_cond_t work; Job *jobs; int n, stop; pthread_t t[THREADS_MOST]; } pool = {.lock = PTHREAD_MUTEX_INITIALIZER, .work = PTHREAD_COND_INITIALIZER};
static V9_THREAD_LOCAL Job *job_around;                              /* the outer job this thread works in */

static inline void job_do(Job *j) { for (uint64_t k; (k = v9_atomic_fetch_add_u64(&j->next, 1)) < j->n;) j->f(k, j->ctx); }
static inline Job *job_open(void) {                                  /* one that has pieces left and room for a helper; the lock is held */
    for (Job *j = pool.jobs; j; j = j->link) if (j->in < j->most && j->outer->all < j->outer->room && v9_atomic_load_u64(&j->next) < j->n) return j;
    return NULL;
}
static void *pool_thread(void *unused) {
    (void)unused;
    pthread_mutex_lock(&pool.lock);
    while (!pool.stop) {
        Job *j = job_open();
        if (!j) { pthread_cond_wait(&pool.work, &pool.lock); continue; }
        Job *const o = j->outer;
        j->in++; o->all++;
        pthread_mutex_unlock(&pool.lock);
        job_around = o; threads_here = j->let; change_here = j->change;
        job_do(j);
        job_around = NULL; threads_here = 0; change_here = 0;
        pthread_mutex_lock(&pool.lock);
        o->all--;
        if (!--j->in) pthread_cond_signal(&j->left);                 /* j lives until its owner has seen this, and o longer than j */
        if (pool.jobs) pthread_cond_signal(&pool.work);              /* o has room for a helper again */
    }
    pthread_mutex_unlock(&pool.lock);
    return NULL;
}
#ifndef _WIN32
static void pool_forked(void) { pthread_mutex_init(&pool.lock, NULL); pthread_cond_init(&pool.work, NULL); pool.jobs = NULL; pool.n = 0; pool.stop = 0; job_around = NULL; }      /* the threads are not in the child */
static void pool_watch(void) { pthread_atfork(NULL, NULL, pool_forked); }
/* the library is unloaded, or the program ends: nobody may sleep in code that goes away. With a job still running they are left alone */
__attribute__((destructor)) static void pool_end(void) {
    pthread_mutex_lock(&pool.lock);
    const int n = pool.jobs ? 0 : pool.n;
    if (n) { pool.stop = 1; pthread_cond_broadcast(&pool.work); }
    pthread_mutex_unlock(&pool.lock);
    for (int k = 0; k < n; k++) pthread_join(pool.t[k], NULL);
    if (n) { pool.n = 0; pool.stop = 0; }
}
#endif
static inline void pool_grow(int n) {                                /* the lock is held */
    if (pool.n >= n) return;
#ifndef _WIN32
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, pool_watch);
    sigset_t all, was;                                               /* signals of the program are for its own threads; what the processor reports about a thread itself stays */
    sigfillset(&all); sigdelset(&all, SIGSEGV); sigdelset(&all, SIGBUS); sigdelset(&all, SIGFPE); sigdelset(&all, SIGILL); sigdelset(&all, SIGABRT); sigdelset(&all, SIGTRAP);
    pthread_sigmask(SIG_SETMASK, &all, &was);
#endif
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8u << 20);
    while (pool.n < n && !pthread_create(&pool.t[pool.n], &at, pool_thread, NULL)) pool.n++;
    pthread_attr_destroy(&at);
#ifndef _WIN32
    pthread_sigmask(SIG_SETMASK, &was, NULL);
#endif
}
void w5_map(int threads, uint64_t n, void (*f)(uint64_t, void *), void *ctx) { w5_map_room(threads, 0, n, f, ctx); }
static void w5_map_room(int threads, int room, uint64_t n, void (*f)(uint64_t, void *), void *ctx) {
    if (threads > THREADS_MOST) threads = THREADS_MOST;
    if (room > THREADS_MOST) room = THREADS_MOST;
    if ((uint64_t)(threads > 0 ? threads : 1) > n) threads = (int)n;
    if (threads <= 1) { for (uint64_t k = 0; k < n; k++) f(k, ctx); return; }
    Job j = {.f = f, .ctx = ctx, .n = n, .most = threads - 1, .room = (room > threads ? room : threads) - 1, .let = threads_here, .change = change_here};
    Job *const around = job_around;
    j.outer = around ? around : &j;
#if !defined(_WIN32) && !defined(__ANDROID__)
    int cancel; pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel);      /* the job lies on this stack */
#endif
    pthread_cond_init(&j.left, NULL);
    pthread_mutex_lock(&pool.lock);
    pool_grow(j.outer->room);
    j.link = pool.jobs; pool.jobs = &j;
    if (threads == 2) pthread_cond_signal(&pool.work); else pthread_cond_broadcast(&pool.work);
    pthread_mutex_unlock(&pool.lock);
    job_around = j.outer;
    job_do(&j);
    job_around = around;
    pthread_mutex_lock(&pool.lock);
    for (Job **p = &pool.jobs; *p; p = &(*p)->link) if (*p == &j) { *p = j.link; break; }
    while (j.in) pthread_cond_wait(&j.left, &pool.lock);
    pthread_mutex_unlock(&pool.lock);
    pthread_cond_destroy(&j.left);
#if !defined(_WIN32) && !defined(__ANDROID__)
    pthread_setcancelstate(cancel, NULL);
#endif
}

typedef struct { void (*fn)(void *, uint32_t, int); void *arg; uint32_t next, parts; } Work;
static void hand_job(uint64_t me, void *p) { Work *w = (Work *)p; for (uint32_t k; (k = v9_atomic_fetch_add_u32(&w->next, 1)) < w->parts;) w->fn(w->arg, k, (int)me); }
static inline void spread_work(int threads, uint32_t parts, void (*fn)(void *, uint32_t, int), void *arg) {
    Work w = {fn, arg, 0, parts};
    w5_map(threads, (uint64_t)(threads < 1 ? 1 : threads > THREADS_MOST ? THREADS_MOST : threads), hand_job, &w);      /* a hand that comes late finds nothing left */
}
