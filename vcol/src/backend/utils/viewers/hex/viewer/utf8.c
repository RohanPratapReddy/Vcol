/* utf8.c: one to four bytes. Also the ground for CESU-8 and Java's UTF-8 (exotic/text) */

/* -> bytes, 0: c says what is wrong. The value itself is not looked at yet */
static uint32_t hx_utf8_any(const uint8_t *p, uint64_t n, HxChar *c) {
    const uint32_t a = *p, l = a < 0x80 ? 1 : a < 0xC0 ? 0 : a < 0xE0 ? 2 : a < 0xF0 ? 3 : a < 0xF8 ? 4 : 0; uint32_t v;
    if (!l) { hx_bad(c, 1, a < 0xC0 ? "the middle of a character without its beginning" : "no character begins so"); return 0; }
    v = l == 1 ? a : a & (0x7Fu >> l);
    for (uint32_t k = 1; k < l; k++) { if (k >= n || (p[k] & 0xC0) != 0x80) { hx_bad(c, k, HX_CUT); return 0; } v = v << 6 | (p[k] & 0x3Fu); }
    hx_is(c, l, v); return l;
}
static void hx_utf8_get(const uint8_t *p, uint64_t n, HxChar *c) {
    static const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000}; const uint32_t l = hx_utf8_any(p, n, c);
    if (!l) return;
    if (c->cp < least[l]) hx_bad(c, l, "written longer than it may be"); else if (c->cp >= 0xD800 && c->cp < 0xE000) hx_bad(c, l, "half of a pair (surrogate)"); else if (c->cp > 0x10FFFF) hx_bad(c, l, "above 10FFFF");
}
static int hx_utf8_put(uint32_t c, uint8_t *o) {
    if (c < 0x80) { o[0] = (uint8_t)c; return 1; }
    if (c < 0x800) { o[0] = (uint8_t)(0xC0 | c >> 6); o[1] = (uint8_t)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (uint8_t)(0xE0 | c >> 12); o[1] = (uint8_t)(0x80 | (c >> 6 & 63)); o[2] = (uint8_t)(0x80 | (c & 63)); return 3; }
    o[0] = (uint8_t)(0xF0 | c >> 18); o[1] = (uint8_t)(0x80 | (c >> 12 & 63)); o[2] = (uint8_t)(0x80 | (c >> 6 & 63)); o[3] = (uint8_t)(0x80 | (c & 63)); return 4;
}
