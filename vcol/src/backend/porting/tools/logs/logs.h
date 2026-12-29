/* logs.h: the log, the audit trail and crash reports (logging/) for the packages of Python, Go and Rust; the code is logs.c, a part of vcol.c. Programs in C use logging.h.
 *
 * One function takes a number and options as a JSON object, because every language can write one: a new option needs no change in three packages. An option that is not known is
 * an error. What VCOL_LOG, VCOL_AUDIT and VCOL_CRASH began is there before any of these calls. */
#ifndef VCOL_TOOLS_LOGS_H
#define VCOL_TOOLS_LOGS_H
#include "../../../vcol.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    VCOL_LOG_START = 1,     /* {"level":"info,wal=trace","dir","app","sync","queue_slots","drop_oldest","hide_names","with_error_text","no_env","no_output","limits":{..}} */
    VCOL_LOG_STOP = 2,      /* writes what is left */
    VCOL_LOG_FLUSH = 3,     /* {"timeout_ms":5000} */
    VCOL_LOG_LEVELS = 4,    /* {"levels":"info,wal=trace"}, or nothing. out: the level of every subsystem */
    VCOL_LOG_LIMITS = 5,    /* {"max_age_days","max_files","max_total_bytes","max_file_bytes","compress_after_days"}: 0: as it is, -1: none */
    VCOL_LOG_OUTPUT = 6,    /* {"to":"console|dir|syslog|socket|database","level","format":"text|json|logfmt","stdout","dir","host","port","tcp","path","documents"} */
    VCOL_LOG_REMOVE = 7,    /* {"name"} */
    VCOL_LOG_METRICS = 8,   /* {"text":false}. out: vcol_log_metrics */
    VCOL_LOG_END = 9,       /* the program ends: STOP and AUDIT_STOP */
    VCOL_LOG_AUDIT_START = 20,    /* {"path","key","password","actor"} */
    VCOL_LOG_AUDIT_STOP = 21,
    VCOL_LOG_AUDIT_EVENT = 22,    /* {"action","resource","actor","outcome":"ok|denied|error","meta":{name: text, number or boolean}} */
    VCOL_LOG_AUDIT_SIGN = 23,     /* out: the newest mark */
    VCOL_LOG_AUDIT_VERIFY = 24,   /* {"path","keys":[..]}. out: {"good",..}. A broken chain is an answer, not an error */
    VCOL_LOG_CRASH_ON = 30,       /* {"path"}, or nothing for stderr. Not in Go programs */
    VCOL_LOG_CRASH_OFF = 31
};
/* out: NULL, or JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_port_log(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);

/* records for a function of the package: a batch as one JSON array, by the writer thread, which holds no lock that a caller of the library could wait for with the lock of an
 * interpreter in its hands. For the same reason it is refused with "sync". Not 0: it could not take them. ctx is only a number here.
 * Starts the log if the program has not (VCOL_LOG alone gives way), with no other output unless VCOL_LOG_DIR is set. An output of the same name is replaced.
 * done: once, when nobody uses ctx any more; also when this call fails. */
typedef int (*vcol_port_batch)(uintptr_t ctx, uint8_t *json, uint64_t n);
typedef void (*vcol_port_done)(uintptr_t ctx);
int vcol_port_log_to(const char *name, const char *levels, uint64_t n /* 0: as they are */, vcol_port_batch fn, vcol_port_done done, uintptr_t ctx, char *err, size_t errlen);

/* a package wrote the values of a file into another format by itself: an event for the audit trail */
void vcol_port_exported(const char *path, int failed);

#ifdef __cplusplus
}
#endif
#endif
