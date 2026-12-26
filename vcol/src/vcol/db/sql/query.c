/* query.c: part of db.c, which includes it after sql.c. SQL commands of PostgreSQL, MySQL and SQLite (design: vcol-commands.md, part A).
 * So far: reading commands: text -> tree -> plan -> rows, all in memory, up to a limit. All memory of a tree belongs to one XMem and goes with it. */
#ifndef VCOL_DB_H
typedef int vdb_query_part_of_vcol_c;
#else

/* ================================================================ 1. trees */

typedef struct QSel QSel;
typedef struct { const char *tab, *col; } QName;                      /* XO_COL before names are resolved: own points to it; tab may be NULL ("s.t" for a table of another database) */
enum { QA_COUNT, QA_SUM, QA_AVG, QA_MIN, QA_MAX, QA_LIST, QA_JSON, QA_ALL, QA_ANY, QA_DEV, QA_DEVP, QA_VAR, QA_VARP };
typedef struct { XE *e; int desc, nulls; } QKey;                      /* nulls: 0 as the style says, 1 first, 2 last */
typedef struct { XVal *v; uint64_t n, cap; uint32_t w; } QRows;       /* rows of w values each */
/* f(..) OVER (..). fn: 0 an aggregate, else one of QW_; ref: a name from WINDOW, whole: nothing but that name. mode: 0 RANGE, 1 ROWS, 2 GROUPS; lo, hi: 0 from the start, 1 lon rows before, 2 this row, 3 after, 4 to the end */
typedef struct { int fn; XE **a; uint32_t n; const char *ref; int whole, framed, mode, lo, hi; XE **part; uint32_t npart; QKey *ord; uint32_t nord; XE *lon, *hin; const char *name; struct QAgg *g; } QWin;
enum { QW_NO = 1, QW_RANK, QW_DENSE, QW_PCT, QW_CUME, QW_NTILE, QW_LAG, QW_LEAD, QW_FIRST, QW_LAST, QW_NTH };
typedef struct QAgg { int kind, distinct; uint32_t slot; XE *arg, *sep, *filter; QKey *order; uint32_t norder; QWin *win; } QAgg;      /* XO_SLOT before the groups are planned. arg NULL: count(*) */
enum { QS_VALUE, QS_EXISTS, QS_IN, QS_ANY, QS_ALL };
typedef struct { int how, cmp; QSel *q; int done; QRows rows; int tried; XSet *set; } QSub;                       /* XO_CALL: a subquery. IN, ANY and ALL: a[0] is the value on the left, cmp the comparison */
typedef struct { XE *e; const char *as; int star; const char *of; } QOut;      /* star: *, or of.* */
enum { QJ_FIRST, QJ_INNER, QJ_LEFT, QJ_RIGHT, QJ_FULL, QJ_CROSS };
typedef struct { const char *name, *as; QSel *sub; const char **cols; uint32_t ncols; int join, natural; XE *on; const char **use; uint32_t nuse; uint64_t version; int shy; } QFrom;      /* version: FOR SYSTEM_TIME AS OF, 0: now */
typedef struct { const char *name; const char **cols; uint32_t ncols; QSel *q; } QWith;
enum { QU_NONE, QU_UNION, QU_INTERSECT, QU_EXCEPT };
struct QSel {
    QWith *with; uint32_t nwith; int recursive;
    int set, all; QSel *left, *right;                                 /* set: the rest up to order is empty */
    XE ***rows; uint32_t nrows, width;                                /* VALUES */
    int distinct; XE **on; uint32_t non;                              /* DISTINCT ON (..) */
    QOut *out; uint32_t nout;
    QFrom *from; uint32_t nfrom;
    XE *where, *having, **group; uint32_t ngroup;
    QKey *order; uint32_t norder;
    XE *limit, *offset;
    QWin *win; uint32_t nwin;                                         /* WINDOW name AS (..) */
    struct QPlan *plan; int dep;                                      /* dep: it looks at a query around it, so its answer changes with the row */
    int first;                                                        /* EXISTS: one row is enough */
    int lock, wait;                                                   /* 1 FOR SHARE, 2 FOR UPDATE; wait: 1 NOWAIT, 2 SKIP LOCKED */
};
typedef struct { Sq q; CvIn in; XMem *mem; uint32_t nparam; const char **pname; int deep, dflt, dup; uint64_t base; } Qp;      /* dflt: DEFAULT may stand in VALUES; dup: values(a) means the new row; base: where the command begins */
static XE *qp_or_default(Qp *p);
#define QP_NO(...) (p->q.bad ? -1 : (p->q.bad = vu_fail(p->q.err, p->q.errlen, VU_E_ARG, __VA_ARGS__), -1))
#define QP_NOT(what) (p->q.bad ? -1 : (p->q.bad = vu_fail(p->q.err, p->q.errlen, VU_E_UNSUPPORTED, "%s is not supported", (what)), -1))
#define QP_DEEP 200

static void *qp_get(Qp *p, uint64_t n) { void *q = xm_get(p->mem, n); if (!q) { if (!p->q.bad) p->q.bad = vu_fail(p->q.err, p->q.errlen, VU_E_LIMIT, "the command is too large"); return NULL; } memset(q, 0, (size_t)n); return q; }
/* one more place in a list; the list doubles */
static int qp_more(Qp *p, void *list, uint32_t n, size_t each) {
    void *old, *q;
    if (n && (n & (n - 1))) return 0;                                 /* room up to the next power of two */
    if (!(q = qp_get(p, (uint64_t)(n ? 2 * n : 1) * each))) return -1;
    memcpy(&old, list, sizeof old);
    if (n) memcpy(q, old, n * each);
    memcpy(list, &q, sizeof q);
    return 0;
}
static const char *qp_dup(Qp *p, const void *s, uint64_t n) { char *q = (char *)qp_get(p, n + 1); if (q && n) memcpy(q, s, (size_t)n); return q; }
static XE *qe(Qp *p, int op, uint32_t n) { XE *e = (XE *)qp_get(p, sizeof *e); if (!e) return NULL; e->op = op; e->n = n; if (n && !(e->a = (XE **)qp_get(p, n * sizeof *e->a))) return NULL; return e; }
static XE *qe1(Qp *p, int op, XE *a) { XE *e = a ? qe(p, op, 1) : NULL; if (e) e->a[0] = a; return e; }
static XE *qe2(Qp *p, int op, XE *a, XE *b) { XE *e = a && b ? qe(p, op, 2) : NULL; if (e) { e->a[0] = a; e->a[1] = b; } return e; }
static XE *qe_const(Qp *p, XVal v) { XE *e = qe(p, XO_CONST, 0); if (e) e->v = v; return e; }

static const char *qp_here(Qp *p) { return p->q.t == SQ_END ? "the end of the command" : (const char *)p->q.s.p; }
static int qp_want(Qp *p, const char *w) { if (sq_take(&p->q, w)) return 0; return QP_NO("'%s' was expected, not '%.60s'", w, qp_here(p)); }
static int qp_look(Qp *p, const char *w) { int is; sq_next(&p->q); is = sq_is(&p->q, w); p->q.back = 1; return is; }       /* the next word stays */
static int qp_enter(Qp *p) { if (++p->deep > QP_DEEP) return QP_NO("the command is nested more than %d deep", QP_DEEP); return 0; }
/* words that end an expression or a table and so cannot be a name without quotes */
static int qp_reserved(const Sq *q) {
    static const char *const w[] = {"select", "from", "where", "group", "having", "order", "limit", "offset", "fetch", "union", "intersect", "except", "on", "using", "join", "inner", "left", "right", "full", "cross", "natural", "as", "and", "or",
        "not", "in", "is", "like", "ilike", "between", "case", "when", "then", "else", "end", "for", "window", "with", "values", "set", "returning", "into", "null", "true", "false", "distinct", "all", "any", "exists", "outer", "collate", "escape", "keep", "over", "filter"};
    if (q->t != SQ_WORD) return 0;
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (ieq(q->s.p, q->s.n, w[k])) return !((ieq(q->s.p, q->s.n, "left") || ieq(q->s.p, q->s.n, "right") || ieq(q->s.p, q->s.n, "values")) && cv_peek(q->in, 0) == '(');
    return 0;
}
static const char *qp_word(Qp *p) {                                   /* the word at hand as a name: PostgreSQL makes bare names small */
    const Sq *q = &p->q;
    char *s = (char *)(uintptr_t)qp_dup(p, q->s.p, q->s.n);
    if (s && q->t == SQ_WORD && q->kind == VDB_POSTGRES) for (char *z = s; *z; z++) if (*z >= 'A' && *z <= 'Z') *z = (char)(*z + 32);
    return s;
}
static const char *qp_name(Qp *p) {
    sq_next(&p->q);
    if ((p->q.t != SQ_WORD && p->q.t != SQ_NAME) || !p->q.s.n || memchr(p->q.s.p, 0, (size_t)p->q.s.n) || qp_reserved(&p->q)) { QP_NO("a name was expected, not '%.60s'", qp_here(p)); return NULL; }
    return qp_word(p);
}
static int qp_names(Qp *p, const char ***v, uint32_t *n) {            /* (a, b) */
    if (qp_want(p, "(")) return -1;
    do { if (qp_more(p, v, *n, sizeof **v) || !((*v)[*n] = qp_name(p))) return -1; ++*n; } while (sq_take(&p->q, ","));
    return qp_want(p, ")");
}
static const char *qp_alias(Qp *p) {                                  /* AS name, or just a name; NULL: none (p->q.bad says whether that is an error) */
    if (sq_take(&p->q, "as")) { sq_next(&p->q); if (p->q.t == SQ_STR && p->q.kind != VDB_POSTGRES) return qp_dup(p, p->q.s.p, p->q.s.n); if (p->q.t != SQ_WORD && p->q.t != SQ_NAME) { QP_NO("a name was expected after AS"); return NULL; } return qp_word(p); }
    sq_next(&p->q);
    if ((p->q.t == SQ_WORD && !qp_reserved(&p->q)) || p->q.t == SQ_NAME) return qp_word(p);
    p->q.back = 1;
    return NULL;
}

/* ================================================================ 2. expressions */

static XE *qp_expr(Qp *p);
static QSel *qp_select(Qp *p);
static XE *qp_add(Qp *p);

static int qp_type(Qp *p, int *to, int *sc) {                         /* a type after CAST .. AS or :: */
    static const struct { const char *w; int to, sc; } t[] = {
        {"bool", XV_BOOL, 0}, {"boolean", XV_BOOL, 0}, {"smallint", XV_INT, 0}, {"int", XV_INT, 0}, {"integer", XV_INT, 0}, {"bigint", XV_INT, 0}, {"int2", XV_INT, 0}, {"int4", XV_INT, 0}, {"int8", XV_INT, 0}, {"signed", XV_INT, 0}, {"unsigned", XV_INT, 0}, {"tinyint", XV_INT, 0},
        {"real", XV_FLOAT, 0}, {"double", XV_FLOAT, 0}, {"float", XV_FLOAT, 0}, {"float4", XV_FLOAT, 0}, {"float8", XV_FLOAT, 0}, {"numeric", XV_DEC, 255}, {"decimal", XV_DEC, 255},
        {"text", XV_TEXT, 0}, {"varchar", XV_TEXT, 0}, {"char", XV_TEXT, 0}, {"character", XV_TEXT, 0}, {"bytea", XV_BYTES, 0}, {"blob", XV_BYTES, 0}, {"binary", XV_BYTES, 0},
        {"date", XV_DATE, 3}, {"timestamp", XV_DATE, 8}, {"timestamptz", XV_DATE, 8}, {"datetime", XV_DATE, 8}, {"json", XV_JSON, 0}, {"jsonb", XV_JSON, 0}};
    sq_next(&p->q);
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) {
        if (!sq_is(&p->q, t[k].w)) continue;
        *to = t[k].to; *sc = t[k].sc;
        if (sq_is(&p->q, "double")) sq_take(&p->q, "precision");
        if (sq_is(&p->q, "character")) sq_take(&p->q, "varying");
        if (sq_is(&p->q, "signed") || sq_is(&p->q, "unsigned")) sq_take(&p->q, "integer");
        int stamp = sq_is(&p->q, "timestamp");
        if (sq_take(&p->q, "(")) {                                    /* (precision, places) */
            int64_t a = 0, b = 0;
            sq_next(&p->q);
            if (p->q.t != SQ_NUM || !as_int(p->q.s.p, p->q.s.n, &a)) return QP_NO("a number was expected in the type");
            if (sq_take(&p->q, ",")) { sq_next(&p->q); if (p->q.t != SQ_NUM || !as_int(p->q.s.p, p->q.s.n, &b) || b < 0 || b > 30) return QP_NO("a decimal can have 0 to 30 places"); }
            if (qp_want(p, ")")) return -1;
            if (*to == XV_DEC) *sc = (int)b;
            if (*to == XV_TEXT) return QP_NOT("a conversion to a text of limited length");
        }
        if (stamp && (sq_take(&p->q, "with") || sq_take(&p->q, "without")) && (qp_want(p, "time") || qp_want(p, "zone"))) return -1;
        return qp_look(p, "[") ? QP_NOT("a conversion to an array") : 0;
    }
    return QP_NO("type '%.60s' is not known", qp_here(p));
}
static int qp_order(Qp *p, QKey **v, uint32_t *n) {                   /* after ORDER BY */
    do {
        if (qp_more(p, v, *n, sizeof **v)) return -1;
        QKey *k = &(*v)[*n];
        if (!(k->e = qp_expr(p))) return -1;
        if (sq_take(&p->q, "desc")) k->desc = 1; else sq_take(&p->q, "asc");
        if (sq_take(&p->q, "nulls")) { if (sq_take(&p->q, "first")) k->nulls = 1; else if (!qp_want(p, "last")) k->nulls = 2; else return -1; }
        ++*n;
    } while (sq_take(&p->q, ","));
    return p->q.bad ? -1 : 0;
}
static int qp_agg(const char *w, int kind) {                          /* -1: no aggregate */
    static const struct { const char *w; int a; } t[] = {{"count", QA_COUNT}, {"sum", QA_SUM}, {"avg", QA_AVG}, {"min", QA_MIN}, {"max", QA_MAX}, {"string_agg", QA_LIST}, {"group_concat", QA_LIST}, {"json_agg", QA_JSON}, {"jsonb_agg", QA_JSON}, {"json_arrayagg", QA_JSON}, {"json_group_array", QA_JSON},
        {"bool_and", QA_ALL}, {"every", QA_ALL}, {"bool_or", QA_ANY}, {"stddev", QA_DEV}, {"stddev_samp", QA_DEV}, {"stddev_pop", QA_DEVP}, {"variance", QA_VAR}, {"var_samp", QA_VAR}, {"var_pop", QA_VARP}};
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) if (!strcasecmp(w, t[k].w)) {
        if (kind == VDB_MYSQL && (!strcmp(t[k].w, "stddev") || !strcmp(t[k].w, "variance"))) return t[k].a + 1;      /* there it is that of the whole population */
        return t[k].a;
    }
    return -1;
}
static int qp_win(const char *w) { static const char *const t[] = {"row_number", "rank", "dense_rank", "percent_rank", "cume_dist", "ntile", "lag", "lead", "first_value", "last_value", "nth_value"}; for (int k = 0; k < 11; k++) if (!strcasecmp(w, t[k])) return k + 1; return 0; }
static int qp_bound(Qp *p, int *kind, XE **n) {
    if (sq_take(&p->q, "unbounded")) { if (sq_take(&p->q, "preceding")) *kind = 0; else { *kind = 4; return qp_want(p, "following"); } return 0; }
    if (sq_take(&p->q, "current")) { *kind = 2; return qp_want(p, "row"); }
    if (!(*n = qp_add(p))) return -1;
    if (sq_take(&p->q, "preceding")) *kind = 1; else { *kind = 3; return qp_want(p, "following"); }
    return 0;
}
static int qp_window(Qp *p, QWin *w) {                                /* what stands after OVER, or after WINDOW name AS */
    static const char *const own[] = {"partition", "order", "rows", "range", "groups"}; int name;
    if (!sq_take(&p->q, "(")) { w->whole = 1; return (w->ref = qp_name(p)) ? 0 : -1; }
    sq_next(&p->q); name = p->q.t == SQ_WORD || p->q.t == SQ_NAME;
    for (int k = 0; k < 5; k++) if (p->q.t == SQ_WORD && sq_is(&p->q, own[k])) name = 0;
    p->q.back = 1;
    if (name && !(w->ref = qp_name(p))) return -1;
    if (sq_take(&p->q, "partition")) { if (qp_want(p, "by")) return -1; do { if (qp_more(p, &w->part, w->npart, sizeof *w->part) || !(w->part[w->npart] = qp_expr(p))) return -1; w->npart++; } while (sq_take(&p->q, ",")); }
    if (sq_take(&p->q, "order") && (qp_want(p, "by") || qp_order(p, &w->ord, &w->nord))) return -1;
    w->hi = 2; w->framed = 1;
    if (sq_take(&p->q, "rows")) w->mode = 1; else if (sq_take(&p->q, "groups")) w->mode = 2; else if (!sq_take(&p->q, "range")) w->framed = 0;
    if (w->framed) {
        if (sq_take(&p->q, "between")) { if (qp_bound(p, &w->lo, &w->lon) || qp_want(p, "and") || qp_bound(p, &w->hi, &w->hin)) return -1; } else if (qp_bound(p, &w->lo, &w->lon)) return -1;
        if (w->lo == 4 || !w->hi || w->lo > w->hi) return QP_NO("this frame ends before it begins");
        if (qp_look(p, "exclude")) return QP_NOT("EXCLUDE in a frame");
    }
    return qp_want(p, ")");
}
static XE *qp_sub(Qp *p, int how, int cmp, XE *left) {                /* the opening bracket was read */
    QSub *s = (QSub *)qp_get(p, sizeof *s);
    XE *e = s ? qe(p, XO_CALL, left ? 1 : 0) : NULL;
    if (!e || !(s->q = qp_select(p)) || qp_want(p, ")")) return NULL;
    if (left) e->a[0] = left;
    s->how = how; s->cmp = cmp; e->own = s;
    return e;
}
static XE *qp_call(Qp *p, const char *name) {                         /* name( was read */
    if (p->dup && !strcasecmp(name, "values")) {                      /* ON DUPLICATE KEY UPDATE a = values(a) */
        QName *m = (QName *)qp_get(p, sizeof *m); XE *x = qe(p, XO_COL, 0);
        if (!m || !x || !(m->col = qp_name(p)) || qp_want(p, ")")) return NULL;
        m->tab = "excluded"; x->own = m; x->at = UINT32_MAX;
        return x;
    }
    int agg = qp_agg(name, p->q.kind), win = qp_win(name);
    XE **a = NULL, *e; uint32_t n = 0;
    int distinct = sq_take(&p->q, "distinct"), star = 0;
    QAgg *g = NULL;
    if (distinct && agg < 0) { QP_NO("DISTINCT belongs to aggregates, not to %.60s()", name); return NULL; }
    if (agg == QA_COUNT && !distinct && sq_take(&p->q, "*")) star = 1;
    else if (!qp_look(p, ")")) {
        do {
            if (qp_more(p, &a, n, sizeof *a) || !(a[n] = qp_expr(p))) return NULL;
            n++;
            if (n == 1 && !strcasecmp(name, "substring") && sq_take(&p->q, "from")) {      /* substring(x from 2 for 3) */
                if (qp_more(p, &a, n, sizeof *a) || !(a[n] = qp_expr(p))) return NULL;
                n++;
                if (sq_take(&p->q, "for")) { if (qp_more(p, &a, n, sizeof *a) || !(a[n] = qp_expr(p))) return NULL; n++; }
                break;
            }
        } while (sq_take(&p->q, ","));
    }
    if (agg >= 0 && !(p->q.kind == VDB_SQLITE && n > 1 && (agg == QA_MIN || agg == QA_MAX))) {
        if (!(g = (QAgg *)qp_get(p, sizeof *g))) return NULL;
        g->kind = agg; g->distinct = distinct; g->arg = n ? a[0] : NULL;
        if (sq_take(&p->q, "order") && (qp_want(p, "by") || qp_order(p, &g->order, &g->norder))) return NULL;
        if (agg == QA_LIST && sq_take(&p->q, "separator")) { if (!(g->sep = qp_expr(p))) return NULL; }
        else if (agg == QA_LIST && n == 2) g->sep = a[1];
        else if (n > 1) { QP_NOT("an aggregate of several values"); return NULL; }
        if (!star && !n) { QP_NO("%.60s() needs a value", name); return NULL; }
        if (agg == QA_LIST && !g->sep) { if (p->q.kind == VDB_POSTGRES) { QP_NO("string_agg() needs a separator"); return NULL; } if (!(g->sep = qe_const(p, xv_bytes(XV_TEXT, ",", 1)))) return NULL; }
    } else if (agg >= 0) name = agg == QA_MIN ? "least" : "greatest";
    if (qp_want(p, ")")) return NULL;
    if (g) {
        if (sq_take(&p->q, "filter")) { if (qp_want(p, "(") || qp_want(p, "where") || !(g->filter = qp_expr(p)) || qp_want(p, ")")) return NULL; }
        if (sq_take(&p->q, "over")) {
            if (g->distinct || g->norder) { QP_NOT("DISTINCT or ORDER BY inside an aggregate with OVER"); return NULL; }
            if (!(g->win = (QWin *)qp_get(p, sizeof *g->win)) || qp_window(p, g->win)) return NULL;
            g->win->g = g;
        }
        if ((e = qe(p, XO_SLOT, 0))) e->own = g;
        return e;
    }
    if (win) {
        static const uint8_t lo[] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2}, hi[] = {0, 0, 0, 0, 0, 1, 3, 3, 1, 1, 2};
        if (n < lo[win - 1] || n > hi[win - 1]) { QP_NO("%.60s() does not take %u values", name, n); return NULL; }
        if (qp_want(p, "over") || !(g = (QAgg *)qp_get(p, sizeof *g)) || !(g->win = (QWin *)qp_get(p, sizeof *g->win)) || qp_window(p, g->win)) return NULL;
        g->win->fn = win; g->win->a = a; g->win->n = n; g->win->g = g; g->win->name = name;
        if ((e = qe(p, XO_SLOT, 0))) e->own = g;
        return e;
    }
    if (qp_look(p, "over")) { QP_NO("%.60s() is no window function", name); return NULL; }
    int known;
    const struct XFn *f = x_fn(name, strlen(name), n, &known);
    if (!f) { if (known) QP_NO("%.60s() does not take %u values", name, n); else QP_NO("there is no function %.60s()", name); return NULL; }
    if (!(e = qe(p, XO_FN, 0))) return NULL;
    e->fn = f; e->a = a; e->n = n;
    return e;
}
static XE *qp_param(Qp *p, const char *name) {                        /* a parameter by name gets one number however often it stands there */
    XE *e = qe(p, XO_PARAM, 0);
    if (!e) return NULL;
    if (name) for (uint32_t k = 0; k < p->nparam; k++) if (p->pname[k] && !strcmp(p->pname[k], name)) { e->at = k; return e; }
    if (qp_more(p, &p->pname, p->nparam, sizeof *p->pname)) return NULL;
    p->pname[p->nparam] = name; e->at = p->nparam++;
    return e;
}
static XE *qp_param_no(Qp *p, int64_t no) {                           /* $3, ?3 */
    if (no < 1 || no > 65535) { QP_NO("parameters are counted from 1 to 65535"); return NULL; }
    while (p->nparam < (uint64_t)no) { if (qp_more(p, &p->pname, p->nparam, sizeof *p->pname)) return NULL; p->pname[p->nparam++] = NULL; }
    XE *e = qe(p, XO_PARAM, 0);
    if (e) e->at = (uint32_t)(no - 1);
    return e;
}
static XE *qp_case(Qp *p) {
    XE *of = NULL, **a = NULL, *e; uint32_t n = 0;
    if (!qp_look(p, "when") && !(of = qp_expr(p))) return NULL;
    while (sq_take(&p->q, "when")) {
        XE *w = qp_expr(p), *t;
        if (!w || (of && !(w = qe2(p, XO_EQ, of, w))) || qp_want(p, "then") || !(t = qp_expr(p))) return NULL;
        if (qp_more(p, &a, n, sizeof *a)) return NULL;
        a[n++] = w;
        if (qp_more(p, &a, n, sizeof *a)) return NULL;
        a[n++] = t;
    }
    if (!n) { QP_NO("CASE needs WHEN"); return NULL; }
    if (sq_take(&p->q, "else")) { if (qp_more(p, &a, n, sizeof *a) || !(a[n] = qp_expr(p))) return NULL; n++; }
    if (qp_want(p, "end") || !(e = qe(p, XO_CASE, 0))) return NULL;
    e->a = a; e->n = n;
    return e;
}
static XE *qp_primary(Qp *p) {
    Sq *q = &p->q; XVal v; XE *e; int64_t i;
    sq_next(q);
    if (q->t == SQ_STR || q->t == SQ_BYTES) { int bytes = q->t == SQ_BYTES; uint64_t n = q->s.n; const char *s = qp_dup(p, q->s.p, n); return s ? qe_const(p, xv_bytes(bytes ? XV_BYTES : XV_TEXT, s, n)) : NULL; }
    if (q->t == SQ_NUM) {
        if (!xv_number(q->s.p, q->s.n, 1, &v)) { QP_NO("'%.60s' is not a number", qp_here(p)); return NULL; }
        int edge = v.t == XV_DEC && !v.sc && v.v.d == -(__int128)INT64_MIN;
        if (q->kind == VDB_SQLITE && v.t == XV_DEC) v = xv_float(xv_f(&v));      /* it knows no decimals */
        if ((e = qe_const(p, v))) e->to = (uint8_t)edge;             /* with a minus before it, it is a whole number */
        return e;
    }
    if (sq_is(q, "(")) {
        if (qp_look(p, "select") || qp_look(p, "with") || qp_look(p, "values")) return qp_sub(p, QS_VALUE, 0, NULL);
        e = qp_expr(p);
        if (e && qp_look(p, ",")) { QP_NOT("a row of values here"); return NULL; }
        return e && !qp_want(p, ")") ? e : NULL;
    }
    if (sq_is(q, "?")) {
        if (q->kind == VDB_SQLITE && isdigit(cv_peek(q->in, 0))) { sq_next(q); if (!as_int(q->s.p, q->s.n, &i)) i = 0; return qp_param_no(p, i); }
        if (q->kind == VDB_POSTGRES) { QP_NO("parameters are written $1, $2 in this style"); return NULL; }
        return qp_param(p, NULL);
    }
    if (sq_is(q, "$") && isdigit(cv_peek(q->in, 0))) { sq_next(q); if (!as_int(q->s.p, q->s.n, &i)) i = 0; return qp_param_no(p, i); }
    if (q->kind == VDB_SQLITE && (sq_is(q, ":") || sq_is(q, "@") || sq_is(q, "$")) && sq_wordy(cv_peek(q->in, 0))) { char c = (char)q->s.p[0]; sq_next(q); char *w = (char *)qp_get(p, q->s.n + 2); if (!w) return NULL; w[0] = c; memcpy(w + 1, q->s.p, (size_t)q->s.n); return qp_param(p, w); }
    if (q->t == SQ_WORD) {
        if (sq_is(q, "null")) return qe_const(p, xv_null());
        if (sq_is(q, "true") || sq_is(q, "false")) { int t = sq_is(q, "true"); return qe_const(p, q->kind == VDB_POSTGRES ? xv_bool(t) : xv_int(t)); }
        if (sq_is(q, "case")) return qp_case(p);
        if (sq_is(q, "exists")) return qp_want(p, "(") ? NULL : qp_sub(p, QS_EXISTS, 0, NULL);
        if (sq_is(q, "interval")) { QP_NOT("INTERVAL"); return NULL; }
        if (sq_is(q, "cast")) {
            int to, sc;
            if (qp_want(p, "(") || !(e = qp_expr(p)) || qp_want(p, "as") || qp_type(p, &to, &sc) || qp_want(p, ")") || !(e = qe1(p, XO_CAST, e))) return NULL;
            e->to = (uint8_t)to; e->sc = (uint8_t)sc;
            return e;
        }
        if ((sq_is(q, "date") || sq_is(q, "timestamp")) && sq_space(q) == '\'') {      /* DATE '2024-05-01' */
            int sc = sq_is(q, "date") ? 3 : 8;
            if (!(e = qe1(p, XO_CAST, qp_primary(p)))) return NULL;
            e->to = XV_DATE; e->sc = (uint8_t)sc;
            return e;
        }
        if ((sq_is(q, "current_timestamp") || sq_is(q, "current_date")) && cv_peek(q->in, 0) != '(') { int known; const struct XFn *f = x_fn((const char *)q->s.p, q->s.n, 0, &known); if ((e = qe(p, XO_FN, 0))) e->fn = f; return e; }
    }
    if ((q->t != SQ_WORD && q->t != SQ_NAME) || !q->s.n || qp_reserved(q)) { QP_NO("a value was expected, not '%.60s'", qp_here(p)); return NULL; }
    const char *a = qp_word(p), *b = NULL;
    if (!a) return NULL;
    if (sq_take(q, "(")) return qp_call(p, a);
    while (sq_take(q, ".")) {
        if (b) { char *w = (char *)qp_get(p, strlen(a) + strlen(b) + 2); if (!w) return NULL; sprintf(w, "%s.%s", a, b); a = w; }
        sq_next(q);
        if ((q->t != SQ_WORD && q->t != SQ_NAME) || !(b = qp_word(p))) { QP_NO("a name was expected after the dot"); return NULL; }
    }
    QName *m = (QName *)qp_get(p, sizeof *m);
    if (!m || !(e = qe(p, XO_COL, 0))) return NULL;
    m->tab = b ? a : NULL; m->col = b ? b : a; e->own = m; e->at = UINT32_MAX;
    return e;
}
static XE *qp_unary(Qp *p) {
    XE *e;
    if (qp_enter(p)) return NULL;
    if (sq_take(&p->q, "-")) {
        e = qp_unary(p);
        if (e && e->op == XO_CONST && e->to) { e->v = xv_int(INT64_MIN); e->to = 0; }      /* the smallest whole number is written with a minus */
        else if (e) e = qe1(p, XO_NEG, e);
    } else if (sq_take(&p->q, "+")) e = qp_unary(p);
    else e = qp_primary(p);
    while (e && p->q.kind == VDB_POSTGRES && sq_take(&p->q, "::")) { int to, sc; if (qp_type(p, &to, &sc) || !(e = qe1(p, XO_CAST, e))) return NULL; e->to = (uint8_t)to; e->sc = (uint8_t)sc; }
    while (e && sq_take(&p->q, "collate")) { sq_next(&p->q); if (!sq_is(&p->q, "binary") && !(p->q.t == SQ_NAME && ieq(p->q.s.p, p->q.s.n, "c"))) { QP_NOT("this COLLATE"); return NULL; } if (p->q.kind == VDB_MYSQL) { QP_NOT("COLLATE in the MySQL style"); return NULL; } }
    p->deep--;
    return p->q.bad ? NULL : e;
}
static XE *qp_mul(Qp *p) {
    XE *a = qp_unary(p);
    while (a) {
        int op = sq_take(&p->q, "*") ? XO_MUL : sq_take(&p->q, "/") ? XO_DIV : sq_take(&p->q, "%") ? XO_MOD : p->q.kind == VDB_MYSQL && sq_take(&p->q, "div") ? XO_IDIV : p->q.kind == VDB_MYSQL && sq_take(&p->q, "mod") ? XO_MOD : -1;
        if (op < 0) break;
        a = qe2(p, op, a, qp_unary(p));
    }
    return p->q.bad ? NULL : a;
}
static XE *qp_arrow(Qp *p, XE *a) {                                   /* - was read: 0 when it is no arrow */
    if (cv_peek(p->q.in, 0) != '>') return NULL;
    sq_next(&p->q);                                                   /* '>' alone, or '>=' which cannot follow here */
    int text = cv_peek(p->q.in, 0) == '>';
    if (text) sq_next(&p->q);
    return qe2(p, text ? XO_GETTEXT : XO_GET, a, qp_unary(p));
}
static XE *qp_add(Qp *p) {
    XE *a = qp_mul(p);
    while (a && !p->q.bad) {
        if (sq_take(&p->q, "+")) a = qe2(p, XO_ADD, a, qp_mul(p));
        else if (sq_take(&p->q, "-")) a = cv_peek(p->q.in, 0) == '>' ? qp_arrow(p, a) : qe2(p, XO_SUB, a, qp_mul(p));
        else if (p->q.kind != VDB_MYSQL && sq_take(&p->q, "||")) a = qe2(p, XO_CAT, a, qp_mul(p));
        else break;
    }
    return p->q.bad ? NULL : a;
}
static XE *qp_compare(Qp *p) {
    Sq *q = &p->q;
    XE *a = qp_add(p), *b, *c;
    while (a && !q->bad) {
        int no, op;
        if (sq_take(q, "is")) {
            no = sq_take(q, "not");
            if (sq_take(q, "null")) a = qe1(p, XO_ISNULL, a);
            else if (sq_take(q, "distinct")) { if (qp_want(p, "from")) return NULL; a = qe2(p, XO_SAME, a, qp_add(p)); no = !no; }
            else if (sq_take(q, "true")) { XE *t = qe2(p, XO_AND, qe1(p, XO_NOT, qe1(p, XO_ISNULL, a)), a); a = t; }      /* null is not true: false, never null */
            else if (sq_take(q, "false")) { XE *t = qe2(p, XO_AND, qe1(p, XO_NOT, qe1(p, XO_ISNULL, a)), qe1(p, XO_NOT, a)); a = t; }
            else if (q->kind == VDB_SQLITE) a = qe2(p, XO_SAME, a, qp_add(p));
            else { QP_NO("IS cannot be followed by '%.60s'", (sq_next(q), qp_here(p))); return NULL; }
            if (no) a = qe1(p, XO_NOT, a);
            continue;
        }
        if (sq_take(q, "isnull")) { a = qe1(p, XO_ISNULL, a); continue; }
        if (sq_take(q, "notnull")) { a = qe1(p, XO_NOT, qe1(p, XO_ISNULL, a)); continue; }
        no = sq_take(q, "not");
        if (sq_take(q, "in")) {
            if (qp_want(p, "(")) return NULL;
            if (qp_look(p, "select") || qp_look(p, "with") || qp_look(p, "values")) a = qp_sub(p, QS_IN, XO_EQ, a);
            else {
                XE **v = NULL, *e; uint32_t n = 0;
                if (qp_more(p, &v, n, sizeof *v)) return NULL;
                v[n++] = a;
                if (!(q->kind == VDB_SQLITE && qp_look(p, ")"))) do { if (qp_more(p, &v, n, sizeof *v) || !(v[n] = qp_expr(p))) return NULL; n++; } while (sq_take(q, ","));
                if (qp_want(p, ")") || !(e = qe(p, XO_IN, 0))) return NULL;
                e->a = v; e->n = n; a = e;
            }
        } else if (sq_take(q, "between")) {
            if (sq_take(q, "symmetric")) { QP_NOT("BETWEEN SYMMETRIC"); return NULL; }
            if (!(b = qp_add(p)) || qp_want(p, "and") || !(c = qp_add(p))) return NULL;
            a = qe2(p, XO_AND, qe2(p, XO_GE, a, b), qe2(p, XO_LE, a, c));
        } else if ((op = sq_take(q, "like") ? XO_LIKE : q->kind == VDB_POSTGRES && sq_take(q, "ilike") ? XO_ILIKE : -1) >= 0) {
            if (!(b = qp_add(p))) return NULL;
            if (sq_take(q, "escape")) { XE *e = qe(p, op, 3); if (!e || !(c = qp_add(p))) return NULL; e->a[0] = a; e->a[1] = b; e->a[2] = c; a = e; } else a = qe2(p, op, a, b);
        } else if (no) { QP_NO("NOT cannot stand before '%.60s'", (sq_next(q), qp_here(p))); return NULL; }
        else {
            op = sq_take(q, "=") ? XO_EQ : sq_take(q, "<>") || sq_take(q, "!=") ? XO_NE : sq_take(q, "<=") ? XO_LE : sq_take(q, ">=") ? XO_GE : sq_take(q, "<") ? XO_LT : sq_take(q, ">") ? XO_GT : -1;
            if (op < 0) break;
            if (op == XO_EQ && q->kind == VDB_SQLITE && cv_peek(q->in, 0) == '=') sq_next(q);                  /* == */
            if (op == XO_LE && q->kind == VDB_MYSQL && cv_peek(q->in, 0) == '>') { sq_next(q); op = XO_SAME; }  /* <=> */
            int any = q->kind != VDB_SQLITE && (sq_take(q, "any") || sq_take(q, "some")), all = !any && q->kind != VDB_SQLITE && sq_take(q, "all");
            if (any || all) {
                if (qp_want(p, "(")) return NULL;
                if (!qp_look(p, "select") && !qp_look(p, "with") && !qp_look(p, "values")) { QP_NOT("ANY or ALL with something other than a subquery"); return NULL; }
                a = qp_sub(p, any ? QS_ANY : QS_ALL, op, a);
            } else a = qe2(p, op, a, qp_add(p));
            continue;
        }
        if (no) a = qe1(p, XO_NOT, a);
    }
    return q->bad ? NULL : a;
}
static XE *qp_not(Qp *p) { XE *e; if (qp_enter(p)) return NULL; e = sq_take(&p->q, "not") ? qe1(p, XO_NOT, qp_not(p)) : qp_compare(p); p->deep--; return e; }
static XE *qp_and(Qp *p) { XE *a = qp_not(p); while (a && (sq_take(&p->q, "and") )) a = qe2(p, XO_AND, a, qp_not(p)); return p->q.bad ? NULL : a; }
static XE *qp_expr(Qp *p) {
    XE *a;
    if (qp_enter(p)) return NULL;
    a = qp_and(p);
    while (a && (sq_take(&p->q, "or") || (p->q.kind == VDB_MYSQL && sq_take(&p->q, "||")))) a = qe2(p, XO_OR, a, qp_and(p));
    p->deep--;
    return p->q.bad ? NULL : a;
}

/* ================================================================ 3. SELECT */

