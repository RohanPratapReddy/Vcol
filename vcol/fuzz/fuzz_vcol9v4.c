/* libFuzzer harness for the version 4 reader: `make fuzzv4`, then fuzz/fuzz_vcol9v4 <corpus dir>. Checksums are off in this build. */
#include <stdlib.h>
#include <string.h>
#include "../native/vcol9v4.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    char err[256];
    v9_set_default_limit(1 << 22);
    V4File *f = v4_open_buf(d, n, 2, err, sizeof err);
    if (!f) return 0;
    uint64_t rows = v4_nrows(f);
    if (rows <= 1 << 16) {
        uint8_t *valid = (uint8_t *)malloc(rows);
        for (uint32_t i = 0; valid && i < v4_ncols(f); i++) {
            V4Col c;
            v4_col(f, i, &c);
            (void)v4_valid(f, i, valid, err, sizeof err);
            if (c.kind == V4K_ARRAY && !c.ragged) {
                uint64_t one = c.elem == 0x50 || c.elem == 0x40 ? 1 : c.elem == 0x41 || c.elem == 0x51 || c.elem == 0x61 ? 2 : c.elem == 0x62 || c.elem == 0x42 || c.elem == 0x52 ? 4 : 8;
                for (uint32_t k = 0; k < c.rank; k++) one *= c.shape[k];
                uint64_t take = rows > 3 ? 3 : rows, got;
                uint8_t *out = take * one <= (1 << 22) ? (uint8_t *)malloc(take * one) : NULL;
                if (out) (void)v4_read_rows(f, i, rows - take, take, out, take * one, &got, err, sizeof err);
                free(out);
            } else if (c.kind == V4K_ARRAY) {                  /* varying shape: ask for the size first */
                uint64_t size, sh[8];
                (void)v4_shape(f, i, rows - 1, sh, err, sizeof err);
                if (!v4_read_rows(f, i, 0, rows, NULL, 0, &size, err, sizeof err) && size <= (1 << 22)) {
                    uint8_t *out = (uint8_t *)malloc(size ? size : 1);
                    if (out) (void)v4_read_rows(f, i, 0, rows, out, size, &size, err, sizeof err);
                    free(out);
                }
            } else if (c.kind == V4K_BLOB) {
                const uint8_t *blob; uint64_t len;
                (void)v4_blob(f, i, &blob, &len, err, sizeof err);
            } else if (c.kind == V4K_FILES) {
                for (uint64_t r = 0; r < rows && r < 8; r++) {
                    uint8_t *o; uint64_t len; uint32_t fmt;
                    if (!v4_item(f, i, r, &o, &len, &fmt, err, sizeof err)) v9_free(o);
                }
            }
        }
        free(valid);
        V9File *v3 = v4_scalars(f, err, sizeof err);
        (void)v3;
        (void)v4_verify(f, err, sizeof err);
    }
    v4_close(f);
    return 0;
}
