/* source.c: from the file to pixels. Part of ../media.c
 *
 * Ordinary pictures go through the decoders that queries use. Large ones, and formats that those do not know, are read here line by line into a room, so their size is bounded by the disk and not by the memory.
 * All of these formats are open and free of patents: PNG, TIFF, BMP, PNM and PAM, PFM, QOI, TGA, farbfeld, PCX, SGI, Sun raster, ICO and CUR, Radiance HDR, and JPEG with Huffman codes (baseline). */
#define MDI_PLAIN (64ull << 20)                                       /* so many numbers at most go through the decoders of queries, which take 8 bytes for each */
#define MDI_MOST (1ull << 38)                                         /* a picture has at most so many bytes when it is unpacked */

typedef struct { const uint8_t *p; uint64_t n; char *err; size_t errlen; const char *format; MdiPix *o; uint8_t *line; } MdiIn;
static int mdi_bad(const MdiIn *in) { return vu_fail(in->err, in->errlen, VU_E_DATA, "the %s file is damaged, or of a kind that is not read here", in->format); }
static int mdi_begin(MdiIn *in, uint32_t w, uint32_t h, uint32_t ch, uint32_t bits) {
    if (!w || !h || w > MDI_SIDE || h > MDI_SIDE || !ch || ch > 4) return mdi_bad(in);
    const uint64_t line = (uint64_t)w * ch * bits / 8, all = line * h; if (all > MDI_MOST) return vu_fail(in->err, in->errlen, VU_E_LIMIT, "the picture is too large: %u x %u", w, h);
    if (all / 2000 > in->n + 65536) return mdi_bad(in);               /* nothing is packed that tightly: a head that lies */
    memset(in->o, 0, sizeof *in->o); in->o->w = w; in->o->h = h; in->o->ch = ch; in->o->bits = bits; in->line = (uint8_t *)edit_xcalloc((size_t)line + 8); return mdr_fits(all, in->err, in->errlen);
}
static int mdi_line(MdiIn *in) { return mdr_put(&in->o->r, in->line, (uint64_t)in->o->w * in->o->ch * in->o->bits / 8, in->err, in->errlen); }
static void mdi_put16(uint8_t *p, uint32_t v) { const uint16_t u = (uint16_t)v; memcpy(p, &u, 2); }
/* lines that stand from the bottom to the top in the file are given by their number: `get` puts line y into in->line */
static int mdi_lines(MdiIn *in, int (*get)(MdiIn *in, void *who, uint32_t y), void *who) { for (uint32_t y = 0; y < in->o->h; y++) { int rc = get(in, who, y); if (!rc) rc = mdi_line(in); if (rc) return rc; } return VU_OK; }

/* ---- PNG without interlacing */
static int mdi_png(MdiIn *in) {
    static const uint8_t many[7] = {1, 0, 3, 3, 2, 0, 4}; const uint8_t *p = in->p, *e = p + in->n, *q, *pal = NULL, *trns = NULL; uint32_t npal = 0, ntrns = 0; const uint32_t w = xg_b32(p + 16), h = xg_b32(p + 20), bits = p[24], type = p[25];
    if (type > 6 || !many[type] || p[28] || (bits != 8 && bits != 16 && (type != 0 && type != 3)) || (type == 3 && bits > 8) || !bits || bits > 16 || (bits & (bits - 1))) return p[28] == 1 ? vu_fail(in->err, in->errlen, VU_E_LIMIT, "an interlaced PNG file of this size is not read here") : mdi_bad(in);
    for (q = p + 8; e - q >= 12;) { const uint64_t len = xg_b32(q); if (len > (uint64_t)(e - q) - 12 || !memcmp(q + 4, "IDAT", 4)) break; if (!memcmp(q + 4, "PLTE", 4)) { pal = q + 8; npal = (uint32_t)len / 3; } if (!memcmp(q + 4, "tRNS", 4)) { trns = q + 8; ntrns = (uint32_t)len; } q += len + 12; }
    if (type == 3 && !pal) return mdi_bad(in);
    const uint32_t c = many[type], ch = c + (trns && type != 4 && type != 6), bpp = c * bits < 8 ? 1 : c * bits / 8; const uint64_t line = ((uint64_t)w * c * bits + 7) / 8; int rc = mdi_begin(in, w, h, ch, bits == 16 ? 16 : 8); if (rc) return rc;
    uint8_t *two = (uint8_t *)edit_xcalloc((size_t)line * 2 + 2), *now = two, *up = two + line + 1; uint64_t have = 0; uint32_t y = 0; z_stream z; memset(&z, 0, sizeof z); if (inflateInit(&z) != Z_OK) { free(two); return VU_E_LIMIT; }
    for (int end = Z_OK; !rc && y < h && end == Z_OK && e - q >= 12;) {
        const uint64_t len = xg_b32(q); if (len > (uint64_t)(e - q) - 12) break;
        if (memcmp(q + 4, "IDAT", 4)) break;
        z.next_in = (Bytef *)(uintptr_t)(q + 8); z.avail_in = (uInt)len; q += len + 12;
        while (!rc && y < h && end == Z_OK) {
            z.next_out = now + have; z.avail_out = (uInt)(line + 1 - have); end = inflate(&z, Z_NO_FLUSH); have = line + 1 - z.avail_out; if (end == Z_BUF_ERROR) end = Z_OK; if (end != Z_OK && end != Z_STREAM_END) break;
            if (have < line + 1) break;                               /* more of it is in the next piece */
            const int f = now[0]; uint8_t *x = now + 1; const uint8_t *u = up + 1; if (f > 4) { rc = mdi_bad(in); break; }
            for (uint64_t k = 0; k < line; k++) {
                const int a = k >= bpp ? x[k - bpp] : 0, b = u[k], g = k >= bpp ? u[k - bpp] : 0; int s = 0;
                if (f == 1) s = a; else if (f == 2) s = b; else if (f == 3) s = (a + b) >> 1; else if (f == 4) { const int t = a + b - g, pa = abs(t - a), pb = abs(t - b), pc = abs(t - g); s = pa <= pb && pa <= pc ? a : pb <= pc ? b : g; }
                x[k] = (uint8_t)(x[k] + s);
            }
            for (uint32_t j = 0; j < w && !rc; j++) {
                uint32_t v[4] = {0}; for (uint32_t i = 0; i < c; i++) { const uint64_t s = (uint64_t)j * c + i; v[i] = bits == 8 ? x[s] : bits == 16 ? xg_b16(x + 2 * s) : x[s * bits / 8] >> (8 - bits - s * bits % 8) & ((1u << bits) - 1); }
                uint8_t *d = in->line + (uint64_t)j * ch * (bits == 16 ? 2 : 1);
                if (type == 3) { if (v[0] >= npal) { rc = mdi_bad(in); break; } memcpy(d, pal + 3 * v[0], 3); if (ch == 4) d[3] = v[0] < ntrns ? trns[v[0]] : 255; continue; }
                if (ch > c) { int same = ntrns >= 2 * c; for (uint32_t i = 0; same && i < c; i++) same = xg_b16(trns + 2 * i) == v[i]; v[c] = same ? 0 : bits == 16 ? 65535 : 255; }
                for (uint32_t i = 0; i < ch; i++) { if (bits == 16) mdi_put16(d + 2 * i, v[i]); else d[i] = (uint8_t)(bits < 8 && i < c ? v[i] * 255 / ((1u << bits) - 1) : v[i]); }
            }
            if (!rc) rc = mdi_line(in);
            { uint8_t *t = now; now = up; up = t; } have = 0; y++;
        }
    }
    inflateEnd(&z); free(two); return rc ? rc : y < h ? mdi_bad(in) : VU_OK;
}

