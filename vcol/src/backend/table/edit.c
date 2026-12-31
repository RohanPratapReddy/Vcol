/* table/edit.c: changes to a table: append, update, delete, columns, compact. Part of vcol.c, which includes it. */

/* Changing files: see w5edit.h. */

enum { edit_VALUES, edit_VALID, edit_ENDS, edit_UNITS, edit_INDEX, edit_UNIQUE, edit_PATH = 6 };
const V5Col *w5r_cols(const W5R *r, uint32_t *n);
void w5r_kids(const W5R *r, uint32_t i, const uint32_t **k, uint32_t *n);
uint32_t w5r_named(const W5R *r, uint32_t k);
const uint8_t *w5r_label(const W5R *r, uint32_t i, uint32_t *n);
const uint8_t *w5r_tail(const W5R *r, uint32_t i, uint32_t *n);

static inline int edit_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
static inline void *edit_xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *edit_xrealloc(void *q, size_t n) { void *p = realloc(q, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *edit_xcalloc(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *edit_kept(W5Keep *k, void *p) {
    if (k->n == k->cap) { k->cap = k->cap * 2 + 16; k->p = (void **)realloc(k->p, k->cap * sizeof *k->p); if (!k->p) abort(); }
    k->p[k->n++] = p;
    return p;
}
static inline void *kalloc(W5Keep *k, size_t n) { return edit_kept(k, edit_xmalloc(n)); }
static inline void *kdup(W5Keep *k, const void *p, size_t n) { void *q = kalloc(k, n + 1); if (n) memcpy(q, p, n); return q; }

/* ---------------------------------------------------------------- values -> the input of write */

static inline int64_t meta_str(const WJDoc *d, int64_t o, const char *key) {
    if (o < 0) return -1;
    uint64_t *k, *v;
    uint32_t m = wj_items(d, (uint64_t)o, &k, &v);
    int64_t got = -1;
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == strlen(key) && !memcmp(d->text + d->node[k[j]].v.s.a, key, strlen(key))) got = (int64_t)v[j];
    free(k); free(v);
    return got;
}
static inline int arr_of(const W5Val *v, W5Arr *a, W5Keep *k) {
    memset(a, 0, sizeof *a);
    a->code = (int)v->dtype; a->ek = v->k; a->ew = v->w; a->ndim = v->ndim;
    uint64_t items = 0;
    for (uint64_t r = 0; r < v->rows; r++) {
        if (!v->fixed && v->valid && !v->valid[r]) continue;
        const uint32_t *s = v->fixed ? v->shape : v->shapes + r * v->ndim;
        uint64_t m = 1;
        for (uint32_t j = 0; j < v->ndim; j++) m *= s[j];
        items += m;
    }
    a->data = kdup(k, v->data, items * (uint64_t)v->w);
    if (v->fixed) a->shape = (const uint32_t *)kdup(k, v->shape, v->ndim * 4);
    else a->shapes = (const uint32_t *)kdup(k, v->shapes, v->rows * v->ndim * 4);
    return 0;
}
/* table/nested.c */
static int nested_type(uint32_t d);
static int nested_kind(int k);
static int native_rows(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen);
static int native_in(W5Many *s, uint32_t c, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen);
static int nested_fits(W5Many *s, uint32_t k, W5R *x, uint32_t c, char *err, size_t errlen);
static int enum_whole(W5Many *s, uint32_t c, const uint8_t *path, uint32_t pl, W5In *o, W5Keep *k, char *err, size_t errlen);      /* table/structs.c */
static int val_in(W5R *r0, uint32_t lc, const W5Val *vp, W5In *o, W5Keep *keep, char *err, size_t errlen);
static int yaml_in(W5Many *s, uint32_t k, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *keep, char *err, size_t errlen);
int w5_column_in(W5Many *s, uint32_t k, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (k >= s->ncols) return edit_fail(err, errlen, "no such column");
    if (nested_type(w5set_col_dtype(s, k))) return native_in(s, k, NULL, s->rows, o, keep, err, errlen) || enum_whole(s, k, NULL, 0, o, keep, err, errlen) ? -1 : 0;
    uint32_t lc;
    W5R *r0 = w5set_home(s, k, &lc);
    W5Val v;
    if (w5set_values(s, k, 0, s->rows, &v, err, errlen)) return -1;
    int rc = val_in(r0, lc, &v, o, keep, err, errlen);
    w5v_free(&v);
    if (!rc) rc = enum_whole(s, k, NULL, 0, o, keep, err, errlen);
    return rc ? rc : yaml_in(s, k, NULL, s->rows, o, keep, err, errlen);
}
/* what the values do not say. YAML kept word for word (vcol.rawyaml): the documents as they were written, in place of their JSON text; trees, graphs and state machines: the arrays
 * they are made of. rows: NULL: 0 .. n */
static int yaml_in(W5Many *s, uint32_t k, const uint64_t *rows, uint64_t n, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    if (nested_type(w5set_col_dtype(s, k))) {
        const W5In was = *o;
        const int bad = native_in(s, k, rows, n, o, keep, err, errlen);
        o->text = was.text; o->text_ends = was.text_ends;
        return bad;
    }
    if (w5set_col_dtype(s, k) != 0xEB || !n) return 0;
    RawYaml *c = NULL; uint32_t nc = 0;                              /* the sidecars seen so far */
    box_Buf b = {0};
    uint64_t *ends = (uint64_t *)kalloc(keep, n * 8 + 8);
    int any = 0, rc = 0;
    for (uint64_t q = 0; q < n && !rc; q++) {
        W5R *r; uint32_t lc, x; uint64_t at;
        if ((rc = ov_one(s, k, rows ? rows[q] : q, &r, &lc, &at, err, errlen))) break;
        for (x = 0; x < nc && (c[x].r != r || c[x].col != lc); x++) {}
        if (x == nc) { c = (RawYaml *)realloc(c, (nc + 1) * sizeof *c); if (!c) abort(); if ((rc = raw_yaml_open(r, lc, &c[nc], err, errlen)) < 0) { memset(&c[nc], 0, sizeof *c); nc++; break; } rc = 0; nc++; }
        const uint8_t *p; uint64_t len;
        if (c[x].raw && raw_yaml_row(&c[x], at, &p, &len)) any = 1;
        else { uint64_t a = q ? o->ends[q - 1] : 0; p = o->bytes + a; len = o->ends[q] - a; }
        box_put(&b, p, len);
        ends[q] = b.n;
    }
    for (uint32_t x = 0; x < nc; x++) free(c[x].keep);
    free(c);
    if (rc || !any) { free(b.p); return rc ? -1 : 0; }
    o->bytes = (const uint8_t *)edit_kept(keep, b.p ? b.p : edit_xmalloc(1)); o->ends = ends; o->lossless_yaml = 1;
    return 0;
}
/* values read from column lc of a segment -> the input of write, with the settings the column has there */
static int val_in_at(W5R *r0, uint32_t i, const W5Val *vp, W5In *o, W5Keep *keep, char *err, size_t errlen);
static int val_in(W5R *r0, uint32_t lc, const W5Val *vp, W5In *o, W5Keep *keep, char *err, size_t errlen) { return val_in_at(r0, w5r_named(r0, lc), vp, o, keep, err, errlen); }
/* the same for any stored column. Trees, graphs and state machines get only their kind here: see yaml_in */
static int val_in_at(W5R *r0, uint32_t i, const W5Val *vp, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    uint32_t nl, ncols;
    const V5Col *me = &w5r_cols(r0, &ncols)[i];
    const uint8_t *nm = me->name;
    nl = me->name_len;
    o->name = (const uint8_t *)kdup(keep, nm, nl); o->name_len = nl;
    W5Val v = *vp;
    uint64_t rows = v.rows;
    o->rows = rows;
    uint32_t d = me->dtype, tl;
    const uint8_t *tail = w5r_tail(r0, i, &tl);
    WJDoc dd; wj_init(&dd);
    int64_t m = tl ? wj_parse(&dd, tail, tl) : -1;
    if (v.valid) o->valid = (const uint8_t *)kdup(keep, v.valid, rows);
    int rc = 0;
    switch (v.kind) {
    case W5V_NUMBERS: o->kind = W5I_NUMBERS; o->nk = d == 0x30 ? 'b' : v.k; o->nw = v.w; o->values = kdup(keep, v.data, rows * (uint64_t)v.w); break;
    case W5V_DATETIME: o->kind = W5I_DATETIME; o->unit = v.unit; o->values = kdup(keep, v.data, rows * 8); o->valid = NULL; break;
    case W5V_DECIMAL: o->kind = W5I_DECIMAL; o->places = v.places; o->values = kdup(keep, v.data, rows * 8); break;
    case W5V_CHAR: o->kind = W5I_CHAR; o->codes = (const uint32_t *)kdup(keep, v.data, rows * 4); break;
    case W5V_LABELS: {
        o->kind = d == W5T_ENUM ? W5I_ENUM : W5I_LABELS; o->ordered = d == 0xE9;
        if (d == W5T_ENUM) { if (v.states) o->states = (const uint8_t *)kdup(keep, v.states, v.nlevels); if (v.numbers) o->numbers = (const int64_t *)kdup(keep, v.numbers, v.nlevels * 8ull); o->old_names = 1; }
        o->codes = (const uint32_t *)kdup(keep, v.data, rows * 4);
        o->nlevels = v.nlevels;
        uint64_t total = v.nlevels ? v.lends[v.nlevels - 1] : 0;
        o->lbytes = (const uint8_t *)kdup(keep, v.lbytes, total);
        o->lends = (const uint64_t *)kdup(keep, v.lends, v.nlevels * 8);
        break;
    }
    case W5V_BYTES: {
        uint64_t total = rows ? v.ends[rows - 1] : 0;
        o->bytes = (const uint8_t *)kdup(keep, v.bytes, total);
        o->ends = (const uint64_t *)kdup(keep, v.ends, rows * 8);
        if (d == W5T_BYTE) {                                          /* a row that is not there has none */
            const uint64_t w = me->width;
            uint8_t *x = (uint8_t *)kalloc(keep, rows * w + 1);
            for (uint64_t q = 0; q < rows; q++) { const uint64_t a = q ? v.ends[q - 1] : 0; if (v.ends[q] - a == w) memcpy(x + q * w, v.bytes + a, w); else memset(x + q * w, 0, w); }
            o->kind = W5I_BYTES; o->nw = (int)w; o->values = x; o->bytes = NULL; o->ends = NULL;
        } else if (d == W5T_BYTES) o->kind = W5I_BYTES;
        else if (d == 0x90) o->kind = W5I_TEXT;
        else if (d == 0xEC) o->kind = W5I_TABLE;
        else if (d >= W5T_TREE && d <= W5T_CODE) { o->kind = d == W5T_TREE ? W5I_TREE : d == W5T_GRAPH ? W5I_GRAPH : d == W5T_MACHINE ? W5I_MACHINE : W5I_CODE; o->text = o->bytes; o->text_ends = o->ends; o->bytes = NULL; o->ends = NULL; }
        else if ((d >= 0xE1 && d <= 0xE6) || d == W5T_VCOL) { o->kind = W5I_FILES; o->arr.code = (int)d; }
        else {
            o->kind = W5I_DOCS; o->yaml = d == 0xEB;
            int64_t mo = meta_str(&dd, m, "mode"), ky = meta_str(&dd, m, "key"), ty = meta_str(&dd, m, "types");
            o->mode = mo >= 0 && dd.node[mo].v.s.b == 8 && !memcmp(dd.text + dd.node[mo].v.s.a, "shredded", 8) ? 1 : mo >= 0 && dd.node[mo].v.s.b == 6 && !memcmp(dd.text + dd.node[mo].v.s.a, "hashed", 6) ? 2 : 0;
            if (ky >= 0 && dd.node[ky].t == WJ_STR) { o->key = (const uint8_t *)kdup(keep, dd.text + dd.node[ky].v.s.a, dd.node[ky].v.s.b); o->key_len = (uint32_t)dd.node[ky].v.s.b; }
            if (ty >= 0 && dd.node[ty].t == WJ_OBJ && dd.node[ty].n) { WJBuf t = {0}; wj_dump(&dd, (uint64_t)ty, 0, &t); o->types = (const uint8_t *)edit_kept(keep, t.p); o->types_len = t.n; }
        }
        break;
    }
    case W5V_ARRAY: o->kind = W5I_ARRAY; arr_of(&v, &o->arr, keep); break;
    case W5V_CLIPS: {
        o->kind = W5I_CLIPS;
        arr_of(v.video, &o->arr, keep); arr_of(v.audio, &o->audio, keep);
        int64_t f = meta_str(&dd, m, "fps"), sr = meta_str(&dd, m, "sample_rate");
        if (f >= 0 && (dd.node[f].t == WJ_INT || dd.node[f].t == WJ_FLOAT)) { o->has_fps = 1; o->fps = dd.node[f].t == WJ_INT ? (double)dd.node[f].v.i : dd.node[f].v.f; }
        if (sr >= 0 && (dd.node[sr].t == WJ_INT || dd.node[sr].t == WJ_FLOAT)) { o->has_rate = 1; o->sample_rate = dd.node[sr].t == WJ_INT ? (double)dd.node[sr].v.i : dd.node[sr].v.f; }
        break;
    }
    default: rc = edit_fail(err, errlen, "a column of this type cannot be written again");
    }
    wj_free(&dd);
    return rc;
}

/* ---------------------------------------------------------------- rows of several inputs one after the other */

typedef struct { const W5In *c; uint64_t a, b; } edit_Piece;
typedef struct { uint8_t *p; uint64_t n, cap; } edit_Buf;
static inline void edit_put(edit_Buf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 64; b->p = (uint8_t *)realloc(b->p, b->cap); if (!b->p) abort(); }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
/* where row r of an array input starts in its data, in elements */
static inline uint64_t *arr_starts(const W5Arr *a, uint64_t rows, const uint8_t *valid) {
    uint64_t *s = (uint64_t *)edit_xmalloc((rows + 1) * 8), at = 0, one = 1;
    if (!a->shapes) for (uint32_t j = 0; j < a->ndim; j++) one *= a->shape[j];
    for (uint64_t r = 0; r < rows; r++) {
        s[r] = at;
        if (!a->shapes) at += one;
        else if (!valid || valid[r]) { uint64_t m = 1; for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[r * a->ndim + j]; at += m; }
    }
    s[rows] = at;
    return s;
}
static inline int join_arr(const edit_Piece *p, uint32_t n, int audio, W5Arr *o, const uint8_t *valid_out, W5Keep *k, char *err, size_t errlen) {
    (void)valid_out;
    const W5Arr *f = audio ? &p[0].c->audio : &p[0].c->arr;
    *o = *f;
    int same = 1;
    for (uint32_t q = 0; q < n; q++) {
        const W5Arr *a = audio ? &p[q].c->audio : &p[q].c->arr;
        if (a->ek != f->ek || a->ew != f->ew || a->ndim != f->ndim || a->code != f->code) return edit_fail(err, errlen, "the new values must have the type of the column");
        if (a->shapes || !f->shape || memcmp(a->shape, f->shape, f->ndim * 4)) same = 0;
    }
    edit_Buf d = {0}, sh = {0};
    uint64_t *st = NULL;
    for (uint32_t q = 0; q < n; q++) {
        const W5Arr *a = audio ? &p[q].c->audio : &p[q].c->arr;
        const uint8_t *valid = p[q].c->valid;
        if (!q || p[q].c != p[q - 1].c) { free(st); st = arr_starts(a, p[q].c->rows, valid); }
        for (uint64_t r = p[q].a; r < p[q].b; r++) {
            int null = valid && !valid[r];
            if (same || !null) edit_put(&d, (const uint8_t *)a->data + st[r] * (uint64_t)a->ew, (st[r + 1] - st[r]) * (uint64_t)a->ew);
            if (!same) {
                if (null) { uint32_t z[8] = {0}; edit_put(&sh, z, a->ndim * 4); }
                else edit_put(&sh, a->shapes ? a->shapes + r * a->ndim : a->shape, a->ndim * 4);
            }
        }
    }
    free(st);
    o->data = edit_kept(k, d.p ? d.p : edit_xmalloc(1));
    if (same) { o->shapes = NULL; }
    else { o->shape = NULL; o->shapes = (const uint32_t *)edit_kept(k, sh.p ? sh.p : edit_xmalloc(1)); }
    return 0;
}
static int join_nested(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen);
static int enum_join(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen);      /* table/structs.c */
static inline int join_in(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const W5In *f = p[0].c;
    if (nested_kind(f->kind)) return join_nested(p, n, o, k, err, errlen);
    *o = *f;
    uint64_t rows = 0;
    int any_valid = 0;
    for (uint32_t q = 0; q < n; q++) {
        const W5In *c = p[q].c;
        if (c->kind != f->kind || (f->kind == W5I_NUMBERS && (c->nk != f->nk || c->nw != f->nw)) || (f->kind == W5I_BYTES && c->nw != f->nw) || (f->kind == W5I_DECIMAL && c->places != f->places) || (f->kind == W5I_DATETIME && c->unit != f->unit))
            return edit_fail(err, errlen, "column '%.*s': the new values must have the type of the column", (int)f->name_len, f->name);
        rows += p[q].b - p[q].a;
        any_valid |= c->valid != NULL;
    }
    o->rows = rows;
    o->valid = NULL;
    if (any_valid) {
        uint8_t *v = (uint8_t *)kalloc(k, rows + 1);
        uint64_t at = 0;
        for (uint32_t q = 0; q < n; q++) { uint64_t m = p[q].b - p[q].a; if (p[q].c->valid) memcpy(v + at, p[q].c->valid + p[q].a, m); else memset(v + at, 1, m); at += m; }
        o->valid = v;
    }
    edit_Buf d = {0}, e = {0};
    if (f->kind == W5I_ENUM) return enum_join(p, n, o, k, err, errlen);
    switch (f->kind == W5I_BYTES ? (f->nw ? W5I_NUMBERS : W5I_TEXT) : f->kind) {
    case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: {
        int w = f->kind == W5I_NUMBERS || f->kind == W5I_BYTES ? f->nw : 8;
        for (uint32_t q = 0; q < n; q++) edit_put(&d, (const uint8_t *)p[q].c->values + p[q].a * (uint64_t)w, (p[q].b - p[q].a) * (uint64_t)w);
        o->values = edit_kept(k, d.p ? d.p : edit_xmalloc(1));
        return 0;
    }
    case W5I_CHAR:
        for (uint32_t q = 0; q < n; q++) edit_put(&d, p[q].c->codes + p[q].a, (p[q].b - p[q].a) * 4);
        o->codes = (const uint32_t *)edit_kept(k, d.p ? d.p : edit_xmalloc(1));
        return 0;
    case W5I_LABELS: {                                               /* the levels of all, in order of first appearance */
        edit_Buf lb = {0}, le = {0};
        uint32_t nl = 0;
        for (uint32_t q = 0; q < n; q++) {
            const W5In *c = p[q].c;
            uint32_t *map = (uint32_t *)edit_xmalloc((size_t)c->nlevels * 4 + 4);
            for (uint32_t j = 0; j < c->nlevels; j++) {
                uint64_t a = j ? c->lends[j - 1] : 0, len = c->lends[j] - a;
                uint32_t z;
                for (z = 0; z < nl; z++) { uint64_t b = z ? ((uint64_t *)le.p)[z - 1] : 0; if (((uint64_t *)le.p)[z] - b == len && !memcmp(lb.p + b, c->lbytes + a, len)) break; }
                if (z == nl) { edit_put(&lb, c->lbytes + a, len); uint64_t x = lb.n; edit_put(&le, &x, 8); nl++; }
                map[j] = z;
            }
            for (uint64_t r = p[q].a; r < p[q].b; r++) { uint32_t v = (c->valid && !c->valid[r]) || c->codes[r] >= c->nlevels ? 0 : map[c->codes[r]]; edit_put(&d, &v, 4); }
            free(map);
        }
        o->codes = (const uint32_t *)edit_kept(k, d.p ? d.p : edit_xmalloc(1));
        o->lbytes = (const uint8_t *)edit_kept(k, lb.p ? lb.p : edit_xmalloc(1)); o->lends = (const uint64_t *)edit_kept(k, le.p ? le.p : edit_xmalloc(1)); o->nlevels = nl;
        return 0;
    }
    case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: case W5I_DOCS: case W5I_TABLE: case W5I_FILES: {
        uint64_t base = 0;
        for (uint32_t q = 0; q < n; q++) {
            const W5In *c = p[q].c;
            uint64_t a = p[q].a ? c->ends[p[q].a - 1] : 0, b = p[q].b ? c->ends[p[q].b - 1] : 0;
            edit_put(&d, c->bytes + a, b - a);
            for (uint64_t r = p[q].a; r < p[q].b; r++) { uint64_t x = c->ends[r] - a + base; edit_put(&e, &x, 8); }
            base += b - a;
        }
        o->bytes = (const uint8_t *)edit_kept(k, d.p ? d.p : edit_xmalloc(1)); o->ends = (const uint64_t *)edit_kept(k, e.p ? e.p : edit_xmalloc(1));
        return 0;
    }
    case W5I_ARRAY: return join_arr(p, n, 0, &o->arr, o->valid, k, err, errlen);
    case W5I_CLIPS: return join_arr(p, n, 0, &o->arr, o->valid, k, err, errlen) || join_arr(p, n, 1, &o->audio, o->valid, k, err, errlen) ? -1 : 0;
    }
    return edit_fail(err, errlen, "unknown column kind");
}

/* ---------------------------------------------------------------- what a file keeps when it is written again */

typedef struct {
    W5Keep keep;
    W5Ext *ext; uint32_t next;
    W5Event *ev; uint32_t nev;
    uint64_t *order;
    const uint8_t *cluster; uint32_t cluster_len;
    const char **hash_dir; uint32_t nhash_dir;
    int words, collection, lepton;
} Kept;
static inline void kept_free(Kept *k) { w5b_keep_free(&k->keep); free(k->ext); free(k->ev); free(k->order); free(k->hash_dir); }

typedef struct { const uint8_t *name; uint32_t nl, dtype; edit_Buf paths; uint32_t np; } Schema;      /* paths: u32 length + bytes, sorted on use */
static inline int has_path(const Schema *s, const uint8_t *p, uint32_t n) {
    uint64_t at = 0;
    for (uint32_t k = 0; k < s->np; k++) { uint32_t l; memcpy(&l, s->paths.p + at, 4); if (l == n && !memcmp(s->paths.p + at + 4, p, n)) return 1; at += 4 + l; }
    return 0;
}
static inline void add_path(Schema *s, const uint8_t *p, uint32_t n) { if (has_path(s, p, n)) return; edit_put(&s->paths, &n, 4); edit_put(&s->paths, p, n); s->np++; }
typedef struct { const uint8_t *p; uint32_t n; } Str;
static inline int cmp_str(const void *a, const void *b) { const Str *x = a, *y = b; int c = memcmp(x->p, y->p, x->n < y->n ? x->n : y->n); return c ? c : (x->n > y->n) - (x->n < y->n); }
/* the table says already that this field was added: the pieces of a table that was written again have it from some row on, and that is no new change */
static int event_there(const Kept *k, const uint8_t *col, uint32_t cl, const uint8_t *path, uint32_t pl) {
    for (uint32_t q = 0; q < k->nev; q++) { const W5Event *e = &k->ev[q]; if (e->kind == W5E_PATH_ADDED && e->name_len == cl + 1 + pl && !memcmp(e->name, col, cl) && !e->name[cl] && !memcmp(e->name + cl + 1, path, pl)) return 1; }
    return 0;
}
static inline void event(Kept *k, uint32_t no, uint8_t kind, uint32_t was, uint32_t now, uint64_t rows, const uint8_t *col, uint32_t cl, const uint8_t *path, uint32_t pl) {
    k->ev = (W5Event *)realloc(k->ev, (k->nev + 1) * sizeof *k->ev);
    if (!k->ev) abort();
    uint8_t *nm = (uint8_t *)kalloc(&k->keep, cl + 1 + pl + 1);
    memcpy(nm, col, cl);
    uint32_t n = cl;
    if (path) { nm[n++] = 0; memcpy(nm + n, path, pl); n += pl; }
    k->ev[k->nev++] = (W5Event){no, kind, was, now, rows, nm, n};
}
/* events of a segment's own history (part 5), numbered after `last` */
static inline uint32_t own_events(Kept *k, W5R *r, uint32_t last) {
    uint64_t len;
    const uint8_t *b = v5_extra(w5r_core(r), 5, &len);
    if (!b) return last;
    uint32_t n, e;
    memcpy(&n, b + 4, 4); memcpy(&e, b + 8, 4);
    uint64_t heap = 16 + 16ull * n + 32ull * e;
    uint32_t out = last;
    for (uint32_t q = 0; q < e; q++) {
        const uint8_t *x = b + 16 + 16ull * n + 32ull * q;
        uint32_t no, was, now, off, ln; uint64_t rows;
        if (w5r_table(r) && event_table(x) != w5r_table(r)->id) continue;
        memcpy(&no, x, 4); memcpy(&was, x + 8, 4); memcpy(&now, x + 12, 4); memcpy(&rows, x + 16, 8); memcpy(&off, x + 24, 4); memcpy(&ln, x + 28, 4);
        uint8_t *nm = (uint8_t *)kdup(&k->keep, b + heap + off, ln);
        k->ev = (W5Event *)realloc(k->ev, (k->nev + 1) * sizeof *k->ev);
        if (!k->ev) abort();
        k->ev[k->nev++] = (W5Event){no + last, x[4], was, now, rows, nm, ln};
        out = no + last;
    }
    return out;
}
static inline int edit_gather(W5Many *s, Kept *k, char *err, size_t errlen) {
    memset(k, 0, sizeof *k);
    uint32_t nf = w5set_nfiles(s);
    W5R *r0 = w5set_file(s, 0, NULL);
    /* extensions: of all segments, a later one wins */
    for (uint32_t gr = 0; gr < s->ngroups; gr++) for (uint32_t f = 0; f < s->gn[gr]; f++) {
        W5R *r = w5set_at(s, gr, f, err, errlen);
        if (!r) return -1;
        for (uint32_t q = 0; q < w5r_next(r); q++) {
            W5Ext x;
            int64_t col;
            w5r_ext(r, q, &x.name, &x.name_len, &col, &x.critical, &x.follows, &x.data, &x.len);
            if ((x.name_len == 11 || x.name_len == 15) && !memcmp(x.name, "vcol.rowids.raw", x.name_len)) continue;       /* the fold makes a new one */
            if (x.name_len == 11 && !memcmp(x.name, "vcol.hashes", 11)) continue;       /* and the writer this one, when it is asked for */
            if (x.name_len == 12 && !memcmp(x.name, "vcol.rawyaml", 12)) continue;      /* made again from the documents */
            if (x.name_len == 11 && !memcmp(x.name, "vcol.lepton", 11)) { k->lepton = 1; continue; }     /* the writer packs again */
            if (x.name_len == 9 && !memcmp(x.name, "vcol.jpeg", 9)) continue;            /* values that were read are plain files */
            if (x.follows && (s->ov || nf > 1) && !(x.name_len == 12 && !memcmp(x.name, "vcol.hashdir", 12))) continue;   /* true only while the values stay */
            if (col >= 0) {                                          /* the column's number in the table, by its name: columns may have gone */
                uint32_t loc = W5_NONE;
                for (uint32_t c = 0; c < w5r_ncols(r); c++) if (w5r_named(r, c) == (uint32_t)col) loc = c;
                if (loc == W5_NONE) { if (x.follows) continue; }
                else { uint32_t cnl; const uint8_t *cnm = w5r_name(r, loc, &cnl); col = w5set_find_name(s, cnm, cnl); if (col < 0) continue; }
            }
            if (x.name_len == 12 && !memcmp(x.name, "vcol.hashdir", 12)) {
                if (col >= 0) {
                    uint32_t cnl;
                    const uint8_t *cnm = w5set_col_name(s, (uint32_t)col, &cnl);
                    int dup = 0;
                    for (uint32_t z = 0; z < k->nhash_dir; z++) if (strlen(k->hash_dir[z]) == cnl && !memcmp(k->hash_dir[z], cnm, cnl)) { dup = 1; break; }
                    if (!dup) {
                        char *nmc = (char *)kalloc(&k->keep, cnl + 1);
                        memcpy(nmc, cnm, cnl); nmc[cnl] = 0;
                        k->hash_dir = (const char **)realloc(k->hash_dir, (k->nhash_dir + 1) * sizeof *k->hash_dir);
                        if (!k->hash_dir) abort();
                        k->hash_dir[k->nhash_dir++] = nmc;
                    }
                }
                continue;   /* follows = 1: drop stale bytes; with_kept rebuilds fresh hash directories */
            }
            x.column = (int32_t)col;
            uint32_t j;
            for (j = 0; j < k->next; j++) if (k->ext[j].column == x.column && k->ext[j].name_len == x.name_len && !memcmp(k->ext[j].name, x.name, x.name_len)) break;
            if (j == k->next) { k->ext = (W5Ext *)realloc(k->ext, (k->next + 1) * sizeof *k->ext); if (!k->ext) abort(); k->next++; }
            k->ext[j] = x;
            k->ext[j].name = (const uint8_t *)kdup(&k->keep, x.name, x.name_len);
            k->ext[j].data = (const uint8_t *)kdup(&k->keep, x.data, x.len);
        }
        uint64_t in[8];
        v5_info(w5r_core(r), in);
        for (uint32_t m = 0; m < in[4]; m++) k->words |= v5_model_kind(w5r_core(r), m) == V5M_WORDS;
        k->collection |= w5r_mode(r) >= 2;
    }
    int64_t cl = w5r_cluster(r0);
    if (cl >= 0) { const uint8_t *cn = w5r_name(r0, (uint32_t)cl, &k->cluster_len); k->cluster = (const uint8_t *)kdup(&k->keep, cn, k->cluster_len); if (w5set_find_name(s, cn, k->cluster_len) < 0) { cl = -1; k->cluster = NULL; } }   /* a dropped column sorts nothing */
    if (nf == 1) {
        if (cl >= 0 && !(k->order = w5r_original_rows(r0, err, errlen))) return -1;
        own_events(k, r0, 0);
        return 0;
    }
    /* the changes in every segment, and what a segment brought that the ones before it did not have */
    uint32_t nc = w5r_ncols(r0), last = 0;
    Schema *seen = (Schema *)edit_xcalloc(nc * sizeof *seen);
    int *have = (int *)edit_xcalloc(nc * sizeof(int));
    uint64_t rows = 0;
    for (uint32_t f = 0; f < nf; f++) {
        W5R *r = w5set_file(s, f, NULL);
        uint32_t ncol;
        const V5Col *cs = w5r_cols(r, &ncol);
        uint32_t made = 0;
        for (uint32_t c = 0; c < nc; c++) {
            uint32_t i = w5r_named(r, c), d = cs[i].dtype, nl;
            const uint8_t *nm = w5r_name(r, c, &nl);
            const uint32_t *kids; uint32_t nk;
            w5r_kids(r, i, &kids, &nk);
            Schema now = {nm, nl, d, {0}, 0};
            for (uint32_t q = 0; q < nk; q++) if (cs[kids[q]].role == edit_PATH) { uint32_t ll; const uint8_t *l = w5r_label(r, kids[q], &ll); if (ll) add_path(&now, l + 1, ll - 1); }
            if (have[c]) {
                if (seen[c].dtype != d) { event(k, last + 1, W5E_TYPE, seen[c].dtype, d, rows, nm, nl, NULL, 0); made = 1; }
                Str *add = (Str *)edit_xmalloc((now.np + 1) * sizeof *add);
                uint32_t na = 0;
                uint64_t at = 0;
                for (uint32_t q = 0; q < now.np; q++) { uint32_t l; memcpy(&l, now.paths.p + at, 4); if (!has_path(&seen[c], now.paths.p + at + 4, l)) add[na++] = (Str){now.paths.p + at + 4, l}; at += 4 + l; }
                qsort(add, na, sizeof *add, cmp_str);
                for (uint32_t q = 0; q < na; q++) { if (event_there(k, nm, nl, add[q].p, add[q].n)) continue; event(k, last + 1, W5E_PATH_ADDED, d, d, rows, nm, nl, add[q].p, add[q].n); made = 1; }
                free(add);
            }
            /* merged: the new type, the paths of both */
            uint64_t at = 0;
            for (uint32_t q = 0; q < now.np; q++) { uint32_t l; memcpy(&l, now.paths.p + at, 4); add_path(&seen[c], now.paths.p + at + 4, l); at += 4 + l; }
            seen[c].dtype = d; have[c] = 1;
            free(now.paths.p);
        }
        if (made) last = k->ev[k->nev - 1].number;
        last = own_events(k, r, last);
        rows += w5r_rows(r);
    }
    for (uint32_t c = 0; c < nc; c++) free(seen[c].paths.p);
    free(seen); free(have);
    return 0;
}
static inline void with_kept(W5Write *w, const W5Write *given, const Kept *k, uint32_t ncols, W5R *r0) {
    *w = *given;
    if (!w->cluster_by && k->cluster) { w->cluster_by = k->cluster; w->cluster_len = k->cluster_len; w->order = k->order; }
    if (w->vocabulary < 0 && k->words) w->vocabulary = 1;
    w->collection |= k->collection;
    if (k->lepton && !w->safe) w->lepton = 1;
    if (!w->events) { w->events = k->ev; w->nevents = k->nev; }
    if (!w->ext) {
        w->ext = k->ext; w->next = k->next;
        for (uint32_t q = 0; q < k->next; q++) if (k->ext[q].column >= (int32_t)ncols) { w->ext = NULL; w->next = 0; }
    }
    if (!w->nhash_dir && k->nhash_dir) { w->hash_dir = k->hash_dir; w->nhash_dir = k->nhash_dir; }
    (void)r0;
}

/* ---------------------------------------------------------------- the four changes */

static inline int all_specs(W5Many *s, W5In **out, uint32_t *n, W5Keep *keep, char *err, size_t errlen) {
    *n = w5set_ncols(s);
    *out = (W5In *)edit_xcalloc((*n + 1) * sizeof **out);
    for (uint32_t c = 0; c < *n; c++) if (w5_column_in(s, c, &(*out)[c], keep, err, errlen)) { free(*out); *out = NULL; return -1; }
    return 0;
}
/* the same; near: where it is likely to be */
static inline int is_named(const W5In *in, uint32_t n, const uint8_t *name, uint32_t nl);
static inline int is_named_by(const W5In *in, uint32_t n, uint32_t near, const uint8_t *name, uint32_t nl) { return near < n && in[near].name_len == nl && !memcmp(in[near].name, name, nl) ? (int)near : is_named(in, n, name, nl); }
static inline int is_named(const W5In *in, uint32_t n, const uint8_t *name, uint32_t nl) { for (uint32_t k = 0; k < n; k++) if (in[k].name_len == nl && !memcmp(in[k].name, name, nl)) return (int)k; return -1; }

/* the unit of a stored datetime column, -1 for any other column (a datetime and an int64 share their dtype) */
static inline int w5set_dt_unit(W5Many *s, uint32_t col) {
    if (col >= s->ncols) { const SubCol *u = sub_of(s, &col); return u ? u->unit : -1; }
    if (w5set_col_dtype(s, col) != 0x43) return -1;
    if (!s->rows) { uint32_t lc; W5R *r = w5set_home(s, col, &lc); return r ? dt_unit(r, w5r_named(r, lc)) : -1; }      /* a table of a file with several can be empty */
    W5Val v; memset(&v, 0, sizeof v);
    char e[64];
    if (w5set_values(s, col, 0, 1, &v, e, sizeof e)) return -1;
    int u = v.kind == W5V_DATETIME ? v.unit : -1;
    w5v_free(&v);
    return u;
}
/* the columns of in that do not keep the datetime unit (or the int64-ness) of the stored column of their name: -1 none */
static inline int64_t w5set_dt_mismatch(W5Many *s, const W5In *in, uint32_t n) {
    for (uint32_t c = 0; c < n; c++) {
        int64_t k = w5set_find_col(s, in[c].name, in[c].name_len);
        if (k < 0 || w5set_col_dtype(s, (uint32_t)k) != 0x43) continue;
        int su = w5set_dt_unit(s, (uint32_t)k), iu = in[c].kind == W5I_DATETIME ? (int)in[c].unit : -1;
        if (su != iu) return c;
    }
    return -1;
}
/* ---------------------------------------------------------------- changes (SPEC section 15.4)
 * Every change is appended: small images that say what is deleted, updated or dropped, and data segments with new rows or columns, under one trailer, so it
 * happens at once or not at all. A fold (w5_compact, purge now, or too many changes waiting) writes the table again without them; else utils/cleanup does it, when the file was left
 * alone for a while or the program ends. Old values of changes made
 * with versioned = 1 go into history images, all others are gone from the file. */

#define CHANGES_MAX 64                                               /* change segments waiting before a change folds them in */
static __thread int segs_join;                                       /* the same for the file in which a transaction reads its own changes */
#define SEGS_FREE 64                                                 /* a table of a database with more segments than this, and more than one for 4 KiB, is written again as one: every reader opens all of them */
#define SEGS_LOG 256                                                 /* a table whose changes go into the write-ahead log: joining its segments empties the log, so not at every eighth. Every checkpoint joins them, too (vt_tidy) */
#define CHANGES_FREE (1ull << 20)                                    /* below this many bytes their size does not matter; above, a fifth of the file */

typedef struct { const uint64_t *pos; uint64_t n; const W5In *set; uint32_t nset; } SetPart;      /* new values of these columns in these rows */
typedef struct Change_ {
    const char *what;
    const SetPart *set; uint32_t nset;                                                 /* new values of cells, each cell once */
    const uint64_t *del; uint64_t ndel;                                                /* rows that go */
    const char *const *drop; uint32_t ndrop;                                           /* columns that go */
    const uint64_t *ins_pos, *ins_ids; uint64_t nins; const W5In *ins; uint32_t nins_cols;   /* rows put in at these places */
    const W5In *rows; uint32_t nrows_cols;                                             /* rows at the end */
    const W5In *cols; uint32_t ncols;                                                  /* new columns */
    int swaps;                                                                         /* 1: the rows in del go only because new ones with their keys come: an update */
} Change;

typedef struct { char **p; uint32_t n; uint32_t *flags, *groups; uint64_t *first, *rows; int lent; } Files;      /* lent: the files stay when this list goes */

static inline void files_free(Files *f) { for (uint32_t k = 0; k < f->n; k++) { if (!f->lent) v9_unlink(f->p[k]); free(f->p[k]); } free(f->p); free(f->flags); free(f->groups); free(f->first); free(f->rows); memset(f, 0, sizeof *f); }
static inline char *files_new(Files *f, const char *path, const char *kind, uint32_t flags, uint32_t group, uint64_t first, uint64_t rows) {
    char *t = tmp_name(path, kind);
    if (!t) return NULL;
    uint32_t n = f->n + 1;
    f->p = (char **)realloc(f->p, n * sizeof *f->p); f->flags = (uint32_t *)realloc(f->flags, n * 4); f->groups = (uint32_t *)realloc(f->groups, n * 4);
    f->first = (uint64_t *)realloc(f->first, n * 8); f->rows = (uint64_t *)realloc(f->rows, n * 8);
    if (!f->p || !f->flags || !f->groups || !f->first || !f->rows) abort();
    f->p[f->n] = t; f->flags[f->n] = flags; f->groups[f->n] = group; f->first[f->n] = first; f->rows[f->n] = rows; f->n = n;
    return t;
}
/* THE IMAGES OF A CHANGE OF A TABLE, MADE BEFORE THE WRITERS' LOCK. With enc_ahead commit_go ends when they are made and puts them into enc_made; nothing is locked and nothing is written into the
 * file. The same change made again under the lock finds them there: new rows if their columns still are those of the table, everything else only if the table is in the same state (gen) */
typedef struct EncMade {
    struct EncMade *next; char *path;
    Files f;
    uint64_t gen, was, rows;                                         /* the state it was made from, its stored rows, and how many come */
    int adds, first, partly, stays;                                  /* adds: only new rows. first: those of an empty table. stays: whoever takes it leaves the files */
} EncMade;
static __thread int enc_ahead;
static __thread EncMade *enc_made;
static __thread int enc_checked;                                     /* 1: the rules were tested with these values when enc_made was made, and they are still the same */
static __thread int enc_ghost;                                       /* 1: the values of the new rows are only in enc_made; 2: and they could not be taken from there */
static void enc_free(EncMade *m) { while (m) { EncMade *n = m->next; m->f.lent = 0; files_free(&m->f); free(m->path); free(m); m = n; } }
static void enc_keep(const char *path, Files *f, uint64_t gen, uint64_t was, uint64_t rows, int adds, int first, int partly) {
    EncMade *m = (EncMade *)edit_xcalloc(sizeof *m), **to = &enc_made;
    m->path = (char *)edit_xmalloc(strlen(path) + 1); strcpy(m->path, path);
    m->f = *f; memset(f, 0, sizeof *f);
    m->gen = gen; m->was = was; m->rows = rows; m->adds = adds; m->first = first; m->partly = partly;
    while (*to) to = &(*to)->next;                                   /* in the order in which they are asked for */
    *to = m;
}
static int enc_take(const char *path, uint64_t gen, uint64_t rows, int adds, int first, Files *f, uint64_t *was, int *partly) {
    if (enc_ahead) return 0;
    for (EncMade **at = &enc_made; *at; at = &(*at)->next) {
        EncMade *m = *at;
        if (m->first != first || m->adds != adds || m->rows != rows || strcmp(m->path, path) || (!adds && m->gen != gen)) continue;
        *was = m->was; *partly = m->partly;
        if (!m->stays) { *f = m->f; *at = m->next; free(m->path); free(m); return 1; }
        memset(f, 0, sizeof *f);
        const uint32_t n = f->n = m->f.n;
        f->p = (char **)edit_xcalloc((n + 1) * sizeof *f->p); f->flags = (uint32_t *)edit_xcalloc((n + 1) * 4ull); f->groups = (uint32_t *)edit_xcalloc((n + 1) * 4ull);
        f->first = (uint64_t *)edit_xcalloc((n + 1) * 8ull); f->rows = (uint64_t *)edit_xcalloc((n + 1) * 8ull); f->lent = 1;
        for (uint32_t k = 0; k < n; k++) { f->p[k] = (char *)edit_xmalloc(strlen(m->f.p[k]) + 1); strcpy(f->p[k], m->f.p[k]); f->flags[k] = m->f.flags[k]; f->groups[k] = m->f.groups[k]; f->first[k] = m->f.first[k]; f->rows[k] = m->f.rows[k]; }
        return 1;
    }
    return 0;
}
static int parts_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint64_t *ids, uint64_t next, uint64_t first, const VHead *head, uint64_t unit, Files *f, char *err, size_t errlen);      /* table/parts.c */
static int parts_new(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint64_t *ids, uint64_t next, const VHead *head, char *err, size_t errlen);
static uint64_t parts_may(const W5In *in, uint32_t n, const W5Write *w, uint64_t unit);
static uint64_t parts_blobs(W5Many *s);
static uint64_t parts_unit(const W5Write *w);
static int parts_fold(const char *path, W5Many **sp, const W5Write *given, uint32_t first, int tail, const WJBuf *scopes, const VHead *head, uint8_t pct, char *err, size_t errlen);
static inline void js(WJBuf *b, const char *t) { wjb_put(b, t, strlen(t)); }
static inline void js_num(WJBuf *b, const char *key, uint64_t v) { char t[64]; snprintf(t, sizeof t, ",\"%s\":%llu", key, (unsigned long long)v); js(b, t); }
static inline void js_str(WJBuf *b, const char *key, const void *p, uint64_t n) { js(b, ",\""); js(b, key); js(b, "\":"); wj_quote((const uint8_t *)p, n, 0, b); }
typedef struct { WJBuf b; uint32_t n; } Names;                       /* a list of names as JSON */
static inline void names_add(Names *l, const uint8_t *p, uint64_t n) { js(&l->b, l->n++ ? "," : "["); wj_quote(p, n, 0, &l->b); }
static inline void js_names(WJBuf *b, const char *key, Names *l) { if (l->n) { js(b, ",\""); js(b, key); js(b, "\":"); wjb_put(b, l->b.p, l->b.n); js(b, "]"); } free(l->b.p); memset(l, 0, sizeof *l); }

static inline W5In in_u64(const char *name, const uint64_t *v, uint64_t n) { W5In c; memset(&c, 0, sizeof c); c.kind = W5I_NUMBERS; c.name = (const uint8_t *)name; c.name_len = (uint32_t)strlen(name); c.rows = n; c.nk = 'u'; c.nw = 8; c.values = v; return c; }
/* an image: ordinary columns and the record that says what they mean */
static uint64_t old_blocks(const W5In *c, uint32_t n);
static int put_image(Files *f, const char *path, uint32_t flags, const W5In *cols, uint32_t n, const WJBuf *meta, const W5Write *w, char *err, size_t errlen) {
    uint64_t zero = 0;
    W5In one = in_u64("vcol.c.row", &zero, 1);
    if (!n) { cols = &one; n = 1; }                                  /* a file has at least one column and row */
    char *t = files_new(f, path, flags == 2 ? "history" : "change", flags, 0, 0, cols[0].rows);
    if (!t) return edit_fail(err, errlen, "no random bytes");
    W5Write ww; w5_write_defaults(&ww);
    ww.level = w->level; ww.optimize = w->optimize; ww.threads = w->threads; ww.vocabulary = 0; ww.read_speed = w->read_speed; ww.qat = w->qat; ww.safe = w->safe; ww.hashes = w->hashes;
    W5Ext x = {(const uint8_t *)"vcol.change", 11, -1, 0, 0, meta->p, meta->n};
    ww.ext = &x; ww.next = 1; if (flags == 2) ww.chunk_bytes = old_blocks(cols, n);
    W5In *c = (W5In *)edit_xmalloc(n * sizeof *c);
    memcpy(c, cols, n * sizeof *c);
    for (uint32_t k = 0; k < n; k++) if (c[k].kind == W5I_DOCS && c[k].mode) { c[k].mode = 0; c[k].key = NULL; c[k].key_len = 0; c[k].types = NULL; c[k].types_len = 0; }
    int rc = write_in(t, c, n, &ww, err, errlen);
    free(c);
    return rc;
}

/* ---- one change */

static void meta_open(WJBuf *b, const char *kind, const char *what, uint64_t ver, const W5Write *w) {
    js(b, "{\"kind\":\""); js(b, kind); js(b, "\"");
    js_str(b, "what", what, strlen(what));
    js_num(b, "time", (uint64_t)wall_ms());
    if (!ver) return;
    js_num(b, "version", ver);
    if (w->keep_days) js_num(b, "until", (uint64_t)wall_ms() + (uint64_t)w->keep_days * 86400000u);
    if (w->version_label) js_str(b, "label", w->version_label, strlen(w->version_label));
    if (w->scope_name && !w->scope) js_str(b, "scope", w->scope_name, strlen(w->scope_name));
}
typedef struct { W5In *c; uint32_t n; W5Keep keep; } InList;
static inline W5In *in_add(InList *l) { l->c = (W5In *)realloc(l->c, (l->n + 1) * sizeof *l->c); if (!l->c) abort(); memset(&l->c[l->n], 0, sizeof *l->c); return &l->c[l->n++]; }
static inline void in_free(InList *l) { free(l->c); w5b_keep_free(&l->keep); memset(l, 0, sizeof *l); }
static void in_mask(InList *l, const uint8_t *nm, uint32_t nl, const uint8_t *mask, uint64_t n) {
    char *t = (char *)kalloc(&l->keep, nl + 10);
    memcpy(t, "vcol.set.", 9); memcpy(t + 9, nm, nl);
    W5In *c = in_add(l);
    c->kind = W5I_NUMBERS; c->name = (const uint8_t *)t; c->name_len = nl + 9; c->rows = n; c->nk = 'b'; c->nw = 1; c->values = kdup(&l->keep, mask, n);
}
/* what a version keeps of column nm in these rows: adds the mask to the image or the name to the lost ones. ver 0: nothing to say */
static int say_kept(W5Many *s, uint64_t ver, const W5Scope *sc, const uint8_t *nm, uint32_t nl, const uint64_t *pos, uint64_t n, const W5In *new, InList *l, Names *lost, int *partly, char *err, size_t errlen) {
    if (!ver) { *partly = 1; return 0; }
    uint8_t *mask; int none;
    if (scope_mask(s, sc, nm, nl, pos, n, new, &mask, &none, err, errlen)) return -1;
    if (none) { names_add(lost, nm, nl); *partly = 1; }
    if (mask) { in_mask(l, nm, nl, mask, n); *partly = 1; free(mask); }
    return 0;
}
/* the values of column c of an image must read like those of column k of the table */
static int same_type(W5Many *s, uint32_t k, W5R *x, uint32_t c, char *err, size_t errlen) {
    uint32_t lc, nl;
    W5R *h = w5set_home(s, k, &lc);
    const uint8_t *nm = w5r_name(h, lc, &nl);
    W5Val a, b;
    uint32_t da = w5r_dtype(h, lc), db = w5r_dtype(x, c);
    int same = da == db || (da >= 0x70 && da <= 0x72 && db >= 0x70 && db <= 0x72);
    if (same) {
        if (w5r_values(h, lc, 0, 1, &a, err, errlen)) return -1;
        if (w5r_values(x, c, 0, 1, &b, err, errlen)) { w5v_free(&a); return -1; }
        same = a.kind == b.kind && a.w == b.w && a.k == b.k && a.ndim == b.ndim && a.unit == b.unit && a.places == b.places;
        if (same && a.kind == W5V_CLIPS) same = a.video->w == b.video->w && a.video->k == b.video->k && a.video->ndim == b.video->ndim && a.audio->w == b.audio->w && a.audio->k == b.audio->k && a.audio->ndim == b.audio->ndim;
        w5v_free(&a); w5v_free(&b);
    }
    return same ? nested_fits(s, k, x, c, err, errlen) : edit_fail(err, errlen, "column '%.*s': the new values must have the type of the column", (int)nl, nm);
}
static int check_image(W5Many *s, const char *file, char *err, size_t errlen) {
    W5R *x = w5r_open(file, 0, 0, 2, err, errlen);
    if (!x) return -1;
    int rc = 0;
    for (uint32_t c = 0; c < w5r_ncols(x) && !rc; c++) {
        uint32_t nl; const uint8_t *nm = w5r_name(x, c, &nl);
        if ((nl > 7 && !memcmp(nm, "vcol.c.", 7)) || (nl > 9 && !memcmp(nm, "vcol.set.", 9))) continue;
        int64_t k = w5set_find_name(s, nm, nl);
        rc = k < 0 ? edit_fail(err, errlen, "no column '%.*s'", (int)nl, nm) : same_type(s, (uint32_t)k, x, c, err, errlen);
    }
    w5r_close(x);
    return rc;
}
static int own_name(const W5In *c, uint32_t n, char *err, size_t errlen) {
    for (uint32_t k = 0; k < n; k++) if ((c[k].name_len >= 7 && !memcmp(c[k].name, "vcol.c.", 7)) || (c[k].name_len >= 9 && (!memcmp(c[k].name, "vcol.set.", 9) || !memcmp(c[k].name, "vcol.old.", 9) || !memcmp(c[k].name, "vcol.add.", 9)))) return edit_fail(err, errlen, "a column named '%.*s' cannot be changed", (int)c[k].name_len, c[k].name);
    return 0;
}
/* `n` copies of the first stored row of a column: rows of a dropped column, which nobody sees */
static int filler(W5Many *s, uint32_t g, uint32_t lc, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    W5R *r = s->gf[g][0];
    W5Val v, w;
    if (nested_type(w5r_dtype(r, lc))) {
        W5In one;
        uint64_t *z = (uint64_t *)edit_xcalloc(n * 8 + 8);
        const int bad = native_rows(r, w5r_named(r, lc), 0, 1, &one, k, err, errlen) || in_pick(&one, z, n, o, k, err, errlen);
        free(z);
        return bad ? -1 : 0;
    }
    if (w5r_values(r, lc, 0, 1, &v, err, errlen)) return -1;
    VPick *p = (VPick *)edit_xmalloc(n * sizeof *p + 1);
    for (uint64_t q = 0; q < n; q++) p[q] = (VPick){0, 0, 1};
    int rc = vgather(&v, 1, p, n, &w, err, errlen);
    free(p);
    if (!rc) { rc = val_in(r, lc, &w, o, k, err, errlen); w5v_free(&w); }
    w5v_free(&v);
    return rc;
}
static int fold(const char *path, W5Many **sp, const W5Write *given, uint64_t forget, uint32_t deep, char *err, size_t errlen);
static int lists_of(const char *path) { char *f = vt_is(path) ? vt_file(path) : NULL; const int yes = f && !vr_is(f); free(f); return yes; }      /* a table of a plain file with several */
static int join_small(const char *path, const W5Trailer *t, const W5Write *w, uint8_t pct, int *did, char *err, size_t errlen);      /* table/join.c */
static uint64_t next_version(const W5Many *s) { uint64_t v = 0; if (s->ov) for (uint32_t k = 0; k < s->ov->nlog; k++) if (s->ov->log[k].ver > v) v = s->ov->log[k].ver; return v + 1; }

static int stamp_of_fd(int fd, uint8_t out[VCOL_STAMP_LEN]) {
    VHead k;
    const int is = hdr_head_fd(fd, &k);
    if (is <= 0 || !k.stamped) return is < 0 ? -1 : 0;
    memcpy(out, k.stamp, VCOL_STAMP_LEN);
    return k.flags & VCOL_F_PARTITION ? 1 : 2;
}
static int stamp_of(const char *path, uint8_t out[VCOL_STAMP_LEN]) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return -1;
    int rc = stamp_of_fd(fd, out), e = errno;
    v9_close_fd(fd); errno = e;
    return rc;
}
/* the settings for a file that takes the place of another: all its rows go. What may be done with it stays. -1: that is not allowed */
static int in_place_of(const char *path, W5Write *w, char *err, size_t errlen) {
    VHead k;
    if (may_go(path, VCOL_MAY_WRITE | VCOL_MAY_APPEND | VCOL_MAY_DELETE, err, errlen)) return -1;
    if (!w->permissions && hdr_head(path, &k) > 0) w->permissions = 256u + k.may + (k.state & VCOL_S_NO_INNER ? 512u : 0);
    return 0;
}
/* a file with one table can be cut (table/parts.c) */
static int write_whole(const char *path, const WrTabs *a, const W5Write *w, char *err, size_t errlen) {
    if (a->n != 1 || a->next || !parts_may(a->t[0].in, a->t[0].n, w, parts_unit(w))) return write_tabs(path, a, w, err, errlen);
    return parts_new(path, a->t[0].in, a->t[0].n, w, NULL, 0, NULL, err, errlen);
}
/* tmp will take the place of path: a file with one table, which gets a uid, or keeps the one that path has. A table inside of another file has none */
static int whole_new(const char *tmp, const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    const VHead *was = w5_head;
    VHead whole = hdr_whole, old;
    if (!vt_is(path) && hdr_head(path, &old) > 0 && old.ident) memcpy(whole.uid, old.uid, VCOL_UID_LEN);
    if (!was && !vt_is(path)) w5_head = &whole;
    const int rc = parts_new(tmp, in, n, w, NULL, 0, NULL, err, errlen);
    w5_head = was;
    return rc;
}
static int write_file(const char *path, const WrTabs *a, const W5Write *w, char *err, size_t errlen) {
    V9Stat st;
    if (vcol_name_free(path, err, errlen)) return -1;
    if (vr_is(path)) return edit_fail(err, errlen, "%s: this is a database file: name a table, or remove the file first", path);
    const VHead *const was = w5_head;
    VHead whole = hdr_whole, old;
    if (v9_stat(path, &st)) { if (!was) w5_head = &whole; const int bad = write_whole(path, a, w, err, errlen); w5_head = was; return bad; }
    W5Write own = *w;
    if (in_place_of(path, &own, err, errlen)) return -1;
    if (hdr_head(path, &old) > 0 && old.ident) memcpy(whole.uid, old.uid, VCOL_UID_LEN);      /* other rows, the same file: what belongs to it still does */
    char *tmp = tmp_name(path, "whole");
    W5Lock l;
    if (!tmp) return edit_fail(err, errlen, "no random bytes");
    if (!was) w5_head = &whole;
    int rc = write_whole(tmp, a, &own, err, errlen);
    w5_head = was;
    if (!rc && !(rc = lock_name(path, &l, err, errlen))) { if (may_go(path, VCOL_MAY_WRITE | VCOL_MAY_APPEND | VCOL_MAY_DELETE, err, errlen)) rc = -1; else if (v9_rename_replace(tmp, path)) rc = edit_fail(err, errlen, "%s: %s", path, strerror(errno)); else { char no[300]; vck_done(path, no, sizeof no); } w5box_unlock(&l); }      /* the checkpoint spoke of the file before */
    if (rc) v9_unlink(tmp);
    free(tmp);
    return rc;
}
static int w5_write_go(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (vt_is(path)) return vt_write(path, in, n, w, err, errlen);
    const W5TableIn t = {NULL, in, n, w, 0};
    const WrTabs a = {&t, 1, 0};
    return write_file(path, &a, w, err, errlen);
}
int w5_write_tables(const char *path, const W5TableIn *tables, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_WRITE, VCOL_SUB_WRITER, err, errlen);
    W5Write all;
    if (w) all = *w; else w5_write_defaults(&all);
    W5TableIn *t = (W5TableIn *)edit_xmalloc((n + 1ull) * sizeof *t);
    uint64_t rows = 0;
    for (uint32_t k = 0; k < n; k++) { t[k] = tables[k]; t[k].id = k; rows += t[k].n ? t[k].in[0].rows : 0; }
    const WrTabs a = {t, n, n};
    int rc = !n ? edit_fail(err, errlen, "no table to write") : vt_is(path) ? edit_fail(err, errlen, "a path of a file is needed, not a table inside one") : write_file(path, &a, &all, err, errlen);
    free(t);
    VLOG_DONE(c_, rc, path, rows);
    return rc;
}
int w5_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_WRITE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_write_go(path, in, n, w, err, errlen);
    VLOG_DONE(c_, rc_, path, in && n ? in[0].rows : 0);
    return rc_;
}
/* the caller's settings and "vcol.part" behind his records; free() *hold */
static W5Write with_part(const W5Write *w, const uint8_t *part, uint64_t len, W5Ext **hold) {
    W5Write o = *w;
    *hold = NULL;
    if (!part || !len) return o;
    W5Ext *x = (W5Ext *)edit_xmalloc(((size_t)w->next + 1) * sizeof *x);
    if (w->next) memcpy(x, w->ext, (size_t)w->next * sizeof *x);
    x[w->next] = (W5Ext){(const uint8_t *)"vcol.part", 9, -1, 0, 0, part, len};
    o.ext = *hold = x; o.next = w->next + 1;
    return o;
}
int w5_write_tables_stamped(const char *path, const W5TableIn *tables, uint32_t n, const W5Write *w, const W5Stamp *stamp, char *err, size_t errlen) {
    if (!path || !w || !stamp || !tables) return edit_fail(err, errlen, "invalid argument");
    if (!hdr_id_ok(stamp->id, VCOL_KIND_IMAGE)) return edit_fail(err, errlen, "%s: a damaged partition id, or not that of a plain file", path);
    VHead s = {.flags = VCOL_F_PARTITION, .may = VCOL_MAY_ALL, .stamped = 1};
    memcpy(s.stamp, stamp->salt, VCOL_SALT_LEN); memcpy(s.stamp + VCOL_SALT_LEN, stamp->id, VCOL_PART_ID_LEN);
    if (w->permissions) { s.may = (uint8_t)w->permissions; if (w->permissions & 512) s.state = VCOL_S_NO_INNER; }
    const VHead *was = w5_head;
    w5_head = &s;
    const int rc = w5_write_tables(path, tables, n, w, err, errlen);
    w5_head = was;
    return rc;
}
int w5_write_stamped(const char *path, const W5In *in, uint32_t n, const W5Write *w, const W5Stamp *stamp, char *err, size_t errlen) {
    if (!path || !w || !stamp) return edit_fail(err, errlen, "invalid argument");
    if (vt_is(path)) return edit_fail(err, errlen, "a table in a database file is no partition file of its own");
    if (!hdr_id_ok(stamp->id, VCOL_KIND_IMAGE)) return edit_fail(err, errlen, "%s: a damaged partition id, or not that of a plain file", path);
    VHead s = {.flags = VCOL_F_PARTITION, .may = VCOL_MAY_ALL, .stamped = 1};
    memcpy(s.stamp, stamp->salt, VCOL_SALT_LEN); memcpy(s.stamp + VCOL_SALT_LEN, stamp->id, VCOL_PART_ID_LEN);
    W5Write own = *w;
    V9Stat st;
    if (!v9_stat(path, &st) && in_place_of(path, &own, err, errlen)) return -1;
    if (own.permissions) { s.may = (uint8_t)own.permissions; if (own.permissions & 512) s.state = VCOL_S_NO_INNER; }
    W5Ext *hold;
    const W5Write o = with_part(&own, stamp->part, stamp->part_len, &hold);
    const VHead *was = w5_head;
    w5_head = &s;
    int rc = w5_write(path, in, n, &o, err, errlen);
    w5_head = was;
    free(hold);
    return rc;
}
int w5_fec_add(const char *path, uint8_t p, char *err, size_t errlen) { W5Lock l; if (vt_is(path) || vr_is(path)) return edit_fail(err, errlen, "a database file cannot have error correction yet"); seal_pass++; const int no = lock_wait(path, &l, err, errlen); seal_pass--; if (no) return -1; if (seal_hides(path) == 3) { w5box_unlock(&l); return edit_fail(err, errlen, "a database file cannot have error correction yet"); } int rc = mark_begin_as(path, VCK_PROTECT) < 0 ? edit_fail(err, errlen, "%s: %s", path, strerror(errno)) : fec_add_held(path, p, err, errlen); mark_end(); w5box_unlock(&l); return rc; }
int w5_fec_repair(const char *path, int fix, uint32_t *n, char *err, size_t errlen) { if (fix != 1) return fec_repair_held(path, fix, n, err, errlen); W5Lock l; if (lock_as_is(path, &l, err, errlen)) return -1; int rc = fec_mend(path, n, err, errlen); w5box_unlock(&l); return rc; }
int w5box_repair(const char *path, int fix, const char *backup, char *status, size_t slen, uint64_t *cut, char *err, size_t errlen) { W5Lock l; if (fix && ((backup && vcol_name_free(backup, err, errlen)) || name_change(path, err, errlen))) return -1; if (vr_is(path)) return vr_repair(path, fix, backup, status, slen, cut, err, errlen); if (lock_as_is(path, &l, err, errlen)) return -1; int rc = repair_held(path, fix, backup, status, slen, cut, err, errlen); w5box_unlock(&l); return rc; }
/* makes a change to the table *sp shows; the caller holds the lock. *sp is closed */
/* late: the caller has no lock yet; it is taken here once everything is encoded. A file that moved meanwhile is fine for rows at the end as long as its columns are
   the same; otherwise 2 is returned, nothing is done and the caller starts again with the lock */
