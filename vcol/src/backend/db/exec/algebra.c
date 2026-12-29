/* algebra.c: functions of whole matrices, their equations and factors, matrices of a known pattern, distances between rows. exec.c includes it behind elements.c.
 * The ways are those of the textbooks (Golub and Van Loan, Matrix Computations; Higham, Functions of Matrices); the factors LU, QR, singular values and Schur are in tensors.c. */
#ifndef VCOL_EXEC_H
typedef int vdb_algebra_part_of_vcol_c;
#else

static double *xla_room(XCtx *c, uint64_t n) { double *v = (double *)xm_get(c->mem, n * 8 + 8); if (!v) { (void)x_big(c); return NULL; } memset(v, 0, (size_t)n * 8); return v; }
static int xla_full(XCtx *c, const XTen *t) { for (uint64_t k = 0; k < t->n; k++) if (!isfinite(t->v[k])) return x_no(c, VU_E_DATA, "the matrix has gaps"); return 0; }
static int xla_sq(XCtx *c, const XVal *a, XTen *t) { return xq_square(c, a, t) || xla_full(c, t) ? -1 : 0; }
static int xla_two(XCtx *c, const XVal *a, XTen *t) { return xq_two(c, a, t) || xla_full(c, t) ? -1 : t->shape[0] > XQ_SIDE || t->shape[1] > XQ_SIDE ? x_no(c, VU_E_LIMIT, "at most %d rows and columns here", XQ_SIDE) : 0; }
/* the right side of equations: a vector counts as one column */
static int xla_side(XCtx *c, const XVal *a, uint32_t n, XTen *b, uint32_t *w) { if (xq_real(c, a, b) || xla_full(c, b)) return -1; if (!b->nd || b->nd > 2 || b->shape[0] != n) return x_no(c, VU_E_DATA, "the right side needs %u rows", n); *w = b->nd == 2 ? b->shape[1] : 1; return 0; }
static double xla_norm1(const double *a, uint32_t n) { double top = 0; for (uint32_t j = 0; j < n; j++) { double s = 0; for (uint32_t i = 0; i < n; i++) s += fabs(a[(uint64_t)i * n + j]); if (!(s <= top)) top = s; } return top; }
/* a x = b in place (b: n x w); a is used up */
static int xla_left(XCtx *c, double *a, uint32_t n, double *b, uint32_t w) {
    uint32_t *at = (uint32_t *)xm_get(c->mem, (uint64_t)n * 4 + 4); double *y = xla_room(c, (uint64_t)n * w), top = 0; if (!at || !y) return x_big(c);
    for (uint64_t k = 0; k < (uint64_t)n * n; k++) { if (!isfinite(a[k])) return x_no(c, VU_E_DATA, "the numbers grew too large"); if (fabs(a[k]) > top) top = fabs(a[k]); }
    if (!xq_lu(a, n, n, at)) return x_no(c, VU_E_DATA, "the matrix is singular");
    for (uint32_t i = 0; i < n; i++) if (fabs(a[(uint64_t)i * n + i]) <= 1e-16 * top) return x_no(c, VU_E_DATA, "the matrix is singular");
    for (uint32_t i = 0; i < n; i++) { double *z = y + (uint64_t)i * w; memcpy(z, b + (uint64_t)at[i] * w, (size_t)w * 8); for (uint32_t k = 0; k < i; k++) { const double f = a[(uint64_t)i * n + k], *q = y + (uint64_t)k * w; if (f != 0) for (uint32_t j = 0; j < w; j++) z[j] -= f * q[j]; } }
    for (uint32_t i = n; i-- > 0;) { double *z = y + (uint64_t)i * w; for (uint32_t k = i + 1; k < n; k++) { const double f = a[(uint64_t)i * n + k], *q = y + (uint64_t)k * w; if (f != 0) for (uint32_t j = 0; j < w; j++) z[j] -= f * q[j]; } for (uint32_t j = 0; j < w; j++) z[j] /= a[(uint64_t)i * n + i]; }
    memcpy(b, y, (size_t)n * w * 8); return 0;
}
static void xla_turned(const double *a, double *r, uint32_t n, uint32_t m) { for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < m; j++) r[(uint64_t)j * n + i] = a[(uint64_t)i * m + j]; }
/* l with a = l l', in place */
static int xla_chol(XCtx *c, double *a, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < n; j++) if (fabs(a[(uint64_t)i * n + j] - a[(uint64_t)j * n + i]) > 1e-9 * fabs(a[(uint64_t)i * n + j]) + 1e-300) return x_no(c, VU_E_DATA, "a symmetric matrix is needed");
    for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < n; j++) { if (j > i) { a[(uint64_t)i * n + j] = 0; continue; } double s = a[(uint64_t)i * n + j]; for (uint32_t k = 0; k < j; k++) s -= a[(uint64_t)i * n + k] * a[(uint64_t)j * n + k]; if (i == j) { if (!(s > 0)) return x_no(c, VU_E_DATA, "the matrix is not positive definite"); a[(uint64_t)i * n + i] = sqrt(s); } else a[(uint64_t)i * n + j] = s / a[(uint64_t)j * n + j]; }
    return 0;
}
/* t x = b for a triangular t, in place; turned: t' x = b */
static int xla_tri(XCtx *c, const double *t, uint32_t n, double *b, uint32_t w, int lower, int unit, int turned) {
    for (uint32_t q = 0; q < n; q++) {
        const uint32_t i = lower != turned ? q : n - 1 - q; double *z = b + (uint64_t)i * w; const double d = t[(uint64_t)i * n + i];
        for (uint32_t p = 0; p < q; p++) { const uint32_t k = lower != turned ? p : n - 1 - p; const double f = turned ? t[(uint64_t)k * n + i] : t[(uint64_t)i * n + k], *y = b + (uint64_t)k * w; if (f != 0) for (uint32_t j = 0; j < w; j++) z[j] -= f * y[j]; }
        if (!unit) { if (d == 0) return x_no(c, VU_E_DATA, "the matrix is singular"); for (uint32_t j = 0; j < w; j++) z[j] /= d; }
    }
    return 0;
}

/* ---------------------------------------------------------------- functions of a matrix */

