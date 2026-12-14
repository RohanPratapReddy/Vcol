#ifndef VCOL_READ_H
#define VCOL_READ_H

/*
 * Pure-C VCL7 reader: full decode, projection and filtered scans with no Python involved.
 * Built on vcol_open_at() (prefix, CRC and structural validation) and used by the `vcol` CLI.
 *
 * Optional runtime dependency: libzstd.so.1 (loaded with dlopen on first use, no headers needed).
 * Files that use the zstd or text codecs fail with a clear error when it is missing.
 */

#include <stdint.h>
#include <stdio.h>
#include "vcol_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VcolFile VcolFile;

#define VCOLF_DEFAULT_MAX_COLUMN_BYTES (1ULL << 30)

typedef enum { VCOLF_CSV = 0, VCOLF_JSONL = 1 } VcolOutFormat;

typedef struct {
    const char *const *columns;      /* projection by name (input order is kept); NULL = all columns */
    uint32_t n_columns;
    const char *const *where_cols;   /* equality predicates, ANDed; value "null" matches NULL cells */
    const char *const *where_vals;
    uint32_t n_where;
    VcolOutFormat format;
    int row_id;                      /* prefix every row with its global row number (`_row`) */
    uint64_t limit;                  /* maximum rows to emit from this file; 0 = unlimited */
} VcolDumpOpts;

/* Opens the VCL7 file stored at [offset, offset+length) of `path` (length 0 = to the end of the file).
 * `max_column_bytes` caps any single decoded blob (decompression-bomb guard; 0 = default).
 * Returns NULL and fills `err` on failure. */
VcolFile *vcolf_open(const char *path, uint64_t offset, uint64_t length, uint64_t max_column_bytes,
                     char *err, size_t errlen);
void vcolf_close(VcolFile *f);

uint64_t vcolf_rows(const VcolFile *f);

/* Checks the CRC of every column and chunk blob. Returns 0, or -1 with `err` set. */
int vcolf_verify(VcolFile *f, char *err, size_t errlen);

/* Human-readable (json = 0) or JSON (json = 1) description of the file. */
int vcolf_inspect(const VcolFile *f, FILE *out, int json);

/* Writes the table (original row order) to `out`. When `row_base` is used by a container, row ids are
 * row_base + local row. Emits the CSV header line when `header` is set. Returns the number of rows
 * written, or -1 with `err` set. */
int64_t vcolf_dump(VcolFile *f, FILE *out, const VcolDumpOpts *opts, uint64_t row_base, int header,
                   char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* VCOL_READ_H */

/* ---- fetch path: equality predicates on stored (sub-)columns -> physical row numbers ----------------------
 * One call resolves each value to its dictionary id (binary search when the dictionary is sorted), prunes
 * chunks through the MSB directory, scans only the surviving chunks' id arrays and applies filters on
 * per-row (table 0) columns. Values must already be translated to the stored representation (scaled ints,
 * datetime parts, int_delta base/delta ...); `column` is the stored column name. */
enum { VCOLF_P_INT = 0, VCOLF_P_UINT = 1, VCOLF_P_FLOAT = 2, VCOLF_P_TEXT = 3 };

typedef struct {
    const uint8_t *column;              /* stored column name (UTF-8, not necessarily NUL-terminated) */
    uint32_t column_len;
    int32_t kind;                       /* VCOLF_P_* */
    int64_t i;                          /* kind INT */
    uint64_t u;                         /* kind UINT */
    double d;                           /* kind FLOAT */
    const uint8_t *s;                   /* kind TEXT (UTF-8) */
    uint64_t slen;
} VcolPred;

/* Returns the number of matching physical rows (ascending), or -1 on error. *rows is malloc'd (release it
 * with vcolf_free_rows) and is NULL when the count is 0. All predicates must hold (AND). */
int64_t vcolf_query(VcolFile *f, const VcolPred *preds, uint32_t n_preds, uint32_t **rows, char *err, size_t errlen);
void vcolf_free_rows(uint32_t *rows);

/* Transform (raw column) catalogue: lets a caller translate predicates on raw columns into predicates on
 * stored sub-columns without parsing the header itself. Kinds: 0 datetime, 1 float_scaled, 2 int_delta,
 * 3 raw_numeric, 4 text, 5 float_bss, 6 float_scaled_bss. */
typedef struct {
    int32_t kind;
    uint32_t param;                     /* transform parameter bits (see SPEC) */
    uint32_t nsub;                      /* number of stored sub-columns */
    uint32_t scale_exp;                 /* decimal exponent of the first sub-column (scaled floats) */
    int32_t nullable;                   /* the raw column has a validity bitmap */
} VcolTransformInfo;

int32_t vcolf_transform_index(const VcolFile *f, const uint8_t *name, uint32_t len);          /* -1 if absent */
int vcolf_transform_info(const VcolFile *f, int32_t idx, VcolTransformInfo *out);
const uint8_t *vcolf_transform_sub_name(const VcolFile *f, int32_t idx, uint32_t k, uint32_t *len);

/* vcolf_query + null semantics (an equality never matches a NULL) + mapping to input row order. This is the
 * complete fetch: the returned rows are the final answer, ascending. */
int64_t vcolf_fetch(VcolFile *f, const VcolPred *preds, uint32_t n_preds, uint32_t **rows, char *err, size_t errlen);

/* Stored (sub-)column enumeration, for tools and the fuzz harness. */
uint32_t vcolf_stored_columns(const VcolFile *f);
const uint8_t *vcolf_stored_column_name(const VcolFile *f, uint32_t i, uint32_t *len);

/* Maps physical row numbers to input-order row numbers in place and sorts them ascending (a no-op when the
 * file keeps input order). Checks that the stored permutation is in range and a bijection. Returns 0 or -1. */
int vcolf_to_original(VcolFile *f, uint32_t *rows, uint64_t n, char *err, size_t errlen);
