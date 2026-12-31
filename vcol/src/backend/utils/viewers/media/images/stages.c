/* stages.c: a picture as it is after its changes, computed only for the rectangle that somebody asks for. Part of ../media.c
 *
 * Nothing is computed when a change is made: it becomes one more stage. Whoever writes the file, or looks at a part of it, asks the last stage for a rectangle; that one asks the one before it for what it needs, down to the
 * pixels of the file. So a picture of any size can be changed with little memory, and `undo` takes a stage away. Numbers run from 0 to 1 (4 bytes each); colours before the last channel, which says how solid a point is when there are 2 or 4. */

typedef struct { uint32_t w, h, ch, bits; MdaRoom r; } MdiPix;        /* bits 8 or 16 (as this computer writes 16), line by line without gaps */
enum { MDI_CROP = 1, MDI_SIZE, MDI_QUARTER, MDI_ANGLE, MDI_FLIPH, MDI_FLIPV, MDI_GREY, MDI_INVERT, MDI_LIGHT, MDI_CONTRAST, MDI_COLOURS, MDI_SHARPEN, MDI_BLUR, MDI_LINE, MDI_BOX, MDI_ELLIPSE, MDI_LETTERS, MDI_SOLID };
typedef struct { int op; uint32_t w, h, ch; double v[6]; float ink[4]; char *text; } MdiStage;      /* w h ch: of what comes out */
typedef struct { const MdiPix *px; const MdiStage *s; uint32_t n; } MdiView;
#define MDI_SIDE 1000000u                                             /* the longest side of a picture */

static void mdi_size(const MdiView *v, uint32_t k, uint32_t *w, uint32_t *h, uint32_t *ch) { *w = k ? v->s[k - 1].w : v->px->w; *h = k ? v->s[k - 1].h : v->px->h; *ch = k ? v->s[k - 1].ch : v->px->ch; }
static uint32_t mdi_ink(uint32_t ch) { return ch == 2 || ch == 4 ? ch - 1 : ch; }      /* channels with colours */

static int mdi_rect(const MdiView *v, uint32_t k, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o);

/* the same, where the rectangle may stand out over the edge: there the points of the edge go on */
static int mdi_wide(const MdiView *v, uint32_t k, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    uint32_t W, H, ch; mdi_size(v, k, &W, &H, &ch); int64_t x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > W ? W : x + w, y1 = y + h > H ? H : y + h; if (x0 >= W) x0 = W - 1;
    if (y0 >= H) y0 = H - 1;
    if (x1 <= x0) { x1 = x0 + 1; } if (y1 <= y0) { y1 = y0 + 1; }
    if (x0 == x && y0 == y && x1 == x + w && y1 == y + h) return mdi_rect(v, k, x, y, w, h, o);
    const uint32_t iw = (uint32_t)(x1 - x0), ih = (uint32_t)(y1 - y0); float *in = (float *)malloc((size_t)iw * ih * ch * sizeof *in); if (!in) return -1;
    const int rc = mdi_rect(v, k, x0, y0, iw, ih, in);
    for (uint32_t i = 0; i < h && !rc; i++) {
        int64_t q = y + i - y0; q = q < 0 ? 0 : q >= ih ? (int64_t)ih - 1 : q;
        for (uint32_t j = 0; j < w; j++) { int64_t p = x + j - x0; p = p < 0 ? 0 : p >= iw ? (int64_t)iw - 1 : p; memcpy(o + ((size_t)i * w + j) * ch, in + ((size_t)q * iw + (size_t)p) * ch, ch * sizeof *o); }
    }
    free(in); return rc;
}
static void mdi_raw(const MdiPix *p, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    const uint32_t ch = p->ch; const size_t m = (size_t)w * ch;
    for (uint32_t i = 0; i < h; i++, o += m) {
        const uint64_t at = (((uint64_t)y + i) * p->w + (uint64_t)x) * ch;
        if (p->bits == 8) { const uint8_t *q = p->r.p + at; for (size_t k = 0; k < m; k++) o[k] = (float)q[k] / 255.0f; } else { const uint8_t *q = p->r.p + 2 * at; for (size_t k = 0; k < m; k++) { uint16_t u; memcpy(&u, q + 2 * k, 2); o[k] = (float)u / 65535.0f; } }
    }
}

