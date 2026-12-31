/* codec/ops.c: the single steps of a decode program: rANS, Huffman, bits, runs, differences ... Part of vcol.c, which includes it. */

/* see v5ops.h */
#ifdef __SSE2__
#include <emmintrin.h>
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define X86 1
#endif

/* ------------------------------------------------------------------ CRC-32 of zlib, 64 or 128 bytes at a time with carry-less products where the processor has them */

#ifdef X86
#define FOLD(x, k, y) _mm_xor_si128(_mm_xor_si128(_mm_clmulepi64_si128(x, k, 0x00), _mm_clmulepi64_si128(x, k, 0x11)), y)
#define AT(k) _mm_loadu_si128((const __m128i *)(const void *)(p + 16 * (k)))
#define K34 _mm_set_epi64x(0x00ccaa009e, 0x01751997d0)
/* a: all before p. n: a multiple of 16 */
__attribute__((target("pclmul,sse4.1"))) static V9_ALWAYS_INLINE uint32_t crc_end(__m128i a, const uint8_t *p, size_t n) {
    const __m128i k34 = K34, k5 = _mm_set_epi64x(0, 0x0163cd6124), pm = _mm_set_epi64x(0x01f7011641, 0x01db710641), low = _mm_setr_epi32(-1, 0, -1, 0);
    for (; n >= 16; p += 16, n -= 16) a = FOLD(a, k34, AT(0));
    a = _mm_xor_si128(_mm_srli_si128(a, 8), _mm_clmulepi64_si128(a, k34, 0x10));                                  /* 128 -> 64 -> 32 bits */
    a = _mm_xor_si128(_mm_srli_si128(a, 4), _mm_clmulepi64_si128(_mm_and_si128(a, low), k5, 0x00));
    __m128i b = _mm_clmulepi64_si128(_mm_and_si128(a, low), pm, 0x10);
    b = _mm_clmulepi64_si128(_mm_and_si128(b, low), pm, 0x00);
    return (uint32_t)_mm_extract_epi32(_mm_xor_si128(a, b), 1);
}
__attribute__((target("pclmul,sse4.1"))) static uint32_t crc_fold(uint32_t c, const uint8_t *p, size_t n) {      /* n >= 64, a multiple of 16; c: the inverted state */
    const __m128i k12 = _mm_set_epi64x(0x01c6e41596, 0x0154442bd4), k34 = K34;
    __m128i a = _mm_xor_si128(AT(0), _mm_cvtsi32_si128((int)c)), b = AT(1), d = AT(2), e = AT(3);
    for (p += 64, n -= 64; n >= 64; p += 64, n -= 64) { a = FOLD(a, k12, AT(0)); b = FOLD(b, k12, AT(1)); d = FOLD(d, k12, AT(2)); e = FOLD(e, k12, AT(3)); }
    a = FOLD(a, k34, b); a = FOLD(a, k34, d); a = FOLD(a, k34, e);
    return crc_end(a, p, n);
}
/* the same 128 bytes at a time: x^1056 and x^992 instead of x^544 and x^480 */
__attribute__((target("vpclmulqdq,pclmul,avx2"))) static uint32_t crc_wide(uint32_t c, const uint8_t *p, size_t n) {      /* n >= 128, a multiple of 16 */
#define FOLD4(x, k, y) _mm256_xor_si256(_mm256_xor_si256(_mm256_clmulepi64_epi128(x, k, 0x00), _mm256_clmulepi64_epi128(x, k, 0x11)), y)
#define AT4(k) _mm256_loadu_si256((const __m256i *)(const void *)(p + 32 * (k)))
    const __m256i k = _mm256_set_epi64x(0x014a7fe880, 0x01e88ef372, 0x014a7fe880, 0x01e88ef372);
    const __m128i k34 = K34;
    __m256i v[4] = {_mm256_xor_si256(AT4(0), _mm256_inserti128_si256(_mm256_setzero_si256(), _mm_cvtsi32_si128((int)c), 0)), AT4(1), AT4(2), AT4(3)};
    for (p += 128, n -= 128; n >= 128; p += 128, n -= 128) { v[0] = FOLD4(v[0], k, AT4(0)); v[1] = FOLD4(v[1], k, AT4(1)); v[2] = FOLD4(v[2], k, AT4(2)); v[3] = FOLD4(v[3], k, AT4(3)); }
    __m128i a = FOLD(_mm256_castsi256_si128(v[0]), k34, _mm256_extracti128_si256(v[0], 1));
    for (int q = 1; q < 4; q++) { a = FOLD(a, k34, _mm256_castsi256_si128(v[q])); a = FOLD(a, k34, _mm256_extracti128_si256(v[q], 1)); }
    return crc_end(a, p, n);
#undef AT4
#undef FOLD4
}
#ifdef VK_WIDE
/* 256 bytes at a time: x^2080 and x^2016. Below that, 64 with x^544 and x^480 */
__attribute__((target("avx512f,vpclmulqdq,pclmul,avx2"))) static uint32_t crc_widest(uint32_t c, const uint8_t *p, size_t n) {      /* n >= 256, a multiple of 16 */
#define FOLD8(x, k, y) _mm512_ternarylogic_epi64(_mm512_clmulepi64_epi128(x, k, 0x00), _mm512_clmulepi64_epi128(x, k, 0x11), y, 0x96)
#define AT8(k) _mm512_loadu_si512((const void *)(p + 64 * (k)))
    const __m512i k = _mm512_broadcast_i32x4(_mm_set_epi64x(0x01322d1430, 0x011542778a)), k12 = _mm512_broadcast_i32x4(_mm_set_epi64x(0x01c6e41596, 0x0154442bd4));
    const __m128i k34 = K34;
    __m512i v = _mm512_xor_si512(AT8(0), _mm512_inserti32x4(_mm512_setzero_si512(), _mm_cvtsi32_si128((int)c), 0)), v1 = AT8(1), v2 = AT8(2), v3 = AT8(3);
    for (p += 256, n -= 256; n >= 256; p += 256, n -= 256) { v = FOLD8(v, k, AT8(0)); v1 = FOLD8(v1, k, AT8(1)); v2 = FOLD8(v2, k, AT8(2)); v3 = FOLD8(v3, k, AT8(3)); }
    v = FOLD8(v, k12, v1); v = FOLD8(v, k12, v2); v = FOLD8(v, k12, v3);
    for (; n >= 64; p += 64, n -= 64) v = FOLD8(v, k12, AT8(0));
    __m128i a = FOLD(_mm512_castsi512_si128(v), k34, _mm512_extracti32x4_epi32(v, 1));
    a = FOLD(a, k34, _mm512_extracti32x4_epi32(v, 2)); a = FOLD(a, k34, _mm512_extracti32x4_epi32(v, 3));
    return crc_end(a, p, n);
#undef AT8
#undef FOLD8
}
#endif
#undef K34
#undef AT
#undef FOLD
#endif
#ifdef CPU_ASKS_CRC                                                  /* ARM has an instruction for this very sum, 8 bytes at a time. c: the inverted state */
__attribute__((target("+crc"))) static uint32_t crc_arm(uint32_t c, const uint8_t *p, uint64_t n) {
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; memcpy(&v, p, 8); __asm__("crc32x %w0, %w0, %x1" : "+r"(c) : "r"(v)); }
    for (; n; p++, n--) __asm__("crc32b %w0, %w0, %w1" : "+r"(c) : "r"((uint32_t)*p));
    return c;
}
#endif
uint32_t v5_crc(uint32_t c, const uint8_t *p, uint64_t n) {
#ifdef CPU_ASKS_CRC
    if (cpu_can(CPU_CRC)) return ~crc_arm(~c, p, n);
#endif
#ifdef X86
#ifdef VK_WIDE
    if (n >= 512 && cpu_can(CPU_CLMUL | CPU_CLMUL4 | CPU_AVX512)) { const uint64_t k = n & ~15ull; c = ~crc_widest(~c, p, (size_t)k); p += k; n -= k; }
    else
#endif
    if (n >= 64 && cpu_can(CPU_CLMUL)) { const uint64_t k = n & ~15ull; c = ~(n >= 256 && cpu_can(CPU_CLMUL4) ? crc_wide : crc_fold)(~c, p, (size_t)k); p += k; n -= k; }
#endif
    while (n) { uInt k = n > (1u << 30) ? 1u << 30 : (uInt)n; c = (uint32_t)crc32(c, p, k); p += k; n -= k; }
    return c;
}

static inline uint32_t r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t r16(const uint8_t *p) { return (uint32_t)(p[0] | p[1] << 8); }
static inline void w32(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> (8 * k)); }
static inline uint32_t rw(const uint8_t *p, unsigned w) { return w == 1 ? p[0] : w == 2 ? r16(p) : r32(p); }
static inline float rf(const uint8_t *p) { uint32_t u = r32(p); float f; memcpy(&f, &u, 4); return f; }

/* ------------------------------------------------------------------ Huffman: canonical codes of at most 11 bits, four parts */

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define LE64(v) v9_bswap64(v)
#else
#define LE64(v) (v)
#endif
enum { HB = 11 };
static inline unsigned flip(unsigned v, unsigned n) { unsigned r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }

