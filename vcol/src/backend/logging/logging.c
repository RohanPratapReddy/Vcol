/* logging.c: starting, stopping and the way of a record (see logging.h; design: .dmp/design/logging.md).
 *
 * vcol.c includes this file behind core/base.c, so that all modules after it can log; they do it with hooks.h. The database output needs vdb_ functions and is not
 * included from here: vcol.c includes logging/db/db.c by itself, behind db/db.c. Compiler and linker need nothing new.
 *
 * Locks, in this order: vlog_admin (start, stop, outputs), VlogState.lock (flush; in sync mode every record), VlogSinks.lock. No function of an output is called with anything
 * else held. Threads that write or flush are counted in vlog_busy before they look at the state, so stopping knows when the memory can go. */
#include "logging.h"
#include "../utils/os/os.h"
#include "levels/levels.c"
#include "format/format.c"
#include "errors/error.c"
#include "data/data.c"
#include "queue/queue.c"
#include "retention/retention.c"
#include "sinks/sink.c"
#include "warnings/warning.c"
#include "latency/latency.c"
#include "locks/lock.c"
#include "leaks/leak.c"
#include "race/race.c"
#include "crash/crash.c"
#include "audit/audit.c"
#include "audit/auto.c"
#include "telemetry/telemetry.c"
#include "telemetry/metrics.c"
#include "checks.c"

typedef struct {
    VlogQueue q;
    VlogSinks sinks;
    int sync, drop_oldest, by_env, pid;
    pthread_t thread;
    int stop;
    pthread_mutex_t lock; pthread_cond_t told;
    uint64_t want, done;                        /* tickets of flush: asked for; finished */
    int flush_failed, ended;
    uint64_t said_full, said_at;                /* drops that were reported */
    vcol_log_record batch[VLOG_BATCH];
    const vcol_log_record *list[VLOG_BATCH];
} VlogState;
static VlogState *vlog_state;                                          /* NULL: off */
static uint32_t vlog_busy;
static _Thread_local uint32_t vlog_pins;                               /* the share of this thread in vlog_busy */
static _Thread_local VlogState *vlog_building;                         /* vcol_log_init of this thread adds the first outputs */
static pthread_mutex_t vlog_admin = PTHREAD_MUTEX_INITIALIZER;
char vlog_app[33] = "vcol";

static VlogState *vlog_pin(void) {
    vlog_pins++;
    __atomic_fetch_add(&vlog_busy, 1, __ATOMIC_SEQ_CST);
    VlogState *g = __atomic_load_n(&vlog_state, __ATOMIC_SEQ_CST);
    if (!g) { vlog_pins--; __atomic_fetch_sub(&vlog_busy, 1, __ATOMIC_SEQ_CST); }
    return g;
}
static void vlog_unpin(void) { vlog_pins--; __atomic_fetch_sub(&vlog_busy, 1, __ATOMIC_SEQ_CST); }
const VlogQueue *vlog_ring(void) { const VlogState *g = __atomic_load_n(&vlog_state, __ATOMIC_ACQUIRE); return g ? &g->q : NULL; }

#ifndef _WIN32
/* only the thread that forked lives on in the child. What it inherited is neither freed nor locked: other threads may have been in the middle of it. Only stores here */
static void vlog_forked(void) {
    static const pthread_mutex_t fresh = PTHREAD_MUTEX_INITIALIZER;
    __atomic_store_n(&vlog_state, NULL, __ATOMIC_RELAXED);
    __atomic_store_n(&vlog_running, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&vlog_busy, vlog_pins, __ATOMIC_RELAXED);
    vcol_log_all_off();
    memcpy(&vlog_admin, &fresh, sizeof fresh);
    vaud_forked();
}
static void vlog_fork_watch(void) { pthread_atfork(NULL, NULL, vlog_forked); }
#endif
static void vlog_watch_forks(void) {
#ifndef _WIN32
    static pthread_once_t watch = PTHREAD_ONCE_INIT;
    pthread_once(&watch, vlog_fork_watch);
#endif
}

