/* table/arrow.c: trees and graphs as Arrow arrays (SPEC 19.22). Part of vcol.c, which includes it after convert.c. Written after the Arrow C data interface and the Arrow columnar format 1.5.
 *   tree   large_list<struct<parent: int64, [slot: uint64], [kind], [key], fields ..>>                     ARROW:extension:name = vcol.tree
 *   graph  struct<nodes: large_list<struct<[kind], [key], fields ..>>,                                      ARROW:extension:name = vcol.graph
 *                 edges: large_list<struct<source: int64, target: int64, [directed: bool], [kind], [key], fields ..>>>
 *          edges with any number of nodes have members: large_list<struct<node: int64, side, fields ..>> instead of source and target
 * Numbers count from 0 inside each tree or graph, a root has the parent -1. The settings are JSON in ARROW:extension:metadata. Who does not know the names sees ordinary lists.
 * What Arrow cannot say about a field stands in its metadata under "vcol": {"name": its own, when it is called like one of the above, "type": .., "shape": [..]}. */

#define AW_EXT "ARROW:extension:name"
#define AW_SET "ARROW:extension:metadata"
static const char *const NEST_OWN[] = {"parent", "slot", "kind", "key", "source", "target", "directed", "members", "node", "side"};

/* ---- metadata of a field: how many, then length and bytes of every key and value (int32) */
static void aw_meta_add(struct ArrowSchema *sc, const char *key, const void *v, uint64_t n) {
    int32_t many = 0, l;
    uint64_t have = 4;
    if (sc->metadata) { memcpy(&many, sc->metadata, 4); for (int32_t k = 0; k < 2 * many; k++) { memcpy(&l, sc->metadata + have, 4); have += 4 + (uint64_t)l; } }
    const uint64_t kl = strlen(key);
    char *m = (char *)edit_xmalloc(have + 8 + kl + n);
    if (sc->metadata) memcpy(m, sc->metadata, have);
    many++; memcpy(m, &many, 4);
    l = (int32_t)kl; memcpy(m + have, &l, 4); memcpy(m + have + 4, key, kl);
    l = (int32_t)n; memcpy(m + have + 4 + kl, &l, 4); if (n) memcpy(m + have + 8 + kl, v, n);
    free((void *)(uintptr_t)sc->metadata);
    sc->metadata = m;
}
static const char *aw_meta(const struct ArrowSchema *sc, const char *key, uint64_t *n) {
    int32_t many, l; const char *p = sc->metadata;
    *n = 0;
    if (!p) return NULL;
    memcpy(&many, p, 4); p += 4;
    while (many-- > 0) {
        memcpy(&l, p, 4);
        const int mine = (size_t)l == strlen(key) && !memcmp(p + 4, key, (size_t)l);
        p += 4 + l; memcpy(&l, p, 4);
        if (mine) { *n = (uint64_t)l; return p + 4; }
        p += 4 + l;
    }
    return NULL;
}
static int nest_ext(const struct ArrowSchema *sc) {
    uint64_t n; const char *v = aw_meta(sc, AW_EXT, &n);
    return !v ? 0 : n == 9 && !memcmp(v, "vcol.tree", 9) ? W5I_TREE : n == 10 && !memcmp(v, "vcol.graph", 10) ? W5I_GRAPH : 0;
}

/* ---- what the column is, from all segments and changes that hold rows of it, without reading a row: every batch has the same schema */
typedef struct { W5R *r; uint32_t i; } NestSeg;
static NestSeg *nest_segs(W5Many *s, uint32_t col, uint32_t *n, char *err, size_t errlen) {      /* NULL: a segment is damaged */
    NestSeg *o = NULL; uint32_t cap = 0;
    *n = 0;
#define SEG(r_, lc_) do { W5R *a_ = (r_); const uint32_t i_ = a_->named[lc_]; uint32_t z_ = *n; while (z_ && (o[z_ - 1].r != a_ || o[z_ - 1].i != i_)) z_--; \
        if (!z_) { if (*n == cap) { cap = cap * 2 + 8; o = (NestSeg *)realloc(o, cap * sizeof *o); if (!o) abort(); } o[(*n)++] = (NestSeg){a_, i_}; } } while (0)
    const uint32_t g = s->col_group[col];
    if (g != OV_NOGROUP) for (uint32_t k = 0; k < s->gn[g]; k++) { if (!w5set_at(s, g, k, err, errlen)) { free(o); return NULL; } SEG(s->gf[g][k], s->col_local[col]); }
    if (s->ov) {
        if (ov_solid(s, col, err, errlen)) { free(o); return NULL; }      /* a cell that is kept as a difference has the type of the difference */
        const OvCol *c = &s->ov->col[s->ov_col[col]];
        for (uint64_t q = 0; q < c->n; q++) if (c->c[q].seg != OV_BASE && c->c[q].seg != OV_LOST && c->c[q].seg != OV_DIFF && (!q || c->c[q].seg != c->c[q - 1].seg)) SEG(s->ov->xr[c->c[q].seg], c->c[q].lc);
    }
