/* calc.c: commands with formulas as in Excel, which live in <name>.qvcol: CALC orders SET item = PROPER(TRIM([item])) WHERE [state] = "open"; blocks.c includes it.
 * From CALC to its semicolon everything is read as Excel does: "a text", [a column], functions with Excel's meaning. Outside nothing changes. A semicolon within ( ) or { } parts arguments.
 *   CALC [KEEP] table SET column = FORMULA, ..  [WHERE FORMULA] [ON ERROR EMPTY | KEEP]
 *   CALC [KEEP] table ADD column [TYPE] = FORMULA [VALUES] [ON ERROR EMPTY]        without VALUES it follows every change of its row, and the table keeps the formula as it was typed
 *   CALC [KEEP] table ALTER column = FORMULA [ON ERROR EMPTY]                      another formula for a column that follows its row
 *   CALC [KEEP] table FILL column, .. WITH FORMULA [WHERE ..] [ON ERROR ..]        only cells without a value (an empty text is none either)
 *   CALC [KEEP] table FILL column, .. DOWN | UP [ORDER BY FORMULA [DESC], ..]      the value above or below
 *   CALC [KEEP] table REPLACE "a" WITH "b" [WHOLE] [MATCH CASE] [IN column, ..] [WHERE ..]        without IN: every column of texts
 *   CALC [KEEP] table CLEAN [column, ..] [WHERE ..]                                blanks at the ends, double ones, signs that cannot be printed
 *   CALC [KEEP] table SPLIT column BY "," INTO new, ..                             the last one takes the rest; the column itself stays
 *   CALC [KEEP] table CONVERT column TO TYPE [ON ERROR EMPTY]                      the type changes, in its place
 *   CALC [KEEP] table UNIQUE [BY column, ..] [KEEP FIRST | LAST] [ORDER BY ..]     one row of those that are equal, as in Excel without regard to capitals. Without BY: all columns but the key
 *   CALC [KEEP] TABLE name [(column, ..)] = FORMULA                                a new table from a list: GROUPBY, FILTER, UNIQUE, SEQUENCE
 * As in Excel [name] is the value of this row, but in SUM, MAX and their like the whole column; [@name] is always this row.
 * A cell that cannot be worked out is never emptied in silence: without ON ERROR one of them refuses the whole command. One command is one transaction.
 * db/code/text.c runs them, and takes those that were carried out from the text, unless they say KEEP; db/code/step.c tries them. vdb_query alone refuses them. */
#ifndef VCOL_H
typedef int vcol_block_calc_part_of_vcol_c;
#else

enum { CQT_END, CQT_WORD, CQT_TEXT, CQT_COL, CQT_NAME, CQT_SIGN, CQT_BAD };
typedef struct { int t, deep; const char *a, *p, *e; } CqAt;          /* a .. p: the token; e: the end of it all */
/* the next token, as formula.c takes it apart */
static int cq_next(CqAt *c) {
    const char *p = c->p, *e = c->e;
    for (;;) {
        while (p < e && isspace((uint8_t)*p)) p++;
        if (p + 1 >= e || p[0] != '/' || p[1] != '*') break;
        const char *q = p + 2; while (q + 1 < e && !(q[0] == '*' && q[1] == '/')) q++;
        if (q + 1 >= e) { c->a = p; c->p = e; return c->t = CQT_BAD; }
        p = q + 2;
    }
    c->a = p; if (p >= e) { c->p = e; return c->t = CQT_END; }
    if (*p == '"' || *p == '\'') {
        const char q = *p++; while (p < e && (*p != q || (p + 1 < e && p[1] == q))) p += *p == q ? 2 : 1;
        if (p >= e) { c->p = e; return c->t = CQT_BAD; }
        c->p = p + 1; return c->t = q == '"' ? CQT_TEXT : CQT_NAME;
    }
    if (*p == '[') {
        const int two = p + 1 < e && p[1] == '['; p += 1 + two; while (p < e && *p != ']') p += *p == '\'' && p + 1 < e && strchr("[]#'@", p[1]) ? 2 : 1;
        if (p + two >= e) { c->p = e; return c->t = CQT_BAD; }
        c->p = p + 1 + two; return c->t = CQT_COL;
    }
    if (bl_wordy((uint8_t)*p)) { while (p < e && bl_wordy((uint8_t)*p)) p++; c->p = p; return c->t = CQT_WORD; }
    if (*p == '(' || *p == '{') c->deep++; else if ((*p == ')' || *p == '}') && c->deep) c->deep--;
    c->p = p + 1; return c->t = CQT_SIGN;
}
static int cq_is(const CqAt *c, const char *w) { return (c->t == CQT_WORD || c->t == CQT_SIGN) && strlen(w) == (size_t)(c->p - c->a) && !strncasecmp(c->a, w, (size_t)(c->p - c->a)); }
static int cq_take(CqAt *c, const char *w) { const CqAt was = *c; cq_next(c); if (cq_is(c, w)) return 1; *c = was; return 0; }
/* where the command that begins at t ends, without its semicolon. *open: a quote or a bracket has no end */
static uint64_t cq_end(const char *t, uint64_t n, int *open) {
    CqAt c = {0, 0, t, t, t + n}; const char *last = t; *open = 0;
    while (cq_next(&c) != CQT_END) { if (c.t == CQT_BAD) { *open = 1; return n; } if (!c.deep && *c.a == ';' && c.t == CQT_SIGN) return (uint64_t)(last - t); last = c.p; }
    *open = c.deep > 0; return *open ? n : (uint64_t)(last - t);
}
/* does it say KEEP? */
static int cq_keeps(const char *t, uint64_t n) { CqAt c = {0, 0, t, t, t + n}; while (cq_take(&c, ";")) {} return cq_take(&c, "calc") && cq_take(&c, "keep"); }

