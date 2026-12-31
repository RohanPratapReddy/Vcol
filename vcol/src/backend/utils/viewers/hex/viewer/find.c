/* find.c: bytes with places that may be anything: 4D 5A ?? 00, also half a byte: 4? */
#define HX_FIND 256
typedef struct { uint8_t v[HX_FIND], m[HX_FIND]; uint32_t n, sure; int all; } HxWant;      /* m: the bits that count. sure: the first byte of which all count, n: there is none. all: every byte counts */
static void hx_want_done(HxWant *w) { w->all = 1; w->sure = w->n; for (uint32_t k = 0; k < w->n; k++) { if (w->m[k] != 255) w->all = 0; else if (w->sure == w->n) w->sure = k; w->v[k] &= w->m[k]; } }
static const char *hx_want(const uint8_t *s, uint64_t n, HxWant *w) {
    memset(w, 0, sizeof *w); int some = 0;
    for (uint64_t k = 0; k < n;) {
        if (mdm_blank(s[k])) { k++; continue; }
        if (w->n == HX_FIND) return "at most 256 bytes can be searched for";
        if (k + 1 >= n) return "a byte has two digits, or ??";
        for (int i = 0; i < 2; i++) { const int d = hx_digit(s[k + (uint64_t)i]); if (d < 0 && s[k + (uint64_t)i] != '?') return "only hexadecimal digits and ?"; w->v[w->n] = (uint8_t)(w->v[w->n] << 4 | (d < 0 ? 0 : d)); w->m[w->n] = (uint8_t)(w->m[w->n] << 4 | (d < 0 ? 0 : 15)); }
        some |= w->m[w->n]; w->n++; k += 2;
    }
    if (!some) return "nothing to search for";
    hx_want_done(w); return NULL;
}
static int hx_fits(const HxWant *w, const uint8_t *p) {
    if (w->all) return !memcmp(p, w->v, w->n);
    for (uint32_t k = 0; k < w->n; k++) if ((p[k] & w->m[k]) != w->v[k]) return 0;
    return 1;
}
/* the first (back: the last) place in p[0..n) where it stands whole. UINT64_MAX: none */
static uint64_t hx_find(const HxWant *w, const uint8_t *p, uint64_t n, int back) {
    if (n < w->n) return UINT64_MAX;
    const uint64_t last = n - w->n;
    if (back) { for (uint64_t k = last + 1; k--;) if ((w->sure == w->n || p[k + w->sure] == w->v[w->sure]) && hx_fits(w, p + k)) return k; return UINT64_MAX; }
    for (uint64_t k = 0; k <= last; k++) {
        if (w->sure < w->n) { const uint8_t *e = (const uint8_t *)memchr(p + k + w->sure, w->v[w->sure], (size_t)(last - k + 1)); if (!e) break; k = (uint64_t)(e - p) - w->sure; }
        if (hx_fits(w, p + k)) return k;
    }
    return UINT64_MAX;
}
