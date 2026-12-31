/* notes.c: what a file says about its picture besides the points: camera data (EXIF), the profile of its colours (ICC), XMP. Part of ../media.c
 *
 * They are taken along into the changed file as they are, except for what would be wrong there: how the camera was held (the points are turned upright), the width and height, and the small picture of before. */
typedef struct { WJBuf exif, icc, xmp; } MdiNotes;
static void mdi_notes_free(MdiNotes *t) { free(t->exif.p); free(t->icc.p); free(t->xmp.p); memset(t, 0, sizeof *t); }

static uint32_t mdi_orient(const uint8_t *p, uint64_t n) { uint64_t m = 0; const uint8_t *e = xta_exif(p, n, &m); if (!e) return 1; const int big = e[0] == 'M'; const uint32_t o = xfo_first(e, m, big, xfo_32(e + 4, big), 274, 1); return o >= 1 && o <= 8 ? o : 1; }
static void mdi_exif_put(uint8_t *e, uint64_t m, int big, uint64_t dir, uint32_t tag, uint32_t v) {      /* a number that is there already gets another value */
    uint32_t type = 0, count = 0; const uint8_t *q = xfo_tag(e, m, big, dir, tag, &type, &count); if (!q || count != 1 || (type != 3 && type != 4)) return;
    uint8_t *o = e + (q - e); const int w = type == 3 ? 2 : 4; if (w == 2 && v > 65535) v = 65535;
    for (int k = 0; k < w; k++) o[big ? w - 1 - k : k] = (uint8_t)(v >> 8 * k);
}
static void mdi_exif_fix(WJBuf *b, uint32_t w, uint32_t h) {
    uint8_t *e = b->p; const uint64_t m = b->n; if (m < 14) return;
    const int big = e[0] == 'M'; const uint64_t dir = xfo_32(e + 4, big), at = xfo_first(e, m, big, dir, 0x8769, 0); mdi_exif_put(e, m, big, dir, 274, 1); mdi_exif_put(e, m, big, dir, 256, w); mdi_exif_put(e, m, big, dir, 257, h);
    if (at) { mdi_exif_put(e, m, big, at, 0xA002, w); mdi_exif_put(e, m, big, at, 0xA003, h); }
    if (dir <= m && m - dir >= 2) { const uint64_t next = dir + 2 + 12ull * xfo_16(e + dir, big); if (next <= m && m - next >= 4) memset(e + next, 0, 4); }      /* the second directory is that of the small picture */
}
static void mdi_xmp_fix(WJBuf *b) {                                   /* tiff:Orientation="6" or <tiff:Orientation>6</..>: 1 */
    static const char key[] = "tiff:Orientation"; const uint64_t l = sizeof key - 1;
    for (uint64_t k = 0; k + l + 3 < b->n; k++) if (!memcmp(b->p + k, key, (size_t)l)) { uint64_t q = k + l; while (q < b->n && q < k + l + 4 && (b->p[q] < '0' || b->p[q] > '9')) q++; if (q < b->n && b->p[q] >= '2' && b->p[q] <= '8' && b->p[q - 1] != '/') b->p[q] = '1'; k += l; }
}
static uint64_t mdi_num(const uint8_t *q, uint32_t w, int big) { uint64_t v = 0; for (uint32_t k = 0; k < w; k++) v = v << 8 | q[big ? k : w - 1 - k]; return v; }
/* A directory out of a TIFF file, or out of camera data, written anew at the end of b: values that lie elsewhere come along. only: these tags (NULL: all). high: the highest byte first; base: where b will begin in the file. -> 1 + where it begins in b, 0: nothing.
 * Notes of the maker often count places from the beginning of the old file; they are copied, and their own places may be wrong then, as with most programs */
