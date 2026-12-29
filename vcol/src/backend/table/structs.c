/* table/structs.c: structs, complex numbers and fractions (SPEC 19.24), which are made of columns of their own with the same rows, and two single values: bytes and enums. From the input of a caller
 * to stored columns, what a reader checks, back to values, searches, and one part of them (place.x, z.re, price.den) as a column like any other. Part of vcol.c, which includes it after nested.c. */

#define SX_DEEP 64                                                   /* structs inside each other */
#define SX_FIELDS 65535
#define SX_NEED(ok, msg) do { if (!(ok)) return rd_fail(err, errlen, "%s", msg); } while (0)

static uint32_t complex_code(uint32_t elem) { return elem >= 0x61 && elem <= 0x63 ? elem - 0x61 + 0xA1 : elem >= 0x40 && elem <= 0x43 ? elem - 0x40 + 0xA8 : elem >= 0x50 && elem <= 0x53 ? elem - 0x50 + 0xAC : 0; }
static uint32_t complex_elem(uint32_t d) { return d >= 0xA1 && d <= 0xA3 ? d - 0xA1 + 0x61 : d >= 0xA8 && d <= 0xAB ? d - 0xA8 + 0x40 : d >= 0xAC && d <= 0xAF ? d - 0xAC + 0x50 : 0; }
static uint64_t sx_gcd(uint64_t a, uint64_t b) { while (b) { const uint64_t t = a % b; a = b; b = t; } return a; }
static void struct_tail(const uint8_t *name, uint32_t nl, WJBuf *o) {
    wjb_put(o, "{\"struct\": 1", 12);
    if (nl) { wjb_put(o, ", \"name\": ", 10); wj_quote(name, nl, 0, o); }
    wjb_put(o, "}", 1);
}

/* ---------------------------------------------------------------- writing */

/* arrays with a shape per row have no data for a null row: more rows become null, so their data goes */
static void sx_less(W5B *b, W5Arr *a, uint64_t n, const uint8_t *was, const uint8_t *now) {
    if (!a->shapes) return;
    uint64_t at = 0, to = 0, size = 0;
    for (int go = 0; go < 2; go++) {
        uint8_t *q = go ? (uint8_t *)bld_keep(b, w5_alloc(size + 1)) : NULL;
        at = to = 0;
        for (uint64_t r = 0; r < n; r++) {
            uint64_t m = (uint64_t)a->ew;
            if (was && !was[r]) continue;
            for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[r * a->ndim + j];
            if (now[r]) { if (q) memcpy(q + to, (const uint8_t *)a->data + at, m); to += m; }
            at += m;
        }
        size = to;
        if (q) a->data = q;
    }
}
/* one part of struct i. sv: 0 where the struct is null (NULL: nowhere). A null that only comes from the struct is not stored again (W5B.hide, see valid_col) */
static int struct_part(W5B *b, uint32_t i, uint32_t space, const W5In *f, const uint8_t *label, uint32_t ll, const uint8_t *sv, uint64_t n) {
    W5In x = *f;
    At a;
    a.name = kid(b, i, (const char *)label, ll, &a.nl); a.parent = i; a.space = space; a.role = W5R_VALUES;
    x.name = a.name; x.name_len = a.nl;
    if (a.nl > 65000) return bld_fail(b, "the names of these fields are too long together");
    if (sv && x.kind == W5I_DATETIME) {                                  /* 0 and not "no time": it is the struct that is null */
        int64_t *t = (int64_t *)bld_keep(b, w5_alloc(n * 8 + 8));
        for (uint64_t r = 0; r < n; r++) t[r] = sv[r] ? ((const int64_t *)x.values)[r] : 0;
        x.values = t;
    } else if (sv) {
        const uint8_t *was = x.valid;
        uint8_t *v = (uint8_t *)bld_keep(b, w5_alloc(n + 1));
        for (uint64_t r = 0; r < n; r++) v[r] = sv[r] && (!was || was[r]);
        x.valid = v;
        if (x.kind == W5I_ARRAY || x.kind == W5I_CLIPS) sx_less(b, &x.arr, n, was, v);
        if (x.kind == W5I_CLIPS) sx_less(b, &x.audio, n, was, v);
    }
    const uint8_t *hide = b->hide; const uint32_t hs = b->hide_space;
    b->hide = sv; b->hide_space = space;
    const int k = column_in(b, &x, &a);
    b->hide = hide; b->hide_space = hs;
    return k < 0 ? -1 : 0;
}
static const uint8_t *sx_nulls(const uint8_t *valid, uint64_t n) { return valid && memchr(valid, 0, n) ? valid : NULL; }      /* NULL when there are none */

/* ---- equal structs once */
static int sx_plain(const W5In *c) {
    switch (c->kind) {
    case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: case W5I_CHAR: case W5I_LABELS: case W5I_ENUM: case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: case W5I_BYTES: return 1;
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: for (uint32_t k = 0; k < c->nfield; k++) if (!sx_plain(&c->field[k])) return 0; return 1;
    }
    return 0;
}
static void sx_key(const W5In *c, uint64_t r, WJBuf *o) {
    const uint8_t has = !c->valid || c->valid[r];
    wjb_put(o, &has, 1);
    if (!has) return;
    if (c->nfield) { for (uint32_t k = 0; k < c->nfield; k++) sx_key(&c->field[k], r, o); return; }
    if (c->kind == W5I_NUMBERS || (c->kind == W5I_BYTES && c->nw)) { wjb_put(o, (const uint8_t *)c->values + r * (uint64_t)c->nw, (uint64_t)c->nw); return; }
    if (c->kind == W5I_DATETIME || c->kind == W5I_DECIMAL) { wjb_put(o, (const uint8_t *)c->values + 8 * r, 8); return; }
    if (c->kind == W5I_CHAR || c->kind == W5I_LABELS || c->kind == W5I_ENUM) { wjb_put(o, &c->codes[r], 4); return; }
    const uint64_t a = r ? c->ends[r - 1] : 0, l = c->ends[r] - a;
    wjb_put(o, &l, 8); wjb_put(o, c->bytes + a, l);
}
static uint64_t sx_size(const W5In *c) {
    uint64_t s = 0;
    if (!c->rows) return 0;
    if (c->nfield) { for (uint32_t k = 0; k < c->nfield; k++) s += sx_size(&c->field[k]); return s; }
    if (c->kind == W5I_NUMBERS || (c->kind == W5I_BYTES && c->nw)) return about_size(c->values, c->rows * (uint64_t)c->nw);
    if (c->kind == W5I_DATETIME || c->kind == W5I_DECIMAL) return about_size(c->values, c->rows * 8);
    if (c->kind == W5I_CHAR || c->kind == W5I_LABELS || c->kind == W5I_ENUM) return about_size(c->codes, c->rows * 4);
    return about_size_text(c->bytes, c->ends, c->rows, c->valid);
}
static int struct_col(W5B *b, const W5In *in, const At *at);
/* 1: written as an index into the different ones. Only when size counts (optimize): one part alone is then a little slower to read, and related columns (SPEC 19.12) often do as well */
static int struct_once(W5B *b, const W5In *in, uint32_t i, uint32_t space, const uint8_t *sv) {
    const uint64_t n = in->rows, most = n / 2;
    if (!b->opt->optimize || b->opt->safe || b->once || n < 1024 || n > UINT32_MAX / 2 || !sx_plain(in)) return 0;
    W5Map m; w5map_init(&m);
    uint32_t *id = (uint32_t *)w5_alloc(n * 4 + 4);
    uint64_t *first = (uint64_t *)w5_alloc(most * 8 + 16);
    WJBuf key = {0};
    int rc = 0;
    W5In one = *in;
    one.valid = NULL;
    for (uint64_t r = 0; r < n && m.n <= most; r++) {
        int added = 0;
        id[r] = 0;
        if (sv && !sv[r]) continue;
        key.n = 0;
        for (uint32_t k = 0; k < in->nfield; k++) sx_key(&in->field[k], r, &key);
        const uint64_t e = w5map_put(&m, key.p, key.n, &added);
        if (added && e < most) first[e] = r;
        id[r] = (uint32_t)e;
    }
    free(key.p);
    const uint64_t u = m.n;
    w5map_free(&m);
    if (!u || u > most) goto out;
    W5In *f = (W5In *)bld_keep(b, w5_alloc(in->nfield * sizeof *f));
    for (uint32_t k = 0; k < in->nfield; k++) if (in_pick(&in->field[k], first, u, &f[k], &b->bld_keep, b->err, b->errlen)) { rc = -1; goto out; }
    one.rows = u; one.field = f;
    if ((double)(sx_size(&one) + about_size(id, n * 4)) >= .9 * (double)sx_size(in)) goto out;
    const int w = u <= 256 ? 1 : u <= 65536 ? 2 : 4;
    W5A ix = owned(b, n, w, 'u');
    for (uint64_t r = 0; r < n; r++) w5a_set(ix, r, id[r]);
    At a;
    a.name = kid(b, i, "index", 5, &a.nl);
    add_data(b, a.name, a.nl, (uint32_t)width_code(w), i, space, W5R_INDEX, ix);
    a.name = kid(b, i, "unique", 6, &a.nl); a.parent = i; a.space = space_of(b, space, u); a.role = W5R_UNIQUE;
    one.name = a.name; one.name_len = a.nl;
    const uint8_t *hide = b->hide;
    b->hide = NULL; b->once++;
    rc = struct_col(b, &one, &a) < 0 ? -1 : 1;
    b->once--; b->hide = hide;
out:
    free(id); free(first);
    return rc;
}

