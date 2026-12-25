/* utils/graphs/text.c: trees, graphs and state machines from JSON, in the shapes in which Vcol shows them: the exact reverse of tree_json, graph_json and machine_json. The types of the
 * fields are found from all values of the column, or given. The text only says what the values are: nothing in it is ever called. Part of vcol.c, after nested.c. */

typedef struct { uint8_t t; uint64_t a, b; } NjCell;                    /* WJ_*: INT and FLOAT their 8 bytes in a; STR, BIG, OBJ: b bytes at a in the text of the part (OBJ: JSON of an array or object) */
typedef struct { uint8_t *name; uint32_t nl; uint32_t kinds; NjCell *c; uint64_t n, cap; int used; char type[8]; } NjCol;     /* rows behind n are null. type: "", or what the source says */
/* marked: made from another format (files.c). What has a meaning is then called \1id, \1source .., and every other name is a field */
typedef struct { NjCol *f; uint32_t n, cap; W5Map names; WJBuf text; uint64_t rows; int marked, bad; } NjPart;             /* bad: a value nested too deep to be written as one */
#define NJ_DEEP (1 << 21)                                              /* how deep a tree may be as JSON; every level is a list and an object */
static void *nj_grow(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) abort(); return p; }
static const char *const NJ_KIND[] = {"tree", "graph", "machine", "code"};
static int nj_code(const W5In *src, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen);      /* utils/graphs/disasm.c */

static void nj_free(NjPart *p) { for (uint32_t k = 0; k < p->n; k++) { free(p->f[k].name); free(p->f[k].c); } free(p->f); free(p->text.p); w5map_free(&p->names); }
static int nj_name_is(const WJDoc *d, uint64_t key, const char *name, size_t n) { return d->node[key].v.s.b == n && !memcmp(d->text + d->node[key].v.s.a, name, n); }
/* the column with this name, made when it is not there */
static uint32_t nj_named(NjPart *p, const void *name, uint64_t nl) {
    int added = 0;
    const uint32_t k = (uint32_t)w5map_put(&p->names, (const uint8_t *)name, nl, &added);
    if (added) {
        if (p->n == p->cap) { p->cap = p->cap * 2 + 16; p->f = (NjCol *)nj_grow(p->f, p->cap * sizeof *p->f); }
        memset(&p->f[p->n], 0, sizeof *p->f);
        p->f[p->n].name = (uint8_t *)edit_xmalloc(nl + 1); if (nl) memcpy(p->f[p->n].name, name, nl);
        p->f[p->n++].nl = (uint32_t)nl;
    }
    return k;
}
/* the cell of a row that is there; b bytes at v for STR, BIG and OBJ, else the 8 bytes a */
static void nj_set(NjPart *p, uint32_t k, uint64_t row, uint8_t t, uint64_t a, const void *v, uint64_t b) {
    NjCol *c = &p->f[k];
    NjCell e = {t, a, 0};
    if (t == WJ_NULL) return;
    if (t == WJ_STR || t == WJ_BIG || t == WJ_OBJ) { e.a = p->text.n; e.b = b; wjb_put(&p->text, v, b); }
    if (row >= c->cap) { c->cap = row * 2 + 16; c->c = (NjCell *)nj_grow(c->c, c->cap * sizeof *c->c); }
    while (c->n <= row) c->c[c->n++] = (NjCell){WJ_NULL, 0, 0};
    c->c[row] = e; c->kinds |= 1u << t;
}
static void nj_put(NjPart *p, const uint8_t *name, uint64_t nl, const WJDoc *d, uint64_t v) {
    const uint32_t k = nj_named(p, name, nl);
    const WJNode *x = &d->node[v];
    uint64_t a = 0;
    if (x->t == WJ_INT) memcpy(&a, &x->v.i, 8); else if (x->t == WJ_FLOAT) memcpy(&a, &x->v.f, 8);
    if (x->t == WJ_STR || x->t == WJ_BIG) nj_set(p, k, p->rows - 1, x->t, 0, d->text + x->v.s.a, x->v.s.b);
    else if (x->t == WJ_ARR || x->t == WJ_OBJ) { WJBuf b = {0}; p->bad |= wj_dump(d, v, 1, &b) != 0; nj_set(p, k, p->rows - 1, WJ_OBJ, 0, b.p, b.n); free(b.p); }
    else nj_set(p, k, p->rows - 1, x->t, a, NULL, 0);
}
/* the members of an object -> one row. but: a member that is no value (its node in *found). 0, or -1: not an object */
static int nj_row(NjPart *p, const WJDoc *d, uint64_t obj, const char *but, uint64_t *found) {
    if (d->node[obj].t != WJ_OBJ) return -1;
    uint64_t *ks, *vs;
    const uint32_t n = wj_items(d, obj, &ks, &vs);
    p->rows++;
    if (found) *found = UINT64_MAX;
    for (uint32_t q = 0; q < n; q++) {
        if (but && d->node[vs[q]].t == WJ_ARR && nj_name_is(d, ks[q], but, strlen(but))) { *found = vs[q]; continue; }
        nj_put(p, d->text + d->node[ks[q]].v.s.a, d->node[ks[q]].v.s.b, d, vs[q]);
    }
    free(ks); free(vs);
    return 0;
}
static NjCell nj_at(const NjCol *c, uint64_t r) { return c && r < c->n ? c->c[r] : (NjCell){WJ_NULL, 0, 0}; }
/* the member with this meaning: when a field has its name too, the one with the most $ before it */
static NjCol *nj_find(NjPart *p, const char *name) {
    const size_t n = strlen(name);
    NjCol *best = NULL;
    if (p->marked) {
        for (uint32_t k = 0; k < p->n; k++) if (p->f[k].nl == n + 1 && p->f[k].name[0] == 1 && !memcmp(p->f[k].name + 1, name, n)) return &p->f[k];
        return NULL;
    }
    for (uint32_t k = 0; k < p->n; k++) {
        NjCol *c = &p->f[k];
        if (c->nl < n || memcmp(c->name + c->nl - n, name, n)) continue;
        uint32_t q = 0;
        while (q < c->nl - n && c->name[q] == '$') q++;
        if (q == c->nl - n && (!best || c->nl > best->nl)) best = c;
    }
    return best;
}
static NjCol *nj_take(NjPart *p, const char *name) { NjCol *c = nj_find(p, name); if (c) c->used = 1; return c; }
#define NJ_ONLY(c, mask) (!((c)->kinds & ~(uint32_t)(mask)))
#define NJ_B(t) (1u << (t))
/* every one of these rows has a value of this column */
static int nj_full(const NjCol *c, uint64_t rows) { if (!c || c->n < rows) return 0; for (uint64_t r = 0; r < rows; r++) if (c->c[r].t == WJ_NULL) return 0; return 1; }

