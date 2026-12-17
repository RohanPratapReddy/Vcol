#ifndef VCOL9_READ_H
#define VCOL9_READ_H
/*
 * VCL9 reader (C). Parses and validates a whole file image, decodes columns, runs equality fetches.
 * Not thread-safe per V9File (one scratch buffer). zstd is loaded with dlopen (libzstd.so.1); no headers needed.
 * Every offset, length, count and width in the file is checked before use (see SPEC.md section 7).
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V9File V9File;

enum { V9_PLAIN = 0, V9_TEXT = 1, V9_DATETIME = 2, V9_SCALED = 3, V9_BOOL = 4, V9_PERM = 5 };
#define V9_NO_COL 0xFFFFFFFFu

#define V9_SKIP_CRC 1   /* do not check per-block CRC-32 on reads (header, footer and master are always checked) */

/* Opens an image in memory (the caller keeps `buf` alive and unchanged until v9_close). NULL + err on failure. */
V9File *v9_open_buf(const uint8_t *buf, uint64_t len, int flags, char *err, size_t errlen);
/* Maps `path` read-only and opens it. */
V9File *v9_open_path(const char *path, int flags, char *err, size_t errlen);
V9File *v9_open_range(const char *path, uint64_t off, uint64_t len, int flags, char *err, size_t errlen);   /* the image at bytes [off, off+len) of a file (off % 8 == 0) */
void v9_close(V9File *f);

uint64_t v9_nrows(const V9File *f);
uint32_t v9_ncols(const V9File *f);
const char *v9_col_name(const V9File *f, uint32_t i, uint32_t *len);   /* not NUL-terminated */
int v9_col_dtype(const V9File *f, uint32_t i);                          /* 1..10, see SPEC.md section 3 */
int v9_col_itemsize(const V9File *f, uint32_t i);
int v9_col_kind(const V9File *f, uint32_t i);                           /* V9_* */
int32_t v9_col_param(const V9File *f, uint32_t i);
/* Virtual columns (transform table, format revision 2). */
int v9_hist(const V9File *f, uint32_t i, uint64_t *k0, uint64_t *k1, uint32_t *nb, const uint8_t **counts, uint32_t *w);   /* equi-width histogram (SPEC section 6, kind 11) */
uint32_t v9_nxform(const V9File *f);
int v9_xform(const V9File *f, uint32_t k, const uint8_t **name, uint32_t *name_len, int *op, uint32_t *src_col, int64_t *param);
/* Decimal places of a decimal64 column (dtype code 12, read as i8), or -1 when the column is not one. */
int v9_col_scale(const V9File *f, uint32_t i);
uint32_t v9_col_valid(const V9File *f, uint32_t i);                     /* validity column index or V9_NO_COL */
uint32_t v9_col_count(const V9File *f, uint32_t i);                     /* strings in a text column's table */
int64_t v9_find_col(const V9File *f, const char *name, uint32_t len);   /* index or -1 */

/* Decodes the physical column into `out` (nrows * itemsize bytes, little-endian values). 0 or -1 + err. */
int v9_read_column(V9File *f, uint32_t col, void *out, uint64_t out_bytes, char *err, size_t errlen);

/* Verified, decompressed string table of a text column (malloc'ed; free with v9_free). */
int v9_ext_blob(V9File *f, uint32_t col, uint8_t **out, uint64_t *len, char *err, size_t errlen);

/* Cached, verified string table (count+1 u32 offsets, then UTF-8 bytes); owned by the file, valid until v9_close. */
int v9_text_table(V9File *f, uint32_t col, const uint8_t **blob, uint64_t *len, char *err, size_t errlen);
/* Prepares the verified string tables of several text columns in parallel (0 threads = up to 8 CPUs); later v9_text_table calls are free. */
int v9_text_tables(V9File *f, const uint32_t *cols, uint32_t n, uint32_t nthreads, char *err, size_t errlen);
/* Binary search of a string in a text column: 1 found (id in *idx), 0 absent, -1 error. */
int v9_text_find(V9File *f, uint32_t col, const uint8_t *key, uint64_t klen, int64_t *idx, char *err, size_t errlen);
/* Id of the first string that is >= key (upper = 0) or > key (upper = 1); the number of strings when there is none. 0 or -1. */
int v9_text_bound(V9File *f, uint32_t col, const uint8_t *key, uint64_t klen, int upper, uint64_t *idx, char *err, size_t errlen);

/* Values of one column at the given physical rows, in the order given (blocks are decoded once per run of rows in the same block). */
int v9_take(V9File *f, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, char *err, size_t errlen);

