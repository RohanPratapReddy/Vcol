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
int vcolf_verify(const VcolFile *f, char *err, size_t errlen);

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