static int struct_col(W5B *b, const W5In *in, const At *at) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t n = in->rows;
    if (!in->field || !in->nfield) return bld_fail(b, "column '%.*s': a struct has at least one field", cl, in->name);
    if (in->nfield > SX_FIELDS) return bld_fail(b, "column '%.*s': a struct has at most %d fields", cl, in->name, SX_FIELDS);
    if (in->sname_len && (in->sname_len > 60000 || !in->sname || memchr(in->sname, 0, in->sname_len) || !wj_utf8(in->sname, in->sname_len))) return bld_fail(b, "column '%.*s': bad name of a struct type", cl, in->name);
    W5Map names; w5map_init(&names);
    for (uint32_t k = 0; k < in->nfield; k++) {
        const W5In *f = &in->field[k];
        int added = 0;
        const char *no = !f->name_len || f->name_len > 60000 || memchr(f->name, 0, f->name_len) || !wj_utf8(f->name, f->name_len) ? "a field without a proper name" : f->rows != n ? "a field with another number of rows" : NULL;
        if (!no) { w5map_put(&names, f->name, f->name_len, &added); if (!added) no = "a field is given twice"; }
        if (!no && f->kind == W5I_DOCS && f->mode == 2) no = "documents found by a key cannot be a field";
        if (no) { w5map_free(&names); return bld_fail(b, "column '%.*s': %s", cl, in->name, no); }
    }
    w5map_free(&names);
    WJBuf t = {0};
    struct_tail(in->sname, in->sname_len, &t);
    Kw kw = {0};
    kw.tail = (const uint8_t *)bld_keep(b, t.p); kw.tail_len = (uint32_t)t.n;
    const uint32_t i = add_at(b, at, W5T_STRUCT, NULL, NULL, 0, &kw);
    const uint8_t *sv = sx_nulls(in->valid, n);
    valid_col(b, i, at->space, sv, n);
    const int once = struct_once(b, in, i, at->space, sv);
    if (once) return once < 0 ? -1 : (int)i;
    for (uint32_t k = 0; k < in->nfield; k++) if (struct_part(b, i, at->space, &in->field[k], in->field[k].name, in->field[k].name_len, sv, n)) return -1;
    return (int)i;
}
/* a value is there when all its parts are */
static const uint8_t *sx_all(W5B *b, const W5In *in) {
    const uint64_t n = in->rows;
    int any = in->valid != NULL;
    for (uint32_t k = 0; k < in->nfield; k++) any |= in->field[k].valid != NULL;
    if (!any) return NULL;
    uint8_t *v = (uint8_t *)bld_keep(b, w5_alloc(n + 1));
    for (uint64_t r = 0; r < n; r++) { v[r] = !in->valid || in->valid[r]; for (uint32_t k = 0; k < in->nfield; k++) v[r] &= !in->field[k].valid || in->field[k].valid[r]; }
    return sx_nulls(v, n);
}
static int complex_col(W5B *b, const W5In *in, const At *at) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t n = in->rows;
    if (!in->field || in->nfield != 2 || in->field[0].rows != n || in->field[1].rows != n) return bld_fail(b, "column '%.*s': complex numbers have two parts, re and im, with a value for every row", cl, in->name);
    const W5In *x = &in->field[0], *y = &in->field[1];
    uint32_t e = 0;
    if (x->kind == W5I_NUMBERS && y->kind == W5I_NUMBERS && x->nk == y->nk && x->nw == y->nw && x->nk != 'b') e = number_code(x->nk, x->nw);
    if (x->kind == W5I_ARRAY && y->kind == W5I_ARRAY && x->arr.code >= 0xE4 && x->arr.code <= 0xE6 && x->arr.code == y->arr.code && x->arr.ek == y->arr.ek && x->arr.ew == y->arr.ew && x->arr.ndim == y->arr.ndim && !x->arr.shapes == !y->arr.shapes) {
        const uint64_t z = x->arr.ndim * 4ull;
        int same = 1;
        if (!x->arr.shapes) same = !memcmp(x->arr.shape, y->arr.shape, z);
        else for (uint64_t r = 0; same && r < n; r++) same = (x->valid && !x->valid[r]) || (y->valid && !y->valid[r]) || !memcmp(x->arr.shapes + r * x->arr.ndim, y->arr.shapes + r * y->arr.ndim, z);
        if (same) e = number_code(x->arr.ek, x->arr.ew);
    }
    const uint32_t d = complex_code(e);
    if (!d) return bld_fail(b, "column '%.*s': re and im are numbers of one type (f2, f4, f8, i1 .. i8, u1 .. u8), or arrays of them with the same shapes", cl, in->name);
    const uint8_t *sv = sx_all(b, in);
    const uint32_t i = add_at(b, at, d, NULL, NULL, 0, NULL);
    valid_col(b, i, at->space, sv, n);
    return struct_part(b, i, at->space, x, (const uint8_t *)"re", 2, sv, n) || struct_part(b, i, at->space, y, (const uint8_t *)"im", 2, sv, n) ? -1 : (int)i;
}
static int fraction_col(W5B *b, const W5In *in, const At *at) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t n = in->rows;
    const W5In *f = in->field;
    if (!f || in->nfield != 3 || f[0].kind != W5I_NUMBERS || f[1].kind != W5I_NUMBERS || f[2].kind != W5I_NUMBERS || f[0].nw != 1 || (f[0].nk != 'b' && f[0].nk != 'u') || f[1].nk != 'u' || f[2].nk != 'u' || f[1].nw != f[2].nw
        || f[0].rows != n || f[1].rows != n || f[2].rows != n)
        return bld_fail(b, "column '%.*s': fractions have three parts for every row: neg (bool), num and den (both u1, u2, u4 or u8)", cl, in->name);
    const int w = f[1].nw;
    const uint8_t *sv = sx_all(b, in);
    W5A neg = owned(b, n, 1, 'u'), num = owned(b, n, w, 'u'), den = owned(b, n, w, 'u');       /* all 0 */
    for (uint64_t r = 0; r < n; r++) {
        if (sv && !sv[r]) continue;
        const uint64_t x = get_u((const uint8_t *)f[1].values + r * (uint64_t)w, w), y = get_u((const uint8_t *)f[2].values + r * (uint64_t)w, w), g = sx_gcd(x, y);
        if (!y) return bld_fail(b, "column '%.*s', row %llu: a fraction with 0 below the line", cl, in->name, (unsigned long long)r);
        w5a_set(num, r, x / g); w5a_set(den, r, y / g);
        neg.p[r] = x && ((const uint8_t *)f[0].values)[r];
    }
    const uint32_t i = add_at(b, at, 0xB0u + (w == 1 ? 0 : w == 2 ? 1 : w == 4 ? 2 : 3), NULL, NULL, 0, NULL);
    valid_col(b, i, at->space, sv, n);
    uint32_t nl;
    const uint8_t *nm = kid(b, i, "neg", 3, &nl);
    add_data(b, nm, nl, 0x30, i, at->space, W5R_VALUES, neg);
    nm = kid(b, i, "num", 3, &nl);
    add_data(b, nm, nl, number_code('u', w), i, at->space, W5R_VALUES, num);
    nm = kid(b, i, "den", 3, &nl);
    add_data(b, nm, nl, number_code('u', w), i, at->space, W5R_VALUES, den);
    return (int)i;
}
static int bytes_col(W5B *b, const W5In *in, const At *at) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t n = in->rows;
    if (!in->nw) {
        for (uint64_t r = 0, a = 0; r < n; a = in->ends[r++]) if (in->ends[r] < a) return bld_fail(b, "column '%.*s': ends go back", cl, in->name);
        const uint32_t i = add_at(b, at, W5T_BYTES, NULL, NULL, 0, NULL);
        valid_col(b, i, at->space, in->valid, n);
        strings(b, i, at->space, in->bytes, in->ends, n, in->valid);
        return (int)i;
    }
    if (in->nw < 0 || in->nw > 1 << 24) return bld_fail(b, "column '%.*s': a row of bytes with one length has 1 to 16,777,216 of them", cl, in->name);
    const uint64_t w = (uint64_t)in->nw;
    const uint32_t dims[1] = {(uint32_t)w}, nd = w > 1;
    W5A x = owned(b, n * w, 1, 'u');
    for (uint64_t r = 0; r < n; r++) if (!in->valid || in->valid[r]) memcpy(x.p + r * w, (const uint8_t *)in->values + r * w, w);
    Kw kw = {0};
    kw.elem = 0x50; kw.has_elem = 1; kw.shape = dims; kw.nshape = nd; kw.has_shape = 1;
    if (w > 2 && n >= 64 && n < UINT32_MAX && !b->opt->safe) {              /* the same ones again and again: each once, and its number per row */
        W5Map m; w5map_init(&m);
        uint32_t *id = (uint32_t *)w5_alloc(n * 4);
        uint64_t r = 0;
        for (; r < n && m.n <= n / 2; r++) { id[r] = (uint32_t)w5map_put(&m, x.p + r * w, w, NULL); if (r == 4096 && m.n > 3500) break; }
        const uint64_t u = m.n;
        const int iw = u <= 256 ? 1 : u <= 65536 ? 2 : 4;
        if (r == n && u * w + n * (uint64_t)iw < n * w / 2) {
            const uint32_t i = add_at(b, at, W5T_BYTE, NULL, NULL, 0, &kw);
            valid_col(b, i, at->space, in->valid, n);
            W5A ix = owned(b, n, iw, 'u'), uq = owned(b, u * w, 1, 'u');
            for (uint64_t q = 0; q < n; q++) w5a_set(ix, q, id[q]);
            memcpy(uq.p, m.kb, u * w);
            free(id); w5map_free(&m);
            uint32_t nl;
            const uint8_t *nm = kid(b, i, "index", 5, &nl);
            add_data(b, nm, nl, (uint32_t)width_code(iw), i, at->space, W5R_INDEX, ix);
            nm = kid(b, i, "unique", 6, &nl);
            bld_add(b, nm, nl, W5T_BYTE, i, space_of(b, at->space, u), W5R_UNIQUE, &uq, dims, nd, &kw);
            return (int)i;
        }
        free(id); w5map_free(&m);
    }
    const uint32_t i = add_at(b, at, W5T_BYTE, &x, dims, nd, &kw);
    valid_col(b, i, at->space, in->valid, n);
    return (int)i;
}
static int enum_col(W5B *b, const W5In *in, const At *at) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t n = in->rows;
    const uint32_t m = in->nlevels;
    if (!m || !in->lends || (n && !in->codes)) return bld_fail(b, "column '%.*s': an enum needs its list of names", cl, in->name);
    uint64_t longest = 0;
    W5Map seen, num; w5map_init(&seen); w5map_init(&num);
    const char *no = NULL;
    for (uint32_t j = 0; j < m && !no; j++) {
        const uint64_t a = j ? in->lends[j - 1] : 0, len = in->lends[j] - a;
        int added = 0;
        if (in->lends[j] <= a || len > 65535 || !wj_utf8(in->lbytes + a, len)) { no = "a name of an enum is empty, too long or not UTF-8"; break; }
        w5map_put(&seen, in->lbytes + a, len, &added);
        if (!added) no = "a name of an enum stands twice in its list";
        if (in->numbers) { w5map_put(&num, &in->numbers[j], 8, &added); if (!added) no = "two names of an enum have one number"; }
        if (in->states && in->states[j] > 1) no = "a name of an enum is in use (0) or withdrawn (1)";
        if (len > longest) longest = len;
    }
    w5map_free(&seen); w5map_free(&num);
    if (no) return bld_fail(b, "column '%.*s': %s", cl, in->name, no);
    for (uint64_t r = 0; r < n; r++) {
        if (in->valid && !in->valid[r]) continue;
        if (in->codes[r] >= m) return bld_fail(b, "column '%.*s', row %llu: this is none of the %u names of the enum", cl, in->name, (unsigned long long)r, m);
        if (in->states && in->states[in->codes[r]] && !in->old_names) { const uint32_t c = in->codes[r]; const uint64_t a = c ? in->lends[c - 1] : 0; return bld_fail(b, "column '%.*s', row %llu: the name '%.*s' was withdrawn: new rows cannot have it", cl, in->name, (unsigned long long)r, (int)(in->lends[c] - a > 100 ? 100 : in->lends[c] - a), in->lbytes + a); }
    }
    const int lw = m <= 256 ? 1 : m <= 65536 ? 2 : 4;
    const uint8_t hd[4] = {in->numbers != NULL, (uint8_t)(longest < 256 ? 1 : 2), 0, 0};
    WJBuf t = {0};
    wjb_put(&t, "ENM5", 4); wjb_put(&t, hd, 4); wjb_put(&t, &m, 4);
    for (uint32_t j = 0; j < m; j++) {
        const uint64_t a = j ? in->lends[j - 1] : 0, len = in->lends[j] - a;
        const uint8_t st = in->states ? in->states[j] : 0;
        wjb_put(&t, &st, 1);
        if (in->numbers) wjb_put(&t, &in->numbers[j], 8);
        wjb_put(&t, &len, hd[1]); wjb_put(&t, in->lbytes + a, len);
    }
    wjb_put(&t, "enm5", 4);
    if (t.n > 1u << 28) { free(t.p); return bld_fail(b, "column '%.*s': the names of the enum are too long", cl, in->name); }
    Kw kw = {0};
    kw.elem = (uint32_t)width_code(lw); kw.has_elem = 1; kw.tail = (const uint8_t *)bld_keep(b, t.p); kw.tail_len = (uint32_t)t.n;
    W5A x = owned(b, n, lw, 'u');
    for (uint64_t r = 0; r < n; r++) w5a_set(x, r, in->valid && !in->valid[r] ? 0 : in->codes[r]);
    const uint32_t i = add_at(b, at, W5T_ENUM, &x, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, n);
    return (int)i;
}

