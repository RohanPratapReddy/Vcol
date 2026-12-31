/* find.c: pages of a table that lies in many files (a dataset, a set of partitions): the rows that meet conditions, in the order of some columns.
 * The conditions are those of w5set_filter, file by file. Of the rows that fit only the keys of the order are kept, and of those no more than the page needs */

typedef struct { uint8_t t, sc; uint32_t n; union { int64_t i; double f; const uint8_t *p; } v; } FndCell;      /* as VCell, small */
typedef struct FndText { struct FndText *up; uint64_t n, cap; } FndText;      /* texts of the keys; the bytes stand behind it */
typedef struct { char **name; uint8_t *down; uint32_t n; } FndKeys;
typedef struct { FndCell *c; uint64_t *no, n, cap, most; uint32_t nk; const uint8_t *down; int full; FndText *text; WJBuf t; } FndSort;      /* no: the number of a row. most: so many are wanted. full: the last one is the worst that still counts */
enum { FND_WINDOW = 65536 };

/* "name, price desc, \"a, b\"": the first column decides, then the next one */
static void fnd_keys_free(FndKeys *k) { for (uint32_t q = 0; q < k->n; q++) free(k->name[q]); free(k->name); free(k->down); memset(k, 0, sizeof *k); }
static int fnd_keys(const char *s, FndKeys *k, char *err, size_t errlen) {
    memset(k, 0, sizeof *k);
    for (const char *p = s; p;) {
        WJBuf b = {0}; int down = 0, bad = 0;
        while (*p == ' ') p++;
        if (*p == '"') {
            for (p++; *p && (*p != '"' || p[1] == '"'); p++) { if (*p == '"') p++; wjb_put(&b, p, 1); }
            bad = *p != '"'; p += !bad;
            while (*p == ' ') p++;
            const size_t n = strcspn(p, ",");
            if (n >= 4 && !strncasecmp(p, "desc", 4)) { down = 1; p += 4; } else if (n >= 3 && !strncasecmp(p, "asc", 3)) p += 3;
            while (*p == ' ') p++;
            bad |= *p && *p != ',';
        } else {
            size_t n = strcspn(p, ","); const char *q = p; p += n;
            while (n && q[n - 1] == ' ') n--;
            if (n > 5 && q[n - 5] == ' ' && !strncasecmp(q + n - 4, "desc", 4)) { down = 1; n -= 5; } else if (n > 4 && q[n - 4] == ' ' && !strncasecmp(q + n - 3, "asc", 3)) n -= 4;
            while (n && q[n - 1] == ' ') n--;
            wjb_put(&b, q, n);
        }
        if (bad || !b.n) { free(b.p); fnd_keys_free(k); return vu_fail(err, errlen, VU_E_ARG, "the order: names of columns with commas between them, each with desc or without: \"name, price desc\""); }
        k->name = (char **)conv_xrealloc(k->name, (k->n + 1ull) * sizeof *k->name); k->down = (uint8_t *)conv_xrealloc(k->down, k->n + 1ull);
        k->down[k->n] = (uint8_t)down; k->name[k->n++] = vu_dup((const char *)b.p, b.n);
        free(b.p);
        p = *p == ',' ? p + 1 : NULL;
    }
    return VU_OK;
}

