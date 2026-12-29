/* kernels/cpu/intel/avx512.c: 64 bytes at a time, for processors that have AVX-512 with VBMI2: Intel from Ice Lake on, AMD from Zen 4 on. Older ones slow down when they use it, and they
 * lack the instructions that make the difference here. Part of vcol.c, after intel.c: what is not here is taken from there. */
#ifdef VK_WIDE
#if defined(__SANITIZE_ADDRESS__) && !defined(__clang__)
/* gcc 15 with its address checker: an array of 64 bytes stands 32 bytes into a frame that the checker has moved, and is read as if it stood at a multiple of 64. Without the checker its
 * place is right. clang's checker looks at these functions, and tests/kernels.c ends every buffer where memory ends that nobody may touch */
#define WIDE __attribute__((no_sanitize_address, target("avx512f,avx512bw,avx512dq,avx512vl,avx512vbmi,avx512vbmi2,avx2,bmi2,popcnt")))
#else
#define WIDE __attribute__((target("avx512f,avx512bw,avx512dq,avx512vl,avx512vbmi,avx512vbmi2,avx2,bmi2,popcnt")))
#endif
#define LOAD8(p) _mm512_loadu_si512((const void *)(p))
#define SAVE8(p, x) _mm512_storeu_si512((void *)(p), x)
#define HALF(p) _mm256_loadu_si256((const __m256i *)(const void *)(p))
#define PART(p) _mm_loadu_si128((const __m128i *)(const void *)(p))
#define SMALL(p) _mm_loadl_epi64((const __m128i *)(const void *)(p))

