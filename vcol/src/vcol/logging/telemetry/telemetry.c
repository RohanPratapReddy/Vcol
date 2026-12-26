/* telemetry.c */
#include "telemetry.h"
#include "../data/data.h"

VlogCounts vlog_counts;
static _Thread_local struct { uint64_t trace, span, state; int pid; } vlog_trace;

void vlog_counts_highest(uint64_t depth) {
    uint64_t was = __atomic_load_n(&vlog_counts.highest, __ATOMIC_RELAXED);
    while (depth > was && !__atomic_compare_exchange_n(&vlog_counts.highest, &was, depth, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}
void vlog_trace_get(uint64_t *trace, uint64_t *span) { *trace = vlog_trace.trace; *span = vlog_trace.span; }
void vcol_trace_set(uint64_t trace, uint64_t span) { vlog_trace.trace = trace; vlog_trace.span = span; }

static uint64_t vlog_new_id(void) {                                    /* splitmix64 from a random start for each thread, and a new start after a fork */
    int pid = v9_getpid();
    if (vlog_trace.pid != pid) {
        uint64_t r = 0;
        if (v9_random64(&r)) r = vlog_wall_ns() ^ (uint64_t)vlog_tid() << 32;
        vlog_trace.state = r; vlog_trace.pid = pid;
    }
    uint64_t x = vlog_trace.state += 0x9E3779B97F4A7C15ull;
    x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull; x = (x ^ x >> 27) * 0x94D049BB133111EBull; x ^= x >> 31;
    return x ? x : 1;
}
vcol_span vcol_trace_start_span(const char *name) {
    vcol_span s = {0, 0, vlog_trace.trace, vlog_trace.span, vlog_mono_ns(), name};
    s.trace_id = vlog_trace.trace ? vlog_trace.trace : vlog_new_id();
    s.span_id = vlog_new_id();
    vlog_trace.trace = s.trace_id; vlog_trace.span = s.span_id;
    return s;
}
void vcol_trace_end_span(const vcol_span *s) {
    if (!s || !s->span_id) return;
    if (VCOL_LOG_ON(VCOL_SUB_CORE, VCOL_LVL_DEBUG)) {
        char parent[20];
        snprintf(parent, sizeof parent, "%016llx", (unsigned long long)s->parent_span);
        vcol_kv kv[] = {{"name", VCOL_KV_STR, {.s = s->name ? s->name : ""}}, {"us", VCOL_KV_U64, {.u = (vlog_mono_ns() - s->start_ns) / 1000}}, {"parent", VCOL_KV_STR, {.s = parent}}};
        vcol_log_fields_at(VCOL_LVL_DEBUG, VCOL_SUB_CORE, __FILE__, __LINE__, __func__, "span ended", kv, s->parent_span ? 3 : 2);
    }
    vlog_trace.trace = s->parent_trace; vlog_trace.span = s->parent_span;
}
