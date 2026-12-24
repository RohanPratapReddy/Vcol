/* telemetry.h: numbers about the logging itself, and the trace of a thread. Counters of the library and all formats: metrics.c. */
#ifndef VCOL_LOG_TELEMETRY_H
#define VCOL_LOG_TELEMETRY_H
#include "../logging.h"
typedef struct {
    uint64_t emitted;                           /* records that were made */
    uint64_t full, inside, late;                /* dropped: no room in the queue; logged by the logging code itself; while it was being stopped */
    uint64_t written, bytes;                    /* handed to an output, counted once for each output; bytes of files, consoles and sockets */
    uint64_t lost, sink_errors;                 /* records an output could not take; calls of outputs that failed */
    uint64_t highest;                           /* most records in the queue at one time */
    uint64_t files_deleted, files_compressed;
} VlogCounts;
extern VlogCounts vlog_counts;
#define VLOG_ADD(field, n) ((void)__atomic_fetch_add(&vlog_counts.field, (uint64_t)(n), __ATOMIC_RELAXED))
void vlog_counts_highest(uint64_t depth);
void vlog_trace_get(uint64_t *trace, uint64_t *span);
#endif
