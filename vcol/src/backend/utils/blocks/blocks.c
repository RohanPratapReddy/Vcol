/* blocks.c: steps, conditions, charts and the catalogue. See blocks.h. The steps are put together as one SQL query: names and texts of the user stand in it only in quotes. Part of vcol.c, which includes it before
 * workers/workport.c */
#include "blocks.h"
#include "../../db/db.h"
#include "names.c"
#include "formula.c"

static void wp_cell(WJBuf *b, const VdbCell *c);
/* a cell of the answer: decimals as plain numbers, without the zeros at the end */
static void bl_cell(WJBuf *b, const VdbCell *c) {
    if (!c || c->type != VDB_T_DECIMAL || !c->n) { if (c) wp_cell(b, c); else vu_s(b, "null"); return; }
    const char *p = (const char *)c->p; uint64_t n = c->n; if (memchr(p, '.', (size_t)n)) { while (p[n - 1] == '0') n--; if (p[n - 1] == '.') n--; } wjb_put(b, p, n);
}

/* ================================================================ options */

static int64_t bo_get(const Bl *b, int64_t o, const char *k) { return o < 0 ? -1 : vu_get(b->o, o, k); }
static int bo_is(const Bl *b, int64_t v, int t) { return v >= 0 && b->o->node[v].t == t; }
static char *bo_text(Bl *b, int64_t v) {                            /* NULL: it is no text */
    if (!bo_is(b, v, WJ_STR)) return NULL;
    const uint8_t *p = b->o->text + b->o->node[v].v.s.a; const uint64_t n = b->o->node[v].v.s.b; if (n && memchr(p, 0, (size_t)n)) bl_no(b, "a text with a zero in it");
    return bl_dup(b, p, n);
}
static char *bo_str(Bl *b, int64_t o, const char *k) { return bo_text(b, bo_get(b, o, k)); }
static int bo_flag(const Bl *b, int64_t o, const char *k, int def) { const int64_t v = bo_get(b, o, k); return v < 0 || b->o->node[v].t == WJ_NULL ? def : b->o->node[v].t != WJ_FALSE; }
static int bo_num(const Bl *b, int64_t v, double *x) { if (bo_is(b, v, WJ_INT)) { *x = (double)b->o->node[v].v.i; return 1; } if (bo_is(b, v, WJ_FLOAT)) { *x = b->o->node[v].v.f; return 1; } return 0; }
static uint64_t bo_count(const Bl *b, int64_t o, const char *k, uint64_t def) { double x; return bo_num(b, bo_get(b, o, k), &x) && x >= 0 && x < 1e15 ? (uint64_t)x : def; }
static uint32_t bo_len(const Bl *b, int64_t v) { return v < 0 || b->o->node[v].t == WJ_NULL ? 0 : b->o->node[v].t == WJ_ARR ? b->o->node[v].n : 1; }      /* one value stands for a list of it */
static int64_t bo_at(const Bl *b, int64_t v, uint32_t k) { if (b->o->node[v].t != WJ_ARR) return v; uint64_t q = (uint64_t)v + 1; while (k--) q = wj_next(b->o, q); return (int64_t)q; }
/* {"name": ..} may stand as a text alone */
static char *bo_name(Bl *b, int64_t v, const char *k) { return bo_is(b, v, WJ_STR) ? bo_text(b, v) : bo_str(b, v, k); }
static const char *bl_cls(char c) { return c == 'n' ? "number" : c == 't' ? "text" : c == 'b' ? "logical" : c == 'd' ? "date" : c == 'm' ? "datetime" : c == 'x' ? "object" : c == 'a' ? "list" : c == 'f' ? "function" : "any"; }

/* ================================================================ parameters */

/* a value of the options as a formula has it. NULL: it can be none */
static const char *bo_formula(Bl *b, int64_t v, int deep) {
    WJBuf w = {0}; const WJNode *n = &b->o->node[v];
    if (n->t == WJ_STR) { const char *t = bo_text(b, v); vu_s(&w, "\""); for (; t && *t; t++) { if (*t == '"') vu_s(&w, "\""); wjb_put(&w, t, 1); } vu_s(&w, "\""); }
    else if (n->t == WJ_NULL) vu_s(&w, "\"\"");
    else if (n->t == WJ_TRUE || n->t == WJ_FALSE) vu_s(&w, n->t == WJ_TRUE ? "TRUE" : "FALSE");
    else if (n->t == WJ_INT || n->t == WJ_FLOAT) wj_dump(b->o, (uint64_t)v, 0, &w);
    else if (n->t == WJ_ARR && !deep) { vu_s(&w, "{"); for (uint32_t k = 0; k < n->n; k++) { const char *t = bo_formula(b, bo_at(b, v, k), 1); if (!t) { free(w.p); return NULL; } if (k) vu_s(&w, ","); vu_s(&w, t); } vu_s(&w, "}"); }
    else return NULL;
    return bl_keep(b, &w);
}
/* the options with {"parameter": "name"} replaced by its value. in: the place of names, where such an object means itself */
static void bo_fill(Bl *b, int64_t v, int in, WJBuf *w) {
    const WJDoc *o = b->o; const WJNode *n = &o->node[v];
    if (n->t == WJ_ARR) { vu_s(w, "["); for (uint32_t k = 0; k < n->n; k++) { if (k) vu_s(w, ","); bo_fill(b, bo_at(b, v, k), 0, w); } vu_s(w, "]"); return; }
    if (n->t != WJ_OBJ) { wj_dump(o, (uint64_t)v, 0, w); return; }
    if (!in && n->n == 2) { const int64_t q = bo_get(b, v, "parameter"); if (q >= 0) { const char *name = bo_text(b, q); const struct BlPar *p = name ? bl_par(b, name) : NULL; if (p) wj_dump(o, (uint64_t)p->v, 0, w); else { bl_no(b, "there is no parameter '%.60s'", name ? name : "?"); vu_s(w, "null"); } return; } }
    uint64_t *key, *val; const uint32_t m = wj_items(o, (uint64_t)v, &key, &val); vu_s(w, "{");
    for (uint32_t k = 0; k < m; k++) {
        const uint8_t *t = o->text + o->node[key[k]].v.s.a; const uint64_t z = o->node[key[k]].v.s.b; if (k) vu_s(w, ","); wj_quote(t, z, 0, w); vu_s(w, ":");
        if (!v && z == 10 && !memcmp(t, "parameters", 10)) wj_dump(o, val[k], 0, w); else bo_fill(b, (int64_t)val[k], z == 5 && !memcmp(t, "names", 5), w);
    }
    vu_s(w, "}"); free(key); free(val);
}
/* "parameters": {"rate": 0.05, "years": {"value": 3, "min": 1, "max": 9}}. A formula names them, and {"parameter": "rate"} stands in the place of any value. more: a document for the filled options */
static void bl_params(Bl *b, WJDoc *more) {
    int64_t l = bo_get(b, 0, "parameters"); uint32_t m = 0; uint64_t *key = NULL, *val = NULL; if (l < 0 || b->o->node[l].t == WJ_NULL) { if (!b->set || !b->set->n) return; l = -1; }
    if (l >= 0) { if (!bo_is(b, l, WJ_OBJ)) { bl_no(b, "'parameters' is an object: {\"name\": value}"); return; } m = wj_items(b->o, (uint64_t)l, &key, &val); }
    if (m > 1000) { free(key); free(val); bl_no(b, "at most 1000 parameters"); return; }
    b->par = (struct BlPar *)bl_get(b, (m + 1ull) * sizeof *b->par);
    for (uint32_t k = 0; k < m && !b->bad; k++) {
        const char *name = bo_text(b, (int64_t)key[k]); int64_t v = (int64_t)val[k]; if (!name) break;
        if (!bl_wordy((uint8_t)*name) || (*name >= '0' && *name <= '9') || *name == '.') { bl_no(b, "'%.60s' can be no name of a parameter: letters, digits, _ and ., not a digit first", name); break; }
        for (const char *p = name; *p; p++) if (!bl_wordy((uint8_t)*p)) { bl_no(b, "'%.60s' can be no name of a parameter: letters, digits, _ and ., not a digit first", name); break; }
        if (!strcasecmp(name, "true") || !strcasecmp(name, "false")) bl_no(b, "'%.60s' can be no name of a parameter", name);
        if (bo_is(b, v, WJ_OBJ) && (v = bo_get(b, v, "value")) < 0) { bl_no(b, "the parameter '%.60s' has no value", name); break; }
        if (b->bad) break;
        for (uint32_t z = 0; b->set && z < b->set->n; z++) if (!strcmp(b->set->name[z], name)) v = -1 - (int64_t)z;
        const char *t = v < 0 ? b->set->json[-1 - v] : bo_formula(b, v, 0); if (!t) { bl_no(b, "the parameter '%.60s' is a number, a text, true, false, null or a list of them", name); break; }
        b->par[b->npar].name = name; b->par[b->npar].text = t; b->par[b->npar++].v = v;
    }
    free(key); free(val); if (b->bad) return;
    WJBuf w = {0}; WJDoc all; int extra = 0; for (uint32_t k = 0; k < b->npar; k++) extra |= b->par[k].v < 0;
    if (extra) {                                                     /* values of another run: they become part of the options first, so that every value has its place in them */
        uint64_t *ka, *va; const uint32_t c = wj_items(b->o, 0, &ka, &va); vu_s(&w, "{\"parameters\":{");
        for (uint32_t k = 0; k < b->npar; k++) { if (k) vu_s(&w, ","); vu_q(&w, b->par[k].name); vu_s(&w, ":"); if (b->par[k].v < 0) vu_s(&w, b->par[k].text); else wj_dump(b->o, (uint64_t)b->par[k].v, 0, &w); } vu_s(&w, "}");
        for (uint32_t k = 0; k < c; k++) { const uint8_t *t = b->o->text + b->o->node[ka[k]].v.s.a; const uint64_t z = b->o->node[ka[k]].v.s.b; if (z == 10 && !memcmp(t, "parameters", 10)) continue; vu_s(&w, ","); wj_quote(t, z, 0, &w); vu_s(&w, ":"); wj_dump(b->o, va[k], 0, &w); }
        vu_s(&w, "}"); free(ka); free(va); wj_init(&all); const int64_t r = wj_parse(&all, w.p, w.n);
        if (r) { bl_no(b, "a value of a parameter is wrong"); wj_free(&all); free(w.p); return; }
        wj_free(b->o); *b->o = all; free(w.p); memset(&w, 0, sizeof w); struct BlSet *s = b->set; b->set = NULL; b->npar = 0; bl_params(b, more); b->set = s; return;
    }
    bo_fill(b, 0, 0, &w); if (!b->bad && wj_parse(more, w.p, w.n)) bl_no(b, "the options cannot be filled"); free(w.p); if (!b->bad) b->o = more;
}

/* ================================================================ tables */

static char bl_class(const char *t, const char *unit) {              /* of a type as a schema has it */
    static const char *const num[] = {"i1", "i2", "i4", "i8", "u1", "u2", "u4", "u8", "f2", "f4", "f8", "decimal"}, *const txt[] = {"char", "text", "nominal", "ordinal", "enum"};
    for (size_t k = 0; k < sizeof num / sizeof *num; k++) if (!strcmp(t, num[k])) return 'n';
    for (size_t k = 0; k < sizeof txt / sizeof *txt; k++) if (!strcmp(t, txt[k])) return 't';
    return !strcmp(t, "bool") ? 'b' : !strcmp(t, "datetime") ? strchr("YMWD", *unit) && *unit ? 'd' : 'm' : 'x';
}
static int bl_tables(Bl *b, Vdb *d, const char *want, BlTab *t, const char **real) {      /* the columns of a table; want NULL: the only one there is */
    WJBuf w = {0}; WJDoc j; if (vdb_tables(d, &w, b->err, b->errlen)) { b->bad = 1; free(w.p); return -1; }
    wj_init(&j); const int64_t r = wj_parse(&j, w.p, w.n); int64_t hit = -1; uint32_t many = r >= 0 ? j.node[r].n : 0;
    for (int soft = 0; soft < 2 && hit < 0; soft++) { uint64_t q = (uint64_t)r + 1; for (uint32_t k = 0; k < many; k++, q = wj_next(&j, q)) { const int64_t v = vu_get(&j, (int64_t)q, "name"); if (v < 0) continue; const char *p = (const char *)j.text + j.node[v].v.s.a; const uint64_t n = j.node[v].v.s.b; if (want ? n == strlen(want) && !(soft ? strncasecmp : strncmp)(p, want, (size_t)n) : many == 1) { hit = (int64_t)q; *real = bl_dup(b, p, n); break; } } }
    if (hit >= 0) {
        const int64_t c = vu_get(&j, hit, "columns"); t->n = c < 0 ? 0 : j.node[c].n; t->c = (BlCol *)bl_get(b, (uint64_t)t->n * sizeof *t->c); uint64_t q = (uint64_t)c + 1;
        for (uint32_t k = 0; k < t->n; k++, q = wj_next(&j, q)) { const int64_t v = vu_get(&j, (int64_t)q, "name"), y = vu_get(&j, (int64_t)q, "type"), z = vu_get(&j, (int64_t)q, "unit"); t->c[k].name = bl_dup(b, j.text + j.node[v].v.s.a, j.node[v].v.s.b); const char *ty = y < 0 ? "" : bl_dup(b, j.text + j.node[y].v.s.a, j.node[y].v.s.b), *un = z < 0 ? "" : bl_dup(b, j.text + j.node[z].v.s.a, j.node[z].v.s.b); t->c[k].cls = bl_class(ty, un); t->c[k].plain = 1; }
    }
    wj_free(&j); free(w.p); return hit < 0 ? 1 : 0;
}
/* a table that a formula or a step names: 0 the one that is worked on, -1 there is none */
static int bl_table(Bl *b, const char *name) {
    for (uint32_t k = 0; k < b->ntab; k++) if (!strcasecmp(b->tab[k].name, name)) return (int)k;
    if (b->ntab >= 64) return -1;
    BlTab t; memset(&t, 0, sizeof t); t.name = bl_dup(b, name, strlen(name)); const char *real = NULL; WJBuf w = {0};
    int64_t o = bo_get(b, bo_get(b, 0, "tables"), name); 
    if (o >= 0) {
        const char *path = bo_name(b, o, "path"), *in = bo_is(b, o, WJ_STR) ? NULL : bo_str(b, o, "table"); 
        if (!path && !in) { bl_no(b, "'tables': '%.60s' needs a path or a table", name); return -1; }
        if (!path) { if (bl_tables(b, b->d, in, &t, &real)) { bl_no(b, "there is no table '%.60s'", in); return -1; } bl_f(&w, "%i", real); }
        else {
            if (b->guard & 1) { bl_no(b, "other files may not be named here"); return -1; }
            int have = 0; BlSet *s = b->set; if (s) for (int k = 0; k < s->nlink && !have; k++) if (!strcmp(s->link[k], path)) have = k + 1;
            if (s && !have && s->nlink == 64) { bl_no(b, "at most 64 files"); return -1; }
            char as[24]; snprintf(as, sizeof as, "vcol_file%d", have ? have : s ? s->nlink + 1 : ++b->linked); Vdb *d = NULL; VdbOpt q; memset(&q, 0, sizeof q); q.read_only = 1;
            if (vdb_open(path, &q, &d, b->err, b->errlen) || (!have && vdb_link(b->d, as, path, b->err, b->errlen))) { b->bad = 1; if (d) { char x[200]; (void)vdb_close(d, x, sizeof x); } return -1; }
            if (s && !have) s->link[s->nlink++] = v9_strdup(path);
            const int rc = bl_tables(b, d, in, &t, &real); char x[200]; (void)vdb_close(d, x, sizeof x);
            if (rc) { bl_no(b, in ? "there is no table '%.60s' in that file" : "'%.60s': say which table of that file", in ? in : name); return -1; }
            bl_f(&w, "%s.%i", as, real);
        }
    } else { if (bl_tables(b, b->d, name, &t, &real)) { free(w.p); return -1; } bl_f(&w, "%i", real); }
    t.from = bl_keep(b, &w); BlTab *q = (BlTab *)bl_get(b, (b->ntab + 1ull) * sizeof *q); memcpy(q, b->tab, b->ntab * sizeof *q); q[b->ntab] = t; b->tab = q; return (int)b->ntab++;
}

/* ================================================================ the query so far */

static BlCol *bl_add(Bl *b, const char *name, const char *sql, char cls, int win) {      /* a column more, or another one in its place */
    const int k = bl_col(b->c, b->n, name); BlCol n; memset(&n, 0, sizeof n); n.name = bl_dup(b, name, strlen(name)); n.sql = sql; n.cls = cls; n.win = win;
    if (k >= 0) { b->c[k] = n; return &b->c[k]; }
    BlCol *q = (BlCol *)bl_get(b, (b->n + 1ull) * sizeof *q); memcpy(q, b->c, b->n * sizeof *q); q[b->n] = n; b->c = q; return &b->c[b->n++];
}
static void bl_select(Bl *b, WJBuf *w, int hidden) {                 /* hidden: also those that nobody sees */
    uint32_t any = 0; vu_s(w, "SELECT ");
    for (uint32_t k = 0; k < b->n; k++) if (!b->c[k].hide || hidden) bl_f(w, any++ ? ", %s AS %i" : "%s AS %i", b->c[k].sql, b->c[k].name);
    if (!any) vu_s(w, "1 AS \"nothing\"");
    bl_f(w, " FROM %s AS %s", b->from, b->alias);
    if (b->joins.n) wjb_put(w, b->joins.p, b->joins.n);
    if (b->where.n) { vu_s(w, " WHERE "); wjb_put(w, b->where.p, b->where.n); }
    if (b->order.n) { vu_s(w, " ORDER BY "); wjb_put(w, b->order.p, b->order.n); }
    if (b->limit.n) wjb_put(w, b->limit.p, b->limit.n);
}
static void bl_fresh(Bl *b, const char *from) {                      /* from now on over this: all columns as they are there */
    WJBuf w = {0}; b->from = from; bl_f(&w, "b%u", ++b->nalias); b->alias = bl_keep(b, &w); b->joins.n = b->where.n = b->order.n = b->limit.n = 0; uint32_t m = 0; BlCol *q = (BlCol *)bl_get(b, b->n * sizeof *q);
    for (uint32_t k = 0; k < b->n; k++) { if (b->c[k].hide) continue; q[m] = b->c[k]; bl_f(&w, "%s.%i", b->alias, q[m].name); q[m].sql = bl_keep(b, &w); q[m].plain = 1; q[m].win = 0; m++; }
    b->c = q; b->n = m;
}
static void bl_named(Bl *b, WJBuf *q) { WJBuf w = {0}; bl_f(&w, "c%u", ++b->nwith); const char *name = bl_keep(b, &w); bl_f(&b->with, b->nwith > 1 ? ", %s AS (" : "WITH %s AS (", name); wjb_put(&b->with, q->p, q->n); vu_s(&b->with, ")"); free(q->p); bl_fresh(b, name); }      /* the query q becomes the source of what follows */
static void bl_push(Bl *b) { WJBuf q = {0}; bl_select(b, &q, 0); bl_named(b, &q); }
static int bl_bare(const Bl *b) { if (b->joins.n || b->where.n || b->order.n || b->limit.n) return 0; for (uint32_t k = 0; k < b->n; k++) if (!b->c[k].plain || b->c[k].hide) return 0; return 1; }
static void bl_settle(Bl *b) { if (!bl_bare(b)) bl_push(b); }
/* " FROM .. WHERE .." of what stands there now, without an inner query: the engine then reads by the piece, however many rows there are. more: another condition, NULL: none */
static void bl_from(Bl *b, WJBuf *w, const char *more) {
    bl_f(w, " FROM %s AS %s", b->from, b->alias); if (b->joins.n) wjb_put(w, b->joins.p, b->joins.n);
    if (b->where.n) { vu_s(w, " WHERE ("); wjb_put(w, b->where.p, b->where.n); vu_s(w, ")"); }
    if (more) { vu_s(w, b->where.n ? " AND " : " WHERE "); vu_s(w, more); }
}
static int bl_wins(const Bl *b);
static void bl_loose(Bl *b) { if (b->limit.n || bl_wins(b)) bl_push(b); }      /* what follows may use bl_from and the texts of the columns */
static int bl_wins(const Bl *b) { for (uint32_t k = 0; k < b->n; k++) if (b->c[k].win) return 1; return 0; }
static void bl_and(Bl *b, const char *c) { if (b->limit.n || bl_wins(b)) bl_no(b, "a filter came too late"); if (b->where.n) vu_s(&b->where, " AND "); vu_s(&b->where, c); }
static const BlCol *bl_find_col(Bl *b, const char *name) { if (!name) { bl_no(b, "the name of a column is missing"); return NULL; } const int k = bl_col(b->c, b->n, name); if (k < 0) { bl_no(b, "there is no column '%.60s'", name); return NULL; } return &b->c[k]; }
/* a formula for every row -> its SQL */
static const char *bl_formula(Bl *b, const char *text, char ty, char *cls, int *win) {
    BlNode *n = bl_parse(b, text); if (!n) return NULL;
    BlEnv v; memset(&v, 0, sizeof v);
    if (b->limit.n || bl_takes(b, n, &v)) bl_settle(b); else if (bl_uses(b, n, bl_is_made)) bl_push(b);
    b->win = 0; const char *x = bl_text(b, &v, n, ty, cls); if (!x) return NULL;
    WJBuf w = {0}; bl_f(&w, n->op == BN_COL || n->op == BN_NUM || n->op == BN_TEXT ? "%s" : "try(%s)", x); *win = b->win; return bl_keep(b, &w);
}
static const char *bl_low(Bl *b, const BlCol *c) { WJBuf w = {0}; bl_f(&w, c->cls == 't' ? "xl_lower(%s)" : c->cls == 'v' ? "xl_lower(xl_general(%s))" : c->cls == 'x' ? "(%s)::text" : "%s", c->sql); return bl_keep(b, &w); }

