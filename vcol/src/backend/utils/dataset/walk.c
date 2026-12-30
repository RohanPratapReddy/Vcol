/* walk.c: what the objects of a .dvcol say: one walk through all their members, for everything that has to know them: checking, who names whom, rights, other names. dataset.c includes it.
 * Meaning of the members: SPEC-DVCOL 4 and 5; steps, conditions and charts are those of the engine (utils/blocks/blocks.c), and are compared with its own lists */

typedef struct DvMem { struct DvMem *next; } DvMem;
typedef struct { const char *name; uint32_t no, n; const char **col, **type; } DvTab;      /* a table of the data */
typedef struct { uint32_t no; int kind, stops; const char *name, *why; } DvBad;
typedef struct { const char *from, *to; } DvPair;
typedef struct {
    Vdb *d; DvMem *mem; DvFile f; DvTab *tab; uint32_t ntab; int all, limited;      /* all: every table may be read. limited: some may not */
    DvBad *bad; uint32_t nbad, stops;
    const char **asked; uint8_t *may; uint32_t nasked;
} Dv;
static void *dv_get(Dv *v, uint64_t n) { DvMem *m = (DvMem *)edit_xcalloc(sizeof *m + (size_t)n + 1); m->next = v->mem; v->mem = m; return m + 1; }
static char *dv_dup(Dv *v, const void *p, uint64_t n) { char *q = (char *)dv_get(v, n); if (n) memcpy(q, p, (size_t)n); return q; }
static char *dv_keep(Dv *v, WJBuf *w) { char *q = dv_dup(v, w->p, w->n); free(w->p); memset(w, 0, sizeof *w); return q; }
static char *dv_str(Dv *v, const WJDoc *j, int64_t x) { return x >= 0 && j->node[x].t == WJ_STR ? dv_dup(v, j->text + j->node[x].v.s.a, j->node[x].v.s.b) : NULL; }
static char *dv_member(Dv *v, const WJDoc *j, int64_t o, const char *k) { return dv_str(v, j, vu_get(j, o, k)); }
static const DvTab *dv_tab(const Dv *v, const char *name) { for (uint32_t k = 0; name && k < v->ntab; k++) if (!strcmp(v->tab[k].name, name)) return &v->tab[k]; return NULL; }
static int dv_col(const DvTab *t, const char *name) { for (uint32_t k = 0; t && k < t->n; k++) if (!strcmp(t->col[k], name)) return (int)k; return -1; }
static DvObj *dv_no(const DvFile *f, uint64_t no) {                   /* the list rises */
    uint32_t a = 0, b = f->n; while (a < b) { const uint32_t m = (a + b) / 2; if (f->o[m].no < no) a = m + 1; else b = m; }
    return a < f->n && f->o[a].no == no ? &f->o[a] : NULL;
}
static int dv_named(int kind) { return kind == DV_SUMMARY || kind == DV_INPUT; }
static DvObj *dv_value(const DvFile *f, const char *name) { for (uint32_t k = 0; k < f->n; k++) if (dv_named(f->o[k].kind) && f->o[k].form == 1 && !strcasecmp(f->o[k].name, name)) return &f->o[k]; return NULL; }

/* ================================================================ names in formulas */

enum { DT_NAME = 1, DT_COL };                                         /* a name that nothing in the formula itself has made; a column in [ ] */
typedef struct { int what; uint32_t at, len; const char *name, *tab; } DvTok;      /* bytes at .. at + len of the formula, with the name of a table in front */
typedef struct { DvTok *t; uint32_t n; } DvToks;
static void dt_walk(Dv *v, DvToks *o, const BlNode *n, const char *text, const char **bound, uint32_t nb) {
    if (!n) return;
    if (n->op == BN_NAME || n->op == BN_COL) {
        if (n->op == BN_NAME) for (uint32_t k = 0; k < nb; k++) if (!strcasecmp(bound[k], n->s)) return;
        const char *p = text + n->at, *q = p; if (*q == '\'') { for (q++; *q && (*q != '\'' || q[1] == '\''); q++) if (*q == '\'') q++; if (*q) q++; } else while (bl_wordy((uint8_t)*q)) q++;
        if (n->op == BN_COL || *q == '[') { const int twice = q[0] == '[' && (q[1] == '[' || (q[1] == '@' && q[2] == '[')); while (*q && *q != ']') q += *q == '\'' && q[1] && strchr("[]#'@", q[1]) ? 2 : 1; q += *q ? twice && q[1] == ']' ? 2 : 1 : 0; }
        if (!(o->n % 64)) { DvTok *t = (DvTok *)dv_get(v, (o->n + 64ull) * sizeof *t); if (o->n) memcpy(t, o->t, o->n * sizeof *t); o->t = t; }
        DvTok *t = &o->t[o->n++]; t->what = n->op == BN_NAME ? DT_NAME : DT_COL; t->at = n->at; t->len = (uint32_t)(q - p); t->name = dv_dup(v, n->s, strlen(n->s)); t->tab = n->tab ? dv_dup(v, n->tab, strlen(n->tab)) : NULL;
        return;
    }
    const char *more[BL_ARGS + 64]; const int let = n->op == BN_CALL && n->fn && !strcmp(n->fn->name, "LET"), lambda = n->op == BN_CALL && n->fn && !strcmp(n->fn->name, "LAMBDA");
    if (let || lambda) { if (nb > 64) nb = 64; for (uint32_t k = 0; k < nb; k++) more[k] = bound[k]; }
    for (uint32_t k = 0; k < n->na; k++) {
        const BlNode *a = n->a[k]; if ((let || lambda) && k + 1 < n->na && (lambda || !(k & 1)) && (a->op == BN_NAME || (lambda && a->op == BN_COL))) { more[nb++] = a->s; continue; }      /* a name that is made here */
        dt_walk(v, o, a, text, let || lambda ? more : bound, nb);
    }
}
static int dt_order(const void *a, const void *b) { const DvTok *x = (const DvTok *)a, *y = (const DvTok *)b; return x->at < y->at ? -1 : x->at > y->at; }
static void bl_clear(Bl *b) { for (struct BlMem *m = b->mem; m;) { struct BlMem *q = m->next; free(m); m = q; } memset(b, 0, sizeof *b); }
/* -> 0; -1: it cannot be read, and why says it */
static int dv_tokens(Dv *v, const char *formula, DvToks *o, char *why, size_t room) {
    Bl b; memset(&b, 0, sizeof b); b.err = why; b.errlen = room; b.step = -1; memset(o, 0, sizeof *o); *why = 0;
    const BlNode *n = bl_parse(&b, formula); if (n) dt_walk(v, o, n, formula, NULL, 0);
    const int rc = n && !b.bad ? 0 : -1; bl_clear(&b); vt_code = 0; if (o->n) qsort(o->t, o->n, sizeof *o->t, dt_order); return rc;
}
static void dt_table(WJBuf *w, const char *t) {
    int plain = *t && !(*t >= '0' && *t <= '9') && *t != '.' && strcasecmp(t, "true") && strcasecmp(t, "false"); for (const char *p = t; *p; p++) plain &= bl_wordy((uint8_t)*p);
    if (plain) { vu_s(w, t); return; }
    vu_s(w, "'"); for (; *t; t++) { if (*t == '\'') vu_s(w, "'"); wjb_put(w, t, 1); } vu_s(w, "'");
}
static void dt_col(WJBuf *w, const char *c, int row) { vu_s(w, row ? "[@" : "["); for (; *c; c++) { if (strchr("[]#'@", *c)) vu_s(w, "'"); wjb_put(w, c, 1); } vu_s(w, "]"); }