static int qp_table(Qp *p, QFrom *f) {                                /* a table or subquery with its other name */
    if (sq_take(&p->q, "(")) {
        if (!qp_look(p, "select") && !qp_look(p, "with") && !qp_look(p, "values")) return QP_NOT("a join in brackets");
        if (!(f->sub = qp_select(p)) || qp_want(p, ")")) return -1;
    } else {
        const char *a = qp_name(p);
        if (!a) return -1;
        while (sq_take(&p->q, ".")) { const char *b = qp_name(p); char *w; if (!b || !(w = (char *)qp_get(p, strlen(a) + strlen(b) + 2))) return -1; sprintf(w, "%s.%s", a, b); a = w; }
        if (qp_look(p, "(")) return QP_NOT("a function that gives a table");
        f->name = a;
        if (sq_take(&p->q, "for")) {
            if (!sq_take(&p->q, "system_time")) return QP_NO("FOR SYSTEM_TIME AS OF was expected");
            int64_t v;
            if (qp_want(p, "as") || qp_want(p, "of")) return -1;
            sq_take(&p->q, "version");
            sq_next(&p->q);
            if (p->q.t != SQ_NUM || !as_int(p->q.s.p, p->q.s.n, &v) || v < 1) return QP_NO("FOR SYSTEM_TIME AS OF needs the number of a version: SHOW VERSIONS lists them");
            f->version = (uint64_t)v;
        }
    }
    f->as = qp_alias(p);
    if (p->q.bad) return -1;
    if (f->sub && !f->as && p->q.kind != VDB_SQLITE) return QP_NO("a subquery in FROM needs a name");
    if (f->as && qp_look(p, "(")) return qp_names(p, &f->cols, &f->ncols);
    return 0;
}
static int qp_from(Qp *p, QSel *s) {
    for (int join = QJ_FIRST, natural = 0;;) {
        if (qp_more(p, &s->from, s->nfrom, sizeof *s->from)) return -1;
        QFrom *f = &s->from[s->nfrom++];
        memset(f, 0, sizeof *f);
        f->join = join; f->natural = natural;
        if (qp_table(p, f)) return -1;
        if (join != QJ_FIRST && join != QJ_CROSS && !natural) {
            if (sq_take(&p->q, "on")) { if (!(f->on = qp_expr(p))) return -1; }
            else if (sq_take(&p->q, "using")) { if (qp_names(p, &f->use, &f->nuse)) return -1; }
            else if (join != QJ_INNER || p->q.kind == VDB_POSTGRES) return QP_NO("JOIN needs ON or USING");
        }
        if (sq_take(&p->q, ",")) { join = QJ_CROSS; natural = 0; continue; }
        natural = sq_take(&p->q, "natural");
        join = sq_take(&p->q, "left") ? QJ_LEFT : sq_take(&p->q, "right") ? QJ_RIGHT : sq_take(&p->q, "full") ? QJ_FULL : sq_take(&p->q, "cross") ? QJ_CROSS : sq_take(&p->q, "inner") ? QJ_INNER : -1;
        if (join == QJ_LEFT || join == QJ_RIGHT || join == QJ_FULL) sq_take(&p->q, "outer");
        if (join >= 0 || natural) { if (qp_want(p, "join")) return -1; if (join < 0) join = QJ_INNER; }
        else if (sq_take(&p->q, "join")) join = QJ_INNER;
        else return p->q.bad ? -1 : 0;
    }
}
static QSel *qp_core(Qp *p) {                                         /* SELECT .. HAVING, VALUES, or one of them in brackets */
    QSel *s;
    if (qp_enter(p)) return NULL;
    if (sq_take(&p->q, "(")) { s = qp_select(p); p->deep--; return s && !qp_want(p, ")") ? s : NULL; }
    if (!(s = (QSel *)qp_get(p, sizeof *s))) return NULL;
    if (sq_take(&p->q, "values")) {
        do {
            XE **v = NULL; uint32_t n = 0;
            sq_take(&p->q, "row");
            if (qp_want(p, "(")) return NULL;
            do { if (qp_more(p, &v, n, sizeof *v) || !(v[n] = p->dflt ? qp_or_default(p) : qp_expr(p))) return NULL; n++; } while (sq_take(&p->q, ","));
            if (qp_want(p, ")") || qp_more(p, &s->rows, s->nrows, sizeof *s->rows)) return NULL;
            if (s->nrows && n != s->width) { QP_NO("all rows of VALUES must have the same number of values"); return NULL; }
            s->rows[s->nrows++] = v; s->width = n;
        } while (sq_take(&p->q, ","));
        p->deep--;
        return s;
    }
    if (qp_want(p, "select")) return NULL;
    if (sq_take(&p->q, "distinct")) {
        s->distinct = 1;
        if (p->q.kind == VDB_POSTGRES && sq_take(&p->q, "on")) { if (qp_want(p, "(")) return NULL; do { if (qp_more(p, &s->on, s->non, sizeof *s->on) || !(s->on[s->non] = qp_expr(p))) return NULL; s->non++; } while (sq_take(&p->q, ",")); if (qp_want(p, ")")) return NULL; }
    } else sq_take(&p->q, "all");
    do {
        if (qp_more(p, &s->out, s->nout, sizeof *s->out)) return NULL;
        QOut *o = &s->out[s->nout++];
        if (sq_take(&p->q, "*")) { o->star = 1; continue; }
        /* t.*: the names are read as an expression would, but a star may end them */
        sq_next(&p->q);
        if ((p->q.t == SQ_WORD || p->q.t == SQ_NAME) && !qp_reserved(&p->q) && cv_peek(p->q.in, 0) == '.' && cv_peek(p->q.in, 1) == '*') { if (!(o->of = qp_word(p))) return NULL; sq_next(&p->q); sq_next(&p->q); o->star = 1; continue; }
        p->q.back = 1;
        if (!(o->e = qp_expr(p))) return NULL;
        o->as = qp_alias(p);
        if (p->q.bad) return NULL;
    } while (sq_take(&p->q, ","));
    if (sq_take(&p->q, "from") && qp_from(p, s)) return NULL;
    if (sq_take(&p->q, "where") && !(s->where = qp_expr(p))) return NULL;
    if (sq_take(&p->q, "group")) {
        if (qp_want(p, "by")) return NULL;
        do { if (qp_look(p, "rollup") || qp_look(p, "cube") || qp_look(p, "grouping")) { QP_NOT("ROLLUP, CUBE and GROUPING SETS"); return NULL; } if (qp_more(p, &s->group, s->ngroup, sizeof *s->group) || !(s->group[s->ngroup] = qp_expr(p))) return NULL; s->ngroup++; } while (sq_take(&p->q, ","));
    }
    if (sq_take(&p->q, "having") && !(s->having = qp_expr(p))) return NULL;
    if (sq_take(&p->q, "window")) do { if (qp_more(p, &s->win, s->nwin, sizeof *s->win)) return NULL; QWin *w = &s->win[s->nwin++]; memset(w, 0, sizeof *w); if (!(w->name = qp_name(p)) || qp_want(p, "as") || qp_window(p, w)) return NULL; } while (sq_take(&p->q, ","));
    p->deep--;
    return p->q.bad ? NULL : s;
}
static QSel *qp_sets(Qp *p, int level) {                              /* INTERSECT binds tighter, but not in SQLite */
    int flat = p->q.kind == VDB_SQLITE;
    QSel *a = level || flat ? qp_core(p) : qp_sets(p, 1);
    while (a) {
        int set = level || flat ? (sq_take(&p->q, "intersect") ? QU_INTERSECT : QU_NONE) : QU_NONE;
        if (!set && !level) set = sq_take(&p->q, "union") ? QU_UNION : sq_take(&p->q, "except") ? QU_EXCEPT : QU_NONE;
        if (!set) break;
        QSel *s = (QSel *)qp_get(p, sizeof *s);
        if (!s) return NULL;
        s->set = set;
        if (sq_take(&p->q, "all")) s->all = 1; else sq_take(&p->q, "distinct");
        s->left = a;
        if (!(s->right = level || flat ? qp_core(p) : qp_sets(p, 1))) return NULL;
        a = s;
    }
    return p->q.bad ? NULL : a;
}
static QSel *qp_select(Qp *p) {                                       /* a whole reading command, also as a subquery */
    QWith *w = NULL; uint32_t nw = 0; int rec = 0;
    if (qp_enter(p)) return NULL;
    if (sq_take(&p->q, "with")) {
        rec = sq_take(&p->q, "recursive");
        do {
            if (qp_more(p, &w, nw, sizeof *w)) return NULL;
            QWith *x = &w[nw++];
            memset(x, 0, sizeof *x);
            if (!(x->name = qp_name(p)) || (qp_look(p, "(") && qp_names(p, &x->cols, &x->ncols)) || qp_want(p, "as")) return NULL;
            if (sq_take(&p->q, "not")) { if (qp_want(p, "materialized")) return NULL; } else sq_take(&p->q, "materialized");
            if (qp_want(p, "(")) return NULL;
            if (!qp_look(p, "select") && !qp_look(p, "with") && !qp_look(p, "values") && !qp_look(p, "(")) { QP_NOT("a changing command inside WITH"); return NULL; }
            if (!(x->q = qp_select(p)) || qp_want(p, ")")) return NULL;
        } while (sq_take(&p->q, ","));
    }
    QSel *s = qp_sets(p, 0);
    if (!s) return NULL;
    int tail = qp_look(p, "order") || qp_look(p, "limit") || qp_look(p, "offset") || qp_look(p, "fetch") || qp_look(p, "for");
    if (s->norder || s->limit || s->offset || s->nwith || s->lock) {  /* it stood in brackets and is finished: what follows belongs to a new one around it */
        if (!tail && !nw) { p->deep--; return s; }
        QSel *o = (QSel *)qp_get(p, sizeof *o);
        if (!o || qp_more(p, &o->out, 0, sizeof *o->out) || qp_more(p, &o->from, 0, sizeof *o->from)) return NULL;
        o->nout = o->nfrom = 1; o->out[0].star = 1; o->from[0].sub = s; o->from[0].as = "";
        s = o;
    }
    s->with = w; s->nwith = nw; s->recursive = rec;
    if (sq_take(&p->q, "order") && (qp_want(p, "by") || qp_order(p, &s->order, &s->norder))) return NULL;
    for (int more = 1; more && !p->q.bad;) {
        more = 0;
        if (!s->limit && sq_take(&p->q, "limit")) {
            more = 1;
            if (p->q.kind == VDB_POSTGRES && sq_take(&p->q, "all")) continue;
            if (!(s->limit = qp_expr(p))) return NULL;
            if (p->q.kind != VDB_POSTGRES && sq_take(&p->q, ",")) { s->offset = s->limit; if (!(s->limit = qp_expr(p))) return NULL; }      /* LIMIT offset, count */
        } else if (!s->offset && sq_take(&p->q, "offset")) { more = 1; if (!(s->offset = qp_expr(p))) return NULL; if (!sq_take(&p->q, "rows")) sq_take(&p->q, "row"); }
        else if (!s->limit && sq_take(&p->q, "fetch")) {
            more = 1;
            if (!sq_take(&p->q, "first") && qp_want(p, "next")) return NULL;
            if (qp_look(p, "row") || qp_look(p, "rows")) s->limit = qe_const(p, xv_int(1)); else s->limit = qp_add(p);
            if (!s->limit || (!sq_take(&p->q, "rows") && qp_want(p, "row")) || qp_want(p, "only")) return NULL;
        }
    }
    if (sq_take(&p->q, "for")) {
        if (p->q.kind == VDB_SQLITE) { QP_NO("this style has no FOR UPDATE: BEGIN IMMEDIATE does it"); return NULL; }
        if (sq_take(&p->q, "update")) s->lock = 2; else if (!qp_want(p, "share")) s->lock = 1; else return NULL;
        if (sq_take(&p->q, "nowait")) s->wait = 1; else if (sq_take(&p->q, "skip")) { if (qp_want(p, "locked")) return NULL; s->wait = 2; }
    }
    p->deep--;
    return p->q.bad ? NULL : s;
}

/* one reading command; a semicolon may end it. The tree lives in mem. -> VU_OK or a code with the message in err */
static int qp_parse(const char *sql, uint64_t n, int kind, XMem *mem, QSel **out, uint32_t *nparam, char *err, size_t errlen) {
    Qp p;
    memset(&p, 0, sizeof p);
    *out = NULL;
    if (kind != VDB_POSTGRES && kind != VDB_MYSQL && kind != VDB_SQLITE) return vu_fail(err, errlen, VU_E_ARG, "which SQL? PostgreSQL, MySQL or SQLite");
    if (n > (64u << 20)) return vu_fail(err, errlen, VU_E_LIMIT, "a command can have 64 MiB");
    cv_mem(&p.in, sql, n);
    p.q.in = &p.in; p.q.kind = kind; p.q.max = n + 1; p.q.err = err; p.q.errlen = errlen; p.mem = mem;
    QSel *s = qp_select(&p);
    if (s) { while (sq_take(&p.q, ";")) {} if (sq_next(&p.q) != SQ_END) s = p.q.bad ? NULL : (p.q.bad = vu_fail(err, errlen, VU_E_ARG, "the command goes on after its end, with '%.60s'", (const char *)p.q.s.p), NULL); }
    int rc = s && !p.q.bad ? VU_OK : p.q.bad ? p.q.bad : vu_fail(err, errlen, VU_E_ARG, "the command cannot be read");
    free(p.q.s.p); cv_close(&p.in);
    if (!rc) { *out = s; if (nparam) *nparam = p.nparam; }
    return rc;
}
/* is this one readable command? without running it */
int vdb_sql_check(const char *sql, int kind, uint32_t *params, char *err, size_t errlen) {
    XMem m = {0}; QSel *s;
    VU_ERR;
    if (!sql) return vu_fail(err, errlen, VU_E_ARG, "no command");
    m.max = 256ull << 20;
    int rc = qp_parse(sql, strlen(sql), kind, &m, &s, params, err, errlen);
    xm_free(&m);
    return rc;
}

/* ================================================================ 4. plans: names become places */

typedef struct QEnv { const char *name; const char **col; uint32_t ncol; QSel *q; int rec, ready, done; QRows rows; struct QEnv *up; } QEnv;      /* a name from WITH */
typedef struct {
    const char *as;                                                   /* the name before the dot */
    const char **col; uint8_t *hide, *key, *dec; uint32_t w, base;     /* dec: a decimal that is kept as text, see qd_wide. hide: the second one of a USING pair, not in *; key: part of the primary key */
    QSel *sub; QEnv *env;                                             /* else a table: */
    const char *db, **part; uint32_t npart; uint64_t version;          /* the tables to read: one, or its partitions */
    const char **from;                                                /* the names in the file, when FROM t (a, b) gives others */
    int cached, number; QRows rows; uint64_t most;                      /* most: no more rows than these are needed, 0: all */
    const char *ask; const XVal **want; uint32_t nwant;                /* only rows are needed in which this column has one of these values */
    uint64_t *no; uint32_t *in;                                       /* number: for changes, the row numbers and the partitions they are in */
} QItem;
typedef struct { XE *e; uint64_t mask; int late; } QCond;             /* mask: the tables it looks at; late: with a subquery or a value from outside */
typedef struct QPlan {
    QSel *q; QEnv *env;
    QItem *it; uint32_t nit, ncol;
    int inner; QCond *c; uint32_t nc; QCond **on; uint32_t *non;       /* inner: no outer join, all conditions are in c; else c is WHERE and on[k] stands at its join */
    QAgg **agg; uint32_t nagg; int grouped;
    QWin **win; uint32_t nwin;                                        /* their values stand in the row, behind the columns of the tables */
    XE **out; const char **name; uint32_t nout;
    XE **group; uint32_t ngroup; QKey *order; uint32_t norder; uint32_t *order_at;      /* order_at: of a set, the column */
} QPlan;
typedef struct QScope { QPlan *p; uint32_t vis; int agg; struct QScope *up; int win; } QScope;      /* vis: tables that can be seen; agg: aggregates may stand here */
typedef struct { int how, up; uint32_t at; } QOuter;                  /* XO_CALL: a column of a query around this one. how is QS_OUTER */
enum { QS_OUTER = 100 };
typedef struct QFrame { const QPlan *p; const XVal *row, *slot; struct QFrame *up; } QFrame;
typedef struct { Vdb *d; const XStyle *st; int kind; XMem *mem; const XVal *param; uint32_t nparam; int64_t now; const volatile int *stop; double until; int deep, views; char *err; size_t errlen; } QRun;      /* until: mono_now() at which it gives up, 0: never */
#define QR_NO(code, ...) vu_fail(r->err, r->errlen, (code), __VA_ARGS__)
#define QR_BIG() QR_NO(VU_E_LIMIT, "the command needs more memory than it may use")

static void *qr_get(QRun *r, uint64_t n) { void *p = xm_get(r->mem, n); if (p) memset(p, 0, (size_t)n); return p; }
static int qr_same(const QRun *r, const char *a, const char *b) { return r->kind == VDB_POSTGRES ? !strcmp(a, b) : !strcasecmp(a, b); }
static int qr_stop(QRun *r) { if (r->until > 0 && mono_now() >= r->until) return QR_NO(VU_E_BUSY, "operation exceeded time limit"); return r->stop && __atomic_load_n(r->stop, __ATOMIC_RELAXED) ? QR_NO(VU_E_OTHER, "the command was cancelled") : 0; }
static int qn_plan(QRun *r, QSel *q, QScope *up, QEnv *env);
static int qx_run(QRun *r, QSel *q, QFrame *up, XMem *m, QRows *out);

/* every name of a column in a query, so that only those are read */
typedef struct { VNames n; int all; } QUsed;
static void qu_sel(QUsed *u, const QSel *q);
static void qu_expr(QUsed *u, const XE *e);
static void qu_win(QUsed *u, const QWin *w) { for (uint32_t k = 0; k < w->n; k++) qu_expr(u, w->a[k]); for (uint32_t k = 0; k < w->npart; k++) qu_expr(u, w->part[k]); for (uint32_t k = 0; k < w->nord; k++) qu_expr(u, w->ord[k].e); qu_expr(u, w->lon); qu_expr(u, w->hin); }
static void qu_expr(QUsed *u, const XE *e) {
    if (!e) return;
    if (e->op == XO_COL && e->own) vn_add(&u->n, ((const QName *)e->own)->col);
    if (e->op == XO_SLOT && e->own) { const QAgg *g = (const QAgg *)e->own; qu_expr(u, g->arg); qu_expr(u, g->sep); qu_expr(u, g->filter); for (uint32_t k = 0; k < g->norder; k++) qu_expr(u, g->order[k].e); if (g->win) qu_win(u, g->win); }
    if (e->op == XO_CALL && e->own && ((const QSub *)e->own)->how != QS_OUTER) qu_sel(u, ((const QSub *)e->own)->q);
    for (uint32_t k = 0; k < e->n; k++) qu_expr(u, e->a[k]);
}
static void qu_sel(QUsed *u, const QSel *q) {
    if (!q) return;
    qu_sel(u, q->left); qu_sel(u, q->right);
    for (uint32_t k = 0; k < q->nwith; k++) qu_sel(u, q->with[k].q);
    for (uint32_t k = 0; k < q->nout; k++) { u->all |= q->out[k].star; qu_expr(u, q->out[k].e); }
    for (uint32_t k = 0; k < q->nfrom; k++) { const QFrom *f = &q->from[k]; qu_sel(u, f->sub); qu_expr(u, f->on); u->all |= f->natural || f->ncols; for (uint32_t z = 0; z < f->nuse; z++) vn_add(&u->n, f->use[z]); }
    for (uint32_t k = 0; k < q->nrows; k++) for (uint32_t z = 0; z < q->width; z++) qu_expr(u, q->rows[k][z]);
    for (uint32_t k = 0; k < q->non; k++) qu_expr(u, q->on[k]);
    for (uint32_t k = 0; k < q->ngroup; k++) qu_expr(u, q->group[k]);
    for (uint32_t k = 0; k < q->norder; k++) qu_expr(u, q->order[k].e);
    for (uint32_t k = 0; k < q->nwin; k++) qu_win(u, &q->win[k]);
    qu_expr(u, q->where); qu_expr(u, q->having); qu_expr(u, q->limit); qu_expr(u, q->offset);
}
static int qu_has(const QRun *r, const QUsed *u, const char *name) { if (u->all) return 1; for (uint32_t k = 0; k < u->n.n; k++) if (qr_same(r, u->n.c[k], name)) return 1; return 0; }

static int qx_value(const QRun *r, const XE *e, XVal *v) { if (e->op == XO_CONST) *v = e->v; else if (e->op == XO_PARAM && e->at < r->nparam) *v = r->param[e->at]; else return 0; return 1; }
static uint32_t qn_item(const QPlan *p, uint32_t at) { uint32_t k = 0; while (k + 1 < p->nit && at >= p->it[k + 1].base) k++; return k; }
static int qn_find(QRun *r, const QPlan *p, uint32_t vis, const QName *n, uint32_t *at) {      /* 1: found, 0, < 0: more than one */
    int hits = 0;
    const char *tab = n->tab, *dot = tab ? strrchr(tab, '.') : NULL;
    if (dot) tab = dot + 1;                                           /* db.table.column: the database was tested when the table was opened */
    for (uint32_t k = 0; k < vis; k++) {
        const QItem *t = &p->it[k];
        if (tab && (!t->as || !qr_same(r, t->as, tab))) continue;
        for (uint32_t c = 0; c < t->w; c++) if (qr_same(r, t->col[c], n->col) && (tab || !t->hide[c])) { if (!hits++) *at = t->base + c; }
    }
    return hits > 1 ? QR_NO(VU_E_ARG, "column '%s' is in more than one table: write the table before it", n->col) : hits;
}
static int qn_bind(QRun *r, XE *e, QScope *s) {
    int rc;
    if (!e) return VU_OK;
    if (e->op == XO_COL) {
        if (e->at != UINT32_MAX) return VU_OK;                        /* a tree may use the same part twice */
        const QName *n = (const QName *)e->own;
        int up = 0;
        for (QScope *z = s; z; z = z->up, up++) {
            uint32_t at = 0;
            if ((rc = qn_find(r, z->p, z->vis, n, &at)) < 0) return rc;
            if (!rc) continue;
            if (!up) { e->at = at; return VU_OK; }
            for (QScope *y = s; y != z; y = y->up) y->p->q->dep = 1;
            QOuter *o = (QOuter *)qr_get(r, sizeof *o);
            if (!o) return QR_BIG();
            o->how = QS_OUTER; o->up = up; o->at = at;
            e->op = XO_CALL; e->own = o; e->at = 0;
            return VU_OK;
        }
        return QR_NO(VU_E_SCHEMA, n->tab ? "no column '%s.%s'" : "no column '%s%s'", n->tab ? n->tab : "", n->col);
    }
    if (e->op == XO_PARAM && e->at >= r->nparam) return QR_NO(VU_E_ARG, "parameter %u was not given", e->at + 1);
    if (e->op == XO_SLOT) {
        QAgg *g = (QAgg *)e->own;
        if (g->slot) return VU_OK;
        if (g->win) {
            QWin *w = g->win; QPlan *p = s->p;
            if (!s->win) return QR_NO(VU_E_ARG, "a window function can only stand in SELECT and ORDER BY");
            for (int deep = 0; w->ref; deep++) {
                const QWin *z = NULL;
                for (uint32_t k = 0; k < p->q->nwin; k++) if (qr_same(r, p->q->win[k].name, w->ref)) z = &p->q->win[k];
                if (!z || deep > 50) return QR_NO(VU_E_ARG, "there is no window '%s'", w->ref);
                if (w->npart || (w->nord && z->nord) || (z->framed && !w->whole)) return QR_NO(VU_E_ARG, "window '%s' says that already", w->ref);
                w->part = z->part; w->npart = z->npart; if (!w->nord) { w->ord = z->ord; w->nord = z->nord; }
                if (w->whole || deep) { if (!w->framed) { w->framed = z->framed; w->mode = z->mode; w->lo = z->lo; w->hi = z->hi; w->lon = z->lon; w->hin = z->hin; } }
                w->whole = z->whole; w->ref = z->ref;
            }
            if (!w->framed) { w->mode = 0; w->lo = 0; w->hi = 2; }
            if (w->mode == 2 && !w->nord) return QR_NO(VU_E_ARG, "a frame of GROUPS needs ORDER BY");
            if (!w->mode && (w->lon || w->hin) && w->nord != 1) return QR_NO(VU_E_ARG, "a RANGE with a distance needs one ORDER BY column");
            QScope in = *s; in.win = 0;
            if ((rc = qn_bind(r, g->arg, &in)) || (rc = qn_bind(r, g->sep, &in)) || (rc = qn_bind(r, g->filter, &in)) || (rc = qn_bind(r, w->lon, &in)) || (rc = qn_bind(r, w->hin, &in))) return rc;
            for (uint32_t k = 0; k < w->n; k++) if ((rc = qn_bind(r, w->a[k], &in))) return rc;
            for (uint32_t k = 0; k < w->npart; k++) if ((rc = qn_bind(r, w->part[k], &in))) return rc;
            for (uint32_t k = 0; k < w->nord; k++) if ((rc = qn_bind(r, w->ord[k].e, &in))) return rc;
            if (!(p->nwin & (p->nwin - 1))) { QWin **v = (QWin **)qr_get(r, (uint64_t)(p->nwin ? 2 * p->nwin : 1) * sizeof *v); if (!v) return QR_BIG(); if (p->nwin) memcpy(v, p->win, p->nwin * sizeof *v); p->win = v; }
            p->win[p->nwin] = w;
            e->op = XO_COL; e->own = NULL; e->at = p->ncol + p->nwin++;
            return VU_OK;
        }
        if (!s->agg) return QR_NO(VU_E_ARG, "an aggregate cannot stand here");
        QScope in = *s; in.agg = in.win = 0;
        if ((rc = qn_bind(r, g->arg, &in)) || (rc = qn_bind(r, g->sep, &in)) || (rc = qn_bind(r, g->filter, &in))) return rc;
        for (uint32_t k = 0; k < g->norder; k++) if ((rc = qn_bind(r, g->order[k].e, &in))) return rc;
        QPlan *p = s->p;
        if (!(p->nagg & (p->nagg - 1))) { QAgg **v = (QAgg **)qr_get(r, (uint64_t)(p->nagg ? 2 * p->nagg : 1) * sizeof *v); if (!v) return QR_BIG(); if (p->nagg) memcpy(v, p->agg, p->nagg * sizeof *v); p->agg = v; }
        e->at = p->nagg; p->agg[p->nagg++] = g; g->slot = p->nagg;
        return VU_OK;
    }
    for (uint32_t k = 0; k < e->n; k++) if ((rc = qn_bind(r, e->a[k], s))) return rc;
    if (e->op == XO_IN && e->n > XSET_LEAST && !e->own) {             /* a set, when all are constants */
        XVal *v = (XVal *)xm_get(r->mem, (uint64_t)(e->n - 1) * sizeof *v); uint32_t k = 1;
        if (!v) return QR_BIG();
        while (k < e->n && qx_value(r, e->a[k], &v[k - 1])) k++;
        XCtx c; memset(&c, 0, sizeof c); c.s = r->st; c.mem = r->mem;
        if (k == e->n) e->own = x_set_make(&c, r->mem, v, 1, e->n - 1);
    }
    if (e->op == XO_CALL && ((QSub *)e->own)->how != QS_OUTER) {
        QSub *b = (QSub *)e->own;
        if (b->how == QS_EXISTS) b->q->first = 1;
        if (b->q->plan) return VU_OK;
        if ((rc = qn_plan(r, b->q, s, s->p->env))) return rc;
        if (b->how != QS_EXISTS && ((QPlan *)b->q->plan)->nout != 1) return QR_NO(VU_E_ARG, "a subquery that stands for a value has one column");
    }
    return VU_OK;
}
static uint64_t qn_mask(const QPlan *p, const XE *e, int *late) {
    uint64_t m = 0;
    if (e->op == XO_COL) return 1ull << qn_item(p, e->at);
    if (e->op == XO_CALL) *late = 1;
    for (uint32_t k = 0; k < e->n; k++) m |= qn_mask(p, e->a[k], late);
    return m;
}
static int qn_conds(QRun *r, const QPlan *p, XE *e, QCond **c, uint32_t *n) {      /* a AND b AND c: three conditions */
    if (e->op == XO_AND) { for (uint32_t k = 0; k < e->n; k++) { int rc = qn_conds(r, p, e->a[k], c, n); if (rc) return rc; } return VU_OK; }
    if (!(*n & (*n - 1))) { QCond *v = (QCond *)qr_get(r, (uint64_t)(*n ? 2 * *n : 1) * sizeof *v); if (!v) return QR_BIG(); if (*n) memcpy(v, *c, *n * sizeof *v); *c = v; }
    QCond *x = &(*c)[(*n)++];
    x->e = e; x->late = 0; x->mask = qn_mask(p, e, &x->late);
    return VU_OK;
}
static int xe_same(const XE *a, const XE *b) {
    if (a == b) return 1;
    if (a->op != b->op || a->n != b->n || a->at != b->at || a->to != b->to || a->sc != b->sc || a->fn != b->fn || a->op == XO_CALL || a->op == XO_SLOT) return 0;
    if (a->op == XO_CONST && (a->v.t != b->v.t || a->v.sc != b->v.sc || (a->v.t && (xv_long(&a->v) ? a->v.n != b->v.n || (a->v.n && memcmp(a->v.v.p, b->v.v.p, (size_t)a->v.n)) : a->v.t == XV_DEC ? a->v.v.d != b->v.v.d : a->v.v.i != b->v.v.i)))) return 0;
    for (uint32_t k = 0; k < a->n; k++) if (!xe_same(a->a[k], b->a[k])) return 0;
    return 1;
}
static int qn_grouped(QRun *r, const QPlan *p, const XE *e) {         /* outside of aggregates only what the groups are made of */
    for (uint32_t k = 0; k < p->ngroup; k++) if (xe_same(p->group[k], e)) return VU_OK;
    if (e->op == XO_COL && e->at >= p->ncol) {                        /* a window works on the groups */
        const QWin *w = p->win[e->at - p->ncol]; int rc = VU_OK;
        if ((w->g->arg && (rc = qn_grouped(r, p, w->g->arg))) || (w->g->filter && (rc = qn_grouped(r, p, w->g->filter)))) return rc;
        for (uint32_t k = 0; k < w->n && !rc; k++) rc = qn_grouped(r, p, w->a[k]);
        for (uint32_t k = 0; k < w->npart && !rc; k++) rc = qn_grouped(r, p, w->part[k]);
        for (uint32_t k = 0; k < w->nord && !rc; k++) rc = qn_grouped(r, p, w->ord[k].e);
        return rc;
    }
    if (e->op == XO_COL) {
        const QItem *t = &p->it[qn_item(p, e->at)];
        uint32_t keys = 0, have = 0;                                  /* grouped by the whole primary key: the other columns follow from it */
        for (uint32_t c = 0; c < t->w; c++) if (t->key && t->key[c]) { keys++; for (uint32_t k = 0; k < p->ngroup; k++) if (p->group[k]->op == XO_COL && p->group[k]->at == t->base + c) { have++; break; } }
        if (keys && keys == have) return VU_OK;
        return QR_NO(VU_E_ARG, "column '%s' must stand in GROUP BY or in an aggregate", t->col[e->at - t->base]);
    }
    for (uint32_t k = 0; k < e->n; k++) { int rc = qn_grouped(r, p, e->a[k]); if (rc) return rc; }
    return VU_OK;
}

