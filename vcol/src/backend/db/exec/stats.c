/* stats.c: distributions and their inverses, special functions, number systems, complex numbers and units, as a spreadsheet has them; and functions of a whole list of numbers (a JSON array, from json_agg).
 * Part of exec.c, which includes it behind cells.c. Names as there. The mathematics is that of the textbooks (Abramowitz and Stegun; Press et al. for the continued fractions) */
#ifndef VCOL_EXEC_H
typedef int vdb_stats_part_of_vcol_c;
#else

#define XS_BAD NAN                                                    /* no result: xl_give refuses it */
#if defined(__APPLE__)
extern double lgamma_r(double, int *);                               /* it is in the library; the header hides it when only POSIX is asked for */
#endif
static double xs_lgamma(double x) {
#if defined(_WIN32)
    return lgamma(x);
#else
    int s; return lgamma_r(x, &s);                                    /* lgamma writes to a variable that all threads share */
#endif
}
static double xs_gammafn(double x) {                                  /* whole numbers exactly */
    if (x == floor(x) && x > 0 && x < 171) { double f = 1; for (double k = 2; k < x; k++) f *= k; return f; }
    return x <= 0 && x == floor(x) ? XS_BAD : tgamma(x);
}
static double xs_lbeta(double a, double b) { return xs_lgamma(a) + xs_lgamma(b) - xs_lgamma(a + b); }
/* the regularized incomplete gamma function: below, or above when up */
static double xs_gam(double a, double x, int up) {
    if (!(a > 0) || !(x >= 0)) return XS_BAD;
    if (x == 0) return up;
    if (isinf(x)) return !up;
    const double front = exp(a * log(x) - x - xs_lgamma(a));
    if (x < a + 1) {
        double d = 1 / a, s = d;
        for (double k = a + 1; k < a + 100000; k++) { d *= x / k; s += d; if (d < s * 1e-17) break; }
        s *= front; return up ? 1 - s : s;
    }
    double b = x + 1 - a, c = 1e300, d = 1 / b, h = d;
    for (double k = 1; k < 100000; k++) {
        const double an = -k * (k - a); b += 2;
        d = an * d + b; if (fabs(d) < 1e-300) d = 1e-300;
        c = b + an / c; if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d; const double q = d * c; h *= q; if (fabs(q - 1) < 1e-16) break;
    }
    h *= front; return up ? h : 1 - h;
}
/* the regularized incomplete beta function */
static double xs_beta(double x, double a, double b) {
    if (!(a > 0) || !(b > 0) || !(x >= 0) || x > 1) return XS_BAD;
    if (x == 0 || x == 1) return x;
    if (x > (a + 1) / (a + b + 2)) return 1 - xs_beta(1 - x, b, a);
    double c = 1, d = 1 - (a + b) * x / (a + 1); if (fabs(d) < 1e-300) d = 1e-300;
    d = 1 / d; double h = d;
    for (double m = 1; m < 100000; m++) {
        double z = m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m));
        d = 1 + z * d; if (fabs(d) < 1e-300) d = 1e-300;
        c = 1 + z / c; if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d; h *= d * c;
        z = -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1));
        d = 1 + z * d; if (fabs(d) < 1e-300) d = 1e-300;
        c = 1 + z / c; if (fabs(c) < 1e-300) c = 1e-300;
        d = 1 / d; const double q = d * c; h *= q; if (fabs(q - 1) < 1e-16) break;
    }
    return h * exp(a * log(x) + b * log1p(-x) - xs_lbeta(a, b)) / a;
}
static double xs_phi(double z) { return exp(-z * z / 2) / 2.50662827463100050242; }
static double xs_norm(double z) { return erfc(-z / 1.41421356237309504880) / 2; }
static double xs_norm_inv(double p) {
    if (!(p > 0 && p < 1)) return XS_BAD;
    const double q = p < 0.5 ? p : 1 - p, t = sqrt(-2 * log(q));      /* Hastings, then Newton's way (Halley) to the last digit, on the side of the small tail */
    double z = -(t - (2.515517 + t * (0.802853 + t * 0.010328)) / (1 + t * (1.432788 + t * (0.189269 + t * 0.001308))));
    for (int k = 0; k < 6; k++) { const double e = (xs_norm(z) - q) / xs_phi(z), s = e / (1 + z * e / 2); z -= s; if (fabs(s) < 1e-16 * (1 + fabs(z))) break; }
    if (p == 0.5) z = 0;
    return p < 0.5 ? z : -z;
}
static double xs_t(double x, double df, int up) { const double h = xs_beta(df / (df + x * x), df / 2, 0.5) / 2; return (x > 0) == (up != 0) ? h : 1 - h; }      /* below x, or above */
static double xs_f(double x, double a, double b, int up) { return x <= 0 ? up : up ? xs_beta(b / (b + a * x), b / 2, a / 2) : xs_beta(a * x / (a * x + b), a / 2, b / 2); }
static double xs_logchoose(double n, double k) { return xs_lgamma(n + 1) - xs_lgamma(k + 1) - xs_lgamma(n - k + 1); }
static double xs_choose(double n, double k) { if (k < 0 || n < 0 || k > n) return XS_BAD; if (k > n - k) k = n - k; if (k > 1000) return exp(xs_logchoose(n, k)); double f = 1; for (double i = 1; i <= k; i++) f = nearbyint(f * (n - k + i) / i * 1e3) / 1e3 < 1e12 ? nearbyint(f * (n - k + i) / i) : f * (n - k + i) / i; return f; }
static double xs_binom(double k, double n, double p) { return p == 0 ? k == 0 : p == 1 ? k == n : exp(xs_logchoose(n, k) + k * log(p) + (n - k) * log1p(-p)); }
static double xs_binom_to(double k, double n, double p) { return k < 0 ? 0 : k >= n ? 1 : xs_beta(1 - p, n - k, k + 1); }
static double xs_hyper(double k, double n, double m, double all) { return k < 0 || k > n || k > m || n - k > all - m ? 0 : exp(xs_logchoose(m, k) + xs_logchoose(all - m, n - k) - xs_logchoose(all, n)); }

/* the x where a growing (or, down, a falling) distribution has the value p; the range is made wider until it is in it */
typedef double (*XsCdf)(double x, const double *v);
static double xs_cdf_gamma(double x, const double *v) { return xs_gam(v[0], x, 0); }
static double xs_cdf_gamma_up(double x, const double *v) { return -xs_gam(v[0], x, 1); }
static double xs_cdf_beta(double x, const double *v) { return xs_beta(x, v[0], v[1]); }
static double xs_cdf_f(double x, const double *v) { return xs_f(x, v[0], v[1], 0); }
static double xs_cdf_f_up(double x, const double *v) { return -xs_f(x, v[0], v[1], 1); }
static double xs_cdf_t_up(double x, const double *v) { return -xs_t(x, v[0], 1); }
static double xs_inverse(XsCdf f, const double *v, double p, double lo, double hi) {
    for (int k = 0; isinf(hi) || k; k++) { if (!k) hi = 1; if (f(hi, v) >= p) break; if (k > 1100) return XS_BAD; lo = hi; hi *= 2; }
    double a = f(lo, v) - p, b = f(hi, v) - p; int side = 0;
    if (isnan(a) || isnan(b) || a > 0 || b < 0) return XS_BAD;
    if (a == 0) return lo;
    for (int k = 0; k < 400 && hi - lo > 4e-16 * fabs(hi) && b != 0; k++) {      /* halving, and every other step a straight line between the ends */
        double m = (lo + hi) / 2;
        if (k & 1) { m = hi - b * (hi - lo) / (b - a); if (!(m > lo && m < hi)) m = (lo + hi) / 2; }
        const double y = f(m, v) - p;
        if (y < 0) { lo = m; a = y; if (side == 1) b /= 2; side = 1; } else { hi = m; b = y; if (side == 2) a /= 2; side = 2; }
        if (y == 0) return m;
    }
    return (lo + hi) / 2;
}
static double xs_gam_inv(double p, double a) { return p < 0 || p >= 1 ? XS_BAD : p > 0.5 ? xs_inverse(xs_cdf_gamma_up, &a, -(1 - p), 0, INFINITY) : xs_inverse(xs_cdf_gamma, &a, p, 0, INFINITY); }
static double xs_gam_inv_up(double q, double a) { return q <= 0 || q > 1 ? XS_BAD : q == 1 ? 0 : xs_inverse(xs_cdf_gamma_up, &a, -q, 0, INFINITY); }
static double xs_t_inv_up(double q, double df) { if (!(q > 0 && q < 1)) return XS_BAD; if (q == 0.5) return 0; return q > 0.5 ? -xs_t_inv_up(1 - q, df) : xs_inverse(xs_cdf_t_up, &df, -q, 0, INFINITY); }

enum { XS_NORM, XS_NORMI, XS_NORMS, XS_NORMSI, XS_LOGN, XS_LOGNI, XS_EXPO, XS_WEIB, XS_GAMD, XS_GAMI, XS_GAMMA, XS_GAMLN, XS_BETD, XS_BETI, XS_CHI, XS_CHIR, XS_CHII, XS_CHIIR, XS_F, XS_FR, XS_FI, XS_FIR, XS_T, XS_TR, XS_T2, XS_TI, XS_TI2,
    XS_BIN, XS_BINR, XS_BINI, XS_NEG, XS_HYP, XS_POI, XS_CONF, XS_CONFT, XS_FISH, XS_FISHI, XS_GAUSS, XS_PHI, XS_STAND, XS_PERM, XS_PERMA, XS_COMB, XS_COMBA, XS_FACT2, XS_ERF, XS_ERFC, XS_BJ, XS_BY, XS_BI, XS_BK, XS_DELTA, XS_STEP, XS_MULTI, XS_SERIES,
    XS_ISPMT, XS_PDUR, XS_CUMI, XS_CUMP, XS_DB, XS_VDB, XS_DDE, XS_DFR, XS_FACT };
