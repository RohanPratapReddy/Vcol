/* read/query.c: documents, nested tables, find, keys, fields, history, verify. Part of vcol.c, which includes it. */

/* Reading a version 5 file, part 2: documents, nested tables, values as JSON, find, keys, fields, history, verify. See w5read.h. */

enum { rd2_VALUES, rd2_VALID, rd2_ENDS, rd2_UNITS, rd2_INDEX, rd2_UNIQUE, rd2_PATH, rd2_SKELETON, rd2_SHAPE, rd2_ORDER, rd2_KEYS, rd2_BASE, rd2_DELTA, rd2_STEP, rd2_FORMAT };
#define T_TEXT 0x90
#define T_JSON 0xEA
#define T_YAML 0xEB
#define T_TABLE 0xEC
#define T_DEC 0xC0004000u

/* from w5read.c */
const V5Col *w5r_cols(const W5R *r, uint32_t *n);
int w5r_kid(const W5R *r, uint32_t i, int role);
void w5r_kids(const W5R *r, uint32_t i, const uint32_t **k, uint32_t *n);
uint32_t w5r_named(const W5R *r, uint32_t k);
const uint8_t *w5r_label(const W5R *r, uint32_t i, uint32_t *n);
const uint8_t *w5r_tail(const W5R *r, uint32_t i, uint32_t *n);
int64_t w5r_meta(const W5R *r, uint32_t i, WJDoc *d);
uint8_t *w5r_raw(W5R *r, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, char *err, size_t errlen);
int w5r_spans(W5R *r, uint32_t i, uint64_t start, uint64_t count, uint64_t **b, uint64_t **n, char *err, size_t errlen);
int w5r_levels(W5R *r, uint32_t i, const uint8_t **lb, const uint64_t **le, const uint8_t **ok, uint32_t *n, char *err, size_t errlen);
int64_t w5r_order_col(const W5R *r);
const uint8_t *w5r_xtn(const W5R *r, uint64_t *len);
int w5r_col_values(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen);

