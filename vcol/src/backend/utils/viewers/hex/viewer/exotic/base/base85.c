/* base85.c: four bytes as five signs, with the alphabet of RFC 1924 as Git has it. The same work with another alphabet: ascii85.c */
static const char hx_85[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!#$%&()*+-;<=>?@^_`{|}~";
static void hx_85_put(const uint8_t *p, uint64_t n, const char *a, int z, WJBuf *o) {      /* a NULL: from ! on. z: four zero bytes are one z */
    for (uint64_t k = 0; k < n; k += 4) {
        const uint32_t have = n - k < 4 ? (uint32_t)(n - k) : 4; uint32_t v = 0; char t[5];
        for (uint32_t i = 0; i < 4; i++) v = v << 8 | (i < have ? p[k + i] : 0);
        if (z && !v && have == 4) { vu_s(o, "z"); continue; }
        for (int i = 4; i >= 0; i--) { t[i] = a ? a[v % 85] : (char)('!' + v % 85); v /= 85; }
        wjb_put(o, t, have + 1);
    }
}
static const char *hx_85_get(const uint8_t *s, uint64_t n, const char *a, int z, WJBuf *o) {
    uint64_t v = 0; uint32_t have = 0;
    for (uint64_t k = 0; k <= n; k++) {
        uint32_t less = 0;
        if (k == n) { if (!have) break; if (have == 1) return "one sign too many at the end"; less = 5 - have; while (have < 5) { v = v * 85 + 84; have++; } }
        else {
            if (mdm_blank(s[k])) continue;
            if (z && s[k] == 'z') { if (have) return "a z in the middle of a group"; wjb_put(o, "\0\0\0\0", 4); continue; }
            const char *x = a && s[k] ? strchr(a, s[k]) : NULL;
            if (a ? !x : s[k] < '!' || s[k] > 'u') return "a sign that does not belong there";
            v = v * 85 + (uint64_t)(a ? x - a : s[k] - '!'); have++;
        }
        if (have < 5) continue;
        if (v > UINT32_MAX) return "a group that is no four bytes";
        const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; wjb_put(o, b, 4 - less); v = 0; have = 0;
    }
    return NULL;
}
static const char *hx_base85_put(const uint8_t *p, uint64_t n, WJBuf *o) { hx_85_put(p, n, hx_85, 0, o); return NULL; }
static const char *hx_base85_get(const uint8_t *s, uint64_t n, WJBuf *o) { return hx_85_get(s, n, hx_85, 0, o); }