/* codes (lowest bit first in the stream) from the lengths; -1 unless they fill the code space exactly */
static inline int codes(const uint8_t *len, uint16_t *code) {
    unsigned next = 0, total = 0;
    for (unsigned l = 1; l <= HB; l++, next <<= 1)
        for (unsigned s = 0; s < 256; s++) if (len[s] == l) { if (next >> l) return -1; code[s] = (uint16_t)flip(next++, l); total += 1u << (HB - l); }
    return total == 1u << HB ? 0 : -1;
}
/* 5 lookups use at most 55 of the 57 bits that are there and give at most 10 symbols. The four parts run side by side */
typedef struct { const uint8_t *from[4], *stop[4]; uint8_t *to[4]; uint64_t left[4]; unsigned off[4]; } Parts;
#define BEGIN(k) const uint8_t *q##k = s->from[k], *e##k = s->stop[k] - 8; uint8_t *o##k = s->to[k], *f##k = s->to[k] + s->left[k] - 10; uint64_t b##k = s->off[k]
#define TAKE(k) uint64_t v; memcpy(&v, q##k, 8); v = LE64(v) >> b##k
#define STEP(k) { uint32_t t = two[v & ((1 << HB) - 1)]; uint16_t y = (uint16_t)t; memcpy(o##k, &y, 2); o##k += t >> 24; t = t >> 16 & 255; v >>= t; b##k += t; }
#define ROUND(k) { TAKE(k); STEP(k) STEP(k) STEP(k) STEP(k) STEP(k) q##k += b##k >> 3; b##k &= 7; }
#define FINISH(k) s->left[k] -= (uint64_t)(o##k - s->to[k]); s->from[k] = q##k; s->to[k] = o##k; s->off[k] = (unsigned)b##k
static V9_ALWAYS_INLINE void huff_body(const uint32_t *restrict two, Parts *restrict s) {
    int all = 1;
    for (int k = 0; k < 4; k++) all &= s->left[k] >= 10 && s->stop[k] - s->from[k] >= 8;
    if (all) {
        BEGIN(0); BEGIN(1); BEGIN(2); BEGIN(3);
        while (q0 <= e0 && q1 <= e1 && q2 <= e2 && q3 <= e3 && o0 <= f0 && o1 <= f1 && o2 <= f2 && o3 <= f3) { ROUND(0) ROUND(1) ROUND(2) ROUND(3) }
        FINISH(0); FINISH(1); FINISH(2); FINISH(3);
    }
    for (int k = 0; k < 4; k++) if (s->left[k] >= 10 && s->stop[k] - s->from[k] >= 8) {
        BEGIN(k);
        while (qk <= ek && ok <= fk) ROUND(k)
        FINISH(k);
    }
}
#ifdef X86
__attribute__((target("bmi2"))) static void huff_bmi2(const uint32_t *two, Parts *s) { huff_body(two, s); }
#endif
static inline void huff_fast(const uint32_t *two, Parts *s) {
#ifdef X86
    if (cpu_can(CPU_BMI2)) { huff_bmi2(two, s); return; }
#endif
    huff_body(two, s);
}
int v5o_huffman(const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n) {
    uint8_t l[256]; uint16_t code[256], tab[1 << HB];
    if (len < 140 || !n) return -1;
    for (int s = 0; s < 256; s++) l[s] = p[s / 2] >> (4 * (s & 1)) & 15;
    for (int s = 0; s < 256; s++) if (l[s] > HB) return -1;
    if (codes(l, code)) return -1;
    for (unsigned s = 0; s < 256; s++) if (l[s]) for (unsigned k = code[s]; k < 1u << HB; k += 1u << l[s]) tab[k] = (uint16_t)(s | (unsigned)l[s] << 8);
    uint32_t two[1 << HB];                                               /* low bytes: the next one or two symbols; then their bits, then how many */
    for (unsigned k = 0; k < 1u << HB; k++) {
        unsigned t = tab[k], l1 = t >> 8, t2 = tab[k >> l1], l2 = t2 >> 8;
        two[k] = l1 + l2 <= HB ? (t & 255) | (t2 & 255) << 8 | (l1 + l2) << 16 | 2u << 24 : (t & 255) | l1 << 16 | 1u << 24;
    }
    uint64_t at = 140, each = (n + 3) / 4, *left; Parts z = {{0}, {0}, {0}, {0}, {0}}; const uint8_t **from = z.from, **stop = z.stop; uint8_t **to = z.to;
    left = z.left;
    for (int k = 0; k < 4; k++) {
        uint64_t size = k < 3 ? r32(p + 128 + 4 * k) : len - at;
        if (size > len - at) return -1;
        from[k] = p + at; stop[k] = from[k] + size; at += size;
        left[k] = n < each ? n : each; to[k] = out; out += left[k]; n -= left[k];
    }
    huff_fast(two, &z);
    for (int k = 0; k < 4; k++) {
        const uint8_t *q = from[k], *end = stop[k]; uint64_t m = left[k], bits = 0; out = to[k];
        unsigned skip = z.off[k], have = 0;                                /* the slow way for the rest, bit by bit exact */
        while (q < end && have <= 56) { bits |= (uint64_t)*q++ << have; have += 8; }
        if (skip) { if (have < skip) return -1; bits >>= skip; have -= skip; }
        while (m--) {
            while (q < end && have <= 56) { bits |= (uint64_t)*q++ << have; have += 8; }
            unsigned t = tab[bits & ((1 << HB) - 1)];
            if (t >> 8 > have) return -1;
            *out++ = (uint8_t)t; bits >>= t >> 8; have -= t >> 8;
        }
        if (q != end || have > 7 || bits) return -1;
    }
    return 0;
}
/* best lengths of at most HB bits: package merge */
typedef struct { uint64_t w; int32_t a, b; } Pack;                        /* a symbol: b = -1; else a pair of the level below */
static inline int by_weight(const void *x, const void *y) { const Pack *a = x, *b = y; return a->w < b->w ? -1 : a->w > b->w ? 1 : a->a - b->a; }
static inline void count_up(const Pack *lists, const int32_t *from, int level, int32_t i, uint8_t *len) {
    const Pack *p = lists + from[level] + i;
    if (p->b < 0) { len[p->a]++; return; }
    count_up(lists, from, level - 1, p->a, len); count_up(lists, from, level - 1, p->b, len);
}
static inline int lengths(const uint32_t *cnt, uint8_t *len) {
    Pack one[256], *lists = (Pack *)malloc(HB * 512 * sizeof *lists); int32_t from[HB]; int n = 0, m = 0;
    if (!lists) return -1;
    for (int s = 0; s < 256; s++) if (cnt[s]) { one[n].w = cnt[s]; one[n].a = s; one[n++].b = -1; }
    memset(len, 0, 256);
    if (n < 2) { free(lists); return -1; }
    qsort(one, (size_t)n, sizeof *one, by_weight);
    for (int l = 0; l < HB; l++) {
        Pack *q = lists + 512 * l, *below = q - 512; int i = 0, j = 0, k = 0;
        from[l] = 512 * l;
        while (i < n || j + 1 < m) {                                      /* merge the symbols with pairs of the level below */
            uint64_t w = j + 1 < m ? below[j].w + below[j + 1].w : UINT64_MAX;
            if (i < n && one[i].w <= w) q[k++] = one[i++];
            else { q[k].w = w; q[k].a = j; q[k++].b = j + 1; j += 2; }
        }
        m = k;
    }
    for (int i = 0; i < 2 * n - 2; i++) count_up(lists, from, HB - 1, i, len);
    free(lists);
    return 0;
}
int64_t v5_huffman(uint8_t *dst, size_t cap, const uint8_t *src, size_t n) {
    uint32_t cnt[256] = {0}; uint8_t len[256]; uint16_t code[256];
    if (!n || n > 32u << 20 || cap < n + n / 2 + 256) return -1;
    vk()->count(cnt, src, n);
    if (lengths(cnt, len) || codes(len, code)) return -1;
    w32(dst, (uint32_t)n);
    for (int s = 0; s < 128; s++) dst[4 + s] = (uint8_t)(len[2 * s] | len[2 * s + 1] << 4);
    uint8_t *o = dst + 144; size_t each = (n + 3) / 4;
    for (int k = 0; k < 4; k++) {
        size_t m = n < each ? n : each; uint8_t *start = o; uint64_t bits = 0; unsigned have = 0;
        n -= m;
        while (m--) { unsigned s = *src++; bits |= (uint64_t)code[s] << have; have += len[s]; while (have >= 8) { *o++ = (uint8_t)bits; bits >>= 8; have -= 8; } }
        if (have) *o++ = (uint8_t)bits;
        if (k < 3) w32(dst + 132 + 4 * k, (uint32_t)(o - start));
    }
    return o - dst;
}

/* ------------------------------------------------------------------ adaptive range coder: a bit tree per context, 11 bit chances, speed 4 */

