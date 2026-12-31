/* chars.c: characters in a text, forward and backward. Part of ../regex.c. enc: 0 UTF-8, 1 bytes, 2 UTF-16 LE, 3 UTF-16 BE */
#define RGX_ODD 0x110000u                                             /* a byte that is no character */
#define RGX_CUT 0x110001u                                             /* the text ends inside of a character */

static uint32_t rgx_get_utf8(const uint8_t *p, uint64_t n, uint32_t *w) {      /* n > 0 */
    const uint32_t a = p[0]; *w = 1;
    if (a < 0x80) return a;
    if (a < 0xC2 || a > 0xF4) return RGX_ODD;
    const uint32_t l = a < 0xE0 ? 2 : a < 0xF0 ? 3 : 4; uint32_t c = a & (0x7Fu >> l);
    for (uint32_t k = 1; k < l; k++) {
        if (k >= n) return RGX_CUT;
        const uint32_t b = p[k];
        if ((b & 0xC0) != 0x80 || (k == 1 && ((a == 0xE0 && b < 0xA0) || (a == 0xED && b > 0x9F) || (a == 0xF0 && b < 0x90) || (a == 0xF4 && b > 0x8F)))) return RGX_ODD;
        c = c << 6 | (b & 63);
    }
    *w = l; return c;
}
static uint32_t rgx_get_utf16(const uint8_t *p, uint64_t n, int big, uint32_t *w) {
    *w = 2; if (n < 2) { *w = 1; return RGX_CUT; }
    const uint32_t a = big ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0];
    if (a < 0xD800 || a > 0xDFFF) return a;
    if (a > 0xDBFF) return RGX_ODD;
    if (n < 4) return RGX_CUT;
    const uint32_t b = big ? (uint32_t)p[2] << 8 | p[3] : (uint32_t)p[3] << 8 | p[2];
    if (b < 0xDC00 || b > 0xDFFF) return RGX_ODD;
    *w = 4; return 0x10000 + ((a - 0xD800) << 10 | (b - 0xDC00));
}
static uint32_t rgx_get(int enc, const uint8_t *p, uint64_t n, uint32_t *w) { if (enc == 1) { *w = 1; return p[0]; } return enc ? rgx_get_utf16(p, n, enc == 3, w) : rgx_get_utf8(p, n, w); }
/* the character that ends at p[at], at > 0 */
static uint32_t rgx_get_back(int enc, const uint8_t *p, uint64_t at, uint32_t *w) {
    uint32_t l; *w = 1;
    if (enc == 1 || (!enc && p[at - 1] < 0x80)) return p[at - 1];
    if (!enc) {
        for (uint32_t k = 2; k <= 4 && k <= at; k++) if ((p[at - k] & 0xC0) != 0x80) { const uint32_t c = rgx_get_utf8(p + at - k, k, &l); if (c < RGX_ODD && l == k) { *w = k; return c; } break; }
        return RGX_ODD;
    }
    if (at < 2) return RGX_ODD;
    if (at >= 4) { const uint32_t c = rgx_get_utf16(p + at - 4, 4, enc == 3, &l); if (l == 4) { *w = 4; return c; } }
    const uint32_t c = rgx_get_utf16(p + at - 2, 2, enc == 3, &l); *w = 2; return c >= RGX_ODD ? RGX_ODD : c;
}
static uint32_t rgx_put(int enc, uint32_t c, uint8_t *o) {
    if (enc == 1) { o[0] = (uint8_t)c; return 1; }
    if (enc) {
        uint32_t u[2] = {c, 0}, n = 1; if (c > 0xFFFF) { u[0] = 0xD800 + ((c - 0x10000) >> 10); u[1] = 0xDC00 + ((c - 0x10000) & 0x3FF); n = 2; }
        for (uint32_t k = 0; k < n; k++) { o[2 * k + (enc == 2)] = (uint8_t)(u[k] >> 8); o[2 * k + (enc == 3)] = (uint8_t)u[k]; }
        return 2 * n;
    }
    if (c < 0x80) { o[0] = (uint8_t)c; return 1; }
    if (c < 0x800) { o[0] = (uint8_t)(0xC0 | c >> 6); o[1] = (uint8_t)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (uint8_t)(0xE0 | c >> 12); o[1] = (uint8_t)(0x80 | (c >> 6 & 63)); o[2] = (uint8_t)(0x80 | (c & 63)); return 3; }
    o[0] = (uint8_t)(0xF0 | c >> 18); o[1] = (uint8_t)(0x80 | (c >> 12 & 63)); o[2] = (uint8_t)(0x80 | (c >> 6 & 63)); o[3] = (uint8_t)(0x80 | (c & 63)); return 4;
}