#undef SEG
    if (!*n) { uint32_t lc; W5R *r = w5set_home(s, col, &lc); o = (NestSeg *)realloc(o, sizeof *o); if (!o) abort(); o[0] = (NestSeg){r, r->named[lc]}; *n = 1; }
    return o;
}
/* 1: the type has a form here and comes back from it */
static int leaf_fits(const W5In *c, int ragged) {
    if (!c) return 1;
    switch (c->kind) {
    case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: case W5I_CHAR: case W5I_LABELS: case W5I_TEXT: case W5I_FILES: return 1;
    case W5I_DOCS: return c->mode != 2;
    case W5I_ARRAY: { uint64_t one = 1; for (uint32_t k = 0; ragged != 1 && k < c->arr.ndim; k++) { one *= c->arr.shape[k]; if (one > INT32_MAX) return 0; } return ragged != 1 || c->arr.ndim == 1; }
    }
    return 0;
}
typedef struct { edit_Buf b, e; uint64_t *slot, size; uint32_t n; } NestLevels;        /* different texts with a number each; slot: open addressing, number + 1 */
static uint32_t level_of(NestLevels *l, const uint8_t *p, uint64_t n) {
    if (2 * (uint64_t)l->n >= l->size) {
        l->size = l->size ? l->size * 2 : 64;
        free(l->slot); l->slot = (uint64_t *)edit_xcalloc(l->size * 8);
        const uint64_t *e = (const uint64_t *)(void *)l->e.p;
        for (uint32_t z = 0; z < l->n; z++) { const uint64_t a = z ? e[z - 1] : 0; uint64_t h = khash(l->b.p + a, e[z] - a) & (l->size - 1); while (l->slot[h]) h = (h + 1) & (l->size - 1); l->slot[h] = z + 1; }
    }
    const uint64_t *e = (const uint64_t *)(void *)l->e.p;
    uint64_t h = khash(p, n) & (l->size - 1);
    for (; l->slot[h]; h = (h + 1) & (l->size - 1)) { const uint64_t z = l->slot[h] - 1, a = z ? e[z - 1] : 0; if (e[z] - a == n && (!n || !memcmp(l->b.p + a, p, n))) return (uint32_t)z; }
    if (n) edit_put(&l->b, p, n);
    const uint64_t end = l->b.n;
    edit_put(&l->e, &end, 8);
    l->slot[h] = ++l->n;
    return l->n - 1;
}
static void levels_done(NestLevels *l, W5In *c, W5Keep *k) {            /* at least one level, as the writer wants it */
    if (!l->n) level_of(l, (const uint8_t *)"", 0);
    free(l->slot);
    c->lbytes = (const uint8_t *)edit_kept(k, l->b.p ? l->b.p : edit_xmalloc(1)); c->lends = (const uint64_t *)edit_kept(k, l->e.p); c->nlevels = l->n;
}
static void levels_from(NestLevels *l, const W5In *c) { for (uint32_t z = 0; c && c->kind == W5I_LABELS && z < c->nlevels; z++) { const uint64_t a = z ? c->lends[z - 1] : 0; level_of(l, c->lbytes + a, c->lends[z] - a); } }
/* the labels of all segments, for the schema */
static const W5In *levels_all(const W5In *const *c, uint32_t n, W5Keep *k) {
    const W5In *first = NULL;
    for (uint32_t q = 0; q < n && !first; q++) first = c[q];
    if (!first || first->kind != W5I_LABELS || n == 1) return first;
    NestLevels l = {0};
    for (uint32_t q = 0; q < n; q++) levels_from(&l, c[q]);
    W5In *o = (W5In *)kdup(k, first, sizeof *o);
    levels_done(&l, o, k);
    return o;
}
static int nest_side(NestSide *o, const W5In *const *kind, const W5In *const *key, const Fields *f, const uint64_t *none, uint32_t n, W5Keep *k, char *err, size_t errlen) {
    o->kind = levels_all(kind, n, k); o->key = levels_all(key, n, k);
    if (join_fields(f, none, n, &o->f, &o->n, k, err, errlen)) return -1;
    o->ragged = (uint8_t *)kalloc(k, o->n + 1);
    const W5In **same = (const W5In **)kalloc(k, n * sizeof *same);
    W5In *all = (W5In *)kalloc(k, o->n * sizeof *all + 1);
    for (uint32_t j = 0; j < o->n; j++) {
        const W5In *a = &o->f[j];
        all[j] = *a;
        if (a->kind == W5I_LABELS) {
            for (uint32_t q = 0; q < n; q++) { same[q] = NULL; for (uint32_t z = 0; z < f[q].n; z++) if (f[q].f[z].name_len == a->name_len && !memcmp(f[q].f[z].name, a->name, a->name_len)) same[q] = &f[q].f[z]; }
            all[j] = *levels_all(same, n, k);
        }
        o->ragged[j] = a->kind != W5I_ARRAY ? 0 : a->arr.shape ? 2 : 1;       /* 2: one shape for all, which stands in the note */
        for (uint32_t q = 0; q < n && a->kind == W5I_ARRAY && a->arr.shape; q++) for (uint32_t z = 0; z < f[q].n; z++) {
            const W5In *b = &f[q].f[z];
            if (b->name_len == a->name_len && !memcmp(b->name, a->name, a->name_len) && (!b->arr.shape || b->arr.ndim != a->arr.ndim || memcmp(b->arr.shape, a->arr.shape, a->arr.ndim * 4))) o->ragged[j] = 1;
        }
    }
    o->f = all;
    return 0;
}
static int nest_plan(W5Many *s, uint32_t col, NestPlan *p, W5Keep *k, char *err, size_t errlen) {
    uint32_t n; NestSeg *g = nest_segs(s, col, &n, err, errlen);
    if (!g) return -1;
    int rc = -1;
    W5In *x = (W5In *)kalloc(k, n * sizeof *x);
    const W5In **c[6]; Fields *f[3];
    for (int z = 0; z < 6; z++) { c[z] = (const W5In **)kalloc(k, n * sizeof **c); memset(c[z], 0, n * sizeof **c); }
    for (int z = 0; z < 3; z++) { f[z] = (Fields *)kalloc(k, n * sizeof **f); memset(f[z], 0, n * sizeof **f); }
    uint64_t *none = (uint64_t *)kalloc(k, n * 8); memset(none, 0, n * 8);
    memset(p, 0, sizeof *p);
    for (uint32_t q = 0; q < n; q++) {
        if (native_rows(g[q].r, g[q].i, 0, 0, &x[q], k, err, errlen)) goto out;
        if (x[q].kind == W5I_TREE) {
            const W5TreeIn *t = x[q].tree;
            p->tree = 1; p->slot |= rd_kid(g[q].r, g[q].i, SLOT) >= 0; p->many |= t->many; p->bfs |= t->bfs; if (!p->find[0]) p->find[0] = t->find;
            c[0][q] = t->kind; c[1][q] = t->key; f[0][q] = (Fields){t->fields, t->nfields};
        } else {
            const W5GraphIn *t = x[q].graph;
            p->wide |= t->given == W5G_MEMBERS; p->mixed |= t->directed == W5G_MIXED || (q && t->directed != p->way); if (!q) { p->way = t->directed; p->form = t->form; }
            if (!p->find[0]) p->find[0] = t->node_find;
            if (!p->find[1]) p->find[1] = t->edge_find;
            c[0][q] = t->node_kind; c[1][q] = t->node_key; f[0][q] = (Fields){t->node_fields, t->n_node_fields};
            c[2][q] = t->edge_kind; c[3][q] = t->edge_key; f[1][q] = (Fields){t->edge_fields, t->n_edge_fields};
            f[2][q] = (Fields){t->member_fields, t->n_member_fields};
        }
    }
    rc = 0;
    for (int z = 0; z < 3 && !rc; z++) rc = nest_side(&p->side[z], c[2 * z], c[2 * z + 1], f[z], none, n, k, err, errlen);
    for (int z = 0; z < 3 && !rc; z++) {
        const NestSide *d = &p->side[z];
        if (!leaf_fits(d->kind, 0) || !leaf_fits(d->key, 0)) rc = 1;
        for (uint32_t j = 0; j < d->n; j++) if (!leaf_fits(&d->f[j], d->ragged[j])) rc = 1;
    }
out:
    free(g);
    return rc;
}

/* ---- out */

