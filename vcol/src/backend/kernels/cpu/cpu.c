/* kernels/cpu/cpu.c: every kernel in plain C. The others are measured against these, and must give the same bytes. Part of vcol.c, which includes it. */

#define VK_RANGE(T, S) static uint64_t range##S##_c(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, T lo, T span) { \
    uint64_t m = 0; \
    for (uint64_t i = 0; i < n; i++) { T v; memcpy(&v, x + i * sizeof v, sizeof v); out[m] = first + i; m += (T)(v - lo) <= span; } \
    return m; }
VK_RANGE(uint8_t, 8)
VK_RANGE(uint16_t, 16)
VK_RANGE(uint32_t, 32)
VK_RANGE(uint64_t, 64)
#undef VK_RANGE
#define VK_RANGE(T, S) static uint64_t range##S##_c(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, T lo, T hi) { \
    uint64_t m = 0; \
    for (uint64_t i = 0; i < n; i++) { T v; memcpy(&v, x + i * sizeof v, sizeof v); out[m] = first + i; m += (v >= lo) & (v <= hi); } \
    return m; }
VK_RANGE(float, f4)
VK_RANGE(double, f8)
#undef VK_RANGE
static uint64_t mark_c(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, unsigned w, const uint8_t *yes, uint64_t nyes) {
    uint64_t m = 0;
    if (!nyes) return 0;
#define VK_MARK(T) for (uint64_t i = 0; i < n; i++) { T v; memcpy(&v, x + i * sizeof v, sizeof v); const int in = v < nyes; out[m] = first + i; m += (uint64_t)(yes[in ? v : 0] & in); }
    if (w == 1) VK_MARK(uint8_t) else if (w == 2) VK_MARK(uint16_t) else VK_MARK(uint32_t)
#undef VK_MARK
    return m;
}
static void planes_c(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    for (uint32_t k = 0; k < w; k++) {
        const uint8_t *s = plane[k]; uint8_t *d = out + k;
        if (k < 32 && (same >> k & 1)) for (uint64_t j = 0; j < n; j++) d[j * w] = s[0];
        else for (uint64_t j = 0; j < n; j++) d[j * w] = s[j];
    }
}
#define VK_BITS(T, S) static void bits##S##_c(uint8_t *o, const uint8_t *s, uint64_t n, unsigned bits) { \
    const uint64_t mask = bits == 64 ? ~0ull : (1ull << bits) - 1; uint64_t at = 0; \
    if (bits <= 14) for (uint64_t i = 0; i + 4 <= n; i += 4, at += 4 * bits) { \
        uint64_t v; memcpy(&v, s + at / 8, 8); v >>= at & 7; \
        for (unsigned k = 0; k < 4; k++, v >>= bits) { T t = (T)(v & mask); memcpy(o + (i + k) * sizeof t, &t, sizeof t); } } \
    else if (bits <= 57) for (uint64_t i = 0; i < n; i++, at += bits) { uint64_t v; memcpy(&v, s + at / 8, 8); T t = (T)(v >> (at & 7) & mask); memcpy(o + i * sizeof t, &t, sizeof t); } \
    else for (uint64_t i = 0; i < n; i++, at += bits) { uint64_t v; unsigned k = at & 7; memcpy(&v, s + at / 8, 8); v = v >> k | (uint64_t)s[at / 8 + 8] << 1 << (63 - k); T t = (T)(v & mask); memcpy(o + i * sizeof t, &t, sizeof t); } }
VK_BITS(uint8_t, 8)
VK_BITS(uint16_t, 16)
VK_BITS(uint32_t, 32)
VK_BITS(uint64_t, 64)
#undef VK_BITS
static void bits_c(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w) { (w == 1 ? bits8_c : w == 2 ? bits16_c : w == 4 ? bits32_c : bits64_c)(out, in, n, bits); }
#define VK_SUM(D) for (uint64_t i = 0; i < n; i++) { D y; memcpy(&y, d + i * sizeof y, sizeof y); const uint64_t x = y; v = (VT)(v + (VT)(zig ? (x >> 1) ^ (0 - (x & 1)) : x)); memcpy(o + (i + 1) * sizeof v, &v, sizeof v); }
#define VK_SUMS(T, S) static void sums##S##_c(uint8_t *o, const uint8_t *d, uint64_t n, uint64_t first, unsigned dw, int zig) { \
    typedef T VT; T v = (T)first; memcpy(o, &v, sizeof v); \
    if (dw == 1) VK_SUM(uint8_t) else if (dw == 2) VK_SUM(uint16_t) else if (dw == 4) VK_SUM(uint32_t) else VK_SUM(uint64_t) }
