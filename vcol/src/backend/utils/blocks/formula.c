/* formula.c: formulas as in Excel, turned into SQL. blocks.c includes it.
 *   [Amount] the column: its value in this row, or all of it where a function takes a column     [@Amount] always this row     Prices[Cost] a column of another table
 *   Amount   the same as [Amount], when the name is one word     "text"  12.5  50%  TRUE  {1,2;3,4}     + - * / ^ &  = <> < > <= >=     arguments behind , or ;
 * As in a sheet: blanks count as 0 or as "", capitals do not matter when texts are compared, and what cannot be worked out is an error, which IFERROR catches and which else gives a blank. */
#ifndef VCOL_H
typedef int vcol_block_formula_part_of_vcol_c;
#else

enum { BN_NUM = 1, BN_TEXT, BN_BOOL, BN_LIST, BN_NAME, BN_COL, BN_CALL, BN_BIN, BN_NEG, BN_PCT, BN_NONE, BN_ARG, BN_APPLY };      /* ARG: a name of a LAMBDA, row: its slot, sign: its class; APPLY: f(3), s the name or a[0] the LAMBDA */
enum { BL_DEEP = 200, BL_TALL = 400, BL_ARGS = 255, BL_LONG = 32768, BL_WALK = 5000000, BL_SPACE = 64 << 20 };      /* levels of ( ), of all operators, arguments, bytes of a formula, places looked at, bytes of SQL */
typedef struct BlNode { int op, sign, row; const char *s, *tab; struct BlNode **a; uint32_t na, at, tall; const BlFn *fn; const struct BlSh *sh; } BlNode;      /* sign of BN_BIN: + - * / ^ & = ! < > l g. row: [@name] */
/* what is known of a list: the classes of its columns (the last one stands for all that follow), how many columns there are (0: not known), their names */
typedef struct BlSh { const char *el; uint32_t n; const char *const *nm; } BlSh;
typedef struct { const char *name, *sql, *mark; char cls; int plain, win, hide; } BlCol;      /* cls: n t b d m x v; plain: a column of the table as it is; win: the SQL looks at other rows */
typedef struct { const char *name, *from; BlCol *c; uint32_t n; } BlTab;
/* tables: 0 is what the steps made so far. from, alias, joins, where, order: the query that is being put together; with: those before it */
typedef struct {
    struct BlMem { struct BlMem *next; } *mem; uint64_t used; char *err; size_t errlen; int bad; uint32_t at;
    Vdb *d; WJDoc *o; BlTab *tab; uint32_t ntab; int guard, linked;
    WJBuf with, joins, where, order, limit; uint32_t nwith, nalias, njoin; const char *spilt; const char *from, *alias; BlCol *c; uint32_t n;
    int win, sees; BlSh sh; int64_t step; const char *doing;
    struct BlPar { const char *name, *text; int64_t v; } *par; uint32_t npar; struct BlSet *set;      /* parameters: text: the value as a formula has it, v: where it stands in the options */
} Bl;
/* several runs of one request (seek, whatif): values that take the place of those in "parameters", and the files that are linked already */
typedef struct BlSet { uint32_t n; const char *name[2]; const char *json[2]; WJBuf *names; double got; char *link[64]; int nlink; } BlSet;
/* the place of a formula. let: the names it knows, each with the place where its value is read. slots: names of LAMBDAs around it; cols: [name] is a list of the whole column; agg: AND, OR and XOR take columns as a whole as well, not one row after the other; alone: there is no row */
typedef struct BlEnv { int mode; const char *alias; uint32_t tab; const struct BlLet *let; uint32_t nlet; int deep, slots, cols, alone, agg; } BlEnv;
typedef struct BlLet { const char *name; const BlNode *val; const struct BlEnv *env; } BlLet;
enum { BE_ROW, BE_IN, BE_GROUP, BE_GIN };                            /* a row; within a column of a subquery; a group; within a column of a group */

__attribute__((format(printf, 2, 3))) static int bl_no(Bl *b, const char *f, ...);
static void *bl_get(Bl *b, uint64_t n) { struct BlMem *m = (struct BlMem *)edit_xcalloc(sizeof *m + (size_t)n + 1); m->next = b->mem; b->mem = m; b->used += n; if (b->used > BL_SPACE) bl_no(b, "it becomes too large"); return m + 1; }
static char *bl_dup(Bl *b, const void *p, uint64_t n) { char *q = (char *)bl_get(b, n); if (n) memcpy(q, p, (size_t)n); return q; }
static char *bl_keep(Bl *b, WJBuf *w) {                              /* the text of a buffer, which is empty then. Too long: "", and nothing goes on */
    if (w->n > 4 << 20) { bl_no(b, "it becomes too large"); w->n = 0; }
    char *q = bl_dup(b, w->p, w->n); free(w->p); memset(w, 0, sizeof *w); return q;
}
static int bl_no(Bl *b, const char *f, ...) {      /* the first reason counts */
    if (b->bad) return 0;
    char t[400]; va_list v; va_start(v, f); vsnprintf(t, sizeof t, f, v); va_end(v);
    b->bad = b->step >= 0 ? vu_fail(b->err, b->errlen, VU_E_ARG, "step %lld (%s): %s", (long long)b->step + 1, b->doing, t) : vu_fail(b->err, b->errlen, VU_E_ARG, "%s", t);
    return 0;
}
static void bl_id(WJBuf *w, const char *t) { vu_s(w, "\""); for (; *t; t++) { if (*t == '"') vu_s(w, "\""); wjb_put(w, t, 1); } vu_s(w, "\""); }
static void bl_str(WJBuf *w, const char *t) { vu_s(w, "'"); for (; *t; t++) { if (*t == '\'') vu_s(w, "'"); wjb_put(w, t, 1); } vu_s(w, "'"); }
static void bl_f(WJBuf *w, const char *f, ...) {                     /* %s a text, %i a name in "", %q a text in '', %u a number */
    va_list v; va_start(v, f);
    for (; *f; f++) { if (*f != '%') { wjb_put(w, f, 1); continue; } switch (*++f) { case 's': vu_s(w, va_arg(v, const char *)); break; case 'i': bl_id(w, va_arg(v, const char *)); break; case 'q': bl_str(w, va_arg(v, const char *)); break; case 'u': { char t[16]; snprintf(t, sizeof t, "%u", va_arg(v, unsigned)); vu_s(w, t); break; } default: wjb_put(w, f, 1); } }
    va_end(v);
}
static int bl_col(const BlCol *c, uint32_t n, const char *name) { for (int soft = 0; soft < 2; soft++) for (uint32_t k = 0; k < n; k++) if (!c[k].hide && !(soft ? strcasecmp : strcmp)(c[k].name, name)) return (int)k; return -1; }

/* ================================================================ reading */

