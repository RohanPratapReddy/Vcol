#ifndef VCOL_H
#define VCOL_H
/*
 * libvcol: read and write .vcol (VCL9) files from C, in the style of a JSON library: open a file or a buffer, ask for columns, get plain arrays back.
 *
 *     char err[256];
 *     vcol_file *f = vcol_open_path("t.vcol", 0, err, sizeof err);
 *     vcol_column c;
 *     vcol_read(f, 0, &c, err, sizeof err);            // c.data: c.n values of type c.type / c.bits, c.valid: NULL or c.n bytes (0 = null)
 *     ...
 *     vcol_column_free(&c);
 *     vcol_close(f);
 *
 *     vcol_table *t = vcol_table_new(nrows);            // writing: the table borrows your arrays until the write returns
 *     vcol_table_add(t, &col, err, sizeof err);
 *     vcol_write_path(t, "out.vcol", NULL, NULL, err, sizeof err);     // or vcol_write_mem(t, NULL, &buf, &len, err, sizeof err)  (the "dumps" of this library)
 *     vcol_table_free(t);
 *
 * Every function that can fail returns 0 (or a pointer) on success and -1 (or NULL) with a message in err. A file or buffer is untrusted input: every offset,
 * length and count in it is checked before use and every block's CRC-32 is verified when the block is read (pass VCOL_SKIP_CRC to skip that).
 * Values are little-endian and in the order of the rows as they were written (a clustered file is put back in its original row order).
 * A vcol_file is not thread-safe: use one handle per thread, or one thread at a time. Reading a column uses several threads inside the call.
 * Compressed blocks need libzstd.so.1 (found with dlopen when first needed); nothing else is required at run time.
 * Not covered here: container files (several column groups, appended chunks) and virtual columns (SPEC sections 14 and 15); the Python package handles those.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#define VCOL_ABI 1                 /* changes only when an existing struct or function changes incompatibly */
const char *vcol_version(void);    /* "0.10.0" */

enum {
    VCOL_INT = 1,                  /* signed integer, bits 8 16 32 64 */
    VCOL_UINT = 2,                 /* unsigned integer, bits 8 16 32 64 (64-bit values stay below 2^63) */
    VCOL_FLOAT = 3,                /* IEEE 754 binary16 (stored as uint16), binary32, binary64; bits 16 32 64. Scaled columns are returned as binary64 */
    VCOL_BOOL = 4,                 /* one byte per value, 0 or 1 */
    VCOL_DATETIME = 5,             /* int64 ticks since 1970-01-01 in `unit`; NaT is INT64_MIN and is how a datetime column holds a null */
    VCOL_DECIMAL = 6,              /* int64 holding value * 10^scale (decimal64) */
    VCOL_TEXT = 7                  /* UTF-8 strings: n + 1 uint64 offsets into `text` */
};

/* datetime units: index into vcol_unit_name(): "Y" "M" "W" "D" "h" "m" "s" "ms" "us" "ns" */
const char *vcol_unit_name(int unit);

#define VCOL_DICTIONARY 1          /* read flag: text columns come back in dictionary form (see vcol_column.ids) */
#define VCOL_SKIP_CRC 1            /* open flag: do not check per-block CRC-32 on reads (header, footer and master table are always checked) */

typedef struct vcol_file vcol_file;

typedef struct {
    const char *name;              /* NUL-terminated, valid until vcol_close */
    uint32_t name_len;
    int type;                      /* VCOL_* */
    int bits;                      /* VCOL_INT / UINT / FLOAT: width in bits; 0 otherwise */
    int unit;                      /* VCOL_DATETIME: 0..9 */
    int scale;                     /* VCOL_DECIMAL: places after the decimal point */
    int nullable;                  /* 1: the column can hold nulls (vcol_read returns a valid array) */
} vcol_info;

/* One decoded or to-be-written column. After vcol_read every pointer is owned by the column (vcol_column_free); `name` points into the file handle.
 * For writing, fill in name, type, bits / unit / scale as needed, n, data (or offsets + text) and optionally valid; the table only borrows them. */