/* ---- TIFF: strip by strip, with the decoder of queries for each row of strips or tiles */
static int mdi_tiff(MdiIn *in) {
    const uint8_t *p = in->p; const int big = p[0] == 'M'; XfoTiff t; if (xfo_tiff_head(p, in->n, big, xfo_32(p + 4, big), &t)) return mdi_bad(in);
    if (t.planar == 2 && t.spp > 1) return vu_fail(in->err, in->errlen, VU_E_LIMIT, "a TIFF file of this size with a plane for each colour is not read here");
    if (t.sf == 3) return vu_fail(in->err, in->errlen, VU_E_LIMIT, "a TIFF file of this size with floating point numbers is not read here");
    const uint32_t bits = t.bits > 8 ? 16 : 8, across = (t.w + t.tw - 1) / t.tw, down = (t.h + t.th - 1) / t.th, wo = xfo_size[t.toff], wc = xfo_size[t.tcnt]; int rc = mdi_begin(in, t.w, t.h, t.ch, bits); if (rc) return rc;
    if ((uint64_t)across * down > t.noff || (uint64_t)across * down > t.ncnt) return mdi_bad(in);
    if ((uint64_t)t.w * t.ch * t.th > MDI_PLAIN * 2) return vu_fail(in->err, in->errlen, VU_E_LIMIT, "this TIFF file is one piece that is too large");
    double *v = (double *)malloc((size_t)t.w * t.th * t.ch * sizeof *v); if (!v) return vu_fail(in->err, in->errlen, VU_E_LIMIT, "out of memory");
    for (uint32_t k = 0; k < down && !rc; k++) {
        XfoTiff one = t; const uint64_t first = (uint64_t)k * across; one.h = t.h - k * t.th < t.th ? t.h - k * t.th : t.th; one.off = t.off + first * wo; one.cnt = t.cnt + first * wc; one.noff = one.ncnt = across;
        if (xfo_tiff_one(p, in->n, big, &one, v)) { rc = mdi_bad(in); break; }
        for (uint32_t i = 0; i < one.h && !rc; i++) {
            const double *s = v + (uint64_t)i * t.w * t.ch; for (uint64_t j = 0; j < (uint64_t)t.w * t.ch; j++) { const double x = s[j] < 0 ? 0 : s[j]; if (bits == 8) in->line[j] = (uint8_t)(x > 255 ? 255 : x + 0.5); else mdi_put16(in->line + 2 * j, (uint32_t)(x > 65535 ? 65535 : x + 0.5)); }
            rc = mdi_line(in);
        }
    }
    free(v); return rc;
}

