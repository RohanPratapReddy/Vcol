/* vision.c: looking into pictures: thresholds, edges, noise, forms, borders, corners, lines, likeness; colours and drawing. exec.c includes it behind tags.c.
 * Written from the formulas in .dmp/design/media-math.md, which names the papers. A place is "on" when it is not 0. Coordinates are x, y from the left upper corner, from 0. */
#ifndef VCOL_EXEC_H
typedef int vdb_vision_part_of_vcol_c;
#else

static const int xvi_dx[8] = {1, 1, 0, -1, -1, -1, 0, 1}, xvi_dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};      /* right, then clockwise */
static int xvi_one(XCtx *c, const XVal *a, XGim *g) { return xg_picture(c, a, g) ? -1 : g->film ? x_no(c, VU_E_DATA, "one picture was expected, this is a film") : 0; }
/* the brightness of every place, 0 .. 255 */
static int xvi_light(XCtx *c, const XGim *g, XGim *y) { if (xi_grey_of(c, g, y)) return -1; const double by = 255 / g->top; const uint64_t n = (uint64_t)g->frames * g->w * g->h; for (uint64_t k = 0; k < n; k++) y->v[k] *= by; y->top = 255; return 0; }
static int xvi_plane(XCtx *c, const XGim *g, XGim *r) { if (xg_new(c, g, g->w, g->h, 1, g->frames, r)) return -1; r->flat = 1; return 0; }      /* empty, one channel */
static int xvi_table(XCtx *c, double *v, uint32_t h, uint32_t w, XVal *o) { XTen t = {0}; t.nd = 2; t.shape[0] = h; t.shape[1] = w; t.n = (uint64_t)h * w; t.v = v; return xq_out(c, &t, o); }
static uint8_t *xvi_on(XCtx *c, const XGim *g, uint32_t f) { const uint64_t n = (uint64_t)g->w * g->h; uint8_t *m = (uint8_t *)xm_get(c->mem, n + 1); if (!m) { x_big(c); return NULL; } for (uint64_t k = 0; k < n; k++) m[k] = xi_grey(g, xi_at(g, f, 0, 0) + k * g->ch) != 0; return m; }
static int xvi_mean(XCtx *c, const XGim *g, uint32_t r, XGim *o) { double *k = xla_room(c, 2 * (uint64_t)r + 1); if (!k) return -1; for (uint32_t q = 0; q <= 2 * r; q++) k[q] = 1.0 / (2 * r + 1); return xi_lines(c, g, k, r, k, r, o); }
/* a colour: one number, or as many as there are channels; r g b also for pictures with a fourth channel */
static int xvi_colour(XCtx *c, const XVal *a, uint32_t n, uint32_t k, const XGim *g, double other, double d[4]) {
    for (int q = 0; q < 4; q++) d[q] = other;
    if (g->ch == 4 || g->ch == 2) d[g->ch - 1] = g->top;
    if (k >= n || a[k].t == XV_NULL) return 0;
    XTen t = {0}; if (xq_real(c, &a[k], &t)) return -1;
    if (t.n != 1 && t.n != g->ch && t.n != xi_colours(g)) return x_no(c, VU_E_DATA, "a colour is one number, or one for every channel (%u)", g->ch);
    if (t.n == 1) { for (uint32_t q = 0; q < xi_colours(g); q++) d[q] = t.v[0]; } else memcpy(d, t.v, (size_t)t.n * 8);
    return 0;
}

/* ---------------------------------------------------------------- thresholds */

enum { XVI_OTSU, XVI_LI, XVI_YEN, XVI_TRIANGLE, XVI_ISODATA, XVI_ENTROPY, XVI_MEAN };
/* the last brightness that counts as dark, of a histogram of 256 */
static double xvi_cut(const double *h, int way) {
    double all = 0, sum = 0, t; int lo = 0, hi = 255, top = 0; for (int k = 0; k < 256; k++) { all += h[k]; sum += k * h[k]; if (h[k] > h[top]) top = k; }
    while (lo < 255 && !h[lo]) lo++;
    while (hi > lo && !h[hi]) hi--;
    if (way == XVI_OTSU) return xi_otsu(h, 256);
    if (way == XVI_MEAN || lo == hi) return floor(sum / all);
    if (way == XVI_LI || way == XVI_ISODATA) {
        t = sum / all;
        for (int turn = 0; turn < 1000; turn++) {
            double n0 = 0, s0 = 0; for (int k = 0; k <= (int)t; k++) { n0 += h[k]; s0 += (k - lo) * h[k]; }
            const double n1 = all - n0, s1 = sum - lo * all - s0; if (n0 <= 0 || n1 <= 0) break;
            const double m0 = s0 / n0, m1 = s1 / n1, next = lo + (way == XVI_ISODATA ? (m0 + m1) / 2 : m0 <= 0 ? t - lo : (m1 - m0) / (log(m1) - log(m0))); if (fabs(next - t) < 0.01) break;
            t = next;
        }
        return floor(t);
    }
    if (way == XVI_TRIANGLE) {                                       /* the line goes from the peak to the end that is farther away */
        const int left = top - lo > hi - top, end = left ? lo : hi; const double dx = end - top, dy = h[end] - h[top]; double best = -1; int at = top;
        for (int k = top; k != end; k += left ? -1 : 1) { const double d = fabs(dy * (k - top) - dx * (h[k] - h[top])); if (d > best) { best = d; at = k; } }
        return left ? at : at - 1 < 0 ? 0 : at - 1;
    }
    double best = -INFINITY, p = 0, q = 0, q1 = 0, e = 0, e1 = 0; int at = lo;
    for (int k = 0; k < 256; k++) { const double x = h[k] / all; q1 += x * x; if (x > 0) e1 -= x * log(x); }
    for (int k = lo; k < hi; k++) {
        const double x = h[k] / all; double s; p += x; q += x * x; if (x > 0) e -= x * log(x);
        if (p <= 0 || p >= 1) continue;
        if (way == XVI_YEN) s = -log(q * (q1 - q)) + 2 * log(p * (1 - p)); else s = e / p + log(p) + (e1 - e) / (1 - p) + log(1 - p);
        if (s > best) { best = s; at = k; }
    }
    return at;
}
enum { XVI_LEVEL, XVI_AUTO, XVI_ADAPTIVE, XVI_NIBLACK, XVI_SAUVOLA, XVI_HYSTERESIS };
static int xvi_threshold(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, y = {0}, r = {0}, m = {0}, s = {0}; int way = 0; int64_t size = 0; double k = 0, lo, hi; XEA_NULL(o)
    if (xg_picture(c, a, &g) || xvi_light(c, &g, &y)) return -1;
    const uint64_t N = (uint64_t)g.w * g.h;
    if (how == XVI_LEVEL || how == XVI_AUTO) {
        if (xea_word(c, a, n, 1, " otsu li yen triangle isodata entropy mean ", XVI_OTSU, &way)) return -1;
        if (how == XVI_AUTO && xvi_plane(c, &g, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) {
            double h[256] = {0}; const double *v = xi_at(&y, f, 0, 0); for (uint64_t q = 0; q < N; q++) { const double z = nearbyint(v[q]); h[z < 0 ? 0 : z > 255 ? 255 : (int)z]++; }
            const double t = xvi_cut(h, way); if (how == XVI_LEVEL) return xl_give(c, t, o);
            double *d = xi_at(&r, f, 0, 0); for (uint64_t q = 0; q < N; q++) d[q] = nearbyint(v[q]) > t ? g.top : 0;
        }
        return xg_give(c, &r, o);
    }
    if (xvi_plane(c, &g, &r)) return -1;
    if (how == XVI_HYSTERESIS) {                                     /* above high, and what is above low and hangs together with it */
        if (xl_float(c, &a[1], &lo) || xl_float(c, &a[2], &hi)) return -1;
        uint32_t *st = (uint32_t *)xm_get(c->mem, N * 4 + 4); if (!st) return x_big(c);
        for (uint32_t f = 0; f < g.frames; f++) {
            const double *v = xi_at(&y, f, 0, 0); double *d = xi_at(&r, f, 0, 0); uint64_t many = 0;
            for (uint64_t q = 0; q < N; q++) if (v[q] > hi && d[q] == 0) {
                d[q] = g.top; st[many++] = (uint32_t)q;
                while (many) { const uint32_t p = st[--many]; for (int e = 0; e < 8; e++) { const int64_t i = (int64_t)(p / g.w) + xvi_dy[e], j = (int64_t)(p % g.w) + xvi_dx[e]; if (i < 0 || j < 0 || i >= g.h || j >= g.w) continue; const uint64_t z = (uint64_t)i * g.w + (uint64_t)j; if (d[z] == 0 && v[z] > lo) { d[z] = g.top; st[many++] = (uint32_t)z; } } }
            }
        }
        return xg_give(c, &r, o);
    }
    if (xea_whole(c, a, n, 1, 15, 3, 4095, &size) || xea_num(c, a, n, 2, how == XVI_ADAPTIVE ? 2 : how == XVI_NIBLACK ? -0.2 : 0.2, &k)) return -1;
    if (how == XVI_ADAPTIVE && xea_word(c, a, n, 3, " mean gaussian ", 0, &way)) return -1;
    const uint32_t R = (uint32_t)size / 2;
    if (way ? xi_bell(c, &y, 0.3 * (R - 1.0) + 0.8, R, &m) : xvi_mean(c, &y, R, &m)) return -1;
    if (how != XVI_ADAPTIVE) { XGim z = {0}; if (xvi_plane(c, &y, &z)) return -1; for (uint64_t q = 0; q < N * g.frames; q++) z.v[q] = y.v[q] * y.v[q]; if (xvi_mean(c, &z, R, &s)) return -1; }
    for (uint64_t q = 0; q < N * g.frames; q++) {
        double t = m.v[q] - k; if (how != XVI_ADAPTIVE) { const double sd = sqrt(fmax(0, s.v[q] - m.v[q] * m.v[q])); t = how == XVI_NIBLACK ? m.v[q] + k * sd : m.v[q] * (1 + k * (sd / 128 - 1)); }
        r.v[q] = y.v[q] > t ? g.top : 0;
    }
    return xg_give(c, &r, o);
}

/* ---------------------------------------------------------------- filters */

enum { XVI_SCHARR, XVI_PREWITT, XVI_ROBERTS, XVI_GABOR, XVI_DOG, XVI_LOG, XVI_RANK, XVI_GRADIENT, XVI_TOPHAT, XVI_BLACKHAT, XVI_DIFFUSE, XVI_TV, XVI_WIENER, XVI_LOCALH, XVI_EMBOSS };
static int xvi_filter(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, y = {0}, r = {0}, p = {0}, q = {0}; double u, v, w; int64_t i, j; XEA_NULL(o)
    if (xg_picture(c, a, &g)) return -1;
    const uint32_t ch = xi_colours(&g); const uint64_t N = (uint64_t)g.w * g.h, all = N * g.frames, A = all * g.ch;
    switch (how) {
    case XVI_SCHARR: case XVI_PREWITT: case XVI_ROBERTS:
        if (xi_grey_of(c, &g, &y) || xvi_plane(c, &g, &r)) return -1;
        u = how == XVI_SCHARR ? 3.0 / 16 : 1.0 / 3; v = how == XVI_SCHARR ? 10.0 / 16 : 1.0 / 3;
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t s = 0; s < g.h; s++) for (int64_t t = 0; t < g.w; t++) {
            const double *d[3]; const int64_t l = xi_mirror(t - 1, g.w), e = xi_mirror(t + 1, g.w); double x, z; for (int k = 0; k < 3; k++) d[k] = xi_at(&y, f, xi_mirror(s + k - 1, g.h), 0);
            if (how == XVI_ROBERTS) { x = d[1][t] - d[2][e]; z = d[1][e] - d[2][t]; }
            else { x = u * (d[0][e] - d[0][l]) + v * (d[1][e] - d[1][l]) + u * (d[2][e] - d[2][l]); z = u * (d[2][l] - d[0][l]) + v * (d[2][t] - d[0][t]) + u * (d[2][e] - d[0][e]); }
            *xi_at(&r, f, s, t) = sqrt((x * x + z * z) / 2);
        }
        return xg_give(c, &r, o);
    case XVI_GABOR: {                                                /* wavelength, angle in degrees, sigma, how round: how strong this pattern is, whatever its phase */
        double round; if (xl_float(c, &a[1], &w) || xea_num(c, a, n, 2, 0, &u) || xea_num(c, a, n, 3, 0.56 * w, &v) || xea_num(c, a, n, 4, 0.5, &round)) return -1;
        if (!(w >= 2 && v > 0 && round > 0) || 3 * v * fmax(1, 1 / round) > 64) return x_no(c, VU_E_DATA, "a wavelength from 2 places, and a sigma that fits into 64 places");
        const int R = (int)ceil(3 * v * fmax(1, 1 / round)); const uint32_t S = 2 * (uint32_t)R + 1; double *k = xla_room(c, 2 * (uint64_t)S * S), *z = k + (uint64_t)S * S, sum = 0, mean = 0; if (!k) return -1;
        u *= XEA_PI / 180;
        for (uint32_t s = 0; s < S; s++) for (uint32_t t = 0; t < S; t++) { const double x = (double)t - R, l = (double)s - R, x1 = x * cos(u) + l * sin(u), y1 = l * cos(u) - x * sin(u), e = exp(-(x1 * x1 + round * round * y1 * y1) / (2 * v * v)); k[(uint64_t)s * S + t] = e * cos(2 * XEA_PI * x1 / w); z[(uint64_t)s * S + t] = e * sin(2 * XEA_PI * x1 / w); sum += e; mean += k[(uint64_t)s * S + t]; }
        for (uint32_t s = 0; s < S * S; s++) { k[s] = (k[s] - mean / (S * S)) * 2 / sum; z[s] *= 2 / sum; }      /* an even brightness gives 0, a wave the half of its height */
        if (xi_grey_of(c, &g, &y) || xi_matrix(c, &y, k, S, S, &p) || xi_matrix(c, &y, z, S, S, &q)) return -1;
        for (uint64_t s = 0; s < all; s++) p.v[s] = hypot(p.v[s], q.v[s]);
        return xg_give(c, &p, o);
    }
    case XVI_DOG: case XVI_LOG:
        if (xl_float(c, &a[1], &u) || xea_num(c, a, n, 2, 1.6 * u, &v)) return -1;
        if (how == XVI_LOG) { v = u * 1.01; u *= 0.99; }             /* the Laplacian of a Gauss is its change with sigma: s^2 L = s dG/ds */
        if (!(u > 0 && v > 0 && u <= 200 && v <= 200)) return x_no(c, VU_E_DATA, "a sigma lies above 0 and up to 200");
        if (xi_grey_of(c, &g, &y) || xi_bell(c, &y, u, (uint32_t)ceil(4 * u), &p) || xi_bell(c, &y, v, (uint32_t)ceil(4 * v), &q)) return -1;
        w = how == XVI_LOG ? (u + v) / 2 / (v - u) : 1;
        for (uint64_t s = 0; s < all; s++) p.v[s] = fabs(p.v[s] - q.v[s]) * w;
        return xg_give(c, &p, o);
    case XVI_GRADIENT: case XVI_TOPHAT: case XVI_BLACKHAT:
        if (xea_whole(c, a, n, 1, 3, 2, 1023, &i)) return -1;
        if (how == XVI_GRADIENT) { if (xi_reachs(c, &g, (uint32_t)i, 0, &p) || xi_reachs(c, &g, (uint32_t)i, 1, &q)) return -1; }
        else { if (xi_reachs(c, &g, (uint32_t)i, how == XVI_TOPHAT, &y) || xi_reachs(c, &y, (uint32_t)i, how != XVI_TOPHAT, &p)) return -1; q = g; if (how == XVI_TOPHAT) { q = p; p = g; } }
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        r.flat = g.flat; for (uint64_t s = 0; s < A; s++) r.v[s] = ch != g.ch && s % g.ch == ch ? g.v[s] : p.v[s] - q.v[s];
        return xg_give(c, &r, o);
    case XVI_EMBOSS: { static const double k[9] = {-2, -1, 0, -1, 1, 1, 0, 1, 2}; if (xi_matrix(c, &g, k, 3, 3, &r)) return -1; for (uint64_t s = 0; ch != g.ch && s < all; s++) r.v[s * g.ch + ch] = g.v[s * g.ch + ch]; return xg_give(c, &r, o); }
    case XVI_RANK: {                                                 /* the number at a share q of the window, sorted */
        if (xq_int(c, &a[1], 1, 63, &i) || xea_num(c, a, n, 2, 0.5, &u)) return -1;
        if (!(u >= 0 && u <= 1)) return x_no(c, VU_E_DATA, "a share from 0 to 1 was expected");
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        r.flat = g.flat; double box[63 * 63];
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t s = 0; s < g.h; s++) for (int64_t t = 0; t < g.w; t++) for (uint32_t k = 0; k < g.ch; k++) { uint32_t m = 0; for (int64_t e = 0; e < i; e++) for (int64_t l = 0; l < i; l++) box[m++] = xi_at(&g, f, xi_mirror(s + e - i / 2, g.h), xi_mirror(t + l - i / 2, g.w))[k]; qsort(box, m, 8, xs_up); xi_at(&r, f, s, t)[k] = box[(uint32_t)(u * (m - 1) + 0.5)]; }
        return xg_give(c, &r, o);
    }
    case XVI_DIFFUSE: {                                              /* turns, how large a step is an edge (in brightness 0 .. 255) */
        if (xea_whole(c, a, n, 1, 10, 1, 1000, &i) || xea_num(c, a, n, 2, 20, &u)) return -1;
        if (!(u > 0)) return x_no(c, VU_E_DATA, "the step of an edge is above 0");
        if (xg_new(c, &g, g.w, g.h, g.ch, 1, &p)) return -1;
        u *= g.top / 255;
        for (uint32_t f = 0; f < g.frames; f++) for (j = 0; j < i; j++) {
            memcpy(p.v, xi_at(&g, f, 0, 0), (size_t)(N * g.ch) * 8);
            for (int64_t s = 0; s < g.h; s++) for (int64_t t = 0; t < g.w; t++) for (uint32_t k = 0; k < ch; k++) { const double z = xi_at(&p, 0, s, t)[k]; double sum = 0; for (int e = 0; e < 8; e += 2) { const int64_t y1 = s + xvi_dy[e], x1 = t + xvi_dx[e]; if (y1 < 0 || x1 < 0 || y1 >= g.h || x1 >= g.w) continue; const double d = xi_at(&p, 0, y1, x1)[k] - z; sum += d * exp(-d * d / (u * u)); } xi_at(&g, f, s, t)[k] = z + 0.2 * sum; }
        }
        return xg_give(c, &g, o);
    }
    case XVI_TV: {                                                   /* weight (for brightness 0 .. 1), turns: as few steps as possible (Chambolle) */
        if (xea_num(c, a, n, 1, 0.1, &u) || xea_whole(c, a, n, 2, 100, 1, 2000, &i)) return -1;
        if (!(u > 0)) return x_no(c, VU_E_DATA, "the weight is above 0");
        double *px = xla_room(c, 3 * N), *py = px + N, *out = py + N; if (!px) return -1;
        const uint32_t W = g.w, H = g.h;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t k = 0; k < ch; k++) {
            double *in = xi_at(&g, f, 0, 0) + k; memset(px, 0, (size_t)N * 16);
            for (int64_t turn = 0; turn <= i; turn++) {
                for (uint32_t s = 0; s < H; s++) for (uint32_t t = 0; t < W; t++) { const uint64_t at = (uint64_t)s * W + t; out[at] = in[at * g.ch] / g.top - px[at] - py[at] + (t ? px[at - 1] : 0) + (s ? py[at - W] : 0); }
                if (turn == i) break;
                for (uint32_t s = 0; s < H; s++) for (uint32_t t = 0; t < W; t++) { const uint64_t at = (uint64_t)s * W + t; const double x = t + 1 < W ? out[at + 1] - out[at] : 0, z = s + 1 < H ? out[at + W] - out[at] : 0, m = 1 + 0.25 / u * sqrt(x * x + z * z); px[at] = (px[at] - 0.25 * x) / m; py[at] = (py[at] - 0.25 * z) / m; }
            }
            for (uint64_t at = 0; at < N; at++) in[at * g.ch] = out[at] * g.top;
        }
        return xg_give(c, &g, o);
    }
    case XVI_WIENER: {                                               /* mean and variance around every place */
        if (xea_whole(c, a, n, 1, 1, 1, 500, &i) || xea_num(c, a, n, 2, -1, &u)) return -1;
        XGim m = {0}, s = {0}; if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &y)) return -1;
        for (uint64_t k = 0; k < A; k++) y.v[k] = g.v[k] * g.v[k];
        if (xvi_mean(c, &g, (uint32_t)i, &m) || xvi_mean(c, &y, (uint32_t)i, &s)) return -1;
        for (uint64_t k = 0; k < A; k++) s.v[k] = fmax(0, s.v[k] - m.v[k] * m.v[k]);
        double noise[4] = {0};                                       /* if it is not known: the mean of all variances */
        for (uint64_t k = 0; k < A; k++) noise[k % g.ch] += s.v[k] / (double)all;
        for (uint32_t k = 0; k < ch; k++) if (u >= 0) noise[k] = u * g.top / 255 * (u * g.top / 255);
        for (uint64_t k = 0; k < A; k++) { const uint32_t z = (uint32_t)(k % g.ch); if (z >= ch) continue; const double t = fmax(s.v[k], noise[z]); g.v[k] = m.v[k] + (t > 0 ? fmax(0, s.v[k] - noise[z]) / t : 0) * (g.v[k] - m.v[k]); }
        return xg_give(c, &g, o);
    }
    case XVI_LOCALH: default: {                                      /* how mixed the brightnesses around a place are, in bits: 0 .. 8 */
        if (xea_whole(c, a, n, 1, 9, 3, 255, &i) || xvi_light(c, &g, &y)) return -1;
        const int64_t R = i / 2; const uint32_t S = (uint32_t)(2 * R + 1) * (uint32_t)(2 * R + 1); double *plog = xla_room(c, (uint64_t)S + 1), *out = xla_room(c, N); if (!plog || !out) return -1;
        if (g.film) return x_no(c, VU_E_DATA, "one picture was expected, this is a film");
        for (uint32_t k = 1; k <= S; k++) plog[k] = k * log2((double)k);
        for (int64_t s = 0; s < g.h; s++) {
            uint32_t h[256] = {0}; double e = 0;                     /* the window moves to the right: one column goes, one comes */
            for (int64_t t = -R; t < g.w; t++) for (int64_t l = -R; l <= R; l++) {
                const double *d = xi_at(&y, 0, xi_mirror(s + l, g.h), 0); const double z = nearbyint(d[xi_mirror(t + R, g.w)]); const int x = z < 0 ? 0 : z > 255 ? 255 : (int)z;
                if (t == -R && l == -R) { for (int64_t m = -R; m < R; m++) for (int64_t b = -R; b <= R; b++) { const double f = nearbyint(*xi_at(&y, 0, xi_mirror(s + b, g.h), xi_mirror(m, g.w))); const int b1 = f < 0 ? 0 : f > 255 ? 255 : (int)f; e -= plog[h[b1]]; e += plog[++h[b1]]; } t = -1; break; }      /* the first window but for its last column */
                e -= plog[h[x]]; e += plog[++h[x]];
                if (l == R) { out[(uint64_t)s * g.w + (uint64_t)t] = fmax(0, log2(S) - e / S); for (int64_t b = -R; b <= R; b++) { const double f = nearbyint(*xi_at(&y, 0, xi_mirror(s + b, g.h), xi_mirror(t - R, g.w))); const int b1 = f < 0 ? 0 : f > 255 ? 255 : (int)f; e -= plog[h[b1]]; e += plog[--h[b1]]; } }
            }
        }
        return xvi_table(c, out, g.h, g.w, o);
    }
    }
}

