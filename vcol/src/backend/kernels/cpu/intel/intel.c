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

/* back: below 2^51 the same addition gives the whole number. Four at a time, others by plain C */
AVX2 static uint64_t unscale_avx2(uint8_t *out, const uint8_t *x, uint64_t n, double by, unsigned w) {
    const __m256d d = _mm256_set1_pd(by), most = _mm256_set1_pd(2251799813685248.0), sign = _mm256_set1_pd(-0.0), up = _mm256_set1_pd(6755399441055744.0);
    const __m256i magic = _mm256_set1_epi64x(0x4338000000000000ll);
    uint64_t i = 0, bad = 0;
    for (; i + 4 <= n; i += 4) {
        const __m256d v = w == 8 ? _mm256_castsi256_pd(LOAD4(x + 8 * i)) : _mm256_cvtps_pd(_mm_castsi128_ps(LOAD2(x + 4 * i)));
        const __m256d r = _mm256_round_pd(_mm256_mul_pd(v, d), _MM_FROUND_CUR_DIRECTION);
        if (_mm256_movemask_pd(_mm256_cmp_pd(_mm256_andnot_pd(sign, r), most, _CMP_LT_OQ)) != 15) { bad += unscale_c(out + 8 * i, x + i * w, 4, by, w); continue; }
        const __m256i q = _mm256_sub_epi64(_mm256_castpd_si256(_mm256_add_pd(r, up)), magic);
        const __m256d back = _mm256_div_pd(_mm256_add_pd(r, _mm256_setzero_pd()), d);      /* + 0: a whole number has no -0 */
        SAVE4(out + 8 * i, q);
        const unsigned same = w == 8 ? (unsigned)_mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_castpd_si256(back), LOAD4(x + 8 * i))))
                                     : (unsigned)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_castps_si128(_mm256_cvtpd_ps(back)), LOAD2(x + 4 * i))));
        bad += 4 - (unsigned)__builtin_popcount(same);
    }
    return bad + unscale_c(out + 8 * i, x + i * w, n - i, by, w);
}

/* ---- digits: four words at a time as doubles, for words of at most 50 bits; for longer ones plain C is as fast. The factor is a little more than 1 / base, by less than 2^-51 of it with the rounding of
 * the product: v / base is never made smaller than a whole number that it is, and it stays below the next one as long as v x 2^-51 < 1. So the quotient is exact, and so is what is left */
