/* signals.c: Fourier and cosine transforms, windows, filters, spectra, curves through points, polynomials, integrals; what networks are made of, and losses. exec.c includes it behind algebra.c.
 * Written from the usual formulas (Oppenheim and Schafer; de Boor; the papers that name the layers); with the same arguments they give what SciPy, NumPy, PyTorch and TensorFlow give. */
#ifndef VCOL_EXEC_H
typedef int vdb_signals_part_of_vcol_c;
#else

/* ---------------------------------------------------------------- transforms */

/* the Fourier transform of every line along a dimension, in place; t is complex */
static int xsg_fft(XCtx *c, XTen *t, uint32_t ax, int back) {
    uint64_t in = 1, out = 1; const uint64_t m = t->shape[ax]; double *v = xla_room(c, 2 * m), *w = v + m; if (!v) return -1;
    for (uint32_t d = 0; d < t->nd; d++) { if (d < ax) out *= t->shape[d]; if (d > ax) in *= t->shape[d]; }
    for (uint64_t p = 0; p < out; p++) for (uint64_t q = 0; q < in; q++) {
        const uint64_t at = p * m * in + q; for (uint64_t i = 0; i < m; i++) { v[i] = t->v[at + i * in]; w[i] = t->im[at + i * in]; }
        xq_fft(v, w, m, back); for (uint64_t i = 0; i < m; i++) { t->v[at + i * in] = v[i]; t->im[at + i * in] = w[i]; }
    }
    return 0;
}
static int xsg_complex(XCtx *c, XTen *t) { if (t->im) return 0; return (t->im = xla_room(c, t->n)) ? 0 : -1; }
static void xsg_plain(XTen *t) { if (!t->im) return; double top = 0, im = 0; for (uint64_t k = 0; k < t->n; k++) { top = fmax(top, fabs(t->v[k])); im = fmax(im, fabs(t->im[k])); } if (im <= 1e-13 * top || im == 0) t->im = NULL; }
/* how: 1: the usual scale that keeps lengths (orthonormal). DCT-II of one line through one Fourier transform (Makhoul), and back */
static int xsg_dct(XCtx *c, const double *v, uint64_t m, double *z, uint64_t k, void *with) {
    const int *w = (const int *)with, back = w[0], ortho = w[1]; double *re = (double *)malloc((size_t)m * 16 + 16), *im = re + m; (void)k; if (!re) return x_big(c);
    if (!back) {
        for (uint64_t i = 0; i < m; i++) re[i % 2 ? m - 1 - i / 2 : i / 2] = v[i];
        for (uint64_t i = 0; i < m; i++) im[i] = 0;
        xq_fft(re, im, m, 0);
        for (uint64_t i = 0; i < m; i++) { const double t = XEA_PI * (double)i / (2 * (double)m); z[i] = 2 * (re[i] * cos(t) + im[i] * sin(t)); if (ortho) z[i] *= i ? sqrt(1 / (2.0 * (double)m)) : sqrt(1 / (4.0 * (double)m)); }
    } else {
        for (uint64_t i = 0; i < m; i++) z[i] = ortho ? v[i] / (i ? sqrt(1 / (2.0 * (double)m)) : sqrt(1 / (4.0 * (double)m))) : v[i];
        for (uint64_t i = 0; i < m; i++) { const double t = XEA_PI * (double)i / (2 * (double)m), x = z[i] / 2, y = i ? -z[m - i] / 2 : 0; re[i] = x * cos(t) - y * sin(t); im[i] = x * sin(t) + y * cos(t); }
        xq_fft(re, im, m, 1);
        for (uint64_t i = 0; i < m; i++) z[i] = re[i % 2 ? m - 1 - i / 2 : i / 2];
    }
    free(re); return 0;
}
enum { XSG_RFFT, XSG_IRFFT, XSG_FFT2, XSG_IFFT2, XSG_SHIFT, XSG_UNSHIFT, XSG_FREQ, XSG_RFREQ, XSG_DCT, XSG_IDCT, XSG_HILBERT, XSG_ENVELOPE };
static int xsg_transform(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, r = {0}; int64_t m; uint32_t ax; double f; XEA_NULL(o)
    if (how == XSG_FREQ || how == XSG_RFREQ) {
        if (xq_int(c, a, 1, 1 << 28, &m) || xea_num(c, a, n, 1, 1, &f) || xq_line(c, (uint64_t)(how == XSG_FREQ ? m : m / 2 + 1), 0, &r)) return -1;
        for (uint64_t k = 0; k < r.n; k++) r.v[k] = (double)(how == XSG_FREQ && (int64_t)k > (m - 1) / 2 ? (int64_t)k - m : (int64_t)k) / ((double)m * f);
        return xq_out(c, &r, o);
    }
    if (how == XSG_DCT || how == XSG_IDCT) { int w[2]; double plain; if (xq_real(c, a, &t) || xea_ax(c, a, n, 1, t.nd, t.nd - 1, &ax) || xea_num(c, a, n, 2, 0, &plain)) return -1; w[0] = how == XSG_IDCT; w[1] = plain == 0; return xea_lines(c, &t, ax, t.shape[ax], xsg_dct, w, &r) ? -1 : xq_out(c, &r, o); }
    if (xq_in(c, a, &t)) return -1;
    if (!t.nd || !t.n) return x_no(c, VU_E_DATA, "a list was expected");
    if (how == XSG_SHIFT || how == XSG_UNSHIFT) {                    /* 0 goes to the middle, in all dimensions or in one */
        uint32_t only = 0; const int one = n > 1 && a[1].t != XV_NULL; uint32_t pos[XQ_DIMS] = {0}; if ((one && xq_axis(c, &a[1], t.nd, &only)) || xq_like(c, &t, &r)) return -1;
        for (uint64_t k = 0; k < t.n; k++) { uint64_t at = 0; for (uint32_t d = 0; d < t.nd; d++) { const uint32_t s = t.shape[d], h = one && d != only ? 0 : how == XSG_SHIFT ? s / 2 : (s + 1) / 2; at = at * s + (pos[d] + h) % s; } r.v[at] = t.v[k]; if (t.im) r.im[at] = t.im[k]; for (uint32_t d = t.nd; d-- > 0;) { if (++pos[d] < t.shape[d]) break; pos[d] = 0; } }
        return xq_out(c, &r, o);
    }
    if (how == XSG_FFT2 || how == XSG_IFFT2) { if (t.nd < 2) return x_no(c, VU_E_DATA, "a matrix was expected"); if (xsg_complex(c, &t) || xsg_fft(c, &t, t.nd - 1, how == XSG_IFFT2) || xsg_fft(c, &t, t.nd - 2, how == XSG_IFFT2)) return -1; xq_calm(&t); if (how == XSG_IFFT2) xsg_plain(&t); return xq_out(c, &t, o); }
    const uint64_t L = t.shape[t.nd - 1], lines = t.n / L; uint32_t shape[XQ_DIMS] = {0}; memcpy(shape, t.shape, sizeof shape);
    if (how == XSG_IRFFT) {                                          /* half a spectrum -> real numbers, 2 (m - 1) of them unless it is said */
        if (xsg_complex(c, &t) || xea_whole(c, a, n, 1, 2 * ((int64_t)L - 1), 1, 1 << 28, &m)) return -1;
        if (m < 1) return x_no(c, VU_E_DATA, "say how many numbers there shall be");
        shape[t.nd - 1] = (uint32_t)m; if (xq_new(c, t.nd, shape, 1, &r)) return -1;
        for (uint64_t p = 0; p < lines; p++) for (uint64_t k = 0; k <= (uint64_t)m / 2 && k < L; k++) { const double x = t.v[p * L + k], y = k && 2 * k != (uint64_t)m ? t.im[p * L + k] : 0; r.v[p * (uint64_t)m + k] = x; r.im[p * (uint64_t)m + k] = y; if (k) { r.v[(p + 1) * (uint64_t)m - k] = x; r.im[(p + 1) * (uint64_t)m - k] = -y; } }
        if (xsg_fft(c, &r, t.nd - 1, 1)) return -1;
        r.im = NULL; xq_calm(&r); return xq_out(c, &r, o);
    }
    if (t.im) return x_no(c, VU_E_DATA, "real numbers are needed here, these are complex");
    if (xsg_complex(c, &t) || xsg_fft(c, &t, t.nd - 1, 0)) return -1;
    if (how == XSG_RFFT) { shape[t.nd - 1] = (uint32_t)(L / 2 + 1); if (xq_new(c, t.nd, shape, 1, &r)) return -1; for (uint64_t p = 0; p < lines; p++) { memcpy(r.v + p * (L / 2 + 1), t.v + p * L, (size_t)(L / 2 + 1) * 8); memcpy(r.im + p * (L / 2 + 1), t.im + p * L, (size_t)(L / 2 + 1) * 8); } xq_calm(&r); return xq_out(c, &r, o); }
    for (uint64_t p = 0; p < lines; p++) for (uint64_t k = 1; k < L; k++) { const double g = 2 * k < L ? 2 : 2 * k == L ? 1 : 0; t.v[p * L + k] *= g; t.im[p * L + k] *= g; }      /* only turning one way: the analytic signal */
    if (xsg_fft(c, &t, t.nd - 1, 1)) return -1;
    if (how == XSG_ENVELOPE) { for (uint64_t k = 0; k < t.n; k++) t.v[k] = hypot(t.v[k], t.im[k]); t.im = NULL; }
    xq_calm(&t); return xq_out(c, &t, o);
}

/* ---------------------------------------------------------------- windows and filters */