/* ---- another size: every new point is a weighted mean of old ones; when it gets smaller, of so many more */
static double mdi_weight(int how, double t) {
    t = fabs(t);
    if (how == 1) return t < 1 ? 1 - t : 0;
    if (how == 2) return t < 1 ? 1 + t * t * (1.5 * t - 2.5) : t < 2 ? 2 + t * (-4 + t * (2.5 - 0.5 * t)) : 0;
    if (how == 3) return t < 1e-9 ? 1 : t < 3 ? 3 * sin(XK_PI * t) * sin(XK_PI * t / 3) / (XK_PI * XK_PI * t * t) : 0;
    return t < 0.5 ? 1 : 0;
}
/* for new point k: from which old one, and *n weights that together make 1 */
static int64_t mdi_from(int how, uint32_t k, uint32_t was, uint32_t is, double *f, uint32_t *n) {
    const double step = (double)was / is, mid = (k + 0.5) * step; *n = 1; f[0] = 1; if (!how) { const int64_t at = (int64_t)mid; return at < was ? at : (int64_t)was - 1; }
    if (how == 4) {                                                   /* area: as much of each old point as the new one covers */
        const double lo = k * step, hi = lo + (step > 1 ? step : 1e-9); const int64_t a = (int64_t)lo; int64_t b = (int64_t)ceil(hi); if (step <= 1) return a < was ? a : (int64_t)was - 1;
        if (b > was) b = was;
        *n = (uint32_t)(b - a); double all = 0; for (uint32_t i = 0; i < *n; i++) { const double l = fmax(lo, (double)(a + i)), r = fmin(hi, (double)(a + i + 1)); f[i] = r > l ? r - l : 0; all += f[i]; }
        for (uint32_t i = 0; i < *n; i++) f[i] /= all;
        return a;
    }
    const double r = (how == 1 ? 1 : how == 2 ? 2 : 3), s = step > 1 ? step : 1; const int64_t a = (int64_t)floor(mid - r * s), b = (int64_t)ceil(mid + r * s); double all = 0; *n = (uint32_t)(b - a);
    for (uint32_t i = 0; i < *n; i++) { f[i] = mdi_weight(how, ((double)(a + i) + 0.5 - mid) / s); all += f[i]; }
    for (uint32_t i = 0; i < *n; i++) f[i] /= all;
    return a;
}
static int mdi_resize(const MdiView *v, uint32_t k, const MdiStage *s, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    enum { LINES = 32 }; uint32_t W, H, ch; mdi_size(v, k, &W, &H, &ch); const int how = (int)s->v[0]; const uint32_t ink = mdi_ink(ch); const size_t mx = (size_t)(6.0 * W / s->w) + 16, my = (size_t)(6.0 * H / s->h) + 16; int rc = -1;
    double *fx = (double *)malloc(w * mx * sizeof *fx), *fy = (double *)malloc(h * my * sizeof *fy); int64_t *ax = (int64_t *)malloc(w * sizeof *ax), *ay = (int64_t *)malloc(h * sizeof *ay); uint32_t *nx = (uint32_t *)malloc(w * sizeof *nx), *ny = (uint32_t *)malloc(h * sizeof *ny);
    float *in = NULL, *line = (float *)malloc((size_t)w * ch * sizeof *line); if (!fx || !fy || !ax || !ay || !nx || !ny || !line) goto out;
    int64_t lo = INT64_MAX, hi = INT64_MIN, top = INT64_MAX, end = INT64_MIN;
    for (uint32_t j = 0; j < w; j++) { ax[j] = mdi_from(how, (uint32_t)x + j, W, s->w, fx + j * mx, &nx[j]); if (ax[j] < lo) lo = ax[j]; if (ax[j] + nx[j] > hi) hi = ax[j] + nx[j]; }
    for (uint32_t i = 0; i < h; i++) { ay[i] = mdi_from(how, (uint32_t)y + i, H, s->h, fy + i * my, &ny[i]); if (ay[i] < top) top = ay[i]; if (ay[i] + ny[i] > end) end = ay[i] + ny[i]; }
    const uint32_t iw = (uint32_t)(hi - lo); if (!(in = (float *)malloc((size_t)iw * LINES * ch * sizeof *in))) goto out;
    memset(o, 0, (size_t)w * h * ch * sizeof *o);
    for (int64_t t = top; t < end; t += LINES) {                      /* the old lines go by once, some at a time */
        const uint32_t m = end - t < LINES ? (uint32_t)(end - t) : LINES; if (mdi_wide(v, k, lo, t, iw, m, in)) goto out;
        if (ink < ch) for (size_t q = 0; q < (size_t)iw * m; q++) for (uint32_t c = 0; c < ink; c++) in[q * ch + c] *= in[q * ch + ink];      /* what is seen through has no say */
        for (uint32_t r = 0; r < m; r++) {
            const float *p = in + (size_t)r * iw * ch; int have = 0;
            for (uint32_t i = 0; i < h; i++) {
                const int64_t q = t + r - ay[i]; if (q < 0 || q >= ny[i] || fy[i * my + (size_t)q] == 0) continue;
                if (!have) { have = 1; for (uint32_t j = 0; j < w; j++) for (uint32_t c = 0; c < ch; c++) { double a = 0; const double *f = fx + j * mx; const float *g = p + (size_t)(ax[j] - lo) * ch + c; for (uint32_t z = 0; z < nx[j]; z++) a += f[z] * g[(size_t)z * ch]; line[(size_t)j * ch + c] = (float)a; } }
                const float f = (float)fy[i * my + (size_t)q]; float *d = o + (size_t)i * w * ch; for (size_t z = 0; z < (size_t)w * ch; z++) d[z] += f * line[z];
            }
        }
    }
    if (ink < ch) for (size_t q = 0; q < (size_t)w * h; q++) { const float a = o[q * ch + ink]; if (a > 1e-6f) for (uint32_t c = 0; c < ink; c++) o[q * ch + c] /= a; }
    rc = 0;
out:
    free(fx); free(fy); free(ax); free(ay); free(nx); free(ny); free(in); free(line); return rc;
}