/* ================================================================ conditions */

static char *bl_said(Bl *b, int64_t v) { if (v < 0) return NULL; if (bo_is(b, v, WJ_STR)) return bo_text(b, v); if (b->o->node[v].t == WJ_NULL) return bl_dup(b, "", 0); WJBuf w = {0}; wj_dump(b->o, (uint64_t)v, 0, &w); return bl_keep(b, &w); }      /* a value of the options as a text */
static const struct { const char *name, *op, *what, *text; } bl_tests[] = {
    {"equals", "=", "value", "the same, whatever the capitals"}, {"not_equals", "<>", "value", "something else"}, {"greater", ">", "value", "larger, or later"}, {"at_least", ">=", "value", "larger or equal"}, {"less", "<", "value", "smaller, or earlier"}, {"at_most", "<=", "value", "smaller or equal"},
    {"between", "", "from to", "from one value to another, both included"}, {"not_between", "", "from to", "outside of them"}, {"in", "", "values", "one of a list, as the ticks in a filter; null stands for blanks"}, {"not_in", "", "values", "none of a list"}, {"blank", "", "", "nothing is there"}, {"not_blank", "", "", "something is there"},
    {"contains", "", "value", "the text is in it"}, {"not_contains", "", "value", "the text is not in it"}, {"begins", "", "value", "it begins with this"}, {"not_begins", "", "value", "it does not begin with this"}, {"ends", "", "value", "it ends with this"}, {"not_ends", "", "value", "it does not end with this"}, {"matches", "", "value", "with * for any text and ? for one character"}, {"regex", "", "value", "a pattern"},
    {"top", "", "count percent", "the largest ones: so many, or so many percent with \"percent\": true"}, {"bottom", "", "count percent", "the smallest ones"}, {"above_average", "", "", "above the mean of all rows"}, {"below_average", "", "", "below the mean of all rows"}, {"duplicate", "", "", "values that are there more than once"}, {"single", "", "", "values that are there only once"},
    {"true", "", "", "yes"}, {"false", "", "", "no"}, {"period", "", "value count", "a time seen from today: today yesterday tomorrow this_week last_week next_week, the same with month quarter year; year_to_date; last_days next_days with \"count\"; q1 .. q4, january .. december"}
};
static const char *bl_period(Bl *b, const char *x, const char *t, uint64_t n) {
    static const char *const units[] = {"day", "week", "month", "quarter", "year"}, *const months[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
    WJBuf w = {0}; int k = 9, u = 0; if (!strcmp(t, "today")) k = 0; else if (!strcmp(t, "yesterday")) k = -1; else if (!strcmp(t, "tomorrow")) k = 1;
    else if (!strncmp(t, "this_", 5) || !strncmp(t, "last_", 5) || !strncmp(t, "next_", 5)) for (int i = 1; i < 5; i++) if (!strcmp(t + 5, units[i])) { u = i; k = *t == 't' ? 0 : *t == 'l' ? -1 : 1; }
    if (k < 9) { const char *by = u == 0 ? "1 day" : u == 1 ? "7 day" : u == 2 ? "1 month" : u == 3 ? "3 month" : "1 year"; char at[16], to[16]; snprintf(at, sizeof at, "%d", k); snprintf(to, sizeof to, "%d", k + 1); bl_f(&w, "(%s >= date_trunc(%q, current_date) + (%s) * interval %q AND %s < date_trunc(%q, current_date) + (%s) * interval %q)", x, units[u], at, by, x, units[u], to, by); return bl_keep(b, &w); }
    if (!strcmp(t, "year_to_date")) { bl_f(&w, "(%s >= date_trunc('year', current_date) AND %s < current_date + 1)", x, x); return bl_keep(b, &w); }
    if (!strcmp(t, "last_days") || !strcmp(t, "next_days")) { if (n > 1000000) n = 1000000; const uint32_t m = (uint32_t)n; if (*t == 'l') bl_f(&w, "(%s >= current_date - %u AND %s < current_date + 1)", x, m ? m - 1 : 0, x); else bl_f(&w, "(%s >= current_date + 1 AND %s < current_date + %u)", x, x, m + 1); return bl_keep(b, &w); }
    if (t[0] == 'q' && t[1] >= '1' && t[1] <= '4' && !t[2]) { bl_f(&w, "quarter(%s) = %u", x, (unsigned)(t[1] - '0')); return bl_keep(b, &w); }
    for (uint32_t i = 0; i < 12; i++) if (!strcmp(t, months[i])) { bl_f(&w, "month(%s) = %u", x, i + 1); return bl_keep(b, &w); }
    bl_no(b, "there is no period '%.40s'", t); return NULL;
}
static const char *bl_when(Bl *b, int64_t o, int deep, int *win);
static const char *bl_one(Bl *b, int64_t o, int *win) {              /* {"column", "is", ..} */
    const char *is = bo_str(b, o, "is"); const BlCol *c = bl_find_col(b, bo_str(b, o, "column")); if (!c) return NULL; if (!is) is = "equals"; size_t t = 0; const size_t many = sizeof bl_tests / sizeof *bl_tests;
    while (t < many && strcmp(bl_tests[t].name, is)) t++;
    if (t == many) { bl_no(b, "there is no condition '%.40s'", is); return NULL; }
    WJBuf w = {0}; const char *x = c->sql, *not = ""; const int64_t v = bo_get(b, o, "value"); char *s = bl_said(b, v), *p = NULL, *q; const int as = bo_flag(b, o, "match_case", 0); if (c->win) *win = 1;
    if (*bl_tests[t].op) {
        if (!s) { bl_no(b, "'value' is missing"); return NULL; }
        int date = 0; { int y, m, d, len = 0; date = c->cls == 'm' && sscanf(s, "%4d-%2d-%2d%n", &y, &m, &d, &len) == 3 && !s[len] && bl_day(b, s, 'm') != NULL; }
        if (date) { const char *day = bl_day(b, s, 'm'); const char *op = bl_tests[t].op; if (*op == '=') bl_f(&w, "(%s >= %s AND %s < %s + interval '1 day')", x, day, x, day); else if (!strcmp(op, "<>")) bl_f(&w, "(%s IS NULL OR %s < %s OR %s >= %s + interval '1 day')", x, x, day, x, day); else if (!strcmp(op, ">") || !strcmp(op, "<=")) bl_f(&w, *op == '>' ? "%s >= %s + interval '1 day'" : "%s < %s + interval '1 day'", x, day); else bl_f(&w, "%s %s %s", x, op, day); return bl_keep(b, &w); }      /* a whole day */
        if (c->cls == 't' && !strcmp(bl_tests[t].op, "=") && *s) { bl_f(&w, as ? "%s = %q" : "xl_lower(%s) = xl_lower(%q)", x, s); return bl_keep(b, &w); }
        if (c->cls == 't' && !strcmp(bl_tests[t].op, "<>") && *s) { bl_f(&w, as ? "%s IS DISTINCT FROM %q" : "xl_lower(%s) IS DISTINCT FROM xl_lower(%q)", x, s); return bl_keep(b, &w); }
        if (c->cls == 't' && *s) { bl_f(&w, "(%s IS NOT NULL AND xl_cmp(%s, %q) %s 0)", x, x, s, bl_tests[t].op); return bl_keep(b, &w); }
        return bl_against(b, x, c->cls, bl_tests[t].op, s);
    }
    if (!strncmp(is, "not_", 4) && strcmp(is, "not_blank")) { is += 4; not = "NOT "; }
    if (!strcmp(is, "between")) { p = bl_said(b, bo_get(b, o, "from")); q = bl_said(b, bo_get(b, o, "to")); if (!p || !q) { bl_no(b, "'from' and 'to' are needed"); return NULL; } const int day = c->cls == 'm' && strlen(q) == 10 && bl_day(b, q, 'm'); const char *lo = bl_against(b, x, c->cls, ">=", p), *hi; if (day) { bl_f(&w, "%s < %s + interval '1 day'", x, bl_day(b, q, 'm')); hi = bl_keep(b, &w); } else hi = bl_against(b, x, c->cls, "<=", q); bl_f(&w, *not ? "coalesce(NOT (%s AND %s), true)" : "(%s AND %s)", lo, hi); return bl_keep(b, &w); }
    if (!strcmp(is, "blank") || !strcmp(is, "not_blank")) return bl_against(b, x, c->cls, *is == 'n' ? "<>" : "=", "");
    if (!strcmp(is, "in")) {
        const int64_t l = bo_get(b, o, "values"); if (l < 0) { bl_no(b, "'values' is missing"); return NULL; }
        int blank = 0; uint32_t k = 0, m = 0; const uint32_t many_ = bo_len(b, l); uint64_t at = (uint64_t)(bo_is(b, l, WJ_ARR) ? l + 1 : l); vu_s(&w, "("); double z;
        const char *key = c->cls == 't' && as ? x : c->cls == 'd' || c->cls == 'b' || c->cls == 'n' || c->cls == 'm' ? x : bl_low(b, c);
        for (; k < many_; k++, at = wj_next(b->o, at)) {
            const char *u = bl_said(b, (int64_t)at); if (!*u) { blank = 1; continue; } const char *day = NULL;
            if (c->cls == 'n' && !bl_number(u, &z)) continue;
            if (strchr("dm", c->cls) && !(day = bl_day(b, u, c->cls))) continue;
            if (c->cls == 'b' && strcasecmp(u, "true") && strcasecmp(u, "false")) continue;
            if (!m++) bl_f(&w, "%s IN (", key); else vu_s(&w, ", ");
            if (day) vu_s(&w, day); else if (c->cls == 'n') { char n[40]; *xq_put(n, z) = 0; vu_s(&w, bo_is(b, (int64_t)at, WJ_INT) ? u : n); } else if (c->cls == 'b') vu_s(&w, (*u | 32) == 't' ? "true" : "false"); else bl_f(&w, c->cls == 't' && as ? "%q" : "xl_lower(%q)", u);
        }
        if (m) vu_s(&w, ")");
        if (blank) bl_f(&w, m ? " OR %s" : "%s", bl_against(b, x, c->cls, "=", "")); else if (!m) vu_s(&w, "false");
        vu_s(&w, ")"); p = bl_keep(b, &w); if (!*not) return p; bl_f(&w, "NOT coalesce(%s, false)", p); return bl_keep(b, &w);
    }
    if (!strcmp(is, "true") || !strcmp(is, "false")) { if (c->cls == 'b') bl_f(&w, *is == 't' ? "%s" : "NOT %s", x); else bl_f(&w, *is == 't' ? "xl_cmp(%s, true) = 0" : "xl_cmp(%s, false) = 0", x); return bl_keep(b, &w); }
    if (!strcmp(is, "period")) { if (!strchr("dmvt", c->cls)) { bl_no(b, "'%.60s' is no column of dates", c->name); return NULL; } if (c->cls == 't') { bl_f(&w, "try((%s)::timestamp)", x); x = bl_keep(b, &w); } if (!s) { bl_no(b, "'value' is missing"); return NULL; } return bl_period(b, x, s, bo_count(b, o, "count", 7)); }
    if (!strcmp(is, "contains") || !strcmp(is, "begins") || !strcmp(is, "ends") || !strcmp(is, "matches") || !strcmp(is, "regex")) {
        if (!s) { bl_no(b, "'value' is missing"); return NULL; }
        bl_f(&w, c->cls == 't' ? "%s" : c->cls == 'x' ? "(%s)::text" : "xl_general(%s)", x); const char *g = bl_keep(b, &w), *f = *is == 'c' ? "contains" : *is == 'b' ? "starts_with" : *is == 'e' ? "ends_with" : NULL;
        if (*is == 'm') bl_f(&w, "(%s IS NOT NULL AND xl_match(%s, %q))", x, g, s); else if (*is == 'r') bl_f(&w, as ? "regexp_like(%s, %q)" : "regexp_ilike(%s, %q)", g, s); else bl_f(&w, as ? "%s(%s, %q)" : "%s(xl_lower(%s), xl_lower(%q))", f, g, s);
        p = bl_keep(b, &w); if (!*not) return p; bl_f(&w, "NOT coalesce(%s, false)", p); return bl_keep(b, &w);
    }
    *win = 1;                                                        /* the rest looks at all rows */
    if (!strcmp(is, "top") || !strcmp(is, "bottom")) { const char *d = *is == 't' ? "DESC" : "ASC"; const uint32_t n = (uint32_t)bo_count(b, o, "count", 10); if (bo_flag(b, o, "percent", 0)) bl_f(&w, "(%s IS NOT NULL AND rank() OVER (ORDER BY %s %s NULLS LAST) <= greatest(1, floor(count(%s) OVER () * %u / 100.0)))", x, x, d, x, n); else bl_f(&w, "(%s IS NOT NULL AND rank() OVER (ORDER BY %s %s NULLS LAST) <= %u)", x, x, d, n); }
    else if (strstr(is, "average")) { if (strchr("dm", c->cls)) { bl_f(&w, "(CASE WHEN %s IS NOT NULL THEN xl_n(%s) END)", x, x); x = bl_keep(b, &w); } bl_f(&w, *is == 'a' ? "coalesce(%s > avg(%s) OVER (), false)" : "coalesce(%s < avg(%s) OVER (), false)", x, x); }
    else { const char *low = bl_low(b, c); bl_f(&w, *is == 'd' ? "(%s IS NOT NULL AND count(*) OVER (PARTITION BY %s) > 1)" : "(%s IS NOT NULL AND count(*) OVER (PARTITION BY %s) = 1)", x, low); }
    return bl_keep(b, &w);
}
/* {"column", "is": "linked", "table", "to", "where"}: a row of the other table that this one points to fulfils the condition. "none": true: it points to none. No row is ever there twice for it. It is what
 * utils/dataset/run.c makes of a choice in another table; the catalogue does not name it */
static const char *bl_linked(Bl *b, int64_t o, int deep) {
    const char *tn = bo_str(b, o, "table"), *to = bo_str(b, o, "to"); const BlCol *c = bl_find_col(b, bo_str(b, o, "column")); const int t = c && tn ? bl_table(b, tn) : -1, none = bo_flag(b, o, "none", 0); if (b->bad) return NULL;
    if (t < 0 || !to) { bl_no(b, tn ? "there is no table '%.60s'" : "'table' is missing%s", tn ? tn : ""); return NULL; }
    const BlTab q = b->tab[t]; const int k = bl_col(q.c, q.n, to); if (k < 0) { bl_no(b, "there is no column '%.60s'", to); return NULL; }
    if (c->win) { bl_no(b, "'%.60s' comes too late for a condition on another table", c->name); return NULL; }
    WJBuf w = {0}; bl_f(&w, "l%u", ++b->nalias); const char *as = bl_keep(b, &w), *mine = bl_key(b, c->sql, c->cls, q.c[k].cls);
    BlCol *in = (BlCol *)bl_get(b, (q.n + 1ull) * sizeof *in), *was = b->c; const uint32_t n = b->n; int win = 0; const char *x = "true";
    for (uint32_t z = 0; z < q.n; z++) { in[z] = q.c[z]; in[z].win = in[z].hide = 0; bl_f(&w, "%s.%i", as, q.c[z].name); in[z].sql = bl_keep(b, &w); }
    const char *key = bl_key(b, in[k].sql, q.c[k].cls, c->cls); const int64_t when = bo_get(b, o, "where");
    if (when >= 0) { b->c = in; b->n = q.n; x = bl_when(b, when, deep + 1, &win); b->c = was; b->n = n; if (!x) return NULL; if (win) { bl_no(b, "a condition on another table takes single rows%s", ""); return NULL; } }
    if (none) bl_f(&w, "(%s IS NULL OR %s NOT IN (SELECT %s FROM %s AS %s WHERE %s IS NOT NULL))", mine, mine, key, q.from, as, key);
    else bl_f(&w, "coalesce(%s IN (SELECT %s FROM %s AS %s WHERE %s IS NOT NULL AND %s), false)", mine, key, q.from, as, key, x);
    return bl_keep(b, &w);
}
static const char *bl_when(Bl *b, int64_t o, int deep, int *win) {
    WJBuf w = {0}; if (o < 0) { bl_no(b, "'where' is missing"); return NULL; } if (deep > 50) { bl_no(b, "the conditions are too deep"); return NULL; }
    const char *f = bo_is(b, o, WJ_STR) ? bo_text(b, o) : bo_str(b, o, "formula");
    if (f) { int k = 0; const char *x = bl_formula(b, f, 'b', NULL, &k); if (k) *win = 1; if (!x) return NULL; bl_f(&w, "coalesce(%s, false)", x); return bl_keep(b, &w); }
    int64_t l = bo_is(b, o, WJ_ARR) ? o : bo_get(b, o, "all"); int or = 0; if (l < 0) { l = bo_get(b, o, "any"); or = l >= 0; }
    if (l >= 0) { const uint32_t n = bo_len(b, l); if (!n) return or ? "false" : "true"; vu_s(&w, "("); for (uint32_t k = 0; k < n; k++) { const char *x = bl_when(b, bo_at(b, l, k), deep + 1, win); if (!x) { free(w.p); return NULL; } bl_f(&w, k ? or ? " OR %s" : " AND %s" : "%s", x); } vu_s(&w, ")"); return bl_keep(b, &w); }
    if ((l = bo_get(b, o, "not")) >= 0) { const char *x = bl_when(b, l, deep + 1, win); if (!x) return NULL; bl_f(&w, "NOT coalesce(%s, false)", x); return bl_keep(b, &w); }
    { const char *is = bo_str(b, o, "is"); if (is && !strcmp(is, "linked")) return bl_linked(b, o, deep); }
    return bl_one(b, o, win);
}
/* does a formula in the conditions take whole columns or made ones? Then the query so far gets a name before any of them is written */
static void bl_ready(Bl *b, int64_t o, int *settle) {
    if (o < 0) return;
    const char *f = bo_is(b, o, WJ_STR) ? bo_text(b, o) : bo_is(b, o, WJ_OBJ) ? bo_str(b, o, "formula") : NULL;
    if (f) { BlNode *n = bl_parse(b, f); BlEnv v; memset(&v, 0, sizeof v); if (n && (bl_takes(b, n, &v) || bl_uses(b, n, bl_is_made))) *settle = 1; return; }
    if (bo_is(b, o, WJ_ARR)) { for (uint32_t k = 0; k < bo_len(b, o); k++) bl_ready(b, bo_at(b, o, k), settle); return; }
    static const char *const in[] = {"all", "any", "not"}; for (int k = 0; k < 3; k++) { const int64_t l = bo_get(b, o, in[k]); if (l >= 0) bl_ready(b, bo_is(b, l, WJ_STR) ? -1 : l, settle); if (l >= 0 && bo_is(b, l, WJ_STR)) *settle = 1; }
}
static void bl_filter(Bl *b, int64_t where) {
    int win = 0, settle = 0; bl_ready(b, where, &settle); if (settle) bl_settle(b); else if (b->limit.n || bl_wins(b)) bl_push(b);
    const char *x = bl_when(b, where, 0, &win); if (!x) return;
    if (!win) { bl_and(b, x); return; }
    WJBuf w = {0}; bl_f(&w, "\001w"); BlCol *q = bl_add(b, bl_keep(b, &w), x, 'b', 1); const uint32_t at = (uint32_t)(q - b->c); bl_push(b); bl_and(b, b->c[at].sql); b->c[at].hide = 1;      /* the rows are chosen one query later */
}

/* ================================================================ steps */

static const struct { const char *name, *sql, *text; } bl_aggs[] = {
    {"sum", "sum($1)", "adds up"}, {"average", "avg($1)", "the mean"}, {"count", "count(*)", "how many rows"}, {"count_values", "count($1)", "how many are not blank"}, {"count_unique", "count(DISTINCT $1)", "how many different values"}, {"min", "min($1)", "the smallest"}, {"max", "max($1)", "the largest"}, {"median", "median($1)", "the one in the middle"}, {"mode", "mode() WITHIN GROUP (ORDER BY $1)", "the most frequent"},
    {"product", "xl_product(json_agg($1))", "multiplies"}, {"stdev", "stddev($1)", "the standard deviation of a sample"}, {"stdevp", "stddev_pop($1)", "the standard deviation of all"}, {"var", "variance($1)", "the variance of a sample"}, {"varp", "var_pop($1)", "the variance of all"}, {"first", "json_extract(json_agg($1), '$[0]')", "the first one"}, {"last", "json_extract(json_agg($1), '$[last]')", "the last one"}, {"join", "string_agg(xl_general($1), ', ')", "all of them as one text"}, {"list", "json_agg($1)", "all of them as a list"},
    {"percent_of_total", "sum($1)", "the sum as a share of all groups"}, {"q1", "percentile_cont(0.25) WITHIN GROUP (ORDER BY $1)", "a quarter lies below"}, {"q3", "percentile_cont(0.75) WITHIN GROUP (ORDER BY $1)", "three quarters lie below"}
};
static const char *bl_agg(Bl *b, const char *name) { for (size_t k = 0; k < sizeof bl_aggs / sizeof *bl_aggs; k++) if (!strcmp(bl_aggs[k].name, name)) return bl_aggs[k].sql; bl_no(b, "there is no aggregate '%.40s'", name); return NULL; }
typedef struct { const char *sql, *name; char cls; } BlPart;
static const char *const bl_units[] = {"year", "quarter", "month", "week", "day", "hour", "minute", "month_of_year", "day_of_week", "day_of_month", "hour_of_day"};
/* what is grouped by: "name", or {"column", "name", "unit": of a date, "step": width of the classes of a number} */
static int bl_by(Bl *b, int64_t o, BlPart *p) {
    const char *name = bo_name(b, o, "column"), *as = bo_is(b, o, WJ_OBJ) ? bo_str(b, o, "name") : NULL, *unit = bo_is(b, o, WJ_OBJ) ? bo_str(b, o, "unit") : NULL; const BlCol *c = bl_find_col(b, name); if (!c) return -1;
    WJBuf w = {0}; double step; p->name = as ? as : c->name; p->cls = c->cls; p->sql = c->sql; const char *x = c->sql; if (c->cls == 't') { bl_f(&w, "try((%s)::timestamp)", x); x = bl_keep(b, &w); }
    if (unit) {
        size_t k = 0; while (k < sizeof bl_units / sizeof *bl_units && strcmp(bl_units[k], unit)) k++;
        if (k == sizeof bl_units / sizeof *bl_units) return bl_no(b, "there is no unit '%.40s'", unit), -1;
        if (!strchr("dmvt", c->cls)) return bl_no(b, "'%.60s' is no column of dates", c->name), -1;
        if (k < 7) { bl_f(&w, k < 5 ? "date_trunc(%q, %s)::date" : "date_trunc(%q, %s)", unit, x); p->cls = k < 5 ? 'd' : 'm'; } else { bl_f(&w, "%s(%s)", k == 7 ? "month" : k == 8 ? "xl_weekday" : k == 9 ? "day" : "hour", x); p->cls = 'n'; }
        p->sql = bl_keep(b, &w);
    } else if (bo_is(b, o, WJ_OBJ) && bo_num(b, bo_get(b, o, "step"), &step)) {
        if (!(step > 0) || c->cls != 'n') return bl_no(b, "classes need a column of numbers and a width above 0"), -1;
        double from = 0; (void)bo_num(b, bo_get(b, o, "from"), &from); char t[40], f[40]; *xq_put(t, step) = 0; *xq_put(f, from) = 0; bl_f(&w, "(floor((%s - (%s)) / (%s)::double precision) * %s + (%s))", c->sql, f, t, t, f); p->sql = bl_keep(b, &w);
    }
    return 0;
}
/* a value of a group: {"column", "do", "name"} or {"formula", "name"} */
static int bl_value(Bl *b, int64_t o, BlPart *p, int *share, const char **raw, const BlCol **from) {
    WJBuf w = {0}; const char *f = bo_str(b, o, "formula"), *as = bo_str(b, o, "name"), *how = bo_str(b, o, "do"); *share = 0; if (raw) *raw = NULL;
    if (f) { BlEnv v; memset(&v, 0, sizeof v); v.mode = BE_GROUP; BlNode *n = bl_parse(b, f); char c; const char *x = n ? bl_text(b, &v, n, 'v', &c) : NULL; if (!x) return -1; bl_f(&w, "try(%s)", x); p->sql = bl_keep(b, &w); p->name = as ? as : f; p->cls = c; return 0; }
    const char *col = bo_str(b, o, "column"), *t; if (!how) how = col ? "sum" : "count"; if (!(t = bl_agg(b, how))) return -1; const BlCol *c = NULL; if (!col && strcmp(how, "count")) return bl_no(b, "'column' is missing"), -1;
    if (col && !(c = bl_find_col(b, col))) return -1;
    const char *x = c ? c->sql : "1"; *share = !strcmp(how, "percent_of_total"); if (from) *from = c;
    const int same = !strcmp(how, "min") || !strcmp(how, "max") || !strcmp(how, "mode") || !strcmp(how, "first") || !strcmp(how, "last"), any = same || !strncmp(how, "count", 5) || !strcmp(how, "join") || !strcmp(how, "list");
    if (!any && c->cls != 'n') { if (c->cls == 't' || c->cls == 'x') return bl_no(b, "'%.60s' has no numbers", c->name), -1; bl_f(&w, c->cls == 'b' ? "(%s)::int" : "xl_n(%s)", x); x = bl_keep(b, &w); }
    if (!strcmp(how, "count_values") && c->cls == 't') { bl_f(&w, "nullif(%s, '')", x); x = bl_keep(b, &w); }
    bl_fill(&w, t, &x, 1, NULL); p->sql = bl_keep(b, &w); p->cls = same ? strstr(t, "json_") ? 'v' : c->cls : !strcmp(how, "join") ? 't' : !strcmp(how, "list") ? 'x' : 'n'; if (raw) *raw = t;
    if (as) p->name = as; else if (!c) p->name = "count"; else { bl_f(&w, "%s of %s", how, c->name); p->name = bl_keep(b, &w); }
    return 0;
}
#define BL_ONE " HAVING count(*) >= 0"                             /* one row, also when no value looks at the rows */
static int bl_grouped(Bl *b, int64_t o) { const int64_t l = bo_get(b, o, "values"); for (uint32_t k = 0; k < bo_len(b, l); k++) { const char *f = bo_str(b, bo_at(b, l, k), "formula"); if (!f) continue; BlNode *n = bl_parse(b, f); if (!n) return -1; if (bl_uses(b, n, bl_is_made)) { bl_push(b); return 0; } } return 0; }
static void bl_group(Bl *b, int64_t o) {
    const int64_t by = bo_get(b, o, "by"), val = bo_get(b, o, "values"); const uint32_t nk = bo_len(b, by), nv = bo_len(b, val); if (b->limit.n || bl_wins(b)) bl_push(b);
    if (bl_grouped(b, o)) return;
    if (nk + nv > 1000) { bl_no(b, "too many columns"); return; }
    if (!nk && !nv) { bl_no(b, "'by' or 'values' is needed"); return; }
    BlPart *p = (BlPart *)bl_get(b, (nk + nv + 1ull) * sizeof *p); int *share = (int *)bl_get(b, (nk + nv + 1ull) * sizeof *share); 
    for (uint32_t k = 0; k < nk; k++) { if (bl_by(b, bo_at(b, by, k), &p[k])) return; const int c = bl_col(b->c, b->n, p[k].name); if (c >= 0 && !strcmp(b->c[c].sql, p[k].sql)) b->c[c].win = 2; }      /* a key may stand alone in a formula */
    for (uint32_t k = 0; k < nv; k++) if (bl_value(b, bo_at(b, val, k), &p[nk + k], &share[nk + k], NULL, NULL)) return;
    for (uint32_t k = 0; k < b->n; k++) if (b->c[k].win == 2) b->c[k].win = 0;
    b->n = 0; b->order.n = 0; BlCol *q = (BlCol *)bl_get(b, (nk + nv) * sizeof *q); b->c = q;
    for (uint32_t k = 0; k < nk + nv; k++) { if (bl_col(b->c, b->n, p[k].name) >= 0) { WJBuf w = {0}; bl_f(&w, "%s (%u)", p[k].name, k + 1); p[k].name = bl_keep(b, &w); } bl_add(b, p[k].name, p[k].sql, p[k].cls, 0); }
    WJBuf w = {0}; bl_select(b, &w, 1);
    if (nk) { vu_s(&w, " GROUP BY "); for (uint32_t k = 0; k < nk; k++) bl_f(&w, k ? ", %u" : "%u", k + 1); vu_s(&w, " ORDER BY "); for (uint32_t k = 0; k < nk; k++) bl_f(&w, k ? ", %u NULLS LAST" : "%u NULLS LAST", k + 1); }
    else vu_s(&w, BL_ONE);
    bl_named(b, &w);
    for (uint32_t k = nk; k < nk + nv; k++) if (share[k]) { WJBuf s = {0}; bl_f(&s, "(%s)::double precision / nullif(sum(%s) OVER (), 0)", b->c[k].sql, b->c[k].sql); b->c[k].sql = bl_keep(b, &s); b->c[k].win = 1; b->c[k].plain = 0; }
}
/* runs what there is so far, for steps that must know the data */
static VdbResult *bl_ask(Bl *b, WJBuf *q) {
    VdbResult *r = NULL; WJBuf w = {0}; if (b->with.n) { wjb_put(&w, b->with.p, b->with.n); vu_s(&w, " "); } wjb_put(&w, q->p, q->n); wjb_put(&w, "", 1); free(q->p); memset(q, 0, sizeof *q);
    const int rc = vdb_query(b->d, (const char *)w.p, NULL, 0, &r, b->err, b->errlen); free(w.p); if (rc) { b->bad = rc; vdb_result_free(r); return NULL; } return r;
}
static char *bl_shown(Bl *b, const VdbCell *c) { if (!c || c->type == VDB_T_NULL) return NULL; WJBuf w = {0}; bl_cell(&w, c); if (w.n && *w.p == '"') { WJDoc d; wj_init(&d); const int64_t r = wj_parse(&d, w.p, w.n); char *t = r >= 0 && d.node[r].t == WJ_STR ? bl_dup(b, d.text + d.node[r].v.s.a, d.node[r].v.s.b) : bl_dup(b, "", 0); wj_free(&d); free(w.p); return t; } return bl_keep(b, &w); }
static void bl_pivot(Bl *b, int64_t o) {
    const int64_t rows = bo_get(b, o, "rows"), col = bo_get(b, o, "columns"), val = bo_get(b, o, "values"); const uint32_t nk = bo_len(b, rows), nv = bo_len(b, val); const uint64_t most = bo_count(b, o, "limit", 200); BlPart c, *p; int share; VdbResult *r;
    if (col < 0 || !nv || nk > 200 || nv > 50) { bl_no(b, "'rows', 'columns' and 'values' are needed"); return; }
    bl_loose(b);
    if (bl_by(b, bo_at(b, col, 0), &c)) return;
    WJBuf w = {0}; bl_f(&w, "SELECT DISTINCT %s AS k, (%s)::text AS t", c.sql, c.sql); bl_from(b, &w, NULL); bl_f(&w, " ORDER BY 1 NULLS LAST LIMIT %u", (unsigned)(most > 2000 ? 2001 : most + 1)); if (!(r = bl_ask(b, &w))) return;
    const uint64_t n = vdb_result_rows(r); if (n > most || n > 2000) { vdb_result_free(r); bl_no(b, "'%.60s' has more than %llu values: group it, or set \"limit\" (up to 2000)", c.name, (unsigned long long)most); return; }
    char **key = (char **)bl_get(b, n * sizeof *key); for (uint64_t k = 0; k < n; k++) key[k] = bl_shown(b, vdb_result_cell(r, k, 1)); vdb_result_free(r);
    p = (BlPart *)bl_get(b, (nk + 1ull) * sizeof *p); for (uint32_t k = 0; k < nk; k++) if (bl_by(b, bo_at(b, rows, k), &p[k])) return;
    BlCol *out = (BlCol *)bl_get(b, (nk + (n + 1) * nv) * sizeof *out); uint32_t m = 0; const int totals = bo_flag(b, o, "totals", 0);
    for (uint32_t k = 0; k < nk; k++) out[m++] = (BlCol){.name = p[k].name, .sql = p[k].sql, .cls = p[k].cls};
    for (uint64_t k = 0; k < n + (uint64_t)totals; k++) for (uint32_t z = 0; z < nv; z++) {
        BlPart v; const char *raw; const BlCol *from; if (bl_value(b, bo_at(b, val, z), &v, &share, &raw, &from)) return;
        if (!raw || share) { bl_no(b, "a pivot takes aggregates, no formulas and no shares: add them in a step behind it"); return; }
        if (k < n) { if (key[k]) bl_f(&w, "(%s)::text = %q", c.sql, key[k]); else bl_f(&w, "%s IS NULL", c.sql); const char *is = bl_keep(b, &w), *x = strstr(raw, "json_agg("); if (x) { const char *arg = from ? from->sql : "1"; bl_f(&w, "json_agg(%s) FILTER (WHERE %s)", arg, is); const char *l = bl_keep(b, &w); wjb_put(&w, raw, (uint64_t)(x - raw)); vu_s(&w, l); vu_s(&w, strchr(x, ')') + 1); } else bl_f(&w, "%s FILTER (WHERE %s)", v.sql, is); v.sql = bl_keep(b, &w); }
        const char *top = k == n ? "Total" : key[k] ? *key[k] ? key[k] : "(blank)" : "(blank)"; if (nv > 1) bl_f(&w, "%s: %s", top, v.name); else vu_s(&w, top);
        char *name = bl_keep(b, &w); for (uint32_t i = 2; bl_col(out, m, name) >= 0; i++) { bl_f(&w, "%s (%u)", top, i); name = bl_keep(b, &w); } out[m++] = (BlCol){.name = name, .sql = v.sql, .cls = v.cls};
    }
    b->c = out; b->n = m; b->order.n = 0; bl_select(b, &w, 1);
    if (nk) { vu_s(&w, " GROUP BY "); for (uint32_t k = 0; k < nk; k++) bl_f(&w, k ? ", %u" : "%u", k + 1); vu_s(&w, " ORDER BY "); for (uint32_t k = 0; k < nk; k++) bl_f(&w, k ? ", %u NULLS LAST" : "%u NULLS LAST", k + 1); }
    bl_named(b, &w);
}
static void bl_unpivot(Bl *b, int64_t o) {
    const int64_t l = bo_get(b, o, "columns"); const uint32_t n = bo_len(b, l); const char *nm = bo_str(b, o, "name"), *vl = bo_str(b, o, "value"); WJBuf w = {0}, v = {0}; char cls = 0; if (!n || n > 1000) { bl_no(b, "'columns' is missing"); return; } if (!nm) nm = "Name"; if (!vl) vl = "Value"; bl_settle(b);
    for (uint32_t k = 0; k < n; k++) { const BlCol *c = bl_find_col(b, bo_text(b, bo_at(b, l, k))); if (!c) return; cls = cls ? bl_same(cls, c->cls) : c->cls; }
    const char *a; bl_f(&w, "b%u", ++b->nalias); a = bl_keep(b, &w); bl_f(&v, " CROSS JOIN LATERAL (VALUES ");
    for (uint32_t k = 0; k < n; k++) { const int c = bl_col(b->c, b->n, bo_text(b, bo_at(b, l, k))); bl_f(&v, k ? ", (%q, %s)" : "(%q, %s)", b->c[c].name, b->c[c].sql); b->c[c].hide = 1; }
    bl_f(&v, ") AS %s(k, v)", a); vu_s(&b->joins, bl_keep(b, &v));
    BlCol *q = (BlCol *)bl_get(b, (b->n + 2ull) * sizeof *q); uint32_t m = 0; for (uint32_t k = 0; k < b->n; k++) if (!b->c[k].hide) q[m++] = b->c[k]; b->c = q; b->n = m;
    bl_f(&w, "%s.k", a); bl_add(b, nm, bl_keep(b, &w), 't', 0); bl_f(&w, "%s.v", a); const char *x = bl_keep(b, &w); bl_add(b, vl, x, cls, 0); if (!bo_flag(b, o, "keep_blanks", 0)) { bl_f(&w, "%s IS NOT NULL", x); bl_and(b, bl_keep(b, &w)); } bl_push(b);
}
static void bl_lookup(Bl *b, int64_t o) {                            /* {"table", "on": [["mine", "theirs"], ..] or "name", "take": ["name", ..], "first": true, "kind": "left" | "inner"} */
    const char *tn = bo_str(b, o, "table"), *kind = bo_str(b, o, "kind"); const int t = tn ? bl_table(b, tn) : -1; const int64_t on = bo_get(b, o, "on"), take = bo_get(b, o, "take"); const int first = bo_flag(b, o, "first", 1); WJBuf w = {0}, s = {0}, k1 = {0}; if (t <= 0) { bl_no(b, tn ? "there is no other table '%.60s'" : "'table' is missing%s", tn ? tn : ""); return; }
    const int pairs = bo_is(b, on, WJ_ARR) && b->o->node[on].n && !(b->o->node[on].n == 2 && bo_is(b, bo_at(b, on, 0), WJ_STR) && bo_is(b, bo_at(b, on, 1), WJ_STR)); const uint32_t n = on < 0 ? 0 : pairs ? b->o->node[on].n : 1; if (!n || n > 16) { bl_no(b, "'on' names the columns that must be equal"); return; }
    if (b->limit.n || bl_wins(b)) bl_push(b);
    const BlTab *q = &b->tab[t]; const char *a, *j; bl_f(&w, "b%u", ++b->nalias); a = bl_keep(b, &w); bl_f(&w, "j%u", ++b->njoin); j = bl_keep(b, &w);
    vu_s(&s, first ? "SELECT DISTINCT ON (" : "SELECT "); if (first) { for (uint32_t k = 0; k < n; k++) bl_f(&s, k ? ", k%u" : "k%u", k); vu_s(&s, ") "); } vu_s(&s, "* FROM (SELECT ");
    for (uint32_t k = 0; k < n; k++) {
        const int64_t e = pairs ? bo_at(b, on, k) : on; const char *l = bo_is(b, e, WJ_ARR) ? bo_text(b, bo_at(b, e, 0)) : bo_name(b, e, "left"), *r = bo_is(b, e, WJ_ARR) ? bo_text(b, bo_at(b, e, 1)) : bo_is(b, e, WJ_STR) ? l : bo_str(b, e, "right");
        const BlCol *lc = bl_find_col(b, l); const int rc = r ? bl_col(q->c, q->n, r) : -1; if (!lc) goto out; if (rc < 0) { bl_no(b, "the table '%.60s' has no column '%.60s'", q->name, r ? r : ""); goto out; }
        bl_f(&w, "%s.%i", a, q->c[rc].name); const char *rr = bl_key(b, bl_keep(b, &w), q->c[rc].cls, lc->cls), *ll = bl_key(b, lc->sql, lc->cls, q->c[rc].cls); bl_f(&s, "%s AS k%u, ", rr, k); bl_f(&k1, k ? " AND %s.k%u = %s" : "%s.k%u = %s", j, k, ll);
    }
    vu_s(&s, "1 AS y"); const uint32_t many = take < 0 ? q->n : bo_len(b, take);
    for (uint32_t k = 0; k < many; k++) {
        const int64_t e = take < 0 ? -1 : bo_at(b, take, k); const char *c = take < 0 ? q->c[k].name : bo_name(b, e, "column"), *as = take < 0 || bo_is(b, e, WJ_STR) ? NULL : bo_str(b, e, "name"); const int rc = c ? bl_col(q->c, q->n, c) : -1; if (rc < 0) { bl_no(b, "the table '%.60s' has no column '%.60s'", q->name, c ? c : ""); goto out; }
        bl_f(&s, ", %s.%i AS v%u", a, q->c[rc].name, k); if (!as) as = q->c[rc].name; if (bl_col(b->c, b->n, as) >= 0) { if (take < 0) continue; bl_f(&w, "%s.%s", q->name, as); as = bl_keep(b, &w); }
        bl_f(&w, "%s.v%u", j, k); bl_add(b, as, bl_keep(b, &w), q->c[rc].cls, 0);
    }
    bl_f(&s, " FROM %s AS %s) AS q", q->from, a); { const char *x = bl_keep(b, &s), *y = bl_keep(b, &k1); bl_f(&b->joins, " %s JOIN (%s) AS %s ON %s", kind && !strcmp(kind, "inner") ? "INNER" : "LEFT", x, j, y); }
out:
    free(s.p); free(k1.p);
}
static void bl_sort(Bl *b, int64_t o) {
    const int64_t l = bo_get(b, o, "by"); const uint32_t n = bo_len(b, l); WJBuf w = {0}; if (!n) { bl_no(b, "'by' is missing"); return; } if (b->limit.n) bl_push(b); const char *old = NULL; if (b->order.n) { wjb_put(&w, b->order.p, b->order.n); old = bl_keep(b, &w); }
    for (uint32_t k = 0; k < n; k++) {
        const int64_t e = bo_at(b, l, k), list = bo_is(b, e, WJ_OBJ) ? bo_get(b, e, "order") : -1; const char *name = bo_name(b, e, "column"); int desc = bo_is(b, e, WJ_OBJ) && bo_flag(b, e, "desc", 0); if (name && *name == '-' && bl_col(b->c, b->n, name) < 0) { desc = 1; name++; } const BlCol *c = bl_find_col(b, name); if (!c) { free(w.p); return; }
        const char *blanks = bo_is(b, e, WJ_OBJ) ? bo_str(b, e, "blanks") : NULL, *x = bo_is(b, e, WJ_OBJ) && bo_flag(b, e, "match_case", 0) ? c->sql : bl_low(b, c); if (k) vu_s(&w, ", ");
        if (list >= 0) { bl_f(&w, "CASE %s", x); for (uint32_t z = 0; z < bo_len(b, list); z++) bl_f(&w, " WHEN xl_lower(%q) THEN %u", bl_said(b, bo_at(b, list, z)), z); bl_f(&w, " ELSE %u END %s, ", bo_len(b, list), desc ? "DESC" : "ASC"); }      /* an order of your own, such as Mon, Tue */
        bl_f(&w, "%s %s NULLS %s", x, desc ? "DESC" : "ASC", blanks && !strcmp(blanks, "first") ? "FIRST" : "LAST");
    }
    if (old) bl_f(&w, ", %s", old);
    free(b->order.p); b->order = w;       /* what was sorted before stays so among equal ones */
}
static void bl_window(Bl *b, int64_t o) {
    static const struct { const char *name, *sql; int num; } f[] = {{"running_sum", "sum($1) OVER ($2 ROWS UNBOUNDED PRECEDING)", 1}, {"running_average", "avg($1) OVER ($2 ROWS UNBOUNDED PRECEDING)", 1}, {"running_min", "min($1) OVER ($2 ROWS UNBOUNDED PRECEDING)", 1}, {"running_max", "max($1) OVER ($2 ROWS UNBOUNDED PRECEDING)", 1}, {"running_count", "count($1) OVER ($2 ROWS UNBOUNDED PRECEDING)", 1},
        {"moving_average", "avg($1) OVER ($2 ROWS BETWEEN $3 PRECEDING AND CURRENT ROW)", 1}, {"moving_sum", "sum($1) OVER ($2 ROWS BETWEEN $3 PRECEDING AND CURRENT ROW)", 1}, {"row_number", "row_number() OVER ($2)", 0}, {"rank", "rank() OVER ($2)", 0}, {"dense_rank", "dense_rank() OVER ($2)", 0}, {"percent_rank", "percent_rank() OVER ($2)", 0}, {"tile", "ntile($4) OVER ($2)", 0},
        {"previous", "lag($1, $4) OVER ($2)", 2}, {"next", "lead($1, $4) OVER ($2)", 2}, {"difference", "($1 - lag($1, $4) OVER ($2))", 1}, {"percent_change", "try(($1)::double precision / lag($1, $4) OVER ($2) - 1)", 1}, {"percent_of_total", "(($1)::double precision / nullif(sum($1) OVER ($5), 0))", 1}, {"group_sum", "sum($1) OVER ($5)", 1}, {"group_average", "avg($1) OVER ($5)", 1}, {"group_count", "count(*) OVER ($5)", 0}, {"first", "first_value($1) OVER ($2)", 2}};
    const char *how = bo_str(b, o, "function"), *name = bo_str(b, o, "name"), *col = bo_str(b, o, "column"); size_t i = 0; const size_t many = sizeof f / sizeof *f; if (!how) { bl_no(b, "'function' is missing"); return; } while (i < many && strcmp(f[i].name, how)) i++; if (i == many) { bl_no(b, "there is no function '%.40s' for this step", how); return; }
    if (b->limit.n || bl_wins(b)) bl_push(b);
    const BlCol *c = NULL; if ((f[i].num || col) && !(c = bl_find_col(b, col))) return; if (f[i].num == 1 && c->cls != 'n' && c->cls != 'v') { bl_no(b, "'%.60s' has no numbers", c->name); return; }
    WJBuf w = {0}, g = {0}; const int64_t by = bo_get(b, o, "by"), ord = bo_get(b, o, "order"); for (uint32_t k = 0; k < bo_len(b, by); k++) { const BlCol *q = bl_find_col(b, bo_text(b, bo_at(b, by, k))); if (!q) { free(g.p); return; } bl_f(&g, k ? ", %s" : "PARTITION BY %s", bl_low(b, q)); } const char *part = bl_keep(b, &g); vu_s(&w, part);
    const uint32_t no = bo_len(b, ord); for (uint32_t k = 0; k < no; k++) { const int64_t e = bo_at(b, ord, k); const char *nm = bo_name(b, e, "column"); int desc = bo_is(b, e, WJ_OBJ) && bo_flag(b, e, "desc", 0); if (nm && *nm == '-' && bl_col(b->c, b->n, nm) < 0) { desc = 1; nm++; } const BlCol *q = bl_find_col(b, nm); if (!q) { free(w.p); return; } bl_f(&w, k ? ", %s %s NULLS LAST" : " ORDER BY %s %s NULLS LAST", bl_low(b, q), desc ? "DESC" : "ASC"); }
    if (!no && b->order.n) { vu_s(&w, " ORDER BY "); wjb_put(&w, b->order.p, b->order.n); } else if (!no && strstr(f[i].name, "rank") && c) bl_f(&w, " ORDER BY %s DESC NULLS LAST", c->sql);
    char n1[16], n2[16]; const uint64_t size = bo_count(b, o, "count", !strncmp(how, "moving", 6) ? 3 : !strcmp(how, "tile") ? 4 : 1); snprintf(n1, sizeof n1, "%u", (unsigned)(size ? size - 1 : 0) % 1000000u); snprintf(n2, sizeof n2, "%u", (unsigned)(size ? size : 1) % 1000000u);
    const char *x[5] = {c ? c->sql : "1", bl_keep(b, &w), n1, n2, part}; bl_fill(&w, f[i].sql, x, 5, NULL); const char *sql = bl_keep(b, &w); if (!name) { if (c) bl_f(&w, "%s of %s", how, c->name); else vu_s(&w, how); name = bl_keep(b, &w); } bl_add(b, name, sql, f[i].num == 2 ? c->cls : 'n', 1);
}
static void bl_each(Bl *b, int64_t o, const char *t1, char cls, const char *const *more, uint32_t nmore) {      /* "columns" (or "column", or all of texts): each becomes t1 with $1 for itself */
    int64_t l = bo_get(b, o, "columns"); if (l < 0) l = bo_get(b, o, "column"); const uint32_t n = l < 0 ? b->n : bo_len(b, l); if (b->limit.n) bl_push(b);
    for (uint32_t k = 0; k < n; k++) { const BlCol *c = l < 0 ? &b->c[k] : bl_find_col(b, bo_text(b, bo_at(b, l, k))); if (!c) return; if (c->hide || (l < 0 && c->cls != 't')) continue; const char *x[8]; x[0] = c->sql; for (uint32_t z = 0; z < nmore && z < 7; z++) x[z + 1] = more[z]; WJBuf w = {0}; bl_fill(&w, t1, x, nmore + 1, NULL); const uint32_t at = (uint32_t)(c - b->c); b->c[at].sql = bl_keep(b, &w); b->c[at].plain = 0; if (cls) b->c[at].cls = cls; }
}
static const char *bl_q(Bl *b, const char *t) { WJBuf w = {0}; bl_str(&w, t); return bl_keep(b, &w); }
static void bl_mark(Bl *b, int64_t o, const char *as, const char *on) {                              /* how cells are to be shown: a column more that says it, and leaves the drawing to the frontend */
    const char *kind = bo_str(b, o, "kind"), *name = as ? as : bo_str(b, o, "name"), *col = as ? on : bo_str(b, o, "column"); WJBuf w = {0}; if (!kind) kind = "rule"; if (!name) { bl_f(&w, "mark %u", b->n + 1); name = bl_keep(b, &w); } const int64_t st = bo_get(b, o, "style"); const char *look = "{}"; if (st >= 0) { wj_dump(b->o, (uint64_t)st, 0, &w); look = bl_keep(b, &w); }
    bl_f(&w, "{\"kind\":"); vu_q(&w, kind); vu_s(&w, ",\"column\":"); if (col) vu_q(&w, col); else vu_s(&w, "null"); bl_f(&w, ",\"style\":%s}", look); const char *mark = bl_keep(b, &w); if (b->limit.n) bl_push(b); BlCol *c;
    if (!strcmp(kind, "rule")) { int win = 0, settle = 0; const int64_t q = bo_get(b, o, "where"); bl_ready(b, q, &settle); if (settle) bl_settle(b); const char *x = bl_when(b, q, 0, &win); if (!x) return; bl_f(&w, "coalesce(%s, false)", x); c = bl_add(b, name, bl_keep(b, &w), 'b', win); }
    else if (!strcmp(kind, "scale") || !strcmp(kind, "bar") || !strcmp(kind, "icons")) { const BlCol *q = bl_find_col(b, col); if (!q) return; if (q->win) { bl_push(b); q = bl_find_col(b, col); } const char *x = q->sql; if (q->cls != 'n') { bl_f(&w, "xl_n(%s)", x); x = bl_keep(b, &w); } bl_f(&w, *kind == 'b' ? "((%s)::double precision / nullif(greatest(max(abs(%s)) OVER (), 0), 0))" : "((%s - min(%s) OVER ())::double precision / nullif(max(%s) OVER () - min(%s) OVER (), 0))", x, x, x, x); c = bl_add(b, name, bl_keep(b, &w), 'n', 1); }      /* a part of the way from the smallest to the largest */
    else { bl_no(b, "there is no kind '%.40s': rule, scale, bar or icons", kind); return; }
    c->mark = mark;
}
static const struct { const char *name, *args, *text; } bl_steps[] = {
    {"filter", "where:condition", "keeps the rows for which a condition holds"}, {"formula", "name:text formula:formula", "a column worked out for every row, or a new content for one"}, {"sort", "by:columns", "[\"name\", \"-amount\", {\"column\", \"desc\", \"blanks\": \"first\", \"order\": [..], \"match_case\"}]"}, {"limit", "start:number? count:number", "some of the rows"},
    {"select", "columns:columns", "only these columns, in this order"}, {"hide", "columns:columns", "without these columns"}, {"rename", "names:object", "{\"old\": \"new\"}"}, {"group", "by:keys? values:values", "one row for every value: by takes names or {\"column\", \"name\", \"unit\", \"step\"}, values take {\"column\", \"do\", \"name\"} or {\"formula\", \"name\"}"}, {"pivot", "rows:keys? columns:key values:values totals:logical? limit:number?", "the values of a column become columns"},
    {"unpivot", "columns:columns name:text? value:text? keep_blanks:logical?", "columns become rows"}, {"lookup", "table:table on:pairs take:columns? first:logical? kind:text?", "columns of another table where [[\"mine\", \"theirs\"]] are equal; kind left or inner"}, {"unique", "columns:columns?", "the first row of every value"}, {"window", "function:text column:column? by:columns? order:columns? count:number? name:text?", "running and moving sums, ranks, the row before, shares of a group"},
    {"fill", "columns:columns with:value? direction:text?", "puts a value into blanks, or the one above (\"down\") or below (\"up\")"}, {"replace", "columns:columns? old:text new:text whole:logical? match_case:logical?", "puts another text in the place of one"}, {"split", "column:column by:text into:names keep:logical?", "the parts of a text as columns"}, {"clean", "columns:columns? how:text", "trim, clean, upper, lower or proper"}, {"convert", "columns:columns to:text", "to number, text, date, datetime or logical; what does not fit becomes blank"},
    {"mark", "kind:text? column:column? where:condition? style:object? name:text?", "how cells are to look: rule gives yes or no, scale, bar and icons a part from 0 to 1"}, {"spill", "formula:formula names:names? headers:logical?", "the rows of a list take the place of the table: SORT(UNIQUE([region])), GROUPBY([region], [amount], SUM), SEQUENCE(10); headers: the first row holds the names"}, {"totals", "values:values", "aggregates over all rows, beside the result"}
};
/* {"do": "spill", "formula", "names", "headers"}: what the formula gives, a list, becomes the table */
static double bl_float(const VdbCell *c);
static void bl_spill(Bl *b, int64_t o) {
    const char *f = bo_str(b, o, "formula"); const int64_t names = bo_get(b, o, "names"); uint32_t given = names < 0 ? 0 : bo_len(b, names); if (!f) { bl_no(b, "'formula' is needed"); return; }
    BlNode *n = bl_parse(b, f); if (!n) return;
    bl_settle(b); BlEnv v; BlSh sh; memset(&v, 0, sizeof v); v.alone = v.cols = 1; const char *x = bl_as_list(b, &v, n, &sh, NULL); if (!x) return;
    WJBuf w = {0}; uint32_t many = sh.n; if (!many) { bl_f(&w, "SELECT xl_ncols(%s)", x); VdbResult *r = bl_ask(b, &w); if (!r) return; const double z = bl_float(vdb_result_cell(r, 0, 0)); vdb_result_free(r); many = z >= 1 && z <= 16384 ? (uint32_t)z : 1; }
    char **head = NULL;
    if (bo_flag(b, o, "headers", 0)) {                                /* the first row says how the columns are called */
        bl_f(&w, "SELECT xl_general(v) FROM unnest(xl_flat(xl_take(%s, 1))) AS q(v)", x); VdbResult *r = bl_ask(b, &w); if (!r) return; head = (char **)bl_get(b, many * sizeof *head); for (uint64_t k = 0; k < many && k < vdb_result_rows(r); k++) head[k] = bl_shown(b, vdb_result_cell(r, k, 0)); vdb_result_free(r);
        bl_f(&w, "xl_drop(%s, 1)", x); x = bl_keep(b, &w); sh.nm = NULL;
    }
    if (given > many) { bl_no(b, "'names' has more names than there are columns"); return; }
    BlCol *q = (BlCol *)bl_get(b, many * sizeof *q); const char *al; bl_f(&w, "b%u", ++b->nalias); al = bl_keep(b, &w); vu_s(&w, "SELECT "); b->c = q; b->n = 0;
    for (uint32_t k = 0; k < many; k++) {
        const char *nm = k < given ? bo_text(b, bo_at(b, names, k)) : head ? head[k] : sh.nm ? sh.nm[k] : NULL; WJBuf t = {0}; if (!nm || !*nm) { bl_f(&t, many > 1 ? "value %u" : "value", k + 1); nm = bl_keep(b, &t); }
        if (bl_col(q, b->n, nm) >= 0) { bl_f(&t, "%s (%u)", nm, k + 1); nm = bl_keep(b, &t); }
        const char c = bl_nth_of(&sh, k); memset(&q[k], 0, sizeof *q); q[k].name = nm; q[k].cls = c; q[k].plain = 1; b->n++;
        bl_f(&t, "xl_item(%s.v, %u)", al, k + 1); bl_f(&w, k ? ", %s AS %i" : "%s AS %i", c == 'b' ? bl_keep(b, &t) : bl_typed(b, bl_keep(b, &t), c, NULL), nm);
    }
    b->spilt = x; bl_f(&w, " FROM unnest(xl_lines(%s)) AS %s(v)", x, al); bl_named(b, &w);
}
static int64_t bl_steps_do(Bl *b, int64_t steps) {                   /* -> the totals that were asked for, -1: none */
    int64_t tot = -1; const uint32_t n = bo_len(b, steps); if (n > 500) { bl_no(b, "at most 500 steps"); return -1; } uint64_t at = (uint64_t)(bo_is(b, steps, WJ_ARR) ? steps + 1 : steps);
    for (uint32_t i = 0; i < n && !b->bad; i++, at = wj_next(b->o, at)) {
        const int64_t o = (int64_t)at; const char *d = bo_str(b, o, "do"); b->step = i; b->doing = d ? d : "?"; WJBuf w = {0}; if (bo_flag(b, o, "off", 0)) continue;
#define IS(t) (!strcmp(d, t))
        if (!d) bl_no(b, "'do' is missing");
        else if (IS("filter")) bl_filter(b, bo_get(b, o, "where"));
        else if (IS("formula")) { const char *name = bo_str(b, o, "name"), *f = bo_str(b, o, "formula"); char c = 'v'; int win = 0; if (!name || !*name || !f) bl_no(b, "'name' and 'formula' are needed"); else { const char *x = bl_formula(b, f, 'v', &c, &win); if (x) bl_add(b, name, x, c, win); } }
        else if (IS("sort")) bl_sort(b, o);
        else if (IS("limit")) { if (b->limit.n) bl_push(b); char t[80]; snprintf(t, sizeof t, " LIMIT %llu OFFSET %llu", (unsigned long long)bo_count(b, o, "count", 100), (unsigned long long)bo_count(b, o, "start", 0)); vu_s(&b->limit, t); }
        else if (IS("select") || IS("hide")) {
            const int64_t l = bo_get(b, o, "columns"); const uint32_t m = bo_len(b, l); BlCol *q = (BlCol *)bl_get(b, (b->n + m) * sizeof *q); uint32_t k = 0; if (l < 0) { bl_no(b, "'columns' is missing"); break; }
            if (IS("select")) for (uint32_t z = 0; z < m; z++) { const BlCol *c = bl_find_col(b, bo_text(b, bo_at(b, l, z))); if (!c) break; if (bl_col(q, k, c->name) < 0) q[k++] = *c; }
            else for (uint32_t z = 0; z < b->n; z++) { int out = 0; for (uint32_t y = 0; y < m; y++) { const char *t = bo_text(b, bo_at(b, l, y)); out |= t && bl_col(b->c, b->n, t) == (int)z; } if (!out) q[k++] = b->c[z]; }
            const int marked = b->bad; if (!marked) { b->c = q; b->n = k; }
        }
        else if (IS("rename")) {
            const int64_t m = bo_get(b, o, "names"); if (!bo_is(b, m, WJ_OBJ)) { bl_no(b, "'names' is missing: {\"old\": \"new\"}"); break; } if (!bl_bare(b)) bl_push(b);
            uint64_t *k, *v; const uint32_t c = wj_items(b->o, (uint64_t)m, &k, &v); int *hit = (int *)bl_get(b, c * sizeof *hit + 4); for (uint32_t z = 0; z < c; z++) { const char *t = bo_text(b, (int64_t)k[z]); if (!bl_find_col(b, t)) break; hit[z] = bl_col(b->c, b->n, t); }
            if (!b->bad) for (uint32_t z = 0; z < c; z++) { const char *t = bo_text(b, (int64_t)v[z]); if (!t || !*t) { bl_no(b, "a new name is a text"); break; } b->c[hit[z]].name = t; b->c[hit[z]].plain = 0; }
            if (!b->bad) for (uint32_t z = 0; z < b->n; z++) if (bl_col(b->c, b->n, b->c[z].name) != (int)z) { bl_no(b, "two columns would be named '%.60s'", b->c[z].name); break; }
            free(k); free(v);
        }
        else if (IS("group")) bl_group(b, o); else if (IS("pivot")) bl_pivot(b, o); else if (IS("unpivot")) bl_unpivot(b, o); else if (IS("lookup")) bl_lookup(b, o); else if (IS("window")) bl_window(b, o); else if (IS("mark")) bl_mark(b, o, NULL, NULL);
        else if (IS("unique")) {
            const int64_t l = bo_get(b, o, "columns"); const uint32_t m = l < 0 ? b->n : bo_len(b, l); if (b->limit.n || bl_wins(b)) bl_push(b); vu_s(&w, "row_number() OVER (PARTITION BY ");
            for (uint32_t k = 0; k < m; k++) { const BlCol *c = l < 0 ? &b->c[k] : bl_find_col(b, bo_text(b, bo_at(b, l, k))); if (!c) break; bl_f(&w, k ? ", %s" : "%s", bl_low(b, c)); } if (b->bad) { free(w.p); break; } if (b->order.n) { vu_s(&w, " ORDER BY "); wjb_put(&w, b->order.p, b->order.n); } vu_s(&w, ") = 1");
            const uint32_t k = (uint32_t)(bl_add(b, "\001w", bl_keep(b, &w), 'b', 1) - b->c); bl_push(b); bl_and(b, b->c[k].sql); b->c[k].hide = 1;
        }
        else if (IS("fill")) {
            const char *way = bo_str(b, o, "direction"); if (!way) { char *v = bl_said(b, bo_get(b, o, "with")); if (!v) { bl_no(b, "'with' or 'direction' is needed"); break; } int64_t l = bo_get(b, o, "columns"); if (l < 0) l = bo_get(b, o, "column"); if (b->limit.n) bl_push(b);
                for (uint32_t k = 0; k < bo_len(b, l); k++) { const BlCol *c = bl_find_col(b, bo_text(b, bo_at(b, l, k))); double z; if (!c) break; const char *day = strchr("dm", c->cls) ? bl_day(b, v, c->cls) : NULL; const int num = bl_number(v, &z), same = c->cls == 'n' ? num : c->cls == 't' || c->cls == 'v' || day; char t[40]; if (num) *xq_put(t, z) = 0; bl_f(&w, c->cls == 't' ? "coalesce(nullif(%s, ''), %s)" : "coalesce(%s, %s)", c->sql, day ? day : num && c->cls != 't' ? t : bl_q(b, v)); const uint32_t i2 = (uint32_t)(c - b->c); b->c[i2].sql = bl_keep(b, &w); b->c[i2].plain = 0; if (!same) b->c[i2].cls = 'v'; } }
            else {                                                   /* the last value above: rows that count the same number of values belong together */
                const int up = !strcmp(way, "up"); const int64_t l = bo_get(b, o, "columns"); const uint32_t m = bo_len(b, l); if (!m || m > 100 || (!up && strcmp(way, "down"))) { bl_no(b, "'columns' and a direction, down or up, are needed"); break; }
                bl_push(b); const uint32_t r = (uint32_t)(bl_add(b, "\001n", "row_number() OVER ()", 'n', 1) - b->c), n0 = b->n; bl_push(b); const char *dir = up ? "DESC" : "ASC";
                for (uint32_t k = 0; k < m; k++) { const BlCol *c = bl_find_col(b, bo_text(b, bo_at(b, l, k))); if (!c) break; bl_f(&w, c->cls == 't' ? "count(nullif(%s, '')) OVER (ORDER BY %s %s ROWS UNBOUNDED PRECEDING)" : "count(%s) OVER (ORDER BY %s %s ROWS UNBOUNDED PRECEDING)", c->sql, b->c[r].sql, dir); const char *sql = bl_keep(b, &w); bl_f(&w, "\001g%u", k); bl_add(b, bl_keep(b, &w), sql, 'n', 1); } if (b->bad) break; bl_push(b);
                for (uint32_t k = 0; k < m; k++) { const uint32_t c = (uint32_t)bl_col(b->c, b->n, bo_text(b, bo_at(b, l, k))); bl_f(&w, "first_value(%s) OVER (PARTITION BY %s ORDER BY %s %s)", b->c[c].sql, b->c[n0 + k].sql, b->c[r].sql, dir); b->c[c].sql = bl_keep(b, &w); b->c[c].plain = 0; b->c[c].win = 1; }
                bl_f(&b->order, "%s", b->c[r].sql); for (uint32_t k = r; k < b->n; k++) b->c[k].hide = 1; bl_push(b);
            }
        }
        else if (IS("replace")) { const char *old = bo_str(b, o, "old"), *new = bo_str(b, o, "new"); const int whole = bo_flag(b, o, "whole", 0), as = bo_flag(b, o, "match_case", 0); if (!old || !new || (!*old && !whole)) { bl_no(b, "'old' and 'new' are texts"); break; } const char *x[2] = {bl_q(b, old), bl_q(b, new)}; WJBuf re = {0}; if (!whole && !as) { for (const char *p = old; *p; p++) { if (strchr("\\^$.|?*+()[]{}", *p)) vu_s(&re, "\\"); wjb_put(&re, p, 1); } x[0] = bl_q(b, bl_keep(b, &re)); for (const char *p = new; *p; p++) { if (*p == '\\') vu_s(&re, "\\"); wjb_put(&re, p, 1); } x[1] = bl_q(b, bl_keep(b, &re)); } bl_each(b, o, whole ? as ? "(CASE WHEN coalesce($1, '') = $2 THEN $3 ELSE $1 END)" : "(CASE WHEN xl_lower(coalesce($1, '')) = xl_lower($2) THEN $3 ELSE $1 END)" : as ? "replace($1, $2, $3)" : "regexp_replace($1, $2, $3, 'gi')", 't', x, 2); }
        else if (IS("split")) {
            const char *by = bo_str(b, o, "by"); const int64_t in = bo_get(b, o, "into"); if (b->limit.n) bl_push(b); const BlCol *c = bl_find_col(b, bo_str(b, o, "column")); if (!c) break; if (!by || !*by || !bo_len(b, in)) { bl_no(b, "'by' and 'into' are needed"); break; } bl_f(&w, c->cls == 't' ? "%s" : "xl_general(%s)", c->sql); const char *x = bl_keep(b, &w), *was = c->name; const int win = c->win; const uint32_t m = bo_len(b, in);
            for (uint32_t k = 0; k < m; k++) { const char *nm = bo_text(b, bo_at(b, in, k)); if (!nm) { bl_no(b, "'into' has the new names"); break; } bl_f(&w, k + 1 < m ? "nullif(xl_trim(split_part(%s, %q, %u)), '')" : "nullif(xl_trim(iferror(xl_after(%s, %q, %u), '')), '')", x, by, k + 1 < m ? k + 1 : k); if (m == 1) { free(w.p); memset(&w, 0, sizeof w); bl_f(&w, "split_part(%s, %q, 1)", x, by); } bl_add(b, nm, bl_keep(b, &w), 't', win); }      /* the last one takes the rest */
            if (!b->bad && !bo_flag(b, o, "keep", 0)) { const int k = bl_col(b->c, b->n, was); int again = 0; for (uint32_t z = 0; z < m; z++) again |= !strcasecmp(bo_text(b, bo_at(b, in, z)), was); if (!again) b->c[k].hide = 1; }
        }
        else if (IS("clean")) { const char *h = bo_str(b, o, "how"); const char *t = !h || !strcmp(h, "trim") ? "xl_trim($1)" : !strcmp(h, "clean") ? "xl_trim(xl_clean($1))" : !strcmp(h, "upper") ? "xl_upper($1)" : !strcmp(h, "lower") ? "xl_lower($1)" : !strcmp(h, "proper") ? "xl_proper($1)" : NULL; if (!t) { bl_no(b, "'how' is trim, clean, upper, lower or proper"); break; } bl_each(b, o, t, 't', NULL, 0); }
        else if (IS("convert")) { const char *to = bo_str(b, o, "to"); if (!to || (bo_get(b, o, "columns") < 0 && bo_get(b, o, "column") < 0)) { bl_no(b, "'columns' and 'to' are needed"); break; } if (!strcmp(to, "number")) bl_each(b, o, "try(xl_value($1))", 'n', NULL, 0); else if (!strcmp(to, "text")) bl_each(b, o, "xl_general($1)", 't', NULL, 0); else if (!strcmp(to, "date")) bl_each(b, o, "try(xl_datevalue($1))", 'd', NULL, 0); else if (!strcmp(to, "datetime")) bl_each(b, o, "try(($1)::timestamp)", 'm', NULL, 0); else if (!strcmp(to, "logical")) bl_each(b, o, "try(($1)::boolean)", 'b', NULL, 0); else bl_no(b, "there is no type '%.40s'", to); }
        else if (IS("spill")) bl_spill(b, o);
        else if (IS("totals")) tot = bo_get(b, o, "values");
        else bl_no(b, "there is no such step");
#undef IS
    }
    b->step = -1; return tot;
}

/* ---------------------------------------------------------------- conditional formats: "formats": [{"kind", "columns", "where", "style", "stop", "off"}], the first one counts most */

/* one entry for every column of a format, or one for whole rows. Each is a column of the query with a name that nobody else has, behind those that are shown */
typedef struct { uint32_t of; const char *col, *kind; int rule, stop; int64_t style; } BlLook;
#define BL_LOOK '\002'
static uint32_t bl_looks(Bl *b, int64_t list, BlLook **out) {
    const uint32_t n = bo_len(b, list); uint32_t m = 0, cap = 0, shown = b->n; int narrow = 0; BlLook *l = NULL; *out = NULL; if (n > 200) { bl_no(b, "at most 200 formats"); return 0; }
    const char **names = (const char **)bl_get(b, (shown + 1ull) * sizeof *names); shown = 0; for (uint32_t k = 0; k < b->n; k++) if (!b->c[k].hide) names[shown++] = b->c[k].name;
    for (uint32_t k = 0; k < n && !b->bad; k++) {
        const int64_t o = bo_at(b, list, k); if (!bo_is(b, o, WJ_OBJ)) { bl_no(b, "a format is an object"); break; } if (bo_flag(b, o, "off", 0)) continue;
        b->step = k; b->doing = "format"; const char *kind = bo_str(b, o, "kind"); if (!kind) kind = "rule"; int64_t c = bo_get(b, o, "columns"); if (c < 0) c = bo_get(b, o, "column"); uint32_t many = bo_len(b, c); const int rule = !strcmp(kind, "rule"), stop = bo_flag(b, o, "stop", 0), all = !many;
        if (all && !rule) { bl_no(b, "'column' is missing"); break; }
        if (all && narrow) many = shown;                              /* an earlier rule keeps some columns to itself: this one is said for each of them */
        if (m + many + 1 > cap) { cap = (m + many + 1) * 2; BlLook *q = (BlLook *)bl_get(b, cap * sizeof *q); if (m) memcpy(q, l, m * sizeof *q); l = q; }
        const char *own = NULL;
        for (uint32_t z = 0; z < (many ? many : 1) && !b->bad; z++) {
            const char *col = !many ? NULL : all ? names[z] : bo_text(b, bo_at(b, c, z)); if (many && !all) { const BlCol *q = bl_find_col(b, col); if (!q) break; col = q->name; }
            BlLook *q = &l[m]; q->of = k; q->col = col; q->kind = kind; q->rule = rule; q->stop = stop && rule; q->style = bo_get(b, o, "style"); WJBuf w = {0}; bl_f(&w, "\002%u", m); const char *name = bl_keep(b, &w); if (m >= 2000) { bl_no(b, "at most 2000 columns with formats"); break; }
            if (rule && own) { const BlCol *x = &b->c[bl_col(b->c, b->n, own)]; bl_add(b, name, x->sql, x->cls, x->win); } else bl_mark(b, o, name, col);      /* the same condition for the next column */
            own = name; m++;
        }
        if (stop && rule && !all) narrow = 1;
    }
    if (!b->bad) b->step = -1;
    *out = l; return m;
}
static void bl_looked(Bl *b, VdbResult *r, uint64_t rows, const BlLook *l, uint32_t m, WJBuf *out) {
    vu_s(out, ",\"formats\":["); if (!m) { vu_s(out, "]"); return; } const uint32_t from = vdb_result_cols(r) - m; uint8_t *yes = (uint8_t *)bl_get(b, (uint64_t)m * rows + 1); if (b->bad) return;      /* [entry * rows + row]: the rule holds and stops others */
    for (uint32_t k = 0; k < m; k++) {
        char t[60]; snprintf(t, sizeof t, "%s{\"format\":%u,\"kind\":", k ? "," : "", l[k].of); vu_s(out, t); vu_q(out, l[k].kind); vu_s(out, ",\"column\":"); if (l[k].col) vu_q(out, l[k].col); else vu_s(out, "null"); vu_s(out, ",\"style\":"); if (l[k].style >= 0) wj_dump(b->o, (uint64_t)l[k].style, 0, out); else vu_s(out, "null");
        vu_s(out, l[k].rule ? ",\"rows\":[" : ",\"parts\":["); int any = 0;
        for (uint64_t i = 0; i < rows; i++) {
            int held = 0; for (uint32_t z = 0; z < k && !held; z++) held = l[z].stop && yes[z * rows + i] && l[z].of != l[k].of && (!l[z].col || (l[k].col && !strcmp(l[z].col, l[k].col)));
            const VdbCell *c = vdb_result_cell(r, i, from + k); if (!c) { b->bad = vu_fail(b->err, b->errlen, VU_E_LIMIT, "out of memory"); return; }
            if (!l[k].rule) { if (i) vu_s(out, ","); if (held) vu_s(out, "null"); else bl_cell(out, c); continue; }
            if (held || c->type == VDB_T_NULL || !c->i) continue;
            yes[k * rows + i] = 1; snprintf(t, sizeof t, any++ ? ",%llu" : "%llu", (unsigned long long)i); vu_s(out, t);
        }
        vu_s(out, "]}");
    }
    vu_s(out, "]");
}

/* ================================================================ answers */

static void bl_head(Bl *b, WJBuf *out) {
    int any = 0; vu_s(out, "\"columns\":["); for (uint32_t k = 0; k < b->n; k++) { if (b->c[k].hide || *b->c[k].name == BL_LOOK) continue; vu_s(out, any++ ? ",{\"name\":" : "{\"name\":"); vu_q(out, b->c[k].name); vu_s(out, ",\"type\":"); vu_q(out, bl_cls(b->c[k].cls)); if (b->c[k].mark) { vu_s(out, ",\"mark\":"); vu_s(out, b->c[k].mark); } vu_s(out, "}"); } vu_s(out, "]");
}
static int bl_line(Bl *b, VdbResult *r, uint64_t k, uint32_t less, WJBuf *out) {      /* less: so many columns at the end are not said */
    vu_s(out, "["); for (uint32_t c = 0; c + less < vdb_result_cols(r); c++) { const VdbCell *x = vdb_result_cell(r, k, c); if (!x) { b->bad = vu_fail(b->err, b->errlen, VU_E_LIMIT, "out of memory"); return -1; } if (c) vu_s(out, ","); bl_cell(out, x); } vu_s(out, "]"); return 0;
}
static int bl_rows(Bl *b, VdbResult *r, uint64_t most, uint32_t less, WJBuf *out) {
    const uint64_t n = vdb_result_rows(r); vu_s(out, "[");
    for (uint64_t k = 0; k < n && k < most; k++) { if (k) vu_s(out, ","); if (bl_line(b, r, k, less, out)) return -1; if (k % 1024 == 0 && wk_stopped()) { b->bad = vu_fail(b->err, b->errlen, WK_GONE, "cancelled"); return -1; } }
    vu_s(out, "]"); return 0;
}
static void bl_run(Bl *b, int64_t o, int64_t totals, WJBuf *out, int only) {
    const uint64_t start = bo_count(b, o, "start", 0), count = bo_count(b, o, "count", 100); WJBuf q = {0}; char t[80]; if (b->bad) return;
    const int64_t fmt = only ? -1 : bo_get(b, 0, "formats"); BlLook *look = NULL; const uint32_t looks = fmt >= 0 ? bl_looks(b, fmt, &look) : 0; if (b->bad) return;
    if (start || bo_get(b, o, "count") >= 0 || !only) { if (b->limit.n) bl_push(b); snprintf(t, sizeof t, " LIMIT %llu OFFSET %llu", (unsigned long long)count + !only, (unsigned long long)start); vu_s(&b->limit, t); }
    WJBuf lim = b->limit; bl_select(b, &q, 0);
    if (only) { vu_s(out, "{\"sql\":"); WJBuf w = {0}; if (b->with.n) { wjb_put(&w, b->with.p, b->with.n); vu_s(&w, " "); } wjb_put(&w, q.p, q.n); wjb_put(&w, "", 1); vu_q(out, (const char *)w.p); free(w.p); free(q.p); vu_s(out, ","); bl_head(b, out); vu_s(out, "}"); return; }
    VdbResult *r = bl_ask(b, &q); if (!r) return; const uint64_t n = vdb_result_rows(r); vu_s(out, "{"); bl_head(b, out); vu_s(out, ",\"rows\":"); if (bl_rows(b, r, count, looks, out)) { vdb_result_free(r); return; } if (fmt >= 0) bl_looked(b, r, n < count ? n : count, look, looks, out); vdb_result_free(r); if (b->bad) return;
    vu_s(out, n > count ? ",\"more\":true" : ",\"more\":false"); b->limit = lim; b->limit.n = 0; b->order.n = 0;
    if (bo_flag(b, o, "total", 0)) { bl_loose(b); vu_s(&q, "SELECT count(*)"); bl_from(b, &q, NULL); if (!(r = bl_ask(b, &q))) return; vu_s(out, ",\"total\":"); bl_cell(out, vdb_result_cell(r, 0, 0)); vdb_result_free(r); }
    if (totals >= 0) {
        const uint32_t m = bo_len(b, totals); int share; bl_loose(b); vu_s(&q, "SELECT "); BlPart *p = (BlPart *)bl_get(b, (m + 1ull) * sizeof *p);
        for (uint32_t k = 0; k < m; k++) { if (bl_value(b, bo_at(b, totals, k), &p[k], &share, NULL, NULL)) { free(q.p); return; } bl_f(&q, k ? ", %s" : "%s", p[k].sql); } if (!m) vu_s(&q, "1"); bl_from(b, &q, NULL); vu_s(&q, BL_ONE); if (!(r = bl_ask(b, &q))) return;
        vu_s(out, ",\"totals\":["); for (uint32_t k = 0; k < m; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, p[k].name); const char *cn = bo_str(b, bo_at(b, totals, k), "column"); vu_s(out, ",\"column\":"); if (cn) vu_q(out, cn); else vu_s(out, "null"); vu_s(out, ",\"value\":"); bl_cell(out, vdb_result_cell(r, 0, k)); vu_s(out, "}"); } vu_s(out, "]"); vdb_result_free(r);
    }
    vu_s(out, "}");
}
static void bl_values(Bl *b, int64_t o, WJBuf *out) {                /* the ticks of a filter: every value and how often it is there */
    const char *find = bo_str(b, o, "search"); const uint64_t most = bo_count(b, o, "count", 1000); bl_loose(b); const BlCol *c = bl_find_col(b, bo_str(b, o, "column")); if (!c) return; WJBuf q = {0}; char t[60]; const char *x = c->sql; if (c->cls == 'x') { bl_f(&q, "(%s)::text", x); x = bl_keep(b, &q); }
    const char *has = NULL; if (find && *find) { WJBuf w = {0}; bl_f(&w, "contains(xl_lower(xl_general(%s)), xl_lower(%q))", x, find); has = bl_keep(b, &w); } bl_f(&q, "SELECT %s AS v, count(*) AS n", x); bl_from(b, &q, has); snprintf(t, sizeof t, " GROUP BY 1 ORDER BY 1 NULLS LAST LIMIT %llu", (unsigned long long)most + 1); vu_s(&q, t);
    VdbResult *r = bl_ask(b, &q); if (!r) return; vu_s(out, "{\"column\":"); vu_q(out, c->name); vu_s(out, ",\"type\":"); vu_q(out, bl_cls(c->cls)); vu_s(out, ",\"values\":"); if (bl_rows(b, r, most, 0, out)) { vdb_result_free(r); return; } vu_s(out, vdb_result_rows(r) > most ? ",\"more\":true" : ",\"more\":false"); vdb_result_free(r);
    if (c->cls != 'x') { bl_f(&q, "SELECT min(%s), max(%s), count(*) - count(%s)", x, x, x); bl_from(b, &q, NULL); if (!(r = bl_ask(b, &q))) return; static const char *const k[] = {",\"min\":", ",\"max\":", ",\"blanks\":"}; for (uint32_t i = 0; i < 3; i++) { vu_s(out, k[i]); bl_cell(out, vdb_result_cell(r, 0, i)); } vdb_result_free(r); } vu_s(out, "}");
}