/* ---------------------------------------------------------------- what a reader checks when a file is opened */

/* the names of an enum, from its settings. For levels() in read/read.c */
static int enum_levels(const uint8_t *b, uint32_t n, Levels *l, char *err, size_t errlen) {
    SX_NEED(n >= 16 && !memcmp(b, "ENM5", 4) && !memcmp(b + n - 4, "enm5", 4) && b[4] <= 1 && (b[5] == 1 || b[5] == 2) && !b[6] && !b[7], "bad table of an enum");
    const uint32_t m = (uint32_t)get_u(b + 8, 4), least = 1 + (b[4] ? 8 : 0) + b[5];
    SX_NEED(m && m <= (n - 16) / (least + 1), "bad table of an enum");
    uint8_t *lb = (uint8_t *)xmalloc(n), *ok = (uint8_t *)xmalloc(m), *state = (uint8_t *)xmalloc(m);
    uint64_t *le = (uint64_t *)xmalloc((uint64_t)m * 8), used = 0;
    int64_t *number = b[4] ? (int64_t *)xmalloc((uint64_t)m * 8) : NULL;
    W5Map seen, num; w5map_init(&seen); w5map_init(&num);
    uint32_t o = 12, j = 0;
    memset(ok, 1, m);
    for (; j < m; j++) {
        int one = 1, two = 1;
        if (o + least > n - 4) break;
        const uint32_t len = (uint32_t)get_u(b + o + least - b[5], b[5]);
        state[j] = b[o];
        if (number) { memcpy(&number[j], b + o + 1, 8); w5map_put(&num, &number[j], 8, &two); }
        o += least;
        if (!len || len > n - 4 - o || state[j] > 1 || !wj_utf8(b + o, len)) break;
        w5map_put(&seen, b + o, len, &one);
        if (!one || !two) break;
        memcpy(lb + used, b + o, len);
        o += len; le[j] = used += len;
    }
    w5map_free(&seen); w5map_free(&num);
    if (j < m || o != n - 4) { free(lb); free(ok); free(state); free(le); free(number); return rd_fail(err, errlen, "bad table of an enum"); }
    l->lb = lb; l->le = le; l->ok = ok; l->n = m; l->state = state; l->number = number; l->done = 1;
    return 0;
}
/* the part named so below a column, -1 */
static int sx_named(const W5R *r, uint32_t i, const char *name) {
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) { uint32_t nl; if (r->c[r->kids[q]].role != VALUES) continue; const uint8_t *l = label_of(r, r->kids[q], &nl); if (nl == strlen(name) && !memcmp(l, name, nl)) return (int)r->kids[q]; }
    return -1;
}
static int sx_name_cmp(const void *a, const void *b) { const Str *x = (const Str *)a, *y = (const Str *)b; const int c = memcmp(x->p, y->p, x->n < y->n ? x->n : y->n); return c ? c : (x->n > y->n) - (x->n < y->n); }
/* column i is a struct, a complex number or a fraction. valid and index were looked at by check_col */
static int struct_rules(W5R *r, uint32_t i, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    const uint32_t d = c->dtype;
    uint32_t parts = 0, tl;
    const uint8_t *t = tail_of(r, i, &tl);
    int index = 0, unique = -1;
    SX_NEED(!c->elem && !c->rank && !c->parts && !c->quality, "a struct with values of its own");
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        const V5Col *k = &r->c[r->kids[q]];
        if (k->role == VALUES) { SX_NEED(k->space == c->space, "a field of a struct in another row space"); parts++; }
        else if (k->role == INDEX) index = 1;
        else if (k->role == UNIQUE) unique = (int)r->kids[q];
        else SX_NEED(k->role == VALID && c->role != UNIQUE, "a part that a struct cannot have");
    }
    int deep = 0;
    for (uint32_t p = i; p != V5_NONE && deep <= SX_DEEP; p = r->c[p].parent) deep += W5T_IS_STRUCT(r->c[p].dtype) && r->c[p].role != UNIQUE;
    SX_NEED(deep <= SX_DEEP, "structs nested too deep");
    if (d != W5T_STRUCT) {
        SX_NEED(!tl && !index, "a complex number or a fraction with settings");
        const int cx = W5T_IS_COMPLEX(d), a = sx_named(r, i, cx ? "re" : "neg"), b = sx_named(r, i, cx ? "im" : "num"), e = cx ? b : sx_named(r, i, "den");
        SX_NEED(a >= 0 && b >= 0 && e >= 0 && parts == (cx ? 2u : 3u), "a complex number or a fraction without its parts");
        for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) if (r->c[r->kids[q]].role == VALUES) SX_NEED(rd_kid(r, r->kids[q], VALID) < 0, "a part of a number with nulls of its own");
        if (!cx) {
            const uint32_t w = d - 0xB0 + 0x50;
            SX_NEED(r->c[a].dtype == 0x30 && r->c[b].dtype == w && r->c[e].dtype == w && !r->c[a].rank && !r->c[b].rank && !r->c[e].rank, "a fraction with parts of another type");
            return 0;
        }
        const V5Col *x = &r->c[a], *y = &r->c[b];
        const uint32_t w = complex_elem(d);
        SX_NEED(x->dtype == y->dtype && x->elem == w && y->elem == w && (x->dtype == w ? !x->rank && !y->rank : x->dtype >= 0xE4 && x->dtype <= 0xE6), "a complex number with parts of another type");
        SX_NEED((rd_kid(r, (uint32_t)a, SHAPE) < 0) == (rd_kid(r, (uint32_t)b, SHAPE) < 0) && x->rank == y->rank && (!x->rank || rd_kid(r, (uint32_t)a, SHAPE) >= 0 || !memcmp(x->extra, y->extra, 4ull * x->rank)), "the parts of a complex number have different shapes");
        return 0;
    }
    WJDoc dd; wj_init(&dd);
    const int64_t m = meta(r, i, &dd), nm = m >= 0 ? meta_get(&dd, m, "name") : -1;
    WJBuf want = {0};
    const int named = nm >= 0 && dd.node[nm].t == WJ_STR && dd.node[nm].v.s.b;
    struct_tail(named ? dd.text + dd.node[nm].v.s.a : NULL, named ? (uint32_t)dd.node[nm].v.s.b : 0, &want);
    const int good = want.n == tl && !memcmp(want.p, t, tl);
    free(want.p); wj_free(&dd);
    SX_NEED(good, "a struct with settings that this program does not know");
    if (index) {
        const V5Col *u = &r->c[unique];
        uint32_t ul;
        const uint8_t *ut = tail_of(r, (uint32_t)unique, &ul);
        SX_NEED(!parts && c->role != UNIQUE && u->dtype == W5T_STRUCT && r->sp[u->space][0] == c->space && ul == tl && !memcmp(ut, t, tl), "bad index of a struct");
        return 0;
    }
    SX_NEED(parts && parts <= SX_FIELDS, "a struct without fields");
    Str *names = (Str *)xmalloc(parts * sizeof *names);
    uint32_t n = 0;
    int bad = 0;
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) if (r->c[r->kids[q]].role == VALUES) { names[n].p = label_of(r, r->kids[q], &names[n].n); bad |= !names[n].n || !wj_utf8(names[n].p, names[n].n); n++; }
    qsort(names, n, sizeof *names, sx_name_cmp);
    for (uint32_t q = 1; q < n; q++) bad |= !sx_name_cmp(&names[q - 1], &names[q]);
    free(names);
    SX_NEED(!bad, "a struct with bad names of fields");
    return 0;
}

/* ---------------------------------------------------------------- rows here and there */