/* ---- turned by any angle: each new point looks back to where it came from, between four old ones. Outside there is nothing: the last channel says so */
static int mdi_angle(const MdiView *v, uint32_t k, const MdiStage *s, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    enum { TILE = 128 }; uint32_t W, H, ch; mdi_size(v, k, &W, &H, &ch); const uint32_t ink = mdi_ink(ch), out = s->ch; const double c = s->v[0], n = s->v[1];      /* cosine and sine */
    memset(o, 0, (size_t)w * h * out * sizeof *o);
    for (uint32_t ty = 0; ty < h; ty += TILE) for (uint32_t tx = 0; tx < w; tx += TILE) {
        const uint32_t tw = w - tx < TILE ? w - tx : TILE, th = h - ty < TILE ? h - ty : TILE; double lx = INFINITY, hx = -INFINITY, ly = INFINITY, hy = -INFINITY;
#define MDI_BACK(X, Y) const double dx = (double)(X) + 0.5 - s->w / 2.0, dy = (double)(Y) + 0.5 - s->h / 2.0, u = c * dx - n * dy + W / 2.0 - 0.5, z = n * dx + c * dy + H / 2.0 - 0.5
        for (int q = 0; q < 4; q++) { MDI_BACK(x + tx + (q & 1 ? tw : 0), y + ty + (q & 2 ? th : 0)); lx = fmin(lx, u); hx = fmax(hx, u); ly = fmin(ly, z); hy = fmax(hy, z); }
        const int64_t x0 = (int64_t)floor(lx) - 1, y0 = (int64_t)floor(ly) - 1; const uint32_t iw = (uint32_t)((int64_t)ceil(hx) + 3 - x0), ih = (uint32_t)((int64_t)ceil(hy) + 3 - y0);
        if (x0 >= W || y0 >= H || x0 + iw <= 0 || y0 + ih <= 0) continue;
        float *in = (float *)malloc((size_t)iw * ih * ch * sizeof *in); if (!in || mdi_wide(v, k, x0, y0, iw, ih, in)) { free(in); return -1; }
        for (uint32_t i = 0; i < th; i++) for (uint32_t j = 0; j < tw; j++) {
            MDI_BACK(x + tx + j, y + ty + i); const double ex = fmin(u + 1, W - u), ey = fmin(z + 1, H - z), in_x = ex < 0 ? 0 : ex > 1 ? 1 : ex, in_y = ey < 0 ? 0 : ey > 1 ? 1 : ey, solid = in_x * in_y; if (solid <= 0) continue;
            const double fu = floor(u), fz = floor(z), a = u - fu, b = z - fz; const size_t at = ((size_t)((int64_t)fz - y0) * iw + (size_t)((int64_t)fu - x0)) * ch; float *d = o + ((size_t)(ty + i) * w + tx + j) * out;
            for (uint32_t q = 0; q < ch; q++) d[q] = (float)((in[at + q] * (1 - a) + in[at + ch + q] * a) * (1 - b) + (in[at + (size_t)iw * ch + q] * (1 - a) + in[at + (size_t)iw * ch + ch + q] * a) * b);
            if (ink == ch) d[out - 1] = (float)solid; else d[ink] *= (float)solid;
        }
#undef MDI_BACK
        free(in);
    }
    return 0;
}