/* ================================================================ the walk */

enum { DW_PAGE = 1, DW_SHEET, DW_SUMMARY, DW_INPUT,                    /* node: a number of an object */
    DW_SUMVALUE,                                                      /* an object with "summary" where the engine takes a value */
    DW_TABLE, DW_COL, DW_KEYCOL,                                      /* a name of a table; of a column of it, as text and as member of an object */
    DW_SCOL, DW_SSORT, DW_SKEY, DW_SAME, DW_SFORMULA,                 /* columns and formulas behind steps: these may have other columns than the table. SSORT: a - may stand in front. SAME: of the table `table`, too */
    DW_FORMULA, DW_LINE, DW_WORDS,                                    /* formula: of a table alone; LINE: of a calculation, with the lines above it; WORDS: a text with {name} */
    DW_SETKEY, DW_PARAM, DW_COLOUR, DW_BLOCK, DW_CHOICE, DW_END, DW_ODD };    /* names of inputs, as member and as text; "table.column" as member; a block or a choice begins, and ends; a member that nobody knows */
typedef struct DvWalk {
    Dv *v; const WJDoc *j; const DvObj *o; void (*see)(struct DvWalk *w, int what, int64_t node); void *ctx;
    const char *table, *over; char where[100]; int judge;             /* table: of what is seen now. over: of the steps. judge: what is wrong goes into v->bad */
    DvPair *map; uint32_t nmap;                                       /* columns that are called otherwise at this place of the steps (another name for something) */
    const char *t0, *t1, *c0, *c1; uint32_t sum; const char *n1;      /* the new names, see dr_see */
    const char *const *line; uint32_t nline;
    uint32_t id[256], nid; uint8_t idk[256];                          /* the numbers of blocks and choices. idk: 1 a choice */
    int moved;                                                        /* a step has changed which columns there are */
} DvWalk;
__attribute__((format(printf, 3, 4))) static void dw_no(DvWalk *w, int stops, const char *f, ...) {
    if (!w->judge) return;
    Dv *v = w->v; if (v->nbad >= 1000) { v->stops += stops != 0; return; }
    char t[400], all[520]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a); snprintf(all, sizeof all, "%s%s%s", w->where, *w->where ? ": " : "", t);
    if (!(v->nbad % 64)) { DvBad *b = (DvBad *)dv_get(v, (v->nbad + 64ull) * sizeof *b); if (v->nbad) memcpy(b, v->bad, v->nbad * sizeof *b); v->bad = b; }
    DvBad *b = &v->bad[v->nbad++]; b->no = w->o->no; b->kind = w->o->kind; b->name = dv_dup(v, w->o->name, w->o->nname); b->stops = stops; b->why = dv_dup(v, all, strlen(all)); v->stops += stops != 0;
}
static int dw_t(const DvWalk *w, int64_t x) { return x < 0 ? -1 : (int)w->j->node[x].t; }
static int dw_num(const DvWalk *w, int64_t x) { const int t = dw_t(w, x); return t == WJ_INT || t == WJ_FLOAT; }
static double dw_f(const DvWalk *w, int64_t x) { return w->j->node[x].t == WJ_INT ? (double)w->j->node[x].v.i : w->j->node[x].v.f; }
static int dw_yes(const DvWalk *w, int64_t x) { const int t = dw_t(w, x); return t == WJ_TRUE || t == WJ_FALSE; }
static int dw_plain(const DvWalk *w, int64_t x) { return dw_num(w, x) || dw_yes(w, x) || dw_t(w, x) == WJ_STR; }
static void dw_say(DvWalk *w, int what, int64_t x, const char *table) { const char *was = w->table; w->table = table; if (w->see) w->see(w, what, x); w->table = was; }
static char *dw_str(DvWalk *w, int64_t x) { return dv_str(w->v, w->j, x); }
static int dw_same(const DvWalk *w, uint64_t x, const char *t, uint64_t n) { return w->j->node[x].v.s.b == n && !memcmp(w->j->text + w->j->node[x].v.s.a, t, (size_t)n); }
/* the values of a list; one alone stands for a list of it, as in the engine */
#define DW_EACH(w_, l_, x_) for (uint64_t x_##n = (l_) < 0 || (w_)->j->node[l_].t == WJ_NULL ? 0 : (w_)->j->node[l_].t == WJ_ARR ? (w_)->j->node[l_].n : 1, x_ = (uint64_t)((l_) >= 0 && (w_)->j->node[l_].t == WJ_ARR ? (l_) + 1 : (l_)); x_##n; x_##n--, x_ = x_##n ? wj_next((w_)->j, x_) : x_)
/* the members of an object: k_ the name, x_ the value */
#define DW_OBJ(w_, o_, k_, x_) for (uint64_t k_##n = (w_)->j->node[o_].n / 2, k_ = (uint64_t)(o_) + 1, x_ = k_##n ? wj_next((w_)->j, k_) : 0; k_##n; k_##n--, k_ = k_##n ? wj_next((w_)->j, x_) : k_, x_ = k_##n ? wj_next((w_)->j, k_) : x_)

static void dw_member(DvWalk *w, const char *type, const char *name, int64_t x);
/* does the list "name:type? .." have it? -> its type, or NULL. opt: may it be left out */
static const char *dw_in(const char *list, const char *name, uint64_t n, char type[24]) {
    for (const char *p = list; *p;) {
        const char *c = strchr(p, ':'), *e = c + 1; while (*e && *e != ' ' && *e != '?') e++;
        if ((uint64_t)(c - p) == n && !memcmp(p, name, (size_t)n)) { snprintf(type, 24, "%.*s", (int)(e - c - 1), c + 1); return e; }
        while (*e && *e != ' ') e++;
        p = *e ? e + 1 : e;
    }
    return NULL;
}
/* an object by its list of members, in the order of the list: what comes first is known to those behind it */
static void dw_object(DvWalk *w, int64_t o, const char *list) {
    char name[40], type[24]; if (dw_t(w, o) != WJ_OBJ) { dw_no(w, 1, "an object {..} was expected"); return; }
    for (const char *p = list; *p;) {
        const char *c = strchr(p, ':'), *e = c + 1; while (*e && *e != ' ' && *e != '?') e++;
        snprintf(name, sizeof name, "%.*s", (int)(c - p), p); snprintf(type, sizeof type, "%.*s", (int)(e - c - 1), c + 1);
        const int64_t x = vu_get(w->j, o, name); if (x >= 0) dw_member(w, type, name, x); else if (*e != '?') dw_no(w, 1, "'%s' is missing", name);
        if (*e == '?') e++;
        p = *e ? e + 1 : e;
    }
    DW_OBJ(w, o, k, x) { (void)x; const char *t = (const char *)w->j->text + w->j->node[k].v.s.a; const uint64_t n = w->j->node[k].v.s.b; if (!dw_in(list, t, n, type)) { dw_say(w, DW_ODD, (int64_t)k, NULL); dw_no(w, 0, "'%.*s' is not known here", (int)(n > 60 ? 60 : n), t); } }
}

