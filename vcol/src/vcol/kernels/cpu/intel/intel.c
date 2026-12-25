/* kernels/cpu/intel/intel.c: SSE2 and AVX2. Part of vcol.c, which includes it; empty for other processors. */
#ifdef VK_X86
#include <immintrin.h>
#define AVX2 __attribute__((target("avx2")))
#define LOAD2(p) _mm_loadu_si128((const __m128i *)(const void *)(p))
#define SAVE2(p, x) _mm_storeu_si128((__m128i *)(void *)(p), x)
#define LOAD4(p) _mm256_loadu_si256((const __m256i *)(const void *)(p))
#define SAVE4(p, x) _mm256_storeu_si256((__m256i *)(void *)(p), x)

/* ---- digit planes to numbers */
static uint64_t planes_sse2_some(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    uint64_t j = 0;
    __m128i c[8];
    for (uint32_t k = 0; k < w; k++) c[k] = _mm_set1_epi8((char)(same >> k & 1 ? plane[k][0] : 0));
#define P(k) (same >> (k) & 1 ? c[k] : LOAD2(plane[k] + j))
    if (w == 2) for (; j + 16 <= n; j += 16) {
        const __m128i a = P(0), b = P(1);
        SAVE2(out + 2 * j, _mm_unpacklo_epi8(a, b)); SAVE2(out + 2 * j + 16, _mm_unpackhi_epi8(a, b));
    } else if (w == 4) for (; j + 16 <= n; j += 16) {
        const __m128i a = P(0), b = P(1), d = P(2), e = P(3), l = _mm_unpacklo_epi8(a, b), h = _mm_unpackhi_epi8(a, b), l2 = _mm_unpacklo_epi8(d, e), h2 = _mm_unpackhi_epi8(d, e);
        SAVE2(out + 4 * j, _mm_unpacklo_epi16(l, l2)); SAVE2(out + 4 * j + 16, _mm_unpackhi_epi16(l, l2));
        SAVE2(out + 4 * j + 32, _mm_unpacklo_epi16(h, h2)); SAVE2(out + 4 * j + 48, _mm_unpackhi_epi16(h, h2));
    } else for (; j + 16 <= n; j += 16) {
        __m128i x[8], y[8];
        for (int k = 0; k < 4; k++) { const __m128i a = P(2 * k), b = P(2 * k + 1); x[k] = _mm_unpacklo_epi8(a, b); x[k + 4] = _mm_unpackhi_epi8(a, b); }
        for (int k = 0; k < 8; k += 4) { y[k] = _mm_unpacklo_epi16(x[k], x[k + 1]); y[k + 1] = _mm_unpackhi_epi16(x[k], x[k + 1]); y[k + 2] = _mm_unpacklo_epi16(x[k + 2], x[k + 3]); y[k + 3] = _mm_unpackhi_epi16(x[k + 2], x[k + 3]); }
        for (int k = 0; k < 4; k++) { const int q = k < 2 ? k : k + 2; SAVE2(out + 8 * j + 32 * k, _mm_unpacklo_epi32(y[q], y[q + 2])); SAVE2(out + 8 * j + 32 * k + 16, _mm_unpackhi_epi32(y[q], y[q + 2])); }
    }
#undef P
    return j;
}
static void planes_rest(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t j, uint64_t n, uint32_t w) {
    for (; j < n; j++) for (uint32_t k = 0; k < w; k++) out[j * w + k] = plane[k][same >> k & 1 ? 0 : j];
}
static void planes_sse2(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    if (w != 2 && w != 4 && w != 8) { planes_c(out, plane, same, n, w); return; }
    planes_rest(out, plane, same, planes_sse2_some(out, plane, same, n, w), n, w);
}
AVX2 static void planes_avx2(uint8_t *out, const uint8_t *const *plane, uint32_t same, uint64_t n, uint32_t w) {
    if (w != 2 && w != 4 && w != 8) { planes_c(out, plane, same, n, w); return; }
    uint64_t j = 0;
    __m256i c[8];
    for (uint32_t k = 0; k < w; k++) c[k] = _mm256_set1_epi8((char)(same >> k & 1 ? plane[k][0] : 0));
#define P(k) (same >> (k) & 1 ? c[k] : LOAD4(plane[k] + j))
#define TWO(at, a, b, half) SAVE4(out + w * j + 32 * (at), _mm256_permute2x128_si256(a, b, half))
    if (w == 2) for (; j + 32 <= n; j += 32) {
        const __m256i a = P(0), b = P(1), l = _mm256_unpacklo_epi8(a, b), h = _mm256_unpackhi_epi8(a, b);
        TWO(0, l, h, 0x20); TWO(1, l, h, 0x31);
    } else if (w == 4) for (; j + 32 <= n; j += 32) {
        const __m256i a = P(0), b = P(1), d = P(2), e = P(3), l = _mm256_unpacklo_epi8(a, b), h = _mm256_unpackhi_epi8(a, b), l2 = _mm256_unpacklo_epi8(d, e), h2 = _mm256_unpackhi_epi8(d, e);
        const __m256i q0 = _mm256_unpacklo_epi16(l, l2), q1 = _mm256_unpackhi_epi16(l, l2), q2 = _mm256_unpacklo_epi16(h, h2), q3 = _mm256_unpackhi_epi16(h, h2);
        TWO(0, q0, q1, 0x20); TWO(1, q2, q3, 0x20); TWO(2, q0, q1, 0x31); TWO(3, q2, q3, 0x31);
    } else for (; j + 32 <= n; j += 32) {
        __m256i x[8], y[8], z[8];
        for (int k = 0; k < 4; k++) { const __m256i a = P(2 * k), b = P(2 * k + 1); x[k] = _mm256_unpacklo_epi8(a, b); x[k + 4] = _mm256_unpackhi_epi8(a, b); }
        for (int k = 0; k < 8; k += 4) { y[k] = _mm256_unpacklo_epi16(x[k], x[k + 1]); y[k + 1] = _mm256_unpackhi_epi16(x[k], x[k + 1]); y[k + 2] = _mm256_unpacklo_epi16(x[k + 2], x[k + 3]); y[k + 3] = _mm256_unpackhi_epi16(x[k + 2], x[k + 3]); }
        for (int k = 0; k < 4; k++) { const int q = k < 2 ? k : k + 2; z[2 * k] = _mm256_unpacklo_epi32(y[q], y[q + 2]); z[2 * k + 1] = _mm256_unpackhi_epi32(y[q], y[q + 2]); }
        for (int k = 0; k < 4; k++) { TWO(k, z[2 * k], z[2 * k + 1], 0x20); TWO(k + 4, z[2 * k], z[2 * k + 1], 0x31); }
    }
#undef TWO
#undef P
    planes_rest(out, plane, same, j, n, w);
}