static int same_columns(const W5Many *a, const W5Many *b) {
    if (a->ngroups != b->ngroups || a->ncols != b->ncols) return 0;
    for (uint32_t g = 0; g < a->ngroups; g++) {
        uint32_t n = w5r_ncols(a->gf[g][0]);
        if (n != w5r_ncols(b->gf[g][0])) return 0;
        for (uint32_t c = 0; c < n; c++) { uint32_t x, y; const uint8_t *p = w5r_name(a->gf[g][0], c, &x), *q = w5r_name(b->gf[g][0], c, &y); if (x != y || memcmp(p, q, x) || w5r_dtype(a->gf[g][0], c) != w5r_dtype(b->gf[g][0], c)) return 0; }
    }
    for (uint32_t c = 0; c < a->ncols; c++) if (a->col_group[c] != b->col_group[c] || a->col_local[c] != b->col_local[c]) return 0;
    return 1;
}
static int ov_left(const W5Many *s) {                                /* 1: a version is there that is not over */
    const uint64_t ended = ov_ended(s);
    for (uint32_t k = 0; s && s->ov && k < s->ov->nlog; k++) if (s->ov->log[k].ver && s->ov->log[k].ver >= ended) return 1;
    return 0;
}
static int ov_waits(const W5Many *s) {
    int yes = 0;
    for (uint32_t k = 0; s && s->ov && k < s->ov->nlog && !yes; k++) { const OvLog *g = &s->ov->log[k]; yes = !g->ver && !g->hist && g->xr != OV_BASE && (g->kind == OV_UPDATE || g->kind == OV_DELETE || g->kind == OV_DROP); }
    if (s && s->ov && !s->rows) return !ov_left(s);                  /* all rows were deleted and kept: everything stays until the last version is over */
    return yes || ov_ended(s);
}
static __thread int64_t ov_now;                                      /* 0: the clock. Else the time that counts here: during one clean-up nothing more may end */
static uint64_t ov_over(const W5Many *s, uint64_t from) {
    uint64_t f = from;
    const int64_t now = ov_now ? ov_now : wall_ms();
    for (uint32_t k = 0; s && s->ov && k < s->ov->nlog; k++) {       /* the oldest come first. Older ones are read through newer ones, so they can only go from that end */
        const OvLog *e = &s->ov->log[k];
        if (!e->ver || e->ver < from) continue;
        if (e->xr == OV_BASE ? e->ver + 1 != f : !e->until || e->until > now) { if (f > e->ver) f = e->ver; break; }      /* all pieces of a version have to be over */
        f = e->ver + 1;
    }
    return f;
}
static uint64_t ov_ended(const W5Many *s) { return ov_over(s, 0); }
static __thread int old_left;                                        /* a change of a database left old values in the file */
static __thread int old_many;                                        /* and so many that nobody waits for a quiet moment: they go beside the work (cln_apart) */
#define CHANGES_LARGE (64ull << 20)                                  /* a table of this size is not written again under the lock, .. */
#define CHANGES_WAIT 4                                               /* .. unless so many times more changes wait than in a small one: then the other way does not get through */
static int sf_is(W5Many *s);                                         /* safe/safe.c */
static int struct_lift(W5Many *s, const Change *c, Change *o, W5Keep *k, char *err, size_t errlen);      /* table/structs.c */
static int enums_new(W5Many *s, const W5In *in, uint32_t n, int grow, char *err, size_t errlen);
/* the bits that a change asks for */
static uint32_t change_needs(const Change *c, const W5Write *w) {
    return (c->nset || c->swaps ? VCOL_MAY_UPDATE : 0) | ((c->ndel && !c->swaps) || c->ndrop ? VCOL_MAY_DELETE : 0) | (c->nins || c->nrows_cols ? VCOL_MAY_APPEND : 0) |
           (c->ncols ? VCOL_MAY_CREATE : 0) | (w->versioned ? VCOL_MAY_VERSION | MAY_INNER : 0) | VCOL_MAY_WRITE;
}
/* CHANGES OF A PLAIN FILE, WITH THE LOCK ONLY FOR THE LAST STEP. Everything is read and encoded without it (free_go, below). If another writer was faster, commit_go says 2: then the rows that were
 * meant are looked for by their ids in the new state, and it is all done once more. The same rows changed by the other: a conflict, as in a database */