/* ---- of the engine: conditions, keys, values, steps, charts, formats */
static int dw_param(DvWalk *w, int64_t x) {                           /* {"parameter": NAME} in the place of a value */
    if (dw_t(w, x) != WJ_OBJ || w->j->node[x].n != 2) return 0;
    const int64_t p = vu_get(w->j, x, "parameter"); if (p < 0) return 0;
    char *n = dw_str(w, p); if (!n || !dv_value(&w->v->f, n) || dv_value(&w->v->f, n)->kind != DV_INPUT) dw_no(w, 1, "there is no input '%.60s'", n ? n : ""); 
    dw_say(w, DW_PARAM, p, NULL); return 1;
}
static void dw_odd(DvWalk *w, int64_t o, const char *known) {         /* members that the engine passes over without a word */
    DW_OBJ(w, o, k, x) { (void)x; const char *t = (const char *)w->j->text + w->j->node[k].v.s.a; const uint64_t n = w->j->node[k].v.s.b; char is[24]; if (!dw_in(known, t, n, is)) { dw_say(w, DW_ODD, (int64_t)k, NULL); dw_no(w, 0, "'%.*s' is not known here and does nothing", (int)(n > 60 ? 60 : n), t); } }
}
static void dw_scol(DvWalk *w, int64_t x, int sort) { if (dw_t(w, x) == WJ_STR) dw_say(w, sort ? DW_SSORT : DW_SCOL, x, w->over); }
static void dw_when(DvWalk *w, int64_t c, int deep) {
    const int t = dw_t(w, c); if (deep > 30 || dw_param(w, c)) return;
    if (t == WJ_STR) { dw_say(w, DW_SFORMULA, c, w->over); return; }
    if (t == WJ_ARR) { DW_EACH(w, c, x) dw_when(w, (int64_t)x, deep + 1); return; }
    if (t != WJ_OBJ) { dw_no(w, 1, "a condition is an object, a list of them or a formula"); return; }
    const int64_t all = vu_get(w->j, c, "all"), any = vu_get(w->j, c, "any"), no = vu_get(w->j, c, "not"), f = vu_get(w->j, c, "formula"), is = vu_get(w->j, c, "is"); static const char *const vals[] = {"value", "values", "from", "to", "count", "percent", "match_case"};
    if (all >= 0) dw_when(w, all, deep + 1);
    if (any >= 0) dw_when(w, any, deep + 1);
    if (no >= 0) dw_when(w, no, deep + 1);
    if (dw_t(w, f) == WJ_STR) dw_say(w, DW_SFORMULA, f, w->over);
    dw_scol(w, vu_get(w->j, c, "column"), 0);
    for (size_t k = 0; k < sizeof vals / sizeof *vals; k++) { const int64_t l = vu_get(w->j, c, vals[k]); DW_EACH(w, l, x) (void)dw_param(w, (int64_t)x); }
    if (is >= 0) { char *n = dw_str(w, is); size_t k = 0; while (n && k < sizeof bl_tests / sizeof *bl_tests && strcmp(bl_tests[k].name, n)) k++; if (!n || k == sizeof bl_tests / sizeof *bl_tests) dw_no(w, 1, "there is no condition '%.40s'", n ? n : ""); }
    dw_odd(w, c, "all:x any:x not:x formula:x column:x is:x value:x values:x from:x to:x count:x percent:x match_case:x");
}
static void dw_keys(DvWalk *w, int64_t l) { DW_EACH(w, l, x) { if (dw_t(w, (int64_t)x) != WJ_OBJ) { dw_scol(w, (int64_t)x, 0); continue; } dw_scol(w, vu_get(w->j, (int64_t)x, "column"), 0); dw_odd(w, (int64_t)x, "column:x name:x unit:x step:x from:x"); } }
static int64_t dw_sum(DvWalk *w, int64_t x, const char *over) {       /* "summary" of x: a number of one, of that table */
    const int64_t s = vu_get(w->j, x, "summary"); if (s < 0) return -1;
    const DvObj *o = dw_t(w, s) == WJ_INT && w->j->node[s].v.i > 0 ? dv_no(&w->v->f, (uint64_t)w->j->node[s].v.i) : NULL;
    if (!o || o->kind != DV_SUMMARY || o->form != 1) { dw_no(w, 1, "there is no summary with this number"); return s; }
    dw_say(w, DW_SUMMARY, s, NULL);
    if (over && w->judge) { WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *t = r < 0 ? NULL : dv_member(w->v, &j, r, "table"); wj_free(&j); if (!t || strcmp(t, over)) dw_no(w, 1, "the summary '%.60s' is about the table '%.60s', not about '%.60s'", o->name, t ? t : "", over); }
    return s;
}
static void dw_values(DvWalk *w, int64_t l) {
    DW_EACH(w, l, x) {
        const int64_t v = (int64_t)x; if (dw_t(w, v) != WJ_OBJ) { dw_scol(w, v, 0); continue; }
        if (dw_sum(w, v, w->over) >= 0) { dw_say(w, DW_SUMVALUE, v, w->over); dw_odd(w, v, "summary:x name:x"); continue; }
        const int64_t f = vu_get(w->j, v, "formula"); if (dw_t(w, f) == WJ_STR) dw_say(w, DW_SFORMULA, f, w->over); 
        dw_scol(w, vu_get(w->j, v, "column"), 0); dw_odd(w, v, "column:x do:x name:x formula:x");
    }
}
static void dw_put(DvWalk *w, DvPair **m, uint32_t *n, const char *from, const char *to) { DvPair *q = (DvPair *)dv_get(w->v, (*n + 1ull) * sizeof *q); if (*n) memcpy(q, *m, *n * sizeof *q); q[*n].from = from; q[(*n)++].to = to; *m = q; }
static const char *dw_now(const DvWalk *w, const char *name) {        /* what this column is called now, NULL: as before */
    for (uint32_t k = 0; name && k < w->nmap; k++) if (!strcmp(w->map[k].from, name)) return w->map[k].to;
    for (uint32_t k = 0; name && k < w->nmap; k++) if (!strcasecmp(w->map[k].from, name) && (w->moved || dv_col(dv_tab(w->v, w->over), name) < 0)) return w->map[k].to;
    return NULL;
}
static char *dv_formula_to(DvWalk *w, const char *f, int scope);
/* the names of the columns behind a group: those of its keys stay, those that it makes of a column have the name of it inside */
static void dw_grouped(DvWalk *w, int64_t keys, int64_t values) {
    DvPair *m = NULL; uint32_t n = 0;
    DW_EACH(w, keys, x) { const int obj = dw_t(w, (int64_t)x) == WJ_OBJ; if (obj && vu_get(w->j, (int64_t)x, "name") >= 0) continue; char *c = obj ? dv_member(w->v, w->j, (int64_t)x, "column") : dw_str(w, (int64_t)x); const char *to = dw_now(w, c); if (to) dw_put(w, &m, &n, c, to); }
    DW_EACH(w, values, x) {
        const int64_t v = (int64_t)x; if (dw_t(w, v) != WJ_OBJ || vu_get(w->j, v, "name") >= 0) continue;
        const int64_t s = vu_get(w->j, v, "summary"); WJBuf a = {0}, b = {0};
        if (s >= 0) { const DvObj *o = dw_t(w, s) == WJ_INT ? dv_no(&w->v->f, (uint64_t)w->j->node[s].v.i) : NULL; if (o && w->sum && o->no == w->sum) dw_put(w, &m, &n, dv_dup(w->v, o->name, o->nname), w->n1); continue; }
        char *f = dv_member(w->v, w->j, v, "formula"), *c = dv_member(w->v, w->j, v, "column"), *how = dv_member(w->v, w->j, v, "do");
        if (f) { char *g = dv_formula_to(w, f, 1); if (g) dw_put(w, &m, &n, f, g); continue; }
        const char *to = dw_now(w, c); if (!to) continue;
        vu_s(&a, how ? how : "sum"); vu_s(&a, " of "); wjb_put(&b, a.p, a.n); vu_s(&a, c); vu_s(&b, to); const char *k = dv_keep(w->v, &a); dw_put(w, &m, &n, k, dv_keep(w->v, &b));
    }
    w->map = m; w->nmap = n; w->moved = 1;
}
static void dw_step(DvWalk *w, int64_t o) {
    char *d = dv_member(w->v, w->j, o, "do"), type[24]; size_t k = 0; const size_t many = sizeof bl_steps / sizeof *bl_steps; if (!d) { dw_no(w, 1, "'do' is missing"); return; }
    while (k < many && strcmp(bl_steps[k].name, d)) k++;
    if (k == many) { dw_no(w, 1, "there is no step '%.40s'", d); return; }
    const char *args = bl_steps[k].args, *over = w->over; const int lookup = !strcmp(d, "lookup"), rename = !strcmp(d, "rename"), sort = !strcmp(d, "sort"), group = !strcmp(d, "group"); char *other = lookup ? dv_member(w->v, w->j, o, "table") : NULL;
    DW_OBJ(w, o, kn, xu) {
        const char *t = (const char *)w->j->text + w->j->node[kn].v.s.a; const uint64_t n = w->j->node[kn].v.s.b; const int64_t x = (int64_t)xu;
        if (dw_same(w, kn, "do", 2) || dw_same(w, kn, "off", 3)) continue;
        if (!dw_in(args, t, n, type)) {
            if (dw_same(w, kn, "column", 6) && dw_in(args, "columns", 7, type)) { DW_EACH(w, x, c) dw_scol(w, (int64_t)c, 0); continue; }      /* the engine takes both */
            dw_say(w, DW_ODD, (int64_t)kn, NULL); dw_no(w, 0, "'%.*s' is not known here and does nothing", (int)(n > 60 ? 60 : n), t); continue;
        }
        if (dw_param(w, x)) continue;
        if (!strcmp(type, "condition")) dw_when(w, x, 0);
        else if (!strcmp(type, "formula")) { if (dw_t(w, x) == WJ_STR) dw_say(w, DW_SFORMULA, x, over); }
        else if (!strcmp(type, "table")) { if (dw_t(w, x) == WJ_STR) { dw_say(w, DW_TABLE, x, NULL); if (!dv_tab(w->v, other)) dw_no(w, 1, "there is no table '%.60s'", other); } }
        else if (!strcmp(type, "keys") || !strcmp(type, "key") || (!strcmp(d, "pivot") && !strcmp(type, "columns"))) dw_keys(w, x);
        else if (!strcmp(type, "values")) dw_values(w, x);
        else if (!strcmp(type, "columns")) {
            const int take = lookup && dw_same(w, kn, "take", 4), sorts = sort || dw_same(w, kn, "order", 5);
            DW_EACH(w, x, c) { const int obj = dw_t(w, (int64_t)c) == WJ_OBJ; const int64_t e = obj ? vu_get(w->j, (int64_t)c, "column") : (int64_t)c; if (take) { if (dw_t(w, e) == WJ_STR) dw_say(w, DW_COL, e, other); } else dw_scol(w, e, sorts); if (obj) dw_odd(w, (int64_t)c, take ? "column:x name:x" : "column:x desc:x blanks:x order:x match_case:x"); }
        } else if (!strcmp(type, "column")) dw_scol(w, x, 0);
        else if (!strcmp(type, "pairs")) {
            const int list = dw_t(w, x) == WJ_ARR; const int64_t a = list && w->j->node[x].n == 2 ? x + 1 : -1, b = a < 0 ? -1 : (int64_t)wj_next(w->j, (uint64_t)a);
            if (dw_t(w, x) == WJ_STR) dw_say(w, DW_SAME, x, other);
            else if (dw_t(w, a) == WJ_STR && dw_t(w, b) == WJ_STR) { dw_scol(w, a, 0); dw_say(w, DW_COL, b, other); }
            else DW_EACH(w, x, e) {
                const int64_t p = (int64_t)e; if (dw_t(w, p) == WJ_STR) dw_say(w, DW_SAME, p, other);
                else if (dw_t(w, p) == WJ_ARR && w->j->node[p].n == 2) { dw_scol(w, p + 1, 0); const int64_t r = (int64_t)wj_next(w->j, (uint64_t)p + 1); if (dw_t(w, r) == WJ_STR) dw_say(w, DW_COL, r, other); }
                else if (dw_t(w, p) == WJ_OBJ) { dw_scol(w, vu_get(w->j, p, "left"), 0); const int64_t r = vu_get(w->j, p, "right"); if (dw_t(w, r) == WJ_STR) dw_say(w, DW_COL, r, other); dw_odd(w, p, "left:x right:x"); }
            }
        } else if (rename && dw_t(w, x) == WJ_OBJ) DW_OBJ(w, x, kk, vv) { (void)vv; dw_say(w, DW_SKEY, (int64_t)kk, over); }
        else if (!strcmp(d, "formula") && dw_same(w, kn, "name", 4)) { char *c = dw_str(w, x); if (dw_now(w, c)) dw_scol(w, x, 0); }      /* a new content for a column that is there */
        else DW_EACH(w, x, c) (void)dw_param(w, (int64_t)c);
    }
    /* what the columns are called behind it */
    if (group || !strcmp(d, "pivot")) dw_grouped(w, vu_get(w->j, o, group ? "by" : "rows"), group ? vu_get(w->j, o, "values") : -1);
    else if (!strcmp(d, "spill")) { w->map = NULL; w->nmap = 0; w->moved = 1; }
    else if (rename || !strcmp(d, "unpivot")) {
        DvPair *m = NULL; uint32_t n = 0; const int64_t l = vu_get(w->j, o, rename ? "names" : "columns");
        for (uint32_t z = 0; z < w->nmap; z++) { int gone = 0; if (rename) { if (dw_t(w, l) == WJ_OBJ) DW_OBJ(w, l, kk, vv) { (void)vv; gone |= !strcasecmp(dw_str(w, (int64_t)kk), w->map[z].from); } } else DW_EACH(w, l, c) { char *t = dw_str(w, (int64_t)c); gone |= t && !strcasecmp(t, w->map[z].from); } if (!gone) dw_put(w, &m, &n, w->map[z].from, w->map[z].to); }
        w->map = m; w->nmap = n; w->moved = 1;
    } else if (!strcmp(d, "window") && vu_get(w->j, o, "name") < 0) {
        char *c = dv_member(w->v, w->j, o, "column"), *how = dv_member(w->v, w->j, o, "function"); const char *to = dw_now(w, c); WJBuf a = {0}, b = {0};
        if (to && how) { vu_s(&a, how); vu_s(&a, " of "); wjb_put(&b, a.p, a.n); vu_s(&a, c); vu_s(&b, to); const char *p = dv_keep(w->v, &a); dw_put(w, &w->map, &w->nmap, p, dv_keep(w->v, &b)); }
    } else if (lookup && other && w->t0 && !strcmp(other, w->t0)) {   /* columns come from the table with the new name, or with the new column */
        const int64_t take = vu_get(w->j, o, "take"); const DvTab *t = dv_tab(w->v, w->t1), *mine = w->moved ? NULL : dv_tab(w->v, over); const uint64_t n = take < 0 ? t ? t->n : 0 : dw_t(w, take) == WJ_ARR ? w->j->node[take].n : 1; uint64_t at = (uint64_t)(dw_t(w, take) == WJ_ARR ? take + 1 : take);
        for (uint64_t z = 0; z < n; z++) {
            const char *c, *c1; if (take < 0) { c1 = t->col[z]; c = w->c1 && !strcmp(c1, w->c1) ? w->c0 : c1; } else { const int64_t e = (int64_t)at; at = wj_next(w->j, at); if (dw_t(w, e) == WJ_OBJ && vu_get(w->j, e, "name") >= 0) continue; c = dw_t(w, e) == WJ_OBJ ? dv_member(w->v, w->j, e, "column") : dw_str(w, e); if (!c) continue; c1 = w->c0 && !strcmp(c, w->c0) ? w->c1 : c; }
            WJBuf a = {0}, b = {0}; vu_s(&a, w->t0); vu_s(&a, "."); vu_s(&a, c); vu_s(&b, w->t1); vu_s(&b, "."); vu_s(&b, c1); const char *p = dv_keep(w->v, &a), *q = dv_keep(w->v, &b); if (strcmp(p, q)) dw_put(w, &w->map, &w->nmap, p, q);      /* a name that was taken comes as "table.column" */
            if (strcmp(c, c1) && dv_col(mine, c) < 0) dw_put(w, &w->map, &w->nmap, c, c1);
        }
    }
}
static void dw_over(DvWalk *w, const char *table) { w->over = table; w->moved = 0; w->map = NULL; w->nmap = 0; if (table && w->c0 && w->t0 && !strcmp(table, w->t0)) dw_put(w, &w->map, &w->nmap, w->c0, w->c1); }      /* the steps begin with the columns of the table */
static void dw_steps(DvWalk *w, int64_t l) {
    char was[sizeof w->where]; memcpy(was, w->where, sizeof was); uint32_t k = 0; const size_t n = strlen(was);
    DW_EACH(w, l, x) { char *d = dw_t(w, (int64_t)x) == WJ_OBJ ? dv_member(w->v, w->j, (int64_t)x, "do") : NULL; snprintf(w->where + n, sizeof was - n, "%sstep %u (%.20s)", n ? ", " : "", ++k, d ? d : "?"); if (dw_t(w, (int64_t)x) == WJ_OBJ) dw_step(w, (int64_t)x); else dw_no(w, 1, "a step is an object"); }
    memcpy(w->where, was, sizeof was);
}
static void dw_chart(DvWalk *w, int64_t c) {
    if (dw_t(w, c) != WJ_OBJ) { dw_no(w, 1, "a chart is an object"); return; }
    char *kind = dv_member(w->v, w->j, c, "kind"); size_t k = 0; while (kind && k < sizeof bl_charts / sizeof *bl_charts && strcmp(bl_charts[k].name, kind)) k++;
    if (!kind || k == sizeof bl_charts / sizeof *bl_charts) dw_no(w, 1, "there is no chart '%.40s'", kind ? kind : "");
    dw_keys(w, vu_get(w->j, c, "x")); dw_keys(w, vu_get(w->j, c, "series")); dw_values(w, vu_get(w->j, c, "y")); dw_scol(w, vu_get(w->j, c, "size"), 0);
    const int64_t q = vu_get(w->j, c, "compare"); if (q >= 0) dw_when(w, q, 0);
    dw_odd(w, c, "kind:x x:x y:x series:x size:x limit:x count:x step:x sort:x compare:x");
}
static void dw_formats(DvWalk *w, int64_t l) {
    char type[24];
    DW_EACH(w, l, xu) {
        const int64_t o = (int64_t)xu; if (dw_t(w, o) != WJ_OBJ) { dw_no(w, 1, "a format is an object"); continue; }
        char *kind = dv_member(w->v, w->j, o, "kind"); size_t k = 0; if (!kind) kind = dv_dup(w->v, "rule", 4); while (k < sizeof bl_kinds / sizeof *bl_kinds && strcmp(bl_kinds[k].name, kind)) k++;
        if (k == sizeof bl_kinds / sizeof *bl_kinds) { dw_no(w, 1, "there is no format '%.40s'", kind); continue; }
        DW_EACH(w, vu_get(w->j, o, "columns"), c) dw_scol(w, (int64_t)c, 0);
        DW_EACH(w, vu_get(w->j, o, "column"), c) dw_scol(w, (int64_t)c, 0);
        const int64_t q = vu_get(w->j, o, "where"); if (q >= 0) dw_when(w, q, 0);
        DW_OBJ(w, o, kn, x) { (void)x; const char *t = (const char *)w->j->text + w->j->node[kn].v.s.a; const uint64_t n = w->j->node[kn].v.s.b; if (!dw_same(w, kn, "kind", 4) && !dw_same(w, kn, "column", 6) && !dw_in(bl_kinds[k].args, t, n, type)) { dw_say(w, DW_ODD, (int64_t)kn, NULL); dw_no(w, 0, "'%.*s' is not known here and does nothing", (int)(n > 60 ? 60 : n), t); } }
    }
}

