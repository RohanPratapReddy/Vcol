/* utf32.c: four bytes, either order */
static void hx_utf32(const uint8_t *p, uint64_t n, HxChar *c, int be) {
    if (n < 4) { hx_bad(c, n, HX_CUT); return; }
    const uint32_t v = be ? hx_16(p, 1) << 16 | hx_16(p + 2, 1) : hx_16(p + 2, 0) << 16 | hx_16(p, 0);
    if (v > 0x10FFFF) hx_bad(c, 4, "above 10FFFF"); else if (v >= 0xD800 && v < 0xE000) hx_bad(c, 4, "half of a pair (surrogate)"); else hx_is(c, 4, v);
}
static void hx_utf32le_get(const uint8_t *p, uint64_t n, HxChar *c) { hx_utf32(p, n, c, 0); }
static void hx_utf32be_get(const uint8_t *p, uint64_t n, HxChar *c) { hx_utf32(p, n, c, 1); }
static int hx_utf32le_put(uint32_t c, uint8_t *o) { for (int k = 0; k < 4; k++) o[k] = (uint8_t)(c >> 8 * k); return 4; }
static int hx_utf32be_put(uint32_t c, uint8_t *o) { for (int k = 0; k < 4; k++) o[k] = (uint8_t)(c >> (24 - 8 * k)); return 4; }
