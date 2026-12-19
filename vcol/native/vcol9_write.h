#ifndef VCOL9_WRITE_H
#define VCOL9_WRITE_H
/*
 * VCL9 segment writer (C). Takes finished physical columns (the logical layer - text ids, datetime ticks, scaled integers, validity -
 * stays with the caller), chooses the encoding of every column from samples the way SPEC.md section 10 describes, encodes and compresses
 * the blocks on worker threads, and writes the file: header (SHA-256), data, extension blobs, master table, footer.
 * Needs libzstd (loaded with dlopen) unless every block is stored raw (level < 0).
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    uint32_t name_len;
    int dtype;               /* 1..11, SPEC.md section 3 (11 = binary16, format revision 2) */
    const void *data;        /* nrows little-endian values */
    int scale1;              /* 0: an ordinary column; n > 0: a decimal64 column (dtype 4, revision 2) with n - 1 decimal places */
} V9WCol;

typedef struct {
    uint32_t col, kind;
    int32_t param;
    uint32_t valid_col;      /* column index of the validity column, or 0xFFFFFFFF */
    uint32_t count;
    const uint8_t *blob;     /* extension blob (the string table of a text column), may be NULL */
    uint64_t blob_len;
    int compress;            /* 1: compress the blob at the store level (stored raw when that is not smaller) */
    int optional;            /* 1: an optional record (SPEC section 6): readers that do not know its kind skip it; may share a column with one required record */
} V9WExt;

enum { V9W_BSS = 1, V9W_DELTA = 2, V9W_BITS = 4 };

/* A virtual column (format revision 2, SPEC section 14): computed at read time from one stored column, not stored itself. */
enum { V9X_YEAR = 1, V9X_MONTH = 2, V9X_DAY = 3, V9X_HOUR = 4, V9X_WEEKDAY = 5, V9X_BUCKET = 6, V9X_LENGTH = 7, V9X_BYTES = 8 };
typedef struct {
    const char *name; uint32_t name_len;
    int op;                  /* V9X_*: 1..5 read a datetime column, 6 (floor(value / param)) an integer column, 7 and 8 (characters, UTF-8 bytes) a text column */
    const char *src; uint32_t src_len;       /* the stored column it is computed from, by name */
    int64_t param;           /* V9X_BUCKET: the step (>= 1); 0 otherwise */
} V9WXform;

typedef struct {
    int level;               /* zstd level used to choose encodings; < 0: no codec, every block stored raw (profile "zero") */
    int store_level;         /* zstd level of the stored blocks (same as level unless a final level was asked for) */
    int decide_level;        /* zstd level of the trial compressions that choose encodings; < 0: use `level` */
    int allow;               /* V9W_* bits */
    uint32_t threads;        /* 0 = one per CPU, at most 64 */
    const V9WXform *xf;      /* virtual columns (transform table), or NULL */
    uint32_t nxf;
} V9WOpts;

/* Writes `path`. Returns 0 or -1 with a message in err. *file_size is the size written. */
int v9w_write(const char *path, const V9WCol *cols, uint32_t ncols, uint64_t nrows, const V9WExt *ext, uint32_t next, const V9WOpts *opt,
              uint64_t *file_size, char *err, size_t errlen);
int v9w_available(void);     /* 1 when libzstd can compress */

/* ---- logical layer: takes the user's columns as they are (numbers, bools, datetimes, text, nulls) and does everything else in C:
 * string tables and ids (parallel hash + sort), validity columns, forward fill under nulls, datetime ticks, exact decimal scaling of doubles,
 * row clustering with the permutation column, then the physical writer above. */
enum { V9T_NUM = 1, V9T_BOOL = 2, V9T_DATETIME = 3, V9T_TEXT_ARROW = 4, V9T_TEXT_UCS4 = 5 };

typedef struct {
    const char *name;
    uint32_t name_len;
    int kind;                /* V9T_* */
    int dtype;               /* V9T_NUM: SPEC.md section 3 code 1..11 */
    int unit;                /* V9T_DATETIME: index into Y M W D h m s ms us ns */
    const void *data;        /* V9T_NUM / V9T_BOOL (one byte per value) / V9T_DATETIME (int64 ticks, NaT = INT64_MIN) / V9T_TEXT_UCS4 (uint32 code points) */
    const uint8_t *valid;    /* nrows bytes, 0 = null; NULL = no nulls (ignored for datetimes: NaT is their null) */
    const uint8_t *valid_bits; /* alternative: Arrow validity bitmap (bit i, little endian, 1 = valid) */
    const int64_t *offsets;  /* V9T_TEXT_ARROW: nrows + 1 offsets into text */
    const uint8_t *text;     /* V9T_TEXT_ARROW: UTF-8 bytes */
    uint32_t width;          /* V9T_TEXT_UCS4: code points per item (fixed width, padded with zeros) */
    int scale1;              /* V9T_NUM with dtype 4: 0 = integers, n > 0 = decimal64 with n - 1 decimal places */
} V9TCol;

typedef struct {
    V9WOpts w;
    int raw_text;            /* string tables stored uncompressed */
    int cluster_col;         /* index of the column to sort rows by (stored with a permutation column), or -1 */
    int scale_level;         /* zstd level used to decide exact decimal scaling when w.level < 0 */
    uint64_t spill_above;    /* > 0: physical columns of at least this many bytes are kept in mapped temporary files, not in memory */
} V9TOpts;

int v9t_write(const char *path, const V9TCol *cols, uint32_t ncols, uint64_t nrows, const V9TOpts *opt, uint64_t *file_size, char *err, size_t errlen);

/* Python objects (None / str) -> Arrow offsets + UTF-8 text, in C. See vcol9_write.c. 0 ok, 1 = some item is neither None nor str, -1 out of memory. */
typedef const char *(*V9PyUtf8Fn)(void *obj, int64_t *size);
int v9p_strings(void *const *items, uint64_t n, void *none, V9PyUtf8Fn as_utf8, void (*err_clear)(void), const uint8_t *keep, uint8_t *valid,
                int64_t **offsets, uint8_t **text, uint64_t *nvalid);

typedef long long (*V9PyLongFn)(void *obj, int *overflow);
typedef double (*V9PyFloatFn)(void *obj);
/* Python numbers (int / float / bool / None) -> int64, float64 or bool bytes (kind 2 / 3 / 1) and a validity array; see vcol9_write.c. */
int v9p_numbers(void *const *items, uint64_t n, void *none, void *t_bool, void *t_int, void *t_float, V9PyLongFn as_long, V9PyFloatFn as_float,
                void (*err_clear)(void), const uint8_t *keep, uint8_t *valid, int *kind, void **data, uint64_t *nvalid);

/* ---- tables larger than memory: chunks are spilled to files next to `path` (removed afterwards), then written from the mapped files.
 * Every chunk has the same columns and types (text may switch between Arrow and UCS-4); nullability may vary between chunks. */
typedef struct V9Spill V9Spill;
V9Spill *v9s_open(const char *path, const V9TOpts *opt);
int v9s_push(V9Spill *s, const V9TCol *cols, uint32_t ncols, uint64_t nrows, char *err, size_t errlen);
int v9s_finish(V9Spill *s, uint64_t *file_size, char *err, size_t errlen);   /* writes the file, frees the spill; also on failure */
void v9s_abort(V9Spill *s);                                                   /* discards the spill files */

#ifdef __cplusplus
}
#endif
#endif