static void nj_json(const NjPart *p, NjCell e, WJBuf *o) {
    char z[32]; double f;
    switch (e.t) {
    case WJ_INT: { const int l = snprintf(z, sizeof z, "%lld", (long long)(int64_t)e.a); wjb_put(o, z, (uint64_t)l); } break;
    case WJ_FLOAT: memcpy(&f, &e.a, 8); wj_float(f, o); break;
    case WJ_TRUE: wjb_put(o, "true", 4); break;
    case WJ_FALSE: wjb_put(o, "false", 5); break;
    case WJ_STR: wj_quote(p->text.p + e.a, e.b, 1, o); break;
    case WJ_BIG: case WJ_OBJ: wjb_put(o, p->text.p + e.a, e.b); break;
    default: break;
    }
}
static int nj_big(const NjPart *p, NjCell e, uint64_t *v) {             /* 1: it fits in 64 bits without a sign */
    if (e.t == WJ_INT) { *v = e.a; return (int64_t)e.a >= 0; }
    if (e.t != WJ_BIG || (e.b != 19 && e.b != 20)) return 0;
    uint64_t x = 0;
    for (uint64_t k = 0; k < e.b; k++) { const uint8_t c = p->text.p[e.a + k]; if (c < '0' || c > '9') return 0; if (x > (UINT64_MAX - (uint64_t)(c - '0')) / 10) return 0; x = x * 10 + (uint64_t)(c - '0'); }
    *v = x;
    return 1;
}
/* the type of a field, "" when the caller does not say one */
static int nj_type(const WJDoc *types, int64_t root, const char *part, const NjCol *c, char out[8]) {
    memcpy(out, c->type, 8);
    if (root < 0) return 0;
    uint64_t *ks, *vs;
    const uint32_t n = wj_items(types, (uint64_t)root, &ks, &vs);
    const size_t pn = strlen(part);
    int exact = 0;
    for (uint32_t q = 0; q < n; q++) {
        const WJNode *k = &types->node[ks[q]], *v = &types->node[vs[q]];
        const uint8_t *s = types->text + k->v.s.a;
        const int with = k->v.s.b == pn + 1 + c->nl && !memcmp(s, part, pn) && s[pn] == '.' && !memcmp(s + pn + 1, c->name, c->nl);
        if (!with && (exact || k->v.s.b != c->nl || memcmp(s, c->name, c->nl))) continue;
        if (v->t != WJ_STR || !v->v.s.b || v->v.s.b > 7) { free(ks); free(vs); return -1; }
        memcpy(out, types->text + v->v.s.a, v->v.s.b); out[v->v.s.b] = 0; exact = with;
    }
    free(ks); free(vs);
    return 0;
}
/* a column of rows cells with the type of its values, or the given one. what: for messages */
static int nj_col(const NjPart *p, const NjCol *c, uint64_t rows, const char *type, const char *what, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const int cl = (int)(c->nl > 100 ? 100 : c->nl);
    static const struct { char name[5]; char k; uint8_t w; } num[] = {{"bool", 'b', 1}, {"i8", 'i', 1}, {"i16", 'i', 2}, {"i32", 'i', 4}, {"i64", 'i', 8}, {"u8", 'u', 1}, {"u16", 'u', 2}, {"u32", 'u', 4}, {"u64", 'u', 8}, {"f32", 'f', 4}, {"f64", 'f', 8}};
    const uint32_t b = c->kinds, whole = NJ_B(WJ_INT) | NJ_B(WJ_BIG);
    if (!type[0]) {
        int fits = 1, exact = 1; uint64_t v;
        if (b & NJ_B(WJ_BIG)) for (uint64_t r = 0; r < c->n && fits; r++) fits = c->c[r].t == WJ_NULL || nj_big(p, c->c[r], &v);
        if (b & NJ_B(WJ_FLOAT)) for (uint64_t r = 0; r < c->n && exact; r++) if (c->c[r].t == WJ_INT) { const int64_t x = (int64_t)c->c[r].a; exact = x >= -(1ll << 53) && x <= 1ll << 53; }
        type = !b || b == NJ_B(WJ_STR) ? "text" : NJ_ONLY(c, NJ_B(WJ_TRUE) | NJ_B(WJ_FALSE)) ? "bool" : b == NJ_B(WJ_INT) ? "i64" : NJ_ONLY(c, whole) && fits ? "u64" : NJ_ONLY(c, NJ_B(WJ_FLOAT) | NJ_B(WJ_INT)) && exact ? "f64" : "json";
    }
    memset(o, 0, sizeof *o);
    o->name = (const uint8_t *)kdup(k, c->name, c->nl); o->name_len = c->nl; o->rows = rows;
    uint8_t *valid = (uint8_t *)kalloc(k, rows + 1);
    uint64_t nulls = 0;
    for (uint64_t r = 0; r < rows; r++) nulls += !(valid[r] = nj_at(c, r).t != WJ_NULL);
    o->valid = nulls ? valid : NULL;
    for (unsigned z = 0; z < sizeof num / sizeof *num; z++) {
        if (strcmp(type, num[z].name)) continue;
        const char nk = num[z].k; const unsigned w = num[z].w;
        uint8_t *d = (uint8_t *)kalloc(k, rows * w + 8);
        memset(d, 0, rows * w + 8);
        for (uint64_t r = 0; r < rows; r++) {
            const NjCell e = nj_at(c, r);
            uint64_t u = 0; double f; int ok = 0;
            if (e.t == WJ_NULL) continue;
            if (nk == 'b') { ok = e.t == WJ_TRUE || e.t == WJ_FALSE; u = e.t == WJ_TRUE; }
            else if (nk == 'u') { ok = nj_big(p, e, &u); if (w < 8 && u >> (8 * w)) ok = 0; }
            else if (nk == 'i') { const int64_t x = (int64_t)e.a; ok = e.t == WJ_INT && (w == 8 || (x >= -(1ll << (8 * w - 1)) && x < 1ll << (8 * w - 1))); u = e.a; }
            else {
                ok = e.t == WJ_FLOAT || (e.t == WJ_INT && (int64_t)e.a >= -(1ll << 53) && (int64_t)e.a <= 1ll << 53);
                if (e.t == WJ_FLOAT) memcpy(&f, &e.a, 8); else f = (double)(int64_t)e.a;
                if (w == 4) { const float g = (float)f; memcpy(d + 4 * r, &g, 4); } else memcpy(d + 8 * r, &f, 8);
            }
            if (!ok) return edit_fail(err, errlen, "%s %llu: '%.*s' is not a %s", what, (unsigned long long)r, cl, c->name, type);
            if (nk != 'f') memcpy(d + w * r, &u, w);
        }
        o->kind = W5I_NUMBERS; o->nk = nk; o->nw = (int)w; o->values = d;
        return 0;
    }
    const int json = !strcmp(type, "json");
    if (!json && strcmp(type, "text")) return edit_fail(err, errlen, "'%.*s': the type '%s' is none of bool, i8 .. u64, f32, f64, text, json", cl, c->name, type);
    WJBuf t = {0};
    uint64_t *ends = (uint64_t *)kalloc(k, rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        const NjCell e = nj_at(c, r);
        if (json) nj_json(p, e, &t);
        else if (e.t == WJ_STR && !wj_lone(p->text.p + e.a, e.b)) wjb_put(&t, p->text.p + e.a, e.b);
        else if (e.t != WJ_NULL) { free(t.p); return edit_fail(err, errlen, "%s %llu: '%.*s' is not a text", what, (unsigned long long)r, cl, c->name); }
        ends[r] = t.n;
    }
    o->kind = json ? W5I_DOCS : W5I_TEXT; o->mode = json; o->ends = ends; o->bytes = (const uint8_t *)kdup(k, t.p, t.n);
    free(t.p);
    return 0;
}
/* texts -> labels */
static const W5In *nj_labels(const NjPart *p, const NjCol *c, uint64_t rows, W5Keep *k) {
    W5In *o = (W5In *)kalloc(k, sizeof *o);
    uint32_t *codes = (uint32_t *)kalloc(k, rows * 4 + 4);
    uint64_t *lends = NULL, cap = 0; uint32_t n = 0;
    W5Map m; w5map_init(&m);
    WJBuf t = {0};
    for (uint64_t r = 0; r < rows; r++) {
        int added = 0;
        codes[r] = (uint32_t)w5map_put(&m, p->text.p + c->c[r].a, c->c[r].b, &added);
        if (!added) continue;
        if (n == cap) { cap = cap * 2 + 16; lends = (uint64_t *)nj_grow(lends, cap * 8); }
        wjb_put(&t, p->text.p + c->c[r].a, c->c[r].b); lends[n++] = t.n;
    }
    w5map_free(&m);
    memset(o, 0, sizeof *o);
    o->kind = W5I_LABELS; o->rows = rows; o->codes = codes; o->nlevels = n; o->lbytes = (const uint8_t *)kdup(k, t.p, t.n); o->lends = (const uint64_t *)kdup(k, lends, (size_t)n * 8);
    o->name = (const uint8_t *)"kind"; o->name_len = 4;
    free(t.p); free(lends);
    return o;
}
/* kind: texts without gaps, else it is an ordinary field */
static int nj_kind(NjPart *p, const W5In **o, W5Keep *k) {
    NjCol *c = nj_find(p, "kind");
    *o = NULL;
    if (!c || c->kinds != NJ_B(WJ_STR) || !nj_full(c, p->rows)) return 0;
    for (uint64_t r = 0; r < p->rows; r++) if (wj_lone(p->text.p + c->c[r].a, c->c[r].b)) return 0;
    c->used = 1; *o = nj_labels(p, c, p->rows, k);
    return 0;
}
/* the bytes under which a value stands in a map */
static void nj_key(const NjPart *p, NjCell e, WJBuf *b) { b->n = 0; wjb_put(b, &e.t, 1); if (e.t == WJ_INT || e.t == WJ_FLOAT) wjb_put(b, &e.a, 8); else wjb_put(b, p->text.p + e.a, e.b); }
/* id: whole numbers or texts, different in every row of the column; else NULL */
static int nj_id(NjPart *p, const uint64_t *ends, uint64_t rows, const W5In **o, W5Keep *k, char *err, size_t errlen) {
    NjCol *c = nj_find(p, "id");
    *o = NULL;
    if (!c || !c->kinds) return 0;
    uint64_t v;
    if (c->kinds != NJ_B(WJ_STR)) { if (!NJ_ONLY(c, NJ_B(WJ_INT) | NJ_B(WJ_BIG))) return 0; if (c->kinds & NJ_B(WJ_BIG)) for (uint64_t r = 0; r < c->n; r++) if (c->c[r].t != WJ_NULL && !nj_big(p, c->c[r], &v)) return 0; }
    WJBuf b = {0};
    int twice = 0;
    for (uint64_t r = 0, a = 0; r < rows && !twice; a = ends[r++]) {
        W5Map m; w5map_init(&m);
        for (uint64_t x = a; x < ends[r] && !twice; x++) { int added = 1; const NjCell e = nj_at(c, x); if (e.t == WJ_NULL) continue; nj_key(p, e, &b); w5map_put(&m, b.p, b.n, &added); twice = !added; }
        w5map_free(&m);
    }
    free(b.p);
    if (twice) return 0;
    W5In *x = (W5In *)kalloc(k, sizeof *x);
    if (nj_col(p, c, p->rows, "", "id of", x, k, err, errlen)) return -1;
    c->used = 1; *o = x;
    return 0;
}
/* whatever has no meaning of its own */
static int nj_fields(NjPart *p, const WJDoc *types, int64_t root, const char *part, const W5In **o, uint32_t *many, W5Keep *k, char *err, size_t errlen) {
    if (p->bad) return edit_fail(err, errlen, "%s: a value nested deeper than 1,000 levels", part);
    W5In *x = (W5In *)kalloc(k, (p->n + 1) * sizeof *x);
    *many = 0;
    for (uint32_t j = 0; p->marked && j < p->n; j++) {                 /* a meaning that did not fit is a field, with a name of its own */
        NjCol *c = &p->f[j];
        if (c->used || !c->nl || c->name[0] != 1) continue;
        c->name[0] = '$';
        uint32_t from = 1, at = 0;
        while (at < p->n) { const NjCol *q = &p->f[at]; if (at++ != j && q->nl == c->nl - from && !memcmp(q->name, c->name + from, q->nl)) { if (!from--) return edit_fail(err, errlen, "%s: '%.*s' is a field and has a meaning too", part, (int)c->nl, c->name); at = 0; } }
        memmove(c->name, c->name + from, c->nl -= from);
    }
    for (uint32_t j = 0; j < p->n; j++) {
        char type[8];
        if (p->f[j].used) continue;
        if (nj_type(types, root, part, &p->f[j], type)) return edit_fail(err, errlen, "types: a type is a short text, such as \"f64\"");
        if (nj_col(p, &p->f[j], p->rows, type, part, &x[*many], k, err, errlen)) return -1;
        ++*many;
    }
    *o = x;
    return 0;
}

