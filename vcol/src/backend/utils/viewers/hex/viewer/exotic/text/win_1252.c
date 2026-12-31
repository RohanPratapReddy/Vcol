/* win_1252.c: as ISO-8859-1, but with characters from 0x80 to 0x9F. Five bytes have none (index-windows-1252 of WHATWG gives them control characters; here they are marked) */
static const uint16_t hx_1252[32] = {0x20AC, 0, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17D, 0, 0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0, 0x17E, 0x178};
static void hx_win1252_get(const uint8_t *p, uint64_t n, HxChar *c) { (void)n; const uint32_t v = *p >= 0x80 && *p < 0xA0 ? hx_1252[*p - 0x80] : *p; if (v || !*p) hx_is(c, 1, v); else hx_bad(c, 1, HX_NONE); }
static int hx_win1252_put(uint32_t cp, uint8_t *o) {
    if (cp < 0x80 || (cp >= 0xA0 && cp < 0x100)) { *o = (uint8_t)cp; return 1; }
    for (int k = 0; k < 32; k++) if (hx_1252[k] && hx_1252[k] == cp) { *o = (uint8_t)(0x80 + k); return 1; }
    return 0;
}