#define XSG_WINDOWS " hann hamming blackman blackmanharris nuttall flattop bartlett triang boxcar cosine parzen bohman kaiser gaussian tukey exponential "
static int xsg_window(XCtx *c, int kind, uint64_t n, double p, double *w) {
    static const double cs[6][5] = {{0.5, 0.5}, {0.54, 0.46}, {0.42, 0.5, 0.08}, {0.35875, 0.48829, 0.14128, 0.01168}, {0.3635819, 0.4891775, 0.1365995, 0.0106411}, {0.21557895, 0.41663158, 0.277263158, 0.083578947, 0.006947368}};
    const double N = (double)n, mid = (N - 1) / 2;
    if (kind >= 13 && !(p > 0) && kind != 14) return x_no(c, VU_E_DATA, "this window needs a number above 0");
    for (uint64_t k = 0; k < n; k++) {
        const double i = (double)k, far = fabs(i - mid), u = n > 1 ? far / mid : 0; double z = 0;
        if (n == 1) { w[0] = 1; break; }
        if (kind < 6) { for (int j = 0; j < 5; j++) z += (j & 1 ? -1 : 1) * cs[kind][j] * cos(2 * XEA_PI * j * i / (N - 1)); }
        else switch (kind) {
        case 6: z = 1 - u; break; case 7: z = 1 - far / (n % 2 ? (N + 1) / 2 : N / 2); break; case 8: z = 1; break; case 9: z = sin(XEA_PI / N * (i + 0.5)); break;
        case 10: { const double q = far / (N / 2); z = far > (N - 1) / 4 ? 2 * pow(1 - q, 3) : 1 - 6 * q * q + 6 * q * q * q; break; }
        case 11: z = k == 0 || k + 1 == n ? 0 : (1 - u) * cos(XEA_PI * u) + sin(XEA_PI * u) / XEA_PI; break; case 12: z = xea_bessel_i(0, p * sqrt(fmax(0, 1 - u * u)), 0) / xea_bessel_i(0, p, 0); break;
        case 13: z = exp(-far * far / (2 * p * p)); break; case 14: { const double q = p <= 0 ? 0 : fmin(p, 1), e = fmin(i, N - 1 - i); z = q > 0 && e < q * (N - 1) / 2 ? (1 + cos(XEA_PI * (2 * e / (q * (N - 1)) - 1))) / 2 : 1; break; }
        default: z = exp(-far / p);
        }
        w[k] = z;
    }
    return 0;
}
/* 1 / (a0 + a1 z^-1 ..) (b0 + b1 z^-1 ..), direct form II turned; z: the state, m - 1 numbers */
static void xsg_run(const double *b, const double *a, uint64_t m, double *z, const double *x, double *y, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) { const double u = x[i], v = b[0] * u + (m > 1 ? z[0] : 0); for (uint64_t k = 1; k < m; k++) z[k - 1] = b[k] * u - a[k] * v + (k + 1 < m ? z[k] : 0); y[i] = v; }
}
typedef struct { double *b, *a, *z, *w; uint64_t m; int both; } XsgFilter;
static int xsg_filtered(XCtx *c, const double *v, uint64_t n, double *y, uint64_t k, void *with) {
    XsgFilter *f = (XsgFilter *)with; (void)k; if (!f->both) { memset(f->z, 0, (size_t)f->m * 8); xsg_run(f->b, f->a, f->m, f->z, v, y, n); return 0; }
    /* there and back: the ends go on turned around their last point, and the filter begins as if it had been at rest there */
    const uint64_t pad = 3 * f->m; if (n <= pad) return x_no(c, VU_E_DATA, "more than %llu numbers are needed for this filter", (unsigned long long)pad);
    const uint64_t N = n + 2 * pad; double *x = f->w, sa = 0, sb = 0; if (!x && !(x = f->w = xla_room(c, N))) return -1;
    for (uint64_t i = 0; i < pad; i++) { x[i] = 2 * v[0] - v[pad - i]; x[pad + n + i] = 2 * v[n - 1] - v[n - 2 - i]; }
    memcpy(x + pad, v, (size_t)n * 8);
    for (uint64_t i = 0; i < f->m; i++) { sa += f->a[i]; sb += f->b[i]; }
    if (sa == 0) return x_no(c, VU_E_DATA, "this filter never comes to rest");
    for (int turn = 0; turn < 2; turn++) {
        const double g = sb / sa, s = x[0]; for (uint64_t i = 0; i + 1 < f->m; i++) { double q = 0; for (uint64_t j = i + 1; j < f->m; j++) q += f->b[j] - f->a[j] * g; f->z[i] = q * s; }
        xsg_run(f->b, f->a, f->m, f->z, x, x, N);
        for (uint64_t i = 0, j = N - 1; i < j; i++, j--) { const double q = x[i]; x[i] = x[j]; x[j] = q; }
    }
    memcpy(y, x + pad, (size_t)n * 8); return 0;
}
static int xsg_ba(XCtx *c, const XVal *a, XsgFilter *f) {
    XTen b = {0}, d = {0}; memset(f, 0, sizeof *f); if (xq_vec(c, a, &b) || xq_vec(c, &a[1], &d)) return -1;
    if (!b.n || !d.n || d.v[0] == 0 || b.n > 4096 || d.n > 4096) return x_no(c, VU_E_DATA, "a filter has two lists, b and a, and the first number of a is not 0");
    f->m = b.n > d.n ? b.n : d.n; if (!(f->b = xla_room(c, 3 * f->m))) return -1; f->a = f->b + f->m; f->z = f->a + f->m;
    for (uint64_t k = 0; k < b.n; k++) f->b[k] = b.v[k] / d.v[0];
    for (uint64_t k = 0; k < d.n; k++) f->a[k] = d.v[k] / d.v[0];
    return 0;
}
/* the polynomial with these zeros, the largest power first; only the real parts, since they come in pairs */
static void xsg_poly(const XsZ *z, int n, double *p) {
    XsZ q[130]; memset(q, 0, sizeof q); q[0].re = 1; for (int k = 0; k < n; k++) for (int j = k + 1; j > 0; j--) { const XsZ w = xs_zmul(q[j - 1], z[k]); q[j].re -= w.re; q[j].im -= w.im; }
    for (int k = 0; k <= n; k++) p[k] = q[k].re;
}
/* BUTTER(order, frequency or [low, high], kind, rate): poles on a circle, moved to the band, and brought over by z = (4 + s) / (4 - s) */
static int xsg_butter(XCtx *c, const XVal *a, uint32_t n, XVal *o) {
    static const char *const name[] = {"b", "a"}; int64_t N; int kind; XTen w = {0}, r[2] = {0}; double fs, u[2] = {0, 0}; XsZ p[64], z[64]; int np = 0, nz = 0; double k = 1;
    if (xq_int(c, a, 1, 30, &N) || xq_real(c, &a[1], &w) || xea_word(c, a, n, 2, " low high band stop ", 0, &kind) || xea_num(c, a, n, 3, 2, &fs)) return -1;
    if (w.n != (kind > 1 ? 2u : 1u)) return x_no(c, VU_E_DATA, kind > 1 ? "two frequencies are needed: [low, high]" : "one frequency is needed");
    for (uint64_t i = 0; i < w.n; i++) { const double g = w.v[i] / (fs / 2); if (!(g > 0 && g < 1)) return x_no(c, VU_E_DATA, "a frequency lies between 0 and half the rate"); u[i] = 4 * tan(XEA_PI * g / 2); }
    if (kind > 1 && u[1] <= u[0]) return x_no(c, VU_E_DATA, "the second frequency must be above the first");
    const double wo = kind > 1 ? sqrt(u[0] * u[1]) : u[0], bw = u[1] - u[0];
    for (int64_t i = 0; i < N; i++) {
        const double t = XEA_PI * (double)(2 * i - N + 1) / (2 * (double)N); XsZ q = {-cos(t), 2 * i - N + 1 == 0 ? 0 : -sin(t)};
        if (kind == 0) p[np++] = (XsZ){q.re * wo, q.im * wo};
        else if (kind == 1) p[np++] = xs_zdiv((XsZ){wo, 0}, q);
        else {
            q = kind == 2 ? (XsZ){q.re * bw / 2, q.im * bw / 2} : xs_zdiv((XsZ){bw / 2, 0}, q);
            XsZ s = xs_zmul(q, q); s.re -= wo * wo; s = xs_zpow(s, 0.5); p[np++] = (XsZ){q.re + s.re, q.im + s.im}; p[np++] = (XsZ){q.re - s.re, q.im - s.im};
        }
    }
    if (kind == 0) k = pow(wo, (double)N);
    if (kind == 2) k = pow(bw, (double)N);
    if (kind == 1 || kind == 2) for (int64_t i = 0; i < N; i++) z[nz++] = (XsZ){0, 0};
    if (kind == 3) for (int64_t i = 0; i < N; i++) { z[nz++] = (XsZ){0, wo}; z[nz++] = (XsZ){0, -wo}; }
    XsZ g = {k, 0}; for (int i = 0; i < nz; i++) { const XsZ d = {4 - z[i].re, -z[i].im}; g = xs_zmul(g, d); z[i] = xs_zdiv((XsZ){4 + z[i].re, z[i].im}, d); }
    for (int i = 0; i < np; i++) { const XsZ d = {4 - p[i].re, -p[i].im}; g = xs_zdiv(g, d); p[i] = xs_zdiv((XsZ){4 + p[i].re, p[i].im}, d); }
    while (nz < np) z[nz++] = (XsZ){-1, 0};
    if (xq_line(c, (uint64_t)np + 1, 0, &r[0]) || xq_line(c, (uint64_t)np + 1, 0, &r[1])) return -1;
    xsg_poly(z, np, r[0].v); xsg_poly(p, np, r[1].v); for (int i = 0; i <= np; i++) r[0].v[i] *= g.re;
    return xq_parts(c, name, r, 2, o);
}
/* least squares through polynomials that stand upright to each other: h[i][j]: how much point j gives to the smoothed point i */
static int xsg_savgol(XCtx *c, const double *v, uint64_t n, double *z, uint64_t k, void *with) {
    const XsgFilter *f = (const XsgFilter *)with; const uint64_t w = f->m, h = w / 2; (void)c; (void)k;
    for (uint64_t i = 0; i < n; i++) { const uint64_t s = i < h ? 0 : i + h >= n ? n - w : i - h; double q = 0; for (uint64_t j = 0; j < w; j++) q += f->b[(i - s) * w + j] * v[s + j]; z[i] = q; }
    return 0;
}
static int xsg_median(XCtx *c, const double *v, uint64_t n, double *z, uint64_t k, void *with) {
    const XsgFilter *f = (const XsgFilter *)with; const int64_t w = (int64_t)f->m, h = w / 2; (void)c; (void)k;
    for (int64_t i = 0; i < (int64_t)n; i++) { for (int64_t j = 0; j < w; j++) { const int64_t q = i - h + j; f->b[j] = q >= 0 && q < (int64_t)n ? v[q] : 0; } z[i] = xea_fold(XEA_MEDIAN, f->b, (uint64_t)w, 0); }
    return 0;
}
static int xsg_detrend(XCtx *c, const double *v, uint64_t n, double *z, uint64_t k, void *with) {
    const int flat = *(const int *)with; double s = 0, p = 0, q = 0; const double mid = ((double)n - 1) / 2; (void)c; (void)k;
    for (uint64_t i = 0; i < n; i++) { s += v[i]; p += ((double)i - mid) * v[i]; q += ((double)i - mid) * ((double)i - mid); }
    s /= (double)n; for (uint64_t i = 0; i < n; i++) z[i] = v[i] - s - (flat || q == 0 ? 0 : p / q * ((double)i - mid));
    return 0;
}
static int xsg_unwrap(XCtx *c, const double *v, uint64_t n, double *z, uint64_t k, void *with) {
    double off = 0; (void)c; (void)k; (void)with; const double turn = 2 * XEA_PI;
    for (uint64_t i = 0; i < n; i++) { if (i) { const double d = v[i] - v[i - 1]; double m = xea_mod(d + XEA_PI, turn) - XEA_PI; if (m == -XEA_PI && d > 0) m = XEA_PI; if (fabs(d) >= XEA_PI) off += m - d; } z[i] = v[i] + off; }
    return 0;
}
/* another number of points for the same time, by cutting or filling the spectrum */
static int xsg_resample(XCtx *c, const double *v, uint64_t n, double *z, uint64_t m, void *with) {
    const uint64_t N = n < m ? n : m; double *b = (double *)calloc((size_t)(n + m) * 2 + 2, 8), *re, *im, *r2, *i2; (void)with; if (!b) return x_big(c);
    re = b; im = re + n; r2 = im + n; i2 = r2 + m; memcpy(re, v, (size_t)n * 8); xq_fft(re, im, n, 0);
    for (uint64_t k = 0; k <= N / 2; k++) { double x = re[k], y = im[k]; if (N % 2 == 0 && k == N / 2 && n != m) { x *= m < n ? 2 : 0.5; y *= m < n ? 2 : 0.5; } if (k == 0 || 2 * k == m) y = 0; r2[k] = x; i2[k] = y; if (k) { r2[m - k] = x; i2[m - k] = -y; } }
    xq_fft(r2, i2, m, 1); for (uint64_t k = 0; k < m; k++) z[k] = r2[k] * (double)m / (double)n;
    free(b); return 0;
}
/* the power of every frequency: parts of `size`, half over each other, without their mean, with a window. One part: all of it, without a window */
static int xsg_power(XCtx *c, const XVal *a, uint32_t n, int welch, XVal *o) {
    static const char *const name[] = {"frequencies", "power"}; XTen t = {0}, r[2] = {0}; double fs; int64_t m; int kind = 8; if (xq_vec(c, a, &t) || xla_full(c, &t) || xea_num(c, a, n, 1, 1, &fs)) return -1;
    if (t.n < 2 || !(fs > 0)) return x_no(c, VU_E_DATA, "at least two numbers and a rate above 0 are needed");
    m = (int64_t)t.n; if (welch && (xea_whole(c, a, n, 2, t.n < 256 ? (int64_t)t.n : 256, 2, (int64_t)t.n, &m) || xea_word(c, a, n, 3, XSG_WINDOWS, 0, &kind))) return -1;
    const uint64_t N = (uint64_t)m, step = N - N / 2, half = N / 2 + 1; double *w = xla_room(c, 3 * N + 1), *re, *im, ss = 0; if (!w || xq_line(c, half, 0, &r[0]) || xq_line(c, half, 0, &r[1])) return -1;
    re = w + N + 1; im = re + N; if (xsg_window(c, kind, kind == 8 ? N : N + 1, kind == 12 ? 14 : kind == 13 ? (double)N / 6 : 0.5, w)) return -1;      /* one more, and the last one left out: a window that goes on */
    for (uint64_t k = 0; k < N; k++) ss += w[k] * w[k];
    uint64_t parts = 0;
    for (uint64_t s = 0; s + N <= t.n; s += step, parts++) { double mean = 0; for (uint64_t k = 0; k < N; k++) mean += t.v[s + k]; mean /= (double)N; for (uint64_t k = 0; k < N; k++) { re[k] = (t.v[s + k] - mean) * w[k]; im[k] = 0; } xq_fft(re, im, N, 0); for (uint64_t k = 0; k < half; k++) r[1].v[k] += (re[k] * re[k] + im[k] * im[k]) * (k == 0 || 2 * k == N ? 1 : 2); if (!welch) { parts++; break; } }
    for (uint64_t k = 0; k < half; k++) { r[1].v[k] /= (double)parts * fs * ss; r[0].v[k] = (double)k * fs / (double)N; }
    return xq_parts(c, name, r, 2, o);
}
/* the tops of a curve: FIND_PEAKS(list, height, distance, prominence) */
static int xsg_peaks(XCtx *c, const XVal *a, uint32_t n, XVal *o) {
    static const char *const name[] = {"places", "heights", "prominences"}; XTen t = {0}, r[3] = {0}; double high, far, prom; uint64_t m = 0; if (xq_vec(c, a, &t) || xea_num(c, a, n, 1, -INFINITY, &high) || xea_num(c, a, n, 2, 1, &far) || xea_num(c, a, n, 3, 0, &prom)) return -1;
    XeaKey *p = (XeaKey *)xm_get(c->mem, (t.n + 1) * sizeof *p); if (!p) return x_big(c); const double *v = t.v;
    for (uint64_t i = 1; i + 1 < t.n; i++) if (v[i - 1] < v[i]) { uint64_t e = i + 1; while (e + 1 < t.n && v[e] == v[i]) e++; if (v[e] < v[i]) { const uint64_t mid = (i + e - 1) / 2; if (v[i] >= high) p[m++] = (XeaKey){v[i], mid}; i = e - 1; } }
    if (far > 1 && m) {                                              /* the highest ones stay */
        XeaKey *by = (XeaKey *)xm_get(c->mem, m * sizeof *by); uint8_t *off = (uint8_t *)xm_get(c->mem, m); if (!by || !off) return x_big(c); memset(off, 0, (size_t)m); const double d = ceil(far);
        for (uint64_t i = 0; i < m; i++) by[i] = (XeaKey){p[i].v, i};
        qsort(by, (size_t)m, sizeof *by, xea_up);
        for (uint64_t k = m; k-- > 0;) { const uint64_t i = by[k].i; if (off[i]) continue; for (uint64_t j = i; j-- > 0 && (double)(p[i].i - p[j].i) < d;) off[j] = 1; for (uint64_t j = i + 1; j < m && (double)(p[j].i - p[i].i) < d; j++) off[j] = 1; }
        uint64_t w = 0; for (uint64_t i = 0; i < m; i++) if (!off[i]) p[w++] = p[i]; m = w;
    }
    double *q = xla_room(c, m + 1); if (!q) return -1; uint64_t w = 0;
    for (uint64_t i = 0; i < m; i++) {                               /* how far down one has to go before it goes up higher */
        double lo = p[i].v, hi = p[i].v; for (uint64_t j = p[i].i + 1; j-- > 0 && v[j] <= p[i].v;) if (v[j] < lo) lo = v[j]; for (uint64_t j = p[i].i; j < t.n && v[j] <= p[i].v; j++) if (v[j] < hi) hi = v[j];
        const double z = p[i].v - fmax(lo, hi); if (z >= prom) { q[w] = z; p[w++] = p[i]; }
    }
    for (int k = 0; k < 3; k++) if (xq_line(c, w, 0, &r[k])) return -1;
    for (uint64_t i = 0; i < w; i++) { r[0].v[i] = (double)p[i].i; r[1].v[i] = p[i].v; r[2].v[i] = q[i]; }
    return xq_parts(c, name, r, 3, o);
}
enum { XSG_WINDOW, XSG_FILTER, XSG_FILTFILT, XSG_BUTTER, XSG_FIRWIN, XSG_FREQZ, XSG_SAVGOL, XSG_MEDFILT, XSG_DETREND, XSG_UNWRAP, XSG_RESAMPLE, XSG_PERIODOGRAM, XSG_WELCH, XSG_PEAKS, XSG_CORRELATE, XSG_CONVOLVE };
static int xsg_signal(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, r = {0}; int64_t m, k; int kind; double p; uint32_t ax; XsgFilter f; XEA_NULL(o)
    switch (how) {
    case XSG_WINDOW: {                                               /* kind, how many, its number, goes on */
        double on; if (xea_word(c, a, n, 0, XSG_WINDOWS, 0, &kind) || xq_int(c, &a[1], 1, 1 << 26, &m) || xea_num(c, a, n, 2, kind == 12 ? 14 : kind == 13 ? (double)m / 6 : kind == 14 ? 0.5 : 1, &p) || xea_num(c, a, n, 3, 0, &on)) return -1;
        const uint64_t N = (uint64_t)m + (on != 0 && m > 1); if (xq_line(c, N, 0, &r) || xsg_window(c, kind, N, p, r.v)) return -1; r.n = (uint64_t)m; r.shape[0] = (uint32_t)m; return xq_out(c, &r, o);
    }
    case XSG_FILTER: case XSG_FILTFILT: if (xsg_ba(c, a, &f) || xq_real(c, &a[2], &t) || xea_ax(c, a, n, 3, t.nd, t.nd - 1, &ax)) return -1; f.both = how == XSG_FILTFILT; return xea_lines(c, &t, ax, t.shape[ax], xsg_filtered, &f, &r) ? -1 : xq_out(c, &r, o);
    case XSG_BUTTER: return xsg_butter(c, a, n, o);
    case XSG_PERIODOGRAM: case XSG_WELCH: return xsg_power(c, a, n, how == XSG_WELCH, o);
    case XSG_PEAKS: return xsg_peaks(c, a, n, o);
    case XSG_FIRWIN: {                                               /* how many, frequency or [low, high], kind, rate, window */
        double fs, e[4]; int win, ne = 0; if (xq_int(c, a, 1, 1 << 20, &m) || xq_real(c, &a[1], &u) || xea_word(c, a, n, 2, " low high band stop ", 0, &kind) || xea_num(c, a, n, 3, 2, &fs) || xea_word(c, a, n, 4, XSG_WINDOWS, 1, &win) || xq_line(c, (uint64_t)m, 0, &r)) return -1;
        if (u.n != (kind > 1 ? 2u : 1u)) return x_no(c, VU_E_DATA, kind > 1 ? "two frequencies are needed: [low, high]" : "one frequency is needed");
        for (uint64_t i = 0; i < u.n; i++) if (!((u.v[i] /= fs / 2) > 0 && u.v[i] < 1) || (i && u.v[1] <= u.v[0])) return x_no(c, VU_E_DATA, "frequencies lie between 0 and half the rate, the lower one first");
        if (kind & 1 && m % 2 == 0) return x_no(c, VU_E_DATA, "this kind needs an odd number");
        if (kind == 0 || kind == 3) e[ne++] = 0;
        e[ne++] = u.v[0]; if (kind > 1) e[ne++] = u.v[1]; if (kind & 1) e[ne++] = 1;
        if (xsg_window(c, win, (uint64_t)m, win == 12 ? 14 : win == 13 ? (double)m / 6 : 0.5, r.v)) return -1;
        const double at = kind == 1 ? 1 : kind == 2 ? (e[0] + e[1]) / 2 : 0; double s = 0;
        for (int64_t i = 0; i < m; i++) { const double x = (double)i - (double)(m - 1) / 2; double h = 0; for (int j = 0; j + 1 < ne; j += 2) h += x == 0 ? e[j + 1] - e[j] : (sin(XEA_PI * x * e[j + 1]) - sin(XEA_PI * x * e[j])) / (XEA_PI * x); r.v[i] *= h; s += r.v[i] * cos(XEA_PI * x * at); }
        for (int64_t i = 0; i < m; i++) r.v[i] /= s;
        return xq_out(c, &r, o);
    }
    case XSG_FREQZ: {                                                /* what a filter does to every frequency */
        static const char *const name[] = {"w", "h"}; XTen q[2] = {0}; if (xsg_ba(c, a, &f) || xea_whole(c, a, n, 2, 512, 1, 1 << 20, &m) || xq_line(c, (uint64_t)m, 0, &q[0]) || xq_line(c, (uint64_t)m, 1, &q[1])) return -1;
        for (int64_t i = 0; i < m; i++) { const double w = XEA_PI * (double)i / (double)m; XsZ x = {0, 0}, y = {0, 0}; for (uint64_t j = 0; j < f.m; j++) { const double co = cos(w * (double)j), si = -sin(w * (double)j); x.re += f.b[j] * co; x.im += f.b[j] * si; y.re += f.a[j] * co; y.im += f.a[j] * si; } const XsZ z = xs_zdiv(x, y); q[0].v[i] = w; q[1].v[i] = z.re; q[1].im[i] = z.im; }
        return xq_parts(c, name, q, 2, o);
    }
    case XSG_SAVGOL: {
        if (xq_real(c, a, &t) || xq_int(c, &a[1], 1, 2001, &m) || xq_int(c, &a[2], 0, 30, &k) || xea_ax(c, a, n, 3, t.nd, t.nd - 1, &ax)) return -1;
        if (m % 2 == 0 || k >= m || m > t.shape[ax]) return x_no(c, VU_E_DATA, "the window is odd, larger than the degree, and not longer than the list");
        const uint64_t w = (uint64_t)m; double *q = xla_room(c, w * (uint64_t)(k + 1)); memset(&f, 0, sizeof f); f.m = w; if (!q || !(f.b = xla_room(c, w * w))) return -1;
        for (int64_t d = 0; d <= k; d++) { double *z = q + (uint64_t)d * w; for (uint64_t j = 0; j < w; j++) z[j] = d ? (w > 1 ? 2 * (double)j / (double)(w - 1) - 1 : 0) * z[(int64_t)j - m] : 1; for (int twice = 0; twice < 2; twice++) for (int64_t e = 0; e < d; e++) { double s = 0; for (uint64_t j = 0; j < w; j++) s += z[j] * q[(uint64_t)e * w + j]; for (uint64_t j = 0; j < w; j++) z[j] -= s * q[(uint64_t)e * w + j]; } double s = 0; for (uint64_t j = 0; j < w; j++) s += z[j] * z[j]; s = sqrt(s); for (uint64_t j = 0; j < w; j++) z[j] /= s; }
        for (uint64_t i = 0; i < w; i++) for (uint64_t j = 0; j < w; j++) for (int64_t d = 0; d <= k; d++) f.b[i * w + j] += q[(uint64_t)d * w + i] * q[(uint64_t)d * w + j];
        return xea_lines(c, &t, ax, t.shape[ax], xsg_savgol, &f, &r) ? -1 : xq_out(c, &r, o);
    }
    case XSG_MEDFILT: if (xq_real(c, a, &t) || xea_whole(c, a, n, 1, 3, 1, 9999, &m) || xea_ax(c, a, n, 2, t.nd, t.nd - 1, &ax)) return -1; if (m % 2 == 0) return x_no(c, VU_E_DATA, "the window must be odd");
        if ((double)t.n * (double)m > 1e9) return x_no(c, VU_E_LIMIT, "this window is too large for so many numbers");
        memset(&f, 0, sizeof f); f.m = (uint64_t)m; if (!(f.b = xla_room(c, f.m))) return -1; return xea_lines(c, &t, ax, t.shape[ax], xsg_median, &f, &r) ? -1 : xq_out(c, &r, o);
    case XSG_DETREND: if (xq_real(c, a, &t) || xea_word(c, a, n, 1, " linear constant ", 0, &kind) || xea_ax(c, a, n, 2, t.nd, t.nd - 1, &ax)) return -1; return xea_lines(c, &t, ax, t.shape[ax], xsg_detrend, &kind, &r) ? -1 : xq_out(c, &r, o);
    case XSG_UNWRAP: if (xq_real(c, a, &t) || xea_ax(c, a, n, 1, t.nd, t.nd - 1, &ax)) return -1; return xea_lines(c, &t, ax, t.shape[ax], xsg_unwrap, NULL, &r) ? -1 : xq_out(c, &r, o);
    case XSG_RESAMPLE: if (xq_real(c, a, &t) || xq_int(c, &a[1], 1, 1 << 26, &m) || xea_ax(c, a, n, 2, t.nd, t.nd - 1, &ax)) return -1; if (!t.n) return x_no(c, VU_E_DATA, "the list is empty"); return xea_lines(c, &t, ax, (uint64_t)m, xsg_resample, NULL, &r) ? -1 : xq_out(c, &r, o);
    case XSG_CORRELATE: case XSG_CONVOLVE: default: {                /* two vectors or two matrices, and how much of it: full same valid */
        if (xq_real(c, a, &t) || xq_real(c, &a[1], &u) || xea_word(c, a, n, 2, " full same valid ", 0, &kind)) return -1;
        const uint32_t nd = t.nd; if (nd != u.nd || !nd || nd > 2 || !t.n || !u.n) return x_no(c, VU_E_DATA, "two vectors or two matrices were expected");
        const uint64_t H = nd == 2 ? t.shape[0] : 1, W = t.shape[nd - 1], h = nd == 2 ? u.shape[0] : 1, w = u.shape[nd - 1]; if (kind == 2 && (h > H || w > W)) return x_no(c, VU_E_DATA, "the second is larger than the first");
        if ((double)t.n * (double)u.n > 1e11) return x_no(c, VU_E_LIMIT, "these are too large for a command");
        if (how == XSG_CORRELATE) for (uint64_t i = 0, j = u.n - 1; i < j; i++, j--) { const double z = u.v[i]; u.v[i] = u.v[j]; u.v[j] = z; }
        const uint64_t Y = kind == 0 ? H + h - 1 : kind == 1 ? H : H - h + 1, X = kind == 0 ? W + w - 1 : kind == 1 ? W : W - w + 1, y0 = kind == 0 ? 0 : kind == 1 ? (h - 1) / 2 : h - 1, x0 = kind == 0 ? 0 : kind == 1 ? (w - 1) / 2 : w - 1; uint32_t shape[2] = {(uint32_t)Y, (uint32_t)X};
        if (Y > UINT32_MAX || X > UINT32_MAX || xq_new(c, nd, shape + 2 - nd, 0, &r)) return c->code ? -1 : x_big(c);
        for (uint64_t i = 0; i < H; i++) for (uint64_t j = 0; j < h; j++) { if (i + j < y0 || i + j - y0 >= Y) continue; double *z = r.v + (i + j - y0) * X; for (uint64_t q = 0; q < w; q++) { const double g = u.v[j * w + q]; const uint64_t lo = q >= x0 ? 0 : x0 - q, hi = X + x0 > q ? (X + x0 - q < W ? X + x0 - q : W) : 0; for (uint64_t s = lo; s < hi; s++) z[s + q - x0] += g * t.v[i * W + s]; } }
        return xq_out(c, &r, o);
    }
    }
}

