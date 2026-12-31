/* cesu8.c: UTF-8, but characters above FFFF as the two halves of UTF-16, three bytes each. Java's UTF-8 (mutf8.c) is the same with another zero */
static void hx_halves(const uint8_t *p, uint64_t n, HxChar *c) {
    HxChar b = {0, 0, 0, NULL}; const uint32_t l = hx_utf8_any(p, n, c);
    if (!l) return;
    if (l == 4) { hx_bad(c, 4, "four bytes: here it is written as two halves"); return; }
    if ((l == 2 && c->cp < 0x80 && c->cp) || (l == 3 && c->cp < 0x800)) { hx_bad(c, l, "written longer than it may be"); return; }
    if (c->cp < 0xD800 || c->cp > 0xDFFF) return;
    if (c->cp < 0xDC00 && n > 3 && hx_utf8_any(p + 3, n - 3, &b) == 3 && b.cp >= 0xDC00 && b.cp <= 0xDFFF) hx_is(c, 6, 0x10000 + ((c->cp - 0xD800) << 10) + (b.cp - 0xDC00));
    else hx_bad(c, 3, "half of a pair alone");
}
static int hx_halves_put(uint32_t cp, uint8_t *o) { if (cp < 0x10000) return hx_utf8_put(cp, o); hx_utf8_put(0xD800 + ((cp - 0x10000) >> 10), o); hx_utf8_put(0xDC00 + ((cp - 0x10000) & 0x3FF), o + 3); return 6; }
static void hx_cesu8_get(const uint8_t *p, uint64_t n, HxChar *c) { hx_halves(p, n, c); if (!c->why && c->n == 2 && !c->cp) hx_bad(c, 2, "written longer than it may be"); }