static struct timespec vlog_until(uint32_t ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    return t;
}

/* ================================================================ 1. a record */

static void vlog_push(VlogState *g, const vcol_log_record *r) {
    int urgent = r->level >= VCOL_LVL_WARN;
    VLOG_ADD(emitted, 1);
    if (g->sync) {                                                     /* through the ring as well: a crash report reads the last records there */
        pthread_mutex_lock(&g->lock);
        if (vlog_queue_put(&g->q, r, 1) || !vlog_queue_take(&g->q, &g->batch[0])) g->batch[0] = *r;
        vlog_sinks_write(&g->sinks, g->list, 1);
        vlog_sinks_tick(&g->sinks);
        pthread_mutex_unlock(&g->lock);
        return;
    }
    if (vlog_queue_put(&g->q, r, urgent)) {
        vcol_log_record old;
        int in = 0;
        for (int k = 0; g->drop_oldest && !in && k < 8; k++) { if (vlog_queue_take(&g->q, &old)) VLOG_ADD(full, 1); in = !vlog_queue_put(&g->q, r, urgent); }
        if (!in) VLOG_ADD(full, 1);
    }
    vlog_queue_wake(&g->q, 0);
}
void vlog_write_va(const VlogPlace *at, const vcol_kv *kv, uint32_t n, const char *format, va_list ap) {
    if (vlog_inside) { VLOG_ADD(inside, 1); return; }
#ifdef _WIN32
    DWORD last = GetLastError();
#endif
    int e = errno;                                                     /* whoever logs may still want to look at it */
    vlog_inside = 1;
    VlogState *g = vlog_pin();
    if (g) {
        vcol_log_record r;
        vlog_record_start(&r, at);
        vlog_record_text(&r, format, ap);
        if (n) vcol_fields_put(&r, kv, n);
        vlog_push(g, &r);
        vlog_unpin();
    } else VLOG_ADD(late, 1);
    vlog_inside = 0;
    errno = e;
#ifdef _WIN32
    SetLastError(last);
#endif
}
void vlog_write_text(const VlogPlace *at, const vcol_kv *kv, uint32_t n, const char *format, ...) { va_list ap; va_start(ap, format); vlog_write_va(at, kv, n, format, ap); va_end(ap); }
static int vlog_wanted(int sub, int level) { return level >= VCOL_LVL_TRACE && level <= VCOL_LVL_FATAL && sub >= 0 && sub < VCOL_SUB_MOST && VCOL_LOG_ON(sub, level); }

void vcol_log_emit(int level, int sub, const char *file, uint32_t line, const char *func, const char *format, ...) {
    if (!vlog_wanted(sub, level) || !format) return;
    VlogPlace at = {level, sub, file, line, func, 0, 0};
    va_list ap;
    va_start(ap, format);
    vlog_write_va(&at, NULL, 0, format, ap);
    va_end(ap);
}
void vcol_log_fields_at(int level, int sub, const char *file, uint32_t line, const char *func, const char *msg, const vcol_kv *kv, uint32_t n) {
    if (!vlog_wanted(sub, level)) return;
    VlogPlace at = {level, sub, file, line, func, 0, 0};
    vlog_write_text(&at, kv, kv ? n : 0, "%s", msg ? msg : "");
}
void vcol_log_fields(int level, int sub, const char *msg, const vcol_kv *kv, uint32_t n) { vcol_log_fields_at(level, sub, NULL, 0, NULL, msg, kv, n); }

/* ================================================================ 2. the writer thread */

