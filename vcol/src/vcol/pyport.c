#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <zlib.h>
#include "vcol.h"

/*
 * Python C-extension bridge (`_vcol`) for libvcol.
 * Exposes the full v5 reader/writer, container mutations, column-group append,
 * FEC5 Reed-Solomon repair, structured URL/Email/Phone lookups, DTR5 time-tree,
 * unstructured JSON/YAML queries & lossless sidecar, CSV/JSONL I/O, and Ed25519
 * detached signatures to Python.
 */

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
} PyWriteOpts;

static void free_write_opts(PyWriteOpts *wo) {
    if (wo->hd_arr) {
        for (uint32_t i = 0; i < wo->nhd; i++) free(wo->hd_arr[i]);
        free(wo->hd_arr);
        wo->hd_arr = NULL;
    }
    free(wo->cluster_buf);
    wo->cluster_buf = NULL;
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
    if ((v = PyDict_GetItemString(opts_dict, "collection"))) wo->w.collection = PyObject_IsTrue(v);
    if ((v = PyDict_GetItemString(opts_dict, "budget"))) wo->w.budget = PyFloat_AsDouble(v);
    if ((v = PyDict_GetItemString(opts_dict, "fec_pct"))) {
        long fp = PyLong_AsLong(v);
        if (fp < 0 || fp > 50) {
            PyErr_SetString(PyExc_ValueError, "fec_pct must be 0..50");
            return -1;
        }
        wo->w.fec_pct = (uint8_t)fp;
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
    if (PyErr_Occurred()) { free_write_opts(wo); return -1; }
    return 0;
}

/* ---------------------------------------------------------------- Python -> W5In conversion */

static int infer_list_kind(PyObject *seq, char *nk, int *nw, int *is_text) {
    Py_ssize_t n = PySequence_Fast_GET_SIZE(seq);
    int has_bool = 0, has_int = 0, has_float = 0, has_str = 0;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        if (it == Py_None) continue;
        if (PyBool_Check(it)) has_bool = 1;
        else if (PyLong_Check(it)) has_int = 1;
        else if (PyFloat_Check(it)) has_float = 1;
        else if (PyUnicode_Check(it)) has_str = 1;
        else return -1;
    }
    *is_text = 0;
    if (has_str) { *is_text = 1; return W5I_TEXT; }
    if (has_float) { *nk = 'f'; *nw = 8; return W5I_NUMBERS; }
    if (has_int) { *nk = 'i'; *nw = 8; return W5I_NUMBERS; }
    if (has_bool) { *nk = 'b'; *nw = 1; return W5I_NUMBERS; }
    /* all null or empty: default to text */
    *is_text = 1;
    return W5I_TEXT;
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

static int parse_one_col(PyObject *name_obj, PyObject *val_obj, W5In *in, W5Keep *keep) {
    memset(in, 0, sizeof *in);
    Py_ssize_t nlen = 0;
    const char *nstr = PyUnicode_AsUTF8AndSize(name_obj, &nlen);
    if (!nstr) return -1;
    in->name = (const uint8_t *)keep_dup_cstr(keep, nstr, nlen);
    if (!in->name) { PyErr_NoMemory(); return -1; }
    in->name_len = (uint32_t)nlen;

    if (PyDict_Check(val_obj)) {
        PyObject *kobj = PyDict_GetItemString(val_obj, "kind");
        PyObject *vobj = PyDict_GetItemString(val_obj, "values");
        if (!kobj || !vobj) {
            PyErr_SetString(PyExc_ValueError, "column spec dict requires 'kind' and 'values'");
            return -1;
        }
        const char *ks = PyUnicode_AsUTF8(kobj);
        if (!ks) return -1;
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
        } else if (!strcmp(ks, "bytes")) {
            in->kind = W5I_TEXT;
            rc = fill_bytes_col(seq, in, keep, 1);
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
    int nw = 8, is_text = 0;
    int kind = infer_list_kind(seq, &nk, &nw, &is_text);
    int rc = -1;
    if (kind < 0) {
        PyErr_SetString(PyExc_TypeError, "unsupported Python value type in column list");
    } else if (is_text) {
        in->kind = W5I_TEXT;
        rc = fill_bytes_col(seq, in, keep, 0);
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
        if (v->formats) return PyBytes_FromStringAndSize((const char *)(v->bytes + a), (Py_ssize_t)len);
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
    int64_t idx = w5set_find_name(s, (const uint8_t *)nm, (uint32_t)len);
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
} PyVcolTable;

static int ensure_open(PyVcolTable *self) {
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
    static char *kwlist[] = {"path", "profile", NULL};
    const char *path = NULL;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|i", kwlist, &path, &profile)) return -1;
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    char err[512] = "";
    Py_BEGIN_ALLOW_THREADS
    self->set = w5set_open(path, profile, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (!self->set) { set_vcol_err(err); return -1; }
    return 0;
}

static PyObject *table_close(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    Py_RETURN_NONE;
}

static PyObject *table_enter(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    Py_INCREF(self);
    return (PyObject *)self;
}

static PyObject *table_exit(PyVcolTable *self, PyObject *Py_UNUSED(args)) {
    if (self->set) { w5set_close(self->set); self->set = NULL; }
    Py_RETURN_FALSE;
}

static Py_ssize_t table_len(PyVcolTable *self) {
    if (!self->set) { PyErr_SetString(PyExc_ValueError, "Table is closed"); return -1; }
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
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_values(self->set, col, start, count, &v, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_read_columns(self->set, cids, nc, start, count, threads, outs, err, sizeof err);
    Py_END_ALLOW_THREADS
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

static PyObject *table_find(PyVcolTable *self, PyObject *args, PyObject *kw) {
    if (ensure_open(self)) return NULL;
    static char *kwlist[] = {"col", "low", "high", NULL};
    PyObject *col_obj = NULL, *low_obj = NULL, *high_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "OO|O", kwlist, &col_obj, &low_obj, &high_obj)) return NULL;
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
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_find(self->set, col, (const uint8_t *)lp, (uint64_t)ll, (const uint8_t *)hp, (uint64_t)hl, &rows, &n, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { set_vcol_err(err); return NULL; }
    PyObject *res = u64_arr_to_py(rows, n);
    free(rows);
    return res;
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
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_doc_find(self->set, col, path, (const uint8_t *)lp, (uint64_t)ll, (const uint8_t *)hp, (uint64_t)hl, &rows, &n, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    W5R *r = w5set_file(self->set, 0, NULL);
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5r_url_find_domain(r, col, domain, suffix, &rows, &n, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    W5R *r = w5set_file(self->set, 0, NULL);
    uint64_t *rows = NULL, n = 0;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5r_phone_find_cc(r, col, cc, &rows, &n, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_field(self->set, col, row, (const uint8_t *)path, (uint64_t)pl, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    W5R *r = w5set_file(self->set, 0, NULL);
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5r_fields(r, col, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    W5R *r = w5set_file(self->set, 0, NULL);
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5r_raw_yaml(r, col, row, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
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
    Py_BEGIN_ALLOW_THREADS
    row = w5set_row_of(self->set, col, is_int, (const uint8_t *)ks, (uint64_t)kl, ikey, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (row == -2) { set_vcol_err(err); return NULL; }
    if (row < 0) Py_RETURN_NONE;
    return PyLong_FromLongLong(row);
}

static PyObject *table_history(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    W5R *r = w5set_file(self->set, 0, NULL);
    WJBuf out = {0};
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5r_history(r, &out, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc) { free(out.p); set_vcol_err(err); return NULL; }
    PyObject *res = PyUnicode_FromStringAndSize((const char *)out.p, (Py_ssize_t)out.n);
    free(out.p);
    return res;
}

static PyObject *table_verify(PyVcolTable *self, PyObject *Py_UNUSED(ignored)) {
    if (ensure_open(self)) return NULL;
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5set_verify(self->set, err, sizeof err);
    Py_END_ALLOW_THREADS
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

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        if (cnames) { for (uint32_t i = 0; i < nc; i++) free(cnames[i]); free(cnames); }
        PyErr_SetFromErrnoWithFilename(PyExc_OSError, path);
        return NULL;
    }
    char err[512] = "";
    int rc;
    Py_BEGIN_ALLOW_THREADS
    rc = w5_dump(self->set, (const char *const *)cnames, nc, NULL, 0, (int64_t)limit, jsonl, row_id, escape, fp, err, sizeof err);
    if (fclose(fp) != 0 && !rc) rc = -1;
    Py_END_ALLOW_THREADS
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

static PyMethodDef PyVcolTable_methods[] = {
    {"close", (PyCFunction)table_close, METH_NOARGS, "Close the table."},
    {"__enter__", (PyCFunction)table_enter, METH_NOARGS, "Enter context manager."},
    {"__exit__", (PyCFunction)table_exit, METH_VARARGS, "Exit context manager."},
    {"columns", (PyCFunction)table_columns, METH_NOARGS, "Return list of column names."},
    {"schema", (PyCFunction)table_schema, METH_NOARGS, "Return dict of column name -> type name."},
    {"read_column", (PyCFunction)table_read_column, METH_VARARGS | METH_KEYWORDS, "Read one column slice into a list."},
    {"read_columns", (PyCFunction)table_read_columns, METH_VARARGS | METH_KEYWORDS, "Read multiple columns in parallel into a list of lists."},
    {"read_dict", (PyCFunction)table_read_dict, METH_VARARGS | METH_KEYWORDS, "Read multiple columns in parallel into a dict of name -> list."},
    {"find", (PyCFunction)table_find, METH_VARARGS | METH_KEYWORDS, "Find row indices where col in [low, high]."},
    {"doc_find", (PyCFunction)table_doc_find, METH_VARARGS | METH_KEYWORDS, "Predicate pushdown on a JSON/YAML document path."},
    {"url_find_domain", (PyCFunction)table_url_find_domain, METH_VARARGS | METH_KEYWORDS, "Lookup URL/email rows by domain (and optional suffix)."},
    {"phone_find_cc", (PyCFunction)table_phone_find_cc, METH_VARARGS | METH_KEYWORDS, "Lookup phone rows by calling code digits."},
    {"field", (PyCFunction)table_field, METH_VARARGS | METH_KEYWORDS, "Extract one JSON field by dotted path for a row."},
    {"fields", (PyCFunction)table_fields, METH_VARARGS, "Return JSON object describing paths and types of a document column."},
    {"raw_yaml", (PyCFunction)table_raw_yaml, METH_VARARGS, "Retrieve verbatim YAML bytes from vcol.rawyaml sidecar."},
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
        FILE *fp = fopen(dst, "wb");
        if (!fp) snprintf(err, errlen, "cannot open '%s' for writing", dst);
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

    FILE *fp = fopen(src, "rb");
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

    FILE *fp = fopen(dst, "wb");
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

    FILE *fp = fopen(dst, "wb");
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
static uint16_t fb_r16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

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
            FILE *fp = fopen(dst, "wb");
            if (!fp) { snprintf(err, sizeof err, "cannot open '%s'", dst); rc = -1; }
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

    FILE *fp = fopen(src, "rb");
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
            in[i].kind = (dtype == W5T_JSON || dtype == W5T_YAML) ? W5I_DOCS : W5I_TEXT;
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

/* ---- pure-C XLSX writer & reader (minimal ZIP via zlib) */

typedef struct { char name[64]; uint32_t crc, csz, usz, off; } ZipEnt;
static void xml_esc_puts(FbBuf *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '&') fb_put(b, "&amp;", 5);
        else if (c == '<') fb_put(b, "&lt;", 4);
        else if (c == '>') fb_put(b, "&gt;", 4);
        else if (c == '"') fb_put(b, "&quot;", 6);
        else if ((unsigned char)c >= 0x20 || c == '\t' || c == '\n' || c == '\r') fb_put(b, &c, 1);
    }
}
static int zip_add_entry(FbBuf *z, ZipEnt *e, const char *name, const uint8_t *data, size_t len) {
    memset(e, 0, sizeof *e);
    strncpy(e->name, name, sizeof e->name - 1);
    e->off = (uint32_t)z->n;
    e->usz = (uint32_t)len;
    e->crc = (uint32_t)crc32(0L, data, (uInt)len);
    uLongf ccap = compressBound((uLong)len) + 32;
    uint8_t *cbuf = (uint8_t *)malloc(ccap);
    if (!cbuf) return -1;
    z_stream zs = {0};
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { free(cbuf); return -1; }
    zs.next_in = (Bytef *)data; zs.avail_in = (uInt)len;
    zs.next_out = cbuf; zs.avail_out = (uInt)ccap;
    int dr = deflate(&zs, Z_FINISH);
    deflateEnd(&zs);
    if (dr != Z_STREAM_END) { free(cbuf); return -1; }
    e->csz = (uint32_t)zs.total_out;
    uint16_t nlen = (uint16_t)strlen(e->name);
    uint8_t lh[30] = {0x50,0x4b,0x03,0x04, 20,0, 0,0, 8,0, 0,0,0,0};
    memcpy(lh + 14, &e->crc, 4); memcpy(lh + 18, &e->csz, 4); memcpy(lh + 22, &e->usz, 4); memcpy(lh + 26, &nlen, 2);
    fb_put(z, lh, 30); fb_put(z, e->name, nlen); fb_put(z, cbuf, e->csz);
    free(cbuf);
    return 0;
}
static void zip_finish(FbBuf *z, const ZipEnt *es, int ne) {
    uint32_t cd_off = (uint32_t)z->n;
    for (int i = 0; i < ne; i++) {
        uint16_t nlen = (uint16_t)strlen(es[i].name);
        uint8_t ch[46] = {0x50,0x4b,0x01,0x02, 20,0, 20,0, 0,0, 8,0, 0,0,0,0};
        memcpy(ch + 16, &es[i].crc, 4); memcpy(ch + 20, &es[i].csz, 4); memcpy(ch + 24, &es[i].usz, 4);
        memcpy(ch + 28, &nlen, 2); memcpy(ch + 42, &es[i].off, 4);
        fb_put(z, ch, 46); fb_put(z, es[i].name, nlen);
    }
    uint32_t cd_sz = (uint32_t)z->n - cd_off;
    uint16_t n16 = (uint16_t)ne;
    uint8_t eocd[22] = {0x50,0x4b,0x05,0x06};
    memcpy(eocd + 8, &n16, 2); memcpy(eocd + 10, &n16, 2);
    memcpy(eocd + 12, &cd_sz, 4); memcpy(eocd + 16, &cd_off, 4);
    fb_put(z, eocd, 22);
}

static PyObject *py_to_xlsx(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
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
    Py_BEGIN_ALLOW_THREADS
    W5Val *vals = (W5Val *)calloc(nc ? nc : 1, sizeof *vals);
    if (!vals) rc = -1;
    else {
        rc = w5set_read_columns(s, cids, nc, 0, nrows, 0, vals, err, sizeof err);
        if (!rc) {
            FbBuf sh = {0}, z = {0};
            const char *hdr = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>";
            fb_put(&sh, hdr, strlen(hdr));
            fb_put(&sh, "<row r=\"1\">", 11);
            for (uint32_t c = 0; c < nc; c++) {
                uint32_t nl = 0; const uint8_t *nm = w5set_col_name(s, cids[c], &nl);
                fb_put(&sh, "<c t=\"inlineStr\"><is><t>", 24);
                xml_esc_puts(&sh, (const char *)nm, nl);
                fb_put(&sh, "</t></is></c>", 13);
            }
            fb_put(&sh, "</row>", 6);
            char tmp[64];
            for (uint64_t r = 0; r < nrows; r++) {
                int rl = snprintf(tmp, sizeof tmp, "<row r=\"%llu\">", (unsigned long long)(r + 2));
                fb_put(&sh, tmp, (size_t)rl);
                for (uint32_t c = 0; c < nc; c++) {
                    W5Val *v = &vals[c];
                    if (v->valid && !v->valid[r]) continue;
                    if (v->kind == W5V_NUMBERS && v->k != 'b' && v->dtype != 0x30) {
                        WJBuf jb = {0};
                        if (!w5v_json(v, r, 0, &jb) && jb.n && strcmp((char *)jb.p, "null")) {
                            fb_put(&sh, "<c><v>", 6); fb_put(&sh, jb.p, jb.n); fb_put(&sh, "</v></c>", 8);
                        }
                        free(jb.p);
                    } else if (v->kind == W5V_BYTES) {
                        uint64_t a = r ? v->ends[r - 1] : 0, l = v->ends[r] - a;
                        fb_put(&sh, "<c t=\"inlineStr\"><is><t>", 24);
                        xml_esc_puts(&sh, (const char *)(v->bytes + a), (size_t)l);
                        fb_put(&sh, "</t></is></c>", 13);
                    } else {
                        WJBuf jb = {0};
                        if (!w5v_json(v, r, 0, &jb) && jb.n) {
                            const char *p = (const char *)jb.p; size_t l = jb.n;
                            if (l >= 2 && p[0] == '"' && p[l - 1] == '"') { p++; l -= 2; }
                            fb_put(&sh, "<c t=\"inlineStr\"><is><t>", 24);
                            xml_esc_puts(&sh, p, l);
                            fb_put(&sh, "</t></is></c>", 13);
                        }
                        free(jb.p);
                    }
                }
                fb_put(&sh, "</row>", 6);
            }
            fb_put(&sh, "</sheetData></worksheet>", 24);

            static const char *ct = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>";
            static const char *rels = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>";
            static const char *wb = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>";
            static const char *wbrels = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>";

            ZipEnt es[5];
            zip_add_entry(&z, &es[0], "[Content_Types].xml", (const uint8_t *)ct, strlen(ct));
            zip_add_entry(&z, &es[1], "_rels/.rels", (const uint8_t *)rels, strlen(rels));
            zip_add_entry(&z, &es[2], "xl/workbook.xml", (const uint8_t *)wb, strlen(wb));
            zip_add_entry(&z, &es[3], "xl/_rels/workbook.xml.rels", (const uint8_t *)wbrels, strlen(wbrels));
            zip_add_entry(&z, &es[4], "xl/worksheets/sheet1.xml", sh.p, sh.n);
            zip_finish(&z, es, 5);
            free(sh.p);
            FILE *fp = fopen(dst, "wb");
            if (!fp) { snprintf(err, sizeof err, "cannot open '%s'", dst); rc = -1; }
            else {
                if (fwrite(z.p, 1, z.n, fp) != z.n) { snprintf(err, sizeof err, "write error"); rc = -1; }
                if (fclose(fp) != 0 && !rc) { snprintf(err, sizeof err, "close error"); rc = -1; }
            }
            free(z.p);
        }
        for (uint32_t i = 0; i < nc; i++) w5v_free(&vals[i]);
        free(vals);
    }
    Py_END_ALLOW_THREADS
    free(cids); w5set_close(s);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

static uint8_t *zip_extract(const uint8_t *z, size_t zlen, const char *target, size_t *out_len) {
    if (zlen < 22) return NULL;
    size_t eocd = zlen - 22;
    while (eocd > 0 && !(z[eocd] == 0x50 && z[eocd+1] == 0x4b && z[eocd+2] == 0x05 && z[eocd+3] == 0x06)) eocd--;
    if (!(z[eocd] == 0x50 && z[eocd+1] == 0x4b && z[eocd+2] == 0x05 && z[eocd+3] == 0x06)) return NULL;
    uint16_t nent = fb_r16(z + eocd + 10);
    uint32_t cd_off = fb_r32(z + eocd + 16);
    size_t pos = cd_off, tlen = strlen(target);
    for (uint16_t i = 0; i < nent && pos + 46 <= zlen; i++) {
        if (fb_r32(z + pos) != 0x02014b50u) break;
        uint16_t meth = fb_r16(z + pos + 10), nl = fb_r16(z + pos + 28), el = fb_r16(z + pos + 30), cl = fb_r16(z + pos + 32);
        uint32_t csz = fb_r32(z + pos + 20), usz = fb_r32(z + pos + 24), lho = fb_r32(z + pos + 42);
        if (nl == tlen && !memcmp(z + pos + 46, target, tlen)) {
            if (lho + 30 > zlen) return NULL;
            uint16_t lnl = fb_r16(z + lho + 26), lel = fb_r16(z + lho + 28);
            size_t doff = (size_t)lho + 30 + lnl + lel;
            if (doff + csz > zlen) return NULL;
            uint8_t *out = (uint8_t *)malloc((size_t)usz + 1);
            if (!out) return NULL;
            if (meth == 0) { memcpy(out, z + doff, usz); out[usz] = 0; *out_len = usz; return out; }
            if (meth == 8) {
                z_stream zs = {0};
                if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { free(out); return NULL; }
                zs.next_in = (Bytef *)(z + doff); zs.avail_in = csz;
                zs.next_out = out; zs.avail_out = usz;
                int ir = inflate(&zs, Z_FINISH);
                inflateEnd(&zs);
                if (ir != Z_STREAM_END) { free(out); return NULL; }
                out[usz] = 0; *out_len = usz; return out;
            }
            free(out); return NULL;
        }
        pos += 46 + nl + el + cl;
    }
    return NULL;
}

static char *xml_unesc_dup(const char *s, size_t n) {
    char *o = (char *)malloc(n + 1);
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '&') {
            if (i + 4 <= n && !memcmp(s + i, "&lt;", 4)) { o[j++] = '<'; i += 3; continue; }
            if (i + 4 <= n && !memcmp(s + i, "&gt;", 4)) { o[j++] = '>'; i += 3; continue; }
            if (i + 5 <= n && !memcmp(s + i, "&amp;", 5)) { o[j++] = '&'; i += 4; continue; }
            if (i + 6 <= n && !memcmp(s + i, "&quot;", 6)) { o[j++] = '"'; i += 5; continue; }
            if (i + 6 <= n && !memcmp(s + i, "&apos;", 6)) { o[j++] = '\''; i += 5; continue; }
        }
        o[j++] = s[i];
    }
    o[j] = 0;
    return o;
}

static PyObject *py_from_xlsx(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"src", "dst", "options", NULL};
    const char *src = NULL, *dst = NULL;
    PyObject *opts_obj = Py_None;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|O", kwlist, &src, &dst, &opts_obj)) return NULL;
    PyWriteOpts wo;
    if (parse_write_opts(opts_obj, &wo)) return NULL;

    FILE *fp = fopen(src, "rb");
    if (!fp) { free_write_opts(&wo); PyErr_SetFromErrnoWithFilename(PyExc_OSError, src); return NULL; }
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint8_t *zbuf = (sz > 0) ? (uint8_t *)malloc((size_t)sz) : NULL;
    if (!zbuf || fread(zbuf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(zbuf); fclose(fp); free_write_opts(&wo); set_vcol_err("cannot read XLSX file"); return NULL;
    }
    fclose(fp);

    size_t ssl = 0, shl = 0;
    uint8_t *ssxml = zip_extract(zbuf, (size_t)sz, "xl/sharedStrings.xml", &ssl);
    uint8_t *shxml = zip_extract(zbuf, (size_t)sz, "xl/worksheets/sheet1.xml", &shl);
    free(zbuf);
    if (!shxml) { free(ssxml); free_write_opts(&wo); set_vcol_err("XLSX missing xl/worksheets/sheet1.xml"); return NULL; }

    /* parse sharedStrings */
    char **sst = NULL; uint32_t nsst = 0, capsst = 0;
    if (ssxml) {
        const char *p = (const char *)ssxml;
        while ((p = strstr(p, "<t")) != NULL) {
            p = strchr(p, '>'); if (!p) break; p++;
            const char *e = strstr(p, "</t>"); if (!e) break;
            if (nsst == capsst) { capsst = capsst ? capsst * 2 : 64; sst = (char **)realloc(sst, capsst * sizeof(char *)); }
            sst[nsst++] = xml_unesc_dup(p, (size_t)(e - p));
            p = e + 4;
        }
        free(ssxml);
    }

    /* parse rows from sheet1.xml */
    char **headers = NULL; uint32_t ncols = 0;
    char ***cells = NULL; uint64_t nrows = 0, rcap = 64;
    const char *p = (const char *)shxml;
    int first_row = 1;
    while ((p = strstr(p, "<row")) != NULL) {
        const char *re = strstr(p, "</row>"); if (!re) break;
        const char *cp = p;
        char **rvals = NULL; uint32_t rn = 0, rccap = 16;
        rvals = (char **)calloc(rccap, sizeof(char *));
        while ((cp = strstr(cp, "<c")) != NULL && cp < re) {
            const char *ce = strstr(cp, "</c>");
            const char *gt = strchr(cp, '>');
            if (!gt || gt >= re) break;
            int is_str = 0, is_inline = 0;
            const char *ta = strstr(cp, "t=\"");
            if (ta && ta < gt) {
                if (!strncmp(ta + 3, "s\"", 2)) is_str = 1;
                else if (!strncmp(ta + 3, "inlineStr\"", 10)) is_inline = 1;
            }
            char *val = NULL;
            if (ce && ce < re) {
                const char *ts = is_inline ? strstr(gt, "<t") : strstr(gt, "<v");
                if (ts && ts < ce) {
                    const char *tg = strchr(ts, '>');
                    const char *te = is_inline ? strstr(tg ? tg : ts, "</t>") : strstr(tg ? tg : ts, "</v>");
                    if (tg && te && te < ce) {
                        char *raw = xml_unesc_dup(tg + 1, (size_t)(te - (tg + 1)));
                        if (is_str) {
                            unsigned long idx = strtoul(raw, NULL, 10);
                            val = (idx < nsst) ? v9_strdup(sst[idx]) : v9_strdup("");
                            free(raw);
                        } else val = raw;
                    }
                }
            }
            if (!val) val = v9_strdup("");
            if (rn == rccap) { rccap *= 2; rvals = (char **)realloc(rvals, rccap * sizeof(char *)); }
            rvals[rn++] = val;
            cp = (ce && ce < re) ? ce + 4 : gt + 1;
        }
        if (first_row) {
            headers = rvals; ncols = rn; first_row = 0;
            cells = (char ***)calloc(ncols ? ncols : 1, sizeof(char **));
            for (uint32_t c = 0; c < ncols; c++) cells[c] = (char **)calloc(rcap, sizeof(char *));
        } else if (ncols) {
            if (nrows == rcap) {
                rcap *= 2;
                for (uint32_t c = 0; c < ncols; c++) cells[c] = (char **)realloc(cells[c], rcap * sizeof(char *));
            }
            for (uint32_t c = 0; c < ncols; c++) cells[c][nrows] = (c < rn) ? rvals[c] : v9_strdup("");
            for (uint32_t c = ncols; c < rn; c++) free(rvals[c]);
            free(rvals);
            nrows++;
        } else free(rvals);
        p = re + 6;
    }
    free(shxml);
    for (uint32_t i = 0; i < nsst; i++) free(sst[i]);
    free(sst);

    char err[512] = "";
    int rc = -1;
    if (ncols) {
        Py_BEGIN_ALLOW_THREADS
        rc = write_w5_from_string_grid(dst, headers, ncols, cells, nrows, &wo.w, err, sizeof err);
        Py_END_ALLOW_THREADS
    } else snprintf(err, sizeof err, "XLSX sheet1 is empty");
    for (uint32_t c = 0; c < ncols; c++) {
        for (uint64_t r = 0; r < nrows; r++) free(cells[c][r]);
        free(cells[c]); free(headers[c]);
    }
    free(cells); free(headers); free_write_opts(&wo);
    if (rc) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
}

/* ---- Parquet & Apache Arrow IPC (via pyarrow CPython module) */

static PyObject *py_to_pyarrow_table(const char *src, PyObject *cols_obj, long long limit) {
    PyObject *pa = PyImport_ImportModule("pyarrow");
    if (!pa) {
        PyErr_SetString(VcolError ? VcolError : PyExc_RuntimeError, "pyarrow is required for Parquet/Arrow conversion");
        return NULL;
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

static PyObject *py_write_from_pyarrow_table(PyObject *tbl, const char *dst, PyObject *opts_obj) {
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

static PyObject *call_to_fmt(const char *fmt, const char *src, const char *dst) {
    PyObject *a = Py_BuildValue("(ss)", src, dst);
    PyObject *r = NULL;
    if (!strcmp(fmt, "csv")) r = py_to_csv(NULL, a, NULL);
    else if (!strcmp(fmt, "tsv")) r = py_to_tsv(NULL, a, NULL);
    else if (!strcmp(fmt, "json")) r = py_to_json(NULL, a, NULL);
    else if (!strcmp(fmt, "jsonl")) r = py_to_jsonl(NULL, a, NULL);
    else if (!strcmp(fmt, "xlsx")) r = py_to_xlsx(NULL, a, NULL);
    else if (!strcmp(fmt, "parquet")) r = py_to_parquet(NULL, a, NULL);
    else if (!strcmp(fmt, "arrow")) r = py_to_arrow(NULL, a, NULL);
    else if (!strcmp(fmt, "flatbuffer")) r = py_to_flatbuffer(NULL, a, NULL);
    else PyErr_Format(PyExc_ValueError, "unsupported output format '%s'", fmt);
    Py_DECREF(a);
    return r;
}

static int sniff_vcol_file(const char *path) {
    FILE *fp = fopen(path, "rb");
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
    Py_RETURN_NONE;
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
    Py_RETURN_NONE;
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
    int r = w5box_is(path);
    if (r < 0) { PyErr_SetFromErrnoWithFilename(PyExc_OSError, path); return NULL; }
    return PyBool_FromLong(r);
}

static PyObject *py_state(PyObject *Py_UNUSED(self), PyObject *args) {
    const char *path = NULL;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    W5State st;
    char err[512] = "";
    if (w5box_state(path, &st, err, sizeof err)) { set_vcol_err(err); return NULL; }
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
    if (w5_sign(path, priv, sig, pw, out_path, sizeof out_path, err, sizeof err)) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(out_path);
}

static PyObject *py_check_sig(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "public_path", "sig_path", NULL};
    const char *path = NULL, *pub = NULL, *sig = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "ss|z", kwlist, &path, &pub, &sig)) return NULL;
    char fp[65] = "", err[512] = "";
    if (w5_check_sig(path, pub, sig, fp, err, sizeof err)) { set_vcol_err(err); return NULL; }
    return PyUnicode_FromString(fp);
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
        int64_t col = w5set_find_name(s, (const uint8_t *)conds[k].col, (uint32_t)strlen(conds[k].col));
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
    int box = w5box_is(path);
    V9Stat st;
    if (v9_stat(path, &st)) {
        w5set_close(s);
        PyErr_SetFromErrnoWithFilename(PyExc_OSError, path);
        return NULL;
    }
    int64_t cl = w5r_cluster(r);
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
        const uint8_t *nm = w5r_name(r, (uint32_t)cl, &nl);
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
            FILE *fp = fopen(out_path, "wb");
            if (!fp) { snprintf(err, sizeof err, "cannot open '%s' for writing", out_path); rc = -1; }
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
    if (w5box_state(path, &st, err, sizeof err)) { set_vcol_err(err); return NULL; }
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
    int box = w5box_is(path);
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
    return Py_BuildValue("{s:O,s:O}", "ok", Py_True, "container", Py_False);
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
    if (untrusted) {
        v9_set_default_limit(256ull << 20);
        v9_set_no_mmap(1);
    }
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
        int64_t col = w5set_find_name(s, (const uint8_t *)conds[k].col, (uint32_t)strlen(conds[k].col));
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
    W5Many *s = w5set_open(path, profile, err, sizeof err);
    if (!s) { set_vcol_err(err); return NULL; }
    W5FileStats st;
    int rc = w5set_stats(s, &st, err, sizeof err);
    w5set_close(s);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    PyObject *integ = Py_BuildValue(
        "{s:y#,s:y#,s:y#,s:K,s:K,s:K}",
        "hdr_sha256", (const char *)st.integrity.hdr_sha256, (Py_ssize_t)32,
        "meta_sha256", (const char *)st.integrity.meta_sha256, (Py_ssize_t)32,
        "data_sha256", (const char *)st.integrity.data_sha256, (Py_ssize_t)32,
        "hdr_ecc_bit", (unsigned long long)st.integrity.hdr_ecc_bit,
        "meta_ecc_bit", (unsigned long long)st.integrity.meta_ecc_bit,
        "data_ecc_bit", (unsigned long long)st.integrity.data_ecc_bit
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
        int64_t idx = w5set_find_name(s, (const uint8_t *)nm, (uint32_t)nl);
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
    W5Many *s = w5set_open(path, profile, err, sizeof err);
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
    PyObject *seq = PySequence_Fast(ids_obj, "row_ids must be a sequence");
    if (!seq) return NULL;
    Py_ssize_t nrows = PySequence_Fast_GET_SIZE(seq);
    uint64_t *row_ids = (uint64_t *)malloc((size_t)(nrows ? nrows : 1) * sizeof(uint64_t));
    if (!row_ids) { Py_DECREF(seq); return PyErr_NoMemory(); }
    for (Py_ssize_t i = 0; i < nrows; i++) {
        PyObject *it = PySequence_Fast_GET_ITEM(seq, i);
        unsigned long long r = PyLong_AsUnsignedLongLong(it);
        if (PyErr_Occurred()) { free(row_ids); Py_DECREF(seq); return NULL; }
        row_ids[i] = (uint64_t)r;
    }
    Py_DECREF(seq);

    char err[256] = "";
    W5Many *s = w5set_open(path, profile, err, sizeof err);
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
    int rc = w5set_take(s, cidx, nc, row_ids, (uint64_t)nrows, vals, err, sizeof err);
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

static PyObject *py_filter(PyObject *Py_UNUSED(self), PyObject *args, PyObject *kw) {
    static char *kwlist[] = {"path", "preds", "match_all", "profile", NULL};
    const char *path = NULL;
    PyObject *preds_obj = NULL;
    int match_all = 1, profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "sO|pi", kwlist, &path, &preds_obj, &match_all, &profile)) return NULL;
    char err[256] = "";
    W5Many *s = w5set_open(path, profile, err, sizeof err);
    if (!s) { set_vcol_err(err); return NULL; }
    PyObject *seq = PySequence_Fast(preds_obj, "preds must be a sequence of tuples");
    if (!seq) { w5set_close(s); return NULL; }
    Py_ssize_t np = PySequence_Fast_GET_SIZE(seq);
    W5Pred *preds = (W5Pred *)calloc((size_t)(np ? np : 1), sizeof(W5Pred));
    char **keep_s = (char **)calloc((size_t)(np * 2 + 1), sizeof(char *));
    uint32_t nk = 0;
    int bad = 0;
    for (Py_ssize_t i = 0; i < np && !bad; i++) {
        PyObject *tup = PySequence_Fast_GET_ITEM(seq, i);
        PyObject *tseq = PySequence_Fast(tup, "each predicate must be (col, op[, val[, val2]])");
        if (!tseq) { bad = 1; break; }
        Py_ssize_t tl = PySequence_Fast_GET_SIZE(tseq);
        if (tl < 2) { PyErr_SetString(PyExc_ValueError, "predicate tuple needs at least (col, op)"); Py_DECREF(tseq); bad = 1; break; }
        int64_t cidx = py_resolve_col_idx(s, PySequence_Fast_GET_ITEM(tseq, 0));
        if (cidx < 0 || py_parse_pred_op(PySequence_Fast_GET_ITEM(tseq, 1), &preds[i].op) != 0) { Py_DECREF(tseq); bad = 1; break; }
        preds[i].col = (uint32_t)cidx;
        if (tl >= 3) {
            PyObject *v1 = PySequence_Fast_GET_ITEM(tseq, 2);
            if (v1 != Py_None) {
                PyObject *vs = PyUnicode_Check(v1) ? v1 : PyObject_Str(v1);
                if (!vs) { Py_DECREF(tseq); bad = 1; break; }
                Py_ssize_t vl = 0;
                const char *vp = PyUnicode_AsUTF8AndSize(vs, &vl);
                if (vp) {
                    keep_s[nk] = (char *)malloc((size_t)vl + 1);
                    memcpy(keep_s[nk], vp, (size_t)vl);
                    keep_s[nk][vl] = 0;
                    preds[i].val = (const uint8_t *)keep_s[nk];
                    preds[i].val_len = (uint64_t)vl;
                    nk++;
                }
                if (vs != v1) Py_DECREF(vs);
            }
        }
        if (tl >= 4) {
            PyObject *v2 = PySequence_Fast_GET_ITEM(tseq, 3);
            if (v2 != Py_None) {
                PyObject *vs = PyUnicode_Check(v2) ? v2 : PyObject_Str(v2);
                if (!vs) { Py_DECREF(tseq); bad = 1; break; }
                Py_ssize_t vl = 0;
                const char *vp = PyUnicode_AsUTF8AndSize(vs, &vl);
                if (vp) {
                    keep_s[nk] = (char *)malloc((size_t)vl + 1);
                    memcpy(keep_s[nk], vp, (size_t)vl);
                    keep_s[nk][vl] = 0;
                    preds[i].val2 = (const uint8_t *)keep_s[nk];
                    preds[i].val2_len = (uint64_t)vl;
                    nk++;
                }
                if (vs != v2) Py_DECREF(vs);
            }
        }
        Py_DECREF(tseq);
    }
    Py_DECREF(seq);
    if (bad) {
        for (uint32_t i = 0; i < nk; i++) free(keep_s[i]);
        free(keep_s); free(preds); w5set_close(s);
        return NULL;
    }
    uint64_t *rows = NULL, rn = 0;
    int rc = w5set_filter(s, preds, (uint32_t)np, match_all, &rows, &rn, err, sizeof err);
    for (uint32_t i = 0; i < nk; i++) free(keep_s[i]);
    free(keep_s); free(preds); w5set_close(s);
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
    int rc = w5_delete_rows(path, row_ids, (uint64_t)n, &wo.w, err, sizeof err);
    free_write_opts(&wo);
    free(row_ids);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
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
    int rc = w5_upsert(path, key_col, in, nc, &wo.w, err, sizeof err);
    free_write_opts(&wo);
    w5b_keep_free(&keep);
    if (rc != 0) { set_vcol_err(err); return NULL; }
    Py_RETURN_NONE;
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
    static char *kwlist[] = {"path", "cols", "start", "count", "profile", NULL};
    const char *path = NULL;
    PyObject *cols_obj = Py_None, *count_obj = Py_None;
    unsigned long long start = 0;
    int profile = 2;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "s|OKOi", kwlist, &path, &cols_obj, &start, &count_obj, &profile)) return NULL;
    char err[256] = "";
    W5Many *s = w5set_open(path, profile, err, sizeof err);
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
    int rc = w5set_export_arrow(s, cidx, nc, (uint64_t)start, count, sc, ar, err, sizeof err);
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

/* ---------------------------------------------------------------- module definition */

static PyMethodDef module_methods[] = {
    {"open", (PyCFunction)py_open, METH_VARARGS | METH_KEYWORDS, "Open a .vcol file or container."},
    {"write", (PyCFunction)py_write, METH_VARARGS | METH_KEYWORDS, "Write columns dict to a .vcol file."},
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
    {"to_tsv", (PyCFunction)py_to_tsv, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to TSV."},
    {"from_json", (PyCFunction)py_from_json, METH_VARARGS | METH_KEYWORDS, "Convert JSON file to .vcol."},
    {"to_json", (PyCFunction)py_to_json, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to JSON."},
    {"from_xlsx", (PyCFunction)py_from_xlsx, METH_VARARGS | METH_KEYWORDS, "Convert XLSX file to .vcol."},
    {"to_xlsx", (PyCFunction)py_to_xlsx, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to XLSX."},
    {"from_parquet", (PyCFunction)py_from_parquet, METH_VARARGS | METH_KEYWORDS, "Convert Parquet file to .vcol."},
    {"to_parquet", (PyCFunction)py_to_parquet, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to Parquet."},
    {"from_arrow", (PyCFunction)py_from_arrow, METH_VARARGS | METH_KEYWORDS, "Convert Arrow IPC/Feather file to .vcol."},
    {"to_arrow", (PyCFunction)py_to_arrow, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to Arrow IPC/Feather."},
    {"from_flatbuffer", (PyCFunction)py_from_flatbuffer, METH_VARARGS | METH_KEYWORDS, "Convert VCFB FlatBuffer file to .vcol."},
    {"to_flatbuffer", (PyCFunction)py_to_flatbuffer, METH_VARARGS | METH_KEYWORDS, "Export a .vcol file to VCFB FlatBuffer."},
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
    {"check_sig", (PyCFunction)py_check_sig, METH_VARARGS | METH_KEYWORDS, "Verify detached Ed25519 signature."},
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
    if (PyType_Ready(&PyVcolTableType) < 0) return NULL;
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

    return m;
}