/* ---- pages */
static const struct { const char *name, *list; } dw_blocks[] = {
    {"number", "summary:summary compare:compare? line:unit? date:date?"}, {"chart", "table:over steps:steps? chart:chart"}, {"sheet", "sheet:sheet count:number?"}, {"cross", "table:over steps:steps? down:keys across:keys values:values totals:logical?"},
    {"input", "input:input"}, {"calculation", "lines:lines"}, {"whatif", "rows:axis columns:axis? of:summary"}, {"text", "text:words"}, {"picture", "table:over column:tcol row:row"}, {"line", ""}
};
#define DW_FRAME "id:id width:width kind:text title:text? about:text? without:without? marks:marks?"
static const char *const dw_choices[] = {"list", "buttons", "period", "range", "search"};
static void dw_block(DvWalk *w, int64_t b) {
    char list[200]; char *kind = dw_t(w, b) == WJ_OBJ ? dv_member(w->v, w->j, b, "kind") : NULL; size_t k = 0; const size_t many = sizeof dw_blocks / sizeof *dw_blocks; if (!kind) { dw_no(w, 1, "a block is an object with 'id', 'width' and 'kind'"); return; }
    while (k < many && strcmp(dw_blocks[k].name, kind)) k++;
    if (k == many) { const int hidden = !strcmp(kind, "hidden"); dw_no(w, hidden, hidden ? "this block was hidden from the one who read the page: it cannot be saved without it" : "there is no block '%.40s'", kind); dw_say(w, DW_ODD, vu_get(w->j, b, "kind"), NULL); return; }
    dw_over(w, NULL); snprintf(list, sizeof list, "%s%s%s", DW_FRAME, *dw_blocks[k].list ? " " : "", dw_blocks[k].list); dw_object(w, b, list); w->table = NULL; w->over = NULL;
}
static void dw_place(DvWalk *w, const char *what, int64_t o, uint32_t k) { const int64_t i = dw_t(w, o) == WJ_OBJ ? vu_get(w->j, o, "id") : -1; if (dw_t(w, i) == WJ_INT) snprintf(w->where, sizeof w->where, "%s %lld", what, (long long)w->j->node[i].v.i); else snprintf(w->where, sizeof w->where, "%u. %s", k, what); }
static void dw_rows(DvWalk *w, int64_t l) {
    uint32_t n = 0; if (dw_t(w, l) != WJ_ARR) { dw_no(w, 1, "'rows' is a list of lists of blocks"); return; }
    DW_EACH(w, l, r) {
        if (dw_t(w, (int64_t)r) != WJ_ARR) { dw_no(w, 1, "a row is a list of blocks"); continue; }
        int64_t wide = 0; DW_EACH(w, (int64_t)r, b) { const int64_t x = dw_t(w, (int64_t)b) == WJ_OBJ ? vu_get(w->j, (int64_t)b, "width") : -1; if (dw_t(w, x) == WJ_INT && w->j->node[x].v.i > 0 && w->j->node[x].v.i <= 12) wide += w->j->node[x].v.i; dw_place(w, "block", (int64_t)b, ++n); if (n > 200) { dw_no(w, 1, "a page has at most 200 blocks"); return; } dw_say(w, DW_BLOCK, (int64_t)b, NULL); dw_block(w, (int64_t)b); dw_say(w, DW_END, (int64_t)b, NULL); *w->where = 0; }
        if (wide > 12) dw_no(w, 1, "the blocks of a row are %lld wide together: at most 12", (long long)wide);
    }
}
static void dw_choice(DvWalk *w, int64_t c) {
    char *kind = dw_t(w, c) == WJ_OBJ ? dv_member(w->v, w->j, c, "kind") : NULL; int k = 0; while (kind && k < 5 && strcmp(dw_choices[k], kind)) k++;
    if (!kind || k == 5) { dw_no(w, 1, "there is no choice '%.40s'", kind ? kind : ""); return; }
    dw_object(w, c, "id:choice kind:text column:far title:text? start:any? pages:pages1?");
    const int64_t s = vu_get(w->j, c, "start"); if (s < 0 || dw_t(w, s) == WJ_NULL) return;
    if (k < 2) { int bad = dw_t(w, s) != WJ_ARR; if (!bad) DW_EACH(w, s, x) bad |= !dw_plain(w, (int64_t)x) && dw_t(w, (int64_t)x) != WJ_NULL; if (bad) dw_no(w, 1, "'start' is a list of values"); return; }
    if (k == 4) { if (dw_t(w, s) != WJ_STR) dw_no(w, 1, "'start' is a text"); return; }
    if (dw_t(w, s) != WJ_OBJ) { dw_no(w, 1, "'start' is an object with 'from' and 'to'%s", k == 2 ? ", or with 'value'" : ""); return; }
    if (k == 2 && vu_get(w->j, s, "value") >= 0) {
        char *p = dv_member(w->v, w->j, s, "value"); const int64_t n = vu_get(w->j, s, "count"); Bl b; char e[200] = ""; memset(&b, 0, sizeof b); b.err = e; b.errlen = sizeof e; b.step = -1;
        if (!p || !bl_period(&b, "x", p, 1)) dw_no(w, 1, "there is no period '%.40s'", p ? p : "");
        if (n >= 0 && dw_t(w, n) != WJ_INT) dw_no(w, 1, "'count' is a number");
        bl_clear(&b); vt_code = 0; dw_odd(w, s, "value:x count:x"); return;
    }
    const int64_t a = vu_get(w->j, s, "from"), z = vu_get(w->j, s, "to"); if ((a < 0 && z < 0) || (a >= 0 && !dw_plain(w, a)) || (z >= 0 && !dw_plain(w, z))) dw_no(w, 1, "'start' needs 'from' or 'to'"); 
    dw_odd(w, s, "from:x to:x");
}
static void dw_lines(DvWalk *w, int64_t l) {
    const char **line = (const char **)dv_get(w->v, (dw_t(w, l) == WJ_ARR ? w->j->node[l].n + 1ull : 2) * sizeof *line); uint32_t n = 0; if (dw_t(w, l) != WJ_ARR || !w->j->node[l].n) { dw_no(w, 1, "'lines' is a list of lines"); return; }
    w->line = line; w->nline = 0;
    DW_EACH(w, l, xu) {
        const int64_t x = (int64_t)xu; char *name = dw_t(w, x) == WJ_OBJ ? dv_member(w->v, w->j, x, "name") : NULL; dw_object(w, x, "name:name title:text? look:look? formula:line? summary:summary? value:plain?"); 
        if (dw_t(w, x) != WJ_OBJ) continue;
        if ((vu_get(w->j, x, "formula") >= 0) + (vu_get(w->j, x, "summary") >= 0) + (vu_get(w->j, x, "value") >= 0) != 1) dw_no(w, 1, "a line has 'formula', 'summary' or 'value', one of them");
        for (uint32_t k = 0; name && k < n; k++) if (!strcasecmp(line[k], name)) dw_no(w, 1, "two lines are named '%.60s'", name);
        if (name) line[n++] = name;
        w->nline = n;
    }
    w->line = NULL; w->nline = 0;
}
static int dv_name_ok(const char *s) {                                /* as in _safe/src/dataset.rs */
    const size_t n = strlen(s); if (!n || n > 100 || (*s >= '0' && *s <= '9') || *s == '.' || !strcasecmp(s, "true") || !strcasecmp(s, "false")) return 0;
    for (; *s; s++) if (!bl_wordy((uint8_t)*s)) return 0;
    return 1;
}
/* ---- one member. type: the word behind its name in a list above */
static void dw_ref(DvWalk *w, int what, int kind, const char *word, int64_t x) {
    const DvObj *o = dw_t(w, x) == WJ_INT && w->j->node[x].v.i > 0 ? dv_no(&w->v->f, (uint64_t)w->j->node[x].v.i) : NULL;
    if (!o || o->kind != kind || o->form != 1) dw_no(w, 1, "there is no %s with this number", word); else dw_say(w, what, x, NULL);
}
static void dw_tcol(DvWalk *w, int64_t x, const char *table) {        /* a column of the table itself */
    char *c = dw_str(w, x); if (!c) { dw_no(w, 1, "the name of a column was expected"); return; }
    if (dv_tab(w->v, table) && dv_col(dv_tab(w->v, table), c) < 0) dw_no(w, 1, "the table '%.60s' has no column '%.60s'", table, c);
    dw_say(w, DW_COL, x, table);
}
static void dw_table(DvWalk *w, int64_t x) { char *t = dw_str(w, x); if (!t || !dv_tab(w->v, t)) dw_no(w, 1, "there is no table '%.60s'", t ? t : ""); if (t) dw_say(w, DW_TABLE, x, NULL); w->table = t; }
static void dw_member(DvWalk *w, const char *type, const char *name, int64_t x) {
#define IS(t_) (!strcmp(type, t_))
#define WANT(is_, what_) do { if (!(is_)) { dw_no(w, 1, "'%s' has to be %s", name, what_); return; } } while (0)
    const int t = dw_t(w, x);
    if (IS("any")) return;
    if (IS("text")) WANT(t == WJ_STR, "a text");
    else if (IS("number")) WANT(dw_num(w, x), "a number");
    else if (IS("logical")) WANT(dw_yes(w, x), "true or false");
    else if (IS("plain")) WANT(dw_plain(w, x), "a number, a text, true or false");
    else if (IS("plains")) { int bad = t != WJ_ARR || !w->j->node[x].n; if (!bad) DW_EACH(w, x, e) bad |= !dw_plain(w, (int64_t)e); WANT(!bad, "a list of values"); }
    else if (IS("table")) dw_table(w, x);
    else if (IS("over")) { dw_table(w, x); dw_over(w, w->table); }
    else if (IS("tcol")) dw_tcol(w, x, w->table);
    else if (IS("cols")) { WANT(t == WJ_ARR, "a list of columns"); DW_EACH(w, x, e) dw_tcol(w, (int64_t)e, w->table); }
    else if (IS("date")) dw_tcol(w, x, w->over);
    else if (IS("far")) {
        const int64_t a = x + 1, b = t == WJ_ARR && w->j->node[x].n == 2 ? (int64_t)wj_next(w->j, (uint64_t)a) : -1; WANT(b >= 0 && dw_t(w, a) == WJ_STR && dw_t(w, b) == WJ_STR, "[\"table\", \"column\"]");
        char *n = dw_str(w, a); if (!dv_tab(w->v, n)) dw_no(w, 1, "there is no table '%.60s'", n);
        dw_say(w, DW_TABLE, a, NULL); dw_tcol(w, b, n);
    } else if (IS("coltypes")) {
        WANT(t == WJ_ARR, "a list of [\"column\", \"type\"]");
        DW_EACH(w, x, e) { const int64_t p = (int64_t)e, a = p + 1, b = dw_t(w, p) == WJ_ARR && w->j->node[p].n == 2 ? (int64_t)wj_next(w->j, (uint64_t)a) : -1; WANT(b >= 0 && dw_t(w, a) == WJ_STR && dw_t(w, b) == WJ_STR, "a list of [\"column\", \"type\"]"); dw_say(w, DW_COL, a, w->table); }
    } else if (IS("looks") || IS("slooks")) { WANT(t == WJ_OBJ, "an object: column -> look"); DW_OBJ(w, x, k, v) { dw_say(w, IS("looks") ? DW_KEYCOL : DW_SKEY, (int64_t)k, IS("looks") ? w->table : w->over); dw_member(w, "look", name, (int64_t)v); } }
    else if (IS("look")) dw_object(w, x, "places:places? thousands:logical? percent:logical? unit:text? before:text? date:dateform? empty:text?");
    else if (IS("places")) WANT(t == WJ_INT && w->j->node[x].v.i >= 0 && w->j->node[x].v.i <= 15, "0 to 15");
    else if (IS("dateform")) { char *s = dw_str(w, x); WANT(s && (!strcmp(s, "day") || !strcmp(s, "month") || !strcmp(s, "quarter") || !strcmp(s, "year") || !strcmp(s, "time")), "day, month, quarter, year or time"); }
    else if (IS("unit")) { char *s = dw_str(w, x); size_t k = 0; while (s && k < sizeof bl_units / sizeof *bl_units && strcmp(bl_units[k], s)) k++; WANT(s && k < sizeof bl_units / sizeof *bl_units, "a unit of time, such as month"); }
    else if (IS("formula")) { WANT(t == WJ_STR, "a formula"); dw_say(w, DW_FORMULA, x, w->table); }
    else if (IS("line")) { WANT(t == WJ_STR, "a formula"); dw_say(w, DW_LINE, x, NULL); }
    else if (IS("words")) { WANT(t == WJ_STR, "a text"); dw_say(w, DW_WORDS, x, NULL); }
    else if (IS("name")) { char *s = dw_str(w, x); WANT(s && dv_name_ok(s), "a name for formulas: letters, digits, _ and ., not a digit first"); }
    else if (IS("steps")) dw_steps(w, x);
    else if (IS("formats")) dw_formats(w, x);
    else if (IS("chart")) dw_chart(w, x);
    else if (IS("keys")) dw_keys(w, x);
    else if (IS("values")) dw_values(w, x);
    else if (IS("page")) dw_ref(w, DW_PAGE, DV_PAGE, "page", x);
    else if (IS("sheet")) dw_ref(w, DW_SHEET, DV_SHEET, "sheet", x);
    else if (IS("input")) dw_ref(w, DW_INPUT, DV_INPUT, "input", x);
    else if (IS("summary")) {                                         /* of a block, a line or a table of results: it brings its table with it */
        const DvObj *o = t == WJ_INT && w->j->node[x].v.i > 0 ? dv_no(&w->v->f, (uint64_t)w->j->node[x].v.i) : NULL; dw_ref(w, DW_SUMMARY, DV_SUMMARY, "summary", x);
        if (o && o->kind == DV_SUMMARY) { WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *q = r < 0 ? NULL : dv_member(w->v, &j, r, "table"); wj_free(&j); if (q) dw_over(w, q); }
    } else if (IS("pages")) { WANT(t == WJ_ARR, "a list of numbers"); DW_EACH(w, x, e) dw_ref(w, DW_PAGE, DV_PAGE, "page", (int64_t)e); }
    else if (IS("inputs")) { WANT(t == WJ_ARR, "a list of numbers"); DW_EACH(w, x, e) dw_ref(w, DW_INPUT, DV_INPUT, "input", (int64_t)e); }
    else if (IS("rows")) dw_rows(w, x);
    else if (IS("choices")) { uint32_t n = 0; WANT(t == WJ_ARR && w->j->node[x].n <= 50, "a list of at most 50 choices"); DW_EACH(w, x, e) { dw_place(w, "choice", (int64_t)e, ++n); dw_say(w, DW_CHOICE, (int64_t)e, NULL); dw_choice(w, (int64_t)e); dw_say(w, DW_END, (int64_t)e, NULL); *w->where = 0; } }
    else if (IS("id") || IS("choice")) {
        WANT(t == WJ_INT && w->j->node[x].v.i >= 1 && w->j->node[x].v.i < UINT32_MAX, "a number from 1"); const uint32_t id = (uint32_t)w->j->node[x].v.i;
        for (uint32_t k = 0; k < w->nid; k++) if (w->id[k] == id) { dw_no(w, 1, "the id %u is there twice", id); return; }
        if (w->nid < 256) { w->idk[w->nid] = IS("choice"); w->id[w->nid++] = id; }
    } else if (IS("width")) { const int64_t n = t == WJ_INT ? w->j->node[x].v.i : 0; WANT(n == 3 || n == 4 || n == 6 || n == 8 || n == 12, "3, 4, 6, 8 or 12"); }
    else if (IS("without")) { WANT(t == WJ_ARR, "a list of ids of choices"); DW_EACH(w, x, e) { int hit = 0; for (uint32_t k = 0; k < w->nid; k++) hit |= w->idk[k] && dw_t(w, (int64_t)e) == WJ_INT && w->j->node[e].v.i == w->id[k]; if (!hit) dw_no(w, 1, "'without' names a choice that is not on this page"); } }
    else if (IS("marks")) { char *s = dw_str(w, x); WANT(s && (!strcmp(s, "part") || !strcmp(s, "filter") || !strcmp(s, "stay")), "part, filter or stay"); }
    else if (IS("pages1")) { char *s = dw_str(w, x); WANT(s && (!strcmp(s, "one") || !strcmp(s, "all")), "one or all"); }
    else if (IS("compare")) { char *s = dw_str(w, x); if (!s || strcmp(s, "before")) dw_when(w, x, 0); }
    else if (IS("lines")) dw_lines(w, x);
    else if (IS("axis")) {
        dw_object(w, x, "input:input values:plains? from:number? to:number? step:number?"); if (t != WJ_OBJ) return;
        const int64_t a = vu_get(w->j, x, "from"), b = vu_get(w->j, x, "to"), s = vu_get(w->j, x, "step"); const int range = a >= 0 && b >= 0 && s >= 0; WANT((vu_get(w->j, x, "values") >= 0) != range && (range || (a < 0 && b < 0 && s < 0)), "an input with 'values', or with 'from', 'to' and 'step'"); if (range && dw_num(w, s)) WANT(dw_f(w, s) > 0, "in steps above 0");
    } else if (IS("row")) { WANT(t == WJ_OBJ && w->j->node[x].n, "an object: column -> value"); DW_OBJ(w, x, k, v) { char *c = dw_str(w, (int64_t)k); if (dv_tab(w->v, w->table) && dv_col(dv_tab(w->v, w->table), c) < 0) dw_no(w, 1, "the table '%.60s' has no column '%.60s'", w->table, c); if (!dw_plain(w, (int64_t)v) && dw_t(w, (int64_t)v) != WJ_NULL) dw_no(w, 1, "'%.60s' is a value", c); dw_say(w, DW_KEYCOL, (int64_t)k, w->table); } }
    else if (IS("colours")) {
        WANT(t == WJ_OBJ, "an object: \"table.column\" -> value -> number"); DW_OBJ(w, x, k, v) { int bad = dw_t(w, (int64_t)v) != WJ_OBJ; if (!bad) DW_OBJ(w, v, k2, v2) { (void)k2; bad |= dw_t(w, (int64_t)v2) != WJ_INT || w->j->node[v2].v.i < 1; } WANT(!bad, "numbers from 1 for values, never a colour"); dw_say(w, DW_COLOUR, (int64_t)k, NULL); }
    } else if (IS("sets")) {
        WANT(t == WJ_ARR, "a list of {\"name\", \"values\"}"); DW_EACH(w, x, e) { dw_object(w, (int64_t)e, "name:text values:set"); }
    } else if (IS("set")) { WANT(t == WJ_OBJ, "an object: input -> value"); DW_OBJ(w, x, k, v) { char *n = dw_str(w, (int64_t)k); const DvObj *o = dv_value(&w->v->f, n); if (!o || o->kind != DV_INPUT) dw_no(w, 1, "there is no input '%.60s'", n); if (!dw_plain(w, (int64_t)v)) dw_no(w, 1, "'%.60s' is a value", n); dw_say(w, DW_SETKEY, (int64_t)k, NULL); } }
    else dw_no(w, 1, "'%s' is of an unknown type", name);
#undef WANT
#undef IS
}
static const char *const dw_kinds[DV_KINDS] = {"", "title:text? about:text? database:text? first:page? pages:pages? colours:colours? sets:sets?", "title:text? about:text? columns:coltypes key:cols? label:formula? look:looks?", "title:text? about:text? from:far to:far",
    "title:text? about:text? table:table formula:formula look:look?", "title:text? about:text? value:plain min:number? max:number? step:number? values:plains? look:look?", "title:text? about:text? table:over steps:steps? chart:chart? formats:formats? look:slooks?",
    "title:text? about:text? choices:choices? inputs:inputs? rows:rows"};
/* the whole object */
static void dw_go(DvWalk *w, const DvObj *o, const WJDoc *j) {
    w->o = o; w->j = j; w->table = o->kind == DV_TABLE ? o->name : NULL; w->over = NULL; *w->where = 0; w->nid = 0; w->line = NULL; w->nline = 0; w->map = NULL; w->nmap = 0; w->moved = 0;
    if (o->kind < 1 || o->kind >= DV_KINDS || o->form != 1) { if (w->see) w->see(w, DW_ODD, -1); return; }
    if (o->kind == DV_TABLE) { if (!dv_tab(w->v, o->name)) dw_no(w, 1, "there is no table '%.60s'", o->name); if (w->see) w->see(w, DW_TABLE, -1); }      /* -1: its own name */
    dw_object(w, 0, dw_kinds[o->kind]);
}
