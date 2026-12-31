/* editor.h: one file that is open as bytes, its changes and how it is saved. Part of vcol.c, not installed. See ../hex.h and .dmp/design/viewers.md, section 4
 *
 * The file stays as it is. What is seen is a list of pieces: these bytes of the file, then those that were typed, then again some of the file. So a change costs the same in a file of 100 GB as in one of 1 KB. */
#ifndef VCOL_HEX_EDITOR_H
#define VCOL_HEX_EDITOR_H
#include "../hex.h"
#include "../viewer/viewer.h"

#define HXE_ADDED (256u << 20)                                        /* bytes typed or pasted since the file was opened */
#define HXE_STEPS 4000000u
#define HXE_BLOCK (1u << 20)
#define HXE_LOOK (64u << 20)                                          /* up to this size the whole file is looked at for the warnings before saving */
#define HXE_KEEP (1ull << 30)                                         /* a larger one is not kept beside the new one, for undo beyond saving */
#define HXE_TYPING 1000

typedef struct { int added; uint64_t at, n; } HxePiece;               /* bytes at..at+n of the file, or of what was added */
typedef struct { uint32_t i, nold, nnew; HxePiece old[4], now[4], *more, *many; uint64_t at, out, in, group; int64_t ms; int typed; } HxeStep;      /* pieces i..: old became now; at `at` went out bytes and came in. more, many: the old and the new ones, when they are more than four */
typedef struct { int known, utf8, mark; uint64_t lf, crlf, cr; } HxeLook;
typedef struct { uint64_t at, n, from, len; } HxeHit;                 /* n bytes at `at` go, len bytes come: those at `from` in a text that goes with the list */
typedef struct { uint32_t was, nold; int64_t saved; uint64_t added; HxeStep *old; } HxeTry;
/* the bytes are changed on their way into the new file. last: nothing comes behind these */
typedef struct HxeVia HxeVia;
struct HxeVia { int (*more)(HxeVia *w, const uint8_t *p, uint64_t n, int last, WJBuf *o, char *err, size_t errlen); };
struct VcolBytes {
    char *path; int fd, change, own, fresh; MdeFile file; uint64_t size, fsize;      /* fresh: there is no file yet. own: a file of Vcol, only to look at. size: with the changes, fsize: of the file */
    HxePiece *piece; uint32_t npiece, cpiece; WJBuf added;
    HxeStep *step; uint32_t nstep, cstep, done; int64_t saved; uint64_t group;      /* as in the Markdown editor */
    uint32_t ci; uint64_t cat;                                        /* the piece that was used last, and where it begins */
    uint64_t told;                                                    /* so many of the added bytes were there when it was saved */
    void (*moved)(void *who, int after, uint64_t at, uint64_t out, uint64_t in); void *who;      /* whoever counts lines wants to know: before and after `out` bytes became `in` */
    HxeVia *via;                                                      /* only while it is saved */
    HxeLook was; HxSum sum; HxEntropy *even;                          /* even: NULL until somebody asks */
};
#endif
