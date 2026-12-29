/* codecs/base.c - what the decoders of sound and film share: bits, the fast transforms, the sound as it grows.
 * Own code. A decoder never trusts a number of the file: reading behind the end gives zeros and sets nothing else in motion. */
#include "sound_tables.h"

#define XK_PI 3.14159265358979323846

/* ---------------------------------------------------------------- bits, the highest first */
typedef struct { const uint8_t *p; uint64_t n, at; } XkBits;         /* n and at count bits */
static XkBits xk_bits(const uint8_t *p, uint64_t bytes) { const XkBits b = {p, bytes * 8, 0}; return b; }
static uint32_t xk_peek(const XkBits *b, uint32_t k) {                /* k up to 32 */
    if (!k) return 0;
    uint64_t v = 0, at = b->at >> 3, all = b->n >> 3;
    for (uint32_t i = 0; i < 5; i++, at++) v = v << 8 | (at < all ? b->p[at] : 0u);
    return (uint32_t)(v >> (40 - (b->at & 7) - k) & ((1ull << k) - 1));
}
static uint32_t xk_get(XkBits *b, uint32_t k) { const uint32_t v = xk_peek(b, k); b->at += k; return v; }
static uint32_t xk_bit(XkBits *b) { const uint64_t at = b->at++; return at < b->n ? b->p[at >> 3] >> (7 - (at & 7)) & 1u : 0u; }

/* ---------------------------------------------------------------- the sound, as it grows */
typedef struct { float *v; uint64_t n, cap; uint32_t ch; double rate; int full; } XkOut;        /* n: moments; v: moment by moment, all channels */
static float *xk_more(XkOut *o, uint64_t frames) {                   /* room for some more moments, zeroed; NULL: no memory */
    if (!o->ch || frames > XG_MOST) { o->full = 1; return NULL; }
    if (o->n + frames > o->cap) {
        uint64_t cap = o->cap ? o->cap * 2 : 1u << 15; if (cap < o->n + frames) cap = o->n + frames;
        if ((o->n + frames) * o->ch > XG_MOST) { o->full = 1; return NULL; }
        float *v = (float *)realloc(o->v, (size_t)(cap * o->ch * sizeof *v)); if (!v) { o->full = 1; return NULL; }
        o->v = v; o->cap = cap;
    }
    float *at = o->v + o->n * o->ch; memset(at, 0, (size_t)(frames * o->ch * sizeof *at)); o->n += frames; return at;
}
static void xk_trim(XkOut *o, uint64_t front, uint64_t most) {       /* without the first moments, and no more than `most` */
    if (front > o->n) front = o->n;
    if (front) memmove(o->v, o->v + front * o->ch, (size_t)((o->n - front) * o->ch * sizeof *o->v));
    o->n -= front; if (o->n > most) o->n = most;
}