static int mdi_blur(const MdiView *v, uint32_t k, double sigma, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    uint32_t W, H, ch; mdi_size(v, k, &W, &H, &ch); const uint32_t r = (uint32_t)ceil(3 * sigma), iw = w + 2 * r, ih = h + 2 * r, ink = mdi_ink(ch); double f[400], all = 0; if (r > 192) return -1;
    float *in = (float *)malloc((size_t)iw * ih * ch * sizeof *in), *mid = (float *)malloc((size_t)w * ih * ch * sizeof *mid); int rc = !in || !mid || mdi_wide(v, k, x - r, y - r, iw, ih, in) ? -1 : 0;
    for (uint32_t i = 0; i <= 2 * r; i++) { const double d = ((double)i - r) / sigma; all += f[i] = exp(-d * d / 2); }
    if (!rc && ink < ch) for (size_t q = 0; q < (size_t)iw * ih; q++) for (uint32_t c = 0; c < ink; c++) in[q * ch + c] *= in[q * ch + ink];
    for (uint32_t i = 0; i < ih && !rc; i++) for (uint32_t j = 0; j < w; j++) for (uint32_t c = 0; c < ch; c++) { double a = 0; const float *p = in + ((size_t)i * iw + j) * ch + c; for (uint32_t q = 0; q <= 2 * r; q++) a += f[q] * p[(size_t)q * ch]; mid[((size_t)i * w + j) * ch + c] = (float)(a / all); }
    const size_t line = (size_t)w * ch; if (!rc) memset(o, 0, line * h * sizeof *o);
    for (uint32_t i = 0; i < h && !rc; i++) for (uint32_t q = 0; q <= 2 * r; q++) { const float g = (float)(f[q] / all), *p = mid + (size_t)(i + q) * line; float *d = o + (size_t)i * line; for (size_t j = 0; j < line; j++) d[j] += g * p[j]; }
    if (!rc && ink < ch) for (size_t q = 0; q < (size_t)w * h; q++) { const float a = o[q * ch + ink]; if (a > 1e-6f) for (uint32_t c = 0; c < ink; c++) o[q * ch + c] /= a; }
    free(in); free(mid); return rc;
}
static int mdi_sharpen(const MdiView *v, uint32_t k, double by, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    uint32_t W, H, ch; mdi_size(v, k, &W, &H, &ch); const uint32_t iw = w + 2, ink = mdi_ink(ch); float *in = (float *)malloc((size_t)iw * (h + 2) * ch * sizeof *in); if (!in || mdi_wide(v, k, x - 1, y - 1, iw, h + 2, in)) { free(in); return -1; }
    const size_t up = (size_t)iw * ch;
    for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) for (uint32_t c = 0; c < ch; c++) { const float *p = in + ((size_t)(i + 1) * iw + j + 1) * ch + c; const double a = p[0] + by * (4.0 * p[0] - p[-(ptrdiff_t)up] - p[up] - p[-(ptrdiff_t)ch] - p[ch]); o[((size_t)i * w + j) * ch + c] = c < ink ? (float)(a < 0 ? 0 : a > 1 ? 1 : a) : p[0]; }
    free(in); return 0;
}

