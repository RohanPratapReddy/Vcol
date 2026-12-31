/* part.c: part of use.c. {"do": "part"}: a new, smaller file with some pages and only what they need: the rows without the columns that nobody looks at, or already summed up, so that no single row can be read
 * in it. Summed up, a table becomes one line for each group that a page can still choose or show, and SUM([price]*[amount]) becomes SUM([revenue (sum)]) over these lines. What cannot be said with such lines, is
 * left out and named. And pages that were made for another file: what they need, what of it is here, and taking them over */

typedef struct { uint8_t *raw; const char **why; int used, whole, sums; uint64_t lines; } WpTab;      /* raw: columns that go along as they are. whole: other tables look into its rows. sums: it is summed up */
typedef struct { uint32_t tab; const char *how, *arg, *name, *why; uint8_t *col; } WpAgg;      /* how: SUM COUNT COUNTA MIN MAX ROWS; arg: over what; col: the columns in it */
typedef struct { int state, goes; const char *no, *raw, *summed; uint32_t tab; } WpObj;      /* state: 0 not looked at, 1 looking, 2 yes, 3 no. raw, summed: its text for a table with all rows, and for one that is summed up */
typedef struct { uint32_t page; const char *block, *why; } WpOut;
typedef struct { const WuAsk *q; Dv v; int sums; WpTab *t; WpAgg *a; uint32_t na; WpObj *o; WpOut *out; uint32_t nout; const char *why, *no; } WuPart;

__attribute__((format(printf, 2, 3))) static int wpt_no(WuPart *p, const char *f, ...) { char t[400]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a); if (!p->no) p->no = dv_dup(&p->v, t, strlen(t)); return 1; }
__attribute__((format(printf, 2, 3))) static const char *wpt_say(WuPart *p, const char *f, ...) { char t[400]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a); return dv_dup(&p->v, t, strlen(t)); }
static int wpt_tab(const WuPart *p, const char *name) { for (uint32_t k = 0; name && k < p->v.ntab; k++) if (!strcmp(p->v.tab[k].name, name)) return (int)k; for (uint32_t k = 0; name && k < p->v.ntab; k++) if (!strcasecmp(p->v.tab[k].name, name)) return (int)k; return -1; }
static int wpt_col(const WuPart *p, int t, const char *name) { const DvTab *x = t < 0 ? NULL : &p->v.tab[t]; const int k = x && name ? dv_col(x, name) : -1; if (k >= 0) return k; for (uint32_t z = 0; x && name && z < x->n; z++) if (!strcasecmp(x->col[z], name)) return (int)z; return -1; }
static void wpt_use(WuPart *p, int t) { if (t >= 0) p->t[t].used = 1; }
static void wpt_raw(WuPart *p, int t, const char *name) { const int c = wpt_col(p, t, name); wpt_use(p, t); if (c >= 0) { p->t[t].raw[c] = 1; if (!p->t[t].why[c]) p->t[t].why[c] = p->why; } }
static void wpt_all(WuPart *p, int t) { wpt_use(p, t); for (uint32_t c = 0; t >= 0 && c < p->v.tab[t].n; c++) { p->t[t].raw[c] = 1; if (!p->t[t].why[c]) p->t[t].why[c] = p->why; } }
static const char *wpt_title(WuPart *p, const DvObj *o) { WJDoc j; wj_init(&j); const int64_t r = wj_parse(&j, (const uint8_t *)o->text, o->ntext); char *t = r < 0 ? NULL : dv_member(&p->v, &j, r, "title"); wj_free(&j); return t && *t ? t : o->name; }

/* ---- a formula over all rows, as one over their sums */
static const char *wpt_agg(WuPart *p, int t, const char *how, const char *arg, const uint8_t *col, const char *base) {      /* -> the column of the new table */
    static const char *const words[] = {"SUM", "sum", "COUNT", "count", "COUNTA", "filled", "MIN", "min", "MAX", "max", "ROWS", "rows"}; const char *w = ""; for (int k = 0; k < 12; k += 2) if (!strcmp(words[k], how)) w = words[k + 1];
    for (uint32_t k = 0; k < p->na; k++) if (p->a[k].tab == (uint32_t)t && !strcmp(p->a[k].how, how) && !strcmp(p->a[k].arg, arg)) return p->a[k].name;
    if (!(p->na % 64)) { WpAgg *a = (WpAgg *)dv_get(&p->v, (p->na + 64ull) * sizeof *a); if (p->na) memcpy(a, p->a, p->na * sizeof *a); p->a = a; }
    const char *name = strcmp(how, "ROWS") ? wpt_say(p, "%.80s (%s)", base, w) : "rows";
    for (int n = 2, again = 1; again; n++) { again = wpt_col(p, t, name) >= 0; for (uint32_t k = 0; k < p->na; k++) again |= p->a[k].tab == (uint32_t)t && !strcasecmp(p->a[k].name, name); if (again) name = strcmp(how, "ROWS") ? wpt_say(p, "%.80s (%s %d)", base, w, n) : wpt_say(p, "rows (%d)", n); }
    WpAgg *a = &p->a[p->na++]; a->tab = (uint32_t)t; a->how = how; a->arg = dv_dup(&p->v, arg, strlen(arg)); a->name = name; a->why = p->why; a->col = (uint8_t *)dv_get(&p->v, p->v.tab[t].n + 1ull); if (col) memcpy(a->col, col, p->v.tab[t].n); wpt_use(p, t); return name;
}
typedef struct { WuPart *p; const char *f, *base; int t; WJBuf out; uint32_t at; uint8_t *col; } WpForm;
static const char *wpt_close(const char *s) {                          /* behind the ) that belongs to the ( at s */
    int deep = 0;
    for (; *s; s++) {
        if (*s == '"') { for (s++; *s && (*s != '"' || s[1] == '"'); s++) if (*s == '"') s++; if (!*s) return s; }
        else if (*s == '\'') { for (s++; *s && (*s != '\'' || s[1] == '\''); s++) if (*s == '\'') s++; if (!*s) return s; }
        else if (*s == '[') { const int twice = s[1] == '[' || (s[1] == '@' && s[2] == '['); while (*s && *s != ']') s += *s == '\'' && s[1] && strchr("[]#'@", s[1]) ? 2 : 1; if (!*s) return s; if (twice && s[1] == ']') s++; }
        else if (*s == '(') deep++; else if (*s == ')' && !--deep) return s + 1;
    }
    return s;
}
static int wpt_object(WuPart *p, const DvObj *o);
static int wpt_node(WpForm *w, const BlNode *n, int in) {              /* in: within the brackets of a sum: single rows */
    WuPart *p = w->p;
    if (n->op == BN_NUM || n->op == BN_TEXT || n->op == BN_BOOL || n->op == BN_NONE) return 0;
    if (n->op == BN_NAME || n->op == BN_COL) {
        const DvObj *o = n->op == BN_NAME ? dv_value(&p->v.f, n->s) : NULL;
        if (o) return in ? wpt_no(p, "'%.60s' stands inside of a sum: that is worked out row by row", o->name) : o->kind == DV_SUMMARY ? wpt_object(p, o) : 0;
        if (n->tab && wpt_tab(p, n->tab) != w->t) return wpt_no(p, "its formula looks at another table");
        const int c = wpt_col(p, w->t, n->s); if (c < 0) return wpt_no(p, "'%.60s' is not known here", n->s);
        if (!in) return wpt_no(p, "its formula takes the column '%.60s' as a whole", n->s);
        w->col[c] = 1; return 0;
    }
    if (n->op == BN_CALL && n->fn) {
        static const char *const sums[] = {"SUM", "COUNT", "COUNTA", "MIN", "MAX", "AVERAGE", "ROWS"}, *const now[] = {"NOW", "TODAY", "RAND", "RANDBETWEEN", "ROW", "LET", "LAMBDA"}; int k = 0; while (k < 7 && strcmp(sums[k], n->fn->name)) k++;
        for (int z = 0; z < 7; z++) if (!strcmp(now[z], n->fn->name) && (in || z > 3)) return wpt_no(p, "%s needs the single rows", n->fn->name);
        if (k < 7) {
            if (in) return wpt_no(p, "%s within a sum needs the single rows", n->fn->name);
            if (n->na != 1 || n->a[0]->op == BN_LIST) return wpt_no(p, "%s of several things needs the single rows", n->fn->name);
            const char *open = w->f + n->at; while (*open && *open != '(') open++;
            const char *end = wpt_close(open); WJBuf arg = {0}; if (end > open + 2) wjb_put(&arg, open + 1, (uint64_t)(end - open - 2)); wjb_put(&arg, "", 1); w->col = (uint8_t *)dv_get(&p->v, p->v.tab[w->t].n + 1ull);
            const int whole = k == 6 && n->a[0]->op == BN_NAME && wpt_tab(p, n->a[0]->s) == w->t && wpt_col(p, w->t, n->a[0]->s) < 0; if (!whole && wpt_node(w, n->a[0], 1)) { free(arg.p); return 1; }
            wjb_put(&w->out, w->f + w->at, (uint64_t)(w->f + n->at - (w->f + w->at)));
            if (k == 5) { vu_s(&w->out, "(SUM("); dt_col(&w->out, wpt_agg(p, w->t, "SUM", (const char *)arg.p, w->col, w->base), 0); vu_s(&w->out, ")/SUM("); dt_col(&w->out, wpt_agg(p, w->t, "COUNT", (const char *)arg.p, w->col, w->base), 0); vu_s(&w->out, "))"); }
            else { vu_s(&w->out, k == 3 ? "MIN(" : k == 4 ? "MAX(" : "SUM("); dt_col(&w->out, wpt_agg(p, w->t, sums[k], k == 6 ? "" : (const char *)arg.p, k == 6 ? NULL : w->col, w->base), 0); vu_s(&w->out, ")"); }
            w->at = (uint32_t)(end - w->f); free(arg.p); return 0;
        }
        for (const char *c = strchr(n->fn->args, ':'); c; c = strchr(c + 1, ':')) if (strchr("rla", c[1]) && c[1]) return wpt_no(p, "%s needs the single rows", n->fn->name);
    } else if (n->op != BN_BIN && n->op != BN_NEG && n->op != BN_PCT) return wpt_no(p, "its formula needs the single rows");
    for (uint32_t k = 0; k < n->na; k++) if (wpt_node(w, n->a[k], in)) return 1;
    return 0;
}
/* NULL: p->no says why. row: a formula of single rows, whose columns go along as they are */
static char *wpt_formula(WuPart *p, int t, const char *f, const char *base, int row) {
    if (p->t[t].whole) {                                              /* its rows go along: nothing has to change */
        DvToks q; char no[300]; if (dv_tokens(&p->v, f, &q, no, sizeof no)) { (void)wpt_no(p, "%s", no); return NULL; }
        for (uint32_t k = 0; k < q.n; k++) { const DvObj *o = q.t[k].what == DT_NAME ? dv_value(&p->v.f, q.t[k].name) : NULL; if (o && o->kind == DV_SUMMARY && !row) { if (wpt_object(p, o)) return NULL; } else if (!o) wpt_raw(p, q.t[k].tab ? wpt_tab(p, q.t[k].tab) : t, q.t[k].name); }
        return dv_dup(&p->v, f, strlen(f));
    }
    Bl b; char why[300] = ""; memset(&b, 0, sizeof b); b.err = why; b.errlen = sizeof why; b.step = -1; WpForm w; memset(&w, 0, sizeof w); w.p = p; w.f = f; w.t = t; w.base = base; w.col = (uint8_t *)dv_get(&p->v, p->v.tab[t].n + 1ull);
    const BlNode *n = bl_parse(&b, f); int bad = !n || b.bad ? wpt_no(p, "%s", *why ? why : "its formula cannot be read") : wpt_node(&w, n, row); if (!bad && row) for (uint32_t c = 0; c < p->v.tab[t].n; c++) if (w.col[c]) wpt_raw(p, t, p->v.tab[t].col[c]);
    bl_clear(&b); vt_code = 0; if (!bad) vu_s(&w.out, f + w.at);
    if (bad) { free(w.out.p); return NULL; } return dv_keep(&p->v, &w.out);
}

