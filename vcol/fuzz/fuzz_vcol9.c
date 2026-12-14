/* libFuzzer harness for the VCL9 reader: any byte string must be rejected or handled without a crash, leak or sanitizer report.
 * Build: make fuzz9 (clang). Checksums are skipped in this build only. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../native/vcol9_read.h"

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
        {   /* take and the parallel multi-column read, under the same size cap */
            uint64_t n = v9_nrows(f), total = 0;
            uint32_t k = nc < 8 ? nc : 8;
            uint32_t cols[8]; void *outs[8]; int ok = k > 0;
            for (uint32_t c = 0; c < k; c++) { cols[c] = c; total += n * (uint64_t)v9_col_itemsize(f, c); outs[c] = NULL; }
            if (total > (1u << 24)) ok = 0;
            for (uint32_t c = 0; ok && c < k; c++) { outs[c] = malloc(n * (uint64_t)v9_col_itemsize(f, c) + 1); if (!outs[c]) ok = 0; }
            if (ok) (void)v9_read_columns(f, cols, k, outs, 2, err, sizeof err);
            for (uint32_t c = 0; c < k; c++) free(outs[c]);
            uint64_t rows[4] = {0, n / 2, n ? n - 1 : 0, n};      /* the last row is out of range on purpose */
            uint8_t tb[64];
            for (uint32_t c = 0; c < nc && c < 8; c++) { (void)v9_take(f, c, rows, 3, tb, 3ull * v9_col_itemsize(f, c), err, sizeof err); (void)v9_take(f, c, rows, 4, tb, 0, err, sizeof err); }
        }
        for (uint32_t c = 0; c < nc && c < 64; c++) {      /* cached string tables and binary search, before and after verify */
            const uint8_t *blob; uint64_t bl; int64_t idx;
            if (v9_text_table(f, c, &blob, &bl, err, sizeof err) == 0 && bl) {
                (void)v9_text_find(f, c, blob + (bl > 4 ? bl - 4 : 0), bl > 4 ? 4 : bl, &idx, err, sizeof err);
                (void)v9_text_find(f, c, (const uint8_t *)"", 0, &idx, err, sizeof err);
            }
            (void)v9_text_find(f, c, (const uint8_t *)"a", 1, &idx, err, sizeof err);
        }
        v9_close(f);
    }
    free(copy);
    return 0;
}