/* ---- JPEG with one scan of Huffman codes. The colours lie in rooms of their own until all is read, because those with fewer points are drawn out over their neighbours */
static int mdi_jpeg(MdiIn *in) {
    const uint8_t *p = in->p; Jpeg *j = (Jpeg *)edit_xcalloc(sizeof *j); MdaRoom plane[4]; uint64_t at = 0, from, to; int k, adobe = -1, rc = VU_OK, seen = 0; uint32_t w = 0, h = 0; int16_t *co[4] = {0}; uint8_t *px[4] = {0}; memset(plane, 0, sizeof plane);
    while (!rc && !seen && (k = jp_marker(p, in->n, &at, &from, &to)) > 0 && k != 0xD9) {
        if (k == 0xEE && to - from >= 12 && !memcmp(p + from, "Adobe", 5)) adobe = p[from + 11];
        if (k == 0xC0 || k == 0xC1) { if (to - from < 6) { rc = mdi_bad(in); break; } h = xg_b16(p + from + 1); w = xg_b16(p + from + 3); }
        if (k == 0xC2) { rc = vu_fail(in->err, in->errlen, VU_E_LIMIT, "a progressive JPEG file of this size is not read here"); break; }
        if (jp_tables(j, k, p + from, to - from) && !((k == 0xC0 || k == 0xC1) && j->nc && j->my && j->c[j->nc - 1].rows)) { rc = mdi_bad(in); break; }      /* it refuses sizes that do not fit into memory; all is filled in then */
        if (k != 0xDA) continue;
        JpScan s; JpIn b = {p + at, p + in->n, 0, 0, 0}; int32_t pred[4] = {0}; uint32_t run = 0, mark = 0, u = 0; seen = 1;
        if (!w || !h || !j->nc || j->prog || jp_scan_head(j, p + from, to - from, &s) || s.nc != j->nc) { rc = vu_fail(in->err, in->errlen, VU_E_LIMIT, "a JPEG file of this size is read here when its colours lie in one scan"); break; }
        uint64_t need = 0; for (int i = 0; i < j->nc; i++) need += (uint64_t)j->c[i].w * j->c[i].rows * 64;
        if ((rc = mdr_fits(need + (uint64_t)w * h * 3, in->err, in->errlen))) break;
        for (int i = 0; i < j->nc; i++) { const JpComp *c = &j->c[i]; co[i] = (int16_t *)edit_xmalloc((size_t)c->w * (unsigned)c->v * 128); px[i] = (uint8_t *)edit_xmalloc((size_t)c->w * (unsigned)c->v * 64); }
        for (uint32_t my = 0, bad = 0; my < j->my && !rc; my++) {     /* a row of units at a time; behind damage everything stays grey */
            for (int i = 0; i < j->nc; i++) memset(co[i], 0, (size_t)j->c[i].w * (unsigned)j->c[i].v * 128);
            for (uint32_t mx = 0; mx < j->mx && !bad; mx++, u++) {
                if (j->every && u && u % j->every == 0) {
                    jp_fill(&b); if (b.end - b.p < 2 || b.p[0] != 0xFF || b.p[1] != 0xD0 + (mark & 7)) { bad = 1; break; }
                    b.p += 2; b.acc = 0; b.n = b.over = 0; mark++; memset(pred, 0, sizeof pred);
                }
                for (int i = 0; i < s.nc && !bad; i++) { const int c = s.comp[i], ch = j->c[c].h, cv = j->c[c].v; for (int y = 0; y < ch * cv && !bad; y++) bad = jp_block_in(&b, j, &s, i, co[c] + 64 * ((uint64_t)(unsigned)(y / ch) * j->c[c].w + mx * (unsigned)ch + (unsigned)(y % ch)), &pred[i], &run) != 0 || b.over > b.n; }
            }
            for (int i = 0; i < j->nc && !rc; i++) {
                const JpComp *c = &j->c[i]; const uint64_t line = (uint64_t)c->w * 8; for (uint32_t y = 0; y < (uint32_t)c->v; y++) for (uint32_t x = 0; x < c->w; x++) xg_idct(co[i] + 64 * ((uint64_t)y * c->w + x), j->q[c->tq], px[i] + line * 8 * y + 8 * (uint64_t)x, line);
                rc = mdr_put(&plane[i], px[i], line * 8 * (unsigned)c->v, in->err, in->errlen);
            }
        }
    }
    const int nc = j->nc; if (!rc && !seen) rc = mdi_bad(in);
    for (int i = 0; i < nc && !rc; i++) rc = mdr_done(&plane[i], in->err, in->errlen);
    if (!rc) rc = mdi_begin(in, w, h, nc == 1 ? 1 : nc == 2 ? 2 : 3, 8);
    const int rgb = nc == 3 && (adobe == 0 || (adobe < 0 && j->c[0].id == 'R' && j->c[1].id == 'G' && j->c[2].id == 'B'));
    for (uint32_t y = 0; y < h && !rc; y++) {
        for (uint32_t x = 0; x < w; x++) {                            /* the same sums as xg_jpeg in db/exec/media.c */
            double s[4] = {0}; uint8_t *d = in->line + (uint64_t)x * in->o->ch;
            for (int i = 0; i < nc; i++) {
                const JpComp *m = &j->c[i]; const uint8_t *q = plane[i].p; const uint64_t line = (uint64_t)m->w * 8; if (m->h == j->hm && m->v == j->vm) { s[i] = q[line * y + x]; continue; }
                const double gx = (x + 0.5) * m->h / j->hm - 0.5, gy = (y + 0.5) * m->v / j->vm - 0.5, tx = ceil((double)w * m->h / j->hm) - 1, ty = ceil((double)h * m->v / j->vm) - 1, cx = gx < 0 ? 0 : gx > tx ? tx : gx, cy = gy < 0 ? 0 : gy > ty ? ty : gy;
                const uint64_t x1 = (uint64_t)cx, y1 = (uint64_t)cy, x2 = (double)x1 < tx ? x1 + 1 : x1, y2 = (double)y1 < ty ? y1 + 1 : y1; const double ax = cx - (double)x1, ay = cy - (double)y1;
                s[i] = (q[line * y1 + x1] * (1 - ax) + q[line * y1 + x2] * ax) * (1 - ay) + (q[line * y2 + x1] * (1 - ax) + q[line * y2 + x2] * ax) * ay;
            }
            if (nc > 2 && !rgb) {
                double r = s[0], g = s[1], b = s[2]; if (nc == 3 || adobe == 2) { const double cb = s[1] - 128, cr = s[2] - 128; r = s[0] + 1.402 * cr; g = s[0] - 0.344136286 * cb - 0.714136286 * cr; b = s[0] + 1.772 * cb; }
                const double f = nc == 4 ? s[3] / 255 : 1; s[0] = r < 0 ? 0 : r > 255 ? 255 * f : r * f; s[1] = g < 0 ? 0 : g > 255 ? 255 * f : g * f; s[2] = b < 0 ? 0 : b > 255 ? 255 * f : b * f;
            }
            for (uint32_t i = 0; i < in->o->ch; i++) d[i] = (uint8_t)(s[i] + 0.5);
        }
        rc = mdi_line(in);
    }
    for (int i = 0; i < 4; i++) { free(co[i]); free(px[i]); mdr_free(&plane[i]); }
    jp_free(j); return rc;
}

