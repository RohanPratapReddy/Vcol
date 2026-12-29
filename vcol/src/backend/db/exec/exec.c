/* exec.c: part of db.c, which includes it. See exec.h */
#ifndef VCOL_DB_H
typedef int vdb_exec_part_of_vcol_c;
#else
#include "exec.h"
#include "regex.c"

/* ================================================================ 1. memory */

void *xm_get(XMem *m, uint64_t n) {
    if (n > UINT64_MAX / 4) return NULL;
    n = (n + 15) & ~(uint64_t)15;
    if (!m->b || m->b->cap - m->b->at < n) {
        uint64_t cap = n > 65536 ? n : 65536, head = (sizeof(XBlk) + 15) & ~(uint64_t)15;
        if (m->max && (cap > m->max || m->used > m->max - cap)) return NULL;
        XBlk *b = (XBlk *)w5_alloc((size_t)(head + cap));
        b->next = m->b; b->cap = cap; b->at = 0; m->b = b; m->used += cap;
    }
    uint8_t *p = (uint8_t *)m->b + ((sizeof(XBlk) + 15) & ~(size_t)15) + m->b->at;
    m->b->at += n;
    return p;
}
void xm_clear(XMem *m) {
    if (!m->b) return;
    while (m->b->next) { XBlk *x = m->b->next; m->b->next = x->next; m->used -= x->cap; free(x); }
    m->b->at = 0;
}
void xm_free(XMem *m) { while (m->b) { XBlk *x = m->b; m->b = x->next; free(x); } m->used = 0; }


/* ================================================================ 2. values */

static int x_no(XCtx *c, int code, const char *fmt, ...) {
    va_list a;
    c->code = code;
    va_start(a, fmt); if (c->err && c->errlen) vsnprintf(c->err, c->errlen, fmt, a); va_end(a);
    return -1;
}
static int x_big(XCtx *c) { return x_no(c, VU_E_LIMIT, "the command needs more memory than it may use"); }
static inline XVal xv_null(void) { XVal v; memset(&v, 0, sizeof v); return v; }
static inline XVal xv_bool(int b) { XVal v = xv_null(); v.t = XV_BOOL; v.v.i = b != 0; return v; }
static inline XVal xv_int(int64_t i) { XVal v = xv_null(); v.t = XV_INT; v.v.i = i; return v; }
static inline XVal xv_float(double f) { XVal v = xv_null(); v.t = XV_FLOAT; v.v.f = f; return v; }
static inline XVal xv_dec(__int128 d, int places) { XVal v = xv_null(); v.t = XV_DEC; v.sc = (uint8_t)places; v.v.d = d; return v; }
static inline XVal xv_bytes(int t, const void *p, uint64_t n) { XVal v = xv_null(); v.t = (uint8_t)t; v.v.p = (const uint8_t *)p; v.n = n; return v; }
static inline int xv_long(const XVal *a) { return a->t >= XV_TEXT && a->t <= XV_JSON; }
static int xv_copy(XCtx *c, int t, const void *p, uint64_t n, XVal *out) {
    uint8_t *q = (uint8_t *)xm_get(c->mem, n + 1);
    if (!q) return x_big(c);
    if (n) memcpy(q, p, (size_t)n);
    q[n] = 0;
    *out = xv_bytes(t, q, n);
    return 0;
}
static int xv_buf(XCtx *c, int t, WJBuf *b, XVal *out) { int r = xv_copy(c, t, b->p, b->n, out); free(b->p); memset(b, 0, sizeof *b); return r; }

static int xd_exact(const XVal *a, __int128 *d, int *sc) { *sc = 0; *d = 0; if (a->t == XV_INT || a->t == XV_BOOL) *d = a->v.i; else if (a->t == XV_DEC) { *d = a->v.d; *sc = a->sc; } else return -1; return 0; }
static int xd_up(__int128 *d, int by) { for (; by > 0; by--) if (__builtin_mul_overflow(*d, (__int128)10, d)) return -1; return 0; }
static __int128 xd_round(__int128 d, int by) {                       /* takes places off, half away from zero */
    if (by > 38) return 0;
    __int128 p = 1; for (int k = 0; k < by; k++) p *= 10;
    __int128 q = d / p, r = d % p;
    if (by && (r < 0 ? -r : r) >= p - (r < 0 ? -r : r)) q += d < 0 ? -1 : 1;
    return q;
}
static double xd_float(__int128 d, int sc) { return (double)d / pow(10, sc); }
static void xd_text(__int128 d, int sc, WJBuf *o) {
    char b[64]; int k = (int)sizeof b, n = 0;
    unsigned __int128 u = d < 0 ? -(unsigned __int128)d : (unsigned __int128)d;
    while ((u || n <= sc) && k > 2) { b[--k] = (char)('0' + (int)(u % 10)); u /= 10; if (++n == sc) b[--k] = '.'; }
    if (d < 0) b[--k] = '-';
    wjb_put(o, b + k, (uint64_t)((int)sizeof b - k));
}
/* text -> number. all: every byte belongs to it; else the longest beginning. -> 1: something was a number */
static int xv_number(const uint8_t *p, uint64_t n, int all, XVal *out) {
    uint64_t i = 0, e;
    while (i < n && isspace(p[i])) i++;
    e = n; while (all && e > i && isspace(p[e - 1])) e--;
    uint64_t from = i, k = i; int dig = 0, dot = 0, sci = 0;
    if (k < e && (p[k] == '-' || p[k] == '+')) k++;
    for (; k < e; k++) { if (isdigit(p[k])) dig++; else if (p[k] == '.' && !dot) dot = 1; else break; }
    if (dig && k < e && (p[k] | 32) == 'e') { uint64_t z = k + 1; if (z < e && (p[z] == '-' || p[z] == '+')) z++; if (z < e && isdigit(p[z])) { sci = 1; for (k = z; k < e && isdigit(p[k]); k++) {} } }
    if (!dig || (all && k != e)) {
        if (all && e - from < 10) { char w[12]; memcpy(w, p + from, (size_t)(e - from)); w[e - from] = 0; if (!strcasecmp(w, "nan")) { *out = xv_float(NAN); return 1; } if (!strcasecmp(w, "infinity") || !strcasecmp(w, "inf")) { *out = xv_float(INFINITY); return 1; } if (!strcasecmp(w, "-infinity") || !strcasecmp(w, "-inf")) { *out = xv_float(-INFINITY); return 1; } }
        return 0;
    }
    __int128 d; int sc;
    if (!sci && dig <= 36 && !vc_dec(p + from, k - from, &d, &sc)) { *out = !sc && d >= INT64_MIN && d <= INT64_MAX ? xv_int((int64_t)d) : xv_dec(d, sc); return 1; }
    char *z = vu_dup(p + from, (size_t)(k - from));
    *out = xv_float(strtod(z, NULL));
    free(z);
    return 1;
}
static void xt_text(const XVal *a, WJBuf *b);
static int xt_cast(XCtx *c, const XVal *a, int unit, XVal *o);
static int xt_cmp(const XVal *a, const XVal *b);
static int xt_math(XCtx *c, int op, const XVal *a, const XVal *b, XVal *o);
static int xv_num(XCtx *c, const XVal *a, XVal *out) {               /* what arithmetic works with: INT, FLOAT or DEC */
    switch (a->t) {
    case XV_INT: case XV_FLOAT: case XV_DEC: *out = *a; return 0;
    case XV_BOOL: break;
    case XV_TEXT:
        if (xv_number(a->v.p, a->n, 1, out)) return 0;
        return x_no(c, VU_E_DATA, "'%.*s' is not a number", (int)(a->n < 60 ? a->n : 60), (const char *)a->v.p);
    case XV_JSON: if (xv_number(a->v.p, a->n, 1, out)) return 0; break;      /* a number out of a document */
    default: break;
    }
    return x_no(c, VU_E_DATA, "a number was expected");
}
static double xv_f(const XVal *a) { return a->t == XV_FLOAT ? a->v.f : a->t == XV_DEC ? xd_float(a->v.d, a->sc) : (double)a->v.i; }