/* ---------------------------------------------------------------- charts: only the data */

static const struct { const char *name, *text; } bl_charts[] = {
    {"column", "x, y: one or more values, series: a column whose values become series"}, {"bar", "the same, lying"}, {"line", "the same as a line; x is often a date with a unit"}, {"area", "the same, filled"}, {"stacked", "the same, on top of each other"}, {"pie", "x and one y; the smallest beyond \"limit\" come together as Other"}, {"radar", "like line"}, {"waterfall", "x and one y, with the running start and end of every step"}, {"funnel", "like bar, the largest first"}, {"treemap", "like pie"},
    {"scatter", "x and y as they are, also \"size\" and \"series\"; at most \"limit\" points, evenly taken"}, {"bubble", "scatter with size"}, {"histogram", "y: a column of numbers, cut into \"count\" classes of a round width"}, {"box", "y, for every x: smallest, quarters, median, largest"}, {"heatmap", "x and series as axes, one y as the colour"}, {"kpi", "one number: y, and with \"compare\" the same for other rows"}
};
static double bl_round(double w) { const double p = pow(10, floor(log10(w))), m = w / p; return (m <= 1 ? 1 : m <= 2 ? 2 : m <= 2.5 ? 2.5 : m <= 5 ? 5 : 10) * p; }
static void bl_num(WJBuf *w, double x) { char t[40]; if (!isfinite(x)) { vu_s(w, "null"); return; } *xq_put(t, x) = 0; vu_s(w, t); }
static double bl_float(const VdbCell *c) { if (!c || c->type == VDB_T_NULL) return NAN; if (c->type == VDB_T_INT) return (double)c->i; if (c->type == VDB_T_FLOAT) return c->f; char t[64]; snprintf(t, sizeof t, "%.*s", (int)(c->n < 63 ? c->n : 63), c->n ? (const char *)c->p : ""); char *e; const double v = strtod(t, &e); return e == t ? NAN : v; }
static void bl_chart(Bl *b, int64_t all, WJBuf *out) {
    const int64_t o = bo_get(b, all, "chart"), y = bo_get(b, o, "y"), x = bo_get(b, o, "x"), se = bo_get(b, o, "series"); const char *kind = bo_str(b, o, "kind"); if (!kind) { bl_no(b, "'chart' needs a 'kind'"); return; } size_t i = 0; while (i < sizeof bl_charts / sizeof *bl_charts && strcmp(bl_charts[i].name, kind)) i++; if (i == sizeof bl_charts / sizeof *bl_charts) { bl_no(b, "there is no chart '%.40s'", kind); return; }
    WJBuf q = {0}; VdbResult *r; BlPart kx = {0}, ks = {0}; const uint64_t limit = bo_count(b, o, "limit", !strcmp(kind, "scatter") || !strcmp(kind, "bubble") ? 5000 : !strcmp(kind, "pie") || !strcmp(kind, "treemap") ? 12 : 1000); char t[80];
    bl_loose(b);
#define IS(t_) (!strcmp(kind, t_))
    if (IS("scatter") || IS("bubble")) {
        const BlCol *cx = bl_find_col(b, bo_name(b, x, "column")), *cy = cx ? bl_find_col(b, bo_name(b, bo_len(b, y) ? bo_at(b, y, 0) : -1, "column")) : NULL, *cz = NULL, *cs = NULL; if (!cy) return; if (bo_get(b, o, "size") >= 0 && !(cz = bl_find_col(b, bo_str(b, o, "size")))) return; if (se >= 0 && !(cs = bl_find_col(b, bo_name(b, se, "column")))) return;
        bl_f(&q, "%s IS NOT NULL AND %s IS NOT NULL", cx->sql, cy->sql); const char *both = bl_keep(b, &q); vu_s(&q, "SELECT count(*)"); bl_from(b, &q, both); if (!(r = bl_ask(b, &q))) return;
        const uint64_t n = (uint64_t)bl_float(vdb_result_cell(r, 0, 0)), by = limit && n > limit ? (n + limit - 1) / limit : 1, piece = 200000; vdb_result_free(r);
        vu_s(out, "{\"kind\":"); vu_q(out, kind); vu_s(out, ",\"fields\":[\"x\",\"y\""); if (cz) vu_s(out, ",\"size\""); if (cs) vu_s(out, ",\"series\""); vu_s(out, "],\"names\":["); vu_q(out, cx->name); vu_s(out, ","); vu_q(out, cy->name); if (cz) { vu_s(out, ","); vu_q(out, cz->name); } if (cs) { vu_s(out, ","); vu_q(out, cs->name); } vu_s(out, "],\"points\":[");
        for (uint64_t at = 0; at < n; at += piece) {                 /* every by-th point, and never more than a piece of them in memory */
            bl_f(&q, "SELECT %s, %s", cx->sql, cy->sql); if (cz) bl_f(&q, ", %s", cz->sql); if (cs) bl_f(&q, ", %s", cs->sql); bl_from(b, &q, both); snprintf(t, sizeof t, " LIMIT %llu OFFSET %llu", (unsigned long long)piece, (unsigned long long)at); vu_s(&q, t);
            if (!(r = bl_ask(b, &q))) return;
            const uint64_t have = vdb_result_rows(r); int bad = 0; for (uint64_t k = (by - at % by) % by; k < have && !bad; k += by) { if (at + k) vu_s(out, ","); bad = bl_line(b, r, k, 0, out); } vdb_result_free(r); if (bad) return;
        }
        snprintf(t, sizeof t, "],\"all\":%llu}", (unsigned long long)n); vu_s(out, t); return;
    }
    if (IS("histogram")) {
        const BlCol *c = bl_find_col(b, bo_name(b, bo_len(b, y) ? bo_at(b, y, 0) : x, "column")); if (!c) return; if (c->cls != 'n') { bl_no(b, "'%.60s' has no numbers", c->name); return; }
        bl_f(&q, "SELECT min(%s)::double precision, max(%s)::double precision, count(%s)", c->sql, c->sql, c->sql); bl_from(b, &q, NULL); if (!(r = bl_ask(b, &q))) return; const double lo = bl_float(vdb_result_cell(r, 0, 0)), hi = bl_float(vdb_result_cell(r, 0, 1)), n = bl_float(vdb_result_cell(r, 0, 2)); vdb_result_free(r);
        uint64_t parts = bo_count(b, o, "count", 0); if (!parts) parts = n > 0 ? (uint64_t)ceil(log2(n) + 1) : 1; if (parts > 1000) parts = 1000; double w = 0; if (!bo_num(b, bo_get(b, o, "step"), &w) || !(w > 0)) w = hi > lo ? bl_round((hi - lo) / (double)parts) : 1; const double from = isfinite(lo) ? floor(lo / w) * w : 0; uint64_t m = isfinite(lo) ? (uint64_t)fmin(floor((hi - from) / w) + 1, 100000) : 0; if (m == 100000) { bl_no(b, "the classes are too narrow"); return; }
        double *have = (double *)bl_get(b, (m + 1) * 8); if (m) { char f[40], g[40]; *xq_put(f, from) = 0; *xq_put(g, w) = 0; bl_f(&q, "SELECT floor((%s - (%s)) / (%s)::double precision)::bigint, count(*)", c->sql, f, g); WJBuf z1 = {0}; bl_f(&z1, "%s IS NOT NULL", c->sql); bl_from(b, &q, bl_keep(b, &z1)); vu_s(&q, " GROUP BY 1"); if (!(r = bl_ask(b, &q))) return; for (uint64_t k = 0; k < vdb_result_rows(r); k++) { const double p = bl_float(vdb_result_cell(r, k, 0)), z = bl_float(vdb_result_cell(r, k, 1)); if (p >= 0 && p < (double)m) have[(uint64_t)p] += z; } vdb_result_free(r); }
        vu_s(out, "{\"kind\":\"histogram\",\"name\":"); vu_q(out, c->name); vu_s(out, ",\"step\":"); bl_num(out, w); vu_s(out, ",\"edges\":["); for (uint64_t k = 0; k <= m && m; k++) { if (k) vu_s(out, ","); bl_num(out, nearbyint((from + (double)k * w) / w * 1e6) / 1e6 * w); } vu_s(out, "],\"counts\":["); for (uint64_t k = 0; k < m; k++) { if (k) vu_s(out, ","); bl_num(out, have[k]); } vu_s(out, "]}"); return;
    }
    const int flat = x < 0 && !IS("kpi"); if (flat && !IS("box")) { bl_no(b, "'x' is missing"); return; }
    if (IS("box")) {
        const BlCol *c = bl_find_col(b, bo_name(b, bo_len(b, y) ? bo_at(b, y, 0) : -1, "column")); if (!c) return; if (c->cls != 'n') { bl_no(b, "'%.60s' has no numbers", c->name); return; } if (!flat && bl_by(b, x, &kx)) return;
        bl_f(&q, "SELECT %s, min(%s), percentile_cont(0.25) WITHIN GROUP (ORDER BY %s), median(%s), percentile_cont(0.75) WITHIN GROUP (ORDER BY %s), max(%s), avg(%s), count(%s)", flat ? "NULL" : kx.sql, c->sql, c->sql, c->sql, c->sql, c->sql, c->sql, c->sql); bl_from(b, &q, NULL); vu_s(&q, " GROUP BY 1 ORDER BY 1 NULLS LAST LIMIT 1000"); if (!(r = bl_ask(b, &q))) return;
        vu_s(out, "{\"kind\":\"box\",\"name\":"); vu_q(out, c->name); vu_s(out, ",\"fields\":[\"x\",\"min\",\"q1\",\"median\",\"q3\",\"max\",\"average\",\"count\"],\"boxes\":"); if (!bl_rows(b, r, UINT64_MAX, 0, out)) vu_s(out, "}"); vdb_result_free(r); return;
    }
    const uint32_t ny = bo_len(b, y); if (!ny || ny > 100) { bl_no(b, "'y' is missing: {\"column\", \"do\"}"); return; } BlPart *v = (BlPart *)bl_get(b, ny * sizeof *v); int share;
    for (uint32_t k = 0; k < ny; k++) { const int64_t e = bo_at(b, y, k); if (bo_is(b, e, WJ_STR)) { const BlCol *c = bl_find_col(b, bo_text(b, e)); if (!c) return; if (c->cls != 'n') { bl_no(b, "'%.60s' has no numbers", c->name); return; } bl_f(&q, "sum(%s)", c->sql); v[k].sql = bl_keep(b, &q); v[k].name = c->name; v[k].cls = 'n'; } else if (bl_value(b, e, &v[k], &share, NULL, NULL)) return; }
    if (IS("kpi")) {
        const int64_t cmp = bo_get(b, o, "compare"); bl_f(&q, "SELECT %s", v[0].sql); if (cmp >= 0) { int win = 0; const char *c = bl_when(b, cmp, 0, &win); if (!c || win) { free(q.p); if (c) bl_no(b, "'compare' takes a condition on single rows"); return; } if (bo_get(b, bo_is(b, y, WJ_ARR) ? bo_at(b, y, 0) : y, "formula") < 0) bl_f(&q, ", %s FILTER (WHERE %s)", v[0].sql, c); else { WJBuf z = {0}; bl_f(&z, "SELECT %s", v[0].sql); bl_from(b, &z, c); bl_f(&q, ", (%s)", bl_keep(b, &z)); } } bl_from(b, &q, NULL);      /* a formula is no aggregate that FILTER could follow */
        if (!(r = bl_ask(b, &q))) return;
        vu_s(out, "{\"kind\":\"kpi\",\"name\":"); vu_q(out, v[0].name); vu_s(out, ",\"value\":"); bl_cell(out, vdb_result_cell(r, 0, 0)); if (cmp >= 0) { const double z = bl_float(vdb_result_cell(r, 0, 0)), w = bl_float(vdb_result_cell(r, 0, 1)); vu_s(out, ",\"compare\":"); bl_cell(out, vdb_result_cell(r, 0, 1)); vu_s(out, ",\"change\":"); bl_num(out, w != 0 ? z / w - 1 : NAN); } vu_s(out, "}"); vdb_result_free(r); return;
    }
    if (bl_by(b, x, &kx) || (se >= 0 && bl_by(b, se, &ks))) return;
    const int one = IS("pie") || IS("treemap") || IS("funnel") || IS("waterfall") || IS("heatmap"); if (one && ny > 1) { bl_no(b, "this chart has one y"); return; } if (se >= 0 && ny > 1) { bl_no(b, "with 'series' there is one y"); return; }
    const char *sort = bo_str(b, o, "sort"); const int big = IS("pie") || IS("treemap") || IS("funnel") || (sort && !strcmp(sort, "value"));
    bl_f(&q, "SELECT %s", kx.sql); if (se >= 0) bl_f(&q, ", %s", ks.sql); for (uint32_t k = 0; k < ny; k++) bl_f(&q, ", %s", v[k].sql); bl_from(b, &q, NULL); bl_f(&q, " GROUP BY 1%s ORDER BY %s", se >= 0 ? ", 2" : "", big && se < 0 ? "2 DESC NULLS LAST, 1" : "1 NULLS LAST"); if (se >= 0) vu_s(&q, ", 2 NULLS LAST"); vu_s(&q, " LIMIT 200001"); if (!(r = bl_ask(b, &q))) return;
    const uint64_t n = vdb_result_rows(r); if (n > 200000) { vdb_result_free(r); bl_no(b, "more than 200000 points: group x with \"unit\" or \"step\""); return; }
    vu_s(out, "{\"kind\":"); vu_q(out, kind); vu_s(out, ",\"x\":{\"name\":"); vu_q(out, kx.name); vu_s(out, ",\"type\":"); vu_q(out, bl_cls(kx.cls)); vu_s(out, ",\"values\":[");
    if (se < 0) {
        const int rest = (IS("pie") || IS("treemap")) && n > limit && limit; const uint64_t m = n < limit ? n : limit; for (uint64_t k = 0; k < m; k++) { if (k) vu_s(out, ","); bl_cell(out, vdb_result_cell(r, k, 0)); } if (rest) vu_s(out, m ? ",\"Other\"" : "\"Other\""); vu_s(out, "]},\"series\":[");
        for (uint32_t c = 0; c < ny; c++) { vu_s(out, c ? ",{\"name\":" : "{\"name\":"); vu_q(out, v[c].name); vu_s(out, ",\"values\":["); for (uint64_t k = 0; k < m; k++) { if (k) vu_s(out, ","); bl_cell(out, vdb_result_cell(r, k, c + 1)); } if (rest) { double s = 0; for (uint64_t k = m; k < n; k++) { const double z = bl_float(vdb_result_cell(r, k, c + 1)); if (isfinite(z)) s += z; } if (m) vu_s(out, ","); bl_num(out, s); } vu_s(out, "]}"); }
        vu_s(out, "]"); if (IS("waterfall")) { double at = 0; vu_s(out, ",\"steps\":["); for (uint64_t k = 0; k < m; k++) { const double z = bl_float(vdb_result_cell(r, k, 1)); vu_s(out, k ? ",[" : "["); bl_num(out, at); at += isfinite(z) ? z : 0; vu_s(out, ","); bl_num(out, at); vu_s(out, "]"); } vu_s(out, "]"); }
        vu_s(out, m < n && !rest ? ",\"more\":true}" : ",\"more\":false}"); vdb_result_free(r); return;
    }
    /* the values of the second key become series, in their own order; a place without a value is null */
    W5Map xs, ss; w5map_init(&xs); w5map_init(&ss); WJBuf w = {0}; int fresh; uint64_t *px = (uint64_t *)bl_get(b, (n + 1) * 24), *ps = px + n + 1, *cell = ps + n + 1; 
    for (uint64_t k = 0; k < n; k++) { w.n = 0; bl_cell(&w, vdb_result_cell(r, k, 0)); px[k] = w5map_put(&xs, w.p, w.n, &fresh); if (fresh) { if (px[k]) vu_s(out, ","); wjb_put(out, w.p, w.n); } }
    uint64_t *order = NULL; uint32_t nsr = 0; { WJBuf z = {0}; VdbResult *r2; bl_f(&z, "SELECT DISTINCT %s", ks.sql); bl_from(b, &z, NULL); vu_s(&z, " ORDER BY 1 NULLS LAST LIMIT 1001"); r2 = bl_ask(b, &z); if (!r2) goto done; if (vdb_result_rows(r2) > 1000) { vdb_result_free(r2); bl_no(b, "more than 1000 series"); goto done; } nsr = (uint32_t)vdb_result_rows(r2); for (uint32_t k = 0; k < nsr; k++) { w.n = 0; bl_cell(&w, vdb_result_cell(r2, k, 0)); w5map_put(&ss, w.p, w.n, &fresh); } vdb_result_free(r2); }
    for (uint64_t k = 0; k < n; k++) { w.n = 0; bl_cell(&w, vdb_result_cell(r, k, 1)); const int64_t z = w5map_get(&ss, w.p, w.n); ps[k] = z < 0 ? 0 : (uint64_t)z; cell[k] = k; }
    { const uint64_t nx = xs.n; if (nx * nsr > 4000000) { bl_no(b, "too many points"); goto done; } order = (uint64_t *)bl_get(b, (nx * nsr + 1) * 8); for (uint64_t k = 0; k < nx * nsr; k++) order[k] = UINT64_MAX; for (uint64_t k = 0; k < n; k++) order[ps[k] * nx + px[k]] = k;
      vu_s(out, "]},\"series\":["); for (uint32_t s = 0; s < nsr; s++) { vu_s(out, s ? ",{\"name\":" : "{\"name\":"); uint64_t first = UINT64_MAX; for (uint64_t k = 0; k < nx && first == UINT64_MAX; k++) first = order[s * nx + k]; if (first == UINT64_MAX) vu_s(out, "null"); else bl_cell(out, vdb_result_cell(r, first, 1)); vu_s(out, ",\"values\":["); for (uint64_t k = 0; k < nx; k++) { if (k) vu_s(out, ","); if (order[s * nx + k] == UINT64_MAX) vu_s(out, "null"); else bl_cell(out, vdb_result_cell(r, order[s * nx + k], 2)); } vu_s(out, "]}"); } }
    vu_s(out, "],\"more\":false}");
done:
    free(w.p); w5map_free(&xs); w5map_free(&ss); vdb_result_free(r);
#undef IS
}

