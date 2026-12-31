/* viewer.h: Markdown -> a tree -> JSON, HTML, or text for a terminal. Part of vcol.c, not installed. See ../md.h and .dmp/design/viewers.md, section 5
 *
 * Two steps, as the description of CommonMark has them: lines become blocks, then the text of each block becomes words, links, formulas. The time grows with the length of the text only: whatever is searched to
 * the end without success is not searched again. */
#ifndef VCOL_MD_VIEWER_H
#define VCOL_MD_VIEWER_H
#include "math.h"

#define MDV_DEEP 100                                                  /* blocks in each other, and likewise emphasis, links and pictures in each other */
#define MDV_NODES 4000000u

enum { MDV_DOC, MDV_GONE, MDV_QUOTE, MDV_LIST, MDV_ITEM, MDV_PARA, MDV_HEAD, MDV_CODE, MDV_HTML, MDV_RULE, MDV_TABLE, MDV_ROW, MDV_CELL, MDV_MATH, MDV_NOTE,      /* blocks */
       MDV_TEXT, MDV_SOFT, MDV_BREAK, MDV_SPAN, MDV_EM, MDV_STRONG, MDV_STRIKE, MDV_LINK, MDV_PICTURE, MDV_TAG, MDV_FORMULA, MDV_MARK };      /* within a block. SPAN: code. MARK: the number of a note */
/* a, b:   HEAD a level. LIST a the sign (- + * . )), b 1: with room between its items. ITEM a 1: a task, 2: one that is done. CODE a 1: between fences. CELL a l, c, r or 0, b 1: of the first line.
 *         FORMULA a 1: in the middle of a line of its own. LINK b 1: a bare address.
 * num:    LIST its first number. NOTE and MARK the number that is shown, 0: nobody points at it
 * at, n:  TEXT, SPAN, CODE, HTML, TAG, MATH, FORMULA their text; blocks with words: the text these come from. TABLE one letter per column
 * at2:    LINK, PICTURE the address; CODE the word behind the fence; NOTE and MARK the label. at3: the title; HEAD the name of its place, num how often it was there before */
typedef struct { uint8_t kind, a, b, high; uint32_t first, last, next, prev, line, end, num, at, n, at2, n2, at3, n3; } MdvNode;
typedef struct { uint32_t name, nname, at, n, no, at2, n2; } MdvRef;     /* [name]: at "at2" */
typedef struct {
    MdvNode *node; uint32_t n, cap;                                    /* number 0 is the document */
    WJBuf text;
    MdvRef *ref; uint32_t nref, cref, *note, nnote, cnote, shown;      /* note: nodes of notes, sorted by label */
    MdmMacros own;
    uint32_t lines; uint64_t defs;                                    /* defs: a number that is another one when references, notes or commands are others */
    const char *why;                                                  /* it was too much. NULL: nothing */
} MdvDoc;
#endif
