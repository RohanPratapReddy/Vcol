/* run.c: programs: functions, procedures and the bodies of triggers, in the SQL of Vcol. A text becomes a list of steps; a step is an expression, a command, or a jump. db.c includes this file
 * behind sql/query.c. Commands inside a program go through qx_one like all others, always inside a transaction. A name in them that is no column is a variable (pg_name, from qn_bind).
 *   DECLARE x type [= e]; SET x = e; SET NEW.c = e; SET (x, y) = SELECT ..; SELECT .. INTO x, y ..; IF, CASE, WHILE c LOOP, LOOP, FOR r IN query LOOP, FOR i IN a TO b [STEP c] LOOP, EXIT, CONTINUE [WHEN c],
 *   RETURN [e]; RAISE e; RAISE NOTICE e; CALL p(..); DOCUMENT e [INTO x]; NULL; BEGIN .. END; and the commands that change rows and tables. */

enum { PO_SQL, PO_SET, PO_JZ, PO_JMP, PO_FROM, PO_NEXT, PO_OPEN, PO_ROW, PO_RET, PO_RAISE, PO_NOTE, PO_CALL, PO_DOC, PO_KEY, PO_NULL, PO_LAST };
enum { PV_ONE, PV_ROW, PV_NEW, PV_OLD, PV_LOOP };
#define PG_DEEP 32                                                    /* programs that call each other */
#define PG_STEPS 50000000ull                                          /* for one command of the caller */
typedef struct { const char *tab, *col; } PgRef;
typedef struct { XE *e; const char *text; PgRef *ref; uint32_t nref; int slow; } PgEx;      /* e with its names as parameters, in the order of ref; slow: it has a subquery or a function of the user, and is run as a command */
typedef struct { int32_t var; const char *col; } PgTo;                /* col: of NEW */
typedef struct { int op, loops; uint32_t to, at, len; int32_t var; PgEx **e; uint32_t ne; PgTo *into; uint32_t ninto; const char *name, *sql; } PgIns;      /* at, len: the place in the text */
typedef struct { const char *name; int kind, mode, to, sc; uint32_t wide, a, b; } PgDef;      /* mode: 1 OUT, 2 INOUT. a, b: its type in the text */
enum { PP_NAME, PP_TIME, PP_EVENTS, PP_TABLE, PP_EACH, PP_WHEN, PP_PARAMS, PP_RETURNS, PP_BODY, PP_N };      /* the parts of a program in its text, in their order; those that are not there have the place where they would be */
typedef struct PgProg {
    XMem mem; int kind; const char *name, *text; uint32_t npar; PgDef *v; uint32_t nv; PgIns *i; uint32_t ni; PgDef ret;
    int when, events, each; const char **of; uint32_t nof; const char *tab; uint32_t part[PP_N][2]; PgEx *cond;      /* of a trigger. when: 0 BEFORE, 1 AFTER, 2 AFTER COMMIT; events: 1 INSERT, 2 UPDATE, 4 DELETE */
} PgProg;
typedef struct { const W5In *in, *more; uint32_t n, nmore; uint64_t at, mat; const VuSchema *c; const VRules *ru; XVal *v; uint8_t *st; XMem *mem; } PgRow;      /* a row of a change: row at of in, and what in does not have from row mat of more. st: 0 not looked at, 1 read, 2 set by the program, 3 of a kind that programs cannot read */
typedef struct { XVal v; uint8_t *own; uint64_t cap; VdbResult *res; uint64_t at; int64_t end, by; } PgVar;
typedef struct PgFrame { PgProg *p; PgVar *v; struct PgFrame *up; PgRow *nw, *ol; XMem mem; XVal ret; VdbResult *last; WJBuf *note; int ro, deep, trig; uint32_t pc; } PgFrame;

static void pg_free(void *made) { PgProg *p = (PgProg *)made; if (p) { XMem m = p->mem; xm_free(&m); free(p); } }

