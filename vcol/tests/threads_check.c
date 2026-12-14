/* Race / memory check for the multi-threaded paths of the C reader. Usage: threads_check FILE.vcol ...  (at least one file; a file with
 * several blocks per column and several text columns exercises the most). Checks, against single-threaded results:
 *   v9_read_columns with 1..6 threads, v9_fetch (parallel block scan) for one value of every integer column, v9_text_tables.
 * Build: make tsan9 (clang -fsanitize=thread) or make asan9. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../native/vcol9_read.h"

static int64_t int_at(const uint8_t *p, int dtype) {
    switch (dtype) {
    case 1: return (int8_t)p[0];
    case 2: { int16_t v; memcpy(&v, p, 2); return v; }
    case 3: { int32_t v; memcpy(&v, p, 4); return v; }
    case 4: { int64_t v; memcpy(&v, p, 8); return v; }
    case 5: return p[0];
    case 6: { uint16_t v; memcpy(&v, p, 2); return v; }
    case 7: { uint32_t v; memcpy(&v, p, 4); return v; }
    default: { int64_t v; memcpy(&v, p, 8); return v; }
    }
}

int main(int argc, char **argv) {
    char err[256];
    if (argc < 2) { fprintf(stderr, "usage: threads_check FILE.vcol ...\n"); return 2; }
    for (int a = 1; a < argc; a++) {
        V9File *f = v9_open_path(argv[a], 0, err, sizeof err);
        if (!f) { fprintf(stderr, "%s: %s\n", argv[a], err); return 1; }
        uint32_t nc = v9_ncols(f);
        uint64_t n = v9_nrows(f);
        uint32_t *cols = malloc(nc * sizeof *cols);
        void **outs = malloc(nc * sizeof *outs), **ref = malloc(nc * sizeof *ref);
        for (uint32_t c = 0; c < nc; c++) {
            cols[c] = c;
            outs[c] = malloc(n * v9_col_itemsize(f, c)); ref[c] = malloc(n * v9_col_itemsize(f, c));
            if (v9_read_column(f, c, ref[c], n * v9_col_itemsize(f, c), err, sizeof err) != 0) { fprintf(stderr, "%s\n", err); return 1; }
        }
        for (int rep = 0; rep < 20; rep++) {
            uint32_t threads = 1 + rep % 6;
            if (v9_read_columns(f, cols, nc, outs, threads, err, sizeof err) != 0) { fprintf(stderr, "%s\n", err); return 1; }
            for (uint32_t c = 0; c < nc; c++)
                if (memcmp(outs[c], ref[c], n * v9_col_itemsize(f, c)) != 0) { fprintf(stderr, "%s: column %u differs (threads=%u)\n", argv[a], c, threads); return 1; }
        }
        /* fetch: one value taken from the middle of every integer column; the rows must equal a brute-force scan */
        unsigned fetches = 0;
        for (uint32_t c = 0; c < nc && n; c++) {
            int dt = v9_col_dtype(f, c), isz = v9_col_itemsize(f, c);
            if (dt >= 9) continue;
            int64_t want = int_at((const uint8_t *)ref[c] + (n / 2) * (uint64_t)isz, dt);
            V9Pred pr = {c, 0, want, 0};
            uint64_t *rows = NULL, cnt = 0, k = 0;
            for (int rep = 0; rep < 3; rep++) {
                if (v9_fetch(f, &pr, 1, &rows, &cnt, err, sizeof err) != 0) { fprintf(stderr, "%s: fetch: %s\n", argv[a], err); return 1; }
                k = 0;
                for (uint64_t r = 0; r < n; r++)
                    if (int_at((const uint8_t *)ref[c] + r * (uint64_t)isz, dt) == want) {
                        if (k >= cnt || rows[k] != r) { fprintf(stderr, "%s: fetch on column %u differs at hit %llu\n", argv[a], c, (unsigned long long)k); return 1; }
                        k++;
                    }
                if (k != cnt) { fprintf(stderr, "%s: fetch on column %u found %llu rows, expected %llu\n", argv[a], c, (unsigned long long)cnt, (unsigned long long)k); return 1; }
                v9_free(rows);
            }
            fetches++;
        }
        /* string tables prepared on several threads, then looked up */
        uint32_t *tc = malloc(nc * sizeof *tc), nt = 0;
        for (uint32_t c = 0; c < nc; c++) if (v9_col_kind(f, c) == V9_TEXT) tc[nt++] = c;
        if (nt) {
            if (v9_text_tables(f, tc, nt, 4, err, sizeof err) != 0) { fprintf(stderr, "%s: text tables: %s\n", argv[a], err); return 1; }
            for (uint32_t i = 0; i < nt; i++) {
                const uint8_t *blob; uint64_t len;
                if (v9_text_table(f, tc[i], &blob, &len, err, sizeof err) != 0) { fprintf(stderr, "%s: %s\n", argv[a], err); return 1; }
            }
        }
        printf("%s: %u columns, %llu rows, %u fetches, %u text tables ok\n", argv[a], nc, (unsigned long long)n, fetches, nt);
        free(tc);
        for (uint32_t c = 0; c < nc; c++) { free(outs[c]); free(ref[c]); }
        free(outs); free(ref); free(cols);
        v9_close(f);
    }
    puts("threads-ok");
    return 0;
}