static __thread struct { int on, bad; W5Lock lock; W5Op *op; uint32_t n; uint64_t **rows; W5Many *last; int later; } plf;      /* on 1: no lock yet, 2: free_go has it. op, n: what is done; rows: their row numbers, ours. last: the state they are meant for, NULL: the first one */
static int free_moved(W5Many *a, W5Many *b, const char *path, char *err, size_t errlen);      /* db/ahead.c */
/* do the images at `from` and behind have the columns that the table has now? names: compared too (rows encoded here have them from the table) */
static int rows_fit(W5Many *s, const Files *f, uint32_t from, int names, char *err, size_t errlen) {
    for (uint32_t g = 0; g < s->ngroups; g++) {
        uint32_t at = from, gnc = w5r_ncols(s->gf[g][0]);
        while (at < f->n && f->groups[at] != g) at++;
        if (at == f->n) { if (names) return edit_fail(err, errlen, "a group of columns is missing"); continue; }      /* all pieces have the same columns */
        W5R *nw = w5r_open(f->p[at], 0, 0, 2, err, errlen);
        if (!nw) return -1;
        int same = w5r_ncols(nw) == gnc, fits = 1;
        for (uint32_t lc = 0; lc < gnc && same; lc++) {
            same = w5r_dtype(nw, lc) == w5r_dtype(s->gf[g][0], lc);
            if (names && same) { uint32_t a, b; const uint8_t *x = w5r_name(nw, lc, &a), *y = w5r_name(s->gf[g][0], lc, &b); same = a == b && !memcmp(x, y, a); }
        }
        for (uint32_t q = 0; q < s->ncols && same && fits; q++) if (s->col_group[q] == g) fits = !nested_fits(s, q, nw, s->col_local[q], err, errlen);
        w5r_close(nw);
        if (!fits) return -1;
        if (!same) return edit_fail(err, errlen, "appended columns must have the same names and types, in the same order");
    }
    return 0;
}
/* The last flush of a change is made when the lock is given back already, so that the next writer goes on beside it: what it adds is flushed after this one or together with it, and a power cut leaves
 * a finished state in either case. Whoever made the change is told only afterwards. Not where others take the file as it stands: a history, a sealed file */
