/* base58.c: the alphabet of Bitcoin. One large number, so the time grows with the square of the length */
#define HX_58 256
static const char hx_58[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
static const char *hx_base58_put(const uint8_t *p, uint64_t n, WJBuf *o) {
    uint8_t d[HX_58 * 2]; uint32_t len = 0; uint64_t zero = 0;
    if (n > HX_58) return "at most 256 bytes for Base58";
    while (zero < n && !p[zero]) zero++;
    for (uint64_t k = zero; k < n; k++) { uint32_t c = p[k]; for (uint32_t i = 0; i < len; i++) { c += (uint32_t)d[i] << 8; d[i] = (uint8_t)(c % 58); c /= 58; } while (c) { d[len++] = (uint8_t)(c % 58); c /= 58; } }
    for (uint64_t k = 0; k < zero; k++) vu_s(o, "1");
    while (len) wjb_put(o, &hx_58[d[--len]], 1);
    return NULL;
}
static const char *hx_base58_get(const uint8_t *s, uint64_t n, WJBuf *o) {
    uint8_t d[HX_58 * 2]; uint32_t len = 0; uint64_t zero = 0; WJBuf t = {NULL, 0, 0}; const char *why = NULL; hx_dense(s, n, &t);
    if (t.n > HX_58 * 3 / 2) why = "too long for Base58";
    while (zero < t.n && t.p[zero] == '1') zero++;
    for (uint64_t k = zero; k < t.n && !why; k++) {
        const char *x = t.p[k] ? strchr(hx_58, t.p[k]) : NULL; if (!x) { why = "this is no Base58"; break; }
        uint32_t c = (uint32_t)(x - hx_58);
        for (uint32_t i = 0; i < len; i++) { c += d[i] * 58u; d[i] = (uint8_t)c; c >>= 8; }
        while (c) { d[len++] = (uint8_t)c; c >>= 8; }
    }
    for (uint64_t k = 0; k < zero && !why; k++) wjb_put(o, "", 1);
    while (len && !why) wjb_put(o, &d[--len], 1);
    free(t.p); return why;
}
