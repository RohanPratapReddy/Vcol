/* kernels.c: see kernels.h. media.c includes it, so it is a part of vcol.c behind kernels/kernel.c. */
#include "kernels.h"

/* ================================================================ plain C, the judge */

static inline int32_t ad_one(const uint8_t *p, uint64_t k, unsigned each) { return each == 1 ? p[k] : p[2 * k] | p[2 * k + 1] << 8; }
static inline int32_t ad_clamp(int32_t v, int32_t most) { return v < 0 ? 0 : v > most ? most : v; }
static void colour_some(uint8_t *out, const uint8_t *y, const uint8_t *u, const uint8_t *v, uint64_t i, uint64_t n, unsigned each, int across, const AdColour *k) {
    const int32_t half = 1 << (k->shift - 1);
    for (; i < n; i++) {
        const uint64_t c = across ? i / 2 : i;
        /* min: an add-on may send more bits than it has promised, and then the products would not fit */
        const int32_t a = ad_one(y, i, each), b = ad_one(u, c, each), d = ad_one(v, c, each);
        const int32_t l = ((a < k->top ? a : k->top) - k->black) * k->light + half, p = (b < k->top ? b : k->top) - k->half, q = (d < k->top ? d : k->top) - k->half;
        const int32_t z[3] = {ad_clamp((l + q * k->vr) >> k->shift, k->most), ad_clamp((l - p * k->ug - q * k->vg) >> k->shift, k->most), ad_clamp((l + p * k->ub) >> k->shift, k->most)};
        for (int j = 0; j < 3; j++) if (each == 1) out[3 * i + (uint64_t)j] = (uint8_t)z[j]; else { out[6 * i + 2 * (uint64_t)j] = (uint8_t)z[j]; out[6 * i + 2 * (uint64_t)j + 1] = (uint8_t)(z[j] >> 8); }
    }
}
static void colour_c(uint8_t *out, const uint8_t *y, const uint8_t *u, const uint8_t *v, uint64_t n, unsigned each, int across, const AdColour *k) { colour_some(out, y, u, v, 0, n, each, across, k); }
static void widen_c(double *out, const uint8_t *x, uint64_t n, unsigned each) { for (uint64_t i = 0; i < n; i++) out[i] = ad_one(x, i, each); }
static void narrow_c(uint8_t *out, const double *x, uint64_t n, double by) { for (uint64_t i = 0; i < n; i++) { const double v = x[i] * by; out[i] = !(v > 0) ? 0 : v >= 255 ? 255 : (uint8_t)(v + 0.5); } }
static void floats_c(float *out, const uint8_t *x, uint64_t n, unsigned bits, int real) {
    if (bits == 16) for (uint64_t i = 0; i < n; i++) { int16_t v; memcpy(&v, x + 2 * i, 2); out[i] = (float)v / 32768.0f; }
    else if (!real) for (uint64_t i = 0; i < n; i++) { int32_t v; memcpy(&v, x + 4 * i, 4); out[i] = (float)v / 2147483648.0f; }
    else for (uint64_t i = 0; i < n; i++) { uint32_t v; memcpy(&v, x + 4 * i, 4); if ((v & 0x7F800000u) == 0x7F800000u) v = 0; memcpy(&out[i], &v, 4); }
}