enum { TOP = 1 << 24 };
/* LZMA: argument = log2 of the dictionary (12 to 26) | lc << 8 | lp << 12 | pb << 16, lc + lp <= 4, pb <= 4 */
uint32_t v5_lzma_arg(size_t n) {                                      /* the dictionary just holds the input; lc 3, lp 0, pb 2 */
    uint32_t d = 12;
    while (d < 26 && (1ull << d) < n) d++;
    return d | 3u << 8 | 2u << 16;
}
int v5_lzma_arg_ok(uint32_t arg) {
    uint32_t d = arg & 255, lc = arg >> 8 & 15, lp = arg >> 12 & 15, pb = arg >> 16;
    return d >= 12 && d <= 26 && lc + lp <= 4 && pb <= 4;
}
/* LZMA of version 5 files, written for vcol: one stream of known size, no end mark, no container (SPEC.md 19.5, LZMA).
 * The bits are those of LZMA (range coder of 11 bit chances, literals by context, four repeated distances), so other decoders can check them.
 * Encoder: binary tree match finder over the whole input, a cheapest path over up to 4096 positions at a time priced with the chances as they are. */

#define LZ_STATES 12
#define LZ_MIN 2
#define LZ_MAX 273
#define LZ_OPTS 4096
/* places of the chances in one array */
enum { LZ_ISMATCH = 0, LZ_ISREP = 192, LZ_G0 = 204, LZ_G1 = 216, LZ_G2 = 228, LZ_REP0LONG = 240, LZ_SLOT = 432, LZ_SPEC = 688, LZ_ALIGN = 802,
       LZ_LEN = 818, LZ_REPLEN = 1332, LZ_LIT = 1846 };
enum { LZ_CHOICE = 0, LZ_CHOICE2 = 1, LZ_LOW = 2, LZ_MID = 130, LZ_HIGH = 258 };

static inline uint32_t lz_nprobs(unsigned lc, unsigned lp) { return LZ_LIT + (0x300u << (lc + lp)); }
static inline unsigned lz_after_lit(unsigned s) { return s < 4 ? 0 : s < 10 ? s - 3 : s - 6; }
static inline unsigned lz_after_match(unsigned s) { return s < 7 ? 7 : 10; }
static inline unsigned lz_after_rep(unsigned s) { return s < 7 ? 8 : 11; }
static inline unsigned lz_after_short(unsigned s) { return s < 7 ? 9 : 11; }
static inline unsigned lz_slot(uint32_t d) { if (d < 4) return d; unsigned b = 31 - (unsigned)v9_clz32(d); return b << 1 | (d >> (b - 1) & 1); }

/* ---------------------------------------------------------------- decoder */
typedef struct { const uint8_t *p; uint64_t n, at; uint32_t range, code; int bad; } LzDec;
static inline void lzd_norm(LzDec *d) {
    if (d->range < 1u << 24) { d->range <<= 8; d->code = d->code << 8 | (d->at < d->n ? d->p[d->at] : 0); if (d->at++ >= d->n) d->bad = 1; }
}
static inline unsigned lzd_bit(LzDec *d, uint16_t *pr) {
    uint32_t bound = (d->range >> 11) * *pr; unsigned b;
    if (d->code < bound) { d->range = bound; *pr += (2048 - *pr) >> 5; b = 0; }
    else { d->range -= bound; d->code -= bound; *pr -= *pr >> 5; b = 1; }
    lzd_norm(d);
    return b;
}
static inline unsigned lzd_tree(LzDec *d, uint16_t *pr, unsigned bits) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; i++) m = m << 1 | lzd_bit(d, pr + m);
    return m - (1u << bits);
}
static inline unsigned lzd_rtree(LzDec *d, uint16_t *pr, unsigned bits) {
    unsigned m = 1, s = 0;
    for (unsigned i = 0; i < bits; i++) { unsigned b = lzd_bit(d, pr + m); m = m << 1 | b; s |= b << i; }
    return s;
}
static inline unsigned lzd_len(LzDec *d, uint16_t *pr, unsigned ps) {
    if (!lzd_bit(d, pr + LZ_CHOICE)) return lzd_tree(d, pr + LZ_LOW + ps * 8, 3);
    if (!lzd_bit(d, pr + LZ_CHOICE2)) return 8 + lzd_tree(d, pr + LZ_MID + ps * 8, 3);
    return 16 + lzd_tree(d, pr + LZ_HIGH, 8);
}
/* arg: log2 of the dictionary | lc << 8 | lp << 12 | pb << 16. 0: exactly n bytes out and every byte of p used; -1: a bad stream */
static int lz_decode(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n) {
    unsigned lc = arg >> 8 & 15, lp = arg >> 12 & 15, pb = arg >> 16;
    uint64_t dict = 1ull << (arg & 255);
    if (len < 5 || p[0]) return -1;
    uint32_t np = lz_nprobs(lc, lp);
    uint16_t *pr = (uint16_t *)malloc(np * sizeof *pr);
    if (!pr) return -1;
    for (uint32_t k = 0; k < np; k++) pr[k] = 1024;
    LzDec d = {p, len, 5, 0xFFFFFFFFu, (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4], 0};
    unsigned state = 0, pbm = (1u << pb) - 1, lpm = (1u << lp) - 1;
    uint32_t r0 = 0, r1 = 0, r2 = 0, r3 = 0;
    uint64_t at = 0;
    while (at < n && !d.bad) {
        unsigned ps = (unsigned)at & pbm;
        if (!lzd_bit(&d, pr + LZ_ISMATCH + state * 16 + ps)) {
            unsigned prev = at ? out[at - 1] : 0;
            uint16_t *lit = pr + LZ_LIT + 0x300 * (((unsigned)at & lpm) << lc | prev >> (8 - lc));
            unsigned s = 1;
            if (state >= 7) {
                unsigned mb = out[at - r0 - 1];
                do {
                    unsigned mbit = mb >> 7 & 1;
                    mb <<= 1;
                    unsigned b = lzd_bit(&d, lit + ((1 + mbit) << 8) + s);
                    s = s << 1 | b;
                    if (b != mbit) break;
                } while (s < 0x100);
            }
            while (s < 0x100) s = s << 1 | lzd_bit(&d, lit + s);
            out[at++] = (uint8_t)s;
            state = lz_after_lit(state);
            continue;
        }
        unsigned l;
        if (lzd_bit(&d, pr + LZ_ISREP + state)) {
            if (!at) return free(pr), -1;
            if (!lzd_bit(&d, pr + LZ_G0 + state)) {
                if (!lzd_bit(&d, pr + LZ_REP0LONG + state * 16 + ps)) {
                    state = lz_after_short(state);
                    if ((uint64_t)r0 >= at || (uint64_t)r0 >= dict) return free(pr), -1;
                    out[at] = out[at - r0 - 1]; at++;
                    continue;
                }
            } else {
                uint32_t t;
                if (!lzd_bit(&d, pr + LZ_G1 + state)) t = r1;
                else { if (!lzd_bit(&d, pr + LZ_G2 + state)) t = r2; else { t = r3; r3 = r2; } r2 = r1; }
                r1 = r0; r0 = t;
            }
            l = lzd_len(&d, pr + LZ_REPLEN, ps);
            state = lz_after_rep(state);
        } else {
            r3 = r2; r2 = r1; r1 = r0;
            l = lzd_len(&d, pr + LZ_LEN, ps);
            state = lz_after_match(state);
            unsigned ls = l < 3 ? l : 3, slot = lzd_tree(&d, pr + LZ_SLOT + ls * 64, 6);
            uint32_t dist = slot;
            if (slot >= 4) {
                unsigned fb = (slot >> 1) - 1;
                dist = (2 | (slot & 1)) << fb;
                if (slot < 14) dist += lzd_rtree(&d, pr + LZ_SPEC + dist - slot - 1, fb);
                else {
                    uint32_t x = 0;
                    for (unsigned k = 0; k < fb - 4; k++) {
                        d.range >>= 1; d.code -= d.range;
                        uint32_t t = 0 - (d.code >> 31);
                        d.code += d.range & t; x = x << 1 | (t + 1);
                        lzd_norm(&d);
                    }
                    dist += x << 4;
                    dist += lzd_rtree(&d, pr + LZ_ALIGN, 4);
                }
            }
            r0 = dist;
        }
        l += LZ_MIN;
        if ((uint64_t)r0 >= at || (uint64_t)r0 >= dict || l > n - at) return free(pr), -1;     /* before the start, beyond the dictionary, or past the end */
        for (unsigned k = 0; k < l; k++, at++) out[at] = out[at - r0 - 1];
    }
    free(pr);
    return d.bad || at != n || d.at != len || d.code ? -1 : 0;
}