/* ---------------------------------------------------------------- curves and polynomials */

enum { XSG_TRAPZ, XSG_SIMPSON, XSG_CUMTRAPZ, XSG_GRADIENT };
typedef struct { int how; const double *x; double dx; } XsgOver;
static int xsg_area(XCtx *c, const double *y, uint64_t n, double *z, uint64_t k, void *with) {
    const XsgOver *w = (const XsgOver *)with; double s = 0; (void)c;
#define XSG_H(i) (w->x ? w->x[(i) + 1] - w->x[i] : w->dx)
    if (w->how == XSG_CUMTRAPZ) { for (uint64_t i = 0; i < k; i++) z[i] = s += XSG_H(i) * (y[i] + y[i + 1]) / 2; return 0; }
    if (w->how == XSG_GRADIENT) {
        if (n < 2) return x_no(c, VU_E_DATA, "at least two points are needed");
        z[0] = (y[1] - y[0]) / XSG_H(0); z[n - 1] = (y[n - 1] - y[n - 2]) / XSG_H(n - 2);
        for (uint64_t i = 1; i + 1 < n; i++) { const double g = XSG_H(i - 1), h = XSG_H(i); z[i] = (g * g * y[i + 1] + (h * h - g * g) * y[i] - h * h * y[i - 1]) / (g * h * (g + h)); }
        return 0;
    }
    if (w->how == XSG_TRAPZ || n == 2) { for (uint64_t i = 0; i + 1 < n; i++) s += XSG_H(i) * (y[i] + y[i + 1]) / 2; z[0] = s; return 0; }
    const uint64_t m = n % 2 ? n : n - 1;
    for (uint64_t i = 0; i + 2 < m; i += 2) { const double g = XSG_H(i), h = XSG_H(i + 1), q = g + h; s += q / 6 * ((2 - h / g) * y[i] + q * q / (g * h) * y[i + 1] + (2 - g / h) * y[i + 2]); }
    if (m < n && n > 2) { const double g = XSG_H(n - 3), h = XSG_H(n - 2); s += (2 * h * h + 3 * g * h) / (6 * (g + h)) * y[n - 1] + (h * h + 3 * g * h) / (6 * g) * y[n - 2] - h * h * h / (6 * g * (g + h)) * y[n - 3]; }      /* one part is left: the same parabola as before it */
    z[0] = s; return 0;
#undef XSG_H
}
static int xsg_calculus(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* ys, the xs or the distance, dimension */
    XTen t = {0}, u = {0}, r = {0}; uint32_t ax; XsgOver w = {how, NULL, 1}; XEA_NULL(o)
    if (xq_real(c, a, &t) || xea_ax(c, a, n, 2, t.nd, t.nd - 1, &ax)) return -1;
    if (n > 1 && a[1].t != XV_NULL) { if (xq_real(c, &a[1], &u)) return -1; if (!u.nd) w.dx = u.v[0]; else { if (u.nd != 1 || u.n != t.shape[ax]) return x_no(c, VU_E_DATA, "there are %u ys and %llu xs", t.shape[ax], (unsigned long long)u.n); w.x = u.v; } }
    if (!t.shape[ax]) return x_no(c, VU_E_DATA, "the list is empty");
    if (xea_lines(c, &t, ax, how == XSG_GRADIENT ? t.shape[ax] : how == XSG_CUMTRAPZ ? t.shape[ax] - 1 : 1, xsg_area, &w, &r)) return -1;
    if (how < XSG_CUMTRAPZ) { for (uint32_t d = ax; d + 1 < r.nd; d++) r.shape[d] = r.shape[d + 1]; r.nd--; }
    return xq_out(c, &r, o);
}
/* the slopes of a cubic curve through n points: natural, flat ends, or as if the first two parts were one (not-a-knot); or PCHIP, which never swings over */
static int xsg_slopes(XCtx *c, const double *x, const double *y, uint64_t n, int kind, double *s) {
    double *h = xla_room(c, 6 * n), *d, *lo, *di, *up; if (!h) return -1; d = h + n; lo = d + n; di = lo + n; up = di + n;
    for (uint64_t i = 0; i + 1 < n; i++) { h[i] = x[i + 1] - x[i]; d[i] = (y[i + 1] - y[i]) / h[i]; }
    if (n == 2) { s[0] = s[1] = kind == 2 ? 0 : d[0]; return 0; }
    if (kind == 3) {
        for (uint64_t i = 1; i + 1 < n; i++) { const double p = 2 * h[i] + h[i - 1], q = h[i] + 2 * h[i - 1]; s[i] = d[i - 1] * d[i] <= 0 ? 0 : (p + q) / (p / d[i - 1] + q / d[i]); }
        for (int e = 0; e < 2; e++) { const double g = e ? h[n - 2] : h[0], k = e ? h[n - 3] : h[1], p = e ? d[n - 2] : d[0], q = e ? d[n - 3] : d[1]; double z = ((2 * g + k) * p - g * q) / (g + k); if ((z > 0) != (p > 0) || z == 0 || p == 0) z = 0; else if ((p > 0) != (q > 0) && fabs(z) > 3 * fabs(p)) z = 3 * p; s[e ? n - 1 : 0] = z; }
        return 0;
    }
    if (kind == 0 && n == 3) { const double b = (d[1] - d[0]) / (h[0] + h[1]); s[0] = d[0] - b * h[0]; s[1] = d[0] + b * h[0]; s[2] = d[1] + b * h[1]; return 0; }      /* a parabola */
    for (uint64_t i = 1; i + 1 < n; i++) { lo[i] = h[i]; di[i] = 2 * (h[i - 1] + h[i]); up[i] = h[i - 1]; s[i] = 3 * (h[i] * d[i - 1] + h[i - 1] * d[i]); }
    if (kind == 0) { const double p = h[0] + h[1], q = h[n - 2] + h[n - 3]; di[0] = h[1]; up[0] = p; s[0] = ((h[0] + 2 * p) * h[1] * d[0] + h[0] * h[0] * d[1]) / p; di[n - 1] = h[n - 3]; lo[n - 1] = q; s[n - 1] = (h[n - 2] * h[n - 2] * d[n - 3] + (2 * q + h[n - 2]) * h[n - 3] * d[n - 2]) / q; }
    else if (kind == 1) { di[0] = di[n - 1] = 2; up[0] = lo[n - 1] = 1; s[0] = 3 * d[0]; s[n - 1] = 3 * d[n - 2]; }
    else { di[0] = di[n - 1] = 1; up[0] = lo[n - 1] = 0; s[0] = s[n - 1] = 0; }
    for (uint64_t i = 1; i < n; i++) { const double f = lo[i] / di[i - 1]; di[i] -= f * up[i - 1]; s[i] -= f * s[i - 1]; }
    s[n - 1] /= di[n - 1]; for (uint64_t i = n - 1; i-- > 0;) s[i] = (s[i] - up[i] * s[i + 1]) / di[i];
    return 0;
}
static int xsg_curve(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* where, the xs, the ys: 0 straight lines, 1 cubic, 2 PCHIP */
    XTen t = {0}, x = {0}, y = {0}; int kind = 3; double *s = NULL; XEA_NULL(o)
    if (xq_real(c, a, &t) || xq_vec(c, &a[1], &x) || xq_vec(c, &a[2], &y) || (how == 1 && xea_word(c, a, n, 3, " not-a-knot natural clamped ", 0, &kind))) return -1;
    if (x.n != y.n || x.n < (how ? 2 : 1)) return x_no(c, VU_E_DATA, "as many ys as xs are needed, and at least %d", how ? 2 : 1);
    for (uint64_t i = 0; i < x.n; i++) if (!isfinite(x.v[i]) || (how && !isfinite(y.v[i])) || (i && x.v[i] <= x.v[i - 1])) return x_no(c, VU_E_DATA, "the xs must go up, without gaps");
    if (how && (!(s = xla_room(c, x.n)) || xsg_slopes(c, x.v, y.v, x.n, kind, s))) return -1;
    for (uint64_t k = 0; k < t.n; k++) {
        const double z = t.v[k]; if (isnan(z)) continue;
        if (!how && (z <= x.v[0] || z >= x.v[x.n - 1])) { t.v[k] = z <= x.v[0] ? y.v[0] : y.v[x.n - 1]; continue; }
        uint64_t lo = 0, hi = x.n - 1; while (hi - lo > 1) { const uint64_t q = (lo + hi) / 2; if (x.v[q] <= z) lo = q; else hi = q; }
        const double h = x.v[hi] - x.v[lo], d = (y.v[hi] - y.v[lo]) / h, w = z - x.v[lo];
        if (!how) { t.v[k] = y.v[lo] + d * w; continue; }
        const double p = (s[lo] + s[hi] - 2 * d) / h, q = (d - s[lo]) / h - p; t.v[k] = y.v[lo] + w * (s[lo] + w * (q + w * p / h));
    }
    return xq_out(c, &t, o);
}
enum { XSG_POLYFIT, XSG_POLYVAL, XSG_ROOTS, XSG_POLY, XSG_POLYDER, XSG_POLYINT, XSG_POLYDIV };
static int xsg_polynomial(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* the largest power first */
    XTen t = {0}, u = {0}, r = {0}, q = {0}; int64_t m; double f; XEA_NULL(o)
    if (how == XSG_POLYFIT) {
        if (xq_vec(c, a, &t) || xq_vec(c, &a[1], &u) || xq_int(c, &a[2], 0, 60, &m) || xla_full(c, &t) || xla_full(c, &u)) return -1;
        const uint32_t K = (uint32_t)m + 1; if (t.n != u.n || t.n < K || t.n > 1 << 22) return x_no(c, VU_E_DATA, "as many ys as xs are needed, and more than the degree");
        /* q r of a tall matrix in place: mirrors, column by column, with every column brought to length 1 before */
        const uint32_t N = (uint32_t)t.n; double *z = xla_room(c, (uint64_t)N * K), *len = xla_room(c, 2 * (uint64_t)K), *di = len + K; if (!z || !len || xq_line(c, K, 0, &r)) return -1;
        for (uint32_t i = 0; i < N; i++) { double g = 1; for (uint32_t j = K; j-- > 0;) { z[(uint64_t)j * N + i] = g; len[j] += g * g; g *= t.v[i]; } }
        for (uint32_t j = 0; j < K; j++) { len[j] = sqrt(len[j]); if (len[j] == 0) len[j] = 1; for (uint32_t i = 0; i < N; i++) z[(uint64_t)j * N + i] /= len[j]; }
        for (uint32_t j = 0; j < K; j++) {
            double *w = z + (uint64_t)j * N, s = 0; for (uint32_t i = j; i < N; i++) s += w[i] * w[i];
            s = sqrt(s); if (s < 1e-14) return x_no(c, VU_E_DATA, "there are too few different xs for this degree");
            di[j] = w[j] > 0 ? -s : s; w[j] -= di[j]; double y = 0; for (uint32_t i = j; i < N; i++) y += w[i] * w[i];
            for (uint32_t l = j + 1; l <= K; l++) { double *g = l < K ? z + (uint64_t)l * N : u.v, e = 0; for (uint32_t i = j; i < N; i++) e += w[i] * g[i]; e *= 2 / y; for (uint32_t i = j; i < N; i++) g[i] -= e * w[i]; }
        }
        for (uint32_t j = K; j-- > 0;) { double s = u.v[j]; for (uint32_t l = j + 1; l < K; l++) s -= z[(uint64_t)l * N + j] * r.v[l]; r.v[j] = s / di[j]; }
        for (uint32_t j = 0; j < K; j++) r.v[j] /= len[j];
        return xq_out(c, &r, o);
    }
    if (how == XSG_POLY) {                                           /* the polynomial with these zeros */
        if (xq_in(c, a, &t)) return -1;
        if (t.nd != 1 || t.n > 2000) return x_no(c, VU_E_DATA, "a vector of at most 2000 zeros was expected");
        if (xq_line(c, t.n + 1, 1, &r)) return -1;
        r.v[0] = 1;
        for (uint64_t k = 0; k < t.n; k++) for (uint64_t j = k + 1; j > 0; j--) { const XsZ z = xs_zmul((XsZ){r.v[j - 1], r.im[j - 1]}, (XsZ){t.v[k], t.im ? t.im[k] : 0}); r.v[j] -= z.re; r.im[j] -= z.im; }
        xsg_plain(&r); return xq_out(c, &r, o);
    }
    if (xq_vec(c, a, &t)) return -1;
    switch (how) {
    case XSG_POLYVAL: if (xq_real(c, &a[1], &u)) return -1; for (uint64_t i = 0; i < u.n; i++) { double z = 0; for (uint64_t k = 0; k < t.n; k++) z = z * u.v[i] + t.v[k]; u.v[i] = z; } return xq_out(c, &u, o);
    case XSG_POLYDER: if (xea_whole(c, a, n, 1, 1, 0, 100000, &m)) return -1; for (; m > 0 && t.n; m--) { t.n--; for (uint64_t k = 0; k < t.n; k++) t.v[k] *= (double)(t.n - k); } if (!t.n && xq_line(c, 1, 0, &t)) return -1; t.shape[0] = (uint32_t)t.n; return xq_out(c, &t, o);
    case XSG_POLYINT: if (xea_num(c, a, n, 1, 0, &f) || xq_line(c, t.n + 1, 0, &r)) return -1; for (uint64_t k = 0; k < t.n; k++) r.v[k] = t.v[k] / (double)(t.n - k); r.v[t.n] = f; return xq_out(c, &r, o);
    case XSG_POLYDIV: {
        static const char *const name[] = {"quotient", "remainder"}; XTen p[2] = {0}; if (xq_vec(c, &a[1], &u)) return -1; if (!u.n || !t.n || u.v[0] == 0) return x_no(c, VU_E_DATA, "the first number of the divisor must not be 0");
        const uint64_t K = t.n >= u.n ? t.n - u.n + 1 : 0; if (xq_line(c, K ? K : 1, 0, &p[0])) return -1;
        for (uint64_t i = 0; i < K; i++) { const double z = p[0].v[i] = t.v[i] / u.v[0]; for (uint64_t j = 0; j < u.n; j++) t.v[i + j] -= z * u.v[j]; }
        uint64_t s = K; while (s + 1 < t.n && fabs(t.v[s]) < 1e-14) s++;
        if (s >= t.n) { if (xq_line(c, 1, 0, &p[1])) return -1; } else { if (xq_line(c, t.n - s, 0, &p[1])) return -1; memcpy(p[1].v, t.v + s, (size_t)(t.n - s) * 8); }
        return xq_parts(c, name, p, 2, o);
    }
    case XSG_ROOTS: default: {
        uint64_t s = 0, e = t.n; while (s < e && t.v[s] == 0) s++; while (e > s && t.v[e - 1] == 0) e--;
        if (xla_full(c, &t)) return -1;
        if (s == e) return x_no(c, VU_E_DATA, "all numbers are 0");
        const uint64_t K = e - s - 1, zero = t.n - e; if (K > XQ_SIDE) return x_no(c, VU_E_LIMIT, "at most degree %d", XQ_SIDE);
        if (xq_line(c, K + zero, 1, &r)) return -1;
        if (K) { XTen w = {0}; if (xq_mat(c, (uint32_t)K, (uint32_t)K, &q)) return -1; for (uint64_t j = 0; j < K; j++) { q.v[j] = -t.v[s + j + 1] / t.v[s]; if (j) q.v[j * K + j - 1] = 1; } if (xq_eig(c, &q, &u, &w)) return -1; for (uint64_t j = 0; j < K; j++) { r.v[j] = u.v[j]; r.im[j] = u.im ? u.im[j] : 0; } }
        xsg_plain(&r); return xq_out(c, &r, o);
    }
    }
}