/* ---------------------------------------------------------------- trees */

typedef struct { NjPart p; int64_t *parent; uint64_t cap; const char *children; uint64_t *ends, rows, rcap; int many; } NjTree;
static void nj_tree_free(NjTree *t) { nj_free(&t->p); free(t->parent); free(t->ends); memset(t, 0, sizeof *t); }
/* the tree is complete */
static void nj_tree_row(NjTree *t) { if (t->rows == t->rcap) { t->rcap = t->rcap * 2 + 16; t->ends = (uint64_t *)nj_grow(t->ends, t->rcap * 8); } t->ends[t->rows++] = t->p.rows; }
/* a new node; parent: its number in the tree, or -1 */
static uint64_t nj_tree_node(NjTree *t, int64_t parent) {
    if (t->p.rows == t->cap) { t->cap = t->cap * 2 + 64; t->parent = (int64_t *)nj_grow(t->parent, t->cap * 8); }
    t->parent[t->p.rows] = parent;
    return t->p.rows++;
}
static int nj_node(NjTree *t, const WJDoc *d, uint64_t v, uint64_t base, int64_t parent) {
    typedef struct { uint64_t at, end; int64_t me; } Open;               /* the children of node me that are still to come */
    Open *open = NULL;
    uint64_t n = 0, cap = 0;
    int bad = 0;
    for (;;) {
        uint64_t kids;
        const uint64_t me = nj_tree_node(t, parent);
        t->p.rows--;
        if ((bad = nj_row(&t->p, d, v, t->children, &kids))) break;
        if (kids != UINT64_MAX && kids + 1 < d->node[kids].end) {
            if (n == cap) { cap = cap * 2 + 32; open = (Open *)nj_grow(open, cap * sizeof *open); }
            open[n++] = (Open){kids + 1, d->node[kids].end, (int64_t)(me - base)};
        }
        while (n && open[n - 1].at >= open[n - 1].end) n--;
        if (!n) break;
        v = open[n - 1].at; parent = open[n - 1].me; open[n - 1].at = wj_next(d, v);
    }
    free(open);
    return bad ? -1 : 0;
}
/* the member with the children: with $ before it when a field is called so. A quotation mark inside a text has a \ before it, so this cannot be found in one */
static void nj_longest(const uint8_t *s, uint64_t n, const char *name, char out[16]) {
    for (int k = 3; k >= 0; k--) {
        char q[20];
        const int l = snprintf(q, sizeof q, "\"%.*s%s\"", k, "$$$", name);
        if (k && !(n && v9_memmem(s, n, q, (size_t)l))) continue;
        snprintf(out, 16, "%.*s", l - 2, q + 1);
        return;
    }
}
/* JSON -> nodes. t is empty but for the name of the children */
static int nj_tree_read(const W5In *src, NjTree *t, char *err, size_t errlen) {
    WJDoc d; wj_init(&d); d.loose = 1; d.deep = NJ_DEEP;                  /* the reader writes NaN and Infinity as Python does */
    int rc = -1;
    w5map_free(&t->p.names); w5map_init(&t->p.names);
    for (uint64_t r = 0; r < src->rows; nj_tree_row(t), r++) {
        const uint64_t a = r ? src->ends[r - 1] : 0, base = t->p.rows;
        if (src->valid && !src->valid[r]) continue;
        wj_clear(&d);
        const int64_t v = wj_parse(&d, src->bytes + a, src->ends[r] - a);
        if (v < 0) { edit_fail(err, errlen, "row %llu: %s", (unsigned long long)r, d.err); goto out; }
        const int list = d.node[v].t == WJ_ARR;
        int bad = 0;
        if (list) { t->many |= d.node[v].n > 0; for (uint64_t c = (uint64_t)v + 1; c < d.node[v].end && !bad; c = wj_next(&d, c)) bad = nj_node(t, &d, c, base, -1); }
        else bad = nj_node(t, &d, (uint64_t)v, base, -1);
        if (bad) { edit_fail(err, errlen, "row %llu: a tree is an object, {\"%s\": [..]} with its fields, or an array of them, and so is every child", (unsigned long long)r, t->children); goto out; }
    }
    rc = 0;
out:
    wj_free(&d);
    return rc;
}
static int nj_tree_done(NjTree *t, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5TreeIn *q = (W5TreeIn *)kalloc(k, sizeof *q); memset(q, 0, sizeof *q);
    const uint64_t *ends = (const uint64_t *)kdup(k, t->ends, t->rows * 8);
    q->many = t->many;
    NjCol *s = nj_find(&t->p, "slot");
    if (s && s->kinds == NJ_B(WJ_INT) && nj_full(s, t->p.rows)) {
        uint64_t *slot = (uint64_t *)kalloc(k, t->p.rows * 8 + 8), x = 0;
        while (x < t->p.rows && (int64_t)s->c[x].a >= 0) { slot[x] = s->c[x].a; x++; }
        if (x == t->p.rows) { s->used = 1; q->slot = slot; }
    }
    if (nj_kind(&t->p, &q->kind, k) || nj_id(&t->p, ends, t->rows, &q->key, k, err, errlen) || nj_fields(&t->p, types, troot, "nodes", &q->fields, &q->nfields, k, err, errlen)) return -1;
    q->given = W5TREE_PARENT; q->parent = (const int64_t *)kdup(k, t->parent, t->p.rows * 8);
    o->kind = W5I_TREE; o->rows = t->rows; o->ends = ends; o->tree = q;
    return 0;
}
static int nj_tree(const W5In *src, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    NjTree t; memset(&t, 0, sizeof t);
    char children[16];
    nj_longest(src->bytes, src->rows ? src->ends[src->rows - 1] : 0, "children", children);
    t.children = children;
    const int rc = nj_tree_read(src, &t, err, errlen) || nj_tree_done(&t, types, troot, o, k, err, errlen) ? -1 : 0;
    nj_tree_free(&t);
    return rc;
}