typedef struct { const char *col, *f, *type; char *sql; char cls; int fresh; } CqSet;      /* fresh: a column that is not there yet */
typedef struct { const char *f; int desc; } CqOrder;
typedef struct { CqAt at; Bl *b; const char *table, *where, *old, *with, *src; CqSet *s; CqOrder *o; uint32_t n, no; int what, err, values, whole, exact, up; const char *narrow; const char *const *stop; } CqCmd;
/* err: 0 refuse, 1 empty, 2 as it was. up: FILL UP, KEEP LAST. narrow: only these rows change */
enum { CQ_SET, CQ_ADD, CQ_ALTER, CQ_FILL, CQ_DOWN, CQ_REPLACE, CQ_CLEAN, CQ_SPLIT, CQ_CONVERT, CQ_UNIQUE, CQ_TABLE };
/* a name: word, [word], 'word' */
static const char *cq_name(CqCmd *c, const char *what) {
    CqAt *a = &c->at; cq_next(a);
    if (a->t == CQT_WORD) return bl_dup(c->b, a->a, (uint64_t)(a->p - a->a));
    if (a->t == CQT_COL) { BlRead r; int row = 0; memset(&r, 0, sizeof r); r.b = c->b; r.t = r.p = bl_dup(c->b, a->a, (uint64_t)(a->p - a->a)); return bl_inside(&r, &row); }
    if (a->t == CQT_NAME) { WJBuf w = {0}; for (const char *p = a->a + 1; p < a->p - 1; p++) { if (*p == '\'') p++; wjb_put(&w, p, 1); } return bl_keep(c->b, &w); }
    bl_no(c->b, "%s was expected, not '%.*s'", what, (int)(a->p - a->a > 40 ? 40 : a->p - a->a), a->a); return NULL;
}
/* a formula, up to a , or a word of the command at its own level. A column with such a name stands in [ ] */
static const char *cq_formula(CqCmd *c) {
    static const char *const stop[] = {"where", "on", "values", "after", "live", NULL}; CqAt *a = &c->at, was = *a; const char *from = NULL, *to = NULL; const int deep = a->deep;
    for (;;) {
        was = *a; cq_next(a); if (a->t == CQT_BAD) { bl_no(c->b, "a quote or a bracket has no end"); return NULL; }
        int end = a->t == CQT_END;
        if (!end && was.deep == deep && a->deep == deep) { if (a->t == CQT_SIGN && (*a->a == ',' || *a->a == ';')) end = 1; else if (a->t == CQT_WORD) for (int k = 0, own = 0;; k++) { const char *w = own ? c->stop[k] : stop[k]; if (!w) { if (own || !c->stop || end) break; own = 1; k = -1; continue; } if (end) break; if (cq_is(a, w)) { CqAt x = *a; cq_next(&x); end = !(x.t == CQT_SIGN && *x.a == '('); } } }
        if (end) { *a = was; break; }
        if (!from) from = a->a;
        to = a->p;
    }
    if (!from) { bl_no(c->b, "a formula was expected"); return NULL; }
    return bl_dup(c->b, from, (uint64_t)(to - from));
}
static const char *cq_str(CqCmd *c, const char *what) {
    CqAt *a = &c->at; cq_next(a); if (a->t != CQT_TEXT) { bl_no(c->b, "a text in \"\" was expected behind %s", what); return NULL; }
    WJBuf w = {0}; for (const char *p = a->a + 1; p < a->p - 1; p++) { if (*p == '"') p++; wjb_put(&w, p, 1); } return bl_keep(c->b, &w);
}
static int cq_col(CqCmd *c, CqSet s) {
    for (uint32_t k = 0; k < c->n; k++) if (!strcasecmp(c->s[k].col, s.col)) return bl_no(c->b, "'%.60s' stands there twice", s.col), -1;
    if (c->n == 1000) return bl_no(c->b, "at most 1000 columns"), -1;
    CqSet *q = (CqSet *)bl_get(c->b, (c->n + 1ull) * sizeof *q); if (c->n) memcpy(q, c->s, c->n * sizeof *q); q[c->n++] = s; c->s = q; return 0;
}
static int cq_cols(CqCmd *c) { do { CqSet s; memset(&s, 0, sizeof s); if (!(s.col = cq_name(c, "the name of a column")) || cq_col(c, s)) return -1; } while (cq_take(&c->at, ",")); return 0; }
static int cq_orders(CqCmd *c) {
    static const char *const stop[] = {"asc", "desc", "keep", NULL}; CqAt *a = &c->at; if (!cq_take(a, "order")) return 0;
    if (!cq_take(a, "by")) return bl_no(c->b, "BY was expected behind ORDER"), -1;
    c->stop = stop;
    do {
        CqOrder o = {cq_formula(c), 0}; if (!o.f) return -1; if (cq_take(a, "desc")) o.desc = 1; else (void)cq_take(a, "asc");
        if (c->no == 50) return bl_no(c->b, "at most 50 columns to sort by"), -1;
        CqOrder *q = (CqOrder *)bl_get(c->b, (c->no + 1ull) * sizeof *q); if (c->no) memcpy(q, c->o, c->no * sizeof *q); q[c->no++] = o; c->o = q;
    } while (cq_take(a, ","));
    c->stop = NULL; return 0;
}
/* a type as SQL writes it, up to = or the end */
static const char *cq_type(CqCmd *c, const char *col) {
    CqAt *a = &c->at; const char *from = NULL, *to = NULL; CqAt was = *a;
    while (cq_next(a) != CQT_END && a->t != CQT_BAD && !cq_is(a, "=") && !cq_is(a, ";") && !(from && cq_is(a, "on"))) { if (!(a->t == CQT_WORD || cq_is(a, "(") || cq_is(a, ")") || cq_is(a, ","))) return bl_no(c->b, "a type was expected behind '%.60s', not '%.*s'", col, (int)(a->p - a->a > 40 ? 40 : a->p - a->a), a->a), NULL; if (!from) from = a->a; to = a->p; was = *a; }
    *a = was; return from ? bl_dup(c->b, from, (uint64_t)(to - from)) : (bl_no(c->b, "a type was expected behind '%.60s'", col), NULL);
}
static int cq_tail(CqCmd *c) {                                        /* [ON ERROR EMPTY | KEEP] and nothing more */
    Bl *b = c->b; CqAt *a = &c->at; const int may = c->what == CQ_SET || c->what == CQ_FILL ? 2 : c->what == CQ_ADD || c->what == CQ_ALTER || c->what == CQ_CONVERT ? 1 : 0;
    if (may && cq_take(a, "on")) {
        if (!cq_take(a, "error")) return bl_no(b, "ON ERROR EMPTY%s was expected", may == 2 ? " or ON ERROR KEEP" : ""), -1;
        if (cq_take(a, "empty")) c->err = 1; else if (may == 2 && cq_take(a, "keep")) c->err = 2; else return bl_no(b, may == 2 ? "ON ERROR is followed by EMPTY or KEEP" : "ON ERROR is followed by EMPTY here"), -1;
    }
    while (cq_take(a, ";")) {}
    cq_next(a); if (a->t != CQT_END) return bl_no(b, "'%.*s' was not expected", (int)(a->p - a->a > 40 ? 40 : a->p - a->a), a->a), -1;
    return 0;
}
/* the commands of the second step, behind the name of the table */
static int cq_read_more(CqCmd *c) {
    Bl *b = c->b; CqAt *a = &c->at; CqSet s; memset(&s, 0, sizeof s);
    switch (c->what) {
    case CQ_ALTER: if (!(s.col = cq_name(c, "the name of a column"))) return -1; if (!cq_take(a, "=")) return bl_no(b, "= was expected behind '%.60s'", s.col), -1; if (!(s.f = cq_formula(c)) || cq_col(c, s)) return -1; break;
    case CQ_FILL:
        if (cq_cols(c)) return -1;
        if (cq_take(a, "with")) { const char *f = cq_formula(c); if (!f) return -1; for (uint32_t k = 0; k < c->n; k++) c->s[k].f = f; if (cq_take(a, "where") && !(c->where = cq_formula(c))) return -1; }
        else { c->what = CQ_DOWN; if (cq_take(a, "up")) c->up = 1; else if (!cq_take(a, "down")) return bl_no(b, "DOWN, UP or WITH was expected behind the columns of FILL"), -1; if (cq_orders(c)) return -1; }
        break;
    case CQ_REPLACE:
        if (!(c->old = cq_str(c, "REPLACE"))) return -1;
        if (!cq_take(a, "with")) return bl_no(b, "WITH was expected behind the text of REPLACE"), -1;
        if (!(c->with = cq_str(c, "WITH"))) return -1;
        for (;;) { if (cq_take(a, "whole")) c->whole = 1; else if (cq_take(a, "match")) { if (!cq_take(a, "case")) return bl_no(b, "CASE was expected behind MATCH"), -1; c->exact = 1; } else break; }
        if (!*c->old && !c->whole) return bl_no(b, "the text of REPLACE is empty: with WHOLE it stands for empty cells"), -1;
        if (cq_take(a, "in") && cq_cols(c)) return -1;
        if (cq_take(a, "where") && !(c->where = cq_formula(c))) return -1;
        break;
    case CQ_CLEAN: { CqAt x = *a; cq_next(&x); if (x.t != CQT_END && !cq_is(&x, ";") && !cq_is(&x, "where") && cq_cols(c)) return -1; if (cq_take(a, "where") && !(c->where = cq_formula(c))) return -1; break; }
    case CQ_SPLIT:
        if (!(c->src = cq_name(c, "the name of a column"))) return -1;
        if (!cq_take(a, "by")) return bl_no(b, "BY was expected behind '%.60s'", c->src), -1;
        if (!(c->old = cq_str(c, "BY"))) return -1;
        if (!*c->old) return bl_no(b, "SPLIT needs a text to split at"), -1;
        if (!cq_take(a, "into")) return bl_no(b, "INTO was expected, and the names of the new columns"), -1;
        if (cq_cols(c)) return -1;
        break;
    case CQ_CONVERT: if (!(s.col = cq_name(c, "the name of a column"))) return -1; if (!cq_take(a, "to")) return bl_no(b, "TO was expected behind '%.60s'", s.col), -1; if (!(s.type = cq_type(c, s.col)) || cq_col(c, s)) return -1;
        break;
    case CQ_UNIQUE:
        if (cq_take(a, "by") && cq_cols(c)) return -1;
        if (cq_take(a, "keep")) { if (cq_take(a, "last")) c->up = 1; else if (!cq_take(a, "first")) return bl_no(b, "KEEP is followed by FIRST or LAST"), -1; }
        if (cq_orders(c)) return -1;
        break;
    default: break;
    }
    return cq_tail(c);
}
static int cq_read(CqCmd *c, const char *t, uint64_t n) {
    Bl *b = c->b; CqAt *a = &c->at; *a = (CqAt){0, 0, t, t, t + n}; while (cq_take(a, ";")) {}
    if (!cq_take(a, "calc")) return bl_no(b, "CALC was expected"), -1;
    (void)cq_take(a, "keep");
    { CqAt x = *a; if (cq_take(&x, "table")) { CqAt y = x; cq_next(&y); const int name = y.t == CQT_WORD || y.t == CQT_COL || y.t == CQT_NAME; cq_next(&y);      /* CALC TABLE name = .., or a table that is called so */
        if (name && (cq_is(&y, "=") || cq_is(&y, "("))) {
            *a = x; c->what = CQ_TABLE; if (!(c->table = cq_name(c, "the name of a table"))) return -1;
            if (cq_take(a, "(") && (cq_cols(c) || !cq_take(a, ")"))) return bl_no(b, ") was expected behind the names of the columns"), -1;
            if (!cq_take(a, "=")) return bl_no(b, "= and a formula were expected behind '%.60s'", c->table), -1;
            return !(c->with = cq_formula(c)) ? -1 : cq_tail(c);
        } } }
    if (!(c->table = cq_name(c, "the name of a table"))) return -1;
    { static const struct { const char *w; int what; } more[] = {{"alter", CQ_ALTER}, {"fill", CQ_FILL}, {"replace", CQ_REPLACE}, {"clean", CQ_CLEAN}, {"split", CQ_SPLIT}, {"convert", CQ_CONVERT}, {"unique", CQ_UNIQUE}};
      for (size_t k = 0; k < sizeof more / sizeof *more; k++) if (cq_take(a, more[k].w)) { c->what = more[k].what; return cq_read_more(c); } }
    if (cq_take(a, "set")) c->what = CQ_SET; else if (cq_take(a, "add")) c->what = CQ_ADD;
    else { cq_next(a); return bl_no(b, "SET, ADD, ALTER, FILL, REPLACE, SPLIT, CLEAN, CONVERT or UNIQUE was expected behind the table, not '%.*s'", (int)(a->p - a->a > 40 ? 40 : a->p - a->a), a->a), -1; }
    do {
        CqSet s; memset(&s, 0, sizeof s); if (!(s.col = cq_name(c, "the name of a column"))) return -1;
        if (c->what == CQ_ADD && !cq_take(a, "=")) {                  /* its type, as SQL writes it */
            if (!(s.type = cq_type(c, s.col))) return -1;
            if (!cq_take(a, "=")) return bl_no(b, "= and a formula were expected behind the type of '%.60s'", s.col), -1;
        } else if (c->what == CQ_SET && !cq_take(a, "=")) return bl_no(b, "= was expected behind '%.60s'", s.col), -1;
        if (!(s.f = cq_formula(c))) return -1;
        if (cq_col(c, s)) return -1;
    } while (cq_take(a, ","));
    if (c->what == CQ_ADD && c->n > 1) return bl_no(b, "ADD makes one column"), -1;
    if (c->what == CQ_ADD && cq_take(a, "live")) return bl_no(b, "LIVE is not built yet"), -1;
    if (c->what == CQ_ADD && cq_take(a, "after")) return bl_no(b, "AFTER is not built yet: the column comes behind the others"), -1;
    if (c->what == CQ_ADD && cq_take(a, "values")) c->values = 1;
    if (c->what == CQ_SET && cq_take(a, "where") && !(c->where = cq_formula(c))) return -1;
    return cq_tail(c);
}