static void vlog_report_drops(VlogState *g) {                          /* at most once a second, and not through the queue that is full */
    uint64_t full = __atomic_load_n(&vlog_counts.full, __ATOMIC_RELAXED), now;
    if (full == g->said_full || (now = vlog_mono_ns()) - g->said_at < 1000000000ull) return;
    static const VlogPlace at = {VCOL_LVL_WARN, VCOL_SUB_LOG, __FILE__, __LINE__, "vlog_report_drops", 0, 0};
    vlog_record_start(&g->batch[0], &at);
    vlog_record_say(&g->batch[0], "%llu records were dropped: the queue was full", (unsigned long long)(full - g->said_full));
    vlog_sinks_write(&g->sinks, g->list, 1);
    g->said_full = full; g->said_at = now;
}
static void vlog_tell(VlogState *g, uint64_t ticket, int failed, int ended) {
    pthread_mutex_lock(&g->lock);
    g->done = ticket; g->flush_failed = failed; g->ended = ended;
    pthread_cond_broadcast(&g->told);
    pthread_mutex_unlock(&g->lock);
}
static void *vlog_writer(void *p) {
    VlogState *g = (VlogState *)p;
    uint64_t ticket = 0, target = 0, stop_at = 0;
    int flushing = 0;
#ifndef _WIN32
    sigset_t all;                                                      /* signals of the program are for its own threads; a crash in here is still one */
    sigfillset(&all);
    sigdelset(&all, SIGSEGV); sigdelset(&all, SIGBUS); sigdelset(&all, SIGFPE); sigdelset(&all, SIGILL); sigdelset(&all, SIGABRT);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
#endif
    vlog_inside = 1;
    for (;;) {
        uint32_t n = 0;
        if (v9_getpid() != g->pid) return NULL;                        /* a callback forked, and this is the child */
        vlog_counts_highest(vlog_queue_depth(&g->q));
        while (n < VLOG_BATCH && vlog_queue_take(&g->q, &g->batch[n])) n++;
        if (n) vlog_sinks_write(&g->sinks, g->list, n);
        vlog_report_drops(g);
        vlog_sinks_tick(&g->sinks);

        uint64_t want = __atomic_load_n(&g->want, __ATOMIC_ACQUIRE);
        if (!flushing && want != ticket) { flushing = 1; ticket = want; target = __atomic_load_n(&g->q.in, __ATOMIC_ACQUIRE); }
        if (flushing && __atomic_load_n(&g->q.out, __ATOMIC_ACQUIRE) >= target) {      /* what this thread took out was written above */
            int bad = vlog_sinks_flush(&g->sinks);
            vlog_tell(g, ticket, bad, 0);
            flushing = 0;
            continue;
        }
        if (__atomic_load_n(&g->stop, __ATOMIC_ACQUIRE)) {
            uint64_t now = vlog_mono_ns();
            if (!stop_at) stop_at = now + 5000000000ull;
            if ((!n && !vlog_queue_depth(&g->q)) || now > stop_at) break;
        }
        if (n) continue;
        if (vlog_queue_depth(&g->q)) v9_yield();                       /* a place is taken, but its record is not whole yet */
        else if (!flushing && !stop_at) vlog_queue_sleep(&g->q, 1000);
    }
    uint64_t left = vlog_queue_depth(&g->q);
    if (left) VLOG_ADD(late, left);
    vlog_sinks_close(&g->sinks);
    vcol_error_clear();
    vlog_tell(g, __atomic_load_n(&g->want, __ATOMIC_ACQUIRE), left != 0, 1);
    return NULL;
}

/* ================================================================ 3. start and stop */

