/* kernels.c: the loops over bytes that only the file system needs. Part of vcol.c. The rules are those of kernels/kernel.h: every version gives the same answer, plain C is the judge, nothing is read
 * behind the lengths given, no memory is taken. They stand here until they were measured; then they belong into the table of kernels/.
 * The wide versions (AVX2) are off: only VCOL_FS_KERNELS=wide takes them, until tests/fs.c has compared them with plain C on this kind of processor.
 * `allow` never gives a right: a 0 saves asking the readable function of people.c and the one in Rust, a 1 means that both are asked. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_kernels_part_of_vcol_c;
#else

typedef struct {
    const char *name;
    uint64_t (*zeros)(const uint8_t *p, uint64_t n);                  /* how many bytes from the first one on are 0 */
    uint64_t (*same)(const uint8_t *a, const uint8_t *b, uint64_t n);      /* how many bytes from the first one on are the same in both */
    uint64_t (*same_end)(const uint8_t *a, const uint8_t *b, uint64_t n);      /* the same from the last one backwards. a, b: where the n bytes begin */
    /* out[k]: 1 when (cls[k] | grant) & limit & ~deny has all of need */
    void (*allow)(const uint16_t *cls, uint64_t n, uint16_t grant, uint16_t limit, uint16_t deny, uint16_t need, uint8_t *out);
    /* the first place q behind `from`, up to n, where the last 64 bytes before it (all, when there are fewer) say "cut": the rolling number of utils/archive/algo/dedup.c, h = 2 h + gear[byte], has none
     * of the bits of mask. 0: there is none */
    uint64_t (*cut)(const uint64_t gear[256], uint64_t mask, const uint8_t *p, uint64_t from, uint64_t n);
    /* a number for each of n stretches; stretch k is p[end[k - 1]] .. p[end[k] - 1]. Only for looking things up in memory: it is no proof and stands in no file */
    void (*hash)(const uint8_t *p, const uint64_t *end, uint64_t n, uint64_t *out);
} FsKernels;

static uint64_t fk_zeros_c(const uint8_t *p, uint64_t n) {
    uint64_t k = 0, w;
    for (; k + 8 <= n; k += 8) { memcpy(&w, p + k, 8); if (w) break; }
    while (k < n && !p[k]) k++;
    return k;
}
static uint64_t fk_same_c(const uint8_t *a, const uint8_t *b, uint64_t n) {
    uint64_t k = 0, x, y;
    for (; k + 8 <= n; k += 8) { memcpy(&x, a + k, 8); memcpy(&y, b + k, 8); if (x != y) break; }
    while (k < n && a[k] == b[k]) k++;
    return k;
}
static uint64_t fk_same_end_c(const uint8_t *a, const uint8_t *b, uint64_t n) {
    uint64_t k = 0, x, y;
    for (; k + 8 <= n; k += 8) { memcpy(&x, a + n - k - 8, 8); memcpy(&y, b + n - k - 8, 8); if (x != y) break; }
    while (k < n && a[n - k - 1] == b[n - k - 1]) k++;
    return k;
}
static void fk_allow_c(const uint16_t *cls, uint64_t n, uint16_t grant, uint16_t limit, uint16_t deny, uint16_t need, uint8_t *out) {
    for (uint64_t k = 0; k < n; k++) out[k] = ((cls[k] | grant) & limit & ~deny & need) == need;
}
static uint64_t fk_cut_c(const uint64_t gear[256], uint64_t mask, const uint8_t *p, uint64_t from, uint64_t n) {
    uint64_t h = 0;
    for (uint64_t k = from > 63 ? from - 63 : 0; k < from; k++) h = (h << 1) + gear[p[k]];      /* 64 steps push the first of them out */
    for (uint64_t q = from; q < n; q++) { h = (h << 1) + gear[p[q]]; if (!(h & mask)) return q + 1; }
    return 0;
}
#define FK_PRIME 0x9E3779B1u
static uint64_t fk_mixed(const uint32_t a[8], uint64_t n) {
    uint64_t h = n;
    for (int k = 0; k < 8; k += 2) h = mix64(h ^ ((uint64_t)a[k] | (uint64_t)a[k + 1] << 32));
    return h;
}
static void fk_hash_c(const uint8_t *p, const uint64_t *end, uint64_t n, uint64_t *out) {
    for (uint64_t k = 0, at = 0; k < n; at = end[k++]) {
        uint32_t a[8], w[8];
        const uint64_t len = end[k] - at;
        for (uint32_t i = 0; i < 8; i++) a[i] = (i + 1) * FK_PRIME;
        for (uint64_t q = 0; q < len; q += 32) {
            if (len - q < 32) memset(w, 0, sizeof w);
            memcpy(w, p + at + q, (size_t)(len - q < 32 ? len - q : 32));
            for (int i = 0; i < 8; i++) { a[i] = (a[i] ^ w[i]) * FK_PRIME; a[i] ^= a[i] >> 15; }
        }
        out[k] = fk_mixed(a, len);
    }
}
static const FsKernels fk_plain = {"plain", fk_zeros_c, fk_same_c, fk_same_end_c, fk_allow_c, fk_cut_c, fk_hash_c};