static int fnd_class(const FndCell *a) { return a->t == VC_BOOL ? 0 : a->t == VC_FLOAT ? a->v.f == a->v.f ? 1 : 2 : a->t == VC_DATE ? 3 : a->t == VC_TEXT ? 4 : 1; }      /* a number that is none (NaN) stands behind the others */
static VCell fnd_wide(const FndCell *a) { VCell o; memset(&o, 0, sizeof o); o.t = a->t; o.sc = a->sc; if (a->t == VC_FLOAT) o.f = a->v.f; else if (a->t == VC_TEXT) { o.p = a->v.p; o.n = a->n; } else o.i = a->v.i; return o; }
static int fnd_cmp1(const FndCell *a, const FndCell *b) {             /* nulls behind everything: with desc they come first, as in SQL */
    if (a->t == VC_NULL || b->t == VC_NULL) return (a->t == VC_NULL) - (b->t == VC_NULL);
    const int x = fnd_class(a), y = fnd_class(b);
    if (x != y) return x < y ? -1 : 1;
    if (x == 2) return 0;
    if (a->t == b->t && a->t == VC_INT) return a->v.i < b->v.i ? -1 : a->v.i > b->v.i;
    const VCell p = fnd_wide(a), q = fnd_wide(b); const int c = vc_cmp(&p, &q);
    return c == 2 ? 0 : c;
}
static int fnd_cmp(const FndSort *s, const FndCell *a, const FndCell *b) {
    for (uint32_t k = 0; k < s->nk; k++) { const int c = fnd_cmp1(&a[k], &b[k]); if (c) return s->down[k] ? -c : c; }
    return 0;
}
static const uint8_t *fnd_keep(FndText **t, const uint8_t *p, uint32_t n) {
    if (!*t || (*t)->cap - (*t)->n < n) { const uint64_t cap = n > 1u << 20 ? n : 1u << 20; FndText *x = (FndText *)edit_xmalloc(sizeof *x + (size_t)cap); *x = (FndText){*t, 0, cap}; *t = x; }
    uint8_t *to = (uint8_t *)(*t + 1) + (*t)->n;
    if (n) memcpy(to, p, n);
    (*t)->n += n;
    return to;
}
static void fnd_text_free(FndText *t) { while (t) { FndText *u = t->up; free(t); t = u; } }
static void fnd_free(FndSort *s) { free(s->c); free(s->no); free(s->t.p); fnd_text_free(s->text); memset(s, 0, sizeof *s); }
/* in order, equal ones as they came; what is behind `most` goes */
static void fnd_order(FndSort *s) {
    const uint64_t n = s->n; const uint32_t nk = s->nk;
    uint64_t *a = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8), *b = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8);
    for (uint64_t k = 0; k < n; k++) a[k] = k;
    for (uint64_t w = 1; w < n; w *= 2) {
        for (uint64_t x = 0; x < n; x += 2 * w) {
            const uint64_t m = x + w < n ? x + w : n, e = x + 2 * w < n ? x + 2 * w : n; uint64_t i = x, j = m, o = x;
            while (i < m && j < e) b[o++] = fnd_cmp(s, s->c + a[j] * nk, s->c + a[i] * nk) < 0 ? a[j++] : a[i++];
            while (i < m) b[o++] = a[i++];
            while (j < e) b[o++] = a[j++];
        }
        uint64_t *t = a; a = b; b = t;
    }
    const uint64_t keep = n < s->most ? n : s->most;
    FndCell *c = (FndCell *)edit_xmalloc((size_t)(keep + 1) * nk * sizeof *c); FndText *text = NULL;
    for (uint64_t k = 0; k < keep; k++) {
        b[k] = s->no[a[k]];
        for (uint32_t q = 0; q < nk; q++) { FndCell z = s->c[a[k] * nk + q]; if (z.t == VC_TEXT) z.v.p = fnd_keep(&text, z.v.p, z.n); c[k * nk + q] = z; }
    }
    free(s->c); free(s->no); free(a); fnd_text_free(s->text);
    s->c = c; s->no = b; s->text = text; s->n = keep; s->cap = keep; s->full = keep && keep == s->most;
}
/* row r of the key columns; the row is called no */
static int fnd_push(FndSort *s, const W5In *in, uint64_t r, uint64_t no, char *err, size_t errlen) {
    if (!s->most) return VU_OK;
    if (s->n == s->cap) {
        const uint64_t least = s->most > UINT64_MAX / 2 ? UINT64_MAX : 2 * s->most > FND_WINDOW ? 2 * s->most : FND_WINDOW;
        if (s->n >= least) fnd_order(s);
        const uint64_t cap = s->cap < 1024 ? 1024 : 2 * s->cap;
        s->cap = cap < least ? cap : least;
        s->c = (FndCell *)conv_xrealloc(s->c, (size_t)s->cap * s->nk * sizeof *s->c); s->no = (uint64_t *)conv_xrealloc(s->no, (size_t)s->cap * 8);
    }
    FndCell *c = s->c + s->n * s->nk, x; int worse = s->full ? 0 : -1;      /* 0: like the worst so far, 1: behind it, -1: it counts */
    for (uint32_t k = 0; k < s->nk; k++) {
        VCell v; s->t.n = 0;
        if (vc_cell(&in[k], r, &s->t, &v) || v.t == VC_OTHER) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%.*s' has no order: its values are neither numbers, dates nor texts", (int)in[k].name_len, in[k].name);
        memset(&x, 0, sizeof x); x.t = (uint8_t)v.t; x.sc = (uint8_t)v.sc;
        if (v.t == VC_TEXT) { if (v.n > UINT32_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a text of column '%.*s' is too long to sort by", (int)in[k].name_len, in[k].name); x.n = (uint32_t)v.n; x.v.p = v.p; }
        else if (v.t == VC_FLOAT) x.v.f = v.f; else x.v.i = v.i;
        if (!worse) { const int d = fnd_cmp1(&x, &s->c[(s->most - 1) * s->nk + k]); worse = s->down[k] ? -d : d; if (worse > 0) return VU_OK; }
        if (x.t == VC_TEXT) x.v.p = fnd_keep(&s->text, x.v.p, x.n);
        c[k] = x;
    }
    if (worse) s->no[s->n++] = no;                                    /* equal to the worst and later than it: it does not count */
    return VU_OK;
}

/* one row as an object */
static int fnd_row(const W5In *in, uint32_t n, uint64_t r, WJBuf *o, char *err, size_t errlen) {
    vu_s(o, "{");
    for (uint32_t c = 0; c < n; c++) {
        if (c) vu_s(o, ",");
        wj_quote(in[c].name, in[c].name_len, 0, o); vu_s(o, ":");
        if (vu_null(&in[c], r)) vu_s(o, "null"); else if (vu_cell_json(&in[c], r, o)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%.*s': a value that JSON cannot hold", (int)in[c].name_len, in[c].name);
    }
    vu_s(o, "}");
    return VU_OK;
}

/* ---------------------------------------------------------------- datasets */

static int fnd_col(const W5Many *s, const char *name, uint32_t *c, char *err, size_t errlen) {
    const int64_t x = w5set_find_name(s, (const uint8_t *)name, (uint32_t)strlen(name));
    if (x < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "there is no column '%s'", name);
    *c = (uint32_t)x;
    return VU_OK;
}
static int fnd_open(const VuDataset *d, uint32_t k, W5Many **s, char *err, size_t errlen) {
    char *full = vu_path(d->dir, d->f[k].path);
    int rc = VU_OK;
    if (!(*s = w5set_open(full, 2, err, errlen))) rc = vu_classify(0, err);
    else if (w5set_rows(*s) != d->f[k].rows) { w5set_close(*s); *s = NULL; rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was changed after it came into the dataset", d->f[k].path); }
    free(full);
    return rc;
}
static int fnd_tests(const W5Many *s, const VuFind *f, W5Pred *p, char *err, size_t errlen) {
    for (uint32_t k = 0; k < f->ntests; k++) {
        const VuTest *t = &f->tests[k]; uint32_t c = 0;
        const int rc = fnd_col(s, t->col, &c, err, errlen);
        if (rc) return rc;
        p[k] = (W5Pred){c, (uint8_t)t->op, (const uint8_t *)t->val, t->val ? strlen(t->val) : 0, (const uint8_t *)t->val2, t->val2 ? strlen(t->val2) : 0};
    }
    return VU_OK;
}
typedef struct { uint64_t no, at; uint32_t file; } FndAt;            /* at: its place in the page */
static int fnd_at_cmp(const void *x, const void *y) { const FndAt *a = (const FndAt *)x, *b = (const FndAt *)y; return a->no < b->no ? -1 : a->no > b->no; }
int vu_ds_rows(const char *dir, uint64_t snapshot, const VuFind *f, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    if (!dir || !f || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VuDataset d; FndKeys keys = {0}; FndSort so; WJBuf rows = {0}; const uint64_t was = out->n;
    memset(&so, 0, sizeof so);
    int rc = f->sort && *f->sort ? fnd_keys(f->sort, &keys, err, errlen) : VU_OK;
    if (rc) return rc;
    if ((rc = vu_ds_open(dir, snapshot, &d, err, errlen))) { fnd_keys_free(&keys); return rc; }
    const uint64_t end = f->most > UINT64_MAX - f->skip ? UINT64_MAX : f->skip + f->most;
    uint64_t all = 0, found = 0, npage = 0, cap = 0, *page = NULL;
    uint64_t *base = (uint64_t *)edit_xcalloc((d.n + 1ull) * 8);
    for (uint32_t k = 0; k < d.n; k++) { base[k] = all; all += d.f[k].rows; }
    base[d.n] = all;
    so.nk = keys.n; so.down = keys.down; so.most = f->most ? end : 0;
    W5Pred *p = (W5Pred *)edit_xcalloc((f->ntests + 1ull) * sizeof *p); uint32_t *kc = (uint32_t *)edit_xmalloc((keys.n + 1ull) * 4);
    if (!f->ntests && !keys.n) {                                      /* only the numbers decide */
        found = all;
        const uint64_t a = f->skip < all ? f->skip : all, z = end < all ? end : all;
        page = (uint64_t *)edit_xmalloc((size_t)(z - a) * 8 + 8);
        for (uint64_t k = a; k < z; k++) page[npage++] = k;
    } else {
        V9Part tell; v9_part_begin(&tell, "searching", all);
        for (uint32_t k = 0; k < d.n && !rc; k++) {
            W5Many *s; uint64_t *hit = NULL, n = d.f[k].rows;
            if (!n) continue;
            if ((rc = fnd_open(&d, k, &s, err, errlen))) break;
            rc = fnd_tests(s, f, p, err, errlen);
            for (uint32_t q = 0; q < keys.n && !rc; q++) rc = fnd_col(s, keys.name[q], &kc[q], err, errlen);
            if (!rc && f->ntests && w5set_filter(s, p, f->ntests, !f->any, &hit, &n, err, errlen)) rc = vu_classify(0, err);
            if (!rc && !keys.n) for (uint64_t q = 0; q < n; q++) {
                const uint64_t x = found + q;
                if (x < f->skip) { const uint64_t j = f->skip - x; q += j - 1; continue; }
                if (x >= end) break;
                if (npage == cap) page = (uint64_t *)conv_xrealloc(page, (size_t)(cap = cap ? 2 * cap : 1024) * 8);
                page[npage++] = base[k] + (hit ? hit[q] : q);
            }
            for (uint64_t at = 0; at < n && keys.n && !rc; at += FND_WINDOW) {
                VRows v; const uint64_t m = n - at < FND_WINDOW ? n - at : FND_WINDOW;
                if (vt_rows_get(s, kc, keys.n, hit ? hit + at : NULL, at, m, &v, err, errlen)) { rc = vu_classify(0, err); break; }
                for (uint64_t q = 0; q < m && !rc; q++) rc = fnd_push(&so, v.in, q, base[k] + (hit ? hit[at + q] : at + q), err, errlen);
                vt_rows_free(&v);
                if (!rc && wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
            }
            found += n;
            free(hit); w5set_close(s); v9_part_add(&tell, d.f[k].rows);
            if (!rc && wk_stopped()) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
        }
        v9_part_end(&tell);
        if (!rc && keys.n) { fnd_order(&so); page = (uint64_t *)edit_xmalloc((size_t)so.n * 8 + 8); for (uint64_t k = f->skip; k < so.n; k++) page[npage++] = so.no[k]; }
    }
    /* the page: file by file, and then as it was ordered */
    FndAt *at = (FndAt *)edit_xmalloc((size_t)(npage + 1) * sizeof *at); uint64_t *from = (uint64_t *)edit_xcalloc((size_t)(npage + 1) * 16);
    for (uint64_t k = 0; k < npage; k++) at[k] = (FndAt){page[k], k, 0};
    if (keys.n) qsort(at, (size_t)npage, sizeof *at, fnd_at_cmp);
    uint32_t file = 0;
    for (uint64_t k = 0; k < npage; k++) { while (at[k].no >= base[file + 1]) file++; at[k].file = file; }
    char **name = NULL; uint32_t nc = f->ncols;                       /* the columns in the order of the first file: others may have them in another one */
    for (uint64_t k = 0, e; k < npage && !rc; k = e) {
        W5Many *s; for (e = k; e < npage && at[e].file == at[k].file;) e++;
        if ((rc = fnd_open(&d, at[k].file, &s, err, errlen))) break;
        if (!name) {
            if (!f->ncols) nc = w5set_ncols(s);
            name = (char **)edit_xcalloc((nc + 1ull) * sizeof *name);
            for (uint32_t c = 0; c < nc; c++) { uint32_t l = 0; const uint8_t *q = f->ncols ? NULL : w5set_col_name(s, c, &l); name[c] = q ? vu_dup((const char *)q, l) : v9_strdup(f->cols[c]); }
        }
        uint32_t *c = (uint32_t *)edit_xmalloc((nc + 1ull) * 4);
        for (uint32_t q = 0; q < nc && !rc; q++) rc = fnd_col(s, name[q], &c[q], err, errlen);
        for (uint64_t w = k; w < e && !rc; w += FND_WINDOW) {
            const uint64_t m = e - w < FND_WINDOW ? e - w : FND_WINDOW; VRows v; uint64_t *id = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
            for (uint64_t q = 0; q < m; q++) id[q] = at[w + q].no - base[at[k].file];
            if (vt_rows_get(s, c, nc, id, 0, m, &v, err, errlen)) rc = vu_classify(0, err);
            else {
                for (uint64_t q = 0; q < m && !rc; q++) { from[2 * at[w + q].at] = rows.n; rc = fnd_row(v.in, nc, q, &rows, err, errlen); from[2 * at[w + q].at + 1] = rows.n; }
                vt_rows_free(&v);
            }
            free(id);
        }
        free(c); w5set_close(s);
    }
    if (!rc) {
        vu_s(out, "{\"state\":"); wj_uint(d.snapshot, out); vu_s(out, ",\"rows\":"); wj_uint(all, out); vu_s(out, ",\"found\":"); wj_uint(found, out); vu_s(out, ",\"numbers\":[");
        for (uint64_t k = 0; k < npage; k++) { if (k) vu_s(out, ","); wj_uint(page[k], out); }
        vu_s(out, "],\"data\":[");
        for (uint64_t k = 0; k < npage; k++) { if (k) vu_s(out, ","); wjb_put(out, rows.p + from[2 * k], from[2 * k + 1] - from[2 * k]); }
        vu_s(out, "]}");
    } else out->n = was;
    if (name) { for (uint32_t c = 0; c < nc; c++) free(name[c]); free(name); }
    free(rows.p); free(from); free(at); free(page); free(p); free(kc); free(base);
    fnd_free(&so); fnd_keys_free(&keys); vu_ds_close(&d);
    return rc;
}
