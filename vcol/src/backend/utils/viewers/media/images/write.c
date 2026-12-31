/* write.c: a picture into a file, some lines at a time. Part of ../media.c */
typedef struct { const char *as; int quality; const MdiNotes *notes; const XtaTags *tags; } MdiHow;      /* tags: title and so on, which only PNG has a place for */
enum { MDI_LINES = 64 };                                              /* so many lines are computed at once */
typedef struct { const MdiView *v; uint32_t w, h, ch, bits, y, have, at; float *f; uint8_t *line; MdaSink *k; } MdiOut;      /* line: the one that mdi_next gave, as bytes, 16 bits with the highest byte first */

static int mdi_out_open(MdiOut *o, const MdiView *v, uint32_t bits, MdaSink *k) {
    memset(o, 0, sizeof *o); o->v = v; o->k = k; o->bits = bits; mdi_size(v, v->n, &o->w, &o->h, &o->ch); o->f = (float *)malloc((size_t)o->w * MDI_LINES * o->ch * sizeof *o->f); o->line = (uint8_t *)malloc((size_t)o->w * o->ch * 2 + 8);
    return o->f && o->line ? VU_OK : vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory");
}
static void mdi_out_close(MdiOut *o) { free(o->f); free(o->line); }
static int mdi_next(MdiOut *o) {
    if (o->k->rc) return o->k->rc;
    if (o->at == o->have) { o->have = o->h - o->y < MDI_LINES ? o->h - o->y : MDI_LINES; o->at = 0; if (mdi_rect(o->v, o->v->n, 0, o->y, o->w, o->have, o->f)) return vu_fail(o->k->err, o->k->errlen, VU_E_LIMIT, "out of memory"); }
    const uint64_t m = (uint64_t)o->w * o->ch; const float *f = o->f + m * o->at++; o->y++;
    for (uint64_t k = 0; k < m; k++) { const float v = f[k] <= 0 ? 0 : f[k] >= 1 ? 1 : f[k]; if (o->bits == 8) o->line[k] = (uint8_t)(v * 255 + 0.5f); else { const uint32_t u = (uint32_t)((double)v * 65535 + 0.5); o->line[2 * k] = (uint8_t)(u >> 8); o->line[2 * k + 1] = (uint8_t)u; } }
    return VU_OK;
}
static void mdi_chunk(MdaSink *k, const char *name, const uint8_t *p, uint64_t n) {      /* of a PNG file */
    uint8_t t[8]; xg_put32(t, (uint32_t)n); memcpy(t + 4, name, 4); mdk_put(k, t, 8); if (n) mdk_put(k, p, n);
    uLong s = crc32(0, t + 4, 4); if (n) s = crc32(s, p, (uInt)n);
    mdk_num(k, s, 4, 1);
}
/* the lines of a PNG picture, packed, as pieces `name`. seq: the numbers that fdAT counts */
static int mdi_png_body(MdiOut *o, const char *name, uint32_t *seq) {
    enum { ROOM = 1 << 18 }; const uint32_t bpp = o->ch * o->bits / 8; const uint64_t line = (uint64_t)o->w * bpp; uint8_t *up = (uint8_t *)calloc((size_t)line + 1, 1), *w = (uint8_t *)malloc((size_t)line + 1), *z = (uint8_t *)malloc(ROOM + 4); z_stream s; memset(&s, 0, sizeof s); int rc = VU_OK;
    if (!up || !w || !z || deflateInit(&s, 4) != Z_OK) { free(up); free(w); free(z); return vu_fail(o->k->err, o->k->errlen, VU_E_LIMIT, "out of memory"); }
    s.next_out = z + 4; s.avail_out = ROOM;
    for (uint32_t y = 0; y <= o->h && !rc; y++) {
        const int end = y == o->h; if (!end) {
            if ((rc = mdi_next(o))) break;
            const uint8_t *now = o->line; uint64_t a = 0, d = 0; for (uint64_t k = 0; k < line; k++) { a += (uint64_t)abs((int8_t)(now[k] - (k >= bpp ? now[k - bpp] : 0))); d += (uint64_t)abs((int8_t)(now[k] - up[k])); }
            w[0] = d <= a ? 2 : 1; if (d <= a) for (uint64_t k = 0; k < line; k++) w[k + 1] = (uint8_t)(now[k] - up[k]); else for (uint64_t k = 0; k < line; k++) w[k + 1] = (uint8_t)(now[k] - (k >= bpp ? now[k - bpp] : 0));
            memcpy(up, now, (size_t)line); s.next_in = w; s.avail_in = (uInt)(line + 1);
        }
        for (int more = 1; more;) {
            const int is = deflate(&s, end ? Z_FINISH : Z_NO_FLUSH); more = end ? is != Z_STREAM_END : s.avail_in > 0;
            if (!s.avail_out || (end && !more)) { const uint64_t n = ROOM - s.avail_out; if (seq) { xg_put32(z, (*seq)++); mdi_chunk(o->k, name, z, n + 4); } else if (n) mdi_chunk(o->k, name, z + 4, n); s.next_out = z + 4; s.avail_out = ROOM; }
        }
    }
    deflateEnd(&s); free(up); free(w); free(z); return rc ? rc : o->k->rc;
}
static void mdi_png_head(MdaSink *k, uint32_t w, uint32_t h, uint32_t ch, uint32_t bits) { static const uint8_t type[5] = {0, 0, 4, 2, 6}; uint8_t t[13] = {0}; mdk_put(k, "\x89PNG\r\n\x1a\n", 8); xg_put32(t, w); xg_put32(t + 4, h); t[8] = (uint8_t)bits; t[9] = type[ch]; mdi_chunk(k, "IHDR", t, 13); }
static void mdi_png_notes(MdaSink *k, const MdiNotes *t) {
    WJBuf b = {NULL, 0, 0}; if (!t) return;
    if (t->icc.n) { uLongf n = compressBound((uLong)t->icc.n); uint8_t *z = (uint8_t *)malloc((size_t)n); if (z && compress2(z, &n, t->icc.p, (uLong)t->icc.n, 6) == Z_OK) { wjb_put(&b, "ICC\0\0", 5); wjb_put(&b, z, n); mdi_chunk(k, "iCCP", b.p, b.n); } free(z); }
    if (t->exif.n) mdi_chunk(k, "eXIf", t->exif.p, t->exif.n);
    if (t->xmp.n) { b.n = 0; wjb_put(&b, "XML:com.adobe.xmp\0\0\0\0\0", 22); wjb_put(&b, t->xmp.p, t->xmp.n); mdi_chunk(k, "iTXt", b.p, b.n); }
    free(b.p);
}
static void mdi_png_text(MdaSink *k, const XtaTags *t) { for (uint32_t i = 0; t && i < t->n; i++) { WJBuf w = {NULL, 0, 0}; if (!strcmp(t->t[i].name, "xml:com.adobe.xmp")) continue; wjb_put(&w, t->t[i].name, strlen(t->t[i].name)); wjb_put(&w, "\0\0\0\0\0", 5); wjb_put(&w, t->t[i].v.p, t->t[i].v.n); mdi_chunk(k, "iTXt", w.p, w.n); free(w.p); } }
static int mdi_png_out(const MdiView *v, const MdiHow *how, uint32_t bits, MdaSink *k) { MdiOut o; int rc = mdi_out_open(&o, v, bits, k); if (!rc) { mdi_png_head(k, o.w, o.h, o.ch, bits); mdi_png_notes(k, how->notes); mdi_png_text(k, how->tags); rc = mdi_png_body(&o, "IDAT", NULL); mdi_chunk(k, "IEND", NULL, 0); } mdi_out_close(&o); return rc ? rc : k->rc; }

