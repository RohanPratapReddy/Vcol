# Logging: `logging/logging.h`

Logs, audit and measurements.

> **Status:** draft for version 0.0.0. The declarations are taken from the headers of this version; the comments beside them are part of the headers.

## Types

Header: `logging/logging.h`. Link with `libvcol`.
Nothing exists before `vcol_log_init` or the variable `VCOL_LOG`: no thread, no file, no memory. A log that cannot be written never makes a call of the library fail. Values of tables, values in commands, keys and passwords are never logged.

```c
vcol_log_config c = {.size = sizeof c, .level = VCOL_LVL_INFO, .dir = "/var/log/app"};
vcol_log_init(&c, err, sizeof err);
/* ... */
vcol_log_shutdown();
```

```c
/* 0 means "not set" in a configuration. FATAL is only a name: the library never ends the process */
enum { VCOL_LVL_TRACE = 1, VCOL_LVL_DEBUG, VCOL_LVL_INFO, VCOL_LVL_WARN, VCOL_LVL_ERROR, VCOL_LVL_FATAL,
    VCOL_LVL_OFF };

enum { VCOL_SUB_CORE, VCOL_SUB_READER, VCOL_SUB_WRITER, VCOL_SUB_SAFE, VCOL_SUB_SIGN, VCOL_SUB_SEAL,
    VCOL_SUB_UTILS, VCOL_SUB_DB, VCOL_SUB_WAL, VCOL_SUB_SQL, VCOL_SUB_DOC, VCOL_SUB_KEY,
    VCOL_SUB_IMPORT, VCOL_SUB_EXPORT, VCOL_SUB_PORT, VCOL_SUB_LOG, VCOL_SUBS };

#define VCOL_SUB_MOST 64
enum { VCOL_FMT_TEXT = 1, VCOL_FMT_JSON, VCOL_FMT_LOGFMT };

/* one field beside the message. NAME: a path, or the name of a table or column: written as a hash when
 * hide_names is set */
enum { VCOL_KV_STR = 1, VCOL_KV_NAME, VCOL_KV_I64, VCOL_KV_U64, VCOL_KV_F64, VCOL_KV_BOOL };

typedef struct { const char *key; int type; union { const char *s; int64_t i; uint64_t u; double d; int b; } v;
    } vcol_kv;

/* flags: the message, the fields did not fit */
enum { VCOL_REC_CUT = 1, VCOL_REC_FIELDS_CUT = 2 };

#define VCOL_LOG_TEXT 896

typedef struct {
    /* since 1970, for people; and of a clock that never jumps, for differences */
    uint64_t wall_ns, mono_ns;
    /* rises by one in a process: a gap is a record that was dropped */
    uint64_t seq;
    uint64_t trace_id, span_id;                 /* 0: none */
    uint32_t pid, tid;
    int32_t code, sys_errno;                    /* VU_E_, errno; 0: none */
    const char *file, *func;                    /* literals of the compiler */
    uint32_t line;
    uint16_t level, subsystem, flags;
    uint16_t msg_len, fields_len;
    char text[VCOL_LOG_TEXT];                   /* the message, then the fields (data/data.h) */
} vcol_log_record;

/* limits for log files: 0: not set (the environment, else 30 days, 100 files, 1 GB, 50 MB, 1 day), -1:
 * none */
typedef struct { int64_t max_age_days, max_files, max_total_bytes, max_file_bytes, compress_after_days;
    } vcol_log_limits_t;

typedef struct {
    uint32_t size;                              /* sizeof this struct */
    int level;                                  /* 0: VCOL_LOG, else info */
    int sync;                                   /* 1: no thread, the caller writes */
    uint32_t queue_slots;                       /* rounded up to a power of 2; 0: 1024, about 1 MB */
    int drop_oldest;                            /* a full queue loses its oldest record, not the new one */
    /* texts of errors can hold a value of a table, so they are left out unless asked for */
    int hide_names, with_error_text;
    int no_env;                                 /* the environment cannot change anything */
    const char *app;                            /* [A-Za-z0-9_-], 1 to 32; NULL: "vcol" */
    /* folder of the log files; NULL: VCOL_LOG_DIR, else the log goes to stderr */
    const char *dir;
    vcol_log_limits_t limits;
    /* 1: neither files nor stderr: the program adds its own with vcol_log_to_ */
    int no_output;
} vcol_log_config;
```