/* ---- text -> steps */
#define PG_ERRS 20u
typedef struct { QMark mark; WJBuf vars; uint32_t nerr; struct { uint64_t at; char *text; } e[PG_ERRS]; uint64_t fixed; int told; } PgMore;      /* for a tool: what the words are, the names of the variables, and all mistakes */
static void pg_more_free(PgMore *m) { for (uint32_t k = 0; k < m->nerr; k++) free(m->e[k].text); free(m->mark.v); free(m->vars.p); memset(m, 0, sizeof *m); }
static void pg_wrong(PgMore *m, uint64_t at, const char *text) { for (uint32_t k = 0; k < m->nerr; k++) if (m->e[k].at == at || !strcmp(m->e[k].text, text)) return; if (m->nerr < PG_ERRS) { m->e[m->nerr].at = at; m->e[m->nerr++].text = v9_strdup(text); } }
typedef struct { Qp p; PgProg *o; int deep; uint32_t *brk; uint32_t nbrk; int loops; uint32_t top; uint64_t begin, wrong; PgMore *more; } PgIn;      /* begin: of the expression; wrong: where the wrong word stands, + 1. brk: jumps out of the loop at hand, their targets are not known yet */
static int pg_need(PgIn *g, const char *w) { return qp_want(&g->p, w); }
static char *pg_cut(PgIn *g, uint64_t a, uint64_t b) { return (char *)(uintptr_t)qp_dup(&g->p, g->p.in.p + a, b > a ? b - a : 0); }
static uint64_t pg_from(PgIn *g) { sq_next(&g->p.q); g->p.q.back = 1; return g->p.q.from; }      /* where the next word begins */
static uint64_t pg_upto(PgIn *g) { sq_next(&g->p.q); g->p.q.back = 1; return g->p.q.upto; }      /* where the last one ended */
static int32_t pg_var(const PgProg *o, const char *name) { for (uint32_t k = o->nv; k-- > 0;) if (o->v[k].name && !strcasecmp(o->v[k].name, name)) return (int32_t)k; return -1; }
static int32_t pg_def(PgIn *g, const char *name, int kind) {
    PgProg *o = g->o; Qp *p = &g->p;
    if (name) { const int32_t was = pg_var(o, name); if (was >= 0) { if (kind != PV_ONE && o->v[was].kind == kind) return was; return QP_NO("'%s' is declared twice", name); } }
    if (qp_more(&g->p, &o->v, o->nv, sizeof *o->v)) return -1;
    memset(&o->v[o->nv], 0, sizeof *o->v); o->v[o->nv].name = name; o->v[o->nv].kind = kind;
    return (int32_t)o->nv++;
}
static int pg_fix(PgIn *g, const char *w, uint64_t at);
static void tg_say(Vdb *d, WJBuf *n);
static PgIns *pg_ins(PgIn *g, int op, uint64_t at) { PgProg *o = g->o; if (qp_more(&g->p, &o->i, o->ni, sizeof *o->i)) return NULL; PgIns *i = &o->i[o->ni++]; memset(i, 0, sizeof *i); i->op = op; i->at = (uint32_t)at; i->var = -1; return i; }
static void pg_point(PgIn *g, const char *w) {                       /* the message is about w, somewhere in the expression that was just read */
    const char *t = (const char *)g->p.in.p; const size_t n = strlen(w);
    for (uint64_t a = g->begin; a + n <= g->p.in.at && !g->wrong; a++) if (!strncasecmp(t + a, w, n) && (!a || !(isalnum((uint8_t)t[a - 1]) || t[a - 1] == '_')) && !(isalnum((uint8_t)t[a + n]) || t[a + n] == '_')) g->wrong = a + 1;
}
static int pg_names(PgIn *g, PgEx *x, XE *e) {                        /* names become parameters */
    Qp *p = &g->p; if (!e) return 0;
    if (e->op == XO_PARAM) return QP_NO("a program has variables, not parameters");
    if (e->op == XO_SLOT || e->op == XO_CALL || (e->op == XO_FN && (e->fn->f == xf_dbname || e->fn->f == xf_user))) x->slow = 1;
    if (e->op == XO_COL && e->own) {
        const QName *n = (const QName *)e->own; const int32_t v = pg_var(g->o, n->tab ? n->tab : n->col); uint32_t k = 0;
        if (!x->slow && v < 0) pg_point(g, n->tab ? n->tab : n->col);
        if (!x->slow && v < 0) return n->tab ? QP_NO("there is no variable '%s.%s'", n->tab, n->col) : QP_NO("there is no variable '%s'", n->col);
        while (k < x->nref && (strcmp(x->ref[k].col, n->col) || !x->ref[k].tab != !n->tab || (n->tab && strcmp(x->ref[k].tab, n->tab)))) k++;
        if (k == x->nref) { if (qp_more(p, &x->ref, k, sizeof *x->ref)) return -1; x->ref[k].tab = n->tab; x->ref[k].col = n->col; x->nref++; }
        e->op = XO_PARAM; e->at = k; e->own = NULL;
    }
    for (uint32_t k = 0; k < e->n; k++) if (pg_names(g, x, e->a[k])) return -1;
    return 0;
}
static int pg_slow(const XE *e) { if (!e) return 0; if (e->op == XO_SLOT || e->op == XO_CALL || (e->op == XO_FN && (e->fn->f == xf_dbname || e->fn->f == xf_user))) return 1; for (uint32_t k = 0; k < e->n; k++) if (pg_slow(e->a[k])) return 1; return 0; }
static PgEx *pg_ex(PgIn *g) {
    Qp *p = &g->p; const uint64_t a = pg_from(g); g->begin = a; XE *e = qp_expr(p); if (!e || p->q.bad) return NULL;
    const uint64_t b = pg_upto(g); PgEx *x = (PgEx *)qp_get(p, sizeof *x); if (!x || !(x->text = pg_cut(g, a, b))) return NULL;
    x->slow = pg_slow(e); x->e = e;
    return !x->slow && pg_names(g, x, e) ? NULL : x;
}
static int pg_add(PgIn *g, PgIns *i, PgEx *e) { if (!e || qp_more(&g->p, &i->e, i->ne, sizeof *i->e)) return -1; i->e[i->ne++] = e; return 0; }
static int pg_type(PgIn *g, PgDef *d) { d->a = d->b = (uint32_t)pg_from(g); if (qp_type(&g->p, &d->to, &d->sc)) return -1; d->wide = g->p.wide; d->b = (uint32_t)pg_upto(g); return 0; }
static int pg_to(PgIn *g, PgTo **v, uint32_t *n) {                    /* one place for a value: x, NEW.c */
    Qp *p = &g->p; const char *a = qp_name(p); int32_t k; if (!a) return -1;
    if (qp_more(p, v, *n, sizeof **v)) return -1;
    PgTo *t = &(*v)[*n]; memset(t, 0, sizeof *t);
    if ((k = pg_var(g->o, a)) < 0) return QP_NO("there is no variable '%s'", a);
    if (sq_take(&p->q, ".")) { if (!(t->col = qp_name(p))) return -1; qp_mark(p, QK_COLUMN); if (g->o->v[k].kind != PV_NEW || g->o->when || !g->o->each || g->o->events == 4) return QP_NO("'%s.%s' cannot be set: only NEW in a BEFORE trigger for rows", a, t->col); }
    else if (g->o->v[k].kind != PV_ONE) return QP_NO("'%s' cannot be set", a);
    t->var = k; ++*n;
    return 0;
}
static int pg_calc(const char *sql);                                 /* trig.c: does it begin with CALC? */
static uint64_t cq_end(const char *t, uint64_t n, int *open);          /* utils/blocks/calc.c: where it ends */
/* a command up to one of the words end (at the level of the command itself). SELECT a INTO x FROM t: the part with INTO becomes spaces, so places stay */
static char *pg_command_text(PgIn *g, const char *end, PgTo **into, uint32_t *ninto, uint64_t *a, uint64_t *b) {
    Qp *p = &g->p; int deep = 0, cases = 0, first = 1, may = 0; uint64_t from = 0, upto = 0, one = pg_from(g); *a = one;
    if (qp_look(p, "calc")) {                                         /* read as Excel does */
        int open; const char *t = (const char *)p->in.p; sq_next(&p->q); const uint64_t at = p->q.from, n = cq_end(t + at, p->in.n - at, &open);
        if (open || t[at + n] != ';') { QP_NO(open ? "a quote or a bracket has no end" : "the command has no end: ';' was expected"); return NULL; }
        *a = at; *b = at + n; p->in.at = at + n; return pg_cut(g, *a, *b);
    }
    for (;;) {
        const int t = sq_next(&p->q);
        if (p->q.bad) return NULL;
        if (t == SQ_END) { QP_NO("the command has no end: '%s' was expected", end); return NULL; }
        if (first) { may = sq_is(&p->q, "select") || sq_is(&p->q, "with") || sq_is(&p->q, "values"); first = 0; }
        if (t == SQ_SIGN) { if (p->q.s.p[0] == '(') deep++; if (p->q.s.p[0] == ')') deep--; }
        if (sq_is(&p->q, "case")) cases++; else if (cases && sq_is(&p->q, "end")) { cases--; continue; }
        if (sq_is(&p->q, "returning")) may = 1;
        if (!deep && !cases && sq_is(&p->q, end)) { *b = p->q.upto; p->q.back = 1; break; }
        if (into && may && !deep && !from && sq_is(&p->q, "into")) { from = p->q.from; do if (pg_to(g, into, ninto)) return NULL; while (sq_take(&p->q, ",")); upto = pg_upto(g); }
        if (t == SQ_SIGN && p->q.s.p[0] == ';') { QP_NO("the command has no end: '%s' was expected", end); return NULL; }
    }
    char *s = pg_cut(g, *a, *b);
    if (s && upto > from) for (uint64_t k = from; k < upto && k < *b; k++) if (s[k - *a] != '\n') s[k - *a] = ' ';
    return s;
}
/* is it a command at all? Tables and columns are looked at when it runs */
static int pg_syntax(PgIn *g, const char *text, uint64_t at) {
    if (pg_calc(text)) return 0;           /* its formulas are looked at when it runs, as tables and columns are */
    char e[500] = ""; XMem m = {0}; Qp p; memset(&p, 0, sizeof p); cv_mem(&p.in, text, strlen(text)); p.q.in = &p.in; p.q.kind = SQ_VCOL; p.q.max = strlen(text) + 1; p.q.err = e; p.q.errlen = sizeof e; p.mem = &m; p.top = 1; p.mark = g->p.mark; p.mbase = g->p.mbase + at;
    QCmd c; memset(&c, 0, sizeof c); QWith *w = NULL; uint32_t nw = 0; int rec = 0, bad = 0;
    sq_next(&p.q);
    if (sq_is(&p.q, "with")) { p.top = 2; bad = qp_with(&p, &w, &nw, &rec); p.top = 1; sq_next(&p.q); }
    if (!bad && (sq_is(&p.q, "select") || sq_is(&p.q, "values") || sq_is(&p.q, "table") || sq_is(&p.q, "("))) { p.q.back = 1; bad = !(c.q = qp_after(&p, NULL, 0, 0)) || qp_end(&p, 1); }
    else if (!bad && sq_is(&p.q, "merge")) bad = qp_merge(&p, &c) || qp_end(&p, 1);
    else if (!bad && (sq_is(&p.q, "insert") || sq_is(&p.q, "replace") || sq_is(&p.q, "update") || sq_is(&p.q, "delete"))) bad = qp_change(&p, &c) || qp_end(&p, 1);
    if (!bad && p.nparam) { bad = 1; snprintf(e, sizeof e, "a program has variables, not parameters"); }
    if (bad || p.q.bad) { g->p.q.from = at + p.q.from; Qp *q = &g->p; bad = 1; (void)(q->q.bad ? 0 : (q->q.bad = vu_fail(q->q.err, q->q.errlen, p.q.bad ? p.q.bad : VU_E_ARG, "%s", e))); }
    free(p.q.s.p); cv_close(&p.in); xm_free(&m);
    return bad ? -1 : 0;
}
static int pg_block(PgIn *g);
/* a tool wants all mistakes: this one is noted, and it goes on behind the next semicolon, or at the word w (then a step stands in for what is missing). 0: no, it ends here */
static int pg_fix(PgIn *g, const char *w, uint64_t from) {
    static const char *const end[] = {"end", "else", "elseif", "elsif", "when"}; PgMore *m = g->more; Qp *p = &g->p; int cases = 0; if (!m || !p->q.bad) return 0;
    uint64_t at = g->wrong ? g->wrong - 1 : p->q.from; g->wrong = 0;
    if (!m->told) pg_wrong(m, at, p->q.err);
    m->told = 0; if (at < m->fixed) at = m->fixed;
    if (m->nerr >= PG_ERRS) { m->told = 1; return 0; }
    p->q.bad = 0; p->q.back = 0; p->q.err[0] = 0; p->in.at = at;
    for (int first = 1;; first = 0) {
        const int t = sq_next(&p->q); if (t == SQ_END) break;
        if (w && !cases && sq_is(&p->q, w)) { p->q.back = 1; m->fixed = p->q.from; return pg_ins(g, PO_NULL, from) != NULL; }
        if (sq_is(&p->q, "case")) cases++; else if (cases && sq_is(&p->q, "end")) { cases--; continue; }
        if (!w && first) for (int k = 0; k < 5; k++) if (sq_is(&p->q, end[k])) { p->q.back = 1; return 1; }
        if (t == SQ_SIGN && p->q.s.p[0] == ';') { if (w) { p->q.back = 1; break; } m->fixed = p->in.at; return 1; }
    }
    m->told = 1; if (!p->q.bad) p->q.bad = VU_E_ARG;
    return 0;
}
static void pg_here(PgIn *g, uint32_t ins) { g->o->i[ins].to = g->o->ni; }
static int pg_loop(PgIn *g, uint32_t again) {                         /* the body, then back to again; EXIT comes here */
    uint32_t *was = g->brk, n = g->nbrk; const uint32_t top = g->top; g->brk = NULL; g->nbrk = 0; g->top = again; g->loops++;
    if (pg_need(g, "loop") || pg_block(g) || pg_need(g, "end") || pg_need(g, "loop")) return -1;
    PgIns *i = pg_ins(g, PO_JMP, pg_from(g)); if (!i) return -1; i->to = again;
    for (uint32_t k = 0; k < g->nbrk; k++) pg_here(g, g->brk[k]);
    g->brk = was; g->nbrk = n; g->top = top; g->loops--;
    return 0;
}
static int pg_jump(PgIn *g, uint32_t **v, uint32_t *n) { if (qp_more(&g->p, v, *n, sizeof **v)) return -1; (*v)[(*n)++] = g->o->ni - 1; return 0; }
static int pg_when(PgIn *g, uint64_t at) { PgEx *e = pg_ex(g); PgIns *i = e ? pg_ins(g, PO_JZ, at) : NULL; return i ? pg_add(g, i, e) : -1; }      /* goes on only when it is true */
static int pg_if(PgIn *g, uint64_t at) {
    uint32_t *end = NULL, n = 0;
    for (;;) {
        if (pg_when(g, at) && !pg_fix(g, "then", at)) return -1;
        const uint32_t no = g->o->ni - 1;
        if (pg_need(g, "then") || pg_block(g) || !pg_ins(g, PO_JMP, pg_from(g)) || pg_jump(g, &end, &n)) return -1;
        pg_here(g, no);
        at = pg_from(g);
        if (sq_take(&g->p.q, "elseif") || sq_take(&g->p.q, "elsif")) continue;
        if (sq_take(&g->p.q, "else") && pg_block(g)) return -1;
        break;
    }
    for (uint32_t k = 0; k < n; k++) pg_here(g, end[k]);
    return pg_need(g, "end") || pg_need(g, "if") ? -1 : 0;
}
static int pg_case(PgIn *g, uint64_t at) {                            /* CASE [x] WHEN a THEN ..: x is one value, taken once */
    Qp *p = &g->p; uint32_t *end = NULL, n = 0; int32_t v = -1; int some = 0;
    if (!qp_look(p, "when")) {
        PgEx *e = pg_ex(g); PgIns *i; if (!e || (v = pg_def(g, NULL, PV_LOOP)) < 0 || !(i = pg_ins(g, PO_SET, at)) || pg_add(g, i, e)) return -1;
        i->into = (PgTo *)qp_get(p, sizeof *i->into); if (!i->into) return -1; i->into->var = v; i->ninto = 1;
    }
    while (at = pg_from(g), sq_take(&p->q, "when")) {
        PgEx *e = pg_ex(g); PgIns *i = e ? pg_ins(g, PO_JZ, at) : NULL; if (i && !pg_add(g, i, e)) i->var = v; else if (!pg_fix(g, "then", at)) return -1;
        const uint32_t no = g->o->ni - 1; some = 1;
        if (pg_need(g, "then") || pg_block(g) || !pg_ins(g, PO_JMP, pg_from(g)) || pg_jump(g, &end, &n)) return -1;
        pg_here(g, no);
    }
    if (!some) return QP_NO("CASE needs WHEN");
    if (sq_take(&p->q, "else") && pg_block(g)) return -1;
    for (uint32_t k = 0; k < n; k++) pg_here(g, end[k]);
    return pg_need(g, "end") || pg_need(g, "case") ? -1 : 0;
}
static int pg_for(PgIn *g, uint64_t at) {
    Qp *p = &g->p; const char *name = qp_name(p); int32_t v; PgIns *i; if (!name || pg_need(g, "in")) goto fix;
    if (qp_look(p, "select") || qp_look(p, "with") || qp_look(p, "values")) {
        uint64_t a, b; char *s = pg_command_text(g, "loop", NULL, NULL, &a, &b);
        if (!s || pg_syntax(g, s, a) || (v = pg_def(g, name, PV_ROW)) < 0 || !(i = pg_ins(g, PO_OPEN, at))) goto fix;
        i->sql = s; i->var = v; const uint32_t top = g->o->ni; if (!(i = pg_ins(g, PO_ROW, at))) return -1; i->var = v;
        if (pg_loop(g, top)) return -1;
        pg_here(g, top); return 0;
    }
    PgEx *a, *b, *c; a = pg_ex(g); c = NULL; if (!a || pg_need(g, "to") || !(b = pg_ex(g)) || (sq_take(&p->q, "step") && !(c = pg_ex(g)))) goto fix;
    if ((v = pg_def(g, name, PV_LOOP)) < 0 || !(i = pg_ins(g, PO_FROM, at)) || pg_add(g, i, a) || pg_add(g, i, b) || (c && pg_add(g, i, c))) goto fix;
    i->var = v; const uint32_t top = g->o->ni; if (!(i = pg_ins(g, PO_NEXT, at))) return -1; i->var = v;
    if (pg_loop(g, top)) return -1;
    pg_here(g, top); return 0;
fix:
    if (!pg_fix(g, "loop", at)) return -1;
    if (name && pg_var(g->o, name) < 0) (void)pg_def(g, name, PV_ROW);
    return pg_loop(g, g->o->ni - 1);
}
static int pg_step(PgIn *g) {
    Qp *p = &g->p; const uint64_t at = pg_from(g); const uint32_t first = g->o->ni; PgIns *i; PgEx *e; int block = 0;
    if (qp_enter(p)) return -1;
    if (sq_take(&p->q, "begin")) { if (pg_block(g) || pg_need(g, "end")) return -1; block = 1; }
    else if (sq_take(&p->q, "declare")) {
        const char *n = qp_name(p); int32_t v; if (!n || (v = pg_def(g, n, PV_ONE)) < 0) return -1;
        PgDef d = g->o->v[v]; if (pg_type(g, &d)) return -1; g->o->v[v] = d;
        if (!(i = pg_ins(g, PO_SET, at)) || !(i->into = (PgTo *)qp_get(p, sizeof *i->into))) return -1;
        i->into->var = v; i->ninto = 1;
        const uint32_t no = g->o->ni - 1; if (sq_take(&p->q, "=") || sq_take(&p->q, "default")) { if (!(e = pg_ex(g))) return -1; pg_add(g, &g->o->i[no], e); }
    } else if (sq_take(&p->q, "set")) {
        PgTo *t = NULL; uint32_t n = 0;
        if (sq_take(&p->q, "(")) {
            do if (pg_to(g, &t, &n)) return -1; while (sq_take(&p->q, ","));
            uint64_t a, b; char *s; if (pg_need(g, ")") || pg_need(g, "=") || !(s = pg_command_text(g, ";", NULL, NULL, &a, &b)) || pg_syntax(g, s, a) || !(i = pg_ins(g, PO_SQL, at))) return -1;
            i->sql = s; i->into = t; i->ninto = n;
        } else { if (pg_to(g, &t, &n) || pg_need(g, "=") || !(e = pg_ex(g)) || !(i = pg_ins(g, PO_SET, at)) || pg_add(g, i, e)) return -1; i->into = t; i->ninto = n; }
    } else if (sq_take(&p->q, "if")) { if (pg_if(g, at)) return -1; }
    else if (sq_take(&p->q, "case")) { if (pg_case(g, at)) return -1; }
    else if (sq_take(&p->q, "while")) { if (pg_when(g, at) && !pg_fix(g, "loop", at)) return -1; const uint32_t no = g->o->ni - 1; if (pg_loop(g, no)) return -1; pg_here(g, no); }
    else if (qp_look(p, "loop")) { if (pg_loop(g, g->o->ni)) return -1; }
    else if (sq_take(&p->q, "for")) { if (pg_for(g, at)) return -1; }
    else if (qp_look(p, "exit") || qp_look(p, "continue")) {
        const int out = qp_look(p, "exit"); sq_next(&p->q); uint32_t no = UINT32_MAX;
        if (!g->loops) return QP_NO("%s stands outside of a loop", out ? "EXIT" : "CONTINUE");
        if (sq_take(&p->q, "when")) { if (pg_when(g, at)) return -1; no = g->o->ni - 1; }
        if (!(i = pg_ins(g, PO_JMP, at))) return -1;
        i->to = g->top; if (out && pg_jump(g, &g->brk, &g->nbrk)) return -1;
        if (no != UINT32_MAX) pg_here(g, no);
    } else if (sq_take(&p->q, "return")) {
        if (g->o->kind == QV_FUNCTION) { if (!(e = pg_ex(g)) || !(i = pg_ins(g, PO_RET, at)) || pg_add(g, i, e)) return -1; } else if (!pg_ins(g, PO_RET, at)) return -1;
    } else if (sq_take(&p->q, "raise")) { const int note = sq_take(&p->q, "notice"); if (!note) sq_take(&p->q, "exception"); if (!(e = pg_ex(g)) || !(i = pg_ins(g, note ? PO_NOTE : PO_RAISE, at)) || pg_add(g, i, e)) return -1; }
    else if (sq_take(&p->q, "null")) { if (!pg_ins(g, PO_NULL, at)) return -1; }
    else if (sq_take(&p->q, "key")) {                                /* KEY 'incr', name INTO n */
        if (g->o->kind == QV_FUNCTION) return QP_NO("a function only reads: KEY belongs to procedures and triggers");
        if (!(i = pg_ins(g, PO_KEY, at))) return -1;
        const size_t me = (size_t)(i - g->o->i); do if (!(e = pg_ex(g)) || pg_add(g, &g->o->i[me], e)) return -1; while (sq_take(&p->q, ","));
        if (sq_take(&p->q, "into") && pg_to(g, &g->o->i[me].into, &g->o->i[me].ninto)) return -1;
    }
    else if (sq_take(&p->q, "document")) {
        if (g->o->kind == QV_FUNCTION) return QP_NO("a function only reads: DOCUMENT belongs to procedures and triggers");
        if (!(e = pg_ex(g)) || !(i = pg_ins(g, PO_DOC, at)) || pg_add(g, i, e)) return -1;
        if (sq_take(&p->q, "into") && pg_to(g, &i->into, &i->ninto)) return -1;
    } else if (sq_take(&p->q, "call")) {
        const char *n = qp_name(p); if (n) qp_mark(p, QK_PROC); if (!n || !(i = pg_ins(g, PO_CALL, at))) return -1;
        i->name = n; if (pg_need(g, "(")) return -1;
        if (!sq_take(&p->q, ")")) { do if (pg_add(g, i, pg_ex(g))) return -1; while (sq_take(&p->q, ",")); if (pg_need(g, ")")) return -1; }
    } else {
        static const char *const may[] = {"select", "values", "with", "insert", "replace", "update", "delete", "merge", "calc", "truncate", "create", "drop", "alter", "refresh"}; int ok = 0, k; sq_next(&p->q);
        for (k = 0; k < (int)(sizeof may / sizeof *may) && !ok; k++) ok = sq_is(&p->q, may[k]);
        if (!ok) return QP_NO("a program cannot have '%.60s' here", qp_here(p));
        if (g->o->kind == QV_FUNCTION && k > 3) return QP_NO("a function only reads: '%.60s' belongs to procedures and triggers", qp_here(p));
        if (g->o->kind == QV_TRIGGER && k > 9) return QP_NO("a trigger changes rows, not tables: '%.60s' belongs to procedures", qp_here(p));
        p->q.back = 1;
        PgTo *t = NULL; uint32_t n = 0; uint64_t a, b; char *s = pg_command_text(g, ";", &t, &n, &a, &b);
        if (!s || pg_syntax(g, s, a) || !(i = pg_ins(g, PO_SQL, at))) return -1;
        i->sql = s; i->into = t; i->ninto = n;
    }
    p->deep--;
    const uint64_t end = pg_upto(g);
    for (uint32_t k = first; k < g->o->ni; k++) if (g->o->i[k].at == at) g->o->i[k].len = (uint32_t)(end - at);
    return block ? (sq_take(&p->q, ";"), 0) : pg_need(g, ";");
}
static int pg_block(PgIn *g) {
    static const char *const end[] = {"end", "else", "elseif", "elsif", "when"};
    for (;;) {
        for (int k = 0; k < 5; k++) if (qp_look(&g->p, end[k])) return 0;
        const PgIn was = *g; if (!g->p.q.bad && !pg_step(g)) continue;
        if (!pg_fix(g, NULL, 0)) return -1;
        g->p.deep = was.p.deep; g->brk = was.brk; g->nbrk = was.nbrk; g->loops = was.loops; g->top = was.top;
    }
}
static int pg_params(PgIn *g) {
    Qp *p = &g->p; if (pg_need(g, "(")) return -1;
    if (!sq_take(&p->q, ")")) { do {
        int mode = 0; if (qp_look(p, "in") || qp_look(p, "out") || qp_look(p, "inout")) { sq_next(&p->q); mode = sq_is(&p->q, "out") ? 1 : sq_is(&p->q, "inout") ? 2 : 0; }
        const char *n = qp_name(p); int32_t v; if (!n || (v = pg_def(g, n, PV_ONE)) < 0) return -1;
        if (mode && g->o->kind == QV_FUNCTION) return QP_NO("a function gives one value: OUT belongs to procedures");
        PgDef d = g->o->v[v]; d.mode = mode; if (pg_type(g, &d)) return -1; g->o->v[v] = d;
    } while (sq_take(&p->q, ",")); if (pg_need(g, ")")) return -1; }
    g->o->npar = g->o->nv;
    return 0;
}
/* CREATE [OR REPLACE] FUNCTION | PROCEDURE | TRIGGER ..: the word CREATE is the first of text. used: how much of it belongs to the command; at: where a mistake is */
static int pg_make_go(const char *text, uint64_t n, PgProg **out, int *replace, uint64_t *used, uint64_t *at, char *err, size_t errlen, PgMore *more) {      /* more: for a tool */
#define PG_A(x) (o->part[x][0] = (uint32_t)pg_from(g))
#define PG_B(x) (o->part[x][1] = (uint32_t)pg_upto(g))
    PgProg *o = (PgProg *)edit_xcalloc(sizeof *o); PgIn in, *g = &in; memset(g, 0, sizeof *g); g->o = o; o->mem.max = 64ull << 20; Qp *p = &g->p; int bad = -1;
    cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = err; p->q.errlen = errlen; p->mem = &o->mem; *replace = 0; g->more = more; if (more) p->mark = &more->mark;
    do {
        if (pg_need(g, "create")) break;
        if (sq_take(&p->q, "or")) { if (pg_need(g, "replace")) break; *replace = 1; }
        sq_next(&p->q); for (int k = QV_TRIGGER; k <= QV_PROCEDURE; k++) if (sq_is(&p->q, qv_kind[k])) o->kind = k;
        if (!o->kind) { QP_NO("FUNCTION, PROCEDURE or TRIGGER was expected"); break; }
        PG_A(PP_NAME); if (!(o->name = qp_name(p))) break;
        PG_B(PP_NAME);
        if (o->kind == QV_TRIGGER) {
            PG_A(PP_TIME);
            if (sq_take(&p->q, "after")) o->when = sq_take(&p->q, "commit") ? 2 : 1; else if (pg_need(g, "before")) break;
            if (o->when == 2 && !qp_look(p, "on")) sq_take(&p->q, "of");
            PG_B(PP_TIME); if (qp_look(p, "on")) o->part[PP_EVENTS][0] = o->part[PP_TIME][1]; else PG_A(PP_EVENTS);
            if (o->when == 2 && qp_look(p, "on")) o->events = 7;       /* AFTER COMMIT ON: any change */
            else do {
                if (sq_take(&p->q, "insert")) o->events |= 1; else if (sq_take(&p->q, "delete")) o->events |= 4;
                else { if (pg_need(g, "update")) break; o->events |= 2; if (sq_take(&p->q, "of")) do { if (qp_more(p, &o->of, o->nof, sizeof *o->of) || !(o->of[o->nof] = qp_name(p))) break; qp_mark(p, QK_COLUMN); o->nof++; } while (sq_take(&p->q, ",")); }
            } while (!p->q.bad && sq_take(&p->q, "or"));
            if (p->q.bad) break;
            PG_B(PP_EVENTS); if (pg_need(g, "on")) break;
            PG_A(PP_TABLE); if (!(o->tab = qp_tab(p))) break;
            PG_B(PP_TABLE); o->each = 1; if (qp_look(p, "for")) PG_A(PP_EACH); else o->part[PP_EACH][0] = o->part[PP_TABLE][1];
            if (sq_take(&p->q, "for")) { if (pg_need(g, "each")) break; if (sq_take(&p->q, "statement")) o->each = 0; else if (pg_need(g, "row")) break; }
            PG_B(PP_EACH); if (qp_look(p, "when")) PG_A(PP_WHEN); else o->part[PP_WHEN][0] = o->part[PP_EACH][1];
            if (pg_def(g, "new", PV_NEW) < 0 || pg_def(g, "old", PV_OLD) < 0) break;
            if (sq_take(&p->q, "when") && !(o->cond = pg_ex(g))) break;
            PG_B(PP_WHEN);
        } else {
            PG_A(PP_PARAMS); if (pg_params(g)) break;
            PG_B(PP_PARAMS);
            if (o->kind == QV_FUNCTION && (pg_need(g, "returns") || pg_type(g, &o->ret))) break;
            o->part[PP_RETURNS][0] = o->ret.a; o->part[PP_RETURNS][1] = o->ret.b;
        }
        sq_take(&p->q, "as"); PG_A(PP_BODY);
        if (pg_need(g, "begin") || pg_block(g) || pg_need(g, "end") || !pg_ins(g, PO_LAST, pg_from(g))) break;
        *used = PG_B(PP_BODY); if (!sq_take(&p->q, ";") && p->q.t != SQ_END) { QP_NO("the program goes on after its END, with '%.60s'", qp_here(p)); break; }
        bad = p->q.bad;
    } while (0);
    if (at) *at = g->wrong ? g->wrong - 1 : p->q.from;
    if (more) {
        for (uint32_t k = 0; k < o->nv; k++) if (o->v[k].name) wjb_put(&more->vars, o->v[k].name, strlen(o->v[k].name) + 1);
        if ((bad || p->q.bad) && !more->told) pg_wrong(more, g->wrong ? g->wrong - 1 : p->q.from, err);
        if (more->nerr) { bad = VU_E_ARG; if (at) *at = more->e[0].at; snprintf(err, errlen, "%s", more->e[0].text); }
    }
    if (bad || p->q.bad) bad = p->q.bad ? p->q.bad : VU_E_ARG; else o->text = qp_dup(p, text, *used);
    free(p->q.s.p); cv_close(&p->in);
    if (bad) { pg_free(o); return bad; }
    *out = o;
    return VU_OK;
#undef PG_A
#undef PG_B
}
static int pg_make(const char *text, uint64_t n, PgProg **out, int *replace, uint64_t *used, uint64_t *at, char *err, size_t errlen) { return pg_make_go(text, n, out, replace, used, at, err, errlen, NULL); }
static void pg_place(const char *text, uint64_t at, uint32_t *line, uint32_t *col) { *line = 1; *col = 1; for (uint64_t k = 0; k < at && text[k]; k++) if (text[k] == '\n') { ++*line; *col = 1; } else if (((uint8_t)text[k] & 0xC0) != 0x80) ++*col; }