int x_text(XCtx *c, const XVal *a, XVal *out) {
    WJBuf b = {0};
    switch (a->t) {
    case XV_NULL: *out = *a; return 0;
    case XV_TEXT: case XV_JSON: *out = *a; out->t = XV_TEXT; return 0;
    case XV_BYTES:
        vu_s(&b, "\\x"); for (uint64_t k = 0; k < a->n; k++) vu_f(&b, "%02x", a->v.p[k]);
        break;
    case XV_BOOL: vu_s(&b, a->v.i ? "t" : "f"); break;
    case XV_INT: vu_f(&b, "%lld", (long long)a->v.i); break;
    case XV_DEC: xd_text(a->v.d, a->sc, &b); break;
    case XV_FLOAT:
        if (isnan(a->v.f)) vu_s(&b, "NaN");
        else if (isinf(a->v.f)) vu_s(&b, a->v.f < 0 ? "-Infinity" : "Infinity");
        else {                                                       /* the shortest text that reads back as the same number */
            char t[40]; int p = 15;
            do snprintf(t, sizeof t, "%.*g", p, a->v.f); while (strtod(t, NULL) != a->v.f && ++p < 18);
            vu_s(&b, t);
        }
        break;
    case XV_DATE:
        w5_iso(a->v.i, a->sc, &b);
        for (uint64_t k = 0; k < b.n; k++) if (b.p[k] == 'T') b.p[k] = ' ';
        if (a->sc > 6 && a->v.i != INT64_MIN) { while (b.p[b.n - 1] == '0') b.n--; if (b.p[b.n - 1] == '.') b.n--; }      /* 10:11:12.500, but not .500000 */
        break;
    case XV_SPAN: xt_text(a, &b); break;
    default: return x_no(c, VU_E_OTHER, "a value of an unknown kind");
    }
    return xv_buf(c, XV_TEXT, &b, out);
}

static int xc_low(int ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; }
static int xc_bytes(const XVal *a, const XVal *b) {
    uint64_t m = a->n < b->n ? a->n : b->n;
    int r = m ? memcmp(a->v.p, b->v.p, (size_t)m) : 0;
    if (r) return r < 0 ? -1 : 1;
    return a->n < b->n ? -1 : a->n > b->n;
}
static int xc_num(const XVal *a, const XVal *b) {
    __int128 x, y; int s, t;
    if (!xd_exact(a, &x, &s) && !xd_exact(b, &y, &t)) {
        int more = s < t ? t - s : s - t, bad = s < t ? xd_up(&x, more) : xd_up(&y, more);
        if (!bad) return x < y ? -1 : x > y;
        /* the one that grew too large is the larger one in size */
        if (s < t) return a->t == XV_DEC && a->v.d < 0 ? -1 : a->t != XV_DEC && a->v.i < 0 ? -1 : 1;
        return b->t == XV_DEC && b->v.d < 0 ? 1 : b->t != XV_DEC && b->v.i < 0 ? 1 : -1;
    }
    if (a->t == XV_FLOAT && b->t == XV_INT && fabs(a->v.f) < 9.2e18) {       /* above 2^53 a double cannot stand for the whole number */
        int64_t w = (int64_t)a->v.f; if (w != b->v.i) return w < b->v.i ? -1 : 1;
        double r = a->v.f - (double)w; return r < 0 ? -1 : r > 0;
    }
    if (b->t == XV_FLOAT && a->t == XV_INT && fabs(b->v.f) < 9.2e18) return -xc_num(b, a);
    double f = xv_f(a), g = xv_f(b);
    if (isnan(f) || isnan(g)) return isnan(f) ? !isnan(g) : -1;      /* NaN is equal to itself and above all others, as in the numbers of a sorted column */
    return f < g ? -1 : f > g;
}
static int xc_date(const XVal *a, const XVal *b) {
    if (a->sc == b->sc) return a->v.i < b->v.i ? -1 : a->v.i > b->v.i;
    WJBuf x = {0}, y = {0};                                          /* ISO texts of different length: the shorter one means its first moment */
    w5_iso(a->v.i, a->sc, &x); w5_iso(b->v.i, b->sc, &y);
    static const char rest[] = "0000-01-01T00:00:00.000000000";
    int r = 0; uint64_t n = x.n > y.n ? x.n : y.n;
    for (uint64_t k = 0; k < n && !r; k++) { int p = k < x.n ? x.p[k] : k < sizeof rest - 1 ? rest[k] : '0', q = k < y.n ? y.p[k] : k < sizeof rest - 1 ? rest[k] : '0'; r = p < q ? -1 : p > q; }
    free(x.p); free(y.p);
    return r;
}
static inline int xv_isnum(const XVal *a) { return a->t == XV_INT || a->t == XV_FLOAT || a->t == XV_DEC || a->t == XV_BOOL; }
int x_cmp(XCtx *c, const XVal *a, const XVal *b, int *r) {
    XVal t;
    if (xv_isnum(a) && xv_isnum(b)) { *r = xc_num(a, b); return 0; }
    if (xv_long(a) && xv_long(b)) { *r = xc_bytes(a, b); return 0; }
    if (a->t == XV_DATE && b->t == XV_DATE) { *r = xc_date(a, b); return 0; }
    if (a->t == XV_SPAN && (b->t == XV_SPAN || b->t == XV_TEXT)) { if (xt_cast(c, b, 99, &t)) return -1; *r = xt_cmp(a, &t); return 0; }
    if (b->t == XV_TEXT && (a->t == XV_DATE || xv_isnum(a))) {
        if (a->t == XV_DATE) { if (x_cast(c, b, XV_DATE, a->sc < 6 ? 6 : a->sc, &t)) return -1; }
        else if (a->t == XV_BOOL) { if (x_cast(c, b, XV_BOOL, 0, &t)) return -1; }
        else if (xv_num(c, b, &t)) return -1;
        return x_cmp(c, a, &t, r);
    }
    if (a->t == XV_TEXT) { if (x_cmp(c, b, a, r)) return -1; *r = -*r; return 0; }
    return x_no(c, VU_E_DATA, "values of these types cannot be compared");
}
int x_order(const XVal *a, const XVal *b) {
    static const uint8_t rank[] = {0, 1, 1, 1, 1, 2, 3, 4, 5, 6};
    if (a->t == XV_NULL || b->t == XV_NULL) return a->t == b->t ? 0 : a->t == XV_NULL ? 1 : -1;
    if (rank[a->t] != rank[b->t]) return rank[a->t] < rank[b->t] ? -1 : 1;
    return rank[a->t] == 1 ? xc_num(a, b) : rank[a->t] == 2 ? xc_date(a, b) : rank[a->t] == 6 ? xt_cmp(a, b) : xc_bytes(a, b);
}