/* ---- drawn onto it. How much of the point at (px, py) is covered: 0 .. 1 */
static double mdi_cover(const MdiStage *s, double px, double py) {
    const double *v = s->v; double d;
    if (s->op == MDI_LINE) {
        const double ax = v[2] - v[0], ay = v[3] - v[1], l = ax * ax + ay * ay; double t = l > 0 ? ((px - v[0]) * ax + (py - v[1]) * ay) / l : 0; t = t < 0 ? 0 : t > 1 ? 1 : t; d = hypot(px - v[0] - t * ax, py - v[1] - t * ay) - v[4] / 2;
    } else if (s->op == MDI_BOX) {
        const double qx = fabs(px - v[0] - v[2] / 2) - v[2] / 2, qy = fabs(py - v[1] - v[3] / 2) - v[3] / 2; d = fmax(qx, qy); if (v[4] > 0) d = fmax(d, -d - v[4]);
    } else {                                                          /* an ellipse: how far away its line is, measured along the slope */
        const double a = fmax(v[2], 0.5), b = fmax(v[3], 0.5), x = (px - v[0]) / a, y = (py - v[1]) / b, r = sqrt(x * x + y * y), g = sqrt(x * x / (a * a) + y * y / (b * b)); d = r < 1e-9 ? -fmin(a, b) : (r - 1) * r / fmax(g, 1e-12); if (v[4] > 0) d = fmax(d, -d - v[4]);
    }
    d = 0.5 - d; return d < 0 ? 0 : d > 1 ? 1 : d;
}
static double mdi_letter(const MdiStage *s, double px, double py) {   /* five points across and seven down in cells of six by eight */
    const double e = s->v[2] / 8, x = (px - s->v[0]) / e, y = (py - s->v[1]) / e; if (x < 0 || y < 0) return 0;
    uint64_t col = (uint64_t)(x / 6), row = (uint64_t)(y / 8); const char *t = s->text; while (row && *t) if (*t++ == '\n') row--;
    if (row) return 0;
    while (*t && *t != '\n') {                                        /* characters, not bytes */
        const uint8_t u = (uint8_t)*t; if (!col) { static const uint8_t box[5] = {127, 65, 65, 65, 127}; const uint8_t *g = u >= 32 && u < 127 ? xi_font[u - 32] : box; const uint32_t i = (uint32_t)fmod(x, 6), j = (uint32_t)fmod(y, 8); return i < 5 && j < 7 && g[i] >> j & 1; }
        col--; t++; while (((uint8_t)*t & 0xC0) == 0x80) t++;
    }
    return 0;
}
static void mdi_draw(const MdiStage *s, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    const uint32_t ch = s->ch, ink = mdi_ink(ch); const float grey = (float)(0.299 * s->ink[0] + 0.587 * s->ink[1] + 0.114 * s->ink[2]);
    for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) {
        const double px = (double)(x + j) + 0.5, py = (double)(y + i) + 0.5, q = (s->op == MDI_LETTERS ? mdi_letter(s, px, py) : mdi_cover(s, px, py)) * s->ink[3]; if (q <= 0) continue;
        float *d = o + ((size_t)i * w + j) * ch; const double under = ink < ch ? d[ink] : 1, all = q + under * (1 - q);
        for (uint32_t c = 0; c < ink; c++) d[c] = (float)(((ink == 1 ? grey : s->ink[c]) * q + d[c] * under * (1 - q)) / all);
        if (ink < ch) d[ink] = (float)all;
    }
}

