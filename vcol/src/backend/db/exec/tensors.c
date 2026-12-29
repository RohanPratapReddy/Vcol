/* tensors.c: vectors, matrices, tensors, complex numbers and Fourier transforms as functions of the commands. exec.c includes it.
 * A value is a list of numbers, a list of lists .., as a column of tensors is read; complex numbers are {"re": .., "im": ..}. A list with gaps has NaN there, and NaN goes out as null. */
#ifndef VCOL_DB_H
typedef int vdb_tensors_part_of_vcol_c;
#else

enum { XQ_DIMS = 8, XQ_SIDE = 2048 };                                /* a matrix that is taken apart has at most so many rows and columns */
typedef struct { uint32_t nd, shape[XQ_DIMS]; uint64_t n; double *v, *im; } XTen;      /* im NULL: real */

static int xq_new(XCtx *c, uint32_t nd, const uint32_t *shape, int cplx, XTen *t) {      /* zeros */
    uint64_t n = 1;
    memset(t, 0, sizeof *t);
    if (nd > XQ_DIMS) return x_no(c, VU_E_LIMIT, "a tensor has at most %d dimensions here", XQ_DIMS);
    for (uint32_t k = 0; k < nd; k++) { t->shape[k] = shape[k]; if (__builtin_mul_overflow(n, (uint64_t)shape[k], &n) || n > (uint64_t)1 << 32) return x_big(c); }
    t->nd = nd; t->n = n;
    if (!(t->v = (double *)xm_get(c->mem, n * 8 + 8)) || (cplx && !(t->im = (double *)xm_get(c->mem, n * 8 + 8)))) return x_big(c);
    memset(t->v, 0, (size_t)n * 8); if (cplx) memset(t->im, 0, (size_t)n * 8);
    return 0;
}
static int xq_like(XCtx *c, const XTen *a, XTen *t) { return xq_new(c, a->nd, a->shape, a->im != NULL, t); }
static int xq_mat(XCtx *c, uint32_t rows, uint32_t cols, XTen *t) { const uint32_t s[2] = {rows, cols}; return xq_new(c, 2, s, 0, t); }
static int xq_line(XCtx *c, uint64_t n, int cplx, XTen *t) { const uint32_t s = (uint32_t)n; if (n > UINT32_MAX) return x_big(c); return xq_new(c, 1, &s, cplx, t); }

/* ---------------------------------------------------------------- in and out as text */

static const uint8_t *xq_white(const uint8_t *p, const uint8_t *e) { while (p < e && *p <= ' ') p++; return p; }
/* one number; whole ones of few digits, which pictures are made of, without strtod. The texts of XVal end with a 0 */
static const uint8_t *xq_number(const uint8_t *p, const uint8_t *e, double *f) {
    const uint8_t *q = p; int neg = 0; uint64_t u = 0;
    if (q < e && *q == '-') { neg = 1; q++; }
    const uint8_t *d = q;
    while (q < e && *q >= '0' && *q <= '9' && q - d < 18) u = u * 10 + (uint64_t)(*q++ - '0');
    if (q > d && (q == e || (*q != '.' && *q != 'e' && *q != 'E' && (*q < '0' || *q > '9')))) { *f = neg ? -(double)u : (double)u; return q; }
    char *z; *f = strtod((const char *)p, &z);
    return (const uint8_t *)z > e || (const uint8_t *)z == p || !((*p >= '0' && *p <= '9') || *p == '-' || *p == '.' || *p == '+') ? NULL : (const uint8_t *)z;
}
static int xq_file(XCtx *c, const XVal *a, XTen *t);                  /* media.c: the numbers of a picture or a sound that is a file */
static int xq_in(XCtx *c, const XVal *a, XTen *t) {
    memset(t, 0, sizeof *t);
    if (a->t == XV_NULL) return x_no(c, VU_E_DATA, "a list of numbers was expected, this is null");
    if (a->t == XV_BYTES) return xq_file(c, a, t);
    if (!xv_long(a)) { t->n = 1; if (!(t->v = (double *)xm_get(c->mem, 8))) return x_big(c); return xl_float(c, a, t->v); }
    const uint8_t *p = xq_white(a->v.p, a->v.p + a->n), *e = a->v.p + a->n; uint64_t cap = 1, n = 0; uint32_t depth = 0, at[XQ_DIMS + 1] = {0}; int known = 0;
    for (const uint8_t *q = p; q < e; q++) cap += *q == ',';
    if (!(t->v = (double *)xm_get(c->mem, cap * 8))) return x_big(c);
    if (p < e && *p != '[' && *p != '{') { if (!(p = xq_number(p, e, t->v)) || xq_white(p, e) != e) goto bad; t->n = 1; return 0; }
    for (int after = 0;;) {                                          /* after: a value has ended, so a comma or the end of its list follows */
        p = xq_white(p, e);
        if (p >= e) goto bad;
        if (after && *p == ',') { after = 0; p = xq_white(p + 1, e); if (p >= e || *p == ']') goto bad; }
        else if (after && *p != ']') goto bad;
        if (*p == '[') { if (depth == XQ_DIMS || (known && depth >= t->nd)) goto bad; at[depth++] = 0; p++; continue; }
        if (*p == ']') {
            if (!depth) goto bad;
            depth--; p++;
            if (!known) { t->nd = depth + 1; known = 1; t->shape[depth] = at[depth]; for (uint32_t k = 0; k < depth; k++) t->shape[k] = UINT32_MAX; }
            else if (t->shape[depth] == UINT32_MAX) t->shape[depth] = at[depth];
            else if (t->shape[depth] != at[depth]) return x_no(c, VU_E_DATA, "the lists are of different length");
            if (!depth) break;
            at[depth - 1]++; after = 1; continue;
        }
        if (!depth && *p != '{') goto bad;
        if (known && depth != t->nd) goto bad;
        if (*p == '{') {                                             /* {"re": 1, "im": 2} */
            double z[2] = {0, 0}; int have = 0;
            if (!t->im) { if (!(t->im = (double *)xm_get(c->mem, cap * 8))) return x_big(c); memset(t->im, 0, (size_t)cap * 8); }
            for (p++;;) {
                p = xq_white(p, e);
                if (e - p < 5 || *p != '"' || p[3] != '"') goto bad;
                const int k = p[1] == 'r' && p[2] == 'e' ? 0 : p[1] == 'i' && p[2] == 'm' ? 1 : -1;
                p = xq_white(p + 4, e);
                if (k < 0 || p >= e || *p != ':' || !(p = xq_number(xq_white(p + 1, e), e, &z[k]))) goto bad;
                have |= 1 << k; p = xq_white(p, e);
                if (p < e && *p == ',') { p++; continue; }
                if (p >= e || *p != '}') goto bad;
                p++; break;
            }
            if (have != 3 || n >= cap) goto bad;
            t->v[n] = z[0]; t->im[n++] = z[1];
            if (!depth) { t->n = 1; if (xq_white(p, e) != e) goto bad; return 0; }
        }
        else if (n >= cap) goto bad;
        else if (e - p >= 4 && !memcmp(p, "null", 4)) { t->v[n++] = NAN; p += 4; }
        else if (e - p >= 4 && !memcmp(p, "true", 4)) { t->v[n++] = 1; p += 4; }
        else if (e - p >= 5 && !memcmp(p, "false", 5)) { t->v[n++] = 0; p += 5; }
        else if (!(p = xq_number(p, e, &t->v[n++]))) goto bad;
        at[depth - 1]++; after = 1;
    }
    if (xq_white(p, e) != e) goto bad;
    t->n = n;
    return 0;
bad:
    return x_no(c, VU_E_DATA, "a list of numbers was expected");
}
static char *xq_put(char *w, double f) {                             /* at most 26 bytes */
    if (!isfinite(f)) { memcpy(w, "null", 4); return w + 4; }
    if (f == trunc(f) && fabs(f) < 1e15) {
        char t[20]; int k = 0; uint64_t u = (uint64_t)fabs(f);
        if (f < 0) *w++ = '-';
        do t[k++] = (char)('0' + u % 10); while (u /= 10);
        while (k) *w++ = t[--k];
        return w;
    }
    return w + snprintf(w, 26, "%.15g", f);
}
static uint64_t xq_room(const XTen *t) { uint64_t n = 2, m = 1; for (uint32_t k = 0; k < t->nd; k++) { m *= t->shape[k]; n += 3 * m + 2; } return n + t->n * (t->im ? 68 : 26); }
static char *xq_text(const XTen *t, char *w) {
    if (!t->n && t->nd) { uint32_t d = 0; for (; d < t->nd && t->shape[d]; d++) {} if (!d) { memcpy(w, "[]", 2); return w + 2; } if (d + 1 < t->nd) { XTen cut = *t; cut.nd = d + 1; return xq_text(&cut, w); } }      /* [2][0] is [[], []], and what lies behind the 0 cannot be seen */
    uint64_t line = t->nd ? t->shape[t->nd - 1] : 1, rows = 1;
    for (uint32_t k = 0; k + 1 < t->nd; k++) rows *= t->shape[k];
    for (uint64_t r = 0; r < rows; r++) {
        uint32_t open = t->nd; uint64_t m = 1;                       /* so many lists begin and end with this row */
        if (t->nd) { open = 1; for (uint32_t k = t->nd - 1; k-- > 0;) { m *= t->shape[k]; if (r % m) break; open++; } }
        if (r) *w++ = ',';
        for (uint32_t k = 0; k < open; k++) *w++ = '[';
        for (uint64_t k = r * line; k < (r + 1) * line; k++) {
            if (k > r * line) *w++ = ',';
            if (t->im) { memcpy(w, "{\"re\":", 6); w = xq_put(w + 6, t->v[k]); memcpy(w, ",\"im\":", 6); w = xq_put(w + 6, t->im[k]); *w++ = '}'; } else w = xq_put(w, t->v[k]);
        }
        open = t->nd; m = 1;
        if (t->nd) { open = 1; for (uint32_t k = t->nd - 1; k-- > 0;) { m *= t->shape[k]; if ((r + 1) % m) break; open++; } }
        for (uint32_t k = 0; k < open; k++) *w++ = ']';
    }
    return w;
}
static int xq_out(XCtx *c, const XTen *t, XVal *o) {
    if (!t->nd && !t->im) { if (isfinite(t->v[0])) return xl_give(c, t->v[0], o); *o = xv_null(); return 0; }
    char *w = (char *)malloc((size_t)xq_room(t)); if (!w) return x_big(c);
    const int rc = xv_copy(c, XV_JSON, w, (uint64_t)(xq_text(t, w) - w), o);
    free(w); return rc;
}
/* {"name": tensor, ..} */
static int xq_parts(XCtx *c, const char *const *name, const XTen *t, uint32_t n, XVal *o) {
    uint64_t room = 4; for (uint32_t k = 0; k < n; k++) room += xq_room(&t[k]) + strlen(name[k]) + 8;
    char *b = (char *)malloc((size_t)room), *w = b; if (!b) return x_big(c);
    for (uint32_t k = 0; k < n; k++) { w += sprintf(w, "%c\"%s\":", k ? ',' : '{', name[k]); w = xq_text(&t[k], w); }
    *w++ = '}';
    const int rc = xv_copy(c, XV_JSON, b, (uint64_t)(w - b), o); free(b); return rc;
}
static int xq_real(XCtx *c, const XVal *a, XTen *t) { return xq_in(c, a, t) ? -1 : t->im ? x_no(c, VU_E_DATA, "real numbers are needed here, these are complex") : 0; }
static int xq_vec(XCtx *c, const XVal *a, XTen *t) { return xq_real(c, a, t) ? -1 : t->nd != 1 ? x_no(c, VU_E_DATA, "a vector was expected, this has %u dimensions", t->nd) : 0; }
static int xq_two(XCtx *c, const XVal *a, XTen *t) { return xq_real(c, a, t) ? -1 : t->nd != 2 ? x_no(c, VU_E_DATA, "a matrix was expected, this has %u dimensions", t->nd) : !t->n ? x_no(c, VU_E_DATA, "the matrix is empty") : 0; }
static int xq_square(XCtx *c, const XVal *a, XTen *t) { return xq_two(c, a, t) ? -1 : t->shape[0] != t->shape[1] ? x_no(c, VU_E_DATA, "a square matrix is needed, this is %u x %u", t->shape[0], t->shape[1]) : t->shape[0] > XQ_SIDE ? x_no(c, VU_E_LIMIT, "at most %d rows here", XQ_SIDE) : 0; }
static int xq_int(XCtx *c, const XVal *a, int64_t lo, int64_t hi, int64_t *i) {
    double f; if (xl_float(c, a, &f)) return -1;
    if (!(f >= (double)lo && f <= (double)hi) || f != trunc(f)) return x_no(c, VU_E_DATA, "a whole number from %lld to %lld was expected", (long long)lo, (long long)hi);
    *i = (int64_t)f; return 0;
}
/* an axis: 0 is the first, -1 the last */
static int xq_axis(XCtx *c, const XVal *a, uint32_t nd, uint32_t *axis) { int64_t i; if (xq_int(c, a, -(int64_t)nd, (int64_t)nd - 1, &i)) return -1; *axis = (uint32_t)(i < 0 ? i + nd : i); return 0; }
/* a shape: numbers, or one list of them. -1 in one place: what is left (if n is not 0) */
static int xq_shape(XCtx *c, const XVal *a, uint32_t k, uint64_t n, uint32_t *nd, uint32_t *shape) {
    XTen t; double f[XQ_DIMS]; uint64_t m = 1; int left = -1;
    if (k == 1 && xv_long(a)) { if (xq_vec(c, a, &t)) return -1; if (t.n > XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS); *nd = (uint32_t)t.n; memcpy(f, t.v, (size_t)t.n * 8); }
    else { if (k > XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS); *nd = k; for (uint32_t q = 0; q < k; q++) if (xl_float(c, &a[q], &f[q])) return -1; }
    for (uint32_t q = 0; q < *nd; q++) {
        if (f[q] == -1 && n && left < 0) { left = (int)q; continue; }
        if (!(f[q] >= 0 && f[q] < 4294967295.0) || f[q] != trunc(f[q])) return x_no(c, VU_E_DATA, "this is no shape");
        shape[q] = (uint32_t)f[q]; m *= shape[q]; if (m > (uint64_t)1 << 32) return x_big(c);
    }
    if (left >= 0) { if (!m || n % m) return x_no(c, VU_E_DATA, "%llu numbers do not fit this shape", (unsigned long long)n); shape[left] = (uint32_t)(n / m); }
    return 0;
}

