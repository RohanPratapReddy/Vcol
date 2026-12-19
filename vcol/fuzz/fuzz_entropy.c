/* libFuzzer harness: any blob must be rejected or decode inside its buffers; decoded sizes are capped. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../native/codecs/entropy.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    uint8_t *buf = (uint8_t *)malloc(size ? size : 1);
    if (!buf) return 0;
    memcpy(buf, data, size);
    uint64_t raw;
    if (vent_size(buf, size, &raw) == 0 && raw <= (1u << 18)) {
        uint8_t *out = (uint8_t *)malloc(raw ? raw : 1);
        if (out) { vent_decompress(buf, size, out, raw); free(out); }
    }
    free(buf);
    return 0;
}
