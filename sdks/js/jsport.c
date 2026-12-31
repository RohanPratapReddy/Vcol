/* jsport.c: the module vcol.node, compiled by binding.gyp beside tsport.c. See jsport.h. index.js is the only caller: it checks what people pass, this file checks what would
 * make C read or write where it must not. */
#include "jsport.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- memory of one call: goes all at once */

typedef struct JsBlock { struct JsBlock *next; } JsBlock;
typedef struct { JsBlock *b; uint64_t n; W5Keep keep; } JsMem;      /* keep: what the library makes for a column */
static void *js_get(JsMem *m, uint64_t n, uint64_t each) {           /* zeroed, never NULL, with 8 bytes to spare */
    JsBlock *b = each && n > (SIZE_MAX - 64) / each ? NULL : (JsBlock *)calloc(1, (size_t)(n * each) + 24);
    if (!b) napi_fatal_error("vcol", NAPI_AUTO_LENGTH, "out of memory", NAPI_AUTO_LENGTH);      /* as the library does itself */
    b->next = m->b; m->b = b; m->n += n * each + 24;
    return (uint8_t *)b + 16;
}
static void js_mem_free(JsMem *m) { for (JsBlock *b = m->b, *n; b; b = n) { n = b->next; free(b); } m->b = NULL; w5b_keep_free(&m->keep); memset(&m->keep, 0, sizeof m->keep); }

/* ---------------------------------------------------------------- handles */

enum { JS_TABLE = 1, JS_SCAN, JS_VALUE, JS_WRITER, JS_DB, JS_ROWS, JS_KEYS, JS_CONN };
typedef struct JsHandle {
    int kind, refs, kids, busy, closed, waits;   /* refs: JavaScript, every call that runs, every kid. All of it is only touched in the thread of JavaScript */
    void *p;
    struct JsHandle *up;                         /* what it reads from: a table, a database, Keys */
    struct JsHandle *later, *next;               /* of a table: scans and values that were closed while a call used the table */
    JsMem mem;                                   /* a writer: what its options point to */
    uint64_t *made;
    uint32_t *cols, nc;                          /* a scan */
} JsHandle;

static void js_drop(JsHandle *h);
/* closes what is behind a handle, once nothing reads from it any more */
static void js_shut(JsHandle *h) {
    char err[256];
    void *p = h->p;
    if (!h->closed || h->kids || h->busy || !p) return;
    h->p = NULL;
    switch (h->kind) {
    case JS_TABLE: w5set_close((W5Many *)p); break;
    case JS_SCAN: w5scan_close((W5Scan *)p); break;
    case JS_VALUE: w5blob_close((W5Blob *)p); break;
    case JS_WRITER: w5sw_abort((W5StreamWriter *)p); break;
    case JS_DB: vgo_close((VgoDb *)p, err, sizeof err); break;
    case JS_ROWS: vgo_rows_free((VgoRows *)p); break;
    case JS_KEYS: if (vdb_key_close((VdbKeys *)p, err, sizeof err)) vdb_key_abandon((VdbKeys *)p); break;
    case JS_CONN: vdb_key_leave((VdbKeyConn *)p); break;
    }
}
/* the parent is let go as soon as the thing itself is closed, not when the handle is collected */
static void js_leave_up(JsHandle *h) {
    JsHandle *up = h->up;
    if (!up || h->p) return;
    h->up = NULL; up->kids--;
    js_shut(up); js_drop(up);
}
/* two calls at once on one handle, or on a table and its scans, would use the same buffers. Keys itself is made for several */
static JsHandle *js_lock_of(JsHandle *h) { return h->kind == JS_SCAN || h->kind == JS_VALUE ? h->up : h; }
static void js_close(JsHandle *h) {
    JsHandle *l = js_lock_of(h);
    h->closed = 1;
    if (l && l->busy) {                          /* js_end closes l itself, and what waits here */
        if (l != h && !h->waits) { h->waits = 1; h->refs++; h->next = l->later; l->later = h; }
        return;
    }
    js_shut(h); js_leave_up(h);
}
static void js_drop(JsHandle *h) {
    if (--h->refs) return;
    js_close(h);
    if (h->refs) return;                         /* it waits */
    js_mem_free(&h->mem); free(h);
}
static void js_collected(napi_env env, void *data, void *hint) { (void)env; (void)hint; js_drop((JsHandle *)data); }

/* ---------------------------------------------------------------- one call */

typedef struct JsJob JsJob;
typedef struct {
    const char *name; int kind;                  /* kind: of the handle that is argument 0; 0: none */
    void (*read)(napi_env env, JsJob *j, napi_value *a);
    void (*run)(JsJob *j);
    napi_value (*give)(napi_env env, JsJob *j);
} JsCall;
#define JS_ARGS 13                               /* openSafe has the most */
struct JsJob {
    const JsCall *call;
    JsHandle *h, *h2;                            /* h2: the scan that a writer reads */
    void *p;                                     /* h->p */
    JsMem mem;
    /* in */
    const char *s[6]; uint64_t sn[6];            /* texts: a zero at the end, NULL for null and undefined */
    uint64_t u[8]; int i[4]; int64_t version;
    uint32_t *cols, nc; uint64_t *rows, nrows; int have_rows;
    W5In *in; uint32_t nin;
    W5Pred *preds; uint32_t npreds;
    W5Op *ops; uint32_t nops;
    W5Write *w; uint64_t *made;
    W5SafeOpt *safe;
    const char **names; uint32_t nnames;
    void *works; int ran;                        /* a task of the workers: its JsWork; run was called */
    /* out */
    int64_t rc; char err[512];                   /* rc < 0: a VU_E_ code */
    int reopen;                                  /* closing failed and h is still open */
    uint64_t n, n2; int flag;
    WJBuf out; VgoOut vout; W5Val *vals; uint32_t nvals; uint64_t *ids, nids;
    W5VersionInfo *ver; uint32_t nver;
    W5FileStats stats;
    int newkind; void *newp;                     /* what was opened; closed if nobody takes it */
    char fp[65], text[4096];
    /* Async */
    napi_async_work work; napi_deferred deferred;
};
#define E j->err, sizeof j->err

static void js_fail(JsJob *j, int code, const char *fmt, ...) {
    va_list a;
    if (j->rc < 0) return;                       /* the first one counts */
    va_start(a, fmt); vsnprintf(j->err, sizeof j->err, fmt, a); va_end(a);
    j->rc = code;
}
/* functions of vcol.h say 0 or -1 and a message; the class of the error is in the message */
static void js_w5(JsJob *j, int bad) {
    if (!bad) return;
    int code = vu_classify(0, j->err);
    j->rc = code < 0 ? code : VU_E_OTHER;
}
static void js_new(JsJob *j, int kind, void *p) { if (p) { j->newkind = kind; j->newp = p; } else js_w5(j, 1); }

/* ---------------------------------------------------------------- reading arguments */

static napi_valuetype js_type(napi_env env, napi_value v) { napi_valuetype t = napi_undefined; if (v) napi_typeof(env, v, &t); return t; }
static int js_none(napi_env env, napi_value v) { napi_valuetype t = js_type(env, v); return t == napi_undefined || t == napi_null; }
static napi_value js_prop(napi_env env, napi_value o, const char *name) {      /* NULL: not there */
    napi_value v = NULL;
    if (js_type(env, o) != napi_object || napi_get_named_property(env, o, name, &v) != napi_ok || js_none(env, v)) return NULL;
    return v;
}
static uint64_t js_u64(napi_env env, JsJob *j, napi_value v, uint64_t none) {
    napi_valuetype t = js_type(env, v);
    if (t == napi_undefined || t == napi_null) return none;
    if (t == napi_bigint) { uint64_t x = 0; bool whole = false; if (napi_get_value_bigint_uint64(env, v, &x, &whole) == napi_ok && whole) return x; }
    if (t == napi_number) { double d = -1; napi_get_value_double(env, v, &d); if (d >= 0 && d <= 9007199254740992.0 && d == (double)(uint64_t)d) return (uint64_t)d; }
    js_fail(j, VU_E_ARG, "a whole number from 0 on is needed");
    return none;
}
static uint32_t js_u32(napi_env env, JsJob *j, napi_value v, uint32_t none) {
    uint64_t x = js_u64(env, j, v, none);
    if (x > UINT32_MAX) { js_fail(j, VU_E_ARG, "a number is too large"); return none; }
    return (uint32_t)x;
}
static double js_f64(napi_env env, JsJob *j, napi_value v, double none) {
    double d = none;
    if (!js_none(env, v) && napi_get_value_double(env, v, &d) != napi_ok) js_fail(j, VU_E_ARG, "a number is needed");
    return d;
}
static int js_int(napi_env env, JsJob *j, napi_value v, int none) {
    double d = js_f64(env, j, v, none);
    if (!(d >= INT32_MIN && d <= INT32_MAX) || d != (double)(int)d) { js_fail(j, VU_E_ARG, "a whole number is needed"); return none; }
    return (int)d;
}
static int js_flag(napi_env env, napi_value v) { bool b = false; napi_value c; return v && napi_coerce_to_bool(env, v, &c) == napi_ok && napi_get_value_bool(env, c, &b) == napi_ok && b; }

/* the bytes of a text (UTF-8), typed array, Buffer, DataView or ArrayBuffer: a copy, because the call may run while JavaScript changes them. NULL: null or undefined */
static uint8_t *js_bytes(napi_env env, JsJob *j, napi_value v, uint64_t *n) {
    void *p = NULL; size_t len = 0; bool is = false; uint8_t *out;
    *n = 0;
    if (js_none(env, v)) return NULL;
    if (js_type(env, v) == napi_string) {
        if (napi_get_value_string_utf8(env, v, NULL, 0, &len) != napi_ok) { js_fail(j, VU_E_ARG, "a text cannot be read"); return NULL; }
        out = (uint8_t *)js_get(&j->mem, len, 1);
        napi_get_value_string_utf8(env, v, (char *)out, len + 1, &len);
        *n = len;
        return out;
    }
    if (napi_is_typedarray(env, v, &is) == napi_ok && is) {
        napi_typedarray_type t; size_t w = 1;
        if (napi_get_typedarray_info(env, v, &t, &len, &p, NULL, NULL) != napi_ok) len = 0;
        switch (t) {
        case napi_int16_array: case napi_uint16_array: w = 2; break;
        case napi_int32_array: case napi_uint32_array: case napi_float32_array: w = 4; break;
        case napi_float64_array: case napi_bigint64_array: case napi_biguint64_array: w = 8; break;
        case napi_int8_array: case napi_uint8_array: case napi_uint8_clamped_array: break;
        default: js_fail(j, VU_E_ARG, "this kind of typed array is not possible"); return NULL;
        }
        len *= w;
    } else if (napi_is_arraybuffer(env, v, &is) == napi_ok && is) napi_get_arraybuffer_info(env, v, &p, &len);
    else if (napi_is_dataview(env, v, &is) == napi_ok && is) napi_get_dataview_info(env, v, &len, &p, NULL, NULL);
    else { js_fail(j, VU_E_ARG, "a text or bytes are needed"); return NULL; }
    out = (uint8_t *)js_get(&j->mem, len, 1);
    if (len && p) memcpy(out, p, len);
    *n = p ? len : 0;
    return out;
}
static const char *js_text(napi_env env, JsJob *j, napi_value v, uint64_t *n) {
    uint64_t l; if (!n) n = &l;
    const char *s = (const char *)js_bytes(env, j, v, n);
    if (s && strlen(s) != *n) js_fail(j, VU_E_ARG, "a text with a zero byte");
    return s;
}
static void js_s(napi_env env, JsJob *j, int k, napi_value v) { j->s[k] = js_text(env, j, v, &j->sn[k]); if (!j->s[k]) j->sn[k] = UINT64_MAX; }      /* as goport.h has it for NULL */
static void js_s_must(napi_env env, JsJob *j, int k, napi_value v) { js_s(env, j, k, v); if (!j->s[k]) js_fail(j, VU_E_ARG, "a text is missing"); }

static uint32_t js_length(napi_env env, JsJob *j, napi_value v) {        /* of an array; 0 for null */
    bool is = false; uint32_t n = 0;
    if (js_none(env, v)) return 0;
    if (napi_is_array(env, v, &is) != napi_ok || !is) { js_fail(j, VU_E_ARG, "an array is needed"); return 0; }
    napi_get_array_length(env, v, &n);
    return n;
}
static napi_value js_at(napi_env env, napi_value a, uint32_t k) { napi_value v = NULL; napi_get_element(env, a, k, &v); return v; }
static const char **js_texts(napi_env env, JsJob *j, napi_value v, uint32_t *n) {
    *n = js_length(env, j, v);
    const char **t = (const char **)js_get(&j->mem, (uint64_t)*n + 1, sizeof *t);
    for (uint32_t k = 0; k < *n && j->rc >= 0; k++) if (!(t[k] = js_text(env, j, js_at(env, v, k), NULL))) js_fail(j, VU_E_ARG, "a text is missing");
    return t;
}
/* Uint32Array of columns, BigUint64Array of rows */
static void js_cols(napi_env env, JsJob *j, napi_value v) { uint64_t n; j->cols = (uint32_t *)(void *)js_bytes(env, j, v, &n); j->nc = (uint32_t)(n / 4); }
static uint64_t *js_rows(napi_env env, JsJob *j, napi_value v, uint64_t *n) { uint64_t *r = (uint64_t *)(void *)js_bytes(env, j, v, n); *n /= 8; return r; }