#define SX_NEAR 4096                                                 /* a gap up to here is read as well */
/* rows idx[0 .. n) of stored column i */
static int struct_take(W5R *r, uint32_t i, const uint64_t *idx, uint64_t n, W5Val *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    for (uint64_t q = 0; q < n; q++) if (idx[q] >= r->c[i].rows) return rd_fail(err, errlen, "an index is out of range");
    if (!n) return rd_values(r, i, 0, 0, o, err, errlen);
    uint64_t *ids, *back, m = rd_distinct(idx, n, &ids, &back), nr = 0;
    uint64_t *a = (uint64_t *)xmalloc(m * 8 + 8), *e = (uint64_t *)xmalloc(m * 8 + 8);
    uint32_t *in = (uint32_t *)xmalloc(m * 4 + 4);
    for (uint64_t q = 0; q < m; q++) {
        if (!nr || ids[q] > e[nr - 1] + SX_NEAR) { a[nr] = ids[q]; nr++; }
        e[nr - 1] = ids[q] + 1; in[q] = (uint32_t)(nr - 1);
    }
    W5Val *v = (W5Val *)xcalloc(nr * sizeof *v);
    int rc = nr > UINT32_MAX ? rd_fail(err, errlen, "too many rows") : 0;
    for (uint64_t q = 0; q < nr && !rc; q++) rc = rd_values(r, i, a[q], e[q] - a[q], &v[q], err, errlen);
    if (!rc) {
        VPick *p = (VPick *)xmalloc(n * sizeof *p);
        for (uint64_t q = 0; q < n; q++) p[q] = (VPick){in[back[q]], ids[back[q]] - a[in[back[q]]], 1};
        rc = vgather(v, (uint32_t)nr, p, n, o, err, errlen);
        free(p);
    }
    for (uint64_t q = 0; q < nr; q++) w5v_free(&v[q]);
    free(v); free(a); free(e); free(in); free(ids); free(back);
    return rc;
}

/* ---------------------------------------------------------------- as JSON */

typedef struct { W5Val v; uint64_t at; const uint8_t *name; uint32_t nl; } SxField;
/* one row of a field; arrays with a shape per row are walked along (at: elements so far) */
static int sx_json(SxField *f, uint64_t q, WJBuf *o) {
    const W5Val *v = &f->v;
    if (v->kind != W5V_ARRAY || v->fixed) return w5v_json(v, q, 0, o);
    if (v->valid && !v->valid[q]) { wjb_put(o, "null", 4); return 0; }
    W5Val one = *v;
    uint64_t m = 1;
    for (uint32_t j = 0; j < v->ndim; j++) m *= v->shapes[q * v->ndim + j];
    one.rows = 1; one.valid = NULL; one.data = v->data + f->at * (uint64_t)v->w; one.shapes = v->shapes + q * v->ndim;
    f->at += m;
    return w5v_json(&one, 0, 0, o);
}
static int struct_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    const uint32_t d = r->c[i].dtype;
    const int x = rd_kid(r, i, INDEX), from = x < 0 ? (int)i : rd_kid(r, i, UNIQUE);
    uint64_t *idx = NULL;
    uint32_t nf = 0;
    int rc = 0;
    if (x >= 0) {
        if (!(idx = numbers_of(r, (uint32_t)x, start, count, err, errlen))) return -1;
        if (count && !r->c[from].rows) {                               /* nobody is there: all are null */
            for (uint64_t q = 0; q < count; q++) if (!o->valid || o->valid[q]) { free(idx); return rd_fail(err, errlen, "an index is out of range"); }
            free(idx);
            o->kind = W5V_BYTES; o->json = 1; o->ends = (uint64_t *)xcalloc(count * 8 + 8); o->bytes = (uint8_t *)xmalloc(1);
            return 0;
        }
    }
    const uint32_t nk = r->kstart[from + 1] - r->kstart[from];
    SxField *f = (SxField *)xcalloc((nk + 1) * sizeof *f);
    for (uint32_t q = 0; q < nk && !rc; q++) {
        const uint32_t j = r->kids[r->kstart[from] + q];
        if (r->c[j].role != VALUES) continue;
        f[nf].name = label_of(r, j, &f[nf].nl);
        rc = idx ? struct_take(r, j, idx, count, &f[nf].v, err, errlen) : rd_values(r, j, start, count, &f[nf].v, err, errlen);
        nf++;
    }
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)xmalloc(count * 8 + 8);
    for (uint64_t q = 0; q < count && !rc; ends[q++] = out.n) {
        if (o->valid && !o->valid[q]) continue;
        if (W5T_IS_FRACTION(d)) {
            uint64_t p[3];
            for (int z = 0; z < 3; z++) p[z] = get_u(f[z].v.data + q * (uint64_t)f[z].v.w, f[z].v.w);
            char t[64];
            const int l = p[2] == 1 ? snprintf(t, sizeof t, "\"%s%llu\"", p[0] ? "-" : "", (unsigned long long)p[1]) : snprintf(t, sizeof t, "\"%s%llu/%llu\"", p[0] ? "-" : "", (unsigned long long)p[1], (unsigned long long)p[2]);
            if (!p[2]) rc = rd_fail(err, errlen, "a fraction with 0 below the line");
            wjb_put(&out, t, (uint64_t)l);
            continue;
        }
        wjb_put(&out, "{", 1);
        for (uint32_t z = 0; z < nf && !rc; z++) {
            if (z) wjb_put(&out, ", ", 2);
            wj_quote(f[z].name, f[z].nl, 0, &out); wjb_put(&out, ": ", 2);
            if (sx_json(&f[z], q, &out)) rc = rd_fail(err, errlen, "a value JSON cannot hold");
        }
        wjb_put(&out, "}", 1);
    }
    for (uint32_t q = 0; q < nf; q++) w5v_free(&f[q].v);
    free(f); free(idx);
    if (rc) { free(out.p); free(ends); return -1; }
    o->kind = W5V_BYTES; o->json = 1; o->rows = count; o->ends = ends; o->bytes = out.p ? out.p : (uint8_t *)xmalloc(1);
    return 0;
}

/* ---------------------------------------------------------------- one part as a column: place.x, line.from.y, z.re, price.den */

/* the stored column below i with this path, -1 */
static int struct_sub(const W5R *r, uint32_t i, const uint8_t *path, uint32_t n) {
    if (!W5T_IS_STRUCT(r->c[i].dtype)) return -1;
    if (rd_kid(r, i, INDEX) >= 0) i = (uint32_t)rd_kid(r, i, UNIQUE);
    int long_ = -1;
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        const uint32_t k = r->kids[q];
        uint32_t nl;
        if (r->c[k].role != VALUES) continue;
        const uint8_t *l = label_of(r, k, &nl);
        if (nl > n || memcmp(l, path, nl)) continue;
        if (nl == n) return (int)k;
        if (path[nl] == '.' && long_ < 0) long_ = struct_sub(r, k, path + nl + 1, n - nl - 1);      /* at most SX_DEEP deep */
    }
    return long_;
}
/* where rows [start, start + count) of column top stand in column i below it. *idx NULL: at the same place. *ok NULL: nothing above is null; else 0 where it is, and idx 0 there */
static int struct_way(W5R *r, uint32_t top, uint32_t i, uint64_t start, uint64_t count, uint64_t **idx, uint8_t **ok, char *err, size_t errlen) {
    uint32_t way[2 * SX_DEEP + 4], n = 0;
    *idx = NULL; *ok = NULL;
    for (uint32_t j = i;; j = r->c[j].parent) { if (n == sizeof way / sizeof *way) return rd_fail(err, errlen, "structs nested too deep"); way[n++] = j; if (j == top) break; }
    while (--n) {
        const uint32_t c = way[n];
        const int v = rd_kid(r, c, VALID), x = r->c[way[n - 1]].role == UNIQUE ? rd_kid(r, c, INDEX) : -1;
        for (int z = 0; z < 2; z++) {                                  /* what is null, then where the others are */
            const int k = z ? x : v;
            if (k < 0) continue;
            W5Val u;
            if (*idx ? struct_take(r, (uint32_t)k, *idx, count, &u, err, errlen) : rd_values(r, (uint32_t)k, start, count, &u, err, errlen)) goto bad;
            if (z) {
                if (!*idx) *idx = (uint64_t *)xmalloc(count * 8 + 8);
                for (uint64_t q = 0; q < count; q++) (*idx)[q] = *ok && !(*ok)[q] ? 0 : get_u(u.data + q * (uint64_t)u.w, u.w);
            } else {
                if (!*ok) { *ok = (uint8_t *)xmalloc(count + 1); memset(*ok, 1, count); }
                for (uint64_t q = 0; q < count; q++) (*ok)[q] &= u.data[q] == 1;
            }
            w5v_free(&u);
        }
    }
    return 0;
bad:
    free(*idx); free(*ok); *idx = NULL; *ok = NULL;
    return -1;
}
/* n nulls of the type of v */
static void sx_none(const W5Val *v, uint64_t n, W5Val *o) {
    *o = *v;
    o->rows = n; o->bytes = NULL; o->ends = NULL; o->shapes = NULL; o->formats = NULL; o->video = o->audio = NULL;
    o->valid = (uint8_t *)xcalloc(n + 1);
    o->data = NULL;
    if (v->kind == W5V_BYTES) { o->ends = (uint64_t *)xcalloc(n * 8 + 8); o->bytes = (uint8_t *)xmalloc(1); if (v->formats) o->formats = (uint8_t *)xcalloc(n + 1); }
    else if (v->kind == W5V_ARRAY) { o->fixed = 0; o->shapes = (uint32_t *)xcalloc(n * v->ndim * 4 + 4); o->data = (uint8_t *)xmalloc(1); }
    else if (v->kind == W5V_CLIPS) { o->video = (W5Val *)xcalloc(sizeof *o); o->audio = (W5Val *)xcalloc(sizeof *o); sx_none(v->video, n, o->video); sx_none(v->audio, n, o->audio); }
    else o->data = (uint8_t *)xcalloc(n * 8 + 8);
    if (v->kind == W5V_DATETIME) { free(o->valid); o->valid = NULL; for (uint64_t q = 0; q < n; q++) { const int64_t t = INT64_MIN; memcpy(o->data + 8 * q, &t, 8); } }
}
static int struct_sub_values(W5R *r, uint32_t top, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    uint64_t *idx; uint8_t *ok;
    memset(o, 0, sizeof *o);
    if (start > r->c[top].rows || count > r->c[top].rows - start) return rd_fail(err, errlen, "rows out of range");
    if (struct_way(r, top, i, start, count, &idx, &ok, err, errlen)) return -1;
    int rc = 0;
    if (idx && count && !r->c[i].rows) {
        W5Val z;
        rc = rd_values(r, i, 0, 0, &z, err, errlen);
        for (uint64_t q = 0; q < count && !rc; q++) if (!ok || ok[q]) rc = rd_fail(err, errlen, "an index is out of range");
        if (!rc) sx_none(&z, count, o);
        w5v_free(&z);
    } else {
        rc = idx ? struct_take(r, i, idx, count, o, err, errlen) : rd_values(r, i, start, count, o, err, errlen);
        if (!rc && ok && memchr(ok, 0, count)) {
            if (o->kind == W5V_DATETIME) { for (uint64_t q = 0; q < count; q++) if (!ok[q]) { const int64_t t = INT64_MIN; memcpy(o->data + 8 * q, &t, 8); } }
            else if (o->valid) for (uint64_t q = 0; q < count; q++) o->valid[q] &= ok[q];
            else { o->valid = ok; ok = NULL; }
            for (int z = 0; o->kind == W5V_CLIPS && z < 2; z++) {
                W5Val *k = z ? o->audio : o->video;
                if (!k->valid) { k->valid = (uint8_t *)xmalloc(count + 1); memset(k->valid, 1, count); }
                for (uint64_t q = 0; q < count; q++) k->valid[q] &= o->valid[q];
            }
        }
    }
    free(idx); free(ok);
    if (rc) w5v_free(o);
    return rc;
}

