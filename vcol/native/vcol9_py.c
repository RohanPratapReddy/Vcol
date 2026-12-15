/* VCL9 Python extension (vcol._vcolc): the whole boundary between Python objects and the C engine / writer.
 *
 *   write_columns(path, {name: values}, ...)  -> dict       one-call writer (values: ndarray, masked array, list, tuple, object array, Arrow array)
 *   SpillWriter(...)  .push(columns) .finish() .abort()    tables of any size, spilled to disk by C
 *   Reader(path, workers, cache_mb, version)               snapshot reader: rows_many / select_many / read / stats, results built here as NumPy
 *                                                          arrays, masked arrays, Arrow large_string arrays (Arrow C data interface) or str objects
 *
 * Python arguments are parsed here (strings, datetimes, numbers, dicts, lists) and results are created here; the Python files only forward calls.
 * The library functions of vcol9_read.c / vcol9_engine.c / vcol9_write.c are compiled into this module and are also reachable through ctypes
 * (the same loaded object), so locks and caches are shared. The GIL is released around every long C call.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <structmember.h>
#define NPY_NO_DEPRECATED_API NPY_1_7_API_VERSION
#include <numpy/arrayobject.h>
#include <numpy/arrayscalars.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "vcol9_engine.h"
#include "vcol9_read.h"
#include "vcol9_write.h"

/* ------------------------------------------------------------------ errors */
static PyObject *layout_error(void) {
    static PyObject *cls = NULL;
    if (!cls) {
        PyObject *m = PyImport_ImportModule("vcol.core");
        if (m) { cls = PyObject_GetAttrString(m, "LayoutError"); Py_DECREF(m); }
        if (!cls) { PyErr_Clear(); cls = PyExc_ValueError; Py_INCREF(cls); }
    }
    return cls;
}
static PyObject *fail(const char *fmt, ...) {
    char buf[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    PyErr_SetString(layout_error(), buf);
    return NULL;
}

/* ------------------------------------------------------------------ column input */
#define MAXOWN 12
typedef struct {
    V9TCol c;
    void *own[MAXOWN]; int nown;
    PyObject *refs[MAXOWN]; int nrefs;
} ColIn;

static int own_ptr(ColIn *x, void *p) { if (x->nown >= MAXOWN) { free(p); return -1; } x->own[x->nown++] = p; return 0; }
static int own_ref(ColIn *x, PyObject *o) { if (x->nrefs >= MAXOWN) { Py_DECREF(o); return -1; } x->refs[x->nrefs++] = o; return 0; }
static void colin_free(ColIn *x) {
    for (int i = 0; i < x->nown; i++) free(x->own[i]);
    for (int i = 0; i < x->nrefs; i++) Py_DECREF(x->refs[i]);
    x->nown = x->nrefs = 0;
}

static PyObject *np_ma_getdata, *np_ma_getmaskarray, *np_ma_masked_array, *np_array, *MaskedArrayType;
static const char *UNIT_NAMES[10] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};

static int unit_index(const char *s) {
    for (int i = 0; i < 10; i++) if (!strcmp(UNIT_NAMES[i], s)) return i;
    return -1;
}

/* mask (bool ndarray, 1 = masked) -> validity bytes, or NULL when nothing is masked. -1 on error. */
static int valid_from_mask(PyObject *mask, uint64_t n, ColIn *x, const uint8_t **out) {
    *out = NULL;
    if (!mask) return 0;
    PyArrayObject *m = (PyArrayObject *)PyArray_FROM_OTF(mask, NPY_BOOL, NPY_ARRAY_C_CONTIGUOUS);
    if (!m) return -1;
    if ((uint64_t)PyArray_SIZE(m) != n) { Py_DECREF(m); fail("mask length differs from the data"); return -1; }
    const uint8_t *p = PyArray_DATA(m);
    int any = 0;
    for (uint64_t i = 0; i < n && !any; i++) any = p[i] != 0;
    if (!any) { Py_DECREF(m); return 0; }
    uint8_t *v = malloc(n + 1);
    if (!v) { Py_DECREF(m); PyErr_NoMemory(); return -1; }
    for (uint64_t i = 0; i < n; i++) v[i] = p[i] == 0;
    Py_DECREF(m);
    if (own_ptr(x, v)) { PyErr_NoMemory(); return -1; }
    *out = v;
    return 0;
}

/* items: n PyObject pointers (an object array's data or a list's items); sel = validity from a mask or NULL (masked items are ignored) */
static int col_from_objects(PyObject *const *items, uint64_t n, const uint8_t *sel, ColIn *x, PyObject *source) {
    int mode = 0;                                           /* 1 strings, 2 numbers, 0 undecided */
    uint64_t nvalid = 0;
    for (uint64_t i = 0; i < n; i++) {
        PyObject *o = items[i];
        if (o == Py_None || (sel && !sel[i])) continue;
        mode = PyUnicode_Check(o) ? 1 : (PyBool_Check(o) || PyLong_Check(o) || PyFloat_Check(o)) ? 2 : -1;
        break;
    }
    uint8_t *valid = malloc(n + 1);
    if (!valid) { PyErr_NoMemory(); return -1; }
    if (own_ptr(x, valid)) { PyErr_NoMemory(); return -1; }
    if (mode == 1) {
        const char **ptr = malloc((n + 1) * sizeof *ptr);
        int64_t *len = malloc((n + 1) * 8), *off = malloc((n + 1) * 8);
        if (!ptr || !len || !off) { free(ptr); free(len); free(off); PyErr_NoMemory(); return -1; }
        uint64_t total = 0;
        int ok = 1;
        for (uint64_t i = 0; i < n && ok; i++) {
            PyObject *o = items[i];
            ptr[i] = NULL; len[i] = 0; valid[i] = 0;
            if (o == Py_None || (sel && !sel[i])) continue;
            if (!PyUnicode_Check(o)) { ok = 0; break; }
            Py_ssize_t sz;
            const char *s = PyUnicode_AsUTF8AndSize(o, &sz);
            if (!s) { free(ptr); free(len); free(off); PyErr_Clear(); fail("string is not valid Unicode (lone surrogate)"); return -1; }
            ptr[i] = s; len[i] = sz; valid[i] = 1; total += (uint64_t)sz; nvalid++;
        }
        if (ok) {
            uint8_t *buf = malloc(total + 8);
            if (!buf) { free(ptr); free(len); free(off); PyErr_NoMemory(); return -1; }
            uint64_t o = 0;
            for (uint64_t i = 0; i < n; i++) { off[i] = (int64_t)o; if (len[i]) { memcpy(buf + o, ptr[i], (size_t)len[i]); o += (uint64_t)len[i]; } }
            off[n] = (int64_t)o;
            free(ptr); free(len);
            if (own_ptr(x, off) || own_ptr(x, buf)) { PyErr_NoMemory(); return -1; }
            x->c.kind = V9T_TEXT_ARROW; x->c.offsets = off; x->c.text = buf;
            x->c.valid = nvalid == n ? NULL : valid;
            return 0;
        }
        free(ptr); free(len); free(off);
        mode = -1;
    } else if (mode == 2) {
        int64_t *iv = malloc((n + 1) * 8);
        double *dv = malloc((n + 1) * 8);
        if (!iv || !dv) { free(iv); free(dv); PyErr_NoMemory(); return -1; }
        int any_float = 0, any_int = 0, any_bool = 0, ok = 1;
        for (uint64_t i = 0; i < n && ok; i++) {
            PyObject *o = items[i];
            iv[i] = 0; dv[i] = 0; valid[i] = 0;
            if (o == Py_None || (sel && !sel[i])) continue;
            if (PyBool_Check(o)) { iv[i] = o == Py_True; dv[i] = (double)iv[i]; any_bool = 1; }
            else if (PyLong_Check(o)) {
                int ovf = 0;
                long long v = PyLong_AsLongLongAndOverflow(o, &ovf);
                if (ovf || (v == -1 && PyErr_Occurred())) { PyErr_Clear(); ok = 0; break; }
                iv[i] = v; dv[i] = (double)v; any_int = 1;
            } else if (PyFloat_Check(o)) { dv[i] = PyFloat_AS_DOUBLE(o); any_float = 1; }
            else { ok = 0; break; }
            valid[i] = 1; nvalid++;
        }
        if (ok) {
            x->c.valid = nvalid == n ? NULL : valid;
            if (nvalid == 0) { memset(iv, 0, n * 8); x->c.kind = V9T_NUM; x->c.dtype = 4; x->c.data = iv; free(dv); return own_ptr(x, iv) ? (PyErr_NoMemory(), -1) : 0; }
            if (any_float) { x->c.kind = V9T_NUM; x->c.dtype = 10; x->c.data = dv; free(iv); return own_ptr(x, dv) ? (PyErr_NoMemory(), -1) : 0; }
            if (any_bool && !any_int) {
                uint8_t *b = malloc(n + 8);
                if (!b) { free(iv); free(dv); PyErr_NoMemory(); return -1; }
                for (uint64_t i = 0; i < n; i++) b[i] = (uint8_t)(iv[i] != 0);
                x->c.kind = V9T_BOOL; x->c.data = b; free(iv); free(dv);
                return own_ptr(x, b) ? (PyErr_NoMemory(), -1) : 0;
            }
            x->c.kind = V9T_NUM; x->c.dtype = 4; x->c.data = iv; free(dv);
            return own_ptr(x, iv) ? (PyErr_NoMemory(), -1) : 0;
        }
        free(iv); free(dv);
        mode = -1;
    }
    if (mode == 0) {                                        /* every item is null */
        int64_t *z = calloc(n + 1, 8);
        if (!z || own_ptr(x, z)) { PyErr_NoMemory(); return -1; }
        memset(valid, 0, n);
        x->c.kind = V9T_NUM; x->c.dtype = 4; x->c.data = z; x->c.valid = valid;
        return 0;
    }
    (void)source;
    return 1;                                               /* not handled here: the caller lets NumPy decide */
}