/* ---- columns. {name, kind, values, element, data, offsets, valid, ..}: what js_column_out gives can be written again. The names of kinds are those of index.d.ts */

static const char *const js_elements[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f16", "f32", "f64", "bool"};
static const struct { char k; int w; napi_typedarray_type t; } js_element[] = {{'i', 1, napi_int8_array}, {'i', 2, napi_int16_array}, {'i', 4, napi_int32_array}, {'i', 8, napi_bigint64_array},
    {'u', 1, napi_uint8_array}, {'u', 2, napi_uint16_array}, {'u', 4, napi_uint32_array}, {'u', 8, napi_biguint64_array}, {'f', 2, napi_uint16_array}, {'f', 4, napi_float32_array},
    {'f', 8, napi_float64_array}, {'b', 1, napi_uint8_array}};
#define JS_ELEMENTS 12

/* the typed array `values` with its type; count: how many */
static const void *js_values(napi_env env, JsJob *j, napi_value c, char *k, int *w, uint64_t *count) {
    napi_value v = js_prop(env, c, "values"), e = js_prop(env, c, "element");
    napi_typedarray_type t; size_t len; bool is = false; uint64_t n; int q = 0;
    *count = 0; *k = 'i'; *w = 8;
    if (!v || napi_is_typedarray(env, v, &is) != napi_ok || !is || napi_get_typedarray_info(env, v, &t, &len, NULL, NULL, NULL) != napi_ok) { js_fail(j, VU_E_ARG, "'values' has to be a typed array"); return NULL; }
    if (e) {
        const char *s = js_text(env, j, e, NULL);
        while (q < JS_ELEMENTS && s && strcmp(js_elements[q], s)) q++;
        if (!s || q == JS_ELEMENTS || js_element[q].t != t) { js_fail(j, VU_E_ARG, "'element' does not fit the typed array in 'values'"); return NULL; }
    } else {
        while (q < JS_ELEMENTS && js_element[q].t != t) q++;
        if (q == JS_ELEMENTS) { js_fail(j, VU_E_ARG, "this kind of typed array is not possible"); return NULL; }
    }
    *k = js_element[q].k; *w = js_element[q].w; *count = len;
    return js_bytes(env, j, v, &n);
}
/* data and offsets (n + 1 numbers as Float64Array) -> n ends */
static const uint8_t *js_pieces(napi_env env, JsJob *j, napi_value c, uint64_t **ends, uint64_t *n) {
    uint64_t nd, no;
    const uint8_t *data = js_bytes(env, j, js_prop(env, c, "data"), &nd);
    const double *o = (const double *)(void *)js_bytes(env, j, js_prop(env, c, "offsets"), &no);
    no /= 8; *n = 0; *ends = NULL;
    if (!data || !o || !no || o[0] != 0) { js_fail(j, VU_E_ARG, "'data' and 'offsets' are needed"); return NULL; }
    uint64_t *y = (uint64_t *)js_get(&j->mem, no, 8);
    for (uint64_t r = 1; r < no; r++) {
        if (!(o[r] >= o[r - 1] && o[r] <= (double)nd)) { js_fail(j, VU_E_ARG, "'offsets' do not fit 'data'"); return NULL; }
        y[r - 1] = (uint64_t)o[r];
    }
    *ends = y; *n = no - 1;
    return data;
}
/* {values, shape} or {values, shapes, dimensions}: rows of arrays, back to back. Rows that are null take no room with shapes, and one place with shape (as they are read) */
static uint64_t js_array(napi_env env, JsJob *j, napi_value c, int code, const uint8_t *valid, uint64_t nvalid, W5Arr *a) {
    uint64_t count, ns, rows, size = 1; napi_value v;
    char k; int w;
    a->code = code;
    uint8_t *d = (uint8_t *)(uintptr_t)js_values(env, j, c, &k, &w, &count);
    if (!d) return 0;
    if (k == 'b') k = 'u';
    a->ek = k; a->ew = w; a->data = d;
    if ((v = js_prop(env, c, "maxRmse"))) { a->lossy = 1; a->max_rmse = js_f64(env, j, v, 0); }
    if ((v = js_prop(env, c, "similarity"))) { a->lossy = 1; a->has_similarity = 1; a->similarity = js_f64(env, j, v, 0); }
    const uint32_t *shapes = (const uint32_t *)(void *)js_bytes(env, j, js_prop(env, c, "shapes"), &ns);
    if (shapes) {
        a->ndim = js_u32(env, j, js_prop(env, c, "dimensions"), 0); ns /= 4;
        if (!a->ndim || a->ndim > 8 || ns % a->ndim) { js_fail(j, VU_E_ARG, "'shapes' needs 'dimensions', 1 to 8 numbers for each row"); return 0; }
        rows = ns / a->ndim; a->shapes = shapes;
        uint64_t all = 0;
        for (uint64_t r = 0; r < rows; r++) {
            uint64_t m = 1;
            for (uint32_t x = 0; x < a->ndim; x++) { uint32_t s = shapes[r * a->ndim + x]; m = s && m > count / s ? count + 1 : m * s; }
            if (m > count - all) { js_fail(j, VU_E_ARG, "'values' do not fit 'shapes'"); return 0; }
            all += m;
        }
        if (all != count) js_fail(j, VU_E_ARG, "'values' do not fit 'shapes'");
        return rows;
    }
    const uint32_t *shape = (const uint32_t *)(void *)js_bytes(env, j, js_prop(env, c, "shape"), &ns);
    ns /= 4;
    if (!shape || !ns || ns > 8) { js_fail(j, VU_E_ARG, "arrays need 'shape' or 'shapes'"); return 0; }
    for (uint64_t x = 0; x < ns; x++) size = shape[x] && size > count / shape[x] ? count + 1 : size * shape[x];
    a->ndim = (uint32_t)ns; a->shape = shape;
    if (!size || size > count || count % size) {
        if (size && !count) return 0;
        js_fail(j, VU_E_ARG, "'values' do not fit 'shape'"); return 0;
    }
    rows = count / size;
    if (valid && nvalid == rows && memchr(valid, 0, (size_t)rows)) {   /* the library takes one shape for all rows only without nulls */
        uint32_t *each = (uint32_t *)js_get(&j->mem, rows * ns, 4);
        uint64_t to = 0, b = size * (uint64_t)w;
        for (uint64_t r = 0; r < rows; r++) if (valid[r]) { memcpy(each + r * ns, shape, ns * 4); memmove(d + to, d + r * b, b); to += b; }
        a->shape = NULL; a->shapes = each;
    }
    return rows;
}
/* structs, enums, bytes, complex numbers, fractions (SPEC 19.24): data and offsets as for texts, each value JSON (bytes: as they are), and `form`. Complex numbers also as floats, re im re im ..; enums
 * also as they are read: numbers of names */
static void js_form_in(napi_env env, JsJob *j, napi_value c, const char *kind, uint32_t dtype, uint64_t nv, W5In *in) {
    W5In t = *in;
    uint64_t *ends, n = 0;
    const char *form = js_text(env, j, js_prop(env, c, "form"), NULL);
    const int flat = js_prop(env, c, "values") != NULL && (in->kind == W5I_COMPLEX || in->kind == W5I_ENUM);
    const void *v = flat ? js_values(env, j, c, &t.nk, &t.nw, &n) : NULL;
    if (flat && in->kind == W5I_COMPLEX) {
        if (v && (t.nk != 'f' || t.nw < 4 || n % 2)) js_fail(j, VU_E_ARG, "complex numbers are a Float64Array or Float32Array: re, im, re, im ..");
        n /= 2;
    } else {
        t.bytes = js_pieces(env, j, c, &ends, flat ? &t.rows : &n); t.ends = ends;
        if (flat && v && (t.nk != 'u' || t.nw != 4)) js_fail(j, VU_E_ARG, "the numbers of the names of an enum are a Uint32Array");
    }
    if (j->rc >= 0 && t.valid && nv != n) js_fail(j, VU_E_ARG, "column '%.60s': 'valid' has %llu rows, the values have %llu", (const char *)in->name, (unsigned long long)nv, (unsigned long long)n);
    if (j->rc < 0) return;
    if (flat && in->kind == W5I_ENUM) {
        t.codes = (const uint32_t *)v; t.lbytes = t.bytes; t.lends = t.ends; t.nlevels = (uint32_t)t.rows; t.rows = n; t.bytes = NULL; t.ends = NULL;
        if (w5_enum_in(&t, form, in, &j->mem.keep, E)) j->rc = VU_E_ARG;
        return;
    }
    t.rows = n;
    if (flat) { const int w = t.nw; w5_complex_in(&t, v, w, in, &j->mem.keep); return; }
    t.kind = W5I_TEXT;
    if (w5_form_in(&t, in->kind == W5I_BYTES ? W5F_RAW : W5F_JSON, kind, form ? form : w5_form_type(dtype), in, &j->mem.keep, E)) j->rc = VU_E_ARG;
}
static void js_column_in(napi_env env, JsJob *j, napi_value c, W5In *in) {
    static const struct { const char *name; int kind; } kinds[] = {{"number", W5I_NUMBERS}, {"datetime", W5I_DATETIME}, {"decimal", W5I_DECIMAL}, {"char", W5I_CHAR}, {"labels", W5I_LABELS},
        {"text", W5I_TEXT}, {"json", W5I_DOCS}, {"yaml", W5I_DOCS}, {"table", W5I_TABLE}, {"file", W5I_FILES}, {"url", W5I_URL}, {"email", W5I_EMAIL}, {"phone", W5I_PHONE},
        {"array", W5I_ARRAY}, {"clips", W5I_CLIPS}, {"struct", W5I_STRUCT}, {"enum", W5I_ENUM}, {"complex", W5I_COMPLEX}, {"fraction", W5I_FRACTION}, {"bytes", W5I_BYTES}};
    const size_t nk = sizeof kinds / sizeof *kinds;
    size_t q = 0; uint64_t n = 0, nv; uint32_t dtype;
    const char *kind = js_text(env, j, js_prop(env, c, "kind"), NULL);
    in->name = js_bytes(env, j, js_prop(env, c, "name"), &n); in->name_len = (uint32_t)n;
    if (!in->name || n > UINT32_MAX || !kind) { js_fail(j, VU_E_ARG, "a column needs a name and a kind"); return; }
    while (q < nk && strcmp(kinds[q].name, kind)) q++;
    if (q == nk) { js_fail(j, VU_E_ARG, "unknown kind of column '%.40s'", kind); return; }
    in->kind = kinds[q].kind;
    in->valid = js_bytes(env, j, js_prop(env, c, "valid"), &nv);
    dtype = js_u32(env, j, js_prop(env, c, "dtype"), 0);
    if (in->kind >= W5I_STRUCT) { js_form_in(env, j, c, kind, dtype, nv, in); return; }
    n = 0;
    switch (in->kind) {
    case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: case W5I_CHAR: case W5I_LABELS: {
        const void *v = js_values(env, j, c, &in->nk, &in->nw, &n);
        if (in->kind == W5I_NUMBERS) {
            if (in->nk == 'f' && in->nw == 2) js_fail(j, VU_E_ARG, "f16 is for arrays only");
            in->values = v;
        } else if (in->kind == W5I_DATETIME || in->kind == W5I_DECIMAL) {
            if (in->nk != 'i' || in->nw != 8) js_fail(j, VU_E_ARG, "dates and decimals are a BigInt64Array");
            in->values = v; in->unit = js_int(env, j, js_prop(env, c, "unit"), 8); in->places = js_int(env, j, js_prop(env, c, "places"), 2);
            if (in->kind == W5I_DATETIME && v && in->valid && nv == n) {       /* a date that is not there is a value, not a mark beside it */
                int64_t *x = (int64_t *)(uintptr_t)v;
                for (uint64_t r = 0; r < n; r++) if (!in->valid[r]) x[r] = INT64_MIN;
                in->valid = NULL;
            }
        } else {
            if (in->nk != 'u' || in->nw != 4) js_fail(j, VU_E_ARG, "characters and labels are a Uint32Array");
            in->codes = (const uint32_t *)v;
        }
        if (in->kind == W5I_LABELS) {
            uint64_t nl = 0, *ends;
            in->lbytes = js_pieces(env, j, c, &ends, &nl); in->lends = ends; in->nlevels = (uint32_t)nl; in->ordered = js_flag(env, js_prop(env, c, "ordered"));
            if (nl > UINT32_MAX) js_fail(j, VU_E_ARG, "too many labels");
            for (uint64_t r = 0; r < n && j->rc >= 0; r++) if (in->codes[r] >= nl && !(in->valid && r < nv && !in->valid[r])) js_fail(j, VU_E_ARG, "a label has no name");
        }
        break;
    }
    case W5I_ARRAY:
        n = js_array(env, j, c, dtype >= 0xE1 && dtype <= 0xE6 ? (int)dtype : 0xE4, in->valid, nv, &in->arr);
        break;
    case W5I_CLIPS: {
        napi_value v = js_prop(env, c, "video"), a = js_prop(env, c, "audio"), x;
        if (!v || !a) { js_fail(j, VU_E_ARG, "clips need 'video' and 'audio'"); return; }
        n = js_array(env, j, v, 0xE2, in->valid, nv, &in->arr);
        if (js_array(env, j, a, 0xE3, in->valid, nv, &in->audio) != n) js_fail(j, VU_E_ARG, "video and audio of clips must have the same rows");
        if ((x = js_prop(env, c, "fps"))) { in->has_fps = 1; in->fps = js_f64(env, j, x, 0); }
        if ((x = js_prop(env, c, "sampleRate"))) { in->has_rate = 1; in->sample_rate = js_f64(env, j, x, 0); }
        break;
    }
    default: {
        uint64_t *ends;
        in->bytes = js_pieces(env, j, c, &ends, &n); in->ends = ends;
        in->types = js_bytes(env, j, js_prop(env, c, "types"), &in->types_len);
        if (in->kind == W5I_FILES) in->arr.code = (dtype >= 0xE1 && dtype <= 0xE3) || dtype == W5T_VCOL ? (int)dtype : 0xE1;
        if (in->kind == W5I_DOCS) {
            uint64_t kl;
            in->yaml = !strcmp(kind, "yaml"); in->mode = js_int(env, j, js_prop(env, c, "mode"), 1); in->lossless_yaml = js_flag(env, js_prop(env, c, "losslessYaml"));
            in->key = js_bytes(env, j, js_prop(env, c, "key"), &kl); in->key_len = (uint32_t)kl;
        }
    }
    }
    in->rows = n;
    if (in->valid && nv != n) js_fail(j, VU_E_ARG, "column '%.60s': 'valid' has %llu rows, the values have %llu", (const char *)in->name, (unsigned long long)nv, (unsigned long long)n);
}
static W5In *js_columns_in(napi_env env, JsJob *j, napi_value v, uint32_t *n) {        /* NULL for null */
    *n = js_length(env, j, v);
    if (js_none(env, v)) return NULL;
    W5In *in = (W5In *)js_get(&j->mem, (uint64_t)*n + 1, sizeof *in);
    for (uint32_t k = 0; k < *n && j->rc >= 0; k++) {
        js_column_in(env, j, js_at(env, v, k), &in[k]);
        if (j->rc >= 0 && in[k].rows != in[0].rows) js_fail(j, VU_E_ARG, "columns of one batch must have the same number of rows");
    }
    return in;
}
/* [{column, op, value, value2}] */
static void js_preds(napi_env env, JsJob *j, napi_value v) {
    j->npreds = js_length(env, j, v);
    j->preds = (W5Pred *)js_get(&j->mem, (uint64_t)j->npreds + 1, sizeof *j->preds);
    for (uint32_t k = 0; k < j->npreds && j->rc >= 0; k++) {
        napi_value o = js_at(env, v, k); W5Pred *p = &j->preds[k];
        uint32_t op = js_u32(env, j, js_prop(env, o, "op"), W5_OP_EQ);
        if (op > W5_OP_PREFIX) js_fail(j, VU_E_ARG, "unknown test %u", op);
        p->col = js_u32(env, j, js_prop(env, o, "column"), 0); p->op = (uint8_t)op;
        p->val = js_bytes(env, j, js_prop(env, o, "value"), &p->val_len); p->val2 = js_bytes(env, j, js_prop(env, o, "value2"), &p->val2_len);
        if ((!p->val && op != W5_OP_IS_NULL && op != W5_OP_IS_NOT_NULL) || (!p->val2 && op == W5_OP_BETWEEN)) js_fail(j, VU_E_ARG, "a test has no value");
    }
}
static void js_options(napi_env env, JsJob *j, napi_value o) {
    W5Write *w = j->w = (W5Write *)js_get(&j->mem, 1, sizeof *w);
    napi_value v; uint64_t n;
    w5_write_defaults(w);
    w->version_made = j->made = (uint64_t *)js_get(&j->mem, 1, 8);
    if (js_none(env, o)) return;
    w->level = js_int(env, j, js_prop(env, o, "level"), w->level);
    w->optimize = js_int(env, j, js_prop(env, o, "optimize"), w->optimize);
    w->read_speed = js_f64(env, j, js_prop(env, o, "readSpeed"), w->read_speed);
    w->budget = js_f64(env, j, js_prop(env, o, "budget"), w->budget);
    w->chunk_bytes = js_u64(env, j, js_prop(env, o, "chunkBytes"), w->chunk_bytes);
    w->partition_rows = js_u64(env, j, js_prop(env, o, "partitionRows"), w->partition_rows);
    w->threads = js_int(env, j, js_prop(env, o, "threads"), w->threads);
    w->vocabulary = js_int(env, j, js_prop(env, o, "vocabulary"), w->vocabulary);
    if ((v = js_prop(env, o, "filters"))) w->filters = js_flag(env, v);
    if ((v = js_prop(env, o, "clusterBy"))) { w->cluster_by = js_bytes(env, j, v, &n); w->cluster_len = (uint32_t)n; }
    if ((v = js_prop(env, o, "hashDirectory"))) w->hash_dir = js_texts(env, j, v, &w->nhash_dir);
    if ((v = js_prop(env, o, "fecPercent"))) { uint32_t p = js_u32(env, j, v, 0); if (p > 50) js_fail(j, VU_E_ARG, "fecPercent is 0 to 50"); w->fec_pct = (uint8_t)p; }
    w->max_changes = js_u32(env, j, js_prop(env, o, "maxChanges"), w->max_changes);
    w->safe = js_flag(env, js_prop(env, o, "safe")); w->hashes = js_flag(env, js_prop(env, o, "hashes"));
    w->forget_order = js_flag(env, js_prop(env, o, "forgetOrder")); w->qat = js_flag(env, js_prop(env, o, "qat")); w->lepton = js_flag(env, js_prop(env, o, "lepton"));
    w->versioned = js_flag(env, js_prop(env, o, "versioned"));
    w->keep_days = js_u32(env, j, js_prop(env, o, "keepDays"), 0);
    if ((v = js_prop(env, o, "purgeLater"))) w->purge = js_flag(env, v) ? W5_PURGE_LATER : W5_PURGE_NOW;
    const char *perms = js_text(env, j, js_prop(env, o, "permissions"), NULL);
    v = js_prop(env, o, "versionsInside");
    if (w5_change_more(w, js_flag(env, js_prop(env, o, "newNames")), perms, v && !js_flag(env, v), E)) j->rc = VU_E_ARG;
    w->scope_name = js_text(env, j, js_prop(env, o, "scope"), NULL); w->version_label = js_text(env, j, js_prop(env, o, "label"), NULL);
}
static void js_secret(napi_env env, JsJob *j, napi_value v, int k) {
    j->s[k] = (const char *)js_bytes(env, j, v, &j->sn[k]);
    if (!j->s[k] || j->sn[k] != 32) js_fail(j, VU_E_ARG, "a secret is 32 bytes");
}

/* ---------------------------------------------------------------- giving answers */

static napi_value js_num(napi_env env, double x) { napi_value v = NULL; napi_create_double(env, x, &v); return v; }
static napi_value js_str(napi_env env, const void *s, uint64_t n) { napi_value v = NULL; napi_create_string_utf8(env, s ? (const char *)s : "", s ? (size_t)n : 0, &v); return v; }
static napi_value js_cstr(napi_env env, const char *s) { return js_str(env, s, s ? strlen(s) : 0); }
static napi_value js_bool(napi_env env, int b) { napi_value v = NULL; napi_get_boolean(env, b != 0, &v); return v; }
static napi_value js_null(napi_env env) { napi_value v = NULL; napi_get_null(env, &v); return v; }
static napi_value js_object(napi_env env) { napi_value v = NULL; napi_create_object(env, &v); return v; }
static napi_value js_list(napi_env env, uint32_t n) { napi_value v = NULL; napi_create_array_with_length(env, n, &v); return v; }
static void js_set(napi_env env, napi_value o, const char *name, napi_value v) { if (v) napi_set_named_property(env, o, name, v); }
static napi_value js_typed(napi_env env, napi_typedarray_type t, int w, const void *p, uint64_t n) {     /* NULL with an exception when it is too large for an array */
    napi_value b, v = NULL; void *d = NULL;
    if (n > SIZE_MAX / 8 || napi_create_arraybuffer(env, (size_t)n * (size_t)w, &d, &b) != napi_ok) {
        bool is = false;
        if (napi_is_exception_pending(env, &is) == napi_ok && !is) napi_throw_range_error(env, NULL, "too much for one array: read fewer rows at once");
        return NULL;
    }
    if (n && p) memcpy(d, p, (size_t)n * (size_t)w);
    napi_create_typedarray(env, t, (size_t)n, b, 0, &v);
    return v;
}
static napi_value js_u8s(napi_env env, const void *p, uint64_t n) { return js_typed(env, napi_uint8_array, 1, p, n); }
static napi_value js_doubles(napi_env env, const uint64_t *x, uint64_t n, int zero) {      /* row numbers and offsets: whole below 2^53. zero: one 0 in front */
    napi_value v = js_typed(env, napi_float64_array, 8, NULL, n + (zero != 0)); void *d = NULL;
    if (!v || napi_get_typedarray_info(env, v, NULL, NULL, &d, NULL, NULL) != napi_ok) return NULL;
    double *y = (double *)d;
    if (zero) *y++ = 0;
    for (uint64_t k = 0; k < n; k++) y[k] = (double)x[k];
    return v;
}
static napi_value js_column_out(napi_env env, const W5Val *v) {
    napi_value o = js_object(env);
    const char *kind = "text"; uint64_t n = v->rows, count = n;
    js_set(env, o, "rows", js_num(env, (double)n)); js_set(env, o, "dtype", js_num(env, v->dtype));
    js_set(env, o, "valid", v->valid ? js_u8s(env, v->valid, n) : js_null(env));
    switch (v->kind) {
    case W5V_NUMBERS: kind = "number"; break;
    case W5V_DATETIME: kind = "datetime"; js_set(env, o, "unit", js_num(env, v->unit)); break;
    case W5V_DECIMAL: kind = "decimal"; js_set(env, o, "places", js_num(env, v->places)); break;
    case W5V_CHAR: kind = "char"; break;
    case W5V_LABELS: kind = v->dtype == W5T_ENUM ? "enum" : "labels"; break;
    case W5V_ARRAY: kind = "array"; break;
    case W5V_CLIPS:
        kind = "clips";
        js_set(env, o, "video", js_column_out(env, v->video)); js_set(env, o, "audio", js_column_out(env, v->audio));
        break;
    default: kind = w5_form_kind(v->dtype) ? w5_form_kind(v->dtype) : v->dtype == W5T_TABLE ? "table" : v->json ? "json" : v->formats ? "file" : "text";
    }
    js_set(env, o, "kind", js_cstr(env, kind));
    if (v->kind == W5V_BYTES) {
        js_set(env, o, "data", js_u8s(env, v->bytes, n ? v->ends[n - 1] : 0)); js_set(env, o, "offsets", js_doubles(env, v->ends, n, 1));
        if (v->formats) js_set(env, o, "formats", js_u8s(env, v->formats, n));
    } else if (v->kind != W5V_CLIPS) {
        char k = v->kind == W5V_NUMBERS || v->kind == W5V_ARRAY ? v->k : v->kind == W5V_DATETIME || v->kind == W5V_DECIMAL ? 'i' : 'u';
        int w = v->kind == W5V_NUMBERS || v->kind == W5V_ARRAY ? v->w : k == 'i' ? 8 : 4, q = 0;
        if (v->kind == W5V_NUMBERS && v->dtype == 0x30) k = 'b';       /* bool */
        if (v->kind == W5V_ARRAY) {
            if (v->fixed) for (uint32_t d = 0; d < v->ndim; d++) count *= v->shape[d];
            else {
                count = 0;
                for (uint64_t r = 0; r < n; r++) { uint64_t m = !v->valid || v->valid[r]; for (uint32_t d = 0; d < v->ndim; d++) m *= v->shapes[r * v->ndim + d]; count += m; }
            }
            js_set(env, o, "dimensions", js_num(env, v->ndim));
            js_set(env, o, v->fixed ? "shape" : "shapes", js_typed(env, napi_uint32_array, 4, v->fixed ? v->shape : v->shapes, v->fixed ? v->ndim : n * v->ndim));
        }
        while (q < JS_ELEMENTS && (js_element[q].k != k || js_element[q].w != w)) q++;
        if (q == JS_ELEMENTS) { napi_throw_error(env, NULL, "a type of numbers that this package does not know"); return NULL; }
        js_set(env, o, "element", js_cstr(env, js_elements[q])); js_set(env, o, "values", js_typed(env, js_element[q].t, w, v->data, count));
        if (v->kind == W5V_LABELS) {
            js_set(env, o, "data", js_u8s(env, v->lbytes, v->nlevels ? v->lends[v->nlevels - 1] : 0)); js_set(env, o, "offsets", js_doubles(env, v->lends, v->nlevels, 1));
        }
    }
    return o;
}

static napi_value give_none(napi_env env, JsJob *j) { (void)j; napi_value v = NULL; napi_get_undefined(env, &v); return v; }
static napi_value give_n(napi_env env, JsJob *j) { return js_num(env, (double)j->n); }
static napi_value give_flag(napi_env env, JsJob *j) { return js_bool(env, j->flag); }
static napi_value give_made(napi_env env, JsJob *j) { return js_num(env, j->made ? (double)*j->made : 0); }
static napi_value give_ids(napi_env env, JsJob *j) { return js_doubles(env, j->ids, j->nids, 0); }
static napi_value give_columns(napi_env env, JsJob *j) {
    napi_value l = js_list(env, j->nvals);
    for (uint32_t k = 0; k < j->nvals; k++) {
        napi_value c = js_column_out(env, &j->vals[k]); bool is = false;
        if (napi_is_exception_pending(env, &is) != napi_ok || is) return NULL;
        napi_set_element(env, l, k, c);
        w5v_free(&j->vals[k]); memset(&j->vals[k], 0, sizeof j->vals[k]);          /* not twice in memory */
    }
    return l;
}
static napi_value give_text(napi_env env, JsJob *j) { return j->out.p ? js_str(env, j->out.p, j->out.n) : js_null(env); }
static napi_value give_vtext(napi_env env, JsJob *j) { return j->vout.p ? js_str(env, j->vout.p, j->vout.n) : js_null(env); }
static napi_value give_vbytes(napi_env env, JsJob *j) { return js_u8s(env, j->vout.p, j->vout.n); }
static napi_value give_fp(napi_env env, JsJob *j) { return js_cstr(env, j->fp); }
/* the handle for j->newp. up: what it reads from */
static napi_value js_handle(napi_env env, JsJob *j, JsHandle *up) {
    napi_value v = NULL;
    JsHandle *h = (JsHandle *)calloc(1, sizeof *h);
    if (!h) napi_fatal_error("vcol", NAPI_AUTO_LENGTH, "out of memory", NAPI_AUTO_LENGTH);
    h->kind = j->newkind; h->p = j->newp; h->refs = 1; h->mem = j->mem; h->made = j->made; h->cols = j->cols; h->nc = j->nc;      /* the arguments live as long as the handle */
    j->newp = NULL; memset(&j->mem, 0, sizeof j->mem);
    if (up) { h->up = up; up->refs++; up->kids++; }
    if (napi_create_external(env, h, js_collected, NULL, &v) != napi_ok) { js_drop(h); return NULL; }
    return v;
}
static napi_value give_handle(napi_env env, JsJob *j) { return js_handle(env, j, j->call->kind ? j->h : NULL); }

/* ---------------------------------------------------------------- the way of a call */

static napi_value js_error(napi_env env, JsJob *j) {                  /* a VcolError of index.js, which it gave to setError */
    napi_value a[4], c = NULL, e = NULL; void *ref = NULL;
    if (!j->err[0]) snprintf(j->err, sizeof j->err, "vcol error");
    a[0] = js_cstr(env, j->err); a[1] = js_num(env, (double)j->rc); a[2] = js_cstr(env, vu_error_name((int)j->rc));
    a[3] = j->vout.p ? js_str(env, j->vout.p, j->vout.n) : js_null(env);              /* a document command answers after an error too */
    if (napi_get_instance_data(env, &ref) == napi_ok && ref && napi_get_reference_value(env, (napi_ref)ref, &c) == napi_ok && c && napi_new_instance(env, c, 4, a, &e) == napi_ok) return e;
    napi_create_error(env, NULL, a[0], &e);
    return e;
}
static void js_job_free(JsJob *j) {
    if (j->newp) { JsHandle h; memset(&h, 0, sizeof h); h.kind = j->newkind; h.p = j->newp; h.closed = 1; js_shut(&h); }
    for (uint32_t k = 0; k < j->nvals; k++) w5v_free(&j->vals[k]);
    free(j->out.p); vgo_free(j->vout.p); free(j->ids);
    if (j->ver) w5_versions_free(j->ver, j->nver);
    js_mem_free(&j->mem);
    free(j);
}
/* after run: lets the handles go. The answer, or NULL with *e */
static napi_value js_end(napi_env env, JsJob *j, napi_value *e) {
    napi_value v = NULL; bool is = false;
    if (j->rc < 0) *e = js_error(env, j);
    else {
        v = j->call->give(env, j);
        if (napi_is_exception_pending(env, &is) == napi_ok && is) { napi_get_and_clear_last_exception(env, e); v = NULL; }
        else if (!v) { snprintf(j->err, sizeof j->err, "the answer could not be given"); j->rc = VU_E_OTHER; *e = js_error(env, j); }
    }
    if (j->h && j->reopen) { j->h->p = j->p; j->h->closed = 0; }
    JsHandle *all[2] = {j->h, j->h2};
    js_job_free(j);
    for (int k = 0; k < 2; k++) if (all[k]) {
        JsHandle *h = all[k], *l = js_lock_of(h);                      /* never NULL: while l is busy nothing closes h */
        l->refs++;
        if (!--l->busy) for (JsHandle *x; (x = l->later); ) { l->later = x->next; x->waits = 0; js_close(x); js_drop(x); }
        if (h->closed) js_close(h);                                    /* close came while the call ran, or was the call */
        if (l != h && l->closed) js_close(l);
        js_drop(h); js_drop(l);
    }
    return v;
}
static JsHandle *js_take(napi_env env, JsJob *j, napi_value v, int kind) {
    void *p = NULL;
    JsHandle *h;
    if (js_type(env, v) != napi_external || napi_get_value_external(env, v, &p) != napi_ok || !p || ((JsHandle *)p)->kind != kind) { js_fail(j, VU_E_ARG, "a handle of another kind"); return NULL; }
    h = (JsHandle *)p;
    if (h->closed || !h->p) { js_fail(j, VU_E_ARG, "it is closed"); return NULL; }
    JsHandle *l = js_lock_of(h);
    if (l->busy && l->kind != JS_KEYS) { js_fail(j, VU_E_BUSY, "another call on it has not ended yet"); return NULL; }
    if (kind == JS_DB && h->kids) { js_fail(j, VU_E_BUSY, "the database is used for keys"); return NULL; }
    h->refs++; l->busy++;
    return h;
}
/* Every nameAsync() is a task of the workers. When it is done its thread puts the job into a queue of Node, whose thread gives the answer. One of these for each thread of JavaScript.
 * Commands on keys may wait for hours (BLPOP): they stay in the pool of Node, and so do "work" and "log", which wait for tasks. */
typedef struct { pthread_mutex_t lock; pthread_cond_t none; napi_threadsafe_function f; uint64_t runs; uint32_t open; } JsWork;      /* runs: not done by the workers; open: without an answer */
static V9_THREAD_LOCAL JsWork *js_works;
static int64_t js_task_run(uintptr_t ctx) { JsJob *j = (JsJob *)ctx; j->ran = 1; j->call->run(j); return 0; }
static void js_task_over(uintptr_t ctx, int64_t rc) {
    JsJob *j = (JsJob *)ctx; JsWork *w = j->works; (void)rc;
    pthread_mutex_lock(&w->lock);
    if (w->f) (void)napi_call_threadsafe_function(w->f, j, napi_tsfn_nonblocking);      /* it fails when Node ends: then nobody wants the answer */
    if (!--w->runs) pthread_cond_broadcast(&w->none);
    pthread_mutex_unlock(&w->lock);
}
static void js_task_end(napi_env env, napi_value fn, void *ctx, void *data) {
    JsJob *j = (JsJob *)data; JsWork *w = (JsWork *)ctx; napi_value e = NULL; (void)fn;
    if (!env) return;
    napi_deferred d = j->deferred;
    if (!j->ran) js_fail(j, VU_E_OTHER, "the call was given up");
    if (!--w->open) napi_unref_threadsafe_function(env, w->f);         /* nothing keeps the program alive any more */
    napi_value v = js_end(env, j, &e);
    if (v) napi_resolve_deferred(env, d, v); else napi_reject_deferred(env, d, e);
}
static void js_works_over(void *data) {                                /* this thread of JavaScript ends: what was started uses memory that goes with it */
    JsWork *w = (JsWork *)data;
    pthread_mutex_lock(&w->lock);
    while (w->runs) pthread_cond_wait(&w->none, &w->lock);
    napi_release_threadsafe_function(w->f, napi_tsfn_abort);
    w->f = NULL;
    pthread_mutex_unlock(&w->lock);
    js_works = NULL;                                                   /* w stays: 100 bytes, once in the life of a thread */
}
static int js_is_task(const JsCall *c) { return c->kind != JS_CONN && strcmp(c->name, "work") && strcmp(c->name, "log"); }
static int js_task(napi_env env, JsJob *j) {
    JsWork *w = js_works; napi_value name;
    if (!w) {
        if (!(w = (JsWork *)calloc(1, sizeof *w))) return -1;
        pthread_mutex_init(&w->lock, NULL); pthread_cond_init(&w->none, NULL);
        if (napi_create_string_utf8(env, "vcol work", NAPI_AUTO_LENGTH, &name) != napi_ok
            || napi_create_threadsafe_function(env, NULL, NULL, name, 0, 1, NULL, NULL, w, js_task_end, &w->f) != napi_ok) { free(w); return -1; }
        napi_unref_threadsafe_function(env, w->f);
        if (napi_add_env_cleanup_hook(env, js_works_over, w) != napi_ok) { napi_release_threadsafe_function(w->f, napi_tsfn_abort); return -1; }
        js_works = w;
    }
    j->works = w;
    pthread_mutex_lock(&w->lock); w->runs++; pthread_mutex_unlock(&w->lock);
    if (!w->open++) napi_ref_threadsafe_function(env, w->f);
    const int rc = vcol_port_call(NULL, 0, j->mem.n + sizeof *j, js_task_run, js_task_over, (uintptr_t)j, NULL, E);
    if (!rc) return 0;
    pthread_mutex_lock(&w->lock); w->runs--; pthread_mutex_unlock(&w->lock);
    if (!--w->open) napi_unref_threadsafe_function(env, w->f);
    return rc;
}
static void js_work_run(napi_env env, void *data) { (void)env; JsJob *j = (JsJob *)data; j->call->run(j); }
static void js_work_end(napi_env env, napi_status status, void *data) {
    JsJob *j = (JsJob *)data; napi_value e = NULL; napi_deferred d = j->deferred;
    if (status != napi_ok) js_fail(j, VU_E_OTHER, "the call was given up");
    napi_delete_async_work(env, j->work);
    napi_value v = js_end(env, j, &e);
    if (v) napi_resolve_deferred(env, d, v); else napi_reject_deferred(env, d, e);
}
static napi_value js_enter(napi_env env, napi_callback_info info, int async) {
    napi_value a[JS_ARGS], e = NULL, v, promise = NULL, name; size_t n = JS_ARGS; void *data = NULL; bool is = false;
    if (napi_get_cb_info(env, info, &n, a, NULL, &data) != napi_ok) return NULL;
    JsJob *j = (JsJob *)calloc(1, sizeof *j);
    if (!j) napi_fatal_error("vcol", NAPI_AUTO_LENGTH, "out of memory", NAPI_AUTO_LENGTH);
    j->call = (const JsCall *)data;
    if (j->call->kind && (j->h = js_take(env, j, a[0], j->call->kind))) j->p = j->h->p;
    if (j->rc >= 0 && j->call->read) j->call->read(env, j, a);
    if (napi_is_exception_pending(env, &is) == napi_ok && is) { napi_get_and_clear_last_exception(env, &e); js_fail(j, VU_E_ARG, "an argument could not be read"); }
    if (async && napi_create_promise(env, &j->deferred, &promise) != napi_ok) { js_fail(j, VU_E_OTHER, "no promise could be made"); async = 0; }
    if (async && j->rc >= 0 && js_is_task(j->call)) {
        const int rc = js_task(env, j);
        if (!rc) return promise;
        if (!j->err[0]) snprintf(E, "no task could be started");
        j->rc = rc < -1 ? rc : VU_E_OTHER;                              /* the library wrote its message into the job */
    } else if (async && j->rc >= 0) {
        if (napi_create_string_utf8(env, j->call->name, NAPI_AUTO_LENGTH, &name) == napi_ok && napi_create_async_work(env, NULL, name, js_work_run, js_work_end, j, &j->work) == napi_ok) {
            if (napi_queue_async_work(env, j->work) == napi_ok) return promise;
            napi_delete_async_work(env, j->work);
        }
        js_fail(j, VU_E_OTHER, "no thread could be asked");
    }
    if (j->rc >= 0) j->call->run(j);
    napi_deferred d = j->deferred;
    v = js_end(env, j, &e);
    if (async) { napi_reject_deferred(env, d, e); return promise; }    /* only errors come this way */
    if (!v) napi_throw(env, e);
    return v;
}
static napi_value js_sync(napi_env env, napi_callback_info info) { return js_enter(env, info, 0); }
static napi_value js_async(napi_env env, napi_callback_info info) { return js_enter(env, info, 1); }

/* close(handle): a table, scan, value, answer or session; a writer without finish. Of a table that is still read: when that has ended */
static napi_value js_close_call(napi_env env, napi_callback_info info) {
    napi_value a[1]; size_t n = 1; void *p = NULL;
    if (napi_get_cb_info(env, info, &n, a, NULL, NULL) == napi_ok && js_type(env, a[0]) == napi_external && napi_get_value_external(env, a[0], &p) == napi_ok && p) {
        JsHandle *h = (JsHandle *)p;
        if (h->kind != JS_DB && h->kind != JS_KEYS) {                 /* those have errors to tell: dbClose, keysClose */
            js_close(h);
        }
    }
    return NULL;
}

/* ---------------------------------------------------------------- tables */

#define TABLE ((W5Many *)j->p)

static void read_open(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u64(env, j, a[1], 0); }      /* path, version */
static void run_open(JsJob *j) { js_new(j, JS_TABLE, w5set_open_at(j->s[0], 2, j->u[0], E)); }

/* path, keys, file, minVersion, secret, parts, noNan, sealKeys, sealPassword, sealSet, needSeal, minSeal, trustSealed -> {handle, key, signed: "name=value" lines, sealed} */
static void read_open_safe(napi_env env, JsJob *j, napi_value *a) {
    W5SafeOpt *o = j->safe = (W5SafeOpt *)js_get(&j->mem, 1, sizeof *o);
    js_s_must(env, j, 0, a[0]);
    o->keys = js_texts(env, j, a[1], &o->nkeys);
    js_s(env, j, 1, a[2]); o->file = j->s[1];
    o->min_version = js_u64(env, j, a[3], 0);
    if (!js_none(env, a[4])) { js_secret(env, j, a[4], 2); o->secret = (const uint8_t *)j->s[2]; }
    o->parts = js_flag(env, a[5]); o->no_nan = js_flag(env, a[6]);
    o->attributes = (char *)js_get(&j->mem, 4097, 1);
    o->seal_keys = js_texts(env, j, a[7], &o->nseal_keys);
    js_s(env, j, 3, a[8]); o->seal_password = j->s[3];
    js_s(env, j, 4, a[9]); o->seal_set = j->s[4];
    o->need_seal = js_flag(env, a[10]); o->min_seal = js_u64(env, j, a[11], 0); o->trust_sealed = js_flag(env, a[12]);
    o->sealed_by = (char *)js_get(&j->mem, 65, 1);
}
static void read_box(napi_env env, JsJob *j, napi_value *a) { js_s(env, j, 0, a[0]); }      /* path or null */
static void run_box(JsJob *j) { vcol_box_program(j->s[0]); }
static void run_open_safe(JsJob *j) { js_new(j, JS_TABLE, w5set_open_safe(j->s[0], j->safe, j->fp, E)); }
static napi_value give_open_safe(napi_env env, JsJob *j) {
    napi_value o = js_object(env);
    js_set(env, o, "key", js_cstr(env, j->fp)); js_set(env, o, "signed", js_cstr(env, j->safe->attributes)); js_set(env, o, "sealed", js_cstr(env, j->safe->sealed_by));
    js_set(env, o, "handle", js_handle(env, j, NULL));
    return o;
}
static void read_open_sealed(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); js_secret(env, j, a[1], 1); }
static void run_open_sealed(JsJob *j) { js_new(j, JS_TABLE, w5set_open_sealed(j->s[0], (const uint8_t *)j->s[1], 2, E)); }