## Writing

```c
/* c NULL: all defaults. VU_E_EXISTS: it runs already */
int vcol_log_init(const vcol_log_config *c, char *err, size_t errlen);

/* while it runs. A 0 leaves that limit as it is */
int vcol_log_limits(const vcol_log_limits_t *l, char *err, size_t errlen);

/* what was logged before this call is written. VU_E_BUSY: not in this time */
int vcol_log_flush(uint32_t timeout_ms);

/* writes what is left, for 5 seconds at most */
void vcol_log_shutdown(void);

/* VCOL_LOG, VCOL_AUDIT, VCOL_CRASH, once in a process; the records of the log are then written by the
 * caller */
void vcol_log_from_env(void);

void vcol_log_emit(int level, int subsystem, const char *file, uint32_t line, const char *func,
    const char *format, ...) VCOL_LOG_PRINTF(6, 7);
void vcol_log_fields(int level, int subsystem, const char *msg, const vcol_kv *kv, uint32_t n);
void vcol_log_fields_at(int level, int subsystem, const char *file, uint32_t line, const char *func,
    const char *msg, const vcol_kv *kv, uint32_t n);

/* a place in the code that warns: 5 times in 10 seconds, then the next one says how many were left out */
typedef struct { uint64_t start_ns; uint32_t count, left_out; } vcol_warn_site;

void vcol_log_warn_at(vcol_warn_site *w, int subsystem, const char *file, uint32_t line, const char *func,
    const char *format, ...) VCOL_LOG_PRINTF(6, 7);

/* once in a process for each name */
void vcol_warn_deprecated(const char *name, const char *instead);

/* an error with its class and errno. text: what the caller got in err; written only with with_error_text */
void vcol_log_error(int subsystem, int code, int sys_errno, const char *text, const char *file, uint32_t line,
    const char *func);

#define VCOL_LOG_AT(sub, lvl, ...) do { if (VCOL_LOG_ON(sub, lvl)) vcol_log_emit(lvl, sub, __FILE__, __LINE__,
    __func__, __VA_ARGS__); } while (0)
#define VCOL_LOG_TRACE(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_TRACE, __VA_ARGS__)
#define VCOL_LOG_DEBUG(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_DEBUG, __VA_ARGS__)
#define VCOL_LOG_INFO(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_INFO, __VA_ARGS__)
#define VCOL_LOG_WARN(sub, ...) do { static vcol_warn_site site_; if (VCOL_LOG_ON(sub,
    VCOL_LVL_WARN)) vcol_log_warn_at(&site_, sub, __FILE__, __LINE__, __func__, __VA_ARGS__); } while (0)
#define VCOL_LOG_ERROR(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_ERROR, __VA_ARGS__)
#define VCOL_LOG_FATAL(sub, ...) VCOL_LOG_AT(sub, VCOL_LVL_FATAL, __VA_ARGS__)
#define VCOL_LOG_FAILED(sub, code, sys_errno, text) do { if (VCOL_LOG_ON(sub,
    VCOL_LVL_ERROR)) vcol_log_error(sub, code, sys_errno, text, __FILE__, __LINE__, __func__); } while (0)
```

### With questions in JSON

Header: `porting/tools/logs/logs.h`, for packages of other languages.

