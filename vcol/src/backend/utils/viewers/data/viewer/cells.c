/* cells.c: cells, their types, and columns made of them. Part of vcol.c, through ../data.c */

static int dta_e(const char *err) { const int c = vu_classify(0, err); return c ? c : VU_E_OTHER; }      /* the code for a message of the functions for tables */

/* ================================================================ cells */

static void dta_put(DtaCells *c, int k, const uint8_t *p, uint64_t n, uint64_t at, uint64_t len) {
    if (c->n == c->cap) { c->cap = c->cap ? 2 * c->cap : 256; c->k = (uint8_t *)edit_xrealloc(c->k, (size_t)c->cap); c->end = (uint64_t *)edit_xrealloc(c->end, (size_t)c->cap * 8); c->at = (uint64_t *)edit_xrealloc(c->at, (size_t)c->cap * 8); c->len = (uint64_t *)edit_xrealloc(c->len, (size_t)c->cap * 8); }
    if (n) wjb_put(&c->b, p, n);
    c->k[c->n] = (uint8_t)k; c->end[c->n] = c->b.n; c->at[c->n] = at; c->len[c->n++] = len;
}
static const uint8_t *dta_get(const DtaCells *c, uint64_t r, uint64_t *n) { const uint64_t a = r ? c->end[r - 1] : 0; *n = c->end[r] - a; return *n ? c->b.p + a : (const uint8_t *)""; }
static void dta_empty(DtaCells *c) { c->n = c->b.n = 0; }
static void dta_drop(DtaCells *c) { free(c->k); free(c->end); free(c->at); free(c->len); free(c->b.p); memset(c, 0, sizeof *c); }
static int dta_null(int k) { return !k || k == 'm' || k == 'e'; }
static void dta_row(DtaRead *r, uint64_t from, uint64_t begin, uint64_t stop, uint64_t to) {
    if (r->n_rows == r->cap) { r->cap = r->cap ? 2 * r->cap : 1024; r->from = (uint64_t *)edit_xrealloc(r->from, (size_t)r->cap * 8); r->begin = (uint64_t *)edit_xrealloc(r->begin, (size_t)r->cap * 8); r->stop = (uint64_t *)edit_xrealloc(r->stop, (size_t)r->cap * 8); r->to = (uint64_t *)edit_xrealloc(r->to, (size_t)r->cap * 8); }
    r->from[r->n_rows] = from; r->begin[r->n_rows] = begin; r->stop[r->n_rows] = stop; r->to[r->n_rows++] = to;
}
static void dta_wide(DtaRead *r, uint32_t n) { if (n <= r->n) return; r->c = (DtaCells *)edit_xrealloc(r->c, n * sizeof *r->c); memset(r->c + r->n, 0, (n - r->n) * sizeof *r->c); r->n = n; }

/* ================================================================ what a text means */