/* ---- packed numbers: every number is moved to a lane of its own by one shuffle, then shifted. A group is 8 numbers in `bits` bytes. Loads of 16 bytes stop where
   they would go further behind the numbers than 9 bytes; plain C does the rest */
AVX2 static void bits_avx2(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w) {
    const uint64_t end = n / 8 * bits + 9;                           /* readable bytes */
    uint64_t i = 0, at = 0;
    if (bits <= 25) {
        const unsigned half = 4 * bits / 8, more = 4 * bits % 8;
        uint8_t sh[32]; uint32_t by[8];
        for (unsigned k = 0; k < 8; k++) { const unsigned b = k < 4 ? k * bits : more + (k - 4) * bits; by[k] = b % 8; for (unsigned q = 0; q < 4; q++) sh[4 * k + q] = (uint8_t)(b / 8 + q); }
        const __m256i pick = LOAD4(sh), shift = LOAD4(by), mask = _mm256_set1_epi32((int)((1u << bits) - 1));
        for (; i + 8 <= n && at + half + 16 <= end; i += 8, at += bits) {
            __m256i v = _mm256_inserti128_si256(_mm256_castsi128_si256(LOAD2(in + at)), LOAD2(in + at + half), 1);
            v = _mm256_and_si256(_mm256_srlv_epi32(_mm256_shuffle_epi8(v, pick), shift), mask);
            const __m128i lo = _mm256_castsi256_si128(v), hi = _mm256_extracti128_si256(v, 1);
            if (w == 4) SAVE4(out + 4 * i, v);
            else if (w == 8) { SAVE4(out + 8 * i, _mm256_cvtepu32_epi64(lo)); SAVE4(out + 8 * i + 32, _mm256_cvtepu32_epi64(hi)); }
            else { const __m128i s = _mm_packus_epi32(lo, hi); if (w == 2) SAVE2(out + 2 * i, s); else _mm_storel_epi64((__m128i *)(void *)(out + i), _mm_packus_epi16(s, s)); }
        }
    } else if (bits <= 57) {
        uint8_t sh[2][32]; uint64_t by[2][4], base[4];
        for (unsigned k = 0; k < 8; k++) {
            const unsigned b = k * bits - k / 2 * 2 * bits / 8 * 8;  /* counted from the first byte of its pair */
            base[k / 2] = k / 2 * 2 * bits / 8;
            by[k / 4][k % 4] = b % 8;
            for (unsigned q = 0; q < 8; q++) sh[k / 4][8 * (k % 4) + q] = (uint8_t)(b / 8 + q);
        }
        const __m256i mask = _mm256_set1_epi64x((long long)((1ull << bits) - 1)), low = _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6);
        for (; i + 8 <= n && at + base[3] + 16 <= end; i += 8, at += bits) for (unsigned z = 0; z < 2; z++) {
            __m256i v = _mm256_inserti128_si256(_mm256_castsi128_si256(LOAD2(in + at + base[2 * z])), LOAD2(in + at + base[2 * z + 1]), 1);
            v = _mm256_and_si256(_mm256_srlv_epi64(_mm256_shuffle_epi8(v, LOAD4(sh[z])), LOAD4(by[z])), mask);
            if (w == 8) SAVE4(out + 8 * i + 32 * z, v);
            else SAVE2(out + 4 * i + 16 * z, _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(v, low)));
        }
    }
    bits_c(out + i * w, in + at, n - i, bits, w);
}

