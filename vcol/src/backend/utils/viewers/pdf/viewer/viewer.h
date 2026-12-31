/* viewer.h: a PDF in memory. Part of vcol.c, not installed. See ../pdf.h
 *
 * Values are made once and never altered; a change puts another value in the place of an object, and taking it back puts the old one there again. */
#ifndef VCOL_PDF_VIEWER_H
#define VCOL_PDF_VIEWER_H
#include "../pdf.h"
#include "../../md/viewer/viewer.h"
#include "../../md/editor/editor.h"

#define PD_OBJECTS 8000000u
#define PD_DEEP 100                                                   /* values in each other */
#define PD_UNPACKED (512u << 20)                                      /* one stream */
#define PD_PAGES 200000u

typedef struct PdBlock { struct PdBlock *next; size_t n, at, pad; } PdBlock;
typedef struct { PdBlock *b; } PdArena;                               /* memory that goes all at once */

enum { PD_NULL, PD_BOOL, PD_INT, PD_REAL, PD_STR, PD_NAME, PD_ARR, PD_DICT, PD_STREAM, PD_REF, PD_WORD };
/* n: bytes of s, or values in a (a dictionary: pairs of name and value). REF: object i. STREAM: its bytes are s, len of them; i its object, own: it is not from the file */
typedef struct PdV { uint8_t kind, own; uint32_t n, gen; int64_t i; double f; const uint8_t *s; struct PdV *a; uint64_t len; } PdV;
typedef struct { const uint8_t *p; uint64_t n, at; PdArena *m; int refs, deep; } PdLex;

typedef struct { uint8_t kind, busy, set; uint32_t gen; uint64_t at; const PdV *v, *was; } PdObj;      /* kind 1: at byte `at`; 2: in the stream `at`. was: as the file has it */
typedef struct PdPack { struct PdPack *next; int64_t no; WJBuf t; uint32_t n; uint64_t first; } PdPack;
typedef struct { int on, r; uint8_t key[32]; uint32_t nkey; char stm, str; int meta; } PdLock;      /* stm, str: 0 nothing, 'r' RC4, 'a' AES with a key per object, 'A' AES-256 */
typedef struct { int64_t no; const PdV *d, *res; double box[4], unit; int turn; } PdPage;
typedef struct { int64_t no; const PdV *old, *now; uint32_t group; } PdStep;
struct PdFont;
struct VcolPdf {
    char *path; int change; const char *why; MdeFile file; uint8_t *all; uint64_t nall; const uint8_t *p; uint64_t n;      /* p, n: from %PDF- on; places are counted from there */
    PdArena mem; PdObj *obj; int64_t nobj, cobj, fobj; const PdV *trailer; uint64_t start; int xstream, repaired, sig; PdLock lock; int64_t lockno; PdPack *pack;      /* fobj: so many are in the file */
    PdPage *page; uint32_t npage; struct PdFont *font; uint32_t nfont;
    PdStep *step; uint32_t nstep, cstep, done, group; int64_t saved;
};
static const PdV pd_none;

/* ---------------------------------------------------------------- fonts */
typedef struct { uint32_t lo, hi, to, at, n; uint8_t w; } PdRange;     /* codes of w bytes. n > 0: a text in PdMap.text, else to + (code - lo) */
typedef struct { PdRange *r; uint32_t n, cap; WJBuf text; struct { uint8_t w, lo[4], hi[4]; } space[64]; uint32_t nspace; } PdMap;
typedef struct { uint32_t n; int size; const uint8_t *off, *data, *end; } PdIndex;
typedef struct { const char *name; const uint8_t *p; uint32_t n; } PdChars;      /* one glyph of a Type 1 font */
typedef struct PdFont {
    struct PdFont *next; const PdV *is; uint32_t id; char kind, prog; int serif, mono, bold, italic, wide, down, same;      /* kind 1, 0 (composite), 3. prog: t, c, 1, or 0: no outlines. wide: codes are UTF-16. same: codes are glyph numbers */
    double unit[6], w[256], dw; float *cw; uint32_t ncw; const char *name[256]; uint32_t uni[256]; uint16_t gid[256]; PdMap map, uc; WJBuf file, togid; int hastogid;
    const uint8_t *loca, *glyf; uint64_t nloca, nglyf; int longloca; uint32_t glyphs;
    PdIndex chars, gsub, *sub; const uint8_t *fdsel, *end; uint32_t nfd; uint16_t *set; int cid; PdIndex strings;
    PdChars *t1; uint32_t nt1; PdChars *t1sub; uint32_t nt1sub; const PdV *procs, *res;
    PdArena mem;
} PdFont;

/* ---------------------------------------------------------------- a page while it is drawn */
typedef struct PdFn { int kind; uint32_t m, n; double dom[8], *range, *c0, *c1, e, *bound, *enc, *dec; uint32_t size[4], bits, k; const uint8_t *data; uint64_t ndata; struct PdFn **in; const PdV *code; } PdFn;      /* kind 0, 2, 3, 4 */
typedef struct PdSpace { char kind; uint32_t n; const struct PdSpace *base; uint32_t top; const uint8_t *table; uint64_t ntable; const PdFn *fn; double white[3], range[4]; } PdSpace;      /* g gray, r RGB, k CMYK, l Lab, i indexed, s tint, p pattern */
typedef struct { const PdSpace *s; double c[32]; const PdV *pattern; } PdColour;
typedef struct PdState {
    struct PdState *up; double ctm[6], lw, ml, dash[16], phase, fa, la, size, tc, tw, tz, tl, rise; PdColour fill, line; int cap, join, ndash, mode; uint32_t clip, mask; const char *blend; PdFont *font;
} PdState;
typedef struct { double x, y, dx, dy, up; uint32_t at, n; int gap; } PdChar;      /* where it begins on the shown page, how far it goes, how high it is. gap 1: a blank belongs before it, 2: a new line */
typedef struct {
    VcolPdf *v; PdArena mem; WJBuf defs, body, path, clipped; uint32_t id; PdState *s; const PdV *res; double base[6], tm[6], tlm[6], w, h, x, y; int clipnext, deep, plain, words; uint64_t ops; uint32_t states;      /* plain: a glyph that has no colours of its own. words: only the text is wanted */
    PdChar *ch; uint32_t nch, cch; WJBuf text; uint64_t *seen; uint32_t nseen, cseen; int open; uint32_t oclip, omask; const char *oblend; uint32_t missing; int too;
} PdDraw;
#endif