/* ---- a set of values. x_cmp decides what is equal, the hash only where to look */
static int x_class(const XVal *a) { return a->t == XV_NULL ? 0 : xv_isnum(a) ? 1 : a->t == XV_DATE ? 16 + a->sc : a->t == XV_SPAN ? 64 : a->t; }
static uint64_t x_hash(uint64_t seed, const XVal *a) {      /* the same for values that are equal */
    if (xv_isnum(a)) {
        double f;
        if (a->t == XV_FLOAT) f = a->v.f;
        else if (a->t == XV_DEC) { __int128 d; int sc; xd_exact(a, &d, &sc); while (sc && d % 10 == 0) { d /= 10; sc--; } const XVal t = xv_dec(d, sc); f = xv_f(&t); }
        else f = (double)a->v.i;
        f = isnan(f) ? (double)NAN : f + 0.0;                         /* -0 is 0 */
        return w5map_hash(seed, (const uint8_t *)&f, 8);
    }
    if (a->t == XV_DATE) return w5map_hash(seed, (const uint8_t *)&a->v.i, 8);
    if (a->t == XV_SPAN) return seed;                                 /* 1 month is 30 days here: they are compared */
    return w5map_hash(seed, a->v.p, a->n);
}
static int x_same_kind(XCtx *c, const XVal *a, const XVal *b) { int r = 1; return !x_cmp(c, a, b, &r) && !r; }
/* n values, each w behind the one before; they must stay where they are. -> NULL: of several kinds, or no memory */
static XSet *x_set_make(XCtx *c, XMem *m, const XVal *v, uint32_t w, uint64_t n) {
    uint64_t cap = 64;
    if (n > UINT64_MAX / 64) return NULL;
    while (cap < 2 * n) cap *= 2;
    XSet s; memset(&s, 0, sizeof s);
    s.v = v; s.w = w; s.cap = cap;
    for (uint64_t k = 0; k < n; k++) {
        const XVal *a = v + k * w; const int cls = x_class(a);
        if (!cls) { s.nulls = 1; continue; }
        if (s.cls && s.cls != cls) return NULL;
        s.cls = cls; s.dec |= a->t == XV_DEC; s.real |= a->t == XV_FLOAT;
    }
    if (s.dec && s.real) return NULL;                                 /* these are compared as floats: equal is then not the same for all of them */
    XSet *o = (XSet *)xm_get(m, sizeof *o);
    if (!o || !(s.slot = (uint64_t *)xm_get(m, cap * 8))) return NULL;
    memset(s.slot, 0, (size_t)cap * 8);
    if (v9_random_bytes((uint8_t *)&s.seed, 8)) s.seed = mix64((uint64_t)(uintptr_t)o ^ (uint64_t)time(NULL));
    for (uint64_t k = 0; k < n; k++) {
        const XVal *a = v + k * w; int r;
        if (a->t == XV_NULL) continue;
        if (!s.lo) s.lo = s.hi = a;
        else { if (!x_cmp(c, a, s.lo, &r) && r < 0) s.lo = a; if (!x_cmp(c, a, s.hi, &r) && r > 0) s.hi = a; }
        uint64_t at = x_hash(s.seed, a) & (cap - 1);
        while (s.slot[at] && !x_same_kind(c, a, v + (s.slot[at] - 1) * w)) at = (at + 1) & (cap - 1);
        if (!s.slot[at]) s.slot[at] = k + 1;
    }
    *o = s;
    return o;
}
static int x_set_fits(const XSet *s, const XVal *a) { return !s->cls || (x_class(a) == s->cls && !(a->t == XV_FLOAT && s->dec) && !(a->t == XV_DEC && s->real)); }
/* is a, not null, one of them? Only for a value that fits */
static int x_set_has(XCtx *c, const XSet *s, const XVal *a) {
    if (!s->cls) return 0;
    for (uint64_t at = x_hash(s->seed, a) & (s->cap - 1); s->slot[at]; at = (at + 1) & (s->cap - 1)) if (x_same_kind(c, a, s->v + (s->slot[at] - 1) * s->w)) return 1;
    return 0;
}

int x_cast(XCtx *c, const XVal *a, int to, int sc, XVal *out) {
    XVal t; __int128 d; int s;
    if (a->t == XV_NULL) { *out = *a; return 0; }
    switch (to) {
    case XV_TEXT:
        if (a->t == XV_BOOL) { *out = a->v.i ? xv_bytes(XV_TEXT, "true", 4) : xv_bytes(XV_TEXT, "false", 5); return 0; }
        return x_text(c, a, out);
    case XV_BYTES: if (!xv_long(a) && x_text(c, a, &t)) return -1; *out = xv_long(a) ? *a : t; out->t = XV_BYTES; return 0;
    case XV_BOOL:
        if (a->t == XV_TEXT) {
            static const char *const w[] = {"f", "t", "false", "true", "no", "yes", "n", "y", "off", "on", "0", "1"};
            for (int k = 0; k < 12; k++) if (ieq(a->v.p, a->n, w[k])) { *out = xv_bool(k & 1); return 0; }
            return x_no(c, VU_E_DATA, "'%.*s' is neither true nor false", (int)(a->n < 60 ? a->n : 60), (const char *)a->v.p);
        }
        if (a->t == XV_BOOL) { *out = *a; return 0; }
        if (xv_num(c, a, &t)) return -1;
        *out = xv_bool(t.t == XV_FLOAT ? t.v.f != 0 : t.t == XV_DEC ? t.v.d != 0 : t.v.i != 0);
        return 0;
    case XV_INT:
        if (a->t == XV_BOOL) { *out = xv_int(a->v.i); return 0; }
        if (xv_num(c, a, &t)) return -1;
        if (t.t == XV_INT) { *out = t; return 0; }
        if (t.t == XV_FLOAT) {
            double f = nearbyint(t.v.f);
            if (!(f >= -9223372036854775808.0 && f < 9223372036854775808.0)) return x_no(c, VU_E_DATA, "the number is out of range for a whole number");
            *out = xv_int((int64_t)f); return 0;
        }
        d = xd_round(t.v.d, t.sc);
        if (d < INT64_MIN || d > INT64_MAX) return x_no(c, VU_E_DATA, "the number is out of range for a whole number");
        *out = xv_int((int64_t)d); return 0;
    case XV_FLOAT: if (a->t == XV_BOOL) t = xv_int(a->v.i); else if (xv_num(c, a, &t)) return -1; *out = xv_float(xv_f(&t)); return 0;
    case XV_DEC:                                                     /* sc 255: as many places as the value has */
        if (xv_num(c, a, &t)) return -1;
        if (t.t == XV_FLOAT) {
            char b[400]; int k;
            if (!isfinite(t.v.f)) return x_no(c, VU_E_DATA, "NaN and infinity are not decimals");
            for (k = 0; k < 18; k++) { snprintf(b, sizeof b, "%.*f", k, t.v.f); if (strtod(b, NULL) == t.v.f) break; }
            if (vc_dec((const uint8_t *)b, strlen(b), &d, &s)) return x_no(c, VU_E_DATA, "the number is too large for a decimal");
        } else xd_exact(&t, &d, &s);
        if (sc == 255) sc = s;
        if (s > sc) d = xd_round(d, s - sc); else if (xd_up(&d, sc - s)) return x_no(c, VU_E_DATA, "the number is too large for a decimal");
        *out = xv_dec(d, sc); return 0;
    case XV_DATE:
        if (a->t == XV_DATE && a->sc == sc) { *out = *a; return 0; }
        if (a->t == XV_DATE) { if (x_text(c, a, &t)) return -1; } else if (a->t == XV_TEXT) t = *a; else return x_no(c, VU_E_DATA, "a number is not a date");
        {
            int ok = 1; uint64_t n = t.n;
            static const uint8_t len[] = {4, 7, 10, 10, 13, 16, 19};
            if (sc < 7 && n > len[sc]) n = len[sc];                  /* to a coarser unit: the rest is cut off */
            int64_t v = w5_parse_datetime(t.v.p, n, sc, &ok);
            if (ok && n < t.n) { int all = 1; w5_parse_datetime(t.v.p, t.n, 8, &all); ok = all; }
            if (!ok) return x_no(c, VU_E_DATA, "'%.*s' is not a date or time", (int)(t.n < 60 ? t.n : 60), (const char *)t.v.p);
            *out = xv_null(); out->t = XV_DATE; out->sc = (uint8_t)sc; out->v.i = v;
        }
        return 0;
    case XV_JSON:
        if (a->t == XV_JSON) { *out = *a; return 0; }
        if (x_text(c, a, &t)) return -1;
        if (a->t == XV_TEXT) { WJDoc j; wj_init(&j); int bad = wj_parse(&j, t.v.p, t.n) < 0; wj_free(&j); if (bad) return x_no(c, VU_E_DATA, "the text is not JSON"); }
        else if (a->t == XV_BOOL) t = a->v.i ? xv_bytes(XV_TEXT, "true", 4) : xv_bytes(XV_TEXT, "false", 5);
        else if (a->t != XV_INT && a->t != XV_DEC && !(a->t == XV_FLOAT && isfinite(a->v.f))) { WJBuf b = {0}; wj_quote(t.v.p, t.n, 0, &b); if (xv_buf(c, XV_JSON, &b, &t)) return -1; }
        *out = t; out->t = XV_JSON; return 0;
    }
    if (to == XV_SPAN) return xt_cast(c, a, sc ? sc - 1 : 99, out);      /* sc: what a number alone counts, and 1 */
    return x_no(c, VU_E_UNSUPPORTED, "no such type to convert to");
}