/* ---------------------------------------------------------------- the catalogue */

static void bl_args(WJBuf *w, const char *p) {                       /* "name:type? .." -> [{"name", "type", ..}] */
    int any = 0; vu_s(w, "[");
    while (*p) {
        const char *c = strchr(p, ':'), *e = p; int in = 0; for (; *e && (*e != ' ' || in); e++) if (*e == '\'') in = !in; char t[80]; snprintf(t, sizeof t, "%.*s", (int)(c - p), p); vu_s(w, any++ ? ",{\"name\":" : "{\"name\":"); vu_q(w, t); vu_s(w, ",\"type\":");
        const char *q = c + 1; while (q < e && ((*q | 32) >= 'a' && (*q | 32) <= 'z')) q++;
        if (q == c + 2) vu_q(w, c[1] == 'r' ? "column" : c[1] == 'l' ? "column or values" : bl_cls(c[1] == 'v' ? 'v' : c[1])); else { snprintf(t, sizeof t, "%.*s", (int)(q - c - 1), c + 1); vu_q(w, t); }
        if (*q == '?' || *q == '=') vu_s(w, ",\"optional\":true");
        if (*q == '=') { snprintf(t, sizeof t, "%.*s", (int)(e - q - 1), q + 1); vu_s(w, ",\"default\":"); vu_q(w, t); } if (e - q >= 3 && !strncmp(q, "...", 3)) vu_s(w, q[3] == '2' ? ",\"repeat\":2" : ",\"repeat\":1"); vu_s(w, "}"); p = e; while (*p == ' ') p++;
    }
    vu_s(w, "]");
}
static const struct { const char *name, *args, *text; } bl_kinds[] = {
    {"rule", "where:condition columns:columns? style:object? stop:logical? off:logical?", "the cells for which a condition holds, or whole rows"}, {"scale", "columns:columns style:object? off:logical?", "a colour between two others: 0 for the smallest value, 1 for the largest"},
    {"bar", "columns:columns style:object? off:logical?", "a bar in the cell: the part of the largest value, below 0 for negative ones"}, {"icons", "columns:columns style:object? off:logical?", "one of some pictures by the place between the smallest and the largest value"}
}, bl_asks[] = {
    {"run", "steps:steps? parameters:object? formats:formats? start:number? count:number? total:logical?", "the rows"}, {"columns", "steps:steps?", "names and types"}, {"values", "column:column search:text? count:number? steps:steps?", "the values of a column, for the list of a filter"}, {"chart", "chart:chart steps:steps? parameters:object?", "the data of a chart"},
    {"check", "formula:formula? steps:steps?", "whether a formula is right"}, {"sql", "steps:steps?", "the query"}, {"excel", "to:text name:text? steps:steps? parameters:object? formats:formats? replace:logical? cut:logical?", "all rows as an Excel file, with the formats"}, {"seek", "change:text of:values goal:number from:number? to:number? step:number? tolerance:number? steps:steps? parameters:object", "the value of a parameter for which a result becomes the goal"},
    {"whatif", "rows:object columns:object? of:values steps:steps? parameters:object", "the results for many values of one or two parameters"}
};
static void bl_catalog(WJBuf *w) {
    vu_s(w, "{\"functions\":[");
    for (size_t k = 0; k < sizeof bl_fns / sizeof *bl_fns; k++) { const BlFn *f = &bl_fns[k]; vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, f->name); vu_s(w, ",\"group\":"); vu_q(w, f->group); vu_s(w, ",\"args\":"); bl_args(w, f->args); vu_s(w, ",\"returns\":"); vu_q(w, bl_cls(f->ret)); vu_s(w, ",\"text\":"); vu_q(w, f->text); vu_s(w, "}"); }
    vu_s(w, "],\"steps\":["); for (size_t k = 0; k < sizeof bl_steps / sizeof *bl_steps; k++) { vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, bl_steps[k].name); vu_s(w, ",\"args\":"); bl_args(w, bl_steps[k].args); vu_s(w, ",\"text\":"); vu_q(w, bl_steps[k].text); vu_s(w, "}"); }
    vu_s(w, "],\"conditions\":["); for (size_t k = 0; k < sizeof bl_tests / sizeof *bl_tests; k++) {
        const char *n = bl_tests[k].name, *ty = strstr(n, "average") || !strcmp(n, "top") || !strcmp(n, "bottom") ? "[\"number\",\"date\",\"datetime\"]" : !strcmp(n, "period") ? "[\"date\",\"datetime\"]" : !strcmp(n, "true") || !strcmp(n, "false") ? "[\"logical\"]" : strstr(n, "contains") || strstr(n, "begins") || strstr(n, "ends") || !strcmp(n, "matches") || !strcmp(n, "regex") ? "[\"text\"]" : strchr("<>", *bl_tests[k].op) && *bl_tests[k].op && strcmp(n, "not_equals") ? "[\"number\",\"date\",\"datetime\",\"text\"]" : "[\"number\",\"text\",\"date\",\"datetime\",\"logical\"]";
        vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, n); vu_s(w, ",\"needs\":["); int any = 0; for (const char *p = bl_tests[k].what; *p;) { const char *e = strchr(p, ' '); char t[20]; snprintf(t, sizeof t, "%.*s", e ? (int)(e - p) : (int)strlen(p), p); if (any++) vu_s(w, ","); vu_q(w, t); p = e ? e + 1 : p + strlen(p); } vu_s(w, "],\"types\":"); vu_s(w, ty); vu_s(w, ",\"text\":"); vu_q(w, bl_tests[k].text); vu_s(w, "}");
    }
    vu_s(w, "],\"aggregates\":["); for (size_t k = 0; k < sizeof bl_aggs / sizeof *bl_aggs; k++) { vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, bl_aggs[k].name); vu_s(w, ",\"text\":"); vu_q(w, bl_aggs[k].text); vu_s(w, "}"); }
    vu_s(w, "],\"units\":["); for (size_t k = 0; k < sizeof bl_units / sizeof *bl_units; k++) { if (k) vu_s(w, ","); vu_q(w, bl_units[k]); }
    vu_s(w, "],\"charts\":["); for (size_t k = 0; k < sizeof bl_charts / sizeof *bl_charts; k++) { vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, bl_charts[k].name); vu_s(w, ",\"text\":"); vu_q(w, bl_charts[k].text); vu_s(w, "}"); }
    vu_s(w, "],\"formats\":["); for (size_t k = 0; k < sizeof bl_kinds / sizeof *bl_kinds; k++) { vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, bl_kinds[k].name); vu_s(w, ",\"args\":"); bl_args(w, bl_kinds[k].args); vu_s(w, ",\"text\":"); vu_q(w, bl_kinds[k].text); vu_s(w, "}"); }
    vu_s(w, "],\"questions\":["); for (size_t k = 0; k < sizeof bl_asks / sizeof *bl_asks; k++) { vu_s(w, k ? ",{\"name\":" : "{\"name\":"); vu_q(w, bl_asks[k].name); vu_s(w, ",\"args\":"); bl_args(w, bl_asks[k].args); vu_s(w, ",\"text\":"); vu_q(w, bl_asks[k].text); vu_s(w, "}"); }
    {   /* functions of the add-ons that are switched on, one group each with "addon" and "version" (functions.rs catalog); without the port in Rust: none */
        char *j = NULL, e[200]; vu_s(w, "],\"addons\":");
        if (!vcol_addons_ready(e, sizeof e) && !vcol_addon_tell(4, NULL, &j, e, sizeof e) && j) vu_s(w, j); else vu_s(w, "[]");
        vcol_addon_free(j);
    }
    vu_s(w, ",\"operators\":[\"+\",\"-\",\"*\",\"/\",\"^\",\"%\",\"&\",\"=\",\"<>\",\"<\",\">\",\"<=\",\">=\"]}");
}

