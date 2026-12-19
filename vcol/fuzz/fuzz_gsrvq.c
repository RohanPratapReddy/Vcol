/* libFuzzer harness for the two GS-RVQ decoders over memory. First byte picks the codec; decoded sizes are capped. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../native/codecs/vcol_gs.c"

#define CAP (16u << 20)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    int which = data[0] & 1;
    size_t n = size - 1;
    uint8_t *buf = (uint8_t *)malloc(n); /* exact size, so ASan sees every over-read */
    if (!buf) return 0;
    memcpy(buf, data + 1, n);
    if (!which) {
        int dtype, rank;
        uint64_t shape[8];
        uint32_t seq;
        if (vgs_tensor_info(buf, n, &dtype, &rank, shape, &seq) == 0) {
            size_t need = gsrvt_dtype_size((uint8_t)dtype) * (size_t)seq;
            int over = need == 0 || need > CAP;
            for (int d = 0; d < rank && !over; d++) {
                if (shape[d] > CAP / (need ? need : 1)) over = 1;
                else need *= (size_t)shape[d];
            }
            if (!over && need <= CAP) {
                void *out = malloc(need ? need : 1);
                if (out) { vgs_tensor_decode(buf, n, out, need); free(out); }
            }
        }
    } else {
        GSRVQDataset *ds = NULL;
        if (vgs_image_open(buf, n, &ds) == 0) {
            uint32_t w, h, c;
            for (uint64_t i = 0; i < 4 && vgs_image_info(ds, i, &w, &h, &c) == 0; i++) {
                uint64_t need = (uint64_t)w * h * c;
                if (need == 0 || need > CAP) continue;
                uint8_t *out = (uint8_t *)malloc((size_t)need);
                if (out) { vgs_image_read(ds, i, out, (size_t)need); free(out); }
            }
            vgs_image_close(ds);
        }
    }
    free(buf);
    return 0;
}