static int col_from_array(PyArrayObject *arr, const uint8_t *valid, ColIn *x, const char *name);

/* objects NumPy has to interpret (datetimes, numpy scalars, ...): np.array(list with 0 for nulls) */
static int col_via_numpy(PyObject *const *items, uint64_t n, const uint8_t *sel, ColIn *x, const char *name) {
    PyObject *lst = PyList_New((Py_ssize_t)n);
    if (!lst) return -1;
    uint8_t *valid = malloc(n + 1);
    if (!valid) { Py_DECREF(lst); PyErr_NoMemory(); return -1; }
    if (own_ptr(x, valid)) { Py_DECREF(lst); PyErr_NoMemory(); return -1; }
    int any_null = 0;
    for (uint64_t i = 0; i < n; i++) {
        PyObject *o = items[i];
        int isnull = o == Py_None || (sel && !sel[i]);
        valid[i] = !isnull;
        any_null |= isnull;
        PyObject *put = isnull ? PyLong_FromLong(0) : (Py_INCREF(o), o);
        if (!put) { Py_DECREF(lst); return -1; }
        PyList_SET_ITEM(lst, (Py_ssize_t)i, put);
    }
    PyObject *a = PyObject_CallFunctionObjArgs(np_array, lst, NULL);
    Py_DECREF(lst);
    if (!a) { PyErr_Clear(); return (fail("%s: unsupported object column", name), -1); }
    if (own_ref(x, a)) return -1;
    if (!PyArray_Check(a) || PyArray_TYPE((PyArrayObject *)a) == NPY_OBJECT) return (fail("%s: unsupported object column", name), -1);
    return col_from_array((PyArrayObject *)a, any_null ? valid : NULL, x, name);
}

static int col_from_array(PyArrayObject *arr, const uint8_t *valid, ColIn *x, const char *name) {
    if (PyArray_NDIM(arr) != 1) return (fail("%s: columns must be one-dimensional", name), -1);
    uint64_t n = (uint64_t)PyArray_SIZE(arr);
    char kind = PyArray_DESCR(arr)->kind;
    if (kind == 'O') {
        PyArrayObject *c = PyArray_GETCONTIGUOUS(arr);
        if (!c) return -1;
        if (own_ref(x, (PyObject *)c)) return -1;
        PyObject *const *items = PyArray_DATA(c);
        int r = col_from_objects(items, n, valid, x, (PyObject *)arr);
        if (r <= 0) return r;
        return col_via_numpy(items, n, valid, x, name);
    }
    if (kind == 'S') {                                      /* bytes -> str */
        PyObject *s = PyObject_CallMethod((PyObject *)arr, "astype", "s", "U");
        if (!s || own_ref(x, s)) return -1;
        return col_from_array((PyArrayObject *)s, valid, x, name);
    }
    if (PyArray_DESCR(arr)->byteorder == '>') {
        PyObject *dt = PyObject_CallMethod((PyObject *)PyArray_DESCR(arr), "newbyteorder", "s", "<");
        PyObject *s = dt ? PyObject_CallMethod((PyObject *)arr, "astype", "O", dt) : NULL;
        Py_XDECREF(dt);
        if (!s || own_ref(x, s)) return -1;
        return col_from_array((PyArrayObject *)s, valid, x, name);
    }
    PyArrayObject *c = PyArray_GETCONTIGUOUS(arr);
    if (!c) return -1;
    if (own_ref(x, (PyObject *)c)) return -1;
    const void *data = PyArray_DATA(c);
    x->c.valid = valid;
    if (kind == 'U') { x->c.kind = V9T_TEXT_UCS4; x->c.data = data; x->c.width = (uint32_t)(PyArray_ITEMSIZE(c) / 4); if (!x->c.width) x->c.width = 1; return 0; }
    if (kind == 'b') { x->c.kind = V9T_BOOL; x->c.data = data; return 0; }
    if (kind == 'M') {
        PyObject *dt = PyObject_GetAttrString((PyObject *)c, "dtype"), *nm = dt ? PyObject_GetAttrString(dt, "name") : NULL;
        Py_XDECREF(dt);
        if (!nm) return -1;
        const char *s = PyUnicode_AsUTF8(nm), *lb = s ? strchr(s, '[') : NULL;
        int u = -1;
        if (lb) { char tmp[8] = {0}; const char *rb = strchr(lb, ']'); if (rb && rb - lb - 1 < 7) { memcpy(tmp, lb + 1, (size_t)(rb - lb - 1)); u = unit_index(tmp); } }
        Py_DECREF(nm);
        if (u < 0) return (fail("%s: unsupported datetime unit", name), -1);
        x->c.kind = V9T_DATETIME; x->c.unit = u; x->c.data = data; x->c.valid = NULL;
        return 0;
    }
    if (kind == 'i' || kind == 'u' || kind == 'f') {
        int sz = (int)PyArray_ITEMSIZE(c), code = 0;
        if (kind == 'i') code = sz == 1 ? 1 : sz == 2 ? 2 : sz == 4 ? 3 : sz == 8 ? 4 : 0;
        else if (kind == 'u') code = sz == 1 ? 5 : sz == 2 ? 6 : sz == 4 ? 7 : sz == 8 ? 8 : 0;
        else code = sz == 4 ? 9 : sz == 8 ? 10 : 0;
        if (!code) return (fail("%s: unsupported dtype %c%d", name, kind, sz), -1);
        x->c.kind = V9T_NUM; x->c.dtype = code; x->c.data = data;
        return 0;
    }
    return (fail("%s: unsupported dtype (kind %c)", name, kind), -1);
}

