/* check.h: the independent checking reader of files of version 5 and 6; the code is check.c. It is not part of the library: compile check.c beside it (make -f vcol/Makefile check). */
#ifndef VCOL_CHECK_H
#define VCOL_CHECK_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* A second, independent reader of files of version 5 and 6 (SPEC.md section 19), ported from the Python reader vcol/v5py.py and vcol/gsrvqpy.py.
 * It shares no code with the main reader (src/backend/vcol.c). Its purpose is checking: src/tests/cross.c
 * reads every file with both and requires the same verdict and the same bytes. It is slow and keeps little in memory.
 * The interface mirrors src/backend/vcol.h (v5_open .. v5_verify). A V5cFile is not safe for use by two threads at once. */

#define V5C_KNOWS 0x100        /* added to the profile: the caller looks at the critical extension records itself */
#define V5C_NO 0xFFFFFFFFu

typedef struct V5cFile V5cFile;
typedef struct {
    const uint8_t *name, *extra;
    uint64_t rows, width, nulls;       /* width: bytes of one row (saturated at 2^64 - 1), 0 for a column without an element type */
    uint32_t name_len, extra_len, dtype, elem, parent, space, parts;
    uint8_t role, rank, quality, order, stages;
    float target;
} V5cCol;
typedef struct { uint64_t first, rows; uint32_t chunks, levels, flags, grain, chunk, ncols; const uint8_t *tables; uint64_t tables_len; } V5cPart;

/* len 0: to the end of the file. profile 0, 1, 2 as in v5_open, plus V5C_KNOWS. NULL and a message in err when the file breaks a rule */
V5cFile *v5c_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen);
V5cFile *v5c_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen);
void v5c_close(V5cFile *f);
void v5c_info(const V5cFile *f, uint64_t out[8]);   /* rows, columns, partitions, spaces, models, content byte, cluster column, order column (V5C_NO: none) */
uint32_t v5c_model_kind(const V5cFile *f, uint32_t i);                   /* 0: no such model */
int v5c_col(const V5cFile *f, uint32_t i, V5cCol *out);
int v5c_space(const V5cFile *f, uint32_t i, uint64_t out[3]);            /* parent space, rows, ends column (V5C_NO: none) */
const uint8_t *v5c_extra(const V5cFile *f, uint32_t part, uint64_t *len); /* metadata part 5 or 6, checked at open; NULL: none */
/* rows [start[k], start[k] + count[k]) of a column, one range after the other; out_len must be the size of all of them */
int v5c_read(V5cFile *f, uint32_t col, const uint64_t *start, const uint64_t *count, uint64_t n, uint8_t *out, uint64_t out_len, char *err, size_t errlen);
/* the k-th partition of a column; tables: its level tables, row map and chunk table (the block up to the first chunk) */
int v5c_part(V5cFile *f, uint32_t col, uint32_t k, V5cPart *out, char *err, size_t errlen);
int v5c_verify(V5cFile *f, char *err, size_t errlen);   /* digests, padding, level tables, every chunk of every column and every model */
/* the rules of SPEC-SAFE.md for a file that v5c_verify accepted: its structure (S1 .. S16) and its values (section 3). no_nan 1: no NaN and no infinity */
int v5c_safe(V5cFile *f, int no_nan, char *err, size_t errlen);
/* SPEC 19.16 to 19.18 for every tree, graph and state machine of a file that v5c_verify accepted. -> how many such columns there are, or -1 */
int64_t v5c_trees(V5cFile *f, char *err, size_t errlen);
/* the form of a signature block behind an image (SPEC-SAFE.md 6.1) -> length of the image (len: there is no block), or -1. It does not say that a signature is right */
int64_t v5c_signed(const uint8_t *b, uint64_t len, char *err, size_t errlen);
/* a seal (SPEC-SAFE.md 9), read without seal.c: its form, its index and the digest of every piece of the content; not the proofs, which need a key: it does not say who sealed the file.
 * v5c_open and v5c_db_verify do the same first. what: kind and flags (1 hidden: the rest cannot be checked without a key), or NULL. -> length of the content (without a seal: of the file without
 * its correction block), or -1 */
int64_t v5c_sealed(const char *path, uint8_t what[2], char *err, size_t errlen);
/* a database file (trailer version 5, SPEC 20): file root, pages, database roots, table heads, rules, segment lists, and every segment as v5c_verify does.
 * The state in the file itself; commits that are only in path.wal are not looked at. The number of segments, or -1 */
int64_t v5c_db_verify(const char *path, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