/* ---------------------------------------------------------------- graphs and state machines: objects with lists of objects */

/* the list in each row of a part whose objects are rows of another one: the members of an edge */
typedef struct { const char *name; NjPart *to; uint64_t *ends, n, cap; } NjInner;
/* the edge that was added last has all its members */
static void nj_edge_done(NjInner *in) { if (in->n == in->cap) { in->cap = in->cap * 2 + 64; in->ends = (uint64_t *)nj_grow(in->ends, in->cap * 8); } in->ends[in->n++] = in->to->rows; }
/* the parts of one row: every member of the object that is one of names, a list of objects, becomes rows of its part; others stand in *at, or NONE */
static int nj_parts(const WJDoc *d, uint64_t v, uint64_t row, const char *const *names, NjPart *p, uint32_t np, const char *const *more, uint64_t *at, uint32_t nm, NjInner *in, uint32_t *has, char *err, size_t errlen) {
    uint64_t *ks, *vs;
    int rc = 0;
    *has = 0;
    for (uint32_t z = 0; z < nm; z++) at[z] = UINT64_MAX;
    if (d->node[v].t != WJ_OBJ) return edit_fail(err, errlen, "row %llu: this is an object with %s and %s", (unsigned long long)row, names[0], names[1]);
    const uint32_t n = wj_items(d, v, &ks, &vs);
    for (uint32_t q = 0; q < n && !rc; q++) {
        uint32_t z = 0, m = 0;
        while (z < np && !nj_name_is(d, ks[q], names[z], strlen(names[z]))) z++;
        while (m < nm && !nj_name_is(d, ks[q], more[m], strlen(more[m]))) m++;
        if (z == np) { if (m < nm) at[m] = vs[q]; else rc = edit_fail(err, errlen, "row %llu: there is no member '%.*s' here", (unsigned long long)row, (int)(d->node[ks[q]].v.s.b > 100 ? 100 : d->node[ks[q]].v.s.b), d->text + d->node[ks[q]].v.s.a); continue; }
        rc = d->node[vs[q]].t != WJ_ARR;
        for (uint64_t c = vs[q] + 1; c < d->node[vs[q]].end && !rc; c = wj_next(d, c)) {
            uint64_t list = UINT64_MAX;
            rc = nj_row(&p[z], d, c, in && z == 1 ? in->name : NULL, in && z == 1 ? &list : NULL);
            if (rc || !in || z != 1) continue;
            if (list == UINT64_MAX) { free(ks); free(vs); return edit_fail(err, errlen, "row %llu: every edge of a graph with \"hyper\": true has a list of members", (unsigned long long)row); }
            for (uint64_t x = list + 1; x < d->node[list].end && !rc; x = wj_next(d, x)) rc = nj_row(in->to, d, x, NULL, NULL);
            nj_edge_done(in);
        }
        if (rc) rc = edit_fail(err, errlen, "row %llu: %s is a list of objects", (unsigned long long)row, names[z]);
        *has |= 1u << z;
    }
    free(ks); free(vs);
    return rc;
}
static int nj_word(const WJDoc *d, uint64_t v, const char *const *words, int n) { for (int z = 0; z < n; z++) if (d->node[v].t == WJ_STR && nj_name_is(d, v, words[z], strlen(words[z]))) return z; return -1; }
static int nj_one_of(const NjPart *p, NjCell c, const char *const *w, int n) { for (int z = 0; z < n; z++) if (c.t == WJ_STR && c.b == strlen(w[z]) && !memcmp(p->text.p + c.a, w[z], c.b)) return z; return -1; }
/* graphs, one after the other: nodes, edges and the members of edges; ends of nodes and edges per graph; way: W5G_DIRECTED .., or 9: a null */
typedef struct { NjPart p[3]; uint64_t *ends[2], rows, cap; uint8_t *way; NjInner inner; int wide; char members[16]; } NjGraph;
static void nj_graph_init(NjGraph *t) { memset(t, 0, sizeof *t); for (int z = 0; z < 3; z++) w5map_init(&t->p[z].names); t->inner.name = t->members; t->inner.to = &t->p[2]; t->wide = -1; }
static void nj_graph_free(NjGraph *t) { for (int z = 0; z < 3; z++) nj_free(&t->p[z]); free(t->ends[0]); free(t->ends[1]); free(t->way); free(t->inner.ends); memset(t, 0, sizeof *t); }
/* the graph is complete */
static void nj_graph_row(NjGraph *t, int way) {
    if (t->rows == t->cap) { t->cap = t->cap * 2 + 16; for (int z = 0; z < 2; z++) t->ends[z] = (uint64_t *)nj_grow(t->ends[z], t->cap * 8); t->way = (uint8_t *)nj_grow(t->way, t->cap); }
    t->way[t->rows] = (uint8_t)way; t->ends[0][t->rows] = t->p[0].rows; t->ends[1][t->rows++] = t->p[1].rows;
}
static int nj_graph_read(const W5In *src, NjGraph *t, char *err, size_t errlen) {
    static const char *const names[] = {"nodes", "edges"}, *const more[] = {"directed", "hyper"}, *const mixed[] = {"mixed"};
    WJDoc d; wj_init(&d); d.loose = 1;
    int rc = -1;
    nj_longest(src->bytes, src->rows ? src->ends[src->rows - 1] : 0, "members", t->members);
    for (uint64_t r = 0; r < src->rows; r++) {
        const uint64_t a = r ? src->ends[r - 1] : 0;
        uint64_t what[2]; uint32_t has;
        if (src->valid && !src->valid[r]) { nj_graph_row(t, 9); continue; }
        wj_clear(&d);
        const int64_t v = wj_parse(&d, src->bytes + a, src->ends[r] - a);
        if (v < 0) { edit_fail(err, errlen, "row %llu: %s", (unsigned long long)r, d.err); goto out; }
        int hyper = 0;
        for (uint64_t c = (uint64_t)v + 1; d.node[v].t == WJ_OBJ && c < d.node[v].end;) { const uint64_t x = wj_next(&d, c); if (nj_name_is(&d, c, "hyper", 5)) hyper = d.node[x].t == WJ_TRUE ? 1 : d.node[x].t == WJ_FALSE ? 0 : 2; c = wj_next(&d, x); }
        if (hyper == 2) { edit_fail(err, errlen, "row %llu: hyper is true or false", (unsigned long long)r); goto out; }
        if (t->wide >= 0 && t->wide != hyper) { edit_fail(err, errlen, "row %llu: \"hyper\": true stands in all graphs of a column or in none", (unsigned long long)r); goto out; }
        t->wide = hyper;
        if (nj_parts(&d, (uint64_t)v, r, names, t->p, 2, more, what, 2, hyper ? &t->inner : NULL, &has, err, errlen)) goto out;
        const uint64_t dir = what[0];
        const int way = dir == UINT64_MAX || d.node[dir].t == WJ_TRUE ? W5G_DIRECTED : d.node[dir].t == WJ_FALSE ? W5G_UNDIRECTED : nj_word(&d, dir, mixed, 1) == 0 ? W5G_MIXED : 8;
        if (way == 8) { edit_fail(err, errlen, "row %llu: directed is true, false or \"mixed\"", (unsigned long long)r); goto out; }
        nj_graph_row(t, way);
    }
    rc = 0;
out:
    wj_free(&d);
    return rc;
}
static int nj_graph_done(NjGraph *t, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5GraphIn *g = (W5GraphIn *)kalloc(k, sizeof *g); memset(g, 0, sizeof *g);
    const uint64_t rows = t->rows;
    const uint64_t *ends[2] = {(const uint64_t *)kdup(k, t->ends[0], rows * 8), (const uint64_t *)kdup(k, t->ends[1], rows * 8)};
    WJBuf b = {0};
    int seen = 0, rc = -1;
    for (uint64_t r = 0; r < rows; r++) if (t->way[r] < 9) seen |= 1 << t->way[r];
    g->directed = seen == 1 << W5G_UNDIRECTED ? W5G_UNDIRECTED : seen == 1 << W5G_DIRECTED || !seen ? W5G_DIRECTED : W5G_MIXED;
    if (t->p[1].marked) nj_take(&t->p[1], "directed");
    if (g->directed == W5G_MIXED) {
        uint8_t *m = (uint8_t *)kalloc(k, t->p[1].rows + 1);
        const NjCol *c = seen >> W5G_MIXED & 1 ? nj_take(&t->p[1], "directed") : NULL;
        for (uint64_t r = 0, e = 0; r < rows; r++) for (; e < ends[1][r]; e++) {
            const NjCell x = nj_at(c, e);
            if (t->way[r] == W5G_MIXED && x.t != WJ_TRUE && x.t != WJ_FALSE) return edit_fail(err, errlen, "row %llu: every edge of a mixed graph says \"directed\": true or false", (unsigned long long)r);
            m[e] = t->way[r] == W5G_MIXED ? x.t == WJ_TRUE : t->way[r] == W5G_DIRECTED;
        }
        g->mixed = m;
    }
    /* the ends of the edges: ids, when every node of the graph has one, else numbers */
    const int hyper = t->wide == 1;
    int64_t *at[2], *member = (int64_t *)kalloc(k, t->p[2].rows * 8 + 8); NjCol *side[2] = {hyper ? NULL : nj_take(&t->p[1], "source"), hyper ? NULL : nj_take(&t->p[1], "target")}, *id = nj_find(&t->p[0], "id"), *mn = hyper ? nj_take(&t->p[2], "node") : NULL, *ms = hyper ? nj_take(&t->p[2], "side") : NULL;
    uint8_t *sides = (uint8_t *)kalloc(k, t->p[2].rows + 1);
    for (int z = 0; z < 2; z++) at[z] = (int64_t *)kalloc(k, t->p[1].rows * 8 + 8);
    for (uint64_t r = 0, a = 0, e = 0; r < rows; a = ends[0][r], e = ends[1][r++]) {
        int ids = ends[0][r] > a, bad = 0;
        for (uint64_t x = a; x < ends[0][r] && ids; x++) ids = nj_at(id, x).t != WJ_NULL;
        W5Map m; w5map_init(&m);
        for (uint64_t x = a; x < ends[0][r] && ids && !bad; x++) { int added = 0; nj_key(&t->p[0], id->c[x], &b); w5map_put(&m, b.p, b.n, &added); if (!added) { edit_fail(err, errlen, "row %llu, node %llu: another node has its id", (unsigned long long)r, (unsigned long long)(x - a)); bad = 1; } }
        for (uint64_t x = e; hyper && x < ends[1][r] && !bad; x++) for (uint64_t y = x ? t->inner.ends[x - 1] : 0; y < t->inner.ends[x] && !bad; y++) {
            static const char *const word[] = {"source", "target"};
            const NjCell c = nj_at(mn, y), w = nj_at(ms, y);
            const int s = w.t == WJ_NULL ? 0 : nj_one_of(&t->p[2], w, word, 2) + 1;
            int64_t n = -1;
            if (c.t != WJ_NULL && ids) { nj_key(&t->p[2], c, &b); n = w5map_get(&m, b.p, b.n); }
            else if (c.t == WJ_INT && !ids && (int64_t)c.a >= 0 && c.a < ends[0][r] - a) n = (int64_t)c.a;
            if (n < 0 || (w.t != WJ_NULL && !s)) { edit_fail(err, errlen, n < 0 ? "row %llu, edge %llu, member %llu: its node is not %s" : "row %llu, edge %llu, member %llu: a side is \"source\" or \"target\"%s", (unsigned long long)r, (unsigned long long)(x - e), (unsigned long long)(y - (x ? t->inner.ends[x - 1] : 0)), n >= 0 ? "" : ids ? "the id of a node" : "the number of a node, from 0"); bad = 1; }
            member[y] = n; sides[y] = (uint8_t)s;
        }
        for (uint64_t x = e; !hyper && x < ends[1][r] && !bad; x++) for (int z = 0; z < 2 && !bad; z++) {
            const NjCell c = nj_at(side[z], x);
            int64_t n = -1;
            if (c.t != WJ_NULL && ids) { nj_key(&t->p[1], c, &b); n = w5map_get(&m, b.p, b.n); }
            else if (c.t == WJ_INT && !ids && (int64_t)c.a >= 0 && c.a < ends[0][r] - a) n = (int64_t)c.a;
            if (n < 0) { edit_fail(err, errlen, "row %llu, edge %llu: its %s is not %s", (unsigned long long)r, (unsigned long long)(x - e), z ? "target" : "source", ids ? "the id of a node" : "the number of a node, from 0"); bad = 1; }
            at[z][x] = n;
        }
        w5map_free(&m);
        if (bad) goto out;
    }
    if (nj_kind(&t->p[0], &g->node_kind, k) || nj_id(&t->p[0], ends[0], rows, &g->node_key, k, err, errlen)) goto out;
    if (id && id->kinds && !g->node_key) { edit_fail(err, errlen, "the ids of nodes are whole numbers or texts, the same in the whole column"); goto out; }
    if (nj_fields(&t->p[0], types, troot, "nodes", &g->node_fields, &g->n_node_fields, k, err, errlen) || nj_kind(&t->p[1], &g->edge_kind, k) || nj_id(&t->p[1], ends[1], rows, &g->edge_key, k, err, errlen)
        || nj_fields(&t->p[1], types, troot, "edges", &g->edge_fields, &g->n_edge_fields, k, err, errlen)) goto out;
    g->given = W5G_PAIRS; g->source = at[0]; g->target = at[1]; g->node_ends = ends[0]; g->edge_ends = ends[1];
    if (hyper) {
        if (nj_fields(&t->p[2], types, troot, "members", &g->member_fields, &g->n_member_fields, k, err, errlen)) goto out;
        g->given = W5G_MEMBERS; g->source = g->target = NULL; g->member = member; g->side = sides; g->member_ends = (const uint64_t *)kdup(k, t->inner.ends ? t->inner.ends : ends[1], t->inner.n * 8);
    }
    o->kind = W5I_GRAPH; o->rows = rows; o->graph = g;
    rc = 0;
out:
    free(b.p);
    return rc;
}
static int nj_graph(const W5In *src, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    NjGraph t; nj_graph_init(&t);
    const int rc = nj_graph_read(src, &t, err, errlen) || nj_graph_done(&t, types, troot, o, k, err, errlen) ? -1 : 0;
    nj_graph_free(&t);
    return rc;
}