/* ---------------------------------------------------------------- searches */

/* x'0a1b' -> its bytes. A ~ before the last quote (only in here): whatever begins with these */
static int bytes_literal(const uint8_t *s, uint64_t n, uint8_t **out, uint64_t *len, int *open) {
    *open = 0; *out = NULL;
    if (n < 3 || (s[0] != 'x' && s[0] != 'X') || s[1] != '\'' || s[n - 1] != '\'') return 0;
    s += 2; n -= 3;
    if (n && s[n - 1] == '~') { *open = 1; n--; }
    if (n % 2) return 0;
    uint8_t *o = (uint8_t *)xmalloc(n / 2 + 1);
    for (uint64_t k = 0; k < n; k++) {
        const int h = s[k] >= '0' && s[k] <= '9' ? s[k] - '0' : (s[k] | 32) >= 'a' && (s[k] | 32) <= 'f' ? (s[k] | 32) - 'a' + 10 : -1;
        if (h < 0) { free(o); return 0; }
        o[k / 2] = (uint8_t)(k % 2 ? o[k / 2] | h : h << 4);
    }
    *out = o; *len = n / 2;
    return 1;
}
typedef struct { int neg; uint64_t num, den; } SxFrac;                /* den 0: beyond every number, on that side */
/* 1/3, -7/2, 5, 0.125 */
static int fraction_literal(const uint8_t *s, uint64_t n, SxFrac *o) {
    uint64_t k = 0, v[2] = {0, 1};
    int part = 0, any = 0, dot = 0;
    o->neg = 0;
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') { s++; n -= 2; }
    if (k < n && (s[k] == '-' || s[k] == '+')) o->neg = s[k++] == '-';
    for (; k < n; k++) {
        if (s[k] >= '0' && s[k] <= '9') {
            if (__builtin_mul_overflow(v[part], 10, &v[part]) || __builtin_add_overflow(v[part], (uint64_t)(s[k] - '0'), &v[part])) return 0;
            if (dot && __builtin_mul_overflow(v[1], 10, &v[1])) return 0;
            any = 1;
        } else if (s[k] == '/' && any && !part && !dot) { part = 1; v[1] = 0; any = 0; }
        else if (s[k] == '.' && !dot && !part) dot = 1;
        else return 0;
    }
    if (!any || (!v[1] && v[0] != 1)) return 0;                       /* 1/0 and -1/0: the open ends of a search */
    const uint64_t g = sx_gcd(v[0], v[1]);
    o->num = v[0] / g; o->den = v[1] / g;
    if (!o->num) o->neg = 0;
    return 1;
}
static int fraction_cmp(const SxFrac *a, const SxFrac *b) {
    if (a->neg != b->neg) return a->neg ? -1 : 1;
    const unsigned __int128 x = (unsigned __int128)a->num * b->den, y = (unsigned __int128)b->num * a->den;
    const int c = !a->den && !b->den ? 0 : (x > y) - (x < y);
    return a->neg ? -c : c;
}
/* 1.5-2i, 3, -i, {"re": 1.5, "im": -2} */
static int complex_literal(const uint8_t *s, uint64_t n, long double o[2]) {
    char t[160];
    o[0] = o[1] = 0;
    if (!n || n >= sizeof t) return 0;
    if (s[0] == '{') {
        WJDoc d; wj_init(&d);
        const int64_t m = wj_parse(&d, s, n), a = m >= 0 && d.node[m].t == WJ_OBJ ? meta_get(&d, m, "re") : -1, b = a >= 0 ? meta_get(&d, m, "im") : -1;
        int good = a >= 0 && b >= 0;
        for (int z = 0; good && z < 2; z++) { const WJNode *q = &d.node[z ? b : a]; if (q->t == WJ_INT) o[z] = (long double)q->v.i; else if (q->t == WJ_FLOAT) o[z] = q->v.f; else good = 0; }
        wj_free(&d);
        return good;
    }
    memcpy(t, s, n); t[n] = 0;
    char *p = t, *e;
    int seen = 0;
    while (*p) {
        const char *was = p;
        long double v = strtold(p, &e);
        if (e == p) {                                                  /* i, +i, -i */
            const int neg = *p == '-';
            if (*p == '-' || *p == '+') p++;
            if (*p != 'i' && *p != 'j') return 0;
            v = neg ? -1 : 1; e = p;
        }
        if (was != t && *was != '+' && *was != '-') return 0;
        const int im = *e == 'i' || *e == 'j';
        if (seen & (1 << im)) return 0;
        seen |= 1 << im; o[im] = v; p = e + im;
    }
    return seen != 0;
}
static long double sx_number(const uint8_t *p, char k, int w) {
    if (k == 'f') return get_f(p, w);
    if (k == 'i') return (long double)get_i(p, w);
    return (long double)get_u(p, w);
}
/* rows of column i, of one of these types, with low <= value <= high */
static int struct_find(W5R *r, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    const uint32_t d = r->c[i].dtype;
    const uint64_t total = r->c[i].rows;
    const int exact = ll == hl && !memcmp(low, high, ll);
    uint8_t *lb = NULL, *hb = NULL, *hit = NULL;
    uint64_t ln = 0, hn = 0, *got = NULL, ng = 0, cap = 0;
    int lo_open = 0, hi_open = 0, rc = -1, re = -1, im = -1;
    SxFrac lf = {0}, hf = {0};
    long double z[2] = {0, 0};
    *rows = NULL; *n = 0;
    if (d == W5T_STRUCT) return rd_fail(err, errlen, "a struct has no order and no single value: name one of its fields, as in place.x");
    if (d == W5T_BYTE || d == W5T_BYTES) {
        if (!bytes_literal(low, ll, &lb, &ln, &lo_open) || !bytes_literal(high, hl, &hb, &hn, &hi_open)) { rd_fail(err, errlen, "bytes are written as x'0a1b'"); goto out; }
    } else if (W5T_IS_FRACTION(d)) {
        if (!fraction_literal(low, ll, &lf) || !fraction_literal(high, hl, &hf)) return rd_fail(err, errlen, "not a fraction: 1/3, -7/2, 5 or 0.125, each number below 2^64");
    } else if (W5T_IS_COMPLEX(d)) {
        if (!exact) return rd_fail(err, errlen, "complex numbers have no order: ask for one part, as in z.re");
        if (!complex_literal(low, ll, z)) return rd_fail(err, errlen, "not a complex number: 1.5-2i");
        re = sx_named(r, i, "re"); im = sx_named(r, i, "im");
        if (r->c[re].dtype >= 0xE0) return rd_fail(err, errlen, "find does not take a column of arrays");
    } else {                                                           /* enum: by its own numbers, else by the list */
        const uint8_t *nb, *ok; const uint64_t *le; uint32_t m, a = UINT32_MAX, b = UINT32_MAX;
        if (w5r_levels(r, i, &nb, &le, &ok, &m, err, errlen)) return -1;
        if (ll && !low[0]) {                                           /* enum_ask knows the codes */
            hit = (uint8_t *)xcalloc(m + 1ull);
            memcpy(hit, low + 1, ll - 1 < m ? ll - 1 : m);
            goto look;
        }
        const int64_t *no = r->lv[i].number;
        const int below = !ll, above = hl == 1 && high[0] == 0xFF;
        for (uint32_t q = 0; q < m; q++) {
            const uint64_t s = q ? le[q - 1] : 0, len = le[q] - s;
            if (len == ll && !memcmp(nb + s, low, ll)) a = q;
            if (len == hl && !memcmp(nb + s, high, hl)) b = q;
        }
        if ((a == UINT32_MAX && !below) || (b == UINT32_MAX && !above)) return exact ? 0 : rd_fail(err, errlen, "the enum has no such name");
        hit = (uint8_t *)xmalloc(m);
        for (uint32_t q = 0; q < m; q++) hit[q] = (below || (no ? no[q] >= no[a] : q >= a)) && (above || (no ? no[q] <= no[b] : q <= b));
    }
look:
    for (uint64_t at = 0; at < total; at += 65536) {
        const uint64_t m = total - at < 65536 ? total - at : 65536;
        W5Val v[3] = {{0}, {0}, {0}};
        uint8_t *valid = NULL;
        int bad = 0;
        if (W5T_IS_FRACTION(d) || re >= 0) {
            static const char *const part[3] = {"neg", "num", "den"};
            valid = valid_of(r, i, at, m, err, errlen, &bad);
            for (int q = 0; q < (re >= 0 ? 2 : 3) && !bad; q++) bad = rd_values(r, (uint32_t)(re >= 0 ? (q ? im : re) : sx_named(r, i, part[q])), at, m, &v[q], err, errlen);
        } else { bad = rd_values(r, i, at, m, &v[0], err, errlen); if (!bad) { valid = v[0].valid; v[0].valid = NULL; } }
        if (!bad && ng + m > cap) { cap = (ng + m) * 2; got = (uint64_t *)xrealloc(got, cap * 8); }
        for (uint64_t q = 0; q < m && !bad; q++) {
            int is;
            if (valid && !valid[q]) continue;
            if (hit) { uint32_t c; memcpy(&c, v[0].data + 4 * q, 4); is = hit[c]; }
            else if (re >= 0) is = sx_number(v[0].data + q * (uint64_t)v[0].w, v[0].k, v[0].w) == z[0] && sx_number(v[1].data + q * (uint64_t)v[1].w, v[1].k, v[1].w) == z[1];
            else if (W5T_IS_FRACTION(d)) {
                const int w = v[1].w;
                const SxFrac f = {v[0].data[q], get_u(v[1].data + q * (uint64_t)w, w), get_u(v[2].data + q * (uint64_t)w, w)};
                if (!f.den) { bad = rd_fail(err, errlen, "a fraction with 0 below the line"); break; }
                is = fraction_cmp(&lf, &f) <= 0 && fraction_cmp(&f, &hf) <= 0;
            } else {
                const uint64_t a = q ? v[0].ends[q - 1] : 0, len = v[0].ends[q] - a;
                const uint8_t *p = v[0].bytes + a;
                is = bytes_cmp(lb, ln, p, len) <= 0 && ((hi_open && (!hn || (len >= hn && !memcmp(p, hb, hn)))) || bytes_cmp(p, len, hb, hn) <= 0);
            }
            if (is) got[ng++] = at + q;
        }
        free(valid);
        for (int q = 0; q < 3; q++) w5v_free(&v[q]);
        if (bad) goto out;
    }
    *rows = got; *n = ng; got = NULL;
    rc = 0;
out:
    free(lb); free(hb); free(hit); free(got);
    return rc;
}
/* the same in one part (stored column i) of column top, for all rows of top */
static int struct_sub_find(W5R *r, uint32_t top, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    uint64_t *idx, *got = NULL, ng = 0, m = 0;
    uint8_t *ok;
    const uint64_t total = r->c[top].rows;
    *rows = NULL; *n = 0;
    if (find_at(r, W5_NONE, i, low, ll, high, hl, &got, &ng, err, errlen)) return -1;
    if (!ng) { free(got); return 0; }
    if (struct_way(r, top, i, 0, total, &idx, &ok, err, errlen)) { free(got); return -1; }
    if (!idx) { for (uint64_t q = 0; q < ng; q++) if (!ok || ok[got[q]]) got[m++] = got[q]; }
    else {
        const uint64_t u = r->c[i].rows;
        uint8_t *in = (uint8_t *)xcalloc(u + 1);
        for (uint64_t q = 0; q < ng; q++) in[got[q]] = 1;
        got = (uint64_t *)xrealloc(got, total * 8 + 8);
        for (uint64_t q = 0; q < total; q++) if ((!ok || ok[q]) && idx[q] < u && in[idx[q]]) got[m++] = q;
        free(in);
    }
    free(idx); free(ok);
    *rows = got; *n = m;
    return 0;
}

