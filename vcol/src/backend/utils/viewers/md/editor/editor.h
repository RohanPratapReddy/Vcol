/* editor.h: one Markdown file that is open, its changes and how it is saved. Part of vcol.c, not installed. See ../md.h and .dmp/design/viewers.md, section 7
 *
 * The text lies in one piece in memory, as it is in the file, line ends as well. Each change is kept as what went and what came, not packed, so that it can be taken back. */
#ifndef VCOL_MD_EDITOR_H
#define VCOL_MD_EDITOR_H
#include "../md.h"
#include "../viewer/viewer.h"

#define MDE_KEPT (256u << 20)                                         /* bytes of old changes; then the oldest cannot be taken back any more */
#define MDE_TYPING 1000                                               /* ms between two letters that are undone together */

typedef struct { uint64_t at, nout, nin; uint8_t *out, *in; uint64_t group; int64_t ms; int typed; } MdeStep;      /* at `at` stood out, and stands in */
typedef struct { uint8_t kind; uint32_t from, to; } MdeBlock;
typedef struct { uint64_t dev, ino, size; int64_t mtime; } MdeFile;     /* what the file was when it was read or written last */
struct VcolNote {
    char *path; int change, may, fresh, mark, ends; int64_t wrong; const char *guess; uint64_t bytes;      /* may: it was opened for changes; change is 0 as well when it holds wrong bytes. fresh: there is no file yet. ends 0: LF, 1: CRLF, 2: CR. wrong -1: it is UTF-8. bytes: of a file that is no UTF-8. guess: what a wrong one may be */
    const char *as;                                                   /* the encoding of the file; NULL: UTF-8. The text here is always UTF-8 */
    uint8_t *text; uint64_t n, cap;
    MdeStep *step; uint64_t nstep, cstep, done, kept, group; int64_t saved;      /* done: so many are in the text. saved: so many were when it was saved, -1: that state cannot be reached any more */
    int64_t last_ms, first_ms;                                        /* the last change; the first one that is not saved */
    uint64_t unit, byte;                                              /* a place that is known in both units */
    MdeFile file;
    MdeBlock *seen; uint32_t nseen, seenlines; int have; uint64_t defs, front, back;      /* the last tree: its blocks; so many bytes at both ends are the same since then */
};
/* ../../hex/viewer/guess.c, which vcol.c includes later: the other encodings */
static const char *hx_name(const char *as);
static const char *hx_mark(const uint8_t *p, uint64_t n, uint32_t *l);
static uint32_t hx_mark_put(const char *as, uint8_t o[8]);
static int64_t hx_to_utf8(const char *as, const uint8_t *p, uint64_t n, WJBuf *o);
static int hx_of_utf8(const char *as, const uint8_t *p, uint64_t n, WJBuf *o, char *err, size_t errlen);
static const char *hx_may_be(const uint8_t *p, uint64_t n);
#endif