#ifdef VK_X86
#define FK_AVX2 __attribute__((target("avx2")))
FK_AVX2 static uint64_t fk_zeros_w(const uint8_t *p, uint64_t n) {
    const __m256i no = _mm256_setzero_si256();
    uint64_t k = 0;
    for (; k + 32 <= n; k += 32) {
        const uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(p + k)), no));
        if (m != UINT32_MAX) return k + (uint32_t)__builtin_ctz(~m);
    }
    return k + fk_zeros_c(p + k, n - k);
}
FK_AVX2 static uint64_t fk_same_w(const uint8_t *a, const uint8_t *b, uint64_t n) {
    uint64_t k = 0;
    for (; k + 32 <= n; k += 32) {
        const uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(a + k)), _mm256_loadu_si256((const __m256i *)(const void *)(b + k))));
        if (m != UINT32_MAX) return k + (uint32_t)__builtin_ctz(~m);
    }
    return k + fk_same_c(a + k, b + k, n - k);
}
FK_AVX2 static uint64_t fk_same_end_w(const uint8_t *a, const uint8_t *b, uint64_t n) {
    uint64_t k = 0;
    for (; k + 32 <= n; k += 32) {
        const uint64_t at = n - k - 32;
        const uint32_t m = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(a + at)), _mm256_loadu_si256((const __m256i *)(const void *)(b + at))));
        if (m != UINT32_MAX) return k + (uint32_t)__builtin_clz(~m);
    }
    return k + fk_same_end_c(a, b, n - k);
}
FK_AVX2 static void fk_allow_w(const uint16_t *cls, uint64_t n, uint16_t grant, uint16_t limit, uint16_t deny, uint16_t need, uint8_t *out) {
    const __m256i g = _mm256_set1_epi16((short)grant), m = _mm256_set1_epi16((short)(uint16_t)(limit & ~deny & need)), w = _mm256_set1_epi16((short)need), one = _mm256_set1_epi16(1);
    uint64_t k = 0;
    for (; k + 16 <= n; k += 16) {
        const __m256i x = _mm256_and_si256(_mm256_or_si256(_mm256_loadu_si256((const __m256i *)(const void *)(cls + k)), g), m), r = _mm256_and_si256(_mm256_cmpeq_epi16(x, w), one);
        _mm_storeu_si128((__m128i *)(void *)(out + k), _mm256_castsi256_si128(_mm256_permute4x64_epi64(_mm256_packs_epi16(r, r), 0xD8)));
    }
    fk_allow_c(cls + k, n - k, grant, limit, deny, need, out + k);
}
/* four stretches of FK_LANE bytes side by side. The number at a place depends on 64 bytes only, so each lane begins with the 63 before it and gets what one pass would have got */
#define FK_LANE 2048u
FK_AVX2 static uint64_t fk_cut_w(const uint64_t gear[256], uint64_t mask, const uint8_t *p, uint64_t from, uint64_t n) {
    if (from < 63) {
        const uint64_t end = n < 63 ? n : 63, q = from < end ? fk_cut_c(gear, mask, p, from, end) : 0;
        if (q || end == n) return q;
        from = end;
    }
    const __m256i m = _mm256_set1_epi64x((long long)mask), no = _mm256_setzero_si256();
    for (; n - from >= 4 * FK_LANE; from += 4 * FK_LANE) {
        uint64_t s[4] = {0};
        uint32_t hit[4] = {0};                                        /* the first place of each lane, 0: none */
        int seen = 0;
        for (uint32_t i = 0; i < 4; i++) for (uint64_t k = from + i * FK_LANE - 63; k < from + i * FK_LANE; k++) s[i] = (s[i] << 1) + gear[p[k]];
        __m256i h = _mm256_loadu_si256((const __m256i *)(const void *)s);
        const uint8_t *q = p + from;
        for (uint32_t t = 0; t < FK_LANE; t++) {
            const __m128i at = _mm_set_epi32(q[t + 3 * FK_LANE], q[t + 2 * FK_LANE], q[t + FK_LANE], q[t]);
            h = _mm256_add_epi64(_mm256_slli_epi64(h, 1), _mm256_i32gather_epi64((const long long *)(const void *)gear, at, 8));
            const int now = _mm256_movemask_pd(_mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_and_si256(h, m), no))) & ~seen;
            if (!now) continue;
            if (now & 1) return from + t + 1;
            for (int i = 1; i < 4; i++) if (now >> i & 1) hit[i] = t + 1;
            seen |= now;
        }
        for (uint32_t i = 1; i < 4; i++) if (hit[i]) return from + i * FK_LANE + hit[i];
    }
    return fk_cut_c(gear, mask, p, from, n);
}
FK_AVX2 static void fk_hash_w(const uint8_t *p, const uint64_t *end, uint64_t n, uint64_t *out) {
    const __m256i prime = _mm256_set1_epi32((int)FK_PRIME), first = _mm256_mullo_epi32(_mm256_setr_epi32(1, 2, 3, 4, 5, 6, 7, 8), prime);
    for (uint64_t k = 0, at = 0; k < n; at = end[k++]) {
        const uint64_t len = end[k] - at;
        __m256i a = first;
        uint32_t w[8] = {0};
        for (uint64_t q = 0; q < len; q += 32) {
            const uint8_t *z = p + at + q;
            if (len - q < 32) { memcpy(w, z, (size_t)(len - q)); z = (const uint8_t *)w; }
            a = _mm256_mullo_epi32(_mm256_xor_si256(a, _mm256_loadu_si256((const __m256i *)(const void *)z)), prime);
            a = _mm256_xor_si256(a, _mm256_srli_epi32(a, 15));
        }
        _mm256_storeu_si256((__m256i *)(void *)w, a);
        out[k] = fk_mixed(w, len);
    }
}
static const FsKernels fk_wide = {"wide", fk_zeros_w, fk_same_w, fk_same_end_w, fk_allow_w, fk_cut_w, fk_hash_w};
#endif