/* {rows, version, columns: [{name, type, dtype, group, segments, width, nulls, hashDirectory, timeTree}]} */
static void run_nothing(JsJob *j) { (void)j; }
static napi_value give_info(napi_env env, JsJob *j) {
    uint32_t nc = w5set_ncols(TABLE);
    napi_value o = js_object(env), l = js_list(env, nc);
    js_set(env, o, "rows", js_num(env, (double)w5set_rows(TABLE))); js_set(env, o, "version", js_num(env, (double)w5set_version(TABLE)));
    for (uint32_t c = 0; c < nc; c++) {
        W5ColInfo i; napi_value x = js_object(env); uint32_t n = 0;
        memset(&i, 0, sizeof i);
        const uint8_t *name = w5set_col_name(TABLE, c, &n);
        uint32_t dtype = w5set_col_dtype(TABLE, c);
        int have = !w5set_col_info(TABLE, c, &i);
        js_set(env, x, "name", js_str(env, name, n)); js_set(env, x, "type", js_cstr(env, w5r_type_name(dtype))); js_set(env, x, "dtype", js_num(env, dtype));
        char *form = w5set_form(TABLE, c);
        if (form) js_set(env, x, "form", js_cstr(env, form));
        free(form);
        if (have) {
            js_set(env, x, "group", js_num(env, i.group_id)); js_set(env, x, "segments", js_num(env, i.nsegments)); js_set(env, x, "width", js_num(env, (double)i.width));
            js_set(env, x, "nulls", js_num(env, (double)i.nulls)); js_set(env, x, "hashDirectory", js_bool(env, i.has_hashdir)); js_set(env, x, "timeTree", js_bool(env, i.has_timetree));
        }
        napi_set_element(env, l, c, x);
    }
    js_set(env, o, "columns", l);
    return o;
}
static void read_find_column(napi_env env, JsJob *j, napi_value *a) { j->s[0] = (const char *)js_bytes(env, j, a[1], &j->sn[0]); if (!j->s[0] || j->sn[0] > UINT32_MAX) js_fail(j, VU_E_ARG, "a name is missing"); }
static void run_find_column(JsJob *j) { const int64_t c = w5set_find_col(TABLE, (const uint8_t *)j->s[0], (uint32_t)j->sn[0]); if (c < 0) js_fail(j, VU_E_NOTFOUND, "no column '%.200s'", j->s[0]); else j->n = (uint64_t)c; }
static void run_stats(JsJob *j) { js_w5(j, w5set_stats(TABLE, &j->stats, E)); }
static napi_value give_stats(napi_env env, JsJob *j) {
    const W5FileStats *s = &j->stats; napi_value o = js_object(env);
    js_set(env, o, "fileBytes", js_num(env, (double)s->file_bytes)); js_set(env, o, "logicalBytes", js_num(env, (double)s->logical_bytes)); js_set(env, o, "rows", js_num(env, (double)s->rows));
    js_set(env, o, "fecBytes", js_num(env, (double)s->fec_bytes)); js_set(env, o, "columns", js_num(env, s->ncols)); js_set(env, o, "segments", js_num(env, s->nsegments));
    js_set(env, o, "groups", js_num(env, s->ngroups)); js_set(env, o, "container", js_bool(env, s->is_container)); js_set(env, o, "fec", js_bool(env, s->has_fec));
    return o;
}
static void run_verify(JsJob *j) { js_w5(j, w5set_verify(TABLE, E)); }

