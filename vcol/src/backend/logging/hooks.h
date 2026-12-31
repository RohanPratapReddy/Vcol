/* hooks.h: how the modules of the library log, count and take times. Not for programs. vcol.c includes it behind logging.c.
 *
 *     int w5_append(...) {
 *         VlogHook c = vlog_in(VCOL_OP_APPEND, VCOL_SUB_WRITER, err, errlen);
 *         int rc = w5_append_go(...);
 *         VLOG_DONE(c, rc, path, rows);
 *         return rc;
 *     }
 *
 * While logging and the audit trail are off a hook costs a few tests. One call of a program is one record: what the library calls by itself inside of it neither logs an error of its own (the
 * outer call may be prepared for it) nor is timed as an open, a read or a write; commits, folds, checkpoints and imports are always timed. An output that writes into a
 * database file runs with vlog_inside set, so the log does not measure itself. errno stays as it was. */
#ifndef VCOL_LOG_HOOKS_H
#define VCOL_LOG_HOOKS_H
#include "logging.h"
#include "data/data.h"
#include "errors/error.h"
#include "locks/lock.h"
#include "race/race.h"

static _Thread_local uint32_t vlog_calls;                              /* the operations this thread is in, a bit for each VCOL_OP_; the highest bit: any other */
typedef struct { vcol_timer t; uint32_t was; int op, sub, on; const char *what; int quiet; uint64_t began; } VlogHook;      /* on: 1: the log, 2: the audit trail. what: the shape of a command. quiet: nothing for the audit trail */
static _Thread_local const char *vlog_touched;                          /* the first change of a database inside the outer call, for the audit trail */
#define VLOG_BIT(op) ((op) < 0 ? 1u << 31 : 1u << (op))
#define VLOG_OUTER (VLOG_BIT(VCOL_OP_OPEN) | VLOG_BIT(VCOL_OP_OPEN_SAFE) | VLOG_BIT(VCOL_OP_READ) | VLOG_BIT(VCOL_OP_WRITE) | VLOG_BIT(VCOL_OP_APPEND) | VLOG_BIT(VCOL_OP_UPDATE) | VLOG_BIT(VCOL_OP_STATEMENT))

static inline int vlog_on(void) {
#ifdef VCOL_NO_LOGGING
    return 0;
#else
    return __atomic_load_n(&vlog_running, __ATOMIC_RELAXED) && !vlog_inside;
#endif
}
#define VLOG_COUNT(which, n) do { if (vlog_on()) vcol_count_add(which, n); } while (0)      /* n is only worked out while logging is on */
static inline vcol_timer vlog_clock(int op) { vcol_timer t = {0, op}; return vlog_on() ? vcol_latency_start(op) : t; }

static inline int vlog_audit_on(void) {
#ifdef VCOL_NO_LOGGING
    return 0;
#else
    return __atomic_load_n(&vlog_auditing, __ATOMIC_RELAXED) && !vlog_inside;
#endif
}
/* test builds (VCOL_LOG_RACE): this thread is in the handle h. Only in the wrappers: they have one way out, and the threads of the library do not go through them */
#ifdef VCOL_LOG_RACE
#define VLOG_ENTER(h, what) do { if (h) VCOL_ENTER(&(h)->owner, what); } while (0)
#define VLOG_LEAVE(h) do { if (h) VCOL_LEAVE(&(h)->owner); } while (0)
#else
#define VLOG_ENTER(h, what) ((void)0)
#define VLOG_LEAVE(h) ((void)0)
#endif