/* ---- differences to values */
AVX2 static void sums_avx2(uint8_t *out, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig) {
    uint64_t i = 0, last = first;
    memcpy(out, &first, w);
    const __m256i zero = _mm256_setzero_si256();
    if (w == 4 && dw <= 4) {
        const __m256i one = _mm256_set1_epi32(1);
        __m256i c = _mm256_set1_epi32((int)(uint32_t)first);
        for (; i + 8 <= n; i += 8) {
            __m256i x = dw == 1 ? _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(const void *)(d + i))) : dw == 2 ? _mm256_cvtepu16_epi32(LOAD2(d + 2 * i)) : LOAD4(d + 4 * i);
            if (zig) x = _mm256_xor_si256(_mm256_srli_epi32(x, 1), _mm256_sub_epi32(zero, _mm256_and_si256(x, one)));
            x = _mm256_add_epi32(x, _mm256_slli_si256(x, 4));
            x = _mm256_add_epi32(x, _mm256_slli_si256(x, 8));
            x = _mm256_add_epi32(x, _mm256_permute2x128_si256(_mm256_shuffle_epi32(x, 0xFF), x, 0x08));
            x = _mm256_add_epi32(x, c);
            SAVE4(out + 4 * (i + 1), x);
            c = _mm256_permutevar8x32_epi32(x, _mm256_set1_epi32(7));
        }
        last = (uint32_t)_mm256_cvtsi256_si32(c);
    } else if (w == 8) {
        const __m256i one = _mm256_set1_epi64x(1);
        __m256i c = _mm256_set1_epi64x((long long)first);
        for (; i + 4 <= n; i += 4) {
            __m256i x;
            if (dw == 1) { int32_t q; memcpy(&q, d + i, 4); x = _mm256_cvtepu8_epi64(_mm_cvtsi32_si128(q)); }
            else x = dw == 2 ? _mm256_cvtepu16_epi64(_mm_loadl_epi64((const __m128i *)(const void *)(d + 2 * i))) : dw == 4 ? _mm256_cvtepu32_epi64(LOAD2(d + 4 * i)) : LOAD4(d + 8 * i);
            if (zig) x = _mm256_xor_si256(_mm256_srli_epi64(x, 1), _mm256_sub_epi64(zero, _mm256_and_si256(x, one)));
            x = _mm256_add_epi64(x, _mm256_slli_si256(x, 8));
            x = _mm256_add_epi64(x, _mm256_blend_epi32(zero, _mm256_permute4x64_epi64(x, 0x50), 0xF0));
            x = _mm256_add_epi64(x, c);
            SAVE4(out + 8 * (i + 1), x);
            c = _mm256_permute4x64_epi64(x, 0xFF);
        }
        last = (uint64_t)_mm_cvtsi128_si64(_mm256_castsi256_si128(c));
    }
    sums_c(out + i * w, d + i * dw, n - i, last, w, dw, zig);
}