/* table, columns, ranges (start, count, start, count ..), threads: the rows of all ranges one after another */
static void read_read(napi_env env, JsJob *j, napi_value *a) { js_cols(env, j, a[1]); j->rows = js_rows(env, j, a[2], &j->nrows); j->i[0] = js_int(env, j, a[3], 0); }
static int js_cols_there(JsJob *j) {
    for (uint32_t k = 0; k < j->nc; k++) if (!w5set_dtype(TABLE, j->cols[k])) js_fail(j, VU_E_ARG, "no column %u", j->cols[k]);
    if (!j->nc) js_fail(j, VU_E_ARG, "no columns");
    if (j->rc >= 0) { j->vals = (W5Val *)js_get(&j->mem, j->nc, sizeof *j->vals); j->nvals = j->nc; }
    return j->rc >= 0;
}
static void run_read(JsJob *j) {
    uint64_t rows = w5set_rows(TABLE), n = j->nrows / 2;
    W5Range *g = (W5Range *)js_get(&j->mem, n + 1, sizeof *g);
    for (uint64_t k = 0; k < n; k++) {
        g[k].start = j->rows[2 * k]; g[k].count = j->rows[2 * k + 1];
        if (g[k].start > rows || g[k].count > rows - g[k].start) js_fail(j, VU_E_ARG, "rows out of range: the table has %llu", (unsigned long long)rows);
    }
    if (js_cols_there(j)) js_w5(j, w5set_read_ranges(TABLE, j->cols, j->nc, g, n, j->i[0], j->vals, E));
}
static void read_take(napi_env env, JsJob *j, napi_value *a) { js_cols(env, j, a[1]); j->rows = js_rows(env, j, a[2], &j->nrows); if (!j->rows) js_fail(j, VU_E_ARG, "which rows?"); }
static void run_take(JsJob *j) {
    for (uint64_t k = 0, n = w5set_rows(TABLE); k < j->nrows; k++) if (j->rows[k] >= n) js_fail(j, VU_E_ARG, "rows out of range: the table has %llu", (unsigned long long)n);
    if (js_cols_there(j)) js_w5(j, w5set_take(TABLE, j->cols, j->nc, j->rows, j->nrows, j->vals, E));
}
/* table, column, low, high */
static void read_find(napi_env env, JsJob *j, napi_value *a) {
    j->u[0] = js_u32(env, j, a[1], 0);
    for (int k = 0; k < 2; k++) if (!(j->s[k] = (const char *)js_bytes(env, j, a[2 + k], &j->sn[k]))) js_fail(j, VU_E_ARG, "find needs a lowest and a highest value; for one of them there is filter");
}
static void run_find(JsJob *j) { js_w5(j, w5set_find(TABLE, (uint32_t)j->u[0], (const uint8_t *)j->s[0], j->sn[0], (const uint8_t *)j->s[1], j->sn[1], &j->ids, &j->nids, E)); }
static void read_doc_find(napi_env env, JsJob *j, napi_value *a) {
    j->u[0] = js_u32(env, j, a[1], 0); js_s_must(env, j, 2, a[2]);
    for (int k = 0; k < 2; k++) if (!(j->s[k] = (const char *)js_bytes(env, j, a[3 + k], &j->sn[k]))) js_fail(j, VU_E_ARG, "find needs a lowest and a highest value");
}
static void run_doc_find(JsJob *j) { js_w5(j, w5set_doc_find(TABLE, (uint32_t)j->u[0], j->s[2], (const uint8_t *)j->s[0], j->sn[0], (const uint8_t *)j->s[1], j->sn[1], &j->ids, &j->nids, E)); }
/* table, column, keys (a column) -> {rows, offsets} */
static void read_find_many(napi_env env, JsJob *j, napi_value *a) {
    j->u[0] = js_u32(env, j, a[1], 0);
    j->in = (W5In *)js_get(&j->mem, 1, sizeof *j->in); js_column_in(env, j, a[2], j->in);
    j->rows = (uint64_t *)js_get(&j->mem, j->in->rows, 8); j->nrows = j->in->rows;
}
static void run_find_many(JsJob *j) { js_w5(j, w5set_find_many(TABLE, (uint32_t)j->u[0], j->in, &j->ids, j->rows, E)); if (j->rc >= 0) j->nids = j->nrows ? j->rows[j->nrows - 1] : 0; }
static napi_value give_find_many(napi_env env, JsJob *j) {
    napi_value o = js_object(env);
    js_set(env, o, "rows", js_doubles(env, j->ids, j->nids, 0)); js_set(env, o, "offsets", js_doubles(env, j->rows, j->nrows, 1));
    return o;
}
/* table, tests, any */
static void read_filter(napi_env env, JsJob *j, napi_value *a) { js_preds(env, j, a[1]); j->i[0] = js_flag(env, a[2]); }
static void run_filter(JsJob *j) { js_w5(j, w5set_filter(TABLE, j->preds, j->npreds, !j->i[0], &j->ids, &j->nids, E)); }
static void read_row_ids(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u64(env, j, a[1], 0); j->u[1] = js_u64(env, j, a[2], 0); }
static void run_row_ids(JsJob *j) {
    uint64_t n = w5set_rows(TABLE);
    if (j->u[0] > n || j->u[1] > n - j->u[0]) { js_fail(j, VU_E_ARG, "rows out of range: the table has %llu", (unsigned long long)n); return; }
    if (!(j->ids = (uint64_t *)malloc((size_t)j->u[1] * 8 + 8))) { js_fail(j, VU_E_FULL, "out of memory"); return; }
    j->nids = j->u[1];
    if (j->nids) js_w5(j, w5set_row_ids(TABLE, j->u[0], j->u[1], j->ids, E));
}
/* table, column, row, path -> JSON or null */
static void read_field(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u32(env, j, a[1], 0); j->u[1] = js_u64(env, j, a[2], 0); js_s_must(env, j, 0, a[3]); }
static void run_field(JsJob *j) {
    int rc = w5set_field(TABLE, (uint32_t)j->u[0], j->u[1], (const uint8_t *)j->s[0], j->sn[0], &j->out, E);
    if (rc == 1) { free(j->out.p); memset(&j->out, 0, sizeof j->out); } else js_w5(j, rc);
}
static void read_col(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u32(env, j, a[1], 0); }
static void run_fields(JsJob *j) { js_w5(j, w5set_fields(TABLE, (uint32_t)j->u[0], &j->out, E)); }
/* table, path, lines, columns, rows, limit, rowId, escape: as CSV or JSON lines */
static void read_dump(napi_env env, JsJob *j, napi_value *a) {
    js_s_must(env, j, 0, a[1]); j->i[0] = js_flag(env, a[2]);
    j->names = js_texts(env, j, a[3], &j->nnames); j->rows = js_rows(env, j, a[4], &j->nrows);
    j->version = js_none(env, a[5]) ? -1 : (int64_t)(js_u64(env, j, a[5], 0) & INT64_MAX); j->i[1] = js_flag(env, a[6]); j->i[2] = js_flag(env, a[7]);
}
static void run_dump(JsJob *j) {
    { char no[600]; const int r = vcol_name_free(j->s[0], no, sizeof no); if (r) { js_fail(j, r, "%s", no); return; } }
    FILE *f = fopen(j->s[0], "wb");
    if (!f) { int e = errno; js_fail(j, vu_classify(e, NULL), "%.300s: %s", j->s[0], strerror(e)); return; }
    js_w5(j, w5_dump(TABLE, j->nnames ? j->names : NULL, j->nnames, j->rows, j->nrows, j->version, j->i[0], j->i[1], j->i[2], f, E));
    int bad = ferror(f);
    if ((fclose(f) || bad) && j->rc >= 0) js_fail(j, VU_E_IO, "%.300s: it could not be written", j->s[0]);
}