static int qn_windowed(const QPlan *p, const XE *e) { if (e->op == XO_COL) return e->at >= p->ncol; for (uint32_t k = 0; k < e->n; k++) if (qn_windowed(p, e->a[k])) return 1; return 0; }
static int qn_where(QRun *r, const char *name, const char **dbn, VrDb **bo, VrTab **xo) {      /* a table by its name in a command, as it was when the transaction began */
    Vdb *d = r->d; VrDb *b = NULL; VrTab *x = NULL;
    const char *db = d->use, *dot;
    if (!strncmp(name, "public.", 7) && r->kind == VDB_POSTGRES) name += 7;
    else if (!strncasecmp(name, "main.", 5) && r->kind == VDB_SQLITE) name += 5;
    if ((dot = strchr(name, '.'))) { char *z = (char *)qr_get(r, (uint64_t)(dot - name) + 1); if (!z) return QR_BIG(); memcpy(z, name, (size_t)(dot - name)); db = z; name = dot + 1; }
    if (!db) return QR_NO(VU_E_ARG, "which database?");
    int rc = vr_need(d->was, db, name, &b, &x, r->err, r->errlen);
    if (rc && r->kind == VDB_SQLITE && vr_find_db(d->was, db, &b, r->err, r->errlen) == 1) for (uint32_t k = 0; k < b->nt && rc; k++) if (!vr_head(d->was, &b->t[k], r->err, r->errlen) && !strcasecmp(b->t[k].name, name)) { x = &b->t[k]; rc = VU_OK; }
    if (rc) return rc;
    r->err[0] = 0;
    char *z = (char *)qr_get(r, strlen(db) + 1);
    if (!z) return QR_BIG();
    strcpy(z, db);
    *dbn = z; *bo = b; *xo = x;
    return VU_OK;
}
/* numeric of more digits than a decimal column has (18), or without a limit, is kept as text with the rule "as":"decimal"; for commands it is a number all the same. -1: no limit */
static int qd_wide(const VRules *ru, const VuField *f, int *digits, int *places) {
    const WJDoc *d = &ru->d; int64_t c = strcmp(f->type, "text") ? -1 : ov_get(d, ru->root, "columns"), x = c < 0 ? -1 : ov_get(d, c, f->name), as = x < 0 ? -1 : ov_get(d, x, "as");
    if (as < 0 || !ov_is(d, as, "decimal")) return 0;
    int64_t n = ov_get(d, x, "digits"), p = ov_get(d, x, "places");
    if (digits) *digits = n >= 0 && d->node[n].t == WJ_INT && d->node[n].v.i > 0 ? (int)d->node[n].v.i : -1;
    if (places) *places = p >= 0 && d->node[p].t == WJ_INT ? (int)d->node[p].v.i : -1;
    return 1;
}
static int qn_table(QRun *r, const QFrom *f, QItem *t, const QUsed *u) {
    Vdb *d = r->d; VrDb *b; VrTab *x; VRules *ru; VuSchema c = {0};
    int rc = qn_where(r, f->name, &t->db, &b, &x);
    if (rc) return rc;
    const VSnap *was = vt_snap;
    vt_snap = &d->snap;
    if (!(rc = vr_head(d->was, x, r->err, r->errlen)) && !(rc = vt_rules(d->was, x, &ru, r->err, r->errlen))) rc = vt_fields(d->file, d->was, b, x, &c, r->err, r->errlen);
    vt_snap = was;
    if (rc) { vu_schema_free(&c); return rc; }
    t->col = (const char **)qr_get(r, ((uint64_t)c.n + 1) * sizeof *t->col); t->key = (uint8_t *)qr_get(r, (uint64_t)c.n + 1); t->dec = (uint8_t *)qr_get(r, (uint64_t)c.n + 1);
    t->version = f->version;
    for (uint32_t k = 0; k < c.n && t->col && t->key && t->dec; k++) {
        if (!qu_has(r, u, c.f[k].name)) continue;
        char *z = (char *)qr_get(r, (uint64_t)c.f[k].name_len + 1);
        if (!z) break;
        memcpy(z, c.f[k].name, c.f[k].name_len);
        t->dec[t->w] = (uint8_t)qd_wide(ru, &c.f[k], NULL, NULL);
        t->key[t->w] = ru->has_key && vn_has(&ru->uniq[0], z);
        t->col[t->w++] = z;
    }
    vu_schema_free(&c);
    int parted = x->parent == VR_NONE && vt_parted(x);
    t->part = (const char **)qr_get(r, ((uint64_t)(parted ? b->nt : 1) + 1) * sizeof *t->part);
    if (!t->db || !t->col || !t->key || !t->dec || !t->part) return QR_BIG();
    for (uint32_t k = 0; k < (parted ? b->nt : 1); k++) {
        VrTab *y = parted ? &b->t[k] : x;
        if (parted && (y->parent != x->no || (rc = vr_head(d->was, y, r->err, r->errlen)))) { if (rc) return rc; continue; }
        char *z = (char *)qr_get(r, strlen(y->name) + 1);
        if (!z) return QR_BIG();
        strcpy(z, y->name); t->part[t->npart++] = z;
    }
    if (parted && f->version) return QR_NO(VU_E_UNSUPPORTED, "old versions of a partitioned table are read partition by partition");
    return VU_OK;
}
static int qn_cols(QRun *r, const char ***to, uint32_t *n, const char **from, uint32_t have, const char **own, uint32_t nown, const char *what) {
    if (nown > have) return QR_NO(VU_E_ARG, "'%s' has %u columns, not %u", what, have, nown);
    if (!(*to = (const char **)qr_get(r, ((uint64_t)have + 1) * sizeof **to))) return QR_BIG();
    for (uint32_t k = 0; k < have; k++) (*to)[k] = k < nown ? own[k] : from[k];
    *n = have;
    return VU_OK;
}
/* a view: its text is kept in the companion file, for its database: {"views":{name:{"style","sql","columns"}}}. 1: found */
static int qn_view(QRun *r, const QFrom *f, QItem *t) {
    Vdb *d = r->d; const char *name = f->name, *dot = strrchr(name, '.'); char *was = d->use; WJBuf b = {0}; WJDoc j; int rc;
    char why[600]; snprintf(why, sizeof why, "%s", r->err);
    if (dot) { size_t n = (size_t)(dot - name); if (!((n == 6 && r->kind == VDB_POSTGRES && !strncmp(name, "public", 6)) || (n == 4 && r->kind == VDB_SQLITE && !strncasecmp(name, "main", 4)))) { char *z = (char *)qr_get(r, n + 1); if (!z) return QR_BIG(); memcpy(z, name, n); d->use = z; } name = dot + 1; }
    wj_init(&j);
    rc = vdb_note_get(d, NULL, &b, NULL, r->err, r->errlen);
    int64_t vs = rc == 1 ? ov_get(&j, wj_parse(&j, b.p, b.n), "views") : -1, v = -1;
    uint64_t *kk = NULL, *vv = NULL; uint32_t m = vs >= 0 && j.node[vs].t == WJ_OBJ ? wj_items(&j, (uint64_t)vs, &kk, &vv) : 0;
    for (uint32_t k = 0; k < m; k++) { char *z = vj_dup(&j, (int64_t)kk[k]); if (z && qr_same(r, z, name)) v = (int64_t)vv[k]; free(z); }
    free(kk); free(vv);
    if (v < 0) { rc = 0; snprintf(r->err, r->errlen, "%s", why); }
    else {
        static const char *const st[] = {"", "postgres", "mysql", "sqlite"}; VNames c = {0}; QSel *q = NULL; uint32_t np = 0; char *sql = vj_dup(&j, ov_get(&j, v, "sql"));
        r->err[0] = 0;
        if (!sql) rc = QR_NO(VU_E_CORRUPT, "view '%s' has no text", name);
        else if (!ov_is(&j, ov_get(&j, v, "style"), st[r->kind])) rc = QR_NO(VU_E_UNSUPPORTED, "view '%s' was written in another style of SQL", name);
        else if (r->views >= 30) rc = QR_NO(VU_E_LIMIT, "view '%s': views stand in each other too deep", name);
        else {
            char *copy = (char *)qr_get(r, strlen(sql) + 1);
            r->views++;
            if (!copy) rc = QR_BIG(); else { strcpy(copy, sql); if (!(rc = qp_parse(copy, strlen(copy), r->kind, r->mem, &q, &np, r->err, r->errlen))) rc = np ? QR_NO(VU_E_ARG, "a view has no parameters") : qn_plan(r, q, NULL, NULL); }
            r->views--;
            if (!rc && ov_get(&j, v, "columns") >= 0) vj_names(&j, ov_get(&j, v, "columns"), &c);
            const char **own = (const char **)qr_get(r, ((uint64_t)c.n + 1) * sizeof *own);
            for (uint32_t k = 0; k < c.n && own; k++) { char *z = (char *)qr_get(r, strlen(c.c[k]) + 1); if (z) strcpy(z, c.c[k]); own[k] = z ? z : ""; }
            if (!rc && own) { const QPlan *in = (const QPlan *)q->plan; t->sub = q; rc = qn_cols(r, &t->col, &t->w, in->name, in->nout, own, c.n, name); }
            if (!rc && f->ncols) rc = qn_cols(r, &t->col, &t->w, t->col, t->w, f->cols, f->ncols, name);
            if (!rc) rc = 1;
            vnames_free(&c);
        }
        free(sql);
    }
    wj_free(&j); free(b.p); d->use = was;
    return rc;
}
static int qn_from(QRun *r, QPlan *p, QScope *s) {
    QSel *q = p->q;
    int rc;
    if (q->nfrom > 64) return QR_NO(VU_E_LIMIT, "a query can join 64 tables");
    QUsed u; memset(&u, 0, sizeof u);
    qu_sel(&u, q);
    p->it = (QItem *)qr_get(r, ((uint64_t)q->nfrom + 1) * sizeof *p->it);
    p->on = (QCond **)qr_get(r, ((uint64_t)q->nfrom + 1) * sizeof *p->on); p->non = (uint32_t *)qr_get(r, ((uint64_t)q->nfrom + 1) * 4);
    rc = p->it && p->on && p->non ? VU_OK : QR_BIG();
    p->inner = 1;
    for (uint32_t k = 0; k < q->nfrom && !rc; k++) {
        const QFrom *f = &q->from[k]; QItem *t = &p->it[k];
        p->inner &= f->join <= QJ_INNER || f->join == QJ_CROSS;
        t->base = p->ncol; t->as = f->as ? f->as : f->name ? (strrchr(f->name, '.') ? strrchr(f->name, '.') + 1 : f->name) : "";
        if (f->sub) {
            if ((rc = qn_plan(r, f->sub, s->up, p->env))) break;
            q->dep |= f->sub->dep;                                    /* it looks at a query around this one */
            const QPlan *in = (const QPlan *)f->sub->plan;
            t->sub = f->sub;
            rc = qn_cols(r, &t->col, &t->w, in->name, in->nout, f->cols, f->ncols, t->as);
        } else {
            QEnv *e = p->env;
            while (e && !qr_same(r, e->name, f->name)) e = e->up;
            if (e) { if (!e->ready) { rc = QR_NO(VU_E_ARG, "WITH: '%s' refers to itself: that needs WITH RECURSIVE and UNION", f->name); break; } t->env = e; q->dep |= e->q->dep; rc = qn_cols(r, &t->col, &t->w, e->col, e->ncol, f->cols, f->ncols, t->as); }
            else if ((rc = qn_table(r, f, t, &u)) == VU_E_NOTFOUND && !f->version && !f->shy) { int v = qn_view(r, f, t); if (v) rc = v < 0 ? v : VU_OK; }
            else if (!rc && f->ncols) { t->from = t->col; rc = qn_cols(r, &t->col, &t->w, t->col, t->w, f->cols, f->ncols, t->as); }
        }
        if (rc) break;
        if (!(t->hide = (uint8_t *)qr_get(r, (uint64_t)t->w + 1))) { rc = QR_BIG(); break; }
        if (f->shy) memset(t->hide, 1, t->w);                         /* its columns are only found with its name before them */
        p->ncol += t->w; p->nit = k + 1;
        for (uint32_t z = 0; z < k && !rc; z++) if (*t->as && qr_same(r, p->it[z].as, t->as)) rc = QR_NO(VU_E_ARG, "two tables are called '%s': give one another name", t->as);
        const char **use = f->use; uint32_t nuse = f->nuse;
        if (f->natural && !rc) {
            if (!(use = (const char **)qr_get(r, ((uint64_t)t->w + 1) * sizeof *use))) { rc = QR_BIG(); break; }
            for (uint32_t c = 0; c < t->w; c++) for (uint32_t z = 0, hit = 0; z < k && !hit; z++) for (uint32_t y = 0; y < p->it[z].w && !hit; y++) if (!p->it[z].hide[y] && qr_same(r, p->it[z].col[y], t->col[c])) { use[nuse++] = t->col[c]; hit = 1; }
        }
        if (nuse && f->join == QJ_FULL) rc = QR_NO(VU_E_UNSUPPORTED, "FULL JOIN with USING or NATURAL is not supported: write ON");
        for (uint32_t z = 0; z < nuse && !rc; z++) {
            QName n = {NULL, use[z]}; uint32_t a = 0, b = UINT32_MAX;
            if ((rc = qn_find(r, p, k, &n, &a)) != 1) { rc = rc < 0 ? rc : QR_NO(VU_E_SCHEMA, "USING: no column '%s' on the left", use[z]); break; }
            rc = VU_OK;
            for (uint32_t c = 0; c < t->w; c++) if (qr_same(r, t->col[c], use[z])) b = t->base + c;
            if (b == UINT32_MAX) { rc = QR_NO(VU_E_SCHEMA, "USING: no column '%s' in '%s'", use[z], t->as); break; }
            XE *e = (XE *)qr_get(r, 3 * sizeof *e), **v = (XE **)qr_get(r, 2 * sizeof *v);
            if (!e || !v) { rc = QR_BIG(); break; }
            e[0].op = XO_EQ; e[0].n = 2; e[0].a = v; v[0] = &e[1]; v[1] = &e[2]; e[1].op = e[2].op = XO_COL; e[1].at = a; e[2].at = b;
            if (f->join == QJ_RIGHT) { const uint32_t i = qn_item(p, a); p->it[i].hide[a - p->it[i].base] = 1; } else t->hide[b - t->base] = 1;
            rc = qn_conds(r, p, e, &p->on[k], &p->non[k]);
        }
        if (f->on && !rc) { QScope on = *s; on.vis = k + 1; on.agg = 0; if (!(rc = qn_bind(r, f->on, &on))) rc = qn_conds(r, p, f->on, &p->on[k], &p->non[k]); }
    }
    vnames_free(&u.n);
    for (uint32_t k = 0; k < p->nit && p->inner && !rc; k++) for (uint32_t z = 0; z < p->non[k] && !rc; z++) rc = qn_conds(r, p, p->on[k][z].e, &p->c, &p->nc);
    s->vis = p->nit;
    return rc;
}
/* ORDER BY and GROUP BY may say the number or the name of a result column */
static XE *qn_result(QRun *r, const QPlan *p, XE *e, int by_name, int *rc) {
    if (e->op == XO_CONST && e->v.t == XV_INT) { if (e->v.v.i < 1 || e->v.v.i > p->nout) { *rc = QR_NO(VU_E_ARG, "there is no result column %lld", (long long)e->v.v.i); return e; } return p->out[e->v.v.i - 1]; }
    if (by_name && e->op == XO_COL && e->at == UINT32_MAX && !((const QName *)e->own)->tab) for (uint32_t k = 0; k < p->nout; k++) if (p->name[k] && qr_same(r, p->name[k], ((const QName *)e->own)->col)) return p->out[k];
    return e;
}
static const char *qn_name(const QRun *r, const XE *e) {
    if (e->op == XO_COL && e->own) return ((const QName *)e->own)->col;
    if (e->op == XO_FN) return e->fn->name;
    if (e->op == XO_CAST && r->kind == VDB_POSTGRES) return qn_name(r, e->a[0]);
    if (e->op == XO_CASE) return "case";
    if (e->op == XO_SLOT && ((const QAgg *)e->own)->win && ((const QAgg *)e->own)->win->fn) return ((const QAgg *)e->own)->win->name;
    if (e->op == XO_SLOT) { static const char *const w[] = {"count", "sum", "avg", "min", "max", "string_agg", "json_agg", "bool_and", "bool_or", "stddev", "stddev_pop", "variance", "var_pop"}; return w[((const QAgg *)e->own)->kind]; }
    return "?column?";
}
static int qn_with(QRun *r, QPlan *p, QScope *up) {
    QSel *q = p->q;
    int rc = VU_OK;
    for (uint32_t k = 0; k < q->nwith && !rc; k++) {
        const QWith *w = &q->with[k];
        QEnv *e = (QEnv *)qr_get(r, sizeof *e);
        if (!e) return QR_BIG();
        e->name = w->name; e->q = w->q; e->up = p->env;
        if (q->recursive && w->q->set == QU_UNION && !w->q->norder && !w->q->limit) {      /* the first part says what the columns are, the second one sees the name */
            QPlan *all = (QPlan *)qr_get(r, sizeof *all);
            if (!all) return QR_BIG();
            all->q = w->q;
            if ((rc = qn_plan(r, w->q->left, up, p->env))) return rc;
            const QPlan *a = (const QPlan *)w->q->left->plan;
            if ((rc = qn_cols(r, &e->col, &e->ncol, a->name, a->nout, w->cols, w->ncols, w->name))) return rc;
            e->ready = 1; e->rec = 1;
            if ((rc = qn_plan(r, w->q->right, up, e))) return rc;
            if (((const QPlan *)w->q->right->plan)->nout != e->ncol) return QR_NO(VU_E_ARG, "WITH '%s': both sides of UNION need the same number of columns", w->name);
            all->name = e->col; all->nout = e->ncol; all->env = e;
            w->q->plan = all; w->q->dep |= w->q->left->dep | w->q->right->dep;
        } else {
            if ((rc = qn_plan(r, w->q, up, p->env))) return rc;
            const QPlan *a = (const QPlan *)w->q->plan;
            rc = qn_cols(r, &e->col, &e->ncol, a->name, a->nout, w->cols, w->ncols, w->name);
            e->ready = 1;
        }
        q->dep |= w->q->dep;
        p->env = e;
    }
    return rc;
}
static int qn_plan(QRun *r, QSel *q, QScope *up, QEnv *env) {
    int rc;
    if (q->plan) return VU_OK;
    QPlan *p = (QPlan *)qr_get(r, sizeof *p);
    if (!p) return QR_BIG();
    p->q = q; p->env = env; q->plan = p;
    QScope s = {p, 0, 0, up, 0};
    if ((rc = qn_with(r, p, up))) return rc;
    if (q->set || q->nrows) {
        if (q->set) {
            if ((rc = qn_plan(r, q->left, up, p->env)) || (rc = qn_plan(r, q->right, up, p->env))) return rc;
            const QPlan *a = (const QPlan *)q->left->plan, *b = (const QPlan *)q->right->plan;
            if (a->nout != b->nout) return QR_NO(VU_E_ARG, "both sides of UNION, INTERSECT and EXCEPT need the same number of columns, not %u and %u", a->nout, b->nout);
            p->nout = a->nout; p->name = a->name; q->dep |= q->left->dep | q->right->dep;
        } else {
            p->nout = q->width;
            if (!(p->name = (const char **)qr_get(r, ((uint64_t)q->width + 1) * sizeof *p->name))) return QR_BIG();
            for (uint32_t k = 0; k < q->width; k++) { char *z = (char *)qr_get(r, 24); if (!z) return QR_BIG(); snprintf(z, 24, r->kind == VDB_MYSQL ? "column_%u" : "column%u", r->kind == VDB_MYSQL ? k : k + 1); p->name[k] = z; }
            for (uint32_t k = 0; k < q->nrows; k++) for (uint32_t z = 0; z < q->width; z++) if ((rc = qn_bind(r, q->rows[k][z], &s))) return rc;
        }
        p->norder = q->norder; p->order = q->order;
        if (!(p->order_at = (uint32_t *)qr_get(r, ((uint64_t)q->norder + 1) * 4))) return QR_BIG();
        for (uint32_t k = 0; k < q->norder; k++) {
            const XE *e = q->order[k].e; uint32_t at = UINT32_MAX;
            if (e->op == XO_CONST && e->v.t == XV_INT && e->v.v.i >= 1 && e->v.v.i <= p->nout) at = (uint32_t)e->v.v.i - 1;
            else if (e->op == XO_COL && !((const QName *)e->own)->tab) for (uint32_t z = p->nout; z-- > 0;) if (qr_same(r, p->name[z], ((const QName *)e->own)->col)) at = z;
            if (at == UINT32_MAX) return QR_NO(VU_E_ARG, "here ORDER BY can only name a result column");
            p->order_at[k] = at;
        }
        if ((rc = qn_bind(r, q->limit, &s)) || (rc = qn_bind(r, q->offset, &s))) return rc;
        return VU_OK;
    }
    if ((rc = qn_from(r, p, &s))) return rc;
    if (q->where) { if ((rc = qn_bind(r, q->where, &s)) || (rc = qn_conds(r, p, q->where, &p->c, &p->nc))) return rc; }
    /* the result columns */
    uint32_t most = 0;
    for (uint32_t k = 0; k < q->nout; k++) most += q->out[k].star ? p->ncol : 1;
    p->out = (XE **)qr_get(r, ((uint64_t)most + 1) * sizeof *p->out); p->name = (const char **)qr_get(r, ((uint64_t)most + 1) * sizeof *p->name);
    if (!p->out || !p->name) return QR_BIG();
    s.agg = s.win = 1;
    for (uint32_t k = 0; k < q->nout; k++) {
        const QOut *o = &q->out[k];
        if (!o->star) { p->name[p->nout] = o->as ? o->as : qn_name(r, o->e); p->out[p->nout++] = o->e; if ((rc = qn_bind(r, o->e, &s))) return rc; continue; }
        int hit = 0;
        for (uint32_t z = 0; z < p->nit; z++) {
            const QItem *t = &p->it[z];
            if (o->of && !qr_same(r, t->as, o->of)) continue;
            hit = 1;
            for (uint32_t c = 0; c < t->w; c++) { if (t->hide[c] && !o->of) continue; XE *e = (XE *)qr_get(r, sizeof *e); if (!e) return QR_BIG(); e->op = XO_COL; e->at = t->base + c; p->name[p->nout] = t->col[c]; p->out[p->nout++] = e; }
        }
        if (!hit) return o->of ? QR_NO(VU_E_NOTFOUND, "no table '%s' in FROM", o->of) : QR_NO(VU_E_ARG, "* needs a table in FROM");
    }
    p->group = q->group; p->ngroup = q->ngroup;
    for (uint32_t k = 0; k < p->ngroup; k++) {
        uint32_t at = 0; int own = 0;
        if (q->group[k]->op == XO_COL && q->group[k]->at == UINT32_MAX && (own = qn_find(r, p, p->nit, (const QName *)q->group[k]->own, &at)) < 0) return own;
        p->group[k] = qn_result(r, p, q->group[k], !own, &rc);       /* a column of the tables comes before a result column of the same name */
        QScope g = s; g.agg = g.win = 0;
        if (rc || (rc = qn_bind(r, p->group[k], &g))) return rc;
        if (p->group[k]->op == XO_SLOT) return QR_NO(VU_E_ARG, "an aggregate cannot stand in GROUP BY");
        if (qn_windowed(p, p->group[k])) return QR_NO(VU_E_ARG, "a window function cannot stand in GROUP BY");
    }
    s.win = 0;
    if ((rc = qn_bind(r, q->having, &s))) return rc;
    s.win = 1;
    p->order = q->order; p->norder = q->norder;
    for (uint32_t k = 0; k < p->norder; k++) { p->order[k].e = qn_result(r, p, q->order[k].e, 1, &rc); if (rc || (rc = qn_bind(r, p->order[k].e, &s))) return rc; }
    for (uint32_t k = 0; k < q->non; k++) { q->on[k] = qn_result(r, p, q->on[k], 1, &rc); if (rc || (rc = qn_bind(r, q->on[k], &s))) return rc; }
    s.vis = 0; s.agg = s.win = 0;
    if ((rc = qn_bind(r, q->limit, &s)) || (rc = qn_bind(r, q->offset, &s))) return rc;
    p->grouped = p->ngroup || p->nagg || q->having;
    if (p->grouped && r->kind != VDB_SQLITE) {
        for (uint32_t k = 0; k < p->nout; k++) if ((rc = qn_grouped(r, p, p->out[k]))) return rc;
        for (uint32_t k = 0; k < p->norder; k++) if ((rc = qn_grouped(r, p, p->order[k].e))) return rc;
        if (q->having && (rc = qn_grouped(r, p, q->having))) return rc;
    }
    return VU_OK;
}

/* ================================================================ 5. running a plan */

static int qr_room(QRun *r, XMem *m, QRows *o) {                      /* for one more row */
    if (o->n < o->cap) return VU_OK;
    uint64_t cap = o->cap ? 2 * o->cap : 64;
    XVal *v = (XVal *)xm_get(m, cap * (o->w ? o->w : 1) * sizeof *v);
    if (!v) return QR_BIG();
    if (o->n) memcpy(v, o->v, (size_t)(o->n * o->w) * sizeof *v);
    o->v = v; o->cap = cap;
    return VU_OK;
}
static int qx_call(XCtx *c, const XE *e, XVal *out);
static XCtx qx_ctx(QRun *r, const QFrame *f, XMem *m) {
    XCtx c; memset(&c, 0, sizeof c);
    c.s = r->st; c.col = f->row; c.ncol = f->p ? f->p->ncol + f->p->nwin : 0; c.param = r->param; c.nparam = r->nparam; c.slot = f->slot; c.nslot = f->slot ? f->p->nagg : 0;
    c.mem = m; c.now_us = r->now; c.call = qx_call; c.own = (void *)(uintptr_t)f; c.run = r; c.err = r->err; c.errlen = r->errlen;
    return c;
}
/* a value as bytes that are the same for equal values. near: also for numbers that are only equal as floats; then the hits are tested again */
static void qk_put(WJBuf *b, const XStyle *st, const XVal *a, int near) {
    uint8_t t = a->t;
    if (t == XV_BOOL || t == XV_INT || t == XV_DEC || t == XV_FLOAT) {
        __int128 d = 0; int sc = 0, whole = 1; double f = xv_f(a);
        if (t == XV_FLOAT) { whole = fabs(f) < 9e18 && trunc(f) == f; if (whole) d = (__int128)f; }
        else { xd_exact(a, &d, &sc); while (sc && d % 10 == 0) { d /= 10; sc--; } whole = !sc && (!near || (d >= -(__int128)9000000000000000000LL && d <= (__int128)9000000000000000000LL)); }
        if (near && whole) { double g = (double)(int64_t)d; wjb_put(b, "n", 1); wjb_put(b, &g, 8); }
        else if (whole) { wjb_put(b, "i", 1); wjb_put(b, &d, 16); }
        else if (near || t == XV_FLOAT) { if (isnan(f)) f = NAN; wjb_put(b, "n", 1); wjb_put(b, &f, 8); }
        else { uint8_t s = (uint8_t)sc; wjb_put(b, "d", 1); wjb_put(b, &s, 1); wjb_put(b, &d, 16); }
        return;
    }
    if (t == XV_NULL) { wjb_put(b, "0", 1); return; }
    if (t == XV_DATE) { wjb_put(b, "D", 1); wjb_put(b, &a->sc, 1); wjb_put(b, &a->v.i, 8); return; }
    wjb_put(b, t == XV_TEXT ? "t" : t == XV_BYTES ? "b" : "j", 1); wjb_put(b, &a->n, 8);
    uint64_t at = b->n;
    wjb_put(b, a->v.p, a->n);
    if (st->fold_case && t == XV_TEXT) for (; at < b->n; at++) b->p[at] = (uint8_t)xc_low(b->p[at]);
}

/* cells of a column of a batch -> values. off: where the bytes of the next row begin, for vectors of varying length */
static int qx_cell(QRun *r, XMem *m, const W5Val *v, uint64_t k, uint64_t *off, XVal *o) {
    const uint8_t *p = NULL; uint64_t n = 0; int t = XV_TEXT, null = v->valid && !v->valid[k];
    *o = xv_null();
    if (v->kind == W5V_ARRAY && v->ndim == 1 && v->k == 'u' && v->w == 1) {      /* bytes */
        n = v->fixed ? v->shape[0] : v->shapes[k];
        p = v->data + (v->fixed ? k * n : *off); *off += n; t = XV_BYTES;
        if (null) return VU_OK;
    } else {
        if (null) return VU_OK;
        switch (v->kind) {
        case W5V_NUMBERS: {
            W5A a = w5a(v->data, v->rows, v->w, v->k);
            if (v->k == 'b' || (v->dtype == 0x30 && v->w == 1)) *o = r->kind == VDB_POSTGRES ? xv_bool(v->data[k] != 0) : xv_int(v->data[k] != 0);
            else if (v->k == 'f') *o = xv_float(w5a_f(a, k));
            else if (v->k == 'u') { uint64_t u = w5a_u(a, k); *o = u > (uint64_t)INT64_MAX ? xv_dec(u, 0) : xv_int((int64_t)u); }
            else *o = xv_int(w5a_i(a, k));
            return VU_OK;
        }
        case W5V_DATETIME: { int64_t i; memcpy(&i, v->data + 8 * k, 8); if (i == INT64_MIN) return VU_OK; o->t = XV_DATE; o->sc = (uint8_t)v->unit; o->v.i = i; return VU_OK; }
        case W5V_DECIMAL: { int64_t i; memcpy(&i, v->data + 8 * k, 8); *o = xv_dec(i, v->places); return VU_OK; }
        case W5V_LABELS: { uint32_t c; memcpy(&c, v->data + 4 * k, 4); if (c >= v->nlevels) return QR_NO(VU_E_CORRUPT, "a label without a name"); uint64_t a = c ? v->lends[c - 1] : 0; p = v->lbytes + a; n = v->lends[c] - a; break; }
        case W5V_BYTES: { uint64_t a = k ? v->ends[k - 1] : 0; p = v->bytes + a; n = v->ends[k] - a; t = v->formats ? XV_BYTES : v->json ? XV_JSON : XV_TEXT; break; }
        case W5V_CLIPS: return QR_NO(VU_E_UNSUPPORTED, "clips (video with audio) cannot be read by a command");
        default: {
            WJBuf b = {0};
            if (w5v_json(v, k, 0, &b)) { free(b.p); return QR_NO(VU_E_UNSUPPORTED, "a column has values that a command cannot show"); }
            t = XV_JSON;
            if (v->kind == W5V_CHAR) { WJDoc j; wj_init(&j); int64_t x = wj_parse(&j, b.p, b.n); uint8_t *z = x >= 0 && j.node[x].t == WJ_STR ? (uint8_t *)xm_get(m, j.node[x].v.s.b + 1) : NULL; if (z) { memcpy(z, j.text + j.node[x].v.s.a, (size_t)j.node[x].v.s.b); *o = xv_bytes(XV_TEXT, z, j.node[x].v.s.b); } wj_free(&j); free(b.p); return z ? VU_OK : QR_BIG(); }
            uint8_t *z = (uint8_t *)xm_get(m, b.n + 1);
            if (z) memcpy(z, b.p, (size_t)b.n);
            n = b.n; free(b.p);
            if (!z) return QR_BIG();
            *o = xv_bytes(t, z, n);
            return VU_OK;
        }
        }
    }
    uint8_t *z = (uint8_t *)xm_get(m, n + 1);
    if (!z) return QR_BIG();
    if (n) memcpy(z, p, (size_t)n);
    *o = xv_bytes(t, z, n);
    return VU_OK;
}
static int qx_wide(QRun *r, XVal *o) {                               /* its text -> the number */
    __int128 d; int sc; XVal t;
    if (o->t != XV_TEXT) return VU_OK;
    if (!vc_dec(o->v.p, o->n, &d, &sc)) { *o = xv_dec(d, sc); return VU_OK; }
    uint64_t n = 0; int plain = 1;
    for (uint64_t k = 0; k < o->n; k++) { int c = o->v.p[k]; if (isdigit(c)) n++; else if (c != '.' && c != '-' && c != '+') plain = 0; }
    if (plain && n > 36) return QR_NO(VU_E_LIMIT, "a number of %llu digits: commands calculate with 36 at most", VU_U(n));
    if (xv_number(o->v.p, o->n, 1, &t)) *o = t;                       /* 1e5, NaN. Anything else came from a program without types: it stays text */
    return VU_OK;
}
/* The rows that can pass: whole numbers and texts that are compared with a constant are looked up in the column alone, with what the file knows of its chunks. All conditions
 * are tested on them afterwards as on any row, so this may name too many, never too few. 0: read every row */
static int qx_lit(const QRun *r, W5Many *s, uint32_t col, const XVal *v, char num[24], const uint8_t **p, uint64_t *n) {
    if (v->t == XV_INT && vk_whole(s, col)) { *n = (uint64_t)snprintf(num, 24, "%lld", (long long)v->v.i); *p = (const uint8_t *)num; return 1; }
    if (v->t == XV_TEXT && !r->st->fold_case && w5set_col_dtype(s, col) == 0x90) { *p = v->v.p; *n = v->n; return 1; }
    return 0;
}
static int qx_near(const QRun *r, const QPlan *p, uint32_t at, const QItem *t, const uint32_t *cols, int safe, W5Many *s, uint64_t **rows, uint64_t *n) {
    const uint8_t *v[VK_FEW]; uint64_t len[VK_FEW]; char num[VK_FEW][24], e[200];
    *rows = NULL; *n = 0;
    if (s->rows <= 4096) return 0;
    if (t->nwant && t->nwant <= VK_FEW) for (uint32_t k = 0; k < t->w; k++) {
        if (strcmp(t->col[k], t->ask)) continue;
        uint32_t m = 0;
        while (m < t->nwant && qx_lit(r, s, cols[k], t->want[m], num[m], &v[m], &len[m])) m++;
        return m == t->nwant && vk_rows(s, cols[k], v, len, m, rows, n);
    }
    W5Pred q[VK_FEW]; uint32_t m = 0;
    for (uint32_t z = 0; z < p->nc && safe && m < VK_FEW; z++) {
        const XE *x = p->c[z].e; XVal w;
        if (!p->c[z].late && p->c[z].mask == 1ull << at && x->op == XO_LIKE && x->n == 2 && !r->st->like_fold && x->a[0]->op == XO_COL && x->a[0]->at >= t->base && x->a[0]->at < t->base + t->w && qx_value(r, x->a[1], &w) && w.t == XV_TEXT) {
            const uint32_t col = cols[x->a[0]->at - t->base]; uint64_t k = 0;      /* what stands before the first % or _ */
            while (k < w.n && w.v.p[k] != '%' && w.v.p[k] != '_' && w.v.p[k] != '\\') k++;
            if (k && w5set_col_dtype(s, col) == 0x90) { q[m] = (W5Pred){.col = col, .op = W5_OP_PREFIX, .val = w.v.p, .val_len = k}; m++; }
            continue;
        }
        if (p->c[z].late || p->c[z].mask != 1ull << at || x->n != 2 || x->op < XO_EQ || x->op > XO_GE || x->op == XO_NE) continue;
        int turned = x->a[0]->op != XO_COL, op = x->op == XO_EQ ? W5_OP_EQ : (x->op == XO_LT || x->op == XO_LE) != turned ? W5_OP_LE : W5_OP_GE;
        const XE *c = x->a[turned];
        if (c->op != XO_COL || c->at < t->base || c->at >= t->base + t->w || !qx_value(r, x->a[!turned], &w) || t->dec[c->at - t->base]) continue;
        uint32_t col = cols[c->at - t->base];
        if ((w.t == XV_TEXT && op != W5_OP_EQ) || !qx_lit(r, s, col, &w, num[m], &v[m], &len[m])) continue;
        q[m] = (W5Pred){.col = col, .op = (uint8_t)op, .val = v[m], .val_len = len[m]}; m++;
    }
    for (uint32_t z = 0; z < p->nc && safe && !m; z++) {              /* IN with a few constants */
        const XE *x = p->c[z].e; XVal w; uint32_t k = 0;
        if (p->c[z].late || p->c[z].mask != 1ull << at || x->op != XO_IN || x->n < 2 || x->n - 1 > VK_FEW || x->a[0]->op != XO_COL || x->a[0]->at < t->base || x->a[0]->at >= t->base + t->w || t->dec[x->a[0]->at - t->base]) continue;
        const uint32_t col = cols[x->a[0]->at - t->base];
        while (k < x->n - 1 && qx_value(r, x->a[k + 1], &w) && qx_lit(r, s, col, &w, num[k], &v[k], &len[k])) k++;
        if (k == x->n - 1) return vk_rows(s, col, v, len, k, rows, n);
    }
    if (!m) return 0;
    if (w5set_filter(s, q, m, 1, rows, n, e, sizeof e) || *n > s->rows / 4) { free(*rows); *rows = NULL; return 0; }
    return 1;
}
static void qx_looks(const XE *e, const QItem *t, uint8_t *at) { if (e->op == XO_COL && e->at >= t->base && e->at < t->base + t->w) at[e->at - t->base] = 1; for (uint32_t k = 0; k < e->n; k++) qx_looks(e->a[k], t, at); }
static int qx_open(QRun *r, const QItem *t, uint32_t q, W5Many **s) {      /* a table, or a partition of it. NULL: it has no rows yet */
    r->err[0] = 0;
    if (t->version) { char *a = vdb_address(r->d->file, t->db, t->part[q]); *s = w5set_open_at(a, 2, t->version, r->err, r->errlen); free(a); return *s ? VU_OK : vu_classify(0, r->err); }
    char *use = r->d->use;
    r->d->use = (char *)(uintptr_t)t->db;
    *s = vdb_table(r->d, t->part[q], r->err, r->errlen);
    r->d->use = use;
    return !*s && r->err[0] ? vu_classify(0, r->err) : VU_OK;
}
/* the rows of a table that pass the conditions which need nothing else */
static int qx_table(QRun *r, const QPlan *p, uint32_t at, QFrame *up, XMem *m, QItem *t) {
    int rc = VU_OK, safe = p->inner || (!at && p->it);
    for (uint32_t k = 1; k < p->nit && !p->inner; k++) safe &= p->q->from[k].join != QJ_RIGHT && p->q->from[k].join != QJ_FULL;
    XVal *row = (XVal *)qr_get(r, ((uint64_t)p->ncol + 1) * sizeof *row);
    XMem tmp = {0}; tmp.max = r->mem->max;
    if (!row) return QR_BIG();
    QFrame f = {p, row, NULL, up};
    XCtx c = qx_ctx(r, &f, &tmp);
    QRows *o = &t->rows;
    memset(o, 0, sizeof *o); o->w = t->w;
    uint64_t ncap = 0;
    uint8_t *early = (uint8_t *)qr_get(r, (uint64_t)t->w + 1);        /* the columns that the conditions look at */
    if (!early) return QR_BIG();
    for (uint32_t z = 0; z < p->nc && safe; z++) if (!p->c[z].late && !(p->c[z].mask & ~(1ull << at))) qx_looks(p->c[z].e, t, early);
    for (uint32_t q = 0; q < t->npart && !rc && !(t->most && o->n >= t->most); q++) {
        W5Many *s;
        if ((rc = qx_open(r, t, q, &s))) break;
        if (!s) continue;                                             /* no rows */
        uint32_t *cols = (uint32_t *)edit_xcalloc((size_t)t->w * 4 + 4); W5Val *v = (W5Val *)edit_xcalloc(((size_t)t->w + 1) * sizeof *v);
        uint64_t *off = (uint64_t *)edit_xcalloc((size_t)t->w * 8 + 8), rows = w5set_rows(s);
        const char **file = (const char **)t->from;
        for (uint32_t k = 0; k < t->w && !rc; k++) { const char *n = file ? file[k] : t->col[k]; int64_t x = w5set_find_name(s, (const uint8_t *)n, (uint32_t)strlen(n)); if (x < 0) rc = QR_NO(VU_E_SCHEMA, "no column '%s' in '%s'", n, t->part[q]); else cols[k] = (uint32_t)x; }
        uint64_t *ids = NULL, some;
        uint64_t look = t->most && rows > 4 * 4096 ? 4 * 4096 : 0;      /* few rows are wanted: perhaps they are among the first */
        if (!rc && t->w && !look && qx_near(r, p, at, t, cols, safe, s, &ids, &some)) rows = some;
        int tests = 0;
        for (uint32_t z = 0; z < p->nc && safe; z++) tests |= !p->c[z].late && !(p->c[z].mask & ~(1ull << at));
        if (!rc && !t->w && !tests && !t->number) {                   /* only how many there are */
            uint64_t n = t->most && rows > t->most - o->n ? t->most - o->n : rows;
            o->n += n; rows = 0;
        }
        for (uint64_t a = 0; a < rows && !rc; a += 4096) {
            const int now = look && a == look;
            if (now) look = 0;
            if (now && qx_near(r, p, at, t, cols, safe, s, &ids, &some)) { uint64_t z = 0; while (z < some && ids[z] < a) z++; memmove(ids, ids + z, (size_t)(some - z) * 8); rows = some - z; a = 0; if (!rows) break; }
            uint64_t n = rows - a < 4096 ? rows - a : 4096;
            if ((rc = qr_stop(r))) break;
            if (t->w && (ids ? w5set_take(s, cols, t->w, ids + a, n, v, r->err, r->errlen) : w5set_read_columns(s, cols, t->w, a, n, 1, v, r->err, r->errlen))) { rc = vu_classify(0, r->err); break; }
            memset(off, 0, (size_t)t->w * 8);
            for (uint64_t k = 0; k < n && !rc; k++) {
                if ((rc = qr_room(r, m, o))) break;
                XVal *to = o->v + o->n * o->w; int keep = 1;
                for (uint32_t z = 0; z < t->w && !rc; z++) { if (!early[z] && v[z].kind != W5V_ARRAY) { to[z] = xv_null(); continue; } if (!(rc = qx_cell(r, m, &v[z], k, &off[z], &to[z])) && t->dec[z]) rc = qx_wide(r, &to[z]); }
                if (rc) break;
                if (safe && t->w) memcpy(row + t->base, to, t->w * sizeof *row);
                for (uint32_t z = 0; z < p->nc && safe && keep && !rc; z++) { if (p->c[z].late || p->c[z].mask & ~(1ull << at)) continue; keep = x_true(&c, p->c[z].e); if (keep < 0) rc = c.code; }
                xm_clear(&tmp);
                if (rc || !keep) continue;
                for (uint32_t z = 0; z < t->w && !rc; z++) if (!early[z] && v[z].kind != W5V_ARRAY && !(rc = qx_cell(r, m, &v[z], k, &off[z], &to[z])) && t->dec[z]) rc = qx_wide(r, &to[z]);      /* the others only for rows that stay */
                if (rc) break;
                if (t->number) {
                    if (o->n == ncap) { uint64_t cap = ncap ? 2 * ncap : 64, *no = (uint64_t *)xm_get(m, cap * 8); uint32_t *in = (uint32_t *)xm_get(m, cap * 4); if (!no || !in) { rc = QR_BIG(); break; } if (ncap) { memcpy(no, t->no, (size_t)ncap * 8); memcpy(in, t->in, (size_t)ncap * 4); } t->no = no; t->in = in; ncap = cap; }
                    t->no[o->n] = ids ? ids[a + k] : a + k; t->in[o->n] = q;
                }
                if (++o->n == t->most) { rows = 0; break; }          /* enough */
            }
            for (uint32_t z = 0; z < t->w; z++) w5v_free(&v[z]);
        }
        free(ids); free(cols); free(v); free(off);
        w5set_close(s);
    }
    xm_free(&tmp);
    return rc;
}