AVX2 static inline __m256d radix_as_double(__m256i v) { const __m256d two52 = _mm256_set1_pd(4503599627370496.0); return _mm256_sub_pd(_mm256_or_pd(_mm256_castsi256_pd(v), two52), two52); }
AVX2 static inline __m256d radix_digit(__m256d v, __m256d inv, __m256d base, __m128i *digit) {
    const __m256d q = _mm256_floor_pd(_mm256_mul_pd(v, inv));
    *digit = _mm256_cvttpd_epi32(_mm256_sub_pd(v, _mm256_mul_pd(q, base)));
    return q;
}
enum { RADIX_AT = 32 };                                                    /* words at a time: every step runs over all of them, so that none waits for the one before */
AVX2 static inline void radix_digits(__m256d v[RADIX_AT / 4], __m256d inv, __m256d base, __m128i (*d)[RADIX_AT / 4], unsigned n) {
    for (unsigned k = 0; k + 1 < n; k++) for (unsigned i = 0; i < RADIX_AT / 4; i++) v[i] = radix_digit(v[i], inv, base, &d[k][i]);
    for (unsigned i = 0; i < RADIX_AT / 4; i++) d[n - 1][i] = _mm256_cvttpd_epi32(v[i]);
}
AVX2 static uint64_t radix_avx2(uint8_t *out, const uint8_t *in, uint64_t words, const Radix *q, unsigned w) {
    if (q->bits > 50) return radix_c(out, in, words, q, w);
    const unsigned each = q->each, bits = q->bits;
    const double more = nextafter(1.0 / (double)q->base, 1);
    const __m256d inv = _mm256_set1_pd(more), base = _mm256_set1_pd((double)q->base), top = _mm256_set1_pd((double)q->top);
    const uint64_t few = words / RADIX_AT * RADIX_AT, step = (uint64_t)each * w, cut = (1ull << bits) - 1;
    const __m256i mask = _mm256_set1_epi64x((long long)cut), seven = _mm256_set1_epi64x(7), on = _mm256_set1_epi64x(4ll * bits);
    const __m128i two = _mm_setr_epi8(0, 1, 4, 5, 8, 9, 12, 13, -1, -1, -1, -1, -1, -1, -1, -1), one = _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    uint64_t at = 0, bad = 0;
    __m256d wrong = _mm256_setzero_pd();
    __m128i d[56][RADIX_AT / 4];
    for (unsigned k = each; k % 4; k++) memset(d[k], 0, sizeof d[k]);
    for (uint64_t j = 0; j < few; j += RADIX_AT, out += RADIX_AT * step) {
        __m256d v[RADIX_AT / 4];
        __m256i place = _mm256_set_epi64x((long long)(at % 8 + 3 * bits), (long long)(at % 8 + 2 * bits), (long long)(at % 8 + bits), (long long)(at % 8));
        for (unsigned i = 0; i < RADIX_AT / 4; i++, place = _mm256_add_epi64(place, on)) {
            const uint64_t t = at + 4ull * i * bits;                 /* four reads of 8 bytes: on some processors faster than one gather */
#define TWO(a, b) _mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i *)(const void *)(in + (a) / 8)), _mm_loadl_epi64((const __m128i *)(const void *)(in + (b) / 8)))
            const __m256i x = _mm256_inserti128_si256(_mm256_castsi128_si256(TWO(t, t + bits)), TWO(t + 2 * bits, t + 3 * bits), 1);
#undef TWO
            v[i] = radix_as_double(_mm256_and_si256(_mm256_srlv_epi64(x, _mm256_and_si256(place, seven)), mask));
            wrong = _mm256_or_pd(wrong, _mm256_cmp_pd(v[i], top, _CMP_GE_OQ));
        }
        at += RADIX_AT * bits;
        radix_digits(v, inv, base, d, each);
        /* digits k .. k + 3 of four words -> four digits of one word. What is written too much, up to 3 numbers, belongs to the next word: that one is written later, so the words go one after another */
        for (unsigned i = 0; i < RADIX_AT; i += 4) {
            __m128i z[56];
            if (each <= 4 && w >= 2) {                                   /* the usual case without the loops below */
                const __m128i a = _mm_unpacklo_epi32(d[0][i / 4], d[1][i / 4]), b = _mm_unpackhi_epi32(d[0][i / 4], d[1][i / 4]), c = _mm_unpacklo_epi32(d[2][i / 4], d[3][i / 4]), e = _mm_unpackhi_epi32(d[2][i / 4], d[3][i / 4]);
                const __m128i y0 = _mm_unpacklo_epi64(a, c), y1 = _mm_unpackhi_epi64(a, c), y2 = _mm_unpacklo_epi64(b, e), y3 = _mm_unpackhi_epi64(b, e);
                uint8_t *o = out + i * step;
                if (w == 4) { SAVE2(o, y0); SAVE2(o + step, y1); SAVE2(o + 2 * step, y2); SAVE2(o + 3 * step, y3); }
                else if (w == 2) {
                    const __m128i m = _mm_shuffle_epi8(y0, two), n = _mm_shuffle_epi8(y1, two), g = _mm_shuffle_epi8(y2, two), h = _mm_shuffle_epi8(y3, two);
                    _mm_storel_epi64((__m128i *)(void *)o, m); _mm_storel_epi64((__m128i *)(void *)(o + step), n); _mm_storel_epi64((__m128i *)(void *)(o + 2 * step), g); _mm_storel_epi64((__m128i *)(void *)(o + 3 * step), h);
                } else { SAVE4(o, _mm256_cvtepu32_epi64(y0)); SAVE4(o + step, _mm256_cvtepu32_epi64(y1)); SAVE4(o + 2 * step, _mm256_cvtepu32_epi64(y2)); SAVE4(o + 3 * step, _mm256_cvtepu32_epi64(y3)); }
                continue;
            }
            for (unsigned k = 0; k < each; k += 4) {
                const __m128i d0 = d[k][i / 4], d1 = d[k + 1][i / 4], d2 = d[k + 2][i / 4], d3 = d[k + 3][i / 4];
                const __m128i a = _mm_unpacklo_epi32(d0, d1), b = _mm_unpackhi_epi32(d0, d1), c = _mm_unpacklo_epi32(d2, d3), e = _mm_unpackhi_epi32(d2, d3);
                z[k] = _mm_unpacklo_epi64(a, c); z[k + 1] = _mm_unpackhi_epi64(a, c); z[k + 2] = _mm_unpacklo_epi64(b, e); z[k + 3] = _mm_unpackhi_epi64(b, e);
            }
#define PUT(how) for (unsigned g = 0; g < 4; g++) for (unsigned k = 0; k < each; k += 4) { uint8_t *o = out + (i + g) * step + k * w; const __m128i y = z[k + g]; how; }
            if (w == 4) { PUT(SAVE2(o, y)) } else if (w == 8) { PUT(SAVE4(o, _mm256_cvtepu32_epi64(y))) }
            else if (w == 2) { PUT(_mm_storel_epi64((__m128i *)(void *)o, _mm_shuffle_epi8(y, two))) } else { PUT(const int f = _mm_cvtsi128_si32(_mm_shuffle_epi8(y, one)); memcpy(o, &f, 4)) }
#undef PUT
        }
    }
    bad |= (uint64_t)_mm256_movemask_pd(wrong);
    for (uint64_t j = few; j < words; j++, at += bits) {
        const uint8_t *b = in + at / 8; const unsigned sh = at % 8; uint64_t x; memcpy(&x, b, 8);
        x = (x >> sh | (uint64_t)b[8] << 1 << (63 - sh)) & cut;
        bad |= x >= q->top;
        for (unsigned k = 0; k < each; k++, out += w) { const uint64_t y = x % q->base; memcpy(out, &y, w); x /= q->base; }
    }
    return bad;
}