/* ---------------------------------------------------------------- encoder */
typedef struct { uint8_t *out; uint64_t cap, n; uint64_t low; uint32_t range; uint8_t cache; uint64_t csize; int full; } LzRc;
static inline void lzr_put(LzRc *r, uint8_t b) { if (r->n < r->cap) r->out[r->n++] = b; else r->full = 1; }
static inline void lzr_shift(LzRc *r) {
    if ((uint32_t)r->low < 0xFF000000u || (r->low >> 32)) {
        uint8_t carry = (uint8_t)(r->low >> 32), t = r->cache;
        do { lzr_put(r, (uint8_t)(t + carry)); t = 0xFF; } while (--r->csize);
        r->cache = (uint8_t)(r->low >> 24);
    }
    r->csize++;
    r->low = (r->low & 0x00FFFFFFu) << 8;
}
static inline void lzr_bit(LzRc *r, uint16_t *pr, unsigned b) {
    uint32_t bound = (r->range >> 11) * *pr;
    if (!b) { r->range = bound; *pr += (2048 - *pr) >> 5; }
    else { r->low += bound; r->range -= bound; *pr -= *pr >> 5; }
    while (r->range < 1u << 24) { r->range <<= 8; lzr_shift(r); }
}
static inline void lzr_tree(LzRc *r, uint16_t *pr, unsigned bits, unsigned s) {
    unsigned m = 1;
    for (unsigned i = bits; i--;) { unsigned b = s >> i & 1; lzr_bit(r, pr + m, b); m = m << 1 | b; }
}
static inline void lzr_rtree(LzRc *r, uint16_t *pr, unsigned bits, unsigned s) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; i++) { unsigned b = s & 1; s >>= 1; lzr_bit(r, pr + m, b); m = m << 1 | b; }
}
static inline void lzr_len(LzRc *r, uint16_t *pr, unsigned l, unsigned ps) {
    if (l < 8) { lzr_bit(r, pr + LZ_CHOICE, 0); lzr_tree(r, pr + LZ_LOW + ps * 8, 3, l); }
    else if (l < 16) { lzr_bit(r, pr + LZ_CHOICE, 1); lzr_bit(r, pr + LZ_CHOICE2, 0); lzr_tree(r, pr + LZ_MID + ps * 8, 3, l - 8); }
    else { lzr_bit(r, pr + LZ_CHOICE, 1); lzr_bit(r, pr + LZ_CHOICE2, 1); lzr_tree(r, pr + LZ_HIGH, 8, l - 16); }
}

/* prices in 1/16 bit, as LZMA computes them: by squaring, no floating point */
typedef struct { uint32_t bit[128]; } LzPrice;
static inline void lz_prices(LzPrice *t) {
    for (uint32_t i = 0; i < 128; i++) {
        uint32_t w = (i << 4) + 8, c = 0;
        for (int j = 0; j < 4; j++) { w *= w; c <<= 1; while (w >= 1u << 16) { w >>= 1; c++; } }
        t->bit[i] = (11u << 4) - 15 - c;
    }
}
#define LZP(t, pr, b) ((t)->bit[((pr) ^ ((0u - (unsigned)(b)) & 2047)) >> 4])
static inline uint32_t lzp_tree(const LzPrice *t, const uint16_t *pr, unsigned bits, unsigned s) {
    uint32_t c = 0; unsigned m = 1;
    for (unsigned i = bits; i--;) { unsigned b = s >> i & 1; c += LZP(t, pr[m], b); m = m << 1 | b; }
    return c;
}
static inline uint32_t lzp_rtree(const LzPrice *t, const uint16_t *pr, unsigned bits, unsigned s) {
    uint32_t c = 0; unsigned m = 1;
    for (unsigned i = 0; i < bits; i++) { unsigned b = s & 1; s >>= 1; c += LZP(t, pr[m], b); m = m << 1 | b; }
    return c;
}
static inline uint32_t lzp_lit(const LzPrice *t, const uint16_t *lit, unsigned byte, int matched, unsigned mb) {
    uint32_t c = 0; unsigned s = 1, same = matched;
    for (int i = 7; i >= 0; i--) {
        unsigned b = byte >> i & 1;
        if (same) { unsigned mbit = mb >> i & 1; c += LZP(t, lit[((1 + mbit) << 8) + s], b); same = mbit == b; }
        else c += LZP(t, lit[s], b);
        s = s << 1 | b;
    }
    return c;
}
static inline void lzr_lit(LzRc *r, uint16_t *lit, unsigned byte, int matched, unsigned mb) {
    unsigned s = 1, same = matched;
    for (int i = 7; i >= 0; i--) {
        unsigned b = byte >> i & 1;
        if (same) { unsigned mbit = mb >> i & 1; lzr_bit(r, lit + ((1 + mbit) << 8) + s, b); same = mbit == b; }
        else lzr_bit(r, lit + s, b);
        s = s << 1 | b;
    }
}

/* match finder: hash of 2 and 3 bytes for short matches near by, a binary tree of 4 bytes for the rest. Positions are stored + 1, 0 is none */
typedef struct { const uint8_t *s; uint64_t n; uint32_t *son, *head, *h2, *h3; unsigned hbits, depth; } LzMf;
static inline unsigned lz_same(const uint8_t *a, const uint8_t *b, unsigned from, unsigned most) {
    unsigned k = from;
    for (; k + 8 <= most; k += 8) {                                   /* little endian, as everywhere: the lowest byte that differs */
        uint64_t x, y;
        memcpy(&x, a + k, 8); memcpy(&y, b + k, 8);
        if (x ^= y) return k + ((unsigned)__builtin_ctzll(x) >> 3);
    }
    while (k < most && a[k] == b[k]) k++;
    return k;
}
/* all the longer and longer matches at p: lens[], dists[] (distance - 1). p is put into the tree */
static unsigned lz_find(LzMf *m, uint64_t p, uint32_t *lens, uint32_t *dists) {
    const uint8_t *s = m->s, *cur = s + p;
    uint64_t avail = m->n - p;
    unsigned lim = avail < LZ_MAX ? (unsigned)avail : LZ_MAX, best = 1, k = 0;
    if (avail < 2) return 0;
    uint32_t a2 = (uint32_t)cur[0] | (uint32_t)cur[1] << 8, c = m->h2[a2];
    m->h2[a2] = (uint32_t)p + 1;
    if (c) { unsigned l = lz_same(s + c - 1, cur, 0, lim); if (l > best) { best = l; lens[k] = l; dists[k++] = (uint32_t)(p - c); } }
    if (avail < 3) return k;
    uint32_t a3 = ((uint32_t)cur[0] | (uint32_t)cur[1] << 8 | (uint32_t)cur[2] << 16) * 2654435761u >> 16;
    c = m->h3[a3];
    m->h3[a3] = (uint32_t)p + 1;
    if (c) { unsigned l = lz_same(s + c - 1, cur, 0, lim); if (l > best) { best = l; lens[k] = l; dists[k++] = (uint32_t)(p - c); } }
    if (avail < 4 || best >= lim) return k;
    uint32_t v4; memcpy(&v4, cur, 4);
    uint32_t h = v4 * 2654435761u >> (32 - m->hbits), cm = m->head[h];
    m->head[h] = (uint32_t)p + 1;
    uint32_t *p0 = m->son + 2 * p + 1, *p1 = m->son + 2 * p;
    unsigned l0 = 0, l1 = 0, depth = m->depth;
    for (;;) {
        if (!cm || !depth--) { *p0 = *p1 = 0; break; }
        uint64_t q = cm - 1;
        uint32_t *pair = m->son + 2 * q;
        const uint8_t *pb = s + q;
        unsigned l = l0 < l1 ? l0 : l1;
        if (pb[l] == cur[l]) {
            l = lz_same(pb, cur, l + 1, lim);
            if (l > best) { best = l; lens[k] = l; dists[k++] = (uint32_t)(p - q - 1); }
            if (l == lim) { *p1 = pair[0]; *p0 = pair[1]; break; }
        }
        if (pb[l] < cur[l]) { *p1 = cm; p1 = pair + 1; cm = *p1; l1 = l; }
        else { *p0 = cm; p0 = pair; cm = *p0; l0 = l; }
    }
    return k;
}

static int lz_mf_open(LzMf *m, const uint8_t *src, uint64_t n, unsigned depth) {
    *m = (LzMf){src, n, NULL, NULL, NULL, NULL, 16, depth ? depth : 1};
    while (m->hbits < 22 && (1ull << m->hbits) < n) m->hbits++;
    m->son = (uint32_t *)malloc((2 * n + 2) * sizeof *m->son);
    m->head = (uint32_t *)calloc((size_t)1 << m->hbits, 4); m->h2 = (uint32_t *)calloc(65536, 4); m->h3 = (uint32_t *)calloc(65536, 4);
    return m->son && m->head && m->h2 && m->h3 ? 0 : -1;
}
static void lz_mf_free(LzMf *m) { free(m->son); free(m->head); free(m->h2); free(m->h3); }

/* The matches of every place depend on the bytes alone, not on what the encoder takes. So one finder serves up to two encoders (the same bytes with two settings), each on a thread of its
 * own. Whoever needs a block that is not there makes it; a helper makes them ahead. The result never depends on who did what */