typedef struct { uint64_t *t, n, cap; uint32_t w; uint64_t *one; } QTup;      /* joined rows: the row of every table, UINT64_MAX: nulls. one: a table alone, row k is row k; the room for its number */
static const uint64_t *qt_at(const QTup *t, uint64_t k) { if (!t->one) return t->t + k * t->w; *t->one = k; return t->one; }
static int qt_add(QRun *r, XMem *m, QTup *t, const uint64_t *left, uint32_t k, uint64_t right) {
    if (t->n == t->cap) { uint64_t cap = t->cap ? 2 * t->cap : 256, *v = (uint64_t *)xm_get(m, cap * t->w * 8); if (!v) return QR_BIG(); if (t->n) memcpy(v, t->t, (size_t)(t->n * t->w) * 8); t->t = v; t->cap = cap; }
    uint64_t *o = t->t + t->n++ * t->w;
    for (uint32_t z = 0; z < t->w; z++) o[z] = z < k && left ? left[z] : UINT64_MAX;
    if (k < t->w) o[k] = right;
    return VU_OK;
}
static void qt_fill(const QPlan *p, const uint64_t *tup, uint32_t n, XVal *row) {
    for (uint32_t k = 0; k < n; k++) { const QItem *t = &p->it[k]; if (!t->w) continue; if (!tup || tup[k] == UINT64_MAX) memset(row + t->base, 0, t->w * sizeof *row); else memcpy(row + t->base, t->rows.v + tup[k] * t->w, t->w * sizeof *row); }
}
static int qx_join(QRun *r, const QPlan *p, uint32_t k, QFrame *f, XVal *row, XMem *m, const QTup *left, QTup *out) {
    const QItem *t = &p->it[k]; const QFrom *j = &p->q->from[k];
    uint32_t nc = p->inner ? p->nc : p->non[k], nh = 0, nt = 0; const QCond *from = p->inner ? p->c : p->on[k];
    uint64_t me = 1ull << k, below = me - 1, nr = t->rows.n;
    int rc = VU_OK, outer_left = j->join == QJ_LEFT || j->join == QJ_FULL, outer_right = j->join == QJ_RIGHT || j->join == QJ_FULL;
    XE **test = (XE **)edit_xcalloc(((size_t)nc + 1) * sizeof *test), **lk = (XE **)edit_xcalloc(((size_t)nc + 1) * sizeof *lk), **rk = (XE **)edit_xcalloc(((size_t)nc + 1) * sizeof *rk);
    int *cls = (int *)edit_xcalloc((size_t)nc * sizeof *cls + 4);
    for (uint32_t z = 0; z < nc; z++) {
        const QCond *c = &from[z];
        if (p->inner) {                                               /* what can be tested here for the first time */
            if (c->late ? k + 1 < p->nit : (c->mask & ~(me | below)) || !(c->mask & me)) continue;
            if (!c->late && c->mask == me) continue;                  /* was tested when the table was read */
        }
        test[nt++] = c->e;
        if (c->e->op != XO_EQ || c->late) continue;
        int la = 0; uint64_t a = qn_mask(p, c->e->a[0], &la), b = qn_mask(p, c->e->a[1], &la);
        if (a == me && b && !(b & ~below)) { rk[nh] = c->e->a[0]; lk[nh++] = c->e->a[1]; }
        else if (b == me && a && !(a & ~below)) { rk[nh] = c->e->a[1]; lk[nh++] = c->e->a[0]; }
    }
    XMem tmp = {0}; tmp.max = r->mem->max;
    XCtx c = qx_ctx(r, f, &tmp);
    W5Map map; w5map_init(&map);
    uint64_t *head = NULL, *next = NULL; uint8_t *hit = (uint8_t *)edit_xcalloc((size_t)nr + 1);
    WJBuf key = {0};
    if (nh) {                                                         /* the rows of this table by their keys; back to front, so that each chain is in order */
        head = (uint64_t *)edit_xmalloc((size_t)nr * 8 + 8); next = (uint64_t *)edit_xmalloc((size_t)nr * 8 + 8);
        for (uint64_t q = nr; q-- > 0 && !rc && nh;) {
            int null = 0;
            if (t->w) memcpy(row + t->base, t->rows.v + q * t->w, t->w * sizeof *row);
            key.n = 0;
            for (uint32_t z = 0; z < nh && !rc; z++) { XVal v; if (x_eval(&c, rk[z], &v)) { rc = c.code; break; } int w = x_class(&v); null |= !w; if (w && !cls[z]) cls[z] = w; if (w && cls[z] != w) { nh = 0; break; } qk_put(&key, r->st, &v, 1); }
            xm_clear(&tmp);
            if (rc || null || !nh) continue;
            int added; uint64_t h = w5map_put(&map, key.p, key.n, &added);
            next[q] = added ? UINT64_MAX : head[h]; head[h] = q;
        }
    }
    uint64_t tried = 0;
    for (uint64_t q = 0; q < left->n && !rc; q++) {
        const uint64_t *tup = qt_at(left, q);
        int found = 0, all = !nh, null = 0;
        if (!(q & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, tup, k, row);
        key.n = 0;
        for (uint32_t z = 0; z < nh && !rc; z++) { XVal v; if (x_eval(&c, lk[z], &v)) { rc = c.code; break; } int w = x_class(&v); null |= !w; if (w && cls[z] && w != cls[z]) all = 1; qk_put(&key, r->st, &v, 1); }      /* other types on both sides: every pair is tested */
        int64_t h = !rc && !all && !null ? w5map_get(&map, key.p, key.n) : -1;
        for (uint64_t i = all ? 0 : h < 0 ? UINT64_MAX : head[h]; !rc && !null && i < nr; i = all ? i + 1 : next[i]) {
            int ok = 1;
            if (!(++tried & 4095) && (rc = qr_stop(r))) break;        /* without an equality every pair is looked at */
            if (t->w) memcpy(row + t->base, t->rows.v + i * t->w, t->w * sizeof *row);
            for (uint32_t z = 0; z < nt && ok; z++) ok = x_true(&c, test[z]);
            xm_clear(&tmp);
            if (ok < 0) { rc = c.code; break; }
            if (!ok) continue;
            found = 1; hit[i] = 1;
            rc = qt_add(r, m, out, tup, k, i);
        }
        if (!rc && !found && outer_left) rc = qt_add(r, m, out, tup, k, UINT64_MAX);
    }
    for (uint64_t i = 0; i < nr && outer_right && !rc; i++) if (!hit[i]) rc = qt_add(r, m, out, NULL, k, i);
    w5map_free(&map); xm_free(&tmp);
    free(test); free(lk); free(rk); free(cls); free(head); free(next); free(hit); free(key.p);
    return rc;
}
/* Few rows on the left and an equality with a column of table k: only the rows with these values are read. Not when the query runs again with other rows on the left */
static int qx_ask(QRun *r, const QPlan *p, uint32_t k, QFrame *f, XVal *row, const QTup *left, QItem *t) {
    const QFrom *j = &p->q->from[k];
    if (p->q->dep || t->ask || t->number || (!p->inner && j->join != QJ_LEFT && j->join != QJ_INNER && j->join != QJ_CROSS)) return VU_OK;
    for (uint32_t z = 0; z < k; z++) if (p->it[z].env || (p->it[z].sub && p->it[z].sub->dep)) return VU_OK;
    const QCond *from = p->inner ? p->c : p->on[k]; const uint32_t nc = p->inner ? p->nc : p->non[k];
    for (uint32_t z = 0; z < nc; z++) {
        if (from[z].late || from[z].e->op != XO_EQ) continue;
        for (int s = 0; s < 2; s++) {
            const XE *me = from[z].e->a[s], *other = from[z].e->a[!s]; int late = 0;
            if (me->op != XO_COL || me->at < t->base || me->at >= t->base + t->w || t->dec[me->at - t->base]) continue;
            const uint64_t mask = qn_mask(p, other, &late);
            if (late || !mask || mask & ~((1ull << k) - 1)) continue;
            uint64_t n = left->n;
            const XVal **want = (const XVal **)qr_get(r, (n + 1) * sizeof *want); XVal *v = (XVal *)qr_get(r, (n + 1) * sizeof *v);
            if (!want || !v) return QR_BIG();
            XCtx c = qx_ctx(r, f, r->mem); uint32_t m = 0;
            for (uint64_t q = 0; q < n; q++) {
                qt_fill(p, qt_at(left, q), k, row);
                if (x_eval(&c, other, &v[q])) return c.code;
                if (v[q].t == XV_NULL) continue;
                if (v[q].t != XV_INT && v[q].t != XV_TEXT) return VU_OK;
                want[m++] = &v[q];
            }
            if (!m) return VU_OK;
            t->ask = t->col[me->at - t->base]; t->want = want; t->nwant = m;
            return VU_OK;
        }
    }
    return VU_OK;
}
static int qx_from(QRun *r, const QPlan *p, QFrame *f, XVal *row, XMem *m, QTup *out) {
    int rc;
    uint64_t wait = 0, rows_left = 0;                                 /* tables that are read when their turn to be joined comes */
    memset(out, 0, sizeof *out); out->w = p->nit ? p->nit : 1;
    for (uint32_t k = 0; k < p->nit; k++) {
        QItem *t = &p->it[k];
        if (t->cached) continue;
        if (t->sub) { int keep = !t->sub->dep; if ((rc = qx_run(r, t->sub, f->up, keep ? r->mem : m, &t->rows))) return rc; t->cached = keep; }
        else if (t->env) {
            QEnv *e = t->env;
            if (!e->done) { if ((rc = qx_run(r, e->q, f->up, e->q->dep ? m : r->mem, &e->rows))) return rc; e->done = !e->q->dep; }
            t->rows = e->rows;
        } else {
            if (k && !p->q->dep && (rows_left = p->it[0].rows.n) <= VK_FEW && p->it[0].cached) wait |= 1ull << k;      /* perhaps not all of it is needed */
            else { if ((rc = qx_table(r, p, k, f->up, r->mem, t))) return rc; t->cached = 1; }
        }
    }
    QTup cur = {NULL, 0, 0, out->w, NULL};
    int left = !p->inner || p->nit != 1 || p->it[0].sub || p->it[0].env;      /* conditions to be tested here: of a table alone all but the late ones were tested when it was read */
    for (uint32_t z = 0; z < p->nc; z++) left |= p->c[z].late;
    left &= p->nc > 0;
    if (!p->nit) rc = qt_add(r, m, &cur, NULL, 1, 0);
    else if (!left || p->nit > 1) { rc = (cur.one = (uint64_t *)xm_get(m, 8 * (uint64_t)out->w)) ? VU_OK : QR_BIG(); if (!rc) { for (uint32_t z = 0; z < out->w; z++) cur.one[z] = UINT64_MAX; cur.n = p->it[0].rows.n; } }
    else { rc = VU_OK; for (uint64_t q = 0; q < p->it[0].rows.n && !rc; q++) rc = qt_add(r, m, &cur, NULL, 0, q); }
    for (uint32_t k = 1; k < p->nit && !rc; k++) { QTup n = {NULL, 0, 0, out->w, NULL};
        if (wait >> k & 1) {
            QItem *t = &p->it[k];
            if (cur.n && cur.n <= VK_FEW) rc = qx_ask(r, p, k, f, row, &cur, t);
            if (!rc) rc = qx_table(r, p, k, f->up, r->mem, t);
            if (rc) break;
            t->cached = 1;
        }
        rc = qx_join(r, p, k, f, row, m, &cur, &n); cur = n; }
    /* the conditions that no join and no table has tested */
    XMem tmp = {0}; tmp.max = r->mem->max;
    XCtx c = qx_ctx(r, f, &tmp);
    uint64_t n = 0;
    if (!left) n = cur.n;
    for (uint64_t q = 0; q < cur.n && !rc && left; q++) {
        int ok = 1;
        if (!(q & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, p->nit ? cur.t + q * cur.w : NULL, p->nit, row);
        for (uint32_t z = 0; z < p->nc && ok > 0; z++) if (!p->inner || p->nit < 2 || !p->c[z].mask) ok = x_true(&c, p->c[z].e);
        xm_clear(&tmp);
        if (ok < 0) rc = c.code; else if (ok) { memmove(cur.t + n * cur.w, cur.t + q * cur.w, cur.w * 8); n++; }
    }
    cur.n = n; *out = cur;
    xm_free(&tmp);
    return rc;
}

/* ---- sorting, equal rows */

typedef struct { const XStyle *st; const XVal *v; uint32_t w, at, n; const QKey *k; const uint32_t *col; } QSort;
static int qs_cmp(const QSort *s, uint64_t a, uint64_t b) {
    for (uint32_t z = 0; z < s->n; z++) {
        uint32_t c = s->col ? s->col[z] : s->at + z;
        const XVal *x = s->v + a * s->w + c, *y = s->v + b * s->w + c;
        const QKey *k = &s->k[z];
        int r;
        if (k->nulls && (x->t == XV_NULL) != (y->t == XV_NULL)) return (x->t == XV_NULL) == (k->nulls == 1) ? -1 : 1;
        r = x_order(s->st, x, y);
        if (r) return k->desc ? -r : r;
    }
    return 0;
}
static void qs_sort(const QSort *s, uint64_t *i, uint64_t n) {        /* equal ones stay in their order */
    uint64_t *t = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8), *a = i, *b = t;
    for (uint64_t w = 1; w < n; w *= 2) {
        for (uint64_t lo = 0; lo < n; lo += 2 * w) { uint64_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, x = lo, y = mid, o = lo; while (x < mid && y < hi) b[o++] = qs_cmp(s, a[y], a[x]) < 0 ? a[y++] : a[x++]; while (x < mid) b[o++] = a[x++]; while (y < hi) b[o++] = a[y++]; }
        uint64_t *z = a; a = b; b = z;
    }
    if (a != i) memcpy(i, a, (size_t)n * 8);
    free(t);
}
/* the first k of n in order: a heap of k, the last of them on top. Equal ones stay in their order, because the row number decides */
static int qs_after(const QSort *s, uint64_t a, uint64_t b) { const int r = qs_cmp(s, a, b); return r ? r > 0 : a > b; }
static void qs_sink(const QSort *s, uint64_t *i, uint64_t k, uint64_t at) {
    for (const uint64_t x = i[at];;) {
        uint64_t c = 2 * at + 1;
        if (c < k && c + 1 < k && qs_after(s, i[c + 1], i[c])) c++;
        if (c >= k || !qs_after(s, i[c], x)) { i[at] = x; return; }
        i[at] = i[c]; at = c;
    }
}
static void qs_first(const QSort *s, uint64_t *i, uint64_t n, uint64_t k) {      /* i: the numbers 0 .. n */
    for (uint64_t q = k / 2; q-- > 0;) qs_sink(s, i, k, q);
    for (uint64_t q = k; q < n; q++) if (qs_after(s, i[0], i[q])) { i[0] = i[q]; qs_sink(s, i, k, 0); }
    for (uint64_t q = k; q-- > 1;) { const uint64_t x = i[0]; i[0] = i[q]; i[q] = x; qs_sink(s, i, q, 0); }
}
static void qk_row(WJBuf *b, const XStyle *st, const XVal *v, uint32_t n) { b->n = 0; for (uint32_t k = 0; k < n; k++) qk_put(b, st, &v[k], 0); }
static void qx_new_at(const XStyle *st, W5Map *m, WJBuf *b, QRows *o, uint32_t at, uint32_t n) {      /* the rows that m does not have yet, by n columns from at on; then it has them */
    uint64_t to = 0;
    for (uint64_t q = 0; q < o->n; q++) { int add; qk_row(b, st, o->v + q * o->w + at, n); (void)w5map_put(m, b->p, b->n, &add); if (add) { if (to != q) memmove(o->v + to * o->w, o->v + q * o->w, o->w * sizeof *o->v); to++; } }
    o->n = to;
}
static void qx_new(const XStyle *st, W5Map *m, WJBuf *b, QRows *o, uint32_t n) { qx_new_at(st, m, b, o, 0, n); }
static void qx_unique(const XStyle *st, QRows *o, uint32_t at, uint32_t n) {      /* the first row of those that are the same in n columns from at on */
    W5Map m; w5map_init(&m);
    WJBuf b = {0};
    qx_new_at(st, &m, &b, o, at, n);
    w5map_free(&m); free(b.p);
}

/* ---- aggregates */

typedef struct { uint64_t n; XVal acc; __int128 whole; double mean, m2; int float_too, big; W5Map *seen; QRows items; WJBuf text; } QAcc;
static int qa_put(QRun *r, XCtx *c, const QAgg *g, QAcc *a, const XVal *v, const XVal *sep) {
    int cmp; XVal x;
    switch (g->kind) {
    case QA_COUNT: a->n++; return VU_OK;
    case QA_MIN: case QA_MAX: if (!a->n++) { a->acc = *v; return VU_OK; } if (x_cmp(c, v, &a->acc, &cmp)) return c->code; if (g->kind == QA_MIN ? cmp < 0 : cmp > 0) a->acc = *v; return VU_OK;
    case QA_ALL: case QA_ANY: if (x_cast(c, v, XV_BOOL, 0, &x)) return c->code; if (!a->n++) a->acc = x; else if (g->kind == QA_ALL) a->acc.v.i &= x.v.i; else a->acc.v.i |= x.v.i; return VU_OK;
    case QA_LIST: if (x_text(c, v, &x)) return c->code; if (a->n++ && sep->t != XV_NULL) { XVal s; if (x_text(c, sep, &s)) return c->code; wjb_put(&a->text, s.v.p, s.n); } wjb_put(&a->text, x.v.p, x.n); break;
    case QA_JSON: if (v->t == XV_NULL) x = xv_bytes(XV_JSON, "null", 4); else if (v->t == XV_TEXT) { WJBuf b = {0}; wj_quote(v->v.p, v->n, 0, &b); if (xv_buf(c, XV_JSON, &b, &x)) return c->code; } else if (x_cast(c, v, XV_JSON, 0, &x)) return c->code; wjb_put(&a->text, a->n++ ? "," : "[", 1); wjb_put(&a->text, x.v.p, x.n); break;
    default:
        if (xv_num(c, v, &x)) return c->code;
        a->n++;
        if (g->kind == QA_SUM || g->kind == QA_AVG) {
            if (x.t == XV_FLOAT) { a->float_too = 1; a->mean += x.v.f; }
            else if (x.t == XV_INT) { if (__builtin_add_overflow(a->whole, (__int128)x.v.i, &a->whole)) a->big = 1; }
            else { XVal s; if (a->acc.t == XV_NULL) a->acc = xv_dec(0, 0); if (x_math(c, XO_ADD, &a->acc, &x, &s)) return c->code; a->acc = s; }
        } else { double f = xv_f(&x), d = f - a->mean; a->mean += d / (double)a->n; a->m2 += d * (f - a->mean); }
        return VU_OK;
    }
    return r->mem->max && a->text.n > r->mem->max ? QR_BIG() : VU_OK;
}
static int qa_end(QRun *r, XCtx *c, const QAgg *g, QAcc *a, XVal *o) {
    XVal s, w, n = xv_int((int64_t)a->n);
    *o = xv_null();
    if (g->kind == QA_COUNT) { *o = n; return VU_OK; }
    if (!a->n) return VU_OK;
    switch (g->kind) {
    case QA_MIN: case QA_MAX: *o = a->acc; return VU_OK;
    case QA_ALL: case QA_ANY: *o = r->kind == VDB_POSTGRES ? a->acc : xv_int(a->acc.v.i); return VU_OK;
    case QA_JSON: wjb_put(&a->text, "]", 1); return xv_buf(c, XV_JSON, &a->text, o) ? c->code : VU_OK;
    case QA_LIST: return xv_buf(c, XV_TEXT, &a->text, o) ? c->code : VU_OK;
    case QA_SUM: case QA_AVG:
        if (a->big) return QR_NO(VU_E_DATA, "the sum has too many digits");
        w = a->whole >= INT64_MIN && a->whole <= INT64_MAX ? xv_int((int64_t)a->whole) : xv_dec(a->whole, 0);
        if (a->acc.t == XV_NULL) s = w; else if (x_math(c, XO_ADD, &a->acc, &w, &s)) return c->code;
        if (a->float_too) s = xv_float(a->mean + xv_f(&s));
        if (g->kind == QA_SUM) { if (r->kind == VDB_SQLITE && s.t == XV_DEC) return QR_NO(VU_E_DATA, "integer overflow"); *o = s; return VU_OK; }
        if (r->kind == VDB_SQLITE) s = xv_float(xv_f(&s)); else if (s.t == XV_INT) s = xv_dec(s.v.i, 0);
        return x_math(c, XO_DIV, &s, &n, o) ? c->code : VU_OK;
    default: {
        int pop = g->kind == QA_DEVP || g->kind == QA_VARP;
        if (!pop && a->n < 2) return VU_OK;
        double v = a->m2 / (double)(pop ? a->n : a->n - 1);
        *o = xv_float(g->kind == QA_DEV || g->kind == QA_DEVP ? sqrt(v) : v);
        return VU_OK;
    }
    }
}
static int qa_one(QRun *r, XCtx *c, const QAgg *g, QAcc *a, const XVal *v, const XVal *sep) {      /* DISTINCT: each value once */
    if (g->arg && v->t == XV_NULL && g->kind != QA_JSON) return VU_OK;
    if (g->distinct) {
        int add; WJBuf b = {0};
        if (!a->seen) { a->seen = (W5Map *)edit_xcalloc(sizeof *a->seen); w5map_init(a->seen); }
        qk_put(&b, r->st, v, 0); (void)w5map_put(a->seen, b.p, b.n, &add); free(b.p);
        if (!add) return VU_OK;
    }
    return qa_put(r, c, g, a, v, sep);
}
static int qa_row(QRun *r, XCtx *c, XMem *m, const QAgg *g, QAcc *a) {
    XVal v = xv_int(1), sep = xv_null(); int ok;
    if (g->filter && (ok = x_true(c, g->filter)) != 1) return ok < 0 ? c->code : VU_OK;
    if ((g->arg && x_eval(c, g->arg, &v)) || (g->sep && x_eval(c, g->sep, &sep))) return c->code;
    if (!g->norder) return qa_one(r, c, g, a, &v, &sep);
    a->items.w = g->norder + 2;                                       /* its own order: collected first */
    int rc = qr_room(r, m, &a->items);
    if (rc) return rc;
    XVal *o = a->items.v + a->items.n++ * a->items.w;
    o[0] = v; o[1] = sep;
    for (uint32_t k = 0; k < g->norder; k++) if (x_eval(c, g->order[k].e, &o[k + 2])) return c->code;
    return VU_OK;
}
static int qx_groups(QRun *r, const QPlan *p, QFrame *f, XVal *row, XMem *m, const QTup *t, uint64_t **first, XVal **slot, uint64_t *ngroups) {
    W5Map map; w5map_init(&map);
    XMem tmp = {0}; tmp.max = r->mem->max;
    XCtx c = qx_ctx(r, f, m);                                         /* values that stay in the groups live as long as the query */
    QAcc *acc = NULL; uint64_t n = 0, cap = 0, *one = NULL; WJBuf key = {0};
    int rc = VU_OK;
    int plain = !p->ngroup && t->n;                                   /* count(*) alone: the number is known */
    for (uint32_t k = 0; k < p->nagg; k++) { const QAgg *g = p->agg[k]; plain &= g->kind == QA_COUNT && !g->arg && !g->filter && !g->sep && !g->norder && !g->distinct; }
    if (plain) {
        n = 1; one = (uint64_t *)conv_xrealloc(NULL, 8); *one = 0;
        acc = (QAcc *)edit_xcalloc(((size_t)p->nagg + 1) * sizeof *acc);
        for (uint32_t k = 0; k < p->nagg; k++) acc[k].n = t->n;
    }
    for (uint64_t q = 0; q < t->n + (!p->ngroup && !t->n) && !rc && !plain; q++) {
        int add = !n; uint64_t g = 0;
        if (!(q & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, t->n && p->nit ? qt_at(t, q) : NULL, p->nit, row);
        key.n = 0;
        for (uint32_t k = 0; k < p->ngroup && !rc; k++) { XVal v; c.mem = &tmp; if (x_eval(&c, p->group[k], &v)) rc = c.code; else qk_put(&key, r->st, &v, 0); c.mem = m; }
        if (rc) break;
        if (p->ngroup) g = w5map_put(&map, key.p, key.n, &add);
        xm_clear(&tmp);
        if (add) {
            if (n == cap) { cap = cap ? 2 * cap : 16; one = (uint64_t *)conv_xrealloc(one, (size_t)cap * 8); acc = (QAcc *)conv_xrealloc(acc, (size_t)cap * (p->nagg + 1) * sizeof *acc); }
            memset(acc + n * (p->nagg + 1), 0, (p->nagg + 1) * sizeof *acc);
            one[n++] = t->n ? q : UINT64_MAX;
        }
        for (uint32_t k = 0; k < p->nagg && !rc && t->n; k++) rc = qa_row(r, &c, m, p->agg[k], &acc[g * (p->nagg + 1) + k]);
    }
    *first = (uint64_t *)xm_get(m, n * 8 + 8); *slot = (XVal *)xm_get(m, n * (p->nagg + 1) * sizeof **slot + 16);
    if (!rc && (!*first || !*slot)) rc = QR_BIG();
    for (uint64_t g = 0; g < n; g++) {
        if (!rc) (*first)[g] = one[g];
        for (uint32_t k = 0; k < p->nagg; k++) {
            QAcc *a = &acc[g * (p->nagg + 1) + k]; const QAgg *w = p->agg[k];
            if (!rc && w->norder && a->items.n) {
                uint64_t *i = (uint64_t *)edit_xmalloc((size_t)a->items.n * 8);
                for (uint64_t z = 0; z < a->items.n; z++) i[z] = z;
                QSort s = {r->st, a->items.v, a->items.w, 2, w->norder, w->order, NULL};
                qs_sort(&s, i, a->items.n);
                for (uint64_t z = 0; z < a->items.n && !rc; z++) { const XVal *v = a->items.v + i[z] * a->items.w; rc = qa_one(r, &c, w, a, v, v + 1); }
                free(i);
            }
            if (!rc) rc = qa_end(r, &c, w, a, &(*slot)[g * p->nagg + k]);
            if (a->seen) { w5map_free(a->seen); free(a->seen); }
            free(a->text.p);
        }
    }
    *ngroups = n;
    free(acc); free(one); free(key.p); w5map_free(&map); xm_free(&tmp);
    return rc;
}

/* Aggregates over all rows of one table, each of them of a column of plain numbers: taken from the columns as they are, without a value for every cell. 0: not such a query */
static int qa_direct(QRun *r, const QPlan *p, QFrame *f, XMem *m, uint64_t **first, XVal **slot, uint64_t *n, int *done) {
    *done = 0;
    if (p->nit != 1 || p->ngroup || p->nc || !p->nagg || !p->inner || p->nwin) return VU_OK;
    const QItem *t = &p->it[0];
    if (t->sub || t->env || t->cached || t->number) return VU_OK;
    for (uint32_t k = 0; k < p->nagg; k++) {
        const QAgg *g = p->agg[k];
        if (g->kind > QA_MAX || g->filter || g->sep || g->norder || g->distinct) return VU_OK;
        if (g->arg ? g->arg->op != XO_COL || g->arg->at < t->base || g->arg->at >= t->base + t->w || t->dec[g->arg->at - t->base] : g->kind != QA_COUNT) return VU_OK;
    }
    QAcc *acc = (QAcc *)edit_xcalloc(((size_t)p->nagg + 1) * sizeof *acc);
    int rc = VU_OK, fits = 1;
    for (uint32_t q = 0; q < t->npart && !rc && fits; q++) {
        W5Many *s;
        if ((rc = qx_open(r, t, q, &s))) break;
        if (!s) continue;
        const uint64_t rows = w5set_rows(s);
        for (uint32_t k = 0; k < p->nagg && !rc && fits; k++) {
            const QAgg *g = p->agg[k]; QAcc *a = &acc[k];
            if (!g->arg) { a->n += rows; continue; }
            const char *name = (t->from ? t->from : t->col)[g->arg->at - t->base];
            const int64_t x = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name));
            if (x < 0) { fits = 0; break; }
            W5Val none;
            if (w5set_values(s, (uint32_t)x, 0, 0, &none, r->err, r->errlen)) { rc = vu_classify(0, r->err); break; }
            fits = none.kind == W5V_NUMBERS;
            w5v_free(&none);
            for (uint64_t at = 0; at < rows && !rc && fits; at += 1u << 20) {
                const uint64_t now = rows - at < 1u << 20 ? rows - at : 1u << 20;
                W5Val v;
                if ((rc = qr_stop(r))) break;
                if (w5set_values(s, (uint32_t)x, at, now, &v, r->err, r->errlen)) { rc = vu_classify(0, r->err); break; }
                if (v.kind != W5V_NUMBERS || v.k == 'b' || v.dtype == 0x30 || (v.k == 'u' && v.w == 8) || (v.k == 'f' && v.w < 4)) fits = 0;
                else if (v.k != 'f') {
                    const W5A col = w5a(v.data, v.rows, v.w, v.k);
                    if (!v.valid) {
                        if (g->kind == QA_MIN || g->kind == QA_MAX) {
                            uint64_t lo = 0, hi = 0;
                            vk()->minmax(v.data, now, v.w, v.k == 'i', &lo, &hi);
                            const int64_t w = (int64_t)(g->kind == QA_MIN ? lo : hi);
                            if (!a->n || (g->kind == QA_MIN ? w < a->acc.v.i : w > a->acc.v.i)) a->acc = xv_int(w);
                        } else if (g->kind != QA_COUNT) for (uint64_t z = 0; z < now; z++) a->whole += w5a_i(col, z);
                        a->n += now;
                    } else for (uint64_t z = 0; z < now; z++) {
                        if (!v.valid[z]) continue;
                        const int64_t w = w5a_i(col, z);
                        if (g->kind == QA_MIN || g->kind == QA_MAX) { if (!a->n || (g->kind == QA_MIN ? w < a->acc.v.i : w > a->acc.v.i)) a->acc = xv_int(w); } else if (g->kind != QA_COUNT) a->whole += w;
                        a->n++;
                    }
                } else {
                    const W5A col = w5a(v.data, v.rows, v.w, v.k);
                    for (uint64_t z = 0; z < now; z++) {               /* one after the other: a sum of floats depends on the order */
                        if (v.valid && !v.valid[z]) continue;
                        const XVal w = xv_float(w5a_f(col, z));
                        if (g->kind == QA_MIN || g->kind == QA_MAX) { if (!a->n) a->acc = w; else { const int cmp = xc_num(&w, &a->acc); if (g->kind == QA_MIN ? cmp < 0 : cmp > 0) a->acc = w; } }
                        else if (g->kind != QA_COUNT) { a->float_too = 1; a->mean += w.v.f; }
                        a->n++;
                    }
                }
                w5v_free(&v);
            }
        }
        w5set_close(s);
    }
    if (!rc && fits) {
        XCtx c = qx_ctx(r, f, m);
        *first = (uint64_t *)xm_get(m, 8); *slot = (XVal *)xm_get(m, ((uint64_t)p->nagg + 1) * sizeof **slot);
        if (!*first || !*slot) rc = QR_BIG(); else **first = UINT64_MAX;
        for (uint32_t k = 0; k < p->nagg && !rc; k++) rc = qa_end(r, &c, p->agg[k], &acc[k], &(*slot)[k]);
        *n = 1; *done = 1;
    }
    free(acc);
    return rc;
}

/* ---- windows */