/* ---- runs: always whole registers, the next run overwrites what was too much. The last ones, where that would be behind the end, by plain C */
AVX2 static void runs_avx2(uint8_t *out, const uint8_t *end, const uint8_t *x, const uint8_t *len, uint64_t m, unsigned w, unsigned l) {
    uint64_t j = 0;
#define RUNS(T, SET) for (; j < m; j++) { \
        T v; memcpy(&v, x + j * sizeof v, sizeof v); \
        const uint64_t n = len_at(len, j, l) * sizeof v; const __m256i a = SET; uint8_t *const to = out + n; \
        if ((uint64_t)(end - out) < n + 32) break; \
        do { SAVE4(out, a); out += 32; } while (out < to); \
        out = to; }
    if (w == 1) RUNS(uint8_t, _mm256_set1_epi8((char)v)) else if (w == 2) RUNS(uint16_t, _mm256_set1_epi16((short)v)) else if (w == 4) RUNS(uint32_t, _mm256_set1_epi32((int)v)) else RUNS(uint64_t, _mm256_set1_epi64x((long long)v))
#undef RUNS
    runs_c(out, end, x + j * w, len + j * l, m - j, w, l);
}

/* ---- UTF-8: utf8.h says how it works */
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

/* ---- sums of numbers with a fraction: a sum can not be split without another result, but eight rows can be summed next to each other */
#define TURN4(p, n, c0, c1, c2, c3) do { \
    const __m256d r0 = _mm256_loadu_pd(p), r1 = _mm256_loadu_pd((p) + (n)), r2 = _mm256_loadu_pd((p) + 2 * (n)), r3 = _mm256_loadu_pd((p) + 3 * (n)); \
    const __m256d a = _mm256_unpacklo_pd(r0, r1), b = _mm256_unpackhi_pd(r0, r1), e = _mm256_unpacklo_pd(r2, r3), f = _mm256_unpackhi_pd(r2, r3); \
    c0 = _mm256_permute2f128_pd(a, e, 0x20); c1 = _mm256_permute2f128_pd(b, f, 0x20); c2 = _mm256_permute2f128_pd(a, e, 0x31); c3 = _mm256_permute2f128_pd(b, f, 0x31); } while (0)
