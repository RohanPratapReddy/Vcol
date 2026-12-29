/* Lines and curves through points, and forecasts of a series, as in a spreadsheet: LINEST, LOGEST, TREND, GROWTH and FORECAST.ETS with its companions. Also EUROCONVERT.
 * Part of exec.c. */
#ifndef VCOL_H
typedef int vcol_exec_fit_part_of_vcol_c;
#else

/* ---- least squares: y = b + m1 x1 + m2 x2 .. */
typedef struct { double *m, *se, b, seb, r2, sey, f, df, reg, res; uint64_t k; } XfFit;
static double *xf_cells(XCtx *c, const XaGrid *g) {                   /* the numbers of a list, NaN where there is none */
    double *v = (double *)xm_get(c->mem, (g->rows * g->cols + 1) * 8); if (!v) { (void)x_big(c); return NULL; }
    for (uint64_t i = 0; i < g->rows * g->cols; i++) { v[i] = NAN; if (xa_raise(c, &g->v[i])) return NULL; if (g->v[i].t != XV_NULL && g->v[i].t != XV_BOOL && xl_float(c, &g->v[i], &v[i])) { if (g->v[i].t != XV_TEXT || !xl_fails(c)) return NULL; v[i] = NAN; } }
    return v;
}
/* x: n rows of k values; rows with something missing are left out. Householder steps on columns with their mean taken off, so that large values such as years lose no digits */
static int xf_solve(XCtx *c, const double *x, const double *y, uint64_t n0, uint64_t k, int line, XfFit *f) {
    double *a = (double *)xm_get(c->mem, (n0 * (k + 1) + 1) * 8), *mean = (double *)xm_get(c->mem, (k + 1) * 8), *d = (double *)xm_get(c->mem, (k + 1) * 8); uint64_t *pos = (uint64_t *)xm_get(c->mem, (k + 1) * 8), n = 0, rank = 0;
    f->m = (double *)xm_get(c->mem, (k + 1) * 8); f->se = (double *)xm_get(c->mem, (k + 1) * 8); f->k = k; if (!a || !mean || !d || !pos || !f->m || !f->se) return x_big(c);
    for (uint64_t r = 0; r < n0; r++) { int all = !isnan(y[r]); for (uint64_t q = 0; q < k; q++) all &= !isnan(x[r * k + q]); if (!all) continue; for (uint64_t q = 0; q < k; q++) a[n + q * n0] = x[r * k + q]; a[n + k * n0] = y[r]; n++; }      /* columns, the last one y */
    if (!n || n < (uint64_t)line + 1) return x_no(c, VU_E_DATA, "there are too few points with all values");
    double total = 0;
    for (uint64_t q = 0; q <= k; q++) { double *v = a + q * n0, s = 0, t = 0; mean[q] = 0; if (line) { for (uint64_t r = 0; r < n; r++) s += v[r]; s /= (double)n; for (uint64_t r = 0; r < n; r++) t += v[r] - s; s += t / (double)n; mean[q] = s; for (uint64_t r = 0; r < n; r++) v[r] -= s; } if (q == k) for (uint64_t r = 0; r < n; r++) total += v[r] * v[r]; }
    for (uint64_t q = 0; q < k; q++) {                                /* a column that the ones before it make up gets the factor 0 */
        double *v = a + q * n0, all = 0, s = 0; pos[q] = UINT64_MAX; f->m[q] = f->se[q] = 0;
        for (uint64_t r = 0; r < n; r++) { all += v[r] * v[r]; if (r >= rank) s += v[r] * v[r]; }
        if (rank >= n - (uint64_t)line || !(s > all * 1e-22) || all <= mean[q] * mean[q] * (double)n * 1e-28) continue;
        const double z = v[rank] > 0 ? -sqrt(s) : sqrt(s); s -= v[rank] * z; v[rank] -= z; d[rank] = z;
        for (uint64_t p = q + 1; p <= k; p++) { double *u = a + p * n0, t = 0; for (uint64_t r = rank; r < n; r++) t += v[r] * u[r]; t /= s; for (uint64_t r = rank; r < n; r++) u[r] -= t * v[r]; }
        pos[q] = rank++;
    }
    const double *u = a + k * n0; f->res = 0; for (uint64_t r = rank; r < n; r++) f->res += u[r] * u[r];
    if (f->res < total * 1e-28) f->res = 0;                           /* what is left of a rounding */
    f->df = (double)n - (double)rank - line; f->reg = total - f->res; f->r2 = total > 0 ? f->reg / total : 1; f->sey = f->df > 0 ? sqrt(f->res / f->df) : 0; f->f = rank ? f->reg / (double)rank / (f->res / f->df) : XS_BAD;
    for (uint64_t q = k; q-- > 0;) { if (pos[q] == UINT64_MAX) continue; double t = u[pos[q]]; for (uint64_t p = q + 1; p < k; p++) if (pos[p] != UINT64_MAX) t -= a[p * n0 + pos[q]] * f->m[p]; f->m[q] = t / d[pos[q]]; }
    double *inv = (double *)xm_get(c->mem, (rank * rank + 1) * 8), *row = (double *)xm_get(c->mem, (k + 1) * 8), sb = 0; uint64_t *col = (uint64_t *)xm_get(c->mem, (rank + 1) * 8); if (!inv || !row || !col) return x_big(c);
    for (uint64_t q = 0; q < k; q++) if (pos[q] != UINT64_MAX) col[pos[q]] = q;
    for (uint64_t j = 0; j < rank; j++) {                             /* the inverse of the triangle, column by column */
        for (uint64_t i = 0; i < rank; i++) inv[i * rank + j] = 0;
        inv[j * rank + j] = 1 / d[j]; for (uint64_t i = j; i-- > 0;) { double t = 0; for (uint64_t p = i + 1; p <= j; p++) t -= a[col[p] * n0 + i] * inv[p * rank + j]; inv[i * rank + j] = t / d[i]; }
    }
    for (uint64_t j = 0; j < rank; j++) { double t = 0; for (uint64_t i = 0; i < rank; i++) { t += inv[i * rank + j] * mean[col[i]]; } sb += t * t; }
    for (uint64_t i = 0; i < rank; i++) { double t = 0; for (uint64_t j = i; j < rank; j++) t += inv[i * rank + j] * inv[i * rank + j]; f->se[col[i]] = f->sey * sqrt(t); }
    f->seb = f->sey * sqrt(sb + 1 / (double)n); f->b = 0; if (line) { f->b = mean[k]; for (uint64_t q = 0; q < k; q++) f->b -= f->m[q] * mean[q]; }
    return 0;
}
static XVal xf_cell(double v) { return isfinite(v) ? xv_float(v) : xa_error(0); }
enum { XF_LINEST, XF_LOGEST, XF_TREND, XF_GROWTH };
/* LINEST(ys, xs, line, more), TREND(ys, xs, new xs, line). One variable is one column, when the ys stand in one; otherwise one row */
static int xf_fit(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XaGrid gy, gx, gn, r; XfFit f = {0}; const int curve = how == XF_LOGEST || how == XF_GROWTH, at = how >= XF_TREND; int line = 1, more = 0; double *y, *x, *w = NULL;
    const XVal *l = n > (at ? 3u : 2u) ? &a[at ? 3 : 2] : NULL; if (l && l->t != XV_NULL && xa_yes(c, l, &line)) return -1; if (!at && n > 3 && a[3].t != XV_NULL && xa_yes(c, &a[3], &more)) return -1;
    if (xa_read(c, a, &gy) || !(y = xf_cells(c, &gy))) return -1;
    const uint64_t m = gy.rows * gy.cols; uint64_t k = 1; int side = 0, given = n > 1 && a[1].t != XV_NULL;
    if (given) {
        if (xa_read(c, &a[1], &gx) || !(x = xf_cells(c, &gx))) return -1;
        if (gx.rows * gx.cols != m || (gy.cols != 1 && gy.rows != 1)) { if (gy.cols == 1 && gx.rows == m) k = gx.cols; else if (gy.rows == 1 && gx.cols == m) { k = gx.rows; side = 1; } else return x_no(c, VU_E_DATA, "the known xs do not fit the known ys"); }
        else if (m > 1 && gx.rows != m && gx.cols != m && gx.rows * gx.cols != m) return x_no(c, VU_E_DATA, "the known xs do not fit the known ys");
    } else { if (!(x = (double *)xm_get(c->mem, (m + 1) * 8))) return x_big(c); for (uint64_t i = 0; i < m; i++) x[i] = (double)(i + 1); gx = gy; }
    if (k > 1000) return x_no(c, VU_E_LIMIT, "at most 1000 variables");
    if (side) { if (!(w = (double *)xm_get(c->mem, (m * k + 1) * 8))) return x_big(c); for (uint64_t i = 0; i < m; i++) for (uint64_t q = 0; q < k; q++) w[i * k + q] = x[q * m + i]; x = w; }
    if (curve) for (uint64_t i = 0; i < m; i++) { if (y[i] <= 0) return x_no(c, VU_E_DATA, "a curve like this has only values above 0"); y[i] = log(y[i]); }
    if (xf_solve(c, x, y, m, k, line, &f)) return -1;
    if (!at) {
        if (xa_room(c, &r, more ? 5 : 1, k + 1)) return -1;
        for (uint64_t i = 0; i < r.rows * r.cols; i++) r.v[i] = xa_error(1);
        for (uint64_t q = 0; q < k; q++) { r.v[k - 1 - q] = xf_cell(curve ? exp(f.m[q]) : f.m[q]); if (more) r.v[k + 1 + k - 1 - q] = xf_cell(f.se[q]); }
        r.v[k] = xf_cell(curve ? exp(f.b) : f.b);
        if (more) { XVal *v = r.v + k + 1; if (line) v[k] = xf_cell(f.seb); v += k + 1; v[0] = xf_cell(f.r2); v[1] = xf_cell(f.sey); v += k + 1; v[0] = xf_cell(f.f); v[1] = xf_cell(f.df); v += k + 1; v[0] = xf_cell(f.reg); v[1] = xf_cell(f.res); }
        return xa_give(c, &r, o);
    }
    double *z = x; if (n > 2 && a[2].t != XV_NULL) { if (xa_read(c, &a[2], &gn) || !(z = xf_cells(c, &gn))) return -1; } else { gn = gx; if (side) { gn.rows = m; gn.cols = k; } }
    uint64_t rows = gn.rows, cols = gn.cols, many; int turned = 0; const int own = z == x;
    if (k == 1) many = rows * cols; else if ((!side || own) && cols == k) { many = rows; cols = 1; } else if (side && rows == k) { many = cols; rows = 1; turned = 1; } else return x_no(c, VU_E_DATA, "the new xs have another number of variables");
    if (own && side) { rows = 1; cols = m; }
    if (xa_room(c, &r, rows, cols)) return -1;
    for (uint64_t i = 0; i < many; i++) { double s = f.b; for (uint64_t q = 0; q < k; q++) s += f.m[q] * (k == 1 ? z[i] : turned ? z[q * many + i] : z[i * k + q]); r.v[i] = isnan(s) ? xv_null() : xf_cell(curve ? exp(s) : s); }
    return xa_give(c, &r, o);
}

