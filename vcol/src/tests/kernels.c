/* Every version of every kernel (src/vcol/kernels) against plain C: the same bytes, at every address, and not one byte read or written further than kernel.h says:
 * the buffers end where memory ends that nobody may touch. kernels [ROUNDS [SEED]], kernels bench */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../vcol/vcol.h"
#include "../vcol/kernels/kernel.c"
#ifndef _WIN32
#include <sys/mman.h>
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
    OK(c->texts(a, ea, off, d, x, w, ok, n) == want && k->texts(b, eb, off, d, x, w, ok, n) == want && !memcmp(a, b, want) && !memcmp(ea, eb, 8 * n) && before_ok(a) && before_ok(b), "texts w %u n %llu", w, (unsigned long long)n);
    for (int z = 0; n && z < 4; z++) { const uint64_t i = rnd() % n, s = i ? ea[i - 1] : 0; uint32_t v = 0; memcpy(&v, x + i * w, w); OK(ok && !ok[i] ? ea[i] == s : ea[i] - s == off[v + 1] - off[v] && !memcmp(a + s, d + off[v], ea[i] - s), "texts plain"); }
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

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }
static void bench(const VKernels *k) {
    enum { N = 32768 };
    static uint8_t in[N * 8 + 64], o[N * 8 + 128]; static uint64_t rows[N + 8]; const uint8_t *pl[8]; volatile uint64_t keep = 0;
    printf("-- %s, %d values in cache, GB/s of numbers\n", k->name, N);
#define T(what, bytes, call) do { double best = 1e9; for (int r = 0; r < 300; r++) { const double t = now(); call; const double e = now() - t; if (e < best) best = e; } printf("  %-22s %6.1f\n", what, (double)(bytes) / best / 1e9); } while (0)
    char nm[40];
    fill(in, sizeof in);
    for (int q = 0; q < 8; q++) pl[q] = in + q * N;
    for (unsigned w = 2; w <= 8; w *= 2) { snprintf(nm, sizeof nm, "planes %u", w); T(nm, N * w, k->planes(o, pl, 0, N, w)); }
    T("planes 8, 4 same", N * 8, k->planes(o, pl, 0xF0, N, 8));
    for (unsigned w = 1; w <= 8; w *= 2) for (unsigned b = w == 1 ? 3 : 7; b <= 8 * w && b < 64; b = b * 2 + 5) { snprintf(nm, sizeof nm, "bits %u to u%u", b, 8 * w); T(nm, N * w, k->bits(o, in, N, b, w)); }
    for (unsigned w = 1; w <= 8; w *= 2) for (unsigned d = 1; d <= w; d *= 2) { snprintf(nm, sizeof nm, "sums u%u to u%u", 8 * d, 8 * w); T(nm, N * w, k->sums(o, in, N, 5, w, d, 1)); }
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
    T("utf8, ASCII", 8 * N, keep += (uint64_t)k->utf8(in, 8 * N));
    { static uint64_t e[N + 1]; T("ends", 8 * N, keep += (uint64_t)k->ends(e, N, 0, 0)); }
    uint64_t n = 0; while (n < 8 * N) n += letter(in + n, rnd() % 4 ? 97 : 0x4E00 + (uint32_t)(rnd() % 2000));
    T("utf8, mixed", n, keep += (uint64_t)k->utf8(in, n));
}

int main(int argc, char **argv) {
    static const char *names[4] = {"plain", "sse2", "avx2", "neon"};
    const VKernels *c = vk_named("plain");
    if (argc > 1 && !strcmp(argv[1], "bench")) { for (int q = 0; q < 4; q++) if (vk_named(names[q])) bench(vk_named(names[q])); return 0; }
    const uint64_t rounds = argc > 1 ? strtoull(argv[1], NULL, 10) : 4000;
    if (argc > 2) seed = strtoull(argv[2], NULL, 10) * 2 + 1;
    in_ = fence(); in2 = fence(); a_ = fence(); b_ = fence();
    OK(!vk_named("nothing"), "a version that does not exist");
    for (int q = 0; q < 4; q++) {
        const VKernels *k = vk_named(names[q]);
        if (!k) continue;
        const uint64_t was = checks;
        for (uint64_t r = 0; r < rounds; r++) { t_range(c, k); t_range(c, k); t_planes(c, k); t_sums(c, k); t_texts(c, k); t_ends(c, k); t_utf8(c, k); }
        for (unsigned w = 1; w <= 8; w *= 2) for (unsigned b = 1; b <= 8 * w; b++) for (uint64_t r = 0; r < 2 + rounds / 200; r++) t_bits(c, k, b, w);
        t_utf8_all(c, k);
        printf("  %-6s %llu checks%s\n", names[q], (unsigned long long)(checks - was), k == vk() ? ", used on this processor" : "");
    }
    printf("kernels: %llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
