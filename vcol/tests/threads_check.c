/* Race / memory check for v9_read_columns: decodes every column of the given files repeatedly with several threads and
 * compares with the single-threaded decoder. Build: make tsan9 (clang -fsanitize=thread). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../native/vcol9_read.h"

int main(int argc, char **argv) {
    char err[256];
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
        for (uint32_t c = 0; c < nc; c++) { free(outs[c]); free(ref[c]); }
        free(outs); free(ref); free(cols);
        v9_close(f);
    }
    puts("threads-ok");
    return 0;
}