/* ---- values between two limits: 8 answers at a time become the places of the ones among them */
AVX2 static inline uint64_t put8(uint64_t *out, uint64_t m, uint64_t row, unsigned bits) {
    const __m256i base = _mm256_set1_epi64x((long long)row);
    const __m128i p = _mm_loadl_epi64((const __m128i *)(const void *)vk_places[bits]);
    SAVE4(out + m, _mm256_add_epi64(base, _mm256_cvtepu8_epi64(p)));
    SAVE4(out + m + 4, _mm256_add_epi64(base, _mm256_cvtepu8_epi64(_mm_srli_si128(p, 4))));
    return m + (uint64_t)__builtin_popcount(bits);
}
AVX2 static uint64_t range8_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint8_t lo, uint8_t span) {
    uint64_t m = 0, i = 0;
    const __m256i l = _mm256_set1_epi8((char)lo), s = _mm256_set1_epi8((char)span);
    for (; i + 32 <= n; i += 32) {
        const __m256i v = _mm256_sub_epi8(LOAD4(x + i), l);
        uint32_t k = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_min_epu8(v, s), v));
        for (unsigned q = 0; k; q += 8, k >>= 8) if (k & 255) m = put8(out, m, first + i + q, k & 255);
    }
    return m + range8_c(out + m, x + i, n - i, first + i, lo, span);
}
AVX2 static uint64_t range16_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint16_t lo, uint16_t span) {
    uint64_t m = 0, i = 0;
    const __m256i l = _mm256_set1_epi16((short)lo), s = _mm256_set1_epi16((short)span);
    for (; i + 16 <= n; i += 16) {
        const __m256i v = _mm256_sub_epi16(LOAD4(x + 2 * i), l), in = _mm256_cmpeq_epi16(_mm256_min_epu16(v, s), v);
        const unsigned k = (unsigned)_mm_movemask_epi8(_mm_packs_epi16(_mm256_castsi256_si128(in), _mm256_extracti128_si256(in, 1)));
        if (k & 255) m = put8(out, m, first + i, k & 255);
        if (k >> 8) m = put8(out, m, first + i + 8, k >> 8);
    }
    return m + range16_c(out + m, x + 2 * i, n - i, first + i, lo, span);
}
AVX2 static uint64_t range32_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint32_t lo, uint32_t span) {
    uint64_t m = 0, i = 0;
    const __m256i l = _mm256_set1_epi32((int)lo), s = _mm256_set1_epi32((int)span);
    for (; i + 8 <= n; i += 8) {
        const __m256i v = _mm256_sub_epi32(LOAD4(x + 4 * i), l);
        const unsigned k = (unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_min_epu32(v, s), v)));
        if (k) m = put8(out, m, first + i, k);
    }
    return m + range32_c(out + m, x + 4 * i, n - i, first + i, lo, span);
}
AVX2 static uint64_t range64_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint64_t lo, uint64_t span) {
    uint64_t m = 0, i = 0;
    const __m256i top = _mm256_set1_epi64x(INT64_MIN), l = _mm256_set1_epi64x((long long)lo), s = _mm256_xor_si256(_mm256_set1_epi64x((long long)span), top);
#define OVER(at) (unsigned)_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpgt_epi64(_mm256_xor_si256(_mm256_sub_epi64(LOAD4(x + 8 * (at)), l), top), s)))
    for (; i + 8 <= n; i += 8) { const unsigned k = 255 & ~(OVER(i) | OVER(i + 4) << 4); if (k) m = put8(out, m, first + i, k); }
#undef OVER
    return m + range64_c(out + m, x + 8 * i, n - i, first + i, lo, span);
}
AVX2 static uint64_t rangef4_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, float lo, float hi) {
    uint64_t m = 0, i = 0;
    const __m256 l = _mm256_set1_ps(lo), h = _mm256_set1_ps(hi);
    for (; i + 8 <= n; i += 8) {
        const __m256 v = _mm256_castsi256_ps(LOAD4(x + 4 * i));
        const unsigned k = (unsigned)_mm256_movemask_ps(_mm256_and_ps(_mm256_cmp_ps(v, l, _CMP_GE_OQ), _mm256_cmp_ps(v, h, _CMP_LE_OQ)));
        if (k) m = put8(out, m, first + i, k);
    }
    return m + rangef4_c(out + m, x + 4 * i, n - i, first + i, lo, hi);
}
AVX2 static uint64_t rangef8_avx2(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, double lo, double hi) {
    uint64_t m = 0, i = 0;
    const __m256d l = _mm256_set1_pd(lo), h = _mm256_set1_pd(hi);
#define INSIDE(at) (unsigned)_mm256_movemask_pd(_mm256_and_pd(_mm256_cmp_pd(_mm256_castsi256_pd(LOAD4(x + 8 * (at))), l, _CMP_GE_OQ), _mm256_cmp_pd(_mm256_castsi256_pd(LOAD4(x + 8 * (at))), h, _CMP_LE_OQ)))
    for (; i + 8 <= n; i += 8) { const unsigned k = INSIDE(i) | INSIDE(i + 4) << 4; if (k) m = put8(out, m, first + i, k); }
#undef INSIDE
    return m + rangef8_c(out + m, x + 8 * i, n - i, first + i, lo, hi);
}