/* ================================================================ AVX2 */
#ifdef VK_X86
#define AD_AVX2 __attribute__((target("avx2")))
static uint8_t ad_mix[2][3][3][16];                                  /* [bytes of a number - 1][register of the output][colour]: from where each byte comes, 128: from nowhere */
static void ad_mix_fill(void) {
    memset(ad_mix, 128, sizeof ad_mix);
    for (unsigned e = 1; e <= 2; e++) for (unsigned j = 0; j < 48; j++) { const unsigned number = j / e; ad_mix[e - 1][j / 16][number % 3][j % 16] = (uint8_t)(number / 3 * e + j % e); }
}
AD_AVX2 static inline void ad_three(uint8_t *out, __m128i r, __m128i g, __m128i b, unsigned each) {      /* 48 bytes: r g b r g b .. */
    for (int k = 0; k < 3; k++) {
        const uint8_t (*m)[16] = ad_mix[each - 1][k];
        const __m128i x = _mm_shuffle_epi8(r, _mm_loadu_si128((const __m128i *)(const void *)m[0])), y = _mm_shuffle_epi8(g, _mm_loadu_si128((const __m128i *)(const void *)m[1])), z = _mm_shuffle_epi8(b, _mm_loadu_si128((const __m128i *)(const void *)m[2]));
        _mm_storeu_si128((__m128i *)(void *)(out + 16 * k), _mm_or_si128(_mm_or_si128(x, y), z));
    }
}
AD_AVX2 static inline __m256i ad_eight(const uint8_t *p, unsigned each) { return each == 1 ? _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(const void *)p)) : _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i *)(const void *)p)); }
AD_AVX2 static inline __m256i ad_twice(const uint8_t *p, unsigned each) {      /* four numbers, each two times */
    __m128i x;
    if (each == 1) { int32_t v; memcpy(&v, p, 4); x = _mm_cvtepu8_epi32(_mm_cvtsi32_si128(v)); } else x = _mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)(const void *)p));
    return _mm256_permutevar8x32_epi32(_mm256_castsi128_si256(x), _mm256_setr_epi32(0, 0, 1, 1, 2, 2, 3, 3));
}
AD_AVX2 static void colour_avx2(uint8_t *out, const uint8_t *y, const uint8_t *u, const uint8_t *v, uint64_t n, unsigned each, int across, const AdColour *k) {
    const __m256i top = _mm256_set1_epi32(k->top), black = _mm256_set1_epi32(k->black), mid = _mm256_set1_epi32(k->half), light = _mm256_set1_epi32(k->light), round = _mm256_set1_epi32(1 << (k->shift - 1));
    const __m256i vr = _mm256_set1_epi32(k->vr), ug = _mm256_set1_epi32(k->ug), vg = _mm256_set1_epi32(k->vg), ub = _mm256_set1_epi32(k->ub);
    const __m128i by = _mm_cvtsi32_si128(k->shift);
    uint64_t i = 0;
    for (; i + 16 <= n; i += 16) {
        __m256i r[2], g[2], b[2];
        for (unsigned h = 0; h < 2; h++) {
            const uint64_t at = (i + 8 * h) * each, c = across ? at / 2 : at;
            const __m256i a = ad_eight(y + at, each), d = across ? ad_twice(u + c, each) : ad_eight(u + c, each), e = across ? ad_twice(v + c, each) : ad_eight(v + c, each);
            const __m256i l = _mm256_add_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(_mm256_min_epi32(a, top), black), light), round);
            const __m256i p = _mm256_sub_epi32(_mm256_min_epi32(d, top), mid), q = _mm256_sub_epi32(_mm256_min_epi32(e, top), mid);
            r[h] = _mm256_sra_epi32(_mm256_add_epi32(l, _mm256_mullo_epi32(q, vr)), by);
            g[h] = _mm256_sra_epi32(_mm256_sub_epi32(_mm256_sub_epi32(l, _mm256_mullo_epi32(p, ug)), _mm256_mullo_epi32(q, vg)), by);
            b[h] = _mm256_sra_epi32(_mm256_add_epi32(l, _mm256_mullo_epi32(p, ub)), by);
        }
        /* packing keeps the lower and the upper half apart; it cuts at 0 and 65535, and for one byte at 255 */
        const __m256i rr = _mm256_permute4x64_epi64(_mm256_packus_epi32(r[0], r[1]), 0xD8), gg = _mm256_permute4x64_epi64(_mm256_packus_epi32(g[0], g[1]), 0xD8), bb = _mm256_permute4x64_epi64(_mm256_packus_epi32(b[0], b[1]), 0xD8);
        const __m128i r0 = _mm256_castsi256_si128(rr), r1 = _mm256_extracti128_si256(rr, 1), g0 = _mm256_castsi256_si128(gg), g1 = _mm256_extracti128_si256(gg, 1), b0 = _mm256_castsi256_si128(bb), b1 = _mm256_extracti128_si256(bb, 1);
        if (each == 1) ad_three(out + 3 * i, _mm_packus_epi16(r0, r1), _mm_packus_epi16(g0, g1), _mm_packus_epi16(b0, b1), 1);
        else { ad_three(out + 6 * i, r0, g0, b0, 2); ad_three(out + 6 * i + 48, r1, g1, b1, 2); }
    }
    colour_some(out, y, u, v, i, n, each, across, k);
}
AD_AVX2 static void widen_avx2(double *out, const uint8_t *x, uint64_t n, unsigned each) {
    uint64_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m256i v = ad_eight(x + i * each, each);
        _mm256_storeu_pd(out + i, _mm256_cvtepi32_pd(_mm256_castsi256_si128(v))); _mm256_storeu_pd(out + i + 4, _mm256_cvtepi32_pd(_mm256_extracti128_si256(v, 1)));
    }
    widen_c(out + i, x + i * each, n - i, each);
}
AD_AVX2 static void narrow_avx2(uint8_t *out, const double *x, uint64_t n, double by) {
    const __m256d f = _mm256_set1_pd(by), top = _mm256_set1_pd(255), half = _mm256_set1_pd(0.5), zero = _mm256_setzero_pd();
    uint64_t i = 0;
    for (; i + 8 <= n; i += 8) {                                     /* max gives its second number when the first is none */
        const __m128i a = _mm256_cvttpd_epi32(_mm256_add_pd(_mm256_min_pd(_mm256_max_pd(_mm256_mul_pd(_mm256_loadu_pd(x + i), f), zero), top), half));
        const __m128i b = _mm256_cvttpd_epi32(_mm256_add_pd(_mm256_min_pd(_mm256_max_pd(_mm256_mul_pd(_mm256_loadu_pd(x + i + 4), f), zero), top), half));
        const __m128i w = _mm_packus_epi32(a, b);
        _mm_storel_epi64((__m128i *)(void *)(out + i), _mm_packus_epi16(w, w));
    }
    narrow_c(out + i, x + i, n - i, by);
}
AD_AVX2 static void floats_avx2(float *out, const uint8_t *x, uint64_t n, unsigned bits, int real) {
    uint64_t i = 0;
    const __m256 by = _mm256_set1_ps(bits == 16 ? 1 / 32768.0f : 1 / 2147483648.0f);      /* powers of two: times is as exact as divided by */
    const __m256i e = _mm256_set1_epi32(0x7F800000);
    if (bits == 16) for (; i + 8 <= n; i += 8) _mm256_storeu_ps(out + i, _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm_loadu_si128((const __m128i *)(const void *)(x + 2 * i)))), by));
    else for (; i + 8 <= n; i += 8) {
        const __m256i v = _mm256_loadu_si256((const __m256i *)(const void *)(x + 4 * i));
        _mm256_storeu_ps(out + i, real ? _mm256_castsi256_ps(_mm256_andnot_si256(_mm256_cmpeq_epi32(_mm256_and_si256(v, e), e), v)) : _mm256_mul_ps(_mm256_cvtepi32_ps(v), by));
    }
    floats_c(out + i, x + i * (bits / 8), n - i, bits, real);
}
#endif

