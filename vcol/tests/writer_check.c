/* Round-trip test of native/vcol9_write.c, built with ASan / TSan:  writer_check WORKDIR
 * Writes columns of every dtype and shape (constant, few distinct, many distinct, ascending, noisy, floats with -0.0 and NaN) with
 * several thread counts and both zstd and raw blocks, reopens each file with the C reader, verifies it and compares every value. */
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

static const int ISZ[11] = {0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8};

/* pattern: 0 constant, 1 few distinct, 2 many distinct, 3 ascending, 4 random walk, 5 random full width */
static void fill(int dt, int pattern, uint64_t n, uint8_t *p) {
    for (uint64_t i = 0; i < n; i++) {
        uint64_t v;
        switch (pattern) {
        case 0: v = 7; break;
        case 1: v = rnd() % 5 + 3; break;
        case 2: v = rnd() % (n / 2 + 1); break;
        case 3: v = 1000 + i * 3; break;
        case 4: v = i * 7 + (rnd() % 11); break;
        default: v = rnd() >> (dt == 8 ? 1 : 0); break;
        }
        if (dt == 9) { float f = (float)(int64_t)(v % 100000) / 8.0f; if (pattern == 5 && i % 97 == 0) f = -0.0f; if (pattern == 5 && i % 101 == 0) f = NAN; memcpy(p + i * 4, &f, 4); }
        else if (dt == 10) { double f = (double)(int64_t)(v % 1000000) / 16.0; if (pattern == 5 && i % 97 == 0) f = -0.0; if (pattern == 5 && i % 101 == 0) f = NAN; memcpy(p + i * 8, &f, 8); }
        else { memcpy(p + i * (uint64_t)ISZ[dt], &v, (size_t)ISZ[dt]); }
    }
}

static void roundtrip(const char *dir, uint64_t n, int level, int allow, uint32_t threads, int ncols_sel) {
    enum { NP = 6 };
    int ncols = 0;
    static V9WCol cols[10 * NP];
    static char names[10 * NP][32];
    uint8_t *bufs[10 * NP];
    for (int dt = 1; dt <= 10; dt++)
        for (int pat = 0; pat < NP; pat++) {
            if (ncols >= ncols_sel) break;
            bufs[ncols] = malloc(n * (uint64_t)ISZ[dt] + 8);
            fill(dt, pat, n, bufs[ncols]);
            snprintf(names[ncols], sizeof names[ncols], "c%d_p%d", dt, pat);
            cols[ncols] = (V9WCol){names[ncols], (uint32_t)strlen(names[ncols]), dt, bufs[ncols]};
            ncols++;
        }
    char path[1024];
    snprintf(path, sizeof path, "%s/rt.vcol", dir);
    V9WOpts o = {level, level, -1, allow, threads};
    uint64_t size = 0;
    CHECK(v9w_write(path, cols, (uint32_t)ncols, n, NULL, 0, &o, &size, err, sizeof err) == 0);
    V9File *f = v9_open_path(path, 0, err, sizeof err);
    CHECK(f);
    CHECK(v9_nrows(f) == n && v9_ncols(f) == (uint32_t)ncols);
    CHECK(v9_verify(f, err, sizeof err) == 0);
    for (int i = 0; i < ncols; i++) {
        uint64_t bytes = n * (uint64_t)ISZ[cols[i].dtype];
        uint8_t *got = malloc(bytes + 8);
        CHECK(v9_read_column(f, (uint32_t)i, got, bytes, err, sizeof err) == 0);
        if (memcmp(got, cols[i].data, bytes) != 0) { fprintf(stderr, "FAIL column %s differs (n=%llu level=%d threads=%u)\n", names[i], (unsigned long long)n, level, threads); exit(1); }
        free(got);
    }
    v9_close(f);
    for (int i = 0; i < ncols; i++) free(bufs[i]);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: writer_check WORKDIR\n"); return 2; }
    mkdir(argv[1], 0777);
    CHECK(v9w_available());
    static const uint64_t sizes[] = {1, 2, 97, 8191, 65536, 65537, 300000};
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        roundtrip(argv[1], sizes[s], 6, V9W_BSS | V9W_DELTA | V9W_BITS, 4, 60);
        if (sizes[s] <= 65537) {
            roundtrip(argv[1], sizes[s], -1, V9W_BSS | V9W_DELTA | V9W_BITS, 2, 60);      /* zero profile: raw blocks */
            roundtrip(argv[1], sizes[s], 3, 0, 1, 60);                                   /* plain only */
            roundtrip(argv[1], sizes[s], 1, V9W_DELTA | V9W_BITS, 3, 60);
        }
    }
    puts("writer-ok");
    return 0;
}