/* Arrow C data interface (https://arrow.apache.org/docs/format/CDataInterface.html) */
struct ArrowSchema {
    const char *format, *name, *metadata;
    int64_t flags, n_children;
    struct ArrowSchema **children, *dictionary;
    void (*release)(struct ArrowSchema *);
    void *private_data;
};
struct ArrowArray {
    int64_t length, null_count, offset, n_buffers, n_children;
    const void **buffers;
    struct ArrowArray **children, *dictionary;
    void (*release)(struct ArrowArray *);
    void *private_data;
};

/* string / large_string Arrow arrays handed over through __arrow_c_array__ (no copy for large_string) */
static int col_from_arrow(PyObject *v, ColIn *x, const char *name, uint64_t *n_out) {
    PyObject *pair = PyObject_CallMethod(v, "__arrow_c_array__", NULL);
    if (!pair) { PyErr_Clear(); return 1; }
    if (!PyTuple_Check(pair) || PyTuple_GET_SIZE(pair) != 2) { Py_DECREF(pair); return 1; }
    struct ArrowSchema *sc = PyCapsule_GetPointer(PyTuple_GET_ITEM(pair, 0), "arrow_schema");
    struct ArrowArray *ar = PyCapsule_GetPointer(PyTuple_GET_ITEM(pair, 1), "arrow_array");
    if (!sc || !ar) { PyErr_Clear(); Py_DECREF(pair); return 1; }
    int large = !strcmp(sc->format, "U"), small = !strcmp(sc->format, "u");
    if ((!large && !small) || ar->offset != 0 || ar->n_buffers != 3 || ar->length < 0) { Py_DECREF(pair); return 1; }
    uint64_t n = (uint64_t)ar->length;
    const uint8_t *bitmap = ar->buffers[0];
    const void *offs = ar->buffers[1];
    const uint8_t *text = ar->buffers[2];
    static const uint8_t zero8[16];
    if (!offs) { Py_DECREF(pair); return 1; }
    if (own_ref(x, pair)) return -1;                         /* keeps the capsules (and so the buffers) alive until the write is done */
    if (small) {
        int64_t *o64 = malloc((n + 1) * 8);
        if (!o64 || own_ptr(x, o64)) { PyErr_NoMemory(); return -1; }
        const int32_t *o32 = offs;
        for (uint64_t i = 0; i <= n; i++) o64[i] = o32[i];
        offs = o64;
    }
    x->c.kind = V9T_TEXT_ARROW;
    x->c.offsets = offs;
    x->c.text = text ? text : zero8;
    x->c.valid_bits = ar->null_count == 0 ? NULL : bitmap;
    *n_out = n;
    (void)name;
    return 0;
}

/* One user column -> V9TCol (x owns what has to stay alive until the C call returns). *n_out = rows. 0 ok, -1 error with a Python exception set. */
static int col_from_py(PyObject *name_obj, PyObject *v, ColIn *x, uint64_t *n_out) {
    memset(x, 0, sizeof *x);
    Py_ssize_t nl;
    const char *name = PyUnicode_Check(name_obj) ? PyUnicode_AsUTF8AndSize(name_obj, &nl) : NULL;
    if (!name || !nl || name[0] == 0) { PyErr_Clear(); return (fail("bad column name %R", name_obj), -1); }
    x->c.name = name; x->c.name_len = (uint32_t)nl;
    PyObject *cur = NULL, *mask = NULL;
    int ismasked = PyObject_IsInstance(v, MaskedArrayType);
    if (ismasked < 0) return -1;
    if (ismasked) {
        cur = PyObject_CallFunctionObjArgs(np_ma_getdata, v, NULL);
        mask = PyObject_CallFunctionObjArgs(np_ma_getmaskarray, v, NULL);
        if (!cur || !mask) { Py_XDECREF(cur); Py_XDECREF(mask); return -1; }
        if (own_ref(x, cur) || own_ref(x, mask)) return -1;
    } else { Py_INCREF(v); cur = v; if (own_ref(x, cur)) return -1; }
    const uint8_t *valid = NULL;
    if (PyList_Check(cur) || PyTuple_Check(cur)) {
        PyObject *seq = PySequence_Fast(cur, "column");
        if (!seq || own_ref(x, seq)) return -1;
        uint64_t n = (uint64_t)PySequence_Fast_GET_SIZE(seq);
        *n_out = n;
        if (valid_from_mask(mask, n, x, &valid)) return -1;
        PyObject *const *items = PySequence_Fast_ITEMS(seq);
        int r = col_from_objects(items, n, valid, x, cur);
        if (r < 0) return -1;
        if (r == 0) return 0;
        return col_via_numpy(items, n, valid, x, name) < 0 ? -1 : 0;
    }
    if (!PyArray_Check(cur) && PyObject_HasAttrString(cur, "__arrow_c_array__") && !mask) {
        int r = col_from_arrow(cur, x, name, n_out);
        if (r <= 0) return r;
    }
    PyArrayObject *arr;
    if (PyArray_Check(cur)) { arr = (PyArrayObject *)cur; Py_INCREF(arr); }
    else arr = (PyArrayObject *)PyArray_FROM_O(cur);
    if (!arr || own_ref(x, (PyObject *)arr)) return -1;
    uint64_t n = PyArray_NDIM(arr) == 1 ? (uint64_t)PyArray_SIZE(arr) : 0;
    if (PyArray_NDIM(arr) != 1) return (fail("%s: columns must be one-dimensional", name), -1);
    *n_out = n;
    if (valid_from_mask(mask, n, x, &valid)) return -1;
    return col_from_array(arr, valid, x, name);
}

/* dict {name: values} -> ColIn array */
static int cols_from_dict(PyObject *columns, ColIn **out, uint32_t *ncols, uint64_t *nrows) {
    if (!PyDict_Check(columns)) return (fail("columns must be a dict {name: values}"), -1);
    Py_ssize_t nc = PyDict_Size(columns);
    if (nc <= 0) return (fail("empty table"), -1);
    ColIn *cols = calloc((size_t)nc, sizeof *cols);
    if (!cols) { PyErr_NoMemory(); return -1; }
    Py_ssize_t pos = 0, i = 0;
    PyObject *k, *v;
    uint64_t rows = 0;
    while (PyDict_Next(columns, &pos, &k, &v)) {
        uint64_t n = 0;
        if (col_from_py(k, v, &cols[i], &n)) { for (Py_ssize_t j = 0; j <= i; j++) colin_free(&cols[j]); free(cols); return -1; }
        if (i == 0) rows = n;
        else if (n != rows) { for (Py_ssize_t j = 0; j <= i; j++) colin_free(&cols[j]); free(cols); return (fail("columns of one chunk have different lengths"), -1); }
        i++;
    }
    *out = cols; *ncols = (uint32_t)nc; *nrows = rows;
    return 0;
}

static void cols_free(ColIn *cols, uint32_t nc) {
    for (uint32_t i = 0; i < nc; i++) colin_free(&cols[i]);
    free(cols);
}

static int cluster_index(PyObject *columns, PyObject *cluster_by, int *idx) {
    *idx = -1;
    if (!cluster_by || cluster_by == Py_None) return 0;
    Py_ssize_t pos = 0, i = 0;
    PyObject *k, *v;
    while (PyDict_Next(columns, &pos, &k, &v)) { int eq = PyObject_RichCompareBool(k, cluster_by, Py_EQ); if (eq < 0) return -1; if (eq) { *idx = (int)i; return 0; } i++; }
    return (fail("cluster_by column %R not found", cluster_by), -1);
}

static V9TOpts make_opts(int level, int store_level, int allow, unsigned threads, int scale_level, int raw_text, int decide_level, int cluster) {
    V9TOpts o;
    memset(&o, 0, sizeof o);
    o.w = (V9WOpts){level, store_level, decide_level, allow, threads};
    o.raw_text = raw_text; o.cluster_col = cluster; o.scale_level = scale_level;
    return o;
}