/* the log of the file itself (utils/filelog): an outer call that names a file, or fails */
static void flg_saw(int op, const char *func, const char *path, int rc, uint64_t rows, uint64_t ns, const char *err);
static inline uint64_t vlog_ns(void) { struct timespec t; return clock_gettime(CLOCK_MONOTONIC, &t) ? 0 : (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static inline void vlog_file(const VlogHook *c, int rc, const char *path, uint64_t rows, const char *err, const char *func) { if (path) flg_saw(c->op, func, path, rc, rows, c->began ? vlog_ns() - c->began : 0, err); }
static inline VlogHook vlog_in(int op, int sub, char *err, size_t errlen) {
    VlogHook c = {{0, op}, vlog_calls, op, sub, 0, NULL, 0, vlog_calls ? 0 : vlog_ns()};
#ifndef VCOL_NO_LOGGING
    if (!c.was) vcol_log_from_env();
    if ((c.on = vlog_on() | vlog_audit_on() << 1)) {
        if (!c.was) vlog_touched = NULL;
        if (!c.was && err && errlen) err[0] = 0;                       /* it is read when the call fails, and not every failure has a text */
        if (!c.was || !(VLOG_OUTER & VLOG_BIT(op))) c.t = vcol_latency_start(op);
    }
#else
    (void)err; (void)errlen;
#endif
    vlog_calls |= VLOG_BIT(op);
    return c;
}
/* the audit trail: the outer call has one event, by its own name or by what it did inside of a database. A segment that a command writes is not told: only its commit counts */
static void vlog_audit_out(const VlogHook *c, int rc, const char *path, uint64_t rows, const char *func) {
    const char *a = c->quiet ? NULL : vaud_action(func);
    if (c->was) { if (a && !vlog_touched && !strncmp(func, "vdb_", 4)) vlog_touched = a; return; }
    if (!a) a = vlog_touched;
    vlog_touched = NULL;
    if (a) vaud_call(a, c->sub, path, rows, rc);
}
/* rc < 0: it failed */
static void vlog_out(VlogHook *c, int rc, const char *path, uint64_t rows, const char *err, size_t errlen, uint32_t line, const char *func) {
    uint64_t ns = vcol_latency_end(&c->t, rc < 0);
    if (c->on & 2) vlog_audit_out(c, rc < 0 && rc > -2 ? vu_classify(0, errlen ? err : NULL) : rc, path, rows, func);
    if (!(c->on & 1)) return;
    vcol_kv kv[4];
    uint32_t n = 0;
    if (rc >= 0 && c->op == VCOL_OP_READ && !(c->was & VLOG_BIT(VCOL_OP_READ))) vcol_count_add(VCOL_COUNT_ROWS_READ, rows);
    if (rc >= 0 && c->op == VCOL_OP_WRITE && !c->was) vcol_count_add(VCOL_COUNT_ROWS_WRITTEN, rows);
    if (path) kv[n++] = (vcol_kv){"path", VCOL_KV_NAME, {.s = path}};
    if (c->what) kv[n++] = (vcol_kv){"command", VCOL_KV_STR, {.s = c->what}};
    if (rc < 0) {
        if (c->was || !VCOL_LOG_ON(c->sub, VCOL_LVL_ERROR)) return;
        if (!errlen) err = NULL;
        vlog_error(c->sub, rc < -1 ? rc : vu_classify(0, err), 0, err, kv, n, __FILE__, line, func);
        return;
    }
    int level = c->op == VCOL_OP_FOLD || c->op == VCOL_OP_IMPORT || c->op == VCOL_OP_EXPORT ? VCOL_LVL_INFO : VCOL_LVL_DEBUG;
    if ((c->was && level == VCOL_LVL_DEBUG && c->op != VCOL_OP_COMMIT) || !VCOL_LOG_ON(c->sub, level)) return;
    if (rows) kv[n++] = (vcol_kv){"rows", VCOL_KV_U64, {.u = rows}};
    if (ns) kv[n++] = (vcol_kv){"us", VCOL_KV_U64, {.u = ns / 1000}};
    vcol_log_fields_at(level, c->sub, __FILE__, line, func, c->op < 0 ? func : vcol_op_name(c->op), kv, n);
}
/* path and rows are only looked at while logging is on, rows only when all went well */
#define VLOG_DONE(c, rc, path, rows) do { \
        vlog_calls = (c).was; \
        if ((c).on) { int r_ = (rc); vlog_out(&(c), r_, path, r_ < 0 ? 0 : (uint64_t)(rows), err, errlen, __LINE__, __func__); } \
        if (!(c).was) { int q_ = (rc); vlog_file(&(c), q_, path, q_ < 0 ? 0 : (uint64_t)(rows), errlen ? err : NULL, __func__); } \
    } while (0)
#endif