int vhs_is(const char *path);
static int flush_after(const char *path) {
    char *u = lock_path(path, ".undo"); V9Stat st; const int is = !v9_stat(u, &st); free(u);
    return !is && !vhs_is(path);
}
static int flushed(const char *path, int fd, char *err, size_t errlen) {
    const int bad = v9_fsync(fd), e = errno;
    v9_close_fd(fd);
    return bad ? edit_fail(err, errlen, "%s: the flush failed, nobody can say if this change will survive a power cut: %s", path, strerror(e)) : 0;
}
static int commit_go(const char *path, W5Many **sp, const Change *c, const W5Write *w, W5Lock *late, uint64_t *gen, char *err, size_t errlen) {
    W5Many *s = *sp;
    int rc = -1, partly = 0, held = 0, waits = 0, left = 1, mark = 0, stay = 0, later = -1; const int scratch = w5_scratch;
    Files f = {0};
    InList l = {0};
    W5Keep keep = {0};
    W5State st = {0};
    Names lost = {0}, names = {0};
    WJBuf meta = {0};
    W5Scope hold; const W5Scope *sc = NULL;
    uint64_t ver = 0, was = s->rows;
    int table = vt_is(path), lists = 0;                              /* lists: a table of a plain file with several. Its values go as those of a plain file do: later, all at once */
    FecKept *had = NULL;
    const int asked = w->safe;
    W5Write own = *w;
    Change whole = {0};
    {
        const int lifted = struct_lift(s, c, &whole, &keep, err, errlen);      /* place.x = 1: a change of place */
        if (lifted < 0) goto out;
        if (lifted) c = &whole;
        for (uint32_t z = 0; z < c->nset; z++) if (enums_new(s, c->set[z].set, c->set[z].nset, w->new_names, err, errlen)) goto out;
        if (enums_new(s, c->rows, c->rows ? c->nrows_cols : 0, w->new_names, err, errlen) || enums_new(s, c->ins, c->nins ? c->nins_cols : 0, w->new_names, err, errlen)) goto out;
    }
    if (table) { if (vt_opts(path, &own, err, errlen) || vt_before(path, s, c, err, errlen)) goto out; w = &own; }
    if (w->safe && !sf_is(s)) {
        if (asked) { edit_fail(err, errlen, "%s: it was not written as a safe file, and one change does not make it one: write it again", path); goto out; }
        own.safe = own.hashes = 0;                                   /* the storage of a table says so: it takes effect with the next fold */
    }
    if (w->safe && (w->versioned || (w->keep_days && (c->nset || c->ndel || c->ndrop)))) { edit_fail(err, errlen, "a safe file holds no old values: no versions, and keep_days is 0"); goto out; }
    if (w->keep_days && !w->versioned && (c->nset || c->ndel || c->ndrop)) { own.versioned = 1; own.scope = NULL; own.scope_name = NULL; w = &own; }
    if (may_go(path, change_needs(c, w), err, errlen)) goto out;      /* the change as a whole, before its first byte */
    const int ended = s->rows ? ov_ended(s) != 0 : ov_waits(s);                              /* there is something to clean up, whatever this change does */
    uint8_t pct = w->fec_pct ? w->fec_pct : w5_fec_pct(path);
    W5Write fw = *w;
    fw.fec_pct = pct;                                                /* an append cuts the error correction off: the fold is told what there was */
    if (c->nrows_cols) { fw.ext = NULL; fw.next = 0; }               /* records given with new rows stand in their segment, where a fold finds them beside those of the others */
    if (c->cols && s->ov && s->ov->nghost) {                         /* rows that are only in an image have no place for a new column */
        if (fold(path, sp, &fw, 0, 0, err, errlen)) goto out;
        if (!(s = *sp = w5set_open_ex(path, 2, 0, err, errlen))) goto out;
    }
    if (w5box_state(path, &st, err, errlen)) goto out;
    if (w->versioned && w->version_label && !wj_utf8((const uint8_t *)w->version_label, strlen(w->version_label))) { edit_fail(err, errlen, "the label of a version has to be UTF-8"); goto out; }      /* it goes into JSON: other bytes would make the image unreadable */
    if (w->versioned) { ver = next_version(s); if (scope_of(s, w->scope, w->scope_name, &hold, &sc, &keep, err, errlen)) goto out; }
    for (uint32_t z = 0; z < c->nset; z++) if (own_name(c->set[z].set, c->set[z].nset, err, errlen)) goto out;
    const int adds = c->rows && !c->nset && !c->ndel && !c->nins && !c->ncols && !c->ndrop && !ver;
    uint64_t prows = st.rows, more = c->rows ? c->rows[0].rows : 0, then = 0;
    uint32_t ng = st.ngroups;
    int made = table && enc_take(path, st.gen, more, adds, 0, &f, &then, &partly);
    if (made && c->rows && rows_fit(s, &f, c->nset + (c->ndel != 0) + (c->nins != 0) + (ver != 0), 1, err, errlen)) { made = partly = 0; files_free(&f); if (err && errlen) err[0] = 0; }      /* another program has changed the columns: anew */
    if (made && c->rows) for (uint32_t k = 0; k < f.n; k++) if (!f.flags[k]) f.first[k] += st.rows - then;
    if (!made && enc_ghost) { enc_ghost = 2; edit_fail(err, errlen, "the rows have to be read again"); goto out; }
    if (made) goto ready;
    w5_scratch = 1;                                                  /* these images are copied into the file, which is flushed */
    for (uint32_t z = 0; z < c->nset; z++) {
        const SetPart *u = &c->set[z];
        lost.b.n = 0; lost.n = 0;
        *in_add(&l) = in_u64("vcol.c.row", u->pos, u->n);
        for (uint32_t k = 0; k < u->nset; k++) { if (say_kept(s, ver, sc, u->set[k].name, u->set[k].name_len, u->pos, u->n, &u->set[k], &l, &lost, &partly, err, errlen)) goto out; }
        for (uint32_t k = 0; k < u->nset; k++) *in_add(&l) = u->set[k];
        meta_open(&meta, "update", c->what, ver, w); js_names(&meta, "lost", &lost); js(&meta, "}");
        if (put_image(&f, path, 1, l.c, l.n, &meta, w, err, errlen) || check_image(s, f.p[f.n - 1], err, errlen)) goto out;
        in_free(&l); meta.n = 0;
    }
    if (c->ndel) {
        *in_add(&l) = in_u64("vcol.c.row", c->del, c->ndel);
        for (uint32_t k = 0; k < w5set_ncols(s); k++) { uint32_t nl; const uint8_t *nm = w5set_col_name(s, k, &nl); if (say_kept(s, ver, sc, nm, nl, c->del, c->ndel, NULL, &l, &lost, &partly, err, errlen)) goto out; }
        meta_open(&meta, "delete", c->what, ver, w); js_names(&meta, "lost", &lost); js(&meta, "}");
        if (put_image(&f, path, 1, l.c, l.n, &meta, w, err, errlen)) goto out;
        in_free(&l); meta.n = 0;
    }
    if (c->ndrop) {
        uint64_t *all = NULL;
        for (uint32_t k = 0; k < c->ndrop; k++) {
            if (say_kept(s, ver, sc, (const uint8_t *)c->drop[k], (uint32_t)strlen(c->drop[k]), NULL, s->rows, NULL, &l, &lost, &partly, err, errlen)) goto out;
            names_add(&names, (const uint8_t *)c->drop[k], strlen(c->drop[k]));
        }
        meta_open(&meta, "drop", c->what, ver, w); js_names(&meta, "lost", &lost); js_names(&meta, "names", &names);
        if (l.n) {                                                   /* masks: the row numbers go first */
            all = (uint64_t *)kalloc(&l.keep, s->rows * 8 + 8);
            for (uint64_t q = 0; q < s->rows; q++) all[q] = q;
            W5In first = in_u64("vcol.c.row", all, s->rows);
            in_add(&l);
            memmove(l.c + 1, l.c, (l.n - 1) * sizeof *l.c);
            l.c[0] = first;
        } else js(&meta, ",\"dummy\":1");
        js(&meta, "}");
        if (put_image(&f, path, 1, l.c, l.n, &meta, w, err, errlen)) goto out;
        in_free(&l); meta.n = 0;
    }
    if (c->nins) {
        *in_add(&l) = in_u64("vcol.c.row", c->ins_pos, c->nins);
        *in_add(&l) = in_u64("vcol.c.id", c->ins_ids, c->nins);
        for (uint32_t k = 0; k < c->nins_cols; k++) *in_add(&l) = c->ins[k];
        meta_open(&meta, "insert", c->what, ver, w); js(&meta, "}");
        if (put_image(&f, path, 1, l.c, l.n, &meta, w, err, errlen) || check_image(s, f.p[f.n - 1], err, errlen)) goto out;
        in_free(&l); meta.n = 0;
    }
    if (c->rows) {
        const uint32_t from = f.n + (ver != 0);
        if (ver) { meta_open(&meta, "append", c->what, ver, w); js(&meta, ",\"with\":1,\"dummy\":1}"); if (put_image(&f, path, 1, NULL, 0, &meta, w, err, errlen)) goto out; meta.n = 0; }
        for (uint32_t g = 0; g < s->ngroups; g++) {
            uint32_t gnc = w5r_ncols(s->gf[g][0]);
            for (uint32_t lc = 0; lc < gnc; lc++) {
                uint32_t nl; const uint8_t *nm = w5r_name(s->gf[g][0], lc, &nl);
                int64_t k = w5set_find_name(s, nm, nl);
                W5In one;
                if (k >= 0 && s->col_group[k] == g && s->col_local[k] == lc) {
                    int at = is_named_by(c->rows, c->nrows_cols, (uint32_t)k, nm, nl);
                    if (at < 0) { edit_fail(err, errlen, "appended columns must have the same names and types"); goto out; }
                    if (c->rows[at].rows != more) { edit_fail(err, errlen, "appended columns must match existing groups and row count"); goto out; }
                    one = c->rows[at];
                } else { if (filler(s, g, lc, more, &one, &l.keep, err, errlen)) goto out; one.name = nm; one.name_len = nl; }
                *in_add(&l) = one;
            }
            W5Write ww = *w;
            ww.cluster_by = NULL; ww.order = NULL; ww.fec_pct = 0;
            const char **hd = NULL;                                  /* the new segment is searched like the others: the same hash directories */
            if (!ww.nhash_dir) {
                hd = (const char **)edit_xcalloc((gnc + 1) * sizeof *hd);
                for (uint32_t q = 0; q < w5r_next(s->gf[g][0]); q++) {
                    const uint8_t *en, *ed; uint32_t enl; int64_t ec; int cr, fo; uint64_t edl;
                    w5r_ext(s->gf[g][0], q, &en, &enl, &ec, &cr, &fo, &ed, &edl);
                    if (enl != 12 || memcmp(en, "vcol.hashdir", 12) || ec < 0) continue;
                    for (uint32_t lc = 0; lc < gnc; lc++) if (w5r_named(s->gf[g][0], lc) == (uint32_t)ec) { char *z = (char *)kdup(&l.keep, l.c[lc].name, l.c[lc].name_len); z[l.c[lc].name_len] = 0; hd[ww.nhash_dir++] = z; }
                }
                ww.hash_dir = hd;
            } else {                                                 /* names of other groups are not for this segment */
                hd = (const char **)edit_xcalloc((ww.nhash_dir + 1) * sizeof *hd);
                uint32_t m = 0;
                for (uint32_t q = 0; q < ww.nhash_dir; q++) if (ww.hash_dir[q] && is_named(l.c, l.n, (const uint8_t *)ww.hash_dir[q], (uint32_t)strlen(ww.hash_dir[q])) >= 0) hd[m++] = ww.hash_dir[q];
                ww.hash_dir = hd; ww.nhash_dir = m;
            }
            int bad;
            if (s->ngroups == 1 && !lists_of(path)) bad = parts_write(path, l.c, l.n, &ww, NULL, 0, prows, NULL, parts_blobs(s), &f, err, errlen);      /* many rows at once: in pieces */
            else { char *t = files_new(&f, path, "segment", 0, g, prows, more); bad = t ? write_in(t, l.c, l.n, &ww, err, errlen) : edit_fail(err, errlen, "no random bytes"); }
            free(hd);
            if (bad) goto out;
            in_free(&l);
        }
        if (rows_fit(s, &f, from, 0, err, errlen)) goto out;
    }
    if (c->ncols) {
        if (ver) { meta_open(&meta, "add", c->what, ver, w); js(&meta, ",\"with\":1,\"dummy\":1}"); if (put_image(&f, path, 1, NULL, 0, &meta, w, err, errlen)) goto out; meta.n = 0; }
        for (uint32_t k = 0; k < c->ncols; k++) {
            if (!s->ov) { *in_add(&l) = c->cols[k]; continue; }
            edit_Piece *p = (edit_Piece *)edit_xmalloc((2 * s->ov->nrun + 2) * sizeof *p);      /* rows in the order they are stored; deleted ones get any value */
            uint32_t np = 0; uint64_t at = 0;
            for (uint64_t q = 0; q < s->ov->nrun; q++) {
                const OvRun *r = &s->ov->run[s->ov->inv[q]];
                for (; at < r->phys; at++) { p = (edit_Piece *)realloc(p, (np + 2 * s->ov->nrun + 4) * sizeof *p); if (!p) abort(); p[np++] = (edit_Piece){&c->cols[k], 0, 1}; }
                p[np++] = (edit_Piece){&c->cols[k], r->view, r->view + r->n}; at += r->n;
            }
            for (; at < s->prows; at++) { p = (edit_Piece *)realloc(p, (np + 2 * s->ov->nrun + 4) * sizeof *p); if (!p) abort(); p[np++] = (edit_Piece){&c->cols[k], 0, 1}; }
            W5In one;
            int bad = join_in(p, np, &one, &l.keep, err, errlen);
            free(p);
            if (bad) goto out;
            *in_add(&l) = one;
        }
        char *t = files_new(&f, path, "colgrp", 0, ng, 0, s->prows);
        if (!t) { edit_fail(err, errlen, "no random bytes"); goto out; }
        W5Write ww = *w;
        ww.cluster_by = NULL; ww.order = NULL; ww.fec_pct = 0;
        if (write_in(t, l.c, l.n, &ww, err, errlen)) goto out;
        in_free(&l); ng++;
    }
    if (!f.n) { rc = 0; goto out; }
    if (enc_ahead) { enc_keep(path, &f, st.gen, st.rows, more, adds, 0, partly); rc = 0; goto out; }
ready:
    w5_scratch = scratch;
    if (late) {
        if (lock_wait(path, late, err, errlen)) goto out;             /* others hold it only while they write what they have encoded */
        W5State now = {0};
        if (may_go(path, change_needs(c, w), err, errlen) || w5box_state(path, &now, err, errlen)) { w5box_unlock(late); goto out; }
        int moved = now.size != st.size || now.gen != st.gen || now.nseg != st.nseg || (st.nseg && memcmp(now.seg, st.seg, st.nseg * sizeof *st.seg));
        if (moved && !adds) {                                        /* others only added rows: those that are meant here are where they were */
            moved = 2;
            if (!c->swaps && now.nseg > st.nseg && now.ngroups == st.ngroups && !memcmp(now.seg, st.seg, st.nseg * sizeof *st.seg)) { moved = 1; for (uint32_t k = st.nseg; k < now.nseg; k++) if (now.seg[k].flags) moved = 2; }
        }
        if (moved == 2) {
            W5Many *n = w5set_open_ex(path, 2, 0, err, errlen);
            w5box_unlock(late); free(now.seg);
            if (plf.on == 1 && n) { rc = free_moved(s, n, path, err, errlen) ? -1 : 2; plf.bad = rc < 0; w5set_close(plf.last); plf.last = n; } else w5set_close(n);
            goto out;
        }
        if (moved) {
            W5Many *n = w5set_open_ex(path, 2, 0, err, errlen);
            int ok = n && now.nseg && st.nseg && same_columns(s, n);
            w5set_close(n);
            if (!ok) { free(now.seg); w5box_unlock(late); rc = 2; goto out; }
            for (uint32_t k = 0; k < f.n; k++) f.first[k] += now.rows - st.rows;
            prows = now.rows; ng = now.ngroups;
        }
        free(st.seg); st = now; held = 1;
        if (!w->fec_pct) fw.fec_pct = pct = w5_fec_pct(path);
    }
    w5set_close(s); *sp = s = NULL;
    if (table && (lists = vt_plain(path))) { stay = ended; for (uint32_t k = 0; k < st.nseg && !stay; k++) stay = st.seg[k].flags == 1; }
    if (table) { vt_hold(path, 1); waits = 1; }                      /* a fold below is part of this change: nothing of it counts before the rules are tested */
    W5Trailer t;
    if (!table) {
        stay = ended;
        for (uint32_t k = 0; k < st.nseg && !stay; k++) stay = st.seg[k].flags == 1;      /* perhaps old values of a program that was killed: whoever writes next sees to them */
        if ((mark = mark_begin(path)) < 0) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); goto out; }      /* readers go on with the state before this change */
    }
    if (pct && !table) had = fec_keep(path);                         /* the repair bytes go off now. Everything is appended: those of what stands there stay right */
    box_later = !table && !pct && (held || plf.on == 2) && flush_after(path) ? &later : NULL;
    const int no = append_to(path, (const char *const *)f.p, f.first, f.rows, f.groups, f.flags, f.n, ng, prows + more, st.size, gen, &st, &t, err, errlen);
    box_later = NULL;
    if (no) goto undo;
    files_free(&f);
    {
        uint32_t waiting = 0; uint64_t bytes = 0;
        for (uint32_t k = 0; k < t.nseg; k++) if (t.seg[k].flags == 1) { waiting++; bytes += t.seg[k].len; }
        uint64_t end = t.end;
        if (table && !lists) { end = 0; for (uint32_t k = 0; k < t.nseg; k++) end += t.seg[k].len; }       /* its share of the file */
        uint32_t each = t.ngroups ? t.nseg / t.ngroups : 0;
        const int logged = table && vt_logged(path);                 /* then joining empties the log for all tables, however small this one is */
        int small = ((table && !lists) || segs_join) && more && !ver && each > SEGS_FREE + end / 4096 && (!logged || each > SEGS_LOG), joined = 0, bad = 0;
        /* a plain file is copied for it: once in so many appends that this is at most 1 MiB for each */
        if (more && !ver && (small || (!table || lists ? each > SEGS_FREE + (end >> 20) : logged ? each > SEGS_LOG : each % 8 == 0))) {
            bad = join_small(path, &t, w, pct, &joined, err, errlen);
        }
        w5box_trailer_free(&t);
        if (bad) goto undo;
        small &= !joined;
        int destroys = partly && (c->nset || c->ndel || c->ndrop);
        /* W5_PURGE_AUTO: a plain file is written again when it was left alone for a while (cln_note below), so many changes one after the other do not each pay for all of it */
        const int now = w->purge == W5_PURGE_NOW || (w->purge == W5_PURGE_AUTO && table && !lists), never = w->max_changes == UINT32_MAX && !now;      /* never: a file of a set, which is only written again together with its lookup file */
        stay |= destroys;
        const uint32_t most = w->max_changes ? w->max_changes : CHANGES_MAX;
        int many = !never && (waiting > most || (bytes > CHANGES_FREE && bytes > end / 5));
        if (many && !now && !small && destroys && !ver && end > CHANGES_LARGE && waiting <= CHANGES_WAIT * most && bytes <= CHANGES_WAIT * CHANGES_LARGE) { many = 0; old_many = 1; }
        if ((destroys && now) || many || small) {
            if (!(*sp = w5set_open_ex(path, 2, 0, err, errlen)) || fold(path, sp, &fw, 0, 0, err, errlen)) goto undo;
            left = 0;
        } else if (pct && !(joined && !table) && fec_again(path, pct, had, st.size, err, errlen)) goto undo;
    }
    if (table && !lists && left && (ended || (partly && !ver && (c->nset || c->ndel || c->ndrop)))) old_left = 1;
    if (table && vt_after(path, c, was, err, errlen)) goto undo;
    if (waits) { vt_hold(path, -1); waits = 0; }
    if (table && vt_publish(path, err, errlen)) goto undo;
    if (ver && w->version_made) *w->version_made = ver;
    if (vlog_on()) {
        uint64_t came = more + c->nins;
        for (uint32_t z = 0; z < c->nset; z++) came += c->set[z].n;
        vcol_count_add(VCOL_COUNT_ROWS_WRITTEN, came);
        if (!table) vcol_count_add(VCOL_COUNT_COMMITS, 1);           /* those of a database file are counted where they are published */
    }
    if ((!table || lists) && stay && left) { char *f = vt_file(path); cln_note(f, old_many); free(f); old_many = 0; }
    rc = 0;
    goto out;