/* ---- running */
static int pg_cell(QRun *r, PgRow *w, const char *col, XVal *o) {
    const int64_t at = vu_schema_find(w->c, col, strlen(col)); int64_t k = at; if (k < 0) for (uint32_t z = 0; z < w->c->n && k < 0; z++) if (!strcasecmp(w->c->f[z].name, col)) k = z;
    if (k < 0) return QR_NO(VU_E_SCHEMA, "the table has no column '%s'", col);
    if (w->st[k] == 3) return QR_NO(VU_E_UNSUPPORTED, "column '%s' of type %s cannot be read by a program", col, w->c->f[k].type);
    if (!w->st[k]) {
        const VuField *f = &w->c->f[k]; const W5In *in = w->in; uint64_t row = w->at; int z = is_named(in, w->n, (const uint8_t *)f->name, f->name_len); if (z < 0) { in = w->more; row = w->mat; z = is_named(in, w->nmore, (const uint8_t *)f->name, f->name_len); }
        XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; w->v[k] = xv_null();
        if (z >= 0 && qz_cell(&c, w->ru, f, &in[z], row, &w->v[k])) return c.code ? c.code : VU_E_DATA;
        w->st[k] = 1;
    }
    *o = w->v[k];
    return VU_OK;
}
/* the value of a name in the program at hand. r->mem is where it may be read into. 1: found, 0: there is no such name, < 0 */
static int pg_find(QRun *r, PgFrame *f, const char *tab, const char *col, XVal *o) {
    const int32_t k = pg_var(f->p, tab ? tab : col); int rc; if (k < 0) return 0;
    const PgDef *d = &f->p->v[k]; PgVar *v = &f->v[k];
    if (!tab) { if (d->kind != PV_ONE && d->kind != PV_LOOP) return QR_NO(VU_E_ARG, "'%s' is a row: name one of its columns, %s.x", col, col); *o = v->v; return 1; }
    if (d->kind == PV_NEW || d->kind == PV_OLD) {
        PgRow *w = d->kind == PV_NEW ? f->nw : f->ol; if (!w) { if (!f->p->each) return QR_NO(VU_E_ARG, "a trigger FOR EACH STATEMENT has no %s", tab); *o = xv_null(); return 1; }
        XMem *was = r->mem; r->mem = w->mem; rc = pg_cell(r, w, col, o); r->mem = was; return rc ? rc : 1;
    }
    if (d->kind != PV_ROW) return 0;
    if (!v->res || !v->at) return QR_NO(VU_E_ARG, "'%s' has no row here", tab);
    for (uint32_t z = 0; z < v->res->ncol; z++) if (!strcasecmp(v->res->name[z], col)) { *o = v->res->rows.v[(v->at - 1) * v->res->rows.w + z]; return 1; }
    return QR_NO(VU_E_SCHEMA, "the query of '%s' has no column '%s'", tab, col);
}
/* from qn_bind: a name that is no column. e becomes its value */
static int pg_name(QRun *r, const QName *n, XE *e) {
    PgFrame *f = (PgFrame *)r->d->frame; XVal v; if (!f) return 0;
    const int rc = pg_find(r, f, n->tab, n->col, &v); if (rc <= 0) return rc;
    if (xv_long(&v)) { uint8_t *p = (uint8_t *)xm_get(r->mem, v.n + 1); if (!p) return QR_BIG(); if (v.n) memcpy(p, v.v.p, (size_t)v.n); p[v.n] = 0; v.v.p = p; }
    e->op = XO_CONST; e->v = v; e->own = NULL; e->at = 0;
    return 1;
}
static int pg_put(QRun *r, PgVar *v, const PgDef *d, const XVal *a) {
    XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; XVal o = *a;
    if (d->to && a->t != XV_NULL) { if (x_cast(&c, a, d->to, d->sc, &o)) return c.code; if (d->wide && o.t == XV_TEXT) o.n = xs_at(&o, d->wide); }
    if (xv_long(&o)) { uint8_t *p = v->own; if (o.n + 1 > v->cap || v->v.v.p == o.v.p) { p = (uint8_t *)edit_xmalloc((size_t)o.n + 1); v->cap = o.n + 1; } if (o.n) memcpy(p, o.v.p, (size_t)o.n); p[o.n] = 0; if (p != v->own) { free(v->own); v->own = p; } o.v.p = p; }
    v->v = o;
    return VU_OK;
}
static int pg_store(QRun *r, PgFrame *f, const PgTo *t, const XVal *a) {
    if (!t->col) return pg_put(r, &f->v[t->var], &f->p->v[t->var], a);
    PgRow *w = f->nw; int64_t k = -1; XVal o; if (!w) return QR_NO(VU_E_ARG, "there is no NEW here");
    for (uint32_t z = 0; z < w->c->n && k < 0; z++) if (!strcasecmp(w->c->f[z].name, t->col)) k = z;
    if (k < 0) return QR_NO(VU_E_SCHEMA, "the table has no column '%s'", t->col);
    XMem *was = r->mem; r->mem = w->mem; XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; int rc = VU_OK;
    if (qw_fit(&c, &w->c->f[k], a, &o)) rc = c.code; else if (xv_long(&o) && xv_copy(&c, o.t, o.v.p, o.n, &o)) rc = c.code;
    r->mem = was; if (!rc) { w->v[k] = o; w->st[k] = 2; }
    return rc;
}
static int cq_run(Vdb *d, const char *text, uint64_t n, VdbResult **out, char *err, size_t errlen);      /* utils/blocks/calc.c */
static int pg_sql(Vdb *d, const char *sql, VdbResult **s, char *err, size_t errlen) { if ((*sql | 32) == 'c' && pg_calc(sql)) return cq_run(d, sql, strlen(sql), s, err, errlen); return vdb_exec_go(d, sql, NULL, 0, NULL, s, err, errlen); }
static int pg_value(QRun *r, PgFrame *f, const PgEx *x, XVal *o) {
    int rc;
    if (x->slow) {
        const size_t n = strlen(x->text); char *s = (char *)qr_get(r, n + 12); VdbResult *a; if (!s) return QR_BIG();
        memcpy(s, "SELECT (", 8); memcpy(s + 8, x->text, n); strcpy(s + 8 + n, ")");
        if ((rc = pg_sql(r->d, s, &a, r->err, r->errlen))) return rc;
        *o = a->rows.n ? a->rows.v[0] : xv_null();
        if (xv_long(o)) { XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if (xv_copy(&c, o->t, o->v.p, o->n, o)) rc = c.code; }
        vdb_result_free(a); return rc;
    }
    XVal *v = (XVal *)qr_get(r, ((uint64_t)x->nref + 1) * sizeof *v); if (!v) return QR_BIG();
    for (uint32_t k = 0; k < x->nref; k++) { if ((rc = pg_find(r, f, x->ref[k].tab, x->ref[k].col, &v[k])) < 0) return rc; if (!rc) return QR_NO(VU_E_ARG, "there is no variable '%s'", x->ref[k].col); }
    XCtx c; memset(&c, 0, sizeof c); c.param = v; c.nparam = x->nref; c.mem = r->mem; c.now_us = r->now; c.run = r; c.err = r->err; c.errlen = r->errlen;
    return x_eval(&c, x->e, o) ? c.code : VU_OK;
}
static int pg_true(QRun *r, PgFrame *f, const PgEx *x, int *is) { XVal v; const int rc = pg_value(r, f, x, &v); if (rc) return rc; if (v.t != XV_BOOL && v.t != XV_NULL) return QR_NO(VU_E_ARG, "a condition is true or false, not a value of another kind"); *is = v.t == XV_BOOL && v.v.i; return VU_OK; }
static int pg_invoke(QRun *r, const char *name, int kind, const XVal *a, uint32_t n, PgFrame **out);
static void pg_leave(PgFrame *f) { for (uint32_t k = 0; k < f->p->nv; k++) { free(f->v[k].own); vdb_result_free(f->v[k].res); } free(f->v); xm_free(&f->mem); vdb_result_free(f->last); free(f); }
static int pg_whole(QRun *r, PgFrame *f, const PgEx *x, int64_t *o) { XVal v, w; XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; const int rc = pg_value(r, f, x, &v); if (rc) return rc; if (v.t == XV_NULL) return QR_NO(VU_E_ARG, "FOR needs numbers, not NULL"); if (x_cast(&c, &v, XV_INT, 0, &w)) return c.code; *o = w.v.i; return VU_OK; }
/* a command for keys. The store of this transaction stays open until something else has changed the file, or the transaction is over */
typedef struct { VdbKeys *s; VdbKeyConn *c; uint64_t seq; } PgKeys;
static void pg_keys_close(Vdb *d) { PgKeys *k = (PgKeys *)d->keys; if (!k) return; d->keys = NULL; vdb_key_leave(k->c); vdb_key_abandon(k->s); free(k); }
static const uint8_t *pg_answer(const uint8_t *p, const uint8_t *e, WJBuf *o, XVal *v, int deep) {      /* one value of an answer; deep: as JSON into o. NULL: not whole */
    const uint8_t *z = p; while (z + 1 < e && *z != '\r') z++;
    if (z + 1 >= e || deep > 20) return NULL;
    const char k = (char)*p++; const uint64_t w = (uint64_t)(z - p); char t[32]; const long long n = w && w < sizeof t ? (memcpy(t, p, (size_t)w), t[w] = 0, strtoll(t, NULL, 10)) : 0; z += 2;
    if (k == '_' || ((k == '$' || k == '*') && n < 0)) { if (deep) vu_s(o, "null"); else *v = xv_null(); return z; }
    if (k == '+') { if (deep) wj_quote(p, w, 0, o); else *v = xv_bytes(XV_TEXT, p, w); return z; }
    if (k == ':') { if (deep) wjb_put(o, p, w); else *v = xv_int(n); return z; }
    if (k == '$') { if (n + 2 > e - z) return NULL; if (!deep) *v = xv_bytes(wj_utf8(z, (uint64_t)n) ? XV_TEXT : XV_BYTES, z, (uint64_t)n); else if (wj_quote(z, (uint64_t)n, 0, o)) { vu_s(o, "\"$bytes\""); } return z + n + 2; }
    if (k != '*' && k != '%' && k != '~') return NULL;
    vu_s(o, "[");
    for (long long q = 0; q < (k == '%' ? 2 * n : n); q++) { if (q) vu_s(o, ","); if (!(z = pg_answer(z, e, o, v, deep + 1))) return NULL; }
    vu_s(o, "]"); if (!deep) *v = xv_bytes(XV_JSON, o->p, o->n);
    return z;
}
static void vdb_key_apart(VdbKeys *s);
static int pg_key_may(QRun *r, const char **a, const uint64_t *n) {      /* what only makes sense between commands of one connection */
    static const char *const no[] = {"multi", "exec", "discard", "watch", "unwatch", "subscribe", "psubscribe", "unsubscribe", "punsubscribe", "monitor", "quit", "reset", "select", "hello", "auth", "shutdown", "blpop", "brpop", "blmove", "blmpop", "bzpopmin", "bzpopmax", "bzmpop", "brpoplpush", "wait"};
    for (size_t z = 0; z < sizeof no / sizeof *no; z++) if (ieq((const uint8_t *)a[0], n[0], no[z])) return QR_NO(VU_E_ARG, "KEY: '%s' cannot stand here", no[z]);
    if (n[0] > 5 && ieq((const uint8_t *)a[0], 5, "vcol.")) return QR_NO(VU_E_ARG, "KEY: this command cannot stand here");
    return VU_OK;
}
static void pg_key_db(VdbKeyConn *c, const char *use) {              /* the database in use is one of keys: db3 */
    if (!use || strncmp(use, "db", 2) || use[2] < '0' || use[2] > '9') return;
    char e[300]; const char *w[] = {"select", use + 2}; const uint64_t m[] = {6, strlen(use) - 2}; WJBuf o = {0}; vdb_key(c, 2, w, m, &o, e, sizeof e); free(o.p);
}
/* a command for keys as a part of this transaction -> its answer in o */
static int pg_key_run(QRun *r, uint32_t na, const char **a, const uint64_t *n, WJBuf *o) {
    Vdb *d = r->d; PgKeys *k = (PgKeys *)d->keys; int rc = pg_key_may(r, a, n); if (rc) return rc;
    char *use = d->use; const int nest = d->nest; if (k && k->seq != d->seq) { pg_keys_close(d); k = NULL; }
    if (!k) {
        VdbKeys *s = NULL; if ((rc = vdb_key_open(d, NULL, &s, r->err, r->errlen))) return rc;
        vdb_key_apart(s); k = (PgKeys *)edit_xcalloc(sizeof *k); k->s = s; k->c = vdb_key_connect(s);
        if (use && !strncmp(use, "db", 2) && use[2] >= '0' && use[2] <= '9') { const char *w[] = {"select", use + 2}; const uint64_t m[] = {6, strlen(use + 2)}; char e[200]; WJBuf x = {0}; vdb_key(k->c, 2, w, m, &x, e, sizeof e); free(x.p); }
        d->keys = k;
    }
    d->use = use ? v9_strdup(use) : NULL; if (!nest) d->nest = 1;     /* it is a part of this transaction */
    rc = vdb_key(k->c, na, a, n, o, r->err, r->errlen);
    d->nest = nest; free(d->use); d->use = use; k->seq = d->seq;
    if (rc > 0) rc = VU_E_OTHER;
    if (!rc && o->n && o->p[0] == '-') { uint64_t w = 1; while (w < o->n && o->p[w] != '\r') w++; rc = QR_NO(VU_E_DATA, "KEY: %.*s", (int)(w - 1), (const char *)o->p + 1); }
    if (rc) pg_keys_close(d);
    return rc;
}
static int pg_key(QRun *r, PgFrame *f, const PgIns *i) {
    Vdb *d = r->d; int rc = VU_OK; WJBuf o = {0}, j = {0}; XVal v;
    if (f->ro || d->ro) return QR_NO(VU_E_PERM, "a function only reads");
    const char **a = (const char **)qr_get(r, ((uint64_t)i->ne + 1) * sizeof *a); uint64_t *n = (uint64_t *)qr_get(r, ((uint64_t)i->ne + 1) * 8); if (!a || !n) return QR_BIG();
    XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen;
    for (uint32_t z = 0; z < i->ne; z++) {
        XVal w; if ((rc = pg_value(r, f, i->e[z], &v))) return rc;
        if (v.t == XV_NULL) return QR_NO(VU_E_ARG, "KEY: word %u is NULL", z + 1);
        if (v.t == XV_BYTES) w = v; else if (x_text(&c, &v, &w)) return c.code;
        a[z] = (const char *)w.v.p; n[z] = w.n;
    }
    if ((rc = pg_key_run(r, i->ne, a, n, &o))) { free(o.p); return rc; }
    if (i->ninto) { v = xv_null(); if (o.n && !pg_answer(o.p, o.p + o.n, &j, &v, 0)) rc = QR_NO(VU_E_UNSUPPORTED, "KEY: this kind of answer cannot be kept in a variable"); else rc = pg_store(r, f, i->into, &v); }
    if (rc) pg_keys_close(d);
    free(o.p); free(j.p);
    return rc;
}

