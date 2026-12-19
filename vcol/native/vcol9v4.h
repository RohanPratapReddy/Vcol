#ifndef VCOL9V4_H
#define VCOL9V4_H
/*
 * Compound layout (footer version 4). Scalar columns are encoded by the VCL9 writer (vcol9_write.c) and validated by the VCL9 reader
 * (vcol9_read.c): their data, partition entries and master records are those of version 3. Version 4 adds the split column tables, the
 * metadata section with a SHA-256 digest of every data region, nominal / ordinal label tables, array columns stored as plain element
 * blocks (representation A) and verbatim file and document columns stored as chunks (representation C).
 */
#include <stddef.h>
#include <stdint.h>
#include "vcol9_read.h"
#include "vcol9_write.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { V4K_SCALAR = 0, V4K_ARRAY = 1, V4K_FILES = 2, V4K_LABELS = 3, V4K_BLOB = 4 };
enum { V4C_NONE = 0, V4C_IMAGE = 1, V4C_TENSOR = 2 };           /* array codec: plain element blocks, GSRVQ images, GSRVT tensors */
enum { V4D_IMAGE = 0xE1, V4D_VIDEO = 0xE2, V4D_AUDIO = 0xE3, V4D_VECTOR = 0xE4, V4D_MATRIX = 0xE5, V4D_TENSOR = 0xE6, V4D_AV = 0xE7, V4D_TABLE = 0xEC,
       V4D_NOMINAL = 0xE8, V4D_ORDINAL = 0xE9, V4D_JSON = 0xEA, V4D_YAML = 0xEB };

typedef struct {
    int kind;                      /* V4K_* */
    uint32_t dtype;                /* logical dtype: 0x40.. int, 0x50.. uint, 0x61.. float, 0x30 bool, 0x70.. char, 0x90 string,
                                      0xC0004000 | places decimal64, V4D_* */
    V9TCol t;                      /* name always; for scalar and label columns the values, as for v9t_write (t.valid = nulls) */
    const void *data;              /* arrays: nrows * prod(shape) elements */
    uint32_t elem;                 /* arrays and files: element code (0x50 uint8, 0x62 float32, ...) */
    uint32_t rank;
    uint64_t shape[8];             /* arrays: shape of one row */
    const uint8_t *const *items;   /* files: nrows pointers (ignored where valid is 0) */
    const uint64_t *lens;
    const uint16_t *fmts;          /* format id per row (layout: 1 PNG, 2 JPEG, ..., 48 JSON, 49 YAML, 255 raw) */
    const uint8_t *valid;          /* arrays and files: nrows bytes, 0 = null; NULL = no nulls */
    const uint8_t *labels;         /* label columns: the 'CLB4' table */
    uint64_t labels_len;
    const uint32_t *shapes;        /* arrays whose shape varies: nrows * rank dimensions (zeros for a null row); data is the rows back to back */
    int codec, lossy;              /* V4C_*; lossy: max_rmse is the largest error a chunk may have, else it is stored bit exact */
    double max_rmse;
    const uint8_t *blob;           /* blob columns (TABLE, AV, shredded and hashed documents): the payload */
    uint64_t blob_len;
    int mode;                      /* blob documents: 1 shredded, 2 hashed */
} V4WCol;

typedef struct {
    int level; uint32_t threads; uint64_t chunk_bytes; uint32_t chunk_rows;
    int collection;                /* 0: a table; 1: a collection (columns _id and documents only); 2: a collection with more than that */
    int32_t cluster_col;           /* the caller sorted the rows by this column (and passes a "\0perm" u4 column), or -1 */
} V4WOpts;

int v4_write(const char *path, const V4WCol *cols, uint32_t ncols, uint64_t nrows, const V4WOpts *opt, char *err, size_t errlen);

typedef struct V4File V4File;
/* Nothing but the header, the metadata section and the master table is read at open; every data region is read when first used,
 * checked against its SHA-256 on the buffer that is then decoded, and kept until close.
 * profile 0: no decoder runs (every stream stored uncompressed, no codec, file, document or blob column); 1: zstd, but no file, codec,
 * document or blob column; 2: everything. */
V4File *v4_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);   /* copies the buffer */
V4File *v4_open(const char *path, int profile, char *err, size_t errlen);
V4File *v4_open_range(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);   /* one segment of a container */
void v4_close(V4File *f);
uint64_t v4_nrows(const V4File *f);
uint32_t v4_ncols(const V4File *f);
int v4_mode(const V4File *f);                                  /* content byte: 0 structured, 1 with documents, 2 collection, 3 mixed collection */
int32_t v4_cluster(const V4File *f);                           /* the column the rows are sorted by, or -1 */
typedef struct {
    const char *name; uint32_t name_len;                       /* hidden columns start with a zero byte */
    int kind;                                                  /* V4K_* */
    uint32_t dtype, elem, rank;
    uint64_t shape[8];                                         /* zeros when the shape varies */
    int32_t v3_index;                                          /* column of v4_scalars() for scalar and label columns, else -1 */
    int32_t has_valid, codec, ragged, doc_mode;
} V4Col;
int v4_col(const V4File *f, uint32_t i, V4Col *out);
V9File *v4_scalars(V4File *f, char *err, size_t errlen);       /* the scalar columns (read with v9_*), built on first use; owned by f */
int v4_valid(V4File *f, uint32_t col, uint8_t *out, char *err, size_t errlen);                 /* nrows bytes, 1 = value present */
int v4_shape(V4File *f, uint32_t col, uint64_t row, uint64_t *shape8, char *err, size_t errlen);   /* shape of one row of an array column */
/* arrays: rows [row0, row0 + n) back to back; *size (may be called with out = NULL) is the number of bytes */
int v4_read_rows(V4File *f, uint32_t col, uint64_t row0, uint64_t n, void *out, uint64_t cap, uint64_t *size, char *err, size_t errlen);
/* files and documents: *out is malloc'ed (v9_free), NULL with *len 0 for a null row */
int v4_item(V4File *f, uint32_t col, uint64_t row, uint8_t **out, uint64_t *len, uint32_t *fmt, char *err, size_t errlen);
int v4_labels(const V4File *f, uint32_t col, const uint8_t **blob, uint64_t *len);
int v4_blob(V4File *f, uint32_t col, const uint8_t **blob, uint64_t *len, char *err, size_t errlen);   /* owned by f */
int v4_verify(V4File *f, char *err, size_t errlen);            /* reads and decodes everything, checks padding */

#ifdef __cplusplus
}
#endif
#endif