typedef struct { QRun *r; XCtx *c; const QWin *w; const QRows *b; const uint64_t *i; const QSort *peer; uint64_t lo, hi, nl, nh; const uint64_t *ps, *pe; } QWork;      /* a partition is lo..hi of i; ps, pe: where the peers of a row begin and end; nl..nh: the rows whose key is not null */
static const XVal *qw_at(const QWork *z, uint64_t k, uint32_t c) { return z->b->v + z->i[k] * z->b->w + c; }
static int qw_bound(const QWork *z, uint64_t k, int kind, uint32_t col, int end, uint64_t *out) {      /* the first row of the frame, or the first one after it */
    const QWin *w = z->w; QRun *r = z->r; XCtx *c = z->c; XVal n; uint64_t d = 0;
    if (!kind) { *out = z->lo; return VU_OK; }
    if (kind == 4) { *out = z->hi; return VU_OK; }
    if (kind == 2) { *out = w->mode == 1 ? k + (uint64_t)end : end ? z->pe[k] : z->ps[k]; return VU_OK; }
    const XVal *v = qw_at(z, k, col);
    if (v->t == XV_NULL) return QR_NO(VU_E_DATA, "the distance of a frame cannot be null");
    if (xv_num(c, v, &n)) return c->code;
    if (xv_f(&n) < 0) return QR_NO(VU_E_DATA, "the distance of a frame cannot be negative");
    if (w->mode) { XVal t; if (x_cast(c, &n, XV_INT, 0, &t)) return c->code; d = (uint64_t)t.v.i; }
    if (w->mode == 1) {
        if (kind == 1) *out = d > k - z->lo ? z->lo : k - d + (uint64_t)end; else *out = d >= z->hi - k ? z->hi : k + d + (uint64_t)end;
        if (*out > z->hi) *out = z->hi;
        return VU_OK;
    }
    if (w->mode == 2) {
        uint64_t at = z->ps[k];
        if (kind == 1) { while (d && at > z->lo) { at = z->ps[at - 1]; d--; } *out = d ? z->lo : end ? z->pe[at] : at; return VU_OK; }
        while (d && at < z->hi) { at = z->pe[at]; d--; }
        *out = at >= z->hi ? z->hi : end ? z->pe[at] : at;
        return VU_OK;
    }
    const XVal *key = qw_at(z, k, w->npart); XVal lim; int cmp;
    if (key->t == XV_NULL) { *out = end ? z->pe[k] : z->ps[k]; return VU_OK; }
    if (!xv_isnum(key)) return QR_NO(VU_E_UNSUPPORTED, "RANGE with a distance needs a number in ORDER BY");
    int desc = w->ord[0].desc;
    if (x_math(c, (kind == 1) != desc ? XO_SUB : XO_ADD, key, &n, &lim)) return c->code;
    uint64_t a = z->nl, b = z->nh;
    while (a < b) { uint64_t m = a + (b - a) / 2; if (x_cmp(c, qw_at(z, m, w->npart), &lim, &cmp)) return c->code; if (desc) cmp = -cmp; if (end ? cmp <= 0 : cmp < 0) a = m + 1; else b = m; }
    *out = a;
    return VU_OK;
}
static int qw_part(const QWork *z, uint32_t at, uint32_t nwin, uint32_t which, XVal *val) {      /* the answers for one partition */
    const QWin *w = z->w; QRun *r = z->r; XCtx *c = z->c;
    uint64_t dense = 0, ca = 0, cb = 0, have = 0, cnt = z->hi - z->lo; QAcc acc; XVal last = xv_null(); int rc = VU_OK;
    uint32_t bound = at + (w->fn ? w->n : 3);
    memset(&acc, 0, sizeof acc);
    /* MIN and MAX of a frame that moves on: the rows that can still win, best first; the first of equal ones stays, as in a plain pass */
    int best = !w->fn && (w->g->kind == QA_MIN || w->g->kind == QA_MAX) && (w->lo == 1 || w->lo == 2 || w->lo == 3) && cnt > 1, slides = !w->fn && !w->g->distinct && (w->g->kind == QA_COUNT || w->g->kind == QA_SUM || w->g->kind == QA_AVG);
    uint64_t *win = NULL, wa = 0, wn = 0, wt = z->lo;
    if (best) { const XVal *one = NULL; for (uint64_t k = z->lo; k < z->hi && best; k++) { const XVal *v = qw_at(z, k, at); if (v->t == XV_NULL || !v[2].v.i) continue; if (!one) one = v; best = x_class(v) == x_class(one) && !(v->t == XV_FLOAT && one->t == XV_DEC) && !(v->t == XV_DEC && one->t == XV_FLOAT); } }
    if (best) win = (uint64_t *)edit_xmalloc((size_t)cnt * 8);
    for (uint64_t k = z->lo; k < z->hi && !rc; k++) {
        XVal *o = &val[z->i[k] * nwin + which]; uint64_t a = z->lo, b = z->hi, pos = k - z->lo;
        *o = xv_null();
        if (!(k & 1023) && (rc = qr_stop(r))) break;
        if (z->ps[k] == k) dense++;
        if (!w->fn || w->fn >= QW_FIRST) { if ((rc = qw_bound(z, k, w->lo, bound, 0, &a)) || (rc = qw_bound(z, k, w->hi, bound + 1, 1, &b))) break; }
        switch (w->fn) {
        case 0: {
            int again = w->g->kind == QA_LIST || w->g->kind == QA_JSON;
            if (b < a) b = a;
            if (have && a == ca && b == cb) { *o = last; continue; }
            if (win && (!have || (a >= ca && b >= cb))) {
                if (wt < a) { wt = a; wa = wn = 0; }
                for (; wt < b && !rc; wt++) {
                    const XVal *v = qw_at(z, wt, at); int cmp = 0;
                    if (v->t == XV_NULL || !v[2].v.i) continue;
                    while (wn > wa) { if (x_cmp(c, v, qw_at(z, win[wn - 1], at), &cmp)) { rc = c->code; break; } if (w->g->kind == QA_MIN ? cmp < 0 : cmp > 0) wn--; else break; }
                    win[wn++] = wt;
                }
                while (wa < wn && win[wa] < a) wa++;
                last = wa < wn ? *qw_at(z, win[wa], at) : xv_null();
                ca = a; cb = b; have = 1; *o = last;
                break;
            }
            if (win) { free(win); win = NULL; }                       /* a frame that goes back: the plain way from here on */
            if (slides && have && a > ca && a <= cb && b >= cb && acc.acc.t == XV_NULL && !acc.float_too && !acc.big) {      /* whole numbers: what falls out is taken off */
                int whole = 1;
                for (uint64_t y = ca; y < a && whole; y++) { const XVal *v = qw_at(z, y, at); whole = w->g->kind == QA_COUNT || v->t == XV_INT || v->t == XV_BOOL || v->t == XV_NULL || !v[2].v.i; }
                if (whole) { for (; ca < a; ca++) { const XVal *v = qw_at(z, ca, at); if (!v[2].v.i || (w->g->arg && v->t == XV_NULL)) continue; acc.n--; if (w->g->kind != QA_COUNT) acc.whole -= v->v.i; } }
            }
            if (!have || a != ca || b < cb || again) { free(acc.text.p); memset(&acc, 0, sizeof acc); ca = cb = a; }
            for (; cb < b && !rc; cb++) { const XVal *v = qw_at(z, cb, at); if (v[2].v.i) rc = qa_one(r, c, w->g, &acc, v, v + 1); }
            if (!rc) rc = qa_end(r, c, w->g, &acc, &last);
            *o = last; have = 1;
            break;
        }
        case QW_NO: *o = xv_int((int64_t)pos + 1); break;
        case QW_RANK: *o = xv_int((int64_t)(z->ps[k] - z->lo) + 1); break;
        case QW_DENSE: *o = xv_int((int64_t)dense); break;
        case QW_PCT: *o = xv_float(cnt > 1 ? (double)(z->ps[k] - z->lo) / (double)(cnt - 1) : 0); break;
        case QW_CUME: *o = xv_float((double)(z->pe[k] - z->lo) / (double)cnt); break;
        case QW_NTILE: case QW_LAG: case QW_LEAD: case QW_NTH: {
            uint32_t q = w->fn == QW_NTILE ? 0 : 1; XVal t = xv_int(1);
            if (w->n > q) { const XVal *v = qw_at(z, k, at + q); if (v->t == XV_NULL) break; if (x_cast(c, v, XV_INT, 0, &t)) { rc = c->code; break; } }
            int64_t n = t.v.i;
            if (w->fn == QW_LAG || w->fn == QW_LEAD) {
                __int128 to = (__int128)k + (w->fn == QW_LAG ? -(__int128)n : (__int128)n);
                if (to >= (__int128)z->lo && to < (__int128)z->hi) *o = *qw_at(z, (uint64_t)to, at); else if (w->n > 2) *o = *qw_at(z, k, at + 2);
                break;
            }
            if (n < 1) { rc = QR_NO(VU_E_DATA, "%s() needs a number above 0", w->name); break; }
            if (w->fn == QW_NTH) { if (b > a && (uint64_t)n <= b - a) *o = *qw_at(z, a + (uint64_t)n - 1, at); break; }
            uint64_t size = cnt / (uint64_t)n, more = cnt % (uint64_t)n, big = more * (size + 1);
            *o = xv_int((int64_t)(pos < big ? pos / (size + 1) : more + (pos - big) / size) + 1);
            break;
        }
        default: if (b > a) *o = *qw_at(z, w->fn == QW_FIRST ? a : b - 1, at);
        }
    }
    free(win);
    free(acc.text.p);
    return rc;
}
/* the windows see the rows that HAVING leaves over. idx: which these are; val: the values of the windows, row by row */
static int qx_windows(QRun *r, const QPlan *p, QFrame *f, XVal *row, XMem *m, const QTup *t, const uint64_t *first, const XVal *slot, uint64_t n, uint64_t **idx, XVal **val, uint64_t *left) {
    uint32_t nw = p->nwin; int rc = VU_OK; uint64_t have = 0;
    QRows *b = (QRows *)edit_xcalloc((size_t)nw * sizeof *b);
    *idx = (uint64_t *)xm_get(m, n * 8 + 8);
    if (!*idx) rc = QR_BIG();
    for (uint32_t w = 0; w < nw; w++) b[w].w = p->win[w]->npart + p->win[w]->nord + (p->win[w]->fn ? p->win[w]->n : 3) + 2;
    XCtx c = qx_ctx(r, f, m);
    for (uint64_t k = 0; k < n && !rc; k++) {
        uint64_t at = p->grouped ? first[k] : k;
        if (!(k & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, at == UINT64_MAX || !p->nit ? NULL : qt_at(t, at), p->nit, row);
        f->slot = p->grouped ? slot + k * p->nagg : NULL;
        c = qx_ctx(r, f, m);
        if (p->q->having) { int ok = x_true(&c, p->q->having); if (ok < 0) rc = c.code; if (ok != 1) continue; }
        (*idx)[have++] = k;
        for (uint32_t w = 0; w < nw && !rc; w++) {
            const QWin *x = p->win[w];
            if ((rc = qr_room(r, m, &b[w]))) break;
            XVal *o = b[w].v + b[w].n++ * b[w].w; int bad = 0;
            for (uint32_t z = 0; z < x->npart && !bad; z++) bad = x_eval(&c, x->part[z], o++);
            for (uint32_t z = 0; z < x->nord && !bad; z++) bad = x_eval(&c, x->ord[z].e, o++);
            for (uint32_t z = 0; z < x->n && !bad; z++) bad = x_eval(&c, x->a[z], o++);
            if (!x->fn && !bad) {
                int ok = x->g->filter ? x_true(&c, x->g->filter) : 1;
                o[0] = xv_int(1); o[1] = xv_null(); o[2] = xv_int(ok == 1);
                bad = ok < 0 || (x->g->arg && x_eval(&c, x->g->arg, &o[0])) || (x->g->sep && x_eval(&c, x->g->sep, &o[1]));
                o += 3;
            }
            o[0] = o[1] = xv_null();
            if (!bad) bad = (x->lon && x_eval(&c, x->lon, &o[0])) || (x->hin && x_eval(&c, x->hin, &o[1]));
            if (bad) rc = c.code;
        }
    }
    if (!rc && !(*val = (XVal *)xm_get(m, (have * nw + 1) * sizeof **val))) rc = QR_BIG();
    uint64_t *i = (uint64_t *)edit_xmalloc((size_t)have * 24 + 24), *ps = i + have + 1, *pe = ps + have + 1;
    for (uint32_t w = 0; w < nw && !rc; w++) {
        const QWin *x = p->win[w]; uint32_t nk = x->npart + x->nord;
        QKey *k = (QKey *)edit_xcalloc(((size_t)nk + 1) * sizeof *k);
        if (x->nord) memcpy(k + x->npart, x->ord, x->nord * sizeof *k);
        QSort all = {r->st, b[w].v, b[w].w, 0, nk, k, NULL}, part = {r->st, b[w].v, b[w].w, 0, x->npart, k, NULL}, peer = {r->st, b[w].v, b[w].w, x->npart, x->nord, k + x->npart, NULL};
        for (uint64_t q = 0; q < have; q++) i[q] = q;
        qs_sort(&all, i, have);
        for (uint64_t lo = 0, hi; lo < have && !rc; lo = hi) {
            for (hi = lo + 1; hi < have && !qs_cmp(&part, i[lo], i[hi]); hi++) {}
            for (uint64_t a = lo, e; a < hi; a = e) { for (e = a + 1; e < hi && !qs_cmp(&peer, i[a], i[e]); e++) {} for (uint64_t q = a; q < e; q++) { ps[q] = a; pe[q] = e; } }
            QWork z = {r, &c, x, &b[w], i, &peer, lo, hi, lo, hi, ps, pe};
            if (x->nord) { while (z.nl < hi && qw_at(&z, z.nl, x->npart)->t == XV_NULL) z.nl++; while (z.nh > z.nl && qw_at(&z, z.nh - 1, x->npart)->t == XV_NULL) z.nh--; }
            rc = qw_part(&z, nk, nw, w, *val);
        }
        free(k);
    }
    free(i); free(b);
    *left = have;
    return rc;
}

/* ---- the whole query */

static int qx_limits(QRun *r, const QSel *q, QFrame *f, XMem *m, uint64_t *skip, uint64_t *most) {
    *skip = 0; *most = UINT64_MAX;
    for (int k = 0; k < 2; k++) {
        const XE *e = k ? q->limit : q->offset; XVal v, i;
        if (!e) continue;
        XCtx c = qx_ctx(r, f, m);
        if (x_eval(&c, e, &v) || x_cast(&c, &v, XV_INT, 0, &i)) return c.code;
        if (i.t == XV_NULL) continue;
        if (i.v.i < 0) { if (r->kind == VDB_SQLITE) continue; return QR_NO(VU_E_DATA, "LIMIT and OFFSET cannot be negative"); }
        if (k) *most = (uint64_t)i.v.i; else *skip = (uint64_t)i.v.i;
    }
    return VU_OK;
}
static int qx_finish(QRun *r, const QPlan *p, const QSort *s, uint64_t skip, uint64_t most, XMem *m, const QRows *in, QRows *out) {      /* sorted and cut, only the result columns */
    uint64_t *i = (uint64_t *)edit_xmalloc((size_t)in->n * 8 + 8), n = in->n > skip ? in->n - skip : 0;
    if (n > most) n = most;
    for (uint64_t k = 0; k < in->n; k++) i[k] = k;
    if (s && s->n && n) { if (skip + n < in->n / 4) qs_first(s, i, in->n, skip + n); else qs_sort(s, i, in->n); }
    memset(out, 0, sizeof *out); out->w = p->nout;
    out->v = (XVal *)xm_get(m, (n * p->nout + 1) * sizeof *out->v);
    for (uint64_t k = 0; k < n && out->v; k++) memcpy(out->v + k * p->nout, in->v + i[skip + k] * in->w, p->nout * sizeof *out->v);
    out->n = out->cap = n;
    free(i);
    return out->v ? VU_OK : QR_BIG();
}
static int qx_append(QRun *r, XMem *m, QRows *o, const QRows *a) { int rc = VU_OK; for (uint64_t q = 0; q < a->n && !rc; q++) if (!(rc = qr_room(r, m, o))) memcpy(o->v + o->n++ * o->w, a->v + q * a->w, a->w * sizeof *a->v); return rc; }
static int qx_recurse(QRun *r, const QPlan *p, QFrame *up, XMem *m, QRows *out) {
    QSel *q = p->q; QEnv *e = p->env; QRows now;
    int rc = qx_run(r, q->left, up, m, &now), dep = q->dep;
    if (rc) return rc;
    memset(out, 0, sizeof *out); out->w = p->nout;
    W5Map had; WJBuf key = {0}; w5map_init(&had);                     /* UNION: every row so far, from round to round */
    if (!q->all) qx_new(r->st, &had, &key, &now, p->nout);
    rc = qx_append(r, m, out, &now);
    for (uint32_t turn = 0; now.n && !rc; turn++) {
        if (turn > 100000) { rc = QR_NO(VU_E_LIMIT, "WITH RECURSIVE '%s' did not end after 100000 rounds", e->name); break; }
        e->rows = now; e->done = 1; q->dep = 1;                       /* q->dep: nobody keeps the rows of this round */
        QPlan *b = (QPlan *)q->right->plan;
        for (uint32_t k = 0; k < b->nit; k++) if (b->it[k].env == e) b->it[k].cached = 0;
        if ((rc = qx_run(r, q->right, up, m, &now))) break;
        if (!q->all) qx_new(r->st, &had, &key, &now, p->nout);        /* only rows that are new go into the next round */
        if ((rc = qx_append(r, m, out, &now))) break;
    }
    w5map_free(&had); free(key.p);
    q->dep = dep; e->done = 0;
    return rc;
}
static int qx_set(QRun *r, const QPlan *p, QFrame *up, XMem *m, QRows *o) {
    const QSel *q = p->q; QRows a, b;
    int rc = qx_run(r, q->left, up, m, &a);
    if (rc || (rc = qx_run(r, q->right, up, m, &b))) return rc;
    memset(o, 0, sizeof *o); o->w = p->nout;
    if (q->set == QU_UNION) { if ((rc = qx_append(r, m, o, &a)) || (rc = qx_append(r, m, o, &b))) return rc; if (!q->all) qx_unique(r->st, o, 0, p->nout); return VU_OK; }
    W5Map map; w5map_init(&map);
    WJBuf key = {0}; uint64_t *count = (uint64_t *)edit_xcalloc((size_t)b.n * 8 + 8);
    for (uint64_t k = 0; k < b.n; k++) { int add; qk_row(&key, r->st, b.v + k * b.w, p->nout); count[w5map_put(&map, key.p, key.n, &add)]++; }
    if (!q->all) qx_unique(r->st, &a, 0, p->nout);
    for (uint64_t k = 0; k < a.n && !rc; k++) {
        qk_row(&key, r->st, a.v + k * a.w, p->nout);
        int64_t h = w5map_get(&map, key.p, key.n); int in = h >= 0 && count[h];
        if (in && q->all) count[h]--;
        if (in == (q->set == QU_INTERSECT) && !(rc = qr_room(r, m, o))) memcpy(o->v + o->n++ * o->w, a.v + k * a.w, a.w * sizeof *a.v);
    }
    w5map_free(&map); free(key.p); free(count);
    return rc;
}
static int qx_run(QRun *r, QSel *q, QFrame *up, XMem *m, QRows *out) {
    const QPlan *p = (const QPlan *)q->plan;
    uint64_t skip, most;
    int rc;
    QFrame f = {p, NULL, NULL, up};
    if (r->deep >= 200) return QR_NO(VU_E_LIMIT, "the command is nested too deep");
    if ((rc = qx_limits(r, q, &f, m, &skip, &most))) return rc;
    if (q->first && most > 1) most = 1;
    r->deep++;
    if (q->set || q->nrows) {
        QRows all; memset(&all, 0, sizeof all); all.w = p->nout;
        if (q->set) rc = p->env && p->env->rec && p->env->q == q ? qx_recurse(r, p, up, m, &all) : qx_set(r, p, up, m, &all);
        else for (uint32_t k = 0; k < q->nrows && !rc; k++) { XCtx c = qx_ctx(r, &f, m); if ((rc = qr_room(r, m, &all))) break; for (uint32_t z = 0; z < q->width && !rc; z++) if (x_eval(&c, q->rows[k][z], &all.v[all.n * all.w + z])) rc = c.code; all.n++; }
        QSort s = {r->st, all.v, all.w, 0, p->norder, p->order, p->order_at};
        if (!rc) rc = qx_finish(r, p, &s, skip, most, m, &all, out);
        r->deep--;
        return rc;
    }
    XVal *row = (XVal *)xm_get(m, ((uint64_t)p->ncol + p->nwin + 1) * sizeof *row), *slot = NULL, *wv = NULL;
    uint64_t *first = NULL, *idx = NULL, ng = 0; QTup t; QRows o;
    if (!row) { r->deep--; return QR_BIG(); }
    memset(row, 0, ((size_t)p->ncol + p->nwin + 1) * sizeof *row); memset(&o, 0, sizeof o);
    f.row = row;
    if (p->nit == 1 && !p->it[0].sub && !p->it[0].env && !p->it[0].cached) {      /* a table alone: how many of its rows can matter */
        QItem *one = &p->it[0]; XVal lim; int late = 0;
        for (uint32_t z = 0; z < p->nc; z++) late |= p->c[z].late;
        const int fixed = !q->limit || qx_value(r, q->limit, &lim), from = !q->offset || qx_value(r, q->offset, &lim);
        one->most = !late && fixed && from && !one->number && !p->grouped && !p->nwin && !p->norder && !q->distinct && !q->non && !q->having && most < UINT64_MAX - skip && skip + most ? skip + most : 0;
    }
    int direct = 0;
    memset(&t, 0, sizeof t);
    if (p->grouped) rc = qa_direct(r, p, &f, m, &first, &slot, &ng, &direct);
    if (!rc && !direct) rc = qx_from(r, p, &f, row, m, &t);
    if (!rc && p->grouped && !direct) rc = qx_groups(r, p, &f, row, m, &t, &first, &slot, &ng);
    o.w = p->nout + p->norder + q->non;
    uint64_t n = p->grouped ? ng : t.n, enough = !p->norder && !q->distinct && most < UINT64_MAX - skip ? skip + most : UINT64_MAX;
    if (!rc && p->nwin) rc = qx_windows(r, p, &f, row, m, &t, first, slot, n, &idx, &wv, &n);
    uint64_t *top = NULL;
    if (!rc && p->norder && !q->distinct && !q->non && !q->having && !idx && most < UINT64_MAX - skip && skip + most < n / 4 && skip + most > 0) {      /* few of many rows: the keys first, the rest only for those that stay */
        QRows key; memset(&key, 0, sizeof key); key.w = p->norder;
        for (uint64_t k = 0; k < n && !rc; k++) {
            const uint64_t at = p->grouped ? first[k] : k;
            if (!(k & 1023) && (rc = qr_stop(r))) break;
            if ((rc = qr_room(r, m, &key))) break;
            qt_fill(p, at == UINT64_MAX || !p->nit ? NULL : qt_at(&t, at), p->nit, row);
            f.slot = p->grouped ? slot + k * p->nagg : NULL;
            XCtx c = qx_ctx(r, &f, m); XVal *to = key.v + key.n++ * key.w;
            for (uint32_t z = 0; z < p->norder && !rc; z++) if (x_eval(&c, p->order[z].e, to++)) rc = c.code;
        }
        if (!rc && !(top = (uint64_t *)xm_get(m, n * 8))) rc = QR_BIG();
        if (!rc) {
            for (uint64_t k = 0; k < n; k++) top[k] = k;
            const QSort s = {r->st, key.v, key.w, 0, p->norder, p->order, NULL};
            qs_first(&s, top, n, skip + most);
            n = skip + most;
        }
    }
    for (uint64_t j = 0; j < n && !rc && o.n < enough; j++) {
        uint64_t k = top ? top[j] : idx ? idx[j] : j, at = p->grouped ? first[k] : k;
        if (!(j & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, at == UINT64_MAX || !p->nit ? NULL : qt_at(&t, at), p->nit, row);
        f.slot = p->grouped ? slot + k * p->nagg : NULL;
        if (idx) memcpy(row + p->ncol, wv + j * p->nwin, p->nwin * sizeof *row);
        XCtx c = qx_ctx(r, &f, m);
        if (q->having && !idx) { int ok = x_true(&c, q->having); if (ok < 0) { rc = c.code; break; } if (!ok) continue; }
        if ((rc = qr_room(r, m, &o))) break;
        XVal *to = o.v + o.n++ * o.w;
        for (uint32_t z = 0; z < p->nout && !rc; z++) if (x_eval(&c, p->out[z], to++)) rc = c.code;
        for (uint32_t z = 0; z < p->norder && !rc; z++) if (x_eval(&c, p->order[z].e, to++)) rc = c.code;
        for (uint32_t z = 0; z < q->non && !rc; z++) if (x_eval(&c, q->on[z], to++)) rc = c.code;
    }
    if (!rc && q->distinct && !q->non) qx_unique(r->st, &o, 0, p->nout);
    QSort s = {r->st, o.v, o.w, p->nout, p->norder, p->order, NULL};
    if (!rc && q->non) {                                              /* DISTINCT ON: the first of each group in this order */
        QRows b = o; uint64_t *i = (uint64_t *)edit_xmalloc((size_t)o.n * 8 + 8);
        for (uint64_t k = 0; k < o.n; k++) i[k] = k;
        qs_sort(&s, i, o.n);
        if (!(b.v = (XVal *)xm_get(m, (o.n * o.w + 1) * sizeof *b.v))) rc = QR_BIG();
        for (uint64_t k = 0; k < o.n && !rc; k++) memcpy(b.v + k * o.w, o.v + i[k] * o.w, o.w * sizeof *b.v);
        free(i);
        if (!rc) { qx_unique(r->st, &b, p->nout + p->norder, q->non); o = b; s.v = o.v; }
    }
    if (!rc) rc = qx_finish(r, p, &s, skip, most, m, &o, out);
    r->deep--;
    return rc;
}

/* a subquery inside an expression, or a column from outside. The answer of one that does not depend on the row is kept */
static int qx_call(XCtx *c, const XE *e, XVal *out) {
    QFrame *f = (QFrame *)c->own; QRun *r = (QRun *)c->run;
    if (((const QOuter *)e->own)->how == QS_OUTER) {
        const QOuter *o = (const QOuter *)e->own;
        for (int k = 0; k < o->up && f; k++) f = f->up;
        if (!f || !f->row) return x_no(c, VU_E_OTHER, "a column from outside without its row");
        *out = f->row[o->at];
        return 0;
    }
    QSub *s = (QSub *)e->own;
    XMem own = {0}; QRows now, *rows = &s->rows;
    int rc = VU_OK, dep = s->q->dep;
    own.max = r->mem->max;
    if (dep || !s->done) { rows = dep ? &now : &s->rows; if ((rc = qx_run(r, s->q, f, dep ? &own : r->mem, rows))) { xm_free(&own); c->code = rc; return -1; } s->done = !dep; }
    *out = xv_null();
    if (s->how == QS_EXISTS) *out = xv_bool(rows->n != 0);
    else if (s->how == QS_VALUE) {
        if (rows->n > 1 && r->kind != VDB_SQLITE) rc = x_no(c, VU_E_DATA, "a subquery that stands for a value gave %llu rows", VU_U(rows->n));
        else if (rows->n) { *out = rows->v[0]; if (dep && xv_long(out)) rc = xv_copy(c, out->t, rows->v[0].v.p, rows->v[0].n, out); }
    } else {
        XVal a; int all = s->how == QS_ALL, open = 0, end = 0, cmp;
        rc = x_eval(c, e->a[0], &a);
        if (!rc && !dep && rows->n >= XSET_LEAST) {                   /* the same rows for every row outside: looked up, not gone through */
            const int find = s->cmp == XO_EQ ? !all : s->cmp == XO_NE && all;
            if (!s->tried) { s->tried = 1; s->set = x_set_make(c, r->mem, rows->v, rows->w, rows->n); }
            if (a.t == XV_NULL) { xm_free(&own); *out = xv_null(); return 0; }
            if (s->set && x_set_fits(s->set, &a)) {
                const XSet *t = s->set;
                if (find) end = x_set_has(c, t, &a);
                else for (int k = 0; k < 2 && t->cls && !end; k++) {   /* the smallest and the largest decide for all others */
                    if (x_cmp(c, &a, k ? t->hi : t->lo, &cmp)) { rc = c->code; break; }
                    const int is = s->cmp == XO_EQ ? !cmp : s->cmp == XO_NE ? cmp != 0 : s->cmp == XO_LT ? cmp < 0 : s->cmp == XO_LE ? cmp <= 0 : s->cmp == XO_GT ? cmp > 0 : cmp >= 0;
                    end = all ? !is : is;
                }
                xm_free(&own);
                if (!rc) *out = end ? xv_bool(!all) : t->nulls ? xv_null() : xv_bool(all);
                return rc ? -1 : 0;
            }
        }
        for (uint64_t k = 0; k < rows->n && !rc && !end; k++) {
            const XVal *b = &rows->v[k * rows->w];
            if (a.t == XV_NULL || b->t == XV_NULL) { open = 1; continue; }
            if ((rc = x_cmp(c, &a, b, &cmp))) break;
            int is = s->cmp == XO_EQ ? !cmp : s->cmp == XO_NE ? cmp != 0 : s->cmp == XO_LT ? cmp < 0 : s->cmp == XO_LE ? cmp <= 0 : s->cmp == XO_GT ? cmp > 0 : cmp >= 0;
            end = all ? !is : is;
        }
        if (!rc) *out = end ? xv_bool(!all) : open ? xv_null() : xv_bool(all);
    }
    xm_free(&own);
    return rc ? -1 : 0;
}

/* ================================================================ 6. the calls */

struct VdbResult { XMem mem; QRows rows; const char **name; uint32_t ncol; const XStyle *st; VdbCell cell; XMem text; uint64_t changed; int64_t last_id; int rolled; char notice[400]; };
void vdb_result_free(VdbResult *s) { if (!s) return; xm_free(&s->mem); xm_free(&s->text); free(s); }
uint64_t vdb_result_rows(const VdbResult *s) { return s->rows.n; }
uint32_t vdb_result_cols(const VdbResult *s) { return s->ncol; }
const char *vdb_result_name(const VdbResult *s, uint32_t k) { return k < s->ncol ? s->name[k] : NULL; }
const VdbCell *vdb_result_cell(VdbResult *s, uint64_t row, uint32_t col) {
    if (row >= s->rows.n || col >= s->ncol) return NULL;
    const XVal *v = &s->rows.v[row * s->rows.w + col]; XVal t;
    XCtx c; memset(&c, 0, sizeof c);
    c.s = s->st; c.mem = &s->text;
    xm_clear(&s->text); memset(&s->cell, 0, sizeof s->cell);
    s->cell.type = v->t;                                              /* VDB_T_ and XV_ are the same numbers */
    if (v->t == XV_BOOL || v->t == XV_INT) s->cell.i = v->v.i;
    if (v->t == XV_FLOAT) s->cell.f = v->v.f;
    if (v->t == XV_BYTES) { s->cell.p = (const char *)v->v.p; s->cell.n = v->n; }
    else if (v->t != XV_NULL) { if (x_text(&c, v, &t)) return NULL; s->cell.p = (const char *)t.v.p; s->cell.n = t.n; }
    return &s->cell;
}
static void pk_u(WJBuf *o, uint64_t v, int w) { uint8_t b[8]; for (int k = 0; k < w; k++) b[k] = (uint8_t)(v >> (8 * k)); wjb_put(o, b, (uint64_t)w); }
static uint64_t pk_g(const uint8_t *p, int w) { uint64_t v = 0; for (int k = w; k-- > 0;) v = v << 8 | p[k]; return v; }
int vdb_pack_result(VdbResult *s, uint64_t from, uint64_t count, WJBuf *o, char *err, size_t errlen) {
    if (!s || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    uint64_t rows = s->rows.n; if (from > rows) from = rows; if (count > rows - from) count = rows - from;
    size_t nn = strlen(s->notice);
    pk_u(o, s->ncol, 4); pk_u(o, rows, 8); pk_u(o, s->changed, 8); pk_u(o, (uint64_t)s->last_id, 8); pk_u(o, nn, 4); wjb_put(o, s->notice, nn);
    for (uint32_t k = 0; k < s->ncol; k++) { size_t l = strlen(s->name[k]); pk_u(o, l, 4); wjb_put(o, s->name[k], l); }
    pk_u(o, count, 8);
    for (uint64_t r = from; r < from + count; r++) for (uint32_t k = 0; k < s->ncol; k++) {
        const VdbCell *c = vdb_result_cell(s, r, k); uint8_t t; uint64_t f;
        if (!c) return vu_fail(err, errlen, VU_E_LIMIT, "row %llu, column %u: out of memory", VU_U(r), k);
        t = (uint8_t)c->type; wjb_put(o, &t, 1);
        if (t == VDB_T_NULL) continue;
        if (t == VDB_T_BOOL) pk_u(o, c->i != 0, 1); else if (t == VDB_T_INT) pk_u(o, (uint64_t)c->i, 8); else if (t == VDB_T_FLOAT) { memcpy(&f, &c->f, 8); pk_u(o, f, 8); }
        else { pk_u(o, c->n, 8); wjb_put(o, c->p, c->n); }
    }
    return VU_OK;
}
int vdb_unpack_cells(const uint8_t *p, uint64_t n, VdbCell **out, uint32_t *count, char *err, size_t errlen) {
    *out = NULL; *count = 0;
    if (!n) return VU_OK;
    uint64_t at = 4, m = p && n >= 4 ? pk_g(p, 4) : UINT64_MAX;
    if (m > n - 4 || n < 4) return vu_fail(err, errlen, VU_E_ARG, "bad list of parameters");      /* a cell is one byte at least */
    VdbCell *c = (VdbCell *)edit_xcalloc((size_t)(m + 1) * sizeof *c); int bad = 0;
    for (uint64_t k = 0; k < m && !bad; k++) {
        if (at >= n) { bad = 1; break; }
        int t = p[at++]; uint64_t left = n - at, v; c[k].type = t;
        if (t == VDB_T_NULL) continue;
        if (t == VDB_T_BOOL) { if (!(bad = left < 1)) c[k].i = p[at++] != 0; }
        else if (t == VDB_T_INT || t == VDB_T_FLOAT) { if (!(bad = left < 8)) { v = pk_g(p + at, 8); if (t == VDB_T_INT) c[k].i = (int64_t)v; else memcpy(&c[k].f, &v, 8); at += 8; } }
        else if (t > VDB_T_JSON || left < 8 || (v = pk_g(p + at, 8)) > left - 8) bad = 1;
        else { c[k].p = (const char *)p + at + 8; c[k].n = v; at += 8 + v; }
    }
    if (bad || at != n) { free(c); return vu_fail(err, errlen, VU_E_ARG, "bad list of parameters"); }
    *out = c; *count = (uint32_t)m;
    return VU_OK;
}
int64_t vdb_do(Vdb *d, int what, const char *a, const char *b, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; WJBuf own = {0}; int64_t rc = VU_OK;
    if (!d) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!out) out = &own;
    switch (what) {
    case VDB_DO_USE: rc = vdb_use(d, a, err, errlen); break;
    case VDB_DO_BEGIN: rc = vdb_begin(d, 0, err, errlen); break;
    case VDB_DO_BEGIN_NOW: rc = vdb_begin(d, 1, err, errlen); break;
    case VDB_DO_COMMIT: rc = vdb_commit(d, err, errlen); break;
    case VDB_DO_ROLLBACK: rc = vdb_rollback(d, a, err, errlen); break;
    case VDB_DO_SAVEPOINT: rc = vdb_savepoint(d, a, err, errlen); break;
    case VDB_DO_RELEASE: rc = vdb_release(d, a, err, errlen); break;
    case VDB_DO_WAL_ON: rc = vdb_wal(d, 1, err, errlen); break;
    case VDB_DO_WAL_OFF: rc = vdb_wal(d, 0, err, errlen); break;
    case VDB_DO_CHECKPOINT: rc = vdb_checkpoint(d, err, errlen); break;
    case VDB_DO_VACUUM: rc = vdb_vacuum(d, a, err, errlen); break;
    case VDB_DO_VERIFY: rc = vdb_verify(d, a, out, err, errlen); break;
    case VDB_DO_STATE: rc = vdb_state(d, out, err, errlen); break;
    case VDB_DO_DATABASES: rc = vdb_db_list(d, out, err, errlen); break;
    case VDB_DO_TABLES: rc = vdb_tables(d, out, err, errlen); break;
    case VDB_DO_CREATE_DB: rc = vdb_db_create(d, a, b, err, errlen); break;
    case VDB_DO_RENAME_DB: rc = vdb_db_rename(d, a, b, err, errlen); break;
    case VDB_DO_DROP_DB: rc = vdb_db_drop(d, a, err, errlen); break;
    case VDB_DO_RENAME: rc = vdb_rename(d, a, b, err, errlen); break;
    case VDB_DO_DROP: rc = vdb_drop(d, a, err, errlen); break;
    case VDB_DO_FOLD: rc = vdb_fold(d, a, NULL, err, errlen); break;
    case VDB_DO_BLOCK: { VdbBlock k; memset(&k, 0, sizeof k); if (!(rc = vdb_block(d, a, &k, err, errlen))) { wjb_put(out, k.body, k.len); vdb_block_free(&k); } break; }
    case VDB_DO_TO_PLAIN: rc = vdb_to_plain(d, a, b, err, errlen); break;
    default: rc = vu_fail(err, errlen, VU_E_ARG, "there is no call number %d", what);
    }
    free(own.p);
    return rc;
}
static int qr_param(QRun *r, const VdbCell *p, uint32_t n) {
    XVal *v = (XVal *)qr_get(r, ((uint64_t)n + 1) * sizeof *v);
    if (!v) return QR_BIG();
    XCtx c; memset(&c, 0, sizeof c); c.s = r->st; c.mem = r->mem; c.err = r->err; c.errlen = r->errlen;
    for (uint32_t k = 0; k < n; k++) {
        const VdbCell *a = &p[k]; XVal t;
        if (a->type < VDB_T_NULL || a->type > VDB_T_JSON || (a->type >= VDB_T_DECIMAL && !a->p && a->n)) return QR_NO(VU_E_ARG, "parameter %u: bad value", k + 1);
        if (a->type == VDB_T_NULL) v[k] = xv_null(); else if (a->type == VDB_T_BOOL) v[k] = xv_bool(a->i != 0); else if (a->type == VDB_T_INT) v[k] = xv_int(a->i); else if (a->type == VDB_T_FLOAT) v[k] = xv_float(a->f);
        else {
            if (xv_copy(&c, a->type == VDB_T_BYTES ? XV_BYTES : XV_TEXT, a->p, a->n, &t)) return c.code;
            if (a->type != VDB_T_BYTES && !wj_utf8(t.v.p, t.n)) return QR_NO(VU_E_DATA, "parameter %u is not UTF-8", k + 1);
            if (a->type == VDB_T_TEXT || a->type == VDB_T_BYTES) v[k] = t;
            else if (x_cast(&c, &t, a->type == VDB_T_DECIMAL ? XV_DEC : a->type == VDB_T_DATE ? XV_DATE : XV_JSON, a->type == VDB_T_DECIMAL ? 255 : 8, &v[k])) return c.code;
        }
    }
    r->param = v; r->nparam = n;
    return VU_OK;
}
void vdb_limits(Vdb *d, uint64_t max_memory, const volatile int *stop) { if (d) { d->mem_max = max_memory; d->stop = stop; } }
/* a command for the log: what it does, never with which values. SELECT a FROM t WHERE b = ? . Only the first word when names are hidden */
static const char *sq_shape(int kind, const char *sql, char *out, size_t cap) {
    char e[8]; size_t n = 0; int t; CvIn in; Sq q;
    out[0] = 0;
    if (!sql) return NULL;
    memset(&q, 0, sizeof q);
    cv_mem(&in, sql, strnlen(sql, 1u << 16));                         /* more than fits into the record in any case */
    q.in = &in; q.kind = kind; q.max = 1u << 16; q.err = e; q.errlen = sizeof e;
    while ((t = sq_next(&q)) != SQ_END) {
        if (t == SQ_SIGN && q.s.p[0] == ';') { if (n) break; continue; }
        /* in SQLite "x" can be a text as well, so what stands in quotes there is left out */
        int value = t == SQ_STR || t == SQ_NUM || t == SQ_BYTES || (t == SQ_NAME && kind == VDB_SQLITE);
        const char *w = value ? "?" : (const char *)q.s.p; size_t m = value ? 1 : (size_t)q.s.n;
        if (n + m + 5 > cap) { memcpy(out + n, " ..", 4); break; }
        if (n) out[n++] = ' ';
        memcpy(out + n, w, m); n += m; out[n] = 0;
        if (__atomic_load_n(&vcol_hide_names, __ATOMIC_RELAXED)) break;
    }
    free(q.s.p); cv_close(&in);
    return out;
}
static int vdb_query_go(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, VdbResult **out, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!sql || !out || (!params && nparams)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    char own[512] = "";                                               /* the engine tells "empty" from "failed" by the message, so it always has one */
    if (!err || errlen < 2) { err = own; errlen = sizeof own; }
    *out = NULL;
    VdbResult *s = (VdbResult *)edit_xcalloc(sizeof *s);
    s->mem.max = d->mem_max ? d->mem_max : 256ull << 20;
    QRun r; memset(&r, 0, sizeof r);
    r.d = d; r.kind = kind; r.st = s->st = xstyle(kind); r.mem = &s->mem; r.now = vu_now_ms() * 1000; r.err = err; r.errlen = errlen; r.stop = d->stop;
    QSel *q; uint32_t need = 0; int mine = 0;
    int rc = qp_parse(sql, strlen(sql), kind, &s->mem, &q, &need, err, errlen);
    if (!rc && need != nparams) rc = vu_fail(err, errlen, VU_E_ARG, "the command has %u parameters, %u were given", need, nparams);
    if (!rc && q->lock) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "FOR UPDATE and FOR SHARE belong to vdb_exec");
    if (!rc) rc = qr_param(&r, params, nparams);
    if (!rc && !d->in) { rc = vdb_begin(d, 0, err, errlen); mine = !rc; }      /* all tables as they are at one moment */
    if (!rc) rc = qn_plan(&r, q, NULL, NULL);
    if (!rc) rc = qx_run(&r, q, NULL, &s->mem, &s->rows);
    if (mine) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    vt_code = 0;
    if (rc) { vdb_result_free(s); return rc < 0 ? rc : VU_E_OTHER; }
    s->name = ((const QPlan *)q->plan)->name; s->ncol = ((const QPlan *)q->plan)->nout;
    err[0] = 0;
    *out = s;
    return VU_OK;
}
int vdb_query(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, VdbResult **out, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_STATEMENT, VCOL_SUB_SQL, err, errlen);
    int rc_ = vdb_query_go(d, kind, sql, params, nparams, out, err, errlen);
    char shape[400];
    if (c_.on && !c_.was && VCOL_LOG_ON(VCOL_SUB_SQL, rc_ < 0 ? VCOL_LVL_ERROR : VCOL_LVL_DEBUG)) c_.what = sq_shape(kind, sql, shape, sizeof shape);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, vdb_result_rows(*out));
    VLOG_LEAVE(d);
    return rc_;
}
#endif

/* ================================================================ 7. commands that change rows */

typedef struct {
    int what; QSel *q;                                                /* INSERT: the new rows. UPDATE, DELETE: FROM and WHERE; its result columns are the new values, then RETURNING */
    const char *tab, *as, *other;                                     /* other: how the row that could not be added is called */
    const char **col; uint32_t ncol; int bare;                        /* INSERT: the columns named; UPDATE: those of SET. bare: DEFAULT VALUES */
    int on; const char **key; uint32_t nkey;                          /* a key that is there already: an error, or QO_ */
    const char **set; uint32_t nset; XE **val, *where;                /* DO UPDATE */
    QOut *ret; uint32_t nret;
    int keep; const char *label, *scope;                                    /* KEEP VERSION */
} QCmd;
enum { QC_READ, QC_INSERT, QC_UPDATE, QC_DELETE };
enum { QO_ERROR, QO_NOTHING, QO_UPDATE, QO_REPLACE };
#define QV_DEFAULT 99                                                 /* the sc of a null that stands for DEFAULT */