static int dta_digits(const uint8_t *p, uint64_t n) { for (uint64_t k = 0; k < n; k++) if (p[k] < '0' || p[k] > '9') return 0; return n > 0; }
/* only as a program would write it: 007 is no number here, nor is +49. It would come back as something else */
static int dta_int(const uint8_t *p, uint64_t n, int64_t *v) { const uint64_t s = n && *p == '-'; return dta_digits(p + s, n - s) && (p[s] != '0' || (n == 1 && !s)) && as_int(p, n, v); }
static int dta_float(const uint8_t *p, uint64_t n, double *v) {
    int64_t i; if (dta_int(p, n, &i)) { *v = (double)i; return i >= -(1ll << 53) && i <= 1ll << 53; }
    uint64_t k = n && *p == '-', whole; const uint64_t from = k; while (k < n && p[k] >= '0' && p[k] <= '9') k++;
    whole = k - from; if (!whole || (whole > 1 && p[from] == '0') || k == n) return 0;
    if (p[k] == '.') { const uint64_t d = ++k; while (k < n && p[k] >= '0' && p[k] <= '9') k++; if (k == d) return 0; } else if (whole > 1 || k + 1 >= n || (p[k + 1] != '-' && p[k + 1] != '+')) return 0;      /* 12E4 is more often a name than a number */
    if (k < n) { if ((p[k] | 32) != 'e') return 0; k++; if (k < n && (p[k] == '-' || p[k] == '+')) k++; if (!dta_digits(p + k, n - k)) return 0; }
    return as_float(p, n, v) && isfinite(*v);
}
static int dta_unit(const uint8_t *p, uint64_t n) {                   /* 2024-05-01, 2024-05-01 10:20:30.5; -1: no time, or one with a zone, which would be lost */
    static const char form[] = "dddd-dd-dd dd:dd:dd"; int ok = 0; if (n != 10 && (n < 19 || n > 29 || n == 20)) return -1;
    for (uint64_t k = 0; k < n && k < 19; k++) if (form[k] == 'd' ? p[k] < '0' || p[k] > '9' : form[k] == ' ' ? p[k] != ' ' && p[k] != 'T' : p[k] != (uint8_t)form[k]) return -1;
    if (n > 19 && (p[19] != '.' || !dta_digits(p + 20, n - 20))) return -1;
    const int u = n == 10 ? 3 : n == 19 ? 6 : n <= 23 ? 7 : n <= 26 ? 8 : 9; (void)w5_parse_datetime(p, n, u, &ok); return ok ? u : -1;
}
static int dta_dec(const uint8_t *p, uint64_t n, int places, __int128 *v) {      /* digits with a point -> times 10^places; at most 38 digits, nothing is rounded */
    uint64_t k = n && *p == '-'; const int neg = (int)k; int any = 0, after = -1, much = 0; __int128 x = 0;
    for (; k < n; k++) { if (p[k] == '.' && after < 0) { after = 0; continue; } if (p[k] < '0' || p[k] > '9') return 0; if (after >= places) { if (p[k] != '0') return 0; continue; } any = 1; if (x || p[k] != '0') if (++much > 38) return 0; x = x * 10 + (p[k] - '0'); if (after >= 0) after++; }
    if (!any) return 0;
    for (int q = after < 0 ? 0 : after; q < places; q++) { if (x && ++much > 38) return 0; x *= 10; }
    *v = neg ? -x : x; return 1;
}
typedef struct { int64_t i; uint64_t u; double f; } DtaValue;
static int dta_fit(DtaType t, int k, const uint8_t *p, uint64_t n, DtaValue *x) {      /* can the type hold it? */
    const int num = k == 'n' || k == 'u'; char w[24]; char *e; __int128 d; int ok = 0;
    switch (t.t) {
    case DT_TEXT: return k != 'x';
    case DT_JSON: return k != 'x';
    case DT_BYTES: return k == 'x';
    case DT_BOOL: x->i = ieq(p, n, "true"); return (k == 'b' || k == 'u') && (x->i || ieq(p, n, "false"));
    case DT_INT: return num && dta_int(p, n, &x->i);
    case DT_UINT: if (!num || n > 20 || !dta_digits(p, n)) return 0; memcpy(w, p, (size_t)n); w[n] = 0; errno = 0; x->u = strtoull(w, &e, 10); return !errno;
    case DT_FLOAT: return num && (dta_float(p, n, &x->f) || (k == 'n' && as_float(p, n, &x->f)));      /* n: also NaN and such, from Parquet */
    case DT_DEC: if (!num || !dta_dec(p, n, t.places, &d) || d > INT64_MAX || d < -INT64_MAX) return 0; x->i = (int64_t)d; return 1;
    case DT_TIME: if ((k != 'u' && k != 'd') || dta_unit(p, n) < 0 || dta_unit(p, n) > t.unit) return 0; x->i = w5_parse_datetime(p, n, t.unit, &ok); return ok;
    }
    return 0;
}

/* ================================================================ the type of a column, from all its cells */

