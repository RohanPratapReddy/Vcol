/* libFuzzer harness for the VCL9 reader: any byte string must be rejected or handled without a crash, leak or sanitizer report.
 * Build: make fuzz9 (clang). Checksums are skipped in this build only. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../vcol9_read.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    uint8_t *copy = (uint8_t *)malloc(size ? size : 1);      /* exact-size heap copy so over-reads are caught */
    if (!copy) return 0;
    memcpy(copy, data, size);
    char err[256];
    V9File *f = v9_open_buf(copy, size, 0, err, sizeof err);
    if (f) {
        v9_set_limit(f, 1u << 24);
        (void)v9_verify(f, err, sizeof err);
        uint32_t nc = v9_ncols(f);
        for (uint32_t c = 0; c < nc && c < 64; c++) {
            uint64_t need = v9_nrows(f) * (uint64_t)v9_col_itemsize(f, c);
            if (need <= (1u << 24)) {
                void *out = malloc(need ? need : 1);
                if (out) { (void)v9_read_column(f, c, out, need, err, sizeof err); free(out); }
            }
            V9Pred p = {c, 0, 0, 0};
            for (int k = 0; k < 2; k++) {
                p.i = k ? 1 : 0; p.is_float = (c & 1); p.d = k;
                uint64_t *rows = NULL, cnt = 0;
                if (v9_fetch(f, &p, 1, &rows, &cnt, err, sizeof err) == 0) v9_free(rows);
            }
        }
        v9_close(f);
    }
    free(copy);
    return 0;
}
