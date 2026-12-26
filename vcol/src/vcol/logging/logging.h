/* logging.h: what the library does, for the program that uses it (design: .dmp/design/logging.md). The one public header of logging/.
 *
 * Nothing exists before vcol_log_init (or the variable VCOL_LOG): no thread, no file, no memory. A log that cannot be written is counted and dropped: no call of the library
 * fails or gives another result because of it. A full queue drops too. With sync = 1 the caller writes itself, and waits for a slow output.
 * The library never logs values of tables, values in commands, keys or passwords.
 *
 *     vcol_log_config c = {.size = sizeof c, .level = VCOL_LVL_INFO, .dir = "/var/log/app"};
 *     vcol_log_init(&c, err, sizeof err);  ...  vcol_log_shutdown();
 *
 * Functions return 0 or a VU_E_ code (< 0) with a message in err. All of them may be called by any thread. After a fork, logging is off in the child until it calls vcol_log_init. */
#ifndef VCOL_LOGGING_H
#define VCOL_LOGGING_H
#include <stddef.h>
#include <stdint.h>
#include "../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 0 means "not set" in a configuration. FATAL is only a name: the library never ends the process */
enum { VCOL_LVL_TRACE = 1, VCOL_LVL_DEBUG, VCOL_LVL_INFO, VCOL_LVL_WARN, VCOL_LVL_ERROR, VCOL_LVL_FATAL, VCOL_LVL_OFF };
enum { VCOL_SUB_CORE, VCOL_SUB_READER, VCOL_SUB_WRITER, VCOL_SUB_SAFE, VCOL_SUB_SIGN, VCOL_SUB_SEAL, VCOL_SUB_UTILS, VCOL_SUB_DB, VCOL_SUB_WAL, VCOL_SUB_SQL, VCOL_SUB_MONGO, VCOL_SUB_REDIS,
    VCOL_SUB_IMPORT, VCOL_SUB_EXPORT, VCOL_SUB_PORT, VCOL_SUB_LOG, VCOL_SUBS };
#define VCOL_SUB_MOST 64
enum { VCOL_FMT_TEXT = 1, VCOL_FMT_JSON, VCOL_FMT_LOGFMT };

/* one field beside the message. NAME: a path, or the name of a table or column: written as a hash when hide_names is set */
enum { VCOL_KV_STR = 1, VCOL_KV_NAME, VCOL_KV_I64, VCOL_KV_U64, VCOL_KV_F64, VCOL_KV_BOOL };
typedef struct { const char *key; int type; union { const char *s; int64_t i; uint64_t u; double d; int b; } v; } vcol_kv;

enum { VCOL_REC_CUT = 1, VCOL_REC_FIELDS_CUT = 2 };                   /* flags: the message, the fields did not fit */
#define VCOL_LOG_TEXT 896
typedef struct {
    uint64_t wall_ns, mono_ns;                  /* since 1970, for people; and of a clock that never jumps, for differences */
    uint64_t seq;                               /* rises by one in a process: a gap is a record that was dropped */
    uint64_t trace_id, span_id;                 /* 0: none */
    uint32_t pid, tid;
    int32_t code, sys_errno;                    /* VU_E_, errno; 0: none */
    const char *file, *func;                    /* literals of the compiler */
    uint32_t line;
    uint16_t level, subsystem, flags;
    uint16_t msg_len, fields_len;
    char text[VCOL_LOG_TEXT];                   /* the message, then the fields (data/data.h) */
} vcol_log_record;

/* limits for log files: 0: not set (the environment, else 30 days, 100 files, 1 GB, 50 MB, 1 day), -1: none */
typedef struct { int64_t max_age_days, max_files, max_total_bytes, max_file_bytes, compress_after_days; } vcol_log_limits_t;