/* a column of n rows like `like`; c NULL: all of them null */
static int nest_leaf(const W5In *like, int ragged, const W5In *c, uint64_t n, const char *name, const char *own, struct ArrowSchema *sc, struct ArrowArray *ar, W5Keep *k, char *err, size_t errlen) {
    W5In z; W5Val v; WJBuf note = {0}; char t[200] = "";
    memset(&v, 0, sizeof v);
    if (!c) { if (null_rows(like, n, &z, k, err, errlen)) return -1; c = &z; }
    v.rows = n; v.dtype = 0x90;
    if (c->valid) { v.valid = (uint8_t *)edit_xmalloc(n + 1); memcpy(v.valid, c->valid, n); }
#define COPY(to, from, len) do { const uint64_t l_ = (len); *(void **)&(to) = edit_xmalloc(l_ + 8); if (l_) memcpy((to), (from), l_); } while (0)
    switch (like->kind) {
    case W5I_NUMBERS: v.kind = W5V_NUMBERS; v.k = like->nk; v.w = like->nw; COPY(v.data, c->values, n * (uint64_t)v.w); break;
    case W5I_DATETIME: v.kind = W5V_DATETIME; v.unit = like->unit; COPY(v.data, c->values, n * 8); if (v.unit < 7) snprintf(t, sizeof t, "\"type\": \"datetime\", \"unit\": %d", v.unit); break;
    case W5I_DECIMAL: v.kind = W5V_DECIMAL; v.places = like->places; COPY(v.data, c->values, n * 8); break;
    case W5I_CHAR: v.kind = W5V_CHAR; COPY(v.data, c->codes, n * 4); snprintf(t, sizeof t, "\"type\": \"char\""); break;
    case W5I_LABELS: {                                                  /* as texts: not every reader of Parquet takes a dictionary inside of a struct */
        uint64_t all = 0;
        v.kind = W5V_BYTES; v.ends = (uint64_t *)edit_xmalloc(n * 8 + 8);
#define LABEL(r) const uint32_t q_ = c->codes[r]; const int is_ = (!c->valid || c->valid[r]) && q_ < c->nlevels; const uint64_t a_ = is_ && q_ ? c->lends[q_ - 1] : 0, l_ = is_ ? c->lends[q_] - a_ : 0
        for (uint64_t r = 0; r < n; r++) { LABEL(r); v.ends[r] = all += l_; }
        v.bytes = (uint8_t *)edit_xmalloc(all + 1);
        for (uint64_t r = 0; r < n; r++) { LABEL(r); if (l_) memcpy(v.bytes + v.ends[r] - l_, c->lbytes + a_, l_); }
#undef LABEL
        snprintf(t, sizeof t, "\"type\": \"labels\", \"ordered\": %s", like->ordered ? "true" : "false");
        break;
    }
    case W5I_ARRAY: {
        const W5Arr *a = &c->arr; const uint32_t nd = like->arr.ndim;
        uint64_t at = 0, o = 0, all = 0;                                /* always lists of any length: programs that write Parquet cannot all have nulls among lists of one length */
        v.kind = W5V_ARRAY; v.k = like->arr.ek; v.w = like->arr.ew; v.ndim = 1; v.shapes = (uint32_t *)edit_xcalloc(n * 4 + 4);
        for (int pass = 0; pass < 2; pass++) {                          /* how many bytes, then the bytes */
            for (uint64_t r = at = o = 0; r < n; r++) {
                const int is = !c->valid || c->valid[r];
                uint64_t len = (uint64_t)like->arr.ew;
                for (uint32_t j = 0; j < nd; j++) { const uint32_t x = a->shape ? a->shape[j] : a->shapes[r * nd + j]; len *= x; }
                if (pass && is) v.shapes[r] = (uint32_t)(len / (uint64_t)like->arr.ew);
                if (pass && is && len) memcpy(v.data + o, (const uint8_t *)a->data + at, len);
                if (a->shape || is) at += len;
                o += is ? len : 0;
            }
            if (!pass) { all = o; v.data = (uint8_t *)edit_xcalloc(all + 8); }
        }
        int l = snprintf(t, sizeof t, "\"type\": %d, \"shape\": [", like->arr.code);
        for (uint32_t j = 0; j < nd && ragged != 1; j++) l += snprintf(t + l, sizeof t - (size_t)l, "%s%u", j ? ", " : "", like->arr.shape[j]);
        snprintf(t + l, sizeof t - (size_t)l, "]");
        break;
    }
    default:
        v.kind = W5V_BYTES; COPY(v.ends, c->ends, n * 8); COPY(v.bytes, c->bytes, n ? c->ends[n - 1] : 0);
        if (like->kind == W5I_FILES) { v.dtype = 0xE1; snprintf(t, sizeof t, "\"type\": \"file\", \"code\": %d", like->arr.code); }
        if (like->kind == W5I_DOCS) snprintf(t, sizeof t, "\"type\": \"json\", \"mode\": %d, \"yaml\": %s", like->mode, like->yaml ? "true" : "false");
    }
#undef COPY
    const int rc = aw_column(&v, (const uint8_t *)name, strlen(name), sc, ar, err, errlen);
    w5v_free(&v);
    if (rc) return -1;
    if (own || *t) {
        wjb_put(&note, "{", 1);
        if (own) { wjb_put(&note, "\"name\": ", 8); wj_quote(like->name, like->name_len, 0, &note); if (*t) wjb_put(&note, ", ", 2); }
        wjb_put(&note, t, strlen(t));
        if (like->kind == W5I_LABELS && like->nlevels && (like->ordered || like->lends[like->nlevels - 1] <= 65536)) {        /* without an order a long list is not worth it: they are in the rows */
            wjb_put(&note, ", \"levels\": [", 13);
            for (uint32_t j = 0; j < like->nlevels; j++) { const uint64_t a = j ? like->lends[j - 1] : 0; if (j) wjb_put(&note, ", ", 2); wj_quote(like->lbytes + a, like->lends[j] - a, 0, &note); }
            wjb_put(&note, "]", 1);
        }
        wjb_put(&note, "}", 1);
        aw_meta_add(sc, "vcol", note.p, note.n);
        free(note.p);
    }
    return 0;
}
static int nest_name(const NestSide *p, uint32_t j, char **out) {       /* a field called like a part gets _ behind its name: 1 */
    const W5In *f = &p->f[j];
    char *s = (char *)edit_xmalloc(f->name_len + p->n + 12);
    memcpy(s, f->name, f->name_len); s[f->name_len] = 0;
    int moved = 0;
    for (int again = 1; again;) {
        again = 0;
        for (size_t z = 0; z < sizeof NEST_OWN / sizeof *NEST_OWN; z++) if (!strcmp(s, NEST_OWN[z])) again = 1;
        for (uint32_t q = 0; moved && q < p->n; q++) if (q != j && strlen(s) == p->f[q].name_len && !memcmp(s, p->f[q].name, p->f[q].name_len)) again = 1;
        if (again) { strcat(s, "_"); moved = 1; }
    }
    *out = s;
    return moved;
}
/* a list of structs: ends of rows, then the parts that are there (plain ones as int64, "directed" as bytes, "side" as texts), kind, key and fields */
typedef struct { const char *name; char type; const void *p; } NestPart;
static int nest_list(const NestSide *p, const W5In *kind, const W5In *key, const W5In *f, uint32_t nf, const NestPart *part, uint32_t np, int deeper, const char *name, const uint8_t *valid, uint64_t rows, const uint64_t *ends,
                     struct ArrowSchema *sc, struct ArrowArray *ar, W5Keep *k, char *err, size_t errlen) {
    const uint64_t n = rows ? ends[rows - 1] : 0;
    uint64_t nulls = 0;
    uint8_t *bm = valid ? aw_bits(valid, rows, 0, &nulls) : NULL;
    aw_node(sc, ar, "+L", (const uint8_t *)name, strlen(name), rows, nulls, 2, bm, aw_offsets(ends, rows), NULL, 1);
    struct ArrowSchema *is = sc->children[0]; struct ArrowArray *ia = ar->children[0];
    const int number = !np && !p->kind && !p->key && !p->n && !deeper;  /* nothing to say of a node: its number, for Parquet has no empty structs */
    aw_node(is, ia, "+s", (const uint8_t *)"item", 4, n, 0, 1, NULL, NULL, NULL, np + (p->kind != NULL) + (p->key != NULL) + p->n + (uint32_t)number + (uint32_t)deeper);
    is->flags = 0;
    uint32_t at = 0;
    for (uint32_t q = 0; q < np; q++, at++) {
        const uint64_t w = part[q].type == 'b' ? 1 : 8;
        W5Val v; memset(&v, 0, sizeof v);
        v.rows = n;
        if (part[q].type == 's') {                                      /* side of a member */
            static const char *const side[] = {"", "source", "target"};
            const uint8_t *s = (const uint8_t *)part[q].p; uint64_t all = 0;
            v.kind = W5V_BYTES; v.dtype = 0x90; v.valid = (uint8_t *)edit_xmalloc(n + 1); v.ends = (uint64_t *)edit_xmalloc(n * 8 + 8); v.bytes = (uint8_t *)edit_xmalloc(n * 6 + 1);
            for (uint64_t r = 0; r < n; r++) { const int x = s && s[r] < 3 ? s[r] : 0; v.valid[r] = x != 0; memcpy(v.bytes + all, side[x], strlen(side[x])); v.ends[r] = all += strlen(side[x]); }
        } else {
            v.kind = W5V_NUMBERS; v.k = part[q].type; v.w = (int)w; v.data = (uint8_t *)edit_xcalloc(n * w + 8);
            if (n && part[q].p) memcpy(v.data, part[q].p, n * w);
        }
        const int rc = aw_column(&v, (const uint8_t *)part[q].name, strlen(part[q].name), is->children[at], ia->children[at], err, errlen);
        w5v_free(&v);
        if (rc) return -1;
        if (part[q].type != 's') is->children[at]->flags = 0;
    }
    if (number) {
        int64_t *x = (int64_t *)edit_xmalloc(n * 8 + 8);
        for (uint64_t r = 0, a = 0; r < rows; a = ends[r++]) for (uint64_t j = a; j < ends[r]; j++) x[j] = (int64_t)(j - a);
        aw_node(is->children[at], ia->children[at], "l", (const uint8_t *)"node", 4, n, 0, 2, NULL, x, NULL, 0);
        at++;
    }
    if (p->kind) { if (nest_leaf(p->kind, 0, kind, n, "kind", NULL, is->children[at], ia->children[at], k, err, errlen)) return -1; at++; }
    if (p->key) { if (nest_leaf(p->key, 0, key, n, "key", NULL, is->children[at], ia->children[at], k, err, errlen)) return -1; at++; }
    for (uint32_t j = 0; j < p->n; j++, at++) {
        const W5In *c = NULL; char *own;
        for (uint32_t q = 0; q < nf && !c; q++) if (f[q].name_len == p->f[j].name_len && !memcmp(f[q].name, p->f[j].name, f[q].name_len)) c = &f[q];
        const int moved = nest_name(p, j, &own), rc = nest_leaf(&p->f[j], p->ragged[j], c, n, own, moved ? "" : NULL, is->children[at], ia->children[at], k, err, errlen);
        free(own);
        if (rc) return -1;
    }
    return 0;                                                           /* deeper: the last child is still empty, the caller fills it */
}
/* rows of a column with trees or graphs. 1: it has values without a form here, nothing was made. The caller releases sc and ar, also after an error */
static int nest_out(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t start, uint64_t n, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen) {
    W5Keep keep = {0}; NestPlan p; W5In c; char set[200], *name = NULL;
    uint64_t *own = NULL;
    int rc = nest_plan(s, col, &p, &keep, err, errlen);
    if (rc) goto out;
    rc = -1;
    if (!rows) { own = (uint64_t *)edit_xmalloc(n * 8 + 8); for (uint64_t r = 0; r < n; r++) own[r] = start + r; rows = own; }
    if (w5set_arrays(s, col, rows, n, &c, &keep, err, errlen)) goto out;
    name = (char *)edit_xmalloc(nl + 1); if (nl) memcpy(name, nm, nl);
    name[nl] = 0;
    if (p.tree) {
        const W5TreeIn *t = c.tree;
        const NestPart part[] = {{"parent", 'i', t->parent}, {"slot", 'u', p.slot && !t->slot ? tree_places(&c, &keep) : t->slot}};
        rc = nest_list(&p.side[0], t->kind, t->key, t->fields, t->nfields, part, 1 + (uint32_t)p.slot, 0, name, c.valid, n, c.ends, sc, ar, &keep, err, errlen);
        snprintf(set, sizeof set, "{\"tree\": 1, \"many\": %s, \"bfs\": %s, \"index\": %d}", p.many ? "true" : "false", p.bfs ? "true" : "false", p.find[0]);
    } else {
        const W5GraphIn *g = c.graph;
        const uint64_t m = n ? g->edge_ends[n - 1] : 0;
        uint64_t nulls = 0; uint8_t *bm = c.valid ? aw_bits(c.valid, n, 0, &nulls) : NULL, *way = (uint8_t *)kalloc(&keep, m + 1);
        for (uint64_t e = 0; e < m; e++) way[e] = g->directed == W5G_MIXED ? g->mixed[e] : g->directed == W5G_DIRECTED;
        aw_node(sc, ar, "+s", nm, nl, n, nulls, 1, bm, NULL, NULL, 2);
        const NestPart two[] = {{"source", 'i', g->source}, {"target", 'i', g->target}, {"directed", 'b', way}}, member[] = {{"node", 'i', g->member}, {"side", 's', g->side}};
        rc = nest_list(&p.side[0], g->node_kind, g->node_key, g->node_fields, g->n_node_fields, NULL, 0, 0, "nodes", NULL, n, g->node_ends, sc->children[0], ar->children[0], &keep, err, errlen);
        if (!rc) rc = nest_list(&p.side[1], g->edge_kind, g->edge_key, g->edge_fields, g->n_edge_fields, p.wide ? two + 2 : two, (p.wide ? 0 : 2) + (uint32_t)p.mixed, p.wide, "edges", NULL, n, g->edge_ends, sc->children[1], ar->children[1], &keep, err, errlen);
        if (!rc && p.wide) {
            struct ArrowSchema *es = sc->children[1]->children[0]; struct ArrowArray *ea = ar->children[1]->children[0];
            uint64_t *z = (uint64_t *)kalloc(&keep, m * 8 + 8); memset(z, 0, m * 8 + 8);
            const int has = g->given == W5G_MEMBERS;
            rc = nest_list(&p.side[2], NULL, NULL, has ? g->member_fields : NULL, has ? g->n_member_fields : 0, member, 2, 0, "members", NULL, m, has && m ? g->member_ends : z, es->children[es->n_children - 1], ea->children[ea->n_children - 1], &keep, err, errlen);
        }
        static const char *const form[] = {"auto", "list", "out", "in", "both"};
        snprintf(set, sizeof set, "{\"graph\": 1, \"form\": \"%s\", \"directed\": %s, \"hyper\": %s, \"node_index\": %d, \"edge_index\": %d}", form[p.form >= 0 && p.form < 5 ? p.form : 0], p.mixed ? "\"mixed\"" : p.way == W5G_DIRECTED ? "true" : "false", p.wide ? "true" : "false", p.find[0], p.find[1]);
    }
    if (!rc) { aw_meta_add(sc, AW_EXT, p.tree ? "vcol.tree" : "vcol.graph", p.tree ? 9 : 10); aw_meta_add(sc, AW_SET, set, strlen(set)); }
out:
    free(own); free(name); w5b_keep_free(&keep);
    return rc;
}