/* ================================================================ the call */

/* the values "of" over all rows, as the totals of a step: [v, ..] */
static void bl_measure(Bl *b, BlSet *s, WJBuf *out) {
    const int64_t of = bo_get(b, 0, "of"); const uint32_t m = bo_len(b, of); int share; if (!m || m > 1000) { bl_no(b, "'of' is missing: {\"column\", \"do\"} or {\"formula\"}"); return; }
    bl_loose(b); if (b->bad) return; WJBuf q = {0}; vu_s(&q, "SELECT "); s->got = NAN;
    for (uint32_t k = 0; k < m; k++) { BlPart p; memset(&p, 0, sizeof p); if (bl_value(b, bo_at(b, of, k), &p, &share, NULL, NULL)) { free(q.p); return; } if (share) { bl_no(b, "a part of the total is no value for this"); free(q.p); return; } bl_f(&q, k ? ", %s" : "%s", p.sql); if (s->names) { vu_s(s->names, k ? "," : ""); vu_q(s->names, p.name); } }
    bl_from(b, &q, NULL); vu_s(&q, BL_ONE); VdbResult *r = bl_ask(b, &q); if (!r) return; s->got = bl_float(vdb_result_cell(r, 0, 0)); if (!bl_line(b, r, 0, 0, out)) s->names = NULL; vdb_result_free(r);
}
static int bl_answer(Vdb *open, int guard, const char *options, uint64_t n, BlSet *set, WJBuf *out, char *err, size_t errlen);
/* the same request with other values of its parameters, on a file that stays as it is meanwhile */
typedef struct { Bl *b; const char *ask; uint64_t n; BlSet s; int own; } BlRuns;
static int br_open(BlRuns *r, Bl *b, const char *ask, uint64_t n) {
    memset(r, 0, sizeof *r); r->b = b; r->ask = ask; r->n = n; char x[200];
    if (bo_get(b, 0, "tables") >= 0) { WJBuf w = {0}; const int rc = bl_answer(b->d, b->guard, ask, n, &r->s, &w, b->err, b->errlen); free(w.p); if (rc) { b->bad = rc; return -1; } }      /* files are linked before the transaction */
    r->own = !vdb_begin(b->d, 0, x, sizeof x); return 0;
}
static int br_ask(BlRuns *r, WJBuf *out) {
    if (wk_stopped()) { r->b->bad = vu_fail(r->b->err, r->b->errlen, WK_GONE, "cancelled"); return -1; }
    const int rc = bl_answer(r->b->d, r->b->guard, r->ask, r->n, &r->s, out, r->b->err, r->b->errlen); if (rc) r->b->bad = rc; return rc;
}
static void br_close(BlRuns *r) { char x[200]; if (r->own) (void)vdb_rollback(r->b->d, NULL, x, sizeof x); for (int k = 0; k < r->s.nlink; k++) free(r->s.link[k]); }
static int bl_number_of(Bl *b, int64_t o, const char *k, double *x) { const int64_t v = bo_get(b, o, k); if (v < 0 || b->o->node[v].t == WJ_NULL) return 0; if (bo_num(b, v, x) && isfinite(*x)) return 1; bl_no(b, "'%s' is a number", k); return 0; }
/* the definition of a parameter; -1 and a reason: there is none */
static int64_t bl_defined(Bl *b, const char *name) { const int64_t v = name ? bo_get(b, bo_get(b, 0, "parameters"), name) : -1; if (v < 0) bl_no(b, name ? "there is no parameter '%.60s'" : "the name of a parameter is missing%s", name ? name : ""); return v; }