undo:                                                                /* the file as it was: a change is made whole or not at all */
    if (later >= 0) { v9_close_fd(later); later = -1; }
    {
        w5set_close(*sp); *sp = NULL;
        if (waits) vt_hold(path, -1);
        if (table) { vt_undo(path); goto out; }
        char e[8];
        int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (fd >= 0) { if (st.size && (!mark || mark_own)) {      /* else another file is there already */ if (mark_cut(fd, st.size)) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); pct = 0; } } v9_close_fd(fd); }
        if (pct && (!mark || mark_own)) fec_again(path, pct, had, st.size, e, sizeof e);
    }
out:
    w5_scratch = scratch;
    if (mark > 0) mark_end();
    fec_keep_free(had);
    if (held) w5box_unlock(late);
    if (later >= 0 && !held) { plf.later = later; later = -1; }      /* free_go has the lock */
    if (later >= 0 && flushed(path, later, err, errlen)) { rc = 3; plf.bad = 1; }
    in_free(&l); files_free(&f); w5b_keep_free(&keep); free(st.seg); free(meta.p); free(lost.b.p); free(names.b.p);
    return rc;
}
/* 3: the change is made and can be seen, but its flush failed: it is not to be made once more */
static int commit(const char *path, W5Many **sp, const Change *c, const W5Write *w, W5Lock *late, uint64_t *gen, char *err, size_t errlen) {
    if (enc_ahead) return commit_go(path, sp, c, w, late, gen, err, errlen);      /* nothing is written: nothing to tell */
    if (plf.on == 1 && !late) late = &plf.lock;
    VlogHook c_ = vlog_in(VCOL_OP_COMMIT, VCOL_SUB_WRITER, err, errlen);
    int rc_ = commit_go(path, sp, c, w, late, gen, err, errlen);
    VLOG_DONE(c_, rc_ == 2 ? 0 : rc_, path, 0);
    return rc_;
}

