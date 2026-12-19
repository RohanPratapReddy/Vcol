#ifndef VCOL9_ENGINE_H
#define VCOL9_ENGINE_H
/*
 * VCL9 engine (C): datasets of immutable segments, a worker pool, a byte-budgeted LRU heap shared by the workers, and the commit
 * protocols for concurrent writers (optimistic and pessimistic) with deadlock detection.
 *
 * A dataset is a directory: MANIFEST-<8 digits>.txt (one per version, never modified, the highest is current), seg-<16 hex>.vcol
 * (immutable segments), and .lock (present only while a pessimistic writer holds the dataset).
 * Readers use a snapshot (one manifest) and never block writers. A writer publishes a finished segment by creating the next
 * manifest with link(), which fails if it exists: that is the commit point (compare-and-swap).
 * All functions return 0 on success and a negative code on failure, with a message in err.
 */
#include <stddef.h>
#include <stdint.h>
#include "vcol9_read.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { V9E_ERR = -1, V9E_DEADLOCK = -2, V9E_TIMEOUT = -3, V9E_CONFLICT = -4, V9E_SCHEMA = -5 };

typedef struct V9Engine V9Engine;

/* ---- datasets and writers ---- */
int v9e_dataset_init(const char *dir, char *err, size_t errlen);              /* creates the directory and MANIFEST-00000001 if absent */

/* Moves the finished segment `segpath` (a .vcol file inside `dir`) into the dataset and commits a new manifest that lists it.
 * pessimistic = 0: no lock; a lost commit race re-reads the manifest and tries again (*retries counts them), at most max_retries times.
 * pessimistic = 1: holds the dataset lock from reading the manifest to the commit (uses txn when txn >= 0, else its own).
 * On failure the segment file is removed. */
int v9e_publish(const char *dir, const char *segpath, int pessimistic, int txn, int timeout_ms, uint32_t max_retries,
                uint64_t *version, uint32_t *retries, char *err, size_t errlen);

/* Same for a container file (SPEC section 15): the file is moved into the dataset and its `nr` segments, bytes [offs[i], offs[i] + lens[i]) of it, are listed
 * as the dataset's segments (all must have the same columns). The file must not change afterwards. */
int v9e_publish_ranges(const char *dir, const char *filepath, uint32_t nr, const uint64_t *offs, const uint64_t *lens, int pessimistic, int txn, int timeout_ms,
                       uint32_t max_retries, uint64_t *version, uint32_t *retries, char *err, size_t errlen);

/* Merges nothing: removes manifests older than the newest keep_versions and segments no kept manifest lists. *removed = segments deleted. */
int v9e_vacuum(const char *dir, uint32_t keep_versions, uint32_t *removed, char *err, size_t errlen);

/* ---- locks with deadlock detection (pessimistic control) ---- */
/* Transactions are numbered in age order. A wait that would close a cycle in the waits-for graph aborts the youngest transaction of
 * the cycle: its lock call returns V9E_DEADLOCK and the caller must v9e_unlock_all and retry. Locks of one process are exclusive in memory;
 * other processes are excluded by the lock file, with a timeout and breaking of files left by dead processes. */
int v9e_txn_begin(void);                                                       /* slot >= 0, or -1 when too many are open */
int v9e_lock(int txn, const char *dir, int timeout_ms, char *err, size_t errlen);
void v9e_unlock_all(int txn);                                                  /* releases every lock of txn and ends it */
void v9e_lock_stats(uint64_t out[2]);                                          /* deadlocks resolved, waits */

/* ---- engine: reads on a snapshot ---- */
/* workers = 0: one per CPU. cache_bytes = 0 disables the heap. version = 0: newest manifest. */
V9Engine *v9e_open(const char *dir, uint32_t workers, uint64_t cache_bytes, uint64_t version, char *err, size_t errlen);
void v9e_close(V9Engine *e);
/* Loads everything a query would otherwise load on first use, so later queries find it cached: a handle of every segment for every worker (master tables,
 * column types, block tables, zone maps), the CRC of every block (verify; later reads skip it), dictionaries, string tables, and, when fraction > 0, decoded
 * columns until `fraction` of the heap is used: the columns in prefer[] first, then the others from the smallest up. Slow once, then queries touch only
 * cached or mapped memory. Not to be called while queries are running on the engine. */
typedef struct { uint64_t handles, blocks, dicts, tables, cols, bytes; } V9EWarm;
int v9e_warm(V9Engine *e, int verify, double fraction, const uint32_t *prefer, uint32_t nprefer, V9EWarm *out, char *err, size_t errlen);
/* Checks every block of every segment on a background thread (private handles). v9e_verify_state: 0 running, 1 all blocks good, 2 corruption found (msg). */
int v9e_verify_background(V9Engine *e);
int v9e_verify_state(V9Engine *e, char *msg, size_t n);
uint64_t v9e_version(const V9Engine *e);
uint64_t v9e_nrows(const V9Engine *e);
uint32_t v9e_nsegments(const V9Engine *e);
uint64_t v9e_segment_rows(const V9Engine *e, uint32_t seg);
const char *v9e_segment_file(const V9Engine *e, uint32_t seg);                 /* file name inside the dataset directory */

/* Rows (ascending global ids: segment row base + physical row) where all predicates hold; segments are searched by the workers in parallel,
 * per-segment results come from / go to the heap. *rows is malloc'ed (v9_free). */
int v9e_fetch(V9Engine *e, const V9Pred *preds, uint32_t n, uint64_t **rows, uint64_t *count, char *err, size_t errlen);