/* ================================================================ NEON */
#ifdef VK_ARM
static inline int32x4_t ad_four(const uint8_t *p, unsigned each, int twice) {
    uint16x4_t x;
    if (each == 1) { uint8_t t[8] = {0}; memcpy(t, p, twice ? 2 : 4); x = vget_low_u16(vmovl_u8(vld1_u8(t))); } else { uint8_t t[8] = {0}; memcpy(t, p, twice ? 4 : 8); x = vreinterpret_u16_u8(vld1_u8(t)); }
    return vreinterpretq_s32_u32(vmovl_u16(twice ? vzip1_u16(x, x) : x));
}
static void colour_neon(uint8_t *out, const uint8_t *y, const uint8_t *u, const uint8_t *v, uint64_t n, unsigned each, int across, const AdColour *k) {
    const int32x4_t top = vdupq_n_s32(k->top), black = vdupq_n_s32(k->black), mid = vdupq_n_s32(k->half), round = vdupq_n_s32(1 << (k->shift - 1)), by = vdupq_n_s32(-k->shift);
    uint64_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint16x4_t r[2], g[2], b[2];
        for (unsigned h = 0; h < 2; h++) {
            const uint64_t at = (i + 4 * h) * each, c = across ? at / 2 : at;
            const int32x4_t l = vmlaq_n_s32(round, vsubq_s32(vminq_s32(ad_four(y + at, each, 0), top), black), k->light);
            const int32x4_t p = vsubq_s32(vminq_s32(ad_four(u + c, each, across), top), mid), q = vsubq_s32(vminq_s32(ad_four(v + c, each, across), top), mid);
            r[h] = vqmovun_s32(vshlq_s32(vmlaq_n_s32(l, q, k->vr), by));      /* cuts at 0 and 65535 */
            g[h] = vqmovun_s32(vshlq_s32(vmlsq_n_s32(vmlsq_n_s32(l, p, k->ug), q, k->vg), by));
            b[h] = vqmovun_s32(vshlq_s32(vmlaq_n_s32(l, p, k->ub), by));
        }
        const uint16x8_t rr = vcombine_u16(r[0], r[1]), gg = vcombine_u16(g[0], g[1]), bb = vcombine_u16(b[0], b[1]);
        if (each == 1) { const uint8x8x3_t z = {{vqmovn_u16(rr), vqmovn_u16(gg), vqmovn_u16(bb)}}; vst3_u8(out + 3 * i, z); }
        else { const uint16x8x3_t z = {{rr, gg, bb}}; uint16_t t[24]; vst3q_u16(t, z); memcpy(out + 6 * i, t, sizeof t); }
    }
    colour_some(out, y, u, v, i, n, each, across, k);
}
static void widen_neon(double *out, const uint8_t *x, uint64_t n, unsigned each) {
    uint64_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const int32x4_t v = ad_four(x + i * each, each, 0);
        vst1q_f64(out + i, vcvtq_f64_s64(vmovl_s32(vget_low_s32(v)))); vst1q_f64(out + i + 2, vcvtq_f64_s64(vmovl_high_s32(v)));
    }
    widen_c(out + i, x + i * each, n - i, each);
}
static void floats_neon(float *out, const uint8_t *x, uint64_t n, unsigned bits, int real) {
    uint64_t i = 0;
    const uint32x4_t e = vdupq_n_u32(0x7F800000u);
    if (bits == 16) for (; i + 4 <= n; i += 4) vst1q_f32(out + i, vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(vreinterpret_s16_u8(vld1_u8(x + 2 * i)))), 1 / 32768.0f));
    else for (; i + 4 <= n; i += 4) {
        const uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(x + 4 * i));
        vst1q_f32(out + i, real ? vreinterpretq_f32_u32(vbicq_u32(v, vceqq_u32(vandq_u32(v, e), e))) : vmulq_n_f32(vcvtq_f32_s32(vreinterpretq_s32_u32(v)), 1 / 2147483648.0f));
    }
    floats_c(out + i, x + i * (bits / 8), n - i, bits, real);
}
#endif