/* names of a part of machine r -> their numbers. add: names that are not there get the next number and a row */
typedef struct { NjPart *p; W5Map names; uint64_t first; int add, use; uint8_t **is; uint64_t *cap; } NjNames;
static int64_t nj_number(NjNames *t, const NjPart *from, NjCell c, int use) {
    if (c.t != WJ_STR) return -2;
    int added = 0;
    int64_t n = t->add ? (int64_t)w5map_put(&t->names, from->text.p + c.a, c.b, &added) : w5map_get(&t->names, from->text.p + c.a, c.b);
    if (added) {
        WJDoc d; wj_init(&d);
        WJBuf q = {0}; wj_quote(from->text.p + c.a, c.b, 1, &q);
        const int64_t v = wj_parse(&d, q.p, q.n);
        t->p->rows++;
        nj_put(t->p, (const uint8_t *)"id", 2, &d, (uint64_t)v);
        if (use >= 0) {
            if (t->p->rows > *t->cap) { *t->cap = t->p->rows * 2 + 16; *t->is = (uint8_t *)nj_grow(*t->is, *t->cap); }
            (*t->is)[t->p->rows - 1] = (uint8_t)use;
        }
        free(q.p); wj_free(&d);
    }
    return n;
}
static int nj_flag(const NjCol *c, uint64_t r) { const NjCell e = nj_at(c, r); return e.t == WJ_NULL || e.t == WJ_FALSE ? 0 : e.t == WJ_TRUE ? 1 : -1; }
static int nj_machine(const W5In *src, const WJDoc *types, int64_t troot, W5In *o, W5Keep *k, char *err, size_t errlen) {
    static const char *const names[] = {"states", "transitions", "events", "functions", "variables"}, *const more[] = {"unfit", "failed"};
    enum { S, T, E, F, V };
    NjPart p[W5SM_PARTS]; memset(p, 0, sizeof p);
    for (int z = 0; z < W5SM_PARTS; z++) w5map_init(&p[z].names);
    WJDoc d; wj_init(&d);
    W5MachineIn *q = (W5MachineIn *)kalloc(k, sizeof *q); memset(q, 0, sizeof *q);
    uint64_t *ends[W5SM_PARTS], fcap = 0, ecap = 0; uint32_t *has = (uint32_t *)kalloc(k, src->rows * 4 + 4);
    uint8_t *fis = NULL, *eis = NULL;
    int rc = -1, policy[2] = {-1, -1};
    for (int z = 0; z < W5SM_PARTS; z++) ends[z] = (uint64_t *)kalloc(k, src->rows * 8 + 8);
#define NO(...) do { edit_fail(err, errlen, __VA_ARGS__); goto out; } while (0)
#define U(x) ((unsigned long long)(x))
    /* functions and events that a machine uses without a list of them are found on the way, so the rows of these two parts are made machine by machine */
    int64_t *ref[8] = {0}; uint64_t rcap[2] = {0, 0};                    /* enter, stay, exit; source, target, event, guard, action */
    for (uint64_t r = 0; r < src->rows; r++) {
        const uint64_t a = r ? src->ends[r - 1] : 0;
        uint64_t rule[2], from[W5SM_PARTS];
        for (int z = 0; z < W5SM_PARTS; z++) ends[z][r] = from[z] = p[z].rows;
        if (src->valid && !src->valid[r]) continue;
        wj_clear(&d);
        const int64_t v = wj_parse(&d, src->bytes + a, src->ends[r] - a);
        if (v < 0) NO("row %llu: %s", U(r), d.err);
        if (nj_parts(&d, (uint64_t)v, r, names, p, W5SM_PARTS, more, rule, 2, NULL, &has[r], err, errlen)) goto out;
        for (int z = 0; z < 2; z++) {
            if (rule[z] == UINT64_MAX) continue;
            const int w = nj_word(&d, rule[z], SM_POLICY, 3);
            if (w < 0) NO("row %llu: %s is \"ignore\", \"error\" or \"fault\"", U(r), more[z]);
            if (policy[z] >= 0 && policy[z] != w) NO("row %llu: state machines of one column have the same settings for unfit and failed", U(r));
            policy[z] = w;
        }
        NjNames t[W5SM_PARTS]; int bad = 0;
        for (int z = 0; z < W5SM_PARTS; z++) {
            NjCol *id = nj_find(&p[z], "id");
            memset(&t[z], 0, sizeof t[z]);
            t[z].p = &p[z]; t[z].first = from[z]; t[z].add = (z == E || z == F) && !(has[r] >> z & 1); t[z].is = z == F ? &fis : &eis; t[z].cap = z == F ? &fcap : &ecap;
            w5map_init(&t[z].names);
            for (uint64_t x = from[z]; z != T && x < p[z].rows && !bad; x++) {
                const NjCell c = nj_at(id, x); int added = 0;
                if (c.t != WJ_STR) { edit_fail(err, errlen, "row %llu, %s %llu: it needs a name: \"id\", a text", U(r), SM_PART[z], U(x - from[z])); bad = 1; break; }
                w5map_put(&t[z].names, p[z].text.p + c.a, c.b, &added);
                if (!added) { edit_fail(err, errlen, "row %llu, %s %llu: another one has its name", U(r), SM_PART[z], U(x - from[z])); bad = 1; }
            }
        }
        static const struct { const char *name; int part, to, use; } link[] = {{"enter", S, F, W5SM_ENTER}, {"stay", S, F, W5SM_STAY}, {"exit", S, F, W5SM_EXIT}, {"source", T, S, -1}, {"target", T, S, -1}, {"event", T, E, 0}, {"guard", T, F, W5SM_GUARD}, {"action", T, F, W5SM_ACTION}};
        for (int z = 0; z < 2; z++) if (p[z].rows > rcap[z]) { rcap[z] = p[z].rows * 2 + 16; for (int y = 0; y < 8; y++) if (link[y].part == z) ref[y] = (int64_t *)nj_grow(ref[y], rcap[z] * 8); }
        for (int y = 0; y < 8 && !bad; y++) {
            const NjPart *me = &p[link[y].part];
            const NjCol *c = nj_find(&p[link[y].part], link[y].name);
            const uint64_t end = me->rows;
            for (uint64_t x = from[link[y].part]; x < end && !bad; x++) {
                const NjCell e = nj_at(c, x);
                ref[y][x] = e.t == WJ_NULL ? -1 : nj_number(&t[link[y].to], me, e, link[y].use);
                if (e.t != WJ_NULL && ref[y][x] < 0) { edit_fail(err, errlen, "row %llu, %s %llu: %s is not the name of a%s %s", U(r), SM_PART[link[y].part], U(x - from[link[y].part]), link[y].name, link[y].to == E ? "n" : "", SM_PART[link[y].to]); bad = 1; }
            }
        }
        for (int z = 0; z < W5SM_PARTS; z++) { ends[z][r] = p[z].rows; w5map_free(&t[z].names); }
        if (bad) goto out;
    }
    q->unfit = policy[0] < 0 ? W5SM_ERROR : policy[0]; q->failed = policy[1] < 0 ? W5SM_ERROR : policy[1];
    /* states */
    static const char *const is[] = {"start", "end", "fault"}, *const links[] = {"enter", "stay", "exit", "source", "target", "event", "guard", "action"};
    uint8_t *state_is = (uint8_t *)kalloc(k, p[S].rows + 1);
    memset(state_is, 0, p[S].rows + 1);
    for (int z = 0; z < 3; z++) { const NjCol *c = nj_take(&p[S], is[z]); for (uint64_t x = 0; x < p[S].rows; x++) { const int f = nj_flag(c, x); if (f < 0) NO("state %llu of the column: %s is true or false", U(x), is[z]); state_is[x] |= (uint8_t)(f << z); } }
    q->state_is = state_is;
    const int64_t *held[8];
    for (int y = 0; y < 8; y++) { nj_take(&p[y < 3 ? S : T], links[y]); held[y] = (const int64_t *)kdup(k, ref[y], ref[y] ? p[y < 3 ? S : T].rows * 8 : 0); }
    q->enter = held[0]; q->stay = held[1]; q->exit = held[2]; q->source = held[3]; q->target = held[4]; q->event = held[5]; q->guard = held[6]; q->action = held[7];
    /* transitions */
    const uint64_t nt = p[T].rows;
    uint8_t *goes = (uint8_t *)kalloc(k, nt + 1), *on = (uint8_t *)kalloc(k, nt + 1), *re = (uint8_t *)kalloc(k, nt + 1);
    uint64_t *after = (uint64_t *)kalloc(k, nt * 8 + 8), *prio = (uint64_t *)kalloc(k, nt * 8 + 8);
    NjCol *cg = nj_take(&p[T], "goes"), *co = nj_take(&p[T], "on"), *cr = nj_take(&p[T], "reenter"), *ca = nj_take(&p[T], "after"), *cp = nj_take(&p[T], "priority"), *cv = nj_take(&p[T], "value");
    for (uint64_t x = 0; x < nt; x++) {
        const NjCell g = nj_at(cg, x), n = nj_at(co, x), w = nj_at(ca, x), z = nj_at(cp, x), l = nj_at(cv, x);
        const int gi = g.t == WJ_NULL ? W5SM_FIXED : nj_one_of(&p[T], g, SM_GOES, 3), oi = n.t != WJ_NULL ? nj_one_of(&p[T], n, SM_ON, 4) : held[5][x] >= 0 ? W5SM_ON_EVENT : l.t != WJ_NULL ? W5SM_ON_VALUE : w.t != WJ_NULL ? W5SM_ON_TIME : W5SM_ON_NOTHING, f = nj_flag(cr, x);
        if (gi < 0) NO("transition %llu of the column: goes is \"fixed\", \"previous\" or \"by event\"", U(x));
        if (oi < 0) NO("transition %llu of the column: on is \"event\", \"value\", \"time\" or \"nothing\"", U(x));
        if (f < 0) NO("transition %llu of the column: reenter is true or false", U(x));
        after[x] = prio[x] = 0;
        if ((w.t != WJ_NULL && !nj_big(&p[T], w, &after[x])) || (z.t != WJ_NULL && !nj_big(&p[T], z, &prio[x]))) NO("transition %llu of the column: after and priority are whole numbers, not below 0", U(x));
        goes[x] = (uint8_t)gi; on[x] = (uint8_t)oi; re[x] = (uint8_t)f;
    }
    q->goes = goes; q->on = on; q->reenter = re; q->after = after; q->priority = cp && cp->kinds ? prio : NULL;
#define TAKEN(part, member, to, forced) do { NjCol *c_ = nj_take(&p[part], member); if (c_ && c_->kinds) { W5In *x_ = (W5In *)kalloc(k, sizeof *x_); char ty_[8] = forced; if (!ty_[0] && nj_type(types, troot, names[part], c_, ty_)) NO("types: a type is a short text, such as \"f64\""); if (nj_col(&p[part], c_, p[part].rows, ty_, SM_PART[part], x_, k, err, errlen)) goto out; if (part >= E) x_->mode = 0; q->to = x_; } } while (0)
    TAKEN(T, "value", value, ""); TAKEN(S, "id", state_name, "text"); TAKEN(E, "id", event_name, "text"); TAKEN(E, "payload", payload, "json"); TAKEN(F, "id", function_name, "text"); TAKEN(V, "id", variable_name, "text"); TAKEN(V, "start", variable_start, "json");
#undef TAKEN
    if (nj_find(&p[V], "start") && !q->variable_start) {                /* null for all of them */
        const NjCol none = {.name = (uint8_t *)(uintptr_t)"start", .nl = 5};
        W5In *x = (W5In *)kalloc(k, sizeof *x);
        if (nj_col(&p[V], &none, p[V].rows, "json", "variable", x, k, err, errlen)) goto out;
        x->mode = 0; q->variable_start = x;
    }
    /* events and functions */
    uint8_t *inside = (uint8_t *)kalloc(k, p[E].rows + 1), *what = (uint8_t *)kalloc(k, p[F].rows + 1);
    const NjCol *ci = nj_take(&p[E], "internal"), *cf = nj_take(&p[F], "for");
    for (uint64_t x = 0; x < p[E].rows; x++) { const int f = nj_flag(ci, x); if (f < 0) NO("event %llu of the column: internal is true or false", U(x)); inside[x] = (uint8_t)f; }
    for (uint64_t r = 0, x = 0; r < src->rows; r++) for (; x < ends[F][r]; x++) {
        const NjCell c = nj_at(cf, x);
        const int f = has[r] >> F & 1 ? nj_one_of(&p[F], c, SM_FOR, 5) : fis[x];
        if (f < 0) NO("function %llu of the column: for is \"guard\", \"action\", \"enter\", \"stay\" or \"exit\"", U(x));
        what[x] = (uint8_t)f;
    }
    q->internal = inside; q->function_for = what;
    for (int z = E; z <= V; z++) for (uint32_t j = 0; j < p[z].n; j++) if (!p[z].f[j].used) NO("%s have no member '%.*s'", names[z], (int)(p[z].f[j].nl > 100 ? 100 : p[z].f[j].nl), p[z].f[j].name);
    if (nj_fields(&p[S], types, troot, "states", &q->state_fields, &q->n_state_fields, k, err, errlen) || nj_fields(&p[T], types, troot, "transitions", &q->transition_fields, &q->n_transition_fields, k, err, errlen)) goto out;
    for (int z = 0; z < W5SM_PARTS; z++) q->ends[z] = ends[z];
    o->machine = q;
    rc = 0;
#undef NO
#undef U
out:
    for (int z = 0; z < W5SM_PARTS; z++) nj_free(&p[z]);
    for (int y = 0; y < 8; y++) free(ref[y]);
    free(fis); free(eis); wj_free(&d);
    return rc;
}
/* texts: bytes, ends, valid and rows of a column, one JSON value per row -> a column of this kind (W5I_TREE, W5I_GRAPH, W5I_MACHINE), its name kept */
int w5_nested_json(const W5In *texts, int kind, const char *types, size_t types_len, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    WJDoc d; wj_init(&d);
    int64_t root = -1;
    char e[400] = "";
    const W5In src = *texts;
    memset(o, 0, sizeof *o);
    o->kind = kind; o->name = src.name; o->name_len = src.name_len; o->rows = src.rows; o->valid = src.valid;
    int rc = 0;
    if (types && ((root = wj_parse(&d, (const uint8_t *)types, types_len)) < 0 || d.node[root].t != WJ_OBJ)) rc = edit_fail(e, sizeof e, "types is a JSON object: {\"field\": \"type\"}");
    if (!rc && !nested_kind(kind)) rc = edit_fail(e, sizeof e, "this is none of tree, graph, machine and code");
    if (!rc) rc = (kind == W5I_TREE ? nj_tree : kind == W5I_GRAPH ? nj_graph : kind == W5I_MACHINE ? nj_machine : nj_code)(&src, &d, root, o, keep, e, sizeof e);
    wj_free(&d);
    return rc ? edit_fail(err, errlen, "%s '%.*s': %s", nested_kind(kind) ? NJ_KIND[kind == W5I_TREE ? 0 : kind == W5I_GRAPH ? 1 : kind == W5I_MACHINE ? 2 : 3] : "column", (int)(src.name_len > 200 ? 200 : src.name_len), src.name ? (const char *)src.name : "", e) : 0;
}