/* ---- values between two limits. The places of the ones among up to 64 answers: moved together as bytes, then made rows, 8 at a time. Never writes further than 8 rows behind the last */
WIDE static inline uint64_t put64(uint64_t *out, uint64_t m, uint64_t row, uint64_t bits) {
    static const uint8_t place[64] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41,
                                      42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63};
    const uint64_t some = (uint64_t)_mm_popcnt_u64(bits);
    const __m512i base = _mm512_set1_epi64((long long)row);
    uint8_t at[64];
    SAVE8(at, _mm512_maskz_compress_epi8(bits, LOAD8(place)));
    for (uint64_t q = 0; q < some; q += 8) SAVE8(out + m + q, _mm512_add_epi64(base, _mm512_cvtepu8_epi64(SMALL(at + q))));
    return m + some;
}
/* 8 answers: r holds the rows */
#define PUT_8(bits, r) do { const __mmask8 k_ = (bits); SAVE8(out + m, _mm512_maskz_compress_epi64(k_, r)); m += (uint64_t)_mm_popcnt_u32(k_); } while (0)
#define ROWS8 _mm512_add_epi64(_mm512_set1_epi64((long long)first), _mm512_setr_epi64(0, 1, 2, 3, 4, 5, 6, 7))
WIDE static uint64_t range8_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint8_t lo, uint8_t span) {
    uint64_t m = 0, i = 0;
    const __m512i l = _mm512_set1_epi8((char)lo), s = _mm512_set1_epi8((char)span);
    for (; i + 64 <= n; i += 64) { const uint64_t k = _mm512_cmple_epu8_mask(_mm512_sub_epi8(LOAD8(x + i), l), s); if (k) m = put64(out, m, first + i, k); }
    return m + range8_avx2(out + m, x + i, n - i, first + i, lo, span);
}
WIDE static uint64_t range16_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint16_t lo, uint16_t span) {
    uint64_t m = 0, i = 0;
    const __m512i l = _mm512_set1_epi16((short)lo), s = _mm512_set1_epi16((short)span);
    for (; i + 32 <= n; i += 32) { const uint64_t k = _mm512_cmple_epu16_mask(_mm512_sub_epi16(LOAD8(x + 2 * i), l), s); if (k) m = put64(out, m, first + i, k); }
    return m + range16_avx2(out + m, x + 2 * i, n - i, first + i, lo, span);
}
WIDE static uint64_t range32_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint32_t lo, uint32_t span) {
    uint64_t m = 0, i = 0;
    const __m512i l = _mm512_set1_epi32((int)lo), s = _mm512_set1_epi32((int)span), eight = _mm512_set1_epi64(8);
    __m512i r = ROWS8;
    for (; i + 16 <= n; i += 16) {
        const __mmask16 k = _mm512_cmple_epu32_mask(_mm512_sub_epi32(LOAD8(x + 4 * i), l), s);
        const __m512i r2 = _mm512_add_epi64(r, eight);
        if (k) { PUT_8((__mmask8)k, r); PUT_8((__mmask8)(k >> 8), r2); }
        r = _mm512_add_epi64(r2, eight);
    }
    return m + range32_avx2(out + m, x + 4 * i, n - i, first + i, lo, span);
}
WIDE static uint64_t rangef4_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, float lo, float hi) {
    uint64_t m = 0, i = 0;
    const __m512 l = _mm512_set1_ps(lo), h = _mm512_set1_ps(hi);
    const __m512i eight = _mm512_set1_epi64(8);
    __m512i r = ROWS8;
    for (; i + 16 <= n; i += 16) {
        const __m512 v = _mm512_castsi512_ps(LOAD8(x + 4 * i));
        const __mmask16 k = _mm512_mask_cmp_ps_mask(_mm512_cmp_ps_mask(v, l, _CMP_GE_OQ), v, h, _CMP_LE_OQ);
        const __m512i r2 = _mm512_add_epi64(r, eight);
        if (k) { PUT_8((__mmask8)k, r); PUT_8((__mmask8)(k >> 8), r2); }
        r = _mm512_add_epi64(r2, eight);
    }
    return m + rangef4_avx2(out + m, x + 4 * i, n - i, first + i, lo, hi);
}
WIDE static uint64_t range64_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, uint64_t lo, uint64_t span) {
    uint64_t m = 0, i = 0;
    const __m512i l = _mm512_set1_epi64((long long)lo), s = _mm512_set1_epi64((long long)span), eight = _mm512_set1_epi64(8);
    __m512i r = ROWS8;
    for (; i + 8 <= n; i += 8, r = _mm512_add_epi64(r, eight)) PUT_8(_mm512_cmple_epu64_mask(_mm512_sub_epi64(LOAD8(x + 8 * i), l), s), r);
    return m + range64_c(out + m, x + 8 * i, n - i, first + i, lo, span);
}
WIDE static uint64_t rangef8_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, double lo, double hi) {
    uint64_t m = 0, i = 0;
    const __m512d l = _mm512_set1_pd(lo), h = _mm512_set1_pd(hi);
    const __m512i eight = _mm512_set1_epi64(8);
    __m512i r = ROWS8;
    for (; i + 8 <= n; i += 8, r = _mm512_add_epi64(r, eight)) { const __m512d v = _mm512_castsi512_pd(LOAD8(x + 8 * i)); PUT_8(_mm512_mask_cmp_pd_mask(_mm512_cmp_pd_mask(v, l, _CMP_GE_OQ), v, h, _CMP_LE_OQ), r); }
    return m + rangef8_c(out + m, x + 8 * i, n - i, first + i, lo, hi);
}
#undef ROWS8
#undef PUT_8
/* a table of up to 256 answers lies in four registers */
WIDE static uint64_t mark_avx512(uint64_t *out, const uint8_t *x, uint64_t n, uint64_t first, unsigned w, const uint8_t *yes, uint64_t nyes) {
    uint64_t m = 0, i = 0;
    if (nyes && nyes <= 256 && n >= 64) {
        uint8_t t[256] = {0};
        memcpy(t, yes, (size_t)nyes);
        const __m512i a = LOAD8(t), b = LOAD8(t + 64), c = LOAD8(t + 128), d = LOAD8(t + 192), one = _mm512_set1_epi8(1);
        for (; i + 64 <= n; i += 64) {
            uint64_t in = ~0ull;                                     /* below 256 */
            __m512i v;
            if (w == 1) v = LOAD8(x + i);
            else if (w == 2) {
                const __m512i p = LOAD8(x + 2 * i), q = LOAD8(x + 2 * i + 64), high = _mm512_set1_epi16((short)0xFF00);
                in = (uint64_t)_mm512_testn_epi16_mask(p, high) | (uint64_t)_mm512_testn_epi16_mask(q, high) << 32;
                v = _mm512_inserti64x4(_mm512_castsi256_si512(_mm512_cvtepi16_epi8(p)), _mm512_cvtepi16_epi8(q), 1);
            } else {
                uint8_t low[64]; const __m512i high = _mm512_set1_epi32((int)0xFFFFFF00);
                in = 0;
                for (int k = 0; k < 4; k++) { const __m512i p = LOAD8(x + 4 * i + 64 * k); in |= (uint64_t)_mm512_testn_epi32_mask(p, high) << (16 * k); _mm_storeu_si128((__m128i *)(void *)(low + 16 * k), _mm512_cvtepi32_epi8(p)); }
                v = LOAD8(low);
            }
            const uint64_t k = in & _mm512_test_epi8_mask(_mm512_mask_blend_epi8(_mm512_movepi8_mask(v), _mm512_permutex2var_epi8(a, v, b), _mm512_permutex2var_epi8(c, v, d)), one);
            if (k) m = put64(out, m, first + i, k);
        }
    }
    return m + mark_c(out + m, x + i * w, n - i, first + i, w, yes, nyes);
}