/* ---- where texts end */
AVX2 static int ends_avx2(uint64_t *x, uint64_t n, uint64_t before, uint64_t minus) {
    uint64_t i = 0;
    __m256i bad = _mm256_setzero_si256(), last = _mm256_set1_epi64x((long long)before);
    const __m256i m = _mm256_set1_epi64x((long long)minus);
    for (; i + 4 <= n; i += 4) {
        const __m256i v = LOAD4(x + i), p = _mm256_blend_epi32(_mm256_permute4x64_epi64(v, 0x90), _mm256_permute4x64_epi64(last, 0xFF), 3);      /* the value before each */
        bad = _mm256_or_si256(bad, _mm256_or_si256(_mm256_cmpgt_epi64(p, v), v));
        SAVE4(x + i, _mm256_sub_epi64(v, m));
        last = v;
    }
    if (_mm256_movemask_pd(_mm256_castsi256_pd(bad)) || before >> 63) return 0;
    return ends_c(x + i, n - i, i ? x[i - 1] + minus : before, minus);
}

/* ---- whole numbers to parts of ten. There is no instruction from 8 byte numbers to doubles; between -2^51 and 2^51 adding them to the bits of 1.5 * 2^52 does it */
AVX2 static void scale_avx2(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    const __m256i half = _mm256_set1_epi64x(1ll << 51), high = _mm256_set1_epi64x(~((1ll << 52) - 1)), magic = _mm256_set1_epi64x(0x4338000000000000ll);
    const __m256d back = _mm256_set1_pd(6755399441055744.0), d = _mm256_set1_pd(by);
    uint64_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m256i v = LOAD4(x + 8 * i);
        if (!_mm256_testz_si256(_mm256_add_epi64(v, half), high)) { scale_c(out + i * w, x + 8 * i, 4, by, w); continue; }
        const __m256d q = _mm256_div_pd(_mm256_sub_pd(_mm256_castsi256_pd(_mm256_add_epi64(v, magic)), back), d);
        if (w == 8) SAVE4(out + 8 * i, _mm256_castpd_si256(q)); else SAVE2(out + 4 * i, _mm_castps_si128(_mm256_cvtpd_ps(q)));
    }
    scale_c(out + i * w, x + 8 * i, n - i, by, w);
}

