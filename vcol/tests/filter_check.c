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
    int64_t *q = malloc(N * 8);
    { int64_t v = -1000; for (uint64_t j = 0; j < N; j++) { v += (int64_t)(rnd() % 3 == 0); q[j] = v; } }     /* sorted, long runs of ties across blocks */
    for (uint64_t i = 0; i < N; i += CH) {
        int64_t va[40], vc[30];
        double vf[40];
        for (int k = 0; k < 40; k++) { va[k] = (int64_t)(rnd() % 100000); vf[k] = (double)(rnd() % 2000) / 4.0; }
        for (int k = 0; k < 30; k++) vc[k] = (int64_t)(rnd() % 3000);
        for (uint64_t j = i; j < i + CH && j < N; j++) { a[j] = va[rnd() % 40]; c[j] = vc[rnd() % 30]; f[j] = vf[rnd() % 40]; }
    }
    for (uint64_t j = 0; j < N; j++) { r[j] = (int64_t)(rnd() % 1000000000); s[j] = (int32_t)(rnd() % 40); if (j % 97 == 0) f[j] = -0.0; if (j % 101 == 1) f[j] = 0.0; }
    V9WCol cols[6] = {{"a", 1, 4, a}, {"c", 1, 4, c}, {"f", 1, 10, f}, {"r", 1, 4, r}, {"s", 1, 3, s}, {"q", 1, 4, q}};
    V9WOpts o = {3, 3, -1, V9W_BSS | V9W_DELTA | V9W_BITS, 4};
    uint64_t size = 0;
    CHECK(v9w_write(path, cols, 6, N, NULL, 0, &o, &size, err, sizeof err) == 0);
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
    for (int t = 0; t < 60; t++) {                      /* the sorted column: values present, at both ends, and absent */
        V9Pred p = {5, 0, t == 0 ? q[0] : t == 1 ? q[N - 1] : t == 2 ? -5000 : t == 3 ? q[N - 1] + 1 : q[rnd() % N], 0};
        uint64_t *rows = NULL, cnt = 0, want = 0;
        CHECK(v9_fetch(fh, &p, 1, &rows, &cnt, err, sizeof err) == 0);
        for (uint64_t j = 0; j < N; j++) if (q[j] == p.i) { CHECK(want < cnt && rows[want] == j); want++; }
        CHECK(want == cnt);
        free(rows);
        probes++;
    }
    for (int col = 0; col < 4; col++) {                  /* ranges: random bounds and flags against a plain loop (columns a, c, f and the sorted q) */
        int ci = col == 0 ? 0 : col == 1 ? 1 : col == 2 ? 2 : 5;
        for (int t = 0; t < 80; t++) {
            int64_t v1 = col == 0 ? a[rnd() % N] : col == 1 ? c[rnd() % N] : col == 3 ? q[rnd() % N] : 0, v2 = col == 0 ? a[rnd() % N] : col == 1 ? c[rnd() % N] : col == 3 ? q[rnd() % N] : 0;
            double d1 = f[rnd() % N], d2 = f[rnd() % N];
            if (col == 2 && t % 7 == 0) d1 = -0.0;
            if (col != 2 && v1 > v2) { int64_t x = v1; v1 = v2; v2 = x; }
            if (col == 2 && d1 > d2) { double x = d1; d1 = d2; d2 = x; }
            int op = V9P_RANGE;
            unsigned m = (unsigned)(rnd() % 16);
            if (m & 1) op |= V9P_LO;
            if (m & 2) op |= V9P_HI;
            if (m & 4) op |= V9P_LOX;
            if (m & 8) op |= V9P_HIX;
            if (!(op & (V9P_LO | V9P_HI))) op |= V9P_LO;
            V9Pred p = {(uint32_t)ci, col == 2, v1, d1, op, v2, d2};
            uint64_t *rows = NULL, cnt = 0, want = 0;
            CHECK(v9_fetch(fh, &p, 1, &rows, &cnt, err, sizeof err) == 0);
            for (uint64_t j = 0; j < N; j++) {
                int in;
                if (col == 2) in = (!(op & V9P_LO) || ((op & V9P_LOX) ? f[j] > d1 : f[j] >= d1)) && (!(op & V9P_HI) || ((op & V9P_HIX) ? f[j] < d2 : f[j] <= d2));
                else {
                    int64_t x = col == 0 ? a[j] : col == 1 ? c[j] : q[j];
                    in = (!(op & V9P_LO) || ((op & V9P_LOX) ? x > v1 : x >= v1)) && (!(op & V9P_HI) || ((op & V9P_HIX) ? x < v2 : x <= v2));
                }
                if (in) { CHECK(want < cnt && rows[want] == j); want++; }
            }
            CHECK(want == cnt);
            free(rows);
            probes++;
        }
    }
    for (int t = 0; t < 60; t++) {                      /* counts: equality and ranges on the dictionary columns, from the stored value counts or by scanning */
        int ci = t & 1 ? 0 : 1;
        int64_t v = ci == 0 ? a[rnd() % N] : c[rnd() % N], w = t % 3 == 0 ? v + 1000 : v + (int64_t)(rnd() % 5000);
        V9Pred p = {(uint32_t)ci, 0, v, 0.0, 0, 0, 0.0};
        if (t % 3 == 1) { p.op = V9P_RANGE | V9P_LO | V9P_HI | (t % 2 ? V9P_LOX : 0); p.i2 = w; }
        uint64_t got = 0, want = 0;
        int fastc = 0;
        CHECK(v9_count(fh, &p, 1, &got, &fastc, err, sizeof err) == 0);
        for (uint64_t j = 0; j < N; j++) {
            int64_t x = ci == 0 ? a[j] : c[j];
            int in = p.op ? (((p.op & V9P_LOX) ? x > v : x >= v) && x <= w) : x == v;
            want += in;
        }
        CHECK(got == want);
        probes++;
    }
    { uint32_t kl = 7; CHECK(v9_cluster_key(fh, &kl) == NULL); }
    v9_close(fh);
    free(a); free(c); free(r); free(f); free(s); free(q);
    printf("filter-ok probes=%d size=%llu\n", probes, (unsigned long long)size);
    return 0;
}