/* ---- packed numbers: 16 (up to 25 bits, not to 8 bytes) or 8 (up to 57) out of one register, as long as 64 bytes may be read */
WIDE static void bits_avx512(uint8_t *out, const uint8_t *in, uint64_t n, unsigned bits, unsigned w) {
    const uint64_t end = n / 8 * bits + 9;                           /* readable bytes */
    uint64_t i = 0, at = 0;
    uint8_t sh[64];
    if (bits <= 25 && w < 8) {
        uint32_t by[16];
        for (unsigned k = 0; k < 16; k++) { by[k] = k * bits % 8; for (unsigned q = 0; q < 4; q++) sh[4 * k + q] = (uint8_t)(k * bits / 8 + q); }
        const __m512i pick = LOAD8(sh), shift = LOAD8(by), mask = _mm512_set1_epi32((int)((1u << bits) - 1));
        for (; i + 16 <= n && at + 64 <= end; i += 16, at += 2 * bits) {
            const __m512i v = _mm512_and_si512(_mm512_srlv_epi32(_mm512_permutexvar_epi8(pick, LOAD8(in + at)), shift), mask);
            if (w == 4) SAVE8(out + 4 * i, v);
            else if (w == 2) _mm256_storeu_si256((__m256i *)(void *)(out + 2 * i), _mm512_cvtepi32_epi16(v));
            else _mm_storeu_si128((__m128i *)(void *)(out + i), _mm512_cvtepi32_epi8(v));
        }
    } else if (bits <= 57) {
        uint64_t by[8];
        for (unsigned k = 0; k < 8; k++) { by[k] = k * bits % 8; for (unsigned q = 0; q < 8; q++) sh[8 * k + q] = (uint8_t)(k * bits / 8 + q); }
        const __m512i pick = LOAD8(sh), shift = LOAD8(by), mask = _mm512_set1_epi64((long long)((1ull << bits) - 1));
        for (; i + 8 <= n && at + 64 <= end; i += 8, at += bits) {
            const __m512i v = _mm512_and_si512(_mm512_srlv_epi64(_mm512_permutexvar_epi8(pick, LOAD8(in + at)), shift), mask);
            if (w == 8) SAVE8(out + 8 * i, v); else _mm256_storeu_si256((__m256i *)(void *)(out + 4 * i), _mm512_cvtepi64_epi32(v));
        }
    }
    bits_avx2(out + i * w, in + at, n - i, bits, w);
}

/* ---- differences to values */
WIDE static void sums_avx512(uint8_t *out, const uint8_t *d, uint64_t n, uint64_t first, unsigned w, unsigned dw, int zig) {
    uint64_t i = 0, last = first;
    const __m512i zero = _mm512_setzero_si512();
    memcpy(out, &first, w);
    if (w == 4 && dw <= 4) {
        const __m512i one = _mm512_set1_epi32(1), end = _mm512_set1_epi32(15);
        __m512i c = _mm512_set1_epi32((int)(uint32_t)first);
        for (; i + 16 <= n; i += 16) {
            __m512i x = dw == 1 ? _mm512_cvtepu8_epi32(PART(d + i)) : dw == 2 ? _mm512_cvtepu16_epi32(HALF(d + 2 * i)) : LOAD8(d + 4 * i);
            if (zig) x = _mm512_xor_si512(_mm512_srli_epi32(x, 1), _mm512_sub_epi32(zero, _mm512_and_si512(x, one)));
            x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 15));
            x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 14));
            x = _mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 12));
            x = _mm512_add_epi32(_mm512_add_epi32(x, _mm512_alignr_epi32(x, zero, 8)), c);
            SAVE8(out + 4 * (i + 1), x);
            c = _mm512_permutexvar_epi32(end, x);
        }
        last = (uint32_t)_mm_cvtsi128_si32(_mm512_castsi512_si128(c));
    } else if (w == 8) {
        const __m512i one = _mm512_set1_epi64(1), end = _mm512_set1_epi64(7);
        __m512i c = _mm512_set1_epi64((long long)first);
        for (; i + 8 <= n; i += 8) {
            __m512i x = dw == 1 ? _mm512_cvtepu8_epi64(SMALL(d + i)) : dw == 2 ? _mm512_cvtepu16_epi64(PART(d + 2 * i)) : dw == 4 ? _mm512_cvtepu32_epi64(HALF(d + 4 * i)) : LOAD8(d + 8 * i);
            if (zig) x = _mm512_xor_si512(_mm512_srli_epi64(x, 1), _mm512_sub_epi64(zero, _mm512_and_si512(x, one)));
            x = _mm512_add_epi64(x, _mm512_alignr_epi64(x, zero, 7));
            x = _mm512_add_epi64(x, _mm512_alignr_epi64(x, zero, 6));
            x = _mm512_add_epi64(_mm512_add_epi64(x, _mm512_alignr_epi64(x, zero, 4)), c);
            SAVE8(out + 8 * (i + 1), x);
            c = _mm512_permutexvar_epi64(end, x);
        }
        last = (uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(c));
    }
    sums_c(out + i * w, d + i * dw, n - i, last, w, dw, zig);
}

