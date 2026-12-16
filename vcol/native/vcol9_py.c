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
#include <sys/stat.h>
#include <time.h>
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
    int scale_attr;                 /* decimal places from a DecimalColumn, or -1 */
} ColIn;

static int own_ptr(ColIn *x, void *p) { if (x->nown >= MAXOWN) { free(p); return -1; } x->own[x->nown++] = p; return 0; }
static int own_ref(ColIn *x, PyObject *o) { if (x->nrefs >= MAXOWN) { Py_DECREF(o); return -1; } x->refs[x->nrefs++] = o; return 0; }
static void colin_free(ColIn *x) {
    for (int i = 0; i < x->nown; i++) free(x->own[i]);
    for (int i = 0; i < x->nrefs; i++) Py_DECREF(x->refs[i]);
    x->nown = x->nrefs = 0;
}

static PyObject *np_ma_getdata, *np_ma_getmaskarray, *np_ma_masked_array, *np_array, *MaskedArrayType, *decimal_cls;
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
        else code = sz == 2 ? 11 : sz == 4 ? 9 : sz == 8 ? 10 : 0;
        if (!code) return (fail("%s: unsupported dtype %c%d", name, kind, sz), -1);
        x->c.kind = V9T_NUM; x->c.dtype = code; x->c.data = data;
        if (code == 4 && x->scale_attr >= 0) x->c.scale1 = x->scale_attr + 1;     /* a vcol decimal column: int64 values with a number of decimal places */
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
/* a name that starts with NUL is hidden from callers, except a merged-key column (SPEC section 17) */
static int hidden_name(const char *n, Py_ssize_t l) { return l && n[0] == 0 && !(l > 7 && memcmp(n, "\0merge:", 7) == 0); }