/* ---- the changes a caller can make */
static W5Many *begin(const char *path, W5Lock *l, char *err, size_t errlen) {
    if (enc_ahead || plf.on == 2) { l->fd = l->mutex = -1; return w5set_open_ex(path, 2, 0, err, errlen); }
    if (plf.on) { l->fd = l->mutex = -1; return w5set_open_few(path, 1, err, errlen); }
    if (w5box_lock(path, l, err, errlen)) return NULL;
    W5Many *s = w5set_open_ex(path, 2, 0, err, errlen);
    if (!s) w5box_unlock(l);
    return s;
}
static W5Many *begin_few(const char *path, W5Lock *l, char *err, size_t errlen) {      /* to append only */
    if (enc_ahead || plf.on) return begin(path, l, err, errlen);
    if (w5box_lock(path, l, err, errlen)) return NULL;
    W5Many *s = w5set_open_ex(path, 2, 0, err, errlen);
    if (!s) w5box_unlock(l);
    return s;
}
typedef int (*FreeDo)(const char *path, const W5Op *op, uint32_t n, const W5Write *w, char *err, size_t errlen);
/* Others were faster: what was prepared is worth nothing, so the lock comes first now, and also for the next changes of this program, 1 to 8 seconds long: on a file that many change
 * at once everybody gets through and nobody works twice (measured: 4 programs 122 changes a second, with three tries each time 63). Only a hint, so one for all files will do */
