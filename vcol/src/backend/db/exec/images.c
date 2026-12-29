/* images.c: functions for pictures and films. exec.c includes it. Every function takes a file or numbers (media.c) and gives the same kind back; those for pictures work on every picture of a film.
 * At the border pictures go on mirrored (without repeating the last line), as convolutions usually have it. */
#ifndef VCOL_DB_H
typedef int vdb_images_part_of_vcol_c;
#else

static inline int64_t xi_mirror(int64_t k, int64_t n) { if (n == 1) return 0; const int64_t p = 2 * n - 2; k %= p; if (k < 0) k += p; return k < n ? k : p - k; }
static int xi_more(XCtx *c, const XVal *a, uint32_t n, uint32_t from, double *v, uint32_t m) { for (uint32_t k = 0; k < m && from + k < n; k++) if (a[from + k].t != XV_NULL && xl_float(c, &a[from + k], &v[k])) return -1; return 0; }
static int xi_word(XCtx *c, const XVal *a, char w[16]) { XVal t; memset(w, 0, 16); if (x_text(c, a, &t)) return -1; for (uint64_t k = 0; k < t.n && k < 15; k++) w[k] = (char)(t.v.p[k] >= 'A' && t.v.p[k] <= 'Z' ? t.v.p[k] + 32 : t.v.p[k]); return 0; }
static double *xi_at(const XGim *g, uint32_t f, int64_t y, int64_t x) { return g->v + ((((uint64_t)f * g->h) + (uint64_t)y) * g->w + (uint64_t)x) * g->ch; }
static uint32_t xi_colours(const XGim *g) { return g->ch == 2 || g->ch == 4 ? g->ch - 1 : g->ch; }      /* without the channel that says how much is seen through */
static double xi_grey(const XGim *g, const double *p) { return g->ch < 3 ? p[0] : 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]; }
static int xi_grey_of(XCtx *c, const XGim *g, XGim *o) { if (xg_new(c, g, g->w, g->h, 1, g->frames, o)) return -1; o->flat = 1; const uint64_t n = (uint64_t)g->frames * g->h * g->w; for (uint64_t k = 0; k < n; k++) o->v[k] = xi_grey(g, g->v + k * g->ch); return 0; }

/* ---------------------------------------------------------------- size, place */

