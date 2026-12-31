/* elements.c: tensors number by number, over dimensions, sorted, cut and put together. exec.c includes it behind tensors.c, where XTen and what reads and writes it come from.
 * The formulas are the usual ones of mathematics; they give what NumPy, SciPy, PyTorch and TensorFlow give. A gap is NaN and stays one, unless a function says otherwise. */
#ifndef VCOL_EXEC_H
typedef int vdb_elements_part_of_vcol_c;
#else

#define XEA_PI 3.14159265358979323846
#define XEA_NULL(o) if (a->t == XV_NULL) { *(o) = xv_null(); return 0; }

/* arguments that may be missing */
static int xea_num(XCtx *c, const XVal *a, uint32_t n, uint32_t k, double other, double *f) { *f = other; return k < n && a[k].t != XV_NULL ? xl_float(c, &a[k], f) : 0; }
static int xea_whole(XCtx *c, const XVal *a, uint32_t n, uint32_t k, int64_t other, int64_t lo, int64_t hi, int64_t *i) { *i = other; return k < n && a[k].t != XV_NULL ? xq_int(c, &a[k], lo, hi, i) : 0; }
static int xea_ax(XCtx *c, const XVal *a, uint32_t n, uint32_t k, uint32_t nd, uint32_t other, uint32_t *ax) { if (!nd) return x_no(c, VU_E_DATA, "a list was expected, this is one number"); *ax = other; return k < n && a[k].t != XV_NULL ? xq_axis(c, &a[k], nd, ax) : 0; }
/* one of some words, which are given as " one two " */
static int xea_word(XCtx *c, const XVal *a, uint32_t n, uint32_t k, const char *words, int other, int *is) {
    *is = other; if (k >= n || a[k].t == XV_NULL) return 0;
    XVal t; if (x_text(c, &a[k], &t)) return -1;
    int at = 0;
    for (const char *p = words + 1; *p; at++) { const char *e = strchr(p, ' '); if ((uint64_t)(e - p) == t.n && !memcmp(p, t.v.p, (size_t)t.n)) { *is = at; return 0; } p = e + 1; }
    return x_no(c, VU_E_DATA, "'%.*s' is none of:%s", (int)(t.n < 40 ? t.n : 40), (const char *)t.v.p, words);
}

/* ---------------------------------------------------------------- special functions that stats.c does not have */

static double xea_digamma(double x) {
    if (x <= 0) return x == floor(x) ? NAN : xea_digamma(1 - x) - XEA_PI / tan(XEA_PI * x);
    double s = 0; while (x < 10) s -= 1 / x++;
    const double q = 1 / (x * x);
    return s + log(x) - 0.5 / x - q * (1.0 / 12 - q * (1.0 / 120 - q * (1.0 / 252 - q * (1.0 / 240 - q * (1.0 / 132 - q * (691.0 / 32760 - q / 12))))));
}
/* sum of 1 / (q + k)^s: the first ones, then Euler and Maclaurin */
static double xea_zeta(double s, double q) {
    static const double b[] = {1.0 / 12, -1.0 / 720, 1.0 / 30240, -1.0 / 1209600, 1.0 / 47900160, -691.0 / 1307674368000, 1.0 / 74724249600};      /* B2k / (2k)! */
    if (!(s > 1) || q <= 0) return NAN;
    double z = 0; int k = 0; for (; k < 12; k++) z += pow(q + k, -s);
    const double w = q + k; double t = s * pow(w, -s - 1); z += pow(w, 1 - s) / (s - 1) + pow(w, -s) / 2;
    for (int j = 0; j < 7; j++) { z += b[j] * t; t *= (s + 2 * j + 1) * (s + 2 * j + 2) / (w * w); }
    return z;
}
static double xea_polygamma(double n, double x) { if (n == 0) return xea_digamma(x); if (n < 0 || n != floor(n) || x <= 0) return NAN; const double z = xs_gammafn(n + 1) * xea_zeta(n + 1, x); return fmod(n, 2) == 0 ? -z : z; }
static double xea_erfinv(double x) {
    if (!(fabs(x) < 1)) return NAN;
    if (x == 0) return 0;
    const double u = fabs(x), up = 1 - u; double z = u < 0.5 ? u * 0.88622692545275801 : -xs_norm_inv(up / 2) * 0.70710678118654752;
    for (int k = 0; k < 4; k++) { const double f = u < 0.5 ? erf(z) - u : up - erfc(z), s = f / (1.12837916709551257390 * exp(-z * z)); z -= s / (1 + z * s); }
    return x < 0 ? -z : z;
}
static double xea_erfcx(double x) {
    if (x < 25) return exp(x * x) * erfc(x);
    double t = 1, s = 1; for (int k = 1; k < 20; k++) { t *= -(2 * k - 1) / (2 * x * x); if (fabs(t) < 1e-17) break; s += t; }
    return s / (x * 1.77245385090551602730);
}
/* the modified Bessel functions of the orders 0 and 1, with e^-|x| when small */
static double xea_bessel_i(int n, double x, int small) {
    const double u = fabs(x); double s = 0, t;
    if (u < 30) { t = n ? u / 2 : 1; for (int k = 1; k < 500; k++) { s += t; t *= u * u / 4 / ((double)k * (k + n)); if (t < s * 1e-18) break; } if (small) s *= exp(-u); }
    else { t = 1; for (int k = 1; k < 40; k++) { s += t; const double g = t; t *= -(4.0 * n * n - (2 * k - 1.0) * (2 * k - 1)) / (k * 8 * u); if (fabs(t) < 1e-18 || fabs(t) > fabs(g)) break; } s /= sqrt(2 * XEA_PI * u); if (!small) s *= exp(u); }
    return n && x < 0 ? -s : s;
}
static double xea_log_ndtr(double x) { return x > -1 ? log1p(-xs_norm(-x)) : log(xea_erfcx(-x * 0.70710678118654752) / 2) - x * x / 2; }
static double xea_softplus(double x) { return x > 0 ? x + log1p(exp(-x)) : log1p(exp(x)); }
static double xea_sigmoid(double x) { return x >= 0 ? 1 / (1 + exp(-x)) : exp(x) / (1 + exp(x)); }
static double xea_mod(double x, double y) { if (y == 0) return NAN; double r = fmod(x, y); if (r != 0 && (r < 0) != (y < 0)) r += y; return r; }

/* ---------------------------------------------------------------- number by number */

enum { XEA_ABS, XEA_NEG, XEA_SIGN, XEA_EXP, XEA_EXP2, XEA_EXPM1, XEA_LOG, XEA_LOG1P, XEA_LOG2, XEA_LOG10, XEA_SQRT, XEA_RSQRT, XEA_CBRT, XEA_SQUARE, XEA_RECIP, XEA_SIN, XEA_COS, XEA_TAN, XEA_ASIN, XEA_ACOS, XEA_ATAN, XEA_SINH, XEA_COSH, XEA_TANH, XEA_ASINH, XEA_ACOSH, XEA_ATANH,
    XEA_FLOOR, XEA_CEIL, XEA_ROUND, XEA_TRUNC, XEA_FRAC, XEA_RAD, XEA_DEG, XEA_NOT, XEA_ISNAN, XEA_FILL, XEA_CLIP,
    XEA_ERF, XEA_ERFC, XEA_ERFCX, XEA_ERFINV, XEA_GAMMA, XEA_LGAMMA, XEA_DIGAMMA, XEA_SINC, XEA_ENTR, XEA_LOGIT, XEA_NDTR, XEA_NDTRI, XEA_LOGNDTR, XEA_I0, XEA_I1, XEA_I0E, XEA_I1E, XEA_J0, XEA_J1, XEA_Y0, XEA_Y1, XEA_K0, XEA_K1,
    XEA_RELU, XEA_RELU6, XEA_LEAKY, XEA_ELU, XEA_CELU, XEA_SELU, XEA_GELU, XEA_SILU, XEA_MISH, XEA_SOFTPLUS, XEA_SOFTSIGN, XEA_SIGMOID, XEA_LOGSIG, XEA_HARDSIG, XEA_HARDSWISH, XEA_HARDTANH, XEA_SOFTSHRINK, XEA_HARDSHRINK, XEA_TANHSHRINK, XEA_THRESHOLD };