/* ---------------------------------------------------------------- verify */

/* 1: nothing but zeros, or nothing at all, where ok is 0 */
static int sx_empty(const W5Val *v, const uint8_t *ok) {
    for (uint64_t q = 0; q < v->rows; q++) {
        if (ok[q]) continue;
        if (v->valid && v->valid[q]) return 0;
        if (v->kind == W5V_BYTES) {
            const uint64_t a = q ? v->ends[q - 1] : 0;
            if (v->dtype == W5T_BYTE ? !zero(v->bytes + a, v->ends[q] - a) : v->ends[q] != a) return 0;
        } else if (v->kind == W5V_ARRAY) {
            uint64_t w = (uint64_t)v->w;
            if (v->fixed) { for (uint32_t j = 0; j < v->ndim; j++) w *= v->shape[j]; if (!zero(v->data + q * w, w)) return 0; }
            else for (uint32_t j = 0; j < v->ndim; j++) if (v->shapes[q * v->ndim + j]) return 0;
        } else if (v->kind != W5V_CLIPS && !zero(v->data + q * (uint64_t)v->w, (uint64_t)v->w)) return 0;
    }
    return 1;
}
static int structs_verify(W5R *r, char *err, size_t errlen) {
    for (uint32_t i = 0; i < r->ncol; i++) {
        const uint32_t d = r->c[i].dtype;
        const uint64_t rows = r->c[i].rows;
        if (d == W5T_ENUM) { if (levels(r, i, err, errlen)) return -1; continue; }
        if (!W5T_IS_STRUCT(d)) continue;
        const int x = rd_kid(r, i, INDEX), u = x < 0 ? -1 : rd_kid(r, i, UNIQUE);
        uint32_t top = i;                                              /* the outermost struct in the same rows: nulls come from there */
        while (r->c[top].parent != V5_NONE && r->c[top].role == VALUES && W5T_IS_STRUCT(r->c[r->c[top].parent].dtype)) top = r->c[top].parent;
        uint64_t nulls = 0;
        for (uint64_t at = 0; at < rows; at += 65536) {
            const uint64_t n = rows - at < 65536 ? rows - at : 65536;
            uint64_t *idx; uint8_t *ok, *own; int bad;
            if (struct_way(r, top, i, at, n, &idx, &ok, err, errlen)) return -1;
            free(idx);
            own = valid_of(r, i, at, n, err, errlen, &bad);
            for (uint64_t q = 0; own && q < n; q++) { nulls += !own[q]; if (ok && !ok[q] && own[q]) bad = rd_fail(err, errlen, "a struct below a null one is not null"); if (ok) own[q] &= ok[q]; }
            if (own) { free(ok); ok = own; }
            W5Val v[3] = {{0}, {0}, {0}};
            if (!bad && x >= 0) {
                uint64_t *id = numbers_of(r, (uint32_t)x, at, n, err, errlen);
                bad = !id;
                for (uint64_t q = 0; q < n && !bad; q++) if (ok && !ok[q] ? id[q] != 0 : id[q] >= r->c[u].rows) bad = rd_fail(err, errlen, "bad index of a struct");
                free(id);
            }
            if (!bad && W5T_IS_FRACTION(d)) {
                static const char *const part[3] = {"neg", "num", "den"};
                for (int z = 0; z < 3 && !bad; z++) bad = rd_values(r, (uint32_t)sx_named(r, i, part[z]), at, n, &v[z], err, errlen);
                for (uint64_t q = 0; q < n && !bad; q++) {
                    const uint64_t a = get_u(v[1].data + q * (uint64_t)v[1].w, v[1].w), b = get_u(v[2].data + q * (uint64_t)v[2].w, v[2].w);
                    if (ok && !ok[q] ? a || b || v[0].data[q] : !b || sx_gcd(a, b) != 1 || (!a && v[0].data[q])) bad = rd_fail(err, errlen, "a fraction that is not reduced");
                }
            } else if (!bad && ok) for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1] && !bad; q++) {
                const uint32_t k = r->kids[q], kd = r->c[k].dtype;
                if (r->c[k].role != VALUES || W5T_IS_STRUCT(kd) || (kd >= W5T_JSON && kd <= W5T_CODE)) continue;      /* they are looked at themselves, or have no children under a null (trees_verify and the others) */
                bad = rd_values(r, k, at, n, &v[0], err, errlen);
                if (!bad && !sx_empty(&v[0], ok)) bad = rd_fail(err, errlen, "a field has a value where its struct is null");
                w5v_free(&v[0]);
            }
            for (int z = 0; z < 3; z++) w5v_free(&v[z]);
            free(ok);
            if (bad) return -1;
        }
        if (nulls != r->c[i].nulls) return rd_fail(err, errlen, "wrong null count of a struct");
    }
    return 0;
}

/* ---------------------------------------------------------------- when a table is changed or written again (nested.c) */