/* ---- the formats without packing, or with a simple one */
typedef struct { uint64_t at, line; uint32_t bits, max; int up, kind; const uint8_t *pal; uint32_t npal; } MdiFlat;
static int mdi_bmp_line(MdiIn *in, void *who, uint32_t y) {
    const MdiFlat *f = (const MdiFlat *)who; const uint32_t w = in->o->w, ch = in->o->ch; const uint8_t *s = in->p + f->at + f->line * (f->up ? in->o->h - 1 - y : y);
    for (uint32_t x = 0; x < w; x++) {
        uint8_t *d = in->line + (uint64_t)x * ch; if (f->bits >= 24) { const uint8_t *q = s + (uint64_t)x * f->bits / 8; d[0] = q[2]; d[1] = q[1]; d[2] = q[0]; if (ch == 4) d[3] = q[3]; continue; }
        if (f->bits == 16) { const uint32_t v = xg_l16(s + 2 * (uint64_t)x); d[0] = (uint8_t)((v >> 10 & 31) * 255 / 31); d[1] = (uint8_t)((v >> 5 & 31) * 255 / 31); d[2] = (uint8_t)((v & 31) * 255 / 31); continue; }
        const uint32_t v = s[(uint64_t)x * f->bits / 8] >> (8 - f->bits - (uint64_t)x * f->bits % 8) & ((1u << f->bits) - 1); if (v >= f->npal) { d[0] = d[1] = d[2] = 0; continue; }
        d[0] = f->pal[4 * v + 2]; d[1] = f->pal[4 * v + 1]; d[2] = f->pal[4 * v];
    }
    return VU_OK;
}
/* a picture as BMP and ICO have it: head at `at`, points at `data` (0: behind the head and the colours). half: ICO, where the height counts the mask too */
static int mdi_dib(MdiIn *in, uint64_t at, uint64_t data, int half) {
    const uint8_t *b = in->p + at; if (at > in->n || in->n - at < 40) return mdi_bad(in);
    const uint32_t size = xg_l32(b), bits = xg_l16(b + 14), pack = xg_l32(b + 16), w = xg_l32(b + 4); const int32_t hh = (int32_t)xg_l32(b + 8); const uint32_t all = hh < 0 ? 0u - (uint32_t)hh : (uint32_t)hh, h = half ? all / 2 : all; uint32_t used = xg_l32(b + 32); MdiFlat f; memset(&f, 0, sizeof f);
    if (size < 40 || size > in->n - at || (pack && !(pack == 3 && bits == 32)) || !(bits == 1 || bits == 4 || bits == 8 || bits == 16 || bits == 24 || bits == 32) || w > MDI_SIDE || h > MDI_SIDE) return mdi_bad(in);
    if (pack == 3) { const uint8_t *m = b + 40; if (in->n - at < 52 || xg_l32(m) != 0xFF0000 || xg_l32(m + 4) != 0xFF00 || xg_l32(m + 8) != 0xFF) return mdi_bad(in); }
    if (bits > 8) used = 0; else if (!used || used > 1u << bits) used = 1u << bits;
    f.pal = b + size; f.npal = used; f.bits = bits; f.up = hh > 0; f.line = ((uint64_t)w * bits + 31) / 32 * 4; f.at = data ? data : at + size + 4ull * used + (pack == 3 && size == 40 ? 12 : 0);
    if (in->n - at - size < 4ull * used || f.at > in->n || f.line * h > in->n - f.at) return mdi_bad(in);
    int solid = 0; if (bits == 32) for (uint64_t k = 0; k < (uint64_t)w * h && !solid; k++) solid = in->p[f.at + 4 * k + 3] != 0;      /* many programs leave the fourth byte at 0 */
    const uint64_t mask = f.at + f.line * h, ml = ((uint64_t)w + 31) / 32 * 4; const int masked = half && !solid && ml * h <= in->n - mask; int rc = mdi_begin(in, w, h, solid || masked ? 4 : 3, 8);
    for (uint32_t y = 0; y < h && !rc; y++) { rc = mdi_bmp_line(in, &f, y); if (masked) { const uint8_t *m = in->p + mask + ml * (h - 1 - y); for (uint32_t x = 0; x < w; x++) in->line[4 * (uint64_t)x + 3] = m[x / 8] >> (7 - x % 8) & 1 ? 0 : 255; } if (!rc) rc = mdi_line(in); }
    return rc;
}
static int mdi_ico(MdiIn *in) {                                       /* the largest of the pictures in it */
    const uint8_t *p = in->p; const uint32_t many = xg_l16(p + 4); uint64_t best = 0, at = 0, len = 0;
    for (uint32_t k = 0; k < many && 22 + 16ull * k <= in->n; k++) { const uint8_t *e = p + 6 + 16ull * k; const uint64_t size = (uint64_t)(e[0] ? e[0] : 256u) * (e[1] ? e[1] : 256u) * 64 + xg_l16(e + 6); if (size > best) { best = size; at = xg_l32(e + 12); len = xg_l32(e + 8); } }
    if (!best || at >= in->n) return mdi_bad(in);
    if (xg_is(p, in->n, at, "\x89PNG") && len >= 33 && len <= in->n - at) { MdiIn one = *in; one.p = p + at; one.n = len; one.line = NULL; const int rc = mdi_png(&one); in->line = one.line; return rc; }
    return mdi_dib(in, at, 0, 1);
}
static int mdi_word(const uint8_t *p, uint64_t n, uint64_t *at, char *t, size_t room) {      /* the next word of a PNM head, without remarks; behind it exactly one space is taken */
    uint64_t a = *at; size_t k = 0; while (a < n && (p[a] <= ' ' || p[a] == '#')) { if (p[a] == '#') while (a < n && p[a] != '\n') a++; else a++; }
    while (a < n && p[a] > ' ') { if (k + 1 < room) t[k++] = (char)p[a]; a++; }
    t[k] = 0; *at = a < n ? a + 1 : a; return k > 0;
}
static int mdi_pnm_head(const uint8_t *p, uint64_t n, uint32_t *w, uint32_t *h, uint32_t *ch, uint32_t *max, uint64_t *at, double *scale) {
    char t[64]; const int kind = p[1]; *at = 2; *max = 1; *scale = 0; *ch = kind == '3' || kind == '6' || kind == 'F' ? 3 : 1; *w = *h = 0;
    if (kind == '7') {
        *ch = 0; while (mdi_word(p, n, at, t, sizeof t) && strcmp(t, "ENDHDR")) { char v[64]; if (!mdi_word(p, n, at, v, sizeof v)) return -1; const uint32_t x = (uint32_t)strtoul(v, NULL, 10); if (!strcmp(t, "WIDTH")) *w = x; else if (!strcmp(t, "HEIGHT")) *h = x; else if (!strcmp(t, "DEPTH")) *ch = x; else if (!strcmp(t, "MAXVAL")) *max = x; }
    } else {
        for (int k = 0; k < (kind == '1' || kind == '4' ? 2 : 3); k++) { if (!mdi_word(p, n, at, t, sizeof t)) return -1; if (k == 2 && (kind == 'F' || kind == 'f')) *scale = strtod(t, NULL); else { const uint32_t x = (uint32_t)strtoul(t, NULL, 10); if (!k) *w = x; else if (k == 1) *h = x; else *max = x; } }
    }
    return *w && *h && *w <= MDI_SIDE && *h <= MDI_SIDE && *ch && *ch <= 4 && *max && *max < 65536 ? 0 : -1;
}
static uint32_t mdi_linear(double v) { v = xi_curve(!(v > 0) ? 0 : v > 1 ? 1 : v); return (uint32_t)(v * 65535 + 0.5); }      /* light as it is measured -> as screens want it */
static int mdi_pnm(MdiIn *in) {
    uint32_t w, h, ch, max; uint64_t at; double scale; const uint8_t *p = in->p; const int kind = p[1], text = kind >= '1' && kind <= '3', real = kind == 'F' || kind == 'f'; if (mdi_pnm_head(p, in->n, &w, &h, &ch, &max, &at, &scale)) return mdi_bad(in);
    const uint32_t each = real ? 4 : max > 255 ? 2 : 1; const uint64_t m = (uint64_t)w * ch, line = kind == '4' ? ((uint64_t)w + 7) / 8 : m * each; int rc = mdi_begin(in, w, h, ch, real || max > 255 ? 16 : 8); if (rc) return rc;
    if (!text && line * h > in->n - at) return mdi_bad(in);
    for (uint32_t y = 0; y < h && !rc; y++) {
        const uint8_t *s = p + at + line * (real ? h - 1 - y : y);
        for (uint64_t k = 0; k < m; k++) {
            uint32_t v;
            if (real) { uint32_t u = scale < 0 ? xg_l32(s + 4 * k) : xg_b32(s + 4 * k); float f; memcpy(&f, &u, 4); mdi_put16(in->line + 2 * k, mdi_linear(f)); continue; }
            if (text) { while (at < in->n && (p[at] < '0' || p[at] > '9')) { if (p[at] == '#') while (at < in->n && p[at] != '\n') at++; else at++; } v = 0; if (at >= in->n) return mdi_bad(in); if (kind == '1') v = p[at++] - '0'; else while (at < in->n && p[at] >= '0' && p[at] <= '9') { if (v < 65536) v = v * 10 + p[at] - '0'; at++; } }
            else v = kind == '4' ? s[k / 8] >> (7 - k % 8) & 1u : each == 2 ? xg_b16(s + 2 * k) : s[k];
            if (kind == '1' || kind == '4') v = !v;                   /* 1 is black there */
            if (v > max) v = max;
            if (max > 255) mdi_put16(in->line + 2 * k, (uint32_t)((uint64_t)v * 65535 / max)); else in->line[k] = (uint8_t)(v * 255 / max);
        }
        rc = mdi_line(in);
    }
    return rc;
}
static int mdi_farbfeld(MdiIn *in) {
    const uint32_t w = xg_b32(in->p + 8), h = xg_b32(in->p + 12); if (!w || !h || (in->n - 16) / 8 / w < h) return mdi_bad(in);
    int rc = mdi_begin(in, w, h, 4, 16); const uint8_t *s = in->p + 16; for (uint32_t y = 0; y < h && !rc; y++) { for (uint64_t k = 0; k < 4ull * w; k++, s += 2) mdi_put16(in->line + 2 * k, xg_b16(s)); rc = mdi_line(in); }
    return rc;
}
static int mdi_pcx(MdiIn *in) {                                       /* runs: the two highest bits say how often the next byte stands there */
    const uint8_t *p = in->p, *e = p + in->n, *s = p + 128, *pal = NULL; const uint32_t bits = p[3], planes = p[65], bpl = xg_l16(p + 66), w = xg_l16(p + 8) - xg_l16(p + 4) + 1u, h = xg_l16(p + 10) - xg_l16(p + 6) + 1u; const uint64_t line = (uint64_t)bpl * planes;
    if (!planes || planes > 4 || !(bits == 8 || (bits < 8 && (planes == 1 || bits == 1) && !(bits & (bits - 1)) && bits)) || w > 65536 || h > 65536 || (uint64_t)bpl * 8 < (uint64_t)w * bits) return mdi_bad(in);
    if (bits == 8 && planes == 1 && in->n > 128 + 769 && e[-769] == 12) { pal = e - 768; e -= 769; } else if (bits < 8 && p[1] >= 2 && bits * planes > 1) pal = p + 16;
    const uint32_t ch = bits == 8 && planes >= 3 ? 3 : bits == 8 && !pal ? 1 : 3; int rc = mdi_begin(in, w, h, ch, 8); if (rc) return rc;
    uint8_t *raw = (uint8_t *)edit_xmalloc((size_t)line + 1);
    for (uint32_t y = 0, left = 0, v = 0; y < h && !rc; y++) {
        for (uint64_t k = 0; k < line; k++) { if (!left) { if (s >= e) { rc = mdi_bad(in); break; } v = *s++; left = 1; if (p[2] && (v & 0xC0) == 0xC0) { left = v & 63; if (s >= e) { rc = mdi_bad(in); break; } v = *s++; if (!left) { k--; continue; } } } raw[k] = (uint8_t)v; left--; }
        left = 0;                                                     /* a run ends with its line */
        for (uint32_t x = 0; x < w && !rc; x++) {
            uint8_t *d = in->line + (uint64_t)x * ch; uint32_t i = 0; if (bits == 8) { if (planes >= 3) { d[0] = raw[x]; d[1] = raw[bpl + x]; d[2] = raw[2ull * bpl + x]; continue; } i = raw[x]; if (!pal) { d[0] = (uint8_t)i; continue; } }
            else if (planes == 1) i = raw[(uint64_t)x * bits / 8] >> (8 - bits - (uint64_t)x * bits % 8) & ((1u << bits) - 1); else for (uint32_t q = 0; q < planes; q++) i |= (raw[(uint64_t)q * bpl + x / 8] >> (7 - x % 8) & 1u) << q;
            if (pal) memcpy(d, pal + 3ull * i, 3); else d[0] = d[1] = d[2] = (uint8_t)(i * 255 / ((1u << bits * planes) - 1));
        }
        if (!rc) rc = mdi_line(in);
    }
    free(raw); return rc;
}
static int mdi_sgi_line(MdiIn *in, void *who, uint32_t y) {
    const MdiFlat *f = (const MdiFlat *)who; const uint32_t w = in->o->w, h = in->o->h, ch = in->o->ch, b = f->bits / 8; const uint8_t *p = in->p; y = h - 1 - y;
    for (uint32_t c = 0; c < ch; c++) {
        if (!f->kind) { const uint8_t *s = p + 512 + ((uint64_t)c * h + y) * w * b; for (uint32_t x = 0; x < w; x++) { if (b == 1) in->line[(uint64_t)x * ch + c] = s[x]; else mdi_put16(in->line + 2 * ((uint64_t)x * ch + c), xg_b16(s + 2ull * x)); } continue; }
        const uint64_t t = ((uint64_t)c * h + y) * 4, at = xg_b32(p + 512 + t), len = xg_b32(p + 512 + 4ull * h * ch + t); if (at > in->n || len > in->n - at) return mdi_bad(in);
        const uint8_t *s = p + at, *e = s + len; uint32_t x = 0;
        while (e - s >= (ptrdiff_t)b) {
            const uint32_t v = b == 1 ? s[0] : s[1], m = v & 127; s += b; if (!m) break;
            for (uint32_t k = 0; k < m && x < w && e - s >= (ptrdiff_t)b; k++, x++) { if (b == 1) in->line[(uint64_t)x * ch + c] = *s; else mdi_put16(in->line + 2 * ((uint64_t)x * ch + c), xg_b16(s)); if (v & 128) s += b; }
            if (!(v & 128)) { if (e - s < (ptrdiff_t)b) break; s += b; }
        }
        if (x < w) return mdi_bad(in);
    }
    return VU_OK;
}
static int mdi_sgi(MdiIn *in) {
    const uint8_t *p = in->p; const uint32_t dim = xg_b16(p + 4), w = xg_b16(p + 6), h = dim > 1 ? xg_b16(p + 8) : 1, z = dim > 2 ? xg_b16(p + 10) : 1, ch = z > 4 ? 4 : z; MdiFlat f; memset(&f, 0, sizeof f); f.kind = p[2]; f.bits = 8u * p[3];
    if (in->n < 512 || !w || !h || !z || (p[3] != 1 && p[3] != 2) || p[2] > 1 || xg_b32(p + 104) || (p[2] ? 8ull * h * z : (uint64_t)w * h * z * p[3]) > in->n - 512) return mdi_bad(in);
    if (f.kind && ch < z) return mdi_bad(in);
    const int rc = mdi_begin(in, w, h, ch, f.bits); return rc ? rc : mdi_lines(in, mdi_sgi_line, &f);
}
static int mdi_sun(MdiIn *in) {
    const uint8_t *p = in->p, *e = p + in->n; const uint32_t w = xg_b32(p + 4), h = xg_b32(p + 8), deep = xg_b32(p + 12), kind = xg_b32(p + 20), nmap = xg_b32(p + 28), third = nmap / 3; if (kind > 3 || nmap > in->n - 32 || !(deep == 1 || deep == 8 || deep == 24 || deep == 32) || w > MDI_SIDE || h > MDI_SIDE) return mdi_bad(in);
    const uint8_t *map3 = nmap ? p + 32 : NULL, *s = p + 32 + nmap; const uint64_t line = ((uint64_t)w * deep + 15) / 16 * 2; int rc = mdi_begin(in, w, h, deep >= 24 || map3 ? 3 : 1, 8); if (rc) return rc;
    uint8_t *raw = (uint8_t *)edit_xmalloc((size_t)line + 1); uint32_t left = 0, v = 0;
    for (uint32_t y = 0; y < h && !rc; y++) {
        for (uint64_t k = 0; k < line; k++) { if (left) { left--; raw[k] = (uint8_t)v; continue; } if (s >= e) { rc = mdi_bad(in); break; } v = *s++; if (kind == 2 && v == 128) { if (s >= e) { rc = mdi_bad(in); break; } left = *s++; if (left) { if (s >= e) { rc = mdi_bad(in); break; } v = *s++; } } raw[k] = (uint8_t)v; }
        for (uint32_t x = 0; x < w && !rc; x++) {
            uint8_t *d = in->line + (uint64_t)x * in->o->ch; if (deep >= 24) { const uint8_t *q = raw + (uint64_t)x * deep / 8 + (deep == 32); d[0] = q[kind == 3 ? 0 : 2]; d[1] = q[1]; d[2] = q[kind == 3 ? 2 : 0]; continue; }
            const uint32_t i = deep == 8 ? raw[x] : raw[x / 8] >> (7 - x % 8) & 1u; if (map3) { if (i >= third) { rc = mdi_bad(in); break; } d[0] = map3[i]; d[1] = map3[third + i]; d[2] = map3[2 * third + i]; } else d[0] = (uint8_t)(deep == 8 ? i : i ? 0 : 255);
        }
        if (!rc) rc = mdi_line(in);
    }
    free(raw); return rc;
}
static int mdi_hdr_head(const uint8_t *p, uint64_t n, uint32_t *w, uint32_t *h, uint64_t *at) {
    char t[128]; uint64_t a = 0; int empty = 0; if (!xg_is(p, n, 0, "#?")) return -1;
    while (a < n && a < 65536) { size_t k = 0; while (a < n && p[a] != '\n') { if (k + 1 < sizeof t) t[k++] = (char)p[a]; a++; } a++; t[k] = 0; if (!k) { empty = 1; continue; } if (empty) { unsigned y, x; if (sscanf(t, "-Y %u +X %u", &y, &x) != 2) return -1; *w = x; *h = y; *at = a; return a <= n ? 0 : -1; } }
    return -1;
}
static int mdi_hdr(MdiIn *in) {                                       /* three colours that share one power of two */
    uint32_t w = 0, h = 0; uint64_t at = 0; if (mdi_hdr_head(in->p, in->n, &w, &h, &at)) return mdi_bad(in);
    const uint8_t *s = in->p + at, *e = in->p + in->n; int rc = mdi_begin(in, w, h, 3, 16); if (rc) return rc;
    uint8_t *q = (uint8_t *)edit_xmalloc((size_t)w * 4 + 4);
    for (uint32_t y = 0; y < h && !rc; y++) {
        if (e - s >= 4 && s[0] == 2 && s[1] == 2 && (xg_b16(s + 2) == w) && w >= 8 && w < 32768) {
            s += 4; for (uint32_t c = 0; c < 4 && !rc; c++) for (uint32_t x = 0; x < w && !rc;) { if (e - s < 2) { rc = mdi_bad(in); break; } uint32_t m = *s++; if (m > 128) { m -= 128; if (m > w - x) { rc = mdi_bad(in); break; } while (m--) q[4 * (size_t)x++ + c] = *s; s++; } else { if (!m || m > w - x || (size_t)(e - s) < m) { rc = mdi_bad(in); break; } while (m--) q[4 * (size_t)x++ + c] = *s++; } }
        } else for (uint32_t x = 0, turn = 0; x < w;) {               /* the older way: 1 1 1 n repeats the point before it */
            if (e - s < 4) { rc = mdi_bad(in); break; }
            if (s[0] == 1 && s[1] == 1 && s[2] == 1 && x) { uint64_t m = turn < 4 ? (uint64_t)s[3] << 8 * turn : 0; turn++; while (m-- && x < w) { memcpy(q + 4 * (size_t)x, q + 4 * (size_t)x - 4, 4); x++; } } else { memcpy(q + 4 * (size_t)x, s, 4); x++; turn = 0; }
            s += 4;
        }
        for (uint32_t x = 0; x < w && !rc; x++) { const double f = q[4 * (size_t)x + 3] ? ldexp(1, (int)q[4 * (size_t)x + 3] - 136) : 0; for (uint32_t c = 0; c < 3; c++) mdi_put16(in->line + 6 * (size_t)x + 2 * c, mdi_linear((q[4 * (size_t)x + c] + 0.5) * f)); }
        if (!rc) rc = mdi_line(in);
    }
    free(q); return rc;
}
static int mdi_qoi(MdiIn *in) {
    const uint8_t *p = in->p + 14, *e = in->p + in->n; const uint32_t w = xg_b32(in->p + 4), h = xg_b32(in->p + 8), ch = in->p[12] == 4 ? 4 : 3; uint8_t seen[64][4], c[4] = {0, 0, 0, 255}; uint32_t run = 0; int rc = mdi_begin(in, w, h, ch, 8); memset(seen, 0, sizeof seen);
    for (uint32_t y = 0; y < h && !rc; y++) {
        for (uint32_t x = 0; x < w; x++) {
            if (run) run--; else {
                if (p >= e) return mdi_bad(in);
                const uint32_t b = *p++; const uint32_t need = b == 255 ? 4 : b == 254 ? 3 : b >> 6 == 2 ? 1 : 0; if ((uint64_t)(e - p) < need) return mdi_bad(in);
                if (b >= 254) memcpy(c, p, need); else if (b >> 6 == 0) memcpy(c, seen[b], 4); else if (b >> 6 == 1) { c[0] = (uint8_t)(c[0] + (b >> 4 & 3) - 2); c[1] = (uint8_t)(c[1] + (b >> 2 & 3) - 2); c[2] = (uint8_t)(c[2] + (b & 3) - 2); }
                else if (b >> 6 == 2) { const uint32_t g = (b & 63) - 32; c[0] = (uint8_t)(c[0] + g + (*p >> 4) - 8); c[1] = (uint8_t)(c[1] + g); c[2] = (uint8_t)(c[2] + g + (*p & 15) - 8); } else run = b & 63;
                p += need; memcpy(seen[(c[0] * 3u + c[1] * 5u + c[2] * 7u + c[3] * 11u) % 64], c, 4);
            }
            memcpy(in->line + (uint64_t)x * ch, c, ch);
        }
        rc = mdi_line(in);
    }
    return rc;
}