static void vlog_state_free(VlogState *g) {
    vlog_queue_free(&g->q);
    pthread_cond_destroy(&g->told); pthread_mutex_destroy(&g->lock); pthread_mutex_destroy(&g->sinks.lock);
    free(g);
}
/* under vlog_admin. An output that hangs keeps its thread and the memory: a program that ends must not hang with it */
static void vlog_stop(void) {
    VlogState *g = __atomic_exchange_n(&vlog_state, NULL, __ATOMIC_SEQ_CST);
    if (!g) return;
    __atomic_store_n(&vlog_running, 0, __ATOMIC_RELAXED);
    vcol_log_all_off();
    uint64_t end = vlog_mono_ns() + 5000000000ull;
    while (__atomic_load_n(&vlog_busy, __ATOMIC_SEQ_CST) && vlog_mono_ns() < end) v9_sleep_ms(1);
    int alone = !__atomic_load_n(&vlog_busy, __ATOMIC_SEQ_CST);
    if (g->sync) {
        if (!alone) return;
        vlog_sinks_close(&g->sinks);
    } else {
        struct timespec until = vlog_until(7000);                      /* 5 seconds for the records, the rest to close */
        __atomic_store_n(&g->stop, 1, __ATOMIC_RELEASE);
        vlog_queue_wake(&g->q, 1);
        pthread_mutex_lock(&g->lock);
        while (!g->ended && pthread_cond_timedwait(&g->told, &g->lock, &until) != ETIMEDOUT) {}
        int ended = g->ended;
        pthread_mutex_unlock(&g->lock);
        if (!ended) return;
        pthread_join(g->thread, NULL);
        if (!alone) return;
    }
    vlog_state_free(g);
}
void vcol_log_shutdown(void) {
    if (vlog_inside) return;
    pthread_mutex_lock(&vlog_admin);
    vlog_inside = 1;
    vlog_stop();
    vlog_inside = 0;
    pthread_mutex_unlock(&vlog_admin);
}