/* ---- what is needed as it is: seen by the walk of utils/dataset */
static void wpt_see(DvWalk *w, int what, int64_t x) {
    WuPart *p = (WuPart *)w->ctx; Dv *v = w->v; if (what == DW_BLOCK || what == DW_CHOICE || what == DW_END || what == DW_ODD) return;
    if (what == DW_TABLE) { wpt_use(p, wpt_tab(p, x < 0 ? w->o->name : dw_str(w, x))); return; }
    if (what == DW_SUMMARY || what == DW_SHEET) { const DvObj *o = dv_no(&v->f, (uint64_t)w->j->node[x].v.i); if (o) (void)wpt_object(p, o); return; }
    if (what == DW_SETKEY || what == DW_PARAM || what == DW_COLOUR || what <= DW_SUMVALUE) return;
    char *s = dw_str(w, x), why[300]; const int over = wpt_tab(p, w->over), mine = wpt_tab(p, w->table); if (!s) return;
    if (what == DW_COL || what == DW_KEYCOL) wpt_raw(p, mine, s);
    else if (what == DW_SCOL || what == DW_SKEY) wpt_raw(p, over, s);
    else if (what == DW_SSORT) { wpt_raw(p, over, s); if (*s == '-') wpt_raw(p, over, s + 1); }
    else if (what == DW_SAME) { wpt_raw(p, over, s); wpt_raw(p, mine, s); }
    else {
        if (p->sums && what == DW_SFORMULA) { if (over >= 0) (void)wpt_formula(p, over, s, "", 1); return; }
        DvToks q; if (what == DW_WORDS) dv_braces(v, s, &q); else (void)dv_tokens(v, s, &q, why, sizeof why);
        const int home = what == DW_FORMULA ? mine : over;
        for (uint32_t k = 0; k < q.n; k++) {
            const DvObj *o = q.t[k].what == DT_NAME ? dw_value(w, what, q.t[k].name) : NULL; if (o) { if (o->kind == DV_SUMMARY) (void)wpt_object(p, o); continue; }
            if (q.t[k].tab) { wpt_raw(p, wpt_tab(p, q.t[k].tab), q.t[k].name); if (*q.t[k].name == '#') wpt_all(p, wpt_tab(p, q.t[k].tab)); }
            else if (wpt_col(p, home, q.t[k].name) >= 0) wpt_raw(p, home, q.t[k].name);
            else if (q.t[k].what == DT_NAME && wpt_tab(p, q.t[k].name) >= 0) wpt_all(p, wpt_tab(p, q.t[k].name));
        }
    }
}
static void wpt_walk(WuPart *p, const WJDoc *j, const DvObj *o, DvWalk *w) { memset(w, 0, sizeof *w); w->v = &p->v; w->j = j; w->o = o; w->see = wpt_see; w->ctx = p; }
/* the rows of a sheet: up to the step that says which columns there are, all of them show. from: the steps */
static void wpt_shown(WuPart *p, const WJDoc *j, const DvObj *o, int t, int64_t steps) {
    DvWalk w; wpt_walk(p, j, o, &w); int all = 1;
    DW_EACH(&w, steps, x) {
        char *d = dw_t(&w, (int64_t)x) == WJ_OBJ ? dv_member(&p->v, j, (int64_t)x, "do") : NULL; const int64_t off = d ? vu_get(j, (int64_t)x, "off") : -1; if (!d || dw_t(&w, off) == WJ_TRUE) continue;
        if (!strcmp(d, "lookup") && vu_get(j, (int64_t)x, "take") < 0) wpt_all(p, wpt_tab(p, dv_member(&p->v, j, (int64_t)x, "table")));
        if (!strcmp(d, "select") || !strcmp(d, "group") || !strcmp(d, "pivot") || !strcmp(d, "spill")) { all = 0; break; }
    }
    if (all) wpt_all(p, t);
}