#define ONE4(p, n) _mm256_set_pd((p)[3 * (n)], (p)[2 * (n)], (p)[n], (p)[0])
AVX2 static void dots_avx2(double *out, const double *x, const double *rows, uint64_t count, uint64_t n) {
    uint64_t a = 0;
#define ADD(s, v, c) s = _mm256_add_pd(s, _mm256_mul_pd(v, c))
    for (; a + 4 <= count; a += 8) {
        const int two = a + 8 <= count; const double *p = rows + a * n, *q = two ? p + 4 * n : p; uint64_t k = 0;
        __m256d s = _mm256_setzero_pd(), t = s, c0, c1, c2, c3;
        for (; k + 4 <= n; k += 4) {
            const __m256d x0 = _mm256_broadcast_sd(x + k), x1 = _mm256_broadcast_sd(x + k + 1), x2 = _mm256_broadcast_sd(x + k + 2), x3 = _mm256_broadcast_sd(x + k + 3);
            TURN4(p + k, n, c0, c1, c2, c3); ADD(s, x0, c0); ADD(s, x1, c1); ADD(s, x2, c2); ADD(s, x3, c3);
            if (two) { TURN4(q + k, n, c0, c1, c2, c3); ADD(t, x0, c0); ADD(t, x1, c1); ADD(t, x2, c2); ADD(t, x3, c3); }
        }
        for (; k < n; k++) { const __m256d v = _mm256_broadcast_sd(x + k); ADD(s, v, ONE4(p + k, n)); if (two) ADD(t, v, ONE4(q + k, n)); }
        _mm256_storeu_pd(out + a, s);
        if (!two) { a += 4; break; }
        _mm256_storeu_pd(out + a + 4, t);
    }
    if (a < count) dots_c(out + a, x, rows + a * n, count - a, n);
#undef ADD
}
#undef TURN4
#undef ONE4
AVX2 static uint64_t nearest_avx2(const double *d, const uint8_t *mask, const float *rows, uint64_t count, uint64_t n, int both, double *err, double *coef) {
    uint64_t best = count, a = 0;
/* the places k to k + 3 (or one) of four rows, turned: DO(g, k, c) for every place, g the group of rows, c its four numbers there */
#define PLACES(DO) do { uint64_t k = 0; \
    for (; k + 4 <= n; k += 4) { \
        const int all = !mask || (mask[k] && mask[k + 1] && mask[k + 2] && mask[k + 3]); \
        for (int g = 0; g < groups; g++) { \
            const float *p = rows + (a + 4 * (uint64_t)g) * n + k; __m128 r0 = _mm_loadu_ps(p), r1 = _mm_loadu_ps(p + n), r2 = _mm_loadu_ps(p + 2 * n), r3 = _mm_loadu_ps(p + 3 * n); \
            _MM_TRANSPOSE4_PS(r0, r1, r2, r3); \
            if (all || mask[k]) DO(g, k, _mm256_cvtps_pd(r0)); if (all || mask[k + 1]) DO(g, k + 1, _mm256_cvtps_pd(r1)); \
            if (all || mask[k + 2]) DO(g, k + 2, _mm256_cvtps_pd(r2)); if (all || mask[k + 3]) DO(g, k + 3, _mm256_cvtps_pd(r3)); \
        } } \
    for (; k < n; k++) if (!mask || mask[k]) for (int g = 0; g < groups; g++) { const float *p = rows + (a + 4 * (uint64_t)g) * n + k; DO(g, k, _mm256_cvtps_pd(_mm_set_ps(p[3 * n], p[2 * n], p[n], p[0]))); } } while (0)