/* ================================================================ 3. arithmetic, patterns, documents */

static int x_math(XCtx *c, int op, const XVal *a, const XVal *b, XVal *out) {
    XVal x, y; __int128 d, e; int s, t; int64_t i;
    if (xv_num(c, a, &x) || xv_num(c, b, &y)) return -1;
    if (op == XO_DIV || op == XO_IDIV || op == XO_MOD) {
        if (y.t == XV_FLOAT ? y.v.f == 0 : y.t == XV_DEC ? y.v.d == 0 : y.v.i == 0) return x_no(c, VU_E_DATA, "division by zero");
        if (op == XO_DIV && x.t == XV_INT && y.t == XV_INT) op = XO_IDIV;
    }
    if (x.t == XV_INT && y.t == XV_INT && op != XO_DIV) {
        int over = 0;
        switch (op) {
        case XO_ADD: over = __builtin_add_overflow(x.v.i, y.v.i, &i); break;
        case XO_SUB: over = __builtin_sub_overflow(x.v.i, y.v.i, &i); break;
        case XO_MUL: over = __builtin_mul_overflow(x.v.i, y.v.i, &i); break;
        case XO_IDIV: over = x.v.i == INT64_MIN && y.v.i == -1; i = over ? 0 : x.v.i / y.v.i; break;
        default: i = y.v.i == -1 ? 0 : x.v.i % y.v.i;
        }
        if (over) return x_no(c, VU_E_DATA, "the result is out of range for a whole number");
        *out = xv_int(i);
        return 0;
    }
    if (x.t == XV_FLOAT || y.t == XV_FLOAT) {
        double f = xv_f(&x), g = xv_f(&y);
        *out = xv_float(op == XO_ADD ? f + g : op == XO_SUB ? f - g : op == XO_MUL ? f * g : op == XO_DIV ? f / g : op == XO_IDIV ? trunc(f / g) : fmod(f, g));
        return 0;
    }
    xd_exact(&x, &d, &s); xd_exact(&y, &e, &t);
    if (op == XO_MUL) {
        if (__builtin_mul_overflow(d, e, &d)) goto large;
        s += t; if (s > 30) { d = xd_round(d, s - 30); s = 30; }
        *out = xv_dec(d, s); return 0;
    }
    if (op == XO_DIV) {                                              /* at least 16 places, fewer when there is no room */
        int want = s > 16 ? s : 16, up = want - s + t;
        while (up > 0) { __int128 z = d; if (!xd_up(&z, up + 1)) break; up--; want--; }
        if (want < 0 || xd_up(&d, up + 1)) goto large;
        d /= e;                                                      /* one digit more than wanted, then rounded */
        *out = xv_dec(xd_round(d, 1), want); return 0;
    }
    if (s < t ? xd_up(&d, t - s) : xd_up(&e, s - t)) goto large;
    if (s < t) s = t;
    if (op == XO_ADD ? __builtin_add_overflow(d, e, &d) : op == XO_SUB ? __builtin_sub_overflow(d, e, &d) : 0) goto large;
    if (op == XO_IDIV) { d /= e; s = 0; } else if (op == XO_MOD) d %= e;
    *out = xv_dec(d, s);
    return 0;
large:
    return x_no(c, VU_E_DATA, "the result has too many digits");
}