enum { LZ_BLOCK = 16384, LZ_RING = 8 };
typedef struct { uint16_t cnt[LZ_BLOCK]; uint32_t *m; uint64_t cap; } LzBlk;      /* m: for each place its lengths, then its distances */
typedef struct {
    LzMf mf; uint64_t total, made, used[2];                           /* blocks; used: the one that encoder works on, LZ_OUT: it takes none any more */
    int begun[2], making, bad, waits;
    pthread_mutex_t mu; pthread_cond_t cv;
    LzBlk *ring;
} LzShare;
#define LZ_OUT UINT64_MAX
static void lz_blk_make(LzShare *h) {                                 /* the lock is held, and let go meanwhile */
    const uint64_t b = h->made, from = b * LZ_BLOCK, end = h->mf.n - from < LZ_BLOCK ? h->mf.n : from + LZ_BLOCK;
    LzBlk *k = &h->ring[b % LZ_RING];
    uint32_t dist[LZ_MAX + 8];
    int bad = 0;
    h->making = 1;
    pthread_mutex_unlock(&h->mu);
    for (uint64_t p = from, at = 0; p < end; p++) {
        if (k->cap - at < 2 * (LZ_MAX + 8)) {
            uint32_t *m = (uint32_t *)realloc(k->m, (size_t)(k->cap * 2 + 8 * LZ_BLOCK) * 4);
            if (!m) { bad = 1; break; }
            k->m = m; k->cap = k->cap * 2 + 8 * LZ_BLOCK;
        }
        const unsigned c = lz_find(&h->mf, p, k->m + at, dist);
        memcpy(k->m + at + c, dist, c * 4u);
        k->cnt[p - from] = (uint16_t)c; at += 2 * c;
    }
    pthread_mutex_lock(&h->mu);
    h->making = 0;
    if (bad) h->bad = 1; else h->made++;
    if (h->waits) pthread_cond_broadcast(&h->cv);
}
static inline void lz_wait(LzShare *h) { h->waits++; pthread_cond_wait(&h->cv, &h->mu); h->waits--; }
static inline uint64_t lz_slowest(const LzShare *h) { return h->used[0] < h->used[1] ? h->used[0] : h->used[1]; }
static const LzBlk *lz_blk(LzShare *h, int me, uint64_t b) {          /* block b for encoder me, which is done with those before. NULL: no memory */
    pthread_mutex_lock(&h->mu);
    h->used[me] = b;
    if (h->waits) pthread_cond_broadcast(&h->cv);
    while (h->made <= b && !h->bad) {
        if (h->making) { lz_wait(h); continue; }
        const uint64_t low = lz_slowest(h);
        if (h->made - low < LZ_RING) lz_blk_make(h);
        else if (!h->begun[!me]) h->used[!me] = LZ_OUT;               /* the other has no thread yet: it will find its matches itself */
        else lz_wait(h);
    }
    const int bad = h->bad;
    pthread_mutex_unlock(&h->mu);
    return bad ? NULL : &h->ring[b % LZ_RING];
}
static void lz_ahead(LzShare *h) {
    pthread_mutex_lock(&h->mu);
    while (!h->bad && h->made < h->total) {
        const uint64_t low = lz_slowest(h);
        if (low == LZ_OUT) break;
        if (!h->making && h->made - low < LZ_RING) lz_blk_make(h); else lz_wait(h);
    }
    pthread_mutex_unlock(&h->mu);
}
typedef struct { LzMf *mf; LzShare *h; int me; const LzBlk *k; uint64_t b, at; uint32_t *lens, *dists; } LzNext;      /* the matches in the order of the places, found here or shared */
static inline int lz_next(LzNext *x, uint64_t p) {                    /* how many at p, in lens and dists; -1: no memory */
    if (!x->h) return (int)lz_find(x->mf, p, x->lens, x->dists);
    if (!x->k || p / LZ_BLOCK != x->b) { x->b = p / LZ_BLOCK; x->at = 0; if (!(x->k = lz_blk(x->h, x->me, x->b))) return -1; }
    const unsigned c = x->k->cnt[p % LZ_BLOCK];
    x->lens = x->k->m + x->at; x->dists = x->lens + c; x->at += 2 * c;
    return (int)c;
}

typedef struct { uint32_t price, prev, dist; uint32_t rep[4]; uint8_t state, kind; } LzNode;     /* kind 0 literal, 1 short rep, 2 rep (dist: which), 3 match */
typedef struct {
    LzPrice t; uint16_t *pr; unsigned lc, lp, pb;
    uint32_t len[2][16][LZ_MAX - LZ_MIN + 1];             /* match, rep */
    uint32_t slot[4][64], full[4][128], align[16];
    unsigned nslots;
} LzCost;
static void lz_refresh(LzCost *c) {
    const LzPrice *t = &c->t;
    for (int w = 0; w < 2; w++) {
        const uint16_t *pr = c->pr + (w ? LZ_REPLEN : LZ_LEN);
        uint32_t a0 = LZP(t, pr[LZ_CHOICE], 0), a1 = LZP(t, pr[LZ_CHOICE], 1), b0 = a1 + LZP(t, pr[LZ_CHOICE2], 0), b1 = a1 + LZP(t, pr[LZ_CHOICE2], 1);
        for (unsigned ps = 0; ps < 1u << c->pb; ps++)
            for (unsigned l = 0; l <= LZ_MAX - LZ_MIN; l++)
                c->len[w][ps][l] = l < 8 ? a0 + lzp_tree(t, pr + LZ_LOW + ps * 8, 3, l) : l < 16 ? b0 + lzp_tree(t, pr + LZ_MID + ps * 8, 3, l - 8) : b1 + lzp_tree(t, pr + LZ_HIGH, 8, l - 16);
    }
    for (unsigned ls = 0; ls < 4; ls++) {
        for (unsigned s = 0; s < c->nslots; s++) c->slot[ls][s] = lzp_tree(t, c->pr + LZ_SLOT + ls * 64, 6, s) + (s >= 14 ? (((s >> 1) - 1 - 4) << 4) : 0);
        for (uint32_t d = 0; d < 128; d++) {
            unsigned s = lz_slot(d);
            uint32_t x = c->slot[ls][s];
            if (s >= 4) { unsigned fb = (s >> 1) - 1; uint32_t base = (2 | (s & 1)) << fb; x += lzp_rtree(t, c->pr + LZ_SPEC + base - s - 1, fb, d - base); }
            c->full[ls][d] = x;
        }
    }
    for (unsigned a = 0; a < 16; a++) c->align[a] = lzp_rtree(t, c->pr + LZ_ALIGN, 4, a);
}
static inline uint32_t lz_dprice(const LzCost *c, uint32_t d, unsigned l) {
    unsigned ls = l - LZ_MIN < 3 ? l - LZ_MIN : 3;
    return d < 128 ? c->full[ls][d] : c->slot[ls][lz_slot(d)] + c->align[d & 15];
}
static inline uint32_t lz_rep_price(const LzCost *c, unsigned r, unsigned state, unsigned ps) {
    const LzPrice *t = &c->t; const uint16_t *pr = c->pr;
    uint32_t x = LZP(t, pr[LZ_ISMATCH + state * 16 + ps], 1) + LZP(t, pr[LZ_ISREP + state], 1);
    if (!r) return x + LZP(t, pr[LZ_G0 + state], 0) + LZP(t, pr[LZ_REP0LONG + state * 16 + ps], 1);
    x += LZP(t, pr[LZ_G0 + state], 1);
    if (r == 1) return x + LZP(t, pr[LZ_G1 + state], 0);
    return x + LZP(t, pr[LZ_G1 + state], 1) + LZP(t, pr[LZ_G2 + state], r - 2);
}

