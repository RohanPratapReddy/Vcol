/* latency.c */
#include "latency.h"
#include "../data/data.h"

typedef struct { uint64_t n[VLOG_BUCKETS], errors, sum, least /* + 1; 0: none yet */, most; } VlogHist;
static VlogHist vlog_hist[VCOL_OPS];
static vcol_warn_site vlog_slow[VCOL_OPS];
/* ns; slower ones are worth a warning. What a caller may ask much of (reading a big table, an import) has none until the program sets one */
static uint64_t vlog_threshold[VCOL_OPS] = {[VCOL_OP_OPEN] = 1000000000u, [VCOL_OP_COMMIT] = 2000000000u, [VCOL_OP_WAL_FLUSH] = 1000000000u};
static const char *const vlog_ops[VCOL_OPS] = {"open", "open_safe", "read", "write", "append", "update", "commit", "wal_flush", "checkpoint", "fold", "statement", "import", "export"};

const char *vcol_op_name(int op) { return op < 0 || op >= VCOL_OPS ? "other" : vlog_ops[op]; }
/* in quarters of a microsecond the smallest bucket begins at 4: the top bit names the power of two, the two bits below it the quarter */
int vlog_bucket(uint64_t ns) {
    uint64_t v = ns / 250;
    if (v < 4) return 0;
    int b = 63 - __builtin_clzll(v), k = (b - 2) * 4 + (int)(v >> (b - 2) & 3);
    return k < VLOG_BUCKETS ? k : VLOG_BUCKETS - 1;
}
uint64_t vlog_bucket_end(int k) { return ((uint64_t)(4 + (k & 3) + 1) << (k >> 2)) * 250; }

vcol_timer vcol_latency_start(int op) {
    vcol_timer t = {0, op};
    if (op >= 0 && op < VCOL_OPS && __atomic_load_n(&vlog_running, __ATOMIC_RELAXED)) t.start_ns = vlog_mono_ns();
    return t;
}
uint64_t vcol_latency_stop(vcol_timer *t) { return vcol_latency_end(t, 0); }
uint64_t vcol_latency_end(vcol_timer *t, int failed) {
    if (!t || !t->start_ns || t->op < 0 || t->op >= VCOL_OPS) return 0;
    int e = errno;
    uint64_t ns = vlog_mono_ns() - t->start_ns, was, limit = __atomic_load_n(&vlog_threshold[t->op], __ATOMIC_RELAXED);
    VlogHist *h = &vlog_hist[t->op];
    t->start_ns = 0;                                                   /* a second stop counts nothing */
    __atomic_fetch_add(&h->n[vlog_bucket(ns)], 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&h->sum, ns, __ATOMIC_RELAXED);
    if (failed) __atomic_fetch_add(&h->errors, 1, __ATOMIC_RELAXED);
    was = __atomic_load_n(&h->most, __ATOMIC_RELAXED);
    while (ns > was && !__atomic_compare_exchange_n(&h->most, &was, ns, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    was = __atomic_load_n(&h->least, __ATOMIC_RELAXED);
    while ((!was || ns + 1 < was) && !__atomic_compare_exchange_n(&h->least, &was, ns + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    if (limit && ns > limit && VCOL_LOG_ON(VCOL_SUB_CORE, VCOL_LVL_WARN))
        vcol_log_warn_at(&vlog_slow[t->op], VCOL_SUB_CORE, __FILE__, __LINE__, __func__, "slow: %s took %llu ms", vlog_ops[t->op], (unsigned long long)(ns / 1000000));
    errno = e;
    return ns;
}
void vcol_latency_threshold(int op, uint64_t ns) { if (op >= 0 && op < VCOL_OPS) __atomic_store_n(&vlog_threshold[op], ns, __ATOMIC_RELAXED); }

int vcol_latency_get(int op, vcol_latency_stats *o) {
    if (op < 0 || op >= VCOL_OPS || !o) return VU_E_ARG;
    const VlogHist *h = &vlog_hist[op];
    uint64_t n[VLOG_BUCKETS], all = 0, at = 0;
    memset(o, 0, sizeof *o);
    for (int k = 0; k < VLOG_BUCKETS; k++) all += n[k] = __atomic_load_n(&h->n[k], __ATOMIC_RELAXED);      /* the percentiles belong to these, whatever other threads add meanwhile */
    if (!all) return 0;
    uint64_t least = __atomic_load_n(&h->least, __ATOMIC_RELAXED);
    o->count = all;
    o->errors = __atomic_load_n(&h->errors, __ATOMIC_RELAXED);
    o->sum_ns = __atomic_load_n(&h->sum, __ATOMIC_RELAXED);
    o->min_ns = least ? least - 1 : 0;
    o->max_ns = __atomic_load_n(&h->most, __ATOMIC_RELAXED);
    const struct { unsigned pct; uint64_t *to; } p[] = {{50, &o->p50_ns}, {95, &o->p95_ns}, {99, &o->p99_ns}};
    for (int k = 0, q = 0; k < VLOG_BUCKETS && q < 3; k++) {
        at += n[k];
        while (q < 3 && at >= all - all / 100 * (100 - p[q].pct) - all % 100 * (100 - p[q].pct) / 100) {
            uint64_t end = vlog_bucket_end(k);
            *p[q++].to = o->max_ns && (end > o->max_ns || k == VLOG_BUCKETS - 1) ? o->max_ns : end;
        }
    }
    return 0;
}
