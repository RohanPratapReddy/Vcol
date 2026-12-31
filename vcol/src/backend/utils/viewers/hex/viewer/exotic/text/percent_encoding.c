/* percent_encoding.c: RFC 3986: everything but letters, digits and - . _ ~ as %XX */
static const char *hx_percent_put(const uint8_t *p, uint64_t n, WJBuf *o) { for (uint64_t k = 0; k < n; k++) if (mdv_alnum(p[k]) || (p[k] && strchr("-._~", p[k]))) wjb_put(o, p + k, 1); else hx_hex(p + k, 1, "%", "", 0, o); return NULL; }
static const char *hx_percent_get(const uint8_t *s, uint64_t n, WJBuf *o) {      /* + stays a plus: a blank is it only in forms */
    for (uint64_t k = 0; k < n; k++) {
        if (s[k] != '%') { wjb_put(o, s + k, 1); continue; }
        const int a = k + 1 < n ? hx_digit(s[k + 1]) : -1, b = k + 2 < n ? hx_digit(s[k + 2]) : -1;
        if (a < 0 || b < 0) return "% without two hexadecimal digits";
        const uint8_t v = (uint8_t)(a << 4 | b); wjb_put(o, &v, 1); k += 2;
    }
    return NULL;
}