/* ---------------------------------------------------------------- the fast transform for lengths of 2, 3 and 5 */
typedef struct { uint32_t n, nf, f[32]; float *w, *room; } XkFft;    /* w: n roots, two numbers each; room: 2 n */
static int xk_fft_plan(XkFft *t, uint32_t n) {
    memset(t, 0, sizeof *t); t->n = n; uint32_t r = n;
    static const uint32_t by[4] = {4, 2, 3, 5};
    for (int i = 0; i < 4; i++) while (r > 1 && r % by[i] == 0 && t->nf < 32) { t->f[t->nf++] = by[i]; r /= by[i]; }
    if (!n || r != 1) return -1;
    t->w = (float *)malloc((size_t)n * 4 * sizeof(float)); if (!t->w) return -1;
    t->room = t->w + 2 * (size_t)n;
    for (uint32_t k = 0; k < n; k++) { const double a = -2 * XK_PI * k / n; t->w[2 * k] = (float)cos(a); t->w[2 * k + 1] = (float)sin(a); }
    return 0;
}
static void xk_fft_free(XkFft *t) { free(t->w); t->w = NULL; }
/* forward, x: n pairs. Each step takes m = n / (done * r) groups; the results come out in order (Stockham) */
static void xk_fft(const XkFft *t, float *x) {
    const uint32_t n = t->n; float *a = x, *b = t->room; uint32_t l = 1;
    for (uint32_t s = 0; s < t->nf; s++) {
        const uint32_t r = t->f[s], m = n / (l * r), q = n / r;
        for (uint32_t j = 0; j < l; j++) {
            float wr[5], wi[5]; for (uint32_t i = 0; i < r; i++) { wr[i] = t->w[2 * (i * j * m)]; wi[i] = t->w[2 * (i * j * m) + 1]; }
            for (uint32_t k = 0; k < m; k++) {
                float re[5], im[5];
                for (uint32_t i = 0; i < r; i++) { const float *u = a + 2 * (((size_t)k + (size_t)i * m) * l + j); re[i] = u[0] * wr[i] - u[1] * wi[i]; im[i] = u[0] * wi[i] + u[1] * wr[i]; }
                float *d = b + 2 * ((size_t)k * l * r + j); const size_t g = 2 * (size_t)l;
                if (r == 2) { d[0] = re[0] + re[1]; d[1] = im[0] + im[1]; d[g] = re[0] - re[1]; d[g + 1] = im[0] - im[1]; }
                else if (r == 4) {
                    const float ar = re[0] + re[2], ai = im[0] + im[2], br = re[0] - re[2], bi = im[0] - im[2], cr = re[1] + re[3], ci = im[1] + im[3], dr = re[1] - re[3], di = im[1] - im[3];
                    d[0] = ar + cr; d[1] = ai + ci; d[g] = br + di; d[g + 1] = bi - dr; d[2 * g] = ar - cr; d[2 * g + 1] = ai - ci; d[3 * g] = br - di; d[3 * g + 1] = bi + dr;
                } else for (uint32_t o = 0; o < r; o++) {
                    float sr = re[0], si = im[0]; for (uint32_t i = 1; i < r; i++) { const float *w = t->w + 2 * (size_t)(o * i % r * q); sr += re[i] * w[0] - im[i] * w[1]; si += re[i] * w[1] + im[i] * w[0]; }
                    d[o * g] = sr; d[o * g + 1] = si;
                }
            }
        }
        l *= r; float *h = a; a = b; b = h;
    }
    if (a != x) memcpy(x, a, (size_t)n * 2 * sizeof *x);
}

/* ---------------------------------------------------------------- the cosine transform with halved overlap, backwards
 * m numbers in, 2 m out: y[n] = sum x[k] cos(pi / m (n + 1/2 + m / 2) (k + 1/2)), not scaled */
typedef struct { uint32_t m; XkFft f; float *w, *z; } XkImdct;       /* w: m / 2 turns; z: room for m */
static void xk_imdct_free(XkImdct *t) { xk_fft_free(&t->f); free(t->w); t->w = NULL; }
static int xk_imdct_plan(XkImdct *t, uint32_t m) {
    memset(t, 0, sizeof *t); t->m = m; if (m < 2 || m & 1 || xk_fft_plan(&t->f, m / 2)) return -1;
    t->w = (float *)malloc((size_t)m * 2 * sizeof(float)); if (!t->w) { xk_fft_free(&t->f); return -1; }
    t->z = t->w + m;
    for (uint32_t k = 0; k < m / 2; k++) { const double a = -XK_PI * (k + 0.125) / m; t->w[2 * k] = (float)cos(a); t->w[2 * k + 1] = (float)sin(a); }
    return 0;
}
/* the transform of the fourth kind: d[n] = sum x[k * step] cos(pi / m (n + 1/2) (k + 1/2)) */
static void xk_dct4(const XkImdct *t, const float *x, uint32_t step, float *d) {
    const uint32_t m = t->m, h = m / 2; float *z = t->z; const float *w = t->w;
    for (uint32_t k = 0; k < h; k++) { const float a = x[(size_t)2 * k * step], b = x[(size_t)(m - 1 - 2 * k) * step]; z[2 * k] = a * w[2 * k] - b * w[2 * k + 1]; z[2 * k + 1] = a * w[2 * k + 1] + b * w[2 * k]; }
    xk_fft(&t->f, z);
    for (uint32_t k = 0; k < h; k++) { d[2 * k] = z[2 * k] * w[2 * k] - z[2 * k + 1] * w[2 * k + 1]; d[m - 1 - 2 * k] = -(z[2 * k] * w[2 * k + 1] + z[2 * k + 1] * w[2 * k]); }
}
/* y must not be x; room: m numbers */
static void xk_imdct(const XkImdct *t, const float *x, float *y, float *room) {
    const uint32_t m = t->m, h = m / 2; float *d = room; xk_dct4(t, x, 1, d);
    for (uint32_t n = 0; n < h; n++) { y[n] = d[n + h]; y[n + h] = -d[m - 1 - n]; y[n + m] = -d[h - 1 - n]; y[n + m + h] = -d[n]; }
}