/* {"do": "seek", "change": NAME, "of": VALUE, "goal": 1000, "from", "to", "step", "tolerance"}: the value of a parameter for which "of" becomes the goal. min, max and step of the parameter hold if nothing is said here.
 * First to both sides, further every time, until the goal lies between two values; then between them. The nearest value is kept, whatever happens */
typedef struct { BlRuns r; const char *name; double goal, lo, hi, step, tol, end, best, near, got; uint32_t tries; char t[48]; } BlSeek;
static double sk_at(BlSeek *k, double *x) {                          /* how far from the goal; NAN: nothing can be worked out there */
    if (k->step > 0) *x = round(*x / k->step) * k->step;
    if (*x < k->lo) *x = k->lo;
    if (*x > k->hi) *x = k->hi;
    *xq_put(k->t, *x) = 0; k->r.s.n = 1; k->r.s.name[0] = k->name; k->r.s.json[0] = k->t; WJBuf w = {0}; const int rc = br_ask(&k->r, &w); free(w.p); k->tries++; if (rc) return NAN;
    const double y = k->r.s.got - k->goal; if (fabs(y) < k->near) { k->near = fabs(y); k->best = *x; k->got = k->r.s.got; } return y;
}
static void bl_seek(Bl *b, const char *ask, uint64_t n, WJBuf *out) {
    enum { TRIES = 200 }; BlSeek k; memset(&k, 0, sizeof k); const char *name = bo_str(b, 0, "change"); const int64_t p = bl_defined(b, name); double x0 = 0, a, fa, c, fc; if (p < 0) return;
    if (!bo_num(b, bo_is(b, p, WJ_OBJ) ? bo_get(b, p, "value") : p, &x0)) { bl_no(b, "the parameter '%.60s' is no number", name); return; }
    k.lo = -DBL_MAX; k.hi = DBL_MAX; const int64_t q = bo_is(b, p, WJ_OBJ) ? p : -1; (void)(bl_number_of(b, 0, "from", &k.lo) || bl_number_of(b, q, "min", &k.lo)); (void)(bl_number_of(b, 0, "to", &k.hi) || bl_number_of(b, q, "max", &k.hi)); (void)(bl_number_of(b, 0, "step", &k.step) || bl_number_of(b, q, "step", &k.step));
    if (!bl_number_of(b, 0, "goal", &k.goal)) bl_no(b, "'goal' is missing: a number");
    k.tol = 1e-9 * fmax(1, fabs(k.goal)); k.end = k.tol / 1e5; if (bl_number_of(b, 0, "tolerance", &k.tol)) k.end = k.tol;       /* it goes on to end, and tol is good enough */
    if (k.lo > k.hi) bl_no(b, "'from' is larger than 'to'");
    if (k.step < 0 || k.tol < 0) bl_no(b, "'step' and 'tolerance' are not below 0");
    if (b->bad) return;
    k.name = name; k.near = INFINITY; if (br_open(&k.r, b, ask, n)) { br_close(&k.r); return; }
    a = x0; fa = sk_at(&k, &a); c = a; fc = fa; int between = 0; const int full = k.lo > -DBL_MAX && k.hi < DBL_MAX;
    if (!b->bad && !(fabs(fa) <= k.end)) {                           /* a, fa: the last value to one side, c, fc: to the other */
        const double h0 = fmax(full ? (k.hi - k.lo) / 64 : fmax(fabs(a) * 0.01, 0.01), k.step), grow = full ? 1.3 : 2;
        struct { double x, f, h, edge; int open; } d[2] = {{a, fa, h0, k.lo, a > k.lo}, {a, fa, h0, k.hi, a < k.hi}};      /* downwards, upwards. edge: beyond it there is nothing, or nothing can be worked out */
        while (!b->bad && !between && (d[0].open || d[1].open) && k.tries < 120 && k.near > k.end) {
            const int near = fabs(d[1].f) <= fabs(d[0].f);            /* the side that comes nearer first */
            for (int z = 0; z < 2 && !between && !b->bad && k.near > k.end; z++) {
                const int up = z ? !near : near; if (!d[up].open) continue;
                double x = up ? d[1].x + d[1].h : d[0].x - d[0].h; if (up ? x >= d[1].edge : x <= d[0].edge) x = d[up].edge; const double y = sk_at(&k, &x);
                if (!isfinite(y) && isfinite(d[up].f)) { d[up].edge = x; d[up].h = fabs(x - d[up].x) / 2; if (d[up].h <= fmax(k.step, 1e-9 * fabs(x))) d[up].open = 0; continue; }      /* too far: half of the way */
                if (x == d[up].edge || !isfinite(x)) d[up].open = 0;
                if (isfinite(y) && isfinite(d[up].f) && (y < 0) != (d[up].f < 0)) { a = d[up].x; fa = d[up].f; c = x; fc = y; between = 1; }
                d[up].x = x; d[up].f = y; d[up].h *= grow; if (fabs(d[up].edge) < DBL_MAX && d[up].h > fabs(d[up].edge - x) / 2 && !full) d[up].h = fmax(fabs(d[up].edge - x) / 2, k.step);
            }
        }
        if (!between && !b->bad && !(k.step > 0) && isfinite(k.near) && k.near > k.tol) {      /* the goal is not passed, but perhaps it is touched: the place that is nearest to it */
            const double g = 0.6180339887498949; double w = fmax(fabs(k.best - x0) * 2, h0 * 2), l = fmax(k.best - w, k.lo), r = fmin(k.best + w, k.hi), x1 = r - g * (r - l), x2 = l + g * (r - l), y1 = fabs(sk_at(&k, &x1)), y2 = fabs(sk_at(&k, &x2));
            while (!b->bad && k.tries < TRIES && r - l > 1e-9 * fmax(1e-3, fabs(k.best))) { if (y1 < y2 || isnan(y2)) { r = x2; x2 = x1; y2 = y1; x1 = r - g * (r - l); y1 = fabs(sk_at(&k, &x1)); } else { l = x1; x1 = x2; y1 = y2; x2 = l + g * (r - l); y2 = fabs(sk_at(&k, &x2)); } }
        }
        int same = 0;
        while (between && !b->bad && k.near > k.end && k.tries < TRIES) {      /* a line through both, and the middle when one end stays where it is */
            const double w = fabs(c - a), eps = 4 * DBL_EPSILON * fmax(fabs(a), fabs(c)); if (w <= eps || (k.step > 0 && w <= k.step * 1.000001)) break;
            double x = same >= 2 || !isfinite(fa) || !isfinite(fc) ? a + (c - a) / 2 : a + (c - a) * (fa / (fa - fc)); const double lo = fmin(a, c), hi = fmax(a, c), in = fmax(eps / 2, k.step); if (x < lo + in) x = lo + in; if (x > hi - in) x = hi - in; if (!(x > lo && x < hi)) x = a + (c - a) / 2;
            const double y = sk_at(&k, &x); if (!isfinite(y)) break;
            if ((y < 0) == (fc < 0)) { same = same > 0 ? same + 1 : 1; c = x; fc = y; if (same > 1) fa /= 2; } else { same = 0; a = c; fa = fc; c = x; fc = y; }
        }
    }
    br_close(&k.r); if (b->bad) return; if (!isfinite(k.near)) { bl_no(b, "nothing can be worked out for '%.60s' = %s", name, k.t); return; }
    vu_s(out, "{\"parameter\":"); vu_q(out, name); vu_s(out, k.near <= k.tol ? ",\"found\":true,\"value\":" : ",\"found\":false,\"value\":"); bl_num(out, k.best); vu_s(out, ",\"result\":"); bl_num(out, k.got); char t[40]; snprintf(t, sizeof t, ",\"tries\":%u}", k.tries); vu_s(out, t);
}