static const char *qp_tab(Qp *p) {                                    /* a or a.b */
    const char *a = qp_name(p);
    while (a && sq_take(&p->q, ".")) { const char *b = qp_name(p); char *w; if (!b || !(w = (char *)qp_get(p, strlen(a) + strlen(b) + 2))) return NULL; sprintf(w, "%s.%s", a, b); a = w; }
    return a;
}
static XE *qp_or_default(Qp *p) { if (!sq_take(&p->q, "default")) return qp_expr(p); XVal v = xv_null(); v.sc = QV_DEFAULT; return qe_const(p, v); }
static int qp_set(Qp *p, const char ***col, XE ***val, uint32_t *n) {      /* a = 1, (b, c) = (2, DEFAULT) */
    do {
        const char **c = NULL; uint32_t nc = 0;
        int many = qp_look(p, "(");
        if (many) { if (qp_names(p, &c, &nc)) return -1; }
        else { const char *a = qp_name(p); while (a && sq_take(&p->q, ".")) a = qp_name(p); if (!a || qp_more(p, &c, 0, sizeof *c)) return -1; c[0] = a; nc = 1; }      /* t.a: the table is known */
        if (qp_want(p, "=")) return -1;
        if (many) { sq_take(&p->q, "row"); if (qp_want(p, "(")) return -1; if (qp_look(p, "select") || qp_look(p, "with")) return QP_NOT("SET (a, b) = (SELECT ..)"); }
        for (uint32_t k = 0; k < nc; k++) {
            if ((k && qp_want(p, ",")) || qp_more(p, col, *n, sizeof **col) || qp_more(p, val, *n, sizeof **val)) return -1;
            for (uint32_t z = 0; z < *n; z++) if (p->q.kind == VDB_POSTGRES ? !strcmp((*col)[z], c[k]) : !strcasecmp((*col)[z], c[k])) return QP_NO("column '%s' is set twice", c[k]);
            (*col)[*n] = c[k];
            if (!((*val)[*n] = qp_or_default(p))) return -1;
            ++*n;
        }
        if (many && qp_want(p, ")")) return -1;
    } while (sq_take(&p->q, ","));
    return p->q.bad ? -1 : 0;
}
static int qp_tail(Qp *p, QCmd *c) {                                  /* RETURNING .., KEEP VERSION 'label' */
    if (sq_take(&p->q, "returning")) {
        if (p->q.kind == VDB_MYSQL) return QP_NO("this style has no RETURNING");
        do {
            if (qp_more(p, &c->ret, c->nret, sizeof *c->ret)) return -1;
            QOut *o = &c->ret[c->nret++];
            memset(o, 0, sizeof *o);
            if (sq_take(&p->q, "*")) { o->star = 1; continue; }
            if (!(o->e = qp_expr(p))) return -1;
            o->as = qp_alias(p);
            if (p->q.bad) return -1;
        } while (sq_take(&p->q, ","));
    }
    if (sq_take(&p->q, "keep")) {
        if (qp_want(p, "version")) return -1;
        c->keep = 1;
        sq_next(&p->q);
        if (p->q.t == SQ_STR) { if (!(c->label = qp_dup(p, p->q.s.p, p->q.s.n))) return -1; } else p->q.back = 1;
        if (sq_take(&p->q, "scope") && !(c->scope = qp_name(p))) return -1;
    }
    return p->q.bad ? -1 : 0;
}
/* INSERT, REPLACE, UPDATE, DELETE; the first word was read */
static int qp_change(Qp *p, QCmd *c) {
    Sq *q = &p->q; int my = q->kind == VDB_MYSQL, lite = q->kind == VDB_SQLITE;
    int rep = sq_is(q, "replace") && !(q->kind == VDB_POSTGRES);
    if (sq_is(q, "insert") || rep) {
        c->what = QC_INSERT;
        if (rep) c->on = QO_REPLACE;
        else if (lite && sq_take(q, "or")) { if (sq_take(q, "replace")) c->on = QO_REPLACE; else if (sq_take(q, "ignore")) c->on = QO_NOTHING; else if (!sq_take(q, "abort") && !sq_take(q, "fail") && qp_want(p, "rollback")) return -1; }
        else if (my && sq_take(q, "ignore")) c->on = QO_NOTHING;
        if (!sq_take(q, "into") && !my) return QP_NO("INTO was expected, not '%.60s'", qp_here(p));
        if (!(c->tab = qp_tab(p))) return -1;
        if (sq_take(q, "as") && !(c->as = qp_name(p))) return -1;
        int sub = 0;
        if (sq_take(q, "(")) {
            if (qp_look(p, "select") || qp_look(p, "with") || qp_look(p, "values")) sub = 1;
            else if (!sq_take(q, ")")) { do { if (qp_more(p, &c->col, c->ncol, sizeof *c->col) || !(c->col[c->ncol] = qp_name(p))) return -1; c->ncol++; } while (sq_take(q, ",")); if (qp_want(p, ")")) return -1; }
        }
        if (sq_take(q, "overriding")) return QP_NOT("OVERRIDING");
        if (!sub && sq_take(q, "default")) { if (qp_want(p, "values")) return -1; c->bare = 1; }
        else if (!sub && my && sq_take(q, "set")) {
            XE **v = NULL;
            if (c->ncol || qp_set(p, &c->col, &v, &c->ncol) || !(c->q = (QSel *)qp_get(p, sizeof *c->q)) || qp_more(p, &c->q->rows, 0, sizeof *c->q->rows)) return p->q.bad ? -1 : QP_NO("a list of columns and SET do not go together");
            c->q->rows[0] = v; c->q->nrows = 1; c->q->width = c->ncol;
        } else { p->dflt = 1; c->q = qp_select(p); p->dflt = 0; if (!c->q || (sub && qp_want(p, ")"))) return -1; }
        if (my && sq_take(q, "as") && !(c->other = qp_name(p))) return -1;
        if (sq_take(q, "on")) {
            if (my) { if (qp_want(p, "duplicate") || qp_want(p, "key") || qp_want(p, "update")) return -1; c->on = QO_UPDATE; p->dup = 1; int bad = qp_set(p, &c->set, &c->val, &c->nset); p->dup = 0; if (bad) return -1; }
            else {
                if (qp_want(p, "conflict")) return -1;
                if (sq_take(q, "on")) return QP_NOT("ON CONFLICT ON CONSTRAINT (name the columns instead)");
                if (qp_look(p, "(") && qp_names(p, &c->key, &c->nkey)) return -1;
                if (qp_look(p, "where")) return QP_NOT("a unique rule for some rows only");
                if (qp_want(p, "do")) return -1;
                if (sq_take(q, "nothing")) c->on = QO_NOTHING;
                else {
                    c->on = QO_UPDATE;
                    if (!c->nkey && !lite) return QP_NO("ON CONFLICT DO UPDATE needs the columns of the key");
                    if (qp_want(p, "update") || qp_want(p, "set") || qp_set(p, &c->set, &c->val, &c->nset)) return -1;
                    if (sq_take(q, "where") && !(c->where = qp_expr(p))) return -1;
                }
            }
        }
        return qp_tail(p, c);
    }
    int del = sq_is(q, "delete");
    QSel *s = c->q = (QSel *)qp_get(p, sizeof *s);
    if (!s) return -1;
    c->what = del ? QC_DELETE : QC_UPDATE;
    if (!del && lite && sq_take(q, "or")) return QP_NOT("UPDATE OR ..");
    if (my && sq_take(q, "ignore")) return QP_NOT("IGNORE here");
    if (del && qp_want(p, "from")) return -1;
    sq_take(q, "only");
    if (qp_more(p, &s->from, 0, sizeof *s->from)) return -1;
    memset(&s->from[0], 0, sizeof *s->from);
    if (!(s->from[0].name = c->tab = qp_tab(p))) return -1;
    s->from[0].as = qp_alias(p);
    if (p->q.bad) return -1;
    s->nfrom = 1;
    if (qp_look(p, ",") || qp_look(p, "join") || qp_look(p, "inner") || qp_look(p, "left")) return QP_NOT("changing a join (write UPDATE .. FROM, DELETE .. USING, or a subquery)");
    XE **val = NULL;
    if (!del && (qp_want(p, "set") || qp_set(p, &c->col, &val, &c->ncol))) return -1;
    if (sq_take(q, del ? "using" : "from")) {
        QSel more; memset(&more, 0, sizeof more);
        if (qp_from(p, &more)) return -1;
        QFrom *f = (QFrom *)qp_get(p, ((uint64_t)more.nfrom + 1) * sizeof *f);
        if (!f) return -1;
        f[0] = s->from[0]; memcpy(f + 1, more.from, more.nfrom * sizeof *f); f[1].join = QJ_CROSS;
        s->from = f; s->nfrom = more.nfrom + 1;
    }
    if (sq_take(q, "where") && !(s->where = qp_expr(p))) return -1;
    if (q->kind != VDB_POSTGRES) {
        if (sq_take(q, "order") && (qp_want(p, "by") || qp_order(p, &s->order, &s->norder))) return -1;
        if (sq_take(q, "limit") && !(s->limit = qp_expr(p))) return -1;
    }
    if (qp_tail(p, c)) return -1;
    if (!(s->out = (QOut *)qp_get(p, ((uint64_t)c->ncol + c->nret + 1) * sizeof *s->out))) return -1;
    for (uint32_t k = 0; k < c->ncol; k++) { s->out[k].e = val[k]; s->out[k].as = c->col[k]; }
    if (c->nret) memcpy(s->out + c->ncol, c->ret, c->nret * sizeof *c->ret);
    s->nout = c->ncol + c->nret;
    return 0;
}

/* ---- values into columns */

typedef struct { const char *db, *name; VrDb *b; VrTab *t; VRules *ru; VuSchema c; } QTab;
static int qw_tab(QRun *r, const char *name, QTab *o) {               /* free o->c */
    memset(o, 0, sizeof *o);
    int rc = qn_where(r, name, &o->db, &o->b, &o->t);
    if (rc) return rc;
    const VSnap *was = vt_snap;
    vt_snap = &r->d->snap;
    if (!(rc = vr_head(r->d->was, o->t, r->err, r->errlen)) && !(rc = vt_rules(r->d->was, o->t, &o->ru, r->err, r->errlen))) rc = vt_fields(r->d->file, r->d->was, o->b, o->t, &o->c, r->err, r->errlen);
    vt_snap = was;
    for (uint32_t k = 0; k < o->c.n && !rc; k++) { VuField *f = &o->c.f[k]; int n, z; if (qd_wide(o->ru, f, &n, &z)) { f->unit = n; f->places = z < 0 ? INT_MIN : -1 - z; } }      /* for qw_fit; a text column has no use for them */
    o->name = o->t->name;
    if (!rc && !o->c.n) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no columns yet", o->name);
    if (rc) { vu_schema_free(&o->c); memset(&o->c, 0, sizeof o->c); }
    return rc;
}
static int64_t qw_col_at(const QRun *r, const VuSchema *c, const char *name) { for (uint32_t k = 0; k < c->n; k++) if (qr_same(r, c->f[k].name, name)) return k; return -1; }
static int64_t qw_rule(const QTab *t, const VuField *f, const char *key) { const WJDoc *d = &t->ru->d; int64_t c = ov_get(d, t->ru->root, "columns"); return c < 0 ? -1 : ov_get(d, ov_get(d, c, f->name), key); }
static int qw_whole(const VuField *f) { char k; int w; return vu_num_type(f->type, &k, &w) && k != 'f'; }
static int qw_vec(const XVal *a) { uint64_t k = 0; while (k < a->n && isspace(a->v.p[k])) k++; return k < a->n && a->v.p[k] == '['; }
static int qw_no(XCtx *c, const VuField *f, const XVal *a) {
    XVal t; char w[64] = "";
    if (a->t == XV_BYTES) snprintf(w, sizeof w, "%llu bytes", VU_U(a->n)); else if (!x_text(c, a, &t)) snprintf(w, sizeof w, "'%.*s'", (int)(t.n < 50 ? t.n : 50), (const char *)t.v.p);
    return x_no(c, VU_E_DATA, "column '%s': %s does not fit the type %s", f->name, w, f->type);
}
/* a value as the column keeps it. No style makes a number out of a word here, none is cut off */
static int qw_fit(XCtx *c, const VuField *f, const XVal *a, XVal *o) {
    XVal t = *a, z; const char *y = f->type; char k; int w, cmp;
    *o = *a;
    if (a->t == XV_NULL) { o->sc = 0; return 0; }
    if (f->places < 0 && !strcmp(y, "text") && (c->s->kind != VDB_SQLITE || a->t != XV_TEXT)) {      /* qd_wide. SQLite keeps words in such a column */
        if (a->t == XV_TEXT && !xv_number(a->v.p, a->n, 1, &t)) return qw_no(c, f, a);
        if (t.t == XV_BOOL) t = xv_int(t.v.i);
        if (!xv_isnum(&t)) return qw_no(c, f, a);
        if (t.t == XV_FLOAT && isnan(t.v.f) && c->s->kind == VDB_POSTGRES) { *o = xv_bytes(XV_TEXT, (const uint8_t *)"NaN", 3); return 0; }
        if (x_cast(c, &t, XV_DEC, c->s->kind == VDB_SQLITE || f->places == INT_MIN ? 255 : -1 - f->places, o)) return -1;
        __int128 v = o->v.d < 0 ? -o->v.d : o->v.d; int n = 0; while (v) { v /= 10; n++; }
        return f->unit > 0 && n > f->unit && c->s->kind != VDB_SQLITE ? qw_no(c, f, a) : 0;
    }
    if (!strcmp(y, "text") || !strcmp(y, "char") || !strcmp(y, "nominal") || !strcmp(y, "ordinal")) {
        if (a->t == XV_BYTES) { if (!wj_utf8(a->v.p, a->n)) return qw_no(c, f, a); o->t = XV_TEXT; return 0; }
        return x_cast(c, a, XV_TEXT, 0, o);
    }
    if (!strcmp(y, "json")) return x_cast(c, a, XV_JSON, 0, o);
    if (!strcmp(y, "datetime")) { if (a->t == XV_TEXT || a->t == XV_DATE) return x_cast(c, a, XV_DATE, f->unit, o); return qw_no(c, f, a); }
    if (!strcmp(y, "bool")) return x_cast(c, a, XV_BOOL, 0, o);
    if (vu_width(f) < 0) {                                            /* a vector: bytes, or a list of numbers */
        if (a->t == XV_BYTES || a->t == XV_JSON) return 0;
        if (a->t == XV_TEXT && qw_vec(a)) { o->t = XV_JSON; return 0; }
        if (a->t == XV_TEXT) { o->t = XV_BYTES; return 0; }
        return qw_no(c, f, a);
    }
    if (a->t == XV_TEXT && !xv_number(a->v.p, a->n, 1, &t)) return qw_no(c, f, a);
    if (t.t != XV_BOOL && !xv_isnum(&t)) return qw_no(c, f, a);
    if (!strcmp(y, "decimal")) { if (t.t == XV_BOOL) t = xv_int(t.v.i); return x_cast(c, &t, XV_DEC, f->places, o); }
    if (!vu_num_type(y, &k, &w)) return qw_no(c, f, a);
    if (k == 'f') return x_cast(c, &t, XV_FLOAT, 0, o);
    if (t.t == XV_DEC && !t.sc && k == 'u' && w == 8 && t.v.d >= 0 && t.v.d <= (__int128)UINT64_MAX) { *o = t; return 0; }
    if (x_cast(c, &t, XV_INT, 0, o)) return -1;
    if (c->s->kind == VDB_SQLITE && t.t != XV_BOOL) { z = *o; if (x_cmp(c, &t, &z, &cmp)) return -1; if (cmp) return qw_no(c, f, a); }
    int bits = 8 * w; int64_t v = o->v.i;
    if (k == 'u' ? v < 0 || (bits < 64 && v >> bits) : bits < 64 && (v < -(1ll << (bits - 1)) || v >= 1ll << (bits - 1))) return qw_no(c, f, a);
    return 0;
}
static int qw_default(QRun *r, XCtx *c, const QTab *t, uint32_t at, XVal *o) {
    const VuField *f = &t->c.f[at]; const WJDoc *d = &t->ru->d;
    int64_t n = qw_rule(t, f, "default"); XVal v = xv_null();
    if (n >= 0 && d->node[n].t != WJ_NULL) {
        if (d->node[n].t == WJ_STR && strcmp(f->type, "json")) v = xv_bytes(XV_TEXT, d->text + d->node[n].v.s.a, d->node[n].v.s.b);
        else {
            WJBuf b = {0};
            wj_dump(d, (uint64_t)n, 0, &b);
            if (xv_buf(c, strcmp(f->type, "json") ? XV_TEXT : XV_JSON, &b, &v)) return c->code;
            if (d->node[n].t == WJ_TRUE || d->node[n].t == WJ_FALSE) v = xv_bool(d->node[n].t == WJ_TRUE);
        }
    }
    (void)r;
    return qw_fit(c, f, &v, o) ? c->code : VU_OK;
}
/* n values, one every step, as a column */
static int qw_in(QRun *r, const QTab *t, uint32_t at, const XVal *v, uint64_t step, uint64_t n, W5In *o, W5Keep *keep) {
    const VuField *f = &t->c.f[at];
    XMem tmp = {0}; QFrame none = {NULL, NULL, NULL, NULL};
    XCtx c = qx_ctx(r, &none, &tmp);
    int rc = VU_OK;
    memset(o, 0, sizeof *o);
    if (vu_width(f) >= 0) {
        VuBuild b = {0};
        for (uint64_t k = 0; k < n && !rc; k++, v += step) {
            XVal x;
            if (v->t == XV_NULL) vu_build_null(&b, f);
            else if (v->t == XV_DATE) { conv_put(&b.data, &v->v.i, 8); putc_(&b.valid, 1); b.rows++; }
            else if (v->t == XV_BOOL) { if (vu_build_put(&b, f, (const uint8_t *)(v->v.i ? "1" : "0"), 1)) rc = VU_E_DATA; }
            else if (x_text(&c, v, &x)) rc = c.code;
            else if (vu_build_put(&b, f, x.v.p, x.n)) { qw_no(&c, f, v); rc = VU_E_DATA; }
            xm_clear(&tmp);
        }
        if (rc) vu_build_free(&b); else vu_build_done(&b, f, o, keep);
        xm_free(&tmp);
        return rc;
    }
    o->name = (const uint8_t *)kdup(keep, f->name, f->name_len); o->name_len = f->name_len; o->rows = n;
    uint8_t *valid = (uint8_t *)kalloc(keep, (size_t)n + 1); uint64_t nulls = 0;
    for (uint64_t k = 0; k < n; k++) nulls += !(valid[k] = v[k * step].t != XV_NULL);
    if (nulls) o->valid = valid;
    if (!strcmp(f->type, "nominal") || !strcmp(f->type, "ordinal")) {
        W5Map m; w5map_init(&m); WJBuf t2 = {0};
        const WJDoc *d = &t->ru->d; int64_t vs = qw_rule(t, f, "values");
        uint32_t *code = (uint32_t *)kalloc(keep, (size_t)n * 4 + 4), nl = vs >= 0 && d->node[vs].t == WJ_ARR ? (uint32_t)d->node[vs].n : 0u;
        uint64_t *ends = (uint64_t *)kalloc(keep, ((size_t)nl + (size_t)n + 1) * 8), x = (uint64_t)vs + 1;
        for (uint32_t k = 0; k < nl; k++, x = wj_next(d, x)) if (d->node[x].t == WJ_STR) { int new = 0; w5map_put(&m, d->text + d->node[x].v.s.a, d->node[x].v.s.b, &new); if (new) { wjb_put(&t2, d->text + d->node[x].v.s.a, d->node[x].v.s.b); ends[m.n - 1] = t2.n; } }
        for (uint64_t k = 0; k < n; k++) {
            const XVal *a = &v[k * step]; int new = 0;
            if (a->t == XV_NULL) { code[k] = 0; continue; }
            code[k] = (uint32_t)w5map_put(&m, a->v.p, a->n, &new);
            if (new && vs >= 0) { w5map_free(&m); free(t2.p); return QR_NO(VU_E_DATA, "column '%s': '%.*s' is none of its values", f->name, (int)(a->n < 50 ? a->n : 50), (const char *)a->v.p); }
            if (new) { wjb_put(&t2, a->v.p, a->n); ends[m.n - 1] = t2.n; }
        }
        if (!m.n) { m.n = 1; ends[0] = 0; }
        o->kind = W5I_LABELS; o->ordered = f->type[0] == 'o'; o->codes = code; o->nlevels = (uint32_t)m.n; o->lends = ends; o->lbytes = (const uint8_t *)edit_kept(keep, t2.p ? t2.p : (uint8_t *)edit_xcalloc(1));
        w5map_free(&m);
        return VU_OK;
    }
    if (strcmp(f->type, "vector")) return QR_NO(VU_E_UNSUPPORTED, "column '%s': values of type %s cannot be written by a command", f->name, f->type);
    int64_t as = qw_rule(t, f, "as"); int num = !(as >= 0 && (ov_is(&t->ru->d, as, "bytes") || ov_is(&t->ru->d, as, "bits")));
    for (uint64_t k = 0; k < n; k++) if (v[k * step].t == XV_BYTES) num = 0;
    conv_Buf b = {0}; uint32_t *len = (uint32_t *)kalloc(keep, (size_t)n * 4 + 4);
    for (uint64_t k = 0; k < n && !rc; k++) {
        const XVal *a = &v[k * step];
        len[k] = 0;
        if (a->t == XV_NULL) continue;
        if (a->n > UINT32_MAX) { rc = QR_NO(VU_E_LIMIT, "a value of more than 4 GiB"); break; }
        if (!num) { conv_put(&b, a->v.p, a->n); len[k] = (uint32_t)a->n; continue; }
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, a->v.p, a->n);
        int ok = x >= 0 && d.node[x].t == WJ_ARR;
        for (uint32_t z = 0; ok && z < d.node[x].n; z++) { const WJNode *y = &d.node[x + 1 + z]; float g = y->t == WJ_INT ? (float)y->v.i : (float)y->v.f; if (!(ok = y->t == WJ_INT || y->t == WJ_FLOAT)) break; conv_put(&b, &g, 4); len[k]++; }
        if (!ok) rc = QR_NO(VU_E_DATA, "column '%s' needs a list of numbers", f->name);
        wj_free(&d);
    }
    o->kind = W5I_ARRAY; o->arr.code = 0xE4; o->arr.ek = num ? 'f' : 'u'; o->arr.ew = num ? 4 : 1; o->arr.ndim = 1; o->arr.shapes = len;
    o->arr.data = edit_kept(keep, b.p ? b.p : (uint8_t *)edit_xcalloc(8));
    return rc;
}
static int qw_send(QRun *r, const QCmd *q, const char *db, const char *table, const W5Op *ops, uint32_t n) {
    Vdb *d = r->d; char *use = d->use;
    if (!n) return VU_OK;
    d->use = (char *)(uintptr_t)db; d->keep = q->keep; d->label = q->label; d->scope = q->scope;
    int rc = vdb_change(d, table, ops, n, r->err, r->errlen);
    d->use = use; d->keep = 0; d->label = d->scope = NULL;
    return rc;
}
/* one row for RETURNING: the row of the table is in row already */
static int qw_give(QRun *r, const QPlan *p, uint32_t from, const XVal *row, VdbResult *s) {
    if (p->nout == from) return VU_OK;
    QFrame f = {p, row, NULL, NULL}; XCtx c = qx_ctx(r, &f, r->mem);
    int rc = qr_room(r, r->mem, &s->rows);
    for (uint32_t k = from; k < p->nout && !rc; k++) if (x_eval(&c, p->out[k], &s->rows.v[s->rows.n * s->rows.w + k - from])) rc = c.code;
    if (!rc) s->rows.n++;
    return rc;
}
static void qw_named(const QPlan *p, uint32_t from, VdbResult *s) { s->ncol = s->rows.w = p->nout - from; s->name = p->name + from; }
/* the rows for one table or partition as one change */
static int qw_set(QRun *r, const QCmd *q, const QTab *t, const char *part, const uint32_t *at, const XVal *v, const uint64_t *no, uint64_t n) {      /* v: the new values of row k at v + k * ncol; at NULL: these rows go */
    W5Keep keep = {0}; W5In *in = NULL; int rc = VU_OK;
    if (!n) return VU_OK;
    uint32_t w = q->what == QC_INSERT ? q->nset : q->ncol;
    if (at) { in = (W5In *)edit_xcalloc(((size_t)w + 1) * sizeof *in); for (uint32_t k = 0; k < w && !rc; k++) rc = qw_in(r, t, at[k], v + k, w, n, &in[k], &keep); }
    W5Op op = {.op = at ? W5OP_UPDATE : W5OP_DELETE, .rows = no, .nrows = n, .in = in, .ncols = at ? w : 0};
    if (!rc) rc = qw_send(r, q, t->db, part, &op, 1);
    free(in); w5b_keep_free(&keep);
    return rc;
}