/* ---- where texts end */
WIDE static int ends_avx512(uint64_t *x, uint64_t n, uint64_t before, uint64_t minus) {
    uint64_t i = 0;
    unsigned bad = (unsigned)(before >> 63);
    __m512i last = _mm512_set1_epi64((long long)before);
    const __m512i m = _mm512_set1_epi64((long long)minus);
    for (; i + 8 <= n; i += 8) {
        const __m512i v = LOAD8(x + i);
        bad |= (unsigned)_mm512_cmplt_epi64_mask(v, _mm512_alignr_epi64(v, last, 7)) | (unsigned)_mm512_movepi64_mask(v);
        SAVE8(x + i, _mm512_sub_epi64(v, m));
        last = v;
    }
    if (bad) return 0;
    return ends_c(x + i, n - i, i ? x[i - 1] + minus : before, minus);
}

/* ---- UTF-8: utf8.h says how it works */
WIDE static int utf8_avx512(const uint8_t *s, uint64_t n) {
    UTF8_TABLES
    const __m512i a = _mm512_broadcast_i32x4(PART(t1)), b = _mm512_broadcast_i32x4(PART(t2)), c = _mm512_broadcast_i32x4(PART(t3)), low = _mm512_set1_epi8(15);
    __m512i before = _mm512_setzero_si512();
    int was = 1;                                                     /* the 64 bytes before are ASCII */
    for (uint64_t i = 0;; i += 64) {
        const int last = n - i < 64;
        const __m512i x = last ? _mm512_maskz_loadu_epi8((1ull << (n - i)) - 1, s + i) : LOAD8(s + i);      /* zeros behind the end: a character that is cut off meets them */
        const int ascii = !_mm512_movepi8_mask(x);
        if (!(ascii && was)) {
            const __m512i mid = _mm512_alignr_epi64(x, before, 6), p1 = _mm512_alignr_epi8(x, mid, 15), p2 = _mm512_alignr_epi8(x, mid, 14), p3 = _mm512_alignr_epi8(x, mid, 13);
            const __m512i odd = _mm512_ternarylogic_epi64(_mm512_shuffle_epi8(a, _mm512_and_si512(_mm512_srli_epi16(p1, 4), low)), _mm512_shuffle_epi8(b, _mm512_and_si512(p1, low)),
                                                          _mm512_shuffle_epi8(c, _mm512_and_si512(_mm512_srli_epi16(x, 4), low)), 0x80);
            const __m512i must = _mm512_or_si512(_mm512_subs_epu8(p2, _mm512_set1_epi8(0xE0 - 0x80)), _mm512_subs_epu8(p3, _mm512_set1_epi8(0xF0 - 0x80)));
            const __m512i bad = _mm512_xor_si512(_mm512_and_si512(must, _mm512_set1_epi8((char)0x80)), odd);
            if (_mm512_test_epi64_mask(bad, bad)) return 0;
        }
        before = x; was = ascii;
        if (last) return 1;
    }
}