static double xea_one(int how, double x, const double *p) {
    if (isnan(x)) return how == XEA_FILL ? p[0] : how == XEA_ISNAN ? 1 : NAN;
    switch (how) {
    case XEA_ABS: return fabs(x); case XEA_NEG: return x == 0 ? 0 : -x; case XEA_SIGN: return (x > 0) - (x < 0); case XEA_EXP: return exp(x); case XEA_EXP2: return exp2(x); case XEA_EXPM1: return expm1(x);
    case XEA_LOG: return log(x); case XEA_LOG1P: return log1p(x); case XEA_LOG2: return log2(x); case XEA_LOG10: return log10(x); case XEA_SQRT: return sqrt(x); case XEA_RSQRT: return 1 / sqrt(x); case XEA_CBRT: return cbrt(x);
    case XEA_SQUARE: return x * x; case XEA_RECIP: return 1 / x; case XEA_SIN: return sin(x); case XEA_COS: return cos(x); case XEA_TAN: return tan(x); case XEA_ASIN: return asin(x); case XEA_ACOS: return acos(x); case XEA_ATAN: return atan(x);
    case XEA_SINH: return sinh(x); case XEA_COSH: return cosh(x); case XEA_TANH: return tanh(x); case XEA_ASINH: return asinh(x); case XEA_ACOSH: return acosh(x); case XEA_ATANH: return atanh(x);
    case XEA_FLOOR: return floor(x); case XEA_CEIL: return ceil(x); case XEA_TRUNC: return trunc(x); case XEA_FRAC: return x - trunc(x); case XEA_RAD: return x * (XEA_PI / 180); case XEA_DEG: return x * (180 / XEA_PI);
    case XEA_ROUND: { if (p[0] == 0) return nearbyint(x); const double f = pow(10, fabs(p[0])); return p[0] > 0 ? nearbyint(x * f) / f : nearbyint(x / f) * f; }      /* a half goes to the even neighbour */
    case XEA_NOT: return x == 0; case XEA_ISNAN: return 0; case XEA_FILL: return x; case XEA_CLIP: return x < p[0] ? p[0] : x > p[1] ? p[1] : x;
    case XEA_ERF: return erf(x); case XEA_ERFC: return erfc(x); case XEA_ERFCX: return xea_erfcx(x); case XEA_ERFINV: return xea_erfinv(x); case XEA_GAMMA: return xs_gammafn(x); case XEA_LGAMMA: return xs_lgamma(x); case XEA_DIGAMMA: return xea_digamma(x);
    case XEA_SINC: return x == 0 ? 1 : x == floor(x) ? 0 : sin(XEA_PI * x) / (XEA_PI * x); case XEA_ENTR: return x < 0 ? NAN : x == 0 ? 0 : -x * log(x); case XEA_LOGIT: return log(x / (1 - x));
    case XEA_NDTR: return xs_norm(x); case XEA_NDTRI: return x > 0 && x < 1 ? xs_norm_inv(x) : NAN; case XEA_LOGNDTR: return xea_log_ndtr(x);
    case XEA_I0: return xea_bessel_i(0, x, 0); case XEA_I1: return xea_bessel_i(1, x, 0); case XEA_I0E: return xea_bessel_i(0, x, 1); case XEA_I1E: return xea_bessel_i(1, x, 1);
    case XEA_J0: return fabs(x) < 1e6 ? xs_bessel_j(0, x) : NAN; case XEA_J1: return fabs(x) < 1e6 ? xs_bessel_j(1, x) : NAN; case XEA_Y0: return x > 0 ? xs_bessel_y(0, x) : NAN; case XEA_Y1: return x > 0 ? xs_bessel_y(1, x) : NAN; case XEA_K0: return x > 0 ? xs_bessel_ik(0, x, 1) : NAN; case XEA_K1: return x > 0 ? xs_bessel_ik(1, x, 1) : NAN;
    case XEA_RELU: return x > 0 ? x : 0; case XEA_RELU6: return x < 0 ? 0 : x > 6 ? 6 : x; case XEA_LEAKY: return x > 0 ? x : x * p[0]; case XEA_ELU: return x > 0 ? x : p[0] * expm1(x); case XEA_CELU: return x > 0 ? x : p[0] * expm1(x / p[0]);
    case XEA_SELU: return 1.0507009873554804934193349852946 * (x > 0 ? x : 1.6732632423543772848170429916717 * expm1(x));
    case XEA_GELU: return p[0] != 0 ? x / 2 * (1 + tanh(0.79788456080286535588 * (x + 0.044715 * x * x * x))) : x * xs_norm(x);
    case XEA_SILU: return x * xea_sigmoid(x); case XEA_MISH: return x * tanh(xea_softplus(x)); case XEA_SOFTPLUS: return xea_softplus(p[0] * x) / p[0]; case XEA_SOFTSIGN: return x / (1 + fabs(x)); case XEA_SIGMOID: return xea_sigmoid(x); case XEA_LOGSIG: return -xea_softplus(-x);
    case XEA_HARDSIG: return x <= -3 ? 0 : x >= 3 ? 1 : x / 6 + 0.5; case XEA_HARDSWISH: return x <= -3 ? 0 : x >= 3 ? x : x * (x + 3) / 6; case XEA_HARDTANH: return x < p[0] ? p[0] : x > p[1] ? p[1] : x;
    case XEA_SOFTSHRINK: return x > p[0] ? x - p[0] : x < -p[0] ? x + p[0] : 0; case XEA_HARDSHRINK: return fabs(x) > p[0] ? x : 0; case XEA_TANHSHRINK: return x - tanh(x); case XEA_THRESHOLD: default: return x > p[0] ? x : p[1];
    }
}
static int xea_unary(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}; double p[2]; XEA_NULL(o)
    const double first = how == XEA_LEAKY ? 0.01 : how == XEA_SOFTSHRINK || how == XEA_HARDSHRINK ? 0.5 : how == XEA_ELU || how == XEA_CELU || how == XEA_SOFTPLUS ? 1 : how == XEA_HARDTANH ? -1 : how == XEA_CLIP ? -INFINITY : 0, second = how == XEA_HARDTANH ? 1 : how == XEA_CLIP ? INFINITY : 0;
    if (xq_in(c, a, &t) || xea_num(c, a, n, 1, first, &p[0]) || xea_num(c, a, n, 2, second, &p[1])) return -1;
    if (t.im) {
        if (how == XEA_ABS) { for (uint64_t k = 0; k < t.n; k++) t.v[k] = hypot(t.v[k], t.im[k]); t.im = NULL; return xq_out(c, &t, o); }
        if (how == XEA_NEG) { for (uint64_t k = 0; k < t.n; k++) { t.v[k] = -t.v[k]; t.im[k] = -t.im[k]; } return xq_out(c, &t, o); }
        return x_no(c, VU_E_DATA, "real numbers are needed here, these are complex");
    }
    if ((how == XEA_CELU || how == XEA_SOFTPLUS) && p[0] == 0) return x_no(c, VU_E_DATA, "this number must not be 0");
    for (uint64_t k = 0; k < t.n; k++) t.v[k] = xea_one(how, t.v[k], p);
    return xq_out(c, &t, o);
}

