/* code.h: methods of classes as values of a column (SPEC 19.23): words that describe what a method does, and that nothing runs. The code is code.c, a part of vcol.c.
 *
 * THE RULE, without exception: code in a .vcol file is never executed. Not by the reader, the writer, the checker or a port, and not with an option. There is no interpreter here, no
 * translation back, nothing that imports a module by a name from a file. The words are looked at, compared and shown.
 *
 * One row is a bundle (a class, a function, a module): its methods, and for each of them words, catches, names and constants. */
#ifndef VCOL_CODE_H
#define VCOL_CODE_H
#include "graph.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { W5C_METHODS, W5C_WORDS, W5C_CATCHES, W5C_NAMES, W5C_CONSTANTS, W5C_PARTS };
/* a word: 0x1F ("inert foreign code") | op 8 bits | kind 8 | 0 8 bits | number 32 */
#define W5C_WORD(op, kind, number) (0x1Full << 56 | (uint64_t)(op) << 48 | (uint64_t)(kind) << 40 | (uint32_t)(number))
#define W5C_OP(w) ((unsigned)((w) >> 48 & 0xFF))
#define W5C_KIND(w) ((unsigned)((w) >> 40 & 0xFF))
#define W5C_NUMBER(w) ((uint32_t)(w))
/* a distance to another word as a number: 0, -1, 1, -2, 2 .. are 0, 1, 2, 3, 4 */
#define W5C_FAR(n) ((n) & 1 ? -(int64_t)(((uint64_t)(n) + 1) >> 1) : (int64_t)((n) >> 1))

/* ---- writing: a column of kind W5I_CODE. rows and valid stand in the W5In; the parts of all bundles one after the other here */
typedef struct W5CodeIn {
    const uint64_t *ends[W5C_PARTS];            /* part p of bundle r: ends[p][r-1] .. ends[p][r]. NULL: none has any (methods: never) */
    const W5In *about;                          /* one JSON document for each bundle, or NULL */
    const W5In *name, *method_about, *source;   /* for each method: its name, a text; a JSON document; its source text. The last two may be NULL */
    const uint64_t *to;                         /* 4 for each method: where its words, catches, names and constants end inside the bundle */
    const uint64_t *word, *line;                /* line: 0 unknown; NULL: all unknown */
    const uint64_t *catches;                    /* 5 for each: from, to (behind the last), handler: words of the method; depth; 0 or 1 */
    const W5In *names, *constant;               /* texts; JSON documents, null where inner says something */
    const int64_t *inner;                       /* -1, or the constant is this method of the bundle, one behind its own. NULL: all -1 */
} W5CodeIn;

/* ---- reading */
typedef struct {
    uint64_t rows; uint8_t *valid; uint64_t *ends[W5C_PARTS];
    int has_about, has_method_about, has_source;
    W5Val about, name, method_about, source, names, constant;
    uint64_t *to, *word, *line, *catches;       /* line NULL: the file has none */
    int64_t *inner;
} W5Code;
/* bundles of rows [start, start + count) of column k. Every method was verified, or nothing is given */
int w5c_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Code *o, char *err, size_t errlen);
void w5c_free(W5Code *c);
/* the rules of one method (SPEC 19.23) -> 0 and the most values its pile holds, or -1 with err */
int w5c_verify(const uint64_t *word, uint64_t n, const uint64_t *catches, uint64_t ncatches, uint64_t names, uint64_t constants, uint32_t *most, char *err, size_t errlen);
/* "get local", or NULL: no such word */
const char *w5c_word_name(uint64_t word, char out[48]);
/* for people: the methods of row `row` (name: only this one, and then its words), touches: what they would reach for: modules, global names, methods they call. Control characters are escaped */
int w5c_print(W5Many *s, uint32_t col, uint64_t row, const char *name, int touches, WJBuf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