static double xs_vdb(double cost, double salvage, double life, double period, double f) { const double r = f >= life ? 1 : f / life, was = r == 1 ? period == 1 ? cost : 0 : cost * pow(1 - r, period - 1), now = cost * pow(1 - r, period), d = now < salvage ? was - salvage : was - now; return d < 0 ? 0 : d; }
static double xs_vdb_to(double cost, double salvage, double life, double life1, double to, double f) {      /* what is written off until `to`, with a change to equal parts where that is more */
    double sum = 0, left = cost - salvage, equal = 0; int now = 0; const double end = ceil(to);
    for (double k = 1; k <= end; k++) {
        double t;
        if (!now) { const double d = xs_vdb(cost, salvage, life, k, f); equal = left / (life1 - (k - 1)); if (equal > d) { t = equal; now = 1; } else { t = d; left -= d; } } else t = equal;
        if (k == end) t *= to + 1 - end;
        sum += t;
    }
    return sum;
}
static double xs_bessel_ik(double n, double x, int k2) {              /* the integral of cosh; even smooth functions need few steps */
    if (k2) { double s = 0; const double h = 1.0 / 128; for (int k = 0; k < 4000; k++) { const double t = k * h, y = exp(-x * cosh(t)) * cosh(n * t); s += k ? y : y / 2; if (k > 8 && y < s * 1e-18) break; } return s * h; }
    double t = exp(n * log(fabs(x) / 2) - xs_lgamma(n + 1)), s = 0; if (x == 0) return n == 0;
    for (double k = 1; k < 10000; k++) { s += t; t *= x * x / 4 / (k * (n + k)); if (t < s * 1e-18) break; }
    return x < 0 && fmod(n, 2) != 0 ? -s : s;
}
static double xs_bessel_j(double n, double x) {                       /* Bessel's integral over a whole period: the sum over equal steps is exact to the last digits */
    const int m = 64 + 2 * (int)(fabs(x) + n); double s = 0;
    for (int k = 0; k < m; k++) { const double t = 6.28318530717958647693 * k / m; s += cos(n * t - x * sin(t)); }
    return s / m;
}
static double xs_bessel_y(int n, double x) {
#if defined(_WIN32)
    return _yn(n, x);
#else
    return yn(n, x);
#endif
}
static int xs_dist(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    double v[8] = {0}, z;
    for (uint32_t k = 0; k < n && k < 8; k++) if (xl_float(c, &a[k], &v[k])) return -1;
#define XS_NEED(ok, why) do { if (!(ok)) return x_no(c, VU_E_DATA, "%s", why); } while (0)
#define XS_P(p) XS_NEED((p) >= 0 && (p) <= 1, "a probability is from 0 to 1")
    switch (how) {
    case XS_NORM: XS_NEED(v[2] > 0, "the standard deviation must be above 0"); z = (v[0] - v[1]) / v[2]; z = v[3] ? xs_norm(z) : xs_phi(z) / v[2]; break;
    case XS_NORMI: XS_P(v[0]); XS_NEED(v[2] > 0, "the standard deviation must be above 0"); z = v[1] + v[2] * xs_norm_inv(v[0]); break;
    case XS_NORMS: z = n < 2 || v[1] ? xs_norm(v[0]) : xs_phi(v[0]); break;
    case XS_NORMSI: XS_P(v[0]); z = xs_norm_inv(v[0]); break;
    case XS_LOGN: XS_NEED(v[0] > 0 && v[2] > 0, "x and the standard deviation must be above 0"); z = (log(v[0]) - v[1]) / v[2]; z = n < 4 || v[3] ? xs_norm(z) : xs_phi(z) / (v[2] * v[0]); break;
    case XS_LOGNI: XS_P(v[0]); XS_NEED(v[2] > 0, "the standard deviation must be above 0"); z = exp(v[1] + v[2] * xs_norm_inv(v[0])); break;
    case XS_EXPO: XS_NEED(v[0] >= 0 && v[1] > 0, "x must be 0 or more and lambda above 0"); z = v[2] ? -expm1(-v[1] * v[0]) : v[1] * exp(-v[1] * v[0]); break;
    case XS_WEIB: XS_NEED(v[0] >= 0 && v[1] > 0 && v[2] > 0, "x must be 0 or more, alpha and beta above 0"); z = pow(v[0] / v[2], v[1]); z = v[3] ? -expm1(-z) : v[1] / pow(v[2], v[1]) * pow(v[0], v[1] - 1) * exp(-z); break;
    case XS_GAMD: XS_NEED(v[0] >= 0 && v[1] > 0 && v[2] > 0, "x must be 0 or more, alpha and beta above 0"); z = v[3] ? xs_gam(v[1], v[0] / v[2], 0) : v[0] == 0 ? (v[1] == 1 ? 1 / v[2] : v[1] > 1 ? 0 : XS_BAD) : exp((v[1] - 1) * log(v[0]) - v[0] / v[2] - v[1] * log(v[2]) - xs_lgamma(v[1])); break;
    case XS_GAMI: XS_P(v[0]); XS_NEED(v[1] > 0 && v[2] > 0, "alpha and beta must be above 0"); z = v[2] * xs_gam_inv(v[0], v[1]); break;
    case XS_GAMMA: z = xs_gammafn(v[0]); break;
    case XS_GAMLN: XS_NEED(v[0] > 0, "x must be above 0"); z = xs_lgamma(v[0]); break;
    case XS_BETD: {                                                   /* x, alpha, beta, cumulative, from, to */
        const double lo = n > 4 ? v[4] : 0, hi = n > 5 ? v[5] : 1;
        XS_NEED(v[1] > 0 && v[2] > 0 && lo < hi && v[0] >= lo && v[0] <= hi, "alpha and beta must be above 0, and x between the two ends");
        z = (v[0] - lo) / (hi - lo); z = v[3] ? xs_beta(z, v[1], v[2]) : exp((v[1] - 1) * log(z) + (v[2] - 1) * log1p(-z) - xs_lbeta(v[1], v[2])) / (hi - lo); break;
    }
    case XS_BETI: { const double lo = n > 3 ? v[3] : 0, hi = n > 4 ? v[4] : 1; XS_P(v[0]); XS_NEED(v[1] > 0 && v[2] > 0 && lo < hi, "alpha and beta must be above 0"); z = lo + (hi - lo) * xs_inverse(xs_cdf_beta, &v[1], v[0], 0, 1); break; }
    case XS_CHI: v[1] = trunc(v[1]); XS_NEED(v[0] >= 0 && v[1] >= 1, "x must be 0 or more, with at least 1 degree of freedom"); z = v[2] ? xs_gam(v[1] / 2, v[0] / 2, 0) : v[0] == 0 ? (v[1] == 2 ? 0.5 : v[1] > 2 ? 0 : XS_BAD) : exp((v[1] / 2 - 1) * log(v[0]) - v[0] / 2 - v[1] / 2 * 0.69314718055994530942 - xs_lgamma(v[1] / 2)); break;
    case XS_CHIR: v[1] = trunc(v[1]); XS_NEED(v[0] >= 0 && v[1] >= 1, "x must be 0 or more, with at least 1 degree of freedom"); z = xs_gam(v[1] / 2, v[0] / 2, 1); break;
    case XS_CHII: case XS_CHIIR: v[1] = trunc(v[1]); XS_P(v[0]); XS_NEED(v[1] >= 1, "there must be at least 1 degree of freedom"); z = 2 * (how == XS_CHII ? xs_gam_inv(v[0], v[1] / 2) : xs_gam_inv_up(v[0], v[1] / 2)); break;
    case XS_F: v[1] = trunc(v[1]); v[2] = trunc(v[2]); XS_NEED(v[0] >= 0 && v[1] >= 1 && v[2] >= 1, "x must be 0 or more, with at least 1 degree of freedom");
        z = v[3] ? xs_f(v[0], v[1], v[2], 0) : v[0] == 0 ? (v[1] == 2 ? 1 : v[1] > 2 ? 0 : XS_BAD) : exp(v[1] / 2 * log(v[1] / v[2]) + (v[1] / 2 - 1) * log(v[0]) - (v[1] + v[2]) / 2 * log1p(v[1] * v[0] / v[2]) - xs_lbeta(v[1] / 2, v[2] / 2)); break;
    case XS_FR: v[1] = trunc(v[1]); v[2] = trunc(v[2]); XS_NEED(v[0] >= 0 && v[1] >= 1 && v[2] >= 1, "x must be 0 or more, with at least 1 degree of freedom"); z = xs_f(v[0], v[1], v[2], 1); break;
    case XS_FI: case XS_FIR: v[1] = trunc(v[1]); v[2] = trunc(v[2]); XS_P(v[0]); XS_NEED(v[1] >= 1 && v[2] >= 1, "there must be at least 1 degree of freedom");
        z = how == XS_FI && v[0] < 0.5 ? xs_inverse(xs_cdf_f, &v[1], v[0], 0, INFINITY) : xs_inverse(xs_cdf_f_up, &v[1], -(how == XS_FI ? 1 - v[0] : v[0]), 0, INFINITY); break;
    case XS_T: v[1] = trunc(v[1]); XS_NEED(v[1] >= 1, "there must be at least 1 degree of freedom"); z = v[2] ? xs_t(v[0], v[1], 0) : exp(xs_lgamma((v[1] + 1) / 2) - xs_lgamma(v[1] / 2) - (v[1] + 1) / 2 * log1p(v[0] * v[0] / v[1])) / sqrt(v[1] * 3.14159265358979323846); break;
    case XS_TR: v[1] = trunc(v[1]); XS_NEED(v[1] >= 1, "there must be at least 1 degree of freedom"); z = xs_t(v[0], v[1], 1); break;
    case XS_T2: v[1] = trunc(v[1]); XS_NEED(v[0] >= 0 && v[1] >= 1, "x must be 0 or more, with at least 1 degree of freedom"); z = v[0] == 0 ? 1 : 2 * xs_t(v[0], v[1], 1); break;
    case XS_TI: v[1] = trunc(v[1]); XS_P(v[0]); XS_NEED(v[1] >= 1, "there must be at least 1 degree of freedom"); z = -xs_t_inv_up(v[0], v[1]); break;
    case XS_TI2: v[1] = trunc(v[1]); XS_P(v[0]); XS_NEED(v[1] >= 1, "there must be at least 1 degree of freedom"); z = v[0] == 1 ? 0 : xs_t_inv_up(v[0] / 2, v[1]); break;
    case XS_BIN: v[0] = trunc(v[0]); v[1] = trunc(v[1]); XS_P(v[2]); XS_NEED(v[0] >= 0 && v[0] <= v[1], "there cannot be more successes than trials"); z = v[3] ? xs_binom_to(v[0], v[1], v[2]) : xs_binom(v[0], v[1], v[2]); break;
    case XS_BINR: { const double lo = trunc(v[2]), hi = n > 3 ? trunc(v[3]) : lo; v[0] = trunc(v[0]); XS_P(v[1]); XS_NEED(lo >= 0 && hi >= lo && hi <= v[0], "there cannot be more successes than trials"); z = lo == hi ? xs_binom(lo, v[0], v[1]) : xs_binom_to(hi, v[0], v[1]) - xs_binom_to(lo - 1, v[0], v[1]); break; }
    case XS_BINI: { double lo = -1, hi = v[0] = trunc(v[0]); XS_P(v[1]); XS_P(v[2]); XS_NEED(hi >= 0, "there cannot be fewer than 0 trials"); while (hi - lo > 1) { const double m = floor((lo + hi) / 2); if (xs_binom_to(m, v[0], v[1]) >= v[2]) hi = m; else lo = m; } z = hi; break; }
    case XS_NEG: v[0] = trunc(v[0]); v[1] = trunc(v[1]); XS_P(v[2]); XS_NEED(v[0] >= 0 && v[1] >= 1, "there must be at least 1 success"); z = n > 3 && v[3] ? xs_beta(v[2], v[1], v[0] + 1) : exp(xs_logchoose(v[0] + v[1] - 1, v[1] - 1) + v[1] * log(v[2]) + v[0] * log1p(-v[2])); break;
    case XS_HYP: for (int k = 0; k < 4; k++) v[k] = trunc(v[k]); XS_NEED(v[0] >= 0 && v[1] >= 0 && v[2] >= 0 && v[1] <= v[3] && v[2] <= v[3] && v[0] <= v[1] && v[0] <= v[2], "the sample does not fit the population");
        if (n > 4 && v[4]) { XS_NEED(v[0] < 1e7, "too many steps"); z = 0; for (double k = fmax(0, v[1] - (v[3] - v[2])); k <= v[0]; k++) z += xs_hyper(k, v[1], v[2], v[3]); } else z = xs_hyper(v[0], v[1], v[2], v[3]); break;
    case XS_POI: v[0] = trunc(v[0]); XS_NEED(v[0] >= 0 && v[1] >= 0, "x and the mean must be 0 or more"); z = v[2] ? xs_gam(v[0] + 1, v[1], 1) : v[1] == 0 ? v[0] == 0 : exp(v[0] * log(v[1]) - v[1] - xs_lgamma(v[0] + 1)); break;
    case XS_CONF: case XS_CONFT: XS_NEED(v[0] > 0 && v[0] < 1 && v[1] > 0 && trunc(v[2]) >= (how == XS_CONF ? 1 : 2), "alpha is between 0 and 1, the standard deviation above 0"); z = (how == XS_CONF ? -xs_norm_inv(v[0] / 2) : xs_t_inv_up(v[0] / 2, trunc(v[2]) - 1)) * v[1] / sqrt(trunc(v[2])); break;
    case XS_FISH: XS_NEED(fabs(v[0]) < 1, "x must be between -1 and 1"); z = atanh(v[0]); break;
    case XS_FISHI: z = tanh(v[0]); break;
    case XS_GAUSS: z = erf(v[0] / 1.41421356237309504880) / 2; break;
    case XS_PHI: z = xs_phi(v[0]); break;
    case XS_STAND: XS_NEED(v[2] > 0, "the standard deviation must be above 0"); z = (v[0] - v[1]) / v[2]; break;
    case XS_PERM: v[0] = trunc(v[0]); v[1] = trunc(v[1]); XS_NEED(v[0] > 0 && v[1] >= 0 && v[1] <= v[0], "more cannot be chosen than there are"); z = 1; for (double k = 0; k < v[1] && isfinite(z); k++) z *= v[0] - k; break;
    case XS_PERMA: XS_NEED(v[0] >= 0 && v[1] >= 0, "the numbers must be 0 or more"); z = pow(trunc(v[0]), trunc(v[1])); break;
    case XS_COMB: z = xs_choose(trunc(v[0]), trunc(v[1])); break;
    case XS_COMBA: v[0] = trunc(v[0]); v[1] = trunc(v[1]); XS_NEED(v[0] >= 0 && v[1] >= 0 && (v[0] > 0 || v[1] == 0), "the numbers must be 0 or more"); z = v[1] == 0 ? 1 : xs_choose(v[0] + v[1] - 1, v[1]); break;
    case XS_FACT2: v[0] = trunc(v[0]); XS_NEED(v[0] >= -1, "the number must be 0 or more"); z = 1; for (double k = v[0]; k > 1 && isfinite(z); k -= 2) z *= k; break;
    case XS_FACT: v[0] = trunc(v[0]); XS_NEED(v[0] >= 0, "the number must be 0 or more"); z = xs_gammafn(v[0] + 1); break;
    case XS_ERF: z = n > 1 ? erf(v[1]) - erf(v[0]) : erf(v[0]); break;
    case XS_ERFC: z = erfc(v[0]); break;
    case XS_BJ: case XS_BY: case XS_BI: case XS_BK: v[1] = trunc(v[1]); XS_NEED(v[1] >= 0 && v[1] < 1000 && fabs(v[0]) < 1e5 && (v[0] > 0 || how == XS_BJ || how == XS_BI), "x must be above 0 and the order 0 or more"); z = how == XS_BJ ? xs_bessel_j(v[1], v[0]) : how == XS_BY ? xs_bessel_y((int)v[1], v[0]) : xs_bessel_ik(v[1], v[0], how == XS_BK); break;
    case XS_DELTA: z = v[0] == v[1]; break;
    case XS_STEP: z = v[0] >= v[1]; break;
    case XS_ISPMT: z = -v[3] * v[0] * (1 - v[1] / v[2]); break;       /* rate, which, nper, pv */
    case XS_PDUR: XS_NEED(v[0] > 0 && v[1] > 0 && v[2] > 0, "the numbers must be above 0"); z = log(v[2] / v[1]) / log1p(v[0]); break;
    case XS_CUMI: case XS_CUMP: {                                     /* rate, nper, pv, first, last, due */
        const double from = ceil(v[3]), to = floor(v[4]); double sum = 0;
        XS_NEED(v[0] > 0 && v[1] > 0 && v[2] > 0 && from >= 1 && to >= from && to <= v[1] && to < 1e6, "the first and the last payment must be payments of this loan");
        const double p = xl_pmt_of(v[0], v[1], v[2], 0, v[5]);
        for (double k = from; k <= to; k++) { double i = v[5] != 0 && k == 1 ? 0 : xl_fv_of(v[0], k - 1, p, v[2], v[5]) * v[0]; if (v[5] != 0 && k != 1) i /= 1 + v[0]; sum += how == XS_CUMI ? i : p - i; }
        z = sum; break;
    }
    case XS_DB: {                                                     /* cost, salvage, life, period, months of the first year */
        const double m = n > 4 ? trunc(v[4]) : 12, r = v[0] > 0 ? floor((1 - pow(v[1] / v[0], 1 / v[2])) * 1000 + 0.5) / 1000 : 0; double w = v[0] * r * m / 12, sum = w;
        v[3] = trunc(v[3]); XS_NEED(v[0] >= 0 && v[1] >= 0 && v[2] > 0 && v[3] >= 1 && v[3] <= v[2] + (m < 12) && m >= 1 && m <= 12 && v[3] < 1e6, "there is no such year");
        for (double k = 2; k <= v[3]; k++) { w = (v[0] - sum) * r; if (k > v[2]) w = w * (12 - m) / 12; sum += w; }
        z = w; break;
    }
    case XS_VDB: {                                                    /* cost, salvage, life, from, to, factor, never change to equal parts */
        const double f = n > 5 && a[5].t != XV_NULL ? v[5] : 2, from = v[3], to = v[4];
        XS_NEED(v[0] >= 0 && v[1] >= 0 && v[2] > 0 && from >= 0 && to >= from && to <= v[2] && f > 0 && to < 1e6, "there are no such years");
        if (n > 6 && v[6]) { z = 0; for (double k = floor(from) + 1; k <= ceil(to); k++) { double t = xs_vdb(v[0], v[1], v[2], k, f); if (k == floor(from) + 1) t *= fmin(to, k) - from; else if (k == ceil(to)) t *= to + 1 - ceil(to); z += t; } break; }
        const double a0 = floor(from), b0 = ceil(to), part0 = from - a0, part1 = b0 - to; double part = 0;      /* whole years, less what of the first and the last one does not count */
        const double rest = v[0] - xs_vdb_to(v[0], v[1], v[2], v[2], a0, f);
        if (part0 > 0) part += part0 * xs_vdb_to(rest, v[1], v[2], v[2] - a0, 1, f);
        if (part1 > 0) { const double c1 = b0 - 1; part += part1 * xs_vdb_to(v[0] - xs_vdb_to(v[0], v[1], v[2], v[2], c1, f), v[1], v[2], v[2] - c1, 1, f); }
        z = xs_vdb_to(rest, v[1], v[2], v[2] - a0, b0 - a0, f) - part; break;
    }
    case XS_DDE: case XS_DFR: { const double g = trunc(v[1]), w = trunc(v[0]); XS_NEED(g >= 1, "the fraction must be 1 or more"); const double p = pow(10, ceil(log10(g))); z = how == XS_DDE ? w + (v[0] - w) * p / g : w + (v[0] - w) * g / p; break; }
    default: z = XS_BAD;
    }
#undef XS_P
    return xl_give(c, z, o);
}
/* MULTINOMIAL(a, b, ..), SERIESSUM(x, first power, step, a, b, ..), GCD and LCM of many */
static int xs_many(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    double s = 0, z = 0, f[3] = {0}, v;
    for (uint32_t k = 0; k < n; k++) {
        if (a[k].t == XV_NULL) continue;
        if (xl_float(c, &a[k], &v)) return -1;
        if (how == XS_MULTI) { v = trunc(v); if (v < 0) return x_no(c, VU_E_DATA, "the numbers must be 0 or more"); s += v; z -= xs_lgamma(v + 1); }
        else if (k < 3) f[k] = v; else z += v * pow(f[0], f[1] + (k - 3) * f[2]);
    }
    if (how == XS_MULTI) { z = exp(z + xs_lgamma(s + 1)); if (z < 1e14) z = nearbyint(z); }
    return xl_give(c, z, o);
}