typedef struct {
    uint32_t size;                              /* sizeof this struct */
    int level;                                  /* 0: VCOL_LOG, else info */
    int sync;                                   /* 1: no thread, the caller writes */
    uint32_t queue_slots;                       /* rounded up to a power of 2; 0: 1024, about 1 MB */
    int drop_oldest;                            /* a full queue loses its oldest record, not the new one */
    int hide_names, with_error_text;            /* texts of errors can hold a value of a table, so they are left out unless asked for */
    int no_env;                                 /* the environment cannot change anything */
    const char *app;                            /* [A-Za-z0-9_-], 1 to 32; NULL: "vcol" */
    const char *dir;                            /* folder of the log files; NULL: VCOL_LOG_DIR, else the log goes to stderr */
    vcol_log_limits_t limits;
    int no_output;                              /* 1: neither files nor stderr: the program adds its own with vcol_log_to_ */
} vcol_log_config;

int vcol_log_init(const vcol_log_config *c, char *err, size_t errlen);             /* c NULL: all defaults. VU_E_EXISTS: it runs already */
int vcol_log_limits(const vcol_log_limits_t *l, char *err, size_t errlen);         /* while it runs. A 0 leaves that limit as it is */
int vcol_log_flush(uint32_t timeout_ms);                                           /* what was logged before this call is written. VU_E_BUSY: not in this time */
void vcol_log_shutdown(void);                                                      /* writes what is left, for 5 seconds at most */
void vcol_log_from_env(void);                                                      /* VCOL_LOG, VCOL_AUDIT, VCOL_CRASH, once in a process; the records of the log are then written by the caller */

/* outputs, at most 16, each with a name, a level and a format (0: the level of the log; JSON for files, else text) */
int vcol_log_to_console(int use_stdout, int level, int format, char *err, size_t errlen);        /* "console" */
int vcol_log_to_dir(const char *dir, int level, int format, char *err, size_t errlen);           /* "file"; <app>-<time>-<pid>.log */
/* n records at a time, by one thread at a time. They are gone after the call. Not 0: it failed. It must not call vcol_log_flush or vcol_log_shutdown */
typedef int (*vcol_log_fn)(void *ctx, const vcol_log_record *const *r, uint32_t n);
int vcol_log_to_callback(const char *name, vcol_log_fn fn, void (*done)(void *ctx), void *ctx, int level, char *err, size_t errlen);
int vcol_log_to_syslog(int level, char *err, size_t errlen);                                     /* "syslog"; not on Windows */
/* "socket". NOT encrypted: for this machine or a network that is trusted. What cannot be sent at once is dropped. Not on Windows */
int vcol_log_to_socket(const char *host, uint16_t port, int tcp, int level, int format, char *err, size_t errlen);
/* "database": a .vcol database file for logs alone, table (kind 1, SQL) or collection (2, documents) "logs". A file with other tables is refused */
int vcol_log_to_database(const char *path, int kind, int level, char *err, size_t errlen);
int vcol_log_remove(const char *name);                                                           /* VU_E_NOTFOUND */

/* a record as text -> its length without the zero at the end, or VU_E_LIMIT. For callbacks; 8 KB are always enough */
int64_t vcol_log_format(const vcol_log_record *r, int format, int colour, char *out, size_t cap);

void vcol_log_set_level(int subsystem /* -1: all */, int level);
int vcol_log_get_level(int subsystem);
int vcol_log_levels(const char *text, char *err, size_t errlen);                   /* "info,wal=trace,sql=off" */
const char *vcol_log_level_name(int level);
const char *vcol_log_subsystem_name(int subsystem);

#if defined(__GNUC__) || defined(__clang__)
#ifdef __USE_MINGW_ANSI_STDIO
#define VCOL_LOG_PRINTF(a, b) __attribute__((format(gnu_printf, a, b)))
#else
#define VCOL_LOG_PRINTF(a, b) __attribute__((format(printf, a, b)))
#endif
#else
#define VCOL_LOG_PRINTF(a, b)
#endif
void vcol_log_emit(int level, int subsystem, const char *file, uint32_t line, const char *func, const char *format, ...) VCOL_LOG_PRINTF(6, 7);
void vcol_log_fields(int level, int subsystem, const char *msg, const vcol_kv *kv, uint32_t n);
void vcol_log_fields_at(int level, int subsystem, const char *file, uint32_t line, const char *func, const char *msg, const vcol_kv *kv, uint32_t n);