enum { XI_NEAREST, XI_LINEAR, XI_CUBIC, XI_LANCZOS, XI_AREA };
static int xi_way(XCtx *c, const XVal *a, int *way) {
    static const char *const w[] = {"nearest", "bilinear", "bicubic", "lanczos3", "area"}; char t[16];
    if (xi_word(c, a, t)) return -1;
    for (int k = 0; k < 5; k++) if (!strcmp(t, w[k])) { *way = k; return 0; }
    return x_no(c, VU_E_DATA, "'%s' is none of nearest, bilinear, bicubic, lanczos3, area", t);
}
static double xi_kernel(int way, double x) {
    x = fabs(x);
    switch (way) {
    case XI_LINEAR: return x < 1 ? 1 - x : 0;
    case XI_CUBIC: return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
    case XI_LANCZOS: { if (x >= 3) return 0; if (x < 1e-12) return 1; const double p = 3.14159265358979323846 * x; return 3 * sin(p) * sin(p / 3) / (p * p); }
    default: return x < 0.5 || x == 0.5 ? 1 : 0;
    }
}
/* one line of n places -> m places: from which and with what weight. When it gets smaller, the weights reach over all places that fall together */
typedef struct { uint32_t from, n; const double *w; } XiReach;
static XiReach *xi_reach(XCtx *c, uint32_t n, uint32_t m, int way) {
    static const double wide[] = {0, 1, 2, 3, 0.5}; const double s = (double)n / m, z = s > 1 ? s : 1, r = wide[way] * z; const uint32_t most = (uint32_t)ceil(r) * 2 + 2;
    XiReach *q = (XiReach *)xm_get(c->mem, (uint64_t)m * sizeof *q); double *w = (double *)xm_get(c->mem, (uint64_t)m * most * 8); if (!q || !w) return NULL;
    for (uint32_t k = 0; k < m; k++, w += most) {
        const double mid = (k + 0.5) * s; q[k].w = w;
        if (way == XI_NEAREST) { q[k].from = (uint32_t)mid < n ? (uint32_t)mid : n - 1; q[k].n = 1; w[0] = 1; continue; }
        double lo = floor(mid - r + 0.5), hi = floor(mid + r + 0.5), sum = 0; if (lo < 0) lo = 0; if (hi > n) hi = n;
        q[k].from = (uint32_t)lo; q[k].n = (uint32_t)(hi - lo);
        for (uint32_t i = 0; i < q[k].n; i++) sum += w[i] = xi_kernel(way, (lo + i + 0.5 - mid) / z);
        if (sum == 0) { q[k].from = (uint32_t)mid < n ? (uint32_t)mid : n - 1; q[k].n = 1; w[0] = sum = 1; }
        for (uint32_t i = 0; i < q[k].n; i++) w[i] /= sum;
    }
    return q;
}
static int xi_size(XCtx *c, const XGim *g, uint32_t w, uint32_t h, int way, XGim *o) {
    XGim t; const uint32_t ch = g->ch;
    if (xg_new(c, g, w, h, ch, g->frames, o)) return -1;
    XiReach *x = xi_reach(c, g->w, w, way), *y = xi_reach(c, g->h, h, way); if (!x || !y || xg_new(c, g, w, g->h, ch, 1, &t)) return c->code ? -1 : x_big(c);
    for (uint32_t f = 0; f < g->frames; f++) {
        for (uint32_t i = 0; i < g->h; i++) for (uint32_t j = 0; j < w; j++) { const double *s = xi_at(g, f, i, x[j].from); double *d = xi_at(&t, 0, i, j); for (uint32_t k = 0; k < ch; k++) { double z = 0; for (uint32_t q = 0; q < x[j].n; q++) z += x[j].w[q] * s[q * ch + k]; d[k] = z; } }
        const uint64_t line = (uint64_t)w * ch;
        for (uint32_t i = 0; i < h; i++) { double *d = xi_at(o, f, i, 0); for (uint32_t q = 0; q < y[i].n; q++) { const double *s = xi_at(&t, 0, y[i].from + q, 0), v = y[i].w[q]; for (uint64_t k = 0; k < line; k++) d[k] += v * s[k]; } }
    }
    return 0;
}
/* the numbers at a place between others, 0 outside */
static void xi_spot(const XGim *g, uint32_t f, double x, double y, int way, double *d) {
    const uint32_t ch = g->ch; memset(d, 0, ch * 8);
    if (way == XI_NEAREST) { const double i = floor(x + 0.5), j = floor(y + 0.5); if (i >= 0 && j >= 0 && i < g->w && j < g->h) memcpy(d, xi_at(g, f, (int64_t)j, (int64_t)i), ch * 8); return; }
    if (!(x > -1 && y > -1 && x < g->w && y < g->h)) return;
    const int r = way == XI_CUBIC ? 2 : way == XI_LANCZOS ? 3 : 1; const int64_t i = (int64_t)floor(x), j = (int64_t)floor(y); double wx[6], wy[6], sx = 0, sy = 0;
    if (way != XI_CUBIC && way != XI_LANCZOS) way = XI_LINEAR;
    for (int k = 0; k < 2 * r; k++) { sx += wx[k] = xi_kernel(way, x - (double)(i - r + 1 + k)); sy += wy[k] = xi_kernel(way, y - (double)(j - r + 1 + k)); }
    for (int k = 0; k < 2 * r; k++) { const int64_t v = j - r + 1 + k; if (v < 0 || v >= g->h) continue; for (int l = 0; l < 2 * r; l++) { const int64_t u = i - r + 1 + l; if (u < 0 || u >= g->w) continue; const double *s = xi_at(g, f, v, u), z = wx[l] * wy[k] / (sx * sy); for (uint32_t q = 0; q < ch; q++) d[q] += z * s[q]; } }
}
enum { XI_RESIZE, XI_SCALE, XI_CROP, XI_PAD, XI_ROTATE, XI_FLIP, XI_WARP };
static int xi_place(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g, r; double v[6] = {0}; int way = XI_CUBIC;
    if (xg_picture(c, a, &g)) return -1;
    switch (how) {
    case XI_RESIZE: case XI_SCALE: {
        double w, h; if (xi_more(c, a, n, 1, v, how == XI_RESIZE ? 2 : 1) || (n > (how == XI_RESIZE ? 3u : 2u) && xi_way(c, &a[n - 1], &way))) return -1;
        w = v[0]; h = v[1];
        if (how == XI_SCALE) { if (!(v[0] > 0)) return x_no(c, VU_E_DATA, "the factor must be above 0"); w = fmax(1, floor(g.w * v[0] + 0.5)); h = fmax(1, floor(g.h * v[0] + 0.5)); }
        if (w == 0) w = fmax(1, floor(g.w * h / g.h + 0.5)); else if (h == 0) h = fmax(1, floor(g.h * w / g.w + 0.5));      /* 0: as the other side asks for */
        if (!(w >= 1 && h >= 1 && w <= 65535 && h <= 65535)) return x_no(c, VU_E_DATA, "a picture has 1 to 65535 places in a line");
        if (xi_size(c, &g, (uint32_t)w, (uint32_t)h, way, &r)) return -1;
        break;
    }
    case XI_CROP: {                                                  /* x, y, width, height: what of it lies in the picture */
        if (xi_more(c, a, n, 1, v, 4)) return -1;
        double x = trunc(v[0]), y = trunc(v[1]), x2 = x + trunc(v[2]), y2 = y + trunc(v[3]); if (x < 0) x = 0; if (y < 0) y = 0; if (x2 > g.w) x2 = g.w; if (y2 > g.h) y2 = g.h;
        if (!(x < x2 && y < y2)) return x_no(c, VU_E_DATA, "nothing of the picture lies there: it has %u x %u places", g.w, g.h);
        if (xg_new(c, &g, (uint32_t)(x2 - x), (uint32_t)(y2 - y), g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < r.h; i++) memcpy(xi_at(&r, f, i, 0), xi_at(&g, f, (int64_t)y + i, (int64_t)x), (size_t)r.w * r.ch * 8);
        break;
    }
    case XI_PAD: {                                                   /* top, right, bottom, left, "constant" | "reflect" | "edge", value */
        char w[16] = "constant"; double fill = 0; if (xi_more(c, a, n, 1, v, 4) || (n > 5 && xi_word(c, &a[5], w)) || (n > 6 && xl_float(c, &a[6], &fill))) return -1;
        for (int k = 0; k < 4; k++) if (!(v[k] >= 0 && v[k] <= 65535)) return x_no(c, VU_E_DATA, "a border has 0 to 65535 places");
        const int edge = !strcmp(w, "edge"), mirror = !strcmp(w, "reflect"); if (!edge && !mirror && strcmp(w, "constant")) return x_no(c, VU_E_DATA, "'%s' is none of constant, reflect, edge", w);
        const int64_t t = (int64_t)v[0], l = (int64_t)v[3];
        if (xg_new(c, &g, g.w + (uint32_t)v[1] + (uint32_t)l, g.h + (uint32_t)t + (uint32_t)v[2], g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t i = 0; i < r.h; i++) for (int64_t j = 0; j < r.w; j++) {
            int64_t y = i - t, x = j - l; double *d = xi_at(&r, f, i, j); const int in = y >= 0 && x >= 0 && y < g.h && x < g.w;
            if (!in && !edge && !mirror) { for (uint32_t k = 0; k < g.ch; k++) d[k] = fill; continue; }
            if (edge) { y = y < 0 ? 0 : y >= g.h ? g.h - 1 : y; x = x < 0 ? 0 : x >= g.w ? g.w - 1 : x; } else { y = xi_mirror(y, g.h); x = xi_mirror(x, g.w); }
            memcpy(d, xi_at(&g, f, y, x), g.ch * 8);
        }
        break;
    }
    case XI_FLIP: {
        char w[16]; if (xi_word(c, &a[1], w)) return -1;
        const int h = !strcmp(w, "h"), u = !strcmp(w, "v"); if (!h && !u) return x_no(c, VU_E_DATA, "FLIP needs \"h\" (left and right) or \"v\" (top and bottom)");
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < g.h; i++) { const uint32_t y = u ? g.h - 1 - i : i; if (u) { memcpy(xi_at(&r, f, i, 0), xi_at(&g, f, y, 0), (size_t)g.w * g.ch * 8); continue; } for (uint32_t j = 0; j < g.w; j++) memcpy(xi_at(&r, f, i, j), xi_at(&g, f, i, g.w - 1 - j), g.ch * 8); }
        break;
    }
    case XI_ROTATE: {                                                /* degrees against the clock, whether it may become larger (true), way */
        double t; XVal b; int grow = 1; way = XI_LINEAR;
        if (xl_float(c, &a[1], &t) || (n > 2 && x_cast(c, &a[2], XV_BOOL, 0, &b)) || (n > 3 && xi_way(c, &a[3], &way))) return -1;
        if (n > 2) grow = b.v.i != 0;
        t = fmod(t, 360); if (t < 0) t += 360;
        const int q = fmod(t, 90) == 0 && (grow || t == 180 || t == 0) ? (int)(t / 90) : -1;
        if (q >= 0) {                                                /* by quarters nothing is lost */
            if (xg_new(c, &g, q & 1 ? g.h : g.w, q & 1 ? g.w : g.h, g.ch, g.frames, &r)) return -1;
            for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < r.h; i++) for (uint32_t j = 0; j < r.w; j++) memcpy(xi_at(&r, f, i, j), q == 0 ? xi_at(&g, f, i, j) : q == 1 ? xi_at(&g, f, j, g.w - 1 - i) : q == 2 ? xi_at(&g, f, g.h - 1 - i, g.w - 1 - j) : xi_at(&g, f, g.h - 1 - j, i), g.ch * 8);
            break;
        }
        const double u = t * 3.14159265358979323846 / 180, co = cos(u), si = sin(u); uint32_t w = g.w, h = g.h;
        if (grow) { w = (uint32_t)ceil(fabs(g.w * co) + fabs(g.h * si) - 1e-9); h = (uint32_t)ceil(fabs(g.w * si) + fabs(g.h * co) - 1e-9); }
        if (xg_new(c, &g, w, h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) { const double x = j + 0.5 - w / 2.0, y = i + 0.5 - h / 2.0; xi_spot(&g, f, x * co - y * si + g.w / 2.0 - 0.5, x * si + y * co + g.h / 2.0 - 0.5, way, xi_at(&r, f, i, j)); }
        break;
    }
    default: {                                                       /* a 3 x 3 matrix that says where every place goes; width and height of the result */
        XTen m; uint32_t at[3]; double b[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; v[0] = g.w; v[1] = g.h;
        if (xq_two(c, &a[1], &m) || xi_more(c, a, n, 2, v, 2)) return -1;
        if (m.n == 6 && m.shape[0] == 2) { double *w = (double *)xm_get(c->mem, 72); if (!w) return x_big(c); memcpy(w, m.v, 48); w[6] = w[7] = 0; w[8] = 1; m.v = w; } else if (m.shape[0] != 3 || m.shape[1] != 3) return x_no(c, VU_E_DATA, "WARP needs a matrix of 3 x 3 (or 2 x 3) numbers");
        if (!(v[0] >= 1 && v[1] >= 1 && v[0] <= 65535 && v[1] <= 65535)) return x_no(c, VU_E_DATA, "a picture has 1 to 65535 places in a line");
        if (!xq_lu(m.v, 3, 3, at)) return x_no(c, VU_E_DATA, "the matrix is singular");
        double inv[9]; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { inv[3 * i + j] = b[3 * at[i] + (uint32_t)j]; for (int k = 0; k < i; k++) inv[3 * i + j] -= m.v[3 * i + k] * inv[3 * k + j]; }
        for (int i = 2; i >= 0; i--) for (int j = 0; j < 3; j++) { for (int k = i + 1; k < 3; k++) inv[3 * i + j] -= m.v[3 * i + k] * inv[3 * k + j]; inv[3 * i + j] /= m.v[4 * i]; }
        if (xg_new(c, &g, (uint32_t)v[0], (uint32_t)v[1], g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < r.h; i++) for (uint32_t j = 0; j < r.w; j++) { const double z = inv[6] * j + inv[7] * i + inv[8]; if (z != 0) xi_spot(&g, f, (inv[0] * j + inv[1] * i + inv[2]) / z, (inv[3] * j + inv[4] * i + inv[5]) / z, XI_LINEAR, xi_at(&r, f, i, j)); }
    }
    }
    return xg_give(c, &r, o);
}

/* ---------------------------------------------------------------- filters */

/* one line of weights over the lines and one over the columns; kx, ky: 2 r + 1 of them */
static int xi_lines(XCtx *c, const XGim *g, const double *kx, uint32_t rx, const double *ky, uint32_t ry, XGim *o) {
    XGim t; const uint32_t ch = g->ch; const uint64_t line = (uint64_t)g->w * ch;
    if (xg_new(c, g, g->w, g->h, ch, 1, &t) || xg_new(c, g, g->w, g->h, ch, g->frames, o)) return -1;
    for (uint32_t f = 0; f < g->frames; f++) {
        memset(t.v, 0, (size_t)(line * g->h) * 8);
        for (uint32_t i = 0; i < g->h; i++) { double *d = xi_at(&t, 0, i, 0); const double *s = xi_at(g, f, i, 0);
            for (uint32_t q = 0; q <= 2 * rx; q++) { const double w = kx[q]; const int64_t by = (int64_t)q - rx, lo = by < 0 ? -by : 0, hi = by > 0 ? (int64_t)g->w - by : g->w; if (w == 0) continue;
                for (int64_t j = 0; j < lo && j < g->w; j++) { const double *z = s + xi_mirror(j + by, g->w) * ch; for (uint32_t k = 0; k < ch; k++) d[(uint64_t)j * ch + k] += w * z[k]; }
                if (hi > lo) { const double *z = s + (lo + by) * ch; double *e = d + lo * ch; const int64_t m = (hi - lo) * ch; for (int64_t k = 0; k < m; k++) e[k] += w * z[k]; }
                for (int64_t j = hi > lo ? hi : lo; j < g->w; j++) { const double *z = s + xi_mirror(j + by, g->w) * ch; for (uint32_t k = 0; k < ch; k++) d[(uint64_t)j * ch + k] += w * z[k]; } } }
        for (uint32_t i = 0; i < g->h; i++) { double *d = xi_at(o, f, i, 0); for (uint32_t q = 0; q <= 2 * ry; q++) { const double *s = xi_at(&t, 0, xi_mirror((int64_t)i + q - ry, g->h), 0), w = ky[q]; if (w != 0) for (uint64_t k = 0; k < line; k++) d[k] += w * s[k]; } }
    }
    return 0;
}
/* any matrix of kh x kw weights, its middle on the place; it is not turned round, as the frameworks for networks have it */
static int xi_matrix(XCtx *c, const XGim *g, const double *k, uint32_t kh, uint32_t kw, XGim *o) {
    if (xg_new(c, g, g->w, g->h, g->ch, g->frames, o)) return -1;
    if ((double)g->w * g->h * g->ch * g->frames * kh * kw > 2e11) return x_no(c, VU_E_LIMIT, "this matrix is too large for this picture");
    for (uint32_t f = 0; f < g->frames; f++) for (int64_t i = 0; i < g->h; i++) for (uint32_t a = 0; a < kh; a++) { const int64_t y = xi_mirror(i + a - kh / 2, g->h); for (uint32_t b = 0; b < kw; b++) { const double w = k[(uint64_t)a * kw + b]; if (w == 0) continue; const int64_t by = (int64_t)b - kw / 2; double *d = xi_at(o, f, i, 0);
        for (int64_t j = 0; j < g->w; j++, d += g->ch) { const int64_t x = j + by; const double *s = xi_at(g, f, y, x >= 0 && x < g->w ? x : xi_mirror(x, g->w)); for (uint32_t q = 0; q < g->ch; q++) d[q] += w * s[q]; } } }
    return 0;
}
static int xi_bell(XCtx *c, const XGim *g, double sigma, uint32_t r, XGim *o) {
    double *k = (double *)xm_get(c->mem, (2 * (uint64_t)r + 1) * 8), s = 0; if (!k) return x_big(c);
    for (uint32_t q = 0; q <= 2 * r; q++) { const double x = (double)q - r; s += k[q] = exp(-x * x / (2 * sigma * sigma)); }
    for (uint32_t q = 0; q <= 2 * r; q++) k[q] /= s;
    return xi_lines(c, g, k, r, k, r, o);
}
/* the largest (or smallest) number of size places in a row, for every place, with one look at each: at p, step apart */
static void xi_top(const double *p, double *d, uint64_t step, int64_t n, int64_t before, int64_t after, int least, int64_t *q) {
    int64_t a = 0, b = 0;
    for (int64_t k = 0, in = 0; k < n; k++) {
        for (; in < n && in <= k + after; in++) { const double v = p[(uint64_t)in * step]; while (b > a && (least ? p[(uint64_t)q[b - 1] * step] >= v : p[(uint64_t)q[b - 1] * step] <= v)) b--; q[b++] = in; }
        while (q[a] < k - before) a++;
        d[(uint64_t)k * step] = p[(uint64_t)q[a] * step];
    }
}
static int xi_reachs(XCtx *c, const XGim *g, uint32_t size, int least, XGim *o) {
    XGim t; int64_t *q = (int64_t *)xm_get(c->mem, ((uint64_t)(g->w > g->h ? g->w : g->h) + 1) * 8); const int64_t lo = (int64_t)(size - 1) / 2, hi = (int64_t)size / 2;
    if (!q) return x_big(c);
    if (xg_new(c, g, g->w, g->h, g->ch, 1, &t) || xg_new(c, g, g->w, g->h, g->ch, g->frames, o)) return -1;
    for (uint32_t f = 0; f < g->frames; f++) for (uint32_t k = 0; k < g->ch; k++) { for (uint32_t i = 0; i < g->h; i++) xi_top(xi_at(g, f, i, 0) + k, xi_at(&t, 0, i, 0) + k, g->ch, g->w, lo, hi, least, q); for (uint32_t j = 0; j < g->w; j++) xi_top(xi_at(&t, 0, 0, j) + k, xi_at(o, f, 0, j) + k, (uint64_t)g->w * g->ch, g->h, lo, hi, least, q); }
    return 0;
}
static double xi_middle(double *v, uint32_t n) {                     /* the one in the middle, without sorting all */
    uint32_t lo = 0, hi = n - 1; const uint32_t k = n / 2;
    while (lo < hi) { const double p = v[k]; uint32_t i = lo, j = hi; for (;;) { while (v[i] < p) i++; while (p < v[j]) j--; if (i <= j) { const double z = v[i]; v[i] = v[j]; v[j] = z; i++; if (!j) break; j--; } if (i > j) break; } if (j < k) lo = i; if (k < i) hi = j; }
    return v[k];
}
static void xi_slope(const XGim *g, uint32_t f, uint32_t k, int64_t i, int64_t j, double *x, double *y) {      /* Sobel, 3 x 3 */
    double v[3][3]; for (int p = 0; p < 3; p++) for (int q = 0; q < 3; q++) v[p][q] = xi_at(g, f, xi_mirror(i + p - 1, g->h), xi_mirror(j + q - 1, g->w))[k];
    *x = v[0][2] + 2 * v[1][2] + v[2][2] - v[0][0] - 2 * v[1][0] - v[2][0]; *y = v[2][0] + 2 * v[2][1] + v[2][2] - v[0][0] - 2 * v[0][1] - v[0][2];
}
enum { XI_BOX, XI_GAUSS, XI_MEDIAN, XI_BILATERAL, XI_MOTION, XI_RADIAL, XI_SHARPEN, XI_UNSHARP, XI_SOBEL, XI_LAPLACE, XI_CANNY, XI_CONVOLVE, XI_ERODE, XI_DILATE, XI_OPEN, XI_CLOSE, XI_FREQ };
static int xi_filter(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g, r, t; double v[4] = {0};
    if (xg_picture(c, a, &g)) return -1;
    if (how != XI_SOBEL && how != XI_CONVOLVE && how != XI_FREQ && xi_more(c, a, n, 1, v, 4)) return -1;
    const uint32_t most = g.w > g.h ? g.w : g.h; const uint64_t all = (uint64_t)g.frames * g.w * g.h * g.ch;
    if ((how == XI_MEDIAN || how >= XI_ERODE) && how != XI_FREQ && (!(v[0] >= 1 && v[0] <= 4095) || v[0] != trunc(v[0]))) return x_no(c, VU_E_DATA, "the size is a whole number from 1");
    switch (how) {
    case XI_BOX: {
        if (!(v[0] >= 0 && v[0] <= most)) return x_no(c, VU_E_DATA, "the radius is a number from 0 to the size of the picture");
        const uint32_t s = (uint32_t)v[0]; double *k = (double *)xm_get(c->mem, (2 * (uint64_t)s + 1) * 8); if (!k) return x_big(c);
        for (uint32_t q = 0; q <= 2 * s; q++) k[q] = 1.0 / (2 * s + 1);
        if (xi_lines(c, &g, k, s, k, s, &r)) return -1;
        break;
    }
    case XI_GAUSS: case XI_UNSHARP: {
        if (!(v[0] > 0 && v[0] <= most)) return x_no(c, VU_E_DATA, "sigma is a number above 0");
        const uint32_t s = how == XI_GAUSS && v[1] >= 1 ? (uint32_t)v[1] / 2 : (uint32_t)ceil(3 * v[0]);
        if (xi_bell(c, &g, v[0], s, &r)) return -1;
        if (how == XI_UNSHARP) for (uint64_t k = 0; k < all; k++) { const double d = g.v[k] - r.v[k]; r.v[k] = fabs(d) >= v[2] ? g.v[k] + v[1] * d : g.v[k]; }
        break;
    }
    case XI_MEDIAN: {
        const uint32_t s = (uint32_t)v[0]; if (!(s & 1) || s > 101) return x_no(c, VU_E_DATA, "the size for MEDIAN is an odd number to 101");
        double *w = (double *)xm_get(c->mem, (uint64_t)s * s * 8); if (!w) return x_big(c);
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) for (uint32_t k = 0; k < g.ch; k++) { uint32_t m = 0; for (uint32_t p = 0; p < s; p++) { const int64_t y = xi_mirror(i + p - s / 2, g.h); for (uint32_t q = 0; q < s; q++) w[m++] = xi_at(&g, f, y, xi_mirror(j + q - s / 2, g.w))[k]; } xi_at(&r, f, i, j)[k] = xi_middle(w, m); }
        break;
    }
    case XI_BILATERAL: {                                             /* size, sigma of colour, sigma of place: near and alike */
        const int64_t s = (int64_t)v[0] / 2; if (!(v[0] >= 1 && v[0] <= 101 && v[1] > 0 && v[2] > 0)) return x_no(c, VU_E_DATA, "BILATERAL needs a size to 101 and two sigmas above 0");
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        const double cc = -0.5 / (v[1] * v[1]), cs = -0.5 / (v[2] * v[2]); const uint32_t m = xi_colours(&g);
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) {
            const double *me = xi_at(&g, f, i, j); double *d = xi_at(&r, f, i, j), sum = 0;
            for (int64_t p = -s; p <= s; p++) for (int64_t q = -s; q <= s; q++) { if (p * p + q * q > s * s) continue; const double *z = xi_at(&g, f, xi_mirror(i + p, g.h), xi_mirror(j + q, g.w)); double e = 0; for (uint32_t k = 0; k < m; k++) e += fabs(z[k] - me[k]); const double w = exp(e * e * cc + (double)(p * p + q * q) * cs); sum += w; for (uint32_t k = 0; k < g.ch; k++) d[k] += w * z[k]; }
            for (uint32_t k = 0; k < g.ch; k++) d[k] /= sum;
        }
        break;
    }
    case XI_MOTION: {                                                /* length, degrees: a line of so many places */
        if (!(v[0] >= 1 && v[0] <= 501)) return x_no(c, VU_E_DATA, "the length is a number from 1 to 501");
        const double u = v[1] * 3.14159265358979323846 / 180, co = cos(u), si = sin(u); const uint32_t m = (uint32_t)v[0], h = m / 2, s = 2 * h + 1; double *k = (double *)xm_get(c->mem, (uint64_t)s * s * 8); if (!k) return x_big(c);
        memset(k, 0, (size_t)s * s * 8);
        for (uint32_t q = 0; q < m; q++) { const double e = q - (m - 1) / 2.0; k[(uint64_t)(int64_t)nearbyint(h - e * si) * s + (uint64_t)(int64_t)nearbyint(h + e * co)] += 1.0 / m; }
        if (xi_matrix(c, &g, k, s, s, &r)) return -1;
        break;
    }
    case XI_RADIAL:                                                  /* x, y of the middle, strength 0 .. 1: every place becomes the mean of the way towards the middle */
        if (!(v[2] >= 0 && v[2] <= 1)) return x_no(c, VU_E_DATA, "the strength is a number from 0 to 1");
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 0; i < g.h; i++) for (uint32_t j = 0; j < g.w; j++) {
            const double dx = v[0] - j, dy = v[1] - i; double z[4], *d = xi_at(&r, f, i, j); uint32_t m = (uint32_t)ceil(fmax(fabs(dx), fabs(dy)) * v[2]) + 1, got = 0; if (m > 64) m = 64;
            for (uint32_t q = 0; q < m; q++) { const double e = m > 1 ? v[2] * q / (m - 1) : 0, x = j + dx * e, y = i + dy * e; if (x < 0 || y < 0 || x > g.w - 1.0 || y > g.h - 1.0) continue; xi_spot(&g, f, x, y, XI_LINEAR, z); got++; for (uint32_t k = 0; k < g.ch; k++) d[k] += z[k]; }
            for (uint32_t k = 0; k < g.ch; k++) d[k] /= got ? got : 1;
        }
        break;
    case XI_SHARPEN: { const double s = n > 1 ? v[0] : 1, k[9] = {0, -s, 0, -s, 1 + 4 * s, -s, 0, -s, 0}; if (xi_matrix(c, &g, k, 3, 3, &r)) return -1; break; }
    case XI_LAPLACE: { static const double k3[9] = {0, 1, 0, 1, -4, 1, 0, 1, 0}, k5[25] = {0, 0, 1, 0, 0, 0, 1, 2, 1, 0, 1, 2, -16, 2, 1, 0, 1, 2, 1, 0, 0, 0, 1, 0, 0}; const int five = v[0] == 5; if (n > 1 && v[0] != 3 && !five) return x_no(c, VU_E_DATA, "the size for LAPLACIAN is 3 or 5"); if (xi_matrix(c, &g, five ? k5 : k3, five ? 5 : 3, five ? 5 : 3, &r)) return -1; if (g.whole || g.file) for (uint64_t k = 0; k < all; k++) r.v[k] = fabs(r.v[k]); break; }
    case XI_SOBEL: {
        char w[16] = "both"; if (n > 1 && xi_word(c, &a[1], w)) return -1;
        const int x = !strcmp(w, "x"), y = !strcmp(w, "y"); if (!x && !y && strcmp(w, "both")) return x_no(c, VU_E_DATA, "'%s' is none of both, x, y", w);
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        for (uint32_t f = 0; f < g.frames; f++) for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) for (uint32_t k = 0; k < g.ch; k++) { double p, q; xi_slope(&g, f, k, i, j, &p, &q); xi_at(&r, f, i, j)[k] = x ? (g.whole || g.file ? fabs(p) : p) : y ? (g.whole || g.file ? fabs(q) : q) : hypot(p, q); }
        break;
    }
    case XI_CANNY: {
        if (!(v[0] >= 0 && v[1] >= v[0])) return x_no(c, VU_E_DATA, "CANNY needs a low and a high threshold");
        if (xi_grey_of(c, &g, &t) || xg_new(c, &t, g.w, g.h, 1, g.frames, &r)) return -1;
        double *m = (double *)xm_get(c->mem, (uint64_t)g.w * g.h * 24), *dx, *dy; uint64_t *stack = (uint64_t *)xm_get(c->mem, (uint64_t)g.w * g.h * 8 + 8); if (!m || !stack) return x_big(c);
        dx = m + (uint64_t)g.w * g.h; dy = dx + (uint64_t)g.w * g.h;
        for (uint32_t f = 0; f < g.frames; f++) {
            uint64_t top = 0; double *d = xi_at(&r, f, 0, 0);
            for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) { const uint64_t k = (uint64_t)(i * g.w + j); xi_slope(&t, f, 0, i, j, &dx[k], &dy[k]); m[k] = hypot(dx[k], dy[k]); }
            for (int64_t i = 0; i < g.h; i++) for (int64_t j = 0; j < g.w; j++) {      /* 1: may be an edge, white: is one */
                const uint64_t k = (uint64_t)(i * g.w + j); if (m[k] <= v[0]) continue;
                const double x = fabs(dx[k]), y = fabs(dy[k]); const int s = (dx[k] < 0) != (dy[k] < 0) ? -1 : 1; const int64_t p = y > 2.414213562 * x ? 1 : y < 0.414213562 * x ? 0 : 1, q = y > 2.414213562 * x ? 0 : y < 0.414213562 * x ? 1 : s;
                const double u = i - p >= 0 && j - q >= 0 && j - q < g.w ? m[(uint64_t)((i - p) * g.w + j - q)] : 0, w = i + p < g.h && j + q >= 0 && j + q < g.w ? m[(uint64_t)((i + p) * g.w + j + q)] : 0;
                if (!(m[k] > u && m[k] >= w)) continue;
                if (m[k] > v[1]) { d[k] = t.top; stack[top++] = k; } else d[k] = -1;
            }
            while (top) { const uint64_t k = stack[--top]; const int64_t i = (int64_t)(k / g.w), j = (int64_t)(k % g.w); for (int64_t p = i ? i - 1 : 0; p <= i + 1 && p < g.h; p++) for (int64_t q = j ? j - 1 : 0; q <= j + 1 && q < g.w; q++) { const uint64_t z = (uint64_t)(p * g.w + q); if (d[z] == -1) { d[z] = t.top; stack[top++] = z; } } }
            for (uint64_t k = 0; k < (uint64_t)g.w * g.h; k++) if (d[k] < 0) d[k] = 0;
        }
        break;
    }
    case XI_CONVOLVE: { XTen k; if (xq_two(c, &a[1], &k)) return -1; if (xi_matrix(c, &g, k.v, k.shape[0], k.shape[1], &r)) return -1; break; }
    case XI_ERODE: case XI_DILATE: if (xi_reachs(c, &g, (uint32_t)v[0], how == XI_ERODE, &r)) return -1; break;
    case XI_OPEN: case XI_CLOSE: if (xi_reachs(c, &g, (uint32_t)v[0], how == XI_OPEN, &t) || xi_reachs(c, &t, (uint32_t)v[0], how == XI_CLOSE, &r)) return -1; break;
    default: {                                                       /* a mask of the size of the picture, the slowest frequency in its middle */
        XTen m, x; if (xq_two(c, &a[1], &m)) return -1;
        if (m.shape[0] != g.h || m.shape[1] != g.w) return x_no(c, VU_E_DATA, "the mask must have the size of the picture, %u x %u", g.h, g.w);
        if (xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r) || xq_line(c, most, 1, &x)) return -1;
        double *re = (double *)xm_get(c->mem, (uint64_t)g.w * g.h * 16), *im = re + (uint64_t)g.w * g.h; if (!re) return x_big(c);
        for (uint32_t f = 0; f < g.frames; f++) for (uint32_t k = 0; k < g.ch; k++) {
            for (uint64_t i = 0; i < (uint64_t)g.w * g.h; i++) { re[i] = xi_at(&g, f, 0, 0)[i * g.ch + k]; im[i] = 0; }
            for (int back = 0; back < 2; back++) {
                for (uint32_t i = 0; i < g.h; i++) xq_fft(re + (uint64_t)i * g.w, im + (uint64_t)i * g.w, g.w, back);
                for (uint32_t j = 0; j < g.w; j++) { for (uint32_t i = 0; i < g.h; i++) { x.v[i] = re[(uint64_t)i * g.w + j]; x.im[i] = im[(uint64_t)i * g.w + j]; } xq_fft(x.v, x.im, g.h, back); for (uint32_t i = 0; i < g.h; i++) { re[(uint64_t)i * g.w + j] = x.v[i]; im[(uint64_t)i * g.w + j] = x.im[i]; } }
                if (!back) for (uint32_t i = 0; i < g.h; i++) for (uint32_t j = 0; j < g.w; j++) { const double w = m.v[(uint64_t)((i + g.h / 2) % g.h) * g.w + (j + g.w / 2) % g.w]; re[(uint64_t)i * g.w + j] *= w; im[(uint64_t)i * g.w + j] *= w; }
            }
            for (uint64_t i = 0; i < (uint64_t)g.w * g.h; i++) xi_at(&r, f, 0, 0)[i * g.ch + k] = re[i];
        }
    }
    }
    if ((g.ch == 2 || g.ch == 4) && r.ch == g.ch && (how == XI_SHARPEN || how == XI_LAPLACE || how == XI_SOBEL || how == XI_UNSHARP)) for (uint64_t k = g.ch - 1; k < all; k += g.ch) r.v[k] = g.v[k];      /* edges of what is seen through are none */
    return xg_give(c, &r, o);
}