static int sx_kind(uint32_t d) { return d == W5T_STRUCT ? W5I_STRUCT : W5T_IS_COMPLEX(d) ? W5I_COMPLEX : W5I_FRACTION; }
static int struct_in(W5R *r, uint32_t i, uint64_t at, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const int x = rd_kid(r, i, INDEX);
    int bad;
    o->kind = sx_kind(r->c[i].dtype); o->rows = n;
    uint8_t *v = valid_of(r, i, at, n, err, errlen, &bad);
    if (bad) return -1;
    if (v) { o->valid = (const uint8_t *)kdup(k, v, n); free(v); }
    if (o->kind == W5I_STRUCT) {
        WJDoc d; wj_init(&d);
        const int64_t m = meta(r, i, &d), nm = m >= 0 ? meta_get(&d, m, "name") : -1;
        if (nm >= 0 && d.node[nm].t == WJ_STR) { o->sname_len = (uint32_t)d.node[nm].v.s.b; o->sname = (const uint8_t *)kdup(k, d.text + d.node[nm].v.s.a, o->sname_len); }
        wj_free(&d);
    }
    if (x < 0) return fields_in(r, (int)i, at, n, NULL, &o->field, &o->nfield, k, err, errlen);
    const uint32_t u = (uint32_t)rd_kid(r, i, UNIQUE);
    uint64_t *idx = numbers_of(r, (uint32_t)x, at, n, err, errlen), lo = UINT64_MAX, hi = 0;
    if (!idx) return -1;
    for (uint64_t q = 0; q < n; q++) { if (idx[q] < lo) lo = idx[q]; if (idx[q] > hi) hi = idx[q]; }
    if (!n) lo = 0;
    const W5In *f; uint32_t nf;
    if (n && !r->c[u].rows) bad = fields_in(r, (int)u, 0, 0, NULL, &f, &nf, k, err, errlen);
    else bad = n && hi >= r->c[u].rows ? edit_fail(err, errlen, "an index is out of range") : fields_in(r, (int)u, lo, n ? hi - lo + 1 : 0, NULL, &f, &nf, k, err, errlen);
    W5In *g = (W5In *)kalloc(k, (bad ? 0 : nf) * sizeof *g + 1);
    for (uint64_t q = 0; q < n; q++) idx[q] -= lo;
    for (uint32_t q = 0; !bad && q < nf; q++) bad = n && !r->c[u].rows ? null_rows(&f[q], n, &g[q], k, err, errlen) : in_pick(&f[q], idx, n, &g[q], k, err, errlen);
    free(idx);
    o->field = g; o->nfield = bad ? 0 : nf;
    return bad ? -1 : 0;
}
/* rows of a struct, a complex number or a fraction. in_pick (write/build.c) did valid */
static int struct_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    W5In *f = (W5In *)kalloc(k, c->nfield * sizeof *f + 1);
    for (uint32_t q = 0; q < c->nfield; q++) if (in_pick(&c->field[q], o, n, &f[q], k, err, errlen)) return -1;
    out->field = f;
    return 0;
}
/* the names of two enums from the first place on: 0: one is the beginning of the other, or both are the same. states may differ: a name can be withdrawn */
static int enums_clash(const uint8_t *ab, const uint64_t *ae, const int64_t *an, uint32_t am, const uint8_t *bb, const uint64_t *be, const int64_t *bn, uint32_t bm) {
    const uint32_t m = am < bm ? am : bm;
    if (!an != !bn) return 1;
    for (uint32_t q = 0; q < m; q++) if (ae[q] != be[q] || (an && an[q] != bn[q])) return 1;
    return m && memcmp(ab, bb, ae[m - 1]);
}
/* rows of several enums one after the other: the longest list, and the newest word on what was withdrawn */
static int enum_join(const edit_Piece *p, uint32_t n, W5In *o, W5Keep *k, char *err, size_t errlen) {
    const W5In *top = p[0].c;
    uint64_t rows = 0, at = 0;
    for (uint32_t q = 0; q < n; q++) {
        const W5In *c = p[q].c;
        rows += p[q].b - p[q].a;
        if (enums_clash(top->lbytes, top->lends, top->numbers, top->nlevels, c->lbytes, c->lends, c->numbers, c->nlevels)) return edit_fail(err, errlen, "column '%.*s': the enum has other names than the column", (int)c->name_len, c->name);
        if (c->nlevels >= top->nlevels) top = c;
    }
    uint32_t *d = (uint32_t *)kalloc(k, rows * 4 + 4);
    for (uint32_t q = 0; q < n; q++) for (uint64_t r = p[q].a; r < p[q].b; r++) d[at++] = p[q].c->valid && !p[q].c->valid[r] ? 0 : p[q].c->codes[r];
    o->codes = d; o->lbytes = top->lbytes; o->lends = top->lends; o->nlevels = top->nlevels; o->states = top->states; o->numbers = top->numbers; o->old_names = 1;
    for (uint32_t q = 0; q < n; q++) {                                 /* withdrawn anywhere: withdrawn */
        const W5In *c = p[q].c;
        if (!c->states || c->states == o->states || !memchr(c->states, 1, c->nlevels)) continue;
        uint8_t *s = (uint8_t *)kalloc(k, top->nlevels);
        if (o->states) memcpy(s, o->states, top->nlevels); else memset(s, 0, top->nlevels);
        for (uint32_t j = 0; j < c->nlevels; j++) s[j] |= c->states[j];
        o->states = s;
    }
    return 0;
}
static const V5Col *sx_col(const W5R *r, uint32_t i) { return &r->c[i]; }
/* columns i and j of one kind, beside each other in one column of a table? For nested.c */
static int struct_fits(W5R *a, uint32_t i, W5R *b, uint32_t j, char *err, size_t errlen) {
    const uint32_t d = a->c[i].dtype;
    if (d == W5T_BYTE) {
        if (sx_col(a, i)->rank != sx_col(b, j)->rank || (sx_col(a, i)->rank && memcmp(a->c[i].extra, b->c[j].extra, 4))) return edit_fail(err, errlen, "the bytes of a row have another length than in the rows that are there");
        return 0;
    }
    if (d == W5T_ENUM) {
        if (levels(a, i, err, errlen) || levels(b, j, err, errlen)) return -1;
        const Levels *x = &a->lv[i], *y = &b->lv[j];
        return enums_clash(x->lb, x->le, x->number, x->n, y->lb, y->le, y->number, y->n) ? edit_fail(err, errlen, "the enum has other names, or in another order, than in the rows that are there") : 0;
    }
    if (!W5T_IS_STRUCT(d)) return 0;
    if (rd_kid(a, i, INDEX) >= 0) i = (uint32_t)rd_kid(a, i, UNIQUE);
    if (rd_kid(b, j, INDEX) >= 0) j = (uint32_t)rd_kid(b, j, UNIQUE);
    for (uint32_t q = b->kstart[j]; q < b->kstart[j + 1]; q++) for (uint32_t h = a->kstart[i]; h < a->kstart[i + 1]; h++) {
        const uint32_t y = b->kids[q], x = a->kids[h];
        uint32_t yl, xl;
        if (b->c[y].role != VALUES || a->c[x].role != VALUES) continue;
        const uint8_t *yn = label_of(b, y, &yl), *xn = label_of(a, x, &xl);
        if (xl == yl && !memcmp(xn, yn, xl) && columns_fit(a, x, b, y, err, errlen)) return -1;
    }
    return 0;
}
/* ---- enums of a whole table: the longest list has all names, for new ones only come at the end */

typedef struct { const Levels *top; uint8_t *gone; } EnumTop;        /* gone: per name, withdrawn anywhere; free() it */
static int enum_seen(EnumTop *t, W5R *r, uint32_t lc, const uint8_t *path, uint32_t pl, char *err, size_t errlen) {
    const uint32_t c = r->named[lc];
    const int i = pl ? struct_sub(r, c, path, pl) : (int)c;
    if (i < 0 || r->c[i].dtype != W5T_ENUM) return 0;
    if (levels(r, (uint32_t)i, err, errlen)) return -1;
    const Levels *l = &r->lv[i], *was = t->top;
    if (was && enums_clash(was->lb, was->le, was->number, was->n, l->lb, l->le, l->number, l->n)) return 0;      /* an older column of the same name */
    const uint32_t n = was && was->n > l->n ? was->n : l->n;
    t->gone = (uint8_t *)xrealloc(t->gone, n + 1ull);
    for (uint32_t q = was ? was->n : 0; q < n; q++) t->gone[q] = 0;
    for (uint32_t q = 0; q < l->n; q++) t->gone[q] |= l->state[q];
    if (!was || l->n >= was->n) t->top = l;
    return 0;
}
static int enum_top(W5Many *s, uint32_t c, const uint8_t *path, uint32_t pl, EnumTop *t, char *err, size_t errlen) {
    uint32_t nl;
    const uint8_t *nm = w5set_col_name(s, c, &nl);
    const uint32_t g = s->col_group[c];
    memset(t, 0, sizeof *t);
    for (uint32_t k = 0; g != OV_NOGROUP && k < s->gn[g]; k++) { W5R *r = w5set_at(s, g, k, err, errlen); if (!r || enum_seen(t, r, s->col_local[c], path, pl, err, errlen)) goto bad; }
    for (uint32_t k = 0; s->ov && k < s->ov->nx; k++) {
        const int64_t x = w5r_find_name(s->ov->xr[k], nm, nl);
        if (x >= 0 && enum_seen(t, s->ov->xr[k], (uint32_t)x, path, pl, err, errlen)) goto bad;
    }
    return 0;
bad:
    free(t->gone); memset(t, 0, sizeof *t);
    return -1;
}
/* which codes are meant by low <= name <= high: 0, then a byte for every code, which struct_find takes. 1; 0: none can be; -1 */
static int enum_ask(W5Many *s, uint32_t col, const SubCol *u, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, WJBuf *ask, char *err, size_t errlen) {
    EnumTop t;
    if (enum_top(s, col, u ? u->path : NULL, u ? u->plen : 0, &t, err, errlen)) return -1;
    const Levels *l = t.top;
    const int below = !ll, above = hl == 1 && high[0] == 0xFF, exact = ll == hl && !memcmp(low, high, ll);
    uint32_t a = UINT32_MAX, b = UINT32_MAX;
    free(t.gone);
    if (!l) return 0;
    for (uint32_t q = 0; q < l->n; q++) {
        const uint64_t at = q ? l->le[q - 1] : 0, len = l->le[q] - at;
        if (len == ll && !memcmp(l->lb + at, low, ll)) a = q;
        if (len == hl && !memcmp(l->lb + at, high, hl)) b = q;
    }
    if ((a == UINT32_MAX && !below) || (b == UINT32_MAX && !above)) return exact ? 0 : rd_fail(err, errlen, "the enum has no name '%.*s'", (int)((a == UINT32_MAX && !below ? ll : hl) > 100 ? 100 : (a == UINT32_MAX && !below ? ll : hl)), a == UINT32_MAX && !below ? low : high);
    wjb_put(ask, "", 1);
    for (uint32_t q = 0; q < l->n; q++) {
        const uint8_t hit = (below || (l->number ? l->number[q] >= l->number[a] : q >= a)) && (above || (l->number ? l->number[q] <= l->number[b] : q <= b));
        wjb_put(ask, &hit, 1);
    }
    return 1;
}
/* the whole list of names for rows that were read from some segments only; also inside structs */
static int enum_whole(W5Many *s, uint32_t c, const uint8_t *path, uint32_t pl, W5In *o, W5Keep *k, char *err, size_t errlen) {
    if (o->kind == W5I_STRUCT) {
        for (uint32_t q = 0; q < o->nfield; q++) {
            W5In *f = (W5In *)(uintptr_t)&o->field[q];                /* made by struct_in or joined: it can be written to */
            if (f->kind != W5I_STRUCT && f->kind != W5I_ENUM) continue;
            uint8_t *p = (uint8_t *)xmalloc((uint64_t)pl + f->name_len + 2);
            uint32_t n = pl;
            if (pl) { memcpy(p, path, pl); p[n++] = '.'; }
            memcpy(p + n, f->name, f->name_len);
            const int bad = enum_whole(s, c, p, n + f->name_len, f, k, err, errlen);
            free(p);
            if (bad) return -1;
        }
        return 0;
    }
    if (o->kind != W5I_ENUM) return 0;
    EnumTop t;
    if (enum_top(s, c, path, pl, &t, err, errlen)) return -1;
    if (t.top && t.top->n >= o->nlevels && !enums_clash(t.top->lb, t.top->le, t.top->number, t.top->n, o->lbytes, o->lends, o->numbers, o->nlevels)) {
        const Levels *l = t.top;
        o->nlevels = l->n; o->lbytes = (const uint8_t *)kdup(k, l->lb, l->le[l->n - 1]); o->lends = (const uint64_t *)kdup(k, l->le, l->n * 8ull);
        o->numbers = l->number ? (const int64_t *)kdup(k, l->number, l->n * 8ull) : NULL; o->states = (const uint8_t *)kdup(k, t.gone, l->n);
    }
    free(t.gone);
    return 0;
}
/* new rows for column c of s: an enum among them (also in a struct) may only have the names the column has, and none that was withdrawn. grow: longer lists and withdrawals are meant */
static int enum_new(W5Many *s, uint32_t c, const uint8_t *path, uint32_t pl, const W5In *in, int grow, char *err, size_t errlen) {
    if (in->kind == W5I_STRUCT) {
        for (uint32_t q = 0; q < in->nfield; q++) {
            const W5In *f = &in->field[q];
            if (f->kind != W5I_STRUCT && f->kind != W5I_ENUM) continue;
            uint8_t *p = (uint8_t *)xmalloc((uint64_t)pl + f->name_len + 2);
            uint32_t n = pl;
            if (pl) { memcpy(p, path, pl); p[n++] = '.'; }
            memcpy(p + n, f->name, f->name_len);
            const int bad = enum_new(s, c, p, n + f->name_len, f, grow, err, errlen);
            free(p);
            if (bad) return -1;
        }
        return 0;
    }
    if (in->kind != W5I_ENUM) return 0;
    EnumTop t;
    if (enum_top(s, c, path, pl, &t, err, errlen)) return -1;
    const Levels *x = t.top;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    int bad = 0;
    if (x && enums_clash(x->lb, x->le, x->number, x->n, in->lbytes, in->lends, in->numbers, in->nlevels)) bad = edit_fail(err, errlen, "column '%.*s': the enum has other names, or in another order, than the column", cl, in->name);
    else if (x && in->nlevels > x->n && !grow) bad = edit_fail(err, errlen, "column '%.*s': the enum has %u names and the column %u: names are only added on purpose (new_names)", cl, in->name, in->nlevels, x->n);
    else if (x && !grow && !in->old_names) for (uint64_t r = 0; r < in->rows && !bad; r++) if ((!in->valid || in->valid[r]) && in->codes[r] < x->n && t.gone[in->codes[r]]) bad = edit_fail(err, errlen, "column '%.*s', row %llu: this name was withdrawn: new rows cannot have it", cl, in->name, (unsigned long long)r);
    free(t.gone);
    return bad;
}
static int enums_new(W5Many *s, const W5In *in, uint32_t n, int grow, char *err, size_t errlen) {
    for (uint32_t k = 0; in && k < n; k++) {
        if (in[k].kind != W5I_ENUM && in[k].kind != W5I_STRUCT) continue;
        const int64_t c = w5set_find_name(s, in[k].name, in[k].name_len);
        if (c >= 0 && enum_new(s, (uint32_t)c, NULL, 0, &in[k], grow, err, errlen)) return -1;
    }
    return 0;
}

