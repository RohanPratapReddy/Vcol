/* base32.c: RFC 4648, with = at the end */
static const char *hx_base32_put(const uint8_t *p, uint64_t n, WJBuf *o) {
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    for (uint64_t k = 0; k < n; k += 5) {
        const uint32_t have = n - k < 5 ? (uint32_t)(n - k) : 5, used = (have * 8 + 4) / 5; uint64_t v = 0; char t[8];
        for (uint32_t i = 0; i < 5; i++) v = v << 8 | (i < have ? p[k + i] : 0);
        for (uint32_t i = 0; i < 8; i++) t[i] = i < used ? a[v >> (35 - 5 * i) & 31] : '=';
        wjb_put(o, t, 8);
    }
    return NULL;
}
static const char *hx_base32_get(const uint8_t *s, uint64_t n, WJBuf *o) {
    WJBuf t = {NULL, 0, 0}; const char *why = NULL; uint32_t v = 0, have = 0; hx_dense(s, n, &t);
    for (uint64_t k = 0; k < t.n && !why; k++) {
        const uint8_t c = t.p[k]; const int x = mdm_alpha(c) ? (c | 32) - 'a' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (x < 0) { why = "this is no Base32"; break; }
        v = v << 5 | (uint32_t)x; have += 5;
        if (have >= 8) { have -= 8; const uint8_t b = (uint8_t)(v >> have); wjb_put(o, &b, 1); v &= (1u << have) - 1; }
    }
    if (!why && (t.n % 8 == 1 || t.n % 8 == 3 || t.n % 8 == 6 || v)) why = "this is no Base32";
    free(t.p); return why;
}