/* ---- a scan. table, columns, start, count, batchRows, batchBytes, tests, any, threads */
static void read_scan_open(napi_env env, JsJob *j, napi_value *a) {
    js_cols(env, j, a[1]);
    for (int k = 0; k < 4; k++) j->u[k] = js_u64(env, j, a[2 + k], 0);
    js_preds(env, j, a[6]); j->i[0] = js_flag(env, a[7]); j->i[1] = js_int(env, j, a[8], 0);
}
static void run_scan_open(JsJob *j) {
    W5ScanOpt o;
    memset(&o, 0, sizeof o);
    for (uint32_t k = 0; k < j->nc; k++) if (!w5set_dtype(TABLE, j->cols[k])) js_fail(j, VU_E_ARG, "no column %u", j->cols[k]);
    if (!j->nc) js_fail(j, VU_E_ARG, "no columns");
    if (j->rc < 0) return;
    o.cols = j->cols; o.nc = j->nc; o.start = j->u[0]; o.count = j->u[1]; o.batch_rows = j->u[2]; o.batch_bytes = j->u[3];
    o.preds = j->preds; o.npreds = j->npreds; o.match_any = j->i[0]; o.threads = j->i[1];
    js_new(j, JS_SCAN, w5scan_open_opt(TABLE, &o, E));
}
static void run_scan_next(JsJob *j) {                                /* -> {columns, rows}, or null at the end */
    j->vals = (W5Val *)js_get(&j->mem, j->h->nc, sizeof *j->vals);
    int rc = w5scan_next((W5Scan *)j->p, j->vals, &j->n, E);
    if (rc < 0) { js_w5(j, 1); return; }
    if (!rc) return;
    j->flag = 1; j->nvals = j->h->nc;
    if (!(j->ids = (uint64_t *)malloc((size_t)j->n * 8 + 8))) { js_fail(j, VU_E_FULL, "out of memory"); return; }
    j->nids = j->n; w5scan_rows((W5Scan *)j->p, j->ids);
}
static napi_value give_scan_next(napi_env env, JsJob *j) {
    if (!j->flag) return js_null(env);
    napi_value o = js_object(env);
    js_set(env, o, "columns", give_columns(env, j)); js_set(env, o, "rows", give_ids(env, j));
    return o;
}
static void read_at(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u64(env, j, a[1], 0); }
static void run_scan_seek(JsJob *j) { w5scan_seek((W5Scan *)j->p, j->u[0]); }

