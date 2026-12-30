#include "pyport.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <zlib.h>
#include "../tools/logs/logs.h"
#include "../tools/archive/archive.h"
#include "../tools/fs/fs.h"
#include "../tools/version/version.h"
#include "../../workers/workport.h"
#include "../../utils/graphs/graph.h"
#include "../../logging/checks.h"                /* only in test builds: what the library made is given back through the same names */

/* one call of the library that can wait for a lock or the disk: other threads of Python go on meanwhile */
static _Thread_local PyThreadState *gil_;
static _Thread_local int gil_rc;
static _Thread_local void *gil_p;
#define NOGIL(call) (gil_ = PyEval_SaveThread(), gil_rc = (call), PyEval_RestoreThread(gil_), gil_rc)
#define NOGIL_P(call) (gil_ = PyEval_SaveThread(), gil_p = (call), PyEval_RestoreThread(gil_), gil_p)

/*
 * Python C-extension bridge (`_vcol`) for libvcol.
 * Exposes the full v5 reader/writer, container mutations, column-group append,
 * FEC5 Reed-Solomon repair, structured URL/Email/Phone lookups, DTR5 time-tree,
 * unstructured JSON/YAML queries & lossless sidecar, CSV/JSONL I/O, and Ed25519
 * detached signatures to Python.
 */

#if PY_VERSION_HEX < 0x030A0000
static inline PyObject *Py_NewRef(PyObject *o) { Py_INCREF(o); return o; }
#endif
static PyObject *VcolError = NULL;

static void set_vcol_err(const char *msg) {
    PyErr_SetString(VcolError ? VcolError : PyExc_RuntimeError, (msg && msg[0]) ? msg : "vcol error");
}

/* ---------------------------------------------------------------- W5Keep helpers */

static void *keep_ptr(W5Keep *k, void *p) {
    if (!p) return NULL;
    if (k->n == k->cap) {
        uint32_t ncap = k->cap ? k->cap * 2 : 16;
        void **np = (void **)realloc(k->p, ncap * sizeof *np);
        if (!np) { free(p); return NULL; }
        k->p = np;
        k->cap = ncap;
    }
    k->p[k->n++] = p;
    return p;
}

static void *keep_alloc(W5Keep *k, size_t n) {
    void *p = calloc(1, n ? n : 1);
    return keep_ptr(k, p);
}

static char *keep_dup_cstr(W5Keep *k, const char *s, Py_ssize_t len) {
    char *p = (char *)keep_alloc(k, (size_t)len + 1);
    if (p && len > 0) memcpy(p, s, (size_t)len);
    return p;
}

/* ---------------------------------------------------------------- W5Write kwargs */

typedef struct {
    W5Write w;
    char **hd_arr;
    uint32_t nhd;
    char *cluster_buf;
    W5Keep keep;             /* texts and scopes of a change */
    uint64_t made;           /* the version a change made */
    W5Scope scope;
} PyWriteOpts;

static void free_write_opts(PyWriteOpts *wo) {
    if (wo->hd_arr) {
        for (uint32_t i = 0; i < wo->nhd; i++) free(wo->hd_arr[i]);
        free(wo->hd_arr);
        wo->hd_arr = NULL;
    }
    free(wo->cluster_buf);
    wo->cluster_buf = NULL;
    w5b_keep_free(&wo->keep);
}
static PyObject *made_version(uint64_t v) { if (!v) Py_RETURN_NONE; return PyLong_FromUnsignedLongLong(v); }

static int py_parse_pred_op(PyObject *op_obj, uint8_t *out);
/* str(o) that lives as long as keep */
static const char *keep_text(W5Keep *k, PyObject *o, uint64_t *len) {
    PyObject *t = PyUnicode_Check(o) ? o : PyObject_Str(o);
    if (!t) return NULL;
    Py_ssize_t n = 0;
    const char *p = PyUnicode_AsUTF8AndSize(t, &n);
    char *r = p ? keep_dup_cstr(k, p, n) : NULL;
    if (p && !r) PyErr_NoMemory();
    if (t != o) Py_DECREF(t);
    if (len) *len = (uint64_t)n;
    return r;
}
/* [{"rows": [ids], "columns": [names], "where": [(column, op, value, value2)]}, ...]: cells = rows x columns of every part */
static int parse_scope(PyObject *o, W5Scope *sc, W5Keep *k) {
    PyObject *seq = PyDict_Check(o) ? PyTuple_Pack(1, o) : PySequence_Fast(o, "a scope is a list of parts");
    if (!seq) return -1;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    W5ScopePart *ps = (W5ScopePart *)keep_alloc(k, (size_t)(n + 1) * sizeof *ps);
    int rc = -1;
    if (!ps) { PyErr_NoMemory(); goto out; }
    memset(ps, 0, (size_t)(n + 1) * sizeof *ps);
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *d = PySequence_Fast_GET_ITEM(seq, i), *v;
        if (!PyDict_Check(d)) { PyErr_SetString(PyExc_TypeError, "a part of a scope is a dict with rows, columns, where"); goto out; }
        if ((v = PyDict_GetItemString(d, "rows")) && v != Py_None) {
            PyObject *q = PySequence_Fast(v, "scope rows must be a sequence of row ids");
            if (!q) goto out;
            Py_ssize_t m = PySequence_Fast_GET_SIZE(q);
            uint64_t *a = (uint64_t *)keep_alloc(k, (size_t)(m + 1) * 8);
            for (Py_ssize_t j = 0; a && j < m; j++) a[j] = PyLong_AsUnsignedLongLong(PySequence_Fast_GET_ITEM(q, j));
            Py_DECREF(q);
            if (!a) PyErr_NoMemory();
            if (PyErr_Occurred()) goto out;
            ps[i].rows = a; ps[i].nrows = (uint64_t)m;
        }
        if ((v = PyDict_GetItemString(d, "columns")) && v != Py_None) {
            PyObject *q = PySequence_Fast(v, "scope columns must be a sequence of names");
            if (!q) goto out;
            Py_ssize_t m = PySequence_Fast_GET_SIZE(q);
            const char **a = (const char **)keep_alloc(k, (size_t)(m + 1) * sizeof *a);
            for (Py_ssize_t j = 0; a && j < m && !PyErr_Occurred(); j++) a[j] = keep_text(k, PySequence_Fast_GET_ITEM(q, j), NULL);
            Py_DECREF(q);
            if (!a) PyErr_NoMemory();
            if (PyErr_Occurred()) goto out;
            ps[i].cols = a; ps[i].ncols = (uint32_t)m;
        }
        if ((v = PyDict_GetItemString(d, "where")) && v != Py_None) {
            PyObject *q = PySequence_Fast(v, "scope where must be a sequence of (column, op, value) tuples");
            if (!q) goto out;
            Py_ssize_t m = PySequence_Fast_GET_SIZE(q);
            W5ScopeTest *a = (W5ScopeTest *)keep_alloc(k, (size_t)(m + 1) * sizeof *a);
            if (!a) PyErr_NoMemory(); else memset(a, 0, (size_t)(m + 1) * sizeof *a);
            for (Py_ssize_t j = 0; a && j < m && !PyErr_Occurred(); j++) {
                PyObject *t = PySequence_Fast(PySequence_Fast_GET_ITEM(q, j), "each test must be (column, op[, value[, value2]])");
                if (!t) break;
                Py_ssize_t tl = PySequence_Fast_GET_SIZE(t);
                if (tl < 2) PyErr_SetString(PyExc_ValueError, "a test needs at least (column, op)");
                else if ((a[j].col = keep_text(k, PySequence_Fast_GET_ITEM(t, 0), NULL)) && !py_parse_pred_op(PySequence_Fast_GET_ITEM(t, 1), &a[j].op)) {
                    if (tl > 2 && PySequence_Fast_GET_ITEM(t, 2) != Py_None) a[j].val = (const uint8_t *)keep_text(k, PySequence_Fast_GET_ITEM(t, 2), &a[j].val_len);
                    if (tl > 3 && PySequence_Fast_GET_ITEM(t, 3) != Py_None) a[j].val2 = (const uint8_t *)keep_text(k, PySequence_Fast_GET_ITEM(t, 3), &a[j].val2_len);
                }
                Py_DECREF(t);
            }
            Py_DECREF(q);
            if (PyErr_Occurred()) goto out;
            ps[i].tests = a; ps[i].ntests = (uint32_t)m;
        }
    }
    sc->parts = ps; sc->nparts = (uint32_t)n;
    rc = 0;
out:
    Py_DECREF(seq);
    return rc;
}

static int parse_write_opts(PyObject *opts_dict, PyWriteOpts *wo) {
    memset(wo, 0, sizeof *wo);
    w5_write_defaults(&wo->w);
    if (!opts_dict || opts_dict == Py_None) return 0;
    if (!PyDict_Check(opts_dict)) {
        PyErr_SetString(PyExc_TypeError, "options must be a dict");
        return -1;
    }

    PyObject *v;
    if ((v = PyDict_GetItemString(opts_dict, "level"))) wo->w.level = (int)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "optimize"))) wo->w.optimize = (int)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "read_speed"))) wo->w.read_speed = PyFloat_AsDouble(v);
    if ((v = PyDict_GetItemString(opts_dict, "chunk_bytes"))) wo->w.chunk_bytes = PyLong_AsUnsignedLongLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "partition_rows"))) wo->w.partition_rows = PyLong_AsUnsignedLongLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "threads"))) wo->w.threads = (int)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "vocabulary"))) wo->w.vocabulary = (int)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "filters"))) wo->w.filters = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "sharing"))) wo->w.no_sharing = PyUnicode_Check(v) && !PyUnicode_CompareWithASCIIString(v, "always") ? -1 : !PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "collection"))) wo->w.collection = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "lepton"))) wo->w.lepton = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "qat"))) wo->w.qat = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "forget_order"))) wo->w.forget_order = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "budget"))) wo->w.budget = PyFloat_AsDouble(v);
    if ((v = PyDict_GetItemString(opts_dict, "fec_pct"))) {
        long fp = PyLong_AsLong(v);
        if (fp < 0 || fp > 50) {
            PyErr_SetString(PyExc_ValueError, "fec_pct must be 0..50");
            return -1;
        }
        wo->w.fec_pct = (uint8_t)fp;
    }
    if ((v = PyDict_GetItemString(opts_dict, "safe"))) wo->w.safe = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "hashes"))) wo->w.hashes = PyObject_IsTrue(v);
    wo->w.version_made = &wo->made;
    if ((v = PyDict_GetItemString(opts_dict, "versioned"))) wo->w.versioned = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "max_changes"))) wo->w.max_changes = (uint32_t)PyLong_AsUnsignedLong(v);
    if ((v = PyDict_GetItemString(opts_dict, "keep_days")) && v != Py_None) { wo->w.keep_days = (uint32_t)PyLong_AsUnsignedLong(v); if (PyErr_Occurred()) { free_write_opts(wo); return -1; } }
    if ((v = PyDict_GetItemString(opts_dict, "label")) && v != Py_None && !(wo->w.version_label = keep_text(&wo->keep, v, NULL))) { free_write_opts(wo); return -1; }
    if ((v = PyDict_GetItemString(opts_dict, "purge")) && v != Py_None) {
        const char *p = PyUnicode_Check(v) ? PyUnicode_AsUTF8(v) : "";
        if (p && !strcmp(p, "later")) wo->w.purge = W5_PURGE_LATER;
        else if (p && !strcmp(p, "now")) wo->w.purge = W5_PURGE_NOW;
        else if (!p || strcmp(p, "auto")) { PyErr_SetString(PyExc_ValueError, "purge is 'auto', 'now' or 'later'"); free_write_opts(wo); return -1; }
    }
    if ((v = PyDict_GetItemString(opts_dict, "scope")) && v != Py_None) {       /* the name of a saved scope, or its parts */
        if (PyUnicode_Check(v)) wo->w.scope_name = keep_text(&wo->keep, v, NULL);
        else if (!parse_scope(v, &wo->scope, &wo->keep)) wo->w.scope = &wo->scope;
        if (PyErr_Occurred()) { free_write_opts(wo); return -1; }
    }
    if ((v = PyDict_GetItemString(opts_dict, "max_shred_cols"))) {
        wo->w.max_shred_cols = (uint32_t)PyLong_AsUnsignedLong(v);
    }
    if ((v = PyDict_GetItemString(opts_dict, "cluster_by")) && v != Py_None) {
        Py_ssize_t len = 0;
        const char *s = PyUnicode_AsUTF8AndSize(v, &len);
        if (!s) return -1;
        wo->cluster_buf = (char *)malloc((size_t)len + 1);
        if (!wo->cluster_buf) { PyErr_NoMemory(); return -1; }
        memcpy(wo->cluster_buf, s, (size_t)len + 1);
        wo->w.cluster_by = (const uint8_t *)wo->cluster_buf;
        wo->w.cluster_len = (uint32_t)len;
    }
    if ((v = PyDict_GetItemString(opts_dict, "hash_dir")) && v != Py_None) {
        PyObject *seq = PySequence_Fast(v, "hash_dir must be a sequence of column names");
        if (!seq) { free_write_opts(wo); return -1; }
        Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
        if (n > 0) {
            wo->hd_arr = (char **)calloc((size_t)n, sizeof(char *));
            if (!wo->hd_arr) { Py_DECREF(seq); free_write_opts(wo); PyErr_NoMemory(); return -1; }
            for (Py_ssize_t i = 0; i < n; i++) {
                PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
                Py_ssize_t sl = 0;
                const char *ss = PyUnicode_AsUTF8AndSize(it, &sl);
                if (!ss) { Py_DECREF(seq); free_write_opts(wo); return -1; }
                wo->hd_arr[i] = (char *)malloc((size_t)sl + 1);
                if (!wo->hd_arr[i]) { Py_DECREF(seq); free_write_opts(wo); PyErr_NoMemory(); return -1; }
                memcpy(wo->hd_arr[i], ss, (size_t)sl + 1);
                wo->nhd++;
            }
            wo->w.hash_dir = (const char *const *)wo->hd_arr;
            wo->w.nhash_dir = wo->nhd;
        }
        Py_DECREF(seq);
    }
    if ((v = PyDict_GetItemString(opts_dict, "new_names"))) wo->w.new_names = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "permissions")) && v != Py_None) {      /* a name or letters (utils/perms/perms.h) */
        const char *p = PyUnicode_Check(v) ? PyUnicode_AsUTF8(v) : NULL;
        char e[256] = "a name or letters";
        if (!p || w5_change_more(&wo->w, wo->w.new_names, p, 0, e, sizeof e)) { if (!PyErr_Occurred()) PyErr_Format(PyExc_ValueError, "permissions: %s", e); free_write_opts(wo); return -1; }
    }
    if ((v = PyDict_GetItemString(opts_dict, "versions_inside")) && PyObject_IsTrue(v) == 0) wo->w.permissions = (wo->w.permissions ? wo->w.permissions : 256u + 255u) | 512u;
    if (PyErr_Occurred()) { free_write_opts(wo); return -1; }
    return 0;
}

/* ---------------------------------------------------------------- Python -> W5In conversion */

/* fractions.Fraction, without an import: whoever has one has imported it */
static int is_fraction(PyObject *o) { return !strcmp(Py_TYPE(o)->tp_name, "Fraction"); }
static int infer_list_kind(PyObject *seq, char *nk, int *nw) {
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    int has_bool = 0, has_int = 0, has_float = 0, has_str = 0, has_bytes = 0, has_complex = 0, has_fraction = 0;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        if (it == Py_None) continue;
        if (PyBool_Check(it)) has_bool = 1;
        else if (PyLong_Check(it)) has_int = 1;
        else if (PyFloat_Check(it)) has_float = 1;
        else if (PyUnicode_Check(it)) has_str = 1;
        else if (PyBytes_Check(it)) has_bytes = 1;
        else if (PyComplex_Check(it)) has_complex = 1;
        else if (is_fraction(it)) has_fraction = 1;
        else return -1;
    }
    if (has_bytes) return has_str || has_float || has_int || has_bool || has_complex || has_fraction ? -1 : W5I_BYTES;
    if (has_complex) return has_str || has_fraction ? -1 : W5I_COMPLEX;
    if (has_fraction) return has_str || has_float || has_bool ? -1 : W5I_FRACTION;
    if (has_str) return W5I_TEXT;
    if (has_float) { *nk = 'f'; *nw = 8; return W5I_NUMBERS; }
    if (has_int) { *nk = 'i'; *nw = 8; return W5I_NUMBERS; }
    if (has_bool) { *nk = 'b'; *nw = 1; return W5I_NUMBERS; }
    return W5I_TEXT;                                                 /* all null or empty: text */
}

static int fill_bytes_col(PyObject *seq, W5In *in, W5Keep *keep, int allow_bytes_obj) {
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint64_t *ends = (uint64_t *)keep_alloc(keep, (size_t)(n ? n : 1) * 8);
    uint8_t *valid = NULL;
    if (!ends) { PyErr_NoMemory(); return -1; }
    uint64_t cap = 64, used = 0;
    uint8_t *buf = (uint8_t *)malloc((size_t)cap);
    if (!buf) { PyErr_NoMemory(); return -1; }
    int any_null = 0;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        if (it == Py_None) {
            if (!any_null) {
                any_null = 1;
                valid = (uint8_t *)keep_alloc(keep, (size_t)(n ? n : 1));
                if (!valid) { free(buf); PyErr_NoMemory(); return -1; }
                memset(valid, 1, (size_t)i);
            }
            valid[i] = 0;
            ends[i] = used;
            continue;
        }
        if (any_null) valid[i] = 1;
        const char *p = NULL;
        Py_ssize_t pl = 0;
        if (allow_bytes_obj && PyBytes_Check(it)) {
            if (PyBytes_AsStringAndSize(it, (char **)&p, &pl) < 0) { free(buf); return -1; }
        } else {
            p = PyUnicode_AsUTF8AndSize(it, &pl);
            if (!p) { free(buf); return -1; }
        }
        if (used + (uint64_t)pl > cap) {
            uint64_t ncap = (used + (uint64_t)pl) * 2 + 64;
            uint8_t *nb = (uint8_t *)realloc(buf, (size_t)ncap);
            if (!nb) { free(buf); PyErr_NoMemory(); return -1; }
            buf = nb; cap = ncap;
        }
        if (pl > 0) memcpy(buf + used, p, (size_t)pl);
        used += (uint64_t)pl;
        ends[i] = used;
    }
    if (!keep_ptr(keep, buf)) { PyErr_NoMemory(); return -1; }
    in->bytes = buf;
    in->ends = ends;
    in->valid = valid;
    in->rows = (uint64_t)n;
    return 0;
}

/* a column from the memory of o (array.array, memoryview, a numpy array of one dimension) without a Python object per value. nk 0: the type a list of these numbers
 * would get. 1: done, 0: o is nothing of the kind, take it as a sequence, -1: error */
static int fill_buffer_col(PyObject *o, char nk, int nw, W5In *in, W5Keep *keep) {
    if (PyBytes_Check(o) || PyByteArray_Check(o) || !PyObject_CheckBuffer(o)) return 0;
    Py_buffer b;
    if (PyObject_GetBuffer(o, &b, PyBUF_C_CONTIGUOUS | PyBUF_FORMAT)) { PyErr_Clear(); return 0; }
    const char *f = b.format ? b.format : "B";
    if (*f == '@' || *f == '=' || *f == '<') f++;
    int w = (int)b.itemsize, rc = 0;
    char k = !f[0] || f[1] ? 0 : strchr("bhilqn", *f) ? 'i' : strchr("BHILQN", *f) ? 'u' : *f == 'f' || *f == 'd' ? 'f' : *f == '?' ? 'b' : 0;
    if (!k || b.ndim != 1 || w > 8) goto out;
    if (!nk) { nk = k == 'u' ? 'i' : k; nw = k == 'b' ? 1 : 8; }
    if (k != nk && !(nk == 'i' && k == 'u') && !(nk == 'u' && k == 'i') && nk != 'f') goto out;
    if (nk == 'f' && k == 'b') goto out;
    uint64_t n = (uint64_t)(b.len / w);
    uint8_t *d = (uint8_t *)keep_alloc(keep, (size_t)n * (size_t)nw + 8);
    rc = -1;
    if (!d) { PyErr_NoMemory(); goto out; }
    const uint8_t *p = (const uint8_t *)b.buf;
    if (k == nk && w == nw) memcpy(d, p, (size_t)b.len);
    else for (uint64_t r = 0; r < n; r++) {
        int64_t x = 0; double v = 0;
        if (k == 'f') { if (w == 4) { float t; memcpy(&t, p + 4 * r, 4); v = t; } else memcpy(&v, p + 8 * r, 8); }
        else {
            uint64_t u = 0;
            memcpy(&u, p + (uint64_t)w * r, (size_t)w);
            x = k == 'i' && w < 8 ? (int64_t)(u << (64 - 8 * w)) >> (64 - 8 * w) : (int64_t)u;
            v = k == 'u' ? (double)u : (double)x;
        }
        if (nk == 'f') { if (nw == 4) { float t = (float)v; memcpy(d + 4 * r, &t, 4); } else memcpy(d + 8 * r, &v, 8); continue; }
        int big = (k == 'u' && w == 8 && x < 0) || (nk == 'u' && x < 0) || (nw < 8 && (nk == 'u' ? (uint64_t)x >> (8 * nw) != 0 : x != (int64_t)((uint64_t)x << (64 - 8 * nw)) >> (64 - 8 * nw)));
        if (big) { PyErr_Format(PyExc_OverflowError, "value %llu does not fit the type of the column", (unsigned long long)r); goto out; }
        memcpy(d + (uint64_t)nw * r, &x, (size_t)nw);
    }
    in->kind = W5I_NUMBERS; in->nk = nk; in->nw = nw; in->values = d; in->valid = NULL; in->rows = n;
    rc = 1;
out:
    PyBuffer_Release(&b);
    return rc;
}
static int fill_num_col(PyObject *seq, char nk, int nw, W5In *in, W5Keep *keep) {
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint8_t *data = (uint8_t *)keep_alloc(keep, (size_t)(n ? n : 1) * (size_t)nw);
    uint8_t *valid = NULL;
    if (!data) { PyErr_NoMemory(); return -1; }
    int any_null = 0;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        if (it == Py_None) {
            if (!any_null) {
                any_null = 1;
                valid = (uint8_t *)keep_alloc(keep, (size_t)(n ? n : 1));
                if (!valid) { PyErr_NoMemory(); return -1; }
                memset(valid, 1, (size_t)i);
            }
            valid[i] = 0;
            continue;
        }
        if (any_null) valid[i] = 1;
        if (nk == 'b') {
            data[i] = (uint8_t)(PyObject_IsTrue(it) ? 1 : 0);
        } else if (nk == 'f') {
            double dv = PyFloat_AsDouble(it);
            if (PyErr_Occurred()) return -1;
            if (nw == 4) { float fv = (float)dv; memcpy(data + (size_t)i * 4, &fv, 4); }
            else memcpy(data + (size_t)i * 8, &dv, 8);
        } else if (nk == 'i') {
            long long lv = PyLong_AsLongLong(it);
            if (PyErr_Occurred()) return -1;
            if (nw == 1) { int8_t x = (int8_t)lv; memcpy(data + i, &x, 1); }
            else if (nw == 2) { int16_t x = (int16_t)lv; memcpy(data + (size_t)i * 2, &x, 2); }
            else if (nw == 4) { int32_t x = (int32_t)lv; memcpy(data + (size_t)i * 4, &x, 4); }
            else { int64_t x = (int64_t)lv; memcpy(data + (size_t)i * 8, &x, 8); }
        } else {
            unsigned long long uv = PyLong_AsUnsignedLongLong(it);
            if (PyErr_Occurred()) return -1;
            if (nw == 1) { uint8_t x = (uint8_t)uv; memcpy(data + i, &x, 1); }
            else if (nw == 2) { uint16_t x = (uint16_t)uv; memcpy(data + (size_t)i * 2, &x, 2); }
            else if (nw == 4) { uint32_t x = (uint32_t)uv; memcpy(data + (size_t)i * 4, &x, 4); }
            else { uint64_t x = (uint64_t)uv; memcpy(data + (size_t)i * 8, &x, 8); }
        }
    }
    in->kind = W5I_NUMBERS;
    in->nk = nk;
    in->nw = nw;
    in->values = data;
    in->valid = valid;
    in->rows = (uint64_t)n;
    return 0;
}

/* rows of arrays: None, a (shape, bytes) pair as read_column gives it, anything with a buffer (a numpy array), or a list of numbers */
static int fill_arrays(PyObject *seq, PyObject *spec, int code, W5Arr *a, W5In *in, W5Keep *keep) {
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    PyObject *o;
    char ek = 0; int ew = 0;
    if ((o = PyDict_GetItemString(spec, "element")) && o != Py_None) {
        const char *t = PyUnicode_Check(o) ? PyUnicode_AsUTF8(o) : NULL;
        int bits = t && t[0] ? atoi(t + 1) : 0;
        if (!t || (t[0] != 'i' && t[0] != 'u' && t[0] != 'f') || (bits != 8 && bits != 16 && bits != 32 && bits != 64)) { PyErr_SetString(PyExc_ValueError, "element is i8 .. i64, u8 .. u64, f16, f32 or f64"); return -1; }
        ek = t[0]; ew = bits / 8;
    }
    uint32_t *shapes = NULL, nd = 0;
    uint8_t *valid = (uint8_t *)keep_alloc(keep, (size_t)n + 1), *data = NULL;
    size_t used = 0, cap = 0;
    int nulls = 0, rc = -1;
    if (!valid) { PyErr_NoMemory(); return -1; }
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i), *hold = NULL;
        Py_buffer b; int have = 0;
        uint32_t sh[8] = {0}, d = 0;
        const uint8_t *p = NULL; size_t len = 0;
        valid[i] = it != Py_None;
        if (it == Py_None) { nulls = 1; continue; }
        if (PyTuple_Check(it) && PyTuple_GET_SIZE(it) == 2 && PyTuple_Check(PyTuple_GET_ITEM(it, 0)) && PyBytes_Check(PyTuple_GET_ITEM(it, 1))) {
            PyObject *s = PyTuple_GET_ITEM(it, 0);
            d = (uint32_t)PyTuple_GET_SIZE(s);
            if (d > 8 || !ew) { PyErr_SetString(PyExc_ValueError, "(shape, bytes) rows need 'element' and at most 8 dimensions"); goto out; }
            for (uint32_t k = 0; k < d; k++) sh[k] = (uint32_t)PyLong_AsUnsignedLong(PyTuple_GET_ITEM(s, k));
            p = (const uint8_t *)PyBytes_AS_STRING(PyTuple_GET_ITEM(it, 1)); len = (size_t)PyBytes_GET_SIZE(PyTuple_GET_ITEM(it, 1));
        } else if (PyObject_CheckBuffer(it) && !PyBytes_Check(it)) {
            if (PyObject_GetBuffer(it, &b, PyBUF_C_CONTIGUOUS | PyBUF_FORMAT)) goto out;
            have = 1;
            const char *f = b.format ? b.format : "B";
            if (*f == '<' || *f == '=' || *f == '@') f++;
            char k = strchr("bhilqn", *f) ? 'i' : strchr("BHILQN?", *f) ? 'u' : strchr("efd", *f) ? 'f' : 0;
            if (!*f || !k || f[1] || b.ndim > 8 || (ew && (ek != k || ew != (int)b.itemsize))) { PyBuffer_Release(&b); PyErr_SetString(PyExc_ValueError, "array rows must be numbers of one type, at most 8 dimensions"); goto out; }
            ek = k; ew = (int)b.itemsize; d = (uint32_t)b.ndim;
            for (uint32_t q = 0; q < d; q++) sh[q] = (uint32_t)b.shape[q];
            p = (const uint8_t *)b.buf; len = (size_t)b.len;
        } else {                                                     /* a list of numbers: one dimension */
            PyObject *q = PySequence_Fast(it, "an array row is None, (shape, bytes), a buffer or a list of numbers");
            if (!q) goto out;
            Py_ssize_t m = PySequence_Fast_GET_SIZE(q);
            if (!ew) { ek = 'f'; ew = 4; }
            W5Keep tk = {0}; W5In t = {0};
            int bad = ew == 2 && ek == 'f' ? (PyErr_SetString(PyExc_ValueError, "lists cannot give f16 elements"), -1) : fill_num_col(q, ek, ew, &t, &tk);
            Py_DECREF(q);
            if (!bad && t.valid) { PyErr_SetString(PyExc_ValueError, "an array cannot hold None"); bad = -1; }
            if (!bad) { hold = PyBytes_FromStringAndSize((const char *)t.values, m * ew); bad = !hold; }
            w5b_keep_free(&tk);
            if (bad) goto out;
            d = 1; sh[0] = (uint32_t)m; p = (const uint8_t *)PyBytes_AS_STRING(hold); len = (size_t)PyBytes_GET_SIZE(hold);
        }
        uint64_t want = (uint64_t)ew;
        for (uint32_t k = 0; k < d; k++) want *= sh[k];
        int bad = PyErr_Occurred() != NULL;
        if (!bad && (want != len || (shapes && d != nd))) { PyErr_SetString(PyExc_ValueError, want != len ? "an array's bytes do not fit its shape" : "arrays of one column must have the same number of dimensions"); bad = 1; }
        if (!bad && !shapes) { nd = d; shapes = (uint32_t *)keep_alloc(keep, ((size_t)n * nd + 1) * 4); if (shapes) memset(shapes, 0, ((size_t)n * nd + 1) * 4); else { PyErr_NoMemory(); bad = 1; } }
        if (!bad && used + len > cap) { size_t c2 = (used + len) * 2 + 64; uint8_t *g = (uint8_t *)realloc(data, c2); if (g) { data = g; cap = c2; } else { PyErr_NoMemory(); bad = 1; } }
        if (!bad) { if (len) memcpy(data + used, p, len); used += len; memcpy(shapes + (size_t)i * nd, sh, nd * 4); }
        if (have) PyBuffer_Release(&b);
        Py_XDECREF(hold);
        if (bad) goto out;
    }
    if (!shapes) { PyErr_SetString(PyExc_ValueError, "a column of arrays needs at least one array"); goto out; }
    uint8_t *kd = (uint8_t *)keep_alloc(keep, used + 1);
    if (!kd) { PyErr_NoMemory(); goto out; }
    if (used) memcpy(kd, data, used);
    int one = !nulls;
    for (Py_ssize_t i = 1; i < n && one; i++) one = !memcmp(shapes, shapes + (size_t)i * nd, nd * 4);
    memset(a, 0, sizeof *a);
    a->code = code; a->ek = ek; a->ew = ew; a->data = kd; a->ndim = nd;
    if (one) a->shape = shapes; else a->shapes = shapes;
    if ((o = PyDict_GetItemString(spec, "max_rmse")) && o != Py_None) { a->lossy = 1; a->max_rmse = PyFloat_AsDouble(o); }
    if ((o = PyDict_GetItemString(spec, "similarity")) && o != Py_None) { a->lossy = 1; a->has_similarity = 1; a->similarity = PyFloat_AsDouble(o); }
    in->rows = (uint64_t)n; in->valid = nulls ? valid : NULL;
    rc = PyErr_Occurred() ? -1 : 0;
out:
    free(data);
    return rc;
}
static int array_code(const char *k) {
    static const char *const names[] = {"image", "video", "audio", "vector", "matrix", "tensor"};
    for (int c = 0; c < 6; c++) if (!strcmp(k, names[c])) return 0xE1 + c;
    return 0;
}
static int clip_info(PyObject *spec, W5In *in) {
    PyObject *o;
    if ((o = PyDict_GetItemString(spec, "fps")) && o != Py_None) { in->has_fps = 1; in->fps = PyFloat_AsDouble(o); }
    if ((o = PyDict_GetItemString(spec, "sample_rate")) && o != Py_None) { in->has_rate = 1; in->sample_rate = PyFloat_AsDouble(o); }
    return PyErr_Occurred() ? -1 : 0;
}
/* {"kind": "clips", "video": {"values": ..}, "audio": {"values": ..}, "fps": .., "sample_rate": ..} */
static int fill_clips(PyObject *spec, W5In *in, W5Keep *keep) {
    static const char *const part[] = {"video", "audio"};
    W5In t[2]; memset(t, 0, sizeof t);
    for (int k = 0; k < 2; k++) {
        PyObject *d = PyDict_GetItemString(spec, part[k]), *v = d && PyDict_Check(d) ? PyDict_GetItemString(d, "values") : NULL;
        if (!v) { PyErr_SetString(PyExc_ValueError, "clips need 'video' and 'audio', each a dict with 'values'"); return -1; }
        PyObject *seq = PySequence_Fast(v, "'values' must be a sequence");
        if (!seq) return -1;
        int rc = fill_arrays(seq, d, k ? 0xE3 : 0xE2, k ? &in->audio : &in->arr, &t[k], keep);
        Py_DECREF(seq);
        if (rc) return -1;
    }
    if (t[0].rows != t[1].rows || !t[0].valid != !t[1].valid || (t[0].valid && memcmp(t[0].valid, t[1].valid, t[0].rows))) { PyErr_SetString(PyExc_ValueError, "video and audio of clips must have the same rows"); return -1; }
    in->kind = W5I_CLIPS; in->rows = t[0].rows; in->valid = t[0].valid;
    return clip_info(spec, in);
}

static int parse_one_col(PyObject *name_obj, PyObject *val_obj, W5In *in, W5Keep *keep);
/* trees, graphs and state machines (SPEC 19.16 to 19.18): JSON texts, or dicts and lists of that shape; trees and graphs also as arrays for all rows together, see fill_nested_arrays */
/* "index" of a tree, "node_index" and "edge_index" of a graph: True, False, "all" or "auto" */
static int nested_index(PyObject *spec, const char *key, int *to) {
    PyObject *o = PyDict_GetItemString(spec, key);
    if (!o || o == Py_None) return 0;
    if (PyBool_Check(o)) { *to = o == Py_True ? W5IDS_ROW : W5IDS_NEVER; return 0; }
    if (PyUnicode_Check(o) && !PyUnicode_CompareWithASCIIString(o, "all")) { *to = W5IDS_ALL; return 0; }
    if (PyUnicode_Check(o) && !PyUnicode_CompareWithASCIIString(o, "auto")) { *to = W5IDS_AUTO; return 0; }
    PyErr_Format(PyExc_ValueError, "'%s' is True, False, 'all' or 'auto', not %R", key, o);
    return -1;
}
static int nested_indexes(PyObject *spec, const W5In *in) {            /* the inputs are ours: made just before */
    if (in->kind == W5I_TREE) return nested_index(spec, "index", &((W5TreeIn *)(uintptr_t)in->tree)->find);
    if (in->kind != W5I_GRAPH) return 0;
    W5GraphIn *g = (W5GraphIn *)(uintptr_t)in->graph;
    return nested_index(spec, "node_index", &g->node_find) || nested_index(spec, "edge_index", &g->edge_find) ? -1 : 0;
}
static int nested_code(const char *k) { return !strcmp(k, "tree") ? W5I_TREE : !strcmp(k, "graph") ? W5I_GRAPH : !strcmp(k, "machine") ? W5I_MACHINE : !strcmp(k, "code") ? W5I_CODE : -1; }
static int fill_nested(PyObject *spec, PyObject *values, int code, W5In *in, W5Keep *keep) {
    PyObject *json = NULL, *dumps = NULL, *kw = NULL, *none = NULL, *texts = NULL, *ty = PyDict_GetItemString(spec, "types"), *tyt = NULL;
    PyObject *seq = PySequence_Fast(values, "column 'values' must be a sequence");
    int rc = -1;
    if (!seq) return -1;
    if (!(json = PyImport_ImportModule("json")) || !(dumps = PyObject_GetAttrString(json, "dumps")) || !(kw = Py_BuildValue("{s:O}", "allow_nan", Py_False)) || !(none = PyTuple_New(0))) goto out;
    const Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    if (!(texts = PyList_New(n))) goto out;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i), *t;
        if (it == Py_None || PyUnicode_Check(it)) t = Py_NewRef(it);
        else { PyObject *a = PyTuple_Pack(1, it); t = a ? PyObject_Call(dumps, a, kw) : NULL; Py_XDECREF(a); }
        if (!t) goto out;
        PyList_SET_ITEM(texts, i, t);
    }
    if (ty && ty != Py_None) { if (PyUnicode_Check(ty)) tyt = Py_NewRef(ty); else tyt = PyObject_CallFunctionObjArgs(dumps, ty, NULL); if (!tyt) goto out; }
    W5In t; memset(&t, 0, sizeof t);
    t.name = in->name; t.name_len = in->name_len;
    if (fill_bytes_col(texts, &t, keep, 0)) goto out;
    Py_ssize_t tl = 0;
    const char *tp = tyt ? PyUnicode_AsUTF8AndSize(tyt, &tl) : NULL;
    if (tyt && !tp) goto out;
    char err[600] = "";
    if (w5_nested_json(&t, code, tp, (size_t)tl, in, keep, err, sizeof err)) { PyErr_SetString(PyExc_ValueError, err); goto out; }
    rc = nested_indexes(spec, in);
out:
    Py_DECREF(seq); Py_XDECREF(json); Py_XDECREF(dumps); Py_XDECREF(kw); Py_XDECREF(none); Py_XDECREF(texts); Py_XDECREF(tyt);
    return rc;
}
/* spec[key], whole numbers or booleans without nulls: want of them, or any number of them -> *got (want UINT64_MAX). A missing one stays NULL */
static int nested_array(PyObject *spec, const char *key, char nk, int nw, uint64_t want, uint64_t *got, const void *to, W5Keep *keep) {
    PyObject *o = PyDict_GetItemString(spec, key);
    W5In c; memset(&c, 0, sizeof c);
    if (!o || o == Py_None) return 0;
    const int fast = fill_buffer_col(o, nk, nw, &c, keep);
    if (fast < 0) return -1;
    if (!fast) { PyObject *seq = PySequence_Fast(o, "this is an array"); if (!seq) return -1; const int bad = fill_num_col(seq, nk, nw, &c, keep); Py_DECREF(seq); if (bad) return -1; }
    if (c.valid) { PyErr_Format(PyExc_ValueError, "'%s' has no nulls", key); return -1; }
    if (want != UINT64_MAX && c.rows != want) { PyErr_Format(PyExc_ValueError, "'%s' has %llu values, %llu are needed", key, (unsigned long long)c.rows, (unsigned long long)want); return -1; }
    if (got) *got = c.rows;
    memcpy((void *)(uintptr_t)to, &c.values, sizeof c.values);
    return 0;
}
static int nested_col(PyObject *spec, const char *key, uint64_t want, const W5In **to, W5Keep *keep) {
    PyObject *o = PyDict_GetItemString(spec, key), *name;
    *to = NULL;
    if (!o || o == Py_None) return 0;
    W5In *c = (W5In *)keep_alloc(keep, sizeof *c);
    if (!c) { PyErr_NoMemory(); return -1; }
    if (!(name = PyUnicode_FromString(key))) return -1;
    const int bad = parse_one_col(name, o, c, keep);
    Py_DECREF(name);
    if (bad) return -1;
    if (c->rows != want) { PyErr_Format(PyExc_ValueError, "'%s' has %llu rows, %llu are needed", key, (unsigned long long)c->rows, (unsigned long long)want); return -1; }
    *to = c;
    return 0;
}
static int nested_fields(PyObject *spec, const char *key, uint64_t want, const W5In **to, uint32_t *n, W5Keep *keep) {
    PyObject *o = PyDict_GetItemString(spec, key), *k, *v;
    *to = NULL; *n = 0;
    if (!o || o == Py_None) return 0;
    if (!PyDict_Check(o)) { PyErr_Format(PyExc_TypeError, "'%s' is a dict: field -> column", key); return -1; }
    W5In *c = (W5In *)keep_alloc(keep, ((size_t)PyDict_Size(o) + 1) * sizeof *c);
    if (!c) { PyErr_NoMemory(); return -1; }
    Py_ssize_t pos = 0;
    while (PyDict_Next(o, &pos, &k, &v)) {
        if (parse_one_col(k, v, &c[*n], keep)) return -1;
        if (want == UINT64_MAX) want = c[*n].rows;                    /* the first one says it */
        if (c[*n].rows != want) { PyErr_Format(PyExc_ValueError, "field %R has %llu rows, %llu are needed", k, (unsigned long long)c[*n].rows, (unsigned long long)want); return -1; }
        ++*n;
    }
    *to = c;
    return 0;
}
static int nested_word(PyObject *spec, const char *key, const char *const *words, int n, int *to) {
    PyObject *o = PyDict_GetItemString(spec, key);
    if (!o || o == Py_None) return 0;
    for (int k = 0; k < n; k++) if (PyUnicode_Check(o) && !PyUnicode_CompareWithASCIIString(o, words[k])) { *to = k; return 0; }
    PyErr_Format(PyExc_ValueError, "'%s' cannot be %R", key, o);
    return -1;
}
static int nested_flag(PyObject *spec, const char *key) { PyObject *o = PyDict_GetItemString(spec, key); return o ? PyObject_IsTrue(o) : 0; }
/* {"kind": "tree", "ends": [..], "parent" | "depth" | "left" and "right": [..], "slot", "node_kind", "node_key", "nodes": {field: column}, "many", "bfs"}
 * {"kind": "graph", "node_ends", "edge_ends", "source" and "target" | "start" and "other" (with "incoming": the edges by target), "directed": bool or one per edge, "form": "list", "out", "in", "both",
 *  or "member_ends" (one per edge), "member" and "side" (0 neither, 1 source, 2 target), "members": {field: column} in place of source and target: edges with any number of nodes;
 *  "node_kind", "node_key", "nodes": {..}, "edge_kind", "edge_key", "edges": {..}}: the numbers of all rows one after the other; ends says where each row ends. "valid": one per row */
static int fill_nested_arrays(PyObject *spec, int code, W5In *in, W5Keep *keep) {
    static const char *const forms[] = {"auto", "list", "out", "in", "both"};
    uint64_t rows = 0;
    if (code == W5I_CODE) { PyErr_SetString(PyExc_ValueError, "code is given as 'values': dicts or JSON texts, see vcol.code_of"); return -1; }
    if (code == W5I_MACHINE) { PyErr_SetString(PyExc_ValueError, "state machines are given as 'values': dicts or JSON texts"); return -1; }
    if (code == W5I_TREE) {
        W5TreeIn *t = (W5TreeIn *)keep_alloc(keep, sizeof *t);
        if (!t) { PyErr_NoMemory(); return -1; }
        memset(t, 0, sizeof *t);
        if (nested_array(spec, "ends", 'u', 8, UINT64_MAX, &rows, &in->ends, keep)) return -1;
        if (!in->ends) { PyErr_SetString(PyExc_ValueError, "trees need 'values', or 'ends' and 'parent'"); return -1; }
        const uint64_t n = rows ? in->ends[rows - 1] : 0;
        if (nested_array(spec, "parent", 'i', 8, n, NULL, &t->parent, keep) || nested_array(spec, "depth", 'u', 4, n, NULL, &t->depth, keep) || nested_array(spec, "left", 'i', 8, n, NULL, &t->left, keep)
            || nested_array(spec, "right", 'i', 8, n, NULL, &t->right, keep) || nested_array(spec, "slot", 'u', 8, n, NULL, &t->slot, keep)
            || nested_col(spec, "node_kind", n, &t->kind, keep) || nested_col(spec, "node_key", n, &t->key, keep) || nested_fields(spec, "nodes", n, &t->fields, &t->nfields, keep)) return -1;
        if (!t->parent && !t->depth && !(t->left && t->right)) { PyErr_SetString(PyExc_ValueError, "trees need 'parent', 'depth', or 'left' and 'right'"); return -1; }
        t->given = t->parent ? W5TREE_PARENT : t->depth ? W5TREE_DEPTH : W5TREE_CHILDREN;
        t->many = nested_flag(spec, "many"); t->bfs = nested_flag(spec, "bfs");
        if (t->many < 0 || t->bfs < 0) return -1;
        in->tree = t;
    } else {
        W5GraphIn *g = (W5GraphIn *)keep_alloc(keep, sizeof *g);
        if (!g) { PyErr_NoMemory(); return -1; }
        memset(g, 0, sizeof *g);
        if (nested_array(spec, "node_ends", 'u', 8, UINT64_MAX, &rows, &g->node_ends, keep) || (g->node_ends && nested_array(spec, "edge_ends", 'u', 8, rows, NULL, &g->edge_ends, keep))) return -1;
        if (!g->node_ends || !g->edge_ends) { PyErr_SetString(PyExc_ValueError, "graphs need 'values', or 'node_ends', 'edge_ends', 'source' and 'target'"); return -1; }
        const uint64_t n = rows ? g->node_ends[rows - 1] : 0, m = rows ? g->edge_ends[rows - 1] : 0;
        const int in_ = nested_flag(spec, "incoming");
        if (in_ < 0 || nested_array(spec, "source", 'i', 8, m, NULL, &g->source, keep) || nested_array(spec, "target", 'i', 8, m, NULL, &g->target, keep) || nested_array(spec, "start", 'i', 8, n + rows, NULL, &g->start, keep)
            || nested_array(spec, "other", 'i', 8, m, NULL, &g->other, keep) || nested_word(spec, "form", forms, 5, &g->form)
            || nested_col(spec, "node_kind", n, &g->node_kind, keep) || nested_col(spec, "node_key", n, &g->node_key, keep) || nested_fields(spec, "nodes", n, &g->node_fields, &g->n_node_fields, keep)
            || nested_col(spec, "edge_kind", m, &g->edge_kind, keep) || nested_col(spec, "edge_key", m, &g->edge_key, keep) || nested_fields(spec, "edges", m, &g->edge_fields, &g->n_edge_fields, keep)) return -1;
        uint64_t many = 0;
        if (nested_array(spec, "member_ends", 'u', 8, m, NULL, &g->member_ends, keep)) return -1;
        if (g->member_ends) {
            many = m ? g->member_ends[m - 1] : 0;
            if (nested_array(spec, "member", 'i', 8, many, NULL, &g->member, keep) || nested_array(spec, "side", 'u', 1, many, NULL, &g->side, keep) || nested_fields(spec, "members", many, &g->member_fields, &g->n_member_fields, keep)) return -1;
            if (!g->member) { PyErr_SetString(PyExc_ValueError, "edges with 'member_ends' need 'member'"); return -1; }
        }
        if (!g->member_ends && !(g->source && g->target) && !(g->start && g->other)) { PyErr_SetString(PyExc_ValueError, "graphs need 'source' and 'target', 'start' and 'other', or 'member_ends' and 'member'"); return -1; }
        g->given = g->member_ends ? W5G_MEMBERS : g->source && g->target ? W5G_PAIRS : in_ ? W5G_CSC : W5G_CSR;
        PyObject *d = PyDict_GetItemString(spec, "directed");
        if (d && PyBool_Check(d)) g->directed = d == Py_True ? W5G_DIRECTED : W5G_UNDIRECTED;
        else if (d && d != Py_None) { if (nested_array(spec, "directed", 'b', 1, m, NULL, &g->mixed, keep)) return -1; g->directed = W5G_MIXED; }
        in->graph = g;
    }
    if (nested_array(spec, "valid", 'b', 1, rows, NULL, &in->valid, keep)) return -1;
    in->kind = code; in->rows = rows;
    return nested_indexes(spec, in);
}
/* spec["valid"]: a buffer of one byte (or ?) for each row */
static int col_valid(PyObject *spec, W5In *in, W5Keep *keep) {
    PyObject *o = PyDict_GetItemString(spec, "valid");
    Py_buffer b;
    if (!o || o == Py_None) return 0;
    if (PyObject_GetBuffer(o, &b, PyBUF_C_CONTIGUOUS)) return -1;
    uint8_t *v = (uint64_t)b.len == in->rows && b.itemsize == 1 ? (uint8_t *)keep_alloc(keep, (size_t)b.len + 1) : NULL;
    if (v) for (Py_ssize_t r = 0; r < b.len; r++) v[r] = ((const uint8_t *)b.buf)[r] != 0;
    else PyErr_SetString(PyExc_ValueError, "'valid' has one byte for each row");
    PyBuffer_Release(&b);
    in->valid = v;
    return v ? 0 : -1;
}
/* arrays of all rows in one piece: {"kind": .., "element": "f32", "shape": the shape of each row, or "shapes": u32, those of all rows one after the other, "values": a buffer, "valid"}.
 * With "shape" a null row has its place in the values, with "shapes" it has none */
static int fill_array_block(PyObject *spec, PyObject *values, int code, W5In *in, W5Keep *keep) {
    PyObject *e = PyDict_GetItemString(spec, "element"), *sh = PyDict_GetItemString(spec, "shape"), *many = PyDict_GetItemString(spec, "shapes"), *nd = PyDict_GetItemString(spec, "ndim");
    const char *t = e && PyUnicode_Check(e) ? PyUnicode_AsUTF8(e) : NULL;
    const int bits = t && t[0] ? atoi(t + 1) : 0;
    if (!t || !strchr("iuf", t[0]) || (bits != 8 && bits != 16 && bits != 32 && bits != 64) || (t[0] == 'f' && bits == 8)) { PyErr_SetString(PyExc_ValueError, "element is i8 .. i64, u8 .. u64, f16, f32 or f64"); return -1; }
    W5Arr *a = &in->arr;
    uint32_t *s = NULL; Py_buffer b; uint64_t w = (uint64_t)bits / 8, need = 0; int rc = -1;
    if (sh && sh != Py_None) {
        PyObject *q = PySequence_Fast(sh, "'shape' is a list of numbers");
        if (!q) return -1;
        const Py_ssize_t n = PySequence_Fast_GET_SIZE(q);
        if (n >= 1 && n <= 8 && (s = (uint32_t *)keep_alloc(keep, 32))) for (Py_ssize_t k = 0; k < n; k++) {
            const unsigned long long x = PyLong_AsUnsignedLongLong(PySequence_Fast_GET_ITEM(q, k));
            if (PyErr_Occurred() || !x || x > UINT32_MAX || w > (1ull << 40) / x) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "a bad shape"); Py_DECREF(q); return -1; }
            s[k] = (uint32_t)x; w *= x;
        }
        Py_DECREF(q);
        if (!s) { PyErr_SetString(PyExc_ValueError, "'shape' has 1 to 8 numbers"); return -1; }
        a->ndim = (uint32_t)n; a->shape = s;
    } else {
        const long n = nd ? PyLong_AsLong(nd) : 1;
        if (PyErr_Occurred() || n < 1 || n > 8 || !many || PyObject_GetBuffer(many, &b, PyBUF_C_CONTIGUOUS)) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "arrays need 'shape', or 'shapes' and 'ndim' from 1 to 8"); return -1; }
        if (b.itemsize != 4 || b.len % (4 * n) || !(s = (uint32_t *)keep_alloc(keep, (size_t)b.len + 4))) { PyBuffer_Release(&b); PyErr_SetString(PyExc_ValueError, "'shapes' are u32, 'ndim' for each row"); return -1; }
        memcpy(s, b.buf, (size_t)b.len);
        in->rows = (uint64_t)b.len / 4 / (uint64_t)n;
        PyBuffer_Release(&b);
        a->ndim = (uint32_t)n; a->shapes = s;
    }
    if (PyObject_GetBuffer(values, &b, PyBUF_C_CONTIGUOUS)) return -1;
    if (a->shape) { in->rows = (uint64_t)b.len / w; need = in->rows * w; }
    if (col_valid(spec, in, keep)) goto out;
    for (uint64_t r = 0; a->shapes && r < in->rows; r++) {
        uint64_t x = (uint64_t)bits / 8;
        if (in->valid && !in->valid[r]) continue;
        for (uint32_t k = 0; k < a->ndim; k++) { const uint32_t y = s[r * a->ndim + k]; if (y && x > (1ull << 40) / y) { PyErr_SetString(PyExc_ValueError, "a bad shape"); goto out; } x *= y; }
        need += x;
        if (need > (uint64_t)b.len) break;
    }
    if (need != (uint64_t)b.len) { PyErr_SetString(PyExc_ValueError, "the bytes of the arrays do not fit their shape"); goto out; }
    uint8_t *d = (uint8_t *)keep_alloc(keep, (size_t)b.len + 1);
    if (!d) { PyErr_NoMemory(); goto out; }
    memcpy(d, b.buf, (size_t)b.len);
    a->code = code; a->ek = t[0]; a->ew = bits / 8; a->data = d;
    in->kind = W5I_ARRAY;
    rc = 0;
out:
    PyBuffer_Release(&b);
    return rc;
}

/* ---- structs, enums, bytes, complex numbers, fractions (SPEC 19.24) */
static int form_kind(const char *k) { return !strcmp(k, "struct") ? W5I_STRUCT : !strcmp(k, "complex") ? W5I_COMPLEX : !strcmp(k, "fraction") ? W5I_FRACTION : !strcmp(k, "bytes") ? W5I_BYTES : !strcmp(k, "enum") ? W5I_ENUM : -1; }
/* what json.dumps does not know */
static PyObject *form_plain(PyObject *Py_UNUSED(self), PyObject *it) {
    if (PyComplex_Check(it)) { const Py_complex z = PyComplex_AsCComplex(it); return Py_BuildValue("{s:d,s:d}", "re", z.real, "im", z.imag); }
    if (is_fraction(it)) return PyObject_Str(it);
    if (PyBytes_Check(it) || PyByteArray_Check(it)) {
        PyObject *m = PyImport_ImportModule("binascii"), *b = m ? PyObject_CallMethod(m, "b2a_base64", "O", it) : NULL, *t = b ? PyObject_CallMethod(b, "decode", "s", "ascii") : NULL;
        PyObject *r = t ? PyObject_CallMethod(t, "strip", NULL) : NULL;
        Py_XDECREF(m); Py_XDECREF(b); Py_XDECREF(t);
        return r;
    }
    if (PyObject_HasAttrString((PyObject *)Py_TYPE(it), "__members__")) return PyObject_GetAttrString(it, "name");      /* a member of an enum.Enum */
    if (PyObject_HasAttrString(it, "tolist")) return PyObject_CallMethod(it, "tolist", NULL);      /* numbers and arrays of numpy */
    if (PyObject_HasAttrString(it, "isoformat")) return PyObject_CallMethod(it, "isoformat", NULL);
    return PyErr_Format(PyExc_TypeError, "a value of the type %s cannot stand in a struct", Py_TYPE(it)->tp_name);
}
static PyMethodDef form_plain_def = {"plain", form_plain, METH_O, NULL};
/* json.dumps(o) */
static PyObject *form_text(PyObject *o) {
    PyObject *json = PyImport_ImportModule("json"), *dumps = json ? PyObject_GetAttrString(json, "dumps") : NULL, *f = dumps ? PyCFunction_New(&form_plain_def, NULL) : NULL;
    PyObject *kw = f ? Py_BuildValue("{s:O,s:O}", "default", f, "allow_nan", Py_False) : NULL, *a = kw ? PyTuple_Pack(1, o) : NULL, *t = a ? PyObject_Call(dumps, a, kw) : NULL;
    Py_XDECREF(json); Py_XDECREF(dumps); Py_XDECREF(f); Py_XDECREF(kw); Py_XDECREF(a);
    return t;
}
/* re and im of n rows, both numbers of w bytes */
static int complex_parts(W5In *in, const void *re, const void *im, int w, uint64_t n, W5Keep *keep) {
    W5In *p = (W5In *)keep_alloc(keep, 2 * sizeof *p);
    if (!p) { PyErr_NoMemory(); return -1; }
    for (int k = 0; k < 2; k++) { p[k].kind = W5I_NUMBERS; p[k].nk = 'f'; p[k].nw = w; p[k].rows = n; p[k].name = (const uint8_t *)(k ? "im" : "re"); p[k].name_len = 2; p[k].values = k ? im : re; }
    in->kind = W5I_COMPLEX; in->field = p; in->nfield = 2; in->rows = n;
    return 0;
}
/* the memory of a numpy array of complex numbers. 1, 0: it is none, -1 */
static int complex_buffer(PyObject *o, W5In *in, W5Keep *keep) {
    Py_buffer b;
    if (PyBytes_Check(o) || PyByteArray_Check(o) || !PyObject_CheckBuffer(o)) return 0;
    if (PyObject_GetBuffer(o, &b, PyBUF_C_CONTIGUOUS | PyBUF_FORMAT)) { PyErr_Clear(); return 0; }
    const char *f = b.format ? b.format : "B";
    if (*f == '@' || *f == '=' || *f == '<') f++;
    const int w = !strcmp(f, "Zf") ? 4 : !strcmp(f, "Zd") ? 8 : 0;
    int rc = 0;
    if (w && b.ndim == 1) {
        const uint64_t n = (uint64_t)b.len / (2u * (uint64_t)w);
        uint8_t *x = (uint8_t *)keep_alloc(keep, (size_t)b.len + 8);
        if (!x) { PyErr_NoMemory(); rc = -1; }
        else {
            uint8_t *y = x + n * (uint64_t)w;
            const uint8_t *p = (const uint8_t *)b.buf;
            for (uint64_t r = 0; r < n; r++, p += 2 * w) { memcpy(x + r * (uint64_t)w, p, (size_t)w); memcpy(y + r * (uint64_t)w, p + w, (size_t)w); }
            rc = complex_parts(in, x, y, w, n, keep) ? -1 : 1;
        }
    }
    PyBuffer_Release(&b);
    return rc;
}
static int complex_list(PyObject *seq, int w, W5In *in, W5Keep *keep) {
    const Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint8_t *x = (uint8_t *)keep_alloc(keep, (size_t)n * 2 * (size_t)w + 8), *y = x ? x + (size_t)n * (size_t)w : NULL, *valid = NULL;
    if (!x) { PyErr_NoMemory(); return -1; }
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        if (it == Py_None) {
            if (!valid) { if (!(valid = (uint8_t *)keep_alloc(keep, (size_t)n))) { PyErr_NoMemory(); return -1; } memset(valid, 1, (size_t)n); }
            valid[i] = 0;
            continue;
        }
        const Py_complex z = PyComplex_AsCComplex(it);
        if (PyErr_Occurred()) return -1;
        if (w == 4) { const float a = (float)z.real, c = (float)z.imag; memcpy(x + i * 4, &a, 4); memcpy(y + i * 4, &c, 4); } else { memcpy(x + i * 8, &z.real, 8); memcpy(y + i * 8, &z.imag, 8); }
    }
    in->valid = valid;
    return complex_parts(in, x, y, w, (uint64_t)n, keep);
}
/* dicts without a word about their fields: one column per name, whose type comes from its values as for any column */
static int struct_guess(PyObject *seq, W5In *in, W5Keep *keep) {
    const Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    PyObject *cols = PyDict_New(), *k, *v;                           /* name -> list of n values */
    uint8_t *valid = NULL;
    int rc = -1;
    if (!cols) return -1;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        Py_ssize_t at = 0;
        if (it == Py_None) {
            if (!valid) { if (!(valid = (uint8_t *)keep_alloc(keep, (size_t)n))) { PyErr_NoMemory(); goto out; } memset(valid, 1, (size_t)n); }
            valid[i] = 0;
            continue;
        }
        if (!PyDict_Check(it)) { PyErr_SetString(PyExc_TypeError, "values of a struct are dicts, or JSON texts together with 'fields'"); goto out; }
        while (PyDict_Next(it, &at, &k, &v)) {
            PyObject *l = PyDict_GetItemWithError(cols, k);
            if (!l) {
                if (PyErr_Occurred() || !(l = PyList_New(n))) goto out;
                for (Py_ssize_t r = 0; r < n; r++) PyList_SET_ITEM(l, r, Py_NewRef(Py_None));
                const int bad = PyDict_SetItem(cols, k, l);
                Py_DECREF(l);
                if (bad) goto out;
            }
            if (PyList_SetItem(l, i, Py_NewRef(v))) goto out;
        }
    }
    const Py_ssize_t nf = PyDict_Size(cols);
    if (!nf) { PyErr_SetString(PyExc_ValueError, "a struct without a value needs 'fields'"); goto out; }
    W5In *f = (W5In *)keep_alloc(keep, (size_t)nf * sizeof *f);
    if (!f) { PyErr_NoMemory(); goto out; }
    Py_ssize_t at = 0;
    for (uint32_t c = 0; PyDict_Next(cols, &at, &k, &v); c++) {
        int inner = 0;
        for (Py_ssize_t r = 0; r < n && !inner; r++) { if (PyDict_Check(PyList_GET_ITEM(v, r))) inner = 1; else if (PyList_GET_ITEM(v, r) != Py_None) break; }
        PyObject *spec = inner ? Py_BuildValue("{s:s,s:O}", "kind", "struct", "values", v) : Py_NewRef(v);
        const int bad = !spec || parse_one_col(k, spec, &f[c], keep);
        Py_XDECREF(spec);
        if (bad) goto out;
    }
    in->kind = W5I_STRUCT; in->field = f; in->nfield = (uint32_t)nf; in->rows = (uint64_t)n; in->valid = valid;
    rc = 0;
out:
    Py_DECREF(cols);
    return rc;
}
static int form_called(PyObject *spec, W5In *in, W5Keep *keep) {
    PyObject *o = PyDict_GetItemString(spec, "called");
    uint64_t n = 0;
    if (!o || o == Py_None) return 0;
    if (!(in->sname = (const uint8_t *)keep_text(keep, o, &n))) return -1;
    in->sname_len = (uint32_t)n;
    return 0;
}
/* the parts as columns: {"kind": "struct", "fields": {name: column}, "called"}, {"kind": "complex", "re", "im"}, {"kind": "fraction", "num", "den", "neg"}, each with "valid" */
static int form_columns(PyObject *spec, int code, W5In *in, W5Keep *keep) {
    if (code == W5I_STRUCT) {
        if (nested_fields(spec, "fields", UINT64_MAX, &in->field, &in->nfield, keep) || form_called(spec, in, keep)) return -1;
        if (!in->nfield) { PyErr_SetString(PyExc_ValueError, "a struct needs 'values', or 'fields' with a column for each"); return -1; }
        in->rows = in->field[0].rows;
    } else if (code == W5I_COMPLEX) {
        W5In *p = (W5In *)keep_alloc(keep, 2 * sizeof *p);
        if (!p) { PyErr_NoMemory(); return -1; }
        for (int k = 0; k < 2; k++) {
            PyObject *o = PyDict_GetItemString(spec, k ? "im" : "re"), *name = PyUnicode_FromString(k ? "im" : "re");
            const int bad = !o || !name || parse_one_col(name, o, &p[k], keep);
            Py_XDECREF(name);
            if (bad) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "complex numbers need 'values', or 're' and 'im'"); return -1; }
        }
        in->field = p; in->nfield = 2; in->rows = p[0].rows;
    } else if (code == W5I_FRACTION) {
        W5In *p = (W5In *)keep_alloc(keep, 3 * sizeof *p);
        uint64_t n = 0;
        if (!p) { PyErr_NoMemory(); return -1; }
        if (nested_array(spec, "num", 'u', 8, UINT64_MAX, &n, &p[1].values, keep) || nested_array(spec, "den", 'u', 8, n, NULL, &p[2].values, keep) || nested_array(spec, "neg", 'b', 1, n, NULL, &p[0].values, keep)) return -1;
        if (!p[1].values || !p[2].values) { PyErr_SetString(PyExc_ValueError, "fractions need 'values', or 'num' and 'den'"); return -1; }
        if (!p[0].values && !(p[0].values = keep_alloc(keep, (size_t)n + 1))) { PyErr_NoMemory(); return -1; }
        static const char *const names[] = {"neg", "num", "den"};
        for (int k = 0; k < 3; k++) { p[k].kind = W5I_NUMBERS; p[k].nk = k ? 'u' : 'b'; p[k].nw = k ? 8 : 1; p[k].rows = n; p[k].name = (const uint8_t *)names[k]; p[k].name_len = 3; }
        in->field = p; in->nfield = 3; in->rows = n;
    } else { PyErr_SetString(PyExc_ValueError, "column spec dict requires 'kind' and 'values'"); return -1; }
    in->kind = code;
    return col_valid(spec, in, keep);
}
/* what the type consists of, from the spec, as JSON. "names" may be a class of the module enum */
static PyObject *form_spec(PyObject *spec) {
    static const char *const keys[] = {"fields", "called", "names", "numbers", "withdrawn", "size", "of", "shape", "dims"};
    PyObject *d = PyDict_New(), *t = NULL;
    for (size_t q = 0; d && q < sizeof keys / sizeof *keys; q++) {
        PyObject *o = PyDict_GetItemString(spec, keys[q]);
        if (o && o != Py_None && PyDict_SetItemString(d, keys[q], o)) Py_CLEAR(d);
    }
    PyObject *names = d ? PyDict_GetItemString(d, "names") : NULL;
    if (names && PyType_Check(names) && PyObject_HasAttrString(names, "__members__")) {
        PyObject *m = PyObject_GetAttrString(names, "__members__"), *l = m ? PySequence_List(m) : NULL, *num = PyList_New(0);
        int whole = 1, bad = !l || !num;
        for (Py_ssize_t k = 0; !bad && k < PyList_GET_SIZE(l); k++) {
            PyObject *x = PyObject_GetItem(m, PyList_GET_ITEM(l, k)), *v = x ? PyObject_GetAttrString(x, "value") : NULL;
            if (!v) bad = 1; else if (!PyLong_CheckExact(v)) whole = 0; else bad = PyList_Append(num, v);
            Py_XDECREF(x); Py_XDECREF(v);
        }
        bad = bad || PyDict_SetItemString(d, "names", l) || (whole && !PyDict_GetItemString(d, "numbers") && PyDict_SetItemString(d, "numbers", num));
        Py_XDECREF(m); Py_XDECREF(l); Py_XDECREF(num);
        if (bad) Py_CLEAR(d);
    }
    if (d) t = form_text(d);
    Py_XDECREF(d);
    return t;
}
static int fill_form(PyObject *spec, PyObject *values, const char *kn, int code, W5In *in, W5Keep *keep) {
    PyObject *of = PyDict_GetItemString(spec, "of"), *shape = PyDict_GetItemString(spec, "shape"), *dims = PyDict_GetItemString(spec, "dims"), *form = NULL, *texts = NULL;
    const int arrays = (shape && shape != Py_None) || (dims && dims != Py_None);
    const char *ft = NULL;
    char err[600] = "";
    int rc = -1;
    if (code == W5I_COMPLEX && !arrays && (!of || of == Py_None)) { const int got = complex_buffer(values, in, keep); if (got) return got < 0 ? -1 : col_valid(spec, in, keep); }
    PyObject *seq = PySequence_Fast(values, "column 'values' must be a sequence");
    if (!seq) return -1;
    const Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    const int w = !of || of == Py_None ? 8 : !PyUnicode_Check(of) ? 0 : !PyUnicode_CompareWithASCIIString(of, "f8") ? 8 : !PyUnicode_CompareWithASCIIString(of, "f4") ? 4 : 0;
    if (code == W5I_COMPLEX && !arrays && w) { rc = complex_list(seq, w, in, keep); goto out; }
    if (code == W5I_STRUCT && !PyDict_GetItemString(spec, "fields")) { rc = struct_guess(seq, in, keep) || form_called(spec, in, keep) ? -1 : 0; goto out; }
    if (!(form = form_spec(spec)) || !(ft = PyUnicode_AsUTF8(form))) goto out;
    W5In t; memset(&t, 0, sizeof t);
    t.name = in->name; t.name_len = in->name_len;
    if (code == W5I_BYTES) { if (fill_bytes_col(seq, &t, keep, 1)) goto out; }
    else {
        if (!(texts = PyList_New(n))) goto out;
        for (Py_ssize_t i = 0; i < n; i++) {
            PyObject *it = PySequence_Fast_GET_ITEM(seq, i), *x;
            if (it == Py_None || (code == W5I_STRUCT && PyUnicode_Check(it))) x = Py_NewRef(it);      /* a struct may come as JSON */
            else if (code == W5I_ENUM && PyObject_HasAttrString((PyObject *)Py_TYPE(it), "__members__")) { PyObject *m = PyObject_GetAttrString(it, "name"); x = m ? form_text(m) : NULL; Py_XDECREF(m); }
            else x = form_text(it);
            if (!x) goto out;
            PyList_SET_ITEM(texts, i, x);
        }
        if (fill_bytes_col(texts, &t, keep, 0)) goto out;
    }
    t.kind = W5I_TEXT;
    if (w5_form_in(&t, code == W5I_BYTES ? W5F_RAW : W5F_JSON, kn, ft, in, keep, err, sizeof err)) { PyErr_SetString(PyExc_ValueError, err); goto out; }
    rc = 0;
out:
    Py_DECREF(seq); Py_XDECREF(form); Py_XDECREF(texts);
    return rc;
}

static int parse_one_col(PyObject *name_obj, PyObject *val_obj, W5In *in, W5Keep *keep) {
    memset(in, 0, sizeof *in);
    Py_ssize_t nlen = 0;
    const char *nstr = PyUnicode_AsUTF8AndSize(name_obj, &nlen);
    if (!nstr) return -1;
    in->name = (const uint8_t *)keep_dup_cstr(keep, nstr, nlen);
    if (!in->name) { PyErr_NoMemory(); return -1; }
    in->name_len = (uint32_t)nlen;

    int fast = fill_buffer_col(val_obj, 0, 0, in, keep);
    if (!fast) fast = complex_buffer(val_obj, in, keep);
    if (fast) return fast < 0 ? -1 : 0;
    if (PyDict_Check(val_obj)) {
        PyObject *kobj = PyDict_GetItemString(val_obj, "kind");
        PyObject *vobj = PyDict_GetItemString(val_obj, "values");
        if (kobj && PyUnicode_Check(kobj) && !PyUnicode_CompareWithASCIIString(kobj, "clips")) return fill_clips(val_obj, in, keep);
        const char *kn = kobj && PyUnicode_Check(kobj) ? PyUnicode_AsUTF8(kobj) : NULL;
        const int nested = kn ? nested_code(kn) : -1;
        if (nested >= 0) return vobj ? fill_nested(val_obj, vobj, nested, in, keep) : fill_nested_arrays(val_obj, nested, in, keep);
        const int form = kn ? form_kind(kn) : -1;
        if (form >= 0) return vobj ? fill_form(val_obj, vobj, kn, form, in, keep) : form_columns(val_obj, form, in, keep);
        if (!kobj || !vobj) {
            PyErr_SetString(PyExc_ValueError, "column spec dict requires 'kind' and 'values'");
            return -1;
        }
        const char *ks = PyUnicode_AsUTF8(kobj);
        if (!ks) return -1;
        static const struct { const char *name; char k; int w; } nums[] = {{"i8", 'i', 1}, {"i16", 'i', 2}, {"i32", 'i', 4}, {"i64", 'i', 8}, {"u8", 'u', 1}, {"u16", 'u', 2}, {"u32", 'u', 4}, {"u64", 'u', 8}, {"f32", 'f', 4}, {"f64", 'f', 8}, {"bool", 'b', 1}};
        for (size_t q = 0; q < sizeof nums / sizeof *nums; q++) if (!strcmp(ks, nums[q].name)) { int got = fill_buffer_col(vobj, nums[q].k, nums[q].w, in, keep); if (got) return got < 0 ? -1 : col_valid(val_obj, in, keep); }
        if (array_code(ks) && PyObject_CheckBuffer(vobj) && (PyDict_GetItemString(val_obj, "shape") || PyDict_GetItemString(val_obj, "shapes"))) return fill_array_block(val_obj, vobj, array_code(ks), in, keep);
        PyObject *seq = PySequence_Fast(vobj, "column 'values' must be a sequence");
        if (!seq) return -1;
        Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
        int rc = 0;

        if (!strcmp(ks, "bool")) rc = fill_num_col(seq, 'b', 1, in, keep);
        else if (!strcmp(ks, "i8")) rc = fill_num_col(seq, 'i', 1, in, keep);
        else if (!strcmp(ks, "i16")) rc = fill_num_col(seq, 'i', 2, in, keep);
        else if (!strcmp(ks, "i32")) rc = fill_num_col(seq, 'i', 4, in, keep);
        else if (!strcmp(ks, "i64")) rc = fill_num_col(seq, 'i', 8, in, keep);
        else if (!strcmp(ks, "u8")) rc = fill_num_col(seq, 'u', 1, in, keep);
        else if (!strcmp(ks, "u16")) rc = fill_num_col(seq, 'u', 2, in, keep);
        else if (!strcmp(ks, "u32")) rc = fill_num_col(seq, 'u', 4, in, keep);
        else if (!strcmp(ks, "u64")) rc = fill_num_col(seq, 'u', 8, in, keep);
        else if (!strcmp(ks, "f32")) rc = fill_num_col(seq, 'f', 4, in, keep);
        else if (!strcmp(ks, "f64")) rc = fill_num_col(seq, 'f', 8, in, keep);
        else if (!strcmp(ks, "datetime")) {
            int64_t *vals = (int64_t *)keep_alloc(keep, (size_t)(n ? n : 1) * 8);
            if (!vals) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
            for (Py_ssize_t i = 0; i < n; i++) {
                PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
                if (it == Py_None) vals[i] = INT64_MIN;
                else {
                    vals[i] = (int64_t)PyLong_AsLongLong(it);
                    if (PyErr_Occurred()) { Py_DECREF(seq); return -1; }
                }
            }
            in->kind = W5I_DATETIME;
            in->values = vals;
            in->rows = (uint64_t)n;
            PyObject *uobj = PyDict_GetItemString(val_obj, "unit");
            in->unit = uobj ? (int)PyLong_AsLong(uobj) : 8; /* default us */
        } else if (!strcmp(ks, "decimal")) {
            rc = fill_num_col(seq, 'i', 8, in, keep);
            in->kind = W5I_DECIMAL;
            PyObject *pobj = PyDict_GetItemString(val_obj, "places");
            in->places = pobj ? (int)PyLong_AsLong(pobj) : 2;
        } else if (!strcmp(ks, "text")) {
            in->kind = W5I_TEXT;
            rc = fill_bytes_col(seq, in, keep, 0);
        } else if (!strcmp(ks, "url")) {
            in->kind = W5I_URL;
            rc = fill_bytes_col(seq, in, keep, 0);
        } else if (!strcmp(ks, "email")) {
            in->kind = W5I_EMAIL;
            rc = fill_bytes_col(seq, in, keep, 0);
        } else if (!strcmp(ks, "phone")) {
            in->kind = W5I_PHONE;
            rc = fill_bytes_col(seq, in, keep, 0);
        } else if (!strcmp(ks, "char")) {
            uint32_t *codes = (uint32_t *)keep_alloc(keep, (size_t)(n ? n : 1) * 4);
            uint8_t *valid = NULL;
            if (!codes) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
            int any_null = 0;
            for (Py_ssize_t i = 0; i < n; i++) {
                PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
                if (it == Py_None) {
                    if (!any_null) {
                        any_null = 1;
                        valid = (uint8_t *)keep_alloc(keep, (size_t)(n ? n : 1));
                        if (!valid) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
                        memset(valid, 1, (size_t)i);
                    }
                    valid[i] = 0;
                    continue;
                }
                if (any_null) valid[i] = 1;
                if (PyLong_Check(it)) codes[i] = (uint32_t)PyLong_AsUnsignedLong(it);
                else if (PyUnicode_Check(it) && PyUnicode_GetLength(it) == 1) codes[i] = (uint32_t)PyUnicode_ReadChar(it, 0);
                else { Py_DECREF(seq); PyErr_SetString(PyExc_ValueError, "char values must be 1-char str or int code point"); return -1; }
            }
            in->kind = W5I_CHAR;
            in->codes = codes;
            in->valid = valid;
            in->rows = (uint64_t)n;
        } else if (!strcmp(ks, "labels")) {
            PyObject *lvobj = PyDict_GetItemString(val_obj, "levels");
            if (!lvobj) { Py_DECREF(seq); PyErr_SetString(PyExc_ValueError, "labels column requires 'levels'"); return -1; }
            PyObject *lvseq = PySequence_Fast(lvobj, "'levels' must be a sequence of str");
            if (!lvseq) { Py_DECREF(seq); return -1; }
            Py_ssize_t nl = PySequence_Fast_GET_SIZE(lvseq);
            W5In tmp = {0};
            rc = fill_bytes_col(lvseq, &tmp, keep, 0);
            Py_DECREF(lvseq);
            if (rc) { Py_DECREF(seq); return -1; }
            uint32_t *codes = (uint32_t *)keep_alloc(keep, (size_t)(n ? n : 1) * 4);
            uint8_t *valid = NULL;
            if (!codes) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
            int any_null = 0;
            for (Py_ssize_t i = 0; i < n; i++) {
                PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
                if (it == Py_None) {
                    if (!any_null) {
                        any_null = 1;
                        valid = (uint8_t *)keep_alloc(keep, (size_t)(n ? n : 1));
                        if (!valid) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
                        memset(valid, 1, (size_t)i);
                    }
                    valid[i] = 0;
                    continue;
                }
                if (any_null) valid[i] = 1;
                codes[i] = (uint32_t)PyLong_AsUnsignedLong(it);
                if (PyErr_Occurred()) { Py_DECREF(seq); return -1; }
            }
            in->kind = W5I_LABELS;
            in->codes = codes;
            in->valid = valid;
            in->rows = (uint64_t)n;
            in->lbytes = tmp.bytes;
            in->lends = tmp.ends;
            in->nlevels = (uint32_t)nl;
            PyObject *ord = PyDict_GetItemString(val_obj, "ordered");
            in->ordered = ord ? PyObject_IsTrue(ord) : 0;
        } else if (!strcmp(ks, "json") || !strcmp(ks, "yaml")) {
            in->kind = W5I_DOCS;
            in->yaml = !strcmp(ks, "yaml");
            PyObject *mo = PyDict_GetItemString(val_obj, "mode");
            in->mode = mo ? (int)PyLong_AsLong(mo) : 1;
            PyObject *ly = PyDict_GetItemString(val_obj, "lossless_yaml");
            in->lossless_yaml = ly ? PyObject_IsTrue(ly) : 0;
            PyObject *ky = PyDict_GetItemString(val_obj, "key");
            if (ky && ky != Py_None) {
                Py_ssize_t kl = 0;
                const char *kp = PyUnicode_AsUTF8AndSize(ky, &kl);
                if (!kp) { Py_DECREF(seq); return -1; }
                in->key = (const uint8_t *)keep_dup_cstr(keep, kp, kl);
                in->key_len = (uint32_t)kl;
            }
            PyObject *ty = PyDict_GetItemString(val_obj, "types");
            if (ty && ty != Py_None) {
                Py_ssize_t tl = 0;
                const char *tp = PyUnicode_AsUTF8AndSize(ty, &tl);
                if (!tp) { Py_DECREF(seq); return -1; }
                in->types = (const uint8_t *)keep_dup_cstr(keep, tp, tl);
                in->types_len = (uint64_t)tl;
            }
            rc = fill_bytes_col(seq, in, keep, 0);
        } else if (array_code(ks)) {
            in->kind = W5I_ARRAY;
            rc = fill_arrays(seq, val_obj, array_code(ks), &in->arr, in, keep);
            if (!rc) rc = clip_info(val_obj, in);
        } else if (!strcmp(ks, "files")) {                          /* image, audio or video files as they are */
            PyObject *mo = PyDict_GetItemString(val_obj, "media");
            const char *m = mo ? PyUnicode_AsUTF8(mo) : "image";
            int code = !m ? 0 : !strcmp(m, "vcol") ? W5T_VCOL : array_code(m);
            if (code != W5T_VCOL && (code < 0xE1 || code > 0xE3)) { Py_DECREF(seq); if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "media is image, audio, video or vcol"); return -1; }
            in->kind = W5I_FILES; in->arr.code = code;
            rc = fill_bytes_col(seq, in, keep, 1);
        } else if (!strcmp(ks, "table")) {                          /* small tables as JSON text, with the types of their columns */
            in->kind = W5I_TABLE;
            PyObject *ty = PyDict_GetItemString(val_obj, "types");
            if (ty && ty != Py_None) { in->types = (const uint8_t *)keep_text(keep, ty, &in->types_len); if (!in->types) { Py_DECREF(seq); return -1; } }
            rc = fill_bytes_col(seq, in, keep, 0);
        } else {
            Py_DECREF(seq);
            PyErr_Format(PyExc_ValueError, "unknown column kind '%s'", ks);
            return -1;
        }
        Py_DECREF(seq);
        return rc;
    }

    PyObject *seq = PySequence_Fast(val_obj, "column value must be a sequence or spec dict");
    if (!seq) return -1;
    char nk = 'i';
    int nw = 8;
    int kind = infer_list_kind(seq, &nk, &nw);
    int rc = -1;
    if (kind < 0) {
        PyErr_SetString(PyExc_TypeError, "unsupported Python value type in column list, or several that do not go together; dicts need {'kind': 'struct' or 'json', 'values': [..]}");
    } else if (kind == W5I_TEXT || kind == W5I_BYTES) {
        in->kind = kind;
        rc = fill_bytes_col(seq, in, keep, kind == W5I_BYTES);
    } else if (kind == W5I_COMPLEX) {
        rc = complex_list(seq, 8, in, keep);
    } else if (kind == W5I_FRACTION) {
        PyObject *none = PyDict_New();
        rc = none ? fill_form(none, seq, "fraction", kind, in, keep) : -1;
        Py_XDECREF(none);
    } else {
        rc = fill_num_col(seq, nk, nw, in, keep);
    }
    Py_DECREF(seq);
    return rc;
}

static int py_to_w5in_list(PyObject *cols_obj, W5In **out_in, uint32_t *out_n, W5Keep *keep) {
    if (!PyDict_Check(cols_obj)) {
        PyErr_SetString(PyExc_TypeError, "columns must be a dict mapping name -> list or spec dict");
        return -1;
    }
    Py_ssize_t n = PyDict_Size(cols_obj);
    if (n <= 0) {
        PyErr_SetString(PyExc_ValueError, "columns dict cannot be empty");
        return -1;
    }
    W5In *arr = (W5In *)keep_alloc(keep, (size_t)n * sizeof *arr);
    if (!arr) { PyErr_NoMemory(); return -1; }
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    uint32_t idx = 0;
    while (PyDict_Next(cols_obj, &pos, &k, &v)) {
        if (parse_one_col(k, v, &arr[idx], keep) < 0) return -1;
        idx++;
    }
    *out_in = arr;
    *out_n = idx;
    return 0;
}

/* ---------------------------------------------------------------- W5Val -> Python conversion */

/* a value with parts: struct -> dict, fraction -> fractions.Fraction, complex of floats -> complex, others and arrays {"re": .., "im": ..}. Numbers inside a struct are as JSON has them; the column
 * "place.x" gives them exactly */
static PyObject *form_value(uint32_t dtype, const char *p, Py_ssize_t n) {
    static PyObject *loads, *fraction;                               /* for good, as interned names are */
    if (!loads) { PyObject *m = PyImport_ImportModule("json"); loads = m ? PyObject_GetAttrString(m, "loads") : NULL; Py_XDECREF(m); if (!loads) return NULL; }
    PyObject *t = PyUnicode_DecodeUTF8(p, n, "surrogatepass"), *x = t ? PyObject_CallFunctionObjArgs(loads, t, NULL) : NULL;
    Py_XDECREF(t);
    if (!x || dtype == W5T_STRUCT) return x;
    if (W5T_IS_FRACTION(dtype)) {
        if (!fraction) { PyObject *m = PyImport_ImportModule("fractions"); fraction = m ? PyObject_GetAttrString(m, "Fraction") : NULL; Py_XDECREF(m); }
        PyObject *f = fraction ? PyObject_CallFunctionObjArgs(fraction, x, NULL) : NULL;
        Py_DECREF(x);
        return f;
    }
    PyObject *re = PyDict_Check(x) ? PyDict_GetItemString(x, "re") : NULL, *im = PyDict_Check(x) ? PyDict_GetItemString(x, "im") : NULL;
    if (dtype > 0xA3 || !re || !im || PyList_Check(re) || PyList_Check(im)) return x;
    double z[2] = {0, 0};
    for (int k = 0; k < 2; k++) {                                     /* no number: NaN, or a text such as "inf" */
        PyObject *o = k ? im : re, *f = o == Py_None ? PyFloat_FromDouble(Py_NAN) : PyNumber_Float(o);
        if (f) { z[k] = PyFloat_AS_DOUBLE(f); Py_DECREF(f); }
        if (!f) { Py_DECREF(x); return NULL; }
    }
    Py_DECREF(x);
    return PyComplex_FromDoubles(z[0], z[1]);
}
static PyObject *w5val_scalar_at(const W5Val *v, uint64_t i) {
    if (v->valid && !v->valid[i]) Py_RETURN_NONE;
    switch (v->kind) {
    case W5V_NUMBERS:
        if (v->k == 'b' || v->dtype == 0x30) {
            return PyBool_FromLong(v->data[i] != 0);
        } else if (v->k == 'f') {
            if (v->w == 4) { float fv; memcpy(&fv, v->data + i * 4, 4); return PyFloat_FromDouble((double)fv); }
            double dv; memcpy(&dv, v->data + i * 8, 8); return PyFloat_FromDouble(dv);
        } else if (v->k == 'i') {
            int64_t x = 0;
            if (v->w == 1) { int8_t t; memcpy(&t, v->data + i, 1); x = t; }
            else if (v->w == 2) { int16_t t; memcpy(&t, v->data + i * 2, 2); x = t; }
            else if (v->w == 4) { int32_t t; memcpy(&t, v->data + i * 4, 4); x = t; }
            else memcpy(&x, v->data + i * 8, 8);
            return PyLong_FromLongLong(x);
        } else {
            uint64_t x = 0;
            if (v->w == 1) { uint8_t t; memcpy(&t, v->data + i, 1); x = t; }
            else if (v->w == 2) { uint16_t t; memcpy(&t, v->data + i * 2, 2); x = t; }
            else if (v->w == 4) { uint32_t t; memcpy(&t, v->data + i * 4, 4); x = t; }
            else memcpy(&x, v->data + i * 8, 8);
            return PyLong_FromUnsignedLongLong(x);
        }
    case W5V_DATETIME: {
        int64_t x;
        memcpy(&x, v->data + i * 8, 8);
        if (x == INT64_MIN) Py_RETURN_NONE;
        return PyLong_FromLongLong(x);
    }
    case W5V_DECIMAL: {
        int64_t x;
        memcpy(&x, v->data + i * 8, 8);
        return PyLong_FromLongLong(x);
    }
    case W5V_CHAR: {
        uint32_t cp;
        memcpy(&cp, v->data + i * 4, 4);
        return PyUnicode_FromOrdinal((int)cp);
    }
    case W5V_LABELS: {
        uint32_t code;
        memcpy(&code, v->data + i * 4, 4);
        if (code >= v->nlevels) Py_RETURN_NONE;
        uint64_t a = code ? v->lends[code - 1] : 0;
        uint64_t len = v->lends[code] - a;
        return PyUnicode_FromStringAndSize((const char *)(v->lbytes + a), (Py_ssize_t)len);
    }
    case W5V_BYTES: {
        uint64_t a = i ? v->ends[i - 1] : 0;
        uint64_t len = v->ends[i] - a;
        if (W5T_IS_STRUCT(v->dtype)) return form_value(v->dtype, (const char *)v->bytes + a, (Py_ssize_t)len);
        if (v->formats || v->dtype == W5T_BYTE || v->dtype == W5T_BYTES) return PyBytes_FromStringAndSize((const char *)(v->bytes + a), (Py_ssize_t)len);
        return PyUnicode_FromStringAndSize((const char *)(v->bytes + a), (Py_ssize_t)len);
    }
    default:
        Py_RETURN_NONE;
    }
}

static PyObject *w5val_to_py(const W5Val *v) {
    PyObject *list = PyList_New((Py_ssize_t)v->rows);
    if (!list) return NULL;
    if (v->kind == W5V_ARRAY) {
        uint64_t elem_off = 0;
        for (uint64_t r = 0; r < v->rows; r++) {
            if (v->valid && !v->valid[r]) {
                if (v->fixed) {                       /* rows of one shape: a null has room in the data too */
                    uint64_t m = 1;
                    for (uint32_t d = 0; d < v->ndim; d++) m *= v->shape[d];
                    elem_off += m;
                }
                Py_INCREF(Py_None);
                PyList_SET_ITEM(list, (Py_ssize_t)r, Py_None);
                continue;
            }
            const uint32_t *sh = v->fixed ? v->shape : (v->shapes + r * v->ndim);
            uint64_t count = 1;
            for (uint32_t d = 0; d < v->ndim; d++) count *= sh[d];
            PyObject *raw = PyBytes_FromStringAndSize((const char *)(v->data + elem_off * (uint64_t)v->w), (Py_ssize_t)(count * (uint64_t)v->w));
            PyObject *shp = PyTuple_New((Py_ssize_t)v->ndim);
            if (!raw || !shp) { Py_XDECREF(raw); Py_XDECREF(shp); Py_DECREF(list); return NULL; }
            for (uint32_t d = 0; d < v->ndim; d++) PyTuple_SET_ITEM(shp, (Py_ssize_t)d, PyLong_FromUnsignedLong(sh[d]));
            PyObject *tup = PyTuple_Pack(2, shp, raw);
            Py_DECREF(shp);
            Py_DECREF(raw);
            if (!tup) { Py_DECREF(list); return NULL; }
            PyList_SET_ITEM(list, (Py_ssize_t)r, tup);
            elem_off += count;
        }
        return list;
    }
    if (v->kind == W5V_CLIPS) {
        PyObject *pv = w5val_to_py(v->video);
        PyObject *pa = w5val_to_py(v->audio);
        if (!pv || !pa) { Py_XDECREF(pv); Py_XDECREF(pa); Py_DECREF(list); return NULL; }
        for (uint64_t r = 0; r < v->rows; r++) {
            PyObject *tup = PyTuple_Pack(2, PyList_GET_ITEM(pv, (Py_ssize_t)r), PyList_GET_ITEM(pa, (Py_ssize_t)r));
            if (!tup) { Py_DECREF(pv); Py_DECREF(pa); Py_DECREF(list); return NULL; }
            PyList_SET_ITEM(list, (Py_ssize_t)r, tup);
        }
        Py_DECREF(pv);
        Py_DECREF(pa);
        return list;
    }
    for (uint64_t r = 0; r < v->rows; r++) {
        PyObject *item = w5val_scalar_at(v, r);
        if (!item) { Py_DECREF(list); return NULL; }
        PyList_SET_ITEM(list, (Py_ssize_t)r, item);
    }
    return list;
}

static uint64_t *u64_from_py(PyObject *obj, uint64_t *n) {
    W5In c = {0}; W5Keep keep = {0};
    int fast = fill_buffer_col(obj, 'u', 8, &c, &keep);
    if (fast) {
        uint64_t *y = fast > 0 ? (uint64_t *)malloc(c.rows * 8 + 8) : NULL;
        if (y) { memcpy(y, c.values, c.rows * 8); *n = c.rows; } else if (fast > 0) PyErr_NoMemory();
        w5b_keep_free(&keep);
        return y;
    }
    PyObject *seq = PySequence_Fast(obj, "rows must be a sequence of row numbers");
    if (!seq) return NULL;
    *n = (uint64_t)PySequence_Fast_GET_SIZE(seq);
    uint64_t *x = (uint64_t *)malloc(*n * 8 + 8);
    if (!x) PyErr_NoMemory();
    for (uint64_t k = 0; x && k < *n; k++) {
        PyObject *i = PyNumber_Index(PySequence_Fast_GET_ITEM(seq, (Py_ssize_t)k));
        x[k] = i ? PyLong_AsUnsignedLongLong(i) : 0;
        Py_XDECREF(i);
        if (PyErr_Occurred()) { free(x); x = NULL; }
    }
    Py_DECREF(seq);
    return x;
}
static PyObject *u64_arr_to_py(const uint64_t *arr, uint64_t n) {
    PyObject *list = PyList_New((Py_ssize_t)n);
    if (!list) return NULL;
    for (uint64_t i = 0; i < n; i++) {
        PyObject *x = PyLong_FromUnsignedLongLong(arr[i]);
        if (!x) { Py_DECREF(list); return NULL; }
        PyList_SET_ITEM(list, (Py_ssize_t)i, x);
    }
    return list;
}

static int resolve_col(W5Many *s, PyObject *col_obj, uint32_t *out_col) {
    if (PyLong_Check(col_obj)) {
        long c = PyLong_AsLong(col_obj);
        if (c < 0 || (uint32_t)c >= w5set_ncols(s)) {
            PyErr_SetString(PyExc_IndexError, "column index out of range");
            return -1;
        }
        *out_col = (uint32_t)c;
        return 0;
    }
    Py_ssize_t len = 0;
    const char *nm = PyUnicode_AsUTF8AndSize(col_obj, &len);
    if (!nm) return -1;
    int64_t idx = w5set_find_col(s, (const uint8_t *)nm, (uint32_t)len);
    if (idx < 0) {
        PyErr_Format(PyExc_KeyError, "no column '%s'", nm);
        return -1;
    }
    *out_col = (uint32_t)idx;
    return 0;
}

/* ---------------------------------------------------------------- _vcol.Table type */

typedef struct {
    PyObject_HEAD
    W5Many *set;
    int busy;                                       /* a call works on it without the GIL: a second one would use the same buffers, and close would free them */
} PyVcolTable;
#define TABLE_BEGIN self->busy = 1; Py_BEGIN_ALLOW_THREADS
#define TABLE_END Py_END_ALLOW_THREADS self->busy = 0;
static int table_busy(PyVcolTable *self) { if (self->busy) PyErr_SetString(PyExc_RuntimeError, "another thread is using this table: open one for each thread"); return self->busy; }

static int ensure_open(PyVcolTable *self) {
    if (table_busy(self)) return -1;
    if (!self->set) {
        PyErr_SetString(PyExc_ValueError, "Table is closed");
        return -1;
    }
    return 0;
}

static void PyVcolTable_dealloc(PyVcolTable *self) {
    if (self->set) {
        w5set_close(self->set);
        self->set = NULL;
    }
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static int PyVcolTable_init(PyVcolTable *self, PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "profile", "version", NULL};
    const char *path = NULL;
    int profile = 2;
    unsigned long long version = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|iK", kwlist, &path, &profile, &version)) return -1;
    if (table_busy(self)) return -1;
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    char err[512] = "";
    TABLE_BEGIN
    self->set = w5set_open_at(path, profile, version, err, sizeof err);
    TABLE_END
    if (!self->set) { set_vcol_err(err); return -1; }
    return 0;
}

static PyObject *table_close(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (table_busy(self)) return NULL;
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    Py_RETURN_NONE;
}

static PyObject *table_enter(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    Py_INCREF(self);
    return (PyObject *)self;
}

static PyObject *table_exit(PyVcolTable *self, PyObject *Py_UNUSED(args)) {
    if (table_busy(self)) return NULL;
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    Py_RETURN_FALSE;
}

static Py_ssize_t table_len(PyVcolTable *self) {
    if (ensure_open(self)) return -1;
    return (Py_ssize_t)w5set_rows(self->set);
}

static PyObject *table_get_rows(PyVcolTable *self, void *Py_UNUSED(closure)) {
    if (ensure_open(self)) return NULL;
    return PyLong_FromUnsignedLongLong(w5set_rows(self->set));
}

static PyObject *table_get_ncols(PyVcolTable *self, void *Py_UNUSED(closure)) {
    if (ensure_open(self)) return NULL;
    return PyLong_FromUnsignedLong(w5set_ncols(self->set));
}

static PyObject *table_columns(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    uint32_t nc = w5set_ncols(self->set);
    PyObject *out = PyList_New((Py_ssize_t)nc);
    if (!out) return NULL;
    for (uint32_t c = 0; c < nc; c++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(self->set, c, &nl);
        PyObject *s = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        if (!s) { Py_DECREF(out); return NULL; }
        PyList_SET_ITEM(out, (Py_ssize_t)c, s);
    }
    return out;
}

static PyObject *table_schema(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    uint32_t nc = w5set_ncols(self->set);
    PyObject *out = PyDict_New();
    if (!out) return NULL;
    for (uint32_t c = 0; c < nc; c++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(self->set, c, &nl);
        PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        PyObject *v = PyUnicode_FromString(w5r_type_name(w5set_col_dtype(self->set, c)));
        if (!k || !v) { Py_XDECREF(k); Py_XDECREF(v); Py_DECREF(out); return NULL; }
        PyDict_SetItem(out, k, v);
        Py_DECREF(k);
        Py_DECREF(v);
    }
    return out;
}

/* forms() -> {column: what its type consists of, as JSON}, for structs, enums, bytes, complex numbers and fractions */
static PyObject *table_forms(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    PyObject *out = PyDict_New();
    for (uint32_t c = 0; out && c < w5set_ncols(self->set); c++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(self->set, c, &nl);
        char *t = w5set_form(self->set, c);
        if (!t) continue;
        PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl), *v = k ? PyUnicode_FromString(t) : NULL;
        free(t);
        if (!v || PyDict_SetItem(out, k, v)) Py_CLEAR(out);
        Py_XDECREF(k); Py_XDECREF(v);
    }
    return out;
}

static PyObject *table_read_column(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "start", "count", NULL};
    PyObject *col_obj = NULL;
    unsigned long long start = 0;
    PyObject *count_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|KO", kwlist, &col_obj, &start, &count_obj)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    uint64_t total = w5set_rows(self->set);
    uint64_t count = (count_obj == Py_None) ? (start <= total ? total - start : 0) : PyLong_AsUnsignedLongLong(count_obj);
    if (PyErr_Occurred()) return NULL;

    W5Val v;
    memset(&v, 0, sizeof v);
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_values(self->set, col, start, count, &v, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = w5val_to_py(&v);
    w5v_free(&v);
    return res;
}

static PyObject *table_read_columns_impl(PyVcolTable *self, PyObject *args, PyObject *kw, int as_dict) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"cols", "start", "count", "threads", NULL};
    PyObject *cols_obj = Py_None;
    unsigned long long start = 0;
    PyObject *count_obj = Py_None;
    int threads = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OKOi", kwlist, &cols_obj, &start, &count_obj, &threads)) return NULL;

    uint32_t nc = 0;
    uint32_t *cids = NULL;
    if (cols_obj == Py_None) {
        nc = w5set_ncols(self->set);
        cids = (uint32_t *)malloc((nc ? nc : 1) * 4);
        if (!cids) return PyErr_NoMemory();
        for (uint32_t i = 0; i < nc; i++) cids[i] = i;
    } else {
        PyObject *seq = PySequence_Fast(cols_obj, "cols must be a sequence");
        if (!seq) return NULL;
        nc = (uint32_t)PySequence_Fast_GET_SIZE(seq);
        cids = (uint32_t *)malloc((nc ? nc : 1) * 4);
        if (!cids) { Py_DECREF(seq); return PyErr_NoMemory(); }
        for (uint32_t i = 0; i < nc; i++) {
            if (resolve_col(self->set, PySequence_Fast_GET_ITEM(seq, (Py_ssize_t)i), &cids[i])) {
                free(cids); Py_DECREF(seq); return NULL;
            }
        }
        Py_DECREF(seq);
    }

    uint64_t total = w5set_rows(self->set);
    uint64_t count = (count_obj == Py_None) ? (start <= total ? total - start : 0) : PyLong_AsUnsignedLongLong(count_obj);
    if (PyErr_Occurred()) { free(cids); return NULL; }

    W5Val *outs = (W5Val *)calloc(nc ? nc : 1, sizeof *outs);
    if (!outs) { free(cids); return PyErr_NoMemory(); }
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_read_columns(self->set, cids, nc, start, count, threads, outs, err, sizeof err);
    TABLE_END
    if (rc) {
        free(outs); free(cids);
        set_vcol_err(err);
        return NULL;
    }

    PyObject *res = as_dict ? PyDict_New() : PyList_New((Py_ssize_t)nc);
    if (!res) {
        for (uint32_t i = 0; i < nc; i++) w5v_free(&outs[i]);
        free(outs); free(cids);
        return NULL;
    }
    for (uint32_t i = 0; i < nc; i++) {
        PyObject *pv = w5val_to_py(&outs[i]);
        w5v_free(&outs[i]);
        if (!pv) { Py_DECREF(res); free(outs); free(cids); return NULL; }
        if (as_dict) {
            uint32_t nl = 0;
            const uint8_t *nm = w5set_col_name(self->set, cids[i], &nl);
            PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
            if (!k) { Py_DECREF(pv); Py_DECREF(res); free(outs); free(cids); return NULL; }
            PyDict_SetItem(res, k, pv);
            Py_DECREF(k);
            Py_DECREF(pv);
        } else {
            PyList_SET_ITEM(res, (Py_ssize_t)i, pv);
        }
    }
    free(outs);
    free(cids);
    return res;
}

static PyObject *table_read_columns(PyVcolTable *self, PyObject *args, PyObject *kw) {
    return table_read_columns_impl(self, args, kw, 0);
}

static PyObject *table_read_dict(PyVcolTable *self, PyObject *args, PyObject *kw) {
    return table_read_columns_impl(self, args, kw, 1);
}

/* what is searched for, as the text that w5set_find takes: a text itself, or a number, truth, date .. written out. A new reference */
static PyObject *find_text(PyObject *v) {
    if (PyUnicode_Check(v)) return Py_NewRef(v);
    if (PyBool_Check(v)) return PyUnicode_FromString(v == Py_True ? "true" : "false");
    if (v == Py_None || PyBytes_Check(v) || PyByteArray_Check(v)) return PyErr_Format(PyExc_TypeError, "find takes a text, a number, a truth or a date, not %.100s", Py_TYPE(v)->tp_name);
    return PyObject_Str(v);
}
static PyObject *table_find(PyVcolTable *self, PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"col", "low", "high", NULL};
    PyObject *col_obj = NULL, *low_obj = NULL, *high_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO|O", kwlist, &col_obj, &low_obj, &high_obj)) return NULL;
    uint32_t col = 0;
    if (high_obj == Py_None) high_obj = low_obj;
    Py_ssize_t ll = 0, hl = 0;
    PyObject *lt = find_text(low_obj), *ht = lt ? find_text(high_obj) : NULL;
    const char *lp = ht ? PyUnicode_AsUTF8AndSize(lt, &ll) : NULL, *hp = lp ? PyUnicode_AsUTF8AndSize(ht, &hl) : NULL;
    if (!hp || ensure_open(self) || resolve_col(self->set, col_obj, &col)) {      /* opened last: a value may bring code of its own that closes the table */
        Py_XDECREF(lt); Py_XDECREF(ht);
        return NULL;
    }
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_find(self->set, col, (const uint8_t *)lp, (uint64_t)ll, (const uint8_t *)hp, (uint64_t)hl, &rows, &n, err, sizeof err);
    TABLE_END
    Py_DECREF(lt); Py_DECREF(ht);
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = u64_arr_to_py(rows, n);
    free(rows);
    return res;
}

/* read_ranges(ranges, cols=None, threads=0) -> a list per column */
static PyObject *table_read_ranges(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *words[] = {"ranges", "cols", "threads", NULL};
    PyObject *ro, *co = Py_None, *res = NULL; int threads = 0; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|Oi", words, &ro, &co, &threads)) return NULL;
    PyObject *rs = PySequence_Fast(ro, "ranges must be a sequence of (start, count)"), *cs = rs && co != Py_None ? PySequence_Fast(co, "cols must be a sequence") : NULL;
    if (!rs || (co != Py_None && !cs)) { Py_XDECREF(rs); return NULL; }
    uint64_t ng = (uint64_t)PySequence_Fast_GET_SIZE(rs);
    uint32_t nc = cs ? (uint32_t)PySequence_Fast_GET_SIZE(cs) : w5set_ncols(self->set);
    W5Range *g = (W5Range *)calloc(ng + 1, sizeof *g); uint32_t *cols = (uint32_t *)calloc(nc + 1, 4); W5Val *v = (W5Val *)calloc(nc + 1, sizeof *v);
    if (!g || !cols || !v) { PyErr_NoMemory(); goto out; }
    for (uint64_t k = 0; k < ng; k++) {
        PyObject *two = PySequence_Tuple(PySequence_Fast_GET_ITEM(rs, (Py_ssize_t)k));
        unsigned long long a = 0, b = 0;
        int ok = two && PyArg_ParseTuple(two, "KK;a range is (start, count)", &a, &b);
        Py_XDECREF(two);
        if (!ok) goto out;
        g[k] = (W5Range){a, b};
    }
    for (uint32_t c = 0; c < nc; c++) { cols[c] = c; if (cs && resolve_col(self->set, PySequence_Fast_GET_ITEM(cs, (Py_ssize_t)c), &cols[c])) goto out; }
    int rc;
    TABLE_BEGIN
    rc = w5set_read_ranges(self->set, cols, nc, g, ng, threads, v, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); goto out; }
    res = PyList_New((Py_ssize_t)nc);
    for (uint32_t c = 0; c < nc; c++) {
        PyObject *x = res ? w5val_to_py(&v[c]) : NULL;
        w5v_free(&v[c]);
        if (!x) Py_CLEAR(res); else PyList_SET_ITEM(res, (Py_ssize_t)c, x);
    }
out:
    free(g); free(cols); free(v); Py_DECREF(rs); Py_XDECREF(cs);
    return res;
}
/* find_many(col, keys) -> the row numbers of every key */
static PyObject *table_find_many(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *words[] = {"col", "keys", NULL};
    PyObject *co, *ko, *res = NULL; uint32_t col = 0; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO", words, &co, &ko) || resolve_col(self->set, co, &col)) return NULL;
    W5Keep keep = {0}; W5In in; W5Val like; uint64_t *rows = NULL, *ends = NULL;
    PyObject *name = PyUnicode_FromString("keys");
    if (!name || parse_one_col(name, ko, &in, &keep)) goto out;
    if (in.kind == W5I_NUMBERS && in.nk == 'i' && in.nw == 8 && !w5set_values(self->set, col, 0, w5set_rows(self->set) ? 1 : 0, &like, err, sizeof err)) {      /* whole numbers for a datetime or a decimal: as the column counts */
        if (like.kind == W5V_DATETIME && !in.valid) { in.kind = W5I_DATETIME; in.unit = like.unit; }
        else if (like.kind == W5V_DECIMAL) { in.kind = W5I_DECIMAL; in.places = like.places; }
        w5v_free(&like);
    }
    if (!(ends = (uint64_t *)malloc(in.rows * 8 + 8))) { PyErr_NoMemory(); goto out; }
    int rc;
    TABLE_BEGIN
    rc = w5set_find_many(self->set, col, &in, &rows, ends, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); goto out; }
    res = PyList_New((Py_ssize_t)in.rows);
    for (uint64_t k = 0; res && k < in.rows; k++) {
        uint64_t a = k ? ends[k - 1] : 0;
        PyObject *x = u64_arr_to_py(rows + a, ends[k] - a);
        if (!x) Py_CLEAR(res); else PyList_SET_ITEM(res, (Py_ssize_t)k, x);
    }
out:
    free(rows); free(ends); w5b_keep_free(&keep); Py_XDECREF(name);
    return res;
}
/* read_array(col, start=0, count=None) -> (type like "<i8", bytearray) of a number column without nulls, else None */
static PyObject *table_read_array(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *words[] = {"col", "start", "count", NULL};
    PyObject *co, *no = Py_None; unsigned long long start = 0; uint32_t col = 0; char err[512] = ""; W5Val v;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|KO", words, &co, &start, &no) || resolve_col(self->set, co, &col)) return NULL;
    uint64_t rows = w5set_rows(self->set), n = start < rows ? rows - start : 0;
    if (no != Py_None) { n = PyLong_AsUnsignedLongLong(no); if (PyErr_Occurred()) return NULL; }
    uint32_t d = w5set_col_dtype(self->set, col);
    if (d >= 0x80) Py_RETURN_NONE;                      /* texts, files and arrays are not read for nothing */
    int rc;
    TABLE_BEGIN
    rc = w5set_values(self->set, col, start, n, &v, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res;
    if (v.kind == W5V_NUMBERS && !v.valid && (v.k == 'i' || v.k == 'u' || v.k == 'f' || v.k == 'b')) {
        char t[8]; snprintf(t, sizeof t, "%c%c%d", v.w == 1 ? '|' : '<', v.k, v.w);
        res = Py_BuildValue("(sN)", t, PyByteArray_FromStringAndSize((const char *)v.data, (Py_ssize_t)(v.rows * (uint64_t)v.w)));
    } else res = Py_NewRef(Py_None);
    w5v_free(&v);
    return res;
}

/* card_ask(col, start=0, count=None) -> {kind, type, unit, places, shape, bytes, may_null, work}: what w5set_card_ask says. shape begins with the rows */
static PyObject *table_card_ask(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *words[] = {"col", "start", "count", NULL};
    PyObject *co, *no = Py_None; unsigned long long start = 0; uint32_t col = 0; char err[512] = ""; W5Card c;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|KO", words, &co, &start, &no) || resolve_col(self->set, co, &col)) return NULL;
    uint64_t rows = w5set_rows(self->set), n = start < rows ? rows - start : 0;
    if (no != Py_None) { n = PyLong_AsUnsignedLongLong(no); if (PyErr_Occurred()) return NULL; }
    if (w5set_card_ask(self->set, col, start, n, &c, err, sizeof err)) { set_vcol_err(err); return NULL; }
    static const char *kinds[] = {"", "number", "datetime", "decimal", "char", "label", "", "array"};
    char t[8]; snprintf(t, sizeof t, "%c%d", c.k, c.w);
    PyObject *shape = PyTuple_New(1 + (Py_ssize_t)c.ndim);
    if (!shape) return NULL;
    for (uint32_t k = 0; k <= c.ndim; k++) {
        PyObject *x = PyLong_FromUnsignedLongLong(k ? c.shape[k - 1] : c.rows);
        if (!x) { Py_DECREF(shape); return NULL; }
        PyTuple_SET_ITEM(shape, (Py_ssize_t)k, x);
    }
    return Py_BuildValue("{s:s,s:s,s:i,s:i,s:N,s:K,s:O,s:K}", "kind", c.kind >= 0 && c.kind <= W5V_ARRAY ? kinds[c.kind] : "", "type", t, "unit", c.unit, "places", c.places, "shape", shape,
                         "bytes", (unsigned long long)c.bytes, "may_null", c.may_null ? Py_True : Py_False, "work", (unsigned long long)c.work_size);
}
/* card_read(col, start, count, to, to_size, mask=0, mask_size=0, work=0, work_size=0) -> number of nulls. Addresses are CUdeviceptr */
static PyObject *table_card_read(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *words[] = {"col", "start", "count", "to", "to_size", "mask", "mask_size", "work", "work_size", NULL};
    PyObject *co; unsigned long long start, n, to, to_size, mask = 0, mask_size = 0, work = 0, work_size = 0; uint32_t col = 0; char err[512] = ""; W5Card c;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OKKKK|KKKK", words, &co, &start, &n, &to, &to_size, &mask, &mask_size, &work, &work_size) || resolve_col(self->set, co, &col)) return NULL;
    int rc;
    TABLE_BEGIN
    rc = w5set_card_ask(self->set, col, start, n, &c, err, sizeof err);
    if (!rc) { c.to = to; c.to_size = to_size; c.mask = mask; c.mask_size = mask_size; c.work = work; c.work_size = work_size; rc = w5set_card_read(self->set, col, start, n, &c, err, sizeof err); }
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(c.nulls);
}

static PyObject *table_doc_find(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "path", "low", "high", NULL};
    PyObject *col_obj = NULL, *low_obj = NULL, *high_obj = Py_None;
    const char *path = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OsO|O", kwlist, &col_obj, &path, &low_obj, &high_obj)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    if (high_obj == Py_None) high_obj = low_obj;
    Py_ssize_t ll = 0, hl = 0;
    const char *lp = PyUnicode_AsUTF8AndSize(low_obj, &ll);
    const char *hp = PyUnicode_AsUTF8AndSize(high_obj, &hl);
    if (!lp || !hp) return NULL;
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_doc_find(self->set, col, path, (const uint8_t *)lp, (uint64_t)ll, (const uint8_t *)hp, (uint64_t)hl, &rows, &n, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = u64_arr_to_py(rows, n);
    free(rows);
    return res;
}

static PyObject *table_url_find_domain(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "domain", "suffix", NULL};
    PyObject *col_obj = NULL;
    const char *domain = NULL, *suffix = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "Os|z", kwlist, &col_obj, &domain, &suffix)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_url_find_domain(self->set, col, domain, suffix, &rows, &n, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = u64_arr_to_py(rows, n);
    free(rows);
    return res;
}

static PyObject *table_phone_find_cc(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "calling_code", NULL};
    PyObject *col_obj = NULL;
    const char *cc = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "Os", kwlist, &col_obj, &cc)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_phone_find_cc(self->set, col, cc, &rows, &n, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = u64_arr_to_py(rows, n);
    free(rows);
    return res;
}

static PyObject *table_field(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "row", "path", NULL};
    PyObject *col_obj = NULL;
    unsigned long long row = 0;
    Py_ssize_t pl = 0;
    const char *path = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OKs#", kwlist, &col_obj, &row, &path, &pl)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_field(self->set, col, row, (const uint8_t *)path, (uint64_t)pl, &out, err, sizeof err);
    TABLE_END
    if (rc < 0) { free(out.p); set_vcol_err(err); return NULL; }
    if (rc == 1) { free(out.p); Py_RETURN_NONE; }
    PyObject *res = PyUnicode_FromStringAndSize((const char *)out.p, (Py_ssize_t)out.n);
    free(out.p);
    return res;
}

static PyObject *table_fields(PyVcolTable *self, PyObject *args) {
    if (ensure_open(self)) return NULL;
    PyObject *col_obj = NULL;
    if (!PyArg_ParseTuple(args, "O", &col_obj)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_fields(self->set, col, &out, err, sizeof err);
    TABLE_END
    if (rc) { free(out.p); set_vcol_err(err); return NULL; }
    PyObject *res = PyUnicode_FromStringAndSize((const char *)out.p, (Py_ssize_t)out.n);
    free(out.p);
    return res;
}

static PyObject *table_raw_yaml(PyVcolTable *self, PyObject *args) {
    if (ensure_open(self)) return NULL;
    PyObject *col_obj = NULL;
    unsigned long long row = 0;
    if (!PyArg_ParseTuple(args, "OK", &col_obj, &row)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_raw_yaml(self->set, col, row, &out, err, sizeof err);
    TABLE_END
    if (rc < 0) { free(out.p); set_vcol_err(err); return NULL; }
    if (rc == 1) { free(out.p); Py_RETURN_NONE; }
    PyObject *res = PyUnicode_FromStringAndSize((const char *)out.p, (Py_ssize_t)out.n);
    free(out.p);
    return res;
}

static PyObject *table_row_of(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "key", "as_int", NULL};
    PyObject *col_obj = NULL, *key_obj = NULL;
    int as_int = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO|p", kwlist, &col_obj, &key_obj, &as_int)) return NULL;
    uint32_t col = 0;
    if (resolve_col(self->set, col_obj, &col)) return NULL;
    int is_int = as_int || (PyLong_Check(key_obj) && !PyBool_Check(key_obj));
    int64_t ikey = 0;
    const char *ks = NULL;
    Py_ssize_t kl = 0;
    if (is_int) {
        if (PyLong_Check(key_obj) && !PyBool_Check(key_obj)) {
            ikey = (int64_t)PyLong_AsLongLong(key_obj);
            if (PyErr_Occurred()) return NULL;
        } else {
            ks = PyUnicode_AsUTF8AndSize(key_obj, &kl);
            if (!ks) return NULL;
            char *end = NULL;
            ikey = (int64_t)strtoll(ks, &end, 10);
            if (!end || end == ks || *end) {
                PyErr_SetString(PyExc_ValueError, "as_int key must be an integer");
                return NULL;
            }
        }
    } else {
        ks = PyUnicode_AsUTF8AndSize(key_obj, &kl);
        if (!ks) return NULL;
    }
    char err[512] = "";
    int64_t row;
    TABLE_BEGIN
    row = w5set_row_of(self->set, col, is_int, (const uint8_t *)ks, (uint64_t)kl, ikey, err, sizeof err);
    TABLE_END
    if (row == -2) { set_vcol_err(err); return NULL; }
    if (row < 0) Py_RETURN_NONE;
    return PyLong_FromLongLong(row);
}

/* a node or an edge by the id it has for its owner (SPEC 19.20) */
static int node_question(PyVcolTable *self, PyObject *col_obj, PyObject *id_obj, uint32_t *col, W5Id *id) {
    Py_ssize_t n = 0;
    memset(id, 0, sizeof *id);
    if (resolve_col(self->set, col_obj, col)) return -1;
    if (PyUnicode_Check(id_obj)) { id->text = (const uint8_t *)PyUnicode_AsUTF8AndSize(id_obj, &n); id->len = (uint64_t)n; return id->text ? 0 : -1; }
    if (!PyLong_Check(id_obj) || PyBool_Check(id_obj)) { PyErr_SetString(PyExc_TypeError, "an id is a whole number or a text"); return -1; }
    int over = 0;
    id->number = (int64_t)PyLong_AsLongLongAndOverflow(id_obj, &over);
    if (over > 0) { id->number = (int64_t)PyLong_AsUnsignedLongLong(id_obj); over = PyErr_Occurred() != NULL; PyErr_Clear(); }
    if (over) PyErr_SetString(PyExc_ValueError, "an id has 64 bits");
    return PyErr_Occurred() ? -1 : 0;
}
static PyObject *table_find_node(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "row", "id", "edges", NULL};
    PyObject *col_obj, *id_obj;
    unsigned long long row;
    int edges = 0;
    uint32_t col;
    W5Id id;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OKO|p", kwlist, &col_obj, &row, &id_obj, &edges) || node_question(self, col_obj, id_obj, &col, &id)) return NULL;
    char err[512] = "";
    int64_t got;
    TABLE_BEGIN
    got = w5set_node(self->set, col, row, edges, &id, err, sizeof err);
    TABLE_END
    if (got == -2) { set_vcol_err(err); return NULL; }
    if (got < 0) Py_RETURN_NONE;
    return PyLong_FromLongLong(got);
}
static PyObject *table_find_nodes(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "id", "edges", NULL};
    PyObject *col_obj, *id_obj;
    int edges = 0, rc;
    uint32_t col;
    W5Id id;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO|p", kwlist, &col_obj, &id_obj, &edges) || node_question(self, col_obj, id_obj, &col, &id)) return NULL;
    char err[512] = "";
    uint64_t *rows, *nodes, n;
    TABLE_BEGIN
    rc = w5set_nodes(self->set, col, edges, &id, &rows, &nodes, &n, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *o = PyList_New((Py_ssize_t)n);
    for (uint64_t k = 0; o && k < n; k++) {
        PyObject *t = Py_BuildValue("(KK)", (unsigned long long)rows[k], (unsigned long long)nodes[k]);
        if (!t) Py_CLEAR(o); else PyList_SET_ITEM(o, (Py_ssize_t)k, t);
    }
    free(rows); free(nodes);
    return o;
}

static PyObject *table_history(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    W5R *r = w5set_file(self->set, 0, NULL);
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5r_history(r, &out, err, sizeof err);
    TABLE_END
    if (rc) { free(out.p); set_vcol_err(err); return NULL; }
    PyObject *res = PyUnicode_FromStringAndSize((const char *)out.p, (Py_ssize_t)out.n);
    free(out.p);
    return res;
}

static PyObject *table_verify(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    char err[512] = "";
    int rc;
    TABLE_BEGIN
    rc = w5set_verify(self->set, err, sizeof err);
    TABLE_END
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_TRUE;
}

static PyObject *table_dump_impl(PyVcolTable *self, PyObject *args, PyObject *kw, int jsonl) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"path", "columns", "limit", "row_id", "escape", NULL};
    const char *path = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    int row_id = 0, escape = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OLpp", kwlist, &path, &cols_obj, &limit, &row_id, &escape)) return NULL;

    uint32_t nc = 0;
    char **cnames = NULL;
    if (cols_obj != Py_None) {
        PyObject *seq = PySequence_Fast(cols_obj, "columns must be a sequence of str");
        if (!seq) return NULL;
        nc = (uint32_t)PySequence_Fast_GET_SIZE(seq);
        cnames = (char **)calloc(nc ? nc : 1, sizeof(char *));
        if (!cnames) { Py_DECREF(seq); return PyErr_NoMemory(); }
        for (uint32_t i = 0; i < nc; i++) {
            const char *s = PyUnicode_AsUTF8(PySequence_Fast_GET_ITEM(seq, (Py_ssize_t)i));
            if (!s) { for (uint32_t z = 0; z < i; z++) free(cnames[z]); free(cnames); Py_DECREF(seq); return NULL; }
            cnames[i] = v9_strdup(s);
        }
        Py_DECREF(seq);
    }

    char err[512] = "";
    if (vcol_name_free(path, err, sizeof err)) {
        if (cnames) { for (uint32_t i = 0; i < nc; i++) free(cnames[i]); free(cnames); }
        set_vcol_err(err); return NULL;
    }
    FILE *fp = v9_fopen(path, "wb");
    if (!fp) {
        if (cnames) { for (uint32_t i = 0; i < nc; i++) free(cnames[i]); free(cnames); }
        PyErr_SetFromErrnoWithFilename(PyExc_OSError, path);
        return NULL;
    }
    int rc;
    TABLE_BEGIN
    rc = w5_dump(self->set, (const char *const *)cnames, nc, NULL, 0, (int64_t)limit, jsonl, row_id, escape, fp, err, sizeof err);
    if (fclose(fp) != 0 && !rc) rc = -1;
    TABLE_END
    if (cnames) { for (uint32_t i = 0; i < nc; i++) free(cnames[i]); free(cnames); }
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *table_to_csv(PyVcolTable *self, PyObject *args, PyObject *kw) {
    return table_dump_impl(self, args, kw, 0);
}

static PyObject *table_to_jsonl(PyVcolTable *self, PyObject *args, PyObject *kw) {
    return table_dump_impl(self, args, kw, 1);
}

static PyGetSetDef PyVcolTable_getset[] = {
    {"rows", (getter)table_get_rows, NULL, "Total row count", NULL},
    {"ncols", (getter)table_get_ncols, NULL, "Total column count", NULL},
    {NULL}
};

static PyObject *table_version(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) { return ensure_open(self) ? NULL : PyLong_FromUnsignedLongLong(w5set_version(self->set)); }
static PyObject *table_row_ids(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    uint64_t n = w5set_rows(self->set), *a = (uint64_t *)malloc((size_t)n * 8 + 8);
    char err[256] = "";
    if (!a) return PyErr_NoMemory();
    int rc = w5set_row_ids(self->set, 0, n, a, err, sizeof err);
    PyObject *o = rc ? NULL : u64_arr_to_py(a, n);
    if (rc) set_vcol_err(err);
    free(a);
    return o;
}
static PyObject *table_kept(PyVcolTable *self, PyObject *args) {
    PyObject *c; uint32_t col;
    if (ensure_open(self) || !PyArg_ParseTuple(args, "O", &c) || resolve_col(self->set, c, &col)) return NULL;
    uint64_t n = w5set_rows(self->set);
    uint8_t *a = (uint8_t *)malloc((size_t)n + 1);
    char err[256] = "";
    if (!a) return PyErr_NoMemory();
    if (w5set_kept(self->set, col, 0, n, a, err, sizeof err)) { free(a); set_vcol_err(err); return NULL; }
    PyObject *l = PyList_New((Py_ssize_t)n);
    for (uint64_t k = 0; l && k < n; k++) PyList_SET_ITEM(l, (Py_ssize_t)k, PyBool_FromLong(a[k]));
    free(a);
    return l;
}
static PyMethodDef PyVcolTable_methods[] = {
    {"version", (PyCFunction)table_version, METH_NOARGS, "The version shown, 0 for the current table."},
    {"row_ids", (PyCFunction)table_row_ids, METH_NOARGS, "Row ids: given once and kept while the row lives."},
    {"kept", (PyCFunction)table_kept, METH_VARARGS, "For an older version: per row whether the value of a column was kept."},
    {"close", (PyCFunction)table_close, METH_NOARGS, "Close the table."},
    {"__enter__", (PyCFunction)table_enter, METH_NOARGS, "Enter context manager."},
    {"__exit__", (PyCFunction)table_exit, METH_VARARGS, "Exit context manager."},
    {"columns", (PyCFunction)table_columns, METH_NOARGS, "Return list of column names."},
    {"schema", (PyCFunction)table_schema, METH_NOARGS, "Return dict of column name -> type name."},
    {"forms", (PyCFunction)table_forms, METH_NOARGS, "forms() -> {column: JSON}: what structs, enums, bytes, complex numbers and fractions consist of."},
    {"read_column", (PyCFunction)table_read_column, METH_VARARGS | METH_KEYWORDS, "Read one column slice into a list."},
    {"read_columns", (PyCFunction)table_read_columns, METH_VARARGS | METH_KEYWORDS, "Read multiple columns in parallel into a list of lists."},
    {"read_ranges", (PyCFunction)table_read_ranges, METH_VARARGS | METH_KEYWORDS, "Read many (start, count) ranges of rows in one call: a list per column."},
    {"find_many", (PyCFunction)table_find_many, METH_VARARGS | METH_KEYWORDS, "The rows of many keys, found in one pass: a list of row numbers per key."},
    {"read_array", (PyCFunction)table_read_array, METH_VARARGS | METH_KEYWORDS, "(type, bytearray) of a number column without nulls, else None."},
    {"card_ask", (PyCFunction)table_card_ask, METH_VARARGS | METH_KEYWORDS, "What a column needs in the memory of a graphics card."},
    {"card_read", (PyCFunction)table_card_read, METH_VARARGS | METH_KEYWORDS, "Read a column into memory of a graphics card that the caller has taken -> number of nulls."},
    {"read_dict", (PyCFunction)table_read_dict, METH_VARARGS | METH_KEYWORDS, "Read multiple columns in parallel into a dict of name -> list."},
    {"find", (PyCFunction)table_find, METH_VARARGS | METH_KEYWORDS, "Find row indices where col in [low, high]."},
    {"doc_find", (PyCFunction)table_doc_find, METH_VARARGS | METH_KEYWORDS, "Predicate pushdown on a JSON/YAML document path."},
    {"url_find_domain", (PyCFunction)table_url_find_domain, METH_VARARGS | METH_KEYWORDS, "Lookup URL/email rows by domain (and optional suffix)."},
    {"phone_find_cc", (PyCFunction)table_phone_find_cc, METH_VARARGS | METH_KEYWORDS, "Lookup phone rows by calling code digits."},
    {"field", (PyCFunction)table_field, METH_VARARGS | METH_KEYWORDS, "Extract one JSON field by dotted path for a row."},
    {"fields", (PyCFunction)table_fields, METH_VARARGS, "Return JSON object describing paths and types of a document column."},
    {"raw_yaml", (PyCFunction)table_raw_yaml, METH_VARARGS, "Retrieve verbatim YAML bytes from vcol.rawyaml sidecar."},
    {"find_node", (PyCFunction)table_find_node, METH_VARARGS | METH_KEYWORDS, "The number of the node (or edge) of one row that has this id, or None."},
    {"find_nodes", (PyCFunction)table_find_nodes, METH_VARARGS | METH_KEYWORDS, "All nodes (or edges) with this id, as (row, number)."},
    {"row_of", (PyCFunction)table_row_of, METH_VARARGS | METH_KEYWORDS, "Lookup row index of a key in a hashed document column."},
    {"history", (PyCFunction)table_history, METH_NOARGS, "Return JSON schema history."},
    {"verify", (PyCFunction)table_verify, METH_NOARGS, "Verify every hash, chunk, and column."},
    {"to_csv", (PyCFunction)table_to_csv, METH_VARARGS | METH_KEYWORDS, "Export table to CSV."},
    {"to_jsonl", (PyCFunction)table_to_jsonl, METH_VARARGS | METH_KEYWORDS, "Export table to JSON Lines."},
    {NULL}
};

static PySequenceMethods PyVcolTable_seq = {
    .sq_length = (lenfunc)table_len,
};

static PyTypeObject PyVcolTableType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "_vcol.Table",
    .tp_basicsize = sizeof(PyVcolTable),
    .tp_dealloc = (destructor)PyVcolTable_dealloc,
    .tp_as_sequence = &PyVcolTable_seq,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_doc = "Open .vcol file or container table.",
    .tp_methods = PyVcolTable_methods,
    .tp_getset = PyVcolTable_getset,
    .tp_init = (initproc)PyVcolTable_init,
    .tp_new = PyType_GenericNew,
};

/* ---------------------------------------------------------------- save / load / multi-format conversions */

static int parse_col_names(PyObject *cols_obj, char ***out_names, uint32_t *out_n) {
    *out_names = NULL; *out_n = 0;
    if (!cols_obj || cols_obj == Py_None) return 0;
    PyObject *seq = PySequence_Fast(cols_obj, "columns must be a sequence of str");
    if (!seq) return -1;
    uint32_t nc = (uint32_t)PySequence_Fast_GET_SIZE(seq);
    char **arr = (char **)calloc(nc ? nc : 1, sizeof(char *));
    if (!arr) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    for (uint32_t i = 0; i < nc; i++) {
        const char *s = PyUnicode_AsUTF8(PySequence_Fast_GET_ITEM(seq, (Py_ssize_t)i));
        if (!s) {
            for (uint32_t z = 0; z < i; z++) free(arr[z]);
            free(arr); Py_DECREF(seq); return -1;
        }
        arr[i] = v9_strdup(s);
    }
    Py_DECREF(seq);
    *out_names = arr;
    *out_n = nc;
    return 0;
}
static void free_col_names(char **arr, uint32_t nc) {
    if (!arr) return;
    for (uint32_t i = 0; i < nc; i++) free(arr[i]);
    free(arr);
}

static int resolve_col_ids(W5Many *s, PyObject *cols_obj, uint32_t **out_ids, uint32_t *out_n) {
    if (!cols_obj || cols_obj == Py_None) {
        uint32_t nc = w5set_ncols(s);
        uint32_t *ids = (uint32_t *)malloc((nc ? nc : 1) * 4);
        if (!ids) { PyErr_NoMemory(); return -1; }
        for (uint32_t i = 0; i < nc; i++) ids[i] = i;
        *out_ids = ids; *out_n = nc;
        return 0;
    }
    PyObject *seq = PySequence_Fast(cols_obj, "columns must be a sequence");
    if (!seq) return -1;
    uint32_t nc = (uint32_t)PySequence_Fast_GET_SIZE(seq);
    uint32_t *ids = (uint32_t *)malloc((nc ? nc : 1) * 4);
    if (!ids) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    for (uint32_t i = 0; i < nc; i++) {
        if (resolve_col(s, PySequence_Fast_GET_ITEM(seq, (Py_ssize_t)i), &ids[i])) {
            free(ids); Py_DECREF(seq); return -1;
        }
    }
    Py_DECREF(seq);
    *out_ids = ids; *out_n = nc;
    return 0;
}

static PyObject *py_save(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "columns", "options", NULL};
    const char *path = NULL;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &cols_obj, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    if (py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        w5b_keep_free(&keep); free_write_opts(&wo); return NULL;
    }
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_write(path, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_load(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "cols", "start", "count", "threads", "profile", NULL};
    const char *path = NULL;
    PyObject *cols_obj = Py_None, *count_obj = Py_None;
    unsigned long long start = 0;
    int threads = 0, profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OKOii", kwlist, &path, &cols_obj, &start, &count_obj, &threads, &profile)) return NULL;

    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(path, profile, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }

    uint32_t nc = 0, *cids = NULL;
    if (resolve_col_ids(s, cols_obj, &cids, &nc)) { w5set_close(s); return NULL; }
    uint64_t total = w5set_rows(s);
    uint64_t count = (count_obj == Py_None) ? (start <= total ? total - start : 0) : PyLong_AsUnsignedLongLong(count_obj);
    if (PyErr_Occurred()) { free(cids); w5set_close(s); return NULL; }

    W5Val *outs = (W5Val *)calloc(nc ? nc : 1, sizeof *outs);
    if (!outs) { free(cids); w5set_close(s); return PyErr_NoMemory(); }
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_read_columns(s, cids, nc, start, count, threads, outs, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { free(outs); free(cids); w5set_close(s); set_vcol_err(err); return NULL; }

    PyObject *res = PyDict_New();
    if (!res) {
        for (uint32_t i = 0; i < nc; i++) w5v_free(&outs[i]);
        free(outs); free(cids); w5set_close(s); return NULL;
    }
    for (uint32_t i = 0; i < nc; i++) {
        PyObject *pv = w5val_to_py(&outs[i]);
        w5v_free(&outs[i]);
        if (!pv) { Py_DECREF(res); free(outs); free(cids); w5set_close(s); return NULL; }
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, cids[i], &nl);
        PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        if (!k) { Py_DECREF(pv); Py_DECREF(res); free(outs); free(cids); w5set_close(s); return NULL; }
        PyDict_SetItem(res, k, pv);
        Py_DECREF(k);
        Py_DECREF(pv);
    }
    free(outs); free(cids);
    w5set_close(s);
    return res;
}

static PyObject *py_copy_to(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    char err[512] = "";
    int rc = -1;
    W5Keep keep = {0};
    Py_BEGIN_ALLOW_THREADS
    W5Many *s = w5set_open(src, 2, err, sizeof err);
    if (s) {
        uint32_t nc = w5set_ncols(s);
        W5In *in = (W5In *)calloc(nc ? nc : 1, sizeof *in);
        if (in) {
            rc = 0;
            for (uint32_t c = 0; c < nc && !rc; c++) rc = w5_column_in(s, c, &in[c], &keep, err, sizeof err);
            if (!rc) rc = w5_write(dst, in, nc, &wo.w, err, sizeof err);
            free(in);
        }
        w5set_close(s);
    }
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static int dump_vcol_to_file(const char *src, const char *dst, PyObject *cols_obj, long long limit, int jsonl, int row_id, int escape, char *err, size_t errlen) {
    uint32_t nc = 0;
    char **cnames = NULL;
    if (parse_col_names(cols_obj, &cnames, &nc)) return -2;
    int rc = -1;
    Py_BEGIN_ALLOW_THREADS
    W5Many *s = w5set_open(src, 2, err, errlen);
    if (s) {
        FILE *fp = vcol_name_free(dst, err, errlen) ? NULL : v9_fopen(dst, "wb");
        if (!fp) { if (!*err) snprintf(err, errlen, "cannot open '%s' for writing", dst); }
        else {
            rc = w5_dump(s, (const char *const *)cnames, nc, NULL, 0, (int64_t)limit, jsonl, row_id, escape, fp, err, errlen);
            if (fclose(fp) != 0 && !rc) { snprintf(err, errlen, "error closing '%s'", dst); rc = -1; }
        }
        w5set_close(s);
    }
    Py_END_ALLOW_THREADS
    free_col_names(cnames, nc);
    return rc;
}

static PyObject *py_to_csv(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", "row_id", "escape", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    int row_id = 0, escape = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OLpp", kwlist, &src, &dst, &cols_obj, &limit, &row_id, &escape)) return NULL;
    char err[512] = "";
    int rc = dump_vcol_to_file(src, dst, cols_obj, limit, 0, row_id, escape, err, sizeof err);
    if (rc == -2) return NULL;
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_to_jsonl(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", "row_id", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    int row_id = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OLp", kwlist, &src, &dst, &cols_obj, &limit, &row_id)) return NULL;
    char err[512] = "";
    int rc = dump_vcol_to_file(src, dst, cols_obj, limit, 1, row_id, 0, err, sizeof err);
    if (rc == -2) return NULL;
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

/* ---- pure-C TSV reader & writer */

static int parse_int_exact(const char *s, size_t n, int64_t *out) {
    if (!n) return 0;
    size_t i = 0;
    int neg = 0;
    if (s[0] == '-') { neg = 1; i = 1; }
    else if (s[0] == '+') i = 1;
    if (i >= n) return 0;
    uint64_t v = 0;
    for (; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (v > (UINT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
    }
    if (!neg && v > (uint64_t)INT64_MAX) return 0;
    if (neg && v > (uint64_t)INT64_MAX + 1u) return 0;
    *out = neg ? (int64_t)(0u - v) : (int64_t)v;
    return 1;
}

static int parse_double_exact(const char *s, size_t n, double *out) {
    if (!n || n > 63) return 0;
    char buf[64], *end = NULL;
    memcpy(buf, s, n); buf[n] = 0;
    double v = strtod(buf, &end);
    if (end != buf + n) return 0;
    *out = v;
    return 1;
}

static int write_w5_from_string_grid(const char *dst, char **headers, uint32_t ncols,
                                     char ***cells, uint64_t nrows, const W5Write *w,
                                     char *err, size_t errlen) {
    W5Keep keep = {0};
    W5In *in = (W5In *)keep_alloc(&keep, (size_t)(ncols ? ncols : 1) * sizeof *in);
    for (uint32_t c = 0; c < ncols; c++) {
        in[c].name = (const uint8_t *)headers[c];
        in[c].name_len = (uint32_t)strlen(headers[c]);
        in[c].rows = nrows;
        int has_bool = 0, has_int = 0, has_float = 0, has_str = 0, has_null = 0;
        for (uint64_t r = 0; r < nrows; r++) {
            const char *s = cells[c][r];
            size_t sl = s ? strlen(s) : 0;
            if (!sl) { has_null = 1; continue; }
            if (!strcmp(s, "true") || !strcmp(s, "false") || !strcmp(s, "True") || !strcmp(s, "False")) has_bool = 1;
            else {
                int64_t iv; double dv;
                if (parse_int_exact(s, sl, &iv)) has_int = 1;
                else if (parse_double_exact(s, sl, &dv)) has_float = 1;
                else has_str = 1;
            }
        }
        uint8_t *valid = NULL;
        if (has_null) {
            valid = (uint8_t *)keep_alloc(&keep, (size_t)(nrows ? nrows : 1));
            for (uint64_t r = 0; r < nrows; r++) valid[r] = (cells[c][r] && cells[c][r][0]) ? 1 : 0;
            in[c].valid = valid;
        }
        if (has_str || (has_bool && (has_int || has_float)) || (!has_bool && !has_int && !has_float)) {
            uint64_t *ends = (uint64_t *)keep_alloc(&keep, (size_t)(nrows ? nrows : 1) * 8);
            uint64_t total = 0;
            for (uint64_t r = 0; r < nrows; r++) { total += (cells[c][r] ? strlen(cells[c][r]) : 0); ends[r] = total; }
            uint8_t *buf = (uint8_t *)keep_alloc(&keep, (size_t)(total + 1));
            uint64_t pos = 0;
            for (uint64_t r = 0; r < nrows; r++) {
                size_t sl = cells[c][r] ? strlen(cells[c][r]) : 0;
                if (sl) memcpy(buf + pos, cells[c][r], sl);
                pos += sl;
            }
            in[c].kind = W5I_TEXT; in[c].bytes = buf; in[c].ends = ends;
        } else if (has_float) {
            double *vals = (double *)keep_alloc(&keep, (size_t)(nrows ? nrows : 1) * 8);
            for (uint64_t r = 0; r < nrows; r++) {
                if (cells[c][r] && cells[c][r][0]) parse_double_exact(cells[c][r], strlen(cells[c][r]), &vals[r]);
            }
            in[c].kind = W5I_NUMBERS; in[c].nk = 'f'; in[c].nw = 8; in[c].values = vals;
        } else if (has_int) {
            int64_t *vals = (int64_t *)keep_alloc(&keep, (size_t)(nrows ? nrows : 1) * 8);
            for (uint64_t r = 0; r < nrows; r++) {
                if (cells[c][r] && cells[c][r][0]) parse_int_exact(cells[c][r], strlen(cells[c][r]), &vals[r]);
            }
            in[c].kind = W5I_NUMBERS; in[c].nk = 'i'; in[c].nw = 8; in[c].values = vals;
        } else {
            uint8_t *vals = (uint8_t *)keep_alloc(&keep, (size_t)(nrows ? nrows : 1));
            for (uint64_t r = 0; r < nrows; r++) {
                if (cells[c][r] && (!strcmp(cells[c][r], "true") || !strcmp(cells[c][r], "True"))) vals[r] = 1;
            }
            in[c].kind = W5I_NUMBERS; in[c].nk = 'b'; in[c].nw = 1; in[c].values = vals;
        }
    }
    int rc = w5_write(dst, in, ncols, w, err, errlen);
    w5b_keep_free(&keep);
    return rc;
}

static char *read_line_dyn(FILE *fp, size_t *out_len) {
    size_t cap = 256, n = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    int ch;
    while ((ch = fgetc(fp)) != EOF) {
        if (n + 2 > cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        buf[n++] = (char)ch;
        if (ch == '\n') break;
    }
    if (n == 0 && ch == EOF) { free(buf); return NULL; }
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) n--;
    buf[n] = 0;
    if (out_len) *out_len = n;
    return buf;
}

static PyObject *py_from_tsv(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;

    FILE *fp = v9_fopen(src, "rb");
    if (!fp) { free_write_opts(&wo); PyErr_SetFromErrnoWithFilename(PyExc_OSError, src); return NULL; }

    size_t hlen = 0;
    char *hline = read_line_dyn(fp, &hlen);
    if (!hline) { fclose(fp); free_write_opts(&wo); set_vcol_err("empty TSV file"); return NULL; }

    uint32_t ncols = 1;
    for (size_t i = 0; i < hlen; i++) if (hline[i] == '\t') ncols++;
    char **headers = (char **)calloc(ncols, sizeof(char *));
    {
        size_t st = 0; uint32_t c = 0;
        for (size_t i = 0; i <= hlen; i++) {
            if (i == hlen || hline[i] == '\t') {
                size_t l = i - st;
                headers[c] = (char *)malloc(l + 1);
                if (l) memcpy(headers[c], hline + st, l);
                headers[c][l] = 0;
                c++; st = i + 1;
            }
        }
    }
    free(hline);

    char ***cells = (char ***)calloc(ncols, sizeof(char **));
    uint64_t nrows = 0, cap = 64;
    for (uint32_t c = 0; c < ncols; c++) cells[c] = (char **)calloc(cap, sizeof(char *));

    char *line = NULL; size_t ll = 0;
    while ((line = read_line_dyn(fp, &ll)) != NULL) {
        if (nrows == cap) {
            cap *= 2;
            for (uint32_t c = 0; c < ncols; c++) cells[c] = (char **)realloc(cells[c], cap * sizeof(char *));
        }
        size_t st = 0; uint32_t c = 0;
        for (size_t i = 0; i <= ll && c < ncols; i++) {
            if (i == ll || line[i] == '\t') {
                size_t l = i - st;
                char *s = (char *)malloc(l + 1);
                if (l) memcpy(s, line + st, l);
                s[l] = 0;
                cells[c][nrows] = s;
                c++; st = i + 1;
            }
        }
        while (c < ncols) cells[c++][nrows] = v9_strdup("");
        free(line);
        nrows++;
    }
    fclose(fp);

    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = write_w5_from_string_grid(dst, headers, ncols, cells, nrows, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    for (uint32_t c = 0; c < ncols; c++) {
        for (uint64_t r = 0; r < nrows; r++) free(cells[c][r]);
        free(cells[c]); free(headers[c]);
    }
    free(cells); free(headers); free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static void fputs_tsv_val(FILE *fp, const W5Val *v, uint64_t r, int escape) {
    if (v->valid && !v->valid[r]) return;
    if (v->kind == W5V_BYTES && (v->dtype == W5T_BYTE || v->dtype == W5T_BYTES)) { WJBuf h = {0}; w5v_hex(v, r, &h); if (h.n) fwrite(h.p, 1, (size_t)h.n, fp); free(h.p); return; }
    if (v->kind == W5V_BYTES) {
        uint64_t a = r ? v->ends[r - 1] : 0, len = v->ends[r] - a;
        const uint8_t *p = v->bytes + a;
        if (escape && len && (p[0] == '=' || p[0] == '+' || p[0] == '-' || p[0] == '@')) fputc('\'', fp);
        for (uint64_t i = 0; i < len; i++) {
            uint8_t ch = p[i];
            if (ch == '\t' || ch == '\n' || ch == '\r') fputc(' ', fp);
            else fputc(ch, fp);
        }
        return;
    }
    WJBuf jb = {0};
    if (!w5v_json(v, r, 0, &jb) && jb.n) {
        if (jb.n >= 2 && jb.p[0] == '"' && jb.p[jb.n - 1] == '"') fwrite(jb.p + 1, 1, jb.n - 2, fp);
        else fwrite(jb.p, 1, jb.n, fp);
    }
    free(jb.p);
}

static PyObject *py_to_tsv(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", "row_id", "escape", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    int row_id = 0, escape = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OLpp", kwlist, &src, &dst, &cols_obj, &limit, &row_id, &escape)) return NULL;

    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(src, 2, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    uint32_t nc = 0, *cids = NULL;
    if (resolve_col_ids(s, cols_obj, &cids, &nc)) { w5set_close(s); return NULL; }
    uint64_t total = w5set_rows(s);
    uint64_t nrows = (limit >= 0 && (uint64_t)limit < total) ? (uint64_t)limit : total;

    if (vcol_name_free(dst, err, sizeof err)) { free(cids); w5set_close(s); set_vcol_err(err); return NULL; }
    FILE *fp = v9_fopen(dst, "wb");
    if (!fp) { free(cids); w5set_close(s); PyErr_SetFromErrnoWithFilename(PyExc_OSError, dst); return NULL; }
    int rc = 0;
    Py_BEGIN_ALLOW_THREADS
    if (row_id) { fputs("_row", fp); if (nc) fputc('\t', fp); }
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, cids[i], &nl);
        if (i) fputc('\t', fp);
        fwrite(nm, 1, nl, fp);
    }
    fputc('\n', fp);
    W5Val *vals = (W5Val *)calloc(nc ? nc : 1, sizeof *vals);
    if (!vals) rc = -1;
    else {
        rc = w5set_read_columns(s, cids, nc, 0, nrows, 0, vals, err, sizeof err);
        if (!rc) {
            for (uint64_t r = 0; r < nrows; r++) {
                if (row_id) { fprintf(fp, "%llu", (unsigned long long)r); if (nc) fputc('\t', fp); }
                for (uint32_t i = 0; i < nc; i++) {
                    if (i) fputc('\t', fp);
                    fputs_tsv_val(fp, &vals[i], r, escape);
                }
                fputc('\n', fp);
            }
        }
        for (uint32_t i = 0; i < nc; i++) w5v_free(&vals[i]);
        free(vals);
    }
    if (fclose(fp) != 0 && !rc) { snprintf(err, sizeof err, "error closing '%s'", dst); rc = -1; }
    Py_END_ALLOW_THREADS
    free(cids);
    w5set_close(s);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

/* ---- JSON array-of-objects / object-of-arrays reader & streaming writer */

static PyObject *py_from_json(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;

    PyObject *json_mod = PyImport_ImportModule("json");
    if (!json_mod) { free_write_opts(&wo); return NULL; }
    PyObject *io_mod = PyImport_ImportModule("io");
    if (!io_mod) { Py_DECREF(json_mod); free_write_opts(&wo); return NULL; }
    PyObject *fp = PyObject_CallMethod(io_mod, "open", "sss", src, "r", "utf-8");
    Py_DECREF(io_mod);
    if (!fp) { Py_DECREF(json_mod); free_write_opts(&wo); return NULL; }
    PyObject *data = PyObject_CallMethod(json_mod, "load", "O", fp);
    PyObject_CallMethod(fp, "close", NULL);
    Py_DECREF(fp);
    Py_DECREF(json_mod);
    if (!data) { free_write_opts(&wo); return NULL; }

    PyObject *col_dict = NULL;
    if (PyDict_Check(data)) {
        col_dict = data;
        Py_INCREF(col_dict);
    } else if (PyList_Check(data)) {
        col_dict = PyDict_New();
        if (!col_dict) { Py_DECREF(data); free_write_opts(&wo); return NULL; }
        Py_ssize_t nrows = PyList_GET_SIZE(data);
        for (Py_ssize_t r = 0; r < nrows; r++) {
            PyObject *row = PyList_GET_ITEM(data, r);
            if (!PyDict_Check(row)) continue;
            PyObject *k, *v; Py_ssize_t pos = 0;
            while (PyDict_Next(row, &pos, &k, &v)) {
                if (!PyDict_Contains(col_dict, k)) {
                    PyObject *lst = PyList_New(nrows);
                    if (!lst) { Py_DECREF(col_dict); Py_DECREF(data); free_write_opts(&wo); return NULL; }
                    for (Py_ssize_t z = 0; z < nrows; z++) { Py_INCREF(Py_None); PyList_SET_ITEM(lst, z, Py_None); }
                    PyDict_SetItem(col_dict, k, lst);
                    Py_DECREF(lst);
                }
            }
            pos = 0;
            while (PyDict_Next(row, &pos, &k, &v)) {
                PyObject *lst = PyDict_GetItem(col_dict, k);
                Py_INCREF(v);
                PyList_SET_ITEM(lst, r, v);
            }
        }
    } else {
        Py_DECREF(data);
        free_write_opts(&wo);
        PyErr_SetString(PyExc_ValueError, "JSON root must be a list of objects or a dict of column lists");
        return NULL;
    }
    Py_DECREF(data);

    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    int prc = py_to_w5in_list(col_dict, &in, &n, &keep);
    Py_DECREF(col_dict);
    if (prc) { w5b_keep_free(&keep); free_write_opts(&wo); return NULL; }

    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_write(dst, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_to_json(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OL", kwlist, &src, &dst, &cols_obj, &limit)) return NULL;

    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(src, 2, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    uint32_t nc = 0, *cids = NULL;
    if (resolve_col_ids(s, cols_obj, &cids, &nc)) { w5set_close(s); return NULL; }
    uint64_t total = w5set_rows(s);
    uint64_t nrows = (limit >= 0 && (uint64_t)limit < total) ? (uint64_t)limit : total;

    if (vcol_name_free(dst, err, sizeof err)) { free(cids); w5set_close(s); set_vcol_err(err); return NULL; }
    FILE *fp = v9_fopen(dst, "wb");
    if (!fp) { free(cids); w5set_close(s); PyErr_SetFromErrnoWithFilename(PyExc_OSError, dst); return NULL; }
    int rc = 0;
    Py_BEGIN_ALLOW_THREADS
    W5Val *vals = (W5Val *)calloc(nc ? nc : 1, sizeof *vals);
    if (!vals) rc = -1;
    else {
        rc = w5set_read_columns(s, cids, nc, 0, nrows, 0, vals, err, sizeof err);
        if (!rc) {
            fputs("[\n", fp);
            for (uint64_t r = 0; r < nrows; r++) {
                if (r) fputs(",\n", fp);
                fputc('{', fp);
                for (uint32_t i = 0; i < nc; i++) {
                    if (i) fputc(',', fp);
                    uint32_t nl = 0;
                    const uint8_t *nm = w5set_col_name(s, cids[i], &nl);
                    fputc('"', fp);
                    for (uint32_t j = 0; j < nl; j++) {
                        uint8_t ch = nm[j];
                        if (ch == '"' || ch == '\\') { fputc('\\', fp); fputc(ch, fp); }
                        else fputc(ch, fp);
                    }
                    fputs("\":", fp);
                    WJBuf jb = {0};
                    if (!w5v_json(&vals[i], r, 0, &jb) && jb.n) fwrite(jb.p, 1, jb.n, fp);
                    else fputs("null", fp);
                    free(jb.p);
                }
                fputc('}', fp);
            }
            fputs("\n]\n", fp);
        }
        for (uint32_t i = 0; i < nc; i++) w5v_free(&vals[i]);
        free(vals);
    }
    if (fclose(fp) != 0 && !rc) { snprintf(err, sizeof err, "error closing '%s'", dst); rc = -1; }
    Py_END_ALLOW_THREADS
    free(cids);
    w5set_close(s);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

/* ---- pure-C FlatBuffers ("VCFB") reader & writer */

typedef struct { uint8_t *p; size_t n, cap; } FbBuf;
static void fb_grow(FbBuf *b, size_t need) {
    if (b->n + need <= b->cap) return;
    size_t ncap = b->cap ? b->cap * 2 : 1024;
    while (ncap < b->n + need) ncap *= 2;
    b->p = (uint8_t *)realloc(b->p, ncap);
    if (!b->p) abort();
    b->cap = ncap;
}
static void fb_align(FbBuf *b, size_t a) {
    size_t pad = (a - (b->n % a)) % a;
    if (pad) { fb_grow(b, pad); memset(b->p + b->n, 0, pad); b->n += pad; }
}
static void fb_put(FbBuf *b, const void *data, size_t len) {
    if (!len) return;
    fb_grow(b, len);
    memcpy(b->p + b->n, data, len);
    b->n += len;
}
static uint32_t fb_put_u32(FbBuf *b, uint32_t v) { fb_align(b, 4); uint32_t off = (uint32_t)b->n; fb_put(b, &v, 4); return off; }
static uint32_t fb_put_u64(FbBuf *b, uint64_t v) { fb_align(b, 8); uint32_t off = (uint32_t)b->n; fb_put(b, &v, 8); return off; }
static uint32_t fb_put_vec_u8(FbBuf *b, const uint8_t *data, size_t len) {
    fb_align(b, 4);
    uint32_t off = (uint32_t)b->n, n = (uint32_t)len;
    fb_put(b, &n, 4);
    if (len) fb_put(b, data, len);
    fb_align(b, 4);
    return off;
}
static uint32_t fb_put_str(FbBuf *b, const char *s, size_t len) {
    fb_align(b, 4);
    uint32_t off = (uint32_t)b->n, n = (uint32_t)len;
    fb_put(b, &n, 4);
    if (len) fb_put(b, s, len);
    uint8_t z = 0; fb_put(b, &z, 1);
    fb_align(b, 4);
    return off;
}
static uint32_t fb_r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t fb_r64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

/*
 * VCFB wire format (little-endian):
 *   0..3   uoffset32 to root table (always 8)
 *   4..7   file identifier "VCFB"
 *   Root table: [u32 magic="VCFB", u32 ver=1, u64 rows, u32 ncols, u32 col_dir_off]
 *   Column dir: nc entries of u32 offset to Column table:
 *     [u32 name_off, u32 dtype, u32 kind, u8 w, u8 k, u16 res, i32 unit, i32 places,
 *      u32 nlevels, u32 valid_off, u32 data_off, u32 ends_off, u32 bytes_off, u32 lbytes_off, u32 lends_off]
 */
static PyObject *py_to_flatbuffer(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OL", kwlist, &src, &dst, &cols_obj, &limit)) return NULL;

    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(src, 2, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    uint32_t nc = 0, *cids = NULL;
    if (resolve_col_ids(s, cols_obj, &cids, &nc)) { w5set_close(s); return NULL; }
    uint64_t total = w5set_rows(s);
    uint64_t nrows = (limit >= 0 && (uint64_t)limit < total) ? (uint64_t)limit : total;

    int rc = 0;
    FbBuf fb = {0};
    Py_BEGIN_ALLOW_THREADS
    W5Val *vals = (W5Val *)calloc(nc ? nc : 1, sizeof *vals);
    if (!vals) rc = -1;
    else {
        rc = w5set_read_columns(s, cids, nc, 0, nrows, 0, vals, err, sizeof err);
        if (!rc) {
            uint32_t root_off = 8, ver = 1;
            fb_put(&fb, &root_off, 4);
            fb_put(&fb, "VCFB", 4);
            fb_put(&fb, "VCFB", 4);
            fb_put_u32(&fb, ver);
            fb_put_u64(&fb, nrows);
            fb_put_u32(&fb, nc);
            uint32_t dir_slot = fb_put_u32(&fb, 0);
            fb_align(&fb, 4);
            uint32_t dir_off = (uint32_t)fb.n;
            uint32_t *col_offs = (uint32_t *)calloc(nc ? nc : 1, 4);
            for (uint32_t i = 0; i < nc; i++) fb_put_u32(&fb, 0);
            for (uint32_t i = 0; i < nc; i++) {
                W5Val *v = &vals[i];
                uint32_t nl = 0;
                const uint8_t *nm = w5set_col_name(s, cids[i], &nl);
                uint32_t name_off = fb_put_str(&fb, (const char *)nm, nl);
                uint32_t valid_off = v->valid ? fb_put_vec_u8(&fb, v->valid, (size_t)nrows) : 0;
                uint32_t data_off = 0, ends_off = 0, bytes_off = 0, lbytes_off = 0, lends_off = 0;
                if (v->kind == W5V_NUMBERS || v->kind == W5V_DATETIME || v->kind == W5V_DECIMAL || v->kind == W5V_CHAR || v->kind == W5V_LABELS) {
                    size_t dbytes = (size_t)nrows * (size_t)(v->w ? v->w : 1);
                    if (v->data) data_off = fb_put_vec_u8(&fb, v->data, dbytes);
                }
                if (v->kind == W5V_BYTES && v->ends) {
                    uint64_t blen = nrows ? v->ends[nrows - 1] : 0;
                    ends_off = fb_put_vec_u8(&fb, (const uint8_t *)v->ends, (size_t)nrows * 8);
                    bytes_off = fb_put_vec_u8(&fb, v->bytes, (size_t)blen);
                }
                if (v->kind == W5V_LABELS && v->lends) {
                    uint64_t lbl = v->nlevels ? v->lends[v->nlevels - 1] : 0;
                    lends_off = fb_put_vec_u8(&fb, (const uint8_t *)v->lends, (size_t)v->nlevels * 8);
                    lbytes_off = fb_put_vec_u8(&fb, v->lbytes, (size_t)lbl);
                }
                fb_align(&fb, 4);
                col_offs[i] = (uint32_t)fb.n;
                uint32_t dtype = v->dtype, kind = (uint32_t)v->kind, nlvl = v->nlevels;
                uint8_t wb = (uint8_t)v->w, kb = (uint8_t)v->k;
                uint16_t res = 0;
                int32_t unit = v->unit, places = v->places;
                fb_put(&fb, &name_off, 4); fb_put(&fb, &dtype, 4); fb_put(&fb, &kind, 4);
                fb_put(&fb, &wb, 1); fb_put(&fb, &kb, 1); fb_put(&fb, &res, 2);
                fb_put(&fb, &unit, 4); fb_put(&fb, &places, 4); fb_put(&fb, &nlvl, 4);
                fb_put(&fb, &valid_off, 4); fb_put(&fb, &data_off, 4);
                fb_put(&fb, &ends_off, 4); fb_put(&fb, &bytes_off, 4);
                fb_put(&fb, &lbytes_off, 4); fb_put(&fb, &lends_off, 4);
            }
            memcpy(fb.p + dir_slot, &dir_off, 4);
            memcpy(fb.p + dir_off, col_offs, (size_t)nc * 4);
            free(col_offs);
            FILE *fp = vcol_name_free(dst, err, sizeof err) ? NULL : v9_fopen(dst, "wb");
            if (!fp) { if (!*err) snprintf(err, sizeof err, "cannot open '%s'", dst); rc = -1; }
            else {
                if (fwrite(fb.p, 1, fb.n, fp) != fb.n) { snprintf(err, sizeof err, "write error"); rc = -1; }
                if (fclose(fp) != 0 && !rc) { snprintf(err, sizeof err, "close error"); rc = -1; }
            }
        }
        for (uint32_t i = 0; i < nc; i++) w5v_free(&vals[i]);
        free(vals);
    }
    Py_END_ALLOW_THREADS
    free(fb.p); free(cids); w5set_close(s);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_from_flatbuffer(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;

    FILE *fp = v9_fopen(src, "rb");
    if (!fp) { free_write_opts(&wo); PyErr_SetFromErrnoWithFilename(PyExc_OSError, src); return NULL; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 32) { fclose(fp); free_write_opts(&wo); set_vcol_err("truncated FlatBuffer file"); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); free_write_opts(&wo); set_vcol_err("read error"); return NULL;
    }
    fclose(fp);

    uint64_t len = (uint64_t)sz;
    if (memcmp(buf + 4, "VCFB", 4)) { free(buf); free_write_opts(&wo); set_vcol_err("not a VCFB FlatBuffer"); return NULL; }
    uint32_t root = fb_r32(buf);
    if (root + 24 > len || memcmp(buf + root, "VCFB", 4) || fb_r32(buf + root + 4) != 1) {
        free(buf); free_write_opts(&wo); set_vcol_err("invalid VCFB header"); return NULL;
    }
    uint64_t nrows = fb_r64(buf + root + 8);
    uint32_t nc = fb_r32(buf + root + 16);
    uint32_t dir_off = fb_r32(buf + root + 20);
    if (dir_off + (uint64_t)nc * 4 > len) { free(buf); free_write_opts(&wo); set_vcol_err("bad VCFB directory"); return NULL; }

    W5Keep keep = {0};
    W5In *in = (W5In *)keep_alloc(&keep, (size_t)(nc ? nc : 1) * sizeof *in);
    char err[512] = "";
    int bad = 0;
    for (uint32_t i = 0; i < nc && !bad; i++) {
        uint32_t co = fb_r32(buf + dir_off + (size_t)i * 4);
        if (co + 52 > len) { bad = 1; break; }
        const uint8_t *cp = buf + co;
        uint32_t name_off = fb_r32(cp), dtype = fb_r32(cp + 4), kind = fb_r32(cp + 8);
        uint8_t wb = cp[12], kb = cp[13];
        int32_t unit, places; memcpy(&unit, cp + 16, 4); memcpy(&places, cp + 20, 4);
        uint32_t nlvl = fb_r32(cp + 24);
        uint32_t valid_off = fb_r32(cp + 28), data_off = fb_r32(cp + 32);
        uint32_t ends_off = fb_r32(cp + 36), bytes_off = fb_r32(cp + 40);
        uint32_t lbytes_off = fb_r32(cp + 44), lends_off = fb_r32(cp + 48);
        if (name_off + 4 > len) { bad = 1; break; }
        uint32_t nlen = fb_r32(buf + name_off);
        if (name_off + 4 + nlen > len) { bad = 1; break; }
        in[i].name = buf + name_off + 4;
        in[i].name_len = nlen;
        in[i].rows = nrows;
        if (valid_off) {
            if (valid_off + 4 > len || valid_off + 4 + fb_r32(buf + valid_off) > len) { bad = 1; break; }
            in[i].valid = buf + valid_off + 4;
        }
        if (kind == W5V_NUMBERS) {
            if (!data_off || data_off + 4 + nrows * wb > len) { bad = 1; break; }
            in[i].kind = W5I_NUMBERS; in[i].nk = (dtype == 0x30) ? 'b' : (char)kb; in[i].nw = wb; in[i].values = buf + data_off + 4;
        } else if (kind == W5V_DATETIME) {
            if (!data_off || data_off + 4 + nrows * 8 > len) { bad = 1; break; }
            in[i].kind = W5I_DATETIME; in[i].unit = unit; in[i].values = buf + data_off + 4;
        } else if (kind == W5V_DECIMAL) {
            if (!data_off || data_off + 4 + nrows * 8 > len) { bad = 1; break; }
            in[i].kind = W5I_DECIMAL; in[i].places = places; in[i].values = buf + data_off + 4;
        } else if (kind == W5V_CHAR) {
            if (!data_off || data_off + 4 + nrows * 4 > len) { bad = 1; break; }
            in[i].kind = W5I_CHAR; in[i].codes = (const uint32_t *)(buf + data_off + 4);
        } else if (kind == W5V_LABELS) {
            if (!data_off || !lbytes_off || !lends_off || lends_off + 4 + (uint64_t)nlvl * 8 > len) { bad = 1; break; }
            in[i].kind = W5I_LABELS; in[i].codes = (const uint32_t *)(buf + data_off + 4);
            in[i].lbytes = buf + lbytes_off + 4; in[i].lends = (const uint64_t *)(buf + lends_off + 4);
            in[i].nlevels = nlvl; in[i].ordered = (dtype == 0xE9);
        } else if (kind == W5V_BYTES) {
            if (!ends_off || !bytes_off || ends_off + 4 + nrows * 8 > len) { bad = 1; break; }
            in[i].kind = dtype == W5T_BYTE || dtype == W5T_BYTES ? W5I_BYTES : dtype == W5T_JSON || dtype == W5T_YAML || W5T_IS_STRUCT(dtype) ? W5I_DOCS : W5I_TEXT;      /* a flatbuffer does not say the fields */
            in[i].yaml = (dtype == W5T_YAML); in[i].mode = 1;
            in[i].ends = (const uint64_t *)(buf + ends_off + 4);
            in[i].bytes = buf + bytes_off + 4;
        } else { bad = 1; }
    }
    int rc = -1;
    if (!bad) {
        Py_BEGIN_ALLOW_THREADS
        rc = w5_write(dst, in, nc, &wo.w, err, sizeof err);
        Py_END_ALLOW_THREADS
    } else snprintf(err, sizeof err, "malformed VCFB column entry");
    w5b_keep_free(&keep);
    free(buf);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

/* ---- Excel: table/xlsx.c does it */

static PyObject *py_to_xlsx(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", "cut", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    int cut = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OLp", kwlist, &src, &dst, &cols_obj, &limit, &cut)) return NULL;
    uint32_t nc = 0;
    char **cnames = NULL, err[1000] = "";
    if (parse_col_names(cols_obj, &cnames, &nc)) return NULL;
    int rc = -1;
    Py_BEGIN_ALLOW_THREADS
    W5Many *s = w5set_open(src, 2, err, sizeof err);
    VuStage g;
    if (s && !vu_stage_open(dst, &g, err, sizeof err)) {               /* it appears under its name when it is whole */
        W5Xlsx *x = w5_xlsx_new(g.tmp, NULL, cut, err, sizeof err);
        rc = x ? w5_xlsx_sheet(x, "Sheet1", s, nc ? (const char *const *)cnames : NULL, nc, NULL, 0, (int64_t)limit, err, sizeof err) : -1;
        if (w5_xlsx_end(x, !rc, err, sizeof err)) rc = -1;
        if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_REPLACE, NULL, err, sizeof err);
    }
    if (s) w5set_close(s);
    Py_END_ALLOW_THREADS
    free_col_names(cnames, nc);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_from_xlsx(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", "sheet", "no_names", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    W5XlsxRead how = {0};
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|Ozp", kwlist, &src, &dst, &opts_obj, &how.sheet, &how.no_names)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    char err[1000] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_read_xlsx(src, &how, &in, &n, &keep, err, sizeof err);
    if (rc >= 0) rc = w5_write(dst, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc < 0) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(how.errors);
}

/* ---- Parquet & Apache Arrow IPC (via pyarrow CPython module) */

static int has_nested(const char *path) {
    char err[256]; int yes = 0;
    W5Many *s = w5set_open(path, 2, err, sizeof err);
    for (uint32_t c = 0; s && c < w5set_ncols(s); c++) { const uint32_t d = w5set_dtype(s, c); yes |= d == W5T_TREE || d == W5T_GRAPH; }
    if (s) w5set_close(s);
    return yes;
}
/* 1: the schema of a pyarrow object has a column that is one of our trees or graphs */
static int pa_nested(PyObject *of) {
    PyObject *schema = PyObject_GetAttrString(of, "schema"), *all = schema ? PySequence_List(schema) : NULL;
    int yes = all ? 0 : -1;
    for (Py_ssize_t k = 0; all && !yes && k < PyList_GET_SIZE(all); k++) {
        PyObject *meta = PyObject_GetAttrString(PyList_GET_ITEM(all, k), "metadata"), *v = NULL;
        if (!meta) yes = -1;
        PyObject *key = meta && meta != Py_None ? PyBytes_FromString("ARROW:extension:name") : NULL;
        v = key ? PyObject_GetItem(meta, key) : NULL;
        if (key && !v) PyErr_Clear();
        if (v && PyBytes_Check(v) && (!strcmp(PyBytes_AS_STRING(v), "vcol.tree") || !strcmp(PyBytes_AS_STRING(v), "vcol.graph"))) yes = 1;
        Py_XDECREF(v); Py_XDECREF(key); Py_XDECREF(meta);
    }
    Py_XDECREF(all); Py_XDECREF(schema);
    return yes;
}
static PyObject *py_arrow_stream(PyObject *self, PyObject *args, PyObject *kw);
/* a table with trees or graphs as a pyarrow table with their Arrow types; None: it has none */
static PyObject *pa_nested_table(PyObject *pa, const char *src, PyObject *cols_obj, long long limit) {
    PyObject *args = Py_BuildValue("(s)", src), *kw = Py_BuildValue("{s:O}", "cols", cols_obj ? cols_obj : Py_None), *n = limit >= 0 ? PyLong_FromLongLong(limit) : NULL;
    if (n) { PyDict_SetItemString(kw, "count", n); Py_DECREF(n); }
    PyObject *capsule = args && kw ? py_arrow_stream(NULL, args, kw) : NULL, *rd = NULL, *out = NULL;
    Py_XDECREF(args); Py_XDECREF(kw);
    if (capsule) {
        PyObject *cls = PyObject_GetAttrString(pa, "RecordBatchReader");
        rd = cls ? PyObject_CallMethod(cls, "_import_from_c_capsule", "O", capsule) : NULL;
        Py_XDECREF(cls); Py_DECREF(capsule);
    }
    const int yes = rd ? pa_nested(rd) : -1;
    if (yes == 1) out = PyObject_CallMethod(rd, "read_all", NULL);
    else if (!yes) out = Py_NewRef(Py_None);
    Py_XDECREF(rd);
    return out;
}
static PyObject *py_to_pyarrow_table(const char *src, PyObject *cols_obj, long long limit) {
    PyObject *pa = PyImport_ImportModule("pyarrow");
    if (!pa) {
        PyErr_SetString(VcolError ? VcolError : PyExc_RuntimeError, "pyarrow is required for Parquet/Arrow conversion");
        return NULL;
    }
    if (has_nested(src)) {
        PyObject *t = pa_nested_table(pa, src, cols_obj, limit);
        if (t != Py_None) { Py_DECREF(pa); return t; }
        Py_DECREF(t);
    }
    PyObject *ld_args = Py_BuildValue("(s)", src);
    PyObject *ld_kw = Py_BuildValue("{s:O,s:L}", "cols", cols_obj ? cols_obj : Py_None, "count", limit >= 0 ? limit : -1LL);
    if (limit < 0) PyDict_SetItemString(ld_kw, "count", Py_None);
    PyObject *data = py_load(NULL, ld_args, ld_kw);
    Py_DECREF(ld_args); Py_DECREF(ld_kw);
    if (!data) { Py_DECREF(pa); return NULL; }
    PyObject *tbl_cls = PyObject_GetAttrString(pa, "Table");
    PyObject *tbl = tbl_cls ? PyObject_CallMethod(tbl_cls, "from_pydict", "O", data) : NULL;
    Py_XDECREF(tbl_cls); Py_DECREF(data); Py_DECREF(pa);
    return tbl;
}

static PyTypeObject PyWriterType;
static PyObject *py_write_from_pyarrow_table(PyObject *tbl, const char *dst, PyObject *opts_obj) {
    const int nested = pa_nested(tbl);
    if (nested < 0) return NULL;
    if (nested) {
        PyObject *args = Py_BuildValue("(s)", dst), *kw = Py_BuildValue("{s:O}", "options", opts_obj ? opts_obj : Py_None);
        PyObject *w = args && kw ? PyObject_Call((PyObject *)&PyWriterType, args, kw) : NULL;
        PyObject *r = w ? PyObject_CallMethod(w, "write_arrow", "O", tbl) : NULL, *done = r ? PyObject_CallMethod(w, "finish", NULL) : NULL;
        Py_XDECREF(args); Py_XDECREF(kw); Py_XDECREF(r); Py_XDECREF(w);
        return done;
    }
    PyObject *data = PyObject_CallMethod(tbl, "to_pydict", NULL);
    if (!data) return NULL;
    PyObject *w_args = Py_BuildValue("(sO)", dst, data);
    PyObject *w_kw = Py_BuildValue("{s:O}", "options", opts_obj ? opts_obj : Py_None);
    PyObject *res = py_save(NULL, w_args, w_kw);
    Py_DECREF(w_args); Py_DECREF(w_kw); Py_DECREF(data);
    return res;
}

static PyObject *py_from_parquet(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyObject *pq = PyImport_ImportModule("pyarrow.parquet");
    if (!pq) { set_vcol_err("pyarrow is required for Parquet conversion"); return NULL; }
    PyObject *tbl = PyObject_CallMethod(pq, "read_table", "s", src);
    Py_DECREF(pq);
    if (!tbl) return NULL;
    PyObject *res = py_write_from_pyarrow_table(tbl, dst, opts_obj);
    Py_DECREF(tbl);
    return res;
}

static PyObject *py_to_parquet(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", "compression", NULL};
    const char *src = NULL, *dst = NULL, *comp = "zstd";
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OLs", kwlist, &src, &dst, &cols_obj, &limit, &comp)) return NULL;
    PyObject *tbl = py_to_pyarrow_table(src, cols_obj, limit);
    if (!tbl) return NULL;
    PyObject *pq = PyImport_ImportModule("pyarrow.parquet");
    if (!pq) { Py_DECREF(tbl); set_vcol_err("pyarrow is required for Parquet conversion"); return NULL; }
    PyObject *wt_args = Py_BuildValue("(Os)", tbl, dst);
    PyObject *wt_kw = Py_BuildValue("{s:s}", "compression", comp);
    PyObject *wt = PyObject_GetAttrString(pq, "write_table");
    PyObject *r = wt ? PyObject_Call(wt, wt_args, wt_kw) : NULL;
    Py_XDECREF(wt); Py_DECREF(wt_args); Py_DECREF(wt_kw); Py_DECREF(pq); Py_DECREF(tbl);
    if (!r) return NULL;
    Py_DECREF(r);
    Py_RETURN_NONE;
}

static PyObject *py_from_arrow(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyObject *ipc = PyImport_ImportModule("pyarrow.ipc");
    if (!ipc) { set_vcol_err("pyarrow is required for Arrow conversion"); return NULL; }
    PyObject *rdr = PyObject_CallMethod(ipc, "open_file", "s", src);
    Py_DECREF(ipc);
    if (!rdr) return NULL;
    PyObject *tbl = PyObject_CallMethod(rdr, "read_all", NULL);
    Py_DECREF(rdr);
    if (!tbl) return NULL;
    PyObject *res = py_write_from_pyarrow_table(tbl, dst, opts_obj);
    Py_DECREF(tbl);
    return res;
}

static PyObject *py_to_arrow(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "columns", "limit", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *cols_obj = Py_None;
    long long limit = -1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OL", kwlist, &src, &dst, &cols_obj, &limit)) return NULL;
    PyObject *tbl = py_to_pyarrow_table(src, cols_obj, limit);
    if (!tbl) return NULL;
    PyObject *ipc = PyImport_ImportModule("pyarrow.ipc");
    if (!ipc) { Py_DECREF(tbl); set_vcol_err("pyarrow is required for Arrow conversion"); return NULL; }
    PyObject *schema = PyObject_GetAttrString(tbl, "schema");
    PyObject *writer = schema ? PyObject_CallMethod(ipc, "new_file", "sO", dst, schema) : NULL;
    Py_XDECREF(schema); Py_DECREF(ipc);
    if (!writer) { Py_DECREF(tbl); return NULL; }
    PyObject *wres = PyObject_CallMethod(writer, "write_table", "O", tbl);
    PyObject *cres = PyObject_CallMethod(writer, "close", NULL);
    Py_XDECREF(wres); Py_XDECREF(cres); Py_DECREF(writer); Py_DECREF(tbl);
    if (!wres || !cres) return NULL;
    Py_RETURN_NONE;
}

/* ---- unified format auto-detector & converter */

static const char *detect_fmt_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot || !dot[1]) return NULL;
    dot++;
    if (!v9_strcasecmp(dot, "vcol")) return "vcol";
    if (!v9_strcasecmp(dot, "csv")) return "csv";
    if (!v9_strcasecmp(dot, "tsv")) return "tsv";
    if (!v9_strcasecmp(dot, "json")) return "json";
    if (!v9_strcasecmp(dot, "jsonl") || !v9_strcasecmp(dot, "ndjson")) return "jsonl";
    if (!v9_strcasecmp(dot, "xlsx")) return "xlsx";
    if (!v9_strcasecmp(dot, "parquet") || !v9_strcasecmp(dot, "pq")) return "parquet";
    if (!v9_strcasecmp(dot, "arrow") || !v9_strcasecmp(dot, "ipc") || !v9_strcasecmp(dot, "feather")) return "arrow";
    if (!v9_strcasecmp(dot, "fb") || !v9_strcasecmp(dot, "fbs") || !v9_strcasecmp(dot, "flatbuf")) return "flatbuffer";
    return NULL;
}

static PyObject *py_from_csv(PyObject *self, PyObject *args, PyObject *kw);
static PyObject *py_from_jsonl(PyObject *self, PyObject *args, PyObject *kw);

static PyObject *call_from_fmt(const char *fmt, const char *src, const char *dst, PyObject *opts) {
    PyObject *a = Py_BuildValue("(ss)", src, dst);
    PyObject *kw = Py_BuildValue("{s:O}", "options", opts ? opts : Py_None);
    PyObject *r = NULL;
    if (!strcmp(fmt, "csv")) r = py_from_csv(NULL, a, kw);
    else if (!strcmp(fmt, "tsv")) r = py_from_tsv(NULL, a, kw);
    else if (!strcmp(fmt, "json")) r = py_from_json(NULL, a, kw);
    else if (!strcmp(fmt, "jsonl")) r = py_from_jsonl(NULL, a, kw);
    else if (!strcmp(fmt, "xlsx")) r = py_from_xlsx(NULL, a, kw);
    else if (!strcmp(fmt, "parquet")) r = py_from_parquet(NULL, a, kw);
    else if (!strcmp(fmt, "arrow")) r = py_from_arrow(NULL, a, kw);
    else if (!strcmp(fmt, "flatbuffer")) r = py_from_flatbuffer(NULL, a, kw);
    else PyErr_Format(PyExc_ValueError, "unsupported input format '%s'", fmt);
    Py_DECREF(a); Py_DECREF(kw);
    return r;
}

/* the formats that this module writes by itself, not with w5_dump: the library does not see them, so the audit trail is told here */
static PyObject *exported(PyCFunctionWithKeywords go, PyObject *args, PyObject *kw) {
    PyObject *r = go(NULL, args, kw), *type, *value, *trace;
    PyErr_Fetch(&type, &value, &trace);
    PyObject *src = args && PyTuple_Check(args) && PyTuple_GET_SIZE(args) > 0 ? PyTuple_GET_ITEM(args, 0) : kw ? PyDict_GetItemString(kw, "src") : NULL;
    const char *path = src && PyUnicode_Check(src) ? PyUnicode_AsUTF8(src) : NULL;
    int failed = !r;
    if (path) {
        Py_BEGIN_ALLOW_THREADS
        vcol_port_exported(path, failed);
        Py_END_ALLOW_THREADS
    }
    PyErr_Clear();
    PyErr_Restore(type, value, trace);
    return r;
}
#define EXPORTED(name) static PyObject *name##_told(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) { return exported(name, args, kw); }
EXPORTED(py_to_tsv)
EXPORTED(py_to_json)
EXPORTED(py_to_flatbuffer)
EXPORTED(py_to_parquet)
EXPORTED(py_to_arrow)
#undef EXPORTED

static PyObject *call_to_fmt(const char *fmt, const char *src, const char *dst) {
    PyObject *a = Py_BuildValue("(ss)", src, dst);
    PyObject *r = NULL;
    if (!strcmp(fmt, "csv")) r = py_to_csv(NULL, a, NULL);
    else if (!strcmp(fmt, "tsv")) r = py_to_tsv_told(NULL, a, NULL);
    else if (!strcmp(fmt, "json")) r = py_to_json_told(NULL, a, NULL);
    else if (!strcmp(fmt, "jsonl")) r = py_to_jsonl(NULL, a, NULL);
    else if (!strcmp(fmt, "xlsx")) r = py_to_xlsx(NULL, a, NULL);
    else if (!strcmp(fmt, "parquet")) r = py_to_parquet_told(NULL, a, NULL);
    else if (!strcmp(fmt, "arrow")) r = py_to_arrow_told(NULL, a, NULL);
    else if (!strcmp(fmt, "flatbuffer")) r = py_to_flatbuffer_told(NULL, a, NULL);
    else PyErr_Format(PyExc_ValueError, "unsupported output format '%s'", fmt);
    Py_DECREF(a);
    return r;
}

static int sniff_vcol_file(const char *path) {
    FILE *fp = v9_fopen(path, "rb");
    if (!fp) return 0;
    uint8_t buf[VCOL_HDR_PREFIX_LEN];
    size_t got = fread(buf, 1, sizeof buf, fp);
    fclose(fp);
    return got == sizeof buf && vcol_hdr_prefix_ok(buf);
}

static PyObject *py_is_vcol_file(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    return PyBool_FromLong(sniff_vcol_file(path));
}

static PyObject *py_has_vcol_header(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *data = NULL;
    Py_ssize_t len = 0;
    if (!PyArg_ParseTuple(args, "y#", &data, &len)) return NULL;
    return PyBool_FromLong(len >= VCOL_HDR_PREFIX_LEN && vcol_hdr_prefix_ok((const uint8_t *)data));
}

static PyObject *py_convert(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "from_fmt", "to_fmt", "options", NULL};
    const char *src = NULL, *dst = NULL, *ff = NULL, *tf = NULL;
    PyObject *opts = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zzO", kwlist, &src, &dst, &ff, &tf, &opts)) return NULL;
    if (!ff) ff = detect_fmt_ext(src);
    if (!ff && sniff_vcol_file(src)) ff = "vcol";
    if (!tf) tf = detect_fmt_ext(dst);
    if (!ff || !tf) { set_vcol_err("cannot determine format from path; pass from_fmt/to_fmt"); return NULL; }
    if (!strcmp(ff, "vcol") && !strcmp(tf, "vcol")) {
        PyObject *a = Py_BuildValue("(ss)", src, dst);
        PyObject *kw2 = Py_BuildValue("{s:O}", "options", opts);
        PyObject *r = py_copy_to(NULL, a, kw2);
        Py_DECREF(a); Py_DECREF(kw2);
        return r;
    }
    if (!strcmp(tf, "vcol")) return call_from_fmt(ff, src, dst, opts);
    if (!strcmp(ff, "vcol")) return call_to_fmt(tf, src, dst);
    /* non-vcol -> non-vcol via sibling temp .vcol */
    char *tmp = (char *)malloc(strlen(dst) + 32);
    if (!tmp) return PyErr_NoMemory();
    sprintf(tmp, "%s.vcoltmp.%d", dst, (int)v9_getpid());
    PyObject *r1 = call_from_fmt(ff, src, tmp, opts);
    if (!r1) { remove(tmp); free(tmp); return NULL; }
    Py_DECREF(r1);
    PyObject *r2 = call_to_fmt(tf, tmp, dst);
    remove(tmp); free(tmp);
    return r2;
}

/* ---------------------------------------------------------------- module-level functions */

static PyObject *py_open(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    return PyObject_Call((PyObject *)&PyVcolTableType, args, kw);
}

/* box_program(path or None) */
static PyObject *py_box_program(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "z", &path)) return NULL;
    vcol_box_program(path);
    Py_RETURN_NONE;
}
/* open_safe(path, keys, schema (JSON), sig_path, parts, no_nan, limits, secret, file, min_version, seal_keys, seal_password, need_seal, min_seal, seal_set, trust_sealed)
 * -> (Table, fingerprint of the key that signed the file, the signed lines, who has sealed it) */
static PyObject *py_open_safe(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "keys", "schema", "sig_path", "parts", "no_nan", "limits", "secret", "file", "min_version", "seal_keys", "seal_password", "need_seal", "min_seal", "seal_set", "trust_sealed", NULL};
    const char *secret = NULL, *path = NULL, *schema = NULL, *sig = NULL;
    PyObject *keys = Py_None, *lim = Py_None, *seq = NULL, *skeys = Py_None, *sseq = NULL;
    Py_ssize_t sl = 0, secl = 0;
    unsigned long long low = 0, least = 0;
    W5SafeOpt o = {0};
    VuSchema sc = {0};
    char err[512] = "", fp[65] = "", names_[4097] = "", by[65] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|Oz#zppOz#zKOzpKzp", kwlist, &path, &keys, &schema, &sl, &sig, &o.parts, &o.no_nan, &lim, &secret, &secl, &o.file, &low,
                                     &skeys, &o.seal_password, &o.need_seal, &least, &o.seal_set, &o.trust_sealed)) return NULL;
    if (secret && secl != 32) { PyErr_SetString(PyExc_ValueError, "secret is 32 bytes"); return NULL; }
    o.secret = (const uint8_t *)secret; o.min_version = low; o.attributes = names_; o.min_seal = least; o.sealed_by = by;
    if (lim != Py_None) {
        static const char *const names[] = {"max_file_bytes", "max_rows", "max_columns", "max_decoded"};
        uint64_t v64[4] = {0};
        PyObject *k, *v; Py_ssize_t pos = 0;
        if (!PyDict_Check(lim)) { PyErr_SetString(PyExc_TypeError, "limits is a dict"); return NULL; }
        while (PyDict_Next(lim, &pos, &k, &v)) {
            int j = 0;
            while (j < 4 && !(PyUnicode_Check(k) && !PyUnicode_CompareWithASCIIString(k, names[j]))) j++;
            if (j == 4) { PyErr_Format(PyExc_ValueError, "unknown limit %R", k); return NULL; }
            v64[j] = PyLong_AsUnsignedLongLong(v);
            if (PyErr_Occurred()) return NULL;
        }
        o.limits = (VuLimits){.max_file_bytes = v64[0], .max_rows = v64[1], .max_decoded = v64[3], .max_columns = v64[2] > UINT32_MAX ? UINT32_MAX : (uint32_t)v64[2]};
    }
    const char **kp = NULL, **sp = NULL;
    PyVcolTable *t = NULL;
    if (keys != Py_None) {
        if (PyUnicode_Check(keys)) { PyErr_SetString(PyExc_TypeError, "keys is a list of public key files"); return NULL; }
        if (!(seq = PySequence_Fast(keys, "keys is a list of public key files"))) return NULL;
        o.nkeys = (uint32_t)PySequence_Fast_GET_SIZE(seq);
        if (!o.nkeys) { Py_DECREF(seq); PyErr_SetString(PyExc_ValueError, "keys is empty: no signature could be trusted"); return NULL; }
        kp = (const char **)PyMem_Malloc(o.nkeys * sizeof *kp);
        if (!kp) { Py_DECREF(seq); return PyErr_NoMemory(); }
        for (uint32_t k = 0; k < o.nkeys; k++) if (!(kp[k] = PyUnicode_AsUTF8(PySequence_Fast_GET_ITEM(seq, k)))) goto out;
        o.keys = kp;
    }
    if (skeys != Py_None) {
        if (PyUnicode_Check(skeys)) { PyErr_SetString(PyExc_TypeError, "seal_keys is a list of key files"); goto out; }
        if (!(sseq = PySequence_Fast(skeys, "seal_keys is a list of key files"))) goto out;
        o.nseal_keys = (uint32_t)PySequence_Fast_GET_SIZE(sseq);
        if (!o.nseal_keys) { PyErr_SetString(PyExc_ValueError, "seal_keys is empty: no seal could be trusted"); goto out; }
        if (!(sp = (const char **)PyMem_Malloc(o.nseal_keys * sizeof *sp))) { PyErr_NoMemory(); goto out; }
        for (uint32_t k = 0; k < o.nseal_keys; k++) if (!(sp[k] = PyUnicode_AsUTF8(PySequence_Fast_GET_ITEM(sseq, k)))) goto out;
        o.seal_keys = sp;
    }
    if (schema) {
        if (vu_schema_parse((const uint8_t *)schema, (uint64_t)sl, &sc, err, sizeof err)) { set_vcol_err(err); goto out; }
        o.schema = &sc;
    }
    o.sig_path = sig;
    W5Many *s;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open_safe(path, &o, fp, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); goto out; }
    if (!(t = (PyVcolTable *)PyVcolTableType.tp_alloc(&PyVcolTableType, 0))) w5set_close(s);
    else t->set = s;
out:
    vu_schema_free(&sc); PyMem_Free(kp); PyMem_Free(sp); Py_XDECREF(seq); Py_XDECREF(sseq);
    return t ? Py_BuildValue("Nsss", t, fp, names_, by) : NULL;
}

static PyObject *py_write(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "columns", "options", NULL};
    const char *path = NULL;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &cols_obj, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    if (py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        w5b_keep_free(&keep); free_write_opts(&wo); return NULL;
    }
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_write(path, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_table_address(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path, *database, *table;
    if (!PyArg_ParseTuple(args, "sss", &path, &database, &table)) return NULL;
    char *a = vdb_address(path, database, table);
    if (!a) { PyErr_SetString(PyExc_ValueError, "no table can have this name"); return NULL; }
    PyObject *o = PyUnicode_FromString(a);
    free(a);
    return o;
}
static PyObject *py_write_tables(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "tables", "options", NULL};
    const char *path = NULL;
    PyObject *all = NULL, *opts_obj = Py_None, *key, *cols;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO!|O", kwlist, &path, &PyDict_Type, &all, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (!(all = PyDict_Copy(all))) return NULL;                       /* reading the values may run code that changes the dict; the copy holds all of it */
    if (parse_write_opts(opts_obj, &wo)) { Py_DECREF(all); return NULL; }
    const uint32_t n = (uint32_t)PyDict_Size(all);
    W5Keep keep = {0};
    W5TableIn *t = (W5TableIn *)PyMem_Calloc((size_t)n + 1, sizeof *t);
    int rc = t ? 0 : (PyErr_NoMemory(), -1);
    Py_ssize_t pos = 0;
    for (uint32_t k = 0; k < n && !rc && PyDict_Next(all, &pos, &key, &cols); k++) {
        W5In *in = NULL;
        if (!PyUnicode_Check(key)) { PyErr_SetString(PyExc_TypeError, "the name of a table is a text"); rc = -1; }
        else if (!(t[k].name = PyUnicode_AsUTF8(key)) || py_to_w5in_list(cols, &in, &t[k].n, &keep)) rc = -1;
        t[k].in = in;
    }
    char err[512] = "";
    if (!rc) {
        Py_BEGIN_ALLOW_THREADS
        rc = w5_write_tables(path, t, n, &wo.w, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (rc) set_vcol_err(err);
    }
    w5b_keep_free(&keep); PyMem_Free(t); free_write_opts(&wo); Py_DECREF(all);
    if (rc) return NULL;
    Py_RETURN_NONE;
}

static PyObject *py_append(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "columns", "options", NULL};
    const char *path = NULL;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &cols_obj, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    if (py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        w5b_keep_free(&keep); free_write_opts(&wo); return NULL;
    }
    uint64_t gen = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_append(path, in, n, &wo.w, &gen, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(gen);
}

static PyObject *py_append_columns(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "columns", "options", NULL};
    const char *path = NULL;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &cols_obj, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    if (py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        w5b_keep_free(&keep); free_write_opts(&wo); return NULL;
    }
    uint64_t gen = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_append_columns(path, in, n, &wo.w, &gen, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(gen);
}

static PyObject *py_update(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "start", "columns", "options", NULL};
    const char *path = NULL;
    unsigned long long start = 0;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sKO|O", kwlist, &path, &start, &cols_obj, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    if (py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        w5b_keep_free(&keep); free_write_opts(&wo); return NULL;
    }
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_update(path, start, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return made_version(wo.made);
}

static PyObject *py_delete(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "start", "count", "options", NULL};
    const char *path = NULL;
    unsigned long long start = 0, count = 0;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sKK|O", kwlist, &path, &start, &count, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_delete(path, start, count, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return made_version(wo.made);
}

static PyObject *py_compact(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "options", NULL};
    const char *path = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|O", kwlist, &path, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_compact(path, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_from_text_impl(PyObject *args, PyObject *kw, int jsonl) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *in = NULL;
    uint32_t n = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = jsonl ? w5_read_jsonl(src, &in, &n, &keep, err, sizeof err) : w5_read_csv(src, &in, &n, &keep, err, sizeof err);
    if (rc >= 0) rc = w5_write(dst, in, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc < 0) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_from_csv(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    return py_from_text_impl(args, kw, 0);
}

static PyObject *py_from_jsonl(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    return py_from_text_impl(args, kw, 1);
}

static PyObject *py_is_container(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    int r = NOGIL(w5box_is(path));
    if (r < 0) { PyErr_SetFromErrnoWithFilename(PyExc_OSError, path); return NULL; }
    return PyBool_FromLong(r);
}

static PyObject *py_state(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    W5State st;
    char err[512] = "";
    if (NOGIL(w5box_state(path, &st, err, sizeof err))) { set_vcol_err(err); return NULL; }
    PyObject *d = Py_BuildValue("{s:K,s:K,s:K,s:I,s:I}",
                                "gen", (unsigned long long)st.gen,
                                "size", (unsigned long long)st.size,
                                "rows", (unsigned long long)st.rows,
                                "ngroups", st.ngroups,
                                "nseg", st.nseg);
    free(st.seg);
    return d;
}

static PyObject *py_verify_chain(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    uint64_t gens = 0, rows = 0;
    uint32_t segs = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5box_verify_chain(path, &gens, &segs, &rows, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    return Py_BuildValue("{s:K,s:I,s:K}", "gens", (unsigned long long)gens, "segs", segs, "rows", (unsigned long long)rows);
}

static PyObject *py_repair(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "fix", "backup", NULL};
    const char *path = NULL, *backup = NULL;
    int fix = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|pz", kwlist, &path, &fix, &backup)) return NULL;
    char status[512] = "", err[512] = "";
    uint64_t cut = 0;
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5box_repair(path, fix, backup, status, sizeof status, &cut, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    return Py_BuildValue("{s:s,s:K}", "status", status, "truncate_to", (unsigned long long)cut);
}

static PyObject *py_fec_add(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "fec_pct", NULL};
    const char *path = NULL;
    int pct = 10;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|i", kwlist, &path, &pct)) return NULL;
    if (pct < 1 || pct > 50) { PyErr_SetString(PyExc_ValueError, "fec_pct must be 1..50"); return NULL; }
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_fec_add(path, (uint8_t)pct, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_fec_verify(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    uint32_t bad = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_fec_verify(path, &bad, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLong(bad);
}

static PyObject *py_fec_repair(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "fix", NULL};
    const char *path = NULL;
    int fix = 1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|p", kwlist, &path, &fix)) return NULL;
    uint32_t repaired = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_fec_repair(path, fix, &repaired, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLong(repaired);
}

static PyObject *py_keygen(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"private_path", "public_path", "password", NULL};
    const char *priv = NULL, *pub = NULL, *pw = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|z", kwlist, &priv, &pub, &pw)) return NULL;
    char fp[65] = "", err[512] = "";
    if (w5_keygen(priv, pub, pw, fp, err, sizeof err)) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(fp);
}

static PyObject *py_sign(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "private_path", "sig_path", "password", NULL};
    const char *path = NULL, *priv = NULL, *sig = NULL, *pw = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zz", kwlist, &path, &priv, &sig, &pw)) return NULL;
    char out_path[1024] = "", err[512] = "";
    if (NOGIL(w5_sign(path, priv, sig, pw, out_path, sizeof out_path, err, sizeof err))) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(out_path);
}

static PyObject *py_sign_inside(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "private_path", "file", "time", "version", "password", NULL};
    const char *path = NULL, *priv = NULL, *file = NULL, *when = NULL, *pw = NULL;
    PyObject *ver = Py_None;
    int64_t v = -1;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zzOz", kwlist, &path, &priv, &file, &when, &ver, &pw)) return NULL;
    if (ver != Py_None && ((v = PyLong_AsLongLong(ver)) < 0)) { if (!PyErr_Occurred()) PyErr_SetString(PyExc_ValueError, "version is 0 or more"); return NULL; }
    char fp[65] = "", err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_sign_inside(path, priv, pw, file, when, v, fp, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(fp);
}
static PyObject *py_sign_remove(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL; char err[512] = "";
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    if (NOGIL(w5_sign_remove(path, err, sizeof err))) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *seal_or_not(PyObject *args, int (*f)(const char *, const char *, const uint8_t *, char *, size_t)) {
    const char *path = NULL, *out = NULL, *secret = NULL; Py_ssize_t n = 0; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "ssy#", &path, &out, &secret, &n)) return NULL;
    if (n != 32) { PyErr_SetString(PyExc_ValueError, "secret is 32 bytes"); return NULL; }
    Py_BEGIN_ALLOW_THREADS
    rc = f(path, out, (const uint8_t *)secret, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *py_seal(PyObject *Py_UNUSED(self), PyObject *args) { return seal_or_not(args, w5_seal); }
static PyObject *py_unseal(PyObject *Py_UNUSED(self), PyObject *args) { return seal_or_not(args, w5_unseal); }
static PyObject *py_open_sealed(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL, *secret = NULL; Py_ssize_t n = 0; char err[512] = "";
    if (!PyArg_ParseTuple(args, "sy#", &path, &secret, &n)) return NULL;
    if (n != 32) { PyErr_SetString(PyExc_ValueError, "secret is 32 bytes"); return NULL; }
    W5Many *s;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open_sealed(path, (const uint8_t *)secret, 2, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    PyVcolTable *t = (PyVcolTable *)PyVcolTableType.tp_alloc(&PyVcolTableType, 0);
    if (!t) { w5set_close(s); return NULL; }
    t->set = s;
    return (PyObject *)t;
}

static PyObject *py_check_sig(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "public_path", "sig_path", NULL};
    const char *path = NULL, *pub = NULL, *sig = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|z", kwlist, &path, &pub, &sig)) return NULL;
    char fp[65] = "", err[512] = "";
    if (NOGIL(w5_check_sig(path, pub, sig, fp, err, sizeof err))) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(fp);
}

static PyObject *py_read_verified(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "public_path", "sig_path", NULL};
    const char *path = NULL, *pub = NULL, *sig = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|z", kwlist, &path, &pub, &sig)) return NULL;
    char err[512] = "";
    uint64_t n = 0;
    uint8_t *b;
    Py_BEGIN_ALLOW_THREADS
    b = w5_read_verified(path, pub, sig, &n, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!b) { set_vcol_err(err); return NULL; }
    PyObject *o = PyBytes_FromStringAndSize((const char *)b, (Py_ssize_t)n);
    free(b);
    return o;
}

static PyObject *py_year_encode(PyObject *Py_UNUSED(self), PyObject *args) {
    int year = 0;
    if (!PyArg_ParseTuple(args, "i", &year)) return NULL;
    return PyLong_FromUnsignedLong(w5_year_encode(year));
}

static PyObject *py_year_decode(PyObject *Py_UNUSED(self), PyObject *args) {
    unsigned int code = 0;
    if (!PyArg_ParseTuple(args, "I", &code)) return NULL;
    int is_leap = 0, is_bce = 0;
    int32_t y = w5_year_decode((uint16_t)code, &is_leap, &is_bce);
    return Py_BuildValue("{s:i,s:O,s:O}", "year", (int)y, "is_leap", is_leap ? Py_True : Py_False, "is_bce", is_bce ? Py_True : Py_False);
}

static PyObject *py_epoch_to_dt(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"value", "unit", NULL};
    long long val = 0;
    int unit = 8;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "L|i", kwlist, &val, &unit)) return NULL;
    W5DateTime dt;
    memset(&dt, 0, sizeof dt);
    if (w5_epoch_to_dt((int64_t)val, unit, &dt)) {
        PyErr_SetString(PyExc_ValueError, "invalid epoch value or unit");
        return NULL;
    }
    return Py_BuildValue(
        "{s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:i}",
        "year", (int)dt.year, "is_leap", (int)dt.is_leap, "is_bce", (int)dt.is_bce,
        "month", (int)dt.month, "day", (int)dt.day, "hour", (int)dt.hour,
        "minute", (int)dt.minute, "second", (int)dt.second,
        "ms", (int)dt.ms, "us", (int)dt.us, "ns", (int)dt.ns,
        "ps", (int)dt.ps, "fs", (int)dt.fs, "as", (int)dt.as_);
}

static PyObject *py_dt_to_epoch(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"dt", "unit", NULL};
    PyObject *d = NULL;
    int unit = 8;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|i", kwlist, &d, &unit)) return NULL;
    if (!PyDict_Check(d)) { PyErr_SetString(PyExc_TypeError, "dt must be a dict"); return NULL; }
    W5DateTime dt;
    memset(&dt, 0, sizeof dt);
    PyObject *v;
    if ((v = PyDict_GetItemString(d, "year"))) dt.year = (int32_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "month"))) dt.month = (uint8_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "day"))) dt.day = (uint8_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "hour"))) dt.hour = (uint8_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "minute"))) dt.minute = (uint8_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "second"))) dt.second = (uint8_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "ms"))) dt.ms = (uint16_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "us"))) dt.us = (uint16_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "ns"))) dt.ns = (uint16_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "ps"))) dt.ps = (uint16_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "fs"))) dt.fs = (uint16_t)PyLong_AsLong(v);
    if ((v = PyDict_GetItemString(d, "as"))) dt.as_ = (uint16_t)PyLong_AsLong(v);
    if (PyErr_Occurred()) return NULL;
    int64_t out = 0;
    if (w5_dt_to_epoch(&dt, unit, &out)) {
        PyErr_SetString(PyExc_ValueError, "invalid datetime dict or unit");
        return NULL;
    }
    return PyLong_FromLongLong(out);
}

static PyObject *py_set_no_mmap(PyObject *Py_UNUSED(self), PyObject *args) {
    int flag = 0;
    if (!PyArg_ParseTuple(args, "p", &flag)) return NULL;
    v9_set_no_mmap(flag);
    Py_RETURN_NONE;
}

static PyObject *py_get_no_mmap(PyObject *Py_UNUSED(self), PyObject *Py_UNUSED(ignored)) {
    return PyBool_FromLong(v9_get_no_mmap());
}

static PyObject *py_type_name(PyObject *Py_UNUSED(self), PyObject *args) {
    unsigned int dtype = 0;
    if (!PyArg_ParseTuple(args, "I", &dtype)) return NULL;
    return PyUnicode_FromString(w5r_type_name((uint32_t)dtype));
}

static PyObject *py_format_name(PyObject *Py_UNUSED(self), PyObject *args) {
    unsigned int id = 0;
    if (!PyArg_ParseTuple(args, "I", &id)) return NULL;
    return PyUnicode_FromString(w5_format_name((uint8_t)id));
}

static PyObject *py_format_of(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *data = NULL;
    Py_ssize_t len = 0;
    if (!PyArg_ParseTuple(args, "y#", &data, &len)) return NULL;
    return PyLong_FromUnsignedLong(w5_format_of((const uint8_t *)data, (uint64_t)len));
}

/* ---------------------------------------------------------------- CLI-equivalent inspect / dump / advise / file I/O */

typedef struct { char *col, *low, *high; } DumpWhere;

static void free_dump_where(DumpWhere *w, int n) {
    if (!w) return;
    for (int i = 0; i < n; i++) { free(w[i].col); free(w[i].low); free(w[i].high); }
    free(w);
}

static int py_text_dup(PyObject *obj, char **out) {
    PyObject *s = obj;
    int owned = 0;
    if (!PyUnicode_Check(obj)) {
        s = PyObject_Str(obj);
        if (!s) return -1;
        owned = 1;
    }
    const char *p = PyUnicode_AsUTF8(s);
    if (!p) { if (owned) Py_DECREF(s); return -1; }
    *out = v9_strdup(p);
    if (owned) Py_DECREF(s);
    if (!*out) { PyErr_NoMemory(); return -1; }
    return 0;
}

static int parse_one_where(PyObject *item, DumpWhere *w) {
    memset(w, 0, sizeof *w);
    if (PyUnicode_Check(item)) {
        const char *s = PyUnicode_AsUTF8(item);
        if (!s) return -1;
        const char *eq = strchr(s, '=');
        if (!eq || eq == s) {
            PyErr_SetString(PyExc_ValueError, "where takes COLUMN=LOW[:HIGH]");
            return -1;
        }
        size_t cl = (size_t)(eq - s);
        w->col = (char *)malloc(cl + 1);
        if (!w->col) { PyErr_NoMemory(); return -1; }
        memcpy(w->col, s, cl);
        w->col[cl] = 0;
        const char *lo = eq + 1;
        const char *colon = strchr(lo, ':');
        if (colon) {
            size_t ll = (size_t)(colon - lo);
            w->low = (char *)malloc(ll + 1);
            if (!w->low) { PyErr_NoMemory(); return -1; }
            memcpy(w->low, lo, ll);
            w->low[ll] = 0;
            w->high = v9_strdup(colon + 1);
        } else {
            w->low = v9_strdup(lo);
            w->high = v9_strdup(lo);
        }
        if (!w->low || !w->high) { PyErr_NoMemory(); return -1; }
        return 0;
    }
    PyObject *seq = PySequence_Fast(item, "where item must be COLUMN=LOW[:HIGH] or (col, low[, high])");
    if (!seq) return -1;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    if (n < 2 || n > 3) {
        Py_DECREF(seq);
        PyErr_SetString(PyExc_ValueError, "where item must be (col, low) or (col, low, high)");
        return -1;
    }
    int rc = py_text_dup(PySequence_Fast_GET_ITEM(seq, 0), &w->col);
    if (!rc) rc = py_text_dup(PySequence_Fast_GET_ITEM(seq, 1), &w->low);
    if (!rc) {
        if (n == 3) rc = py_text_dup(PySequence_Fast_GET_ITEM(seq, 2), &w->high);
        else {
            w->high = v9_strdup(w->low);
            if (!w->high) { PyErr_NoMemory(); rc = -1; }
        }
    }
    Py_DECREF(seq);
    return rc;
}

static int parse_where(PyObject *where_obj, DumpWhere **out, int *n) {
    *out = NULL; *n = 0;
    if (!where_obj || where_obj == Py_None) return 0;
    PyObject *seq = PySequence_Fast(where_obj, "where must be a sequence of conditions");
    if (!seq) return -1;
    Py_ssize_t nc = PySequence_Fast_GET_SIZE(seq);
    if (nc == 0) { Py_DECREF(seq); return 0; }
    DumpWhere *w = (DumpWhere *)calloc((size_t)nc, sizeof *w);
    if (!w) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    for (Py_ssize_t i = 0; i < nc; i++) {
        if (parse_one_where(PySequence_Fast_GET_ITEM(seq, i), &w[i])) {
            free_dump_where(w, (int)i + 1);
            Py_DECREF(seq);
            return -1;
        }
    }
    Py_DECREF(seq);
    *out = w;
    *n = (int)nc;
    return 0;
}

static int apply_where(W5Many *s, DumpWhere *conds, int nc, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    for (int k = 0; k < nc; k++) {
        int64_t col = w5set_find_col(s, (const uint8_t *)conds[k].col, (uint32_t)strlen(conds[k].col));
        if (col < 0) { snprintf(err, errlen, "no column '%s'", conds[k].col); return -1; }
        uint64_t *got = NULL, m = 0;
        if (w5set_find(s, (uint32_t)col, (const uint8_t *)conds[k].low, (uint64_t)strlen(conds[k].low),
                       (const uint8_t *)conds[k].high, (uint64_t)strlen(conds[k].high), &got, &m, err, errlen))
            return -1;
        if (!k) { *rows = got; *n = m; continue; }
        uint64_t a = 0, b = 0, o = 0;
        while (a < *n && b < m) {
            if ((*rows)[a] < got[b]) a++;
            else if ((*rows)[a] > got[b]) b++;
            else { (*rows)[o++] = (*rows)[a]; a++; b++; }
        }
        *n = o;
        free(got);
    }
    if (nc && !*rows) {
        *rows = (uint64_t *)malloc(sizeof(uint64_t));
        if (!*rows) { snprintf(err, errlen, "out of memory"); return -1; }
    }
    return 0;
}

static const char *text_fmt_of(const char *src, const char *forced) {
    if (forced && forced[0]) {
        if (!v9_strcasecmp(forced, "csv")) return "csv";
        if (!v9_strcasecmp(forced, "jsonl") || !v9_strcasecmp(forced, "ndjson") || !v9_strcasecmp(forced, "json")) return "jsonl";
        return NULL;
    }
    const char *fmt = detect_fmt_ext(src);
    if (fmt && !strcmp(fmt, "csv")) return "csv";
    if (fmt && (!strcmp(fmt, "jsonl") || !strcmp(fmt, "json"))) return "jsonl";
    return NULL;
}

static int read_text_src(const char *src, const char *forced, W5In **cols, uint32_t *n, W5Keep *keep, char *err, size_t errlen) {
    const char *fmt = text_fmt_of(src, forced);
    if (!fmt) {
        snprintf(err, errlen, "cannot read %s: use a .csv or .jsonl file (or from_fmt csv|jsonl)", src);
        return -1;
    }
    return !strcmp(fmt, "csv") ? w5_read_csv(src, cols, n, keep, err, errlen)
                               : w5_read_jsonl(src, cols, n, keep, err, errlen);
}

static int reorder_in_to_table(W5Many *s, W5In *cols, uint32_t n, W5In **out, char *err, size_t errlen) {
    uint32_t nc = w5set_ncols(s);
    if (n != nc) {
        snprintf(err, errlen, "source has %u columns, the file %u", n, nc);
        return -1;
    }
    W5In *in = (W5In *)calloc(nc ? nc : 1, sizeof *in);
    if (!in) { snprintf(err, errlen, "out of memory"); return -1; }
    for (uint32_t c = 0; c < n; c++) {
        int64_t i = w5set_find_name(s, cols[c].name, cols[c].name_len);
        if (i < 0) {
            snprintf(err, errlen, "the file has no column '%.*s'", (int)cols[c].name_len, cols[c].name);
            free(in);
            return -1;
        }
        in[i] = cols[c];
    }
    for (uint32_t c = 0; c < nc; c++) {
        if (!in[c].name) {
            snprintf(err, errlen, "source is missing a column of the file");
            free(in);
            return -1;
        }
    }
    *out = in;
    return 0;
}

static PyObject *py_inspect(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "profile", NULL};
    const char *path = NULL;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|i", kwlist, &path, &profile)) return NULL;
    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(path, profile, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    W5R *r = w5set_file(s, 0, NULL);
    int box = NOGIL(w5box_is(path));
    V9Stat st;
    if (v9_stat(path, &st)) {
        w5set_close(s);
        PyErr_SetFromErrnoWithFilename(PyExc_OSError, path);
        return NULL;
    }
    int64_t cl = w5r_cluster(r);                                     /* a column of the first segment: its number in the table goes by its name */
    if (cl >= 0) { uint32_t cn = 0; const uint8_t *cp = w5r_name(r, (uint32_t)cl, &cn); cl = w5set_find_name(s, cp, cn); }
    PyObject *cols = PyList_New((Py_ssize_t)w5set_ncols(s));
    if (!cols) { w5set_close(s); return NULL; }
    uint32_t nc = w5set_ncols(s);
    for (uint32_t c = 0; c < nc; c++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, c, &nl);
        PyObject *d = Py_BuildValue("{s:s#,s:s,s:O}",
                                    "name", (const char *)nm, (Py_ssize_t)nl,
                                    "type", w5r_type_name(w5set_col_dtype(s, c)),
                                    "clustered", (cl >= 0 && (int64_t)c == cl) ? Py_True : Py_False);
        if (!d) { Py_DECREF(cols); w5set_close(s); return NULL; }
        PyList_SET_ITEM(cols, (Py_ssize_t)c, d);
    }
    PyObject *cluster = Py_None;
    if (cl >= 0) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, (uint32_t)cl, &nl);
        cluster = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        if (!cluster) { Py_DECREF(cols); w5set_close(s); return NULL; }
    } else {
        Py_INCREF(Py_None);
    }
    PyObject *out = Py_BuildValue("{s:K,s:K,s:I,s:i,s:O,s:O,s:O}",
                                  "rows", (unsigned long long)w5set_rows(s),
                                  "bytes", (unsigned long long)st.st_size,
                                  "segments", w5set_nfiles(s),
                                  "mode", w5r_mode(r),
                                  "container", box > 0 ? Py_True : Py_False,
                                  "cluster_by", cluster,
                                  "columns", cols);
    Py_DECREF(cluster);
    Py_DECREF(cols);
    w5set_close(s);
    return out;
}

static PyObject *py_dump(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "out_path", "columns", "where", "format", "limit", "row_id", "escape", NULL};
    const char *path = NULL, *out_path = NULL, *fmt = "csv";
    PyObject *cols_obj = Py_None, *where_obj = Py_None;
    long long limit = -1;
    int row_id = 0, escape = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|OOsLpp", kwlist,
                                     &path, &out_path, &cols_obj, &where_obj, &fmt, &limit, &row_id, &escape))
        return NULL;
    int jsonl = 0;
    if (!strcmp(fmt, "jsonl")) jsonl = 1;
    else if (strcmp(fmt, "csv")) {
        PyErr_SetString(PyExc_ValueError, "format is csv or jsonl");
        return NULL;
    }
    uint32_t nc = 0;
    char **cnames = NULL;
    if (parse_col_names(cols_obj, &cnames, &nc)) return NULL;
    DumpWhere *where = NULL;
    int nwhere = 0;
    if (parse_where(where_obj, &where, &nwhere)) { free_col_names(cnames, nc); return NULL; }

    char err[512] = "";
    int rc = -1;
    Py_BEGIN_ALLOW_THREADS
    W5Many *s = w5set_open(path, 2, err, sizeof err);
    if (s) {
        uint64_t *rows = NULL, m = 0;
        rc = nwhere ? apply_where(s, where, nwhere, &rows, &m, err, sizeof err) : 0;
        if (!rc) {
            FILE *fp = vcol_name_free(out_path, err, sizeof err) ? NULL : v9_fopen(out_path, "wb");
            if (!fp) { if (!*err) snprintf(err, sizeof err, "cannot open '%s' for writing", out_path); rc = -1; }
            else {
                rc = w5_dump(s, (const char *const *)cnames, nc, nwhere ? rows : NULL, m,
                             (int64_t)limit, jsonl, row_id, escape, fp, err, sizeof err);
                if (fclose(fp) != 0 && !rc) { snprintf(err, sizeof err, "error closing '%s'", out_path); rc = -1; }
            }
        }
        free(rows);
        w5set_close(s);
    }
    Py_END_ALLOW_THREADS
    free_col_names(cnames, nc);
    free_dump_where(where, nwhere);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_advise(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    W5State st;
    char err[512] = "";
    if (NOGIL(w5box_state(path, &st, err, sizeof err))) { set_vcol_err(err); return NULL; }
    uint32_t small = 0;
    for (uint32_t k = 0; k < st.nseg; k++) small += st.seg[k].nrows * 50 < st.rows;
    PyObject *notes = PyList_New(0);
    if (!notes) { free(st.seg); return NULL; }
    int any = 0;
    if (st.nseg > 16) {
        PyObject *n = PyUnicode_FromFormat("%u segments (more than 16): every condition visits each one", st.nseg);
        if (!n || PyList_Append(notes, n) < 0) { Py_XDECREF(n); Py_DECREF(notes); free(st.seg); return NULL; }
        Py_DECREF(n);
        any = 1;
    }
    if (st.nseg >= 4 && small * 2 > st.nseg) {
        PyObject *n = PyUnicode_FromFormat("%u of %u segments hold under 2%% of the rows", small, st.nseg);
        if (!n || PyList_Append(notes, n) < 0) { Py_XDECREF(n); Py_DECREF(notes); free(st.seg); return NULL; }
        Py_DECREF(n);
        any = 1;
    }
    PyObject *advice = any ? PyUnicode_FromString("compact") : Py_None;
    if (any && !advice) { Py_DECREF(notes); free(st.seg); return NULL; }
    if (!any) Py_INCREF(Py_None);
    PyObject *out = Py_BuildValue("{s:K,s:K,s:I,s:O,s:O}",
                                  "rows", (unsigned long long)st.rows,
                                  "bytes", (unsigned long long)st.size,
                                  "segments", st.nseg,
                                  "notes", notes,
                                  "advice", advice);
    Py_DECREF(advice);
    Py_DECREF(notes);
    free(st.seg);
    return out;
}

static PyObject *py_verify_file(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    int box = NOGIL(w5box_is(path));
    if (box < 0) { PyErr_SetFromErrnoWithFilename(PyExc_OSError, path); return NULL; }
    char err[512] = "";
    if (box > 0) {
        uint64_t gens = 0, rows = 0;
        uint32_t segs = 0;
        int rc;
        Py_BEGIN_ALLOW_THREADS
        rc = w5box_verify_chain(path, &gens, &segs, &rows, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (rc) { set_vcol_err(err); return NULL; }
        return Py_BuildValue("{s:O,s:O,s:K,s:I,s:K}",
                             "ok", Py_True, "container", Py_True,
                             "gens", (unsigned long long)gens, "segs", segs, "rows", (unsigned long long)rows);
    }
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(path, 2, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_verify(s, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5set_close(s);
    if (rc) { set_vcol_err(err); return NULL; }
    if (NOGIL(w5_fec_stale(path))) return Py_BuildValue("{s:O,s:O,s:s}", "ok", Py_True, "container", Py_False, "note", "the header points to a correction block that is no longer there");
    return Py_BuildValue("{s:O,s:O}", "ok", Py_True, "container", Py_False);
}

/* ---- trees and graphs in the files of other programs, and as arrays (utils/graphs/graph.h) */

/* names: {"source": "from", ..}, "directed": True, False or None, "strict". The texts belong to the dict */
static int graph_opts(PyObject *d, W5FileOpt *o) {
    const struct { const char *word; const char **to; } role[] = {{"id", &o->id}, {"source", &o->source}, {"target", &o->target}, {"parent", &o->parent}, {"nodes", &o->nodes}, {"edges", &o->edges}, {"children", &o->children}, {"weight", &o->weight}, {"name", &o->name}, {"length", &o->length}};
    PyObject *k, *v; Py_ssize_t pos = 0;
    memset(o, 0, sizeof *o);
    if (!d || d == Py_None) return 0;
    if (!PyDict_Check(d)) { PyErr_SetString(PyExc_TypeError, "names is a dict"); return -1; }
    while (PyDict_Next(d, &pos, &k, &v)) {
        const char *w = PyUnicode_AsUTF8(k);
        size_t z = 0;
        if (!w) return -1;
        if (v == Py_None) continue;
        if (!strcmp(w, "directed") || !strcmp(w, "strict")) { const int y = PyObject_IsTrue(v); if (y < 0) return -1; if (*w == 'd') o->directed = y ? 1 : -1; else o->strict = y; continue; }
        while (z < sizeof role / sizeof *role && strcmp(w, role[z].word)) z++;
        if (z == sizeof role / sizeof *role) { PyErr_Format(PyExc_ValueError, "names: %R is none of id, source, target, parent, nodes, edges, children, weight, name, length", k); return -1; }
        if (!(*role[z].to = PyUnicode_AsUTF8(v))) return -1;
    }
    return 0;
}
static PyObject *graph_notes(char *notes) {                             /* one text for each line */
    PyObject *l = PyList_New(0);
    for (char *p = notes, *e; l && p && (e = strchr(p, '\n')); p = e + 1) { PyObject *t = PyUnicode_DecodeUTF8(p, e - p, "replace"); if (!t || PyList_Append(l, t)) { Py_XDECREF(t); Py_CLEAR(l); break; } Py_DECREF(t); }
    free(notes);
    return l;
}
static PyObject *py_graph_in(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"data", "path", "format", "names", "append", "options", NULL};
    Py_buffer d; const char *path, *format; PyObject *names = Py_None, *opts = Py_None; int append = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "y*ss|OpO", kwlist, &d, &path, &format, &names, &append, &opts)) return NULL;
    W5FileOpt o; PyWriteOpts wo;
    const int f = w5_file_format(format, NULL);
    if (!f || (f >= W5FILE_DOT && f < W5FILE_OBJECTS)) { PyBuffer_Release(&d); return PyErr_Format(PyExc_ValueError, "'%s' is not read: graphml, node-link, mtx, nested, newick, nexus, objects, pickle, marshal, java, v8, gob", format); }
    if (graph_opts(names, &o) || parse_write_opts(opts, &wo)) { PyBuffer_Release(&d); return NULL; }
    W5Keep keep = {0}; W5In cols[2], *in = NULL;
    uint32_t n = 0; char err[512] = "", *notes = NULL; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_graph_parse(f, (const uint8_t *)d.buf, (uint64_t)d.len, &o, cols, &n, &keep, &notes, err, sizeof err);
    if (!rc && append) {
        W5Many *s = w5set_open(path, 2, err, sizeof err);
        rc = s ? reorder_in_to_table(s, cols, n, &in, err, sizeof err) : -1;
        if (s) w5set_close(s);
        if (!rc) rc = w5_append(path, in, n, &wo.w, NULL, err, sizeof err);
    } else if (!rc) rc = w5_write(path, cols, n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(in); w5b_keep_free(&keep); free_write_opts(&wo); PyBuffer_Release(&d);
    if (rc) { free(notes); set_vcol_err(err); return NULL; }
    return graph_notes(notes);
}
static PyObject *py_graph_out(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "format", "column", "start", "count", "names", NULL};
    const char *path, *format, *column = NULL; unsigned long long start = 0; long long count = -1; PyObject *names = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zKLO", kwlist, &path, &format, &column, &start, &count, &names)) return NULL;
    W5FileOpt o;
    const int f = w5_file_format(format, NULL);
    if (!f) return PyErr_Format(PyExc_ValueError, "'%s' is none of graphml, node-link, mtx, nested, newick, nexus, dot, edges, nodes, parents", format);
    if (graph_opts(names, &o)) return NULL;
    char err[512] = "", *notes = NULL; uint8_t *text = NULL; uint64_t n = 0; int rc = -1;
    Py_BEGIN_ALLOW_THREADS
    W5Many *s = w5set_open(path, 2, err, sizeof err);
    const int64_t c = s ? w5_file_column(s, f, column, err, sizeof err) : -1;
    if (c >= 0) rc = w5_graph_print(f, s, (uint32_t)c, start, count >= 0 ? (uint64_t)count : start < w5set_rows(s) ? w5set_rows(s) - start : 0, &o, &text, &n, &notes, err, sizeof err);
    if (s) w5set_close(s);
    Py_END_ALLOW_THREADS
    if (rc) { free(notes); set_vcol_err(err); return NULL; }
    PyObject *t = PyBytes_FromStringAndSize((const char *)text, (Py_ssize_t)n), *l = graph_notes(notes);
    free(text);
    if (!t || !l) { Py_XDECREF(t); Py_XDECREF(l); return NULL; }
    return Py_BuildValue("(NN)", t, l);
}
/* numbers without nulls: a memoryview, which numpy takes without a copy. format: as in struct */
static PyObject *arrays_view(const void *p, uint64_t n, int w, const char *format) {
    PyObject *b = PyBytes_FromStringAndSize((const char *)p, (Py_ssize_t)(n * (uint64_t)w)), *m = b ? PyMemoryView_FromObject(b) : NULL, *o = m ? PyObject_CallMethod(m, "cast", "s", format) : NULL;
    Py_XDECREF(b); Py_XDECREF(m);
    return o;
}
/* v, or with nulls a list with None in their places. Takes v */
static PyObject *arrays_nulls(PyObject *v, const uint8_t *valid, uint64_t n) {
    int nulls = 0;
    for (uint64_t r = 0; valid && r < n; r++) nulls |= !valid[r];
    if (!v || !nulls) return v;
    PyObject *l = PyObject_CallMethod(v, "tolist", NULL);
    Py_DECREF(v);
    for (uint64_t r = 0; l && r < n; r++) if (!valid[r]) { Py_INCREF(Py_None); if (PyList_SetItem(l, (Py_ssize_t)r, Py_None)) Py_CLEAR(l); }
    return l;
}
static PyObject *arrays_texts(const uint8_t *b, const uint64_t *e, const uint8_t *valid, uint64_t n) {
    PyObject *l = PyList_New((Py_ssize_t)n);
    for (uint64_t r = 0; l && r < n; r++) {
        const uint64_t a = r ? e[r - 1] : 0;
        PyObject *t = Py_None;
        if (valid && !valid[r]) Py_INCREF(Py_None);
        else t = PyUnicode_DecodeUTF8(e[r] > a ? (const char *)b + a : "", (Py_ssize_t)(e[r] - a), "surrogatepass");
        if (!t) { Py_CLEAR(l); break; }
        PyList_SET_ITEM(l, (Py_ssize_t)r, t);
    }
    return l;
}
static int arrays_put(PyObject *d, const char *key, PyObject *o) { const int bad = !o || PyDict_SetItemString(d, key, o); Py_XDECREF(o); return bad ? -1 : 0; }
/* a column as parse_one_col takes it, with its exact type: numbers {"kind", "values"}, texts a list */
static PyObject *arrays_col(const W5In *c, int masks) {
    static const struct { char k; int w; const char *f, *name; } num[] = {{'i', 1, "b", "i8"}, {'i', 2, "h", "i16"}, {'i', 4, "i", "i32"}, {'i', 8, "q", "i64"}, {'u', 1, "B", "u8"}, {'u', 2, "H", "u16"}, {'u', 4, "I", "u32"}, {'u', 8, "Q", "u64"}, {'f', 4, "f", "f32"}, {'f', 8, "d", "f64"}, {'b', 1, "?", "bool"}};
    PyObject *v, *l;
    if (c->kind == W5I_NUMBERS) {
        size_t z = 0;
        while (z < 11 && (num[z].k != c->nk || num[z].w != c->nw)) z++;
        if (z == 11) return PyErr_Format(PyExc_TypeError, "a field of numbers of the type %c%d is not given as an array", c->nk, 8 * c->nw);
        if (masks && c->valid) return Py_BuildValue("{s:s,s:N,s:N}", "kind", num[z].name, "values", arrays_view(c->values, c->rows, c->nw, num[z].f), "valid", arrays_view(c->valid, c->rows, 1, "?"));
        v = arrays_nulls(arrays_view(c->values, c->rows, c->nw, num[z].f), c->valid, c->rows);
        return v ? Py_BuildValue("{s:s,s:N}", "kind", num[z].name, "values", v) : NULL;
    }
    if (c->kind == W5I_LABELS) {
        if (!(l = arrays_texts(c->lbytes, c->lends, NULL, c->nlevels))) return NULL;
        if (!(v = arrays_nulls(arrays_view(c->codes, c->rows, 4, "I"), c->valid, c->rows))) { Py_DECREF(l); return NULL; }
        return Py_BuildValue("{s:s,s:N,s:N,s:O}", "kind", "labels", "levels", l, "values", v, "ordered", c->ordered ? Py_True : Py_False);
    }
    if (c->kind == W5I_ARRAY && c->arr.code >= 0xE1 && c->arr.code <= 0xE6) {      /* as fill_array_block takes them */
        static const char *const names[] = {"image", "video", "audio", "vector", "matrix", "tensor"};
        const W5Arr *a = &c->arr; char el[8]; uint64_t size = 0;
        PyObject *d;
        snprintf(el, sizeof el, "%c%d", a->ek, 8 * a->ew);
        for (uint64_t r = 0; r < c->rows; r++) {
            uint64_t x = (uint64_t)a->ew;
            if (!a->shape && c->valid && !c->valid[r]) continue;
            for (uint32_t k = 0; k < a->ndim; k++) x *= a->shape ? a->shape[k] : a->shapes[r * a->ndim + k];
            size += x;
        }
        if (!(d = Py_BuildValue("{s:s,s:s,s:I,s:N}", "kind", names[a->code - 0xE1], "element", el, "ndim", (unsigned)a->ndim, "values", arrays_view(a->data, size, 1, "B")))) return NULL;
        if (a->shape) {
            l = PyList_New((Py_ssize_t)a->ndim);
            for (uint32_t k = 0; l && k < a->ndim; k++) { v = PyLong_FromUnsignedLong(a->shape[k]); if (!v) Py_CLEAR(l); else PyList_SET_ITEM(l, (Py_ssize_t)k, v); }
        } else l = arrays_view(a->shapes, c->rows * a->ndim, 4, "I");
        if (arrays_put(d, a->shape ? "shape" : "shapes", l) || (c->valid && arrays_put(d, "valid", arrays_view(c->valid, c->rows, 1, "?")))) { Py_DECREF(d); return NULL; }
        return d;
    }
    if (c->kind == W5I_FILES && ((c->arr.code >= 0xE1 && c->arr.code <= 0xE3) || c->arr.code == W5T_VCOL)) {      /* bytes as they are */
        static const char *const media[] = {"image", "video", "audio"};
        l = PyList_New((Py_ssize_t)c->rows);
        for (uint64_t r = 0; l && r < c->rows; r++) {
            const uint64_t a = r ? c->ends[r - 1] : 0;
            PyObject *t = Py_None;
            if (c->valid && !c->valid[r]) Py_INCREF(Py_None);
            else t = PyBytes_FromStringAndSize(c->ends[r] > a ? (const char *)c->bytes + a : "", (Py_ssize_t)(c->ends[r] - a));
            if (!t) { Py_CLEAR(l); break; }
            PyList_SET_ITEM(l, (Py_ssize_t)r, t);
        }
        return l ? Py_BuildValue("{s:s,s:s,s:N}", "kind", "files", "media", c->arr.code == W5T_VCOL ? "vcol" : media[c->arr.code - 0xE1], "values", l) : NULL;
    }
    if (c->kind != W5I_TEXT && c->kind != W5I_DOCS) return PyErr_Format(PyExc_TypeError, "a field of kind %d is not given as an array", c->kind);
    if (!(l = arrays_texts(c->bytes, c->ends, c->valid, c->rows))) return NULL;
    return c->kind == W5I_DOCS ? Py_BuildValue("{s:s,s:N}", "kind", "json", "values", l) : l;
}
static int arrays_fields(PyObject *d, const char *key, const W5In *f, uint32_t n, int masks) {
    PyObject *o = PyDict_New();
    for (uint32_t k = 0; o && k < n; k++) {
        PyObject *nm = PyUnicode_DecodeUTF8((const char *)f[k].name, (Py_ssize_t)f[k].name_len, "surrogatepass"), *v = nm ? arrays_col(&f[k], masks) : NULL;
        if (!v || PyDict_SetItem(o, nm, v)) Py_CLEAR(o);
        Py_XDECREF(nm); Py_XDECREF(v);
    }
    return arrays_put(d, key, o);
}
static PyObject *arrays_dict(const W5In *c, int masks) {
    PyObject *d = PyDict_New();
    int bad = !d;
#define PUT(key, p, n, w, f) do { if (!bad && (p)) bad = arrays_put(d, key, arrays_view(p, n, w, f)); } while (0)
#define COL(key, x) do { if (!bad && (x)) bad = arrays_put(d, key, arrays_col(x, masks)); } while (0)
    if (!bad && c->kind == W5I_TREE) {
        const W5TreeIn *t = c->tree; const uint64_t n = c->rows ? c->ends[c->rows - 1] : 0;
        bad = arrays_put(d, "kind", PyUnicode_FromString("tree"));
        PUT("ends", c->ends, c->rows, 8, "Q"); PUT("parent", t->parent, n, 8, "q"); PUT("slot", t->slot, n, 8, "Q");
        COL("node_kind", t->kind); COL("node_key", t->key);
        if (!bad) bad = arrays_fields(d, "nodes", t->fields, t->nfields, masks) || arrays_put(d, "many", PyBool_FromLong(t->many));
    } else if (!bad) {
        const W5GraphIn *g = c->graph; const uint64_t m = c->rows ? g->edge_ends[c->rows - 1] : 0;
        bad = arrays_put(d, "kind", PyUnicode_FromString("graph"));
        PUT("node_ends", g->node_ends, c->rows, 8, "Q"); PUT("edge_ends", g->edge_ends, c->rows, 8, "Q");
        if (g->given == W5G_MEMBERS) {
            const uint64_t q = m ? g->member_ends[m - 1] : 0;
            PUT("member_ends", g->member_ends, m, 8, "Q"); PUT("member", g->member, q, 8, "q"); PUT("side", g->side, q, 1, "B");
            if (!bad) bad = arrays_fields(d, "members", g->member_fields, g->n_member_fields, masks);
        } else { PUT("source", g->source, m, 8, "q"); PUT("target", g->target, m, 8, "q"); }
        if (!bad) bad = arrays_put(d, "directed", g->directed == W5G_MIXED ? arrays_view(g->mixed, m, 1, "?") : PyBool_FromLong(g->directed == W5G_DIRECTED));
        COL("node_kind", g->node_kind); COL("node_key", g->node_key); COL("edge_kind", g->edge_kind); COL("edge_key", g->edge_key);
        if (!bad) bad = arrays_fields(d, "nodes", g->node_fields, g->n_node_fields, masks) || arrays_fields(d, "edges", g->edge_fields, g->n_edge_fields, masks);
    }
#undef PUT
#undef COL
    if (!bad && c->valid) bad = arrays_put(d, "valid", arrays_view(c->valid, c->rows, 1, "?"));
    if (bad) { Py_XDECREF(d); return NULL; }
    return d;
}
static PyObject *py_graph_arrays(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "column", "start", "count", "masks", NULL};
    const char *path, *column = NULL; unsigned long long start = 0; long long count = -1; int masks = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|zKLp", kwlist, &path, &column, &start, &count, &masks)) return NULL;
    char err[512] = ""; int rc = -1; W5In in; W5Keep keep = {0}; W5Many *s;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(path, 2, err, sizeof err);
    const int64_t c = s ? w5_file_column(s, W5FILE_DOT, column, err, sizeof err) : -1;      /* of trees or graphs */
    if (c >= 0) {
        const uint64_t have = w5set_rows(s), n = count >= 0 ? (uint64_t)count : start < have ? have - start : 0;
        if (start > have || n > have - start) snprintf(err, sizeof err, "rows out of range");
        else {
            uint64_t *rows = (uint64_t *)keep_alloc(&keep, (size_t)n * 8 + 8);
            for (uint64_t r = 0; rows && r < n; r++) rows[r] = start + r;
            rc = rows ? w5set_arrays(s, (uint32_t)c, rows, n, &in, &keep, err, sizeof err) : -1;
        }
    }
    Py_END_ALLOW_THREADS
    PyObject *d = NULL;
    if (rc) set_vcol_err(err); else d = arrays_dict(&in, masks);
    w5b_keep_free(&keep);
    if (s) w5set_close(s);
    return d;
}

/* edges_once({"source", "target", "edges": {field: column}}, nodes) -> which edges to keep as edges without direction, or None: utils/graphs/graph.h, w5g_once */
static int edges_two(PyObject *spec, const int64_t **s, const int64_t **t, uint64_t *m, W5Keep *keep) {
    *s = *t = NULL; *m = 0;
    if (nested_array(spec, "source", 'i', 8, UINT64_MAX, m, s, keep) || nested_array(spec, "target", 'i', 8, *m, NULL, t, keep)) return -1;
    if (*s && *t) return 0;
    PyErr_SetString(PyExc_ValueError, "edges need 'source' and 'target'");
    return -1;
}
static PyObject *py_edges_once(PyObject *Py_UNUSED(self), PyObject *args) {
    PyObject *spec, *o = NULL; unsigned long long nodes; const int64_t *s, *t; uint64_t m; const W5In *f; uint32_t nf; W5Keep keep = {0}; char err[512] = "";
    if (!PyArg_ParseTuple(args, "O!K", &PyDict_Type, &spec, &nodes)) return NULL;
    if (!edges_two(spec, &s, &t, &m, &keep) && !nested_fields(spec, "edges", m, &f, &nf, &keep)) {
        uint8_t *k = (uint8_t *)keep_alloc(&keep, (size_t)m + 1); int rc = -1;
        Py_BEGIN_ALLOW_THREADS
        if (k) rc = w5g_once(s, t, m, nodes, f, nf, k, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (!k) PyErr_NoMemory(); else if (rc < 0) set_vcol_err(err); else o = rc ? arrays_view(k, m, 1, "?") : Py_NewRef(Py_None);
    }
    w5b_keep_free(&keep);
    return o;
}
static PyObject *py_edges_twice(PyObject *Py_UNUSED(self), PyObject *args) {
    PyObject *spec, *o = NULL; unsigned long long nodes; const int64_t *s, *t; const uint8_t *way = NULL; uint64_t m, n = 0; W5Keep keep = {0}; char err[512] = "";
    if (!PyArg_ParseTuple(args, "O!K", &PyDict_Type, &spec, &nodes)) return NULL;
    if (!edges_two(spec, &s, &t, &m, &keep) && !nested_array(spec, "directed", 'b', 1, m, NULL, &way, &keep)) {
        int64_t *x[3]; int rc = -1;
        for (int k = 0; k < 3; k++) x[k] = (int64_t *)keep_alloc(&keep, (size_t)m * 16 + 8);
        Py_BEGIN_ALLOW_THREADS
        if (x[0] && x[1] && x[2]) rc = w5g_twice(s, t, m, nodes, way, x[0], x[1], x[2], &n, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (rc) set_vcol_err(*err ? err : "out of memory"); else o = Py_BuildValue("(NNN)", arrays_view(x[0], n, 8, "q"), arrays_view(x[1], n, 8, "q"), arrays_view(x[2], n, 8, "q"));
    }
    w5b_keep_free(&keep);
    return o;
}

static PyObject *py_append_file(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "src", "from_fmt", "options", NULL};
    const char *path = NULL, *src = NULL, *from_fmt = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zO", kwlist, &path, &src, &from_fmt, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *cols = NULL, *in = NULL;
    uint32_t n = 0;
    char err[512] = "";
    int rc = -1;
    uint64_t gen = 0;
    Py_BEGIN_ALLOW_THREADS
    rc = read_text_src(src, from_fmt, &cols, &n, &keep, err, sizeof err);
    if (rc >= 0) {
        W5Many *s = w5set_open(path, 2, err, sizeof err);
        if (!s) rc = -1;
        else {
            rc = reorder_in_to_table(s, cols, n, &in, err, sizeof err);
            w5set_close(s);
            if (!rc) rc = w5_append(path, in, n, &wo.w, &gen, err, sizeof err);
        }
    }
    Py_END_ALLOW_THREADS
    free(in);
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(gen);
}

static PyObject *py_update_file(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "start", "src", "from_fmt", "options", NULL};
    const char *path = NULL, *src = NULL, *from_fmt = NULL;
    unsigned long long start = 0;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sKs|zO", kwlist, &path, &start, &src, &from_fmt, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *cols = NULL, *in = NULL;
    uint32_t n = 0;
    char err[512] = "";
    int rc = -1;
    Py_BEGIN_ALLOW_THREADS
    rc = read_text_src(src, from_fmt, &cols, &n, &keep, err, sizeof err);
    if (rc >= 0) {
        W5Many *s = w5set_open(path, 2, err, sizeof err);
        if (!s) rc = -1;
        else {
            rc = reorder_in_to_table(s, cols, n, &in, err, sizeof err);
            w5set_close(s);
            if (!rc) rc = w5_update(path, start, in, n, &wo.w, err, sizeof err);
        }
    }
    Py_END_ALLOW_THREADS
    free(in);
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static PyObject *py_append_columns_file(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "src", "from_fmt", "options", NULL};
    const char *path = NULL, *src = NULL, *from_fmt = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|zO", kwlist, &path, &src, &from_fmt, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;
    W5Keep keep = {0};
    W5In *cols = NULL;
    uint32_t n = 0;
    char err[512] = "";
    int rc = -1;
    uint64_t gen = 0;
    Py_BEGIN_ALLOW_THREADS
    rc = read_text_src(src, from_fmt, &cols, &n, &keep, err, sizeof err);
    if (rc >= 0) rc = w5_append_columns(path, cols, n, &wo.w, &gen, err, sizeof err);
    Py_END_ALLOW_THREADS
    w5b_keep_free(&keep);
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return PyLong_FromUnsignedLongLong(gen);
}

static PyObject *py_configure(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"limit_mb", "untrusted", "no_mmap", NULL};
    PyObject *limit_obj = Py_None, *nommap_obj = Py_None;
    int untrusted = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OpO", kwlist, &limit_obj, &untrusted, &nommap_obj)) return NULL;
    if (untrusted) v9_set_untrusted(1);
    if (limit_obj != Py_None) {
        unsigned long long mb = PyLong_AsUnsignedLongLong(limit_obj);
        if (PyErr_Occurred()) return NULL;
        v9_set_default_limit(mb << 20);
    }
    if (nommap_obj != Py_None) {
        int on = PyObject_IsTrue(nommap_obj);
        if (on < 0) return NULL;
        v9_set_no_mmap(on);
    }
    Py_RETURN_NONE;
}

/* ---------------------------------------------------------------- v5 read_vcol (DuckDB / SDK table load) */

typedef struct {
    char *col;
    int is_null;
    int has_low, has_high;
    char *low, *high;
} LookupCond;

static void free_lookup(LookupCond *c, int n) {
    if (!c) return;
    for (int i = 0; i < n; i++) { free(c[i].col); free(c[i].low); free(c[i].high); }
    free(c);
}

static int lookup_bound_text(PyObject *obj, char **out) {
    if (obj == Py_None) { *out = NULL; return 0; }
    if (PyBool_Check(obj)) {
        *out = v9_strdup(obj == Py_True ? "1" : "0");
        if (!*out) { PyErr_NoMemory(); return -1; }
        return 0;
    }
    return py_text_dup(obj, out);
}

static int parse_lookup(PyObject *lookup_obj, LookupCond **out, int *n) {
    *out = NULL; *n = 0;
    if (!lookup_obj || lookup_obj == Py_None) return 0;
    if (!PyDict_Check(lookup_obj)) {
        PyErr_SetString(PyExc_TypeError, "lookup must be a dict such as {'city': 'lima'}");
        return -1;
    }
    Py_ssize_t nc = PyDict_Size(lookup_obj);
    if (nc <= 0) return 0;
    LookupCond *c = (LookupCond *)calloc((size_t)nc, sizeof *c);
    if (!c) { PyErr_NoMemory(); return -1; }
    PyObject *key, *val;
    Py_ssize_t pos = 0;
    int i = 0;
    while (PyDict_Next(lookup_obj, &pos, &key, &val)) {
        if (py_text_dup(key, &c[i].col)) { free_lookup(c, i + 1); return -1; }
        if (val == Py_None) {
            c[i].is_null = 1;
        } else if (PySequence_Check(val) && !PyUnicode_Check(val) && !PyBytes_Check(val)) {
            PyObject *seq = PySequence_Fast(val, "lookup range must be [low, high]");
            if (!seq) { free_lookup(c, i + 1); return -1; }
            if (PySequence_Fast_GET_SIZE(seq) != 2) {
                Py_DECREF(seq);
                free_lookup(c, i + 1);
                PyErr_SetString(PyExc_ValueError, "a lookup range is a list [low, high]");
                return -1;
            }
            if (lookup_bound_text(PySequence_Fast_GET_ITEM(seq, 0), &c[i].low) ||
                lookup_bound_text(PySequence_Fast_GET_ITEM(seq, 1), &c[i].high)) {
                Py_DECREF(seq); free_lookup(c, i + 1); return -1;
            }
            Py_DECREF(seq);
            c[i].has_low = c[i].low != NULL;
            c[i].has_high = c[i].high != NULL;
        } else {
            if (lookup_bound_text(val, &c[i].low)) { free_lookup(c, i + 1); return -1; }
            c[i].high = v9_strdup(c[i].low);
            if (!c[i].high) { free_lookup(c, i + 1); PyErr_NoMemory(); return -1; }
            c[i].has_low = c[i].has_high = 1;
        }
        i++;
    }
    *out = c;
    *n = i;
    return 0;
}

static int rows_are_null(W5Many *s, uint32_t col, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    uint64_t total = w5set_rows(s);
    W5Val v;
    memset(&v, 0, sizeof v);
    if (w5set_values(s, col, 0, total, &v, err, errlen)) return -1;
    uint64_t *got = (uint64_t *)malloc((total ? total : 1) * sizeof(uint64_t));
    if (!got) { w5v_free(&v); snprintf(err, errlen, "out of memory"); return -1; }
    uint64_t m = 0;
    for (uint64_t r = 0; r < total; r++) {
        int is_null = (v.valid && !v.valid[r]);
        if (!is_null && v.kind == W5V_DATETIME) {
            int64_t x;
            memcpy(&x, v.data + r * 8, 8);
            if (x == INT64_MIN) is_null = 1;
        }
        if (is_null) got[m++] = r;
    }
    w5v_free(&v);
    *rows = got;
    *n = m;
    return 0;
}

static int rows_open_range(W5Many *s, uint32_t col, const char *low, const char *high, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    /* one open end: find against the closed side is not enough for every type, so scan decoded values as text via find on a wide range is unavailable.
     * Decode the column and keep rows whose printed value sits on the closed side. */
    uint64_t total = w5set_rows(s);
    W5Val v;
    memset(&v, 0, sizeof v);
    if (w5set_values(s, col, 0, total, &v, err, errlen)) return -1;
    uint64_t *got = (uint64_t *)malloc((total ? total : 1) * sizeof(uint64_t));
    if (!got) { w5v_free(&v); snprintf(err, errlen, "out of memory"); return -1; }
    uint64_t m = 0;
    for (uint64_t r = 0; r < total; r++) {
        if (v.valid && !v.valid[r]) continue;
        PyObject *pv = w5val_scalar_at(&v, r);
        if (!pv) { free(got); w5v_free(&v); return -1; }
        if (pv == Py_None) { Py_DECREF(pv); continue; }
        char *txt = NULL;
        if (lookup_bound_text(pv, &txt)) { Py_DECREF(pv); free(got); w5v_free(&v); return -1; }
        Py_DECREF(pv);
        int keep = 1;
        if (low && strcmp(txt, low) < 0) keep = 0;
        if (high && strcmp(txt, high) > 0) keep = 0;
        /* numeric compare when both sides look numeric */
        if (keep && (low || high)) {
            char *e1 = NULL, *e2 = NULL, *e3 = NULL;
            double xv = strtod(txt, &e1);
            int numeric = e1 && *e1 == 0 && e1 != txt;
            if (numeric && low) { double lv = strtod(low, &e2); if (e2 && *e2 == 0) keep = xv >= lv; }
            if (keep && numeric && high) { double hv = strtod(high, &e3); if (e3 && *e3 == 0) keep = xv <= hv; }
        }
        free(txt);
        if (keep) got[m++] = r;
    }
    w5v_free(&v);
    *rows = got;
    *n = m;
    return 0;
}

static int apply_lookup(W5Many *s, LookupCond *conds, int nc, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    for (int k = 0; k < nc; k++) {
        int64_t col = w5set_find_col(s, (const uint8_t *)conds[k].col, (uint32_t)strlen(conds[k].col));
        if (col < 0) { snprintf(err, errlen, "no column '%s'", conds[k].col); return -1; }
        uint64_t *got = NULL, m = 0;
        int rc;
        if (conds[k].is_null) rc = rows_are_null(s, (uint32_t)col, &got, &m, err, errlen);
        else if (conds[k].has_low && conds[k].has_high)
            rc = w5set_find(s, (uint32_t)col, (const uint8_t *)conds[k].low, (uint64_t)strlen(conds[k].low),
                            (const uint8_t *)conds[k].high, (uint64_t)strlen(conds[k].high), &got, &m, err, errlen);
        else rc = rows_open_range(s, (uint32_t)col, conds[k].has_low ? conds[k].low : NULL,
                                  conds[k].has_high ? conds[k].high : NULL, &got, &m, err, errlen);
        if (rc) { free(got); return -1; }
        if (!k) { *rows = got; *n = m; continue; }
        uint64_t a = 0, b = 0, o = 0;
        while (a < *n && b < m) {
            if ((*rows)[a] < got[b]) a++;
            else if ((*rows)[a] > got[b]) b++;
            else { (*rows)[o++] = (*rows)[a]; a++; b++; }
        }
        *n = o;
        free(got);
    }
    if (nc && !*rows) {
        *rows = (uint64_t *)malloc(sizeof(uint64_t));
        if (!*rows) { snprintf(err, errlen, "out of memory"); return -1; }
    }
    return 0;
}

static PyObject *gather_rows(PyObject *full, const uint64_t *rows, uint64_t n) {
    PyObject *out = PyList_New((Py_ssize_t)n);
    if (!out) return NULL;
    Py_ssize_t len = PyList_Size(full);
    for (uint64_t i = 0; i < n; i++) {
        if (rows[i] >= (uint64_t)len) {
            Py_DECREF(out);
            PyErr_SetString(PyExc_RuntimeError, "lookup row is out of range");
            return NULL;
        }
        PyObject *it = PyList_GET_ITEM(full, (Py_ssize_t)rows[i]);
        Py_INCREF(it);
        PyList_SET_ITEM(out, (Py_ssize_t)i, it);
    }
    return out;
}

static PyObject *py_read_vcol(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "columns", "lookup", "profile", NULL};
    const char *path = NULL;
    PyObject *cols_obj = Py_None, *lookup_obj = Py_None;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OOi", kwlist, &path, &cols_obj, &lookup_obj, &profile)) return NULL;

    LookupCond *lookup = NULL;
    int nlookup = 0;
    if (parse_lookup(lookup_obj, &lookup, &nlookup)) return NULL;

    char err[512] = "";
    W5Many *s = NULL;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open(path, profile, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { free_lookup(lookup, nlookup); set_vcol_err(err); return NULL; }

    uint32_t nc = 0, *cids = NULL;
    if (resolve_col_ids(s, cols_obj, &cids, &nc)) { free_lookup(lookup, nlookup); w5set_close(s); return NULL; }

    uint64_t *rows = NULL, nrows = 0;
    int filtered = nlookup > 0;
    if (filtered) {
        if (apply_lookup(s, lookup, nlookup, &rows, &nrows, err, sizeof err)) {
            free(rows); free(cids); free_lookup(lookup, nlookup); w5set_close(s);
            if (!PyErr_Occurred()) set_vcol_err(err);
            return NULL;
        }
    }
    free_lookup(lookup, nlookup);

    uint64_t total = w5set_rows(s);
    W5Val *outs = (W5Val *)calloc(nc ? nc : 1, sizeof *outs);
    if (!outs) { free(rows); free(cids); w5set_close(s); return PyErr_NoMemory(); }
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_read_columns(s, cids, nc, 0, total, 0, outs, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { free(outs); free(rows); free(cids); w5set_close(s); set_vcol_err(err); return NULL; }

    PyObject *res = PyDict_New();
    if (!res) {
        for (uint32_t i = 0; i < nc; i++) w5v_free(&outs[i]);
        free(outs); free(rows); free(cids); w5set_close(s); return NULL;
    }
    for (uint32_t i = 0; i < nc; i++) {
        PyObject *pv = w5val_to_py(&outs[i]);
        w5v_free(&outs[i]);
        if (!pv) { Py_DECREF(res); free(outs); free(rows); free(cids); w5set_close(s); return NULL; }
        if (filtered) {
            PyObject *sel = gather_rows(pv, rows, nrows);
            Py_DECREF(pv);
            pv = sel;
            if (!pv) { Py_DECREF(res); free(outs); free(rows); free(cids); w5set_close(s); return NULL; }
        }
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, cids[i], &nl);
        PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        if (!k) { Py_DECREF(pv); Py_DECREF(res); free(outs); free(rows); free(cids); w5set_close(s); return NULL; }
        PyDict_SetItem(res, k, pv);
        Py_DECREF(k);
        Py_DECREF(pv);
    }
    free(outs); free(rows); free(cids);
    w5set_close(s);
    return res;
}

/* ---- Phase 1–4 Backend Extensions (stats, schema_diff, take, filter, delete_rows, upsert, Arrow C Data) */

static PyObject *py_version(PyObject *Py_UNUSED(self), PyObject *Py_UNUSED(ignored)) {
    return PyUnicode_FromString(w5_version());
}

static PyObject *py_capabilities(PyObject *Py_UNUSED(self), PyObject *Py_UNUSED(ignored)) {
    return PyLong_FromUnsignedLongLong((unsigned long long)w5_capabilities());
}

static PyObject *py_stats(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "profile", NULL};
    const char *path = NULL;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|i", kwlist, &path, &profile)) return NULL;
    char err[256] = "";
    W5Many *s = NOGIL_P(w5set_open(path, profile, err, sizeof err));
    if (!s) { set_vcol_err(err); return NULL; }
    W5FileStats st;
    int rc = w5set_stats(s, &st, err, sizeof err);
    w5set_close(s);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    PyObject *integ = Py_BuildValue(
        "{s:y#,s:y#,s:y#,s:K,s:K,s:K,s:K,s:K,s:K}",
        "hdr_sha256", (const char *)st.integrity.hdr_sha256, (Py_ssize_t)32,
        "meta_sha256", (const char *)st.integrity.meta_sha256, (Py_ssize_t)32,
        "data_sha256", (const char *)st.integrity.data_sha256, (Py_ssize_t)32,
        "hdr_ecc_start", (unsigned long long)st.integrity.hdr_ecc_start,
        "hdr_ecc_size", (unsigned long long)st.integrity.hdr_ecc_size,
        "meta_ecc_start", (unsigned long long)st.integrity.meta_ecc_start,
        "meta_ecc_size", (unsigned long long)st.integrity.meta_ecc_size,
        "data_ecc_start", (unsigned long long)st.integrity.data_ecc_start,
        "data_ecc_size", (unsigned long long)st.integrity.data_ecc_size
    );
    if (!integ) return NULL;
    PyObject *res = Py_BuildValue(
        "{s:K,s:K,s:K,s:K,s:I,s:I,s:I,s:O,s:O,s:N}",
        "file_bytes", (unsigned long long)st.file_bytes,
        "logical_bytes", (unsigned long long)st.logical_bytes,
        "rows", (unsigned long long)st.rows,
        "fec_bytes", (unsigned long long)st.fec_bytes,
        "ncols", st.ncols,
        "nsegments", st.nsegments,
        "ngroups", st.ngroups,
        "is_container", st.is_container ? Py_True : Py_False,
        "has_fec", st.has_fec ? Py_True : Py_False,
        "integrity", integ
    );
    if (!res) Py_DECREF(integ);
    return res;
}

static int64_t py_resolve_col_idx(const W5Many *s, PyObject *col_obj) {
    if (PyLong_Check(col_obj)) {
        long long idx = PyLong_AsLongLong(col_obj);
        if (idx < 0 || (uint64_t)idx >= w5set_ncols(s)) {
            PyErr_SetString(PyExc_IndexError, "column index out of range");
            return -1;
        }
        return (int64_t)idx;
    }
    if (PyUnicode_Check(col_obj)) {
        Py_ssize_t nl = 0;
        const char *nm = PyUnicode_AsUTF8AndSize(col_obj, &nl);
        if (!nm) return -1;
        int64_t idx = w5set_find_col((W5Many *)(uintptr_t)s, (const uint8_t *)nm, (uint32_t)nl);
        if (idx < 0) {
            PyErr_Format(PyExc_KeyError, "column '%s' not found", nm);
            return -1;
        }
        return idx;
    }
    PyErr_SetString(PyExc_TypeError, "column must be int or str");
    return -1;
}

static PyObject *py_col_info(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "col", "profile", NULL};
    const char *path = NULL;
    PyObject *col_obj = NULL;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|i", kwlist, &path, &col_obj, &profile)) return NULL;
    char err[256] = "";
    W5Many *s = NOGIL_P(w5set_open(path, profile, err, sizeof err));
    if (!s) { set_vcol_err(err); return NULL; }
    int64_t idx = py_resolve_col_idx(s, col_obj);
    if (idx < 0) { w5set_close(s); return NULL; }
    W5ColInfo ci;
    int rc = w5set_col_info(s, (uint32_t)idx, &ci);
    w5set_close(s);
    if (rc != 0) { set_vcol_err("col_info failed"); return NULL; }
    return Py_BuildValue(
        "{s:s#,s:I,s:s,s:I,s:I,s:K,s:K,s:O,s:O}",
        "name", (const char *)ci.name, (Py_ssize_t)ci.name_len,
        "dtype", ci.dtype,
        "type_name", w5r_type_name(ci.dtype),
        "group_id", ci.group_id,
        "nsegments", ci.nsegments,
        "width", (unsigned long long)ci.width,
        "nulls", (unsigned long long)ci.nulls,
        "has_hashdir", ci.has_hashdir ? Py_True : Py_False,
        "has_timetree", ci.has_timetree ? Py_True : Py_False
    );
}

static PyObject *py_schema_diff(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *pa = NULL, *pb = NULL;
    if (!PyArg_ParseTuple(args, "ss", &pa, &pb)) return NULL;
    char err[256] = "";
    W5Many *sa = w5set_open(pa, 2, err, sizeof err);
    if (!sa) { set_vcol_err(err); return NULL; }
    W5Many *sb = w5set_open(pb, 2, err, sizeof err);
    if (!sb) { w5set_close(sa); set_vcol_err(err); return NULL; }
    WJBuf buf = {0};
    int rc = w5_schema_diff(sa, sb, &buf);
    w5set_close(sa);
    w5set_close(sb);
    if (rc != 0) { free(buf.p); set_vcol_err("schema_diff failed"); return NULL; }
    PyObject *out = PyUnicode_FromStringAndSize((const char *)buf.p, (Py_ssize_t)buf.n);
    free(buf.p);
    return out;
}

static PyObject *py_take(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "row_ids", "cols", "profile", NULL};
    const char *path = NULL;
    PyObject *ids_obj = NULL, *cols_obj = Py_None;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|Oi", kwlist, &path, &ids_obj, &cols_obj, &profile)) return NULL;
    uint64_t nrows = 0, *row_ids = u64_from_py(ids_obj, &nrows);
    if (!row_ids) return NULL;
    char err[256] = "";
    W5Many *s = NOGIL_P(w5set_open(path, profile, err, sizeof err));
    if (!s) { free(row_ids); set_vcol_err(err); return NULL; }

    uint32_t nc = 0, *cidx = NULL;
    if (cols_obj == Py_None) {
        nc = w5set_ncols(s);
        cidx = (uint32_t *)malloc((nc ? nc : 1) * sizeof(uint32_t));
        for (uint32_t i = 0; i < nc; i++) cidx[i] = i;
    } else {
        PyObject *cseq = PySequence_Fast(cols_obj, "cols must be a sequence");
        if (!cseq) { free(row_ids); w5set_close(s); return NULL; }
        nc = (uint32_t)PySequence_Fast_GET_SIZE(cseq);
        cidx = (uint32_t *)malloc((nc ? nc : 1) * sizeof(uint32_t));
        for (uint32_t i = 0; i < nc; i++) {
            int64_t idx = py_resolve_col_idx(s, PySequence_Fast_GET_ITEM(cseq, (Py_ssize_t)i));
            if (idx < 0) { Py_DECREF(cseq); free(cidx); free(row_ids); w5set_close(s); return NULL; }
            cidx[i] = (uint32_t)idx;
        }
        Py_DECREF(cseq);
    }

    W5Val *vals = (W5Val *)calloc((nc ? nc : 1), sizeof(W5Val));
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_take(s, cidx, nc, row_ids, nrows, vals, err, sizeof err);
    Py_END_ALLOW_THREADS
    free(row_ids);
    if (rc != 0) { free(vals); free(cidx); w5set_close(s); set_vcol_err(err); return NULL; }
    PyObject *d = PyDict_New();
    for (uint32_t i = 0; i < nc && d; i++) {
        uint32_t nl = 0;
        const uint8_t *nm = w5set_col_name(s, cidx[i], &nl);
        PyObject *k = PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl);
        PyObject *v = w5val_to_py(&vals[i]);
        w5v_free(&vals[i]);
        if (k && v) PyDict_SetItem(d, k, v);
        Py_XDECREF(k);
        Py_XDECREF(v);
    }
    free(vals);
    free(cidx);
    w5set_close(s);
    return d;
}

static int py_parse_pred_op(PyObject *obj, uint8_t *out) {
    if (PyLong_Check(obj)) {
        long v = PyLong_AsLong(obj);
        if (v < 0 || v > W5_OP_PREFIX) { PyErr_SetString(PyExc_ValueError, "invalid predicate op"); return -1; }
        *out = (uint8_t)v;
        return 0;
    }
    if (PyUnicode_Check(obj)) {
        const char *s = PyUnicode_AsUTF8(obj);
        if (!s) return -1;
        if (!v9_strcasecmp(s, "eq") || !strcmp(s, "==")) *out = W5_OP_EQ;
        else if (!v9_strcasecmp(s, "ne") || !strcmp(s, "!=")) *out = W5_OP_NE;
        else if (!v9_strcasecmp(s, "lt") || !strcmp(s, "<")) *out = W5_OP_LT;
        else if (!v9_strcasecmp(s, "le") || !strcmp(s, "<=")) *out = W5_OP_LE;
        else if (!v9_strcasecmp(s, "gt") || !strcmp(s, ">")) *out = W5_OP_GT;
        else if (!v9_strcasecmp(s, "ge") || !strcmp(s, ">=")) *out = W5_OP_GE;
        else if (!v9_strcasecmp(s, "between")) *out = W5_OP_BETWEEN;
        else if (!v9_strcasecmp(s, "is_null")) *out = W5_OP_IS_NULL;
        else if (!v9_strcasecmp(s, "is_not_null")) *out = W5_OP_IS_NOT_NULL;
        else if (!v9_strcasecmp(s, "prefix")) *out = W5_OP_PREFIX;
        else { PyErr_Format(PyExc_ValueError, "unknown predicate op '%s'", s); return -1; }
        return 0;
    }
    PyErr_SetString(PyExc_TypeError, "predicate op must be int or str");
    return -1;
}

/* [(col, op[, val[, val2]])] -> tests; everything stays in keep */
static int parse_preds(W5Many *s, PyObject *obj, W5Pred **out, uint32_t *n, W5Keep *keep) {
    *out = NULL; *n = 0;
    if (!obj || obj == Py_None) return 0;
    PyObject *seq = PySequence_Fast(obj, "preds must be a sequence of tuples");
    if (!seq) return -1;
    Py_ssize_t np = PySequence_Fast_GET_SIZE(seq);
    W5Pred *p = (W5Pred *)keep_alloc(keep, (size_t)(np ? np : 1) * sizeof *p);
    if (!p) { Py_DECREF(seq); PyErr_NoMemory(); return -1; }
    memset(p, 0, (size_t)(np ? np : 1) * sizeof *p);
    int bad = 0;
    for (Py_ssize_t i = 0; i < np && !bad; i++) {
        PyObject *t = PySequence_Fast(PySequence_Fast_GET_ITEM(seq, i), "each predicate must be (col, op[, val[, val2]])");
        if (!t) { bad = 1; break; }
        Py_ssize_t tl = PySequence_Fast_GET_SIZE(t);
        if (tl < 2) { PyErr_SetString(PyExc_ValueError, "predicate tuple needs at least (col, op)"); bad = 1; }
        int64_t c = bad ? -1 : py_resolve_col_idx(s, PySequence_Fast_GET_ITEM(t, 0));
        if (c < 0 || py_parse_pred_op(PySequence_Fast_GET_ITEM(t, 1), &p[i].op) != 0) bad = 1;
        p[i].col = (uint32_t)c;
        for (Py_ssize_t k = 2; k < 4 && k < tl && !bad; k++) {
            PyObject *v = PySequence_Fast_GET_ITEM(t, k);
            if (v == Py_None) continue;
            uint64_t len = 0;
            PyObject *vs = PyUnicode_Check(v) ? Py_NewRef(v) : PyObject_Str(v);
            const char *q = vs ? keep_text(keep, vs, &len) : NULL;
            Py_XDECREF(vs);
            if (!q) { bad = 1; break; }
            if (k == 2) { p[i].val = (const uint8_t *)q; p[i].val_len = len; } else { p[i].val2 = (const uint8_t *)q; p[i].val2_len = len; }
        }
        Py_DECREF(t);
    }
    Py_DECREF(seq);
    if (bad) return -1;
    *out = p; *n = (uint32_t)np;
    return 0;
}
static PyObject *py_filter(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "preds", "match_all", "profile", NULL};
    const char *path = NULL;
    PyObject *preds_obj = NULL;
    int match_all = 1, profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|pi", kwlist, &path, &preds_obj, &match_all, &profile)) return NULL;
    char err[256] = "";
    W5Many *s = NOGIL_P(w5set_open(path, profile, err, sizeof err));
    if (!s) { set_vcol_err(err); return NULL; }
    W5Keep keep = {0}; W5Pred *preds; uint32_t np;
    if (parse_preds(s, preds_obj, &preds, &np, &keep)) { w5b_keep_free(&keep); w5set_close(s); return NULL; }
    uint64_t *rows = NULL, rn = 0;
    int rc = w5set_filter(s, preds, np, match_all, &rows, &rn, err, sizeof err);
    w5b_keep_free(&keep); w5set_close(s);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    PyObject *out = u64_arr_to_py(rows, rn);
    free(rows);
    return out;
}

static PyObject *py_delete_rows(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "row_ids", "options", NULL};
    const char *path = NULL;
    PyObject *ids_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &ids_obj, &opts_obj)) return NULL;
    PyObject *seq = PySequence_Fast(ids_obj, "row_ids must be a sequence");
    if (!seq) return NULL;
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    uint64_t *row_ids = (uint64_t *)malloc((size_t)(n ? n : 1) * sizeof(uint64_t));
    for (Py_ssize_t i = 0; i < n; i++) {
        row_ids[i] = (uint64_t)PyLong_AsUnsignedLongLong(PySequence_Fast_GET_ITEM(seq, i));
        if (PyErr_Occurred()) { free(row_ids); Py_DECREF(seq); return NULL; }
    }
    Py_DECREF(seq);
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo) != 0) { free(row_ids); return NULL; }
    char err[256] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_delete_rows(path, row_ids, (uint64_t)n, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    free(row_ids);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    return made_version(wo.made);
}

static PyObject *py_upsert(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "key_col", "columns", "options", NULL};
    const char *path = NULL, *key_col = NULL;
    PyObject *cols_obj = NULL, *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ssO|O", kwlist, &path, &key_col, &cols_obj, &opts_obj)) return NULL;
    W5In *in = NULL;
    uint32_t nc = 0;
    W5Keep keep = {0};
    if (py_to_w5in_list(cols_obj, &in, &nc, &keep) != 0) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo) != 0) { w5b_keep_free(&keep); return NULL; }
    char err[256] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_upsert(path, key_col, in, nc, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    w5b_keep_free(&keep);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    return made_version(wo.made);
}

/* ---- changes and versions: every function has the shape (path, ..., options) */
static PyObject *py_update_rows(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "rows", "columns", "options", NULL};
    const char *path = NULL;
    PyObject *rows_obj = NULL, *cols_obj = NULL, *opts = Py_None, *out = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sOO|O", kwlist, &path, &rows_obj, &cols_obj, &opts)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts, &wo)) return NULL;
    W5Keep keep = {0}; W5In *in = NULL; uint32_t n = 0;
    uint64_t m = 0, *r = u64_from_py(rows_obj, &m);
    if (r && !py_to_w5in_list(cols_obj, &in, &n, &keep)) {
        if (!PyErr_Occurred()) {
            char err[512] = ""; int rc;
            Py_BEGIN_ALLOW_THREADS
            rc = w5_update_rows(path, r, m, in, n, &wo.w, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc) set_vcol_err(err); else out = made_version(wo.made);
        }
    }
    free(r); w5b_keep_free(&keep); free_write_opts(&wo);
    return out;
}
/* apply(path, ops, options): ops are ("append", columns), ("update", rows, columns), ("delete", rows) and ("upsert", key, columns) */
/* [('append', columns), ('update', rows, columns), ('delete', rows), ('upsert', key, columns)] -> W5Op. ops_free also after a failure */
typedef struct { W5Op *op; W5Keep *keep; Py_ssize_t n; PyObject *seq; } PyOps;
static void ops_free(PyOps *p) {
    for (Py_ssize_t q = 0; q < p->n && p->op && p->keep; q++) { free((void *)(uintptr_t)p->op[q].rows); w5b_keep_free(&p->keep[q]); }
    free(p->op); free(p->keep); Py_XDECREF(p->seq);
}
static int ops_from_py(PyObject *oo, PyOps *p) {
    memset(p, 0, sizeof *p);
    if (!(p->seq = PySequence_Fast(oo, "ops must be a sequence of tuples"))) return -1;
    Py_ssize_t n = p->n = PySequence_Fast_GET_SIZE(p->seq), k = 0;
    p->op = (W5Op *)calloc((size_t)n + 1, sizeof *p->op); p->keep = (W5Keep *)calloc((size_t)n + 1, sizeof *p->keep);
    if (!p->op || !p->keep) { PyErr_NoMemory(); return -1; }
    for (; k < n; k++) {
        PyObject *t = PySequence_Fast_GET_ITEM(p->seq, k); W5Op *o = &p->op[k];
        Py_ssize_t len = PyTuple_Check(t) ? PyTuple_GET_SIZE(t) : 0;
        const char *what = len ? PyUnicode_AsUTF8(PyTuple_GET_ITEM(t, 0)) : NULL;
        PyErr_Clear();
        o->op = !what ? 0 : !strcmp(what, "append") && len == 2 ? W5OP_APPEND : !strcmp(what, "update") && len == 3 ? W5OP_UPDATE : !strcmp(what, "delete") && len == 2 ? W5OP_DELETE : !strcmp(what, "upsert") && len == 3 ? W5OP_UPSERT : 0;
        if (!o->op) { PyErr_SetString(PyExc_ValueError, "an operation is ('append', columns), ('update', rows, columns), ('delete', rows) or ('upsert', key, columns)"); break; }
        if (o->op == W5OP_UPDATE || o->op == W5OP_DELETE) { if (!(o->rows = u64_from_py(PyTuple_GET_ITEM(t, 1), &o->nrows))) break; }
        if (o->op == W5OP_UPSERT && !(o->key = PyUnicode_AsUTF8(PyTuple_GET_ITEM(t, 1)))) break;
        W5In *in = NULL;
        if (o->op != W5OP_DELETE && py_to_w5in_list(PyTuple_GET_ITEM(t, len - 1), &in, &o->ncols, &p->keep[k])) break;
        o->in = in;
    }
    return PyErr_Occurred() ? -1 : 0;
}
static PyObject *py_apply(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *words[] = {"path", "ops", "options", NULL};
    const char *path; PyObject *oo, *opts = Py_None, *out = NULL; PyWriteOpts wo; PyOps p;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", words, &path, &oo, &opts) || parse_write_opts(opts, &wo)) return NULL;
    if (!ops_from_py(oo, &p)) {
        char err[512] = ""; int rc;
        Py_BEGIN_ALLOW_THREADS
        rc = w5_apply(path, p.op, (uint32_t)p.n, &wo.w, err, sizeof err);
        Py_END_ALLOW_THREADS
        if (rc) set_vcol_err(err); else out = made_version(wo.made);
    }
    ops_free(&p); free_write_opts(&wo);
    return out;
}
static PyObject *py_drop_columns(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "names", "options", NULL};
    const char *path = NULL;
    PyObject *names = NULL, *opts = Py_None, *out = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|O", kwlist, &path, &names, &opts)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts, &wo)) return NULL;
    PyObject *seq = PySequence_Fast(names, "names must be a sequence");
    if (seq) {
        Py_ssize_t m = PySequence_Fast_GET_SIZE(seq);
        const char **a = (const char **)keep_alloc(&wo.keep, (size_t)(m + 1) * sizeof *a);
        for (Py_ssize_t k = 0; a && k < m && !PyErr_Occurred(); k++) a[k] = keep_text(&wo.keep, PySequence_Fast_GET_ITEM(seq, k), NULL);
        if (!a) PyErr_NoMemory();
        if (!PyErr_Occurred()) {
            char err[512] = ""; int rc;
            Py_BEGIN_ALLOW_THREADS
            rc = w5_drop_columns(path, a, (uint32_t)m, &wo.w, err, sizeof err);
            Py_END_ALLOW_THREADS
            if (rc) set_vcol_err(err); else out = made_version(wo.made);
        }
        Py_DECREF(seq);
    }
    free_write_opts(&wo);
    return out;
}
static PyObject *py_versions(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    W5VersionInfo *v = NULL; uint32_t n = 0;
    char err[512] = "";
    if (NOGIL(w5_versions(path, &v, &n, err, sizeof err))) { set_vcol_err(err); return NULL; }
    PyObject *l = PyList_New(0);
    for (uint32_t k = 0; l && k < n; k++) {
        PyObject *d = Py_BuildValue("{s:K,s:K,s:K,s:L,s:O,s:z,s:z,s:z,s:L}", "version", (unsigned long long)v[k].version, "rows", (unsigned long long)v[k].rows, "bytes", (unsigned long long)v[k].bytes, "time", (long long)v[k].time, "pending", v[k].pending ? Py_True : Py_False, "what", v[k].what, "label", v[k].label, "scope", v[k].scope, "until", (long long)v[k].until);
        if (!d || PyList_Append(l, d)) { Py_XDECREF(d); Py_CLEAR(l); break; }
        Py_DECREF(d);
    }
    w5_versions_free(v, n);
    return l;
}
static PyObject *py_versions_drop(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "before", "options", NULL};
    const char *path = NULL; unsigned long long before = 0; PyObject *opts = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sK|O", kwlist, &path, &before, &opts)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts, &wo)) return NULL;
    char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_versions_drop(path, before, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *py_versions_pack(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "deep", "options", NULL};
    const char *path = NULL; unsigned int deep = 0; PyObject *opts = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|IO", kwlist, &path, &deep, &opts)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts, &wo)) return NULL;
    char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_versions_pack(path, deep, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *py_changes_pending(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL; uint64_t c = 0, b = 0; char err[512] = "";
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    if (NOGIL(w5_changes_pending(path, &c, &b, err, sizeof err))) { set_vcol_err(err); return NULL; }
    return Py_BuildValue("(KK)", (unsigned long long)c, (unsigned long long)b);
}
static PyObject *buf_result(int rc, WJBuf *b, const char *err) {
    PyObject *o = NULL;
    if (rc) set_vcol_err(err); else o = PyUnicode_FromStringAndSize((const char *)b->p, (Py_ssize_t)b->n);
    free(b->p);
    return o;
}
static PyObject *py_diff(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "from_version", "to_version", "scope", NULL};
    const char *path = NULL, *scope = NULL; unsigned long long a = 0, b = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sK|Kz", kwlist, &path, &a, &b, &scope)) return NULL;
    WJBuf o = {0}; char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_diff(path, a, b, scope, &o, err, sizeof err);
    Py_END_ALLOW_THREADS
    return buf_result(rc, &o, err);
}
static PyObject *py_restore(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "version", "scope", "options", NULL};
    const char *path = NULL, *scope = NULL; unsigned long long v = 0; PyObject *opts = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sK|zO", kwlist, &path, &v, &scope, &opts)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts, &wo)) return NULL;
    char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_restore(path, v, scope, &wo.w, err, sizeof err);
    Py_END_ALLOW_THREADS
    uint64_t made = wo.made;
    free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    return made_version(made);
}
static PyObject *py_scope_save(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL, *name = NULL; PyObject *o = NULL;
    if (!PyArg_ParseTuple(args, "ssO", &path, &name, &o)) return NULL;
    W5Scope sc = {0}; W5Keep k = {0}; char err[512] = "";
    if (parse_scope(o, &sc, &k)) { w5b_keep_free(&k); return NULL; }
    int rc = NOGIL(w5_scope_save(path, name, &sc, err, sizeof err));
    w5b_keep_free(&k);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *py_scope_drop(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL, *name = NULL; char err[512] = "";
    if (!PyArg_ParseTuple(args, "ss", &path, &name)) return NULL;
    if (NOGIL(w5_scope_drop(path, name, err, sizeof err))) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *py_scopes(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL; char err[512] = ""; WJBuf o = {0};
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    return buf_result(NOGIL(w5_scopes(path, &o, err, sizeof err)), &o, err);
}

static void py_arrow_schema_capsule_dtor(PyObject *cap) {
    struct ArrowSchema *sc = (struct ArrowSchema *)PyCapsule_GetPointer(cap, "arrow_schema");
    if (sc) {
        if (sc->release) sc->release(sc);
        free(sc);
    }
}

static void py_arrow_array_capsule_dtor(PyObject *cap) {
    struct ArrowArray *ar = (struct ArrowArray *)PyCapsule_GetPointer(cap, "arrow_array");
    if (ar) {
        if (ar->release) ar->release(ar);
        free(ar);
    }
}

static PyObject *py_export_arrow_capsule(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "cols", "start", "count", "profile", "paths", NULL};
    const char *path = NULL;
    PyObject *cols_obj = Py_None, *count_obj = Py_None;
    unsigned long long start = 0;
    int profile = 2, paths = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OKOip", kwlist, &path, &cols_obj, &start, &count_obj, &profile, &paths)) return NULL;
    char err[256] = "";
    W5Many *s = NOGIL_P(w5set_open(path, profile, err, sizeof err));
    if (!s) { set_vcol_err(err); return NULL; }
    uint64_t rows = w5set_rows(s);
    uint64_t count = (count_obj == Py_None) ? (start < rows ? rows - start : 0) : (uint64_t)PyLong_AsUnsignedLongLong(count_obj);
    if (PyErr_Occurred()) { w5set_close(s); return NULL; }
    uint32_t nc = 0, *cidx = NULL;
    if (cols_obj != Py_None) {
        PyObject *cseq = PySequence_Fast(cols_obj, "cols must be a sequence");
        if (!cseq) { w5set_close(s); return NULL; }
        nc = (uint32_t)PySequence_Fast_GET_SIZE(cseq);
        cidx = (uint32_t *)malloc((nc ? nc : 1) * sizeof(uint32_t));
        for (uint32_t i = 0; i < nc; i++) {
            int64_t idx = py_resolve_col_idx(s, PySequence_Fast_GET_ITEM(cseq, (Py_ssize_t)i));
            if (idx < 0) { Py_DECREF(cseq); free(cidx); w5set_close(s); return NULL; }
            cidx[i] = (uint32_t)idx;
        }
        Py_DECREF(cseq);
    }
    struct ArrowSchema *sc = (struct ArrowSchema *)calloc(1, sizeof *sc);
    struct ArrowArray *ar = (struct ArrowArray *)calloc(1, sizeof *ar);
    int rc = w5set_export_arrow_docs(s, cidx, nc, (uint64_t)start, count, paths, sc, ar, err, sizeof err);
    free(cidx);
    w5set_close(s);
    if (rc != 0) { free(sc); free(ar); set_vcol_err(err); return NULL; }
    PyObject *sc_cap = PyCapsule_New(sc, "arrow_schema", py_arrow_schema_capsule_dtor);
    PyObject *ar_cap = PyCapsule_New(ar, "arrow_array", py_arrow_array_capsule_dtor);
    if (!sc_cap || !ar_cap) {
        if (sc_cap) Py_DECREF(sc_cap); else { if (sc->release) sc->release(sc); free(sc); }
        if (ar_cap) Py_DECREF(ar_cap); else { if (ar->release) ar->release(ar); free(ar); }
        return NULL;
    }
    PyObject *tup = PyTuple_Pack(2, sc_cap, ar_cap);
    Py_DECREF(sc_cap);
    Py_DECREF(ar_cap);
    return tup;
}

/* ---------------------------------------------------------------- streams: a scan in batches, a value in pieces, a writer */

#define BUSY(o) do { if ((o)->busy) { PyErr_SetString(PyExc_RuntimeError, "another thread is using this object"); return NULL; } } while (0)
/* a call into the library without the interpreter lock; one thread at a time for each object */
#define RUN(o, expr) do { (o)->busy = 1; Py_BEGIN_ALLOW_THREADS expr; Py_END_ALLOW_THREADS (o)->busy = 0; } while (0)

static const char scan_format[] = "s|OKOKKOpiKi";
static char *scan_words[] = {"path", "cols", "start", "count", "batch_rows", "batch_bytes", "filter", "match_all", "profile", "version", "threads", NULL};
typedef struct { const char *path; W5ScanOpt o; int profile; unsigned long long version; uint32_t *cols; W5Keep keep; } ScanArgs;
/* the table and the options of a scan; NULL with an exception */
static W5Many *scan_args(PyObject *args, PyObject *kw, ScanArgs *a) {
    PyObject *cols = Py_None, *count = Py_None, *filter = Py_None; unsigned long long start = 0, rows = 0, bytes = 0; int all = 1, threads = 0;
    memset(a, 0, sizeof *a);
    a->profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, scan_format, scan_words, &a->path, &cols, &start, &count, &rows, &bytes, &filter, &all, &a->profile, &a->version, &threads)) return NULL;
    char err[512] = "";
    W5Many *s;
    Py_BEGIN_ALLOW_THREADS
    s = w5set_open_at(a->path, a->profile, a->version, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!s) { set_vcol_err(err); return NULL; }
    a->o = (W5ScanOpt){.start = start, .batch_rows = rows, .batch_bytes = bytes, .match_any = !all, .threads = threads};
    uint64_t total = w5set_rows(s), n = count == Py_None ? 0 : PyLong_AsUnsignedLongLong(count);
    if (!PyErr_Occurred() && !resolve_col_ids(s, cols, &a->cols, &a->o.nc) && !parse_preds(s, filter, (W5Pred **)&a->o.preds, &a->o.npreds, &a->keep)) {
        a->o.cols = a->cols;
        if (start > total) a->o.start = total;
        a->o.count = n > total - a->o.start ? 0 : n;
        if (count != Py_None && !n) a->o.start = total;                      /* no rows asked for */
        if (a->o.nc) return s;
        PyErr_SetString(PyExc_ValueError, "no columns");
    }
    free(a->cols); w5b_keep_free(&a->keep); w5set_close(s);
    return NULL;
}

typedef struct { PyObject_HEAD W5Many *s; W5Scan *sc; uint32_t *cols, nc; int busy; } PyScan;
static void scan_end(PyScan *self) { w5scan_close(self->sc); if (self->s) w5set_close(self->s); free(self->cols); self->sc = NULL; self->s = NULL; self->cols = NULL; }
static void scan_dealloc(PyScan *self) { scan_end(self); Py_TYPE(self)->tp_free((PyObject *)self); }
static int scan_init(PyScan *self, PyObject *args, PyObject *kw) {
    ScanArgs a; char err[512] = "";
    if (self->busy) { PyErr_SetString(PyExc_RuntimeError, "another thread is using this object"); return -1; }
    scan_end(self);
    if (!(self->s = scan_args(args, kw, &a))) return -1;
    self->cols = a.cols; self->nc = a.o.nc;
    RUN(self, self->sc = w5scan_open_opt(self->s, &a.o, err, sizeof err));
    w5b_keep_free(&a.keep);
    if (!self->sc) { set_vcol_err(err); return -1; }
    return 0;
}
static PyObject *scan_iter(PyObject *self) { return Py_NewRef(self); }
static PyObject *scan_iternext(PyScan *self) {
    BUSY(self);
    if (!self->sc) { PyErr_SetString(PyExc_ValueError, "the scan is closed"); return NULL; }
    W5Val *v = (W5Val *)calloc(self->nc, sizeof *v);
    if (!v) return PyErr_NoMemory();
    char err[512] = ""; uint64_t n = 0; int rc;
    RUN(self, rc = w5scan_next(self->sc, v, &n, err, sizeof err));
    if (rc <= 0) { free(v); if (rc) set_vcol_err(err); return NULL; }
    PyObject *res = PyDict_New();
    for (uint32_t i = 0; i < self->nc; i++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(self->s, self->cols[i], &nl);
        PyObject *x = res ? w5val_to_py(&v[i]) : NULL, *k = x ? PyUnicode_FromStringAndSize((const char *)nm, (Py_ssize_t)nl) : NULL;
        if (!k || PyDict_SetItem(res, k, x)) Py_CLEAR(res);
        Py_XDECREF(k); Py_XDECREF(x); w5v_free(&v[i]);
    }
    free(v);
    return res;
}
static PyObject *scan_rows(PyScan *self, PyObject *Py_UNUSED(ignored)) {
    BUSY(self);
    if (!self->sc) { PyErr_SetString(PyExc_ValueError, "the scan is closed"); return NULL; }
    uint64_t n = w5scan_rows(self->sc, NULL), *x = (uint64_t *)malloc(n * 8 + 8);
    if (!x) return PyErr_NoMemory();
    w5scan_rows(self->sc, x);
    PyObject *o = u64_arr_to_py(x, n);
    free(x);
    return o;
}
static PyObject *scan_seek(PyScan *self, PyObject *arg) {
    BUSY(self);
    unsigned long long row = PyLong_AsUnsignedLongLong(arg);
    if (PyErr_Occurred()) return NULL;
    if (!self->sc) { PyErr_SetString(PyExc_ValueError, "the scan is closed"); return NULL; }
    w5scan_seek(self->sc, row);
    Py_RETURN_NONE;
}
static PyObject *scan_close(PyScan *self, PyObject *Py_UNUSED(ignored)) { BUSY(self); scan_end(self); Py_RETURN_NONE; }
static PyObject *scan_exit(PyScan *self, PyObject *Py_UNUSED(args)) { BUSY(self); scan_end(self); Py_RETURN_FALSE; }
static PyObject *self_enter(PyObject *self, PyObject *Py_UNUSED(ignored)) { return Py_NewRef(self); }
static PyMethodDef scan_methods[] = {
    {"rows", (PyCFunction)scan_rows, METH_NOARGS, "The row numbers of the last batch."},
    {"seek", (PyCFunction)scan_seek, METH_O, "The next batch starts at this row, or the next one that passes the filter."},
    {"close", (PyCFunction)scan_close, METH_NOARGS, "Close the file."},
    {"__enter__", (PyCFunction)self_enter, METH_NOARGS, ""}, {"__exit__", (PyCFunction)scan_exit, METH_VARARGS, ""}, {NULL}
};
static PyTypeObject PyScanType = {
    PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.Scan", .tp_basicsize = sizeof(PyScan), .tp_dealloc = (destructor)scan_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_doc = "Batches of rows as dicts.", .tp_iter = scan_iter, .tp_iternext = (iternextfunc)scan_iternext, .tp_methods = scan_methods, .tp_init = (initproc)scan_init, .tp_new = PyType_GenericNew,
};

static void stream_capsule_dtor(PyObject *cap) {
    struct ArrowArrayStream *st = (struct ArrowArrayStream *)PyCapsule_GetPointer(cap, "arrow_array_stream");
    if (st) { if (st->release) st->release(st); free(st); }
}
static PyObject *py_arrow_stream(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    int paths = 0;
    PyObject *rest = kw ? PyDict_Copy(kw) : PyDict_New(), *p = rest ? PyDict_GetItemString(rest, "paths") : NULL;
    if (!rest) return NULL;
    if (p) { paths = PyObject_IsTrue(p); PyDict_DelItemString(rest, "paths"); }
    ScanArgs a; W5Many *s = paths < 0 ? NULL : scan_args(args, rest, &a);
    struct ArrowArrayStream *st = s ? (struct ArrowArrayStream *)calloc(1, sizeof *st) : NULL;
    PyObject *cap = NULL;
    if (s) {
        char err[512] = ""; int rc = -1;
        w5set_close(s);
        if (st) rc = NOGIL(w5_arrow_stream(a.path, a.profile, a.version, &a.o, paths, st, err, sizeof err));
        free(a.cols); w5b_keep_free(&a.keep);
        if (rc) { set_vcol_err(st ? err : "out of memory"); free(st); }
        else if (!(cap = PyCapsule_New(st, "arrow_array_stream", stream_capsule_dtor))) { st->release(st); free(st); }
    }
    Py_DECREF(rest);
    return cap;
}

typedef struct { PyObject_HEAD W5Many *s; W5Blob *b; uint64_t at; int busy; } PyBlob;
static void blob_end(PyBlob *self) { w5blob_close(self->b); if (self->s) w5set_close(self->s); self->b = NULL; self->s = NULL; }
static void blob_dealloc(PyBlob *self) { blob_end(self); Py_TYPE(self)->tp_free((PyObject *)self); }
static int blob_init(PyBlob *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"path", "col", "row", "profile", "version", NULL};
    const char *path; PyObject *col; unsigned long long row, version = 0; int profile = 2, rc; uint32_t c; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sOK|iK", words, &path, &col, &row, &profile, &version)) return -1;
    if (self->busy) { PyErr_SetString(PyExc_RuntimeError, "another thread is using this object"); return -1; }
    blob_end(self); self->at = 0;
    if (!(self->s = NOGIL_P(w5set_open_at(path, profile, version, err, sizeof err)))) { set_vcol_err(err); return -1; }
    if (resolve_col(self->s, col, &c)) return -1;
    RUN(self, rc = w5blob_open(self->s, c, row, &self->b, NULL, err, sizeof err));
    if (rc) { if (rc > 0) PyErr_SetString(PyExc_ValueError, "the value is null"); else set_vcol_err(err); return -1; }
    return 0;
}
static PyObject *blob_readinto(PyBlob *self, PyObject *arg) {
    BUSY(self);
    if (!self->b) { PyErr_SetString(PyExc_ValueError, "the value is closed"); return NULL; }
    Py_buffer buf; char err[512] = ""; int64_t n;
    if (PyObject_GetBuffer(arg, &buf, PyBUF_WRITABLE | PyBUF_C_CONTIGUOUS)) return NULL;
    RUN(self, n = w5blob_read(self->b, (uint8_t *)buf.buf, (uint64_t)buf.len, err, sizeof err));
    PyBuffer_Release(&buf);
    if (n < 0) { set_vcol_err(err); return NULL; }
    self->at += (uint64_t)n;
    return PyLong_FromLongLong(n);
}
static PyObject *blob_seek(PyBlob *self, PyObject *arg) {
    BUSY(self);
    unsigned long long at = PyLong_AsUnsignedLongLong(arg);
    if (PyErr_Occurred()) return NULL;
    if (!self->b) { PyErr_SetString(PyExc_ValueError, "the value is closed"); return NULL; }
    self->at = at < w5blob_size(self->b) ? at : w5blob_size(self->b);
    w5blob_seek(self->b, self->at);
    return PyLong_FromUnsignedLongLong(self->at);
}
static PyObject *blob_tell(PyBlob *self, PyObject *Py_UNUSED(ignored)) { return PyLong_FromUnsignedLongLong(self->at); }
static PyObject *blob_size(PyBlob *self, PyObject *Py_UNUSED(ignored)) { return PyLong_FromUnsignedLongLong(self->b ? w5blob_size(self->b) : 0); }
static PyObject *blob_close(PyBlob *self, PyObject *Py_UNUSED(ignored)) { BUSY(self); blob_end(self); Py_RETURN_NONE; }
static PyMethodDef blob_methods[] = {
    {"readinto", (PyCFunction)blob_readinto, METH_O, "The next bytes into a buffer -> how many, 0 at the end."}, {"seek", (PyCFunction)blob_seek, METH_O, "Go to this byte."},
    {"tell", (PyCFunction)blob_tell, METH_NOARGS, "The place in the value."}, {"size", (PyCFunction)blob_size, METH_NOARGS, "The size of the value."}, {"close", (PyCFunction)blob_close, METH_NOARGS, "Close the file."}, {NULL}
};
static PyTypeObject PyBlobType = {
    PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.Blob", .tp_basicsize = sizeof(PyBlob), .tp_dealloc = (destructor)blob_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_doc = "One text, document or file in pieces.", .tp_methods = blob_methods, .tp_init = (initproc)blob_init, .tp_new = PyType_GenericNew,
};

typedef struct { PyObject_HEAD W5StreamWriter *w; PyWriteOpts wo; char *key; PyObject *names; uint64_t written; int busy; } PyWriter;
static void writer_end(PyWriter *self) {
    w5sw_abort(self->w); self->w = NULL;
    free_write_opts(&self->wo); free(self->key); self->key = NULL; Py_CLEAR(self->names);
}
static void writer_dealloc(PyWriter *self) { writer_end(self); Py_TYPE(self)->tp_free((PyObject *)self); }
static int writer_init(PyWriter *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"path", "mode", "key", "batch_rows", "batch_bytes", "options", NULL};
    static const char *const modes[] = {"new", "append", "upsert", "update", "delete"};
    const char *path, *mode = "new", *key = NULL; unsigned long long rows = 0, bytes = 0; PyObject *opts = Py_None; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|szKKO", words, &path, &mode, &key, &rows, &bytes, &opts)) return -1;
    if (self->busy || self->w) { PyErr_SetString(PyExc_RuntimeError, "this writer is in use"); return -1; }
    W5StreamOpt o = {.mode = -1, .key = key, .batch_rows = rows, .batch_bytes = bytes};
    for (int k = 0; k < 5; k++) if (!strcmp(mode, modes[k])) o.mode = k;
    if (o.mode < 0) { PyErr_SetString(PyExc_ValueError, "mode is new, append, upsert, update or delete"); return -1; }
    writer_end(self);
    if (parse_write_opts(opts, &self->wo)) return -1;                        /* what the options point to lives as long as the writer */
    if (!(self->w = NOGIL_P(w5sw_open_opt(path, &self->wo.w, &o, err, sizeof err)))) { set_vcol_err(err); return -1; }
    return 0;
}
#define WRITER(o) do { BUSY(o); if (!(o)->w) { PyErr_SetString(PyExc_ValueError, "the writer is closed"); return NULL; } } while (0)
static PyObject *writer_rows(PyWriter *self, PyObject *args, PyObject *kw, int begin) {
    static char *w1[] = {"columns", "rows", NULL}, *w2[] = {"columns", "row", NULL};
    PyObject *cols = Py_None, *rows = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "O|O", begin ? w2 : w1, &cols, &rows)) return NULL;
    WRITER(self);
    W5Keep keep = {0}; W5In *in = NULL; uint32_t nc = 0; uint64_t *ids = NULL, n = 0; int rc = -1; char err[512] = "";
    if (rows != Py_None) {
        PyObject *one = begin ? PyTuple_Pack(1, rows) : Py_NewRef(rows);
        ids = one ? u64_from_py(one, &n) : NULL;
        Py_XDECREF(one);
        if (!ids) return NULL;
    }
    if (cols != Py_None && py_to_w5in_list(cols, &in, &nc, &keep)) goto out;
    if (begin) RUN(self, rc = w5sw_begin(self->w, ids, in, nc, err, sizeof err));
    else if (ids) RUN(self, rc = w5sw_push_rows(self->w, ids, n, in, nc, err, sizeof err));
    else RUN(self, rc = w5sw_push(self->w, in, nc, err, sizeof err));
    if (rc) set_vcol_err(err);
    else if (begin) { Py_XSETREF(self->names, PyDict_Keys(cols)); if (!self->names) rc = -1; }
out:
    w5b_keep_free(&keep); free(ids);
    if (rc) return NULL;
    Py_RETURN_NONE;
}
static PyObject *writer_write(PyWriter *self, PyObject *args, PyObject *kw) { return writer_rows(self, args, kw, 0); }
static PyObject *writer_begin(PyWriter *self, PyObject *args, PyObject *kw) { return writer_rows(self, args, kw, 1); }
static PyObject *writer_more(PyWriter *self, PyObject *args) {
    PyObject *col; Py_buffer b; char err[512] = "";
    if (!PyArg_ParseTuple(args, "Os*", &col, &b)) return NULL;
    Py_ssize_t k = self->names ? PySequence_Index(self->names, col) : 0;
    int rc = -1;
    if (k < 0) { PyErr_Clear(); PyErr_Format(PyExc_KeyError, "%R is no column of the open row", col); }
    else if (self->busy || !self->w) PyErr_SetString(PyExc_ValueError, "the writer is closed or in use");
    else { RUN(self, rc = w5sw_more(self->w, (uint32_t)k, (const uint8_t *)b.buf, (uint64_t)b.len, err, sizeof err)); if (rc) set_vcol_err(err); }
    PyBuffer_Release(&b);
    if (rc) return NULL;
    Py_RETURN_NONE;
}
static PyObject *writer_step(PyWriter *self, int (*f)(W5StreamWriter *, char *, size_t)) {
    WRITER(self);
    char err[512] = ""; int rc;
    RUN(self, rc = f(self->w, err, sizeof err));
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *writer_row_end(PyWriter *self, PyObject *Py_UNUSED(ignored)) { return writer_step(self, w5sw_end); }
static PyObject *writer_flush(PyWriter *self, PyObject *Py_UNUSED(ignored)) { return writer_step(self, w5sw_flush); }
static PyObject *writer_arrow(PyWriter *self, PyObject *obj) {
    WRITER(self);
    char err[512] = ""; int rc = -1;
    if (PyObject_HasAttrString(obj, "__arrow_c_stream__")) {
        PyObject *cap = PyObject_CallMethod(obj, "__arrow_c_stream__", NULL);
        struct ArrowArrayStream *st = cap ? (struct ArrowArrayStream *)PyCapsule_GetPointer(cap, "arrow_array_stream") : NULL;
        if (st) {                                                            /* with the lock: the other side may be written in Python */
            self->busy = 1; rc = w5sw_push_arrow_stream(self->w, st, err, sizeof err); self->busy = 0;
            if (rc && !PyErr_Occurred()) set_vcol_err(err);
        }
        Py_XDECREF(cap);
    } else {
        PyObject *two = PyObject_CallMethod(obj, "__arrow_c_array__", NULL);
        struct ArrowSchema *sc = NULL; struct ArrowArray *a = NULL;
        if (two && PyTuple_Check(two) && PyTuple_GET_SIZE(two) == 2) {
            sc = (struct ArrowSchema *)PyCapsule_GetPointer(PyTuple_GET_ITEM(two, 0), "arrow_schema");
            a = sc ? (struct ArrowArray *)PyCapsule_GetPointer(PyTuple_GET_ITEM(two, 1), "arrow_array") : NULL;
        } else if (two) PyErr_SetString(PyExc_TypeError, "__arrow_c_array__ must give two capsules");
        if (a) { RUN(self, rc = w5sw_push_arrow(self->w, sc, a, err, sizeof err)); if (rc) set_vcol_err(err); }
        Py_XDECREF(two);
    }
    if (rc) return NULL;
    Py_RETURN_NONE;
}
static PyObject *writer_scan(PyWriter *self, PyObject *arg) {
    WRITER(self);
    if (!PyObject_TypeCheck(arg, &PyScanType)) { PyErr_SetString(PyExc_TypeError, "a Scan is needed"); return NULL; }
    PyScan *sc = (PyScan *)arg; char err[512] = ""; int rc;
    BUSY(sc);
    if (!sc->sc) { PyErr_SetString(PyExc_ValueError, "the scan is closed"); return NULL; }
    sc->busy = 1;
    RUN(self, rc = w5sw_push_scan(self->w, sc->sc, err, sizeof err));
    sc->busy = 0;
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}
static PyObject *writer_finish(PyWriter *self, PyObject *Py_UNUSED(ignored)) {
    WRITER(self);
    char err[512] = ""; int rc; uint64_t n = 0; W5StreamWriter *w = self->w;
    self->w = NULL;                                                          /* finish frees it, also when it fails */
    RUN(self, rc = w5sw_finish(w, &n, err, sizeof err));
    writer_end(self);
    if (rc) { set_vcol_err(err); return NULL; }
    self->written = n;
    return PyLong_FromUnsignedLongLong(n);
}
static PyObject *writer_abort(PyWriter *self, PyObject *Py_UNUSED(ignored)) { BUSY(self); writer_end(self); Py_RETURN_NONE; }
static PyObject *writer_count(PyWriter *self, PyObject *Py_UNUSED(ignored)) { BUSY(self); return PyLong_FromUnsignedLongLong(self->w ? w5sw_rows(self->w, NULL) : self->written); }
static PyObject *writer_exit(PyWriter *self, PyObject *args) {
    PyObject *type = PyTuple_GET_SIZE(args) ? PyTuple_GET_ITEM(args, 0) : Py_None, *r = NULL;
    BUSY(self);
    if (!self->w) Py_RETURN_FALSE;                                           /* finished or aborted inside */
    r = type == Py_None ? writer_finish(self, NULL) : writer_abort(self, NULL);
    if (!r) return NULL;
    Py_DECREF(r);
    Py_RETURN_FALSE;
}
static PyMethodDef writer_methods[] = {
    {"write", (PyCFunction)writer_write, METH_VARARGS | METH_KEYWORDS, "write(columns, rows=None): any number of rows; rows: their numbers, for update and (columns None) delete."},
    {"begin", (PyCFunction)writer_begin, METH_VARARGS | METH_KEYWORDS, "begin(columns, row=None): one row whose long values come in pieces."},
    {"more", (PyCFunction)writer_more, METH_VARARGS, "more(column, data): the next piece of a value of the open row."},
    {"end", (PyCFunction)writer_row_end, METH_NOARGS, "The open row is complete."},
    {"write_arrow", (PyCFunction)writer_arrow, METH_O, "All batches of an Arrow table, batch or stream."},
    {"write_scan", (PyCFunction)writer_scan, METH_O, "All that is left of a Scan."},
    {"flush", (PyCFunction)writer_flush, METH_NOARGS, "Write the waiting rows now."},
    {"finish", (PyCFunction)writer_finish, METH_NOARGS, "Write the rest -> number of rows."},
    {"abort", (PyCFunction)writer_abort, METH_NOARGS, "Stop; rows not written yet are dropped, a new table does not appear."},
    {"rows_written", (PyCFunction)writer_count, METH_NOARGS, "Rows given so far."},
    {"__enter__", (PyCFunction)self_enter, METH_NOARGS, ""}, {"__exit__", (PyCFunction)writer_exit, METH_VARARGS, ""}, {NULL}
};
static PyTypeObject PyWriterType = {
    PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.Writer", .tp_basicsize = sizeof(PyWriter), .tp_dealloc = (destructor)writer_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    .tp_doc = "Rows in batches of any size into a table.", .tp_methods = writer_methods, .tp_init = (initproc)writer_init, .tp_new = PyType_GenericNew,
};

/* ---------------------------------------------------------------- _vcol.Db: a database file (db/db.h). JSON goes in and comes out as Python values */

typedef struct { PyObject_HEAD Vdb *d; int busy; } PyDb;
static PyObject *db_err(int64_t rc, const char *msg) {                       /* VcolError with .code: VU_E_BUSY and VU_E_CONFLICT mean try again */
    PyObject *type = VcolError ? VcolError : PyExc_RuntimeError, *e = PyObject_CallFunction(type, "s", msg && *msg ? msg : "vcol error"), *c = PyLong_FromLongLong((long long)rc);
    if (e && c) { PyObject_SetAttrString(e, "code", c); PyErr_SetObject(type, e); }
    Py_XDECREF(e); Py_XDECREF(c);
    return NULL;
}
static PyObject *db_json(const char *f, PyObject *arg) { PyObject *m = PyImport_ImportModule("json"), *r = m ? PyObject_CallMethod(m, f, "O", arg) : NULL; Py_XDECREF(m); return r; }
static PyObject *db_done(int64_t rc, WJBuf *o, const char *err) {             /* frees o */
    PyObject *t = rc < 0 ? db_err(rc, err) : PyUnicode_DecodeUTF8(o->n ? (const char *)o->p : "null", o->n ? (Py_ssize_t)o->n : 4, "strict"), *r = t ? db_json("loads", t) : NULL;
    Py_XDECREF(t); free(o->p);
    return r;
}
/* None -> NULL; a str as it is; anything else as its JSON. *own is to be given back */
static int db_text(PyObject *v, const char **out, PyObject **own) {
    *own = NULL; *out = NULL;
    if (!v || v == Py_None) return 0;
    if (!(*own = PyUnicode_Check(v) ? Py_NewRef(v) : db_json("dumps", v))) return -1;
    if (!(*out = PyUnicode_AsUTF8(*own))) { Py_CLEAR(*own); return -1; }
    return 0;
}
static PyObject *db_rc(int rc, const char *err) { if (rc) return db_err(rc, err); Py_RETURN_NONE; }
#define DB(o) do { BUSY(o); if (!(o)->d) { PyErr_SetString(PyExc_ValueError, "the database file is closed"); return NULL; } } while (0)

static void db_dealloc(PyDb *self) { char e[200]; if (self->d) (void)NOGIL(vdb_close(self->d, e, sizeof e)); Py_TYPE(self)->tp_free((PyObject *)self); }
static int db_init(PyDb *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"path", "database", "create", "read_only", "wait_ms", "normal", "no_companion", "purge_now", "keep_days", NULL};
    const char *path, *use = NULL; int create = 0, ro = 0, normal = 0, nc = 0, purge = 0, rc; unsigned int wait = 0, days = 0; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|zppIpppI", words, &path, &use, &create, &ro, &wait, &normal, &nc, &purge, &days)) return -1;
    if (self->busy || self->d) { PyErr_SetString(PyExc_RuntimeError, "this handle is in use"); return -1; }
    VdbOpt o = {.wait_ms = wait, .durability = normal ? VDB_NORMAL : VDB_FULL, .read_only = ro, .create = create, .no_companion = nc, .purge_now = purge, .keep_days = days};
    RUN(self, rc = vdb_open(path, &o, &self->d, err, sizeof err); if (!rc && use) rc = vdb_use(self->d, use, err, sizeof err));
    if (rc) { char e[200]; if (self->d) (void)NOGIL(vdb_close(self->d, e, sizeof e)); self->d = NULL; db_err(rc, err); return -1; }
    return 0;
}
static PyObject *db_close(PyDb *self, PyObject *Py_UNUSED(ignored)) {
    char err[512] = ""; int rc = 0; Vdb *d = self->d;
    BUSY(self);
    self->d = NULL;
    if (d) RUN(self, rc = vdb_close(d, err, sizeof err));
    return db_rc(rc, err);
}
static PyObject *db_exit(PyDb *self, PyObject *Py_UNUSED(args)) { return db_close(self, NULL); }      /* a transaction that is open is rolled back */

/* calls with up to two texts, and calls that give JSON */
#define DB_TEXT1(fn, call) static PyObject *fn(PyDb *self, PyObject *args) { const char *a = NULL; char err[512] = ""; int rc; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = call(self->d, a, err, sizeof err)); return db_rc(rc, err); }
#define DB_TEXT2(fn, call) static PyObject *fn(PyDb *self, PyObject *args) { const char *a, *b; char err[512] = ""; int rc; if (!PyArg_ParseTuple(args, "ss", &a, &b)) return NULL; DB(self); RUN(self, rc = call(self->d, a, b, err, sizeof err)); return db_rc(rc, err); }
#define DB_NONE(fn, call) static PyObject *fn(PyDb *self, PyObject *Py_UNUSED(ignored)) { char err[512] = ""; int rc; DB(self); RUN(self, rc = call(self->d, err, sizeof err)); return db_rc(rc, err); }
#define DB_JSON(fn, call) static PyObject *fn(PyDb *self, PyObject *Py_UNUSED(ignored)) { char err[512] = ""; int rc; WJBuf o = {0}; DB(self); RUN(self, rc = call(self->d, &o, err, sizeof err)); return db_done(rc, &o, err); }
DB_TEXT1(db_use, vdb_use) DB_TEXT1(db_drop, vdb_drop) DB_TEXT1(db_db_drop, vdb_db_drop) DB_TEXT1(db_savepoint, vdb_savepoint) DB_TEXT1(db_release, vdb_release)
DB_TEXT2(db_rename, vdb_rename) DB_TEXT2(db_db_rename, vdb_db_rename) DB_TEXT2(db_to_plain, vdb_to_plain)
DB_NONE(db_commit, vdb_commit) DB_NONE(db_checkpoint, vdb_checkpoint)
DB_JSON(db_tables, vdb_tables) DB_JSON(db_databases, vdb_db_list) DB_JSON(db_state, vdb_state)

static PyObject *db_db_create(PyDb *self, PyObject *args) {
    const char *name, *set; PyObject *so = Py_None, *own; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "s|O", &name, &so)) return NULL;
    DB(self);
    if (db_text(so, &set, &own)) return NULL;
    RUN(self, rc = vdb_db_create(self->d, name, set, err, sizeof err));
    Py_XDECREF(own);
    return db_rc(rc, err);
}
static PyObject *db_attach(PyDb *self, PyObject *args) {
    const char *path, *name, *as = NULL; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "ss|z", &path, &name, &as)) return NULL;
    DB(self);
    RUN(self, rc = vdb_db_attach(self->d, path, name, as, err, sizeof err));
    return db_rc(rc, err);
}
static PyObject *db_detach(PyDb *self, PyObject *args) {
    const char *name, *path; int keep = 0, rc; char err[512] = "";
    if (!PyArg_ParseTuple(args, "ss|p", &name, &path, &keep)) return NULL;
    DB(self);
    RUN(self, rc = vdb_db_detach(self->d, name, path, keep, err, sizeof err));
    return db_rc(rc, err);
}
static int db_form(const char *form, const char *outer, const char *inner, VdbBlock *b) {
    b->form = !strcmp(form, "sql") ? VDB_SQL : !strcmp(form, "nosql") ? VDB_NOSQL : -1;
    b->outer = !outer ? 0 : !strcmp(outer, "table") ? VDB_TABLE : !strcmp(outer, "stream") ? VDB_STREAM : -1;
    b->inner = !strcmp(inner, "both") ? VDB_BOTH : !strcmp(inner, "structured") ? VDB_STRUCTURED : !strcmp(inner, "unstructured") ? VDB_UNSTRUCTURED : -1;
    if (b->form >= 0 && b->outer >= 0 && b->inner >= 0) return 0;
    PyErr_SetString(PyExc_ValueError, "form is sql or nosql, outer is table or stream, inner is structured, unstructured or both");
    return -1;
}
static PyObject *db_create(PyDb *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"name", "columns", "rules", "storage", "form", "outer", "inner", "flags", NULL};
    const char *name, *form = "sql", *outer = NULL, *inner = "both", *body, *store; PyObject *cols = Py_None, *ro = Py_None, *so = Py_None, *o1 = NULL, *o2 = NULL, *out = NULL; unsigned int flags = 0;
    W5Keep keep = {0}; W5In *in = NULL; VdbTable t = {0}; char err[512] = ""; int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OOOszsI", words, &name, &cols, &ro, &so, &form, &outer, &inner, &flags) || db_form(form, outer, inner, &t.block)) return NULL;
    DB(self);
    if (db_text(ro, &body, &o1) || db_text(so, &store, &o2) || (cols != Py_None && py_to_w5in_list(cols, &in, &t.ncols, &keep))) goto done;
    t.name = name; t.cols = in; t.storage = store; t.block.flags = flags;
    t.block.body = (char *)(uintptr_t)body; t.block.len = body ? strlen(body) : 0;
    RUN(self, rc = vdb_create(self->d, &t, err, sizeof err));
    out = db_rc(rc, err);
done:
    Py_XDECREF(o1); Py_XDECREF(o2); w5b_keep_free(&keep);
    return out;
}
static PyObject *db_alter(PyDb *self, PyObject *args, PyObject *kw) {        /* what is not given stays */
    static char *words[] = {"table", "rules", "if_version", "form", "outer", "inner", "flags", NULL};
    const char *table, *form = NULL, *outer = NULL, *inner = NULL, *body; PyObject *ro, *own, *fo = Py_None; unsigned long long iv = 0; VdbBlock was, b = {0}, w = {0}; char err[512] = ""; int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|KzzzO", words, &table, &ro, &iv, &form, &outer, &inner, &fo) || db_form(form ? form : "sql", outer, inner ? inner : "both", &w)) return NULL;
    unsigned long flags = fo == Py_None ? 0 : PyLong_AsUnsignedLong(fo);
    if (PyErr_Occurred()) return NULL;
    DB(self);
    if (db_text(ro, &body, &own)) return NULL;
    RUN(self, rc = vdb_block(self->d, table, &was, err, sizeof err));
    if (!rc) {
        b.form = form ? w.form : was.form; b.outer = outer ? w.outer : form ? 0 : was.outer; b.inner = inner ? w.inner : was.inner; b.flags = fo == Py_None ? was.flags : (uint32_t)flags;
        b.body = (char *)(uintptr_t)body; b.len = body ? strlen(body) : 0;
        if (!iv) iv = was.version;                                           /* nobody else in between */
        vdb_block_free(&was);
        RUN(self, rc = vdb_alter(self->d, table, &b, iv, err, sizeof err));
    }
    Py_XDECREF(own);
    return db_rc(rc, err);
}
static PyObject *db_storage(PyDb *self, PyObject *args) {
    const char *table, *s; PyObject *so, *own; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "sO", &table, &so)) return NULL;
    DB(self);
    if (db_text(so, &s, &own)) return NULL;
    RUN(self, rc = vdb_storage(self->d, table, s, err, sizeof err));
    Py_XDECREF(own);
    return db_rc(rc, err);
}
static PyObject *db_rows(PyDb *self, PyObject *args) {
    const char *table; char err[512] = ""; int64_t n;
    if (!PyArg_ParseTuple(args, "s", &table)) return NULL;
    DB(self);
    RUN(self, n = vdb_rows(self->d, table, err, sizeof err));
    return n < 0 ? db_err(n, err) : PyLong_FromLongLong((long long)n);
}
static PyObject *db_table(PyDb *self, PyObject *args) {                       /* a _vcol.Table, as open gives one */
    const char *table; char err[512] = ""; W5Many *s;
    if (!PyArg_ParseTuple(args, "s", &table)) return NULL;
    DB(self);
    RUN(self, s = vdb_table(self->d, table, err, sizeof err));
    if (!s) return db_err(-1, err);
    PyVcolTable *t = (PyVcolTable *)PyVcolTableType.tp_alloc(&PyVcolTableType, 0);
    if (!t) { w5set_close(s); return NULL; }
    t->set = s;
    return (PyObject *)t;
}
static PyObject *db_parts(PyDb *self, PyObject *args) {
    const char *table; char err[512] = ""; int rc; WJBuf o = {0};
    if (!PyArg_ParseTuple(args, "s", &table)) return NULL;
    DB(self);
    RUN(self, rc = vdb_parts(self->d, table, &o, err, sizeof err));
    return db_done(rc, &o, err);
}
static PyObject *db_verify(PyDb *self, PyObject *args) {                      /* the rows that break a rule */
    const char *table = NULL; char err[512] = ""; int64_t n; WJBuf o = {0};
    if (!PyArg_ParseTuple(args, "|z", &table)) return NULL;
    DB(self);
    RUN(self, n = vdb_verify(self->d, table, &o, err, sizeof err));
    return db_done(n, &o, err);
}
static PyObject *db_programs(PyDb *self, PyObject *args) { int t = 0, rc; char err[512] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "|p", &t)) return NULL; DB(self); RUN(self, rc = vdb_code_list(self->d, t, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_check_program(PyDb *self, PyObject *args) { const char *a; int rc; char err[512] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = vdb_code_check(a, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_save_program(PyDb *self, PyObject *args) { const char *a; long long v = -1; int rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "s|L", &a, &v)) return NULL; DB(self); RUN(self, rc = vdb_code_put(self->d, a, v, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_drop_program(PyDb *self, PyObject *args) { const char *a, *b; int rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "ss", &a, &b)) return NULL; DB(self); RUN(self, rc = vdb_code_drop(self->d, a, b, -1, err, sizeof err)); return db_rc(rc, err); }
DB_TEXT1(db_approve_programs, vdb_code_approve) DB_TEXT2(db_login, vdb_login)
static PyObject *db_look_at_program(PyDb *self, PyObject *args) { const char *a; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = vdb_code_look(self->d, a, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_set_program_text(PyDb *self, PyObject *args) { const char *a, *b; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "ss", &a, &b)) return NULL; DB(self); RUN(self, rc = vdb_code_set(a, b, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_program_changes(PyDb *self, PyObject *args) { int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "")) return NULL; DB(self); RUN(self, rc = vdb_code_changes(self->d, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_program_uses(PyDb *self, PyObject *args) { const char *a, *b; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "ss", &a, &b)) return NULL; DB(self); RUN(self, rc = vdb_code_uses(self->d, a, b, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_alter_program_text(PyDb *self, PyObject *args) { const char *a; long long v = -1; int rc; char err[1000] = ""; if (!PyArg_ParseTuple(args, "s|L", &a, &v)) return NULL; DB(self); RUN(self, rc = vdb_code_alter(self->d, a, v, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_import_programs(PyDb *self, PyObject *args) { const char *a; long long v = -1; int rc; char err[1000] = ""; if (!PyArg_ParseTuple(args, "s|L", &a, &v)) return NULL; DB(self); RUN(self, rc = vdb_code_import(self->d, a, v, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_change_rights(PyDb *self, PyObject *args) { const char *a; long long v = -1; int rc; char err[1000] = ""; if (!PyArg_ParseTuple(args, "s|L", &a, &v)) return NULL; DB(self); RUN(self, rc = vdb_code_rights(self->d, a, v, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_begin_trial(PyDb *self, PyObject *args) { int rc; char err[1000] = ""; if (!PyArg_ParseTuple(args, "")) return NULL; DB(self); RUN(self, rc = vdb_trial(self->d, 1, NULL, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_end_trial(PyDb *self, PyObject *args) { int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "")) return NULL; DB(self); RUN(self, rc = vdb_trial(self->d, 0, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_step_text(PyDb *self, PyObject *args) { const char *a; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = vdb_code_step(self->d, a, &o, err, sizeof err)); return db_done(rc, &o, err); }
/* a dict or a text as JSON at place at, then as the function takes it */
static PyObject *db_asked(PyDb *self, PyObject *args, Py_ssize_t at, PyObject *(*f)(PyDb *, PyObject *)) {
    const Py_ssize_t n = PyTuple_GET_SIZE(args); PyObject *t, *r; if (n <= at) return f(self, args);
    PyObject *v = PyTuple_GET_ITEM(args, at), *s = PyUnicode_Check(v) ? Py_NewRef(v) : db_json("dumps", v); if (!s) return NULL;
    if (!(t = PyTuple_New(n))) { Py_DECREF(s); return NULL; }
    for (Py_ssize_t k = 0; k < n; k++) PyTuple_SET_ITEM(t, k, k == at ? s : Py_NewRef(PyTuple_GET_ITEM(args, k)));
    r = f(self, t); Py_DECREF(t);
    return r;
}
static PyObject *db_set_program(PyDb *self, PyObject *args) { return db_asked(self, args, 1, db_set_program_text); }
static PyObject *db_alter_program(PyDb *self, PyObject *args) { return db_asked(self, args, 0, db_alter_program_text); }
static PyObject *db_step(PyDb *self, PyObject *args) { return db_asked(self, args, 0, db_step_text); }
static PyObject *db_sheet_text(PyDb *self, PyObject *args) { const char *a; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = vdb_code_sheet(self->d, a, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_texts_text(PyDb *self, PyObject *args) { const char *a; int rc; char err[1000] = ""; WJBuf o = {0}; if (!PyArg_ParseTuple(args, "s", &a)) return NULL; DB(self); RUN(self, rc = vdb_code_text(self->d, a, &o, err, sizeof err)); return db_done(rc, &o, err); }
static PyObject *db_sheet(PyDb *self, PyObject *args) { return db_asked(self, args, 0, db_sheet_text); }
static PyObject *db_texts(PyDb *self, PyObject *args) { return db_asked(self, args, 0, db_texts_text); }
static PyObject *db_logout(PyDb *self, PyObject *Py_UNUSED(ignored)) { int rc; char err[512] = ""; DB(self); RUN(self, rc = vdb_login(self->d, NULL, NULL, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_change(PyDb *self, PyObject *args) {
    const char *table; PyObject *oo; PyOps p; char err[512] = ""; int rc = 0, bad;
    if (!PyArg_ParseTuple(args, "sO", &table, &oo)) return NULL;
    DB(self);
    if (!(bad = ops_from_py(oo, &p))) RUN(self, rc = vdb_change(self->d, table, p.op, (uint32_t)p.n, err, sizeof err));
    ops_free(&p);
    return bad ? NULL : db_rc(rc, err);
}
static PyObject *db_begin(PyDb *self, PyObject *args) { int now = 0, rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "|p", &now)) return NULL; DB(self); RUN(self, rc = vdb_begin(self->d, now, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_rollback(PyDb *self, PyObject *args) { const char *to = NULL; int rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "|z", &to)) return NULL; DB(self); RUN(self, rc = vdb_rollback(self->d, to, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_wal(PyDb *self, PyObject *args) { int on, rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "p", &on)) return NULL; DB(self); RUN(self, rc = vdb_wal(self->d, on, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_vacuum(PyDb *self, PyObject *args) { const char *into = NULL; int rc; char err[512] = ""; if (!PyArg_ParseTuple(args, "|z", &into)) return NULL; DB(self); RUN(self, rc = vdb_vacuum(self->d, into, err, sizeof err)); return db_rc(rc, err); }
static PyObject *db_fold(PyDb *self, PyObject *args) {
    const char *table; PyObject *opts = Py_None; PyWriteOpts wo; int rc; char err[512] = "";
    if (!PyArg_ParseTuple(args, "s|O", &table, &opts)) return NULL;
    DB(self);
    if (parse_write_opts(opts, &wo)) return NULL;
    RUN(self, rc = vdb_fold(self->d, table, &wo.w, err, sizeof err));
    free_write_opts(&wo);
    return db_rc(rc, err);
}
static PyObject *db_next_id(PyDb *self, PyObject *args) {
    const char *table, *col; unsigned long long n = 1; int64_t first = 0; int rc; char err[512] = "";
    if (!PyArg_ParseTuple(args, "ss|K", &table, &col, &n)) return NULL;
    DB(self);
    RUN(self, rc = vdb_next_id(self->d, table, col, n, &first, err, sizeof err));
    return rc ? db_err(rc, err) : PyLong_FromLongLong((long long)first);
}
static PyObject *db_data_version(PyDb *self, PyObject *Py_UNUSED(ignored)) { uint64_t v; DB(self); RUN(self, v = vdb_data_version(self->d)); return PyLong_FromUnsignedLongLong(v); }
static PyObject *db_note(PyDb *self, PyObject *args) {                        /* note(table) -> (value or None, stale) */
    const char *table = NULL; int rc, stale = 0; char err[512] = ""; WJBuf o = {0};
    if (!PyArg_ParseTuple(args, "|z", &table)) return NULL;
    DB(self);
    RUN(self, rc = vdb_note_get(self->d, table, &o, &stale, err, sizeof err));
    PyObject *v = db_done(rc, &o, err);
    return v ? Py_BuildValue("(NO)", v, stale ? Py_True : Py_False) : NULL;
}
static PyObject *db_set_note(PyDb *self, PyObject *args) {                    /* None takes it out */
    const char *table, *s; PyObject *vo, *own; int rc; char err[512] = "";
    if (!PyArg_ParseTuple(args, "zO", &table, &vo)) return NULL;
    DB(self);
    if (db_text(vo, &s, &own)) return NULL;
    RUN(self, rc = vdb_note_set(self->d, table, s, err, sizeof err));
    Py_XDECREF(own);
    return db_rc(rc, err);
}
/* ---- commands: SQL, documents, keys */
static PyObject *py_decimal(void) { PyObject *m = PyImport_ImportModule("decimal"), *t = m ? PyObject_GetAttrString(m, "Decimal") : NULL; Py_XDECREF(m); return t; }
/* None, bool, int, float, str, bytes, Decimal, date / datetime (ISO text); dict and list as JSON. What the cells point to is kept in keep */
static int db_params(PyObject *seq, VdbCell **out, uint32_t *n, PyObject **keep) {
    PyObject *f = PySequence_Fast(seq, "params: a list of values is needed"), *dec = NULL; *out = NULL; *n = 0; *keep = NULL;
    if (!f || !(*keep = PyList_New(0)) || !(dec = py_decimal())) { Py_XDECREF(f); return -1; }
    Py_ssize_t m = PySequence_Fast_GET_SIZE(f), k; VdbCell *c = (VdbCell *)calloc((size_t)m + 1, sizeof *c);
    if (!c) PyErr_NoMemory();
    for (k = 0; c && k < m; k++) {
        PyObject *v = PySequence_Fast_GET_ITEM(f, k), *t = NULL; Py_ssize_t l = 0;
        if (v == Py_None) { c[k].type = VDB_T_NULL; continue; }
        if (PyBool_Check(v)) { c[k].type = VDB_T_BOOL; c[k].i = v == Py_True; continue; }
        if (PyLong_Check(v)) {
            int big = 0; c[k].i = PyLong_AsLongLongAndOverflow(v, &big); c[k].type = VDB_T_INT;
            if (PyErr_Occurred()) break;
            if (!big) continue;
            t = PyObject_Str(v); c[k].type = VDB_T_DECIMAL;                  /* larger than 64 bits */
        } else if (PyFloat_Check(v)) { c[k].type = VDB_T_FLOAT; c[k].f = PyFloat_AS_DOUBLE(v); continue; }
        else if (PyUnicode_Check(v)) { c[k].type = VDB_T_TEXT; t = Py_NewRef(v); }
        else if (PyObject_CheckBuffer(v)) { c[k].type = VDB_T_BYTES; t = PyBytes_FromObject(v); }
        else if (PyDict_Check(v) || PyList_Check(v)) { c[k].type = VDB_T_JSON; t = db_json("dumps", v); }
        else {
            int is = PyObject_IsInstance(v, dec);
            if (is > 0) { c[k].type = VDB_T_DECIMAL; t = PyObject_CallMethod(v, "__format__", "s", "f"); }
            else if (!is && PyObject_HasAttrString(v, "isoformat")) { c[k].type = VDB_T_DATE; t = PyObject_CallMethod(v, "isoformat", NULL); }
            else if (!is) PyErr_Format(PyExc_TypeError, "params[%zd]: a value of type %s is not possible", k, Py_TYPE(v)->tp_name);
        }
        if (!t || PyList_Append(*keep, t)) { Py_XDECREF(t); break; }
        Py_DECREF(t);                                                        /* the list holds it */
        if (PyBytes_Check(t)) { c[k].p = PyBytes_AS_STRING(t); l = PyBytes_GET_SIZE(t); } else if (!(c[k].p = PyUnicode_AsUTF8AndSize(t, &l))) break;
        c[k].n = (uint64_t)l;
    }
    Py_DECREF(f); Py_DECREF(dec);
    if (!c || k < m) { free(c); return -1; }
    *out = c; *n = (uint32_t)m;
    return 0;
}
static PyObject *db_cell(const VdbCell *c, PyObject *dec) {
    switch (c->type) {
    case VDB_T_NULL: Py_RETURN_NONE;
    case VDB_T_BOOL: return PyBool_FromLong(c->i != 0);
    case VDB_T_INT: return PyLong_FromLongLong(c->i);
    case VDB_T_FLOAT: return PyFloat_FromDouble(c->f);
    case VDB_T_BYTES: return PyBytes_FromStringAndSize(c->n ? c->p : "", (Py_ssize_t)c->n);
    }
    PyObject *t = PyUnicode_DecodeUTF8(c->n ? c->p : "", (Py_ssize_t)c->n, "strict"), *r = t;
    if (t && c->type == VDB_T_DECIMAL) { r = PyObject_CallOneArg(dec, t); Py_DECREF(t); }
    if (t && c->type == VDB_T_JSON) { r = db_json("loads", t); Py_DECREF(t); }
    return r;
}
static PyObject *db_exec(PyDb *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"sql", "params", NULL};
    const char *sql; PyObject *params = NULL, *keep = NULL, *cols = NULL, *rows = NULL, *dec = NULL, *out = NULL; VdbCell *c = NULL; uint32_t n = 0; VdbResult *res = NULL; int rc = 0; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|O", words, &sql, &params)) return NULL;
    DB(self);
    if (params && params != Py_None && db_params(params, &c, &n, &keep)) { Py_XDECREF(keep); return NULL; }
    RUN(self, rc = vdb_exec(self->d, sql, c, n, NULL, &res, err, sizeof err));
    free(c); Py_XDECREF(keep);
    if (rc) { vdb_result_free(res); return db_err(rc, err); }
    uint32_t w = vdb_result_cols(res); uint64_t h = vdb_result_rows(res);
    if (!(cols = PyList_New(w)) || !(rows = PyList_New((Py_ssize_t)h)) || !(dec = py_decimal())) goto out;
    for (uint32_t k = 0; k < w; k++) { PyObject *t = PyUnicode_FromString(vdb_result_name(res, k)); if (!t) goto out; PyList_SET_ITEM(cols, k, t); }
    for (uint64_t r = 0; r < h; r++) {
        PyObject *t = PyTuple_New(w); if (!t) goto out;
        PyList_SET_ITEM(rows, (Py_ssize_t)r, t);
        for (uint32_t k = 0; k < w; k++) { const VdbCell *v = vdb_result_cell(res, r, k); PyObject *o = v ? db_cell(v, dec) : PyErr_NoMemory(); if (!o) goto out; PyTuple_SET_ITEM(t, k, o); }
    }
    out = Py_BuildValue("{s:O,s:O,s:K,s:L,s:s}", "columns", cols, "rows", rows, "changed", (unsigned long long)vdb_result_changed(res), "last_id", (long long)vdb_result_last_id(res), "notice", vdb_result_notice(res));
out:
    Py_XDECREF(cols); Py_XDECREF(rows); Py_XDECREF(dec); vdb_result_free(res);
    return out;
}
static PyObject *db_doc(PyDb *self, PyObject *arg) {
    const char *s; PyObject *own; int rc; char err[512] = ""; WJBuf o = {0};
    DB(self);
    if (db_text(arg, &s, &own)) return NULL;
    if (!s) { PyErr_SetString(PyExc_TypeError, "a command is needed"); return NULL; }
    RUN(self, rc = vdb_doc(self->d, s, strlen(s), &o, err, sizeof err));
    Py_DECREF(own);
    return db_done(rc, &o, err);
}

/* Keys: takes the Db until it is closed; sessions share it and may be used by several threads */
typedef struct { PyObject_HEAD PyDb *db; VdbKeys *s; int users; } PyKeys;
typedef struct { PyObject_HEAD PyKeys *of; VdbKeyConn *c; int busy; } PyKeyConn;
static PyTypeObject PyKeysType, PyKeyConnType;
static PyObject *resp_value(const char **p, const char *end) {               /* one value of the protocol; an error is a VcolError object */
    const char *a = *p, *e = a; PyObject *r, *k, *v; char num[40];
    while (e + 1 < end && !(e[0] == '\r' && e[1] == '\n')) e++;
    if (e + 1 >= end) goto bad;
    size_t l = (size_t)(e - a - 1); *p = e + 2;
    if (*a == '+' || *a == '(') return PyUnicode_DecodeUTF8(a + 1, (Py_ssize_t)l, "replace");
    if (*a == '-') return PyObject_CallFunction(VcolError, "s#", a + 1, (Py_ssize_t)l);
    if (*a == '_') Py_RETURN_NONE;
    if (*a == '#') return PyBool_FromLong(a[1] == 't');
    if (l >= sizeof num) goto bad;
    memcpy(num, a + 1, l); num[l] = 0;
    if (*a == ',') { double f = PyOS_string_to_double(num, NULL, NULL); return PyErr_Occurred() ? NULL : PyFloat_FromDouble(f); }
    long long n = strtoll(num, NULL, 10);
    if (*a == ':') return PyLong_FromLongLong(n);
    if (n < 0) Py_RETURN_NONE;
    if (*a == '$' || *a == '=' || *a == '!') {
        if (end - *p < n + 2) goto bad;
        a = *p; *p += n + 2;
        return PyBytes_FromStringAndSize(a, (Py_ssize_t)n);
    }
    if (*a == '*' || *a == '~' || *a == '>') {
        if (!(r = PyList_New(0))) return NULL;
        for (; n > 0; n--) { v = resp_value(p, end); if (!v || PyList_Append(r, v)) { Py_XDECREF(v); Py_DECREF(r); return NULL; } Py_DECREF(v); }
        return r;
    }
    if (*a == '%' || *a == '|') {
        if (!(r = PyDict_New())) return NULL;
        for (; n > 0; n--) { k = resp_value(p, end); v = k ? resp_value(p, end) : NULL; if (!v || PyDict_SetItem(r, k, v)) { Py_XDECREF(k); Py_XDECREF(v); Py_DECREF(r); return NULL; } Py_DECREF(k); Py_DECREF(v); }
        return r;
    }
bad:
    PyErr_SetString(PyExc_ValueError, "bad answer");
    return NULL;
}
static PyObject *resp_list(WJBuf *o) {                                       /* all values in o, which it frees */
    const char *p = (const char *)o->p, *end = p + o->n; PyObject *l = PyList_New(0);
    while (l && p < end) { PyObject *v = resp_value(&p, end); if (!v || PyList_Append(l, v)) Py_CLEAR(l); Py_XDECREF(v); }
    free(o->p);
    return l;
}
static PyObject *db_keys(PyDb *self, PyObject *args, PyObject *kw) {
    static char *words[] = {"sync", "memory", NULL}; static const char *const names[] = {"each", "always", "everysec", "no"};
    const char *sync = "each"; unsigned long long mem = 0; int k = 0, rc; char err[512] = "";
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|sK", words, &sync, &mem)) return NULL;
    DB(self);
    while (k < 4 && strcmp(sync, names[k])) k++;
    if (k == 4) { PyErr_SetString(PyExc_ValueError, "sync: 'each', 'always', 'everysec' or 'no'"); return NULL; }
    PyKeys *r = PyObject_New(PyKeys, &PyKeysType);
    if (!r) return NULL;
    r->db = NULL; r->s = NULL; r->users = 0;
    VdbKeyOpt o = {k, mem};
    RUN(self, rc = vdb_key_open(self->d, &o, &r->s, err, sizeof err));
    if (rc) { r->s = NULL; Py_DECREF(r); return db_err(rc, err); }
    self->busy = 1; r->db = (PyDb *)Py_NewRef((PyObject *)self);           /* until close */
    return (PyObject *)r;
}
static int keys_end(PyKeys *self, char *err, size_t errlen) {
    int rc = 0; VdbKeys *s = self->s;
    if (!s) return 0;
    self->users++;
    Py_BEGIN_ALLOW_THREADS
    rc = vdb_key_close(s, err, errlen);
    Py_END_ALLOW_THREADS
    self->users--;
    if (!rc) { self->s = NULL; self->db->busy = 0; }
    return rc;
}
static void keys_dealloc(PyKeys *self) {
    char e[200];
    if (self->s && keys_end(self, e, sizeof e)) { vdb_key_abandon(self->s); self->s = NULL; self->db->busy = 0; }
    Py_XDECREF(self->db); PyObject_Free(self);
}
#define KEYS(o) do { if (!(o)->s) { PyErr_SetString(PyExc_ValueError, "the key side is closed"); return NULL; } } while (0)
static PyObject *keys_close(PyKeys *self, PyObject *Py_UNUSED(ignored)) {
    char err[512] = "";
    if (self->users) { PyErr_SetString(PyExc_RuntimeError, "a session is still open"); return NULL; }
    return db_rc(keys_end(self, err, sizeof err), err);
}
static PyObject *keys_exit(PyKeys *self, PyObject *Py_UNUSED(args)) { return keys_close(self, NULL); }
static PyObject *keys_call(PyKeys *self, int (*f)(VdbKeys *, char *, size_t)) {
    char err[512] = ""; int rc;
    KEYS(self);
    self->users++;
    Py_BEGIN_ALLOW_THREADS
    rc = f(self->s, err, sizeof err);
    Py_END_ALLOW_THREADS
    self->users--;
    return db_rc(rc, err);
}
static PyObject *keys_flush(PyKeys *self, PyObject *Py_UNUSED(ignored)) { return keys_call(self, vdb_key_flush); }
static PyObject *keys_tick(PyKeys *self, PyObject *Py_UNUSED(ignored)) { return keys_call(self, vdb_key_tick); }
static PyObject *keys_connect(PyKeys *self, PyObject *Py_UNUSED(ignored)) {
    KEYS(self);
    PyKeyConn *c = PyObject_New(PyKeyConn, &PyKeyConnType);
    if (!c) return NULL;
    c->busy = 0; c->of = (PyKeys *)Py_NewRef((PyObject *)self); c->c = vdb_key_connect(self->s); self->users++;
    return (PyObject *)c;
}
static void rconn_end(PyKeyConn *self) { if (self->c) { vdb_key_leave(self->c); self->c = NULL; self->of->users--; } }
static void rconn_dealloc(PyKeyConn *self) { rconn_end(self); Py_DECREF(self->of); PyObject_Free(self); }
static PyObject *rconn_close(PyKeyConn *self, PyObject *Py_UNUSED(ignored)) { BUSY(self); rconn_end(self); Py_RETURN_NONE; }
static PyObject *rconn_exit(PyKeyConn *self, PyObject *Py_UNUSED(args)) { return rconn_close(self, NULL); }
#define RCONN(o) do { BUSY(o); if (!(o)->c) { PyErr_SetString(PyExc_ValueError, "the session is closed"); return NULL; } } while (0)
static PyObject *rconn_run(PyKeyConn *self, PyObject *args) {              /* run("SET", "k", b"v", 5): str, bytes, numbers */
    Py_ssize_t n = PyTuple_GET_SIZE(args), k = 0; const char **a; uint64_t *l; PyObject *keep, *out = NULL; int rc = 0; char err[512] = ""; WJBuf o = {0};
    RCONN(self);
    if (!n) { PyErr_SetString(PyExc_TypeError, "a command is needed"); return NULL; }
    a = (const char **)malloc((size_t)n * sizeof *a); l = (uint64_t *)malloc((size_t)n * sizeof *l); keep = PyList_New(0);
    if (!a || !l) PyErr_NoMemory();
    else if (keep) for (; k < n; k++) {
        PyObject *v = PyTuple_GET_ITEM(args, k), *t = PyUnicode_Check(v) ? PyUnicode_AsUTF8String(v) : PyObject_CheckBuffer(v) ? PyBytes_FromObject(v) : NULL;
        if (!t && !PyErr_Occurred()) {
            if ((PyLong_Check(v) && !PyBool_Check(v)) || PyFloat_Check(v)) { PyObject *s = PyObject_Repr(v); t = s ? PyUnicode_AsUTF8String(s) : NULL; Py_XDECREF(s); }
            else PyErr_Format(PyExc_TypeError, "a word of type %s is not possible", Py_TYPE(v)->tp_name);
        }
        if (!t || PyList_Append(keep, t)) { Py_XDECREF(t); break; }
        Py_DECREF(t); a[k] = PyBytes_AS_STRING(t); l[k] = (uint64_t)PyBytes_GET_SIZE(t);
    }
    if (keep && a && l && k == n) {
        RUN(self, rc = vdb_key(self->c, (uint32_t)n, a, l, &o, err, sizeof err));
        if (rc < 0) { free(o.p); db_err(rc, err); } else out = resp_list(&o);
    }
    free((void *)a); free(l); Py_XDECREF(keep);
    if (!out) return NULL;
    PyObject *r = PyList_GET_SIZE(out) == 1 ? Py_NewRef(PyList_GET_ITEM(out, 0)) : PyList_GET_SIZE(out) ? Py_NewRef(out) : Py_NewRef(Py_None);
    Py_DECREF(out);
    if (PyObject_TypeCheck(r, (PyTypeObject *)VcolError)) { PyErr_SetObject(VcolError, r); Py_DECREF(r); return NULL; }
    return r;
}
static PyObject *rconn_messages(PyKeyConn *self, PyObject *Py_UNUSED(ignored)) { WJBuf o = {0}; RCONN(self); RUN(self, vdb_key_mail(self->c, &o)); return resp_list(&o); }
static PyMethodDef rconn_methods[] = {
    {"run", (PyCFunction)rconn_run, METH_VARARGS, "run(*words): one command. An error answer is raised; SUBSCRIBE of several channels gives a list of answers."},
    {"messages", (PyCFunction)rconn_messages, METH_NOARGS, "The messages of channels that came in since."}, {"close", (PyCFunction)rconn_close, METH_NOARGS, "Ends the session."},
    {"__enter__", (PyCFunction)self_enter, METH_NOARGS, ""}, {"__exit__", (PyCFunction)rconn_exit, METH_VARARGS, ""}, {NULL}
};
static PyMethodDef keys_methods[] = {
    {"connect", (PyCFunction)keys_connect, METH_NOARGS, "A session: SELECT, MULTI, WATCH and SUBSCRIBE belong to it."}, {"flush", (PyCFunction)keys_flush, METH_NOARGS, "Writes what is not written yet."},
    {"tick", (PyCFunction)keys_tick, METH_NOARGS, "Some ten times a second: expired keys, changes that are due."}, {"close", (PyCFunction)keys_close, METH_NOARGS, "Writes and gives the Db back; close the sessions first."},
    {"__enter__", (PyCFunction)self_enter, METH_NOARGS, ""}, {"__exit__", (PyCFunction)keys_exit, METH_VARARGS, ""}, {NULL}
};
static PyTypeObject PyKeysType = { PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.Keys", .tp_basicsize = sizeof(PyKeys), .tp_dealloc = (destructor)keys_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT, .tp_doc = "key commands on a database file.", .tp_methods = keys_methods };
static PyTypeObject PyKeyConnType = { PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.KeyConn", .tp_basicsize = sizeof(PyKeyConn), .tp_dealloc = (destructor)rconn_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT, .tp_doc = "A session.", .tp_methods = rconn_methods };
#undef KEYS
#undef RCONN
static PyMethodDef db_methods[] = {
    {"exec", (PyCFunction)(void (*)(void))db_exec, METH_VARARGS | METH_KEYWORDS, "exec(sql, params=None) -> {columns, rows, changed, last_id, notice}. Values belong into params."},
    {"doc", (PyCFunction)db_doc, METH_O, "doc(command) -> reply: one document command, a dict or Extended JSON."},
    {"keys", (PyCFunction)(void (*)(void))db_keys, METH_VARARGS | METH_KEYWORDS, "keys(sync='each', memory=0): the file for key commands, until that is closed."},
    {"use", (PyCFunction)db_use, METH_VARARGS, "use(database): where the names of tables are looked up."},
    {"databases", (PyCFunction)db_databases, METH_NOARGS, "All databases of the file."},
    {"create_database", (PyCFunction)db_db_create, METH_VARARGS, "create_database(name, settings=None)"},
    {"rename_database", (PyCFunction)db_db_rename, METH_VARARGS, "rename_database(name, to)"},
    {"drop_database", (PyCFunction)db_db_drop, METH_VARARGS, "drop_database(name)"},
    {"attach", (PyCFunction)db_attach, METH_VARARGS, "attach(path, name, as_=None): copy a database of another file in."},
    {"detach", (PyCFunction)db_detach, METH_VARARGS, "detach(name, path, keep=False): into a file of its own."},
    {"create", (PyCFunction)db_create, METH_VARARGS | METH_KEYWORDS, "create(name, columns=None, rules=None, storage=None, form='sql', outer=None, inner='both', flags=0)"},
    {"alter", (PyCFunction)db_alter, METH_VARARGS | METH_KEYWORDS, "alter(table, rules, if_version=0, ...): new rules, tested on all rows."},
    {"storage", (PyCFunction)db_storage, METH_VARARGS, "storage(table, storage): how it is laid out from the next fold on."},
    {"rename", (PyCFunction)db_rename, METH_VARARGS, "rename(table, to)"}, {"drop", (PyCFunction)db_drop, METH_VARARGS, "drop(table)"},
    {"tables", (PyCFunction)db_tables, METH_NOARGS, "The tables with their columns, rules and storage."},
    {"rows", (PyCFunction)db_rows, METH_VARARGS, "rows(table) -> number of rows."},
    {"table", (PyCFunction)db_table, METH_VARARGS, "table(name) -> Table, for reading."},
    {"parts", (PyCFunction)db_parts, METH_VARARGS, "parts(table): the partitions and their bounds."},
    {"to_plain", (PyCFunction)db_to_plain, METH_VARARGS, "to_plain(table, path): as a plain .vcol file."},
    {"programs", (PyCFunction)db_programs, METH_VARARGS, "programs(texts=False): triggers, functions, procedures and scripts, their revision, hash, and whether they are approved here."},
    {"approve_programs", (PyCFunction)db_approve_programs, METH_VARARGS, "approve_programs(hash): they may run on this computer. hash: the one of the list that was shown."},
    {"save_program", (PyCFunction)db_save_program, METH_VARARGS, "save_program(text, revision=-1): a CREATE [OR REPLACE] command."}, {"drop_program", (PyCFunction)db_drop_program, METH_VARARGS, "drop_program(kind, name)"},
    {"check_program", (PyCFunction)db_check_program, METH_VARARGS, "check_program(text): the first mistake and its place. Nothing is saved, nothing runs."},
    {"look_at_program", (PyCFunction)db_look_at_program, METH_VARARGS, "look_at_program(text): a program, or many commands, for an editor: words, all mistakes, the parts of the head, places of the commands, and what they name that is not there."},
    {"set_program", (PyCFunction)db_set_program, METH_VARARGS, "set_program(text, settings) -> {'text'}: with another name, time, events, columns, table, each, condition, parameters, returns or body. Nothing is saved."},
    {"program_changes", (PyCFunction)db_program_changes, METH_VARARGS, "program_changes(): what is different from the state approved last on this computer."},
    {"program_uses", (PyCFunction)db_program_uses, METH_VARARGS, "program_uses(kind, name): where programs name a table, function, procedure or script."},
    {"alter_program", (PyCFunction)db_alter_program, METH_VARARGS, "alter_program({'kind','name','to','off'}, revision=-1): another name, on or off, as one change."},
    {"import_programs", (PyCFunction)db_import_programs, METH_VARARGS, "import_programs(text, revision=-1): CREATE commands of programs, all of them or none."},
    {"change_rights", (PyCFunction)db_change_rights, METH_VARARGS, "change_rights(text, revision=-1): GRANT and REVOKE commands as one change, all of them or none."},
    {"begin_trial", (PyCFunction)db_begin_trial, METH_VARARGS, "begin_trial(): until end_trial nothing is saved."},
    {"end_trial", (PyCFunction)db_end_trial, METH_VARARGS, "end_trial(): takes everything back; the COMMITs and triggers AFTER COMMIT that were not done."},
    {"sheet", (PyCFunction)db_sheet, METH_VARARGS, "sheet(ask): saves, reads, lists, renames and drops saved views of blocks; vdb_code_sheet in db.h."},
    {"texts", (PyCFunction)db_texts, METH_VARARGS, "texts(ask): commands that are written and run in the .qvcol itself: save, add, get, list, drop, clear, run, again; vdb_code_text in db.h."},
    {"step", (PyCFunction)db_step, METH_VARARGS, "step(ask): starts and guides a run that stops at breakpoints and goes on step by step; vdb_code_step in db.h."},
    {"login", (PyCFunction)db_login, METH_VARARGS, "login(name, password): for files with SET RIGHTS passwords."}, {"logout", (PyCFunction)db_logout, METH_NOARGS, "logout()"},
    {"verify", (PyCFunction)db_verify, METH_VARARGS, "verify(table=None): the rows that break a rule."},
    {"change", (PyCFunction)db_change, METH_VARARGS, "change(table, ops): all of them or none; ops as for apply."},
    {"begin", (PyCFunction)db_begin, METH_VARARGS, "begin(immediate=False): a transaction."},
    {"savepoint", (PyCFunction)db_savepoint, METH_VARARGS, "savepoint(name)"}, {"release", (PyCFunction)db_release, METH_VARARGS, "release(name)"},
    {"rollback", (PyCFunction)db_rollback, METH_VARARGS, "rollback(to=None)"}, {"commit", (PyCFunction)db_commit, METH_NOARGS, "Commit the transaction."},
    {"next_id", (PyCFunction)db_next_id, METH_VARARGS, "next_id(table, column, count=1) -> the first of the numbers."},
    {"data_version", (PyCFunction)db_data_version, METH_NOARGS, "Another number after every commit."},
    {"wal", (PyCFunction)db_wal, METH_VARARGS, "wal(on): small commits go to a log first."}, {"checkpoint", (PyCFunction)db_checkpoint, METH_NOARGS, "The log goes into the file."},
    {"fold", (PyCFunction)db_fold, METH_VARARGS, "fold(table, options=None): one table in one piece."},
    {"vacuum", (PyCFunction)db_vacuum, METH_VARARGS, "vacuum(into=None): the file without dead bytes."}, {"state", (PyCFunction)db_state, METH_NOARGS, "Sizes and counts."},
    {"note", (PyCFunction)db_note, METH_VARARGS, "note(table=None) -> (value, stale), from the companion file."}, {"set_note", (PyCFunction)db_set_note, METH_VARARGS, "set_note(table, value)"},
    {"close", (PyCFunction)db_close, METH_NOARGS, "Close; an open transaction is rolled back."},
    {"__enter__", (PyCFunction)self_enter, METH_NOARGS, ""}, {"__exit__", (PyCFunction)db_exit, METH_VARARGS, ""}, {NULL}
};
static PyTypeObject PyDbType = {
    PyVarObject_HEAD_INIT(NULL, 0) .tp_name = "_vcol.Db", .tp_basicsize = sizeof(PyDb), .tp_dealloc = (destructor)db_dealloc, .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    .tp_doc = "A file with many databases and tables.", .tp_methods = db_methods, .tp_init = (initproc)db_init, .tp_new = PyType_GenericNew,
};
#undef DB
#undef DB_TEXT1
#undef DB_TEXT2
#undef DB_NONE
#undef DB_JSON

static PyObject *py_db_init(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path, *name = NULL; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "s|z", &path, &name)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vdb_init(path, name, err, sizeof err);
    Py_END_ALLOW_THREADS
    return db_rc(rc, err);
}
static PyObject *py_db_is(PyObject *Py_UNUSED(self), PyObject *args) { const char *path; if (!PyArg_ParseTuple(args, "s", &path)) return NULL; return PyBool_FromLong(NOGIL(vdb_is(path))); }
static PyObject *py_db_backup(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path, *dst; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "ss", &path, &dst)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vdb_backup(path, dst, err, sizeof err);
    Py_END_ALLOW_THREADS
    return db_rc(rc, err);
}
static PyObject *db_convert(PyObject *args, PyObject *kw, int out) {
    static char *words[] = {"src", "dst", "kind", "database", "tables", "strict", "batch_rows", "options", NULL};
    static const char *const kinds[] = {"auto", "postgres", "mysql", "sqlite", "mongodb", "redis"};
    const char *src, *dst, *kind = "auto"; PyObject *to = Py_None, *opts = Py_None, *seq = NULL, *r = NULL; int strict = 0, rc = -1; unsigned long long batch = 0;
    VdbConvert o = {.kind = -1}; PyWriteOpts wo; WJBuf rep = {0}; char err[512] = ""; const char **names = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|szOpKO", words, &src, &dst, &kind, &o.database, &to, &strict, &batch, &opts)) return NULL;
    for (int k = 0; k < 6; k++) if (!strcmp(kind, kinds[k])) o.kind = k;
    if (o.kind < 0) { PyErr_SetString(PyExc_ValueError, "kind is auto, postgres, mysql, sqlite, mongodb or redis"); return NULL; }
    if (parse_write_opts(opts, &wo)) return NULL;
    if (to != Py_None) {
        if (!(seq = PySequence_Fast(to, "tables must be a list of names"))) goto done;
        Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
        if (!(names = (const char **)calloc((size_t)n + 1, sizeof *names))) { PyErr_NoMemory(); goto done; }
        for (Py_ssize_t k = 0; k < n; k++) if (!(names[k] = PyUnicode_AsUTF8(PySequence_Fast_GET_ITEM(seq, k)))) goto done;
        o.tables = names; o.ntables = (uint32_t)n;
    }
    o.strict = strict; o.batch_rows = batch; o.w = opts == Py_None ? NULL : &wo.w;
    Py_BEGIN_ALLOW_THREADS
    rc = out ? vdb_export(src, dst, &o, &rep, err, sizeof err) : vdb_import(src, dst, &o, &rep, err, sizeof err);
    Py_END_ALLOW_THREADS
    r = db_done(rc, &rep, err);
done:
    Py_XDECREF(seq); free(names); free_write_opts(&wo);
    return r;
}
static PyObject *py_db_import(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) { return db_convert(args, kw, 0); }
static PyObject *py_db_export(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) { return db_convert(args, kw, 1); }

/* ---------------------------------------------------------------- log, audit trail, crash reports (../tools/logs/logs.h)
 *
 * The thread that writes the log needs the interpreter lock to hand over a batch, so whoever waits for that thread must not hold it: every call below gives it up. At the end of
 * the interpreter log_end stops the thread (atexit runs before anything is taken down). Should an output hang longer than the log waits, py_log_over keeps the thread out. */

static int py_log_over;
static int py_log_batch(uintptr_t ctx, uint8_t *json, uint64_t n) {
    if (__atomic_load_n(&py_log_over, __ATOMIC_ACQUIRE)) return -1;
    PyGILState_STATE g = PyGILState_Ensure();
    PyObject *r = PyObject_CallFunction((PyObject *)ctx, "s#", (const char *)json, (Py_ssize_t)n);
    int bad = !r;
    if (!r) PyErr_WriteUnraisable((PyObject *)ctx);                    /* nothing of it goes into C, or into the program's own calls */
    Py_XDECREF(r);
    PyGILState_Release(g);
    return bad;
}
static void py_log_done(uintptr_t ctx) {
    if (__atomic_load_n(&py_log_over, __ATOMIC_ACQUIRE)) return;       /* the interpreter goes, and the function with it */
    PyGILState_STATE g = PyGILState_Ensure();
    Py_DECREF((PyObject *)ctx);
    PyGILState_Release(g);
}
/* log_end as the first thing at the end of the program: before logging.shutdown, which was registered when logging was imported */
static int py_log_at_exit(PyObject *module) {
    PyObject *at = PyImport_ImportModule("atexit"), *f = at ? PyObject_GetAttrString(module, "log_end") : NULL;
    PyObject *a = f ? PyObject_CallMethod(at, "unregister", "O", f) : NULL, *b = a ? PyObject_CallMethod(at, "register", "O", f) : NULL;
    int bad = !b;
    Py_XDECREF(a); Py_XDECREF(b); Py_XDECREF(f); Py_XDECREF(at);
    return bad;
}
static PyObject *py_log_call(PyObject *Py_UNUSED(self), PyObject *args) {
    int what, rc; const char *o = NULL; Py_ssize_t n = 0; char err[512] = ""; WJBuf out = {0};
    if (!PyArg_ParseTuple(args, "i|z#", &what, &o, &n)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_log(what, o, o ? (uint64_t)n : 0, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyObject *r = rc ? db_err(rc, err) : out.p ? PyUnicode_DecodeUTF8((const char *)out.p, (Py_ssize_t)out.n, "replace") : Py_NewRef(Py_None);
    free(out.p);
    return r;
}
/* archives (../tools/archive/archive.h): bytes come back, JSON or those of a file */
static PyObject *py_archive_call(PyObject *Py_UNUSED(self), PyObject *args) {
    int rc; const char *o = NULL; Py_ssize_t n = 0; Py_buffer d; char err[512] = ""; WJBuf out = {0};
    if (!PyArg_ParseTuple(args, "s#z*", &o, &n, &d)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_archive(o, (uint64_t)n, d.buf, d.buf ? (uint64_t)d.len : 0, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyBuffer_Release(&d);
    PyObject *r = rc ? db_err(rc, err) : PyBytes_FromStringAndSize(out.p ? (const char *)out.p : "", (Py_ssize_t)out.n);
    free(out.p);
    return r;
}
/* a file system inside a file (../tools/fs/fs.h) */
static PyObject *py_fs_call(PyObject *Py_UNUSED(self), PyObject *args) {
    int rc; const char *o = NULL; Py_ssize_t n = 0; Py_buffer d; char err[512] = ""; WJBuf out = {0};
    if (!PyArg_ParseTuple(args, "s#z*", &o, &n, &d)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_fs(o, (uint64_t)n, d.buf, d.buf ? (uint64_t)d.len : 0, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyBuffer_Release(&d);
    PyObject *r = rc ? db_err(rc, err) : PyBytes_FromStringAndSize(out.p ? (const char *)out.p : "", (Py_ssize_t)out.n);
    free(out.p);
    return r;
}
/* versions beside a file, and what may be done with it (../tools/version/version.h) */
static PyObject *ver_call(PyObject *args, int (*f)(const char *, uint64_t, WJBuf *, char *, size_t)) {
    int rc; const char *o = NULL; Py_ssize_t n = 0; char err[512] = ""; WJBuf out = {0};
    if (!PyArg_ParseTuple(args, "s#", &o, &n)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = f(o, (uint64_t)n, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyObject *r = rc ? db_err(rc, err) : out.n ? PyUnicode_DecodeUTF8((const char *)out.p, (Py_ssize_t)out.n, "replace") : Py_NewRef(Py_None);
    free(out.p);
    return r;
}
static PyObject *py_versions_call(PyObject *Py_UNUSED(self), PyObject *args) { return ver_call(args, vcol_port_versions); }
static PyObject *py_perms_call(PyObject *Py_UNUSED(self), PyObject *args) { return ver_call(args, vcol_port_perms); }
/* the workers (../../workers/workport.h) */
static PyObject *py_work_call(PyObject *Py_UNUSED(self), PyObject *args) {
    int what, rc; const char *o = NULL; Py_ssize_t n = 0; char err[512] = ""; WJBuf out = {0};
    if (!PyArg_ParseTuple(args, "i|z#", &what, &o, &n)) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_work(what, o, o ? (uint64_t)n : 0, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    PyObject *r = rc ? db_err(rc, err) : out.p ? PyUnicode_DecodeUTF8((const char *)out.p, (Py_ssize_t)out.n, "replace") : Py_NewRef(Py_None);
    free(out.p);
    return r;
}
/* a function of Python as a task: ctx is (run, over). work_end comes before the interpreter goes and waits for all of them; from then on no thread asks for its lock */
static int py_work_gone;
static int64_t py_work_run(uintptr_t ctx) {
    if (__atomic_load_n(&py_work_gone, __ATOMIC_ACQUIRE)) return VU_E_OTHER;
    PyGILState_STATE g = PyGILState_Ensure();
    PyObject *f = PyTuple_GET_ITEM((PyObject *)ctx, 0), *r = PyObject_CallNoArgs(f);
    const int bad = !r;
    if (bad) PyErr_WriteUnraisable(f);                                 /* vcol.py keeps errors by itself */
    Py_XDECREF(r);
    PyGILState_Release(g);
    return bad ? VU_E_OTHER : 0;
}
static void py_work_over(uintptr_t ctx, int64_t rc) {
    if (__atomic_load_n(&py_work_gone, __ATOMIC_ACQUIRE)) return;
    PyGILState_STATE g = PyGILState_Ensure();
    PyObject *f = PyTuple_GET_ITEM((PyObject *)ctx, 1), *r = PyObject_CallFunction(f, "L", (long long)rc);
    if (!r) PyErr_WriteUnraisable(f);
    Py_XDECREF(r); Py_DECREF((PyObject *)ctx);
    PyGILState_Release(g);
}
static PyObject *py_work_submit(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *o = NULL; Py_ssize_t n = 0; PyObject *run, *over, *ctx; char err[512] = ""; WJBuf out = {0}; int rc;
    if (!PyArg_ParseTuple(args, "z#OO", &o, &n, &run, &over)) return NULL;
    if (__atomic_load_n(&py_work_gone, __ATOMIC_ACQUIRE)) { PyErr_SetString(PyExc_RuntimeError, "the interpreter is ending"); return NULL; }
    if (!(ctx = PyTuple_Pack(2, run, over))) return NULL;              /* py_work_over gives it back */
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_call(o, o ? (uint64_t)n : 0, 0, py_work_run, py_work_over, (uintptr_t)ctx, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) Py_DECREF(ctx);
    PyObject *r = rc ? db_err(rc, err) : PyUnicode_DecodeUTF8((const char *)out.p, (Py_ssize_t)out.n, "replace");
    free(out.p);
    return r;
}
static PyObject *py_work_end(PyObject *Py_UNUSED(self), PyObject *Py_UNUSED(none)) {
    char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_work(VCOL_WORK_END, NULL, 0, NULL, err, sizeof err);
    Py_END_ALLOW_THREADS
    __atomic_store_n(&py_work_gone, 1, __ATOMIC_RELEASE);
    return db_rc(rc, err);
}
static PyObject *py_log_to(PyObject *self, PyObject *args) {
    PyObject *fn; const char *levels = NULL, *name = "python"; Py_ssize_t n = 0; char err[512] = ""; int rc;
    if (!PyArg_ParseTuple(args, "O|z#s", &fn, &levels, &n, &name)) return NULL;
    if (!PyCallable_Check(fn)) { PyErr_SetString(PyExc_TypeError, "a function that takes a text is needed"); return NULL; }
    if (__atomic_load_n(&py_log_over, __ATOMIC_ACQUIRE)) { PyErr_SetString(PyExc_RuntimeError, "the interpreter is ending"); return NULL; }
    if (py_log_at_exit(self)) return NULL;
    Py_INCREF(fn);                                                     /* py_log_done gives it back */
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_log_to(name, levels, levels ? (uint64_t)n : 0, py_log_batch, py_log_done, (uintptr_t)fn, err, sizeof err);
    Py_END_ALLOW_THREADS
    return db_rc(rc, err);
}
static PyObject *py_log_end(PyObject *Py_UNUSED(self), PyObject *Py_UNUSED(none)) {
    char err[512] = ""; int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = vcol_port_log(VCOL_LOG_END, NULL, 0, NULL, err, sizeof err);
    Py_END_ALLOW_THREADS
    __atomic_store_n(&py_log_over, 1, __ATOMIC_RELEASE);
    if (rc) PySys_WriteStderr("vcol: %.400s\n", err);                  /* events are missing in the audit trail */
    Py_RETURN_NONE;
}

/* ---------------------------------------------------------------- module definition */

static PyMethodDef module_methods[] = {
    {"log", (PyCFunction)py_log_call, METH_VARARGS, "log(what, options as JSON) -> text or None: the LOG_ calls."},
    {"archive", (PyCFunction)py_archive_call, METH_VARARGS, "archive(options as JSON, bytes or None) -> bytes: a folder as one file."},
    {"fs", (PyCFunction)py_fs_call, METH_VARARGS, "fs(options as JSON, bytes or None) -> bytes: folders and files inside one file."},
    {"family", (PyCFunction)py_versions_call, METH_VARARGS, "family(options as JSON) -> text or None: versions and branches beside a file."},
    {"perms", (PyCFunction)py_perms_call, METH_VARARGS, "perms(options as JSON) -> text: what may be done with a file."},
    {"work", (PyCFunction)py_work_call, METH_VARARGS, "work(what, options as JSON) -> text or None: the WORK_ calls."},
    {"work_submit", (PyCFunction)py_work_submit, METH_VARARGS, "work_submit(options as JSON, run, over) -> text: run() on a thread of the library, then over(code)."},
    {"work_end", (PyCFunction)py_work_end, METH_NOARGS, "Until all tasks are done; runs by itself when the interpreter ends."},
    {"log_to", (PyCFunction)py_log_to, METH_VARARGS, "log_to(function, levels=None, name='python'): batches of records as JSON arrays, called by the thread of the log."},
    {"log_end", (PyCFunction)py_log_end, METH_NOARGS, "Ends log and audit trail for good; runs by itself when the interpreter ends."},
    {"db_init", (PyCFunction)py_db_init, METH_VARARGS, "db_init(path, database='main'): a new database file, or a plain .vcol file made into one."},
    {"db_is", (PyCFunction)py_db_is, METH_VARARGS, "Whether this is a database file."},
    {"db_backup", (PyCFunction)py_db_backup, METH_VARARGS, "db_backup(path, dst): one state of the whole file, while others go on."},
    {"db_import", (PyCFunction)py_db_import, METH_VARARGS | METH_KEYWORDS, "db_import(dump, dst, kind='auto', ...) -> report. Dumps of PostgreSQL, MySQL, SQLite, MongoDB, Redis."},
    {"db_export", (PyCFunction)py_db_export, METH_VARARGS | METH_KEYWORDS, "db_export(src, dump, kind, ...) -> report."},
    {"arrow_stream", (PyCFunction)py_arrow_stream, METH_VARARGS | METH_KEYWORDS, "Batches of rows as an Arrow stream capsule."},
    {"open", (PyCFunction)py_open, METH_VARARGS | METH_KEYWORDS, "Open a .vcol file or container."},
    {"box_program", py_box_program, METH_VARARGS, "The program vcol, which unpacks files from others for open_safe; None: that of VCOL_BOX, or none"},
    {"open_safe", (PyCFunction)py_open_safe, METH_VARARGS | METH_KEYWORDS, "Open a file from anyone, checked before its first value -> (Table, fingerprint or '', signed lines, who has sealed it or '')."},
    {"write", (PyCFunction)py_write, METH_VARARGS | METH_KEYWORDS, "Write columns dict to a .vcol file."},
    {"write_tables", (PyCFunction)py_write_tables, METH_VARARGS | METH_KEYWORDS, "write_tables(path, {name: columns}, options): a plain file with several tables."},
    {"table_address", py_table_address, METH_VARARGS, "table_address(path, database, table)"},
    {"append", (PyCFunction)py_append, METH_VARARGS | METH_KEYWORDS, "Append rows to a .vcol file/container."},
    {"append_columns", (PyCFunction)py_append_columns, METH_VARARGS | METH_KEYWORDS, "Append new columns as a new column group without rewriting existing bytes."},
    {"update", (PyCFunction)py_update, METH_VARARGS | METH_KEYWORDS, "Update rows starting at start for given columns."},
    {"delete", (PyCFunction)py_delete, METH_VARARGS | METH_KEYWORDS, "Delete rows [start, start + count)."},
    {"compact", (PyCFunction)py_compact, METH_VARARGS | METH_KEYWORDS, "Compact a container into a single .vcol file."},
    {"from_csv", (PyCFunction)py_from_csv, METH_VARARGS | METH_KEYWORDS, "Convert CSV file to .vcol."},
    {"from_jsonl", (PyCFunction)py_from_jsonl, METH_VARARGS | METH_KEYWORDS, "Convert JSON Lines file to .vcol."},
    {"save", (PyCFunction)py_save, METH_VARARGS | METH_KEYWORDS, "Save columns dict to a .vcol file."},
    {"load", (PyCFunction)py_load, METH_VARARGS | METH_KEYWORDS, "Load a .vcol file into a dict of column lists."},
    {"copy_to", (PyCFunction)py_copy_to, METH_VARARGS | METH_KEYWORDS, "Copy/re-encode a .vcol file to a new path."},
    {"to_csv", (PyCFunction)py_to_csv, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to CSV."},
    {"to_jsonl", (PyCFunction)py_to_jsonl, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to JSON Lines."},
    {"from_tsv", (PyCFunction)py_from_tsv, METH_VARARGS | METH_KEYWORDS, "Convert TSV file to .vcol."},
    {"to_tsv", (PyCFunction)py_to_tsv_told, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to TSV."},
    {"from_json", (PyCFunction)py_from_json, METH_VARARGS | METH_KEYWORDS, "Convert JSON file to .vcol."},
    {"to_json", (PyCFunction)py_to_json_told, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to JSON."},
    {"from_xlsx", (PyCFunction)py_from_xlsx, METH_VARARGS | METH_KEYWORDS, "Convert XLSX file to .vcol."},
    {"to_xlsx", (PyCFunction)py_to_xlsx, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to XLSX."},
    {"from_parquet", (PyCFunction)py_from_parquet, METH_VARARGS | METH_KEYWORDS, "Convert Parquet file to .vcol."},
    {"to_parquet", (PyCFunction)py_to_parquet_told, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to Parquet."},
    {"from_arrow", (PyCFunction)py_from_arrow, METH_VARARGS | METH_KEYWORDS, "Convert Arrow IPC/Feather file to .vcol."},
    {"to_arrow", (PyCFunction)py_to_arrow_told, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to Arrow IPC/Feather."},
    {"from_flatbuffer", (PyCFunction)py_from_flatbuffer, METH_VARARGS | METH_KEYWORDS, "Convert VCFB FlatBuffer file to .vcol."},
    {"to_flatbuffer", (PyCFunction)py_to_flatbuffer_told, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to VCFB FlatBuffer."},
    {"convert", (PyCFunction)py_convert, METH_VARARGS | METH_KEYWORDS, "Convert between vcol, csv, tsv, json, jsonl, xlsx, parquet, arrow, and flatbuffer."},
    {"is_vcol_file", (PyCFunction)py_is_vcol_file, METH_VARARGS, "Return True if file starts with the vcol header magic bytecode and valid prefix."},
    {"has_vcol_header", (PyCFunction)py_has_vcol_header, METH_VARARGS, "Return True if bytes start with the vcol header magic bytecode and valid prefix."},
    {"is_container", (PyCFunction)py_is_container, METH_VARARGS, "Return True if file is a .vcol container."},
    {"state", (PyCFunction)py_state, METH_VARARGS, "Return container/file state dict."},
    {"verify_chain", (PyCFunction)py_verify_chain, METH_VARARGS, "Verify container generation chain."},
    {"repair", (PyCFunction)py_repair, METH_VARARGS | METH_KEYWORDS, "Check or repair a damaged .vcol file (FEC5 or truncation)."},
    {"fec_add", (PyCFunction)py_fec_add, METH_VARARGS | METH_KEYWORDS, "Append systematic Cauchy RS FEC5 block."},
    {"fec_verify", (PyCFunction)py_fec_verify, METH_VARARGS, "Count corrupted FEC5 shards."},
    {"fec_repair", (PyCFunction)py_fec_repair, METH_VARARGS | METH_KEYWORDS, "Repair corrupted FEC5 shards in-place."},
    {"keygen", (PyCFunction)py_keygen, METH_VARARGS | METH_KEYWORDS, "Generate Ed25519 signing keypair."},
    {"sign", (PyCFunction)py_sign, METH_VARARGS | METH_KEYWORDS, "Sign a .vcol file with Ed25519."},
    {"sign_inside", (PyCFunction)py_sign_inside, METH_VARARGS | METH_KEYWORDS, "Sign a safe file with a block behind it -> fingerprint."},
    {"sign_remove", (PyCFunction)py_sign_remove, METH_VARARGS, "Take the signatures inside a file off."},
    {"seal", (PyCFunction)py_seal, METH_VARARGS, "seal(path, out, secret): encrypt a file."},
    {"unseal", (PyCFunction)py_unseal, METH_VARARGS, "unseal(path, out, secret): decrypt a file."},
    {"open_sealed", (PyCFunction)py_open_sealed, METH_VARARGS, "open_sealed(path, secret) -> Table of an encrypted file; nothing decrypted goes to the disk."},
    {"check_sig", (PyCFunction)py_check_sig, METH_VARARGS | METH_KEYWORDS, "Verify detached Ed25519 signature."},
    {"read_verified", (PyCFunction)py_read_verified, METH_VARARGS | METH_KEYWORDS, "The bytes of a file whose detached signature was checked on exactly these bytes."},
    {"year_encode", (PyCFunction)py_year_encode, METH_VARARGS, "Encode year into DTR5 16-bit representation."},
    {"year_decode", (PyCFunction)py_year_decode, METH_VARARGS, "Decode DTR5 16-bit year code."},
    {"epoch_to_dt", (PyCFunction)py_epoch_to_dt, METH_VARARGS | METH_KEYWORDS, "Convert epoch value to DTR5 datetime dict."},
    {"dt_to_epoch", (PyCFunction)py_dt_to_epoch, METH_VARARGS | METH_KEYWORDS, "Convert DTR5 datetime dict to epoch value."},
    {"set_no_mmap", (PyCFunction)py_set_no_mmap, METH_VARARGS, "Enable or disable mmap reads globally."},
    {"get_no_mmap", (PyCFunction)py_get_no_mmap, METH_NOARGS, "Return whether mmap reads are disabled."},
    {"inspect", (PyCFunction)py_inspect, METH_VARARGS | METH_KEYWORDS, "Inspect rows, bytes, segments, mode, and columns."},
    {"dump", (PyCFunction)py_dump, METH_VARARGS | METH_KEYWORDS, "Dump a table to CSV or JSON Lines, optionally filtered."},
    {"advise", (PyCFunction)py_advise, METH_VARARGS, "Advise whether a container should be compacted."},
    {"verify_file", (PyCFunction)py_verify_file, METH_VARARGS, "Verify a file, or a container generation chain."},
    {"graph_in", (PyCFunction)py_graph_in, METH_VARARGS | METH_KEYWORDS, "graph_in(data, path, format, names=None, append=False, options=None) -> notes. A text with trees or graphs -> a file."},
    {"graph_out", (PyCFunction)py_graph_out, METH_VARARGS | METH_KEYWORDS, "graph_out(path, format, column=None, start=0, count=-1, names=None) -> (text, notes)"},
    {"graph_arrays", (PyCFunction)py_graph_arrays, METH_VARARGS | METH_KEYWORDS, "graph_arrays(path, column=None, start=0, count=-1, masks=False) -> trees or graphs as arrays, as write takes them. masks: nulls among numbers as \"valid\" beside them, not as a list."},
    {"edges_once", py_edges_once, METH_VARARGS, "edges_once({source, target, edges: fields}, nodes) -> True for the edges to keep when each stands there both ways, else None."},
    {"edges_twice", py_edges_twice, METH_VARARGS, "edges_twice({source, target, directed}, nodes) -> (source, target, edge): both ways of the edges without direction, sorted."},
    {"append_file", (PyCFunction)py_append_file, METH_VARARGS | METH_KEYWORDS, "Append rows from a CSV or JSON Lines file."},
    {"update_file", (PyCFunction)py_update_file, METH_VARARGS | METH_KEYWORDS, "Update rows from a CSV or JSON Lines file."},
    {"append_columns_file", (PyCFunction)py_append_columns_file, METH_VARARGS | METH_KEYWORDS, "Append columns from a CSV or JSON Lines file."},
    {"configure", (PyCFunction)py_configure, METH_VARARGS | METH_KEYWORDS, "Set the decode limit, untrusted mode, and mmap flag."},
    {"read_vcol", (PyCFunction)py_read_vcol, METH_VARARGS | METH_KEYWORDS, "Read a .vcol file into a dict of column lists, optionally filtered by lookup."},
    {"type_name", (PyCFunction)py_type_name, METH_VARARGS, "Return string name for dtype code."},
    {"format_name", (PyCFunction)py_format_name, METH_VARARGS, "Return format name for media format id."},
    {"format_of", (PyCFunction)py_format_of, METH_VARARGS, "Detect media format id from raw bytes."},
    {"version", (PyCFunction)py_version, METH_NOARGS, "Return libvcol version string."},
    {"capabilities", (PyCFunction)py_capabilities, METH_NOARGS, "Return runtime capability bitmask."},
    {"stats", (PyCFunction)py_stats, METH_VARARGS | METH_KEYWORDS, "Return unified file stats and integrity digests."},
    {"col_info", (PyCFunction)py_col_info, METH_VARARGS | METH_KEYWORDS, "Return column metadata and index info."},
    {"schema_diff", (PyCFunction)py_schema_diff, METH_VARARGS, "Return JSON schema diff between two .vcol files."},
    {"take", (PyCFunction)py_take, METH_VARARGS | METH_KEYWORDS, "Sparse gather rows by row_ids into dict of lists."},
    {"filter", (PyCFunction)py_filter, METH_VARARGS | METH_KEYWORDS, "Compound multi-column predicate pushdown returning row ids."},
    {"delete_rows", (PyCFunction)py_delete_rows, METH_VARARGS | METH_KEYWORDS, "Delete sparse row IDs atomically."},
    {"upsert", (PyCFunction)py_upsert, METH_VARARGS | METH_KEYWORDS, "Key-based upsert (update matching rows, append new rows)."},
    {"apply", (PyCFunction)py_apply, METH_VARARGS | METH_KEYWORDS, "Many appends, updates, deletes and upserts as one change; returns the version made or None."},
    {"update_rows", (PyCFunction)py_update_rows, METH_VARARGS | METH_KEYWORDS, "Give rows new values, in any order; returns the version made or None."},
    {"drop_columns", (PyCFunction)py_drop_columns, METH_VARARGS | METH_KEYWORDS, "Remove columns; returns the version made or None."},
    {"versions", (PyCFunction)py_versions, METH_VARARGS, "List the versions of a file."},
    {"versions_drop", (PyCFunction)py_versions_drop, METH_VARARGS | METH_KEYWORDS, "Remove versions below a number, from the bytes too."},
    {"versions_pack", (PyCFunction)py_versions_pack, METH_VARARGS | METH_KEYWORDS, "Rewrite all history as small as possible."},
    {"changes_pending", (PyCFunction)py_changes_pending, METH_VARARGS, "(change segments waiting for a fold, their bytes)."},
    {"diff", (PyCFunction)py_diff, METH_VARARGS | METH_KEYWORDS, "What differs between two versions (0: now), as JSON."},
    {"restore", (PyCFunction)py_restore, METH_VARARGS | METH_KEYWORDS, "Make the table, or a scope of it, what it was before a change."},
    {"scope_save", (PyCFunction)py_scope_save, METH_VARARGS, "Save a scope in the file under a name."},
    {"scope_drop", (PyCFunction)py_scope_drop, METH_VARARGS, "Remove a saved scope."},
    {"scopes", (PyCFunction)py_scopes, METH_VARARGS, "The saved scopes, as JSON."},
    {"export_arrow_capsule", (PyCFunction)py_export_arrow_capsule, METH_VARARGS | METH_KEYWORDS, "Export zero-copy Arrow C Data Interface PyCapsules."},
    {NULL, NULL, 0, NULL}
};

static struct PyModuleDef vcol_module = {
    PyModuleDef_HEAD_INIT,
    .m_name = "_vcol",
    .m_doc = "Python C-extension bindings for vcol v5.",
    .m_size = -1,
    .m_methods = module_methods,
};

PyMODINIT_FUNC PyInit__vcol(void) {
    if (PyType_Ready(&PyVcolTableType) < 0 || PyType_Ready(&PyScanType) < 0 || PyType_Ready(&PyBlobType) < 0 || PyType_Ready(&PyWriterType) < 0 || PyType_Ready(&PyDbType) < 0 || PyType_Ready(&PyKeysType) < 0 || PyType_Ready(&PyKeyConnType) < 0) return NULL;
    PyObject *m = PyModule_Create(&vcol_module);
    if (!m) return NULL;

    VcolError = PyErr_NewException("_vcol.VcolError", PyExc_RuntimeError, NULL);
    Py_INCREF(VcolError);
    if (PyModule_AddObject(m, "VcolError", VcolError) < 0) {
        Py_DECREF(VcolError);
        Py_DECREF(m);
        return NULL;
    }

    Py_INCREF(&PyVcolTableType);
    if (PyModule_AddObject(m, "Table", (PyObject *)&PyVcolTableType) < 0) {
        Py_DECREF(&PyVcolTableType);
        Py_DECREF(m);
        return NULL;
    }

    PyModule_AddObject(m, "Scan", Py_NewRef((PyObject *)&PyScanType));
    PyModule_AddObject(m, "Blob", Py_NewRef((PyObject *)&PyBlobType));
    PyModule_AddObject(m, "Writer", Py_NewRef((PyObject *)&PyWriterType));
    PyModule_AddObject(m, "Db", Py_NewRef((PyObject *)&PyDbType));

    /* Header magic / version constants */
    PyModule_AddObject(m, "VCOL_HDR_MAGIC", PyBytes_FromStringAndSize(VCOL_HDR_MAGIC, VCOL_HDR_MAGIC_LEN));
    PyModule_AddStringConstant(m, "VCOL_HDR_VERSION", VCOL_HDR_VERSION);

    /* Input kind constants */
    PyModule_AddIntConstant(m, "W5I_NUMBERS", W5I_NUMBERS);
    PyModule_AddIntConstant(m, "W5I_DATETIME", W5I_DATETIME);
    PyModule_AddIntConstant(m, "W5I_TEXT", W5I_TEXT);
    PyModule_AddIntConstant(m, "W5I_CHAR", W5I_CHAR);
    PyModule_AddIntConstant(m, "W5I_DECIMAL", W5I_DECIMAL);
    PyModule_AddIntConstant(m, "W5I_LABELS", W5I_LABELS);
    PyModule_AddIntConstant(m, "W5I_DOCS", W5I_DOCS);
    PyModule_AddIntConstant(m, "W5I_TABLE", W5I_TABLE);
    PyModule_AddIntConstant(m, "W5I_ARRAY", W5I_ARRAY);
    PyModule_AddIntConstant(m, "W5I_FILES", W5I_FILES);
    PyModule_AddIntConstant(m, "W5I_CLIPS", W5I_CLIPS);
    PyModule_AddIntConstant(m, "W5I_URL", W5I_URL);
    PyModule_AddIntConstant(m, "W5I_EMAIL", W5I_EMAIL);
    PyModule_AddIntConstant(m, "W5I_PHONE", W5I_PHONE);
    PyModule_AddIntConstant(m, "W5I_STRUCT", W5I_STRUCT);
    PyModule_AddIntConstant(m, "W5I_COMPLEX", W5I_COMPLEX);
    PyModule_AddIntConstant(m, "W5I_FRACTION", W5I_FRACTION);
    PyModule_AddIntConstant(m, "W5I_BYTES", W5I_BYTES);
    PyModule_AddIntConstant(m, "W5I_ENUM", W5I_ENUM);

    /* Value kind constants */
    PyModule_AddIntConstant(m, "W5V_NUMBERS", W5V_NUMBERS);
    PyModule_AddIntConstant(m, "W5V_DATETIME", W5V_DATETIME);
    PyModule_AddIntConstant(m, "W5V_DECIMAL", W5V_DECIMAL);
    PyModule_AddIntConstant(m, "W5V_CHAR", W5V_CHAR);
    PyModule_AddIntConstant(m, "W5V_LABELS", W5V_LABELS);
    PyModule_AddIntConstant(m, "W5V_BYTES", W5V_BYTES);
    PyModule_AddIntConstant(m, "W5V_ARRAY", W5V_ARRAY);
    PyModule_AddIntConstant(m, "W5V_CLIPS", W5V_CLIPS);

    /* Type code constants */
    PyModule_AddIntConstant(m, "W5T_TEXT", W5T_TEXT);
    PyModule_AddIntConstant(m, "W5T_JSON", W5T_JSON);
    PyModule_AddIntConstant(m, "W5T_YAML", W5T_YAML);
    PyModule_AddIntConstant(m, "W5T_AV", W5T_AV);
    PyModule_AddIntConstant(m, "W5T_TABLE", W5T_TABLE);
    PyModule_AddIntConstant(m, "W5T_DECIMAL", W5T_DECIMAL);
    PyModule_AddIntConstant(m, "W5T_BYTE", W5T_BYTE);
    PyModule_AddIntConstant(m, "W5T_BYTES", W5T_BYTES);
    PyModule_AddIntConstant(m, "W5T_STRUCT", W5T_STRUCT);
    PyModule_AddIntConstant(m, "W5T_ENUM", W5T_ENUM);

    /* Capability flags */
    PyModule_AddObject(m, "W5_CAP_ZSTD", PyLong_FromUnsignedLongLong(W5_CAP_ZSTD));
    PyModule_AddObject(m, "W5_CAP_LZMA", PyLong_FromUnsignedLongLong(W5_CAP_LZMA));
    PyModule_AddObject(m, "W5_CAP_GSRVQ", PyLong_FromUnsignedLongLong(W5_CAP_GSRVQ));
    PyModule_AddObject(m, "W5_CAP_DTR5", PyLong_FromUnsignedLongLong(W5_CAP_DTR5));
    PyModule_AddObject(m, "W5_CAP_URL5", PyLong_FromUnsignedLongLong(W5_CAP_URL5));
    PyModule_AddObject(m, "W5_CAP_FEC5", PyLong_FromUnsignedLongLong(W5_CAP_FEC5));
    PyModule_AddObject(m, "W5_CAP_ED25519", PyLong_FromUnsignedLongLong(W5_CAP_ED25519));
    PyModule_AddObject(m, "W5_CAP_APPEND_COLS", PyLong_FromUnsignedLongLong(W5_CAP_APPEND_COLS));
    PyModule_AddObject(m, "W5_CAP_ARROW_C", PyLong_FromUnsignedLongLong(W5_CAP_ARROW_C));
    PyModule_AddObject(m, "W5_CAP_VIRTUAL_IO", PyLong_FromUnsignedLongLong(W5_CAP_VIRTUAL_IO));
    PyModule_AddObject(m, "W5_CAP_SIMD_X86", PyLong_FromUnsignedLongLong(W5_CAP_SIMD_X86));

    /* Predicate operators */
    PyModule_AddIntConstant(m, "W5_OP_EQ", W5_OP_EQ);
    PyModule_AddIntConstant(m, "W5_OP_NE", W5_OP_NE);
    PyModule_AddIntConstant(m, "W5_OP_LT", W5_OP_LT);
    PyModule_AddIntConstant(m, "W5_OP_LE", W5_OP_LE);
    PyModule_AddIntConstant(m, "W5_OP_GT", W5_OP_GT);
    PyModule_AddIntConstant(m, "W5_OP_GE", W5_OP_GE);
    PyModule_AddIntConstant(m, "W5_OP_BETWEEN", W5_OP_BETWEEN);
    PyModule_AddIntConstant(m, "W5_OP_IS_NULL", W5_OP_IS_NULL);
    PyModule_AddIntConstant(m, "W5_OP_IS_NOT_NULL", W5_OP_IS_NOT_NULL);
    PyModule_AddIntConstant(m, "W5_OP_PREFIX", W5_OP_PREFIX);

    /* calls of log() */
    PyModule_AddIntConstant(m, "WORK_START", VCOL_WORK_START); PyModule_AddIntConstant(m, "WORK_WAIT", VCOL_WORK_WAIT); PyModule_AddIntConstant(m, "WORK_NEXT", VCOL_WORK_NEXT);
    PyModule_AddIntConstant(m, "WORK_CANCEL", VCOL_WORK_CANCEL); PyModule_AddIntConstant(m, "WORK_FORGET", VCOL_WORK_FORGET); PyModule_AddIntConstant(m, "WORK_STATE", VCOL_WORK_STATE);
    PyModule_AddIntConstant(m, "WORK_LIMITS", VCOL_WORK_LIMITS); PyModule_AddIntConstant(m, "WORK_DRAIN", VCOL_WORK_DRAIN);
    PyModule_AddIntConstant(m, "LOG_START", VCOL_LOG_START);
    PyModule_AddIntConstant(m, "LOG_STOP", VCOL_LOG_STOP);
    PyModule_AddIntConstant(m, "LOG_FLUSH", VCOL_LOG_FLUSH);
    PyModule_AddIntConstant(m, "LOG_LEVELS", VCOL_LOG_LEVELS);
    PyModule_AddIntConstant(m, "LOG_LIMITS", VCOL_LOG_LIMITS);
    PyModule_AddIntConstant(m, "LOG_OUTPUT", VCOL_LOG_OUTPUT);
    PyModule_AddIntConstant(m, "LOG_REMOVE", VCOL_LOG_REMOVE);
    PyModule_AddIntConstant(m, "LOG_METRICS", VCOL_LOG_METRICS);
    PyModule_AddIntConstant(m, "LOG_AUDIT_START", VCOL_LOG_AUDIT_START);
    PyModule_AddIntConstant(m, "LOG_AUDIT_STOP", VCOL_LOG_AUDIT_STOP);
    PyModule_AddIntConstant(m, "LOG_AUDIT_EVENT", VCOL_LOG_AUDIT_EVENT);
    PyModule_AddIntConstant(m, "LOG_AUDIT_SIGN", VCOL_LOG_AUDIT_SIGN);
    PyModule_AddIntConstant(m, "LOG_AUDIT_VERIFY", VCOL_LOG_AUDIT_VERIFY);
    PyModule_AddIntConstant(m, "LOG_CRASH_ON", VCOL_LOG_CRASH_ON);
    PyModule_AddIntConstant(m, "LOG_CRASH_OFF", VCOL_LOG_CRASH_OFF);
    if (py_log_at_exit(m)) { Py_DECREF(m); return NULL; }              /* also for what VCOL_LOG and VCOL_AUDIT start */

    return m;
}
