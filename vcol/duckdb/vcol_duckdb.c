/* DuckDB extension for VCL9 files (C, DuckDB's stable C extension API, v1.2.0 and later).
 *
 *   LOAD 'vcol.duckdb_extension';
 *   SELECT city, avg(price) FROM read_vcol('t.vcol') GROUP BY city;
 *   SELECT * FROM read_vcol('t.vcol', lookup := {'city': 'lima', 'age': [30, 39]});   -- vcol's own lookup: block filters, zone maps, value counts
 *
 * read_vcol(path [, lookup := STRUCT]) scans a VCL9 file with the C reader of this repository (native/vcol9_read.c). Projection is pushed down (only the columns the
 * query uses are decoded), the scan runs in parallel (one task per 65536 rows, each thread has its own file handle), and `lookup` is answered by the file's own
 * indexes before a row is decoded: a scalar means equality, a two-element list [lo, hi] an inclusive range (NULL = open end), NULL means "is null". The stable C
 * API has no filter pushdown, so an ordinary WHERE clause is applied by DuckDB to the rows it receives (correct, but without the file's indexes): put the selective
 * conditions in `lookup :=`. Column types: integers, floats (f2 widened to FLOAT), BOOLEAN, VARCHAR (text), TIMESTAMP / TIMESTAMP_NS (datetime), DOUBLE (scaled
 * floats), DECIMAL(18, s) (decimal64). Nulls come from the validity columns. Hidden columns and virtual (transform) columns are not shown.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duckdb_extension.h"
#include "../native/vcol9_read.h"

DUCKDB_EXTENSION_EXTERN

#define TASK 65536u                    /* rows per scan task: a multiple of every block's row count, so a block is decoded once */
#define VEC 2048u

typedef struct {
    uint32_t col;                      /* column index in the file */
    int kind, dtype, isz, scale, unit; /* V9_*, dtype code, item size, decimal places (-1 = none / scaled digits), datetime unit */
    uint32_t valid;                    /* validity column or V9_NO_COL */
    duckdb_type otype;
    int textmode;                      /* 1 when the column is text */
} Col;

typedef struct {
    char path[1024];
    V9File *f;                         /* used at bind and init only (one thread at a time) */
    uint32_t nout;
    Col *c;
    uint64_t nrows;                    /* rows of the file */
    int filtered;
    uint64_t *rows;                    /* matching physical rows (when filtered) */
    uint64_t nsel;
} Bind;

typedef struct { _Atomic uint64_t next; uint64_t total; uint32_t nproj; idx_t *proj; } Global;

typedef struct {
    V9File *f;
    uint64_t *rowbuf;
    uint8_t **vals;                    /* [projected column]: task values */
    uint8_t *valid;                    /* task validity bytes of one column */
    uint64_t pos, end, a;
    const uint64_t *rows;              /* physical rows of the current task */
    int loaded;
} Local;

/* ------------------------------------------------------------------------------------------------ helpers */
static void bind_free(void *p) {
    Bind *b = p;
    if (!b) return;
    if (b->f) v9_close(b->f);
    free(b->c);
    v9_free(b->rows);
    free(b);
}
static void global_free(void *p) { Global *g = p; if (g) { free(g->proj); free(g); } }
static float half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023, o;
    if (e == 0) {
        if (m == 0) o = s;
        else { int sh = 0; while (!(m & 1024)) { m <<= 1; sh++; } m &= 1023; o = s | ((uint32_t)(113 - sh) << 23) | (m << 13); }
    } else if (e == 31) o = s | 0x7F800000u | (m << 13);
    else o = s | ((e + 112) << 23) | (m << 13);
    float f;
    memcpy(&f, &o, 4);
    return f;
}

