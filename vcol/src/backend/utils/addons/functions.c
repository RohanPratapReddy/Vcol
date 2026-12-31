/* functions.c: columns of values for functions of add-ons (.dmp/design/addon-functions.md section 6), the same layout as _safe/addons/src/columns.rs.
 * Vcol writes the columns of a block here; the port in Rust checks them once more, and checks everything that comes back before C reads it here.
 * Reading here still checks every length: nothing is trusted because Rust has seen it. */
#include "addons.h"

enum { VFC_NUMBER = 1, VFC_WHOLE, VFC_DECIMAL, VFC_TEXT, VFC_YESNO, VFC_DATE, VFC_TIME, VFC_BYTES, VFC_LIST };
typedef struct { uint8_t kind, inner; uint32_t rows, at; WJBuf blank, fixed, offs, body; int any_blank; } VfcCol;
typedef struct { uint8_t kind, inner; uint32_t rows; const uint8_t *blank, *data, *offs, *body; uint64_t nbody; } VfcView;

static uint32_t vfc_size(uint8_t kind) { return kind == VFC_YESNO ? 1 : kind == VFC_DECIMAL ? 16 : kind <= VFC_TIME && kind != VFC_TEXT ? 8 : 0; }
static void vfc_u32(WJBuf *b, uint32_t v) { uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; wjb_put(b, x, 4); }
static uint32_t vfc_r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t vfc_r64(const uint8_t *p) { uint64_t v = 0; for (int k = 7; k >= 0; k--) v = v << 8 | p[k]; return v; }

static void vfc_begin(VfcCol *c, uint8_t kind, uint8_t inner, uint32_t rows) {
    memset(c, 0, sizeof *c); c->kind = kind; c->inner = inner; c->rows = rows;
    const uint8_t zero = 0; for (uint32_t k = 0; k < (rows + 7) / 8; k++) wjb_put(&c->blank, &zero, 1);
    if (!vfc_size(kind)) vfc_u32(&c->offs, 0);
}
static void vfc_next(VfcCol *c) { c->at++; if (!vfc_size(c->kind)) vfc_u32(&c->offs, (uint32_t)c->body.n); }
static void vfc_blank(VfcCol *c) {
    if (c->at >= c->rows) return;
    c->blank.p[c->at / 8] |= (uint8_t)(1u << (c->at % 8)); c->any_blank = 1;
    const uint8_t zero[16] = {0}; const uint32_t s = vfc_size(c->kind); if (s) wjb_put(&c->fixed, zero, s);
    vfc_next(c);
}
static void vfc_fixed(VfcCol *c, const void *p, uint32_t n) { if (c->at >= c->rows || n != vfc_size(c->kind)) return; wjb_put(&c->fixed, p, n); vfc_next(c); }
static void vfc_piece(VfcCol *c, const void *p, uint32_t n) { if (c->at >= c->rows || vfc_size(c->kind)) return; if (n) wjb_put(&c->body, p, n); vfc_next(c); }
static void vfc_end(VfcCol *c, WJBuf *out) {
    while (c->at < c->rows) vfc_blank(c);                            /* a row that was forgotten is blank, never shifted */
    const uint8_t head[4] = {c->kind, (uint8_t)(c->any_blank ? 1 : 0), c->inner, 0};
    wjb_put(out, head, 4); vfc_u32(out, c->rows);
    if (c->any_blank && c->blank.n) wjb_put(out, c->blank.p, c->blank.n);
    if (vfc_size(c->kind)) { if (c->fixed.n) wjb_put(out, c->fixed.p, c->fixed.n); }
    else { wjb_put(out, c->offs.p, c->offs.n); if (c->body.n) wjb_put(out, c->body.p, c->body.n); }
    free(c->blank.p); free(c->fixed.p); free(c->offs.p); free(c->body.p); memset(c, 0, sizeof *c);
}