/* e^a, in place: Pade 13/13 of a / 2^s, then s times squared */
static int xla_exp(XCtx *c, double *a, uint32_t n) {
    static const double b[] = {64764752532480000, 32382376266240000, 7771770303897600, 1187353796428800, 129060195264000, 10559470521600, 670442572800, 33522128640, 1323241920, 40840800, 960960, 16380, 182, 1};
    const uint64_t N = (uint64_t)n * n; const double norm = xla_norm1(a, n); int s = 0;
    if (!isfinite(norm) || norm > 1e6) return x_no(c, VU_E_DATA, "the numbers are too large for this");
    while (ldexp(norm, -s) > 5.371920351148152) s++;
    double *a2 = xla_room(c, N * 6), *a4, *a6, *u, *v, *w; if (!a2) return -1;
    a4 = a2 + N; a6 = a4 + N; u = a6 + N; v = u + N; w = v + N;
    for (uint64_t k = 0; k < N; k++) a[k] = ldexp(a[k], -s);
    xq_times(a, a, a2, n, n, n); xq_times(a2, a2, a4, n, n, n); xq_times(a2, a4, a6, n, n, n);
    for (uint64_t k = 0; k < N; k++) w[k] = b[13] * a6[k] + b[11] * a4[k] + b[9] * a2[k];
    xq_times(a6, w, v, n, n, n); for (uint64_t k = 0; k < N; k++) v[k] += b[7] * a6[k] + b[5] * a4[k] + b[3] * a2[k] + (k % (n + 1) ? 0 : b[1]);
    xq_times(a, v, u, n, n, n);
    for (uint64_t k = 0; k < N; k++) w[k] = b[12] * a6[k] + b[10] * a4[k] + b[8] * a2[k];
    xq_times(a6, w, v, n, n, n); for (uint64_t k = 0; k < N; k++) v[k] += b[6] * a6[k] + b[4] * a4[k] + b[2] * a2[k] + (k % (n + 1) ? 0 : b[0]);
    for (uint64_t k = 0; k < N; k++) { a[k] = v[k] + u[k]; w[k] = v[k] - u[k]; }
    if (xla_left(c, w, n, a, n)) return -1;
    for (; s > 0; s--) { xq_times(a, a, w, n, n, n); memcpy(a, w, (size_t)N * 8); }
    return 0;
}
/* a = q t q*, t triangular, complex */
static int xla_schur(XCtx *c, const double *a, uint32_t n, XsZ **t, XsZ **q) {
    const uint64_t N = (uint64_t)n * n; XsZ *h = *t = (XsZ *)xm_get(c->mem, N * sizeof **t), *g = *q = (XsZ *)xm_get(c->mem, N * sizeof **q); if (!h || !g) return x_big(c);
    for (uint64_t k = 0; k < N; k++) { h[k] = (XsZ){a[k], 0}; g[k] = (XsZ){k % (n + 1) == 0, 0}; }
    if (xq_schur(h, g, n)) return x_no(c, VU_E_DATA, "the eigenvalues of this matrix could not be found");
    for (uint32_t i = 1; i < n; i++) for (uint32_t j = 0; j < i; j++) h[(uint64_t)i * n + j] = (XsZ){0, 0};
    return 0;
}
/* r = x y; star: y is turned and mirrored first. x: n x m, y: m x w (star: w x m) */
static void xla_ztimes(const XsZ *x, const XsZ *y, XsZ *r, uint32_t n, uint32_t m, uint32_t w, int star) {
    for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < w; j++) { double p = 0, q = 0; for (uint32_t k = 0; k < m; k++) { const XsZ u = x[(uint64_t)i * m + k]; XsZ v = star ? y[(uint64_t)j * m + k] : y[(uint64_t)k * w + j]; if (star) v.im = -v.im; p += u.re * v.re - u.im * v.im; q += u.re * v.im + u.im * v.re; } r[(uint64_t)i * w + j] = (XsZ){p, q}; }
}
/* q r q* as a tensor, real when the other part is only rounding */
static int xla_back(XCtx *c, const XsZ *q, const XsZ *r, uint32_t n, XTen *t) {
    const uint64_t N = (uint64_t)n * n; XsZ *w = (XsZ *)xm_get(c->mem, 2 * N * sizeof *w); const uint32_t s[2] = {n, n}; double top = 0, im = 0; if (!w) return x_big(c);
    xla_ztimes(q, r, w, n, n, n, 0); xla_ztimes(w, q, w + N, n, n, n, 1);
    if (xq_new(c, 2, s, 1, t)) return -1;
    for (uint64_t k = 0; k < N; k++) { t->v[k] = w[N + k].re; t->im[k] = w[N + k].im; if (!isfinite(t->v[k]) || !isfinite(t->im[k])) return x_no(c, VU_E_DATA, "there is no such matrix"); top = fmax(top, fabs(t->v[k])); im = fmax(im, fabs(t->im[k])); }
    if (im <= 1e-10 * top) t->im = NULL;
    return 0;
}
static int xla_zroot(XCtx *c, const XsZ *t, XsZ *r, uint32_t n) {     /* the root of a triangular matrix */
    memset(r, 0, (size_t)n * n * sizeof *r);
    for (uint32_t j = 0; j < n; j++) {
        const XsZ d = t[(uint64_t)j * n + j]; r[(uint64_t)j * n + j] = d.re == 0 && d.im == 0 ? d : xs_zpow(d, 0.5);
        for (uint32_t i = j; i-- > 0;) {
            XsZ s = t[(uint64_t)i * n + j]; for (uint32_t k = i + 1; k < j; k++) { const XsZ z = xs_zmul(r[(uint64_t)i * n + k], r[(uint64_t)k * n + j]); s.re -= z.re; s.im -= z.im; }
            const XsZ p = r[(uint64_t)i * n + i], q = r[(uint64_t)j * n + j], e = {p.re + q.re, p.im + q.im};
            if (e.re == 0 && e.im == 0) { if (s.re != 0 || s.im != 0) return x_no(c, VU_E_DATA, "this matrix has no root"); continue; }
            r[(uint64_t)i * n + j] = xs_zdiv(s, e);
        }
    }
    return 0;
}
/* points and weights of Gauss and Legendre from 0 to 1 */
static void xla_gauss(int m, double *x, double *w) {
    for (int i = 0; i < m; i++) { double z = cos(XEA_PI * (i + 0.75) / (m + 0.5)), d = 1; for (int turn = 0; turn < 60; turn++) { double p = 1, q = 0; for (int k = 0; k < m; k++) { const double o = q; q = p; p = ((2 * k + 1) * z * q - k * o) / (k + 1); } d = m * (z * p - q) / (z * z - 1); const double s = p / d; z -= s; if (fabs(s) < 1e-16) break; } x[i] = (1 + z) / 2; w[i] = 1 / ((1 - z * z) * d * d); }
}
static int xla_zlog(XCtx *c, const XsZ *t, XsZ *r, uint32_t n) {
    const uint64_t N = (uint64_t)n * n; XsZ *a = (XsZ *)xm_get(c->mem, 3 * N * sizeof *a), *b, *y; double x[12], w[12]; int k = 0; if (!a) return x_big(c);
    b = a + N; y = b + N; memcpy(a, t, (size_t)N * sizeof *a);
    for (uint32_t i = 0; i < n; i++) if (t[(uint64_t)i * n + i].re == 0 && t[(uint64_t)i * n + i].im == 0) return x_no(c, VU_E_DATA, "a singular matrix has no logarithm");
    for (;; k++) { double top = 0; for (uint32_t j = 0; j < n; j++) { double s = 0; for (uint32_t i = 0; i <= j; i++) { const XsZ z = a[(uint64_t)i * n + j]; s += hypot(z.re - (i == j), z.im); } top = fmax(top, s); } if (top <= 0.25) break; if (k == 100) return x_no(c, VU_E_DATA, "the logarithm could not be found"); if (xla_zroot(c, a, b, n)) return -1; memcpy(a, b, (size_t)N * sizeof *a); }
    for (uint32_t i = 0; i < n; i++) a[(uint64_t)i * n + i].re -= 1;
    xla_gauss(12, x, w); memset(r, 0, (size_t)N * sizeof *r);
    for (int g = 0; g < 12; g++) for (uint32_t j = 0; j < n; j++) for (uint32_t i = j + 1; i-- > 0;) {      /* (1 + x a) y = a */
        XsZ s = a[(uint64_t)i * n + j]; for (uint32_t q = i + 1; q <= j; q++) { const XsZ z = xs_zmul(a[(uint64_t)i * n + q], y[(uint64_t)q * n + j]); s.re -= x[g] * z.re; s.im -= x[g] * z.im; }
        const XsZ d = a[(uint64_t)i * n + i], e = {1 + x[g] * d.re, x[g] * d.im}, z = y[(uint64_t)i * n + j] = xs_zdiv(s, e); r[(uint64_t)i * n + j].re += w[g] * z.re; r[(uint64_t)i * n + j].im += w[g] * z.im;
    }
    for (uint64_t q = 0; q < N; q++) { r[q].re = ldexp(r[q].re, k); r[q].im = ldexp(r[q].im, k); }
    for (uint32_t i = 0; i < n; i++) { const XsZ d = t[(uint64_t)i * n + i]; r[(uint64_t)i * n + i] = (XsZ){log(hypot(d.re, d.im)), atan2(d.im, d.re)}; }
    return 0;
}
/* the sign of a matrix: Newton's way, with a factor that brings the determinant near 1 */
static int xla_sign(XCtx *c, double *a, uint32_t n) {
    const uint64_t N = (uint64_t)n * n; double *b = xla_room(c, 2 * N), *w; if (!b) return -1; w = b + N;
    for (int turn = 0; turn < 100; turn++) {
        double far = 0, size = 0; memcpy(w, a, (size_t)N * 8); memset(b, 0, (size_t)N * 8); for (uint32_t i = 0; i < n; i++) b[(uint64_t)i * n + i] = 1;
        if (xla_left(c, w, n, b, n)) return c->code == VU_E_DATA ? x_no(c, VU_E_DATA, "a matrix with eigenvalues on the imaginary axis has no sign") : -1;
        const double p = xla_norm1(a, n), q = xla_norm1(b, n), f = turn < 20 && p > 0 ? sqrt(q / p) : 1, g = fabs(f - 1) < 0.1 ? 1 : f;
        for (uint64_t k = 0; k < N; k++) { const double z = (g * a[k] + b[k] / g) / 2; far = fmax(far, fabs(z - a[k])); size = fmax(size, fabs(z)); a[k] = z; }
        if (!isfinite(size)) break;
        if (far <= 1e-14 * size * n) return 0;
    }
    return x_no(c, VU_E_DATA, "the sign of this matrix could not be found");
}
enum { XLA_EXP, XLA_LOG, XLA_SQRT, XLA_COS, XLA_SIN, XLA_COSH, XLA_SINH, XLA_SIGN, XLA_POWER, XLA_SCHUR, XLA_HESSENBERG, XLA_POLAR, XLA_LDL, XLA_EIGVALS, XLA_SVDVALS, XLA_SLOGDET, XLA_LOGDET, XLA_NORM, XLA_NULL, XLA_ORTH };
static int xla_of(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const schur[] = {"t", "z"}, *const hess[] = {"h", "q"}, *const polar[] = {"u", "p"}, *const ldl[] = {"l", "d"}, *const slog[] = {"sign", "logabsdet"};
    XTen t = {0}, r = {0}, p[3] = {0}; XEA_NULL(o)
    if (how == XLA_POLAR || how == XLA_SVDVALS || how >= XLA_NORM ? xla_two(c, a, &t) : xla_sq(c, a, &t)) return -1;
    const uint32_t N = t.shape[0], M = t.shape[1]; const uint64_t NN = t.n;
    switch (how) {
    case XLA_EXP: return xla_exp(c, t.v, N) ? -1 : xq_out(c, &t, o);
    case XLA_SQRT: case XLA_LOG: { XsZ *h, *q, *z = (XsZ *)xm_get(c->mem, NN * sizeof *z); if (!z) return x_big(c); if (xla_schur(c, t.v, N, &h, &q) || (how == XLA_SQRT ? xla_zroot(c, h, z, N) : xla_zlog(c, h, z, N)) || xla_back(c, q, z, N, &r)) return -1; return xq_out(c, &r, o); }
    case XLA_COS: case XLA_SIN: {
        if (N > XQ_SIDE / 2) return x_no(c, VU_E_LIMIT, "at most %d rows here", XQ_SIDE / 2);
        const uint32_t D = 2 * N; double *w = xla_room(c, 4 * NN); if (!w) return -1;
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < N; j++) { const double z = t.v[(uint64_t)i * N + j]; w[(uint64_t)i * D + N + j] = -z; w[(uint64_t)(N + i) * D + j] = z; }
        if (xla_exp(c, w, D)) return -1;
        for (uint32_t i = 0; i < N; i++) memcpy(t.v + (uint64_t)i * N, w + (uint64_t)(how == XLA_COS ? i : N + i) * D, (size_t)N * 8);
        return xq_out(c, &t, o);
    }
    case XLA_COSH: case XLA_SINH: { if (xq_like(c, &t, &r)) return -1; for (uint64_t k = 0; k < NN; k++) r.v[k] = -t.v[k]; if (xla_exp(c, t.v, N) || xla_exp(c, r.v, N)) return -1; for (uint64_t k = 0; k < NN; k++) r.v[k] = (t.v[k] + (how == XLA_COSH ? r.v[k] : -r.v[k])) / 2; return xq_out(c, &r, o); }
    case XLA_SIGN: return xla_sign(c, t.v, N) ? -1 : xq_out(c, &t, o);
    case XLA_POWER: {
        int64_t k; double *w; if (xq_int(c, &a[1], -1000000, 1000000, &k) || xq_like(c, &t, &r) || !(w = xla_room(c, NN))) return -1;
        for (uint32_t i = 0; i < N; i++) r.v[(uint64_t)i * N + i] = 1;
        if (k < 0) { double *b = xla_room(c, NN); if (!b) return -1; memcpy(b, r.v, (size_t)NN * 8); if (xla_left(c, t.v, N, b, N)) return -1; t.v = b; k = -k; }
        for (; k; k >>= 1) { if (k & 1) { xq_times(r.v, t.v, w, N, N, N); memcpy(r.v, w, (size_t)NN * 8); } if (k > 1) { xq_times(t.v, t.v, w, N, N, N); memcpy(t.v, w, (size_t)NN * 8); } }
        return xq_out(c, &r, o);
    }
    case XLA_SCHUR: {                                                /* a = z t z*; complex only when an eigenvalue is */
        XsZ *h, *q; const uint32_t s[2] = {N, N}; double im = 0, top = 0; if (xla_schur(c, t.v, N, &h, &q) || xq_new(c, 2, s, 1, &p[0]) || xq_new(c, 2, s, 1, &p[1])) return -1;
        for (uint64_t k = 0; k < NN; k++) { p[0].v[k] = h[k].re; p[0].im[k] = h[k].im; p[1].v[k] = q[k].re; p[1].im[k] = q[k].im; im = fmax(im, fmax(fabs(h[k].im), fabs(q[k].im))); top = fmax(top, fabs(h[k].re)); }
        if (im <= 1e-13 * fmax(top, 1)) p[0].im = p[1].im = NULL;
        return xq_parts(c, schur, p, 2, o);
    }
    case XLA_HESSENBERG: {                                           /* a = q h q'; mirrors on both sides */
        double *v = xla_room(c, N), *h = t.v; if (!v || xq_mat(c, N, N, &p[1])) return -1;
        for (uint32_t i = 0; i < N; i++) p[1].v[(uint64_t)i * N + i] = 1;
        for (uint32_t k = 0; k + 2 < N; k++) {
            double s = 0, y = 0; for (uint32_t i = k + 2; i < N; i++) s += h[(uint64_t)i * N + k] * h[(uint64_t)i * N + k];
            if (s == 0) continue;
            const double x = h[(uint64_t)(k + 1) * N + k], beta = x >= 0 ? -sqrt(x * x + s) : sqrt(x * x + s);
            memset(v, 0, (size_t)N * 8); for (uint32_t i = k + 1; i < N; i++) v[i] = h[(uint64_t)i * N + k]; v[k + 1] -= beta;
            for (uint32_t i = k + 1; i < N; i++) y += v[i] * v[i];
            for (uint32_t j = 0; j < N; j++) { double z = 0; for (uint32_t i = k + 1; i < N; i++) z += v[i] * h[(uint64_t)i * N + j]; z *= 2 / y; for (uint32_t i = k + 1; i < N; i++) h[(uint64_t)i * N + j] -= z * v[i]; }
            for (int g = 0; g < 2; g++) { double *m = g ? p[1].v : h; for (uint32_t i = 0; i < N; i++) { double z = 0; for (uint32_t j = k + 1; j < N; j++) z += v[j] * m[(uint64_t)i * N + j]; z *= 2 / y; for (uint32_t j = k + 1; j < N; j++) m[(uint64_t)i * N + j] -= z * v[j]; } }
            for (uint32_t i = k + 2; i < N; i++) h[(uint64_t)i * N + k] = 0;
        }
        p[0] = t; return xq_parts(c, hess, p, 2, o);
    }
    case XLA_LDL: {                                                  /* a = l d l' with ones on the diagonal of l; without changing the order of rows */
        if (xq_mat(c, N, N, &p[0]) || xq_line(c, N, 0, &p[1])) return -1;
        double top = 0; for (uint64_t k = 0; k < NN; k++) top = fmax(top, fabs(t.v[k]));
        for (uint32_t j = 0; j < N; j++) for (uint32_t i = j; i < N; i++) {
            if (fabs(t.v[(uint64_t)i * N + j] - t.v[(uint64_t)j * N + i]) > 1e-9 * top) return x_no(c, VU_E_DATA, "a symmetric matrix is needed");
            double s = t.v[(uint64_t)i * N + j]; for (uint32_t k = 0; k < j; k++) s -= p[0].v[(uint64_t)i * N + k] * p[0].v[(uint64_t)j * N + k] * p[1].v[k];
            if (i == j) { p[1].v[j] = s; p[0].v[(uint64_t)j * N + j] = 1; if (fabs(s) <= 1e-14 * top && j + 1 < N) return x_no(c, VU_E_DATA, "this matrix cannot be taken apart without changing its rows"); } else p[0].v[(uint64_t)i * N + j] = s / p[1].v[j];
        }
        return xq_parts(c, ldl, p, 2, o);
    }
    case XLA_EIGVALS: return xq_eig(c, &t, &p[0], &p[1]) ? -1 : xq_out(c, &p[0], o);
    case XLA_SLOGDET: case XLA_LOGDET: {
        uint32_t *at = (uint32_t *)xm_get(c->mem, (uint64_t)N * 4 + 4); if (!at) return x_big(c); double s = xq_lu(t.v, N, N, at), l = 0; for (uint32_t i = 0; i < N; i++) { const double d = t.v[(uint64_t)i * N + i]; l += log(fabs(d)); if (d < 0) s = -s; }
        if (how == XLA_LOGDET) { if (s <= 0) { *o = xv_null(); return 0; } return xl_give(c, l, o); }
        if (xq_new(c, 0, NULL, 0, &p[0]) || xq_new(c, 0, NULL, 0, &p[1])) return -1;
        p[0].v[0] = s; p[1].v[0] = l; return xq_parts(c, slog, p, 2, o);
    }
    default: break;
    }
    if (how == XLA_NORM) {
        int kind; double z = 0; if (xea_word(c, a, n, 1, " fro nuc inf -inf 1 -1 2 -2 ", 0, &kind)) return -1;
        if (kind == 0) { for (uint64_t k = 0; k < NN; k++) z = hypot(z, t.v[k]); return xl_give(c, z, o); }
        if (kind >= 2 && kind <= 5) { const int rows = kind < 4, least = kind & 1; z = least ? INFINITY : 0; for (uint32_t i = 0; i < (rows ? N : M); i++) { double s = 0; for (uint32_t j = 0; j < (rows ? M : N); j++) s += fabs(rows ? t.v[(uint64_t)i * M + j] : t.v[(uint64_t)j * M + i]); z = least ? fmin(z, s) : fmax(z, s); } return xl_give(c, z, o); }
        if (xq_svd(c, &t, &p[0], &p[1], &p[2])) return -1;
        if (kind == 1) for (uint64_t k = 0; k < p[1].n; k++) z += p[1].v[k]; else z = p[1].v[kind == 6 ? 0 : p[1].n - 1];
        return xl_give(c, z, o);
    }
    if (how == XLA_NULL && N < M) { XTen w = {0}; if (xq_mat(c, M, M, &w)) return -1; memcpy(w.v, t.v, (size_t)NN * 8); t = w; }      /* rows of zeros, so that all directions come out */
    if (xq_svd(c, &t, &p[0], &p[1], &p[2])) return -1;
    if (how == XLA_SVDVALS) return xq_out(c, &p[1], o);
    const uint32_t k = (uint32_t)p[1].n;
    if (how == XLA_POLAR) {                                          /* a = u p */
        if (N < M) return x_no(c, VU_E_DATA, "at least as many rows as columns are needed");
        double *w = xla_room(c, (uint64_t)M * M); XTen g = {0}; if (!w || xq_mat(c, N, M, &r) || xq_mat(c, M, M, &g)) return -1;
        xq_times(p[0].v, p[2].v, r.v, N, M, M); for (uint32_t i = 0; i < M; i++) for (uint32_t j = 0; j < M; j++) w[(uint64_t)i * M + j] = p[2].v[(uint64_t)j * M + i] * p[1].v[j];
        xq_times(w, p[2].v, g.v, M, M, M); p[0] = r; p[1] = g; return xq_parts(c, polar, p, 2, o);
    }
    uint32_t rank = 0; const double least = p[1].v[0] * (N > M ? N : M) * 2.220446049250313e-16; while (rank < k && p[1].v[rank] > least) rank++;
    if (how == XLA_ORTH) { if (xq_mat(c, N, rank, &r)) return -1; for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < rank; j++) r.v[(uint64_t)i * rank + j] = p[0].v[(uint64_t)i * k + j]; return xq_out(c, &r, o); }
    if (xq_mat(c, M, M - rank, &r)) return -1;
    for (uint32_t i = 0; i < M; i++) for (uint32_t j = rank; j < M; j++) r.v[(uint64_t)i * (M - rank) + j - rank] = p[2].v[(uint64_t)j * M + i];
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- equations */