```c
enum {
    /* {"level":"info,wal=trace","dir","app","sync","queue_slots","drop_oldest","hide_names","with_error_text","no_env","no_output","limits":{..}} */
    VCOL_LOG_START = 1,
    VCOL_LOG_STOP = 2,      /* writes what is left */
    VCOL_LOG_FLUSH = 3,     /* {"timeout_ms":5000} */
    VCOL_LOG_LEVELS = 4,    /* {"levels":"info,wal=trace"}, or nothing. out: the level of every subsystem */
    /* {"max_age_days","max_files","max_total_bytes","max_file_bytes","compress_after_days"}: 0: as it is,
     * -1: none */
    VCOL_LOG_LIMITS = 5,
    /* {"to":"console|dir|syslog|socket|database","level","format":"text|json|logfmt","stdout","dir","host","port","tcp","path","documents"} */
    VCOL_LOG_OUTPUT = 6,
    VCOL_LOG_REMOVE = 7,    /* {"name"} */
    VCOL_LOG_METRICS = 8,   /* {"text":false}. out: vcol_log_metrics */
    VCOL_LOG_END = 9,       /* the program ends: STOP and AUDIT_STOP */
    VCOL_LOG_AUDIT_START = 20,    /* {"path","key","password","actor"} */
    VCOL_LOG_AUDIT_STOP = 21,
    /* {"action","resource","actor","outcome":"ok|denied|error","meta":{name: text, number or boolean}} */
    VCOL_LOG_AUDIT_EVENT = 22,
    VCOL_LOG_AUDIT_SIGN = 23,     /* out: the newest mark */
    /* {"path","keys":[..]}. out: {"good",..}. A broken chain is an answer, not an error */
    VCOL_LOG_AUDIT_VERIFY = 24,
    VCOL_LOG_CRASH_ON = 30,       /* {"path"}, or nothing for stderr. Not in Go programs */
    VCOL_LOG_CRASH_OFF = 31
};

/* out: NULL, or JSON behind what is in it. 0 or a VU_E_ code with a message */
int vcol_port_log(int what, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen);

/* records for a function of the package: a batch as one JSON array, by the writer thread, which holds no
 * lock that a caller of the library could wait for with the lock of an interpreter in its hands. For the
 * same reason it is refused with "sync". Not 0: it could not take them. ctx is only a number here. Starts
 * the log if the program has not (VCOL_LOG alone gives way), with no other output unless VCOL_LOG_DIR is
 * set. An output of the same name is replaced. done: once, when nobody uses ctx any more; also when this
 * call fails. */
typedef int (*vcol_port_batch)(uintptr_t ctx, uint8_t *json, uint64_t n);

typedef void (*vcol_port_done)(uintptr_t ctx);
int vcol_port_log_to(const char *name, const char *levels, uint64_t n /* 0: as they are */, vcol_port_batch fn,
    vcol_port_done done, uintptr_t ctx, char *err, size_t errlen);

/* a package wrote the values of a file into another format by itself: an event for the audit trail */
void vcol_port_exported(const char *path, int failed);
```

## Levels

```c
void vcol_log_set_level(int subsystem /* -1: all */, int level);
int vcol_log_get_level(int subsystem);

/* "info,wal=trace,sql=off" */
int vcol_log_levels(const char *text, char *err, size_t errlen);

const char *vcol_log_level_name(int level);
const char *vcol_log_subsystem_name(int subsystem);
```

## Audit

Header: `logging/audit/audit.h`. Every line holds the hash of the line before it, so a change in the middle is found. With a key there are signed marks that also show when the end was cut off.