/* ---- into the engine's own form */
static int cq_start(Bl *b, WJDoc *o, Vdb *d, char *err, size_t errlen) { memset(b, 0, sizeof *b); wj_init(o); b->o = o; b->err = err; b->errlen = errlen; b->step = -1; b->d = d; b->guard = 3; if (wj_parse(o, (const uint8_t *)"{}", 2)) return bl_no(b, "not enough memory"), -1; return 0; }
static void cq_shut(Bl *b, WJDoc *o) { for (struct BlMem *m = b->mem; m;) { struct BlMem *q = m->next; free(m); m = q; } free(b->with.p); free(b->joins.p); free(b->where.p); free(b->order.p); free(b->limit.p); wj_free(o); memset(b, 0, sizeof *b); }
static int cq_table(Bl *b, const char *name, const char **real) {
    BlTab t; memset(&t, 0, sizeof t); const int z = bl_tables(b, b->d, name, &t, real); if (z) { if (z > 0) bl_no(b, "there is no table '%.60s'", name); return -1; }
    WJBuf w = {0}; bl_f(&w, "%i", *real); t.name = *real; t.from = bl_keep(b, &w); b->tab = (BlTab *)bl_get(b, sizeof t); b->tab[0] = t; b->ntab = 1; b->c = (BlCol *)bl_get(b, (t.n + 1ull) * sizeof *b->c); if (t.n) memcpy(b->c, t.c, t.n * sizeof *b->c); b->n = t.n; bl_fresh(b, t.from); return 0;
}
static const char *cq_text(Bl *b, const char *f, char ty, char *cls) { BlNode *n = bl_parse(b, f); BlEnv v; memset(&v, 0, sizeof v); return n ? bl_text(b, &v, n, ty, cls) : NULL; }
/* the only column of the primary key, as the rules of the table say; NULL: there is none */
static const char *cq_key(Bl *b, const char *table) {
    VdbBlock k; char e[300]; if (vdb_block(b->d, table, &k, e, sizeof e)) { vt_code = 0; return NULL; }
    WJDoc j; wj_init(&j); const char *key = NULL; const int64_t r = k.body ? wj_parse(&j, (const uint8_t *)k.body, k.len) : -1, p = r < 0 ? -1 : vu_get(&j, r, "key");
    if (p >= 0 && j.node[p].t == WJ_ARR && j.node[p].n == 1 && j.node[p + 1].t == WJ_STR) key = bl_dup(b, j.text + j.node[p + 1].v.s.a, j.node[p + 1].v.s.b);
    wj_free(&j); vdb_block_free(&k); return key;
}
/* 1: the column is worked out by the table */
static int cq_follows(Bl *b, const char *table, const char *col) {
    VdbBlock k; char e[300]; if (vdb_block(b->d, table, &k, e, sizeof e)) { vt_code = 0; return 0; }
    WJDoc j; wj_init(&j); const int64_t r = k.body ? wj_parse(&j, (const uint8_t *)k.body, k.len) : -1, c = r < 0 ? -1 : vu_get(&j, r, "columns"), o = c < 0 ? -1 : vu_get(&j, c, col); const int is = o >= 0 && vu_get(&j, o, "computed") >= 0;
    wj_free(&j); vdb_block_free(&k); return is;
}
/* the column col follows its row: the table keeps the formula as it was typed, beside what the engine made of it: "computed": {"as", "from", "typed"} */
static void cq_with(const WJDoc *j, uint64_t x, int deep, const char *const *way, const char *typed, WJBuf *o) {
    const WJNode *n = &j->node[x]; if (n->t != WJ_OBJ) { wj_dump(j, x, 0, o); return; }
    uint64_t at = x + 1; vu_s(o, "{");
    for (uint64_t k = 0; k + 1 < n->n; k += 2) { const uint64_t v = wj_next(j, at); if (k) vu_s(o, ","); wj_dump(j, at, 0, o); vu_s(o, ":"); if (deep < 3 && ov_is(j, (int64_t)at, way[deep])) cq_with(j, v, deep + 1, way, typed, o); else wj_dump(j, v, 0, o); at = wj_next(j, v); }
    if (deep == 3) { vu_s(o, n->n ? ",\"typed\":" : "\"typed\":"); vu_q(o, typed); }
    vu_s(o, "}");
}
/* all: what "computed" is from now on, as JSON; NULL: "typed" comes to what is there */
static void cq_calc(const WJDoc *j, uint64_t x, int deep, const char *const *way, const char *all, WJBuf *o) {
    const WJNode *n = &j->node[x]; uint64_t at = x + 1; int put = 0, any = 0; vu_s(o, "{");
    if (n->t == WJ_OBJ) for (uint64_t k = 0; k + 1 < n->n; k += 2) {
        const uint64_t v = wj_next(j, at); if (any++) vu_s(o, ","); wj_dump(j, at, 0, o); vu_s(o, ":");
        if (ov_is(j, (int64_t)at, way[deep])) { put = 1; if (deep == 2) vu_s(o, all); else cq_calc(j, v, deep + 1, way, all, o); } else wj_dump(j, v, 0, o);
        at = wj_next(j, v);
    }
    if (!put) { if (any) vu_s(o, ","); vu_q(o, way[deep]); vu_s(o, ":"); for (int k = deep + 1; k < 3; k++) { vu_s(o, "{"); vu_q(o, way[k]); vu_s(o, ":"); } vu_s(o, all); for (int k = deep + 1; k < 3; k++) vu_s(o, "}"); }
    vu_s(o, "}");
}
static int cq_rules(Bl *b, const char *table, const char *col, const char *f, const char *all) {
    VdbBlock k; int rc = vdb_block(b->d, table, &k, b->err, b->errlen); if (rc) { b->bad = rc; return -1; }
    WJDoc j; WJBuf o = {0}; wj_init(&j); const int64_t r = k.body ? wj_parse(&j, (const uint8_t *)k.body, k.len) : -1; const char *const way[] = {"columns", col, "computed"};
    if (r < 0) rc = vu_fail(b->err, b->errlen, VU_E_DATA, "the rules of '%.60s' cannot be read", table);
    else { if (all) cq_calc(&j, (uint64_t)r, 0, way, all, &o); else cq_with(&j, (uint64_t)r, 0, way, f, &o); char *was = k.body; const uint64_t n = k.len; k.len = o.n; wjb_put(&o, "", 1); k.body = (char *)o.p; rc = vdb_alter(b->d, table, &k, k.version, b->err, b->errlen); k.body = was; k.len = n; }
    free(o.p); wj_free(&j); vdb_block_free(&k); if (rc) b->bad = rc < 0 ? rc : VU_E_OTHER; return rc ? -1 : 0;
}
static int cq_typed(Bl *b, const char *table, const char *col, const char *f) { return cq_rules(b, table, col, f, NULL); }
static int cq_ask(Bl *b, WJBuf *q, VdbResult **out) { VdbResult *r = NULL; wjb_put(q, "", 1); const int rc = vdb_exec_go(b->d, (const char *)q->p, NULL, 0, NULL, &r, b->err, b->errlen); free(q->p); memset(q, 0, sizeof *q); if (rc) { b->bad = rc > 0 ? VU_E_OTHER : rc; vdb_result_free(r); return -1; } if (out) *out = r; else vdb_result_free(r); return 0; }
static int64_t cq_whole(VdbResult *r, uint32_t c) { const VdbCell *x = vdb_result_rows(r) ? vdb_result_cell(r, 0, c) : NULL; return x && x->type == VDB_T_INT ? x->i : 0; }
static void cq_shown(const VdbCell *x, char *o, size_t n) { WJBuf w = {0}; bl_cell(&w, x); snprintf(o, n, "%.*s", (int)(w.n > 60 ? 60 : w.n), (const char *)w.p); free(w.p); }

