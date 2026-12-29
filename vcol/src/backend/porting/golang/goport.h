/* goport.h: database files for Go (go/db.go); the code is goport.c, which vcol.c includes, so it is in every libvcol.
 *
 * What Go needs of a C library, and what vgo_ is therefore made of:
 *   - cgo may not hand over memory that holds Go pointers: every argument is one piece of bytes and its length, a list (parameters, words of a key command) is packed into one;
 *   - a crossing costs as much as reading some hundred values: answers come as one packed piece for many rows (vdb_pack_result), freed with vgo_free;
 *   - C may not keep a pointer into Go memory: the flag that ends a command stands in VgoDb, and another goroutine sets it with vgo_stop.
 * Text need not end with a zero byte. Functions return VU_OK or a VU_E_ code with a message in err. A VgoDb is used by one goroutine at a time, except for vgo_stop. */
#ifndef VCOL_GOPORT_H
#define VCOL_GOPORT_H
#include "../../vcol.h"
#include "../tools/logs/logs.h"
#include "../../workers/workport.h"
#include "../tools/archive/archive.h"
#include "../tools/fs/fs.h"
#include "../tools/version/version.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct VgoDb VgoDb;
typedef struct VgoRows VgoRows;                                       /* rows of an answer that were not handed over yet */
typedef struct { uint8_t *p; uint64_t n; } VgoOut;
void vgo_free(void *p);

enum { VGO_CREATE = 1, VGO_READ_ONLY = 2, VGO_NO_COMPANION = 4, VGO_NORMAL = 8 /* VDB_NORMAL */, VGO_PURGE_NOW = 16, VGO_KEEP_DAYS = 8 /* VdbOpt.keep_days stands in the bits from this one on */ };
int vgo_open(const char *path, uint64_t pathlen, uint32_t wait_ms, int flags, VgoDb **out, char *err, size_t errlen);
int vgo_close(VgoDb *d, char *err, size_t errlen);                    /* d is gone also after an error */
void vgo_stop(VgoDb *d, int on);                                      /* on: the command that runs ends with an error; 0 before the next one */
void vgo_memory(VgoDb *d, uint64_t most);                             /* for one command, 0: 256 MiB */
/* vdb_do: the VDB_DO_ calls. A length of UINT64_MAX: NULL */
int64_t vgo_do(VgoDb *d, int what, const char *a, uint64_t an, const char *b, uint64_t bn, VgoOut *out, char *err, size_t errlen);
/* one SQL command, params: a packed list of cells. out: the first `most` rows (0: all); more: NULL, or for vgo_next */
int vgo_exec(VgoDb *d, const char *sql, uint64_t n, const uint8_t *params, uint64_t pn, uint64_t most, VgoOut *out, VgoRows **more, char *err, size_t errlen);
int vgo_next(VgoRows *r, uint64_t most, VgoOut *out, int *end, char *err, size_t errlen);
void vgo_rows_free(VgoRows *r);
int vgo_doc(VgoDb *d, const char *command, uint64_t n, VgoOut *out, char *err, size_t errlen);       /* a document and its answer, Extended JSON */
/* files. opts: JSON or nothing, {"kind":"postgres|mysql|sqlite|mongo|redis","strict":false,"database":"","target":"","tables":[]} */
int vgo_import(const char *dump, uint64_t dn, const char *dst, uint64_t n, const char *opts, uint64_t on, VgoOut *report, char *err, size_t errlen);
int vgo_export(const char *src, uint64_t sn, const char *dump, uint64_t n, const char *opts, uint64_t on, VgoOut *report, char *err, size_t errlen);
int vgo_backup(const char *path, uint64_t pn, const char *dst, uint64_t n, char *err, size_t errlen);

/* Keys: VdbKeys of this handle, which it uses alone from then on, and its sessions. Both are safe for several goroutines; one session is one goroutine's */
int vgo_key_open(VgoDb *d, int sync, uint64_t memory, VdbKeys **out, char *err, size_t errlen);
/* words: for every word u32 length and bytes. Waits by itself (BLPOP ..) until vgo_stop. out: the answer in RESP */
int vgo_key(VdbKeyConn *c, const uint8_t *words, uint64_t n, VgoOut *out, char *err, size_t errlen);
void vgo_key_mail(VdbKeyConn *c, VgoOut *out);                    /* messages of channels that came in, RESP; nothing: n = 0 */

/* log and audit trail: vcol_port_log with options that need no zero at the end. Crash reports are refused: the runtime of Go uses SIGSEGV itself.
 * vgo_start: once, before anything else (init of the package): from then on neither a call nor VCOL_CRASH installs signal handlers in this process */
void vgo_start(void);
int vgo_log(int what, const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen);
int vgo_work(int what, const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen);      /* vcol_port_work */
/* vcol_port_archive (../tools/archive/archive.h). data: NULL, or bytes for "put" */
int vgo_archive(const char *options, uint64_t n, const uint8_t *data, uint64_t ndata, VgoOut *out, char *err, size_t errlen);
/* vcol_port_fs (../tools/fs/fs.h). data: NULL, or bytes to be written */
int vgo_fs(const char *options, uint64_t n, const uint8_t *data, uint64_t ndata, VgoOut *out, char *err, size_t errlen);
int vgo_versions(const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen);      /* vcol_port_versions (../tools/version/version.h) */
int vgo_perms(const char *options, uint64_t n, VgoOut *out, char *err, size_t errlen);         /* vcol_port_perms */
/* vcol_port_call with the two functions of the package, which it gives here once */
int vgo_submit(const char *options, uint64_t n, int64_t (*run)(uintptr_t), void (*over)(uintptr_t, int64_t), uintptr_t ctx, VgoOut *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
