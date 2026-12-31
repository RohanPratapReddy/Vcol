/* Every version of every kernel (src/backend/kernels) against plain C: the same bytes, at every address, and not one byte read or written further than kernel.h says:
 * the buffers end where memory ends that nobody may touch. kernels [ROUNDS [SEED]], kernels bench */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../backend/vcol.h"
/* kernels ask for their variables as the library does; here there is no settings.json */
static const char *sys_env(const char *name) { const char *s = getenv(name); return s && *s ? s : NULL; }
#include "../backend/kernels/kernel.c"
#ifndef _WIN32
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static uint64_t seed = 1, checks, failed;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } } while (0)

#define ROOM ((size_t)1 << 20)
static uint8_t *fence(void) {                                        /* -> the first byte that must not be touched, with ROOM bytes before it */
#ifdef _WIN32
    SYSTEM_INFO si; GetSystemInfo(&si);
    uint8_t *p = (uint8_t *)VirtualAlloc(NULL, ROOM + si.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); DWORD old;
    if (!p || !VirtualProtect(p + ROOM, si.dwPageSize, PAGE_NOACCESS, &old)) exit(2);
#else
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    uint8_t *p = (uint8_t *)mmap(NULL, ROOM + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED || mprotect(p + ROOM, page, PROT_NONE)) exit(2);
#endif
    return p + ROOM;
}
static uint8_t *in_, *in2, *a_, *b_;                                 /* fences */
static void fill(uint8_t *p, size_t n) { while (n--) *p++ = (uint8_t)(rnd() >> 40); }
static uint64_t some(void) { const uint64_t k = rnd() % 8; return k < 5 ? rnd() % 301 : k < 7 ? rnd() % 5000 : 20000 + rnd() % 5000; }
/* the bytes before an output are filled and looked at: nothing is written there either */
static uint8_t *place(uint8_t *end, size_t n, size_t shift) { uint8_t *p = end - n - shift; memset(p - 64, 0xA5, 64); return p; }
static int before_ok(const uint8_t *p) { for (int k = 1; k <= 64; k++) if (p[-k] != 0xA5) return 0; return 1; }