/* Decodes several columns in parallel (columns and blocks are spread over `nthreads` threads; 0 = up to 8 CPUs).
 * outs[i] must hold nrows * itemsize(cols[i]) bytes. */
int v9_read_columns(V9File *f, const uint32_t *cols, uint32_t n, void *const *outs, uint32_t nthreads, char *err, size_t errlen);

/* Predicate on the physical value of a column. op = 0: equality with (i, d). op & V9P_RANGE: the value lies between a lower bound (i, d, present when
 * V9P_LO is set, excluded when V9P_LOX is) and an upper bound (i2, d2, V9P_HI, V9P_HIX); a missing bound is open. is_float selects d / d2 instead of i / i2
 * (for a float column an integer bound is converted). NaN is in no range. */
enum { V9P_RANGE = 1, V9P_LO = 2, V9P_HI = 4, V9P_LOX = 8, V9P_HIX = 16 };
typedef struct { uint32_t col; int is_float; int64_t i; double d; int op; int64_t i2; double d2; } V9Pred;

/* Rows (ascending, physical order) where all predicates hold. *rows is malloc'ed (free with v9_free). */
int v9_fetch(V9File *f, const V9Pred *preds, uint32_t n, uint64_t **rows, uint64_t *count, char *err, size_t errlen);
/* The same result as v9_fetch, scanning decoded physical columns (dec[i]: nrows values of the column of preds[i], as v9_read_column gives them) instead
 * of the encoded blocks. rows is malloc'ed (v9_free). */
int v9_fetch_dec(V9File *f, const V9Pred *preds, uint32_t n, const uint8_t *const *dec, uint64_t **rows, uint64_t *count, char *err, size_t errlen);
/* The name of the column the rows are clustered by (not NUL-terminated), or NULL. */
const uint8_t *v9_cluster_key(const V9File *f, uint32_t *len);
/* Number of rows where all predicates hold; one predicate on a dictionary column with value counts is answered from the counts (*exact_fast = 1). */
int v9_count(V9File *f, const V9Pred *preds, uint32_t n, uint64_t *count, int *exact_fast, char *err, size_t errlen);
void v9_free(void *p);
/* Limits the threads used inside later calls of the calling thread (0 = no limit: up to 8 CPUs or VCOL_THREADS). */
void v9_set_thread_limit(uint32_t n);

/* ---- internals shared with vcol9_write.c ---- */
int v9z_have_compress(void);
void *v9z_cctx_new(void);
void v9z_cctx_free(void *c);
size_t v9z_bound(size_t n);
int64_t v9z_compress(void *cctx, void *dst, size_t cap, const void *src, size_t n, int level);
int64_t v9z_compress_mt(void *dst, size_t cap, const void *src, size_t n, int level, int workers);
void v9_sha256(const uint8_t *p, uint64_t n, uint8_t out[32]);
/* 1 when libzstd.so.1 can be loaded (needed for compressed blocks), else 0. */
int v9_have_zstd(void);
/* Caps the size of any single decoded column and of a full-table result (default 4 GiB). */
void v9_set_limit(V9File *f, uint64_t max_column_bytes);
/* Process-wide defaults for files opened afterwards (also VCOL_LIMIT_MB and VCOL_NO_MMAP=1 in the environment, read at first use).
 * Limit: the cap on any single decoded column or full-table result; 0 restores 4 GiB. No-mmap: read each file into private memory instead of mapping it, so that
 * a file truncated or rewritten by another process cannot crash or change a reader (needs memory equal to the file). Use both for files you do not trust. */
void v9_set_default_limit(uint64_t max_column_bytes);
uint64_t v9_get_default_limit(void);
void v9_set_no_mmap(int on);
int v9_get_no_mmap(void);

/* Warm-up of one open file: with verify, every block's CRC is checked once (and remembered, so later reads skip it) and the mapping is prefaulted; the
 * dictionaries of dictionary columns and the string tables of text columns are decoded and cached. 0 or -1 + err. */
typedef struct { uint64_t blocks, dicts, tables; } V9WarmStats;
int v9_warm(V9File *f, int verify, V9WarmStats *st, char *err, size_t errlen);
/* Makes dst (another handle of the same file) use the block-CRC flags of src; src must outlive dst. */
void v9_share_checks(V9File *dst, const V9File *src);

/* Full verification: every block CRC and decode, padding, dictionaries, extension blobs, permutation. 0 or -1 + err. */
int v9_verify(V9File *f, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