/* what db/exec does not know. 0: o is filled in */
static int mdi_know(const uint8_t *p, uint64_t n, XgInfo *o) {
    uint64_t at = 0; double scale; uint32_t max; memset(o, 0, sizeof *o); o->bytes = n; o->kind = XG_IMAGE; o->bits = 8; o->codec = "raw"; if (n < 16) return -1;
    if (p[0] == 'P' && ((p[1] >= '1' && p[1] <= '7') || p[1] == 'F' || p[1] == 'f') && p[2] <= ' ') { if (mdi_pnm_head(p, n, &o->w, &o->h, &o->ch, &max, &at, &scale)) return -1; o->format = p[1] == '7' ? "pam" : p[1] > '7' ? "pfm" : "ppm"; o->bits = p[1] > '7' ? 32 : max > 255 ? 16 : 8; return 0; }
    if (!memcmp(p, "farbfeld", 8)) { o->format = "farbfeld"; o->w = xg_b32(p + 8); o->h = xg_b32(p + 12); o->ch = 4; o->bits = 16; return 0; }
    if (!mdi_hdr_head(p, n, &o->w, &o->h, &at)) { o->format = o->codec = "hdr"; o->ch = 3; o->bits = 32; return 0; }
    if (n > 128 && p[0] == 10 && p[1] <= 5 && p[2] <= 1 && !p[64] && xg_l16(p + 8) >= xg_l16(p + 4) && xg_l16(p + 10) >= xg_l16(p + 6)) { o->format = o->codec = "pcx"; o->w = xg_l16(p + 8) - xg_l16(p + 4) + 1u; o->h = xg_l16(p + 10) - xg_l16(p + 6) + 1u; o->ch = 3; return 0; }
    if (n >= 512 && xg_b16(p) == 474 && p[2] <= 1 && (p[3] == 1 || p[3] == 2) && xg_b16(p + 4) <= 3) { o->format = "sgi"; o->w = xg_b16(p + 6); o->h = xg_b16(p + 4) > 1 ? xg_b16(p + 8) : 1; o->ch = xg_b16(p + 4) > 2 ? xg_b16(p + 10) : 1; o->bits = 8u * p[3]; return 0; }
    if (n >= 32 && xg_b32(p) == 0x59A66A95) { o->format = "ras"; o->w = xg_b32(p + 4); o->h = xg_b32(p + 8); o->ch = xg_b32(p + 12) >= 24 ? 3 : 1; return 0; }
    if (n >= 22 && !p[0] && !p[1] && (p[2] == 1 || p[2] == 2) && !p[3] && xg_l16(p + 4) && xg_l16(p + 4) < 1000 && !p[9] && xg_l32(p + 18) < n && xg_l32(p + 18) >= 22) { o->format = "ico"; o->w = p[6] ? p[6] : 256; o->h = p[7] ? p[7] : 256; o->ch = 4; return 0; }
    return -1;
}
/* numbers of db/exec -> pixels: picture f of them */
static int mdi_of(const XGim *g, uint32_t f, MdiIn *in) {
    const uint32_t bits = g->top > 0 && g->top <= 255 && g->whole ? 8 : 16; const double by = (bits == 8 ? 255 : 65535) / (g->top > 0 ? g->top : 1), top = bits == 8 ? 255 : 65535; const double *v = xi_at(g, f, 0, 0); if (g->ch > 4) return mdi_bad(in);
    int rc = mdi_begin(in, g->w, g->h, g->ch, bits); const uint64_t m = (uint64_t)g->w * g->ch;
    for (uint32_t y = 0; y < g->h && !rc; y++, v += m) { for (uint64_t k = 0; k < m; k++) { double x = v[k] * by + 0.5; x = !(x > 0) ? 0 : x > top ? top : x; if (bits == 8) in->line[k] = (uint8_t)x; else mdi_put16(in->line + 2 * k, (uint32_t)x); } rc = mdi_line(in); }
    return rc;
}
static int mdi_by_db(MdiIn *in) {
    XMem m; XCtx c; XGim g; const XVal a = xv_bytes(XV_BYTES, in->p, in->n); int rc; memset(&m, 0, sizeof m); memset(&c, 0, sizeof c); m.max = MDA_ROOM; c.mem = &m; c.err = in->err; c.errlen = in->errlen;
    if (xg_picture(&c, &a, &g)) rc = c.code ? c.code : VU_E_DATA; else rc = mdi_of(&g, 0, in);
    xm_free(&m); return rc;
}
static int mdi_open(const uint8_t *p, uint64_t n, const XgInfo *f, MdiPix *o, char *err, size_t errlen) {
    static const struct { const char *format; int (*fn)(MdiIn *in); int always; } how[] = {{"png", mdi_png, 0}, {"tiff", mdi_tiff, 0}, {"jpeg", mdi_jpeg, 0}, {"qoi", mdi_qoi, 0}, {"ppm", mdi_pnm, 0}, {"pam", mdi_pnm, 1}, {"pfm", mdi_pnm, 1}, {"farbfeld", mdi_farbfeld, 1}, {"pcx", mdi_pcx, 1}, {"sgi", mdi_sgi, 1}, {"ras", mdi_sun, 1}, {"ico", mdi_ico, 1}, {"hdr", mdi_hdr, 1}};
    MdiIn in; memset(&in, 0, sizeof in); in.p = p; in.n = n; in.err = err; in.errlen = errlen; in.format = f->format; in.o = o; int rc = -1; size_t k = 0; const int large = (uint64_t)f->w * f->h * (f->ch ? f->ch : 3) > MDI_PLAIN || n > MDA_MOST; memset(o, 0, sizeof *o);
    while (k < sizeof how / sizeof *how && strcmp(how[k].format, f->format)) k++;
    if (!strcmp(f->format, "bmp")) rc = large ? mdi_dib(&in, 14, xg_l32(p + 10), 0) : mdi_by_db(&in);
    else if (k < sizeof how / sizeof *how && (large || how[k].always || (how[k].fn == mdi_pnm && p[1] != '5' && p[1] != '6'))) rc = how[k].fn(&in);
    else if (large && n > MDA_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "a %s file of more than 1 GB is not read here", f->format);
    else rc = mdi_by_db(&in);
    free(in.line); if (!rc) rc = mdr_done(&o->r, err, errlen);
    if (!rc && o->r.n < (uint64_t)o->w * o->h * o->ch * o->bits / 8) rc = mdi_bad(&in);
    if (rc) mdr_free(&o->r);
    return rc;
}