/* ---- a series over time: level, trend and seasons, each smoothed (Holt-Winters, additive). Excel does not say how it finds its three factors: here they are those with the smallest errors one step ahead */
typedef struct { const double *y; double *s, *e; uint64_t n, m; double level, trend, sse; } XfEts;
static double xf_ets_run(XfEts *t, const double *p) {
    const double al = p[0], be = p[1], ga = p[2]; const uint64_t n = t->n, m = t->m, m0 = m > 1 ? m : 1; double l, b, sse = 0;
    if (m > 1) {
        const uint64_t turns = n / m; double a = 0, z = 0; for (uint64_t i = 0; i < m; i++) { a += t->y[i]; z += t->y[m + i]; } a /= (double)m; z /= (double)m; b = (z - a) / (double)m; l = a - b * ((double)m + 1) / 2;
        for (uint64_t i = 0; i < m; i++) { double s = 0; for (uint64_t q = 0; q < turns; q++) s += t->y[q * m + i] - (l + b * (double)(q * m + i + 1)); t->s[i] = s / (double)turns; }
        double mean = 0; for (uint64_t i = 0; i < m; i++) mean += t->s[i]; mean /= (double)m; for (uint64_t i = 0; i < m; i++) t->s[i] -= mean; l += mean;
    } else { b = n > 1 ? t->y[1] - t->y[0] : 0; l = t->y[0] - b; if (n > 3) { b = (t->y[3] - t->y[0]) / 3; l = t->y[0] - b; } }
    for (uint64_t i = 0; i < n; i++) {
        const double s = m > 1 ? t->s[i % m0] : 0, e = t->y[i] - (l + b + s); sse += e * e; if (t->e) t->e[i] = e;
        const double nl = l + b + al * e; b += al * be * e; l = nl; if (m > 1) t->s[i % m0] = s + ga * (1 - al) * e;
    }
    t->level = l; t->trend = b; return t->sse = isfinite(sse) ? sse : 1e300;
}
static void xf_ets_best(XfEts *t, double *best) {                    /* the simplex of Nelder and Mead from several places, held within 0 .. 1 */
    static const double from[5][3] = {{0.3, 0.1, 0.1}, {0.8, 0.2, 0.2}, {0.1, 0.05, 0.6}, {0.6, 0.7, 0.05}, {0.95, 0.01, 0.9}}; const int dim = t->m > 1 ? 3 : 2; double top = INFINITY;
    for (int z = 0; z < 5; z++) {
        double p[4][3], f[4]; for (int i = 0; i <= dim; i++) { memcpy(p[i], from[z], sizeof p[i]); if (i) p[i][i - 1] += p[i][i - 1] > 0.5 ? -0.25 : 0.25; if (dim == 2) p[i][2] = 0; f[i] = xf_ets_run(t, p[i]); }
        for (int it = 0; it < 160; it++) {
            for (int i = 1; i <= dim; i++) for (int j = i; j > 0 && f[j] < f[j - 1]; j--) { double q[3]; memcpy(q, p[j], sizeof q); memcpy(p[j], p[j - 1], sizeof q); memcpy(p[j - 1], q, sizeof q); const double g = f[j]; f[j] = f[j - 1]; f[j - 1] = g; }
            if (f[dim] - f[0] <= 1e-13 * (fabs(f[0]) + 1e-300)) break;
            double mid[3] = {0, 0, 0}, q[3], fq; for (int i = 0; i < dim; i++) for (int k = 0; k < dim; k++) mid[k] += p[i][k] / dim;
#define XF_TRY(w) do { for (int k = 0; k < 3; k++) { q[k] = mid[k] + (w) * (p[dim][k] - mid[k]); q[k] = q[k] < 0 ? 0 : q[k] > 1 ? 1 : q[k]; } if (dim == 2) q[2] = 0; fq = xf_ets_run(t, q); } while (0)
            XF_TRY(-1.0);
            if (fq < f[0]) { double q1[3]; const double f1 = fq; memcpy(q1, q, sizeof q1); XF_TRY(-2.0); if (fq >= f1) { memcpy(q, q1, sizeof q); fq = f1; } }
            else if (fq >= f[dim - 1]) { const double f1 = fq; XF_TRY(f1 < f[dim] ? -0.5 : 0.5); if (fq >= (f1 < f[dim] ? f1 : f[dim])) { for (int i = 1; i <= dim; i++) { for (int k = 0; k < 3; k++) p[i][k] = p[0][k] + (p[i][k] - p[0][k]) / 2; f[i] = xf_ets_run(t, p[i]); } continue; } }
#undef XF_TRY
            memcpy(p[dim], q, sizeof q); f[dim] = fq;
        }
        for (int i = 0; i <= dim; i++) if (f[i] < top) { top = f[i]; memcpy(best, p[i], sizeof p[i]); }
    }
    (void)xf_ets_run(t, best);
}
static uint64_t xf_season(XCtx *c, const double *y, uint64_t n) {    /* after how many steps it repeats: 1 when it does not */
    double *d = (double *)xm_get(c->mem, (n + 1) * 8), sx = 0, sy = 0, xx = 0, xy = 0, all = 0; uint64_t most = n / 2; if (!d || n < 6) return 1;
    if (most > 8760) most = 8760;
    if (most * n > 200000000u) most = 200000000u / n;
    for (uint64_t i = 0; i < n; i++) { sx += (double)i; sy += y[i]; } sx /= (double)n; sy /= (double)n; for (uint64_t i = 0; i < n; i++) { xx += ((double)i - sx) * ((double)i - sx); xy += ((double)i - sx) * (y[i] - sy); } const double b = xy / xx;
    for (uint64_t i = 0; i < n; i++) { d[i] = y[i] - sy - b * ((double)i - sx); all += d[i] * d[i]; }
    if (!(all > sy * sy * (double)n * 1e-24)) return 1;
    double *r = (double *)xm_get(c->mem, (most + 2) * 8), top = 0; if (!r) return 1; r[0] = 1;
    for (uint64_t k = 1; k <= most; k++) { double s = 0; for (uint64_t i = k; i < n; i++) s += d[i] * d[i - k]; r[k] = s / all * (double)n / (double)(n - k); }      /* the shorter the overlap, the smaller the sum */
    r[most + 1] = -1; for (uint64_t k = 2; k <= most; k++) if (r[k] > r[k - 1] && r[k] >= r[k + 1] && r[k] > top) top = r[k];
    const double need = 0.3 > 2 / sqrt((double)n) ? 0.3 : 2 / sqrt((double)n); if (top < need) return 1;
    for (uint64_t k = 2; k <= most; k++) if (r[k] > r[k - 1] && r[k] >= r[k + 1] && r[k] >= 0.9 * top) return k;
    return 1;
}
typedef struct { double t, y; } XfPoint;
static int xf_early(const void *a, const void *b) { const double x = ((const XfPoint *)a)->t, y = ((const XfPoint *)b)->t; return (x > y) - (x < y); }
static double xf_month(double serial, int *day) { int64_t y; unsigned m, d; days_civil((int64_t)floor(serial) - 25569, &y, &m, &d); *day = (int)d; return (double)(y * 12 + (int64_t)m - 1); }
enum { XF_ETS, XF_CONFINT, XF_SEASON, XF_STAT };
/* xl_ets(target, values, times, p, season, fill, together): p is the confidence of CONFINT, the number of STAT. season 1 or missing: found out, 0 none; fill 1 between the neighbours, 0 zeros; together: values of the same time: 1 mean, 2, 3 count, 4 max, 5 median, 6 min, 7 sum */
static int xf_ets(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XaGrid gv, gt; double *v, *t, target = 0, p, season, fill, join; XfEts e; (void)n; memset(&e, 0, sizeof e);
    if ((how <= XF_CONFINT && xa_num(c, a, 0, &target)) || xa_read(c, &a[1], &gv) || xa_read(c, &a[2], &gt) || !(v = xf_cells(c, &gv)) || !(t = xf_cells(c, &gt)) || xa_num(c, &a[3], 0.95, &p) || xa_num(c, &a[4], 1, &season) || xa_num(c, &a[5], 1, &fill) || xa_num(c, &a[6], 1, &join)) return -1;
    const uint64_t all = gv.rows * gv.cols; uint64_t m = 0, k = 0; if (all != gt.rows * gt.cols) { (void)xl_none(c, 1); return x_no(c, VU_E_DATA, "there must be one time for every value"); }
    if (season < 0 || season > 8760 || season != floor(season) || join < 1 || join >= 8 || (how == XF_CONFINT && (p <= 0 || p >= 1)) || (how == XF_STAT && (p < 1 || p >= 9))) return x_no(c, VU_E_DATA, "an argument of the forecast is out of its range");
    XfPoint *q = (XfPoint *)xm_get(c->mem, (all + 1) * sizeof *q); double *w = (double *)xm_get(c->mem, (all + 1) * 8); if (!q || !w) return x_big(c);
    for (uint64_t i = 0; i < all; i++) if (!isnan(v[i]) && !isnan(t[i])) q[m++] = (XfPoint){t[i], v[i]};
    if (m < 2) return x_no(c, VU_E_DATA, "a forecast needs more points");
    qsort(q, (size_t)m, sizeof *q, xf_early);
    for (uint64_t i = 0, z; i < m; i = z) {                           /* one value for every time */
        double s = 0, lo = q[i].y, hi = lo; for (z = i; z < m && q[z].t == q[i].t; z++) { w[z - i] = q[z].y; s += q[z].y; if (q[z].y < lo) lo = q[z].y; if (q[z].y > hi) hi = q[z].y; }
        const uint64_t many = z - i; const int j = (int)join; if (j == 5) qsort(w, (size_t)many, 8, xs_up);
        q[k++] = (XfPoint){q[i].t, j == 1 ? s / (double)many : j < 4 ? (double)many : j == 4 ? hi : j == 5 ? (w[(many - 1) / 2] + w[many / 2]) / 2 : j == 6 ? lo : s};
    }
    if ((m = k) < 2) return x_no(c, VU_E_DATA, "a forecast needs more than one time");
    { int day = 0, d0, same = q[0].t > 60 && q[m - 1].t < 2958466; (void)xf_month(q[0].t, &d0); double wide = 1e9; for (uint64_t i = 0; i < m && same; i++) { (void)xf_month(q[i].t, &day); same = day == d0 && q[i].t == floor(q[i].t); if (i && q[i].t - q[i - 1].t < wide) wide = q[i].t - q[i - 1].t; }      /* the same day of every month, quarter or year: months are counted, not days */
      if (same && wide >= 28) { for (uint64_t i = 0; i < m; i++) q[i].t = xf_month(q[i].t, &day); const double b = xf_month(target, &day), z = floor(target), len = how <= XF_CONFINT ? 30.4375 : 1; target = b + (day - d0 + (target - z)) / len; } }
    double step = INFINITY; for (uint64_t i = 1; i < m; i++) if (q[i].t - q[i - 1].t < step) step = q[i].t - q[i - 1].t;
    if (how == XF_STAT && (int)p == 8) return xl_give(c, step, o);
    const double span = (q[m - 1].t - q[0].t) / step; if (span > 1e8) return x_no(c, VU_E_LIMIT, "the times lie too far apart for their smallest step");
    const uint64_t len = (uint64_t)llround(span) + 1; if ((double)(len - m) > 0.3 * (double)len) return x_no(c, VU_E_DATA, "too many times are missing for a constant step");
    double *y = (double *)xm_get(c->mem, (len + 1) * 8); if (!y) return x_big(c);
    for (uint64_t i = 0, last = 0; i < m; i++) { const double at = (q[i].t - q[0].t) / step; const uint64_t z = (uint64_t)llround(at); if (fabs(at - (double)z) > 0.02 || (i && z <= last)) return x_no(c, VU_E_DATA, "the times have no constant step"); y[z] = q[i].y; for (uint64_t g = last + 1; i && g < z; g++) y[g] = fill != 0 ? q[i - 1].y + (q[i].y - q[i - 1].y) * (double)(g - last) / (double)(z - last) : 0; last = z; }
    uint64_t cycle = season == 1 ? xf_season(c, y, len) : season < 2 ? 1 : (uint64_t)season;
    if (how == XF_SEASON) return xl_give(c, (double)cycle, o);
    if (cycle * 2 > len) { if (season > 1) return x_no(c, VU_E_DATA, "there are not two whole seasons"); cycle = 1; }
    e.y = y; e.n = len; e.m = cycle; double best[3] = {0, 0, 0}; if (!(e.s = (double *)xm_get(c->mem, (cycle + 1) * 8)) || !(e.e = (double *)xm_get(c->mem, (len + 1) * 8))) return x_big(c);
    { double *keep = e.e; e.e = NULL; xf_ets_best(&e, best); e.e = keep; (void)xf_ets_run(&e, best); }
    double mae = 0, sm = 0, naive = 0; for (uint64_t i = 0; i < len; i++) { const double g = y[i] - e.e[i]; mae += fabs(e.e[i]); if (fabs(y[i]) + fabs(g) > 0) sm += fabs(e.e[i]) / ((fabs(y[i]) + fabs(g)) / 2); if (i >= cycle) naive += fabs(y[i] - y[i - cycle]); }
    mae /= (double)len; const double rmse = sqrt(e.sse / (double)len);
    if (how == XF_STAT) { switch ((int)p) { case 1: return xl_give(c, best[0], o); case 2: return xl_give(c, best[1], o); case 3: return xl_give(c, best[2], o); case 4: return naive > 0 ? xl_give(c, mae / (naive / (double)(len - cycle)), o) : x_no(c, VU_E_DATA, "the values never change"); case 5: return xl_give(c, sm / (double)len, o); case 6: return xl_give(c, mae, o); default: return xl_give(c, rmse, o); } }
    const double h = (target - q[0].t) / step - (double)(len - 1); if (h < -(double)(len - 1) || h > 1e7) return x_no(c, VU_E_DATA, "the time to forecast lies before the first one or too far ahead");
    if (how == XF_CONFINT) {
        const double steps = h < 1 ? 1 : h; double s = 1; for (uint64_t j = 1; (double)j < steps; j++) { const double z = best[0] * (1 + (double)j * best[1]) + (cycle > 1 && j % cycle == 0 ? best[2] * (1 - best[0]) : 0), part = steps - (double)j < 1 ? steps - (double)j : 1; s += z * z * part; }
        return xl_give(c, -xs_norm_inv((1 - p) / 2) * rmse * sqrt(s), o);
    }
    const double lo = floor(h), part = h - lo; double r[2];
    for (int z = 0; z < 2; z++) { const double at = lo + z; if (at <= 0) { const uint64_t i = (uint64_t)((double)(len - 1) + at); r[z] = y[i] - e.e[i]; if (at == 0 && part == 0) r[z] = y[i]; } else r[z] = e.level + e.trend * at + (cycle > 1 ? e.s[(uint64_t)((double)(len - 1) + at) % cycle] : 0); }
    return xl_give(c, part > 1e-9 ? r[0] + (r[1] - r[0]) * part : r[0], o);
}

