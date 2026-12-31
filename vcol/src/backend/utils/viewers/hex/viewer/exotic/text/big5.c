/* big5.c: one or two bytes, tables.h. With the additions of Hong Kong (HKSCS) */
static void hx_big5_get(const uint8_t *p, uint64_t n, HxChar *c) { if (*p < 0x80) hx_is(c, 1, *p); else hx_pair(HXT_BIG5, p, n, c); }
static int hx_big5_put(uint32_t cp, uint8_t *o) { if (cp < 0x80) { *o = (uint8_t)cp; return 1; } return hx_pair_put(HXT_BIG5, cp, o); }