typedef struct {
    const char *name;
    uint32_t name_len;             /* for writing, 0 means the name is NUL-terminated */
    int type, bits, unit, scale;
    uint64_t n;                    /* rows */
    void *data;                    /* n values (not for VCOL_TEXT) */
    uint8_t *valid;                /* NULL: no nulls; else n bytes, 1 = value, 0 = null (the value under a null is unspecified) */
    uint64_t *offsets;             /* VCOL_TEXT: n + 1 offsets, offsets[0] = 0, non-decreasing */
    char *text;                    /* VCOL_TEXT: the UTF-8 bytes, offsets[n] of them */
    uint64_t text_len;
    /* Text in dictionary form (how the file stores it): ids != NULL means row i is the string ids[i] of a dictionary of dict_n strings; offsets then has dict_n + 1
     * entries and text holds the dictionary's bytes. vcol_read_columns returns this form with VCOL_DICTIONARY (no per-row copy of the strings: for columns with
     * few distinct values it is far cheaper); vcol_table_add accepts either form. */
    uint32_t *ids;
    uint64_t dict_n;
} vcol_column;

/* ---------------------------------------------------------------- reading */
/* Opens a file / a buffer. The buffer must stay alive and unchanged until vcol_close. flags: 0 or VCOL_SKIP_CRC. */
vcol_file *vcol_open_path(const char *path, int flags, char *err, size_t errlen);
vcol_file *vcol_open_mem(const void *buf, uint64_t len, int flags, char *err, size_t errlen);
void vcol_close(vcol_file *f);

uint64_t vcol_nrows(const vcol_file *f);
uint32_t vcol_ncols(const vcol_file *f);                                   /* stored columns that hold data (hidden helper columns are not counted) */
int vcol_info_get(const vcol_file *f, uint32_t col, vcol_info *out);       /* 0, or -1 for a column index out of range */
int64_t vcol_find(const vcol_file *f, const char *name);                   /* column index or -1 */

/* Decodes one column, or n columns with the physical blocks spread over `threads` threads (0 = up to 8 CPUs, or VCOL_THREADS). out[] holds n columns.
 * flags: 0 or VCOL_DICTIONARY. */
int vcol_read(vcol_file *f, uint32_t col, vcol_column *out, char *err, size_t errlen);
int vcol_read_columns(vcol_file *f, const uint32_t *cols, uint32_t n, vcol_column *out, uint32_t threads, int flags, char *err, size_t errlen);
void vcol_column_free(vcol_column *c);                                    /* frees what vcol_read allocated; safe on a zeroed column */

/* Checks everything: every block's CRC and decode, padding, dictionaries, string tables, row permutation. */
int vcol_verify(vcol_file *f, char *err, size_t errlen);

/* ---------------------------------------------------------------- writing */
typedef struct {
    int level;                     /* zstd level of the stored blocks, 1..22 (default 6) */
    int zero;                      /* 1: profile "zero": nothing is compressed (the file is bigger and decodes without zstd) */
    int bss, delta, bits;          /* encodings the writer may choose: byte-split, delta, bit-packing (defaults 1 1 1) */
    uint32_t threads;              /* 0 = one per CPU */
    const char *cluster_by;        /* name of a column to sort the rows by (an index: lookups on it skip blocks), or NULL */
} vcol_options;
void vcol_options_default(vcol_options *o);

typedef struct vcol_table vcol_table;
vcol_table *vcol_table_new(uint64_t nrows);
void vcol_table_free(vcol_table *t);
/* Adds a column (n must equal nrows). Names are non-empty, unique and do not start with a NUL byte. The arrays are borrowed until the table is written.
 * Text must be valid UTF-8 with sound offsets: both are checked. Doubles are stored exactly as decimals ("scaled") when that is smaller and loses nothing. */
int vcol_table_add(vcol_table *t, const vcol_column *col, char *err, size_t errlen);

/* Writes the table to a file (opts NULL = defaults; *file_size may be NULL), or into a malloc'ed buffer (free with vcol_free). */
int vcol_write_path(vcol_table *t, const char *path, const vcol_options *opts, uint64_t *file_size, char *err, size_t errlen);
int vcol_write_mem(vcol_table *t, const vcol_options *opts, void **buf, uint64_t *len, char *err, size_t errlen);
void vcol_free(void *p);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif
#ifdef __cplusplus
}
#endif
#endif