static int col_from_py(PyObject *name_obj, PyObject *v, ColIn *x, uint64_t *n_out) {
    memset(x, 0, sizeof *x);
    Py_ssize_t nl;
    const char *name = PyUnicode_Check(name_obj) ? PyUnicode_AsUTF8AndSize(name_obj, &nl) : NULL;
    if (!name || !nl || (name[0] == 0 && !(nl > 7 && memcmp(name, "\0merge:", 7) == 0))) { PyErr_Clear(); return (fail("bad column name %R", name_obj), -1); }
    x->c.name = name; x->c.name_len = (uint32_t)nl;
    x->scale_attr = -1;
    if (PyObject_HasAttrString(v, "_vcol_scale")) {                                   /* vcol.DecimalColumn: set on the array or on the masked array holding it */
        PyObject *sc = PyObject_GetAttrString(v, "_vcol_scale");
        long s = sc ? PyLong_AsLong(sc) : -1;
        Py_XDECREF(sc);
        if (s < 0 || s > 18) { PyErr_Clear(); return (fail("%s: a decimal column has 0 to 18 decimal places", name), -1); }
        x->scale_attr = (int)s;
    }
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

/* transforms: [(name, op, source column name, param)] -> V9WXform array (the strings point into the list's objects: keep the list alive) */
static int parse_xforms(PyObject *list, V9WXform **out, uint32_t *n) {
    *out = NULL; *n = 0;
    if (!list || list == Py_None) return 0;
    PyObject *seq = PySequence_Fast(list, "transforms");
    if (!seq) return -1;
    Py_ssize_t m = PySequence_Fast_GET_SIZE(seq);
    V9WXform *x = calloc((size_t)m + 1, sizeof *x);
    if (!x) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    for (Py_ssize_t i = 0; i < m; i++) {
        PyObject *t = PySequence_Fast_GET_ITEM(seq, i), *nm, *src;
        int op; long long pm;
        if (!PyTuple_Check(t) || PyTuple_GET_SIZE(t) != 4 || !PyArg_ParseTuple(t, "OiOL", &nm, &op, &src, &pm) || !PyUnicode_Check(nm) || !PyUnicode_Check(src)) {
            free(x); Py_DECREF(seq); PyErr_Clear(); fail("a transform is (name, op, source column, param)"); return -1;
        }
        Py_ssize_t a, b;
        x[i].name = PyUnicode_AsUTF8AndSize(nm, &a); x[i].src = PyUnicode_AsUTF8AndSize(src, &b);
        if (!x[i].name || !x[i].src) { free(x); Py_DECREF(seq); return -1; }
        x[i].name_len = (uint32_t)a; x[i].src_len = (uint32_t)b; x[i].op = op; x[i].param = pm;
    }
    Py_DECREF(seq);                                          /* the tuples (and their strings) stay alive through the caller's list */
    *out = x; *n = (uint32_t)m;
    return 0;
}

static V9TOpts make_opts(int level, int store_level, int allow, unsigned threads, int scale_level, int raw_text, int decide_level, int cluster) {
    V9TOpts o;
    memset(&o, 0, sizeof o);
    o.w = (V9WOpts){level, store_level, decide_level, allow, threads};
    o.raw_text = raw_text; o.cluster_col = cluster; o.scale_level = scale_level;
    return o;
}

/* ------------------------------------------------------------------ virtual columns */
static inline int64_t floordiv64(int64_t a, int64_t b) { int64_t q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }
/* days since 1970-01-01 -> civil date (proleptic Gregorian, H. Hinnant) */
static void civil_from_days(int64_t z, int64_t *y, int *m, int *d) {
    z += 719468;
    int64_t era = floordiv64(z, 146097);
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yy + (*m <= 2);
}
/* a tick farther than this from the epoch (about 3 billion years) is invalid, for every transform; 0: no limit needed */
static const int64_t XF_LIMIT[10] = {1LL << 31, 1LL << 35, 1LL << 37, 1LL << 40, (1LL << 40) * 24, (1LL << 40) * 1440, (1LL << 40) * 86400, 0, 0, 0};
static const int64_t TICKS_PER_DAY[10] = {0, 0, 7, 1, 24, 1440, 86400, 86400000LL, 86400000000LL, 86400000000000LL};     /* units Y M W D h m s ms us ns; W is 7 days per tick */

/* transform(op, param, int64 array, unit) -> (result array, invalid mask or None): the virtual columns of format revision 2. ops: 1 year, 2 month, 3 day,
 * 4 hour, 5 weekday (Monday = 0) of datetime ticks in `unit` (NaT = INT64_MIN is invalid); 6 floor(value / param) of integers. */
static PyObject *xform_compute(PyObject *self, PyObject *args) {
    (void)self;
    int op, unit;
    long long param;
    PyObject *arr;
    if (!PyArg_ParseTuple(args, "iLOi", &op, &param, &arr, &unit)) return NULL;
    PyArrayObject *a = (PyArrayObject *)PyArray_FROM_OTF(arr, NPY_INT64, NPY_ARRAY_IN_ARRAY);
    if (!a) return NULL;
    if (op < 1 || op > 6 || unit < 0 || unit > 9 || (op == 6 && param < 1)) { Py_DECREF(a); return fail("bad transform"); }
    npy_intp n = PyArray_SIZE(a);
    int rtype = op == 1 ? NPY_INT32 : op == 6 ? NPY_INT64 : NPY_INT8;
    PyObject *out = PyArray_SimpleNew(1, &n, rtype);
    PyObject *inv = op == 6 ? NULL : PyArray_SimpleNew(1, &n, NPY_BOOL);
    if (!out || (op != 6 && !inv)) { Py_DECREF(a); Py_XDECREF(out); Py_XDECREF(inv); return NULL; }
    const int64_t *s = PyArray_DATA(a);
    uint8_t *iv = inv ? PyArray_DATA((PyArrayObject *)inv) : NULL;
    void *o = PyArray_DATA((PyArrayObject *)out);
    int any = 0;
    Py_BEGIN_ALLOW_THREADS
    for (npy_intp i = 0; i < n; i++) {
        if (op == 6) { ((int64_t *)o)[i] = floordiv64(s[i], param); continue; }
        int64_t t = s[i];
        if (t == INT64_MIN || (XF_LIMIT[unit] && (t > XF_LIMIT[unit] || t < -XF_LIMIT[unit]))) { iv[i] = 1; any = 1; if (op == 1) ((int32_t *)o)[i] = 0; else ((int8_t *)o)[i] = 0; continue; }
        iv[i] = 0;
        int64_t days, y = 0;
        int m = 1, d = 1, hour = 0;
        if (unit == 0) { y = 1970 + t; days = 0; }
        else if (unit == 1) { y = 1970 + floordiv64(t, 12); m = (int)(t - floordiv64(t, 12) * 12) + 1; days = 0; }
        else if (unit == 2) days = t * 7;
        else if (unit == 3) days = t;
        else { int64_t pd = TICKS_PER_DAY[unit]; days = floordiv64(t, pd); hour = (int)((t - days * pd) / (pd / 24)); }
        if (unit >= 2) civil_from_days(days, &y, &m, &d);
        if (unit < 2) {                                         /* a year or month tick starts on the first day */
            int64_t yy = y; int mm = m;
            int64_t yb = yy - (mm <= 2), era = floordiv64(yb, 400), yoe = yb - era * 400;
            int64_t doy = (153 * (mm + (mm > 2 ? -3 : 9)) + 2) / 5;
            int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            days = era * 146097 + doe - 719468;
        }
        if (op == 1 && (y > INT32_MAX || y < INT32_MIN)) { iv[i] = 1; any = 1; ((int32_t *)o)[i] = 0; continue; }
        switch (op) {
        case 1: ((int32_t *)o)[i] = (int32_t)y; break;
        case 2: ((int8_t *)o)[i] = (int8_t)m; break;
        case 3: ((int8_t *)o)[i] = (int8_t)d; break;
        case 4: ((int8_t *)o)[i] = (int8_t)hour; break;
        default: ((int8_t *)o)[i] = (int8_t)(((days % 7) + 7 + 3) % 7); break;
        }
    }
    Py_END_ALLOW_THREADS
    Py_DECREF(a);
    if (!inv) return Py_BuildValue("(NO)", out, Py_None);
    if (!any) { Py_DECREF(inv); return Py_BuildValue("(NO)", out, Py_None); }
    return Py_BuildValue("(NN)", out, inv);
}

/* text_transform(op, object array) -> (int32 array, invalid mask or None): virtual columns 7 (characters) and 8 (UTF-8 bytes) of a text column; None (a null) is invalid */
static PyObject *text_transform(PyObject *self, PyObject *args) {
    (void)self;
    int op;
    PyObject *arr;
    if (!PyArg_ParseTuple(args, "iO", &op, &arr)) return NULL;
    if (op != 7 && op != 8) return fail("bad transform");
    PyArrayObject *a = (PyArrayObject *)PyArray_FROM_OTF(arr, NPY_OBJECT, NPY_ARRAY_IN_ARRAY);
    if (!a) return NULL;
    npy_intp n = PyArray_SIZE(a);
    PyObject *out = PyArray_SimpleNew(1, &n, NPY_INT32), *inv = PyArray_SimpleNew(1, &n, NPY_BOOL);
    if (!out || !inv) { Py_DECREF(a); Py_XDECREF(out); Py_XDECREF(inv); return NULL; }
    int32_t *o = PyArray_DATA((PyArrayObject *)out);
    uint8_t *iv = PyArray_DATA((PyArrayObject *)inv);
    PyObject **s = PyArray_DATA(a);
    int any = 0;
    for (npy_intp i = 0; i < n; i++) {
        PyObject *v = s[i];
        if (!v || !PyUnicode_Check(v)) { o[i] = 0; iv[i] = 1; any = 1; continue; }
        Py_ssize_t len = PyUnicode_GET_LENGTH(v);
        if (op == 8) { if (!PyUnicode_AsUTF8AndSize(v, &len)) { Py_DECREF(a); Py_DECREF(out); Py_DECREF(inv); return NULL; } }
        if (len > INT32_MAX) { o[i] = 0; iv[i] = 1; any = 1; continue; }
        o[i] = (int32_t)len; iv[i] = 0;
    }
    Py_DECREF(a);
    if (!any) { Py_DECREF(inv); return Py_BuildValue("(NO)", out, Py_None); }
    return Py_BuildValue("(NN)", out, inv);
}

/* explicit signature handling (PyArg_ParseTuple with FSConverter needs the object kept alive) */
static PyObject *write_columns_impl(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *pathobj, *columns, *cluster_by = Py_None, *transforms = Py_None;
    int level, store_level, allow, scale_level = 14, raw_text = 0, decide_level = -1;
    unsigned threads = 0;
    if (!PyArg_ParseTuple(args, "OOiii|IipOiO", &pathobj, &columns, &level, &store_level, &allow, &threads, &scale_level, &raw_text, &cluster_by, &decide_level, &transforms)) return NULL;
    V9WXform *xf = NULL;
    uint32_t nxf = 0;
    if (parse_xforms(transforms, &xf, &nxf)) return NULL;
    PyObject *pb = PyOS_FSPath(pathobj);
    if (!pb) return NULL;
    PyObject *enc = PyUnicode_EncodeFSDefault(pb);
    Py_DECREF(pb);
    if (!enc) return NULL;
    ColIn *cols = NULL;
    uint32_t nc = 0;
    uint64_t rows = 0;
    int cc;
    if (cols_from_dict(columns, &cols, &nc, &rows) || cluster_index(columns, cluster_by, &cc)) { Py_DECREF(enc); free(xf); if (cols) cols_free(cols, nc); return NULL; }
    if (!rows) { cols_free(cols, nc); Py_DECREF(enc); free(xf); return fail("empty table"); }
    V9TCol *tc = malloc(nc * sizeof *tc);
    if (!tc) { cols_free(cols, nc); Py_DECREF(enc); free(xf); return PyErr_NoMemory(); }
    for (uint32_t i = 0; i < nc; i++) tc[i] = cols[i].c;
    V9TOpts o = make_opts(level, store_level, allow, threads, scale_level, raw_text, decide_level, cc);
    o.w.xf = xf; o.w.nxf = nxf;
    char err[400] = {0};
    uint64_t size = 0;
    int rc;
    const char *cpath = PyBytes_AS_STRING(enc);
    Py_BEGIN_ALLOW_THREADS
    rc = v9t_write(cpath, tc, nc, rows, &o, &size, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(tc);
    free(xf);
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
    V9WXform *xf; PyObject *xfkeep;      /* virtual columns of the table being written */
} SpillObj;

static int spill_init(SpillObj *self, PyObject *args, PyObject *kw) {
    (void)kw;
    PyObject *pathobj, *cluster_by = Py_None, *transforms = Py_None;
    int level, store_level, allow, scale_level = 14, raw_text = 0, decide_level = -1;
    unsigned threads = 0;
    if (!PyArg_ParseTuple(args, "Oiii|IipiOO", &pathobj, &level, &store_level, &allow, &threads, &scale_level, &raw_text, &decide_level, &cluster_by, &transforms)) return -1;
    PyObject *pb = PyOS_FSPath(pathobj);
    PyObject *enc = pb ? PyUnicode_EncodeFSDefault(pb) : NULL;
    Py_XDECREF(pb);
    if (!enc) return -1;
    self->path = strdup(PyBytes_AS_STRING(enc));
    Py_DECREF(enc);
    if (!self->path) { PyErr_NoMemory(); return -1; }
    self->opt = make_opts(level, store_level, allow, threads, scale_level, raw_text, decide_level, -1);
    if (parse_xforms(transforms, &self->xf, &self->opt.w.nxf)) return -1;
    self->opt.w.xf = self->xf;
    if (transforms != Py_None) { Py_INCREF(transforms); self->xfkeep = transforms; }
    Py_INCREF(cluster_by);
    self->cluster_by = cluster_by;
    return 0;
}

static void spill_dealloc(SpillObj *self) {
    if (self->s) v9s_abort(self->s);
    free(self->path);
    free(self->xf);
    Py_XDECREF(self->xfkeep);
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

/* Arrow string array from buffers. fmt "U" = large_string (int64 offsets), "u" = string (int32 offsets). Takes ownership of offsets and data (malloc'ed);
 * valid: n bytes, 1 = not null, or NULL. */
static PyObject *arrow_strings(const char *fmt, uint64_t n, const uint8_t *valid, void *offsets, uint8_t *data) {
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
    s->format = fmt; s->name = ""; s->flags = 2; s->release = arrow_schema_release;       /* flag 2 = nullable */
    PyObject *ca = PyCapsule_New(a, "arrow_array", cap_array_free), *cs = PyCapsule_New(s, "arrow_schema", cap_schema_free);
    if (!ca || !cs) { Py_XDECREF(ca); Py_XDECREF(cs); return NULL; }
    PyObject *r = PyObject_CallMethod(arrcls, "_import_from_c_capsule", "OO", cs, ca);
    Py_DECREF(ca);
    Py_DECREF(cs);
    return r;
}
static PyObject *arrow_large_string(uint64_t n, const uint8_t *valid, uint64_t *offsets, uint8_t *data) { return arrow_strings("U", n, valid, offsets, data); }

/* ------------------------------------------------------------------ Reader */
typedef struct {
    PyObject_HEAD
    V9Engine *e;
    PyObject *names, *files, *bounds;
    uint64_t version, nrows;
    PyObject *warmed;                    /* what the warm-up at open loaded (dict), or None */
} ReaderObj;

static PyObject *eng_error(int rc, const char *msg) {
    (void)rc;
    return fail("%s", msg);
}

static PyObject *warm_dict(const V9EWarm *w, double secs) {
    return Py_BuildValue("{s:K,s:K,s:K,s:K,s:K,s:K,s:d}", "handles", (unsigned long long)w->handles, "blocks_verified", (unsigned long long)w->blocks, "dictionaries",
                         (unsigned long long)w->dicts, "string_tables", (unsigned long long)w->tables, "columns_cached", (unsigned long long)w->cols, "bytes_cached",
                         (unsigned long long)w->bytes, "seconds", secs);
}

/* names (a sequence of str, or None) -> column indices of the engine; returns count, or -1 with an exception set. *out is malloc'ed. */
static int64_t warm_prefer(V9Engine *e, PyObject *names, uint32_t **out) {
    *out = NULL;
    if (!names || names == Py_None) return 0;
    PyObject *seq = PySequence_Fast(names, "warm_columns must be a sequence of column names");
    if (!seq) return -1;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint32_t *idx = malloc(((size_t)n + 1) * 4);
    if (!idx) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    for (Py_ssize_t i = 0; i < n; i++) {
        Py_ssize_t l;
        const char *nm = PyUnicode_AsUTF8AndSize(PySequence_Fast_GET_ITEM(seq, i), &l);
        V9ColInfo ci;
        if (!nm || v9e_col_find(e, nm, (uint32_t)l, &ci)) { if (!PyErr_Occurred()) PyErr_Format(PyExc_KeyError, "no such column: %s", nm); free(idx); Py_DECREF(seq); return -1; }
        idx[i] = ci.index;
    }
    Py_DECREF(seq);
    *out = idx;
    return n;
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}

static int reader_init(ReaderObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"path", "workers", "cache_mb", "version", "warm", "warm_fraction", "warm_columns", NULL};
    PyObject *pathobj, *warmobj = Py_True, *wcols = Py_None;
    unsigned workers = 0;
    double cache_mb = 256, fraction = 0.5;
    unsigned long long version = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|IdKOdO", kws, &pathobj, &workers, &cache_mb, &version, &warmobj, &fraction, &wcols)) return -1;
    int warm = 1, lazy_verify = 0;
    if (PyUnicode_Check(warmobj)) {
        const char *w = PyUnicode_AsUTF8(warmobj);
        if (!w) return -1;
        if (strcmp(w, "lazy-verify")) { PyErr_SetString(PyExc_ValueError, "warm must be True, False or \"lazy-verify\""); return -1; }
        lazy_verify = 1;
    } else {
        warm = PyObject_IsTrue(warmobj);
        if (warm < 0) return -1;
    }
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
    if (warm || lazy_verify) {
        V9EWarm w;
        int rc;
        uint32_t *pref;
        int64_t np = warm_prefer(e, wcols, &pref);
        if (np < 0) { v9e_close(e); self->e = NULL; return -1; }
        double t0 = now_s();
        Py_BEGIN_ALLOW_THREADS
        rc = v9e_warm(e, !lazy_verify, lazy_verify ? 0.0 : fraction, pref, (uint32_t)np, &w, err, sizeof err);   /* lazy-verify: no column is read at open */
        if (!rc && lazy_verify) rc = v9e_verify_background(e);
        Py_END_ALLOW_THREADS
        free(pref);
        if (rc) { v9e_close(e); self->e = NULL; eng_error(0, err[0] ? err : "could not start the background verification"); return -1; }
        self->warmed = warm_dict(&w, now_s() - t0);
    }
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
    Py_XDECREF(self->names); Py_XDECREF(self->files); Py_XDECREF(self->bounds); Py_XDECREF(self->warmed);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static int check_open(ReaderObj *r) {
    if (!r->e) { fail("the reader is closed"); return -1; }
    char msg[256];
    if (v9e_verify_state(r->e, msg, sizeof msg) == 2) { fail("corruption found by the background check: %s", msg); return -1; }
    return 0;
}

static PyObject *reader_verification(ReaderObj *self, PyObject *noargs) {
    (void)noargs;
    if (!self->e) { fail("the reader is closed"); return NULL; }
    char msg[256] = {0};
    int s = v9e_verify_state(self->e, msg, sizeof msg);
    return Py_BuildValue("(ss)", s == 0 ? "running" : s == 1 ? "ok" : "corrupt", msg);
}

static PyObject *reader_warm(ReaderObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"verify", "fraction", "columns", NULL};
    int verify = 1;
    double fraction = 0.5;
    PyObject *cols = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|pdO", kws, &verify, &fraction, &cols) || check_open(self)) return NULL;
    char err[400] = {0};
    V9EWarm w;
    int rc;
    V9Engine *e = self->e;
    uint32_t *pref;
    int64_t np = warm_prefer(e, cols, &pref);
    if (np < 0) return NULL;
    double t0 = now_s();
    Py_BEGIN_ALLOW_THREADS
    rc = v9e_warm(e, verify, fraction, pref, (uint32_t)np, &w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(pref);
    if (rc) return eng_error(0, err);
    PyObject *d = warm_dict(&w, now_s() - t0);
    if (d) { Py_XDECREF(self->warmed); Py_INCREF(d); self->warmed = d; }
    return d;
}

static PyObject *reader_enter(ReaderObj *self, PyObject *noargs) { (void)noargs; Py_INCREF(self); return (PyObject *)self; }
static PyObject *reader_exit(ReaderObj *self, PyObject *args) { (void)args; return reader_close(self, NULL); }


/* ---- conditions */
typedef struct { V9Where *w; uint32_t *nw; uint32_t nq, total; PyObject *keep; } Conds;

static void conds_free(Conds *c) { free(c->w); free(c->nw); Py_XDECREF(c->keep); memset(c, 0, sizeof *c); }

static int unit_from_npy(int base) {
    switch (base) { case NPY_FR_Y: return 0; case NPY_FR_M: return 1; case NPY_FR_W: return 2; case NPY_FR_D: return 3; case NPY_FR_h: return 4; case NPY_FR_m: return 5;
                    case NPY_FR_s: return 6; case NPY_FR_ms: return 7; case NPY_FR_us: return 8; case NPY_FR_ns: return 9; default: return -2; }
}

static int where_value1(V9Where *w, PyObject *v, int is_time, PyObject *keep, int as_bound);

/* a value or a vcol.Range -> V9Where; refs to anything the pointers need are appended to keep */
static int where_value(V9Where *w, PyObject *v, int is_time, PyObject *keep) {
    if (v != Py_None && PyObject_HasAttrString(v, "_vcol_range")) {
        PyObject *lo = PyObject_GetAttrString(v, "lo"), *hi = PyObject_GetAttrString(v, "hi"), *lx = PyObject_GetAttrString(v, "lo_open"), *hx = PyObject_GetAttrString(v, "hi_open");
        int rc = -1;
        if (lo && hi && lx && hx) {
            w->op = V9P_RANGE;
            rc = 0;
            if (lo != Py_None) { w->op |= V9P_LO | (PyObject_IsTrue(lx) ? V9P_LOX : 0); rc = where_value1(w, lo, is_time, keep, 1); }
            if (!rc && hi != Py_None) {
                V9Where t;
                memset(&t, 0, sizeof t);
                rc = where_value1(&t, hi, is_time, keep, 1);
                if (!rc) { w->op |= V9P_HI | (PyObject_IsTrue(hx) ? V9P_HIX : 0); w->vt2 = t.vt; w->i2 = t.i; w->d2 = t.d; w->s2 = t.s; w->slen2 = t.slen; w->unit2 = t.unit; }
            }
            if (!rc && !(w->op & (V9P_LO | V9P_HI))) { fail("a Range needs at least one bound"); rc = -1; }
        }
        Py_XDECREF(lo); Py_XDECREF(hi); Py_XDECREF(lx); Py_XDECREF(hx);
        return rc;
    }
    return where_value1(w, v, is_time, keep, 0);
}

/* one value -> V9Where (vt, i, d, s, unit); as_bound: an integer too large for 64 bits becomes a float (a bound beyond every value) instead of "never" */
static int where_value1(V9Where *w, PyObject *v, int is_time, PyObject *keep, int as_bound) {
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
        int r = where_value1(w, s, is_time, keep, as_bound);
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
    if (decimal_cls && PyObject_IsInstance(v, decimal_cls) == 1) {                   /* decimal.Decimal: its text (a decimal column parses it exactly) */
        PyObject *s = PyObject_Str(v);
        if (!s) return -1;
        Py_ssize_t sz;
        const char *u = PyUnicode_AsUTF8AndSize(s, &sz);
        if (!u) { Py_DECREF(s); return -1; }
        w->vt = V9W_STR; w->s = (const uint8_t *)u; w->slen = (uint64_t)sz;
        int r = PyList_Append(keep, s);
        Py_DECREF(s);
        return r ? -1 : 0;
    }
    if (PyBool_Check(v) || PyArray_IsScalar(v, Bool)) { w->vt = V9W_BOOL; w->i = PyObject_IsTrue(v) ? 1 : 0; return 0; }
    if (PyLong_Check(v) || PyArray_IsScalar(v, Integer)) {
        PyObject *l = PyNumber_Long(v);
        if (!l) return -1;
        int ovf = 0;
        long long x = PyLong_AsLongLongAndOverflow(l, &ovf);
        Py_DECREF(l);
        if (ovf && as_bound) { double dv = PyLong_AsDouble(v); if (dv == -1.0 && PyErr_Occurred()) PyErr_Clear(); w->vt = V9W_FLOAT; w->d = ovf > 0 ? 1e19 : -1e19; return 0; }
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
            if (v9e_col_find(r->e, name, (uint32_t)kl, &ci) || hidden_name(name, kl)) { Py_DECREF(seq); conds_free(c); PyErr_SetObject(PyExc_KeyError, k); return -1; }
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
static const int NPY_OF_DTYPE[12] = {0, NPY_INT8, NPY_INT16, NPY_INT32, NPY_INT64, NPY_UINT8, NPY_UINT16, NPY_UINT32, NPY_UINT64, NPY_FLOAT32, NPY_FLOAT64, NPY_HALF};

/* An object array of decimal.Decimal from unscaled int64 values: value * 10^-sc. `flag` (may be NULL) marks nulls (flag_is_valid: 1 = valid, else 1 = null). */
static PyObject *decimal_array(const int64_t *s, npy_intp n, const uint8_t *flag, int flag_is_valid, int sc) {
    if (!decimal_cls) return PyErr_Format(PyExc_RuntimeError, "decimal module missing");
    PyObject *out = PyArray_SimpleNew(1, &n, NPY_OBJECT);
    if (!out) return NULL;
    PyObject **it = PyArray_DATA((PyArrayObject *)out);
    for (npy_intp i = 0; i < n; i++) it[i] = NULL;
    for (npy_intp i = 0; i < n; i++) {
        PyObject *v;
        int null = flag && (flag_is_valid ? !flag[i] : flag[i] != 0);
        if (null) { v = Py_None; Py_INCREF(v); }
        else {
            PyObject *iv = PyLong_FromLongLong(s[i]), *t = iv ? PyObject_CallFunctionObjArgs(decimal_cls, iv, NULL) : NULL;
            Py_XDECREF(iv);
            v = t && sc ? PyObject_CallMethod(t, "scaleb", "i", -sc) : t;
            if (t && sc) Py_DECREF(t);
        }
        if (!v) { Py_DECREF(out); return NULL; }
        it[i] = v;
    }
    return out;
}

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
    if (!name || v9e_col_find(r->e, name, (uint32_t)kl, &ci) || hidden_name(name, kl)) { PyErr_Clear(); PyErr_SetObject(PyExc_KeyError, name_obj); return NULL; }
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
    if (ci.scale >= 0 && ci.kind != V9_TEXT) {                                       /* decimal64: exact decimal.Decimal objects */
        PyObject *dv = decimal_array((const int64_t *)buf, (npy_intp)dim, mk, 0, ci.scale);
        Py_DECREF(out);
        Py_XDECREF(mask);
        return dv;
    }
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
    {"warmed", T_OBJECT, offsetof(ReaderObj, warmed), READONLY, "what the warm-up at open loaded (dict), None when warm=False"},
    {NULL, 0, 0, 0, NULL}};

static PyMethodDef reader_methods[] = {
    {"rows_many", (PyCFunction)reader_rows_many, METH_O, "global row ids (int64 arrays) of every {column: value} condition set"},
    {"rows", (PyCFunction)reader_rows, METH_O, "global row ids of one condition set"},
    {"count", (PyCFunction)reader_count, METH_VARARGS, "number of rows matching a condition set"},
    {"select", (PyCFunction)reader_select, METH_VARARGS | METH_KEYWORDS, "select(columns=None, where=None, text='object')"},
    {"select_many", (PyCFunction)reader_select_many, METH_VARARGS | METH_KEYWORDS, "select_many([(columns, where), ...], text='object')"},
    {"read", (PyCFunction)reader_read, METH_VARARGS | METH_KEYWORDS, "read(columns=None, text='object'): whole columns"},
    {"stats", (PyCFunction)reader_stats, METH_NOARGS, "cache and worker statistics"},
    {"warm", (PyCFunction)reader_warm, METH_VARARGS | METH_KEYWORDS, "warm(verify=True, fraction=0.5, columns=None): loads handles, block checks, dictionaries, string tables and columns (those named first, then the smallest) until fraction of the heap is used; returns what was loaded"},
    {"verification", (PyCFunction)reader_verification, METH_NOARGS, "state of the background block check (warm='lazy-verify'): ('running' | 'ok' | 'corrupt', message)"},
    {"clear_cache", (PyCFunction)reader_clear_cache, METH_NOARGS, "empties the heap"},
    {"close", (PyCFunction)reader_close, METH_NOARGS, "closes the engine"},
    {"__enter__", (PyCFunction)reader_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)reader_exit, METH_VARARGS, NULL},
    {NULL, NULL, 0, NULL}};

static PyTypeObject ReaderType = {PyVarObject_HEAD_INIT(NULL, 0).tp_name = "vcol._vcolc.Reader", .tp_basicsize = sizeof(ReaderObj), .tp_dealloc = (destructor)reader_dealloc,
                                  .tp_flags = Py_TPFLAGS_DEFAULT, .tp_methods = reader_methods, .tp_members = reader_members, .tp_init = (initproc)reader_init,
                                  .tp_new = PyType_GenericNew};

/* ------------------------------------------------------------------ File: one .vcol file (the logical reader) */
typedef struct {
    PyObject_HEAD
    V9File *f;
    uint64_t nrows;
    uint32_t ncols;
    int64_t perm_col;                    /* column index of the row permutation, or -1 */
    uint32_t *perm, *inv;                /* verified permutation (physical row -> original row) and its inverse, built on first use */
    PyObject ***tcache;                  /* per text column: decoded strings by id, filled on demand (rows share the objects) */
} FileObj;

static void file_release(FileObj *self) {
    if (self->tcache) {
        for (uint32_t i = 0; i < self->ncols; i++) {
            if (!self->tcache[i]) continue;
            uint32_t cnt = v9_col_count(self->f, i);
            for (uint32_t j = 0; j < cnt; j++) Py_XDECREF(self->tcache[i][j]);
            free(self->tcache[i]);
        }
        free(self->tcache);
        self->tcache = NULL;
    }
    free(self->perm); free(self->inv);
    self->perm = self->inv = NULL;
    if (self->f) { v9_close(self->f); self->f = NULL; }
}

static int file_init(FileObj *self, PyObject *args, PyObject *kw) {
    (void)kw;
    PyObject *pathobj;
    int crc = 1;
    unsigned long long roff = 0, rlen = 0;                        /* a VCL9 image inside a larger file (container, SPEC section 15) */
    if (!PyArg_ParseTuple(args, "O|pKK", &pathobj, &crc, &roff, &rlen)) return -1;
    PyObject *pb = PyOS_FSPath(pathobj);
    PyObject *enc = pb ? PyUnicode_EncodeFSDefault(pb) : NULL;
    if (!enc) { Py_XDECREF(pb); return -1; }
    struct stat st;
    if (stat(PyBytes_AS_STRING(enc), &st)) { PyErr_SetFromErrnoWithFilenameObject(PyExc_OSError, pb); Py_DECREF(pb); Py_DECREF(enc); return -1; }
    Py_DECREF(pb);
    char err[400] = {0};
    V9File *f;
    const char *cpath = PyBytes_AS_STRING(enc);
    Py_BEGIN_ALLOW_THREADS
    f = rlen ? v9_open_range(cpath, roff, rlen, crc ? 0 : V9_SKIP_CRC, err, sizeof err) : v9_open_path(cpath, crc ? 0 : V9_SKIP_CRC, err, sizeof err);
    Py_END_ALLOW_THREADS
    Py_DECREF(enc);
    if (!f) { fail("%s", err); return -1; }
    self->f = f;
    self->nrows = v9_nrows(f);
    self->ncols = v9_ncols(f);
    self->perm_col = -1;
    self->tcache = calloc(self->ncols ? self->ncols : 1, sizeof *self->tcache);
    for (uint32_t i = 0; i < self->ncols; i++) if (v9_col_kind(f, i) == V9_PERM) self->perm_col = i;
    if (!self->tcache) { PyErr_NoMemory(); return -1; }
    return 0;
}

static void file_dealloc(FileObj *self) { file_release(self); Py_TYPE(self)->tp_free((PyObject *)self); }
static PyObject *file_close(FileObj *self, PyObject *noargs) { (void)noargs; file_release(self); Py_RETURN_NONE; }
static PyObject *file_enter(FileObj *self, PyObject *noargs) { (void)noargs; Py_INCREF(self); return (PyObject *)self; }
static PyObject *file_exit(FileObj *self, PyObject *args) { (void)args; return file_close(self, NULL); }
static int file_open(FileObj *f) { if (!f->f) { fail("the file is closed"); return -1; } return 0; }

/* [(name, dtype code, kind, param, validity column or 0xFFFFFFFF, string count)] for every column */
static PyObject *file_meta(FileObj *self, PyObject *noargs) {
    (void)noargs;
    if (file_open(self)) return NULL;
    PyObject *l = PyList_New(self->ncols);
    for (uint32_t i = 0; l && i < self->ncols; i++) {
        uint32_t nl;
        const char *nm = v9_col_name(self->f, i, &nl);
        PyObject *t = Py_BuildValue("(s#iiiIIi)", nm, (Py_ssize_t)nl, v9_col_dtype(self->f, i), v9_col_kind(self->f, i), (int)v9_col_param(self->f, i), v9_col_valid(self->f, i), v9_col_count(self->f, i), v9_col_scale(self->f, i));
        if (!t) { Py_DECREF(l); return NULL; }
        PyList_SET_ITEM(l, i, t);
    }
    return l;
}

static PyObject *new_phys_array(FileObj *self, uint32_t col, npy_intp n) {
    return PyArray_SimpleNew(1, &n, NPY_OF_DTYPE[v9_col_dtype(self->f, col)]);
}

/* physical columns decoded in parallel: list of ndarrays */
static PyObject *read_phys(FileObj *self, const uint32_t *cols, uint32_t n, uint32_t threads) {
    PyObject *list = PyList_New(n);
    void **outs = calloc(n + 1, sizeof *outs);
    if (!list || !outs) { Py_XDECREF(list); free(outs); return PyErr_NoMemory(); }
    for (uint32_t i = 0; i < n; i++) {
        PyObject *a = new_phys_array(self, cols[i], (npy_intp)self->nrows);
        if (!a) { Py_DECREF(list); free(outs); return NULL; }
        PyList_SET_ITEM(list, i, a);
        outs[i] = PyArray_DATA((PyArrayObject *)a);
    }
    char err[400] = {0};
    int rc;
    V9File *f = self->f;
    Py_BEGIN_ALLOW_THREADS
    rc = n ? v9_read_columns(f, cols, n, outs, threads, err, sizeof err) : 0;
    Py_END_ALLOW_THREADS
    free(outs);
    if (rc) { Py_DECREF(list); return fail("%s", err); }
    return list;
}

static PyObject *file_columns(FileObj *self, PyObject *args) {
    PyObject *idx;
    unsigned threads = 0;
    if (!PyArg_ParseTuple(args, "O|I", &idx, &threads) || file_open(self)) return NULL;
    PyObject *seq = PySequence_Fast(idx, "columns");
    if (!seq) return NULL;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint32_t *cols = malloc((size_t)n * 4 + 4);
    if (!cols) { Py_DECREF(seq); return PyErr_NoMemory(); }
    for (Py_ssize_t i = 0; i < n; i++) {
        long v = PyLong_AsLong(PySequence_Fast_GET_ITEM(seq, i));
        if ((v == -1 && PyErr_Occurred()) || v < 0 || (uint64_t)v >= self->ncols) { free(cols); Py_DECREF(seq); if (!PyErr_Occurred()) PyErr_SetString(PyExc_IndexError, "no such column"); return NULL; }
        cols[i] = (uint32_t)v;
    }
    Py_DECREF(seq);
    PyObject *r = read_phys(self, cols, (uint32_t)n, threads);
    free(cols);
    return r;
}

static PyArrayObject *rows_u64(PyObject *rows, int check_bounds, uint64_t nrows) {
    PyArrayObject *a = (PyArrayObject *)PyArray_FROM_OTF(rows, NPY_INT64, NPY_ARRAY_C_CONTIGUOUS | NPY_ARRAY_FORCECAST);
    if (!a) return NULL;
    if (PyArray_NDIM(a) != 1) { Py_DECREF(a); PyErr_SetString(PyExc_ValueError, "rows must be one-dimensional"); return NULL; }
    if (check_bounds) {
        const int64_t *p = PyArray_DATA(a);
        for (npy_intp i = 0; i < PyArray_SIZE(a); i++) if (p[i] < 0 || (uint64_t)p[i] >= nrows) { Py_DECREF(a); PyErr_SetString(PyExc_IndexError, "row out of range"); return NULL; }
    }
    return a;
}

/* physical values of column `col` at physical rows; selections spread over many blocks read the whole column (decoded in parallel) and index it */
static PyObject *phys_take(FileObj *self, uint32_t col, const uint64_t *rows, uint64_t n) {
    npy_intp dim = (npy_intp)n;
    PyObject *out = new_phys_array(self, col, dim);
    if (!out) return NULL;
    uint64_t isz = (uint64_t)v9_col_itemsize(self->f, col);
    char err[400] = {0};
    int rc = 0;
    V9File *f = self->f;
    void *buf = PyArray_DATA((PyArrayObject *)out);
    uint64_t nrows = self->nrows;
    Py_BEGIN_ALLOW_THREADS
    int dense = 0;
    if (n >= 8 && nrows * isz <= (256ull << 20)) {
        uint64_t bv = 65536 / isz, mn = UINT64_MAX, mx = 0, touched = 0, prev = UINT64_MAX;
        int ordered = 1;
        for (uint64_t i = 0; i < n; i++) {
            uint64_t b = rows[i] / bv;
            if (b < mn) mn = b;
            if (b > mx) mx = b;
            if (i && b < prev) ordered = 0;
            if (b != prev) touched++;
            prev = b;
        }
        if (mx - mn + 1 >= 4 && (ordered ? touched : mx - mn + 1) >= 4) dense = 1;      /* unordered: the span bounds the number of distinct blocks */
    }
    if (dense) {
        uint8_t *all = malloc(nrows * isz + 8);
        if (!all) rc = -2;
        else {
            uint32_t cols[1] = {col};
            void *outs[1] = {all};
            rc = v9_read_columns(f, cols, 1, outs, 0, err, sizeof err);
            if (!rc) for (uint64_t i = 0; i < n; i++) memcpy((uint8_t *)buf + i * isz, all + rows[i] * isz, (size_t)isz);
            free(all);
        }
    } else rc = v9_take(f, col, rows, n, buf, n * isz, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc == -2) { Py_DECREF(out); return PyErr_NoMemory(); }
    if (rc) { Py_DECREF(out); return fail("%s", err); }
    return out;
}

static PyObject *file_take_physical(FileObj *self, PyObject *args) {
    unsigned col;
    PyObject *rows;
    if (!PyArg_ParseTuple(args, "IO", &col, &rows) || file_open(self)) return NULL;
    if (col >= self->ncols) { PyErr_SetString(PyExc_IndexError, "no such column"); return NULL; }
    PyArrayObject *r = rows_u64(rows, 0, 0);
    if (!r) return NULL;
    PyObject *o = phys_take(self, col, PyArray_DATA(r), (uint64_t)PyArray_SIZE(r));
    Py_DECREF(r);
    return o;
}

/* the permutation, verified once: physical row -> original row (a bijection) */
static int ensure_perm(FileObj *self) {
    if (self->perm_col < 0 || self->perm) return 0;
    uint32_t col = (uint32_t)self->perm_col;
    uint64_t n = self->nrows;
    PyObject *l = read_phys(self, &col, 1, 0);
    if (!l) return -1;
    PyArrayObject *a = (PyArrayObject *)PyList_GET_ITEM(l, 0);
    uint32_t *p = malloc((n + 1) * 4), *inv = malloc((n + 1) * 4);
    uint8_t *seen = calloc(n / 8 + 2, 1);
    int ok = p && inv && seen;
    if (ok) {
        memcpy(p, PyArray_DATA(a), n * 4);
        Py_BEGIN_ALLOW_THREADS
        for (uint64_t i = 0; i < n && ok; i++) {
            uint32_t v = p[i];
            if (v >= n || (seen[v >> 3] >> (v & 7) & 1)) ok = 0;
            else { seen[v >> 3] |= (uint8_t)(1u << (v & 7)); inv[v] = (uint32_t)i; }
        }
        Py_END_ALLOW_THREADS
    }
    Py_DECREF(l);
    free(seen);
    if (!ok) { free(p); free(inv); if (!PyErr_Occurred()) fail("row permutation is not a bijection"); return -1; }
    self->perm = p; self->inv = inv;
    return 0;
}

/* dst[perm[i]] = src[i] */
static void scatter(void *dst, const void *src, const uint32_t *perm, uint64_t n, int isz) {
    switch (isz) {
    case 1: for (uint64_t i = 0; i < n; i++) ((uint8_t *)dst)[perm[i]] = ((const uint8_t *)src)[i]; break;
    case 2: for (uint64_t i = 0; i < n; i++) ((uint16_t *)dst)[perm[i]] = ((const uint16_t *)src)[i]; break;
    case 4: for (uint64_t i = 0; i < n; i++) ((uint32_t *)dst)[perm[i]] = ((const uint32_t *)src)[i]; break;
    default: for (uint64_t i = 0; i < n; i++) ((uint64_t *)dst)[perm[i]] = ((const uint64_t *)src)[i]; break;
    }
}

/* data in original row order: the same array, or a scattered copy when the file is clustered */
static PyObject *unpermute(FileObj *self, PyObject *phys) {
    if (self->perm_col < 0) { Py_INCREF(phys); return phys; }
    PyArrayObject *a = (PyArrayObject *)phys;
    PyObject *out = PyArray_SimpleNew(1, (npy_intp[]){PyArray_DIM(a, 0)}, PyArray_TYPE(a));
    if (!out) return NULL;
    uint64_t n = self->nrows;
    int isz = (int)PyArray_ITEMSIZE(a);
    Py_BEGIN_ALLOW_THREADS
    scatter(PyArray_DATA((PyArrayObject *)out), PyArray_DATA(a), self->perm, n, isz);
    Py_END_ALLOW_THREADS
    return out;
}

enum { TEXT_OBJECT = 0, TEXT_ARROW_DICT = 1, TEXT_ARROW_STRING = 2 };

static const uint8_t *table_of(FileObj *self, uint32_t col, uint32_t *cnt) {
    const uint8_t *blob = NULL;
    uint64_t len = 0;
    char err[400] = {0};
    int rc;
    V9File *f = self->f;
    Py_BEGIN_ALLOW_THREADS
    rc = v9_text_table(f, col, &blob, &len, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { fail("%s", err); return NULL; }
    *cnt = v9_col_count(f, col);
    return blob;
}

static uint64_t id_at(const void *ids, int isz, uint64_t i) {
    return isz == 1 ? ((const uint8_t *)ids)[i] : isz == 2 ? ((const uint16_t *)ids)[i] : ((const uint32_t *)ids)[i];
}

/* validity array (u1, 1 = valid) -> bool mask array (True = null) */
static PyObject *null_mask(PyObject *valid) {
    PyArrayObject *v = (PyArrayObject *)valid;
    npy_intp n = PyArray_DIM(v, 0);
    PyObject *m = PyArray_SimpleNew(1, &n, NPY_BOOL);
    if (!m) return NULL;
    const uint8_t *s = PyArray_DATA(v);
    uint8_t *d = PyArray_DATA((PyArrayObject *)m);
    for (npy_intp i = 0; i < n; i++) d[i] = s[i] == 0;
    return m;
}

/* text ids (original order) -> object array of str / None, or an Arrow array */
static PyObject *text_column(FileObj *self, uint32_t col, PyObject *ids, PyObject *valid, int mode) {
    PyArrayObject *ia = (PyArrayObject *)ids;
    uint64_t n = (uint64_t)PyArray_DIM(ia, 0);
    int isz = (int)PyArray_ITEMSIZE(ia);
    const void *idp = PyArray_DATA(ia);
    const uint8_t *vp = valid ? PyArray_DATA((PyArrayObject *)valid) : NULL;
    uint32_t cnt = 0;
    const uint8_t *tab = table_of(self, col, &cnt);
    if (!tab) return NULL;
    if (cnt == 0 && mode == TEXT_OBJECT) {
        npy_intp dim = (npy_intp)n;
        PyObject *out = PyArray_SimpleNew(1, &dim, NPY_OBJECT);
        if (!out) return NULL;
        PyObject **it = PyArray_DATA((PyArrayObject *)out);
        for (uint64_t i = 0; i < n; i++) { it[i] = Py_None; Py_INCREF(Py_None); }
        return out;
    }
    for (uint64_t i = 0; i < n; i++) if (id_at(idp, isz, i) >= cnt) return fail("text id out of range");
    const uint8_t *body = tab + 4ull * (cnt + 1ull);
    const uint32_t *offs = (const uint32_t *)(const void *)tab;           /* count + 1 little-endian u32 (the table is verified and aligned by the reader) */
    if (mode == TEXT_OBJECT) {
        npy_intp dim = (npy_intp)n;
        PyObject *out = PyArray_SimpleNew(1, &dim, NPY_OBJECT);
        if (!out) return NULL;
        PyObject **it = PyArray_DATA((PyArrayObject *)out);
        for (uint64_t i = 0; i < n; i++) it[i] = NULL;
        PyObject **cache = self->tcache[col];
        if (!cache) { cache = self->tcache[col] = calloc(cnt ? cnt : 1, sizeof *cache); if (!cache) { Py_DECREF(out); return PyErr_NoMemory(); } }
        for (uint64_t i = 0; i < n; i++) {
            PyObject *s;
            if (vp && !vp[i]) { s = Py_None; Py_INCREF(s); }
            else {
                uint64_t id = id_at(idp, isz, i);
                s = cache[id];
                if (!s) {
                    uint32_t a = offs[id], b = offs[id + 1];
                    s = cache[id] = PyUnicode_DecodeUTF8((const char *)body + a, (Py_ssize_t)(b - a), "strict");
                    if (!s) { for (uint64_t j = 0; j < i; j++) Py_XDECREF(it[j]); for (uint64_t j = i; j < n; j++) it[j] = NULL; Py_DECREF(out); return NULL; }
                }
                Py_INCREF(s);
            }
            it[i] = s;
        }
        return out;
    }
    if (mode == TEXT_ARROW_STRING) {
        uint64_t *off = malloc((n + 1) * 8), total = 0;
        if (!off) return PyErr_NoMemory();
        for (uint64_t i = 0; i < n; i++) {
            off[i] = total;
            if (vp && !vp[i]) continue;
            uint64_t id = id_at(idp, isz, i);
            total += offs[id + 1] - offs[id];
        }
        off[n] = total;
        uint8_t *data = malloc(total + 8);
        if (!data) { free(off); return PyErr_NoMemory(); }
        for (uint64_t i = 0; i < n; i++) {
            if (vp && !vp[i]) continue;
            uint64_t id = id_at(idp, isz, i);
            memcpy(data + off[i], body + offs[id], offs[id + 1] - offs[id]);
        }
        PyObject *arr = arrow_strings("U", n, vp, off, data);
        if (arr && total < (1ull << 31)) {                   /* plain string, as pyarrow's dictionary_decode gives */
            PyObject *pa = PyImport_ImportModule("pyarrow");
            PyObject *st = pa ? PyObject_CallMethod(pa, "string", NULL) : NULL;
            PyObject *cast = st ? PyObject_CallMethod(arr, "cast", "O", st) : NULL;
            Py_XDECREF(pa); Py_XDECREF(st); Py_DECREF(arr);
            return cast;
        }
        return arr;
    }
    /* dictionary array: ids as int32 / int64 indices over the string table */
    uint64_t bodylen = offs[cnt];
    int small = bodylen < (1ull << 31);
    void *doffs = malloc(((uint64_t)cnt + 1) * (small ? 4 : 8));
    uint8_t *dbody = malloc(bodylen + 8);
    if (!doffs || !dbody) { free(doffs); free(dbody); return PyErr_NoMemory(); }
    for (uint32_t j = 0; j <= cnt; j++) { if (small) ((int32_t *)doffs)[j] = (int32_t)offs[j]; else ((int64_t *)doffs)[j] = (int64_t)offs[j]; }
    memcpy(dbody, body, bodylen);
    PyObject *dic = arrow_strings(small ? "u" : "U", cnt, NULL, doffs, dbody);
    if (!dic) return NULL;
    npy_intp dim = (npy_intp)n;
    int idtype = cnt < (1u << 31) ? NPY_INT32 : NPY_INT64;
    PyObject *idx = PyArray_SimpleNew(1, &dim, idtype);
    if (!idx) { Py_DECREF(dic); return NULL; }
    for (uint64_t i = 0; i < n; i++) {
        uint64_t id = id_at(idp, isz, i);
        if (idtype == NPY_INT32) ((int32_t *)PyArray_DATA((PyArrayObject *)idx))[i] = (int32_t)id; else ((int64_t *)PyArray_DATA((PyArrayObject *)idx))[i] = (int64_t)id;
    }
    PyObject *pa = PyImport_ImportModule("pyarrow"), *mask = valid ? null_mask(valid) : NULL, *arr = NULL, *ia2 = NULL;
    if (pa) {
        PyObject *kw = PyDict_New();
        if (mask && kw) PyDict_SetItemString(kw, "mask", mask);
        PyObject *fn = PyObject_GetAttrString(pa, "array"), *a1 = PyTuple_Pack(1, idx);
        ia2 = fn && a1 && kw ? PyObject_Call(fn, a1, kw) : NULL;
        Py_XDECREF(fn); Py_XDECREF(a1); Py_XDECREF(kw);
        PyObject *da = PyObject_GetAttrString(pa, "DictionaryArray");
        arr = ia2 && da ? PyObject_CallMethod(da, "from_arrays", "OO", ia2, dic) : NULL;
        Py_XDECREF(da);
    }
    Py_XDECREF(pa); Py_XDECREF(mask); Py_XDECREF(ia2); Py_DECREF(idx); Py_DECREF(dic);
    return arr;
}

/* a decoded logical column: `data` is in original row order (new ref consumed), valid (u1 array) or NULL */
static PyObject *make_logical(FileObj *self, uint32_t col, PyObject *data, PyObject *valid, int tmode) {
    int kind = v9_col_kind(self->f, col);
    PyObject *out = NULL;
    if (kind == V9_TEXT) { out = text_column(self, col, data, valid, tmode); Py_DECREF(data); return out; }
    if (kind == V9_DATETIME) {
        char fmt[16];
        snprintf(fmt, sizeof fmt, "M8[%s]", UNIT_NAMES[v9_col_param(self->f, col)]);
        out = PyObject_CallMethod(data, "view", "s", fmt);
        Py_DECREF(data);
        return out;
    }
    if (kind == V9_SCALED) {
        PyArrayObject *a = (PyArrayObject *)data;
        npy_intp n = PyArray_DIM(a, 0);
        out = PyArray_SimpleNew(1, &n, NPY_FLOAT64);
        if (out) {
            double p = 1.0;
            for (int k = v9_col_param(self->f, col); k > 0; k--) p *= 10.0;
            const int64_t *s = PyArray_DATA(a);
            double *d = PyArray_DATA((PyArrayObject *)out);
            Py_BEGIN_ALLOW_THREADS
            for (npy_intp i = 0; i < n; i++) d[i] = (double)s[i] / p;
            Py_END_ALLOW_THREADS
        }
        Py_DECREF(data);
    } else if (v9_col_scale(self->f, col) >= 0) {              /* decimal64 (format revision 2): an object array of decimal.Decimal, None where null */
        PyArrayObject *a = (PyArrayObject *)data;
        out = decimal_array(PyArray_DATA(a), PyArray_DIM(a, 0), valid ? PyArray_DATA((PyArrayObject *)valid) : NULL, 1, v9_col_scale(self->f, col));
        Py_DECREF(data);
        return out;                                         /* nulls are already None */
    } else if (kind == V9_BOOL) {
        out = PyObject_CallMethod(data, "astype", "s", "?");
        Py_DECREF(data);
    } else out = data;
    if (!out) return NULL;
    if (valid) { PyObject *m = null_mask(valid); if (!m) { Py_DECREF(out); return NULL; } return masked(out, m); }
    return out;
}

static int parse_tmode(PyObject *t, int *mode) {
    const char *s = t && t != Py_None ? PyUnicode_AsUTF8(t) : "object";
    if (!s) return -1;
    if (!strcmp(s, "object")) *mode = TEXT_OBJECT;
    else if (!strcmp(s, "dictionary")) *mode = TEXT_ARROW_DICT;
    else if (!strcmp(s, "string")) *mode = TEXT_ARROW_STRING;
    else return (fail("text must be \"object\", \"dictionary\" or \"string\""), -1);
    return 0;
}

static int file_col(FileObj *self, PyObject *name, uint32_t *col) {
    Py_ssize_t kl;
    const char *nm = PyUnicode_Check(name) ? PyUnicode_AsUTF8AndSize(name, &kl) : NULL;
    int64_t i = nm ? v9_find_col(self->f, nm, (uint32_t)kl) : -1;
    if (i < 0 || hidden_name(nm, kl)) { PyErr_Clear(); PyErr_SetObject(PyExc_KeyError, name); return -1; }
    *col = (uint32_t)i;
    return 0;
}

/* the logical columns `names` (default: all) as {name: array}; one parallel read of every physical column involved */
static PyObject *read_logical(FileObj *self, PyObject *names, unsigned threads, int tmode, int as_list) {
    PyObject *seq = NULL;
    Py_ssize_t m;
    if (names && names != Py_None) { seq = PySequence_Fast(names, "names"); if (!seq) return NULL; m = PySequence_Fast_GET_SIZE(seq); }
    else {
        seq = PyList_New(0);
        for (uint32_t i = 0; seq && i < self->ncols; i++) {
            uint32_t nl;
            const char *nm = v9_col_name(self->f, i, &nl);
            if (nl && nm[0] == 0) continue;
            PyObject *s = PyUnicode_DecodeUTF8(nm, nl, "strict");
            if (!s || PyList_Append(seq, s)) { Py_XDECREF(s); Py_DECREF(seq); return NULL; }
            Py_DECREF(s);
        }
        if (!seq) return NULL;
        m = PyList_GET_SIZE(seq);
    }
    uint32_t *cols = malloc(((size_t)m * 2 + 2) * 4), *where = malloc(((size_t)m * 2 + 2) * 4);
    uint32_t *need = malloc(((size_t)m * 2 + 2) * 4), nn = 0;
    int *slot_data = malloc(((size_t)m + 1) * sizeof(int)), *slot_valid = malloc(((size_t)m + 1) * sizeof(int));
    PyObject *res = NULL, *phys = NULL;
    if (!cols || !where || !need || !slot_data || !slot_valid) { PyErr_NoMemory(); goto done; }
    for (Py_ssize_t i = 0; i < m; i++) {
        PyObject *nm = PySequence_Fast_GET_ITEM(seq, i);
        uint32_t c;
        if (file_col(self, nm, &c)) goto done;
        cols[i] = c;
        uint32_t v = v9_col_valid(self->f, c);
        int sd = -1, sv = -1;
        for (uint32_t k = 0; k < nn; k++) { if (need[k] == c) sd = (int)k; if (v != V9_NO_COL && need[k] == v) sv = (int)k; }
        if (sd < 0) { need[nn] = c; sd = (int)nn++; }
        if (v != V9_NO_COL && sv < 0) { need[nn] = v; sv = (int)nn++; }
        slot_data[i] = sd; slot_valid[i] = sv;
    }
    {
        /* string tables are prepared in parallel before the columns are decoded */
        uint32_t tc[256], ntc = 0;
        for (Py_ssize_t i = 0; i < m && ntc < 256; i++) if (v9_col_kind(self->f, cols[i]) == V9_TEXT) tc[ntc++] = cols[i];
        if (ntc) {
            char err[400] = {0};
            int rc;
            V9File *f = self->f;
            Py_BEGIN_ALLOW_THREADS
            rc = v9_text_tables(f, tc, ntc, 0, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc) { fail("%s", err); goto done; }
        }
    }
    if (ensure_perm(self)) goto done;
    phys = read_phys(self, need, nn, threads);
    if (!phys) goto done;
    res = as_list ? PyList_New(m) : PyDict_New();
    for (Py_ssize_t i = 0; res && i < m; i++) {
        PyObject *d = unpermute(self, PyList_GET_ITEM(phys, slot_data[i]));
        PyObject *v = slot_valid[i] >= 0 ? unpermute(self, PyList_GET_ITEM(phys, slot_valid[i])) : NULL;
        if (!d || (slot_valid[i] >= 0 && !v)) { Py_XDECREF(d); Py_XDECREF(v); Py_DECREF(res); res = NULL; break; }
        PyObject *col = make_logical(self, cols[i], d, v, tmode);
        Py_XDECREF(v);
        if (!col) { Py_DECREF(res); res = NULL; break; }
        if (as_list) PyList_SET_ITEM(res, i, col);
        else { if (PyDict_SetItem(res, PySequence_Fast_GET_ITEM(seq, i), col)) { Py_DECREF(col); Py_DECREF(res); res = NULL; break; } Py_DECREF(col); }
    }
done:
    Py_XDECREF(phys);
    Py_XDECREF(seq);
    free(cols); free(where); free(need); free(slot_data); free(slot_valid);
    return res;
}

static PyObject *file_read_all(FileObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"names", "threads", "text", NULL};
    PyObject *names = Py_None, *text = Py_None;
    unsigned threads = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OIO", kws, &names, &threads, &text) || file_open(self)) return NULL;
    int tmode;
    if (parse_tmode(text, &tmode)) return NULL;
    return read_logical(self, names, threads, tmode, 0);
}

static PyObject *file_column(FileObj *self, PyObject *name) {
    if (file_open(self)) return NULL;
    PyObject *one = PyList_New(1);
    Py_INCREF(name);
    PyList_SET_ITEM(one, 0, name);
    PyObject *l = read_logical(self, one, 0, TEXT_OBJECT, 1);
    Py_DECREF(one);
    if (!l) return NULL;
    PyObject *r = PyList_GET_ITEM(l, 0);
    Py_INCREF(r);
    Py_DECREF(l);
    return r;
}

/* arrow table: columns as Arrow arrays; text as dictionary arrays ("dictionary") or plain strings ("string") */
static PyObject *file_to_arrow(FileObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"names", "text", "threads", NULL};
    PyObject *names = Py_None, *text = Py_None;
    unsigned threads = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OOI", kws, &names, &text, &threads) || file_open(self)) return NULL;
    const char *ts = text == Py_None ? "dictionary" : PyUnicode_AsUTF8(text);
    if (!ts || (strcmp(ts, "dictionary") && strcmp(ts, "string"))) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "text must be \"dictionary\" or \"string\""); return NULL; }
    int tmode = !strcmp(ts, "string") ? TEXT_ARROW_STRING : TEXT_ARROW_DICT;
    PyObject *pa = PyImport_ImportModule("pyarrow");
    if (!pa) return NULL;
    PyObject *nl = names == Py_None ? NULL : PySequence_List(names);
    if (!nl) {
        if (names != Py_None) { Py_DECREF(pa); return NULL; }
        nl = PyList_New(0);
        for (uint32_t i = 0; i < self->ncols; i++) {
            uint32_t l;
            const char *nm = v9_col_name(self->f, i, &l);
            if (l && nm[0] == 0) continue;
            PyObject *s = PyUnicode_DecodeUTF8(nm, l, "strict");
            if (!s || PyList_Append(nl, s)) { Py_XDECREF(s); Py_DECREF(nl); Py_DECREF(pa); return NULL; }
            Py_DECREF(s);
        }
    }
    PyObject *cols = read_logical(self, nl, threads, tmode, 1), *arrays = NULL, *tbl = NULL;
    if (cols) {
        arrays = PyList_New(PyList_GET_SIZE(cols));
        PyObject *arr_fn = PyObject_GetAttrString(pa, "array"), *tsfn = PyObject_GetAttrString(pa, "timestamp"), *d32 = PyObject_CallMethod(pa, "date32", NULL);
        for (Py_ssize_t i = 0; arrays && i < PyList_GET_SIZE(cols); i++) {
            PyObject *v = PyList_GET_ITEM(cols, i), *a = NULL;
            uint32_t c;
            if (file_col(self, PyList_GET_ITEM(nl, i), &c)) { Py_CLEAR(arrays); break; }
            if (v9_col_kind(self->f, c) == V9_TEXT) { Py_INCREF(v); a = v; }
            else if (PyObject_IsInstance(v, MaskedArrayType) == 1) {
                PyObject *data = PyObject_CallFunctionObjArgs(np_ma_getdata, v, NULL), *mask = PyObject_CallFunctionObjArgs(np_ma_getmaskarray, v, NULL), *kwd = PyDict_New();
                if (data && mask && kwd && !PyDict_SetItemString(kwd, "mask", mask)) { PyObject *t1 = PyTuple_Pack(1, data); a = t1 ? PyObject_Call(arr_fn, t1, kwd) : NULL; Py_XDECREF(t1); }
                Py_XDECREF(data); Py_XDECREF(mask); Py_XDECREF(kwd);
            } else if (PyArray_Check(v) && PyArray_DESCR((PyArrayObject *)v)->kind == 'M') {
                int u = v9_col_param(self->f, c);
                if (u == 3) { PyObject *kwd = PyDict_New(), *t1 = PyTuple_Pack(1, v); if (kwd && t1 && !PyDict_SetItemString(kwd, "type", d32)) a = PyObject_Call(arr_fn, t1, kwd); Py_XDECREF(kwd); Py_XDECREF(t1); }
                else if (u >= 6) {
                    PyObject *ty = PyObject_CallFunction(tsfn, "s", UNIT_NAMES[u]), *kwd = PyDict_New(), *t1 = PyTuple_Pack(1, v);
                    if (ty && kwd && t1 && !PyDict_SetItemString(kwd, "type", ty)) a = PyObject_Call(arr_fn, t1, kwd);
                    Py_XDECREF(ty); Py_XDECREF(kwd); Py_XDECREF(t1);
                } else { PyErr_Format(PyExc_ValueError, "datetime unit %s cannot be exported (use s, ms, us, ns or D)", UNIT_NAMES[u]); }
            } else a = PyObject_CallFunctionObjArgs(arr_fn, v, NULL);
            if (!a) { Py_CLEAR(arrays); break; }
            PyList_SET_ITEM(arrays, i, a);
        }
        Py_XDECREF(arr_fn); Py_XDECREF(tsfn); Py_XDECREF(d32);
        if (arrays) {
            PyObject *kwd = PyDict_New(), *fn = PyObject_GetAttrString(pa, "table"), *t1 = PyTuple_Pack(1, arrays);
            if (kwd && fn && t1 && !PyDict_SetItemString(kwd, "names", nl)) tbl = PyObject_Call(fn, t1, kwd);
            Py_XDECREF(kwd); Py_XDECREF(fn); Py_XDECREF(t1);
        }
    }
    Py_XDECREF(cols); Py_XDECREF(arrays); Py_DECREF(nl); Py_DECREF(pa);
    return tbl;
}