#define FIRST(g, k, v) { const __m256d c = v; dot[g] = _mm256_add_pd(dot[g], _mm256_mul_pd(_mm256_broadcast_sd(d + (k)), c)); own[g] = _mm256_add_pd(own[g], _mm256_mul_pd(c, c)); }
#define SECOND(g, k, v) { const __m256d e = _mm256_sub_pd(_mm256_broadcast_sd(d + (k)), _mm256_mul_pd(by[g], v)); sum[g] = _mm256_add_pd(sum[g], _mm256_mul_pd(e, e)); }
    for (; a + 4 <= count; ) {
        const int groups = a + 8 <= count ? 2 : 1; const __m256d zero = _mm256_setzero_pd();
        __m256d dot[2] = {zero, zero}, own[2] = {zero, zero}, sum[2] = {zero, zero}, by[2] = {zero, zero};
        PLACES(FIRST);
        for (int g = 0; g < groups; g++) { by[g] = _mm256_div_pd(dot[g], own[g]); if (!both) by[g] = _mm256_andnot_pd(_mm256_cmp_pd(by[g], zero, _CMP_LT_OQ), by[g]); }
        PLACES(SECOND);
        for (int g = 0; g < groups; g++) {
            double o[4], s[4], c[4]; _mm256_storeu_pd(o, own[g]); _mm256_storeu_pd(s, sum[g]); _mm256_storeu_pd(c, by[g]);
            for (int i = 0; i < 4; i++) if (!(o[i] <= 1e-18) && s[i] < *err) { *err = s[i]; *coef = c[i]; best = a + 4 * (uint64_t)g + (uint64_t)i; }
        }
        a += 4 * (uint64_t)groups;
    }
#undef PLACES
#undef FIRST
#undef SECOND
    if (a < count) { const uint64_t b = nearest_c(d, mask, rows + a * n, count - a, n, both, err, coef); if (b < count - a) best = a + b; }
    return best;
}

/* ---- pictures with 16 bits: the numbers of one pixel at once. For 8 bits SSE2 does the same, in codec/program.c */
AVX2 static inline __attribute__((always_inline)) uint64_t pixels2(uint8_t *x, uint64_t i, uint64_t n, int mode, const uint32_t near, uint32_t far) {
#define PIXEL(at) _mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)(const void *)(x + 2 * (at))))
    const __m128i low = _mm_set1_epi32(65535); __m128i a = PIXEL(i - near), d = PIXEL(i - near - far);
    for (; i + 4 <= n; i += near) {
        const __m128i b = PIXEL(i - far), s = _mm_sub_epi32(_mm_add_epi32(a, b), d); __m128i g;
        if (mode == 4) g = _mm_max_epi32(_mm_min_epi32(a, b), _mm_min_epi32(_mm_max_epi32(a, b), s));
        else {
            const __m128i pa = _mm_abs_epi32(_mm_sub_epi32(b, d)), pb = _mm_abs_epi32(_mm_sub_epi32(a, d)), pc = _mm_abs_epi32(_mm_sub_epi32(_mm_and_si128(s, low), d));
            g = _mm_blendv_epi8(a, _mm_blendv_epi8(b, d, _mm_cmpgt_epi32(pb, pc)), _mm_or_si128(_mm_cmpgt_epi32(pa, pb), _mm_cmpgt_epi32(pa, pc)));
        }
        a = _mm_and_si128(_mm_add_epi32(PIXEL(i), g), low); d = b;
        const __m128i v = _mm_packus_epi32(a, a);
        if (near == 4) _mm_storel_epi64((__m128i *)(void *)(x + 2 * i), v);
        else { const int32_t two = _mm_cvtsi128_si32(v); const uint16_t one = (uint16_t)_mm_extract_epi16(v, 2); memcpy(x + 2 * i, &two, 4); memcpy(x + 2 * i + 4, &one, 2); }
    }
#undef PIXEL
    return i;
}
AVX2 static uint64_t pixels_avx2(uint8_t *x, uint64_t i, uint64_t n, int mode, uint32_t near, uint32_t far, unsigned w) {
    if (w != 2 || far < near + 4 || i + 4 > n) return i;
    if (near == 3) return mode == 3 ? pixels2(x, i, n, 3, 3, far) : pixels2(x, i, n, 4, 3, far);
    return mode == 3 ? pixels2(x, i, n, 3, 4, far) : pixels2(x, i, n, 4, 4, far);
}