/* ---------------------------------------------------------------- colours */

enum { XC_RGB, XC_BGR, XC_RGBA, XC_GRAY, XC_HSV, XC_HSL, XC_LAB, XC_YUV, XC_YCC, XC_CMYK };
static int xi_space(XCtx *c, const XVal *a, int *s) {
    static const char *const w[] = {"rgb", "bgr", "rgba", "gray", "hsv", "hsl", "lab", "yuv", "ycbcr", "cmyk"}; char t[16]; if (xi_word(c, a, t)) return -1;
    for (int k = 0; k < 10; k++) if (!strcmp(t, w[k])) { *s = k; return 0; }
    if (!strcmp(t, "grey")) { *s = XC_GRAY; return 0; }
    return x_no(c, VU_E_DATA, "'%s' is none of RGB, BGR, RGBA, GRAY, HSV, HSL, LAB, YUV, YCbCr, CMYK", t);
}
/* r, g, b: 0 .. 1; h: degrees; s, v, l: 0 .. 1 */
static void xi_hue_of(const double *p, int light, double *h, double *s, double *v) { const double hi = fmax(p[0], fmax(p[1], p[2])), lo = fmin(p[0], fmin(p[1], p[2])), d = hi - lo; *h = d == 0 ? 0 : hi == p[0] ? 60 * fmod((p[1] - p[2]) / d + 6, 6) : hi == p[1] ? 60 * ((p[2] - p[0]) / d + 2) : 60 * ((p[0] - p[1]) / d + 4); if (!light) { *v = hi; *s = hi == 0 ? 0 : d / hi; } else { *v = (hi + lo) / 2; *s = d == 0 ? 0 : d / (1 - fabs(2 * *v - 1)); } }
static void xi_of_hue(double h, double s, double v, int light, double *p) { const double ch = light ? (1 - fabs(2 * v - 1)) * s : v * s, q = fmod(fmod(h, 360) + 360, 360) / 60, x = ch * (1 - fabs(fmod(q, 2) - 1)), m = light ? v - ch / 2 : v - ch; static const uint8_t w[6][3] = {{2, 1, 0}, {1, 2, 0}, {0, 2, 1}, {0, 1, 2}, {1, 0, 2}, {2, 0, 1}}; const int k = (int)q % 6; for (int i = 0; i < 3; i++) p[i] = m + (w[k][i] == 2 ? ch : w[k][i] == 1 ? x : 0); }
static double xi_line(double v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
static double xi_curve(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055; }
static double xi_cube(double t) { return t > 216.0 / 24389 ? cbrt(t) : (24389.0 / 27 * t + 16) / 116; }
static double xi_uncube(double t) { const double z = t * t * t; return z > 216.0 / 24389 ? z : (116 * t - 16) / (24389.0 / 27); }
/* one place from r, g, b (0 .. 1) into another space. YCbCr, YUV: 0 .. 1, the middle 0.5; LAB: 0 .. 100 and about -128 .. 127 (D65); CMYK: 0 .. 1 */
static void xi_into(int to, const double *p, double *d) {
    switch (to) {
    case XC_GRAY: d[0] = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]; break;
    case XC_HSV: case XC_HSL: xi_hue_of(p, to == XC_HSL, &d[0], &d[1], &d[2]); break;
    case XC_YUV: case XC_YCC: { const double y = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2], u = (p[2] - y) / 1.772, v = (p[0] - y) / 1.402; d[0] = y; d[1] = to == XC_YCC ? u + 0.5 : 0.872 * u; d[2] = to == XC_YCC ? v + 0.5 : 1.23 * v; break; }
    case XC_LAB: { const double r = xi_line(p[0]), g = xi_line(p[1]), b = xi_line(p[2]), x = xi_cube((0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047), y = xi_cube(0.2126729 * r + 0.7151522 * g + 0.0721750 * b), z = xi_cube((0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883); d[0] = 116 * y - 16; d[1] = 500 * (x - y); d[2] = 200 * (y - z); break; }
    case XC_CMYK: { const double k = 1 - fmax(p[0], fmax(p[1], p[2])); for (int i = 0; i < 3; i++) d[i] = k >= 1 ? 0 : (1 - p[i] - k) / (1 - k); d[3] = k; break; }
    case XC_BGR: d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; break;
    default: memcpy(d, p, 24);
    }
}
static void xi_out_of(int from, const double *p, double *d) {
    switch (from) {
    case XC_GRAY: d[0] = d[1] = d[2] = p[0]; break;
    case XC_HSV: case XC_HSL: xi_of_hue(p[0], p[1], p[2], from == XC_HSL, d); break;
    case XC_YUV: case XC_YCC: { const double u = from == XC_YCC ? p[1] - 0.5 : p[1] / 0.872, v = from == XC_YCC ? p[2] - 0.5 : p[2] / 1.23; d[0] = p[0] + 1.402 * v; d[2] = p[0] + 1.772 * u; d[1] = (p[0] - 0.299 * d[0] - 0.114 * d[2]) / 0.587; break; }
    case XC_LAB: { const double fy = (p[0] + 16) / 116, x = 0.95047 * xi_uncube(fy + p[1] / 500), y = xi_uncube(fy), z = 1.08883 * xi_uncube(fy - p[2] / 200); d[0] = xi_curve(3.2404542 * x - 1.5371385 * y - 0.4985314 * z); d[1] = xi_curve(-0.9692660 * x + 1.8760108 * y + 0.0415560 * z); d[2] = xi_curve(0.0556434 * x - 0.2040259 * y + 1.0572252 * z); break; }
    case XC_CMYK: for (int i = 0; i < 3; i++) d[i] = (1 - p[i]) * (1 - p[3]); break;
    case XC_BGR: d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; break;
    default: memcpy(d, p, 24);
    }
}
static int xi_level(const XGim *g, const double *p) { const double q = floor(xi_grey(g, p) * 255 / g->top + 0.5); return q < 0 ? 0 : q > 255 ? 255 : (int)q; }
static double xi_otsu(const double *h, uint32_t n) { double all = 0, sum = 0, w = 0, s = 0, best = -1; uint32_t at = 0; for (uint32_t k = 0; k < n; k++) { all += h[k]; sum += k * h[k]; } for (uint32_t k = 0; k < n; k++) { w += h[k]; s += k * h[k]; if (w == 0 || w == all) continue; const double d = s / w - (sum - s) / (all - w), v = w * (all - w) * d * d; if (v > best) { best = v; at = k; } } return at; }
enum { XI_CONVERT, XI_SPLIT, XI_BRIGHT, XI_CONTRAST, XI_GAMMA, XI_HUE, XI_SATURATE, XI_THRESHOLD, XI_HISTOGRAM, XI_EQUAL, XI_LUT, XI_GREY, XI_INVERT };
static int xi_colour(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g, r; double v[4] = {0};
    if (xg_picture(c, a, &g)) return -1;
    const uint64_t N = (uint64_t)g.frames * g.w * g.h; const uint32_t ch = g.ch, m = xi_colours(&g); const double top = g.top;
    switch (how) {
    case XI_GREY: if (xi_grey_of(c, &g, &r)) return -1; break;
    case XI_CONVERT: {                                               /* into, from ("RGB"). Files and whole numbers are 0 .. 255 there too, but HSV, HSL, LAB, YUV and CMYK come as numbers in their own units */
        static const uint8_t chs[] = {3, 3, 4, 1, 3, 3, 3, 3, 3, 4}; int to, from = ch < 3 ? XC_GRAY : XC_RGB; if (xi_space(c, &a[1], &to) || (n > 2 && xi_space(c, &a[2], &from))) return -1;
        if (from == XC_RGBA) from = XC_RGB;
        if (ch < chs[from]) return x_no(c, VU_E_DATA, "the picture has %u channels", ch);
        const int own = to == XC_HSV || to == XC_HSL || to == XC_LAB || to == XC_YUV || to == XC_CMYK, was = from == XC_HSV || from == XC_HSL || from == XC_LAB || from == XC_YUV || from == XC_CMYK; const double in = was ? 1 : 1 / top, white = was ? 255 : top;
        if (xg_new(c, &g, g.w, g.h, chs[to], g.frames, &r)) return -1;
        for (uint64_t k = 0; k < N; k++) { double p[4], q[3], *d = r.v + k * r.ch; for (uint32_t i = 0; i < ch; i++) p[i] = g.v[k * ch + i] * in; xi_out_of(from, p, q); xi_into(to, q, d); if (to == XC_RGBA) d[3] = from == XC_RGB && ch == 4 ? p[3] : from == XC_GRAY && ch == 2 ? p[1] : 1; if (!own) for (uint32_t i = 0; i < r.ch; i++) d[i] *= white; }
        if (own) { r.file = r.whole = 0; } else { r.top = white; if (was) r.whole = 1; }
        if (to == XC_GRAY) r.flat = 1;
        break;
    }
    case XI_SPLIT: {                                                 /* {"r": .., "g": .., "b": .., "a": ..}, or {"y": ..} */
        static const char *const w[4][4] = {{"y"}, {"y", "a"}, {"r", "g", "b"}, {"r", "g", "b", "a"}}; XTen t[4];
        for (uint32_t i = 0; i < ch; i++) { const uint32_t s[3] = {g.frames, g.h, g.w}; if (xq_new(c, g.film ? 3 : 2, g.film ? s : s + 1, 0, &t[i])) return -1; for (uint64_t k = 0; k < N; k++) t[i].v[k] = g.v[k * ch + i]; }
        return xq_parts(c, w[ch - 1], t, ch, o);
    }
    case XI_HISTOGRAM: {                                             /* one line for every channel */
        XTen t; int64_t bins = 256; if (n > 1 && xq_int(c, &a[1], 1, 65536, &bins)) return -1;
        if (xq_mat(c, ch, (uint32_t)bins, &t)) return -1;
        const double s = top <= 1 ? (double)bins : (double)bins / (top + 1);
        for (uint64_t k = 0; k < N * ch; k++) { double q = floor(g.v[k] * s); if (q < 0) q = 0; if (q >= (double)bins) q = (double)bins - 1; t.v[k % ch * (uint64_t)bins + (uint64_t)q]++; }
        return xq_out(c, &t, o);
    }
    case XI_THRESHOLD: {                                             /* threshold, white, "binary" | "otsu" | "adaptive" */
        char w[16] = "binary"; v[1] = top; if (xi_more(c, a, n, 1, v, 2) || (n > 3 && xi_word(c, &a[3], w)) || xi_grey_of(c, &g, &r)) return -1;
        const uint64_t one = (uint64_t)g.w * g.h;
        if (!strcmp(w, "adaptive")) { XGim q; double k[11]; for (int i = 0; i < 11; i++) k[i] = 1.0 / 11; if (xi_lines(c, &r, k, 5, k, 5, &q)) return -1; for (uint64_t i = 0; i < N; i++) r.v[i] = r.v[i] > q.v[i] - v[0] ? v[1] : 0; }      /* the mean of 11 x 11 around it, less the threshold */
        else if (!strcmp(w, "otsu")) for (uint32_t f = 0; f < g.frames; f++) { double h[256] = {0}, *p = r.v + f * one; for (uint64_t i = 0; i < one; i++) { const double q = floor(p[i] * 255 / top + 0.5); h[q < 0 ? 0 : q > 255 ? 255 : (int)q]++; } const double t = (xi_otsu(h, 256) + 0.5) * top / 255; for (uint64_t i = 0; i < one; i++) p[i] = p[i] > t ? v[1] : 0; }
        else if (!strcmp(w, "binary")) for (uint64_t i = 0; i < N; i++) r.v[i] = r.v[i] > v[0] ? v[1] : 0;
        else return x_no(c, VU_E_DATA, "'%s' is none of binary, otsu, adaptive", w);
        break;
    }
    case XI_EQUAL: {                                                 /* clahe true: in 8 x 8 parts, with a limit, so that noise does not grow */
        XVal b; int parts = 1; if (n > 1) { if (x_cast(c, &a[1], XV_BOOL, 0, &b)) return -1; if (b.v.i) parts = 8; }
        if (xg_new(c, &g, g.w, g.h, ch, g.frames, &r)) return -1;
        const uint32_t px = parts > (int)g.w ? g.w : (uint32_t)parts, py = parts > (int)g.h ? g.h : (uint32_t)parts; double *map = (double *)xm_get(c->mem, (uint64_t)px * py * 256 * 8); if (!map) return x_big(c);
        for (uint32_t f = 0; f < g.frames; f++) {
            for (uint32_t i = 0; i < py; i++) for (uint32_t j = 0; j < px; j++) {
                double h[256] = {0}, *q = map + ((uint64_t)i * px + j) * 256, sum = 0, all = 0; const uint32_t y1 = (uint32_t)((uint64_t)g.h * i / py), y2 = (uint32_t)((uint64_t)g.h * (i + 1) / py), x1 = (uint32_t)((uint64_t)g.w * j / px), x2 = (uint32_t)((uint64_t)g.w * (j + 1) / px);
                for (uint32_t y = y1; y < y2; y++) for (uint32_t x = x1; x < x2; x++) { h[xi_level(&g, xi_at(&g, f, y, x))]++; all++; }
                if (parts > 1) { const double lim = fmax(1, 2 * all / 256); double over = 0; for (int k = 0; k < 256; k++) if (h[k] > lim) { over += h[k] - lim; h[k] = lim; } for (int k = 0; k < 256; k++) h[k] += over / 256; }
                double first = 0; if (parts == 1) for (int k = 0; k < 256 && first == 0; k++) first = h[k];
                for (int k = 0; k < 256; k++) { sum += h[k]; q[k] = parts == 1 ? all > first ? floor((sum - first) / (all - first) * 255 + 0.5) : k : sum / all * 255; }
            }
            for (uint32_t y = 0; y < g.h; y++) for (uint32_t x = 0; x < g.w; x++) {
                const double *p = xi_at(&g, f, y, x); double *d = xi_at(&r, f, y, x), e; const int l = xi_level(&g, p);
                if (parts == 1) e = map[l];
                else { const double fy = (y + 0.5) * py / g.h - 0.5, fx = (x + 0.5) * px / g.w - 0.5; const double cy = fy < 0 ? 0 : fy > py - 1.0 ? py - 1.0 : fy, cx = fx < 0 ? 0 : fx > px - 1.0 ? px - 1.0 : fx; const uint32_t i = (uint32_t)cy, j = (uint32_t)cx, i2 = i + 1 < py ? i + 1 : i, j2 = j + 1 < px ? j + 1 : j; const double ay = cy - i, ax = cx - j;
#define XI_M(s, t) map[((uint64_t)(s) * px + (t)) * 256 + (uint64_t)l]
                    e = (XI_M(i, j) * (1 - ax) + XI_M(i, j2) * ax) * (1 - ay) + (XI_M(i2, j) * (1 - ax) + XI_M(i2, j2) * ax) * ay; }
                const double by = e * top / 255 - xi_grey(&g, p); for (uint32_t k = 0; k < m; k++) d[k] = m == 1 ? e * top / 255 : p[k] + by; if (m < ch) d[m] = p[m];      /* the light changes, the colour stays */
            }
        }
        break;
    }
    case XI_LUT: {                                                   /* [n][n][n][3], by red, green, blue; or [256] or [256][3], one after the other */
        XTen t; if (xq_real(c, &a[1], &t) || xg_new(c, &g, g.w, g.h, ch, g.frames, &r)) return -1;
        double most = 0; for (uint64_t k = 0; k < t.n; k++) if (t.v[k] > most) most = t.v[k];
        const double s = most <= 1 ? top : top / (most <= 255 ? 255 : most);
        if (t.nd == 4 && t.shape[3] == 3 && t.shape[0] == t.shape[1] && t.shape[1] == t.shape[2] && t.shape[0] > 1 && m == 3) {
            const uint32_t q = t.shape[0];
            for (uint64_t k = 0; k < N; k++) { const double *p = g.v + k * ch; double *d = r.v + k * ch, f[3]; uint32_t i[3]; for (int z = 0; z < 3; z++) { double x = p[z] / top * (q - 1); x = x < 0 ? 0 : x > q - 1.0 ? q - 1.0 : x; i[z] = (uint32_t)x < q - 1 ? (uint32_t)x : q - 2; f[z] = x - i[z]; }
                for (int e = 0; e < 8; e++) { const double w = (e & 4 ? f[0] : 1 - f[0]) * (e & 2 ? f[1] : 1 - f[1]) * (e & 1 ? f[2] : 1 - f[2]); const double *z = t.v + (((uint64_t)(i[0] + (e >> 2 & 1)) * q + i[1] + (uint32_t)(e >> 1 & 1)) * q + i[2] + (uint32_t)(e & 1)) * 3; for (int y = 0; y < 3; y++) d[y] += w * z[y] * s; }
                if (ch == 4) d[3] = p[3]; }
        } else if (t.shape[0] == 256 && (t.nd == 1 || (t.nd == 2 && t.shape[1] == m))) for (uint64_t k = 0; k < N * ch; k++) { const uint32_t z = (uint32_t)(k % ch); if (z >= m) { r.v[k] = g.v[k]; continue; } double x = floor(g.v[k] * 255 / top + 0.5); x = x < 0 ? 0 : x > 255 ? 255 : x; r.v[k] = s * t.v[t.nd == 1 ? (uint64_t)x : (uint64_t)x * m + z]; }
        else return x_no(c, VU_E_DATA, "a table of colours is [n][n][n][3], [256] or [256][3]");
        break;
    }
    default: {
        if (xi_more(c, a, n, 1, v, 1) || xg_new(c, &g, g.w, g.h, ch, g.frames, &r)) return -1;
        if (how == XI_GAMMA && !(v[0] > 0)) return x_no(c, VU_E_DATA, "gamma is a number above 0");
        if ((how == XI_HUE || how == XI_SATURATE) && ch < 3) return x_no(c, VU_E_DATA, "a picture in grey has no colours");
        for (uint64_t k = 0; k < N; k++) {
            const double *p = g.v + k * ch; double *d = r.v + k * ch; if (m < ch) d[m] = p[m];
            if (how == XI_HUE || how == XI_SATURATE) { double q[3] = {p[0] / top, p[1] / top, p[2] / top}, h, s, z; if (how == XI_HUE) { xi_hue_of(q, 0, &h, &s, &z); xi_of_hue(h + v[0], s, z, 0, q); } else { const double y = 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2]; for (int i = 0; i < 3; i++) q[i] = y + (q[i] - y) * v[0]; } for (int i = 0; i < 3; i++) d[i] = q[i] * top; continue; }
            for (uint32_t i = 0; i < m; i++) d[i] = how == XI_BRIGHT ? p[i] + v[0] : how == XI_CONTRAST ? (p[i] - top / 2) * v[0] + top / 2 : how == XI_GAMMA ? pow(p[i] < 0 ? 0 : p[i] / top, 1 / v[0]) * top : top - p[i];
        }
    }
    }
    return xg_give(c, &r, o);
}
static int xi_merge(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {      /* 1, 3 or 4 planes of one size -> a picture */
    XGim p, r; (void)how;
    for (uint32_t k = 0; k < n; k++) {
        if (xg_picture(c, &a[k], &p)) return -1;
        if (p.ch != 1) return x_no(c, VU_E_DATA, "MERGE needs planes with one channel");
        if (!k) { if (xg_new(c, &p, p.w, p.h, n, p.frames, &r)) return -1; r.flat = 0; } else if (p.w != r.w || p.h != r.h || p.frames != r.frames) return x_no(c, VU_E_DATA, "the planes are of different size");
        if (p.top > r.top) r.top = p.top;
        r.whole &= p.whole; for (uint64_t i = 0; i < (uint64_t)r.frames * r.w * r.h; i++) r.v[i * n + k] = p.v[i];
    }
    return xg_give(c, &r, o);
}

/* ---------------------------------------------------------------- comparing pictures */

static int xi_both(XCtx *c, const XVal *a, XGim *g, XGim *h) { if (xg_picture(c, a, g) || xg_picture(c, &a[1], h)) return -1; return g->w == h->w && g->h == h->h && g->ch == h->ch && g->frames == h->frames ? 0 : x_no(c, VU_E_DATA, "the two pictures are of different size"); }
enum { XI_HASH, XI_FAR, XI_PSNR, XI_SSIM, XI_MSE };
static int xi_compare(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g, h, x, y; (void)n;
    if (how == XI_FAR) {                                             /* of two hashes: the number of different bits, 0 .. 64; below 10 the pictures are alike */
        XVal p, q; int bits = 0; if (x_text(c, a, &p) || x_text(c, &a[1], &q)) return -1;
        if (p.n != q.n || !p.n) return x_no(c, VU_E_DATA, "two results of IMAGE.HASH were expected");
        for (uint64_t k = 0; k < p.n; k++) { const int u = p.v.p[k], v = q.v.p[k], s = u >= '0' && u <= '9' ? u - '0' : u >= 'a' && u <= 'f' ? u - 'a' + 10 : -1, t = v >= '0' && v <= '9' ? v - '0' : v >= 'a' && v <= 'f' ? v - 'a' + 10 : -1; if (s < 0 || t < 0) return x_no(c, VU_E_DATA, "two results of IMAGE.HASH were expected"); bits += __builtin_popcount((unsigned)(s ^ t)); }
        *o = xv_int(bits); return 0;
    }
    if (how == XI_HASH) {                                            /* the 64 slowest waves of the picture at 32 x 32: above or below their middle */
        double t[32][8], d[64], e[64], z; char w[17]; uint64_t bits = 0;
        if (xg_picture(c, a, &g) || xi_grey_of(c, &g, &x) || xi_size(c, &x, 32, 32, XI_AREA, &y)) return -1;
        for (int i = 0; i < 32; i++) for (int u = 0; u < 8; u++) { t[i][u] = 0; for (int j = 0; j < 32; j++) t[i][u] += y.v[i * 32 + j] * cos((2 * j + 1) * u * 3.14159265358979323846 / 64); }
        for (int v = 0; v < 8; v++) for (int u = 0; u < 8; u++) { z = 0; for (int i = 0; i < 32; i++) z += t[i][u] * cos((2 * i + 1) * v * 3.14159265358979323846 / 64); d[v * 8 + u] = z; }
        memcpy(e, d + 1, 63 * 8); z = xi_middle(e, 63);
        for (int k = 0; k < 64; k++) bits = bits << 1 | (d[k] > z);
        snprintf(w, sizeof w, "%016llx", (unsigned long long)bits); return xv_copy(c, XV_TEXT, w, 16, o);
    }
    if (xi_both(c, a, &g, &h)) return -1;
    const uint64_t N = (uint64_t)g.frames * g.w * g.h * g.ch; const double top = g.top > h.top ? g.top : h.top; double s = 0;
    if (how == XI_PSNR || how == XI_MSE) { for (uint64_t k = 0; k < N; k++) s += (g.v[k] - h.v[k]) * (g.v[k] - h.v[k]); s /= (double)N; if (how == XI_MSE) return xl_give(c, s, o); if (s == 0) { *o = xv_null(); return 0; } return xl_give(c, 10 * log10(top * top / s), o); }      /* null: they are the same */
    XGim xx, yy, xy, mx, my, sx, sy, sz; if (xi_grey_of(c, &g, &x) || xi_grey_of(c, &h, &y)) return -1;
    if (g.w < 11 || g.h < 11) return x_no(c, VU_E_DATA, "SSIM needs pictures of 11 x 11 places or more");
    if (xg_new(c, &x, g.w, g.h, 1, g.frames, &xx) || xg_new(c, &x, g.w, g.h, 1, g.frames, &yy) || xg_new(c, &x, g.w, g.h, 1, g.frames, &xy)) return -1;
    const uint64_t M = (uint64_t)g.frames * g.w * g.h; for (uint64_t k = 0; k < M; k++) { xx.v[k] = x.v[k] * x.v[k]; yy.v[k] = y.v[k] * y.v[k]; xy.v[k] = x.v[k] * y.v[k]; }
    if (xi_bell(c, &x, 1.5, 5, &mx) || xi_bell(c, &y, 1.5, 5, &my) || xi_bell(c, &xx, 1.5, 5, &sx) || xi_bell(c, &yy, 1.5, 5, &sy) || xi_bell(c, &xy, 1.5, 5, &sz)) return -1;
    const double c1 = 0.01 * top * 0.01 * top, c2 = 0.03 * top * 0.03 * top; uint64_t many = 0;
    for (uint32_t f = 0; f < g.frames; f++) for (uint32_t i = 5; i + 5 < g.h; i++) for (uint32_t j = 5; j + 5 < g.w; j++) { const uint64_t k = ((uint64_t)f * g.h + i) * g.w + j; const double p = mx.v[k], q = my.v[k]; s += (2 * p * q + c1) * (2 * (sz.v[k] - p * q) + c2) / ((p * p + q * q + c1) * (sx.v[k] - p * p + sy.v[k] - q * q + c2)); many++; }      /* where the window lies inside */
    return xl_give(c, s / (double)many, o);
}

/* ---------------------------------------------------------------- shapes and letters into places */

/* the letters 32 .. 126 in 5 columns of 7 places, the lowest bit on top: the table of the Adafruit GFX Library, Copyright (c) 2012 Adafruit Industries, BSD-2-Clause (file NOTICE) */
static const uint8_t xi_font[95][5] = {
    {0, 0, 0, 0, 0}, {0, 0, 95, 0, 0}, {0, 7, 0, 7, 0}, {20, 127, 20, 127, 20}, {36, 42, 127, 42, 18}, {35, 19, 8, 100, 98}, {54, 73, 86, 32, 80}, {0, 8, 7, 3, 0}, {0, 28, 34, 65, 0}, {0, 65, 34, 28, 0}, {42, 28, 127, 28, 42}, {8, 8, 62, 8, 8}, {0, 128, 112, 48, 0}, {8, 8, 8, 8, 8}, {0, 0, 96, 96, 0}, {32, 16, 8, 4, 2},
    {62, 81, 73, 69, 62}, {0, 66, 127, 64, 0}, {114, 73, 73, 73, 70}, {33, 65, 73, 77, 51}, {24, 20, 18, 127, 16}, {39, 69, 69, 69, 57}, {60, 74, 73, 73, 49}, {65, 33, 17, 9, 7}, {54, 73, 73, 73, 54}, {70, 73, 73, 41, 30}, {0, 0, 20, 0, 0}, {0, 64, 52, 0, 0}, {0, 8, 20, 34, 65}, {20, 20, 20, 20, 20}, {0, 65, 34, 20, 8}, {2, 1, 89, 9, 6},
    {62, 65, 93, 89, 78}, {124, 18, 17, 18, 124}, {127, 73, 73, 73, 54}, {62, 65, 65, 65, 34}, {127, 65, 65, 65, 62}, {127, 73, 73, 73, 65}, {127, 9, 9, 9, 1}, {62, 65, 65, 81, 115}, {127, 8, 8, 8, 127}, {0, 65, 127, 65, 0}, {32, 64, 65, 63, 1}, {127, 8, 20, 34, 65}, {127, 64, 64, 64, 64}, {127, 2, 28, 2, 127}, {127, 4, 8, 16, 127}, {62, 65, 65, 65, 62},
    {127, 9, 9, 9, 6}, {62, 65, 81, 33, 94}, {127, 9, 25, 41, 70}, {38, 73, 73, 73, 50}, {3, 1, 127, 1, 3}, {63, 64, 64, 64, 63}, {31, 32, 64, 32, 31}, {63, 64, 56, 64, 63}, {99, 20, 8, 20, 99}, {3, 4, 120, 4, 3}, {97, 89, 73, 77, 67}, {0, 127, 65, 65, 65}, {2, 4, 8, 16, 32}, {0, 65, 65, 65, 127}, {4, 2, 1, 2, 4}, {64, 64, 64, 64, 64},
    {0, 3, 7, 8, 0}, {32, 84, 84, 120, 64}, {127, 40, 68, 68, 56}, {56, 68, 68, 68, 40}, {56, 68, 68, 40, 127}, {56, 84, 84, 84, 24}, {0, 8, 126, 9, 2}, {24, 164, 164, 156, 120}, {127, 8, 4, 4, 120}, {0, 68, 125, 64, 0}, {32, 64, 64, 61, 0}, {127, 16, 40, 68, 0}, {0, 65, 127, 64, 0}, {124, 4, 120, 4, 120}, {124, 8, 4, 4, 120}, {56, 68, 68, 68, 56},
    {252, 24, 36, 36, 24}, {24, 36, 36, 24, 252}, {124, 8, 4, 4, 8}, {72, 84, 84, 84, 36}, {4, 4, 63, 68, 36}, {60, 64, 64, 32, 124}, {28, 32, 64, 32, 28}, {60, 64, 48, 64, 60}, {68, 40, 16, 40, 68}, {76, 144, 144, 144, 124}, {68, 100, 84, 76, 68}, {0, 8, 54, 65, 0}, {0, 0, 119, 0, 0}, {0, 65, 54, 8, 0}, {2, 1, 2, 4, 2}};
enum { XI_RASTER, XI_TILE, XI_MOSAIC, XI_TEXT };
static int xi_raster(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g = {.top = 255, .whole = 1, .flat = 1}, r; XTen t; double v[4] = {0};
    if (how == XI_RASTER) {                                          /* a list of points, or several of them (holes too), width, height, smooth edges (true) -> grey, 255 inside */
        XVal b; int fine = 4; if (xq_real(c, a, &t) || xi_more(c, a, n, 1, v, 2) || (n > 3 && x_cast(c, &a[3], XV_BOOL, 0, &b))) return -1;
        if (n > 3 && !b.v.i) fine = 1;
        if (t.nd < 2 || t.nd > 3 || t.shape[t.nd - 1] != 2) return x_no(c, VU_E_DATA, "a list of points [[x, y], ..] was expected");
        if (!(v[0] >= 1 && v[1] >= 1 && v[0] <= 65535 && v[1] <= 65535)) return x_no(c, VU_E_DATA, "a picture has 1 to 65535 places in a line");
        if (xg_new(c, &g, (uint32_t)v[0], (uint32_t)v[1], 1, 1, &r)) return -1;
        const uint32_t each = t.shape[t.nd - 2], rings = t.nd == 3 ? t.shape[0] : 1; double *x = (double *)xm_get(c->mem, ((uint64_t)each * rings + 1) * 8); if (!x) return x_big(c);
        if ((double)each * rings * r.h > 1e10) return x_no(c, VU_E_LIMIT, "too many points for this picture");
        for (uint32_t i = 0; i < r.h * (uint32_t)fine; i++) {        /* line by line: between the 1st and the 2nd crossing, the 3rd and the 4th .. */
            const double y = (i + 0.5) / fine; uint32_t m = 0;
            for (uint32_t q = 0; q < rings; q++) for (uint32_t k = 0; k < each; k++) { const double *p = t.v + ((uint64_t)q * each + k) * 2, *e = t.v + ((uint64_t)q * each + (k + 1) % each) * 2; if ((p[1] <= y) != (e[1] <= y)) x[m++] = p[0] + (y - p[1]) * (e[0] - p[0]) / (e[1] - p[1]); }
            qsort(x, m, 8, xs_up); double *d = xi_at(&r, 0, i / (uint32_t)fine, 0);
            for (uint32_t k = 0; k + 1 < m; k += 2) { const double lo = fmax(0, x[k]), hi = fmin(r.w, x[k + 1]); if (!(hi > lo)) continue; for (uint32_t j = (uint32_t)lo; j < r.w && j < hi; j++) { if (fine == 1) { if (j + 0.5 >= lo && j + 0.5 < hi) d[j] = 255; } else d[j] += 255.0 / fine * (fmin(hi, j + 1.0) - fmax(lo, j)); } }
        }
        return xg_give(c, &r, o);
    }
    if (how == XI_TEXT) {                                            /* text, height in places (14), the grey of letters and ground, or lists of 3 */
        XVal w; XTen fg, bg; double size = 14; const double white = 255, black = 0; if (x_text(c, a, &w) || (n > 1 && xl_float(c, &a[1], &size))) return -1;
        memset(&fg, 0, sizeof fg); memset(&bg, 0, sizeof bg); fg.n = bg.n = 1; fg.v = (double *)(uintptr_t)&black; bg.v = (double *)(uintptr_t)&white;
        if ((n > 2 && xq_real(c, &a[2], &fg)) || (n > 3 && xq_real(c, &a[3], &bg))) return -1;
        if ((fg.n != 1 && fg.n != 3) || (bg.n != 1 && bg.n != 3) || !(size >= 8 && size <= 800)) return x_no(c, VU_E_DATA, "TEXT needs a height from 8 to 800 and colours of 1 or 3 numbers");
        const uint32_t s = (uint32_t)(size / 8), ch = fg.n == 3 || bg.n == 3 ? 3 : 1; uint32_t lines = 1, most = 0, now = 0;
        for (uint64_t k = 0; k < w.n;) { if (w.v.p[k] == '\n') { lines++; now = 0; k++; continue; } if (++now > most) most = now; k = xu_next(w.v.p, w.n, k); }
        if (!most || most > 10000 || lines > 10000) return x_no(c, VU_E_DATA, "the text is empty or too long");
        if (xg_new(c, &g, (most * 6 + 1) * s, (lines * 9 + 1) * s, ch, 1, &r)) return -1;
        for (uint64_t k = 0; k < (uint64_t)r.w * r.h * ch; k++) r.v[k] = bg.v[bg.n == 3 ? k % ch : 0];
        uint32_t row = 0, col = 0;
        for (uint64_t k = 0; k < w.n;) {
            const uint32_t u = w.v.p[k]; if (u == '\n') { row++; col = 0; k++; continue; }
            static const uint8_t box[5] = {127, 65, 65, 65, 127}; const uint8_t *q = u >= 32 && u < 127 ? xi_font[u - 32] : box;      /* what is no ASCII: a box */
            for (uint32_t i = 0; i < 8 * s; i++) for (uint32_t j = 0; j < 5 * s; j++) if (q[j / s] >> i / s & 1) { double *d = xi_at(&r, 0, (row * 9 + 1) * s + i, (col * 6 + 1) * s + j); for (uint32_t z = 0; z < ch; z++) d[z] = fg.v[fg.n == 3 ? z : 0]; }
            col++; k = xu_next(w.v.p, w.n, k);
        }
        return xg_give(c, &r, o);
    }
    if (xg_picture(c, a, &g) || xi_more(c, a, n, 1, v, 2)) return -1;
    if (how == XI_TILE) {                                            /* [tiles][height][width][channels], by lines; what is left over at the right and below is not there */
        const uint32_t w = v[0] >= 1 && v[0] <= g.w ? (uint32_t)v[0] : 0, h = v[1] >= 1 && v[1] <= g.h ? (uint32_t)v[1] : 0; if (!w || !h) return x_no(c, VU_E_DATA, "a tile must fit into the picture, %u x %u", g.w, g.h);
        const uint32_t cols = g.w / w, rows = g.h / h, s[4] = {cols * rows, h, w, g.ch}; if (g.film) return x_no(c, VU_E_DATA, "one picture was expected, this is a film");
        if (xq_new(c, 4, s, 0, &t)) return -1;
        for (uint32_t k = 0; k < cols * rows; k++) for (uint32_t i = 0; i < h; i++) memcpy(t.v + ((uint64_t)k * h + i) * w * g.ch, xi_at(&g, 0, (int64_t)(k / cols) * h + i, (int64_t)(k % cols) * w), (size_t)w * g.ch * 8);
        return xq_out(c, &t, o);
    }
    const uint32_t cols = v[0] >= 1 && v[0] <= 65535 ? (uint32_t)v[0] : 1, rows = (g.frames + cols - 1) / cols; XGim as = g; as.film = 0;
    if ((uint64_t)cols * g.w > 65535 || xg_new(c, &as, cols * g.w, rows * g.h, g.ch, 1, &r)) return c->code ? -1 : x_no(c, VU_E_LIMIT, "the picture would be too wide");
    for (uint32_t k = 0; k < g.frames; k++) for (uint32_t i = 0; i < g.h; i++) memcpy(xi_at(&r, 0, (int64_t)(k / cols) * g.h + i, (int64_t)(k % cols) * g.w), xi_at(&g, k, i, 0), (size_t)g.w * g.ch * 8);
    return xg_give(c, &r, o);
}

/* ---------------------------------------------------------------- films */

/* how far the picture has moved from frame p to frame q, in whole places: where both spectra agree */
static int xi_moved(XCtx *c, const XGim *t, uint32_t p, uint32_t q, double *dx, double *dy) {
    uint32_t w = 1, h = 1; while (2 * w <= t->w && w < 512) w *= 2; while (2 * h <= t->h && h < 512) h *= 2;
    const uint64_t N = (uint64_t)w * h; double *b = (double *)xm_get(c->mem, (N * 4 + 2 * (uint64_t)(w > h ? w : h)) * 8), *re[2], *im[2], *lr, *li; if (!b) return x_big(c);
    re[0] = b; im[0] = b + N; re[1] = b + 2 * N; im[1] = b + 3 * N; lr = b + 4 * N; li = lr + (w > h ? w : h);
    for (int k = 0; k < 2; k++) { const uint32_t f = k ? q : p; double mean = 0; for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) mean += re[k][(uint64_t)i * w + j] = *xi_at(t, f, (t->h - h) / 2 + i, (t->w - w) / 2 + j); mean /= (double)N; for (uint64_t i = 0; i < N; i++) { const double u = (double)(i / w) / h, v = (double)(i % w) / w; re[k][i] = (re[k][i] - mean) * (0.5 - 0.5 * cos(6.283185307179586 * u)) * (0.5 - 0.5 * cos(6.283185307179586 * v)); im[k][i] = 0; } }
#define XI_2D(R, I, back) do { for (uint32_t i = 0; i < h; i++) xq_fft(R + (uint64_t)i * w, I + (uint64_t)i * w, w, back); for (uint32_t j = 0; j < w; j++) { for (uint32_t i = 0; i < h; i++) { lr[i] = R[(uint64_t)i * w + j]; li[i] = I[(uint64_t)i * w + j]; } xq_fft(lr, li, h, back); for (uint32_t i = 0; i < h; i++) { R[(uint64_t)i * w + j] = lr[i]; I[(uint64_t)i * w + j] = li[i]; } } } while (0)
    XI_2D(re[0], im[0], 0); XI_2D(re[1], im[1], 0);
    for (uint64_t i = 0; i < N; i++) { const double x = re[1][i] * re[0][i] + im[1][i] * im[0][i], y = im[1][i] * re[0][i] - re[1][i] * im[0][i], m = hypot(x, y); re[0][i] = m > 1e-9 ? x / m : 0; im[0][i] = m > 1e-9 ? y / m : 0; }
    XI_2D(re[0], im[0], 1);
    uint64_t best = 0; for (uint64_t i = 1; i < N; i++) if (re[0][i] > re[0][best]) best = i;
    if (re[0][best] < 1e-6) best = 0;                                /* nothing to see: it has not moved */
    *dx = (double)(best % w); *dy = (double)(best / w); if (*dx > w / 2.0) *dx -= w; if (*dy > h / 2.0) *dy -= h;
    return 0;
}
static double xi_change(const XGim *g, uint32_t p, uint32_t q) {     /* 0 .. 1: how different the light of two pictures is distributed, and where */
    double s = 0; const uint64_t N = (uint64_t)g->w * g->h; double h[2][32] = {{0}}, d = 0; for (uint64_t k = 0; k < N; k++) { const double x = xi_grey(g, xi_at(g, p, 0, 0) + k * g->ch) / g->top, y = xi_grey(g, xi_at(g, q, 0, 0) + k * g->ch) / g->top; d += fabs(x - y); const int i = x < 0 ? 0 : x >= 1 ? 31 : (int)(x * 32), j = y < 0 ? 0 : y >= 1 ? 31 : (int)(y * 32); h[0][i]++; h[1][j]++; }
    for (int k = 0; k < 32; k++) s += fabs(h[0][k] - h[1][k]);
    return (s / (2 * (double)N) + d / (double)N) / 2;
}
static double xi_fps(const XGim *g) { return g->fps > 0 ? g->fps : 25; }      /* numbers do not say how fast they are */
static int xi_take(XCtx *c, const XGim *g, const uint32_t *which, uint64_t m, XGim *r) { if (!m || m > UINT32_MAX) return x_no(c, VU_E_DATA, "no picture of the film would be left"); if (xg_new(c, g, g->w, g->h, g->ch, (uint32_t)m, r)) return -1; r->film = 1; const size_t each = (size_t)g->w * g->h * g->ch * 8; for (uint64_t k = 0; k < m; k++) memcpy(xi_at(r, (uint32_t)k, 0, 0), xi_at(g, which[k], 0, 0), each); return 0; }
enum { XF_FRAME, XF_AT, XF_TRIM, XF_REVERSE, XF_SPEED, XF_SETFPS, XF_KEYS, XF_CUTS, XF_TO, XF_FROM, XF_JOIN, XF_STEADY, XF_FLOW };
static int xk_cut(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o);          /* codecs/entry.c: only the wanted pictures of a film, 1: it is not one of those */
static int xi_film(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XGim g, r, t; double v[3] = {0}; int64_t i;
    if (a->t == XV_BYTES && (how == XF_FRAME || how == XF_AT || how == XF_TRIM || how == XF_TO)) { const int rc = xk_cut(c, a, n, how, o); if (rc != 1) return rc; }
    if (xg_picture(c, a, &g)) return -1;
    if (how == XF_FROM) { if (xl_float(c, &a[1], v)) return -1; if (!(v[0] > 0 && v[0] <= 1000)) return x_no(c, VU_E_DATA, "a film has more than 0 and at most 1000 pictures in a second"); g.film = 1; g.fps = v[0]; g.file = 1; return xg_png_out(c, &g, o); }
    if (how != XF_FRAME && how != XF_AT && !g.film) return x_no(c, VU_E_DATA, "a film was expected, this is one picture");
    const double fps = xi_fps(&g); uint64_t m = 0;
    switch (how) {
    case XF_FRAME: case XF_AT: {
        if (how == XF_AT) { if (xl_float(c, &a[1], v)) return -1; if (!(v[0] >= 0 && v[0] * fps < g.frames)) return x_no(c, VU_E_DATA, "the film is %g seconds long", g.frames / fps); i = (int64_t)floor(xl_cut(v[0] * fps)); } else { if (xq_int(c, &a[1], -(int64_t)g.frames, (int64_t)g.frames - 1, &i)) return -1; if (i < 0) i += g.frames; }
        const uint32_t w = (uint32_t)i; if (xi_take(c, &g, &w, 1, &r)) return -1; r.film = 0; return xg_give(c, &r, o);
    }
    case XF_KEYS: case XF_CUTS: {                                    /* the pictures with which something new begins; CUTS: their seconds, without the first */
        XTen q; v[0] = 0.2; if (xi_more(c, a, n, 1, v, 1) || xq_line(c, g.frames, 0, &q)) return -1;
        for (uint32_t k = 0; k < g.frames; k++) if (!k ? how == XF_KEYS : xi_change(&g, k - 1, k) > v[0]) q.v[m++] = how == XF_KEYS ? k : k / fps;
        q.n = m; q.shape[0] = (uint32_t)m; return xq_out(c, &q, o);
    }
    case XF_FLOW: {                                                  /* from frame t1 (0) to t2 (the next): [height][width][x, y], how far every place has moved (Horn and Schunck, from coarse to fine) */
        int64_t p = 0, q; XGim A, B; if (n > 1 && xq_int(c, &a[1], 0, g.frames - 1, &p)) return -1;
        q = p + 1 < g.frames ? p + 1 : p; if (n > 2 && xq_int(c, &a[2], 0, g.frames - 1, &q)) return -1;
        if (xi_grey_of(c, &g, &t)) return -1;
        XGim one[2]; for (int k = 0; k < 2; k++) { one[k] = t; one[k].frames = 1; one[k].film = 0; one[k].v = xi_at(&t, (uint32_t)(k ? q : p), 0, 0); }
        int levels = 1; for (uint32_t w = g.w < g.h ? g.w : g.h; w >= 32 && levels < 6; w /= 2) levels++;
        double *u = NULL, *w = NULL; uint32_t pw = 0, ph = 0;
        for (int l = levels - 1; l >= 0; l--) {
            const uint32_t W = g.w >> l ? g.w >> l : 1, H = g.h >> l ? g.h >> l : 1; const uint64_t N = (uint64_t)W * H;
            if (xi_size(c, &one[0], W, H, XI_LINEAR, &A) || xi_size(c, &one[1], W, H, XI_LINEAR, &B)) return -1;
            double *b = (double *)xm_get(c->mem, N * 7 * 8), *nu = b, *nw, *ex, *ey, *et, *mu, *mw; if (!b) return x_big(c);
            nw = nu + N; ex = nw + N; ey = ex + N; et = ey + N; mu = et + N; mw = mu + N;
            for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) { const uint64_t k = (uint64_t)y * W + x; if (!u) nu[k] = nw[k] = 0; else { const uint64_t z = (uint64_t)((uint64_t)y * ph / H) * pw + (uint64_t)x * pw / W; nu[k] = u[z] * W / pw; nw[k] = w[z] * H / ph; } }
            for (int turn = 0; turn < 3; turn++) {
                for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) {
                    const uint64_t k = (uint64_t)y * W + x; double z[3]; const double px = x + nu[k], py = y + nw[k]; const double cx = px < 0 ? 0 : px > W - 1.0 ? W - 1.0 : px, cy = py < 0 ? 0 : py > H - 1.0 ? H - 1.0 : py;
                    xi_spot(&B, 0, cx, cy, XI_LINEAR, &z[0]); double lr[4]; xi_spot(&B, 0, fmax(cx - 1, 0), cy, XI_LINEAR, &lr[0]); xi_spot(&B, 0, fmin(cx + 1, W - 1.0), cy, XI_LINEAR, &lr[1]); xi_spot(&B, 0, cx, fmax(cy - 1, 0), XI_LINEAR, &lr[2]); xi_spot(&B, 0, cx, fmin(cy + 1, H - 1.0), XI_LINEAR, &lr[3]);
                    ex[k] = (lr[1] - lr[0]) / 2 * 255 / g.top; ey[k] = (lr[3] - lr[2]) / 2 * 255 / g.top; et[k] = (z[0] - A.v[k]) * 255 / g.top - ex[k] * nu[k] - ey[k] * nw[k];
                }
                for (int it = 0; it < 60; it++) {
                    for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) { const uint64_t k = (uint64_t)y * W + x, le = x ? k - 1 : k, ri = x + 1 < W ? k + 1 : k, up = y ? k - W : k, dn = y + 1 < H ? k + W : k; mu[k] = (nu[le] + nu[ri] + nu[up] + nu[dn]) / 4; mw[k] = (nw[le] + nw[ri] + nw[up] + nw[dn]) / 4; }
                    for (uint64_t k = 0; k < N; k++) { const double s = (ex[k] * mu[k] + ey[k] * mw[k] + et[k]) / (100 + ex[k] * ex[k] + ey[k] * ey[k]); nu[k] = mu[k] - ex[k] * s; nw[k] = mw[k] - ey[k] * s; }
                }
            }
            u = nu; w = nw; pw = W; ph = H;
        }
        XTen z; const uint32_t s[3] = {g.h, g.w, 2}; if (xq_new(c, 3, s, 0, &z)) return -1;
        for (uint64_t k = 0; k < (uint64_t)g.w * g.h; k++) { z.v[2 * k] = nearbyint(u[k] * 1e4) / 1e4; z.v[2 * k + 1] = nearbyint(w[k] * 1e4) / 1e4; }
        return xq_out(c, &z, o);
    }
    case XF_STEADY: {                                                /* the way of the camera without its trembling: every picture is moved to where the mean of its neighbours is */
        v[0] = 15; if (xi_more(c, a, n, 1, v, 1) || xi_grey_of(c, &g, &t) || xg_new(c, &g, g.w, g.h, g.ch, g.frames, &r)) return -1;
        double *x = (double *)xm_get(c->mem, (uint64_t)g.frames * 16), *y = x + g.frames; if (!x) return x_big(c);
        x[0] = y[0] = 0; for (uint32_t k = 1; k < g.frames; k++) { double p = 0, q = 0; if (xi_moved(c, &t, k - 1, k, &p, &q)) return -1; x[k] = x[k - 1] + p; y[k] = y[k - 1] + q; }
        const int64_t R = v[0] >= 1 ? (int64_t)v[0] : 1;
        for (int64_t k = 0; k < g.frames; k++) {
            double p = 0, q = 0; int many = 0; for (int64_t z = k - R; z <= k + R; z++) if (z >= 0 && z < g.frames) { p += x[z]; q += y[z]; many++; }
            const double bx = x[k] - p / many, by = y[k] - q / many;
            for (uint32_t s = 0; s < g.h; s++) for (uint32_t z = 0; z < g.w; z++) { const double px = z + bx, py = s + by; xi_spot(&g, (uint32_t)k, px < 0 ? 0 : px > g.w - 1.0 ? g.w - 1.0 : px, py < 0 ? 0 : py > g.h - 1.0 ? g.h - 1.0 : py, XI_LINEAR, xi_at(&r, (uint32_t)k, s, z)); }
        }
        return xg_give(c, &r, o);
    }
    case XF_JOIN: {
        uint64_t all = g.frames; XGim *q = (XGim *)xm_get(c->mem, n * sizeof *q); if (!q) return x_big(c); q[0] = g;
        for (uint32_t k = 1; k < n; k++) { if (xg_picture(c, &a[k], &q[k])) return -1; if (q[k].w != g.w || q[k].h != g.h || q[k].ch != g.ch) return x_no(c, VU_E_DATA, "the films are of different size"); all += q[k].frames; }
        if (all > UINT32_MAX || xg_new(c, &g, g.w, g.h, g.ch, (uint32_t)all, &r)) return c->code ? -1 : x_big(c);
        for (uint32_t k = 0; k < n; k++) { const uint64_t z = (uint64_t)q[k].frames * g.w * g.h * g.ch; for (uint64_t s = 0; s < z; s++) r.v[m + s] = q[k].v[s] * g.top / q[k].top; m += z; }
        return xg_give(c, &r, o);
    }
    default: break;
    }
    /* those that choose pictures */
    uint32_t *w = NULL; double count = g.frames, blend = 0; char way[16] = "drop";
    if (how == XF_TRIM) { v[1] = g.frames / fps; if (xi_more(c, a, n, 1, v, 2)) return -1; }
    if (how == XF_TO) { v[1] = g.frames; v[2] = 1; if (xi_more(c, a, n, 1, v, 3)) return -1; if (!(v[2] >= 1)) return x_no(c, VU_E_DATA, "the step is a number from 1"); }
    if (how == XF_SPEED || how == XF_SETFPS) {
        if (xl_float(c, &a[1], v) || (n > 2 && xi_word(c, &a[2], way))) return -1;
        if (!(v[0] > 0 && v[0] <= 1000)) return x_no(c, VU_E_DATA, "a number above 0 was expected");
        if (strcmp(way, "drop") && strcmp(way, "dup") && strcmp(way, "blend")) return x_no(c, VU_E_DATA, "'%s' is none of drop, dup, blend", way);
        blend = way[0] == 'b'; count = how == XF_SPEED ? fmax(1, floor(g.frames / v[0] + 0.5)) : fmax(1, floor(g.frames * v[0] / fps + 0.5));
        if (count > 1e6) return x_no(c, VU_E_LIMIT, "the film would be too long");
    }
    if (!(w = (uint32_t *)xm_get(c->mem, ((uint64_t)count + 1) * 4))) return x_big(c);
    if (how == XF_REVERSE) for (uint32_t k = g.frames; k-- > 0;) w[m++] = k;
    else if (how == XF_TRIM) for (uint32_t k = 0; k < g.frames; k++) { if (k / fps >= v[0] - 1e-9 && k / fps < v[1] - 1e-9) w[m++] = k; }
    else if (how == XF_TO) for (double k = fmax(0, trunc(v[0])); k < g.frames && k < v[1]; k += trunc(v[2])) w[m++] = (uint32_t)k;
    else {
        const double s = g.frames / count; if (blend) { if (xg_new(c, &g, g.w, g.h, g.ch, (uint32_t)count, &r)) return -1; }
        for (double k = 0; k < count; k++) { double x = blend ? (k + 0.5) * s - 0.5 : floor(xl_cut(k * s)); if (x < 0) x = 0; if (x > g.frames - 1.0) x = g.frames - 1.0; const uint32_t p = (uint32_t)x; if (!blend) { w[m++] = p; continue; } const uint32_t q = p + 1 < g.frames ? p + 1 : p; const double f = x - p, *y = xi_at(&g, p, 0, 0), *z = xi_at(&g, q, 0, 0); double *d = xi_at(&r, (uint32_t)k, 0, 0); for (uint64_t e = 0; e < (uint64_t)g.w * g.h * g.ch; e++) d[e] = y[e] * (1 - f) + z[e] * f; }
    }
    if (!blend && xi_take(c, &g, w, m, &r)) return -1;
    if (how == XF_SETFPS) r.fps = v[0];
    if (how == XF_TO) r.file = 0;                                    /* always numbers: [frames][height][width][channels] */
    return xg_give(c, &r, o);
}

