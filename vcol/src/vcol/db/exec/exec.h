/* exec.h: values and expressions for the query commands (design section 26). It knows no language: sql/query.c and nosql/query.c turn commands into these trees, and what the
 * styles do differently stands in one table (xstyle). The code is in exec.c, which db.c includes. Internal: programs use the functions of db.h. */
#ifndef VCOL_EXEC_H
#define VCOL_EXEC_H
#include "../../vcol.h"

enum { XV_NULL, XV_BOOL, XV_INT, XV_FLOAT, XV_DEC, XV_DATE, XV_TEXT, XV_BYTES, XV_JSON };
typedef struct {
    uint8_t t, sc;                              /* sc: places of a decimal, unit of a date */
    uint64_t n;                                 /* bytes of p */
    union { int64_t i; double f; __int128 d; const uint8_t *p; } v;        /* whole numbers above int64 are decimals with 0 places */
} XVal;

/* memory that goes all at once: what one row, or one command, needs */
typedef struct XBlk { struct XBlk *next; uint64_t cap, at; } XBlk;
typedef struct { XBlk *b; uint64_t used, max; } XMem;                  /* max 0: no limit */
void *xm_get(XMem *m, uint64_t n);                                    /* NULL: over the limit */
void xm_clear(XMem *m);                                               /* keeps one block */
void xm_free(XMem *m);

enum {
    XO_CONST, XO_COL, XO_PARAM, XO_SLOT,        /* slot: a value worked out elsewhere, an aggregate for example */
    XO_NOT, XO_NEG, XO_AND, XO_OR,
    XO_ADD, XO_SUB, XO_MUL, XO_DIV, XO_IDIV, XO_MOD, XO_CAT,
    XO_EQ, XO_NE, XO_LT, XO_LE, XO_GT, XO_GE, XO_SAME,       /* same: IS NOT DISTINCT FROM, <=> of MySQL, IS of SQLite */
    XO_ISNULL, XO_IN, XO_LIKE, XO_ILIKE,        /* in: a[0] in a[1..]; like: a[0], pattern, escape or nothing */
    XO_CASE,                                    /* when, then, when, then .., else */
    XO_CAST, XO_GET, XO_GETTEXT,                /* get: -> and ->> of a document */
    XO_FN, XO_CALL                              /* call: by the owner of the context, for subqueries and stored programs */
};
struct XFn;
typedef struct XE { int op; uint32_t n; struct XE **a; XVal v; uint32_t at; uint8_t to, sc; const struct XFn *fn; void *own; } XE;      /* at: column, parameter, slot. to, sc: cast */

typedef struct {
    int kind;                                   /* VDB_POSTGRES .. */
    int div0_null;                              /* x / 0: null, else an error */
    int div_whole;                              /* 7 / 2 = 3 */
    int overflow_float;                         /* a whole number that grows too large becomes a float, else an error */
    int cat_null;                               /* 'a' || null: null (all but none so far) */
    int fold_case;                              /* texts compare without regard to case (ASCII letters) */
    int like_fold;                              /* LIKE does too */
    int like_escape;                            /* a backslash escapes in LIKE unless something else is named */
    int loose;                                  /* text where a number is wanted: 1 its beginning counts, 2 only when all of it is one, 0 all of it must be one */
    int null_first;                             /* the place of nulls in ascending order */
} XStyle;
const XStyle *xstyle(int kind);
/* Many values that others are compared with: a table by hash, the smallest and the largest. All of one kind, so that comparing them can neither fail nor convert */
typedef struct { const XVal *v; uint32_t w; uint64_t cap, seed; uint64_t *slot; int cls, nulls, dec, real; const XVal *lo, *hi; } XSet;
enum { XSET_LEAST = 16 };                       /* for fewer values the plain loop is as fast */


typedef struct XCtx {
    const XStyle *s;
    const XVal *col, *param, *slot; uint32_t ncol, nparam, nslot;
    XMem *mem;
    int64_t now_us;                             /* one time for the whole command */
    int (*call)(struct XCtx *c, const XE *e, XVal *out); void *own, *run;
    int code; char *err; size_t errlen;
} XCtx;
int x_eval(XCtx *c, const XE *e, XVal *out);                          /* 0, or -1 with c->code and c->err */
int x_true(XCtx *c, const XE *e);                                     /* 1 true, 0 false or null, -1 */
int x_cmp(XCtx *c, const XVal *a, const XVal *b, int *r);             /* r: -1, 0, 1; neither may be null */
int x_order(const XStyle *s, const XVal *a, const XVal *b);           /* a total order for sorting, nulls by the style */
int x_cast(XCtx *c, const XVal *a, int to, int sc, XVal *out);
int x_text(XCtx *c, const XVal *a, XVal *out);                        /* as the client sees it */
const struct XFn *x_fn(const char *name, uint64_t n, uint32_t nargs, int *known);      /* NULL: no such function, or (known = 1) not with so many arguments */
#endif