/* a x + x b = q */
static int xla_sylv(XCtx *c, const double *a, uint32_t n, const double *b, uint32_t m, const double *q, XTen *x) {
    XsZ *t, *u, *s, *v, *f = (XsZ *)xm_get(c->mem, 2 * (uint64_t)n * m * sizeof *f), *g; if (!f) return x_big(c);
    g = f + (uint64_t)n * m; if (xla_schur(c, a, n, &t, &u) || xla_schur(c, b, m, &s, &v)) return -1;
    for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < m; j++) { XsZ z = {0, 0}; for (uint32_t k = 0; k < n; k++) { const XsZ w = u[(uint64_t)k * n + i]; const double e = q[(uint64_t)k * m + j]; z.re += w.re * e; z.im -= w.im * e; } g[(uint64_t)i * m + j] = z; }
    xla_ztimes(g, v, f, n, m, m, 0);
    for (uint32_t j = 0; j < m; j++) for (uint32_t i = n; i-- > 0;) {
        XsZ z = f[(uint64_t)i * m + j]; for (uint32_t k = 0; k < j; k++) { const XsZ w = xs_zmul(f[(uint64_t)i * m + k], s[(uint64_t)k * m + j]); z.re -= w.re; z.im -= w.im; }
        for (uint32_t k = i + 1; k < n; k++) { const XsZ w = xs_zmul(t[(uint64_t)i * n + k], f[(uint64_t)k * m + j]); z.re -= w.re; z.im -= w.im; }
        const XsZ d = {t[(uint64_t)i * n + i].re + s[(uint64_t)j * m + j].re, t[(uint64_t)i * n + i].im + s[(uint64_t)j * m + j].im}; if (hypot(d.re, d.im) < 1e-14 * (hypot(t[(uint64_t)i * n + i].re, t[(uint64_t)i * n + i].im) + 1e-300)) return x_no(c, VU_E_DATA, "these equations have no single answer");
        f[(uint64_t)i * m + j] = xs_zdiv(z, d);
    }
    xla_ztimes(u, f, g, n, n, m, 0); xla_ztimes(g, v, f, n, m, m, 1); if (xq_mat(c, n, m, x)) return -1;
    for (uint64_t k = 0; k < x->n; k++) x->v[k] = f[k].re;
    return 0;
}
/* x = a x a' + q */
static int xla_step(XCtx *c, const double *a, uint32_t n, const double *q, XTen *x) {
    const uint64_t N = (uint64_t)n * n; XsZ *t, *u, *f = (XsZ *)xm_get(c->mem, 3 * N * sizeof *f), *y; if (!f) return x_big(c);
    y = f + N; if (xla_schur(c, a, n, &t, &u)) return -1;
    for (uint32_t i = 0; i < n; i++) for (uint32_t j = 0; j < n; j++) { XsZ z = {0, 0}; for (uint32_t k = 0; k < n; k++) { const XsZ w = u[(uint64_t)k * n + i]; const double e = q[(uint64_t)k * n + j]; z.re += w.re * e; z.im -= w.im * e; } y[(uint64_t)i * n + j] = z; }
    xla_ztimes(y, u, f, n, n, n, 0); memset(y, 0, (size_t)N * sizeof *y);
    XsZ *w = y + N;
    for (uint32_t j = n; j-- > 0;) {
        for (uint32_t i = 0; i < n; i++) { XsZ z = {0, 0}; for (uint32_t l = j + 1; l < n; l++) { XsZ e = t[(uint64_t)j * n + l]; e.im = -e.im; e = xs_zmul(y[(uint64_t)i * n + l], e); z.re += e.re; z.im += e.im; } w[i] = z; }
        XsZ d = t[(uint64_t)j * n + j]; d.im = -d.im;
        for (uint32_t i = n; i-- > 0;) {
            XsZ z = f[(uint64_t)i * n + j]; for (uint32_t k = i; k < n; k++) { const XsZ e = xs_zmul(t[(uint64_t)i * n + k], w[k]); z.re += e.re; z.im += e.im; }
            for (uint32_t k = i + 1; k < n; k++) { const XsZ e = xs_zmul(d, xs_zmul(t[(uint64_t)i * n + k], y[(uint64_t)k * n + j])); z.re += e.re; z.im += e.im; }
            const XsZ e = xs_zmul(d, t[(uint64_t)i * n + i]), g = {1 - e.re, -e.im}; if (hypot(g.re, g.im) < 1e-14) return x_no(c, VU_E_DATA, "these equations have no single answer");
            y[(uint64_t)i * n + j] = xs_zdiv(z, g);
        }
    }
    xla_ztimes(u, y, f, n, n, n, 0); xla_ztimes(f, u, y, n, n, n, 1); if (xq_mat(c, n, n, x)) return -1;
    for (uint64_t k = 0; k < N; k++) x->v[k] = y[k].re;
    return 0;
}
/* the shortest x with the least | a x - b | */
static int xla_least(XCtx *c, const XTen *t, const double *b, uint32_t w, XTen *x, XTen *s, uint32_t *rank) {
    const uint32_t N = t->shape[0], M = t->shape[1]; XTen u = {0}, v = {0}; if (xq_svd(c, t, &u, s, &v) || xq_mat(c, M, w, x)) return -1;
    const uint32_t k = (uint32_t)s->n; const double least = s->v[0] * (N > M ? N : M) * 2.220446049250313e-16; *rank = 0; while (*rank < k && s->v[*rank] > least) ++*rank;
    for (uint32_t q = 0; q < *rank; q++) for (uint32_t j = 0; j < w; j++) { double z = 0; for (uint32_t i = 0; i < N; i++) z += u.v[(uint64_t)i * k + q] * b[(uint64_t)i * w + j]; z /= s->v[q]; for (uint32_t i = 0; i < M; i++) x->v[(uint64_t)i * w + j] += z * v.v[(uint64_t)q * M + i]; }
    return 0;
}
static int xla_same(XCtx *c, const XTen *t, uint32_t n, uint32_t m) { return t->shape[0] == n && t->shape[1] == m ? 0 : x_no(c, VU_E_DATA, "a matrix of %u x %u was expected, this is %u x %u", n, m, t->shape[0], t->shape[1]); }
enum { XLA_LSTSQ, XLA_TRISOLVE, XLA_CHOLSOLVE, XLA_SYLVESTER, XLA_LYAPUNOV, XLA_DLYAPUNOV, XLA_CARE, XLA_DARE, XLA_GEIG, XLA_PROCRUSTES };
static int xla_solve(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, b = {0}, q = {0}, r = {0}, x = {0}; uint32_t w; XEA_NULL(o)
    if (how == XLA_LSTSQ || how == XLA_PROCRUSTES ? xla_two(c, a, &t) : xla_sq(c, a, &t)) return -1;
    const uint32_t N = t.shape[0], M = t.shape[1]; const uint64_t NN = t.n;
    switch (how) {
    case XLA_LSTSQ: {
        static const char *const name[] = {"x", "residuals", "rank", "s"}; XTen p[4] = {0}; uint32_t rank; if (xla_side(c, &a[1], N, &b, &w) || xla_least(c, &t, b.v, w, &p[0], &p[3], &rank)) return -1;
        if (xq_line(c, rank == M && N > M ? w : 0, 0, &p[1]) || xq_new(c, 0, NULL, 0, &p[2])) return -1;
        p[2].v[0] = rank;
        for (uint32_t j = 0; j < p[1].n; j++) for (uint32_t i = 0; i < N; i++) { double z = -b.v[(uint64_t)i * w + j]; for (uint32_t k = 0; k < M; k++) z += t.v[(uint64_t)i * M + k] * p[0].v[(uint64_t)k * w + j]; p[1].v[j] += z * z; }
        if (b.nd == 1) p[0].nd = 1;
        return xq_parts(c, name, p, 4, o);
    }
    case XLA_TRISOLVE: { double lower, unit; if (xla_side(c, &a[1], N, &b, &w) || xea_num(c, a, n, 2, 0, &lower) || xea_num(c, a, n, 3, 0, &unit) || xla_tri(c, t.v, N, b.v, w, lower != 0, unit != 0, 0)) return -1; return xq_out(c, &b, o); }
    case XLA_CHOLSOLVE: if (xla_side(c, &a[1], N, &b, &w) || xla_tri(c, t.v, N, b.v, w, 1, 0, 0) || xla_tri(c, t.v, N, b.v, w, 1, 0, 1)) return -1; return xq_out(c, &b, o);
    case XLA_SYLVESTER: if (xla_sq(c, &a[1], &b) || xla_two(c, &a[2], &q) || xla_same(c, &q, N, b.shape[0]) || xla_sylv(c, t.v, N, b.v, b.shape[0], q.v, &x)) return -1; return xq_out(c, &x, o);
    case XLA_LYAPUNOV: case XLA_DLYAPUNOV: { if (xla_sq(c, &a[1], &q) || xla_same(c, &q, N, N) || xq_mat(c, N, N, &b)) return -1; xla_turned(t.v, b.v, N, N); if (how == XLA_LYAPUNOV ? xla_sylv(c, t.v, N, b.v, N, q.v, &x) : xla_step(c, t.v, N, q.v, &x)) return -1; return xq_out(c, &x, o); }
    case XLA_GEIG: {                                                 /* a v = l b v; the vectors have v' b v = 1 */
        static const char *const name[] = {"values", "vectors"}; XTen p[2] = {0}; double *l, *z; if (xla_sq(c, &a[1], &b) || xla_same(c, &b, N, N) || xla_chol(c, b.v, N) || !(l = xla_room(c, NN))) return -1;
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < i; j++) if (fabs(t.v[(uint64_t)i * N + j] - t.v[(uint64_t)j * N + i]) > 1e-9 * fabs(t.v[(uint64_t)i * N + j]) + 1e-300) return x_no(c, VU_E_DATA, "a symmetric matrix is needed");
        z = t.v; if (xla_tri(c, b.v, N, z, N, 1, 0, 0)) return -1;
        xla_turned(z, l, N, N); if (xla_tri(c, b.v, N, l, N, 1, 0, 0)) return -1;
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < N; j++) t.v[(uint64_t)i * N + j] = (l[(uint64_t)i * N + j] + l[(uint64_t)j * N + i]) / 2;
        if (xq_eig(c, &t, &p[0], &p[1]) || xla_tri(c, b.v, N, p[1].v, N, 1, 0, 1)) return -1;
        return xq_parts(c, name, p, 2, o);
    }
    case XLA_PROCRUSTES: {                                           /* the turn r with the least | a r - b |, and the sum of the singular values */
        static const char *const name[] = {"r", "scale"}; XTen p[2] = {0}, u = {0}, s = {0}, v = {0}; double *z; if (xla_two(c, &a[1], &b) || xla_same(c, &b, N, M) || xq_mat(c, M, M, &q) || !(z = xla_room(c, NN))) return -1;
        xla_turned(t.v, z, N, M); xq_times(z, b.v, q.v, M, N, M); if (xq_svd(c, &q, &u, &s, &v) || xq_mat(c, M, M, &p[0]) || xq_new(c, 0, NULL, 0, &p[1])) return -1;
        xq_times(u.v, v.v, p[0].v, M, M, M); for (uint32_t i = 0; i < M; i++) p[1].v[0] += s.v[i];
        return xq_parts(c, name, p, 2, o);
    }
    case XLA_CARE: case XLA_DARE: default: {                         /* a, b, q, r */
        double *bt, *g; uint32_t rank; if (xla_two(c, &a[1], &b) || xla_sq(c, &a[2], &q) || xla_sq(c, &a[3], &r)) return -1;
        const uint32_t K = b.shape[1]; if (xla_same(c, &b, N, K) || xla_same(c, &q, N, N) || xla_same(c, &r, K, K) || !(bt = xla_room(c, (uint64_t)K * N)) || !(g = xla_room(c, NN))) return -1;
        xla_turned(b.v, bt, N, K); if (xla_left(c, r.v, K, bt, N)) return -1;
        xq_times(b.v, bt, g, N, K, N);                               /* b r^-1 b' */
        if (how == XLA_CARE) {
            if (N > XQ_SIDE / 2) return x_no(c, VU_E_LIMIT, "at most %d rows here", XQ_SIDE / 2);
            const uint32_t D = 2 * N; double *h = xla_room(c, 4 * NN); XTen l = {0}, e = {0}, s = {0}; if (!h || xq_mat(c, D, N, &l) || xq_mat(c, D, N, &e)) return -1;
            for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < N; j++) { h[(uint64_t)i * D + j] = t.v[(uint64_t)i * N + j]; h[(uint64_t)i * D + N + j] = -g[(uint64_t)i * N + j]; h[(uint64_t)(N + i) * D + j] = -q.v[(uint64_t)i * N + j]; h[(uint64_t)(N + i) * D + N + j] = -t.v[(uint64_t)j * N + i]; }
            if (xla_sign(c, h, D)) return -1;
            for (uint32_t i = 0; i < D; i++) for (uint32_t j = 0; j < N; j++) { l.v[(uint64_t)i * N + j] = h[(uint64_t)i * D + N + j] + (i == N + j); e.v[(uint64_t)i * N + j] = -h[(uint64_t)i * D + j] - (i == j); }
            if (xla_least(c, &l, e.v, N, &x, &s, &rank)) return -1;
            if (rank < N) return x_no(c, VU_E_DATA, "this system cannot be made stable");
        }
        else {
            double *A = t.v, *H = q.v, *w = xla_room(c, 6 * NN), *y, *z, *at, *v2, *v3; if (!w) return -1; int done = 0;
            y = w + NN; z = y + NN; at = z + NN; v2 = at + NN; v3 = v2 + NN;
            for (int turn = 0; turn < 60 && !done; turn++) {
                xq_times(g, H, w, N, N, N); for (uint32_t i = 0; i < N; i++) w[(uint64_t)i * N + i] += 1;
                memcpy(v3, w, (size_t)NN * 8); memcpy(y, A, (size_t)NN * 8); if (xla_left(c, v3, N, y, N)) return -1;      /* (1 + g h)^-1 a */
                memcpy(z, g, (size_t)NN * 8); if (xla_left(c, w, N, z, N)) return -1;      /* (1 + g h)^-1 g */
                xla_turned(A, at, N, N); double far = 0, size = 0;
                xq_times(H, y, v2, N, N, N); xq_times(at, v2, w, N, N, N); for (uint64_t k = 0; k < NN; k++) { H[k] += w[k]; far = fmax(far, fabs(w[k])); size = fmax(size, fabs(H[k])); }
                xq_times(A, z, v2, N, N, N); xq_times(v2, at, w, N, N, N); for (uint64_t k = 0; k < NN; k++) g[k] += w[k];
                xq_times(A, y, v2, N, N, N); memcpy(A, v2, (size_t)NN * 8);
                if (!isfinite(size)) break;
                done = far <= 1e-15 * size;
            }
            if (!done) return x_no(c, VU_E_DATA, "this system cannot be made stable");
            x = q;
        }
        for (uint32_t i = 0; i < N; i++) for (uint32_t j = 0; j < i; j++) x.v[(uint64_t)i * N + j] = x.v[(uint64_t)j * N + i] = (x.v[(uint64_t)i * N + j] + x.v[(uint64_t)j * N + i]) / 2;
        return xq_out(c, &x, o);
    }
    }
}

