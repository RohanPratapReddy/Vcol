/* rsport.h: database files for Rust (crates/vcol, module db); the code is rsport.c, which vcol.c includes. crates/vcol-sys declares these functions by hand: change both together.
 *
 * What Rust needs of a C library, and what vrs_ is therefore made of:
 *   - &str and &[u8] have a length and no zero byte at the end: VrsStr;
 *   - borrowed memory may be handed over as it is, so a list is an array of VrsStr or VdbCell and values of a result are read in place, nothing is packed;
 *   - an error is one value: VrsErr, code and message together;
 *   - the flag that ends a command is an AtomicI32 of the caller, which outlives the handle.
 * No function unwinds or keeps a pointer it was given, except for the flag. A Vdb may move to another thread between calls (Send), but is not Sync. */
#ifndef VCOL_RSPORT_H
#define VCOL_RSPORT_H
#include "../../vcol.h"
#include "../tools/logs/logs.h"
#include "../../workers/workport.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { const uint8_t *p; size_t n; } VrsStr;                /* p NULL: none */
typedef struct { int32_t code; char message[508]; } VrsErr;           /* code: VU_E_, message: UTF-8 with a zero at the end */
void vrs_bytes_free(WJBuf *b);
size_t vrs_sizes(size_t *out, size_t n);                              /* sizes of the structures that crates/vcol-sys writes down again, in the order of its test; -> how many there are */

enum { VRS_CREATE = 1, VRS_READ_ONLY = 2, VRS_NO_COMPANION = 4, VRS_NORMAL = 8, VRS_PURGE_NOW = 16, VRS_KEEP_DAYS = 8 /* VdbOpt.keep_days stands in the bits from this one on */ };
int32_t vrs_open(VrsStr path, uint32_t wait_ms, int32_t flags, Vdb **out, VrsErr *e);
int32_t vrs_close(Vdb *d, VrsErr *e);                                 /* d is gone also after an error */
void vrs_limits(Vdb *d, uint64_t memory, const int32_t *stop);        /* for one command; stop: NULL, or a flag that lives as long as d */
int64_t vrs_do(Vdb *d, int32_t what, VrsStr a, VrsStr b, WJBuf *out, VrsErr *e);      /* the VDB_DO_ calls */
int32_t vrs_exec(Vdb *d, VrsStr sql, const VdbCell *params, uint32_t n, VdbResult **out, VrsErr *e);      /* read it with vdb_result_.., free it with vdb_result_free */
int32_t vrs_doc(Vdb *d, VrsStr command, WJBuf *out, VrsErr *e);     /* out: a document also after an error */
int32_t vrs_import(VrsStr dump, VrsStr dst, VrsStr options, WJBuf *report, VrsErr *e);      /* options: JSON as in goport.h */
int32_t vrs_export(VrsStr src, VrsStr dump, VrsStr options, WJBuf *report, VrsErr *e);
int32_t vrs_backup(VrsStr path, VrsStr dst, VrsErr *e);

int32_t vrs_key_open(Vdb *d, int32_t sync, uint64_t memory, VdbKeys **out, VrsErr *e);
int32_t vrs_key_tick(VdbKeys *s, VrsErr *e);
int32_t vrs_key_flush(VdbKeys *s, VrsErr *e);
int32_t vrs_key_close(VdbKeys *s, VrsErr *e);                      /* after an error s is still there: again, or vdb_key_abandon */
int32_t vrs_key(VdbKeyConn *c, const VrsStr *words, uint32_t n, WJBuf *out, VrsErr *e);      /* waits by itself until the flag of vrs_limits; out: RESP. Messages of channels: vdb_key_mail */

/* log, audit trail, crash reports. options: JSON as in tools/logs/logs.h */
int32_t vrs_log(int32_t what, VrsStr options, WJBuf *out, VrsErr *e);
/* the workers. options: JSON as in workers/workport.h */
int32_t vrs_work(int32_t what, VrsStr options, WJBuf *out, VrsErr *e);
/* vcol_port_archive (../tools/archive/archive.h). data.p NULL: none */
int32_t vrs_archive(VrsStr options, VrsStr data, WJBuf *out, VrsErr *e);
/* vcol_port_fs (../tools/fs/fs.h). data.p NULL: none */
int32_t vrs_fs(VrsStr options, VrsStr data, WJBuf *out, VrsErr *e);
int32_t vrs_versions(VrsStr options, WJBuf *out, VrsErr *e);          /* vcol_port_versions (../tools/version/version.h) */
int32_t vrs_perms(VrsStr options, WJBuf *out, VrsErr *e);             /* vcol_port_perms */
/* vcol_port_call */
int32_t vrs_submit(VrsStr options, int64_t (*run)(uintptr_t), void (*over)(uintptr_t, int64_t), uintptr_t ctx, WJBuf *out, VrsErr *e);
/* a record for a function of the program; all of it is only there during the call. raw: for vrs_log_field */
typedef struct {
    uint64_t wall_ns, seq, trace_id, span_id;
    const void *raw;
    VrsStr message, subsystem, code, file, func;                       /* code: the class of an error, or nothing */
    int32_t level, sys_errno;                                          /* level: 1 trace, 2 debug, 3 info, 4 warn, 5 error, 6 fatal */
    uint32_t line, pid, tid;
} VrsLogRecord;
typedef struct { VrsStr name, text; int64_t i; uint64_t u; double f; int32_t type; } VrsLogField;      /* type: 1 text, 3 i, 4 u, 5 f, 6 boolean in i */
int32_t vrs_log_field(const void *raw, uint32_t *at /* 0 for the first */, VrsLogField *out);      /* 1, or 0: no more */
/* one record at a time, by the writer thread (with "sync": by the thread that logs). Not 0: it could not take it. It must not unwind. Starts the log as vcol_port_log_to does.
 * done: once, when nobody uses ctx any more; also when this call fails */
typedef int32_t (*VrsLogFn)(void *ctx, const VrsLogRecord *r);
int32_t vrs_log_to(VrsStr levels, VrsLogFn fn, void (*done)(void *ctx), void *ctx, VrsErr *e);

#ifdef __cplusplus
}
#endif
#endif