typedef struct { int any, b, i, f, s, unit, blank, upper; } DtaGuess;
static const DtaGuess dta_open = {0, 1, 1, 1, 1, -2, -1, -1};
static void dta_guess(DtaGuess *g, const DtaCells *c) {
    for (uint64_t r = 0; r < c->n; r++) {
        const int k = c->k[r]; if (dta_null(k)) continue;
        uint64_t n; const uint8_t *p = dta_get(c, r, &n); int64_t i; double f; g->any = 1;
        if (k == 'u') { if (g->b && !ieq(p, n, "true") && !ieq(p, n, "false")) g->b = 0; if (g->b && g->upper < 0) g->upper = *p == 'T' || *p == 'F'; } else if (k != 'b') g->b = 0;
        if (k != 'u' && k != 'n') g->i = g->f = 0; else { if (g->i && !dta_int(p, n, &i)) g->i = 0; if (g->f && !dta_float(p, n, &f)) g->f = 0; }
        if (k != 'u' && k != 'd') g->unit = -1; else if (g->unit != -1) { const int u = dta_unit(p, n); if (u < 0) g->unit = -1; else { if (u > g->unit) g->unit = u; if (u > 3 && g->blank < 0) g->blank = p[10] == ' '; } }
        if (k != 'u' && k != 's') g->s = 0;
    }
}
static void dta_type(const DtaGuess *g, int json, DtaCol *c) {
    memset(&c->is, 0, sizeof c->is); c->loose = 0; c->blank = g->blank == 1; c->upper = g->upper == 1;
    if (!g->any) c->is.t = json ? DT_JSON : DT_TEXT; else if (g->b) c->is.t = DT_BOOL; else if (g->i) c->is.t = DT_INT; else if (g->f) { c->is.t = DT_FLOAT; c->is.w = 8; }
    else if (g->unit >= 0) { c->is.t = DT_TIME; c->is.unit = (uint8_t)g->unit; } else { c->is.t = json && !g->s ? DT_JSON : DT_TEXT; c->loose = !g->s; }
}
static const char *dta_name(DtaType t) { static const char *const n[] = {"text", "boolean", "integer", "unsigned integer", "number", "time", "decimal", "json", "bytes"}; return t.t == DT_TIME && t.unit == 3 ? "date" : n[t.t]; }

/* ================================================================ columns for the writer, and values from the table */