/* ---------------------------------------------------------------- what networks are made of */

typedef struct { int64_t size[2], step[2], pad[2], wide[2]; } XsgPatch;
static int xsg_pair(XCtx *c, const XVal *a, uint32_t n, uint32_t k, int one, int64_t other, int64_t lo, int64_t *v) {      /* one number for both, or [height, width]. one: only a width */
    XTen t = {0}; v[0] = v[1] = other; if (k < n && a[k].t != XV_NULL) { if (xq_real(c, &a[k], &t)) return -1; if (!t.n || t.n > (one ? 1u : 2u)) return x_no(c, VU_E_DATA, one ? "one number was expected" : "one number or [height, width] was expected"); for (int i = 0; i < 2; i++) { const double z = t.v[t.n == 2 ? i : 0]; if (!(z >= (double)lo && z <= 1e6) || z != trunc(z)) return x_no(c, VU_E_DATA, "a whole number from %lld was expected", (long long)lo); v[i] = (int64_t)z; } }
    return 0;
}
/* the channels and sides of a picture or a line: [N,] [C,] [H,] W */
static int xsg_sides(XCtx *c, const XTen *t, int one, uint64_t *N, uint64_t *C, uint64_t *H, uint64_t *W) {
    const uint32_t s = one ? 1 : 2; if (t->nd < s || t->nd > s + 2 || !t->n) return x_no(c, VU_E_DATA, one ? "a line was expected: numbers, channels of them, or many of those" : "a picture was expected: height x width, channels of them, or many of those");
    *W = t->shape[t->nd - 1]; *H = one ? 1 : t->shape[t->nd - 2]; *C = t->nd > s ? t->shape[t->nd - s - 1] : 1; *N = t->nd > s + 1 ? t->shape[0] : 1; return 0;
}
enum { XSG_CONV1, XSG_CONV2, XSG_DECONV1, XSG_DECONV2, XSG_MAX1, XSG_MAX2, XSG_AVG1, XSG_AVG2 };
static int xsg_conv(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* list, weights, step, padding, dilation, groups. The weights: out x in x size; without channels only the size */
    XTen t = {0}, u = {0}, r = {0}; XsgPatch p; const int one = !(how & 1), back = how >= XSG_DECONV1; uint64_t N = 0, C = 0, H = 0, W = 0; int64_t G = 1; XEA_NULL(o)
    if (xq_real(c, a, &t) || xq_real(c, &a[1], &u) || xsg_sides(c, &t, one, &N, &C, &H, &W) || xsg_pair(c, a, n, 2, one, 1, 1, p.step) || xsg_pair(c, a, n, 3, one, 0, 0, p.pad) || xsg_pair(c, a, n, 4, one, 1, 1, p.wide) || (!back && xea_whole(c, a, n, 5, 1, 1, 65536, &G))) return -1;
    const uint32_t s = one ? 1 : 2; if (one) { p.step[0] = p.wide[0] = 1; p.pad[0] = 0; }
    if (!u.n || (u.nd != s && u.nd != s + 2) || (u.nd == s && C != 1)) return x_no(c, VU_E_DATA, "the weights are out x in x size, or only a size when there is one channel");
    const uint64_t w = u.shape[u.nd - 1], h = one ? 1 : u.shape[u.nd - 2], A = u.nd > s ? u.shape[0] : 1, B = u.nd > s ? u.shape[1] : 1, O = back ? B : A;      /* turned round, the weights are in x out x size */
    if (back ? A != C : B * (uint64_t)G != C || A % (uint64_t)G) return x_no(c, VU_E_DATA, "the weights are for other channels: there are %llu", (unsigned long long)C);
    const int64_t kh = p.wide[0] * ((int64_t)h - 1) + 1, kw = p.wide[1] * ((int64_t)w - 1) + 1, Y = back ? ((int64_t)H - 1) * p.step[0] - 2 * p.pad[0] + kh : ((int64_t)H + 2 * p.pad[0] - kh) / p.step[0] + 1, X = back ? ((int64_t)W - 1) * p.step[1] - 2 * p.pad[1] + kw : ((int64_t)W + 2 * p.pad[1] - kw) / p.step[1] + 1;
    if (Y < 1 || X < 1 || (!back && ((int64_t)H + 2 * p.pad[0] < kh || (int64_t)W + 2 * p.pad[1] < kw))) return x_no(c, VU_E_DATA, "the weights are larger than what they go over");
    if ((double)N * (double)(back ? H * W : (uint64_t)(Y * X)) * (double)u.n > 1e11 || Y * X > UINT32_MAX) return x_no(c, VU_E_LIMIT, "these are too large for a command");
    uint32_t shape[4], nd = 0; if (t.nd > s + 1) shape[nd++] = (uint32_t)N; if (t.nd > s || O > 1) shape[nd++] = (uint32_t)O; if (!one) shape[nd++] = (uint32_t)Y; shape[nd++] = (uint32_t)X;
    if (xq_new(c, nd, shape, 0, &r)) return -1;
    const uint64_t IG = C / (uint64_t)G, OG = O / (uint64_t)G;
    for (uint64_t b = 0; b < N; b++) for (uint64_t g = 0; g < O; g++) for (uint64_t i = 0; i < (back ? C : IG); i++) {
        const uint64_t ci = back ? i : g / OG * IG + i; const double *in = t.v + (b * C + ci) * H * W, *k = u.v + (back ? i * B + g : g * B + i) * h * w; double *z = r.v + (b * O + g) * (uint64_t)(Y * X);
        for (uint64_t y = 0; y < h; y++) for (uint64_t x = 0; x < w; x++) {
            const double f = k[y * w + x]; const int64_t dy = (int64_t)y * p.wide[0] - p.pad[0], dx = (int64_t)x * p.wide[1] - p.pad[1]; if (f == 0) continue;
            if (back) for (int64_t q = 0; q < (int64_t)H; q++) { const int64_t ty = q * p.step[0] + dy; if (ty < 0 || ty >= Y) continue; for (int64_t e = 0; e < (int64_t)W; e++) { const int64_t tx = e * p.step[1] + dx; if (tx >= 0 && tx < X) z[ty * X + tx] += f * in[q * (int64_t)W + e]; } }
            else for (int64_t q = 0; q < Y; q++) { const int64_t sy = q * p.step[0] + dy; if (sy < 0 || sy >= (int64_t)H) continue; for (int64_t e = 0; e < X; e++) { const int64_t sx = e * p.step[1] + dx; if (sx >= 0 && sx < (int64_t)W) z[q * X + e] += f * in[sy * (int64_t)W + sx]; } }
        }
    }
    return xq_out(c, &r, o);
}
static int xsg_pool(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* list, size, step (as the size), padding */
    XTen t = {0}, r = {0}; XsgPatch p; const int one = !(how & 1), top = how < XSG_AVG1; uint64_t N = 0, C = 0, H = 0, W = 0; XEA_NULL(o)
    if (xq_real(c, a, &t) || xsg_sides(c, &t, one, &N, &C, &H, &W) || xsg_pair(c, a, n, 1, one, 2, 1, p.size) || xsg_pair(c, a, n, 2, one, 0, 1, p.step) || xsg_pair(c, a, n, 3, one, 0, 0, p.pad)) return -1;
    if (one) { p.size[0] = 1; p.pad[0] = 0; p.step[0] = 1; } for (int k = 0; k < 2; k++) { if (!p.step[k]) p.step[k] = p.size[k]; if (2 * p.pad[k] > p.size[k]) return x_no(c, VU_E_DATA, "the padding is at most half of the size"); }
    if ((int64_t)H + 2 * p.pad[0] < p.size[0] || (int64_t)W + 2 * p.pad[1] < p.size[1]) return x_no(c, VU_E_DATA, "the window is larger than what it goes over");
    const int64_t Y = ((int64_t)H + 2 * p.pad[0] - p.size[0]) / p.step[0] + 1, X = ((int64_t)W + 2 * p.pad[1] - p.size[1]) / p.step[1] + 1; uint32_t shape[XQ_DIMS] = {0}; memcpy(shape, t.shape, sizeof shape); shape[t.nd - 1] = (uint32_t)X; if (!one) shape[t.nd - 2] = (uint32_t)Y;
    if (xq_new(c, t.nd, shape, 0, &r)) return -1;
    for (uint64_t b = 0; b < N * C; b++) { const double *in = t.v + b * H * W; double *z = r.v + b * (uint64_t)(Y * X); for (int64_t q = 0; q < Y; q++) for (int64_t e = 0; e < X; e++) { double s = top ? -INFINITY : 0; for (int64_t y = q * p.step[0] - p.pad[0], ye = y + p.size[0]; y < ye; y++) { if (y < 0 || y >= (int64_t)H) continue; for (int64_t x = e * p.step[1] - p.pad[1], xe = x + p.size[1]; x < xe; x++) if (x >= 0 && x < (int64_t)W) { const double f = in[y * (int64_t)W + x]; s = !top ? s + f : isnan(f) || f > s ? f : s; } } z[q * X + e] = top ? s : s / (double)(p.size[0] * p.size[1]); } }
    return xq_out(c, &r, o);
}
enum { XSG_LAYER, XSG_RMS, XSG_BATCH, XSG_GROUP, XSG_ATTENTION, XSG_GLU, XSG_POSITIONS };
static int xsg_layer(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, k = {0}, v = {0}, r = {0}, m = {0}; int64_t g; double eps; XEA_NULL(o)
    if (how == XSG_POSITIONS) {                                      /* sin and cos of pos / 10000^(2 i / size), side by side */
        int64_t s; if (xq_int(c, a, 1, 1 << 20, &g) || xq_int(c, &a[1], 1, 65536, &s) || xea_num(c, a, n, 2, 10000, &eps) || xq_mat(c, (uint32_t)g, (uint32_t)s, &r)) return -1;
        for (int64_t i = 0; i < g; i++) for (int64_t j = 0; j < s; j++) { const double z = (double)i / pow(eps, (double)(j / 2 * 2) / (double)s); r.v[i * s + j] = j & 1 ? cos(z) : sin(z); }
        return xq_out(c, &r, o);
    }
    if (xq_real(c, a, &t)) return -1;
    if (!t.nd || !t.n) return x_no(c, VU_E_DATA, "a list was expected");
    switch (how) {
    case XSG_LAYER: case XSG_RMS: {                                  /* over the last dimensions together */
        if (xea_whole(c, a, n, 1, 1, 1, t.nd, &g) || xea_num(c, a, n, 2, how == XSG_LAYER ? 1e-5 : 1e-8, &eps)) return -1;
        uint64_t s = 1; for (int64_t d = 0; d < g; d++) s *= t.shape[t.nd - 1 - d];
        for (uint64_t b = 0; b < t.n; b += s) { double u = 0, w = 0; for (uint64_t i = 0; i < s; i++) u += t.v[b + i]; u = how == XSG_LAYER ? u / (double)s : 0; for (uint64_t i = 0; i < s; i++) w += (t.v[b + i] - u) * (t.v[b + i] - u); w = sqrt(w / (double)s + eps); for (uint64_t i = 0; i < s; i++) t.v[b + i] = (t.v[b + i] - u) / w; }
        return xq_out(c, &t, o);
    }
    case XSG_BATCH: case XSG_GROUP: {                                /* N x C x ..: every channel over all N; or groups of channels, for every N alone */
        if (t.nd < 2) return x_no(c, VU_E_DATA, "many x channels were expected");
        const uint64_t N = t.shape[0], C = t.shape[1], S = t.n / N / C;
        if (how == XSG_GROUP ? xq_int(c, &a[1], 1, (int64_t)C, &g) || xea_num(c, a, n, 2, 1e-5, &eps) : xea_num(c, a, n, 1, 1e-5, &eps)) return -1;
        if (how == XSG_GROUP && C % (uint64_t)g) return x_no(c, VU_E_DATA, "%llu channels cannot be cut into %lld equal groups", (unsigned long long)C, (long long)g);
        const uint64_t parts = how == XSG_BATCH ? C : N * (uint64_t)g, run = how == XSG_BATCH ? S : C / (uint64_t)g * S, times = how == XSG_BATCH ? N : 1;
        for (uint64_t q = 0; q < parts; q++) { double u = 0, w = 0; for (int turn = 0; turn < 3; turn++) { for (uint64_t b = 0; b < times; b++) { double *z = t.v + (how == XSG_BATCH ? (b * C + q) * S : q * run); for (uint64_t i = 0; i < run; i++) { if (!turn) u += z[i]; else if (turn == 1) w += (z[i] - u) * (z[i] - u); else z[i] = (z[i] - u) / w; } } if (!turn) u /= (double)(run * times); else if (turn == 1) w = sqrt(w / (double)(run * times) + eps); } }
        return xq_out(c, &t, o);
    }
    case XSG_GLU: { uint32_t ax; uint64_t in = 1, out = 1; if (xea_ax(c, a, n, 1, t.nd, t.nd - 1, &ax)) return -1; const uint64_t s = t.shape[ax]; if (s % 2) return x_no(c, VU_E_DATA, "an even number is needed along this dimension"); for (uint32_t d = 0; d < t.nd; d++) { if (d < ax) out *= t.shape[d]; if (d > ax) in *= t.shape[d]; } uint32_t shape[XQ_DIMS] = {0}; memcpy(shape, t.shape, sizeof shape); shape[ax] /= 2; if (xq_new(c, t.nd, shape, 0, &r)) return -1; for (uint64_t p = 0; p < out; p++) for (uint64_t i = 0; i < s / 2 * in; i++) r.v[p * s / 2 * in + i] = t.v[p * s * in + i] * xea_sigmoid(t.v[p * s * in + s / 2 * in + i]); return xq_out(c, &r, o); }
    case XSG_ATTENTION: default: {                                   /* q, k, v, what may be seen (1 and 0), only what came before */
        double past; const int seen = n > 3 && a[3].t != XV_NULL; if (xq_real(c, &a[1], &k) || xq_real(c, &a[2], &v) || (seen && xq_real(c, &a[3], &m)) || xea_num(c, a, n, 4, 0, &past)) return -1;
        if (t.nd < 2 || t.nd != k.nd || t.nd != v.nd || !k.n || !v.n) return x_no(c, VU_E_DATA, "three tensors were expected: .. x length x size");
        const uint64_t L = t.shape[t.nd - 2], E = t.shape[t.nd - 1], S = k.shape[t.nd - 2], F = v.shape[t.nd - 1], many = t.n / L / E; int same = k.shape[t.nd - 1] == E && v.shape[t.nd - 2] == S; for (uint32_t d = 0; d + 2 < t.nd; d++) same &= t.shape[d] == k.shape[d] && t.shape[d] == v.shape[d];
        if (!same) return x_no(c, VU_E_DATA, "the three do not fit together");
        if (seen && m.n != L * S && m.n != many * L * S) return x_no(c, VU_E_DATA, "what may be seen is a matrix of %llu x %llu", (unsigned long long)L, (unsigned long long)S);
        if ((double)many * (double)L * (double)S * (double)(E + F) > 1e11) return x_no(c, VU_E_LIMIT, "these are too large for a command");
        uint32_t shape[XQ_DIMS] = {0}; memcpy(shape, t.shape, sizeof shape); shape[t.nd - 1] = (uint32_t)F; double *w = xla_room(c, S); if (!w || xq_new(c, t.nd, shape, 0, &r)) return -1;
        for (uint64_t b = 0; b < many; b++) for (uint64_t i = 0; i < L; i++) {
            double high = -INFINITY, s = 0, *z = r.v + (b * L + i) * F; for (uint64_t j = 0; j < S; j++) { double e = 0; for (uint64_t q = 0; q < E; q++) e += t.v[(b * L + i) * E + q] * k.v[(b * S + j) * E + q]; w[j] = (past != 0 && j > i) || (seen && !(m.v[(m.n == L * S ? 0 : b * L * S) + i * S + j] != 0)) ? -INFINITY : e / sqrt((double)E); if (w[j] > high) high = w[j]; }
            for (uint64_t j = 0; j < S; j++) s += w[j] = isinf(high) ? NAN : exp(w[j] - high);
            for (uint64_t j = 0; j < S; j++) { const double f = w[j] / s; for (uint64_t q = 0; q < F; q++) z[q] += f * v.v[(b * S + j) * F + q]; }
        }
        return xq_out(c, &r, o);
    }
    }
}