/* ---- UTF-8: the first two bytes of a character decide nearly everything; three tables of 16 name the mistakes that are possible after the high half, the low half
   and before the next high half, and what all three name is one (the method of Keiser and Lemire, "Validating UTF-8 in less than one instruction per byte") */
enum { U_SHORT = 1, U_LONG = 2, U_OVER3 = 4, U_LARGE = 8, U_SURR = 16, U_OVER2 = 32, U_LARGE8 = 64, U_OVER4 = 64, U_CONTS = 128, U_ANY = U_SHORT | U_LONG | U_CONTS };
#define UTF8_TABLES \
    static const uint8_t t1[16] = {U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_LONG, U_CONTS, U_CONTS, U_CONTS, U_CONTS, U_SHORT | U_OVER2, U_SHORT, U_SHORT | U_OVER3 | U_SURR, U_SHORT | U_LARGE | U_LARGE8 | U_OVER4}, \
        t2[16] = {U_ANY | U_OVER3 | U_OVER2 | U_OVER4, U_ANY | U_OVER2, U_ANY, U_ANY, U_ANY | U_LARGE, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, \
                  U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8 | U_SURR, U_ANY | U_LARGE | U_LARGE8, U_ANY | U_LARGE | U_LARGE8}, \
        t3[16] = {U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_SHORT, U_LONG | U_OVER2 | U_CONTS | U_OVER3 | U_LARGE8 | U_OVER4, U_LONG | U_OVER2 | U_CONTS | U_OVER3 | U_LARGE, \
                  U_LONG | U_OVER2 | U_CONTS | U_SURR | U_LARGE, U_LONG | U_OVER2 | U_CONTS | U_SURR | U_LARGE, U_SHORT, U_SHORT, U_SHORT, U_SHORT};
AVX2 static int utf8_avx2(const uint8_t *s, uint64_t n) {
    UTF8_TABLES
    const __m256i a = _mm256_broadcastsi128_si256(LOAD2(t1)), b = _mm256_broadcastsi128_si256(LOAD2(t2)), c = _mm256_broadcastsi128_si256(LOAD2(t3)), low = _mm256_set1_epi8(15);
    __m256i before = _mm256_setzero_si256(), bad = before;
    uint8_t rest[32] = {0};
    int was = 1;                                                     /* the 32 bytes before are ASCII */
    for (uint64_t i = 0;; i += 32) {
        const int last = n - i < 32;
        if (last && n - i) memcpy(rest, s + i, (size_t)(n - i));     /* zeros behind the end: a character that is cut off meets them */
        const __m256i x = last ? LOAD4(rest) : LOAD4(s + i);
        const int ascii = !_mm256_movemask_epi8(x);
        if (!(ascii && was)) {
            const __m256i mid = _mm256_permute2x128_si256(before, x, 0x21), p1 = _mm256_alignr_epi8(x, mid, 15), p2 = _mm256_alignr_epi8(x, mid, 14), p3 = _mm256_alignr_epi8(x, mid, 13);
            const __m256i odd = _mm256_and_si256(_mm256_and_si256(_mm256_shuffle_epi8(a, _mm256_and_si256(_mm256_srli_epi16(p1, 4), low)), _mm256_shuffle_epi8(b, _mm256_and_si256(p1, low))),
                                                 _mm256_shuffle_epi8(c, _mm256_and_si256(_mm256_srli_epi16(x, 4), low)));
            const __m256i must = _mm256_or_si256(_mm256_subs_epu8(p2, _mm256_set1_epi8(0xE0 - 0x80)), _mm256_subs_epu8(p3, _mm256_set1_epi8(0xF0 - 0x80)));
            bad = _mm256_or_si256(bad, _mm256_xor_si256(_mm256_and_si256(must, _mm256_set1_epi8((char)0x80)), odd));
            if (!_mm256_testz_si256(bad, bad)) return 0;
        }
        before = x; was = ascii;
        if (last) return 1;
    }
}