/* values at ORIGINAL row numbers */
static PyObject *file_take(FileObj *self, PyObject *args, PyObject *kw) {
    static char *kws[] = {"name", "rows", "text", NULL};
    PyObject *name, *rows, *text = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO|O", kws, &name, &rows, &text) || file_open(self)) return NULL;
    uint32_t col;
    int tmode;
    if (file_col(self, name, &col) || parse_tmode(text, &tmode)) return NULL;
    PyArrayObject *r = rows_u64(rows, 1, self->nrows);
    if (!r) return NULL;
    uint64_t n = (uint64_t)PyArray_SIZE(r);
    uint64_t *ph = malloc((n + 1) * 8);
    if (!ph) { Py_DECREF(r); return PyErr_NoMemory(); }
    const int64_t *src = PyArray_DATA(r);
    PyObject *res = NULL, *data = NULL, *valid = NULL;
    if (ensure_perm(self)) goto done;
    for (uint64_t i = 0; i < n; i++) ph[i] = self->perm_col >= 0 ? self->inv[src[i]] : (uint64_t)src[i];
    data = phys_take(self, col, ph, n);
    if (!data) goto done;
    uint32_t vc = v9_col_valid(self->f, col);
    if (vc != V9_NO_COL) { valid = phys_take(self, vc, ph, n); if (!valid) goto done; }
    res = make_logical(self, col, data, valid, tmode);
    data = NULL;
done:
    Py_XDECREF(data); Py_XDECREF(valid);
    free(ph);
    Py_DECREF(r);
    return res;
}