typedef struct { Bl *b; const char *t, *p; int deep; const char *name[64]; uint32_t nname; int naming; } BlRead;      /* name: what LET and LAMBDA have named so far, for name(..); naming: a name may stand here, not a value */
static BlNode *bl_expr(BlRead *r, int least);
static BlNode *bl_node(BlRead *r, int op) { BlNode *n = (BlNode *)bl_get(r->b, sizeof *n); n->op = op; n->at = (uint32_t)(r->p - r->t); return n; }
static BlNode *bl_wrong(BlRead *r, const char *f, const char *w) { if (!r->b->bad) { r->b->at = (uint32_t)(r->p - r->t) + 1; char t[300]; snprintf(t, sizeof t, f, w); bl_no(r->b, "%s, at place %u of the formula", t, r->b->at); } return NULL; }
static void bl_blank(BlRead *r) { while (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r') r->p++; }
static const BlFn *bl_fn(const char *name) { if (!strncasecmp(name, "_xlfn.", 6)) name += 6; if (!strncasecmp(name, "_xlws.", 6)) name += 6; for (size_t k = 0; k < sizeof bl_fns / sizeof *bl_fns; k++) if (!strcasecmp(bl_fns[k].name, name)) return &bl_fns[k]; return NULL; }
/* the beginnings of names of built-in functions (T.TEST, NORM.DIST): an add-on with such a name has no functions here (utils/addons/functions.c) */
static int vfc_taken(const char *prefix) {
    const size_t n = strlen(prefix); if (!n) return 1;
    for (size_t k = 0; k < sizeof bl_fns / sizeof *bl_fns; k++) if (!strncasecmp(bl_fns[k].name, prefix, n) && bl_fns[k].name[n] == '.') return 1;
    return !strcasecmp(prefix, "_xlfn") || !strcasecmp(prefix, "_xlws");
}
/* SHOP.PRICE: a function of an add-on, as a function of the table above whose SQL is shop.price(..). NULL: there is none, and b says why. The formula is then not accepted:
 * nothing stands in for a missing add-on (.dmp/design/addon-functions.md section 11) */
static const BlFn *bl_addon(Bl *b, const char *name) {
    const char *dot = strchr(name, '.'); char prefix[64], e[300]; int why = 0;
    if (!dot || dot == name || (size_t)(dot - name) >= sizeof prefix) return NULL;
    snprintf(prefix, sizeof prefix, "%.*s", (int)(dot - name), name);
    if (vfc_taken(prefix)) return NULL;
    const int host = vho_host(prefix);
    if (host) {                                                       /* the user's LibreOffice or ffmpeg (utils/addons/hosts): values in, one value out */
        char *nm = NULL, *me = qfa_me(b->d); VhoMay may; const int no = vho_ready(host, me, &may, e, sizeof e); free(me); vcol_addon_free(may.prog); if (no) { bl_no(b, "%s", e); return NULL; }
        if (host == 2 && strcasecmp(dot + 1, "filter")) { bl_no(b, "ffmpeg has one function here: FFMPEG.FILTER(picture or sound, filter, options)"); return NULL; }
        if (host == 1 && vcol_addon_program_check(1, dot + 1, NULL, &nm, e, sizeof e)) { bl_no(b, "%s", e); return NULL; }
        vcol_addon_free(nm);
        BlFn *g = (BlFn *)bl_get(b, sizeof *g); char *low = bl_dup(b, name, strlen(name)), *up = bl_dup(b, name, strlen(name));
        for (char *z = low; *z; z++) if (*z >= 'A' && *z <= 'Z') *z = (char)(*z + 32);
        for (char *z = up; *z; z++) if (*z >= 'a' && *z <= 'z') *z = (char)(*z - 32);
        g->name = up; g->group = "add-ons"; g->args = host == 2 ? "value:v filter:t options:t?" : "values:v..."; g->ret = 'v'; g->sql = low; g->text = host == 1 ? "a function of your LibreOffice Calc" : "a filter of your ffmpeg";
        return g;
    }
    if (vcol_addons_ready(e, sizeof e)) { bl_no(b, "%.60s needs the add-ons, and they cannot be read: %s", name, e); return NULL; }
    VcolAddonAsk ask; memset(&ask, 0, sizeof ask); vcol_addons_clock(&ask.now, &ask.offset); char *me = qfa_me(b->d); ask.account = me;
    VcolAddonFnInfo i; VcolAddonFn *f = vcol_addon_fn_find(name, &ask, &i, &why, e, sizeof e); free(me);
    if (!f) { bl_no(b, "%s", e); return NULL; }
    vcol_addon_fn_close(f);                                           /* only looked at: no process was started */
    if (i.kind != 1) { bl_no(b, "%.60s works over a whole column, and such functions of add-ons are not possible in formulas yet", name); return NULL; }
    WJBuf a = {0};
    for (uint32_t k = 0; k < i.inputs && k < 64; k++) {
        const uint8_t t = i.types[2 * k]; const char c = t == VFC_TEXT ? 't' : t <= VFC_DECIMAL ? 'n' : 'v';
        char one[40]; snprintf(one, sizeof one, "%sx%u:%c%s", k ? " " : "", k + 1, c, (i.flags[k] & 1) ? "?" : i.most == UINT32_MAX && k + 1 == i.inputs ? "..." : "");
        vu_s(&a, one);
    }
    wjb_put(&a, "", 1);
    BlFn *g = (BlFn *)bl_get(b, sizeof *g); char *low = bl_dup(b, name, strlen(name));
    for (char *z = low; *z; z++) if (*z >= 'A' && *z <= 'Z') *z = (char)(*z + 32);
    char *up = bl_dup(b, name, strlen(name)); for (char *z = up; *z; z++) if (*z >= 'a' && *z <= 'z') *z = (char)(*z - 32);
    g->name = up; g->group = "add-ons"; g->args = bl_dup(b, a.p, a.n); free(a.p);
    g->ret = i.result == VFC_TEXT ? 't' : i.result <= VFC_DECIMAL ? 'n' : 'v'; g->sql = low; g->text = "a function of an add-on";
    return g;
}
static int bl_wordy(int c) { return c == '_' || c == '.' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c >= 128; }
/* what stands in [ ]: a name, with ' before a sign that would else mean something, as Excel writes it */
static char *bl_inside(BlRead *r, int *row) {
    int twice = 0; WJBuf w = {0}; r->p++; if (*r->p == '@') { *row = 1; r->p++; }
    if (*r->p == '[') { twice = 1; r->p++; }
    for (; *r->p && *r->p != ']'; r->p++) { if (*r->p == '\'' && r->p[1] && strchr("[]#'@", r->p[1])) r->p++; wjb_put(&w, r->p, 1); }
    if (*r->p != ']' || (twice && r->p[1] != ']')) { free(w.p); return (char *)bl_wrong(r, "a ] is missing%s", ""); }
    r->p += twice ? 2 : 1; return bl_keep(r->b, &w);
}
static int bl_tall(BlRead *r, BlNode *n) { for (uint32_t k = 0; k < n->na; k++) if (n->a[k]->tall >= n->tall) n->tall = n->a[k]->tall + 1; if (n->tall > BL_TALL) bl_wrong(r, "the formula is too deep%s", ""); return n->tall <= BL_TALL; }
static BlNode *bl_curly(BlRead *r) {                                  /* {1,2;3,4} -> [[1,2],[3,4]], {1,2} -> [1,2] */
    WJBuf w = {0}; int lines = 0; BlNode *n = bl_node(r, BN_LIST); r->p++; vu_s(&w, "[");
    for (;;) {
        bl_blank(r);
        if (*r->p == '"') { WJBuf t = {0}; for (r->p++; *r->p && (*r->p != '"' || r->p[1] == '"'); r->p++) { if (*r->p == '"') r->p++; wjb_put(&t, r->p, 1); } if (!*r->p) { free(t.p); free(w.p); return bl_wrong(r, "a \" is missing%s", ""); } r->p++; wj_quote(t.p, t.n, 0, &w); free(t.p); }
        else if (!strncasecmp(r->p, "true", 4)) { vu_s(&w, "true"); r->p += 4; } else if (!strncasecmp(r->p, "false", 5)) { vu_s(&w, "false"); r->p += 5; }
        else { char *e; const double v = strtod(r->p, &e); if (e == r->p || !isfinite(v)) { free(w.p); return bl_wrong(r, "a list holds numbers, texts, TRUE and FALSE%s", ""); } char t[40]; *xq_put(t, v) = 0; vu_s(&w, t); r->p = e; }
        bl_blank(r); if (*r->p == ',' ) { vu_s(&w, ","); r->p++; continue; } if (*r->p == ';') { vu_s(&w, "],["); lines = 1; r->p++; continue; } if (*r->p == '}') { r->p++; break; } free(w.p); return bl_wrong(r, "a } is missing%s", "");
    }
    vu_s(&w, "]"); char *t = bl_keep(r->b, &w); if (lines) { WJBuf q = {0}; bl_f(&q, "[%s]", t); t = bl_keep(r->b, &q); }
    n->s = t; return n;
}
static const struct BlPar *bl_par(const Bl *b, const char *name) { for (int soft = 0; soft < 2; soft++) for (uint32_t k = 0; k < b->npar; k++) if (!(soft ? strcasecmp : strcmp)(b->par[k].name, name)) return &b->par[k]; return NULL; }
static int bl_given(BlRead *r, BlNode *n, BlNode *first) {            /* the arguments behind a ( ; first: what is called stands before them */
    BlNode *a[BL_ARGS + 1]; uint32_t k = 0; const uint32_t names = r->nname; if (first) a[k++] = first;
    r->p++; bl_blank(r);
    if (*r->p == ')') r->p++;
    else for (;;) {
        bl_blank(r); if (k == BL_ARGS) return bl_wrong(r, "too many arguments%s", ""), 0;
        if (*r->p == ',' || *r->p == ';' || *r->p == ')') a[k] = bl_node(r, BN_NONE); else { r->naming = n->fn && (!strcmp(n->fn->name, "LAMBDA") || (!strcmp(n->fn->name, "LET") && !(k & 1))); if (!(a[k] = bl_expr(r, 0))) return 0; }
        if (n->fn && r->nname < 64 && a[k]->s && ((a[k]->op == BN_NAME && (!strcmp(n->fn->name, "LAMBDA") || (!strcmp(n->fn->name, "LET") && !(k & 1)))) || (a[k]->op == BN_COL && !strcmp(n->fn->name, "LAMBDA")))) r->name[r->nname++] = a[k]->s;
        k++; bl_blank(r); if (*r->p == ',' || *r->p == ';') { r->p++; continue; } if (*r->p == ')') { r->p++; break; } return bl_wrong(r, *r->p ? "a , or ) was expected, not '%.8s'" : "a ) is missing%s", *r->p ? r->p : ""), 0;
    }
    r->nname = names; n->na = k; n->a = (BlNode **)bl_get(r->b, k * sizeof *a); memcpy(n->a, a, k * sizeof *a); return bl_tall(r, n);
}
static BlNode *bl_atom(BlRead *r) {
    const int naming = r->naming; r->naming = 0;
    bl_blank(r); BlNode *n; const char c = *r->p;
    if (++r->deep > BL_DEEP) return bl_wrong(r, "the formula is too deep%s", "");
    if (c == '(') { r->p++; if (!(n = bl_expr(r, 0))) return NULL; bl_blank(r); if (*r->p != ')') return bl_wrong(r, "a ) is missing%s", ""); r->p++; goto done; }
    if (c == '-' || c == '+') { n = bl_node(r, BN_NEG); r->p++; BlNode *x = bl_atom(r); if (!x) return NULL; if (c == '+') { n = x; goto done; } n->a = (BlNode **)bl_get(r->b, sizeof x); n->a[0] = x; n->na = 1; if (!bl_tall(r, n)) return NULL; goto done; }
    if (c == '{') { n = bl_curly(r); goto done; }
    if (c == '"') { n = bl_node(r, BN_TEXT); WJBuf t = {0}; for (r->p++; *r->p && (*r->p != '"' || r->p[1] == '"'); r->p++) { if (*r->p == '"') r->p++; wjb_put(&t, r->p, 1); } if (!*r->p) { free(t.p); return bl_wrong(r, "a \" is missing%s", ""); } r->p++; n->s = bl_keep(r->b, &t); goto done; }
    if ((c >= '0' && c <= '9') || (c == '.' && r->p[1] >= '0' && r->p[1] <= '9')) {
        n = bl_node(r, BN_NUM); const char *q = r->p; while (*q >= '0' && *q <= '9') q++; if (*q == '.') for (q++; *q >= '0' && *q <= '9'; q++) {} int e = 0;
        if ((*q | 32) == 'e' && ((q[1] >= '0' && q[1] <= '9') || ((q[1] == '+' || q[1] == '-') && q[2] >= '0' && q[2] <= '9'))) { e = 1; q += 2; while (*q >= '0' && *q <= '9') q++; }
        if (bl_wordy((uint8_t)*q)) return bl_wrong(r, "a number goes on with a letter%s", "");
        char *t = bl_dup(r->b, r->p, (uint64_t)(q - r->p)); if (*t == '.' || t[strlen(t) - 1] == '.' || e || strlen(t) > (strchr(t, '.') ? 12 : 30)) { char z[40]; *xq_put(z, strtod(t, NULL)) = 0; WJBuf w = {0}; bl_f(&w, "(%s)::double precision", z); t = bl_keep(r->b, &w); }
        n->s = t; r->p = q; goto done;
    }
    if (c == '[') { n = bl_node(r, BN_COL); if (!(n->s = bl_inside(r, &n->row))) return NULL; goto done; }
    if (c == '#') return bl_wrong(r, "errors such as #N/A are written NA()%s", "");
    const char *q = r->p; char *name;
    if (c == '\'') { for (q++; *q && (*q != '\'' || q[1] == '\''); q++) if (*q == '\'') q++; if (!*q) return bl_wrong(r, "a ' is missing%s", ""); name = bl_dup(r->b, r->p + 1, (uint64_t)(q - r->p - 1)); q++; }      /* 'my table'[column] */
    else { while (bl_wordy((uint8_t)*q)) q++; if (q == r->p) return bl_wrong(r, *q ? "'%.8s' was not expected" : "something is missing at the end%s", *q ? r->p : ""); name = bl_dup(r->b, r->p, (uint64_t)(q - r->p)); }
    n = bl_node(r, BN_NAME); n->s = name; r->p = q;
    if (*q == '!' || *q == '$' || *q == ':') return bl_wrong(r, "cells such as A1 are not known here, only columns: [name]%s", "");
    if (*q == '[') { n->op = BN_COL; n->tab = name; if (!(n->s = bl_inside(r, &n->row))) return NULL; if (!strcasecmp(n->s, "#All") || !strcasecmp(n->s, "#Data")) { n->op = BN_NAME; n->s = name; n->tab = NULL; } goto done; }
    bl_blank(r);
    if (*r->p != '(') { if (!strcasecmp(name, "TRUE") || !strcasecmp(name, "FALSE")) { n->op = BN_BOOL; n->row = (*name | 32) == 't'; goto done; }
        const struct BlPar *v = c == '\'' || (naming && (*r->p == ',' || *r->p == ';')) ? NULL : bl_par(r->b, name); for (uint32_t k = 0; k < r->nname; k++) if (!strcasecmp(r->name[k], name)) v = NULL;      /* the name nearest to it counts, not the parameter */
        if (v) { BlRead in; memset(&in, 0, sizeof in); in.b = r->b; in.t = in.p = v->text; in.deep = r->deep; const uint32_t at = n->at; if (!(n = bl_atom(&in))) return NULL; n->at = at; } goto done; }
    n->op = BN_CALL; for (uint32_t k = 0; k < r->nname; k++) if (!strcasecmp(r->name[k], name)) { n->op = BN_APPLY; break; }
    if (n->op == BN_CALL && !(n->fn = bl_fn(name)) && !(n->fn = bl_addon(r->b, name))) {
        char up[70]; snprintf(up, sizeof up, " %.60s ", !strncasecmp(name, "_xlfn.", 6) ? name + 6 : name); for (char *z = up; *z; z++) if (*z >= 'a' && *z <= 'z') *z = (char)(*z - 32);
        r->p -= strlen(name); for (size_t k = 0; k < sizeof bl_not / sizeof *bl_not; k++) if (strstr(bl_not[k].names, up)) { char t[300]; snprintf(t, sizeof t, "%.60s is not for tables: %s", name, bl_not[k].use); return bl_wrong(r, "%s", t); }
        return bl_wrong(r, "there is no function %.60s", name);
    }
    if (!bl_given(r, n, NULL)) return NULL;
    while (n->op == BN_APPLY || (n->fn && !strcmp(n->fn->name, "LAMBDA"))) { bl_blank(r); if (*r->p != '(') break; BlNode *x = bl_node(r, BN_APPLY); if (!bl_given(r, x, n)) return NULL; n = x; }
done:
    bl_blank(r); while (n && *r->p == '%') { BlNode *p = bl_node(r, BN_PCT); p->a = (BlNode **)bl_get(r->b, sizeof n); p->a[0] = n; p->na = 1; if (!bl_tall(r, p)) return NULL; n = p; r->p++; bl_blank(r); }
    r->deep--; return n;
}
static BlNode *bl_expr(BlRead *r, int least) {                       /* 1 comparing, 2 &, 3 + -, 4 * /, 5 ^ : all from the left */
    BlNode *x = bl_atom(r); if (!x) return NULL;
    for (;;) {
        bl_blank(r); const char c = *r->p, e = c ? r->p[1] : 0; int s = 0, by = 0, len = 1;
        switch (c) { case '=': s = '='; by = 1; break; case '<': by = 1; s = e == '>' ? '!' : e == '=' ? 'l' : '<'; len = s == '<' ? 1 : 2; break; case '>': by = 1; s = e == '=' ? 'g' : '>'; len = s == '>' ? 1 : 2; break; case '&': s = '&'; by = 2; break; case '+': case '-': s = c; by = 3; break; case '*': case '/': s = c; by = 4; break; case '^': s = c; by = 5; break; }
        if (!by || by <= least) return x;
        BlNode *n = bl_node(r, BN_BIN), *y; r->p += len; if (!(y = bl_expr(r, by))) return NULL;
        n->sign = s; n->a = (BlNode **)bl_get(r->b, 2 * sizeof x); n->a[0] = x; n->a[1] = y; n->na = 2; if (!bl_tall(r, n)) return NULL; x = n;
    }
}
static _Thread_local uint64_t bl_walked;                              /* names of LET stand for whole parts: how much was looked at for one formula */
static BlNode *bl_parse(Bl *b, const char *t) { bl_walked = 0; if (strlen(t) > BL_LONG) { bl_no(b, "the formula is longer than %d bytes", BL_LONG); return NULL; } BlRead r; memset(&r, 0, sizeof r); r.b = b; r.t = r.p = t; bl_blank(&r); if (*r.p == '=') r.p++; BlNode *n = bl_expr(&r, 0); if (!n) return NULL; if (*r.p) return bl_wrong(&r, "'%.8s' was not expected", r.p); return n; }

/* ================================================================ what a formula speaks of */

/* argument k of a function: its type; 0: there is none. *def: what stands for it when it is left out, "": it may be missing, NULL: it is needed */
static char bl_arg(const BlFn *f, uint32_t k, const char **def) {
    struct { const char *p; uint32_t n; } q[16]; uint32_t n = 0, from = 0, by = 0; *def = NULL;
    for (const char *p = f->args; *p && n < 16;) { q[n].p = p; int in = 0; for (; *p && (*p != ' ' || in); p++) if (*p == '\'') in = !in; q[n].n = (uint32_t)(p - q[n].p); const char *e = p - (p[-1] == '2'); if (e - q[n].p > 3 && !strncmp(e - 3, "...", 3)) { by = p[-1] == '2' ? 2 : 1; from = n + 1 - by; } n++; while (*p == ' ') p++; }
    if (!n) return 0;
    uint32_t i = k; if (k >= n) { if (by) i = from + (k - from) % by; else if (f->args[strlen(f->args) - 1] == 'l') i = n - 1; else return 0; *def = ""; }      /* a function of one column also takes several values */
    const char *c = strchr(q[i].p, ':'), *e = q[i].p + q[i].n; if (c[2] == '=') { static _Thread_local char t[80]; snprintf(t, sizeof t, "%.*s", (int)(e - c - 3), c + 3); *def = t; } else if (c[2] == '?') *def = "";
    return c[1];
}
static const BlLet *bl_let(const BlEnv *v, const char *name) { for (uint32_t i = v->nlet; i-- > 0;) if (!strcasecmp(v->let[i].name, name)) return &v->let[i]; return NULL; }
static BlEnv bl_at(const BlEnv *v, const BlLet *l) { BlEnv e = *v; e.let = l->env->let; e.nlet = l->env->nlet; return e; }      /* the same place, with the names that the value of l knows */
static int bl_name_is(const BlNode *n, const char *t) { return n->op == BN_CALL && n->fn && !strcmp(n->fn->name, t); }
static BlEnv bl_more(Bl *b, const BlEnv *v, uint32_t n) { BlEnv e = *v; BlLet *l = (BlLet *)bl_get(b, (v->nlet + n + 1ull) * sizeof *l); if (v->nlet) memcpy(l, v->let, v->nlet * sizeof *l); e.let = l; return e; }      /* room for n names more */
static void bl_bind(Bl *b, BlEnv *e, const char *name, const BlNode *val, const BlEnv *env) { BlEnv *q = (BlEnv *)bl_get(b, sizeof *q); *q = *env; BlLet *l = (BlLet *)(uintptr_t)&e->let[e->nlet]; l->name = name; l->val = val; l->env = q; e->nlet++; }
static BlNode *bl_slot(Bl *b, int slot, char cls, const BlSh *sh) { BlNode *n = (BlNode *)bl_get(b, sizeof *n); n->op = BN_ARG; n->row = slot; n->sign = cls; n->tall = 1; if (sh) { BlSh *q = (BlSh *)bl_get(b, sizeof *q); *q = *sh; n->sh = q; } return n; }
static const char *bl_param(const BlNode *n) { return n->op == BN_NAME || (n->op == BN_COL && !n->tab) ? n->s : NULL; }
/* LET and LAMBDA: the last argument, and the place with the names before it. The names of a LAMBDA stand for one value each */
static const BlNode *bl_inside_of(Bl *b, const BlNode *n, const BlEnv *v, BlEnv *e) {
    const int let = bl_name_is(n, "LET"); if (!n->na || (!let && !bl_name_is(n, "LAMBDA")) || (let && !(n->na & 1))) return NULL;
    *e = bl_more(b, v, n->na);
    for (uint32_t k = 0; k + 1 < n->na; k += 1u + (uint32_t)let) { const char *t = bl_param(n->a[k]); if (!t) return NULL; if (let) { const BlEnv was = *e; bl_bind(b, e, t, n->a[k + 1], &was); } else bl_bind(b, e, t, bl_slot(b, 0, 'v', NULL), v); }
    return n->a[n->na - 1];
}
static const BlNode *bl_called(Bl *b, const BlNode *n, const BlEnv *v, BlEnv *e);
static int bl_all_of(const BlNode *n, const BlEnv *v) { return v->agg && (bl_name_is(n, "AND") || bl_name_is(n, "OR") || bl_name_is(n, "XOR")); }
enum { BR_ALL = 1, BR_ROW = 2 };                                     /* BR_ALL: a column that no function has taken as a whole yet; BR_ROW: this row */
static int bl_refs(Bl *b, const BlNode *n, const BlEnv *v) {
    int r = 0; const char *def; BlEnv e; const BlNode *x; if (++bl_walked > BL_WALK || b->bad) return 0;
    if (n->op == BN_COL) return n->row ? BR_ROW : BR_ALL;
    if (n->op == BN_ARG) return 0;
    if (n->op == BN_NAME) { const BlLet *l = bl_let(v, n->s); if (!l) return BR_ALL; e = bl_at(v, l); return bl_refs(b, l->val, &e); }
    if (n->op == BN_CALL && n->fn && !strcmp(n->fn->sql, "!ROW")) return BR_ROW;
    if ((x = bl_inside_of(b, n, v, &e)) || (x = bl_called(b, n, v, &e))) return bl_refs(b, x, &e);
    for (uint32_t i = 0; i < n->na; i++) { const char t = n->op == BN_CALL && n->fn ? bl_arg(n->fn, i, &def) : 0; if (t == 'f' && n->a[i]->op == BN_NAME && !bl_let(v, n->a[i]->s)) continue; int z = bl_refs(b, n->a[i], v); if ((t && strchr("rla", t)) || bl_all_of(n, v)) z &= ~BR_ALL; r |= z; }
    return r;
}
static int bl_takes(Bl *b, const BlNode *n, const BlEnv *v) {        /* a function in it takes a whole column */
    const char *def; BlEnv e; const BlNode *x; if (++bl_walked > BL_WALK || b->bad) return 0;
    if (n->op == BN_NAME) { const BlLet *l = bl_let(v, n->s); if (l) { e = bl_at(v, l); return bl_takes(b, l->val, &e); } }
    if ((x = bl_inside_of(b, n, v, &e)) || (x = bl_called(b, n, v, &e))) { if (bl_takes(b, x, &e)) return 1; if (n->op != BN_APPLY) return 0; }
    for (uint32_t i = 0; i < n->na; i++) { const char t = n->op == BN_CALL && n->fn ? bl_arg(n->fn, i, &def) : 0; if (t == 'f' && n->a[i]->op == BN_NAME) continue; if (((t && strchr("rla", t)) || bl_all_of(n, v)) && (bl_refs(b, n->a[i], v) & BR_ALL)) return 1; if (bl_takes(b, n->a[i], v)) return 1; }
    return 0;
}
/* functions that look at lists themselves; the others work on one value after the other when a list stands where one value belongs */
static int bl_own(const char *h) { static const char no[] = " IF IFS SWITCH CHOOSE IFERROR IFNA AND OR XOR TYPE LET LAMBDA ISOMITTED ARRAYTOTEXT "; char t[40]; snprintf(t, sizeof t, " %.30s ", h); return strstr(no, t) != NULL; }
static int bl_lists(Bl *b, const BlNode *n, const BlEnv *v);
static int bl_fits(Bl *b, const BlNode *n, const BlEnv *v) {         /* TREND and GROWTH beyond one value of one variable: 1 a value, 2 a list */
    if (!bl_name_is(n, "TREND") && !bl_name_is(n, "GROWTH")) return 0;
    BlEnv e = *v; e.cols = 0; if (n->na < 3 || n->a[2]->op == BN_NONE) return 2;
    if (bl_lists(b, n->a[1], &e) && bl_lists(b, n->a[2], v)) return 2;
    return n->na > 3 || n->a[1]->op == BN_NONE ? bl_lists(b, n->a[2], v) ? 2 : 1 : 0;
}
static int bl_lifts(Bl *b, const BlNode *n, const BlEnv *v) {        /* is it worked out for every cell of a list? */
    const char *def; if (n->op == BN_BIN || n->op == BN_NEG || n->op == BN_PCT) { for (uint32_t k = 0; k < n->na; k++) if (bl_lists(b, n->a[k], v)) return 1; return 0; }
    if (n->op != BN_CALL || !n->fn) return 0;
    const char *h = n->fn->name; if (n->fn->ret == 'a' || bl_fits(b, n, v)) return 0;      /* what gives a list takes one value where one belongs */
    if (!strcmp(h, "IF") || !strcmp(h, "CHOOSE") || !strcmp(h, "SWITCH")) return n->na && bl_lists(b, n->a[0], v);
    if (!strcmp(h, "IFS")) { for (uint32_t k = 0; k < n->na; k += 2) if (bl_lists(b, n->a[k], v)) return 1; return 0; }
    if (!strcmp(h, "IFERROR") || !strcmp(h, "IFNA")) return n->na == 2 && bl_lists(b, n->a[0], v) && !bl_lists(b, n->a[1], v);
    if (bl_own(h)) return 0;
    for (uint32_t k = 0; k < n->na; k++) { const char t = bl_arg(n->fn, k, &def); if (t && strchr("ntbdmv", t) && bl_lists(b, n->a[k], v)) return 1; }
    return 0;
}
static int bl_lists(Bl *b, const BlNode *n, const BlEnv *v) {        /* does it give a list? */
    BlEnv e; const BlNode *x; if (++bl_walked > BL_WALK || b->bad) return 0;
    if (n->op == BN_LIST) return 1;
    if (n->op == BN_ARG) return n->sign == 'a';
    if (n->op == BN_COL) return v->cols && !n->row;
    if (n->op == BN_NAME) { const BlLet *l = bl_let(v, n->s); if (!l) return v->cols; e = bl_at(v, l); return bl_lists(b, l->val, &e); }
    if (bl_name_is(n, "LAMBDA")) return 0;
    if ((x = bl_inside_of(b, n, v, &e)) || (x = bl_called(b, n, v, &e))) return bl_lists(b, x, &e);
    if (n->op == BN_CALL && n->fn) {
        const char *h = n->fn->name; if (n->fn->ret == 'a' || bl_fits(b, n, v) == 2) return 1;
        if (!strcmp(h, "IF") || !strcmp(h, "IFS") || !strcmp(h, "SWITCH") || !strcmp(h, "CHOOSE") || !strcmp(h, "IFERROR") || !strcmp(h, "IFNA")) { for (uint32_t k = 0; k < n->na; k++) if (bl_lists(b, n->a[k], v)) return 1; return 0; }
        if (!strcmp(h, "REDUCE")) { if (n->na != 3) return 0; if (bl_lists(b, n->a[0], v)) return 1; const BlNode *f = n->a[2]; return bl_name_is(f, "LAMBDA") && (x = bl_inside_of(b, f, v, &e)) && bl_lists(b, x, &e); }
        if (!strcmp(h, "INDEX") && n->na > 1) for (uint32_t k = 1; k < n->na && k < 3; k++) if (n->a[k]->op == BN_NONE || (n->a[k]->op == BN_NUM && !strcmp(n->a[k]->s, "0"))) return 1;
        if (!strcmp(h, "XLOOKUP") && n->na > 2 && bl_name_is(n->a[2], "HSTACK")) return 1;
    }
    return bl_lifts(b, n, v);
}
static int bl_wide(Bl *b, const BlNode *n, const BlEnv *v) { BlEnv e = *v; e.cols = 0; return (bl_refs(b, n, &e) & BR_ALL) || bl_lists(b, n, &e); }      /* a function over many values finds many here */
/* f(3): what stands in the LAMBDA of that name, and the place with its names. NULL: n is no such call */
static const BlNode *bl_lambda(const BlNode *n, const BlEnv *v, BlEnv *at) { BlEnv e = *v; for (int k = 0; k < 64 && n; k++) { if (bl_name_is(n, "LAMBDA")) { *at = e; return n->na ? n : NULL; } if (n->op != BN_NAME) return NULL; const BlLet *l = bl_let(&e, n->s); if (!l) return NULL; e = bl_at(&e, l); n = l->val; } return NULL; }
static const BlNode *bl_called(Bl *b, const BlNode *n, const BlEnv *v, BlEnv *e) {
    if (n->op != BN_APPLY) return NULL;
    BlNode me; BlEnv at; memset(&me, 0, sizeof me); me.op = BN_NAME; me.s = n->s; const BlNode *f = bl_lambda(n->s ? &me : n->a[0], v, &at); const uint32_t from = n->s ? 0 : 1; if (!f || n->na - from > f->na - 1) return NULL;
    *e = bl_more(b, &at, f->na); for (uint32_t k = 0; k + 1 < f->na; k++) { const char *t = bl_param(f->a[k]); if (!t) return NULL; BlNode *none = NULL; if (k + from >= n->na) { none = (BlNode *)bl_get(b, sizeof *none); none->op = BN_NONE; } bl_bind(b, e, t, none ? none : n->a[k + from], v); }
    return f->a[f->na - 1];
}
static int bl_uses(const Bl *b, const BlNode *n, int (*what)(const BlCol *)) {      /* it names a column of the state for which this holds */
    if ((n->op == BN_COL && (!n->tab || !strcasecmp(n->tab, b->tab[0].name))) || n->op == BN_NAME) { const int k = bl_col(b->c, b->n, n->s); if (k >= 0 && what(&b->c[k])) return 1; }
    for (uint32_t i = 0; i < n->na; i++) if (bl_uses(b, n->a[i], what)) return 1;
    return 0;
}
static int bl_is_made(const BlCol *c) { return !c->plain; }
static int bl_table(Bl *b, const char *name);
/* the table that the columns in n belong to: 0 this one, else its number, -1: none is named, -2: several */
static int bl_whose(Bl *b, const BlNode *n, const BlEnv *v) {
    int r = -1; BlEnv e; const BlNode *x; if (++bl_walked > BL_WALK || b->bad || n->op == BN_ARG) return -1;
    if (n->op == BN_COL) return n->row ? -1 : n->tab ? bl_table(b, n->tab) : 0;
    if (n->op == BN_NAME) { const BlLet *l = bl_let(v, n->s); if (l) { e = bl_at(v, l); return bl_whose(b, l->val, &e); } if (bl_col(b->c, b->n, n->s) >= 0) return 0; return bl_table(b, n->s); }
    if ((x = bl_inside_of(b, n, v, &e)) || (x = bl_called(b, n, v, &e))) return bl_whose(b, x, &e);
    for (uint32_t i = 0; i < n->na; i++) {                            /* what another function takes as a whole is its own business */
        const char *def; const char t = n->op == BN_CALL && n->fn ? bl_arg(n->fn, i, &def) : 0; if (t && strchr("rlaf", t)) continue;
        const int z = bl_whose(b, n->a[i], v); if (z == -1) continue; if (r != -1 && r != z) return -2; r = z;
    }
    return r;
}

/* ================================================================ writing SQL */

static char bl_put(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w);
static char bl_arr(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w);
static void bl_kind(Bl *b, const char *el, uint32_t n, const char *const *nm) { b->sh.el = el && *el ? el : "v"; b->sh.n = n; b->sh.nm = nm; }      /* what is known of the list that was just written */
static char bl_cell_of(const BlSh *s) { for (const char *p = s->el; *p; p++) if (*p != *s->el) return 'v'; return *s->el == 'x' || *s->el == 'a' ? 'v' : *s->el; }      /* the class of any of its cells */
static char bl_nth_of(const BlSh *s, uint32_t k) { const size_t n = strlen(s->el); const char c = s->el[k < n ? k : n - 1]; return c == 'x' || c == 'a' ? 'v' : c; }
static const char *bl_el(Bl *b, char c) { return bl_dup(b, &c, 1); }
static char bl_ref(Bl *b, const BlEnv *v, const BlNode *n, const char *name, WJBuf *w) {      /* a column */
    int tab = 0;
    if (n->tab && (tab = bl_table(b, n->tab)) < 0) { bl_no(b, "there is no table '%.60s'", n->tab); return 0; }
    if (v->mode == BE_IN && !n->row) {
        if ((uint32_t)tab != v->tab) { if (n->tab || v->tab) tab = (int)v->tab; }
        const BlTab *t = &b->tab[v->tab]; const BlCol *c = v->tab ? t->c : b->c; const uint32_t many = v->tab ? t->n : b->n; const int k = bl_col(c, many, name);
        if (k < 0) { bl_no(b, "the table '%.60s' has no column '%.60s'", t->name, name); return 0; }
        bl_f(w, "%s.%i", v->alias, c[k].name); return c[k].cls;
    }
    if (v->alone) { bl_no(b, "there is no row here: [%.60s] stands for the whole column, [@%.60s] cannot be used", name, name); return 0; }
    if (tab) { bl_no(b, "%.60s[%.60s] has many rows: take one with XLOOKUP, or all with a function such as SUM", n->tab, name); return 0; }
    const int k = bl_col(b->c, b->n, name); if (k < 0) { bl_no(b, "there is no column '%.60s'", name); return 0; }
    if (v->mode == BE_GROUP) { if (b->c[k].win != 2) { bl_no(b, "in a group '%.60s' has many values: use a function such as SUM, or group by it", name); return 0; } }
    else if (b->c[k].win == 1) b->win = 1;
    vu_s(w, b->c[k].sql); return b->c[k].cls;
}
static int bl_plainref(const BlNode *n) { return n->op == BN_COL || n->op == BN_NAME || n->op == BN_ARG; }
/* x, which is n worked out as class c, as something of type ty */
static char bl_turn(const BlNode *n, const char *x, char c, char ty, WJBuf *w) {
    const int may = bl_plainref(n); char r = ty;
    switch (ty) {
    case 'n': bl_f(w, c == 'n' ? may ? "coalesce(%s, 0)" : "%s" : c == 't' ? may ? "xl_value(coalesce(%s, 0))" : "xl_value(%s)" : c == 'b' ? "(%s)::int" : c == 'd' ? "(%s - date '1899-12-30')" : c == 'm' ? "(extract(epoch from %s - timestamp '1899-12-30') / 86400)::double precision" : c == 'x' ? "%s" : "xl_value(coalesce(%s, 0))", x); break;
    case 't': bl_f(w, c == 't' ? may ? "coalesce(%s, '')" : "%s" : c == 'x' ? "(%s)::text" : "xl_general(%s)", x); break;
    case 'b': bl_f(w, c == 'b' ? may ? "coalesce(%s, false)" : "%s" : c == 'n' ? "(coalesce(%s, 0) <> 0)" : c == 't' ? "(xl_value(%s) <> 0)" : c == 'v' ? "(xl_n(%s) <> 0)" : "(%s IS NOT NULL)", x); break;
    case 'd': bl_f(w, c == 'd' ? "%s" : c == 'm' ? "(%s)::date" : c == 'n' ? "(date '1899-12-30' + floor(%s)::int)" : "xl_datevalue(%s)", x); break;
    case 'm': bl_f(w, c == 'd' || c == 'm' || c == 'v' ? "%s" : c == 'n' ? "(timestamp '1899-12-30' + (%s) * interval '1 day')" : "(%s)::timestamp", x); break;
    default: vu_s(w, x); r = c; break;
    }
    return r;
}
static char bl_braces(Bl *b, const BlNode *n, WJBuf *w) {             /* {1,2;3,4} as a list; {1,2} is one row */
    WJBuf q = {0}; int text = 0, num = 0, yes = 0; bl_f(&q, n->s[1] == '[' ? "%s" : "[%s]", n->s); bl_f(w, "(%q)::json", bl_keep(b, &q));
    for (const char *p = n->s; *p; p++) {
        if (*p == '"') { text = 1; for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++; if (!*p) break; }
        else if (*p == 't' || *p == 'f') { yes = 1; while (p[1] >= 'a') p++; } else if (*p >= '0' && *p <= '9') num = 1;
    }
    bl_kind(b, text + num + yes > 1 ? "v" : text ? "t" : yes ? "b" : "n", 0, NULL); return 'a';
}
static char bl_apply(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w);
static int bl_whole(const BlNode *n, int64_t *v);
static const char *bl_source(Bl *b, uint32_t tab, const char **alias);
/* n as something of type ty */
static char bl_as(Bl *b, const BlEnv *v, const BlNode *n, char ty, WJBuf *w) {
    WJBuf q = {0}; if (n->op == BN_NONE) { vu_s(w, ty == 'n' ? "0" : ty == 't' ? "''" : ty == 'b' ? "false" : "NULL"); return ty; }
    if (n->op == BN_LIST && ty == 'x') { bl_f(w, "(%q)::json", n->s); return 'x'; }
    char c = bl_put(b, v, n, &q); if (!c) { free(q.p); return 0; }
    if (c == 'a' && ty == 'x') { vu_s(w, bl_keep(b, &q)); return 'x'; }
    if (c == 'a') { const char *x = bl_keep(b, &q); bl_f(&q, "xl_show(%s)", x); c = 'v'; }      /* one cell is its value */
    return bl_turn(n, bl_keep(b, &q), c, ty, w);
}
static const char *bl_text(Bl *b, const BlEnv *v, const BlNode *n, char ty, char *cls) { WJBuf w = {0}; const char c = bl_as(b, v, n, ty, &w); if (cls) *cls = c; if (!c) { free(w.p); return NULL; } const char *x = bl_keep(b, &w); return b->bad ? NULL : x; }
static const char *bl_as_num(Bl *b, const BlNode *n, const char *x, char c) { WJBuf w = {0}; if (n->op == BN_NONE) return "0"; if (!bl_turn(n, x, c, 'n', &w)) { free(w.p); return NULL; } return bl_keep(b, &w); }
static const char *bl_key(Bl *b, const char *x, char c, char other) { WJBuf w = {0}; const int num = strchr("n", c) && strchr("n", other), day = strchr("dm", c) && strchr("dm", other); bl_f(&w, num || day || (c == other && c == 'b') ? "%s" : c == 't' ? "xl_lower(%s)" : "xl_lower(xl_general(%s))", x); return bl_keep(b, &w); }      /* two keys that are equal in a sheet are equal */
static char bl_same(char a, char c) { return a == c ? a : 'v'; }

/* the source of whole columns: "x AS b7". The steps before must stand behind a name for that (bl_settle) */
static const char *bl_source(Bl *b, uint32_t tab, const char **alias) { WJBuf w = {0}; bl_f(&w, "b%u", ++b->nalias); *alias = bl_keep(b, &w); bl_f(&w, "%s AS %s", tab ? b->tab[tab].from : b->from, *alias); return bl_keep(b, &w); }
/* fills the $1 .. of a template. src: every json_agg($k) becomes a query of its own over src[k], or x[k] as it is when that is "" */
static void bl_fill(WJBuf *w, const char *t, const char *const *x, uint32_t n, const char *const *src) {
    for (; *t; t++) {
        if (src && !strncmp(t, "json_agg($", 10)) { const uint32_t k = (uint32_t)(t[10] - '1'); if (k < n && src[k]) { if (*src[k]) bl_f(w, "(SELECT json_agg(%s) FROM %s)", x[k], src[k]); else vu_s(w, x[k]); t += 11; continue; } }
        if (*t == '$' && t[1] == ',') { for (uint32_t k = (uint32_t)(t[2] - '1'); k < n; k++) bl_f(w, ", %s", x[k]); t += 2; continue; }
        if (*t == '$' && t[1] >= '1' && t[1] <= '9') { const uint32_t k = (uint32_t)(t[1] - '1'); vu_s(w, k < n ? x[k] : "NULL"); t++; continue; }
        wjb_put(w, t, 1);
    }
}
/* ---- lists */
/* every row of a column of this place as a list */
static char bl_whole_col(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    const int tab = bl_whose(b, n, v); BlEnv in = *v; const char *from = NULL; char c; if (tab == -2) { bl_no(b, "the columns belong to different tables"); return 0; }
    const int group = v->mode == BE_GROUP && tab <= 0; in.cols = in.alone = 0;
    if (v->mode == BE_GIN && tab <= 0) { bl_no(b, "a function of a whole column within another one: give the inner one a column of its own first"); return 0; }
    if (group) in.mode = BE_GIN; else { in.mode = BE_IN; in.tab = tab < 0 ? 0 : (uint32_t)tab; from = bl_source(b, in.tab, &in.alias); }
    const char *x = bl_text(b, &in, n, 'v', &c); if (!x) return 0;
    if (group) bl_f(w, "coalesce(json_agg(%s), '[]'::json)", x); else bl_f(w, "(SELECT coalesce(json_agg(%s), '[]'::json) FROM %s)", x, from);
    const char **nm = NULL; if (bl_plainref(n) && n->s) { nm = (const char **)bl_get(b, sizeof *nm); nm[0] = n->s; }
    bl_kind(b, bl_el(b, c), 1, nm); return 'a';
}
/* all columns of a table as rows; head: their names come first */
static char bl_table_list(Bl *b, const BlEnv *v, int tab, int head, WJBuf *w) {
    const BlCol *c = tab ? b->tab[tab].c : b->c; const uint32_t many = tab ? b->tab[tab].n : b->n; const int group = v->mode == BE_GROUP && !tab; const char *alias = NULL, *from = NULL; WJBuf q = {0}, h = {0}; char *el = (char *)bl_get(b, many + 1ull); const char **nm = (const char **)bl_get(b, (many + 1ull) * sizeof *nm); uint32_t k = 0;
    if (v->mode == BE_GIN && !tab) { bl_no(b, "a function of a whole table within another one"); return 0; }
    if (!group) from = bl_source(b, (uint32_t)tab, &alias);
    for (uint32_t i = 0; i < many; i++) { if (c[i].hide) continue; if (group) bl_f(&q, k ? ", %s" : "%s", c[i].sql); else bl_f(&q, k ? ", %s.%i" : "%s.%i", alias, c[i].name); bl_f(&h, k ? ", %q" : "%q", c[i].name); nm[k] = c[i].name; el[k++] = c[i].cls; }
    if (!k) { free(q.p); free(h.p); bl_no(b, "the table has no columns"); return 0; }
    const char *x = bl_keep(b, &q), *names = bl_keep(b, &h);
    if (head) bl_f(w, "xl_vstack(json_build_array(json_build_array(%s)), ", names);
    if (group) bl_f(w, "coalesce(json_agg(json_build_array(%s)), '[]'::json)", x); else bl_f(w, "(SELECT coalesce(json_agg(json_build_array(%s)), '[]'::json) FROM %s)", x, from);
    if (head) vu_s(w, ")");
    bl_kind(b, head ? "v" : el, k, nm); return 'a';
}
/* n where a list belongs: [name] is the whole column, the name of a table all of it. One value may stand there as well: then its class comes back */
static char bl_arr(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    BlEnv e = *v, plain; const BlLet *l; while (n->op == BN_NAME && (l = bl_let(&e, n->s))) { e = bl_at(&e, l); n = l->val; }
    if (n->op == BN_NONE) { vu_s(w, "NULL"); bl_kind(b, "v", 1, NULL); return 'v'; }
    e.cols = e.agg = 1; plain = e; plain.cols = 0;
    if (n->op == BN_NAME && bl_col(b->c, b->n, n->s) < 0) { const int t = bl_table(b, n->s); if (t >= 0) return bl_table_list(b, &e, t, 0, w); }
    if ((bl_refs(b, n, &plain) & BR_ALL) && !bl_lists(b, n, &plain) && bl_whose(b, n, &plain) >= 0 && !(v->mode == BE_GROUP && bl_takes(b, n, &plain))) return bl_whole_col(b, &e, n, w);
    const char c = bl_put(b, &e, n, w); if (c != 'a') bl_kind(b, bl_el(b, c), 1, NULL);
    return c;
}
static const char *bl_as_list(Bl *b, const BlEnv *v, const BlNode *n, BlSh *sh, char *cls) { WJBuf w = {0}; const char c = bl_arr(b, v, n, &w); if (!c || b->bad) { free(w.p); return NULL; } if (sh) *sh = b->sh; if (cls) *cls = c; return bl_keep(b, &w); }
/* n, whose operands are lists, worked out for cell after cell: the lists become names, and what is left is the body */
typedef struct { const char *sql[16]; const BlNode *arg[16]; uint32_t n; } BlLeaves;
static BlNode *bl_leaf(Bl *b, const BlEnv *v, const BlNode *n, BlLeaves *l) {
    if (b->bad) return NULL;
    if (!bl_lists(b, n, v)) return (BlNode *)(uintptr_t)n;
    if (bl_lifts(b, n, v)) {
        BlNode *m = (BlNode *)bl_get(b, sizeof *m); const char *def; *m = *n; m->a = (BlNode **)bl_get(b, n->na * sizeof *m->a);
        for (uint32_t k = 0; k < n->na; k++) { const char t = n->op == BN_CALL ? bl_arg(n->fn, k, &def) : 'v'; if (!(m->a[k] = t && strchr("ntbdmv", t) ? bl_leaf(b, v, n->a[k], l) : n->a[k])) return NULL; }
        return m;
    }
    BlSh sh; char c; const char *x = bl_as_list(b, v, n, &sh, &c); if (!x) return NULL;
    if (!strstr(x, "rand")) for (uint32_t k = 0; k < l->n; k++) if (!strcmp(l->sql[k], x)) return (BlNode *)(uintptr_t)l->arg[k];
    if (l->n == 16) return bl_no(b, "a formula works with at most 16 lists at once"), NULL;
    l->sql[l->n] = x; BlNode *g = bl_slot(b, v->slots + (int)l->n, bl_cell_of(&sh), NULL); l->arg[l->n++] = g; return g;
}
static char bl_lift(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    BlLeaves l; memset(&l, 0, sizeof l); char c; BlNode *m = bl_leaf(b, v, n, &l); if (!m) return 0;
    BlEnv e = *v; e.slots += (int)l.n; const char *x = bl_text(b, &e, m, 'v', &c); if (!x) return 0;
    const char *other = NULL; if (bl_name_is(n, "IFERROR") || bl_name_is(n, "IFNA")) { if (!(other = bl_text(b, v, n->a[1], 'v', NULL))) return 0; bl_f(w, "%s(", bl_name_is(n, "IFNA") ? "ifna" : "iferror"); }      /* also when there is no list at all */
    bl_f(w, "xl_each(1, %u, 0, %s", (unsigned)v->slots, x); for (uint32_t k = 0; k < l.n; k++) bl_f(w, ", %s", l.sql[k]); vu_s(w, ")");
    if (other) bl_f(w, ", %s)", other);
    bl_kind(b, bl_el(b, c), 0, NULL); return 'a';
}
/* the cells of a list as something that SQL counts with */
static const char *bl_typed(Bl *b, const char *x, char c, const char *first) {
    WJBuf q = {0}; if (c == 'd' || c == 'm') bl_f(&q, c == 'd' ? "(%s)::date" : "(%s)::timestamp", x); else if (c == 'b') bl_f(&q, "(%s)::int", x); else if (c == 't' && first && *first == 'n') bl_f(&q, "NULL::double precision"); else if (c == 'v' && first && *first == 'n') bl_f(&q, "(CASE WHEN typeof(%s) IN ('text', 'boolean', 'json') THEN NULL ELSE %s END)", x, x); else return x;
    return bl_keep(b, &q);
}
/* an aggregate over whole columns or lists: t with $1 .. for the arguments a[0 .. n); ty: their types, r for a column */
static int bl_over(Bl *b, const BlEnv *v_, const char *t, BlNode *const *a, const char *ty, uint32_t n, WJBuf *w, char *first) {
    const char *x[16], *src[16] = {0}; int tab = -1, row = 0, mixed = 0, lists = 0; uint32_t many = 0; BlEnv base = *v_; base.cols = 0; const BlEnv *v = &base; if (n > 16) return bl_no(b, "too many arguments"), -1;
    for (uint32_t k = 0; k < n; k++) if (ty[k] == 'r') { many++; lists |= a[k]->op != BN_LIST && bl_lists(b, a[k], v); if (a[k]->op == BN_LIST && !strstr(t, "json_agg(")) lists = 1; if (a[k]->op == BN_NAME && !bl_let(v, a[k]->s) && bl_col(b->c, b->n, a[k]->s) < 0 && bl_table(b, a[k]->s) >= 0) lists = 1; if (v->mode == BE_GROUP && bl_takes(b, a[k], v)) lists = 1; }
    if (lists) {                                                     /* the lists become a table: each its column */
        const int group = base.mode == BE_GROUP; BlEnv more = base; more.slots += group;      /* the values of a group come in by a name: an inner query cannot collect them itself */
        int apart = 1; uint32_t at = 0; WJBuf q = {0}, f = {0}; const char *alias; bl_f(&q, "b%u", ++b->nalias); alias = bl_keep(b, &q); BlSh sh;
        for (uint32_t k = 0; k < n; k++) if (ty[k] == 'r') { char pat[24]; snprintf(pat, sizeof pat, "$%u", k + 1); for (const char *p = t; (p = strstr(p, pat)); p += 2) if (p - t < 9 || strncmp(p - 9, "json_agg(", 9)) apart = 0; }
        for (uint32_t k = 0; k < n; k++) {
            if (ty[k] != 'r') { if (!(x[k] = a[k]->op == BN_NONE ? "NULL" : bl_text(b, &more, a[k], ty[k], NULL))) { free(f.p); return -1; } continue; }
            const char *l = bl_as_list(b, v, a[k], &sh, NULL); if (!l) { free(f.p); return -1; } const char c = bl_cell_of(&sh);
            if (apart) { bl_f(&q, "xl_flat(%s)", l); x[k] = bl_keep(b, &q); src[k] = ""; continue; }
            bl_f(&f, at++ ? ", xl_tocol(%s)" : "xl_tocol(%s)", l); if (many > 1) bl_f(&q, "xl_item(%s.v, %u)", alias, at); else bl_f(&q, "%s.v", alias);
            x[k] = bl_typed(b, bl_keep(b, &q), c, first); if (!k && first && *first != 'n') *first = c;
        }
        if (apart) { bl_fill(w, t, x, n, src); return 0; }
        const char *all = bl_keep(b, &f); if (many > 1) { bl_f(&q, "xl_lines(xl_hstack(%s))", all); all = bl_keep(b, &q); } else { bl_f(&q, "xl_flat(%s)", all); all = bl_keep(b, &q); }
        if (group) bl_f(w, "xl_each(0, %u, 0, ", (unsigned)base.slots);
        vu_s(w, "(SELECT "); bl_fill(w, t, x, n, NULL); vu_s(w, " FROM unnest("); if (group) bl_f(w, "xl_arg(%u)", (unsigned)base.slots); else vu_s(w, all); bl_f(w, ") AS %s(v))", alias); if (group) bl_f(w, ", %s)", all);
        return 0;
    }
    if (v->mode == BE_GIN) return bl_no(b, "a function of a whole column within another one: give the inner one a column of its own first"), -1;
    for (uint32_t k = 0; k < n; k++) if (ty[k] == 'r') { const int z = bl_whose(b, a[k], v); if (z == -2 || (tab != -1 && z != tab && z != -1)) mixed = 1; if (z == -1 && a[k]->op != BN_LIST) return bl_no(b, "a column was expected, such as [name]"), -1; if (z >= 0 && tab == -1) tab = z; row |= bl_refs(b, a[k], v) & BR_ROW; } else row |= bl_refs(b, a[k], v) || v->slots ? BR_ROW : 0;
    const int group = v->mode == BE_GROUP && tab <= 0; BlEnv in = *v; const char *from = NULL; in.alone = 0;
    if (mixed && !strstr(t, "json_agg(")) return bl_no(b, "the columns belong to different tables"), -1;
    if (group) in.mode = BE_GIN; else { in.mode = BE_IN; in.tab = tab < 0 ? 0 : (uint32_t)tab; if (tab >= 0) from = bl_source(b, in.tab, &in.alias); }
    const int apart = !group && (mixed || row || tab < 0) && strstr(t, "json_agg(");
    for (uint32_t k = 0; k < n; k++) {
        char c = 0;
        if (ty[k] != 'r') { x[k] = a[k]->op == BN_NONE ? "NULL" : bl_text(b, v, a[k], ty[k], &c); if (!x[k]) return -1; continue; }
        if (a[k]->op == BN_LIST) { if (!apart) return bl_no(b, "a list { } cannot stand for a column in this function"), -1; WJBuf q = {0}; bl_f(&q, "xl_flat((%q)::json)", a[k]->s); x[k] = bl_keep(b, &q); src[k] = ""; continue; }
        BlEnv me = in; if (apart && !group) { const int z = bl_whose(b, a[k], v); if (z < 0) return bl_no(b, "one argument has columns of several tables"), -1; me.tab = (uint32_t)z; src[k] = bl_source(b, me.tab, &me.alias); }
        WJBuf q = {0}; c = bl_put(b, &me, a[k], &q); if (!c) { free(q.p); return -1; }
        x[k] = bl_keep(b, &q); if (c == 'b' || (c == 't' && first && *first == 'n')) { x[k] = bl_typed(b, x[k], c, first); if (c == 't') c = 'n'; }
        if (k == 0 && first && *first != 'n') *first = c;
    }
    if (group || apart) { bl_fill(w, t, x, n, apart ? src : NULL); return 0; }
    vu_s(w, "(SELECT "); bl_fill(w, t, x, n, NULL); bl_f(w, " FROM %s)", from); return 0;
}

/* ---- conditions as in SUMIF: 5, ">5", "<>", "a*", [@column], ">=" & [@column] */
typedef struct { const char *sql, *key, *val; int row; } BlIf;        /* key, val: when it says that two things are equal and val belongs to the row */
static const char *bl_day(Bl *b, const char *t, char cls) {           /* a date written as a text -> SQL, NULL: it is none */
    int y, m, d, len = 0; if (sscanf(t, "%4d-%2d-%2d%n", &y, &m, &d, &len) != 3 || len < 8 || m < 1 || m > 12 || d < 1 || d > 31) return NULL;
    for (const char *p = t; *p; p++) if (!strchr("0123456789-:. T", *p)) return NULL;
    WJBuf w = {0}; bl_f(&w, t[len] || cls == 'm' ? "(%q)::timestamp" : "(%q)::date", t); return bl_keep(b, &w);
}
static int bl_number(const char *t, double *v) { char *e; if (!*t || strspn(t, " 0123456789.+-eE%") != strlen(t)) return 0; *v = strtod(t, &e); if (e == t || !isfinite(*v)) return 0; if (*e == '%') { *v /= 100; e++; } while (*e == ' ') e++; return !*e; }
static const char *bl_against(Bl *b, const char *x, char c, const char *op, const char *t) {      /* column x of type c against a value that is written as a text */
    WJBuf w = {0}; double v; const int eq = !strcmp(op, "="), ne = !strcmp(op, "<>"); const char *day;
    if (!*t && (eq || ne)) { bl_f(&w, c == 't' || c == 'v' ? ne ? "nullif(%s, '') IS NOT NULL" : "nullif(%s, '') IS NULL" : ne ? "%s IS NOT NULL" : "%s IS NULL", x); return bl_keep(b, &w); }
    if (c == 'n' || c == 'v' || c == 't') if (bl_number(t, &v)) {
        char z[40]; *xq_put(z, v) = 0;
        if (c == 'n') { if (ne) bl_f(&w, "%s IS DISTINCT FROM %s", x, z); else bl_f(&w, "%s %s %s", x, op, z); }
        else if (eq || ne) bl_f(&w, ne ? "xl_general(%s) IS DISTINCT FROM %q" : "xl_general(%s) = %q", x, z);
        else if (c == 'v') bl_f(&w, "(%s IS NOT NULL AND xl_cmp(%s, %s) %s 0)", x, x, z, op); else bl_f(&w, "false");
        return bl_keep(b, &w);
    }
    if ((c == 'd' || c == 'm') && ((day = bl_day(b, t, c)) || bl_number(t, &v))) { if (!day) { bl_f(&w, "(date '1899-12-30' + %u)", (unsigned)(v < 0 ? 0 : v)); day = bl_keep(b, &w); } if (ne) bl_f(&w, "%s IS DISTINCT FROM %s", x, day); else bl_f(&w, "%s %s %s", x, op, day); return bl_keep(b, &w); }
    if (c == 'b') { const int yes = !strcasecmp(t, "true"), no = !strcasecmp(t, "false"); if (yes || no) { bl_f(&w, ne ? "%s IS DISTINCT FROM %s" : "%s = %s", x, yes ? "true" : "false"); return bl_keep(b, &w); } }
    if (c == 'n' || c == 'd' || c == 'm' || c == 'b') { vu_s(&w, ne ? "true" : "false"); return bl_keep(b, &w); }      /* a number is no such text */
    if (eq || ne) { if (strpbrk(t, "*?~")) bl_f(&w, ne ? "(%s IS NULL OR NOT xl_match(xl_general(%s), %q))" : "(%s IS NOT NULL AND xl_match(xl_general(%s), %q))", x, x, t); else bl_f(&w, ne ? "xl_lower(xl_general(%s)) IS DISTINCT FROM xl_lower(%q)" : c == 't' ? "xl_lower(%s) = xl_lower(%q)" : "xl_lower(xl_general(%s)) = xl_lower(%q)", x, t); }
    else bl_f(&w, "(%s IS NOT NULL AND xl_cmp(%s, %q) %s 0)", x, x, t, op);
    return bl_keep(b, &w);
}
static int bl_cond(Bl *b, const BlEnv *in, const BlNode *col, const BlEnv *v, const BlNode *crit, BlIf *f) {
    static const char *const ops[] = {"<>", "<=", ">=", "<", ">", "="}; char c, z; const char *x = bl_text(b, in, col, 'v', &c), *op = "="; memset(f, 0, sizeof *f); if (!x) return -1;
    BlEnv at; while (crit->op == BN_NAME && v->nlet) { const BlLet *l = bl_let(v, crit->s); if (!l) break; at = bl_at(v, l); v = &at; crit = l->val; }
    if (crit->op == BN_TEXT) { const char *t = crit->s; for (int i = 0; i < 6; i++) if (!strncmp(t, ops[i], strlen(ops[i]))) { op = ops[i]; t += strlen(op); break; } f->sql = bl_against(b, x, c, op, t); return 0; }
    if (crit->op == BN_BIN && crit->sign == '&') { const BlNode *l = crit; const BlNode *up = NULL; while (l->op == BN_BIN && l->sign == '&') { up = l; l = l->a[0]; } if (up == crit && l->op == BN_TEXT) for (int i = 0; i < 6; i++) if (!strcmp(l->s, ops[i])) { op = ops[i]; crit = crit->a[1]; break; } }
    f->row = bl_refs(b, crit, v) != 0; const char *y = crit->op == BN_NONE ? "0" : bl_text(b, v, crit, 'v', &z); if (!y) return -1; if (crit->op == BN_NONE) z = 'n';
    WJBuf w = {0}; const int eq = !strcmp(op, "="), native = (c == 'n' && z == 'n') || (strchr("dm", c) && strchr("dm", z));
    if (eq || !strcmp(op, "<>")) { f->key = bl_key(b, x, c, z); f->val = bl_key(b, y, z, c); bl_f(&w, eq ? "%s = %s" : "%s IS DISTINCT FROM %s", f->key, f->val); if (!eq) f->key = NULL; }
    else if (native) bl_f(&w, "%s %s %s", x, op, y); else bl_f(&w, "(%s IS NOT NULL AND xl_cmp(%s, %s) %s 0)", x, x, y, op);
    f->sql = bl_keep(b, &w); return 0;
}
static int bl_lone(const BlEnv *v) { return v->alone || v->slots || v->mode != BE_ROW; }      /* no join of the row can be made here */
static int bl_join(Bl *b, const BlEnv *v) { if (v->mode == BE_ROW || v->mode == BE_IN || v->alone || v->slots) return 1; bl_no(b, "a lookup stands in a formula for rows: make a column with it first, then use that column"); return 0; }
/* aggregate t of column val (NULL: rows) where the conditions a[0], a[1], a[2] .. hold */
static char bl_ifs(Bl *b, const BlEnv *v, const char *t, const BlNode *val, BlNode *const *a, uint32_t n, int zero, WJBuf *w) {
    BlIf f[32]; int tab = -1, row = 0, equal = 1; BlEnv in = *v; const char *from = NULL, *x = "1"; char c = 'n';
    if (n & 1 || !n) { bl_no(b, "every column needs a condition behind it"); return 0; }
    if (n > 64) { bl_no(b, "at most 32 conditions"); return 0; }
    if (v->mode == BE_IN || v->mode == BE_GIN) { bl_no(b, "a function of a whole column within another one: give the inner one a column of its own first"); return 0; }
    if (val) tab = bl_whose(b, val, v);
    for (uint32_t k = 0; k < n; k += 2) { const int z = bl_whose(b, a[k], v); if (z < 0 || (tab >= 0 && z != tab)) { bl_no(b, z == -1 ? "a column was expected, such as [name]" : "the columns belong to different tables"); return 0; } tab = z; }
    const int group = v->mode == BE_GROUP && !tab; if (group) in.mode = BE_GIN; else { in.mode = BE_IN; in.cols = in.alone = 0; in.tab = (uint32_t)tab; from = bl_source(b, in.tab, &in.alias); }
    if (val && !(x = bl_text(b, &in, val, 'v', &c))) return 0;
    if (val && c == 't') { x = "NULL::double precision"; c = 'n'; }
    for (uint32_t k = 0; k < n; k += 2) { if (bl_cond(b, &in, a[k], v, a[k + 1], &f[k / 2])) return 0; row |= f[k / 2].row; if (f[k / 2].row && !f[k / 2].key) equal = 0; }
    WJBuf g = {0}; bl_fill(&g, t, &x, 1, NULL); const char *agg = bl_keep(b, &g);
    if (zero) vu_s(w, "coalesce(");
    if (group) { bl_f(w, "%s FILTER (WHERE ", agg); for (uint32_t k = 0; k < n / 2; k++) bl_f(w, k ? " AND %s" : "%s", f[k].sql); vu_s(w, ")"); }
    else if (!row || !equal || bl_lone(v)) { bl_f(w, "(SELECT %s FROM %s WHERE ", agg, from); for (uint32_t k = 0; k < n / 2; k++) bl_f(w, k ? " AND %s" : "%s", f[k].sql); vu_s(w, ")"); }
    else {                                                           /* one query for all rows: a group for every key */
        const uint32_t j = ++b->njoin; bl_f(&b->joins, " LEFT JOIN (SELECT %s AS v", agg); uint32_t m = 0, any = 0;
        for (uint32_t k = 0; k < n / 2; k++) if (f[k].row) bl_f(&b->joins, ", %s AS k%u", f[k].key, ++m);
        bl_f(&b->joins, " FROM %s", from); for (uint32_t k = 0; k < n / 2; k++) if (!f[k].row) bl_f(&b->joins, any++ ? " AND %s" : " WHERE %s", f[k].sql);
        vu_s(&b->joins, " GROUP BY "); for (uint32_t k = 0; k < m; k++) bl_f(&b->joins, k ? ", %u" : "%u", k + 2);
        bl_f(&b->joins, ") AS j%u ON ", j); m = 0; for (uint32_t k = 0; k < n / 2; k++) if (f[k].row) { m++; bl_f(&b->joins, m > 1 ? " AND j%u.k%u = %s" : "j%u.k%u = %s", j, m, f[k].val); }
        bl_f(w, "j%u.v", j);
    }
    if (zero) vu_s(w, ", 0)");
    return zero ? 'n' : c;
}
/* finds val among keys: gives res of that row (NULL: its place), of several equal ones the first or the last. near: 0 only the same, -1 or the next smaller, 1 or the next larger, 2 with * and ?. other: what else, NULL: an error */
static char bl_find(Bl *b, const BlEnv *v, const BlNode *val, const BlNode *keys, const char *kcol, const BlNode *res, const char *rcol, char rcls, int near, int last, const BlNode *other, WJBuf *w) {
    char c, z, y = 'n', q = 0; const int tab = bl_whose(b, keys, v); BlEnv in = *v; const char *alias, *k, *r = "row_number() OVER ()", *e = "xl_na()";
    if (!bl_join(b, v)) return 0;
    if (tab < 0) { bl_no(b, "a column to look in was expected, such as Prices[Name]"); return 0; }
    if (res && bl_whose(b, res, v) != tab) { bl_no(b, "both columns must belong to one table"); return 0; }
    const char *from = bl_source(b, (uint32_t)tab, &alias), *x = bl_text(b, v, val, 'v', &c); if (!x) return 0;
    in.mode = BE_IN; in.cols = in.alone = 0; in.tab = (uint32_t)tab; in.alias = alias; WJBuf t = {0};
    if (kcol) { bl_f(&t, "%s.%i", alias, kcol); k = bl_keep(b, &t); const BlCol *cc = tab ? b->tab[tab].c : b->c; z = cc[bl_col(cc, tab ? b->tab[tab].n : b->n, kcol)].cls; } else if (!(k = bl_text(b, &in, keys, 'v', &z))) return 0;
    if (rcol) { bl_f(&t, "%s.%i", alias, rcol); r = bl_keep(b, &t); y = rcls; } else if (res && !(r = bl_text(b, &in, res, 'v', &y))) return 0;
    if (other && other->op != BN_NONE && !(e = bl_text(b, v, other, 'v', &q))) return 0;
    if (near == 2 && c != 't') near = 0;
    const char *kk = bl_key(b, k, z, c), *xx = bl_key(b, x, c, z);
    if (!near && bl_lone(v)) bl_f(w, "coalesce((SELECT v FROM (SELECT %s AS k, %s AS v, row_number() OVER () AS p FROM %s) AS q WHERE k = %s ORDER BY p %s LIMIT 1), %s)", kk, r, from, xx, last ? "DESC" : "", e);
    else if (!near) {
        const uint32_t j = ++b->njoin;
        bl_f(&b->joins, last ? " LEFT JOIN (SELECT DISTINCT ON (k) k, v, 1 AS y FROM (SELECT %s AS k, %s AS v, row_number() OVER () AS p FROM %s) AS q WHERE k IS NOT NULL ORDER BY k, p DESC) AS j%u ON j%u.k = %s" : " LEFT JOIN (SELECT DISTINCT ON (k) k, v, 1 AS y FROM (SELECT %s AS k, %s AS v FROM %s) AS q WHERE k IS NOT NULL) AS j%u ON j%u.k = %s", kk, r, from, j, j, xx);
        bl_f(w, "(CASE WHEN j%u.y IS NULL THEN %s ELSE j%u.v END)", j, e, j);
    } else if (near == 2) bl_f(w, "coalesce((SELECT v FROM (SELECT %s AS k, %s AS v, row_number() OVER () AS p FROM %s) AS q WHERE xl_match(xl_general(k), %s) ORDER BY p %s LIMIT 1), %s)", k, r, from, x, last ? "DESC" : "", e);
    else bl_f(w, "coalesce((SELECT v FROM (SELECT %s AS k, %s AS v, row_number() OVER () AS p FROM %s) AS q WHERE k %s %s ORDER BY k %s, p %s LIMIT 1), %s)", kk, r, from, near < 0 ? "<=" : ">=", xx, near < 0 ? "DESC" : "", last ? "DESC" : "", e);
    return q ? bl_same(y, q) : y;
}
static int bl_whole(const BlNode *n, int64_t *v) { int neg = 0; while (n->op == BN_NEG) { neg = !neg; n = n->a[0]; } if (n->op == BN_BOOL) { *v = n->row; return 1; } if (n->op != BN_NUM || strspn(n->s, "0123456789") != strlen(n->s) || strlen(n->s) > 9) return 0; *v = atoll(n->s); if (neg) *v = -*v; return 1; }
static int bl_nth(Bl *b, const BlNode *n, const BlEnv *v, int64_t col, const char **key, const char **res, char *cls) {      /* a table by its name: its first column and column col */
    const int t = n->op == BN_NAME ? bl_table(b, n->s) : -1; if (t < 0) { bl_no(b, "the name of a table was expected"); return -1; }
    const BlCol *c = t ? b->tab[t].c : b->c; const uint32_t many = t ? b->tab[t].n : b->n; (void)v; int64_t at = 0; *key = NULL; *res = NULL;
    for (uint32_t k = 0; k < many; k++) { if (c[k].hide) continue; if (!at++) *key = c[k].name; if (at == col) { *res = c[k].name; *cls = c[k].cls; } }
    if (!*res) { bl_no(b, "the table '%.60s' has no column %lld", n->s, (long long)col); return -1; }
    return t;
}
static char bl_call(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w);
static char bl_again(Bl *b, const BlEnv *v, const char *name, BlNode *const *a, uint32_t n, WJBuf *w) { BlNode q; memset(&q, 0, sizeof q); q.op = BN_CALL; q.fn = bl_fn(name); q.a = (BlNode **)(uintptr_t)a; q.na = n; return bl_call(b, v, &q, w); }      /* as another function */
/* several values, or columns, for one aggregate: agg over the columns, row of the values, both joined by with */
static char bl_many(Bl *b, const BlEnv *v, const BlNode *n, const char *agg, const char *row, const char *with, int nums, WJBuf *w) {
    char all = 0; if (!n->na) { bl_no(b, "%s needs a value", n->fn->name); return 0; }
    if (n->na > 1) bl_f(w, *with == '+' ? "(" : "%s(", with);
    for (uint32_t k = 0; k < n->na; k++) {
        char c = nums ? 'n' : 0; if (k) vu_s(w, *with == '+' ? " + " : ", ");
        if (bl_wide(b, n->a[k], v)) { if (bl_over(b, v, agg, &n->a[k], "r", 1, w, &c)) return 0; }
        else if (n->a[k]->op == BN_NONE) { vu_s(w, nums ? "0" : "NULL"); c = 'n'; }
        else {
            const char *x = bl_text(b, v, n->a[k], 'v', &c); if (!x) return 0;
            if (nums) { if (bl_plainref(n->a[k]) && c != 'n') { WJBuf q = {0}; bl_f(&q, "xl_n(%s)", x); x = bl_keep(b, &q); } else if (!(x = bl_as_num(b, n->a[k], x, c))) return 0; c = 'n'; }      /* a text in a cell counts as 0, one in the formula as its number */
            bl_fill(w, row, &x, 1, NULL);
        }
        all = all ? bl_same(all, c) : c;
    }
    if (n->na > 1) vu_s(w, ")");
    return nums ? 'n' : all;
}
static const char *bl_chain(Bl *b, const BlNode *n, const char *x, const char *with) { const size_t k = strlen(x); return n->op == BN_BIN && strchr(with, n->sign) && k > 2 && *x == '(' && x[k - 1] == ')' ? bl_dup(b, x + 1, k - 2) : x; }      /* a + b + c needs no ( ): the depth of a command is limited */
/* a number that may have a part of a day in it: 0.5, TIME(..), [hours] / 24 */
static int bl_hours(const BlNode *n) {
    if (n->op == BN_NUM) return strpbrk(n->s, ".e") != NULL;
    if (n->op == BN_PCT || (n->op == BN_BIN && n->sign == '/')) return 1;
    if (n->op == BN_CALL && n->fn) return !strcmp(n->fn->name, "TIME") || !strcmp(n->fn->name, "TIMEVALUE") || !strcmp(n->fn->name, "RAND");
    if (n->op != BN_BIN && n->op != BN_NEG) return 0;
    for (uint32_t k = 0; k < n->na; k++) if (bl_hours(n->a[k])) return 1;
    return 0;
}
static char bl_bin(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    char c, z; const char *x, *y; const int s = n->sign;
    if (s == '&') { if (!(x = bl_text(b, v, n->a[0], 't', NULL)) || !(y = bl_text(b, v, n->a[1], 't', NULL))) return 0; bl_f(w, "(%s || %s)", bl_chain(b, n->a[0], x, "&"), y); return 't'; }
    if (!(x = bl_text(b, v, n->a[0], 'v', &c)) || !(y = bl_text(b, v, n->a[1], 'v', &z))) return 0;
    const int days = c == 'd' && z == 'd', times = !days && strchr("dm", c) && strchr("dm", z);
    if (strchr("=!<>lg", s)) {
        const char *op = s == '=' ? "=" : s == '!' ? "<>" : s == 'l' ? "<=" : s == 'g' ? ">=" : s == '<' ? "<" : ">";
        if (c == 'n' && z == 'n') { if (!(x = bl_as_num(b, n->a[0], x, c)) || !(y = bl_as_num(b, n->a[1], y, z))) return 0; bl_f(w, "(%s %s %s)", x, op, y); }
        else if ((days || times) && !bl_plainref(n->a[0]) && !bl_plainref(n->a[1])) bl_f(w, "(%s %s %s)", x, op, y);
        else if (days || times) bl_f(w, s == '=' ? "(%s IS NOT DISTINCT FROM %s)" : s == '!' ? "(%s IS DISTINCT FROM %s)" : s == '<' ? "coalesce(%s < %s, false)" : s == '>' ? "coalesce(%s > %s, false)" : s == 'l' ? "coalesce(%s <= %s, false)" : "coalesce(%s >= %s, false)", x, y);
        else if (strchr("dm", c) && n->a[1]->op == BN_TEXT && bl_day(b, n->a[1]->s, c)) bl_f(w, "coalesce(%s %s %s, false)", x, op, bl_day(b, n->a[1]->s, c));
        else if (c == 'x' || z == 'x') bl_f(w, "((%s)::text %s (%s)::text)", x, op, y);
        else bl_f(w, "(xl_cmp(%s, %s) %s 0)", x, y, op);
        return 'b';
    }
    if (s == '-' && days) { bl_f(w, "(%s - %s)", x, y); return 'n'; }
    if (s == '-' && times) { bl_f(w, "(extract(epoch from (%s)::timestamp - (%s)::timestamp) / 86400)::double precision", x, y); return 'n'; }
    if (s == '+' && strchr("dm", z) && !strchr("dm", c)) { const char *q = x; x = y; y = q; const char e = c; c = z; z = e; const char *num = bl_as_num(b, n->a[0], y, z); if (!num) return 0; if (c == 'd' && bl_hours(n->a[0])) { c = 'm'; WJBuf q_ = {0}; bl_f(&q_, "(%s)::timestamp", x); x = bl_keep(b, &q_); } bl_f(w, c == 'd' ? "(%s + floor(%s)::int)" : "(%s + (%s) * interval '1 day')", x, num); return c; }
    if ((s == '+' || s == '-') && strchr("dm", c)) { const char *num = bl_as_num(b, n->a[1], y, z); if (!num) return 0; if (c == 'd' && bl_hours(n->a[1])) { c = 'm'; WJBuf q_ = {0}; bl_f(&q_, "(%s)::timestamp", x); x = bl_keep(b, &q_); } if (c == 'd') bl_f(w, s == '+' ? "(%s + floor(%s)::int)" : "(%s - floor(%s)::int)", x, num); else bl_f(w, s == '+' ? "(%s + (%s) * interval '1 day')" : "(%s - (%s) * interval '1 day')", x, num); return c; }
    if (!(x = bl_as_num(b, n->a[0], x, c)) || !(y = bl_as_num(b, n->a[1], y, z))) return 0;
    if (strchr("+-*", s)) x = bl_chain(b, n->a[0], x, s == '*' ? "*" : "+-*");
    bl_f(w, s == '+' ? "(%s + %s)" : s == '-' ? "(%s - %s)" : s == '*' ? "(%s * %s)" : s == '/' ? "((%s)::double precision / (%s))" : "xl_real(power((%s)::double precision, %s))", x, y); return 'n';
}
static char bl_put(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    BlEnv e; if (b->bad) return 0; if (++bl_walked > BL_WALK) { bl_no(b, "the formula is too large"); return 0; }
    if ((n->op == BN_BIN || n->op == BN_NEG || n->op == BN_PCT) && bl_lifts(b, n, v)) return bl_lift(b, v, n, w);
    switch (n->op) {
    case BN_NUM: vu_s(w, n->s); return 'n';
    case BN_TEXT: bl_str(w, n->s); return 't';
    case BN_BOOL: vu_s(w, n->row ? "true" : "false"); return 'b';
    case BN_LIST: return bl_braces(b, n, w);
    case BN_NONE: vu_s(w, "NULL"); return 'v';
    case BN_COL: return v->cols && !n->row ? bl_whole_col(b, v, n, w) : bl_ref(b, v, n, n->s, w);
    case BN_ARG: { char t[16]; snprintf(t, sizeof t, "%d", n->row); bl_f(w, n->sign == 'd' ? "(xl_arg(%s))::date" : n->sign == 'm' ? "(xl_arg(%s))::timestamp" : "xl_arg(%s)", t); if (n->sign == 'a') { if (n->sh) b->sh = *n->sh; else bl_kind(b, "v", 0, NULL); } return (char)n->sign; }
    case BN_APPLY: return bl_apply(b, v, n, w);
    case BN_NAME: {
        const BlLet *l = bl_let(v, n->s); if (l) { e = bl_at(v, l); return bl_put(b, &e, l->val, w); }
        if (v->cols) return bl_col(b->c, b->n, n->s) >= 0 ? bl_whole_col(b, v, n, w) : (void)0, bl_table(b, n->s) >= 0 ? bl_table_list(b, v, bl_table(b, n->s), 0, w) : bl_ref(b, v, n, n->s, w);
        const BlCol *c = v->mode == BE_IN && v->tab ? b->tab[v->tab].c : b->c; if (bl_col(c, v->mode == BE_IN && v->tab ? b->tab[v->tab].n : b->n, n->s) >= 0) return bl_ref(b, v, n, n->s, w);
        if (bl_table(b, n->s) >= 0) bl_no(b, "'%.60s' is a table: name one of its columns, %.60s[..]", n->s, n->s); else bl_no(b, "there is no column '%.60s'%s", n->s, bl_fn(n->s) ? ": a function needs ( ) behind its name" : ". A text stands in \" \"");
        return 0;
    }
    case BN_NEG: { const char *x = bl_text(b, v, n->a[0], 'n', NULL); if (!x) return 0; bl_f(w, "(- %s)", x); return 'n'; }
    case BN_PCT: { const char *x = bl_text(b, v, n->a[0], 'n', NULL); if (!x) return 0; bl_f(w, "((%s)::double precision / 100)", x); return 'n'; }
    case BN_BIN: return bl_bin(b, v, n, w);
    default: return bl_call(b, v, n, w);
    }
}
/* ---- LAMBDA. A function is LAMBDA(..), a name for one, or the name of a function such as SUM */
static const BlNode *bl_function(Bl *b, const BlNode *f, const BlEnv *v, BlEnv *at, uint32_t *n) {
    const BlNode *l = bl_lambda(f, v, at); if (l) { for (uint32_t k = 0; k + 1 < l->na; k++) if (!bl_param(l->a[k])) { bl_no(b, "LAMBDA: a name was expected as argument %u", k + 1); return NULL; } *n = l->na - 1; return l; }
    if (f->op == BN_NAME && !bl_let(v, f->s) && bl_fn(f->s)) { const BlFn *g = bl_fn(f->s); const char *def; uint32_t many = 0; while (many < 8 && bl_arg(g, many, &def) && !def) many++; if (!strcmp(g->name, "PERCENTOF")) many = 2; *at = *v; *n = many ? many : 1; return f; }
    bl_no(b, "a LAMBDA or the name of a function was expected"); return NULL;
}
/* the body of a function with n values that stand in the slots from v->slots on */
static char bl_body(Bl *b, const BlEnv *v, const BlNode *f, uint32_t n, const char *cls, const BlSh *sh, WJBuf *w) {
    BlEnv at, e; uint32_t many; const BlNode *l = bl_function(b, f, v, &at, &many); if (!l) return 0;
    if (v->slots + (int)n > 60) { bl_no(b, "the LAMBDAs are too deep in each other"); return 0; }
    if (l == f && f->op == BN_NAME) {
        BlNode *g = (BlNode *)bl_get(b, sizeof *g); g->op = BN_CALL; g->fn = bl_fn(f->s); g->na = many < n ? many : n; g->a = (BlNode **)bl_get(b, n * sizeof *g->a); for (uint32_t k = 0; k < n; k++) g->a[k] = bl_slot(b, v->slots + (int)k, cls[k], &sh[k]);
        e = *v; e.slots += (int)n; e.cols = 0; return bl_put(b, &e, g, w);
    }
    if (many != n && !(many < n && n == 2 && many == 1)) { bl_no(b, "this LAMBDA must have %u name%s", n, n == 1 ? "" : "s"); return 0; }
    e = bl_more(b, &at, l->na); for (uint32_t k = 0; k < many; k++) bl_bind(b, &e, bl_param(l->a[k]), bl_slot(b, v->slots + (int)k, cls[k], &sh[k]), v);
    e.slots = v->slots + (int)n; e.cols = v->alone; return bl_put(b, &e, l->a[l->na - 1], w);
}
static int bl_simple(const BlNode *n) { return n->op == BN_NUM || n->op == BN_TEXT || n->op == BN_BOOL || n->op == BN_NONE || n->op == BN_ARG || n->op == BN_COL; }
/* a value that is given a name: written once and kept in a slot. 0: it stands for itself wherever the name is used (a whole column, a LAMBDA, something short) */
static int bl_keeps(Bl *b, const BlNode *x, const BlEnv *v, int call) {
    BlEnv e = *v, at; e.cols = 0; if (bl_simple(x) || bl_lambda(x, v, &at)) return 0;
    if (x->op == BN_NAME && !bl_let(v, x->s)) return 0;
    if (bl_lists(b, x, &e)) return 1;
    return call && !(bl_refs(b, x, &e) & BR_ALL);
}
static char bl_keep_in(Bl *b, const BlEnv *v, const BlNode *x, BlEnv *next, const char *name, const char **sql) {      /* x into the next slot; next: the place with its name */
    BlSh sh; char c; BlEnv p = *v; p.cols = v->alone; if (!(*sql = bl_as_list(b, &p, x, &sh, &c))) return 0;
    if (v->slots >= 60) { bl_no(b, "the names are too deep in each other"); return 0; }
    bl_bind(b, next, name, bl_slot(b, v->slots, c, &sh), v); return c;
}
static char bl_letting(Bl *b, const BlEnv *v, const BlNode *n, uint32_t k, WJBuf *w) {
    if (k + 1 == n->na) return bl_put(b, v, n->a[k], w);
    if (n->a[k]->op != BN_NAME) { bl_no(b, "LET: a name was expected as argument %u", k + 1); return 0; }
    BlEnv e = bl_more(b, v, 1); const BlNode *x = n->a[k + 1];
    if (!bl_keeps(b, x, v, 0)) { bl_bind(b, &e, n->a[k]->s, x, v); return bl_letting(b, &e, n, k + 2, w); }
    const char *sql; if (!bl_keep_in(b, v, x, &e, n->a[k]->s, &sql)) return 0;
    e.slots = v->slots + 1; WJBuf q = {0}; const char c = bl_letting(b, &e, n, k + 2, &q); if (!c) { free(q.p); return 0; }
    const char *body = bl_keep(b, &q); bl_f(w, "xl_each(0, %u, 0, %s, %s)", (unsigned)v->slots, body, sql); return c;
}
static char bl_apply(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    BlNode me; memset(&me, 0, sizeof me); me.op = BN_NAME; me.s = n->s; const uint32_t from = n->s ? 0 : 1; BlEnv at, e, in = *v; const BlNode *l = bl_lambda(n->s ? &me : n->a[0], v, &at); if (!l) { bl_no(b, "%.60s is no function here", n->s ? n->s : "this"); return 0; }
    if (++in.deep > BL_DEEP / 4) { bl_no(b, "a LAMBDA cannot call itself: use REDUCE or SCAN"); return 0; }
    const uint32_t given = n->na - from; if (given > l->na - 1) { bl_no(b, "this LAMBDA takes no more than %u values", l->na - 1); return 0; }
    e = bl_more(b, &at, l->na); const char *sql[64]; uint32_t many = 0;
    for (uint32_t k = 0; k + 1 < l->na; k++) {
        const char *t = bl_param(l->a[k]); if (!t) { bl_no(b, "LAMBDA: a name was expected as argument %u", k + 1); return 0; }
        const BlNode *x = k < given ? n->a[k + from] : NULL; if (!x) { if (l->a[k]->op != BN_COL) { bl_no(b, "the value for %.60s is missing", t); return 0; } BlNode *none = (BlNode *)bl_get(b, sizeof *none); none->op = BN_NONE; bl_bind(b, &e, t, none, v); continue; }
        if (!bl_keeps(b, x, v, 1)) { bl_bind(b, &e, t, x, v); continue; }
        BlEnv p = in; p.slots = v->slots + (int)many; if (many == 60 || !bl_keep_in(b, &p, x, &e, t, &sql[many])) return 0;
        many++;
    }
    e.slots = v->slots + (int)many; e.deep = in.deep; e.cols = v->cols; WJBuf q = {0}; const char c = bl_put(b, &e, l->a[l->na - 1], &q); if (!c) { free(q.p); return 0; }
    const char *body = bl_keep(b, &q); if (!many) { vu_s(w, body); return c; }
    bl_f(w, "xl_each(0, %u, 0, %s", (unsigned)v->slots, body); for (uint32_t k = 0; k < many; k++) bl_f(w, ", %s", sql[k]); vu_s(w, ")"); return c;
}
static const char *bl_cat(Bl *b, const BlSh *x, const BlSh *y) { WJBuf w = {0}; const BlSh *s[2] = {x, y}; for (int z = 0; z < 2; z++) for (uint32_t k = 0; k < s[z]->n; k++) { const char c = bl_nth_of(s[z], k); wjb_put(&w, &c, 1); } return bl_keep(b, &w); }
static char bl_loops(Bl *b, const BlEnv *v, const BlNode *n, const char *h, WJBuf *w) {
    BlNode **a = n->a; const uint32_t na = n->na; const char *l[16], *x; BlSh sh[16], out; char cls[16], c; uint32_t m = 0; WJBuf q = {0}; const unsigned at = (unsigned)v->slots; BlEnv in = *v;
#define IS(t) (!strcmp(h, t))
    if (IS("MAP") || IS("BYROW") || IS("BYCOL") || IS("MAKEARRAY")) {
        const int make = IS("MAKEARRAY"); if (na < 2 || na > 16 || (make && na != 3) || (!make && !IS("MAP") && na != 2)) { bl_no(b, make ? "MAKEARRAY takes rows, columns and a LAMBDA with two names" : "%s takes a list and a LAMBDA", h); return 0; }
        for (; m + 1 < na; m++) { if (make) { sh[m].el = "n"; sh[m].n = 1; sh[m].nm = NULL; cls[m] = 'n'; if (!(l[m] = bl_text(b, v, a[m], 'n', NULL))) return 0; } else { if (!(l[m] = bl_as_list(b, v, a[m], &sh[m], NULL))) return 0; cls[m] = IS("MAP") ? bl_cell_of(&sh[m]) : 'a'; } }
        const BlSh one = sh[0]; if (IS("BYCOL")) { sh[0].el = bl_el(b, bl_cell_of(&one)); sh[0].n = 1; sh[0].nm = NULL; }
        c = bl_body(b, v, a[m], m, cls, sh, &q); if (!c) { free(q.p); return 0; } x = bl_keep(b, &q);
        bl_f(w, "xl_each(%u, %u, 0, %s", IS("MAP") ? 1u : IS("BYROW") ? 4u : IS("BYCOL") ? 5u : 6u, at, x); for (uint32_t k = 0; k < m; k++) bl_f(w, ", %s", l[k]); vu_s(w, ")");
        bl_kind(b, bl_el(b, c == 'a' ? bl_cell_of(&b->sh) : c), IS("BYROW") ? 1 : IS("MAP") ? one.n : 0, NULL); return 'a';
    }
    if (IS("REDUCE") || IS("SCAN")) {
        const int first = na > 0 && a[0]->op == BN_NONE; char c0; if (na != 3) { bl_no(b, "%s takes a start, a list and a LAMBDA with two names", h); return 0; }
        if (!(l[1] = bl_as_list(b, v, a[1], &sh[1], NULL)) || !(l[0] = bl_as_list(b, v, a[0], &sh[0], &c0))) return 0;
        cls[1] = bl_cell_of(&sh[1]); if (first) { c0 = cls[1]; sh[0] = sh[1]; } cls[0] = c0; out = sh[0];
        c = bl_body(b, v, a[2], 2, cls, sh, &q); if (!c) { free(q.p); return 0; } x = bl_keep(b, &q);
        if (c != c0) { cls[0] = c == 'a' || c0 == 'a' ? 'a' : 'v'; bl_kind(b, "v", 0, NULL); sh[0] = b->sh; c = bl_body(b, v, a[2], 2, cls, sh, &q); if (!c) { free(q.p); return 0; } x = bl_keep(b, &q); c = cls[0]; out = sh[0]; }      /* it changes its kind on the way */
        bl_f(w, "xl_each(%u, %u, %u, %s, %s, %s)", IS("SCAN") ? 3u : 2u, at, (unsigned)first, x, l[0], l[1]);
        if (IS("SCAN")) { bl_kind(b, bl_el(b, c == 'a' ? 'v' : c), sh[1].n, NULL); return 'a'; }
        b->sh = out; return c;
    }
    const uint32_t two = IS("PIVOTBY"), fn = 2 + two, most = two ? 11 : 8; if (na < fn + 1 || na > most) { bl_no(b, two ? "PIVOTBY takes fields for rows, fields for columns, values and a function" : "GROUPBY takes fields, values and a function"); return 0; }
    for (uint32_t k = 0; k < na && m < 16; k++) { if (k == fn) continue; if (!two && k == 7) { int64_t i = 0; if (a[k]->op != BN_NONE && !bl_whole(a[k], &i)) { bl_no(b, "the relation is 0 or 1"); return 0; } continue; } if (a[k]->op == BN_NONE) { l[m] = "NULL"; bl_kind(b, "v", 1, NULL); sh[m++] = b->sh; continue; } if (!(l[m] = bl_as_list(b, &in, a[k], &sh[m], NULL))) return 0; m++; }
    const BlSh key = sh[0], val = sh[1 + two]; BlSh s2[2]; s2[0].el = bl_el(b, bl_cell_of(&val)); s2[0].n = 1; s2[0].nm = NULL; s2[1] = s2[0]; const char c2[3] = "aa";
    if (bl_name_is(a[fn], "HSTACK") || bl_name_is(a[fn], "VSTACK")) { bl_no(b, "%s takes one function: use the step group for several", h); return 0; }
    c = bl_body(b, v, a[fn], 2, c2, s2, &q); if (!c) { free(q.p); return 0; } if (c == 'a') c = bl_cell_of(&b->sh); x = bl_keep(b, &q);
    bl_f(w, "xl_each(%u, %u, 0, %s", two ? 8u : 7u, at, x); for (uint32_t k = 0; k < m; k++) bl_f(w, ", %s", l[k]); vu_s(w, ")");
    if (two || !key.n || !val.n) { bl_kind(b, "v", 0, NULL); return 'a'; }
    int64_t i = 1, z = 0; const int plain = na > 4 && a[4]->op != BN_NONE && bl_whole(a[4], &i) && !i && !(na > 3 && a[3]->op != BN_NONE && (!bl_whole(a[3], &z) || z > 1));      /* without a line "Total" the fields keep their type */
    char *kc = (char *)bl_get(b, key.n + 1ull); for (uint32_t k = 0; k < key.n; k++) kc[k] = plain || bl_nth_of(&key, k) == 't' ? bl_nth_of(&key, k) : 'v';
    BlSh k1 = {kc, key.n, key.nm}, v1 = {bl_el(b, z > 1 ? 'v' : c), val.n, val.nm}; const char **nm = NULL; if (key.nm && val.nm) { nm = (const char **)bl_get(b, (key.n + val.n) * sizeof *nm); for (uint32_t k = 0; k < key.n; k++) nm[k] = key.nm[k]; for (uint32_t k = 0; k < val.n; k++) nm[key.n + k] = val.nm[k]; }
    bl_kind(b, bl_cat(b, &k1, &v1), key.n + val.n, nm); return 'a';
#undef IS
}
static void bl_shape(Bl *b, const BlNode *n, const BlSh *s, uint32_t many);
/* ---- lookups in lists */
static int bl_listed(Bl *b, const BlEnv *v, const BlNode *n, const char *h) {
    BlNode **a = n->a; BlEnv e = *v; e.cols = 0; const int ix = !strcmp(h, "INDEX"); if (!strcmp(h, "HLOOKUP")) return 1;
    for (uint32_t k = ix ? 0 : 1; k < n->na && k < (ix ? 1u : 3u); k++) if (bl_lists(b, a[k], &e)) return 1;
    if (ix) return bl_lists(b, n, &e);
    return !strcmp(h, "XLOOKUP") && n->na > 2 && a[2]->op == BN_NAME && !bl_let(v, a[2]->s) && bl_col(b->c, b->n, a[2]->s) < 0 && bl_table(b, a[2]->s) >= 0;      /* the whole row */
}
static char bl_look(Bl *b, const BlEnv *v, const BlNode *n, const char *h, WJBuf *w) {
    BlNode **a = n->a; const uint32_t na = n->na; BlSh sh, keys; int64_t i = 0, j = 1; const char *x, *l, *k, *y; WJBuf q = {0}; char c; const int ix = !strcmp(h, "INDEX"), hl = !strcmp(h, "HLOOKUP"), vl = !strcmp(h, "VLOOKUP");
    if (ix) {
        const char *r = NULL; if (!(l = bl_as_list(b, v, a[0], &sh, NULL)) || !(x = a[1]->op == BN_NONE ? "0" : bl_text(b, v, a[1], 'n', NULL)) || (na > 2 && !(r = a[2]->op == BN_NONE ? "0" : bl_text(b, v, a[2], 'n', NULL)))) return 0;
        bl_f(w, r ? "xl_index(%s, %s, %s)" : "xl_index(%s, %s)", l, x, r); c = na > 2 && bl_whole(a[2], &i) && i > 0 && sh.n ? bl_nth_of(&sh, (uint32_t)i - 1) : bl_cell_of(&sh);
        if (bl_lists(b, n, v)) { const int row = na > 1 && bl_whole(a[1], &j) && j != 0; bl_kind(b, na > 2 && i > 0 ? bl_el(b, c) : sh.el, na > 2 && i > 0 ? 1 : row || na > 1 ? sh.n : 0, sh.nm); return 'a'; }
        if (c == 'd' || c == 'm') { y = bl_keep(b, w); bl_f(w, c == 'd' ? "(%s)::date" : "(%s)::timestamp", y); } return c;
    }
    if (!(x = bl_text(b, v, a[0], 'v', NULL))) return 0;
    const int wild = a[0]->op == BN_TEXT && strpbrk(a[0]->s, "*?") != NULL; int64_t mode = 0, way = 1; const char *res = NULL, *other = NULL, *place = NULL; sh.el = "v"; sh.n = 0; sh.nm = NULL;
    if (vl || hl) {
        if (!(place = bl_text(b, v, a[2], 'n', NULL))) return 0;
        if (na > 3 && a[3]->op == BN_NONE) j = 0; else if (na > 3 && !bl_whole(a[3], &j)) { bl_no(b, "the last argument is TRUE or FALSE"); return 0; }
        const int t = hl && a[1]->op == BN_NAME && !bl_let(v, a[1]->s) && bl_col(b->c, b->n, a[1]->s) < 0 ? bl_table(b, a[1]->s) : -1;
        if (t >= 0) { WJBuf z = {0}; if (!bl_table_list(b, v, t, 1, &z)) { free(z.p); return 0; } res = bl_keep(b, &z); } else if (!(res = bl_as_list(b, v, a[1], &sh, NULL))) return 0;      /* the first row of a table are its names */
        bl_f(&q, hl ? "xl_index(%s, 1, 0)" : "xl_index(%s, 0, 1)", res); k = bl_keep(b, &q); mode = j ? -1 : wild ? 2 : 0; way = j ? -1 : 1; c = 'v'; if (vl && sh.n && bl_whole(a[2], &i) && i > 0) c = bl_nth_of(&sh, (uint32_t)i - 1); else if (t < 0) c = bl_cell_of(&sh);
        char m[40]; snprintf(m, sizeof m, "%d, %d", (int)mode, (int)way);
        if (hl) bl_f(w, "xl_index(%s, %s, xl_xmatch(%s, %s, %s))", res, place, x, k, m); else bl_f(w, "xl_index(%s, xl_xmatch(%s, %s, %s), %s)", res, x, k, m, place);
    } else {
        const int xl = !strcmp(h, "XLOOKUP"), lk = !strcmp(h, "LOOKUP"), at = xl ? 4 : 2; if (!(k = bl_as_list(b, v, a[1], &keys, NULL))) return 0;
        if (lk) { mode = -1; way = -1; } else if (!strcmp(h, "MATCH")) { i = 1; if (na > 2 && a[2]->op != BN_NONE && !bl_whole(a[2], &i)) { bl_no(b, "the kind is 1, 0 or -1"); return 0; } mode = i ? -i : wild ? 2 : 0; way = i ? -1 : 1; }
        else { if (na > (uint32_t)at && a[at]->op != BN_NONE && (!bl_whole(a[at], &mode) || mode < -1 || mode > 2)) { bl_no(b, "match is -1, 0, 1 or 2"); return 0; } if (na > (uint32_t)at + 1 && a[at + 1]->op != BN_NONE && !bl_whole(a[at + 1], &way)) { bl_no(b, "search is 1, -1, 2 or -2"); return 0; } }
        char m[40]; snprintf(m, sizeof m, "%d, %d", (int)mode, way < 0 ? -1 : 1); bl_f(&q, "xl_xmatch(%s, %s, %s)", x, k, m); place = bl_keep(b, &q);
        if (!xl && !lk) { vu_s(w, place); return 'n'; }
        if (na > 2) { if (!(res = bl_as_list(b, v, a[2], &sh, NULL))) return 0; } else { res = k; sh = keys; }
        if (xl && na > 3 && a[3]->op != BN_NONE && !(other = bl_text(b, v, a[3], 'v', NULL))) return 0;
        c = bl_cell_of(&sh); if (other) vu_s(w, "ifna("); bl_f(w, "xl_index(%s, %s, 0)", res, place); if (other) { bl_f(w, ", %s)", other); if (c == 'd' || c == 'm') c = 'v'; }
        if (sh.n > 1) { bl_kind(b, sh.el, sh.n, sh.nm); return 'a'; }
    }
    if (c == 'd' || c == 'm') { y = bl_keep(b, w); bl_f(w, c == 'd' ? "(%s)::date" : "(%s)::timestamp", y); }
    return c;
}
/* DSUM(table, column, {"region","amount";"East",">10"}): the rows of the criteria are alternatives, what stands in one row must all hold */
static char bl_dfunction(Bl *b, const BlEnv *v, const BlNode *n, const char *what, WJBuf *w) {
    static const struct { const char *name, *sql; int num; } f[] = {{"SUM", "coalesce(sum($1), 0)", 1}, {"AVERAGE", "avg($1)", 1}, {"COUNT", "count($1)", 1}, {"COUNTA", "count($1)", 0}, {"MAX", "max($1)", 1}, {"MIN", "min($1)", 1}, {"PRODUCT", "xl_product(json_agg($1))", 1}, {"STDEV", "stddev($1)", 1}, {"STDEVP", "stddev_pop($1)", 1}, {"VAR", "variance($1)", 1}, {"VARP", "var_pop($1)", 1}, {"GET", "(CASE count(*) WHEN 1 THEN min($1) WHEN 0 THEN xl_na() ELSE xl_real('NaN'::double precision) END)", 0}};
    BlNode **a = n->a; size_t i = 0; while (i < sizeof f / sizeof *f && strcmp(f[i].name, what)) i++; if (i == sizeof f / sizeof *f) { bl_no(b, "%s is not ready", n->fn->name); return 0; }
    const int t = a[0]->op == BN_NAME && !bl_let(v, a[0]->s) ? bl_table(b, a[0]->s) : -1; if (t < 0) { bl_no(b, "%s: the name of a table was expected", n->fn->name); return 0; }
    if (v->mode == BE_GIN || (v->mode == BE_GROUP && !t)) { bl_no(b, "%s works on a whole table, not on a group: use SUMIFS and its like", n->fn->name); return 0; }
    if (a[2]->op != BN_LIST) { bl_no(b, "the criteria are a list such as {\"region\",\"amount\";\"East\",\">10\"}%s", ""); return 0; }
    const BlCol *c = t ? b->tab[t].c : b->c; const uint32_t many = t ? b->tab[t].n : b->n; BlEnv in = *v; in.mode = BE_IN; in.tab = (uint32_t)t; in.alone = in.cols = 0; const char *from = bl_source(b, in.tab, &in.alias), *x = "1"; char cls = 'n'; int64_t k = 0;
    if (a[1]->op != BN_NONE) {
        BlNode col; memset(&col, 0, sizeof col); col.op = BN_COL; col.s = a[1]->s; int at = a[1]->op == BN_TEXT || a[1]->op == BN_COL || a[1]->op == BN_NAME ? bl_col(c, many, a[1]->s) : -1;
        if (bl_whole(a[1], &k)) for (uint32_t z = 0; z < many; z++) if (!c[z].hide && !--k) at = (int)z;
        if (at < 0) { bl_no(b, "%s: the column is given by its name or its number", n->fn->name); return 0; }
        col.s = c[at].name; if (!(x = bl_text(b, &in, &col, 'v', &cls))) return 0;
        const char first = f[i].num ? 'n' : 0; if (f[i].num) { x = bl_typed(b, x, cls, &first); if (cls != 'd' && cls != 'm') cls = 'n'; }
    } else if (strncmp(what, "COUNT", 5)) { bl_no(b, "%s needs a column", n->fn->name); return 0; }
    WJDoc d; wj_init(&d); const char *names[64]; uint32_t cols = 0, rows = 0; WJBuf q = {0}; const int64_t r = wj_parse(&d, (const uint8_t *)a[2]->s, strlen(a[2]->s)); const int lines = r >= 0 && d.node[r].n && d.node[r + 1].t == WJ_ARR; uint64_t line = (uint64_t)r + 1;
    if (!lines || d.node[r].n < 2) bl_no(b, "the criteria need the names of columns and at least one row below them");
    for (uint32_t y = 0; lines && y < d.node[r].n && !b->bad; y++, line = wj_next(&d, line)) {
        uint64_t p = line + 1; uint32_t some = 0; if (y) vu_s(&q, rows++ ? " OR (" : "(");
        for (uint32_t z = 0; z < d.node[line].n && z < 64 && !b->bad; z++, p = wj_next(&d, p)) {
            BlNode cell, col; BlIf g; memset(&cell, 0, sizeof cell); memset(&col, 0, sizeof col); WJBuf u = {0}; const int text = d.node[p].t == WJ_STR; if (text) wjb_put(&u, d.text + d.node[p].v.s.a, d.node[p].v.s.b); else wj_dump(&d, p, 0, &u);
            char *s = bl_keep(b, &u); if (!y) { names[cols++] = s; if (bl_col(c, many, s) < 0) bl_no(b, "the criteria name no column of the table: '%.60s'", s); continue; }
            if (!*s || z >= cols) continue;
            if (text && !strpbrk(s, "<>=*?~")) { double num; if (!bl_number(s, &num)) { bl_f(&u, "%s*", s); s = bl_keep(b, &u); } }      /* a text fits all that begin with it */
            cell.op = BN_TEXT; cell.s = s; col.op = BN_COL; col.s = names[z]; if (bl_cond(b, &in, &col, v, &cell, &g)) break;
            bl_f(&q, some++ ? " AND %s" : "%s", g.sql);
        }
        if (y) vu_s(&q, some ? ")" : "true)");
    }
    wj_free(&d); if (b->bad) { free(q.p); return 0; }
    const char *cond = bl_keep(b, &q); WJBuf g = {0}; bl_fill(&g, f[i].sql, &x, 1, NULL); const char *agg = bl_keep(b, &g); bl_f(w, "(SELECT %s FROM %s WHERE %s)", agg, from, cond); return !strcmp(what, "GET") ? cls : strncmp(what, "M", 1) ? 'n' : cls;
}
static char bl_special(Bl *b, const BlEnv *v, const BlNode *n, const char *h, WJBuf *w) {
    BlNode **a = n->a; const uint32_t na = n->na; char c = 0, z; const char *x, *y; int64_t i, j;
#define IS(t) (!strcmp(h, t))
    if (IS("IF")) { if (!(x = bl_text(b, v, a[0], 'b', NULL)) || !(y = bl_text(b, v, a[1], 'v', &c))) return 0; const char *e = "false"; z = 'b'; if (na > 2 && !(e = bl_text(b, v, a[2], 'v', &z))) return 0; bl_f(w, "(CASE WHEN %s THEN %s ELSE %s END)", x, y, e); return a[1]->op == BN_NONE ? z : na > 2 && a[2]->op == BN_NONE ? c : bl_same(c, z); }
    if (IS("IFS") || IS("SWITCH")) {
        const int sw = IS("SWITCH"); char kc = 0; const char *key = NULL; uint32_t k = (uint32_t)sw; vu_s(w, "(CASE"); if (sw && !(key = bl_text(b, v, a[0], 'v', &kc))) return 0;
        if (!sw && na & 1) { bl_no(b, "every test needs a value behind it"); return 0; }
        for (; k + 1 < na; k += 2) { if (sw) { if (!(x = bl_text(b, v, a[k], 'v', &z))) return 0; if (kc == 'n' && z == 'n') bl_f(w, " WHEN %s = %s", key, x); else bl_f(w, " WHEN xl_cmp(%s, %s) = 0", key, x); } else { if (!(x = bl_text(b, v, a[k], 'b', NULL))) return 0; bl_f(w, " WHEN %s", x); } if (!(y = bl_text(b, v, a[k + 1], 'v', &z))) return 0; bl_f(w, " THEN %s", y); c = c ? bl_same(c, z) : z; }
        if (k < na) { if (!(x = bl_text(b, v, a[k], 'v', &z))) return 0; bl_f(w, " ELSE %s END)", x); return c ? bl_same(c, z) : z; }
        vu_s(w, " ELSE xl_na() END)"); return c;
    }
    if (IS("CHOOSE")) { if (!(x = bl_text(b, v, a[0], 'n', NULL))) return 0; bl_f(w, "(CASE floor(%s)", x); for (uint32_t k = 1; k < na; k++) { if (!(y = bl_text(b, v, a[k], 'v', &z))) return 0; bl_f(w, " WHEN %u THEN %s", k, y); c = c ? bl_same(c, z) : z; } vu_s(w, " ELSE xl_na() END)"); return c; }
    if (IS("IFERROR") || IS("IFNA")) { if (!(x = bl_text(b, v, a[0], 'v', &c)) || !(y = bl_text(b, v, a[1], 'v', &z))) return 0; bl_f(w, IS("IFNA") ? "ifna(%s, %s)" : "iferror(%s, %s)", x, y); return bl_same(c, z); }
    if (IS("ISERROR") || IS("ISNA") || IS("ISERR")) { if (!(x = bl_text(b, v, a[0], 'v', &c))) return 0; bl_f(w, IS("ISNA") ? "isna(%s)" : IS("ISERR") ? "iserr(%s)" : "iserror(%s)", x); return 'b'; }
    if (IS("AND") || IS("OR") || IS("XOR")) {                        /* over all cells of a list */
        BlEnv e = *v; e.cols = 0; int many = 0; for (uint32_t k = 0; k < na; k++) many |= v->agg ? bl_wide(b, a[k], v) : na == 1 && bl_lists(b, a[k], &e);
        if (many) {
            vu_s(w, IS("XOR") ? "(mod(" : "("); for (uint32_t k = 0; k < na; k++) {
                if (k) vu_s(w, IS("AND") ? " AND " : IS("OR") ? " OR " : " + ");
                if (bl_wide(b, a[k], v)) { if (bl_over(b, v, IS("AND") ? "coalesce(bool_and(xl_n($1) <> 0), true)" : IS("OR") ? "coalesce(bool_or(xl_n($1) <> 0), false)" : "count(*) FILTER (WHERE xl_n($1) <> 0)", &a[k], "r", 1, w, NULL)) return 0; } else { if (!(x = bl_text(b, v, a[k], 'b', NULL))) return 0; bl_f(w, IS("XOR") ? "(%s)::int" : "%s", x); }
            }
            vu_s(w, IS("XOR") ? ", 2) = 1)" : ")"); return 'b';
        }
    }
    if (IS("AND") || IS("OR") || IS("XOR")) { vu_s(w, IS("XOR") ? "(mod(" : "("); for (uint32_t k = 0; k < na; k++) { if (!(x = bl_text(b, v, a[k], 'b', NULL))) return 0; bl_f(w, IS("XOR") ? k ? " + (%s)::int" : "(%s)::int" : !k ? "%s" : IS("AND") ? " AND %s" : " OR %s", x); } vu_s(w, IS("XOR") ? ", 2) = 1)" : ")"); return 'b'; }
    if (IS("LET")) { if (!(na & 1) || na < 3) { bl_no(b, "LET takes names with their values, and a formula at the end"); return 0; } return bl_letting(b, v, n, 0, w); }
    if (IS("LAMBDA")) { bl_no(b, "a LAMBDA is called with ( ) behind it, or given to MAP, REDUCE, SCAN, BYROW, BYCOL, MAKEARRAY, GROUPBY or PIVOTBY"); return 0; }
    if (IS("ISOMITTED")) { const BlLet *l = a[0]->op == BN_NAME ? bl_let(v, a[0]->s) : NULL; if (!l) { bl_no(b, "ISOMITTED takes a name of a LAMBDA"); return 0; } while (l && l->val->op == BN_NAME) { const BlEnv q = bl_at(v, l); const BlLet *m = bl_let(&q, l->val->s); if (!m) break; l = m; } vu_s(w, l->val->op == BN_NONE ? "true" : "false"); return 'b'; }
    if (IS("MAP") || IS("REDUCE") || IS("SCAN") || IS("BYROW") || IS("BYCOL") || IS("MAKEARRAY") || IS("GROUPBY") || IS("PIVOTBY")) return bl_loops(b, v, n, h, w);
    if (IS("SUM")) { if (na == 1 && !bl_wide(b, a[0], v)) return bl_as(b, v, a[0], 'n', w); return bl_many(b, v, n, "coalesce(sum($1), 0)", "$1", "+", 1, w); }
    if (IS("COUNT") || IS("COUNTA")) {
        const int any = IS("COUNTA"); if (na > 1) vu_s(w, "(");
        for (uint32_t k = 0; k < na; k++) {
            if (k) vu_s(w, " + ");
            if (bl_wide(b, a[k], v)) { WJBuf q = {0}; if (bl_over(b, v, "$1", &a[k], "r", 1, &q, &c)) { free(q.p); return 0; } free(q.p); if (bl_over(b, v, any ? c == 't' ? "count(nullif($1, ''))" : "count($1)" : c == 't' || c == 'x' ? "(count($1) * 0)" : c == 'v' ? "count(CASE WHEN typeof($1) IN ('text', 'boolean', 'json') THEN NULL ELSE $1 END)" : "count($1)", &a[k], "r", 1, w, NULL)) return 0; c = 0; }
            else { if (!(x = bl_text(b, v, a[k], 'v', &c))) return 0; bl_f(w, any ? "(%s IS NOT NULL)::int" : c == 't' ? "(%s IS NULL AND false)::int" : "(%s IS NOT NULL)::int", x); }
        }
        if (na > 1) vu_s(w, ")");
        return 'n';
    }
    if (IS("MIN") || IS("MAX")) { const int lo = IS("MIN"); return bl_many(b, v, n, lo ? "min($1)" : "max($1)", "$1", lo ? "least" : "greatest", 0, w); }
    if (IS("AVERAGE") || IS("STDEV") || IS("STDEVP") || IS("VAR") || IS("VARP")) {      /* of values that stand beside each other */
        WJBuf q = {0}; for (uint32_t k = 0; k < na; k++) { if (!(x = bl_text(b, v, a[k], 'v', &c))) { free(q.p); return 0; } bl_f(&q, k ? ", %s" : "%s", x); }
        x = bl_keep(b, &q); const int whole = h[strlen(h) - 1] == 'P';
        if (IS("AVERAGE")) bl_f(w, "((xl_sumproduct(json_build_array(%s), json_build_array(", x); else bl_f(w, h[0] == 'S' ? "sqrt(xl_devsq(json_build_array(%s))::double precision / nullif(num_nonnulls(%s)%s, 0))" : "(xl_devsq(json_build_array(%s))::double precision / nullif(num_nonnulls(%s)%s, 0))", x, x, whole ? "" : " - 1");
        if (IS("AVERAGE")) { for (uint32_t k = 0; k < na; k++) vu_s(w, k ? ", 1" : "1"); bl_f(w, ")))::double precision / num_nonnulls(%s))", x); }
        return 'n';
    }
    if (IS("GCD") || IS("LCM")) { if (na == 1 && bl_wide(b, a[0], v)) return bl_over(b, v, IS("GCD") ? "xl_gcd(json_agg($1))" : "xl_lcm(json_agg($1))", a, "r", 1, w, NULL) ? 0 : 'n'; for (uint32_t k = 1; k < na; k++) vu_s(w, IS("GCD") ? "gcd(" : "lcm("); for (uint32_t k = 0; k < na; k++) { if (!(x = bl_text(b, v, a[k], 'n', NULL))) return 0; bl_f(w, k ? ", (%s)::bigint)" : "(%s)::bigint", x); } return 'n'; }
    if (IS("SUMPRODUCT")) {
        BlNode *p = a[0]; for (uint32_t k = 1; k < na; k++) { BlNode *q = (BlNode *)bl_get(b, sizeof *q); q->op = BN_BIN; q->sign = '*'; q->a = (BlNode **)bl_get(b, 2 * sizeof q); q->a[0] = p; q->a[1] = a[k]; q->na = 2; p = q; }
        c = 'n'; return bl_over(b, v, "coalesce(sum($1), 0)", &p, "r", 1, w, &c) ? 0 : 'n';
    }
    if (IS("SERIESSUM")) { const char *q[4]; for (int k = 0; k < 3; k++) if (!(q[k] = bl_text(b, v, a[k], 'n', NULL))) return 0; bl_f(w, "xl_seriessum(%s, %s, %s", q[0], q[1], q[2]); if (na == 4 && a[3]->op == BN_LIST) { WJDoc d; wj_init(&d); const int64_t r = wj_parse(&d, (const uint8_t *)a[3]->s, strlen(a[3]->s)); for (uint64_t k = 0, p = (uint64_t)r + 1; r >= 0 && k < d.node[r].n; k++, p = wj_next(&d, p)) { vu_s(w, ", "); wj_dump(&d, p, 0, w); } wj_free(&d); } else for (uint32_t k = 3; k < na; k++) { if (!(x = bl_text(b, v, a[k], 'n', NULL))) return 0; bl_f(w, ", %s", x); } vu_s(w, ")"); return 'n'; }
    if (IS("NPV")) { if (!(x = bl_text(b, v, a[0], 'n', NULL))) return 0; if (na == 2 && bl_wide(b, a[1], v)) return bl_over(b, v, "xl_npv(json_agg($2), $1)", a, "nr", 2, w, NULL) ? 0 : 'n'; if (na == 2 && a[1]->op == BN_LIST) { bl_f(w, "xl_npv((%q)::json, %s)", a[1]->s, x); return 'n'; } vu_s(w, "xl_npv(json_build_array("); for (uint32_t k = 1; k < na; k++) { if (!(y = bl_text(b, v, a[k], 'n', NULL))) return 0; bl_f(w, k > 1 ? ", %s" : "%s", y); } bl_f(w, "), %s)", x); return 'n'; }
    if (IS("PROB")) return bl_over(b, v, "xl_prob(json_agg($1), json_agg($2), $3, $4)", a, "rrnn", na, w, NULL) ? 0 : 'n';
    if (IS("Z.TEST")) return bl_over(b, v, na > 2 ? "xl_z_test(json_agg($1), $2, $3)" : "xl_z_test(json_agg($1), $2)", a, "rnn", na, w, NULL) ? 0 : 'n';
    if (IS("SUMIF") || IS("AVERAGEIF")) return bl_ifs(b, v, IS("SUMIF") ? "sum($1)" : "avg($1)", na > 2 && a[2]->op != BN_NONE ? a[2] : a[0], a, 2, IS("SUMIF"), w) ? 'n' : 0;
    if (IS("SUMIFS")) return bl_ifs(b, v, "sum($1)", a[0], a + 1, na - 1, 1, w);
    if (IS("AVERAGEIFS")) return bl_ifs(b, v, "avg($1)", a[0], a + 1, na - 1, 0, w);
    if (IS("MINIFS") || IS("MAXIFS")) return bl_ifs(b, v, IS("MINIFS") ? "min($1)" : "max($1)", a[0], a + 1, na - 1, 0, w);
    if (IS("COUNTIF") || IS("COUNTIFS")) return bl_ifs(b, v, "count(*)", NULL, a, na, 1, w);
    if (IS("SUBTOTAL") || IS("AGGREGATE")) {
        static const char *const f[] = {"AVERAGE", "COUNT", "COUNTA", "MAX", "MIN", "PRODUCT", "STDEV.S", "STDEV.P", "SUM", "VAR.S", "VAR.P", "MEDIAN", "MODE.SNGL", "LARGE", "SMALL", "PERCENTILE.INC", "QUARTILE.INC", "PERCENTILE.EXC", "QUARTILE.EXC"}; const int ag = IS("AGGREGATE");
        if (!bl_whole(a[0], &i)) { bl_no(b, "the number of the function is a plain number"); return 0; } if (!ag && i > 100) i -= 100;
        if (i < 1 || i > (ag ? 19 : 11)) { bl_no(b, "there is no function %lld here", (long long)i); return 0; }
        return bl_again(b, v, f[i - 1], a + 1 + ag, ag && i >= 14 ? 2 : 1, w);
    }
    if (IS("RANK") || IS("RANK.AVG")) {
        const int avg = IS("RANK.AVG"); i = 0; if (na > 2 && !bl_whole(a[2], &i)) { bl_no(b, "the order is 0 or 1"); return 0; }
        if (v->mode != BE_ROW && v->mode != BE_IN) { bl_no(b, "RANK stands in a formula for rows"); return 0; }
        if (!bl_lone(v) && a[0]->s && a[1]->s && bl_plainref(a[0]) && bl_plainref(a[1]) && !a[1]->tab && !strcasecmp(a[0]->s, a[1]->s) && bl_whose(b, a[1], v) == 0) {
            if (!(x = bl_text(b, v, a[0], 'v', NULL))) return 0;
            b->win = 1; bl_f(w, "(CASE WHEN %s IS NULL THEN xl_na() ELSE rank() OVER (ORDER BY %s %s NULLS LAST)", x, x, i ? "ASC" : "DESC"); if (avg) bl_f(w, " + (count(*) OVER (PARTITION BY %s) - 1) / 2.0", x); vu_s(w, " END)"); return 'n';
        }
        return bl_over(b, v, avg ? i ? "(CASE WHEN count(*) FILTER (WHERE $2 = $1) = 0 THEN xl_na() ELSE count(*) FILTER (WHERE $2 < $1) + (count(*) FILTER (WHERE $2 = $1) + 1) / 2.0 END)" : "(CASE WHEN count(*) FILTER (WHERE $2 = $1) = 0 THEN xl_na() ELSE count(*) FILTER (WHERE $2 > $1) + (count(*) FILTER (WHERE $2 = $1) + 1) / 2.0 END)"
            : i ? "(CASE WHEN count(*) FILTER (WHERE $2 = $1) = 0 THEN xl_na() ELSE count(*) FILTER (WHERE $2 < $1) + 1 END)" : "(CASE WHEN count(*) FILTER (WHERE $2 = $1) = 0 THEN xl_na() ELSE count(*) FILTER (WHERE $2 > $1) + 1 END)", a, "nr", 2, w, NULL) ? 0 : 'n';
    }
    if (IS("CONCAT") || IS("TEXTJOIN")) {
        const int tj = IS("TEXTJOIN"); const uint32_t from = tj ? 2 : 0; const char *sep = "''", *skip = "true";
        if (tj && (!(sep = bl_text(b, v, a[0], 't', NULL)) || !(skip = bl_text(b, v, a[1], 'b', NULL)))) return 0;
        int cols = 0, lists = 0; for (uint32_t k = from; k < na; k++) { cols += bl_wide(b, a[k], v); BlEnv e0 = *v; e0.cols = 0; lists += bl_lists(b, a[k], &e0); }
        if (cols && v->mode != BE_GIN && na == from + 1 && (tj || lists || v->mode == BE_GROUP || a[from]->op == BN_COL)) { BlNode *q[2] = {a[from], tj ? a[0] : NULL}; const int yes = !strcmp(skip, "true"); return bl_over(b, v, tj ? yes ? "string_agg(nullif(xl_general($1), ''), $2)" : "string_agg(xl_general($1), $2)" : "string_agg(xl_general($1), '')", q, "rt", tj ? 2 : 1, w, NULL) ? 0 : 't'; }
        if (lists) {
            const int group = v->mode == BE_GROUP; WJBuf q = {0}; vu_s(&q, "xl_flat(xl_vstack("); for (uint32_t k = from; k < na; k++) { BlSh sh; const char *l = bl_as_list(b, v, a[k], &sh, NULL); if (!l) { free(q.p); return 0; } bl_f(&q, k > from ? ", xl_tocol(%s)" : "xl_tocol(%s)", l); }
            vu_s(&q, "))"); const char *f = bl_keep(b, &q); const uint32_t al = ++b->nalias; if (group) { bl_f(w, "xl_each(0, %u, 0, ", (unsigned)v->slots); bl_f(&q, "xl_arg(%u)", (unsigned)v->slots); }
            bl_f(w, !strcmp(skip, "true") && tj ? "(SELECT string_agg(nullif(xl_general(b%u.v), ''), %s) FROM unnest(%s) AS b%u(v))" : "(SELECT string_agg(xl_general(b%u.v), %s) FROM unnest(%s) AS b%u(v))", al, sep, group ? bl_keep(b, &q) : f, al); if (group) bl_f(w, ", %s)", f);
            return 't';
        }
        if (tj) bl_f(w, "xl_textjoin(%s, %s", sep, skip); else vu_s(w, "xl_join(");
        for (uint32_t k = from; k < na; k++) { if (!(x = bl_text(b, v, a[k], 'v', NULL))) return 0; bl_f(w, tj || k ? ", %s" : "%s", x); } vu_s(w, ")"); return 't';
    }
    if (IS("T")) { if (!(x = bl_text(b, v, a[0], 'v', &c))) return 0; if (c == 't') vu_s(w, x); else if (c == 'v') bl_f(w, "(CASE WHEN typeof(%s) = 'text' THEN %s ELSE '' END)", x, x); else vu_s(w, "''"); return 't'; }
    if (IS("ISNUMBER") || IS("ISTEXT") || IS("ISNONTEXT") || IS("ISLOGICAL") || IS("TYPE")) {
        if (!(x = bl_text(b, v, a[0], 'v', &c))) return 0;
        if (IS("ISNUMBER")) { if (c == 'v') bl_f(w, "(NOT iserror(%s) AND coalesce(typeof(try(%s)) NOT IN ('text', 'boolean', 'json', 'null'), false))", x, x); else if (strchr("ndm", c)) bl_f(w, "(NOT iserror(%s) AND try(%s) IS NOT NULL)", x, x); else vu_s(w, "false"); }
        else if (IS("ISLOGICAL")) { if (c == 'v') bl_f(w, "coalesce(typeof(try(%s)) = 'boolean', false)", x); else if (c == 'b') bl_f(w, "(try(%s) IS NOT NULL)", x); else vu_s(w, "false"); }
        else if (IS("TYPE")) bl_f(w, "(CASE WHEN iserror(%s) THEN 16 WHEN typeof(try(%s)) = 'text' THEN 2 WHEN typeof(try(%s)) = 'boolean' THEN 4 WHEN typeof(try(%s)) = 'json' THEN 64 ELSE 1 END)", x, x, x, x);
        else { const char *no = IS("ISNONTEXT") ? "NOT " : ""; if (c == 'v') bl_f(w, "(%scoalesce(typeof(try(%s)) = 'text', false))", no, x); else if (c == 't') bl_f(w, "(%s(try(%s) IS NOT NULL))", no, x); else vu_s(w, *no ? "true" : "false"); }
        return IS("TYPE") ? 'n' : 'b';
    }
    if (!strncmp(h, "NETWORKDAYS", 11) || !strncmp(h, "WORKDAY", 7)) {
        const int intl = strstr(h, "INTL") != NULL, net = *h == 'N'; const uint32_t hol = 2 + (uint32_t)intl; if (!(x = bl_text(b, v, a[0], 'd', NULL)) || !(y = bl_text(b, v, a[1], net ? 'd' : 'n', NULL))) return 0;
        bl_f(w, net ? intl ? "xl_networkdays_intl(%s, %s" : "xl_networkdays(%s, %s" : intl ? "xl_workday_intl(%s, trunc(%s)::int" : "xl_workday(%s, trunc(%s)::int", x, y);
        if (intl) { x = "1"; if (na > 2 && a[2]->op != BN_NONE && !(x = bl_text(b, v, a[2], 'v', NULL))) return 0; bl_f(w, ", %s", x); }
        if (na > hol && a[hol]->op != BN_NONE) { vu_s(w, ", "); if (a[hol]->op == BN_LIST) bl_f(w, "(%q)::json", a[hol]->s); else if (bl_wide(b, a[hol], v)) { if (bl_over(b, v, "json_agg($1)", &a[hol], "r", 1, w, NULL)) return 0; } else { if (!(x = bl_text(b, v, a[hol], 'd', NULL))) return 0; vu_s(w, x); } }
        vu_s(w, ")"); return net ? 'n' : 'd';
    }
    if (IS("REGEXEXTRACT")) {
        const char *q; i = 0; if (na > 2 && a[2]->op != BN_NONE && (!bl_whole(a[2], &i) || i < 0 || i > 2)) { bl_no(b, "what is 0 for the first, 1 for all of them, 2 for its groups"); return 0; }
        if (!(x = bl_text(b, v, a[0], 't', NULL)) || !(y = bl_text(b, v, a[1], 't', NULL)) || !(q = na > 3 ? bl_text(b, v, a[3], 'n', NULL) : "0")) return 0;
        bl_f(w, "coalesce(%s(%s, %s, (CASE WHEN (%s) <> 0 THEN 'i' ELSE '' END)), xl_na())", !i ? "regexp_substr" : i == 1 ? "xl_rall" : "regexp_match", x, y, q); return i ? 'x' : 't';
    }
    if (IS("ROW")) { if (v->mode != BE_ROW || v->alone) { bl_no(b, "ROW stands in a formula for rows"); return 0; } b->win = 1; vu_s(w, "row_number() OVER ()"); return 'n'; }
    if (IS("TAKE") || IS("DROP") || IS("EXPAND")) {
        BlSh sh; if (!(x = bl_as_list(b, v, a[0], &sh, NULL))) return 0;
        bl_f(w, IS("TAKE") ? "xl_take(%s" : IS("DROP") ? "xl_drop(%s" : "xl_expand(%s", x); for (uint32_t k = 1; k < na; k++) { if (!(y = a[k]->op == BN_NONE ? "NULL" : bl_text(b, v, a[k], k < 3 ? 'n' : 'v', NULL))) return 0; bl_f(w, ", %s", y); }
        vu_s(w, ")"); bl_shape(b, n, &sh, 1); return 'a';
    }
    if (IS("COLUMN")) { const int k = a[0]->op == BN_COL || a[0]->op == BN_NAME ? bl_col(b->c, b->n, a[0]->s) : -1; const int t = a[0]->op == BN_COL && a[0]->tab ? bl_table(b, a[0]->tab) : 0; const BlCol *q = t > 0 ? b->tab[t].c : b->c; const int at = t > 0 ? bl_col(q, b->tab[t].n, a[0]->s) : k; if (at < 0 || t < 0) { bl_no(b, "COLUMN takes the name of a column"); return 0; } uint32_t many = 0; for (int z = 0; z <= at; z++) many += !q[z].hide; bl_f(w, "%u", many); return 'n'; }
    if ((IS("COLUMNS") || IS("ROWS")) && bl_lists(b, a[0], v)) { const char *l = bl_as_list(b, v, a[0], NULL, NULL); if (!l) return 0; bl_f(w, IS("ROWS") ? "xl_nrows(%s)" : "xl_ncols(%s)", l); return 'n'; }
    if (IS("ROWS")) { const int t = bl_whose(b, a[0], v); if (t < 0) { bl_no(b, "a table, a column or a list was expected"); return 0; } if (v->mode == BE_GROUP && !t) { vu_s(w, "count(*)"); return 'n'; } if (v->mode == BE_GIN) { bl_no(b, "ROWS within a function of a whole column"); return 0; } const char *al, *f = bl_source(b, (uint32_t)t, &al); bl_f(w, "(SELECT count(*) FROM %s)", f); return 'n'; }
    if (*h == 'D' && h[1] != 'O') return bl_dfunction(b, v, n, h + 1, w);
    if (IS("COLUMNS")) { const char *k, *r; const int t = bl_nth(b, a[0], v, 1, &k, &r, &c); if (t < 0) return 0; uint32_t many = 0; for (uint32_t q = 0; q < (t ? b->tab[t].n : b->n); q++) many += !(t ? b->tab[t].c : b->c)[q].hide; bl_f(w, "%u", many); return 'n'; }
    if ((IS("XLOOKUP") || IS("XMATCH") || IS("MATCH") || IS("LOOKUP") || IS("VLOOKUP") || IS("HLOOKUP") || IS("INDEX")) && bl_listed(b, v, n, h)) return bl_look(b, v, n, h, w);
    if (IS("XLOOKUP")) { i = 0; if (na > 4 && a[4]->op != BN_NONE && (!bl_whole(a[4], &i) || i < -1 || i > 2)) { bl_no(b, "match is -1, 0, 1 or 2"); return 0; } j = 1; if (na > 5 && a[5]->op != BN_NONE && (!bl_whole(a[5], &j) || !j || j < -2 || j > 2)) { bl_no(b, "search is 1, -1, 2 or -2"); return 0; } return bl_find(b, v, a[0], a[1], NULL, a[2], NULL, 0, (int)i, j < 0, na > 3 && a[3]->op != BN_NONE ? a[3] : NULL, w); }
    if (IS("XMATCH")) { i = 0; if (na > 2 && a[2]->op != BN_NONE && (!bl_whole(a[2], &i) || i < -1 || i > 2)) { bl_no(b, "match is -1, 0, 1 or 2"); return 0; } j = 1; if (na > 3 && a[3]->op != BN_NONE && (!bl_whole(a[3], &j) || !j || j < -2 || j > 2)) { bl_no(b, "search is 1, -1, 2 or -2"); return 0; } return bl_find(b, v, a[0], a[1], NULL, NULL, NULL, 0, (int)i, j < 0, NULL, w); }
    if (IS("MATCH")) { i = 1; if (na > 2 && a[2]->op != BN_NONE && (!bl_whole(a[2], &i) || i < -1 || i > 1)) { bl_no(b, "the kind is 1, 0 or -1"); return 0; } return bl_find(b, v, a[0], a[1], NULL, NULL, NULL, 0, i ? (int)-i : a[0]->op == BN_TEXT && strpbrk(a[0]->s, "*?") ? 2 : 0, i != 0, NULL, w); }
    if (IS("LOOKUP")) return bl_find(b, v, a[0], a[1], NULL, na > 2 ? a[2] : a[1], NULL, 0, -1, 1, NULL, w);
    if (IS("VLOOKUP")) { const char *k, *r; if (!bl_whole(a[2], &i)) { bl_no(b, "the number of the column is a plain number"); return 0; } j = 1; if (na > 3 && a[3]->op != BN_NONE && !bl_whole(a[3], &j)) { bl_no(b, "the last argument is TRUE or FALSE"); return 0; } if (na > 3 && a[3]->op == BN_NONE) j = 0; if (bl_nth(b, a[1], v, i, &k, &r, &c) < 0) return 0; return bl_find(b, v, a[0], a[1], k, NULL, r, c, j ? -1 : a[0]->op == BN_TEXT && strpbrk(a[0]->s, "*?") ? 2 : 0, j != 0, NULL, w); }
    if (IS("INDEX")) {
        const char *k = NULL, *r = NULL; const BlNode *m = a[1]; if (!bl_join(b, v)) return 0;
        if (a[0]->op == BN_NAME && !bl_let(v, a[0]->s) && bl_col(b->c, b->n, a[0]->s) < 0) { if (na < 3 || !bl_whole(a[2], &i)) { bl_no(b, "INDEX of a table needs the number of a column"); return 0; } if (bl_nth(b, a[0], v, i, &k, &r, &c) < 0) return 0; }
        const int tab = bl_whose(b, a[0], v); if (tab < 0) { bl_no(b, "a column was expected, such as Prices[Cost]"); return 0; }
        if (!r && m->op == BN_CALL && m->fn && (!strcmp(m->fn->name, "MATCH") || !strcmp(m->fn->name, "XMATCH")) && m->na > 1 && bl_whose(b, m->a[1], v) == tab) { const int xm = *m->fn->name == 'X'; i = xm ? 0 : 1; if (m->na > 2 && m->a[2]->op != BN_NONE && !bl_whole(m->a[2], &i)) { bl_no(b, "the kind is a plain number"); return 0; } return bl_find(b, v, m->a[0], m->a[1], NULL, a[0], NULL, 0, xm ? (int)i : (int)-i, !xm && i, NULL, w); }
        BlEnv in = *v; in.mode = BE_IN; in.cols = in.alone = 0; in.tab = (uint32_t)tab; const char *from = bl_source(b, in.tab, &in.alias); if (r) { WJBuf q = {0}; bl_f(&q, "%s.%i", in.alias, r); x = bl_keep(b, &q); } else if (!(x = bl_text(b, &in, a[0], 'v', &c))) return 0;
        if (!(y = bl_text(b, v, m, 'n', NULL))) return 0;
        if (bl_lone(v)) { bl_f(w, "coalesce((SELECT v FROM (SELECT row_number() OVER () AS k, %s AS v FROM %s) AS q WHERE k = floor(%s)), xl_na())", x, from, y); return c; }
        const uint32_t q = ++b->njoin; bl_f(&b->joins, " LEFT JOIN (SELECT row_number() OVER () AS k, %s AS v, 1 AS y FROM %s) AS j%u ON j%u.k = try(%s)", x, from, q, q, y); bl_f(w, "(CASE WHEN j%u.y IS NULL THEN xl_na() ELSE j%u.v END)", q, q); return c;
    }
#undef IS
    bl_no(b, "%s is not ready", n->fn->name); return 0;
}
static void bl_shape(Bl *b, const BlNode *n, const BlSh *s, uint32_t many) {      /* what is known of the list that a function gives, from those that it took */
    const char *h = n->fn->name; const BlSh none = {"v", 0, NULL}, *a = many ? &s[0] : &none; int64_t i;
#define IS(t) (!strcmp(h, t))
    if (IS("FILTER") || IS("SORT") || IS("SORTBY") || IS("UNIQUE") || IS("CHOOSEROWS") || ((IS("TAKE") || IS("DROP")) && n->na < 3)) { b->sh = *a; return; }
    if (IS("TAKE") && a->n && bl_whole(n->a[2], &i) && i > 0 && i <= a->n) { bl_kind(b, a->el, (uint32_t)i, a->nm); return; }
    if (IS("CHOOSECOLS") && a->n) {
        char *el = (char *)bl_get(b, n->na + 1ull); const char **nm = (const char **)bl_get(b, n->na * sizeof *nm); uint32_t k = 1;
        for (; k < n->na; k++) { if (!bl_whole(n->a[k], &i)) break; if (i < 0) i += a->n + 1; if (i < 1 || i > a->n) break; el[k - 1] = bl_nth_of(a, (uint32_t)i - 1); nm[k - 1] = a->nm ? a->nm[i - 1] : NULL; }
        if (k == n->na) { bl_kind(b, el, k - 1, a->nm ? nm : NULL); return; }
    }
    if (IS("HSTACK") && many == n->na) {
        uint32_t all = 0; int nm = 1; for (uint32_t k = 0; k < many; k++) { if (!s[k].n) { bl_kind(b, "v", 0, NULL); return; } all += s[k].n; nm &= s[k].nm != NULL; }
        BlSh o = s[0]; const char **q = (const char **)bl_get(b, all * sizeof *q); uint32_t at = 0; for (uint32_t k = 0; k < many; k++) { if (k) { o.el = bl_cat(b, &o, &s[k]); o.n += s[k].n; } for (uint32_t z = 0; nm && z < s[k].n; z++) q[at++] = s[k].nm[z]; }
        bl_kind(b, o.el, o.n, nm ? q : NULL); return;
    }
    char c = many ? bl_cell_of(a) : 'n'; const int all = IS("VSTACK"); for (uint32_t k = 1; all && k < many; k++) if (bl_cell_of(&s[k]) != c) c = 'v';
    if (IS("VSTACK") && many == n->na && a->n) { int same = 1; for (uint32_t k = 1; k < many; k++) same &= s[k].n == a->n && !strcmp(s[k].el, a->el); if (same) { b->sh = *a; return; } }
    if (IS("TEXTSPLIT")) c = 't'; else if (IS("EXPAND") || IS("WRAPROWS") || IS("WRAPCOLS")) c = n->na > 2 && c != 't' ? 'v' : c; else if (IS("SEQUENCE") || IS("RANDARRAY") || IS("FREQUENCY") || IS("MODE.MULT") || !strncmp(h, "M", 1) || IS("LINEST") || IS("LOGEST") || IS("TREND") || IS("GROWTH")) c = 'n';
    bl_kind(b, bl_el(b, c), IS("TOCOL") || IS("FREQUENCY") || IS("MODE.MULT") ? 1 : 0, NULL);
#undef IS
}
static char bl_call(Bl *b, const BlEnv *v, const BlNode *n, WJBuf *w) {
    const BlFn *f = n->fn; const char *def, *t = f->sql, *bar = t; BlEnv e = *v; while ((bar = strchr(bar, '|')) && bar[1] == '|') bar += 2;      /* || joins texts */
    if (++e.deep > BL_DEEP) { bl_no(b, "the formula is too deep"); return 0; }
    if (b->bad) return 0;
    uint32_t need = 0; while (bl_arg(f, need, &def) && !def) need++;
    if (n->na < need && !(n->na == 1 && n->a[0]->op == BN_NONE)) { bl_no(b, "%s needs %u argument%s: %s", f->name, need, need == 1 ? "" : "s", f->args); return 0; }
    for (uint32_t k = 0; k < n->na; k++) if (!bl_arg(f, k, &def)) { bl_no(b, "%s takes no more than %u argument%s", f->name, k, k == 1 ? "" : "s"); return 0; }
    if (bl_lifts(b, n, v)) return bl_lift(b, v, n, w);
    const int fits = bl_fits(b, n, v);
    if (fits) {
        const char *y = bl_as_list(b, &e, n->a[0], NULL, NULL), *xs = n->na > 1 ? y ? bl_as_list(b, &e, n->a[1], NULL, NULL) : NULL : "NULL", *at = n->na < 3 || n->a[2]->op == BN_NONE ? "NULL" : xs ? fits == 2 ? bl_as_list(b, &e, n->a[2], NULL, NULL) : bl_text(b, &e, n->a[2], 'n', NULL) : NULL, *line = n->na > 3 ? at ? bl_text(b, &e, n->a[3], 'b', NULL) : NULL : "true"; if (!y || !line) return 0;
        bl_f(w, fits == 1 ? "xl_index(%s(%s, %s, %s, %s), 1)" : "%s(%s, %s, %s, %s)", *f->name == 'T' ? "xl_trends" : "xl_growths", y, xs, at, line); if (fits == 1) return 'n';
        bl_kind(b, "n", n->na < 2 || n->a[1]->op == BN_COL ? 1 : 0, NULL); return 'a';
    }
    if (bar && *t != '!') {                                          /* over one column, or over values beside each other */
        int cols = 0; for (uint32_t k = 0; k < n->na; k++) cols += n->a[k]->op == BN_LIST && n->na == 1 && strchr(bar, '(') == NULL && bar[1] != '!' ? 0 : bl_wide(b, n->a[k], v);
        if (cols && v->mode != BE_GIN) {
            if (n->na > 1) { bl_no(b, "%s takes one column, or several values of a row: [@name]", f->name); return 0; }
            char c = 'n'; const char *one = bl_dup(b, t, (uint64_t)(bar - t)); if (strstr(one, "xl_n(")) c = 0;
            return bl_over(b, &e, one, n->a, "r", 1, w, &c) ? 0 : f->ret;
        }
        t = bar + 1; if (*t != '!') { if (n->na == 1 && n->a[0]->op == BN_LIST) { bl_f(w, "%s(xl_flat((%q)::json))", t, n->a[0]->s); return f->ret; } bl_f(w, "%s(json_build_array(", t); for (uint32_t k = 0; k < n->na; k++) { const char *x = bl_text(b, &e, n->a[k], 'v', NULL); if (!x) return 0; bl_f(w, k ? ", %s" : "%s", x); } vu_s(w, "))"); return f->ret; }
    }
    if (*t == '!') {
        const char c = bl_special(b, &e, n, t + 1, w); if (!c || c == 'a' || f->ret != 'v' || !bl_own(f->name) || !strcmp(f->name, "LET") || !bl_lists(b, n, v)) return c;
        const char *el = NULL; for (uint32_t k = 0; k < n->na; k++) if (bl_lists(b, n->a[k], v)) { BlSh sh; if (!bl_as_list(b, v, n->a[k], &sh, NULL)) return 0; const char z = bl_cell_of(&sh); el = !el || *el == z ? bl_el(b, z) : "v"; }      /* IF and its like: one of the values is a list */
        bl_kind(b, el, 0, NULL); return 'a';
    }
    char ty[16]; int cols = 0; uint32_t k; const char *x[BL_ARGS]; BlNode *a[16];
    for (k = 0; k < 16 && bl_arg(f, k, &def); k++) { ty[k] = bl_arg(f, k, &def); if (ty[k] == 'l') ty[k] = 'r'; if (k >= n->na && def && !*def) break; if (ty[k] == 'r') cols = 1; if (k < n->na && n->a[k]->op != BN_NONE) { a[k] = n->a[k]; continue; } a[k] = (BlNode *)bl_get(b, sizeof *a[k]); a[k]->op = BN_NONE; if (def && *def) { a[k]->op = BN_NUM; a[k]->s = bl_dup(b, def, strlen(def)); if (ty[k] == 't') { a[k]->op = BN_TEXT; a[k]->s = bl_dup(b, def + 1, strlen(def) - 2); } else if (ty[k] == 'b') { a[k]->op = BN_BOOL; a[k]->row = *def == 't'; } } }
    if (cols) return bl_over(b, &e, t, a, ty, k, w, NULL) ? 0 : f->ret;
    const int call = !strchr(t, '('); uint32_t many = 0, nsh = 0; BlSh sh[8];
    static const char *const own[] = {"tensor", "matrix", "signal", "curve", "neural network", "loss", "vision", "sound", "film"}; int maths = 0; for (uint32_t i = 0; i < sizeof own / sizeof *own; i++) maths |= !strcmp(f->group, own[i]);      /* here an empty argument is one that was not given; in Excel's functions it is 0 */
    for (k = 0; k < BL_ARGS; k++) {
        const char c = bl_arg(f, k, &def); if (!c) break; if (k >= n->na && (!def || !*def)) break;
        if (c == 'a') { if (k >= n->na) x[k] = "NULL"; else { if (!(x[k] = bl_as_list(b, &e, n->a[k], nsh < 8 ? &sh[nsh] : NULL, NULL))) return 0; if (nsh < 8) nsh++; } many = k + 1; continue; }
        BlEnv one = e; if (f->ret == 'a') one.cols = 0;
        if (k < n->na && n->a[k]->op != BN_NONE) { if (!(x[k] = bl_text(b, &one, n->a[k], c, NULL))) return 0; } else x[k] = def && *def ? bl_dup(b, def, strlen(def)) : maths ? "NULL" : c == 'n' ? "0" : c == 't' ? "''" : "NULL";
        many = k + 1;
    }
    if (call) { if (!many && (!strcmp(t, "true") || !strcmp(t, "false") || !strcmp(t, "current_date"))) { vu_s(w, t); return f->ret; } bl_f(w, "%s(", t); for (k = 0; k < many; k++) bl_f(w, k ? ", %s" : "%s", x[k]); vu_s(w, ")"); }
    else bl_fill(w, t, x, many, NULL);
    if (f->ret == 'a') bl_shape(b, n, sh, nsh);
    return f->ret;
}
#endif
