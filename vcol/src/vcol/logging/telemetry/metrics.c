/* metrics.c: the numbers of the library and of its log: as a struct, as JSON, and as a table for people */
#include "telemetry.h"
#include "../audit/audit.h"

static struct { uint64_t n; char pad[56]; } vlog_count[VCOL_COUNTS];   /* a cache line each: threads that count different things do not slow each other down */
static const char *const vlog_count_names[VCOL_COUNTS] = {"bytes_read", "bytes_written", "rows_read", "rows_written", "chunks_decoded", "commits", "conflicts", "lock_waits", "wal_bytes", "checkpoints",
    "dead_bytes"};
_Static_assert(VCOL_COUNTS <= VCOL_COUNT_MOST && VCOL_OPS <= VCOL_OP_MOST, "vcol_metrics has no room for this many");

const char *vcol_count_name(int k) { return k < 0 || k >= VCOL_COUNTS ? "other" : vlog_count_names[k]; }
void vcol_count_add(int k, uint64_t n) { if (k >= 0 && k < VCOL_COUNTS && __atomic_load_n(&vlog_running, __ATOMIC_RELAXED)) __atomic_fetch_add(&vlog_count[k].n, n, __ATOMIC_RELAXED); }

int vcol_log_metrics_get(vcol_metrics *o) {
    vcol_metrics m;
    if (!o || o->size < offsetof(vcol_metrics, emitted)) return VU_E_ARG;
    memset(&m, 0, sizeof m);
    m.size = o->size < sizeof m ? o->size : (uint32_t)sizeof m;
    m.counts = VCOL_COUNTS; m.ops = VCOL_OPS;
#define VLOG_GET(to, f) m.to = __atomic_load_n(&vlog_counts.f, __ATOMIC_RELAXED)
    VLOG_GET(emitted, emitted); VLOG_GET(written, written); VLOG_GET(written_bytes, bytes); VLOG_GET(dropped_full, full); VLOG_GET(dropped_inside, inside); VLOG_GET(dropped_late, late);
    VLOG_GET(lost, lost); VLOG_GET(output_errors, sink_errors); VLOG_GET(queue_highest, highest); VLOG_GET(files_deleted, files_deleted); VLOG_GET(files_compressed, files_compressed);
#undef VLOG_GET
    for (int k = 0; k < VCOL_COUNTS; k++) m.count[k] = __atomic_load_n(&vlog_count[k].n, __ATOMIC_RELAXED);
    for (int k = 0; k < VCOL_OPS; k++) vcol_latency_get(k, &m.op[k]);
    vcol_audit_running(&m.audit_events, &m.audit_missed);
    memcpy(o, &m, m.size);                                             /* size now says how much of it is filled */
    return 0;
}

static void vlog_mt(WJBuf *o, const char *format, ...) VCOL_LOG_PRINTF(2, 3);
static void vlog_mt(WJBuf *o, const char *format, ...) {
    char t[512];
    va_list ap;
    va_start(ap, format); int n = vsnprintf(t, sizeof t, format, ap); va_end(ap);
    if (n > 0) wjb_put(o, t, (uint64_t)(n < (int)sizeof t ? n : (int)sizeof t - 1));
}
/* 950 ns, 12.3 us, 1.5 ms, 48.0 s; from whole numbers, so that no locale changes the point */
static const char *vlog_mt_time(uint64_t ns, char out[56]) {
    static const struct { uint64_t of; const char *name; } u[] = {{1000000000u, "s"}, {1000000u, "ms"}, {1000u, "us"}};
    for (int k = 0; k < 3; k++) if (ns >= u[k].of) { snprintf(out, 56, "%llu.%llu %s", (unsigned long long)(ns / u[k].of), (unsigned long long)(ns % u[k].of / (u[k].of / 10)), u[k].name); return out; }
    snprintf(out, 56, "%llu ns", (unsigned long long)ns);
    return out;
}
int vcol_log_metrics(int text, WJBuf *o) {
    vcol_metrics m;
    if (!o) return VU_E_ARG;
    m.size = sizeof m;
    vcol_log_metrics_get(&m);
    const struct { const char *name; uint64_t v; } log[] = {{"emitted", m.emitted}, {"written", m.written}, {"written_bytes", m.written_bytes}, {"dropped_full", m.dropped_full},
        {"dropped_inside", m.dropped_inside}, {"dropped_late", m.dropped_late}, {"lost", m.lost}, {"output_errors", m.output_errors}, {"queue_highest", m.queue_highest},
        {"files_deleted", m.files_deleted}, {"files_compressed", m.files_compressed}, {"audit_events", m.audit_events}, {"audit_missed", m.audit_missed}};
    const int nlog = (int)(sizeof log / sizeof log[0]);
    if (text) {
        char a[56], b[56], c[56], d[56], e[56];
        vlog_mt(o, "%-12s %10s %8s %10s %10s %10s %10s %10s\n", "operation", "count", "errors", "p50", "p95", "p99", "longest", "together");
        for (int k = 0; k < VCOL_OPS; k++) if (m.op[k].count) {
            const vcol_latency_stats *s = &m.op[k];
            vlog_mt(o, "%-12s %10llu %8llu %10s %10s %10s %10s %10s\n", vcol_op_name(k), (unsigned long long)s->count, (unsigned long long)s->errors, vlog_mt_time(s->p50_ns, a), vlog_mt_time(s->p95_ns, b),
                vlog_mt_time(s->p99_ns, c), vlog_mt_time(s->max_ns, d), vlog_mt_time(s->sum_ns, e));
        }
        vlog_mt(o, "\n%-18s %20s\n", "library", "");
        for (int k = 0; k < VCOL_COUNTS; k++) vlog_mt(o, "%-18s %20llu\n", vcol_count_name(k), (unsigned long long)m.count[k]);
        vlog_mt(o, "\n%-18s %20s\n", "log", "");
        for (int k = 0; k < nlog; k++) vlog_mt(o, "%-18s %20llu\n", log[k].name, (unsigned long long)log[k].v);
        return 0;
    }
    vlog_mt(o, "{\"operations\":{");
    for (int k = 0, first = 1; k < VCOL_OPS; k++) if (m.op[k].count) {
        const vcol_latency_stats *s = &m.op[k];
        vlog_mt(o, "%s\"%s\":{\"count\":%llu,\"errors\":%llu,\"sum_ns\":%llu,\"min_ns\":%llu,\"max_ns\":%llu,\"p50_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu}", first ? "" : ",", vcol_op_name(k),
            (unsigned long long)s->count, (unsigned long long)s->errors, (unsigned long long)s->sum_ns, (unsigned long long)s->min_ns, (unsigned long long)s->max_ns, (unsigned long long)s->p50_ns,
            (unsigned long long)s->p95_ns, (unsigned long long)s->p99_ns);
        first = 0;
    }
    vlog_mt(o, "},\"library\":{");
    for (int k = 0; k < VCOL_COUNTS; k++) vlog_mt(o, "%s\"%s\":%llu", k ? "," : "", vcol_count_name(k), (unsigned long long)m.count[k]);
    vlog_mt(o, "},\"log\":{");
    for (int k = 0; k < nlog; k++) vlog_mt(o, "%s\"%s\":%llu", k ? "," : "", log[k].name, (unsigned long long)log[k].v);
    vlog_mt(o, "}}");
    return 0;
}