/* ---------------------------------------------------------------- losses: what was said, what is true, [its number,] mean sum or none */

enum { XSG_MSE, XSG_MAE, XSG_HUBER, XSG_SMOOTH, XSG_BCE, XSG_BCEL, XSG_KL, XSG_HINGE, XSG_SOFTMARGIN, XSG_POISSON, XSG_GAUSS, XSG_CROSS, XSG_NLL, XSG_TRIPLET, XSG_COSEMB };
static int xsg_loss(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, w = {0}, r = {0}; int way; double p = 1; XEA_NULL(o)
    const int three = how == XSG_GAUSS || how == XSG_TRIPLET || how == XSG_COSEMB, number = how == XSG_HUBER || how == XSG_SMOOTH || how == XSG_HINGE || how == XSG_TRIPLET || how == XSG_COSEMB || how == XSG_CROSS; const uint32_t at = 2 + (uint32_t)three;
    if (xq_real(c, a, &t) || xq_real(c, &a[1], &u) || (three && xq_real(c, &a[2], &w)) || (number && xea_num(c, a, n, at, how == XSG_COSEMB || how == XSG_CROSS ? 0 : 1, &p)) || xea_word(c, a, n, at + (uint32_t)number, " mean sum none ", how == XSG_KL, &way)) return -1;
    if (!t.n) return x_no(c, VU_E_DATA, "the list is empty");
    if (how == XSG_CROSS || how == XSG_NLL) {                        /* many x classes: one class for each, or its parts of every class (CROSS_ENTROPY). p: so much of every class is taken as true */
        const uint32_t C = t.nd ? t.shape[t.nd - 1] : 0; const uint64_t N = C ? t.n / C : 0; if (!C) return x_no(c, VU_E_DATA, "numbers for every class were expected"); const int parts = how == XSG_CROSS && u.n == t.n && u.nd == t.nd; if (!parts && u.n != N) return x_no(c, VU_E_DATA, "a class for each of the %llu was expected", (unsigned long long)N);
        if (xq_new(c, t.nd - 1, t.shape, 0, &r)) return -1;
        for (uint64_t i = 0; i < N; i++) {
            const double *x = t.v + i * C; double top = -INFINITY, l = 0, z = 0; if (how == XSG_CROSS) { for (uint32_t k = 0; k < C; k++) if (x[k] > top) top = x[k]; for (uint32_t k = 0; k < C; k++) l += exp(x[k] - top); l = top + log(l); }
            if (!parts && (!(u.v[i] >= 0 && u.v[i] < C) || u.v[i] != trunc(u.v[i]))) return x_no(c, VU_E_DATA, "there is no such class: they are 0 to %u", C - 1);
            for (uint32_t k = 0; k < C; k++) { const double q = (parts ? u.v[i * C + k] : k == u.v[i]) * (1 - p) + p / C; if (how == XSG_NLL ? k == u.v[i] : q != 0) z -= how == XSG_NLL ? x[k] : q * (x[k] - l); }
            r.v[i] = z;
        }
    }
    else if (how == XSG_TRIPLET || how == XSG_COSEMB) {              /* anchor, near, far; or a, b, 1 or -1 */
        const uint64_t E = t.nd ? t.shape[t.nd - 1] : 0, N = E ? t.n / E : 0; if (!E || u.n != t.n || w.n != (how == XSG_TRIPLET ? t.n : N)) return x_no(c, VU_E_DATA, "the forms do not fit together"); if (xq_new(c, t.nd - 1, t.shape, 0, &r)) return -1;
        for (uint64_t i = 0; i < N; i++) { const double *x = t.v + i * E, *y = u.v + i * E; double s = 0, q = 0, e = 0, f = 0; for (uint64_t k = 0; k < E; k++) { if (how == XSG_TRIPLET) { const double d = x[k] - y[k] + 1e-6, g = x[k] - w.v[i * E + k] + 1e-6; s += d * d; q += g * g; } else { s += x[k] * y[k]; e += x[k] * x[k]; f += y[k] * y[k]; } } r.v[i] = how == XSG_TRIPLET ? fmax(0, sqrt(s) - sqrt(q) + p) : (s /= sqrt((e + 1e-12) * (f + 1e-12)), w.v[i] > 0 ? 1 - s : fmax(0, s - p)); }
    }
    else {
        XTen all[3] = {t, u, t}; XeaFit f = {0}; uint32_t pos[XQ_DIMS] = {0}; uint64_t q[3] = {0, 0, 0}; if (three) all[2] = w; if (xea_fit(c, all, three ? 3 : 2, &f) || xq_new(c, f.nd, f.shape, 0, &r)) return -1;
        for (uint64_t i = 0; i < r.n; i++) {
            const double x = t.v[q[0]], y = u.v[q[1]], d = x - y, e = fabs(d); double z = 0;
            switch (how) {
            case XSG_MSE: z = d * d; break; case XSG_MAE: z = e; break; case XSG_HUBER: z = e <= p ? d * d / 2 : p * (e - p / 2); break; case XSG_SMOOTH: z = e < p ? d * d / 2 / p : e - p / 2; break;
            case XSG_BCE: z = !(x >= 0 && x <= 1) ? NAN : -(y * fmax(log(x), -100) + (1 - y) * fmax(log1p(-x), -100)); break; case XSG_BCEL: z = xea_softplus(-x) + (1 - y) * x; break;
            case XSG_KL: z = xea_pair(XEA_RELENTR, y, x, NULL); break;      /* true parts y, said parts x: y ln(y / x) */
            case XSG_HINGE: z = y > 0 ? x : fmax(0, p - x); break; case XSG_SOFTMARGIN: z = xea_softplus(-y * x); break; case XSG_POISSON: z = exp(x) - y * x; break;
            case XSG_GAUSS: default: { const double v = fmax(w.v[q[2]], 1e-6); z = (log(v) + d * d / v) / 2; }
            }
            r.v[i] = z; xea_next(&f, three ? 3 : 2, pos, q);
        }
    }
    if (way == 2) return xq_out(c, &r, o);
    double s = 0; for (uint64_t i = 0; i < r.n; i++) s += r.v[i];
    if (way == 0) s /= (double)r.n;
    if (!isfinite(s)) { *o = xv_null(); return 0; }
    return xl_give(c, s, o);
}