static int dta_in(const DtaCells *c, const DtaCol *col, W5In *o, W5Keep *keep, char *err, size_t errlen) {      /* a cell that does not fit is an error here: it was seen before */
    const DtaType t = col->is; const uint64_t m = c->n; uint8_t *valid = (uint8_t *)conv_kalloc(keep, (size_t)m + 1); int nulls = 0;
    memset(o, 0, sizeof *o); o->name = (const uint8_t *)col->name; o->name_len = (uint32_t)strlen(col->name); o->rows = m;
    const int text = t.t == DT_TEXT || t.t == DT_JSON || t.t == DT_BYTES, w = t.t == DT_BOOL ? 1 : t.t == DT_FLOAT ? t.w : 8; uint8_t *d = text ? NULL : (uint8_t *)conv_kalloc(keep, (size_t)m * (size_t)w + 8); uint64_t *end = text ? (uint64_t *)conv_kalloc(keep, (size_t)m * 8 + 8) : NULL; WJBuf b = {NULL, 0, 0};
    for (uint64_t r = 0; r < m; r++) {
        uint64_t n; const uint8_t *p = dta_get(c, r, &n); const int k = c->k[r]; DtaValue x = {0, 0, 0}; valid[r] = !dta_null(k);
        if (!valid[r]) { nulls = 1; if (text) end[r] = b.n; else if (t.t == DT_TIME) { const int64_t none = INT64_MIN; memcpy(d + 8 * r, &none, 8); } continue; }
        if (!dta_fit(t, k, p, n, &x)) { free(b.p); return vu_fail(err, errlen, VU_E_DATA, "column '%.200s', row %llu: '%.*s' is not of the type %s", col->name, VU_U(r), (int)(n > 60 ? 60 : n), (const char *)p, dta_name(t)); }
        if (text) {
            if (t.t == DT_BYTES || (t.t == DT_JSON && (k == 'n' || k == 'b' || k == 'j'))) wjb_put(&b, p, n);
            else if (t.t == DT_JSON) { if (wj_utf8(p, n)) (void)wj_quote(p, n, 0, &b); else { WJBuf u = {NULL, 0, 0}; (void)hx_to_utf8("utf-8", p, n, &u); (void)wj_quote(u.p, u.n, 0, &b); free(u.p); } }
            else if (wj_utf8(p, n)) wjb_put(&b, p, n); else (void)hx_to_utf8("utf-8", p, n, &b);
            end[r] = b.n;
        } else if (t.t == DT_BOOL) d[r] = (uint8_t)x.i; else if (t.t == DT_FLOAT && w == 4) { const float f = (float)x.f; memcpy(d + 4 * r, &f, 4); } else if (t.t == DT_FLOAT) memcpy(d + 8 * r, &x.f, 8); else if (t.t == DT_UINT) memcpy(d + 8 * r, &x.u, 8); else memcpy(d + 8 * r, &x.i, 8);
    }
    o->valid = nulls && t.t != DT_TIME ? valid : NULL; o->values = d; o->nw = w;
    switch (t.t) {
    case DT_BOOL: o->kind = W5I_NUMBERS; o->nk = 'b'; break; case DT_INT: o->kind = W5I_NUMBERS; o->nk = 'i'; break; case DT_UINT: o->kind = W5I_NUMBERS; o->nk = 'u'; break; case DT_FLOAT: o->kind = W5I_NUMBERS; o->nk = 'f'; break;
    case DT_TIME: o->kind = W5I_DATETIME; o->unit = t.unit; break; case DT_DEC: o->kind = W5I_DECIMAL; o->places = t.places; break;
    default: o->kind = t.t == DT_TEXT ? W5I_TEXT : t.t == DT_JSON ? W5I_DOCS : W5I_BYTES; o->nw = 0; o->values = NULL; o->ends = end; if (!b.p) wjb_put(&b, "", 1); o->bytes = (const uint8_t *)conv_kept(keep, b.p);
    }
    return VU_OK;
}
static int dta_isnull(const W5Val *v, uint64_t q) { int64_t x; if (v->valid && !v->valid[q]) return 1; if (v->kind != W5V_DATETIME) return 0; memcpy(&x, v->data + 8 * q, 8); return x == INT64_MIN; }
static const uint8_t *dta_bytes(const W5Val *v, uint64_t q, uint64_t *n) { const uint64_t a = q ? v->ends[q - 1] : 0; *n = v->ends[q] - a; return v->bytes + a; }
static int64_t dta_i64(const W5Val *v, uint64_t q) { const uint8_t *p = v->data + q * (uint64_t)v->w; if (v->w == 8) { int64_t x; memcpy(&x, p, 8); return x; } if (v->w == 4) { int32_t x; memcpy(&x, p, 4); return v->k == 'u' ? (int64_t)(uint32_t)x : x; } if (v->w == 2) { int16_t x; memcpy(&x, p, 2); return v->k == 'u' ? (int64_t)(uint16_t)x : x; } return v->k == 'i' ? (int64_t)(int8_t)*p : (int64_t)*p; }
static int dta_isbytes(const W5Val *v) { return v->kind == W5V_BYTES && !v->json; }
/* the value as a cell -> its kind */
static int dta_cell(const W5Val *v, uint64_t q, DtaType t, WJBuf *o) {
    static const char kind[] = {'s', 'b', 'n', 'n', 'n', 'd', 'n', 'j', 'x'}; uint64_t n; o->n = 0; if (dta_isnull(v, q)) return 0;
    if (v->kind == W5V_BYTES) { const uint8_t *p = dta_bytes(v, q, &n); wjb_put(o, p, n); return kind[t.t]; }
    if (w5v_json(v, q, 0, o)) return 0;
    if (o->n > 1 && *o->p == '"') { memmove(o->p, o->p + 1, (size_t)(o->n -= 2)); }      /* times */
    return kind[t.t];
}
static int dta_json_same(const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn) {
    if (an == bn && !memcmp(a, b, (size_t)an)) return 1;
    WJDoc x, y; WJBuf s = {NULL, 0, 0}, t = {NULL, 0, 0}; wj_init(&x); wj_init(&y); const int64_t i = wj_parse(&x, a, an), j = wj_parse(&y, b, bn); const int ok = i >= 0 && j >= 0 && !wj_dump(&x, (uint64_t)i, 1, &s) && !wj_dump(&y, (uint64_t)j, 1, &t) && s.n == t.n && !memcmp(s.p, t.p, (size_t)s.n);
    free(s.p); free(t.p); wj_free(&x); wj_free(&y); return ok;
}
static int dta_same(const W5Val *a, uint64_t r, const W5Val *b, uint64_t q) {      /* a: of the file, b: of the table; both have the type of the column */
    const int no = dta_isnull(a, r); if (no != dta_isnull(b, q)) return 0;
    if (no) return 1;
    if (a->kind == W5V_BYTES && b->kind == W5V_BYTES) { uint64_t an, bn; const uint8_t *x = dta_bytes(a, r, &an), *y = dta_bytes(b, q, &bn); return dta_isbytes(a) ? an == bn && !memcmp(x, y, (size_t)an) : dta_json_same(x, an, y, bn); }
    const int w = a->kind == W5V_NUMBERS ? a->w : 8, z = b->kind == W5V_NUMBERS ? b->w : 8; return w == z && !memcmp(a->data + r * (uint64_t)w, b->data + q * (uint64_t)w, (size_t)w);
}