/* what came back: u16 columns, the columns, then the rest (the errors). 0, or VU_E_DATA */
static int vfc_read(const uint8_t *p, uint64_t n, VfcView *cols, uint32_t most, uint32_t *ncols, const uint8_t **rest, uint64_t *restn) {
    if (n < 2) return VU_E_DATA;
    const uint32_t m = (uint32_t)p[0] | (uint32_t)p[1] << 8; uint64_t at = 2;
    if (m > most) return VU_E_DATA;
    for (uint32_t k = 0; k < m; k++) {
        VfcView *v = &cols[k]; memset(v, 0, sizeof *v);
        if (n - at < 8) return VU_E_DATA;
        v->kind = p[at]; const uint8_t flags = p[at + 1]; v->inner = p[at + 2]; v->rows = vfc_r32(p + at + 4); at += 8;
        if (!v->kind || v->kind > VFC_LIST || flags > 1) return VU_E_DATA;
        if (flags) { const uint64_t b = ((uint64_t)v->rows + 7) / 8; if (n - at < b) return VU_E_DATA; v->blank = p + at; at += b; }
        const uint32_t s = vfc_size(v->kind);
        if (s) { const uint64_t b = (uint64_t)v->rows * s; if (n - at < b) return VU_E_DATA; v->data = p + at; at += b; continue; }
        const uint64_t o = ((uint64_t)v->rows + 1) * 4; if (n - at < o) return VU_E_DATA;
        v->offs = p + at; at += o;
        uint32_t last = 0; for (uint32_t r = 0; r <= v->rows; r++) { const uint32_t x = vfc_r32(v->offs + 4 * (uint64_t)r); if (x < last || (r == 0 && x)) return VU_E_DATA; last = x; }
        if (n - at < last) return VU_E_DATA;
        v->body = p + at; v->nbody = last; at += last;
    }
    *ncols = m; *rest = p + at; *restn = n - at;
    return 0;
}
static int vfc_is_blank(const VfcView *v, uint32_t row) { return v->blank && (v->blank[row / 8] >> (row % 8) & 1); }
static int vfc_get_piece(const VfcView *v, uint32_t row, const uint8_t **p, uint32_t *n) {
    if (!v->offs || row >= v->rows) return 0;
    const uint32_t a = vfc_r32(v->offs + 4 * (uint64_t)row), b = vfc_r32(v->offs + 4 * (uint64_t)row + 4);
    *p = v->body + a; *n = b - a; return 1;
}
static int64_t vfc_get_i64(const VfcView *v, uint32_t row) { return v->data && row < v->rows ? (int64_t)vfc_r64(v->data + 8 * (uint64_t)row) : 0; }
static double vfc_get_f64(const VfcView *v, uint32_t row) { const uint64_t u = v->data && row < v->rows ? vfc_r64(v->data + 8 * (uint64_t)row) : 0; double d; memcpy(&d, &u, 8); return d; }
static __int128 vfc_get_dec(const VfcView *v, uint32_t row) { __int128 d = 0; if (v->data && row < v->rows) memcpy(&d, v->data + 16 * (uint64_t)row, 16); return d; }      /* little endian, as everywhere Vcol runs */

/* The beginnings of names that built-in functions have (T.TEST, NORM.DIST, TENSOR..): an add-on with such a name has no functions in formulas and SQL. Filled from names.c */
static int vfc_taken(const char *prefix);
/* utils/addons/hosts: OFFICE.. and FFMPEG.FILTER, the user's LibreOffice and ffmpeg in formulas (addon-office-ffmpeg.md). host: 1 office, 2 ffmpeg; 0: none of the two */
typedef struct { char *prog; uint32_t memory, seconds; } VhoMay;      /* its program (vcol_addon_free), and what its limits allow: MiB and seconds, 0: nothing said */
static int vho_ready(int host, const char *account, VhoMay *m, char *err, size_t errlen);
/* Formulas and views that stand in a file: while this is set, or a view is read, a function of an add-on needs the yes of this account for this file (qfa_yes in db/sql/query.c) */
static __thread int vfc_stored;
/* A default as the description has it: JSON. *n: its length; NULL: a blank. *own: for free(). A text that is no JSON counts as it stands (older add-ons wrote it bare) */
static const char *vfc_default(const char *t, size_t *n, char **own) {
    *own = NULL; if (!t || !*t || !strcmp(t, "null")) return NULL;
    *n = strlen(t); if (*t != '"') return t;
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)t, *n);
    if (x >= 0 && j.node[x].t == WJ_STR) { *n = (size_t)j.node[x].v.s.b; *own = (char *)edit_xmalloc(*n + 1); memcpy(*own, j.text + j.node[x].v.s.a, *n); (*own)[*n] = 0; t = *own; }
    wj_free(&j); return t;
}
static int vho_host(const char *prefix) { return !strcasecmp(prefix, "office") ? 1 : !strcasecmp(prefix, "ffmpeg") ? 2 : 0; }