/* ---------------------------------------------------------------- forms */

/* numbers the places that hang together, by lines, from 1 -> how many */
static uint32_t xvi_label(const uint8_t *on, uint32_t w, uint32_t h, int eight, uint32_t *lab, uint32_t *st) {
    uint32_t many = 0; const uint64_t N = (uint64_t)w * h; memset(lab, 0, (size_t)N * 4);
    for (uint64_t k = 0; k < N; k++) {
        if (!on[k] || lab[k]) continue;
        uint64_t m = 0; lab[k] = ++many; st[m++] = (uint32_t)k;
        while (m) { const uint32_t p = st[--m]; for (int e = 0; e < 8; e += eight ? 1 : 2) { const int64_t i = (int64_t)(p / w) + xvi_dy[e], j = (int64_t)(p % w) + xvi_dx[e]; if (i < 0 || j < 0 || i >= h || j >= w) continue; const uint64_t z = (uint64_t)i * w + (uint64_t)j; if (on[z] && !lab[z]) { lab[z] = many; st[m++] = (uint32_t)z; } } }
    }
    return many;
}
/* once around a region from its first place (by lines): x, y pairs -> how many; room for cap. Moore's walk: always the next place clockwise behind the one we came from */
static uint64_t xvi_trace(const uint32_t *lab, uint32_t w, uint32_t h, uint32_t which, uint32_t x0, uint32_t y0, double *pts, uint64_t cap, double *len) {
    static const uint8_t turn[8] = {6, 6, 0, 0, 2, 2, 4, 4}; int64_t x = x0, y = y0; int back = 4, first = -1; uint64_t m = 0; *len = 0;
    for (uint64_t steps = 0; steps < 8 * (uint64_t)w * h + 8; steps++) {
        int d = -1; for (int i = 1; i <= 8 && d < 0; i++) { const int e = (back + i) & 7; const int64_t u = x + xvi_dx[e], v = y + xvi_dy[e]; if (u >= 0 && v >= 0 && u < w && v < h && lab[(uint64_t)v * w + (uint64_t)u] == which) d = e; }
        if (x == x0 && y == y0 && d == first && m) break;
        if (m < cap) { pts[2 * m] = (double)x; pts[2 * m + 1] = (double)y; }
        m++;
        if (d < 0) break;                                            /* a single place */
        if (first < 0) first = d;
        x += xvi_dx[d]; y += xvi_dy[d]; back = turn[d]; *len += d & 1 ? sqrt(2) : 1;
    }
    return m;
}
/* squared distance to the next 0 of f along a line: the lowest of the parabolas standing on every place */
static void xvi_parabolas(const double *f, uint32_t n, double *d, uint32_t *v, double *z) {
    uint32_t k = 0; v[0] = 0; z[0] = -INFINITY; z[1] = INFINITY;
    for (uint32_t q = 1; q < n; q++) {
        double s = (f[q] + (double)q * q - (f[v[k]] + (double)v[k] * v[k])) / (2.0 * q - 2.0 * v[k]);
        while (s <= z[k]) { k--; s = (f[q] + (double)q * q - (f[v[k]] + (double)v[k] * v[k])) / (2.0 * q - 2.0 * v[k]); }
        v[++k] = q; z[k] = s; z[k + 1] = INFINITY;
    }
    k = 0; for (uint32_t q = 0; q < n; q++) { while (z[k + 1] < q) k++; const double x = (double)q - v[k]; d[q] = x * x + f[v[k]]; }
}
static int xvi_distance(XCtx *c, const uint8_t *on, uint32_t w, uint32_t h, double *d) {      /* for places that are on: how far to the next that is not */
    const uint32_t m = w > h ? w : h; double *t = xla_room(c, 3 * (uint64_t)m + 2), *u = t + m, *z = u + m; uint32_t *v = (uint32_t *)xm_get(c->mem, (uint64_t)m * 4 + 4); if (!t || !v) return c->code ? -1 : x_big(c);
    const double away = 1e12;
    for (uint64_t k = 0; k < (uint64_t)w * h; k++) d[k] = on[k] ? away : 0;
    for (uint32_t j = 0; j < w; j++) { for (uint32_t i = 0; i < h; i++) t[i] = d[(uint64_t)i * w + j]; xvi_parabolas(t, h, u, v, z); for (uint32_t i = 0; i < h; i++) d[(uint64_t)i * w + j] = u[i]; }
    for (uint32_t i = 0; i < h; i++) { memcpy(t, d + (uint64_t)i * w, (size_t)w * 8); xvi_parabolas(t, w, u, v, z); for (uint32_t j = 0; j < w; j++) d[(uint64_t)i * w + j] = u[j] >= away ? INFINITY : sqrt(u[j]); }
    return 0;
}
static void xvi_thin(uint8_t *on, uint32_t w, uint32_t h, uint8_t *gone) {      /* Zhang and Suen: two half turns until nothing falls away */
    for (int any = 1; any;) {
        any = 0;
        for (int half = 0; half < 2; half++) {
            memset(gone, 0, (size_t)w * h);
            for (int64_t i = 0; i < h; i++) for (int64_t j = 0; j < w; j++) {
                if (!on[(uint64_t)i * w + (uint64_t)j]) continue;
                int p[8], b = 0, t = 0;                              /* from above, clockwise */
                for (int e = 0; e < 8; e++) { const int64_t y = i + xvi_dy[(e + 6) & 7], x = j + xvi_dx[(e + 6) & 7]; p[e] = y >= 0 && x >= 0 && y < h && x < w && on[(uint64_t)y * w + (uint64_t)x]; b += p[e]; }
                for (int e = 0; e < 8; e++) t += !p[e] && p[(e + 1) & 7];
                if (b < 2 || b > 6 || t != 1) continue;
                if (half ? (p[0] && p[2] && p[6]) || (p[0] && p[4] && p[6]) : (p[0] && p[2] && p[4]) || (p[2] && p[4] && p[6])) continue;
                gone[(uint64_t)i * w + (uint64_t)j] = 1; any = 1;
            }
            for (uint64_t k = 0; k < (uint64_t)w * h; k++) if (gone[k]) on[k] = 0;
        }
    }
}
typedef struct { double v; uint64_t no; uint32_t at; } XviHeap;
static int xvi_less(const XviHeap *a, const XviHeap *b) { return a->v < b->v || (a->v == b->v && a->no < b->no); }
static void xvi_push(XviHeap *h, uint64_t *n, XviHeap x) { uint64_t k = (*n)++; while (k && xvi_less(&x, &h[(k - 1) / 2])) { h[k] = h[(k - 1) / 2]; k = (k - 1) / 2; } h[k] = x; }
static XviHeap xvi_pop(XviHeap *h, uint64_t *n) { const XviHeap top = h[0], x = h[--*n]; uint64_t k = 0; for (;;) { uint64_t e = 2 * k + 1; if (e >= *n) break; if (e + 1 < *n && xvi_less(&h[e + 1], &h[e])) e++; if (!xvi_less(&h[e], &x)) break; h[k] = h[e]; k = e; } h[k] = x; return top; }
/* moments of the places of weight v: m00, mean x, mean y, then central xx, xy, yy, xxx, xxy, xyy, yyy */
static void xvi_moments(const double *v, uint32_t w, uint32_t h, double m[10]) {
    memset(m, 0, 80); double sx = 0, sy = 0; for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) { const double z = v[(uint64_t)i * w + j]; m[0] += z; sx += z * j; sy += z * i; }
    if (!(m[0] > 0)) return;
    m[1] = sx / m[0]; m[2] = sy / m[0];
    for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) { const double z = v[(uint64_t)i * w + j], x = j - m[1], y = i - m[2]; if (z == 0) continue; m[3] += z * x * x; m[4] += z * x * y; m[5] += z * y * y; m[6] += z * x * x * x; m[7] += z * x * x * y; m[8] += z * x * y * y; m[9] += z * y * y * y; }
}
enum { XVI_LABEL, XVI_REGIONS, XVI_CONTOURS, XVI_DISTANCE, XVI_SKELETON, XVI_FILL, XVI_CLEAN, XVI_WATERSHED, XVI_SLIC, XVI_FLOOD, XVI_MOMENTS, XVI_INPAINT };
static int xvi_forms(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, y = {0}, r = {0}, m = {0}; int64_t i, j; double u, v; WJBuf b = {0}; XEA_NULL(o)
    if (xvi_one(c, a, &g)) return -1;
    const uint32_t W = g.w, H = g.h; const uint64_t N = (uint64_t)W * H; uint8_t *on = xvi_on(c, &g, 0); uint32_t *lab = (uint32_t *)xm_get(c->mem, N * 8 + 8), *st = lab + N; double *d = xla_room(c, N + 1); if (!on || !lab || !d) return c->code ? -1 : x_big(c);
    switch (how) {
    case XVI_LABEL: case XVI_REGIONS: case XVI_CONTOURS: {
        if (xea_whole(c, a, n, 1, 8, 4, 8, &i)) return -1;
        if (i != 4 && i != 8) return x_no(c, VU_E_DATA, "4 or 8 neighbours count");
        const uint32_t many = xvi_label(on, W, H, i == 8, lab, st);
        if (how == XVI_LABEL) { for (uint64_t k = 0; k < N; k++) d[k] = lab[k]; return xvi_table(c, d, H, W, o); }
        if (many > 1000000) return x_no(c, VU_E_LIMIT, "there are %u pieces: take the small ones out first", many);
        typedef struct { double n, x, y, xx, xy, yy, light; uint32_t x0, y0, x1, y1, fx, fy; } Reg; Reg *q = (Reg *)xm_get(c->mem, ((uint64_t)many + 1) * sizeof *q); if (!q) return x_big(c);
        memset(q, 0, ((size_t)many + 1) * sizeof *q);
        for (uint32_t s = 0; s < H; s++) for (uint32_t t = 0; t < W; t++) {
            const uint32_t l = lab[(uint64_t)s * W + t]; Reg *e = &q[l]; if (!l) continue;
            if (!e->n) { e->x0 = e->x1 = e->fx = t; e->y0 = e->fy = s; }
            e->y1 = s; if (t < e->x0) e->x0 = t;
            if (t > e->x1) e->x1 = t;
            e->n++; e->x += t; e->y += s; e->xx += (double)t * t; e->xy += (double)t * s; e->yy += (double)s * s; e->light += xi_grey(&g, xi_at(&g, 0, s, t));
        }
        if (xea_num(c, a, n, 2, 1, &u)) return -1;                   /* regions with fewer places are left out */
        double *pts = NULL; uint64_t cap = 0; int first = 1; vu_s(&b, "[");
        for (uint32_t k = 1; k <= many; k++) {
            const Reg *e = &q[k]; double len; if (e->n < u) continue;
            const uint64_t p = xvi_trace(lab, W, H, k, e->fx, e->fy, pts, how == XVI_CONTOURS ? cap : 0, &len);      /* counted; what does not fit is walked again */
            if (how == XVI_CONTOURS && p > cap) { free(pts); cap = p + p / 2; if (!(pts = (double *)malloc((size_t)cap * 16))) { free(b.p); return x_big(c); } (void)xvi_trace(lab, W, H, k, e->fx, e->fy, pts, cap, &len); }
            vu_s(&b, first ? "" : ","); first = 0;
            if (how == XVI_CONTOURS) { vu_s(&b, "["); for (uint64_t z = 0; z < p; z++) { vu_s(&b, z ? ",[" : "["); xta_float(&b, pts[2 * z]); vu_s(&b, ","); xta_float(&b, pts[2 * z + 1]); vu_s(&b, "]"); } vu_s(&b, "]"); continue; }
            const double cx = e->x / e->n, cy = e->y / e->n, xx = e->xx / e->n - cx * cx + 1.0 / 12, yy = e->yy / e->n - cy * cy + 1.0 / 12, xy = e->xy / e->n - cx * cy, half = sqrt((xx - yy) * (xx - yy) / 4 + xy * xy), l1 = (xx + yy) / 2 + half, l2 = fmax(0, (xx + yy) / 2 - half); const uint32_t bw = e->x1 - e->x0 + 1, bh = e->y1 - e->y0 + 1;
            vu_s(&b, "{"); xta_num(&b, "label", k); xta_num(&b, "area", e->n); xta_num(&b, "x", e->x0); xta_num(&b, "y", e->y0); xta_num(&b, "width", bw); xta_num(&b, "height", bh); xta_num(&b, "center_x", cx); xta_num(&b, "center_y", cy); xta_num(&b, "major_axis", 4 * sqrt(l1)); xta_num(&b, "minor_axis", 4 * sqrt(l2));
            xta_num(&b, "eccentricity", l1 > 0 ? sqrt(1 - l2 / l1) : 0); xta_num(&b, "angle", 0.5 * atan2(2 * xy, xx - yy) * 180 / XEA_PI); xta_num(&b, "perimeter", len); xta_num(&b, "extent", e->n / ((double)bw * bh)); xta_num(&b, "roundness", len > 0 ? fmin(1, 4 * XEA_PI * e->n / (len * len)) : 1); xta_num(&b, "mean", e->light / e->n); vu_s(&b, "}");
        }
        free(pts); vu_s(&b, "]"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XVI_DISTANCE: if (xvi_distance(c, on, W, H, d)) return -1; return xvi_table(c, d, H, W, o);
    case XVI_SKELETON: case XVI_FILL: case XVI_CLEAN: {
        if (how == XVI_SKELETON) xvi_thin(on, W, H, (uint8_t *)lab);
        else {                                                       /* pieces of the background that do not reach the border; pieces that are too small */
            if (xea_num(c, a, n, 1, how == XVI_FILL ? INFINITY : 64, &u)) return -1;
            if (how == XVI_FILL) for (uint64_t k = 0; k < N; k++) on[k] = !on[k];
            const uint32_t many = xvi_label(on, W, H, how == XVI_CLEAN, lab, st); double *size = xla_room(c, (uint64_t)many + 1); if (!size) return -1;
            for (uint64_t k = 0; k < N; k++) size[lab[k]]++;
            if (how == XVI_FILL) { for (uint32_t s = 0; s < H; s++) size[lab[(uint64_t)s * W]] = size[lab[(uint64_t)s * W + W - 1]] = INFINITY; for (uint32_t t = 0; t < W; t++) size[lab[t]] = size[lab[N - 1 - t]] = INFINITY; }
            for (uint64_t k = 0; k < N; k++) { const int keep = on[k] && (how == XVI_FILL ? isinf(size[lab[k]]) || size[lab[k]] > u : size[lab[k]] >= u); on[k] = (uint8_t)(how == XVI_FILL ? !keep : keep); }
        }
        if (xvi_plane(c, &g, &r)) return -1;
        for (uint64_t k = 0; k < N; k++) r.v[k] = on[k] ? g.top : 0;
        return xg_give(c, &r, o);
    }
    case XVI_WATERSHED: {                                            /* marks (numbers above 0, as large as the picture): each grows, low places first. Without marks: pieces of what is on, parted where they are narrow */
        uint64_t heap = 0, no = 0; XviHeap *h = (XviHeap *)xm_get(c->mem, (N + 1) * sizeof *h); if (!h) return x_big(c);
        const int own = n < 2 || a[1].t == XV_NULL; memset(lab, 0, (size_t)N * 4);
        if (own) {
            if (xvi_distance(c, on, W, H, d)) return -1;
            uint8_t *top = (uint8_t *)xm_get(c->mem, N + 1); if (!top) return x_big(c);
            if (xvi_plane(c, &g, &m)) return -1;
            for (uint64_t k = 0; k < N; k++) m.v[k] = isfinite(d[k]) ? d[k] : 0;
            if (xi_bell(c, &m, 1, 4, &y) || xi_reachs(c, &y, 15, 0, &r)) return -1;
            for (uint64_t k = 0; k < N; k++) top[k] = on[k] && y.v[k] >= r.v[k] - 1e-9;
            (void)xvi_label(top, W, H, 1, lab, st); for (uint64_t k = 0; k < N; k++) d[k] = -y.v[k];
        } else {
            XTen t = {0}; if (xq_real(c, &a[1], &t)) return -1;
            if (t.nd != 2 || t.shape[0] != H || t.shape[1] != W) return x_no(c, VU_E_DATA, "the marks are numbers by line and place, as many as the picture has");
            for (uint64_t k = 0; k < N; k++) { d[k] = xi_grey(&g, g.v + k * g.ch); lab[k] = t.v[k] >= 1 && t.v[k] < 4294967295.0 ? (uint32_t)t.v[k] : 0; }
            memset(on, 1, (size_t)N);
        }
        for (uint64_t k = 0; k < N; k++) if (lab[k]) xvi_push(h, &heap, (XviHeap){d[k], no++, (uint32_t)k});
        while (heap) {
            const XviHeap x = xvi_pop(h, &heap); const int64_t s = x.at / W, t = x.at % W;
            for (int e = 0; e < 8; e += 2) { const int64_t p = s + xvi_dy[e], q = t + xvi_dx[e]; if (p < 0 || q < 0 || p >= H || q >= W) continue; const uint64_t z = (uint64_t)p * W + (uint64_t)q; if (lab[z] || !on[z]) continue; lab[z] = lab[x.at]; xvi_push(h, &heap, (XviHeap){fmax(d[z], x.v), no++, (uint32_t)z}); }
        }
        for (uint64_t k = 0; k < N; k++) d[k] = lab[k];
        return xvi_table(c, d, H, W, o);
    }
    case XVI_SLIC: {                                                 /* about so many pieces of even colour; the larger the second number, the squarer they are */
        if (xq_int(c, &a[1], 1, 1000000, &i) || xea_num(c, a, n, 2, 10, &u) || xea_whole(c, a, n, 3, 10, 1, 100, &j)) return -1;
        const double S = fmax(1, sqrt((double)N / (double)i)); const uint32_t cols = (uint32_t)fmax(1, nearbyint(W / S)), rows = (uint32_t)fmax(1, nearbyint(H / S)); const uint64_t K = (uint64_t)cols * rows; double *lc = xla_room(c, 3 * N), *ce = xla_room(c, 11 * K), *away = xla_room(c, N); if (!lc || !ce || !away) return -1;
        for (uint64_t k = 0; k < N; k++) { double p[3]; const double *x = g.v + k * g.ch; for (uint32_t q = 0; q < 3; q++) p[q] = fmin(1, fmax(0, x[g.ch < 3 ? 0 : q] / g.top)); xi_into(XC_LAB, p, lc + 3 * k); }
        for (uint64_t k = 0; k < K; k++) { double *e = ce + 11 * k; e[3] = ((double)(k % cols) + 0.5) * W / cols - 0.5; e[4] = ((double)(k / cols) + 0.5) * H / rows - 0.5; memcpy(e, lc + 3 * ((uint64_t)fmax(0, e[4]) * W + (uint64_t)fmax(0, e[3])), 24); }
        for (int64_t turn = 0; turn < j; turn++) {
            for (uint64_t k = 0; k < N; k++) away[k] = INFINITY;
            for (uint64_t k = 0; k < K; k++) {
                const double *e = ce + 11 * k; const int64_t y0 = (int64_t)fmax(0, e[4] - 2 * S), y1 = (int64_t)fmin(H - 1.0, e[4] + 2 * S), x0 = (int64_t)fmax(0, e[3] - 2 * S), x1 = (int64_t)fmin(W - 1.0, e[3] + 2 * S);
                for (int64_t s = y0; s <= y1; s++) for (int64_t t = x0; t <= x1; t++) { const uint64_t at = (uint64_t)s * W + (uint64_t)t; const double *q = lc + 3 * at, l = q[0] - e[0], aa = q[1] - e[1], bb = q[2] - e[2], dx = (double)t - e[3], dy = (double)s - e[4], z = l * l + aa * aa + bb * bb + (dx * dx + dy * dy) / (S * S) * u * u; if (z < away[at]) { away[at] = z; lab[at] = (uint32_t)k; } }
            }
            for (uint64_t k = 0; k < K; k++) memset(ce + 11 * k + 5, 0, 48);
            for (uint64_t at = 0; at < N; at++) { if (isinf(away[at])) lab[at] = 0; double *e = ce + 11 * (uint64_t)lab[at] + 5; for (int q = 0; q < 3; q++) e[q] += lc[3 * at + (uint64_t)q]; e[3] += (double)(at % W); e[4] += (double)(at / W); e[5]++; }
            for (uint64_t k = 0; k < K; k++) { double *e = ce + 11 * k; if (e[10] > 0) for (int q = 0; q < 5; q++) e[q] = e[5 + q] / e[10]; }
        }
        for (uint64_t k = 0; k < N; k++) d[k] = lab[k] + 1.0;
        return xvi_table(c, d, H, W, o);
    }
    case XVI_FLOOD: {                                                /* x, y, the new colour, how far a colour may be from the one there */
        double col[4]; if (xq_int(c, &a[1], 0, W - 1, &i) || xq_int(c, &a[2], 0, H - 1, &j) || xvi_colour(c, a, n, 3, &g, 0, col) || xea_num(c, a, n, 4, 0, &u)) return -1;
        double was[4]; const uint64_t from = (uint64_t)j * W + (uint64_t)i; uint64_t many = 1; memcpy(was, g.v + from * g.ch, g.ch * 8); memset(on, 0, (size_t)N); on[from] = 1; st[0] = (uint32_t)from;
        while (many) {
            const uint32_t p = st[--many]; memcpy(g.v + (uint64_t)p * g.ch, col, g.ch * 8);
            for (int e = 0; e < 8; e += 2) { const int64_t s = (int64_t)(p / W) + xvi_dy[e], t = (int64_t)(p % W) + xvi_dx[e]; if (s < 0 || t < 0 || s >= H || t >= W) continue; const uint64_t z = (uint64_t)s * W + (uint64_t)t; if (on[z]) continue; int near_by = 1; for (uint32_t q = 0; q < g.ch; q++) near_by &= fabs(g.v[z * g.ch + q] - was[q]) <= u; if (near_by) { on[z] = 1; st[many++] = (uint32_t)z; } }
        }
        return xg_give(c, &g, o);
    }
    case XVI_MOMENTS: {
        double q[10], e[4], h[7]; for (uint64_t k = 0; k < N; k++) d[k] = xi_grey(&g, g.v + k * g.ch);
        xvi_moments(d, W, H, q); if (!(q[0] > 0)) { *o = xv_null(); return 0; }
        const double s2 = q[0] * q[0], s3 = s2 * sqrt(q[0]), n20 = q[3] / s2, n11 = q[4] / s2, n02 = q[5] / s2; for (int k = 0; k < 4; k++) e[k] = q[6 + k] / s3;
        const double A = e[0] + e[2], B = e[1] + e[3], C = e[0] - 3 * e[2], D = 3 * e[1] - e[3];
        h[0] = n20 + n02; h[1] = (n20 - n02) * (n20 - n02) + 4 * n11 * n11; h[2] = C * C + D * D; h[3] = A * A + B * B; h[4] = C * A * (A * A - 3 * B * B) + D * B * (3 * A * A - B * B); h[5] = (n20 - n02) * (A * A - B * B) + 4 * n11 * A * B; h[6] = D * A * (A * A - 3 * B * B) - C * B * (3 * A * A - B * B);
        static const char *const name[] = {"m00", "center_x", "center_y", "mu20", "mu11", "mu02", "mu30", "mu21", "mu12", "mu03"}; vu_s(&b, "{"); for (int k = 0; k < 10; k++) xta_num(&b, name[k], q[k]);
        xta_key(&b, "hu"); vu_s(&b, "["); for (int k = 0; k < 7; k++) { if (k) vu_s(&b, ","); xta_float(&b, h[k]); }
        vu_s(&b, "]}"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XVI_INPAINT: default: {                                     /* the places where the mask is on are filled from around them: first from the edge inwards, then smoothed until they pass into it */
        if (xvi_one(c, &a[1], &m) || xea_whole(c, a, n, 2, 300, 0, 10000, &i)) return -1;
        if (m.w != W || m.h != H) return x_no(c, VU_E_DATA, "the mask is as large as the picture");
        uint8_t *hole = xvi_on(c, &m, 0); uint64_t many = 0, done = 0; if (!hole) return -1;
        memcpy(on, hole, (size_t)N);                                 /* on: still empty */
        for (uint64_t k = 0; k < N; k++) if (on[k]) { const uint64_t s = k / W, t = k % W; if ((s && !on[k - W]) || (s + 1 < H && !on[k + W]) || (t && !on[k - 1]) || (t + 1 < W && !on[k + 1])) { st[many++] = (uint32_t)k; on[k] = 2; } }
        while (done < many) {
            const uint64_t end = many;
            for (uint64_t q = done; q < end; q++) { const uint32_t k = st[q]; double sum[4] = {0}, w = 0; for (int e = 0; e < 8; e++) { const int64_t s = (int64_t)(k / W) + xvi_dy[e], t = (int64_t)(k % W) + xvi_dx[e]; if (s < 0 || t < 0 || s >= H || t >= W) continue; const uint64_t z = (uint64_t)s * W + (uint64_t)t; if (on[z]) continue; const double x = e & 1 ? 0.7071 : 1; w += x; for (uint32_t f = 0; f < g.ch; f++) sum[f] += x * g.v[z * g.ch + f]; } for (uint32_t f = 0; f < g.ch; f++) g.v[(uint64_t)k * g.ch + f] = w > 0 ? sum[f] / w : 0; }
            for (uint64_t q = done; q < end; q++) on[st[q]] = 0;
            for (uint64_t q = done; q < end; q++) { const uint32_t k = st[q]; for (int e = 0; e < 8; e += 2) { const int64_t s = (int64_t)(k / W) + xvi_dy[e], t = (int64_t)(k % W) + xvi_dx[e]; if (s < 0 || t < 0 || s >= H || t >= W) continue; const uint64_t z = (uint64_t)s * W + (uint64_t)t; if (on[z] == 1) { on[z] = 2; st[many++] = (uint32_t)z; } } }
            done = end;
        }
        for (int64_t turn = 0; turn < i; turn++) for (uint64_t q = 0; q < many; q++) { const uint32_t k = st[q]; for (uint32_t f = 0; f < g.ch; f++) { u = 0; v = 0; for (int e = 0; e < 8; e += 2) { const int64_t s = (int64_t)(k / W) + xvi_dy[e], t = (int64_t)(k % W) + xvi_dx[e]; if (s < 0 || t < 0 || s >= H || t >= W) continue; u += g.v[((uint64_t)s * W + (uint64_t)t) * g.ch + f]; v++; } if (v > 0) g.v[(uint64_t)k * g.ch + f] = u / v; } }
        return xg_give(c, &g, o);
    }
    }
}

/* ---------------------------------------------------------------- borders as lists of points */

typedef struct { double x, y; } XviP;
static int xvi_byx(const void *a, const void *b) { const XviP *p = (const XviP *)a, *q = (const XviP *)b; return p->x != q->x ? (p->x < q->x ? -1 : 1) : (p->y > q->y) - (p->y < q->y); }
static double xvi_side(XviP a, XviP b, XviP p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }
static uint32_t xvi_hull(XviP *p, uint32_t n, XviP *h) {             /* p gets sorted; h: room for 2 n */
    uint32_t m = 0; qsort(p, n, sizeof *p, xvi_byx); if (n < 3) { memcpy(h, p, n * sizeof *p); return n; }
    for (uint32_t k = 0; k < n; k++) { while (m > 1 && xvi_side(h[m - 2], h[m - 1], p[k]) <= 0) m--; h[m++] = p[k]; }
    for (uint32_t k = n - 1, low = m + 1; k-- > 0;) { while (m >= low && xvi_side(h[m - 2], h[m - 1], p[k]) <= 0) m--; h[m++] = p[k]; }
    return m > 1 ? m - 1 : m;
}
typedef struct { double x, y, r; } XviRing;
static XviRing xvi_ring3(XviP a, XviP b, XviP p) {
    const double bx = b.x - a.x, by = b.y - a.y, cx = p.x - a.x, cy = p.y - a.y, d = 2 * (bx * cy - by * cx); XviRing r = {0, 0, INFINITY}; if (fabs(d) < 1e-12) return r;
    const double x = (cy * (bx * bx + by * by) - by * (cx * cx + cy * cy)) / d, y = (bx * (cx * cx + cy * cy) - cx * (bx * bx + by * by)) / d; r.x = a.x + x; r.y = a.y + y; r.r = hypot(x, y); return r;
}
static XviRing xvi_ring2(XviP a, XviP b) { const XviRing r = {(a.x + b.x) / 2, (a.y + b.y) / 2, hypot(a.x - b.x, a.y - b.y) / 2}; return r; }
static int xvi_out(XviRing r, XviP p) { return !(hypot(p.x - r.x, p.y - r.y) <= r.r * (1 + 1e-12) + 1e-9); }
enum { XVI_AREA, XVI_LENGTH, XVI_SIMPLIFY, XVI_HULL, XVI_BOX, XVI_CIRCLE };
static int xvi_points(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XTen t = {0}, r = {0}; double u; WJBuf b = {0}; XEA_NULL(o)
    if (xq_real(c, a, &t)) return -1;
    if (t.nd != 2 || t.shape[1] != 2 || !t.n) return x_no(c, VU_E_DATA, "a list of points [[x, y], ..] was expected");
    const uint32_t m = t.shape[0]; XviP *p = (XviP *)xm_get(c->mem, ((uint64_t)m * 3 + 3) * sizeof *p), *h = p + m; if (!p) return x_big(c);
    for (uint32_t k = 0; k < m; k++) { p[k].x = t.v[2 * k]; p[k].y = t.v[2 * k + 1]; if (!isfinite(p[k].x) || !isfinite(p[k].y)) return x_no(c, VU_E_DATA, "a point has gaps"); }
    double s = 0;
    switch (how) {
    case XVI_AREA: for (uint32_t k = 0; k < m; k++) { const XviP q = p[(k + 1) % m]; s += p[k].x * q.y - q.x * p[k].y; } return xl_give(c, fabs(s) / 2, o);
    case XVI_LENGTH: if (xea_num(c, a, n, 1, 1, &u)) return -1; for (uint32_t k = 0; k + (u == 0) < m; k++) { const XviP q = p[(k + 1) % m]; s += hypot(p[k].x - q.x, p[k].y - q.y); } return xl_give(c, s, o);
    case XVI_SIMPLIFY: {                                             /* points nearer than so much to the line are left out (Douglas and Peucker) */
        if (xl_float(c, &a[1], &u)) return -1;
        uint8_t *keep = (uint8_t *)xm_get(c->mem, m); uint32_t *st = (uint32_t *)xm_get(c->mem, (uint64_t)m * 8 + 16), many = 0, left = 0; if (!keep || !st) return x_big(c);
        memset(keep, 0, m); keep[0] = keep[m - 1] = 1; st[many++] = 0; st[many++] = m - 1;
        while (many) {
            const uint32_t z = st[--many], x = st[--many]; double best = 0; uint32_t at = 0; const double l = hypot(p[z].x - p[x].x, p[z].y - p[x].y);
            for (uint32_t k = x + 1; k < z; k++) { const double d = l > 0 ? fabs(xvi_side(p[x], p[z], p[k])) / l : hypot(p[k].x - p[x].x, p[k].y - p[x].y); if (d > best) { best = d; at = k; } }
            if (best > u) { keep[at] = 1; st[many++] = x; st[many++] = at; st[many++] = at; st[many++] = z; }
        }
        for (uint32_t k = 0; k < m; k++) left += keep[k];
        if (xq_mat(c, left, 2, &r)) return -1;
        left = 0; for (uint32_t k = 0; k < m; k++) if (keep[k]) { r.v[2 * left] = p[k].x; r.v[2 * left + 1] = p[k].y; left++; }
        return xq_out(c, &r, o);
    }
    default: break;
    }
    const uint32_t q = xvi_hull(p, m, h);
    if (how == XVI_HULL) { if (xq_mat(c, q, 2, &r)) return -1; for (uint32_t k = 0; k < q; k++) { r.v[2 * k] = h[k].x; r.v[2 * k + 1] = h[k].y; } return xq_out(c, &r, o); }
    if (how == XVI_BOX) {                                            /* the smallest rectangle around them has a side on the hull */
        double best = INFINITY, at[5] = {h[0].x, h[0].y, 0, 0, 0}; if ((double)q * q > 1e10) return x_no(c, VU_E_LIMIT, "too many points");
        for (uint32_t k = 0; k < q && q > 1; k++) {
            const XviP e = h[k], f = h[(k + 1) % q]; const double l = hypot(f.x - e.x, f.y - e.y); if (l == 0) continue;
            const double cx = (f.x - e.x) / l, cy = (f.y - e.y) / l; double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY; for (uint32_t z = 0; z < q; z++) { const double x = h[z].x * cx + h[z].y * cy, y = h[z].y * cx - h[z].x * cy; x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y); }
            if ((x1 - x0) * (y1 - y0) < best) { const double mx = (x0 + x1) / 2, my = (y0 + y1) / 2; best = (x1 - x0) * (y1 - y0); at[0] = mx * cx - my * cy; at[1] = mx * cy + my * cx; at[2] = x1 - x0; at[3] = y1 - y0; at[4] = atan2(cy, cx) * 180 / XEA_PI; }
        }
        vu_s(&b, "{"); xta_num(&b, "center_x", at[0]); xta_num(&b, "center_y", at[1]); xta_num(&b, "width", at[2]); xta_num(&b, "height", at[3]); xta_num(&b, "angle", at[4]); vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
    }
    XviRing ring = {h[0].x, h[0].y, 0}; uint32_t seed = 1; for (uint32_t k = q; k > 1; k--) { seed = seed * 1664525u + 1013904223u; const uint32_t z = (uint32_t)(((uint64_t)seed * k) >> 32); const XviP w = h[k - 1]; h[k - 1] = h[z]; h[z] = w; }      /* in any order the work stays small (Welzl) */
    ring.x = h[0].x; ring.y = h[0].y;
    for (uint32_t i = 1; i < q; i++) if (xvi_out(ring, h[i])) { ring = (XviRing){h[i].x, h[i].y, 0}; for (uint32_t j = 0; j < i; j++) if (xvi_out(ring, h[j])) { ring = xvi_ring2(h[i], h[j]); for (uint32_t k = 0; k < j; k++) if (xvi_out(ring, h[k])) ring = xvi_ring3(h[i], h[j], h[k]); } }
    vu_s(&b, "{"); xta_num(&b, "x", ring.x); xta_num(&b, "y", ring.y); xta_num(&b, "radius", ring.r); vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
}

/* ---------------------------------------------------------------- corners, marks, matches */

typedef struct { double x, y, v, size, angle; uint32_t d[8]; } XviKey;
static int xvi_strong(const void *a, const void *b) { const XviKey *p = (const XviKey *)a, *q = (const XviKey *)b; return p->v != q->v ? (p->v > q->v ? -1 : 1) : p->y != q->y ? (p->y < q->y ? -1 : 1) : (p->x > q->x) - (p->x < q->x); }
/* Harris (k >= 0: det - k trace^2) or the smaller eigenvalue (k < 0), of the slopes under a Gauss */
static int xvi_harris(XCtx *c, const XGim *y, double k, double sigma, XGim *o) {
    XGim s[3] = {{0}}, t[3] = {{0}}; for (int q = 0; q < 3; q++) if (xvi_plane(c, y, &s[q])) return -1;
    for (int64_t i = 0; i < y->h; i++) for (int64_t j = 0; j < y->w; j++) { double x, z; xi_slope(y, 0, 0, i, j, &x, &z); x /= 8; z /= 8; *xi_at(&s[0], 0, i, j) = x * x; *xi_at(&s[1], 0, i, j) = x * z; *xi_at(&s[2], 0, i, j) = z * z; }
    for (int q = 0; q < 3; q++) if (xi_bell(c, &s[q], sigma, (uint32_t)ceil(3 * sigma), &t[q])) return -1;
    for (uint64_t q = 0; q < (uint64_t)y->w * y->h; q++) { const double A = t[0].v[q], B = t[1].v[q], C = t[2].v[q]; t[0].v[q] = k >= 0 ? A * C - B * B - k * (A + C) * (A + C) : (A + C) / 2 - sqrt((A - C) * (A - C) / 4 + B * B); }
    *o = t[0]; return 0;
}
static const int8_t xvi_ring16[16][2] = {{0, -3}, {1, -3}, {2, -2}, {3, -1}, {3, 0}, {3, 1}, {2, 2}, {1, 3}, {0, 3}, {-1, 3}, {-2, 2}, {-3, 1}, {-3, 0}, {-3, -1}, {-2, -2}, {-1, -3}};
/* FAST: at least 9 of the 16 places in a row are brighter, or darker, by t -> how much; 0: no corner */
static double xvi_fast(const XGim *y, int64_t i, int64_t j, double t) {
    const double z = *xi_at(y, 0, i, j); double v[16], best = 0; int up = 0, down = 0;
    for (int k = 0; k < 16; k++) { v[k] = *xi_at(y, 0, i + xvi_ring16[k][1], j + xvi_ring16[k][0]) - z; up += v[k] > t; down += v[k] < -t; }
    if (up < 9 && down < 9) return 0;
    for (int k = 0; k < 16; k++) { double lo = INFINITY, hi = INFINITY; for (int q = 0; q < 9; q++) { const double x = v[(k + q) & 15]; lo = fmin(lo, x); hi = fmin(hi, -x); } best = fmax(best, fmax(lo, hi)); }
    return best > t ? best : 0;
}
/* the strongest ones, none nearer than apart to a stronger one -> how many of v are left, in front */
static uint32_t xvi_spread(XCtx *c, XviKey *v, uint32_t n, uint32_t most, double apart, uint32_t w, uint32_t h) {
    qsort(v, n, sizeof *v, xvi_strong); if (apart < 1) return n < most ? n : most;
    const uint32_t cw = (uint32_t)(w / apart) + 1, chh = (uint32_t)(h / apart) + 1; uint32_t m = 0, *head = (uint32_t *)xm_get(c->mem, (uint64_t)cw * chh * 4), *next = (uint32_t *)xm_get(c->mem, (uint64_t)n * 4 + 4); if (!head || !next) return n < most ? n : most;
    memset(head, 255, (size_t)cw * chh * 4);
    for (uint32_t k = 0; k < n && m < most; k++) {
        const int64_t cx = (int64_t)(v[k].x / apart), cy = (int64_t)(v[k].y / apart); int near_by = 0;
        for (int64_t i = cy > 0 ? cy - 1 : 0; i <= cy + 1 && i < chh && !near_by; i++) for (int64_t j = cx > 0 ? cx - 1 : 0; j <= cx + 1 && j < cw && !near_by; j++) for (uint32_t q = head[(uint64_t)i * cw + (uint64_t)j]; q != UINT32_MAX && !near_by; q = next[q]) near_by = hypot(v[q].x - v[k].x, v[q].y - v[k].y) < apart;
        if (near_by) continue;
        v[m] = v[k]; const uint64_t at = (uint64_t)cy * cw + (uint64_t)cx; next[m] = head[at]; head[at] = m++;
    }
    return m;
}
static uint32_t xvi_random(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
/* corners at several sizes, each with 256 comparisons that turn with it -> v in the memory of the command */
static int xvi_marks(XCtx *c, const XGim *g, uint32_t most, XviKey **out, uint32_t *n) {
    enum { LEVELS = 6, R = 15 }; int8_t pat[256][4]; uint32_t seed = 2463534242u, have = 0; XGim y = {0}, z = {0}, s = {0}, hs = {0}; if (xvi_light(c, g, &y)) return -1;
    for (int k = 0; k < 256; k++) for (int q = 0; q < 4; q++) { int x; do { x = 0; for (int e = 0; e < 4; e++) x += (int)(xvi_random(&seed) % 13) - 6; } while (abs(x) > 12); pat[k][q] = (int8_t)x; }      /* sums of random numbers: most lie near the middle */
    XviKey *all = (XviKey *)xm_get(c->mem, ((uint64_t)most * LEVELS + 1) * sizeof *all); if (!all) return x_big(c);
    y.file = 0; y.top = 255; double by = 1;
    for (int level = 0; level < LEVELS; level++, by *= 1.2) {
        const uint32_t w = (uint32_t)(y.w / by), h = (uint32_t)(y.h / by); uint32_t m = 0; if (w < 40 || h < 40) break;
        if (level) { if (xi_size(c, &y, w, h, XI_LINEAR, &z)) return -1; } else z = y;
        if (xi_bell(c, &z, 2, 6, &s) || xvi_harris(c, &z, 0.04, 2, &hs)) return -1;
        for (int turn = 0; turn < 2; turn++) {
            static const double step[2] = {20, 7}; XviKey *v = NULL; uint32_t cap = 0; m = 0;
            for (int count = 0; count < 2; count++) {                /* counted, then taken */
                if (count) { if (!m) break; if (!(v = (XviKey *)xm_get(c->mem, (uint64_t)m * sizeof *v))) return x_big(c); cap = m; m = 0; }
                for (int64_t i = 19; i < (int64_t)h - 19; i++) for (int64_t j = 19; j < (int64_t)w - 19; j++) {
                    if (xvi_fast(&z, i, j, step[turn]) <= 0) continue;
                    const double q = *xi_at(&hs, 0, i, j); int top = 1; for (int e = 0; e < 8 && top; e++) { const double u = *xi_at(&hs, 0, i + xvi_dy[e], j + xvi_dx[e]); top = q > u || (q == u && e < 4); }
                    if (!top) continue;
                    if (count && m < cap) { memset(&v[m], 0, sizeof *v); v[m].x = (double)j; v[m].y = (double)i; v[m].v = q; }
                    m++;
                }
            }
            if (!v || (m < 50 && !turn)) continue;                   /* too few: a smaller step is enough */
            m = xvi_spread(c, v, m, most, 3, w, h);
            for (uint32_t k = 0; k < m; k++) {
                XviKey *q = &v[k]; double mx = 0, my = 0; const int64_t cx = (int64_t)q->x, cy = (int64_t)q->y;
                for (int i = -R; i <= R; i++) for (int j = -R; j <= R; j++) if (i * i + j * j <= R * R) { const double u = *xi_at(&z, 0, cy + i, cx + j); mx += j * u; my += i * u; }      /* it points to where the light is */
                const double turned = atan2(my, mx), co = cos(turned), si = sin(turned); q->angle = turned * 180 / XEA_PI;
                for (int e = 0; e < 256; e++) { double p[2]; for (int t = 0; t < 2; t++) { const double x = pat[e][2 * t], l = pat[e][2 * t + 1]; p[t] = *xi_at(&s, 0, cy + (int64_t)nearbyint(x * si + l * co), cx + (int64_t)nearbyint(x * co - l * si)); } if (p[0] < p[1]) q->d[e / 32] |= 1u << e % 32; }
                q->x = (q->x + 0.5) * y.w / w - 0.5; q->y = (q->y + 0.5) * y.h / h - 0.5; q->size = 31 * by; all[have++] = *q;
            }
            break;
        }
    }
    qsort(all, have, sizeof *all, xvi_strong); *n = have < most ? have : most; *out = all; return 0;
}
/* the 3 x 3 matrix that takes n points to others, by least squares over 8 numbers; w: which count (NULL: all). -1: they lie badly */
static int xvi_plane_to_plane(const double *p, uint32_t n, uint32_t wide, const uint8_t *w, double H[9]) {
    double m[2][3] = {{0}}, A[8][9] = {{0}}, k = 0;
    for (int s = 0; s < 2; s++) { double x = 0, y = 0, d = 0; k = 0; for (uint32_t i = 0; i < n; i++) if (!w || w[i]) { x += p[(uint64_t)i * wide + 2 * (uint32_t)s]; y += p[(uint64_t)i * wide + 2 * (uint32_t)s + 1]; k++; } if (k < 4) return -1; x /= k; y /= k; for (uint32_t i = 0; i < n; i++) if (!w || w[i]) d += hypot(p[(uint64_t)i * wide + 2 * (uint32_t)s] - x, p[(uint64_t)i * wide + 2 * (uint32_t)s + 1] - y) / k; if (!(d > 0)) return -1; m[s][0] = x; m[s][1] = y; m[s][2] = sqrt(2) / d; }
    for (uint32_t i = 0; i < n; i++) if (!w || w[i]) {
        const double *q = p + (uint64_t)i * wide, x = (q[0] - m[0][0]) * m[0][2], y = (q[1] - m[0][1]) * m[0][2], u = (q[2] - m[1][0]) * m[1][2], v = (q[3] - m[1][1]) * m[1][2], a[2][9] = {{x, y, 1, 0, 0, 0, -u * x, -u * y, u}, {0, 0, 0, x, y, 1, -v * x, -v * y, v}};
        for (int r = 0; r < 2; r++) for (int s = 0; s < 8; s++) for (int t = 0; t < 9; t++) A[s][t] += a[r][s] * a[r][t];
    }
    for (int i = 0; i < 8; i++) { int at = i; for (int j = i + 1; j < 8; j++) if (fabs(A[j][i]) > fabs(A[at][i])) at = j; if (fabs(A[at][i]) < 1e-11) return -1; for (int t = 0; t < 9; t++) { const double z = A[i][t]; A[i][t] = A[at][t]; A[at][t] = z; } for (int j = 0; j < 8; j++) if (j != i) { const double f = A[j][i] / A[i][i]; for (int t = i; t < 9; t++) A[j][t] -= f * A[i][t]; } }
    double h[9]; for (int i = 0; i < 8; i++) h[i] = A[i][8] / A[i][i];
    h[8] = 1;
    const double s = m[0][2], x = m[0][0], y = m[0][1], z = 1 / m[1][2]; double g[9]; for (int r = 0; r < 3; r++) { g[3 * r] = h[3 * r] * s; g[3 * r + 1] = h[3 * r + 1] * s; g[3 * r + 2] = h[3 * r + 2] - s * (h[3 * r] * x + h[3 * r + 1] * y); }      /* back from the middle and size of the points */
    for (int t = 0; t < 3; t++) { H[t] = g[t] * z + m[1][0] * g[6 + t]; H[3 + t] = g[3 + t] * z + m[1][1] * g[6 + t]; H[6 + t] = g[6 + t]; }
    if (fabs(H[8]) < 1e-14) return -1;
    for (int t = 0; t < 9; t++) H[t] /= H[8];
    return 0;
}
static double xvi_miss(const double *H, const double *q) { const double z = H[6] * q[0] + H[7] * q[1] + H[8]; return fabs(z) < 1e-14 ? INFINITY : hypot((H[0] * q[0] + H[1] * q[1] + H[2]) / z - q[2], (H[3] * q[0] + H[4] * q[1] + H[5]) / z - q[3]); }
enum { XVI_CORNERS, XVI_FEATURES, XVI_MATCH, XVI_HOMOGRAPHY, XVI_LINES, XVI_CIRCLES, XVI_TEMPLATE, XVI_ALIGN, XVI_HOG, XVI_LBP, XVI_GLCM, XVI_INTEGRAL, XVI_RADON };
static int xvi_find(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, y = {0}, h = {0}, z = {0}; XTen t = {0}; int64_t i, j; double u, v; int way; WJBuf b = {0}; XEA_NULL(o)
    if (how == XVI_HOMOGRAPHY) {                                     /* [[x, y, x2, y2, ..], ..], how many places a match may miss (0: all are right) -> the matrix for image_warp */
        XTen p = {0}, m = {0}; if (xq_two(c, a, &p) || xea_num(c, a, n, 1, 0, &u) || xq_mat(c, 3, 3, &m)) return -1;
        const uint32_t N = p.shape[0], wide = p.shape[1]; if (wide < 4 || N < 4) return x_no(c, VU_E_DATA, "at least 4 pairs [x, y, x2, y2] are needed");
        for (uint64_t k = 0; k < p.n; k++) if (!isfinite(p.v[k])) return x_no(c, VU_E_DATA, "the points have gaps");
        uint8_t *in = (uint8_t *)xm_get(c->mem, N); if (!in) return x_big(c);
        memset(in, 1, N);
        if (u > 0) {                                                 /* RANSAC: 4 pairs at random, whose matrix fits most of the others */
            uint32_t seed = 88172645u, best = 0; double H[9]; uint8_t *now = (uint8_t *)xm_get(c->mem, N); if (!now) return x_big(c);
            uint32_t turns = 2000; for (uint32_t k = 0; k < turns; k++) {
                double four[16]; uint32_t at[4], got = 0; for (int q = 0; q < 4; q++) { at[q] = xvi_random(&seed) % N; memcpy(four + 4 * q, p.v + (uint64_t)at[q] * wide, 32); }
                if (at[0] == at[1] || at[0] == at[2] || at[0] == at[3] || at[1] == at[2] || at[1] == at[3] || at[2] == at[3] || xvi_plane_to_plane(four, 4, 4, NULL, H)) continue;
                for (uint32_t q = 0; q < N; q++) got += now[q] = xvi_miss(H, p.v + (uint64_t)q * wide) <= u;
                if (got <= best) continue;
                best = got; memcpy(in, now, N); const double all = pow((double)got / N, 4), need = all >= 1 ? 1 : log(0.001) / log(1 - all); if (need < turns) turns = (uint32_t)fmax(50, ceil(need));
            }
            if (best < 4) { *o = xv_null(); return 0; }
        }
        if (xvi_plane_to_plane(p.v, N, wide, in, m.v)) return x_no(c, VU_E_DATA, "these points lie so that there is no such matrix");
        return xq_out(c, &m, o);
    }
    if (xvi_one(c, a, &g) || xvi_light(c, &g, &y)) return -1;
    y.file = 0; const uint32_t W = g.w, H = g.h; const uint64_t N = (uint64_t)W * H;
    switch (how) {
    case XVI_CORNERS: {                                              /* how many, harris | shi | fast, how far apart -> [[x, y, strength], ..] */
        if (xea_whole(c, a, n, 1, 100, 1, 1000000, &i) || xea_word(c, a, n, 2, " harris shi fast ", 1, &way) || xea_num(c, a, n, 3, 5, &u)) return -1;
        if (way < 2) { if (xvi_harris(c, &y, way ? -1 : 0.04, 1.5, &h)) return -1; }
        else { if (xvi_plane(c, &y, &h)) return -1; for (int64_t s = 3; s < (int64_t)H - 3; s++) for (int64_t q = 3; q < (int64_t)W - 3; q++) *xi_at(&h, 0, s, q) = xvi_fast(&y, s, q, 20); }
        double top = 0; for (uint64_t k = 0; k < N; k++) top = fmax(top, h.v[k]);
        XviKey *k = NULL; uint32_t m = 0, cap = 0;
        for (int count = 0; count < 2 && top > 0; count++) {
            if (count) { if (!m) break; if (!(k = (XviKey *)xm_get(c->mem, (uint64_t)m * sizeof *k))) return x_big(c); cap = m; m = 0; }
            for (int64_t s = 0; s < H; s++) for (int64_t q = 0; q < W; q++) {
                const double x = *xi_at(&h, 0, s, q); int most = x > 0.01 * top; for (int e = 0; e < 8 && most; e++) { const int64_t s1 = s + xvi_dy[e], q1 = q + xvi_dx[e]; if (s1 < 0 || q1 < 0 || s1 >= H || q1 >= W) continue; const double w = *xi_at(&h, 0, s1, q1); most = x > w || (x == w && e < 4); }
                if (!most) continue;
                if (count && m < cap) { memset(&k[m], 0, sizeof *k); k[m].x = (double)q; k[m].y = (double)s; k[m].v = x; }
                m++;
            }
        }
        if (k) m = xvi_spread(c, k, m, (uint32_t)i, u, W, H);
        if (xq_mat(c, m, 3, &t)) return -1;
        for (uint32_t q = 0; q < m; q++) { t.v[3 * q] = k[q].x; t.v[3 * q + 1] = k[q].y; t.v[3 * q + 2] = k[q].v; }
        return xq_out(c, &t, o);
    }
    case XVI_FEATURES: case XVI_MATCH: {
        XviKey *p = NULL, *q = NULL; uint32_t np = 0, nq = 0; if (xea_whole(c, a, n, how == XVI_MATCH ? 3 : 1, 500, 1, 20000, &i) || xvi_marks(c, &g, (uint32_t)i, &p, &np)) return -1;
        if (how == XVI_FEATURES) {
            vu_s(&b, "{\"points\":["); for (uint32_t k = 0; k < np; k++) { const double x[5] = {p[k].x, p[k].y, p[k].size, p[k].angle, p[k].v}; for (int e = 0; e < 5; e++) { vu_s(&b, e ? "," : k ? ",[" : "["); xta_float(&b, x[e]); } vu_s(&b, "]"); }
            vu_s(&b, "],\"marks\":["); for (uint32_t k = 0; k < np; k++) { vu_s(&b, k ? ",\"" : "\""); for (int f = 0; f < 8; f++) { char s[16]; snprintf(s, sizeof s, "%08x", (unsigned)p[k].d[f]); vu_s(&b, s); } vu_s(&b, "\""); }
            vu_s(&b, "]}"); return xv_buf(c, XV_JSON, &b, o);
        }
        if (xvi_one(c, &a[1], &h) || xea_num(c, a, n, 2, 0.8, &u) || xvi_marks(c, &h, (uint32_t)i, &q, &nq)) return -1;      /* the best has to be clearly better than the second, and each the best of the other */
        uint32_t *back = (uint32_t *)xm_get(c->mem, (uint64_t)nq * 4 + 4), *to = (uint32_t *)xm_get(c->mem, (uint64_t)np * 12 + 4), *d1 = to + np, *d2 = d1 + np, m = 0; if (!back || !to) return x_big(c);
        uint32_t *away = (uint32_t *)xm_get(c->mem, (uint64_t)nq * 4 + 4); if (!away) return x_big(c);
        memset(away, 255, (size_t)nq * 4 + 4); for (uint32_t k = 0; k < np; k++) { d1[k] = d2[k] = 257; to[k] = 0; for (uint32_t e = 0; e < nq; e++) { uint32_t s = 0; for (int f = 0; f < 8; f++) s += (uint32_t)__builtin_popcount(p[k].d[f] ^ q[e].d[f]); if (s < d1[k]) { d2[k] = d1[k]; d1[k] = s; to[k] = e; } else if (s < d2[k]) d2[k] = s; if (s < away[e]) { away[e] = s; back[e] = k; } } }
        for (int count = 0; count < 2; count++) {
            if (count && xq_mat(c, m, 5, &t)) return -1;
            m = 0; for (uint32_t k = 0; k < np; k++) if (nq && d1[k] <= 80 && d1[k] <= u * d2[k] && back[to[k]] == k) { if (count) { double *w = t.v + 5 * (uint64_t)m; w[0] = p[k].x; w[1] = p[k].y; w[2] = q[to[k]].x; w[3] = q[to[k]].y; w[4] = d1[k]; } m++; }
        }
        return xq_out(c, &t, o);
    }
    case XVI_LINES: {                                                /* of a picture of edges: [[distance, angle, votes], ..], x cos + y sin = distance */
        if (xea_whole(c, a, n, 1, 10, 1, 10000, &i) || xea_num(c, a, n, 2, 0, &u)) return -1;
        const uint32_t away = (uint32_t)ceil(hypot(W, H)) + 1, R = 2 * away + 1; double *acc = xla_room(c, (uint64_t)R * 180), co[180], si[180]; if (!acc) return -1;
        for (int k = 0; k < 180; k++) { co[k] = cos(k * XEA_PI / 180); si[k] = sin(k * XEA_PI / 180); }
        for (uint64_t k = 0; k < N; k++) if (y.v[k] > 0) for (int q = 0; q < 180; q++) acc[(uint64_t)(int64_t)nearbyint((double)(k % W) * co[q] + (double)(k / W) * si[q] + away) * 180 + (uint64_t)q]++;
        if (xq_mat(c, (uint32_t)i, 3, &t)) return -1;
        uint32_t m = 0; for (; m < i; m++) {
            uint64_t at = 0; for (uint64_t k = 1; k < (uint64_t)R * 180; k++) if (acc[k] > acc[at]) at = k;
            if (acc[at] < fmax(2, u)) break;
            t.v[3 * m] = (double)(at / 180) - away; t.v[3 * m + 1] = (double)(at % 180); t.v[3 * m + 2] = acc[at];
            for (int64_t dr = -10; dr <= 10; dr++) for (int64_t da = -10; da <= 10; da++) { int64_t r = (int64_t)(at / 180) + dr, q = (int64_t)(at % 180) + da; if (q < 0 || q > 179) { q = (q + 180) % 180; r = 2 * (int64_t)away - r; } if (r >= 0 && r < R) acc[(uint64_t)r * 180 + (uint64_t)q] = 0; }      /* its neighbours are the same line */
        }
        t.shape[0] = m; t.n = 3 * (uint64_t)m; return xq_out(c, &t, o);
    }
    case XVI_CIRCLES: {                                              /* smallest and largest radius, how many -> [[x, y, radius, share of the edge], ..]: every edge votes for the places it bends around */
        int64_t lo, hi; if (xq_int(c, &a[1], 2, 10000, &lo) || xq_int(c, &a[2], lo, 10000, &hi) || xea_whole(c, a, n, 3, 10, 1, 1000, &i)) return -1;
        if (xi_bell(c, &y, 1.5, 5, &h) || xvi_plane(c, &y, &z) || xq_mat(c, (uint32_t)i, 4, &t)) return -1;
        double *dir = xla_room(c, 3 * N), top = 0; if (!dir) return -1;
        for (uint64_t k = 0; k < N; k++) { double *q = dir + 3 * k; xi_slope(&h, 0, 0, (int64_t)(k / W), (int64_t)(k % W), &q[0], &q[1]); q[2] = hypot(q[0], q[1]); top = fmax(top, q[2]); }
        if ((double)N * (double)(hi - lo + 1) > 2e10) return x_no(c, VU_E_LIMIT, "too many radii for this picture");
        for (uint64_t k = 0; k < N; k++) { const double *q = dir + 3 * k; if (q[2] < 0.2 * top || q[2] <= 0) continue; for (int s = -1; s < 2; s += 2) for (int64_t r = lo; r <= hi; r++) { const int64_t x = (int64_t)nearbyint((double)(k % W) + s * (double)r * q[0] / q[2]), e = (int64_t)nearbyint((double)(k / W) + s * (double)r * q[1] / q[2]); if (x < 0 || e < 0 || x >= W || e >= H) break; *xi_at(&z, 0, e, x) += 1.0 / (double)r; } }
        if (xi_bell(c, &z, 1.5, 5, &h)) return -1;
        uint32_t m = 0; double *votes = xla_room(c, (uint64_t)hi + 3); if (!votes) return -1;
        for (int64_t tries = 0; m < i && tries < 20 * i; tries++) {
            uint64_t at = 0; for (uint64_t k = 1; k < N; k++) if (h.v[k] > h.v[at]) at = k;
            if (h.v[at] <= 0) break;
            const double cx = (double)(at % W), cy = (double)(at / W); memset(votes, 0, ((size_t)hi + 3) * 8);
            for (int64_t e = (int64_t)fmax(0, cy - (double)hi - 1); e < H && (double)e <= cy + (double)hi + 1; e++) for (int64_t x = (int64_t)fmax(0, cx - (double)hi - 1); x < W && (double)x <= cx + (double)hi + 1; x++) { const double *q = dir + 3 * ((uint64_t)e * W + (uint64_t)x), dx = (double)x - cx, dy = (double)e - cy, r = hypot(dx, dy); if (q[2] < 0.2 * top || r < (double)lo - 0.5 || r > (double)hi + 0.5 || fabs(q[0] * dx + q[1] * dy) < 0.9 * q[2] * r) continue; votes[(uint64_t)nearbyint(r)]++; }
            int64_t best = lo; double share = 0; for (int64_t r = lo; r <= hi; r++) { const double s = fmin(1, (votes[r - 1] + votes[r] + votes[r + 1]) / (2 * XEA_PI * (double)r)); if (s > share) { share = s; best = r; } }
            const int64_t clear = lo > 4 ? lo / 2 : 2; for (int64_t e = -clear; e <= clear; e++) for (int64_t x = -clear; x <= clear; x++) { const int64_t p = (int64_t)(at / W) + e, q = (int64_t)(at % W) + x; if (p >= 0 && q >= 0 && p < H && q < W) *xi_at(&h, 0, p, q) = 0; }
            if (share < 0.4) continue;
            t.v[4 * m] = cx; t.v[4 * m + 1] = cy; t.v[4 * m + 2] = (double)best; t.v[4 * m + 3] = share; m++;
        }
        t.shape[0] = m; t.n = 4 * (uint64_t)m; return xq_out(c, &t, o);
    }
    case XVI_TEMPLATE: {                                             /* where a smaller picture lies in this one: [[x, y, likeness -1 .. 1], ..] */
        XGim p = {0}, q = {0}; if (xvi_one(c, &a[1], &p) || xvi_light(c, &p, &q) || xea_whole(c, a, n, 2, 1, 1, 10000, &i) || xea_num(c, a, n, 3, -1, &u)) return -1;
        if (p.w > W || p.h > H) return x_no(c, VU_E_DATA, "the piece is larger than the picture");
        const uint32_t cw = W - p.w + 1, chh = H - p.h + 1; const uint64_t P = (uint64_t)p.w * p.h; uint32_t fw = 1, fh = 1; while (fw < W) fw *= 2;
        while (fh < H) fh *= 2;
        const uint64_t F = (uint64_t)fw * fh; double mean = 0, var = 0, *re[2], *im[2], *room = xla_room(c, 4 * F + 2 * (uint64_t)(fw > fh ? fw : fh)), *s1 = xla_room(c, ((uint64_t)W + 1) * (H + 1)), *s2 = xla_room(c, ((uint64_t)W + 1) * (H + 1)); if (!room || !s1 || !s2 || xq_mat(c, (uint32_t)i, 3, &t)) return -1;
        double *lr = room + 4 * F, *li = lr + (fw > fh ? fw : fh); for (int k = 0; k < 2; k++) { re[k] = room + 2 * (uint64_t)k * F; im[k] = re[k] + F; }
        for (uint64_t k = 0; k < P; k++) mean += q.v[k] / (double)P;
        for (uint64_t k = 0; k < P; k++) { const double x = q.v[k] - mean; var += x * x; re[1][k / p.w * fw + k % p.w] = x; }
        for (uint32_t e = 0; e < H; e++) for (uint32_t x = 0; x < W; x++) { const double l = y.v[(uint64_t)e * W + x]; re[0][(uint64_t)e * fw + x] = l; const uint64_t at = ((uint64_t)e + 1) * (W + 1) + x + 1; s1[at] = l + s1[at - 1] + s1[at - W - 1] - s1[at - W - 2]; s2[at] = l * l + s2[at - 1] + s2[at - W - 1] - s2[at - W - 2]; }
        { const uint32_t w = fw, h1 = fh; for (int k = 0; k < 3; k++) { if (k == 2) for (uint64_t e = 0; e < F; e++) { const double x = re[0][e] * re[1][e] + im[0][e] * im[1][e], l = im[0][e] * re[1][e] - re[0][e] * im[1][e]; re[0][e] = x; im[0][e] = l; } double *X = re[k & 1], *I = im[k & 1]; for (uint32_t e = 0; e < h1; e++) xq_fft(X + (uint64_t)e * w, I + (uint64_t)e * w, w, k == 2); for (uint32_t x = 0; x < w; x++) { for (uint32_t e = 0; e < h1; e++) { lr[e] = X[(uint64_t)e * w + x]; li[e] = I[(uint64_t)e * w + x]; } xq_fft(lr, li, h1, k == 2); for (uint32_t e = 0; e < h1; e++) { X[(uint64_t)e * w + x] = lr[e]; I[(uint64_t)e * w + x] = li[e]; } } } }      /* both to frequencies, multiplied, back: the sum of products at every place */
        for (uint32_t e = 0; e < chh; e++) for (uint32_t x = 0; x < cw; x++) { const uint64_t A = (uint64_t)e * (W + 1) + x, B = A + p.w, C = A + (uint64_t)p.h * (W + 1), D = C + p.w; const double s = s1[D] - s1[B] - s1[C] + s1[A], q2 = s2[D] - s2[B] - s2[C] + s2[A] - s * s / (double)P, d = sqrt(fmax(0, q2) * var); s1[A] = d > 1e-6 * (double)P ? fmax(-1, fmin(1, re[0][(uint64_t)e * fw + x] / d)) : 0; }      /* s1[A] is not needed any more: the next ones lie behind it */
        uint32_t m = 0; for (; m < i; m++) {
            uint32_t bx = 0, by = 0; double best = -2; for (uint32_t e = 0; e < chh; e++) for (uint32_t x = 0; x < cw; x++) if (s1[(uint64_t)e * (W + 1) + x] > best) { best = s1[(uint64_t)e * (W + 1) + x]; bx = x; by = e; }
            if (best <= -2 || best < u) break;
            t.v[3 * m] = bx; t.v[3 * m + 1] = by; t.v[3 * m + 2] = best;
            for (int64_t e = (int64_t)by - p.h / 2; e <= (int64_t)by + p.h / 2; e++) for (int64_t x = (int64_t)bx - p.w / 2; x <= (int64_t)bx + p.w / 2; x++) if (e >= 0 && x >= 0 && e < chh && x < cw) s1[(uint64_t)e * (W + 1) + (uint64_t)x] = -3;
        }
        t.shape[0] = m; t.n = 3 * (uint64_t)m; return xq_out(c, &t, o);
    }
    case XVI_ALIGN: {                                                /* how far the second picture has moved */
        XGim p = {0}, q = {0}, two = {0}; double d[2]; if (xvi_one(c, &a[1], &p) || xvi_light(c, &p, &q)) return -1;
        if (p.w != W || p.h != H) return x_no(c, VU_E_DATA, "the two pictures are of different size");
        if (xg_new(c, &y, W, H, 1, 2, &two)) return -1;
        memcpy(two.v, y.v, (size_t)N * 8); memcpy(two.v + N, q.v, (size_t)N * 8); if (xi_moved(c, &two, 0, 1, &d[0], &d[1])) return -1;
        vu_s(&b, "{"); xta_num(&b, "x", d[0]); xta_num(&b, "y", d[1]); vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XVI_HOG: {                                                  /* the size of a cell (8), directions (9): blocks of 2 x 2 cells, each made as long as 1, cut at 0.2, and again */
        if (xea_whole(c, a, n, 1, 8, 2, 256, &i) || xea_whole(c, a, n, 2, 9, 2, 36, &j)) return -1;
        const uint32_t cx = W / (uint32_t)i, cy = H / (uint32_t)i, D = (uint32_t)j; if (cx < 2 || cy < 2) return x_no(c, VU_E_DATA, "the picture is smaller than 2 x 2 cells");
        double *cell = xla_room(c, (uint64_t)cx * cy * D); if (!cell || xq_line(c, (uint64_t)(cx - 1) * (cy - 1) * 4 * D, 0, &t)) return -1;
        for (uint32_t s = 0; s < cy * (uint32_t)i; s++) for (uint32_t q = 0; q < cx * (uint32_t)i; q++) { const double gx = q && q + 1 < W ? *xi_at(&y, 0, s, q + 1) - *xi_at(&y, 0, s, (int64_t)q - 1) : 0, gy = s && s + 1 < H ? *xi_at(&y, 0, s + 1, q) - *xi_at(&y, 0, (int64_t)s - 1, q) : 0; double w = atan2(gy, gx) / XEA_PI; if (w < 0) w++; uint32_t e = (uint32_t)(w * D); if (e >= D) e = 0; cell[((uint64_t)(s / (uint32_t)i) * cx + q / (uint32_t)i) * D + e] += hypot(gx, gy) / (double)(i * i); }
        double *w = t.v; for (uint32_t s = 0; s + 1 < cy; s++) for (uint32_t q = 0; q + 1 < cx; q++, w += 4 * D) { for (uint32_t e = 0; e < 4; e++) memcpy(w + e * D, cell + ((uint64_t)(s + e / 2) * cx + q + e % 2) * D, (size_t)D * 8); for (int turn = 0; turn < 2; turn++) { double l = 1e-10; for (uint32_t e = 0; e < 4 * D; e++) l += w[e] * w[e]; l = sqrt(l); for (uint32_t e = 0; e < 4 * D; e++) { w[e] /= l; if (!turn) w[e] = fmin(w[e], 0.2); } } }
        return xq_out(c, &t, o);
    }
    case XVI_LBP: {                                                  /* the share of each of the 256 patterns of brighter and darker neighbours */
        if (xq_line(c, 256, 0, &t)) return -1;
        for (int64_t s = 0; s < H; s++) for (int64_t q = 0; q < W; q++) { uint32_t m = 0; const double x = *xi_at(&y, 0, s, q); for (int e = 0; e < 8; e++) m |= (uint32_t)(*xi_at(&y, 0, xi_mirror(s + xvi_dy[e], H), xi_mirror(q + xvi_dx[e], W)) >= x) << e; t.v[m] += 1.0 / (double)N; }
        return xq_out(c, &t, o);
    }
    case XVI_GLCM: {                                                 /* x, y to the neighbour (1, 0), brightnesses (32): how often which stand together, both ways */
        int64_t L; if (xea_whole(c, a, n, 1, 1, -1000, 1000, &i) || xea_whole(c, a, n, 2, 0, -1000, 1000, &j) || xea_whole(c, a, n, 3, 32, 2, 256, &L)) return -1;
        double *m = xla_room(c, (uint64_t)(L * L)), all = 0, con = 0, dis = 0, hom = 0, asmm = 0, ent = 0, mx = 0, sx = 0, co = 0; if (!m) return -1;
        for (int64_t s = 0; s < H; s++) for (int64_t q = 0; q < W; q++) { if (s + j < 0 || q + i < 0 || s + j >= H || q + i >= W) continue; const int64_t p = (int64_t)fmin((double)L - 1, *xi_at(&y, 0, s, q) * (double)L / 256), r = (int64_t)fmin((double)L - 1, *xi_at(&y, 0, s + j, q + i) * (double)L / 256); m[p * L + r]++; m[r * L + p]++; all += 2; }
        if (all <= 0) return x_no(c, VU_E_DATA, "the picture is too small for this distance");
        for (int64_t k = 0; k < L * L; k++) { const double p = m[k] /= all, x = (double)(k / L), q = (double)(k % L), d = x - q; con += p * d * d; dis += p * fabs(d); hom += p / (1 + d * d); asmm += p * p; if (p > 0) ent -= p * log2(p); mx += p * x; }
        for (int64_t k = 0; k < L * L; k++) { const double x = (double)(k / L) - mx, q = (double)(k % L) - mx; sx += m[k] * x * x; co += m[k] * x * q; }
        vu_s(&b, "{"); xta_num(&b, "contrast", con); xta_num(&b, "dissimilarity", dis); xta_num(&b, "homogeneity", hom); xta_num(&b, "asm", asmm); xta_num(&b, "energy", sqrt(asmm)); xta_num(&b, "correlation", sx > 1e-15 ? co / sx : 1); xta_num(&b, "entropy", ent); vu_s(&b, "}"); return xv_buf(c, XV_JSON, &b, o);
    }
    case XVI_INTEGRAL: {                                             /* the sum of everything above and to the left, with a line and a column of zeros in front */
        if (xi_grey_of(c, &g, &h) || xq_mat(c, H + 1, W + 1, &t)) return -1;
        for (uint32_t s = 0; s < H; s++) { double l = 0; for (uint32_t q = 0; q < W; q++) { l += h.v[(uint64_t)s * W + q]; t.v[((uint64_t)s + 1) * (W + 1) + q + 1] = t.v[(uint64_t)s * (W + 1) + q + 1] + l; } }
        return xq_out(c, &t, o);
    }
    case XVI_RADON: default: {                                       /* sums along parallel lines for so many angles of half a turn: [distance][angle] */
        if (xea_whole(c, a, n, 1, 180, 1, 3600, &i)) return -1;
        const uint32_t R = (uint32_t)ceil(hypot(W, H)), A = (uint32_t)i; if (xi_grey_of(c, &g, &h) || xq_mat(c, R, A, &t)) return -1;
        if ((double)R * R * A > 2e10) return x_no(c, VU_E_LIMIT, "too many angles for this picture");
        for (uint32_t k = 0; k < A; k++) { u = cos(XEA_PI * k / A); v = sin(XEA_PI * k / A); for (uint32_t r = 0; r < R; r++) { double s = 0; const double d = r - (R - 1) / 2.0; for (uint32_t q = 0; q < R; q++) { const double l = q - (R - 1) / 2.0; double x = 0; xi_spot(&h, 0, d * u - l * v + (W - 1) / 2.0, d * v + l * u + (H - 1) / 2.0, XI_LINEAR, &x); s += x; } t.v[(uint64_t)r * A + k] = s; } }
        return xq_out(c, &t, o);
    }
    }
}

/* ---------------------------------------------------------------- colours, mixing, drawing */

enum { XVI_POSTER, XVI_SOLAR, XVI_SEPIA, XVI_STRETCH, XVI_SIGMOID, XVI_LOGC, XVI_WHITE, XVI_LIKE, XVI_FALSE, XVI_RANGE, XVI_QUANT, XVI_PALETTE, XVI_POLAR, XVI_SWIRL, XVI_REMAP };
/* false colours: 0 .. 1 -> r, g, b, by straight lines between a few of them */
static void xvi_false(int way, double t, double *d) {
    static const float w[8][9][3] = {
        {{0.267f, 0.005f, 0.329f}, {0.283f, 0.141f, 0.458f}, {0.254f, 0.265f, 0.530f}, {0.207f, 0.372f, 0.553f}, {0.128f, 0.567f, 0.551f}, {0.135f, 0.659f, 0.518f}, {0.267f, 0.749f, 0.441f}, {0.478f, 0.821f, 0.318f}, {0.993f, 0.906f, 0.144f}},
        {{0, 0, 0.5f}, {0, 0, 1}, {0, 0.5f, 1}, {0, 1, 1}, {0.5f, 1, 0.5f}, {1, 1, 0}, {1, 0.5f, 0}, {1, 0, 0}, {0.5f, 0, 0}},
        {{0, 0, 0}, {0.33f, 0, 0}, {0.67f, 0, 0}, {1, 0, 0}, {1, 0.33f, 0}, {1, 0.67f, 0}, {1, 1, 0}, {1, 1, 0.5f}, {1, 1, 1}},
        {{0, 1, 1}, {0.125f, 0.875f, 1}, {0.25f, 0.75f, 1}, {0.375f, 0.625f, 1}, {0.5f, 0.5f, 1}, {0.625f, 0.375f, 1}, {0.75f, 0.25f, 1}, {0.875f, 0.125f, 1}, {1, 0, 1}},
        {{0, 0, 1}, {0.25f, 0.25f, 1}, {0.5f, 0.5f, 1}, {0.75f, 0.75f, 1}, {1, 1, 1}, {1, 0.75f, 0.75f}, {1, 0.5f, 0.5f}, {1, 0.25f, 0.25f}, {1, 0, 0}},
        {{1, 0, 0}, {1, 0.75f, 0}, {0.5f, 1, 0}, {0, 1, 0.25f}, {0, 1, 1}, {0, 0.25f, 1}, {0.5f, 0, 1}, {1, 0, 0.75f}, {1, 0, 0}},
        {{0, 0, 0}, {0.109f, 0.109f, 0.152f}, {0.219f, 0.219f, 0.304f}, {0.328f, 0.328f, 0.453f}, {0.438f, 0.495f, 0.563f}, {0.547f, 0.659f, 0.672f}, {0.657f, 0.777f, 0.777f}, {0.829f, 0.889f, 0.889f}, {1, 1, 1}},
        {{0, 0, 0}, {0.125f, 0.125f, 0.125f}, {0.25f, 0.25f, 0.25f}, {0.375f, 0.375f, 0.375f}, {0.5f, 0.5f, 0.5f}, {0.625f, 0.625f, 0.625f}, {0.75f, 0.75f, 0.75f}, {0.875f, 0.875f, 0.875f}, {1, 1, 1}}};
    t = t < 0 || isnan(t) ? 0 : t > 1 ? 1 : t; const int k = t >= 1 ? 7 : (int)(t * 8); const double f = t * 8 - k; for (int q = 0; q < 3; q++) d[q] = w[way][k][q] * (1 - f) + w[way][k + 1][q] * f;
}
static int xvi_tone(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, r = {0}, h = {0}; double u = 0, v = 0; int64_t i = 0; int way = 0; XTen t = {0}; XEA_NULL(o)
    if (xg_picture(c, a, &g)) return -1;
    const uint32_t ch = xi_colours(&g), W = g.w, H = g.h; const uint64_t N = (uint64_t)W * H, all = N * g.frames; const double top = g.top;
#define XVI_EACH(x) for (uint64_t k = 0; k < all; k++) { double *p = g.v + k * g.ch; for (uint32_t q = 0; q < ch; q++) p[q] = x; } return xg_give(c, &g, o)
    switch (how) {
    case XVI_POSTER: if (xq_int(c, &a[1], 2, 256, &i)) return -1; XVI_EACH(floor(fmin((double)i - 1, fmax(0, p[q] / top * (double)i))) / ((double)i - 1) * top);
    case XVI_SOLAR: if (xea_num(c, a, n, 1, 128, &u)) return -1; u *= top / 255; XVI_EACH(p[q] >= u ? top - p[q] : p[q]);
    case XVI_SIGMOID: if (xea_num(c, a, n, 1, 10, &u) || xea_num(c, a, n, 2, 0.5, &v)) return -1; XVI_EACH(top / (1 + exp(u * (v - p[q] / top))));
    case XVI_LOGC: if (xea_num(c, a, n, 1, 1, &u)) return -1; XVI_EACH(fmin(top, u * top * log2(1 + fmax(0, p[q]) / top)));
    case XVI_SEPIA:
        if (xg_new(c, &g, W, H, g.ch < 3 ? g.ch + 2 : g.ch, g.frames, &r)) return -1;
        for (uint64_t k = 0; k < all; k++) { const double *p = g.v + k * g.ch, e = p[g.ch < 3 ? 0 : 1], b = p[g.ch < 3 ? 0 : 2]; double *d = r.v + k * r.ch; d[0] = fmin(top, 0.393 * p[0] + 0.769 * e + 0.189 * b); d[1] = fmin(top, 0.349 * p[0] + 0.686 * e + 0.168 * b); d[2] = fmin(top, 0.272 * p[0] + 0.534 * e + 0.131 * b); if (r.ch == 4) d[3] = p[g.ch - 1]; }
        return xg_give(c, &r, o);
    case XVI_STRETCH: case XVI_WHITE: {                              /* every channel from dark to white, but for a share at both ends; or: all means alike */
        if (how == XVI_STRETCH && (xea_num(c, a, n, 1, 0, &u) || xea_num(c, a, n, 2, 0, &v))) return -1;
        if (u < 0 || u >= 50) return x_no(c, VU_E_DATA, "a share from 0 to 50 percent was expected");
        double lo[4] = {0}, hi[4] = {0}, mean = 0, *s = how == XVI_STRETCH ? xla_room(c, all) : NULL; if (how == XVI_STRETCH && !s) return -1;
        for (uint32_t q = 0; q < ch; q++) {
            if (how == XVI_WHITE) { for (uint64_t k = 0; k < all; k++) hi[q] += g.v[k * g.ch + q] / (double)all; mean += hi[q] / ch; continue; }
            for (uint64_t k = 0; k < all; k++) s[k] = g.v[k * g.ch + q];
            qsort(s, (size_t)all, 8, xs_up); lo[q] = s[(uint64_t)((double)(all - 1) * u / 100)]; hi[q] = s[(uint64_t)((double)(all - 1) * (1 - u / 100))];
        }
        if (how == XVI_WHITE) { XVI_EACH(hi[q] > 0 ? fmin(top, p[q] * mean / hi[q]) : p[q]); }
        if (v != 0) for (uint32_t q = 1; q < ch; q++) { lo[0] = fmin(lo[0], lo[q]); hi[0] = fmax(hi[0], hi[q]); }      /* all channels alike: the hues stay */
        if (v != 0) for (uint32_t q = 1; q < ch; q++) { lo[q] = lo[0]; hi[q] = hi[0]; }
        XVI_EACH(hi[q] > lo[q] ? fmin(top, fmax(0, (p[q] - lo[q]) / (hi[q] - lo[q]) * top)) : p[q]);
    }
    case XVI_LIKE: {                                                 /* the histogram of another picture: every place keeps its rank */
        if (xg_picture(c, &a[1], &h)) return -1;
        if (xi_colours(&h) != ch) return x_no(c, VU_E_DATA, "the two pictures have different channels");
        const uint64_t M = (uint64_t)h.w * h.h * h.frames; double *s = xla_room(c, all), *z = xla_room(c, M); if (!s || !z) return -1;
        for (uint32_t q = 0; q < ch; q++) {
            for (uint64_t k = 0; k < all; k++) s[k] = g.v[k * g.ch + q];
            for (uint64_t k = 0; k < M; k++) z[k] = h.v[k * h.ch + q] / h.top * top;
            qsort(s, (size_t)all, 8, xs_up); qsort(z, (size_t)M, 8, xs_up);
            for (uint64_t k = 0; k < all; k++) { double *p = &g.v[k * g.ch + q]; uint64_t lo = 0, hi = all; while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (s[m] <= *p) lo = m + 1; else hi = m; } const double x = (double)lo / (double)all * (double)M - 1; *p = z[x <= 0 ? 0 : x >= (double)M - 1 ? M - 1 : (uint64_t)x]; }
        }
        return xg_give(c, &g, o);
    }
    case XVI_FALSE:
        if (xea_word(c, a, n, 1, " viridis jet hot cool coolwarm hsv bone gray ", 0, &way) || xg_new(c, &g, W, H, 3, g.frames, &r)) return -1;
        for (uint64_t k = 0; k < all; k++) { xvi_false(way, xi_grey(&g, g.v + k * g.ch) / top, r.v + 3 * k); for (int q = 0; q < 3; q++) r.v[3 * k + (uint64_t)q] *= top; }
        return xg_give(c, &r, o);
    case XVI_RANGE: {                                                /* white where every channel lies between two colours */
        double lo[4], hi[4]; if (xvi_colour(c, a, n, 1, &g, 0, lo) || xvi_colour(c, a, n, 2, &g, top, hi) || xvi_plane(c, &g, &r)) return -1;
        for (uint64_t k = 0; k < all; k++) { int in = 1; for (uint32_t q = 0; q < ch; q++) in &= g.v[k * g.ch + q] >= lo[q] && g.v[k * g.ch + q] <= hi[q]; r.v[k] = in ? top : 0; }
        return xg_give(c, &r, o);
    }
    case XVI_QUANT: case XVI_PALETTE: {                              /* as few colours as said; or a list of them: [[r, g, b, share], ..] */
        if (xq_int(c, &a[1], 1, 256, &i) || (how == XVI_QUANT && xea_num(c, a, n, 2, 0, &u))) return -1;
        uint8_t *px = (uint8_t *)xm_get(c->mem, all * 5 + 8), *ix = px + 4 * all, pal[768]; uint32_t have = 0; if (!px) return x_big(c);
        for (uint64_t k = 0; k < all; k++) xfo_rgba(&g, g.v + k * g.ch, px + 4 * k);
        if (xfo_colours(c, px, all, (uint32_t)i, pal, &have) || (double)H * g.frames > 4e9 || xfo_index(c, px, W, H * g.frames, pal, have, u != 0, ix)) return -1;
        if (how == XVI_PALETTE) {
            double share[256] = {0}; uint8_t used[256] = {0}; for (uint64_t k = 0; k < all; k++) share[ix[k]] += 1.0 / (double)all;
            if (xq_mat(c, have, 4, &t)) return -1;
            for (uint32_t k = 0; k < have; k++) { uint32_t best = 256; for (uint32_t q = 0; q < have; q++) if (!used[q] && (best == 256 || share[q] > share[best])) best = q; used[best] = 1; for (uint32_t q = 0; q < 3; q++) t.v[4 * k + q] = pal[3 * best + q]; t.v[4 * k + 3] = share[best]; }
            return xq_out(c, &t, o);
        }
        for (uint64_t k = 0; k < all; k++) for (uint32_t q = 0; q < ch; q++) g.v[k * g.ch + q] = pal[3 * (uint32_t)ix[k] + q] * top / 255;
        return xg_give(c, &g, o);
    }
    case XVI_POLAR: {                                                /* around x, y: the lines are angles, the columns distances; with a logarithm: a larger picture is only moved */
        double cx, cy, R; if (xea_num(c, a, n, 1, (W - 1) / 2.0, &cx) || xea_num(c, a, n, 2, (H - 1) / 2.0, &cy) || xea_num(c, a, n, 3, hypot(W, H) / 2, &R) || xea_num(c, a, n, 4, 0, &u)) return -1;
        if (!(R >= 2 && R <= 65535)) return x_no(c, VU_E_DATA, "a radius from 2 to 65535 was expected");
        if (xg_new(c, &g, (uint32_t)ceil(R), 360, g.ch, g.frames, &r)) return -1;
        r.flat = g.flat; for (uint32_t f = 0; f < g.frames; f++) for (uint32_t s = 0; s < 360; s++) for (uint32_t q = 0; q < r.w; q++) { const double l = u != 0 ? exp(q * log(R) / r.w) : q * R / r.w; xi_spot(&g, f, cx + l * cos(s * XEA_PI / 180), cy + l * sin(s * XEA_PI / 180), XI_LINEAR, xi_at(&r, f, s, q)); }
        return xg_give(c, &r, o);
    }
    case XVI_SWIRL: case XVI_REMAP: default: {                       /* turned the more, the nearer to the middle; or: every place taken from where two lists say */
        XTen x = {0}, y = {0}; if (how == XVI_SWIRL && (xl_float(c, &a[1], &u) || xea_num(c, a, n, 2, (W < H ? W : H) / 2.0, &v))) return -1;
        if (how == XVI_REMAP && (xq_two(c, &a[1], &x) || xq_two(c, &a[2], &y))) return -1;
        if (how == XVI_REMAP && (x.shape[0] != y.shape[0] || x.shape[1] != y.shape[1])) return x_no(c, VU_E_DATA, "the two lists have different forms");
        if (how == XVI_SWIRL && !(v > 0)) return x_no(c, VU_E_DATA, "the radius is above 0");
        if (xg_new(c, &g, how == XVI_REMAP ? x.shape[1] : W, how == XVI_REMAP ? x.shape[0] : H, g.ch, g.frames, &r)) return -1;
        r.flat = g.flat; const double cx = (W - 1) / 2.0, cy = (H - 1) / 2.0;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t s = 0; s < r.h; s++) for (uint32_t q = 0; q < r.w; q++) {
            double fx, fy; if (how == XVI_REMAP) { fx = x.v[(uint64_t)s * r.w + q]; fy = y.v[(uint64_t)s * r.w + q]; if (!isfinite(fx) || !isfinite(fy)) continue; }
            else { const double dx = q - cx, dy = s - cy, w = u * exp(-hypot(dx, dy) * 5 * log(2) / v); fx = cx + dx * cos(w) - dy * sin(w); fy = cy + dx * sin(w) + dy * cos(w); }
            xi_spot(&g, f, fx, fy, XI_LINEAR, xi_at(&r, f, s, q));
        }
        return xg_give(c, &r, o);
    }
    }
#undef XVI_EACH
}
/* two pictures place by place: a the lower, b the upper, both 0 .. 1 */
static double xvi_mix(int way, double a, double b) {
    switch (way) {
    case 1: return a * b; case 2: return 1 - (1 - a) * (1 - b); case 3: return a < 0.5 ? 2 * a * b : 1 - 2 * (1 - a) * (1 - b); case 4: return b < 0.5 ? 2 * a * b : 1 - 2 * (1 - a) * (1 - b);
    case 5: return b < 0.5 ? a - (1 - 2 * b) * a * (1 - a) : a + (2 * b - 1) * ((a <= 0.25 ? ((16 * a - 12) * a + 4) * a : sqrt(a)) - a);
    case 6: return fmin(a, b); case 7: return fmax(a, b); case 8: return fabs(a - b); case 9: return fmin(1, a + b); case 10: return fmax(0, a - b); case 11: return b >= 1 ? 1 : fmin(1, a / (1 - b)); case 12: return b <= 0 ? 0 : 1 - fmin(1, (1 - a) / b); case 13: return a + b - 2 * a * b;
    default: return b;
    }
}
/* q (one place of p, 4 numbers r g b a in 0 .. 1) laid over d of the picture g */
static void xvi_over(const XGim *g, double *d, const double q[3], double alpha) {
    const uint32_t ch = xi_colours(g); const double under = ch != g->ch ? d[ch] / g->top : 1, sum = alpha + under * (1 - alpha); if (alpha <= 0) return;
    for (uint32_t k = 0; k < ch; k++) { const double x = ch == 1 ? q[0] == q[1] && q[1] == q[2] ? q[0] : 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2] : q[k]; d[k] = (x * g->top * alpha + d[k] * under * (1 - alpha)) / sum; }
    if (ch != g->ch) d[ch] = sum * g->top;
}
static void xvi_unit(const XGim *g, const double *p, double q[4]) { for (uint32_t k = 0; k < 3; k++) q[k] = p[g->ch < 3 ? 0 : k] / g->top; q[3] = g->ch == 2 || g->ch == 4 ? p[g->ch - 1] / g->top : 1; }
/* a over b at x, y; b may be a film too: then picture by picture, its last one stays */
static void xvi_lay(XGim *g, const XGim *p, int64_t x, int64_t y, double alpha, int way, uint32_t from, uint32_t many) {
    for (uint32_t f = from; f < g->frames && f - from < many; f++) {
        const uint32_t k = f - from < p->frames ? f - from : p->frames - 1;
        for (int64_t i = y < 0 ? -y : 0; i < p->h && y + i < g->h; i++) for (int64_t j = x < 0 ? -x : 0; j < p->w && x + j < g->w; j++) { double q[4], *d = xi_at(g, f, y + i, x + j); xvi_unit(p, xi_at(p, k, i, j), q); if (way) { double b[4]; xvi_unit(g, d, b); for (int z = 0; z < 3; z++) q[z] = xvi_mix(way, b[z], q[z]); } xvi_over(g, d, q, q[3] * alpha); }
    }
}
enum { XVI_BLEND, XVI_OVERLAY, XVI_LINE, XVI_RECT, XVI_ELLIPSE, XVI_POLYGON, XVI_TEXT };
/* how much of the place x, y lies nearer than r to the way from a to b */
static double xvi_near(double x, double y, XviP a, XviP b, double r) { const double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy, t = l > 0 ? fmax(0, fmin(1, ((x - a.x) * dx + (y - a.y) * dy) / l)) : 0; return fmax(0, fmin(1, r + 0.5 - hypot(x - a.x - t * dx, y - a.y - t * dy))); }
static void xvi_letters(XGim *g, uint32_t f, const uint8_t *p, uint64_t n, double x, double y, double size, const double q[4]) {      /* as raster_text draws them; size: the height of a line */
    static const uint8_t box[5] = {127, 65, 65, 65, 127}; const double s = size / 8; double cx = x;
    for (uint64_t k = 0; k < n; k = xu_next(p, n, k)) {
        if (p[k] == '\n') { cx = x; y += 9 * s; continue; }
        const uint8_t *w = p[k] >= 32 && p[k] < 127 ? xi_font[p[k] - 32] : box;
        for (int64_t i = (int64_t)fmax(0, floor(y)); i < g->h && (double)i < y + size; i++) for (int64_t j = (int64_t)fmax(0, floor(cx)); j < g->w && (double)j < cx + 5 * s; j++) { const double u = ((double)j + 0.5 - cx) / s, v = ((double)i + 0.5 - y) / s; if (u >= 0 && v >= 0 && u < 5 && v < 8 && w[(int)u] >> (int)v & 1) xvi_over(g, xi_at(g, f, i, j), q, q[3]); }
        cx += 6 * s;
    }
}
static int xvi_draw(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, p = {0}; double v[4] = {0}, col[4], q[4], wide = 1; int way = 0; XEA_NULL(o)
    if (xg_picture(c, a, &g)) return -1;
    if (how == XVI_BLEND || how == XVI_OVERLAY) {
        if (xg_picture(c, &a[1], &p)) return -1;
        if (how == XVI_BLEND) {
            if (xea_word(c, a, n, 2, " normal multiply screen overlay hardlight softlight darken lighten difference add subtract dodge burn exclusion ", 0, &way) || xea_num(c, a, n, 3, way ? 1 : 0.5, &v[2])) return -1;
            if (p.w != g.w || p.h != g.h) return x_no(c, VU_E_DATA, "the two pictures are of different size");
        } else if (xea_num(c, a, n, 2, 0, &v[0]) || xea_num(c, a, n, 3, 0, &v[1]) || xea_num(c, a, n, 4, 1, &v[2])) return -1;
        if (!(v[2] >= 0 && v[2] <= 1) || !(fabs(v[0]) < 1e9 && fabs(v[1]) < 1e9)) return x_no(c, VU_E_DATA, "how much is seen lies between 0 and 1");
        xvi_lay(&g, &p, (int64_t)floor(v[0]), (int64_t)floor(v[1]), v[2], way, 0, UINT32_MAX); return xg_give(c, &g, o);
    }
    XTen t = {0}; XVal w = xv_null(); uint32_t at = how == XVI_POLYGON ? 2 : how == XVI_TEXT ? 4 : 5; int64_t many = 0;
    if (how == XVI_POLYGON) { if (xq_two(c, &a[1], &t)) return -1; if (t.shape[1] != 2) return x_no(c, VU_E_DATA, "a list of points [[x, y], ..] was expected"); many = t.shape[0]; }
    else if (xl_float(c, &a[1], &v[0]) || xl_float(c, &a[2], &v[1]) || (how == XVI_TEXT ? x_text(c, &a[3], &w) : xl_float(c, &a[3], &v[2]) || xl_float(c, &a[4], &v[3]))) return -1;
    if (xvi_colour(c, a, n, at, &g, 0, col) || xea_num(c, a, n, at + 1, how == XVI_TEXT ? 16 : how == XVI_LINE ? 1 : 0, &wide)) return -1;      /* wide 0: filled */
    if (how == XVI_TEXT && !(wide >= 8 && wide <= 2000)) return x_no(c, VU_E_DATA, "letters are 8 to 2000 places high");
    if (!(wide >= 0 && wide < 1e5)) return x_no(c, VU_E_DATA, "a line is as wide as a number from 0");
    for (int64_t k = 0; how == XVI_POLYGON && k < 2 * many; k++) if (!isfinite(t.v[k])) return x_no(c, VU_E_DATA, "a point has gaps");
    xvi_unit(&g, col, q); const double r = wide / 2; if (g.ch == 2) q[3] = col[1] / g.top;
    for (uint32_t f = 0; f < g.frames; f++) {
        if (how == XVI_TEXT) { xvi_letters(&g, f, w.v.p, w.n, v[0], v[1], wide, q); continue; }
        if (how == XVI_ELLIPSE || (how == XVI_RECT && !(wide > 0))) {      /* x, y, half the width and height; or x, y, width, height */
            for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) {
                double s; if (how == XVI_RECT) s = fmax(0, fmin(v[0] + v[2], (double)j + 1) - fmax(v[0], (double)j)) * fmax(0, fmin(v[1] + v[3], (double)i + 1) - fmax(v[1], (double)i));
                else { const double x = (double)j - v[0], y = (double)i - v[1], A = fmax(v[2], 1e-9), B = fmax(v[3], 1e-9), e = hypot(x / A, y / B), l = hypot(x / (A * A), y / (B * B)), d = l > 0 ? e * (e - 1) / l : -fmin(A, B); s = wide > 0 ? fmin(1, fmax(0, r + 0.5 - fabs(d))) : fmin(1, fmax(0, 0.5 - d)); }
                if (s > 0) xvi_over(&g, xi_at(&g, f, i, j), q, q[3] * s);
            }
            continue;
        }
        XviP e[5]; uint32_t m = how == XVI_LINE ? 2 : 5; const XviP *z = e; e[0] = (XviP){v[0], v[1]}; if (how == XVI_LINE) e[1] = (XviP){v[2], v[3]};
        else { e[1] = (XviP){v[0] + v[2] - 1, v[1]}; e[2] = (XviP){v[0] + v[2] - 1, v[1] + v[3] - 1}; e[3] = (XviP){v[0], v[1] + v[3] - 1}; e[4] = e[0]; }
        if (how == XVI_POLYGON) { XviP *l = (XviP *)xm_get(c->mem, ((uint64_t)many + 1) * sizeof *l); if (!l) return x_big(c); for (int64_t k = 0; k <= many; k++) l[k] = (XviP){t.v[2 * (k % many)], t.v[2 * (k % many) + 1]}; z = l; m = (uint32_t)many + 1; }
        double *line = xla_room(c, g.w); if (!line) return -1;
        for (int64_t i = 0; i < g.h; i++) {                          /* line by line, so that a place is painted once even where two edges meet */
            int any = 0; for (uint32_t k = 0; k + 1 < m; k++) {
                if (wide > 0) { const double x0 = fmin(z[k].x, z[k + 1].x) - r - 1, x1 = fmax(z[k].x, z[k + 1].x) + r + 1; if ((double)i < fmin(z[k].y, z[k + 1].y) - r - 1 || (double)i > fmax(z[k].y, z[k + 1].y) + r + 1 || x1 < 0) continue; for (int64_t j = x0 > 0 ? (int64_t)x0 : 0; j < g.w && (double)j <= x1; j++) line[j] = fmax(line[j], xvi_near((double)j, (double)i, z[k], z[k + 1], r)); any = 1; }
                else for (int s = 0; s < 4; s++) { const double y = (double)i + (s + 0.5) / 4 - 0.5; if ((z[k].y <= y) == (z[k + 1].y <= y)) continue; const double x = z[k].x + (y - z[k].y) * (z[k + 1].x - z[k].x) / (z[k + 1].y - z[k].y) + 0.5; any |= 2 << s; if (x < g.w) { if (x > 0) { const int64_t j = (int64_t)x; line[j] += (z[k].y < z[k + 1].y ? 0.25 : -0.25) * ((double)j + 1 - x); if (j + 1 < g.w) line[j + 1] += (z[k].y < z[k + 1].y ? 0.25 : -0.25) * (x - (double)j); } else line[0] += z[k].y < z[k + 1].y ? 0.25 : -0.25; } }      /* what changes at this place; added up below */
            }
            if (!any) continue;
            double sum = 0; for (int64_t j = 0; j < g.w; j++) { const double s = wide > 0 ? line[j] : fmin(1, fabs(sum += line[j])); if (s > 1e-6) xvi_over(&g, xi_at(&g, f, i, j), q, q[3] * s); line[j] = 0; }
        }
    }
    return xg_give(c, &g, o);
}

/* ---------------------------------------------------------------- numbers about pictures, boxes */

enum { XVI_STATS, XVI_MIXED, XVI_SHARP, XVI_COLOURFUL, XVI_NOISE, XVI_IOU, XVI_NMS };
static double xvi_shared(const double *p, const double *q) { const double w = fmin(p[0] + p[2], q[0] + q[2]) - fmax(p[0], q[0]), h = fmin(p[1] + p[3], q[1] + q[3]) - fmax(p[1], q[1]), s = w > 0 && h > 0 ? w * h : 0, all = p[2] * p[3] + q[2] * q[3] - s; return all > 0 ? s / all : 0; }
static int xvi_say(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {0}, y = {0}; WJBuf b = {0}; double u; XEA_NULL(o)
    if (how == XVI_IOU || how == XVI_NMS) {                          /* boxes: x, y, width, height */
        XTen p = {0}, q = {0}, r = {0}; if (xq_two(c, a, &p) || xq_real(c, &a[1], &q)) return -1;
        if (p.shape[1] != 4) return x_no(c, VU_E_DATA, "boxes are [[x, y, width, height], ..]");
        if (how == XVI_IOU) { if (q.nd != 2 || q.shape[1] != 4) return x_no(c, VU_E_DATA, "boxes are [[x, y, width, height], ..]"); if (xq_mat(c, p.shape[0], q.shape[0], &r)) return -1; for (uint32_t i = 0; i < p.shape[0]; i++) for (uint32_t j = 0; j < q.shape[0]; j++) r.v[(uint64_t)i * q.shape[0] + j] = xvi_shared(p.v + 4 * (uint64_t)i, q.v + 4 * (uint64_t)j); return xq_out(c, &r, o); }
        const uint32_t m = p.shape[0]; uint32_t left = 0; if (q.n != m || xea_num(c, a, n, 2, 0.5, &u)) return c->code ? -1 : x_no(c, VU_E_DATA, "every box needs its score");
        XeaKey *k = (XeaKey *)xm_get(c->mem, ((uint64_t)m + 1) * sizeof *k); if (!k || xq_line(c, m, 0, &r)) return c->code ? -1 : x_big(c);
        for (uint32_t i = 0; i < m; i++) k[i] = (XeaKey){q.v[i], i};
        qsort(k, m, sizeof *k, xea_down);                            /* the best first; what covers one that was taken goes */
        for (uint32_t i = 0; i < m; i++) { int ok = !isnan(k[i].v); for (uint32_t j = 0; j < left && ok; j++) ok = xvi_shared(p.v + 4 * k[i].i, p.v + 4 * (uint64_t)r.v[j]) <= u; if (ok) r.v[left++] = (double)k[i].i; }
        r.shape[0] = left; r.n = left; return xq_out(c, &r, o);
    }
    if (xvi_one(c, a, &g)) return -1;
    const uint32_t W = g.w, H = g.h, ch = xi_colours(&g); const uint64_t N = (uint64_t)W * H;
    if (how == XVI_STATS) {
        double *s = xla_room(c, N); if (!s) return -1;
        vu_s(&b, "["); for (uint32_t q = 0; q < g.ch; q++) {
            double sum = 0, two = 0; for (uint64_t k = 0; k < N; k++) { s[k] = g.v[k * g.ch + q]; sum += s[k]; } sum /= (double)N; for (uint64_t k = 0; k < N; k++) two += (s[k] - sum) * (s[k] - sum);
            qsort(s, (size_t)N, 8, xs_up); vu_s(&b, q ? ",{" : "{"); xta_num(&b, "channel", q); xta_num(&b, "min", s[0]); xta_num(&b, "max", s[N - 1]); xta_num(&b, "mean", sum); xta_num(&b, "stddev", sqrt(two / (double)N)); xta_num(&b, "median", N & 1 ? s[N / 2] : (s[N / 2 - 1] + s[N / 2]) / 2); vu_s(&b, "}");
        }
        vu_s(&b, "]"); return xv_buf(c, XV_JSON, &b, o);
    }
    if (how == XVI_COLOURFUL) {                                      /* Hasler and Suesstrunk: how far red - green and yellow - blue spread and lie from grey */
        double m[2] = {0}, s[2] = {0}; for (uint64_t k = 0; k < N && ch == 3; k++) { const double *p = g.v + k * g.ch, x = (p[0] - p[1]) * 255 / g.top, z = ((p[0] + p[1]) / 2 - p[2]) * 255 / g.top; m[0] += x; m[1] += z; s[0] += x * x; s[1] += z * z; }
        for (int k = 0; k < 2; k++) { m[k] /= (double)N; s[k] = fmax(0, s[k] / (double)N - m[k] * m[k]); }
        return xl_give(c, sqrt(s[0] + s[1]) + 0.3 * hypot(m[0], m[1]), o);
    }
    if (xvi_light(c, &g, &y)) return -1;
    if (how == XVI_MIXED) { double h[256] = {0}, e = 0; for (uint64_t k = 0; k < N; k++) { const double z = nearbyint(y.v[k]); h[z < 0 ? 0 : z > 255 ? 255 : (int)z]++; } for (int k = 0; k < 256; k++) if (h[k] > 0) e -= h[k] / (double)N * log2(h[k] / (double)N); return xl_give(c, fmax(0, e), o); }
    double s = 0, two = 0; const int noise = how == XVI_NOISE; if (W < 3 || H < 3) return x_no(c, VU_E_DATA, "the picture is too small for this");
    for (int64_t i = 0; i < H; i++) for (int64_t j = 0; j < W; j++) {      /* the spread of the Laplacian; or: what a mask sees that is blind for straight slopes (Immerkaer) */
        const int64_t u1 = xi_mirror(i - 1, H), d1 = xi_mirror(i + 1, H), l = xi_mirror(j - 1, W), r = xi_mirror(j + 1, W); const double z = *xi_at(&y, 0, i, j), side = *xi_at(&y, 0, u1, j) + *xi_at(&y, 0, d1, j) + *xi_at(&y, 0, i, l) + *xi_at(&y, 0, i, r);
        if (!noise) { const double x = side - 4 * z; s += x; two += x * x; continue; }
        if (i && j && i + 1 < H && j + 1 < W) s += fabs(*xi_at(&y, 0, u1, l) + *xi_at(&y, 0, u1, r) + *xi_at(&y, 0, d1, l) + *xi_at(&y, 0, d1, r) - 2 * side + 4 * z);
    }
    return xl_give(c, noise ? s * sqrt(XEA_PI / 2) / (6 * (W - 2.0) * (H - 2.0)) : fmax(0, two / (double)N - s / (double)N * (s / (double)N)), o);
}

#define X_VISION_FNS \
    {"image_threshold_level", 1, 2, 1, XVI_LEVEL, xvi_threshold}, {"color_threshold_auto", 1, 2, 1, XVI_AUTO, xvi_threshold}, {"filter_adaptive_threshold", 1, 4, 1, XVI_ADAPTIVE, xvi_threshold}, {"filter_niblack", 1, 3, 1, XVI_NIBLACK, xvi_threshold}, {"filter_sauvola", 1, 3, 1, XVI_SAUVOLA, xvi_threshold}, {"filter_hysteresis", 3, 3, 0, XVI_HYSTERESIS, xvi_threshold}, \
    {"filter_scharr", 1, 1, 1, XVI_SCHARR, xvi_filter}, {"filter_prewitt", 1, 1, 1, XVI_PREWITT, xvi_filter}, {"filter_roberts", 1, 1, 1, XVI_ROBERTS, xvi_filter}, {"filter_gabor", 2, 5, 1, XVI_GABOR, xvi_filter}, {"filter_dog", 2, 3, 1, XVI_DOG, xvi_filter}, {"filter_log", 2, 2, 0, XVI_LOG, xvi_filter}, {"filter_rank", 2, 3, 1, XVI_RANK, xvi_filter}, \
    {"filter_gradient", 1, 2, 1, XVI_GRADIENT, xvi_filter}, {"filter_tophat", 1, 2, 1, XVI_TOPHAT, xvi_filter}, {"filter_blackhat", 1, 2, 1, XVI_BLACKHAT, xvi_filter}, {"filter_emboss", 1, 1, 1, XVI_EMBOSS, xvi_filter}, {"filter_diffuse", 1, 3, 1, XVI_DIFFUSE, xvi_filter}, {"filter_tv", 1, 3, 1, XVI_TV, xvi_filter}, \
    {"filter_wiener", 1, 3, 1, XVI_WIENER, xvi_filter}, {"filter_entropy", 1, 2, 1, XVI_LOCALH, xvi_filter}, \
    {"image_label", 1, 2, 1, XVI_LABEL, xvi_forms}, {"image_regions", 1, 3, 1, XVI_REGIONS, xvi_forms}, {"image_contours", 1, 3, 1, XVI_CONTOURS, xvi_forms}, {"image_distance", 1, 1, 1, XVI_DISTANCE, xvi_forms}, {"image_skeleton", 1, 1, 1, XVI_SKELETON, xvi_forms}, {"image_fill_holes", 1, 2, 1, XVI_FILL, xvi_forms}, {"image_remove_small", 1, 2, 1, XVI_CLEAN, xvi_forms}, \
    {"image_watershed", 1, 2, 1, XVI_WATERSHED, xvi_forms}, {"image_slic", 2, 4, 1, XVI_SLIC, xvi_forms}, {"image_flood_fill", 4, 5, 1, XVI_FLOOD, xvi_forms}, {"image_moments", 1, 1, 1, XVI_MOMENTS, xvi_forms}, {"image_inpaint", 2, 3, 1, XVI_INPAINT, xvi_forms}, \
    {"contour_area", 1, 1, 1, XVI_AREA, xvi_points}, {"contour_length", 1, 2, 1, XVI_LENGTH, xvi_points}, {"contour_simplify", 2, 2, 0, XVI_SIMPLIFY, xvi_points}, {"contour_hull", 1, 1, 1, XVI_HULL, xvi_points}, {"contour_box", 1, 1, 1, XVI_BOX, xvi_points}, {"contour_circle", 1, 1, 1, XVI_CIRCLE, xvi_points}, \
    {"image_corners", 1, 4, 1, XVI_CORNERS, xvi_find}, {"image_features", 1, 2, 1, XVI_FEATURES, xvi_find}, {"image_match", 2, 4, 1, XVI_MATCH, xvi_find}, {"image_homography", 1, 2, 1, XVI_HOMOGRAPHY, xvi_find}, {"image_lines", 1, 3, 1, XVI_LINES, xvi_find}, {"image_circles", 3, 4, 1, XVI_CIRCLES, xvi_find}, {"image_find", 2, 4, 1, XVI_TEMPLATE, xvi_find}, \
    {"image_align", 2, 2, 0, XVI_ALIGN, xvi_find}, {"image_hog", 1, 3, 1, XVI_HOG, xvi_find}, {"image_lbp", 1, 1, 1, XVI_LBP, xvi_find}, {"image_glcm", 1, 4, 1, XVI_GLCM, xvi_find}, {"image_integral", 1, 1, 1, XVI_INTEGRAL, xvi_find}, {"image_radon", 1, 2, 1, XVI_RADON, xvi_find}, \
    {"color_posterize", 2, 2, 0, XVI_POSTER, xvi_tone}, {"color_solarize", 1, 2, 1, XVI_SOLAR, xvi_tone}, {"color_sepia", 1, 1, 1, XVI_SEPIA, xvi_tone}, {"color_autocontrast", 1, 3, 1, XVI_STRETCH, xvi_tone}, {"color_sigmoid", 1, 3, 1, XVI_SIGMOID, xvi_tone}, {"color_log", 1, 2, 1, XVI_LOGC, xvi_tone}, {"color_white_balance", 1, 1, 1, XVI_WHITE, xvi_tone}, \
    {"color_match", 2, 2, 0, XVI_LIKE, xvi_tone}, {"color_map", 1, 2, 1, XVI_FALSE, xvi_tone}, {"color_in_range", 3, 3, 1, XVI_RANGE, xvi_tone}, {"color_quantize", 2, 3, 1, XVI_QUANT, xvi_tone}, {"color_palette", 2, 2, 0, XVI_PALETTE, xvi_tone}, {"image_polar", 1, 5, 1, XVI_POLAR, xvi_tone}, {"image_swirl", 2, 3, 1, XVI_SWIRL, xvi_tone}, {"image_remap", 3, 3, 0, XVI_REMAP, xvi_tone}, \
    {"image_blend", 2, 4, 1, XVI_BLEND, xvi_draw}, {"image_overlay", 2, 5, 1, XVI_OVERLAY, xvi_draw}, {"image_draw_line", 5, 7, 1, XVI_LINE, xvi_draw}, {"image_draw_rectangle", 5, 7, 1, XVI_RECT, xvi_draw}, {"image_draw_ellipse", 5, 7, 1, XVI_ELLIPSE, xvi_draw}, {"image_draw_polygon", 2, 4, 1, XVI_POLYGON, xvi_draw}, {"image_draw_text", 4, 6, 1, XVI_TEXT, xvi_draw}, \
    {"image_stats", 1, 1, 1, XVI_STATS, xvi_say}, {"image_entropy", 1, 1, 1, XVI_MIXED, xvi_say}, {"image_sharpness", 1, 1, 1, XVI_SHARP, xvi_say}, {"image_colorfulness", 1, 1, 1, XVI_COLOURFUL, xvi_say}, {"image_noise", 1, 1, 1, XVI_NOISE, xvi_say}, {"boxes_iou", 2, 2, 0, XVI_IOU, xvi_say}, {"boxes_nms", 2, 3, 1, XVI_NMS, xvi_say},
#endif
