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
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { const uint8_t *p; size_t n; } VrsStr;                /* p NULL: none */
typedef struct { int32_t code; char message[508]; } VrsErr;           /* code: VU_E_, message: UTF-8 with a zero at the end */
void vrs_bytes_free(WJBuf *b);

enum { VRS_CREATE = 1, VRS_READ_ONLY = 2, VRS_NO_COMPANION = 4, VRS_NORMAL = 8 };
int32_t vrs_open(VrsStr path, uint32_t wait_ms, int32_t flags, Vdb **out, VrsErr *e);
int32_t vrs_close(Vdb *d, VrsErr *e);                                 /* d is gone also after an error */
void vrs_limits(Vdb *d, uint64_t memory, const int32_t *stop);        /* for one command; stop: NULL, or a flag that lives as long as d */
int64_t vrs_do(Vdb *d, int32_t what, VrsStr a, VrsStr b, WJBuf *out, VrsErr *e);      /* the VDB_DO_ calls */
int32_t vrs_exec(Vdb *d, int32_t kind, VrsStr sql, const VdbCell *params, uint32_t n, VdbResult **out, VrsErr *e);      /* read it with vdb_result_.., free it with vdb_result_free */
int32_t vrs_mongo(Vdb *d, VrsStr command, WJBuf *out, VrsErr *e);     /* out: a document also after an error */
int32_t vrs_import(VrsStr dump, VrsStr dst, VrsStr options, WJBuf *report, VrsErr *e);      /* options: JSON as in goport.h */
int32_t vrs_export(VrsStr src, VrsStr dump, VrsStr options, WJBuf *report, VrsErr *e);
int32_t vrs_backup(VrsStr path, VrsStr dst, VrsErr *e);

int32_t vrs_redis_open(Vdb *d, int32_t sync, uint64_t memory, VdbRedis **out, VrsErr *e);
int32_t vrs_redis_tick(VdbRedis *s, VrsErr *e);
int32_t vrs_redis_flush(VdbRedis *s, VrsErr *e);
int32_t vrs_redis_close(VdbRedis *s, VrsErr *e);                      /* after an error s is still there: again, or vdb_redis_abandon */
int32_t vrs_redis(VdbRedisConn *c, const VrsStr *words, uint32_t n, WJBuf *out, VrsErr *e);      /* waits by itself until the flag of vrs_limits; out: RESP. Messages of channels: vdb_redis_mail */

#ifdef __cplusplus
}
#endif
#endif