#define X_SIGNAL_FNS \
    {"rfft", 1, 1, 1, XSG_RFFT, xsg_transform}, {"irfft", 1, 2, 1, XSG_IRFFT, xsg_transform}, {"fft2", 1, 1, 1, XSG_FFT2, xsg_transform}, {"ifft2", 1, 1, 1, XSG_IFFT2, xsg_transform}, {"fftshift", 1, 2, 1, XSG_SHIFT, xsg_transform}, {"ifftshift", 1, 2, 1, XSG_UNSHIFT, xsg_transform}, {"fftfreq", 1, 2, 1, XSG_FREQ, xsg_transform}, {"rfftfreq", 1, 2, 1, XSG_RFREQ, xsg_transform}, \
    {"dct", 1, 3, 1, XSG_DCT, xsg_transform}, {"idct", 1, 3, 1, XSG_IDCT, xsg_transform}, {"signal_hilbert", 1, 1, 1, XSG_HILBERT, xsg_transform}, {"signal_envelope", 1, 1, 1, XSG_ENVELOPE, xsg_transform}, \
    {"signal_window", 2, 4, 1, XSG_WINDOW, xsg_signal}, {"signal_filter", 3, 4, 1, XSG_FILTER, xsg_signal}, {"signal_filtfilt", 3, 4, 1, XSG_FILTFILT, xsg_signal}, {"signal_butter", 2, 4, 1, XSG_BUTTER, xsg_signal}, {"signal_firwin", 2, 5, 1, XSG_FIRWIN, xsg_signal}, {"signal_freqz", 2, 3, 1, XSG_FREQZ, xsg_signal}, {"signal_savgol", 3, 4, 1, XSG_SAVGOL, xsg_signal}, {"signal_medfilt", 1, 3, 1, XSG_MEDFILT, xsg_signal}, \
    {"signal_detrend", 1, 3, 1, XSG_DETREND, xsg_signal}, {"signal_unwrap", 1, 2, 1, XSG_UNWRAP, xsg_signal}, {"signal_resample", 2, 3, 1, XSG_RESAMPLE, xsg_signal}, {"signal_periodogram", 1, 2, 1, XSG_PERIODOGRAM, xsg_signal}, {"signal_welch", 1, 4, 1, XSG_WELCH, xsg_signal}, {"signal_find_peaks", 1, 4, 1, XSG_PEAKS, xsg_signal}, {"signal_correlate", 2, 3, 1, XSG_CORRELATE, xsg_signal}, {"signal_convolve", 2, 3, 1, XSG_CONVOLVE, xsg_signal}, \
    {"curve_trapezoid", 1, 3, 1, XSG_TRAPZ, xsg_calculus}, {"curve_simpson", 1, 3, 1, XSG_SIMPSON, xsg_calculus}, {"curve_cumtrapz", 1, 3, 1, XSG_CUMTRAPZ, xsg_calculus}, {"curve_gradient", 1, 3, 1, XSG_GRADIENT, xsg_calculus}, {"curve_interp", 3, 3, 1, 0, xsg_curve}, {"curve_spline", 3, 4, 1, 1, xsg_curve}, {"curve_pchip", 3, 3, 1, 2, xsg_curve}, \
    {"poly_fit", 3, 3, 1, XSG_POLYFIT, xsg_polynomial}, {"poly_val", 2, 2, 1, XSG_POLYVAL, xsg_polynomial}, {"poly_roots", 1, 1, 1, XSG_ROOTS, xsg_polynomial}, {"poly_from_roots", 1, 1, 1, XSG_POLY, xsg_polynomial}, {"poly_derive", 1, 2, 1, XSG_POLYDER, xsg_polynomial}, {"poly_integrate", 1, 2, 1, XSG_POLYINT, xsg_polynomial}, {"poly_divide", 2, 2, 1, XSG_POLYDIV, xsg_polynomial}, \
    {"nn_conv1d", 2, 6, 1, XSG_CONV1, xsg_conv}, {"nn_conv2d", 2, 6, 1, XSG_CONV2, xsg_conv}, {"nn_conv_transpose1d", 2, 5, 1, XSG_DECONV1, xsg_conv}, {"nn_conv_transpose2d", 2, 5, 1, XSG_DECONV2, xsg_conv}, {"nn_max_pool1d", 1, 4, 1, XSG_MAX1, xsg_pool}, {"nn_max_pool2d", 1, 4, 1, XSG_MAX2, xsg_pool}, {"nn_avg_pool1d", 1, 4, 1, XSG_AVG1, xsg_pool}, {"nn_avg_pool2d", 1, 4, 1, XSG_AVG2, xsg_pool}, \
    {"nn_layer_norm", 1, 3, 1, XSG_LAYER, xsg_layer}, {"nn_rms_norm", 1, 3, 1, XSG_RMS, xsg_layer}, {"nn_batch_norm", 1, 2, 1, XSG_BATCH, xsg_layer}, {"nn_group_norm", 2, 3, 1, XSG_GROUP, xsg_layer}, {"nn_attention", 3, 5, 1, XSG_ATTENTION, xsg_layer}, {"nn_glu", 1, 2, 1, XSG_GLU, xsg_layer}, {"nn_positions", 2, 3, 1, XSG_POSITIONS, xsg_layer}, \
    {"loss_mse", 2, 3, 1, XSG_MSE, xsg_loss}, {"loss_mae", 2, 3, 1, XSG_MAE, xsg_loss}, {"loss_huber", 2, 4, 1, XSG_HUBER, xsg_loss}, {"loss_smooth_l1", 2, 4, 1, XSG_SMOOTH, xsg_loss}, {"loss_bce", 2, 3, 1, XSG_BCE, xsg_loss}, {"loss_bce_logits", 2, 3, 1, XSG_BCEL, xsg_loss}, {"loss_kl", 2, 3, 1, XSG_KL, xsg_loss}, {"loss_hinge", 2, 4, 1, XSG_HINGE, xsg_loss}, {"loss_soft_margin", 2, 3, 1, XSG_SOFTMARGIN, xsg_loss}, \
    {"loss_poisson", 2, 3, 1, XSG_POISSON, xsg_loss}, {"loss_gaussian", 3, 4, 1, XSG_GAUSS, xsg_loss}, {"loss_cross_entropy", 2, 4, 1, XSG_CROSS, xsg_loss}, {"loss_nll", 2, 3, 1, XSG_NLL, xsg_loss}, {"loss_triplet", 3, 5, 1, XSG_TRIPLET, xsg_loss}, {"loss_cosine", 3, 5, 1, XSG_COSEMB, xsg_loss},
#endif