static uint64_t xu_next(const uint8_t *p, uint64_t n, uint64_t i) { i++; while (i < n && (p[i] & 0xC0) == 0x80) i++; return i; }      /* the next character */
static uint64_t xu_len(const uint8_t *p, uint64_t n) { uint64_t k = 0; for (uint64_t i = 0; i < n; i++) k += (p[i] & 0xC0) != 0x80; return k; }
static int x_like(const uint8_t *s, uint64_t n, const uint8_t *p, uint64_t m, int esc, int fold) {      /* esc -1: none. Goes back to the last % only, so the time stays n * m */
    uint64_t i = 0, j = 0, si = 0, sj = UINT64_MAX;
    while (i < n) {
        if (j < m && p[j] == '%' && esc != '%') { sj = ++j; si = i; continue; }
        if (j < m) {
            uint64_t k = j; int any = p[k] == '_' && esc != '_';
            if (!any && p[k] == esc && k + 1 < m) k++;
            if (any) { i = xu_next(s, n, i); j = k + 1; continue; }
            if (fold ? xc_low(s[i]) == xc_low(p[k]) : s[i] == p[k]) { i++; j = k + 1; continue; }
        }
        if (sj == UINT64_MAX) return 0;
        si = i = xu_next(s, n, si); j = sj;
    }
    while (j < m && p[j] == '%' && esc != '%') j++;
    return j == m;
}
/* {"$numberInt":"5"} is how documents keep the kind of a number: as a text it is 5. Else v as it is */
static int64_t x_plain(const WJDoc *d, int64_t v) {
    static const char *const kind[] = {"$numberInt", "$numberLong", "$numberDouble", "$numberDecimal", "$oid"};
    if (v < 0 || d->node[v].t != WJ_OBJ || d->node[v].n != 2 || d->node[v + 1].t != WJ_STR || d->node[v + 2].t != WJ_STR) return v;
    const WJNode *k = &d->node[v + 1]; for (size_t z = 0; z < sizeof kind / sizeof *kind; z++) if (k->v.s.b == strlen(kind[z]) && !memcmp(d->text + k->v.s.a, kind[z], (size_t)k->v.s.b)) return v + 2;
    return v;
}
static int x_member(XCtx *c, const XVal *a, const XVal *k, int text, XVal *out) {
    WJDoc j; XVal t; int rc = 0;
    *out = xv_null();
    if (!xv_long(a)) return x_no(c, VU_E_DATA, "-> needs a document");
    wj_init(&j);
    int64_t x = wj_parse(&j, a->v.p, a->n), v = -1;
    if (x < 0) { wj_free(&j); return x_no(c, VU_E_DATA, "the text is not JSON"); }
    uint64_t n = k->n; const uint8_t *key = k->v.p;
    int64_t at = k->t == XV_INT ? k->v.i : -1; int by_no = k->t == XV_INT;
    if (!by_no && x_text(c, k, &t)) { wj_free(&j); return -1; }
    if (!by_no) { key = t.v.p; n = t.n; }
    if (by_no && j.node[x].t == WJ_ARR) {
        if (at < 0) at += j.node[x].n;
        if (at >= 0 && at < (int64_t)j.node[x].n) { uint64_t q = (uint64_t)x + 1; while (at--) q = wj_next(&j, q); v = (int64_t)q; }
    } else if (!by_no && j.node[x].t == WJ_OBJ) {
        uint64_t *ks, *vs; uint32_t m = wj_items(&j, (uint64_t)x, &ks, &vs);
        for (uint32_t q = 0; q < m; q++) { const WJNode *w = &j.node[ks[q]]; if (w->v.s.b == n && !memcmp(j.text + w->v.s.a, key, (size_t)n)) v = (int64_t)vs[q]; }
        free(ks); free(vs);
    }
    if (text) v = x_plain(&j, v);
    if (v >= 0 && !(text && j.node[v].t == WJ_NULL)) {
        if (text && j.node[v].t == WJ_STR) rc = xv_copy(c, XV_TEXT, j.text + j.node[v].v.s.a, j.node[v].v.s.b, out);
        else { WJBuf b = {0}; if (wj_dump(&j, (uint64_t)v, 0, &b)) { free(b.p); rc = x_no(c, VU_E_DATA, "a value of the document cannot be written as JSON"); } else rc = xv_buf(c, text ? XV_TEXT : XV_JSON, &b, out); }
    }
    wj_free(&j);
    return rc;
}

/* ================================================================ 4. functions */

typedef int (*XFun)(XCtx *c, const XVal *a, uint32_t n, int how, XVal *out);
struct XFn { const char *name; int8_t least, most; uint8_t nulls; int8_t how; XFun f; };      /* most -1: any number. nulls: 1: it looks at nulls itself, 0: null in, null out */

static int xs_texts(XCtx *c, const XVal *a, uint32_t n, XVal *t) { for (uint32_t k = 0; k < n; k++) if (x_text(c, &a[k], &t[k])) return -1; return 0; }
static int xs_int(XCtx *c, const XVal *a, int64_t *v) { XVal t; if (x_cast(c, a, XV_INT, 0, &t)) return -1; *v = t.v.i; return 0; }
static uint64_t xs_at(const XVal *t, int64_t chars) { uint64_t i = 0; while (chars-- > 0 && i < t->n) i = xu_next(t->v.p, t->n, i); return i; }