/* a place in the code that warns: 5 times in 10 seconds, then the next one says how many were left out */
typedef struct { uint64_t start_ns; uint32_t count, left_out; } vcol_warn_site;
void vcol_log_warn_at(vcol_warn_site *w, int subsystem, const char *file, uint32_t line, const char *func, const char *format, ...) VCOL_LOG_PRINTF(6, 7);
void vcol_warn_deprecated(const char *name, const char *instead);                  /* once in a process for each name */

/* an error with its class and errno. text: what the caller got in err; written only with with_error_text */
void vcol_log_error(int subsystem, int code, int sys_errno, const char *text, const char *file, uint32_t line, const char *func);

/* how open each subsystem is: a level passes when level + open >= 7. All 0: everything is off */
extern uint8_t vcol_log_open[VCOL_SUB_MOST];
#ifdef VCOL_NO_LOGGING
#define VCOL_LOG_ON(sub, lvl) 0
#else
#define VCOL_LOG_ON(sub, lvl) ((lvl) + __atomic_load_n(&vcol_log_open[(sub) & (VCOL_SUB_MOST - 1)], __ATOMIC_RELAXED) >= VCOL_LVL_OFF)
#endif
#define VCOL_LOG_AT(sub, lvl, ...) do { if (VCOL_LOG_ON(sub, lvl)) vcol_log_emit(lvl, sub, __FILE__, __LINE__, __func__, __VA_ARGS__); } while (0)
#define VCOL_LOG_TRACE(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_TRACE, __VA_ARGS__)
#define VCOL_LOG_DEBUG(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_DEBUG, __VA_ARGS__)
#define VCOL_LOG_INFO(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_INFO, __VA_ARGS__)
#define VCOL_LOG_WARN(sub, ...) do { static vcol_warn_site site_; if (VCOL_LOG_ON(sub, VCOL_LVL_WARN)) vcol_log_warn_at(&site_, sub, __FILE__, __LINE__, __func__, __VA_ARGS__); } while (0)
#define VCOL_LOG_ERROR(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_ERROR, __VA_ARGS__)
#define VCOL_LOG_FATAL(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_FATAL, __VA_ARGS__)
#define VCOL_LOG_FAILED(sub, code, sys_errno, text) do { if (VCOL_LOG_ON(sub, VCOL_LVL_ERROR)) vcol_log_error(sub, code, sys_errno, text, __FILE__, __LINE__, __func__); } while (0)

/* ---- how long things take. Start and stop cost nothing but a test while logging is off */
enum { VCOL_OP_OPEN, VCOL_OP_OPEN_SAFE, VCOL_OP_READ, VCOL_OP_WRITE, VCOL_OP_APPEND, VCOL_OP_UPDATE, VCOL_OP_COMMIT, VCOL_OP_WAL_FLUSH, VCOL_OP_CHECKPOINT, VCOL_OP_FOLD, VCOL_OP_STATEMENT, VCOL_OP_IMPORT,
    VCOL_OP_EXPORT, VCOL_OPS };
typedef struct { uint64_t start_ns; int op; } vcol_timer;
vcol_timer vcol_latency_start(int op);
uint64_t vcol_latency_end(vcol_timer *t, int failed);                              /* ns, 0 when off. Slower than the threshold: a warning */
uint64_t vcol_latency_stop(vcol_timer *t);                                         /* the same for one that went well */
void vcol_latency_threshold(int op, uint64_t ns);                                  /* 0: never warns */
typedef struct { uint64_t count, errors /* of count */, sum_ns, min_ns, max_ns, p50_ns, p95_ns, p99_ns; } vcol_latency_stats;       /* a percentile is at most 25 % too high */
int vcol_latency_get(int op, vcol_latency_stats *out);
const char *vcol_op_name(int op);