static int pg_one(QRun *r, PgFrame *f, const PgIns *i, uint32_t *pc, int *over) {
    XVal v, w; int rc = VU_OK, is; VdbResult *s = NULL; PgVar *x = i->var >= 0 ? &f->v[i->var] : NULL; Vdb *d = r->d;
    switch (i->op) {
    case PO_SET: v = xv_null(); if (i->ne && (rc = pg_value(r, f, i->e[0], &v))) return rc; return pg_store(r, f, i->into, &v);
    case PO_JZ:
        if (x) { XCtx c; int cmp = 1; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if ((rc = pg_value(r, f, i->e[0], &v))) return rc; if (v.t != XV_NULL && x->v.t != XV_NULL && x_cmp(&c, &x->v, &v, &cmp)) return c.code; is = v.t != XV_NULL && x->v.t != XV_NULL && !cmp; }
        else if ((rc = pg_true(r, f, i->e[0], &is))) return rc;
        if (!is) *pc = i->to;
        return VU_OK;
    case PO_JMP: *pc = i->to; return VU_OK;
    case PO_FROM: {
        int64_t a, b, c = 1; if ((rc = pg_whole(r, f, i->e[0], &a)) || (rc = pg_whole(r, f, i->e[1], &b)) || (i->ne > 2 && (rc = pg_whole(r, f, i->e[2], &c)))) return rc;
        if (!c) return QR_NO(VU_E_ARG, "FOR with STEP 0 would never end");
        x->v = xv_int(a); x->end = b; x->by = c; x->at = 0; return VU_OK; }
    case PO_NEXT: {
        int64_t a = x->v.v.i; if (x->at && __builtin_add_overflow(a, x->by, &a)) { *pc = i->to; return VU_OK; }
        x->at = 1; if (x->by > 0 ? a > x->end : a < x->end) *pc = i->to; else x->v = xv_int(a); return VU_OK; }
    case PO_OPEN: vdb_result_free(x->res); x->res = NULL; x->at = 0; return pg_sql(d, i->sql, &x->res, r->err, r->errlen);
    case PO_ROW: if (x->res && x->at < x->res->rows.n) x->at++; else { *pc = i->to; vdb_result_free(x->res); x->res = NULL; x->at = 0; } return VU_OK;
    case PO_RET: if (i->ne) { if ((rc = pg_value(r, f, i->e[0], &v))) return rc; f->ret = v; } *over = 1; return VU_OK;
    case PO_LAST: if (f->p->kind == QV_FUNCTION) return QR_NO(VU_E_ARG, "it came to its end without RETURN"); *over = 1; return VU_OK;
    case PO_NOTE: case PO_RAISE: {
        XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if ((rc = pg_value(r, f, i->e[0], &v))) return rc;
        if (v.t == XV_NULL) w = xv_bytes(XV_TEXT, "NULL", 4); else if (x_text(&c, &v, &w)) return c.code;
        if (i->op == PO_RAISE) return QR_NO(VU_E_DATA, "%.*s", (int)(w.n < 400 ? w.n : 400), (const char *)w.v.p);
        if (f->note && f->note->n < 4000) { if (f->note->n) vu_s(f->note, "\n"); wjb_put(f->note, w.v.p, w.n < 400 ? w.n : 400); }
        if (!f->note) { WJBuf b = {0}; wjb_put(&b, w.v.p, w.n < 400 ? w.n : 400); tg_say(d, &b); }      /* called by a command, not by a trigger */
        return VU_OK; }
    case PO_CALL: {
        XVal *a = (XVal *)qr_get(r, ((uint64_t)i->ne + 1) * sizeof *a); PgFrame *g; if (!a) return QR_BIG();
        for (uint32_t k = 0; k < i->ne; k++) if ((rc = pg_value(r, f, i->e[k], &a[k]))) return rc;
        if ((rc = pg_invoke(r, i->name, QV_PROCEDURE, a, i->ne, &g))) return rc;
        for (uint32_t k = 0; k < g->p->npar && !rc; k++) if (g->p->v[k].mode) {
            const PgEx *e = i->e[k]; const int32_t to = e->slow || e->nref != 1 || e->ref[0].tab || e->e->op != XO_PARAM ? -1 : pg_var(f->p, e->ref[0].col);
            rc = to < 0 || f->p->v[to].kind != PV_ONE ? QR_NO(VU_E_ARG, "'%s' of %s is OUT: a variable has to stand there", g->p->v[k].name, i->name) : pg_put(r, &f->v[to], &f->p->v[to], &g->v[k].v);
        }
        if (!rc && g->last) { vdb_result_free(f->last); f->last = g->last; g->last = NULL; }
        pg_leave(g); return rc; }
    case PO_KEY: return pg_key(r, f, i);
    case PO_DOC: {
        XCtx c; WJBuf o = {0}; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen; if ((rc = pg_value(r, f, i->e[0], &v)) || (x_text(&c, &v, &w) && (rc = c.code))) return rc;
        if (f->ro) return QR_NO(VU_E_PERM, "a function only reads");
        rc = v.t == XV_NULL ? QR_NO(VU_E_ARG, "DOCUMENT needs a command, not NULL") : vdb_doc_go(d, (const char *)w.v.p, w.n, &o, r->err, r->errlen);
        if (!rc) { wjb_put(&o, "", 1); if (strstr((const char *)o.p, "\"writeErrors\"")) rc = QR_NO(VU_E_DATA, "%.400s", (const char *)o.p); }
        if (!rc && i->ninto) { v = xv_bytes(XV_JSON, o.p, o.n - 1); rc = pg_store(r, f, i->into, &v); }
        free(o.p); return rc; }
    case PO_SQL:
        if ((rc = pg_sql(d, i->sql, &s, r->err, r->errlen))) return rc;
        if (i->ninto) {
            if (s->ncol != i->ninto) rc = QR_NO(VU_E_ARG, "the query gives %u values for %u variables", s->ncol, i->ninto);
            else if (s->rows.n > 1) rc = QR_NO(VU_E_DATA, "the query gives %llu rows, and the variables hold one", VU_U(s->rows.n));
            else for (uint32_t k = 0; k < i->ninto && !rc; k++) { v = s->rows.n ? s->rows.v[k] : xv_null(); rc = pg_store(r, f, &i->into[k], &v); }
        } else if (s->ncol && f->p->kind == QV_PROCEDURE) { vdb_result_free(f->last); f->last = s; return rc; }
        vdb_result_free(s); return rc;
    default: return VU_OK;
    }
}
/* until it ends. The value it returned lies in f->mem */
static int pg_go(QRun *r, PgFrame *f) {
    Vdb *d = r->d; const int files = d->no_files, sys = d->sys; int rc = VU_OK, over = 0; uint32_t pc = 0, at = 0; XMem *home = r->mem; PgFrame *was = (PgFrame *)d->frame;
    d->no_files = 1; d->sys = 0; d->as++;                             /* no file but the database. In it the program has the rights of its maker, but never more than the limit of whoever called it (Vdb.cap) */
    d->told = 0; d->frame = f; r->mem = &f->mem; f->mem.max = home->max; d->ro += f->ro;
    while (!over && !rc) {
        const PgIns *i = &f->p->i[at = pc++]; xm_clear(&f->mem); f->pc = at;
        if (++d->steps > PG_STEPS) rc = QR_NO(VU_E_LIMIT, "more than %llu steps: it does not seem to end", (unsigned long long)PG_STEPS);
        else if (!(d->steps & 255) && (rc = qr_stop(r))) ;
        else if (d->pause && d->pause(d->pauser, d)) rc = QR_NO(VU_E_OTHER, "stopped");
        else rc = pg_one(r, f, i, &pc, &over);
    }
    if (rc && !d->told) {                                             /* where it was; the ones that called it add nothing */
        d->told = 1;
        char *w = v9_strdup(r->err); uint32_t line, col; pg_place(f->p->text, f->p->i[at].at, &line, &col);
        snprintf(r->err, r->errlen, "%s '%s', line %u: %s", qv_kind[f->p->kind], f->p->name, line, w); free(w);
    }
    d->no_files = files; d->sys = sys; d->as--; d->frame = was; r->mem = home; d->ro -= f->ro;
    return rc;
}
static PgFrame *pg_enter(QRun *r, PgProg *p, WJBuf *note) {
    Vdb *d = r->d; PgFrame *up = (PgFrame *)d->frame, *f;
    if (up && up->deep >= PG_DEEP) { QR_NO(VU_E_LIMIT, "programs call each other more than %d deep", PG_DEEP); return NULL; }
    f = (PgFrame *)edit_xcalloc(sizeof *f); f->p = p; f->v = (PgVar *)edit_xcalloc(((size_t)p->nv + 1) * sizeof *f->v); f->up = up; f->deep = up ? up->deep + 1 : 1;
    f->ro = p->kind == QV_FUNCTION || (up && up->ro); f->trig = p->kind == QV_TRIGGER || (up && up->trig); f->note = note ? note : up ? up->note : NULL;
    if (!up) d->steps = 0;
    return f;
}
static int pg_ready(QvObj *o, PgProg **p, char *err, size_t errlen) { if (!o->made) { int re; uint64_t used, at; PgProg *q = NULL; const int rc = pg_make(o->text, o->ntext, &q, &re, &used, &at, err, errlen); if (rc) return rc; o->made = q; } *p = (PgProg *)o->made; return VU_OK; }
static uint32_t pg_db(Vdb *d) { char e[300]; VrDb *b; uint32_t no = VR_NONE; if (!d->use) return no; VReg *r = d->in ? d->was : vd_look(d, e, sizeof e); if (r && !vd_use(d, r, &b, e, sizeof e)) no = b->no; if (r && !d->in) vr_free(r); vt_code = 0; return no; }
static int rg_run(Vdb *d, const char *name, int kind, char *err, size_t errlen);
static QvObj *pg_object(QRun *r, int kind, const char *name, int *rc) {
    QvCache *c; Vdb *d = r->d; if ((*rc = qv_look(d, &c, r->err, r->errlen)) || !c->have) return NULL;
    QvObj *o = qv_find(&c->f, kind, pg_db(d), name); if (!o) return NULL;
    if ((*rc = qv_trusted(c, r->err, r->errlen))) return NULL;
    if (!d->held) { d->held = 1; c->runs++; }                         /* to its end a command sees these programs, not newer ones */
    return o;
}
static void pg_let_go(Vdb *d) { if (d->held) { d->held = 0; ((QvCache *)d->prog)->runs--; } }
/* pg_leave(*out) after it, when it went well */
static int pg_invoke(QRun *r, const char *name, int kind, const XVal *a, uint32_t n, PgFrame **out) {
    int rc; PgProg *p; Vdb *d = r->d; *out = NULL; if ((rc = rg_run(d, name, kind, r->err, r->errlen))) return rc;
    QvObj *o = pg_object(r, kind, name, &rc);
    if (!o) return rc ? rc : QR_NO(VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[kind], name);
    if ((rc = pg_ready(o, &p, r->err, r->errlen))) return rc;
    if (n != p->npar) return QR_NO(VU_E_ARG, "%s '%s' takes %u values, not %u", qv_kind[kind], name, p->npar, n);
    PgFrame *f = pg_enter(r, p, NULL); if (!f) return VU_E_LIMIT;
    for (uint32_t k = 0; k < n && !rc; k++) if (p->v[k].mode != 1 && (rc = pg_put(r, &f->v[k], &p->v[k], &a[k]))) { char *w = v9_strdup(r->err); snprintf(r->err, r->errlen, "%s '%s', '%s': %s", qv_kind[kind], name, p->v[k].name, w); free(w); }
    QvCache *c = (QvCache *)d->prog; const int still = d->still;
    if (!rc) { c->runs++; d->still = 1; rc = pg_go(r, f); d->still = still; c->runs--; }      /* still: rows that somebody else changed meanwhile end it, it does not begin again half way */
    if (rc) pg_leave(f); else *out = f;
    return rc;
}
static int pg_there(QRun *r, const char *name) { int rc; QvObj *o = pg_object(r, QV_FUNCTION, name, &rc); return rc ? rc : o != NULL; }
static int pg_function(XCtx *c, const XE *e, XVal *out) {             /* a function inside an expression */
    QRun *r = (QRun *)c->run; XVal *a = (XVal *)xm_get(c->mem, ((uint64_t)e->n + 1) * sizeof *a), v; PgFrame *f; if (!a) return x_big(c);
    for (uint32_t k = 0; k < e->n; k++) if (x_eval(c, e->a[k], &a[k])) return -1;
    QRun in = *r; in.locks = 0; int rc = pg_invoke(&in, ((const QFn *)e->own)->name, QV_FUNCTION, a, e->n, &f); if (rc) { c->code = rc; return -1; }
    const PgDef *d = &f->p->ret; v = f->ret; XCtx x = *c; x.code = 0;
    if (v.t != XV_NULL && x_cast(&x, &f->ret, d->to, d->sc, &v)) { c->code = x.code; pg_leave(f); return -1; }
    if (d->wide && v.t == XV_TEXT) v.n = xs_at(&v, d->wide);
    rc = xv_long(&v) ? xv_copy(c, v.t, v.v.p, v.n, out) : (*out = v, 0);
    pg_leave(f);
    return rc;
}