```c
typedef struct vcol_audit vcol_audit;
enum { VCOL_AUDIT_OK, VCOL_AUDIT_DENIED, VCOL_AUDIT_ERROR };

/* key: a private Ed25519 key as w5_keygen writes it, NULL: no marks. A file whose chain is broken is
 * refused with VU_E_CORRUPT; VU_E_BUSY: another process has it */
int vcol_audit_open(const char *path, const char *key, const char *password, vcol_audit **out, char *err,
    size_t errlen);

int vcol_audit_log(vcol_audit *a, const char *actor, const char *action, const char *resource, int outcome,
    const vcol_kv *meta, uint32_t n, char *err, size_t errlen);

/* signs now if there are events behind the last mark */
int vcol_audit_mark(vcol_audit *a, WJBuf *out /* the newest mark, or NULL */, char *err, size_t errlen);

/* a is gone, whatever it returns */
int vcol_audit_close(vcol_audit *a, char *err, size_t errlen);

typedef struct {
    uint64_t events;                            /* whole up to this one */
    uint64_t bad_line; char why[120];           /* the first line that is wrong, 0: none */
    uint64_t marks, unknown_marks;              /* signed by one of the keys; by another key */
    /* the last event that a mark proves. Those behind it are possible, not proven */
    uint64_t marked;
    uint64_t torn_bytes;                        /* of a last line without an end */
    char file_id[33];
} vcol_audit_report;

/* keys: files with public keys. 0: good, VU_E_CORRUPT: see bad_line. It is up to the caller to compare
 * `marked` with a mark that was kept elsewhere */
int vcol_audit_verify(const char *path, const char *const *keys, uint32_t nkeys, vcol_audit_report *out,
    char *err, size_t errlen);

/* VU_E_EXISTS: it runs */
int vcol_audit_start(const char *path, const char *key, const char *password,
    const char *actor /* NULL: the user of the system */, char *err, size_t errlen);

/* signs and closes; does nothing when it does not run. VU_E_IO: events are missing */
int vcol_audit_stop(char *err, size_t errlen);

int vcol_audit_event(const char *actor /* NULL: as for the events of the library */, const char *action,
    const char *resource, int outcome, const vcol_kv *meta, uint32_t n, char *err, size_t errlen);

/* vcol_audit_mark of the trail */
int vcol_audit_sign(WJBuf *out /* or NULL */, char *err, size_t errlen);

/* for what this thread does from now on; NULL: the one of vcol_audit_start again */
int vcol_audit_actor(const char *actor);

/* 0: no, 1: yes, 2: yes, but events are missed because there is no file. The counts may be NULL */
int vcol_audit_running(uint64_t *events, uint64_t *missed);
```

### Crash reports

Header: `logging/crash/crash.h`. Not in programs written in Go.

```c
/* VU_E_EXISTS: it is there already. VU_E_UNSUPPORTED: a Go program */
int vcol_crash_install(const char *path /* reports are added to this file; NULL: stderr */, char *err,
    size_t errlen);

/* puts the handlers back that were there, where nobody changed them since */
void vcol_crash_remove(void);

/* a stack of its own for this thread, so that a stack overflow is reported too. install does it for its
 * thread */
int vcol_crash_thread(void);

/* frees it, before the thread ends */
void vcol_crash_thread_end(void);
```

## Sinks

At most 16 outputs, each with a name, a level and a format.

```c
/* outputs, at most 16, each with a name, a level and a format (0: the level of the log; JSON for files,
 * else text) - "console" */
int vcol_log_to_console(int use_stdout, int level, int format, char *err, size_t errlen);

/* "file"; <app>-<time>-<pid>.log */
int vcol_log_to_dir(const char *dir, int level, int format, char *err, size_t errlen);

/* n records at a time, by one thread at a time. They are gone after the call. Not 0: it failed. It must
 * not call vcol_log_flush or vcol_log_shutdown */
typedef int (*vcol_log_fn)(void *ctx, const vcol_log_record *const *r, uint32_t n);

int vcol_log_to_callback(const char *name, vcol_log_fn fn, void (*done)(void *ctx), void *ctx, int level,
    char *err, size_t errlen);

/* "syslog"; not on Windows */
int vcol_log_to_syslog(int level, char *err, size_t errlen);

/* "socket". NOT encrypted: for this machine or a network that is trusted. What cannot be sent at once is
 * dropped. Not on Windows */
int vcol_log_to_socket(const char *host, uint16_t port, int tcp, int level, int format, char *err,
    size_t errlen);

/* "database": a .vcol database file for logs alone, table (kind 1, SQL) or collection (2, documents)
 * "logs". A file with other tables is refused */
int vcol_log_to_database(const char *path, int kind, int level, char *err, size_t errlen);

/* VU_E_NOTFOUND */
int vcol_log_remove(const char *name);

/* a record as text -> its length without the zero at the end, or VU_E_LIMIT. For callbacks; 8 KB are
 * always enough */
int64_t vcol_log_format(const vcol_log_record *r, int format, int colour, char *out, size_t cap);
```

