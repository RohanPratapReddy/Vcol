/* viewer.h: bytes -> rows, characters, values, other notations. Part of vcol.c, not installed. See ../hex.h and .dmp/design/viewers.md, section 3
 *
 * Everything here works on a few bytes that were read before; nothing knows the file. What cannot be shown says why, nothing is guessed. */
#ifndef VCOL_HEX_VIEWER_H
#define VCOL_HEX_VIEWER_H
#include "../../../../vcol.h"

typedef struct { uint32_t cp, cp2, n; const char *why; } HxChar;      /* the next character: n bytes. cp2: a second one that belongs to it (Big5). why: these n bytes are none */
typedef struct {
    const char *name; uint8_t unit, column;                           /* bytes that it is counted in; column 1: one byte is always one character */
    void (*get)(const uint8_t *p, uint64_t n, HxChar *c);             /* n > 0. NULL: only as a whole (UTF-7) */
    int (*put)(uint32_t cp, uint8_t *o);                              /* -> bytes, at most 6; 0: it has no such character */
    char back;                                                        /* how a beginning is found in the middle: 0 anywhere, u as in UTF-8, w pairs of two bytes each, d a byte below 0x30 */
} HxEnc;
typedef struct { const char *name; const char *(*put)(const uint8_t *p, uint64_t n, WJBuf *o); const char *(*get)(const uint8_t *s, uint64_t n, WJBuf *o); } HxForm;      /* bytes as text and back. -> what is wrong, NULL: nothing */
typedef struct { const char *name; uint8_t n; char kind; } HxNum;     /* kind: i, u, f float64, s float32, h float16, b bfloat16 */
static void hx_bad(HxChar *c, uint64_t n, const char *why) { c->n = (uint32_t)n; c->cp = 0xFFFD; c->why = why; }
static void hx_is(HxChar *c, uint64_t n, uint32_t cp) { c->n = (uint32_t)n; c->cp = cp; }
#define HX_CUT "it is cut off"
#define HX_NONE "there is no such character"
#endif