/* ---- in */

/* texts -> labels, numbered in the order in which they come; levels that were given first */
static void nest_labels(W5In *c, const WJDoc *d, int64_t levels, int ordered, W5Keep *k) {
    uint32_t *codes = (uint32_t *)kalloc(k, c->rows * 4 + 4);
    NestLevels l = {0};
    if (levels >= 0 && d->node[levels].t == WJ_ARR) for (uint64_t q = (uint64_t)levels + 1, j = 0; j < d->node[levels].n; j++, q = d->node[q].end) if (d->node[q].t == WJ_STR) level_of(&l, d->text + d->node[q].v.s.a, d->node[q].v.s.b);
    for (uint64_t r = 0; r < c->rows; r++) { const uint64_t a = r ? c->ends[r - 1] : 0; codes[r] = c->valid && !c->valid[r] ? 0 : level_of(&l, c->bytes + a, c->ends[r] - a); }
    levels_done(&l, c, k);
    c->kind = W5I_LABELS; c->codes = codes; c->ordered = ordered; c->bytes = NULL; c->ends = NULL;
}
/* an enum: names in the dictionary, the rest in the note: {"type": "enum", "numbers": [..], "withdrawn": [places]} */
static void enum_note(const uint8_t *lb, const uint64_t *le, uint32_t n, const uint8_t *states, const int64_t *numbers, WJBuf *o) {
    char t[32];
    (void)lb; (void)le;
#define SAY(...) do { const int l_ = snprintf(t, sizeof t, __VA_ARGS__); wjb_put(o, t, (uint64_t)l_); } while (0)
    SAY("{\"type\": \"enum\"");
    if (numbers) { SAY(", \"numbers\": ["); for (uint32_t k = 0; k < n; k++) SAY("%s%lld", k ? ", " : "", (long long)numbers[k]); SAY("]"); }
    if (states && memchr(states, 1, n)) { int any = 0; SAY(", \"withdrawn\": ["); for (uint32_t k = 0; k < n; k++) if (states[k]) SAY("%s%u", any++ ? ", " : "", k); SAY("]"); }
    SAY("}");
#undef SAY
}
static void enum_noted(W5In *c, const WJDoc *d, int64_t m, W5Keep *k) {
    const int64_t v = meta_get(d, m, "numbers"), g = meta_get(d, m, "withdrawn");
    c->kind = W5I_ENUM; c->ordered = 0; c->old_names = 1;             /* a whole column: rows with a withdrawn name come along */
    if (v >= 0 && d->node[v].t == WJ_ARR && d->node[v].n == c->nlevels) {
        int64_t *x = (int64_t *)kalloc(k, c->nlevels * 8ull); int ok = 1;
        for (uint32_t q = 0; q < c->nlevels; q++) { const WJNode *y = &d->node[(uint64_t)v + 1 + q]; ok &= y->t == WJ_INT; x[q] = y->t == WJ_INT ? y->v.i : 0; }
        if (ok) c->numbers = x;
    }
    if (g >= 0 && d->node[g].t == WJ_ARR && d->node[g].n) {
        uint8_t *x = (uint8_t *)kalloc(k, c->nlevels); memset(x, 0, c->nlevels);
        for (uint32_t q = 0; q < d->node[g].n; q++) { const WJNode *y = &d->node[(uint64_t)g + 1 + q]; if (y->t == WJ_INT && y->v.i >= 0 && y->v.i < c->nlevels) x[y->v.i] = 1; }
        c->states = x;
    }
}
/* a column after arrow_col: the type and the name that its note says, where the values still fit them */
static void nest_note(const struct ArrowSchema *sc, W5In *c, W5Keep *k) {
    uint64_t n; const char *t = aw_meta(sc, "vcol", &n);
    WJDoc d; wj_init(&d);
    const int64_t m = t ? wj_parse(&d, (const uint8_t *)t, n) : -1;
#define SAYS(word) (y >= 0 && d.node[y].t == WJ_STR && d.node[y].v.s.b == strlen(word) && !memcmp(d.text + d.node[y].v.s.a, word, strlen(word)))
    if (m >= 0 && d.node[m].t == WJ_OBJ) {
        const int64_t nm = meta_get(&d, m, "name"), y = meta_get(&d, m, "type");
        if (nm >= 0 && d.node[nm].t == WJ_STR) { c->name = (const uint8_t *)kdup(k, d.text + d.node[nm].v.s.a, d.node[nm].v.s.b); c->name_len = (uint32_t)d.node[nm].v.s.b; }
        if (c->kind == W5I_TEXT && SAYS("json")) {
            const int64_t mode = meta_get(&d, m, "mode"), yaml = meta_get(&d, m, "yaml");
            c->kind = W5I_DOCS; c->mode = mode >= 0 && d.node[mode].t == WJ_INT && d.node[mode].v.i == 1; c->yaml = yaml >= 0 && d.node[yaml].t == WJ_TRUE;
        } else if (c->kind == W5I_BYTES && !c->nw && SAYS("file")) {
            const int64_t code = meta_get(&d, m, "code");
            if (code >= 0 && d.node[code].t == WJ_INT && ((d.node[code].v.i >= 0xE1 && d.node[code].v.i <= 0xE6) || d.node[code].v.i == W5T_VCOL)) { c->kind = W5I_FILES; c->arr.code = (int)d.node[code].v.i; }
        } else if (c->kind == W5I_LABELS && SAYS("enum")) enum_noted(c, &d, m, k);
        else if (c->kind == W5I_TEXT && SAYS("labels")) {
            const int64_t o = meta_get(&d, m, "ordered");
            nest_labels(c, &d, meta_get(&d, m, "levels"), o >= 0 && d.node[o].t == WJ_TRUE, k);
        } else if (c->kind == W5I_NUMBERS && c->nk == 'u' && c->nw == 4 && SAYS("char")) { c->kind = W5I_CHAR; c->codes = (const uint32_t *)c->values; c->values = NULL; }
        else if (c->kind == W5I_DATETIME && c->unit >= 6 && SAYS("datetime")) {        /* longer units left as seconds, which are milliseconds in Parquet */
            const int64_t u = meta_get(&d, m, "unit"), *x = (const int64_t *)c->values;
            const int to = u >= 0 && d.node[u].t == WJ_INT && d.node[u].v.i >= 0 && d.node[u].v.i < 7 ? (int)d.node[u].v.i : -1;
            int64_t *o = (int64_t *)kalloc(k, c->rows * 8 + 8), back = 0;
            int ok = to >= 0;
            for (uint64_t r = 0; ok && r < c->rows; r++) {
                W5DateTime w;
                if (x[r] == INT64_MIN || (c->valid && !c->valid[r])) { o[r] = INT64_MIN; continue; }
                ok = !w5_epoch_to_dt(x[r], c->unit, &w) && !w5_dt_to_epoch(&w, to, &o[r]) && !w5_epoch_to_dt(o[r], to, &w) && !w5_dt_to_epoch(&w, c->unit, &back) && back == x[r];
            }
            if (ok) { c->values = o; c->unit = to; c->valid = NULL; }
        } else if (c->kind == W5I_ARRAY && y >= 0 && d.node[y].t == WJ_INT && d.node[y].v.i >= 0xE1 && d.node[y].v.i <= 0xE6) {
            const int64_t sh = meta_get(&d, m, "shape");
            if (c->arr.shapes && sh >= 0 && d.node[sh].t == WJ_ARR && !d.node[sh].n) c->arr.code = (int)d.node[y].v.i;
            else if (sh >= 0 && d.node[sh].t == WJ_ARR && d.node[sh].n >= 1 && d.node[sh].n <= 8) {
                uint32_t *s = (uint32_t *)kalloc(k, 32); uint64_t q = (uint64_t)sh + 1, all = 1; int ok = 1;
                for (uint32_t j = 0; j < d.node[sh].n; j++) { ok &= d.node[q].t == WJ_INT && d.node[q].v.i >= 0 && d.node[q].v.i <= INT32_MAX; if (!ok) break; s[j] = (uint32_t)d.node[q].v.i; all *= s[j]; ok &= all <= INT32_MAX; q = d.node[q].end; }
                if (ok && c->arr.shapes) {                             /* lists that all have this many numbers are arrays of the one shape again; a null row has zeros */
                    const uint64_t w = all * (uint64_t)c->arr.ew; const uint8_t *from = (const uint8_t *)c->arr.data;
                    for (uint64_t r = 0; ok && r < c->rows; r++) ok = (c->valid && !c->valid[r]) || c->arr.shapes[r] == all;
                    if (ok) {
                        uint8_t *o = (uint8_t *)kalloc(k, c->rows * w + 8);
                        for (uint64_t r = 0; r < c->rows; r++) { const int is = !c->valid || c->valid[r]; if (is && w) memcpy(o + r * w, from, w); else if (w) memset(o + r * w, 0, w); if (is) from += w; }
                        c->arr.data = o; c->arr.shapes = NULL; c->arr.shape = s; c->arr.code = (int)d.node[y].v.i; c->arr.ndim = d.node[sh].n;
                    }
                } else if (ok && all == c->arr.shape[0]) { c->arr.code = (int)d.node[y].v.i; c->arr.ndim = d.node[sh].n; c->arr.shape = s; }
            }
        }
    }
#undef SAYS
    wj_free(&d);
}
/* lists of numbers -> arrays of one axis */
static int arrow_list(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen) {
    static const struct { char f, k; int w; } num[] = {{'c', 'i', 1}, {'s', 'i', 2}, {'i', 'i', 4}, {'l', 'i', 8}, {'C', 'u', 1}, {'S', 'u', 2}, {'I', 'u', 4}, {'L', 'u', 8}, {'e', 'f', 2}, {'f', 'f', 4}, {'g', 'f', 8}};
    if (sc->n_children != 1 || a->n_children != 1) return edit_fail(err, errlen, "column '%s': a list has one kind of items", sc->name ? sc->name : "");
    const struct ArrowSchema *is = sc->children[0]; const struct ArrowArray *ia = a->children[0];
    const char *f = is->format ? is->format : "";
    size_t z = 0;
    while (z < sizeof num / sizeof *num && (num[z].f != f[0] || f[1])) z++;
    if (z == sizeof num / sizeof *num || is->dictionary) return edit_fail(err, errlen, "column '%s': lists hold numbers here, not the Arrow format '%s'", sc->name ? sc->name : "", f);
    const uint64_t w = (uint64_t)num[z].w; const uint8_t *data = (const uint8_t *)ia->buffers[1], *bits = ia->null_count != 0 ? (const uint8_t *)ia->buffers[0] : NULL;
    const int fixed = sc->format[1] == 'w', large = sc->format[1] == 'L';
    const uint64_t size = fixed ? strtoull(sc->format + 3, NULL, 10) : 0;
    uint32_t *shape = (uint32_t *)kalloc(k, (fixed ? 1 : rows) * 4 + 4);
    uint64_t all = 0;
#define FROM(r) (fixed ? (uint64_t)(from + (int64_t)(r)) * size : large ? (uint64_t)((const int64_t *)a->buffers[1])[from + (int64_t)(r)] : (uint64_t)((const int32_t *)a->buffers[1])[from + (int64_t)(r)])
    if (fixed) { if (!size || size > UINT32_MAX) return edit_fail(err, errlen, "column '%s': lists of a length that arrays do not have", sc->name ? sc->name : ""); shape[0] = (uint32_t)size; all = rows * size; }
    else for (uint64_t r = 0; r < rows; r++) { const uint64_t m = in->valid && !in->valid[r] ? 0 : FROM(r + 1) - FROM(r); if (m > UINT32_MAX) return edit_fail(err, errlen, "a list with more than 4294967295 numbers"); shape[r] = (uint32_t)m; all += m; }
    uint8_t *o = (uint8_t *)kalloc(k, all * w + 8), *at = o;
    for (uint64_t r = 0; r < rows; r++) {
        const int is_ = !in->valid || in->valid[r]; const uint64_t m = fixed ? size : shape[r], b = (is_ ? FROM(r) : 0) + (uint64_t)ia->offset;
        for (uint64_t j = 0; bits && is_ && j < m; j++) if (!(bits[(b + j) >> 3] >> ((b + j) & 7) & 1)) return edit_fail(err, errlen, "column '%s': a list with a null in it", sc->name ? sc->name : "");
        if (is_ && m) memcpy(at, data + b * w, m * w); else if (m) memset(at, 0, m * w);
        at += m * w;
    }
#undef FROM
    in->kind = W5I_ARRAY; in->arr.code = 0xE4; in->arr.ek = num[z].k; in->arr.ew = (int)w; in->arr.data = o; in->arr.ndim = 1;
    if (fixed) in->arr.shape = shape; else in->arr.shapes = shape;
    return 0;
}
/* whole numbers of any width as int64; null: what a null is, or an error when it is INT64_MIN */
static int64_t *nest_i64(const W5In *c, int64_t null, W5Keep *k, char *err, size_t errlen) {
    if (c->kind != W5I_NUMBERS || (c->nk != 'i' && c->nk != 'u')) { edit_fail(err, errlen, "'%.*s' holds whole numbers", (int)c->name_len, c->name); return NULL; }
    int64_t *o = (int64_t *)kalloc(k, c->rows * 8 + 8);
    for (uint64_t r = 0; r < c->rows; r++) {
        uint64_t x = 0; const int b = 64 - 8 * c->nw;
        if (c->valid && !c->valid[r]) { if (null == INT64_MIN) { edit_fail(err, errlen, "'%.*s' has a null", (int)c->name_len, c->name); return NULL; } o[r] = null; continue; }
        memcpy(&x, (const uint8_t *)c->values + r * (uint64_t)c->nw, (size_t)c->nw);
        o[r] = c->nk == 'i' && b ? (int64_t)(x << b) >> b : (int64_t)x;
        if (c->nk == 'u' && o[r] < 0) { edit_fail(err, errlen, "'%.*s' has a number that is too large", (int)c->name_len, c->name); return NULL; }
    }
    return o;
}
/* a list of structs -> ends, and its columns: own[..] those with the names of NEST_OWN, f the others. The schema of "members" in edges is given back, not read */
typedef struct { uint64_t *ends, n; const W5In *own[sizeof NEST_OWN / sizeof *NEST_OWN]; W5In *f; uint32_t nf; const struct ArrowSchema *ms; const struct ArrowArray *ma; int64_t mfrom; } NestIn;
enum { OWN_PARENT, OWN_SLOT, OWN_KIND, OWN_KEY, OWN_SOURCE, OWN_TARGET, OWN_DIRECTED, OWN_MEMBERS, OWN_NODE, OWN_SIDE };
static int nest_struct(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, const uint8_t *valid, uint32_t mine, NestIn *o, W5Keep *k, char *err, size_t errlen) {
    const char *what = sc->name ? sc->name : "", *fmt = sc->format ? sc->format : "";
    const int large = !strcmp(fmt, "+L");
    memset(o, 0, sizeof *o);
    if ((!large && strcmp(fmt, "+l")) || sc->n_children != 1 || a->n_children != 1 || !sc->children[0]->format || strcmp(sc->children[0]->format, "+s") || sc->children[0]->n_children != a->children[0]->n_children)
        return edit_fail(err, errlen, "'%s' is not a list of structs, as Vcol writes it", what);
    const struct ArrowSchema *is = sc->children[0]; const struct ArrowArray *ia = a->children[0];
#define OFF(r) (large ? ((const int64_t *)a->buffers[1])[from + (int64_t)(r)] : (int64_t)((const int32_t *)a->buffers[1])[from + (int64_t)(r)])
    const int64_t first = rows ? OFF(0) : 0;
    o->ends = (uint64_t *)kalloc(k, rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        o->ends[r] = (uint64_t)(OFF(r + 1) - first);
        if (((valid && !valid[r]) || (a->null_count != 0 && a->buffers[0] && !(((const uint8_t *)a->buffers[0])[(from + (int64_t)r) >> 3] >> ((from + (int64_t)r) & 7) & 1))) && OFF(r + 1) != OFF(r))
            return edit_fail(err, errlen, "'%s': a null row has items", what);
    }
#undef OFF
    o->n = rows ? o->ends[rows - 1] : 0;
    const int64_t at = first + ia->offset;
    if (ia->null_count != 0 && ia->buffers[0]) for (uint64_t j = 0; j < o->n; j++) if (!(((const uint8_t *)ia->buffers[0])[(at + (int64_t)j) >> 3] >> ((at + (int64_t)j) & 7) & 1)) return edit_fail(err, errlen, "'%s': an item is null", what);
    W5In *c = (W5In *)kalloc(k, ((size_t)is->n_children + 1) * sizeof *c), *own = (W5In *)kalloc(k, sizeof NEST_OWN / sizeof *NEST_OWN * sizeof *own);
    for (int64_t q = 0; q < is->n_children; q++) {
        const struct ArrowSchema *cs = is->children[q]; const struct ArrowArray *ca = ia->children[q];
        size_t z = 0;
        while (z < sizeof NEST_OWN / sizeof *NEST_OWN && strcmp(cs->name ? cs->name : "", NEST_OWN[z])) z++;
        const int part = z < sizeof NEST_OWN / sizeof *NEST_OWN && mine >> z & 1;
        if (part && z == OWN_MEMBERS) { o->ms = cs; o->ma = ca; o->mfrom = ca->offset + at; continue; }
        W5In *x = part ? &own[z] : &c[o->nf];
        if (arrow_col(cs, ca, ca->offset + at, o->n, x, k, err, errlen)) return -1;
        nest_note(cs, x, k);
        if (part) o->own[z] = x; else o->nf++;
    }
    o->f = c;
    return 0;
}
#define MINE(x) (1u << OWN_##x)
/* "a dictionary or labels" is what a kind is; texts may come from a program that lost the note */
static int nest_kind(const W5In **kind, W5Keep *k, char *err, size_t errlen) {
    if (!*kind || (*kind)->kind == W5I_LABELS) return 0;
    if ((*kind)->kind != W5I_TEXT) return edit_fail(err, errlen, "'kind' holds texts");
    WJDoc none; wj_init(&none);
    W5In *c = (W5In *)kdup(k, *kind, sizeof *c);
    nest_labels(c, &none, -1, 0, k);
    *kind = c;
    return 0;
}
/* a column that says it is one of ours */
static int nest_arrow_in(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen) {
    uint64_t sl; const char *st = aw_meta(sc, AW_SET, &sl);
    WJDoc d; wj_init(&d);
    const int64_t m = st ? wj_parse(&d, (const uint8_t *)st, sl) : -1;
#define IS(key) (m >= 0 && d.node[m].t == WJ_OBJ && meta_get(&d, m, key) >= 0 && d.node[meta_get(&d, m, key)].t == WJ_TRUE)
#define INT(key) (m >= 0 && d.node[m].t == WJ_OBJ && meta_get(&d, m, key) >= 0 && d.node[meta_get(&d, m, key)].t == WJ_INT ? (int)d.node[meta_get(&d, m, key)].v.i : 0)
    const int many = IS("many"), bfs = IS("bfs"), directed = IS("directed"), hyper = IS("hyper"), index[3] = {INT("index"), INT("node_index"), INT("edge_index")};
    int form = W5G_AUTO, rc = -1;
    if (m >= 0 && d.node[m].t == WJ_OBJ) {
        const int64_t f = meta_get(&d, m, "form");
        if (f >= 0 && d.node[f].t == WJ_STR) { static const char *const w[] = {"", "list", "out", "in", "both"}; for (int z = 1; z < 5; z++) if (d.node[f].v.s.b == strlen(w[z]) && !memcmp(d.text + d.node[f].v.s.a, w[z], strlen(w[z]))) form = z; }
    }
#undef IS
#undef INT
    wj_free(&d);
#define FIND(x) ((x) >= W5IDS_NEVER && (x) <= W5IDS_ALL ? (x) : W5IDS_AUTO)
    in->kind = nest_ext(sc);
    if (in->kind == W5I_TREE) {
        NestIn n;
        W5TreeIn *t = (W5TreeIn *)kalloc(k, sizeof *t); memset(t, 0, sizeof *t);
        if (nest_struct(sc, a, from, rows, in->valid, MINE(PARENT) | MINE(SLOT) | MINE(KIND) | MINE(KEY), &n, k, err, errlen) || nest_kind(&n.own[OWN_KIND], k, err, errlen)) return -1;
        if (!n.own[OWN_PARENT]) return edit_fail(err, errlen, "a tree without 'parent'");
        if (!(t->parent = nest_i64(n.own[OWN_PARENT], -1, k, err, errlen)) || (n.own[OWN_SLOT] && !(t->slot = (const uint64_t *)nest_i64(n.own[OWN_SLOT], INT64_MIN, k, err, errlen)))) return -1;
        t->given = W5TREE_PARENT; t->kind = n.own[OWN_KIND]; t->key = n.own[OWN_KEY]; t->fields = n.f; t->nfields = n.nf; t->many = many; t->bfs = bfs; t->find = FIND(index[0]);
        in->tree = t; in->ends = n.ends;
        return 0;
    }
    NestIn n, e, b;
    W5GraphIn *g = (W5GraphIn *)kalloc(k, sizeof *g); memset(g, 0, sizeof *g);
    if (!sc->format || strcmp(sc->format, "+s") || sc->n_children != 2 || a->n_children != 2) return edit_fail(err, errlen, "a graph is a struct of nodes and edges");
    if (nest_struct(sc->children[0], a->children[0], a->children[0]->offset + from, rows, in->valid, MINE(KIND) | MINE(KEY) | MINE(NODE), &n, k, err, errlen)
        || nest_struct(sc->children[1], a->children[1], a->children[1]->offset + from, rows, in->valid, MINE(SOURCE) | MINE(TARGET) | MINE(DIRECTED) | MINE(MEMBERS) | MINE(KIND) | MINE(KEY), &e, k, err, errlen)
        || nest_kind(&n.own[OWN_KIND], k, err, errlen) || nest_kind(&e.own[OWN_KIND], k, err, errlen)) return -1;
    g->node_ends = n.ends; g->edge_ends = e.ends; g->form = form; g->node_find = FIND(index[1]); g->edge_find = FIND(index[2]);
    g->node_kind = n.own[OWN_KIND]; g->node_key = n.own[OWN_KEY]; g->node_fields = n.f; g->n_node_fields = n.nf;
    g->edge_kind = e.own[OWN_KIND]; g->edge_key = e.own[OWN_KEY]; g->edge_fields = e.f; g->n_edge_fields = e.nf;
    g->directed = directed ? W5G_DIRECTED : W5G_UNDIRECTED;
    if (e.own[OWN_DIRECTED]) {
        const W5In *w = e.own[OWN_DIRECTED];
        if (w->kind != W5I_NUMBERS || w->nk != 'b' || w->valid) return edit_fail(err, errlen, "'directed' is true or false for each edge");
        g->directed = W5G_MIXED; g->mixed = (const uint8_t *)w->values;
    }
    if (e.ms || hyper) {
        if (!e.ms) return edit_fail(err, errlen, "edges with any number of nodes have 'members'");
        if (nest_struct(e.ms, e.ma, e.mfrom, e.n, NULL, MINE(NODE) | MINE(SIDE), &b, k, err, errlen)) return -1;
        if (!b.own[OWN_NODE]) return edit_fail(err, errlen, "a member without 'node'");
        if (!(g->member = nest_i64(b.own[OWN_NODE], INT64_MIN, k, err, errlen))) return -1;
        g->given = W5G_MEMBERS; g->member_ends = b.ends; g->member_fields = b.f; g->n_member_fields = b.nf;
        const W5In *w = b.own[OWN_SIDE];
        if (w) {
            uint8_t *x = (uint8_t *)kalloc(k, b.n + 1); int any = 0;
            if (w->kind != W5I_TEXT) return edit_fail(err, errlen, "'side' is source, target or null");
            for (uint64_t r = 0; r < b.n; r++) {
                const uint64_t p = r ? w->ends[r - 1] : 0, l = w->ends[r] - p;
                x[r] = w->valid && !w->valid[r] ? W5G_NEITHER : l == 6 && !memcmp(w->bytes + p, "source", 6) ? W5G_LEAVES : l == 6 && !memcmp(w->bytes + p, "target", 6) ? W5G_ARRIVES : 99;
                if (x[r] == 99) return edit_fail(err, errlen, "'side' is source, target or null");
                any |= x[r] != W5G_NEITHER;
            }
            g->side = any ? x : NULL;
        }
        if (g->form == W5G_OUT || g->form == W5G_BOTH) g->form = W5G_AUTO;
    } else {
        if (!e.own[OWN_SOURCE] || !e.own[OWN_TARGET]) return edit_fail(err, errlen, "edges without 'source' and 'target'");
        if (!(g->source = nest_i64(e.own[OWN_SOURCE], INT64_MIN, k, err, errlen)) || !(g->target = nest_i64(e.own[OWN_TARGET], INT64_MIN, k, err, errlen))) return -1;
        g->given = W5G_PAIRS;
    }
    in->graph = g;
    rc = 0;
#undef FIND
    return rc;
}
#undef MINE