static int vlog_start(const vcol_log_config *user, int by_env, char *err, size_t errlen) {
    vcol_log_config c;
    char why[160] = "";
    memset(&c, 0, sizeof c);
    if (user) {
        if (user->size < offsetof(vcol_log_config, app)) return vlog_say(err, errlen, VU_E_ARG, "size of the configuration is not set");
        memcpy(&c, user, user->size < sizeof c ? user->size : sizeof c);      /* a program made with an older header has fewer fields */
    }
    if (c.level < 0 || c.level > VCOL_LVL_OFF) return vlog_say(err, errlen, VU_E_ARG, "%d is not a level", c.level);
    if (c.queue_slots > 1u << 20) return vlog_say(err, errlen, VU_E_ARG, "a queue has at most %u places", 1u << 20);
    const char *app = c.app ? c.app : "vcol";
    size_t la = strlen(app);
    if (!la || la > 32) return vlog_say(err, errlen, VU_E_ARG, "the name of the program has 1 to 32 characters");
    for (size_t k = 0; k < la; k++) if (!((app[k] >= '0' && app[k] <= '9') || (app[k] >= 'A' && app[k] <= 'Z') || (app[k] >= 'a' && app[k] <= 'z') || app[k] == '_' || app[k] == '-'))
        return vlog_say(err, errlen, VU_E_ARG, "the name of the program can have letters, digits, - and _");
    const int64_t lim[] = {c.limits.max_age_days, c.limits.max_files, c.limits.max_total_bytes, c.limits.max_file_bytes, c.limits.compress_after_days};
    for (int k = 0; k < 5; k++) if (lim[k] < -1) return vlog_say(err, errlen, VU_E_ARG, "a limit is a number, 0 (not set) or -1 (none)");
    char *usual = NULL; int form = 0;
    const char *dir = c.dir ? c.dir : c.no_env ? NULL : by_env ? vlog_env("VCOL_LOG_DIR") : getenv("VCOL_LOG_DIR"), *levels = c.level || c.no_env ? NULL : vlog_env("VCOL_LOG");

    VlogState *g = (VlogState *)calloc(1, sizeof *g);
    if (!g) return vlog_say(err, errlen, VU_E_OTHER, "out of memory");
    if (vlog_queue_init(&g->q, c.sync ? 64 : c.queue_slots ? c.queue_slots : 1024)) { free(g); return vlog_say(err, errlen, VU_E_OTHER, "out of memory"); }
    pthread_mutex_init(&g->lock, NULL); pthread_mutex_init(&g->sinks.lock, NULL); pthread_cond_init(&g->told, NULL);
    for (uint32_t k = 0; k < VLOG_BATCH; k++) g->list[k] = &g->batch[k];
    g->sync = !!c.sync; g->drop_oldest = !!c.drop_oldest; g->by_env = by_env; g->pid = v9_getpid();
    g->said_full = __atomic_load_n(&vlog_counts.full, __ATOMIC_RELAXED);
    memcpy(vlog_app, app, la + 1);
    const char *bad = vlog_limits_start(&c.limits, !c.no_env);
    vcol_name_key();
    __atomic_store_n(&vcol_hide_names, !!c.hide_names, __ATOMIC_RELAXED);
    __atomic_store_n(&vcol_error_texts, !!c.with_error_text, __ATOMIC_RELAXED);
    vlog_watch_forks();
    int rc = 0;
    vlog_building = g;
    if (by_env) {                                                      /* settings.json: files, in the folder of this account when no other is named */
        const char *f = sys_setting("log.format"), *own = getenv("VCOL_LOG_DIR"), *by = getenv("VCOL_LOG"); form = !f ? 0 : *f == 't' ? VCOL_FMT_TEXT : *f == 'l' ? VCOL_FMT_LOGFMT : VCOL_FMT_JSON;
        if (sys_setting("log.to")) { if (!own || !*own) dir = NULL; }
        else if (!dir && (!by || !*by)) { char no[200]; if (!vos_dir(VOS_LOGS, 1, &usual, no, sizeof no)) dir = usual; }
    }
    if (dir) rc = vcol_log_to_dir(dir, 0, form, err, errlen);
    else if (!c.no_output) rc = vcol_log_to_console(0, 0, 0, err, errlen);
    vlog_building = NULL; free(usual);
    if (!rc && !g->sync && pthread_create(&g->thread, NULL, vlog_writer, g)) rc = vlog_say(err, errlen, VU_E_OTHER, "the thread that writes the log could not be started");
    if (rc) { vlog_sinks_close(&g->sinks); vlog_state_free(g); return rc; }
    __atomic_store_n(&vlog_state, g, __ATOMIC_SEQ_CST);
    __atomic_store_n(&vlog_running, 1, __ATOMIC_RELAXED);
    vcol_log_set_level(-1, c.level ? c.level : VCOL_LVL_INFO);
    int odd = levels ? vcol_log_levels(levels, why, sizeof why) : 0;
    vlog_inside = 0;                                                   /* these two are records like any others */
    if (odd) VCOL_LOG_WARN(VCOL_SUB_LOG, "VCOL_LOG is ignored: %s", why);
    if (bad) VCOL_LOG_WARN(VCOL_SUB_LOG, "%s is ignored: it is not a number, 0 or -1", bad);
    vlog_inside = 1;
    return 0;
}
int vcol_log_init(const vcol_log_config *c, char *err, size_t errlen) {
    if (vlog_inside) return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot start it");
    pthread_mutex_lock(&vlog_admin);
    vlog_inside = 1;
    VlogState *g = vlog_state;
    int rc;
    if (g && !g->by_env) rc = vlog_say(err, errlen, VU_E_EXISTS, "logging runs already");
    else { if (g) vlog_stop(); rc = vlog_start(c, 0, err, errlen); }  /* what VCOL_LOG began gives way to the program */
    vlog_inside = 0;
    pthread_mutex_unlock(&vlog_admin);
    return rc;
}
static int vlog_asked;
static void vlog_env_once(void) {
    char why[200] = "";
    const char *s = vlog_env("VCOL_LOG");
    vlog_inside = 1;                                                   /* what runs in here does not come here again */
    if (s) {
        pthread_mutex_lock(&vlog_admin);
        if (!vlog_state) {
            if (!vcol_log_levels(s, why, sizeof why)) {                /* sync: a program that knows nothing of the log does not call vcol_log_shutdown either */
                vcol_log_config c;
                memset(&c, 0, sizeof c);
                c.size = sizeof c; c.sync = 1; c.hide_names = sys_setting_on("log.hideNames", 0); c.with_error_text = sys_setting_on("log.errorTexts", 0);
                for (int op = 0; op < VCOL_OPS; op++) { char key[64]; snprintf(key, sizeof key, "log.slowMs.%s", vcol_op_name(op)); const int64_t ms = sys_setting_num(key, 0); if (ms > 0) vcol_latency_threshold(op, (uint64_t)ms * 1000000u); }
                if (vlog_start(&c, 1, why, sizeof why)) vcol_log_all_off(); else why[0] = 0;
            }
            if (why[0]) fprintf(stderr, "vcol: VCOL_LOG is ignored: %s\n", why);
        }
        pthread_mutex_unlock(&vlog_admin);
    }
    vaud_from_env();
    vlog_crash_from_env();
    vlog_inside = 0;
    __atomic_store_n(&vlog_asked, 1, __ATOMIC_RELEASE);
}
void vcol_log_from_env(void) {                                         /* a second thread waits until it is done: its first change belongs into the audit trail too */
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (__atomic_load_n(&vlog_asked, __ATOMIC_ACQUIRE) || vlog_inside) return;
    int e = errno;
    pthread_once(&once, vlog_env_once);
    errno = e;
}