/* ---- one value in pieces. table, column, row -> {handle, size}, or null */
static void read_value_open(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u32(env, j, a[1], 0); j->u[1] = js_u64(env, j, a[2], 0); }
static void run_value_open(JsJob *j) {
    W5Blob *b = NULL;
    int rc = w5blob_open(TABLE, (uint32_t)j->u[0], j->u[1], &b, &j->n, E);
    if (!rc) js_new(j, JS_VALUE, b); else if (rc < 0) js_w5(j, 1);
}
static napi_value give_value_open(napi_env env, JsJob *j) {
    if (!j->newp) return js_null(env);
    napi_value o = js_object(env);
    js_set(env, o, "size", js_num(env, (double)j->n)); js_set(env, o, "handle", js_handle(env, j, j->h));
    return o;
}
static void run_value_read(JsJob *j) {                               /* at most u[0] bytes; none at the end */
    uint64_t most = j->u[0] > (1u << 30) ? 1u << 30 : j->u[0];
    if (!(j->out.p = (uint8_t *)malloc((size_t)most + 1))) { js_fail(j, VU_E_FULL, "out of memory"); return; }
    int64_t n = w5blob_read((W5Blob *)j->p, j->out.p, most, E);
    if (n < 0) js_w5(j, 1); else j->out.n = (uint64_t)n;
}
static napi_value give_bytes(napi_env env, JsJob *j) { return js_u8s(env, j->out.p, j->out.n); }
static void run_value_seek(JsJob *j) { w5blob_seek((W5Blob *)j->p, j->u[0]); }

/* ---------------------------------------------------------------- writers */

#define WRITER ((W5StreamWriter *)j->p)

/* path, mode, key, batchRows, batchBytes, options. The options live in the handle, because the writer points to them */
static void read_writer_open(napi_env env, JsJob *j, napi_value *a) {
    js_s_must(env, j, 0, a[0]); j->i[0] = js_int(env, j, a[1], W5SW_NEW); js_s(env, j, 1, a[2]);
    j->u[0] = js_u64(env, j, a[3], 0); j->u[1] = js_u64(env, j, a[4], 0); js_options(env, j, a[5]);
}
static void run_writer_open(JsJob *j) {
    W5StreamOpt o;
    memset(&o, 0, sizeof o);
    o.mode = j->i[0]; o.key = j->s[1]; o.batch_rows = j->u[0]; o.batch_bytes = j->u[1];
    js_new(j, JS_WRITER, w5sw_open_opt(j->s[0], j->w, &o, E));
}
/* writer, columns or null, rows or null */
static void read_push(napi_env env, JsJob *j, napi_value *a) { j->in = js_columns_in(env, j, a[1], &j->nin); j->have_rows = !js_none(env, a[2]); j->rows = js_rows(env, j, a[2], &j->nrows); }
static void run_push(JsJob *j) { js_w5(j, w5sw_push_rows(WRITER, j->have_rows ? j->rows : NULL, j->nrows, j->nin ? j->in : NULL, j->nin, E)); }
static void run_begin(JsJob *j) {
    if (j->have_rows && j->nrows != 1) { js_fail(j, VU_E_ARG, "one row at a time"); return; }
    if (!j->nin) { js_fail(j, VU_E_ARG, "no columns"); return; }
    js_w5(j, w5sw_begin(WRITER, j->have_rows ? j->rows : NULL, j->in, j->nin, E));
}
static void read_more(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u32(env, j, a[1], 0); j->s[0] = (const char *)js_bytes(env, j, a[2], &j->sn[0]); if (!j->s[0]) js_fail(j, VU_E_ARG, "bytes are missing"); }
static void run_more(JsJob *j) { js_w5(j, w5sw_more(WRITER, (uint32_t)j->u[0], (const uint8_t *)j->s[0], j->sn[0], E)); }
static void run_end(JsJob *j) { js_w5(j, w5sw_end(WRITER, E)); }
static void read_push_scan(napi_env env, JsJob *j, napi_value *a) { j->h2 = js_take(env, j, a[1], JS_SCAN); }
static void run_push_scan(JsJob *j) { js_w5(j, w5sw_push_scan(WRITER, (W5Scan *)j->h2->p, E)); }
static void run_flush(JsJob *j) { js_w5(j, w5sw_flush(WRITER, E)); }
static void read_gone(napi_env env, JsJob *j, napi_value *a) { (void)env; (void)a; if (j->rc >= 0) { j->h->closed = 1; j->h->p = NULL; } }      /* run closes it, also when it fails */
static void run_finish(JsJob *j) { js_w5(j, w5sw_finish(WRITER, &j->n, E)); }
static napi_value give_finish(napi_env env, JsJob *j) {
    napi_value o = js_object(env);
    js_set(env, o, "rows", js_num(env, (double)j->n)); js_set(env, o, "version", js_num(env, j->h->made ? (double)*j->h->made : 0));
    return o;
}

/* ---------------------------------------------------------------- changes of whole files. All begin with a path */

static void read_write(napi_env env, JsJob *j, napi_value *a) {      /* path, columns, options */
    js_s_must(env, j, 0, a[0]); j->in = js_columns_in(env, j, a[1], &j->nin); js_options(env, j, a[2]);
    if (!j->nin) js_fail(j, VU_E_ARG, "no columns");
}
static void run_write(JsJob *j) { js_w5(j, w5_write(j->s[0], j->in, j->nin, j->w, E)); }
static void run_append(JsJob *j) { js_w5(j, w5_append(j->s[0], j->in, j->nin, j->w, &j->n, E)); }
static void run_append_columns(JsJob *j) { js_w5(j, w5_append_columns(j->s[0], j->in, j->nin, j->w, &j->n, E)); }
/* path, [{op, key, rows, columns}], options -> the version made, 0: none */
static void read_apply(napi_env env, JsJob *j, napi_value *a) {
    js_s_must(env, j, 0, a[0]); js_options(env, j, a[2]);
    j->nops = js_length(env, j, a[1]);
    j->ops = (W5Op *)js_get(&j->mem, (uint64_t)j->nops + 1, sizeof *j->ops);
    for (uint32_t k = 0; k < j->nops && j->rc >= 0; k++) {
        napi_value o = js_at(env, a[1], k); W5Op *x = &j->ops[k];
        x->op = js_int(env, j, js_prop(env, o, "op"), 0);
        x->key = js_text(env, j, js_prop(env, o, "key"), NULL);
        x->rows = js_rows(env, j, js_prop(env, o, "rows"), &x->nrows);
        x->in = js_columns_in(env, j, js_prop(env, o, "columns"), &x->ncols);
        if (x->op == W5OP_UPSERT && !x->key) js_fail(j, VU_E_ARG, "an upsert needs the name of the key column");
        if ((x->op == W5OP_UPDATE || x->op == W5OP_DELETE) && !x->rows) js_fail(j, VU_E_ARG, "an update or delete needs row numbers");
        if (x->op != W5OP_DELETE && !x->ncols) js_fail(j, VU_E_ARG, "a change has no columns");
        if (x->op == W5OP_UPDATE && x->ncols && x->in[0].rows != x->nrows) js_fail(j, VU_E_ARG, "an update needs a row number for every row");
    }
}
static void run_apply(JsJob *j) { js_w5(j, w5_apply(j->s[0], j->ops, j->nops, j->w, E)); }
static void read_drop_columns(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->names = js_texts(env, j, a[1], &j->nnames); js_options(env, j, a[2]); }
static void run_drop_columns(JsJob *j) { if (j->nnames) js_w5(j, w5_drop_columns(j->s[0], j->names, j->nnames, j->w, E)); }
static void read_path_options(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); js_options(env, j, a[1]); }
static void run_compact(JsJob *j) { js_w5(j, w5_compact(j->s[0], j->w, E)); }
static void read_path(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); }
static void run_versions(JsJob *j) { js_w5(j, w5_versions(j->s[0], &j->ver, &j->nver, E)); }
static napi_value give_versions(napi_env env, JsJob *j) {
    napi_value l = js_list(env, j->nver);
    for (uint32_t k = 0; k < j->nver; k++) {
        const W5VersionInfo *v = &j->ver[k]; napi_value o = js_object(env);
        js_set(env, o, "version", js_num(env, (double)v->version)); js_set(env, o, "rows", js_num(env, (double)v->rows)); js_set(env, o, "bytes", js_num(env, (double)v->bytes));
        js_set(env, o, "time", js_num(env, (double)v->time)); js_set(env, o, "pending", js_bool(env, v->pending));
        js_set(env, o, "what", js_cstr(env, v->what)); js_set(env, o, "label", js_cstr(env, v->label)); js_set(env, o, "scope", js_cstr(env, v->scope)); js_set(env, o, "until", js_num(env, (double)v->until));
        napi_set_element(env, l, k, o);
    }
    return l;
}
static void read_path_n_options(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u64(env, j, a[1], 0); js_options(env, j, a[2]); }
static void run_versions_drop(JsJob *j) { js_w5(j, w5_versions_drop(j->s[0], j->u[0], j->w, E)); }
static void run_versions_pack(JsJob *j) { js_w5(j, w5_versions_pack(j->s[0], j->u[0] > UINT32_MAX ? UINT32_MAX : (uint32_t)j->u[0], j->w, E)); }
static void run_pending(JsJob *j) { js_w5(j, w5_changes_pending(j->s[0], &j->n, &j->n2, E)); }
static napi_value give_pending(napi_env env, JsJob *j) { napi_value o = js_object(env); js_set(env, o, "changes", js_num(env, (double)j->n)); js_set(env, o, "bytes", js_num(env, (double)j->n2)); return o; }
static void read_diff(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u64(env, j, a[1], 0); j->u[1] = js_u64(env, j, a[2], 0); js_s(env, j, 1, a[3]); }
static void run_diff(JsJob *j) { js_w5(j, w5_diff(j->s[0], j->u[0], j->u[1], j->s[1], &j->out, E)); }
static void read_restore(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u64(env, j, a[1], 0); js_s(env, j, 1, a[2]); js_options(env, j, a[3]); }
static void run_restore(JsJob *j) { js_w5(j, w5_restore(j->s[0], j->u[0], j->s[1], j->w, E)); }
static void run_scopes(JsJob *j) { js_w5(j, w5_scopes(j->s[0], &j->out, E)); }
/* source, destination, lines, options: a CSV or JSON lines file into a new table -> its rows */
static void read_import_text(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); js_s_must(env, j, 1, a[1]); j->i[0] = js_flag(env, a[2]); js_options(env, j, a[3]); }
static void run_import_text(JsJob *j) {
    W5In *in = NULL; uint32_t n = 0; W5Keep keep = {0};
    int rc = j->i[0] ? w5_read_jsonl(j->s[0], &in, &n, &keep, E) : w5_read_csv(j->s[0], &in, &n, &keep, E);
    js_w5(j, rc < 0 || w5_write(j->s[1], in, n, j->w, E));
    if (j->rc >= 0) j->n = n ? in[0].rows : 0;
    w5b_keep_free(&keep);
}
static void read_fec(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u32(env, j, a[1], 0); }
static void run_fec_add(JsJob *j) { if (!j->u[0] || j->u[0] > 50) js_fail(j, VU_E_ARG, "1 to 50 percent"); else js_w5(j, w5_fec_add(j->s[0], (uint8_t)j->u[0], E)); }
static void run_fec_verify(JsJob *j) { uint32_t n = 0; js_w5(j, w5_fec_verify(j->s[0], &n, E)); j->n = n; }
static void run_fec_repair(JsJob *j) { uint32_t n = 0; js_w5(j, w5_fec_repair(j->s[0], j->u[0] != 0, &n, E)); j->n = n; }

