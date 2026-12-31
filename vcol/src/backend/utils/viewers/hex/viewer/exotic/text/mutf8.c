/* mutf8.c: the UTF-8 of Java: as CESU-8, and zero is C0 80 */
static void hx_mutf8_get(const uint8_t *p, uint64_t n, HxChar *c) { if (*p) hx_halves(p, n, c); else hx_bad(c, 1, "zero is C0 80 here"); }
static int hx_mutf8_put(uint32_t cp, uint8_t *o) { if (cp) return hx_halves_put(cp, o); o[0] = 0xC0; o[1] = 0x80; return 2; }