/* ---------------------------------------------------------------- matrices put together, and those of a known pattern */

enum { XLA_KRON, XLA_KHATRI, XLA_BLOCKS, XLA_CHAIN, XLA_TOEPLITZ, XLA_HANKEL, XLA_CIRCULANT, XLA_VANDER, XLA_COMPANION, XLA_HILBERT, XLA_PASCAL, XLA_HADAMARD };
static int xla_build(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, r = {0}; int64_t m; double f; XEA_NULL(o)
    if (how >= XLA_HILBERT) {
        if (xq_int(c, a, 1, how == XLA_PASCAL ? 500 : 4096, &m) || xq_mat(c, (uint32_t)m, (uint32_t)m, &r)) return -1;
        if (how == XLA_HADAMARD && m & (m - 1)) return x_no(c, VU_E_DATA, "the number must be a power of 2");
        for (int64_t i = 0; i < m; i++) for (int64_t j = 0; j < m; j++) r.v[i * m + j] = how == XLA_HILBERT ? 1 / (double)(i + j + 1) : how == XLA_PASCAL ? (i && j ? r.v[(i - 1) * m + j] + r.v[i * m + j - 1] : 1) : __builtin_popcountll((unsigned long long)(i & j)) & 1 ? -1 : 1;
        return xq_out(c, &r, o);
    }
    if (how == XLA_BLOCKS || how == XLA_CHAIN) {
        uint64_t R = 0, C = 0; XTen *q = (XTen *)xm_get(c->mem, n * sizeof *q); if (!q) return x_big(c);
        for (uint32_t k = 0; k < n; k++) { if (xq_two(c, &a[k], &q[k])) return -1; R += q[k].shape[0]; C += q[k].shape[1]; if (how == XLA_CHAIN && k && q[k].shape[0] != q[k - 1].shape[1]) return x_no(c, VU_E_DATA, "%u columns do not go with %u rows", q[k - 1].shape[1], q[k].shape[0]); }
        if (how == XLA_BLOCKS) {
            if (R > 65535 || C > 65535 || xq_mat(c, (uint32_t)R, (uint32_t)C, &r)) return c->code ? -1 : x_big(c);
            uint64_t y = 0, x = 0; for (uint32_t k = 0; k < n; k++) { for (uint32_t i = 0; i < q[k].shape[0]; i++) memcpy(r.v + (y + i) * C + x, q[k].v + (uint64_t)i * q[k].shape[1], (size_t)q[k].shape[1] * 8); y += q[k].shape[0]; x += q[k].shape[1]; }
            return xq_out(c, &r, o);
        }
        if (n > 32) return x_no(c, VU_E_LIMIT, "at most 32 matrices");
        double cost[32][32] = {{0}}; uint8_t cut[32][32] = {{0}};    /* the cheapest place for the last product of i .. j */
        for (uint32_t len = 1; len < n; len++) for (uint32_t i = 0; i + len < n; i++) { const uint32_t j = i + len; cost[i][j] = INFINITY; for (uint32_t k = i; k < j; k++) { const double z = cost[i][k] + cost[k + 1][j] + (double)q[i].shape[0] * q[k].shape[1] * q[j].shape[1]; if (z < cost[i][j]) { cost[i][j] = z; cut[i][j] = (uint8_t)k; } } }
        if (cost[0][n - 1] > 1e11) return x_no(c, VU_E_LIMIT, "these matrices are too large for a command");
        uint8_t todo[64][2]; XTen have[32] = {0}; uint32_t nt = 0, nh = 0; uint8_t back[64] = {0};      /* the parts, without calling itself: first both sides, then their product */
        todo[nt][0] = 0; todo[nt++][1] = (uint8_t)(n - 1);
        while (nt) {
            const uint32_t i = todo[nt - 1][0], j = todo[nt - 1][1];
            if (i == j) { have[nh++] = q[i]; nt--; continue; }
            if (back[nt - 1]) { XTen y = have[--nh], x = have[--nh]; if (xq_mat(c, x.shape[0], y.shape[1], &r)) return -1; xq_times(x.v, y.v, r.v, x.shape[0], x.shape[1], y.shape[1]); have[nh++] = r; back[--nt] = 0; continue; }
            back[nt - 1] = 1; todo[nt][0] = (uint8_t)(cut[i][j] + 1); todo[nt][1] = (uint8_t)j; back[nt++] = 0; todo[nt][0] = (uint8_t)i; todo[nt][1] = cut[i][j]; back[nt++] = 0;
        }
        return xq_out(c, &have[0], o);
    }
    if (how <= XLA_KHATRI) {
        if (xq_two(c, a, &t) || xq_two(c, &a[1], &u)) return -1;
        const uint64_t R = t.shape[0], C = t.shape[1], S = u.shape[0], D = u.shape[1]; if (how == XLA_KHATRI && C != D) return x_no(c, VU_E_DATA, "both need as many columns");
        if (R * S > UINT32_MAX || C * D > UINT32_MAX || xq_mat(c, (uint32_t)(R * S), (uint32_t)(how == XLA_KRON ? C * D : C), &r)) return c->code ? -1 : x_big(c);
        for (uint64_t i = 0; i < R * S; i++) for (uint64_t j = 0; j < r.shape[1]; j++) r.v[i * r.shape[1] + j] = how == XLA_KRON ? t.v[i / S * C + j / D] * u.v[i % S * D + j % D] : t.v[i / S * C + j] * u.v[i % S * D + j];
        return xq_out(c, &r, o);
    }
    if (xq_vec(c, a, &t)) return -1;
    const uint64_t N = t.n; if (!N || N > 65535) return x_no(c, VU_E_DATA, "a vector of 1 to 65535 numbers was expected");
    if (how == XLA_TOEPLITZ || how == XLA_HANKEL) {                  /* the first column, and the first (HANKEL: last) row */
        const int two = n > 1 && a[1].t != XV_NULL; if (two && xq_vec(c, &a[1], &u)) return -1; if (!two) u = t;
        if (!u.n || xq_mat(c, (uint32_t)N, (uint32_t)u.n, &r)) return c->code ? -1 : x_no(c, VU_E_DATA, "the row is empty");
        for (uint64_t i = 0; i < N; i++) for (uint64_t j = 0; j < u.n; j++) r.v[i * u.n + j] = how == XLA_TOEPLITZ ? (i >= j ? t.v[i - j] : u.v[j - i]) : i + j < N ? t.v[i + j] : two ? u.v[i + j - N + 1] : 0;
        return xq_out(c, &r, o);
    }
    if (how == XLA_VANDER) {
        double up; if (xea_whole(c, a, n, 1, (int64_t)N, 0, 65535, &m) || xea_num(c, a, n, 2, 0, &up) || xq_mat(c, (uint32_t)N, (uint32_t)m, &r)) return -1;
        for (uint64_t i = 0; i < N; i++) { f = 1; for (int64_t j = 0; j < m; j++) { r.v[i * (uint64_t)m + (uint64_t)(up != 0 ? j : m - 1 - j)] = f; f *= t.v[i]; } }
        return xq_out(c, &r, o);
    }
    if (how == XLA_CIRCULANT) { if (xq_mat(c, (uint32_t)N, (uint32_t)N, &r)) return -1; for (uint64_t i = 0; i < N; i++) for (uint64_t j = 0; j < N; j++) r.v[i * N + j] = t.v[(i + N - j) % N]; return xq_out(c, &r, o); }
    if (N < 2 || t.v[0] == 0) return x_no(c, VU_E_DATA, "a polynomial of at least degree 1 was expected, the largest power first");
    if (xq_mat(c, (uint32_t)N - 1, (uint32_t)N - 1, &r)) return -1;
    for (uint64_t j = 0; j + 1 < N; j++) { r.v[j] = -t.v[j + 1] / t.v[0]; if (j) r.v[j * (N - 1) + j - 1] = 1; }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- rows as points: how far apart, how they go together */

enum { XLA_EUCLID, XLA_SQEUCLID, XLA_CITY, XLA_CHEBYSHEV, XLA_MINKOWSKI, XLA_COSINE, XLA_CORRELATION, XLA_CANBERRA, XLA_BRAY, XLA_HAMMING, XLA_JACCARD, XLA_JENSEN };
#define XLA_FAR " euclidean sqeuclidean cityblock chebyshev minkowski cosine correlation canberra braycurtis hamming jaccard jensenshannon "
static double xla_far(int how, const double *x, const double *y, uint64_t n, double p) {
    double s = 0, u = 0, v = 0, mx = 0, my = 0; if (!n) return NAN;
    if (how == XLA_CORRELATION || how == XLA_JENSEN) for (uint64_t k = 0; k < n; k++) { mx += x[k]; my += y[k]; }
    if (how == XLA_CORRELATION) { mx /= (double)n; my /= (double)n; }
    for (uint64_t k = 0; k < n; k++) {
        const double d = x[k] - y[k]; if (isnan(d)) return NAN;
        switch (how) {
        case XLA_EUCLID: case XLA_SQEUCLID: s += d * d; break; case XLA_CITY: s += fabs(d); break; case XLA_CHEBYSHEV: s = fmax(s, fabs(d)); break; case XLA_MINKOWSKI: s += pow(fabs(d), p); break;
        case XLA_COSINE: case XLA_CORRELATION: s += (x[k] - mx) * (y[k] - my); u += (x[k] - mx) * (x[k] - mx); v += (y[k] - my) * (y[k] - my); break;
        case XLA_CANBERRA: { const double e = fabs(x[k]) + fabs(y[k]); if (e > 0) s += fabs(d) / e; break; }
        case XLA_BRAY: s += fabs(d); u += fabs(x[k] + y[k]); break; case XLA_HAMMING: s += d != 0; break; case XLA_JACCARD: { const int e = x[k] != 0, f = y[k] != 0; s += e != f; u += e || f; break; }
        default: { const double e = x[k] / mx, f = y[k] / my, m = (e + f) / 2; if (e < 0 || f < 0) return NAN; if (e > 0) s += e * log(e / m); if (f > 0) s += f * log(f / m); }
        }
    }
    switch (how) { case XLA_EUCLID: return sqrt(s); case XLA_MINKOWSKI: return pow(s, 1 / p); case XLA_COSINE: case XLA_CORRELATION: return u == 0 || v == 0 ? NAN : fmax(0, 1 - s / sqrt(u * v)); case XLA_BRAY: return u == 0 ? NAN : s / u; case XLA_HAMMING: return s / (double)n; case XLA_JACCARD: return u == 0 ? 0 : s / u; case XLA_JENSEN: return sqrt(fmax(0, s / 2)); default: return s; }
}
enum { XLA_CDIST, XLA_DISTANCE, XLA_WASSERSTEIN, XLA_COV, XLA_CORR, XLA_PCA, XLA_ASSIGN };
static int xla_rows(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, r = {0}; int way; double p; XEA_NULL(o)
    switch (how) {
    case XLA_CDIST:
        if (xq_two(c, a, &t)) return -1;
        if (n > 1 && a[1].t != XV_NULL) { if (xq_two(c, &a[1], &u)) return -1; } else u = t;
        if (xea_word(c, a, n, 2, XLA_FAR, 0, &way) || xea_num(c, a, n, 3, 2, &p)) return -1;
        if (t.shape[1] != u.shape[1]) return x_no(c, VU_E_DATA, "the points have %u and %u numbers", t.shape[1], u.shape[1]);
        if ((double)t.shape[0] * (double)u.n > 1e10) return x_no(c, VU_E_LIMIT, "these are too many points for a command");
        if (xq_mat(c, t.shape[0], u.shape[0], &r)) return -1;
        for (uint64_t i = 0; i < t.shape[0]; i++) for (uint64_t j = 0; j < u.shape[0]; j++) r.v[i * u.shape[0] + j] = xla_far(way, t.v + i * t.shape[1], u.v + j * t.shape[1], t.shape[1], p);
        return xq_out(c, &r, o);
    case XLA_DISTANCE: { if (xq_real(c, a, &t) || xq_real(c, &a[1], &u) || xea_word(c, a, n, 2, XLA_FAR, 0, &way) || xea_num(c, a, n, 3, 2, &p)) return -1; if (t.n != u.n) return x_no(c, VU_E_DATA, "the vectors have %llu and %llu numbers", (unsigned long long)t.n, (unsigned long long)u.n); const double z = xla_far(way, t.v, u.v, t.n, p); if (isnan(z)) { *o = xv_null(); return 0; } return xl_give(c, z, o); }
    case XLA_WASSERSTEIN: {                                          /* the area between the two curves of what lies below */
        if (xq_real(c, a, &t) || xq_real(c, &a[1], &u) || xla_full(c, &t) || xla_full(c, &u)) return -1;
        if (!t.n || !u.n) return x_no(c, VU_E_DATA, "a list is empty");
        qsort(t.v, (size_t)t.n, 8, xea_less); qsort(u.v, (size_t)u.n, 8, xea_less); uint64_t i = 0, j = 0; double at = t.v[0] < u.v[0] ? t.v[0] : u.v[0], s = 0;
        while (i < t.n || j < u.n) { const double z = j >= u.n || (i < t.n && t.v[i] <= u.v[j]) ? t.v[i] : u.v[j]; s += (z - at) * fabs((double)i / (double)t.n - (double)j / (double)u.n); at = z; while (i < t.n && t.v[i] == z) i++; while (j < u.n && u.v[j] == z) j++; }
        return xl_give(c, s, o);
    }
    case XLA_COV: case XLA_CORR: {                                   /* every row is one quantity; columns: every column is */
        double ddof = 1, cols; if (xq_real(c, a, &t) || (how == XLA_COV && xea_num(c, a, n, 1, 1, &ddof)) || xea_num(c, a, n, how == XLA_COV ? 2 : 1, 0, &cols)) return -1;
        if (t.nd == 1) { t.nd = 2; t.shape[1] = t.shape[0]; t.shape[0] = 1; cols = 0; }
        if (t.nd != 2 || !t.n) return x_no(c, VU_E_DATA, "a matrix was expected");
        if (cols != 0) { double *z = xla_room(c, t.n); if (!z) return -1; xla_turned(t.v, z, t.shape[0], t.shape[1]); t.v = z; const uint32_t s = t.shape[0]; t.shape[0] = t.shape[1]; t.shape[1] = s; }
        const uint64_t R = t.shape[0], C = t.shape[1]; if (R > 8192) return x_no(c, VU_E_LIMIT, "at most 8192 quantities"); if (xq_mat(c, (uint32_t)R, (uint32_t)R, &r)) return -1;
        for (uint64_t i = 0; i < R; i++) { double s = 0; for (uint64_t k = 0; k < C; k++) s += t.v[i * C + k]; s /= (double)C; for (uint64_t k = 0; k < C; k++) t.v[i * C + k] -= s; }
        for (uint64_t i = 0; i < R; i++) for (uint64_t j = 0; j <= i; j++) { double s = 0; for (uint64_t k = 0; k < C; k++) s += t.v[i * C + k] * t.v[j * C + k]; r.v[i * R + j] = r.v[j * R + i] = how == XLA_CORR ? s : (double)C > ddof ? s / ((double)C - ddof) : NAN; }
        if (how == XLA_CORR) { double *d = xla_room(c, R); if (!d) return -1; for (uint64_t i = 0; i < R; i++) d[i] = sqrt(r.v[i * R + i]); for (uint64_t i = 0; i < R; i++) for (uint64_t j = 0; j < R; j++) r.v[i * R + j] = d[i] == 0 || d[j] == 0 ? NAN : i == j ? 1 : fmax(-1, fmin(1, r.v[i * R + j] / d[i] / d[j])); }
        if (R == 1) r.nd = 0;
        return xq_out(c, &r, o);
    }
    case XLA_PCA: {                                                  /* rows are observations. The largest number of every direction is above 0 */
        static const char *const name[] = {"components", "variance", "ratio", "scores", "mean"}; XTen q[5] = {0}, s = {0}, v = {0}; int64_t k; if (xla_two(c, a, &t)) return -1;
        const uint32_t N = t.shape[0], M = t.shape[1], K = N < M ? N : M; double all = 0; if (N < 2) return x_no(c, VU_E_DATA, "at least two rows are needed");
        if (xea_whole(c, a, n, 1, K, 1, K, &k) || xq_line(c, M, 0, &q[4])) return -1;
        for (uint32_t j = 0; j < M; j++) { double z = 0; for (uint32_t i = 0; i < N; i++) z += t.v[(uint64_t)i * M + j]; q[4].v[j] = z / N; for (uint32_t i = 0; i < N; i++) t.v[(uint64_t)i * M + j] -= z / N; }
        const uint32_t D = (uint32_t)k; if (xq_svd(c, &t, &u, &s, &v) || xq_mat(c, D, M, &q[0]) || xq_line(c, D, 0, &q[1]) || xq_line(c, D, 0, &q[2]) || xq_mat(c, N, D, &q[3])) return -1;
        for (uint32_t i = 0; i < K; i++) all += s.v[i] * s.v[i];
        for (uint32_t i = 0; i < D; i++) { const double *z = v.v + (uint64_t)i * M; double big = 0; for (uint32_t j = 0; j < M; j++) if (fabs(z[j]) > fabs(big) * (1 + 1e-9)) big = z[j]; const double g = big < 0 ? -1 : 1; for (uint32_t j = 0; j < M; j++) q[0].v[(uint64_t)i * M + j] = g * z[j]; for (uint32_t j = 0; j < N; j++) q[3].v[(uint64_t)j * D + i] = g * u.v[(uint64_t)j * K + i] * s.v[i]; q[1].v[i] = s.v[i] * s.v[i] / (N - 1); q[2].v[i] = all > 0 ? s.v[i] * s.v[i] / all : NAN; }
        return xq_parts(c, name, q, 5, o);
    }
    case XLA_ASSIGN: default: {                                      /* every row gets a column of its own, for the least sum (or the largest) */
        static const char *const name[] = {"rows", "columns", "cost"}; XTen q[3] = {0}; if (xla_two(c, a, &t) || xea_num(c, a, n, 1, 0, &p)) return -1;
        const int turn = t.shape[0] > t.shape[1]; const uint32_t N = turn ? t.shape[1] : t.shape[0], M = turn ? t.shape[0] : t.shape[1];
        double *u1 = xla_room(c, 2 * ((uint64_t)N + M + 2) + M + 1), *v1, *least; uint32_t *row = (uint32_t *)xm_get(c->mem, ((uint64_t)M + 1) * 12), *way1, *used; if (!u1 || !row) return x_big(c);
        v1 = u1 + N + 1; least = v1 + M + 1; way1 = row + M + 1; used = way1 + M + 1; memset(row, 0, ((size_t)M + 1) * 12);
        for (uint32_t i = 1; i <= N; i++) {                          /* row i comes in; the shortest way to a column that is free */
            uint32_t j0 = 0; row[0] = i; for (uint32_t j = 0; j <= M; j++) { least[j] = INFINITY; used[j] = 0; }
            do {
                used[j0] = 1; const uint32_t i0 = row[j0]; double d = INFINITY; uint32_t j1 = 0;
                for (uint32_t j = 1; j <= M; j++) if (!used[j]) { const double z = (turn ? t.v[(uint64_t)(j - 1) * N + i0 - 1] : t.v[(uint64_t)(i0 - 1) * M + j - 1]) * (p != 0 ? -1 : 1) - u1[i0] - v1[j]; if (z < least[j]) { least[j] = z; way1[j] = j0; } if (least[j] < d) { d = least[j]; j1 = j; } }
                for (uint32_t j = 0; j <= M; j++) if (used[j]) { u1[row[j]] += d; v1[j] -= d; } else least[j] -= d;
                j0 = j1;
            } while (row[j0]);
            do { const uint32_t j1 = way1[j0]; row[j0] = row[j1]; j0 = j1; } while (j0);
        }
        if (xq_line(c, N, 0, &q[0]) || xq_line(c, N, 0, &q[1]) || xq_new(c, 0, NULL, 0, &q[2])) return -1;
        uint32_t w = 0; if (turn) { for (uint32_t j = 1; j <= M; j++) if (row[j]) { q[0].v[w] = j - 1; q[1].v[w++] = row[j] - 1; } } else for (uint32_t j = 1; j <= M; j++) if (row[j]) { q[0].v[row[j] - 1] = row[j] - 1; q[1].v[row[j] - 1] = j - 1; }
        for (uint32_t i = 0; i < N; i++) q[2].v[0] += t.v[(uint64_t)q[0].v[i] * t.shape[1] + (uint64_t)q[1].v[i]];
        return xq_parts(c, name, q, 3, o);
    }
    }
}

#define X_ALGEBRA_FNS \
    {"mat_exp", 1, 1, 1, XLA_EXP, xla_of}, {"mat_log", 1, 1, 1, XLA_LOG, xla_of}, {"mat_sqrt", 1, 1, 1, XLA_SQRT, xla_of}, {"mat_cos", 1, 1, 1, XLA_COS, xla_of}, {"mat_sin", 1, 1, 1, XLA_SIN, xla_of}, {"mat_cosh", 1, 1, 1, XLA_COSH, xla_of}, {"mat_sinh", 1, 1, 1, XLA_SINH, xla_of}, {"mat_sign", 1, 1, 1, XLA_SIGN, xla_of}, {"mat_power", 2, 2, 1, XLA_POWER, xla_of}, \
    {"mat_schur", 1, 1, 1, XLA_SCHUR, xla_of}, {"mat_hessenberg", 1, 1, 1, XLA_HESSENBERG, xla_of}, {"mat_polar", 1, 1, 1, XLA_POLAR, xla_of}, {"mat_ldl", 1, 1, 1, XLA_LDL, xla_of}, {"mat_eigvals", 1, 1, 1, XLA_EIGVALS, xla_of}, {"mat_svdvals", 1, 1, 1, XLA_SVDVALS, xla_of}, {"mat_slogdet", 1, 1, 1, XLA_SLOGDET, xla_of}, {"mat_logdet", 1, 1, 1, XLA_LOGDET, xla_of}, \
    {"mat_norm", 1, 2, 1, XLA_NORM, xla_of}, {"mat_null_space", 1, 1, 1, XLA_NULL, xla_of}, {"mat_orth", 1, 1, 1, XLA_ORTH, xla_of}, \
    {"mat_lstsq", 2, 2, 1, XLA_LSTSQ, xla_solve}, {"mat_solve_triangular", 2, 4, 1, XLA_TRISOLVE, xla_solve}, {"mat_cholesky_solve", 2, 2, 1, XLA_CHOLSOLVE, xla_solve}, {"mat_sylvester", 3, 3, 1, XLA_SYLVESTER, xla_solve}, {"mat_lyapunov", 2, 2, 1, XLA_LYAPUNOV, xla_solve}, {"mat_dlyapunov", 2, 2, 1, XLA_DLYAPUNOV, xla_solve}, \
    {"mat_care", 4, 4, 1, XLA_CARE, xla_solve}, {"mat_dare", 4, 4, 1, XLA_DARE, xla_solve}, {"mat_geig", 2, 2, 1, XLA_GEIG, xla_solve}, {"mat_procrustes", 2, 2, 1, XLA_PROCRUSTES, xla_solve}, \
    {"mat_kron", 2, 2, 1, XLA_KRON, xla_build}, {"mat_khatri_rao", 2, 2, 1, XLA_KHATRI, xla_build}, {"mat_block_diag", 1, -1, 1, XLA_BLOCKS, xla_build}, {"mat_chain", 1, -1, 1, XLA_CHAIN, xla_build}, {"mat_toeplitz", 1, 2, 1, XLA_TOEPLITZ, xla_build}, {"mat_hankel", 1, 2, 1, XLA_HANKEL, xla_build}, {"mat_circulant", 1, 1, 1, XLA_CIRCULANT, xla_build}, \
    {"mat_vander", 1, 3, 1, XLA_VANDER, xla_build}, {"mat_companion", 1, 1, 1, XLA_COMPANION, xla_build}, {"mat_hilbert", 1, 1, 1, XLA_HILBERT, xla_build}, {"mat_pascal", 1, 1, 1, XLA_PASCAL, xla_build}, {"mat_hadamard", 1, 1, 1, XLA_HADAMARD, xla_build}, \
    {"mat_cdist", 1, 4, 1, XLA_CDIST, xla_rows}, {"vec_distance", 2, 4, 1, XLA_DISTANCE, xla_rows}, {"vec_wasserstein", 2, 2, 1, XLA_WASSERSTEIN, xla_rows}, {"mat_cov", 1, 3, 1, XLA_COV, xla_rows}, {"mat_corr", 1, 2, 1, XLA_CORR, xla_rows}, {"mat_pca", 1, 2, 1, XLA_PCA, xla_rows}, {"mat_assign", 1, 2, 1, XLA_ASSIGN, xla_rows},
#endif