/* ================================================================ the form: a table and how it belongs to the file */

static void dta_form_free(DtaForm *f, int file) { if (!f) return; if (file && f->table) { char no[200]; perm_pass++; (void)vu_remove(f->table, 1, no, sizeof no); perm_pass--; } for (uint32_t k = 0; k < f->n; k++) free(f->c[k].name); free(f->table); free(f->c); free(f->run); free(f); }
static DtaForm *dta_form_new(const VcolData *v, uint32_t made, uint32_t n) { char t[32]; DtaForm *f = (DtaForm *)edit_xcalloc(sizeof *f); snprintf(t, sizeof t, "%u.vcol", made); f->table = vu_path(v->dir, t); f->c = (DtaCol *)edit_xcalloc((n + 1ull) * sizeof *f->c); f->n = n; return f; }
static void dta_run(DtaForm *f, uint64_t id, uint64_t row) {
    if (f->nrun) { DtaRun *a = &f->run[f->nrun - 1]; if (a->id + a->n == id && a->row + a->n == row) { a->n++; return; } }
    if (f->nrun == f->crun) { f->crun = f->crun ? 2 * f->crun : 16; f->run = (DtaRun *)edit_xrealloc(f->run, (size_t)f->crun * sizeof *f->run); }
    f->run[f->nrun++] = (DtaRun){id, row, 1};
}
static int64_t dta_origin(const DtaForm *f, uint64_t id) {            /* the row of the file, -1: a new one */
    uint64_t a = 0, b = f->nrun; while (a < b) { const uint64_t m = (a + b) / 2; if (f->run[m].id + f->run[m].n <= id) a = m + 1; else b = m; }
    return a < f->nrun && id >= f->run[a].id ? (int64_t)(f->run[a].row + (id - f->run[a].id)) : -1;
}
static int dta_idorder(const void *a, const void *b) { const DtaRun *x = (const DtaRun *)a, *y = (const DtaRun *)b; return x->id < y->id ? -1 : x->id > y->id; }

/* ================================================================ the formats, by one name */

static int dtc_next(VcolData *v, DtaRead *r, char *err, size_t errlen);
static int dtj_next(VcolData *v, DtaRead *r, char *err, size_t errlen);
static int dtx_next(VcolData *v, DtaRead *r, char *err, size_t errlen);
static int dtp_next(VcolData *v, DtaRead *r, char *err, size_t errlen);
static void dtp_end(DtaRead *r);
static void dtx_end(DtaRead *r);
static void dta_begin(const VcolData *v, DtaRead *r) { memset(r, 0, sizeof *r); wj_init(&r->d); r->at = v->start; dta_wide(r, v->ncol); }
static void dta_end(DtaRead *r) { if (r->own && r->excel) dtx_end(r); else if (r->own) dtp_end(r);
    for (uint32_t k = 0; k < r->n; k++) dta_drop(&r->c[k]);
    free(r->c); free(r->from); free(r->begin); free(r->stop); free(r->to); free(r->t.p); wj_free(&r->d); memset(r, 0, sizeof *r); }
