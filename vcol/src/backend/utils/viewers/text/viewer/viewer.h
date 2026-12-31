/* viewer.h: a text as lines and columns over the bytes of a file. Part of vcol.c, not installed. See ../text.h
 *
 * The bytes, their changes, undo and saving are those of the hex editor (../../hex/editor/editor.h). Here is only what makes them a text: the encoding, and a list that says for every quarter of a megabyte how many lines end
 * before it. The list grows as far as somebody looked, and is moved along when something changes, so typing at the beginning of a large file does not count it again. */
#ifndef VCOL_TEXT_VIEWER_H
#define VCOL_TEXT_VIEWER_H
#include "../text.h"
#include "../../hex/editor/editor.h"

#define VTX_STEP (256u << 10)
#define VTX_BLOCK (64u << 10)
#define VTX_FAR (64u << 20)                                           /* a change larger than this: what is behind it is counted again */
#define VTX_SHOWN (4u << 20)
#define VTX_TAKEN (16u << 20)

typedef struct { uint64_t at, ends; } VtxMark;                        /* so many lines end before this byte */
typedef struct { uint64_t line, col, at; } VtxPos;                    /* line 0: not known */
struct VcolText {
    VcolBytes *b; const HxEnc *e; HxGuess g; int asked;               /* asked: the encoding was given, not found */
    uint32_t mark, unit; uint8_t nl[4], cr[4]; int ends, tabs;        /* ends 0: LF, 1: CRLF, 2: CR */
    VtxMark *m; uint32_t nm, cm; VtxPos last;                         /* the last one of m is how far it was counted */
    uint64_t was; int trusted; int64_t last_ms, first_ms;
};
#endif