/* ---------------------------------------------------------------- making them, their form */

enum { XQ_VEC, XQ_MAT, XQ_ZEROS, XQ_ONES, XQ_EYE, XQ_SHAPE, XQ_NDIM, XQ_SIZE, XQ_RESHAPE, XQ_TRANSPOSE, XQ_FLATTEN, XQ_SLICE, XQ_CONCAT, XQ_GET, XQ_RANGE };
static int xq_form(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t, r; uint32_t nd, shape[XQ_DIMS]; int64_t i, j;
    switch (how) {
    case XQ_VEC:
        if (xq_line(c, n, 0, &r)) return -1;
        for (uint32_t k = 0; k < n; k++) if (xl_float(c, &a[k], &r.v[k])) return -1;
        return xq_out(c, &r, o);
    case XQ_MAT:
        if (xq_int(c, a, 0, UINT32_MAX - 1, &i) || xq_int(c, &a[1], 0, UINT32_MAX - 1, &j) || xq_mat(c, (uint32_t)i, (uint32_t)j, &r)) return -1;
        if (n == 3 && xv_long(&a[2])) { if (xq_real(c, &a[2], &t)) return -1; if (t.n != r.n) return x_no(c, VU_E_DATA, "%lld x %lld needs %llu numbers, not %llu", (long long)i, (long long)j, (unsigned long long)r.n, (unsigned long long)t.n); r.v = t.v; return xq_out(c, &r, o); }
        if (n - 2 != r.n) return x_no(c, VU_E_DATA, "%lld x %lld needs %llu numbers, not %u", (long long)i, (long long)j, (unsigned long long)r.n, n - 2);
        for (uint32_t k = 2; k < n; k++) if (xl_float(c, &a[k], &r.v[k - 2])) return -1;
        return xq_out(c, &r, o);
    case XQ_ZEROS: case XQ_ONES:
        if (xq_shape(c, a, n, 0, &nd, shape) || xq_new(c, nd, shape, 0, &r)) return -1;
        for (uint64_t k = 0; how == XQ_ONES && k < r.n; k++) r.v[k] = 1;
        return xq_out(c, &r, o);
    case XQ_EYE:
        if (xq_int(c, a, 0, 65535, &i) || xq_mat(c, (uint32_t)i, (uint32_t)i, &r)) return -1;
        for (int64_t k = 0; k < i; k++) r.v[k * i + k] = 1;
        return xq_out(c, &r, o);
    case XQ_RANGE: { double f, g, s = 1; if (xl_two(c, a, 2, &f, &g, 0) || (n > 2 && xl_float(c, &a[2], &s))) return -1; const double m = s != 0 ? floor(xl_cut((g - f) / s)) + 1 : -1; if (s == 0 || m > 4294967295.0) return x_no(c, VU_E_DATA, "this list has no end");
        if (xq_line(c, m > 0 ? (uint64_t)m : 0, 0, &r)) return -1;
        for (uint64_t k = 0; k < r.n; k++) r.v[k] = f + (double)k * s;
        return xq_out(c, &r, o); }
    default: break;
    }
    if (xq_in(c, a, &t)) return -1;
    switch (how) {
    case XQ_NDIM: *o = xv_int(t.nd); return 0;
    case XQ_SIZE: *o = xv_int((int64_t)t.n); return 0;
    case XQ_SHAPE:
        if (xq_line(c, t.nd, 0, &r)) return -1;
        for (uint32_t k = 0; k < t.nd; k++) r.v[k] = t.shape[k];
        return xq_out(c, &r, o);
    case XQ_RESHAPE: case XQ_FLATTEN: {
        uint64_t m = 1;
        if (how == XQ_FLATTEN) { nd = 1; if (t.n > UINT32_MAX) return x_big(c); shape[0] = (uint32_t)t.n; } else if (xq_shape(c, a + 1, n - 1, t.n ? t.n : 1, &nd, shape)) return -1;
        for (uint32_t k = 0; k < nd; k++) m *= shape[k];
        if (m != t.n) return x_no(c, VU_E_DATA, "%llu numbers do not fit a shape for %llu", (unsigned long long)t.n, (unsigned long long)m);
        t.nd = nd; memcpy(t.shape, shape, nd * 4); return xq_out(c, &t, o);
    }
    case XQ_TRANSPOSE: {                                             /* all dimensions the other way round, or in the order that is given */
        uint32_t ax[XQ_DIMS]; uint64_t step[XQ_DIMS], at = 0, m = 1; uint32_t pos[XQ_DIMS] = {0};
        for (uint32_t k = 0; k < t.nd; k++) ax[k] = t.nd - 1 - k;
        if (n > 1) { XTen w; uint32_t seen = 0; if (xq_vec(c, &a[1], &w)) return -1; if (w.n != t.nd) return x_no(c, VU_E_DATA, "the order needs %u dimensions", t.nd); for (uint32_t k = 0; k < t.nd; k++) { if (!(w.v[k] >= 0 && w.v[k] < t.nd) || seen >> (uint32_t)w.v[k] & 1) return x_no(c, VU_E_DATA, "every dimension must be there once, from 0"); ax[k] = (uint32_t)w.v[k]; seen |= 1u << ax[k]; } }
        for (uint32_t k = t.nd; k-- > 0;) { step[k] = m; m *= t.shape[k]; }
        for (uint32_t k = 0; k < t.nd; k++) shape[k] = t.shape[ax[k]];
        if (xq_new(c, t.nd, shape, t.im != NULL, &r)) return -1;
        for (uint64_t k = 0; k < r.n; k++) {
            r.v[k] = t.v[at]; if (t.im) r.im[k] = t.im[at];
            for (uint32_t d = t.nd; d-- > 0;) { at += step[ax[d]]; if (++pos[d] < shape[d]) break; at -= step[ax[d]] * shape[d]; pos[d] = 0; }
        }
        return xq_out(c, &r, o);
    }
    case XQ_GET: {                                                   /* one number, or what lies at the first places; from 0, -1 is the last */
        uint64_t at = 0, m = t.n;
        if (n - 1 > t.nd) return x_no(c, VU_E_DATA, "it has only %u dimensions", t.nd);
        for (uint32_t k = 0; k + 1 < n; k++) { if (xq_int(c, &a[k + 1], -(int64_t)t.shape[k], (int64_t)t.shape[k] - 1, &i)) return -1; m /= t.shape[k]; at += (uint64_t)(i < 0 ? i + t.shape[k] : i) * m; }
        if (xq_new(c, t.nd - (n - 1), t.shape + (n - 1), t.im != NULL, &r)) return -1;
        memcpy(r.v, t.v + at, (size_t)m * 8); if (t.im) memcpy(r.im, t.im + at, (size_t)m * 8);
        return xq_out(c, &r, o);
    }
    case XQ_SLICE: case XQ_CONCAT: default: {
        uint32_t ax; uint64_t in = 1, out = 1, lo = 0, line = 0, to = 0;
        if (!t.nd) return x_no(c, VU_E_DATA, "one number has no parts");
        memcpy(shape, t.shape, sizeof shape);
        if (how == XQ_SLICE) {                                       /* tensor, dimension, from, to (not with it) */
            int64_t end = INT64_MAX;
            if (xq_axis(c, &a[1], t.nd, &ax) || xq_int(c, &a[2], -4294967296LL, 4294967296LL, &i) || (n > 3 && a[3].t != XV_NULL && xq_int(c, &a[3], -4294967296LL, 4294967296LL, &end))) return -1;
            const int64_t s = t.shape[ax]; if (i < 0) i += s; if (end < 0) end += s; if (i < 0) i = 0; if (end > s) end = s; if (i > end) i = end;
            lo = (uint64_t)i; shape[ax] = (uint32_t)(end - i);
            for (uint32_t k = 0; k < t.nd; k++) { if (k < ax) out *= t.shape[k]; if (k > ax) in *= t.shape[k]; }
            if (xq_new(c, t.nd, shape, t.im != NULL, &r)) return -1;
            line = shape[ax] * in;
            for (uint64_t k = 0; line && k < out; k++) { memcpy(r.v + k * line, t.v + (k * s + lo) * in, (size_t)line * 8); if (t.im) memcpy(r.im + k * line, t.im + (k * s + lo) * in, (size_t)line * 8); }
            return xq_out(c, &r, o);
        }
        if (xv_long(&a[n - 1]) || n < 2) ax = 0; else if (xq_axis(c, &a[--n], t.nd, &ax)) return -1;      /* one after the other, and at the end the dimension, or the first */
        XTen *q = (XTen *)xm_get(c->mem, n * sizeof *q); if (!q) return x_big(c);
        q[0] = t; shape[ax] = 0; int z = 0;
        for (uint32_t k = 0; k < n; k++) {
            if (k && xq_in(c, &a[k], &q[k])) return -1;
            int same = q[k].nd == t.nd; for (uint32_t d = 0; same && d < t.nd; d++) same = d == ax || q[k].shape[d] == t.shape[d];
            if (!same) return x_no(c, VU_E_DATA, "the forms do not fit together");
            if (shape[ax] > UINT32_MAX - q[k].shape[ax]) return x_big(c);
            shape[ax] += q[k].shape[ax]; z |= q[k].im != NULL;
        }
        if (xq_new(c, t.nd, shape, z, &r)) return -1;
        for (uint32_t k = 0; k < ax; k++) out *= t.shape[k];
        for (uint64_t w = 0; w < out; w++) for (uint32_t k = 0; k < n; k++) { const uint64_t m = q[k].n / out; if (!m) continue; memcpy(r.v + to, q[k].v + w * m, (size_t)m * 8); if (q[k].im) memcpy(r.im + to, q[k].im + w * m, (size_t)m * 8); to += m; }
        return xq_out(c, &r, o);
    }
    }
}