/* ---- number systems of 10 digits, where the first one tells of a number below 0 */
static int xs_radix(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* how: from * 4 + to, of 2, 8, 10, 16 */
    static const uint8_t base[4] = {2, 8, 10, 16}; const int from = base[how >> 2], to = base[how & 3]; const int64_t half = from == 2 ? 512 : from == 8 ? 1ll << 29 : 1ll << 39, tohalf = to == 2 ? 512 : to == 8 ? 1ll << 29 : 1ll << 39;
    int64_t v = 0, places = 0; XVal t;
    if (from == 10) { double f; if (xl_float(c, a, &f)) return -1; f = trunc(f); if (!(fabs(f) < 1e15)) return x_no(c, VU_E_DATA, "the number is too large"); v = (int64_t)f; }
    else {
        if (xl_plain(c, a, &t)) return -1;
        if (t.n > 10) return x_no(c, VU_E_DATA, "a number of this kind has at most 10 digits");
        for (uint64_t k = 0; k < t.n; k++) { const int ch = t.v.p[k] | 32, d = isdigit(t.v.p[k]) ? t.v.p[k] - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : 99; if (d >= from) return x_no(c, VU_E_DATA, "'%.10s' is no digit here", (char[2]){(char)t.v.p[k], 0}); v = v * from + d; }
        if (v >= half) v -= 2 * half;
    }
    if (to == 10) { *o = xv_int(v); return 0; }
    if (v < -tohalf || v >= tohalf) return x_no(c, VU_E_DATA, "the number has more than 10 digits there");
    if (n > 1 && a[1].t != XV_NULL && (xs_int(c, &a[1], &places) || places < 1 || places > 10)) return x_no(c, VU_E_DATA, "there can be 1 to 10 digits");
    const int neg = v < 0; uint64_t u = (uint64_t)(neg ? v + 2 * tohalf : v); char s[80]; int m = 80;
    do { s[--m] = "0123456789ABCDEF"[u % (uint64_t)to]; u /= (uint64_t)to; } while (u);
    if (places && !neg) { if (80 - m > places) return x_no(c, VU_E_DATA, "the number needs more digits"); while (80 - m < places) s[--m] = '0'; }
    return xv_copy(c, XV_TEXT, s + m, (uint64_t)(80 - m), o);
}