/* explicit signature handling (PyArg_ParseTuple with FSConverter needs the object kept alive) */
static PyObject *write_columns_impl(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *pathobj, *columns, *cluster_by = Py_None;
    int level, store_level, allow, scale_level = 14, raw_text = 0, decide_level = -1;
    unsigned threads = 0;
    if (!PyArg_ParseTuple(args, "OOiii|IipOi", &pathobj, &columns, &level, &store_level, &allow, &threads, &scale_level, &raw_text, &cluster_by, &decide_level)) return NULL;
    PyObject *pb = PyOS_FSPath(pathobj);
    if (!pb) return NULL;
    PyObject *enc = PyUnicode_EncodeFSDefault(pb);
    Py_DECREF(pb);
    if (!enc) return NULL;
    ColIn *cols = NULL;
    uint32_t nc = 0;
    uint64_t rows = 0;
    int cc;
    if (cols_from_dict(columns, &cols, &nc, &rows) || cluster_index(columns, cluster_by, &cc)) { Py_DECREF(enc); if (cols) cols_free(cols, nc); return NULL; }
    if (!rows) { cols_free(cols, nc); Py_DECREF(enc); return fail("empty table"); }
    V9TCol *tc = malloc(nc * sizeof *tc);
    if (!tc) { cols_free(cols, nc); Py_DECREF(enc); return PyErr_NoMemory(); }
    for (uint32_t i = 0; i < nc; i++) tc[i] = cols[i].c;
    V9TOpts o = make_opts(level, store_level, allow, threads, scale_level, raw_text, decide_level, cc);
    char err[400] = {0};
    uint64_t size = 0;
    int rc;
    const char *cpath = PyBytes_AS_STRING(enc);
    Py_BEGIN_ALLOW_THREADS
    rc = v9t_write(cpath, tc, nc, rows, &o, &size, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(tc);
    cols_free(cols, nc);
    Py_DECREF(enc);
    if (rc) return fail("%s", err);
    return Py_BuildValue("{s:K,s:K,s:I}", "file", (unsigned long long)size, "rows", (unsigned long long)rows, "columns", nc);
}

/* ------------------------------------------------------------------ SpillWriter */
typedef struct {
    PyObject_HEAD
    V9Spill *s;
    char *path;
    V9TOpts opt;
    PyObject *cluster_by;
    uint64_t rows;
    PyObject *names;
} SpillObj;

static int spill_init(SpillObj *self, PyObject *args, PyObject *kw) {
    (void)kw;
    PyObject *pathobj, *cluster_by = Py_None;
    int level, store_level, allow, scale_level = 14, raw_text = 0, decide_level = -1;
    unsigned threads = 0;
    if (!PyArg_ParseTuple(args, "Oiii|IipiO", &pathobj, &level, &store_level, &allow, &threads, &scale_level, &raw_text, &decide_level, &cluster_by)) return -1;
    PyObject *pb = PyOS_FSPath(pathobj);
    PyObject *enc = pb ? PyUnicode_EncodeFSDefault(pb) : NULL;
    Py_XDECREF(pb);
    if (!enc) return -1;
    self->path = strdup(PyBytes_AS_STRING(enc));
    Py_DECREF(enc);
    if (!self->path) { PyErr_NoMemory(); return -1; }
    self->opt = make_opts(level, store_level, allow, threads, scale_level, raw_text, decide_level, -1);
    Py_INCREF(cluster_by);
    self->cluster_by = cluster_by;
    return 0;
}

static void spill_dealloc(SpillObj *self) {
    if (self->s) v9s_abort(self->s);
    free(self->path);
    Py_XDECREF(self->cluster_by);
    Py_XDECREF(self->names);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *spill_abort(SpillObj *self, PyObject *noargs) {
    (void)noargs;
    if (self->s) { v9s_abort(self->s); self->s = NULL; }
    Py_RETURN_NONE;
}

static PyObject *spill_push(SpillObj *self, PyObject *columns) {
    ColIn *cols = NULL;
    uint32_t nc = 0;
    uint64_t rows = 0;
    if (cols_from_dict(columns, &cols, &nc, &rows)) { spill_abort(self, NULL); return NULL; }
    if (!self->s) {
        int cc;
        if (cluster_index(columns, self->cluster_by, &cc)) { cols_free(cols, nc); return NULL; }
        self->opt.cluster_col = cc;
        self->s = v9s_open(self->path, &self->opt);
        if (!self->s) { cols_free(cols, nc); return PyErr_NoMemory(); }
        self->names = PyDict_Keys(columns);
    }
    V9TCol *tc = malloc(nc * sizeof *tc);
    if (!tc) { cols_free(cols, nc); return PyErr_NoMemory(); }
    for (uint32_t i = 0; i < nc; i++) tc[i] = cols[i].c;
    char err[400] = {0};
    int rc;
    V9Spill *s = self->s;
    Py_BEGIN_ALLOW_THREADS
    rc = v9s_push(s, tc, nc, rows, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(tc);
    cols_free(cols, nc);
    if (rc) { spill_abort(self, NULL); return fail("%s", err); }
    self->rows += rows;
    Py_RETURN_NONE;
}

static PyObject *spill_finish(SpillObj *self, PyObject *noargs) {
    (void)noargs;
    if (!self->s) return fail("empty table");
    V9Spill *s = self->s;
    self->s = NULL;
    char err[400] = {0};
    uint64_t size = 0;
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = v9s_finish(s, &size, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) return fail("%s", err);
    return Py_BuildValue("{s:K,s:K,s:n}", "file", (unsigned long long)size, "rows", (unsigned long long)self->rows, "columns", PyList_GET_SIZE(self->names));
}

static PyMethodDef spill_methods[] = {
    {"push", (PyCFunction)spill_push, METH_O, "append a chunk {name: values}"},
    {"finish", (PyCFunction)spill_finish, METH_NOARGS, "write the file from the spilled chunks"},
    {"abort", (PyCFunction)spill_abort, METH_NOARGS, "discard the spill files"},
    {NULL, NULL, 0, NULL}};

static PyTypeObject SpillType = {PyVarObject_HEAD_INIT(NULL, 0).tp_name = "vcol._vcolc.SpillWriter", .tp_basicsize = sizeof(SpillObj), .tp_dealloc = (destructor)spill_dealloc,
                                 .tp_flags = Py_TPFLAGS_DEFAULT, .tp_methods = spill_methods, .tp_init = (initproc)spill_init, .tp_new = PyType_GenericNew};

/* ------------------------------------------------------------------ Arrow export (large_string arrays built in C) */
typedef struct { uint8_t *bitmap; uint64_t *offsets; uint8_t *data; const void *bufs[3]; } ArrowPriv;

static void arrow_array_release(struct ArrowArray *a) {
    ArrowPriv *p = a->private_data;
    free(p->bitmap); free(p->offsets); free(p->data); free(p);
    a->release = NULL;
}
static void arrow_schema_release(struct ArrowSchema *s) { s->release = NULL; }

static void cap_array_free(PyObject *cap) {
    struct ArrowArray *a = PyCapsule_GetPointer(cap, "arrow_array");
    if (a) { if (a->release) a->release(a); free(a); }
}
static void cap_schema_free(PyObject *cap) {
    struct ArrowSchema *s = PyCapsule_GetPointer(cap, "arrow_schema");
    if (s) { if (s->release) s->release(s); free(s); }
}

/* takes ownership of offsets and data (malloc'ed); valid: n bytes, 1 = not null, or NULL */
static PyObject *arrow_large_string(uint64_t n, const uint8_t *valid, uint64_t *offsets, uint8_t *data) {
    static PyObject *arrcls = NULL;
    if (!arrcls) {
        PyObject *pa = PyImport_ImportModule("pyarrow");
        if (!pa) { free(offsets); free(data); return NULL; }
        arrcls = PyObject_GetAttrString(pa, "Array");
        Py_DECREF(pa);
        if (!arrcls) { free(offsets); free(data); return NULL; }
    }
    ArrowPriv *p = calloc(1, sizeof *p);
    struct ArrowArray *a = calloc(1, sizeof *a);
    struct ArrowSchema *s = calloc(1, sizeof *s);
    if (!p || !a || !s) { free(p); free(a); free(s); free(offsets); free(data); return PyErr_NoMemory(); }
    int64_t nulls = 0;
    if (valid) {
        p->bitmap = calloc((n + 7) / 8 + 1, 1);
        if (!p->bitmap) { free(p); free(a); free(s); free(offsets); free(data); return PyErr_NoMemory(); }
        for (uint64_t i = 0; i < n; i++) { if (valid[i]) p->bitmap[i >> 3] |= (uint8_t)(1u << (i & 7)); else nulls++; }
    }
    p->offsets = offsets; p->data = data;
    p->bufs[0] = nulls ? p->bitmap : NULL; p->bufs[1] = offsets; p->bufs[2] = data;
    a->length = (int64_t)n; a->null_count = nulls; a->offset = 0; a->n_buffers = 3; a->n_children = 0; a->buffers = p->bufs;
    a->release = arrow_array_release; a->private_data = p;
    s->format = "U"; s->name = ""; s->flags = 2; s->release = arrow_schema_release;       /* flag 2 = nullable */
    PyObject *ca = PyCapsule_New(a, "arrow_array", cap_array_free), *cs = PyCapsule_New(s, "arrow_schema", cap_schema_free);
    if (!ca || !cs) { Py_XDECREF(ca); Py_XDECREF(cs); return NULL; }
    PyObject *r = PyObject_CallMethod(arrcls, "_import_from_c_capsule", "OO", cs, ca);
    Py_DECREF(ca);
    Py_DECREF(cs);
    return r;
}

/* ------------------------------------------------------------------ Reader */
typedef struct {
    PyObject_HEAD
    V9Engine *e;
    PyObject *names, *files, *bounds;
    uint64_t version, nrows;
} ReaderObj;

static PyObject *eng_error(int rc, const char *msg) {
    (void)rc;
    return fail("%s", msg);
}

static int reader_init(ReaderObj *self, PyObject *args, PyObject *kw) {
    (void)kw;
    PyObject *pathobj;
    unsigned workers = 0;
    double cache_mb = 256;
    unsigned long long version = 0;
    if (!PyArg_ParseTuple(args, "O|IdK", &pathobj, &workers, &cache_mb, &version)) return -1;
    PyObject *pb = PyOS_FSPath(pathobj);
    PyObject *enc = pb ? PyUnicode_EncodeFSDefault(pb) : NULL;
    Py_XDECREF(pb);
    if (!enc) return -1;
    char err[400] = {0};
    V9Engine *e;
    const char *cpath = PyBytes_AS_STRING(enc);
    uint64_t cache = (uint64_t)(cache_mb * (1 << 20));
    Py_BEGIN_ALLOW_THREADS
    e = v9e_open(cpath, workers, cache, version, err, sizeof err);
    Py_END_ALLOW_THREADS
    Py_DECREF(enc);
    if (!e) { eng_error(0, err); return -1; }
    self->e = e;
    self->version = v9e_version(e);
    self->nrows = v9e_nrows(e);
    uint32_t ns = v9e_nsegments(e), nc = v9e_ncols(e);
    self->files = PyList_New(ns);
    self->names = PyList_New(0);
    npy_intp bn = (npy_intp)ns + 1;
    self->bounds = PyArray_SimpleNew(1, &bn, NPY_INT64);
    if (!self->files || !self->names || !self->bounds) return -1;
    int64_t *b = PyArray_DATA((PyArrayObject *)self->bounds);
    b[0] = 0;
    for (uint32_t i = 0; i < ns; i++) {
        PyList_SET_ITEM(self->files, i, PyUnicode_FromString(v9e_segment_file(e, i)));
        b[i + 1] = b[i] + (int64_t)v9e_segment_rows(e, i);
    }
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t l;
        const char *nm = v9e_col_name(e, i, &l);
        if (l && nm[0] == 0) continue;                         /* validity and permutation columns are internal */
        PyObject *s = PyUnicode_DecodeUTF8(nm, l, "strict");
        if (!s || PyList_Append(self->names, s)) { Py_XDECREF(s); return -1; }
        Py_DECREF(s);
    }
    return 0;
}

static PyObject *reader_close(ReaderObj *self, PyObject *noargs) {
    (void)noargs;
    if (self->e) { V9Engine *e = self->e; self->e = NULL; Py_BEGIN_ALLOW_THREADS v9e_close(e); Py_END_ALLOW_THREADS }
    Py_RETURN_NONE;
}

static void reader_dealloc(ReaderObj *self) {
    if (self->e) v9e_close(self->e);
    Py_XDECREF(self->names); Py_XDECREF(self->files); Py_XDECREF(self->bounds);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *reader_enter(ReaderObj *self, PyObject *noargs) { (void)noargs; Py_INCREF(self); return (PyObject *)self; }
static PyObject *reader_exit(ReaderObj *self, PyObject *args) { (void)args; return reader_close(self, NULL); }

static int check_open(ReaderObj *r) { if (!r->e) { fail("the reader is closed"); return -1; } return 0; }

/* ---- conditions */
typedef struct { V9Where *w; uint32_t *nw; uint32_t nq, total; PyObject *keep; } Conds;

static void conds_free(Conds *c) { free(c->w); free(c->nw); Py_XDECREF(c->keep); memset(c, 0, sizeof *c); }

static int unit_from_npy(int base) {
    switch (base) { case NPY_FR_Y: return 0; case NPY_FR_M: return 1; case NPY_FR_W: return 2; case NPY_FR_D: return 3; case NPY_FR_h: return 4; case NPY_FR_m: return 5;
                    case NPY_FR_s: return 6; case NPY_FR_ms: return 7; case NPY_FR_us: return 8; case NPY_FR_ns: return 9; default: return -2; }
}

/* one value -> V9Where (vt, i, d, s, unit); refs to anything the pointers need are appended to keep */
static int where_value(V9Where *w, PyObject *v, int is_time, PyObject *keep) {
    w->unit = -1;
    if (v == Py_None) { w->vt = V9W_NULL; return 0; }
    if (PyArray_IsScalar(v, Datetime)) {
        PyDatetimeScalarObject *d = (PyDatetimeScalarObject *)v;
        int u = unit_from_npy((int)d->obmeta.base);
        w->vt = V9W_TIME;
        if (d->obval == NPY_DATETIME_NAT) { w->i = INT64_MIN; w->unit = -1; return 0; }
        if (u < 0) { w->vt = V9W_NEVER; return 0; }
        int64_t val;
        if (__builtin_mul_overflow((int64_t)d->obval, (int64_t)d->obmeta.num, &val)) { w->vt = V9W_NEVER; return 0; }
        w->i = val; w->unit = u;
        return 0;
    }
    if (is_time && !PyUnicode_Check(v) && PyObject_HasAttrString(v, "isoformat")) {
        PyObject *s = PyObject_CallMethod(v, "isoformat", NULL);
        if (!s) { PyErr_Clear(); w->vt = V9W_NEVER; return 0; }
        int r = where_value(w, s, is_time, keep);
        if (PyList_Append(keep, s)) { Py_DECREF(s); return -1; }
        Py_DECREF(s);
        return r;
    }
    if (PyUnicode_Check(v)) {
        Py_ssize_t sz;
        const char *s = PyUnicode_AsUTF8AndSize(v, &sz);
        if (!s) { PyErr_Clear(); w->vt = V9W_NEVER; return 0; }       /* lone surrogates: no string table can hold it */
        w->vt = V9W_STR; w->s = (const uint8_t *)s; w->slen = (uint64_t)sz;
        if (PyList_Append(keep, v)) return -1;
        return 0;
    }
    if (PyBool_Check(v) || PyArray_IsScalar(v, Bool)) { w->vt = V9W_BOOL; w->i = PyObject_IsTrue(v) ? 1 : 0; return 0; }
    if (PyLong_Check(v) || PyArray_IsScalar(v, Integer)) {
        PyObject *l = PyNumber_Long(v);
        if (!l) return -1;
        int ovf = 0;
        long long x = PyLong_AsLongLongAndOverflow(l, &ovf);
        Py_DECREF(l);
        if (ovf) { w->vt = V9W_NEVER; return 0; }
        if (x == -1 && PyErr_Occurred()) return -1;
        w->vt = V9W_INT; w->i = x;
        return 0;
    }
    if (PyFloat_Check(v) || PyArray_IsScalar(v, Floating)) { double d = PyFloat_AsDouble(v); if (d == -1.0 && PyErr_Occurred()) return -1; w->vt = V9W_FLOAT; w->d = d; return 0; }
    w->vt = V9W_NEVER;
    return 0;
}

/* wheres: sequence of dict / None */
static int conds_parse(ReaderObj *r, PyObject *wheres, Conds *c) {
    memset(c, 0, sizeof *c);
    PyObject *seq = PySequence_Fast(wheres, "wheres");
    if (!seq) return -1;
    Py_ssize_t nq = PySequence_Fast_GET_SIZE(seq), total = 0;
    for (Py_ssize_t q = 0; q < nq; q++) {
        PyObject *w = PySequence_Fast_GET_ITEM(seq, q);
        if (w != Py_None) { if (!PyDict_Check(w)) { Py_DECREF(seq); return (fail("a condition set must be a dict {column: value}"), -1); } total += PyDict_Size(w); }
    }
    c->nq = (uint32_t)nq; c->total = (uint32_t)total;
    c->w = calloc((size_t)total + 1, sizeof *c->w);
    c->nw = calloc((size_t)nq + 1, sizeof *c->nw);
    c->keep = PyList_New(0);
    if (!c->w || !c->nw || !c->keep) { Py_DECREF(seq); conds_free(c); PyErr_NoMemory(); return -1; }
    uint32_t wi = 0;
    for (Py_ssize_t q = 0; q < nq; q++) {
        PyObject *w = PySequence_Fast_GET_ITEM(seq, q);
        if (w == Py_None) continue;
        Py_ssize_t pos = 0;
        PyObject *k, *v;
        while (PyDict_Next(w, &pos, &k, &v)) {
            Py_ssize_t kl;
            const char *name = PyUnicode_Check(k) ? PyUnicode_AsUTF8AndSize(k, &kl) : NULL;
            if (!name) { Py_DECREF(seq); conds_free(c); PyErr_Clear(); return (fail("column names must be str"), -1); }
            V9ColInfo ci;
            if (v9e_col_find(r->e, name, (uint32_t)kl, &ci) || (kl && name[0] == 0)) { Py_DECREF(seq); conds_free(c); PyErr_SetObject(PyExc_KeyError, k); return -1; }
            c->w[wi].col = name; c->w[wi].col_len = (uint32_t)kl;
            if (PyList_Append(c->keep, k) || where_value(&c->w[wi], v, ci.kind == V9_DATETIME, c->keep)) { Py_DECREF(seq); conds_free(c); return -1; }
            wi++;
            c->nw[q]++;
        }
    }
    Py_DECREF(seq);
    return 0;
}

/* runs the queries on the workers; rows[q] / counts[q] as v9e_query_many */
static int run_queries(ReaderObj *r, Conds *c, uint64_t **rows, uint64_t *counts) {
    char err[400] = {0};
    int rc;
    V9Engine *e = r->e;
    Py_BEGIN_ALLOW_THREADS
    rc = v9e_query_many(e, c->nq, c->nw, c->w, rows, counts, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { eng_error(rc, err); return -1; }
    return 0;
}

static PyObject *reader_rows_many(ReaderObj *self, PyObject *wheres) {
    if (check_open(self)) return NULL;
    Conds c;
    if (conds_parse(self, wheres, &c)) return NULL;
    uint64_t **rows = calloc(c.nq + 1, sizeof *rows), *counts = calloc(c.nq + 1, 8);
    if (!rows || !counts) { free(rows); free(counts); conds_free(&c); return PyErr_NoMemory(); }
    PyObject *out = NULL;
    if (!run_queries(self, &c, rows, counts)) {
        out = PyList_New(c.nq);
        for (uint32_t q = 0; out && q < c.nq; q++) {
            npy_intp n = (npy_intp)counts[q];
            PyObject *a = PyArray_SimpleNew(1, &n, NPY_INT64);
            if (!a) { Py_DECREF(out); out = NULL; break; }
            if (n) memcpy(PyArray_DATA((PyArrayObject *)a), rows[q], (size_t)n * 8);
            PyList_SET_ITEM(out, q, a);
        }
        for (uint32_t q = 0; q < c.nq; q++) v9_free(rows[q]);
    }
    free(rows); free(counts);
    conds_free(&c);
    return out;
}

/* ---- results */
static const int NPY_OF_DTYPE[11] = {0, NPY_INT8, NPY_INT16, NPY_INT32, NPY_INT64, NPY_UINT8, NPY_UINT16, NPY_UINT32, NPY_UINT64, NPY_FLOAT32, NPY_FLOAT64};

static PyObject *masked(PyObject *data, PyObject *mask) {
    PyObject *r = PyObject_CallFunctionObjArgs(np_ma_masked_array, data, mask, NULL);
    Py_DECREF(data);
    Py_DECREF(mask);
    return r;
}

/* the values of column `name` at the ascending global rows (all rows when rows == NULL) */
static PyObject *column_at(ReaderObj *r, PyObject *name_obj, const uint64_t *rows, uint64_t n, int arrow) {
    Py_ssize_t kl;
    const char *name = PyUnicode_Check(name_obj) ? PyUnicode_AsUTF8AndSize(name_obj, &kl) : NULL;
    V9ColInfo ci;
    if (!name || v9e_col_find(r->e, name, (uint32_t)kl, &ci) || (kl && name[0] == 0)) { PyErr_Clear(); PyErr_SetObject(PyExc_KeyError, name_obj); return NULL; }
    if (!rows) n = r->nrows;
    char err[400] = {0};
    int rc = 0;
    V9Engine *e = r->e;
    npy_intp dim = (npy_intp)n;
    PyObject *mask = NULL;
    uint8_t *mbuf = NULL;
    if (ci.valid != V9_NO_COL) {
        mask = PyArray_SimpleNew(1, &dim, NPY_BOOL);
        if (!mask) return NULL;
        mbuf = PyArray_DATA((PyArrayObject *)mask);
    }
    if (ci.kind == V9_TEXT) {
        uint64_t *seq = NULL;
        const uint64_t *rr = rows;
        if (!rows) {                                         /* every row: 0 .. n-1 */
            seq = malloc((n ? n : 1) * 8);
            if (!seq) { Py_XDECREF(mask); return PyErr_NoMemory(); }
            for (uint64_t i = 0; i < n; i++) seq[i] = i;
            rr = seq;
        }
        if (mbuf) {
            Py_BEGIN_ALLOW_THREADS
            rc = v9e_logical(e, ci.valid, rr, n, mbuf, n, NULL, err, sizeof err);       /* validity: 1 = valid */
            Py_END_ALLOW_THREADS
            if (rc) { free(seq); Py_DECREF(mask); eng_error(rc, err); return NULL; }
        }
        uint64_t *off = NULL, dlen = 0;
        uint8_t *data = NULL;
        if (arrow || ci.count) {
            Py_BEGIN_ALLOW_THREADS
            rc = v9e_take_text(e, ci.index, rr, n, &off, &data, &dlen, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc) { free(seq); Py_XDECREF(mask); eng_error(rc, err); return NULL; }
        }
        free(seq);
        if (arrow) {
            PyObject *a = arrow_large_string(n, mbuf, off, data);          /* takes the buffers */
            Py_XDECREF(mask);
            return a;
        }
        PyObject *out = PyArray_SimpleNew(1, &dim, NPY_OBJECT);
        if (!out) { Py_XDECREF(mask); v9_free(off); v9_free(data); return NULL; }
        PyObject **items = PyArray_DATA((PyArrayObject *)out);
        for (uint64_t i = 0; i < n; i++) {
            PyObject *s;
            if (!off || (mbuf && !mbuf[i])) { s = Py_None; Py_INCREF(s); }
            else s = PyUnicode_DecodeUTF8((const char *)data + off[i], (Py_ssize_t)(off[i + 1] - off[i]), "strict");
            if (!s) { Py_DECREF(out); Py_XDECREF(mask); v9_free(off); v9_free(data); return NULL; }
            items[i] = s;
        }
        v9_free(off); v9_free(data);
        Py_XDECREF(mask);
        return out;
    }
    int typenum = ci.kind == V9_SCALED ? NPY_FLOAT64 : ci.kind == V9_BOOL ? NPY_BOOL : (ci.kind == V9_DATETIME ? NPY_INT64 : NPY_OF_DTYPE[ci.dtype]);
    PyObject *out = PyArray_SimpleNew(1, &dim, typenum);
    if (!out) { Py_XDECREF(mask); return NULL; }
    void *buf = PyArray_DATA((PyArrayObject *)out);
    uint64_t bytes = (uint64_t)PyArray_NBYTES((PyArrayObject *)out);
    uint8_t *mk = NULL;
    if (mbuf) mk = mbuf;
    Py_BEGIN_ALLOW_THREADS
    rc = v9e_logical(e, ci.index, rows, n, buf, bytes, mk, err, sizeof err);          /* mask: 1 = null */
    Py_END_ALLOW_THREADS
    if (rc) { Py_DECREF(out); Py_XDECREF(mask); eng_error(rc, err); return NULL; }
    if (ci.kind == V9_DATETIME) {
        char fmt[16];
        snprintf(fmt, sizeof fmt, "M8[%s]", UNIT_NAMES[ci.param]);
        PyObject *v = PyObject_CallMethod(out, "view", "s", fmt);
        Py_DECREF(out);
        Py_XDECREF(mask);
        return v;
    }
    if (mask) return masked(out, mask);
    return out;
}

static int text_mode(PyObject *t, int *arrow) {
    const char *s = t && t != Py_None ? PyUnicode_AsUTF8(t) : "object";
    if (!s) return -1;
    if (!strcmp(s, "arrow")) *arrow = 1;
    else if (!strcmp(s, "object")) *arrow = 0;
    else return (fail("text must be \"object\" or \"arrow\""), -1);
    return 0;
}

static PyObject *columns_dict(ReaderObj *r, PyObject *cols, const uint64_t *rows, uint64_t n, int arrow) {
    PyObject *list = cols && cols != Py_None ? PySequence_Fast(cols, "columns") : NULL;
    if (cols && cols != Py_None && !list) return NULL;
    PyObject *use = list ? list : r->names;
    Py_ssize_t m = PyList_Check(use) ? PyList_GET_SIZE(use) : PySequence_Fast_GET_SIZE(use);
    PyObject *d = PyDict_New();
    for (Py_ssize_t i = 0; d && i < m; i++) {
        PyObject *nm = PyList_Check(use) ? PyList_GET_ITEM(use, i) : PySequence_Fast_GET_ITEM(use, i);
        if (nm == NULL || (!PyUnicode_Check(nm))) { Py_DECREF(d); d = NULL; PyErr_SetObject(PyExc_KeyError, nm ? nm : Py_None); break; }
        PyObject *a = column_at(r, nm, rows, n, arrow);
        if (!a || PyDict_SetItem(d, nm, a)) { Py_XDECREF(a); Py_DECREF(d); d = NULL; break; }
        Py_DECREF(a);
    }
    Py_XDECREF(list);
    return d;
}

static PyObject *reader_read(ReaderObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"columns", "text", NULL};
    PyObject *cols = Py_None, *text = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OO", kws, &cols, &text)) return NULL;
    int arrow;
    if (check_open(self) || text_mode(text, &arrow)) return NULL;
    return columns_dict(self, cols, NULL, 0, arrow);
}

static PyObject *reader_select_many(ReaderObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"queries", "text", NULL};
    PyObject *queries, *text = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|O", kws, &queries, &text)) return NULL;
    int arrow;
    if (check_open(self) || text_mode(text, &arrow)) return NULL;
    PyObject *qs = PySequence_Fast(queries, "queries");
    if (!qs) return NULL;
    Py_ssize_t nq = PySequence_Fast_GET_SIZE(qs);
    PyObject *wheres = PyList_New(nq), *res = NULL;
    uint64_t **rows = calloc((size_t)nq + 1, sizeof *rows), *counts = calloc((size_t)nq + 1, 8);
    Conds c;
    memset(&c, 0, sizeof c);
    int have_conds = 0;
    if (!wheres || !rows || !counts) { PyErr_NoMemory(); goto done; }
    for (Py_ssize_t q = 0; q < nq; q++) {
        PyObject *item = PySequence_Fast_GET_ITEM(qs, q);
        if (!PyTuple_Check(item) || PyTuple_GET_SIZE(item) != 2) { fail("each query is (columns, where)"); goto done; }
        PyObject *w = PyTuple_GET_ITEM(item, 1);
        if (w != Py_None && PyDict_Check(w) && PyDict_Size(w) == 0) w = Py_None;
        Py_INCREF(w);
        PyList_SET_ITEM(wheres, q, w);
    }
    {   /* queries without conditions read whole columns; the others go to the workers together */
        PyObject *with = PyList_New(0);
        for (Py_ssize_t q = 0; q < nq; q++) { PyObject *w = PyList_GET_ITEM(wheres, q); if (w != Py_None && PyList_Append(with, w)) { Py_DECREF(with); goto done; } }
        Py_ssize_t nwith = PyList_GET_SIZE(with);
        uint64_t **wrows = calloc((size_t)nwith + 1, sizeof *wrows), *wcounts = calloc((size_t)nwith + 1, 8);
        int ok = wrows && wcounts && !conds_parse(self, with, &c);
        Py_DECREF(with);
        have_conds = 1;
        if (!ok) { free(wrows); free(wcounts); if (!PyErr_Occurred()) PyErr_NoMemory(); goto done; }
        if (nwith && run_queries(self, &c, wrows, wcounts)) { free(wrows); free(wcounts); goto done; }
        res = PyList_New(nq);
        Py_ssize_t k = 0;
        for (Py_ssize_t q = 0; res && q < nq; q++) {
            PyObject *cols = PyTuple_GET_ITEM(PySequence_Fast_GET_ITEM(qs, q), 0);
            PyObject *w = PyList_GET_ITEM(wheres, q);
            static uint64_t none_rows[2];                                     /* a query that matches nothing is not "all rows" (NULL) */
            PyObject *d = w == Py_None ? columns_dict(self, cols, NULL, 0, arrow) : columns_dict(self, cols, wrows[k] ? wrows[k] : none_rows, wcounts[k], arrow);
            if (w != Py_None) k++;
            if (!d) { Py_DECREF(res); res = NULL; break; }
            PyList_SET_ITEM(res, q, d);
        }
        for (Py_ssize_t i = 0; i < nwith; i++) v9_free(wrows[i]);
        free(wrows); free(wcounts);
    }
done:
    if (have_conds) conds_free(&c);
    free(rows); free(counts);
    Py_XDECREF(wheres);
    Py_DECREF(qs);
    return res;
}

static PyObject *reader_stats(ReaderObj *self, PyObject *noargs) {
    (void)noargs;
    if (check_open(self)) return NULL;
    uint64_t s[8];
    v9e_stats(self->e, s);
    double hr = s[0] + s[1] ? (double)s[0] / (double)(s[0] + s[1]) : 0.0;
    return Py_BuildValue("{s:K,s:K,s:K,s:K,s:d,s:K,s:K,s:d,s:d}", "hits", (unsigned long long)s[0], "misses", (unsigned long long)s[1], "waits", (unsigned long long)s[2],
                         "evictions", (unsigned long long)s[3], "used_mb", (double)s[4] / 1e6, "entries", (unsigned long long)s[5], "tasks", (unsigned long long)s[6],
                         "budget_mb", (double)s[7] / 1e6, "hit_rate", hr);
}

static PyObject *reader_clear_cache(ReaderObj *self, PyObject *noargs) {
    (void)noargs;
    if (check_open(self)) return NULL;
    v9e_cache_clear(self->e);
    Py_RETURN_NONE;
}

static PyObject *reader_rows(ReaderObj *self, PyObject *where) {
    PyObject *one = PyList_New(1);
    if (!one) return NULL;
    Py_INCREF(where);
    PyList_SET_ITEM(one, 0, where);
    PyObject *all = reader_rows_many(self, one);
    Py_DECREF(one);
    if (!all) return NULL;
    PyObject *r = PyList_GET_ITEM(all, 0);
    Py_INCREF(r);
    Py_DECREF(all);
    return r;
}

static PyObject *reader_count(ReaderObj *self, PyObject *args) {
    PyObject *where = Py_None;
    if (!PyArg_ParseTuple(args, "|O", &where)) return NULL;
    if (check_open(self)) return NULL;
    if (where == Py_None || (PyDict_Check(where) && !PyDict_Size(where))) return PyLong_FromUnsignedLongLong(self->nrows);
    PyObject *r = reader_rows(self, where);
    if (!r) return NULL;
    PyObject *n = PyLong_FromSsize_t(PyArray_SIZE((PyArrayObject *)r));
    Py_DECREF(r);
    return n;
}

static PyObject *reader_select(ReaderObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"columns", "where", "text", NULL};
    PyObject *cols = Py_None, *where = Py_None, *text = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OOO", kws, &cols, &where, &text)) return NULL;
    PyObject *q = Py_BuildValue("[(OO)]", cols, where);
    if (!q) return NULL;
    PyObject *a = PyTuple_Pack(1, q), *k = PyDict_New();
    if (!a || !k || PyDict_SetItemString(k, "text", text)) { Py_DECREF(q); Py_XDECREF(a); Py_XDECREF(k); return NULL; }
    PyObject *res = reader_select_many(self, a, k);
    Py_DECREF(q); Py_DECREF(a); Py_DECREF(k);
    if (!res) return NULL;
    PyObject *r = PyList_GET_ITEM(res, 0);
    Py_INCREF(r);
    Py_DECREF(res);
    return r;
}

static PyMemberDef reader_members[] = {
    {"version", T_ULONGLONG, offsetof(ReaderObj, version), READONLY, "manifest version of the snapshot"},
    {"nrows", T_ULONGLONG, offsetof(ReaderObj, nrows), READONLY, "rows of the snapshot"},
    {"names", T_OBJECT_EX, offsetof(ReaderObj, names), READONLY, "column names"},
    {"files", T_OBJECT_EX, offsetof(ReaderObj, files), READONLY, "segment files"},
    {"bounds", T_OBJECT_EX, offsetof(ReaderObj, bounds), READONLY, "first global row of every segment (+ total)"},
    {NULL, 0, 0, 0, NULL}};

static PyMethodDef reader_methods[] = {
    {"rows_many", (PyCFunction)reader_rows_many, METH_O, "global row ids (int64 arrays) of every {column: value} condition set"},
    {"rows", (PyCFunction)reader_rows, METH_O, "global row ids of one condition set"},
    {"count", (PyCFunction)reader_count, METH_VARARGS, "number of rows matching a condition set"},
    {"select", (PyCFunction)reader_select, METH_VARARGS | METH_KEYWORDS, "select(columns=None, where=None, text='object')"},
    {"select_many", (PyCFunction)reader_select_many, METH_VARARGS | METH_KEYWORDS, "select_many([(columns, where), ...], text='object')"},
    {"read", (PyCFunction)reader_read, METH_VARARGS | METH_KEYWORDS, "read(columns=None, text='object'): whole columns"},
    {"stats", (PyCFunction)reader_stats, METH_NOARGS, "cache and worker statistics"},
    {"clear_cache", (PyCFunction)reader_clear_cache, METH_NOARGS, "empties the heap"},
    {"close", (PyCFunction)reader_close, METH_NOARGS, "closes the engine"},
    {"__enter__", (PyCFunction)reader_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)reader_exit, METH_VARARGS, NULL},
    {NULL, NULL, 0, NULL}};