/* ---------------------------------------------------------------- number by number, sums over a dimension */

enum { XQ_ADD, XQ_SUB, XQ_MUL, XQ_DIV, XQ_POW, XQ_LEAST, XQ_MOST };
static int xq_each(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* two of the same form; a dimension of 1, or one that is missing in front, is repeated */
    XTen x, y, r; uint32_t shape[XQ_DIMS]; (void)n;
    if (xq_in(c, a, &x) || xq_in(c, &a[1], &y)) return -1;
    const uint32_t nd = x.nd > y.nd ? x.nd : y.nd; uint64_t sx[XQ_DIMS], sy[XQ_DIMS], mx = 1, my = 1, i = 0, j = 0; uint32_t pos[XQ_DIMS] = {0};
    if ((x.im || y.im) && how > XQ_DIV) return x_no(c, VU_E_DATA, "complex numbers cannot be used here");
    for (uint32_t k = nd; k-- > 0;) {
        const uint32_t p = k + x.nd >= nd ? x.shape[k + x.nd - nd] : 1, q = k + y.nd >= nd ? y.shape[k + y.nd - nd] : 1;
        if (p != q && p != 1 && q != 1) return x_no(c, VU_E_DATA, "the forms do not fit together: %u and %u", p, q);
        shape[k] = p == 1 ? q : p; sx[k] = p == 1 ? 0 : mx; sy[k] = q == 1 ? 0 : my; mx *= p; my *= q;
    }
    if (xq_new(c, nd, shape, x.im || y.im, &r)) return -1;
    for (uint64_t k = 0; k < r.n; k++) {
        const double u = x.v[i], v = y.v[j];
        if (r.im) { const XsZ p = {u, x.im ? x.im[i] : 0}, q = {v, y.im ? y.im[j] : 0}, z = how == XQ_ADD ? (XsZ){p.re + q.re, p.im + q.im} : how == XQ_SUB ? (XsZ){p.re - q.re, p.im - q.im} : how == XQ_MUL ? xs_zmul(p, q) : xs_zdiv(p, q); r.v[k] = z.re; r.im[k] = z.im; }
        else r.v[k] = how == XQ_ADD ? u + v : how == XQ_SUB ? u - v : how == XQ_MUL ? u * v : how == XQ_DIV ? u / v : how == XQ_POW ? pow(u, v) : how == XQ_LEAST ? fmin(u, v) : fmax(u, v);
        for (uint32_t d = nd; d-- > 0;) { i += sx[d]; j += sy[d]; if (++pos[d] < shape[d]) break; i -= sx[d] * shape[d]; j -= sy[d] * shape[d]; pos[d] = 0; }
    }
    return xq_out(c, &r, o);
}
enum { XQ_SUM, XQ_MEAN, XQ_MAX, XQ_MIN, XQ_PROD, XQ_ARGMAX, XQ_ARGMIN, XQ_SOFTMAX, XQ_CUMSUM };
static int xq_reduce(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* over one dimension, or over all */
    XTen t, r; uint32_t ax = 0, shape[XQ_DIMS], nd = 0; uint64_t in = 1, out = 1, m; const int keep = how == XQ_SOFTMAX || how == XQ_CUMSUM;
    if (xq_real(c, a, &t)) return -1;
    if (n > 1 && a[1].t != XV_NULL) { if (!t.nd || xq_axis(c, &a[1], t.nd, &ax)) return c->code ? -1 : x_no(c, VU_E_DATA, "one number has no dimensions"); }
    else if (keep) { if (!t.nd) return x_no(c, VU_E_DATA, "a list was expected"); ax = t.nd - 1; }
    else { t.nd = 1; if (t.n > UINT32_MAX) return x_big(c); t.shape[0] = (uint32_t)t.n; }
    m = t.shape[ax];
    for (uint32_t k = 0; k < t.nd; k++) { if (k < ax) out *= t.shape[k]; if (k > ax) in *= t.shape[k]; if (k != ax) shape[nd++] = t.shape[k]; }
    if (!m && how != XQ_SUM && how != XQ_PROD && !keep) { *o = xv_null(); return 0; }
    if (keep ? xq_like(c, &t, &r) : xq_new(c, nd, shape, 0, &r)) return -1;
    for (uint64_t p = 0; p < out; p++) for (uint64_t q = 0; q < in; q++) {
        const double *v = t.v + p * m * in + q; double s = how == XQ_PROD ? 1 : 0; uint64_t best = 0;
        if (keep) {
            double *z = r.v + p * m * in + q, top = -INFINITY;
            if (how == XQ_CUMSUM) { for (uint64_t k = 0; k < m; k++) z[k * in] = s += v[k * in]; continue; }
            for (uint64_t k = 0; k < m; k++) if (v[k * in] > top) top = v[k * in];
            for (uint64_t k = 0; k < m; k++) s += z[k * in] = exp(v[k * in] - top);
            for (uint64_t k = 0; k < m; k++) z[k * in] /= s;
            continue;
        }
        if (how <= XQ_MEAN) for (uint64_t k = 0; k < m; k++) s += v[k * in]; else if (how == XQ_PROD) for (uint64_t k = 0; k < m; k++) s *= v[k * in];
        else for (uint64_t k = 1; k < m; k++) if (how == XQ_MAX || how == XQ_ARGMAX ? v[k * in] > v[best * in] : v[k * in] < v[best * in]) best = k;
        r.v[p * in + q] = how == XQ_MEAN ? s / (double)m : how == XQ_MAX || how == XQ_MIN ? v[best * in] : how == XQ_ARGMAX || how == XQ_ARGMIN ? (double)best : s;
    }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- products */

enum { XQ_DOT, XQ_CROSS, XQ_OUTER, XQ_COSINE, XQ_NORM, XQ_MATMUL };
/* r = x y; the rows of y are added up, so the inner loop runs over numbers that lie side by side */
static void xq_times(const double *x, const double *y, double *r, uint64_t n, uint64_t m, uint64_t w) {
    memset(r, 0, (size_t)(n * w) * 8);
    for (uint64_t b = 0; b < m; b += 64) for (uint64_t i = 0; i < n; i++) for (uint64_t k = b; k < m && k < b + 64; k++) { const double f = x[i * m + k], *q = y + k * w; double *z = r + i * w; if (f != 0) for (uint64_t j = 0; j < w; j++) z[j] += f * q[j]; }
}
static int xq_product(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen x, y, r; double s = 0, p = 0, q = 0, k = 2;
    if (how == XQ_NORM) {                                            /* of a vector, or of all numbers of a matrix (Frobenius); the second argument: which one, 0 the largest */
        if (xq_in(c, a, &x)) return -1;
        if (n > 1 && xl_float(c, &a[1], &k)) return -1;
        if (k < 0) return x_no(c, VU_E_DATA, "a norm is 0 (the largest), 1, 2 ..");
        for (uint64_t i = 0; i < x.n; i++) { const double v = x.im ? hypot(x.v[i], x.im[i]) : fabs(x.v[i]); if (k == 0) s = v > s ? v : s; else s += k == 2 ? v * v : k == 1 ? v : pow(v, k); }
        return xl_give(c, k == 0 || k == 1 ? s : k == 2 ? sqrt(s) : pow(s, 1 / k), o);
    }
    if (xq_real(c, a, &x) || xq_real(c, &a[1], &y)) return -1;
    if (how == XQ_MATMUL) {                                          /* matrix or vector, on both sides */
        if (!x.nd || !y.nd || x.nd > 2 || y.nd > 2) return x_no(c, VU_E_DATA, "two matrices were expected, or a matrix and a vector");
        const uint32_t rx = x.nd == 2 ? x.shape[0] : 1, m = x.shape[x.nd - 1], my = y.shape[0], w = y.nd == 2 ? y.shape[1] : 1; uint32_t shape[2], nd = 0;
        if (m != my) return x_no(c, VU_E_DATA, "%u columns do not go with %u rows", m, my);
        if ((double)rx * m * w > 1e11) return x_no(c, VU_E_LIMIT, "these matrices are too large for a command");
        if (x.nd == 2) shape[nd++] = rx;
        if (y.nd == 2) shape[nd++] = w;
        if (xq_new(c, nd, shape, 0, &r)) return -1;
        xq_times(x.v, y.v, r.v, rx, m, w); return xq_out(c, &r, o);
    }
    if (how == XQ_OUTER) { if (x.n > UINT32_MAX || y.n > UINT32_MAX || xq_mat(c, (uint32_t)x.n, (uint32_t)y.n, &r)) return -1; for (uint64_t i = 0; i < x.n; i++) for (uint64_t j = 0; j < y.n; j++) r.v[i * y.n + j] = x.v[i] * y.v[j]; return xq_out(c, &r, o); }
    if (x.n != y.n) return x_no(c, VU_E_DATA, "the vectors have %llu and %llu numbers", (unsigned long long)x.n, (unsigned long long)y.n);
    if (how == XQ_CROSS) { if (x.n != 3) return x_no(c, VU_E_DATA, "CROSS needs two vectors of 3 numbers"); if (xq_line(c, 3, 0, &r)) return -1; for (int i = 0; i < 3; i++) { const int u = (i + 1) % 3, v = (i + 2) % 3; r.v[i] = x.v[u] * y.v[v] - x.v[v] * y.v[u]; } return xq_out(c, &r, o); }
    for (uint64_t i = 0; i < x.n; i++) { s += x.v[i] * y.v[i]; p += x.v[i] * x.v[i]; q += y.v[i] * y.v[i]; }
    if (how == XQ_DOT) return xl_give(c, s, o);
    if (p == 0 || q == 0) { *o = xv_null(); return 0; }
    return xl_give(c, s / sqrt(p * q), o);
}

/* ---------------------------------------------------------------- matrices taken apart */

/* a = P^-1 L U in place; p: which row stands where; -> the sign of the order, 0: singular */
static int xq_lu(double *a, uint32_t n, uint32_t m, uint32_t *p) {
    int sign = 1, flat = 0;
    for (uint32_t i = 0; i < n; i++) p[i] = i;
    for (uint32_t k = 0; k < n && k < m; k++) {
        uint32_t b = k; for (uint32_t i = k + 1; i < n; i++) if (fabs(a[(uint64_t)i * m + k]) > fabs(a[(uint64_t)b * m + k])) b = i;
        double *u = a + (uint64_t)k * m;
        if (b != k) { double *w = a + (uint64_t)b * m; for (uint32_t j = 0; j < m; j++) { const double z = u[j]; u[j] = w[j]; w[j] = z; } const uint32_t z = p[k]; p[k] = p[b]; p[b] = z; sign = -sign; }
        if (u[k] == 0) { flat = 1; continue; }
        for (uint32_t i = k + 1; i < n; i++) { double *w = a + (uint64_t)i * m; const double f = w[k] /= u[k]; if (f != 0) for (uint32_t j = k + 1; j < m; j++) w[j] -= f * u[j]; }
    }
    return flat ? 0 : sign;
}
/* the singular values of a (n x m, n >= m) by turning pairs of columns until all stand upright: a becomes U S, v (m x m) V. Rows of at and v are the columns, so that they lie side by side */
static void xq_turn(double *at, double *vt, uint32_t n, uint32_t m) {
    for (int round = 0, moved = 1; moved && round < 60; round++) {
        moved = 0;
        for (uint32_t i = 0; i + 1 < m; i++) for (uint32_t j = i + 1; j < m; j++) {
            double *x = at + (uint64_t)i * n, *y = at + (uint64_t)j * n, p = 0, q = 0, s = 0;
            for (uint32_t k = 0; k < n; k++) { p += x[k] * x[k]; q += y[k] * y[k]; s += x[k] * y[k]; }
            if (fabs(s) <= 1e-15 * sqrt(p * q) || s == 0) continue;
            moved = 1;
            const double z = (q - p) / (2 * s), t = (z >= 0 ? 1 : -1) / (fabs(z) + sqrt(1 + z * z)), co = 1 / sqrt(1 + t * t), si = co * t;
            for (uint32_t k = 0; k < n; k++) { const double u = x[k]; x[k] = co * u - si * y[k]; y[k] = si * u + co * y[k]; }
            x = vt + (uint64_t)i * m; y = vt + (uint64_t)j * m;
            for (uint32_t k = 0; k < m; k++) { const double u = x[k]; x[k] = co * u - si * y[k]; y[k] = si * u + co * y[k]; }
        }
    }
}
/* t = U S Vt; k = min(rows, columns); u: rows x k, s: k from the largest, vt: k x columns */
static int xq_svd(XCtx *c, const XTen *t, XTen *u, XTen *s, XTen *vt) {
    const uint32_t R = t->shape[0], C = t->shape[1], wide = C > R, n = wide ? C : R, m = wide ? R : C; XTen a, v;
    if (n > XQ_SIDE) return x_no(c, VU_E_LIMIT, "at most %d rows and columns here", XQ_SIDE);
    if (xq_mat(c, m, n, &a) || xq_mat(c, m, m, &v) || xq_line(c, m, 0, s) || xq_mat(c, R, m, u) || xq_mat(c, m, C, vt)) return -1;
    for (uint32_t i = 0; i < m; i++) { v.v[(uint64_t)i * m + i] = 1; for (uint32_t k = 0; k < n; k++) a.v[(uint64_t)i * n + k] = wide ? t->v[(uint64_t)i * C + k] : t->v[(uint64_t)k * C + i]; }
    xq_turn(a.v, v.v, n, m);
    uint32_t *by = (uint32_t *)xm_get(c->mem, (uint64_t)m * 4 + 4); if (!by) return x_big(c);
    double top = 0;
    for (uint32_t i = 0; i < m; i++) { double z = 0; for (uint32_t k = 0; k < n; k++) z += a.v[(uint64_t)i * n + k] * a.v[(uint64_t)i * n + k]; s->v[i] = sqrt(z); if (s->v[i] > top) top = s->v[i]; by[i] = i; }
    for (uint32_t i = 1; i < m; i++) for (uint32_t j = i; j && s->v[by[j]] > s->v[by[j - 1]]; j--) { const uint32_t z = by[j]; by[j] = by[j - 1]; by[j - 1] = z; }
    double *sv = (double *)xm_get(c->mem, (uint64_t)m * 8 + 8); if (!sv) return x_big(c);
    memcpy(sv, s->v, (size_t)m * 8);
    for (uint32_t i = 0; i < m; i++) {
        const uint32_t q = by[i]; double *l = a.v + (uint64_t)q * n; const double *r = v.v + (uint64_t)q * m;
        s->v[i] = sv[q];
        if (sv[q] > top * 1e-300 && sv[q] > 0) for (uint32_t k = 0; k < n; k++) l[k] /= sv[q];
        if (sv[q] <= top * n * 2.3e-16) {                            /* nothing says where this one points: any direction upright to those before it */
            if (sv[q] <= top * n * 2.3e-16 && top == 0) s->v[i] = 0;
            for (uint32_t e = 0; e < n; e++) {
                memset(l, 0, (size_t)n * 8); l[e] = 1;
                for (int twice = 0; twice < 2; twice++) for (uint32_t j = 0; j < i; j++) { const double *b = a.v + (uint64_t)by[j] * n; double d = 0; for (uint32_t k = 0; k < n; k++) d += b[k] * l[k]; for (uint32_t k = 0; k < n; k++) l[k] -= d * b[k]; }
                double z = 0; for (uint32_t k = 0; k < n; k++) z += l[k] * l[k];
                if (z > 1e-2 / n) { z = sqrt(z); for (uint32_t k = 0; k < n; k++) l[k] /= z; break; }
            }
        }
        if (wide) { for (uint32_t k = 0; k < R; k++) u->v[(uint64_t)k * m + i] = r[k]; memcpy(vt->v + (uint64_t)i * C, l, (size_t)C * 8); }
        else { for (uint32_t k = 0; k < R; k++) u->v[(uint64_t)k * m + i] = l[k]; memcpy(vt->v + (uint64_t)i * C, r, (size_t)C * 8); }
    }
    return 0;
}
/* the eigenvalues, from the smallest, and vectors (the columns of v) of a symmetric matrix, by turns */
static void xq_symmetric(double *a, double *v, uint32_t n) {
    for (int round = 0; round < 60; round++) {
        double off = 0, all = 0;
        for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < n; j++) { const double z = a[(uint64_t)i * n + j]; all += z * z; if (i != j) off += z * z; }
        if (off <= 1e-32 * all) break;
        for (uint32_t p = 0; p + 1 < n; p++) for (uint32_t q = p + 1; q < n; q++) {
            const double g = a[(uint64_t)p * n + q]; if (g == 0) continue;
            const double z = (a[(uint64_t)q * n + q] - a[(uint64_t)p * n + p]) / (2 * g), t = (z >= 0 ? 1 : -1) / (fabs(z) + sqrt(1 + z * z)), co = 1 / sqrt(1 + t * t), si = co * t;
            double *x = a + (uint64_t)p * n, *y = a + (uint64_t)q * n;
            for (uint32_t k = 0; k < n; k++) { const double u = x[k]; x[k] = co * u - si * y[k]; y[k] = si * u + co * y[k]; }
            for (uint32_t k = 0; k < n; k++) { double *w = a + (uint64_t)k * n; const double u = w[p]; w[p] = co * u - si * w[q]; w[q] = si * u + co * w[q]; }
            a[(uint64_t)p * n + q] = a[(uint64_t)q * n + p] = 0;
            for (uint32_t k = 0; k < n; k++) { double *w = v + (uint64_t)k * n; const double u = w[p]; w[p] = co * u - si * w[q]; w[q] = si * u + co * w[q]; }
        }
    }
}
/* any square matrix: h (n x n) is made triangular in steps with a shift, q takes part: h_before = q h q*. -> 0, or -1 when it does not get there */
static int xq_schur(XsZ *h, XsZ *q, uint32_t n) {
#define H(i, j) h[(uint64_t)(i) * n + (j)]
#define Q(i, j) q[(uint64_t)(i) * n + (j)]
    for (uint32_t k = 0; k + 2 < n; k++) for (uint32_t i = n - 1; i > k + 1; i--) {      /* zeros below the line under the diagonal */
        const XsZ a = H(i - 1, k), b = H(i, k); const double r = sqrt(a.re * a.re + a.im * a.im + b.re * b.re + b.im * b.im);
        if (b.re == 0 && b.im == 0) continue;
        const XsZ co = {a.re / r, a.im / r}, si = {b.re / r, b.im / r}, cc = {co.re, -co.im}, sc = {si.re, -si.im};
        for (uint32_t j = k; j < n; j++) { const XsZ x = H(i - 1, j), y = H(i, j), u = xs_zmul(cc, x), v = xs_zmul(sc, y), w = xs_zmul(co, y), z = xs_zmul(si, x); H(i - 1, j) = (XsZ){u.re + v.re, u.im + v.im}; H(i, j) = (XsZ){w.re - z.re, w.im - z.im}; }
        for (uint32_t j = 0; j < n; j++) { const XsZ x = H(j, i - 1), y = H(j, i), u = xs_zmul(co, x), v = xs_zmul(si, y), w = xs_zmul(cc, y), z = xs_zmul(sc, x); H(j, i - 1) = (XsZ){u.re + v.re, u.im + v.im}; H(j, i) = (XsZ){w.re - z.re, w.im - z.im}; }
        for (uint32_t j = 0; j < n; j++) { const XsZ x = Q(j, i - 1), y = Q(j, i), u = xs_zmul(co, x), v = xs_zmul(si, y), w = xs_zmul(cc, y), z = xs_zmul(sc, x); Q(j, i - 1) = (XsZ){u.re + v.re, u.im + v.im}; Q(j, i) = (XsZ){w.re - z.re, w.im - z.im}; }
        H(i, k) = (XsZ){0, 0};
    }
    double all = 0; for (uint64_t k = 0; k < (uint64_t)n * n; k++) all += h[k].re * h[k].re + h[k].im * h[k].im;
    all = sqrt(all);
    for (uint32_t hi = n - 1, turns = 0; hi > 0;) {
        uint32_t lo = hi;
        for (; lo > 0; lo--) { double s = hypot(H(lo, lo).re, H(lo, lo).im) + hypot(H(lo - 1, lo - 1).re, H(lo - 1, lo - 1).im); if (s == 0) s = all; if (hypot(H(lo, lo - 1).re, H(lo, lo - 1).im) <= 2.3e-16 * s) { H(lo, lo - 1) = (XsZ){0, 0}; break; } }
        if (lo == hi) { hi--; turns = 0; continue; }
        if (++turns > 300) return -1;
        /* the shift: that eigenvalue of the last 2 x 2 that is nearer to the corner; now and then another one, against circles */
        const XsZ a = H(hi - 1, hi - 1), b = H(hi - 1, hi), g = H(hi, hi - 1), d = H(hi, hi), hf = {(a.re - d.re) / 2, (a.im - d.im) / 2}, bg = xs_zmul(b, g), h2 = xs_zmul(hf, hf); XsZ rt = {h2.re + bg.re, h2.im + bg.im}, mu;
        rt = rt.re == 0 && rt.im == 0 ? rt : xs_zpow(rt, 0.5);
        if (hf.re * rt.re + hf.im * rt.im < 0) rt = (XsZ){-rt.re, -rt.im};
        const XsZ dn = {hf.re + rt.re, hf.im + rt.im}; mu = d;
        if (dn.re != 0 || dn.im != 0) { const XsZ z = xs_zdiv(bg, dn); mu = (XsZ){d.re - z.re, d.im - z.im}; }
        if (turns % 11 == 10) mu = (XsZ){d.re + hypot(g.re, g.im), d.im};
        for (uint32_t i = lo; i <= hi; i++) { H(i, i).re -= mu.re; H(i, i).im -= mu.im; }
        XsZ *rot = (XsZ *)malloc((size_t)(hi - lo) * 2 * sizeof *rot); if (!rot) return -1;
        for (uint32_t i = lo; i < hi; i++) {
            const XsZ x = H(i, i), y = H(i + 1, i); const double r = sqrt(x.re * x.re + x.im * x.im + y.re * y.re + y.im * y.im); XsZ co = {1, 0}, si = {0, 0};
            if (r > 0) { co = (XsZ){x.re / r, x.im / r}; si = (XsZ){y.re / r, y.im / r}; }
            rot[2 * (i - lo)] = co; rot[2 * (i - lo) + 1] = si; const XsZ cc = {co.re, -co.im}, sc = {si.re, -si.im};
            for (uint32_t j = i; j < n; j++) { const XsZ p = H(i, j), s = H(i + 1, j), u = xs_zmul(cc, p), v = xs_zmul(sc, s), w = xs_zmul(co, s), z = xs_zmul(si, p); H(i, j) = (XsZ){u.re + v.re, u.im + v.im}; H(i + 1, j) = (XsZ){w.re - z.re, w.im - z.im}; }
        }
        for (uint32_t i = lo; i < hi; i++) {
            const XsZ co = rot[2 * (i - lo)], si = rot[2 * (i - lo) + 1], cc = {co.re, -co.im}, sc = {si.re, -si.im};
            for (uint32_t j = 0; j <= (i + 1 < hi ? i + 1 : hi); j++) { const XsZ x = H(j, i), y = H(j, i + 1), u = xs_zmul(co, x), v = xs_zmul(si, y), w = xs_zmul(cc, y), z = xs_zmul(sc, x); H(j, i) = (XsZ){u.re + v.re, u.im + v.im}; H(j, i + 1) = (XsZ){w.re - z.re, w.im - z.im}; }
            for (uint32_t j = 0; j < n; j++) { const XsZ x = Q(j, i), y = Q(j, i + 1), u = xs_zmul(co, x), v = xs_zmul(si, y), w = xs_zmul(cc, y), z = xs_zmul(sc, x); Q(j, i) = (XsZ){u.re + v.re, u.im + v.im}; Q(j, i + 1) = (XsZ){w.re - z.re, w.im - z.im}; }
        }
        free(rot);
        for (uint32_t i = lo; i <= hi; i++) { H(i, i).re += mu.re; H(i, i).im += mu.im; }
    }
    return 0;
}
static int xq_eig(XCtx *c, const XTen *t, XTen *val, XTen *vec) {
    const uint32_t n = t->shape[0]; int same = 1; double top = 0; XTen a, v;
    for (uint64_t k = 0; k < t->n; k++) { if (!isfinite(t->v[k])) return x_no(c, VU_E_DATA, "the matrix has gaps"); if (fabs(t->v[k]) > top) top = fabs(t->v[k]); }
    for (uint32_t i = 0; same && i < n; i++) for (uint32_t j = 0; j < i; j++) if (fabs(t->v[(uint64_t)i * n + j] - t->v[(uint64_t)j * n + i]) > 1e-14 * top) { same = 0; break; }
    uint32_t *by = (uint32_t *)xm_get(c->mem, (uint64_t)n * 4 + 4); if (!by) return x_big(c);
    for (uint32_t i = 0; i < n; i++) by[i] = i;
    if (same) {
        if (xq_mat(c, n, n, &a) || xq_mat(c, n, n, &v) || xq_line(c, n, 0, val) || xq_mat(c, n, n, vec)) return -1;
        memcpy(a.v, t->v, (size_t)t->n * 8); for (uint32_t i = 0; i < n; i++) v.v[(uint64_t)i * n + i] = 1;
        xq_symmetric(a.v, v.v, n);
        for (uint32_t i = 1; i < n; i++) for (uint32_t j = i; j && a.v[(uint64_t)by[j] * n + by[j]] < a.v[(uint64_t)by[j - 1] * n + by[j - 1]]; j--) { const uint32_t z = by[j]; by[j] = by[j - 1]; by[j - 1] = z; }
        for (uint32_t i = 0; i < n; i++) { val->v[i] = a.v[(uint64_t)by[i] * n + by[i]]; for (uint32_t k = 0; k < n; k++) vec->v[(uint64_t)k * n + i] = v.v[(uint64_t)k * n + by[i]]; }
        return 0;
    }
    XsZ *h = (XsZ *)xm_get(c->mem, t->n * sizeof *h), *q = (XsZ *)xm_get(c->mem, t->n * sizeof *q), *x = (XsZ *)xm_get(c->mem, (uint64_t)n * sizeof *x); if (!h || !q || !x) return x_big(c);
    for (uint64_t k = 0; k < t->n; k++) { h[k] = (XsZ){t->v[k], 0}; q[k] = (XsZ){k % (n + 1) == 0, 0}; }
    if (xq_schur(h, q, n)) return x_no(c, VU_E_DATA, "the eigenvalues of this matrix could not be found");
    if (xq_line(c, n, 1, val)) return -1;
    { const uint32_t s[2] = {n, n}; if (xq_new(c, 2, s, 1, vec)) return -1; }
    int real = 1;
    for (uint32_t k = 0; k < n; k++) {
        const XsZ l = H(k, k); double norm = 0; uint32_t big = 0; val->v[k] = l.re; val->im[k] = fabs(l.im) <= 1e-13 * top * n ? 0 : l.im; if (val->im[k] != 0) real = 0;
        x[k] = (XsZ){1, 0};
        for (uint32_t i = k; i-- > 0;) { XsZ s = {0, 0}; for (uint32_t j = i + 1; j <= k; j++) { const XsZ z = xs_zmul(H(i, j), x[j]); s.re -= z.re; s.im -= z.im; } XsZ d = {H(i, i).re - l.re, H(i, i).im - l.im}; if (hypot(d.re, d.im) < 2.3e-16 * top) d = (XsZ){2.3e-16 * top, 0}; x[i] = xs_zdiv(s, d); }
        for (uint32_t i = 0; i < n; i++) { XsZ s = {0, 0}; for (uint32_t j = 0; j <= k; j++) { const XsZ z = xs_zmul(Q(i, j), x[j]); s.re += z.re; s.im += z.im; } vec->v[(uint64_t)i * n + k] = s.re; vec->im[(uint64_t)i * n + k] = s.im; norm += s.re * s.re + s.im * s.im; }
        for (uint32_t i = 1; i < n; i++) if (hypot(vec->v[(uint64_t)i * n + k], vec->im[(uint64_t)i * n + k]) > (1 + 1e-9) * hypot(vec->v[(uint64_t)big * n + k], vec->im[(uint64_t)big * n + k])) big = i;
        const XsZ w = {vec->v[(uint64_t)big * n + k], vec->im[(uint64_t)big * n + k]}; const double m = hypot(w.re, w.im), len = sqrt(norm); const XsZ turn = {w.re / m / len, -w.im / m / len};      /* length 1, the largest part real and above 0 */
        for (uint32_t i = 0; i < n; i++) { const XsZ z = xs_zmul((XsZ){vec->v[(uint64_t)i * n + k], vec->im[(uint64_t)i * n + k]}, turn); vec->v[(uint64_t)i * n + k] = z.re; vec->im[(uint64_t)i * n + k] = fabs(z.im) < 1e-15 ? 0 : z.im; }
    }
    if (real) val->im = vec->im = NULL;
    return 0;
}
#undef H
#undef Q
/* t = q r by mirrors; q: n x k, r: k x m, the diagonal of r as it comes */
static int xq_qr(XCtx *c, const XTen *t, XTen *q, XTen *r) {
    const uint32_t n = t->shape[0], m = t->shape[1], k = n < m ? n : m; XTen a, w;
    if (n > XQ_SIDE || m > XQ_SIDE) return x_no(c, VU_E_LIMIT, "at most %d rows and columns here", XQ_SIDE);
    if (xq_mat(c, n, m, &a) || xq_mat(c, k, n, &w) || xq_mat(c, n, k, q) || xq_mat(c, k, m, r)) return -1;
    memcpy(a.v, t->v, (size_t)t->n * 8);
    double *s = (double *)xm_get(c->mem, ((uint64_t)(m > n ? m : n) + 1) * 8); if (!s) return x_big(c);
    for (uint32_t j = 0; j < k; j++) {
        double *v = w.v + (uint64_t)j * n, z = 0, y = 0;
        for (uint32_t i = j; i < n; i++) { v[i] = a.v[(uint64_t)i * m + j]; z += v[i] * v[i]; }
        z = sqrt(z); if (z == 0) continue;
        v[j] += v[j] >= 0 ? z : -z;
        for (uint32_t i = j; i < n; i++) y += v[i] * v[i];
        for (uint32_t i = j; i < n; i++) v[i] /= sqrt(y);
        memset(s, 0, (size_t)m * 8);
        for (uint32_t i = j; i < n; i++) for (uint32_t l = j; l < m; l++) s[l] += v[i] * a.v[(uint64_t)i * m + l];
        for (uint32_t i = j; i < n; i++) for (uint32_t l = j; l < m; l++) a.v[(uint64_t)i * m + l] -= 2 * v[i] * s[l];
    }
    for (uint32_t i = 0; i < k; i++) { q->v[(uint64_t)i * k + i] = 1; for (uint32_t j = i; j < m; j++) r->v[(uint64_t)i * m + j] = a.v[(uint64_t)i * m + j]; }
    for (uint32_t j = k; j-- > 0;) {
        const double *v = w.v + (uint64_t)j * n; memset(s, 0, (size_t)k * 8);
        for (uint32_t i = j; i < n; i++) for (uint32_t l = 0; l < k; l++) s[l] += v[i] * q->v[(uint64_t)i * k + l];
        for (uint32_t i = j; i < n; i++) for (uint32_t l = 0; l < k; l++) q->v[(uint64_t)i * k + l] -= 2 * v[i] * s[l];
    }
    return 0;
}
enum { XQ_TRACE, XQ_RANK, XQ_DET, XQ_INV, XQ_PINV, XQ_SOLVE, XQ_EIG, XQ_SVD, XQ_QR, XQ_CHOL, XQ_LU, XQ_DIAG, XQ_COND };
static int xq_apart(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const qr[] = {"q", "r"}, *const svd[] = {"u", "s", "vt"}, *const lu[] = {"p", "l", "u"}, *const eig[] = {"values", "vectors"};
    XTen t, p[3], b, r; double z = 1; (void)n;
    if (how == XQ_DIAG) {                                            /* of a matrix its diagonal, of a vector the matrix with it */
        if (xq_real(c, a, &t)) return -1;
        if (t.nd == 1) { if (t.n > 65535 || xq_mat(c, (uint32_t)t.n, (uint32_t)t.n, &r)) return c->code ? -1 : x_big(c); for (uint64_t k = 0; k < t.n; k++) r.v[k * t.n + k] = t.v[k]; return xq_out(c, &r, o); }
        if (t.nd != 2) return x_no(c, VU_E_DATA, "a vector or a matrix was expected");
        const uint32_t k = t.shape[0] < t.shape[1] ? t.shape[0] : t.shape[1]; if (xq_line(c, k, 0, &r)) return -1; for (uint32_t i = 0; i < k; i++) r.v[i] = t.v[(uint64_t)i * t.shape[1] + i]; return xq_out(c, &r, o);
    }
    if (how == XQ_RANK || how == XQ_PINV || how == XQ_SVD || how == XQ_QR || how == XQ_LU || how == XQ_SOLVE || how == XQ_COND ? xq_two(c, a, &t) : xq_square(c, a, &t)) return -1;
    const uint32_t N = t.shape[0], M = t.shape[1];
    for (uint64_t k = 0; k < t.n; k++) if (!isfinite(t.v[k])) return x_no(c, VU_E_DATA, "the matrix has gaps");
    if (N > XQ_SIDE || M > XQ_SIDE) return x_no(c, VU_E_LIMIT, "at most %d rows and columns here", XQ_SIDE);
    uint32_t *at = (uint32_t *)xm_get(c->mem, (uint64_t)N * 4 + 4); if (!at) return x_big(c);
    switch (how) {
    case XQ_TRACE: z = 0; for (uint32_t k = 0; k < N; k++) z += t.v[(uint64_t)k * N + k]; return xl_give(c, z, o);
    case XQ_DET: z = xq_lu(t.v, N, N, at); for (uint32_t k = 0; z != 0 && k < N; k++) z *= t.v[(uint64_t)k * N + k]; return xl_give(c, z, o);
    case XQ_LU: {
        const uint32_t k = N < M ? N : M; if (xq_mat(c, N, N, &p[0]) || xq_mat(c, N, k, &p[1]) || xq_mat(c, k, M, &p[2])) return -1;
        xq_lu(t.v, N, M, at);
        for (uint32_t i = 0; i < N; i++) { p[0].v[(uint64_t)at[i] * N + i] = 1; for (uint32_t j = 0; j < M; j++) { const double v = t.v[(uint64_t)i * M + j]; if (j < i) { if (j < k) p[1].v[(uint64_t)i * k + j] = v; } else if (i < k) p[2].v[(uint64_t)i * M + j] = v; } if (i < k) p[1].v[(uint64_t)i * k + i] = 1; }
        return xq_parts(c, lu, p, 3, o);                             /* the matrix is p l u */
    }
    case XQ_CHOL:                                                    /* l with the matrix = l l' */
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < N; j++) {
            const double s = t.v[(uint64_t)i * N + j]; if (j <= i) continue;
            if (fabs(s - t.v[(uint64_t)j * N + i]) > 1e-9 * fabs(s) + 1e-300) return x_no(c, VU_E_DATA, "CHOLESKY needs a symmetric matrix");
            t.v[(uint64_t)i * N + j] = 0;
        }
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j <= i; j++) { double s = t.v[(uint64_t)i * N + j]; for (uint32_t k = 0; k < j; k++) s -= t.v[(uint64_t)i * N + k] * t.v[(uint64_t)j * N + k]; if (i == j) { if (!(s > 0)) return x_no(c, VU_E_DATA, "the matrix is not positive definite"); t.v[(uint64_t)i * N + i] = sqrt(s); } else t.v[(uint64_t)i * N + j] = s / t.v[(uint64_t)j * N + j]; }
        return xq_out(c, &t, o);
    case XQ_QR:
        if (xq_qr(c, &t, &p[0], &p[1])) return -1;
        return xq_parts(c, qr, p, 2, o);
    case XQ_EIG:
        if (xq_eig(c, &t, &p[0], &p[1])) return -1;
        return xq_parts(c, eig, p, 2, o);
    case XQ_SVD: case XQ_RANK: case XQ_PINV: case XQ_COND: {
        if (xq_svd(c, &t, &p[0], &p[1], &p[2])) return -1;
        if (how == XQ_SVD) return xq_parts(c, svd, p, 3, o);
        const uint32_t k = (uint32_t)p[1].n; const double least = p[1].v[0] * (N > M ? N : M) * 2.220446049250313e-16; uint32_t rank = 0;
        while (rank < k && p[1].v[rank] > least) rank++;
        if (how == XQ_RANK) { *o = xv_int(rank); return 0; }
        if (how == XQ_COND) { if (rank < k) { *o = xv_null(); return 0; } return xl_give(c, p[1].v[0] / p[1].v[k - 1], o); }
        if (xq_mat(c, M, N, &r)) return -1;
        for (uint32_t q = 0; q < rank; q++) for (uint32_t i = 0; i < M; i++) { const double f = p[2].v[(uint64_t)q * M + i] / p[1].v[q]; for (uint32_t j = 0; j < N; j++) r.v[(uint64_t)i * N + j] += f * p[0].v[(uint64_t)j * k + q]; }
        return xq_out(c, &r, o);
    }
    case XQ_INV: case XQ_SOLVE: default: {
        uint32_t w = N; int flat = 1;
        if (how == XQ_INV) { if (xq_mat(c, N, N, &b)) return -1; for (uint32_t i = 0; i < N; i++) b.v[(uint64_t)i * N + i] = 1; }
        else { if (xq_real(c, &a[1], &b)) return -1; if (!b.nd || b.nd > 2 || b.shape[0] != N) return x_no(c, VU_E_DATA, "the right side needs %u rows", N); w = b.nd == 2 ? b.shape[1] : 1; flat = b.nd; }
        if (N != M) {                                                /* more or fewer equations than unknowns: the nearest answer */
            if (N < M || xq_qr(c, &t, &p[0], &p[1])) return c->code ? -1 : x_no(c, VU_E_DATA, "there are fewer equations than unknowns");
            XTen y; if (xq_mat(c, M, w, &y)) return -1;
            for (uint32_t i = 0; i < N; i++) for (uint32_t k = 0; k < M; k++) for (uint32_t j = 0; j < w; j++) y.v[(uint64_t)k * w + j] += p[0].v[(uint64_t)i * M + k] * b.v[(uint64_t)i * w + j];
            for (uint32_t i = M; i-- > 0;) { const double d = p[1].v[(uint64_t)i * M + i]; if (fabs(d) <= 1e-13 * fabs(p[1].v[0])) return x_no(c, VU_E_DATA, "the matrix is singular"); for (uint32_t j = 0; j < w; j++) { double s = y.v[(uint64_t)i * w + j]; for (uint32_t k = i + 1; k < M; k++) s -= p[1].v[(uint64_t)i * M + k] * y.v[(uint64_t)k * w + j]; y.v[(uint64_t)i * w + j] = s / d; } }
            if (flat == 1) y.nd = 1;
            return xq_out(c, &y, o);
        }
        if (xq_mat(c, N, w, &r)) return -1;
        double top = 0; for (uint64_t k = 0; k < t.n; k++) if (fabs(t.v[k]) > top) top = fabs(t.v[k]);
        if (!xq_lu(t.v, N, N, at)) return x_no(c, VU_E_DATA, "the matrix is singular");
        for (uint32_t i = 0; i < N; i++) if (fabs(t.v[(uint64_t)i * N + i]) <= 1e-15 * top * N) return x_no(c, VU_E_DATA, "the matrix is singular");
        for (uint32_t i = 0; i < N; i++) { double *y = r.v + (uint64_t)i * w; memcpy(y, b.v + (uint64_t)at[i] * w, (size_t)w * 8); for (uint32_t k = 0; k < i; k++) { const double f = t.v[(uint64_t)i * N + k], *q = r.v + (uint64_t)k * w; if (f != 0) for (uint32_t j = 0; j < w; j++) y[j] -= f * q[j]; } }
        for (uint32_t i = N; i-- > 0;) { double *y = r.v + (uint64_t)i * w; for (uint32_t k = i + 1; k < N; k++) { const double f = t.v[(uint64_t)i * N + k], *q = r.v + (uint64_t)k * w; if (f != 0) for (uint32_t j = 0; j < w; j++) y[j] -= f * q[j]; } for (uint32_t j = 0; j < w; j++) y[j] /= t.v[(uint64_t)i * N + i]; }
        if (how == XQ_SOLVE && flat == 1) { r.nd = 1; }
        return xq_out(c, &r, o);
    }
    }
}

