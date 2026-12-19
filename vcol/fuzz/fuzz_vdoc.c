/* libFuzzer harness. Odd first byte: build from the rest as one JSON document and read it back. Even: treat the rest as a
 * store. Built with VDOC_FUZZ the stored hashes are not checked, so mutations reach the decoders. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../native/codecs/vdoc.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1) return 0;
    size_t n = size - 1;
    uint8_t *buf = (uint8_t *)malloc(n ? n : 1);
    if (!buf) return 0;
    memcpy(buf, data + 1, n);
    uint8_t *made = NULL; size_t made_len = 0;
    const uint8_t *store = buf; size_t store_len = n;
    if (data[0] & 1) {
        uint64_t end = n, bad;
        if (vdoc_build(buf, &end, 1, (const uint8_t *)"k", data[0] & 2 ? 1 : 0, 2, 4, VENT_STORED, 1, &made, &made_len, &bad)) { free(buf); return 0; }
        store = made; store_len = made_len;
    }
    Store *s = NULL;
    if (vdoc_open(store, store_len, &s) == 0) {
        for (uint32_t i = 0; i < s->nchunks && i < 4; i++) { uint8_t *o; size_t on; if (!vdoc_chunk(s, i, &o, &on)) free(o); }
        uint8_t *o; size_t on;
        if (!vdoc_get(s, (const uint8_t *)"1", 1, 0, NULL, 0, &o, &on)) free(o);
        if (!vdoc_get(s, (const uint8_t *)"\"a\"", 3, 1, (const uint8_t *)"a", 1, &o, &on)) free(o);
        vdoc_close(s);
    }
    free(made); free(buf);
    return 0;
}
