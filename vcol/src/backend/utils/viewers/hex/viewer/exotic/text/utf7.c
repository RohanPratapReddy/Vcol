/* utf7.c: RFC 2152, for mail. What a byte means depends on all before it, so it is read from the beginning of the selection only: + begins Base64 of UTF-16, - or any other sign ends it */
static int hx_utf7_64(uint8_t c) { return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : mdm_digit(c) ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1; }
static uint32_t hx_utf7_read(const uint8_t *p, uint64_t n, WJBuf *o) {      /* -> how much of it was wrong */
    uint32_t wrong = 0, v = 0, have = 0, half = 0; int in = 0;
    for (uint64_t k = 0; k <= n; k++) {
        const int x = k < n && in ? hx_utf7_64(p[k]) : -1;
        if (in && x < 0) {
            if (half || have > 5 || v & ((1u << have) - 1)) { wrong++; mdv_put(o, 0xFFFD); }
            half = v = have = 0; in = 0;
            if (k < n && p[k] == '-') continue;
        }
        if (k == n) break;
        if (in) {
            v = v << 6 | (uint32_t)x; have += 6;
            if (have < 16) continue;
            have -= 16; const uint32_t u = v >> have & 0xFFFF; v &= (1u << have) - 1;
            if (half) { if (u >= 0xDC00 && u < 0xE000) { mdv_put(o, 0x10000 + ((half - 0xD800) << 10) + (u - 0xDC00)); half = 0; continue; } wrong++; mdv_put(o, 0xFFFD); half = 0; }
            if (u >= 0xD800 && u < 0xDC00) half = u; else if (u >= 0xDC00 && u < 0xE000) { wrong++; mdv_put(o, 0xFFFD); } else mdv_put(o, u);
        } else if (p[k] == '+') { if (k + 1 < n && p[k + 1] == '-') { vu_s(o, "+"); k++; } else { in = 1; if (k + 1 >= n || hx_utf7_64(p[k + 1]) < 0) { wrong++; mdv_put(o, 0xFFFD); in = 0; } } }
        else if (p[k] < 0x80) wjb_put(o, p + k, 1);
        else { wrong++; mdv_put(o, 0xFFFD); }
    }
    return wrong;
}
static void hx_utf7_bits(WJBuf *o, uint32_t *v, uint32_t *have, int end) {
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    while (*have >= 6) { *have -= 6; wjb_put(o, &a[*v >> *have & 63], 1); }
    if (end && *have) wjb_put(o, &a[*v << (6 - *have) & 63], 1);
}
static void hx_utf7_write(const uint8_t *s, uint64_t n, WJBuf *o) {   /* s: UTF-8 */
    uint32_t v = 0, have = 0; int in = 0;
    for (uint64_t k = 0; k <= n;) {
        uint32_t c = 0; if (k < n) k += mdv_cp(s + k, n - k, &c); else k++;
        const int plain = k > n || (c < 0x80 && c && (mdv_alnum((uint8_t)c) || strchr("'(),-./:? \t\r\n", (int)c)));
        if (plain || (c == '+' && !in)) { if (in) { hx_utf7_bits(o, &v, &have, 1); vu_s(o, "-"); in = 0; v = have = 0; } if (k > n) break; mdv_put(o, c); if (c == '+') vu_s(o, "-"); continue; }
        if (!in) { vu_s(o, "+"); in = 1; }
        uint8_t u[4]; const int m = hx_utf16_put(c, u, 1);
        for (int i = 0; i < m; i++) { v = (v << 8 | u[i]) & 0x3FFFFF; have += 8; hx_utf7_bits(o, &v, &have, 0); }
    }
}