#define X_IMAGE_FNS \
    {"image_resize", 3, 4, 0, XI_RESIZE, xi_place}, {"image_scale", 2, 3, 0, XI_SCALE, xi_place}, {"image_crop", 5, 5, 0, XI_CROP, xi_place}, {"image_pad", 5, 7, 0, XI_PAD, xi_place}, {"image_rotate", 2, 4, 0, XI_ROTATE, xi_place}, {"image_flip", 2, 2, 0, XI_FLIP, xi_place}, {"image_warp", 2, 4, 0, XI_WARP, xi_place}, \
    {"filter_box_blur", 2, 2, 0, XI_BOX, xi_filter}, {"filter_gaussian_blur", 2, 3, 0, XI_GAUSS, xi_filter}, {"filter_median", 2, 2, 0, XI_MEDIAN, xi_filter}, {"filter_bilateral", 4, 4, 0, XI_BILATERAL, xi_filter}, {"filter_motion_blur", 3, 3, 0, XI_MOTION, xi_filter}, {"filter_radial_blur", 4, 4, 0, XI_RADIAL, xi_filter}, \
    {"filter_sharpen", 1, 2, 0, XI_SHARPEN, xi_filter}, {"filter_unsharp_mask", 3, 4, 0, XI_UNSHARP, xi_filter}, {"filter_sobel", 1, 2, 0, XI_SOBEL, xi_filter}, {"filter_laplacian", 1, 2, 0, XI_LAPLACE, xi_filter}, {"filter_canny", 3, 3, 0, XI_CANNY, xi_filter}, {"filter_convolve", 2, 2, 0, XI_CONVOLVE, xi_filter}, \
    {"filter_erode", 2, 2, 0, XI_ERODE, xi_filter}, {"filter_dilate", 2, 2, 0, XI_DILATE, xi_filter}, {"filter_open", 2, 2, 0, XI_OPEN, xi_filter}, {"filter_close", 2, 2, 0, XI_CLOSE, xi_filter}, {"filter_fft", 2, 2, 0, XI_FREQ, xi_filter}, \
    {"image_grayscale", 1, 1, 0, XI_GREY, xi_colour}, {"color_convert", 2, 3, 0, XI_CONVERT, xi_colour}, {"color_split", 1, 1, 0, XI_SPLIT, xi_colour}, {"color_merge", 1, 4, 0, 0, xi_merge}, {"color_brightness", 2, 2, 0, XI_BRIGHT, xi_colour}, {"color_contrast", 2, 2, 0, XI_CONTRAST, xi_colour}, {"color_gamma", 2, 2, 0, XI_GAMMA, xi_colour}, \
    {"color_hue", 2, 2, 0, XI_HUE, xi_colour}, {"color_saturation", 2, 2, 0, XI_SATURATE, xi_colour}, {"color_invert", 1, 1, 0, XI_INVERT, xi_colour}, {"color_threshold", 2, 4, 0, XI_THRESHOLD, xi_colour}, {"color_histogram", 1, 2, 0, XI_HISTOGRAM, xi_colour}, {"color_hist_eq", 1, 2, 0, XI_EQUAL, xi_colour}, {"color_apply_lut", 2, 2, 0, XI_LUT, xi_colour}, \
    {"image_hash", 1, 1, 0, XI_HASH, xi_compare}, {"image_hash_distance", 2, 2, 0, XI_FAR, xi_compare}, {"image_psnr", 2, 2, 0, XI_PSNR, xi_compare}, {"image_ssim", 2, 2, 0, XI_SSIM, xi_compare}, {"image_mse", 2, 2, 0, XI_MSE, xi_compare}, \
    {"rasterize", 3, 4, 0, XI_RASTER, xi_raster}, {"raster_tile", 3, 3, 0, XI_TILE, xi_raster}, {"raster_mosaic", 2, 2, 0, XI_MOSAIC, xi_raster}, {"raster_text", 1, 4, 0, XI_TEXT, xi_raster}, \
    {"video_frame", 2, 2, 0, XF_FRAME, xi_film}, {"video_frame_at", 2, 2, 0, XF_AT, xi_film}, {"video_trim", 3, 3, 0, XF_TRIM, xi_film}, {"video_reverse", 1, 1, 0, XF_REVERSE, xi_film}, {"video_speed", 2, 3, 0, XF_SPEED, xi_film}, {"video_set_fps", 2, 3, 0, XF_SETFPS, xi_film}, {"video_keyframes", 1, 2, 0, XF_KEYS, xi_film}, \
    {"video_scene_cuts", 1, 2, 0, XF_CUTS, xi_film}, {"video_to_frames", 1, 4, 1, XF_TO, xi_film}, {"video_from_frames", 2, 2, 0, XF_FROM, xi_film}, {"video_concat", 1, -1, 0, XF_JOIN, xi_film}, {"video_stabilize", 1, 2, 0, XF_STEADY, xi_film}, {"video_optical_flow", 1, 3, 0, XF_FLOW, xi_film},
#endif