/* ---- place.x alone gets new values: the whole struct is written again in these rows */

/* new values v for rows at[0 .. n) of the part with this path in o, n0 rows of a struct. A struct that was null is there from now on, with nulls in its other fields */
static int lift_part(W5In *o, const uint8_t *path, uint32_t pl, const W5In *v, const uint64_t *at, W5Keep *k, char *err, size_t errlen) {
    const uint64_t n = o->rows;
    uint32_t hit = UINT32_MAX;
    for (uint32_t q = 0; q < o->nfield; q++) {
        const W5In *f = &o->field[q];
        if (f->name_len > pl || memcmp(f->name, path, f->name_len)) continue;
        if (f->name_len == pl) { hit = q; break; }
        if (path[f->name_len] == '.' && struct_kind(f->kind)) hit = q;
    }
    if (hit == UINT32_MAX) return edit_fail(err, errlen, "column '%.*s': the struct has no field '%.*s'", (int)(o->name_len > 200 ? 200 : o->name_len), o->name, (int)(pl > 200 ? 200 : pl), path);
    W5In *f = (W5In *)kdup(k, o->field, o->nfield * sizeof *f);
    uint8_t *was = NULL;
    if (sx_nulls(o->valid, n)) {
        uint8_t *now = (uint8_t *)kdup(k, o->valid, n);
        was = (uint8_t *)kdup(k, o->valid, n);
        for (uint64_t r = 0; r < v->rows; r++) now[at[r]] = 1;
        o->valid = now;
        for (uint32_t q = 0; q < o->nfield; q++) {
            if (f[q].kind == W5I_DATETIME) { int64_t *t = (int64_t *)kdup(k, f[q].values, n * 8); for (uint64_t r = 0; r < n; r++) if (!was[r]) t[r] = INT64_MIN; f[q].values = t; continue; }
            uint8_t *own = f[q].valid ? (uint8_t *)kdup(k, f[q].valid, n) : (uint8_t *)kalloc(k, n + 1);
            if (!f[q].valid) memset(own, 1, n);
            for (uint64_t r = 0; r < n; r++) own[r] &= was[r];
            if (f[q].kind == W5I_ARRAY || f[q].kind == W5I_CLIPS) return edit_fail(err, errlen, "column '%.*s': in a row where the struct is null, give the whole struct", (int)(o->name_len > 200 ? 200 : o->name_len), o->name);
            f[q].valid = own;
        }
    }
    o->field = f;
    if (f[hit].name_len < pl) return lift_part(&f[hit], path + f[hit].name_len + 1, pl - f[hit].name_len - 1, v, at, k, err, errlen);
    W5In all, mine = *v;
    uint64_t *pick = (uint64_t *)kalloc(k, n * 8 + 8);
    mine.name = f[hit].name; mine.name_len = f[hit].name_len;
    const edit_Piece p[2] = {{&f[hit], 0, n}, {&mine, 0, v->rows}};
    for (uint64_t r = 0; r < n; r++) pick[r] = r;
    for (uint64_t r = 0; r < v->rows; r++) pick[at[r]] = n + r;
    if (join_in(p, 2, &all, k, err, errlen) || in_pick(&all, pick, n, &f[hit], k, err, errlen)) return -1;
    f[hit].name = mine.name; f[hit].name_len = mine.name_len;
    return 0;
}
/* a change that names parts of structs -> one that has only columns. 0: there are none, 1: *o, -1 */
static int struct_lift(W5Many *s, const Change *c, Change *o, W5Keep *k, char *err, size_t errlen) {
    typedef struct { uint32_t part, set, col; const SubCol *u; } Sub;
    Sub *b = NULL;
    uint32_t nb = 0, np = 0, total = 0;
    for (uint32_t z = 0; z < c->nset; z++) total += c->set[z].nset;
    for (uint32_t z = 0; z < c->nset; z++) for (uint32_t q = 0; q < c->set[z].nset; q++) {
        const W5In *in = &c->set[z].set[q];
        const int64_t x = w5set_find_col(s, in->name, in->name_len);
        if (x < (int64_t)s->ncols) continue;
        uint32_t col = (uint32_t)x;
        const SubCol *u = sub_of(s, &col);
        if (!b) b = (Sub *)kalloc(k, total * sizeof *b);
        b[nb++] = (Sub){z, q, col, u};
    }
    if (!nb) return 0;
    SetPart *parts = (SetPart *)kalloc(k, (c->nset + nb) * sizeof *parts);
    for (uint32_t z = 0; z < c->nset; z++) {                          /* what names whole columns stays */
        W5In *keep = (W5In *)kalloc(k, c->set[z].nset * sizeof *keep + 1);
        uint32_t m = 0;
        for (uint32_t q = 0; q < c->set[z].nset; q++) {
            const W5In *in = &c->set[z].set[q];
            int mine = 0;
            for (uint32_t j = 0; j < nb; j++) {
                mine |= b[j].part == z && b[j].set == q;
                uint32_t nl; const uint8_t *nm = w5set_col_name(s, b[j].col, &nl);
                if (nl == in->name_len && !memcmp(nm, in->name, nl)) return edit_fail(err, errlen, "column '%.*s' and a part of it cannot get new values in one change", (int)(nl > 200 ? 200 : nl), nm);
            }
            if (!mine) keep[m++] = *in;
        }
        if (m) parts[np++] = (SetPart){c->set[z].pos, c->set[z].n, keep, m};
    }
    for (uint32_t j = 0; j < nb; j++) {
        uint32_t z = 0;
        uint64_t m = 0, n = 0;
        while (z < j && b[z].col != b[j].col) z++;
        if (z < j) continue;                                          /* that column is done */
        for (z = j; z < nb; z++) if (b[z].col == b[j].col) m += c->set[b[z].part].n;
        uint64_t *pos = (uint64_t *)kalloc(k, m * 8 + 8), *at = (uint64_t *)xmalloc(m * 8 + 8);
        m = 0;
        for (z = j; z < nb; z++) if (b[z].col == b[j].col) { memcpy(pos + m, c->set[b[z].part].pos, c->set[b[z].part].n * 8); m += c->set[b[z].part].n; }
        qsort(pos, m, 8, cmp_u64s);
        for (uint64_t r = 0; r < m; r++) if (!r || pos[r] != pos[n - 1]) pos[n++] = pos[r];
        W5In *all = (W5In *)kalloc(k, sizeof *all);
        int bad = native_in(s, b[j].col, pos, n, all, k, err, errlen);
        for (z = j; z < nb && !bad; z++) {
            if (b[z].col != b[j].col) continue;
            const SetPart *p = &c->set[b[z].part];
            for (uint64_t r = 0; r < p->n; r++) at[r] = (uint64_t)((const uint64_t *)bsearch(&p->pos[r], pos, n, 8, cmp_u64s) - pos);
            bad = lift_part(all, b[z].u->path, b[z].u->plen, &p->set[b[z].set], at, k, err, errlen);
        }
        free(at);
        if (!bad && sorted_by(s, all, 1) >= 0) bad = edit_fail(err, errlen, "the rows are sorted by '%.*s'; write the file again to change that column", (int)all->name_len, all->name);
        if (bad) return -1;
        parts[np++] = (SetPart){pos, n, all, 1};
    }
    *o = *c;
    o->set = parts; o->nset = np;
    return 1;
}
#undef SX_DEEP
#undef SX_NEED
#undef SX_NEAR
#undef SX_FIELDS