/* {"do": "whatif", "rows": {"parameter", "values": [..] or "from", "to", "step"}, "columns": the same, "of": VALUE or with rows alone [VALUE, ..]}: the results for every value, or for every pair */
typedef struct { const char *name; const char **v; uint32_t n; } BlAxis;
static int bl_axis(Bl *b, const char *what, BlAxis *x) {
    const int64_t o = bo_get(b, 0, what); if (o < 0) return 0; x->name = bo_str(b, o, "parameter"); if (bl_defined(b, x->name) < 0) return -1; const int64_t l = bo_get(b, o, "values"); double from, to, step;
    if (l >= 0) {
        x->n = bo_len(b, l); x->v = (const char **)bl_get(b, (x->n + 1ull) * sizeof *x->v); for (uint32_t k = 0; k < x->n; k++) { const int64_t v = bo_at(b, l, k); if (b->o->node[v].t == WJ_OBJ || b->o->node[v].t == WJ_ARR) return bl_no(b, "'values' of '%s' are numbers and texts", what), -1; WJBuf w = {0}; wj_dump(b->o, (uint64_t)v, 0, &w); x->v[k] = bl_keep(b, &w); }
    } else if (bl_number_of(b, o, "from", &from) && bl_number_of(b, o, "to", &to) && bl_number_of(b, o, "step", &step)) {
        const double m = step != 0 ? floor((to - from) / step + 1e-9) + 1 : 0; if (!(m >= 1 && m <= 10000)) return bl_no(b, "'%s': from 1 to 10000 values", what), -1;
        x->n = (uint32_t)m; x->v = (const char **)bl_get(b, (x->n + 1ull) * sizeof *x->v); for (uint32_t k = 0; k < x->n; k++) { char t[40]; double z = from + k * step; const double near = round(z * 1e12) / 1e12; if (fabs(z) < 1000 && fabs(z - near) < 1e-13 * fmax(1, fabs(z))) z = near; *xq_put(t, z) = 0; x->v[k] = bl_dup(b, t, strlen(t)); }
    } else return bl_no(b, "'%s' needs values, or from, to and step", what), -1;
    return x->n ? 1 : (bl_no(b, "'%s' has no values", what), -1);
}
static void bl_axis_say(const BlAxis *x, WJBuf *out) { vu_s(out, "{\"parameter\":"); vu_q(out, x->name); vu_s(out, ",\"values\":["); for (uint32_t k = 0; k < x->n; k++) { if (k) vu_s(out, ","); vu_s(out, x->v[k]); } vu_s(out, "]}"); }
static void bl_whatif(Bl *b, const char *ask, uint64_t n, WJBuf *out) {
    BlAxis r, c; memset(&r, 0, sizeof r); memset(&c, 0, sizeof c); const int hr = bl_axis(b, "rows", &r), hc = hr < 0 ? -1 : bl_axis(b, "columns", &c); if (b->bad) return;
    if (hr != 1) { bl_no(b, "'rows' is missing: {\"parameter\", \"values\"}"); return; }
    if (hc && !strcmp(r.name, c.name)) { bl_no(b, "rows and columns are the same parameter"); return; }
    if (hc && bo_len(b, bo_get(b, 0, "of")) != 1) { bl_no(b, "with rows and columns 'of' is one value"); return; }
    if ((uint64_t)r.n * (hc ? c.n : 1) > 10000) { bl_no(b, "at most 10000 results"); return; }
    BlRuns k; WJBuf names = {0}, cells = {0}; if (br_open(&k, b, ask, n)) { br_close(&k); return; } k.s.names = &names; k.s.name[0] = r.name; k.s.name[1] = c.name; k.s.n = hc ? 2 : 1;
    for (uint32_t i = 0; i < r.n && !b->bad; i++) {
        vu_s(&cells, i ? "," : ""); if (hc) vu_s(&cells, "[");
        for (uint32_t j = 0; j < (hc ? c.n : 1) && !b->bad; j++) { k.s.json[0] = r.v[i]; k.s.json[1] = hc ? c.v[j] : NULL; WJBuf w = {0}; if (!br_ask(&k, &w)) { if (j) vu_s(&cells, ","); if (hc) wjb_put(&cells, w.p + 1, w.n - 2); else wjb_put(&cells, w.p, w.n); } free(w.p); }
        if (hc) vu_s(&cells, "]");
    }
    br_close(&k);
    if (!b->bad) { vu_s(out, "{\"rows\":"); bl_axis_say(&r, out); vu_s(out, ",\"columns\":"); if (hc) bl_axis_say(&c, out); else vu_s(out, "null"); vu_s(out, ",\"names\":["); wjb_put(out, names.p, names.n); vu_s(out, "],\"cells\":["); wjb_put(out, cells.p, cells.n); vu_s(out, "]}"); }
    free(names.p); free(cells.p);
}
#include "excel.c"                                                    /* the rows and formats as an Excel file */
static int bl_answer(Vdb *open, int guard, const char *options, uint64_t n, BlSet *set, WJBuf *out, char *err, size_t errlen) {
    Bl b; WJDoc o, filled; wj_init(&filled); memset(&b, 0, sizeof b); b.set = set; b.err = err; b.errlen = errlen; b.step = -1; b.o = &o; b.guard = guard; b.d = open; wj_init(&o); int rc = 0; const uint64_t was = out->n; char x[200]; if (err && errlen) *err = 0;
    const int64_t r = wj_parse(&o, (const uint8_t *)options, n); if (r != 0 || o.node[0].t != WJ_OBJ) { wj_free(&o); return vu_fail(err, errlen, VU_E_ARG, "the options are not a JSON object"); }
    bl_params(&b, &filled); if (b.bad) goto out;
    const char *d = bo_str(&b, 0, "do"), *p = bo_str(&b, 0, "path"), *tn = bo_str(&b, 0, "table"), *real = NULL; if (!d) d = "run";
    static const char *const known[] = {"catalog", "columns", "run", "check", "sql", "values", "chart", "seek", "whatif", "excel", "value"}; size_t k = 0; while (k < 11 && strcmp(known[k], d)) k++;
    if (k == 11) { bl_no(&b, "there is no '%.40s': catalog, columns, run, check, sql, values, chart, seek, whatif, excel or value", d); goto out; }
    if (!k) { bl_catalog(out); goto out; }
    if (!open && (guard & 1)) { bl_no(&b, "no file is named, or in the wrong place: beside the command"); goto out; }
    if (!open) { if (!p) { bl_no(&b, "'path' is missing"); goto out; } VdbOpt q; memset(&q, 0, sizeof q); q.read_only = 1; if ((rc = vdb_open(p, &q, &b.d, err, errlen))) goto out; }
    { const uint64_t mb = bo_count(&b, 0, "memory", k == 9 ? 6144 : 1024); vdb_limits(b.d, (mb < 16 ? 16 : mb > 1u << 20 ? 1u << 20 : mb) << 20, wk_stop_flag()); }
    if ((k == 7 || k == 8) && !set) { if (k == 7) bl_seek(&b, options, n, out); else bl_whatif(&b, options, n, out); goto out; }
    BlTab t; memset(&t, 0, sizeof t); { const int z = bl_tables(&b, b.d, tn, &t, &real); if (z) { if (z > 0) bl_no(&b, tn ? "there is no table '%.60s'" : "'table' is missing: the file has several%s", tn ? tn : ""); goto out; } }
    t.name = real; { WJBuf w = {0}; bl_f(&w, "%i", real); t.from = bl_keep(&b, &w); } b.tab = (BlTab *)bl_get(&b, sizeof t); b.tab[0] = t; b.ntab = 1; b.c = (BlCol *)bl_get(&b, t.n * sizeof *b.c); memcpy(b.c, t.c, t.n * sizeof *b.c); b.n = t.n; bl_fresh(&b, t.from);
    const int64_t tot = bl_steps_do(&b, bo_get(&b, 0, "steps")); if (b.bad) goto out;
    if (set) { bl_measure(&b, set, out); goto out; }
    switch (k) {
    case 1: vu_s(out, "{\"table\":"); vu_q(out, real); vu_s(out, ","); bl_head(&b, out); vu_s(out, "}"); break;
    case 2: bl_run(&b, 0, tot, out, 0); break;
    case 3: {                                                        /* a formula that is being typed: what is wrong with it is an answer, no error */
        const char *f = bo_str(&b, 0, "formula"); char c = 'v'; int win = 0; if (!f) { vu_s(out, "{\"ok\":true}"); break; } const char *q = NULL; const int64_t in = bo_get(&b, 0, "group");
        if (bo_flag(&b, 0, "group", 0) || in >= 0) { BlEnv v; memset(&v, 0, sizeof v); v.mode = BE_GROUP; for (uint32_t i = 0; i < bo_len(&b, in); i++) { const char *g = bo_text(&b, bo_at(&b, in, i)); const int z = g ? bl_col(b.c, b.n, g) : -1; if (z >= 0) b.c[z].win = 2; } BlNode *e = bl_parse(&b, f); if (e) q = bl_text(&b, &v, e, 'v', &c); } else q = bl_formula(&b, f, 'v', &c, &win);
        if (q) { vu_s(out, "{\"ok\":true,\"type\":"); vu_q(out, bl_cls(c)); vu_s(out, ",\"sql\":"); vu_q(out, q); vu_s(out, "}"); } else { vu_s(out, "{\"ok\":false,\"error\":"); vu_q(out, err ? err : ""); vu_s(out, ",\"at\":"); if (b.at) { char z[16]; snprintf(z, sizeof z, "%u", b.at); vu_s(out, z); } else vu_s(out, "null"); vu_s(out, "}"); b.bad = 0; if (err && errlen) *err = 0; }
        break;
    }
    case 4: bl_run(&b, 0, tot, out, 1); break;
    case 5: bl_values(&b, 0, out); break;
    case 10: {                                                       /* one formula over the whole table, as in a cell beside it */
        const char *f = bo_str(&b, 0, "formula"); if (!f) { bl_no(&b, "'formula' is missing"); break; } BlNode *e = bl_parse(&b, f); if (!e) break; bl_settle(&b);
        BlEnv v; memset(&v, 0, sizeof v); v.alone = v.cols = 1; char c = 'v'; const char *q = bl_as_list(&b, &v, e, NULL, &c); if (!q) break; WJBuf w = {0}; bl_f(&w, c == 'a' ? "SELECT xl_show(%s)" : "SELECT %s", q);
        VdbResult *r = bl_ask(&b, &w); if (!r) break; vu_s(out, "{\"type\":"); vu_q(out, c == 'a' ? "list" : bl_cls(c)); vu_s(out, ",\"value\":"); if (vdb_result_rows(r)) bl_cell(out, vdb_result_cell(r, 0, 0)); else vu_s(out, "null"); vu_s(out, "}"); vdb_result_free(r); break;
    }
    case 9: bl_excel(&b, real, out); break;
    default: bl_chart(&b, 0, out); break;
    }
out:
    if (b.bad) rc = b.bad;
    if (rc) out->n = was;
    if (b.d && !open) (void)vdb_close(b.d, x, sizeof x);
    for (struct BlMem *m = b.mem; m;) { struct BlMem *q = m->next; free(m); m = q; }
    free(b.with.p); free(b.joins.p); free(b.where.p); free(b.order.p); free(b.limit.p); wj_free(&o); wj_free(&filled); return rc;
}