/* vcol addon try SHOP.PRICE 100 0.2, and the same call of the SDKs: the values as texts, read as the types of the inputs say. *out: {"name", "result"} or {"name", "error"}, for free().
 * The add-on is started as from a query, with its conditions. 0, or a VU_E_ */
int vcol_addon_try(const char *full, const char *const *values, uint32_t n, char **out, char *err, size_t errlen) {
    char e[300]; int why = 0; VcolAddonFnInfo i; VcolAddonAsk ask;
    if (!full || !out || (n && !values)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    if ((why = vcol_addons_ready(e, sizeof e))) return vu_fail(err, errlen, vcol_addons_code(why), "%s", e);
    memset(&ask, 0, sizeof ask); vcol_addons_clock(&ask.now, &ask.offset);
    VcolAddonFn *f = vcol_addon_fn_find(full, &ask, &i, &why, e, sizeof e);
    if (!f) return vu_fail(err, errlen, vcol_addons_code(why), "%s", e);
    int rc = VU_OK;
    if (i.kind != 1 && n == 0) rc = vu_fail(err, errlen, VU_E_ARG, "%s works over a column: give its values", full);
    if (!rc && i.kind == 1 && (n < i.need || (i.most != UINT32_MAX && n > i.most))) rc = vu_fail(err, errlen, VU_E_ARG, "%s takes %u%s values, not %u", full, i.need, i.most == UINT32_MAX ? " or more" : i.most == i.need ? "" : " or more", n);
    WJBuf b = {0}; uint32_t ncol = 0, rows = 1;
    if (!rc && i.kind == 1) {                                         /* one row: a value for each input */
        ncol = n; while (ncol < i.inputs && (i.flags[ncol] & 1)) ncol++;
        for (uint32_t z = 0; z < ncol && !rc; z++) {
            const uint32_t j = z < i.inputs ? z : i.inputs - 1; const uint8_t kd = i.types[2 * j], in = i.types[2 * j + 1];
            size_t dn = 0; char *own = NULL, *end = NULL; const char *v = z < n ? values[z] : vfc_default(vcol_addon_fn_default(f, z), &dn, &own); VfcCol c; vfc_begin(&c, kd, in, 1);
            if (!v || (z < n && (!*v || !strcasecmp(v, "blank") || !strcmp(v, "null")))) vfc_blank(&c);
            else if (z >= n && (kd == VFC_TEXT || kd == VFC_BYTES)) vfc_piece(&c, v, (uint32_t)dn);
            else if (kd == VFC_NUMBER) { const double d = strtod(v, &end); if (*end) rc = vu_fail(err, errlen, VU_E_ARG, "'%.40s' is no number", v); vfc_fixed(&c, &d, 8); }
            else if (kd == VFC_WHOLE || kd == VFC_DATE || kd == VFC_TIME) { const long long x = strtoll(v, &end, 10); if (*end) rc = vu_fail(err, errlen, VU_E_ARG, "'%.40s' is no whole number%s", v, kd == VFC_WHOLE ? "" : kd == VFC_DATE ? " (days since 1970)" : " (microseconds since 1970)"); const int64_t y = x; vfc_fixed(&c, &y, 8); }
            else if (kd == VFC_DECIMAL) { const double d = strtod(v, &end); if (*end) rc = vu_fail(err, errlen, VU_E_ARG, "'%.40s' is no number", v); double s = d; for (uint8_t k = 0; k < in; k++) s *= 10; const __int128 x = (__int128)llround(s); vfc_fixed(&c, &x, 16); }
            else if (kd == VFC_YESNO) { const uint8_t y = !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcmp(v, "1"); vfc_fixed(&c, &y, 1); }
            else if (kd == VFC_TEXT || kd == VFC_BYTES) { size_t l = strlen(v); if (l >= 2 && v[0] == '"' && v[l - 1] == '"') { v++; l -= 2; } vfc_piece(&c, v, (uint32_t)l); }
            else rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the input %u of %s takes a list, which try cannot give yet", z + 1, full);
            vfc_end(&c, &b); free(own);
        }
    } else if (!rc) {                                                 /* all, list: the values are one column of the first input */
        const uint8_t kd = i.types[0], in = i.types[1]; VfcCol c; vfc_begin(&c, kd, in, n); ncol = 1; rows = n;
        for (uint32_t z = 0; z < n && !rc; z++) {
            char *end = NULL; const char *v = values[z];
            if (kd == VFC_NUMBER) { const double d = strtod(v, &end); if (*end) rc = vu_fail(err, errlen, VU_E_ARG, "'%.40s' is no number", v); vfc_fixed(&c, &d, 8); }
            else if (kd == VFC_WHOLE) { const int64_t x = strtoll(v, &end, 10); if (*end) rc = vu_fail(err, errlen, VU_E_ARG, "'%.40s' is no whole number", v); vfc_fixed(&c, &x, 8); }
            else if (kd == VFC_TEXT) vfc_piece(&c, v, (uint32_t)strlen(v));
            else rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "try gives a column of numbers, whole numbers or texts");
        }
        vfc_end(&c, &b);
    }
    const uint8_t *got = NULL; uint64_t gotn = 0;
    if (!rc && (why = vcol_addon_fn_call(f, b.p, b.n, ncol, rows, 0, &got, &gotn, e, sizeof e))) rc = vu_fail(err, errlen, vcol_addons_code(why), "%s", e);
    free(b.p);
    VfcView v[256]; uint32_t nv = 0; const uint8_t *rest = NULL; uint64_t restn = 0;
    if (!rc && (!got || vfc_read(got, gotn, v, 256, &nv, &rest, &restn) || !nv)) rc = vu_fail(err, errlen, VU_E_DATA, "an answer that cannot be read");
    if (!rc) {
        WJBuf o = {0}; vu_s(&o, "{\"name\":"); vu_q(&o, full);
        if (restn >= 12 && vfc_r32(rest)) { const uint32_t l = vfc_r32(rest + 8); vu_s(&o, ",\"error\":"); char *t = (char *)edit_xmalloc((size_t)l + 1); memcpy(t, rest + 12, restn - 12 < l ? (size_t)(restn - 12) : l); t[restn - 12 < l ? restn - 12 : l] = 0; vu_q(&o, t); free(t); }
        vu_s(&o, ",\"result\":"); if (nv > 1 || v[0].rows != 1) vu_s(&o, "[");
        for (uint32_t col = 0; col < nv; col++) for (uint32_t r = 0; r < v[col].rows; r++) {
            if (col || r) vu_s(&o, ",");
            const VfcView *x = &v[col]; char num[64]; const uint8_t *p; uint32_t l;
            if (vfc_is_blank(x, r)) { vu_s(&o, "null"); continue; }
            switch (x->kind) {
            case VFC_NUMBER: { const double d = vfc_get_f64(x, r); if (isfinite(d)) { snprintf(num, sizeof num, "%.17g", d); vu_s(&o, num); } else vu_s(&o, "null"); break; }
            case VFC_WHOLE: case VFC_DATE: case VFC_TIME: snprintf(num, sizeof num, "%lld", (long long)vfc_get_i64(x, r)); vu_s(&o, num); break;
            case VFC_DECIMAL: { const __int128 d = vfc_get_dec(x, r); double s = (double)d; for (uint8_t k = 0; k < x->inner; k++) s /= 10; snprintf(num, sizeof num, "%.*f", x->inner, s); vu_s(&o, num); break; }
            case VFC_YESNO: vu_s(&o, x->data[r] ? "true" : "false"); break;
            case VFC_TEXT: if (vfc_get_piece(x, r, &p, &l)) { char *t = (char *)edit_xmalloc((size_t)l + 1); memcpy(t, p, l); t[l] = 0; vu_q(&o, t); free(t); } break;
            default: if (vfc_get_piece(x, r, &p, &l)) { snprintf(num, sizeof num, "\"%u bytes\"", l); vu_s(&o, num); } break;
            }
        }
        if (nv > 1 || v[0].rows != 1) vu_s(&o, "]");
        vu_s(&o, "}"); wjb_put(&o, "", 1); *out = (char *)o.p;
    }
    vcol_addon_fn_close(f);
    return rc;
}