/* x, y, w, h lie inside of stage k; o: w * h points with its channels. -1: no memory */
static int mdi_rect(const MdiView *v, uint32_t k, int64_t x, int64_t y, uint32_t w, uint32_t h, float *o) {
    if (!k) { mdi_raw(v->px, x, y, w, h, o); return 0; }
    const MdiStage *s = &v->s[k - 1]; uint32_t W, H, ch; mdi_size(v, k - 1, &W, &H, &ch); const uint32_t ink = mdi_ink(ch); const size_t m = (size_t)w * h; float *in; int rc;
    switch (s->op) {
    case MDI_CROP: return mdi_rect(v, k - 1, x + (int64_t)s->v[0], y + (int64_t)s->v[1], w, h, o);
    case MDI_SIZE: return mdi_resize(v, k - 1, s, x, y, w, h, o);
    case MDI_ANGLE: return mdi_angle(v, k - 1, s, x, y, w, h, o);
    case MDI_BLUR: return mdi_blur(v, k - 1, s->v[0], x, y, w, h, o);
    case MDI_SHARPEN: return mdi_sharpen(v, k - 1, s->v[0], x, y, w, h, o);
    case MDI_FLIPH: case MDI_FLIPV:
        if (s->op == MDI_FLIPH) {
            if (mdi_rect(v, k - 1, (int64_t)W - x - w, y, w, h, o)) return -1;
            for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w / 2; j++) { float t[4], *a = o + ((size_t)i * w + j) * ch, *b = o + ((size_t)i * w + w - 1 - j) * ch; memcpy(t, a, ch * sizeof *t); memcpy(a, b, ch * sizeof *t); memcpy(b, t, ch * sizeof *t); }
            return 0;
        }
        if (mdi_rect(v, k - 1, x, (int64_t)H - y - h, w, h, o)) return -1;
        for (uint32_t i = 0; i < h / 2; i++) { float *a = o + (size_t)i * w * ch, *b = o + (size_t)(h - 1 - i) * w * ch; for (size_t j = 0; j < (size_t)w * ch; j++) { const float t = a[j]; a[j] = b[j]; b[j] = t; } }
        return 0;
    case MDI_QUARTER: {                                               /* 1 .. 3 quarters against the clock */
        const int q = (int)s->v[0]; const uint32_t iw = q == 2 ? w : h, ih = q == 2 ? h : w; if (!(in = (float *)malloc(m * ch * sizeof *in))) return -1;
        const int64_t ix = q == 1 ? (int64_t)W - y - h : q == 2 ? (int64_t)W - x - w : y, iy = q == 1 ? x : q == 2 ? (int64_t)H - y - h : (int64_t)H - x - w;
        rc = mdi_rect(v, k - 1, ix, iy, iw, ih, in);
        for (uint32_t i = 0; i < h && !rc; i++) for (uint32_t j = 0; j < w; j++) { const uint32_t a = q == 1 ? h - 1 - i : q == 2 ? w - 1 - j : i, b = q == 1 ? j : q == 2 ? h - 1 - i : w - 1 - j; memcpy(o + ((size_t)i * w + j) * ch, in + ((size_t)b * iw + a) * ch, ch * sizeof *o); }
        free(in); return rc;
    }
    case MDI_GREY: case MDI_SOLID:                                    /* the number of channels changes */
        if (!(in = (float *)malloc(m * ch * sizeof *in))) return -1;
        if (!(rc = mdi_rect(v, k - 1, x, y, w, h, in))) for (size_t q = 0; q < m; q++) {
            const float *p = in + q * ch; float *d = o + q * s->ch;
            if (s->op == MDI_GREY) { d[0] = ink < 3 ? p[0] : 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; if (s->ch == 2) d[1] = p[ink]; }
            else { const float a = ink < ch ? p[ink] : 1; for (uint32_t c = 0; c < s->ch; c++) d[c] = p[c < ink ? c : 0] * a + 1 - a; }      /* on white, where the format knows no holes */
        }
        free(in); return rc;
    default: break;
    }
    if (mdi_rect(v, k - 1, x, y, w, h, o)) return -1;
    if (s->op >= MDI_LINE && s->op <= MDI_LETTERS) { mdi_draw(s, x, y, w, h, o); return 0; }
    for (size_t q = 0; q < m; q++) {                                  /* each point by itself */
        float *d = o + q * ch; const float g = ink < 3 ? d[0] : 0.299f * d[0] + 0.587f * d[1] + 0.114f * d[2], by = (float)s->v[0];
        for (uint32_t c = 0; c < ink; c++) { const float a = s->op == MDI_INVERT ? 1 - d[c] : s->op == MDI_LIGHT ? d[c] + by / 255 : s->op == MDI_CONTRAST ? (d[c] - 0.5f) * by + 0.5f : g + (d[c] - g) * by; d[c] = a < 0 ? 0 : a > 1 ? 1 : a; }
    }
    return 0;
}