/* UPDATE, DELETE */
static int qc_rows(QRun *r, const QCmd *q, VdbResult *s) {
    QTab t; QSel *sel = q->q; uint64_t skip, most;
    int rc = qw_tab(r, q->tab, &t);
    if (rc) return rc;
    uint32_t *at = (uint32_t *)qr_get(r, ((uint64_t)q->ncol + 1) * 4), *in = (uint32_t *)qr_get(r, ((uint64_t)q->ncol + 1) * 4);
    if (!at || !in) rc = QR_BIG();
    for (uint32_t k = 0; k < q->ncol && !rc; k++) { int64_t x = qw_col_at(r, &t.c, q->col[k]); if (x < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", t.name, q->col[k]); else at[k] = (uint32_t)x; }
    if (!rc) rc = qn_plan(r, sel, NULL, NULL);
    const QPlan *p = rc ? NULL : (const QPlan *)sel->plan;
    if (!rc && (p->nagg || p->nwin)) rc = QR_NO(VU_E_ARG, "an aggregate cannot stand here");
    if (rc) { vu_schema_free(&t.c); return rc; }
    QItem *it = &p->it[0];
    XVal *row = (XVal *)qr_get(r, ((uint64_t)p->ncol + 1) * sizeof *row), *val = NULL;
    QFrame f = {p, row, NULL, NULL}; QTup tup; memset(&tup, 0, sizeof tup);
    it->number = 1;
    for (uint32_t k = 0; k < q->ncol; k++) { in[k] = UINT32_MAX; for (uint32_t z = 0; z < it->w; z++) if (!strcmp(it->col[z], t.c.f[at[k]].name)) in[k] = z; }
    qw_named(p, q->ncol, s);
    if (!row) rc = QR_BIG();
    if (!rc) rc = qx_limits(r, sel, &f, r->mem, &skip, &most);
    if (!rc) rc = qx_from(r, p, &f, row, r->mem, &tup);
    uint64_t *i = (uint64_t *)edit_xmalloc((size_t)tup.n * 8 + 8), *no = (uint64_t *)edit_xmalloc((size_t)tup.n * 8 + 8), n = 0;
    uint32_t *part = (uint32_t *)edit_xmalloc((size_t)tup.n * 4 + 4);
    uint8_t *seen = (uint8_t *)edit_xcalloc((size_t)it->rows.n + 1);
    for (uint64_t k = 0; k < tup.n; k++) i[k] = k;
    if (!rc && p->norder) {
        QRows o; memset(&o, 0, sizeof o); o.w = p->norder;
        for (uint64_t k = 0; k < tup.n && !rc; k++) { if ((rc = qr_room(r, r->mem, &o))) break; qt_fill(p, qt_at(&tup, k), p->nit, row); XCtx c = qx_ctx(r, &f, r->mem); for (uint32_t z = 0; z < p->norder && !rc; z++) if (x_eval(&c, p->order[z].e, &o.v[o.n * o.w + z])) rc = c.code; o.n++; }
        QSort so = {r->st, o.v, o.w, 0, p->norder, p->order, NULL};
        if (!rc) qs_sort(&so, i, tup.n);
    }
    if (!rc && !(val = (XVal *)xm_get(r->mem, (tup.n * q->ncol + 1) * sizeof *val))) rc = QR_BIG();
    for (uint64_t k = 0; k < tup.n && !rc && n < most; k++) {
        const uint64_t *u = qt_at(&tup, i[k]);
        if (!(k & 1023) && (rc = qr_stop(r))) break;
        if (u[0] == UINT64_MAX || seen[u[0]]++) continue;             /* a row that is hit twice is changed once */
        qt_fill(p, u, p->nit, row);
        XCtx c = qx_ctx(r, &f, r->mem);
        XVal *to = val + n * q->ncol;
        for (uint32_t z = 0; z < q->ncol && !rc; z++) {
            XVal v;
            if (x_eval(&c, p->out[z], &v)) rc = c.code;
            else if (v.t == XV_NULL && v.sc == QV_DEFAULT) rc = qw_default(r, &c, &t, at[z], &to[z]);
            else if (qw_fit(&c, &t.c.f[at[z]], &v, &to[z])) rc = c.code;
            if (!rc && r->kind == VDB_MYSQL && in[z] != UINT32_MAX) row[it->base + in[z]] = to[z];      /* there the next one sees it */
        }
        for (uint32_t z = 0; z < q->ncol && !rc; z++) if (in[z] != UINT32_MAX) row[it->base + in[z]] = to[z];
        if (!rc) rc = qw_give(r, p, q->ncol, row, s);
        no[n] = it->no[u[0]]; part[n++] = it->in[u[0]];
    }
    s->changed = n;
    for (uint32_t z = 0; z < it->npart && !rc && n; z++) {            /* a table without partitions has one */
        uint64_t m = 0; XVal *v = val; uint64_t *w = no;
        if (it->npart > 1) {
            v = (XVal *)xm_get(r->mem, (n * q->ncol + 1) * sizeof *v); w = (uint64_t *)xm_get(r->mem, n * 8 + 8);
            if (!v || !w) { rc = QR_BIG(); break; }
            for (uint64_t k = 0; k < n; k++) if (part[k] == z) { memcpy(v + m * q->ncol, val + k * q->ncol, q->ncol * sizeof *v); w[m++] = no[k]; }
        } else m = n;
        rc = qw_set(r, q, &t, it->part[z], q->what == QC_UPDATE ? at : NULL, v, w, m);
    }
    free(i); free(no); free(part); free(seen); vu_schema_free(&t.c);
    return rc;
}

/* INSERT */
static int qi_numbers(QRun *r, const QTab *t, uint32_t at, XVal *full, uint64_t n, uint8_t *want, int64_t *last) {      /* the next numbers of a column that counts by itself */
    uint64_t m = 0; int64_t top = 0, first = 0; Vdb *d = r->d; char *use = d->use;
    for (uint64_t k = 0; k < n; k++) { const XVal *v = &full[k * t->c.n + at]; if (want[k]) m++; else if (v->t == XV_INT && v->v.i > top) top = v->v.i; }
    if (!m) return VU_OK;
    for (uint32_t k = 0; k < d->nchg; k++) for (uint32_t q = 0; q < d->chg[k].n; q++) {      /* rows this transaction has added are not in the file yet */
        const W5Op *o = &d->chg[k].op[q];
        if (strcmp(d->chg[k].db, t->db) || strcmp(d->chg[k].table, t->name) || !o->in) continue;
        int x = is_named(o->in, o->ncols, (const uint8_t *)t->c.f[at].name, t->c.f[at].name_len);
        if (x < 0 || o->in[x].kind != W5I_NUMBERS) continue;
        W5A a = w5a(o->in[x].values, o->in[x].rows, o->in[x].nw, o->in[x].nk);
        for (uint64_t z = 0; z < o->in[x].rows; z++) { if (o->in[x].valid && !o->in[x].valid[z]) continue; int64_t v = o->in[x].nk == 'u' ? (int64_t)w5a_u(a, z) : w5a_i(a, z); if (v > top) top = v; }
    }
    d->use = (char *)(uintptr_t)t->db;
    uint64_t ask = m;
    int rc = vdb_next_id(d, t->name, t->c.f[at].name, ask, &first, r->err, r->errlen);
    if (!rc && top >= first) { int64_t have = first + (int64_t)m; ask = (top >= have ? (uint64_t)(top - have) + 1 : 0) + m; rc = vdb_next_id(d, t->name, t->c.f[at].name, ask, &first, r->err, r->errlen); }
    d->use = use;
    if (rc) return rc;
    first += (int64_t)(ask - m);
    XMem tmp = {0}; QFrame none = {NULL, NULL, NULL, NULL}; XCtx c = qx_ctx(r, &none, &tmp);
    for (uint64_t k = 0; k < n && !rc; k++) if (want[k]) { XVal v = xv_int(first++); if (qw_fit(&c, &t->c.f[at], &v, &full[k * t->c.n + at])) rc = c.code; }
    xm_free(&tmp);
    *last = first - 1;
    return rc;
}
static int qi_key(const XVal *row, const uint32_t *at, uint32_t n, WJBuf *b) {      /* 0: it has a null, so it is like no other */
    b->n = 0;
    for (uint32_t k = 0; k < n; k++) { if (row[at[k]].t == XV_NULL) return 0; qk_put(b, xstyle(VDB_POSTGRES), &row[at[k]], 0); }      /* keys are compared exactly in every style */
    return 1;
}
#define QI_MINE (1ull << 63)
static int qc_insert(QRun *r, const QCmd *q, VdbResult *s, int alone) {
    QTab t; QRows src; memset(&src, 0, sizeof src);
    int rc = qw_tab(r, q->tab, &t);
    if (rc) return rc;
    uint32_t w = t.c.n, nc = q->ncol ? q->ncol : w;
    QFrame none = {NULL, NULL, NULL, NULL};
    XCtx c = qx_ctx(r, &none, r->mem);
    int64_t *from = (int64_t *)edit_xmalloc(((size_t)w + 1) * 8);
    XVal *full = NULL, *dflt = (XVal *)qr_get(r, ((uint64_t)w + 1) * sizeof *dflt);
    uint8_t *skip = NULL, *want = NULL; uint64_t n = 0;
    QPlan *pr = NULL, *po = NULL;                                     /* RETURNING; the rows that are there */
    W5Map *map = NULL; uint32_t nk = 0, **kc = NULL, **kr = NULL, *kn = NULL; uint64_t **ref = NULL, *cap = NULL;
    XVal **upd = NULL; uint8_t *gone = NULL; uint64_t *give = NULL;
    WJBuf key = {0};
    for (uint32_t k = 0; k < w; k++) from[k] = q->ncol || q->bare ? (int64_t)-1 : (int64_t)k;
    if (!dflt) rc = QR_BIG();
    for (uint32_t k = 0; k < q->ncol && !rc; k++) { int64_t x = qw_col_at(r, &t.c, q->col[k]); if (x < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", t.name, q->col[k]); else if (from[x] >= 0) rc = QR_NO(VU_E_ARG, "column '%s' is named twice", q->col[k]); else from[x] = k; }
    for (uint32_t k = 0; k < w && !rc; k++) rc = qw_default(r, &c, &t, k, &dflt[k]);
    if (!rc && q->q) { if (!(rc = qn_plan(r, q->q, NULL, NULL))) rc = qx_run(r, q->q, NULL, r->mem, &src); n = src.n; if (!rc && src.w > nc) rc = QR_NO(VU_E_ARG, "%u values for %u columns", src.w, nc); if (!rc && src.w < nc && (q->ncol || r->kind != VDB_POSTGRES)) rc = QR_NO(VU_E_ARG, "%u values for %u columns", src.w, nc); }
    else n = 1;
    if (!rc && !(full = (XVal *)xm_get(r->mem, (n * w + 1) * sizeof *full))) rc = QR_BIG();
    skip = (uint8_t *)edit_xcalloc((size_t)n + 1); want = (uint8_t *)edit_xcalloc((size_t)n + 1); give = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8);
    for (uint32_t k = 0; k < w && !rc; k++) {
        int64_t idn = qw_rule(&t, &t.c.f[k], "identity"); int counts = idn >= 0 && t.ru->d.node[idn].t == WJ_TRUE && qw_whole(&t.c.f[k]);
        for (uint64_t z = 0; z < n && !rc; z++) {
            XVal *o = &full[z * w + k]; const XVal *v = from[k] >= 0 && from[k] < src.w ? &src.v[z * src.w + from[k]] : NULL;
            want[z] = 0;
            if (!v || (v->t == XV_NULL && v->sc == QV_DEFAULT)) { *o = dflt[k]; want[z] = counts; }
            else if (qw_fit(&c, &t.c.f[k], v, o)) rc = c.code;
            else if (counts && r->kind != VDB_POSTGRES) want[z] = o->t == XV_NULL || (r->kind == VDB_MYSQL && o->t == XV_INT && !o->v.i);
        }
        if (!rc && counts) rc = qi_numbers(r, &t, k, full, n, want, &s->last_id);
    }
    if (!rc && q->nret) {
        QSel *z = (QSel *)qr_get(r, sizeof *z); QFrom *f = (QFrom *)qr_get(r, sizeof *f);
        if (!z || !f) rc = QR_BIG();
        else { f->name = q->tab; f->as = q->as; z->from = f; z->nfrom = 1; z->out = q->ret; z->nout = q->nret; if (!(rc = qn_plan(r, z, NULL, NULL))) { pr = (QPlan *)z->plan; if (pr->nagg || pr->nwin) rc = QR_NO(VU_E_ARG, "an aggregate cannot stand in RETURNING"); else qw_named(pr, 0, s); } }
    }
    uint64_t *setrow = NULL, nupd = 0; uint32_t *sat = NULL, *sin = NULL; QItem *it = NULL; XVal *row = NULL;
    /* are the keys there already? In a longer transaction this is asked in any case, else the answer would only come with COMMIT */
    if (!rc && (q->on || !alone) && t.ru->nuniq && n) {
        kc = (uint32_t **)edit_xcalloc(((size_t)t.ru->nuniq + 1) * sizeof *kc); kr = (uint32_t **)edit_xcalloc(((size_t)t.ru->nuniq + 1) * sizeof *kr); kn = (uint32_t *)edit_xcalloc(((size_t)t.ru->nuniq + 1) * 4);
        map = (W5Map *)edit_xcalloc(((size_t)t.ru->nuniq + 1) * sizeof *map); ref = (uint64_t **)edit_xcalloc(((size_t)t.ru->nuniq + 1) * sizeof *ref); cap = (uint64_t *)edit_xcalloc(((size_t)t.ru->nuniq + 1) * 8);
        QSel *z = (QSel *)qr_get(r, sizeof *z); QFrom *f = (QFrom *)qr_get(r, 2 * sizeof *f); uint32_t no = 0, most = q->nset + 2;
        for (uint32_t k = 0; k < t.ru->nuniq; k++) most += t.ru->uniq[k].n;
        QOut *o = (QOut *)qr_get(r, (uint64_t)most * sizeof *o); QName *names = (QName *)qr_get(r, (uint64_t)most * sizeof *names); XE *cols = (XE *)qr_get(r, (uint64_t)most * sizeof *cols);
        if (!z || !f || !o || !names || !cols) rc = QR_BIG();
        for (uint32_t k = 0; k < t.ru->nuniq && !rc; k++) {
            const VNames *u = &t.ru->uniq[k]; uint32_t hit = 0;
            if (q->nkey) { for (uint32_t a = 0; a < u->n; a++) for (uint32_t b = 0; b < q->nkey; b++) hit += qr_same(r, u->c[a], q->key[b]); if (hit != u->n || u->n != q->nkey) continue; }
            kc[nk] = (uint32_t *)edit_xcalloc(((size_t)u->n + 1) * 4); kr[nk] = (uint32_t *)edit_xcalloc(((size_t)u->n + 1) * 4);
            for (uint32_t a = 0; a < u->n; a++) kc[nk][a] = (uint32_t)vu_schema_find(&t.c, u->c[a], strlen(u->c[a]));
            kn[nk] = u->n; w5map_init(&map[nk++]);
        }
        if (!rc && q->nkey && !nk) rc = QR_NO(VU_E_ARG, "ON CONFLICT: there is no unique rule on exactly these columns");
        if (!rc) {
            const char *as = q->as ? q->as : strrchr(q->tab, '.') ? strrchr(q->tab, '.') + 1 : q->tab;
            f[0].name = f[1].name = q->tab; f[0].as = as; f[1].as = q->other ? q->other : "excluded"; f[1].join = QJ_CROSS; f[1].shy = 1;
            z->from = f; z->nfrom = q->on == QO_UPDATE ? 2 : 1; z->out = o;
            if (q->on == QO_UPDATE) { for (; no < q->nset; no++) o[no].e = q->val[no]; if (q->where) o[no++].e = q->where; o[no].star = 1; o[no++].of = as; }
            else for (uint32_t k = 0; k < nk; k++) for (uint32_t a = 0; a < kn[k]; a++) { names[no].col = t.c.f[kc[k][a]].name; cols[no].op = XO_COL; cols[no].at = UINT32_MAX; cols[no].own = &names[no]; o[no].e = &cols[no]; no++; }
            z->nout = no;
            rc = qn_plan(r, z, NULL, NULL);
        }
        if (!rc) {
            po = (QPlan *)z->plan; it = &po->it[0]; it->number = 1;
            if (nk == 1 && n && n <= VK_FEW && (it->want = (const XVal **)qr_get(r, n * sizeof *it->want))) {      /* of the rows that are there only those with a key of the new ones matter */
                it->ask = t.c.f[kc[0][0]].name;
                for (uint64_t k = 0; k < n; k++) if (full[k * w + kc[0][0]].t != XV_NULL) it->want[it->nwant++] = &full[k * w + kc[0][0]];
            }
            if (!(row = (XVal *)qr_get(r, ((uint64_t)po->ncol + 1) * sizeof *row))) rc = QR_BIG(); else if (po->nagg || po->nwin) rc = QR_NO(VU_E_ARG, "an aggregate cannot stand here"); else rc = qx_table(r, po, 0, NULL, r->mem, it);
        }
        for (uint32_t k = 0; k < nk && !rc; k++) {
            for (uint32_t a = 0; a < kn[k]; a++) for (uint32_t z2 = 0; z2 < it->w; z2++) if (!strcmp(it->col[z2], t.c.f[kc[k][a]].name)) kr[k][a] = z2;
            cap[k] = it->rows.n + n + 1; ref[k] = (uint64_t *)edit_xmalloc((size_t)cap[k] * 8);
            for (uint64_t z2 = 0; z2 < it->rows.n; z2++) if (qi_key(it->rows.v + z2 * it->rows.w, kr[k], kn[k], &key)) { int new = 0; uint64_t j = w5map_put(&map[k], key.p, key.n, &new); ref[k][j] = z2; }
        }
        if (!rc) { upd = (XVal **)edit_xcalloc(((size_t)it->rows.n + 1) * sizeof *upd); gone = (uint8_t *)edit_xcalloc((size_t)it->rows.n + 1); setrow = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8); }
        sat = (uint32_t *)edit_xcalloc(((size_t)q->nset + 1) * 4); sin = (uint32_t *)edit_xcalloc(((size_t)q->nset + 1) * 4);
        for (uint32_t k = 0; k < q->nset && !rc; k++) { int64_t x = qw_col_at(r, &t.c, q->set[k]); if (x < 0) { rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", t.name, q->set[k]); break; } sat[k] = (uint32_t)x; for (uint32_t a = 0; a < it->w; a++) if (!strcmp(it->col[a], t.c.f[x].name)) sin[k] = a; }
    }
    for (uint64_t k = 0; k < n && !rc; k++) {
        XVal *mine = full + k * w; uint64_t hit = UINT64_MAX;
        give[k] = QI_MINE | k;
        for (uint32_t a = 0; a < nk && !rc && !skip[k]; a++) {
            if (!qi_key(mine, kc[a], kn[a], &key)) continue;
            int64_t j = w5map_get(&map[a], key.p, key.n);
            if (j < 0) continue;
            uint64_t old = ref[a][j]; int own = old & QI_MINE ? 1 : 0; uint64_t at = old & ~QI_MINE;
            if (own ? skip[at] : gone[at]) continue;
            if (q->on == QO_ERROR) rc = QR_NO(VU_E_EXISTS, "table '%s': %s: a row with the same value of '%s'%s is there already", t.name, !a && t.ru->has_key ? "key" : "unique", t.c.f[kc[a][0]].name, kn[a] > 1 ? " and the other columns" : "");
            else if (q->on == QO_NOTHING) { skip[k] = 1; give[k] = UINT64_MAX; }
            else if (q->on == QO_REPLACE) { if (own) { skip[at] = 1; give[at] = UINT64_MAX; } else gone[at] = 1; s->changed++; }
            else { skip[k] = 1; hit = old; }
        }
        if (rc) break;
        if (hit != UINT64_MAX) {
            uint64_t at = hit & ~QI_MINE; int own = hit & QI_MINE ? 1 : 0;
            if (r->kind == VDB_POSTGRES && (own || upd[at])) { rc = QR_NO(VU_E_DATA, "ON CONFLICT DO UPDATE cannot change a row twice in one command: two of the new rows have the same key"); break; }
            for (uint32_t a = 0; a < it->w; a++) { int64_t x = vu_schema_find(&t.c, it->col[a], strlen(it->col[a])); row[it->base + a] = own ? full[at * w + (uint64_t)x] : upd[at] ? upd[at][a] : it->rows.v[at * it->rows.w + a]; row[po->it[1].base + a] = mine[x]; }
            QFrame f = {po, row, NULL, NULL}; XCtx x = qx_ctx(r, &f, r->mem);
            int go = q->where ? x_true(&x, po->out[q->nset]) : 1;
            if (go < 0) { rc = x.code; break; }
            give[k] = UINT64_MAX;
            if (!go) continue;
            XVal *to = own ? NULL : (XVal *)xm_get(r->mem, ((uint64_t)it->w + 1) * sizeof *to), *got = (XVal *)xm_get(r->mem, ((uint64_t)q->nset + 1) * sizeof *got);
            if ((!to && !own) || !got) { rc = QR_BIG(); break; }
            for (uint32_t a = 0; a < q->nset && !rc; a++) {
                XVal v;
                if (x_eval(&x, po->out[a], &v)) rc = x.code;
                else if (v.t == XV_NULL && v.sc == QV_DEFAULT) got[a] = dflt[sat[a]];
                else if (qw_fit(&x, &t.c.f[sat[a]], &v, &got[a])) rc = x.code;
                if (!rc && r->kind == VDB_MYSQL) row[it->base + sin[a]] = got[a];
            }
            for (uint32_t a = 0; a < q->nset && !rc; a++) row[it->base + sin[a]] = got[a];
            if (own) for (uint32_t a = 0; a < it->w; a++) full[at * w + (uint64_t)vu_schema_find(&t.c, it->col[a], strlen(it->col[a]))] = row[it->base + a];
            else { memcpy(to, row + it->base, it->w * sizeof *to); if (!upd[at]) setrow[nupd++] = at; upd[at] = to; give[k] = at; }
            s->changed += r->kind == VDB_MYSQL ? 2 : 1;
            continue;
        }
        for (uint32_t a = 0; a < nk && !skip[k]; a++) if (qi_key(mine, kc[a], kn[a], &key)) { int new = 0; uint64_t j = w5map_put(&map[a], key.p, key.n, &new); ref[a][j] = QI_MINE | k; }
    }
    if (!rc && pr) {                                                  /* what the rows are now */
        XVal *out = (XVal *)qr_get(r, ((uint64_t)pr->ncol + 1) * sizeof *out); const QItem *z = &pr->it[0];
        if (!out) rc = QR_BIG();
        for (uint64_t k = 0; k < n && !rc; k++) {
            uint64_t g = give[k];
            if (g == UINT64_MAX || (g & QI_MINE && skip[g & ~QI_MINE])) continue;
            for (uint32_t a = 0; a < z->w; a++) {
                if (g & QI_MINE) out[a] = full[(g & ~QI_MINE) * w + (uint64_t)vu_schema_find(&t.c, z->col[a], strlen(z->col[a]))];
                else for (uint32_t b = 0; b < it->w; b++) if (!strcmp(it->col[b], z->col[a])) out[a] = upd[g][b];
            }
            rc = qw_give(r, pr, 0, out, s);
        }
    }
    /* the changes: rows that change, rows that go, new rows. Their numbers all mean the table as it was */
    uint32_t np = it ? it->npart : 0;
    for (uint32_t z = 0; z < np && !rc && (nupd || q->on == QO_REPLACE); z++) {
        uint64_t *no = (uint64_t *)edit_xmalloc((size_t)(it->rows.n + 1) * 8), m = 0;
        if (nupd) {
            XVal *v = (XVal *)xm_get(r->mem, (nupd * q->nset + 1) * sizeof *v);
            if (!v) rc = QR_BIG();
            for (uint64_t k = 0; k < nupd && !rc; k++) if (it->in[setrow[k]] == z) { for (uint32_t a = 0; a < q->nset; a++) v[m * q->nset + a] = upd[setrow[k]][sin[a]]; no[m++] = it->no[setrow[k]]; }
            if (!rc) rc = qw_set(r, q, &t, it->part[z], sat, v, no, m);
        } else {
            for (uint64_t k = 0; k < it->rows.n; k++) if (gone[k] && it->in[k] == z) no[m++] = it->no[k];
            rc = qw_set(r, q, &t, it->part[z], NULL, NULL, no, m);
        }
        free(no);
    }
    if (!rc) {
        uint64_t m = 0;
        for (uint64_t k = 0; k < n; k++) if (!skip[k]) { if (m != k) memcpy(full + m * w, full + k * w, w * sizeof *full); m++; }
        s->changed += m;
        if (m) {
            W5Keep keep = {0}; W5In *in = (W5In *)edit_xcalloc(((size_t)w + 1) * sizeof *in);
            for (uint32_t k = 0; k < w && !rc; k++) rc = qw_in(r, &t, k, full + k, w, m, &in[k], &keep);
            if (!rc && !alone) rc = vt_rows_ok(t.ru, in, w, 0, t.name, r->err, r->errlen);
            W5Op op = {.op = W5OP_APPEND, .in = in, .ncols = w};
            if (!rc) rc = qw_send(r, q, t.db, t.name, &op, 1);
            free(in); w5b_keep_free(&keep);
        }
    }
    for (uint32_t k = 0; k < nk; k++) { w5map_free(&map[k]); free(kc[k]); free(kr[k]); free(ref[k]); }
    free(map); free(kc); free(kr); free(kn); free(ref); free(cap); free(upd); free(gone); free(setrow); free(sat); free(sin); free(key.p);
    free(from); free(skip); free(want); free(give); vu_schema_free(&t.c);
    return rc;
}

/* ================================================================ 8. commands that define, look and manage */

/* the result as a small table of texts */
static int qs_head(QRun *r, VdbResult *s, uint32_t n, const char *const *names) {
    const char **v = (const char **)qr_get(r, ((uint64_t)n + 1) * sizeof *v);
    if (!v) return QR_BIG();
    for (uint32_t k = 0; k < n; k++) v[k] = names[k];
    s->name = v; s->ncol = s->rows.w = n;
    return VU_OK;
}
static XVal *qs_row(QRun *r, VdbResult *s) { if (qr_room(r, r->mem, &s->rows)) return NULL; XVal *v = s->rows.v + s->rows.n++ * s->rows.w; memset(v, 0, s->rows.w * sizeof *v); return v; }
static XVal qs_text(QRun *r, const char *t) { if (!t) return xv_null(); size_t n = strlen(t); char *z = (char *)xm_get(r->mem, n + 1); if (!z) return xv_null(); memcpy(z, t, n + 1); return xv_bytes(XV_TEXT, z, n); }
static XVal qs_node(QRun *r, const WJDoc *d, int64_t x) {
    if (x < 0 || d->node[x].t == WJ_NULL) return xv_null();
    if (d->node[x].t == WJ_INT) return xv_int(d->node[x].v.i);
    char *t; WJBuf b = {0};
    if (d->node[x].t == WJ_STR) t = vj_dup(d, x); else { wj_dump(d, (uint64_t)x, 0, &b); wjb_put(&b, "", 1); t = (char *)b.p; }
    XVal v = qs_text(r, t);
    free(t);
    return v;
}
static void qs_say(VdbResult *s, const char *fmt, ...) { va_list a; size_t n = strlen(s->notice); if (n && n < sizeof s->notice - 3) { strcat(s->notice, "; "); n += 2; } va_start(a, fmt); vsnprintf(s->notice + n, sizeof s->notice - n, fmt, a); va_end(a); }

static const char *qp_text(Qp *p) { sq_next(&p->q); if (p->q.t != SQ_STR) { QP_NO("a text in quotes was expected, not '%.60s'", qp_here(p)); return NULL; } return qp_dup(p, p->q.s.p, p->q.s.n); }
static int64_t qp_whole(Qp *p) { int64_t v = -1; sq_next(&p->q); if (p->q.t != SQ_NUM || !as_int(p->q.s.p, p->q.s.n, &v)) { QP_NO("a whole number was expected, not '%.60s'", qp_here(p)); return -1; } return v; }
static int qp_if(Qp *p, int not) { if (!sq_take(&p->q, "if")) return 0; if ((not && qp_want(p, "not")) || qp_want(p, "exists")) return 0; return 1; }      /* IF [NOT] EXISTS */
static int qp_end(Qp *p, int alone) {                                 /* nothing or a semicolon must follow. alone: and after it nothing at all */
    int semi = 0;
    while (!p->q.bad && sq_take(&p->q, ";")) { semi = 1; if (!alone) return 0; }
    if (p->q.bad) return -1;
    if (sq_next(&p->q) == SQ_END) return p->q.bad ? -1 : 0;
    return QP_NO(semi ? "only one command is allowed here, but another one begins with '%.60s'" : "the command goes on after its end, with '%.60s'", qp_here(p));
}
/* what follows is one command only: known before it is run */
static int qp_alone(const char *sql, uint64_t n, int kind, char *err, size_t errlen) {
    CvIn in; Sq q; int semi = 0;
    memset(&q, 0, sizeof q); cv_mem(&in, sql, n);
    q.in = &in; q.kind = kind; q.max = n + 1; q.err = err; q.errlen = errlen;
    while (sq_next(&q) != SQ_END) { if (q.t == SQ_SIGN && sq_is(&q, ";")) semi = 1; else if (semi) { vu_fail(err, errlen, VU_E_ARG, "only one command is allowed here, but another one begins with '%.60s'", (const char *)q.s.p); q.bad = VU_E_ARG; } }
    free(q.s.p); cv_close(&in);
    return q.bad;
}
/* the database is changed for as long as one command needs it */
static char *qd_enter(QRun *r, const char **name) {
    char *was = r->d->use; const char *dot = strrchr(*name, '.');
    if (!dot) return was;
    size_t n = (size_t)(dot - *name);
    if (!((r->kind == VDB_POSTGRES && n == 6 && !strncmp(*name, "public", 6)) || (r->kind == VDB_SQLITE && n == 4 && !strncasecmp(*name, "main", 4)))) { char *z = (char *)qr_get(r, n + 1); if (z) { memcpy(z, *name, n); r->d->use = z; } }
    *name = dot + 1;
    return was;
}

/* ---- tables */

typedef struct { Cv c; CvIn in; SqDump s; VdbConvert o; } QDef;
static void qd_open(QRun *r, QDef *x, const char *sql, uint64_t n) {   /* the reader of dumps, for one definition */
    memset(x, 0, sizeof *x);
    x->o.kind = r->kind;
    x->c.o = &x->o; x->c.kind = r->kind; x->c.pass = 1; x->c.v = r->d; x->c.batch = 65536; x->c.max_value = 1ull << 30; x->c.max_tables = 4096; x->c.err = r->err; x->c.errlen = r->errlen;
    x->c.db = v9_strdup(r->d->use ? r->d->use : ""); x->c.deflt = v9_strdup(x->c.db);
    cv_mem(&x->in, sql, n); x->in.max = 64ull << 20;
    x->s.c = &x->c;
    Sq *q = &x->s.q;
    q->in = &x->in; q->kind = r->kind; q->max = 1ull << 30; q->err = r->err; q->errlen = r->errlen; q->cond = &x->s.cond;
}
static void qd_close(QDef *x) { free(x->s.raw.p); free(x->s.cond.p); free(x->s.q.s.p); cv_close(&x->in); cv_free(&x->c); }
static uint64_t qd_at(const QDef *x) { const Sq *q = &x->s.q; return x->in.at - (q->back && q->t != SQ_END ? q->s.n : 0); }      /* how much of the text was used: a sign that was read too far is given back */
/* a rule that a dump may lose is an error in a command. An index is only a promise of speed: a notice */
static int qd_lost(QRun *r, const CvTab *t, VdbResult *s) {
    if (!t->lost.n) return VU_OK;
    WJBuf b = {0}; WJDoc d; int rc = VU_OK;
    vu_s(&b, "["); wjb_put(&b, t->lost.p, t->lost.n); vu_s(&b, "]");
    wj_init(&d);
    int64_t x = wj_parse(&d, b.p, b.n); uint64_t c = (uint64_t)x + 1;
    for (uint32_t k = 0; x >= 0 && k < d.node[x].n && !rc; k++, c = wj_next(&d, c)) {
        int64_t w = ov_get(&d, (int64_t)c, "what");
        if (ov_is(&d, w, "an index")) { qs_say(s, "no index was built: this format has none"); continue; }
        char *what = vj_dup(&d, w), *text = vj_dup(&d, ov_get(&d, (int64_t)c, "text"));
        rc = QR_NO(VU_E_UNSUPPORTED, "table '%s': %s: %.200s", t->name, what ? what : "?", text ? text : "");
        free(what); free(text);
    }
    wj_free(&d); free(b.p);
    return rc;
}
static int qd_table(QRun *r, Qp *p, const char *sql, uint64_t n, VdbResult *s) {      /* CREATE TABLE was read */
    int is = qp_if(p, 1), rc;
    const char *name = qp_tab(p);
    if (!name) return p->q.bad;
    Vdb *d = r->d;
    if (sq_take(&p->q, "as") || qp_look(p, "select")) {               /* the types come from the values */
        QSel *q = qp_select(p); QRows o; memset(&o, 0, sizeof o);
        if (!q || qp_end(p, 0)) return p->q.bad;
        if ((rc = vdb_begin(d, 0, r->err, r->errlen))) return rc;
        if (!(rc = qn_plan(r, q, NULL, NULL))) rc = qx_run(r, q, NULL, r->mem, &o);
        { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
        if (rc) return rc;
        const QPlan *pl = (const QPlan *)q->plan;
        QTab t; memset(&t, 0, sizeof t); WJDoc none; wj_init(&none); VRules no; memset(&no, 0, sizeof no); no.d = none; no.root = -1; t.ru = &no;
        W5In *in = (W5In *)edit_xcalloc(((size_t)o.w + 1) * sizeof *in); W5Keep keep = {0};
        for (uint32_t k = 0; k < o.w; k++) {
            VuField *f = vu_field_new(&t.c, (const uint8_t *)pl->name[k], (uint32_t)strlen(pl->name[k]));
            uint32_t seen = 0; int sc = 0;
            for (uint64_t z = 0; z < o.n; z++) { const XVal *v = &o.v[z * o.w + k]; seen |= 1u << v->t; if ((v->t == XV_DEC || v->t == XV_DATE) && v->sc > sc) sc = v->sc; }
            seen &= ~1u; f->nullable = 1;
            const char *y = seen == 1u << XV_BOOL ? "bool" : seen == 1u << XV_INT ? "i8" : seen == 1u << XV_DATE ? "datetime" : seen == 1u << XV_JSON ? "json" : seen == 1u << XV_BYTES ? "vector" : seen && !(seen & ~(1u << XV_INT | 1u << XV_DEC)) && sc <= 18 ? "decimal" : seen && !(seen & ~(1u << XV_INT | 1u << XV_DEC | 1u << XV_FLOAT)) ? "f8" : "text";
            snprintf(f->type, sizeof f->type, "%s", y);
            if (!strcmp(y, "decimal")) f->places = sc; else if (!strcmp(y, "datetime")) f->unit = sc;
        }
        QFrame nf = {NULL, NULL, NULL, NULL}; XCtx c = qx_ctx(r, &nf, r->mem);
        for (uint32_t k = 0; k < o.w && !rc; k++) { for (uint64_t z = 0; z < o.n && !rc; z++) if (qw_fit(&c, &t.c.f[k], &o.v[z * o.w + k], &o.v[z * o.w + k])) rc = c.code; if (!rc) rc = qw_in(r, &t, k, o.v + k, o.w, o.n, &in[k], &keep); }
        char *was = qd_enter(r, &name);
        VdbTable nt = {.name = name, .cols = in, .ncols = o.w, .storage = o.n < 65536 ? "{\"layout\":\"contiguous\"}" : "{\"layout\":\"chunked\"}"};
        nt.block.form = VDB_SQL;
        if (!rc) rc = vdb_create(d, &nt, r->err, r->errlen);
        d->use = was;
        if (rc == VU_E_EXISTS && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "table '%s' is there already", name); } else if (!rc) s->changed = o.n;
        free(in); w5b_keep_free(&keep); vu_schema_free(&t.c); wj_free(&none);
        return rc;
    }
    const char *tab = name; char *was = qd_enter(r, &tab);
    QDef x; qd_open(r, &x, sql + p->base, n - p->base);
    sq_next(&x.s.q);                                                  /* CREATE */
    sq_next(&x.s.q);                                                  /* TABLE */
    rc = sq_create_table(&x.s);
    if (rc == 1) rc = QR_NO(VU_E_ARG, "'(' was expected after the name of the table");
    if (!rc) rc = x.s.q.bad;
    if (!rc) {
        CvTab *t = &x.c.t[0];
        if (!(rc = qd_lost(r, t, s))) {
            W5Keep keep = {0}; WJBuf b = {0};
            W5In *in = (W5In *)edit_xcalloc(((size_t)t->n + 1) * sizeof *in);
            for (uint32_t k = 0; k < t->n && !rc; k++) if (t->c[k].how == CC_SKIP) rc = QR_NO(VU_E_UNSUPPORTED, "column '%s': computed columns are not supported", t->c[k].f.name);
            VdbTable nt = {.name = tab, .cols = in, .ncols = (uint32_t)cv_cols(t, 0, in, &keep), .storage = "{\"layout\":\"chunked\"}"};
            cv_body(t, 1, 1, 1, &b);
            nt.block.form = VDB_SQL; nt.block.body = (char *)b.p; nt.block.len = b.n;
            if (!rc) rc = vdb_create(d, &nt, r->err, r->errlen);
            if (rc == VU_E_EXISTS && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "table '%s' is there already", tab); }
            w5b_keep_free(&keep); free(in); free(b.p);
        }
    }
    p->in.at = p->base + qd_at(&x); p->q.back = 0;
    d->use = was;
    qd_close(&x);
    return rc;
}
/* one member of the rules gets another value; val NULL takes it out */
static void qd_put(WJBuf *body, const char *key, const char *val, uint64_t n) { WJBuf o = {0}; vj_set(body->p, body->n, key, val, n, &o); free(body->p); *body = o; }
static void qd_more(WJBuf *body, const char *key, const WJBuf *items) {      /* a list gets more items */
    WJDoc d; WJBuf l = {0}, all = {0};
    if (!items->n) return;
    wj_init(&d);
    int64_t x = wj_parse(&d, body->p, body->n), v = ov_get(&d, x, key);
    if (v >= 0 && d.node[v].t == WJ_ARR && d.node[v].n) { wj_dump(&d, (uint64_t)v, 0, &l); wjb_put(&all, l.p, l.n - 1); vu_s(&all, ","); } else vu_s(&all, "[");
    wjb_put(&all, items->p, items->n); vu_s(&all, "]");
    wj_free(&d);
    qd_put(body, key, (const char *)all.p, all.n);
    free(l.p); free(all.p);
}
static void qd_col(WJBuf *body, const char *col, const char *key, const char *val, uint64_t n) {      /* columns.col.key; key NULL: everything said about the column, val as an object */
    WJDoc d; WJBuf cols = {0}, one = {0}, a = {0}, b = {0};
    wj_init(&d);
    int64_t x = wj_parse(&d, body->p, body->n), c = ov_get(&d, x, "columns"), v = c >= 0 ? ov_get(&d, c, col) : -1;
    if (c >= 0) wj_dump(&d, (uint64_t)c, 0, &cols); else vu_s(&cols, "{}");
    if (v >= 0) wj_dump(&d, (uint64_t)v, 0, &one); else vu_s(&one, "{}");
    wj_free(&d);
    if (key) vj_set(one.p, one.n, key, val, n, &a);
    if (key) vj_set(cols.p, cols.n, col, (const char *)a.p, a.n, &b); else vj_set(cols.p, cols.n, col, val, n, &b);
    qd_put(body, "columns", (const char *)b.p, b.n);
    free(cols.p); free(one.p); free(a.p); free(b.p);
}
/* a table without rows: its columns are only said in its head. add: one more; drop, to: this one goes or gets that name. 1: it has rows */
static int qd_declare(QRun *r, const char *tab, const VuField *add, const char *drop, const char *to) {
    Vdb *d = r->d; W5Lock l; VrDb *b; VrTab *t; VuSchema c = {0}, o = {0}; int had = 0;
    char *err = r->err; size_t errlen = r->errlen;
    int rc = vd_enter(d, 1, &l, err, errlen);
    if (rc) return rc;
    if (!(rc = vd_tab(d, vt_tx->r, tab, &b, &t, err, errlen)) && !t->nseg && !vt_has_parts(b, t) && !(rc = vt_fields(d->file, vt_tx->r, b, t, &c, err, errlen))) {
        for (uint32_t k = 0; k < c.n; k++) {
            if (drop && !strcmp(c.f[k].name, drop)) { had = 1; if (!to) continue; }
            VuField *f = vu_field_new(&o, (const uint8_t *)(drop && !strcmp(c.f[k].name, drop) ? to : c.f[k].name), (uint32_t)strlen(drop && !strcmp(c.f[k].name, drop) ? to : c.f[k].name));
            memcpy(f->type, c.f[k].type, sizeof f->type); f->unit = c.f[k].unit; f->places = c.f[k].places; f->nullable = 1;
        }
        if (add) { VuField *f = vu_field_new(&o, (const uint8_t *)add->name, add->name_len); memcpy(f->type, add->type, sizeof f->type); f->unit = add->unit; f->places = add->places; f->nullable = 1; }
        if (drop && !had) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", tab, drop);
        else if (!o.n) rc = QR_NO(VU_E_ARG, "a table keeps at least one column");
        if (!rc) { vt_declare(t, &o); vt_touch(vt_tx, b, t); }
        vu_schema_free(&c); vu_schema_free(&o);
        return vd_leave(d, &l, rc, err, errlen);
    }
    rc = vd_leave(d, &l, rc, err, errlen);
    return rc ? rc : 1;
}
static int qd_rules(QRun *r, const char *tab, const WJBuf *body, VdbBlock *b) { VdbBlock n = *b; n.body = (char *)body->p; n.len = body->n; return vdb_alter(r->d, tab, &n, b->version, r->err, r->errlen); }
static int qd_alter(QRun *r, Qp *p, const char *sql, uint64_t n, VdbResult *s) {      /* ALTER TABLE was read */
    Vdb *d = r->d; Sq *q = &p->q;
    int is = qp_if(p, 0), rc = VU_OK, done = 0;
    sq_take(q, "only");
    const char *name = qp_tab(p), *a, *b;
    if (!name) return p->q.bad;
    char *was = qd_enter(r, &name);
    VdbBlock k; WJBuf body = {0}; QDef x; memset(&x, 0, sizeof x); int open = 0;
    memset(&k, 0, sizeof k);
    if ((rc = vdb_block(d, name, &k, r->err, r->errlen))) { d->use = was; if (is && rc == VU_E_NOTFOUND) { while (sq_next(q) != SQ_END && !sq_is(q, ";")) {} q->back = 1; r->err[0] = 0; qs_say(s, "there is no table '%s'", name); return VU_OK; } return rc; }
    if (k.len) wjb_put(&body, k.body, k.len); else vu_s(&body, "{}");
    if (sq_take(q, "rename")) {
        if (sq_take(q, "to") || sq_take(q, "as")) { if ((a = qp_name(p)) && !qp_end(p, 0)) rc = vdb_rename(d, name, a, r->err, r->errlen); done = 1; }
        else {
            sq_take(q, "column");
            if ((a = qp_name(p)) && !qp_want(p, "to") && (b = qp_name(p)) && !qp_end(p, 0)) {
                rc = vdb_rename_column(d, name, a, b, r->err, r->errlen);
            }
            done = 1;
        }
    } else if (sq_take(q, "drop")) {
        done = 1;
        if (sq_take(q, "primary")) { if (!qp_want(p, "key") && !qp_end(p, 0)) { qd_put(&body, "key", NULL, 0); rc = qd_rules(r, name, &body, &k); } }
        else if (sq_take(q, "constraint") || sq_take(q, "check")) {
            if ((a = qp_name(p)) && !qp_end(p, 0)) {                  /* only tests and foreign keys have kept their names */
                WJDoc j; wj_init(&j); int hit = 0;
                int64_t o = wj_parse(&j, body.p, body.n), c = ov_get(&j, o, "checks");
                WJBuf l = {0}; vu_s(&l, "[");
                uint64_t y = (uint64_t)c + 1;
                for (uint32_t z = 0; c >= 0 && z < j.node[c].n; z++, y = wj_next(&j, y)) { if (ov_is(&j, ov_get(&j, (int64_t)y, "name"), a)) { hit = 1; continue; } if (l.n > 1) vu_s(&l, ","); wj_dump(&j, y, 0, &l); }
                vu_s(&l, "]"); wj_free(&j);
                if (!hit) rc = QR_NO(VU_E_NOTFOUND, "table '%s' has no check '%s' (names of keys and foreign keys are not kept)", name, a);
                else { qd_put(&body, "checks", (const char *)l.p, l.n); rc = qd_rules(r, name, &body, &k); }
                free(l.p);
            }
        } else {
            sq_take(q, "column");
            int may = qp_if(p, 0);
            if ((a = qp_name(p)) && (sq_take(q, "restrict"), !qp_end(p, 0))) {
                WJBuf old = {0}; wjb_put(&old, body.p, body.n);
                WJDoc j; wj_init(&j); int64_t c = ov_get(&j, wj_parse(&j, body.p, body.n), "columns"); int said = c >= 0 && ov_get(&j, c, a) >= 0; wj_free(&j);
                if (said) { qd_col(&body, a, NULL, NULL, 0); rc = qd_rules(r, name, &body, &k); }
                if (!rc && (rc = qd_declare(r, name, NULL, a, NULL)) == 1) { char *at = vdb_address(d->file, d->use, name); W5Write w; w5_write_defaults(&w); vt_code = 0; rc = w5_drop_columns(at, &a, 1, &w, r->err, r->errlen) ? vu_classify(0, r->err) : VU_OK; free(at); }
                if (rc && said) { VdbBlock m; char e[300]; if (!vdb_block(d, name, &m, e, sizeof e)) { m.version = 0; char *mb = m.body; m.body = (char *)old.p; m.len = old.n; vdb_alter(d, name, &m, 0, e, sizeof e); m.body = mb; vdb_block_free(&m); } }      /* as it was */
                if (rc && may && strstr(r->err, "no column")) { rc = VU_OK; r->err[0] = 0; }
                free(old.p);
            }
        }
    } else if (sq_take(q, "alter")) {
        done = 1;
        sq_take(q, "column");
        if ((a = qp_name(p))) {
            int set = sq_take(q, "set");
            if (!set && qp_want(p, "drop")) {}
            else if (sq_take(q, "not")) { if (!qp_want(p, "null") && !qp_end(p, 0)) { qd_col(&body, a, "not_null", set ? "true" : NULL, set ? 4 : 0); rc = qd_rules(r, name, &body, &k); } }
            else if (!qp_want(p, "default")) {
                if (!set) { if (!qp_end(p, 0)) { qd_col(&body, a, "default", NULL, 0); rc = qd_rules(r, name, &body, &k); } }
                else {                                                /* the reader of dumps knows which defaults can be kept */
                    QTab t; int64_t c;
                    if (!(rc = vdb_begin(d, 0, r->err, r->errlen))) { if (!(rc = qw_tab(r, name, &t))) { if ((c = qw_col_at(r, &t.c, a)) < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", name, a); } char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
                    if (!rc) {
                        qd_open(r, &x, sql + p->in.at, n - p->in.at); open = 1;
                        CvTab *z = cv_new_tab(&x.c, name); CvCol *f = cv_new_col(z, a, t.c.f[c].type, 0);
                        f->f.unit = t.c.f[c].unit; f->f.places = t.c.f[c].places;
                        sq_default(&x.s, z, f);
                        p->in.at += qd_at(&x); q->back = 0;
                        if (!(rc = x.s.q.bad) && !(rc = qd_lost(r, z, s)) && !qp_end(p, 0)) { if (f->dflt.n) qd_col(&body, a, "default", (const char *)f->dflt.p, f->dflt.n); else qd_col(&body, a, "default", NULL, 0); rc = qd_rules(r, name, &body, &k); }
                        vu_schema_free(&t.c);
                    }
                }
            }
        }
    } else if (sq_take(q, "add")) {
        done = 1;
        int col = sq_take(q, "column"), may = qp_if(p, 1);
        if (!p->q.bad) {
            sq_next(q); uint64_t at = p->in.at - (q->t == SQ_NAME ? q->s.n + 2 : q->s.n);
            qd_open(r, &x, sql + at, n - at); open = 1;
            CvTab *t = cv_new_tab(&x.c, name);
            int rule = !col && sq_rule(&x.s, t);
            if (!rule && !x.s.q.bad) sq_column(&x.s, t);
            p->in.at = at + qd_at(&x); q->back = 0;
            if (!(rc = x.s.q.bad) && !(rc = qd_lost(r, t, s)) && !qp_end(p, 0)) {
                VuField *f = rule ? NULL : &t->c[0].f; int added = 0;
                if (rule && t->key.n) { WJDoc j; wj_init(&j); if (ov_get(&j, wj_parse(&j, body.p, body.n), "key") >= 0) rc = QR_NO(VU_E_EXISTS, "table '%s' has a primary key already", name); else qd_put(&body, "key", (const char *)t->key.p, t->key.n); wj_free(&j); }
                if (f) {
                    VuSchema now = {0}; W5Keep keep = {0}; W5In in; WJDoc j; wj_init(&j);
                    if (t->c[0].how == CC_SKIP) rc = QR_NO(VU_E_UNSUPPORTED, "computed columns are not supported");
                    if (!rc && t->key.n) rc = QR_NO(VU_E_UNSUPPORTED, "a new column cannot be the primary key");
                    QTab old; int there = 0;
                    if (!rc && !(rc = vdb_begin(d, 0, r->err, r->errlen))) { if (!(rc = qw_tab(r, name, &old))) { there = qw_col_at(r, &old.c, f->name) >= 0; vu_schema_free(&old.c); } char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
                    if (!rc && there) { if (may) { qs_say(s, "column '%s' is there already", f->name); f = NULL; } else rc = QR_NO(VU_E_EXISTS, "table '%s' has a column '%s' already", name, f->name); }
                    if (!rc && f && (rc = qd_declare(r, name, f, NULL, NULL)) == 1) {
                        int64_t rows = vdb_rows(d, name, r->err, r->errlen), v = t->c[0].dflt.n ? wj_parse(&j, t->c[0].dflt.p, t->c[0].dflt.n) : -1;
                        rc = rows < 0 ? (int)rows : VU_OK;
                        if (!rc && t->c[0].not_null && v < 0) rc = QR_NO(VU_E_DATA, "column '%s' cannot be NOT NULL without a default: the table has rows", f->name);
                        if (!rc) rc = vd_fill(f, &j, v, (uint64_t)rows, &in, &keep, r->err, r->errlen);
                        if (!rc) { char *ad = vdb_address(d->file, d->use, name); W5Write w; w5_write_defaults(&w); vt_code = 0; if (w5_append_columns(ad, &in, 1, &w, NULL, r->err, r->errlen)) rc = vu_classify(0, r->err); free(ad); }
                    }
                    added = !rc && f;
                    w5b_keep_free(&keep); wj_free(&j); vu_schema_free(&now);
                }
                if (!rc && (rule || f)) {
                    WJBuf said = {0};
                    qd_more(&body, "unique", &t->uniq); qd_more(&body, "foreign", &t->fk); qd_more(&body, "checks", &t->check);
                    for (uint32_t z = 0; rule && z < t->nwant.n; z++) qd_col(&body, t->nwant.c[z], "not_null", "true", 4);
                    if (f) { WJDoc j; wj_init(&j); cv_body(t, 0, 0, 0, &said); int64_t c = ov_get(&j, wj_parse(&j, said.p, said.n), "columns"), o = c >= 0 ? ov_get(&j, c, f->name) : -1; WJBuf one = {0}; if (o >= 0) { wj_dump(&j, (uint64_t)o, 0, &one); qd_col(&body, f->name, NULL, (const char *)one.p, one.n); } free(one.p); wj_free(&j); }
                    free(said.p);
                    rc = qd_rules(r, name, &body, &k);
                    if (rc && added) { char e[300]; if (qd_declare(r, name, NULL, f->name, NULL) == 1) { char *ad = vdb_address(d->file, d->use, name); W5Write w; w5_write_defaults(&w); const char *g = f->name; w5_drop_columns(ad, &g, 1, &w, e, sizeof e); free(ad); } }
                }
            }
        }
    }
    if (!done) QP_NOT("this form of ALTER TABLE");
    if (!rc) rc = p->q.bad;
    if (open) qd_close(&x);
    d->use = was; vdb_block_free(&k); free(body.p);
    return rc;
}
/* CREATE UNIQUE INDEX is a rule; any other index only gets a notice */
static int qd_index(QRun *r, Qp *p, int uniq, VdbResult *s) {
    Sq *q = &p->q;
    if (sq_take(q, "concurrently")) {}
    qp_if(p, 1);
    if (!qp_look(p, "on") && !qp_name(p)) return p->q.bad;
    if (qp_want(p, "on")) return p->q.bad;
    const char *tab = qp_tab(p), **c = NULL; uint32_t nc = 0;
    if (!tab) return p->q.bad;
    if (sq_take(q, "using") && !qp_name(p)) return p->q.bad;
    if (!uniq) {
        if (qp_want(p, "(")) return p->q.bad;
        sq_skip(q);
        while (sq_next(q) != SQ_END && !sq_is(q, ";")) {}
        q->back = 1;
        char *was = qd_enter(r, &tab); int64_t rows = vdb_rows(r->d, tab, r->err, r->errlen); r->d->use = was;
        if (rows < 0) return (int)rows;
        qs_say(s, "no index was built: this format has none");
        return VU_OK;
    }
    if (qp_names(p, &c, &nc)) return p->q.bad;
    if (qp_look(p, "where")) { QP_NOT("a unique rule for some rows only"); return p->q.bad; }
    if (qp_end(p, 0)) return p->q.bad;
    char *was = qd_enter(r, &tab); VdbBlock k; WJBuf body = {0}, one = {0};
    int rc = vdb_block(r->d, tab, &k, r->err, r->errlen);
    if (!rc) {
        if (k.len) wjb_put(&body, k.body, k.len); else vu_s(&body, "{}");
        vu_s(&one, "["); for (uint32_t z = 0; z < nc; z++) { if (z) vu_s(&one, ","); vu_q(&one, c[z]); } vu_s(&one, "]");
        qd_more(&body, "unique", &one);
        rc = qd_rules(r, tab, &body, &k);
        if (!rc) qs_say(s, "kept as a unique rule of the table, without an index");
        vdb_block_free(&k);
    }
    free(body.p); free(one.p); r->d->use = was;
    return rc;
}

/* ---- versions */

static int qd_view(QRun *r, Qp *p, const char *sql, int drop, int over, VdbResult *s) {      /* CREATE [OR REPLACE] VIEW and DROP VIEW were read */
    int is = qp_if(p, !drop), rc, stale; const char *name = qp_tab(p), **c = NULL; uint32_t nc = 0; Vdb *d = r->d; WJBuf note = {0}, all = {0}, one = {0};
    if (!name) return p->q.bad;
    char *was = qd_enter(r, &name);
    uint64_t at = 0;
    if (!drop) {
        if (qp_look(p, "(") && qp_names(p, &c, &nc)) { d->use = was; return p->q.bad; }
        if (qp_want(p, "as")) { d->use = was; return p->q.bad; }
        at = p->in.at;
        QSel *q = qp_select(p);
        uint64_t end = p->in.at - (p->q.back && p->q.t != SQ_END ? p->q.s.n : 0);
        if (!q || qp_end(p, 0) || p->nparam) { d->use = was; return p->q.bad ? p->q.bad : QR_NO(VU_E_ARG, "a view has no parameters"); }
        if (!(rc = vdb_begin(d, 1, r->err, r->errlen))) {              /* can it be planned? The writers' lock stays until the list of views is written */
            VrDb *b; VrTab *t;
            if (vr_need(d->was, d->use, name, &b, &t, r->err, r->errlen) == VU_OK) rc = QR_NO(VU_E_EXISTS, "there is a table '%s' already", name);
            if (!rc) rc = qn_plan(r, q, NULL, NULL);
            if (!rc && nc > ((const QPlan *)q->plan)->nout) rc = QR_NO(VU_E_ARG, "view '%s' has %u columns, not %u", name, ((const QPlan *)q->plan)->nout, nc);
        }
        vu_s(&one, "{\"style\":"); vu_q(&one, r->kind == VDB_POSTGRES ? "postgres" : r->kind == VDB_MYSQL ? "mysql" : "sqlite"); vu_s(&one, ",\"sql\":"); wj_quote((const uint8_t *)sql + at, end - at, 0, &one);
        if (nc) { vu_s(&one, ",\"columns\":["); for (uint32_t k = 0; k < nc; k++) { if (k) vu_s(&one, ","); vu_q(&one, c[k]); } vu_s(&one, "]"); }
        vu_s(&one, "}");
    } else rc = qp_end(p, 0) ? p->q.bad : vdb_begin(d, 1, r->err, r->errlen);
    if (!rc && (rc = vdb_note_get(d, NULL, &note, &stale, r->err, r->errlen)) >= 0) {
        WJDoc j; wj_init(&j);
        if (!rc) vu_s(&note, "{}");
        rc = VU_OK;
        int64_t vs = ov_get(&j, wj_parse(&j, note.p, note.n), "views"); int there = vs >= 0 && ov_get(&j, vs, name) >= 0;
        if (there != drop && !over) { if (is) qs_say(s, drop ? "there is no view '%s'" : "view '%s' is there already", name); else rc = drop ? QR_NO(VU_E_NOTFOUND, "there is no view '%s'", name) : QR_NO(VU_E_EXISTS, "there is a view '%s' already", name); }
        else {
            WJBuf v = {0}; if (vs >= 0) wj_dump(&j, (uint64_t)vs, 0, &v); else vu_s(&v, "{}");
            vj_set(v.p, v.n, name, drop ? NULL : (const char *)one.p, one.n, &all);
            qd_put(&note, "views", (const char *)all.p, all.n); wjb_put(&note, "", 1);
            rc = vdb_note_set(d, NULL, (const char *)note.p, r->err, r->errlen);
            free(v.p);
        }
        wj_free(&j);
    }
    if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    free(note.p); free(all.p); free(one.p); d->use = was;
    return rc;
}
static int qp_pred(Qp *p, QTab *t, QRun *r, W5ScopeTest **v, uint32_t *n) {      /* a = 1 AND b IS NULL ..: the tests a scope can keep */
    do {
        if (qp_more(p, v, *n, sizeof **v)) return -1;
        W5ScopeTest *o = &(*v)[(*n)++];
        memset(o, 0, sizeof *o);
        const char *c = qp_name(p); int64_t at;
        if (!c) return -1;
        if ((at = qw_col_at(r, &t->c, c)) < 0) return QP_NO("table '%s' has no column '%s'", t->name, c);
        o->col = qp_dup(p, t->c.f[at].name, t->c.f[at].name_len);
        if (sq_take(&p->q, "is")) { o->op = 7; if (sq_take(&p->q, "not")) o->op = 8; if (qp_want(p, "null")) return -1; continue; }
        static const char *const w[] = {"=", "<>", "<", "<=", ">", ">=", "between"};
        sq_next(&p->q); int hit = -1;
        for (int k = 0; k < 7; k++) if (sq_is(&p->q, w[k])) hit = k;
        if (sq_is(&p->q, "!=")) hit = 1;
        if (hit < 0) return QP_NO("a scope knows = <> < <= > >= BETWEEN and IS NULL, not '%.60s'", qp_here(p));
        o->op = (uint8_t)hit;
        for (int k = 0; k < (hit == 6 ? 2 : 1); k++) {
            if (k && qp_want(p, "and")) return -1;
            int neg = sq_take(&p->q, "-");
            sq_next(&p->q);
            if (p->q.t != SQ_NUM && (neg || p->q.t != SQ_STR)) return QP_NO("a scope compares with a number or a text, not '%.60s'", qp_here(p));
            char *z = (char *)qp_get(p, p->q.s.n + 2);
            if (!z) return -1;
            if (neg) *z = '-';
            memcpy(z + neg, p->q.s.p, (size_t)p->q.s.n);
            if (k) { o->val2 = (const uint8_t *)z; o->val2_len = p->q.s.n + (uint64_t)neg; } else { o->val = (const uint8_t *)z; o->val_len = p->q.s.n + (uint64_t)neg; }
        }
    } while (sq_take(&p->q, "and"));
    return p->q.bad ? -1 : 0;
}
static int qd_versions(QRun *r, Qp *p, int what, VdbResult *s) {      /* 1 SHOW VERSIONS FROM, 2 DIFF TABLE, 3 RESTORE TABLE, 4 DROP VERSIONS OF, 5 CREATE SCOPE, 6 DROP SCOPE, 7 SHOW SCOPES FROM */
    const char *scope = NULL, *tab; int64_t a = 0, b = 0; int rc = VU_OK; Vdb *d = r->d;
    W5ScopePart part; memset(&part, 0, sizeof part); W5ScopeTest *test = NULL;
    if (what >= 5 && what <= 6 && (!(scope = qp_name(p)) || qp_want(p, "on"))) return p->q.bad;
    if (!(tab = qp_tab(p))) return p->q.bad;
    if (what == 2) { if (qp_want(p, "from") || (sq_take(&p->q, "version"), (a = qp_whole(p)) < 0)) return p->q.bad; if (sq_take(&p->q, "to")) { sq_take(&p->q, "version"); if ((b = qp_whole(p)) < 0) return p->q.bad; } }
    if (what == 3) { if (qp_want(p, "to") || qp_want(p, "version") || (a = qp_whole(p)) < 0) return p->q.bad; }
    if (what == 4) { a = INT64_MAX; if (sq_take(&p->q, "before") && (a = qp_whole(p)) < 0) return p->q.bad; }
    if ((what == 2 || what == 3) && sq_take(&p->q, "scope") && !(scope = qp_name(p))) return p->q.bad;
    if (d->in) return QR_NO(VU_E_ARG, "this cannot be done inside a transaction");
    char *was = qd_enter(r, &tab);
    if (what == 5) {
        QTab t; const char **c = NULL; uint32_t nc = 0;
        if (!(rc = vdb_begin(d, 0, r->err, r->errlen))) {
            if (!(rc = qw_tab(r, tab, &t))) {
                if (qp_look(p, "(") && !qp_names(p, &c, &nc)) for (uint32_t k = 0; k < nc && !rc; k++) if (qw_col_at(r, &t.c, c[k]) < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", tab, c[k]);
                if (!rc && sq_take(&p->q, "where")) qp_pred(p, &t, r, &test, &part.ntests);
                part.cols = c; part.ncols = nc; part.tests = test;
                vu_schema_free(&t.c);
            }
            char e[8]; vdb_rollback(d, NULL, e, sizeof e);
        }
    }
    if (!rc && qp_end(p, 0)) rc = p->q.bad;
    int64_t have = rc ? 0 : vdb_rows(d, tab, r->err, r->errlen);
    if (have < 0) rc = (int)have;
    if (rc) { d->use = was; return rc; }
    char *at = vdb_address(d->file, d->use, tab); W5Write w; w5_write_defaults(&w); WJBuf o = {0};
    int bad = 0;
    vt_code = 0; vt_leased = d->leased;
    if (what == 1) {
        static const char *const h[] = {"version", "time", "rows", "bytes", "what", "label", "scope", "pending"};
        W5VersionInfo *v; uint32_t n;
        if (!(bad = w5_versions(at, &v, &n, r->err, r->errlen))) {
            rc = qs_head(r, s, 8, h);
            for (uint32_t k = 0; k < n && !rc; k++) { XVal *x = qs_row(r, s); if (!x) { rc = VU_E_LIMIT; break; } x[0] = xv_int((int64_t)v[k].version); x[1].t = XV_DATE; x[1].sc = 7; x[1].v.i = v[k].time; x[2] = xv_int((int64_t)v[k].rows); x[3] = xv_int((int64_t)v[k].bytes); x[4] = qs_text(r, v[k].what); x[5] = qs_text(r, v[k].label); x[6] = qs_text(r, v[k].scope); x[7] = xv_int(v[k].pending); }
            w5_versions_free(v, n);
        }
    } else if (what == 2) { static const char *const h[] = {"diff"}; if (!(bad = w5_diff(at, (uint64_t)a, (uint64_t)b, scope, &o, r->err, r->errlen)) && !(rc = qs_head(r, s, 1, h))) { XVal *x = qs_row(r, s); XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if (!x || xv_copy(&c, XV_JSON, o.p, o.n, x)) rc = VU_E_LIMIT; } }
    else if (what == 3) bad = w5_restore(at, (uint64_t)a, scope, &w, r->err, r->errlen);
    else if (what == 4) bad = w5_versions_drop(at, (uint64_t)a, &w, r->err, r->errlen);
    else if (what == 5) { W5Scope sc = {&part, 1}; bad = w5_scope_save(at, scope, &sc, r->err, r->errlen); }
    else if (what == 6) bad = w5_scope_drop(at, scope, r->err, r->errlen);
    else { static const char *const h[] = {"scopes"}; if (!(bad = w5_scopes(at, &o, r->err, r->errlen)) && !(rc = qs_head(r, s, 1, h))) { XVal *x = qs_row(r, s); XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if (!x || xv_copy(&c, XV_JSON, o.p, o.n, x)) rc = VU_E_LIMIT; } }
    vt_leased = 0;
    if (bad) rc = vt_code ? vt_code : vu_classify(0, r->err);
    free(at); free(o.p); d->use = was;
    return rc;
}

/* ---- looking */

static const char *qd_type(int kind, const VuField *f, const char *src) {
    static const char *const m[][4] = {{"i1", "smallint", "tinyint", "INTEGER"}, {"i2", "smallint", "smallint", "INTEGER"}, {"i4", "integer", "int", "INTEGER"}, {"i8", "bigint", "bigint", "INTEGER"}, {"u1", "smallint", "tinyint unsigned", "INTEGER"},
        {"u2", "integer", "smallint unsigned", "INTEGER"}, {"u4", "bigint", "int unsigned", "INTEGER"}, {"u8", "numeric", "bigint unsigned", "INTEGER"}, {"f2", "real", "float", "REAL"}, {"f4", "real", "float", "REAL"}, {"f8", "double precision", "double", "REAL"},
        {"bool", "boolean", "tinyint(1)", "INTEGER"}, {"text", "text", "longtext", "TEXT"}, {"char", "text", "char(1)", "TEXT"}, {"json", "json", "json", "TEXT"}, {"vector", "bytea", "longblob", "BLOB"}, {"decimal", "numeric", "decimal", "NUMERIC"}};
    if (src) return src;
    if (!strcmp(f->type, "datetime")) return f->unit <= 3 ? (kind == VDB_SQLITE ? "TEXT" : "date") : kind == VDB_POSTGRES ? "timestamp" : kind == VDB_MYSQL ? "datetime" : "TEXT";
    for (size_t k = 0; k < sizeof m / sizeof *m; k++) if (!strcmp(m[k][0], f->type)) return m[k][kind == VDB_POSTGRES ? 1 : kind == VDB_MYSQL ? 2 : 3];
    return f->type;
}
static int qd_columns(QRun *r, const char *tab, VdbResult *s) {       /* DESCRIBE, SHOW COLUMNS, PRAGMA table_info */
    static const char *const my[] = {"Field", "Type", "Null", "Key", "Default", "Extra"}, *const lite[] = {"cid", "name", "type", "notnull", "dflt_value", "pk"};
    QTab t; int mine = !r->d->in, rc = mine ? vdb_begin(r->d, 0, r->err, r->errlen) : VU_OK;
    if (rc) return rc;
    if (!(rc = qw_tab(r, tab, &t))) {
        const WJDoc *d = &t.ru->d; int li = r->kind == VDB_SQLITE;
        rc = qs_head(r, s, 6, li ? lite : my);
        for (uint32_t k = 0; k < t.c.n && !rc; k++) {
            const VuField *f = &t.c.f[k]; XVal *x = qs_row(r, s); int nn = 0, key = 0, uq = 0;
            if (!x) { rc = VU_E_LIMIT; break; }
            char *src = vj_dup(d, qw_rule(&t, f, "source"));
            int64_t q = qw_rule(&t, f, "not_null"), id = qw_rule(&t, f, "identity");
            nn = q >= 0 && d->node[q].t == WJ_TRUE;
            for (uint32_t z = 0; z < t.ru->nuniq; z++) for (uint32_t y = 0; y < t.ru->uniq[z].n; y++) if (!strcmp(t.ru->uniq[z].c[y], f->name)) { if (!z && t.ru->has_key) key = (int)y + 1; else if (t.ru->uniq[z].n == 1) uq = 1; }
            XVal df = qs_node(r, d, qw_rule(&t, f, "default")), ty = qs_text(r, qd_type(r->kind, f, src));
            if (li) { x[0] = xv_int(k); x[1] = qs_text(r, f->name); x[2] = ty; x[3] = xv_int(nn); x[4] = df; x[5] = xv_int(key); }
            else { x[0] = qs_text(r, f->name); x[1] = ty; x[2] = qs_text(r, nn || key ? "NO" : "YES"); x[3] = qs_text(r, key ? "PRI" : uq ? "UNI" : ""); x[4] = df; x[5] = qs_text(r, id >= 0 ? "auto_increment" : ""); }
            free(src);
        }
        vu_schema_free(&t.c);
    }
    if (mine) { char e[8]; vdb_rollback(r->d, NULL, e, sizeof e); }
    return rc;
}
static int qs_order(const void *a, const void *b) { return strcmp((const char *)((const XVal *)a)->v.p, (const char *)((const XVal *)b)->v.p); }
static int qd_list(QRun *r, int dbs, const char *head, VdbResult *s) {      /* the names of databases or tables */
    WJBuf b = {0}; WJDoc d;
    int rc = dbs ? vdb_db_list(r->d, &b, r->err, r->errlen) : vdb_tables(r->d, &b, r->err, r->errlen);
    wj_init(&d);
    if (!rc) rc = qs_head(r, s, 1, &head);
    int64_t x = rc ? -1 : wj_parse(&d, b.p, b.n); uint64_t c = (uint64_t)x + 1;
    for (uint32_t k = 0; x >= 0 && k < d.node[x].n && !rc; k++, c = wj_next(&d, c)) { XVal *v = qs_row(r, s); if (!v) rc = VU_E_LIMIT; else *v = qs_node(r, &d, ov_get(&d, (int64_t)c, "name")); }
    if (!rc && !dbs) {                                                /* the views too */
        WJBuf n = {0}; WJDoc j; uint64_t *kk = NULL, *vv = NULL; char e[300]; wj_init(&j);
        int64_t v = vdb_note_get(r->d, NULL, &n, NULL, e, sizeof e) == 1 ? ov_get(&j, wj_parse(&j, n.p, n.n), "views") : -1;
        uint32_t m = v >= 0 && j.node[v].t == WJ_OBJ ? wj_items(&j, (uint64_t)v, &kk, &vv) : 0;
        for (uint32_t k = 0; k < m && !rc; k++) { XVal *o = qs_row(r, s); if (!o) rc = VU_E_LIMIT; else *o = qs_node(r, &j, (int64_t)kk[k]); }
        free(kk); free(vv); wj_free(&j); free(n.p);
    }
    if (!rc) qsort(s->rows.v, s->rows.n, sizeof *s->rows.v, qs_order);
    wj_free(&d); free(b.p);
    return rc;
}
static int qd_test(QRun *r, const char *tab, const char *head, VdbResult *s) {      /* CHECK TABLE, PRAGMA integrity_check */
    WJBuf b = {0};
    int64_t bad = vdb_verify(r->d, tab, &b, r->err, r->errlen);
    int rc = bad < 0 ? (int)bad : qs_head(r, s, 1, &head);
    if (!rc) { XVal *v = qs_row(r, s); wjb_put(&b, "", 1); if (!v) rc = VU_E_LIMIT; else *v = qs_text(r, bad ? (const char *)b.p : "ok"); }
    free(b.p);
    return rc;
}
static int qp_kind(Qp *p) { static const struct { const char *n; int k; } w[] = {{"postgres", VDB_POSTGRES}, {"postgresql", VDB_POSTGRES}, {"mysql", VDB_MYSQL}, {"sqlite", VDB_SQLITE}, {"mongodb", VDB_MONGO}, {"redis", VDB_REDIS}}; sq_next(&p->q); for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (sq_is(&p->q, w[k].n)) return w[k].k; QP_NO("postgres, mysql, sqlite, mongodb or redis was expected, not '%.60s'", qp_here(p)); return -1; }

/* every command but SELECT, INSERT, UPDATE and DELETE; its first word was read. sql: where it begins */
#define QD(call) do { if (qp_end(p, 0)) return p->q.bad; return (call); } while (0)
static int qd_command(QRun *r, Qp *p, const char *sql, uint64_t n, VdbResult *s) {
    Sq *q = &p->q; Vdb *d = r->d; const char *a, *b;
    char *err = r->err; size_t errlen = r->errlen;
    int is, rc;
    if (sq_is(q, "begin") || sq_is(q, "start")) {
        int now = 0, still = 0;
        if (sq_is(q, "start") && qp_want(p, "transaction")) return q->bad;
        if (sq_take(q, "immediate") || sq_take(q, "exclusive")) now = 1; else sq_take(q, "deferred");
        if (!sq_take(q, "transaction")) sq_take(q, "work");
        for (;;) {
            if (sq_take(q, "isolation")) {
                if (qp_want(p, "level")) return q->bad;
                if (sq_take(q, "serializable")) now = 1;              /* it holds the writers' lock from its begin: nobody changes what it reads */
                else if (sq_take(q, "repeatable")) { still = 1; if (qp_want(p, "read")) return q->bad; }
                else if (qp_want(p, "read") || (!sq_take(q, "committed") && qp_want(p, "uncommitted"))) return q->bad;
            } else if (sq_take(q, "read")) { if (sq_take(q, "only")) { QP_NOT("READ ONLY"); return q->bad; } if (qp_want(p, "write")) return q->bad; }
            else if (sq_take(q, "with")) { if (qp_want(p, "consistent") || qp_want(p, "snapshot")) return q->bad; }
            else break;
            sq_take(q, ",");
        }
        if (qp_end(p, 0)) return q->bad;
        if (d->in && r->kind == VDB_MYSQL && (rc = vdb_commit(d, err, errlen))) return rc;
        if (!(rc = vdb_begin(d, now, err, errlen))) d->still = still;
        return rc;
    }
    if (sq_is(q, "commit") || (sq_is(q, "end") && r->kind != VDB_MYSQL)) {
        if (!sq_take(q, "transaction")) sq_take(q, "work");
        if (qp_end(p, 0)) return q->bad;
        if (!d->in) { if (r->kind == VDB_SQLITE) return QR_NO(VU_E_ARG, "no transaction is open"); qs_say(s, "no transaction is open"); return VU_OK; }
        if (d->broken) { qs_say(s, "the transaction had failed: it was rolled back"); s->rolled = 1; return vdb_rollback(d, NULL, err, errlen); }
        return vdb_commit(d, err, errlen);
    }
    if (sq_is(q, "rollback") || sq_is(q, "abort")) {
        a = NULL;
        if (!sq_take(q, "transaction")) sq_take(q, "work");
        if (sq_take(q, "to")) { sq_take(q, "savepoint"); if (!(a = qp_name(p))) return q->bad; }
        if (qp_end(p, 0)) return q->bad;
        if (!d->in) { if (a || r->kind == VDB_SQLITE) return QR_NO(VU_E_ARG, "no transaction is open"); qs_say(s, "no transaction is open"); return VU_OK; }
        if (!(rc = vdb_rollback(d, a, err, errlen))) d->broken = 0;
        return rc;
    }
    if (sq_is(q, "savepoint")) { if (!(a = qp_name(p)) || qp_end(p, 0)) return q->bad; if (!d->in && r->kind == VDB_SQLITE && (rc = vdb_begin(d, 0, err, errlen))) return rc; return vdb_savepoint(d, a, err, errlen); }
    if (sq_is(q, "release")) { sq_take(q, "savepoint"); if (!(a = qp_name(p))) return q->bad; QD(vdb_release(d, a, err, errlen)); }
    if (sq_is(q, "use")) { if (!(a = qp_name(p))) return q->bad; if (d->in) return QR_NO(VU_E_ARG, "the database cannot change inside a transaction"); QD(vdb_use(d, a, err, errlen)); }
    if (sq_is(q, "set")) {                                            /* what drivers say when they connect */
        if (sq_take(q, "names")) { sq_next(q); if (!sq_is(q, "utf8") && !sq_is(q, "utf8mb4") && !(q->t == SQ_STR && (ieq(q->s.p, q->s.n, "utf8") || ieq(q->s.p, q->s.n, "utf8mb4")))) { QP_NOT("a character set other than UTF-8"); return q->bad; } if (sq_take(q, "collate")) sq_next(q); return qp_end(p, 0) ? q->bad : VU_OK; }
        QP_NOT("this SET"); return q->bad;
    }
    int look = sq_is(q, "show") || sq_is(q, "describe") || sq_is(q, "desc") || sq_is(q, "pragma") || sq_is(q, "check");
    if (!look && d->in) { if (r->kind != VDB_MYSQL) return QR_NO(VU_E_ARG, "'%.40s' cannot be done inside a transaction", (const char *)q->s.p); if ((rc = vdb_commit(d, err, errlen))) return rc; }      /* MySQL ends it by itself */
    if (sq_is(q, "create")) {
        if (sq_take(q, "table")) return qd_table(r, p, sql, n, s);
        if (sq_take(q, "database") || sq_take(q, "schema")) { is = qp_if(p, 1); if (!(a = qp_name(p))) return q->bad; if (qp_end(p, 0)) return q->bad; rc = vdb_db_create(d, a, NULL, err, errlen); if (rc == VU_E_EXISTS && is) { err[0] = 0; qs_say(s, "'%s' is there already", a); rc = VU_OK; } return rc; }
        if (sq_take(q, "unique")) return qp_want(p, "index") ? q->bad : qd_index(r, p, 1, s);
        if (sq_take(q, "index")) return qd_index(r, p, 0, s);
        if (sq_take(q, "scope")) return qd_versions(r, p, 5, s);
        if (sq_take(q, "or")) { if (qp_want(p, "replace") || qp_want(p, "view")) return q->bad; return qd_view(r, p, sql, 0, 1, s); }
        if (sq_take(q, "view")) return qd_view(r, p, sql, 0, 0, s);
        sq_next(q); QP_NO("CREATE '%.60s' is not supported", qp_here(p));
        return q->bad;
    }
    if (sq_is(q, "drop")) {
        int db = 0;
        if (sq_take(q, "versions")) return qp_want(p, "of") ? q->bad : qd_versions(r, p, 4, s);
        if (sq_take(q, "scope")) return qd_versions(r, p, 6, s);
        if (sq_take(q, "view")) return qd_view(r, p, sql, 1, 0, s);
        if (sq_take(q, "database")) db = 1; else if (sq_take(q, "schema")) db = r->kind == VDB_POSTGRES ? 2 : 1; else if (!sq_take(q, "table")) { sq_next(q); QP_NO("DROP '%.60s' is not supported", qp_here(p)); return q->bad; }
        is = qp_if(p, 0);
        const char **v = NULL; uint32_t nv = 0; int all = 0;
        do { if (qp_more(p, &v, nv, sizeof *v) || !(v[nv] = qp_tab(p))) return q->bad; nv++; } while (sq_take(q, ","));
        if (sq_take(q, "cascade")) { if (db != 2) { QP_NOT("DROP TABLE .. CASCADE"); return q->bad; } all = 1; } else sq_take(q, "restrict");
        if (qp_end(p, 0)) return q->bad;
        for (uint32_t k = 0; k < nv; k++) {
            if (db) {
                if (db == 2 && !all) { char *was = d->use; WJBuf t = {0}; d->use = (char *)(uintptr_t)v[k]; int some = !vdb_tables(d, &t, err, errlen) && t.n > 2; d->use = was; free(t.p); if (some) return QR_NO(VU_E_ARG, "schema '%s' still has tables: DROP SCHEMA .. CASCADE takes them too", v[k]); }
                rc = vdb_db_drop(d, v[k], err, errlen);
            } else { const char *t = v[k]; char *was = qd_enter(r, &t); rc = vdb_drop(d, t, err, errlen); d->use = was; }
            if (rc == VU_E_NOTFOUND && is) { err[0] = 0; qs_say(s, "there is no '%s'", v[k]); rc = VU_OK; }
            if (rc) return rc;
        }
        return VU_OK;
    }
    if (sq_is(q, "alter")) {
        if (sq_take(q, "table")) return qd_alter(r, p, sql, n, s);
        if (sq_take(q, "database") || sq_take(q, "schema")) { if (!(a = qp_name(p)) || qp_want(p, "rename") || qp_want(p, "to") || !(b = qp_name(p))) return q->bad; QD(vdb_db_rename(d, a, b, err, errlen)); }
        sq_next(q); QP_NO("ALTER '%.60s' is not supported", qp_here(p)); return q->bad;
    }
    if (sq_is(q, "diff")) return qp_want(p, "table") ? q->bad : qd_versions(r, p, 2, s);
    if (sq_is(q, "restore")) return qp_want(p, "table") ? q->bad : qd_versions(r, p, 3, s);
    if (sq_is(q, "show")) {
        if (sq_take(q, "versions")) return qp_want(p, "from") ? q->bad : qd_versions(r, p, 1, s);
        if (sq_take(q, "scopes")) return qp_want(p, "from") ? q->bad : qd_versions(r, p, 7, s);
        if (sq_take(q, "tables")) { a = NULL; if ((sq_take(q, "from") || sq_take(q, "in")) && !(a = qp_name(p))) return q->bad; if (qp_end(p, 0)) return q->bad; char *was = d->use; if (a) d->use = (char *)(uintptr_t)a; rc = qd_list(r, 0, "table", s); d->use = was; return rc; }
        if (sq_take(q, "databases") || sq_take(q, "schemas")) QD(qd_list(r, 1, "database", s));
        if (sq_take(q, "columns") || sq_take(q, "fields")) { if ((!sq_take(q, "from") && qp_want(p, "in")) || !(a = qp_tab(p))) return q->bad; QD(qd_columns(r, a, s)); }
        sq_next(q); QP_NO("SHOW '%.60s' is not supported", qp_here(p)); return q->bad;
    }
    if (sq_is(q, "describe") || sq_is(q, "desc")) { if (!(a = qp_tab(p))) return q->bad; QD(qd_columns(r, a, s)); }
    if (sq_is(q, "check")) { if (qp_want(p, "table") || !(a = qp_tab(p)) || qp_end(p, 0)) return q->bad; char *was = qd_enter(r, &a); rc = qd_test(r, a, "result", s); d->use = was; return rc; }
    if (sq_is(q, "pragma")) {
        if (!(a = qp_name(p))) return q->bad;
        if (!strcasecmp(a, "table_info")) { int br = sq_take(q, "("); if (!br && qp_want(p, "=")) return q->bad; sq_next(q); if (q->t != SQ_WORD && q->t != SQ_NAME && q->t != SQ_STR) { QP_NO("a table was expected"); return q->bad; } b = qp_dup(p, q->s.p, q->s.n); if (!b || (br && qp_want(p, ")"))) return q->bad; QD(qd_columns(r, b, s)); }
        if (!strcasecmp(a, "integrity_check") || !strcasecmp(a, "quick_check")) QD(qd_test(r, NULL, "integrity_check", s));
        if (!strcasecmp(a, "journal_mode")) { if (qp_want(p, "=")) return q->bad; is = sq_take(q, "wal"); if (!is && qp_want(p, "delete")) return q->bad; QD(vdb_wal(d, is, err, errlen)); }
        if (!strcasecmp(a, "wal_checkpoint")) QD(vdb_checkpoint(d, err, errlen));
        if (!strcasecmp(a, "foreign_keys")) { if (sq_take(q, "=") && !sq_take(q, "on") && !sq_take(q, "1") && !sq_take(q, "true")) { QP_NO("foreign keys are always tested here"); return q->bad; } return qp_end(p, 0) ? q->bad : VU_OK; }
        QP_NO("PRAGMA %s is not supported", a); return q->bad;
    }
    if (sq_is(q, "checkpoint")) QD(vdb_checkpoint(d, err, errlen));
    if (sq_is(q, "vacuum") || sq_is(q, "optimize")) {
        int opt = sq_is(q, "optimize"); a = NULL;
        if (opt && qp_want(p, "table")) return q->bad;
        if (!opt) sq_take(q, "full");
        sq_next(q); q->back = 1;
        if (opt || (q->t != SQ_END && !sq_is(q, ";"))) if (!(a = qp_tab(p))) return q->bad;
        if (qp_end(p, 0)) return q->bad;
        if (!a) return vdb_vacuum(d, NULL, err, errlen);
        char *was = qd_enter(r, &a); W5Write w; w5_write_defaults(&w);
        rc = vdb_fold(d, a, &w, err, errlen); d->use = was;
        return rc;
    }
    if (sq_is(q, "copy") && sq_take(q, "database")) {
        const char *as = NULL;
        if (!(a = qp_name(p))) return q->bad;
        int in = sq_take(q, "from");
        if ((!in && qp_want(p, "to")) || !(b = qp_text(p))) return q->bad;
        if (in && sq_take(q, "as") && !(as = qp_name(p))) return q->bad;
        if (qp_end(p, 0)) return q->bad;
        if (d->no_files) return QR_NO(VU_E_PERM, "commands that name files are not allowed here");
        return in ? vdb_db_attach(d, b, a, as, err, errlen) : vdb_db_detach(d, a, b, 1, err, errlen);
    }
    int im = sq_is(q, "import");
    if (im || sq_is(q, "export")) {
        VdbConvert o; memset(&o, 0, sizeof o); WJBuf rep = {0}; static const char *const h[] = {"report"};
        if (im) { if (qp_want(p, "dump") || !(a = qp_text(p))) return q->bad; if (sq_take(q, "into") && (qp_want(p, "database") || !(o.target = qp_name(p)))) return q->bad; }
        else if (qp_want(p, "database") || !(o.database = qp_name(p)) || qp_want(p, "to") || !(a = qp_text(p))) return q->bad;
        if (sq_take(q, "for") || (im && sq_take(q, "from"))) { if ((o.kind = qp_kind(p)) < 0) return q->bad; } else if (!im) o.kind = r->kind;
        if (qp_end(p, 0)) return q->bad;
        if (d->no_files) return QR_NO(VU_E_PERM, "commands that name files are not allowed here");
        rc = im ? vdb_import(a, d->file, &o, &rep, err, errlen) : vdb_export(d->file, a, &o, &rep, err, errlen);
        if (!rc && !(rc = qs_head(r, s, 1, h))) { XVal *x = qs_row(r, s); wjb_put(&rep, "", 1); if (!x) rc = VU_E_LIMIT; else *x = qs_text(r, (const char *)rep.p); }
        free(rep.p);
        return rc;
    }
    QP_NO("'%.60s' is no command that is known here", qp_here(p));
    return q->bad;
}

/* ---- one command of any kind */

static int qx_one(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, int hard, int *again, const char **rest, VdbResult **out, char *err, size_t errlen) {
    uint64_t n = strlen(sql);
    VdbResult *s = (VdbResult *)edit_xcalloc(sizeof *s);
    s->mem.max = d->mem_max ? d->mem_max : 256ull << 20;
    QRun run, *r = &run; memset(r, 0, sizeof *r);
    r->d = d; r->kind = kind; r->st = s->st = xstyle(kind); r->mem = &s->mem; r->now = vu_now_ms() * 1000; r->err = err; r->errlen = errlen; r->stop = d->stop;
    Qp p; memset(&p, 0, sizeof p);
    cv_mem(&p.in, sql, n);
    p.q.in = &p.in; p.q.kind = kind; p.q.max = n + 1; p.q.err = err; p.q.errlen = errlen; p.mem = &s->mem;
    QCmd c; memset(&c, 0, sizeof c);
    int rc = VU_OK, own = !d->in, plain = 0; uint64_t at;
    do { at = p.in.at; sq_next(&p.q); } while (sq_is(&p.q, ";"));
    *again = 0;
    if (p.q.t == SQ_END) rc = p.q.bad;
    else if (d->broken && !sq_is(&p.q, "rollback") && !sq_is(&p.q, "abort") && !sq_is(&p.q, "commit") && !sq_is(&p.q, "end")) rc = vu_fail(err, errlen, VU_E_OTHER, "an earlier command of this transaction failed: ROLLBACK, or go back to a savepoint");
    else {
        int read = sq_is(&p.q, "select") || sq_is(&p.q, "with") || sq_is(&p.q, "values") || sq_is(&p.q, "("), change = sq_is(&p.q, "insert") || sq_is(&p.q, "update") || sq_is(&p.q, "delete") || (sq_is(&p.q, "replace") && kind != VDB_POSTGRES), all = sq_is(&p.q, "truncate");
        if (read) { p.q.back = 1; if (!(c.q = qp_select(&p)) || qp_end(&p, !rest)) rc = p.q.bad ? p.q.bad : VU_E_ARG; }
        else if (change) { if (qp_change(&p, &c) || qp_end(&p, !rest)) rc = p.q.bad ? p.q.bad : VU_E_ARG; }
        else if (all) {
            sq_take(&p.q, "table"); c.what = QC_DELETE; change = 1;
            c.q = (QSel *)qp_get(&p, sizeof *c.q);
            if (!c.q || qp_more(&p, &c.q->from, 0, sizeof *c.q->from) || !(c.tab = qp_tab(&p)) || qp_end(&p, !rest)) rc = p.q.bad ? p.q.bad : VU_E_ARG;
            else { memset(c.q->from, 0, sizeof *c.q->from); c.q->from[0].name = c.tab; c.q->nfrom = 1; }
        } else plain = 1;
        if (!rc && !plain && p.nparam != nparams) rc = vu_fail(err, errlen, VU_E_ARG, "the command has %u parameters, %u were given", p.nparam, nparams);
        if (!rc && plain && nparams) rc = vu_fail(err, errlen, VU_E_ARG, "this command takes no parameters");
        if (!rc && read && c.q->lock) {                               /* nobody else writes until this transaction ends: more than the rows that were read */
            if (c.q->wait) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "NOWAIT and SKIP LOCKED are not supported: a file has one lock for its writers");
            else if (!own && !d->now) {
                if (d->nchg || d->nsave || d->still) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "FOR UPDATE has to come first in a transaction, or begin it with BEGIN IMMEDIATE");
                else if (!(rc = vdb_rollback(d, NULL, err, errlen))) rc = vdb_begin(d, 1, err, errlen);
            }
        }
        p.base = at;
        if (!rc && plain) { if (rest || !(rc = qp_alone(sql + at, n - at, kind, err, errlen))) rc = qd_command(r, &p, sql, n, s); }
        else if (!rc) {
            uint32_t had = d->nchg;
            rc = qr_param(r, params, nparams);
            if (!rc && own) rc = vdb_begin(d, change && hard, err, errlen);
            int begun = own && d->in;
            if (!rc) {
                if (read) { if (!(rc = qn_plan(r, c.q, NULL, NULL))) rc = qx_run(r, c.q, NULL, &s->mem, &s->rows); if (!rc) { s->name = ((const QPlan *)c.q->plan)->name; s->ncol = ((const QPlan *)c.q->plan)->nout; } }
                else rc = c.what == QC_INSERT ? qc_insert(r, &c, s, own) : qc_rows(r, &c, s);
            }
            if (rc < 0 && !err[0]) vu_fail(err, errlen, rc, "the command failed");
            if (begun) {
                if (!rc && change) { rc = vdb_commit(d, err, errlen); *again = rc == VU_E_CONFLICT; }
                if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
            } else if (rc) { vd_cut(d, had); }      /* the command is undone, what was before it stays */
        }
    }
    if (rc > 0) rc = VU_E_OTHER;
    if (rc && !own && d->in && kind == VDB_POSTGRES) d->broken = 1;
    if (rest) *rest = sql + p.in.at;
    free(p.q.s.p); cv_close(&p.in);
    vt_code = 0;
    if (rc) { vdb_result_free(s); return rc; }
    err[0] = 0;
    *out = s;
    return VU_OK;
}
static int vdb_exec_go(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen) {
    VD_BEGIN(d);
    if (!sql || !out || (!params && nparams)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (kind != VDB_POSTGRES && kind != VDB_MYSQL && kind != VDB_SQLITE) return vu_fail(err, errlen, VU_E_ARG, "which SQL? PostgreSQL, MySQL or SQLite");
    if (strnlen(sql, (64u << 20) + 1) > (64u << 20)) return vu_fail(err, errlen, VU_E_LIMIT, "a command can have 64 MiB");
    char own[512] = "";
    if (errlen < 2) { err = own; errlen = sizeof own; }
    *out = NULL;
    for (int k = 0;; k++) {                                           /* a single command that met another writer is run again; after five times it takes the lock first */
        int again, rc = qx_one(d, kind, sql, params, nparams, k >= 5, &again, rest, out, err, errlen);
        if (!rc || !again || k >= 8) return rc;
        uint8_t z = 0;
        if (v9_random_bytes(&z, 1)) z = 7;
        v9_sleep_ms((1u << k) + z % (1u << k));
        err[0] = 0;
    }
}
int vdb_exec(Vdb *d, int kind, const char *sql, const VdbCell *params, uint32_t nparams, const char **rest, VdbResult **out, char *err, size_t errlen) {
    VLOG_ENTER(d, "Vdb");
    VlogHook c_ = vlog_in(VCOL_OP_STATEMENT, VCOL_SUB_SQL, err, errlen);
    int rc_ = vdb_exec_go(d, kind, sql, params, nparams, rest, out, err, errlen);
    char shape[400];
    if (c_.on && !c_.was && VCOL_LOG_ON(VCOL_SUB_SQL, rc_ < 0 ? VCOL_LVL_ERROR : VCOL_LVL_DEBUG)) c_.what = sq_shape(kind, sql, shape, sizeof shape);
    VLOG_DONE(c_, rc_, d ? d->file : NULL, vdb_result_changed(*out) ? vdb_result_changed(*out) : vdb_result_rows(*out));
    VLOG_LEAVE(d);
    return rc_;
}
uint64_t vdb_result_changed(const VdbResult *s) { return s->changed; }
int64_t vdb_result_last_id(const VdbResult *s) { return s->last_id; }
const char *vdb_result_notice(const VdbResult *s) { return s->notice; }