/* ---- signatures and encryption */
static void read_texts4(napi_env env, JsJob *j, napi_value *a) { for (int k = 0; k < 4; k++) js_s(env, j, k, a[k]); if (!j->s[0] || !j->s[1]) js_fail(j, VU_E_ARG, "a path is missing"); }
static void run_keygen(JsJob *j) { js_w5(j, w5_keygen(j->s[0], j->s[1], j->s[2], j->fp, E)); }                                              /* private, public, password */
static void run_sign(JsJob *j) { js_w5(j, w5_sign(j->s[0], j->s[1], j->s[2], j->s[3], j->text, sizeof j->text, E)); }                      /* path, private, signature, password */
static napi_value give_path(napi_env env, JsJob *j) { return js_cstr(env, j->text); }
static void run_check_sig(JsJob *j) { js_w5(j, w5_check_sig(j->s[0], j->s[1], j->s[2], j->fp, E)); }                                        /* path, public, signature */
static void read_sign_inside(napi_env env, JsJob *j, napi_value *a) {                                                                      /* path, private, password, file, time, version */
    read_texts4(env, j, a); js_s(env, j, 4, a[4]); j->version = js_none(env, a[5]) ? -1 : (int64_t)(js_u64(env, j, a[5], 0) & INT64_MAX);
}
static void run_sign_inside(JsJob *j) { js_w5(j, w5_sign_inside(j->s[0], j->s[1], j->s[2], j->s[3], j->s[4], j->version, j->fp, E)); }
static void run_sign_remove(JsJob *j) { js_w5(j, w5_sign_remove(j->s[0], E)); }
static void read_seal(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); js_s_must(env, j, 1, a[1]); js_secret(env, j, a[2], 2); }
static void run_seal(JsJob *j) { js_w5(j, w5_seal(j->s[0], j->s[1], (const uint8_t *)j->s[2], E)); }
static void run_unseal(JsJob *j) { js_w5(j, w5_unseal(j->s[0], j->s[1], (const uint8_t *)j->s[2], E)); }

/* ---- small things */
static napi_value give_version(napi_env env, JsJob *j) { (void)j; return js_cstr(env, w5_version()); }
static napi_value give_capabilities(napi_env env, JsJob *j) { (void)j; return js_num(env, (double)w5_capabilities()); }
static void run_is_database(JsJob *j) { j->flag = vdb_is(j->s[0]) == 1; }
static void read_address(napi_env env, JsJob *j, napi_value *a) { for (int k = 0; k < 3; k++) js_s_must(env, j, k, a[k]); }
static void run_address(JsJob *j) { char *p = vdb_address(j->s[0], j->s[1], j->s[2]); if (p) { j->out.p = (uint8_t *)p; j->out.n = strlen(p); } else js_fail(j, VU_E_ARG, "no such address"); }
static void read_n(napi_env env, JsJob *j, napi_value *a) { j->u[0] = js_u32(env, j, a[0], 0); }
static napi_value give_format(napi_env env, JsJob *j) { return js_cstr(env, w5_format_name((uint8_t)j->u[0])); }

/* ---------------------------------------------------------------- database files */

#define DB ((VgoDb *)j->p)

static void read_db_open(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); j->u[0] = js_u32(env, j, a[1], 0); j->i[0] = js_int(env, j, a[2], 0); j->u[1] = js_u64(env, j, a[3], 0); }
static void run_db_open(JsJob *j) {                                  /* path, wait in ms, OpenFlag, memory */
    VgoDb *d = NULL;
    j->rc = vgo_open(j->s[0], j->sn[0], (uint32_t)j->u[0], j->i[0], &d, E);
    if (j->rc < 0) return;
    if (j->u[1]) vgo_memory(d, j->u[1]);
    js_new(j, JS_DB, d);
}
static void run_db_close(JsJob *j) { j->rc = vgo_close(DB, E); }
/* a stop that came for the command before must not end this one. Here and not in run: a stop may come while the command still waits for a thread */
static void read_db_do(napi_env env, JsJob *j, napi_value *a) { j->i[0] = js_int(env, j, a[1], 0); js_s(env, j, 0, a[2]); js_s(env, j, 1, a[3]); if (j->rc >= 0) vgo_stop(DB, 0); }
static void run_db_do(JsJob *j) { j->rc = vgo_do(DB, j->i[0], j->s[0], j->sn[0], j->s[1], j->sn[1], &j->vout, E); if (j->rc > 0) j->n = (uint64_t)j->rc; }
static napi_value give_db_do(napi_env env, JsJob *j) { napi_value o = js_object(env); js_set(env, o, "count", js_num(env, (double)j->n)); js_set(env, o, "json", give_vtext(env, j)); return o; }
/* database, sql, packed parameters, most -> {data, more}: vdb_pack_result, and a handle for the other rows or null */
static void read_db_exec(napi_env env, JsJob *j, napi_value *a) {
    js_s_must(env, j, 0, a[1]);
    j->s[1] = (const char *)js_bytes(env, j, a[2], &j->sn[1]); j->u[0] = js_u64(env, j, a[3], 0);
    if (j->rc >= 0) vgo_stop(DB, 0);
}
static void run_db_exec(JsJob *j) {
    VgoRows *r = NULL;
    j->rc = vgo_exec(DB, j->s[0], j->sn[0], (const uint8_t *)j->s[1], j->sn[1], j->u[0], &j->vout, &r, E);
    if (r) js_new(j, JS_ROWS, r);
}
static napi_value give_db_exec(napi_env env, JsJob *j) {
    napi_value o = js_object(env);
    js_set(env, o, "data", give_vbytes(env, j)); js_set(env, o, "more", j->newp ? js_handle(env, j, NULL) : js_null(env));
    return o;
}
static void run_rows_next(JsJob *j) { j->rc = vgo_next((VgoRows *)j->p, j->u[0], &j->vout, &j->flag, E); }
static napi_value give_rows_next(napi_env env, JsJob *j) { napi_value o = js_object(env); js_set(env, o, "data", give_vbytes(env, j)); js_set(env, o, "end", js_bool(env, j->flag)); return o; }
static void read_db_doc(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[1]); if (j->rc >= 0) vgo_stop(DB, 0); }
static void run_db_doc(JsJob *j) { j->rc = vgo_doc(DB, j->s[0], j->sn[0], &j->vout, E); }
static void read_convert(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); js_s_must(env, j, 1, a[1]); js_s(env, j, 2, a[2]); }
static void run_import(JsJob *j) { j->rc = vgo_import(j->s[0], j->sn[0], j->s[1], j->sn[1], j->s[2], j->sn[2], &j->vout, E); }
static void run_export(JsJob *j) { j->rc = vgo_export(j->s[0], j->sn[0], j->s[1], j->sn[1], j->s[2], j->sn[2], &j->vout, E); }
static void run_backup(JsJob *j) { j->rc = vgo_backup(j->s[0], j->sn[0], j->s[1], j->sn[1], E); }

/* dbStop(database, on): ends the command that runs in another thread. It must get through while the database is busy, so it goes around js_enter */
static napi_value js_db_stop(napi_env env, napi_callback_info info) {
    napi_value a[2]; size_t n = 2; void *p = NULL;
    if (napi_get_cb_info(env, info, &n, a, NULL, NULL) == napi_ok && js_type(env, a[0]) == napi_external && napi_get_value_external(env, a[0], &p) == napi_ok && p) {
        JsHandle *h = (JsHandle *)p;
        if (h->kind == JS_DB && h->p) vgo_stop((VgoDb *)h->p, js_flag(env, a[1]));       /* p is NULL as soon as dbClose has begun */
    }
    return NULL;
}

/* ---------------------------------------------------------------- Keys */

static void read_keys_open(napi_env env, JsJob *j, napi_value *a) { j->i[0] = js_int(env, j, a[1], VDB_R_EACH); j->u[0] = js_u64(env, j, a[2], 0); if (j->rc >= 0) vgo_stop(DB, 0); }
static void run_keys_open(JsJob *j) { VdbKeys *r = NULL; j->rc = vgo_key_open(DB, j->i[0], j->u[0], &r, E); if (j->rc >= 0) js_new(j, JS_KEYS, r); }
static void run_keys_flush(JsJob *j) { j->rc = vdb_key_flush((VdbKeys *)j->p, E); }
static void run_keys_tick(JsJob *j) { j->rc = vdb_key_tick((VdbKeys *)j->p, E); }
static void read_keys_close(napi_env env, JsJob *j, napi_value *a) {
    if (j->h->kids || j->h->busy > 1) { js_fail(j, VU_E_BUSY, "close the sessions first"); return; }
    read_gone(env, j, a);
}
static void run_keys_close(JsJob *j) {                              /* what cannot be written stays, and Keys with it */
    if ((j->rc = vdb_key_flush((VdbKeys *)j->p, E)) < 0) { j->reopen = 1; return; }
    if ((j->rc = vdb_key_close((VdbKeys *)j->p, E)) < 0) vdb_key_abandon((VdbKeys *)j->p);
}
static void run_conn_open(JsJob *j) { js_new(j, JS_CONN, vdb_key_connect((VdbKeys *)j->p)); }
static void read_conn_run(napi_env env, JsJob *j, napi_value *a) { j->s[0] = (const char *)js_bytes(env, j, a[1], &j->sn[0]); if (!j->s[0]) js_fail(j, VU_E_ARG, "no command"); }
static void run_conn_run(JsJob *j) { j->rc = vgo_key((VdbKeyConn *)j->p, (const uint8_t *)j->s[0], j->sn[0], &j->vout, E); }      /* words: u32 length and bytes for each. Waits by itself */
static void run_conn_mail(JsJob *j) { vgo_key_mail((VdbKeyConn *)j->p, &j->vout); }

/* ---------------------------------------------------------------- log and audit trail (vcol/src/backend/porting/tools/logs/logs.h). No crash reports: V8 uses the signals itself, see vgo_start */