/* n bytes -> the stream (no size in front). nice: a match this long is taken at once; depth: steps in the tree. h: shared matches for encoder `me`, or NULL. -1: no room or no memory */
static int64_t lz_encode_with(LzShare *h, int me, uint8_t *dst, uint64_t cap, const uint8_t *src, uint64_t n, uint32_t arg, unsigned nice, unsigned depth) {
    unsigned lc = arg >> 8 & 15, lp = arg >> 12 & 15, pb = arg >> 16, pbm = (1u << pb) - 1, lpm = (1u << lp) - 1;
    if (n > 0xFFFFFFF0u) return -1;
    if (nice < 8) nice = 8;
    if (nice > LZ_MAX) nice = LZ_MAX;
    LzMf mf = {0};
    uint32_t np = lz_nprobs(lc, lp);
    LzCost *c = (LzCost *)calloc(1, sizeof *c);
    LzNode *nd = (LzNode *)malloc((LZ_OPTS + LZ_MAX + 2) * sizeof *nd);
    uint32_t *found = h ? NULL : (uint32_t *)malloc(2 * (LZ_MAX + 8) * sizeof *found);
    uint16_t *pr = (uint16_t *)malloc(np * sizeof *pr);
    int64_t res = -1;
    if (!c || !nd || !pr || (!h && (!found || lz_mf_open(&mf, src, n, depth)))) goto out;
    LzNext nx = {.mf = &mf, .h = h, .me = me, .lens = found, .dists = found ? found + LZ_MAX + 8 : NULL};
    for (uint32_t k = 0; k < np; k++) pr[k] = 1024;
    lz_prices(&c->t); c->pr = pr; c->lc = lc; c->lp = lp; c->pb = pb;
    c->nslots = 2 * (arg & 255); if (c->nslots > 64) c->nslots = 64;
    LzRc rc = {dst, cap, 0, 0, 0xFFFFFFFFu, 0, 1, 0};
    unsigned state = 0;
    uint32_t rep[4] = {0, 0, 0, 0};
    uint64_t pos = 0;
    uint32_t *path = (uint32_t *)malloc((LZ_OPTS + LZ_MAX + 2) * sizeof *path);
    if (!path) goto out;
    uint64_t priced = 0;
    V9Share *const tell = v9_inner; uint64_t told = 0;
    while (pos < n) {
        if (tell && pos - told >= 65536) { v9_share_some(tell, pos - told); told = pos; }
        if (!pos || pos - priced >= 512) { lz_refresh(c); priced = pos; }      /* the prices follow the chances now and then */
        nd[0].price = 0; nd[0].state = (uint8_t)state; memcpy(nd[0].rep, rep, sizeof rep);
        uint32_t reach = 0, end = 0, i = 0;
        for (;; i++) {
            uint64_t p = pos + i;
            if (i && i > reach) { end = reach; break; }           /* cannot happen: reach is always reached */
            if (i && i == reach) { end = i; break; }
            if (p >= n) { end = i; break; }
            int live = i == 0 || nd[i].price != UINT32_MAX;
            if (i >= LZ_OPTS && live) { end = i; break; }
            const int got = lz_next(&nx, p);
            if (got < 0) goto out2;
            if (!live) continue;
            const unsigned nm = (unsigned)got;
            const uint32_t *const lens = nx.lens, *const dists = nx.dists;
            const LzNode *o = &nd[i];
            unsigned st = o->state, ps = (unsigned)p & pbm;
            uint64_t avail = n - p;
            unsigned lim = avail < LZ_MAX ? (unsigned)avail : LZ_MAX;
            /* literal */
            unsigned prev = p ? src[p - 1] : 0;
            const uint16_t *lit = pr + LZ_LIT + 0x300 * (((unsigned)p & lpm) << lc | prev >> (8 - lc));
            uint32_t m1 = o->price + LZP(&c->t, pr[LZ_ISMATCH + st * 16 + ps], 1);
            uint32_t x = o->price + LZP(&c->t, pr[LZ_ISMATCH + st * 16 + ps], 0) + lzp_lit(&c->t, lit, src[p], st >= 7, st >= 7 ? src[p - o->rep[0] - 1] : 0);
            #define RELAX(j, pz, k, dd, s2, r0, r1, r2, r3) do { while (reach < (j)) nd[++reach].price = UINT32_MAX; if ((pz) < nd[j].price) { LzNode *q_ = &nd[j]; q_->price = (pz); q_->prev = i; q_->kind = (k); q_->dist = (dd); q_->state = (uint8_t)(s2); \
                q_->rep[0] = (r0); q_->rep[1] = (r1); q_->rep[2] = (r2); q_->rep[3] = (r3); } } while (0)
            RELAX(i + 1, x, 0, 0, lz_after_lit(st), o->rep[0], o->rep[1], o->rep[2], o->rep[3]);
            /* short rep */
            if (p > o->rep[0] && src[p] == src[p - o->rep[0] - 1]) {
                uint32_t y = m1 + LZP(&c->t, pr[LZ_ISREP + st], 1) + LZP(&c->t, pr[LZ_G0 + st], 0) + LZP(&c->t, pr[LZ_REP0LONG + st * 16 + ps], 0);
                RELAX(i + 1, y, 1, 0, lz_after_short(st), o->rep[0], o->rep[1], o->rep[2], o->rep[3]);
            }
            /* repeated distances */
            unsigned longest = 0, lr = 0; int which = -1;
            for (unsigned r = 0; r < 4 && lim >= LZ_MIN; r++) {
                uint32_t d = o->rep[r];
                if (p <= d) continue;
                unsigned l = lz_same(src + p - d - 1, src + p, 0, lim);
                if (l < LZ_MIN) continue;
                if (l > lr) { lr = l; which = (int)r; }
                uint32_t base = o->price + lz_rep_price(c, r, st, ps);
                uint32_t a = o->rep[0], b = o->rep[1], e2 = o->rep[2], f = o->rep[3];
                uint32_t n0 = d, n1, n2, n3;
                if (r == 1) { n1 = a; n2 = e2; n3 = f; } else if (r == 2) { n1 = a; n2 = b; n3 = f; } else if (r == 3) { n1 = a; n2 = b; n3 = e2; }
                else { n1 = b; n2 = e2; n3 = f; }
                for (unsigned L = LZ_MIN; L <= l; L++) RELAX(i + L, base + c->len[1][ps][L - LZ_MIN], 2, r, lz_after_rep(st), n0, n1, n2, n3);
            }
            /* matches */
            if (nm) {
                uint32_t base = m1 + LZP(&c->t, pr[LZ_ISREP + st], 0);
                unsigned L = LZ_MIN;
                for (unsigned k = 0; k < nm; k++)
                    for (; L <= lens[k]; L++) RELAX(i + L, base + c->len[0][ps][L - LZ_MIN] + lz_dprice(c, dists[k], L), 3, dists[k], lz_after_match(st), dists[k], o->rep[0], o->rep[1], o->rep[2]);
                longest = lens[nm - 1];
            }
            /* a long match is taken now */
            unsigned big = longest > lr ? longest : lr;
            if (big >= nice) {
                uint32_t j = i + big;
                LzNode *q = &nd[j];
                q->prev = i; q->price = 0;
                if (lr >= longest) {
                    uint32_t d = o->rep[which], a = o->rep[0], b = o->rep[1], e2 = o->rep[2], f = o->rep[3];
                    q->kind = 2; q->dist = (uint32_t)which; q->state = (uint8_t)lz_after_rep(st); q->rep[0] = d;
                    if (which == 0) { q->rep[1] = b; q->rep[2] = e2; q->rep[3] = f; } else if (which == 1) { q->rep[1] = a; q->rep[2] = e2; q->rep[3] = f; }
                    else if (which == 2) { q->rep[1] = a; q->rep[2] = b; q->rep[3] = f; } else { q->rep[1] = a; q->rep[2] = b; q->rep[3] = e2; }
                } else {
                    uint32_t d = dists[nm - 1];
                    q->kind = 3; q->dist = d; q->state = (uint8_t)lz_after_match(st); q->rep[0] = d; q->rep[1] = o->rep[0]; q->rep[2] = o->rep[1]; q->rep[3] = o->rep[2];
                }
                for (uint32_t t = 1; t < big; t++) if (lz_next(&nx, p + t) < 0) goto out2;       /* the tree needs every position */
                end = j;
                break;
            }
            #undef RELAX
        }
        /* the path, from the end back */
        uint32_t np2 = 0;
        for (uint32_t j = end; j; j = nd[j].prev) path[np2++] = j;
        uint64_t at = pos;
        for (uint32_t k = np2; k--;) {
            const LzNode *q = &nd[path[k]];
            uint32_t l = path[k] - q->prev;
            unsigned ps = (unsigned)at & pbm;
            if (q->kind == 0) {
                unsigned prev = at ? src[at - 1] : 0;
                lzr_bit(&rc, pr + LZ_ISMATCH + state * 16 + ps, 0);
                lzr_lit(&rc, pr + LZ_LIT + 0x300 * (((unsigned)at & lpm) << lc | prev >> (8 - lc)), src[at], state >= 7, state >= 7 ? src[at - rep[0] - 1] : 0);
                state = lz_after_lit(state);
            } else if (q->kind == 1) {
                lzr_bit(&rc, pr + LZ_ISMATCH + state * 16 + ps, 1); lzr_bit(&rc, pr + LZ_ISREP + state, 1);
                lzr_bit(&rc, pr + LZ_G0 + state, 0); lzr_bit(&rc, pr + LZ_REP0LONG + state * 16 + ps, 0);
                state = lz_after_short(state);
            } else if (q->kind == 2) {
                unsigned r = q->dist;
                lzr_bit(&rc, pr + LZ_ISMATCH + state * 16 + ps, 1); lzr_bit(&rc, pr + LZ_ISREP + state, 1);
                if (!r) { lzr_bit(&rc, pr + LZ_G0 + state, 0); lzr_bit(&rc, pr + LZ_REP0LONG + state * 16 + ps, 1); }
                else {
                    lzr_bit(&rc, pr + LZ_G0 + state, 1);
                    if (r == 1) lzr_bit(&rc, pr + LZ_G1 + state, 0);
                    else { lzr_bit(&rc, pr + LZ_G1 + state, 1); lzr_bit(&rc, pr + LZ_G2 + state, r - 2); }
                    uint32_t d = rep[r];
                    for (unsigned z = r; z; z--) rep[z] = rep[z - 1];
                    rep[0] = d;
                }
                lzr_len(&rc, pr + LZ_REPLEN, l - LZ_MIN, ps);
                state = lz_after_rep(state);
            } else {
                uint32_t d = q->dist;
                lzr_bit(&rc, pr + LZ_ISMATCH + state * 16 + ps, 1); lzr_bit(&rc, pr + LZ_ISREP + state, 0);
                lzr_len(&rc, pr + LZ_LEN, l - LZ_MIN, ps);
                unsigned ls = l - LZ_MIN < 3 ? l - LZ_MIN : 3, s = lz_slot(d);
                lzr_tree(&rc, pr + LZ_SLOT + ls * 64, 6, s);
                if (s >= 4) {
                    unsigned fb = (s >> 1) - 1;
                    uint32_t base = (2 | (s & 1)) << fb, red = d - base;
                    if (s < 14) lzr_rtree(&rc, pr + LZ_SPEC + base - s - 1, fb, red);
                    else {
                        for (unsigned z = fb - 4; z--;) { rc.range >>= 1; if (red >> (4 + z) & 1) rc.low += rc.range; while (rc.range < 1u << 24) { rc.range <<= 8; lzr_shift(&rc); } }
                        lzr_rtree(&rc, pr + LZ_ALIGN, 4, red & 15);
                    }
                }
                rep[3] = rep[2]; rep[2] = rep[1]; rep[1] = rep[0]; rep[0] = d;
                state = lz_after_match(state);
            }
            at += l;
        }
        pos += end;
        if (rc.full) goto out2;
    }
    for (int k = 0; k < 5; k++) lzr_shift(&rc);
    if (!rc.full) res = (int64_t)rc.n;