/* ---- EUROCONVERT(number, from, to, all digits, digits of the euro between): the fixed rates of the currencies that the euro took the place of */
static int xf_euro(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    static const struct { char s[4]; double f; int digits; } e[] = {{"EUR", 1, 2}, {"BEF", 40.3399, 0}, {"LUF", 40.3399, 0}, {"DEM", 1.95583, 2}, {"ESP", 166.386, 0}, {"FRF", 6.55957, 2}, {"IEP", 0.787564, 2}, {"ITL", 1936.27, 0}, {"NLG", 2.20371, 2}, {"ATS", 13.7603, 2}, {"PTE", 200.482, 0}, {"FIM", 5.94573, 2}, {"GRD", 340.75, 0}, {"SIT", 239.64, 2}, {"CYP", 0.585274, 2}, {"MTL", 0.4293, 2}, {"SKK", 30.126, 2}, {"EEK", 15.6466, 2}, {"LVL", 0.702804, 2}, {"LTL", 3.4528, 2}, {"HRK", 7.5345, 2}};
    double v, g = 0; int full = 0, z[2] = {-1, -1}; XVal t; (void)how; if (xl_float(c, a, &v)) return -1;
    for (int q = 0; q < 2; q++) { if (xl_plain(c, &a[q + 1], &t)) return -1; for (int k = 0; k < (int)(sizeof e / sizeof *e); k++) if (t.n == 3 && !strncasecmp((const char *)t.v.p, e[k].s, 3)) z[q] = k; if (z[q] < 0) return x_no(c, VU_E_DATA, "this currency has no fixed rate to the euro"); }
    if ((n > 3 && a[3].t != XV_NULL && xa_yes(c, &a[3], &full)) || (n > 4 && xa_num(c, &a[4], 0, &g))) return -1;
    if (n > 4 && a[4].t != XV_NULL && g < 3) return x_no(c, VU_E_DATA, "the euro between is kept with 3 digits or more");
    if (z[0] == z[1]) return xl_give(c, v, o);
    double r = v / e[z[0]].f; if (g >= 3 && g <= 15 && r != 0) { const double u = pow(10, floor(g) - 1 - floor(log10(fabs(r)))); r = round(r * u) / u; }
    r *= e[z[1]].f; if (!full) { const double u = pow(10, e[z[1]].digits); r = xl_cut(r * u + (r < 0 ? -0.5 : 0.5)); r = trunc(r) / u; }
    return xl_give(c, r, o);
}

#define X_FIT_FNS \
    {"xl_linest", 1, 4, 1, XF_LINEST, xf_fit}, {"xl_logest", 1, 4, 1, XF_LOGEST, xf_fit}, {"xl_trends", 1, 4, 1, XF_TREND, xf_fit}, {"xl_growths", 1, 4, 1, XF_GROWTH, xf_fit}, \
    {"xl_ets", 7, 7, 1, XF_ETS, xf_ets}, {"xl_ets_confint", 7, 7, 1, XF_CONFINT, xf_ets}, {"xl_ets_season", 7, 7, 1, XF_SEASON, xf_ets}, {"xl_ets_stat", 7, 7, 1, XF_STAT, xf_ets}, {"xl_euro", 3, 5, 1, 0, xf_euro},
#endif
