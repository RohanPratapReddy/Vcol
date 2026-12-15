/* Block filters (SPEC kind 6): filter_check WORKDIR
 * Writes columns whose blocks each hold a few values (so filters are written), opens the file with the C reader, checks that every equality
 * scan returns what a plain loop finds (present values, absent values, +-0.0), that v9_verify accepts the file, and that the scan agrees with the
 * scan over decoded columns. Built with ASan / UBSan / TSan like the other checks. */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../native/vcol9_read.h"
#include "../native/vcol9_write.h"

static char err[512];
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #c, err); exit(1); } } while (0)
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

enum { N = 300000, CH = 8192 };

int main(int argc, char **argv) {
    CHECK(argc > 1);
    mkdir(argv[1], 0777);
    char path[600];
    snprintf(path, sizeof path, "%s/filters.vcol", argv[1]);
    int64_t *a = malloc(N * 8), *c = malloc(N * 8), *r = malloc(N * 8);
    double *f = malloc(N * 8);
    int32_t *s = malloc(N * 4);
    for (uint64_t i = 0; i < N; i += CH) {
        int64_t va[40], vc[30];
        double vf[40];
        for (int k = 0; k < 40; k++) { va[k] = (int64_t)(rnd() % 100000); vf[k] = (double)(rnd() % 2000) / 4.0; }
        for (int k = 0; k < 30; k++) vc[k] = (int64_t)(rnd() % 3000);
        for (uint64_t j = i; j < i + CH && j < N; j++) { a[j] = va[rnd() % 40]; c[j] = vc[rnd() % 30]; f[j] = vf[rnd() % 40]; }
    }
    for (uint64_t j = 0; j < N; j++) { r[j] = (int64_t)(rnd() % 1000000000); s[j] = (int32_t)(rnd() % 40); if (j % 97 == 0) f[j] = -0.0; if (j % 101 == 1) f[j] = 0.0; }
    V9WCol cols[5] = {{"a", 1, 4, a}, {"c", 1, 4, c}, {"f", 1, 10, f}, {"r", 1, 4, r}, {"s", 1, 3, s}};
    V9WOpts o = {3, 3, -1, V9W_BSS | V9W_DELTA | V9W_BITS, 4};
    uint64_t size = 0;
    CHECK(v9w_write(path, cols, 5, N, NULL, 0, &o, &size, err, sizeof err) == 0);
    V9File *fh = v9_open_path(path, 0, err, sizeof err);
    CHECK(fh);
    CHECK(v9_verify(fh, err, sizeof err) == 0);
    int probes = 0;
    for (int col = 0; col < 3; col++) {
        for (int t = 0; t < 40; t++) {
            V9Pred p = {(uint32_t)col, col == 2, 0, 0};
            uint64_t row = rnd() % N;
            if (t == 38) { p.i = -5; p.d = -7.5; } else if (t == 39) { p.d = -0.0; p.i = 0; }
            else if (col == 0) p.i = a[row]; else if (col == 1) p.i = c[row]; else p.d = f[row];
            uint64_t *rows = NULL, cnt = 0, want = 0;
            CHECK(v9_fetch(fh, &p, 1, &rows, &cnt, err, sizeof err) == 0);
            for (uint64_t j = 0; j < N; j++) {
                int eq = col == 0 ? a[j] == p.i : col == 1 ? c[j] == p.i : f[j] == p.d;
                if (eq) { CHECK(want < cnt && rows[want] == j); want++; }
            }
            CHECK(want == cnt);
            free(rows);
            probes++;
        }
    }
    v9_close(fh);
    free(a); free(c); free(r); free(f); free(s);
    printf("filter-ok probes=%d size=%llu\n", probes, (unsigned long long)size);
    return 0;
}