static void read_log(napi_env env, JsJob *j, napi_value *a) { j->i[0] = js_int(env, j, a[0], 0); js_s(env, j, 0, a[1]); }
static void run_work(JsJob *j) { j->rc = vgo_work(j->i[0], j->s[0], j->s[0] ? j->sn[0] : 0, &j->vout, E); }      /* vcol/src/backend/workers/workport.h; read as the log is */
/* vcol/src/backend/porting/tools/archive/archive.h: options as JSON, and the bytes for "put" */
static void read_archive(napi_env env, JsJob *j, napi_value *a) { js_s(env, j, 0, a[0]); j->s[1] = (const char *)js_bytes(env, j, a[1], &j->sn[1]); }
static void run_archive(JsJob *j) { j->rc = vgo_archive(j->s[0], j->s[0] ? j->sn[0] : 0, (const uint8_t *)j->s[1], j->s[1] ? j->sn[1] : 0, &j->vout, E); }
static void run_fs(JsJob *j) { j->rc = vgo_fs(j->s[0], j->s[0] ? j->sn[0] : 0, (const uint8_t *)j->s[1], j->s[1] ? j->sn[1] : 0, &j->vout, E); }      /* vcol/src/backend/porting/tools/fs/fs.h */
static void read_versions(napi_env env, JsJob *j, napi_value *a) { js_s_must(env, j, 0, a[0]); }      /* vcol/src/backend/porting/tools/version/version.h: options as JSON */
static void run_family(JsJob *j) { j->rc = vgo_versions(j->s[0], j->sn[0], &j->vout, E); }
static void run_perms(JsJob *j) { j->rc = vgo_perms(j->s[0], j->sn[0], &j->vout, E); }
static void run_log(JsJob *j) { j->rc = vgo_log(j->i[0], j->s[0], j->s[0] ? j->sn[0] : 0, &j->vout, E); }

/* The thread of the log hands a batch over and goes on; JavaScript gets it when its thread has time. The function may be gone before the log is: js_log_over, which Node calls
 * when the thread ends, takes it away under the lock. Two own the struct: the log and that hook. */
typedef struct { pthread_mutex_t lock; napi_threadsafe_function f; int refs; } JsLog;
static void js_log_drop(JsLog *g) { pthread_mutex_lock(&g->lock); int left = --g->refs; pthread_mutex_unlock(&g->lock); if (!left) { pthread_mutex_destroy(&g->lock); free(g); } }
static int js_log_batch(uintptr_t ctx, uint8_t *json, uint64_t n) {
    JsLog *g = (JsLog *)ctx; int bad = 1;
    char *copy = (char *)malloc((size_t)n + 1);
    if (!copy) return 1;
    memcpy(copy, json, (size_t)n); copy[n] = 0;
    pthread_mutex_lock(&g->lock);
    if (g->f) bad = napi_call_threadsafe_function(g->f, copy, napi_tsfn_nonblocking) != napi_ok;
    pthread_mutex_unlock(&g->lock);
    if (bad) free(copy);
    return bad;
}
static void js_log_done(uintptr_t ctx) {
    JsLog *g = (JsLog *)ctx;
    pthread_mutex_lock(&g->lock);
    if (g->f) napi_release_threadsafe_function(g->f, napi_tsfn_release);
    g->f = NULL;
    pthread_mutex_unlock(&g->lock);
    js_log_drop(g);
}
static void js_log_over(void *data) {
    JsLog *g = (JsLog *)data;
    pthread_mutex_lock(&g->lock);
    if (g->f) napi_release_threadsafe_function(g->f, napi_tsfn_abort);
    g->f = NULL;
    pthread_mutex_unlock(&g->lock);
    js_log_drop(g);
}
static void js_log_call(napi_env env, napi_value fn, void *ctx, void *data) {
    (void)ctx;
    if (env && fn) {
        napi_value a = js_cstr(env, (const char *)data), u, e; bool is = false;
        napi_get_undefined(env, &u);
        napi_call_function(env, u, fn, 1, &a, NULL);
        if (napi_is_exception_pending(env, &is) == napi_ok && is) { napi_get_and_clear_last_exception(env, &e); napi_fatal_exception(env, e); }      /* as any error in a callback */
    }
    free(data);
}
/* logTo(function, levels or null): the function gets batches of records, each a JSON array */
static napi_value js_log_to(napi_env env, napi_callback_info info) {
    napi_value a[2], name, v = NULL, e = NULL; size_t n = 2;
    if (napi_get_cb_info(env, info, &n, a, NULL, NULL) != napi_ok) return NULL;
    JsJob *j = (JsJob *)calloc(1, sizeof *j); JsLog *g = (JsLog *)calloc(1, sizeof *g);
    if (!j || !g) napi_fatal_error("vcol", NAPI_AUTO_LENGTH, "out of memory", NAPI_AUTO_LENGTH);
    js_s(env, j, 0, a[1]);
    if (js_type(env, a[0]) != napi_function) js_fail(j, VU_E_ARG, "a function is needed");
    pthread_mutex_init(&g->lock, NULL); g->refs = 1;
    if (j->rc >= 0 && (napi_create_string_utf8(env, "vcol log", NAPI_AUTO_LENGTH, &name) != napi_ok
        || napi_create_threadsafe_function(env, a[0], NULL, name, 0, 1, NULL, NULL, NULL, js_log_call, &g->f) != napi_ok)) js_fail(j, VU_E_OTHER, "the function could not be kept");
    if (j->rc >= 0) {
        napi_unref_threadsafe_function(env, g->f);                     /* a log does not keep a program alive */
        g->refs++;
        if (napi_add_env_cleanup_hook(env, js_log_over, g) != napi_ok) g->refs--;
        j->rc = vcol_port_log_to("node", j->s[0], j->s[0] ? j->sn[0] : 0, js_log_batch, js_log_done, (uintptr_t)g, E);      /* calls js_log_done also when it fails */
    } else js_log_drop(g);
    if (j->rc < 0) { e = js_error(env, j); napi_throw(env, e); } else v = give_none(env, j);
    js_job_free(j);
    return v;
}

/* ---------------------------------------------------------------- the module */

static const JsCall js_calls[] = {
    /* tables */
    {"open", 0, read_open, run_open, give_handle}, {"openSafe", 0, read_open_safe, run_open_safe, give_open_safe}, {"boxProgram", 0, read_box, run_box, give_none}, {"openSealed", 0, read_open_sealed, run_open_sealed, give_handle},
    {"tableColumn", JS_TABLE, read_find_column, run_find_column, give_n},
    {"tableInfo", JS_TABLE, NULL, run_nothing, give_info}, {"tableStats", JS_TABLE, NULL, run_stats, give_stats}, {"tableVerify", JS_TABLE, NULL, run_verify, give_none},
    {"tableRead", JS_TABLE, read_read, run_read, give_columns}, {"tableTake", JS_TABLE, read_take, run_take, give_columns}, {"tableFind", JS_TABLE, read_find, run_find, give_ids},
    {"tableFindMany", JS_TABLE, read_find_many, run_find_many, give_find_many}, {"tableFilter", JS_TABLE, read_filter, run_filter, give_ids},
    {"tableDocFind", JS_TABLE, read_doc_find, run_doc_find, give_ids}, {"tableRowIds", JS_TABLE, read_row_ids, run_row_ids, give_ids},
    {"tableField", JS_TABLE, read_field, run_field, give_text}, {"tableFields", JS_TABLE, read_col, run_fields, give_text}, {"tableDump", JS_TABLE, read_dump, run_dump, give_none},
    {"scanOpen", JS_TABLE, read_scan_open, run_scan_open, give_handle}, {"scanNext", JS_SCAN, NULL, run_scan_next, give_scan_next}, {"scanSeek", JS_SCAN, read_at, run_scan_seek, give_none},
    {"valueOpen", JS_TABLE, read_value_open, run_value_open, give_value_open}, {"valueRead", JS_VALUE, read_at, run_value_read, give_bytes}, {"valueSeek", JS_VALUE, read_at, run_value_seek, give_none},
    /* writers */
    {"writerOpen", 0, read_writer_open, run_writer_open, give_handle}, {"writerPush", JS_WRITER, read_push, run_push, give_none}, {"writerBegin", JS_WRITER, read_push, run_begin, give_none},
    {"writerMore", JS_WRITER, read_more, run_more, give_none}, {"writerEnd", JS_WRITER, NULL, run_end, give_none}, {"writerScan", JS_WRITER, read_push_scan, run_push_scan, give_none},
    {"writerFlush", JS_WRITER, NULL, run_flush, give_none}, {"writerFinish", JS_WRITER, read_gone, run_finish, give_finish},
    /* files */
    {"write", 0, read_write, run_write, give_none}, {"append", 0, read_write, run_append, give_made}, {"appendColumns", 0, read_write, run_append_columns, give_made},
    {"apply", 0, read_apply, run_apply, give_made}, {"dropColumns", 0, read_drop_columns, run_drop_columns, give_made}, {"compact", 0, read_path_options, run_compact, give_none},
    {"versions", 0, read_path, run_versions, give_versions}, {"versionsDrop", 0, read_path_n_options, run_versions_drop, give_none}, {"versionsPack", 0, read_path_n_options, run_versions_pack, give_none},
    {"changesPending", 0, read_path, run_pending, give_pending}, {"diff", 0, read_diff, run_diff, give_text}, {"restore", 0, read_restore, run_restore, give_made},
    {"scopes", 0, read_path, run_scopes, give_text}, {"importText", 0, read_import_text, run_import_text, give_n},
    {"fecAdd", 0, read_fec, run_fec_add, give_none}, {"fecVerify", 0, read_path, run_fec_verify, give_n}, {"fecRepair", 0, read_fec, run_fec_repair, give_n},
    {"keygen", 0, read_texts4, run_keygen, give_fp}, {"sign", 0, read_texts4, run_sign, give_path}, {"checkSignature", 0, read_texts4, run_check_sig, give_fp},
    {"signInside", 0, read_sign_inside, run_sign_inside, give_fp}, {"signRemove", 0, read_path, run_sign_remove, give_none},
    {"seal", 0, read_seal, run_seal, give_none}, {"unseal", 0, read_seal, run_unseal, give_none},
    {"version", 0, NULL, run_nothing, give_version}, {"capabilities", 0, NULL, run_nothing, give_capabilities}, {"formatName", 0, read_n, run_nothing, give_format},
    /* database files */
    {"isDatabase", 0, read_path, run_is_database, give_flag}, {"tableAddress", 0, read_address, run_address, give_text},
    {"dbOpen", 0, read_db_open, run_db_open, give_handle}, {"dbClose", JS_DB, read_gone, run_db_close, give_none}, {"dbDo", JS_DB, read_db_do, run_db_do, give_db_do},
    {"dbExec", JS_DB, read_db_exec, run_db_exec, give_db_exec}, {"rowsNext", JS_ROWS, read_at, run_rows_next, give_rows_next}, {"dbDoc", JS_DB, read_db_doc, run_db_doc, give_vtext},
    {"dbImport", 0, read_convert, run_import, give_vtext}, {"dbExport", 0, read_convert, run_export, give_vtext}, {"dbBackup", 0, read_convert, run_backup, give_none},
    {"keysOpen", JS_DB, read_keys_open, run_keys_open, give_handle}, {"keysFlush", JS_KEYS, NULL, run_keys_flush, give_none}, {"keysTick", JS_KEYS, NULL, run_keys_tick, give_none},
    {"keysClose", JS_KEYS, read_keys_close, run_keys_close, give_none}, {"connOpen", JS_KEYS, NULL, run_conn_open, give_handle},
    {"connRun", JS_CONN, read_conn_run, run_conn_run, give_vbytes}, {"connMail", JS_CONN, NULL, run_conn_mail, give_vbytes},
    /* the log */
    {"log", 0, read_log, run_log, give_vtext},
    {"work", 0, read_log, run_work, give_vtext},
    {"archive", 0, read_archive, run_archive, give_vbytes},
    {"fs", 0, read_archive, run_fs, give_vbytes},
    {"family", 0, read_versions, run_family, give_vtext}, {"perms", 0, read_versions, run_perms, give_vtext},
};

static napi_value js_set_error(napi_env env, napi_callback_info info) {         /* setError(class): new class(message, code, kind, reply) is what a call throws */
    napi_value a[1]; size_t n = 1; napi_ref r; void *was = NULL;
    if (napi_get_cb_info(env, info, &n, a, NULL, NULL) != napi_ok || js_type(env, a[0]) != napi_function || napi_create_reference(env, a[0], 1, &r) != napi_ok) return NULL;
    if (napi_get_instance_data(env, &was) == napi_ok && was) napi_delete_reference(env, (napi_ref)was);
    napi_set_instance_data(env, r, NULL, NULL);
    return NULL;
}
static int js_function(napi_env env, napi_value exports, const char *name, napi_callback f, const void *data) {
    napi_value v;
    return napi_create_function(env, name, NAPI_AUTO_LENGTH, f, (void *)(uintptr_t)data, &v) == napi_ok && napi_set_named_property(env, exports, name, v) == napi_ok ? 0 : -1;
}

NAPI_MODULE_INIT() {
    vgo_start();
    for (size_t k = 0; k < sizeof js_calls / sizeof *js_calls; k++) {
        char name[64];
        snprintf(name, sizeof name, "%sAsync", js_calls[k].name);
        if (js_function(env, exports, js_calls[k].name, js_sync, &js_calls[k]) || js_function(env, exports, name, js_async, &js_calls[k])) return NULL;
    }
    if (js_function(env, exports, "close", js_close_call, NULL) || js_function(env, exports, "dbStop", js_db_stop, NULL) || js_function(env, exports, "logTo", js_log_to, NULL)
        || js_function(env, exports, "setError", js_set_error, NULL) || vts_enums(env, exports)) return NULL;
    return exports;
}