out2:
    free(path);
out:
    free(c); free(nd); free(found); lz_mf_free(&mf); free(pr);
    return res;
}
typedef struct { LzShare h; int ne, first; uint8_t *const *dst; uint64_t cap; const uint32_t *arg; unsigned nice, depth; int64_t *res; V9Share *tell; } LzTwo;
static void lz_two_job(uint64_t k, void *arg) {                       /* the encoders come first: when there is no thread to help, the first one does everything, then the second */
    LzTwo *t = (LzTwo *)arg;
    if (k == (uint64_t)t->ne) { lz_ahead(&t->h); return; }
    const int me = (int)k;
    pthread_mutex_lock(&t->h.mu);
    const int with = t->h.used[me] != LZ_OUT;
    t->h.begun[me] = 1;
    pthread_mutex_unlock(&t->h.mu);
    V9Share *const own = v9_inner; v9_inner = t->tell;
    t->res[k] = lz_encode_with(with ? &t->h : NULL, me, t->dst[k], t->cap, t->h.mf.s, t->h.mf.n, t->arg[k], t->nice, t->depth);
    v9_inner = own;
    pthread_mutex_lock(&t->h.mu);
    t->h.used[me] = LZ_OUT;
    if (!me && t->first && t->res[0] < 0) t->h.bad = 1;               /* nobody asks for the second one then */
    pthread_cond_broadcast(&t->h.cv);
    pthread_mutex_unlock(&t->h.mu);
}
/* the same bytes with ne (1 or 2) settings, side by side where there are threads. res[k] as lz_encode_with gives it. first 1: when the first one gives -1, the second is not needed */
static void lz_encode_all(int ne, int first, uint8_t *const *dst, uint64_t cap, const uint8_t *src, uint64_t n, const uint32_t *arg, unsigned nice, unsigned depth, int64_t *res) {
    const int hands = n < 1u << 17 || n > 0xFFFFFFF0u ? 1 : threads_for(0);
    LzTwo t = {.ne = ne, .first = first, .dst = dst, .cap = cap, .arg = arg, .nice = nice, .depth = depth, .res = res, .tell = v9_inner};
    LzShare *h = &t.h;
    if (hands > 1 && !lz_mf_open(&h->mf, src, n, depth) && (h->ring = (LzBlk *)calloc(LZ_RING, sizeof *h->ring))) {
        h->total = (n - 1) / LZ_BLOCK + 1;
        if (ne < 2) h->used[1] = LZ_OUT;
        pthread_mutex_init(&h->mu, NULL); pthread_cond_init(&h->cv, NULL);
        w5_map(hands < ne + 1 ? hands : ne + 1, (uint64_t)ne + 1, lz_two_job, &t);
        pthread_mutex_destroy(&h->mu); pthread_cond_destroy(&h->cv);
        for (int k = 0; k < LZ_RING; k++) free(h->ring[k].m);
    } else for (int k = 0; k < ne && !(k && first && res[0] < 0); k++) res[k] = lz_encode_with(NULL, 0, dst[k], cap, src, n, arg[k], nice, depth);
    free(h->ring); lz_mf_free(&h->mf);
}
static int64_t lz_encode(uint8_t *dst, uint64_t cap, const uint8_t *src, uint64_t n, uint32_t arg, unsigned nice, unsigned depth) {
    int64_t r = -1;
    lz_encode_all(1, 0, &dst, cap, src, n, &arg, nice, depth, &r);
    return r;
}

int v5o_lzma(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n) { return v5_lzma_arg_ok(arg) ? lz_decode(p, len, arg, out, n) : -1; }
int64_t v5_lzma(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, uint32_t *arg) {
    if (cap < 9 || n > 0xFFFFFFF0u) return -1;
    *arg = v5_lzma_arg(n);
    int64_t k = lz_encode(dst + 4, cap - 4, src, n, *arg, 128, 48);
    if (k < 0) return -1;
    dst[0] = (uint8_t)n; dst[1] = (uint8_t)(n >> 8); dst[2] = (uint8_t)(n >> 16); dst[3] = (uint8_t)(n >> 24);
    return k + 4;
}
/* TEXT: every bit is guessed from what followed the last 0, 1, 2, 3, 4 and 6 bytes and the word so far, and from the longest earlier match; two small networks weigh the
 * guesses, a last table corrects the result, and a range coder stores what is left (SPEC.md 19.5, TEXT). Whole numbers only, so all machines agree. About a sixth
 * smaller than LZMA on text, and slow both ways: about 2 microseconds for a byte. Argument: log2 of the slots of a table, 12 to 21. */