static int dta_next(VcolData *v, DtaRead *r, char *err, size_t errlen) {      /* 1: a batch, 0: the end, < 0 */
    r->first += r->n_rows; r->n_rows = 0; for (uint32_t k = 0; k < r->n; k++) dta_empty(&r->c[k]);
    if (r->end) return 0;
    const int rc = v->format == DTA_CSV ? dtc_next(v, r, err, errlen) : v->format == DTA_JSON ? dtj_next(v, r, err, errlen) : v->format == DTA_EXCEL ? dtx_next(v, r, err, errlen) : dtp_next(v, r, err, errlen);
    return rc ? rc : r->n_rows > 0;
}
/* the types are looked for in all rows, then the rows go into a table */
static int dta_look(VcolData *v, DtaForm *f, char *err, size_t errlen) {
    DtaRead r; DtaGuess *g = (DtaGuess *)edit_xmalloc((f->n + 1ull) * sizeof *g); int rc; for (uint32_t k = 0; k < f->n; k++) g[k] = dta_open;
    dta_begin(v, &r); while ((rc = dta_next(v, &r, err, errlen)) > 0) for (uint32_t k = 0; k < f->n; k++) dta_guess(&g[k], &r.c[k]);
    if (!rc) for (uint32_t k = 0; k < f->n; k++) dta_type(&g[k], v->format == DTA_JSON, &f->c[k]);
    dta_end(&r); free(g); return rc;
}
/* The table may be read by everybody and changed only here (perm_pass): a change from outside would come without the rules of the format, and could not be taken back */
static void dta_how(W5Write *w) { w5_write_defaults(w); w->permissions = 256u | VCOL_MAY_READ | VCOL_MAY_VERSION; }
static int dta_push(W5StreamWriter **w, const DtaForm *f, const DtaCells *const *c, char *err, size_t errlen) {      /* c: the cells of each column of the form. The first call opens the writer */
    W5Keep keep = {NULL, 0, 0}; W5In *in = (W5In *)edit_xcalloc((f->n + 1ull) * sizeof *in); int rc = VU_OK; W5Write o; W5StreamOpt how; dta_how(&o); memset(&how, 0, sizeof how); how.mode = W5SW_NEW;
    for (uint32_t k = 0; k < f->n && !rc; k++) rc = dta_in(c[k], &f->c[k], &in[k], &keep, err, errlen);
    perm_pass++; if (!rc && !*w && !(*w = w5sw_open_opt(f->table, &o, &how, err, errlen))) rc = dta_e(err);
    if (!rc && w5sw_push(*w, in, f->n, err, errlen)) rc = dta_e(err);
    perm_pass--;
    free(in); w5b_keep_free(&keep); return rc;
}
static int dta_done(W5StreamWriter *w, int rc, char *err, size_t errlen) { if (!w) return rc; perm_pass++; if (rc) w5sw_abort(w); else if (w5sw_finish(w, NULL, err, errlen)) rc = dta_e(err); perm_pass--; return rc; }
static int dta_fill(VcolData *v, DtaForm *f, char *err, size_t errlen) {
    DtaRead r; W5StreamWriter *w = NULL; int rc; uint64_t rows = 0; const DtaCells **c = (const DtaCells **)edit_xmalloc((f->n + 1ull) * sizeof *c);
    dta_begin(v, &r); for (uint32_t k = 0; k < f->n; k++) c[k] = &r.c[k];
    while ((rc = dta_next(v, &r, err, errlen)) > 0) { if ((rc = dta_push(&w, f, c, err, errlen))) break; rows += r.n_rows; }
    dta_end(&r); free(c); rc = dta_done(w, rc, err, errlen); v->rows = rows; f->nrun = 0; f->none = !rows; if (!rc && rows) { dta_run(f, 0, 0); f->run[0].n = rows; } return rc;
}