/* ---------------------------------------------------------------- Fourier transforms */

/* n: a power of two. back 1: the other way, without dividing by n */
static void xq_fft2(double *re, double *im, uint64_t n, int back) {
    for (uint64_t i = 1, j = 0; i < n; i++) { uint64_t b = n >> 1; for (; j & b; b >>= 1) j ^= b; j ^= b; if (i < j) { double z = re[i]; re[i] = re[j]; re[j] = z; z = im[i]; im[i] = im[j]; im[j] = z; } }
    double *w = n > 1 ? (double *)edit_xmalloc((size_t)n * 8) : NULL;      /* n / 2 angles, each worked out by itself: exact to the last places */
    for (uint64_t k = 0; k < n / 2; k++) { const double t = 6.283185307179586477 * (double)k / (double)n; w[2 * k] = cos(t); w[2 * k + 1] = back ? sin(t) : -sin(t); }
    for (uint64_t len = 2; len <= n; len *= 2) for (uint64_t a = 0, h = len / 2, s = n / len; a < n; a += len) for (uint64_t k = 0; k < h; k++) {
        const double c = w[2 * k * s], d = w[2 * k * s + 1], x = re[a + k + h], y = im[a + k + h], p = x * c - y * d, q = x * d + y * c, u = re[a + k], v = im[a + k];
        re[a + k] = u + p; im[a + k] = v + q; re[a + k + h] = u - p; im[a + k + h] = v - q;
    }
    free(w);
}
/* any n; other lengths through a convolution (Bluestein). back 1: with the division by n */
static void xq_fft(double *re, double *im, uint64_t n, int back) {
    if (n < 2) return;
    if (!(n & (n - 1))) xq_fft2(re, im, n, back);
    else {
        uint64_t m = 1; while (m < 2 * n - 1) m *= 2;
        double *b = (double *)calloc((size_t)m * 4 + 2 * (size_t)n, 8), *ar = b, *ai, *br, *bi, *wr, *wi; if (!b) { edit_xmalloc(SIZE_MAX / 2); return; }
        ai = ar + m; br = ai + m; bi = br + m; wr = bi + m; wi = wr + n;
        for (uint64_t k = 0; k < n; k++) { const double t = 3.14159265358979323846 * (double)((unsigned __int128)k * k % (2 * n)) / (double)n; wr[k] = cos(t); wi[k] = back ? sin(t) : -sin(t); ar[k] = re[k] * wr[k] - im[k] * wi[k]; ai[k] = re[k] * wi[k] + im[k] * wr[k]; }
        br[0] = wr[0]; bi[0] = -wi[0]; for (uint64_t k = 1; k < n; k++) { br[k] = br[m - k] = wr[k]; bi[k] = bi[m - k] = -wi[k]; }
        xq_fft2(ar, ai, m, 0); xq_fft2(br, bi, m, 0);
        for (uint64_t k = 0; k < m; k++) { const double x = ar[k] * br[k] - ai[k] * bi[k]; ai[k] = ar[k] * bi[k] + ai[k] * br[k]; ar[k] = x; }
        xq_fft2(ar, ai, m, 1);
        for (uint64_t k = 0; k < n; k++) { const double x = ar[k] / (double)m, y = ai[k] / (double)m; re[k] = x * wr[k] - y * wi[k]; im[k] = x * wi[k] + y * wr[k]; }
        free(b);
    }
    if (back) for (uint64_t k = 0; k < n; k++) { re[k] /= (double)n; im[k] /= (double)n; }
}
/* the smallest numbers next to the others are what rounding has left */
static void xq_calm(XTen *t) { double top = 0; for (uint64_t k = 0; k < t->n; k++) { const double z = fmax(fabs(t->v[k]), t->im ? fabs(t->im[k]) : 0); if (z > top) top = z; } top *= 1e-15; for (uint64_t k = 0; k < t->n; k++) { if (fabs(t->v[k]) < top) t->v[k] = 0; if (t->im && fabs(t->im[k]) < top) t->im[k] = 0; } }
static int xq_waves(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 0 fft, 1 ifft, 2 convolve (all of it), 3 the strength of every frequency (half of them), of real numbers */
    XTen t, u, r;
    if (xq_in(c, a, &t)) return -1;
    if (t.nd != 1) return x_no(c, VU_E_DATA, "a vector was expected, this has %u dimensions", t.nd);
    if (how == 2) {
        (void)n; if (xq_in(c, &a[1], &u)) return -1;
        if (u.nd != 1 || !t.n || !u.n) return x_no(c, VU_E_DATA, "two vectors were expected");
        const uint64_t all = t.n + u.n - 1; const int z = t.im || u.im;
        if (xq_line(c, all, z, &r)) return -1;
        if (!z && (t.n < 64 || u.n < 64)) { for (uint64_t i = 0; i < t.n; i++) for (uint64_t j = 0; j < u.n; j++) r.v[i + j] += t.v[i] * u.v[j]; return xq_out(c, &r, o); }
        uint64_t m = 1; while (m < all) m *= 2;
        double *b = (double *)xm_get(c->mem, m * 32); if (!b) return x_big(c);
        memset(b, 0, (size_t)m * 32);
        double *ar = b, *ai = b + m, *br = ai + m, *bi = br + m;
        memcpy(ar, t.v, (size_t)t.n * 8); memcpy(br, u.v, (size_t)u.n * 8); if (t.im) memcpy(ai, t.im, (size_t)t.n * 8); if (u.im) memcpy(bi, u.im, (size_t)u.n * 8);
        xq_fft2(ar, ai, m, 0); xq_fft2(br, bi, m, 0);
        for (uint64_t k = 0; k < m; k++) { const double x = ar[k] * br[k] - ai[k] * bi[k]; ai[k] = ar[k] * bi[k] + ai[k] * br[k]; ar[k] = x; }
        xq_fft2(ar, ai, m, 1);
        for (uint64_t k = 0; k < all; k++) { r.v[k] = ar[k] / (double)m; if (z) r.im[k] = ai[k] / (double)m; }
        xq_calm(&r); return xq_out(c, &r, o);
    }
    if (xq_line(c, t.n, 1, &r)) return -1;
    memcpy(r.v, t.v, (size_t)t.n * 8); if (t.im) memcpy(r.im, t.im, (size_t)t.n * 8);
    xq_fft(r.v, r.im, r.n, how == 1);
    if (how == 3) { if (xq_line(c, r.n ? r.n / 2 + 1 : 0, 0, &u)) return -1; for (uint64_t k = 0; k < u.n; k++) u.v[k] = hypot(r.v[k], r.im[k]); xq_calm(&u); return xq_out(c, &u, o); }
    xq_calm(&r);
    if (how == 1) { int z = 0; for (uint64_t k = 0; k < r.n && !z; k++) z = fabs(r.im[k]) > 1e-12 * (fabs(r.v[k]) + 1); if (!z) r.im = NULL; }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- complex numbers as {"re": .., "im": ..}, one or many */

static int xq_complex(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how: XZ_.. of stats.c */
    XTen t, r; XsZ y = {0, 0}; char unit = 0;
    if (how == XZ_MAKE || how == XZ_POLAR) {
        double f, g; if (xl_two(c, a, n, &f, &g, 0) || xq_new(c, 0, NULL, 1, &r)) return -1;
        r.v[0] = how == XZ_MAKE ? f : f * cos(g); r.im[0] = how == XZ_MAKE ? g : f * sin(g); return xq_out(c, &r, o);
    }
    if (a->t == XV_TEXT && a->n && *a->v.p != '[' && *a->v.p != '{') { XsZ z; if (xs_z(c, a, &z, &unit) || xq_new(c, 0, NULL, 1, &t)) return -1; t.v[0] = z.re; t.im[0] = z.im; }      /* "3+4i" */
    else if (xq_in(c, a, &t)) return -1;
    if (xq_new(c, t.nd, t.shape, how > XZ_RE, &r)) return -1;
    if (how == XZ_POW) { if (xl_float(c, &a[1], &y.re)) return -1; }
    for (uint64_t k = 0; k < t.n; k++) {
        const XsZ z = {t.v[k], t.im ? t.im[k] : 0}; const double m = hypot(z.re, z.im), co = cos(z.re), si = sin(z.re), ch = cosh(z.im), sh = sinh(z.im); XsZ q;
        switch (how) {
        case XZ_ABS: r.v[k] = m; continue;
        case XZ_RE: r.v[k] = z.re; continue;
        case XZ_IM: r.v[k] = z.im; continue;
        case XZ_ARG: r.v[k] = atan2(z.im, z.re); continue;
        case XZ_CONJ: q = (XsZ){z.re, z.im == 0 ? 0 : -z.im}; break;
        case XZ_EXP: q = (XsZ){exp(z.re) * cos(z.im), exp(z.re) * sin(z.im)}; break;
        case XZ_LN: q = (XsZ){log(m), atan2(z.im, z.re)}; break;
        case XZ_SIN: q = (XsZ){si * ch, co * sh}; break;
        case XZ_COS: q = (XsZ){co * ch, -si * sh}; break;
        case XZ_SQRT: q = m == 0 ? z : (XsZ){sqrt((m + z.re) / 2), (z.im < 0 ? -1 : 1) * sqrt((m - z.re) / 2)}; break;
        default: q = m == 0 ? (XsZ){y.re == 0, 0} : xs_zpow(z, y.re);
        }
        r.v[k] = q.re; r.im[k] = q.im;
    }
    return xq_out(c, &r, o);
}

#define X_TENSOR_FNS \
    {"vec", 0, -1, 0, XQ_VEC, xq_form}, {"mat", 2, -1, 0, XQ_MAT, xq_form}, {"tensor_zeros", 1, 8, 0, XQ_ZEROS, xq_form}, {"tensor_ones", 1, 8, 0, XQ_ONES, xq_form}, {"tensor_eye", 1, 1, 0, XQ_EYE, xq_form}, {"tensor_range", 2, 3, 0, XQ_RANGE, xq_form}, \
    {"tensor_shape", 1, 1, 0, XQ_SHAPE, xq_form}, {"tensor_ndim", 1, 1, 0, XQ_NDIM, xq_form}, {"tensor_size", 1, 1, 0, XQ_SIZE, xq_form}, {"tensor_reshape", 2, 9, 0, XQ_RESHAPE, xq_form}, {"tensor_transpose", 1, 2, 0, XQ_TRANSPOSE, xq_form}, \
    {"tensor_flatten", 1, 1, 0, XQ_FLATTEN, xq_form}, {"tensor_slice", 3, 4, 1, XQ_SLICE, xq_form}, {"tensor_concat", 1, -1, 0, XQ_CONCAT, xq_form}, {"tensor_get", 2, 9, 0, XQ_GET, xq_form}, \
    {"tensor_add", 2, 2, 0, XQ_ADD, xq_each}, {"tensor_sub", 2, 2, 0, XQ_SUB, xq_each}, {"tensor_mul", 2, 2, 0, XQ_MUL, xq_each}, {"tensor_div", 2, 2, 0, XQ_DIV, xq_each}, {"tensor_pow", 2, 2, 0, XQ_POW, xq_each}, {"tensor_least", 2, 2, 0, XQ_LEAST, xq_each}, {"tensor_most", 2, 2, 0, XQ_MOST, xq_each}, \
    {"tensor_sum", 1, 2, 1, XQ_SUM, xq_reduce}, {"tensor_mean", 1, 2, 1, XQ_MEAN, xq_reduce}, {"tensor_max", 1, 2, 1, XQ_MAX, xq_reduce}, {"tensor_min", 1, 2, 1, XQ_MIN, xq_reduce}, {"tensor_prod", 1, 2, 1, XQ_PROD, xq_reduce}, \
    {"tensor_argmax", 1, 2, 1, XQ_ARGMAX, xq_reduce}, {"tensor_argmin", 1, 2, 1, XQ_ARGMIN, xq_reduce}, {"tensor_softmax", 1, 2, 1, XQ_SOFTMAX, xq_reduce}, {"tensor_cumsum", 1, 2, 1, XQ_CUMSUM, xq_reduce}, \
    {"vec_dot", 2, 2, 0, XQ_DOT, xq_product}, {"vec_cross", 2, 2, 0, XQ_CROSS, xq_product}, {"vec_outer", 2, 2, 0, XQ_OUTER, xq_product}, {"vec_cosine", 2, 2, 0, XQ_COSINE, xq_product}, {"vec_norm", 1, 2, 0, XQ_NORM, xq_product}, {"mat_mul", 2, 2, 0, XQ_MATMUL, xq_product}, \
    {"mat_trace", 1, 1, 0, XQ_TRACE, xq_apart}, {"mat_rank", 1, 1, 0, XQ_RANK, xq_apart}, {"mat_det", 1, 1, 0, XQ_DET, xq_apart}, {"mat_inv", 1, 1, 0, XQ_INV, xq_apart}, {"mat_pinv", 1, 1, 0, XQ_PINV, xq_apart}, {"mat_solve", 2, 2, 0, XQ_SOLVE, xq_apart}, {"mat_eig", 1, 1, 0, XQ_EIG, xq_apart}, \
    {"mat_svd", 1, 1, 0, XQ_SVD, xq_apart}, {"mat_qr", 1, 1, 0, XQ_QR, xq_apart}, {"mat_cholesky", 1, 1, 0, XQ_CHOL, xq_apart}, {"mat_lu", 1, 1, 0, XQ_LU, xq_apart}, {"mat_diag", 1, 1, 0, XQ_DIAG, xq_apart}, {"mat_cond", 1, 1, 0, XQ_COND, xq_apart}, \
    {"fft", 1, 1, 0, 0, xq_waves}, {"ifft", 1, 1, 0, 1, xq_waves}, {"convolve", 2, 2, 0, 2, xq_waves}, {"spectrum", 1, 1, 0, 3, xq_waves}, \
    {"complex", 1, 2, 0, XZ_MAKE, xq_complex}, {"complex_polar", 2, 2, 0, XZ_POLAR, xq_complex}, {"complex_re", 1, 1, 0, XZ_RE, xq_complex}, {"complex_im", 1, 1, 0, XZ_IM, xq_complex}, {"complex_abs", 1, 1, 0, XZ_ABS, xq_complex}, {"complex_arg", 1, 1, 0, XZ_ARG, xq_complex}, {"complex_conj", 1, 1, 0, XZ_CONJ, xq_complex}, \
    {"complex_exp", 1, 1, 0, XZ_EXP, xq_complex}, {"complex_log", 1, 1, 0, XZ_LN, xq_complex}, {"complex_sqrt", 1, 1, 0, XZ_SQRT, xq_complex}, {"complex_sin", 1, 1, 0, XZ_SIN, xq_complex}, {"complex_cos", 1, 1, 0, XZ_COS, xq_complex}, {"complex_pow", 2, 2, 0, XZ_POW, xq_complex},
#endif