static PyTypeObject ReaderType = {PyVarObject_HEAD_INIT(NULL, 0).tp_name = "vcol._vcolc.Reader", .tp_basicsize = sizeof(ReaderObj), .tp_dealloc = (destructor)reader_dealloc,
                                  .tp_flags = Py_TPFLAGS_DEFAULT, .tp_methods = reader_methods, .tp_members = reader_members, .tp_init = (initproc)reader_init,
                                  .tp_new = PyType_GenericNew};

/* ------------------------------------------------------------------ module */
static PyMethodDef module_methods[] = {
    {"write_columns", write_columns_impl, METH_VARARGS,
     "write_columns(path, columns, level, store_level, allow, threads=0, scale_level=14, raw_text=False, cluster_by=None, decide_level=-1) -> dict"},
    {NULL, NULL, 0, NULL}};

static struct PyModuleDef moduledef = {PyModuleDef_HEAD_INIT, "vcol._vcolc", "VCL9 C extension: writer, engine and the Python object boundary", -1, module_methods, NULL, NULL, NULL, NULL};

PyMODINIT_FUNC PyInit__vcolc(void) {
    import_array();
    PyObject *ma = PyImport_ImportModule("numpy.ma"), *np = PyImport_ImportModule("numpy");
    if (!ma || !np) return NULL;
    np_ma_getdata = PyObject_GetAttrString(ma, "getdata");
    np_ma_getmaskarray = PyObject_GetAttrString(ma, "getmaskarray");
    np_ma_masked_array = PyObject_GetAttrString(ma, "MaskedArray");
    MaskedArrayType = np_ma_masked_array;
    np_array = PyObject_GetAttrString(np, "array");
    Py_DECREF(ma);
    Py_DECREF(np);
    if (!np_ma_getdata || !np_ma_getmaskarray || !np_ma_masked_array || !np_array) return NULL;
    if (PyType_Ready(&SpillType) < 0 || PyType_Ready(&ReaderType) < 0) return NULL;
    PyObject *m = PyModule_Create(&moduledef);
    if (!m) return NULL;
    Py_INCREF(&SpillType);
    Py_INCREF(&ReaderType);
    if (PyModule_AddObject(m, "SpillWriter", (PyObject *)&SpillType) || PyModule_AddObject(m, "Reader", (PyObject *)&ReaderType)) return NULL;
    return m;
}