static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* ticks of a datetime column (unit 0 Y, 1 M, 2 W, 3 D, 4 h, 5 m, 6 s, 7 ms, 8 us, 9 ns) -> microseconds since 1970; 0 on overflow */
static int ticks_to_micros(int64_t v, int unit, int64_t *out) {
    static const int64_t mul[] = {0, 0, 7 * 86400000000LL, 86400000000LL, 3600000000LL, 60000000LL, 1000000LL, 1000LL, 1LL, 1LL};
    if (unit == 0) { v = days_from_civil(1970 + v, 1, 1); return !__builtin_mul_overflow(v, 86400000000LL, out); }
    if (unit == 1) {
        int64_t y = v >= 0 ? v / 12 : -((-v + 11) / 12), m = v - y * 12;
        return !__builtin_mul_overflow(days_from_civil(1970 + y, (int)m + 1, 1), 86400000000LL, out);
    }
    return !__builtin_mul_overflow(v, mul[unit], out);
}

static int valid_utf8(const uint8_t *s, uint64_t n) {
    uint64_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
        if (!len || c > 0xF4 || i + len > n) return 0;
        for (int k = 1; k < len; k++) if ((s[i + k] & 0xC0) != 0x80) return 0;
        if (len == 3 && ((c == 0xE0 && s[i + 1] < 0xA0) || (c == 0xED && s[i + 1] >= 0xA0))) return 0;
        if (len == 4 && ((c == 0xF0 && s[i + 1] < 0x90) || (c == 0xF4 && s[i + 1] >= 0x90) || c > 0xF4)) return 0;
        i += (uint64_t)len;
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------ the lookup := conditions */
typedef struct { V9Pred *p; uint32_t n, cap; int nomatch; char err[256]; } Preds;

static void pred_add(Preds *P, V9Pred x) {
    if (P->n == P->cap) { P->cap = P->cap ? P->cap * 2 : 8; P->p = realloc(P->p, P->cap * sizeof *P->p); }
    P->p[P->n++] = x;
}

static duckdb_type vtype(duckdb_value v) {
    return duckdb_get_type_id(duckdb_get_value_type(v));            /* the type belongs to the value: not destroyed here */
}

/* a value as the column's physical integer (equality or a bound): 1 ok, 0 no stored value can equal it (*out unset), -1 error (P->err) */
typedef struct { int ok; int64_t i; double d; int is_float; } Phys;

static int to_phys(V9File *f, const Col *c, duckdb_value v, Phys *o, Preds *P, int bound_upper, int is_bound) {
    duckdb_type t = vtype(v);
    memset(o, 0, sizeof *o);
    if (c->kind == V9_TEXT) {
        if (t != DUCKDB_TYPE_VARCHAR) { snprintf(P->err, sizeof P->err, "a text column needs a string value"); return -1; }
        char *s = duckdb_get_varchar(v);
        uint64_t idx = 0;
        int64_t found = 0;
        int rc;
        char err[200] = {0};
        if (!is_bound) rc = v9_text_find(f, c->col, (const uint8_t *)s, strlen(s), &found, err, sizeof err), idx = (uint64_t)found;
        else rc = v9_text_bound(f, c->col, (const uint8_t *)s, strlen(s), bound_upper, &idx, err, sizeof err);
        duckdb_free(s);
        if (rc < 0) { snprintf(P->err, sizeof P->err, "%s", err); return -1; }
        if (!is_bound && rc == 0) return 0;
        o->i = (int64_t)idx;
        o->ok = 1;
        return 1;
    }
    int isnum = t == DUCKDB_TYPE_BOOLEAN || (t >= DUCKDB_TYPE_TINYINT && t <= DUCKDB_TYPE_DOUBLE && t != DUCKDB_TYPE_TIMESTAMP) || t == DUCKDB_TYPE_DECIMAL || t == DUCKDB_TYPE_HUGEINT;
    if (c->kind == V9_BOOL) {
        if (t != DUCKDB_TYPE_BOOLEAN && !(isnum && t < DUCKDB_TYPE_FLOAT)) { snprintf(P->err, sizeof P->err, "a bool column needs true or false"); return -1; }
        o->i = duckdb_get_bool(v) ? 1 : 0;
        o->ok = 1;
        return 1;
    }
    if (c->kind == V9_DATETIME) {
        int64_t ticks_us;
        if (t == DUCKDB_TYPE_TIMESTAMP) ticks_us = duckdb_get_timestamp(v).micros;
        else if (t == DUCKDB_TYPE_TIMESTAMP_NS) { int64_t ns = duckdb_get_timestamp_ns(v).nanos; if (c->unit == 9) { o->i = ns; o->ok = 1; return 1; } ticks_us = ns / 1000; if (ns % 1000) return is_bound ? (o->i = ns / 1000 + (ns > 0 ? 1 : 0), o->ok = 1, 1) : 0; }
        else { snprintf(P->err, sizeof P->err, "a datetime column needs a timestamp value"); return -1; }
        static const int64_t div[] = {0, 0, 7 * 86400000000LL, 86400000000LL, 3600000000LL, 60000000LL, 1000000LL, 1000LL, 1LL, 1LL};
        if (c->unit <= 1) { snprintf(P->err, sizeof P->err, "conditions on a year or month datetime column are not supported here"); return -1; }
        if (c->unit == 9) { if (__builtin_mul_overflow(ticks_us, 1000LL, &o->i)) return 0; o->ok = 1; return 1; }
        int64_t q = ticks_us / div[c->unit], r = ticks_us % div[c->unit];
        if (r && !is_bound) return 0;
        if (r && bound_upper == 0 && ticks_us > 0) q++;                      /* a lower bound rounds up, an upper bound down (floor for negatives below) */
        if (r && ticks_us < 0 && bound_upper == 0) q = ticks_us / div[c->unit];
        if (r && ticks_us < 0 && bound_upper == 1) q = ticks_us / div[c->unit] - 1;
        o->i = q; o->ok = 1;
        return 1;
    }
    if (!isnum) { snprintf(P->err, sizeof P->err, "a numeric column needs a numeric value"); return -1; }
    if (c->kind == V9_SCALED) {
        double p = 1.0, x = duckdb_get_double(v);
        for (int k = c->scale >= 0 ? c->scale : c->unit; k > 0; k--) p *= 10.0;
        double m = round(x * p);
        if (!isfinite(m) || fabs(m) > 9.0e18) return 0;
        if (!is_bound && fabs(m / p - x) > 1e-9 * (fabs(x) + 1)) return 0;
        if (is_bound) m = bound_upper ? floor(x * p + 1e-9) : ceil(x * p - 1e-9);
        o->i = (int64_t)m; o->ok = 1;
        return 1;
    }
    if (c->dtype == 12) {                                                /* decimal64: the value as an integer of the column's scale */
        double p = 1.0, x = duckdb_get_double(v);
        for (int k = c->scale; k > 0; k--) p *= 10.0;
        double m = round(x * p);
        if (!isfinite(m) || fabs(m) > 9.0e18) return 0;
        if (!is_bound && fabs(m / p - x) > 1e-9 * (fabs(x) + 1)) return 0;
        if (is_bound) m = bound_upper ? floor(x * p + 1e-9) : ceil(x * p - 1e-9);
        o->i = (int64_t)m; o->ok = 1;
        return 1;
    }
    if (c->dtype == 9 || c->dtype == 10) { o->is_float = 1; o->d = duckdb_get_double(v); o->ok = 1; return 1; }
    if (c->dtype == 11) { snprintf(P->err, sizeof P->err, "conditions on 16-bit float columns are not supported here"); return -1; }
    /* integer column: the value must be integral and inside the type's range */
    double x = (t >= DUCKDB_TYPE_FLOAT && t <= DUCKDB_TYPE_DOUBLE) || t == DUCKDB_TYPE_DECIMAL ? duckdb_get_double(v) : 0;
    int64_t iv;
    uint64_t uv = 0;
    int big = 0;
    if ((t >= DUCKDB_TYPE_FLOAT && t <= DUCKDB_TYPE_DOUBLE) || t == DUCKDB_TYPE_DECIMAL) {
        double fl = bound_upper ? floor(x) : ceil(x);
        if (!is_bound && fl != x) return 0;
        if (!isfinite(fl) || fabs(fl) > 9.2e18) return 0;
        iv = (int64_t)fl;
    } else if (t == DUCKDB_TYPE_UBIGINT) { uv = duckdb_get_uint64(v); if (uv > (uint64_t)INT64_MAX) big = 1; iv = (int64_t)uv; }
    else iv = duckdb_get_int64(v);
    static const int64_t lo[] = {0, INT8_MIN, INT16_MIN, INT32_MIN, INT64_MIN, 0, 0, 0, 0};
    static const int64_t hi[] = {0, INT8_MAX, INT16_MAX, INT32_MAX, INT64_MAX, UINT8_MAX, UINT16_MAX, UINT32_MAX, INT64_MAX};
    if (c->dtype < 1 || c->dtype > 8) { snprintf(P->err, sizeof P->err, "unsupported column type"); return -1; }
    if (big) return 0;                                                    /* above every stored value (u8 holds values below 2^63) */
    if (iv < lo[c->dtype]) { if (is_bound && !bound_upper) iv = lo[c->dtype]; else return 0; }
    if (iv > hi[c->dtype]) { if (is_bound && bound_upper) iv = hi[c->dtype]; else return 0; }
    o->i = iv; o->ok = 1;
    return 1;
}

static void add_valid(const Col *c, Preds *P) { if (c->valid != V9_NO_COL) pred_add(P, (V9Pred){c->valid, 0, 1, 0.0, 0, 0, 0.0}); }

static int one_condition(V9File *f, const Col *c, duckdb_value v, Preds *P) {
    duckdb_type t = vtype(v);
    if (t == DUCKDB_TYPE_SQLNULL || duckdb_is_null_value(v)) {            /* is null */
        if (c->valid == V9_NO_COL) { P->nomatch = 1; return 0; }
        pred_add(P, (V9Pred){c->valid, 0, 0, 0.0, 0, 0, 0.0});
        return 0;
    }
    if (t == DUCKDB_TYPE_LIST || t == DUCKDB_TYPE_ARRAY) {                /* [lo, hi] */
        if (duckdb_get_list_size(v) != 2) { snprintf(P->err, sizeof P->err, "a range is a list [lo, hi]"); return -1; }
        duckdb_value lo = duckdb_get_list_child(v, 0), hi = duckdb_get_list_child(v, 1);
        V9Pred r = {c->col, 0, 0, 0.0, V9P_RANGE, 0, 0.0};
        int rc = 0;
        Phys a, b;
        if (!duckdb_is_null_value(lo)) {
            int q = to_phys(f, c, lo, &a, P, 0, 1);
            if (q < 0) rc = -1;
            else if (!q || !a.ok) P->nomatch = 1;
            else { r.op |= V9P_LO; r.is_float |= a.is_float; r.i = a.i; r.d = a.is_float ? a.d : (double)a.i; }
        }
        if (!rc && !duckdb_is_null_value(hi)) {
            int q = to_phys(f, c, hi, &b, P, 1, 1);
            if (q < 0) rc = -1;
            else if (!q || !b.ok) P->nomatch = 1;
            else {
                r.op |= V9P_HI;
                r.is_float |= b.is_float;
                if (c->kind == V9_TEXT) r.i2 = b.i - 1;                  /* v9_text_bound(upper) = first id > hi: the range ends before it */
                else r.i2 = b.i;
                r.d2 = b.is_float ? b.d : (double)b.i;
            }
        }
        duckdb_destroy_value(&lo); duckdb_destroy_value(&hi);
        if (rc) return -1;
        if (!(r.op & (V9P_LO | V9P_HI))) { add_valid(c, P); return 0; }       /* [NULL, NULL]: every non-null value */
        if (c->kind == V9_TEXT && (r.op & V9P_HI) && r.i2 < 0) P->nomatch = 1;
        if (c->kind == V9_TEXT && (r.op & V9P_LO) && (r.op & V9P_HI) && r.i > r.i2) P->nomatch = 1;
        if (r.is_float || c->dtype == 9 || c->dtype == 10) r.is_float = 1;
        if (r.is_float) { if (!(r.op & V9P_LO)) r.d = 0; if (!(r.op & V9P_HI)) r.d2 = 0; }
        pred_add(P, r);
        add_valid(c, P);
        return 0;
    }
    Phys x;
    int q = to_phys(f, c, v, &x, P, 0, 0);
    if (q < 0) return -1;
    if (!q || !x.ok) { P->nomatch = 1; return 0; }
    pred_add(P, (V9Pred){c->col, x.is_float, x.i, x.d, 0, 0, 0.0});
    add_valid(c, P);
    return 0;
}

/* ------------------------------------------------------------------------------------------------ bind */
static duckdb_type out_type(const Col *c) {
    if (c->kind == V9_TEXT) return DUCKDB_TYPE_VARCHAR;
    if (c->kind == V9_BOOL) return DUCKDB_TYPE_BOOLEAN;
    if (c->kind == V9_SCALED) return DUCKDB_TYPE_DOUBLE;
    if (c->kind == V9_DATETIME) return c->unit == 9 ? DUCKDB_TYPE_TIMESTAMP_NS : DUCKDB_TYPE_TIMESTAMP;
    switch (c->dtype) {
    case 1: return DUCKDB_TYPE_TINYINT; case 2: return DUCKDB_TYPE_SMALLINT; case 3: return DUCKDB_TYPE_INTEGER; case 4: return DUCKDB_TYPE_BIGINT;
    case 5: return DUCKDB_TYPE_UTINYINT; case 6: return DUCKDB_TYPE_USMALLINT; case 7: return DUCKDB_TYPE_UINTEGER; case 8: return DUCKDB_TYPE_UBIGINT;
    case 9: case 11: return DUCKDB_TYPE_FLOAT; case 10: return DUCKDB_TYPE_DOUBLE; case 12: return DUCKDB_TYPE_DECIMAL;
    }
    return DUCKDB_TYPE_INVALID;
}

static void bind_fn(duckdb_bind_info info) {
    char err[400] = {0};
    duckdb_value pv = duckdb_bind_get_parameter(info, 0);
    char *path = duckdb_get_varchar(pv);
    duckdb_destroy_value(&pv);
    Bind *b = calloc(1, sizeof *b);
    if (!b || strlen(path) >= sizeof b->path) { duckdb_free(path); free(b); duckdb_bind_set_error(info, "read_vcol: bad path"); return; }
    snprintf(b->path, sizeof b->path, "%s", path);
    duckdb_free(path);
    b->f = v9_open_path(b->path, 0, err, sizeof err);
    if (!b->f) { char m[512]; snprintf(m, sizeof m, "read_vcol: %s", err); bind_free(b); duckdb_bind_set_error(info, m); return; }
    v9_set_thread_limit(1);
    b->nrows = v9_nrows(b->f);
    uint32_t nc = v9_ncols(b->f);
    b->c = calloc(nc ? nc : 1, sizeof *b->c);
    for (uint32_t i = 0; i < nc; i++) {
        uint32_t l;
        const char *n = v9_col_name(b->f, i, &l);
        int kind = v9_col_kind(b->f, i);
        if (l == 0 || n[0] == 0 || kind == V9_PERM) continue;                          /* hidden: validity, permutation, merged keys */
        Col *c = &b->c[b->nout++];
        c->col = i; c->kind = kind; c->dtype = v9_col_dtype(b->f, i); c->isz = v9_col_itemsize(b->f, i);
        c->scale = v9_col_scale(b->f, i);
        if (c->scale >= 0 && kind == V9_PLAIN) c->dtype = 12;                     /* decimal64 is i8 in the master table; the scale says what it is */
        c->unit = (kind == V9_DATETIME || kind == V9_SCALED) ? (int)v9_col_param(b->f, i) : 0;
        c->valid = v9_col_valid(b->f, i);
        c->otype = out_type(c);
        if (c->otype == DUCKDB_TYPE_INVALID) { bind_free(b); duckdb_bind_set_error(info, "read_vcol: unsupported column type"); return; }
        duckdb_logical_type lt = c->otype == DUCKDB_TYPE_DECIMAL ? duckdb_create_decimal_type(18, (uint8_t)c->scale) : duckdb_create_logical_type(c->otype);
        char name[600];
        snprintf(name, sizeof name, "%.*s", (int)l, n);
        duckdb_bind_add_result_column(info, name, lt);
        duckdb_destroy_logical_type(&lt);
    }
    /* lookup := {...} */
    duckdb_value w = duckdb_bind_get_named_parameter(info, "lookup");
    if (w && !duckdb_is_null_value(w)) {
        Preds P = {0};
        duckdb_logical_type wt = duckdb_get_value_type(w);
        if (duckdb_get_type_id(wt) != DUCKDB_TYPE_STRUCT) { snprintf(P.err, sizeof P.err, "lookup must be a struct such as {'city': 'lima'}"); }
        else {
            idx_t n = duckdb_struct_type_child_count(wt);
            for (idx_t k = 0; k < n && !P.err[0] && !P.nomatch; k++) {
                char *nm = duckdb_struct_type_child_name(wt, k);
                int64_t ci = v9_find_col(b->f, nm, (uint32_t)strlen(nm));
                const Col *c = NULL;
                for (uint32_t j = 0; j < b->nout; j++) if ((int64_t)b->c[j].col == ci) c = &b->c[j];
                if (!c) snprintf(P.err, sizeof P.err, "lookup: no such column: %s", nm);
                else {
                    duckdb_value child = duckdb_get_struct_child(w, k);
                    one_condition(b->f, c, child, &P);
                    duckdb_destroy_value(&child);
                }
                duckdb_free(nm);
            }
        }
        duckdb_destroy_value(&w);                                          /* wt belongs to w */
        if (P.err[0]) { char m[400]; snprintf(m, sizeof m, "read_vcol: %s", P.err); free(P.p); bind_free(b); duckdb_bind_set_error(info, m); return; }
        b->filtered = 1;
        if (!P.nomatch && P.n) {
            char e2[400] = {0};
            if (v9_fetch(b->f, P.p, P.n, &b->rows, &b->nsel, e2, sizeof e2) != 0) { char m[512]; snprintf(m, sizeof m, "read_vcol: %s", e2); free(P.p); bind_free(b); duckdb_bind_set_error(info, m); return; }
        } else if (!P.nomatch) {                                                     /* an empty struct: every row */
            b->filtered = 0;
        }
        free(P.p);
    } else if (w) duckdb_destroy_value(&w);
    duckdb_bind_set_cardinality(info, b->filtered ? b->nsel : b->nrows, 1);
    duckdb_bind_set_bind_data(info, b, bind_free);
}

/* ------------------------------------------------------------------------------------------------ scan */
static void init_fn(duckdb_init_info info) {
    Bind *b = duckdb_init_get_bind_data(info);
    Global *g = calloc(1, sizeof *g);
    if (!g) { duckdb_init_set_error(info, "read_vcol: out of memory"); return; }
    idx_t np = duckdb_init_get_column_count(info);
    g->nproj = (uint32_t)np;
    g->proj = malloc((np ? np : 1) * sizeof *g->proj);
    if (!g->proj) { free(g); duckdb_init_set_error(info, "read_vcol: out of memory"); return; }
    for (idx_t i = 0; i < np; i++) g->proj[i] = duckdb_init_get_column_index(info, i);
    g->total = b->filtered ? b->nsel : b->nrows;
    atomic_init(&g->next, 0);
    for (idx_t i = 0; i < np; i++) {                                                   /* the strings of every projected text column are checked once */
        const Col *c = &b->c[g->proj[i]];
        if (c->kind != V9_TEXT) continue;
        const uint8_t *blob; uint64_t len; char err[300] = {0};
        if (v9_text_table(b->f, c->col, &blob, &len, err, sizeof err) != 0) { duckdb_init_set_error(info, err); free(g->proj); free(g); return; }
        uint32_t cnt = v9_col_count(b->f, c->col);
        const uint8_t *body = blob + 4 * ((uint64_t)cnt + 1);
        uint32_t last = ((const uint32_t *)blob)[cnt];
        if (!valid_utf8(body, last)) { duckdb_init_set_error(info, "read_vcol: a text column holds bytes that are not valid UTF-8"); free(g->proj); free(g); return; }
    }
    uint64_t tasks = (g->total + TASK - 1) / TASK;
    duckdb_init_set_max_threads(info, tasks ? (tasks < 16 ? tasks : 16) : 1);
    duckdb_init_set_init_data(info, g, global_free);
}

typedef struct { Local l; uint8_t **vals; uint32_t n; } LocalX;
static void local_destroy(void *p) {
    LocalX *x = p;
    if (!x) return;
    if (x->vals) for (uint32_t i = 0; i < x->n; i++) free(x->vals[i]);
    free(x->vals);
    if (x->l.f) v9_close(x->l.f);
    free(x->l.rowbuf); free(x->l.valid);
    free(x);
}

static void local_init_fn(duckdb_init_info info) {
    Bind *b = duckdb_init_get_bind_data(info);
    char err[300] = {0};
    LocalX *x = calloc(1, sizeof *x);
    if (!x) { duckdb_init_set_error(info, "read_vcol: out of memory"); return; }
    idx_t np = duckdb_init_get_column_count(info);
    x->n = (uint32_t)np;
    x->l.f = v9_open_path(b->path, 0, err, sizeof err);
    if (!x->l.f) { duckdb_init_set_error(info, err); local_destroy(x); return; }
    x->vals = calloc(np ? np : 1, sizeof *x->vals);
    int oom = x->vals == NULL;
    for (idx_t i = 0; i < np && !oom; i++) {
        const Col *c = &b->c[duckdb_init_get_column_index(info, i)];
        x->vals[i] = malloc((size_t)TASK * (size_t)(c->isz > 0 ? c->isz : 8));
        oom |= x->vals[i] == NULL;
    }
    x->l.rowbuf = b->filtered ? NULL : malloc((size_t)TASK * 8);
    x->l.valid = malloc(TASK);
    oom |= (!b->filtered && x->l.rowbuf == NULL) || x->l.valid == NULL;
    if (oom) { duckdb_init_set_error(info, "read_vcol: out of memory"); local_destroy(x); return; }
    duckdb_init_set_init_data(info, x, local_destroy);
}

static int load_task(Bind *b, Global *g, LocalX *x, char *err, size_t errlen) {
    Local *l = &x->l;
    uint64_t n = l->end - l->a;
    if (g->nproj == 0) return 0;                                  /* count(*): no column is read, only the number of rows matters */
    if (b->filtered) l->rows = b->rows + l->a;
    else { for (uint64_t i = 0; i < n; i++) l->rowbuf[i] = l->a + i; l->rows = l->rowbuf; }
    for (uint32_t i = 0; i < g->nproj; i++) {
        const Col *c = &b->c[g->proj[i]];
        if (v9_take(l->f, c->col, l->rows, n, x->vals[i], n * (uint64_t)c->isz, err, errlen) != 0) return -1;
    }
    return 0;
}

static void scan_fn(duckdb_function_info info, duckdb_data_chunk out) {
    Bind *b = duckdb_function_get_bind_data(info);
    Global *g = duckdb_function_get_init_data(info);
    LocalX *x = duckdb_function_get_local_init_data(info);
    Local *l = &x->l;
    char err[400] = {0};
    v9_set_thread_limit(1);
    if (!l->loaded || l->pos >= l->end) {
        uint64_t a = atomic_fetch_add(&g->next, TASK);
        if (a >= g->total) { duckdb_data_chunk_set_size(out, 0); return; }
        l->a = a; l->end = a + TASK < g->total ? a + TASK : g->total; l->pos = a;
        if (load_task(b, g, x, err, sizeof err) != 0) { duckdb_function_set_error(info, err); return; }
        l->loaded = 1;
    }
    uint64_t n = l->end - l->pos;
    if (n > VEC) n = VEC;
    uint64_t off = l->pos - l->a;
    for (uint32_t i = 0; i < g->nproj; i++) {
        const Col *c = &b->c[g->proj[i]];
        duckdb_vector vec = duckdb_data_chunk_get_vector(out, i);
        void *dst = duckdb_vector_get_data(vec);
        const uint8_t *src = x->vals[i] + off * (uint64_t)c->isz;
        const uint8_t *vmask = NULL;
        if (c->valid != V9_NO_COL) {
            if (v9_take(l->f, c->valid, l->rows + off, n, l->valid, n, err, sizeof err) != 0) { duckdb_function_set_error(info, err); return; }
            vmask = l->valid;
        }
        uint64_t *validity = NULL;
        if (vmask) { duckdb_vector_ensure_validity_writable(vec); validity = duckdb_vector_get_validity(vec); }
        if (c->kind == V9_TEXT) {
            const uint8_t *blob; uint64_t len;
            if (v9_text_table(l->f, c->col, &blob, &len, err, sizeof err) != 0) { duckdb_function_set_error(info, err); return; }
            uint32_t cnt = v9_col_count(l->f, c->col);
            const uint32_t *offs = (const uint32_t *)blob;
            const uint8_t *body = blob + 4 * ((uint64_t)cnt + 1);
            for (uint64_t r = 0; r < n; r++) {
                if (vmask && !vmask[r]) { duckdb_validity_set_row_invalid(validity, r); continue; }
                uint64_t id = c->isz == 1 ? src[r] : c->isz == 2 ? ((const uint16_t *)src)[r] : ((const uint32_t *)src)[r];
                if (id >= cnt) { duckdb_function_set_error(info, "read_vcol: a text id is out of range"); return; }
                duckdb_vector_assign_string_element_len(vec, r, (const char *)body + offs[id], offs[id + 1] - offs[id]);
            }
        } else if (c->kind == V9_DATETIME) {
            const int64_t *s = (const int64_t *)src;
            int64_t *d = dst;
            for (uint64_t r = 0; r < n; r++) {
                int64_t v;
                if ((vmask && !vmask[r]) || s[r] == INT64_MIN) { if (!validity) { duckdb_vector_ensure_validity_writable(vec); validity = duckdb_vector_get_validity(vec); } duckdb_validity_set_row_invalid(validity, r); d[r] = 0; continue; }
                if (c->unit == 9) d[r] = s[r];
                else if (ticks_to_micros(s[r], c->unit, &v)) d[r] = v;
                else { if (!validity) { duckdb_vector_ensure_validity_writable(vec); validity = duckdb_vector_get_validity(vec); } duckdb_validity_set_row_invalid(validity, r); d[r] = 0; }
            }
        } else if (c->kind == V9_SCALED) {
            double p = 1.0;
            for (int k = c->unit; k > 0; k--) p *= 10.0;
            const int64_t *s = (const int64_t *)src;
            double *d = dst;
            for (uint64_t r = 0; r < n; r++) { if (vmask && !vmask[r]) { duckdb_validity_set_row_invalid(validity, r); d[r] = 0; } else d[r] = (double)s[r] / p; }
        } else if (c->dtype == 11) {
            const uint16_t *s = (const uint16_t *)src;
            float *d = dst;
            for (uint64_t r = 0; r < n; r++) { if (vmask && !vmask[r]) { duckdb_validity_set_row_invalid(validity, r); d[r] = 0; } else d[r] = half_to_float(s[r]); }
        } else {
            memcpy(dst, src, n * (uint64_t)c->isz);                                    /* ints, floats, bool (0/1 bytes), decimal64 (int64) */
            if (vmask) for (uint64_t r = 0; r < n; r++) if (!vmask[r]) duckdb_validity_set_row_invalid(validity, r);
        }
    }
    l->pos += n;
    duckdb_data_chunk_set_size(out, n);
}

DUCKDB_EXTENSION_ENTRYPOINT(duckdb_connection connection, duckdb_extension_info info, struct duckdb_extension_access *access) {
    (void)info; (void)access;
    duckdb_table_function f = duckdb_create_table_function();
    duckdb_table_function_set_name(f, "read_vcol");
    duckdb_logical_type vc = duckdb_create_logical_type(DUCKDB_TYPE_VARCHAR);
    duckdb_table_function_add_parameter(f, vc);
    duckdb_destroy_logical_type(&vc);
    duckdb_logical_type any = duckdb_create_logical_type(DUCKDB_TYPE_ANY);
    duckdb_table_function_add_named_parameter(f, "lookup", any);
    duckdb_destroy_logical_type(&any);
    duckdb_table_function_set_bind(f, bind_fn);
    duckdb_table_function_set_init(f, init_fn);
    duckdb_table_function_set_local_init(f, local_init_fn);
    duckdb_table_function_set_function(f, scan_fn);
    duckdb_table_function_supports_projection_pushdown(f, true);
    duckdb_state st = duckdb_register_table_function(connection, f);
    duckdb_destroy_table_function(&f);
    return st == DuckDBSuccess;
}