static inline int rd2_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
#define NEED(ok, msg) do { if (!(ok)) return rd2_fail(err, errlen, "%s", msg); } while (0)
static inline void *rd2_xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *rd2_xcalloc(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *rd2_xrealloc(void *q, size_t n) { void *p = realloc(q, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline uint64_t rd2_get_u(const uint8_t *p, int w) { uint64_t v = 0; memcpy(&v, p, (size_t)w); return v; }
static inline int64_t get_i(const uint8_t *p, int w) { uint64_t v = rd2_get_u(p, w); if (w < 8 && (v >> (8 * w - 1) & 1)) v |= ~0ull << (8 * w); return (int64_t)v; }
static inline double half(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023;
    double v = e == 0 ? ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexp(m + 1024, e - 25);
    return h >> 15 ? -v : v;
}
static inline double get_f(const uint8_t *p, int w) {
    if (w == 8) { double d; memcpy(&d, p, 8); return d; }
    if (w == 4) { float f; memcpy(&f, p, 4); return f; }
    return half((uint16_t)rd2_get_u(p, 2));
}

/* ---------------------------------------------------------------- values as JSON */

static inline void put_num(WJBuf *o, const char *f, ...) {
    char t[64];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(t, sizeof t, f, a);
    va_end(a);
    wjb_put(o, t, (uint64_t)n);
}
static inline void days_civil(int64_t z, int64_t *y, unsigned *m, unsigned *d) {
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int64_t)yoe + era * 400 + (*m <= 2);
}
static inline int64_t floordiv(int64_t a, int64_t b) { int64_t q = a / b; return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q; }
/* a point in time as ISO 8601 text, as numpy writes it for the unit */
void w5_iso(int64_t v, int unit, WJBuf *o) {
    static const int64_t per[] = {0, 0, 0, 0, 3600, 60, 1, 1000, 1000000, 1000000000};
    int64_t y; unsigned m, d;
    if (unit == 0) { put_num(o, "%04lld", (long long)(1970 + v)); return; }
    if (unit == 1) { int64_t yy = floordiv(v, 12); put_num(o, "%04lld-%02lld", (long long)(1970 + yy), (long long)(v - 12 * yy + 1)); return; }
    int64_t days, sec = 0, frac = 0;
    int digits = 0;
    if (unit == 2) days = v * 7;
    else if (unit == 3) days = v;
    else if (unit <= 6) { int64_t s = v * per[unit]; days = floordiv(s, 86400); sec = s - days * 86400; }      /* h m s: no overflow for real dates */
    else {
        int64_t p = per[unit], s = floordiv(v, p);
        frac = v - s * p; digits = unit == 7 ? 3 : unit == 8 ? 6 : 9;
        days = floordiv(s, 86400); sec = s - days * 86400;
    }
    days_civil(days, &y, &m, &d);
    if (y >= 0 && y <= 9999) {                                       /* what nearly all are */
        char t[32]; int n = 10;
        memcpy(t, wj_pairs + 2 * (y / 100), 2); memcpy(t + 2, wj_pairs + 2 * (y % 100), 2); t[4] = '-'; memcpy(t + 5, wj_pairs + 2 * m, 2); t[7] = '-'; memcpy(t + 8, wj_pairs + 2 * d, 2);
        if (unit >= 4) { t[10] = 'T'; memcpy(t + 11, wj_pairs + 2 * (sec / 3600), 2); n = 13; }
        if (unit >= 5) { t[13] = ':'; memcpy(t + 14, wj_pairs + 2 * (sec / 60 % 60), 2); n = 16; }
        if (unit >= 6) { t[16] = ':'; memcpy(t + 17, wj_pairs + 2 * (sec % 60), 2); n = 19; }
        if (digits) { t[19] = '.'; n = 20 + digits; for (int k = n - 1; k > 19; k--) { t[k] = (char)('0' + frac % 10); frac /= 10; } }
        wjb_put(o, t, (uint64_t)n);
        return;
    }
    put_num(o, "%04lld-%02u-%02u", (long long)y, m, d);
    if (unit <= 3) return;
    put_num(o, "T%02lld", (long long)(sec / 3600));
    if (unit == 4) return;
    put_num(o, ":%02lld", (long long)(sec / 60 % 60));
    if (unit == 5) return;
    put_num(o, ":%02lld", (long long)(sec % 60));
    if (digits) put_num(o, ".%0*lld", digits, (long long)frac);
}
/* value * 10^-places, written out without an exponent */
void w5_decimal_text(int64_t v, int places, WJBuf *o) {
    char t[48];
    uint64_t a = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
    int n = snprintf(t, sizeof t, "%llu", (unsigned long long)a);
    if (v < 0) wjb_put(o, "-", 1);
    if (!places) { wjb_put(o, t, (uint64_t)n); return; }
    if (n <= places) { wjb_put(o, "0.", 2); for (int k = n; k < places; k++) wjb_put(o, "0", 1); wjb_put(o, t, (uint64_t)n); return; }
    wjb_put(o, t, (uint64_t)(n - places)); wjb_put(o, ".", 1); wjb_put(o, t + n - places, (uint64_t)places);
}
static inline void b64(const uint8_t *p, uint64_t n, WJBuf *o) {
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    wjb_put(o, "\"", 1);
    for (uint64_t k = 0; k < n; k += 3) {
        uint32_t v = (uint32_t)p[k] << 16 | (k + 1 < n ? (uint32_t)p[k + 1] << 8 : 0) | (k + 2 < n ? p[k + 2] : 0);
        char q[4] = {A[v >> 18], A[v >> 12 & 63], k + 1 < n ? A[v >> 6 & 63] : '=', k + 2 < n ? A[v & 63] : '='};
        wjb_put(o, q, 4);
    }
    wjb_put(o, "\"", 1);
}
static inline void elem_json(const uint8_t *p, char k, int w, WJBuf *o) {
    if (k == 'f') wj_float(get_f(p, w), o);
    else if (k == 'i') wj_int(get_i(p, w), o);
    else if (k == 'b') wjb_put(o, *p ? "true" : "false", *p ? 4 : 5);
    else wj_uint(rd2_get_u(p, w), o);
}
static inline const uint8_t *rd2_nested(const uint8_t *p, const uint32_t *shape, uint32_t nd, char k, int w, WJBuf *o) {
    wjb_put(o, "[", 1);
    for (uint32_t j = 0; j < shape[0]; j++) {
        if (j) wjb_put(o, ", ", 2);
        if (nd == 1) { elem_json(p, k, w, o); p += w; }
        else p = rd2_nested(p, shape + 1, nd - 1, k, w, o);
    }
    wjb_put(o, "]", 1);
    return p;
}
static inline uint64_t rd2_row_items(const W5Val *v, uint64_t r) {
    const uint32_t *s = v->fixed ? v->shape : v->shapes + r * v->ndim;
    uint64_t e = 1;
    for (uint32_t j = 0; j < v->ndim; j++) e *= s[j];
    return e;
}
/* the bytes of a row in hexadecimal */
void w5v_hex(const W5Val *v, uint64_t r, WJBuf *o) {
    static const char hex[] = "0123456789abcdef";
    for (uint64_t k = r ? v->ends[r - 1] : 0; k < v->ends[r]; k++) { const char t[2] = {hex[v->bytes[k] >> 4], hex[v->bytes[k] & 15]}; wjb_put(o, t, 2); }
}
int w5v_json(const W5Val *v, uint64_t r, int ascii, WJBuf *o) {
    if (v->valid && !v->valid[r]) { wjb_put(o, "null", 4); return 0; }
    switch (v->kind) {
    case W5V_NUMBERS: elem_json(v->data + r * v->w, v->dtype == 0x30 ? 'b' : v->k, v->w, o); return 0;
    case W5V_DATETIME: {
        int64_t x; memcpy(&x, v->data + 8 * r, 8);
        if (x == INT64_MIN) { wjb_put(o, "null", 4); return 0; }
        wjb_put(o, "\"", 1); w5_iso(x, v->unit, o); wjb_put(o, "\"", 1);
        return 0;
    }
    case W5V_DECIMAL: { int64_t x; memcpy(&x, v->data + 8 * r, 8); w5_decimal_text(x, v->places, o); return 0; }
    case W5V_CHAR: {
        uint32_t c; memcpy(&c, v->data + 4 * r, 4);
        uint8_t t[4]; int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (n == 1) t[0] = (uint8_t)c;
        else { for (int j = n - 1; j > 0; j--) { t[j] = (uint8_t)(0x80 | (c & 63)); c >>= 6; } t[0] = (uint8_t)((0xF00 >> n) | c); }
        return wj_quote(t, (uint64_t)n, ascii, o);
    }
    case W5V_LABELS: { uint32_t c; memcpy(&c, v->data + 4 * r, 4); uint64_t a = c ? v->lends[c - 1] : 0; return wj_quote(v->lbytes + a, v->lends[c] - a, ascii, o); }
    case W5V_BYTES: {
        uint64_t a = r ? v->ends[r - 1] : 0, n = v->ends[r] - a;
        if (v->json || v->dtype == T_TABLE) {
            if (!ascii) { wjb_put(o, v->bytes + a, n); return 0; }
            WJDoc d; wj_init(&d);
            int64_t x = wj_parse(&d, v->bytes + a, n);
            int rc = x < 0 ? -1 : wj_dump(&d, (uint64_t)x, 1, o);
            wj_free(&d);
            return rc;
        }
        if (v->dtype == W5T_VCOL) {                                  /* a whole file is not a thing to look at in a text: what it is, its size and its digest */
            uint8_t sha[32]; char t[160]; const uint8_t f = file_form(W5T_VCOL, v->bytes + a, n); v9_sha256(v->bytes + a, (size_t)n, sha);
            int l = snprintf(t, sizeof t, "{\"use\": \"%s\", \"bytes\": %llu, \"sha256\": \"", w5_format_name(f), (unsigned long long)n);
            for (int k = 0; k < 32; k++) l += snprintf(t + l, sizeof t - (size_t)l, "%02x", sha[k]);
            wjb_put(o, t, (uint64_t)l); wjb_put(o, "\"}", 2); return 0;
        }
        if (v->formats || v->dtype == W5T_BYTE || v->dtype == W5T_BYTES) { b64(v->bytes + a, n, o); return 0; }
        return wj_quote(v->bytes + a, n, ascii, o);
    }
    case W5V_ARRAY: {
        uint64_t at = 0;
        if (v->fixed) at = r * rd2_row_items(v, 0);
        else for (uint64_t q = 0; q < r; q++) if (!v->valid || v->valid[q]) at += rd2_row_items(v, q);
        const uint32_t *s = v->fixed ? v->shape : v->shapes + r * v->ndim;
        if (!v->ndim) { elem_json(v->data + at * v->w, v->k, v->w, o); return 0; }
        rd2_nested(v->data + at * v->w, s, v->ndim, v->k, v->w, o);
        return 0;
    }
    case W5V_CLIPS:
        wjb_put(o, "[", 1);
        if (w5v_json(v->video, r, ascii, o)) return -1;
        wjb_put(o, ", ", 2);
        if (w5v_json(v->audio, r, ascii, o)) return -1;
        wjb_put(o, "]", 1);
        return 0;
    }
    return -1;
}
int w5r_json(W5R *r, uint32_t k, uint64_t row, int ascii, WJBuf *out, char *err, size_t errlen) {
    W5Val v;
    if (w5r_values(r, k, row, 1, &v, err, errlen)) return -1;
    int rc = w5v_json(&v, 0, ascii, out);
    w5v_free(&v);
    return rc ? rd2_fail(err, errlen, "a value JSON cannot hold") : 0;
}

/* ---------------------------------------------------------------- documents */

typedef struct { uint32_t col; char letter; const uint8_t *path; uint32_t plen; } rd2_Path;
static inline uint32_t paths_of(const W5R *r, uint32_t i, rd2_Path **out) {
    const uint32_t *k; uint32_t n, m = 0;
    w5r_kids(r, i, &k, &n);
    const V5Col *c; uint32_t nc;
    c = w5r_cols(r, &nc);
    rd2_Path *p = (rd2_Path *)rd2_xcalloc((n + 1) * sizeof *p);
    for (uint32_t j = 0; j < n; j++) {
        if (c[k[j]].role != rd2_PATH) continue;
        uint32_t ll;
        const uint8_t *l = w5r_label(r, k[j], &ll);
        p[m].col = k[j]; p[m].letter = ll ? (char)l[0] : 0; p[m].path = ll ? l + 1 : l; p[m].plen = ll ? ll - 1 : 0;
        m++;
    }
    *out = p;
    return m;
}
typedef struct { uint32_t h[2]; int kind; uint32_t *fields; uint32_t nfields; const uint8_t *rest; uint64_t rlen; } Hole;
typedef struct { const uint8_t *head; uint64_t hlen; Hole *holes; uint32_t n; } rd2_Pieces;
/* a skeleton taken apart: text before the first hole, and per hole (1=scalar, 2=scalar array, 3=DPL5 pool ref, 4=TableRef object array) */
static inline int pieces(const uint8_t *t, uint64_t n, uint32_t npaths, uint32_t npool, rd2_Pieces *o) {
    memset(o, 0, sizeof *o);
    uint64_t k = 0;
    while (k < n && t[k] != 1 && t[k] != 2 && t[k] != 3 && t[k] != 4) k++;
    o->head = t; o->hlen = k;
    uint32_t cap = 0;
    while (k < n) {
        int kind = t[k++];
        Hole h = {{0, 0}, kind, NULL, 0, NULL, 0};
        if (kind == 1 || kind == 2) {
            int star = kind == 2;
            for (int j = 0; j < 1 + star; j++) {
                uint64_t v = 0, st = k;
                while (k < n && t[k] >= '0' && t[k] <= '9' && k - st < 10) v = v * 10 + (uint64_t)(t[k++] - '0');
                if (k == st || v >= npaths) { for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
                h.h[j] = (uint32_t)v;
                if (j < star) { if (k >= n || t[k] != ',') { for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; } k++; }
            }
        } else if (kind == 3) {
            uint64_t v = 0, st = k;
            while (k < n && t[k] >= '0' && t[k] <= '9' && k - st < 10) v = v * 10 + (uint64_t)(t[k++] - '0');
            if (k == st || v >= npool) { for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
            h.h[0] = (uint32_t)v;
        } else if (kind == 4) {
            uint64_t v = 0, st = k;
            while (k < n && t[k] >= '0' && t[k] <= '9' && k - st < 10) v = v * 10 + (uint64_t)(t[k++] - '0');
            if (k == st || v >= npaths) { for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
            h.h[0] = (uint32_t)v;
            uint32_t fcap = 0;
            while (k < n && t[k] == ',') {
                k++;
                uint64_t fv = 0, fst = k;
                while (k < n && t[k] >= '0' && t[k] <= '9' && k - fst < 10) fv = fv * 10 + (uint64_t)(t[k++] - '0');
                if (k == fst || fv >= npaths) { free(h.fields); for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
                if (h.nfields == fcap) { fcap = fcap ? fcap * 2 : 8; h.fields = (uint32_t *)rd2_xrealloc(h.fields, fcap * 4); }
                h.fields[h.nfields++] = (uint32_t)fv;
            }
            if (!h.nfields) { for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
        }
        if (k >= n || t[k] != ';') { free(h.fields); for (uint32_t z = 0; z < o->n; z++) free(o->holes[z].fields); free(o->holes); o->holes = NULL; o->n = 0; return -1; }
        k++;
        uint64_t st = k;
        while (k < n && t[k] != 1 && t[k] != 2 && t[k] != 3 && t[k] != 4) k++;
        h.rest = t + st; h.rlen = k - st;
        if (o->n == cap) { cap = cap * 2 + 8; o->holes = (Hole *)rd2_xrealloc(o->holes, cap * sizeof *o->holes); }
        o->holes[o->n++] = h;
    }
    return 0;
}
/* the values of one path for rows: values (one row each, or one item each with n per row) */
typedef struct { W5Val v; uint64_t *n; uint64_t next; int each; } Feed;
static inline int rd2_path_values(W5R *r, uint32_t k, uint64_t start, uint64_t count, Feed *f, char *err, size_t errlen) {
    uint32_t nc, tl;
    const V5Col *c = w5r_cols(r, &nc);
    memset(f, 0, sizeof *f);
    int units = w5r_kid(r, k, rd2_UNITS), e = -1;
    w5r_tail(r, k, &tl);
    if (units >= 0 && c[k].dtype == T_JSON && !tl) e = w5r_kid(r, k, rd2_ENDS);
    if (e < 0) {
        f->n = (uint64_t *)rd2_xmalloc(count * 8 + 8);
        for (uint64_t q = 0; q < count; q++) f->n[q] = 1;
        return w5r_col_values(r, k, start, count, &f->v, err, errlen);
    }
    uint64_t *b;
    if (w5r_spans(r, k, start, count, &b, &f->n, err, errlen)) return -1;
    uint64_t total = 0;
    for (uint64_t q = 0; q < count; q++) total += f->n[q];
    uint64_t first = count ? b[0] : 0;
    free(b);
    return w5r_col_values(r, (uint32_t)units, first, total, &f->v, err, errlen);
}
static inline int feed_text(Feed *f, WJBuf *o) {
    if (f->next >= f->v.rows) return -1;
    return w5v_json(&f->v, f->next++, 1, o);
}
static inline int64_t feed_int(Feed *f) {
    if (f->next >= f->v.rows || f->v.kind != W5V_NUMBERS || f->v.k == 'f' || (f->v.valid && !f->v.valid[f->next])) return -1;
    int64_t x = f->v.k == 'i' ? get_i(f->v.data + f->next * f->v.w, f->v.w) : (int64_t)rd2_get_u(f->v.data + f->next * f->v.w, f->v.w);
    f->next++;
    return x;
}

static inline int dpl5_load(W5R *r, uint32_t col, char ***strs_out, uint32_t **lens_out, uint32_t *n_out, uint8_t **raw_keep) {
    *strs_out = NULL; *lens_out = NULL; *n_out = 0; *raw_keep = NULL;
    uint32_t ne = w5r_next(r);
    for (uint32_t q = 0; q < ne; q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fl; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &c, &cr, &fl, &dt, &dl);
        if (c != (int64_t)col || nl != 12 || memcmp(nm, "vcol.docpool", 12)) continue;
        if (dl < 16 || memcmp(dt, "DPL5", 4) || dt[4] != 1) return -1;
        uint8_t flags = dt[5];
        uint32_t rlen, cnt;
        memcpy(&rlen, dt + 8, 4); memcpy(&cnt, dt + 12, 4);
        uint8_t *raw = NULL;
        if (flags & 1) {
            if (rlen > default_limit()) return -1;
            raw = (uint8_t *)rd2_xmalloc((size_t)rlen + 1);
            size_t got = ZSTD_decompress(raw, rlen, dt + 16, dl - 16);
            if (ZSTD_isError(got) || got != rlen) { free(raw); return -1; }
            *raw_keep = raw;
        } else {
            if (dl - 16 != rlen) return -1;
            raw = (uint8_t *)(dt + 16);
        }
        if (cnt > rlen) { free(*raw_keep); *raw_keep = NULL; return -1; }      /* a text takes at least the byte of its length */
        char **strs = (char **)rd2_xcalloc(((size_t)cnt + 1) * sizeof *strs);
        uint32_t *lens = (uint32_t *)rd2_xcalloc(((size_t)cnt + 1) * 4);
        uint64_t at = 0;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t sl = 0;
            if (dp_get_uleb(raw, rlen, &at, &sl) || at + sl > rlen) { free(strs); free(lens); free(*raw_keep); *raw_keep = NULL; return -1; }
            strs[i] = (char *)(raw + at);
            lens[i] = sl;
            at += sl;
        }
        if (at != rlen) { free(strs); free(lens); free(*raw_keep); *raw_keep = NULL; return -1; }
        *strs_out = strs; *lens_out = lens; *n_out = cnt;
        return 0;
    }
    return 0;
}

/* rows from..to of the documents: every thread has its own place in the values of the paths */
typedef struct {
    uint64_t from, to; const uint8_t *valid; uint32_t np; const rd2_Path *paths; const uint8_t *used; const Feed *all; const rd2_Pieces *pc;
    char **dpool_s; const uint32_t *dpool_l; uint64_t *ends; WJBuf out; int rc;
} DocJob;
static void doc_job(uint64_t z, void *ctx) {
    DocJob *j = (DocJob *)ctx + z;
    const uint8_t *valid = j->valid, *used = j->used; const uint32_t np = j->np; const rd2_Path *paths = j->paths; const rd2_Pieces *pc = j->pc;
    char **dpool_s = j->dpool_s; const uint32_t *dpool_l = j->dpool_l; uint64_t *ends = j->ends;
    Feed *feed = (Feed *)rd2_xmalloc((np + 1) * sizeof *feed);
    uint64_t *took = (uint64_t *)rd2_xcalloc((np + 1) * 8);
    memcpy(feed, j->all, (np + 1) * sizeof *feed);
    for (uint32_t k = 0; k < np; k++) if (used[k]) for (uint64_t q = 0; q < j->from; q++) if (!valid || valid[q]) feed[k].next += feed[k].n[q];
    WJBuf out = {0}, text = {0};
    WJDoc d; wj_init(&d);
    j->rc = -1;
    for (uint64_t q = j->from; q < j->to; q++) {
        if (valid && !valid[q]) { ends[q] = out.n; continue; }
        text.n = 0;
        memset(took, 0, (np + 1) * 8);
        wjb_put(&text, pc[q].head, pc[q].hlen);
        for (uint32_t h = 0; h < pc[q].n; h++) {
            const Hole *x = &pc[q].holes[h];
            if (x->kind == 1) {
                if (feed_text(&feed[x->h[0]], &text)) goto done;
                took[x->h[0]]++;
            } else if (x->kind == 2) {
                Feed *a = &feed[x->h[0]];
                int64_t n = feed_int(a);
                Feed *b = &feed[x->h[1]];
                if (n < 0 || (uint64_t)n > b->n[q]) goto done;
                took[x->h[0]]++; took[x->h[1]] += (uint64_t)n;
                wjb_put(&text, "[", 1);
                for (int64_t j = 0; j < n; j++) { if (j) wjb_put(&text, ",", 1); if (feed_text(b, &text)) goto done; }
                wjb_put(&text, "]", 1);
            } else if (x->kind == 3) {
                wjb_put(&text, dpool_s[x->h[0]], dpool_l[x->h[0]]);
            } else if (x->kind == 4) {
                Feed *a = &feed[x->h[0]];
                int64_t n = feed_int(a);
                if (n < 0) goto done;
                took[x->h[0]]++;
                for (uint32_t f = 0; f < x->nfields; f++) {
                    if ((uint64_t)n > feed[x->fields[f]].n[q]) goto done;
                    took[x->fields[f]] += (uint64_t)n;
                }
                wjb_put(&text, "[", 1);
                for (int64_t r0 = 0; r0 < n; r0++) {
                    if (r0) wjb_put(&text, ",", 1);
                    wjb_put(&text, "{", 1);
                    for (uint32_t f = 0; f < x->nfields; f++) {
                        if (f) wjb_put(&text, ",", 1);
                        const uint8_t *pp = paths[x->fields[f]].path;
                        uint32_t pl = paths[x->fields[f]].plen;
                        uint32_t ks = pl;
                        while (ks > 0 && pp[ks - 1] != '.') ks--;
                        wj_quote(pp + ks, pl - ks, 1, &text);
                        wjb_put(&text, ":", 1);
                        if (feed_text(&feed[x->fields[f]], &text)) goto done;
                    }
                    wjb_put(&text, "}", 1);
                }
                wjb_put(&text, "]", 1);
            }
            wjb_put(&text, x->rest, x->rlen);
        }
        for (uint32_t k = 0; k < np; k++) if (used[k] && feed[k].n[q] != took[k]) goto done;
        wj_clear(&d);
        int64_t root = wj_parse(&d, text.p ? text.p : (const uint8_t *)"", text.n);
        if (root < 0 || wj_dump(&d, (uint64_t)root, 0, &out)) goto done;
        ends[q] = out.n;
    }
    j->out = out; out.p = NULL;
    j->rc = 0;
done:
    free(feed); free(took); free(out.p); free(text.p); wj_free(&d);
}
int w5_documents(W5R *r, uint32_t i, uint64_t start, uint64_t count, const uint8_t *valid, W5Val *o, char *err, size_t errlen) {
    int s = w5r_kid(r, i, rd2_SKELETON);
    W5Val sk;
    if (w5r_col_values(r, (uint32_t)s, start, count, &sk, err, errlen)) return -1;
    rd2_Path *paths;
    uint32_t np = paths_of(r, i, &paths);
    char **dpool_s = NULL; uint32_t *dpool_l = NULL, npool = 0; uint8_t *dpool_keep = NULL;
    if (dpl5_load(r, i, &dpool_s, &dpool_l, &npool, &dpool_keep)) {
        free(paths); w5v_free(&sk);
        return rd2_fail(err, errlen, "bad document pool");
    }
    Feed *feed = (Feed *)rd2_xcalloc((np + 1) * sizeof *feed);
    uint8_t *used = (uint8_t *)rd2_xcalloc(np + 1);
    rd2_Pieces *pc = (rd2_Pieces *)rd2_xcalloc((count + 1) * sizeof *pc);
    int rc = -1;
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)rd2_xmalloc(count * 8 + 8);
    for (uint64_t q = 0; q < count; q++) {
        if (valid && !valid[q]) continue;
        uint64_t a = q ? sk.ends[q - 1] : 0;
        if (pieces(sk.bytes + a, sk.ends[q] - a, np, npool, &pc[q])) { rd2_fail(err, errlen, "bad document skeleton"); goto done; }
        for (uint32_t h = 0; h < pc[q].n; h++) {
            const Hole *x = &pc[q].holes[h];
            if (x->kind == 1) used[x->h[0]] = 1;
            else if (x->kind == 2) { used[x->h[0]] = 1; used[x->h[1]] = 1; }
            else if (x->kind == 4) { used[x->h[0]] = 1; for (uint32_t j = 0; j < x->nfields; j++) used[x->fields[j]] = 1; }
        }
    }
    for (uint32_t k = 0; k < np; k++) if (used[k] && rd2_path_values(r, paths[k].col, start, count, &feed[k], err, errlen)) goto done;
    {
        uint64_t t = (uint64_t)threads_for(0), at = 0;
        if (t > 8) t = 8;
        if (t > count / 512) t = count / 512 ? count / 512 : 1;
        DocJob j[8]; memset(j, 0, sizeof j);
        for (uint64_t z = 0; z < t; z++) j[z] = (DocJob){.from = count / t * z, .to = z + 1 == t ? count : count / t * (z + 1), .valid = valid, .np = np, .paths = paths, .used = used, .all = feed, .pc = pc, .dpool_s = dpool_s, .dpool_l = dpool_l, .ends = ends};
        w5_map((int)t, t, doc_job, j);
        int bad = 0;
        for (uint64_t z = 0; z < t; z++) { bad |= j[z].rc; at += j[z].out.n; }
        if (!bad) {
            if (t == 1) { out = j[0].out; j[0].out.p = NULL; }
            else {
                out.p = (uint8_t *)rd2_xmalloc(at + 1); out.n = 0;
                for (uint64_t z = 0; z < t; z++) {
                    if (j[z].out.n) memcpy(out.p + out.n, j[z].out.p, j[z].out.n);
                    for (uint64_t q = j[z].from; q < j[z].to; q++) ends[q] += out.n;
                    out.n += j[z].out.n;
                }
            }
        }
        for (uint64_t z = 0; z < t; z++) free(j[z].out.p);
        if (bad) { rd2_fail(err, errlen, "bad document skeleton"); goto done; }
    }
    o->kind = W5V_BYTES; o->json = 1; o->rows = count;
    o->bytes = out.p ? out.p : (uint8_t *)rd2_xmalloc(1); out.p = NULL;
    o->ends = ends; ends = NULL;
    rc = 0;
done:
    for (uint32_t k = 0; k < np; k++) { w5v_free(&feed[k].v); free(feed[k].n); }
    for (uint64_t q = 0; q < count; q++) { for (uint32_t h = 0; h < pc[q].n; h++) free(pc[q].holes[h].fields); free(pc[q].holes); }
    free(feed); free(used); free(pc); free(paths); free(out.p); free(ends);
    free(dpool_s); free(dpool_l); free(dpool_keep);
    w5v_free(&sk);
    return rc;
}

/* ---------------------------------------------------------------- nested tables */

int w5_tables(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    uint64_t *b, *n;
    if (w5r_spans(r, i, start, count, &b, &n, err, errlen)) return -1;
    uint64_t first = count ? b[0] : 0, total = 0;
    for (uint64_t q = 0; q < count; q++) total += n[q];
    free(b);
    const uint32_t *k; uint32_t nk, nc;
    const V5Col *c = w5r_cols(r, &nc);
    w5r_kids(r, i, &k, &nk);
    W5Val *cols = (W5Val *)rd2_xcalloc((nk + 1) * sizeof *cols);
    uint32_t *which = (uint32_t *)rd2_xcalloc((nk + 1) * 4), m = 0;
    int rc = -1;
    WJBuf out = {0};
    uint64_t *ends = (uint64_t *)rd2_xmalloc(count * 8 + 8);
    for (uint32_t j = 0; j < nk; j++) {
        if (c[k[j]].role != rd2_VALUES) continue;
        if (w5r_col_values(r, k[j], first, total, &cols[m], err, errlen)) goto done;
        which[m++] = k[j];
    }
    uint64_t at = 0;
    for (uint64_t q = 0; q < count; q++) {
        if (o->valid && !o->valid[q]) { at += n[q]; ends[q] = out.n; continue; }
        wjb_put(&out, "[", 1);
        for (uint64_t e = 0; e < n[q]; e++, at++) {
            if (e) wjb_put(&out, ",", 1);
            wjb_put(&out, "{", 1);
            for (uint32_t j = 0; j < m; j++) {
                uint32_t ll;
                const uint8_t *l = w5r_label(r, which[j], &ll);
                if (j) wjb_put(&out, ",", 1);
                wj_quote(l, ll, 0, &out);
                wjb_put(&out, ":", 1);
                if (w5v_json(&cols[j], at, 0, &out)) { rd2_fail(err, errlen, "a value JSON cannot hold"); goto done; }
            }
            wjb_put(&out, "}", 1);
        }
        wjb_put(&out, "]", 1);
        ends[q] = out.n;
    }
    o->kind = W5V_BYTES; o->json = 1; o->rows = count;
    o->bytes = out.p ? out.p : (uint8_t *)rd2_xmalloc(1); out.p = NULL;
    o->ends = ends; ends = NULL;
    rc = 0;
done:
    for (uint32_t j = 0; j < m + 1 && j <= nk; j++) w5v_free(&cols[j]);
    free(cols); free(which); free(n); free(ends); free(out.p);
    return rc;
}

/* ---------------------------------------------------------------- find */

typedef struct { char k; int64_t i; uint64_t u; double f; } Bound;
/* optional "vcol.hashdir" probe: returns 1 if valid hash directory exists and populates mask[0..total_chunks-1] */
static inline int hdi5_lookup(W5R *r, uint32_t named_col, uint32_t target_col, const uint8_t *hash_buf, uint64_t hash_len, uint8_t **mask_out, uint32_t *nchunks_out) {
    *mask_out = NULL; *nchunks_out = 0;
    uint32_t next = w5r_next(r);
    const uint8_t *data = NULL; uint64_t len = 0;
    for (uint32_t q = 0; q < next; q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t col; int cr, fl; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &col, &cr, &fl, &dt, &dl);
        if (col == (int64_t)named_col && nl == 12 && !memcmp(nm, "vcol.hashdir", 12)) { data = dt; len = dl; break; }
    }
    if (!data || len < 24 || memcmp(data, "HDI5", 4)) return 0;
    uint8_t ver = data[4], cw = data[5], bits = data[6], flags = data[7];
    if (ver != 1 || !(cw == 1 || cw == 2 || cw == 4) || bits > 20 || flags != 0) return 0;
    uint32_t nent, total_chunks;
    memcpy(&nent, data + 8, 4);
    memcpy(&total_chunks, data + 12, 4);
    uint64_t nb = 1ull << bits;
    if (len != 24ull + 4ull * (nb + 1) + (uint64_t)nent * (1ull + cw)) return 0;
    uint32_t nc;
    const V5Col *c = &w5r_cols(r, &nc)[target_col];
    V5File *f = w5r_core(r);
    char te[64];
    uint64_t real_chunks = 0;
    for (uint32_t pk = 0; pk < c->parts; pk++) {
        V5Part p;
        if (v5_part(f, target_col, pk, &p, te, sizeof te)) return 0;
        real_chunks += p.chunks;
    }
    if (real_chunks != total_chunks || !total_chunks) return 0;
    const uint8_t *offs = data + 24, *ents = offs + 4ull * (nb + 1);
    uint32_t o0, oend;
    memcpy(&o0, offs, 4);
    memcpy(&oend, offs + 4ull * nb, 4);
    if (o0 != 0 || oend != nent) return 0;
    uint8_t h8[8];
    w5_blake2b(h8, 8, data + 16, 8, hash_buf, (size_t)hash_len);
    uint64_t h; memcpy(&h, h8, 8);
    uint64_t bk = bits ? (h >> (64 - bits)) : 0;
    uint8_t tag = (uint8_t)(h & 0xFFu);
    uint32_t a, b;
    memcpy(&a, offs + 4ull * bk, 4);
    memcpy(&b, offs + 4ull * (bk + 1), 4);
    if (a > b || b > nent) return 0;
    uint8_t *mask = (uint8_t *)rd2_xcalloc(total_chunks);
    for (uint32_t k = a; k < b; k++) {
        const uint8_t *e = ents + (uint64_t)k * (1ull + cw);
        if (e[0] != tag) continue;
        uint32_t cid = 0;
        for (uint32_t j = 0; j < cw; j++) cid |= (uint32_t)e[1 + j] << (8 * j);
        if (cid >= total_chunks) { free(mask); return 0; }
        mask[cid] = 1;
    }
    *mask_out = mask;
    *nchunks_out = total_chunks;
    return 1;
}
static inline int hdi5_lookup_num(W5R *r, uint32_t named_col, uint32_t target_col, uint8_t kind, uint64_t bits, uint8_t **mask_out, uint32_t *nchunks_out) {
    uint8_t in[9];
    in[0] = kind;
    for (int j = 0; j < 8; j++) in[1 + j] = (uint8_t)(bits >> (8 * j));
    return hdi5_lookup(r, named_col, target_col, in, 9, mask_out, nchunks_out);
}
static inline int hdi5_lookup_bytes(W5R *r, uint32_t named_col, uint32_t target_col, const uint8_t *s, uint64_t n, uint8_t **mask_out, uint32_t *nchunks_out) {
    uint8_t stack[256], *b = n + 1 <= sizeof stack ? stack : (uint8_t *)rd2_xmalloc(n + 1);
    b[0] = 's'; if (n) memcpy(b + 1, s, n);
    int rc = hdi5_lookup(r, named_col, target_col, b, n + 1, mask_out, nchunks_out);
    if (b != stack) free(b);
    return rc;
}

/* which of n values lie between the limits, or are among the wanted numbers: first + their places go to out, which has room for n + 8 */
static uint64_t compare(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, char kind, int w, Bound lo, Bound hi, const uint8_t *ids, uint64_t nids) {
    const VKernels *k = vk();
    uint64_t m = 0;
    if (ids && kind == 'u' && w <= 4) return k->mark(out, x, n, first, (unsigned)w, ids, nids);     /* nothing outside the limits is wanted */
    if (kind == 'f' && w == 8) return k->rangef8(out, x, n, first, lo.f, hi.f);
    if (kind == 'f' && w == 4) {                                     /* the limits as f4, rounded inwards */
        float a = (float)lo.f, b = (float)hi.f;
        if (a < lo.f) a = nextafterf(a, INFINITY);
        if (b > hi.f) b = nextafterf(b, -INFINITY);
        return k->rangef4(out, x, n, first, a, b);
    }
    if (kind != 'f' && !ids) {                                       /* the limits cut to the type; the difference of both fits into it */
        uint64_t a, span;
        if (kind == 'i') {
            const int64_t top = w == 8 ? INT64_MAX : ((int64_t)1 << (8 * w - 1)) - 1, low = -top - 1;
            if (lo.i > hi.i || lo.i > top || hi.i < low) return 0;
            const int64_t p = lo.i < low ? low : lo.i, q = hi.i > top ? top : hi.i;
            a = (uint64_t)p; span = (uint64_t)q - (uint64_t)p;
        } else {
            const uint64_t top = w == 8 ? UINT64_MAX : (1ull << 8 * w) - 1;
            if (lo.u > hi.u || lo.u > top) return 0;
            a = lo.u; span = (hi.u > top ? top : hi.u) - a;
        }
        if (w == 1) return k->range8(out, x, n, first, (uint8_t)a, (uint8_t)span);
        if (w == 2) return k->range16(out, x, n, first, (uint16_t)a, (uint16_t)span);
        if (w == 4) return k->range32(out, x, n, first, (uint32_t)a, (uint32_t)span);
        if (w == 8) return k->range64(out, x, n, first, a, span);
    }
    for (uint64_t e = 0; e < n; e++) {
        const uint8_t *v = x + e * (uint64_t)w;
        int hit;
        if (kind == 'f') { double a = get_f(v, w); hit = a >= lo.f && a <= hi.f; }
        else if (kind == 'i') { int64_t a = get_i(v, w); hit = a >= lo.i && a <= hi.i; }
        else { uint64_t a = rd2_get_u(v, w); hit = a >= lo.u && a <= hi.u; if (hit && ids) hit = a < nids && ids[a]; }
        out[m] = first + e; m += (uint64_t)hit;
    }
    return m;
}
typedef struct { uint64_t *p, n, cap; } Hits;
typedef struct { uint32_t i; char kind; int w; Bound lo, hi; const uint8_t *ids; uint64_t nids; const uint64_t *st, *ct, *from; Hits *hits; } RangeJob;
/* ranges from[k] .. from[k + 1]: a chunk is compared as soon as it is unpacked, while it is in the cache */
static int scan_piece(V5File *f, uint64_t k, void *p, char *err, size_t errlen) {
    const RangeJob *j = (const RangeJob *)p;
    Hits *h = &j->hits[k];
    uint8_t *x = NULL; uint64_t room = 0;
    for (uint64_t q = j->from[k]; q < j->from[k + 1]; q++) for (uint64_t at = 0, take; at < j->ct[q]; at += take) {
        take = j->ct[q] - at < 1u << 20 ? j->ct[q] - at : 1u << 20;
        const uint64_t bytes = take * (uint64_t)j->w, row = j->st[q] + at;
        if (bytes > room) { free(x); x = (uint8_t *)rd2_xmalloc(bytes); room = bytes; }
        if (chunk_rows(f, j->i, row, take, (uint64_t)j->w, x, err, errlen)) { free(x); return -1; }
        if (h->cap - h->n < take + 8) { h->cap = h->cap + h->cap / 2 + take + 8; h->p = (uint64_t *)rd2_xrealloc(h->p, h->cap * 8); }
        h->n += compare(h->p + h->n, x, take, row, j->kind, j->w, j->lo, j->hi, j->ids, j->nids);
    }
    free(x);
    return 0;
}
static int scan_part(V5File *f, uint32_t i, char kind, int w, Bound lo, Bound hi, const uint8_t *ids, uint64_t nids, const uint64_t *st, const uint64_t *ct, uint64_t m, uint64_t **out, uint64_t *n, uint64_t *cap, char *err, size_t errlen) {
    uint64_t all = 0, np = 0, had = 0;
    if (!m) return 0;
    const V5Col *c = &f->cols[i].c;
    if (c->width != (uint32_t)w) return rd2_fail(err, errlen, "a column has no data");
    for (uint64_t q = 0; q < m; q++) { if (st[q] > c->rows || ct[q] > c->rows - st[q]) return rd2_fail(err, errlen, "rows out of range"); all += ct[q]; }
    int t = all * (uint64_t)w < 8 * PAR_PIECE || m < 2 ? 1 : par_threads(f);
    const uint64_t least = t < 2 ? UINT64_MAX : PAR_PIECE / (uint64_t)w > all / (8 * (uint64_t)t) ? PAR_PIECE / (uint64_t)w : all / (8 * (uint64_t)t);      /* rows of a piece */
    uint64_t *from = (uint64_t *)rd2_xmalloc((m + 1) * 8);
    from[0] = 0;
    for (uint64_t q = 0; q < m; q++) { had += ct[q]; if (had >= least && q + 1 < m) { from[++np] = q + 1; had = 0; } }
    from[++np] = m;
    RangeJob j = {i, kind, w, lo, hi, ids, nids, st, ct, from, (Hits *)rd2_xcalloc(np * sizeof(Hits))};
    const int rc = par_run(f, t, np, scan_piece, &j, err, errlen);
    if (!rc && !*n && np == 1) { free(*out); *out = j.hits[0].p; *n = j.hits[0].n; *cap = j.hits[0].cap; j.hits[0].p = NULL; }
    else if (!rc) {
        uint64_t sum = *n;
        for (uint64_t k = 0; k < np; k++) sum += j.hits[k].n;
        if (sum > *cap) { *out = (uint64_t *)rd2_xrealloc(*out, sum * 8); *cap = sum; }
        for (uint64_t k = 0; k < np; k++) { if (j.hits[k].n) memcpy(*out + *n, j.hits[k].p, j.hits[k].n * 8); *n += j.hits[k].n; }
    }
    for (uint64_t k = 0; k < np; k++) free(j.hits[k].p);
    free(j.hits); free(from);
    return rc;
}

/* the unit of a datetime column, -1: it has none */
static int dt_unit(W5R *r, uint32_t i) {
    static const char *const units[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
    WJDoc d; wj_init(&d);
    int unit = -1;
    const int64_t m = w5r_meta(r, i, &d);
    if (m >= 0) {
        uint64_t *ks, *vs;
        const uint32_t n = wj_items(&d, (uint64_t)m, &ks, &vs);
        for (uint32_t q = 0; q < n; q++)
            if (d.node[ks[q]].v.s.b == 8 && !memcmp(d.text + d.node[ks[q]].v.s.a, "datetime", 8) && d.node[vs[q]].t == WJ_STR)
                for (int z = 0; z < 10; z++) if (d.node[vs[q]].v.s.b == strlen(units[z]) && !memcmp(d.text + d.node[vs[q]].v.s.a, units[z], strlen(units[z]))) unit = z;
        free(ks); free(vs);
    }
    wj_free(&d);
    return unit;
}
/* 'i', 'u', 'f': a column of numbers that are stored as they are; 0: another one */
static char plain_kind(W5R *r, uint32_t i) {
    uint32_t nc;
    const V5Col *c = &w5r_cols(r, &nc)[i];
    if (c->rank || !c->width || w5r_kid(r, i, rd2_INDEX) >= 0) return 0;
    return (c->dtype >= 0x40 && c->dtype <= 0x43) || c->dtype >= T_DEC ? 'i' : c->dtype >= 0x50 && c->dtype <= 0x53 ? 'u' : c->dtype == 0x62 || c->dtype == 0x63 ? 'f' : 0;
}
static int bits_before(char kind, uint64_t a, uint64_t b) {
    if (kind == 'i') return (int64_t)a < (int64_t)b;
    if (kind == 'u') return a < b;
    double x, y; memcpy(&x, &a, 8); memcpy(&y, &b, 8);
    return x < y;
}
static int bits_rise(char kind, uint64_t a, uint64_t b) {             /* a <= b; never with a NaN */
    double x, y; memcpy(&x, &a, 8); memcpy(&y, &b, 8);
    return kind == 'f' ? x <= y : !bits_before(kind, b, a);
}
/* the least and the largest of column k, as its level tables have them (nulls count with what is stored for them): 'i', 'u' or 'f', and the 8 bytes of each.
 * rising: every stretch of rows that the tables know begins where the one before ended, or later. 0: not known without reading the column */
static char w5r_ends_of(W5R *r, uint32_t k, uint64_t *lo, uint64_t *hi, int *rising) {
    uint32_t nc, any = 0;
    if (k >= w5r_ncols(r)) return 0;
    const uint32_t i = w5r_named(r, k);
    const V5Col *c = &w5r_cols(r, &nc)[i];
    const char kind = plain_kind(r, i);
    *rising = 1;
    if (!kind) return 0;
    for (uint32_t pk = 0; pk < c->parts; pk++) {
        V5Part p; char e[128]; int64_t col = -1;
        if (v5_part(w5r_core(r), i, pk, &p, e, sizeof e) || !(p.flags & 4) || p.levels < 2) return 0;
        for (uint32_t q = 0; q < p.ncols && 8 + 4ull * q + 4 <= p.tables_len; q++) { uint32_t v; memcpy(&v, p.tables + 8 + 4 * q, 4); if (v == i) col = q; }
        uint64_t div = 1;
        for (uint32_t q = 1; q < p.levels - 1; q++) div *= 256;
        const uint64_t nodes = (p.chunks + div - 1) / div, at = 8 + (4ull * p.ncols + 7) / 8 * 8 + 16 * nodes * (uint64_t)col;
        if (col < 0 || !nodes || at + 16 * nodes > p.tables_len) return 0;
        for (uint64_t q = 0; q < nodes; q++) {
            uint64_t a, b; memcpy(&a, p.tables + at + 16 * q, 8); memcpy(&b, p.tables + at + 16 * q + 8, 8);
            if (kind == 'f') { double x, y; memcpy(&x, &a, 8); memcpy(&y, &b, 8); if (isnan(x) || isnan(y)) return 0; }
            if (any && bits_before(kind, a, *hi)) *rising = 0;
            if (!any || bits_before(kind, a, *lo)) *lo = a;
            if (!any || bits_before(kind, *hi, b)) *hi = b;
            any = 1;
        }
    }
    return any ? kind : 0;
}
typedef struct { uint64_t lo, hi, first, rows; } W5Chunk;
/* the least and the largest of every chunk of column k, and about which rows it has, behind those in *o. 0: the tables do not say it; what was there stays */
static char w5r_chunk_ends(W5R *r, uint32_t k, W5Chunk **o, uint64_t *n) {
    uint32_t nc; char e[128];
    if (k >= w5r_ncols(r)) return 0;
    const uint32_t i = w5r_named(r, k); const V5Col *c = &w5r_cols(r, &nc)[i]; const char kind = plain_kind(r, i); const uint64_t was = *n; uint64_t all = 0;
    for (uint32_t pk = 0; pk < c->parts && kind; pk++) {
        V5Part p; int64_t col = -1;
        if (v5_part(w5r_core(r), i, pk, &p, e, sizeof e) || !(p.flags & 4) || p.levels < 2 || !p.chunks) { *n = was; return 0; }
        for (uint32_t q = 0; q < p.ncols && 8 + 4ull * q + 4 <= p.tables_len; q++) { uint32_t v; memcpy(&v, p.tables + 8 + 4 * q, 4); if (v == i) col = q; }
        uint64_t at = 8 + (4ull * p.ncols + 7) / 8 * 8;
        for (uint32_t level = p.levels - 1; level > 1; level--) { uint64_t div = 1; for (uint32_t q = 1; q < level; q++) div *= 256; at += 16 * ((p.chunks + div - 1) / div) * p.ncols; }      /* the last level: one for each chunk */
        at += 16ull * p.chunks * (uint64_t)col;
        if (col < 0 || at + 16ull * p.chunks > p.tables_len) { *n = was; return 0; }
        *o = (W5Chunk *)rd2_xrealloc(*o, (size_t)(*n + p.chunks) * sizeof **o);
        for (uint64_t q = 0; q < p.chunks; q++) { W5Chunk *x = &(*o)[(*n)++]; memcpy(&x->lo, p.tables + at + 16 * q, 8); memcpy(&x->hi, p.tables + at + 16 * q + 8, 8); }
        all += p.chunks;
    }
    for (uint64_t q = was; q < *n; q++) { const uint64_t one = (c->rows + all - 1) / all; (*o)[q].first = (q - was) * one; (*o)[q].rows = one; }
    return kind;
}
static int w5r_bounds(W5R *r, uint32_t k, __int128 *lo, __int128 *hi) {
    uint64_t a, b; int rising;
    const char kind = w5r_ends_of(r, k, &a, &b, &rising);
    if ((kind != 'i' && kind != 'u') || w5r_dtype(r, k) >= T_DEC) return 0;
    *lo = kind == 'i' ? (__int128)(int64_t)a : (__int128)a; *hi = kind == 'i' ? (__int128)(int64_t)b : (__int128)b;
    return 1;
}
/* rows of column i whose stored value lies in [low, high], chunks ruled out by the level tables or chunk_mask are not read; ids: only these values */
static inline int scan(W5R *r, uint32_t i, char kind, int w, Bound lo, Bound hi, const uint8_t *ids, uint64_t nids, const uint8_t *chunk_mask, uint64_t **rows, uint64_t *nrows, char *err, size_t errlen) {
    uint32_t nc;
    const V5Col *c = &w5r_cols(r, &nc)[i];
    uint64_t *out = NULL, n = 0, cap = 0, gbase = 0;
    V5File *f = w5r_core(r);
    for (uint32_t pk = 0; pk < c->parts; pk++) {
        V5Part p;
        if (v5_part(f, i, pk, &p, err, errlen)) { free(out); return -1; }
        uint64_t nch = p.chunks, *take = (uint64_t *)rd2_xmalloc(nch * 8 + 8), nt = 0;
        uint64_t head = 8 + (4ull * p.ncols + 7) / 8 * 8;
        if (p.flags & 4) {
            const uint8_t *t = p.tables;
            int64_t col = -1;
            for (uint32_t q = 0; q < p.ncols && 8 + 4ull * q + 4 <= p.tables_len; q++) { uint32_t v; memcpy(&v, t + 8 + 4 * q, 4); if (v == i) col = q; }
            if (col < 0) { free(take); free(out); return rd2_fail(err, errlen, "bad level table"); }
            uint64_t at = head;
            int all = 1;
            for (uint32_t level = p.levels - 1; level >= 1; level--) {
                uint64_t div = 1;
                for (uint32_t q = 1; q < level; q++) div *= 256;
                uint64_t nodes = (nch + div - 1) / div, base = at + 16 * nodes * (uint64_t)col;
                if (base + 16 * nodes > p.tables_len) { free(take); free(out); return rd2_fail(err, errlen, "bad level table"); }
                uint64_t *next = (uint64_t *)rd2_xmalloc(nodes * 8 + 8), nn = 0;
                uint64_t prev_n = all ? nodes : nt;
                for (uint64_t q = 0; q < (all ? nodes : nt * 256); q++) {
                    uint64_t node = all ? q : take[q / 256] * 256 + q % 256;
                    if (node >= nodes) continue;
                    const uint8_t *e = t + base + 16 * node;
                    int keep;
                    if (kind == 'f') { double a, b; memcpy(&a, e, 8); memcpy(&b, e + 8, 8); keep = a <= hi.f && b >= lo.f; }
                    else if (kind == 'i') { int64_t a, b; memcpy(&a, e, 8); memcpy(&b, e + 8, 8); keep = a <= hi.i && b >= lo.i; }
                    else { uint64_t a, b; memcpy(&a, e, 8); memcpy(&b, e + 8, 8); keep = a <= hi.u && b >= lo.u; }
                    if (keep) next[nn++] = node;
                }
                (void)prev_n;
                free(take); take = next; nt = nn; all = 0;
                at += 16 * nodes * p.ncols;
            }
            if (all) { for (uint64_t q = 0; q < nch; q++) take[q] = q; nt = nch; }
        } else { for (uint64_t q = 0; q < nch; q++) take[q] = q; nt = nch; }
        if (chunk_mask) {
            uint64_t nw = 0;
            for (uint64_t q = 0; q < nt; q++) if (chunk_mask[gbase + take[q]]) take[nw++] = take[q];
            nt = nw;
        }
        if (!nt) { free(take); gbase += nch; continue; }
        /* the first row of every chunk */
        uint64_t *first = (uint64_t *)rd2_xmalloc((nch + 1) * 8);
        if (p.flags & 2) {
            uint64_t at = 0;
            if (p.flags & 4) {
                at = head;
                for (uint32_t k = 1; k < p.levels; k++) { uint64_t div = 1; for (uint32_t q = 1; q < k; q++) div *= 256; at += 16ull * p.ncols * ((nch + div - 1) / div); }
            }
            uint64_t g = (p.rows + (1ull << p.grain) - 1) >> p.grain;
            if (at + (g + 255) / 256 * 260 > p.tables_len) { free(first); free(take); free(out); return rd2_fail(err, errlen, "bad row map"); }
            const uint8_t *map = p.tables + at;
            for (uint64_t q = 0; q < nt; q++) for (uint64_t ch = take[q]; ch <= take[q] + 1 && ch < nch; ch++) {      /* only of chunks that are read */
                uint64_t lo2 = 0, hi2 = g;
                while (lo2 < hi2) { const uint64_t mid = (lo2 + hi2) / 2; const uint8_t *m = map + mid / 256 * 260; uint32_t b; memcpy(&b, m, 4); if ((uint64_t)b + m[4 + mid % 256] < ch) lo2 = mid + 1; else hi2 = mid; }
                first[ch] = lo2 << p.grain;
            }
            first[nch] = p.rows;
        } else {
            for (uint64_t q = 0; q < nt; q++) for (uint64_t ch = take[q]; ch <= take[q] + 1 && ch <= nch; ch++) { uint64_t v = p.chunk < 64 ? ch << p.chunk : 0; first[ch] = ch && (v >> p.chunk != ch || v > p.rows) ? p.rows : v; }
            first[nch] = p.rows;
        }
        uint64_t *st = (uint64_t *)rd2_xmalloc(nt * 8 + 8), *ct = (uint64_t *)rd2_xmalloc(nt * 8 + 8), m = 0;
        for (uint64_t q = 0; q < nt; q++) {
            if (take[q] >= nch || first[take[q] + 1] < first[take[q]]) { free(st); free(ct); free(first); free(take); free(out); return rd2_fail(err, errlen, "bad row map"); }
            uint64_t a = first[take[q]] + p.first, cnt = first[take[q] + 1] - first[take[q]];
            if (cnt) { st[m] = a; ct[m] = cnt; m++; }
        }
        const int rc = scan_part(f, i, kind, w, lo, hi, ids, nids, st, ct, m, &out, &n, &cap, err, errlen);
        free(st); free(ct); free(first); free(take);
        if (rc) { free(out); return -1; }
        gbase += nch;
    }
    *rows = out; *nrows = n;
    return 0;
}
static inline int parse_int(const uint8_t *s, uint64_t n, __int128 *out) {
    uint64_t k = 0; int neg = 0;
    if (k < n && (s[k] == '-' || s[k] == '+')) neg = s[k++] == '-';
    if (k == n) return 0;
    __int128 v = 0;
    for (; k < n; k++) { if (s[k] < '0' || s[k] > '9' || v > ((__int128)1 << 100)) return 0; v = v * 10 + (s[k] - '0'); }
    *out = neg ? -v : v;
    return 1;
}
static inline int parse_double(const uint8_t *s, uint64_t n, double *out) {
    char t[128];
    if (!n || n >= sizeof t) return 0;
    memcpy(t, s, n); t[n] = 0;
    char *e;
    *out = strtod(t, &e);
    return *e == 0;
}
int64_t w5_parse_datetime(const uint8_t *s, uint64_t n, int unit, int *ok);
/* bounds of a whole number column: rounded inwards, cut to the type */
static inline int int_bound(const uint8_t *s, uint64_t n, int up, __int128 *out) {
    if (parse_int(s, n, out)) return 1;
    double d;
    if (!parse_double(s, n, &d) || isnan(d)) return 0;
    if (d > 1e30) { *out = (__int128)1 << 100; return 1; }
    if (d < -1e30) { *out = -((__int128)1 << 100); return 1; }
    *out = (__int128)(up ? ceil(d) : floor(d));
    return 1;
}
static inline int dec_bound(const uint8_t *s, uint64_t n, int places, int up, __int128 *out) {
    /* digits [. digits] [e exp] -> value * 10^places, rounded inwards */
    uint64_t k = 0; int neg = 0, dot = 0, frac = 0, any = 0;
    __int128 m = 0;
    int dropped = 0;
    if (k < n && (s[k] == '-' || s[k] == '+')) neg = s[k++] == '-';
    for (; k < n; k++) {
        if (s[k] >= '0' && s[k] <= '9') { if (m < ((__int128)1 << 100)) { m = m * 10 + (s[k] - '0'); if (dot) frac++; } else if (!dot) return 0; else dropped |= s[k] != '0'; any = 1; }
        else if (s[k] == '.' && !dot) dot = 1;
        else if ((s[k] == 'e' || s[k] == 'E') && any) { __int128 e; if (!parse_int(s + k + 1, n - k - 1, &e) || e > 60 || e < -60) return 0; frac -= (int)e; break; }
        else return 0;
    }
    if (!any) return 0;
    int shift = places - frac;
    for (; shift > 0; shift--) { if (m > ((__int128)1 << 100)) return 0; m *= 10; }
    for (; shift < 0; shift++) { dropped |= m % 10 != 0; m /= 10; }
    if (neg) m = -m;
    if (dropped) { if (up && !neg) m += 1; if (!up && neg) m -= 1; }   /* the true value lies between m and m +- 1 */
    *out = m;
    return 1;
}
static inline int utf8_one(const uint8_t *s, uint64_t n, uint32_t *c) {
    if (!n || !wj_utf8(s, n)) return 0;
    int m = s[0] < 0x80 ? 1 : s[0] >> 5 == 6 ? 2 : s[0] >> 4 == 14 ? 3 : 4;
    if ((uint64_t)m != n) return 0;
    uint32_t v = m == 1 ? s[0] : (s[0] & (0x3Fu >> (m - 1)));
    for (int j = 1; j < m; j++) v = v << 6 | (s[j] & 63);
    *c = v;
    return 1;
}
static inline int bytes_cmp(const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn) { int c = memcmp(a, b, an < bn ? an : bn); return c ? c : (an > bn) - (an < bn); }

/* ---- what a search unpacks and the next one needs again: the different values of a column. Kept in the handle, up to FIND_KEEP bytes for all columns */
#define FIND_KEEP (16ull << 20)
typedef struct FindKeep { int has; uint32_t uses; W5Val t; uint64_t seed, cap; uint32_t *slot; SemTable st; W5TimeTree *tt; } FindKeep;      /* has: 1 texts, 2 a semantic table, 3 a tree of times; slot: places in t by hash, + 1 */
static FindKeep *find_keep(W5R *r, uint32_t i) { if (!r->keep) r->keep = (FindKeep *)rd2_xcalloc((r->ncol + 1ull) * sizeof *r->keep); return &r->keep[i]; }
static void find_forget(W5R *r) {
    for (uint32_t i = 0; r->keep && i < r->ncol; i++) { FindKeep *k = &r->keep[i]; if (k->has == 1) w5v_free(&k->t); if (k->has == 2) sem_table_free(&k->st); if (k->has == 3) w5tt_close(k->tt); free(k->slot); }
    free(r->keep); r->keep = NULL;
}
static int find_room(W5R *r, uint64_t bytes) { if (bytes > FIND_KEEP - r->kept) return 0; r->kept += bytes; return 1; }
/* the place of a text among many different ones: -1: it is not there, -2: look at all of them */
static int64_t find_place(FindKeep *k, const uint8_t *p, uint64_t n) {
    const W5Val *t = &k->t;
    if (k->has != 1 || t->rows < 64 || t->rows > UINT32_MAX / 4 || ++k->uses < 2) return -2;      /* a table by hash pays from the second search on */
    if (!k->slot && k->uses == 2) {
        k->cap = 128;
        while (k->cap < 2 * t->rows) k->cap *= 2;
        if (v9_random_bytes((uint8_t *)&k->seed, 8)) return -2;
        k->slot = (uint32_t *)rd2_xcalloc(k->cap * 4);
        for (uint64_t q = 0; q < t->rows; q++) {
            const uint64_t a = q ? t->ends[q - 1] : 0, len = t->ends[q] - a;
            uint64_t at = w5map_hash(k->seed, t->bytes + a, len) & (k->cap - 1);
            for (; k->slot[at]; at = (at + 1) & (k->cap - 1)) {
                const uint64_t o = k->slot[at] - 1, b = o ? t->ends[o - 1] : 0;
                if (t->ends[o] - b == len && (!len || !memcmp(t->bytes + a, t->bytes + b, len))) { free(k->slot); k->slot = NULL; return -2; }      /* twice in the file: a search has to give both */
            }
            k->slot[at] = (uint32_t)q + 1;
        }
    }
    if (!k->slot) return -2;
    for (uint64_t at = w5map_hash(k->seed, p, n) & (k->cap - 1); k->slot[at]; at = (at + 1) & (k->cap - 1)) {
        const uint64_t o = k->slot[at] - 1, b = o ? t->ends[o - 1] : 0;
        if (t->ends[o] - b == n && (!n || !memcmp(t->bytes + b, p, n))) return (int64_t)o;
    }
    return -1;
}

/* what [low, high] is in the stored values of column i, a column of numbers; tu: its unit, -1: none. -> 1, 0: nothing lies in it, -1: the column or the text is none */
static int struct_find(W5R *r, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen);      /* table/structs.c */
static int structs_verify(W5R *r, char *err, size_t errlen);
static int find_range(W5R *r, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, Bound *lo, Bound *hi, int *tu, char *err, size_t errlen) {
    uint32_t nc;
    const V5Col *c = &w5r_cols(r, &nc)[i];
    const uint32_t d = c->dtype;
    int is_tt = (d == 0x43 && w5r_kid(r, i, rd2_INDEX) >= 0 && w5r_kid(r, i, rd2_UNIQUE) >= 0);
    if ((!c->width && !is_tt) || c->rank || ((d >= 0xE0 && d < T_DEC) || d == T_TEXT)) return rd2_fail(err, errlen, "find does not take a column of type %s", w5r_type_name(d));
    int w = is_tt ? 8 : (int)c->width;
    char kind = d == 0x61 || d == 0x62 || d == 0x63 ? 'f' : (d >= 0x40 && d <= 0x43) || d >= T_DEC ? 'i' : 'u';
    *lo = *hi = (Bound){kind, 0, 0, 0};
    __int128 a, b;
    const int unit = *tu = d == 0x43 ? dt_unit(r, i) : -1;
    if (unit >= 0) {
        int ok1, ok2;
        int64_t x = parse_int(low, ll, &a) ? (int64_t)a : w5_parse_datetime(low, ll, unit, &ok1), y = parse_int(high, hl, &b) ? (int64_t)b : w5_parse_datetime(high, hl, unit, &ok2);
        if (!parse_int(low, ll, &a) && !ok1) return rd2_fail(err, errlen, "not a date");
        if (!parse_int(high, hl, &b) && !ok2) return rd2_fail(err, errlen, "not a date");
        a = x; b = y;
    } else if (d >= T_DEC) {
        if (!dec_bound(low, ll, (int)(d - T_DEC), 1, &a) || !dec_bound(high, hl, (int)(d - T_DEC), 0, &b)) return rd2_fail(err, errlen, "not a number");
    } else if (d >= 0x70 && d <= 0x72) {
        uint32_t x, y;
        if (!utf8_one(low, ll, &x) || !utf8_one(high, hl, &y)) return rd2_fail(err, errlen, "a char is one character");
        a = x; b = y;
    } else if (kind == 'f') {
        if (!parse_double(low, ll, &lo->f) || !parse_double(high, hl, &hi->f)) return rd2_fail(err, errlen, "not a number");
    } else if (d == 0x30) {
        int x = ll == 4 && !memcmp(low, "true", 4) ? 1 : ll == 5 && !memcmp(low, "false", 5) ? 0 : -1, y = hl == 4 && !memcmp(high, "true", 4) ? 1 : hl == 5 && !memcmp(high, "false", 5) ? 0 : -1;
        if (x < 0 && !int_bound(low, ll, 1, &a)) return rd2_fail(err, errlen, "not a bool");
        if (y < 0 && !int_bound(high, hl, 0, &b)) return rd2_fail(err, errlen, "not a bool");
        if (x >= 0) a = x;
        if (y >= 0) b = y;
    } else if (!int_bound(low, ll, 1, &a) || !int_bound(high, hl, 0, &b)) return rd2_fail(err, errlen, "not a number");
    if (kind == 'i') {
        __int128 top = w == 8 ? INT64_MAX : ((__int128)1 << (8 * w - 1)) - 1, bot = -top - 1;
        if (a < bot) a = bot;
        if (b > top) b = top;
        if (a > b) return 0;
        lo->i = (int64_t)a; hi->i = (int64_t)b;
        if (unit >= 0 && lo->i == INT64_MIN) { if (hi->i == INT64_MIN) return 0; lo->i++; }      /* that value stands for "no time": it is in no range */
    } else if (kind == 'u') {
        __int128 top = w == 8 ? (__int128)UINT64_MAX : ((__int128)1 << (8 * w)) - 1;
        if (a < 0) a = 0;
        if (b > top) b = top;
        if (a > b) return 0;
        lo->u = (uint64_t)a; hi->u = (uint64_t)b;
    } else if (!(lo->f <= hi->f)) return 0;
    return 1;
}
/* rows of stored column i. k: its place among the named ones, W5_NONE: it is a part of one, for which there are no hash directories */
static int find_at(W5R *r, uint32_t k, uint32_t i, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    uint32_t nc;
    const V5Col *cs = w5r_cols(r, &nc), *c = &cs[i];
    uint32_t d = c->dtype;
    uint64_t *got = NULL, ng = 0;
    int exact = (ll == hl && !memcmp(low, high, ll));
    if (W5T_IS_STRUCT(d) || d == W5T_BYTE || d == W5T_BYTES || d == W5T_ENUM) return struct_find(r, i, low, ll, high, hl, rows, n, err, errlen);
    if (d == T_TEXT) {
        int x = w5r_kid(r, i, rd2_INDEX), u = w5r_kid(r, i, rd2_UNIQUE);
        uint8_t *hmask = NULL; uint32_t hnchunks = 0;
        if (exact && x >= 0) {
            if (hdi5_lookup_bytes(r, k, (uint32_t)x, low, ll, &hmask, &hnchunks)) {
                int any = 0;
                for (uint32_t z = 0; z < hnchunks; z++) if (hmask[z]) { any = 1; break; }
                if (!any) { free(hmask); return 0; }
            }
        } else if (exact && x < 0) {
            int ec = w5r_kid(r, i, rd2_ENDS), uc = w5r_kid(r, i, rd2_UNITS);
            if (ec >= 0 && uc >= 0 && hdi5_lookup_bytes(r, k, (uint32_t)ec, low, ll, &hmask, &hnchunks)) {
                V5File *f = w5r_core(r);
                uint64_t gbase = 0, cap = 0;
                for (uint32_t pk = 0; pk < cs[ec].parts; pk++) {
                    V5Part p;
                    if (v5_part(f, (uint32_t)ec, pk, &p, err, errlen)) { free(hmask); free(got); return -1; }
                    uint64_t nch = p.chunks;
                    uint64_t *first = (uint64_t *)rd2_xmalloc((nch + 1) * 8);
                    if (p.flags & 2) {
                        uint64_t at = 0, head = 8 + (4ull * p.ncols + 7) / 8 * 8;
                        if (p.flags & 4) {
                            at = head;
                            for (uint32_t lv = 1; lv < p.levels; lv++) { uint64_t div = 1; for (uint32_t q = 1; q < lv; q++) div *= 256; at += 16ull * p.ncols * ((nch + div - 1) / div); }
                        }
                        uint64_t g = (p.rows + (1ull << p.grain) - 1) >> p.grain;
                        uint64_t *of = (uint64_t *)rd2_xmalloc(g * 8 + 8);
                        for (uint64_t q = 0; q < g; q++) { const uint8_t *m = p.tables + at + q / 256 * 260; uint32_t b; memcpy(&b, m, 4); of[q] = (uint64_t)b + m[4 + q % 256]; }
                        for (uint64_t ch = 0; ch < nch; ch++) { uint64_t lo2 = 0, hi2 = g; while (lo2 < hi2) { uint64_t mid = (lo2 + hi2) / 2; if (of[mid] < ch) lo2 = mid + 1; else hi2 = mid; } first[ch] = lo2 << p.grain; }
                        free(of); first[nch] = p.rows;
                    } else {
                        for (uint64_t ch = 0; ch <= nch; ch++) { uint64_t v = p.chunk < 64 ? ch << p.chunk : 0; first[ch] = ch && (v >> p.chunk != ch || v > p.rows) ? p.rows : v; }
                        first[nch] = p.rows;
                    }
                    for (uint64_t ch = 0; ch < nch; ch++) {
                        if (!hmask[gbase + ch]) continue;
                        uint64_t r0 = p.first + first[ch], rcnt = first[ch + 1] - first[ch];
                        if (!rcnt) continue;
                        uint64_t es = r0 ? r0 - 1 : 0, ecnt = rcnt + (r0 ? 1 : 0);
                        uint8_t *eb = w5r_raw(r, (uint32_t)ec, &es, &ecnt, 1, err, errlen);
                        if (!eb) { free(first); free(hmask); free(got); return -1; }
                        uint64_t base_off = r0 ? rd2_get_u(eb, 8) : 0;
                        uint64_t end_off = rd2_get_u(eb + (ecnt - 1) * 8, 8);
                        uint64_t blen = end_off - base_off;
                        uint8_t *ub = blen ? w5r_raw(r, (uint32_t)uc, &base_off, &blen, 1, err, errlen) : (uint8_t *)rd2_xmalloc(1);
                        if (!ub) { free(eb); free(first); free(hmask); free(got); return -1; }
                        for (uint64_t q = 0; q < rcnt; q++) {
                            uint64_t a = (r0 || q) ? rd2_get_u(eb + (r0 ? q : q - 1) * 8, 8) - base_off : 0;
                            uint64_t b = rd2_get_u(eb + (r0 ? q + 1 : q) * 8, 8) - base_off;
                            if (b - a == ll && (!ll || !memcmp(ub + a, low, ll))) {
                                if (ng == cap) { cap = cap * 2 + 64; got = (uint64_t *)rd2_xrealloc(got, cap * 8); }
                                got[ng++] = r0 + q;
                            }
                        }
                        free(ub); free(eb);
                    }
                    free(first);
                    gbase += nch;
                }
                free(hmask);
                int v = w5r_kid(r, i, rd2_VALID);
                if (v >= 0 && ng) {
                    uint64_t *one = (uint64_t *)rd2_xmalloc(ng * 8 + 8);
                    for (uint64_t q = 0; q < ng; q++) one[q] = 1;
                    uint8_t *vx = w5r_raw(r, (uint32_t)v, got, one, ng, err, errlen);
                    free(one);
                    if (!vx) { free(got); return -1; }
                    uint64_t m = 0;
                    for (uint64_t q = 0; q < ng; q++) if (vx[q] == 1) got[m++] = got[q];
                    ng = m;
                    free(vx);
                }
                *rows = got; *n = ng;
                return 0;
            }
        }
        FindKeep *kp = x >= 0 && u >= 0 ? find_keep(r, (uint32_t)u) : NULL;
        if (kp && cs[u].dtype == 0x50 && cs[u].rows >= 8) {
            uint8_t *ubuf = kp->has == 2 ? NULL : w5r_raw(r, (uint32_t)u, &(uint64_t){0}, &cs[u].rows, 1, err, errlen);
            if (!ubuf && kp->has != 2) { free(hmask); return -1; }
            if (kp->has == 2 || sem_is_magic(ubuf, cs[u].rows)) {
                SemTable st;
                int kept = kp->has == 2;
                if (kept) st = kp->st;
                else if (sem_table_open(ubuf, cs[u].rows, &st)) { free(ubuf); free(hmask); return rd2_fail(err, errlen, "bad semantic string table"); }
                free(ubuf);
                if (!kept && find_room(r, 8 * cs[u].rows + 64ull * st.U)) { kp->st = st; kp->has = 2; kept = 1; }
                uint8_t *match = (uint8_t *)rd2_xcalloc((size_t)st.U + 1);
                uint64_t first = UINT64_MAX, last = 0, nm = 0;
                for (uint32_t q = 0; q < st.U; q++) {
                    if (bytes_cmp(low, ll, (const uint8_t *)st.strs[q].s, st.strs[q].n) <= 0 &&
                        bytes_cmp((const uint8_t *)st.strs[q].s, st.strs[q].n, high, hl) <= 0) {
                        match[q] = 1; nm++;
                        if (first == UINT64_MAX) first = q;
                        last = q;
                    }
                }
                uint32_t stU = st.U;
                if (!kept) sem_table_free(&st);
                if (!nm) { free(match); free(hmask); return 0; }
                Bound lo = {'u', 0, first, 0}, hi = {'u', 0, last, 0};
                int w = (int)cs[x].width;
                int rc = scan(r, (uint32_t)x, 'u', w, lo, hi, nm == last - first + 1 ? NULL : match, stU, hmask, &got, &ng, err, errlen);
                free(match); free(hmask);
                if (rc) return -1;
                int v = w5r_kid(r, i, rd2_VALID);
                if (v >= 0 && ng) {
                    uint64_t *one = (uint64_t *)rd2_xmalloc(ng * 8 + 8);
                    for (uint64_t q = 0; q < ng; q++) one[q] = 1;
                    uint8_t *vx = w5r_raw(r, (uint32_t)v, got, one, ng, err, errlen);
                    free(one);
                    if (!vx) { free(got); return -1; }
                    uint64_t m = 0;
                    for (uint64_t q = 0; q < ng; q++) if (vx[q] == 1) got[m++] = got[q];
                    ng = m;
                    free(vx);
                }
                *rows = got; *n = ng;
                return 0;
            }
            free(ubuf);
        }
        W5Val t;
        int kept = kp && kp->has == 1;
        if (kept) t = kp->t;
        else if (w5r_col_values(r, x >= 0 ? (uint32_t)u : i, 0, cs[x >= 0 ? (uint32_t)u : i].rows, &t, err, errlen)) { free(hmask); return -1; }
        if (kp && !kept && t.kind == W5V_BYTES && t.rows && find_room(r, t.ends[t.rows - 1] + 16 * t.rows)) { kp->t = t; kp->has = 1; kept = 1; }
        const int64_t place = kept && exact ? find_place(kp, low, ll) : -2;
        if (place == -1) { free(hmask); return 0; }
        if (place >= 0) {
            const Bound at = {'u', 0, (uint64_t)place, 0};
            const int rc = scan(r, (uint32_t)x, 'u', (int)cs[x].width, at, at, NULL, 0, hmask, &got, &ng, err, errlen);
            free(hmask);
            if (rc) return -1;
            goto nulls;
        }
        uint8_t *match = (uint8_t *)rd2_xcalloc(t.rows + 1);
        uint64_t first = UINT64_MAX, last = 0, nm = 0;
        for (uint64_t q = 0; q < t.rows; q++) {
            uint64_t a = q ? t.ends[q - 1] : 0, len = t.ends[q] - a;
            if (bytes_cmp(low, ll, t.bytes + a, len) <= 0 && bytes_cmp(t.bytes + a, len, high, hl) <= 0 && (x >= 0 || !t.valid || t.valid[q])) {
                match[q] = 1; nm++;
                if (first == UINT64_MAX) first = q;
                last = q;
            }
        }
        if (x < 0) {
            got = (uint64_t *)rd2_xmalloc(nm * 8 + 8);
            for (uint64_t q = 0; q < t.rows; q++) if (match[q]) got[ng++] = q;
            w5v_free(&t); free(match); free(hmask);
            *rows = got; *n = ng;
            return 0;
        }
        if (!kept) w5v_free(&t);
        if (!nm) { free(match); free(hmask); return 0; }
        Bound lo = {'u', 0, first, 0}, hi = {'u', 0, last, 0};
        int w = (int)cs[x].width;
        int rc = scan(r, (uint32_t)x, 'u', w, lo, hi, nm == last - first + 1 ? NULL : match, cs[u].rows, hmask, &got, &ng, err, errlen);
        free(match); free(hmask);
        if (rc) return -1;
    } else if (d == 0xE8 || d == 0xE9) {
        const uint8_t *lb, *ok; const uint64_t *le; uint32_t nl;
        if (w5r_levels(r, i, &lb, &le, &ok, &nl, err, errlen)) return -1;
        int64_t a = -1, b = -1;
        for (uint32_t q = 0; q < nl; q++) {
            if (!ok[q]) continue;
            uint64_t s = q ? le[q - 1] : 0, len = le[q] - s;
            if (len == ll && !memcmp(lb + s, low, ll)) a = q;
            if (len == hl && !memcmp(lb + s, high, hl)) b = q;
        }
        if (a < 0 || b < 0) return 0;
        uint8_t *hmask = NULL; uint32_t hnchunks = 0;
        if (exact && a == b) hdi5_lookup_num(r, k, i, 'u', (uint64_t)a, &hmask, &hnchunks);
        Bound lo = {'u', 0, (uint64_t)a, 0}, hi = {'u', 0, (uint64_t)b, 0};
        int rc = scan(r, i, 'u', (int)c->width, lo, hi, NULL, 0, hmask, &got, &ng, err, errlen);
        free(hmask);
        if (rc) return -1;
    } else {
        Bound lo, hi;
        int unit;
        const int in = find_range(r, i, low, ll, high, hl, &lo, &hi, &unit, err, errlen);
        if (in < 1) return in;
        const char kind = lo.k;
        const int w = d == 0x43 && w5r_kid(r, i, rd2_INDEX) >= 0 ? 8 : (int)c->width;
        uint8_t *hmask = NULL; uint32_t hnchunks = 0;
        if (d == 0x43 && unit >= 0 && w5r_kid(r, i, rd2_INDEX) >= 0 && w5r_kid(r, i, rd2_UNIQUE) >= 0) {
            int xc = w5r_kid(r, i, rd2_INDEX), uc = w5r_kid(r, i, rd2_UNIQUE);
            FindKeep *kp = find_keep(r, (uint32_t)uc);
            W5TimeTree *tt = kp->has == 3 ? kp->tt : NULL;
            if (!tt) {
                uint8_t *tbuf = w5r_raw(r, (uint32_t)uc, &(uint64_t){0}, &cs[uc].rows, 1, err, errlen);
                if (!tbuf) return -1;
                tt = w5tt_open(tbuf, cs[uc].rows, err, errlen);
                free(tbuf);
                if (!tt) return -1;
                if (find_room(r, 16 * cs[uc].rows)) { kp->tt = tt; kp->has = 3; }
            }
            /* the tree's calendar holds the years -15999 .. 15999: a bound further out (an open end) is cut to that span */
            W5DateTime first_dt = {0}, last_dt = {0};
            first_dt.year = -15999; first_dt.month = 1; first_dt.day = 1;
            last_dt.year = 15999; last_dt.month = 12; last_dt.day = 31; last_dt.hour = 23; last_dt.minute = 59; last_dt.second = 59;
            last_dt.ms = last_dt.us = last_dt.ns = last_dt.ps = last_dt.fs = last_dt.as_ = 999;
            int64_t elo = INT64_MIN + 1, ehi = INT64_MAX;
            if (w5_dt_to_epoch(&first_dt, unit, &elo) || elo == INT64_MIN) elo = INT64_MIN + 1;
            if (w5_dt_to_epoch(&last_dt, unit, &ehi)) ehi = INT64_MAX;
            int64_t tlo = lo.i < elo ? elo : lo.i, thi = hi.i > ehi ? ehi : hi.i;
            W5DateTime lo_dt, hi_dt;
            if (tlo > thi || w5_epoch_to_dt(tlo, unit, &lo_dt) || w5_epoch_to_dt(thi, unit, &hi_dt)) { if (kp->has != 3) w5tt_close(tt); return 0; }
            uint32_t f_id = 0, l_id = 0;
            int has_r = w5tt_range(tt, &lo_dt, &hi_dt, &f_id, &l_id);
            if (kp->has != 3) w5tt_close(tt);
            if (!has_r) return 0;
            if (exact && lo.i == hi.i) hdi5_lookup_num(r, k, (uint32_t)xc, 'i', (uint64_t)lo.i, &hmask, &hnchunks);
            Bound ilo = {'u', 0, f_id, 0}, ihi = {'u', 0, l_id, 0};
            int rc = scan(r, (uint32_t)xc, 'u', (int)cs[xc].width, ilo, ihi, NULL, 0, hmask, &got, &ng, err, errlen);
            free(hmask);
            if (rc) return -1;
        } else {
            if (kind == 'i' && exact && lo.i == hi.i) hdi5_lookup_num(r, k, i, 'i', (uint64_t)lo.i, &hmask, &hnchunks);
            else if (kind == 'u' && exact && lo.u == hi.u) hdi5_lookup_num(r, k, i, 'u', lo.u, &hmask, &hnchunks);
            else if (kind == 'f' && exact && lo.f == hi.f && !isnan(lo.f)) {
                double dv = lo.f == 0.0 ? 0.0 : lo.f;
                uint64_t bits; memcpy(&bits, &dv, 8);
                hdi5_lookup_num(r, k, i, 'f', bits, &hmask, &hnchunks);
            }
            int rc = scan(r, i, kind, w, lo, hi, NULL, 0, hmask, &got, &ng, err, errlen);
            free(hmask);
            if (rc) return -1;
        }
    }
    int v;
nulls:
    v = w5r_kid(r, i, rd2_VALID);
    if (v >= 0 && ng) {
        uint64_t *one = (uint64_t *)rd2_xmalloc(ng * 8 + 8);
        for (uint64_t q = 0; q < ng; q++) one[q] = 1;
        uint8_t *x = w5r_raw(r, (uint32_t)v, got, one, ng, err, errlen);
        free(one);
        if (!x) { free(got); return -1; }
        uint64_t m = 0;
        for (uint64_t q = 0; q < ng; q++) if (x[q] == 1) got[m++] = got[q];
        ng = m;
        free(x);
    }
    *rows = got; *n = ng;
    return 0;
}
int w5r_find(W5R *r, uint32_t k, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (k >= w5r_ncols(r)) return rd2_fail(err, errlen, "no such column");
    return find_at(r, k, w5r_named(r, k), low, ll, high, hl, rows, n, err, errlen);
}

int w5r_url_find_domain(W5R *r, uint32_t k, const char *domain, const char *suffix, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (!domain || k >= w5r_ncols(r)) return rd2_fail(err, errlen, "bad arguments");
    uint32_t i = w5r_named(r, k), nc;
    const V5Col *cs = w5r_cols(r, &nc);
    if (cs[i].dtype != T_TEXT) return rd2_fail(err, errlen, "not a URL/email column");
    int x = w5r_kid(r, i, rd2_INDEX), u = w5r_kid(r, i, rd2_UNIQUE);
    if (x < 0 || u < 0 || cs[u].dtype != 0x50 || cs[u].rows < 8) return rd2_fail(err, errlen, "column has no HST5 host registry");
    uint8_t *ubuf = w5r_raw(r, (uint32_t)u, &(uint64_t){0}, &cs[u].rows, 1, err, errlen);
    if (!ubuf) return -1;
    int kind = sem_is_magic(ubuf, cs[u].rows);
    if (kind != W5I_URL && kind != W5I_EMAIL) { free(ubuf); return rd2_fail(err, errlen, "column is not URL5 or EML5"); }
    SemTable st;
    if (sem_table_open(ubuf, cs[u].rows, &st)) { free(ubuf); return rd2_fail(err, errlen, "bad semantic string table"); }
    free(ubuf);
    uint32_t dl = (uint32_t)strlen(domain), sl = suffix ? (uint32_t)strlen(suffix) : 0;
    uint8_t *dom_ok = (uint8_t *)rd2_xcalloc((size_t)st.reg.ndom + 1);
    int any_dom = 0;
    for (uint32_t d = 0; d < st.reg.ndom; d++) {
        if (!sem_str_eq_ci(st.reg.domains[d].name, st.reg.domains[d].n, domain, dl)) continue;
        if (suffix) {
            uint32_t sid = st.reg.domains[d].suffix_id;
            if (!sem_str_eq_ci(st.reg.suffixes[sid].s, st.reg.suffixes[sid].n, suffix, sl)) continue;
        }
        dom_ok[d] = 1; any_dom = 1;
    }
    if (!any_dom) { free(dom_ok); sem_table_free(&st); return 0; }
    uint8_t *match = (uint8_t *)rd2_xcalloc((size_t)st.U + 1);
    uint64_t first = UINT64_MAX, last = 0, nm = 0;
    for (uint32_t q = 0; q < st.U; q++) {
        uint32_t hid = st.host_ids[q];
        if (hid == UINT32_MAX || hid >= st.reg.nhost) continue;
        const HstHost *h = &st.reg.hosts[hid];
        if (h->type == HST_DOMAIN && h->domain_id < st.reg.ndom && dom_ok[h->domain_id]) {
            match[q] = 1; nm++;
            if (first == UINT64_MAX) first = q;
            last = q;
        }
    }
    uint32_t stU = st.U;
    free(dom_ok); sem_table_free(&st);
    if (!nm) { free(match); return 0; }
    uint64_t *got = NULL, ng = 0;
    Bound lo = {'u', 0, first, 0}, hi = {'u', 0, last, 0};
    int rc = scan(r, (uint32_t)x, 'u', (int)cs[x].width, lo, hi, nm == last - first + 1 ? NULL : match, stU, NULL, &got, &ng, err, errlen);
    free(match);
    if (rc) return -1;
    int v = w5r_kid(r, i, rd2_VALID);
    if (v >= 0 && ng) {
        uint64_t *one = (uint64_t *)rd2_xmalloc(ng * 8 + 8);
        for (uint64_t q = 0; q < ng; q++) one[q] = 1;
        uint8_t *vx = w5r_raw(r, (uint32_t)v, got, one, ng, err, errlen);
        free(one);
        if (!vx) { free(got); return -1; }
        uint64_t m = 0;
        for (uint64_t q = 0; q < ng; q++) if (vx[q] == 1) got[m++] = got[q];
        ng = m;
        free(vx);
    }
    *rows = got; *n = ng;
    return 0;
}

int w5r_phone_find_cc(W5R *r, uint32_t k, const char *calling_code, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (!calling_code || k >= w5r_ncols(r)) return rd2_fail(err, errlen, "bad arguments");
    if (calling_code[0] == '+') calling_code++;
    uint32_t i = w5r_named(r, k), nc;
    const V5Col *cs = w5r_cols(r, &nc);
    if (cs[i].dtype != T_TEXT) return rd2_fail(err, errlen, "not a phone column");
    int x = w5r_kid(r, i, rd2_INDEX), u = w5r_kid(r, i, rd2_UNIQUE);
    if (x < 0 || u < 0 || cs[u].dtype != 0x50 || cs[u].rows < 8) return rd2_fail(err, errlen, "column has no PHN5 table");
    uint8_t *ubuf = w5r_raw(r, (uint32_t)u, &(uint64_t){0}, &cs[u].rows, 1, err, errlen);
    if (!ubuf) return -1;
    if (sem_is_magic(ubuf, cs[u].rows) != W5I_PHONE) { free(ubuf); return rd2_fail(err, errlen, "column is not PHN5"); }
    SemTable st;
    if (sem_table_open(ubuf, cs[u].rows, &st)) { free(ubuf); return rd2_fail(err, errlen, "bad phone table"); }
    free(ubuf);
    uint32_t cl = (uint32_t)strlen(calling_code), target_cid = UINT32_MAX;
    for (uint32_t c = 0; c < st.ncc; c++) if (st.ccs[c].n == cl && !memcmp(st.ccs[c].s, calling_code, cl)) { target_cid = c; break; }
    if (target_cid == UINT32_MAX) { sem_table_free(&st); return 0; }
    uint8_t *match = (uint8_t *)rd2_xcalloc((size_t)st.U + 1);
    uint64_t first = UINT64_MAX, last = 0, nm = 0;
    for (uint32_t q = 0; q < st.U; q++) {
        if (st.cc_ids[q] == target_cid) {
            match[q] = 1; nm++;
            if (first == UINT64_MAX) first = q;
            last = q;
        }
    }
    uint32_t stU = st.U;
    sem_table_free(&st);
    if (!nm) { free(match); return 0; }
    uint64_t *got = NULL, ng = 0;
    Bound lo = {'u', 0, first, 0}, hi = {'u', 0, last, 0};
    int rc = scan(r, (uint32_t)x, 'u', (int)cs[x].width, lo, hi, nm == last - first + 1 ? NULL : match, stU, NULL, &got, &ng, err, errlen);
    free(match);
    if (rc) return -1;
    int v = w5r_kid(r, i, rd2_VALID);
    if (v >= 0 && ng) {
        uint64_t *one = (uint64_t *)rd2_xmalloc(ng * 8 + 8);
        for (uint64_t q = 0; q < ng; q++) one[q] = 1;
        uint8_t *vx = w5r_raw(r, (uint32_t)v, got, one, ng, err, errlen);
        free(one);
        if (!vx) { free(got); return -1; }
        uint64_t m = 0;
        for (uint64_t q = 0; q < ng; q++) if (vx[q] == 1) got[m++] = got[q];
        ng = m;
        free(vx);
    }
    *rows = got; *n = ng;
    return 0;
}

/* ---------------------------------------------------------------- keys, fields */

int64_t w5r_row_of(W5R *r, uint32_t k, int is_int, const uint8_t *key, uint64_t kl, int64_t ikey, char *err, size_t errlen) {
    if (k >= w5r_ncols(r)) return rd2_fail(err, errlen, "no such column"), -2;
    uint32_t i = w5r_named(r, k), nc, tl;
    const V5Col *cs = w5r_cols(r, &nc);
    int x = w5r_kid(r, i, rd2_KEYS);
    if (x < 0) return rd2_fail(err, errlen, "not a hashed document column"), -2;
    const uint8_t *t = w5r_tail(r, (uint32_t)x, &tl);
    if (tl != 17 || t[16] >= 48) return rd2_fail(err, errlen, "bad key index"), -2;
    uint8_t h8[8];
    if (is_int) {
        uint8_t b[17] = {'i'};
        for (int q = 0; q < 16; q++) b[1 + q] = (uint8_t)(q < 8 ? (uint64_t)ikey >> (8 * q) : (ikey < 0 ? 0xFF : 0));
        w5_blake2b(h8, 8, t, 16, b, 17);
    } else {
        uint8_t *b = (uint8_t *)rd2_xmalloc(kl + 1);
        b[0] = 's'; memcpy(b + 1, key, kl);
        w5_blake2b(h8, 8, t, 16, b, kl + 1);
        free(b);
    }
    uint64_t h;
    memcpy(&h, h8, 8);
    uint64_t bucket = t[16] ? h >> (64 - t[16]) : 0, *at, *n;
    if (bucket >= cs[x].rows) return rd2_fail(err, errlen, "bad key index"), -2;
    if (w5r_spans(r, (uint32_t)x, bucket, 1, &at, &n, err, errlen)) return -2;
    int mark = -1, row = -1;
    const uint32_t *kids; uint32_t nk;
    w5r_kids(r, (uint32_t)x, &kids, &nk);
    for (uint32_t q = 0; q < nk; q++) {
        uint32_t ll;
        const uint8_t *l = w5r_label(r, kids[q], &ll);
        if (ll == 4 && !memcmp(l, "mark", 4) && mark < 0) mark = (int)kids[q];
        if (ll == 3 && !memcmp(l, "row", 3) && row < 0) row = (int)kids[q];
    }
    int64_t found = -1;
    WJDoc d; wj_init(&d);
    int64_t m = w5r_meta(r, i, &d), kn = -1;
    if (m >= 0) {
        uint64_t *ks, *vs;
        uint32_t mm = wj_items(&d, (uint64_t)m, &ks, &vs);
        for (uint32_t q = 0; q < mm; q++) if (d.node[ks[q]].v.s.b == 3 && !memcmp(d.text + d.node[ks[q]].v.s.a, "key", 3) && d.node[vs[q]].t == WJ_STR) kn = w5r_find_name(r, d.text + d.node[vs[q]].v.s.a, (uint32_t)d.node[vs[q]].v.s.b);
        free(ks); free(vs);
    }
    wj_free(&d);
    uint8_t *mk = NULL, *rw = NULL;
    if (mark < 0 || row < 0 || kn < 0 || cs[mark].width != 1 || cs[row].width != 4) { free(at); free(n); return rd2_fail(err, errlen, "bad key index"), -2; }
    mk = n[0] ? w5r_raw(r, (uint32_t)mark, at, n, 1, err, errlen) : (uint8_t *)rd2_xmalloc(1);
    rw = mk && n[0] ? w5r_raw(r, (uint32_t)row, at, n, 1, err, errlen) : mk ? (uint8_t *)rd2_xmalloc(1) : NULL;
    if (!mk || !rw) { free(mk); free(rw); free(at); free(n); return -2; }
    for (uint64_t q = 0; q < n[0] && found < 0; q++) {
        if (mk[q] != (h & 255)) continue;
        uint32_t rr;
        memcpy(&rr, rw + 4 * q, 4);
        if (rr >= w5r_rows(r)) { found = -3; break; }
        W5Val v;
        if (w5r_values(r, (uint32_t)kn, rr, 1, &v, err, errlen)) { found = -2; break; }
        if (!(v.valid && !v.valid[0])) {
            if (v.kind == W5V_BYTES && !is_int && v.ends[0] == kl && !memcmp(v.bytes, key, kl)) found = rr;
            if (v.kind == W5V_NUMBERS && is_int && v.k != 'f' && v.dtype != 0x30 && (v.k == 'i' ? get_i(v.data, v.w) == ikey : (ikey >= 0 && rd2_get_u(v.data, v.w) == (uint64_t)ikey))) found = rr;
        }
        w5v_free(&v);
    }
    free(mk); free(rw); free(at); free(n);
    if (found == -3) return rd2_fail(err, errlen, "bad key index"), -2;
    return found;
}

int w5r_field(W5R *r, uint32_t k, uint64_t row, const uint8_t *path, uint64_t pl, WJBuf *out, char *err, size_t errlen) {
    if (k >= w5r_ncols(r)) return rd2_fail(err, errlen, "no such column");
    if (row >= w5r_rows(r)) return rd2_fail(err, errlen, "row out of range");
    uint32_t i = w5r_named(r, k);
    if (w5r_kid(r, i, rd2_SKELETON) >= 0 && !memchr(path, '[', pl)) {
        rd2_Path *p;
        uint32_t np = paths_of(r, i, &p);
        for (uint32_t q = 0; q < np; q++) {
            if (p[q].plen != pl || memcmp(p[q].path, path, pl)) continue;
            Feed f;
            if (rd2_path_values(r, p[q].col, row, 1, &f, err, errlen)) { w5v_free(&f.v); free(f.n); free(p); return -1; }
            int one = f.n[0] == 1;
            int rc = one ? w5v_json(&f.v, 0, 0, out) : 0;
            w5v_free(&f.v); free(f.n);
            if (one) { free(p); return rc ? rd2_fail(err, errlen, "a value JSON cannot hold") : 0; }
        }
        free(p);
    }
    WJBuf doc = {0};
    if (w5r_json(r, k, row, 0, &doc, err, errlen)) { free(doc.p); return -1; }
    WJDoc d; wj_init(&d);
    int64_t x = wj_parse(&d, doc.p, doc.n);
    free(doc.p);
    if (x < 0) { wj_free(&d); return rd2_fail(err, errlen, "not a document"); }
    uint64_t a = 0;
    while (1) {
        uint64_t e = a;
        while (e < pl && path[e] != '.') e++;
        if (d.node[x].t != WJ_OBJ) { wj_free(&d); return 1; }
        uint64_t *ks, *vs;
        uint32_t mm = wj_items(&d, (uint64_t)x, &ks, &vs);
        int64_t nx = -1;
        for (uint32_t q = 0; q < mm; q++) if (d.node[ks[q]].v.s.b == e - a && !memcmp(d.text + d.node[ks[q]].v.s.a, path + a, e - a)) nx = (int64_t)vs[q];
        free(ks); free(vs);
        if (nx < 0) { wj_free(&d); return 1; }
        x = nx;
        if (e >= pl) break;
        a = e + 1;
    }
    int rc = wj_dump(&d, (uint64_t)x, 0, out);
    wj_free(&d);
    return rc ? rd2_fail(err, errlen, "a value JSON cannot hold") : 0;
}

/* the sidecar of a YAML column, unpacked: 0 ok, 1 there is none */
typedef struct { const W5R *r; uint32_t col; const uint8_t *raw; uint8_t *keep; uint64_t rows, len; } RawYaml;
static int raw_yaml_open(W5R *r, uint32_t col, RawYaml *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    o->r = r; o->col = col;
    uint32_t scol = w5r_named(r, col), ne = w5r_next(r);
    for (uint32_t q = 0; q < ne; q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fl; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &c, &cr, &fl, &dt, &dl);
        if (c != (int64_t)scol || nl != 12 || memcmp(nm, "vcol.rawyaml", 12)) continue;
        if (dl < 12 || memcmp(dt, "RYM5", 4) || dt[4] != 1) return rd2_fail(err, errlen, "bad rawyaml sidecar");
        uint32_t rlen;
        memcpy(&rlen, dt + 8, 4);
        if (dt[5] & 1) {
            if (rlen > default_limit()) return rd2_fail(err, errlen, "the rawyaml sidecar is larger than the limit");
            o->keep = (uint8_t *)rd2_xmalloc((size_t)rlen + 1);
            size_t got = ZSTD_decompress(o->keep, rlen, dt + 12, dl - 12);
            if (ZSTD_isError(got) || got != rlen) { free(o->keep); o->keep = NULL; return rd2_fail(err, errlen, "corrupt rawyaml sidecar"); }
            o->raw = o->keep;
        } else {
            if (dl - 12 != rlen) return rd2_fail(err, errlen, "corrupt rawyaml sidecar");
            o->raw = dt + 12;
        }
        if (rlen >= 8) memcpy(&o->rows, o->raw, 8);
        o->len = rlen;
        if (rlen < 8 || o->rows > (rlen - 8) / 8) { free(o->keep); memset(o, 0, sizeof *o); return rd2_fail(err, errlen, "corrupt rawyaml sidecar"); }
        return 0;
    }
    return 1;
}
static int raw_yaml_row(const RawYaml *o, uint64_t row, const uint8_t **p, uint64_t *n) {
    if (row >= o->rows) return 0;
    uint64_t a = 0, b, base = 8 + o->rows * 8;
    if (row) memcpy(&a, o->raw + 8 * row, 8);
    memcpy(&b, o->raw + 8 + 8 * row, 8);
    if (b < a || b > o->len - base) return 0;
    *p = o->raw + base + a; *n = b - a;
    return 1;
}
int w5r_raw_yaml(W5R *r, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen) {
    if (col >= w5r_ncols(r)) return rd2_fail(err, errlen, "no such column");
    if (row >= w5r_rows(r)) return rd2_fail(err, errlen, "row out of range");
    RawYaml y;
    int rc = raw_yaml_open(r, col, &y, err, errlen);
    if (rc) return rc;
    const uint8_t *p; uint64_t n;
    rc = raw_yaml_row(&y, row, &p, &n) ? 0 : rd2_fail(err, errlen, "corrupt rawyaml sidecar");
    if (!rc) wjb_put(out, p, n);
    free(y.keep);
    return rc;
}

/* one value of a document against [low, high]: texts by bytes, numbers by value, true and false as 1 and 0 */
static int doc_match_node(const WJDoc *d, uint64_t x, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl) {
    const WJNode *n = &d->node[x];
    if (n->t == WJ_STR) return bytes_cmp(low, ll, d->text + n->v.s.a, n->v.s.b) <= 0 && bytes_cmp(d->text + n->v.s.a, n->v.s.b, high, hl) <= 0;
    if (n->t == WJ_NULL || n->t == WJ_ARR || n->t == WJ_OBJ) return 0;
    WJBuf t = {0};
    int ok = 0;
    if (!wj_dump(d, x, 0, &t)) {
        const uint8_t *p = t.p; uint64_t m = t.n;
        int b = m == 4 && !memcmp(p, "true", 4) ? 1 : m == 5 && !memcmp(p, "false", 5) ? 0 : -1;
        __int128 v, lo = 0, hi = 0; double f, fl, fh;
        if (b >= 0 || parse_int(p, m, &v)) {
            if (b >= 0) v = b;
            int l = b >= 0 && ll == 4 && !memcmp(low, "true", 4) ? 1 : b >= 0 && ll == 5 && !memcmp(low, "false", 5) ? 0 : -1;
            int h = b >= 0 && hl == 4 && !memcmp(high, "true", 4) ? 1 : b >= 0 && hl == 5 && !memcmp(high, "false", 5) ? 0 : -1;
            if (l >= 0) lo = l;
            if (h >= 0) hi = h;
            ok = (l >= 0 || int_bound(low, ll, 1, &lo)) && (h >= 0 || int_bound(high, hl, 0, &hi)) && v >= lo && v <= hi;
        } else ok = parse_double(p, m, &f) && parse_double(low, ll, &fl) && parse_double(high, hl, &fh) && f >= fl && f <= fh;
    }
    free(t.p);
    return ok;
}
/* any value a path leads to: keys with dots between them, "quoted" when they hold . [ or ", and [] for every item of an array */
static int doc_match_path(const WJDoc *d, uint64_t x, const uint8_t *path, uint64_t pl, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl) {
    if (!pl) return doc_match_node(d, x, low, ll, high, hl);
    if (pl >= 2 && path[0] == '[' && path[1] == ']') {
        if (d->node[x].t != WJ_ARR) return 0;
        uint64_t skip = pl > 2 && path[2] == '.' ? 3 : 2, c = x + 1;
        for (uint32_t k = 0; k < d->node[x].n; k++, c = wj_next(d, c)) if (doc_match_path(d, c, path + skip, pl - skip, low, ll, high, hl)) return 1;
        return 0;
    }
    if (d->node[x].t != WJ_OBJ) return 0;
    uint64_t e = 0;
    WJDoc kd; const uint8_t *key = path; uint64_t kl; int own = 0;
    if (path[0] == '"') {
        for (e = 1; e < pl && path[e] != '"'; e++) if (path[e] == '\\') e++;
        if (e >= pl) return 0;
        e++;
        wj_init(&kd); own = 1;
        int64_t q = wj_parse(&kd, path, e);
        if (q < 0 || kd.node[q].t != WJ_STR) { wj_free(&kd); return 0; }
        key = kd.text + kd.node[q].v.s.a; kl = kd.node[q].v.s.b;
    } else { while (e < pl && path[e] != '.' && path[e] != '[') e++; kl = e; }
    uint64_t *ks, *vs, skip = e < pl && path[e] == '.' ? e + 1 : e;
    uint32_t m = wj_items(d, x, &ks, &vs);
    int hit = 0;
    for (uint32_t q = 0; q < m && !hit; q++) if (d->node[ks[q]].v.s.b == kl && !memcmp(d->text + d->node[ks[q]].v.s.a, key, kl)) hit = doc_match_path(d, vs[q], path + skip, pl - skip, low, ll, high, hl);
    free(ks); free(vs);
    if (own) wj_free(&kd);
    return hit;
}
static inline int doc_match_val(const W5Val *v, uint64_t idx, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl) {
    if (v->valid && !v->valid[idx]) return 0;
    if (v->kind == W5V_BYTES) {
        uint64_t a = idx ? v->ends[idx - 1] : 0, len = v->ends[idx] - a;
        return bytes_cmp(low, ll, v->bytes + a, len) <= 0 && bytes_cmp(v->bytes + a, len, high, hl) <= 0;
    }
    if (v->kind == W5V_NUMBERS) {
        if (v->k == 'f') {
            double lo, hi;
            if (!parse_double(low, ll, &lo) || !parse_double(high, hl, &hi)) return 0;
            double x = v->w == 4 ? (double)*(const float *)(v->data + idx * 4) : *(const double *)(v->data + idx * 8);
            return x >= lo && x <= hi;
        }
        __int128 lo, hi;
        if (v->w == 1 && v->k == 'u' && v->dtype == 0x30) {
            int xl = ll == 4 && !memcmp(low, "true", 4) ? 1 : ll == 5 && !memcmp(low, "false", 5) ? 0 : -1;
            int xh = hl == 4 && !memcmp(high, "true", 4) ? 1 : hl == 5 && !memcmp(high, "false", 5) ? 0 : -1;
            if (xl < 0 && !int_bound(low, ll, 1, &lo)) return 0; else if (xl >= 0) lo = xl;
            if (xh < 0 && !int_bound(high, hl, 0, &hi)) return 0; else if (xh >= 0) hi = xh;
        } else if (!int_bound(low, ll, 1, &lo) || !int_bound(high, hl, 0, &hi)) return 0;
        __int128 x = v->k == 'i' ? (__int128)get_i(v->data + idx * v->w, v->w) : (__int128)rd2_get_u(v->data + idx * v->w, v->w);
        return x >= lo && x <= hi;
    }
    if (v->kind == W5V_LABELS) {
        uint32_t c; memcpy(&c, v->data + 4 * idx, 4);
        uint64_t a = c ? v->lends[c - 1] : 0, len = v->lends[c] - a;
        return bytes_cmp(low, ll, v->lbytes + a, len) <= 0 && bytes_cmp(v->lbytes + a, len, high, hl) <= 0;
    }
    WJBuf t = {0};                                                   /* ids, dates and the like: as the document writes them */
    WJDoc d; wj_init(&d);
    int64_t x = w5v_json(v, idx, 0, &t) ? -1 : wj_parse(&d, t.p, t.n);
    int ok = x >= 0 && doc_match_node(&d, (uint64_t)x, low, ll, high, hl);
    wj_free(&d); free(t.p);
    return ok;
}
/* rows whose document may hold the path in its text and not in a column: the key stands in the skeleton without a hole after it, or a part comes from the pool of
   repeated objects. NULL seen: every row that has a document */
static int doc_text_rows(W5R *r, uint32_t i, const char *path, uint64_t pl, uint64_t nrows, uint8_t *may, char *err, size_t errlen) {
    int sk = w5r_kid(r, i, rd2_SKELETON);
    if (sk < 0 || memchr(path, '"', pl)) { memset(may, 1, nrows); return 0; }
    uint64_t e = pl, a;
    while (e >= 2 && path[e - 1] == ']' && path[e - 2] == '[') e -= 2;
    for (a = e; a && path[a - 1] != '.'; ) a--;
    WJBuf k = {0};
    wj_quote((const uint8_t *)path + a, e - a, 1, &k); wjb_put(&k, ":", 1);
    W5Val v;
    if (w5r_col_values(r, (uint32_t)sk, 0, nrows, &v, err, errlen)) { free(k.p); return -1; }
    int8_t *known = v.kind == W5V_LABELS ? (int8_t *)rd2_xcalloc((size_t)v.nlevels + 1) : NULL;
    if (v.kind != W5V_LABELS && v.kind != W5V_BYTES) memset(may, 1, nrows);
    else for (uint64_t q = 0; q < nrows; q++) {
        if (v.valid && !v.valid[q]) continue;
        const uint8_t *t; uint64_t n; uint32_t c = 0;
        if (known) {
            memcpy(&c, v.data + 4 * q, 4);
            if (known[c]) { may[q] = known[c] > 0; continue; }
            uint64_t s = c ? v.lends[c - 1] : 0; t = v.lbytes + s; n = v.lends[c] - s;
        } else { uint64_t s = q ? v.ends[q - 1] : 0; t = v.bytes + s; n = v.ends[q] - s; }
        int m = n && memchr(t, 3, n) != NULL;
        for (uint64_t z = 0; !m && z + k.n < n; z++) if (t[z] == '"' && !memcmp(t + z, k.p, k.n)) { uint8_t h = t[z + k.n]; m = h != 1 && h != 2 && h != 4; }
        may[q] = (uint8_t)m;
        if (known) known[c] = m ? 1 : -1;
    }
    free(known); free(k.p); w5v_free(&v);
    return 0;
}

int w5r_doc_find(W5R *r, uint32_t col, const char *path, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (!path || col >= w5r_ncols(r)) return rd2_fail(err, errlen, "bad arguments");
    uint32_t i = w5r_named(r, col), nc;
    const V5Col *cs = w5r_cols(r, &nc);
    uint32_t d = cs[i].dtype;
    if (d != T_JSON && d != T_YAML) return rd2_fail(err, errlen, "not a document column");
    uint64_t pl = strlen(path), nrows = w5r_rows(r);
    uint64_t *got = NULL, ng = 0, cap = 0;
    if (w5r_kid(r, i, rd2_SKELETON) >= 0) {
        rd2_Path *ps = NULL;
        uint32_t np = paths_of(r, i, &ps);
        for (uint32_t k = 0; k < np; k++) {
            if (ps[k].plen != pl || memcmp(ps[k].path, path, pl) || ps[k].letter == 'n') continue;
            int units = w5r_kid(r, ps[k].col, rd2_UNITS);
            int ends = w5r_kid(r, ps[k].col, rd2_ENDS);
            uint32_t tl;
            w5r_tail(r, ps[k].col, &tl);
            if (units >= 0 && ends >= 0 && cs[ps[k].col].dtype == T_JSON && !tl) {      /* items of arrays; a text has units and ends too: its bytes */
                uint64_t nu = cs[units].rows;
                W5Val uv = {0};
                if (w5r_col_values(r, (uint32_t)units, 0, nu, &uv, err, errlen)) { free(ps); free(got); return -1; }
                uint64_t *eb = (uint64_t *)rd2_xmalloc(nrows * 8 + 8);
                uint8_t *raw_e = w5r_raw(r, (uint32_t)ends, &(uint64_t){0}, &nrows, 1, err, errlen);
                if (!raw_e) { w5v_free(&uv); free(eb); free(ps); free(got); return -1; }
                memcpy(eb, raw_e, nrows * 8);
                free(raw_e);
                for (uint64_t u = 0; u < nu; u++) {
                    if (!doc_match_val(&uv, u, low, ll, high, hl)) continue;
                    uint64_t lo = 0, hi = nrows;
                    while (lo < hi) { uint64_t mid = (lo + hi) / 2; if (eb[mid] <= u) lo = mid + 1; else hi = mid; }
                    if (lo < nrows) {
                        if (ng == cap) { cap = cap * 2 + 64; got = (uint64_t *)rd2_xrealloc(got, cap * 8); }
                        got[ng++] = lo;
                    }
                }
                free(eb);
                w5v_free(&uv);
            } else {
                W5Val cv = {0};
                if (w5r_col_values(r, ps[k].col, 0, nrows, &cv, err, errlen)) { free(ps); free(got); return -1; }
                for (uint64_t row = 0; row < nrows; row++) {
                    if (!doc_match_val(&cv, row, low, ll, high, hl)) continue;
                    if (ng == cap) { cap = cap * 2 + 64; got = (uint64_t *)rd2_xrealloc(got, cap * 8); }
                    got[ng++] = row;
                }
                w5v_free(&cv);
            }
        }
        free(ps);
    }
    uint8_t *may = (uint8_t *)rd2_xcalloc(nrows + 1);
    if (doc_text_rows(r, i, path, pl, nrows, may, err, errlen)) { free(may); free(got); return -1; }
    for (uint64_t q = 0; q < ng; q++) may[got[q]] = 0;               /* found already */
    for (uint64_t at = 0; at < nrows;) {                             /* the others are read as documents, near ones together */
        if (!may[at]) { at++; continue; }
        uint64_t end = at + 1;
        for (uint64_t q = at + 1; q < nrows && q < at + 4096 && q < end + 64; q++) if (may[q]) end = q + 1;
        W5Val dv;
        if (w5r_values(r, col, at, end - at, &dv, err, errlen)) { free(may); free(got); return -1; }
        for (uint64_t q = at; q < end; q++) {
            if (!may[q] || (dv.valid && !dv.valid[q - at])) continue;
            WJBuf t = {0}; WJDoc dd; wj_init(&dd);
            int64_t x = w5v_json(&dv, q - at, 0, &t) ? -1 : wj_parse(&dd, t.p, t.n);
            if (x >= 0 && doc_match_path(&dd, (uint64_t)x, (const uint8_t *)path, pl, low, ll, high, hl)) {
                if (ng == cap) { cap = cap * 2 + 64; got = (uint64_t *)rd2_xrealloc(got, cap * 8); }
                got[ng++] = q;
            }
            wj_free(&dd); free(t.p);
        }
        w5v_free(&dv);
        at = end;
    }
    free(may);
    if (ng > 1) {
        qsort(got, ng, 8, cmp64);
        uint64_t m = 0;
        for (uint64_t q = 0; q < ng; q++) if (!q || got[q] != got[m - 1]) got[m++] = got[q];
        ng = m;
    }
    *rows = got; *n = ng;
    return 0;
}

/* part 5 -> path columns of every document column (col, path) and the events */
typedef struct { uint32_t doc, col; uint8_t *path; uint32_t plen; } TreePath;
static inline int read_tree(W5R *r, TreePath **tp, uint32_t *ntp, int *has, char *err, size_t errlen) {
    uint64_t len;
    const uint8_t *b = v5_extra(w5r_core(r), 5, &len);
    *tp = NULL; *ntp = 0; *has = b != NULL;
    if (!b) return 0;
    uint32_t n, e, hl;
    memcpy(&n, b + 4, 4); memcpy(&e, b + 8, 4); memcpy(&hl, b + 12, 4);
    uint64_t heap = 16 + 16ull * n + 32ull * e;
    NEED(heap + hl <= len, "bad path tree");
    uint32_t *root = (uint32_t *)rd2_xmalloc((size_t)n * 4 + 4);
    WJBuf *pt = (WJBuf *)rd2_xcalloc((n + 1) * sizeof *pt);
    int *kind = (int *)rd2_xcalloc((n + 1) * sizeof(int));
    TreePath *o = (TreePath *)rd2_xcalloc((n + 1) * sizeof *o);
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *x = b + 16 + 16 * k;
        uint32_t up, col, off; uint16_t ln;
        memcpy(&up, x, 4); memcpy(&col, x + 4, 4); memcpy(&off, x + 8, 4); memcpy(&ln, x + 12, 2);
        kind[k] = x[14];
        if (x[14] == 0) { root[k] = col; continue; }
        if (up >= k || kind[up] == 2 || (uint64_t)off + ln > hl) { for (uint32_t q = 0; q < k; q++) free(pt[q].p); free(pt); free(root); free(kind); for (uint32_t q = 0; q < m; q++) free(o[q].path); free(o); return rd2_fail(err, errlen, "bad path tree"); }
        root[k] = root[up];
        if (x[14] == 1) {
            const uint8_t *s = b + heap + off;
            if (pt[up].n && !(ln == 2 && !memcmp(s, "[]", 2))) wjb_put(&pt[k], pt[up].p, pt[up].n), wjb_put(&pt[k], ".", 1);
            else if (pt[up].n) wjb_put(&pt[k], pt[up].p, pt[up].n);
            wjb_put(&pt[k], s, ln);
        } else {
            o[m].doc = root[k]; o[m].col = col;
            o[m].path = (uint8_t *)rd2_xmalloc(pt[up].n + 1); if (pt[up].n) memcpy(o[m].path, pt[up].p, pt[up].n); o[m].plen = (uint32_t)pt[up].n;
            m++;
        }
    }
    for (uint32_t q = 0; q < n; q++) free(pt[q].p);
    free(pt); free(root); free(kind);
    *tp = o; *ntp = m;
    return 0;
}
static inline void tree_free(TreePath *t, uint32_t n) { for (uint32_t q = 0; q < n; q++) free(t[q].path); free(t); }

int w5r_fields(W5R *r, uint32_t k, WJBuf *out, char *err, size_t errlen) {
    if (k >= w5r_ncols(r)) return rd2_fail(err, errlen, "no such column");
    uint32_t i = w5r_named(r, k), nc;
    const V5Col *cs = w5r_cols(r, &nc);
    if (cs[i].dtype != T_JSON && cs[i].dtype != T_YAML) return rd2_fail(err, errlen, "not a document column");
    TreePath *tp; uint32_t ntp; int has;
    if (read_tree(r, &tp, &ntp, &has, err, errlen)) return -1;
    rd2_Path *p;
    uint32_t np = paths_of(r, i, &p);
    /* the order: of the tree, else of the columns */
    uint32_t *col = (uint32_t *)rd2_xmalloc((np + ntp + 1) * 4), nn = 0;
    const uint8_t **ps = (const uint8_t **)rd2_xmalloc((np + ntp + 1) * sizeof *ps);
    uint32_t *pls = (uint32_t *)rd2_xmalloc((np + ntp + 1) * 4);
    if (has) { for (uint32_t q = 0; q < ntp; q++) if (tp[q].doc == i) { col[nn] = tp[q].col; ps[nn] = tp[q].path; pls[nn++] = tp[q].plen; } }
    else for (uint32_t q = 0; q < np; q++) { col[nn] = p[q].col; ps[nn] = p[q].path; pls[nn++] = p[q].plen; }
    if (has) {
        int okk = nn == np;
        for (uint32_t q = 0; q < nn && okk; q++) { int f = 0; for (uint32_t y = 0; y < np && !f; y++) { const uint32_t z = (y + q) % np; f = p[z].col == col[q] && p[z].plen == pls[q] && !memcmp(p[z].path, ps[q], pls[q]); } okk = f; }      /* mostly at the same place */
        if (!okk) { free(col); free(ps); free(pls); free(p); tree_free(tp, ntp); return rd2_fail(err, errlen, "the path tree does not agree with the columns"); }
    }
    wjb_put(out, "{", 1);
    uint32_t shown = 0, *after = (uint32_t *)rd2_xmalloc((nn + 1) * 4), *last = (uint32_t *)rd2_xmalloc((nn + 1) * 4);      /* after: the next one with the same path, nn: none */
    W5Map had; w5map_init(&had);
    uint8_t *again = (uint8_t *)rd2_xcalloc(nn + 1);
    for (uint32_t q = 0; q < nn; q++) { int added; const uint64_t e = w5map_put(&had, ps[q], pls[q], &added); after[q] = nn; if (!added) { after[last[e]] = q; again[q] = 1; } last[e] = q; }
    for (uint32_t q = 0; q < nn; q++) {
        if (again[q]) continue;
        if (shown++) wjb_put(out, ", ", 2);
        wj_quote(ps[q], pls[q], 0, out);
        wjb_put(out, ": [", 3);
        uint32_t m = 0;
        for (uint32_t z = q; z < nn; z = after[z]) {
            uint32_t ll;
            const uint8_t *l = w5r_label(r, col[z], &ll);
            char c = ll ? (char)l[0] : 0;
            if (c == 'n') continue;
            const char *t = c == 'i' ? "i8" : c == 'f' ? "f8" : c == 's' ? "text" : c == 'b' ? "bool" : w5r_type_name(cs[col[z]].dtype);
            if (m++) wjb_put(out, ", ", 2);
            wj_quote((const uint8_t *)t, strlen(t), 0, out);
        }
        wjb_put(out, "]", 1);
    }
    wjb_put(out, "}", 1);
    w5map_free(&had); free(after); free(last); free(again);
    free(col); free(ps); free(pls); free(p); tree_free(tp, ntp);
    return 0;
}

/* the table that an event of part 5 is about */
static uint32_t event_table(const uint8_t *x) { return (uint32_t)x[5] | (uint32_t)x[6] << 8 | (uint32_t)x[7] << 16; }
int w5r_history(W5R *r, WJBuf *out, char *err, size_t errlen) {
    uint64_t len;
    const uint8_t *b = v5_extra(w5r_core(r), 5, &len);
    wjb_put(out, "[", 1);
    if (b) {
        uint32_t n, e, hl;
        memcpy(&n, b + 4, 4); memcpy(&e, b + 8, 4); memcpy(&hl, b + 12, 4);
        uint64_t heap = 16 + 16ull * n + 32ull * e;
        NEED(heap + hl <= len, "bad path tree");
        static const char *what[] = {"", "type", "path added", "path gone"};
        const V5Table *t = w5r_table(r);
        int some = 0;
        for (uint32_t k = 0; k < e; k++) {
            const uint8_t *x = b + 16 + 16ull * n + 32ull * k;
            uint32_t no, was, now, off, ln; uint64_t rows;
            if (t && event_table(x) != t->id) continue;
            memcpy(&no, x, 4); memcpy(&was, x + 8, 4); memcpy(&now, x + 12, 4); memcpy(&rows, x + 16, 8); memcpy(&off, x + 24, 4); memcpy(&ln, x + 28, 4);
            NEED(x[4] >= 1 && x[4] <= 3 && (uint64_t)off + ln <= hl, "bad path tree");
            const uint8_t *nm = b + heap + off, *z = memchr(nm, 0, ln);
            uint32_t cl = z ? (uint32_t)(z - nm) : ln;
            if (some++) wjb_put(out, ", ", 2);
            put_num(out, "{\"change\": %u, \"what\": \"%s\", \"column\": ", no, what[x[4]]);
            wj_quote(nm, cl, 0, out);
            wjb_put(out, ", \"path\": ", 10);
            if (z && ln > cl + 1) wj_quote(nm + cl + 1, ln - cl - 1, 0, out); else wjb_put(out, "null", 4);
            put_num(out, ", \"old\": \"%s\", \"new\": \"%s\", \"rows\": %llu}", w5r_type_name(was), w5r_type_name(now), (unsigned long long)rows);
        }
    }
    wjb_put(out, "]", 1);
    return 0;
}

uint64_t *w5r_original_rows(W5R *r, char *err, size_t errlen) {
    int64_t o = w5r_order_col(r);
    if (err && errlen) err[0] = 0;
    if (o < 0) return NULL;
    uint64_t s = 0, n = w5r_rows(r);
    uint8_t *x = w5r_raw(r, (uint32_t)o, &s, &n, 1, err, errlen);
    return (uint64_t *)x;
}

uint32_t w5r_next(const W5R *r) { return w5r_xtn_count(r); }
void w5r_ext(const W5R *r, uint32_t k, const uint8_t **name, uint32_t *nl, int64_t *column, int *critical, int *follows, const uint8_t **data, uint64_t *len) {
    uint64_t l;
    const uint8_t *x = w5r_xtn(r, &l);
    uint32_t n, v[6];
    memcpy(&n, x + 4, 4);
    memcpy(v, x + 16 + 24 * w5r_xtn_at(r, k), 24);
    const uint8_t *heap = x + 16 + 24ull * n;
    *name = heap + v[2]; *nl = v[3]; *data = heap + v[4]; *len = v[5];
    *critical = v[1] & 1; *follows = v[1] >> 1 & 1;
    *column = -1;
    if (v[0] != V5_NONE && !(v[1] & 4)) for (uint32_t q = 0; q < w5r_ncols(r); q++) if (w5r_named(r, q) == v[0]) *column = q;
}

static inline int cmpu(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
int w5r_integrity(const W5R *r, W5Integrity *out) {
    return (r && w5r_core((W5R *)r)) ? v5_integrity(w5r_core((W5R *)r), out) : -1;
}
static int graphs_verify(W5R *r, char *err, size_t errlen);
static int machines_verify(W5R *r, char *err, size_t errlen);
static int codes_verify(W5R *r, char *err, size_t errlen);                      /* utils/graphs/code.c */
static int trees_verify(W5R *r, char *err, size_t errlen);                      /* utils/graphs/tree.c */
static int r_verify(W5R *r, int bytes, char *err, size_t errlen) {      /* bytes: also those of all tables of the image */
    if ((bytes && v5_verify(w5r_core(r), err, errlen)) || trees_verify(r, err, errlen) || graphs_verify(r, err, errlen) || machines_verify(r, err, errlen) || codes_verify(r, err, errlen) || structs_verify(r, err, errlen)) return -1;
    TreePath *tp; uint32_t ntp; int has;
    if (read_tree(r, &tp, &ntp, &has, err, errlen)) return -1;
    if (has) {
        uint32_t nc;
        const V5Col *cs = w5r_cols(r, &nc);
        for (uint32_t i = 0; i < nc; i++) {
            if (cs[i].role == rd2_PATH) continue;
            rd2_Path *p;
            uint32_t np = paths_of(r, i, &p), m = 0;
            int ok = 1;
            for (uint32_t q = 0; q < ntp; q++) if (tp[q].doc == i) {
                m++;
                int f = 0;
                for (uint32_t z = 0; z < np; z++) f |= p[z].col == tp[q].col && p[z].plen == tp[q].plen && !memcmp(p[z].path, tp[q].path, tp[q].plen);
                ok &= f;
            }
            int any = 0;
            for (uint32_t q = 0; q < ntp; q++) any |= tp[q].doc == i;
            if (any && m != np) ok = 0;
            free(p);
            if (!ok) { tree_free(tp, ntp); return rd2_fail(err, errlen, "the path tree does not agree with the columns"); }
        }
    }
    tree_free(tp, ntp);
    uint64_t rows = w5r_rows(r);
    for (uint32_t k = 0; k < w5r_ncols(r); k++) {
        uint32_t i = w5r_named(r, k), nc;
        const V5Col *c = &w5r_cols(r, &nc)[i];
        uint64_t invalid = 0;
        if ((c->dtype >= W5T_TREE && c->dtype <= W5T_CODE) || W5T_IS_STRUCT(c->dtype)) continue;      /* structs_verify, trees_verify, graphs_verify, machines_verify and codes_verify read them */
        int has_valid = 0;
        for (uint64_t at = 0; at < rows || (!rows && at == 0); at += 1 << 16) {
            uint64_t n = rows - at < (1u << 16) ? rows - at : 1u << 16;
            W5Val v;
            if (w5r_values(r, k, at, n, &v, err, errlen)) return -1;
            if (v.formats) {
                int fk = w5r_kid(r, i, rd2_FORMAT);
                for (uint64_t q = 0; q < n && fk >= 0; q++) {
                    uint8_t want = v.valid && !v.valid[q] ? 0 : file_form(c->dtype, v.bytes + (q ? v.ends[q - 1] : 0), v.ends[q] - (q ? v.ends[q - 1] : 0));
                    if (want != v.formats[q]) { w5v_free(&v); return rd2_fail(err, errlen, "a format id does not fit its file"); }
                }
            }
            if (v.valid) { has_valid = 1; for (uint64_t q = 0; q < n; q++) invalid += !v.valid[q]; }
            w5v_free(&v);
            if (!rows) break;
        }
        int dt = 0;
        if (c->dtype == 0x43) { uint32_t tl; w5r_tail(r, i, &tl); dt = tl > 0; }
        if (has_valid || !dt) if (c->nulls != invalid) return rd2_fail(err, errlen, "wrong null count of column '%.*s'", (int)c->name_len, c->name);
    }
    if (w5r_order_col(r) >= 0) {
        uint64_t *o = w5r_original_rows(r, err, errlen);
        if (!o) return -1;
        qsort(o, rows, 8, cmpu);
        for (uint64_t q = 0; q < rows; q++) if (o[q] != q) { free(o); return rd2_fail(err, errlen, "bad row order"); }
        free(o);
    }
    return 0;
}
int w5r_verify(W5R *r, char *err, size_t errlen) { return r_verify(r, 1, err, errlen); }

const char *w5_format_name(uint8_t id) {
    switch (id) {
    case 1: return "png"; case 2: return "jpeg"; case 3: return "webp"; case 4: return "jxl"; case 5: return "avif"; case 6: return "bmp"; case 7: return "gif";
    case 8: return "svg"; case 9: return "heic"; case 10: return "tiff"; case 16: return "mp4"; case 17: return "mkv"; case 18: return "webm"; case 19: return "mov";
    case 20: return "avi"; case 32: return "wav"; case 33: return "flac"; case 34: return "opus"; case 35: return "mp3"; case 36: return "aac"; case 37: return "ogg"; case 38: return "aiff";
    case 0: return NULL;
    case W5_USE + 1: return "dataset"; case W5_USE + 2: return "database"; case W5_USE + 3: return "version"; case W5_USE + 4: return "filesystem"; case W5_USE + 5: return "archive"; case W5_USE + 6: return "package";
    }
    return "raw";
}
#undef T_TEXT
#undef T_JSON
#undef T_YAML
#undef T_TABLE
#undef T_DEC
#undef NEED