/* ================================================================ which one */

static AdKernels ad_best;
static pthread_once_t ad_once = PTHREAD_ONCE_INIT;
static void ad_fill(void) {
    const char *is = vk()->name;
    ad_best = (AdKernels){"plain", colour_c, widen_c, narrow_c, floats_c};
#ifdef VK_X86
    ad_mix_fill();
    if (!strcmp(is, "avx2") || !strcmp(is, "avx512")) ad_best = (AdKernels){"avx2", colour_avx2, widen_avx2, narrow_avx2, floats_avx2};
#endif
#ifdef VK_ARM
    if (!strcmp(is, "neon")) ad_best = (AdKernels){"neon", colour_neon, widen_neon, narrow_c, floats_neon};
#endif
    (void)is;
}
static const AdKernels *ad_kernels(void) { pthread_once(&ad_once, ad_fill); return &ad_best; }

/* ================================================================ whole pictures, in stripes on several threads */

enum { AD_STRIPE = 1 << 16, AD_LINE = 1536 };                         /* places that are worth a turn of a thread; places that are changed at a time, so that they stay in the nearest cache */

/* The numbers of BT.601, BT.709 and BT.2020: how much red and blue add to the brightness. From them follows everything else. One byte comes out as one byte, more as two */
static AdColour ad_colour(uint32_t matrix, int full, uint32_t depth) {
    const double kr = matrix == 1 ? 0.299 : matrix == 2 ? 0.2126 : 0.2627, kb = matrix == 1 ? 0.114 : matrix == 2 ? 0.0722 : 0.0593, kg = 1 - kr - kb;
    const int32_t step = 1 << (depth - 8), top = (1 << depth) - 1;
    AdColour k = {.black = full ? 0 : 16 * step, .half = 128 * step, .top = top, .shift = depth == 8 ? 20 : 12, .most = depth == 8 ? 255 : 65535};      /* so many bits that no sum of three products reaches 2^31 */
    const double one = (double)k.most * (1 << k.shift), light = one / (full ? top : 219 * step), colour = one / (full ? top : 224 * step);
    k.light = (int32_t)lrint(light);
    k.vr = (int32_t)lrint(2 * (1 - kr) * colour); k.ub = (int32_t)lrint(2 * (1 - kb) * colour);
    k.ug = (int32_t)lrint(2 * (1 - kb) * kb / kg * colour); k.vg = (int32_t)lrint(2 * (1 - kr) * kr / kg * colour);
    return k;
}
typedef struct { const VcolAddonAnswer *a; double *out; AdColour k; uint32_t lines; uint64_t wide; } AdJob;
static void ad_stripe(uint64_t part, void *ctx) {
    const AdJob *j = (const AdJob *)ctx; const VcolAddonAnswer *a = j->a; const AdKernels *K = ad_kernels();
    const unsigned each = a->bits > 8 ? 2 : 1; const uint64_t w = a->width, h = a->height, ch = a->channels, to = (part + 1) * j->lines < h ? (part + 1) * j->lines : h;
    if (!a->planes) { const uint64_t from = part * j->lines * w * ch; K->widen(j->out + from, a->data + from * each, to * w * ch - from, each); return; }
    const uint64_t cw = j->wide, high = a->planes & 4 ? (h + 1) / 2 : h; const int across = (a->planes & 2) != 0;
    const uint8_t *cb = a->data + w * h * each, *cr = cb + cw * high * each; uint8_t line[AD_LINE * 6];
    for (uint64_t y = part * j->lines; y < to; y++) for (uint64_t x = 0; x < w; x += AD_LINE) {      /* AD_LINE is even: a piece never begins in the middle of a pair */
        const uint64_t n = w - x < AD_LINE ? w - x : AD_LINE, c = ((a->planes & 4 ? y / 2 : y) * cw + (across ? x / 2 : x)) * each;
        K->colour(line, a->data + (y * w + x) * each, cb + c, cr + c, n, each, across, &j->k);
        K->widen(j->out + (y * w + x) * 3, line, 3 * n, each);
    }
}
static int ad_picture(const VcolAddonAnswer *a, double *out, int threads) {
    const uint64_t w = a->width, h = a->height; if (!w || !h || !((a->bits >= 8 && a->bits <= 12 && a->planes) || a->bits == 8 || a->bits == 16)) return -1;
    AdJob j = {.a = a, .out = out, .wide = a->planes & 2 ? (w + 1) / 2 : w};
    const uint64_t numbers = a->planes ? w * h + 2 * j.wide * (a->planes & 4 ? (h + 1) / 2 : h) : w * h * a->channels;
    if (a->len != numbers * (a->bits > 8 ? 2 : 1) || (a->planes && a->channels != 3)) return -1;
    if (a->planes) j.k = ad_colour(a->matrix, a->full != 0, a->bits);
    j.lines = w < AD_STRIPE ? (uint32_t)(AD_STRIPE / w) : 1; j.lines += j.lines & 1;      /* even: two lines that share their colours stay together */
    w5_map(threads, (h + j.lines - 1) / j.lines, ad_stripe, &j);
    return 0;
}
typedef struct { const double *x; uint64_t places; uint32_t ch; double by; uint8_t *out; } AdNarrow;
static void ad_narrow_some(uint64_t part, void *ctx) {
    const AdNarrow *j = (const AdNarrow *)ctx; const uint64_t from = part * AD_STRIPE, to = j->places - from < AD_STRIPE ? j->places : from + AD_STRIPE;
    const AdKernels *K = ad_kernels(); uint8_t t[4096];
    if (j->ch == 3) { K->narrow(j->out + 3 * from, j->x + 3 * from, 3 * (to - from), j->by); return; }
    const uint64_t most = sizeof t / j->ch;                          /* grey, with or without opacity: three times the first number; four numbers: without the last */
    for (uint64_t k = from; k < to; k += most) {
        const uint64_t n = to - k < most ? to - k : most; K->narrow(t, j->x + k * j->ch, n * j->ch, j->by);
        for (uint64_t q = 0; q < n; q++) for (uint32_t z = 0; z < 3; z++) j->out[3 * (k + q) + z] = t[q * j->ch + (j->ch < 3 ? 0 : z)];
    }
}
static void ad_rgb(const double *x, uint64_t places, uint32_t ch, double by, uint8_t *out, int threads) {
    AdNarrow j = {x, places, ch, by, out};
    w5_map(threads, (places + AD_STRIPE - 1) / AD_STRIPE, ad_narrow_some, &j);
}
