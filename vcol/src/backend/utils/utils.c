/* utils.c: see utils.h. vcol.c includes this file at its end, so everything here can use what the library has inside; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vu_part_of_vcol_c;
#else
#include "utils.h"
#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

static int vu_fail(char *err, size_t errlen, int code, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return code;
}
/* a message is always there to look at, also when the caller wants none */
#define VU_ERR char vu_own[512]; if (!err || !errlen) { err = vu_own; errlen = sizeof vu_own; } err[0] = 0
#define VU_SYS(what) vu_sys(err, errlen, errno, what)
static int vu_sys(char *err, size_t errlen, int e, const char *what) { return e == EBADMSG && vcf_code ? vu_fail(err, errlen, vcf_code, "%s: %s", what, vcf_text) : vu_fail(err, errlen, vu_classify(e, NULL), "%s: %s", what, strerror(e)); }
static inline void vu_s(WJBuf *b, const char *t) { wjb_put(b, t, strlen(t)); }
static void vu_q(WJBuf *b, const char *t) {                          /* a message may be cut inside a character: what is no UTF-8 becomes '?', else the JSON would lack a value */
    const size_t n = strlen(t); if (!wj_quote((const uint8_t *)t, n, 1, b)) return;
    char *s = (char *)edit_xmalloc(n + 1); memcpy(s, t, n + 1); for (size_t k = 0; k < n;) { size_t w = 4 < n - k ? 4 : n - k; while (w && !wj_utf8((const uint8_t *)s + k, w)) w--; if (w) k += w; else s[k++] = '?'; }
    wj_quote((const uint8_t *)s, n, 1, b); free(s);
}
static void vu_f(WJBuf *b, const char *f, ...) {                     /* numbers and other things that need no quoting */
    char t[256];
    va_list a;
    va_start(a, f);
    const int n = vsnprintf(t, sizeof t, f, a);
    va_end(a);
    if (n < (int)sizeof t) { vu_s(b, t); return; }
    char *all = (char *)edit_xmalloc((size_t)n + 1);                  /* never cut off */
    va_start(a, f);
    vsnprintf(all, (size_t)n + 1, f, a);
    va_end(a);
    vu_s(b, all); free(all);
}
static inline char *vu_dup(const void *p, size_t n) { char *q = (char *)edit_xmalloc(n + 1); if (n) memcpy(q, p, n); q[n] = 0; return q; }
static char *vu_join(const char *a, const char *b) { size_t n = strlen(a), m = strlen(b); char *q = (char *)edit_xmalloc(n + m + 1); memcpy(q, a, n); memcpy(q + n, b, m + 1); return q; }
static char *vu_path(const char *dir, const char *name) {
    size_t n = strlen(dir);
    char *a = n && dir[n - 1] != '/' ? vu_join(dir, "/") : vu_dup(dir, n), *r = vu_join(a, name);
    free(a);
    return r;
}
static char *vu_dir_of(const char *path) {
    const char *s = strrchr(path, '/');
#ifdef _WIN32
    const char *b = strrchr(path, '\\');
    if (b && (!s || b > s)) s = b;
#endif
    return !s ? vu_dup(".", 1) : s == path ? vu_dup("/", 1) : vu_dup(path, (size_t)(s - path));
}
static int64_t vu_now_ms(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int64_t vu_mtime_ns(const V9Stat *s) {
#if defined(_WIN32)
    return (int64_t)s->st_mtime * 1000000000;
#elif defined(__APPLE__)
    return (int64_t)s->st_mtimespec.tv_sec * 1000000000 + s->st_mtimespec.tv_nsec;
#else
    return (int64_t)s->st_mtim.tv_sec * 1000000000 + s->st_mtim.tv_nsec;
#endif
}

/* ================================================================ 6. errors and numbers */

const char *vu_error_name(int code) {
    static const char *const t[] = {"ok", "argument", "not found", "exists", "permission", "io", "busy", "full", "corrupt", "schema", "data", "limit", "conflict", "fenced", "unsupported", "other"};
    return code > 0 || code < VU_E_OTHER ? "other" : t[-code];
}
int vu_retryable(int code) { return code == VU_E_IO || code == VU_E_BUSY ? 1 : code == VU_E_CONFLICT ? 2 : 0; }
int vu_classify(int e, const char *msg) {
    switch (e) {
    case 0: break;
    case ENOENT: case ENOTDIR: return VU_E_NOTFOUND;
    case EEXIST: case ENOTEMPTY: return VU_E_EXISTS;
    case EACCES: case EPERM: case EROFS: return VU_E_PERM;
    case ENOSPC: case EMFILE: case ENFILE: case EFBIG: return VU_E_FULL;
#ifdef EDQUOT
    case EDQUOT: return VU_E_FULL;
#endif
    case EAGAIN: case EBUSY: return VU_E_BUSY;
#ifdef ETXTBSY
    case ETXTBSY: return VU_E_BUSY;
#endif
    case EINVAL: case EISDIR: case ENAMETOOLONG: return VU_E_ARG;
    case EIO: case EINTR: case ETIMEDOUT: case ECONNRESET: case ENETUNREACH: return VU_E_IO;
#ifdef ESTALE
    case ESTALE: return VU_E_IO;
#endif
    default: return VU_E_OTHER;
    }
    if (!msg || !*msg) return VU_E_OTHER;
    static const int sys[] = {ENOENT, EACCES, EPERM, EROFS, ENOSPC, EMFILE, EIO, EEXIST, EISDIR};      /* the library puts strerror's text at the end */
    size_t n = strlen(msg);
    for (size_t k = 0; k < sizeof sys / sizeof *sys; k++) { const char *t = strerror(sys[k]); size_t m = strlen(t); if (m <= n && !strcmp(msg + n - m, t)) return vu_classify(sys[k], NULL); }
    static const struct { const char *t; int code; } say[] = {
        {"kept by Vcol for its own files", VU_E_ARG}, {"somebody else changed the", VU_E_CONFLICT}, {".pkg.vcol are for packages", VU_E_ARG}, {"sealed: give the key", VU_E_PERM}, {"does not allow", VU_E_PERM}, {"is not allowed here", VU_E_PERM}, {"it is encrypted", VU_E_PERM}, {"a version of a family", VU_E_PERM}, {"begin again", VU_E_CONFLICT}, {"another writer", VU_E_BUSY}, {"a reader has kept", VU_E_BUSY}, {"this file is a replica", VU_E_PERM}, {"only the program that replicates", VU_E_PERM}, {"another primary has taken over", VU_E_FENCED}, {"no word from the replicas", VU_E_BUSY}, {"changed while", VU_E_CONFLICT},
        {"the file was cut off", VU_E_CORRUPT}, {"holds no old values", VU_E_UNSUPPORTED}, {"limit", VU_E_LIMIT}, {"too many", VU_E_LIMIT},
        {"no such column", VU_E_SCHEMA}, {"no column", VU_E_SCHEMA}, {"column count", VU_E_SCHEMA}, {"same names and types", VU_E_SCHEMA}, {"name or type", VU_E_SCHEMA}, {"mismatch: expected", VU_E_SCHEMA},
        {"not found", VU_E_NOTFOUND}, {"no version", VU_E_NOTFOUND},
        {"CRC", VU_E_CORRUPT}, {"hash", VU_E_CORRUPT}, {"SHA", VU_E_CORRUPT}, {"bad ", VU_E_CORRUPT}, {"truncated", VU_E_CORRUPT}, {"not a container", VU_E_CORRUPT}, {"magic", VU_E_CORRUPT},
        {"outside the file", VU_E_CORRUPT}, {"overlap", VU_E_CORRUPT},
        {"unsupported", VU_E_UNSUPPORTED}, {"cannot", VU_E_UNSUPPORTED}, {"invalid", VU_E_ARG}
    };
    for (size_t k = 0; k < sizeof say / sizeof *say; k++) if (strstr(msg, say[k].t)) return say[k].code;
    return VU_E_OTHER;
}
double vu_backoff_ms(uint32_t attempt, double base, double cap) {
    double t = base > 0 ? base : 10;
    if (!(cap > 0)) cap = 10000;
    for (uint32_t k = 0; k < attempt && t < cap; k++) t *= 2;
    if (t > cap) t = cap;
    return t / 2 + t / 2 * ((double)(v9_random_seed() >> 11) / 9007199254740992.0);
}
void vu_metrics_add(VuMetrics *t, const VuMetrics *m) {
    t->bytes_file += m->bytes_file; t->bytes_decoded += m->bytes_decoded; t->bytes_written += m->bytes_written;
    t->rows_read += m->rows_read; t->rows_out += m->rows_out; t->rows_filtered += m->rows_filtered; t->rows_rejected += m->rows_rejected;
    t->batches += m->batches; t->full_scans += m->full_scans; t->seconds += m->seconds;
}
void vu_metrics_json(const VuMetrics *m, WJBuf *o) {
#define VU_U(x) (unsigned long long)(x)
    vu_f(o, "{\"bytes_file\":%llu,\"bytes_decoded\":%llu,\"bytes_written\":%llu,", VU_U(m->bytes_file), VU_U(m->bytes_decoded), VU_U(m->bytes_written));
    vu_f(o, "\"rows_read\":%llu,\"rows_out\":%llu,\"rows_filtered\":%llu,\"rows_rejected\":%llu,", VU_U(m->rows_read), VU_U(m->rows_out), VU_U(m->rows_filtered), VU_U(m->rows_rejected));
    vu_f(o, "\"batches\":%llu,\"full_scans\":%llu,\"seconds\":", VU_U(m->batches), VU_U(m->full_scans));
    wj_float(m->seconds, o);
    vu_s(o, "}");
}

/* ================================================================ 1. schemas */

/* utils/forms.c: what structs, enums, bytes, complex numbers and fractions consist of */
static int form_is(const char *type);
static char *form_of(const W5In *c);
static char *form_col(W5Many *s, uint32_t c);
static int form_same(const VuField *a, const VuField *b);
static int form_check(const WJDoc *d, int64_t obj, const char *type, WJBuf *o, int deep, char *err, size_t errlen);
static int form_cell(const W5In *c, uint64_t r, WJBuf *o);
static int form_from(const W5In *c, const VuField *f, uint8_t *bad, W5In *o, W5Keep *k, char *err, size_t errlen);

static const char *const vu_units[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};

static void vu_field_free(VuField *f) { free(f->name); free(f->paths); free(f->form); memset(f, 0, sizeof *f); }
static void vu_field_done(VuField *f) { free(f->form); f->form = NULL; }      /* one of vu_in_field: only its form is its own */
void vu_schema_free(VuSchema *s) {
    if (!s) return;
    for (uint32_t k = 0; k < s->n; k++) vu_field_free(&s->f[k]);
    free(s->f);
    memset(s, 0, sizeof *s);
}
static VuField *vu_field_new(VuSchema *s, const void *name, uint64_t n) {
    s->f = (VuField *)conv_xrealloc(s->f, ((size_t)s->n + 1) * sizeof *s->f);
    VuField *f = &s->f[s->n++];
    memset(f, 0, sizeof *f);
    f->name = vu_dup(name, (size_t)n); f->name_len = (uint32_t)n;
    return f;
}
/* the type of another field, not its name */
static void vu_field_like(VuField *f, const VuField *from) {
    memcpy(f->type, from->type, sizeof f->type);
    f->unit = from->unit; f->places = from->places;
    f->form = from->form ? vu_dup(from->form, strlen(from->form)) : NULL;
}
static int vu_type_known(const char *t) {
    static const char *const all[] = {"bool", "i1", "i2", "i4", "i8", "u1", "u2", "u4", "u8", "f2", "f4", "f8", "char", "text", "json", "yaml", "table", "datetime", "decimal", "nominal", "ordinal",
                                      "image", "video", "audio", "vector", "matrix", "tensor", "av", "tree", "graph", "machine", "code", "struct", "enum", "bytes", "complex", "fraction", "vcol"};
    for (size_t k = 0; k < sizeof all / sizeof *all; k++) if (!strcmp(all[k], t)) return 1;
    return 0;
}
int vu_schema_add(VuSchema *s, const char *name, const char *type, int more, int nullable) {
    if (!s || !name || !type || !vu_type_known(type) || vu_schema_find(s, name, strlen(name)) >= 0) return VU_E_ARG;
    int dt = !strcmp(type, "datetime"), de = !strcmp(type, "decimal");
    if ((dt && (more < 0 || more > 9)) || (de && (more < 0 || more > 18))) return VU_E_ARG;
    VuField *f = vu_field_new(s, name, strlen(name));
    snprintf(f->type, sizeof f->type, "%s", type);
    f->unit = dt ? more : 0; f->places = de ? more : 0; f->nullable = nullable != 0;
    return VU_OK;
}
int64_t vu_schema_find(const VuSchema *s, const char *name, uint64_t len) {
    for (uint32_t k = 0; k < s->n; k++) if (s->f[k].name_len == len && !memcmp(s->f[k].name, name, (size_t)len)) return k;
    return -1;
}
static int vu_schema_of(W5Many *s, VuSchema *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    for (uint32_t c = 0; c < w5set_ncols(s); c++) {
        W5ColInfo in;
        if (w5set_col_info(s, c, &in)) { vu_schema_free(out); return vu_fail(err, errlen, VU_E_OTHER, "column %u cannot be described", c); }
        VuField *f = vu_field_new(out, in.name, in.name_len);
        int u = w5set_dt_unit(s, c);
        if (u >= 0) { snprintf(f->type, sizeof f->type, "datetime"); f->unit = u; }
        else snprintf(f->type, sizeof f->type, "%s", w5r_type_name(in.dtype));
        if (in.dtype >= W5T_DECIMAL) f->places = (int)(in.dtype - W5T_DECIMAL);
        f->form = form_col(s, c);
        f->nullable = in.nulls > 0 || u >= 0 || s->ov != NULL;       /* with changes on top the count is not that of the table */
        if (in.dtype == W5T_JSON || in.dtype == W5T_YAML) {
            WJBuf b = {0};
            if (w5set_fields(s, c, &b, err, errlen)) { free(b.p); vu_schema_free(out); return vu_classify(0, err); }
            f->paths = vu_dup(b.p, (size_t)b.n);
            free(b.p);
        }
    }
    return VU_OK;
}
int vu_schema_read(const char *path, VuSchema *out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    if (vt_is(path) && !vt_there(path)) return vt_declared(path, out, err, errlen);      /* no rows yet: what was declared */
    W5Many *s = w5set_open(path, 2, err, errlen);
    if (!s) return vu_classify(0, err);
    int rc = vu_schema_of(s, out, err, errlen);
    w5set_close(s);
    return rc;
}
static void vu_type_text(const VuField *f, WJBuf *o) {
    vu_s(o, f->type);
    if (!strcmp(f->type, "datetime")) { vu_s(o, "["); vu_s(o, vu_units[f->unit]); vu_s(o, "]"); }
    if (!strcmp(f->type, "decimal")) vu_f(o, "(%d)", f->places);
}
/* one column. whole: with what is only true for a column of a table */
static void vu_field_json(const VuField *f, int whole, WJBuf *o) {
    vu_s(o, "{\"name\":"); wj_quote((const uint8_t *)f->name, f->name_len, 1, o);
    vu_s(o, ",\"type\":"); vu_q(o, f->type);
    if (!strcmp(f->type, "datetime")) { vu_s(o, ",\"unit\":"); vu_q(o, vu_units[f->unit]); }
    if (!strcmp(f->type, "decimal")) vu_f(o, ",\"places\":%d", f->places);
    const size_t n = f->form ? strlen(f->form) : 0;
    if (n > 2) { vu_s(o, ","); wjb_put(o, f->form + 1, n - 2); }      /* its members stand beside the type */
    if (whole) vu_s(o, f->nullable ? ",\"nullable\":true" : ",\"nullable\":false");
    if (whole && f->pii) { vu_s(o, ",\"pii\":"); vu_q(o, vu_pii_name(f->pii)); }
    if (whole && f->paths) { vu_s(o, ",\"paths\":"); vu_s(o, f->paths); }
    vu_s(o, "}");
}
void vu_schema_json(const VuSchema *s, WJBuf *o) {
    vu_s(o, "[");
    for (uint32_t k = 0; k < s->n; k++) {
        if (k) vu_s(o, ",");
        vu_field_json(&s->f[k], 1, o);
    }
    vu_s(o, "]");
}
/* the member of an object, -1: not there */
static int64_t vu_get(const WJDoc *d, int64_t obj, const char *key) {
    if (obj < 0 || d->node[obj].t != WJ_OBJ) return -1;
    uint64_t *k, *v;
    uint32_t n = wj_items(d, (uint64_t)obj, &k, &v);
    int64_t r = -1;
    for (uint32_t q = 0; q < n; q++) if (d->node[k[q]].v.s.b == strlen(key) && !memcmp(d->text + d->node[k[q]].v.s.a, key, strlen(key))) r = (int64_t)v[q];
    free(k); free(v);
    return r;
}
static char *vu_get_str(const WJDoc *d, int64_t obj, const char *key) {      /* malloc'ed; NULL: not there, no text, or with a zero byte in it */
    int64_t x = vu_get(d, obj, key);
    if (x < 0 || d->node[x].t != WJ_STR || memchr(d->text + d->node[x].v.s.a, 0, (size_t)d->node[x].v.s.b)) return NULL;
    return vu_dup(d->text + d->node[x].v.s.a, (size_t)d->node[x].v.s.b);
}
static int64_t vu_get_int(const WJDoc *d, int64_t obj, const char *key, int64_t no) { int64_t x = vu_get(d, obj, key); return x >= 0 && d->node[x].t == WJ_INT ? d->node[x].v.i : no; }
int vu_schema_parse(const uint8_t *json, uint64_t n, VuSchema *out, char *err, size_t errlen) {
    VU_ERR;
    memset(out, 0, sizeof *out);
    WJDoc d; wj_init(&d);
    int64_t root = wj_parse(&d, json, n);
    int rc = VU_OK;
    if (root < 0 || d.node[root].t != WJ_ARR) rc = vu_fail(err, errlen, VU_E_ARG, "a schema is a JSON list of columns%s%s", root < 0 ? ": " : "", root < 0 ? d.err : "");
    uint64_t at = (uint64_t)root + 1;
    for (uint32_t k = 0; !rc && k < d.node[root].n; k++, at = wj_next(&d, at)) {
        int64_t o = (int64_t)at, nu = vu_get(&d, o, "nullable"), pa = vu_get(&d, o, "paths");
        char *name = vu_get_str(&d, o, "name"), *type = vu_get_str(&d, o, "type"), *unit = vu_get_str(&d, o, "unit"), *pii = vu_get_str(&d, o, "pii");
        int more = (int)vu_get_int(&d, o, "places", 0);
        if (type && !strcmp(type, "datetime")) { more = -1; for (int u = 0; unit && u < 10; u++) if (!strcmp(unit, vu_units[u])) more = u; }
        if (!name || !type || vu_schema_add(out, name, type, more, nu < 0 || d.node[nu].t != WJ_FALSE)) rc = vu_fail(err, errlen, VU_E_ARG, "column %u of the schema: the name is missing or there twice, or the type is not known", k);
        else {
            VuField *f = &out->f[out->n - 1];
            for (int p = VU_PII_NONE; pii && p <= VU_PII_BIRTH; p++) if (!strcmp(pii, vu_pii_name(p))) f->pii = p;
            if (form_is(type)) {
                WJBuf b = {0}; char e[300] = "";
                if (form_check(&d, o, type, &b, 0, e, sizeof e)) rc = vu_fail(err, errlen, VU_E_ARG, "column '%s' of the schema: %s", name, e); else f->form = vu_dup(b.p, (size_t)b.n);
                free(b.p);
            }
            if (pa >= 0) { WJBuf b = {0}; wj_dump(&d, (uint64_t)pa, 1, &b); f->paths = vu_dup(b.p, (size_t)b.n); free(b.p); }
        }
        free(name); free(type); free(unit); free(pii);
    }
    wj_free(&d);
    if (rc) vu_schema_free(out);
    return rc;
}
static inline int vu_same_type(const VuField *a, const VuField *b) { return !strcmp(a->type, b->type) && a->unit == b->unit && a->places == b->places && form_same(a, b); }
static inline int vu_num_type(const char *t, char *k, int *w) { if (!strchr("iuf", t[0]) || !t[0] || t[1] < '1' || t[1] > '8' || t[2]) return 0; *k = t[0]; *w = t[1] - '0'; return 1; }
int vu_widens(const VuField *a, const VuField *b) {
    if (vu_same_type(a, b)) return 1;
    char ak = 0, bk = 0; int aw = 0, bw = 0;
    int an = vu_num_type(a->type, &ak, &aw), bn = vu_num_type(b->type, &bk, &bw), isb = !strcmp(a->type, "bool");
    if (!strcmp(b->type, "text")) return isb || an || !strcmp(a->type, "char") || !strcmp(a->type, "nominal") || !strcmp(a->type, "ordinal") || !strcmp(a->type, "datetime") || !strcmp(a->type, "decimal") || !strcmp(a->type, "enum") || !strcmp(a->type, "fraction");
    if (an && bn) {
        if (ak == bk) return aw <= bw;
        if (ak == 'u' && bk == 'i') return aw < bw;
        if (bk == 'f') return ak != 'f' && (bw == 8 ? aw <= 4 : bw == 4 ? aw <= 2 : 0);
        return 0;
    }
    if (!strcmp(a->type, "decimal") && !strcmp(b->type, "decimal")) return 0;             /* more places leave less room in front of the point */
    if (!strcmp(a->type, "datetime") && !strcmp(b->type, "datetime")) return 0;           /* a finer unit reaches less far */
    return 0;
}
int vu_schema_diff(const VuSchema *a, const VuSchema *b, WJBuf *o) {
    int ok = 1;
    for (int side = 0; side < 2; side++) {
        const VuSchema *x = side ? a : b, *y = side ? b : a;
        vu_s(o, side ? "],\"removed\":[" : "{\"added\":[");
        int first = 1;
        for (uint32_t k = 0; k < x->n; k++) {
            if (vu_schema_find(y, x->f[k].name, x->f[k].name_len) >= 0) continue;
            if (!first) vu_s(o, ",");
            first = 0;
            wj_quote((const uint8_t *)x->f[k].name, x->f[k].name_len, 1, o);
            if (!side && !x->f[k].nullable) ok = 0;                 /* rows from before have no value for it */
        }
    }
    vu_s(o, "],\"changed\":[");
    int first = 1;
    for (uint32_t k = 0; k < a->n; k++) {
        const VuField *f = &a->f[k];
        int64_t j = vu_schema_find(b, f->name, f->name_len);
        if (j < 0) continue;
        const VuField *g = &b->f[j];
        int paths = (f->paths && g->paths && strcmp(f->paths, g->paths)) || (f->form && g->form && strcmp(f->form, g->form));      /* also: more names in an enum */
        if (vu_same_type(f, g) && f->nullable == g->nullable && !paths) continue;
        int safe = vu_widens(f, g) && (g->nullable || !f->nullable);
        ok &= safe;
        vu_s(o, first ? "{\"name\":" : ",{\"name\":");
        first = 0;
        wj_quote((const uint8_t *)f->name, f->name_len, 1, o);
        vu_s(o, ",\"from\":\""); vu_type_text(f, o); vu_s(o, f->nullable ? " or null\"" : "\"");
        vu_s(o, ",\"to\":\""); vu_type_text(g, o); vu_s(o, g->nullable ? " or null\"" : "\"");
        if (paths) vu_s(o, ",\"paths\":true");
        vu_s(o, safe ? ",\"safe\":true}" : ",\"safe\":false}");
    }
    vu_s(o, "]}");
    return ok;
}

/* ================================================================ cells and columns of a batch */

void vu_batch_free(VuBatch *b) { if (b) { w5b_keep_free(&b->keep); memset(b, 0, sizeof *b); } }

/* a column for writing, seen as values that were read; nothing is copied */
static void vu_val(const W5In *c, W5Val *v) {
    memset(v, 0, sizeof *v);
    v->rows = c->rows; v->valid = (uint8_t *)(uintptr_t)c->valid;
    v->data = (uint8_t *)(uintptr_t)c->values;
    switch (c->kind) {
    case W5I_NUMBERS: v->kind = W5V_NUMBERS; v->k = c->nk; v->w = c->nw; v->dtype = c->nk == 'b' ? 0x30 : 0; break;
    case W5I_DATETIME: v->kind = W5V_DATETIME; v->unit = c->unit; v->w = 8; break;
    case W5I_DECIMAL: v->kind = W5V_DECIMAL; v->places = c->places; v->w = 8; break;
    case W5I_CHAR: v->kind = W5V_CHAR; v->data = (uint8_t *)(uintptr_t)c->codes; v->w = 4; break;
    case W5I_LABELS: v->kind = W5V_LABELS; v->data = (uint8_t *)(uintptr_t)c->codes; v->w = 4; v->lbytes = c->lbytes; v->lends = c->lends; v->nlevels = c->nlevels; break;
    case W5I_ARRAY:
        v->kind = W5V_ARRAY; v->data = (uint8_t *)(uintptr_t)c->arr.data; v->k = c->arr.ek; v->w = c->arr.ew; v->ndim = c->arr.ndim; v->fixed = c->arr.shape != NULL;
        v->shapes = (uint32_t *)(uintptr_t)c->arr.shapes;
        for (uint32_t j = 0; c->arr.shape && j < v->ndim && j < 8; j++) v->shape[j] = c->arr.shape[j];
        break;
    case W5I_ENUM: v->kind = W5V_LABELS; v->dtype = W5T_ENUM; v->data = (uint8_t *)(uintptr_t)c->codes; v->w = 4; v->lbytes = c->lbytes; v->lends = c->lends; v->nlevels = c->nlevels; v->states = c->states; v->numbers = c->numbers; break;
    case W5I_CLIPS: break;                                           /* kind 0: w5v_json refuses it */
    case W5I_TREE: case W5I_GRAPH: case W5I_MACHINE: case W5I_CODE:
        if (!c->text) break;                                         /* those of a caller, not from a file */
        v->kind = W5V_BYTES; v->json = 1; v->bytes = (uint8_t *)(uintptr_t)c->text; v->ends = (uint64_t *)(uintptr_t)c->text_ends;
        v->dtype = c->kind == W5I_TREE ? W5T_TREE : c->kind == W5I_GRAPH ? W5T_GRAPH : c->kind == W5I_MACHINE ? W5T_MACHINE : W5T_CODE;
        break;
    default:
        v->kind = W5V_BYTES; v->bytes = (uint8_t *)(uintptr_t)c->bytes; v->ends = (uint64_t *)(uintptr_t)c->ends;
        v->dtype = c->kind == W5I_TABLE ? W5T_TABLE : W5T_TEXT;
        v->json = c->kind == W5I_TABLE || (c->kind == W5I_DOCS && !c->yaml);
        if (c->kind == W5I_FILES && c->arr.code == W5T_VCOL) v->dtype = W5T_VCOL;
        if (c->kind == W5I_FILES) v->formats = (uint8_t *)(uintptr_t)c->ends;      /* only says that these are files */
    }
}
int vu_cell_json(const W5In *c, uint64_t r, WJBuf *o) { W5Val v; if (r >= c->rows) return -1; const int own = form_cell(c, r, o); if (own <= 0) return own; vu_val(c, &v); return w5v_json(&v, r, 0, o); }
static inline int vu_null(const W5In *c, uint64_t r) {
    if (c->valid && !c->valid[r]) return 1;
    if (c->kind != W5I_DATETIME) return 0;
    int64_t t; memcpy(&t, (const uint8_t *)c->values + 8 * r, 8);
    return t == INT64_MIN;
}
static inline int vu_is_bytes(const W5In *c) { return c->kind == W5I_TEXT || c->kind == W5I_URL || c->kind == W5I_EMAIL || c->kind == W5I_PHONE || c->kind == W5I_DOCS || c->kind == W5I_TABLE || c->kind == W5I_FILES; }
/* a cell as text without quotes: *p points into the column or into t. -1: it has none */
static int vu_cell_text(const W5In *c, uint64_t r, WJBuf *t, const uint8_t **p, uint64_t *n) {
    if (vu_is_bytes(c)) { uint64_t a = r ? c->ends[r - 1] : 0; *p = c->bytes + a; *n = c->ends[r] - a; return 0; }
    if (c->kind == W5I_LABELS || c->kind == W5I_ENUM) { uint32_t k = c->codes[r]; if (k >= c->nlevels) return -1; uint64_t a = k ? c->lends[k - 1] : 0; *p = c->lbytes + a; *n = c->lends[k] - a; return 0; }
    t->n = 0;
    if (vu_cell_json(c, r, t)) return -1;
    if (t->n >= 2 && t->p[0] == '"' && c->kind == W5I_CHAR) {        /* one character, perhaps escaped */
        WJDoc d; wj_init(&d);
        int64_t x = wj_parse(&d, t->p, t->n);
        if (x >= 0) { uint64_t m = d.node[x].v.s.b; memcpy(t->p, d.text + d.node[x].v.s.a, (size_t)m); t->n = m; }
        wj_free(&d);
        if (x < 0) return -1;
        *p = t->p; *n = t->n;
        return 0;
    }
    int q = t->n >= 2 && t->p[0] == '"';
    *p = t->p + q; *n = t->n - 2 * (uint64_t)q;
    return 0;
}
static void vu_in_field(const W5In *c, VuField *f) {                  /* the name is the column's: only vu_field_done */
    memset(f, 0, sizeof *f);
    f->name = (char *)(uintptr_t)c->name; f->name_len = c->name_len;
    const char *t = c->kind == W5I_DATETIME ? "datetime" : c->kind == W5I_DECIMAL ? "decimal" : c->kind == W5I_LABELS ? (c->ordered ? "ordinal" : "nominal") : c->kind == W5I_CLIPS ? "av"
        : c->kind == W5I_ARRAY ? w5r_type_name((uint32_t)c->arr.code) : c->kind == W5I_DOCS && c->yaml ? "yaml" : w5r_type_name(w5e_in_dtype(c));
    snprintf(f->type, sizeof f->type, "%s", t);
    if (c->kind == W5I_DATETIME) f->unit = c->unit;
    if (c->kind == W5I_DECIMAL) f->places = c->places;
    if (form_is(f->type)) f->form = form_of(c);
}
static int64_t vu_find_in(const VuBatch *b, const char *name, uint64_t n) { for (uint32_t k = 0; k < b->n; k++) if (b->in[k].name_len == n && !memcmp(b->in[k].name, name, (size_t)n)) return k; return -1; }

/* ---- a column that is filled cell by cell */
typedef struct { conv_Buf data, ends, valid; uint64_t rows, nulls; } VuBuild;
/* text -> the bytes of a value of this type. -> their number, 0: the text itself is the value, -1: it does not fit */
/* the half float nearest to x, a tie goes to the even one; 0: too large */
static int vu_half(double x, uint16_t *o) {
    const uint16_t s = signbit(x) ? 0x8000 : 0; const double a = fabs(x); int e;
    if (isnan(x)) { *o = 0x7E00; return 1; }
    if (isinf(x)) { *o = s | 0x7C00; return 1; }
    if (a >= 65520) return 0;
    if (a < ldexp(1, -14)) { *o = s | (uint16_t)nearbyint(ldexp(a, 24)); return 1; }      /* below the normal ones; the first normal one follows on them */
    (void)frexp(a, &e);
    *o = (uint16_t)(s | (((uint32_t)(e + 14) << 10) + (uint32_t)nearbyint(ldexp(a, 11 - e)) - 1024)); return 1;
}
static int vu_cast(const VuField *f, const uint8_t *p, uint64_t n, uint8_t out[8]) {
    const char *t = f->type;
    char k; int w;
    if (!strcmp(t, "text")) return wj_utf8(p, n) ? 0 : -1;
    if (!strcmp(t, "json")) { WJDoc d; wj_init(&d); int ok = wj_parse(&d, p, n) >= 0; wj_free(&d); return ok ? 0 : -1; }
    if (!strcmp(t, "bool")) {
        int y = ieq(p, n, "true") || (n == 1 && *p == '1'), z = ieq(p, n, "false") || (n == 1 && *p == '0');
        if (!y && !z) return -1;
        out[0] = (uint8_t)y;
        return 1;
    }
    if (!strcmp(t, "datetime")) {
        int u = date_unit(p, n), ok = 0;
        if (u < 0 || u > f->unit) return -1;                         /* finer than the column can hold */
        int64_t x = w5_parse_datetime(p, n, f->unit, &ok);
        if (ok && x != INT64_MIN && f->unit > 6) {                   /* fine units reach a few centuries only: the way back must give the same second */
            int o2 = 0; int64_t s = w5_parse_datetime(p, n, 6, &o2), per = f->unit == 7 ? 1000 : f->unit == 8 ? 1000000 : 1000000000, q = x / per - (x % per < 0);
            if (!o2 || q != s) ok = 0;
        }
        if (!ok || x == INT64_MIN) return -1;
        memcpy(out, &x, 8);
        return 8;
    }
    if (!strcmp(t, "decimal")) {
        uint64_t i = 0, v = 0; int neg = 0, dot = 0, digits = 0, after = 0;
        if (n && (p[0] == '-' || p[0] == '+')) neg = p[i++] == '-';
        for (; i < n; i++) {
            if (p[i] == '.' && !dot) { dot = 1; continue; }
            if (p[i] < '0' || p[i] > '9') return -1;
            digits++;
            if (dot && after == f->places) { if (p[i] != '0') return -1; continue; }
            if (v > (uint64_t)INT64_MAX / 10) return -1;
            v = v * 10 + (uint64_t)(p[i] - '0');
            after += dot;
        }
        if (!digits) return -1;
        for (; after < f->places; after++) { if (v > (uint64_t)INT64_MAX / 10) return -1; v *= 10; }
        if (v > (uint64_t)INT64_MAX) return -1;
        int64_t x = neg ? -(int64_t)v : (int64_t)v;
        memcpy(out, &x, 8);
        return 8;
    }
    if (!strcmp(t, "char")) {
        if (!n || n > 4 || !wj_utf8(p, n)) return -1;
        uint32_t c = p[0]; uint64_t m = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (m != n) return -1;
        if (m > 1) { c &= 0xFFu >> (m + 1); for (uint64_t q = 1; q < m; q++) c = c << 6 | (p[q] & 63); }
        memcpy(out, &c, 4);
        return 4;
    }
    if (!vu_num_type(t, &k, &w)) return -1;
    if (ieq(p, n, "true") || ieq(p, n, "false")) { p = (const uint8_t *)((p[0] | 32) == 't' ? "1" : "0"); n = 1; }
    if (k == 'f') {
        double x;
        if (!as_float(p, n, &x)) return -1;
        if (w == 2) { uint16_t h; if (!vu_half(x, &h)) return -1; memcpy(out, &h, 2); return 2; }
        if (w == 8) { memcpy(out, &x, 8); return 8; }
        if (isfinite(x) && fabs(x) > FLT_MAX) return -1;
        float y = (float)x;
        memcpy(out, &y, 4);
        return 4;
    }
    int64_t x = 0; uint64_t u = 0; int big = 0;
    if (!as_int(p, n, &x)) {
        double d;
        if (k == 'u' && n && n < 21) {                               /* above the largest int64 */
            char c[24]; char *e; memcpy(c, p, (size_t)n); c[n] = 0; errno = 0;
            u = strtoull(c, &e, 10);
            big = c[0] >= '0' && c[0] <= '9' && !*e && !errno;
        }
        if (!big) { if (!as_float(p, n, &d) || !(fabs(d) <= 9007199254740992.0) || d != floor(d)) return -1; x = (int64_t)d; }      /* 5.0 is a whole number too */
    }
    if (k == 'u') {
        if (!big) { if (x < 0) return -1; u = (uint64_t)x; }
        if (w < 8 && u >> (8 * w)) return -1;
        memcpy(out, &u, (size_t)w);                                  /* little-endian, as all of the library */
        return w;
    }
    if (w < 8 && (x < -((int64_t)1 << (8 * w - 1)) || x >= (int64_t)1 << (8 * w - 1))) return -1;
    memcpy(out, &x, (size_t)w);
    return w;
}
static int vu_width(const VuField *f) {                               /* 0: text and documents, -1: a type that cannot be made from text */
    char k; int w;
    if (!strcmp(f->type, "text") || !strcmp(f->type, "json")) return 0;
    if (!strcmp(f->type, "bool")) return 1;
    if (!strcmp(f->type, "char")) return 4;
    if (!strcmp(f->type, "datetime") || !strcmp(f->type, "decimal")) return 8;
    return vu_num_type(f->type, &k, &w) ? w : -1;
}
static void vu_build_null(VuBuild *b, const VuField *f) {
    int w = vu_width(f);
    static const uint8_t z[8] = {0};
    int64_t none = INT64_MIN;
    if (w > 0) conv_put(&b->data, !strcmp(f->type, "datetime") ? (const void *)&none : z, (uint64_t)w);
    else conv_put(&b->ends, &b->data.n, 8);
    putc_(&b->valid, 0);
    b->rows++; b->nulls++;
}
static int vu_build_put(VuBuild *b, const VuField *f, const uint8_t *p, uint64_t n) {      /* -1: does not fit, nothing was added */
    uint8_t v[8];
    int w = vu_cast(f, p, n, v);
    if (w < 0) return -1;
    if (w) conv_put(&b->data, v, (uint64_t)w); else { conv_put(&b->data, p, n); conv_put(&b->ends, &b->data.n, 8); }
    putc_(&b->valid, 1);
    b->rows++;
    return 0;
}
static void vu_build_free(VuBuild *b) { free(b->data.p); free(b->ends.p); free(b->valid.p); memset(b, 0, sizeof *b); }
static void vu_build_done(VuBuild *b, const VuField *f, W5In *o, W5Keep *k) {
    memset(o, 0, sizeof *o);
    o->name = (const uint8_t *)kdup(k, f->name, f->name_len); o->name_len = f->name_len; o->rows = b->rows;
    const void *data = edit_kept(k, b->data.p ? b->data.p : (uint8_t *)edit_xcalloc(8));
    const uint8_t *valid = b->valid.p ? (const uint8_t *)edit_kept(k, b->valid.p) : NULL;
    o->valid = b->nulls ? valid : NULL;
    char nk; int w;
    if (!vu_width(f)) { o->kind = !strcmp(f->type, "json") ? W5I_DOCS : W5I_TEXT; o->bytes = (const uint8_t *)data; o->ends = (const uint64_t *)edit_kept(k, b->ends.p ? b->ends.p : (uint8_t *)edit_xcalloc(8)); }
    else if (!strcmp(f->type, "datetime")) { o->kind = W5I_DATETIME; o->unit = f->unit; o->values = data; o->valid = NULL; }
    else if (!strcmp(f->type, "decimal")) { o->kind = W5I_DECIMAL; o->places = f->places; o->values = data; }
    else if (!strcmp(f->type, "char")) { o->kind = W5I_CHAR; o->codes = (const uint32_t *)data; }
    else {
        o->kind = W5I_NUMBERS; o->values = data; o->nk = 'b'; o->nw = 1;
        if (vu_num_type(f->type, &nk, &w)) { o->nk = nk; o->nw = w; }
    }
    memset(b, 0, sizeof *b);
}
/* only these rows of a batch */
static int vu_pick(VuBatch *b, const uint64_t *rows, uint64_t n, char *err, size_t errlen) {
    for (uint32_t k = 0; k < b->n; k++) { W5In t; if (in_pick(&b->in[k], rows, n, &t, &b->keep, err, errlen)) return vu_classify(0, err); b->in[k] = t; }
    b->rows = n;
    return VU_OK;
}
/* why[r]: the field that refused row r, UINT32_MAX: none */
static int vu_coerce_in(VuBatch *b, const VuSchema *to, int extra, uint32_t *why, uint64_t *nbad, char *err, size_t errlen) {
    W5In *out = (W5In *)edit_kept(&b->keep, edit_xcalloc(((size_t)to->n + 1) * sizeof *out));
    for (uint32_t k = 0; extra && k < b->n; k++)
        if (vu_schema_find(to, (const char *)b->in[k].name, b->in[k].name_len) < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "column '%.*s' is not in the schema", (int)b->in[k].name_len, b->in[k].name);
    *nbad = 0;
    for (uint64_t r = 0; r < b->rows; r++) why[r] = UINT32_MAX;
    for (uint32_t k = 0; k < to->n; k++) {
        const VuField *f = &to->f[k];
        int64_t j = vu_find_in(b, f->name, f->name_len);
        const W5In *c = j < 0 ? NULL : &b->in[j];
        VuField have;
        if (c) vu_in_field(c, &have);
        const int same = c && vu_same_type(&have, f);
        if (c) vu_field_done(&have);
        if (same) {
            out[k] = *c;
            for (uint64_t r = 0; !f->nullable && r < b->rows; r++) if (vu_null(c, r) && why[r] == UINT32_MAX) { why[r] = k; ++*nbad; }
            continue;
        }
        if (!c && !f->nullable) return vu_fail(err, errlen, VU_E_SCHEMA, "column '%s' is missing", f->name);
        const int nest = !strcmp(f->type, "tree") ? W5I_TREE : !strcmp(f->type, "graph") ? W5I_GRAPH : !strcmp(f->type, "machine") ? W5I_MACHINE : 0;
        if (nest && c && (!strcmp(have.type, "text") || !strcmp(have.type, "json"))) {      /* text or json: from the JSON in which they are shown */
            VuBuild q = {0};
            WJBuf t = {0};
            VuField text = {.type = "text", .nullable = 1};
            W5In in;
            char e[400] = "";
            for (uint64_t r = 0; r < b->rows; r++) { const uint8_t *p; uint64_t n; if (vu_null(c, r) || vu_cell_text(c, r, &t, &p, &n) || vu_build_put(&q, &text, p, n)) vu_build_null(&q, &text); }
            free(t.p);
            vu_build_done(&q, &text, &in, &b->keep);
            in.name = (const uint8_t *)edit_kept(&b->keep, vu_dup(f->name, f->name_len)); in.name_len = f->name_len;
            if (w5_nested_json(&in, nest, NULL, 0, &out[k], &b->keep, e, sizeof e)) return vu_fail(err, errlen, VU_E_DATA, "%s", e);
            for (uint64_t r = 0; !f->nullable && r < b->rows; r++) if (vu_null(c, r) && why[r] == UINT32_MAX) { why[r] = k; ++*nbad; }
            continue;
        }
        if (form_is(f->type)) {
            char e[400] = "";
            W5In none = {.kind = W5I_NUMBERS, .nk = 'u', .nw = 1, .rows = b->rows};
            uint8_t *no = (uint8_t *)edit_xcalloc((size_t)b->rows + 1);
            if (!c) none.values = none.valid = (const uint8_t *)edit_kept(&b->keep, edit_xcalloc((size_t)b->rows + 1));
            const int bad = form_from(c ? c : &none, f, no, &out[k], &b->keep, e, sizeof e);
            for (uint64_t r = 0; !bad && r < b->rows; r++) if ((no[r] || (!f->nullable && vu_null(&out[k], r))) && why[r] == UINT32_MAX) { why[r] = k; ++*nbad; }
            free(no);
            if (bad) return vu_fail(err, errlen, VU_E_DATA, "%s", e);
            continue;
        }
        if (vu_width(f) < 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%s': %s cannot be made from %s", f->name, f->type, c ? have.type : "nothing");
        if (c && (c->kind == W5I_CLIPS || c->kind == W5I_FILES || c->kind == W5I_ARRAY)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%s': %s cannot be made from %s", f->name, f->type, have.type);
        VuBuild q = {0};
        WJBuf t = {0};
        for (uint64_t r = 0; r < b->rows; r++) {
            const uint8_t *p; uint64_t n;
            int null = !c || vu_null(c, r), ok = null ? f->nullable : !vu_cell_text(c, r, &t, &p, &n) && !vu_build_put(&q, f, p, n);
            if (null || !ok) vu_build_null(&q, f);
            if (!ok && why[r] == UINT32_MAX) { why[r] = k; ++*nbad; }
        }
        free(t.p);
        vu_build_done(&q, f, &out[k], &b->keep);
    }
    b->in = out; b->n = to->n;
    return VU_OK;
}
static uint64_t *vu_rows_where(const uint32_t *why, uint64_t rows, int bad, uint64_t *n) {
    uint64_t *x = (uint64_t *)edit_xmalloc(rows * 8 + 8), m = 0;
    for (uint64_t r = 0; r < rows; r++) if ((why[r] != UINT32_MAX) == bad) x[m++] = r;
    *n = m;
    return x;
}
int vu_coerce(VuBatch *b, const VuSchema *to, int extra, int on_bad, uint64_t **bad, uint64_t *nbad, char *err, size_t errlen) {
    VU_ERR;
    uint64_t m = 0, n;
    if (bad) *bad = NULL;
    if (nbad) *nbad = 0;
    if (!b || !to) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    uint32_t *why = (uint32_t *)edit_xmalloc(b->rows * 4 + 4);
    int rc = vu_coerce_in(b, to, extra, why, &m, err, errlen);
    if (!rc && m) {
        uint64_t *x = vu_rows_where(why, b->rows, 1, &n);
        if (on_bad == VU_BAD_FAIL) rc = vu_fail(err, errlen, VU_E_DATA, "row %llu: the value of column '%s' does not fit", VU_U(b->first + x[0]), to->f[why[x[0]]].name);
        else {
            uint64_t *good = vu_rows_where(why, b->rows, 0, &n);
            rc = vu_pick(b, good, n, err, errlen);
            free(good);
            if (nbad) *nbad = m;
            if (bad && !rc) { *bad = x; x = NULL; }
        }
        free(x);
    }
    free(why);
    return rc;
}

/* ---- comparing cells: -1, 0, 1, or 2: nothing to compare (null, NaN, no order) */
static int vu_num(const W5In *c, uint64_t r, int64_t *i, uint64_t *u, double *f) {        /* -> 'i', 'u', 'f' or 0 */
    if (c->kind == W5I_DATETIME || c->kind == W5I_DECIMAL) { memcpy(i, (const uint8_t *)c->values + 8 * r, 8); return 'i'; }
    if (c->kind == W5I_CHAR) { *u = c->codes[r]; return 'u'; }
    if (c->kind != W5I_NUMBERS) return 0;
    const uint8_t *p = (const uint8_t *)c->values + (uint64_t)c->nw * r;
    if (c->nk == 'f') { if (c->nw == 4) { float x; memcpy(&x, p, 4); *f = x; } else if (c->nw == 8) memcpy(f, p, 8); else return 0; return 'f'; }
    *u = 0; memcpy(u, p, (size_t)c->nw);
    if (c->nk != 'i') return 'u';
    int s = 64 - 8 * c->nw;
    *i = (int64_t)(*u << s) >> s;
    return 'i';
}
static int vu_cmp(const W5In *a, uint64_t ra, const W5In *b, uint64_t rb) {               /* two columns of one type */
    if (vu_null(a, ra) || vu_null(b, rb)) return 2;
    if (a->kind == W5I_TEXT) {
        uint64_t x = ra ? a->ends[ra - 1] : 0, y = rb ? b->ends[rb - 1] : 0, n = a->ends[ra] - x, m = b->ends[rb] - y;
        int c = memcmp(a->bytes + x, b->bytes + y, (size_t)(n < m ? n : m));
        return c ? (c < 0 ? -1 : 1) : (n > m) - (n < m);
    }
    int64_t i = 0, j = 0; uint64_t u = 0, v = 0; double f = 0, g = 0;
    int k = vu_num(a, ra, &i, &u, &f);
    if (!k || vu_num(b, rb, &j, &v, &g) != k || (k == 'f' && (isnan(f) || isnan(g)))) return 2;
    return k == 'i' ? (i > j) - (i < j) : k == 'u' ? (u > v) - (u < v) : (f > g) - (f < g);
}

/* ================================================================ 5a. the writers' lock, ETags */

int vu_lock(const char *path, uint32_t wait_ms, W5Lock *l, char *err, size_t errlen) {
    VU_ERR;
    l->mutex = l->fd = -1;
    if (vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    void *want = cln_want(path);
    int rc = lock_writers(path, wait_ms, &l->mutex);
    cln_want_end(want);
    if (rc) {
        l->mutex = -1;
        if (rc == LK_SYS) return VU_SYS(path);
        return rc == LK_BUSY ? vu_fail(err, errlen, VU_E_BUSY, "%s: another writer is changing this file", path) : vu_fail(err, errlen, VU_E_OTHER, "%s: waiting for a lock was cancelled", path);
    }
    if (!vr_is(path) && mark_mend(path, err, errlen)) { vu_unlock(l); return vu_classify(0, err); }      /* readers are not kept out: a file of this name is replaced, not written over */
    return VU_OK;
}
void vu_unlock(W5Lock *l) {                                          /* unlocked by name: a child that was forked meanwhile has the descriptor too */
    if (l->fd >= 0) { VCOL_FUNLOCK(l->fd); v9_close_fd(l->fd); }
    if (l->mutex >= 0) lock_drop(l->mutex);
    l->fd = l->mutex = -1;
}
int vu_etag(const char *path, int strong, char out[80], char *err, size_t errlen) {
    VU_ERR;
    if (strong) {
        out[0] = 's'; out[1] = '-';
        return vu_digest(path, out + 2, NULL, err, errlen);
    }
    V9Stat st;
    if (path_stat(path, &st)) return VU_SYS(path);
    snprintf(out, 80, "w-%llx-%llx-%llx", VU_U(st.st_ino), VU_U(st.st_size), VU_U(vu_mtime_ns(&st)));
    return VU_OK;
}

/* ================================================================ 3a. atomic files */

int vu_stage_open(const char *path, VuStage *s, char *err, size_t errlen) {
    VU_ERR;
    memset(s, 0, sizeof *s);
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "empty path");
    if (vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    { char *f = vvr_hook_file(path); if (f) { free(f); return vu_fail(err, errlen, VU_E_PERM, "%s: this is the name of a version, no new file is called so. vvr_work (vcol ver FILE path BRANCH) gives the file to change", path); } }
    if (vcol_name_free(path, err, errlen)) return VU_E_ARG;
    if (!(s->tmp = tmp_name(path, "stage"))) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    s->path = vu_dup(path, strlen(path));
    return VU_OK;
}
void vu_stage_abort(VuStage *s) {
    if (s->tmp) { v9_unlink(s->tmp); tmp_beside(s->tmp); }
    free(s->tmp); free(s->path);
    memset(s, 0, sizeof *s);
}
static int vu_sync(const char *path, char *err, size_t errlen) {
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    int rc = v9_fsync(fd) ? VU_SYS(path) : VU_OK;
    v9_close_fd(fd);
    return rc;
}
/* held: the caller has the writers' lock of the path */
static int vu_commit(VuStage *s, int mode, const char *if_match, int held, char *err, size_t errlen) {
    int rc = !s->tmp ? vu_fail(err, errlen, VU_E_ARG, "no stage is open") : mode != VU_CREATE && mode != VU_REPLACE ? vu_fail(err, errlen, VU_E_ARG, "a stage is committed with VU_CREATE or VU_REPLACE")
           : vu_sync(s->tmp, err, errlen);
    int done = 0;
    if (!rc && mode == VU_CREATE) {
        if (!v9_link(s->tmp, s->path)) done = 1;
        else if (errno == EEXIST) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", s->path);
    }
    if (!rc && !done) {                                              /* also for file systems without hard links */
        W5Lock l;
        V9Stat st;
        if (!held) rc = vu_lock(s->path, 10000, &l, err, errlen);
        int locked = !held && !rc;
        if (!rc && mode == VU_CREATE && !v9_stat(s->path, &st)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", s->path);
        if (!rc && mode == VU_REPLACE && if_match) {
            char now[80];
            rc = vu_etag(s->path, if_match[0] == 's', now, err, errlen);
            if (rc == VU_E_NOTFOUND || (!rc && strcmp(now, if_match))) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it", s->path);
        }
        if (!rc && mode == VU_REPLACE && may_go(s->path, VCOL_MAY_WRITE | VCOL_MAY_DELETE, err, errlen)) rc = VU_E_PERM;
        if (!rc && v9_rename_replace(s->tmp, s->path)) rc = VU_SYS(s->path);
        if (!rc) { char no[300]; vck_done(s->path, no, sizeof no); }      /* it spoke of the file before */
        if (locked) vu_unlock(&l);
    }
    if (!rc) { char *d = vu_dir_of(s->path); v9_fsync_dir(d); free(d); }
    vu_stage_abort(s);
    return rc;
}
int vu_stage_commit(VuStage *s, int mode, const char *if_match, char *err, size_t errlen) { VU_ERR; return vu_commit(s, mode, if_match, 0, err, errlen); }

static int vu_put_file(const char *path, const void *p, uint64_t n, int mode, int held, char *err, size_t errlen) {
    VuStage s;
    int rc = vu_stage_open(path, &s, err, errlen);
    if (rc) return rc;
    int fd = v9_open(s.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (fd < 0) rc = VU_SYS(s.tmp);
    else {
        if (wall(fd, p, n, 0)) rc = VU_SYS(s.tmp);
        if (v9_close_fd(fd) && !rc) rc = VU_SYS(s.tmp);
    }
    if (rc) { vu_stage_abort(&s); return rc; }
    return vu_commit(&s, mode, NULL, held, err, errlen);
}
static int vu_get_file(const char *path, uint64_t most, uint8_t **out, uint64_t *n, char *err, size_t errlen) {      /* a zero byte follows */
    *out = NULL; *n = 0;
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    V9Stat st;
    int rc = v9_fstat(fd, &st) ? VU_SYS(path) : VU_OK;
    if (!rc && (uint64_t)st.st_size > most) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu bytes are over the limit", path, VU_U(st.st_size));
    uint8_t *p = NULL;
    uint64_t have = 0, want = rc ? 0 : (uint64_t)st.st_size;
    if (!rc && !(p = (uint8_t *)malloc((size_t)want + 1))) rc = vu_fail(err, errlen, VU_E_FULL, "out of memory");
    while (!rc && have < want) {
        int64_t k = v9_pread(fd, p + have, (size_t)(want - have > 1u << 30 ? 1u << 30 : want - have), have);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) rc = VU_SYS(path);
        else if (!k) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was cut off while it was read", path);
        else have += (uint64_t)k;
    }
    v9_close_fd(fd);
    if (rc) { free(p); return rc; }
    p[want] = 0;
    *out = p; *n = want;
    return VU_OK;
}

/* the bytes of src into a new file; shared: keep appenders out meanwhile */
static int vu_copy_bytes(const char *src, const char *dst, int shared, char *err, size_t errlen) {
    int in = v9_open(src, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (in < 0) return VU_SYS(src);
    PlainEnd e = {0};                                                /* the last finished state: a writer may be at work behind it */
    if (shared) plain_end(in, src, &e);
    V9Stat st;
    int rc = v9_fstat(in, &st) ? VU_SYS(src) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: not a file", src) : VU_OK;
    int out = rc ? -1 : v9_open(dst, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
    if (!rc && out < 0) rc = VU_SYS(dst);
    uint8_t *b = (uint8_t *)edit_xmalloc(1u << 20);
    uint64_t at = 0, size = rc ? 0 : e.live ? e.end : (uint64_t)st.st_size;
    V9Part tell; v9_part_begin(&tell, "copying", size);
    while (!rc && at < size) {
        int64_t k = v9_pread(in, b, size - at < 1u << 20 ? (size_t)(size - at) : 1u << 20, at);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) rc = VU_SYS(src);
        else if (!k && shared && at >= e.end) break;                 /* its error correction went away for a change */
        else if (!k) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: it was cut off while it was read", src);
        else if (wall(out, b, (uint64_t)k, at)) rc = VU_SYS(dst);
        else { at += (uint64_t)k; v9_part_add(&tell, (uint64_t)k); }
    }
    v9_part_end(&tell); free(b);
    if (!rc && shared && !e.live && e.end < size && mark_no(src) != e.seq && v9_ftruncate(out, e.end)) rc = VU_SYS(dst);      /* a change began: what lies behind the state may be of two */
    if (out >= 0 && v9_close_fd(out) && !rc) rc = VU_SYS(dst);
    v9_close_fd(in);
    return rc;
}
static int vu_copy_to(const char *src, const char *dst, int mode, int held, int own, char *err, size_t errlen) {      /* own: with a uid of its own */
    if (mode != VU_CREATE && mode != VU_REPLACE) return vu_fail(err, errlen, VU_E_ARG, "the mode is VU_CREATE or VU_REPLACE");
    VuStage s;
    if (!held && may_go(src, VCOL_MAY_READ, err, errlen)) return VU_E_PERM;
    int rc = vu_stage_open(dst, &s, err, errlen);
    if (!rc) rc = !held && vr_is(src) ? vr_copy(src, s.tmp, err, errlen) : vu_copy_bytes(src, s.tmp, !held, err, errlen);      /* a database file: with what is in its WAL */
    if (!rc && !held) rc = cln_stage(s.tmp, err, errlen);             /* deleted and replaced values do not leave with a copy */
    if (!rc && own) rc = id_other(src, s.tmp, err, errlen);
    if (rc) { vu_stage_abort(&s); return rc; }
    return vu_commit(&s, mode, NULL, held, err, errlen);
}
static int vu_copy_as(const char *src, const char *dst, int mode, int held, char *err, size_t errlen) { return vu_copy_to(src, dst, mode, held, 0, err, errlen); }
static char *dv_path(const char *file);                               /* utils/dataset/file.c: summaries and pages, which go along with the data */
static int dv_copy(const char *from, const char *to, int what, char *err, size_t errlen);
static int dv_along(const char *from, const char *to, char *err, size_t errlen);
static int qv_copy(const char *from, const char *to, int what, char *err, size_t errlen);
static void asv_along(const char *from, const char *to, int gone);    /* utils/autosave: when it is saved */
int vu_copy(const char *src, const char *dst, int mode, char *err, size_t errlen) {
    VU_ERR; int rc = dv_copy(src, dst, 0, err, errlen); if (!rc) rc = qv_copy(src, dst, 0, err, errlen);
    if (!rc && vr_is(src) > 0 && vfs_beside(src)) return mode == VU_CREATE ? vdb_backup(src, dst, err, errlen) : vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file system with data files beside it is copied under a new name only", src);
    if (!rc && !(rc = vu_copy_to(src, dst, mode, 0, 1, err, errlen)) && !(rc = qv_copy(src, dst, 1, err, errlen)) && !(rc = dv_copy(src, dst, 1, err, errlen))) asv_along(src, dst, 0);
    return rc;
}
static int vu_along(const char *p, const char *q, char *err, size_t errlen) {      /* p, when it is there, is called q from now on */
    return v9_rename_replace(p, q) && errno != ENOENT && (errno != EXDEV || vu_copy_as(p, q, VU_REPLACE, 1, err, errlen) || v9_unlink(p)) ? VU_SYS(p) : VU_OK;
}
int vu_move(const char *src, const char *dst, int mode, char *err, size_t errlen) {
    VU_ERR;
    V9Stat a, b;
    if (mode != VU_CREATE && mode != VU_REPLACE) return vu_fail(err, errlen, VU_E_ARG, "the mode is VU_CREATE or VU_REPLACE");
    if (v9_stat(src, &a)) return VU_SYS(src);
    if (!V9_ISREG(a.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", src);
    int there = !v9_stat(dst, &b);
    if (!strcmp(src, dst) || (there && a.st_ino && a.st_ino == b.st_ino && a.st_dev == b.st_dev)) return vu_fail(err, errlen, VU_E_ARG, "%s and %s are one file", src, dst);
    if (there && mode == VU_CREATE && vcol_name_free(dst, err, errlen)) return VU_E_ARG;
    if (there && mode == VU_CREATE) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", dst);
    { char no[300]; cln_before(src, no, sizeof no); }                 /* old values go now when they can. It stays in the same hands: no reason to refuse */
    int swap = strcmp(src, dst) > 0;                                 /* always the same order: two moves in opposite directions do not wait for each other */
    W5Lock one, two;
    int rc = vu_lock(swap ? dst : src, 10000, &one, err, errlen);
    if (rc) return rc;
    W5Lock three = {-1, -1}; char *pages = dv_path(src);              /* nobody changes its pages while they get another name */
    if (!(rc = dv_copy(src, dst, 0, err, errlen)) && lock_name(pages, &three, err, errlen)) rc = vu_classify(0, err);
    if (!rc && !(rc = vu_lock(swap ? src : dst, 10000, &two, err, errlen))) {
        int gone = 0, wal = 0, base = vr_is(src) > 0;
        if (base) { wal = vr_waits(src, err, errlen); if (wal < 0) rc = wal; }
        if (!rc && there && may_go(dst, VCOL_MAY_WRITE | VCOL_MAY_DELETE, err, errlen)) rc = VU_E_PERM;
        if (rc) { }
        else if (wal) {                                              /* the last commits are in its WAL: they go into the new file */
            VuStage s;
            if (!(rc = vu_stage_open(dst, &s, err, errlen))) { if ((rc = vr_copy(src, s.tmp, err, errlen))) vu_stage_abort(&s); else rc = vu_commit(&s, mode, NULL, 1, err, errlen); }
        } else if (mode == VU_REPLACE) { if (!v9_rename_replace(src, dst)) gone = 1; else if (errno != EXDEV) rc = VU_SYS(dst); }
        else if (v9_link(src, dst)) rc = errno == EEXIST ? vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", dst) : 1;      /* 1: no hard links here, copied below */
        if (!rc && mode == VU_REPLACE && !gone && !wal) rc = 1;
        if (rc == 1) rc = vu_copy_as(src, dst, mode, 1, err, errlen);
        if (!rc && !gone && v9_unlink(src) && errno != ENOENT) rc = VU_SYS(src);
        if (!rc && (base || there)) {                                /* its notes go along; a WAL belongs to nobody now */
            char *x = vu_join(src, ".wal"), *y = vu_join(dst, ".wal");
            if (base) v9_unlink(x);
            v9_unlink(y);
            free(x); free(y);
            for (int k = 0; base && k < 2 && !rc; k++) {
                char *p = k ? qv_path(src) : vu_join(src, ".db"), *q = k ? qv_path(dst) : vu_join(dst, ".db");
                rc = vu_along(p, q, err, errlen);
                free(p); free(q);
            }
        }
        if (!rc) { char *q = dv_path(dst); rc = vu_along(pages, q, err, errlen); free(q); if (!rc) rc = dv_along(src, dst, err, errlen); }
        if (!rc) asv_along(src, dst, 1);
        if (!rc) { char *d = vu_dir_of(dst), *e = vu_dir_of(src); v9_fsync_dir(d); v9_fsync_dir(e); free(d); free(e); }
        vu_unlock(&two);
    }
    w5box_unlock(&three); free(pages);
    vu_unlock(&one);
    return rc;
}
int vu_touch(const char *path, char *err, size_t errlen) {
    VU_ERR;
#ifdef _WIN32
    return _utime(path, NULL) ? VU_SYS(path) : VU_OK;
#else
    return utime(path, NULL) ? VU_SYS(path) : VU_OK;
#endif
}
int vu_exists(const char *path) {                                     /* of a table inside a database file: 1 when it has rows */
    V9Stat st;
    if (!path_stat(path, &st)) return V9_ISREG(st.st_mode) ? 1 : 0;
    return errno == ENOENT || errno == ENOTDIR ? 0 : vu_classify(errno, NULL);
}
static void vhs_gone(const char *path);                               /* utils/history/history.c */
int vu_remove(const char *path, int missing_ok, char *err, size_t errlen) {
    VU_ERR;
    V9Stat st;
    if (v9_stat(path, &st)) return missing_ok && errno == ENOENT ? VU_OK : VU_SYS(path);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", path);
    W5Lock l;
    int rc = vu_lock(path, 10000, &l, err, errlen);
    if (rc) return rc;
    if (v9_unlink(path) && !(missing_ok && errno == ENOENT)) rc = VU_SYS(path);
    else { char no[300]; vck_done(path, no, sizeof no); }
    vu_unlock(&l);
    if (!rc) vhs_gone(path);
    if (!rc) { char *d = vu_dir_of(path); v9_fsync_dir(d); free(d); }
    return rc;
}
int vu_mkdirs(const char *dir, char *err, size_t errlen) {
    VU_ERR;
    char *d = vu_dup(dir, strlen(dir));
    int rc = VU_OK;
    for (size_t k = 1; !rc && d[0]; k++) {
        int end = !d[k];
        if (!end && d[k] != '/') continue;
        d[k] = 0;
        if (v9_mkdir(d) && errno != EEXIST) {
            V9Stat st;
            int e = errno;
            if (v9_stat(d, &st) || !V9_ISDIR(st.st_mode)) rc = vu_sys(err, errlen, e, d);      /* "C:" and the like cannot be made, but are there */
        }
        if (end) break;
        d[k] = '/';
    }
    V9Stat st;
    if (!rc && d[0] && (v9_stat(d, &st) || !V9_ISDIR(st.st_mode))) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: a file is in the way", d);
    free(d);
    return rc;
}

/* ================================================================ 2. reading */

struct VuReader { W5Many *s; W5Scan *sc; VuReadOpt o; uint32_t *cols, nc; W5Val *v; VuMetrics m; VuWriter *rej; int done, code; };

static int64_t vu_col(const W5Many *s, const char *name, uint64_t n) {
    for (uint32_t c = 0; c < w5set_ncols(s); c++) { uint32_t l; const uint8_t *q = w5set_col_name(s, c, &l); if (l == n && !memcmp(q, name, (size_t)n)) return c; }
    return -1;
}
/* the numbers of the named columns; none: all */
static int vu_cols(const W5Many *s, const char *const *names, uint32_t n, uint32_t **out, uint32_t *nc, char *err, size_t errlen) {
    *nc = n ? n : w5set_ncols(s);
    *out = (uint32_t *)edit_xcalloc(((size_t)*nc + 1) * 4);
    for (uint32_t k = 0; k < *nc; k++) {
        int64_t c = n ? vu_col(s, names[k], strlen(names[k])) : k;
        if (c < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "no such column: %s", names[k]);
        (*out)[k] = (uint32_t)c;
    }
    return VU_OK;
}
/* values that were read -> a batch; frees them */
static int vu_batch_of(W5Many *s, const uint32_t *cols, uint32_t nc, W5Val *v, const uint64_t *ids, uint64_t rows, VuBatch *b, char *err, size_t errlen) {
    memset(b, 0, sizeof *b);
    b->in = (W5In *)edit_kept(&b->keep, edit_xcalloc(((size_t)nc + 1) * sizeof *b->in));
    b->n = nc; b->rows = rows; b->first = rows ? ids[0] : 0;
    int bad = 0;
    for (uint32_t k = 0; k < nc; k++) {
        uint32_t lc; W5R *r = w5set_home(s, cols[k], &lc);
        if (!bad) bad = val_in(r, lc, &v[k], &b->in[k], &b->keep, err, errlen) || yaml_in(s, cols[k], ids, rows, &b->in[k], &b->keep, err, errlen);
        w5v_free(&v[k]);
    }
    if (bad) { vu_batch_free(b); return vu_classify(0, err); }
    return VU_OK;
}
static int vu_take(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *ids, uint64_t n, VuBatch *b, char *err, size_t errlen) {
    W5Val *v = (W5Val *)edit_xcalloc(((size_t)nc + 1) * sizeof *v);
    int rc = w5set_take(s, cols, nc, ids, n, v, err, errlen) ? vu_classify(0, err) : vu_batch_of(s, cols, nc, v, ids, n, b, err, errlen);
    free(v);
    return rc;
}
int vu_open(const char *path, const VuReadOpt *o, VuReader **out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    double t0 = mono_now();
    VuReader *r = (VuReader *)edit_xcalloc(sizeof *r);
    if (o) r->o = *o;
    const VuLimits *lim = &r->o.limits;
    V9Stat st;
    int rc = VU_OK;
    W5Pred *p = NULL;
    if (r->o.schema && r->o.ncols) rc = vu_fail(err, errlen, VU_E_ARG, "give a schema or columns, not both");
    if (!rc && r->o.bad_rows == VU_BAD_KEEP && !r->o.reject_path) rc = vu_fail(err, errlen, VU_E_ARG, "VU_BAD_KEEP needs reject_path");
    if (!rc && r->o.bad_rows == VU_BAD_KEEP && vu_exists(r->o.reject_path)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", r->o.reject_path);
    if (!rc && !vt_is(path) && path_stat(path, &st)) rc = VU_SYS(path);     /* of a table the reader says what is wrong */
    if (!rc && !vt_is(path) && lim->max_file_bytes && (uint64_t)st.st_size > lim->max_file_bytes) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu bytes are over the limit", path, VU_U(st.st_size));
    if (!rc && (r->o.safe || r->o.secret) && r->o.version) rc = vu_fail(err, errlen, VU_E_ARG, "older versions are not read from files of others, or from encrypted ones");
    if (!rc && !(r->s = r->o.safe ? w5set_open_safe(path, r->o.safe, NULL, err, errlen) : r->o.secret ? w5set_open_sealed(path, r->o.secret, 2, err, errlen) : w5set_open_at(path, 2, r->o.version, err, errlen))) rc = vu_classify(0, err);
    if (!rc && lim->max_rows && w5set_rows(r->s) > lim->max_rows) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu rows are over the limit", path, VU_U(w5set_rows(r->s)));
    if (!rc && lim->max_columns && w5set_ncols(r->s) > lim->max_columns) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: %u columns are over the limit", path, w5set_ncols(r->s));
    if (!rc && r->o.schema) {                                        /* only what the schema names is read */
        const VuSchema *q = r->o.schema;
        r->cols = (uint32_t *)edit_xcalloc(((size_t)q->n + 1) * 4);
        for (uint32_t c = 0; !rc && r->o.extra && c < w5set_ncols(r->s); c++) {
            uint32_t l; const uint8_t *nm = w5set_col_name(r->s, c, &l);
            if (vu_schema_find(q, (const char *)nm, l) < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%.*s' is not in the schema", (int)l, nm);
        }
        for (uint32_t k = 0; !rc && k < q->n; k++) {
            int64_t c = vu_col(r->s, q->f[k].name, q->f[k].name_len);
            if (c >= 0) r->cols[r->nc++] = (uint32_t)c;
            else if (!q->f[k].nullable) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%s' is missing", q->f[k].name);
        }
        if (!rc && !r->nc) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: it has no column of the schema", path);
    } else if (!rc) rc = vu_cols(r->s, r->o.cols, r->o.ncols, &r->cols, &r->nc, err, errlen);
    if (!rc && r->o.ntests) {
        p = (W5Pred *)edit_xcalloc(r->o.ntests * sizeof *p);
        for (uint32_t k = 0; !rc && k < r->o.ntests; k++) {
            const VuTest *t = &r->o.tests[k];
            int64_t c = t->col ? vu_col(r->s, t->col, strlen(t->col)) : -1;
            int none = t->op == W5_OP_IS_NULL || t->op == W5_OP_IS_NOT_NULL;
            if (c < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "no such column: %s", t->col ? t->col : "(null)");
            else if (t->op < 0 || t->op > W5_OP_PREFIX || (!none && !t->val) || (t->op == W5_OP_BETWEEN && !t->val2)) rc = vu_fail(err, errlen, VU_E_ARG, "test %u: unknown operator or no value", k);
            else {
                p[k].col = (uint32_t)c; p[k].op = (uint8_t)t->op;
                if (t->val) { p[k].val = (const uint8_t *)t->val; p[k].val_len = strlen(t->val); }
                if (t->val2) { p[k].val2 = (const uint8_t *)t->val2; p[k].val2_len = strlen(t->val2); }
            }
        }
    }
    if (!rc) {
        W5ScanOpt so = {.cols = r->cols, .nc = r->nc, .batch_rows = r->o.batch_rows, .batch_bytes = r->o.batch_bytes ? r->o.batch_bytes : 64ull << 20, .preds = p, .npreds = r->o.ntests,
                        .match_any = r->o.match_any, .threads = r->o.threads};
        if (!r->nc) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: it has no columns", path);
        else if (!(r->sc = w5scan_open_opt(r->s, &so, err, errlen))) rc = vu_classify(0, err);
        else {
            r->v = (W5Val *)edit_xcalloc(((size_t)r->nc + 1) * sizeof *r->v);
            r->m.bytes_file = (uint64_t)st.st_size;
            if (r->o.ntests) r->m.rows_filtered = w5set_rows(r->s) - r->sc->end;
            if (r->o.most && r->sc->end - r->sc->pos > r->o.most) r->sc->end = r->sc->pos + r->o.most;
        }
    }
    free(p);
    r->m.seconds = mono_now() - t0;
    if (rc) { vu_close(r); return rc; }
    *out = r;
    return VU_OK;
}
/* the rows that did not fit, as they were read */
static int vu_reject(VuReader *r, const W5In *was, uint32_t n, uint64_t rows, const uint64_t *ids, const uint32_t *why, char *err, size_t errlen) {
    int rc = VU_OK;
    if (!r->rej) { VuWriteOpt wo = {.mode = VU_CREATE}; if ((rc = vu_writer_open(r->o.reject_path, &wo, &r->rej, err, errlen))) return rc; }
    uint64_t m, *x = vu_rows_where(why, rows, 1, &m);
    VuBatch b = {0};
    b.in = (W5In *)edit_kept(&b.keep, edit_xcalloc(((size_t)n + 2) * sizeof *b.in));
    memcpy(b.in, was, n * sizeof *was);
    b.n = n;
    rc = vu_pick(&b, x, m, err, errlen);
    VuField fr = {.name = (char *)(uintptr_t)"vu.row", .name_len = 6, .type = "u8"}, fw = {.name = (char *)(uintptr_t)"vu.reason", .name_len = 9, .type = "text"};
    VuBuild br = {0}, bw = {0};
    for (uint64_t k = 0; k < m; k++) {
        const VuField *f = &r->o.schema->f[why[x[k]]];
        WJBuf t = {0};
        char num[24];
        snprintf(num, sizeof num, "%llu", VU_U(ids[x[k]]));
        vu_build_put(&br, &fr, (const uint8_t *)num, strlen(num));
        wjb_put(&t, f->name, f->name_len); vu_s(&t, " is not "); vu_type_text(f, &t);
        if (vu_build_put(&bw, &fw, t.p, t.n)) vu_build_put(&bw, &fw, (const uint8_t *)"?", 1);
        free(t.p);
    }
    vu_build_done(&br, &fr, &b.in[n], &b.keep);
    vu_build_done(&bw, &fw, &b.in[n + 1], &b.keep);
    b.n = n + 2; b.rows = m;
    free(x);
    if (!rc) rc = vu_writer_push(r->rej, &b, err, errlen);
    vu_batch_free(&b);
    return rc;
}
/* schema, bad rows and masks */
static int vu_fit(VuReader *r, VuBatch *b, const uint64_t *ids, char *err, size_t errlen) {
    int rc = VU_OK;
    if (r->o.schema) {
        const W5In *was = b->in;                                     /* stays in keep */
        uint32_t nwas = b->n, *why = (uint32_t *)edit_xmalloc(b->rows * 4 + 4);
        uint64_t bad = 0, n;
        rc = vu_coerce_in(b, r->o.schema, 0, why, &bad, err, errlen);
        if (!rc && bad) {
            r->m.rows_rejected += bad;
            if (r->o.bad_rows == VU_BAD_FAIL) {
                uint64_t q = 0;
                while (why[q] == UINT32_MAX) q++;
                rc = vu_fail(err, errlen, VU_E_DATA, "row %llu: the value of column '%s' does not fit", VU_U(ids[q]), r->o.schema->f[why[q]].name);
            }
            if (!rc && r->o.bad_rows == VU_BAD_KEEP) rc = vu_reject(r, was, nwas, b->rows, ids, why, err, errlen);
            if (!rc && r->o.max_bad && r->m.rows_rejected > r->o.max_bad) rc = vu_fail(err, errlen, VU_E_DATA, "%llu rows do not fit the schema, more than allowed", VU_U(r->m.rows_rejected));
            if (!rc) {
                uint64_t *good = vu_rows_where(why, b->rows, 0, &n);
                if (n) b->first = ids[good[0]];
                rc = vu_pick(b, good, n, err, errlen);
                free(good);
            }
        }
        free(why);
    }
    if (!rc && r->o.nmasks) rc = vu_mask(b, r->o.masks, r->o.nmasks, err, errlen);
    return rc;
}
static int vu_reject_done(VuReader *r, char *err, size_t errlen) {
    VuWriter *w = r->rej;
    r->rej = NULL;
    return w ? vu_writer_finish(w, NULL, err, errlen) : VU_OK;
}
int vu_next(VuReader *r, VuBatch *b, char *err, size_t errlen) {
    VU_ERR;
    if (!r || !b) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(b, 0, sizeof *b);
    if (r->code) return vu_fail(err, errlen, r->code, "this reader failed before");
    double t0 = mono_now();
    int rc = 0;
    while (!r->done) {
        uint64_t n;
        int more = w5scan_next(r->sc, r->v, &n, err, errlen);
        if (more < 0) { rc = vu_classify(0, err); break; }           /* the scan has freed what it read */
        if (!more) { r->done = 1; rc = vu_reject_done(r, err, errlen); break; }
        for (uint32_t k = 0; k < r->nc; k++) r->m.bytes_decoded += val_bytes(&r->v[k]);
        uint64_t *ids = (uint64_t *)edit_xmalloc(n * 8 + 8);
        w5scan_rows(r->sc, ids);
        rc = vu_batch_of(r->s, r->cols, r->nc, r->v, ids, n, b, err, errlen);
        if (!rc && r->o.limits.max_decoded && r->m.bytes_decoded > r->o.limits.max_decoded) rc = vu_fail(err, errlen, VU_E_LIMIT, "the values are over the limit of %llu bytes", VU_U(r->o.limits.max_decoded));
        if (!rc) rc = vu_fit(r, b, ids, err, errlen);
        free(ids);
        r->m.rows_read += n;
        if (rc) { vu_batch_free(b); break; }
        if (!b->rows) { vu_batch_free(b); continue; }                /* no row of it was good */
        r->m.rows_out += b->rows; r->m.batches++;
        rc = 1;
        break;
    }
    r->m.seconds += mono_now() - t0;
    if (rc < 0) r->code = rc;
    return rc;
}
const VuMetrics *vu_reader_metrics(const VuReader *r) { return &r->m; }
void vu_close(VuReader *r) {
    if (!r) return;
    char e[256];
    vu_reject_done(r, e, sizeof e);                                  /* what was rejected so far is worth keeping, also of a read that ended early */
    if (r->sc) w5scan_close(r->sc);
    if (r->s) w5set_close(r->s);
    free(r->cols); free(r->v); free(r);
}
/* the columns of a reader without a row */
static int vu_no_rows(VuReader *r, VuBatch *b, char *err, size_t errlen) {
    int rc = vu_take(r->s, r->cols, r->nc, NULL, 0, b, err, errlen);
    if (!rc && (rc = vu_fit(r, b, NULL, err, errlen))) vu_batch_free(b);
    return rc;
}

int vu_count(const char *path, uint64_t *rows, char *err, size_t errlen) {
    VU_ERR;
    W5Many *s = w5set_open(path, 2, err, errlen);
    if (!s) return vu_classify(0, err);
    *rows = w5set_rows(s);
    w5set_close(s);
    return VU_OK;
}
int vu_is_empty(const char *path, char *err, size_t errlen) { uint64_t n; int rc = vu_count(path, &n, err, errlen); return rc ? rc : n == 0; }
int vu_peek(const char *path, int which, uint64_t n, uint64_t seed, const VuReadOpt *o, VuBatch *out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out || which < VU_HEAD || which > VU_SAMPLE) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    W5Many *s = w5set_open_at(path, 2, o ? o->version : 0, err, errlen);
    if (!s) return vu_classify(0, err);
    uint32_t *cols = NULL, nc;
    uint64_t rows = w5set_rows(s);
    if (n > rows) n = rows;
    int rc = vu_cols(s, o ? o->cols : NULL, o ? o->ncols : 0, &cols, &nc, err, errlen);
    if (!rc) {
        uint64_t *ids = (uint64_t *)edit_xmalloc(n * 8 + 8), part = n ? rows / n : 0, rest = n ? rows % n : 0;
        for (uint64_t k = 0; k < n; k++) {
            if (which == VU_HEAD) ids[k] = k;
            else if (which == VU_TAIL) ids[k] = rows - n + k;
            else {                                                   /* one row out of each of n parts of the table */
                uint64_t a = k * part + (k < rest ? k : rest), m = part + (k < rest);
                ids[k] = a + mix64(seed + 0x9E3779B97F4A7C15ull * (k + 1)) % m;
            }
        }
        rc = vu_take(s, cols, nc, ids, n, out, err, errlen);
        free(ids);
    }
    free(cols);
    w5set_close(s);
    return rc;
}

/* the smallest and the largest value of a column so far, each as a column of one row */
typedef struct { W5In lo, hi; W5Keep klo, khi; int any; uint64_t nulls; } VuEnds;
static void vu_ends_add(VuEnds *e, const W5In *c) {
    uint64_t lo = UINT64_MAX, hi = UINT64_MAX;
    char t[128];
    for (uint64_t r = 0; r < c->rows; r++) {
        if (vu_null(c, r)) { e->nulls++; continue; }
        if (vu_cmp(c, r, c, r) == 2) continue;                       /* NaN, or a type without an order */
        if (lo == UINT64_MAX || vu_cmp(c, r, c, lo) < 0) lo = r;
        if (hi == UINT64_MAX || vu_cmp(c, r, c, hi) == 1) hi = r;
    }
    if (lo == UINT64_MAX) return;
    if (!e->any || vu_cmp(c, lo, &e->lo, 0) < 0) { w5b_keep_free(&e->klo); in_pick(c, &lo, 1, &e->lo, &e->klo, t, sizeof t); }
    if (!e->any || vu_cmp(c, hi, &e->hi, 0) == 1) { w5b_keep_free(&e->khi); in_pick(c, &hi, 1, &e->hi, &e->khi, t, sizeof t); }
    e->any = 1;
}
int vu_stats(const char *path, int deep, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    VuReader *r;
    int rc = vu_open(path, NULL, &r, err, errlen);
    if (rc) return rc;
    W5FileStats st;
    uint64_t changes = 0, cbytes = 0;
    VuEnds *e = NULL;
    VuSchema sc = {0};
    if (w5set_stats(r->s, &st, err, errlen) || w5_changes_pending(path, &changes, &cbytes, err, errlen)) rc = vu_classify(0, err);
    if (!rc) rc = vu_schema_of(r->s, &sc, err, errlen);
    if (!rc && deep) {
        VuBatch b;
        e = (VuEnds *)edit_xcalloc(((size_t)r->nc + 1) * sizeof *e);
        while ((rc = vu_next(r, &b, err, errlen)) == 1) { for (uint32_t k = 0; k < b.n; k++) vu_ends_add(&e[k], &b.in[k]); vu_batch_free(&b); }
        r->m.full_scans++;
    }
    if (!rc) {
        vu_f(o, "{\"rows\":%llu,\"columns\":%u,\"segments\":%u,\"groups\":%u,", VU_U(st.rows), st.ncols, st.nsegments, st.ngroups);
        vu_f(o, "\"file_bytes\":%llu,\"fec_bytes\":%llu,\"changes\":%llu,\"change_bytes\":%llu,\"extensions\":[", VU_U(st.file_bytes), VU_U(st.fec_bytes), VU_U(changes), VU_U(cbytes));
        const W5R *g = r->s->ngroups && r->s->gn[0] ? r->s->gf[0][0] : NULL;
        for (uint32_t q = 0, n = g ? w5r_next(g) : 0; q < n; q++) {
            const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
            w5r_ext(g, q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
            vu_s(o, q ? ",{\"name\":" : "{\"name\":"); wj_quote(nm, nl, 1, o);
            vu_f(o, ",\"bytes\":%llu}", VU_U(dl));
        }
        vu_s(o, "],\"fields\":[");
        for (uint32_t k = 0; k < sc.n; k++) {
            W5ColInfo in;
            const VuField *f = &sc.f[k];
            vu_s(o, k ? ",{\"name\":" : "{\"name\":"); wj_quote((const uint8_t *)f->name, f->name_len, 1, o);
            vu_s(o, ",\"type\":\""); vu_type_text(f, o); vu_s(o, "\"");
            if (e) vu_f(o, ",\"nulls\":%llu", VU_U(e[k].nulls));
            else if (!r->s->ov && strcmp(f->type, "datetime") && !w5set_col_info(r->s, k, &in)) vu_f(o, ",\"nulls\":%llu", VU_U(in.nulls));      /* else it is not known without reading */
            if (e && e[k].any) { vu_s(o, ",\"min\":"); vu_cell_json(&e[k].lo, 0, o); vu_s(o, ",\"max\":"); vu_cell_json(&e[k].hi, 0, o); }
            vu_s(o, "}");
        }
        vu_s(o, "]}");
    }
    for (uint32_t k = 0; e && k < r->nc; k++) { w5b_keep_free(&e[k].klo); w5b_keep_free(&e[k].khi); }
    free(e);
    vu_schema_free(&sc);
    vu_close(r);
    return rc;
}

void vu_report_free(VuReport *r) { free(r->json.p); memset(r, 0, sizeof *r); }
static void vu_note(VuReport *r, int error, const char *what, const VuField *f, const char *detail) {
    vu_s(&r->json, r->json.n > 1 ? ",{\"level\":" : "{\"level\":"); vu_q(&r->json, error ? "error" : "warning");
    vu_s(&r->json, ",\"what\":"); vu_q(&r->json, what);
    if (f) { vu_s(&r->json, ",\"column\":"); wj_quote((const uint8_t *)f->name, f->name_len, 1, &r->json); }
    vu_s(&r->json, ",\"detail\":"); vu_q(&r->json, detail);
    vu_s(&r->json, "}");
    if (error) r->errors++; else r->warnings++;
}
int vu_validate(const char *path, const VuSchema *want, const VuLimits *lim, VuReport *out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    memset(out, 0, sizeof *out);
    vu_s(&out->json, "[");
    VuReadOpt o = {0};
    if (lim) o.limits = *lim;
    VuReader *r = NULL;
    VuSchema have = {0};
    char say[512];
    int rc = vu_open(path, &o, &r, err, errlen);
    if (rc == VU_E_CORRUPT || rc == VU_E_LIMIT || rc == VU_E_UNSUPPORTED || rc == VU_E_OTHER) { vu_note(out, 1, vu_error_name(rc), NULL, err); goto end; }
    if (rc) { vu_report_free(out); return rc; }
    out->rows = w5set_rows(r->s);
    if (w5set_verify(r->s, err, errlen)) vu_note(out, 1, "corrupt", NULL, err);
    char *file = vt_file(path);                                      /* a table of a plain file: the list of the segments is that of all tables */
    if (file && vr_is(file)) { free(file); file = NULL; } else if (!file) file = vu_dup(path, strlen(path));
    if (file && w5box_is(file) == 1) { uint64_t g, n; uint32_t q; if (w5box_verify_chain(file, &g, &q, &n, err, errlen)) vu_note(out, 1, "corrupt", NULL, err); }
    free(file);
    if (vu_schema_of(r->s, &have, err, errlen)) { vu_note(out, 1, "corrupt", NULL, err); goto end; }
    int cast = want != NULL;                                         /* can the values be tried against the schema? */
    for (uint32_t k = 0; want && k < want->n; k++) {
        const VuField *f = &want->f[k];
        int64_t j = vu_schema_find(&have, f->name, f->name_len);
        if (j < 0) { vu_note(out, !f->nullable, "missing", f, "the file has no such column"); if (!f->nullable) cast = 0; continue; }
        if (vu_same_type(&have.f[j], f)) continue;
        WJBuf t = {0};
        vu_type_text(&have.f[j], &t); vu_s(&t, " instead of "); vu_type_text(f, &t);
        snprintf(say, sizeof say, "%.*s", (int)t.n, (const char *)t.p);
        free(t.p);
        vu_note(out, !vu_widens(&have.f[j], f), "type", f, say);
    }
    for (uint32_t k = 0; want && k < have.n; k++) if (vu_schema_find(want, have.f[k].name, have.f[k].name_len) < 0) vu_note(out, 0, "extra", &have.f[k], "the schema has no such column");
    uint64_t *bad = (uint64_t *)edit_xcalloc(((size_t)(want ? want->n : 0) + 1) * 8), *first = (uint64_t *)edit_xcalloc(((size_t)(want ? want->n : 0) + 1) * 8);
    VuBatch b;
    while (!out->errors || cast) {                                   /* a file that is broken is still read as far as it goes when there is something to compare */
        rc = vu_next(r, &b, err, errlen);
        if (rc < 0) { vu_note(out, 1, vu_error_name(rc), NULL, err); break; }
        if (!rc) break;
        if (cast) {
            uint32_t *why = (uint32_t *)edit_xmalloc(b.rows * 4 + 4);
            uint64_t m = 0;
            if (vu_coerce_in(&b, want, 0, why, &m, err, errlen)) { vu_note(out, 1, "schema", NULL, err); cast = 0; }
            else for (uint64_t q = 0; m && q < b.rows; q++) if (why[q] != UINT32_MAX) { if (!bad[why[q]]++) first[why[q]] = b.first + q; out->bad_rows++; }
            free(why);
        }
        vu_batch_free(&b);
    }
    for (uint32_t k = 0; want && k < want->n; k++) if (bad[k]) {
        snprintf(say, sizeof say, "%llu rows have a value that does not fit or none, the first is row %llu", VU_U(bad[k]), VU_U(first[k]));
        vu_note(out, 1, "values", &want->f[k], say);
    }
    free(bad); free(first);
end:
    vu_schema_free(&have);
    vu_close(r);
    vu_s(&out->json, "]");
    out->ok = !out->errors;
    err[0] = 0;
    return VU_OK;
}

/* ================================================================ 3b. writing batches */

struct VuWriter { char *path, *key, *match; VuWriteOpt o; W5Write w; W5StreamWriter *sw; VuStage st; int staged, code; VuBatch none; uint64_t rows, size0; VuMetrics m; };

static uint64_t vu_size(const char *path) { V9Stat st; return path_stat(path, &st) ? 0 : (uint64_t)st.st_size; }
void vu_writer_abort(VuWriter *w) {
    if (!w) return;
    if (w->sw) w5sw_abort(w->sw);
    if (w->staged) vu_stage_abort(&w->st);
    vu_batch_free(&w->none);
    free(w->path); free(w->key); free(w->match); free(w);
}
int vu_writer_open(const char *path, const VuWriteOpt *o, VuWriter **out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL;
    VuWriter *w = (VuWriter *)edit_xcalloc(sizeof *w);
    if (o) w->o = *o;
    if (w->o.w) w->w = *w->o.w; else w5_write_defaults(&w->w);
    w->path = vu_dup(path, strlen(path));
    if (w->o.key) w->key = vu_dup(w->o.key, strlen(w->o.key));
    if (w->o.if_match) w->match = vu_dup(w->o.if_match, strlen(w->o.if_match));
    int there = vu_exists(path), rc = there < 0 ? vu_fail(err, errlen, there, "%s: %s", path, vu_error_name(there)) : VU_OK;
    if (!rc && (w->o.mode < VU_CREATE || w->o.mode > VU_UPSERT)) rc = vu_fail(err, errlen, VU_E_ARG, "unknown mode");
    if (!rc && w->o.mode == VU_UPSERT && !w->key) rc = vu_fail(err, errlen, VU_E_ARG, "an upsert needs the name of the key column");
    if (!rc && w->match && w->o.mode != VU_REPLACE) rc = vu_fail(err, errlen, VU_E_ARG, "if_match is for VU_REPLACE");
    if (!rc && w->o.mode == VU_CREATE && there) rc = vcol_name_free(path, err, errlen);      /* else the reason would be the wrong one */
    if (!rc && w->o.mode == VU_CREATE && there) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    int table = vt_is(path);                                          /* inside a database file: its own commit makes the rows appear, not a file that is renamed */
    if (!rc && table && w->match) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "if_match is for files: use a transaction (vdb_begin)");
    if (!rc && !table && w->o.mode == VU_APPEND && !there) w->o.mode = VU_CREATE;      /* when somebody else makes the table meanwhile, theirs is not overwritten */
    if (!rc && !table && w->o.mode <= VU_REPLACE) { rc = vu_stage_open(path, &w->st, err, errlen); w->staged = !rc; }
    w->size0 = w->staged ? 0 : vu_size(path);
    if (!rc) {
        W5StreamOpt so = {.mode = w->o.mode <= VU_REPLACE ? W5SW_NEW : w->o.mode == VU_APPEND ? W5SW_APPEND : W5SW_UPSERT, .key = w->o.mode == VU_UPSERT ? w->key : NULL};
        if (!(w->sw = w5sw_open_opt(w->staged ? w->st.tmp : path, &w->w, &so, err, errlen))) rc = vu_classify(0, err);
    }
    if (rc) { vu_writer_abort(w); return rc; }
    *out = w;
    return VU_OK;
}
int vu_writer_push(VuWriter *w, const VuBatch *b, char *err, size_t errlen) {
    VU_ERR;
    if (!w || !b || !b->n) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (w->code) return vu_fail(err, errlen, w->code, "this writer failed before");
    double t0 = mono_now();
    VuBatch c = *b;                                                  /* what the masks make belongs to c, the rest to b */
    memset(&c.keep, 0, sizeof c.keep);
    int rc = VU_OK;
    if (w->o.nmasks) {
        c.in = (W5In *)kdup(&c.keep, b->in, b->n * sizeof *b->in);
        rc = vu_mask(&c, w->o.masks, w->o.nmasks, err, errlen);
    }
    if (!rc && !c.rows && !w->rows && !w->none.n) {                  /* a table without rows still has columns */
        w->none.in = (W5In *)edit_kept(&w->none.keep, edit_xcalloc((size_t)c.n * sizeof *c.in));
        for (uint32_t k = 0; !rc && k < c.n; k++) {
            if (in_pick(&c.in[k], NULL, 0, &w->none.in[k], &w->none.keep, err, errlen)) rc = vu_classify(0, err);
            w->none.in[k].name = (const uint8_t *)kdup(&w->none.keep, c.in[k].name, c.in[k].name_len);
        }
        w->none.n = c.n;
    }
    if (!rc && c.rows) {
        if (w5sw_push(w->sw, c.in, c.n, err, errlen)) rc = vu_classify(0, err);
        else { w->rows += c.rows; w->m.rows_out += c.rows; w->m.batches++; }
    }
    w5b_keep_free(&c.keep);
    w->m.seconds += mono_now() - t0;
    w->code = rc;
    return rc;
}
int vu_writer_finish(VuWriter *w, VuMetrics *m, char *err, size_t errlen) {
    VU_ERR;
    if (!w) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    double t0 = mono_now();
    int rc = w->code ? vu_fail(err, errlen, w->code, "this writer failed before") : VU_OK;
    if (!rc) {
        W5StreamWriter *sw = w->sw;
        w->sw = NULL;
        if (w5sw_finish(sw, NULL, err, errlen)) rc = vu_classify(0, err);
    }
    if (!rc && w->staged) {
        if (!w->rows && !w->none.n) rc = vu_fail(err, errlen, VU_E_DATA, "nothing was written: no batch, so no columns");
        else if (!w->rows && w5_write(w->st.tmp, w->none.in, w->none.n, &w->w, err, errlen)) rc = vu_classify(0, err);
        if (!rc) { w->staged = 0; rc = vu_commit(&w->st, w->o.mode, w->match, 0, err, errlen); }
    }
    uint64_t now = vu_size(w->path);
    if (!rc) w->m.bytes_written = now > w->size0 ? now - w->size0 : 0;
    w->m.seconds += mono_now() - t0;
    if (m) vu_metrics_add(m, &w->m);
    vu_writer_abort(w);
    return rc;
}

static void vu_schema_in(const VuBatch *b, VuSchema *s) {            /* the columns of a batch; every one may be null */
    memset(s, 0, sizeof *s);
    for (uint32_t k = 0; k < b->n; k++) {
        VuField f, *g = vu_field_new(s, b->in[k].name, b->in[k].name_len);
        vu_in_field(&b->in[k], &f);
        vu_field_like(g, &f); g->nullable = 1;
        vu_field_done(&f);
    }
}
/* what a reader does counts its rows once: rows_out is what was written */
static void vu_add_read(VuMetrics *t, const VuMetrics *m) { VuMetrics x = *m; x.rows_out = x.batches = 0; vu_metrics_add(t, &x); }
int vu_merge(const char *const *srcs, uint32_t n, const char *dst, const VuReadOpt *ro, const VuWriteOpt *wo, VuMetrics *m, char *err, size_t errlen) {
    VU_ERR;
    if (!srcs || !n || !dst) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VuReadOpt o = {0};
    if (ro) o = *ro;
    if (o.bad_rows == VU_BAD_KEEP && n > 1) return vu_fail(err, errlen, VU_E_ARG, "VU_BAD_KEEP is for one file at a time");
    VuSchema first = {0};
    VuWriter *w = NULL;
    VuMetrics mm = {0};
    VuBatch b;
    int rc = vu_writer_open(dst, wo, &w, err, errlen);
    for (uint32_t k = 0; !rc && k < n; k++) {
        VuReader *r = NULL;
        VuReadOpt q = o;
        if (o.most && k) { if (mm.rows_read >= o.most) break; q.most = o.most - mm.rows_read; }
        if (first.n) { q.schema = &first; q.cols = NULL; q.ncols = 0; q.extra = !o.ncols; }      /* a column only this file has is an error, not lost */
        if ((rc = vu_open(srcs[k], &q, &r, err, errlen))) break;
        if (!k) {
            VuReadOpt keep = r->o;
            r->o.nmasks = 0;                                         /* the types before the masks: the other files are masked after they were fitted */
            rc = vu_no_rows(r, &b, err, errlen);
            if (!rc) { if (!o.schema && n > 1) vu_schema_in(&b, &first); rc = vu_mask(&b, keep.masks, keep.nmasks, err, errlen); if (!rc) rc = vu_writer_push(w, &b, err, errlen); vu_batch_free(&b); }
            r->o = keep;
        }
        V9Part tell; v9_part_begin(&tell, "reading", o.most ? 0 : w5set_rows(r->s)); uint64_t was = 0;
        while (!rc && (rc = vu_next(r, &b, err, errlen)) == 1) { rc = vu_writer_push(w, &b, err, errlen); vu_batch_free(&b); v9_part_add(&tell, r->m.rows_read - was); was = r->m.rows_read; }
        v9_part_end(&tell);
        vu_add_read(&mm, &r->m);
        vu_close(r);
    }
    if (w) { if (rc) vu_writer_abort(w); else rc = vu_writer_finish(w, &mm, err, errlen); }
    if (m) vu_metrics_add(m, &mm);
    vu_schema_free(&first);
    return rc;
}
int vu_split(const char *src, const char *prefix, uint64_t part_rows, const VuReadOpt *ro, const W5Write *w5, uint32_t *parts, char *err, size_t errlen) {
    VU_ERR;
    uint32_t made = 0;
    if (parts) *parts = 0;
    if (!src || !prefix || !part_rows) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VuReader *r;
    int rc = vu_open(src, ro, &r, err, errlen);
    if (rc) return rc;
    VuWriteOpt wo = {.mode = VU_CREATE, .w = w5};
    VuWriter *w = NULL;
    VuBatch b;
    size_t nl = strlen(prefix) + 32;
    char *name = (char *)edit_xmalloc(nl);
    uint64_t in_part = 0;
    while (!rc && (rc = vu_next(r, &b, err, errlen)) == 1) {
        rc = VU_OK;
        for (uint64_t at = 0; !rc && at < b.rows;) {
            uint64_t k = b.rows - at < part_rows - in_part ? b.rows - at : part_rows - in_part;
            snprintf(name, nl, "%s-%05u.vcol", prefix, made);
            if (!w && (rc = vu_writer_open(name, &wo, &w, err, errlen))) break;
            VuBatch c = b;
            memset(&c.keep, 0, sizeof c.keep);
            if (k < b.rows) {
                uint64_t *ids = (uint64_t *)edit_xmalloc(k * 8 + 8);
                for (uint64_t q = 0; q < k; q++) ids[q] = at + q;
                c.in = (W5In *)kdup(&c.keep, b.in, b.n * sizeof *b.in);
                rc = vu_pick(&c, ids, k, err, errlen);
                free(ids);
            }
            if (!rc) rc = vu_writer_push(w, &c, err, errlen);
            w5b_keep_free(&c.keep);
            at += k; in_part += k;
            if (!rc && in_part == part_rows) { rc = vu_writer_finish(w, NULL, err, errlen); w = NULL; in_part = 0; made += !rc; }
        }
        vu_batch_free(&b);
    }
    if (!rc && w) { rc = vu_writer_finish(w, NULL, err, errlen); w = NULL; made += !rc; }
    vu_writer_abort(w);
    vu_close(r);
    if (rc) for (uint32_t k = 0; k < made; k++) { snprintf(name, nl, "%s-%05u.vcol", prefix, k); v9_unlink(name); }
    else if (parts) *parts = made;
    free(name);
    return rc;
}
uint32_t vu_pack_plan(const uint64_t *sizes, uint32_t n, uint64_t target, uint32_t *group) {
    uint32_t g = 0;
    uint64_t sum = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (k && (sizes[k] > target || sum > target - sizes[k])) { g++; sum = 0; }
        sum = sizes[k] > UINT64_MAX - sum ? UINT64_MAX : sum + sizes[k];
        group[k] = g;
    }
    return n ? g + 1 : 0;
}
int vu_compact_if(const char *path, uint64_t min_changes, double min_share, const W5Write *w, char *err, size_t errlen) {
    VU_ERR;
    uint64_t c = 0, b = 0;
    if (w5_changes_pending(path, &c, &b, err, errlen)) return vu_classify(0, err);
    if (!c || !((min_changes && c >= min_changes) || (min_share > 0 && (double)b >= min_share * (double)vu_size(path)))) return 0;
    W5Write d;
    if (!w) { w5_write_defaults(&d); w = &d; }
    return w5_compact(path, w, err, errlen) ? vu_classify(0, err) : 1;
}

/* ================================================================ 4. checks, capabilities, digests */

static uint64_t vu_stamp(const char *path) { V9Stat st; return v9_stat(path, &st) ? 0 : ((uint64_t)st.st_ino * 0x9e3779b97f4a7c15ull ^ (uint64_t)st.st_size) * 0x9e3779b97f4a7c15ull ^ (uint64_t)st.st_mtime; }
int vu_is_vcol(const char *path) {
    int box = w5box_is(path);
    if (box) return box < 0 ? vu_classify(errno, NULL) : 1;
    char e[256];
    for (int k = 0; k < 20; k++) {                                    /* somebody may be changing it right now */
        const uint64_t was = vu_stamp(path);
        V5File *f = v5_open(path, 0, 0, 2 | V5_KNOWS, e, sizeof e);
        if (f) { v5_close(f); return 1; }
        if (vu_stamp(path) == was) return w5box_is(path) > 0;
        v9_sleep_ms(1);
    }
    return 0;
}
int vu_check_ends(const char *path, char *err, size_t errlen) {
    VU_ERR;
    W5Many *s = w5set_open(path, 2, err, errlen);
    if (!s) return vu_classify(0, err);
    w5set_close(s);
    return VU_OK;
}
int vu_digest(const char *path, char out[65], uint64_t *size, char *err, size_t errlen) {
    VU_ERR;
    uint8_t d[32];
    uint64_t n = 0;
    V9Stat st;
    out[0] = 0;
    if (v9_stat(path, &st)) return VU_SYS(path);
    if (hash_file(path, d, &n, err, errlen)) return vu_classify(0, err);
    hex(d, 32, out);
    if (size) *size = n;
    return VU_OK;
}
int vu_check_digest(const char *path, const char *want, char *err, size_t errlen) {
    VU_ERR;
    char have[65];
    uint8_t a[32], b[32];
    if (!want || strlen(want) != 64 || unhex(want, 64, a)) return vu_fail(err, errlen, VU_E_ARG, "a SHA-256 is 64 hex digits");
    int rc = vu_digest(path, have, NULL, err, errlen);
    if (rc) return rc;
    unhex(have, 64, b);
    return memcmp(a, b, 32) ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: the SHA-256 is %s, not %s", path, have, want) : VU_OK;
}
static int vu_can(uint32_t k, const char **name) {                   /* -1: no more */
    static const struct { const char *t; uint64_t cap; } a[] = {
        {"read", 0}, {"write", 0}, {"append", 0}, {"update", 0}, {"upsert", 0}, {"delete_rows", 0}, {"random_access", 0}, {"projection", 0}, {"predicate_pushdown", 0}, {"statistics", 0},
        {"schema", 0}, {"nested", 0}, {"stream", 0}, {"checksum", 0}, {"versions", 0}, {"append_columns", W5_CAP_APPEND_COLS}, {"zstd", W5_CAP_ZSTD}, {"lzma", W5_CAP_LZMA}, {"fec", W5_CAP_FEC5},
        {"signatures", W5_CAP_ED25519}, {"arrow_c", W5_CAP_ARROW_C}, {"virtual_io", W5_CAP_VIRTUAL_IO}, {"jpeg", W5_CAP_JPEG}, {"simd_x86", W5_CAP_SIMD_X86}
    };
    if (k >= sizeof a / sizeof *a) return -1;
    *name = a[k].t;
    return !a[k].cap || (w5_capabilities() & a[k].cap) != 0;
}
void vu_capabilities_json(WJBuf *o) {
    const char *t;
    int y;
    for (uint32_t k = 0; (y = vu_can(k, &t)) >= 0; k++) { vu_s(o, k ? ",\"" : "{\""); vu_s(o, t); vu_s(o, y ? "\":true" : "\":false"); }
    vu_s(o, "}");
}
int vu_supports(const char *what) {
    const char *t;
    int y;
    for (uint32_t k = 0; what && (y = vu_can(k, &t)) >= 0; k++) if (!strcmp(t, what)) return y;
    return 0;
}

/* ---- partitions */
#define VU_NO_PART "__HIVE_DEFAULT_PARTITION__"
static void vu_part_put(const char *t, WJBuf *o) {
    for (; *t; t++) {
        unsigned char c = (unsigned char)*t;
        if ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || strchr("-_.", c)) wjb_put(o, t, 1);
        else vu_f(o, "%%%02X", c);
    }
}
void vu_part_path(const VuPart *p, uint32_t n, WJBuf *o) {
    for (uint32_t k = 0; k < n; k++) {
        if (k) vu_s(o, "/");
        vu_part_put(p[k].key, o); vu_s(o, "=");
        if (p[k].val) vu_part_put(p[k].val, o); else vu_s(o, VU_NO_PART);
    }
    wjb_put(o, "", 1);
    o->n--;
}
static char *vu_unpart(const char *p, size_t n) {
    char *t = (char *)edit_xmalloc(n + 1);
    size_t m = 0;
    for (size_t k = 0; k < n; k++) {
        uint8_t c;
        if (p[k] == '%' && n - k > 2 && !unhex(p + k + 1, 2, &c) && c) { t[m++] = (char)c; k += 2; }
        else t[m++] = p[k];
    }
    t[m] = 0;
    return t;
}
uint32_t vu_part_parse(const char *path, VuPart **out) {
    uint32_t n = 0;
    *out = NULL;
    while (*path) {
        size_t l = strcspn(path, "/");
        const char *q = (const char *)memchr(path, '=', l);
        if (q && q > path) {
            *out = (VuPart *)conv_xrealloc(*out, ((size_t)n + 1) * sizeof **out);
            size_t vl = l - (size_t)(q - path) - 1;
            (*out)[n].key = vu_unpart(path, (size_t)(q - path));
            (*out)[n++].val = vl == strlen(VU_NO_PART) && !memcmp(q + 1, VU_NO_PART, vl) ? NULL : vu_unpart(q + 1, vl);
        }
        path += l;
        while (*path == '/') path++;
    }
    return n;
}
void vu_part_free(VuPart *p, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(p[k].key); free(p[k].val); } free(p); }

/* on[j]: the pattern so far matches the first j bytes. Every piece of the pattern is one pass, so no pattern takes long */
int vu_match(const char *pat, const char *s) {
    size_t n = strlen(s);
    uint8_t *on = (uint8_t *)edit_xcalloc(n + 1), *to = (uint8_t *)edit_xcalloc(n + 1);
    on[0] = 1;
    const char *start = pat;
    while (*pat) {
        memset(to, 0, n + 1);
        if (pat[0] == '*' && pat[1] == '*') {
            int dirs = (pat == start || pat[-1] == '/') && pat[2] == '/';      /* "**" with / on both sides: no folder, or any number of them */
            int any = 0;
            for (size_t j = 0; j <= n; j++) {
                if (on[j]) to[j] = 1;
                if (any && (!dirs || s[j - 1] == '/')) to[j] = 1;
                any |= on[j];
            }
            pat += dirs ? 3 : 2;
        } else if (*pat == '*') {
            for (size_t j = 0, any = 0; j <= n; j++) { any |= on[j]; to[j] = (uint8_t)any; if (j < n && s[j] == '/') any = 0; }
            pat++;
        } else {
            uint8_t set[256] = {0};
            const char *e = *pat == '[' ? strchr(pat + 1, ']') : NULL;
            if (*pat == '?') { memset(set, 1, 256); set['/'] = 0; pat++; }
            else if (e) {
                const char *q = pat + 1;
                int no = *q == '!' || *q == '^';
                if (no) q++;
                if (e <= q) e = strchr(q + 1, ']') ? strchr(q + 1, ']') : e;
                for (; q < e; q++) {
                    int a = (uint8_t)*q, b = a;
                    if (q + 2 < e && q[1] == '-') { b = (uint8_t)q[2]; q += 2; }
                    for (; a <= b; a++) set[a] = 1;
                }
                if (no) for (int c = 0; c < 256; c++) set[c] = !set[c];
                set['/'] = 0;
                pat = e + 1;
            } else set[(uint8_t)*pat++] = 1;
            for (size_t j = 0; j < n; j++) if (on[j] && set[(uint8_t)s[j]]) to[j + 1] = 1;
        }
        uint8_t *t = on; on = to; to = t;
    }
    int r = on[n];
    free(on); free(to);
    return r;
}

/* ---- listings */
static int vu_cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int vu_names(const char *dir, char ***out, uint32_t *n, char *err, size_t errlen) {        /* sorted, without . and .. */
    *out = NULL; *n = 0;
    uint32_t cap = 0;
#ifdef _WIN32
    char *pat = vu_path(dir, "*");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) return vu_fail(err, errlen, GetLastError() == ERROR_ACCESS_DENIED ? VU_E_PERM : VU_E_NOTFOUND, "%s: it cannot be listed", dir);
    do {
        const char *nm = fd.cFileName;
#else
    DIR *d = opendir(dir);
    if (!d) return VU_SYS(dir);
    int e;
    for (;;) {
        errno = 0;
        struct dirent *x = readdir(d);
        if (!x) { e = errno; break; }
        const char *nm = x->d_name;
#endif
        if (strcmp(nm, ".") && strcmp(nm, "..")) {
            if (*n == cap) *out = (char **)conv_xrealloc(*out, (cap = cap * 2 + 16) * sizeof **out);
            (*out)[(*n)++] = vu_dup(nm, strlen(nm));
        }
#ifdef _WIN32
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
    if (e) { for (uint32_t k = 0; k < *n; k++) free((*out)[k]); free(*out); *out = NULL; *n = 0; return vu_sys(err, errlen, e, dir); }
#endif
    if (*n) qsort(*out, *n, sizeof **out, vu_cmp_str);
    return VU_OK;
}
static int vu_is_link(const char *path) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return !lstat(path, &st) && S_ISLNK(st.st_mode);
#endif
}
/* rel: the folder below dir, "" or with / at its end. all: also names that start with . or _, and every kind of file */
static int vu_walk(const char *dir, const char *rel, const char *pattern, int all, int depth, VuFile **out, uint32_t *n, char *err, size_t errlen) {
    char **nm, *here = vu_path(dir, rel);
    uint32_t m;
    int rc = depth > 64 ? vu_fail(err, errlen, VU_E_LIMIT, "%s: folders are nested too deep", here) : vu_names(here, &nm, &m, err, errlen);
    if (rc) {
        if (depth && rc == VU_E_NOTFOUND) rc = VU_OK;                /* it went away meanwhile */
        free(here);
        return rc;
    }
    for (uint32_t k = 0; k < m; k++) {
        char *full = vu_path(here, nm[k]), *path = vu_join(rel, nm[k]);
        V9Stat st;
        size_t l = strlen(path);
        if (!rc && (all || (nm[k][0] != '.' && nm[k][0] != '_')) && !v9_stat(full, &st)) {
            if (V9_ISDIR(st.st_mode)) {
                if (!vu_is_link(full)) { char *sub = vu_join(path, "/"); rc = vu_walk(dir, sub, pattern, all, depth + 1, out, n, err, errlen); free(sub); }
            } else if (V9_ISREG(st.st_mode) && (all || (pattern ? vu_match(pattern, path) : l > 5 && !strcmp(path + l - 5, ".vcol")))) {
                if (!(*n & (*n - 1))) *out = (VuFile *)conv_xrealloc(*out, (*n ? (size_t)*n * 2 : 1) * sizeof **out);      /* full whenever n is a power of two */
                VuFile *f = &(*out)[(*n)++];
                f->path = path; f->size = (uint64_t)st.st_size; f->mtime_ms = vu_mtime_ns(&st) / 1000000;
                path = NULL;
            }
        }
        free(full); free(path); free(nm[k]);
    }
    free(nm); free(here);
    return rc;
}
static int vu_cmp_file(const void *a, const void *b) { return strcmp(((const VuFile *)a)->path, ((const VuFile *)b)->path); }
static int vu_list_as(const char *dir, const char *pattern, int all, VuFile **out, uint32_t *n, char *err, size_t errlen) {
    *out = NULL; *n = 0;
    int rc = vu_walk(dir, "", pattern, all, 0, out, n, err, errlen);
    if (rc) { vu_files_free(*out, *n); *out = NULL; *n = 0; }
    else if (*n) qsort(*out, *n, sizeof **out, vu_cmp_file);
    return rc;
}
int vu_list(const char *dir, const char *pattern, VuFile **out, uint32_t *n, char *err, size_t errlen) { VU_ERR; return vu_list_as(dir, pattern, 0, out, n, err, errlen); }
void vu_files_free(VuFile *f, uint32_t n) { for (uint32_t k = 0; k < n; k++) free(f[k].path); free(f); }

static int vu_cmp_text(const char *a, const char *b) {               /* as numbers when both are */
    double x, y;
    int64_t i, j;
    size_t n = strlen(a), m = strlen(b);
    if (as_int((const uint8_t *)a, n, &i) && as_int((const uint8_t *)b, m, &j)) return (i > j) - (i < j);
    if (as_float((const uint8_t *)a, n, &x) && as_float((const uint8_t *)b, m, &y)) return (x > y) - (x < y);
    int c = strcmp(a, b);
    return (c > 0) - (c < 0);
}
static int vu_part_pass(const char *v, const VuTest *t) {
    if (t->op == W5_OP_IS_NULL) return !v;
    if (!v) return 0;
    if (t->op == W5_OP_IS_NOT_NULL) return 1;
    if (!t->val) return 1;                                           /* not a test: nothing is left out for it */
    int c = vu_cmp_text(v, t->val);
    switch (t->op) {
    case W5_OP_EQ: return c == 0;
    case W5_OP_NE: return c != 0;
    case W5_OP_LT: return c < 0;
    case W5_OP_LE: return c <= 0;
    case W5_OP_GT: return c > 0;
    case W5_OP_GE: return c >= 0;
    case W5_OP_BETWEEN: return c >= 0 && (!t->val2 || vu_cmp_text(v, t->val2) <= 0);
    case W5_OP_PREFIX: return !strncmp(v, t->val, strlen(t->val));
    default: return 1;
    }
}
uint32_t vu_prune(VuFile *f, uint32_t n, const VuTest *t, uint32_t nt) {
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) {
        const char *e = strrchr(f[k].path, '/');
        char *d = vu_dup(f[k].path, e ? (size_t)(e - f[k].path) : 0);
        VuPart *p;
        uint32_t np = vu_part_parse(d, &p);
        int ok = 1;
        for (uint32_t q = 0; q < nt; q++) for (uint32_t j = 0; j < np; j++) if (t[q].col && !strcmp(p[j].key, t[q].col)) ok &= vu_part_pass(p[j].val, &t[q]);
        vu_part_free(p, np);
        free(d);
        if (ok) f[m++] = f[k]; else free(f[k].path);
    }
    return m;
}

/* ================================================================ 5b. leases */

/* path.lease: "vcol-lease 1 <token> <owner> <until, ms since 1970>\n"; the token never goes down, also when nobody holds it (owner "-") */
static int vu_lease_get(const char *file, uint64_t *token, char owner[33], int64_t *until, char *err, size_t errlen) {
    uint8_t *p; uint64_t n;
    int rc = vu_get_file(file, 4096, &p, &n, err, errlen);
    *token = 0; *until = 0; strcpy(owner, "-");
    if (rc == VU_E_NOTFOUND) return VU_OK;
    if (rc) return rc;
    unsigned long long t; long long u;
    if (sscanf((const char *)p, "vcol-lease 1 %llu %32s %lld", &t, owner, &u) != 3) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: not a lease", file);
    else { *token = t; *until = u; }
    free(p);
    return rc;
}
enum { VU_TAKE, VU_RENEW, VU_DROP };
static int vu_lease_set(VuLease *l, int what, uint32_t ttl_ms, char *err, size_t errlen) {
    char *file = vu_join(l->path, ".lease"), owner[33], t[128];
    uint64_t token;
    int64_t until, now;
    W5Lock k;
    int rc = vu_lock(file, 5000, &k, err, errlen);
    if (rc) { free(file); return rc; }
    rc = vu_lease_get(file, &token, owner, &until, err, errlen);
    now = vu_now_ms();
    if (!rc && what == VU_TAKE) {
        if (strcmp(owner, "-") && until > now) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: somebody holds the lease for %lld ms more", l->path, (long long)(until - now));
        else l->token = token + 1;
    } else if (!rc && (token != l->token || strcmp(owner, l->owner))) rc = vu_fail(err, errlen, VU_E_FENCED, "%s: the lease was lost", l->path);
    if (!rc) {
        until = what == VU_DROP ? 0 : now + ttl_ms;
        int n = snprintf(t, sizeof t, "vcol-lease 1 %llu %s %lld\n", VU_U(l->token), what == VU_DROP ? "-" : l->owner, (long long)until);
        rc = vu_put_file(file, t, (uint64_t)n, VU_REPLACE, 1, err, errlen);
        if (!rc) l->until_ms = until;
    }
    vu_unlock(&k);
    free(file);
    return rc;
}
int vu_lease_take(const char *path, uint32_t ttl_ms, VuLease *l, char *err, size_t errlen) {
    VU_ERR;
    memset(l, 0, sizeof *l);
    uint8_t r[16];
    if (!path || !ttl_ms) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (v9_random_bytes(r, 16)) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    hex(r, 16, l->owner);
    l->path = vu_dup(path, strlen(path));
    int rc = vu_lease_set(l, VU_TAKE, ttl_ms, err, errlen);
    if (rc) { free(l->path); memset(l, 0, sizeof *l); }
    return rc;
}
int vu_lease_renew(VuLease *l, uint32_t ttl_ms, char *err, size_t errlen) { VU_ERR; return !l->path || !ttl_ms ? vu_fail(err, errlen, VU_E_ARG, "invalid argument") : vu_lease_set(l, VU_RENEW, ttl_ms, err, errlen); }
int vu_lease_check(const VuLease *l, char *err, size_t errlen) {
    VU_ERR;
    if (!l->path) return vu_fail(err, errlen, VU_E_FENCED, "there is no lease");
    char *file = vu_join(l->path, ".lease"), owner[33];
    uint64_t token;
    int64_t until;
    int rc = vu_lease_get(file, &token, owner, &until, err, errlen);
    free(file);
    if (!rc && (token != l->token || strcmp(owner, l->owner) || until <= vu_now_ms())) rc = vu_fail(err, errlen, VU_E_FENCED, "%s: the lease ran out or was lost", l->path);
    return rc;
}
void vu_lease_drop(VuLease *l) {
    char e[256];
    if (l->path) vu_lease_set(l, VU_DROP, 0, e, sizeof e);
    free(l->path);
    memset(l, 0, sizeof *l);
}

/* ================================================================ 5c. datasets */

static int vu_safe_path(const char *p) {                             /* below the folder, whatever a manifest or a caller says */
    if (!p || !*p || *p == '/' || strchr(p, '\\') || strchr(p, ':') || !wj_utf8((const uint8_t *)p, strlen(p))) return 0;
    if (!strncmp(p, "_vcol/", 6)) return 0;
    while (*p) {
        size_t l = strcspn(p, "/");
        if (!l || (l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.')) return 0;
        p += l;
        if (*p == '/' && !*++p) return 0;
    }
    return 1;
}
static char *vu_manifest(const char *dir, uint64_t snap) { char t[64]; snprintf(t, sizeof t, "_vcol/manifest-%020llu.json", VU_U(snap)); return vu_path(dir, t); }
static int vu_manifests(const char *dir, uint64_t **out, uint32_t *n, char *err, size_t errlen) {        /* the numbers of the states, rising */
    *out = NULL; *n = 0;
    char *d = vu_path(dir, "_vcol"), **nm;
    uint32_t m = 0;
    int rc = vu_names(d, &nm, &m, err, errlen);
    free(d);
    if (rc == VU_E_NOTFOUND) { V9Stat st; return v9_stat(dir, &st) ? VU_SYS(dir) : VU_OK; }
    if (rc) return rc;
    *out = (uint64_t *)edit_xmalloc(m * 8ull + 8);
    for (uint32_t k = 0; k < m; k++) {
        if (strlen(nm[k]) == 34 && !strncmp(nm[k], "manifest-", 9) && !strcmp(nm[k] + 29, ".json") && strspn(nm[k] + 9, "0123456789") == 20) (*out)[(*n)++] = strtoull(nm[k] + 9, NULL, 10);
        free(nm[k]);
    }
    free(nm);
    return VU_OK;
}
void vu_ds_close(VuDataset *d) {
    for (uint32_t k = 0; k < d->n; k++) free(d->f[k].path);
    for (uint32_t k = 0; k < d->nids; k++) free(d->ids[k]);
    free(d->f); free(d->ids); free(d->id_snapshot); free(d->dir); free(d->op);
    memset(d, 0, sizeof *d);
}
static int vu_ds_read(const char *dir, uint64_t snap, VuDataset *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    uint8_t *p; uint64_t n;
    char *file = vu_manifest(dir, snap);
    int rc = vu_get_file(file, 1ull << 30, &p, &n, err, errlen);
    if (rc) { free(file); return rc; }
    WJDoc d; wj_init(&d);
    int64_t root = wj_parse(&d, p, n), fs = vu_get(&d, root, "files"), is = vu_get(&d, root, "ids");
    int ok = root >= 0 && vu_get_int(&d, root, "vcol_dataset", 0) == 1 && vu_get_int(&d, root, "snapshot", -1) == (int64_t)snap && fs >= 0 && d.node[fs].t == WJ_ARR && is >= 0 && d.node[is].t == WJ_ARR;
    if (ok) {
        o->dir = vu_dup(dir, strlen(dir)); o->snapshot = snap; o->time_ms = vu_get_int(&d, root, "time_ms", 0);
        o->op = vu_get_str(&d, root, "op");
        if (!o->op) o->op = vu_dup("", 0);
        o->f = (VuRef *)edit_xcalloc(((size_t)d.node[fs].n + 1) * sizeof *o->f);
        uint64_t at = (uint64_t)fs + 1;
        for (uint32_t k = 0; ok && k < d.node[fs].n; k++, at = wj_next(&d, at)) {
            VuRef *f = &o->f[o->n];
            char *sha = vu_get_str(&d, (int64_t)at, "sha256");
            int64_t rows = vu_get_int(&d, (int64_t)at, "rows", -1), bytes = vu_get_int(&d, (int64_t)at, "bytes", -1);
            f->path = vu_get_str(&d, (int64_t)at, "path");
            o->n++;
            ok = vu_safe_path(f->path) && rows >= 0 && bytes >= 0 && (!sha || strlen(sha) == 64);
            f->rows = (uint64_t)rows; f->bytes = (uint64_t)bytes;
            if (ok && sha) memcpy(f->sha256, sha, 65);
            free(sha);
        }
        o->ids = (char **)edit_xcalloc(((size_t)d.node[is].n + 1) * sizeof *o->ids);
        o->id_snapshot = (uint64_t *)edit_xcalloc(((size_t)d.node[is].n + 1) * 8);
        at = (uint64_t)is + 1;
        for (uint32_t k = 0; ok && k < d.node[is].n; k++, at = wj_next(&d, at)) {
            o->id_snapshot[k] = (uint64_t)vu_get_int(&d, (int64_t)at, "snapshot", 0);
            o->ids[o->nids++] = vu_get_str(&d, (int64_t)at, "id");
            ok = o->ids[k] != NULL;
        }
    }
    wj_free(&d);
    free(p);
    if (!ok) { vu_ds_close(o); rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: not a manifest", file); }
    free(file);
    return rc;
}
int vu_ds_open(const char *dir, uint64_t snap, VuDataset *o, char *err, size_t errlen) {
    VU_ERR;
    memset(o, 0, sizeof *o);
    if (!dir) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (snap) return vu_ds_read(dir, snap, o, err, errlen);
    for (int k = 0;; k++) {
        uint64_t *s; uint32_t n;
        int rc = vu_manifests(dir, &s, &n, err, errlen);
        if (rc) return rc;
        snap = n ? s[n - 1] : 0;
        free(s);
        if (!snap) { o->dir = vu_dup(dir, strlen(dir)); o->op = vu_dup("", 0); return VU_OK; }
        rc = vu_ds_read(dir, snap, o, err, errlen);
        if (rc != VU_E_NOTFOUND || k == 20) return rc;               /* cleaned up in between: there is a newer one */
    }
}
static int64_t vu_ds_find(const VuDataset *d, const char *path) { for (uint32_t k = 0; k < d->n; k++) if (!strcmp(d->f[k].path, path)) return k; return -1; }
static int vu_ds_look(const char *dir, const VuRef *f, int digest, VuRef *out, VuSchema *s, char *err, size_t errlen) {
    char *full = vu_path(dir, f->path);
    int rc = vu_sync(full, err, errlen);                             /* a state must not name a file that a power cut can still take away */
    if (!rc && !(rc = vu_schema_read(full, s, err, errlen))) {
        rc = vu_count(full, &out->rows, err, errlen);
        out->bytes = vu_size(full);
        if (!rc && digest) rc = vu_digest(full, out->sha256, NULL, err, errlen);
    }
    if (!rc) { char *d = vu_dir_of(full); v9_fsync_dir(d); free(d); }
    free(full);
    return rc;
}
static int vu_same_columns(const VuSchema *a, const VuSchema *b) {
    if (a->n != b->n) return 0;
    for (uint32_t k = 0; k < a->n; k++) { int64_t j = vu_schema_find(b, a->f[k].name, a->f[k].name_len); if (j < 0 || !vu_same_type(&a->f[k], &b->f[j])) return 0; }
    return 1;
}
static void vu_ds_json(const VuDataset *d, const VuRef *add, uint32_t nadd, const uint8_t *gone, uint64_t snap, const char *op, const char *id, WJBuf *o) {
    vu_f(o, "{\"vcol_dataset\":1,\"snapshot\":%llu,\"time_ms\":%lld,\"op\":", VU_U(snap), (long long)vu_now_ms());
    vu_q(o, op ? op : "");
    vu_s(o, ",\"files\":[");
    int first = 1;
    for (uint32_t k = 0; k < d->n + nadd; k++) {
        const VuRef *f = k < d->n ? &d->f[k] : &add[k - d->n];
        if (k < d->n && gone[k]) continue;
        vu_s(o, first ? "\n{\"path\":" : ",\n{\"path\":"); vu_q(o, f->path);
        first = 0;
        vu_f(o, ",\"rows\":%llu,\"bytes\":%llu", VU_U(f->rows), VU_U(f->bytes));
        if (f->sha256[0]) { vu_s(o, ",\"sha256\":"); vu_q(o, f->sha256); }
        vu_s(o, "}");
    }
    vu_s(o, "],\"ids\":[");
    first = 1;
    for (uint32_t k = id && d->nids >= VU_KEEP_IDS ? d->nids - VU_KEEP_IDS + 1 : 0; k < d->nids + (id != NULL); k++) {
        vu_s(o, first ? "\n{\"id\":" : ",\n{\"id\":"); vu_q(o, k < d->nids ? d->ids[k] : id);
        first = 0;
        vu_f(o, ",\"snapshot\":%llu}", VU_U(k < d->nids ? d->id_snapshot[k] : snap));
    }
    vu_s(o, "]}\n");
}
int vu_ds_commit(const char *dir, const VuCommit *c, uint64_t *snapshot, char *err, size_t errlen) {
    VU_ERR;
    if (!dir || !c || (c->batch_id && !wj_utf8((const uint8_t *)c->batch_id, strlen(c->batch_id))) || (c->op && !wj_utf8((const uint8_t *)c->op, strlen(c->op)))) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (snapshot) *snapshot = 0;
    char *meta = vu_path(dir, "_vcol");
    VuRef *add = (VuRef *)edit_xcalloc(((size_t)c->nadd + 1) * sizeof *add);
    VuSchema all = {0};                                              /* the columns of the added files */
    int rc = vu_mkdirs(meta, err, errlen), known = 0;
    for (uint32_t k = 0; !rc && k < c->nremove; k++) for (uint32_t j = 0; j < k; j++) if (!strcmp(c->remove[k], c->remove[j])) rc = vu_fail(err, errlen, VU_E_ARG, "%s: it is removed twice", c->remove[k]);
    for (uint32_t k = 0; !rc && k < c->nadd; k++) {
        add[k].path = (char *)(uintptr_t)c->add[k];
        if (!vu_safe_path(add[k].path)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: a path has to stay below the folder", add[k].path ? add[k].path : "(null)");
        for (uint32_t j = 0; !rc && j < k; j++) if (!strcmp(add[j].path, add[k].path)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: it is added twice", add[k].path);
    }
    for (int try = 0; !rc; try++) {
        VuDataset d;
        if ((rc = vu_ds_open(dir, 0, &d, err, errlen))) break;
        uint8_t *gone = (uint8_t *)edit_xcalloc((size_t)d.n + 1);
        for (uint32_t k = 0; c->batch_id && k < d.nids && !rc; k++) if (!strcmp(d.ids[k], c->batch_id)) { if (snapshot) *snapshot = d.id_snapshot[k]; rc = 1; }
        if (!rc && c->if_snapshot && d.snapshot != c->if_snapshot) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: the newest state is %llu, not %llu", dir, VU_U(d.snapshot), VU_U(c->if_snapshot));
        for (uint32_t k = 0; !rc && k < c->nremove; k++) {
            int64_t j = vu_ds_find(&d, c->remove[k]);
            if (j < 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: the newest state does not have it", c->remove[k]);
            else gone[j] = 1;
        }
        for (uint32_t k = 0; !rc && k < c->nadd; k++) if (vu_ds_find(&d, add[k].path) >= 0) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it is in the dataset already", add[k].path);
        if (!rc && !known) {                                         /* once: the files do not change */
            for (uint32_t k = 0; !rc && k < c->nadd; k++) {
                VuSchema s = {0};
                rc = vu_ds_look(dir, &add[k], c->digest, &add[k], &s, err, errlen);
                if (!rc && !k) { all = s; continue; }
                if (!rc && !vu_same_columns(&all, &s)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: its columns are not those of %s", add[k].path, add[0].path);
                vu_schema_free(&s);
            }
            known = 1;
        }
        for (uint32_t k = 0; !rc && c->nadd && k < d.n; k++) {       /* any file that stays speaks for all */
            if (gone[k]) continue;
            VuSchema s = {0};
            char *full = vu_path(dir, d.f[k].path);
            rc = vu_schema_read(full, &s, err, errlen);
            if (!rc && !vu_same_columns(&all, &s)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: its columns are not those of %s", add[0].path, d.f[k].path);
            vu_schema_free(&s);
            free(full);
            break;
        }
        int won = 0;
        if (!rc) {
            WJBuf o = {0};
            uint64_t next = d.snapshot + 1;
            vu_ds_json(&d, add, c->nadd, gone, next, c->op, c->batch_id, &o);
            char *file = vu_manifest(dir, next);
            rc = vu_put_file(file, o.p, o.n, VU_CREATE, 0, err, errlen);      /* the name can be taken once only: that decides who was first */
            free(file); free(o.p);
            if (!rc) { won = 1; if (snapshot) *snapshot = next; }
            else if (rc == VU_E_EXISTS && try < 100) { rc = VU_OK; v9_sleep_ms(vu_backoff_ms((uint32_t)try, 2, 500)); }
            else if (rc == VU_E_EXISTS) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: others were faster 100 times", dir);
        }
        free(gone);
        vu_ds_close(&d);
        if (won) break;
    }
    vu_schema_free(&all);
    free(add); free(meta);
    return rc;
}
int vu_ds_compact(const char *dir, uint64_t target, const W5Write *w, uint32_t *merged, char *err, size_t errlen) {
    VU_ERR;
    if (merged) *merged = 0;
    VuDataset d;
    int rc = vu_ds_open(dir, 0, &d, err, errlen);
    if (rc) return rc;
    char **add = (char **)edit_xcalloc(((size_t)d.n + 1) * sizeof *add);
    const char **gone = (const char **)edit_xcalloc(((size_t)d.n + 1) * sizeof *gone);
    uint8_t *seen = (uint8_t *)edit_xcalloc((size_t)d.n + 1);
    uint32_t *at = (uint32_t *)edit_xcalloc(((size_t)d.n + 1) * 4), *grp = (uint32_t *)edit_xcalloc(((size_t)d.n + 1) * 4), na = 0, ng = 0;
    uint64_t *size = (uint64_t *)edit_xcalloc(((size_t)d.n + 1) * 8);
    VuWriteOpt wo = {.mode = VU_CREATE, .w = w};
    for (uint32_t k = 0; !rc && k < d.n; k++) {
        if (seen[k]) continue;
        const char *e = strrchr(d.f[k].path, '/');
        size_t l = e ? (size_t)(e - d.f[k].path) + 1 : 0;            /* the folder with its /: a partition stays a partition */
        uint32_t m = 0;
        for (uint32_t j = k; j < d.n; j++) if (!strncmp(d.f[j].path, d.f[k].path, l) && !strchr(d.f[j].path + l, '/')) { seen[j] = 1; at[m] = j; size[m++] = d.f[j].bytes; }
        vu_pack_plan(size, m, target, grp);
        for (uint32_t a = 0, b; !rc && a < m; a = b) {
            for (b = a + 1; b < m && grp[b] == grp[a]; b++) {}
            if (b - a < 2) continue;
            char tok[17], *folder = vu_dup(d.f[k].path, l), name[40];
            v9_token(tok);
            snprintf(name, sizeof name, "compact-%s.vcol", tok);
            add[na] = vu_join(folder, name);
            free(folder);
            char **src = (char **)edit_xcalloc((size_t)(b - a) * sizeof *src), *dst = vu_path(dir, add[na]);
            for (uint32_t q = a; q < b; q++) src[q - a] = vu_path(dir, d.f[at[q]].path);
            rc = vu_merge((const char *const *)src, b - a, dst, NULL, &wo, NULL, err, errlen);
            for (uint32_t q = a; q < b; q++) { free(src[q - a]); if (!rc) gone[ng++] = d.f[at[q]].path; }
            free(src); free(dst);
            if (rc) { free(add[na]); add[na] = NULL; } else na++;
        }
    }
    if (!rc && na) {
        VuCommit c = {.add = (const char *const *)add, .nadd = na, .remove = gone, .nremove = ng, .op = "compact"};
        rc = vu_ds_commit(dir, &c, NULL, err, errlen);
        if (!rc && merged) *merged = ng;
    }
    if (rc) for (uint32_t k = 0; k < na; k++) {                      /* they are ours, and no state names them, unless the commit failed after it was made */
        VuDataset now;
        char e2[256], *full = vu_path(dir, add[k]);
        if (!vu_ds_open(dir, 0, &now, e2, sizeof e2)) { if (vu_ds_find(&now, add[k]) < 0) v9_unlink(full); vu_ds_close(&now); }
        free(full);
    }
    for (uint32_t k = 0; k < na; k++) free(add[k]);
    free(add); free(gone); free(seen); free(at); free(grp); free(size);
    vu_ds_close(&d);
    return rc;
}
/* a temporary name of the library or of these utils: ...vcol.kind-hex or ...json.kind-hex, perhaps several, perhaps the lock of one */
static int vu_is_temp(const char *path) {
    const char *b = v9_base(path);
    size_t n = strlen(b);
    if (n > 5 && !strcmp(b + n - 5, ".lock")) n -= 5;
    size_t h = 0;
    while (h < n && strchr("0123456789abcdef", b[n - 1 - h])) h++;
    if (h != 12 && h != 16) return 0;
    n -= h;
    if (!n || b[--n] != '-') return 0;
    size_t a = 0;
    while (a < n && ((b[n - 1 - a] >= 'a' && b[n - 1 - a] <= 'z') || (b[n - 1 - a] >= '0' && b[n - 1 - a] <= '9'))) a++;
    if (!a || a == n || b[n - 1 - a] != '.') return 0;
    char *t = vu_dup(b, n);
    static const char *const kinds[] = {"stage", "stream", "new", "history", "segment", "colgrp", "tmp", "pass0", "pass1", "pass2"};
    int ok = 0;
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) ok |= !strcmp(t + n - a, kinds[k]);
    t[n - a] = 0;
    ok = ok && (strstr(t, ".vcol.") || strstr(t, ".json."));
    free(t);
    return ok;
}
static int vu_drop_file(const char *dir, const char *rel, int apply, char *err, size_t errlen) {
    if (!apply) return VU_OK;
    char *f = vu_path(dir, rel), *l = vu_join(f, ".lock");
    int rc = v9_unlink(f) && errno != ENOENT ? VU_SYS(f) : VU_OK;
    if (!rc) v9_unlink(l);                                           /* the files of a dataset never change: nobody waits on it */
    free(f); free(l);
    return rc;
}
int vu_ds_vacuum(const char *dir, uint32_t keep, int64_t min_age_ms, int apply, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    if (!dir || min_age_ms < 0) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!keep) keep = 1;                                             /* the newest state always stays */
    uint64_t *snap = NULL, bytes = 0, nfiles = 0, ntemp = 0, unknown = 0;
    uint32_t n = 0, drop = 0;
    int rc = vu_manifests(dir, &snap, &n, err, errlen);
    if (rc) return rc;
    int64_t now = vu_now_ms();
    VuDataset *d = (VuDataset *)edit_xcalloc(((size_t)n + 1) * sizeof *d);
    for (uint32_t k = 0; !rc && k < n; k++) rc = vu_ds_read(dir, snap[k], &d[k], err, errlen);      /* one that cannot be read may name files: then nothing is removed */
    while (!rc && drop + keep < n && now - d[drop + 1].time_ms > min_age_ms) drop++;                 /* its age counts from when the next one took its place */
    W5Map live, dead;
    w5map_init(&live); w5map_init(&dead);
    for (uint32_t k = drop; !rc && k < n; k++) for (uint32_t j = 0; j < d[k].n; j++) w5map_put(&live, (const uint8_t *)d[k].f[j].path, (uint32_t)strlen(d[k].f[j].path), NULL);
    for (uint32_t k = 0; !rc && k < drop; k++) for (uint32_t j = 0; !rc && j < d[k].n; j++) {
        const VuRef *f = &d[k].f[j];
        int added = 0;
        if (w5map_get(&live, (const uint8_t *)f->path, (uint32_t)strlen(f->path)) >= 0) continue;
        w5map_put(&dead, (const uint8_t *)f->path, (uint32_t)strlen(f->path), &added);
        if (!added) continue;
        char *full = vu_path(dir, f->path);
        if (vu_exists(full) == 1) { nfiles++; bytes += f->bytes; rc = vu_drop_file(dir, f->path, apply, err, errlen); }
        free(full);
    }
    VuFile *f = NULL;
    uint32_t nf = 0;
    if (!rc) rc = vu_list_as(dir, NULL, 1, &f, &nf, err, errlen);
    for (uint32_t k = 0; !rc && k < nf; k++) {
        size_t l = strlen(f[k].path);
        if (vu_is_temp(f[k].path)) {
            if (now - f[k].mtime_ms <= min_age_ms) continue;
            ntemp++; bytes += f[k].size;
            rc = vu_drop_file(dir, f[k].path, apply, err, errlen);
        } else if (l > 5 && !strcmp(f[k].path + l - 5, ".vcol") && w5map_get(&live, (const uint8_t *)f[k].path, (uint32_t)l) < 0 && w5map_get(&dead, (const uint8_t *)f[k].path, (uint32_t)l) < 0) unknown++;
    }
    vu_files_free(f, nf);
    for (uint32_t k = 0; !rc && apply && k < drop; k++) {            /* last, and the oldest first: what stops half way can be done again */
        char *m = vu_manifest(dir, snap[k]);
        if (v9_unlink(m) && errno != ENOENT) rc = VU_SYS(m);
        free(m);
    }
    if (!rc && out) vu_f(out, "{\"snapshots\":%u,\"files\":%llu,\"temporary\":%llu,\"unknown\":%llu,\"bytes\":%llu}", drop, VU_U(nfiles), VU_U(ntemp), VU_U(unknown), VU_U(bytes));
    w5map_free(&live); w5map_free(&dead);
    for (uint32_t k = 0; k < n; k++) vu_ds_close(&d[k]);
    free(d); free(snap);
    return rc;
}

/* ================================================================ 7. memory and transport */

int vu_map(const char *path, int flags, VuMap *m, char *err, size_t errlen) {
    VU_ERR;
    memset(m, 0, sizeof *m);
    if (flags & VU_MAP_COPY) {
        uint8_t *p;
        int rc = vu_get_file(path, SIZE_MAX - 1, &p, &m->n, err, errlen);
        m->p = p; m->copied = !rc;
        return rc;
    }
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    V9Stat st;
    int rc = v9_fstat(fd, &st) ? VU_SYS(path) : VU_OK;
    if (!rc && !st.st_size) m->p = (const uint8_t *)"";
    else if (!rc) {
        void *p = v9_mmap_ro(fd, 0, (size_t)st.st_size);
        if (!p) { p = map_copy(fd, (uint64_t)st.st_size); m->copied = p != NULL; }
        if (!p) rc = VU_SYS(path);
        else { m->p = (const uint8_t *)p; m->n = (uint64_t)st.st_size; if ((flags & VU_MAP_WILLNEED) && !m->copied) v9_willneed(p, (size_t)m->n); }
    }
    v9_close_fd(fd);
    return rc;
}
void vu_unmap(VuMap *m) {
    if (m->copied) free((void *)(uintptr_t)m->p);
    else if (m->n) v9_munmap((void *)(uintptr_t)m->p, (size_t)m->n);
    memset(m, 0, sizeof *m);
}

void *vu_arena_get(VuArena *a, uint64_t n) {
    if (n > SIZE_MAX / 2) return NULL;
    n = (n + 63) & ~(uint64_t)63;
    if (!a->n || a->size[a->n - 1] - a->used < n) {
        uint64_t size = a->block_bytes ? a->block_bytes : 1u << 20;
        if (size < n) size = n;
        size = (size + 63) & ~(uint64_t)63;
        uint8_t **b = (uint8_t **)realloc(a->block, ((size_t)a->n + 1) * sizeof *b);
        if (!b) return NULL;
        a->block = b;
        uint64_t *s = (uint64_t *)realloc(a->size, ((size_t)a->n + 1) * sizeof *s);
        if (!s) return NULL;
        a->size = s;
        if (!(b[a->n] = (uint8_t *)malloc((size_t)size + 63))) return NULL;
        s[a->n++] = size;
        a->used = 0;
    }
    uint8_t *p = (uint8_t *)(((uintptr_t)a->block[a->n - 1] + 63) & ~(uintptr_t)63) + a->used;
    a->used += n;
    return p;
}
void vu_arena_reset(VuArena *a) {
    while (a->n > 1) free(a->block[--a->n]);
    a->used = 0;
}
void vu_arena_free(VuArena *a) {
    while (a->n) free(a->block[--a->n]);
    free(a->block); free(a->size);
    a->block = NULL; a->size = NULL; a->used = 0;
}

static int vu_cmp_range(const void *a, const void *b) {
    const W5Range *x = (const W5Range *)a, *y = (const W5Range *)b;
    return x->start != y->start ? (x->start < y->start ? -1 : 1) : (x->count > y->count) - (x->count < y->count);
}
uint32_t vu_ranges_join(W5Range *r, uint32_t n, uint64_t gap, uint64_t max) {
    uint32_t m = 0;
    if (n) qsort(r, n, sizeof *r, vu_cmp_range);
    for (uint32_t k = 0; k < n; k++) {
        if (m) {
            W5Range *g = &r[m - 1];
            uint64_t end = g->start + g->count, e = r[k].start + r[k].count;
            if (e < end) e = end;
            if ((r[k].start <= end || r[k].start - end <= gap) && (e == end || !max || e - g->start <= max)) { g->count = e - g->start; continue; }
        }
        r[m++] = r[k];
    }
    return m;
}
static int vu_io_all(const W5IO *io, uint8_t *p, uint64_t n, uint64_t at, char *err, size_t errlen) {
    while (n) {
        errno = 0;
        int64_t k = io->pread(io->ctx, p, n > 1u << 30 ? 1u << 30 : (size_t)n, at);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) return vu_fail(err, errlen, errno ? vu_classify(errno, NULL) : VU_E_IO, "reading at %llu failed%s%s", VU_U(at), errno ? ": " : "", errno ? strerror(errno) : "");
        if (!k) return vu_fail(err, errlen, VU_E_CORRUPT, "truncated: nothing at %llu", VU_U(at));
        p += k; n -= (uint64_t)k; at += (uint64_t)k;
    }
    return VU_OK;
}
int vu_ranges_read(const W5IO *io, const W5Range *r, uint32_t n, uint64_t gap, uint64_t max, const uint8_t **out, W5Keep *keep, char *err, size_t errlen) {
    VU_ERR;
    if (!io || !io->pread || (n && (!r || !out)) || !keep) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    uint64_t size = io->size ? io->size(io->ctx) : UINT64_MAX;
    for (uint32_t k = 0; k < n; k++) if (r[k].start > size || r[k].count > size - r[k].start) return vu_fail(err, errlen, VU_E_ARG, "range %u is outside the file", k);
    W5Range *g = (W5Range *)edit_xmalloc(((size_t)n + 1) * sizeof *g);
    if (n) memcpy(g, r, n * sizeof *g);
    uint32_t m = vu_ranges_join(g, n, gap, max);
    uint8_t **p = (uint8_t **)edit_xcalloc(((size_t)m + 1) * sizeof *p);
    int rc = VU_OK;
    for (uint32_t k = 0; !rc && k < m; k++) {
        if (g[k].count >= SIZE_MAX || !(p[k] = (uint8_t *)malloc((size_t)g[k].count + 1))) rc = vu_fail(err, errlen, VU_E_FULL, "out of memory");
        else { edit_kept(keep, p[k]); rc = vu_io_all(io, p[k], g[k].count, g[k].start, err, errlen); }
    }
    for (uint32_t k = 0; !rc && k < n; k++) {                        /* the last joined range that starts at or before it */
        uint32_t lo = 0, hi = m;
        while (hi - lo > 1) { uint32_t mid = lo + (hi - lo) / 2; if (g[mid].start <= r[k].start) lo = mid; else hi = mid; }
        out[k] = p[lo] + (r[k].start - g[lo].start);
    }
    free(g); free(p);
    return rc;
}

typedef struct { int fd; uint64_t size; } VuIoFile;
static int64_t vu_file_pread(void *c, void *p, size_t n, uint64_t at) { return v9_pread(((VuIoFile *)c)->fd, p, n, at); }
static uint64_t vu_file_size(void *c) { return ((VuIoFile *)c)->size; }
static void vu_file_close(void *c) { v9_close_fd(((VuIoFile *)c)->fd); free(c); }
int vu_io_file(const char *path, W5IO *out, char *err, size_t errlen) {
    VU_ERR;
    memset(out, 0, sizeof *out);
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(path);
    V9Stat st;
    if (v9_fstat(fd, &st)) { int rc = VU_SYS(path); v9_close_fd(fd); return rc; }
    VuIoFile *c = (VuIoFile *)edit_xcalloc(sizeof *c);
    c->fd = fd; c->size = (uint64_t)st.st_size;
    *out = (W5IO){.pread = vu_file_pread, .size = vu_file_size, .close = vu_file_close, .ctx = c};
    return VU_OK;
}
#define VU_WAYS 8                /* a block may be in one of 8 places */
typedef struct { W5IO in; uint64_t size, clock, *tag, *used; uint32_t block, sets, ahead; uint8_t *data; pthread_mutex_t mu; } VuIoCache;      /* tag: block number + 1 */
static int64_t vu_cache_pread(void *ctx, void *buf, size_t n, uint64_t at) {
    VuIoCache *c = (VuIoCache *)ctx;
    uint8_t *out = (uint8_t *)buf;
    if (at >= c->size) return 0;
    if (n > c->size - at) n = (size_t)(c->size - at);
    if (n > INT32_MAX) n = INT32_MAX;
    size_t done = 0;
    char e[128];
    while (done < n) {
        uint64_t b = (at + done) / c->block, in = (at + done) % c->block, want = c->block - in;
        if (want > n - done) want = n - done;
        int hit = 0;
        VCOL_LOCK(&c->mu, "cache");
        uint64_t s = b % c->sets * VU_WAYS;
        for (uint64_t k = s; k < s + VU_WAYS && !hit; k++) if (c->tag[k] == b + 1) { memcpy(out + done, c->data + k * c->block + in, (size_t)want); c->used[k] = ++c->clock; hit = 1; }
        VCOL_UNLOCK(&c->mu);
        if (hit) { done += (size_t)want; continue; }
        uint64_t rest = n - done, start = b * c->block, len = (uint64_t)c->block * (1 + (uint64_t)c->ahead);
        if (rest >= len) { if (vu_io_all(&c->in, out + done, rest, at + done, e, sizeof e)) { if (!errno) errno = EIO; return -1; } return (int64_t)n; }      /* large: straight through */
        if (len < in + rest) len = in + rest;
        if (len > c->size - start) len = c->size - start;
        uint8_t *t = (uint8_t *)malloc((size_t)len + 1);             /* read without the lock: others go on meanwhile */
        if (!t) { errno = ENOMEM; return -1; }
        if (vu_io_all(&c->in, t, len, start, e, sizeof e)) { free(t); if (!errno) errno = EIO; return -1; }
        VCOL_LOCK(&c->mu, "cache");
        for (uint64_t o = 0; o < len; o += c->block) {
            uint64_t l = len - o < c->block ? len - o : c->block, q = b + o / c->block, old;
            if (l < c->block && start + o + l != c->size) break;     /* a part of a block is not kept, unless it is the end */
            s = old = q % c->sets * VU_WAYS;
            int there = 0;
            for (uint64_t k = s; k < s + VU_WAYS; k++) { if (c->tag[k] == q + 1) there = 1; if (c->used[k] < c->used[old]) old = k; }
            if (there) continue;
            memcpy(c->data + old * c->block, t + o, (size_t)l);
            c->tag[old] = q + 1; c->used[old] = ++c->clock;
        }
        VCOL_UNLOCK(&c->mu);
        memcpy(out + done, t + in, (size_t)rest);
        free(t);
        done = n;
    }
    return (int64_t)n;
}
static uint64_t vu_cache_size(void *c) { return ((VuIoCache *)c)->size; }
static void vu_cache_close(void *ctx) {
    VuIoCache *c = (VuIoCache *)ctx;
    if (c->in.close) c->in.close(c->in.ctx);
    pthread_mutex_destroy(&c->mu);
    free(c->tag); free(c->used); free(c->data); free(c);
}
int vu_io_cached(const W5IO *in, uint32_t block, uint32_t nblocks, uint32_t ahead, W5IO *out, char *err, size_t errlen) {
    VU_ERR;
    if (!in || !in->pread || !in->size || !out || !block || !nblocks) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VuIoCache *c = (VuIoCache *)edit_xcalloc(sizeof *c);
    c->in = *in; c->size = in->size(in->ctx); c->block = block; c->ahead = ahead;
    c->sets = (nblocks - 1) / VU_WAYS + 1;
    size_t all = (size_t)c->sets * VU_WAYS;
    c->tag = (uint64_t *)calloc(all, 8); c->used = (uint64_t *)calloc(all, 8);
    c->data = all > SIZE_MAX / block ? NULL : (uint8_t *)malloc(all * block);
    if (!c->tag || !c->used || !c->data) { free(c->tag); free(c->used); free(c->data); free(c); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
    pthread_mutex_init(&c->mu, NULL);
    *out = (W5IO){.pread = vu_cache_pread, .size = vu_cache_size, .close = vu_cache_close, .ctx = c};
    return VU_OK;
}

/* ---- frames */
static void vu_frame_head(uint8_t h[VU_FRAME_HEAD], int kind, const uint8_t *p, uint64_t n) {
    memset(h, 0, VU_FRAME_HEAD);
    memcpy(h, "VUF1", 4); h[4] = (uint8_t)kind;
    memcpy(h + 8, &n, 8);
    uint32_t c = crc32_of(p, n);
    memcpy(h + 16, &c, 4);
    c = crc32_of(h, 20);
    memcpy(h + 20, &c, 4);
}
void vu_frame_put(WJBuf *o, int kind, const void *p, uint64_t n) {
    uint8_t h[VU_FRAME_HEAD];
    vu_frame_head(h, kind, n ? (const uint8_t *)p : (const uint8_t *)"", n);
    wjb_put(o, h, sizeof h);
    if (n) wjb_put(o, p, n);
}
int64_t vu_frame_get(const uint8_t *p, uint64_t n, uint64_t max, VuFrame *f) {
    memset(f, 0, sizeof *f);
    if (memcmp(p, "VUF1", (size_t)(n < 4 ? n : 4))) return VU_E_CORRUPT;
    if (n < VU_FRAME_HEAD) return 0;
    uint32_t cp, ch;
    uint64_t len;
    memcpy(&len, p + 8, 8); memcpy(&cp, p + 16, 4); memcpy(&ch, p + 20, 4);
    if (ch != crc32_of(p, 20) || p[5] || p[6] || p[7]) return VU_E_CORRUPT;      /* before the length is believed */
    if (len > (max ? max : 1ull << 30) || len > (uint64_t)INT64_MAX - VU_FRAME_HEAD) return VU_E_LIMIT;
    if (n - VU_FRAME_HEAD < len) return 0;
    if (cp != crc32_of(p + VU_FRAME_HEAD, len)) return VU_E_CORRUPT;
    f->kind = p[4]; f->p = p + VU_FRAME_HEAD; f->n = len;
    return (int64_t)(len + VU_FRAME_HEAD);
}
int vu_batch_frame(const VuBatch *b, int level, WJBuf *o, char *err, size_t errlen) {
    VU_ERR;
    uint8_t *p; uint64_t n;
    if (!b || !b->n) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (mem_image(b->in, b->n, level, &p, &n, err, errlen)) return vu_classify(0, err);
    vu_frame_put(o, VU_FRAME_BATCH, p, n);
    free(p);
    return VU_OK;
}
int vu_frame_batch(const VuFrame *f, VuBatch *b, char *err, size_t errlen) {
    VU_ERR;
    memset(b, 0, sizeof *b);
    if (f->kind != VU_FRAME_BATCH) return vu_fail(err, errlen, VU_E_ARG, "this frame holds no batch");
    VuArena a = {.block_bytes = f->n + 64};
    uint8_t *p = (uint8_t *)vu_arena_get(&a, f->n);                  /* aligned, as in a file that is mapped */
    if (!p) { vu_arena_free(&a); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
    memcpy(p, f->p, (size_t)f->n);
    int rc = VU_OK;
    W5R *r = w5r_open_buf(p, f->n, 2, err, errlen);
    if (!r) rc = vu_classify(0, err);
    else {
        b->n = w5r_ncols(r); b->rows = w5r_rows(r);
        b->in = (W5In *)edit_kept(&b->keep, edit_xcalloc(((size_t)b->n + 1) * sizeof *b->in));
        for (uint32_t c = 0; !rc && c < b->n; c++) {
            W5Val v = {0};
            RawYaml y = {0};
            if (w5r_values(r, c, 0, b->rows, &v, err, errlen) || val_in(r, c, &v, &b->in[c], &b->keep, err, errlen)) rc = vu_classify(0, err);
            w5v_free(&v);
            if (!rc && nested_type(w5r_dtype(r, c))) {
                const W5In was = b->in[c];
                if (native_rows(r, w5r_named(r, c), 0, b->rows, &b->in[c], &b->keep, err, errlen)) rc = vu_classify(0, err);
                b->in[c].name = was.name; b->in[c].name_len = was.name_len; b->in[c].text = was.text; b->in[c].text_ends = was.text_ends;
            }
            if (rc || !b->in[c].yaml || b->in[c].kind != W5I_DOCS || !b->rows) continue;
            if (raw_yaml_open(r, c, &y, err, errlen) < 0) rc = vu_classify(0, err);
            else if (y.raw) {                                        /* YAML kept word for word, as yaml_in does for files */
                conv_Buf t = {0};
                uint64_t *ends = (uint64_t *)kalloc(&b->keep, (size_t)b->rows * 8 + 8);
                for (uint64_t q = 0; q < b->rows; q++) {
                    const uint8_t *s; uint64_t l;
                    if (!raw_yaml_row(&y, q, &s, &l)) { uint64_t from = q ? b->in[c].ends[q - 1] : 0; s = b->in[c].bytes + from; l = b->in[c].ends[q] - from; }
                    conv_put(&t, s, l);
                    ends[q] = t.n;
                }
                b->in[c].bytes = (const uint8_t *)edit_kept(&b->keep, t.p ? t.p : (uint8_t *)edit_xmalloc(1)); b->in[c].ends = ends; b->in[c].lossless_yaml = 1;
            }
            free(y.keep);
        }
        w5r_close(r);
    }
    vu_arena_free(&a);
    if (rc) vu_batch_free(b);
    return rc;
}

/* ================================================================ 8. masking, personal data, ages */

static int vu_hmac(const VuMask *m, const uint8_t *p, uint64_t n, WJBuf *t, uint8_t out[32]) {
    uint8_t k[64] = {0}, in[32];
    if (m->key_len > 64) { if (sign_hash(m->key, m->key_len, k)) return -1; } else memcpy(k, m->key, (size_t)m->key_len);
    t->n = 0;
    for (int j = 0; j < 64; j++) k[j] ^= 0x36;
    wjb_put(t, k, 64); if (n) wjb_put(t, p, n);
    if (sign_hash(t->p, t->n, in)) return -1;
    t->n = 0;
    for (int j = 0; j < 64; j++) k[j] ^= 0x36 ^ 0x5C;
    wjb_put(t, k, 64); wjb_put(t, in, 32);
    return sign_hash(t->p, t->n, out);
}
/* no value and nothing left of the old ones, not even below the null marks */
static int vu_wipe(W5In *c, W5Keep *k, char *err, size_t errlen) {
    uint64_t n = c->rows;
    uint8_t *z = (uint8_t *)edit_kept(k, edit_xcalloc((size_t)n * 8 + 8));
    c->valid = (const uint8_t *)edit_kept(k, edit_xcalloc((size_t)n + 1));
    switch (c->kind) {
    case W5I_NUMBERS: case W5I_DECIMAL: c->values = z; return VU_OK;
    case W5I_DATETIME: { int64_t *t = (int64_t *)(void *)z; for (uint64_t r = 0; r < n; r++) t[r] = INT64_MIN; c->values = z; c->valid = NULL; return VU_OK; }
    case W5I_CHAR: case W5I_ENUM: c->codes = (const uint32_t *)(void *)z; return VU_OK;      /* the names of an enum are its type, not its values */
    case W5I_BYTES: if (c->nw) c->values = edit_kept(k, edit_xcalloc((size_t)n * (size_t)c->nw + 8)); else { c->bytes = z; c->ends = (const uint64_t *)(void *)z; } return VU_OK;
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: {
        W5In *f = (W5In *)kdup(k, c->field, c->nfield * sizeof *f);
        for (uint32_t q = 0; q < c->nfield; q++) { int rc = vu_wipe(&f[q], k, err, errlen); if (rc) return rc; if (c->kind != W5I_STRUCT) f[q].valid = NULL; }
        c->field = f; c->text = NULL; c->text_ends = NULL;
        return VU_OK;
    }
    case W5I_LABELS: c->codes = (const uint32_t *)(void *)z; c->lbytes = z; c->lends = (const uint64_t *)edit_kept(k, edit_xcalloc(8)); c->nlevels = 1; return VU_OK;      /* one name: "" */
    case W5I_ARRAY: {
        if (!c->arr.shape) { c->arr.data = z; c->arr.shapes = (const uint32_t *)edit_kept(k, edit_xcalloc((size_t)n * c->arr.ndim * 4 + 8)); return VU_OK; }
        uint64_t b = n * (uint64_t)c->arr.ew;
        for (uint32_t j = 0; j < c->arr.ndim; j++) b *= c->arr.shape[j];
        c->arr.data = edit_kept(k, edit_xcalloc((size_t)b + 8));
        return VU_OK;
    }
    case W5I_CLIPS: return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%.*s': clips cannot be masked, leave the column out", (int)c->name_len, c->name);
    default: c->bytes = z; c->ends = (const uint64_t *)(void *)z; c->types = NULL; c->types_len = 0; return VU_OK;
    }
}
int vu_mask(VuBatch *b, const VuMask *m, uint32_t n, char *err, size_t errlen) {
    VU_ERR;
    for (uint32_t k = 0; k < n; k++) {                               /* everything is looked at before anything is changed */
        int64_t j = m[k].col ? vu_find_in(b, m[k].col, strlen(m[k].col)) : -1;
        if (j < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "no column '%s' to mask", m[k].col ? m[k].col : "(null)");
        if (m[k].how < VU_MASK_NULL || m[k].how > VU_MASK_HASH) return vu_fail(err, errlen, VU_E_ARG, "unknown mask");
        if (m[k].how == VU_MASK_HASH && (!m[k].key || !m[k].key_len)) return vu_fail(err, errlen, VU_E_ARG, "column '%s': a hash needs a key", m[k].col);
        if (b->in[j].kind == W5I_CLIPS || (b->in[j].kind == W5I_FILES && m[k].how == VU_MASK_LAST)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%s' cannot be masked this way", m[k].col);
    }
    for (uint32_t k = 0; k < n; k++) {
        W5In *c = &b->in[vu_find_in(b, m[k].col, strlen(m[k].col))];
        if (m[k].how == VU_MASK_NULL) { int rc = vu_wipe(c, &b->keep, err, errlen); if (rc) return rc; continue; }
        VuField f = {.name = (char *)(uintptr_t)c->name, .name_len = c->name_len, .type = "text"};
        VuBuild q = {0};
        WJBuf t = {0}, h = {0};
        int rc = VU_OK;
        for (uint64_t r = 0; !rc && r < c->rows; r++) {
            const uint8_t *p; uint64_t l;
            if (vu_null(c, r)) { vu_build_null(&q, &f); continue; }
            if (m[k].how == VU_MASK_FIXED) { vu_build_put(&q, &f, (const uint8_t *)"***", 3); continue; }
            if (vu_cell_text(c, r, &t, &p, &l)) { rc = vu_fail(err, errlen, VU_E_DATA, "column '%s': a value cannot be read as text", m[k].col); break; }
            if (m[k].how == VU_MASK_HASH) {
                uint8_t d[32];
                char x[65];
                if (vu_hmac(&m[k], p, l, &h, d)) { rc = vu_fail(err, errlen, VU_E_OTHER, "SHA-256 is not available"); break; }
                hex(d, 16, x);
                vu_build_put(&q, &f, (const uint8_t *)x, 32);
            } else {
                uint64_t chars = 0, at = 0;
                for (uint64_t j = 0; j < l; j++) chars += (p[j] & 0xC0) != 0x80;
                uint64_t stars = chars > m[k].keep ? chars - m[k].keep : chars;
                h.n = 0;
                for (uint64_t j = 0; j < stars; j++) { wjb_put(&h, "*", 1); at++; while (at < l && (p[at] & 0xC0) == 0x80) at++; }
                if (l > at) wjb_put(&h, p + at, l - at);
                if (vu_build_put(&q, &f, h.n ? h.p : (const uint8_t *)"", h.n)) rc = vu_fail(err, errlen, VU_E_DATA, "column '%s': a text is not UTF-8", m[k].col);
            }
        }
        free(t.p); free(h.p);
        if (rc) { vu_build_free(&q); return rc; }
        W5In o;
        vu_build_done(&q, &f, &o, &b->keep);
        *c = o;
    }
    return VU_OK;
}

const char *vu_pii_name(int p) {
    static const char *const t[] = {"none", "email", "phone", "card", "ip", "id", "name", "address", "birth"};
    return p < 0 || p > VU_PII_BIRTH ? "none" : t[p];
}
static int vu_pii_text(const uint8_t *p, uint64_t n) {
    uint64_t digits = 0, marks = 0, other = 0, at = 0, ats = 0, dots = 0, plus = 0;
    if (!n || n > 320) return VU_PII_NONE;
    for (uint64_t k = 0; k < n; k++) {
        uint8_t c = p[k];
        if (c >= '0' && c <= '9') digits++;
        else if (c == '-' || c == ' ' || c == '(' || c == ')' || c == '.') { marks++; if (c == '.') dots++; if (c == ' ') other += ats > 0; }
        else if (c == '+' && !k) plus = 1;
        else { other++; if (c == '@') { ats++; at = k; } }
    }
    if (ats == 1 && at && !memchr(p, ' ', (size_t)n)) { const void *d = memchr(p + at + 1, '.', (size_t)(n - at - 1)); if (d && (const uint8_t *)d > p + at + 1 && p[n - 1] != '.') return VU_PII_EMAIL; }
    if (other) return VU_PII_NONE;
    if (dots == 3 && marks == 3 && !plus) {
        int part = 0, len = 0, ok = 1;
        for (uint64_t k = 0; k <= n && ok; k++) { if (k == n || p[k] == '.') { ok = len && len < 4 && part < 256; part = len = 0; } else { part = part * 10 + p[k] - '0'; len++; if (len > 3) ok = 0; } }
        if (ok) return VU_PII_IP;
    }
    if (digits >= 13 && digits <= 19 && !plus && !dots) {            /* the check digit of card numbers */
        int sum = 0, twice = 0;
        for (uint64_t k = n; k-- > 0;) if (p[k] >= '0' && p[k] <= '9') { int d = p[k] - '0'; if (twice && (d *= 2) > 9) d -= 9; sum += d; twice = !twice; }
        if (sum % 10 == 0 && sum) return VU_PII_CARD;
    }
    if (digits == 9 && n == 11 && p[3] == '-' && p[6] == '-') return VU_PII_ID;
    if (digits >= 8 && digits <= 15 && (plus || marks - dots >= 1) && date_unit(p, n) < 0) return VU_PII_PHONE;
    return VU_PII_NONE;
}
int vu_pii_guess(const W5In *c) {
    static const struct { const char *t; int pii; } words[] = {      /* whole words between _ */
        {"_email_", VU_PII_EMAIL}, {"_e_mail_", VU_PII_EMAIL}, {"_mail_", VU_PII_EMAIL}, {"_phone_", VU_PII_PHONE}, {"_mobile_", VU_PII_PHONE}, {"_tel_", VU_PII_PHONE}, {"_telephone_", VU_PII_PHONE},
        {"_fax_", VU_PII_PHONE}, {"_card_number_", VU_PII_CARD}, {"_credit_card_", VU_PII_CARD}, {"_iban_", VU_PII_CARD}, {"_cc_num_", VU_PII_CARD}, {"_ip_", VU_PII_IP}, {"_ssn_", VU_PII_ID},
        {"_passport_", VU_PII_ID}, {"_national_id_", VU_PII_ID}, {"_tax_id_", VU_PII_ID}, {"_aadhaar_", VU_PII_ID}, {"_social_security_", VU_PII_ID}, {"_driver_license_", VU_PII_ID}, {"_first_name_", VU_PII_NAME},
        {"_last_name_", VU_PII_NAME}, {"_full_name_", VU_PII_NAME}, {"_firstname_", VU_PII_NAME}, {"_lastname_", VU_PII_NAME}, {"_surname_", VU_PII_NAME}, {"_user_name_", VU_PII_NAME},
        {"_username_", VU_PII_NAME}, {"_customer_name_", VU_PII_NAME}, {"_address_", VU_PII_ADDRESS}, {"_street_", VU_PII_ADDRESS}, {"_zip_", VU_PII_ADDRESS}, {"_postal_code_", VU_PII_ADDRESS},
        {"_postcode_", VU_PII_ADDRESS}, {"_dob_", VU_PII_BIRTH}, {"_birth_", VU_PII_BIRTH}, {"_birthday_", VU_PII_BIRTH}, {"_birthdate_", VU_PII_BIRTH}
    };
    char w[260] = "_";
    size_t m = 1;
    for (uint32_t k = 0; k < c->name_len && m < sizeof w - 3; k++) {
        uint8_t x = c->name[k];
        int up = x >= 'A' && x <= 'Z', before = k && c->name[k - 1] >= 'a' && c->name[k - 1] <= 'z';
        if (up && before) w[m++] = '_';                              /* firstName */
        w[m++] = up ? (char)(x + 32) : (x >= 'a' && x <= 'z') || (x >= '0' && x <= '9') || x >= 128 ? (char)x : '_';
    }
    w[m++] = '_'; w[m] = 0;
    if (c->kind == W5I_EMAIL) return VU_PII_EMAIL;
    if (c->kind == W5I_PHONE) return VU_PII_PHONE;
    for (size_t k = 0; k < sizeof words / sizeof *words; k++) if (strstr(w, words[k].t)) return words[k].pii;
    if (c->kind != W5I_TEXT && c->kind != W5I_LABELS) return VU_PII_NONE;
    uint32_t hits[VU_PII_BIRTH + 1] = {0}, seen = 0;
    for (uint64_t k = 0; k < 200 && k < c->rows; k++) {
        uint64_t r = c->rows <= 200 ? k : (uint64_t)((double)k / 200 * (double)c->rows), l;
        const uint8_t *p;
        if (vu_null(c, r) || vu_cell_text(c, r, NULL, &p, &l)) continue;      /* text and labels need no buffer */
        seen++; hits[vu_pii_text(p, l)]++;
    }
    for (int k = 1; k <= VU_PII_BIRTH; k++) if (hits[k] && hits[k] * 5 >= seen * 3) return k;
    return VU_PII_NONE;
}
uint32_t vu_schema_tag(VuSchema *s, const VuBatch *b) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < s->n; k++) {
        int64_t j = s->f[k].pii ? -1 : vu_find_in(b, s->f[k].name, s->f[k].name_len);
        if (j >= 0 && (s->f[k].pii = vu_pii_guess(&b->in[j]))) n++;
    }
    return n;
}
int vu_lifecycle(const char *dir, const VuRule *rules, uint32_t n, int64_t now, VuRuleFn fn, void *ctx, char *err, size_t errlen) {
    VU_ERR;
    if (!dir || !fn || (n && !rules)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VuFile *f;
    uint32_t m;
    int rc = vu_list(dir, NULL, &f, &m, err, errlen);
    if (rc) return rc;
    if (!now) now = vu_now_ms();
    for (uint32_t k = 0; !rc && k < m; k++) {
        const VuRule *best = NULL;
        for (uint32_t q = 0; q < n; q++)
            if (now - f[k].mtime_ms >= rules[q].after_ms && (!best || rules[q].after_ms > best->after_ms) && (!rules[q].pattern || vu_match(rules[q].pattern, f[k].path))) best = &rules[q];
        if (best && fn(ctx, dir, &f[k], best->action)) rc = vu_fail(err, errlen, VU_E_OTHER, "%s: stopped by the caller at '%s'", f[k].path, best->action ? best->action : "");
    }
    vu_files_free(f, m);
    return rc;
}
#undef VU_NO_PART
#undef VU_WAYS
#endif