/* ---------------------------------------------------------------- "sheet": NAME, a saved view (db/code/sheet.c): what the request says itself comes to what is saved */

static void sh_key(WJBuf *w, int *any, const char *k) { vu_s(w, (*any)++ ? "," : ""); vu_q(w, k); vu_s(w, ":"); }
static void sh_both(WJBuf *w, int *any, const char *k, const WJDoc *a, int64_t x, const WJDoc *b, int64_t y) {      /* two lists, one after the other */
    if (x < 0 && y < 0) return;
    sh_key(w, any, k); vu_s(w, "["); int some = 0;
    for (int z = 0; z < 2; z++) { const WJDoc *d = z ? b : a; const int64_t l = z ? y : x; if (l < 0 || d->node[l].t == WJ_NULL) continue; const int list = d->node[l].t == WJ_ARR; uint64_t at = (uint64_t)(list ? l + 1 : l); for (uint32_t i = 0; i < (list ? d->node[l].n : 1); i++, at = wj_next(d, at)) { if (some++) vu_s(w, ","); wj_dump(d, at, 0, w); } }
    vu_s(w, "]");
}
static int sh_same(const WJDoc *d, uint64_t k, const char *t) { return d->node[k].v.s.b == strlen(t) && !memcmp(d->text + d->node[k].v.s.a, t, strlen(t)); }
/* the entries of both objects; one of y takes the place of that of x. values: a definition {"value", "min", ..} of x keeps the rest of it */
static void sh_merge(WJBuf *w, int *any, const char *k, const WJDoc *a, int64_t x, const WJDoc *b, int64_t y, int values) {
    if (x < 0 && y < 0) return;
    sh_key(w, any, k); vu_s(w, "{"); int some = 0;
    for (int z = 0; z < 2; z++) {
        const WJDoc *d = z ? b : a; const int64_t o = z ? y : x; if (o < 0) continue; uint64_t *key, *val; const uint32_t n = wj_items(d, (uint64_t)o, &key, &val);
        for (uint32_t i = 0; i < n; i++) {
            char *name = vu_dup((const char *)d->text + d->node[key[i]].v.s.a, d->node[key[i]].v.s.b); const int64_t other = z ? x < 0 ? -1 : vu_get(a, x, name) : y < 0 ? -1 : vu_get(b, y, name);
            if (z && other >= 0) { free(name); continue; }            /* said already */
            free(name); vu_s(w, some++ ? "," : ""); wj_quote(d->text + d->node[key[i]].v.s.a, d->node[key[i]].v.s.b, 0, w); vu_s(w, ":");
            if (other < 0) wj_dump(d, val[i], 0, w);
            else if (values && a->node[val[i]].t == WJ_OBJ && b->node[other].t != WJ_OBJ) {
                uint64_t *k2, *v2; const uint32_t m = wj_items(a, val[i], &k2, &v2); vu_s(w, "{\"value\":"); wj_dump(b, (uint64_t)other, 0, w);
                for (uint32_t q = 0; q < m; q++) if (!sh_same(a, k2[q], "value")) { vu_s(w, ","); wj_quote(a->text + a->node[k2[q]].v.s.a, a->node[k2[q]].v.s.b, 0, w); vu_s(w, ":"); wj_dump(a, v2[q], 0, w); }
                vu_s(w, "}"); free(k2); free(v2);
            } else wj_dump(b, (uint64_t)other, 0, w);
        }
        free(key); free(val);
    }
    vu_s(w, "}");
}
static int sh_fill(Vdb *d, const WJDoc *q, const char *name, WJBuf *w, char *err, size_t errlen) {      /* the options with the sheet in them */
    WJBuf ask = {0}, is = {0}; vu_s(&ask, "{\"do\":\"get\",\"name\":"); vu_q(&ask, name); vu_s(&ask, "}"); wjb_put(&ask, "", 1); WJDoc s; wj_init(&s);
    int rc = vdb_code_sheet(d, (const char *)ask.p, &is, err, errlen); free(ask.p); int64_t top = -1, v = -1;
    if (!rc && ((top = wj_parse(&s, is.p, is.n)) < 0 || (v = vu_get(&s, top, "sheet")) < 0)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the sheet '%.60s' cannot be read", name);
    static const char *const objects[] = {"parameters", "tables"}, *const own[] = {"do", "path", "table", "database", "memory", "sheet", "steps", "formats", "parameters", "tables"}, *const asker[] = {"to", "replace", "start", "count"}; int any = 0;
    const int64_t what = vu_get(q, 0, "do"); const uint32_t mine = what >= 0 && q->node[what].t == WJ_STR && sh_same(q, (uint64_t)what, "excel") ? 4 : 2;      /* where a file is written says only whoever asks, and it has all rows */
    for (int k = 0; k < 2 && !rc; k++) for (int z = 0; z < 2 && !rc; z++) { const WJDoc *j = z ? q : &s; const int64_t o = vu_get(j, z ? 0 : v, objects[k]); if (o >= 0 && j->node[o].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "'%s' is an object", objects[k]); }
    const int64_t t = rc ? -1 : vu_get(&s, v, "tables");
    if (t >= 0) {                                                    /* a sheet may come from anywhere: only whoever asks can name files */
        uint64_t *key, *val; const uint32_t n = wj_items(&s, (uint64_t)t, &key, &val);
        for (uint32_t k = 0; k < n && !rc; k++) if (s.node[val[k]].t != WJ_OBJ || vu_get(&s, (int64_t)val[k], "path") >= 0) rc = vu_fail(err, errlen, VU_E_PERM, "the sheet '%.60s' names another file: that is only taken from the request itself", name);
        free(key); free(val);
    }
    if (!rc) {
        int64_t tab = vu_get(q, 0, "table"); const WJDoc *from = q; if (tab < 0) { tab = vu_get(&s, top, "table"); from = &s; }
        if (tab < 0 || from->node[tab].t != WJ_STR) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the table of the sheet '%.60s' is gone", name);
        else {
            vu_s(w, "{"); sh_key(w, &any, "table"); wj_dump(from, (uint64_t)tab, 0, w);
            sh_both(w, &any, "steps", &s, vu_get(&s, v, "steps"), q, vu_get(q, 0, "steps")); sh_both(w, &any, "formats", &s, vu_get(&s, v, "formats"), q, vu_get(q, 0, "formats"));
            sh_merge(w, &any, "parameters", &s, vu_get(&s, v, "parameters"), q, vu_get(q, 0, "parameters"), 1); sh_merge(w, &any, "tables", &s, t, q, vu_get(q, 0, "tables"), 0);
            for (int z = 0; z < 2; z++) {                             /* everything else: the request counts before the sheet */
                const WJDoc *j = z ? &s : q; uint64_t *key, *val; const uint32_t n = wj_items(j, (uint64_t)(z ? v : 0), &key, &val);
                for (uint32_t k = 0; k < n; k++) {
                    int skip = 0; for (size_t i = z ? 0 : 2; i < sizeof own / sizeof *own; i++) skip |= sh_same(j, key[k], own[i]) && (z || strcmp(own[i], "memory"));
                    for (uint32_t i = 0; z && i < mine; i++) skip |= sh_same(j, key[k], asker[i]);
                    if (z && !skip) { char *kn = vu_dup((const char *)j->text + j->node[key[k]].v.s.a, j->node[key[k]].v.s.b); skip = vu_get(q, 0, kn) >= 0; free(kn); }
                    if (skip) continue;
                    vu_s(w, any++ ? "," : ""); wj_quote(j->text + j->node[key[k]].v.s.a, j->node[key[k]].v.s.b, 0, w); vu_s(w, ":"); wj_dump(j, val[k], 0, w);
                }
                free(key); free(val);
            }
            vu_s(w, "}");
        }
    }
    free(is.p); wj_free(&s); return rc;
}
int vcol_blocks_at(Vdb *open, int guard, const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    WJDoc q; wj_init(&q); int64_t s; if (err && errlen) *err = 0;
    if (wj_parse(&q, (const uint8_t *)options, n) != 0 || q.node[0].t != WJ_OBJ || (s = vu_get(&q, 0, "sheet")) < 0 || q.node[s].t == WJ_NULL) { wj_free(&q); return bl_answer(open, guard, options, n, NULL, out, err, errlen); }
    char *name = q.node[s].t == WJ_STR ? vu_dup((const char *)q.text + q.node[s].v.s.a, q.node[s].v.s.b) : NULL, *path = NULL, x[200]; Vdb *d = open; int rc = VU_OK; WJBuf w = {0};
    if (!name || strlen(name) != q.node[s].v.s.b) rc = vu_fail(err, errlen, VU_E_ARG, "'sheet' is the name of a saved sheet");
    if (!rc && !d) {
        const int64_t p = vu_get(&q, 0, "path"); if ((guard & 1) || p < 0 || q.node[p].t != WJ_STR) rc = vu_fail(err, errlen, VU_E_ARG, guard & 1 ? "no file is named, or in the wrong place: beside the command" : "'path' is missing");
        else { path = vu_dup((const char *)q.text + q.node[p].v.s.a, q.node[p].v.s.b); VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; rc = vdb_open(path, &o, &d, err, errlen); }
    }
    if (!rc && !(rc = sh_fill(d, &q, name, &w, err, errlen))) { const int was = vfc_stored; vfc_stored = 1; rc = bl_answer(d, guard, (const char *)w.p, w.n, NULL, out, err, errlen); vfc_stored = was; }
    if (d && !open) (void)vdb_close(d, x, sizeof x);
    free(name); free(path); free(w.p); wj_free(&q); return rc;
}
int vcol_blocks(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) { return vcol_blocks_at(NULL, 0, options, n, out, err, errlen); }
#include "calc.c"                                                    /* CALC ..: formulas as commands of the .qvcol */
