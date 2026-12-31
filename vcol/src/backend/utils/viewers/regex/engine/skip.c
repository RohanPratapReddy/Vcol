/* skip.c: places where a hit cannot be are passed 16 or 32 bytes at a time. Part of ../regex.c
 *
 * Bytes that every hit has are looked for by the two rarest of them, at their distance; what fits is compared whole. Without such bytes: the next byte with which a hit can begin, as up to four ranges.
 * Many words at once are NOT looked for with masks that are shifted and joined (patents of Intel: US 12,307,248 and US 12,436,762, .dmp/design/patent-check.md): there the ranges and the automaton do it. */
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#include <immintrin.h>
#define RGX_X86 1
#if defined(__GNUC__) || defined(__clang__)
#define RGX_AVX2 __attribute__((target("avx2")))
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define RGX_ARM 1
#endif
#if defined(_MSC_VER) && !defined(__clang__)
static inline uint32_t rgx_ctz(uint32_t x) { unsigned long k; _BitScanForward(&k, x); return (uint32_t)k; }
#else
static inline uint32_t rgx_ctz(uint32_t x) { return (uint32_t)__builtin_ctz(x); }
#endif

/* 0: a byte that is everywhere, 9: hardly ever there. For texts, code and logs */
static uint32_t rgx_rare(uint8_t b) {
    if (b >= 'a' && b <= 'z') return (uint32_t)("14330443175231137110354647"[b - 'a'] - '0');
    if (b >= '0' && b <= '9') return b < '2' ? 2 : 3;
    if (b >= 'A' && b <= 'Z') return strchr("JKQVWXYZ", b) ? 7 : 5;
    if (b == ' ' || !b) return 0;
    if (b == '\n' || b == '.' || b == ',' || b == '-' || b == '/' || b == ':' || b == '_' || b == '"' || b == 255) return 2;
    return b == 0xC3 || b == 0xE2 || b == '\r' || b == '\t' ? 4 : b < 0x20 ? 8 : b < 0x80 ? 5 : 6;
}
static void rgx_lit_pick(RgxLit *l) {
    uint32_t a = 0, b; for (uint32_t k = 1; k < l->n; k++) if (rgx_rare(l->b[k]) > rgx_rare(l->b[a])) a = k;
    b = a ? 0 : l->n - 1; for (uint32_t k = 0; k < l->n; k++) if (k != a && (l->b[k] != l->b[a] || l->b[b] == l->b[a]) && (b == a || rgx_rare(l->b[k]) > rgx_rare(l->b[b]))) b = k;
    l->i1 = a; l->i2 = b;
}
static inline int rgx_lit_is(const RgxLit *l, const uint8_t *p) { for (uint32_t k = 0; k < l->n; k++) if ((p[k] | l->fold[k]) != l->b[k]) return 0; return 1; }
static uint64_t rgx_lit_slow(const RgxLit *l, const uint8_t *p, uint64_t from, uint64_t last) {      /* last: the last place where it can begin */
    const uint8_t a = l->b[l->i1], f = l->fold[l->i1]; for (; from <= last; from++) if ((p[from + l->i1] | f) == a && rgx_lit_is(l, p + from)) return from;
    return UINT64_MAX;
}
/* the ranges: b is in it when b - lo <= width */
static inline int rgx_span_has(const VcolRegex *re, uint8_t b) { return re->first[b]; }
#ifdef RGX_X86
static uint64_t rgx_lit_sse2(const RgxLit *l, const uint8_t *p, uint64_t from, uint64_t last) {
    const __m128i a = _mm_set1_epi8((char)l->b[l->i1]), b = _mm_set1_epi8((char)l->b[l->i2]), fa = _mm_set1_epi8((char)l->fold[l->i1]), fb = _mm_set1_epi8((char)l->fold[l->i2]);
    for (; last - from >= 15; from += 16) {
        const __m128i x = _mm_cmpeq_epi8(_mm_or_si128(_mm_loadu_si128((const __m128i *)(const void *)(p + from + l->i1)), fa), a), y = _mm_cmpeq_epi8(_mm_or_si128(_mm_loadu_si128((const __m128i *)(const void *)(p + from + l->i2)), fb), b);
        for (uint32_t m = (uint32_t)_mm_movemask_epi8(_mm_and_si128(x, y)); m; m &= m - 1) { const uint64_t at = from + rgx_ctz(m); if (rgx_lit_is(l, p + at)) return at; }
        if (last - from < 16) return UINT64_MAX;
    }
    return rgx_lit_slow(l, p, from, last);
}
static uint64_t rgx_span_sse2(const VcolRegex *re, const uint8_t *p, uint64_t from, uint64_t n) {
    __m128i lo[4], w[4]; for (uint32_t k = 0; k < re->nspan; k++) { lo[k] = _mm_set1_epi8((char)re->span[k][0]); w[k] = _mm_set1_epi8((char)re->span[k][1]); }
    for (; n - from >= 16; from += 16) {
        const __m128i x = _mm_loadu_si128((const __m128i *)(const void *)(p + from)); __m128i in = _mm_setzero_si128();
        for (uint32_t k = 0; k < re->nspan; k++) { const __m128i d = _mm_sub_epi8(x, lo[k]); in = _mm_or_si128(in, _mm_cmpeq_epi8(_mm_min_epu8(d, w[k]), d)); }
        const uint32_t m = (uint32_t)_mm_movemask_epi8(in); if (m) return from + rgx_ctz(m);
    }
    while (from < n && !rgx_span_has(re, p[from])) from++;
    return from;
}
static uint64_t rgx_lines(const uint8_t *p, uint64_t n) {
    uint64_t sum = 0, k = 0; const __m128i nl = _mm_set1_epi8('\n'), zero = _mm_setzero_si128();
    while (n - k >= 16) {
        __m128i t = zero; for (int i = 0; i < 255 && n - k >= 16; i++, k += 16) t = _mm_sub_epi8(t, _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(const void *)(p + k)), nl));
        t = _mm_sad_epu8(t, zero); sum += (uint64_t)_mm_cvtsi128_si64(t) + (uint64_t)_mm_cvtsi128_si64(_mm_unpackhi_epi64(t, t));
    }
    for (; k < n; k++) sum += p[k] == '\n';
    return sum;
}
#ifdef RGX_AVX2
RGX_AVX2 static uint64_t rgx_lit_avx2(const RgxLit *l, const uint8_t *p, uint64_t from, uint64_t last) {
    const __m256i a = _mm256_set1_epi8((char)l->b[l->i1]), b = _mm256_set1_epi8((char)l->b[l->i2]), fa = _mm256_set1_epi8((char)l->fold[l->i1]), fb = _mm256_set1_epi8((char)l->fold[l->i2]);
    for (; last - from >= 31; from += 32) {
        const __m256i x = _mm256_cmpeq_epi8(_mm256_or_si256(_mm256_loadu_si256((const __m256i *)(const void *)(p + from + l->i1)), fa), a), y = _mm256_cmpeq_epi8(_mm256_or_si256(_mm256_loadu_si256((const __m256i *)(const void *)(p + from + l->i2)), fb), b);
        for (uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_and_si256(x, y)); m; m &= m - 1) { const uint64_t at = from + rgx_ctz(m); if (rgx_lit_is(l, p + at)) return at; }
        if (last - from < 32) return UINT64_MAX;
    }
    return rgx_lit_sse2(l, p, from, last);
}
RGX_AVX2 static uint64_t rgx_span_avx2(const VcolRegex *re, const uint8_t *p, uint64_t from, uint64_t n) {
    __m256i lo[4], w[4]; for (uint32_t k = 0; k < re->nspan; k++) { lo[k] = _mm256_set1_epi8((char)re->span[k][0]); w[k] = _mm256_set1_epi8((char)re->span[k][1]); }
    for (; n - from >= 32; from += 32) {
        const __m256i x = _mm256_loadu_si256((const __m256i *)(const void *)(p + from)); __m256i in = _mm256_setzero_si256();
        for (uint32_t k = 0; k < re->nspan; k++) { const __m256i d = _mm256_sub_epi8(x, lo[k]); in = _mm256_or_si256(in, _mm256_cmpeq_epi8(_mm256_min_epu8(d, w[k]), d)); }
        const uint32_t m = (uint32_t)_mm256_movemask_epi8(in); if (m) return from + rgx_ctz(m);
    }
    return rgx_span_sse2(re, p, from, n);
}
#endif
#elif defined(RGX_ARM)
static inline uint64_t rgx_neon_mask(uint8x16_t x) { return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(x), 4)), 0); }      /* 4 bits for each byte */
static inline uint32_t rgx_ctz64(uint64_t x) { return (uint32_t)x ? rgx_ctz((uint32_t)x) : 32 + rgx_ctz((uint32_t)(x >> 32)); }
static uint64_t rgx_lit_neon(const RgxLit *l, const uint8_t *p, uint64_t from, uint64_t last) {
    const uint8x16_t a = vdupq_n_u8(l->b[l->i1]), b = vdupq_n_u8(l->b[l->i2]), fa = vdupq_n_u8(l->fold[l->i1]), fb = vdupq_n_u8(l->fold[l->i2]);
    for (; last - from >= 15; from += 16) {
        const uint8x16_t x = vceqq_u8(vorrq_u8(vld1q_u8(p + from + l->i1), fa), a), y = vceqq_u8(vorrq_u8(vld1q_u8(p + from + l->i2), fb), b);
        for (uint64_t m = rgx_neon_mask(vandq_u8(x, y)) & 0x1111111111111111ull; m; m &= m - 1) { const uint64_t at = from + rgx_ctz64(m) / 4; if (rgx_lit_is(l, p + at)) return at; }
        if (last - from < 16) return UINT64_MAX;
    }
    return rgx_lit_slow(l, p, from, last);
}
static uint64_t rgx_span_neon(const VcolRegex *re, const uint8_t *p, uint64_t from, uint64_t n) {
    for (; n - from >= 16; from += 16) {
        const uint8x16_t x = vld1q_u8(p + from); uint8x16_t in = vdupq_n_u8(0);
        for (uint32_t k = 0; k < re->nspan; k++) in = vorrq_u8(in, vcleq_u8(vsubq_u8(x, vdupq_n_u8(re->span[k][0])), vdupq_n_u8(re->span[k][1])));
        const uint64_t m = rgx_neon_mask(in); if (m) return from + rgx_ctz64(m) / 4;
    }
    while (from < n && !rgx_span_has(re, p[from])) from++;
    return from;
}
#endif
#ifndef RGX_X86
static uint64_t rgx_lines(const uint8_t *p, uint64_t n) {
    uint64_t sum = 0; while (n) { uint8_t t = 0; const uint64_t m = n < 255 ? n : 255; for (uint64_t k = 0; k < m; k++) t = (uint8_t)(t + (p[k] == '\n')); sum += t; p += m; n -= m; }
    return sum;
}
#endif
/* the first place from `from` on where the bytes stand whole in p[0 .. n), UINT64_MAX: none */
static uint64_t rgx_lit_find(const RgxLit *l, const uint8_t *p, uint64_t from, uint64_t n) {
    if (n < l->n || from > n - l->n) return UINT64_MAX;
    const uint64_t last = n - l->n;
    if (l->n == 1 && !l->fold[0]) { const uint8_t *q = (const uint8_t *)memchr(p + from, l->b[0], (size_t)(n - from)); return q ? (uint64_t)(q - p) : UINT64_MAX; }
#if defined(RGX_AVX2)
    if (last - from >= 64 && RGX_HAS_AVX2) return rgx_lit_avx2(l, p, from, last);
#endif
#if defined(RGX_X86)
    return rgx_lit_sse2(l, p, from, last);
#elif defined(RGX_ARM)
    return rgx_lit_neon(l, p, from, last);
#else
    return rgx_lit_slow(l, p, from, last);
#endif
}
/* the first byte from `from` on with which a hit can begin, n: none */
static uint64_t rgx_span_find(const VcolRegex *re, const uint8_t *p, uint64_t from, uint64_t n) {
    for (int k = 0; k < 8 && from < n; k++, from++) if (re->first[p[from]]) return from;      /* it is often near */
    if (from >= n) return n;
    if (re->nspan == 1 && !re->span[0][1]) { const uint8_t *q = (const uint8_t *)memchr(p + from, re->span[0][0], (size_t)(n - from)); return q ? (uint64_t)(q - p) : n; }
    if (re->nspan) {
#if defined(RGX_AVX2)
        if (n - from >= 64 && RGX_HAS_AVX2) return rgx_span_avx2(re, p, from, n);
#endif
#if defined(RGX_X86)
        return rgx_span_sse2(re, p, from, n);
#elif defined(RGX_ARM)
        return rgx_span_neon(re, p, from, n);
#endif
    }
    while (n - from >= 4) { if (re->first[p[from]]) return from; if (re->first[p[from + 1]]) return from + 1; if (re->first[p[from + 2]]) return from + 2; if (re->first[p[from + 3]]) return from + 3; from += 4; }
    while (from < n && !re->first[p[from]]) from++;
    return from;
}
static uint64_t rgx_line_begin(const uint8_t *p, uint64_t at) { while (at && p[at - 1] != '\n') at--; return at; }