/* ---- a stage from what was asked. The size that goes in: w h ch */
static double mdi_n(const XVal *a) { return a->t == XV_INT ? (double)a->v.i : a->t == XV_FLOAT ? a->v.f : 0; }
static int mdi_paint(LpOpt *q, const XVal *a, MdiStage *s) {          /* [r,g,b] or [r,g,b,a], 0 .. 255. Nothing: black */
    s->ink[0] = s->ink[1] = s->ink[2] = 0; s->ink[3] = 1; if (a->t == XV_NULL) return VU_OK;
    WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, a->v.p, a->n); const uint32_t n = x >= 0 && d.node[x].t == WJ_ARR ? (uint32_t)d.node[x].n : 0; int ok = n == 3 || n == 4; uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; ok && k < n; k++) { const WJNode *e = &d.node[at]; at = e->end; const double f = e->t == WJ_INT ? (double)e->v.i : e->t == WJ_FLOAT ? e->v.f : NAN; ok = f >= 0 && f <= 255; if (ok) s->ink[k] = (float)(f / 255); }
    wj_free(&d); return ok ? VU_OK : lp_bad(q, "colour", "[red, green, blue], each 0 to 255");
}
static int mdi_stage(LpOpt *q, const char *what, const XVal *a, uint32_t w, uint32_t h, uint32_t ch, MdiStage *s) {
    char *err = q->err; const size_t errlen = q->errlen; memset(s, 0, sizeof *s); s->w = w; s->h = h; s->ch = ch; for (int k = 0; k < 6; k++) s->v[k] = mdi_n(&a[k]);
    static const struct { const char *name; int op; } plain[] = {{"invert", MDI_INVERT}, {"light", MDI_LIGHT}, {"contrast", MDI_CONTRAST}, {"colours", MDI_COLOURS}, {"line", MDI_LINE}, {"box", MDI_BOX}, {"ellipse", MDI_ELLIPSE}};
    if (!strcmp(what, "crop")) {
        for (int k = 0; k < 4; k++) if (s->v[k] != trunc(s->v[k]) || fabs(s->v[k]) > 1e9) return vu_fail(err, errlen, VU_E_ARG, "left, top, width and height are whole numbers");
        if (s->v[0] < 0 || s->v[1] < 0 || s->v[2] < 1 || s->v[3] < 1 || s->v[0] + s->v[2] > w || s->v[1] + s->v[3] > h) return vu_fail(err, errlen, VU_E_ARG, "the part does not lie in the picture, which is %u x %u", w, h);
        s->op = MDI_CROP; s->w = (uint32_t)s->v[2]; s->h = (uint32_t)s->v[3];
    } else if (!strcmp(what, "resize")) {
        static const char *const how[] = {"nearest", "bilinear", "bicubic", "lanczos3", "area"}; int m = s->v[0] < w ? 4 : 2; double x = s->v[0], y = s->v[1];
        if (a[2].t == XV_TEXT) { for (m = 0; m < 5; m++) if (strlen(how[m]) == a[2].n && !memcmp(how[m], a[2].v.p, a[2].n)) break; if (m == 5) return lp_bad(q, "method", "nearest, bilinear, bicubic, lanczos3 or area"); }
        if (a[0].t == XV_NULL && a[1].t == XV_NULL) return lp_bad(q, "width", "given, or 'height'");
        if (a[0].t == XV_NULL) x = fmax(1, nearbyint((double)w * y / h)); else if (a[1].t == XV_NULL) y = fmax(1, nearbyint((double)h * x / w));      /* one is enough: the shape stays */
        if (x != trunc(x) || y != trunc(y) || x < 1 || y < 1 || x > MDI_SIDE || y > MDI_SIDE) return vu_fail(err, errlen, VU_E_ARG, "width and height are whole numbers from 1 to %u", MDI_SIDE);
        s->op = MDI_SIZE; s->v[0] = m; s->w = (uint32_t)x; s->h = (uint32_t)y;
    } else if (!strcmp(what, "turn")) {
        double g = fmod(s->v[0], 360); const int whole = a[1].t != XV_BOOL || a[1].v.i; if (g < 0) g += 360;
        if (fmod(g, 90) == 0) { s->op = g > 0 ? MDI_QUARTER : MDI_CROP; s->v[0] = g / 90; s->v[1] = 0; if (g == 0) s->v[0] = 0; else if (g != 180 && (whole || w == h)) { s->w = h; s->h = w; } }
        if (s->op != MDI_QUARTER ? !s->op : g != 180 && !whole && w != h) {      /* a quarter in a picture that keeps its size is an angle like others */
            const double r = g * XK_PI / 180, c = cos(r), n = sin(r); s->op = MDI_ANGLE; s->v[0] = c; s->v[1] = n; s->ch = ch == 1 ? 2 : ch == 3 ? 4 : ch;
            if (whole) { s->w = (uint32_t)ceil(fabs(w * c) + fabs(h * n) - 1e-6); s->h = (uint32_t)ceil(fabs(w * n) + fabs(h * c) - 1e-6); }
        }
    } else if (!strcmp(what, "flip")) { const int up = a[0].n && (a[0].v.p[0] == 'v' || a[0].v.p[0] == 'V'); if (!a[0].n || !(up || a[0].v.p[0] == 'h' || a[0].v.p[0] == 'H')) return lp_bad(q, "way", "h or v"); s->op = up ? MDI_FLIPV : MDI_FLIPH; }
    else if (!strcmp(what, "upright")) { s->op = MDI_CROP; memset(s->v, 0, sizeof s->v); }      /* it stands so already: see mdi_held */
    else if (!strcmp(what, "grey")) { s->op = MDI_GREY; s->ch = mdi_ink(ch) < ch ? 2 : 1; }
    else if (!strcmp(what, "blur")) { s->op = MDI_BLUR; if (!(s->v[0] > 0 && s->v[0] <= 64)) return lp_bad(q, "by", "more than 0, up to 64"); }
    else if (!strcmp(what, "sharpen")) { s->op = MDI_SHARPEN; if (a[0].t == XV_NULL) s->v[0] = 1; if (!(fabs(s->v[0]) <= 100)) return lp_bad(q, "by", "up to 100"); }
    else if (!strcmp(what, "letters")) {
        s->op = MDI_LETTERS; s->v[2] = a[4].t == XV_NULL ? 16 : mdi_n(&a[4]); if (!(s->v[2] >= 4 && s->v[2] <= 10000)) return lp_bad(q, "size", "4 to 10000");
        if (a[2].n > 10000) return lp_bad(q, "text", "at most 10000 bytes");
        if (mdi_paint(q, &a[3], s)) return q->rc;
        s->text = vu_dup((const char *)a[2].v.p, (size_t)a[2].n);
    } else {
        size_t k = 0; while (k < sizeof plain / sizeof *plain && strcmp(plain[k].name, what)) k++;
        if (k == sizeof plain / sizeof *plain) return vu_fail(err, errlen, VU_E_ARG, "'%s' is no change of a picture", what);
        s->op = plain[k].op; if (s->op == MDI_COLOURS && ch < 3) return vu_fail(err, errlen, VU_E_ARG, "a picture in grey has no colours");
        if (s->op >= MDI_LINE) { s->v[4] = a[5].t == XV_NULL ? 1 : mdi_n(&a[5]); if (!(s->v[4] >= 0 && s->v[4] <= 1e6)) return lp_bad(q, "thick", "0 or more"); if (s->op == MDI_LINE && s->v[4] == 0) s->v[4] = 1; if (mdi_paint(q, &a[4], s)) return q->rc; }
    }
    for (int k = 0; k < 6; k++) if (!isfinite(s->v[k])) return vu_fail(err, errlen, VU_E_ARG, "a number is too large");
    return VU_OK;
}
/* the first stages of a file whose camera was held in another way (EXIF, 1 .. 8): browsers show it upright, and places are meant so. -> how many, at most 2 */
static uint32_t mdi_held(uint32_t how, uint32_t w, uint32_t h, uint32_t ch, MdiStage *s) {
    static const uint8_t quarter[9] = {0, 0, 0, 2, 2, 3, 3, 1, 1}, flip[9] = {0, 0, 1, 0, 1, 1, 0, 1, 0}; uint32_t n = 0; if (how < 2 || how > 8) return 0;      /* first turned, then flipped */
    if (quarter[how]) { memset(&s[n], 0, sizeof *s); s[n].op = MDI_QUARTER; s[n].v[0] = quarter[how]; s[n].ch = ch; s[n].w = quarter[how] == 2 ? w : h; s[n].h = quarter[how] == 2 ? h : w; w = s[n].w; h = s[n].h; n++; }
    if (flip[how]) { memset(&s[n], 0, sizeof *s); s[n].op = MDI_FLIPH; s[n].w = w; s[n].h = h; s[n].ch = ch; n++; }
    return n;
}