/* ---- a block, or a sheet, that stands on sums. 1: it cannot, p->no says why */
static int wpt_single(const WJDoc *j, int64_t o) {                     /* a condition that compares a row with all the others */
    static const char *const l[] = {"top", "bottom", "above_average", "below_average", "duplicate", "single"}; int hit = 0; const uint64_t end = wj_next(j, (uint64_t)o);
    for (uint64_t x = (uint64_t)o; x < end; x++) for (int k = 0; k < 6; k++) hit |= j->node[x].t == WJ_STR && j->node[x].v.s.b == strlen(l[k]) && !memcmp(j->text + j->node[x].v.s.a, l[k], j->node[x].v.s.b);
    return hit;
}
static int wpt_cond(WuPart *p, DvWalk *w, int64_t x) { if (x < 0) return 0; if (wpt_single(w->j, x)) return wpt_no(p, "a condition compares a row with all the others"); dw_when(w, x, 0); return p->no != NULL; }
/* one value of a group, over sums: what takes its place into rep */
static int wpt_value(WuPart *p, DvWalk *w, int t, int64_t x, char **rep) {
    Dv *v = &p->v; const WJDoc *j = w->j; const int obj = dw_t(w, x) == WJ_OBJ; const int64_t s = obj ? vu_get(j, x, "summary") : -1;
    if (s >= 0) { const DvObj *o = dw_t(w, s) == WJ_INT ? dv_no(&v->f, (uint64_t)j->node[s].v.i) : NULL; return o ? wpt_object(p, o) : wpt_no(p, "a summary is missing"); }
    char *f = obj ? dv_member(v, j, x, "formula") : NULL, *c = obj ? dv_member(v, j, x, "column") : dw_str(w, x), *how = obj ? dv_member(v, j, x, "do") : NULL, *name = obj ? dv_member(v, j, x, "name") : NULL, *g = NULL; WJBuf b = {0}, a = {0};
    if (p->t[t].whole) { if (f) (void)wpt_formula(p, t, f, "", 0); else if (c) wpt_raw(p, t, c); return p->no != NULL; }
    if (f) { if (!(g = wpt_formula(p, t, f, name ? name : "value", 0))) return 1; if (!name) name = f; }
    else {
        static const char *const ways[] = {"sum", "SUM", "average", "AVERAGE", "count_values", "COUNTA", "min", "MIN", "max", "MAX"}; if (!how) how = dv_dup(v, c ? "sum" : "count", c ? 3 : 5);
        if (!strcmp(how, "count")) { vu_s(&a, "SUM("); dt_col(&a, wpt_agg(p, t, "ROWS", "", NULL, "rows"), 0); vu_s(&a, ")"); g = dv_keep(v, &a); if (!name && c) { vu_s(&b, "count of "); vu_s(&b, c); name = dv_keep(v, &b); } else if (!name) name = dv_dup(v, "count", 5); }
        else {
            int k = 0; while (k < 10 && strcmp(ways[k], how)) k += 2;
            const int at = wpt_col(p, t, c); if (k == 10) return wpt_no(p, "'%.40s' of a column needs the single rows", how); if (at < 0) return wpt_no(p, "'%.60s' comes from another table", c ? c : ""); if (k < 4 && strcmp(v->tab[t].type[at], "number")) return wpt_no(p, "'%.60s' holds no numbers", c);
            vu_s(&a, ways[k + 1]); vu_s(&a, "("); dt_col(&a, v->tab[t].col[at], 0); vu_s(&a, ")"); char *all = dv_keep(v, &a); if (!(g = wpt_formula(p, t, all, c, 0))) return 1;
            if (!name) { vu_s(&b, how); vu_s(&b, " of "); vu_s(&b, v->tab[t].col[at]); name = dv_keep(v, &b); }
        }
    }
    memset(&b, 0, sizeof b); vu_s(&b, "{\"formula\":"); vu_q(&b, g); vu_s(&b, ",\"name\":"); vu_q(&b, name); vu_s(&b, "}"); rep[x] = dv_keep(v, &b); return 0;
}
/* the steps up to a group (sheet), or all of them: only choosing rows and columns of other tables */
static int wpt_before(WuPart *p, DvWalk *w, int t, int64_t steps, char **rep, int sheet) {
    int found = 0;
    DW_EACH(w, steps, xu) {
        const int64_t x = (int64_t)xu, off = dw_t(w, x) == WJ_OBJ ? vu_get(w->j, x, "off") : -1; char *d = dw_t(w, x) == WJ_OBJ ? dv_member(&p->v, w->j, x, "do") : NULL; if (!d || dw_t(w, off) == WJ_TRUE || found) continue;
        if (!strcmp(d, "filter")) { if (wpt_cond(p, w, vu_get(w->j, x, "where"))) return 1; }
        else if (!strcmp(d, "sort")) dw_step(w, x);
        else if (!strcmp(d, "lookup")) { const int o = wpt_tab(p, dv_member(&p->v, w->j, x, "table")); if (o < 0) return wpt_no(p, "a table is missing"); if (o == t) return wpt_no(p, "it looks into its own rows"); p->t[o].whole = 1; if (vu_get(w->j, x, "take") < 0) wpt_all(p, o); dw_step(w, x); }
        else if (sheet && !strcmp(d, "group")) { found = 1; dw_keys(w, vu_get(w->j, x, "by")); const int64_t l = vu_get(w->j, x, "values"); DW_EACH(w, l, z) if (wpt_value(p, w, t, (int64_t)z, rep)) return 1; }
        else return wpt_no(p, "the step \"%.40s\" needs the single rows", d);
        if (p->no) return 1;
    }
    return sheet && !found ? wpt_no(p, "it shows single rows") : 0;
}
static int wpt_block(WuPart *p, const WJDoc *j, const DvObj *o, int64_t b, char **rep) {
    Dv *v = &p->v; DvWalk w; wpt_walk(p, j, o, &w); char *kind = dw_t(&w, b) == WJ_OBJ ? dv_member(v, j, b, "kind") : NULL; if (!kind || !strcmp(kind, "hidden")) return wpt_no(p, "you may not see it");
    const int64_t s = vu_get(j, b, !strcmp(kind, "whatif") ? "of" : "summary"), sh = vu_get(j, b, "sheet"), steps = vu_get(j, b, "steps"); const DvObj *of = dw_t(&w, s) == WJ_INT ? dv_no(&v->f, (uint64_t)j->node[s].v.i) : NULL; char *table = dv_member(v, j, b, "table"); const int t = wpt_tab(p, table);
    if (!strcmp(kind, "number") || !strcmp(kind, "whatif")) {
        if (!of) return wpt_no(p, "its summary is missing");
        if (wpt_object(p, of)) return 1;
        const int64_t c = vu_get(j, b, "compare"); char *date = dv_member(v, j, b, "date"); const int home = (int)p->o[of - v->f.o].tab; if (date) wpt_raw(p, home, date);
        if (c >= 0 && dw_t(&w, c) != WJ_STR) { dw_over(&w, v->tab[home].name); return wpt_cond(p, &w, c); }
        return 0;
    }
    if (!strcmp(kind, "sheet")) { const DvObj *x = dw_t(&w, sh) == WJ_INT ? dv_no(&v->f, (uint64_t)j->node[sh].v.i) : NULL; return x ? wpt_object(p, x) : wpt_no(p, "its sheet is missing"); }
    if (!strcmp(kind, "picture")) { if (t < 0) return wpt_no(p, "its table is missing"); p->t[t].whole = 1; wpt_raw(p, t, dv_member(v, j, b, "column")); const int64_t r = vu_get(j, b, "row"); if (dw_t(&w, r) == WJ_OBJ) DW_OBJ(&w, r, k, x) { (void)x; wpt_raw(p, t, dw_str(&w, (int64_t)k)); } return 0; }
    if (!strcmp(kind, "calculation")) { const int64_t l = vu_get(j, b, "lines"); DW_EACH(&w, l, x) { const int64_t z = dw_t(&w, (int64_t)x) == WJ_OBJ ? vu_get(j, (int64_t)x, "summary") : -1; const DvObj *y = dw_t(&w, z) == WJ_INT ? dv_no(&v->f, (uint64_t)j->node[z].v.i) : NULL; if (y && wpt_object(p, y)) return 1; } return 0; }
    if (!strcmp(kind, "text")) { char *f = dv_member(v, j, b, "text"); DvToks q; if (!f) return 0; dv_braces(v, f, &q); for (uint32_t k = 0; k < q.n; k++) { const DvObj *y = dv_value(&v->f, q.t[k].name); if (y && y->kind == DV_SUMMARY && wpt_object(p, y)) return 1; } return 0; }
    if (!strcmp(kind, "chart") || !strcmp(kind, "cross")) {
        if (t < 0) return wpt_no(p, "its table is missing");
        wpt_use(p, t); dw_over(&w, v->tab[t].name); if (wpt_before(p, &w, t, steps, rep, 0)) return 1;
        const int cross = !strcmp(kind, "cross"); const int64_t c = cross ? b : vu_get(j, b, "chart"), y = c < 0 ? -1 : vu_get(j, c, cross ? "values" : "y"); if (c < 0) return wpt_no(p, "it is not finished");
        if (!cross) { char *how = dv_member(v, j, c, "kind"); static const char *const l[] = {"scatter", "bubble", "box", "histogram"}; for (int k = 0; k < 4; k++) if (!how || !strcmp(how, l[k])) return wpt_no(p, "it shows single rows"); if (wpt_cond(p, &w, vu_get(j, c, "compare"))) return 1; }
        dw_keys(&w, vu_get(j, c, cross ? "down" : "x")); dw_keys(&w, vu_get(j, c, cross ? "across" : "series")); DW_EACH(&w, y, x) if (wpt_value(p, &w, t, (int64_t)x, rep)) return 1;
        return 0;
    }
    return 0;                                                         /* inputs and lines */
}
static char *wpt_text(WuPart *p, const WJDoc *j, char *const *rep) { WJBuf w = {0}; dv_dump(j, 0, rep, &w); return dv_keep(&p->v, &w); }
static int wpt_object(WuPart *p, const DvObj *o) {                     /* a summary or a sheet, once */
    Dv *v = &p->v; WpObj *m = &p->o[o - v->f.o]; if (m->state == 2) return 0; if (m->state == 3) { p->no = p->no ? p->no : m->no; return 1; } if (m->state == 1) return wpt_no(p, "'%.60s' names itself", o->name);
    WJDoc *j = (WJDoc *)dv_get(v, sizeof *j); wj_init(j); m->state = 1; const char *was = p->no, *why = p->why; p->no = NULL; p->why = wpt_say(p, "%s \"%.80s\"", dv_kind[o->kind], wpt_title(p, o)); int bad = 0; DvWalk w; wpt_walk(p, j, o, &w);
    if (wj_parse(j, (const uint8_t *)o->text, o->ntext) < 0) bad = wpt_no(p, "it is no JSON");
    else {
        const int t = wpt_tab(p, dv_member(v, j, 0, "table")); char **rep = (char **)dv_get(v, (j->nnode + 1) * sizeof *rep); m->raw = o->text; m->summed = o->text; m->tab = (uint32_t)(t < 0 ? 0 : t);
        if (t < 0) bad = wpt_no(p, "its table is missing");
        else if (!p->sums) { dw_go(&w, o, j); if (o->kind == DV_SHEET) wpt_shown(p, j, o, t, vu_get(j, 0, "steps")); }
        else if (o->kind == DV_SUMMARY) { const int64_t f = vu_get(j, 0, "formula"); char *g = dw_t(&w, f) == WJ_STR ? wpt_formula(p, t, dw_str(&w, f), o->name, 0) : NULL; if (g) { rep[f] = dv_quoted(v, g); m->summed = wpt_text(p, j, rep); } else bad = wpt_no(p, "it has no formula"); wpt_use(p, t); }
        else { dw_over(&w, v->tab[t].name); wpt_use(p, t); if (!(bad = wpt_before(p, &w, t, vu_get(j, 0, "steps"), rep, 1))) m->summed = wpt_text(p, j, rep); }
    }
    wj_free(j); if (bad) m->no = p->no; m->state = bad ? 3 : 2; m->goes |= !bad; p->no = was ? was : bad ? p->no : NULL; p->why = why; return bad;
}
/* a page. first: only which blocks can stay (keep), else what they need, and its new text */
static void wpt_page(WuPart *p, const DvObj *o, uint8_t **keep, int first) {
    Dv *v = &p->v; WJDoc j; wj_init(&j); if (wj_parse(&j, (const uint8_t *)o->text, o->ntext) < 0) return;
    DvWalk w; wpt_walk(p, &j, o, &w); char **rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *rep); if (first) *keep = (uint8_t *)dv_get(v, j.nnode + 1); const int64_t rows = vu_get(&j, 0, "rows"), ch = vu_get(&j, 0, "choices"); const char *title = wpt_title(p, o); WpObj *m = &p->o[o - v->f.o]; m->goes = 1;
    if (!p->sums) { p->why = wpt_say(p, "page \"%.80s\"", title); dw_go(&w, o, &j); m->raw = m->summed = o->text; wj_free(&j); return; }
    if (!first) {
        p->why = wpt_say(p, "a choice of \"%.80s\"", title); DW_EACH(&w, ch, c) { const int64_t l = dw_t(&w, (int64_t)c) == WJ_OBJ ? vu_get(&j, (int64_t)c, "column") : -1; if (dw_t(&w, l) == WJ_ARR && j.node[l].n == 2) wpt_raw(p, wpt_tab(p, dw_str(&w, l + 1)), dw_str(&w, (int64_t)wj_next(&j, (uint64_t)l + 1))); }
    }
    WJBuf all = {0}; int some = 0; vu_s(&all, "[");
    DW_EACH(&w, rows, r) {
        WJBuf line = {0}; int n = 0; if (dw_t(&w, (int64_t)r) != WJ_ARR) continue;
        DW_EACH(&w, (int64_t)r, b) {
            char *t = dw_t(&w, (int64_t)b) == WJ_OBJ ? dv_member(v, &j, (int64_t)b, "title") : NULL, *kind = t ? NULL : dw_t(&w, (int64_t)b) == WJ_OBJ ? dv_member(v, &j, (int64_t)b, "kind") : NULL; p->why = wpt_say(p, "\"%.80s\" on \"%.80s\"", t ? t : kind ? kind : "a block", title); p->no = NULL;
            if (first) { if (!((*keep)[b] = !wpt_block(p, &j, o, (int64_t)b, rep))) { if (!(p->nout % 64)) { WpOut *x = (WpOut *)dv_get(v, (p->nout + 64ull) * sizeof *x); if (p->nout) memcpy(x, p->out, p->nout * sizeof *x); p->out = x; } p->out[p->nout++] = (WpOut){o->no, t ? t : kind ? kind : "a block", p->no}; } p->no = NULL; continue; }
            if (!(*keep)[b]) continue;
            (void)wpt_block(p, &j, o, (int64_t)b, rep); p->no = NULL; vu_s(&line, n++ ? "," : "["); dv_dump(&j, b, rep, &line);
        }
        if (n) { vu_s(&all, some++ ? "," : ""); wjb_put(&all, line.p, line.n); vu_s(&all, "]"); } free(line.p);
    }
    vu_s(&all, "]"); if (first) free(all.p); else { m->raw = o->text; if (rows >= 0) rep[rows] = dv_keep(v, &all); else free(all.p); m->summed = wpt_text(p, &j, rep); }
    wj_free(&j);
}