/* ---- error correction: a byte is the sum of its two halves, and so is its product: two tables of 16 */
AVX2 static void correct_avx2(uint8_t *out, const uint8_t *x, const uint8_t *product, uint64_t n) {
    uint8_t up[16]; for (unsigned k = 0; k < 16; k++) up[k] = product[k << 4];
    const __m256i lo = _mm256_broadcastsi128_si256(LOAD2(product)), hi = _mm256_broadcastsi128_si256(LOAD2(up)), half = _mm256_set1_epi8(15); uint64_t k = 0;
    for (; k + 32 <= n; k += 32) {
        const __m256i v = LOAD4(x + k);
        SAVE4(out + k, _mm256_xor_si256(LOAD4(out + k), _mm256_xor_si256(_mm256_shuffle_epi8(lo, _mm256_and_si256(v, half)), _mm256_shuffle_epi8(hi, _mm256_and_si256(_mm256_srli_epi16(v, 4), half)))));
    }
    correct_c(out + k, x + k, product, n - k);
}

/* ---- waves: one instruction multiplies 16 numbers of 16 bits and adds them in pairs. Which pairs are not 0 is asked once, then the sums of up to 32 places stay in registers */
AVX2 static void mix_avx2(int32_t *out, const int16_t *pairs, const int16_t *c, uint64_t m, uint64_t n) {
    uint16_t at[256]; int32_t two[256]; unsigned some = 0; uint64_t i = 0;
    for (uint64_t k = 0; k < m; k += 2) { int32_t t; memcpy(&t, c + k, 4); at[some] = (uint16_t)(k / 2); two[some] = t; some += t != 0; }
#define SUM(q) s##q = _mm256_add_epi32(s##q, _mm256_madd_epi16(LOAD4(p + 16 * (q)), t))
    for (; i + 32 <= n; i += 32) {
        __m256i s0 = _mm256_setzero_si256(), s1 = s0, s2 = s0, s3 = s0;
        for (unsigned k = 0; k < some; k++) { const int16_t *p = pairs + 2 * (at[k] * n + i); const __m256i t = _mm256_set1_epi32(two[k]); SUM(0); SUM(1); SUM(2); SUM(3); }
        SAVE4(out + i, s0); SAVE4(out + i + 8, s1); SAVE4(out + i + 16, s2); SAVE4(out + i + 24, s3);
    }
    for (; i + 8 <= n; i += 8) {
        __m256i s0 = _mm256_setzero_si256();
        for (unsigned k = 0; k < some; k++) { const int16_t *p = pairs + 2 * (at[k] * n + i); const __m256i t = _mm256_set1_epi32(two[k]); SUM(0); }
        SAVE4(out + i, s0);
    }
#undef SUM
    if (i < n) {
        __m128i s = _mm_setzero_si128();
        for (unsigned k = 0; k < some; k++) s = _mm_add_epi32(s, _mm_madd_epi16(LOAD2(pairs + 2 * (at[k] * n + i)), _mm_set1_epi32(two[k])));
        SAVE2(out + i, s);
    }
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
#include "../wave.h"
#undef V
#ifdef __clang__
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif

/* a block of 8 x 8, the usual one for pictures: every row of the result is four products of pairs */
AVX2 static int wave8_avx2(int32_t *z, const int32_t *q, const int16_t *pairs, const int16_t *across, unsigned n, unsigned top) {
    if (n != 8) return wave_avx2(z, q, pairs, across, n, top);
    const __m256i low = _mm256_set1_epi32(0xFFFF), half = _mm256_set1_epi32(512), more = _mm256_set1_epi32(32768);
    __m256i t[4], w[8], far = _mm256_setzero_si256();
    for (unsigned k = 0; k < 4; k++) t[k] = _mm256_or_si256(_mm256_and_si256(LOAD4(q + 16 * k), low), _mm256_slli_epi32(LOAD4(q + 16 * k + 8), 16));
#define FOUR(a, b, d, e, c) _mm256_add_epi32(_mm256_add_epi32(_mm256_madd_epi16(a, _mm256_shuffle_epi32(c, 0x00)), _mm256_madd_epi16(b, _mm256_shuffle_epi32(c, 0x55))), \
                                             _mm256_add_epi32(_mm256_madd_epi16(d, _mm256_shuffle_epi32(c, 0xAA)), _mm256_madd_epi16(e, _mm256_shuffle_epi32(c, 0xFF))))
    for (unsigned y = 0; y < 8; y++) {
        const __m256i c = _mm256_broadcastsi128_si256(LOAD2(across + 8 * y));
        const __m256i s = top > 4 ? FOUR(t[0], t[1], t[2], t[3], c) : _mm256_add_epi32(_mm256_madd_epi16(t[0], _mm256_shuffle_epi32(c, 0x00)), _mm256_madd_epi16(t[1], _mm256_shuffle_epi32(c, 0x55)));
        w[y] = _mm256_srai_epi32(_mm256_add_epi32(s, half), 10);
        far = _mm256_or_si256(far, _mm256_add_epi32(w[y], more));
    }
    if (!_mm256_testz_si256(far, _mm256_set1_epi32((int)0xFFFF0000u))) return 0;
    const __m256i p0 = LOAD4(pairs), p1 = LOAD4(pairs + 16), p2 = LOAD4(pairs + 32), p3 = LOAD4(pairs + 48), up = _mm256_set1_epi32(1 << 18);
    for (unsigned y = 0; y < 8; y++) {
        const __m256i c = _mm256_broadcastsi128_si256(_mm_packs_epi32(_mm256_castsi256_si128(w[y]), _mm256_extracti128_si256(w[y], 1)));
        SAVE4(z + 8 * y, _mm256_srai_epi32(_mm256_add_epi32(FOUR(p0, p1, p2, p3, c), up), 19));
    }
#undef FOUR
    return 1;
}

static void vk_sse2(VKernels *k) { k->name = "sse2"; k->planes = planes_sse2; k->pick = pick_sse2; }
static void vk_avx2(VKernels *k) {
    k->name = "avx2"; k->planes = planes_avx2; k->bits = bits_avx2; k->radix = radix_avx2; k->sums = sums_avx2; k->utf8 = utf8_avx2; k->ends = ends_avx2; k->scale = scale_avx2; k->runs = runs_avx2; k->unscale = unscale_avx2; k->minmaxf = minmaxf_avx2; loops_avx2(k); waves_avx2(k); k->wave = wave8_avx2; k->pixels = pixels_avx2; k->correct = correct_avx2; k->dots = dots_avx2; k->nearest = nearest_avx2; k->colors = colors_c;      /* AVX2 was slower there */
    k->range8 = range8_avx2; k->range16 = range16_avx2; k->range32 = range32_avx2; k->range64 = range64_avx2; k->rangef4 = rangef4_avx2; k->rangef8 = rangef8_avx2;
}
#undef AVX2
#undef LOAD2
#undef SAVE2
#undef LOAD4
#undef SAVE4
#endif
