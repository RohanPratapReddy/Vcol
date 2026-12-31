/* utf16.c: two or four bytes, either order */
static uint32_t hx_16(const uint8_t *p, int be) { return be ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0]; }
static void hx_utf16(const uint8_t *p, uint64_t n, HxChar *c, int be) {
    if (n < 2) { hx_bad(c, 1, HX_CUT); return; }
    const uint32_t a = hx_16(p, be);
    if (a < 0xD800 || a > 0xDFFF) { hx_is(c, 2, a); return; }
    if (a > 0xDBFF) { hx_bad(c, 2, "the second half of a pair alone"); return; }
    if (n < 4) { hx_bad(c, 2, n == 2 ? HX_CUT : "the first half of a pair alone"); return; }
    const uint32_t b = hx_16(p + 2, be);
    if (b < 0xDC00 || b > 0xDFFF) hx_bad(c, 2, "the first half of a pair alone"); else hx_is(c, 4, 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00));
}
static void hx_utf16le_get(const uint8_t *p, uint64_t n, HxChar *c) { hx_utf16(p, n, c, 0); }
static void hx_utf16be_get(const uint8_t *p, uint64_t n, HxChar *c) { hx_utf16(p, n, c, 1); }
static int hx_utf16_put(uint32_t c, uint8_t *o, int be) {
    const uint32_t a = c < 0x10000 ? c : 0xD800 + ((c - 0x10000) >> 10), b = 0xDC00 + ((c - 0x10000) & 0x3FF);
    o[be ? 0 : 1] = (uint8_t)(a >> 8); o[be ? 1 : 0] = (uint8_t)a;
    if (c < 0x10000) return 2;
    o[be ? 2 : 3] = (uint8_t)(b >> 8); o[be ? 3 : 2] = (uint8_t)b; return 4;
}
static int hx_utf16le_put(uint32_t c, uint8_t *o) { return hx_utf16_put(c, o, 0); }
static int hx_utf16be_put(uint32_t c, uint8_t *o) { return hx_utf16_put(c, o, 1); }
