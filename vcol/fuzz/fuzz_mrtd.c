/* libFuzzer harness for the MRTD reader: open, info and a full or partial read; decoded sizes are capped. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../native/codecs/mrtd.c"

#define CAP (4u << 20)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    uint8_t *buf = (uint8_t *)malloc(size ? size : 1);
    if (!buf) return 0;
    memcpy(buf, data, size);
    int dtype, rank;
    uint64_t shape[8], start[8] = {0}, count[8];
    double tol;
    if (mrtd_info(buf, size, &dtype, &rank, shape, &tol) == 0) {
        size_t need = DSIZE[dtype];
        for (int d = 0; d < rank; d++) {
            count[d] = shape[d];
            if (count[d] > CAP / need) count[d] = CAP / need ? CAP / need : 1;
            need *= count[d];
        }
        if (need <= CAP) {
            void *out = malloc(need);
            if (out) { mrtd_read(buf, size, start, count, out, need); free(out); }
        }
    }
    free(buf);
    return 0;
}