/* every link between two tables that is known: from the pages, or from the database */
static void wpt_links(WuPart *p, DvRun *r) {
    memset(r, 0, sizeof *r); r->v = &p->v; dr_links(r); const uint32_t n = p->v.ntab; int *from = (int *)dv_get(&p->v, (n + 1ull) * sizeof *from), *q = (int *)dv_get(&p->v, (n + 1ull) * sizeof *q); uint8_t *had = (uint8_t *)dv_get(&p->v, n + 1ull);
    for (uint32_t a = 0; a < n; a++) had[a] = (uint8_t)p->t[a].used;
    for (uint32_t a = 0; a < n; a++) {                                /* the shortest way from each table to every other one that is needed */
        if (!had[a]) continue;
        uint32_t head = 0, tail = 0; for (uint32_t k = 0; k < n; k++) from[k] = -1;
        q[tail++] = (int)a;
        while (head < tail) { const int t = q[head++]; for (uint32_t k = 0; k < r->nl; k++) { const int x = wpt_tab(p, r->l[k].t0), y = wpt_tab(p, r->l[k].t1); if (x == t && y >= 0 && y != (int)a && from[y] < 0) { from[y] = (int)k; q[tail++] = y; } } }
        for (uint32_t b = 0; b < n; b++) for (int t = (int)b; had[b] && b != a && from[t] >= 0;) { const DrLink *l = &r->l[from[t]]; const int x = wpt_tab(p, l->t0); p->why = wpt_say(p, "leads to \"%.80s\"", l->t1); wpt_raw(p, x, l->c0); p->why = wpt_say(p, "\"%.80s\" leads to it", l->t0); wpt_raw(p, t, l->c1); if (x == (int)a) break; t = x; }
    }
}
/* the description of a table: without the columns that stay here */
static char *wpt_table(WuPart *p, const DvObj *o, int t) {
    Dv *v = &p->v; WJDoc j; wj_init(&j); if (wj_parse(&j, (const uint8_t *)o->text, o->ntext) < 0 || j.node[0].t != WJ_OBJ) { wj_free(&j); return dv_dup(v, "{}", 2); }
    char **rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *rep); DvWalk w; wpt_walk(p, &j, o, &w); const WpTab *m = &p->t[t]; const DvTab *d = &v->tab[t]; int all = 1; char why[300];
    DW_OBJ(&w, 0, k, x) {
        const int64_t y = (int64_t)x; WJBuf b = {0}; int some = 0;
        if (dw_same(&w, k, "columns", 7)) { vu_s(&b, "["); for (uint32_t c = 0; c < d->n; c++) if (m->raw[c]) { vu_s(&b, some++ ? ",[" : "["); vu_q(&b, d->col[c]); vu_s(&b, ","); vu_q(&b, d->type[c]); vu_s(&b, "]"); } if (m->sums) for (uint32_t a = 0; a < p->na; a++) if (p->a[a].tab == (uint32_t)t) { const char *ty = "number"; if (*p->a[a].how == 'M') for (uint32_t c = 0; c < d->n; c++) if (p->a[a].col[c]) { ty = d->type[c]; break; } vu_s(&b, some++ ? ",[" : "["); vu_q(&b, p->a[a].name); vu_s(&b, ","); vu_q(&b, ty); vu_s(&b, "]"); } vu_s(&b, "]"); rep[x] = dv_keep(v, &b); }
        else if (dw_same(&w, k, "key", 3)) { DW_EACH(&w, y, c) { const int z = wpt_col(p, t, dw_str(&w, (int64_t)c)); all &= z >= 0 && m->raw[z]; } if (!all || m->sums) rep[k] = dv_dup(v, "", 0); }
        else if (dw_same(&w, k, "label", 5)) { DvToks q; char *f = dw_str(&w, y); int fits = f && !m->sums && !dv_tokens(v, f, &q, why, sizeof why); for (uint32_t z = 0; fits && z < q.n; z++) { const int c = wpt_col(p, t, q.t[z].name); fits = c >= 0 && m->raw[c]; } if (!fits) rep[k] = dv_dup(v, "", 0); }
        else if (dw_same(&w, k, "look", 4) && dw_t(&w, y) == WJ_OBJ) DW_OBJ(&w, y, c, u) { (void)u; const int z = wpt_col(p, t, dw_str(&w, (int64_t)c)); if (z < 0 || !m->raw[z]) rep[c] = dv_dup(v, "", 0); }
    }
    char *s = wpt_text(p, &j, rep); wj_free(&j); return s;
}
/* the object about the file: its pages, and colours of columns that are there */
static char *wpt_dataset(WuPart *p, const DvObj *o) {
    Dv *v = &p->v; WJDoc j; wj_init(&j); if (wj_parse(&j, (const uint8_t *)o->text, o->ntext) < 0 || j.node[0].t != WJ_OBJ) { wj_free(&j); return dv_dup(v, "{}", 2); }
    char **rep = (char **)dv_get(v, (j.nnode + 1) * sizeof *rep); DvWalk w; wpt_walk(p, &j, o, &w);
    DW_OBJ(&w, 0, k, x) {
        const int64_t y = (int64_t)x; if (dw_same(&w, k, "database", 8)) rep[k] = dv_dup(v, "", 0);
        else if (dw_same(&w, k, "first", 5)) { const DvObj *a = dw_t(&w, y) == WJ_INT ? dv_no(&v->f, (uint64_t)j.node[y].v.i) : NULL; if (!a || !p->o[a - v->f.o].goes) rep[k] = dv_dup(v, "", 0); }
        else if (dw_same(&w, k, "pages", 5)) { WJBuf b = {0}; int some = 0; vu_s(&b, "["); DW_EACH(&w, y, e) { const DvObj *a = dw_t(&w, (int64_t)e) == WJ_INT ? dv_no(&v->f, (uint64_t)j.node[e].v.i) : NULL; if (a && p->o[a - v->f.o].goes) vu_f(&b, some++ ? ",%u" : "%u", a->no); } vu_s(&b, "]"); rep[x] = dv_keep(v, &b); }
        else if (dw_same(&w, k, "colours", 7) && dw_t(&w, y) == WJ_OBJ) DW_OBJ(&w, y, c, u) { (void)u; char *s = dw_str(&w, (int64_t)c); int in = 0; for (uint32_t t = 0; s && t < v->ntab; t++) { const size_t n = strlen(v->tab[t].name); if (!strncmp(s, v->tab[t].name, n) && s[n] == '.') { const int z = wpt_col(p, (int)t, s + n + 1); in |= z >= 0 && p->t[t].raw[z]; } } if (!in) rep[c] = dv_dup(v, "", 0); }
    }
    char *s = wpt_text(p, &j, rep); wj_free(&j); return s;
}
/* the rows of a table as one line for each group: SQL of the engine */
static char *wpt_groups(WuPart *p, const WuData *o, uint32_t t, int *rc) {
    const DvTab *d = &p->v.tab[t]; WJBuf w = {NULL, 0, 0}; WJDoc j; int64_t x = -1; int some = 0; vu_s(&w, "{\"do\":\"sql\""); wu_q(&w, "table", d->name); vu_s(&w, ",\"steps\":[{\"do\":\"group\",\"by\":["); for (uint32_t c = 0; c < d->n; c++) if (p->t[t].raw[c]) { if (some++) vu_s(&w, ","); vu_q(&w, d->col[c]); }
    vu_s(&w, "],\"values\":["); some = 0;
    for (uint32_t a = 0; a < p->na; a++) if (p->a[a].tab == t) { WJBuf f = {0}; vu_s(&f, p->a[a].how); vu_s(&f, "("); vu_s(&f, p->a[a].arg); vu_s(&f, ")"); wjb_put(&f, "", 1); vu_s(&w, some++ ? ",{" : "{"); if (!strcmp(p->a[a].how, "ROWS")) wu_q(&w, "do", "count"); else wu_q(&w, "formula", (const char *)f.p); wu_q(&w, "name", p->a[a].name); vu_s(&w, "}"); free(f.p); }
    vu_s(&w, "]}]"); *rc = wu_engine(p->q, o, &w, &j, "sql", &x); char *s = *rc ? NULL : vj_dup(&j, x); wj_free(&j); free(w.p); return s;
}
static void wpt_clear(WuPart *p) { p->na = 0; p->a = NULL; p->nout = 0; p->no = NULL; for (uint32_t k = 0; k < p->v.f.n; k++) memset(&p->o[k], 0, sizeof *p->o); for (uint32_t t = 0; t < p->v.ntab; t++) { WpTab *x = &p->t[t]; x->used = 0; memset(x->raw, 0, p->v.tab[t].n); memset(x->why, 0, p->v.tab[t].n * sizeof *x->why); } }
static int wu_part(const WuAsk *q, WJBuf *out) {
    WuData o; char *path = NULL, *to = NULL, *how = wu_text(q, "how"), *file = NULL, *there = NULL; const int dry = wu_yes(q, "dry"); WuPart p; memset(&p, 0, sizeof p); p.q = q; Dv *v = &p.v; const int64_t list = ov_get(&q->d, q->x, "objects"); memset(&o, 0, sizeof o); uint64_t lines = 0, of = 0; DvRun r; uint32_t tables = 0;
    int rc = !how || (strcmp(how, "sums") && strcmp(how, "rows")) ? vu_fail(WU_ERR(q), VU_E_ARG, "how is sums or rows") : list < 0 || q->d.node[list].t != WJ_ARR || !q->d.node[list].n ? vu_fail(WU_ERR(q), VU_E_ARG, "which pages?") : wu_own(q, RG_SELECT, WU_THERE, &path); p.sums = how && *how == 's';
    if (!rc && !dry && !(rc = wu_target(q, &to)) && !strcmp(path, to)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "that is the same file");
    if (!rc && !(rc = wu_data_at(q, path, 0, &o)) && !(rc = wu_table_in(q, &o, NULL, NULL))) { v->d = o.d; file = dv_path(path); if (!(rc = dv_read(file, 1, &v->f, WU_ERR(q)))) rc = dv_tabs(v, WU_ERR(q)); }
    if (!rc) {
        char e[300]; v->all = !rg_need(o.d, o.d->use, NULL, RG_SELECT, e, sizeof e); vt_code = 0;
        p.t = (WpTab *)dv_get(v, (v->ntab + 1ull) * sizeof *p.t); p.o = (WpObj *)dv_get(v, (v->f.n + 1ull) * sizeof *p.o); for (uint32_t t = 0; t < v->ntab; t++) { p.t[t].raw = (uint8_t *)dv_get(v, v->tab[t].n + 1ull); p.t[t].why = (const char **)dv_get(v, (v->tab[t].n + 1ull) * sizeof *p.t[t].why); of += (uint64_t)vj_int(&o.j, wu_listed(&o, v->tab[t].name), "rows", 0); }
        const uint32_t n = (uint32_t)q->d.node[list].n; const DvObj **want = (const DvObj **)dv_get(v, (n + 1ull) * sizeof *want); uint8_t **keep = (uint8_t **)dv_get(v, (n + 1ull) * sizeof *keep); uint64_t at = (uint64_t)list + 1;
        for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&q->d, at)) { const DvObj *x = q->d.node[at].t == WJ_INT && q->d.node[at].v.i > 0 ? dv_no(&v->f, (uint64_t)q->d.node[at].v.i) : NULL; if (!x || (x->kind != DV_PAGE && x->kind != DV_SHEET) || x->form != 1) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "a page is not there any more"); else if (!dv_seen(v, x, NULL)) rc = vu_fail(WU_ERR(q), VU_E_PERM, "you may not read all of it"); want[k] = x; }
        for (int turn = p.sums ? 0 : 2; turn < 3 && !rc; turn++) {    /* twice what can stay: which tables keep their rows is only known afterwards. Then what that needs */
            WpOut *left = p.out; const uint32_t nleft = p.nout; wpt_clear(&p); if (turn == 2) { p.out = left; p.nout = nleft; }
            for (uint32_t k = 0; k < n; k++) {
                if (want[k]->kind == DV_PAGE) { wpt_page(&p, want[k], &keep[k], turn < 2); continue; }
                if (turn == 2 && p.sums && !keep[k]) continue;
                p.no = NULL; const int no = wpt_object(&p, want[k]); if (turn == 1) keep[k] = no ? NULL : (uint8_t *)dv_get(v, 1);
                if (no && turn == 1) { if (!(p.nout % 64)) { WpOut *x = (WpOut *)dv_get(v, (p.nout + 64ull) * sizeof *x); if (p.nout) memcpy(x, p.out, p.nout * sizeof *x); p.out = x; } p.out[p.nout++] = (WpOut){want[k]->no, wpt_title(&p, want[k]), p.no}; } p.no = NULL;
            }
        }
        if (!rc) wpt_links(&p, &r);
        for (uint32_t t = 0; t < v->ntab && !rc; t++) {               /* how many lines */
            WpTab *x = &p.t[t]; if (!x->used) continue;
            int any = 0; for (uint32_t c = 0; c < v->tab[t].n; c++) any |= x->raw[c]; for (uint32_t a = 0; a < p.na; a++) x->sums |= p.a[a].tab == t;
            if (!v->all && !dv_may(v, v->tab[t].name, RG_SELECT)) rc = vu_fail(WU_ERR(q), VU_E_PERM, "you may not read the table '%s'", v->tab[t].name);
            else if (!any && !x->sums) { x->raw[0] = 1; x->why[0] = "so that its rows can be counted"; }      /* a table has at least one column */
            if (!rc && x->sums) {
                char *sql = wpt_groups(&p, &o, t, &rc); WuSql s; VdbResult *z = NULL; memset(&s, 0, sizeof s); vu_s(&s.s, "SELECT count(*) FROM ("); if (sql) vu_s(&s.s, sql); vu_s(&s.s, ") AS a"); if (!rc) { rc = wu_sql_ask(q, &o, &s, &z); if (!rc) x->lines = wu_count(z, 0); vdb_result_free(z); } else wu_sql_end(&s); free(sql);
            } else x->lines = (uint64_t)vj_int(&o.j, wu_listed(&o, v->tab[t].name), "rows", 0);
            lines += x->lines; tables++;
        }
        if (!rc && !tables && !dry) rc = vu_fail(WU_ERR(q), VU_E_ARG, "nothing of these pages can go into the new file");
    }
    if (!rc) {
        int some = 0; vu_s(out, "{\"columns\":[");
        for (uint32_t t = 0; t < v->ntab; t++) for (uint32_t c = 0; c < v->tab[t].n; c++) {
            const WpTab *x = &p.t[t]; const char *sum = NULL; for (uint32_t a = 0; a < p.na && !sum; a++) if (p.a[a].tab == t && p.a[a].col[c]) sum = p.a[a].why;
            if (!v->all && !dv_may(v, v->tab[t].name, RG_SELECT)) continue;
            vu_s(out, some++ ? ",{" : "{"); wu_q(out, "table", v->tab[t].name); wu_q(out, "name", v->tab[t].col[c]); wu_q(out, "goes", x->raw[c] ? "yes" : sum ? "sums" : "no"); wu_q(out, "why", x->raw[c] ? x->why[c] ? x->why[c] : "" : sum ? sum : x->used ? "nobody needs it" : "no page needs this table"); vu_s(out, "}");
        }
        vu_s(out, "]"); wu_n(out, "rows", lines); wu_n(out, "of", of); vu_s(out, ",\"left_out\":["); for (uint32_t k = 0; k < p.nout; k++) { vu_s(out, k ? ",{" : "{"); wu_n(out, "page", p.out[k].page); wu_q(out, "block", p.out[k].block); wu_q(out, "why", p.out[k].why ? p.out[k].why : ""); vu_s(out, "}"); } vu_s(out, "]}");
    }
    if (!rc && !dry) {
        WuLand l; const int over = vu_exists(to) != 0; rc = wu_land_open(q, to, tables, 1, &l);
        for (uint32_t t = 0; t < v->ntab && !rc; t++) {
            WpTab *x = &p.t[t]; if (!x->used) continue;
            WuFrom f; memset(&f, 0, sizeof f); VNames cols; memset(&cols, 0, sizeof cols); for (uint32_t c = 0; c < v->tab[t].n; c++) if (x->raw[c]) vn_add(&cols, v->tab[t].col[c]);
            char *sql = x->sums ? wpt_groups(&p, &o, t, &rc) : NULL; wu_land_table(&l, v->tab[t].name); if (!rc && !(rc = sql ? wu_from_sql(q, &o, sql, &f) : wu_from(q, &o, v->tab[t].name, &cols, &f))) rc = wu_pour(q, &f, &l); if (f.o) wu_from_end(&f); vnames_free(&cols); free(sql);
        }
        rc = wu_land_end(&l, rc);
        if (!rc) {                                                    /* its pages, with the numbers that they have here */
            DvFile f; memset(&f, 0, sizeof f); f.next = v->f.next; hdr_of_path(to, &f.of); f.o = (DvObj *)dv_get(v, (v->f.n + r.nl + 1ull) * sizeof *f.o); there = dv_path(to); W5Lock lock = {-1, -1};
            for (uint32_t k = 0; k < v->f.n; k++) {
                const DvObj *x = &v->f.o[k]; const char *text = NULL; const int t = x->kind == DV_TABLE ? wpt_tab(&p, x->name) : -1; if (x->form != 1 || !dv_seen(v, x, NULL)) continue;
                if (x->kind == DV_TABLE) text = t >= 0 && p.t[t].used ? wpt_table(&p, x, t) : NULL; else if (x->kind == DV_INPUT) text = x->text; else if (x->kind == DV_DATASET) text = wpt_dataset(&p, x);
                else if (x->kind == DV_PAGE || x->kind == DV_SUMMARY || x->kind == DV_SHEET) text = p.o[k].goes ? p.sums ? p.o[k].summed : p.o[k].raw : NULL;
                if (!text) continue;
                DvObj *y = &f.o[f.n++]; *y = *x; y->tab = VR_NONE; y->text = dv_dup(v, text, strlen(text)); y->ntext = (uint32_t)strlen(text);
            }
            uint32_t no = 0; for (uint32_t k = 0; k < r.nl; k++) {    /* a new file has no links of a database: they become links of the pages */
                const DrLink *l1 = &r.l[k]; const int a = wpt_tab(&p, l1->t0), b = wpt_tab(&p, l1->t1), c = wpt_col(&p, a, l1->c0), d = wpt_col(&p, b, l1->c1); if (a < 0 || b < 0 || c < 0 || d < 0 || !p.t[a].used || !p.t[b].used || !p.t[a].raw[c] || !p.t[b].raw[d]) continue;
                WJBuf w = {0}, name = {0}; vu_s(&w, "{\"from\":["); vu_q(&w, l1->t0); vu_s(&w, ","); vu_q(&w, l1->c0); vu_s(&w, "],\"to\":["); vu_q(&w, l1->t1); vu_s(&w, ","); vu_q(&w, l1->c1); vu_s(&w, "]}"); vu_f(&name, "link %u", ++no);
                DvObj *y = &f.o[f.n++]; memset(y, 0, sizeof *y); y->kind = DV_LINK; y->form = 1; y->tab = VR_NONE; y->no = (uint32_t)f.next++; y->ntext = (uint32_t)w.n; y->text = dv_keep(v, &w); y->nname = (uint32_t)name.n; y->name = dv_keep(v, &name);
            }
            if (lock_name(there, &lock, WU_ERR(q))) rc = vu_classify(0, q->err); else rc = dv_save(there, &f, WU_ERR(q));
            w5box_unlock(&lock); if (rc && !over) (void)v9_unlink(to);
        }
    }
    dv_free(&v->f); dv_end(v); wu_data_end(&o); free(path); free(to); free(how); free(file); free(there); return rc;
}