/* ---- JPEG, baseline: the arithmetic of xfo_jpeg_one (db/exec/formats.c) on a row of blocks at a time */
static int mdi_jpeg_out(const MdiView *v, const MdiHow *how, MdaSink *k) {
    MdiOut o; int rc = mdi_out_open(&o, v, 8, k); if (rc) { mdi_out_close(&o); return rc; }
    const int quality = how->quality; const uint32_t nc = o.ch < 3 ? 1 : 3, two = nc == 3 && quality < 90 ? 2 : 1, M = 8 * two; uint8_t *dict = (uint8_t *)malloc(JP_DICT), *row = (uint8_t *)malloc((size_t)o.w * o.ch * M), q[128]; JpHuff *h = (JpHuff *)malloc(4 * sizeof *h); XfoJ w; int was[3] = {0}; double C[8][8]; WJBuf b = {NULL, 0, 0}; memset(&w, 0, sizeof w);
    if (o.w > 65535 || o.h > 65535) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "a JPEG picture has at most 65535 points in a line"); else if (!dict || !row || !h) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory");
    if (rc) goto out;
    for (int u = 0; u < 8; u++) for (int x = 0; x < 8; x++) C[u][x] = cos((2 * x + 1) * u * XK_PI / 16) * (u ? 0.5 : 0.35355339059327376);
    jp_dict(dict); const uint8_t *codes = dict + 51 * 128;
    for (int i = 0; i < 128; i++) { const int x = quality >= 50 ? dict[(quality - 50) * 128 + i] : (dict[i] * (5000 / quality) + 50) / 100; q[i] = (uint8_t)(x < 1 ? 1 : x > 255 ? 255 : x); }
    for (uint64_t at = 0, i = 0; i < 4 && at + 17 <= 416; i++) { int m = 0; for (int z = 1; z < 17; z++) m += codes[at + (uint64_t)z]; if (at + 17 + (uint64_t)m > 416 || jp_huff(&h[(codes[at] >> 4) * 2 + (codes[at] & 1)], codes + at + 1, codes + at + 17, m)) { rc = vu_fail(k->err, k->errlen, VU_E_DATA, "the tables for JPEG are damaged"); goto out; } at += 17 + (uint64_t)m; }
    wjb_put(&b, "\xFF\xD8\xFF\xE0\0\x10JFIF\0\1\1\0\0\1\0\1\0\0", 20);
    if (how->notes) {
        const MdiNotes *t = how->notes; static const char x[] = "http://ns.adobe.com/xap/1.0/";
        if (t->exif.n && t->exif.n <= 65527) { wjb_put(&b, "\xFF\xE1", 2); xfo_put(&b, t->exif.n + 8, 2, 1); wjb_put(&b, "Exif\0\0", 6); wjb_put(&b, t->exif.p, t->exif.n); }
        if (t->xmp.n && t->xmp.n + sizeof x + 2 <= 65535) { wjb_put(&b, "\xFF\xE1", 2); xfo_put(&b, t->xmp.n + sizeof x + 2, 2, 1); wjb_put(&b, x, sizeof x); wjb_put(&b, t->xmp.p, t->xmp.n); }
        const uint64_t parts = (t->icc.n + 65518) / 65519; for (uint64_t i = 0; i < parts && parts < 256; i++) { const uint64_t m = t->icc.n - i * 65519 < 65519 ? t->icc.n - i * 65519 : 65519; wjb_put(&b, "\xFF\xE2", 2); xfo_put(&b, m + 16, 2, 1); wjb_put(&b, "ICC_PROFILE\0", 12); xfo_put(&b, i + 1, 1, 1); xfo_put(&b, parts, 1, 1); wjb_put(&b, t->icc.p + i * 65519, m); }
    }
    for (uint32_t i = 0; i < (nc == 3 ? 2u : 1u); i++) { wjb_put(&b, "\xFF\xDB\0\x43", 4); xfo_put(&b, i, 1, 1); wjb_put(&b, q + 64 * i, 64); }
    wjb_put(&b, "\xFF\xC0", 2); xfo_put(&b, 8 + 3 * nc, 2, 1); xfo_put(&b, 8, 1, 1); xfo_put(&b, o.h, 2, 1); xfo_put(&b, o.w, 2, 1); xfo_put(&b, nc, 1, 1); for (uint32_t i = 0; i < nc; i++) { xfo_put(&b, i + 1, 1, 1); xfo_put(&b, i ? 0x11 : two * 17, 1, 1); xfo_put(&b, i > 0, 1, 1); }
    wjb_put(&b, "\xFF\xC4", 2); xfo_put(&b, 418, 2, 1); wjb_put(&b, codes, 416); wjb_put(&b, "\xFF\xDA", 2); xfo_put(&b, 6 + 2 * nc, 2, 1); xfo_put(&b, nc, 1, 1); for (uint32_t i = 0; i < nc; i++) { xfo_put(&b, i + 1, 1, 1); xfo_put(&b, i ? 0x11 : 0, 1, 1); }
    xfo_put(&b, 0x3F00, 3, 1); mdk_put(k, b.p, b.n);
    for (uint32_t y = 0; y < o.h && !rc; y += M) {
        const uint32_t m = o.h - y < M ? o.h - y : M; const size_t line = (size_t)o.w * o.ch; for (uint32_t i = 0; i < m && !rc; i++) if (!(rc = mdi_next(&o))) memcpy(row + i * line, o.line, line);
        for (uint32_t x = 0; x < o.w && !rc; x += M) {
            double s[3][256], part[64];
            if (w.cap - w.n < 4096) { const uint64_t cap = w.cap * 2 + 65536; uint8_t *r = (uint8_t *)realloc(w.p, (size_t)cap); if (!r) { rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory"); break; } w.p = r; w.cap = cap; }
            for (uint32_t i = 0; i < M; i++) for (uint32_t j = 0; j < M; j++) {
                const uint8_t *p = row + (i < m ? i : m - 1) * line + (size_t)(x + j < o.w ? x + j : o.w - 1) * o.ch; const uint32_t c = i * M + j; if (nc == 1) { s[0][c] = p[0] - 128.0; continue; }
                s[0][c] = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2] - 128; s[1][c] = -0.168735892 * p[0] - 0.331264108 * p[1] + 0.5 * p[2]; s[2][c] = 0.5 * p[0] - 0.418687589 * p[1] - 0.081312411 * p[2];
            }
            for (uint32_t c = 0; c < two * two; c++) { for (uint32_t i = 0; i < 64; i++) part[i] = s[0][(c / two * 8 + i / 8) * M + c % two * 8 + i % 8]; xfo_block(&w, C, part, q, &h[0], &h[2], &was[0]); }
            for (uint32_t c = 1; c < nc; c++) { for (uint32_t i = 0; i < 64; i++) { if (two == 1) { part[i] = s[c][i]; continue; } const uint32_t e = i / 8 * 2 * M + i % 8 * 2; part[i] = (s[c][e] + s[c][e + 1] + s[c][e + M] + s[c][e + M + 1]) / 4; } xfo_block(&w, C, part, q + 64, &h[1], &h[3], &was[c]); }
        }
        if (w.n) mdk_put(k, w.p, w.n);
        w.n = 0;                                                      /* the bits that make no whole byte yet stay in w */
    }
    if (!rc) { if (w.have) xfo_jbits(&w, 127, 8 - w.have); mdk_put(k, w.p, w.n); mdk_put(k, "\xFF\xD9", 2); }
out:
    mdi_out_close(&o); free(dict); free(row); free(h); free(w.p); free(b.p); return rc ? rc : k->rc;
}
/* ---- TIFF: strips packed one by one. Over 4 GB it becomes a BigTIFF, whose places have 8 bytes */
static int mdi_tiff_out(const MdiView *v, const MdiHow *how, uint32_t bits, MdaSink *k) {
    MdiOut o; int rc = mdi_out_open(&o, v, bits, k); if (rc) { mdi_out_close(&o); return rc; }
    const uint64_t line = (uint64_t)o.w * o.ch * bits / 8; const uint32_t rows = line > 1u << 20 ? 1 : (uint32_t)((1u << 20) / line), strips = (o.h + rows - 1) / rows; const int big = line * o.h > 0xE0000000ull, w = big ? 8 : 4; uint64_t *at = (uint64_t *)edit_xcalloc((size_t)strips * 16), *len = at + strips; uLongf cap = compressBound((uLong)(line * rows)); uint8_t *raw = (uint8_t *)malloc((size_t)(line * rows)), *z = (uint8_t *)malloc((size_t)cap); if (!raw || !z) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory");
    if (big) mdk_put(k, "MM\0+\0\x08\0\0\0\0\0\0\0\0\0\0", 16); else mdk_put(k, "MM\0*\0\0\0\0", 8);
    for (uint32_t s = 0; s < strips && !rc && !k->rc; s++) { const uint32_t m = o.h - s * rows < rows ? o.h - s * rows : rows; for (uint32_t i = 0; i < m && !rc; i++) if (!(rc = mdi_next(&o))) memcpy(raw + line * i, o.line, (size_t)line); uLongf n = cap; if (!rc && compress2(z, &n, raw, (uLong)(line * m), 4) != Z_OK) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory"); at[s] = mdk_at(k); len[s] = n; if (!rc) mdk_put(k, z, n); if (n & 1) mdk_num(k, 0, 1, 0); }
    if (!rc) {
        /* tag, type, how many, where. Camera data: what TIFF itself has names for goes into the directory, the rest behind it as it is */
        typedef struct { uint32_t tag, type; uint64_t n; WJBuf v; } One; One e[40]; uint32_t ne = 0; memset(e, 0, sizeof e); const uint32_t ink = mdi_ink(o.ch), wide = big ? 16 : 4;
#define MDI_ENT(T, Y, N) (e[ne].tag = (T), e[ne].type = (Y), e[ne].n = (N), &e[ne++].v)
#define MDI_ONE(T, Y, V) xfo_put(MDI_ENT(T, Y, 1), (V), (Y) == 3 ? 2 : 4, 1)
        MDI_ONE(256, 4, o.w); MDI_ONE(257, 4, o.h); { WJBuf *q = MDI_ENT(258, 3, o.ch); for (uint32_t i = 0; i < o.ch; i++) xfo_put(q, bits, 2, 1); } MDI_ONE(259, 3, 8); MDI_ONE(262, 3, ink == 1 ? 1 : 2);
        { WJBuf *q = MDI_ENT(273, big ? wide : 4, strips); for (uint32_t i = 0; i < strips; i++) xfo_put(q, at[i], w, 1); } MDI_ONE(277, 3, o.ch); MDI_ONE(278, 4, rows); { WJBuf *q = MDI_ENT(279, big ? wide : 4, strips); for (uint32_t i = 0; i < strips; i++) xfo_put(q, len[i], w, 1); } MDI_ONE(284, 3, 1);
        if (ink < o.ch) MDI_ONE(338, 3, 2);
        const MdiNotes *t = how->notes;
        if (t && t->xmp.n) wjb_put(MDI_ENT(700, 1, t->xmp.n), t->xmp.p, t->xmp.n);
        if (t && t->icc.n) wjb_put(MDI_ENT(34675, 7, t->icc.n), t->icc.p, t->icc.n);
        if (t && t->exif.n) {
            static const uint16_t names[] = {270, 271, 272, 305, 306, 315, 33432}; const uint8_t *x = t->exif.p; const int xb = x[0] == 'M'; const uint64_t dir = xfo_32(x + 4, xb); uint32_t type, count; const uint8_t *q;
            for (size_t i = 0; i < sizeof names / sizeof *names; i++) if ((q = xfo_tag(x, t->exif.n, xb, dir, names[i], &type, &count)) != NULL && type == 2) wjb_put(MDI_ENT(names[i], 2, count), q, count);
            for (int i = 0; i < 2 && !big; i++) {                     /* these two directories are written behind the points, with their places counted from the beginning of this file */
                const uint32_t tag = i ? 0x8825 : 0x8769; const uint64_t sub = xfo_first(x, t->exif.n, xb, dir, tag, 0); if (!sub) continue;
                if (mdk_at(k) & 1) mdk_num(k, 0, 1, 0);
                const uint64_t base = mdk_at(k); WJBuf d = {NULL, 0, 0}; const uint32_t to = mdi_dir(x, t->exif.n, xb, sub, NULL, 0, 1, 1, base, &d); if (to) { mdk_put(k, d.p, d.n); MDI_ONE(tag, 4, base + to - 1); } free(d.p);
            }
        }
        for (uint32_t i = 1; i < ne; i++) for (uint32_t j = i; j && e[j - 1].tag > e[j].tag; j--) { const One x = e[j]; e[j] = e[j - 1]; e[j - 1] = x; }      /* they stand in the order of their numbers */
        uint64_t *place = (uint64_t *)edit_xcalloc(ne * sizeof *place); const uint64_t in = big ? 8 : 4; for (uint32_t i = 0; i < ne; i++) if (e[i].v.n > in) { if (mdk_at(k) & 1) mdk_num(k, 0, 1, 0); place[i] = mdk_at(k); mdk_put(k, e[i].v.p, e[i].v.n); }
        while (mdk_at(k) & 7) mdk_num(k, 0, 1, 0);
        const uint64_t dir = mdk_at(k); mdk_num(k, ne, big ? 8 : 2, 1); for (uint32_t i = 0; i < ne; i++) { mdk_num(k, e[i].tag, 2, 1); mdk_num(k, e[i].type, 2, 1); mdk_num(k, e[i].n, w, 1); if (place[i]) mdk_num(k, place[i], w, 1); else { mdk_put(k, e[i].v.p, e[i].v.n); mdk_num(k, 0, (int)(in - e[i].v.n), 1); } free(e[i].v.p); }
        mdk_num(k, 0, w, 1); mdk_patch(k, big ? 8 : 4, dir, w, 1); free(place);
#undef MDI_ENT
#undef MDI_ONE
    }
    mdi_out_close(&o); free(at); free(raw); free(z); return rc ? rc : k->rc;
}
/* ---- without packing, or with a simple one: BMP, PPM, PGM, PAM, farbfeld, QOI, TGA */
static int mdi_flat_out(const MdiView *v, const char *as, uint32_t bits, MdaSink *k) {
    const int ff = !strcmp(as, "farbfeld"), qoi = !strcmp(as, "qoi"), tga = !strcmp(as, "tga"), bmp = !strcmp(as, "bmp"); MdiOut o; int rc = mdi_out_open(&o, v, ff ? 16 : qoi || tga || bmp ? 8 : bits, k); if (rc) { mdi_out_close(&o); return rc; }
    const uint32_t w = o.w, h = o.h, ch = o.ch, ink = mdi_ink(ch), b = o.bits / 8; const uint64_t line = (uint64_t)w * ch * b; char t[160]; uint8_t *d = (uint8_t *)malloc((size_t)w * 8 + 16); if (!d) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory");
    const uint32_t out = bmp ? ink < ch ? 4 : 3 : tga ? ch == 1 ? 1 : ink < ch ? 4 : 3 : 4; const uint64_t bl = bmp ? ((uint64_t)w * out + 3) / 4 * 4 : 0;
    if (!rc && ((tga && (w > 65535 || h > 65535)) || (bmp && bl * h > 0xF0000000ull))) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "the picture is too large for a .%s file", as);
    if (rc) { free(d); mdi_out_close(&o); return rc; }
    if (ff) { mdk_put(k, "farbfeld", 8); mdk_num(k, w, 4, 1); mdk_num(k, h, 4, 1); }
    else if (qoi) { mdk_put(k, "qoif", 4); mdk_num(k, w, 4, 1); mdk_num(k, h, 4, 1); mdk_num(k, ink < ch ? 4 : 3, 1, 0); mdk_num(k, 0, 1, 0); }
    else if (tga) { mdk_num(k, ch == 1 ? 0x30000 : 0x20000, 8, 0); mdk_num(k, 0, 4, 0); mdk_num(k, w, 2, 0); mdk_num(k, h, 2, 0); mdk_num(k, 8 * out, 1, 0); mdk_num(k, 0x20 | (out == 4 ? 8 : 0), 1, 0); }      /* from the top */
    else if (bmp) { const uint32_t head = out == 4 ? 108 : 40; mdk_put(k, "BM", 2); mdk_num(k, 14 + head + bl * h, 4, 0); mdk_num(k, 0, 4, 0); mdk_num(k, 14 + head, 4, 0); mdk_num(k, head, 4, 0); mdk_num(k, w, 4, 0); mdk_num(k, 0u - h, 4, 0); mdk_num(k, 1, 2, 0); mdk_num(k, 8 * out, 2, 0); mdk_num(k, out == 4 ? 3 : 0, 4, 0); mdk_num(k, bl * h, 4, 0); mdk_num(k, 2835, 4, 0); mdk_num(k, 2835, 4, 0); mdk_num(k, 0, 8, 0); if (out == 4) { mdk_num(k, 0xFF0000, 4, 0); mdk_num(k, 0xFF00, 4, 0); mdk_num(k, 0xFF, 4, 0); mdk_num(k, 0xFF000000u, 4, 0); mdk_put(k, "BGRs", 4); for (int i = 0; i < 6; i++) mdk_num(k, 0, 8, 0); } }
    else if (!strcmp(as, "pam")) { const int n = snprintf(t, sizeof t, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH %u\nMAXVAL %u\nTUPLTYPE %s\nENDHDR\n", w, h, ch, b == 1 ? 255 : 65535, ch == 1 ? "GRAYSCALE" : ch == 2 ? "GRAYSCALE_ALPHA" : ch == 3 ? "RGB" : "RGB_ALPHA"); mdk_put(k, t, (uint64_t)n); }
    else { const int n = snprintf(t, sizeof t, "P%c\n%u %u\n%u\n", ch == 1 ? '5' : '6', w, h, b == 1 ? 255 : 65535); mdk_put(k, t, (uint64_t)n); }      /* the caller has put it on white: no holes there */
    uint8_t seen[64][4], was[4] = {0, 0, 0, 255}; uint32_t run = 0; memset(seen, 0, sizeof seen);
    for (uint32_t y = 0; y < h && !rc; y++) {
        if ((rc = mdi_next(&o))) break;
        const uint8_t *s = o.line; if (!ff && !qoi && !tga && !bmp) { mdk_put(k, s, line); continue; }
        if (ff) { for (uint32_t x = 0; x < w; x++, s += 2 * ch) { uint8_t *q = d + 8ull * x; for (uint32_t c = 0; c < 3; c++) memcpy(q + 2 * c, s + (ink == 1 ? 0 : 2 * c), 2); if (ink < ch) memcpy(q + 6, s + 2 * ink, 2); else q[6] = q[7] = 255; } mdk_put(k, d, 8ull * w); continue; }
        if (!qoi) { memset(d + (uint64_t)w * out, 0, 4); for (uint32_t x = 0; x < w; x++, s += ch) { uint8_t *q = d + (uint64_t)x * out; if (out == 1) { q[0] = s[0]; continue; } q[0] = s[ink == 1 ? 0 : 2]; q[1] = s[ink == 1 ? 0 : 1]; q[2] = s[0]; if (out == 4) q[3] = s[ink]; } mdk_put(k, d, bmp ? bl : (uint64_t)w * out); continue; }
        for (uint32_t x = 0; x < w; x++, s += ch) {
            const uint8_t c[4] = {s[0], s[ink == 1 ? 0 : 1], s[ink == 1 ? 0 : 2], ink < ch ? s[ink] : 255}; const int last = y + 1 == h && x + 1 == w;
            if (!memcmp(c, was, 4)) { if (++run == 62 || last) { mdk_num(k, 0xC0 | (run - 1), 1, 0); run = 0; } continue; }
            if (run) { mdk_num(k, 0xC0 | (run - 1), 1, 0); run = 0; }
            const uint32_t i = (c[0] * 3u + c[1] * 5u + c[2] * 7u + c[3] * 11u) % 64; const int r = (int8_t)(c[0] - was[0]), g = (int8_t)(c[1] - was[1]), l = (int8_t)(c[2] - was[2]), rg = r - g, lg = l - g;
            if (!memcmp(seen[i], c, 4)) mdk_num(k, i, 1, 0);
            else {
                memcpy(seen[i], c, 4);
                if (c[3] != was[3]) { mdk_num(k, 255, 1, 0); mdk_put(k, c, 4); } else if (r >= -2 && r < 2 && g >= -2 && g < 2 && l >= -2 && l < 2) mdk_num(k, 64u | (uint32_t)(r + 2) << 4 | (uint32_t)(g + 2) << 2 | (uint32_t)(l + 2), 1, 0);
                else if (g >= -32 && g < 32 && rg >= -8 && rg < 8 && lg >= -8 && lg < 8) { mdk_num(k, 128u | (uint32_t)(g + 32), 1, 0); mdk_num(k, (uint32_t)(rg + 8) << 4 | (uint32_t)(lg + 8), 1, 0); } else { mdk_num(k, 254, 1, 0); mdk_put(k, c, 3); }
            }
            memcpy(was, c, 4);
        }
    }
    if (qoi) mdk_put(k, "\0\0\0\0\0\0\0\1", 8);
    if (tga) { mdk_num(k, 0, 8, 0); mdk_put(k, "TRUEVISION-XFILE.\0", 18); }
    free(d); mdi_out_close(&o); return rc ? rc : k->rc;
}
/* the writers of db/exec that want all at once: pictures (one after the other, all of one size) as their numbers. give fills in view k */
typedef int (*MdiGive)(void *who, uint32_t k, MdiView *v, char *err, size_t errlen);
static int mdi_whole_out(MdiGive give, void *who, uint32_t many, double fps, const char *as, WJBuf *out, char *err, size_t errlen) {
    XMem m; XCtx c; XGim g; XVal r = xv_null(); MdiView v; const XGim like = {.file = 1, .top = 255, .whole = 1}; int rc; uint32_t w, h, ch; memset(&m, 0, sizeof m); memset(&c, 0, sizeof c); m.max = MDA_ROOM; c.mem = &m; c.err = err; c.errlen = errlen; if ((rc = give(who, 0, &v, err, errlen))) return rc;
    mdi_size(&v, v.n, &w, &h, &ch); if ((double)w * h * ch * many * 8 > (double)MDA_ROOM * 0.8) return vu_fail(err, errlen, VU_E_LIMIT, "%u picture%s of %u x %u are too much for a .%s file here", many, many > 1 ? "s" : "", w, h, as);
    float *f = (float *)malloc((size_t)w * MDI_LINES * ch * sizeof *f); if (!f || xg_new(&c, &like, w, h, ch, many, &g)) rc = VU_E_LIMIT;
    for (uint32_t k = 0; k < many && !rc; k++) {
        if (k && (rc = give(who, k, &v, err, errlen))) break;
        for (uint32_t y = 0; y < h && !rc; y += MDI_LINES) { const uint32_t n = h - y < MDI_LINES ? h - y : MDI_LINES; if (mdi_rect(&v, v.n, 0, y, w, n, f)) { rc = vu_fail(err, errlen, VU_E_LIMIT, "out of memory"); break; } double *d = xi_at(&g, k, y, 0); for (uint64_t i = 0; i < (uint64_t)w * n * ch; i++) d[i] = floor((f[i] < 0 ? 0 : f[i] > 1 ? 1 : f[i]) * 255.0 + 0.5); }
    }
    free(f); g.film = many > 1; g.fps = fps; g.flat = ch == 1;
    if (!rc && (!strcmp(as, "gif") ? xfo_gif_out(&c, &g, 256, &r) : !strcmp(as, "webp") ? xfo_webp_out(&c, &g, &r) : xfo_tiff_out(&c, &g, &r))) rc = c.code ? c.code : VU_E_LIMIT;
    if (!rc) wjb_put(out, r.v.p, r.n);
    xm_free(&m); return rc;
}
static int mdi_webp_notes(const MdiNotes *t, uint32_t w, uint32_t h, WJBuf *b) {      /* notes go into the finished file; its head says which ones there are */
    if (!t || (!t->exif.n && !t->icc.n && !t->xmp.n) || b->n < 30) return 0;
    WJBuf o = {NULL, 0, 0}; uint64_t at = 12, d, len; const uint8_t *name; uint32_t flags = 0, clear = 0; wjb_put(&o, b->p, 12);
    while (xfo_chunk(b->p, b->n, &at, &name, &d, &len)) { if (!memcmp(name, "VP8X", 4) && len) flags = b->p[d]; if (!memcmp(name, "VP8L", 4) && len > 4) clear |= b->p[d + 4] >> 4 & 1; }
    wjb_put(&o, "VP8X", 4); xfo_put(&o, 10, 4, 0); xfo_put(&o, flags | (clear ? 16 : 0) | (t->icc.n ? 32 : 0) | (t->exif.n ? 8 : 0) | (t->xmp.n ? 4 : 0), 4, 0); xfo_put(&o, w - 1, 3, 0); xfo_put(&o, h - 1, 3, 0);
#define MDI_RIFF(N, B) if ((B).n) { wjb_put(&o, N, 4); xfo_put(&o, (B).n, 4, 0); wjb_put(&o, (B).p, (B).n); if ((B).n & 1) xfo_put(&o, 0, 1, 0); }
    MDI_RIFF("ICCP", t->icc)
    for (at = 12; xfo_chunk(b->p, b->n, &at, &name, &d, &len);) { if (!memcmp(name, "VP8X", 4)) continue; wjb_put(&o, name, 4); xfo_put(&o, len, 4, 0); wjb_put(&o, b->p + d, len); if (len & 1) xfo_put(&o, 0, 1, 0); }
    MDI_RIFF("EXIF", t->exif) MDI_RIFF("XMP ", t->xmp)
#undef MDI_RIFF
    xfo_patch(&o, 4, (uint32_t)(o.n - 8)); free(b->p); *b = o; return 1;
}
static int mdi_give_one(void *who, uint32_t k, MdiView *v, char *err, size_t errlen) { (void)k; (void)err; (void)errlen; *v = *(const MdiView *)who; return VU_OK; }
/* the notes that this format has a place for; the others are lost */
static int mdi_holds(const char *as) { return !strcmp(as, "png") || !strcmp(as, "apng") || !strcmp(as, "jpeg") || !strcmp(as, "webp") || !strcmp(as, "tiff"); }
static int mdi_out(const MdiView *in, const MdiHow *how, MdaSink *k) {
    MdiView v = *in; MdiStage *s = (MdiStage *)edit_xmalloc(((size_t)in->n + 1) * sizeof *s); uint32_t w, h, ch; const char *as = how->as; const uint32_t bits = in->px->bits; int rc; mdi_size(in, in->n, &w, &h, &ch); if (in->n) memcpy(s, in->s, in->n * sizeof *s);
    v.s = s; if ((ch == 2 || ch == 4) && (!strcmp(as, "jpeg") || !strcmp(as, "ppm"))) { MdiStage *e = &s[v.n++]; memset(e, 0, sizeof *e); e->op = MDI_SOLID; e->w = w; e->h = h; e->ch = ch - 1; }      /* what is seen through becomes white there */
    if (!strcmp(as, "png")) rc = mdi_png_out(&v, how, bits, k); else if (!strcmp(as, "jpeg")) rc = mdi_jpeg_out(&v, how, k); else if (!strcmp(as, "tiff")) rc = mdi_tiff_out(&v, how, bits, k);
    else if (!strcmp(as, "gif") || !strcmp(as, "webp")) { WJBuf b = {NULL, 0, 0}; if (!(rc = mdi_whole_out(mdi_give_one, &v, 1, 0, as, &b, k->err, k->errlen))) { if (as[0] == 'w') (void)mdi_webp_notes(how->notes, w, h, &b); mdk_put(k, b.p, b.n); rc = k->rc; } free(b.p); }
    else rc = mdi_flat_out(&v, as, bits, k);
    free(s); return rc;
}