/* ---- one byte of every number */
static void pick_sse2(uint8_t *out, const uint8_t *x, uint64_t n, uint32_t step) {
    uint64_t i = 0;
    if (step == 2 || step == 4 || step == 8) for (; i + 16 < n; i += 16, x += 16 * step) {      /* not the last number: what lies behind its byte may not be there */
        const __m128i low = step == 2 ? _mm_set1_epi16(255) : _mm_set1_epi32(255);
        __m128i v[8];
        for (uint32_t k = 0; k < step; k++) v[k] = _mm_and_si128(LOAD2(x + 16 * k), low);
        if (step == 8) for (int k = 0; k < 4; k++) v[k] = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(v[2 * k]), _mm_castsi128_ps(v[2 * k + 1]), 0x88));      /* the lower halves */
        if (step >= 4) { v[0] = _mm_packs_epi32(v[0], v[1]); v[1] = _mm_packs_epi32(v[2], v[3]); }
        SAVE2(out + i, _mm_packus_epi16(v[0], v[1]));
    }
    for (; i < n; i++, x += step) out[i] = *x;
}

/* ---- smallest and largest. min and max of the processor give their second value when one is NaN; they do not tell 0 from -0, so then plain C decides */
AVX2 static void minmaxf_avx2(const uint8_t *x, uint64_t n, unsigned w, double *lo, double *hi) {
    double t[4], a = INFINITY, b = -INFINITY; uint64_t i = 0;
    if (w == 8) {
        __m256d l = _mm256_set1_pd(INFINITY), h = _mm256_set1_pd(-INFINITY);
        for (; i + 4 <= n; i += 4) { const __m256d v = _mm256_castsi256_pd(LOAD4(x + 8 * i)); l = _mm256_min_pd(v, l); h = _mm256_max_pd(v, h); }
        SAVE4(t, _mm256_castpd_si256(l)); for (int k = 0; k < 4; k++) a = t[k] < a ? t[k] : a;
        SAVE4(t, _mm256_castpd_si256(h)); for (int k = 0; k < 4; k++) b = t[k] > b ? t[k] : b;
    } else {
        float f[8];
        __m256 l = _mm256_set1_ps(INFINITY), h = _mm256_set1_ps(-INFINITY);
        for (; i + 8 <= n; i += 8) { const __m256 v = _mm256_castsi256_ps(LOAD4(x + 4 * i)); l = _mm256_min_ps(v, l); h = _mm256_max_ps(v, h); }
        SAVE4(f, _mm256_castps_si256(l)); for (int k = 0; k < 8; k++) a = f[k] < a ? f[k] : a;
        SAVE4(f, _mm256_castps_si256(h)); for (int k = 0; k < 8; k++) b = f[k] > b ? f[k] : b;
    }
    double c, d;
    minmaxf_c(x + i * w, n - i, w, &c, &d);
    a = c < a ? c : a; b = d > b ? d : b;
    if (a == 0 || b == 0) minmaxf_c(x, n, w, &a, &b);
    *lo = a; *hi = b;
}

/* ---- the loops of loops.h again */
#ifdef __clang__
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2")
#pragma GCC optimize("O3")
#endif
#define V(name) name##_avx2
#include "../loops.h"
#undef V
#ifdef __clang__
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif

static void vk_sse2(VKernels *k) { k->name = "sse2"; k->planes = planes_sse2; k->pick = pick_sse2; }
static void vk_avx2(VKernels *k) {
    k->name = "avx2"; k->planes = planes_avx2; k->bits = bits_avx2; k->sums = sums_avx2; k->utf8 = utf8_avx2; k->ends = ends_avx2; k->scale = scale_avx2; k->minmaxf = minmaxf_avx2; loops_avx2(k);
    k->range8 = range8_avx2; k->range16 = range16_avx2; k->range32 = range32_avx2; k->range64 = range64_avx2; k->rangef4 = rangef4_avx2; k->rangef8 = rangef8_avx2;
}
#undef AVX2
#undef LOAD2
#undef SAVE2
#undef LOAD4
#undef SAVE4
#endif