### Measurements

```c
enum { VCOL_OP_OPEN, VCOL_OP_OPEN_SAFE, VCOL_OP_READ, VCOL_OP_WRITE, VCOL_OP_APPEND, VCOL_OP_UPDATE,
    VCOL_OP_COMMIT, VCOL_OP_WAL_FLUSH, VCOL_OP_CHECKPOINT, VCOL_OP_FOLD, VCOL_OP_STATEMENT, VCOL_OP_IMPORT,
    VCOL_OP_EXPORT, VCOL_OPS };

typedef struct { uint64_t start_ns; int op; } vcol_timer;
vcol_timer vcol_latency_start(int op);

/* ns, 0 when off. Slower than the threshold: a warning */
uint64_t vcol_latency_end(vcol_timer *t, int failed);

/* the same for one that went well */
uint64_t vcol_latency_stop(vcol_timer *t);

/* 0: never warns */
void vcol_latency_threshold(int op, uint64_t ns);

/* a percentile is at most 25 % too high */
typedef struct { uint64_t count, errors /* of count */, sum_ns, min_ns, max_ns, p50_ns, p95_ns, p99_ns;
    } vcol_latency_stats;

int vcol_latency_get(int op, vcol_latency_stats *out);
const char *vcol_op_name(int op);

/* of files: stored chunks that were read, without heads and lists; all that was written except the WAL */
enum { VCOL_COUNT_BYTES_READ, VCOL_COUNT_BYTES_WRITTEN,
    VCOL_COUNT_ROWS_READ,                                                          /* once for each column */
    /* new and changed ones, also of a transaction that did not come to its end; not what a fold writes
     * again */
    VCOL_COUNT_ROWS_WRITTEN,
    VCOL_COUNT_CHUNKS_DECODED,
    /* commits that ended with VU_E_CONFLICT */
    VCOL_COUNT_COMMITS, VCOL_COUNT_CONFLICTS,
    /* times a writer found the lock taken */
    VCOL_COUNT_LOCK_WAITS,
    VCOL_COUNT_WAL_BYTES, VCOL_COUNT_CHECKPOINTS,
    /* bytes in database files that became useless by a change; cleaning up does not take them off */
    VCOL_COUNT_DEAD_BYTES,
    VCOL_COUNTS };

const char *vcol_count_name(int which);

/* all the numbers at once. Set size to sizeof the struct before the call; a library that is older or newer
 * fills what both know. Nothing is sent anywhere */
typedef struct {
    uint32_t size;
    uint32_t counts, ops;                       /* how many of the two lists below the library knows */
    /* records made; handed to an output (once for each output); bytes of files, consoles and sockets */
    uint64_t emitted, written, written_bytes;
    /* no room in the queue; logged by the logging code itself; while logging was being stopped */
    uint64_t dropped_full, dropped_inside, dropped_late;
    uint64_t lost, output_errors;               /* records an output could not take; its calls that failed */
    uint64_t queue_highest;                     /* most records in the queue at one time */
    uint64_t files_deleted, files_compressed;
    uint64_t count[VCOL_COUNT_MOST];            /* VCOL_COUNT_ */
    vcol_latency_stats op[VCOL_OP_MOST];        /* VCOL_OP_ */
    /* of the audit trail (vcol_audit_start); the process made changes that are not in it */
    uint64_t audit_events, audit_missed;
} vcol_metrics;

int vcol_log_metrics_get(vcol_metrics *out);

/* 0: JSON, 1: a table for people. Goes behind what is in out */
int vcol_log_metrics(int text, WJBuf *out);

/* the trace of this thread, written into its records: from the program's own tracing, or a new one. end
 * puts back what was there before start */
typedef struct { uint64_t trace_id, span_id, parent_trace, parent_span, start_ns; const char *name; } vcol_span;

void vcol_trace_set(uint64_t trace_id, uint64_t span_id);
vcol_span vcol_trace_start_span(const char *name);
void vcol_trace_end_span(const vcol_span *s);
```

---

[Back to the overview](README.md)