VK_SUMS(uint8_t, 8)
VK_SUMS(uint16_t, 16)
VK_SUMS(uint32_t, 32)
VK_SUMS(uint64_t, 64)
#undef VK_SUMS
#undef VK_SUM
static void sums_c(uint8_t *out, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig) { (w == 1 ? sums8_c : w == 2 ? sums16_c : w == 4 ? sums32_c : sums64_c)(out, d, n, first, dw, zig != 0); }
static int utf8_c(const uint8_t *s, uint64_t n) {
    for (uint64_t i = 0; i < n;) {
        if (s[i] < 0x80) {
            uint64_t w;
            for (; n - i >= 8; i += 8) { memcpy(&w, s + i, 8); if (w & 0x8080808080808080ull) break; }
            while (i < n && s[i] < 0x80) i++;
            continue;
        }
        unsigned c = s[i], k = c >= 0xC2 && c <= 0xDF ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
        if (!k || k >= n - i) return 0;
        uint32_t v = c & (0x3Fu >> k);
        for (unsigned j = 1; j <= k; j++) { if ((s[i + j] & 0xC0) != 0x80) return 0; v = v << 6 | (s[i + j] & 0x3F); }
        if ((k == 2 && (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF))) || (k == 3 && (v < 0x10000 || v > 0x10FFFF))) return 0;
        i += k + 1;
    }
    return 1;
}
/* short values are copied as 32 bytes whatever their length is: that needs no branch that depends on it. The compiler has instructions for copies of 16 */
static inline uint8_t *text_put(uint8_t *o, const uint8_t *s, uint64_t n) {
    uint8_t t[32];
    memcpy(t, s, 32); memcpy(o, t, 32);
    if (n > 32) memcpy(o + 32, s + 32, n - 32);
    return o + n;
}
static uint64_t texts_c(uint8_t *out, uint64_t at, uint64_t *ends, const uint64_t *offsets, const uint8_t *data, const uint8_t *x, unsigned w, const uint8_t *valid, uint64_t n) {
    uint8_t *o = out + at;
#define VK_TEXTS(T) { if (valid) for (uint64_t i = 0; i < n; i++) { T k; memcpy(&k, x + i * sizeof k, sizeof k); if (valid[i]) o = text_put(o, data + offsets[k], offsets[k + 1] - offsets[k]); ends[i] = (uint64_t)(o - out); } \
                      else for (uint64_t i = 0; i < n; i++) { T k; memcpy(&k, x + i * sizeof k, sizeof k); o = text_put(o, data + offsets[k], offsets[k + 1] - offsets[k]); ends[i] = (uint64_t)(o - out); } }
    if (w == 1) VK_TEXTS(uint8_t) else if (w == 2) VK_TEXTS(uint16_t) else VK_TEXTS(uint32_t)