static int cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

/* rows (original numbers, ascending) where every column equals its value; None matches nulls */
static PyObject *file_fetch_x(FileObj *self, PyObject *preds, int count_only) {
    if (file_open(self)) return NULL;
    if (!PyDict_Check(preds)) { PyErr_SetString(PyExc_TypeError, "preds must be a dict {column: value}"); return NULL; }
    Py_ssize_t nc = PyDict_Size(preds);
    V9Pred *ps = malloc(((size_t)nc * 2 + 2) * sizeof *ps);
    PyObject *keep = PyList_New(0), *res = NULL;
    uint64_t *rows = NULL, cnt = 0;
    if (!ps || !keep) { free(ps); Py_XDECREF(keep); return PyErr_NoMemory(); }
    uint32_t np = 0;
    int dead = 0;
    Py_ssize_t pos = 0;
    PyObject *k, *v;
    while (PyDict_Next(preds, &pos, &k, &v)) {
        uint32_t c;
        if (file_col(self, k, &c)) goto done;
        V9ColInfo ci = {c, v9_col_valid(self->f, c), v9_col_count(self->f, c), v9_col_kind(self->f, c), v9_col_dtype(self->f, c), v9_col_itemsize(self->f, c), v9_col_param(self->f, c), v9_col_scale(self->f, c)};
        V9Where w;
        memset(&w, 0, sizeof w);
        if (where_value(&w, v, ci.kind == V9_DATETIME, keep)) goto done;
        V9Pred pr[2];
        uint32_t n2 = 0;
        V9TextCond tc;
        int d = 0;
        v9e_condition(&ci, &w, pr, &n2, &tc, &d);
        if (d == 2) { PyErr_SetString(PyExc_ValueError, "a range bound does not fit the column"); goto done; }
        if (d) { dead = 1; continue; }
        if (tc.has && !(tc.op & V9P_RANGE)) {
            int64_t idx = -1;
            char err[400] = {0};
            int rc;
            V9File *f = self->f;
            Py_BEGIN_ALLOW_THREADS
            rc = v9_text_find(f, tc.col, tc.key, tc.klen, &idx, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc < 0) { fail("%s", err); goto done; }
            if (!rc) { dead = 1; continue; }
            pr[n2++] = (V9Pred){tc.col, 0, idx, 0.0, 0, 0, 0.0};
        } else if (tc.has) {                                                   /* text range: the ids lo .. hi - 1 of the sorted string table */
            uint64_t a = 0, b = 0;
            char err[400] = {0};
            int rc = 0;
            V9File *f = self->f;
            Py_BEGIN_ALLOW_THREADS
            if (tc.op & V9P_LO) rc = v9_text_bound(f, tc.col, tc.key, tc.klen, (tc.op & V9P_LOX) != 0, &a, err, sizeof err);
            if (!rc && (tc.op & V9P_HI)) rc = v9_text_bound(f, tc.col, tc.key2, tc.klen2, (tc.op & V9P_HIX) == 0, &b, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc < 0) { fail("%s", err); goto done; }
            V9Pred r = {tc.col, 0, 0, 0.0, V9P_RANGE, 0, 0.0};
            if (tc.op & V9P_LO) { r.op |= V9P_LO; r.i = (int64_t)a; }
            if (tc.op & V9P_HI) { r.op |= V9P_HI; r.i2 = (int64_t)b - 1; }
            if (((tc.op & V9P_HI) && b == 0) || ((tc.op & V9P_LO) && (tc.op & V9P_HI) && a > b - 1)) { dead = 1; continue; }
            pr[n2++] = r;
        }
        for (uint32_t j = 0; j < n2; j++) {                                    /* the same physical column twice must agree */
            int dup = 0;
            for (uint32_t q = 0; q < np; q++)
                if (ps[q].col == pr[j].col) { dup = 1; if (ps[q].is_float != pr[j].is_float || ps[q].i != pr[j].i || ps[q].d != pr[j].d || ps[q].op != pr[j].op || ps[q].i2 != pr[j].i2 || ps[q].d2 != pr[j].d2) dead = 1; }
            if (!dup) ps[np++] = pr[j];
        }
    }
    if (dead) { if (count_only) { res = Py_BuildValue("(iO)", 0, Py_True); goto done; } npy_intp z = 0; res = PyArray_SimpleNew(1, &z, NPY_INT64); goto done; }
    if (count_only) {                                                            /* the number of rows, from the value counts when one dictionary predicate decides it */
        char err[400] = {0};
        uint64_t total = 0;
        int rc, fast = 0;
        V9File *f = self->f;
        Py_BEGIN_ALLOW_THREADS
        rc = v9_count(f, ps, np, &total, &fast, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (rc) { fail("%s", err); goto done; }
        res = Py_BuildValue("(KO)", (unsigned long long)total, fast ? Py_True : Py_False);
        goto done;
    }
    if (ensure_perm(self)) goto done;
    {
        char err[400] = {0};
        int rc;
        V9File *f = self->f;
        uint32_t perm_col = (uint32_t)self->perm_col;
        int clustered = self->perm_col >= 0;
        const uint32_t *perm = self->perm;
        Py_BEGIN_ALLOW_THREADS
        rc = v9_fetch(f, ps, np, &rows, &cnt, err, sizeof err);
        if (!rc && clustered && cnt) {                                         /* physical rows -> original numbers, ascending */
            for (uint64_t i = 0; i < cnt; i++) rows[i] = perm[rows[i]];
            qsort(rows, (size_t)cnt, 8, cmp_u64);
        }
        Py_END_ALLOW_THREADS
        (void)perm_col;
        if (rc) { fail("%s", err); goto done; }
    }
    {
        npy_intp n = (npy_intp)cnt;
        res = PyArray_SimpleNew(1, &n, NPY_INT64);
        if (res && cnt) memcpy(PyArray_DATA((PyArrayObject *)res), rows, (size_t)cnt * 8);
    }
done:
    v9_free(rows);
    free(ps);
    Py_DECREF(keep);
    return res;
}

static PyObject *file_transforms(FileObj *self, PyObject *unused) {
    (void)unused;
    if (file_open(self)) return NULL;
    uint32_t n = v9_nxform(self->f);
    PyObject *l = PyList_New(n);
    for (uint32_t k = 0; l && k < n; k++) {
        const uint8_t *nm; uint32_t nl, sc; int op; int64_t pm;
        v9_xform(self->f, k, &nm, &nl, &op, &sc, &pm);
        uint32_t sl;
        const char *sn = v9_col_name(self->f, sc, &sl);
        PyObject *t = Py_BuildValue("(s#is#L)", (const char *)nm, (Py_ssize_t)nl, op, sn, (Py_ssize_t)sl, (long long)pm);
        if (!t) { Py_DECREF(l); return NULL; }
        PyList_SET_ITEM(l, k, t);
    }
    return l;
}

static PyObject *file_cluster_key(FileObj *self, PyObject *unused) {
    (void)unused;
    if (file_open(self)) return NULL;
    uint32_t n = 0;
    const uint8_t *k = v9_cluster_key(self->f, &n);
    if (!k) Py_RETURN_NONE;
    return PyUnicode_DecodeUTF8((const char *)k, (Py_ssize_t)n, "strict");
}

/* histogram(name) -> (first key, last key, counts as a uint64 array) of the column's histogram record (SPEC section 6, kind 11), or None */
static PyObject *file_histogram(FileObj *self, PyObject *name) {
    uint32_t col, nb, w;
    uint64_t k0, k1;
    const uint8_t *cn;
    if (file_col(self, name, &col)) return NULL;
    if (v9_hist(self->f, col, &k0, &k1, &nb, &cn, &w)) Py_RETURN_NONE;
    npy_intp n = nb;
    PyObject *arr = PyArray_SimpleNew(1, &n, NPY_UINT64);
    if (!arr) return NULL;
    uint64_t *o = PyArray_DATA((PyArrayObject *)arr);
    for (uint32_t j = 0; j < nb; j++) { if (w == 4) { uint32_t v; memcpy(&v, cn + 4ull * j, 4); o[j] = v; } else memcpy(&o[j], cn + 8ull * j, 8); }
    return Py_BuildValue("(KKN)", (unsigned long long)k0, (unsigned long long)k1, arr);
}

static PyObject *file_fetch(FileObj *self, PyObject *preds) { return file_fetch_x(self, preds, 0); }
static PyObject *file_count(FileObj *self, PyObject *preds) { return file_fetch_x(self, preds, 1); }

static PyObject *file_text_find(FileObj *self, PyObject *args) {
    unsigned col;
    Py_buffer key;
    if (!PyArg_ParseTuple(args, "Iy*", &col, &key) || file_open(self)) return NULL;
    int64_t idx = -1;
    char err[400] = {0};
    int rc;
    V9File *f = self->f;
    Py_BEGIN_ALLOW_THREADS
    rc = v9_text_find(f, col, key.buf, (uint64_t)key.len, &idx, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyBuffer_Release(&key);
    if (rc < 0) return fail("%s", err);
    return PyLong_FromLongLong(rc ? idx : -1);
}

/* (offsets as a uint32 array, string bytes, count): copies, valid after close */
static PyObject *file_strings(FileObj *self, PyObject *arg) {
    if (file_open(self)) return NULL;
    long col = PyLong_AsLong(arg);
    if (col == -1 && PyErr_Occurred()) return NULL;
    if (col < 0 || (uint64_t)col >= self->ncols || v9_col_kind(self->f, (uint32_t)col) != V9_TEXT) { PyErr_SetString(PyExc_IndexError, "not a text column"); return NULL; }
    uint32_t cnt;
    const uint8_t *tab = table_of(self, (uint32_t)col, &cnt);
    if (!tab) return NULL;
    npy_intp n = (npy_intp)cnt + 1;
    PyObject *offs = PyArray_SimpleNew(1, &n, NPY_UINT32);
    if (!offs) return NULL;
    memcpy(PyArray_DATA((PyArrayObject *)offs), tab, (size_t)n * 4);
    uint32_t last = ((const uint32_t *)(const void *)tab)[cnt];
    PyObject *body = PyBytes_FromStringAndSize((const char *)tab + 4 * ((size_t)cnt + 1), last);
    PyObject *r = body ? Py_BuildValue("(OOI)", offs, body, cnt) : NULL;
    Py_DECREF(offs);
    Py_XDECREF(body);
    return r;
}

static PyObject *file_verify(FileObj *self, PyObject *noargs) {
    (void)noargs;
    if (file_open(self)) return NULL;
    char err[400] = {0};
    int rc;
    V9File *f = self->f;
    Py_BEGIN_ALLOW_THREADS
    rc = v9_verify(f, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) return fail("%s", err);
    Py_RETURN_TRUE;
}

static PyObject *file_warm(FileObj *self, PyObject *noargs) {
    (void)noargs;
    if (file_open(self)) return NULL;
    char err[400] = {0};
    V9WarmStats st = {0, 0, 0};
    int rc;
    V9File *f = self->f;
    double t0 = now_s();
    Py_BEGIN_ALLOW_THREADS
    rc = v9_warm(f, 1, &st, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) return fail("%s", err);
    if (ensure_perm(self)) return NULL;
    return Py_BuildValue("{s:K,s:K,s:K,s:d}", "blocks_verified", (unsigned long long)st.blocks, "dictionaries", (unsigned long long)st.dicts, "string_tables",
                         (unsigned long long)st.tables, "seconds", now_s() - t0);
}

static PyObject *file_prepare_tables(FileObj *self, PyObject *ids) {
    if (file_open(self)) return NULL;
    PyObject *seq = PySequence_Fast(ids, "ids");
    if (!seq) return NULL;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint32_t *c = malloc((size_t)n * 4 + 4);
    if (!c) { Py_DECREF(seq); return PyErr_NoMemory(); }
    for (Py_ssize_t i = 0; i < n; i++) c[i] = (uint32_t)PyLong_AsUnsignedLong(PySequence_Fast_GET_ITEM(seq, i));
    Py_DECREF(seq);
    char err[400] = {0};
    int rc;
    V9File *f = self->f;
    Py_BEGIN_ALLOW_THREADS
    rc = v9_text_tables(f, c, (uint32_t)n, 0, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(c);
    if (rc) return fail("%s", err);
    Py_RETURN_NONE;
}

static PyMemberDef file_members[] = {{"nrows", T_ULONGLONG, offsetof(FileObj, nrows), READONLY, "rows"}, {"perm_col", T_LONGLONG, offsetof(FileObj, perm_col), READONLY, "index of the row permutation column or -1"}, {NULL, 0, 0, 0, NULL}};
static PyMethodDef file_methods[] = {
    {"meta", (PyCFunction)file_meta, METH_NOARGS, "[(name, dtype, kind, param, valid column, string count, decimal places or -1)]"},
    {"columns", (PyCFunction)file_columns, METH_VARARGS, "columns([indices], threads=0): physical columns decoded in parallel"},
    {"take_physical", (PyCFunction)file_take_physical, METH_VARARGS, "take_physical(index, physical rows)"},
    {"read_all", (PyCFunction)file_read_all, METH_VARARGS | METH_KEYWORDS, "read_all(names=None, threads=0, text='object') -> {name: array}"},
    {"column", (PyCFunction)file_column, METH_O, "one logical column"},
    {"to_arrow", (PyCFunction)file_to_arrow, METH_VARARGS | METH_KEYWORDS, "to_arrow(names=None, text='dictionary', threads=0) -> pyarrow.Table"},
    {"take", (PyCFunction)file_take, METH_VARARGS | METH_KEYWORDS, "take(name, original rows, text='object')"},
    {"fetch", (PyCFunction)file_fetch, METH_O, "fetch({column: value}) -> original rows"},
    {"cluster_key", (PyCFunction)file_cluster_key, METH_NOARGS, "name of the clustering column or None"},
    {"transforms", (PyCFunction)file_transforms, METH_NOARGS, "[(name, op, source column, param)]: the virtual columns"},
    {"histogram", (PyCFunction)file_histogram, METH_O, "histogram(column) -> (first key, last key, bucket counts) or None (SPEC section 6, kind 11)"},
    {"count", (PyCFunction)file_count, METH_O, "count({column: value}) -> (rows, answered from the stored value counts)"},
    {"text_find", (PyCFunction)file_text_find, METH_VARARGS, "text_find(index, bytes)"},
    {"strings", (PyCFunction)file_strings, METH_O, "(offsets, body, count) of a text column"},
    {"prepare_tables", (PyCFunction)file_prepare_tables, METH_O, "decode and verify several string tables in parallel"},
    {"verify", (PyCFunction)file_verify, METH_NOARGS, "full verification"},
    {"warm", (PyCFunction)file_warm, METH_NOARGS, "checks every block once, decodes dictionaries and string tables, verifies the permutation: later reads find them cached"},
    {"close", (PyCFunction)file_close, METH_NOARGS, "closes the file"},
    {"__enter__", (PyCFunction)file_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)file_exit, METH_VARARGS, NULL},
    {NULL, NULL, 0, NULL}};

static PyTypeObject FileType = {PyVarObject_HEAD_INIT(NULL, 0).tp_name = "vcol._vcolc.File", .tp_basicsize = sizeof(FileObj), .tp_dealloc = (destructor)file_dealloc,
                                .tp_flags = Py_TPFLAGS_DEFAULT, .tp_methods = file_methods, .tp_members = file_members, .tp_init = (initproc)file_init, .tp_new = PyType_GenericNew};

/* ------------------------------------------------------------------ module */
static PyMethodDef module_methods[] = {
    {"text_transform", text_transform, METH_VARARGS, "text_transform(op, object array) -> (int32 lengths, invalid mask or None): virtual columns 7 and 8 (SPEC section 14)"},
    {"transform", xform_compute, METH_VARARGS, "transform(op, param, int64 array, unit) -> (values, invalid mask or None): virtual columns (SPEC section 14)"},
    {"write_columns", write_columns_impl, METH_VARARGS,
     "write_columns(path, columns, level, store_level, allow, threads=0, scale_level=14, raw_text=False, cluster_by=None, decide_level=-1) -> dict"},
    {NULL, NULL, 0, NULL}};

static struct PyModuleDef moduledef = {PyModuleDef_HEAD_INIT, "vcol._vcolc", "VCL9 C extension: writer, engine and the Python object boundary", -1, module_methods, NULL, NULL, NULL, NULL};

PyMODINIT_FUNC PyInit__vcolc(void) {
    import_array();
    PyObject *ma = PyImport_ImportModule("numpy.ma"), *np = PyImport_ImportModule("numpy");
    if (!ma || !np) return NULL;
    {
        PyObject *dm = PyImport_ImportModule("decimal");
        decimal_cls = dm ? PyObject_GetAttrString(dm, "Decimal") : NULL;
        Py_XDECREF(dm);
        if (!decimal_cls) return NULL;
    }
    np_ma_getdata = PyObject_GetAttrString(ma, "getdata");
    np_ma_getmaskarray = PyObject_GetAttrString(ma, "getmaskarray");
    np_ma_masked_array = PyObject_GetAttrString(ma, "MaskedArray");
    MaskedArrayType = np_ma_masked_array;
    np_array = PyObject_GetAttrString(np, "array");
    Py_DECREF(ma);
    Py_DECREF(np);
    if (!np_ma_getdata || !np_ma_getmaskarray || !np_ma_masked_array || !np_array) return NULL;
    if (PyType_Ready(&SpillType) < 0 || PyType_Ready(&ReaderType) < 0 || PyType_Ready(&FileType) < 0) return NULL;
    PyObject *m = PyModule_Create(&moduledef);
    if (!m) return NULL;
    Py_INCREF(&SpillType);
    Py_INCREF(&ReaderType);
    Py_INCREF(&FileType);
    if (PyModule_AddObject(m, "SpillWriter", (PyObject *)&SpillType) || PyModule_AddObject(m, "Reader", (PyObject *)&ReaderType) || PyModule_AddObject(m, "File", (PyObject *)&FileType)) return NULL;
    return m;
}