/* ---- complex numbers, "3+4i" */
typedef struct { double re, im; } XsZ;
static int xs_z(XCtx *c, const XVal *a, XsZ *z, char *unit) {
    XVal t; char s[128], *e; z->re = z->im = 0;
    if (xv_isnum(a)) { if (xv_num(c, a, &t)) return -1; z->re = xv_f(&t); return 0; }
    if (xl_plain(c, a, &t)) return -1;
    if (!t.n || t.n > 120) return x_no(c, VU_E_DATA, "this is no complex number");
    memcpy(s, t.v.p, (size_t)t.n); s[t.n] = 0;
    for (const char *p = s; *p; ) {
        if (*p == ' ') { p++; continue; }
        double f; const char *q = p; int sign = 1, digits = 0;
        if (*q == '+' || *q == '-') sign = *q++ == '-' ? -1 : 1;
        if (*q == 'i' || *q == 'j') { f = 1; e = (char *)(uintptr_t)q; } else { size_t w = 0; while (isdigit((uint8_t)q[w]) || q[w] == '.') { digits |= q[w] != '.'; w++; } if (digits && (q[w] | 32) == 'e' && (isdigit((uint8_t)q[w + 1]) || ((q[w + 1] == '-' || q[w + 1] == '+') && isdigit((uint8_t)q[w + 2])))) { w += 2; while (isdigit((uint8_t)q[w])) w++; } if (!digits || xl_read((const uint8_t *)q, w, &f)) return x_no(c, VU_E_DATA, "'%.60s' is no complex number", s); e = (char *)(uintptr_t)(q + w); }
        f *= sign;
        if (*e == 'i' || *e == 'j') { if (*unit && *unit != *e && *unit != '?') return x_no(c, VU_E_DATA, "i and j cannot be mixed"); *unit = *e; z->im += f; p = e + 1; } else { z->re += f; p = e; }
        if (*p && *p != '+' && *p != '-' && *p != ' ') return x_no(c, VU_E_DATA, "'%.60s' is no complex number", s);
    }
    return 0;
}
static int xs_z_out(XCtx *c, XsZ z, char unit, XVal *o) {
    WJBuf b = {0};
    if (!isfinite(z.re) || !isfinite(z.im)) return x_no(c, VU_E_DATA, "there is no result for these numbers");
    if (z.re != 0 || z.im == 0) xl_num(z.re, &b);
    if (z.im != 0) { if (z.re != 0 && z.im > 0) vu_s(&b, "+"); if (z.im == -1) vu_s(&b, "-"); else if (z.im != 1) xl_num(z.im, &b); wjb_put(&b, unit == 'j' ? "j" : "i", 1); }
    return xv_buf(c, XV_TEXT, &b, o);
}
static XsZ xs_zmul(XsZ a, XsZ b) { return (XsZ){a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
static XsZ xs_zdiv(XsZ a, XsZ b) { const double m = b.re * b.re + b.im * b.im; return (XsZ){(a.re * b.re + a.im * b.im) / m, (a.im * b.re - a.re * b.im) / m}; }
static XsZ xs_zpow(XsZ a, double p) { const double r = pow(hypot(a.re, a.im), p), t = atan2(a.im, a.re) * p; return (XsZ){r * cos(t), r * sin(t)}; }
enum { XZ_ABS, XZ_IM, XZ_ARG, XZ_RE, XZ_CONJ, XZ_COS, XZ_COSH, XZ_COT, XZ_CSC, XZ_CSCH, XZ_DIV, XZ_EXP, XZ_LN, XZ_LOG10, XZ_LOG2, XZ_POW, XZ_MUL, XZ_SEC, XZ_SECH, XZ_SIN, XZ_SINH, XZ_SQRT, XZ_SUB, XZ_SUM, XZ_TAN, XZ_MAKE, XZ_POLAR };
static int xs_complex(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XsZ z = {0, 0}, y = {0, 0}, r; char unit = 0; double p = 0; XVal t;
    if (how == XZ_MAKE || how == XZ_POLAR) {
        if (xl_two(c, a, 2, &z.re, &z.im, 0)) return -1;
        if (how == XZ_POLAR) z = (XsZ){z.re * cos(z.im), z.re * sin(z.im)};
        if (n > 2 && a[2].t != XV_NULL) { if (xl_plain(c, &a[2], &t)) return -1; if (t.n > 1 || (t.n && t.v.p[0] != 'i' && t.v.p[0] != 'j')) return x_no(c, VU_E_DATA, "the unit is i or j"); if (t.n) unit = (char)t.v.p[0]; }
        return xs_z_out(c, z, unit, o);
    }
    if (xs_z(c, a, &z, &unit)) return -1;
    if (how == XZ_POW) { if (xl_two(c, &a[1], 1, &p, &y.re, 0)) return -1; y.re = 0; } else if (n > 1 && xs_z(c, &a[1], &y, &unit)) return -1;
    const double co = cos(z.re), si = sin(z.re), ch = cosh(z.im), sh = sinh(z.im); const XsZ one = {1, 0}, zs = {si * ch, co * sh}, zc = {co * ch, -si * sh}, zsh = {sinh(z.re) * cos(z.im), cosh(z.re) * sin(z.im)}, zch = {cosh(z.re) * cos(z.im), sinh(z.re) * sin(z.im)};
    const double m = hypot(z.re, z.im);
    switch (how) {
    case XZ_ABS: return xl_give(c, m, o);
    case XZ_IM: return xl_give(c, z.im, o);
    case XZ_RE: return xl_give(c, z.re, o);
    case XZ_ARG: return xl_give(c, m == 0 ? XS_BAD : atan2(z.im, z.re), o);
    case XZ_CONJ: r = (XsZ){z.re, -z.im}; break;
    case XZ_SIN: r = zs; break; case XZ_COS: r = zc; break; case XZ_TAN: r = xs_zdiv(zs, zc); break; case XZ_COT: r = xs_zdiv(zc, zs); break;
    case XZ_CSC: r = xs_zdiv(one, zs); break; case XZ_SEC: r = xs_zdiv(one, zc); break; case XZ_SINH: r = zsh; break; case XZ_COSH: r = zch; break; case XZ_CSCH: r = xs_zdiv(one, zsh); break; case XZ_SECH: r = xs_zdiv(one, zch); break;
    case XZ_EXP: r = (XsZ){exp(z.re) * cos(z.im), exp(z.re) * sin(z.im)}; break;
    case XZ_LN: r = (XsZ){log(m), atan2(z.im, z.re)}; break;
    case XZ_LOG10: r = (XsZ){log10(m), atan2(z.im, z.re) / 2.30258509299404568402}; break;
    case XZ_LOG2: r = (XsZ){log2(m), atan2(z.im, z.re) / 0.69314718055994530942}; break;
    case XZ_POW: if (m == 0) { r = (XsZ){p > 0 ? 0 : XS_BAD, 0}; } else r = xs_zpow(z, p); break;
    case XZ_SQRT: r = m == 0 ? z : xs_zpow(z, 0.5); break;
    case XZ_DIV: r = xs_zdiv(z, y); break;
    case XZ_SUB: r = (XsZ){z.re - y.re, z.im - y.im}; break;
    default: r = z; for (uint32_t k = 1; k < n; k++) { if (a[k].t == XV_NULL) continue; if (xs_z(c, &a[k], &y, &unit)) return -1; r = how == XZ_MUL ? xs_zmul(r, y) : (XsZ){r.re + y.re, r.im + y.im}; }
    }
    if (fabs(r.re) < 1e-15 * fabs(r.im)) r.re = 0;                    /* what is left of a rounding */
    if (fabs(r.im) < 1e-15 * fabs(r.re)) r.im = 0;
    return xs_z_out(c, r, unit, o);
}

/* ---- CONVERT(number, from, to). kind, name, how many of the first unit of its kind, prefixes: 1 decimal, 2 also those of 1024 */
static const struct { char kind; const char *name; double f; int pre; } xs_units[] = {
    {'m', "g", 1, 1}, {'m', "sg", 14593.9029372064, 0}, {'m', "lbm", 453.59237, 0}, {'m', "u", 1.66053100460465e-24, 1}, {'m', "ozm", 28.349523125, 0}, {'m', "grain", 0.06479891, 0}, {'m', "cwt", 45359.237, 0}, {'m', "shweight", 45359.237, 0}, {'m', "uk_cwt", 50802.34544, 0}, {'m', "lcwt", 50802.34544, 0}, {'m', "hweight", 50802.34544, 0}, {'m', "stone", 6350.29318, 0}, {'m', "ton", 907184.74, 0}, {'m', "uk_ton", 1016046.9088, 0}, {'m', "LTON", 1016046.9088, 0}, {'m', "brton", 1016046.9088, 0},
    {'d', "m", 1, 1}, {'d', "mi", 1609.344, 0}, {'d', "Nmi", 1852, 0}, {'d', "in", 0.0254, 0}, {'d', "ft", 0.3048, 0}, {'d', "yd", 0.9144, 0}, {'d', "ang", 1e-10, 1}, {'d', "ell", 1.143, 0}, {'d', "ly", 9.46073047258080e15, 1}, {'d', "parsec", 3.08567758128155e16, 1}, {'d', "pc", 3.08567758128155e16, 1}, {'d', "Picapt", 0.0254 / 72, 0}, {'d', "Pica", 0.0254 / 72, 0}, {'d', "pica", 0.0254 / 6, 0}, {'d', "survey_mi", 1609.34721869444, 0},
    {'t', "sec", 1, 1}, {'t', "s", 1, 1}, {'t', "mn", 60, 0}, {'t', "min", 60, 0}, {'t', "hr", 3600, 0}, {'t', "day", 86400, 0}, {'t', "d", 86400, 0}, {'t', "yr", 31557600, 0},
    {'p', "Pa", 1, 1}, {'p', "p", 1, 1}, {'p', "atm", 101325, 1}, {'p', "at", 101325, 1}, {'p', "mmHg", 133.322, 1}, {'p', "psi", 6894.75729316836, 0}, {'p', "Torr", 133.322368421053, 0},
    {'f', "N", 1, 1}, {'f', "dyn", 1e-5, 1}, {'f', "dy", 1e-5, 1}, {'f', "lbf", 4.4482216152605, 0}, {'f', "pond", 9.80665e-3, 1},
    {'e', "J", 1, 1}, {'e', "e", 1e-7, 1}, {'e', "c", 4.184, 1}, {'e', "cal", 4.1868, 1}, {'e', "eV", 1.602176487e-19, 1}, {'e', "ev", 1.602176487e-19, 1}, {'e', "HPh", 2684519.53769617, 0}, {'e', "hh", 2684519.53769617, 0}, {'e', "Wh", 3600, 1}, {'e', "wh", 3600, 1}, {'e', "flb", 1.3558179483314, 0}, {'e', "BTU", 1055.05585262, 0}, {'e', "btu", 1055.05585262, 0},
    {'w', "W", 1, 1}, {'w', "w", 1, 1}, {'w', "HP", 745.69987158227, 0}, {'w', "h", 745.69987158227, 0}, {'w', "PS", 735.49875, 0}, {'g', "T", 1, 1}, {'g', "ga", 1e-4, 1},
    {'v', "l", 1, 1}, {'v', "L", 1, 1}, {'v', "lt", 1, 1}, {'v', "tsp", 0.00492892159375, 0}, {'v', "tspm", 0.005, 0}, {'v', "tbs", 0.01478676478125, 0}, {'v', "oz", 0.0295735295625, 0}, {'v', "cup", 0.2365882365, 0}, {'v', "pt", 0.473176473, 0}, {'v', "us_pt", 0.473176473, 0}, {'v', "uk_pt", 0.56826125, 0}, {'v', "qt", 0.946352946, 0}, {'v', "uk_qt", 1.1365225, 0}, {'v', "gal", 3.785411784, 0}, {'v', "uk_gal", 4.54609, 0}, {'v', "barrel", 158.987294928, 0}, {'v', "bushel", 35.23907016688, 0},
    {'v', "m3", 1000, 1}, {'v', "m^3", 1000, 1}, {'v', "in3", 0.016387064, 0}, {'v', "in^3", 0.016387064, 0}, {'v', "ft3", 28.316846592, 0}, {'v', "ft^3", 28.316846592, 0}, {'v', "yd3", 764.554857984, 0}, {'v', "yd^3", 764.554857984, 0}, {'v', "mi3", 4168181825440.58, 0}, {'v', "mi^3", 4168181825440.58, 0}, {'v', "GRT", 2831.6846592, 0}, {'v', "regton", 2831.6846592, 0}, {'v', "MTON", 1132.67386368, 0},
    {'a', "m2", 1, 1}, {'a', "m^2", 1, 1}, {'a', "ha", 10000, 0}, {'a', "ar", 100, 1}, {'a', "in2", 6.4516e-4, 0}, {'a', "in^2", 6.4516e-4, 0}, {'a', "ft2", 0.09290304, 0}, {'a', "ft^2", 0.09290304, 0}, {'a', "yd2", 0.83612736, 0}, {'a', "yd^2", 0.83612736, 0}, {'a', "mi2", 2589988.110336, 0}, {'a', "mi^2", 2589988.110336, 0}, {'a', "uk_acre", 4046.8564224, 0}, {'a', "us_acre", 4046.87260987425, 0}, {'a', "Morgen", 2500, 0}, {'a', "ang2", 1e-10 * 1e-10, 0}, {'a', "ang^2", 1e-10 * 1e-10, 0}, {'a', "ly2", 9.46073047258080e15 * 9.46073047258080e15, 0}, {'a', "ly^2", 9.46073047258080e15 * 9.46073047258080e15, 0}, {'a', "Nmi2", 1852.0 * 1852.0, 0}, {'a', "Nmi^2", 1852.0 * 1852.0, 0}, {'a', "Picapt2", (0.0254 / 72) * (0.0254 / 72), 0}, {'a', "Picapt^2", (0.0254 / 72) * (0.0254 / 72), 0}, {'a', "Pica2", (0.0254 / 72) * (0.0254 / 72), 0}, {'a', "Pica^2", (0.0254 / 72) * (0.0254 / 72), 0},
    {'v', "ang3", 1000 * 1e-10 * 1e-10 * 1e-10, 0}, {'v', "ang^3", 1000 * 1e-10 * 1e-10 * 1e-10, 0}, {'v', "ly3", 1000 * 9.46073047258080e15 * 9.46073047258080e15 * 9.46073047258080e15, 0}, {'v', "ly^3", 1000 * 9.46073047258080e15 * 9.46073047258080e15 * 9.46073047258080e15, 0}, {'v', "Nmi3", 1000 * 1852.0 * 1852.0 * 1852.0, 0}, {'v', "Nmi^3", 1000 * 1852.0 * 1852.0 * 1852.0, 0}, {'v', "Picapt3", 1000 * (0.0254 / 72) * (0.0254 / 72) * (0.0254 / 72), 0}, {'v', "Picapt^3", 1000 * (0.0254 / 72) * (0.0254 / 72) * (0.0254 / 72), 0}, {'v', "Pica3", 1000 * (0.0254 / 72) * (0.0254 / 72) * (0.0254 / 72), 0}, {'v', "Pica^3", 1000 * (0.0254 / 72) * (0.0254 / 72) * (0.0254 / 72), 0},
    {'i', "bit", 1, 2}, {'i', "byte", 8, 2}, {'s', "m/s", 1, 1}, {'s', "m/sec", 1, 1}, {'s', "m/h", 1 / 3600.0, 1}, {'s', "m/hr", 1 / 3600.0, 1}, {'s', "mph", 0.44704, 0}, {'s', "kn", 1852 / 3600.0, 0}, {'s', "admkn", 0.514773333333333, 0}
};
static int xs_unit(const char *s, double *f, char *kind) {
    static const struct { const char *p; double f; } pre[] = {{"Yi", 1208925819614629174706176.0}, {"Zi", 1180591620717411303424.0}, {"Ei", 1152921504606846976.0}, {"Pi", 1125899906842624.0}, {"Ti", 1099511627776.0}, {"Gi", 1073741824.0}, {"Mi", 1048576}, {"ki", 1024}, {"da", 10},
        {"Y", 1e24}, {"Z", 1e21}, {"E", 1e18}, {"P", 1e15}, {"T", 1e12}, {"G", 1e9}, {"M", 1e6}, {"k", 1e3}, {"h", 1e2}, {"e", 10}, {"d", 0.1}, {"c", 0.01}, {"m", 1e-3}, {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}, {"a", 1e-18}, {"z", 1e-21}, {"y", 1e-24}};
    const int nu = (int)(sizeof xs_units / sizeof *xs_units);
    for (int k = 0; k < nu; k++) if (!strcmp(xs_units[k].name, s)) { *f = xs_units[k].f; *kind = xs_units[k].kind; return 0; }
    for (size_t q = 0; q < sizeof pre / sizeof *pre; q++) {
        const size_t w = strlen(pre[q].p); if (strncmp(s, pre[q].p, w)) continue;
        for (int k = 0; k < nu; k++) if (xs_units[k].pre && (q > 7 || xs_units[k].pre == 2) && !strcmp(xs_units[k].name, s + w)) {
            const char *u = xs_units[k].name; const size_t l = strlen(u); const int power = l > 1 && u[0] == 'm' && (u[l - 1] == '2' || u[l - 1] == '3') ? u[l - 1] - '0' : 1;      /* km2 is (km)2 */
            *f = xs_units[k].f * pow(pre[q].f, power); *kind = xs_units[k].kind; return 0;
        }
    }
    return -1;
}
static int xs_convert(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XVal x, t; char u[2][32]; double v, f[2]; char k[2]; (void)n; (void)how;
    if (xv_num(c, a, &x)) return -1;
    v = xv_f(&x);
    for (int q = 0; q < 2; q++) { if (xl_plain(c, &a[q + 1], &t)) return -1; if (!t.n || t.n > 31) return x_no(c, VU_E_DATA, "this unit is not known"); memcpy(u[q], t.v.p, (size_t)t.n); u[q][t.n] = 0; }
    double deg[2][2]; int heat = 0;                                   /* kelvin = v * [0] + [1] */
    for (int q = 0; q < 2; q++) {
        static const struct { const char *s; double m, b; } h[] = {{"C", 1, 273.15}, {"cel", 1, 273.15}, {"F", 5 / 9.0, 459.67 * 5 / 9}, {"fah", 5 / 9.0, 459.67 * 5 / 9}, {"K", 1, 0}, {"kel", 1, 0}, {"Rank", 5 / 9.0, 0}, {"Reau", 1.25, 273.15}};
        for (int z = 0; z < 8; z++) if (!strcmp(h[z].s, u[q])) { deg[q][0] = h[z].m; deg[q][1] = h[z].b; heat |= 1 << q; }
    }
    if (heat == 3) return xl_give(c, xl_cut(((v * deg[0][0] + deg[0][1]) - deg[1][1]) / deg[1][0] * 1e9) / 1e9, o);
    for (int q = 0; q < 2; q++) if (heat >> q & 1 || xs_unit(u[q], &f[q], &k[q])) return x_no(c, VU_E_DATA, "'%.30s' is not a unit that goes with this one", u[q]);
    if (k[0] != k[1]) return x_no(c, VU_E_DATA, "'%.30s' and '%.30s' do not measure the same", u[0], u[1]);
    return xl_give(c, v * f[0] / f[1], o);
}

/* ---- functions of whole columns, which come as the arrays of json_agg. What is no number counts as missing; of two arrays the pairs count that have both */
typedef struct { double *v; uint64_t n; } XsList;
static int xs_list(XCtx *c, const XVal *a, XsList *l) {               /* NaN: missing */
    XVal t; uint64_t cap = 1; l->v = NULL; l->n = 0;
    if (a->t == XV_NULL) return 0;
    if (x_text(c, a, &t)) return -1;
    const uint8_t *p = t.v.p, *e = p + t.n;
    while (p < e && *p <= ' ') p++;
    if (p >= e || *p != '[') return x_no(c, VU_E_DATA, "a list is needed here: json_agg(column)");
    for (const uint8_t *q = p; q < e; q++) cap += *q == ',';
    if (!(l->v = (double *)xm_get(c->mem, cap * 8))) return x_big(c);
    for (p++; p < e;) {
        while (p < e && (*p <= ' ' || *p == ',')) p++;
        if (p >= e || *p == ']') break;
        const uint8_t *q = p; double f = NAN;
        if (*p == '"') {
            for (q++; q < e && *q != '"'; q++) if (*q == '\\') q++;
            XVal s = xv_null(); int64_t day; s.t = XV_TEXT; s.v.p = p + 1; s.n = (uint64_t)(q - p - 1);
            if (s.n >= 8 && isdigit(p[1]) && memchr(s.v.p, '-', (size_t)s.n)) { if (xl_day_of(c, &s, &day)) { if (!xl_fails(c)) return -1; } else f = (double)(day + 25569); }
            q++;
        } else if (*p == '[' || *p == '{') return x_no(c, VU_E_DATA, "a list of numbers is needed here");
        else { while (q < e && *q != ',' && *q != ']') q++; if (isdigit(*p) || *p == '-') { if (xl_read(p, (uint64_t)(q - p), &f)) f = NAN; } }
        if (l->n < cap) l->v[l->n++] = f;
        p = q;
    }
    return 0;
}
static int xs_up(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void xs_pack(XsList *l) { uint64_t m = 0; for (uint64_t k = 0; k < l->n; k++) if (!isnan(l->v[k])) l->v[m++] = l->v[k]; l->n = m; }
static int xs_pairs(XCtx *c, XsList *a, XsList *b) { if (a->n != b->n) return x_no(c, VU_E_DATA, "the two lists must have the same length"); uint64_t m = 0; for (uint64_t k = 0; k < a->n; k++) if (!isnan(a->v[k]) && !isnan(b->v[k])) { a->v[m] = a->v[k]; b->v[m++] = b->v[k]; } a->n = b->n = m; return 0; }
static double xs_mean(const XsList *l) { double s = 0; for (uint64_t k = 0; k < l->n; k++) s += l->v[k]; return s / (double)l->n; }
static double xs_power(const XsList *l, double m, int p) { double s = 0; for (uint64_t k = 0; k < l->n; k++) { const double d = l->v[k] - m; s += p == 2 ? d * d : p == 3 ? d * d * d : d * d * d * d; } return s; }
static double xs_spot(const XsList *l, double pos) { const double k = floor(pos); return k + 1 >= (double)l->n ? l->v[l->n - 1] : l->v[(uint64_t)k] + (pos - k) * (l->v[(uint64_t)k + 1] - l->v[(uint64_t)k]); }      /* sorted; pos from 0 */
static double xs_npv(const XsList *l, const XsList *day, double r) { double s = 0, q = 1; for (uint64_t k = 0; k < l->n; k++) { if (day) s += l->v[k] / pow(1 + r, (day->v[k] - day->v[0]) / 365); else { s += l->v[k] / q; q *= 1 + r; } } return s; }
static double xs_irr(const XsList *l, const XsList *day, double guess) {      /* the zero nearest to the guess: outwards in steps, then halving */
    double w = 0.01, best = NAN;
    for (int k = 0; k < 400 && isnan(best); k++, w *= 1.08) for (int s = 0; s < 2 && isnan(best); s++) {
        double lo = s ? guess - w : guess, hi = s ? guess : guess + w; if (lo <= -1) lo = -0.99999999; if (hi <= lo) continue;
        double a = xs_npv(l, day, lo); const double b = xs_npv(l, day, hi); if (!isfinite(a) || !isfinite(b) || (a < 0) == (b < 0)) continue;
        for (int z = 0; z < 200 && hi - lo > 1e-16 * (1 + fabs(lo)); z++) { const double m = (lo + hi) / 2, y = xs_npv(l, day, m); if ((y < 0) == (a < 0)) { lo = m; a = y; } else hi = m; }
        best = (lo + hi) / 2;
    }
    return fabs(best) < 1e-14 ? 0 : best;
}
enum { XL_LARGE, XL_SMALL, XL_RANKI, XL_RANKE, XL_PCTE, XL_PCTI, XL_QUARTE, XL_QUARTI, XL_TRIM, XL_SKEW, XL_SKEWP, XL_KURT, XL_AVEDEV, XL_DEVSQ, XL_GEO, XL_HAR, XL_IRR, XL_MIRR, XL_NPV, XL_XIRR, XL_XNPV, XL_FVS, XL_ZTEST, XL_PRODUCT, XL_SUMSQ, XL_MODE, XL_MEDIAN, XL_GCD, XL_LCM };
static int xs_of(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* the list, then numbers; XIRR, XNPV: a second list first */
    XsList l, d = {NULL, 0}; double v[3] = {0}, z = XS_BAD, m; const int two = how == XL_XIRR || how == XL_XNPV;
    if (xs_list(c, a, &l)) return -1;
    if (two) { if (xs_list(c, &a[1], &d) || xs_pairs(c, &l, &d)) return -1; } else xs_pack(&l);
    for (uint32_t k = two ? 2 : 1, q = 0; k < n && q < 3; k++, q++) if (xl_float(c, &a[k], &v[q])) return -1;
    if (!l.n) { *o = xv_null(); return 0; }
    const double N = (double)l.n;
    if (how <= XL_TRIM || how == XL_MODE || how == XL_MEDIAN) qsort(l.v, (size_t)l.n, 8, xs_up);
    switch (how) {
    case XL_LARGE: case XL_SMALL: { const double k = ceil(v[0]); if (k >= 1 && k <= N) z = l.v[(uint64_t)(how == XL_SMALL ? k - 1 : N - k)]; break; }
    case XL_RANKI: case XL_RANKE: {
        const double digits = n > 2 ? trunc(v[1]) : 3; uint64_t k = 0; if (v[0] < l.v[0] || v[0] > l.v[l.n - 1]) break;
        while (k < l.n && l.v[k] < v[0]) k++;
        double r = l.v[k] == v[0] ? (double)k : (double)k - 1 + (v[0] - l.v[k - 1]) / (l.v[k] - l.v[k - 1]);
        r = how == XL_RANKI ? N == 1 ? 1 : r / (N - 1) : (r + 1) / (N + 1); z = floor(xl_cut(r * pow(10, digits))) / pow(10, digits); break;
    }
    case XL_PCTE: case XL_QUARTE: { const double k = (how == XL_QUARTE ? trunc(v[0]) / 4 : v[0]) * (N + 1); if (k >= 1 && k <= N) z = xs_spot(&l, k - 1); break; }
    case XL_PCTI: case XL_QUARTI: { const double k = how == XL_QUARTI ? trunc(v[0]) / 4 : v[0]; if (k >= 0 && k <= 1) z = xs_spot(&l, k * (N - 1)); break; }
    case XL_MEDIAN: z = xs_spot(&l, (N - 1) / 2); break;
    case XL_TRIM: { if (!(v[0] >= 0 && v[0] < 1)) break; const uint64_t cut = (uint64_t)floor(xl_cut(N * v[0] / 2)); l.v += cut; l.n -= 2 * cut; z = xs_mean(&l); break; }
    case XL_SKEW: case XL_SKEWP: m = xs_mean(&l); if (how == XL_SKEWP) { const double s = sqrt(xs_power(&l, m, 2) / N); z = xs_power(&l, m, 3) / N / (s * s * s); } else { const double s = sqrt(xs_power(&l, m, 2) / (N - 1)); z = N / ((N - 1) * (N - 2)) * xs_power(&l, m, 3) / (s * s * s); } break;
    case XL_KURT: { m = xs_mean(&l); const double s = xs_power(&l, m, 2) / (N - 1); z = N * (N + 1) / ((N - 1) * (N - 2) * (N - 3)) * xs_power(&l, m, 4) / (s * s) - 3 * (N - 1) * (N - 1) / ((N - 2) * (N - 3)); break; }
    case XL_AVEDEV: m = xs_mean(&l); z = 0; for (uint64_t k = 0; k < l.n; k++) z += fabs(l.v[k] - m); z /= N; break;
    case XL_DEVSQ: z = xs_power(&l, xs_mean(&l), 2); break;
    case XL_GEO: z = 0; for (uint64_t k = 0; k < l.n; k++) z += l.v[k] > 0 ? log(l.v[k]) : NAN; z = exp(z / N); break;
    case XL_HAR: z = 0; for (uint64_t k = 0; k < l.n; k++) z += l.v[k] > 0 ? 1 / l.v[k] : NAN; z = N / z; break;
    case XL_PRODUCT: z = 1; for (uint64_t k = 0; k < l.n; k++) z *= l.v[k]; break;
    case XL_GCD: case XL_LCM: {                                       /* whole numbers from 0 to 2^53, parts of one are cut off */
        z = how == XL_GCD ? 0 : 1;
        for (uint64_t k = 0; k < l.n; k++) {
            double x = trunc(l.v[k]), y = z, t;
            if (!(l.v[k] >= 0) || x > 9007199254740992.0) { z = XS_BAD; break; }
            while (y > 0) { t = fmod(x, y); x = y; y = t; }
            z = how == XL_GCD ? x : x > 0 ? z / x * trunc(l.v[k]) : 0;
            if (z > 9007199254740992.0) { z = XS_BAD; break; }
        }
        break;
    }
    case XL_SUMSQ: z = 0; for (uint64_t k = 0; k < l.n; k++) z += l.v[k] * l.v[k]; break;
    case XL_MODE: { uint64_t most = 1; for (uint64_t k = 0, q; k < l.n; k = q) { for (q = k; q < l.n && l.v[q] == l.v[k]; q++) {} if (q - k > most) { most = q - k; z = l.v[k]; } } break; }
    case XL_IRR: z = xs_irr(&l, NULL, n > 1 && a[1].t != XV_NULL ? v[0] : 0.1); break;
    case XL_XIRR: z = xs_irr(&l, &d, n > 2 && a[2].t != XV_NULL ? v[0] : 0.1); break;
    case XL_XNPV: z = xs_npv(&l, &d, v[0]); break;
    case XL_NPV: z = xs_npv(&l, NULL, v[0]) / (1 + v[0]); break;
    case XL_FVS: z = v[0]; for (uint64_t k = 0; k < l.n; k++) z *= 1 + l.v[k]; break;
    case XL_MIRR: { double in = 0, out = 0; for (uint64_t k = 0; k < l.n; k++) if (l.v[k] > 0) in += l.v[k] * pow(1 + v[1], N - 1 - (double)k); else out += l.v[k] / pow(1 + v[0], (double)k); z = pow(in / -out, 1 / (N - 1)) - 1; break; }
    case XL_ZTEST: { m = xs_mean(&l); const double s = n > 2 && a[2].t != XV_NULL ? v[1] : sqrt(xs_power(&l, m, 2) / (N - 1)); z = xs_norm(-(m - v[0]) / (s / sqrt(N))); break; }
    default: break;
    }
    return xl_give(c, z, o);
}
/* two lists: T.TEST(a, b, tails, kind), F.TEST, CHISQ.TEST(seen, expected), PROB(x, p, from, to), SUMX2MY2 ..; FORECAST(x, ys, xs) and its like come first with the number */
enum { XT_TTEST, XT_FTEST, XT_CHITEST, XT_PROB, XT_X2MY2, XT_X2PY2, XT_XMY2, XT_FORECAST, XT_GROWTH, XT_RSQ, XT_STEYX, XT_SLOPE, XT_CUT, XT_CORREL, XT_SUMPRODUCT, XT_LOGSLOPE, XT_LOGCUT };
static int xs_both(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XsList p, q; double v[2] = {0}, z = XS_BAD; const int first = how == XT_FORECAST || how == XT_GROWTH;
    if (first && a->t == XV_NULL) { *o = xv_null(); return 0; }
    if (xs_list(c, &a[first], &p) || xs_list(c, &a[first + 1], &q)) return -1;
    if (first) { if (xl_float(c, a, &v[0])) return -1; }
    else for (uint32_t k = 2; k < n && k < 4; k++) if (xl_float(c, &a[k], &v[k - 2])) return -1;
    const int alone = how == XT_FTEST || (how == XT_TTEST && v[1] != 1);
    if (alone) { xs_pack(&p); xs_pack(&q); } else if (xs_pairs(c, &p, &q)) return -1;
    if (!p.n || !q.n) { *o = xv_null(); return 0; }
    if (how == XT_GROWTH || how == XT_LOGSLOPE || how == XT_LOGCUT) for (uint64_t k = 0; k < p.n; k++) p.v[k] = log(p.v[k]);
    const double np = (double)p.n, nq = (double)q.n, mp = xs_mean(&p), mq = xs_mean(&q), sp = xs_power(&p, mp, 2), sq = xs_power(&q, mq, 2); double co = 0, s = 0;
    if (!alone) for (uint64_t k = 0; k < p.n; k++) co += (p.v[k] - mp) * (q.v[k] - mq);
    switch (how) {                                                    /* p: the ys, q: the xs */
    case XT_SLOPE: z = co / sq; break; case XT_LOGSLOPE: z = exp(co / sq); break; case XT_CUT: z = mp - co / sq * mq; break; case XT_LOGCUT: z = exp(mp - co / sq * mq); break;
    case XT_FORECAST: z = mp + co / sq * (v[0] - mq); break; case XT_GROWTH: z = exp(mp + co / sq * (v[0] - mq)); break;
    case XT_CORREL: z = co / sqrt(sp * sq); break; case XT_RSQ: z = co * co / (sp * sq); break; case XT_STEYX: z = sqrt((sp - co * co / sq) / (np - 2)); break;
    case XT_X2MY2: case XT_X2PY2: case XT_XMY2: case XT_SUMPRODUCT: for (uint64_t k = 0; k < p.n; k++) { const double f = p.v[k], g = q.v[k]; s += how == XT_X2MY2 ? f * f - g * g : how == XT_X2PY2 ? f * f + g * g : how == XT_SUMPRODUCT ? f * g : (f - g) * (f - g); } z = s; break;
    case XT_PROB: { const double hi = n > 3 && a[3].t != XV_NULL ? v[1] : v[0]; double all = 0; for (uint64_t k = 0; k < p.n; k++) { all += q.v[k]; if (p.v[k] >= v[0] && p.v[k] <= hi) s += q.v[k]; } if (fabs(all - 1) < 1e-9) z = s; break; }
    case XT_CHITEST: for (uint64_t k = 0; k < p.n; k++) s += (p.v[k] - q.v[k]) * (p.v[k] - q.v[k]) / q.v[k]; z = p.n > 1 ? xs_gam((np - 1) / 2, s / 2, 1) : XS_BAD; break;
    case XT_FTEST: z = xs_f((sp / (np - 1)) / (sq / (nq - 1)), np - 1, nq - 1, 1); z = 2 * fmin(z, 1 - z); break;
    default: {
        double t, df; const double vp = sp / (np - 1), vq = sq / (nq - 1), kind = trunc(v[1]), tails = trunc(v[0]);
        if ((tails != 1 && tails != 2) || kind < 1 || kind > 3) return x_no(c, VU_E_DATA, "T.TEST knows 1 or 2 tails and the kinds 1 (pairs), 2 (same variance) and 3");
        if (kind == 1) { for (uint64_t k = 0; k < p.n; k++) { const double e = p.v[k] - q.v[k] - (mp - mq); s += e * e; } t = (mp - mq) / sqrt(s / (np - 1) / np); df = np - 1; }
        else if (kind == 2) { t = (mp - mq) / sqrt((sp + sq) / (np + nq - 2) * (1 / np + 1 / nq)); df = np + nq - 2; }
        else { const double f = vp / np, g = vq / nq; t = (mp - mq) / sqrt(f + g); df = (f + g) * (f + g) / (f * f / (np - 1) + g * g / (nq - 1)); }
        z = tails * xs_t(fabs(t), df, 1);
    }
    }
    return xl_give(c, z, o);
}

#define X_STAT_FNS \
    {"xl_norm_dist", 4, 4, 0, XS_NORM, xs_dist}, {"xl_norm_inv", 3, 3, 0, XS_NORMI, xs_dist}, {"xl_norm_s_dist", 1, 2, 0, XS_NORMS, xs_dist}, {"xl_norm_s_inv", 1, 1, 0, XS_NORMSI, xs_dist}, {"xl_lognorm_dist", 3, 4, 0, XS_LOGN, xs_dist}, {"xl_lognorm_inv", 3, 3, 0, XS_LOGNI, xs_dist}, \
    {"xl_expon_dist", 3, 3, 0, XS_EXPO, xs_dist}, {"xl_weibull", 4, 4, 0, XS_WEIB, xs_dist}, {"xl_gamma_dist", 4, 4, 0, XS_GAMD, xs_dist}, {"xl_gamma_inv", 3, 3, 0, XS_GAMI, xs_dist}, {"xl_gamma", 1, 1, 0, XS_GAMMA, xs_dist}, {"xl_gammaln", 1, 1, 0, XS_GAMLN, xs_dist}, \
    {"xl_beta_dist", 4, 6, 0, XS_BETD, xs_dist}, {"xl_beta_inv", 3, 5, 0, XS_BETI, xs_dist}, {"xl_chisq_dist", 3, 3, 0, XS_CHI, xs_dist}, {"xl_chisq_dist_rt", 2, 2, 0, XS_CHIR, xs_dist}, {"xl_chisq_inv", 2, 2, 0, XS_CHII, xs_dist}, {"xl_chisq_inv_rt", 2, 2, 0, XS_CHIIR, xs_dist}, \
    {"xl_f_dist", 4, 4, 0, XS_F, xs_dist}, {"xl_f_dist_rt", 3, 3, 0, XS_FR, xs_dist}, {"xl_f_inv", 3, 3, 0, XS_FI, xs_dist}, {"xl_f_inv_rt", 3, 3, 0, XS_FIR, xs_dist}, {"xl_t_dist", 3, 3, 0, XS_T, xs_dist}, {"xl_t_dist_rt", 2, 2, 0, XS_TR, xs_dist}, {"xl_t_dist_2t", 2, 2, 0, XS_T2, xs_dist}, {"xl_t_inv", 2, 2, 0, XS_TI, xs_dist}, {"xl_t_inv_2t", 2, 2, 0, XS_TI2, xs_dist}, \
    {"xl_binom_dist", 4, 4, 0, XS_BIN, xs_dist}, {"xl_binom_range", 3, 4, 0, XS_BINR, xs_dist}, {"xl_binom_inv", 3, 3, 0, XS_BINI, xs_dist}, {"xl_negbinom", 3, 4, 0, XS_NEG, xs_dist}, {"xl_hypgeom", 4, 5, 0, XS_HYP, xs_dist}, {"xl_poisson", 3, 3, 0, XS_POI, xs_dist}, {"xl_confidence", 3, 3, 0, XS_CONF, xs_dist}, {"xl_confidence_t", 3, 3, 0, XS_CONFT, xs_dist}, \
    {"xl_fisher", 1, 1, 0, XS_FISH, xs_dist}, {"xl_fisherinv", 1, 1, 0, XS_FISHI, xs_dist}, {"xl_gauss", 1, 1, 0, XS_GAUSS, xs_dist}, {"xl_phi", 1, 1, 0, XS_PHI, xs_dist}, {"xl_standardize", 3, 3, 0, XS_STAND, xs_dist}, {"xl_permut", 2, 2, 0, XS_PERM, xs_dist}, {"xl_permutationa", 2, 2, 0, XS_PERMA, xs_dist}, \
    {"xl_combin", 2, 2, 0, XS_COMB, xs_dist}, {"xl_combina", 2, 2, 0, XS_COMBA, xs_dist}, {"xl_fact", 1, 1, 0, XS_FACT, xs_dist}, {"xl_factdouble", 1, 1, 0, XS_FACT2, xs_dist}, {"xl_erf", 1, 2, 0, XS_ERF, xs_dist}, {"xl_erfc", 1, 1, 0, XS_ERFC, xs_dist}, {"xl_besselj", 2, 2, 0, XS_BJ, xs_dist}, {"xl_bessely", 2, 2, 0, XS_BY, xs_dist}, {"xl_besseli", 2, 2, 0, XS_BI, xs_dist}, {"xl_besselk", 2, 2, 0, XS_BK, xs_dist}, \
    {"xl_delta", 1, 2, 0, XS_DELTA, xs_dist}, {"xl_gestep", 1, 2, 0, XS_STEP, xs_dist}, {"xl_ispmt", 4, 4, 0, XS_ISPMT, xs_dist}, {"xl_pduration", 3, 3, 0, XS_PDUR, xs_dist}, {"xl_cumipmt", 6, 6, 0, XS_CUMI, xs_dist}, {"xl_cumprinc", 6, 6, 0, XS_CUMP, xs_dist}, {"xl_db", 4, 5, 0, XS_DB, xs_dist}, {"xl_vdb", 5, 7, 1, XS_VDB, xs_dist}, {"xl_dollarde", 2, 2, 0, XS_DDE, xs_dist}, {"xl_dollarfr", 2, 2, 0, XS_DFR, xs_dist}, \
    {"xl_multinomial", 1, -1, 1, XS_MULTI, xs_many}, {"xl_seriessum", 4, -1, 1, XS_SERIES, xs_many}, {"xl_convert", 3, 3, 0, 0, xs_convert}, \
    {"xl_bin2dec", 1, 1, 0, 2, xs_radix}, {"xl_bin2hex", 1, 2, 0, 3, xs_radix}, {"xl_bin2oct", 1, 2, 0, 1, xs_radix}, {"xl_dec2bin", 1, 2, 0, 8, xs_radix}, {"xl_dec2hex", 1, 2, 0, 11, xs_radix}, {"xl_dec2oct", 1, 2, 0, 9, xs_radix}, {"xl_hex2bin", 1, 2, 0, 12, xs_radix}, {"xl_hex2dec", 1, 1, 0, 14, xs_radix}, {"xl_hex2oct", 1, 2, 0, 13, xs_radix}, {"xl_oct2bin", 1, 2, 0, 4, xs_radix}, {"xl_oct2dec", 1, 1, 0, 6, xs_radix}, {"xl_oct2hex", 1, 2, 0, 7, xs_radix}, \
    {"xl_complex", 2, 3, 1, XZ_MAKE, xs_complex}, {"xl_polar", 2, 3, 1, XZ_POLAR, xs_complex}, {"xl_imabs", 1, 1, 0, XZ_ABS, xs_complex}, {"xl_imaginary", 1, 1, 0, XZ_IM, xs_complex}, {"xl_imargument", 1, 1, 0, XZ_ARG, xs_complex}, {"xl_imreal", 1, 1, 0, XZ_RE, xs_complex}, {"xl_imconjugate", 1, 1, 0, XZ_CONJ, xs_complex}, {"xl_imcos", 1, 1, 0, XZ_COS, xs_complex}, {"xl_imcosh", 1, 1, 0, XZ_COSH, xs_complex}, {"xl_imcot", 1, 1, 0, XZ_COT, xs_complex}, {"xl_imcsc", 1, 1, 0, XZ_CSC, xs_complex}, {"xl_imcsch", 1, 1, 0, XZ_CSCH, xs_complex}, \
    {"xl_imdiv", 2, 2, 0, XZ_DIV, xs_complex}, {"xl_imexp", 1, 1, 0, XZ_EXP, xs_complex}, {"xl_imln", 1, 1, 0, XZ_LN, xs_complex}, {"xl_imlog10", 1, 1, 0, XZ_LOG10, xs_complex}, {"xl_imlog2", 1, 1, 0, XZ_LOG2, xs_complex}, {"xl_impower", 2, 2, 0, XZ_POW, xs_complex}, {"xl_improduct", 1, -1, 1, XZ_MUL, xs_complex}, {"xl_imsec", 1, 1, 0, XZ_SEC, xs_complex}, {"xl_imsech", 1, 1, 0, XZ_SECH, xs_complex}, {"xl_imsin", 1, 1, 0, XZ_SIN, xs_complex}, {"xl_imsinh", 1, 1, 0, XZ_SINH, xs_complex}, {"xl_imsqrt", 1, 1, 0, XZ_SQRT, xs_complex}, {"xl_imsub", 2, 2, 0, XZ_SUB, xs_complex}, {"xl_imsum", 1, -1, 1, XZ_SUM, xs_complex}, {"xl_imtan", 1, 1, 0, XZ_TAN, xs_complex}, \
    {"xl_large", 2, 2, 0, XL_LARGE, xs_of}, {"xl_small", 2, 2, 0, XL_SMALL, xs_of}, {"xl_percentrank", 2, 3, 0, XL_RANKI, xs_of}, {"xl_percentrank_exc", 2, 3, 0, XL_RANKE, xs_of}, {"xl_percentile_exc", 2, 2, 0, XL_PCTE, xs_of}, {"xl_percentile", 2, 2, 0, XL_PCTI, xs_of}, {"xl_quartile_exc", 2, 2, 0, XL_QUARTE, xs_of}, {"xl_quartile", 2, 2, 0, XL_QUARTI, xs_of}, {"xl_trimmean", 2, 2, 0, XL_TRIM, xs_of}, {"xl_skew", 1, 1, 0, XL_SKEW, xs_of}, {"xl_skew_p", 1, 1, 0, XL_SKEWP, xs_of}, {"xl_kurt", 1, 1, 0, XL_KURT, xs_of}, \
    {"xl_avedev", 1, 1, 0, XL_AVEDEV, xs_of}, {"xl_devsq", 1, 1, 0, XL_DEVSQ, xs_of}, {"xl_gcd", 1, 1, 0, XL_GCD, xs_of}, {"xl_lcm", 1, 1, 0, XL_LCM, xs_of}, {"xl_geomean", 1, 1, 0, XL_GEO, xs_of}, {"xl_harmean", 1, 1, 0, XL_HAR, xs_of}, {"xl_product", 1, 1, 0, XL_PRODUCT, xs_of}, {"xl_sumsq", 1, 1, 0, XL_SUMSQ, xs_of}, {"xl_mode", 1, 1, 0, XL_MODE, xs_of}, {"xl_median", 1, 1, 0, XL_MEDIAN, xs_of}, {"xl_irr", 1, 2, 1, XL_IRR, xs_of}, {"xl_mirr", 3, 3, 0, XL_MIRR, xs_of}, {"xl_npv", 2, 2, 0, XL_NPV, xs_of}, {"xl_xirr", 2, 3, 1, XL_XIRR, xs_of}, {"xl_xnpv", 3, 3, 0, XL_XNPV, xs_of}, {"xl_fvschedule", 2, 2, 0, XL_FVS, xs_of}, {"xl_z_test", 2, 3, 1, XL_ZTEST, xs_of}, \
    {"xl_t_test", 4, 4, 0, XT_TTEST, xs_both}, {"xl_f_test", 2, 2, 0, XT_FTEST, xs_both}, {"xl_chisq_test", 2, 2, 0, XT_CHITEST, xs_both}, {"xl_prob", 3, 4, 1, XT_PROB, xs_both}, {"xl_sumx2my2", 2, 2, 0, XT_X2MY2, xs_both}, {"xl_sumx2py2", 2, 2, 0, XT_X2PY2, xs_both}, {"xl_sumxmy2", 2, 2, 0, XT_XMY2, xs_both}, {"xl_sumproduct", 2, 2, 0, XT_SUMPRODUCT, xs_both}, {"xl_forecast", 3, 3, 0, XT_FORECAST, xs_both}, {"xl_growth", 3, 3, 0, XT_GROWTH, xs_both}, {"xl_rsq", 2, 2, 0, XT_RSQ, xs_both}, {"xl_steyx", 2, 2, 0, XT_STEYX, xs_both}, {"xl_slope", 2, 2, 0, XT_SLOPE, xs_both}, {"xl_intercept", 2, 2, 0, XT_CUT, xs_both}, {"xl_correl", 2, 2, 0, XT_CORREL, xs_both}, {"xl_logslope", 2, 2, 0, XT_LOGSLOPE, xs_both}, {"xl_logcut", 2, 2, 0, XT_LOGCUT, xs_both},
#endif