/* ---- one byte of every number. Not the last one: what lies behind its byte may not be there */
WIDE static void pick_avx512(uint8_t *out, const uint8_t *x, uint64_t n, uint32_t step) {
    uint64_t i = 0;
    if (step == 2 || step == 4 || step == 8) {
        const uint32_t some = 128 / step;
        uint8_t at[64] = {0};
        for (uint32_t k = 0; k < some; k++) at[k] = (uint8_t)(k * step);
        const __m512i places = LOAD8(at);
        for (; i + some < n; i += some, x += 128) {
            const __m512i v = _mm512_permutex2var_epi8(LOAD8(x), places, LOAD8(x + 64));
            if (step == 2) SAVE8(out + i, v); else if (step == 4) _mm256_storeu_si256((__m256i *)(void *)(out + i), _mm512_castsi512_si256(v)); else _mm_storeu_si128((__m128i *)(void *)(out + i), _mm512_castsi512_si128(v));
        }
    }
    for (; i < n; i++, x += step) out[i] = *x;
}

/* ---- smallest and largest: as in intel.c */
WIDE static void minmaxf_avx512(const uint8_t *x, uint64_t n, unsigned w, double *lo, double *hi) {
    double a = INFINITY, b = -INFINITY, c, d; uint64_t i = 0;
    if (w == 8) {
        double t[8];
        __m512d l = _mm512_set1_pd(INFINITY), h = _mm512_set1_pd(-INFINITY);
        for (; i + 8 <= n; i += 8) { const __m512d v = _mm512_castsi512_pd(LOAD8(x + 8 * i)); l = _mm512_min_pd(v, l); h = _mm512_max_pd(v, h); }
        SAVE8(t, _mm512_castpd_si512(l)); for (int k = 0; k < 8; k++) a = t[k] < a ? t[k] : a;
        SAVE8(t, _mm512_castpd_si512(h)); for (int k = 0; k < 8; k++) b = t[k] > b ? t[k] : b;
    } else {
        float t[16];
        __m512 l = _mm512_set1_ps(INFINITY), h = _mm512_set1_ps(-INFINITY);
        for (; i + 16 <= n; i += 16) { const __m512 v = _mm512_castsi512_ps(LOAD8(x + 4 * i)); l = _mm512_min_ps(v, l); h = _mm512_max_ps(v, h); }
        SAVE8(t, _mm512_castps_si512(l)); for (int k = 0; k < 16; k++) a = t[k] < a ? t[k] : a;
        SAVE8(t, _mm512_castps_si512(h)); for (int k = 0; k < 16; k++) b = t[k] > b ? t[k] : b;
    }
    minmaxf_c(x + i * w, n - i, w, &c, &d);
    a = c < a ? c : a; b = d > b ? d : b;
    if (a == 0 || b == 0) minmaxf_c(x, n, w, &a, &b);
    *lo = a; *hi = b;
}

/* ---- the sum of unsigned numbers */
WIDE static uint64_t total_avx512(const uint8_t *x, uint64_t n, unsigned w) {
    uint64_t i = 0, t[8], all = 0; const uint64_t some = 64 / w;
    __m512i s = _mm512_setzero_si512();
    const __m512i zero = s, low4 = _mm512_set1_epi64(0xFFFFFFFFll), low2 = _mm512_set1_epi32(0xFFFF);
    for (; i + some <= n; i += some) {
        __m512i v = LOAD8(x + i * w);
        if (w == 1) v = _mm512_sad_epu8(v, zero);
        else {
            if (w == 2) v = _mm512_add_epi32(_mm512_and_si512(v, low2), _mm512_srli_epi32(v, 16));
            v = _mm512_add_epi64(_mm512_and_si512(v, low4), _mm512_srli_epi64(v, 32));
        }
        s = _mm512_add_epi64(s, v);
    }
    SAVE8(t, s);
    for (int k = 0; k < 8; k++) all += t[k];
    return all + total_c(x + i * w, n - i, w);
}

static void vk_avx512(VKernels *k) {
    k->name = "avx512"; k->range8 = range8_avx512; k->range16 = range16_avx512; k->range32 = range32_avx512; k->range64 = range64_avx512; k->rangef4 = rangef4_avx512; k->rangef8 = rangef8_avx512; k->mark = mark_avx512;
    k->bits = bits_avx512; k->sums = sums_avx512; k->ends = ends_avx512; k->utf8 = utf8_avx512; k->pick = pick_avx512;
    k->minmaxf = minmaxf_avx512; k->total = total_avx512;
}
#undef WIDE
#undef LOAD8
#undef SAVE8
#undef HALF
#undef PART
#undef SMALL
#endif
