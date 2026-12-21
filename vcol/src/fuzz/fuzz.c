/* The libFuzzer harnesses of version 5, one per define; checksums are off in these builds (FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION), so that changed bytes
 * reach the decoders.
 *   -DFUZZ_READ   the reader on arbitrary bytes ("KERN" inputs go straight to the decoders for differences)
 *   -DFUZZ_PATCH  the patch store decoder. Input: u8 element code, u8 element size, then a "VPS2" store
 *   -DFUZZ_CROSS  both readers (vcol.c and the independent checker check.c) on the same bytes: they must both refuse, or both give the same
 *                 everything (src/tests/cross.c compares). A disagreement aborts, so the input is kept
 * With -DFUZZ_REPLAY as well (any compiler, no libFuzzer) it is a program that replays files: ./replay FILE... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(FUZZ_CROSS)
#define V5_CROSS_NO_MAIN
#include "../tests/cross.c"
#else
#include "../vcol/vcol.h"
#endif

#if defined(FUZZ_PATCH)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 2) return 0;
    uint32_t es = d[1];
    Vps *s = vps_open(d + 2, n - 2, d[0], es, 1u << 22);
    if (!s) return 0;
    uint64_t shapes[][4] = {{1, 16, 16, 1}, {1, 7, 9, 3}, {2, 40, 33, 1}, {1, 300, 1, 2}};
    for (int k = 0; k < 4; k++) {
        uint64_t *g = shapes[k], bytes = g[0] * g[1] * g[2] * g[3] * es;
        uint8_t *out = (uint8_t *)malloc(bytes);
        if (!out) abort();
        for (uint64_t ref = 0; ref < 4; ref++) vps_read(s, ref, g[0], g[1], g[2], g[3], out);
        free(out);
    }
    vps_close(s);
    return 0;
}

#elif defined(FUZZ_CROSS)
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    Cross x = {"input", 0, 0};
    rnd_state = 88172645463325252ull;
    cross_one(&x, NULL, d, n);
    if (x.bad) abort();
    return 0;
}

#else
/* The decoders for differences alone: a whole file rarely lets a changed byte reach them. "KERN", which, length a, number b (u32 each), a bytes, the rest.
 * Everything is copied to blocks of its exact size, so that a read past an end is seen */
static void kernel(const uint8_t *d, size_t n) {
    uint32_t h[3];
    memcpy(h, d + 4, 12); d += 16; n -= 16;
    if (h[1] > n) return;
    size_t rest = n - h[1], size = h[0] == 0 ? 2 * (size_t)(h[2] & 0xFFFF) : rest;
    uint8_t *a = (uint8_t *)malloc(h[1] + 1u), *b = (uint8_t *)malloc(rest + !rest), *out = (uint8_t *)malloc(size + !size);
    if (a && b && out) {
        memcpy(a, d, h[1]); memcpy(b, d + h[1], rest);
        if (h[0] == 0) {
            V5Sizes t;
            if (!v5o_sizes_open(a, h[1], &t)) {
                (void)v5o_sizes(&t, b, rest, out, h[2] & 0xFFFF);
                v5o_sizes_close(&t);
            }
        } else if (h[0] == 1) (void)v5o_filter(out, b, rest, a, h[1], h[2]);
        else (void)v5o_green(b, rest, h[2]);
    }
    free(a); free(b); free(out);
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char err[256];
    if (n >= 16 && !memcmp(d, "KERN", 4)) { kernel(d, n); return 0; }
    v9_set_default_limit(1 << 22);
    V5File *f = v5_open_buf(d, n, 2 | V5_KNOWS, err, sizeof err);
    if (!f) return 0;
    uint64_t info[8];
    v5_info(f, info);
    volatile uint8_t sum = 0;
    for (uint32_t k = 5; k < 7; k++) { uint64_t len; const uint8_t *p = v5_extra(f, k, &len); for (uint64_t i = 0; i < len; i++) sum ^= p[i]; }
    for (uint32_t i = 0; i < info[1]; i++) {
        V5Col c;
        v5_col(f, i, &c);
        uint64_t at[2] = {c.rows ? c.rows - 1 : 0, 0}, take[2] = {c.rows ? 1 : 0, c.rows > 5 ? 5 : c.rows}, size;
        if (!c.width || c.width > (1 << 20)) continue;
        size = (take[0] + take[1]) * c.width;
        uint8_t *out = (uint8_t *)malloc(size ? size : 1);
        if (out) (void)v5_read(f, i, at, take, 2, out, size, err, sizeof err);
        free(out);
        V5Part p;
        (void)v5_part(f, i, 0, &p, err, sizeof err);
    }
    for (uint32_t i = 0; i < info[1] && i < 64; i++) {            /* every column is tried as text: all of it, and a few rows */
        V5Col c; V5Text t;
        if (v5_col(f, i, &c)) continue;
        for (int k = 0; k < 2; k++) {
            uint64_t from = k ? c.rows / 2 : 0, n = k ? c.rows - from < 3 ? c.rows - from : 3 : c.rows;
            if (n > 1 << 20 || v5_text(f, i, from, n, k, &t, err, sizeof err)) continue;
            uint64_t size = v5_text_size(t.offsets, t.ids, t.valid, t.rows), *o = (uint64_t *)malloc(8 * t.rows + 8);
            uint8_t *d = size <= 1 << 24 ? (uint8_t *)malloc(size + 1) : NULL;
            if (o && d) v5_text_flat(t.offsets, t.data, t.ids, t.valid, t.rows, o, d);
            free(o); free(d); v5_text_free(&t);
        }
    }
    if (info[2] <= 64) (void)v5_verify(f, err, sizeof err);
    v5_close(f);
    return 0;
}
#endif

#if defined(FUZZ_REPLAY)
int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) { perror(argv[i]); return 2; }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
        if (!b || (n > 0 && fread(b, 1, (size_t)n, f) != (size_t)n)) { fclose(f); free(b); return 2; }
        fclose(f);
        LLVMFuzzerTestOneInput(b, (size_t)n);
        free(b);
    }
    return 0;
}
#endif