static uint32_t mdi_dir(const uint8_t *p, uint64_t n, int big, uint64_t dir, const uint16_t *only, size_t nonly, int deep, int high, uint64_t base, WJBuf *b) {
    WJBuf d = {NULL, 0, 0}; uint32_t have = 0; if (dir > n || n - dir < 2) return 0;
    const uint32_t many = xfo_16(p + dir, big);
    for (uint32_t k = 0; k < many && n - dir >= 14 + 12ull * k; k++) {
        const uint8_t *e = p + dir + 2 + 12ull * k; const uint32_t tag = xfo_16(e, big), type = xfo_16(e + 2, big), count = xfo_32(e + 4, big); if (!type || type > 13 || !count) continue;
        if (only) { size_t i = 0; while (i < nonly && only[i] != tag) i++; if (i == nonly) continue; }
        const uint64_t all = (uint64_t)count * xfo_size[type], at = xfo_32(e + 8, big); if (all > 4 && (at > n || n - at < all || all > 32u << 20)) continue;
        const uint8_t *q = all <= 4 ? e + 8 : p + at; WJBuf v = {NULL, 0, 0}; uint32_t t = type, c = count;
        if ((tag == 0x8769 || tag == 0x8825 || tag == 0xA005) && count == 1) { if (deep > 2) continue; const uint32_t to = mdi_dir(p, n, big, mdi_num(q, xfo_size[type], big), NULL, 0, deep + 1, high, base, b); if (!to) continue; xfo_put(&v, base + to - 1, 4, high); t = 4; c = 1; }
        else { const uint32_t w = type == 5 || type == 10 ? 4 : type == 7 || type == 6 || type == 2 || type == 1 ? 1 : xfo_size[type]; for (uint64_t i = 0; i < all / w; i++) xfo_put(&v, mdi_num(q + i * w, w, big), (int)w, high); }
        xfo_put(&d, tag, 2, high); xfo_put(&d, t, 2, high); xfo_put(&d, c, 4, high); if (v.n <= 4) { wjb_put(&d, v.p, v.n); xfo_put(&d, 0, (int)(4 - v.n), 0); } else { if (b->n & 1) xfo_put(b, 0, 1, 0); xfo_put(&d, base + b->n, 4, high); wjb_put(b, v.p, v.n); }
        free(v.p); have++;
    }
    if (!have) { free(d.p); return 0; }
    if (b->n & 1) xfo_put(b, 0, 1, 0);
    const uint32_t at = (uint32_t)b->n; xfo_put(b, have, 2, high); wjb_put(b, d.p, d.n); xfo_put(b, 0, 4, 0); free(d.p); return at + 1;
}
static void mdi_exif_of(const uint8_t *p, uint64_t n, int big, uint64_t dir, const uint16_t *only, size_t nonly, WJBuf *b) { wjb_put(b, "II*\0\0\0\0\0", 8); const uint32_t at = mdi_dir(p, n, big, dir, only, nonly, 0, 0, 0, b); if (at) xfo_patch(b, 4, at - 1); else b->n = 0; }
/* ch: channels of what is written. A profile for printing colours, or for grey, fits only those */
static void mdi_notes(const uint8_t *p, uint64_t n, uint32_t w, uint32_t h, uint32_t ch, MdiNotes *t) {
    uint64_t m = 0; memset(t, 0, sizeof *t); const int tiff = xg_is(p, n, 0, "II*\0") || xg_is(p, n, 0, "MM\0*"); const uint8_t *e = xta_exif(p, n, &m); if (e && !tiff) wjb_put(&t->exif, e, m);
    if (tiff) {                                                       /* the file itself is the directory: what describes the picture is taken out of it */
        static const uint16_t keep[] = {270, 271, 272, 282, 283, 296, 305, 306, 315, 33432, 0x8769, 0x8825}; const int big = p[0] == 'M'; const uint64_t dir = xfo_32(p + 4, big); uint32_t type, count, have = 0; const uint8_t *q;
        for (size_t k = 0; k < sizeof keep / sizeof *keep; k++) have += xfo_tag(p, n, big, dir, keep[k], &type, &count) != NULL;
        if (have > 2) { mdi_exif_of(p, n, big, dir, keep, sizeof keep / sizeof *keep, &t->exif); }
        if ((q = xfo_tag(p, n, big, dir, 34675, &type, &count)) != NULL && xfo_size[type] == 1) wjb_put(&t->icc, q, count);
        if ((q = xfo_tag(p, n, big, dir, 700, &type, &count)) != NULL && xfo_size[type] == 1) wjb_put(&t->xmp, q, count);
    } else if (n > 4 && p[0] == 0xFF && p[1] == 0xD8) {               /* a profile may be cut into pieces, which stand in their order */
        static const char x[] = "http://ns.adobe.com/xap/1.0/"; uint64_t at = 0, from, to; int k; while ((k = jp_marker(p, n, &at, &from, &to)) > 0 && k != 0xDA && k != 0xD9) { if (k == 0xE2 && to - from > 14 && !memcmp(p + from, "ICC_PROFILE\0", 12)) wjb_put(&t->icc, p + from + 14, to - from - 14); if (k == 0xE1 && !t->xmp.n && to - from > sizeof x && !memcmp(p + from, x, sizeof x)) wjb_put(&t->xmp, p + from + sizeof x, to - from - sizeof x); }
    } else if (xg_is(p, n, 0, "\x89PNG\r\n\x1a\n")) {
        for (uint64_t at = 8; at < n && n - at >= 12;) {
            const uint64_t l = xg_b32(p + at); const uint8_t *b = p + at + 8, *z; if (l > n - at - 12 || !memcmp(p + at + 4, "IDAT", 4)) break;
            if (!memcmp(p + at + 4, "iCCP", 4) && (z = (const uint8_t *)memchr(b, 0, (size_t)(l < 80 ? l : 80))) != NULL && (uint64_t)(z - b) + 2 < l) { const uint64_t most = 16u << 20; uint8_t *r = (uint8_t *)malloc((size_t)most); const uint64_t got = r ? xfo_zlib(z + 2, l - (uint64_t)(z - b) - 2, r, most) : 0; if (got > 128) wjb_put(&t->icc, r, got); free(r); }
            if (!memcmp(p + at + 4, "iTXt", 4) && l > 22 && !memcmp(b, "XML:com.adobe.xmp\0\0\0\0\0", 22)) wjb_put(&t->xmp, b + 22, l - 22);
            at += l + 12;
        }
    } else if (xg_is(p, n, 0, "RIFF") && xg_is(p, n, 8, "WEBP")) { uint64_t at = 12, b, l; const uint8_t *name; while (xfo_chunk(p, n, &at, &name, &b, &l)) { if (!memcmp(name, "ICCP", 4)) wjb_put(&t->icc, p + b, l); if (!memcmp(name, "XMP ", 4)) wjb_put(&t->xmp, p + b, l); } }
    if (t->icc.n < 128 || t->icc.n > 16u << 20 || memcmp(t->icc.p + 16, mdi_ink(ch) == 1 ? "GRAY" : "RGB ", 4)) { free(t->icc.p); memset(&t->icc, 0, sizeof t->icc); }
    mdi_exif_fix(&t->exif, w, h); mdi_xmp_fix(&t->xmp);
}
