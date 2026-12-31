/* math.h: a formula in the notation of LaTeX -> a small tree -> MathML or text for a terminal. Part of vcol.c, not installed. Design: .dmp/design/viewers.md, section 6
 *
 * This is no TeX: a fixed list of commands (what Word has under Insert > Equation), and \newcommand for names of one's own. What is not known is shown as it stands and marked; the rest of the formula stays. */
#ifndef VCOL_MD_MATH_H
#define VCOL_MD_MATH_H
#include "../../../../vcol.h"

#define MDM_ROOM 100000u                                              /* bytes of one formula, also after names of one's own were replaced */
#define MDM_WORK 4000000u                                             /* bytes looked at while they are */
#define MDM_NEST 32                                                   /* names of one's own in each other */
#define MDM_DEEP 100                                                  /* groups in each other */

/* children, in this order; what is left out is there as MDM_NONE:
 * FRAC above, below. ROOT inside, degree. SCRIPT base, below, above. MULTI base, then pairs of below, above; behind PRE those that stand before the base. FENCE left, inside, right.
 * ACCENT base, sign. GRID lines, of cells. STYLE inside */
enum { MDM_NONE, MDM_ROW, MDM_SYM, MDM_NUM, MDM_OP, MDM_TEXT, MDM_FN, MDM_FRAC, MDM_ROOT, MDM_SCRIPT, MDM_MULTI, MDM_PRE, MDM_FENCE, MDM_ACCENT, MDM_GRID, MDM_LINE, MDM_SPACE, MDM_STYLE, MDM_BAD };
/* a of OP */
enum { MDM_O_GROW = 1, MDM_O_FENCE = 2, MDM_O_LARGE = 4, MDM_O_LIMITS = 8, MDM_O_APART = 16 };      /* grows with what is beside it; a bracket; a sum or integral; limits stand above and below; blanks around it */
/* SYM a 1: upright. TEXT a 1: bold, 2: italic, 3: typewriter. FN a MDM_O_LIMITS. OP b 1..4: a fixed size. FRAC a 1: no line, 2: slanted; b 1: large, 2: small. SCRIPT a 1: above and below, b 1: beside in a line of text.
 * ACCENT a 1: below, 2: as wide as the base, 4: a box around it. GRID a: MDM_G_, text: one letter l, c, r per column. STYLE a 1: large. */
enum { MDM_G_MIDDLE, MDM_G_GIVEN, MDM_G_ALIGNED, MDM_G_LEFT, MDM_G_SMALL };
typedef struct { uint8_t kind, a, b; uint32_t first, last, next, at, n; } MdmNode;
typedef struct { MdmNode *node; uint32_t n, cap, root; WJBuf text; const char *why; } MdmTree;      /* why: what is wrong with it, NULL: nothing */

/* names of one's own of one document */
typedef struct { uint32_t name, nname, body, nbody, args, no; } MdmMacro;
typedef struct { MdmMacro *m; uint32_t n, cap; WJBuf text; } MdmMacros;

typedef struct { const char *name, *c; char kind, group; } MdmSign;
#endif