/* two or three of forms that fit: a dimension of 1, or one that is missing in front, is repeated */
typedef struct { uint32_t nd, shape[XQ_DIMS]; uint64_t step[3][XQ_DIMS]; } XeaFit;
static int xea_fit(XCtx *c, const XTen *t, int m, XeaFit *f) {
    memset(f, 0, sizeof *f); for (int k = 0; k < m; k++) if (t[k].nd > f->nd) f->nd = t[k].nd;
    uint64_t all[3] = {1, 1, 1};
    for (uint32_t d = f->nd; d-- > 0;) {
        f->shape[d] = 1;
        for (int k = 0; k < m; k++) { const uint32_t s = d + t[k].nd >= f->nd ? t[k].shape[d + t[k].nd - f->nd] : 1; if (s != 1) { if (f->shape[d] != 1 && f->shape[d] != s) return x_no(c, VU_E_DATA, "the forms do not fit together: %u and %u", f->shape[d], s); f->shape[d] = s; } f->step[k][d] = s == 1 ? 0 : all[k]; all[k] *= s; }
    }
    return 0;
}
static void xea_next(const XeaFit *f, int m, uint32_t *pos, uint64_t *at) { for (uint32_t d = f->nd; d-- > 0;) { for (int k = 0; k < m; k++) at[k] += f->step[k][d]; if (++pos[d] < f->shape[d]) return; for (int k = 0; k < m; k++) at[k] -= f->step[k][d] * f->shape[d]; pos[d] = 0; } }
enum { XEA_ATAN2, XEA_HYPOT, XEA_MOD, XEA_FMOD, XEA_FLOORDIV, XEA_COPYSIGN, XEA_LOGADD, XEA_XLOGY, XEA_XLOG1PY, XEA_RELENTR, XEA_SQDIFF, XEA_DIVNONAN, XEA_HEAVISIDE, XEA_EQ, XEA_NE, XEA_LT, XEA_LE, XEA_GT, XEA_GE, XEA_AND, XEA_OR, XEA_XOR, XEA_GCD, XEA_LCM, XEA_CLOSE, XEA_GAMMAINC, XEA_GAMMAINCC, XEA_BETALN, XEA_POLYGAMMA, XEA_ZETA, XEA_WHERE, XEA_LERP };
static double xea_pair(int how, double x, double y, const double *p) {
    if (how == XEA_CLOSE && isnan(x) && isnan(y)) return 1;
    if (isnan(x) || isnan(y)) return how == XEA_CLOSE ? 0 : NAN;
    switch (how) {
    case XEA_ATAN2: return atan2(x, y); case XEA_HYPOT: return hypot(x, y); case XEA_MOD: return xea_mod(x, y); case XEA_FMOD: return y == 0 ? NAN : fmod(x, y); case XEA_FLOORDIV: return floor((x - xea_mod(x, y)) / y + 0.5); case XEA_COPYSIGN: return copysign(x, y);
    case XEA_LOGADD: { const double m = x > y ? x : y; return m + log1p(exp(-fabs(x - y))); }
    case XEA_XLOGY: return x == 0 ? 0 : x * log(y); case XEA_XLOG1PY: return x == 0 ? 0 : x * log1p(y); case XEA_RELENTR: return x == 0 && y >= 0 ? 0 : x > 0 && y > 0 ? x * log(x / y) : NAN; case XEA_SQDIFF: return (x - y) * (x - y); case XEA_DIVNONAN: return y == 0 ? 0 : x / y;
    case XEA_HEAVISIDE: return x < 0 ? 0 : x > 0 ? 1 : y; case XEA_EQ: return x == y; case XEA_NE: return x != y; case XEA_LT: return x < y; case XEA_LE: return x <= y; case XEA_GT: return x > y; case XEA_GE: return x >= y; case XEA_AND: return x != 0 && y != 0; case XEA_OR: return x != 0 || y != 0; case XEA_XOR: return (x != 0) != (y != 0);
    case XEA_GCD: case XEA_LCM: { if (x != trunc(x) || y != trunc(y) || fabs(x) > 9007199254740992.0 || fabs(y) > 9007199254740992.0) return NAN; double u = fabs(x), v = fabs(y); while (v != 0) { const double r = fmod(u, v); u = v; v = r; } return how == XEA_GCD ? u : u == 0 ? 0 : fabs(x) / u * fabs(y); }
    case XEA_CLOSE: return x == y || fabs(x - y) <= p[1] + p[0] * fabs(y);
    case XEA_GAMMAINC: return y == 0 ? 0 : xs_gam(x, y, 0); case XEA_GAMMAINCC: return y == 0 ? 1 : xs_gam(x, y, 1); case XEA_BETALN: return xs_lbeta(x, y); case XEA_POLYGAMMA: return xea_polygamma(x, y); case XEA_ZETA: default: return xea_zeta(x, y);
    }
}
static int xea_binary(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t[3] = {0}, r = {0}; XeaFit f = {0}; double p[2] = {1e-5, 1e-8}; uint32_t pos[XQ_DIMS] = {0}; uint64_t at[3] = {0, 0, 0}; const int m = how >= XEA_WHERE ? 3 : 2; XEA_NULL(o)
    for (int k = 0; k < m; k++) if (xq_real(c, &a[k], &t[k])) return -1;
    if (how == XEA_CLOSE && (xea_num(c, a, n, 2, p[0], &p[0]) || xea_num(c, a, n, 3, p[1], &p[1]))) return -1;
    if (xea_fit(c, t, m, &f) || xq_new(c, f.nd, f.shape, 0, &r)) return -1;
    for (uint64_t k = 0; k < r.n; k++) {
        const double x = t[0].v[at[0]], y = t[1].v[at[1]];
        r.v[k] = how == XEA_WHERE ? isnan(x) ? NAN : x != 0 ? y : t[2].v[at[2]] : how == XEA_LERP ? x + (y - x) * t[2].v[at[2]] : xea_pair(how, x, y, p);
        xea_next(&f, m, pos, at);
    }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- over one or more dimensions */

typedef struct { double v; uint64_t i; } XeaKey;
/* isnan is -1 on Windows (MinGW), not 1: != 0 wherever it is calculated with */
static int xea_up(const void *a, const void *b) { const XeaKey *x = (const XeaKey *)a, *y = (const XeaKey *)b; const int p = isnan(x->v) != 0, q = isnan(y->v) != 0; return p != q ? p - q : !p && x->v != y->v ? (x->v < y->v ? -1 : 1) : x->i < y->i ? -1 : x->i > y->i; }      /* gaps last, equal ones in their order */
static int xea_down(const void *a, const void *b) { const XeaKey *x = (const XeaKey *)a, *y = (const XeaKey *)b; const int p = isnan(x->v) != 0, q = isnan(y->v) != 0; return p != q ? p - q : !p && x->v != y->v ? (x->v > y->v ? -1 : 1) : x->i < y->i ? -1 : x->i > y->i; }
static int xea_less(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return isnan(x) || isnan(y) ? (isnan(x) != 0) - (isnan(y) != 0) : (x > y) - (x < y); }
enum { XEA_STD, XEA_VARI, XEA_MEDIAN, XEA_QUANTILE, XEA_LOGSUM, XEA_NORM, XEA_ANY, XEA_ALL, XEA_COUNT, XEA_PTP, XEA_SKEW, XEA_KURT, XEA_NSUM, XEA_NMEAN, XEA_NMIN, XEA_NMAX, XEA_NSTD, XEA_NMEDIAN };
static double xea_fold(int how, double *v, uint64_t m, double p) {
    double s = 0, w = 0;
    if (how >= XEA_NSUM) { uint64_t k = 0; for (uint64_t i = 0; i < m; i++) if (!isnan(v[i])) v[k++] = v[i]; m = k; if (how == XEA_NSUM) { for (uint64_t i = 0; i < m; i++) s += v[i]; return s; } how = how == XEA_NSTD ? XEA_STD : how == XEA_NMEDIAN ? XEA_MEDIAN : how; }
    if (how == XEA_ANY || how == XEA_ALL || how == XEA_COUNT) { uint64_t k = 0; for (uint64_t i = 0; i < m; i++) k += v[i] != 0; return how == XEA_ANY ? k > 0 : how == XEA_ALL ? k == m : (double)k; }
    if (how == XEA_LOGSUM) { double top = -INFINITY; for (uint64_t i = 0; i < m; i++) { if (isnan(v[i])) return NAN; if (v[i] > top) top = v[i]; } for (uint64_t i = 0; i < m; i++) s += exp(v[i] - top); return top + log(s); }
    if (how == XEA_NORM) { double top = p < 0 ? INFINITY : 0; for (uint64_t i = 0; i < m; i++) { const double x = fabs(v[i]); if (isnan(x)) return NAN; if (isinf(p)) top = p < 0 ? fmin(top, x) : fmax(top, x); else s += p == 0 ? x != 0 : p == 2 ? x * x : p == 1 ? x : pow(x, p); } return isinf(p) ? top : p == 0 || p == 1 ? s : p == 2 ? sqrt(s) : pow(s, 1 / p); }
    if (!m) return NAN;
    if (how == XEA_MEDIAN || how == XEA_QUANTILE) {
        for (uint64_t i = 0; i < m; i++) if (isnan(v[i])) return NAN;
        qsort(v, (size_t)m, 8, xea_less); const double at = (how == XEA_MEDIAN ? 0.5 : p) * (double)(m - 1); const uint64_t i = (uint64_t)at; return i + 1 < m ? v[i] + (v[i + 1] - v[i]) * (at - (double)i) : v[m - 1];
    }
    if (how == XEA_PTP || how == XEA_NMIN || how == XEA_NMAX) { double lo = v[0], hi = v[0]; for (uint64_t i = 0; i < m; i++) { if (isnan(v[i])) return NAN; if (v[i] < lo) lo = v[i]; if (v[i] > hi) hi = v[i]; } return how == XEA_PTP ? hi - lo : how == XEA_NMIN ? lo : hi; }
    for (uint64_t i = 0; i < m; i++) s += v[i];
    s /= (double)m; if (how == XEA_NMEAN) return s;
    double c3 = 0, c4 = 0; for (uint64_t i = 0; i < m; i++) { const double d = v[i] - s; w += d * d; c3 += d * d * d; c4 += d * d * d * d; }
    const double q = (double)m; if (how == XEA_SKEW || how == XEA_KURT) return w == 0 ? NAN : how == XEA_SKEW ? c3 / q / pow(w / q, 1.5) : c4 / q / (w / q * (w / q)) - 3;
    if (q - p <= 0) return NAN;
    return how == XEA_VARI ? w / (q - p) : sqrt(w / (q - p));
}
/* which dimensions: none said: all; one, or a list of them */
static int xea_axes(XCtx *c, const XVal *a, uint32_t n, uint32_t k, uint32_t nd, uint32_t *mask) {
    XTen t = {0}; *mask = (1u << nd) - 1; if (k >= n || a[k].t == XV_NULL) return 0;
    if (xq_real(c, &a[k], &t)) return -1;
    *mask = 0; for (uint64_t i = 0; i < t.n; i++) { const double d = t.v[i] < 0 ? t.v[i] + nd : t.v[i]; if (!(d >= 0 && d < nd) || d != trunc(d) || *mask >> (uint32_t)d & 1) return x_no(c, VU_E_DATA, "there is no such dimension"); *mask |= 1u << (uint32_t)d; }
    return 0;
}
/* list, dimensions, [the number that belongs to the function,] keep: a dimension of 1 stays */
static int xea_reduce(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, r = {0}; uint32_t mask, shape[XQ_DIMS] = {0}, nd = 0, pos[XQ_DIMS] = {0}, in[XQ_DIMS] = {0}, ni = 0, out[XQ_DIMS] = {0}, no = 0; uint64_t step[XQ_DIMS] = {0}, m = 1; double p, keep; XEA_NULL(o)
    const int with = how <= XEA_VARI || how == XEA_QUANTILE || how == XEA_NORM || how == XEA_NSTD;
    if (xq_real(c, a, &t) || xea_axes(c, a, n, 1, t.nd, &mask) || xea_num(c, a, n, 2, how == XEA_NORM ? 2 : how == XEA_QUANTILE ? 0.5 : 0, &p) || xea_num(c, a, n, with ? 3 : 2, 0, &keep)) return -1;
    if (how == XEA_QUANTILE && !(p >= 0 && p <= 1)) return x_no(c, VU_E_DATA, "a quantile is from 0 to 1");
    for (uint32_t d = t.nd; d-- > 0;) { step[d] = m; m *= t.shape[d]; }
    m = 1; for (uint32_t d = 0; d < t.nd; d++) if (mask >> d & 1) { in[ni++] = d; m *= t.shape[d]; if (keep != 0) shape[nd++] = 1; } else { out[no++] = d; shape[nd++] = t.shape[d]; }
    if (xq_new(c, nd, shape, 0, &r)) return -1;
    double *v = (double *)xm_get(c->mem, m * 8 + 8); if (!v) return x_big(c);
    uint64_t at = 0;
    for (uint64_t k = 0; k < r.n; k++) {
        uint64_t q = at; uint32_t p2[XQ_DIMS] = {0};
        for (uint64_t i = 0; i < m; i++) { v[i] = t.v[q]; for (uint32_t d = ni; d-- > 0;) { q += step[in[d]]; if (++p2[d] < t.shape[in[d]]) break; q -= step[in[d]] * t.shape[in[d]]; p2[d] = 0; } }
        r.v[k] = xea_fold(how, v, m, p);
        for (uint32_t d = no; d-- > 0;) { at += step[out[d]]; if (++pos[d] < t.shape[out[d]]) break; at -= step[out[d]] * t.shape[out[d]]; pos[d] = 0; }
    }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- line by line along a dimension: m numbers in, k out */

typedef int (*XeaLine)(XCtx *c, const double *v, uint64_t m, double *z, uint64_t k, void *with);
static int xea_lines(XCtx *c, const XTen *t, uint32_t ax, uint64_t k, XeaLine f, void *with, XTen *r) {
    uint32_t shape[XQ_DIMS] = {0}; uint64_t in = 1, out = 1; const uint64_t m = t->shape[ax];
    if (k > UINT32_MAX) return x_big(c);
    memcpy(shape, t->shape, sizeof shape); shape[ax] = (uint32_t)k;
    for (uint32_t d = 0; d < t->nd; d++) { if (d < ax) out *= t->shape[d]; if (d > ax) in *= t->shape[d]; }
    if (xq_new(c, t->nd, shape, 0, r)) return -1;
    double *v = (double *)xm_get(c->mem, (m + k) * 8 + 16), *z = v + m; if (!v) return x_big(c);
    for (uint64_t p = 0; p < out; p++) for (uint64_t q = 0; q < in; q++) {
        const double *s = t->v + p * m * in + q; double *w = r->v + p * k * in + q;
        for (uint64_t i = 0; i < m; i++) v[i] = s[i * in];
        if (f(c, v, m, z, k, with)) return -1;
        for (uint64_t i = 0; i < k; i++) w[i * in] = z[i];
    }
    return 0;
}
enum { XEA_CUMPROD, XEA_CUMMAX, XEA_CUMMIN, XEA_CUMLOGSUM, XEA_LOGSOFTMAX, XEA_SOFTMIN, XEA_UNIT, XEA_ZSCORE, XEA_MINMAX, XEA_FLIP, XEA_DIFF, XEA_SORT, XEA_ARGSORT };
typedef struct { int how; double p, q; XeaKey *key; } XeaDo;
static int xea_line(XCtx *c, const double *v, uint64_t m, double *z, uint64_t k, void *with) {
    const XeaDo *w = (const XeaDo *)with; double s = 0, top = -INFINITY; (void)c;
    switch (w->how) {
    case XEA_CUMPROD: s = 1; for (uint64_t i = 0; i < m; i++) z[i] = s *= v[i]; return 0;
    case XEA_CUMMAX: case XEA_CUMMIN: for (uint64_t i = 0; i < m; i++) { if (!i || isnan(v[i]) || (w->how == XEA_CUMMAX ? v[i] > s : v[i] < s)) s = isnan(s) ? s : v[i]; z[i] = s; } return 0;
    case XEA_CUMLOGSUM: s = -INFINITY; for (uint64_t i = 0; i < m; i++) z[i] = s = isinf(s) && s < 0 ? v[i] : xea_pair(XEA_LOGADD, s, v[i], NULL); return 0;
    case XEA_LOGSOFTMAX: case XEA_SOFTMIN: { const double g = w->how == XEA_SOFTMIN ? -1 : 1; for (uint64_t i = 0; i < m; i++) if (g * v[i] > top) top = g * v[i]; for (uint64_t i = 0; i < m; i++) s += exp(g * v[i] - top); for (uint64_t i = 0; i < m; i++) z[i] = g > 0 ? v[i] - top - log(s) : exp(-v[i] - top) / s; return 0; }
    case XEA_UNIT: memcpy(z, v, (size_t)m * 8); s = xea_fold(XEA_NORM, z, m, w->p); if (s < 1e-12) s = 1e-12; for (uint64_t i = 0; i < m; i++) z[i] = v[i] / s; return 0;
    case XEA_ZSCORE: { memcpy(z, v, (size_t)m * 8); for (uint64_t i = 0; i < m; i++) s += v[i]; s /= (double)m; const double d = xea_fold(XEA_STD, z, m, w->p); for (uint64_t i = 0; i < m; i++) z[i] = d > 0 ? (v[i] - s) / d : NAN; return 0; }
    case XEA_MINMAX: { double lo = INFINITY; for (uint64_t i = 0; i < m; i++) { if (v[i] < lo) lo = v[i]; if (v[i] > top) top = v[i]; } for (uint64_t i = 0; i < m; i++) z[i] = isnan(v[i]) ? NAN : top > lo ? w->p + (v[i] - lo) / (top - lo) * (w->q - w->p) : w->p; return 0; }
    case XEA_FLIP: for (uint64_t i = 0; i < m; i++) z[i] = v[m - 1 - i]; return 0;
    case XEA_DIFF: { double *u = (double *)v; for (uint64_t r = 0; r < m - k; r++) for (uint64_t i = 0; i + 1 < m - r; i++) u[i] = u[i + 1] - u[i]; memcpy(z, u, (size_t)k * 8); return 0; }      /* v is the copy of xea_lines */
    case XEA_SORT: case XEA_ARGSORT: default: for (uint64_t i = 0; i < m; i++) w->key[i] = (XeaKey){v[i], i}; qsort(w->key, (size_t)m, sizeof *w->key, w->p != 0 ? xea_down : xea_up); for (uint64_t i = 0; i < k; i++) z[i] = w->how == XEA_SORT ? w->key[i].v : (double)w->key[i].i; return 0;
    }
}
static int xea_along(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, r = {0}; uint32_t ax; XeaDo w = {how, 0, 1, NULL}; XEA_NULL(o)
    if (xq_real(c, a, &t) || xea_ax(c, a, n, 1, t.nd, t.nd - 1, &ax) || xea_num(c, a, n, 2, how == XEA_UNIT ? 2 : how == XEA_DIFF ? 1 : 0, &w.p) || xea_num(c, a, n, 3, 1, &w.q)) return -1;
    uint64_t k = t.shape[ax];
    if (how == XEA_FLIP && (n < 2 || a[1].t == XV_NULL)) { for (uint64_t i = 0, j = t.n; i + 1 < j; i++) { const double z = t.v[i]; t.v[i] = t.v[--j]; t.v[j] = z; } return xq_out(c, &t, o); }      /* all dimensions */
    if (how == XEA_DIFF) { if (!(w.p >= 0 && w.p <= 1000) || w.p != trunc(w.p)) return x_no(c, VU_E_DATA, "how often: a whole number from 0"); k = (double)k > w.p ? k - (uint64_t)w.p : 0; }
    if (how >= XEA_SORT && !(w.key = (XeaKey *)xm_get(c->mem, (k + 1) * sizeof *w.key))) return x_big(c);
    return xea_lines(c, &t, ax, k, xea_line, &w, &r) ? -1 : xq_out(c, &r, o);
}
/* the k largest or smallest of every line -> {"values", "indices"} */
static int xea_top(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const char *const name[] = {"values", "indices"}; XTen t = {0}, r[2] = {0}; uint32_t ax; int64_t k; double small; XeaDo w = {XEA_SORT, 1, 0, NULL}; (void)how; XEA_NULL(o)
    if (xq_real(c, a, &t) || xea_ax(c, a, n, 2, t.nd, t.nd - 1, &ax) || xq_int(c, &a[1], 0, t.shape[ax], &k) || xea_num(c, a, n, 3, 0, &small)) return -1;
    w.p = small == 0; if (!(w.key = (XeaKey *)xm_get(c->mem, ((uint64_t)t.shape[ax] + 1) * sizeof *w.key))) return x_big(c);
    if (xea_lines(c, &t, ax, (uint64_t)k, xea_line, &w, &r[0])) return -1;
    w.how = XEA_ARGSORT; return xea_lines(c, &t, ax, (uint64_t)k, xea_line, &w, &r[1]) ? -1 : xq_parts(c, name, r, 2, o);
}

/* ---------------------------------------------------------------- all numbers as one list: different ones, classes, places */

enum { XEA_UNIQUE, XEA_SEARCH, XEA_BINCOUNT, XEA_HISTOGRAM, XEA_NONZERO, XEA_ISIN, XEA_SELECT, XEA_AVERAGE, XEA_CONFUSION };
static int xea_set(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, r[3] = {0}; double f, g; XEA_NULL(o)
    if (xq_real(c, a, &t)) return -1;
    switch (how) {
    case XEA_UNIQUE: {
        static const char *const name[] = {"values", "inverse", "counts"}; uint64_t m = 0;
        XeaKey *k = (XeaKey *)xm_get(c->mem, (t.n + 1) * sizeof *k); if (!k) return x_big(c);
        for (uint64_t i = 0; i < t.n; i++) k[i] = (XeaKey){t.v[i], i};
        qsort(k, (size_t)t.n, sizeof *k, xea_up);
        for (uint64_t i = 0; i < t.n; i++) m += !i || (k[i].v != k[i - 1].v && !(isnan(k[i].v) && isnan(k[i - 1].v)));
        if (xq_line(c, m, 0, &r[0]) || xq_like(c, &t, &r[1]) || xq_line(c, m, 0, &r[2])) return -1;
        m = 0; for (uint64_t i = 0; i < t.n; i++) { if (!i || (k[i].v != k[i - 1].v && !(isnan(k[i].v) && isnan(k[i - 1].v)))) r[0].v[m++] = k[i].v; r[1].v[k[i].i] = (double)(m - 1); r[2].v[m - 1]++; }
        return xq_parts(c, name, r, 3, o);
    }
    case XEA_SEARCH: {                                               /* the first is sorted: where would these stand */
        if (xq_real(c, &a[1], &u) || xea_num(c, a, n, 2, 0, &f)) return -1;
        if (t.nd != 1) return x_no(c, VU_E_DATA, "a sorted vector was expected first");
        for (uint64_t i = 0; i < u.n; i++) { uint64_t lo = 0, hi = t.n; while (lo < hi) { const uint64_t q = (lo + hi) / 2; if (f != 0 ? t.v[q] <= u.v[i] || isnan(u.v[i]) : t.v[q] < u.v[i] || (isnan(u.v[i]) && !isnan(t.v[q]))) lo = q + 1; else hi = q; } u.v[i] = (double)lo; }
        return xq_out(c, &u, o);
    }
    case XEA_BINCOUNT: {                                             /* how often 0, 1, 2 .. */
        const int w = n > 1 && a[1].t != XV_NULL; int64_t least; if ((w && xq_real(c, &a[1], &u)) || xea_whole(c, a, n, 2, 0, 0, 1 << 24, &least)) return -1;
        if (w && u.n != t.n) return x_no(c, VU_E_DATA, "every number needs a weight");
        uint64_t m = (uint64_t)least; for (uint64_t i = 0; i < t.n; i++) { if (!(t.v[i] >= 0 && t.v[i] < 1 << 24) || t.v[i] != trunc(t.v[i])) return x_no(c, VU_E_DATA, "whole numbers from 0 to 16777215 were expected"); if ((uint64_t)t.v[i] >= m) m = (uint64_t)t.v[i] + 1; }
        if (xq_line(c, m, 0, &r[0])) return -1;
        for (uint64_t i = 0; i < t.n; i++) r[0].v[(uint64_t)t.v[i]] += w ? u.v[i] : 1;
        return xq_out(c, &r[0], o);
    }
    case XEA_HISTOGRAM: {
        static const char *const name[] = {"counts", "edges"}; int64_t m; double lo = INFINITY, hi = -INFINITY; if (xea_whole(c, a, n, 1, 10, 1, 1 << 24, &m)) return -1;
        for (uint64_t i = 0; i < t.n; i++) { if (t.v[i] < lo) lo = t.v[i]; if (t.v[i] > hi) hi = t.v[i]; }
        if (!(lo <= hi)) { lo = 0; hi = 1; }
        if (xea_num(c, a, n, 2, lo, &f) || xea_num(c, a, n, 3, hi, &g)) return -1;
        if (g < f) return x_no(c, VU_E_DATA, "the upper end is below the lower one");
        if (g == f) { f -= 0.5; g += 0.5; }
        if (xq_line(c, (uint64_t)m, 0, &r[0]) || xq_line(c, (uint64_t)m + 1, 0, &r[1])) return -1;
        for (int64_t i = 0; i <= m; i++) r[1].v[i] = i == m ? g : f + (g - f) * ((double)i / (double)m);
        for (uint64_t i = 0; i < t.n; i++) { if (!(t.v[i] >= f && t.v[i] <= g)) continue; int64_t k = (int64_t)((t.v[i] - f) / (g - f) * (double)m); if (k >= m) k = m - 1; if (t.v[i] < r[1].v[k]) k--; else if (k + 1 < m && t.v[i] >= r[1].v[k + 1]) k++; r[0].v[k]++; }
        return xq_parts(c, name, r, 2, o);
    }
    case XEA_NONZERO: {
        uint64_t m = 0; for (uint64_t i = 0; i < t.n; i++) m += t.v[i] != 0;
        if (m > UINT32_MAX || xq_mat(c, (uint32_t)m, t.nd, &r[0])) return c->code ? -1 : x_big(c);
        m = 0; for (uint64_t i = 0; i < t.n; i++) if (t.v[i] != 0) { uint64_t q = i; for (uint32_t d = t.nd; d-- > 0;) { r[0].v[m * t.nd + d] = (double)(q % t.shape[d]); q /= t.shape[d]; } m++; }
        return xq_out(c, &r[0], o);
    }
    case XEA_ISIN:
        if (xq_real(c, &a[1], &u)) return -1;
        qsort(u.v, (size_t)u.n, 8, xea_less);
        for (uint64_t i = 0; i < t.n; i++) t.v[i] = u.n && bsearch(&t.v[i], u.v, (size_t)u.n, 8, xea_less) != NULL && !isnan(t.v[i]);
        return xq_out(c, &t, o);
    case XEA_SELECT: { uint64_t m = 0; if (xq_real(c, &a[1], &u)) return -1; if (u.n != t.n) return x_no(c, VU_E_DATA, "the list and what chooses from it have different forms"); for (uint64_t i = 0; i < t.n; i++) if (u.v[i] != 0 && !isnan(u.v[i])) t.v[m++] = t.v[i]; if (m > UINT32_MAX) return x_big(c); t.nd = 1; t.shape[0] = (uint32_t)m; t.n = m; return xq_out(c, &t, o); }
    case XEA_AVERAGE: {                                              /* list, weights (of the same form, or of one dimension), dimension */
        uint32_t ax = 0; const int some = n > 2 && a[2].t != XV_NULL; uint64_t in = 1, out = 1; if (xq_real(c, &a[1], &u) || (some && xea_ax(c, a, n, 2, t.nd, 0, &ax))) return -1;
        if (!some) { t.nd = 1; if (t.n > UINT32_MAX) return x_big(c); t.shape[0] = (uint32_t)t.n; }
        const uint64_t m = t.shape[ax]; const int full = u.n == t.n; uint32_t shape[XQ_DIMS] = {0}, nd = 0; if (!full && u.n != m) return x_no(c, VU_E_DATA, "the weights do not fit");
        for (uint32_t d = 0; d < t.nd; d++) { if (d < ax) out *= t.shape[d]; if (d > ax) in *= t.shape[d]; if (d != ax) shape[nd++] = t.shape[d]; }
        if (xq_new(c, nd, shape, 0, &r[0])) return -1;
        for (uint64_t p = 0; p < out; p++) for (uint64_t q = 0; q < in; q++) { double s = 0, w = 0; for (uint64_t i = 0; i < m; i++) { const uint64_t k = (p * m + i) * in + q; const double z = u.v[full ? k : i]; s += t.v[k] * z; w += z; } r[0].v[p * in + q] = w == 0 ? NAN : s / w; }
        return xq_out(c, &r[0], o);
    }
    case XEA_CONFUSION: default: {                                   /* what is true, what was said, how many classes: rows are what is true */
        int64_t m; double top = -1; if (xq_real(c, &a[1], &u)) return -1; if (u.n != t.n) return x_no(c, VU_E_DATA, "the two lists have different lengths");
        for (uint64_t i = 0; i < 2 * t.n; i++) { const double z = i < t.n ? t.v[i] : u.v[i - t.n]; if (!(z >= 0 && z < 4096) || z != trunc(z)) return x_no(c, VU_E_DATA, "classes are whole numbers from 0 to 4095"); if (z > top) top = z; }
        if (xea_whole(c, a, n, 2, (int64_t)top + 1, (int64_t)top + 1, 4096, &m) || xq_mat(c, (uint32_t)m, (uint32_t)m, &r[0])) return -1;
        for (uint64_t i = 0; i < t.n; i++) r[0].v[(uint64_t)t.v[i] * (uint64_t)m + (uint64_t)u.v[i]]++;
        return xq_out(c, &r[0], o);
    }
    }
}

/* ---------------------------------------------------------------- their form */

enum { XEA_STACK, XEA_TILE, XEA_REPEAT, XEA_ROLL, XEA_PAD, XEA_SQUEEZE, XEA_EXPAND, XEA_BROADCAST, XEA_TAKE, XEA_GATHER, XEA_SEGMENT, XEA_ONEHOT, XEA_TRIL, XEA_TRIU, XEA_FRAME, XEA_SPLIT };
static int xea_form(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, u = {0}, r = {0}; uint32_t ax = 0, nd, shape[XQ_DIMS] = {0}; uint64_t in = 1, out = 1; int64_t i; double f; XEA_NULL(o)
    if (xq_in(c, a, &t)) return -1;
    if (t.im && how != XEA_SQUEEZE && how != XEA_EXPAND) return x_no(c, VU_E_DATA, "real numbers are needed here, these are complex");
    memcpy(shape, t.shape, sizeof shape); nd = t.nd;
#define XEA_SIDES() for (uint32_t d = 0; d < t.nd; d++) { if (d < ax) out *= t.shape[d]; if (d > ax) in *= t.shape[d]; }
    switch (how) {
    case XEA_STACK: {                                                /* a, b, .. of one form, and at the end the new dimension, or the first */
        uint32_t m = n; if (nd == XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS);
        if (n > 1 && t.nd && !xv_long(&a[n - 1])) { m--; if (xq_axis(c, &a[n - 1], t.nd + 1, &ax)) return -1; }
        for (uint32_t d = 0; d < t.nd; d++) { if (d < ax) out *= t.shape[d]; else in *= t.shape[d]; }
        for (uint32_t d = nd; d > ax; d--) shape[d] = shape[d - 1];
        shape[ax] = m; if (xq_new(c, nd + 1, shape, 0, &r)) return -1;
        for (uint32_t k = 0; k < m; k++) { if (k && xq_real(c, &a[k], &t)) return -1; int same = t.nd == nd; for (uint32_t d = 0; same && d < nd; d++) same = t.shape[d] == shape[d < ax ? d : d + 1]; if (!same) return x_no(c, VU_E_DATA, "the forms are not the same"); for (uint64_t p = 0; p < out; p++) memcpy(r.v + (p * m + k) * in, t.v + p * in, (size_t)in * 8); }
        return xq_out(c, &r, o);
    }
    case XEA_TILE: case XEA_BROADCAST: {
        uint32_t want[XQ_DIMS], w; uint64_t step[XQ_DIMS] = {0}, m = 1; uint32_t pos[XQ_DIMS] = {0};
        if (xq_shape(c, a + 1, n - 1, 0, &w, want)) return -1;
        nd = w > t.nd ? w : t.nd; if (how == XEA_BROADCAST && w < t.nd) return x_no(c, VU_E_DATA, "this form does not fit");
        for (uint32_t d = nd; d-- > 0;) { const uint32_t s = d + t.nd >= nd ? t.shape[d + t.nd - nd] : 1, g = d + w >= nd ? want[d + w - nd] : 1; step[d] = m; m *= s; if (how == XEA_TILE) { if ((uint64_t)s * g > UINT32_MAX) return x_big(c); shape[d] = s * g; } else { if (s != g && s != 1) return x_no(c, VU_E_DATA, "this form does not fit: %u and %u", s, g); shape[d] = g; } }
        if (xq_new(c, nd, shape, 0, &r)) return -1;
        for (uint64_t k = 0; k < r.n; k++) { uint64_t at = 0; for (uint32_t d = 0; d < nd; d++) { const uint32_t s = d + t.nd >= nd ? t.shape[d + t.nd - nd] : 1; at += pos[d] % s * step[d]; } r.v[k] = t.v[at]; for (uint32_t d = nd; d-- > 0;) { if (++pos[d] < shape[d]) break; pos[d] = 0; } }
        return xq_out(c, &r, o);
    }
    case XEA_REPEAT: case XEA_ROLL: {                                /* list, how often or how far, dimension; none: all numbers in one line */
        const int all = n < 3 || a[2].t == XV_NULL; uint32_t was[XQ_DIMS]; memcpy(was, t.shape, sizeof was); if (xq_int(c, &a[1], how == XEA_ROLL ? INT32_MIN : 0, INT32_MAX, &i)) return -1;
        if (all) { if (t.n > UINT32_MAX) return x_big(c); t.nd = 1; t.shape[0] = shape[0] = (uint32_t)t.n; } else if (xq_axis(c, &a[2], t.nd, &ax)) return -1;
        XEA_SIDES() const uint64_t m = t.shape[ax];
        if (how == XEA_REPEAT) { if (m * (uint64_t)i > UINT32_MAX) return x_big(c); shape[ax] = (uint32_t)(m * (uint64_t)i); }
        if (xq_new(c, t.nd, shape, 0, &r)) return -1;
        for (uint64_t p = 0; p < out; p++) for (uint64_t k = 0; k < shape[ax]; k++) { const uint64_t s = how == XEA_REPEAT ? k / (uint64_t)i : (uint64_t)((((int64_t)k - i) % (int64_t)m + (int64_t)m) % (int64_t)m); memcpy(r.v + (p * shape[ax] + k) * in, t.v + (p * m + s) * in, (size_t)in * 8); }
        if (how == XEA_ROLL && all) { r.nd = nd; memcpy(r.shape, was, sizeof was); }
        return xq_out(c, &r, o);
    }
    case XEA_PAD: {                                                  /* list, how many ([before, after] of every dimension, or one number), way, value */
        int64_t lo[XQ_DIMS], hi[XQ_DIMS]; int way; uint64_t step[XQ_DIMS] = {0}, m = 1; uint32_t pos[XQ_DIMS] = {0};
        if (xq_real(c, &a[1], &u) || xea_word(c, a, n, 2, " constant edge reflect symmetric wrap ", 0, &way) || xea_num(c, a, n, 3, 0, &f)) return -1;
        for (uint64_t k = 0; k < u.n; k++) if (!(u.v[k] >= 0 && u.v[k] < 1e9) || u.v[k] != trunc(u.v[k])) return x_no(c, VU_E_DATA, "how many: whole numbers from 0");
        if (u.n != 1 && u.n != 2 && u.n != 2ull * t.nd) return x_no(c, VU_E_DATA, "one number, [before, after], or a pair for each of the %u dimensions", t.nd);
        for (uint32_t d = t.nd; d-- > 0;) { lo[d] = (int64_t)u.v[u.n > 2 ? 2 * d : 0]; hi[d] = (int64_t)u.v[u.n > 2 ? 2 * d + 1 : u.n - 1]; if ((uint64_t)t.shape[d] + (uint64_t)lo[d] + (uint64_t)hi[d] > UINT32_MAX) return x_big(c); if (way && !t.shape[d]) return x_no(c, VU_E_DATA, "there is nothing to go on with"); shape[d] = t.shape[d] + (uint32_t)(lo[d] + hi[d]); step[d] = m; m *= t.shape[d]; }
        if (xq_new(c, t.nd, shape, 0, &r)) return -1;
        for (uint64_t k = 0; k < r.n; k++) {
            uint64_t at = 0; int off = 0;
            for (uint32_t d = 0; d < t.nd; d++) {
                const int64_t s = t.shape[d]; int64_t q = (int64_t)pos[d] - lo[d];
                if (q < 0 || q >= s) { if (!way) { off = 1; break; } if (way == 1) q = q < 0 ? 0 : s - 1; else if (way == 4) q = (q % s + s) % s; else { const int64_t w = way == 2 ? 2 * (s - 1) : 2 * s; if (w == 0) q = 0; else { q = (q % w + w) % w; if (q >= s) q = way == 2 ? w - q : w - 1 - q; } } }
                at += (uint64_t)q * step[d];
            }
            r.v[k] = off ? f : t.v[at]; for (uint32_t d = t.nd; d-- > 0;) { if (++pos[d] < shape[d]) break; pos[d] = 0; }
        }
        return xq_out(c, &r, o);
    }
    case XEA_SQUEEZE:
        if (n > 1 && a[1].t != XV_NULL) { if (xq_axis(c, &a[1], t.nd, &ax)) return -1; if (t.shape[ax] != 1) return x_no(c, VU_E_DATA, "this dimension has %u numbers, not 1", t.shape[ax]); for (uint32_t d = ax; d + 1 < t.nd; d++) t.shape[d] = t.shape[d + 1]; t.nd--; }
        else { nd = 0; for (uint32_t d = 0; d < t.nd; d++) if (t.shape[d] != 1) t.shape[nd++] = t.shape[d]; t.nd = nd; }
        return xq_out(c, &t, o);
    case XEA_EXPAND: if (t.nd == XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS); if (n > 1 && a[1].t != XV_NULL && xq_axis(c, &a[1], t.nd + 1, &ax)) return -1; for (uint32_t d = t.nd; d > ax; d--) t.shape[d] = t.shape[d - 1]; t.shape[ax] = 1; t.nd++; return xq_out(c, &t, o);
    case XEA_TAKE: case XEA_GATHER: {                                /* TAKE: whole parts, by their places. GATHER: for every place of the answer another one along the dimension */
        if (xq_real(c, &a[1], &u) || xea_ax(c, a, n, 2, t.nd, how == XEA_TAKE ? 0 : t.nd - 1, &ax)) return -1;
        XEA_SIDES() const uint64_t m = t.shape[ax]; for (uint64_t k = 0; k < u.n; k++) { if (u.v[k] < 0) u.v[k] += (double)m; if (!(u.v[k] >= 0 && u.v[k] < (double)m) || u.v[k] != trunc(u.v[k])) return x_no(c, VU_E_DATA, "there is no such place: this dimension has %llu", (unsigned long long)m); }
        if (how == XEA_TAKE) {
            nd = 0; if (t.nd - 1 + u.nd > XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS);
            for (uint32_t d = 0; d < ax; d++) shape[nd++] = t.shape[d];
            for (uint32_t d = 0; d < u.nd; d++) shape[nd++] = u.shape[d];
            for (uint32_t d = ax + 1; d < t.nd; d++) shape[nd++] = t.shape[d];
            if (xq_new(c, nd, shape, 0, &r)) return -1;
            for (uint64_t p = 0; p < out; p++) for (uint64_t k = 0; k < u.n; k++) memcpy(r.v + (p * u.n + k) * in, t.v + (p * m + (uint64_t)u.v[k]) * in, (size_t)in * 8);
            return xq_out(c, &r, o);
        }
        for (uint32_t d = 0; d < t.nd; d++) if (u.nd != t.nd || (d != ax && u.shape[d] != t.shape[d])) return x_no(c, VU_E_DATA, "the places need the form of the list, except along the dimension");
        if (xq_like(c, &u, &r)) return -1;
        for (uint64_t p = 0; p < out; p++) for (uint64_t k = 0; k < u.shape[ax]; k++) for (uint64_t q = 0; q < in; q++) { const uint64_t w = (p * u.shape[ax] + k) * in + q; r.v[w] = t.v[(p * m + (uint64_t)u.v[w]) * in + q]; }
        return xq_out(c, &r, o);
    }
    case XEA_SEGMENT: {                                              /* list, the group of every part, sum mean max min prod, how many groups */
        int way; int64_t m = 0; if (!t.nd) return x_no(c, VU_E_DATA, "a list was expected");
        if (xq_vec(c, &a[1], &u) || xea_word(c, a, n, 2, " sum mean max min prod ", 0, &way)) return -1;
        if (u.n != t.shape[0]) return x_no(c, VU_E_DATA, "%u parts need as many groups", t.shape[0]);
        for (uint64_t k = 0; k < u.n; k++) { if (!(u.v[k] >= 0 && u.v[k] < 1 << 24) || u.v[k] != trunc(u.v[k])) return x_no(c, VU_E_DATA, "groups are whole numbers from 0"); if ((int64_t)u.v[k] >= m) m = (int64_t)u.v[k] + 1; }
        if (xea_whole(c, a, n, 3, m, m, 1 << 24, &m)) return -1;
        shape[0] = (uint32_t)m; if (xq_new(c, t.nd, shape, 0, &r)) return -1;
        XEA_SIDES() double *many = (double *)xm_get(c->mem, (uint64_t)m * 8 + 8); if (!many) return x_big(c); memset(many, 0, (size_t)m * 8);
        for (uint64_t k = 0; k < u.n; k++) { const uint64_t g = (uint64_t)u.v[k]; const int first = many[g]++ == 0; for (uint64_t q = 0; q < in; q++) { double *z = &r.v[g * in + q]; const double x = t.v[k * in + q]; *z = first ? x : way < 2 ? *z + x : way == 2 ? fmax(*z, x) : way == 3 ? fmin(*z, x) : *z * x; } }
        for (uint64_t g = 0; g < (uint64_t)m; g++) for (uint64_t q = 0; q < in; q++) { double *z = &r.v[g * in + q]; if (many[g] == 0) *z = way == 0 ? 0 : way == 4 ? 1 : NAN; else if (way == 1) *z /= many[g]; }
        return xq_out(c, &r, o);
    }
    case XEA_ONEHOT: {
        double top = -1; for (uint64_t k = 0; k < t.n; k++) { if (!(t.v[k] >= 0 && t.v[k] < 1 << 24) || t.v[k] != trunc(t.v[k])) return x_no(c, VU_E_DATA, "classes are whole numbers from 0"); if (t.v[k] > top) top = t.v[k]; }
        if (xea_whole(c, a, n, 1, (int64_t)top + 1, (int64_t)top + 1, 1 << 24, &i)) return -1;
        if (nd == XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS);
        shape[nd] = (uint32_t)i; if (xq_new(c, nd + 1, shape, 0, &r)) return -1;
        for (uint64_t k = 0; k < t.n; k++) r.v[k * (uint64_t)i + (uint64_t)t.v[k]] = 1;
        return xq_out(c, &r, o);
    }
    case XEA_TRIL: case XEA_TRIU: {
        if (t.nd < 2) return x_no(c, VU_E_DATA, "a matrix was expected");
        if (xea_whole(c, a, n, 1, 0, -4294967296LL, 4294967296LL, &i)) return -1;
        const uint64_t R = t.shape[t.nd - 2], C = t.shape[t.nd - 1]; for (uint64_t k = 0; k < t.n; k++) { const int64_t col = (int64_t)(k % C), row = (int64_t)(k / C % R); if (how == XEA_TRIL ? col - row > i : col - row < i) t.v[k] = 0; }
        return xq_out(c, &t, o);
    }
    case XEA_FRAME: {                                                /* parts of `size` numbers of the last dimension, a new one every `step` */
        int64_t s; if (!t.nd || t.nd == XQ_DIMS) return x_no(c, VU_E_DATA, "a list was expected"); const uint64_t m = t.shape[t.nd - 1]; if (xq_int(c, &a[1], 1, INT32_MAX, &i) || xea_whole(c, a, n, 2, 1, 1, INT32_MAX, &s)) return -1;
        const uint64_t parts = m >= (uint64_t)i ? (m - (uint64_t)i) / (uint64_t)s + 1 : 0; out = m ? t.n / m : 0;
        shape[nd - 1] = (uint32_t)parts; shape[nd] = (uint32_t)i; if (xq_new(c, nd + 1, shape, 0, &r)) return -1;
        for (uint64_t p = 0; p < out; p++) for (uint64_t k = 0; k < parts; k++) memcpy(r.v + (p * parts + k) * (uint64_t)i, t.v + p * m + k * (uint64_t)s, (size_t)i * 8);
        return xq_out(c, &r, o);
    }
    case XEA_SPLIT: default: {                                       /* list, how many equal parts or [size, size ..], dimension -> a list of the parts */
        if (xq_real(c, &a[1], &u) || xea_ax(c, a, n, 2, t.nd, 0, &ax)) return -1;
        XEA_SIDES() const uint64_t m = t.shape[ax]; uint64_t parts = u.n, sum = 0; const int even = !u.nd;
        if (even) { if (!(u.v[0] >= 1 && u.v[0] <= 1e6) || u.v[0] != trunc(u.v[0]) || m % (uint64_t)u.v[0]) return x_no(c, VU_E_DATA, "%llu numbers cannot be cut into equal parts like this", (unsigned long long)m); parts = (uint64_t)u.v[0]; }
        else { for (uint64_t k = 0; k < u.n; k++) { if (!(u.v[k] >= 0 && u.v[k] <= (double)m) || u.v[k] != trunc(u.v[k])) return x_no(c, VU_E_DATA, "sizes are whole numbers from 0"); sum += (uint64_t)u.v[k]; } if (sum != m) return x_no(c, VU_E_DATA, "the sizes add up to %llu, not to %llu", (unsigned long long)sum, (unsigned long long)m); }
        XTen all = t; all.nd = t.nd; char *b = (char *)malloc((size_t)(xq_room(&all) + parts * 64 + parts * 2 * (out + 2) * 16 + 16)), *w = b; if (!b) return x_big(c);
        *w++ = '['; uint64_t lo = 0;
        for (uint64_t k = 0; k < parts; k++) {
            const uint64_t s = even ? m / parts : (uint64_t)u.v[k]; shape[ax] = (uint32_t)s; if (xq_new(c, t.nd, shape, 0, &r)) { free(b); return -1; }
            for (uint64_t p = 0; p < out; p++) memcpy(r.v + p * s * in, t.v + (p * m + lo) * in, (size_t)(s * in) * 8);
            if (k) *w++ = ',';
            w = xq_text(&r, w); lo += s;
        }
        *w++ = ']'; const int rc = xv_copy(c, XV_JSON, b, (uint64_t)(w - b), o); free(b); return rc;
    }
    }
#undef XEA_SIDES
}

/* ---------------------------------------------------------------- made from nothing */

static uint64_t xea_mix(uint64_t *s) { uint64_t z = *s += 0x9e3779b97f4a7c15u; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9u; z = (z ^ z >> 27) * 0x94d049bb133111ebu; return z ^ z >> 31; }      /* splitmix64: the same numbers for the same start, everywhere */
static double xea_any(uint64_t *s) { return ((double)(xea_mix(s) >> 11) + 0.5) * 0x1p-53; }      /* above 0, below 1 */
enum { XEA_LINSPACE, XEA_LOGSPACE, XEA_FULL, XEA_RAND, XEA_RANDN, XEA_PERM, XEA_MESH };
static int xea_make(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen r = {0}, t[XQ_DIMS] = {0}; double f, g, b = 10; int64_t i, m; uint32_t nd, shape[XQ_DIMS] = {0}; XEA_NULL(o)
    if (how == XEA_LINSPACE || how == XEA_LOGSPACE) {
        if (xl_float(c, a, &f) || xl_float(c, &a[1], &g) || xea_whole(c, a, n, 2, 50, 0, 1 << 28, &m) || xea_num(c, a, n, 3, 10, &b) || xq_line(c, (uint64_t)m, 0, &r)) return -1;
        for (i = 0; i < m; i++) { const double z = i && i + 1 == m ? g : f + (m > 1 ? (g - f) * ((double)i / (double)(m - 1)) : 0); r.v[i] = how == XEA_LINSPACE ? z : pow(b, z); }
        return xq_out(c, &r, o);
    }
    if (how == XEA_MESH) {                                           /* x, y, ..: a list of tensors, one for each, as large as all together (the first is the row) */
        uint64_t all = 1; if (n > XQ_DIMS - 1) return x_no(c, VU_E_LIMIT, "at most %d vectors", XQ_DIMS - 1);
        shape[0] = n; for (uint32_t k = 0; k < n; k++) { if (xq_vec(c, &a[k], &t[k])) return -1; shape[k + 1] = t[k].shape[0]; }
        if (xq_new(c, n + 1, shape, 0, &r)) return -1;
        for (uint32_t k = n; k-- > 0;) { const uint64_t one = r.n / n; for (uint64_t q = 0; q < one; q++) r.v[k * one + q] = t[k].v[q / all % t[k].n]; all *= t[k].n; }
        return xq_out(c, &r, o);
    }
    if (how == XEA_FULL ? xl_float(c, a, &f) : xq_int(c, a, 0, 9007199254740992LL, &i)) return -1;
    if (xq_shape(c, a + 1, n - 1, 0, &nd, shape) || xq_new(c, nd, shape, 0, &r)) return -1;
    if (how == XEA_FULL) { for (uint64_t k = 0; k < r.n; k++) r.v[k] = f; return xq_out(c, &r, o); }
    uint64_t s = (uint64_t)i;
    for (uint64_t k = 0; k < r.n; k++) { if (how == XEA_RANDN) { const double u = xea_any(&s), v = xea_any(&s), w = sqrt(-2 * log(u)); r.v[k] = w * cos(2 * XEA_PI * v); if (k + 1 < r.n) r.v[++k] = w * sin(2 * XEA_PI * v); } else r.v[k] = how == XEA_RAND ? xea_any(&s) : (double)k; }
    if (how == XEA_PERM) for (uint64_t k = r.n; k > 1; k--) { const uint64_t q = (uint64_t)(xea_any(&s) * (double)k); const double z = r.v[k - 1]; r.v[k - 1] = r.v[q]; r.v[q] = z; }
    return xq_out(c, &r, o);
}

/* ---------------------------------------------------------------- products with named dimensions */

/* EINSUM('ij,jk->ik', a, b): over every letter; those that are missing behind -> are added up */
static int xea_einsum(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal e; XTen t[8] = {0}, r = {0}; uint32_t size[128], many[128], shape[XQ_DIMS] = {0}, nd = 0, nl = 0; uint64_t step[8][24], back[24], at[8] = {0}, to = 0; uint8_t let[24], out[XQ_DIMS] = {0}; uint32_t pos[24] = {0}; double all = 1; (void)how; XEA_NULL(o)
    if (x_text(c, a, &e)) return -1;
    if (n > 9) return x_no(c, VU_E_LIMIT, "at most 8 tensors");
    memset(size, 0xff, sizeof size); memset(many, 0, sizeof many); memset(step, 0, sizeof step); memset(back, 0, sizeof back);
    char s[256]; uint32_t len = 0, k = 0, d = 0, arrow = UINT32_MAX;
    for (uint64_t i = 0; i < e.n; i++) { const char x = (char)e.v.p[i]; if (x == ' ') continue; if (len == sizeof s - 1) return x_no(c, VU_E_LIMIT, "this is too long"); if (x == '>' && len && s[len - 1] == '-') { arrow = len - 1; s[len++] = x; continue; } if (!isalpha((unsigned char)x) && x != ',' && x != '-') return x_no(c, VU_E_DATA, "letters, commas and -> were expected, as in ij,jk->ik"); s[len++] = x; }
    const uint32_t end = arrow == UINT32_MAX ? len : arrow;
    for (uint32_t q = 1; q < n; q++) if (xq_real(c, &a[q], &t[q - 1])) return -1;
    uint8_t which[24 * 8][2]; uint32_t nw = 0; uint64_t w[24 * 8];
    for (uint32_t i = 0; i <= end; i++) {
        if (i == end || s[i] == ',') { if (k + 1 >= n) return x_no(c, VU_E_DATA, "there are fewer tensors than groups of letters"); if (d != t[k].nd) return x_no(c, VU_E_DATA, "tensor %u has %u dimensions, and %u letters", k + 1, t[k].nd, d); k++; d = 0; continue; }
        const uint8_t l = (uint8_t)s[i]; if (l == '-' || k + 1 >= n || d >= t[k].nd) return x_no(c, VU_E_DATA, "the letters do not fit the tensors");
        if (size[l] != UINT32_MAX && size[l] != t[k].shape[d]) return x_no(c, VU_E_DATA, "'%c' stands for %u and for %u", l, size[l], t[k].shape[d]);
        size[l] = t[k].shape[d]; many[l]++; uint64_t m = 1; for (uint32_t q = d + 1; q < t[k].nd; q++) m *= t[k].shape[q];
        which[nw][0] = (uint8_t)k; which[nw][1] = l; w[nw++] = m; d++;
    }
    if (k + 1 != n) return x_no(c, VU_E_DATA, "there are more tensors than groups of letters");
    if (arrow != UINT32_MAX) for (uint32_t i = arrow + 2; i < len; i++) { const uint8_t l = (uint8_t)s[i]; if (!isalpha(l) || size[l] == UINT32_MAX || memchr(out, l, nd) || nd == XQ_DIMS) return x_no(c, VU_E_DATA, "'%c' cannot stand behind the arrow", l); out[nd++] = l; }
    else for (uint8_t l = 'A'; l <= 'z'; l++) if (isalpha(l) && many[l] == 1) { if (nd == XQ_DIMS) return x_no(c, VU_E_LIMIT, "at most %d dimensions", XQ_DIMS); out[nd++] = l; }
    for (uint32_t q = 0; q < nd; q++) { let[nl++] = out[q]; shape[q] = size[out[q]]; }
    for (uint8_t l = 'A'; l <= 'z'; l++) if (isalpha(l) && many[l] && !memchr(out, l, nd)) { if (nl == 24) return x_no(c, VU_E_LIMIT, "at most 24 letters"); let[nl++] = l; }
    for (uint32_t q = 0; q < nl; q++) all *= size[let[q]];
    if (all > 2e10) return x_no(c, VU_E_LIMIT, "these tensors are too large for a command");
    if (xq_new(c, nd, shape, 0, &r)) return -1;
    for (uint32_t q = 0; q < nw; q++) for (uint32_t l = 0; l < nl; l++) if (let[l] == which[q][1]) step[which[q][0]][l] += w[q];
    { uint64_t m = 1; for (uint32_t q = nd; q-- > 0;) { back[q] = m; m *= shape[q]; } }
    const uint32_t K = n - 1;
    for (uint64_t i = 0; i < (uint64_t)all; i++) {
        double z = 1; for (uint32_t q = 0; q < K; q++) z *= t[q].v[at[q]];
        r.v[to] += z;
        for (uint32_t l = nl; l-- > 0;) { for (uint32_t q = 0; q < K; q++) at[q] += step[q][l]; to += back[l]; if (++pos[l] < size[let[l]]) break; for (uint32_t q = 0; q < K; q++) at[q] -= step[q][l] * size[let[l]]; to -= back[l] * size[let[l]]; pos[l] = 0; }
    }
    return xq_out(c, &r, o);
}
/* TENSORDOT: the last k dimensions of a with the first k of b. MATMUL: the last two of each, all the others side by side */
static int xea_dot(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen x = {0}, y = {0}, r = {0}; uint32_t shape[2 * XQ_DIMS] = {0}, nd = 0; XEA_NULL(o)
    if (xq_real(c, a, &x) || xq_real(c, &a[1], &y)) return -1;
    if (!how) {
        int64_t k; uint64_t m = 1; if (xea_whole(c, a, n, 2, 2, 0, XQ_DIMS, &k)) return -1;
        if (k > x.nd || k > y.nd) return x_no(c, VU_E_DATA, "so many dimensions are not there");
        for (int64_t d = 0; d < k; d++) { if (x.shape[x.nd - k + d] != y.shape[d]) return x_no(c, VU_E_DATA, "the forms do not fit together: %u and %u", x.shape[x.nd - k + d], y.shape[d]); m *= y.shape[d]; }
        for (uint32_t d = 0; d + k < x.nd; d++) shape[nd++] = x.shape[d];
        for (uint32_t d = (uint32_t)k; d < y.nd; d++) shape[nd++] = y.shape[d];
        if (xq_new(c, nd, shape, 0, &r)) return -1;
        if (!m) return xq_out(c, &r, o);
        if ((double)(x.n / m) * (double)y.n > 1e11) return x_no(c, VU_E_LIMIT, "these tensors are too large for a command");
        xq_times(x.v, y.v, r.v, x.n / m, m, y.n / m); return xq_out(c, &r, o);
    }
    if (x.nd < 2 || y.nd < 2) return x_no(c, VU_E_DATA, "matrices were expected");
    const uint32_t R = x.shape[x.nd - 2], M = x.shape[x.nd - 1], W = y.shape[y.nd - 1]; if (M != y.shape[y.nd - 2]) return x_no(c, VU_E_DATA, "%u columns do not go with %u rows", M, y.shape[y.nd - 2]);
    XTen side[2] = {x, y}; side[0].nd = x.nd - 2; side[1].nd = y.nd - 2; XeaFit f = {0}; uint32_t pos[XQ_DIMS] = {0}; uint64_t at[3] = {0, 0, 0}, all = 1;
    if (xea_fit(c, side, 2, &f)) return -1;
    for (uint32_t d = 0; d < f.nd; d++) { shape[nd++] = f.shape[d]; all *= f.shape[d]; }
    shape[nd++] = R; shape[nd++] = W; if ((double)all * R * M * W > 1e11) return x_no(c, VU_E_LIMIT, "these tensors are too large for a command");
    if (xq_new(c, nd, shape, 0, &r)) return -1;
    for (uint64_t k = 0; k < all; k++) { xq_times(x.v + at[0] * R * M, y.v + at[1] * M * W, r.v + k * R * W, R, M, W); xea_next(&f, 2, pos, at); }
    return xq_out(c, &r, o);
}

#define XEA_U(name, more, how) {name, 1, 1 + (more), 1, how, xea_unary}
#define XEA_B(name, how) {name, 2, 2, 1, how, xea_binary}
#define X_ELEMENT_FNS \
    XEA_U("tensor_abs", 0, XEA_ABS), XEA_U("tensor_neg", 0, XEA_NEG), XEA_U("tensor_sign", 0, XEA_SIGN), XEA_U("tensor_exp", 0, XEA_EXP), XEA_U("tensor_exp2", 0, XEA_EXP2), XEA_U("tensor_expm1", 0, XEA_EXPM1), XEA_U("tensor_log", 0, XEA_LOG), XEA_U("tensor_log1p", 0, XEA_LOG1P), XEA_U("tensor_log2", 0, XEA_LOG2), XEA_U("tensor_log10", 0, XEA_LOG10), \
    XEA_U("tensor_sqrt", 0, XEA_SQRT), XEA_U("tensor_rsqrt", 0, XEA_RSQRT), XEA_U("tensor_cbrt", 0, XEA_CBRT), XEA_U("tensor_square", 0, XEA_SQUARE), XEA_U("tensor_reciprocal", 0, XEA_RECIP), XEA_U("tensor_sin", 0, XEA_SIN), XEA_U("tensor_cos", 0, XEA_COS), XEA_U("tensor_tan", 0, XEA_TAN), XEA_U("tensor_asin", 0, XEA_ASIN), XEA_U("tensor_acos", 0, XEA_ACOS), XEA_U("tensor_atan", 0, XEA_ATAN), \
    XEA_U("tensor_sinh", 0, XEA_SINH), XEA_U("tensor_cosh", 0, XEA_COSH), XEA_U("tensor_tanh", 0, XEA_TANH), XEA_U("tensor_asinh", 0, XEA_ASINH), XEA_U("tensor_acosh", 0, XEA_ACOSH), XEA_U("tensor_atanh", 0, XEA_ATANH), XEA_U("tensor_floor", 0, XEA_FLOOR), XEA_U("tensor_ceil", 0, XEA_CEIL), XEA_U("tensor_round", 1, XEA_ROUND), XEA_U("tensor_trunc", 0, XEA_TRUNC), XEA_U("tensor_frac", 0, XEA_FRAC), \
    XEA_U("tensor_radians", 0, XEA_RAD), XEA_U("tensor_degrees", 0, XEA_DEG), XEA_U("tensor_not", 0, XEA_NOT), XEA_U("tensor_isnull", 0, XEA_ISNAN), XEA_U("tensor_fill", 1, XEA_FILL), XEA_U("tensor_clip", 2, XEA_CLIP), \
    XEA_U("tensor_erf", 0, XEA_ERF), XEA_U("tensor_erfc", 0, XEA_ERFC), XEA_U("tensor_erfcx", 0, XEA_ERFCX), XEA_U("tensor_erfinv", 0, XEA_ERFINV), XEA_U("tensor_gamma", 0, XEA_GAMMA), XEA_U("tensor_lgamma", 0, XEA_LGAMMA), XEA_U("tensor_digamma", 0, XEA_DIGAMMA), XEA_U("tensor_sinc", 0, XEA_SINC), XEA_U("tensor_entr", 0, XEA_ENTR), XEA_U("tensor_logit", 0, XEA_LOGIT), \
    XEA_U("tensor_ndtr", 0, XEA_NDTR), XEA_U("tensor_ndtri", 0, XEA_NDTRI), XEA_U("tensor_log_ndtr", 0, XEA_LOGNDTR), XEA_U("tensor_i0", 0, XEA_I0), XEA_U("tensor_i1", 0, XEA_I1), XEA_U("tensor_i0e", 0, XEA_I0E), XEA_U("tensor_i1e", 0, XEA_I1E), XEA_U("tensor_j0", 0, XEA_J0), XEA_U("tensor_j1", 0, XEA_J1), XEA_U("tensor_y0", 0, XEA_Y0), XEA_U("tensor_y1", 0, XEA_Y1), XEA_U("tensor_k0", 0, XEA_K0), XEA_U("tensor_k1", 0, XEA_K1), \
    XEA_U("nn_relu", 0, XEA_RELU), XEA_U("nn_relu6", 0, XEA_RELU6), XEA_U("nn_leaky_relu", 1, XEA_LEAKY), XEA_U("nn_elu", 1, XEA_ELU), XEA_U("nn_celu", 1, XEA_CELU), XEA_U("nn_selu", 0, XEA_SELU), XEA_U("nn_gelu", 1, XEA_GELU), XEA_U("nn_silu", 0, XEA_SILU), XEA_U("nn_mish", 0, XEA_MISH), XEA_U("nn_softplus", 1, XEA_SOFTPLUS), XEA_U("nn_softsign", 0, XEA_SOFTSIGN), XEA_U("nn_sigmoid", 0, XEA_SIGMOID), XEA_U("nn_logsigmoid", 0, XEA_LOGSIG), \
    XEA_U("nn_hardsigmoid", 0, XEA_HARDSIG), XEA_U("nn_hardswish", 0, XEA_HARDSWISH), XEA_U("nn_hardtanh", 2, XEA_HARDTANH), XEA_U("nn_softshrink", 1, XEA_SOFTSHRINK), XEA_U("nn_hardshrink", 1, XEA_HARDSHRINK), XEA_U("nn_tanhshrink", 0, XEA_TANHSHRINK), XEA_U("nn_threshold", 2, XEA_THRESHOLD), \
    XEA_B("tensor_atan2", XEA_ATAN2), XEA_B("tensor_hypot", XEA_HYPOT), XEA_B("tensor_mod", XEA_MOD), XEA_B("tensor_fmod", XEA_FMOD), XEA_B("tensor_floordiv", XEA_FLOORDIV), XEA_B("tensor_copysign", XEA_COPYSIGN), XEA_B("tensor_logaddexp", XEA_LOGADD), XEA_B("tensor_xlogy", XEA_XLOGY), XEA_B("tensor_xlog1py", XEA_XLOG1PY), XEA_B("tensor_rel_entr", XEA_RELENTR), \
    XEA_B("tensor_squared_difference", XEA_SQDIFF), XEA_B("tensor_divide_no_nan", XEA_DIVNONAN), XEA_B("tensor_heaviside", XEA_HEAVISIDE), XEA_B("tensor_eq", XEA_EQ), XEA_B("tensor_ne", XEA_NE), XEA_B("tensor_lt", XEA_LT), XEA_B("tensor_le", XEA_LE), XEA_B("tensor_gt", XEA_GT), XEA_B("tensor_ge", XEA_GE), XEA_B("tensor_and", XEA_AND), XEA_B("tensor_or", XEA_OR), XEA_B("tensor_xor", XEA_XOR), \
    XEA_B("tensor_gcd", XEA_GCD), XEA_B("tensor_lcm", XEA_LCM), {"tensor_isclose", 2, 4, 1, XEA_CLOSE, xea_binary}, XEA_B("tensor_gammainc", XEA_GAMMAINC), XEA_B("tensor_gammaincc", XEA_GAMMAINCC), XEA_B("tensor_betaln", XEA_BETALN), XEA_B("tensor_polygamma", XEA_POLYGAMMA), XEA_B("tensor_zeta", XEA_ZETA), {"tensor_where", 3, 3, 1, XEA_WHERE, xea_binary}, {"tensor_lerp", 3, 3, 1, XEA_LERP, xea_binary}, \
    {"tensor_std", 1, 4, 1, XEA_STD, xea_reduce}, {"tensor_var", 1, 4, 1, XEA_VARI, xea_reduce}, {"tensor_median", 1, 3, 1, XEA_MEDIAN, xea_reduce}, {"tensor_quantile", 1, 4, 1, XEA_QUANTILE, xea_reduce}, {"tensor_logsumexp", 1, 3, 1, XEA_LOGSUM, xea_reduce}, {"tensor_norm", 1, 4, 1, XEA_NORM, xea_reduce}, {"tensor_any", 1, 3, 1, XEA_ANY, xea_reduce}, {"tensor_all", 1, 3, 1, XEA_ALL, xea_reduce}, \
    {"tensor_count_nonzero", 1, 3, 1, XEA_COUNT, xea_reduce}, {"tensor_ptp", 1, 3, 1, XEA_PTP, xea_reduce}, {"tensor_skew", 1, 3, 1, XEA_SKEW, xea_reduce}, {"tensor_kurtosis", 1, 3, 1, XEA_KURT, xea_reduce}, {"tensor_nansum", 1, 3, 1, XEA_NSUM, xea_reduce}, {"tensor_nanmean", 1, 3, 1, XEA_NMEAN, xea_reduce}, {"tensor_nanmin", 1, 3, 1, XEA_NMIN, xea_reduce}, {"tensor_nanmax", 1, 3, 1, XEA_NMAX, xea_reduce}, {"tensor_nanstd", 1, 4, 1, XEA_NSTD, xea_reduce}, {"tensor_nanmedian", 1, 3, 1, XEA_NMEDIAN, xea_reduce}, \
    {"tensor_cumprod", 1, 2, 1, XEA_CUMPROD, xea_along}, {"tensor_cummax", 1, 2, 1, XEA_CUMMAX, xea_along}, {"tensor_cummin", 1, 2, 1, XEA_CUMMIN, xea_along}, {"tensor_logcumsumexp", 1, 2, 1, XEA_CUMLOGSUM, xea_along}, {"tensor_log_softmax", 1, 2, 1, XEA_LOGSOFTMAX, xea_along}, {"tensor_softmin", 1, 2, 1, XEA_SOFTMIN, xea_along}, {"tensor_normalize", 1, 3, 1, XEA_UNIT, xea_along}, {"tensor_zscore", 1, 3, 1, XEA_ZSCORE, xea_along}, {"tensor_minmax", 1, 4, 1, XEA_MINMAX, xea_along}, \
    {"tensor_flip", 1, 2, 1, XEA_FLIP, xea_along}, {"tensor_diff", 1, 3, 1, XEA_DIFF, xea_along}, {"tensor_sort", 1, 3, 1, XEA_SORT, xea_along}, {"tensor_argsort", 1, 3, 1, XEA_ARGSORT, xea_along}, {"tensor_topk", 2, 4, 1, 0, xea_top}, \
    {"tensor_unique", 1, 1, 1, XEA_UNIQUE, xea_set}, {"tensor_searchsorted", 2, 3, 1, XEA_SEARCH, xea_set}, {"tensor_bincount", 1, 3, 1, XEA_BINCOUNT, xea_set}, {"tensor_histogram", 1, 4, 1, XEA_HISTOGRAM, xea_set}, {"tensor_nonzero", 1, 1, 1, XEA_NONZERO, xea_set}, {"tensor_isin", 2, 2, 1, XEA_ISIN, xea_set}, {"tensor_select", 2, 2, 1, XEA_SELECT, xea_set}, {"tensor_average", 2, 3, 1, XEA_AVERAGE, xea_set}, {"nn_confusion", 2, 3, 1, XEA_CONFUSION, xea_set}, \
    {"tensor_stack", 1, -1, 1, XEA_STACK, xea_form}, {"tensor_tile", 2, 9, 1, XEA_TILE, xea_form}, {"tensor_repeat", 2, 3, 1, XEA_REPEAT, xea_form}, {"tensor_roll", 2, 3, 1, XEA_ROLL, xea_form}, {"tensor_pad", 2, 4, 1, XEA_PAD, xea_form}, {"tensor_squeeze", 1, 2, 1, XEA_SQUEEZE, xea_form}, {"tensor_expand", 1, 2, 1, XEA_EXPAND, xea_form}, {"tensor_broadcast", 2, 9, 1, XEA_BROADCAST, xea_form}, \
    {"tensor_take", 2, 3, 1, XEA_TAKE, xea_form}, {"tensor_gather", 2, 3, 1, XEA_GATHER, xea_form}, {"tensor_segment", 2, 4, 1, XEA_SEGMENT, xea_form}, {"tensor_one_hot", 1, 2, 1, XEA_ONEHOT, xea_form}, {"tensor_tril", 1, 2, 1, XEA_TRIL, xea_form}, {"tensor_triu", 1, 2, 1, XEA_TRIU, xea_form}, {"tensor_frame", 2, 3, 1, XEA_FRAME, xea_form}, {"tensor_split", 2, 3, 1, XEA_SPLIT, xea_form}, \
    {"tensor_linspace", 2, 3, 1, XEA_LINSPACE, xea_make}, {"tensor_logspace", 2, 4, 1, XEA_LOGSPACE, xea_make}, {"tensor_full", 2, 9, 1, XEA_FULL, xea_make}, {"tensor_random", 2, 9, 1, XEA_RAND, xea_make}, {"tensor_random_normal", 2, 9, 1, XEA_RANDN, xea_make}, {"tensor_permutation", 2, 2, 1, XEA_PERM, xea_make}, {"tensor_meshgrid", 1, 7, 1, XEA_MESH, xea_make}, \
    {"tensor_einsum", 2, 9, 1, 0, xea_einsum}, {"tensor_dot", 2, 3, 1, 0, xea_dot}, {"tensor_matmul", 2, 2, 1, 1, xea_dot},
#endif
