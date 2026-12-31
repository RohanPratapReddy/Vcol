/* others.c: hexadecimal in its ways to be written, and Quoted-Printable */
static int hx_digit(uint8_t c) { return mdm_digit(c) ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static void hx_hex(const uint8_t *p, uint64_t n, const char *before, const char *between, int small, WJBuf *o) {
    const char *a = small ? "0123456789abcdef" : "0123456789ABCDEF";
    for (uint64_t k = 0; k < n; k++) { const char t[2] = {a[p[k] >> 4], a[p[k] & 15]}; if (k) vu_s(o, between); vu_s(o, before); wjb_put(o, t, 2); }
}
static const char *hx_hex_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_hex(p, n, "", "", 0, o); return NULL; }
static const char *hx_small_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_hex(p, n, "", "", 1, o); return NULL; }
static const char *hx_spaced_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_hex(p, n, "", " ", 0, o); return NULL; }
static const char *hx_c_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_hex(p, n, "0x", ", ", 0, o); return NULL; }
static const char *hx_escaped_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_hex(p, n, "\\x", "", 0, o); return NULL; }
static const char *hx_hex_get(const uint8_t *s, uint64_t n, WJBuf *o) {      /* all of them: 4D 5A, 0x4D, 0x5A, \x4D\x5A, {..} */
    for (uint64_t k = 0; k < n;) {
        if (mdm_blank(s[k]) || (s[k] && strchr(",;:{}-", s[k]))) { k++; continue; }
        if (k + 1 < n && (s[k] == '0' || s[k] == '\\') && (s[k + 1] | 32) == 'x') { k += 2; if (k >= n || hx_digit(s[k]) < 0) return "two digits are missing behind 0x"; }
        const int a = hx_digit(s[k]), b = k + 1 < n ? hx_digit(s[k + 1]) : -1;
        if (a < 0) return "a sign that is no hexadecimal digit";
        if (b < 0) return "a byte has two digits";
        const uint8_t v = (uint8_t)(a << 4 | b); wjb_put(o, &v, 1); k += 2;
    }
    return NULL;
}
static const char *hx_quoted_put(const uint8_t *p, uint64_t n, WJBuf *o) {      /* RFC 2045: lines of at most 76 signs. Line ends are written as bytes, so that they come back as they were */
    uint32_t col = 0;
    for (uint64_t k = 0; k < n; k++) {
        const int plain = (p[k] >= 33 && p[k] <= 126 && p[k] != '=') || ((p[k] == ' ' || p[k] == '\t') && k + 1 < n);
        if (col + (plain ? 1 : 3) > 75) { vu_s(o, "=\r\n"); col = 0; }
        if (plain) { wjb_put(o, p + k, 1); col++; } else { hx_hex(p + k, 1, "=", "", 0, o); col += 3; }
    }
    return NULL;
}
static const char *hx_quoted_get(const uint8_t *s, uint64_t n, WJBuf *o) {
    for (uint64_t k = 0; k < n; k++) {
        if (s[k] != '=') { wjb_put(o, s + k, 1); continue; }
        uint64_t z = k + 1;
        while (z < n && (s[z] == ' ' || s[z] == '\t')) z++;
        if (z >= n) break;                                            /* = at the end */
        if (s[z] == '\n' || s[z] == '\r') { k = z + (s[z] == '\r' && z + 1 < n && s[z + 1] == '\n'); continue; }
        const int a = hx_digit(s[k + 1]), b = k + 2 < n ? hx_digit(s[k + 2]) : -1;
        if (a < 0 || b < 0) return "= without two hexadecimal digits";
        const uint8_t v = (uint8_t)(a << 4 | b); wjb_put(o, &v, 1); k += 2;
    }
    return NULL;
}