#define TX_CTX 7
#define TX_IN (2 * TX_CTX + 3)
#define TX_LIMIT 60
#define TX_RATE 12
typedef struct {
    const uint8_t *b; uint32_t at, mask; unsigned c0;                /* the bytes so far; the bits of this one after a 1 */
    uint32_t *slot[TX_CTX], idx[TX_CTX], h[TX_CTX], word;
    int32_t in[TX_IN], w1[768][TX_IN], w2[256][TX_IN], *a, *c; int p1, p2;
    uint32_t *last, from, len, seen[128]; int mi;                   /* the match: where, how long, and how often such a match was right */
    uint16_t fix[65536][33], *f;
    int16_t stretch[4096]; uint16_t squash[4096]; int32_t rate[256];
} TxModel;
static inline int tx_squash(const TxModel *m, int x) { return x > 2047 ? 4095 : x < -2047 ? 0 : m->squash[x + 2048]; }
static void tx_contexts(TxModel *m) {
    uint32_t a = 0, b = 0;
    for (uint32_t i = 1; i <= 4; i++) if (m->at >= i) a |= (uint32_t)m->b[m->at - i] << (8 * (i - 1));
    for (uint32_t i = 5; i <= 6; i++) if (m->at >= i) b |= (uint32_t)m->b[m->at - i] << (8 * (i - 5));
    m->h[0] = 0;
    m->h[1] = (a & 0xFF) * 0x9E3779B1u + 1; m->h[2] = (a & 0xFFFF) * 0x9E3779B1u + 2; m->h[3] = (a & 0xFFFFFF) * 0x9E3779B1u + 3; m->h[4] = a * 0x9E3779B1u + 4;
    m->h[5] = (a * 0x9E3779B1u ^ b * 0x85EBCA77u) * 0xC2B2AE3Du + 5;
    m->h[6] = (m->word + (a & 0xFF)) * 0x9E3779B1u + 6;
}
static void tx_free(TxModel *m) { if (!m) return; free(m->slot[0]); free(m->last); free(m); }
/* squash: from -2047 .. 2047 (+ 2048) to a chance in 1/4096; stretch: back; rate: how far the n-th use of a counter moves it, in 1/65536 */
static void tx_curves(uint16_t *squash, int16_t *stretch, int32_t *rate) {
    static const uint16_t knots[34] = {1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047, 2549, 2994, 3348, 3607, 3785, 3901, 3975, 4022, 4050, 4068, 4079, 4085, 4089, 4092, 4093, 4094, 4094};
    for (int i = 0; i < 4096; i++) { int w = i & 127, d = i >> 7; squash[i] = (uint16_t)((knots[d] * (128 - w) + knots[d + 1] * w + 64) >> 7); }
    int next = 0;
    for (int x = -2047; x <= 2047; x++) { int v = squash[x + 2048]; for (; next <= v; next++) stretch[next] = (int16_t)x; }
    for (; next < 4096; next++) stretch[next] = 2047;
    for (int i = 0; i < 256; i++) rate[i] = 655360 / (10 * i + 16);
}
static TxModel *tx_new(const uint8_t *b, unsigned bits) {
    TxModel *m = (TxModel *)calloc(1, sizeof *m);
    if (!m) return NULL;
    size_t n = (size_t)1 << bits;
    m->slot[0] = (uint32_t *)malloc(TX_CTX * n * 4); m->last = (uint32_t *)calloc(1u << 18, 4);
    if (!m->slot[0] || !m->last) { tx_free(m); return NULL; }
    for (size_t k = 0; k < TX_CTX * n; k++) m->slot[0][k] = 1u << 31;
    for (int k = 1; k < TX_CTX; k++) m->slot[k] = m->slot[0] + (size_t)k * n;
    m->b = b; m->mask = (uint32_t)n - 1; m->c0 = 1;
    tx_curves(m->squash, m->stretch, m->rate);
    for (int k = 0; k < TX_IN; k++) { int v = k < 2 * TX_CTX && !(k & 1) ? 14000 : 4000; for (int i = 0; i < 768; i++) m->w1[i][k] = v; for (int i = 0; i < 256; i++) m->w2[i][k] = v; }
    for (uint32_t i = 0; i < 64; i++) { uint32_t p = 4096 / (i / 2 + 3); m->seen[2 * i] = p << 20; m->seen[2 * i + 1] = (4095 - p) << 20; }
    for (int i = 0; i < 65536; i++) for (int k = 0; k < 33; k++) m->fix[i][k] = (uint16_t)(tx_squash(m, (k - 16) * 128) * 16);
    tx_contexts(m);
    return m;
}
/* the chance of a 1, in 1/4096 */
static inline int tx_guess(TxModel *m) {
    int n = 0;
    for (int i = 0; i < TX_CTX; i++) {
        uint32_t x = m->h[i] + m->c0 * 0x2C1B3C6Du;
        x ^= x >> 15; x *= 0x297A2D39u; x ^= x >> 15;
        m->idx[i] = x & m->mask;
        uint32_t v = m->slot[i][m->idx[i]];
        int p = (int)(v >> 20), c = (int)(v & 1023);
        m->in[n++] = c ? m->stretch[p] : 0;
        m->in[n++] = c ? (p - 2048) * (c > 30 ? 30 : c) / 32 : 0;
    }
    m->mi = -1; m->in[n] = m->in[n + 1] = 0;
    if (m->len) {
        unsigned want = m->b[m->from] | 256u, bits = 0;
        while (m->c0 >> (bits + 1)) bits++;
        if (want >> (8 - bits) == m->c0) {
            m->mi = (int)((m->len > 63 ? 63 : m->len) * 2 + (want >> (7 - bits) & 1));
            int p = (int)(m->seen[m->mi] >> 20);
            m->in[n] = m->stretch[p]; m->in[n + 1] = (p - 2048) / 2;
        } else m->len = 0;
    }
    n += 2;
    m->in[n++] = 256;
    unsigned before = m->at ? m->b[m->at - 1] : 0;
    m->a = m->w1[m->c0 + (!m->len ? 0 : m->len < 16 ? 256 : 512)]; m->c = m->w2[before];
    int64_t s = 0, t = 0;
    for (int i = 0; i < n; i++) { s += (int64_t)m->in[i] * m->a[i]; t += (int64_t)m->in[i] * m->c[i]; }
    s = s >= 0 ? s >> 16 : -(-s >> 16); t = t >= 0 ? t >> 16 : -(-t >> 16);
    int x = s > 2047 ? 2047 : s < -2047 ? -2047 : (int)s, y = t > 2047 ? 2047 : t < -2047 ? -2047 : (int)t;
    m->p1 = tx_squash(m, x); m->p2 = tx_squash(m, y);
    int z = (x + y + 4096) >> 1;                                     /* 1 .. 4095: the mean, moved up by 2048 */
    int lo = z >> 7, w = z & 127;
    uint16_t *f = m->fix[before << 8 | m->c0];
    m->f = f + lo + (w >> 6);
    int p = (m->squash[z] + 3 * ((f[lo] * (128 - w) + f[lo + 1] * w) >> 11) + 2) >> 2;
    return p < 1 ? 1 : p > 4094 ? 4094 : p;
}
static inline void tx_learn(uint32_t *v, int bit, const int32_t *rate, uint32_t limit) {
    uint32_t c = *v & 1023; int64_t p = *v >> 10;
    int64_t d = (((int64_t)bit << 22) - p) * rate[c > 255 ? 255 : c];
    p += d >= 0 ? d >> 16 : -(-d >> 16);
    if (p > (1 << 22) - 1) p = (1 << 22) - 1;
    *v = (uint32_t)p << 10 | (c < limit ? c + 1 : c);
}
static inline int32_t tx_step(int32_t v) { return v >= 0 ? (v + 0x2000) >> 14 : -((0x2000 - v) >> 14); }
static inline void tx_bit(TxModel *m, int bit) {
    int e = ((bit << 12) - m->p1) * TX_RATE, g = ((bit << 12) - m->p2) * TX_RATE;
    for (int i = 0; i < TX_IN; i++) { m->a[i] += tx_step(m->in[i] * e); m->c[i] += tx_step(m->in[i] * g); }
    for (int i = 0; i < TX_CTX; i++) tx_learn(&m->slot[i][m->idx[i]], bit, m->rate, TX_LIMIT);
    if (m->mi >= 0) tx_learn(&m->seen[m->mi], bit, m->rate, 1023);
    *m->f = (uint16_t)(bit ? *m->f + ((65535 - *m->f) >> 6) : *m->f - (*m->f >> 6));
    m->c0 = m->c0 << 1 | (unsigned)bit;
}
/* b[at] is known now */
static void tx_byte(TxModel *m) {
    uint8_t c = m->b[m->at++], l = c | 32;
    m->c0 = 1;
    m->word = (l >= 'a' && l <= 'z') || c >= 128 || (c >= '0' && c <= '9') ? (m->word + l + 1) * 0x2F0B4C47u : 0;
    if (m->len) { m->from++; m->len++; }
    if (m->at >= 6) {
        uint32_t h = 0;
        for (uint32_t i = 1; i <= 6; i++) h = h * 0x2F0B4C47u + m->b[m->at - i] + 1;
        h = (h ^ h >> 15) & 0x3FFFF;
        if (!m->len && (m->from = m->last[h])) {
            uint32_t k = 0;
            while (k < 400 && k < m->from && m->b[m->from - 1 - k] == m->b[m->at - 1 - k]) k++;
            m->len = k >= 6 ? k : 0;
        }
        m->last[h] = m->at;
    }
    tx_contexts(m);
}
uint32_t v5_text_arg(size_t n) { uint32_t b = 12; while (b < 20 && (1ull << b) < n) b++; return b; }
int v5o_text(const uint8_t *p, uint64_t len, uint32_t arg, uint8_t *out, uint64_t n) {
    if (arg < 12 || arg > 21 || len < 4 || n > 1u << 30) return -1;
    TxModel *m = tx_new(out, arg);
    if (!m) return -1;
    uint32_t lo = 0, hi = 0xFFFFFFFFu, x = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    uint64_t at = 4;
    for (uint64_t i = 0; i < n && at <= len + 4; i++) {
        for (int k = 0; k < 8; k++) {
            uint32_t mid = lo + ((hi - lo) >> 12) * (uint32_t)tx_guess(m); int bit = x <= mid;
            if (bit) hi = mid; else lo = mid + 1;
            for (; !((lo ^ hi) >> 24); at++) { lo <<= 8; hi = hi << 8 | 255; x = x << 8 | (at < len ? p[at] : 0); }
            tx_bit(m, bit);
        }
        out[i] = (uint8_t)m->c0;
        tx_byte(m);
    }
    tx_free(m);
    return at == len ? 0 : -1;                                       /* every byte is used, none is missing */
}
/* n bytes -> 4 byte size + the coded bits; -1: no room */
int64_t v5_text_pack(uint8_t *dst, size_t cap, const uint8_t *src, size_t n, uint32_t *arg) {
    if (cap < 16 || !n || n > 1u << 30) return -1;
    *arg = v5_text_arg(n);
    TxModel *m = tx_new(src, *arg);
    if (!m) return -1;
    uint32_t lo = 0, hi = 0xFFFFFFFFu;
    size_t o = 4;
    for (size_t i = 0; i < n; i++) {
        for (int k = 7; k >= 0; k--) {
            int bit = src[i] >> k & 1;
            uint32_t mid = lo + ((hi - lo) >> 12) * (uint32_t)tx_guess(m);
            if (bit) hi = mid; else lo = mid + 1;
            for (; !((lo ^ hi) >> 24); lo <<= 8, hi = hi << 8 | 255) { if (o + 8 > cap) { tx_free(m); return -1; } dst[o++] = (uint8_t)(hi >> 24); }
            tx_bit(m, bit);
        }
        tx_byte(m);
    }
    tx_free(m);
    for (int k = 0; k < 4; k++) { dst[o++] = (uint8_t)(hi >> 24); hi <<= 8; }
    for (int k = 0; k < 4; k++) dst[k] = (uint8_t)(n >> (8 * k));
    return (int64_t)o;
}