static const FsKernels *fk_best = &fk_plain;
static pthread_once_t fk_once = PTHREAD_ONCE_INIT;
static void fk_choose(void) {
#ifdef VK_X86
    const char *want = getenv("VCOL_FS_KERNELS");
    if (want && !strcmp(want, "wide") && cpu_can(CPU_AVX2)) fk_best = &fk_wide;
#endif
}
static const FsKernels *fk(void) { pthread_once(&fk_once, fk_choose); return fk_best; }

#ifdef VK_X86
static uint64_t fk_random(uint64_t *r) { return mix64(*r += 0x9E3779B97F4A7C15ull); }
#endif
int vfs_kernels_check(uint64_t seed, uint32_t rounds, char *err, size_t errlen) {
    VU_ERR;
#ifdef VK_X86
    if (!cpu_can(CPU_AVX2)) return 0;
    const FsKernels *const a = &fk_plain, *const w = &fk_wide;
    const char *bad = NULL;
    const uint32_t most = 40000;
    uint8_t *p = (uint8_t *)box_xmalloc(most + 64), *q = (uint8_t *)box_xmalloc(most + 64);
    uint16_t cls[1024];
    uint8_t x[1024], y[1024];
    uint64_t gear[256], end[64], h[64], g[64], r = seed;
    for (uint32_t k = 0; k < 256; k++) gear[k] = mix64(k + 1);
#define FK_R(n) (fk_random(&r) % (n))
    for (uint32_t k = 0; k < rounds && !bad; k++) {
        const uint64_t off = FK_R(33), n = FK_R(4) ? FK_R(300) : FK_R(most - 33);      /* any beginning, any length */
        for (uint64_t i = 0; i < n; i++) p[off + i] = (uint8_t)(k & 1 ? 0 : FK_R(256));
        if (n && FK_R(4)) p[off + FK_R(n)] ^= (uint8_t)FK_R(256);
        memcpy(q + off, p + off, (size_t)n);
        if (n && FK_R(4)) q[off + FK_R(n)] ^= (uint8_t)FK_R(256);
        if (a->zeros(p + off, n) != w->zeros(p + off, n)) bad = "zeros";
        if (a->same(p + off, q + off, n) != w->same(p + off, q + off, n)) bad = "same";
        if (a->same_end(p + off, q + off, n) != w->same_end(p + off, q + off, n)) bad = "same_end";
        const uint64_t mask = ~0ull << (64 - FK_R(14)) % 64, from = FK_R(n + 1);
        if (a->cut(gear, mask, p + off, from, n) != w->cut(gear, mask, p + off, from, n)) bad = "cut";
        uint32_t c = 0;
        for (uint64_t at = 0; c < 64 && at < n; c++) { at += 1 + FK_R(n - at); end[c] = at; }
        a->hash(p + off, end, c, h); w->hash(p + off, end, c, g);
        if (memcmp(h, g, c * sizeof *h)) bad = "hash";
        const uint64_t m = FK_R(1025);
        for (uint64_t i = 0; i < m; i++) cls[i] = (uint16_t)FK_R(65536);
        const uint16_t grant = (uint16_t)(FK_R(65536) & FK_R(65536)), limit = (uint16_t)(FK_R(65536) | FK_R(65536)), deny = (uint16_t)(FK_R(65536) & FK_R(65536) & FK_R(65536)), need = (uint16_t)(1u << FK_R(16) | 1u << FK_R(16));
        a->allow(cls, m, grant, limit, deny, need, x); w->allow(cls, m, grant, limit, deny, need, y);
        if (memcmp(x, y, (size_t)m)) bad = "allow";
    }
#undef FK_R
    free(p); free(q);
    return bad ? vu_fail(err, errlen, VU_E_OTHER, "the wide loop '%s' says something else than the plain one", bad) : 1;
#else
    (void)seed; (void)rounds;
    return 0;
#endif
}
#endif
