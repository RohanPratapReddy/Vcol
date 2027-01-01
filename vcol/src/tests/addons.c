/* addons.c: the kernels for add-ons (utils/addons/kernels.c). Every version has to give the same bytes as plain C, at every length and address, and plain C the colours of the standards.
 * With "speed": how long they take. The port itself is tested by addons.py */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../backend/vcol.h"
const char *sys_env(const char *name);
const char *sys_env(const char *name) { const char *s = getenv(name); return s && *s ? s : NULL; }      /* only the kernels are in here, not utils/sys: the environment alone, no settings.json */
#include "../backend/kernels/kernel.c"
#include "../backend/utils/addons/addons.h"
#include "../backend/utils/addons/kernels.c"
static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static int bad;
static void same(const char *what, const void *a, const void *b, size_t n, uint64_t len) { if (memcmp(a, b, n) && bad++ < 10) printf("FAILED %s, %llu numbers\n", what, (unsigned long long)len); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static double clip(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

int main(int argc, char **argv) {
    (void)later_begin; (void)later_end;                              /* of kernel.c, for other tests */
    const AdKernels *K = ad_kernels(), plain = {"plain", colour_c, widen_c, narrow_c, floats_c};
    enum { N = 400 };
    static uint8_t in[N * 16 + 64], a[N * 32 + 64], b[N * 32 + 64], y[N * 2 + 8], u[N * 2 + 8], v[N * 2 + 8];
    printf("version: %s\n", K->name);
    for (int round = 0; round < 3; round++) for (uint64_t n = 0; n <= 130; n++) for (unsigned off = 0; off < 3; off++) {      /* round 1: only extreme bytes */
        for (size_t k = 0; k < sizeof in; k++) in[k] = round == 1 ? (rnd() & 1 ? 255 : 0) : (uint8_t)rnd();
        for (size_t k = 0; k < sizeof y; k++) { y[k] = in[k]; u[k] = in[k + 1000]; v[k] = in[k + 2000]; }
        for (uint32_t matrix = 1; matrix <= 3; matrix++) for (int full = 0; full < 2; full++) for (uint32_t depth = 8; depth <= 12; depth += 2) for (int across = 0; across < 2; across++) {
            const AdColour k = ad_colour(matrix, full, depth); const unsigned each = depth > 8 ? 2 : 1;
            memset(a, 7, sizeof a); memset(b, 7, sizeof b); K->colour(a + off, y + off, u + off, v + off, n, each, across, &k); plain.colour(b + off, y + off, u + off, v + off, n, each, across, &k); same("colour", a, b, sizeof a, n);
        }
        for (unsigned each = 1; each <= 2; each++) { memset(a, 7, sizeof a); memset(b, 7, sizeof b); K->widen((double *)(void *)a, in + off, n, each); plain.widen((double *)(void *)b, in + off, n, each); same("widen", a, b, sizeof a, n); }
        double x[N]; for (int k = 0; k < N; k++) x[k] = k % 7 == 3 ? NAN : k % 11 == 5 ? INFINITY : k % 13 == 6 ? -INFINITY : ((double)(rnd() % 100000) - 20000) / 150;
        memset(a, 7, sizeof a); memset(b, 7, sizeof b); K->narrow(a + off, x, n, 1.0); plain.narrow(b + off, x, n, 1.0); same("narrow", a, b, sizeof a, n);
        for (int kind = 0; kind < 3; kind++) { memset(a, 7, sizeof a); memset(b, 7, sizeof b); K->samples((float *)(void *)a, in + off, n, kind ? 32 : 16, kind == 2); plain.samples((float *)(void *)b, in + off, n, kind ? 32 : 16, kind == 2); same("samples", a, b, sizeof a, n); }
    }
    /* against the formula with fractions */
    double worst8 = 0, worst16 = 0;
    for (uint32_t matrix = 1; matrix <= 3; matrix++) for (int full = 0; full < 2; full++) for (uint32_t depth = 8; depth <= 12; depth += 2) for (int t = 0; t < 20000; t++) {
        const AdColour k = ad_colour(matrix, full, depth); const unsigned each = depth > 8 ? 2 : 1; const uint32_t top = (1u << depth) - 1; const double s = 1 << (depth - 8), kr = matrix == 1 ? 0.299 : matrix == 2 ? 0.2126 : 0.2627, kb = matrix == 1 ? 0.114 : matrix == 2 ? 0.0722 : 0.0593;
        const uint16_t p[3] = {(uint16_t)(rnd() & top), (uint16_t)(rnd() & top), (uint16_t)(rnd() & top)}; uint8_t q[3][2], o[6];
        for (int j = 0; j < 3; j++) { q[j][0] = (uint8_t)p[j]; q[j][1] = (uint8_t)(p[j] >> 8); }
        colour_c(o, q[0], q[1], q[2], 1, each, 0, &k);
        const double l = full ? p[0] / (double)top : (p[0] - 16 * s) / (219 * s), cb = (p[1] - 128 * s) / (full ? top : 224 * s), cr = (p[2] - 128 * s) / (full ? top : 224 * s), r = l + 2 * (1 - kr) * cr, bl = l + 2 * (1 - kb) * cb, g = (l - kr * r - kb * bl) / (1 - kr - kb), z[3] = {r, g, bl};
        for (int j = 0; j < 3; j++) { const double most = each == 1 ? 255 : 65535, got = each == 1 ? o[j] : o[2 * j] | o[2 * j + 1] << 8, d = fabs(got - clip(z[j]) * most); if (each == 1) worst8 = fmax(worst8, d); else worst16 = fmax(worst16, d); }
    }
    printf("largest difference to the formula: %.3f of 255, %.3f of 65535\n", worst8, worst16);
    if (worst8 > 0.51 || worst16 > 3) bad++;
    /* whole pictures: with 1 and with 8 threads the same, and the sizes of odd ones */
    for (uint32_t w = 1; w < 4000; w = w * 3 + 1) for (uint32_t h = 1; h < 300; h = h * 4 + 1) for (uint32_t planes = 0; planes < 8; planes++) {
        if (planes && !(planes & 1)) continue;
        const uint64_t cw = planes & 2 ? (w + 1) / 2 : w, ch = planes & 4 ? (h + 1) / 2 : h, len = planes ? (uint64_t)w * h + 2 * cw * ch : (uint64_t)w * h * 3; uint8_t *d = malloc(len); double *o1 = malloc((size_t)w * h * 24), *o8 = malloc((size_t)w * h * 24);
        for (uint64_t k = 0; k < len; k++) d[k] = (uint8_t)rnd();
        VcolAddonAnswer q = {.kind = 1, .width = w, .height = h, .channels = 3, .bits = 8, .planes = planes, .matrix = 2, .data = d, .len = len};
        if (ad_picture(&q, o1, 1) || ad_picture(&q, o8, 8)) bad++;
        same("picture", o1, o8, (size_t)w * h * 24, w); q.len--; if (!ad_picture(&q, o1, 1)) bad++;
        free(d); free(o1); free(o8);
    }
    /* numbers to red, green, blue: grey three times, opacity left out; more places than one stripe has */
    for (uint32_t ch = 1; ch <= 4; ch++) for (uint64_t n = 1; n < 200000; n = n * 5 + 2) {
        double *x = malloc((size_t)n * ch * 8); uint8_t *o1 = malloc((size_t)n * 3), *o8 = malloc((size_t)n * 3); int wrong = 0;
        for (uint64_t k = 0; k < n * ch; k++) x[k] = (double)(rnd() % 65536);
        ad_rgb(x, n, ch, 255.0 / 65535, o1, 1); ad_rgb(x, n, ch, 255.0 / 65535, o8, 8); same("rgb", o1, o8, (size_t)n * 3, n);
        for (uint64_t k = 0; k < n; k++) for (uint32_t z = 0; z < 3; z++) if (fabs(o1[3 * k + z] - x[k * ch + (ch < 3 ? 0 : z)] * 255 / 65535) > 0.5001) wrong = 1;
        if (wrong) { printf("FAILED rgb, %u numbers for each place\n", ch); bad++; }
        free(x); free(o1); free(o8);
    }
    if (argc > 1 && !strcmp(argv[1], "speed")) {
        const uint32_t w = 3840, h = 2160; const uint64_t len = (uint64_t)w * h * 3 / 2; uint8_t *d = malloc(len * 2), *line = malloc((size_t)w * 6); double *o = calloc((size_t)w * h, 24); float *f = malloc(4 << 20); memset(d, 90, len * 2);
        for (int each = 1; each <= 2; each++) { const AdColour k = ad_colour(2, 0, each == 1 ? 8 : 10); double best[2] = {1e9, 1e9};
            for (int r = 0; r < 14; r++) { const AdKernels *J = r & 1 ? K : &plain; const double t = now(); for (uint32_t z = 0; z < h; z++) J->colour(line, d + (size_t)z * w * (size_t)each, d, d + w, w, (unsigned)each, 1, &k); best[r & 1] = fmin(best[r & 1], now() - t); }
            printf("colour 4K, %d bits: plain %.2f ms, %s %.2f ms\n", each == 1 ? 8 : 10, best[0] * 1e3, K->name, best[1] * 1e3); }
        { double best[2] = {1e9, 1e9}; for (int r = 0; r < 20; r++) { const AdKernels *J = r & 1 ? K : &plain; const double t = now(); for (int z = 0; z < 20; z++) J->samples(f, d, 1 << 20, 16, 0); best[r & 1] = fmin(best[r & 1], now() - t); } printf("20 M samples: plain %.2f ms, %s %.2f ms\n", best[0] * 1e3, K->name, best[1] * 1e3); }
        { double best[2] = {1e9, 1e9}; for (int r = 0; r < 10; r++) { const AdKernels *J = r & 1 ? K : &plain; const double t = now(); J->narrow(d, o, (uint64_t)w * h, 0.5); best[r & 1] = fmin(best[r & 1], now() - t); } printf("8 M numbers to bytes: plain %.2f ms, %s %.2f ms\n", best[0] * 1e3, K->name, best[1] * 1e3); }
        memset(d, 90, len * 2); const VcolAddonAnswer q = {.kind = 1, .width = w, .height = h, .channels = 3, .bits = 8, .planes = 7, .matrix = 2, .data = d, .len = len};
        for (int t = 1; t <= 8; t *= 2) { double best = 1e9; for (int r = 0; r < 8; r++) { const double s = now(); if (ad_picture(&q, o, t)) bad++; best = fmin(best, now() - s); } printf("whole 4K picture into numbers, %d threads: %.2f ms\n", t, best * 1e3); }
        free(d); free(line); free(o); free(f);
    }
    printf(bad ? "%d FAILED\n" : "all right\n", bad);
    return bad != 0;
}
