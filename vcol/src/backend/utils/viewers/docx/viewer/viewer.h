/* viewer.h: a Word file in memory. Part of vcol.c, not installed. See ../docx.h
 *
 * A part of XML is a text that only grows, and nodes that point into it. A change adds new text and new nodes and hangs them in the place of the old ones; these stay, so taking a change back is hanging them in again. A node
 * under which nothing changed is written by copying its bytes. */
#ifndef VCOL_DOCX_VIEWER_H
#define VCOL_DOCX_VIEWER_H
#include "../docx.h"
#include "../../md/viewer/viewer.h"
#include "../../md/editor/editor.h"

#define DXZ_PARTS 65535u
#define DXX_NODES 30000000u
#define DXX_DEEP 250
#define DXV_LEVELS 9

typedef struct { char *name; const uint8_t *p; uint64_t n, size; uint32_t crc, time; uint16_t how, flags; WJBuf own; int changed; } DxzPart;      /* p, n: packed, in the file. own: unpacked, new when changed */
typedef struct { uint8_t *file; uint64_t n; DxzPart *part; uint32_t np, cp; uint64_t out; } DxzFile;      /* out: bytes that were unpacked by now */

/* a node: an element, or text between elements (nm 0). at..z in the text of its tree; in: behind its opening tag, back: its closing tag (both z when it has none) */
typedef struct { uint64_t at, in, back, z; uint32_t name; uint16_t nm; uint8_t changed; uint32_t up, first, last, next, prev; } DxxNode;
typedef struct { WJBuf t; DxxNode *x; uint32_t n, cap; } DxxTree;      /* number 0 is the document */

typedef struct { int8_t b, i, u, s, caps, small, up, hide; uint8_t mark; uint32_t size, colour, fill; char font[64]; } DxLook;      /* up 1: raised, -1: lowered. size in half points. colour, fill: DXV_NONE */
typedef struct { uint8_t align, page, rule; int32_t left, right, first, before, after, line; int linekind; uint32_t num, depth, fill; int outline; } DxPara;      /* lengths in twentieths of a point. num 0: no list. outline 9: no heading */
#define DXV_NONE 0xFF000000u
typedef struct { char *id, *name, *based; int kind, first; uint32_t node; } DxStyle;      /* kind: p, c, t. first: used when nothing is said */
typedef struct { uint32_t start; char fmt; char text[64]; int32_t left, first; int has; } DxLevel;      /* fmt: 1 a A i I . (bullet) 0 (two digits) - (none) */
typedef struct { uint32_t id, abst; DxLevel level[DXV_LEVELS]; uint64_t count[DXV_LEVELS]; uint32_t seen; } DxNum;
typedef struct { char *id, *type, *to; int outside; } DxRel;
typedef struct { DxRel *r; uint32_t n; } DxRels;
typedef struct { char *part; DxxTree x; DxRels rel; } DxDoc;          /* a part that has text of its own */

typedef struct { uint32_t up, prev, next, oldfirst, oldlast, newfirst, newlast; } DxStep;      /* between prev and next hang old or new */
struct VcolPaper {
    char *path; int change, fresh, sig, macros; const char *why; MdeFile file; DxzFile z;
    DxDoc main, *head, *foot, notes, ends, comments; uint32_t nhead, nfoot; DxxTree styles, numbers; char *stylepart, *numpart, *mainpart;
    DxStyle *style; uint32_t nstyle; DxNum *num; uint32_t nnum; DxLook look0; DxPara para0;
    DxStep *step; uint32_t nstep, cstep, done; int64_t saved;
};
#endif