/* ---- structs, complex numbers and fractions
 *   struct    struct<fields ..>, its own name in the note: "vcol": {"type": "struct", "called": "Point"}
 *   complex   fixed_size_list<2> of re and im, ARROW:extension:name = vcol.complex; vectors, matrices and tensors: struct<re, im> of that name
 *   fraction  struct<neg: bool, num, den>, vcol.fraction */
static int struct_ext(const struct ArrowSchema *sc) {
    uint64_t n; const char *v = aw_meta(sc, AW_EXT, &n);
    return !v ? 0 : n == 12 && !memcmp(v, "vcol.complex", 12) ? W5I_COMPLEX : n == 13 && !memcmp(v, "vcol.fraction", 13) ? W5I_FRACTION : 0;
}
static int struct_fits_arrow(const W5In *c) {                        /* 1: Arrow has a form for everything in it */
    switch (c->kind) {
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: for (uint32_t k = 0; k < c->nfield; k++) if (!struct_fits_arrow(&c->field[k])) return 0; return 1;
    case W5I_BYTES: case W5I_ENUM: return 1;
    case W5I_URL: case W5I_EMAIL: case W5I_PHONE: return 1;
    default: return leaf_fits(c, c->kind != W5I_ARRAY || c->arr.shape ? 0 : 1);
    }
}
static int struct_plan(W5Many *s, uint32_t col, char *err, size_t errlen) {      /* 0; 1: as JSON; -1. Every batch is told the same */
    W5Keep keep = {0}; W5In c;
    int rc = native_in(s, col, NULL, 0, &c, &keep, err, errlen);
    if (!rc) rc = !struct_fits_arrow(&c);
    w5b_keep_free(&keep);
    return rc;
}
static int struct_node(const W5In *c, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, W5Keep *k, char *err, size_t errlen) {
    const uint64_t n = c->rows;
    uint64_t nulls = 0;
    if (c->kind == W5I_ENUM || c->kind == W5I_BYTES) {
        W5Val v; memset(&v, 0, sizeof v);
        v.rows = n;
        if (c->valid) { v.valid = (uint8_t *)edit_xmalloc(n + 1); memcpy(v.valid, c->valid, n); }
        if (c->kind == W5I_ENUM) {
            v.kind = W5V_LABELS; v.dtype = W5T_ENUM; v.lbytes = c->lbytes; v.lends = c->lends; v.nlevels = c->nlevels; v.states = c->states; v.numbers = c->numbers;
            v.data = (uint8_t *)edit_xmalloc(n * 4 + 4); if (n) memcpy(v.data, c->codes, n * 4);
        } else {
            const uint64_t all = c->nw ? n * (uint64_t)c->nw : n ? c->ends[n - 1] : 0;
            if (c->nw) {
                char f[32];
                uint8_t *d = (uint8_t *)edit_xmalloc(all + 8);
                snprintf(f, sizeof f, "w:%d", c->nw);
                if (all) memcpy(d, c->values, all);
                uint8_t *bm = v.valid ? aw_bits(v.valid, n, 0, &nulls) : NULL;
                aw_node(sc, ar, f, nm, nl, n, nulls, 2, bm, d, NULL, 0);
                free(v.valid);
                return 0;
            }
            v.kind = W5V_BYTES; v.dtype = W5T_BYTES;
            v.ends = (uint64_t *)edit_xmalloc(n * 8 + 8); v.bytes = (uint8_t *)edit_xmalloc(all + 1);
            if (n) memcpy(v.ends, c->ends, n * 8);
            if (all) memcpy(v.bytes, c->bytes, all);
        }
        const int rc = aw_column(&v, nm, nl, sc, ar, err, errlen);
        w5v_free(&v);
        return rc;
    }
    if (c->kind != W5I_STRUCT && c->kind != W5I_COMPLEX && c->kind != W5I_FRACTION) {
        char *z = (char *)kalloc(k, nl + 1);
        W5In t = *c;
        if (nl) memcpy(z, nm, nl);
        z[nl] = 0;
        if (t.kind == W5I_URL || t.kind == W5I_EMAIL || t.kind == W5I_PHONE) t.kind = W5I_TEXT;
        return nest_leaf(&t, t.kind != W5I_ARRAY ? 0 : t.arr.shape ? 2 : 1, &t, n, z, NULL, sc, ar, k, err, errlen);
    }
    uint8_t *bm = c->valid ? aw_bits(c->valid, n, 0, &nulls) : NULL;
    if (c->kind == W5I_COMPLEX && c->field[0].kind == W5I_NUMBERS) {
        const uint64_t w = (uint64_t)c->field[0].nw;
        uint8_t *d = (uint8_t *)edit_xmalloc(2 * n * w + 8);
        for (uint64_t r = 0; r < n; r++) for (uint64_t q = 0; q < 2; q++) memcpy(d + (2 * r + q) * w, (const uint8_t *)c->field[q].values + r * w, w);
        aw_node(sc, ar, "+w:2", nm, nl, n, nulls, 1, bm, NULL, NULL, 1);
        aw_node(sc->children[0], ar->children[0], aw_number(c->field[0].nk, (int)w), (const uint8_t *)"item", 4, 2 * n, 0, 2, NULL, d, NULL, 0);
        aw_meta_add(sc, AW_EXT, "vcol.complex", 12); aw_meta_add(sc, AW_SET, "", 0);
        return 0;
    }
    aw_node(sc, ar, "+s", nm, nl, n, nulls, 1, bm, NULL, NULL, c->nfield);
    static const char *const part[] = {"re", "im", "neg", "num", "den"};
    for (uint32_t q = 0; q < c->nfield; q++) {
        const char *own = c->kind == W5I_COMPLEX ? part[q] : c->kind == W5I_FRACTION ? part[2 + q] : NULL;
        if (struct_node(&c->field[q], own ? (const uint8_t *)own : c->field[q].name, own ? strlen(own) : c->field[q].name_len, sc->children[q], ar->children[q], k, err, errlen)) return -1;
    }
    if (c->kind != W5I_STRUCT) { aw_meta_add(sc, AW_EXT, c->kind == W5I_COMPLEX ? "vcol.complex" : "vcol.fraction", c->kind == W5I_COMPLEX ? 12 : 13); aw_meta_add(sc, AW_SET, "", 0); }
    else if (c->sname_len) {
        WJBuf t = {0};
        wjb_put(&t, "{\"type\": \"struct\", \"called\": ", 29); wj_quote(c->sname, c->sname_len, 0, &t); wjb_put(&t, "}", 1);
        aw_meta_add(sc, "vcol", t.p, t.n);
        free(t.p);
    }
    return 0;
}
/* rows of a column with structs. The caller releases sc and ar, also after an error */
static int struct_out(W5Many *s, uint32_t col, const uint64_t *rows, uint64_t start, uint64_t n, const uint8_t *nm, uint64_t nl, struct ArrowSchema *sc, struct ArrowArray *ar, char *err, size_t errlen) {
    W5Keep keep = {0}; W5In c;
    uint64_t *own = NULL;
    if (!rows) { own = (uint64_t *)edit_xmalloc(n * 8 + 8); for (uint64_t r = 0; r < n; r++) own[r] = start + r; rows = own; }
    const int rc = native_in(s, col, rows, n, &c, &keep, err, errlen) || enum_whole(s, col, NULL, 0, &c, &keep, err, errlen) || struct_node(&c, nm, nl, sc, ar, &keep, err, errlen) ? -1 : 0;
    free(own); w5b_keep_free(&keep);
    return rc;
}
static int struct_arrow_in(const struct ArrowSchema *sc, const struct ArrowArray *a, int64_t from, uint64_t rows, W5In *in, W5Keep *k, char *err, size_t errlen) {
    const char *what = sc->name ? sc->name : "";
    const int ext = struct_ext(sc), list = sc->format[1] == 'w';
    in->kind = ext ? ext : W5I_STRUCT;
    if (sc->n_children != a->n_children || sc->n_children < 1 || sc->n_children > 65535) return edit_fail(err, errlen, "column '%s': a struct needs fields", what);
    if (list) {                                                       /* re and im beside each other */
        W5In t;
        if (ext != W5I_COMPLEX || strcmp(sc->format, "+w:2") || sc->n_children != 1) return edit_fail(err, errlen, "column '%s': this is no list of re and im", what);
        if (arrow_col(sc->children[0], a->children[0], a->children[0]->offset + 2 * from, 2 * rows, &t, k, err, errlen)) return -1;
        if (t.kind != W5I_NUMBERS || t.nk == 'b') return edit_fail(err, errlen, "column '%s': a complex value has two numbers", what);
        W5In *f = (W5In *)kalloc(k, 2 * sizeof *f);
        uint8_t *v = t.valid || in->valid ? (uint8_t *)kalloc(k, rows + 1) : NULL;
        for (uint64_t q = 0; q < 2; q++) {
            const uint64_t w = (uint64_t)t.nw;
            uint8_t *d = (uint8_t *)kalloc(k, rows * w + 8);
            for (uint64_t r = 0; r < rows; r++) memcpy(d + r * w, (const uint8_t *)t.values + (2 * r + q) * w, w);
            f[q] = (W5In){.kind = W5I_NUMBERS, .nk = t.nk, .nw = t.nw, .rows = rows, .values = d, .name = (const uint8_t *)(q ? "im" : "re"), .name_len = 2};
        }
        for (uint64_t r = 0; v && r < rows; r++) v[r] = (!in->valid || in->valid[r]) && (!t.valid || (t.valid[2 * r] && t.valid[2 * r + 1]));
        in->valid = v; in->field = f; in->nfield = 2;
        return 0;
    }
    const uint32_t n = (uint32_t)sc->n_children;
    W5In *f = (W5In *)kalloc(k, n * sizeof *f);
    for (uint32_t q = 0; q < n; q++) {
        if (arrow_col(sc->children[q], a->children[q], a->children[q]->offset + from, rows, &f[q], k, err, errlen)) return -1;
        if (!nest_ext(sc->children[q]) && !struct_ext(sc->children[q])) nest_note(sc->children[q], &f[q], k);
    }
    in->field = f; in->nfield = n;
    if ((ext == W5I_COMPLEX && n != 2) || (ext == W5I_FRACTION && n != 3)) return edit_fail(err, errlen, "column '%s': its parts are not those of its type", what);
    if (ext) {                                                        /* a part without a value: the whole has none */
        uint8_t *v = NULL;
        for (uint32_t q = 0; q < n; q++) for (uint64_t r = 0; f[q].valid && r < rows; r++) if (!f[q].valid[r] && (!in->valid || in->valid[r])) { if (!v) { v = (uint8_t *)kalloc(k, rows + 1); if (in->valid) memcpy(v, in->valid, rows); else memset(v, 1, rows); } v[r] = 0; }
        if (v) in->valid = v;
        for (uint32_t q = 0; q < n; q++) if (f[q].kind != W5I_ARRAY) f[q].valid = NULL;
        return 0;
    }
    uint64_t l; const char *t = aw_meta(sc, "vcol", &l);
    WJDoc d; wj_init(&d);
    const int64_t m = t ? wj_parse(&d, (const uint8_t *)t, l) : -1, nm = m >= 0 && d.node[m].t == WJ_OBJ ? meta_get(&d, m, "called") : -1;
    if (nm >= 0 && d.node[nm].t == WJ_STR) { in->sname_len = (uint32_t)d.node[nm].v.s.b; in->sname = (const uint8_t *)kdup(k, d.text + d.node[nm].v.s.a, in->sname_len); }
    wj_free(&d);
    return 0;
}
