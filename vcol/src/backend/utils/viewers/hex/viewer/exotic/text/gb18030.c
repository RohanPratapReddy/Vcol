/* gb18030.c: one, two (tables.h) or four bytes. Four bytes are a number that is counted through all characters which the two bytes do not have. Edition: the one of the WHATWG tables */
static void hx_gb_get(const uint8_t *p, uint64_t n, HxChar *c) {
    if (*p < 0x80) { hx_is(c, 1, *p); return; }
    if (n < 2) { hx_bad(c, 1, HX_CUT); return; }
    if (p[1] < 0x30 || p[1] > 0x39 || *p == 0x80 || *p == 0xFF) { hx_pair(HXT_GB18030, p, n, c); return; }
    if (n < 4) { hx_bad(c, 1, HX_CUT); return; }
    if (p[2] < 0x81 || p[2] > 0xFE || p[3] < 0x30 || p[3] > 0x39) { hx_bad(c, 1, HX_NONE); return; }
    const uint32_t v = (((p[0] - 0x81u) * 10 + (p[1] - 0x30u)) * 126 + (p[2] - 0x81u)) * 10 + (p[3] - 0x30u);
    if (v == 7457) hx_is(c, 4, 0xE7C7); else if (v >= 189000 && v <= 1237575) hx_is(c, 4, v - 189000 + 0x10000); else if (v > 39419) hx_bad(c, 4, HX_NONE); else hx_is(c, 4, hxt_stretch(v, 0));
}
static int hx_gb_put(uint32_t cp, uint8_t *o) {
    if (cp < 0x80) { *o = (uint8_t)cp; return 1; }
    if (cp == 0xE5E5) return 0;                                       /* it would come back as another one */
    if (cp < 0x10000 && hx_pair_put(HXT_GB18030, cp, o)) return 2;
    uint32_t v = cp == 0xE7C7 ? 7457 : cp > 0xFFFF ? cp - 0x10000 + 189000 : hxt_stretch(cp, 1);
    if (v == UINT32_MAX) return 0;
    o[3] = (uint8_t)(0x30 + v % 10); v /= 10; o[2] = (uint8_t)(0x81 + v % 126); v /= 126; o[1] = (uint8_t)(0x30 + v % 10); o[0] = (uint8_t)(0x81 + v / 10); return 4;
}