/* ---- pages of another file */
typedef struct { const char *table, *col, *found, *how; int at; } WpNeed;      /* col NULL: the table itself. at: the table that is here, -1 */
typedef struct { WuPart p; Dv said; WpNeed *n; uint32_t nn; const DvObj *o; int bad; uint32_t blocks, fit, deep; } WpFar;      /* said: the tables as the pages describe them */
static const WpNeed *wf_need(WpFar *f, const char *table, const char *col) {
    Dv *v = &f->p.v; if (!table) return NULL;
    for (uint32_t k = 0; k < f->nn; k++) if (!strcmp(f->n[k].table, table) && (col ? f->n[k].col && !strcmp(f->n[k].col, col) : !f->n[k].col)) return &f->n[k];
    const DvTab *d = dv_tab(&f->said, table); WpNeed n; memset(&n, 0, sizeof n); n.at = -1; n.found = n.how = "";
    if (!col) {
        for (uint32_t k = 0; k < v->ntab && n.at < 0; k++) if (!strcmp(v->tab[k].name, table)) { n.at = (int)k; n.how = "same"; }
        int one = -1, many = 0; for (uint32_t k = 0; n.at < 0 && d && d->n && k < v->ntab; k++) { int all = !dv_tab(&f->said, v->tab[k].name); for (uint32_t c = 0; c < d->n && all; c++) { const int x = dv_col(&v->tab[k], d->col[c]); all = x >= 0 && !strcmp(v->tab[k].type[x], d->type[c]); } if (all) { one = (int)k; many++; } }
        if (many != 1 && n.at < 0 && v->ntab == 1 && f->said.ntab == 1) { one = 0; many = 1; }
        if (n.at < 0 && many == 1) { n.at = one; n.how = "place"; }
        if (n.at >= 0) n.found = v->tab[n.at].name;
    } else {
        const WpNeed *t = wf_need(f, table, NULL); n.at = t->at; const DvTab *x = n.at < 0 ? NULL : &v->tab[n.at]; const int was = d ? dv_col(d, col) : -1, now = x ? dv_col(x, col) : -1;
        if (now >= 0) { n.found = x->col[now]; n.how = was < 0 || !strcmp(d->type[was], x->type[now]) ? "same" : "name"; }
        else if (x && was >= 0 && (uint32_t)was < x->n && !strcmp(d->type[was], x->type[was]) && dv_col(d, x->col[was]) < 0) { n.found = x->col[was]; n.how = "place"; }
    }
    n.table = dv_dup(v, table, strlen(table)); n.col = col ? dv_dup(v, col, strlen(col)) : NULL;
    if (!(f->nn % 64)) { WpNeed *a = (WpNeed *)dv_get(v, (f->nn + 64ull) * sizeof *a); if (f->nn) memcpy(a, f->n, f->nn * sizeof *a); f->n = a; }
    f->n[f->nn] = n; return &f->n[f->nn++];
}
static void wf_say(WpFar *f, const char *table, const char *col) { const WpNeed *n = wf_need(f, table, col); if (n && !*n->found) f->bad = 1; }
static void wf_may(WpFar *f, const char *table, const char *col) {    /* a name behind steps: a column of the table, or something that a step has made */
    const DvTab *d = dv_tab(&f->said, table); if (d ? dv_col(d, col) >= 0 : wpt_col(&f->p, wpt_tab(&f->p, table), col) >= 0) wf_say(f, table, col);
}
static void wf_go(WpFar *f, const DvObj *o);
static void wf_see(DvWalk *w, int what, int64_t x) {
    WpFar *f = (WpFar *)w->ctx; Dv *v = w->v; const int mine = f->deep == 1 && !strncmp(w->where, "block", 5);
    if (what == DW_BLOCK) { if (mine) f->bad = 0; return; }
    if (what == DW_END) { if (mine) { f->blocks++; f->fit += !f->bad; f->bad = 0; } return; }
    if (what == DW_TABLE) { wf_say(f, x < 0 ? w->o->name : dw_str(w, x), NULL); return; }
    if (what == DW_SUMMARY || what == DW_SHEET) { const DvObj *o = dv_no(&v->f, (uint64_t)w->j->node[x].v.i); if (o) wf_go(f, o); else f->bad = 1; return; }
    if (x < 0 || what <= DW_SUMVALUE || what == DW_ODD || what == DW_CHOICE || what == DW_SETKEY || what == DW_PARAM || what == DW_COLOUR) return;
    char *s = dw_str(w, x), why[300]; if (!s) return;
    if (what == DW_COL || what == DW_KEYCOL) wf_say(f, w->table, s);
    else if (what == DW_SCOL || what == DW_SKEY || what == DW_SSORT) { if (w->over) wf_may(f, w->over, what == DW_SSORT && *s == '-' ? s + 1 : s); }
    else if (what == DW_SAME) { if (w->over) wf_may(f, w->over, s); wf_say(f, w->table, s); }
    else {
        DvToks q; if (what == DW_WORDS) dv_braces(v, s, &q); else (void)dv_tokens(v, s, &q, why, sizeof why);
        const char *home = what == DW_FORMULA ? w->table : w->over;
        for (uint32_t k = 0; k < q.n; k++) {
            const DvObj *o = q.t[k].what == DT_NAME ? dw_value(w, what, q.t[k].name) : NULL; if (o) { if (o->kind == DV_SUMMARY) wf_go(f, o); continue; }
            if (q.t[k].tab) { if (*q.t[k].name != '#') wf_say(f, q.t[k].tab, q.t[k].name); } else if (what == DW_FORMULA && q.t[k].what == DT_COL) wf_say(f, home, q.t[k].name); else if (home) wf_may(f, home, q.t[k].name);
        }
    }
}
static void wf_go(WpFar *f, const DvObj *o) {
    if (f->deep > 12) return;                                       /* in a circle */
    WJDoc j; wj_init(&j); DvWalk w; memset(&w, 0, sizeof w); w.v = &f->p.v; w.see = wf_see; w.ctx = f; f->deep++; if (wj_parse(&j, (const uint8_t *)o->text, o->ntext) >= 0) dw_go(&w, o, &j); f->deep--; wj_free(&j);
}
static int wu_far_open(const WuAsk *q, int change, WuData *o, WpFar *f) {
    memset(f, 0, sizeof *f); Dv *v = &f->p.v; int rc = wu_data(q, change, o); if (rc) return rc;
    if (!(rc = wu_table_in(q, o, NULL, NULL))) { v->d = o->d; char *p = dv_path(o->path); if (!(rc = dv_read(p, 1, &v->f, WU_ERR(q)))) rc = dv_tabs(v, WU_ERR(q)); free(p); }
    f->said.tab = (DvTab *)dv_get(v, (v->f.n + 1ull) * sizeof *f->said.tab); v->all = 1;      /* who may not see a table: whose names are asked below */
    for (uint32_t k = 0; k < v->f.n && !rc; k++) {
        const DvObj *x = &v->f.o[k]; if (x->kind != DV_TABLE || x->form != 1) continue;
        WJDoc j; wj_init(&j); const int64_t a = wj_parse(&j, (const uint8_t *)x->text, x->ntext), l = a < 0 ? -1 : vu_get(&j, a, "columns"); DvTab *t = &f->said.tab[f->said.ntab++]; t->name = x->name; const uint32_t n = l < 0 || j.node[l].t != WJ_ARR ? 0 : j.node[l].n; t->col = (const char **)dv_get(v, (n + 1ull) * sizeof *t->col); t->type = (const char **)dv_get(v, (n + 1ull) * sizeof *t->type);
        uint64_t at = (uint64_t)l + 1; for (uint32_t c = 0; c < n; c++, at = wj_next(&j, at)) if (j.node[at].t == WJ_ARR && j.node[at].n == 2) { char *s = dv_str(v, &j, (int64_t)at + 1), *ty = dv_str(v, &j, (int64_t)wj_next(&j, at + 1)); if (s && ty) { t->col[t->n] = s; t->type[t->n++] = ty; } }
        wj_free(&j);
    }
    return rc;
}
static void wu_far_end(WuData *o, WpFar *f) { dv_free(&f->p.v.f); dv_end(&f->p.v); wu_data_end(o); }
static int wu_strangers(const WuAsk *q, WJBuf *out) {
    WuData o; WpFar *f = (WpFar *)edit_xcalloc(sizeof *f); int rc = wu_far_open(q, 0, &o, f); Dv *v = &f->p.v; char e[300]; const int all = !rc && !rg_need(o.d, o.d->use, NULL, RG_SELECT, e, sizeof e); vt_code = 0;
    if (!rc) {
        WJBuf s = {NULL, 0, 0}; int some = 0;
        for (uint32_t k = 0; k < v->f.n; k++) {
            const DvObj *x = &v->f.o[k]; if (x->form != 1) continue;
            f->blocks = f->fit = f->deep = 0; f->bad = 0; wf_go(f, x); if (x->kind != DV_PAGE && x->kind != DV_SHEET) continue;
            const int sheet = x->kind == DV_SHEET; vu_s(&s, some++ ? ",{" : "{"); wu_q(&s, "name", wpt_title(&f->p, x)); wu_n(&s, "blocks", sheet ? 1 : f->blocks); wu_n(&s, "fit", sheet ? !f->bad : f->fit); vu_s(&s, "}");
        }
        vu_s(out, "{\"needs\":["); some = 0;
        for (int turn = 0; turn < 2; turn++) for (uint32_t k = 0; k < f->nn; k++) {      /* the tables first */
            const WpNeed *n = &f->n[k]; if ((n->col != NULL) != (turn == 1)) continue;
            int see = all; if (!see) { v->all = 0; see = n->at < 0 || dv_may(v, v->tab[n->at].name, RG_SELECT); v->all = 1; } if (!see) continue;
            vu_s(out, some++ ? ",{" : "{"); wu_q(out, "table", n->table); if (n->col) wu_q(out, "column", n->col); wu_q(out, "found", n->found); wu_q(out, "how", n->how); vu_s(out, ",\"offers\":["); int more = 0;
            if (!n->col) for (uint32_t t = 0; t < v->ntab; t++) { if (!all) { v->all = 0; const int may = dv_may(v, v->tab[t].name, RG_SELECT); v->all = 1; if (!may) continue; } if (more++) vu_s(out, ","); vu_q(out, v->tab[t].name); }
            else if (n->at >= 0) for (uint32_t c = 0; c < v->tab[n->at].n; c++) { if (more++) vu_s(out, ","); vu_q(out, v->tab[n->at].col[c]); }
            vu_s(out, "]}");
        }
        vu_s(out, "],\"objects\":["); wjb_put(out, s.p, s.n); vu_s(out, "]}"); free(s.p);
    }
    wu_far_end(&o, f); free(f); return rc;
}
static int wu_say_pages(const WuAsk *q, const WuData *o, int64_t *rev, WJBuf *ask) {      /* one change of the pages, which belong to this file from now on */
    WJBuf r = {NULL, 0, 0}; WJDoc d; wj_init(&d); wu_i(ask, "revision", *rev); vu_s(ask, ",\"belongs\":true}"); wjb_put(ask, "", 1); int rc = vcol_dataset_at(o->d, 0, (const char *)ask->p, &r, WU_ERR(q)); const int64_t x = rc ? -1 : wj_parse(&d, r.p, r.n);
    if (!rc && x >= 0) *rev = vj_int(&d, x, "revision", *rev);
    wj_free(&d); free(r.p); free(ask->p); memset(ask, 0, sizeof *ask); return rc;
}
static int wu_adopt(const WuAsk *q, WJBuf *out) {
    WuData o; const int64_t l = ov_get(&q->d, q->x, "answers"); if (l >= 0 && q->d.node[l].t != WJ_ARR) return vu_fail(WU_ERR(q), VU_E_ARG, "answers is a list");
    WpFar *f = (WpFar *)edit_xcalloc(sizeof *f); int rc = wu_far_open(q, 1, &o, f); Dv *v = &f->p.v; const uint32_t n = l < 0 ? 0 : q->d.node[l].n; struct { char *t, *c, *to; } *a = edit_xcalloc((n + 1ull) * sizeof *a); int64_t rev = rc ? 0 : (int64_t)v->f.rev; uint64_t at = (uint64_t)l + 1;
    if (!rc && !v->f.have) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there are no pages");
    for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&q->d, at)) { const int64_t x = (int64_t)at; a[k].t = vj_dup(&q->d, ov_get(&q->d, x, "table")); a[k].c = vj_dup(&q->d, ov_get(&q->d, x, "column")); a[k].to = vj_dup(&q->d, ov_get(&q->d, x, "to")); if (!a[k].t || !a[k].to) rc = vu_fail(WU_ERR(q), VU_E_ARG, "an answer has a table and what it is called here"); }
    for (int turn = 0; turn < 3 && !rc; turn++) for (uint32_t k = 0; k < n && !rc; k++) {      /* first whether all of it can be done, then the tables, then the columns */
        if (!*a[k].to || !strcmp(a[k].to, a[k].c ? a[k].c : a[k].t)) continue;
        const char *t = a[k].t; for (uint32_t z = 0; a[k].c && z < n; z++) if (!a[z].c && !strcmp(a[z].t, a[k].t) && *a[z].to) t = a[z].to;
        if (!turn) {
            const DvTab *x = dv_tab(v, a[k].c ? t : a[k].to); if (!x || (a[k].c && dv_col(x, a[k].to) < 0)) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no '%s' here", a[k].to); else if (a[k].c ? dv_col(x, a[k].c) >= 0 : dv_tab(v, a[k].t) != NULL) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "'%s' is here under its own name: the pages would mean both", a[k].c ? a[k].c : a[k].t);
            for (uint32_t z = 0; z < k && !rc; z++) if (!strcmp(a[z].to, a[k].to) && !a[z].c == !a[k].c && (!a[k].c || !strcmp(a[z].t, a[k].t))) rc = vu_fail(WU_ERR(q), VU_E_ARG, "'%s' cannot stand for two things", a[k].to);
        } else if ((turn == 2) == (a[k].c != NULL)) { WJBuf w = {NULL, 0, 0}; vu_s(&w, "{\"do\":\"rename\""); wu_q(&w, "table", t); if (a[k].c) wu_q(&w, "column", a[k].c); wu_q(&w, "to", a[k].to); rc = wu_say_pages(q, &o, &rev, &w); }
    }
    if (!rc) { WJBuf w = {NULL, 0, 0}; vu_s(&w, "{\"do\":\"save\",\"objects\":[]"); rc = wu_say_pages(q, &o, &rev, &w); }
    if (!rc) { vu_s(out, "{"); wu_i(out, "revision", rev); vu_s(out, "}"); }
    for (uint32_t k = 0; k < n; k++) { free(a[k].t); free(a[k].c); free(a[k].to); }
    free(a); wu_far_end(&o, f); free(f); return rc;
}
static int wu_disown(const WuAsk *q, WJBuf *out) {                    /* the pages are set aside: a copy beside the data, and none for it any more */
    char *path = NULL; int rc = wu_own(q, RG_ALL, WU_THERE, &path); if (rc) { free(path); return rc; }
    char *file = dv_path(path), *old = vu_join(file, ".old"); WJBuf b = {NULL, 0, 0}, w = {NULL, 0, 0}, r = {NULL, 0, 0}; V9Stat st;
    if (v9_stat(file, &st)) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there are no pages");
    for (int k = 2; !rc && vu_exists(old); k++) { char end[24]; snprintf(end, sizeof end, ".old%d", k); free(old); old = vu_join(file, end); if (k > 999) rc = vu_fail(WU_ERR(q), VU_E_EXISTS, "too many old ones lie there"); }
    if (!rc && !(rc = wu_load(q, file, DV_ROOM, &b))) rc = wu_store(q, old, b.p, b.n);
    if (!rc) { vu_s(&w, "{\"do\":\"drop\""); wu_q(&w, "name", v9_base(file)); vu_s(&w, "}"); if (vcol_config(path, (const char *)w.p, w.n, &r, WU_ERR(q))) { *q->err = 0; vt_code = 0; rc = v9_unlink(file) ? vu_fail(WU_ERR(q), VU_E_IO, "the pages cannot be taken away") : VU_OK; } }      /* it may lie beside the data, too */
    if (!rc) { vu_s(out, "{"); wu_q(out, "name", v9_base(old)); vu_s(out, "}"); }
    free(b.p); free(w.p); free(r.p); free(file); free(old); free(path); return rc;
}
static int wu_doubts(WuAsk *q, WJBuf *out) {
    return wu_is(q, "check_table") ? wu_check(q, out) : wu_is(q, "mend") ? wu_mend_it(q, out) : wu_is(q, "foreign") ? wu_strangers(q, out) : wu_is(q, "adopt") ? wu_adopt(q, out) : wu_is(q, "disown") ? wu_disown(q, out) : wu_is(q, "part") ? wu_part(q, out) : wu_unknown(q);
}