/* ---- what the library did, since the process began and only while logging was on. New ones are added at the end.
 * A call that the library makes inside another one is not counted again as an open, a read or a write */
enum { VCOL_COUNT_BYTES_READ, VCOL_COUNT_BYTES_WRITTEN,                            /* of files: stored chunks that were read, without heads and lists; all that was written except the WAL */
    VCOL_COUNT_ROWS_READ,                                                          /* once for each column */
    VCOL_COUNT_ROWS_WRITTEN,                                                       /* new and changed ones, also of a transaction that did not come to its end; not what a fold writes again */
    VCOL_COUNT_CHUNKS_DECODED,
    VCOL_COUNT_COMMITS, VCOL_COUNT_CONFLICTS,                                      /* commits that ended with VU_E_CONFLICT */
    VCOL_COUNT_LOCK_WAITS,                                                         /* times a writer found the lock taken */
    VCOL_COUNT_WAL_BYTES, VCOL_COUNT_CHECKPOINTS,
    VCOL_COUNT_DEAD_BYTES,                                                         /* bytes in database files that became useless by a change; cleaning up does not take them off */
    VCOL_COUNTS };
#define VCOL_COUNT_MOST 32
#define VCOL_OP_MOST 32
extern int vlog_running;                                                           /* 1 while logging is on */
void vcol_count_add(int which, uint64_t n);
#ifdef VCOL_NO_LOGGING
#define VCOL_COUNT(which, n) ((void)0)
#else
#define VCOL_COUNT(which, n) do { if (__atomic_load_n(&vlog_running, __ATOMIC_RELAXED)) vcol_count_add(which, n); } while (0)      /* one relaxed atomic add */
#endif
const char *vcol_count_name(int which);

/* all the numbers at once. Set size to sizeof the struct before the call; a library that is older or newer fills what both know. Nothing is sent anywhere */
typedef struct {
    uint32_t size;
    uint32_t counts, ops;                       /* how many of the two lists below the library knows */
    uint64_t emitted, written, written_bytes;   /* records made; handed to an output (once for each output); bytes of files, consoles and sockets */
    uint64_t dropped_full, dropped_inside, dropped_late;       /* no room in the queue; logged by the logging code itself; while logging was being stopped */
    uint64_t lost, output_errors;               /* records an output could not take; its calls that failed */
    uint64_t queue_highest;                     /* most records in the queue at one time */
    uint64_t files_deleted, files_compressed;
    uint64_t count[VCOL_COUNT_MOST];            /* VCOL_COUNT_ */
    vcol_latency_stats op[VCOL_OP_MOST];        /* VCOL_OP_ */
    uint64_t audit_events, audit_missed;        /* of the audit trail (vcol_audit_start); the process made changes that are not in it */
} vcol_metrics;
int vcol_log_metrics_get(vcol_metrics *out);
int vcol_log_metrics(int text, WJBuf *out);                                        /* 0: JSON, 1: a table for people. Goes behind what is in out */
/* the trace of this thread, written into its records: from the program's own tracing, or a new one. end puts back what was there before start */
typedef struct { uint64_t trace_id, span_id, parent_trace, parent_span, start_ns; const char *name; } vcol_span;
void vcol_trace_set(uint64_t trace_id, uint64_t span_id);
vcol_span vcol_trace_start_span(const char *name);
void vcol_trace_end_span(const vcol_span *s);

/* ---- audit: who did what (audit/audit.h) and crash reports (crash/crash.h) are started by calls of their own, or by VCOL_AUDIT and VCOL_CRASH. Neither needs the log */

#ifdef __cplusplus
}
#endif
#endif