static void t_range(const VKernels *c, const VKernels *k) {
    const uint64_t n = some(), first = rnd() % 3 ? rnd() >> 20 : 0;
    const size_t sh = rnd() % 64;
    uint64_t *a = (uint64_t *)(void *)(a_ - 8 * (n + 8)), *b = (uint64_t *)(void *)(b_ - 8 * (n + 8));
    const int kind = (int)(rnd() % 7), mix = (int)(rnd() % 4);       /* mix 0: nothing special, 1: few different values, 2: limits at the edges, 3: all or none */
    uint64_t x, y;
#define INTS(T, S) { uint8_t *p = in_ - n * sizeof(T) - sh; const T lo = mix == 2 ? (T)(rnd() & 1 ? 0 : (T)1 << (8 * sizeof(T) - 1)) : (T)rnd(), span = mix == 3 ? (T)(rnd() & 1 ? ~(T)0 : 0) : mix == 1 ? (T)(rnd() % 7) : (T)(rnd() >> (rnd() % 60)); \
        for (uint64_t i = 0; i < n; i++) { T v = mix == 1 ? (T)(lo + rnd() % 14 - 3) : (T)rnd(); if (!(rnd() % 9)) v = lo; if (!(rnd() % 9)) v = (T)(lo + span); if (!(rnd() % 9)) v = (T)(lo + span + 1); if (!(rnd() % 9)) v = (T)(lo - 1); memcpy(p + i * sizeof v, &v, sizeof v); } \
        x = c->range##S(a, p, n, first, lo, span); y = k->range##S(b, p, n, first, lo, span); \
        uint64_t want = 0; for (uint64_t i = 0; i < n; i++) { T v; memcpy(&v, p + i * sizeof v, sizeof v); want += (T)(v - lo) <= span; } OK(want == x, "range " #S " plain counts"); }
#define FLOATS(T, S) { uint8_t *p = in_ - n * sizeof(T) - sh; const T odd[8] = {(T)NAN, (T)INFINITY, (T)-INFINITY, (T)-0.0, 0, 1, -1, (T)1e-40}; T lo = mix == 2 ? odd[rnd() % 8] : (T)((double)(rnd() % 2000) - 1000), hi = mix == 2 ? odd[rnd() % 8] : (T)(lo + (T)(rnd() % 900)); \
        for (uint64_t i = 0; i < n; i++) { T v = (T)((double)(rnd() % 400000) / 100 - 2000); if (!(rnd() % 5)) v = odd[rnd() % 8]; if (!(rnd() % 9)) v = lo; if (!(rnd() % 9)) v = hi; memcpy(p + i * sizeof v, &v, sizeof v); } \
        x = c->range##S(a, p, n, first, lo, hi); y = k->range##S(b, p, n, first, lo, hi); }
    if (kind == 0) INTS(uint8_t, 8) else if (kind == 1) INTS(uint16_t, 16) else if (kind == 2) INTS(uint32_t, 32) else if (kind == 3) INTS(uint64_t, 64)
    else if (kind == 4) FLOATS(float, f4) else if (kind == 5) FLOATS(double, f8)
    else {
        const unsigned w = 1u << (rnd() % 3); const uint64_t ny = rnd() % 5 ? 1 + rnd() % 300 : 0; uint8_t *p = in_ - n * w - sh, *yes = in2 - ny;
        for (uint64_t i = 0; i < ny; i++) yes[i] = rnd() % (1 + first % 5) == 0;
        for (uint64_t i = 0; i < n; i++) { uint64_t v = rnd() % 11 ? rnd() % (ny + 3) : rnd(); memcpy(p + i * w, &v, w); }
        x = c->mark(a, p, n, first, w, yes, ny); y = k->mark(b, p, n, first, w, yes, ny);
        uint64_t want = 0; for (uint64_t i = 0; i < n; i++) { uint64_t v = 0; memcpy(&v, p + i * w, w); want += v < ny && yes[v]; } OK(want == x, "mark plain counts");
    }
    OK(x == y && !memcmp(a, b, x * 8), "range %d n %llu: %llu and %llu rows", kind, (unsigned long long)n, (unsigned long long)x, (unsigned long long)y);
    for (uint64_t i = 1; i < x; i++) if (a[i] <= a[i - 1]) { OK(0, "rows do not rise"); break; }
}
static void t_planes(const VKernels *c, const VKernels *k) {
    static const uint8_t ws[12] = {1, 2, 2, 3, 4, 4, 5, 6, 7, 8, 8, 16};
    const uint32_t w = ws[rnd() % 12], same = (uint32_t)(rnd() & rnd()) & ((1u << w) - 1); const uint64_t n = some(); const size_t sh = rnd() % 64;
    const uint8_t *pl[16];
    fill(in_ - 16 * n - 64, 16 * n + 64);
    for (uint32_t j = 0; j < w; j++) pl[j] = same >> j & 1 ? in_ - 1 : in_ - n - (j ? j * n + rnd() % 2 : 0);
    uint8_t *a = place(a_, n * w, sh), *b = place(b_, n * w, sh);
    c->planes(a, pl, same, n, w); k->planes(b, pl, same, n, w);
    OK(!memcmp(a, b, n * w) && before_ok(a) && before_ok(b), "planes w %u n %llu same %x", w, (unsigned long long)n, same);
    for (int z = 0; n && z < 5; z++) { const uint64_t j = rnd() % n, q = rnd() % w; OK(a[j * w + q] == pl[q][same >> q & 1 ? 0 : j], "planes plain"); }
}
static void t_bits(const VKernels *c, const VKernels *k, unsigned bits, unsigned w) {
    const uint64_t n = some() / 8 * 8, len = n / 8 * bits + 9; const size_t sh = rnd() % 64;
    uint8_t *p = in_ - len;
    fill(p, len);
    uint8_t *a = place(a_, n * w, sh), *b = place(b_, n * w, sh);
    c->bits(a, p, n, bits, w); k->bits(b, p, n, bits, w);
    OK(!memcmp(a, b, n * w) && before_ok(a) && before_ok(b), "bits %u w %u n %llu", bits, w, (unsigned long long)n);
    for (int z = 0; n && z < 3; z++) {
        const uint64_t i = rnd() % n; uint64_t v = 0, got = 0;
        for (unsigned q = 0; q < bits; q++) v |= (uint64_t)(p[(i * bits + q) / 8] >> ((i * bits + q) % 8) & 1) << q;
        memcpy(&got, a + i * w, w); OK(got == v, "bits plain");
    }
}
static void t_radix(const VKernels *c, const VKernels *k) {           /* digits against plain division, with words that are too large, too */
    static uint8_t in[9 * 400 + 64], a[63 * 8 * 400 + 64], b[63 * 8 * 400 + 64];
    Radix q = {0};
    for (;;) {
        const unsigned long long most = 1ull << (1 + rnd() % 31);
        q.base = 2 + rnd() % (rnd() % 4 ? most : 1ull << 31); if (q.base > 1ull << 31) q.base = 1ull << 31;
        unsigned can = 0; q.top = 1;
        while (can < 63 && q.top <= (1ull << 63) / q.base) { q.top *= q.base; can++; }
        if (can < 2) continue;
        q.each = 2 + (unsigned)(rnd() % (can - 1)); q.top = 1;
        for (unsigned i = 0; i < q.each; i++) q.top *= q.base;
        q.bits = 64 - (unsigned)__builtin_clzll(q.top - 1);
        break;
    }
    const unsigned l = 64 - (unsigned)__builtin_clzll(q.base - 1);
    q.mul = (uint64_t)((((unsigned __int128)1 << (63 + l)) + q.base - 1) / q.base); q.shift = l - 1;
    unsigned w = 8; if (rnd() % 2) for (w = 1; (q.base - 1) >> 8 * w; w *= 2) {}
    const uint64_t words = rnd() % 400; int over = 0;
    memset(in, 0, sizeof in); memset(a, 1, sizeof a); memset(b, 2, sizeof b);
    for (uint64_t j = 0; j < words; j++) {
        uint64_t v = rnd() % 8 ? rnd() % q.top : rnd() % 2 ? q.top - 1 - rnd() % 3 % q.top : (rnd() % (q.top / q.base)) * q.base;
        if (rnd() % 20000 == 0) v = rnd() & ((1ull << q.bits) - 1);
        over |= v >= q.top;
        for (unsigned i = 0; i < q.bits; i++) if (v >> i & 1) in[(j * q.bits + i) / 8] |= (uint8_t)(1u << (j * q.bits + i) % 8);
        for (unsigned i = 0; i < q.each; i++) { const uint64_t x = v % q.base; memcpy(a + (j * q.each + i) * w, &x, w); v /= q.base; }
    }
    static uint8_t e[sizeof b];
    const uint64_t r = k->radix(b, in, words, &q, w), t = c->radix(e, in, words, &q, w);
    OK((r != 0) == over && (t != 0) == over && (over || (!memcmp(a, b, words * q.each * w) && !memcmp(a, e, words * q.each * w))), "digits base %llu each %u bits %u w %u words %llu", (unsigned long long)q.base, q.each, q.bits, w, (unsigned long long)words);
}
static void t_sums(const VKernels *c, const VKernels *k) {
    const unsigned w = 1u << (rnd() % 4), dw = 1u << (rnd() % 4); const int zig = (int)(rnd() & 1); const uint64_t n = some(), first = rnd(); const size_t sh = rnd() % 64;
    uint8_t *p = in_ - n * dw - (rnd() & 1 ? sh : 0);
    fill(p, n * dw);
    uint8_t *a = place(a_, (n + 1) * w, sh), *b = place(b_, (n + 1) * w, sh);
    c->sums(a, p, n, first, w, dw, zig); k->sums(b, p, n, first, w, dw, zig);
    OK(!memcmp(a, b, (n + 1) * w) && before_ok(a) && before_ok(b), "sums w %u dw %u zig %d n %llu", w, dw, zig, (unsigned long long)n);
}
static void t_texts(const VKernels *c, const VKernels *k) {
    static uint64_t off[302]; static uint8_t valid[25100];
    const unsigned w = 1u << (rnd() % 3); const uint64_t vals = 1 + rnd() % (w == 1 ? 256 : 300), n = some(), most = rnd() % 4 ? 20 : 200, first = rnd() % 9; uint64_t want = 0;
    off[0] = first; for (uint64_t i = 0; i < vals; i++) off[i + 1] = off[i] + rnd() % most;
    uint8_t *d = in_ - off[vals] - 32, *x = in2 - n * w; fill(d, off[vals] + 32);
    for (uint64_t i = 0; i < n; i++) { const uint32_t v = (uint32_t)(rnd() % vals); memcpy(x + i * w, &v, w); valid[i] = rnd() % 5 != 0; }
    const uint8_t *ok = rnd() & 1 ? valid : NULL;
    for (uint64_t i = 0; i < n; i++) { uint32_t v = 0; memcpy(&v, x + i * w, w); if (!ok || ok[i]) want += off[v + 1] - off[v]; }
    if (want + 32 + 8 * n > ROOM - 64) return;
    uint8_t *a = place(a_, want + 32, 0), *b = place(b_, want + 32, 0); static uint64_t ea[25100], eb[25100];
    OK(c->texts(a, 0, ea, off, d, x, w, ok, n) == want && k->texts(b, 0, eb, off, d, x, w, ok, n) == want && !memcmp(a, b, want) && !memcmp(ea, eb, 8 * n) && before_ok(a) && before_ok(b), "texts w %u n %llu", w, (unsigned long long)n);
    for (int z = 0; n && z < 4; z++) { const uint64_t i = rnd() % n, s = i ? ea[i - 1] : 0; uint32_t v = 0; memcpy(&v, x + i * w, w); OK(ok && !ok[i] ? ea[i] == s : ea[i] - s == off[v + 1] - off[v] && !memcmp(a + s, d + off[v], ea[i] - s), "texts plain"); }
}
static void t_scale(const VKernels *c, const VKernels *k) {
    static const double by[6] = {1, 10, 100, 1e6, 1e15, 1e18}; static const int64_t edge[8] = {0, INT64_MIN, INT64_MAX, 1ll << 51, -(1ll << 51), (1ll << 51) - 1, -(1ll << 51) - 1, (1ll << 53) + 1};
    const uint64_t n = some(); const unsigned w = rnd() & 1 ? 8 : 4; const size_t sh = rnd() % 64; const int few = (int)(rnd() % 3); uint8_t *x = in_ - 8 * n - sh; const double d = by[rnd() % 6];
    for (uint64_t i = 0; i < n; i++) { const int64_t v = few && rnd() % 20 ? (int64_t)rnd() >> (13 + rnd() % 40) : rnd() & 1 ? edge[rnd() % 8] : (int64_t)rnd(); memcpy(x + 8 * i, &v, 8); }
    uint8_t *a = place(a_, n * w, sh), *b = place(b_, n * w, sh);
    c->scale(a, x, n, d, w); k->scale(b, x, n, d, w);
    OK(!memcmp(a, b, n * w) && before_ok(a) && before_ok(b), "scale w %u n %llu", w, (unsigned long long)n);
}
static void numbers(uint8_t *p, uint64_t n, unsigned w) {              /* few different, zeros, edges or anything */
    const int kind = (int)(rnd() % 4); const uint64_t base = rnd();
    for (uint64_t i = 0; i < n; i++) { uint64_t v = kind == 0 ? base + rnd() % 3 : kind == 1 ? (rnd() % 5 ? 0 : rnd()) : kind == 2 && rnd() % 3 ? (rnd() & 1 ? ~0ull : 1ull << (8 * w - 1)) - rnd() % 2 : rnd(); memcpy(p + i * w, &v, w); }
}
static void t_runs(const VKernels *c, const VKernels *k) {
    const unsigned w = 1u << (rnd() % 4), l = 1u << (rnd() % 3); const uint64_t m = rnd() % 60, most = rnd() % 3 ? 1 + rnd() % 20 : 1 + rnd() % 250; uint64_t sum = 0;
    uint8_t *x = in_ - m * w, *len = in2 - m * l;
    fill(x, m * w);
    for (uint64_t j = 0; j < m; j++) { const uint32_t q = (uint32_t)(rnd() % most); memcpy(len + j * l, &q, l); sum += q; }
    uint8_t *a = place(a_, sum * w, 0), *b = place(b_, sum * w, 0);      /* the end is the end of memory */
    OK(c->total(len, m, l) == sum && k->total(len, m, l) == sum, "total of %u bytes", l);
    c->runs(a, a + sum * w, x, len, m, w, l); k->runs(b, b + sum * w, x, len, m, w, l);
    OK(!memcmp(a, b, sum * w) && before_ok(a) && before_ok(b), "runs w %u l %u m %llu", w, l, (unsigned long long)m);
}
static void t_unscale(const VKernels *c, const VKernels *k) {
    static const double by[] = {1, 10, 100, 1000, 1e6, 1e9}; static const double odd[] = {0, -0.0, NAN, INFINITY, -INFINITY, 1e300, 2251799813685247.5, 2251799813685248, 4503599627370497, 9007199254740991, 9007199254740992, -9007199254740992, 0.5, 1.5, -0.4, 5e-324};
    const unsigned w = rnd() % 2 ? 8 : 4; const uint64_t n = rnd() % 200; const double d = by[rnd() % 6]; const int wild = rnd() % 3 == 0;
    const size_t sh = rnd() % 64; uint8_t *x = in_ - n * w - sh, *a = place(a_, n * 8, sh), *b = place(b_, n * 8, sh);
    for (uint64_t i = 0; i < n; i++) {
        double v = wild && rnd() % 4 == 0 ? odd[rnd() % 16] / (rnd() % 2 ? d : 1) : (double)((int64_t)(rnd() % 2000001) - 1000000) / (rnd() % 8 ? d : 7);
        const float f = (float)v;
        if (w == 8) memcpy(x + 8 * i, &v, 8); else memcpy(x + 4 * i, &f, 4);
    }
    const uint64_t p = c->unscale(a, x, n, d, w), q = k->unscale(b, x, n, d, w);
    OK(p == q && !memcmp(a, b, n * 8) && before_ok(a) && before_ok(b), "unscale w %u n %llu: %llu, not %llu", w, (unsigned long long)n, (unsigned long long)q, (unsigned long long)p);
}
static void t_waves(const VKernels *c, const VKernels *k) {
    static int16_t c0[512], across[1024]; static int32_t q[1024], z[2][1024];
    const uint64_t n = rnd() % 5 ? 8u * (1 + rnd() % 16) : 4, m = 2 * (rnd() % 20); const size_t sh = rnd() % 16 * 4;
    int16_t *pr = (int16_t *)(void *)(in_ - 2 * m * n - 2 * (rnd() % 9)); const int most = 1 << (1 + rnd() % 15);
    for (uint64_t i = 0; i < m * n; i++) { const int16_t v = (int16_t)((int)(rnd() % (2 * (unsigned)most)) - most + 1); memcpy((uint8_t *)pr + 2 * i, &v, 2); }
    for (uint64_t i = 0; i < m; i++) c0[i] = rnd() % 3 ? 0 : (int16_t)((int)(rnd() % 65535) - 32767);
    int32_t *a = (int32_t *)(void *)place(a_, 4 * n, sh), *b = (int32_t *)(void *)place(b_, 4 * n, sh);
    c->mix(a, pr, c0, m, n); k->mix(b, pr, c0, m, n);
    OK(!memcmp(a, b, 4 * n) && before_ok((uint8_t *)a) && before_ok((uint8_t *)b), "mix m %d n %d", (int)m, (int)n);
    const unsigned w = 4u << (rnd() % 4), top = (unsigned)(rnd() % (w + 1)); static int16_t pairs[1024]; const int size = 1 << (rnd() % 15);
    memset(q, 0, sizeof q); for (unsigned i = 0; i < top * w; i++) if (rnd() % 3 == 0) q[i] = (int)(rnd() % (2u * (unsigned)size)) - size + 1;
    for (unsigned i = 0; i < w * w; i++) { pairs[i] = (int16_t)((int)(rnd() % 4001) - 2000); across[i] = (int16_t)((int)(rnd() % 4001) - 2000); }
    memset(z, 0, sizeof z); const int x = c->wave(z[0], q, pairs, across, w, top), y = k->wave(z[1], q, pairs, across, w, top);
    OK(x == y && (!x || !memcmp(z[0], z[1], sizeof z[0])), "wave n %u top %u: %d %d", w, top, x, y);
    const uint64_t s = rnd() % 200; int32_t *v = (int32_t *)(void *)(in_ - 4 * s);
    for (uint64_t i = 0; i < s; i++) { const int32_t t = (int32_t)(rnd() % 4 ? rnd() % 1000 - 500 : rnd() % (1u << 29) - (1u << 28)); memcpy(v + i, &t, 4); }
    for (int g = 0; g < 4; g++) { uint8_t *d = place(a_, s * (g / 2 + 1u), 0), *e = place(b_, s * (g / 2 + 1u), 0); c->samples(d, v, s, g / 2 + 1u, g & 1); k->samples(e, v, s, g / 2 + 1u, g & 1); OK(!memcmp(d, e, s * (g / 2 + 1u)), "samples %d", g); }
    static int32_t f[2][600], h[4][200]; for (int g = 0; g < 4; g++) for (uint64_t i = 0; i < s; i++) h[g][i] = (int32_t)(rnd() % (1u << 30)) - (1 << 29);
    c->overlap(f[0], h[0], h[1], h[2], h[3], s); k->overlap(f[1], h[0], h[1], h[2], h[3], s); int good = !memcmp(f[0], f[1], 4 * s);
    for (uint64_t i = 0; i < s; i++) good &= f[0][i] == (int32_t)(((int64_t)h[0][i] + h[2][i] + 4096 * ((int64_t)h[1][i] + h[3][i]) + 32768) >> 16);
    OK(good, "overlap"); for (int g = 0; g < 600; g++) f[0][g] = f[1][g] = (int32_t)(rnd() % (1u << 29)) - (1 << 28);
    c->colors(f[0], s); k->colors(f[1], s); OK(!memcmp(f[0], f[1], sizeof f[0]), "colors");
}
static void t_fractions(const VKernels *c, const VKernels *k) {
    static double d[70], y[2][70], o[2][40]; static uint8_t mask[70];
    const uint64_t n = 1 + rnd() % 69, count = rnd() % 40; const int kind = (int)(rnd() % 4);
    double *rows = (double *)(void *)(in_ - 8 * n * count); float *few = (float *)(void *)(in_ - 4 * n * count);
    for (uint64_t i = 0; i < 70; i++) { d[i] = ((double)(rnd() % 2000001) - 1e6) * (kind == 1 ? 1e100 : 1e-5); mask[i] = rnd() % 8 != 0; y[0][i] = y[1][i] = d[69 - i]; }
    for (uint64_t i = 0; i < n * count; i++) { const double v = ((double)(rnd() % 2000001) - 1e6) * (rnd() % 9 ? 1e-6 : 1e30); memcpy(rows + i, &v, 8); }
    c->dots(o[0], d, rows, count, n); k->dots(o[1], d, rows, count, n); OK(!memcmp(o[0], o[1], 8 * count), "dots of %d rows of %d", (int)count, (int)n);
    const double w = ((double)(rnd() % 2001) - 1000) / 7; c->axpy(y[0], d, w, n); k->axpy(y[1], d, w, n); OK(!memcmp(y[0], y[1], sizeof y[0]), "axpy %d", (int)n);
    for (uint64_t i = 0; i < count; i++) { const int zero = rnd() % 10 == 0; for (uint64_t j = 0; j < n; j++) { const float v = zero ? 0 : kind == 2 ? (float)(rnd() % 3) - 1 : (float)((double)(rnd() % 2001) / 1000 - 1); memcpy(few + i * n + j, &v, 4); } }
    if (kind == 2) for (uint64_t i = 0; i < 70; i++) d[i] = (double)(rnd() % 3) - 1;               /* many equal distances: the first counts */
    for (int g = 0; g < 4; g++) {
        double e[2], f[2] = {5, 5}; e[0] = e[1] = g ? 1e300 : 3; const uint8_t *m = g & 1 ? mask : NULL;
        const uint64_t a = c->nearest(d, m, few, count, n, g >> 1, &e[0], &f[0]), b = k->nearest(d, m, few, count, n, g >> 1, &e[1], &f[1]);
        OK(a == b && e[0] == e[1] && f[0] == f[1], "nearest of %d rows of %d: %d %d", (int)count, (int)n, (int)a, (int)b);
    }
}
static uint8_t times2(uint8_t a, unsigned f) { unsigned r = 0, x = a; for (; f; f >>= 1, x = x << 1 ^ (x & 128 ? 0x11D : 0)) if (f & 1) r ^= x; return (uint8_t)r; }
static void t_correct(const VKernels *c, const VKernels *k) {
    uint8_t product[256]; const unsigned f = (unsigned)(rnd() % 256); for (unsigned i = 0; i < 256; i++) product[i] = times2((uint8_t)i, f);
    const uint64_t n = rnd() % 300; const uint8_t *x = in_ - n; fill(in_ - 300, 300);
    uint8_t *a = place(a_, n, 0), *b = place(b_, n, 0); fill(a, n); memcpy(b, a, n);
    c->correct(a, x, product, n); k->correct(b, x, product, n); OK(!memcmp(a, b, n), "correct %d times %u", (int)n, f);
}
static uint32_t number(const uint8_t *x, uint64_t i, unsigned w) { return w == 1 ? x[i] : x[2 * i] | (uint32_t)x[2 * i + 1] << 8; }
static void pixels_back(uint8_t *x, uint64_t i, uint64_t n, int mode, uint32_t near, uint32_t far, unsigned w) {      /* as the rules say it, one number after the other */
    for (; i < n; i++) {
        const int a = (int)number(x, i - near, w), b = (int)number(x, i - far, w), d = (int)number(x, i - near - far, w), s = a + b - d; int g;
        if (mode == 4) { const int lo = a < b ? a : b, hi = a < b ? b : a; g = d >= hi ? lo : d <= lo ? hi : s; }
        else { const int pa = abs(b - d), pb = abs(a - d), pc = abs((s & (w == 1 ? 255 : 65535)) - d); g = pa <= pb && pa <= pc ? a : pb <= pc ? b : d; }
        const uint32_t v = number(x, i, w) + (uint32_t)g; x[w * i] = (uint8_t)v; if (w == 2) x[2 * i + 1] = (uint8_t)(v >> 8);
    }
}
static void t_pixels(const VKernels *k) {
    const unsigned w = 1 + rnd() % 2; const uint32_t near = 3 + (uint32_t)(rnd() % 2), far = 1 + (uint32_t)(rnd() % 60); const int mode = 3 + (int)(rnd() % 2), calm = (int)(rnd() % 2);
    const uint64_t n = near + far + rnd() % 300; uint8_t *a = place(a_, n * w, 0), *b = place(b_, n * w, 0);
    fill(a, n * w); if (calm) for (uint64_t i = 0; i < n * w; i++) a[i] &= 3;
    memcpy(b, a, n * w); pixels_back(a, near + far, n, mode, near, far, w);
    const uint64_t at = k->pixels(b, near + far, n, mode, near, far, w); OK(at >= near + far && at <= n && before_ok(b), "pixels: stopped at %d of %d", (int)at, (int)n);
    pixels_back(b, at, n, mode, near, far, w); OK(!memcmp(a, b, n * w), "pixels: mode %d, near %u, far %u, width %u, %d numbers", mode, near, far, w, (int)n);
}
static void t_loops(const VKernels *c, const VKernels *k) {
    const unsigned w = 1u << (rnd() % 4), dw = 1u << (rnd() % 4); const uint64_t n = some(), z = rnd(), step = rnd() & 1 ? 1 : rnd() % 65536; const size_t sh = rnd() % 64;
    uint8_t *x = in_ - n * w - (rnd() & 1 ? sh : 0), *d = in2 - n * dw; const char *what[10] = {"add", "patch", "times", "resize", "deltas", "minmax", "turns", "nonzero", "pick", "count"};
    numbers(x, n, w); numbers(d, n, dw);
    for (int q = 0; q < 10; q++) {
        const unsigned to = q == 3 ? dw : q == 8 ? 1 : w; const uint64_t m = q == 4 && n ? n - 1 : q > 4 && q != 8 ? 0 : n;
        uint8_t *a = place(a_, m * to, sh), *b = place(b_, m * to, sh); uint64_t r[2][2] = {{0, 0}, {0, 0}}; uint32_t cnt[2][256]; memset(cnt, 0, sizeof cnt);
        if ((q == 4 || q == 5) && !n) continue;
        for (int s = 0; s < 2; s++) {
            const VKernels *v = s ? k : c; uint8_t *o = s ? b : a;
            if (q == 0) v->add(o, x, n, w, z); else if (q == 1) v->patch(o, x, d, n, w, dw, step); else if (q == 2) v->times(o, x, d, n, w, dw); else if (q == 3) v->resize(o, to, x, n, w);
            else if (q == 4) r[s][0] = v->deltas(o, x, n, w, (int)(z & 1)); else if (q == 5) v->minmax(x, n, w, (int)(z & 1), &r[s][0], &r[s][1]); else if (q == 6) r[s][0] = v->turns(x, n, w);
            else if (q == 7) r[s][0] = v->nonzero(x, n, w); else if (q == 8) { if (n) v->pick(o, in_ - ((n - 1) * w + 1), n, w); } else v->count(cnt[s], x, n * w);
        }
        OK(!memcmp(a, b, m * to) && before_ok(a) && before_ok(b) && !memcmp(r[0], r[1], sizeof r[0]) && !memcmp(cnt[0], cnt[1], sizeof cnt[0]), "%s w %u dw %u n %llu", what[q], w, dw, (unsigned long long)n);
        if (n > 1) {                                                 /* the meaning, for one number */
            const uint64_t i = rnd() % (n - 1), top = w == 8 ? ~0ull : (1ull << 8 * w) - 1; uint64_t u = 0, u2 = 0, o = 0; int64_t e = 0; memcpy(&u, x + i * w, w); memcpy(&u2, x + (i + 1) * w, w); memcpy(&e, d + i * dw, dw);
            if (dw < 8) e = (int64_t)((uint64_t)e << (64 - 8 * dw)) >> (64 - 8 * dw);
            if (q < 5) memcpy(&o, a + i * to, to);
            const uint64_t del = (u2 - u) & top, half = 1ull << (8 * w - 1), toz = z & 1 ? (del & half ? (~del << 1 | 1) & top : del << 1) : del;
            if (q == 0) OK(o == ((u + z) & top), "add");
            if (q == 1) OK(o == ((u + step * (uint64_t)e) & top), "patch");
            if (q == 2) OK(o == ((u * (uint64_t)e) & top), "times");
            if (q == 3) OK(o == (to == 8 ? u : u & ((1ull << 8 * to) - 1)), "resize");
            if (q == 4) OK(o == toz && r[0][0] >= o, "deltas");
            if (q == 6) OK(r[0][0] >= (u != u2) && r[0][0] < n, "turns");
            if (q == 5) { const int64_t v = w == 8 ? (int64_t)u : (int64_t)(u << (64 - 8 * w)) >> (64 - 8 * w); OK(z & 1 ? (int64_t)r[0][0] <= v && v <= (int64_t)r[0][1] : r[0][0] <= u && u <= r[0][1], "minmax"); }
            if (q == 7) { uint64_t m2 = 0; for (uint64_t j = 0; j < n; j++) { uint64_t t = 0; memcpy(&t, x + j * w, w); m2 += t != 0; } OK(m2 == r[0][0], "nonzero"); }
            if (q == 9) { uint64_t m2 = 0; for (uint64_t j = 0; j < n * w; j++) m2 += x[j] == (uint8_t)z; OK(m2 == cnt[0][(uint8_t)z], "count"); }
        }
    }
    {                                                                 /* texts: few different bytes, so that much is found; the last bytes that may be read lie at the end of the page */
        const uint64_t gap = rnd() % 70, l = n * w, few = 1 + rnd() % 6; uint8_t *t = in_ - l - gap - 1; for (uint64_t i = 0; i < l + gap + 1; i++) t[i] = rnd() % few ? (uint8_t)(rnd() % 90 + 32) : (uint8_t)"\n\rab\n\r"[rnd() % 6];
        uint64_t m2 = 0, at = l; for (uint64_t i = 0; i < l; i++) m2 += t[gap + i] == 10 || (t[gap + i] == 13 && t[gap + i + 1] != 10);
        OK(c->breaks(t + gap, l) == m2 && k->breaks(t + gap, l) == m2, "breaks n %llu", (unsigned long long)l);
        for (uint64_t i = 0; i < l; i++) if (t[1 + i] == 'a' && t[1 + i + gap] == 'b') { at = i; break; }
        OK(c->pair(t + 1, l, 'a', 'b', gap) == at && k->pair(t + 1, l, 'a', 'b', gap) == at, "pair n %llu gap %llu", (unsigned long long)l, (unsigned long long)gap);
    }
    {                                                                 /* sounds: the same bits on every processor */
        static double x8[2100]; static float f[3][2100]; static int32_t s[2][2100]; const uint64_t m = n < 2000 ? n : 2000, o = rnd() % 9; const double by = (double)(rnd() % 1000) / 77; float two[2][2]; double sum = 0, big = 0;
        for (uint64_t i = 0; i < m + o; i++) { x8[i] = (double)(rnd() % 1000000) / 999; for (int j = 0; j < 3; j++) f[j][i] = (float)((int)(rnd() % 20001) - 10000) / 10000; }
        c->steps(s[0] + o, x8 + o, m, by); k->steps(s[1] + o, x8 + o, m, by); OK(!memcmp(s[0] + o, s[1] + o, m * 4), "steps n %llu", (unsigned long long)m);
        for (uint64_t i = o; i < m + o; i++) { OK(s[0][i] == (int32_t)(x8[i] * by + 0.4054), "steps"); sum += (double)f[0][i] * f[2][i]; big += fabs((double)f[0][i] * f[2][i]); }
        c->dot2(two[0], f[0] + o, f[1] + o, f[2] + o, m); k->dot2(two[1], f[0] + o, f[1] + o, f[2] + o, m); OK(!memcmp(two[0], two[1], 8) && fabs(two[0][1] - sum) <= big * 1e-5 + 1e-30, "dot2 n %llu", (unsigned long long)m);
    }
    if (w >= 4) {
        const double odd[6] = {NAN, INFINITY, -INFINITY, 0.0, -0.0, 1e-42}; const int few = (int)(rnd() % 3), near = (int)(rnd() & 1); double r[2][2];
        for (uint64_t i = 0; i < n; i++) { const double v = few == 0 || (few == 1 && !(rnd() % 9)) ? odd[near ? 3 + rnd() % 2 : rnd() % 6] : near ? (double)(rnd() % 1000) : (double)(rnd() % 100000) / 7 - 5000; const float f = (float)v; if (w == 8) memcpy(x + 8 * i, &v, 8); else memcpy(x + 4 * i, &f, 4); }
        c->minmaxf(x, n, w, &r[0][0], &r[0][1]); k->minmaxf(x, n, w, &r[1][0], &r[1][1]);
        OK(!memcmp(r[0], r[1], sizeof r[0]), "minmaxf w %u n %llu: %g %g, %g %g", w, (unsigned long long)n, r[0][0], r[0][1], r[1][0], r[1][1]);
    }
    const unsigned bits = 1 + (unsigned)(rnd() % (8 * w == 64 ? 63 : 8 * w)); const uint64_t m = n / 8 * 8, len = m / 8 * bits;      /* packed and unpacked again */
    numbers(x, n, w);
    uint8_t *a = in2 - len - 9, *b = place(b_, m * w, 0);
    k->pack(a, x, m, bits, w); k->bits(b, a, m, bits, w); int same = 1;
    for (uint64_t i = 0; i < m; i++) { uint64_t u = 0, v = 0; memcpy(&u, x + i * w, w); memcpy(&v, b + i * w, w); same &= (u & ((1ull << bits) - 1)) == v; }
    OK(same, "pack %u bits w %u n %llu", bits, w, (unsigned long long)m);
    k->pack(in2 - (n * bits + 7) / 8, x, n, bits, w);
}
static void t_ends(const VKernels *c, const VKernels *k) {
    const uint64_t n = some(), before = rnd() % 1000, minus = rnd() & 1 ? before : 0; uint64_t *a = (uint64_t *)(void *)a_ - n, *b = (uint64_t *)(void *)b_ - n, v = before; int good = 1;
    for (uint64_t i = 0; i < n; i++) a[i] = v += rnd() % 3 ? rnd() % 100 : 0;
    if (n && rnd() & 1) { const uint64_t i = rnd() % n; const uint64_t was = a[i], p = i ? a[i - 1] : before; a[i] = rnd() & 1 ? was | 1ull << 63 : p ? p - 1 : 0; good = a[i] >= p && !(a[i] >> 63) && (i + 1 == n || a[i + 1] >= a[i]); }
    memcpy(b, a, 8 * n);
    const int x = c->ends(a, n, before, minus), y = k->ends(b, n, before, minus);
    OK(x == good && y == good && (!good || !memcmp(a, b, 8 * n)), "ends n %llu: %d %d %d", (unsigned long long)n, good, x, y);
}
static size_t letter(uint8_t *o, uint32_t v) {
    if (v < 0x80) { o[0] = (uint8_t)v; return 1; }
    if (v < 0x800) { o[0] = (uint8_t)(0xC0 | v >> 6); o[1] = (uint8_t)(0x80 | (v & 63)); return 2; }
    if (v < 0x10000) { o[0] = (uint8_t)(0xE0 | v >> 12); o[1] = (uint8_t)(0x80 | (v >> 6 & 63)); o[2] = (uint8_t)(0x80 | (v & 63)); return 3; }
    o[0] = (uint8_t)(0xF0 | v >> 18); o[1] = (uint8_t)(0x80 | (v >> 12 & 63)); o[2] = (uint8_t)(0x80 | (v >> 6 & 63)); o[3] = (uint8_t)(0x80 | (v & 63)); return 4;
}
static void t_utf8(const VKernels *c, const VKernels *k) {
    static const uint32_t edge[12] = {0, 0x7F, 0x80, 0x7FF, 0x800, 0xFFF, 0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x10FFFF, 0x40000};
    static uint8_t t[40000];
    const uint64_t most = some(); const int ascii = (int)(rnd() % 4) * 8; uint64_t n = 0;
    while (n < most) { uint32_t v = rnd() % 32 < (uint64_t)ascii ? (uint32_t)(rnd() % 128) : rnd() % 3 ? (uint32_t)(rnd() % 0x110000) : edge[rnd() % 12]; if (v >= 0xD800 && v < 0xE000) v = 0x20AC; n += letter(t + n, v); }
    uint8_t *p = in_ - n; memcpy(p, t, n);
    OK(c->utf8(p, n) && k->utf8(p, n), "right UTF-8 refused, n %llu", (unsigned long long)n);
    for (int z = 0; n && z < 6; z++) {                               /* a changed byte, a piece cut out of the middle, the end cut off */
        const uint64_t at = rnd() % n, cut = rnd() % 5; uint8_t *q = in_ - n; uint64_t m = n;
        memcpy(q, t, n);
        if (z < 3) { static const uint8_t odd[12] = {0x80, 0xBF, 0xC0, 0xC1, 0xC2, 0xE0, 0xED, 0xF0, 0xF4, 0xF5, 0xFF, 0x41}; q[at] = rnd() & 1 ? odd[rnd() % 12] : (uint8_t)rnd(); if (at + 1 < n && rnd() & 1) q[at + 1] = (uint8_t)(0x80 + rnd() % 64); }
        else if (z < 5) { m = n - (cut < n - at ? cut : n - at); q = in_ - m; memmove(q, t, at); memcpy(q + at, t + at + (n - m), m - at); }
        else { m = n - (cut < n ? cut : n); q = in_ - m; memcpy(q, t, m); }
        OK(c->utf8(q, m) == k->utf8(q, m), "UTF-8 judged differently, n %llu", (unsigned long long)m);
    }
}
static void t_utf8_all(const VKernels *c, const VKernels *k) {       /* all beginnings of two bytes, and of three and four where it matters, at several places */
    uint8_t *p = in_ - 40; uint64_t bad = 0, n = 0;
    for (int at = 0; at < 36; at += 7) for (uint32_t v = 0; v < 65536; v++) for (int z = 0; z < 4; z++) {
        static const uint8_t more[4][2] = {{0x41, 0x41}, {0x80, 0x41}, {0x80, 0x80}, {0xBF, 0xBF}};
        memset(p, 0x41, 40); p[at] = (uint8_t)(v >> 8); p[at + 1] = (uint8_t)v; p[at + 2] = more[z][0]; p[at + 3] = more[z][1];
        bad += c->utf8(p, 40) != k->utf8(p, 40); n++;
    }
    checks += n - 1; OK(!bad, "%llu of all beginnings judged differently", (unsigned long long)bad);
}

/* ---- the threads: every piece once, jobs inside jobs, many callers at the same time, never more threads than the outer job may use */
typedef struct { uint8_t *seen; int depth; uint64_t *in, *top; uint64_t *sum; } Deep;
static void deep_piece(uint64_t k, void *p) {
    Deep *d = (Deep *)p;
    if (d->seen && ++d->seen[k] != 1) v9_atomic_fetch_add_u64(d->sum, 1ull << 40);
    if (d->depth) { Deep e = *d; e.depth--; e.seen = NULL; w5_map(5, 7, deep_piece, &e); return; }
    const uint64_t now_in = v9_atomic_fetch_add_u64(d->in, 1) + 1;
    for (uint64_t t = v9_atomic_load_u64(d->top); now_in > t && !__atomic_compare_exchange_n(d->top, &t, now_in, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);) {}      /* the largest */
    volatile uint64_t x = k; for (int q = 0; q < 300; q++) x = x * 7 + 1;
    v9_atomic_fetch_add_u64(d->in, (uint64_t)-1);
    v9_atomic_fetch_add_u64(d->sum, 1);
}
static uint64_t pool_bad;
static void *pool_caller(void *p) {
    const uint64_t me = (uint64_t)(uintptr_t)p;
    for (uint64_t r = 0; r < 150; r++) {
        uint8_t seen[200] = {0}; uint64_t in = 0, top = 0, sum = 0; const uint64_t n = (me * 31 + r * 7) % 200; const int deep = (int)((me + r) % 3), t = 1 + (int)((me + r) % 9);
        Deep d = {seen, deep, &in, &top, &sum};
        w5_map(t, n, deep_piece, &d);
        uint64_t want = n; for (int q = 0; q < deep; q++) want *= 7;
        int ok = sum == want && !in; for (uint64_t k = 0; k < n; k++) ok &= seen[k] == 1;
        if (!ok) v9_atomic_fetch_add_u64(&pool_bad, 1);
    }
    return NULL;
}
static void hand_part(void *p, uint32_t k, int me) { uint64_t (*own)[2] = (uint64_t (*)[2])p; own[me][0] += k; own[me][1]++; }      /* no lock: a hand is never used twice at a time */
static int let_seen[64]; static void let_piece(uint64_t k, void *p) { (void)p; let_seen[k] = threads_for(0); }
static void later_piece(void *p) { w5_map(threads_for(0), 50, deep_piece, p); }
/* two pieces that wait for each other, at most 20 s: they only meet when a second thread really helps */
static void meet_piece(uint64_t k, void *p) {
    (void)k; uint64_t *in = (uint64_t *)p; v9_atomic_fetch_add_u64(in, 1);
    for (int q = 0; q < 20000 && v9_atomic_load_u64(in) < 2; q++) { const struct timespec ms = {0, 1000000}; nanosleep(&ms, NULL); }
    if (v9_atomic_load_u64(in) >= 2) v9_atomic_fetch_add_u64(&in[1], 1);
}
static void meet_later(void *p) { w5_map(threads_for(0), 2, meet_piece, p); }
static void t_pool(void) {
    pthread_t t[6]; int up = 0;
    for (; up < 6; up++) if (pthread_create(&t[up], NULL, pool_caller, (void *)(uintptr_t)(up + 1))) break;
    pool_caller(NULL);
    for (int k = 0; k < up; k++) pthread_join(t[k], NULL);
    checks += 1050; OK(!pool_bad, "%llu jobs with a piece missing or done twice", (unsigned long long)pool_bad);
    for (int r = 0; r < 200; r++) { uint64_t own[8][2] = {{0}}, a = 0, b = 0; spread_work(8, 500, hand_part, own); for (int k = 0; k < 8; k++) { a += own[k][0]; b += own[k][1]; } OK(a == 500 * 499 / 2 && b == 500, "parts by hand"); }
    uint64_t in = 0, top = 0, sum = 0; Deep d = {NULL, 2, &in, &top, &sum};
    w5_map(3, 40, deep_piece, &d); OK(sum == 40 * 49 && top <= 3, "3 threads became %llu", (unsigned long long)top);
    const int was = threads_let(3); w5_map(4, 64, let_piece, NULL); threads_let(was);
    int same = 1; for (int k = 0; k < 64; k++) same &= let_seen[k] == 3;
    OK(same, "a limit does not reach the helpers");
    OK(threads_for(5) == 5 && threads_for(1000) == THREADS_MOST, "the number of the call");
    v9_set_thread_limit(2); OK(threads_for(0) == 2, "v9_set_thread_limit"); v9_set_thread_limit(0);
    for (int r = 0; r < 400; r++) {                                  /* work that goes on while its owner does something else, and what is inside it */
        uint64_t x[3] = {0}, y[3] = {0}, z[3] = {0}, own = 0; Deep w[3]; Later *l[3]; const int n = 1 + r % 3, t = 1 + r % 5;
        for (int k = 0; k < n; k++) { w[k] = (Deep){NULL, 1, &x[k], &y[k], &z[k]}; l[k] = later_begin(t, later_piece, &w[k]); }
        if (r % 4 == 1) sched_yield();
        if (r % 4 == 2) { const struct timespec z200 = {0, 200000}; nanosleep(&z200, NULL); }
        if (r % 4 == 3) { uint64_t p = 0, q = 0; Deep d2 = {NULL, 1, &p, &q, &own}; w5_map(3, 50, deep_piece, &d2); OK(own == 350, "a job beside work for later"); }
        for (int k = 0; k < n; k++) OK(later_end(l[k]) == 1 && z[k] == 350 && y[k] <= (uint64_t)t, "work for later: %llu, on %llu of %d threads", (unsigned long long)z[k], (unsigned long long)y[k], t);
    }
    for (int r = 0; r < 4; r++) {                                    /* work for later gets helpers, whoever does it */
        uint64_t met[2] = {0}; Later *l = later_begin(4, meet_later, met);
        if (r % 2) { const struct timespec z2 = {0, 2000000}; nanosleep(&z2, NULL); }
        OK(later_end(l) == 1 && met[1] == 2, "nobody helps with work for later (round %d)", r);
    }
#ifndef _WIN32
    for (int r = 0; r < 20; r++) {                                   /* a child has no threads of its parent and starts its own */
        const pid_t c = fork();
        if (!c) { uint64_t x = 0, y = 0, z = 0; Deep e = {NULL, 1, &x, &y, &z}; w5_map(4, 50, deep_piece, &e); _exit(z == 350 ? 0 : 1); }
        int st = 1; waitpid(c, &st, 0); OK(c > 0 && !st, "a job after fork");
        uint64_t x = 0, y = 0, z = 0; Deep e = {NULL, 1, &x, &y, &z}; w5_map(4, 50, deep_piece, &e); OK(z == 350, "a job in the parent after fork");
    }
#endif
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static void bench(const VKernels *k) {
    enum { N = 32768 };
    static uint8_t in[N * 8 + 64], o[N * 8 + 128]; static uint64_t rows[N + 8]; const uint8_t *pl[8]; volatile uint64_t keep = 0; (void)keep;
    printf("-- %s, %d values in cache, GB/s of numbers\n", k->name, N);
/* some clocks count whole microseconds only: a call is repeated until it takes 50 of them */
#define T(what, bytes, call) do { \
    double best = 1e9; int many = 1; \
    for (int r = 0; r < 100; r++) { \
        const double t = now(); for (int q_ = 0; q_ < many; q_++) { call; } const double e = now() - t; \
        if (e < 50e-6 && many < 1 << 20) { many *= 2; r = -1; best = 1e9; continue; } \
        if (e / many < best) best = e / many; \
    } \
    printf("  %-22s %6.1f\n", what, (double)(bytes) / best / 1e9); } while (0)
    char nm[40];
    fill(in, sizeof in);
    for (int q = 0; q < 8; q++) pl[q] = in + q * N;
    for (unsigned w = 2; w <= 8; w *= 2) { snprintf(nm, sizeof nm, "planes %u", w); T(nm, N * w, k->planes(o, pl, 0, N, w)); }
    T("planes 8, 4 same", N * 8, k->planes(o, pl, 0xF0, N, 8));
    for (unsigned w = 1; w <= 8; w *= 2) for (unsigned b = w == 1 ? 3 : 7; b <= 8 * w && b < 64; b = b * 2 + 5) { snprintf(nm, sizeof nm, "bits %u to u%u", b, 8 * w); T(nm, N * w, k->bits(o, in, N, b, w)); }
    for (unsigned w = 1; w <= 8; w *= 2) for (unsigned d = 1; d <= w; d *= 2) { snprintf(nm, sizeof nm, "sums u%u to u%u", 8 * d, 8 * w); T(nm, N * w, k->sums(o, in, N, 5, w, d, 1)); }
    for (unsigned w = 1; w <= 8; w *= 2) {
        uint64_t a, b;
        snprintf(nm, sizeof nm, "add %u", w); T(nm, N * w, k->add(o, in, N, w, 77)); T("  patch by 1 byte", N * w, k->patch(o, in, in + 5, N, w, 1, 9)); T("  minmax", N * w, k->minmax(in, N, w, 1, &a, &b); keep += a); T("  deltas", N * w, keep += k->deltas(o, in, N, w, 1));
        T("  turns", N * w, keep += k->turns(in, N, w)); T("  nonzero", N * w, keep += k->nonzero(in, N, w)); if (w > 1) T("  pick", N, k->pick(o, in, N, w)); T("  resize to 1", N * w, k->resize(o, 1, in, N, w)); T("  pack 7 bits", N * w, k->pack(o, in, N, 7, w));
    }
    { uint32_t cn[256] = {0}; T("count", N, k->count(cn, in, N)); double a, b; for (int i = 0; i < N; i++) { const double v = 1 + (double)(rnd() % 100); memcpy(in + 8 * i, &v, 8); } T("minmaxf 8", 8 * N, k->minmaxf(in, N, 8, &a, &b); keep += (uint64_t)a); fill(in, sizeof in); }
    for (int pc = 1; pc <= 50; pc *= 7) {
        for (int i = 0; i < N; i++) in[i] = (uint8_t)(rnd() % 100);
        snprintf(nm, sizeof nm, "range8 %d%%", pc); T(nm, N, keep += k->range8(rows, in, N, 0, 0, (uint8_t)(pc - 1)));
        T("  mark8", N, keep += k->mark(rows, in, N, 0, 1, o, 100));
        for (int i = 0; i < N; i++) { const uint32_t v = (uint32_t)(rnd() % 100); memcpy(in + 4 * i, &v, 4); }
        T("  range32", 4 * N, keep += k->range32(rows, in, N, 0, 0, (uint32_t)(pc - 1)));
        for (int i = 0; i < N; i++) { const double v = (double)(rnd() % 100); memcpy(in + 8 * i, &v, 8); }
        T("  rangef8", 8 * N, keep += k->rangef8(rows, in, N, 0, 0, pc - 1));
        for (int i = 0; i < N; i++) { const uint64_t v = rnd() % 100; memcpy(in + 8 * i, &v, 8); }
        T("  range64", 8 * N, keep += k->range64(rows, in, N, 0, 0, (uint64_t)(pc - 1)));
    }
    for (int i = 0; i < 8 * N; i++) in[i] = (uint8_t)(32 + rnd() % 90);
    T("breaks", 8 * N, keep += k->breaks(in, 8 * N - 1)); T("pair", 8 * N, keep += k->pair(in, 8 * N - 9, 1, 2, 8));
    T("utf8, ASCII", 8 * N, keep += (uint64_t)k->utf8(in, 8 * N));
    for (int i = 0; i < N; i++) { const int64_t v = (int64_t)(rnd() % 2000000); memcpy(in + 8 * i, &v, 8); }
    T("scale to f8", 8 * N, k->scale(o, in, N, 100, 8)); T("scale to f4", 4 * N, k->scale(o, in, N, 100, 4));
    for (int i = 0; i < N; i++) { const double v = (double)(rnd() % 2000000) / 100; const float f = (float)v; memcpy(in + 8 * i, &v, 8); memcpy(o + 4 * i, &f, 4); }
    { static uint8_t to[8 * N]; T("unscale f8", 8 * N, keep += k->unscale(to, in, N, 100, 8)); T("unscale f4", 4 * N, keep += k->unscale(to, o, N, 100, 4)); }
    for (int i = 0; i < N; i++) o[i] = (uint8_t)(1 + rnd() % 23);
    { static uint8_t to[8 * 24 * 2048]; const uint64_t sum = k->total(o, 2048, 1); for (unsigned w = 1; w <= 8; w *= 2) { snprintf(nm, sizeof nm, "runs of 12, %u", w); T(nm, sum * w, k->runs(to, to + sum * w, in, o, 2048, w, 1)); } T("total", N, keep += k->total(o, N, 1)); }
    { static uint64_t e[N + 1]; T("ends", 8 * N, keep += (uint64_t)k->ends(e, N, 0, 0)); }
    fill(in, sizeof in); for (unsigned w = 1; w <= 2; w++) for (int m = 3; m <= 4; m++) { if (k->pixels(in, 800, N, m, 3, 768, w) == 800) continue; snprintf(nm, sizeof nm, "pixels %u, mode %d", w, m); T(nm, N * w, keep += k->pixels(in, 800, N, m, 3, 768, w)); }
    { uint8_t pr[256]; for (unsigned i = 0; i < 256; i++) pr[i] = times2((uint8_t)i, 77); T("correct", N, k->correct(o, in, pr, N)); }
    {
        static double d[64], y[4096], x[4096], rows_[64 * 64]; static float few[64 * 64]; static int32_t q[64], z[64]; static int16_t pairs[2 * 256 * 512], c[256], in8[64], across[64]; static int32_t out[512];
        for (int i = 0; i < 4096; i++) { rows_[i] = few[i] = (float)(rnd() % 2000) / 1000 - 1; x[i] = (double)i / 4096; y[i] = 0; }
        for (int i = 0; i < 64; i++) { d[i] = (double)(rnd() % 2000) / 1000 - 1; q[i] = i < 20 ? (int)(rnd() % 200) - 100 : 0; in8[i] = across[i] = (int16_t)((int)(rnd() % 8000) - 4000); }
        for (int i = 0; i < 2 * 256 * 512; i++) pairs[i] = (int16_t)((int)(rnd() % 1400) - 700);
        for (int i = 0; i < 256; i++) c[i] = i % 4 ? 0 : (int16_t)(rnd() % 4000);
        static uint8_t mask[64]; memset(mask, 1, sizeof mask);
        double e, f = 0;
        T("dots, 64 rows of 64", 8 * 4096, k->dots(y, d, rows_, 64, 64)); T("nearest, 64 rows of 64", 4 * 4096, (e = 1e300, keep += k->nearest(d, mask, few, 64, 64, 1, &e, &f))); T("axpy", 8 * 4096, k->axpy(y, x, 1e-9, 4096));
        T("wave 8 x 8", 100 * 4 * 64, for (int i = 0; i < 100; i++) keep += (uint64_t)k->wave(z, q, in8, across, 8, 4)); T("steps", 100 * 8 * 512, for (int i = 0; i < 100; i++) k->steps(out, x, 512, 3)); T("dot2, 48", 100 * 4 * 48, for (int i = 0; i < 100; i++) { k->dot2(few, few + 64, few + 128, few + 192, 48); keep += few[0] > 0; });
        T("mix, sound of 256", 10 * 4 * 512, for (int i = 0; i < 10; i++) k->mix(out, pairs, c, 256, 512));
        T("samples to 1", 4 * N, k->samples(o, (const int32_t *)(const void *)in, N, 1, 0)); T("samples to 2", 4 * N, k->samples(o, (const int32_t *)(const void *)in, N, 2, 1));
        static int32_t s1[4096 * 3]; memcpy(s1, in, sizeof s1); for (int i = 0; i < 3 * 4096; i++) s1[i] %= 1000; T("colors", sizeof s1, k->colors(s1, 4096)); T("overlap", 2048, k->overlap(out, s1, s1 + 512, s1 + 1024, s1 + 1536, 512));
    }
    uint64_t n = 0; while (n < 8 * N) n += letter(in + n, rnd() % 4 ? 97 : 0x4E00 + (uint32_t)(rnd() % 2000));
    T("utf8, mixed", n, keep += (uint64_t)k->utf8(in, n));
}

int main(int argc, char **argv) {
    static const char *names[6] = {"plain", "sse2", "avx2", "avx512", "neon", "rvv"};
    const VKernels *c = vk_named("plain");
    if (argc > 1 && !strcmp(argv[1], "bench")) { for (int q = 0; q < 6; q++) if (vk_named(names[q])) bench(vk_named(names[q])); return 0; }
    const uint64_t rounds = argc > 1 ? strtoull(argv[1], NULL, 10) : 4000;
    if (argc > 2) seed = strtoull(argv[2], NULL, 10) * 2 + 1;
    in_ = fence(); in2 = fence(); a_ = fence(); b_ = fence();
    t_pool();
    OK(!vk_named("nothing"), "a version that does not exist");
    for (int q = 0; q < 6; q++) {
        const VKernels *k = vk_named(names[q]);
        if (!k) continue;
        const uint64_t was = checks;
        for (uint64_t r = 0; r < rounds; r++) { t_range(c, k); t_range(c, k); t_planes(c, k); t_radix(c, k); t_radix(c, k); t_sums(c, k); t_texts(c, k); t_ends(c, k); t_scale(c, k); t_unscale(c, k); t_runs(c, k); t_waves(c, k); t_fractions(c, k); t_correct(c, k); t_pixels(k); t_loops(c, k); t_utf8(c, k); }
        for (unsigned w = 1; w <= 8; w *= 2) for (unsigned b = 1; b <= 8 * w; b++) for (uint64_t r = 0; r < 2 + rounds / 200; r++) t_bits(c, k, b, w);
        t_utf8_all(c, k);
        printf("  %-6s %llu checks%s\n", names[q], (unsigned long long)(checks - was), k == vk() ? ", used on this processor" : "");
    }
    printf("kernels: %llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