/* a type for the values whose kinds (typeof) are the rows of r. apart: they do not follow a row, so whole numbers stay whole */
static const char *cq_kind(VdbResult *r, uint32_t c, int apart) {
    int seen = 0; for (uint64_t k = 0; k < vdb_result_rows(r); k++) { const VdbCell *x = vdb_result_cell(r, k, c); static const char *const n[] = {"bigint", "numeric", "double precision", "text", "boolean", "date", "timestamp"}; for (int z = 0; z < 7; z++) if (x->type == VDB_T_TEXT && x->n == strlen(n[z]) && !memcmp(x->p, n[z], (size_t)x->n)) seen |= 1 << z; }
    if (seen == 2) return "DECIMAL(38,10)";
    return !seen || (seen & 7 && !(seen & ~7)) ? (seen == 1 && apart ? "BIGINT" : "DOUBLE PRECISION") : seen == 8 ? "TEXT" : seen == 16 ? "BOOLEAN" : seen == 32 ? "DATE" : seen == 64 || seen == 96 ? "TIMESTAMP" : "TEXT";
}
/* the sum of it: from is where the values stand as e0, v0 .. and w (which rows), with key k when there is one */
typedef struct { const char *real, *key; int apart; WJBuf with; const char *from; } CqPlan;
static const char *cq_none(Bl *b, const BlCol *c) { WJBuf w = {0}; bl_f(&w, c->cls == 't' ? "(nullif(%s, '') IS NULL)" : "(%s IS NULL)", c->sql); return bl_keep(b, &w); }      /* a cell without a value */
/* REPLACE, CLEAN, SPLIT, FILL .. WITH as a SET: what the columns become, and the rows in which something changes */
static int cq_make(CqCmd *c) {
    Bl *b = c->b; WJBuf narrow = {0}, w = {0}; const char *t = NULL, *x[4] = {NULL, NULL, NULL, NULL}; uint32_t nx = 1;
    if (c->what != CQ_REPLACE && c->what != CQ_CLEAN && c->what != CQ_SPLIT && c->what != CQ_FILL) return 0;
    if (c->what == CQ_SPLIT) {
        const BlCol *q = bl_find_col(b, c->src); if (!q) return -1;
        bl_f(&w, q->cls == 't' ? "%s" : "xl_general(%s)", q->sql); const char *v = bl_keep(b, &w); const uint32_t m = c->n;
        for (uint32_t k = 0; k < m; k++) {
            CqSet *s = &c->s[k]; const int at = bl_col(b->c, b->n, s->col); if (at >= 0 && &b->c[at] != q) return bl_no(b, "there is a column '%.60s' already", s->col), -1;
            if (at >= 0 && q->cls != 't') return bl_no(b, "'%.60s' has no texts: its parts need other names", s->col), -1;
            s->fresh = at < 0; if (at >= 0) s->col = q->name; s->cls = 't';
            if (k + 1 < m || m == 1) bl_f(&w, "nullif(xl_trim(split_part(%s, %q, %u)), '')", v, c->old, k + 1); else bl_f(&w, "nullif(xl_trim(iferror(xl_after(%s, %q, %u), '')), '')", v, c->old, k);
            s->sql = bl_keep(b, &w);
        }
        return 0;
    }
    if (!c->n) { for (uint32_t k = 0; k < b->n; k++) if (b->c[k].cls == 't' && !cq_follows(b, c->table, b->c[k].name)) { CqSet s; memset(&s, 0, sizeof s); s.col = b->c[k].name; if (cq_col(c, s)) return -1; } if (!c->n) return bl_no(b, "this table has no column with texts"), -1; }
    if (c->what == CQ_REPLACE) {
        x[1] = bl_q(b, c->old); x[2] = bl_q(b, c->with); nx = 3;
        if (!c->whole && !c->exact) { for (const char *p = c->old; *p; p++) { if (strchr("\\^$.|?*+()[]{}", *p)) vu_s(&w, "\\"); wjb_put(&w, p, 1); } x[1] = bl_q(b, bl_keep(b, &w)); for (const char *p = c->with; *p; p++) { if (*p == '\\') vu_s(&w, "\\"); wjb_put(&w, p, 1); } x[2] = bl_q(b, bl_keep(b, &w)); }
        t = c->whole ? c->exact ? "(CASE WHEN coalesce($1, '') = $2 THEN $3 ELSE $1 END)" : "(CASE WHEN xl_lower(coalesce($1, '')) = xl_lower($2) THEN $3 ELSE $1 END)" : c->exact ? "replace($1, $2, $3)" : "regexp_replace($1, $2, $3, 'gi')";
    } else if (c->what == CQ_CLEAN) t = "xl_trim(xl_clean($1))";
    for (uint32_t k = 0; k < c->n; k++) {
        CqSet *s = &c->s[k]; const BlCol *q = bl_find_col(b, s->col); if (!q) return -1; s->col = q->name;
        if (narrow.n) vu_s(&narrow, " OR ");
        if (!t) { vu_s(&narrow, cq_none(b, q)); continue; }
        if (q->cls != 't') { free(narrow.p); return bl_no(b, "'%.60s' has no texts", s->col), -1; }
        x[0] = q->sql; bl_fill(&w, t, x, nx, NULL); s->sql = bl_keep(b, &w); s->cls = 't'; bl_f(&narrow, "coalesce(%s, '') <> coalesce(%s, '')", s->sql, q->sql);
    }
    vu_s(&w, "("); wjb_put(&w, narrow.p, narrow.n); vu_s(&w, ")"); free(narrow.p); c->narrow = bl_keep(b, &w); return 0;
}
/* apart: a formula needs other rows or tables, so the values are worked out in a query of their own, and find their row by its key */
static int cq_plan(CqCmd *c, CqPlan *p, const char **where) {
    Bl *b = c->b; if (cq_table(b, c->table, &p->real)) return -1;
    int takes = 0; BlEnv v; memset(&v, 0, sizeof v); p->key = cq_key(b, p->real);
    for (uint32_t k = 0; k <= c->n; k++) { const char *f = k < c->n ? c->s[k].f : c->where; if (!f) continue; const BlNode *n = bl_parse(b, f); if (!n) return -1; takes |= bl_takes(b, n, &v); }
    if (takes) bl_settle(b);
    b->win = 0;
    if (cq_make(c)) return -1;
    for (uint32_t k = 0; k < c->n; k++) {
        CqSet *s = &c->s[k]; if (s->sql) continue;
        const int at = bl_col(b->c, b->n, s->col); char want = 'v';
        if (c->what != CQ_ADD) { if (at < 0) return bl_no(b, "there is no column '%.60s'", s->col), -1; s->col = b->c[at].name; want = b->c[at].cls; if (want == 'x') want = 'v'; } else if (at >= 0) return bl_no(b, "there is a column '%.60s' already", s->col), -1;
        const char *x = cq_text(b, s->f, want, &s->cls); if (!x) return -1; s->sql = (char *)(uintptr_t)x;
        if (c->what == CQ_FILL) { WJBuf w = {0}; bl_f(&w, "CASE WHEN %s THEN ", cq_none(b, &b->c[at])); bl_f(&w, "%s ELSE %s END", x, b->c[at].sql); s->sql = bl_keep(b, &w); }
    }
    *where = c->where ? cq_text(b, c->where, 'b', NULL) : NULL; if (c->where && !*where) return -1;
    if (c->narrow) { WJBuf w = {0}; if (*where) bl_f(&w, "(%s) AND (%s)", c->narrow, *where); else bl_f(&w, "%s", c->narrow); *where = bl_keep(b, &w); }
    p->apart = takes || b->win || b->joins.n || b->nwith;
    if (p->apart && ((c->what == CQ_ADD && !c->values) || c->what == CQ_ALTER)) return bl_no(b, "this formula looks at other rows or tables, which such a column cannot follow. In SUM, MAX and their like [name] is the whole column and [@name] the value of this row: write [@name]%s", c->what == CQ_ADD ? ", or VALUES behind the formula" : ""), -1;
    if (p->apart && !p->key) return bl_no(b, "this formula looks at other rows or tables: that needs a table with a primary key of one column"), -1;
    return 0;
}
/* ALTER: the column becomes one like any other, gets its new values, and then follows its row again by the new formula */
static int cq_alter(CqCmd *c) {
    Bl *b = c->b; const char *real; WJBuf q = {0}; if (cq_table(b, c->table, &real)) return -1;
    const BlCol *k = bl_find_col(b, c->s[0].col); if (!k) return -1;
    if (!cq_follows(b, real, k->name)) return bl_no(b, "'%.60s' has no formula: SET changes its values", k->name), -1;
    CqAt a = {0, 0, c->s[0].f, c->s[0].f, c->s[0].f + strlen(c->s[0].f)}; CqCmd x; memset(&x, 0, sizeof x); x.b = b;      /* does it name itself? */
    while (cq_next(&a) != CQT_END) if (a.t == CQT_COL || a.t == CQT_WORD) { x.at = a; x.at.p = a.a; const char *n = cq_name(&x, "a name"); if (n && *n == '@') n++; if (n && !strcasecmp(n, k->name)) { CqAt y = a; cq_next(&y); if (a.t == CQT_COL || !cq_is(&y, "(")) return bl_no(b, "'%.60s' cannot be made of itself", k->name), -1; } }
    if (b->bad) return -1;
    bl_f(&q, "ALTER TABLE %i ALTER COLUMN %i DROP EXPRESSION", real, k->name); return cq_ask(b, &q, NULL);
}
static int cq_altered(CqCmd *c, const CqPlan *p) {
    Bl *b = c->b; const CqSet *s = &c->s[0]; WJBuf w = {0}, all = {0}; const char *x; char cls;
    CqAt a = {0, 0, s->f, s->f, s->f + strlen(s->f)}; CqCmd z; memset(&z, 0, sizeof z); z.b = b; uint8_t *use = (uint8_t *)bl_get(b, b->n + 1ull); memset(use, 0, b->n + 1ull);
    while (cq_next(&a) != CQT_END) if (a.t == CQT_COL || a.t == CQT_WORD) { z.at = a; z.at.p = a.a; const char *n = cq_name(&z, "a name"); if (n && *n == '@') n++; const int at = n ? bl_col(b->c, b->n, n) : -1; if (at >= 0) use[at] = 1; }
    if (b->bad) return -1;
    for (uint32_t k = 0; k < b->n; k++) { bl_f(&w, "%i", b->c[k].name); b->c[k].sql = bl_keep(b, &w); }      /* in the rules of a table its columns have no alias */
    if (!(x = cq_text(b, s->f, 'v', &cls))) return -1;
    bl_f(&w, c->err ? "try(%s)" : "%s", x); x = bl_keep(b, &w); vu_s(&all, "{\"as\":"); vu_q(&all, x); vu_s(&all, ",\"from\":["); int any = 0;
    for (uint32_t k = 0; k < b->n; k++) if (use[k]) { if (any++) vu_s(&all, ","); vu_q(&all, b->c[k].name); }
    vu_s(&all, "],\"typed\":"); vu_q(&all, s->f); vu_s(&all, "}"); return cq_rules(b, p->real, s->col, s->f, bl_keep(b, &all));
}
/* TABLE: the list that a formula gives as a new table */
static int cq_new(CqCmd *c, VdbResult **out) {
    Bl *b = c->b; WJBuf w = {0}, q = {0}; VdbResult *r = NULL; WJDoc j; char e[300];
    vu_s(&w, "{\"formula\":"); vu_q(&w, c->with); if (c->n) { vu_s(&w, ",\"names\":["); for (uint32_t k = 0; k < c->n; k++) { if (k) vu_s(&w, ","); vu_q(&w, c->s[k].col); } vu_s(&w, "]"); } vu_s(&w, "}");
    const char *said = bl_keep(b, &w); WJDoc *was = b->o; wj_init(&j); if (wj_parse(&j, (const uint8_t *)said, strlen(said)) < 0) { wj_free(&j); return bl_no(b, "not enough memory"), -1; }
    { VdbBlock k; if (!vdb_block(b->d, c->table, &k, e, sizeof e)) { vdb_block_free(&k); wj_free(&j); return bl_no(b, "there is a table '%.60s' already", c->table), -1; } vt_code = 0; }
    b->tab = (BlTab *)bl_get(b, sizeof *b->tab); memset(b->tab, 0, sizeof *b->tab); b->tab[0].name = ""; b->tab[0].from = "(SELECT 1 AS \"nothing\")"; b->ntab = 1; b->c = (BlCol *)bl_get(b, sizeof *b->c); b->n = 0; bl_fresh(b, b->tab[0].from);      /* place 0 is the table that is worked on: here there is none */
    b->o = &j; bl_spill(b, 0);
    if (!b->bad) {                                                    /* are there cells that failed? */
        wjb_put(&q, b->with.p, b->with.n); bl_f(&q, " SELECT count(*), count(CASE WHEN v::text LIKE '%s' THEN 1 END) FROM unnest(xl_lines(%s)) AS q(v)", "%{\"error\":%", b->spilt);      /* a quote in a text has a \\ before it */
        if (!cq_ask(b, &q, &r)) { const int64_t rows = cq_whole(r, 0), wrong = cq_whole(r, 1); vdb_result_free(r); r = NULL; if (wrong) bl_no(b, "%lld of %lld rows of the list have cells that cannot be worked out. Nothing was made: IFERROR in the formula", (long long)wrong, (long long)rows); }
    }
    if (!b->bad) {
        bl_f(&q, "CREATE TABLE %i (", c->table);
        for (uint32_t k = 0; k < b->n && !b->bad; k++) {
            const char *type = "TEXT"; const char cls = b->c[k].cls; WJBuf z = {0};
            switch (cls) { case 't': break; case 'b': type = "BOOLEAN"; break; case 'd': type = "DATE"; break; case 'm': type = "TIMESTAMP"; break;
            default: wjb_put(&z, b->with.p, b->with.n); bl_f(&z, " SELECT DISTINCT typeof(%s) FROM %s AS %s", b->c[k].sql, b->from, b->alias); if (!cq_ask(b, &z, &r)) type = cq_kind(r, 0, 1); vdb_result_free(r); r = NULL; }
            bl_f(&q, k ? ", %i " : "%i ", b->c[k].name); vu_s(&q, type);
        }
        vu_s(&q, ")"); if (!b->bad && !cq_ask(b, &q, NULL)) { bl_f(&q, "INSERT INTO %i ", c->table); wjb_put(&q, b->with.p, b->with.n); vu_s(&q, " "); bl_select(b, &q, 0); if (!cq_ask(b, &q, &r)) *out = r; }
        free(q.p);
    }
    b->o = was; wj_free(&j); return b->bad ? -1 : 0;
}
/* CONVERT: numbers and days are read as VALUE and DATEVALUE do */
static int cq_convert(CqCmd *c, VdbResult **out) {
    Bl *b = c->b; const char *real, *t = c->s[0].type, *x; WJBuf w = {0}, q = {0}; VdbResult *r = NULL; if (cq_table(b, c->table, &real)) return -1;
    const BlCol *k = bl_find_col(b, c->s[0].col); if (!k) return -1; if (cq_follows(b, real, k->name)) return bl_no(b, "'%.60s' has a formula: ALTER gives it another", k->name), -1;
    size_t n = 0; while (bl_wordy((uint8_t)t[n])) n++;
    static const char *const num[] = {"int", "integer", "bigint", "smallint", "tinyint", "int2", "int4", "int8", "decimal", "numeric", "double", "real", "float", "float4", "float8", NULL}, *const txt[] = {"text", "varchar", "char", "character", NULL}; int to = 0;
    for (int i = 0; num[i]; i++) if (n == strlen(num[i]) && !strncasecmp(t, num[i], n)) to = 'n';
    for (int i = 0; txt[i]; i++) if (n == strlen(txt[i]) && !strncasecmp(t, txt[i], n)) to = 't';
    if (n == 4 && !strncasecmp(t, "date", 4)) to = 'd';
    WJBuf bare = {0}; bl_f(&bare, "%i", k->name); const char *own = bl_keep(b, &bare);      /* in USING the column has no alias */
    const char *f = to == 't' && k->cls != 't' ? "xl_general(%s)" : to == 'n' && k->cls == 't' ? "xl_value(xl_trim(%s))" : to == 'd' && k->cls == 't' ? "xl_datevalue(xl_trim(%s))" : k->cls == 't' && to != 't' ? "xl_trim(%s)" : "%s";
    if (k->cls == 't') bl_f(&w, "CASE WHEN nullif(xl_trim(%s), '') IS NULL THEN NULL ELSE ", own); else bl_f(&w, "CASE WHEN %s IS NULL THEN NULL ELSE ", own);      /* an empty cell stays empty: VALUE would make it 0 */
    vu_s(&w, "CAST("); bl_f(&w, f, own); bl_f(&w, " AS %s) END", t); x = bl_keep(b, &w);
    bl_f(&q, "SELECT count(*), count(CASE WHEN iserror(%s) THEN 1 END), min(CASE WHEN iserror(%s) THEN %s END) FROM %i", x, x, own, real); if (cq_ask(b, &q, &r)) return -1;
    const int64_t rows = cq_whole(r, 0), wrong = cq_whole(r, 1); char z[64] = ""; if (wrong) cq_shown(vdb_result_cell(r, 0, 2), z, sizeof z); vdb_result_free(r); r = NULL;
    if (wrong && !c->err) return bl_no(b, "%lld of %lld rows cannot be made %.40s, one of them has %s. Nothing was changed: ON ERROR EMPTY behind the command empties them", (long long)wrong, (long long)rows, t, z), -1;
    bl_f(&q, "ALTER TABLE %i ALTER COLUMN %i TYPE %s", real, k->name, t); bl_f(&q, c->err ? " USING try(%s)" : " USING %s", x); if (cq_ask(b, &q, &r)) return -1;
    if (wrong) snprintf(r->notice, sizeof r->notice, "%lld cells could not be made %.40s and are empty", (long long)wrong, t);
    *out = r; return 0;
}
/* FILL DOWN, UP and UNIQUE: which row is above another. Without ORDER BY as they lie in the table */
static int cq_order(CqCmd *c, VdbResult **out) {
    Bl *b = c->b; const char *real; WJBuf q = {0}, sort = {0}, w = {0}; const char *key[32]; uint32_t nk = 0; if (cq_table(b, c->table, &real)) return -1;
    { VdbBlock k; char e[300]; if (vdb_block(b->d, real, &k, e, sizeof e)) vt_code = 0; else { WJDoc j; wj_init(&j); const int64_t r = k.body ? wj_parse(&j, (const uint8_t *)k.body, k.len) : -1, p = r < 0 ? -1 : vu_get(&j, r, "key"); uint64_t at = (uint64_t)p + 1; for (uint32_t i = 0; p >= 0 && j.node[p].t == WJ_ARR && i < j.node[p].n && nk < 32; i++, at = wj_next(&j, at)) if (j.node[at].t == WJ_STR) key[nk++] = bl_dup(b, j.text + j.node[at].v.s.a, j.node[at].v.s.b); wj_free(&j); vdb_block_free(&k); } }
    for (uint32_t k = 0; k < c->no; k++) { BlEnv v; memset(&v, 0, sizeof v); const BlNode *n = bl_parse(b, c->o[k].f); if (!n) return free(sort.p), -1; if (bl_takes(b, n, &v)) { free(sort.p); return bl_no(b, "ORDER BY looks at its own row only"), -1; } const char *x = cq_text(b, c->o[k].f, 'v', NULL); if (!x) return free(sort.p), -1; bl_f(&sort, k ? ", try(%s)%s" : "try(%s)%s", x, c->o[k].desc ? " DESC" : ""); }
    if (b->win || b->joins.n || b->nwith) { free(sort.p); return bl_no(b, "ORDER BY looks at its own row only"), -1; }
    const char *by = sort.n ? bl_keep(b, &sort) : ""; char *way = c->up ? "DESC" : "ASC";
    const char *line; bl_f(&w, "(SELECT *, row_number() OVER () AS \"\001n\" FROM %i)", real); line = bl_keep(b, &w);
    if (c->what == CQ_DOWN) {
        if (nk != 1) return bl_no(b, "FILL %s finds its rows by the key: that needs a table with a primary key of one column", c->up ? "UP" : "DOWN"), -1;
        for (uint32_t k = 0; k < c->n; k++) { const BlCol *x = bl_find_col(b, c->s[k].col); if (!x) return -1; c->s[k].col = x->name; c->s[k].cls = x->cls; }
        bl_f(&q, "UPDATE %i AS there SET ", real); for (uint32_t k = 0; k < c->n; k++) { char v[24]; snprintf(v, sizeof v, "v%u", k); bl_f(&q, k ? ", %i = coalesce(" : "%i = coalesce(", c->s[k].col); bl_f(&q, c->s[k].cls == 't' ? "nullif(there.%i, ''), here.%s)" : "there.%i, here.%s)", c->s[k].col, v); }
        vu_s(&q, " FROM (SELECT k"); for (uint32_t k = 0; k < c->n; k++) bl_f(&q, ", first_value(c%u) OVER (PARTITION BY g%u ORDER BY n %s) AS v%u", k, k, way, k);
        vu_s(&q, " FROM (SELECT k, n"); for (uint32_t k = 0; k < c->n; k++) bl_f(&q, ", c%u, count(c%u) OVER (ORDER BY n %s ROWS UNBOUNDED PRECEDING) AS g%u", k, k, way, k);
        bl_f(&q, " FROM (SELECT %s.%i AS k", b->alias, key[0]); for (uint32_t k = 0; k < c->n; k++) { bl_f(&q, c->s[k].cls == 't' ? ", nullif(%s.%i, '')" : ", %s.%i", b->alias, c->s[k].col); bl_f(&q, " AS c%u", k); }
        bl_f(&q, ", row_number() OVER (ORDER BY %s%s%s.\"\001n\") AS n FROM %s AS %s) AS a) AS b) AS here", by, *by ? ", " : "", b->alias, line, b->alias);
        bl_f(&q, " WHERE there.%i = here.k AND (", key[0]); for (uint32_t k = 0; k < c->n; k++) { bl_f(&q, c->s[k].cls == 't' ? "%s(nullif(there.%i, '') IS NULL" : "%s(there.%i IS NULL", k ? " OR " : "", c->s[k].col); bl_f(&q, " AND here.v%u IS NOT NULL)", k); }
        vu_s(&q, ")"); return cq_ask(b, &q, out);
    }
    if (!c->n) for (uint32_t k = 0; k < b->n; k++) { int is = 0; for (uint32_t z = 0; z < nk; z++) is |= !strcmp(key[z], b->c[k].name); if (is) continue; CqSet s; memset(&s, 0, sizeof s); s.col = b->c[k].name; if (cq_col(c, s)) return -1; }
    if (!c->n) return bl_no(b, "this table has only its key, and that is unique"), -1;
    vu_s(&w, "row_number() OVER (PARTITION BY "); for (uint32_t k = 0; k < c->n; k++) { const BlCol *x = bl_find_col(b, c->s[k].col); if (!x) return free(w.p), -1; bl_f(&w, k ? ", %s" : "%s", bl_low(b, x)); }
    bl_f(&w, " ORDER BY %s.\"\001m\" %s)", b->alias, way); const char *rank = bl_keep(b, &w);
    bl_f(&w, "(SELECT *, row_number() OVER (ORDER BY %s%s%s.\"\001n\") AS \"\001m\" FROM ", by, *by ? ", " : "", b->alias); bl_f(&w, "%s AS %s)", line, b->alias); line = bl_keep(b, &w);
    if (nk == 1) { bl_f(&q, "DELETE FROM %i WHERE %i IN (SELECT k FROM (SELECT %s.", real, key[0], b->alias); bl_f(&q, "%i AS k, %s AS r FROM %s AS %s) AS q WHERE r > 1)", key[0], rank, line, b->alias); return cq_ask(b, &q, out); }
    /* no key of one column: those that stay are put aside, and back into the empty table */
    VdbResult *r = NULL; char aside[40]; uint64_t z; if (v9_random64(&z)) return bl_no(b, "no random numbers"), -1; snprintf(aside, sizeof aside, "calc %016llx", (unsigned long long)z); WJBuf cols = {0};
    for (uint32_t k = 0; k < b->n; k++) if (!cq_follows(b, real, b->c[k].name)) bl_f(&cols, cols.n ? ", %i" : "%i", b->c[k].name);
    const char *own = bl_keep(b, &cols); bl_f(&q, "SELECT count(*) FROM %i", real); if (cq_ask(b, &q, &r)) return -1; const int64_t rows = cq_whole(r, 0); vdb_result_free(r); r = NULL;
    bl_f(&q, "CREATE TABLE %i AS SELECT %s, \"\001n\" FROM (SELECT *, %s AS \"\001r\" FROM ", aside, own, rank); bl_f(&q, "%s AS %s) AS q WHERE \"\001r\" = 1", line, b->alias); if (cq_ask(b, &q, NULL)) return -1;
    bl_f(&q, "DELETE FROM %i", real); if (cq_ask(b, &q, NULL)) return -1;
    bl_f(&q, "INSERT INTO %i (%s) SELECT %s FROM ", real, own, own); bl_f(&q, "%i ORDER BY \"\001n\"", aside); if (cq_ask(b, &q, &r)) return -1; r->changed = rows - r->changed;
    bl_f(&q, "DROP TABLE %i", aside); if (cq_ask(b, &q, NULL)) { vdb_result_free(r); return -1; }
    *out = r; return 0;
}
static int cq_go(CqCmd *c, VdbResult **out) {
    Bl *b = c->b; CqPlan p; memset(&p, 0, sizeof p); const char *w = NULL; WJBuf q = {0}, from = {0}, bad = {0}; VdbResult *r = NULL; char say[200] = "";
    if ((c->what == CQ_ADD || c->what == CQ_ALTER || c->what == CQ_SPLIT || c->what == CQ_CONVERT || c->what == CQ_TABLE) && b->d->frame && ((const PgFrame *)b->d->frame)->p->kind == QV_TRIGGER) return bl_no(b, "a trigger changes rows, not tables: this command belongs to procedures"), -1;
    if (c->what == CQ_TABLE) return cq_new(c, out);
    if (c->what == CQ_CONVERT) return cq_convert(c, out);
    if (c->what == CQ_UNIQUE || c->what == CQ_DOWN) return cq_order(c, out);
    if (c->what == CQ_ALTER && cq_alter(c)) return -1;
    if (cq_plan(c, &p, &w)) return -1;
    if (b->with.n) wjb_put(&from, b->with.p, b->with.n);
    const char *with = bl_keep(b, &from), *joins; wjb_put(&from, b->joins.p, b->joins.n); joins = bl_keep(b, &from);
    /* first: which cells cannot be worked out? */
    vu_s(&bad, "("); for (uint32_t k = 0; k < c->n; k++) bl_f(&bad, k ? " OR iserror(%s)" : "iserror(%s)", c->s[k].sql); vu_s(&bad, ")"); const char *err = bl_keep(b, &bad), *key = NULL;
    if (p.key) { const int at = bl_col(b->c, b->n, p.key); key = at < 0 ? NULL : b->c[at].sql; }
    bl_f(&q, "%s SELECT count(*)", with); bl_f(&q, ", count(CASE WHEN %s THEN 1 END)", w ? "bad" : "false"); vu_s(&q, ", count(CASE WHEN hit AND e THEN 1 END), count(CASE WHEN hit THEN 1 END), min(CASE WHEN e AND hit THEN k END), min(CASE WHEN bad THEN k END) FROM (SELECT ");
    bl_f(&q, "%s AS e, %s AS k, ", err, key ? key : "NULL"); if (w) bl_f(&q, "iserror(%s) AS bad, coalesce(try(%s), false) AS hit", w, w); else vu_s(&q, "false AS bad, true AS hit");
    bl_f(&q, " FROM %s AS %s%s) AS cells", b->from, b->alias, joins);
    if (cq_ask(b, &q, &r)) return -1;
    const int64_t wrong = cq_whole(r, 2), odd = cq_whole(r, 1), rows = cq_whole(r, 3); char first[160] = ""; if (p.key && vdb_result_rows(r) && (wrong || odd)) { char z[64]; cq_shown(vdb_result_cell(r, 0, odd && !c->err ? 5 : 4), z, sizeof z); snprintf(first, sizeof first, ", one of them where %.24s is %s", p.key, z); }
    vdb_result_free(r); r = NULL;
    if (odd && !c->err) return bl_no(b, "the condition cannot be worked out for %lld rows%s", (long long)odd, first), -1;
    if (wrong && !c->err) return bl_no(b, "%lld of %lld rows cannot be worked out%s. Nothing was changed: IFERROR in the formula, or ON ERROR EMPTY%s behind the command", (long long)wrong, (long long)rows, first, c->what == CQ_SET || c->what == CQ_FILL ? " or ON ERROR KEEP" : ""), -1;
    if (wrong || odd) snprintf(say, sizeof say, "%lld cells could not be worked out and %s", (long long)(wrong + odd), c->err == 2 ? "stay as they were" : "are empty");
    if (c->what == CQ_ADD) {
        CqSet *s = &c->s[0]; const char *type = s->type;
        if (!type) switch (s->cls) {                                  /* what its values are */
        case 't': type = "TEXT"; break; case 'b': type = "BOOLEAN"; break; case 'd': type = "DATE"; break; case 'm': type = "TIMESTAMP"; break;
        default: {
            bl_f(&q, "%s SELECT DISTINCT typeof(v) FROM (SELECT try(%s) AS v", with, s->sql); bl_f(&q, " FROM %s AS %s%s) AS cells", b->from, b->alias, joins); if (cq_ask(b, &q, &r)) return -1;
            type = cq_kind(r, 0, c->values); vdb_result_free(r); r = NULL;
        } }
        if (!c->values) {
            /* in the rules of a table its columns have no alias */
            for (uint32_t k = 0; k < b->n; k++) { WJBuf z = {0}; bl_f(&z, "%i", b->c[k].name); b->c[k].sql = bl_keep(b, &z); }
            const char *x = cq_text(b, s->f, 'v', &s->cls); if (!x) return -1;
            bl_f(&q, "ALTER TABLE %i ADD COLUMN %i ", p.real, s->col); vu_s(&q, type); bl_f(&q, c->err ? " GENERATED ALWAYS AS (try(%s)) STORED" : " GENERATED ALWAYS AS (%s) STORED", x);
            if (cq_ask(b, &q, &r)) return -1;
            if (cq_typed(b, p.real, s->col, s->f)) { vdb_result_free(r); return -1; }
            *out = r; if (*say) snprintf(r->notice, sizeof r->notice, "%s", say); return 0;
        }
        bl_f(&q, "ALTER TABLE %i ADD COLUMN %i ", p.real, s->col); vu_s(&q, type); if (cq_ask(b, &q, NULL)) return -1;
    }
    for (uint32_t k = 0; k < c->n; k++) if (c->s[k].fresh) { bl_f(&q, "ALTER TABLE %i ADD COLUMN %i TEXT", p.real, c->s[k].col); if (cq_ask(b, &q, NULL)) return -1; }
    if (p.apart) {
        bl_f(&q, "UPDATE %i AS there SET ", p.real); for (uint32_t k = 0; k < c->n; k++) { char v[24]; snprintf(v, sizeof v, "v%u", k); bl_f(&q, k ? ", %i = " : "%i = ", c->s[k].col); if (c->err == 2) { bl_f(&q, "CASE WHEN here.e%u THEN there.%i ELSE here.", k, c->s[k].col); vu_s(&q, v); vu_s(&q, " END"); } else { vu_s(&q, "here."); vu_s(&q, v); } }
        bl_f(&q, " FROM (%s SELECT %s AS k", with, key); for (uint32_t k = 0; k < c->n; k++) { bl_f(&q, ", try(%s) AS v%u", c->s[k].sql, k); bl_f(&q, ", iserror(%s) AS e%u", c->s[k].sql, k); }
        if (w) bl_f(&q, ", coalesce(try(%s), false) AS hit", w); else vu_s(&q, ", true AS hit");
        bl_f(&q, " FROM %s AS %s%s) AS here", b->from, b->alias, joins); bl_f(&q, " WHERE there.%i = here.k AND here.hit", p.key);
    } else {
        bl_f(&q, "UPDATE %i AS %s SET ", p.real, b->alias); for (uint32_t k = 0; k < c->n; k++) { const CqSet *s = &c->s[k]; bl_f(&q, k ? ", %i = " : "%i = ", s->col); if (c->err == 2) bl_f(&q, "CASE WHEN iserror(%s) THEN %s.%i ELSE try(%s) END", s->sql, b->alias, s->col, s->sql); else bl_f(&q, "try(%s)", s->sql); }
        if (w) bl_f(&q, " WHERE coalesce(try(%s), false)", w);
    }
    if (cq_ask(b, &q, &r)) return -1;
    if (c->what == CQ_ALTER && cq_altered(c, &p)) { vdb_result_free(r); return -1; }
    if (*say) snprintf(r->notice, sizeof r->notice, "%s", say);
    *out = r; return 0;
}
/* one command, whole. In a transaction that is open it is part of it: who opened it undoes it */
static int cq_run_in(Vdb *d, const char *text, uint64_t n, VdbResult **out, char *err, size_t errlen) {
    Bl b; WJDoc o; CqCmd c; const int own = !d->in; int rc = 0; *out = NULL; if (errlen) *err = 0; memset(&c, 0, sizeof c); c.b = &b; char e[300];
    if (!cq_start(&b, &o, d, err, errlen) && !cq_read(&c, text, n) && (!own || !(rc = vdb_begin(d, 1, err, errlen)))) {
        cq_go(&c, out); if (!b.bad && own) rc = vdb_commit(d, err, errlen);
        if (own && d->in) { vdb_rollback(d, NULL, e, sizeof e); d->broken = 0; }
    }
    if (b.bad) rc = b.bad < 0 ? b.bad : VU_E_ARG;
    if (rc) { vdb_result_free(*out); *out = NULL; }
    cq_shut(&b, &o); vt_code = 0; return rc > 0 ? VU_E_OTHER : rc;
}
static int cq_run(Vdb *d, const char *text, uint64_t n, VdbResult **out, char *err, size_t errlen) { VFaults *const had = vf_begin(d); const int rc = cq_run_in(d, text, n, out, err, errlen); vf_leave(d, had, rc, err); return rc; }
#endif