/* nj jobs, one task each on the workers: job i fetches segment segs[i] with its npreds[i] predicates (taken in order from preds). Predicates are
 * physical values of that segment (text ids, datetime ticks, validity columns differ between segments, so the caller translates per segment).
 * rows[i] / counts[i]: ascending global row ids, malloc'ed (v9_free); on failure every rows[i] is NULL. */
int v9e_fetch_jobs(V9Engine *e, uint32_t nj, const uint32_t *segs, const V9Pred *preds, const uint32_t *npreds, uint64_t **rows, uint64_t *counts, char *err, size_t errlen);

/* Physical values of column `col` at ascending global rows, into out (n * itemsize bytes); segments in parallel. */
int v9e_take(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, char *err, size_t errlen);

/* Strings of text column `col` at ascending global rows, in Arrow layout: *offsets (n + 1 u64 values) into *data (UTF-8). Segments run in parallel on the
 * workers; the string tables are decoded once per segment and shared through the heap. Both buffers are malloc'ed (v9_free). */
int v9e_take_text(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, uint64_t **offsets, uint8_t **data, uint64_t *data_len, char *err, size_t errlen);
/* Position of the string key in the string table of text column `col`, per segment (idx[seg], or -1 when absent). idx has nsegments entries. */
int v9e_text_find(V9Engine *e, uint32_t col, const uint8_t *key, uint64_t klen, int64_t *idx, char *err, size_t errlen);

/* Values of a non-text logical column, ready for NumPy: as stored, except scaled doubles, which come back as doubles (m / 10^k) in n * 8 bytes.
 * rows == NULL reads the whole column (n is ignored). mask (n bytes, may be NULL) receives 1 for every null when the column has a validity column. */
int v9e_logical(V9Engine *e, uint32_t col, const uint64_t *rows, uint64_t n, void *out, uint64_t out_bytes, uint8_t *mask, char *err, size_t errlen);

/* Whole physical column over all segments into out (nrows * itemsize bytes); segments in parallel; decoded segments go through the heap. */
int v9e_read_column(V9Engine *e, uint32_t col, void *out, uint64_t out_bytes, char *err, size_t errlen);

/* hits, misses, waits (a worker waited for another's load), evictions, bytes used, entries, tasks run, budget */
void v9e_stats(const V9Engine *e, uint64_t out[8]);
void v9e_cache_clear(V9Engine *e);

/* ---- column metadata and queries by name (everything a caller needs to translate arguments happens here, in C) ---- */
typedef struct { uint32_t index, valid, count; int kind, dtype, itemsize, param, scale; } V9ColInfo;   /* kind: V9_* ; valid: validity column or V9_NO_COL; count: strings of a text table in the first segment */
uint32_t v9e_ncols(const V9Engine *e);
const char *v9e_col_name(const V9Engine *e, uint32_t i, uint32_t *len);          /* not NUL-terminated */
int v9e_col_find(const V9Engine *e, const char *name, uint32_t len, V9ColInfo *out);   /* 0, or -1 when there is no such column */

enum { V9W_NULL = 0, V9W_INT = 1, V9W_FLOAT = 2, V9W_STR = 3, V9W_BOOL = 4, V9W_TIME = 5, V9W_NEVER = 6 };
/* column == value. V9W_NULL matches nulls; V9W_TIME holds an int64 in `unit` (INT64_MIN = NaT) and is rescaled to the column's unit; a V9W_STR value for a datetime column is parsed as ISO 8601 (YYYY[-MM[-DD[Thh[:mm[:ss[.f]]]]]] or NaT); V9W_NEVER = a value the column cannot hold (matches nothing). */
typedef struct { const char *col; uint32_t col_len; int vt; int64_t i; double d; const uint8_t *s; uint64_t slen; int unit;
                 int op; int vt2; int64_t i2; double d2; const uint8_t *s2; uint64_t slen2; int unit2; } V9Where;   /* unit: of i for V9W_TIME (index into Y M W D h m s ms us ns), -1 = the column's own */
/* op = 0: column == value. op & V9P_RANGE: the column lies between the value (lower bound, when V9P_LO is set; excluded with V9P_LOX) and the second value
 * (vt2 / i2 / d2 / s2 / slen2 / unit2, upper bound, V9P_HI, V9P_HIX); a missing bound is open. Nulls are in no range; text compares bytewise (UTF-8 order). */
/* A condition on a text column, to be resolved against each segment's string table: key (and key2 for a range) are looked up there. */
typedef struct { int has; uint32_t col; const uint8_t *key; uint64_t klen; const uint8_t *key2; uint64_t klen2; int op; } V9TextCond;
/* One condition -> up to two physical predicates (a validity test and the value) or, for a text column, the key to look up in the string table (*key / *klen /
 * *tcol; the caller finds its id in each file's table). *dead = 1: nothing can match. Also used by the single-file reader. */
void v9e_condition(const V9ColInfo *ci, const V9Where *x, V9Pred out[2], uint32_t *nout, V9TextCond *tc, int *dead);
/* nq queries, query q has nw[q] conditions (all must hold) taken in order from w. Text values are looked up in every segment's string table, scaled decimals
 * and datetimes are converted, null tests use the validity columns; all segments of all queries are scanned together by the workers.
 * rows[q] (malloc'ed, v9_free) holds the ascending global row ids, counts[q] how many. A query without conditions returns every row. */
int v9e_query_many(V9Engine *e, uint32_t nq, const uint32_t *nw, const V9Where *w, uint64_t **rows, uint64_t *counts, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