static uint64_t free_lost, free_calm;                                /* when, and for how many ms */
static int free_busy(void) { const uint64_t at = __atomic_load_n(&free_lost, __ATOMIC_RELAXED); return at && sys_mono_ms() - at < __atomic_load_n(&free_calm, __ATOMIC_RELAXED); }
static void free_beaten(void) {
    const uint64_t now = sys_mono_ms(), at = __atomic_load_n(&free_lost, __ATOMIC_RELAXED), was = __atomic_load_n(&free_calm, __ATOMIC_RELAXED);
    __atomic_store_n(&free_calm, !at || now - at > 2 * was ? 1000 : was < 8000 ? was * 2 : 8000, __ATOMIC_RELAXED);      /* again soon after the last time: longer */
    __atomic_store_n(&free_lost, now, __ATOMIC_RELAXED);
}
/* -> 0, -1, or 1: not this way (a table, or a change that is part of another one) */
static int free_go(const char *path, const W5Op *op, uint32_t n, const W5Write *w, FreeDo fn, char *err, size_t errlen) {
    if (vt_is(path) || enc_ahead || plf.on || pt_named(path)) return 1;
    int rc = 2;
    W5Op *own = (W5Op *)edit_xmalloc((n + 1ull) * sizeof *own);
    memcpy(own, op, n * sizeof *own);
    memset(&plf, 0, sizeof plf);
    plf.op = own; plf.n = n; plf.rows = (uint64_t **)edit_xcalloc((n + 1ull) * sizeof *plf.rows); plf.lock.fd = plf.lock.mutex = plf.later = -1;
    if (!free_busy()) { plf.on = 1; rc = fn(path, own, n, w, err, errlen); if (rc == 2) free_beaten(); }
    if (rc && !plf.bad) {                                            /* too many others, or a mistake: it may come from another change under way, so once more with the lock */
        W5Lock l;
        plf.on = 0;
        if (err && errlen) err[0] = 0;
        if (lock_wait(path, &l, err, errlen)) rc = -1;
        else {
            rc = 0;
            if (plf.last) { W5Many *s = w5set_open_ex(path, 2, 0, err, errlen); rc = !s || free_moved(plf.last, s, path, err, errlen) ? -1 : 0; w5set_close(s); }
            plf.on = 2;
            if (!rc) rc = fn(path, own, n, w, err, errlen);
            w5box_unlock(&l);
            if (plf.later >= 0 && flushed(path, plf.later, err, errlen)) rc = -1;
        }
    }
    w5set_close(plf.last);
    for (uint32_t k = 0; k < n; k++) free(plf.rows[k]);
    free(plf.rows); free(own);
    memset(&plf, 0, sizeof plf);
    return rc ? -1 : 0;
}
static int append_once(const char *path, W5Many **sp, const W5In *in, uint32_t n, const W5Write *w, W5Lock *late, uint64_t *gen, char *err, size_t errlen) {
    W5Many *s = *sp;
    int64_t bad;
    if (!n || n != w5set_ncols(s)) return edit_fail(err, errlen, "appended columns must have the same names and types");
    if ((bad = w5set_dt_mismatch(s, in, n)) >= 0) return edit_fail(err, errlen, "column '%.*s': appended datetimes must have the unit of the stored ones", (int)in[bad].name_len, (const char *)in[bad].name);
    for (uint32_t c = 0; c < n && s->ngroups == 1; c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl); if (nl != in[c].name_len || memcmp(nm, in[c].name, nl)) return edit_fail(err, errlen, "appended columns must have the same names and types, in the same order"); }
    Change c = {.what = "append", .rows = in, .nrows_cols = n};
    return commit(path, sp, &c, w, late, gen, err, errlen);
}
/* a plain file whose rows are all gone (fold_none) gets rows: it is written as the ordinary file it was. -> 1: it is none of these */
static int append_none(const char *path, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (vt_is(path) || !in || !n || !in[0].rows) return 1;
    char e[200];
    W5Many *s = w5set_open_few(path, 1, e, sizeof e);
    const int none = s && !s->rows && !s->ov;                        /* only a list of tables holds one without rows */
    w5set_close(s);
    if (!none) return 1;
    W5Lock l;
    if (lock_wait(path, &l, err, errlen)) return -1;
    int rc = -1;
    char *tmp = NULL;
    VHead head = hdr_plain;
    W5Many *was = NULL, *now = NULL;
    W5Write o = *w;
    o.versioned = 0; o.keep_days = 0; o.fec_pct = w->fec_pct ? w->fec_pct : w5_fec_pct(path);
    if (may_go(path, VCOL_MAY_WRITE | VCOL_MAY_APPEND, err, errlen) || !(was = w5set_open_ex(path, 2, 0, err, errlen))) goto out;
    if (was->rows || was->ov) { rc = 1; goto out; }                  /* another program was first */
    if (hdr_head(path, &head) <= 0) { edit_fail(err, errlen, "%s: bad header", path); goto out; }
    if (n != w5set_ncols(was)) { edit_fail(err, errlen, "appended columns must have the same names and types"); goto out; }
    if (!(tmp = tmp_name(path, "new"))) { edit_fail(err, errlen, "no random bytes"); goto out; }
    if (parts_new(tmp, in, n, &o, NULL, 0, &head, err, errlen) || !(now = w5set_open(tmp, 2, err, errlen))) goto out;
    for (uint32_t c = 0; c < n; c++) {
        uint32_t a, b; const uint8_t *x = w5set_col_name(was, c, &a), *y = w5set_col_name(now, c, &b);
        if (a != b || memcmp(x, y, a) || w5set_col_dtype(was, c) != w5set_col_dtype(now, c)) { edit_fail(err, errlen, "appended columns must have the same names and types, in the same order"); goto out; }
    }
    w5set_close(was); w5set_close(now); was = now = NULL;            /* no handle on the file while it is replaced (Windows) */
    rc = rename_held(tmp, path) ? edit_fail(err, errlen, "%s: %s", path, strerror(errno)) : 0;
out:
    w5set_close(was); w5set_close(now);
    if (tmp && rc) v9_unlink(tmp);
    free(tmp);
    w5box_unlock(&l);
    return rc;
}
static int w5_append_go(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen) {
    W5Lock l;
    W5Many *s;
    if (vt_is(path)) { int first = vt_first(path, in, n, w, err, errlen); if (first <= 0) return first; }
    else { const int none = append_none(path, in, n, w, err, errlen); if (none <= 0) return none; }
    if (!w->versioned && !(vt_is(path) && vt_strict(path))) {                                             /* writers encode at the same time and only the last step waits for the others */
        if ((s = w5set_open_few(path, 1, err, errlen))) {             /* else: read in the middle of another append, or no table at all */
            int rc = append_once(path, &s, in, n, w, &l, gen, err, errlen);
            w5set_close(s);
            if (!rc || rc == 3) return rc ? -1 : 0;                   /* anything else may come from another append under way: again, with the lock */
        }
        if (err && errlen) err[0] = 0;
        if (lock_wait(path, &l, err, errlen)) return -1;
        if (!(s = w5set_open_ex(path, 2, 0, err, errlen))) { w5box_unlock(&l); return -1; }
    } else if (!(s = w->versioned ? begin(path, &l, err, errlen) : begin_few(path, &l, err, errlen))) return -1;
    int rc = append_once(path, &s, in, n, w, NULL, gen, err, errlen);
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_append(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_APPEND, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_append_go(path, in, n, w, gen, err, errlen);
    VLOG_DONE(c_, rc_, path, in && n ? in[0].rows : 0);
    return rc_;
}
int w5_append_stamped(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint8_t *part, uint64_t part_len, uint64_t *gen, char *err, size_t errlen) {
    if (!path || !w) return edit_fail(err, errlen, "invalid argument");
    uint8_t s[VCOL_STAMP_LEN];
    const int is = vt_is(path) ? 0 : stamp_of(path, s);
    if (is < 0) return edit_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (is != 1) return edit_fail(err, errlen, "%s: no partition file", path);
    W5Ext *hold;
    const W5Write o = with_part(w, part, part_len, &hold);
    int rc = w5_append(path, in, n, &o, gen, err, errlen);
    free(hold);
    return rc;
}
static int w5_append_columns_go(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen) {
    if (!in || n == 0) return edit_fail(err, errlen, "no columns to append");
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = -1;
    for (uint32_t k = 0; k < n; k++) {
        if (in[k].rows != s->rows) { edit_fail(err, errlen, "new column '%.*s' has %llu rows, expected %llu", (int)in[k].name_len, in[k].name, (unsigned long long)in[k].rows, (unsigned long long)s->rows); goto out; }
        if (w5set_find_name(s, in[k].name, in[k].name_len) >= 0) { edit_fail(err, errlen, "column '%.*s' already exists", (int)in[k].name_len, in[k].name); goto out; }
    }
    Change c = {.what = "add columns", .cols = in, .ncols = n};
    rc = commit(path, &s, &c, w, NULL, gen, err, errlen);
out:
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_append_columns(const char *path, const W5In *in, uint32_t n, const W5Write *w, uint64_t *gen, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_append_columns_go(path, in, n, w, gen, err, errlen);
    VLOG_DONE(c_, rc_, path, in && n ? in[0].rows : 0);
    return rc_;
}
static int64_t sorted_by(W5Many *s, const W5In *in, uint32_t n) {    /* the column of in that the rows are sorted by, -1: none */
    int64_t cl = w5r_cluster(s->gf[0][0]);
    uint32_t nl;
    if (cl < 0) return -1;
    const uint8_t *nm = w5r_name(s->gf[0][0], (uint32_t)cl, &nl);
    return is_named(in, n, nm, nl);
}
/* rows in any order, each once: sorted, with the rows of the new values in the same order */
static int cmp_idx(const void *a, const void *b) { const uint64_t *x = a, *y = b; return x[0] < y[0] ? -1 : x[0] > y[0]; }
static int w5_update_rows_go(const char *path, const uint64_t *rows, uint64_t m, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen);
static int free_update(const char *path, const W5Op *o, uint32_t n, const W5Write *w, char *err, size_t errlen) { (void)n; return w5_update_rows_go(path, o->rows, o->nrows, o->in, o->ncols, w, err, errlen); }
static int w5_update_rows_go(const char *path, const uint64_t *rows, uint64_t m, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (!n) return edit_fail(err, errlen, "no columns to change");
    for (uint32_t k = 0; k < n; k++) if (in[k].rows != m) return edit_fail(err, errlen, "the new values of all columns must have one length");
    if (!plf.on) { const W5Op o = {.op = W5OP_UPDATE, .rows = rows, .nrows = m, .in = in, .ncols = n}; const int done = free_go(path, &o, 1, w, free_update, err, errlen); if (done <= 0) return done; }
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = -1;
    W5Keep keep = {0};
    uint64_t *at = (uint64_t *)edit_xmalloc(m * 16 + 16), *pos = (uint64_t *)edit_xmalloc(m * 8 + 8), *ord = (uint64_t *)edit_xmalloc(m * 8 + 8);
    W5In *c = (W5In *)edit_xmalloc(n * sizeof *c);
    int up = 1;
    for (uint64_t q = 0; q < m; q++) { if (rows[q] >= s->rows) { edit_fail(err, errlen, "rows out of range"); goto out; } at[2 * q] = rows[q]; at[2 * q + 1] = q; up &= !q || rows[q] > rows[q - 1]; }
    if (!m) { rc = 0; goto out; }
    if (!up) qsort(at, m, 16, cmp_idx);
    for (uint64_t q = 0; q < m; q++) { pos[q] = at[2 * q]; ord[q] = at[2 * q + 1]; if (q && pos[q] == pos[q - 1]) { edit_fail(err, errlen, "row %llu is given twice", (unsigned long long)pos[q]); goto out; } }
    for (uint32_t k = 0; k < n; k++) {
        if (w5set_find_col(s, in[k].name, in[k].name_len) < 0) { edit_fail(err, errlen, "no column '%.*s'", (int)in[k].name_len, in[k].name); goto out; }
        c[k] = in[k];
        if (!up && w5b_permute(&in[k], ord, &c[k], &keep, err, errlen)) goto out;
    }
    int64_t bad = sorted_by(s, in, n);
    if (bad >= 0) { edit_fail(err, errlen, "the rows are sorted by '%.*s'; write the file again to change that column", (int)in[bad].name_len, in[bad].name); goto out; }
    if ((bad = w5set_dt_mismatch(s, in, n)) >= 0) { edit_fail(err, errlen, "column '%.*s': the new values must have the type of the column", (int)in[bad].name_len, in[bad].name); goto out; }
    SetPart part = {pos, m, c, n};
    Change ch = {.what = "update", .set = &part, .nset = 1};
    rc = commit(path, &s, &ch, w, NULL, NULL, err, errlen);
out:
    w5set_close(s);
    free(at); free(pos); free(ord); free(c); w5b_keep_free(&keep);
    w5box_unlock(&l);
    return rc;
}
int w5_update_rows(const char *path, const uint64_t *rows, uint64_t m, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_update_rows_go(path, rows, m, in, n, w, err, errlen);
    VLOG_DONE(c_, rc_, path, m);
    return rc_;
}
static uint64_t *row_range(uint64_t start, uint64_t count) { uint64_t *p = (uint64_t *)edit_xmalloc(count * 8 + 8); for (uint64_t q = 0; q < count; q++) p[q] = start + q; return p; }
static int w5_update_go(const char *path, uint64_t start, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (!n) return edit_fail(err, errlen, "no columns to change");
    if (start > UINT64_MAX / 2 || in[0].rows > UINT64_MAX / 32) return edit_fail(err, errlen, "rows out of range");
    uint64_t *p = row_range(start, in[0].rows);
    int rc = w5_update_rows(path, p, in[0].rows, in, n, w, err, errlen);
    free(p);
    return rc;
}
int w5_update(const char *path, uint64_t start, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_update_go(path, start, in, n, w, err, errlen);
    VLOG_DONE(c_, rc_, path, in && n ? in[0].rows : 0);
    return rc_;
}
static int w5_delete_rows_go(const char *path, const uint64_t *row_ids, uint64_t n, const W5Write *opts, char *err, size_t errlen);
static int free_delete(const char *path, const W5Op *o, uint32_t n, const W5Write *w, char *err, size_t errlen) { (void)n; return w5_delete_rows_go(path, o->rows, o->nrows, w, err, errlen); }
/* every row goes. With its old values kept the table is changed like any other: its images stay below the one that says that all rows are gone, until the last version is over (fold_go) */
static int delete_all(const char *path, W5Many **sp, const W5Write *w, char *err, size_t errlen) {
    W5Write o = *w;
    if (vt_is(path) && vt_opts(path, &o, err, errlen)) return -1;
    if (!o.versioned && !o.keep_days) return vt_is(path) ? vt_clear(path, sp, w, err, errlen) : edit_fail(err, errlen, "a file keeps at least one row: delete the file instead");
    if (ov_waits(*sp)) {                                             /* what was to go already must not stay for the sake of these rows */
        W5Write f = *w;
        f.versioned = 0; f.keep_days = 0; f.fec_pct = vt_is(path) ? 0 : w5_fec_pct(path);
        if (fold(path, sp, &f, 0, 0, err, errlen) || !(*sp = w5set_open_ex(path, 2, 0, err, errlen))) return -1;
    }
    const uint64_t n = (*sp)->rows;
    uint64_t *p = row_range(0, n);
    Change c = {.what = "delete", .del = p, .ndel = n};
    const int rc = commit(path, sp, &c, w, NULL, NULL, err, errlen);
    free(p);
    return rc;
}
static int w5_delete_rows_go(const char *path, const uint64_t *row_ids, uint64_t n, const W5Write *opts, char *err, size_t errlen) {
    if (!path || (!row_ids && n)) return edit_fail(err, errlen, "invalid argument");
    if (!n) return 0;
    if (!plf.on) { const W5Op o = {.op = W5OP_DELETE, .rows = row_ids, .nrows = n}; const int done = free_go(path, &o, 1, opts, free_delete, err, errlen); if (done <= 0) return done; }
    W5Write w;
    if (opts) w = *opts; else w5_write_defaults(&w);
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    uint64_t *d = (uint64_t *)edit_xmalloc(n * 8), m = 0;
    memcpy(d, row_ids, n * 8);
    qsort(d, n, 8, cmp_u64s);
    for (uint64_t q = 0; q < n; q++) if (d[q] < s->rows && (!m || d[q] != d[m - 1])) d[m++] = d[q];      /* rows that are not there are no error, as before */
    int rc = 0;
    if (m && m == s->rows) rc = delete_all(path, &s, &w, err, errlen);
    else if (m) { Change c = {.what = "delete", .del = d, .ndel = m}; rc = commit(path, &s, &c, &w, NULL, NULL, err, errlen); }
    free(d);
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_delete_rows(const char *path, const uint64_t *row_ids, uint64_t n, const W5Write *opts, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_delete_rows_go(path, row_ids, n, opts, err, errlen);
    VLOG_DONE(c_, rc_, path, n);
    return rc_;
}
static int w5_delete_go(const char *path, uint64_t start, uint64_t count, const W5Write *w, char *err, size_t errlen) {
    if (count && !vt_is(path) && count < UINT64_MAX / 32 && start < UINT64_MAX / 2) {      /* as rows with numbers, which can move */
        W5Many *t = w5set_open_few(path, 1, err, errlen);
        if (!t) return -1;
        const int bad = start > t->rows || count > t->rows - start;
        w5set_close(t);
        if (bad) return edit_fail(err, errlen, "rows out of range");
        uint64_t *p = row_range(start, count);
        const int rc = w5_delete_rows_go(path, p, count, w, err, errlen);
        free(p);
        return rc;
    }
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = 0;
    if (start > s->rows || count > s->rows - start) rc = edit_fail(err, errlen, "rows out of range");
    else if (count && count == s->rows) rc = delete_all(path, &s, w, err, errlen);
    else if (count) {
        uint64_t *p = row_range(start, count);
        Change c = {.what = "delete", .del = p, .ndel = count};
        rc = commit(path, &s, &c, w, NULL, NULL, err, errlen);
        free(p);
    }
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_delete(const char *path, uint64_t start, uint64_t count, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_delete_go(path, start, count, w, err, errlen);
    VLOG_DONE(c_, rc_, path, count);
    return rc_;
}
static int w5_drop_columns_go(const char *path, const char *const *names, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    if (!n) return edit_fail(err, errlen, "no columns to drop");
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc = -1;
    if (n >= s->ncols) { edit_fail(err, errlen, "a file keeps at least one column: delete the file instead"); goto out; }
    for (uint32_t k = 0; k < n; k++) {
        if (w5set_find_name(s, (const uint8_t *)names[k], (uint32_t)strlen(names[k])) < 0) { edit_fail(err, errlen, "no column '%s'", names[k]); goto out; }
        for (uint32_t j = 0; j < k; j++) if (!strcmp(names[j], names[k])) { edit_fail(err, errlen, "column '%s' is given twice", names[k]); goto out; }
        for (uint32_t c = 0; c < s->ncols; c++) {                    /* hashed documents need their key column */
            uint32_t lc, tl; W5R *r = w5set_home(s, c, &lc);
            const uint8_t *tail = w5r_tail(r, w5r_named(r, lc), &tl);
            uint32_t dt = w5set_col_dtype(s, c), nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
            if ((dt != 0xEA && dt != 0xEB) || !tl) continue;
            WJDoc d; wj_init(&d);
            int64_t m = wj_parse(&d, tail, tl);
            int uses = ov_is(&d, ov_get(&d, m, "key"), names[k]), going = 0;
            wj_free(&d);
            for (uint32_t j = 0; j < n; j++) going |= strlen(names[j]) == nl && !memcmp(names[j], nm, nl);
            if (uses && !going) { edit_fail(err, errlen, "column '%s' is the key of '%.*s'", names[k], (int)nl, nm); goto out; }
        }
    }
    Change c = {.what = "drop columns", .drop = names, .ndrop = n};
    rc = commit(path, &s, &c, w, NULL, NULL, err, errlen);
out:
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_drop_columns(const char *path, const char *const *names, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_drop_columns_go(path, names, n, w, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static int w5_rename_column_go(const char *path, const char *from, const char *to, char *err, size_t errlen) {
    W5Write w; w5_write_defaults(&w);
    if (may_go(path, VCOL_MAY_UPDATE, err, errlen)) return -1;
    w5_name_from = from; w5_name_to = to;
    int rc = w5_compact(path, &w, err, errlen);
    w5_name_from = w5_name_to = NULL;
    return rc;
}
int w5_rename_column(const char *path, const char *from, const char *to, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_UPDATE, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_rename_column_go(path, from, to, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
static int pt_compact(const char *path, const W5Write *w, char *err, size_t errlen);      /* db/plain.c */
static int w5_compact_go(const char *path, const W5Write *w, char *err, size_t errlen) {
    if (!vt_is(path) && !w5_name_from && pt_named(path)) return pt_compact(path, w, err, errlen);
    W5Lock l;
    W5Many *s = begin(path, &l, err, errlen);
    if (!s) return -1;
    int rc;
    if (!vt_is(path) && !w5_name_from && !w->cluster_by && ov_waits(s)) {      /* values go for good: what is written is read again and compared before it takes the place of the file */
        w5set_close(s); s = NULL;
        rc = cln_plain(path, w, err, errlen) ? -1 : 0;
    } else rc = fold(path, &s, w, 0, 0, err, errlen);
    w5set_close(s);
    w5box_unlock(&l);
    return rc;
}
int w5_compact(const char *path, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WRITER, err, errlen);
    int rc_ = w5_compact_go(path, w, err, errlen);
    VLOG_DONE(c_, rc_, path, 0);
    return rc_;
}