#undef VK_TEXTS
    return (uint64_t)(o - out);
}
static int ends_c(uint64_t *x, uint64_t n, uint64_t before, uint64_t minus) {
    uint64_t bad = 0;
    for (uint64_t i = 0; i < n; i++) { const uint64_t v = x[i]; bad |= (uint64_t)(v < before) | v >> 63; before = v; x[i] = v - minus; }
    return !bad;
}
static void scale_c(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    for (uint64_t i = 0; i < n; i++) {
        int64_t q; memcpy(&q, x + 8 * i, 8);
        const double v = (double)q / by;
        if (w == 8) memcpy(out + 8 * i, &v, 8); else { const float s = (float)v; memcpy(out + 4 * i, &s, 4); }
    }
}
static uint64_t unscale_c(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    uint64_t bad = 0;
    for (uint64_t i = 0; i < n; i++) {
        double v; float s;
        if (w == 8) memcpy(&v, x + 8 * i, 8); else { memcpy(&s, x + 4 * i, 4); v = s; }
        const double r = rint(v * by);
        const int64_t q = fabs(r) < 9007199254740992.0 ? (int64_t)r : 0;       /* no for NaN */
        const double back = (double)q / by;
        memcpy(out + 8 * i, &q, 8);
        if (w == 8) bad += !!memcmp(&back, x + 8 * i, 8); else { s = (float)back; bad += !!memcmp(&s, x + 4 * i, 4); }
    }
    return bad;
}
/* a length of l bytes: 1, 2, 4 */
static inline uint64_t len_at(const uint8_t *len, uint64_t j, unsigned l) {
    if (l == 1) return len[j];
    uint16_t a; uint32_t b;
    if (l == 2) { memcpy(&a, len + 2 * j, 2); return a; }
    memcpy(&b, len + 4 * j, 4); return b;
}
static void runs_c(uint8_t *out, const uint8_t *end, const uint8_t *x, const uint8_t *len, uint64_t m, unsigned w, unsigned l) {
    (void)end;
#define VK_RUNS(T) for (uint64_t j = 0; j < m; j++) { T v; memcpy(&v, x + j * sizeof v, sizeof v); for (uint64_t q = len_at(len, j, l); q; q--, out += sizeof v) memcpy(out, &v, sizeof v); }
    if (w == 1) VK_RUNS(uint8_t) else if (w == 2) VK_RUNS(uint16_t) else if (w == 4) VK_RUNS(uint32_t) else VK_RUNS(uint64_t)
#undef VK_RUNS
}
static void minmaxf_c(const uint8_t *x, uint64_t n, unsigned w, double *lo, double *hi) {
    double a = INFINITY, b = -INFINITY; int any = 0;
    for (uint64_t i = 0; i < n; i++) {
        double v;
        if (w == 8) memcpy(&v, x + 8 * i, 8); else { float f; memcpy(&f, x + 4 * i, 4); v = f; }
        if (v != v) continue;
        if (!any || v < a) a = v;
        if (!any || v > b) b = v;
        any = 1;
    }
    *lo = a; *hi = b;
}
static void pick_c(uint8_t *out, const uint8_t *x, uint64_t n, uint32_t step) { for (uint64_t i = 0; i < n; i++) out[i] = x[i * step]; }
/* four tables: a byte that comes several times in a row does not wait for its own last sum */
static void count_c(uint32_t count[256], const uint8_t *x, uint64_t n) {
    uint64_t i = 0;
    if (n >= 1024) {
        uint32_t t[4][256];
        memset(t, 0, sizeof t);
        for (; i + 8 <= n; i += 8) {
            uint64_t v; memcpy(&v, x + i, 8);
            t[0][v & 255]++; t[1][v >> 8 & 255]++; t[2][v >> 16 & 255]++; t[3][v >> 24 & 255]++; t[0][v >> 32 & 255]++; t[1][v >> 40 & 255]++; t[2][v >> 48 & 255]++; t[3][v >> 56]++;
        }
        for (int k = 0; k < 256; k++) count[k] += t[0][k] + t[1][k] + t[2][k] + t[3][k];
    }
    for (; i < n; i++) count[x[i]]++;
}
static void pack_c(uint8_t *out, const uint8_t *x, uint64_t n, unsigned bits, unsigned w) {
    const uint64_t low = (1ull << bits) - 1; uint64_t acc = 0; unsigned have = 0;
#define VK_PACK(T) for (uint64_t i = 0; i < n; i++) { T t; memcpy(&t, x + i * sizeof t, sizeof t); const uint64_t v = t & low; acc |= v << have; have += bits; \
        if (have >= 64) { memcpy(out, &acc, 8); out += 8; have -= 64; acc = have ? v >> (bits - have) : 0; } }
    if (w == 1) VK_PACK(uint8_t) else if (w == 2) VK_PACK(uint16_t) else if (w == 4) VK_PACK(uint32_t) else VK_PACK(uint64_t)
#undef VK_PACK
    for (; have; have = have > 8 ? have - 8 : 0, acc >>= 8) *out++ = (uint8_t)acc;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("O3")
