/* shift_jis.c: one or two bytes, tables.h. Also the signs of NEC and IBM, as Windows-31J has them, and the private ones from F040 on */
static void hx_pair(int table, const uint8_t *p, uint64_t n, HxChar *c) {      /* two bytes by table; for all four */
    if (n < 2) { hx_bad(c, 1, HX_CUT); return; }
    const uint32_t v = hxt_get(table, p[0], p[1]);
    if (!v) { hx_bad(c, 1, HX_NONE); return; }
    if (v > 0x10FFFF) { hx_is(c, 2, v >> 21); c->cp2 = v & 0x1FFFFF; } else hx_is(c, 2, v);
}
static int hx_pair_put(int table, uint32_t cp, uint8_t *o) { const uint32_t v = hxt_put(table, cp); o[0] = (uint8_t)(v >> 8); o[1] = (uint8_t)v; return v ? 2 : 0; }
static void hx_sjis_get(const uint8_t *p, uint64_t n, HxChar *c) { if (*p <= 0x80) hx_is(c, 1, *p); else if (*p >= 0xA1 && *p <= 0xDF) hx_is(c, 1, 0xFF61u + *p - 0xA1); else hx_pair(HXT_SHIFT_JIS, p, n, c); }
static int hx_sjis_put(uint32_t cp, uint8_t *o) {
    if (cp <= 0x80 || cp == 0xA5 || cp == 0x203E) { *o = (uint8_t)(cp == 0xA5 ? 0x5C : cp == 0x203E ? 0x7E : cp); return 1; }
    if (cp >= 0xFF61 && cp <= 0xFF9F) { *o = (uint8_t)(cp - 0xFF61 + 0xA1); return 1; }
    return hx_pair_put(HXT_SHIFT_JIS, cp == 0x2212 ? 0xFF0D : cp, o);
}