static int xf_case(XCtx *c, const XVal *a, uint32_t n, int up, XVal *o) {      /* ASCII letters; others stay */
    XVal t; (void)n;
    if (x_text(c, a, &t) || xv_copy(c, XV_TEXT, t.v.p, t.n, o)) return -1;
    uint8_t *p = (uint8_t *)(uintptr_t)o->v.p;
    for (uint64_t k = 0; k < o->n; k++) if (up ? p[k] >= 'a' && p[k] <= 'z' : p[k] >= 'A' && p[k] <= 'Z') p[k] ^= 32;
    return 0;
}
static int xf_len(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 characters, 1 bytes */
    XVal t; (void)n;
    if (a->t == XV_BYTES) { *o = xv_int((int64_t)a->n); return 0; }
    if (x_text(c, a, &t)) return -1;
    *o = xv_int((int64_t)(how == 8 ? 8 * t.n : how == 1 ? t.n : xu_len(t.v.p, t.n)));
    return 0;
}
static int xf_substr(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t; int64_t from, len = INT64_MAX, all; (void)how;
    if (x_text(c, a, &t) || xs_int(c, &a[1], &from) || (n > 2 && xs_int(c, &a[2], &len))) return -1;
    all = (int64_t)xu_len(t.v.p, t.n);
    if (len < 0) return x_no(c, VU_E_DATA, "a negative length");
    int64_t to = len > INT64_MAX - (from > 0 ? from : 0) ? INT64_MAX : from + len;      /* first character after it */
    if (from < 1) from = 1;
    if (to <= from || from > all) { *o = xv_bytes(XV_TEXT, "", 0); return 0; }
    uint64_t i = xs_at(&t, from - 1), e = to > all ? t.n : xs_at(&t, to - 1);
    *o = xv_bytes(XV_TEXT, t.v.p + i, e - i);
    return 0;
}
static int xf_side(XCtx *c, const XVal *a, uint32_t n, int right, XVal *o) {
    XVal t; int64_t k; (void)n;
    if (x_text(c, a, &t) || xs_int(c, &a[1], &k)) return -1;
    int64_t all = (int64_t)xu_len(t.v.p, t.n);
    if (k < 0) k = k < -all ? 0 : all + k;
    if (k > all) k = all;
    uint64_t i = xs_at(&t, right ? all - k : k);
    *o = right ? xv_bytes(XV_TEXT, t.v.p + i, t.n - i) : xv_bytes(XV_TEXT, t.v.p, i);
    return 0;
}
static int xf_trim(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {     /* 1 left, 2 right, 3 both; the characters to take off are single bytes */
    XVal t[2];
    if (xs_texts(c, a, n, t)) return -1;
    const uint8_t *set = n > 1 ? t[1].v.p : (const uint8_t *)" "; uint64_t m = n > 1 ? t[1].n : 1, i = 0, e = t[0].n;
    for (uint64_t k = 0; k < m; k++) if (set[k] >= 128) return x_no(c, VU_E_UNSUPPORTED, "only ASCII characters can be trimmed");
    while (m && (how & 1) && i < e && memchr(set, t[0].v.p[i], (size_t)m)) i++;
    while (m && (how & 2) && e > i && memchr(set, t[0].v.p[e - 1], (size_t)m)) e--;
    *o = xv_bytes(XV_TEXT, t[0].v.p + i, e - i);
    return 0;
}
static uint64_t xs_find(const XVal *s, const XVal *w, uint64_t from) { for (uint64_t k = from; w->n <= s->n && k <= s->n - w->n; k++) if (!w->n || !memcmp(s->v.p + k, w->v.p, (size_t)w->n)) return k; return UINT64_MAX; }
static int xf_replace(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t[3]; WJBuf b = {0}; uint64_t at = 0, k; (void)how;
    if (xs_texts(c, a, n, t)) return -1;
    if (!t[1].n) { *o = t[0]; return 0; }
    while ((k = xs_find(&t[0], &t[1], at)) != UINT64_MAX) {
        if (c->mem->max && b.n > c->mem->max) { free(b.p); return x_big(c); }
        wjb_put(&b, t[0].v.p + at, k - at); wjb_put(&b, t[2].v.p, t[2].n); at = k + t[1].n;
    }
    wjb_put(&b, t[0].v.p + at, t[0].n - at);
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_pos(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how 1: what is searched for comes first */
    XVal t[2]; uint64_t k;
    if (xs_texts(c, a, n, t)) return -1;
    k = xs_find(&t[how], &t[!how], 0);
    *o = xv_int(k == UINT64_MAX ? 0 : (int64_t)xu_len(t[how].v.p, k) + 1);
    return 0;
}
static int xf_repeat(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t; int64_t k; (void)n; (void)how;
    if (x_text(c, a, &t) || xs_int(c, &a[1], &k)) return -1;
    if (k < 1 || !t.n) { *o = xv_bytes(XV_TEXT, "", 0); return 0; }
    if ((uint64_t)k > (1ull << 30) / t.n) return x_no(c, VU_E_LIMIT, "the text would be longer than 1 GiB");
    uint8_t *p = (uint8_t *)xm_get(c->mem, t.n * (uint64_t)k);
    if (!p) return x_big(c);
    for (int64_t q = 0; q < k; q++) memcpy(p + (uint64_t)q * t.n, t.v.p, (size_t)t.n);
    *o = xv_bytes(XV_TEXT, p, t.n * (uint64_t)k);
    return 0;
}
static int xf_reverse(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal t; (void)n; (void)how;
    if (x_text(c, a, &t)) return -1;
    uint8_t *p = (uint8_t *)xm_get(c->mem, t.n + 1);
    if (!p) return x_big(c);
    for (uint64_t i = 0, e; i < t.n; i = e) { e = xu_next(t.v.p, t.n, i); memcpy(p + t.n - e, t.v.p + i, (size_t)(e - i)); }
    *o = xv_bytes(XV_TEXT, p, t.n);
    return 0;
}
static int xf_concat(XCtx *c, const XVal *a, uint32_t n, int ws, XVal *o) {    /* ws: the first one stands between the others */
    XVal t, sep = xv_null(); WJBuf b = {0}; int some = 0;
    if (ws) { if (a[0].t == XV_NULL) { *o = xv_null(); return 0; } if (x_text(c, &a[0], &sep)) return -1; }
    for (uint32_t k = ws ? 1 : 0; k < n; k++) {
        if (a[k].t == XV_NULL) continue;
        if (x_text(c, &a[k], &t)) { free(b.p); return -1; }
        if (ws && some) wjb_put(&b, sep.v.p, sep.n);
        wjb_put(&b, t.v.p, t.n); some = 1;
    }
    return xv_buf(c, XV_TEXT, &b, o);
}
static int xf_coalesce(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)c; (void)how; *o = xv_null(); for (uint32_t k = 0; k < n; k++) if (a[k].t != XV_NULL) { *o = a[k]; break; } return 0; }
static int xf_nullif(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { int r = 1; (void)n; (void)how; if (a[0].t != XV_NULL && a[1].t != XV_NULL && x_cmp(c, &a[0], &a[1], &r)) return -1; *o = r ? a[0] : xv_null(); return 0; }
static int xf_most(XCtx *c, const XVal *a, uint32_t n, int sign, XVal *o) {    /* nulls are left out */
    int r; *o = xv_null();
    for (uint32_t k = 0; k < n; k++) {
        if (a[k].t == XV_NULL) continue;
        if (o->t == XV_NULL) { *o = a[k]; continue; }
        if (x_cmp(c, &a[k], o, &r)) return -1;
        if (r == sign) *o = a[k];
    }
    return 0;
}
static int xf_abs(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 abs, 1 sign */
    XVal t; (void)n;
    if (xv_num(c, a, &t)) return -1;
    if (how) { XVal z = xv_int(0); *o = xv_int(xc_num(&t, &z)); return 0; }
    if (t.t == XV_FLOAT) t.v.f = fabs(t.v.f);
    else if (t.t == XV_DEC) { if (t.v.d < 0) t.v.d = -t.v.d; }
    else if (t.v.i == INT64_MIN) return x_no(c, VU_E_DATA, "the result is out of range for a whole number");
    else if (t.v.i < 0) t.v.i = -t.v.i;
    *o = t;
    return 0;
}
static int xf_round(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {    /* 0 round, 1 floor, 2 ceil, 3 trunc */
    XVal t; int64_t p = 0;
    if (xv_num(c, a, &t) || (n > 1 && xs_int(c, &a[1], &p))) return -1;
    if (p > 30) p = 30;
    if (p < -38) p = -38;
    if (t.t == XV_INT && p >= 0) { *o = t; return 0; }
    if (t.t == XV_FLOAT) {
        double m = pow(10, (double)p), f = t.v.f * m;
        if (!isfinite(f)) { *o = t; return 0; }
        f = how == 1 ? floor(f) : how == 2 ? ceil(f) : how == 3 ? trunc(f) : nearbyint(f);
        *o = xv_float(f / m); return 0;
    }
    __int128 d; int s, off;
    int whole = t.t == XV_INT;
    xd_exact(&t, &d, &s);
    off = s - (int)p;
    if (off <= 0) { *o = t; return 0; }
    if (off > 38) d = 0;
    else {
        __int128 q = 1; for (int k = 0; k < off; k++) q *= 10;
        __int128 r = d % q;
        d = !how ? xd_round(d, off) : d / q + (how == 1 && r < 0 ? -1 : how == 2 && r > 0 ? 1 : 0);
        if (p < 0 && xd_up(&d, (int)-p)) return x_no(c, VU_E_DATA, "the result has too many digits");
    }
    if (whole && (d < INT64_MIN || d > INT64_MAX)) return x_no(c, VU_E_DATA, "the result is out of range for a whole number");
    *o = whole ? xv_int((int64_t)d) : xv_dec(d, p < 0 ? 0 : (int)p);
    return 0;
}
static int xf_real(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal x, y = xv_null(); double f, r;
    if (xv_num(c, a, &x) || (n > 1 && xv_num(c, &a[1], &y))) return -1;
    f = xv_f(&x);
    switch (how) {
    case 0: r = sqrt(f); break; case 1: r = exp(f); break; case 2: r = log(f); break; case 3: r = log10(f); break; case 4: r = pow(f, xv_f(&y)); break;
    case 5: r = sin(f); break; case 6: r = cos(f); break; case 7: r = tan(f); break; case 8: r = atan2(f, xv_f(&y)); break; default: r = log2(f);
    }
    if (isnan(r) && !isnan(f)) return x_no(c, VU_E_DATA, "the function has no result for this number");
    *o = xv_float(r);
    return 0;
}
static int xf_mod(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) { (void)n; return x_math(c, how, &a[0], &a[1], o); }
static int xf_now(XCtx *c, const XVal *a, uint32_t n, int unit, XVal *o) {     /* unit 2: the day */
    (void)a; (void)n;
    int64_t v = c->now_us;
    if (unit == 2) { int64_t day = 86400000000LL; v = v / day - (v % day < 0); }
    /* days are unit 3 of the format: Y M W D h m s ms us */
    *o = xv_null(); o->t = XV_DATE; o->sc = unit == 2 ? 3 : 8; o->v.i = v;
    return 0;
}

#include "fns.c"
#include "letters.c"
#include "cells.c"
#include "stats.c"
#include "bytes.c"
#include "lists.c"
#include "fit.c"
#include "bonds.c"
#include "tensors.c"
#include "media.c"
#include "images.c"
#include "sounds.c"
#include "nets.c"
#include "shapes.c"
#include "elements.c"
#include "algebra.c"
#include "signals.c"
#include "formats.c"
#include "tags.c"
#include "codecs/base.c"
#include "codecs/mp3.c"
#include "codecs/vorbis.c"
#include "codecs/feed.c"
#include "../../utils/addons/media.c"      /* what is not read here may be read by an add-on */
#include "codecs/entry.c"
#include "codecs/raw.c"
#include "vision.c"
#include "tones.c"
#include "clips.c"
#include "detect.c"

static const struct XFn x_fns[] = {
    X_MORE_FNS
    X_CELL_FNS X_STAT_FNS X_BYTE_FNS X_LIST_FNS X_FIT_FNS X_BOND_FNS X_TENSOR_FNS X_MEDIA_FNS X_IMAGE_FNS X_SOUND_FNS X_NET_FNS X_SHAPE_FNS X_ELEMENT_FNS X_ALGEBRA_FNS X_SIGNAL_FNS X_TAG_FNS X_VISION_FNS X_TONE_FNS X_CLIP_FNS X_DETECT_FNS
    {"lower", 1, 1, 0, 0, xf_case}, {"lcase", 1, 1, 0, 0, xf_case}, {"upper", 1, 1, 0, 1, xf_case}, {"ucase", 1, 1, 0, 1, xf_case},
    {"length", 1, 1, 0, 0, xf_len}, {"char_length", 1, 1, 0, 0, xf_len}, {"character_length", 1, 1, 0, 0, xf_len}, {"octet_length", 1, 1, 0, 1, xf_len},
    {"substr", 2, 3, 0, 0, xf_substr}, {"substring", 2, 3, 0, 0, xf_substr}, {"left", 2, 2, 0, 0, xf_side}, {"right", 2, 2, 0, 1, xf_side},
    {"ltrim", 1, 2, 0, 1, xf_trim}, {"rtrim", 1, 2, 0, 2, xf_trim}, {"trim", 1, 2, 0, 3, xf_trim}, {"btrim", 1, 2, 0, 3, xf_trim},
    {"replace", 3, 3, 0, 0, xf_replace}, {"strpos", 2, 2, 0, 0, xf_pos}, {"instr", 2, 2, 0, 0, xf_pos}, {"locate", 2, 2, 0, 1, xf_pos}, {"repeat", 2, 2, 0, 0, xf_repeat}, {"reverse", 1, 1, 0, 0, xf_reverse},
    {"concat", 1, -1, 1, 0, xf_concat}, {"concat_ws", 2, -1, 1, 1, xf_concat}, {"coalesce", 1, -1, 1, 0, xf_coalesce}, {"ifnull", 2, 2, 1, 0, xf_coalesce}, {"nullif", 2, 2, 1, 0, xf_nullif},
    {"greatest", 1, -1, 1, 1, xf_most}, {"least", 1, -1, 1, -1, xf_most},
    {"abs", 1, 1, 0, 0, xf_abs}, {"sign", 1, 1, 0, 1, xf_abs}, {"round", 1, 2, 0, 0, xf_round}, {"floor", 1, 1, 0, 1, xf_round}, {"ceil", 1, 1, 0, 2, xf_round}, {"ceiling", 1, 1, 0, 2, xf_round}, {"trunc", 1, 2, 0, 3, xf_round}, {"truncate", 2, 2, 0, 3, xf_round},
    {"sqrt", 1, 1, 0, 0, xf_real}, {"exp", 1, 1, 0, 1, xf_real}, {"ln", 1, 1, 0, 2, xf_real}, {"log10", 1, 1, 0, 3, xf_real}, {"power", 2, 2, 0, 4, xf_real}, {"pow", 2, 2, 0, 4, xf_real}, {"sin", 1, 1, 0, 5, xf_real}, {"cos", 1, 1, 0, 6, xf_real}, {"tan", 1, 1, 0, 7, xf_real}, {"atan2", 2, 2, 0, 8, xf_real}, {"log2", 1, 1, 0, 9, xf_real},
    {"mod", 2, 2, 0, XO_MOD, xf_mod}, {"now", 0, 0, 1, 8, xf_now}, {"current_timestamp", 0, 0, 1, 8, xf_now}, {"current_date", 0, 0, 1, 2, xf_now}, {"curdate", 0, 0, 1, 2, xf_now},
};
const struct XFn *x_fn(const char *name, uint64_t n, uint32_t nargs, int *known) {
    *known = 0;
    for (size_t k = 0; k < sizeof x_fns / sizeof *x_fns; k++) if (ieq((const uint8_t *)name, n, x_fns[k].name)) { *known = 1; return (int)nargs < x_fns[k].least || (x_fns[k].most >= 0 && (int)nargs > x_fns[k].most) ? NULL : &x_fns[k]; }
    return NULL;
}

/* ================================================================ 5. expressions */

static int x_three(XCtx *c, const XE *e, int *r) {                   /* 1, 0, or 2: not known */
    XVal v;
    *r = 2;
    if (x_eval(c, e, &v)) return -1;
    if (v.t == XV_NULL) return 0;
    if (v.t != XV_BOOL) return x_no(c, VU_E_DATA, "a condition must be true or false");
    *r = v.v.i != 0;
    return 0;
}
int x_true(XCtx *c, const XE *e) { int r; return x_three(c, e, &r) ? -1 : r == 1; }
static XVal xv_three(int r) { return r == 2 ? xv_null() : xv_bool(r); }

int x_eval(XCtx *c, const XE *e, XVal *out) {
    XVal a, b, t; int r, q;
    switch (e->op) {
    case XO_CONST: *out = e->v; return 0;
    case XO_COL: if (e->at >= c->ncol) return x_no(c, VU_E_OTHER, "a column outside the row"); *out = c->col[e->at]; return 0;
    case XO_PARAM: if (e->at >= c->nparam) return x_no(c, VU_E_ARG, "parameter %u was not given", e->at + 1); *out = c->param[e->at]; return 0;
    case XO_SLOT: if (e->at >= c->nslot) return x_no(c, VU_E_OTHER, "a value outside the group"); *out = c->slot[e->at]; return 0;
    case XO_NOT: if (x_three(c, e->a[0], &r)) return -1; *out = xv_three(r == 2 ? 2 : !r); return 0;
    case XO_AND: case XO_OR: {                                       /* the second one is not looked at when the first one decides */
        int stop = e->op == XO_OR, open = 0;
        for (uint32_t k = 0; k < e->n; k++) { if (x_three(c, e->a[k], &r)) return -1; if (r == stop) { *out = xv_bool(stop); return 0; } open |= r == 2; }
        *out = open ? xv_null() : xv_bool(!stop);
        return 0;
    }
    case XO_CASE:
        for (uint32_t k = 0; k + 1 < e->n; k += 2) { if ((r = x_true(c, e->a[k])) < 0) return -1; if (r) return x_eval(c, e->a[k + 1], out); }
        if (e->n & 1) return x_eval(c, e->a[e->n - 1], out);
        *out = xv_null();
        return 0;
    case XO_ISNULL: if (x_eval(c, e->a[0], &a)) return -1; *out = xv_bool(a.t == XV_NULL); return 0;
    case XO_IN:
        if (x_eval(c, e->a[0], &a)) return -1;
        if (e->own && a.t != XV_NULL && x_set_fits((const XSet *)e->own, &a)) {      /* a long list of constants */
            const XSet *t = (const XSet *)e->own;
            *out = xv_three(x_set_has(c, t, &a) ? 1 : t->nulls ? 2 : 0);
            return 0;
        }
        q = 0;
        for (uint32_t k = 1; k < e->n; k++) {
            if (x_eval(c, e->a[k], &b)) return -1;
            if (a.t == XV_NULL || b.t == XV_NULL) { q = 2; continue; }
            if (x_cmp(c, &a, &b, &r)) return -1;
            if (!r) { *out = xv_bool(1); return 0; }
        }
        *out = xv_three(q);
        return 0;
    case XO_FN: {
        XVal few[4], *v = few;
        if (e->fn->f == xy_each) return xy_lambda(c, e, out);
        if (e->n > 4 && !(v = (XVal *)xm_get(c->mem, e->n * sizeof *v))) return x_big(c);
        for (uint32_t k = 0; k < e->n; k++) {
            if (x_eval(c, e->a[k], &v[k])) {
                const int none = c->none; if (e->fn->f != xl_try || k || (e->fn->how == 3 && !none) || !xl_fails(c)) return -1;
                if (e->fn->how == 1 || e->fn->how == 3) return x_eval(c, e->a[1], out);
                *out = e->fn->how ? xv_bool(e->fn->how == 2 || (e->fn->how == 5 ? !none : none)) : xv_null(); return 0;
            }
            if (e->fn->f == xl_try) break;                            /* nothing failed: what stands for a failure is not worked out */
            if (v[k].t == XV_NULL && !e->fn->nulls) { *out = xv_null(); return 0; }
            if (e->fn->f == xf_coalesce && v[k].t != XV_NULL) { *out = v[k]; return 0; }      /* what comes after it is not worked out */
        }
        return e->fn->f(c, v, e->n, e->fn->how, out);
    }
    case XO_CALL: return c->call ? c->call(c, e, out) : x_no(c, VU_E_UNSUPPORTED, "a subquery or program cannot stand here");
    case XO_ROW: return x_no(c, VU_E_UNSUPPORTED, "a row of values can only be compared");
    default: break;
    }
    if (!e->n || x_eval(c, e->a[0], &a)) return e->n ? -1 : x_no(c, VU_E_OTHER, "an expression without a value");
    if (e->op == XO_NEG) { if (a.t == XV_NULL) { *out = a; return 0; } t = xv_int(0); if (a.t == XV_SPAN) return xt_math(c, XO_MUL, &a, (b = xv_int(-1), &b), out); if (xv_num(c, &a, &b)) return -1; if (b.t == XV_FLOAT) { *out = xv_float(-b.v.f); return 0; } return x_math(c, XO_SUB, &t, &b, out); }
    if (e->op == XO_CAST) {                                           /* at: varchar(n), the rest is cut off */
        if (x_cast(c, &a, e->to, e->sc, out)) return -1;
        if (e->at && out->t == XV_TEXT) out->n = xs_at(out, e->at);
        return 0;
    }
    if (e->n < 2 || x_eval(c, e->a[1], &b)) return e->n < 2 ? x_no(c, VU_E_OTHER, "an expression with one value where two belong") : -1;
    if (e->op == XO_SAME) {
        if (a.t == XV_NULL || b.t == XV_NULL) { *out = xv_bool(a.t == b.t); return 0; }
        if (x_cmp(c, &a, &b, &r)) return -1;
        *out = xv_bool(!r);
        return 0;
    }
    if (a.t == XV_NULL || b.t == XV_NULL) { *out = xv_null(); return 0; }
    switch (e->op) {
    case XO_ADD: case XO_SUB: case XO_MUL: case XO_DIV: case XO_IDIV: case XO_MOD: r = xt_math(c, e->op, &a, &b, out); return r == 1 ? x_math(c, e->op, &a, &b, out) : r;
    case XO_EQ: case XO_NE: case XO_LT: case XO_LE: case XO_GT: case XO_GE:
        if (x_cmp(c, &a, &b, &r)) return -1;
        *out = xv_bool(e->op == XO_EQ ? !r : e->op == XO_NE ? r != 0 : e->op == XO_LT ? r < 0 : e->op == XO_LE ? r <= 0 : e->op == XO_GT ? r > 0 : r >= 0);
        return 0;
    case XO_CAT: {
        XVal x, y;
        if (a.t == XV_JSON && b.t == XV_JSON) { const XVal v[2] = {a, b}; return xf_jcat(c, v, 2, 0, out); }
        if (x_text(c, &a, &x) || x_text(c, &b, &y)) return -1;
        uint8_t *p = (uint8_t *)xm_get(c->mem, x.n + y.n + 1);
        if (!p) return x_big(c);
        if (x.n) memcpy(p, x.v.p, (size_t)x.n);
        if (y.n) memcpy(p + x.n, y.v.p, (size_t)y.n);
        *out = xv_bytes(a.t == XV_BYTES && b.t == XV_BYTES ? XV_BYTES : XV_TEXT, p, x.n + y.n);
        return 0;
    }
    case XO_LIKE: case XO_ILIKE: {
        XVal x, y, z = xv_null(); int esc = '\\';
        if (x_text(c, &a, &x) || x_text(c, &b, &y)) return -1;
        if (e->n > 2) {
            if (x_eval(c, e->a[2], &z)) return -1;
            if (z.t == XV_NULL) { *out = z; return 0; }
            if (z.t != XV_TEXT || z.n > 1 || (z.n && z.v.p[0] >= 128)) return x_no(c, VU_E_DATA, "ESCAPE needs one ASCII character");
            esc = z.n ? z.v.p[0] : -1;
        }
        *out = xv_bool(x_like(x.v.p, x.n, y.v.p, y.n, esc, e->op == XO_ILIKE));
        return 0;
    }
    case XO_GET: case XO_GETTEXT: return x_member(c, &a, &b, e->op == XO_GETTEXT, out);
    default: return x_no(c, VU_E_OTHER, "an unknown expression");
    }
}
#endif