#endif
static void correct_c(uint8_t *restrict out, const uint8_t *restrict x, const uint8_t *restrict product, uint64_t n) { for (uint64_t k = 0; k < n; k++) out[k] ^= product[x[k]]; }
static uint64_t pixels_c(uint8_t *x, uint64_t i, uint64_t n, int mode, uint32_t near, uint32_t far, unsigned w) { (void)x; (void)n; (void)mode; (void)near; (void)far; (void)w; return i; }      /* codec/program.c has the loops */
static void dots_c(double *out, const double *x, const double *rows, uint64_t count, uint64_t n) {
    for (uint64_t a = 0; a < count; a++) { double s = 0; for (uint64_t k = 0; k < n; k++) s += x[k] * rows[a * n + k]; out[a] = s; }
}
static uint64_t nearest_c(const double *d, const uint8_t *mask, const float *rows, uint64_t count, uint64_t n, int both, double *err, double *coef) {
    uint64_t best = count;
    for (uint64_t a = 0; a < count; a++) {
        const float *r = rows + a * n; double dot = 0, own = 0, sum = 0;
        for (uint64_t k = 0; k < n; k++) if (!mask || mask[k]) { dot += d[k] * (double)r[k]; own += (double)r[k] * (double)r[k]; }
        if (own <= 1e-18) continue;
        double c = dot / own;
        if (!both && c < 0) c = 0;
        for (uint64_t k = 0; k < n; k++) if (!mask || mask[k]) { const double e = d[k] - c * (double)r[k]; sum += e * e; }
        if (sum < *err) { *err = sum; *coef = c; best = a; }
    }
    return best;
}
static void mix_c(int32_t *out, const int16_t *pairs, const int16_t *c, uint64_t m, uint64_t n) {
    memset(out, 0, n * sizeof *out);
    for (uint64_t k = 0; k < m; k += 2, pairs += 2 * n) {
        const int32_t a = c[k], b = c[k + 1];
        if (a | b) for (uint64_t i = 0; i < n; i++) out[i] = (int32_t)((uint32_t)out[i] + (uint32_t)(pairs[2 * i] * a) + (uint32_t)(pairs[2 * i + 1] * b));
    }
}
#define V(name) name##_c
#include "loops.h"
#include "wave.h"
#undef V
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
#define RADIX_C(T, S) static uint64_t radix_c##S(uint8_t *o, const uint8_t *in, uint64_t words, const Radix *q) { \
    const uint64_t base = q->base, mul = q->mul, top = q->top, mask = (1ull << q->bits) - 1; const unsigned each = q->each, bits = q->bits, shift = q->shift; uint64_t bad = 0, at = 0; \
    for (uint64_t j = 0; j < words; j++, at += bits) { \
        const uint8_t *b = in + at / 8; const unsigned sh = at % 8; uint64_t v; memcpy(&v, b, 8); v = (v >> sh | (uint64_t)b[8] << 1 << (63 - sh)) & mask; bad |= v >= top; \
        for (unsigned k = 0; k < each; k++, o += sizeof(T)) { const uint64_t d = (uint64_t)((unsigned __int128)v * mul >> 64) >> shift; const T x = (T)(v - d * base); memcpy(o, &x, sizeof x); v = d; } } \
    return bad; }
RADIX_C(uint8_t, 1)
RADIX_C(uint16_t, 2)
RADIX_C(uint32_t, 4)
RADIX_C(uint64_t, 8)
#undef RADIX_C
static uint64_t radix_c(uint8_t *out, const uint8_t *in, uint64_t words, const Radix *q, unsigned w) {
    return w == 1 ? radix_c1(out, in, words, q) : w == 2 ? radix_c2(out, in, words, q) : w == 4 ? radix_c4(out, in, words, q) : radix_c8(out, in, words, q);
}
static void vk_plain(VKernels *k) {
    *k = (VKernels){.name = "plain", .range8 = range8_c, .range16 = range16_c, .range32 = range32_c, .range64 = range64_c, .rangef4 = rangef4_c, .rangef8 = rangef8_c,
                    .mark = mark_c, .planes = planes_c, .bits = bits_c, .radix = radix_c, .sums = sums_c, .texts = texts_c, .ends = ends_c, .scale = scale_c, .runs = runs_c, .unscale = unscale_c, .minmaxf = minmaxf_c, .pick = pick_c, .count = count_c, .pack = pack_c, .utf8 = utf8_c};
    loops_c(k); k->pixels = pixels_c; k->correct = correct_c; k->dots = dots_c; k->nearest = nearest_c; waves_c(k);
}