int vcol_log_flush(uint32_t ms) {
    if (vlog_inside) return VU_E_BUSY;
    VlogState *g = vlog_pin();
    int rc = 0;
    if (!g) return 0;                                                  /* nothing was logged */
    vlog_inside = 1;
    pthread_mutex_lock(&g->lock);
    if (g->sync) { if (vlog_sinks_flush(&g->sinks)) rc = VU_E_IO; }
    else {
        struct timespec until = vlog_until(ms);
        uint64_t mine = __atomic_add_fetch(&g->want, 1, __ATOMIC_ACQ_REL);
        vlog_queue_wake(&g->q, 1);
        while ((int64_t)(g->done - mine) < 0 && !g->ended && !rc) if (pthread_cond_timedwait(&g->told, &g->lock, &until) == ETIMEDOUT && (int64_t)(g->done - mine) < 0) rc = VU_E_BUSY;
        if (!rc && g->flush_failed) rc = VU_E_IO;
    }
    pthread_mutex_unlock(&g->lock);
    vlog_inside = 0;
    vlog_unpin();
    return rc;
}

/* ================================================================ 4. outputs */

int vlog_attach(VlogSink *s, char *err, size_t errlen) {
    if (vlog_building) return vlog_sinks_add(&vlog_building->sinks, s, err, errlen);
    if (vlog_inside) { vlog_sink_free(s); return vlog_say(err, errlen, VU_E_BUSY, "an output of the log cannot change the outputs"); }
    int rc;
    pthread_mutex_lock(&vlog_admin);
    vlog_inside = 1;
    VlogState *g = vlog_state;
    if (!g) rc = vlog_say(err, errlen, VU_E_ARG, "logging does not run: call vcol_log_init first");
    else if (g->sync && s->threaded) rc = vlog_say(err, errlen, VU_E_UNSUPPORTED, "the output '%s' needs the writer thread, so it cannot be used with sync", s->name);
    else { rc = vlog_sinks_add(&g->sinks, s, err, errlen); s = NULL; }
    vlog_sink_free(s);
    vlog_inside = 0;
    pthread_mutex_unlock(&vlog_admin);
    return rc;
}
int vcol_log_remove(const char *name) {
    if (vlog_inside) return VU_E_BUSY;
    if (!name) return VU_E_ARG;
    pthread_mutex_lock(&vlog_admin);
    vlog_inside = 1;
    int rc = vlog_state ? vlog_sinks_remove(&vlog_state->sinks, name) : VU_E_NOTFOUND;
    vlog_inside = 0;
    pthread_mutex_unlock(&vlog_admin);
    return rc;
}
