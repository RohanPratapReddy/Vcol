/* formats.c: more files with pictures, sounds and films. exec.c includes it behind signals.c; media.c asks xfo_info, xfo_picture, xfo_sound and xfo_write here.
 * Read: TIFF, WebP without loss (also moving), QOI, TGA, AVI with JPEG pictures and plain sound; FLAC, AIFF, AU. Written: these, JPEG and GIF.
 * Written from the public descriptions of the formats. */
#ifndef VCOL_EXEC_H
typedef int vdb_formats_part_of_vcol_c;
#else

static uint32_t xfo_16(const uint8_t *p, int big) { return big ? xg_b16(p) : xg_l16(p); }
static uint32_t xfo_32(const uint8_t *p, int big) { return big ? xg_b32(p) : xg_l32(p); }
static void xfo_put(WJBuf *b, uint64_t v, int bytes, int big) { uint8_t t[8]; for (int k = 0; k < bytes; k++) t[big ? bytes - 1 - k : k] = (uint8_t)(v >> 8 * k); wjb_put(b, t, (uint64_t)bytes); }
static void xfo_patch(WJBuf *b, uint64_t at, uint32_t v) { for (int k = 0; k < 4; k++) b->p[at + (uint64_t)k] = (uint8_t)(v >> 8 * k); }      /* little end first */
static const XGim xfo_as = {.file = 1, .top = 255, .whole = 1};
static uint8_t xfo_b8(const XGim *g, const double *p, uint32_t k) { return (uint8_t)xg_byte(g, p[k], 255); }
/* r, g, b, a of one place, whatever the channels are */
static void xfo_rgba(const XGim *g, const double *p, uint8_t q[4]) {
    q[0] = xfo_b8(g, p, 0); q[1] = g->ch < 3 ? q[0] : xfo_b8(g, p, 1); q[2] = g->ch < 3 ? q[0] : xfo_b8(g, p, 2); q[3] = g->ch == 2 || g->ch == 4 ? xfo_b8(g, p, g->ch - 1) : 255;
}

/* ---------------------------------------------------------------- TIFF */

static const uint8_t xfo_size[14] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};      /* bytes of a value of type 1 .. 13 */
/* where the values of a tag stand; NULL: there is none, or it lies outside */
static const uint8_t *xfo_tag(const uint8_t *p, uint64_t n, int big, uint64_t ifd, uint32_t tag, uint32_t *type, uint32_t *count) {
    if (ifd > n || n - ifd < 2) return NULL;
    const uint32_t many = xfo_16(p + ifd, big);
    for (uint32_t k = 0; k < many && n - ifd >= 14 + 12 * (uint64_t)k; k++) {
        const uint8_t *e = p + ifd + 2 + 12 * (uint64_t)k;
        if (xfo_16(e, big) != tag) continue;
        *type = xfo_16(e + 2, big); *count = xfo_32(e + 4, big);
        if (!*type || *type > 13 || !*count) return NULL;
        const uint64_t need = (uint64_t)*count * xfo_size[*type], at = xfo_32(e + 8, big);
        if (need <= 4) return e + 8;
        return at > n || n - at < need ? NULL : p + at;
    }
    return NULL;
}
static uint32_t xfo_value(const uint8_t *q, uint32_t type, uint32_t k, int big) { return type == 3 ? xfo_16(q + 2 * (uint64_t)k, big) : type == 4 || type == 13 ? xfo_32(q + 4 * (uint64_t)k, big) : q[k]; }
static uint32_t xfo_first(const uint8_t *p, uint64_t n, int big, uint64_t ifd, uint32_t tag, uint32_t other) { uint32_t t = 0, m = 0; const uint8_t *q = xfo_tag(p, n, big, ifd, tag, &t, &m); return q ? xfo_value(q, t, 0, big) : other; }
/* LZW with the highest bit first, as TIFF has it -> bytes written */
static uint64_t xfo_lzw(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t m) {
    enum { NO_WORD = 4096 };
    uint16_t link[4096]; uint8_t end[4096], st[4097]; uint32_t next = 258, bits = 9, prev = NO_WORD, first = 0, have = 0; uint64_t at = 0, acc = 0, done = 0;
    for (uint32_t k = 0; k < 258; k++) { link[k] = 0; end[k] = (uint8_t)k; }
    while (done < m) {
        while (have < bits) {
            if (at >= n) return done;
            acc = acc << 8 | p[at++]; have += 8;
        }
        uint32_t code = (uint32_t)(acc >> (have - bits)) & ((1u << bits) - 1), d = 0; const uint32_t in = code; have -= bits;
        if (code == 256) { next = 258; bits = 9; prev = NO_WORD; continue; }
        if (code == 257) break;
        if (prev == NO_WORD) {
            if (code > 255) break;
            out[done++] = (uint8_t)code; first = prev = code; continue;
        }
        if (code > next || code >= 4096) break;
        if (code == next) { st[d++] = (uint8_t)first; code = prev; }
        while (code >= 258) { st[d++] = end[code]; code = link[code]; }
        first = code; st[d++] = (uint8_t)first;
        while (d && done < m) out[done++] = st[--d];
        if (next < 4096) { end[next] = (uint8_t)first; link[next++] = (uint16_t)prev; }
        if (next + 1 >= 1u << bits && bits < 12) bits++;
        prev = in;
    }
    return done;
}
static uint64_t xfo_packbits(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t m) {
    uint64_t at = 0, done = 0;
    while (at < n && done < m) {
        const int k = (int8_t)p[at++];
        if (k >= 0) { for (int i = 0; i <= k && at < n && done < m; i++) out[done++] = p[at++]; }
        else if (k > -128 && at < n) { for (int i = 0; i <= -k && done < m; i++) out[done++] = p[at]; at++; }
    }
    return done;
}
static uint64_t xfo_zlib(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t m) {
    z_stream z; memset(&z, 0, sizeof z);
    if (n > 1u << 30 || m > 1u << 30 || inflateInit(&z) != Z_OK) return 0;
    z.next_in = (Bytef *)(uintptr_t)p; z.avail_in = (uInt)n; z.next_out = out; z.avail_out = (uInt)m;
    (void)inflate(&z, Z_FINISH);
    const uint64_t done = m - z.avail_out; inflateEnd(&z); return done;
}
typedef struct { uint32_t w, h, bits, spp, photo, pack, planar, predict, sf, tw, th, ch; int tiles; const uint8_t *off, *cnt, *pal; uint32_t toff, tcnt, noff, ncnt, npal; } XfoTiff;
static int xfo_tiff_head(const uint8_t *p, uint64_t n, int big, uint64_t at, XfoTiff *t) {
    uint32_t ty = 0, m = 0; memset(t, 0, sizeof *t);
    t->w = xfo_first(p, n, big, at, 256, 0); t->h = xfo_first(p, n, big, at, 257, 0); t->bits = xfo_first(p, n, big, at, 258, 1); t->pack = xfo_first(p, n, big, at, 259, 1); t->photo = xfo_first(p, n, big, at, 262, 1);
    t->spp = xfo_first(p, n, big, at, 277, 1); t->planar = xfo_first(p, n, big, at, 284, 1); t->predict = xfo_first(p, n, big, at, 317, 1); t->sf = xfo_first(p, n, big, at, 339, 1);
    t->tw = xfo_first(p, n, big, at, 322, 0); t->th = xfo_first(p, n, big, at, 323, 0); t->tiles = t->tw && t->th;
    if (!t->tiles) { t->tw = t->w; t->th = xfo_first(p, n, big, at, 278, t->h); if (!t->th || t->th > t->h) t->th = t->h; }
    t->off = xfo_tag(p, n, big, at, t->tiles ? 324 : 273, &t->toff, &t->noff); t->cnt = xfo_tag(p, n, big, at, t->tiles ? 325 : 279, &t->tcnt, &t->ncnt);
    t->pal = xfo_tag(p, n, big, at, 320, &ty, &m); t->npal = t->pal && ty == 3 ? m / 3 : 0;
    if (!t->w || !t->h || !t->off || !t->cnt || !t->spp || t->spp > 16 || (t->planar != 1 && t->planar != 2)) return -1;
    if (t->bits != 1 && t->bits != 2 && t->bits != 4 && t->bits != 8 && t->bits != 16 && t->bits != 32) return -1;
    if ((t->bits < 8 && t->spp > 1) || (t->sf == 3 && t->bits != 32) || (t->predict != 1 && (t->predict != 2 || (t->bits != 8 && t->bits != 16)))) return -1;
    if (t->pack != 1 && t->pack != 5 && t->pack != 8 && t->pack != 32946 && t->pack != 32773) return -1;
    if (t->photo == 3 ? !t->npal || t->bits > 8 || t->spp != 1 : t->photo == 2 ? t->spp < 3 : t->photo == 5 ? t->spp < 4 : t->photo > 1) return -1;
    t->ch = t->photo == 3 || t->photo == 5 ? 3 : t->photo == 2 ? t->spp > 3 ? 4 : 3 : t->spp > 1 ? 2 : 1;
    if ((uint64_t)t->tw * t->spp * 4 > 1u << 30 || t->th > 1u << 30) return -1;
    return 0;
}
static double xfo_sample(const XfoTiff *t, const uint8_t *row, uint64_t k, int big) {
    if (t->bits < 8) return row[k * t->bits / 8] >> (8 - t->bits - k * t->bits % 8) & ((1u << t->bits) - 1);
    if (t->bits == 8) return row[k];
    if (t->bits == 16) return xfo_16(row + 2 * k, big);
    const uint32_t u = xfo_32(row + 4 * k, big);
    if (t->sf == 3) { float f; memcpy(&f, &u, 4); return isfinite(f) ? f : 0; }
    return u / 65537.0;
}
static int xfo_tiff_one(const uint8_t *p, uint64_t n, int big, const XfoTiff *t, double *v) {
    const uint32_t in = t->planar == 2 ? 1 : t->spp, planes = t->planar == 2 ? t->spp : 1, use = t->photo == 5 ? 4 : t->ch, across = (t->w + t->tw - 1) / t->tw, down = (t->h + t->th - 1) / t->th;
    const uint64_t line = ((uint64_t)t->tw * in * t->bits + 7) / 8, all = line * t->th, each = (uint64_t)across * down; const double full = t->bits >= 32 ? 65535 : (double)((1u << t->bits) - 1), top = t->bits < 8 ? 255 / full : 1;
    if (each * planes > t->noff || each * planes > t->ncnt || all > 1u << 30) return -1;
    uint8_t *room = (uint8_t *)malloc((size_t)all + 8); double *ink = t->photo == 5 ? (double *)calloc((size_t)t->w * t->h, 32) : NULL, *d = ink ? ink : v; const uint32_t ch = ink ? 4 : t->ch;
    if (!room || (t->photo == 5 && !ink)) { free(room); free(ink); return -1; }
    for (uint32_t s = 0; s < planes; s++) {
        if (planes > 1 && s >= use) break;
        for (uint64_t k = 0; k < each; k++) {
            const uint64_t at = xfo_value(t->off, t->toff, (uint32_t)(s * each + k), big); uint64_t len = xfo_value(t->cnt, t->tcnt, (uint32_t)(s * each + k), big), got;
            if (at > n) { free(room); free(ink); return -1; }
            if (len > n - at) len = n - at;
            memset(room, 0, (size_t)all);
            if (t->pack == 1) { got = len < all ? len : all; memcpy(room, p + at, (size_t)got); }
            else if (t->pack == 5) got = xfo_lzw(p + at, len, room, all);
            else if (t->pack == 32773) got = xfo_packbits(p + at, len, room, all);
            else got = xfo_zlib(p + at, len, room, all);
            if (!got) { free(room); free(ink); return -1; }
            const uint32_t x0 = (uint32_t)(k % across) * t->tw, y0 = (uint32_t)(k / across) * t->th;
            for (uint32_t i = 0; i < t->th && y0 + i < t->h; i++) {
                uint8_t *row = room + line * i;
                if (t->predict == 2 && t->bits == 8) { for (uint64_t q = in; q < line; q++) row[q] = (uint8_t)(row[q] + row[q - in]); }
                if (t->predict == 2 && t->bits == 16) { for (uint64_t q = in; q < (uint64_t)t->tw * in; q++) { const uint32_t z = xfo_16(row + 2 * q, big) + xfo_16(row + 2 * (q - in), big); row[2 * q + (big ? 1 : 0)] = (uint8_t)z; row[2 * q + (big ? 0 : 1)] = (uint8_t)(z >> 8); } }
                for (uint32_t j = 0; j < t->tw && x0 + j < t->w; j++) {
                    double *w = d + ((uint64_t)(y0 + i) * t->w + x0 + j) * ch;
                    if (t->photo == 3) { const uint32_t c = (uint32_t)xfo_sample(t, row, j, big); if (c < t->npal) for (uint32_t q = 0; q < 3; q++) w[q] = xfo_16(t->pal + 2 * ((uint64_t)q * t->npal + c), big) >> 8; continue; }
                    if (planes > 1) { w[s] = xfo_sample(t, row, j, big) * top; continue; }
                    for (uint32_t q = 0; q < use; q++) w[q] = xfo_sample(t, row, (uint64_t)j * in + q, big) * top;
                }
            }
        }
    }
    const double white = t->bits <= 8 ? 255 : 65535;
    if (t->photo == 0 && t->sf != 3) for (uint64_t k = 0; k < (uint64_t)t->w * t->h; k++) v[k * t->ch] = white - v[k * t->ch];
    if (ink) for (uint64_t k = 0; k < (uint64_t)t->w * t->h; k++) for (int q = 0; q < 3; q++) v[3 * k + (uint64_t)q] = nearbyint((white - ink[4 * k + (uint64_t)q]) * (white - ink[4 * k + 3]) / white);
    free(room); free(ink); return 0;
}
/* all pages that look like the first one: several are a film */
static int xfo_tiff(XCtx *c, const uint8_t *p, uint64_t n, XGim *o) {
    const int big = p[0] == 'M'; XfoTiff t = {0}, u = {0}; uint64_t at = xfo_32(p + 4, big), first = at; uint32_t many = 0; XGim as = xfo_as;
    if (xfo_tiff_head(p, n, big, at, &t)) return -1;
    for (uint32_t k = 0; at && k < 65536 && !xfo_tiff_head(p, n, big, at, &u); k++) {
        if (u.w == t.w && u.h == t.h && u.ch == t.ch && u.bits == t.bits && u.sf == t.sf) many++;
        const uint64_t next = at + 2 + 12 * (uint64_t)xfo_16(p + at, big); if (next > n || n - next < 4) break;
        const uint64_t to = xfo_32(p + next, big);
        if (to <= at) break;                                         /* also ends a ring of directories */
        at = to;
    }
    if (!many) return -1;
    as.top = t.sf == 3 ? 1 : t.bits <= 8 ? 255 : 65535; as.whole = t.sf != 3 && t.bits < 32;
    if (xg_new(c, &as, t.w, t.h, t.ch, many, o)) return -2;
    o->film = many > 1; o->flat = o->ch == 1; at = first;
    for (uint32_t k = 0; k < many;) {
        if (xfo_tiff_head(p, n, big, at, &u)) return -1;
        if (u.w == t.w && u.h == t.h && u.ch == t.ch && u.bits == t.bits && u.sf == t.sf) { if (xfo_tiff_one(p, n, big, &u, xi_at(o, k, 0, 0))) return -1; k++; }
        if (k < many) at = xfo_32(p + at + 2 + 12 * (uint64_t)xfo_16(p + at, big), big);
    }
    if (t.sf == 3) { double top = 0; for (uint64_t k = 0; k < (uint64_t)many * t.w * t.h * t.ch; k++) top = fmax(top, o->v[k]); o->top = top <= 1 ? 1 : top <= 255 ? 255 : 65535; }
    return 0;
}
static int xfo_tiff_out(XCtx *c, const XGim *g, XVal *o) {
    WJBuf b = {0}; const uint32_t wide = g->top > 255 ? 2 : 1; const uint64_t line = (uint64_t)g->w * g->ch * wide, raw = line * g->h; uint64_t link = 4;
    if ((double)raw * g->frames > 4e9 || raw > 1u << 30) return x_no(c, VU_E_LIMIT, "the picture is too large for a file");
    uint8_t *r = (uint8_t *)malloc((size_t)raw + 1), *z = (uint8_t *)malloc((size_t)compressBound((uLong)raw)); if (!r || !z) { free(r); free(z); return x_big(c); }
    wjb_put(&b, "II*\0\0\0\0\0", 8);
    for (uint32_t f = 0; f < g->frames; f++) {
        const double *v = xi_at(g, f, 0, 0); const uint32_t ch = g->ch;
        for (uint32_t y = 0; y < g->h; y++) {                        /* every line as differences to the place before */
            uint8_t *w = r + line * y; uint32_t was[4] = {0};
            for (uint32_t x = 0; x < g->w; x++) for (uint32_t k = 0; k < ch; k++) { const uint32_t now = xg_byte(g, *v++, wide == 2 ? 65535 : 255), d = now - was[k]; was[k] = now; *w++ = (uint8_t)d; if (wide == 2) *w++ = (uint8_t)(d >> 8); }
        }
        uLongf zn = compressBound((uLong)raw); if (compress2(z, &zn, r, (uLong)raw, 6) != Z_OK) { free(r); free(z); free(b.p); return x_big(c); }
        if (b.n + zn > 0xFFFFF000u) { free(r); free(z); free(b.p); return x_no(c, VU_E_LIMIT, "the film is too long for a TIFF file"); }
        const uint64_t data = b.n; wjb_put(&b, z, zn);
        if (b.n & 1) xfo_put(&b, 0, 1, 0);
        const uint64_t deep = b.n; for (uint32_t k = 0; k < 4; k++) xfo_put(&b, 8 * wide, 2, 0);
        const uint32_t alpha = ch == 2 || ch == 4, ifd = (uint32_t)b.n;
        const uint32_t tag[12][4] = {{256, 4, 1, g->w}, {257, 4, 1, g->h}, {258, 3, ch, ch > 2 ? (uint32_t)deep : ch == 2 ? 8 * wide * 65537 : 8 * wide}, {259, 3, 1, 8}, {262, 3, 1, ch > 2 ? 2 : 1}, {273, 4, 1, (uint32_t)data}, {277, 3, 1, ch}, {278, 4, 1, g->h}, {279, 4, 1, (uint32_t)zn}, {284, 3, 1, 1}, {317, 3, 1, 2}, {338, 3, 1, 2}};
        xfo_patch(&b, link, ifd); xfo_put(&b, 11 + alpha, 2, 0);
        for (uint32_t k = 0; k < 11 + alpha; k++) { xfo_put(&b, tag[k][0], 2, 0); xfo_put(&b, tag[k][1], 2, 0); xfo_put(&b, tag[k][2], 4, 0); xfo_put(&b, tag[k][3], 4, 0); }
        link = b.n; xfo_put(&b, 0, 4, 0);
    }
    free(r); free(z); return xv_buf(c, XV_BYTES, &b, o);
}

/* ---------------------------------------------------------------- QOI, TGA */

static int xfo_qoi(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    uint8_t seen[64][4] = {{0}}, q[4] = {0, 0, 0, 255}; uint64_t at = 14; uint32_t run = 0;
    if ((uint64_t)f->w * f->h > 62 * (n + 1)) return -1;             /* a byte stands for at most 62 places */
    if (xg_new(c, &xfo_as, f->w, f->h, f->ch, 1, o)) return -2;
    for (uint64_t k = 0; k < (uint64_t)f->w * f->h; k++) {
        if (run) run--;
        else {
            if (at >= n) return -1;
            const uint32_t t = p[at++];
            if (t >= 254) { const uint32_t m = t == 254 ? 3 : 4; if (n - at < m) return -1; memcpy(q, p + at, m); at += m; }
            else if (t >> 6 == 0) memcpy(q, seen[t], 4);
            else if (t >> 6 == 1) { q[0] = (uint8_t)(q[0] + (t >> 4 & 3) - 2); q[1] = (uint8_t)(q[1] + (t >> 2 & 3) - 2); q[2] = (uint8_t)(q[2] + (t & 3) - 2); }
            else if (t >> 6 == 2) { if (at >= n) return -1; const uint32_t u = p[at++], g = (t & 63) - 32; q[0] = (uint8_t)(q[0] + g - 8 + (u >> 4)); q[1] = (uint8_t)(q[1] + g); q[2] = (uint8_t)(q[2] + g - 8 + (u & 15)); }
            else run = t & 63;
            memcpy(seen[(q[0] * 3 + q[1] * 5 + q[2] * 7 + q[3] * 11) % 64], q, 4);
        }
        for (uint32_t z = 0; z < f->ch; z++) o->v[k * f->ch + z] = q[z];
    }
    return 0;
}
static int xfo_qoi_out(XCtx *c, const XGim *g, XVal *o) {
    const uint64_t N = (uint64_t)g->w * g->h; const uint32_t ch = g->ch == 2 || g->ch == 4 ? 4 : 3; uint8_t seen[64][4] = {{0}}, was[4] = {0, 0, 0, 255}, q[4]; WJBuf b = {0}; uint32_t run = 0;
    uint8_t *w = (uint8_t *)malloc((size_t)N * 5 + 8), *s = w; if (!w) return x_big(c);
    wjb_put(&b, "qoif", 4); xfo_put(&b, g->w, 4, 1); xfo_put(&b, g->h, 4, 1); xfo_put(&b, ch, 1, 1); xfo_put(&b, 0, 1, 1);
    for (uint64_t k = 0; k < N; k++) {
        xfo_rgba(g, g->v + k * g->ch, q);
        if (!memcmp(q, was, 4)) { if (++run == 62 || k + 1 == N) { *s++ = (uint8_t)(191 + run); run = 0; } continue; }
        if (run) { *s++ = (uint8_t)(191 + run); run = 0; }
        const uint32_t h = (q[0] * 3u + q[1] * 5u + q[2] * 7u + q[3] * 11u) % 64;
        if (!memcmp(seen[h], q, 4)) *s++ = (uint8_t)h;
        else {
            const int r = (int8_t)(q[0] - was[0]), e = (int8_t)(q[1] - was[1]), l = (int8_t)(q[2] - was[2]), re = (int8_t)(r - e), le = (int8_t)(l - e); memcpy(seen[h], q, 4);
            if (q[3] != was[3]) { *s++ = 255; memcpy(s, q, 4); s += 4; }
            else if (r >= -2 && r <= 1 && e >= -2 && e <= 1 && l >= -2 && l <= 1) *s++ = (uint8_t)(64 | (r + 2) << 4 | (e + 2) << 2 | (l + 2));
            else if (e >= -32 && e <= 31 && re >= -8 && re <= 7 && le >= -8 && le <= 7) { *s++ = (uint8_t)(128 | (e + 32)); *s++ = (uint8_t)((re + 8) << 4 | (le + 8)); }
            else { *s++ = 254; memcpy(s, q, 3); s += 3; }
        }
        memcpy(was, q, 4);
    }
    wjb_put(&b, w, (uint64_t)(s - w)); wjb_put(&b, "\0\0\0\0\0\0\0\1", 8); free(w); return xv_buf(c, XV_BYTES, &b, o);
}
static int xfo_tga(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    const uint32_t kind = p[2] & 7, runs = p[2] & 8, bpp = p[16], by = (bpp + 7) / 8, first = xg_l16(p + 3), npal = p[1] ? xg_l16(p + 5) : 0, pby = (p[7] + 7u) / 8; uint64_t at = 18 + (uint64_t)p[0]; const uint8_t *pal = p + at; uint8_t q[4] = {0}; uint32_t left = 0; int same = 0;
    if ((kind != 1 && kind != 2 && kind != 3) || (kind == 2 ? bpp != 24 && bpp != 32 : bpp != 8) || (kind == 1 && (pby < 3 || pby > 4 || !npal))) return -1;
    at += (uint64_t)npal * pby; if (at > n) return -1;
    if ((uint64_t)f->w * f->h > 128 * n) return -1;
    if (xg_new(c, &xfo_as, f->w, f->h, f->ch, 1, o)) return -2;
    o->flat = o->ch == 1;
    for (uint32_t i = 0; i < f->h; i++) for (uint32_t j = 0; j < f->w; j++) {
        if (runs && !left) {
            if (at >= n) return -1;
            left = (p[at] & 127) + 1u; same = p[at++] >> 7;
            if (same) { if (n - at < by) return -1; memcpy(q, p + at, by); at += by; }
        }
        if (runs) left--;
        if (!runs || !same) { if (n - at < by) return -1; memcpy(q, p + at, by); at += by; }
        double *d = xi_at(o, 0, p[17] & 32 ? i : f->h - 1 - i, p[17] & 16 ? f->w - 1 - j : j); const uint8_t *s = q;
        if (kind == 3) { d[0] = q[0]; continue; }
        if (kind == 1) { if (q[0] < first || q[0] - first >= npal) return -1; s = pal + (uint64_t)(q[0] - first) * pby; }
        d[0] = s[2]; d[1] = s[1]; d[2] = s[0]; if (o->ch == 4) d[3] = s[3];
    }
    return 0;
}
static int xfo_tga_out(XCtx *c, const XGim *g, XVal *o) {
    WJBuf b = {0}; const uint32_t ch = g->ch == 1 ? 1 : g->ch == 3 ? 3 : 4; uint8_t h[18] = {0}, q[4]; const uint64_t line = (uint64_t)g->w * ch;
    if (g->w > 65535 || g->h > 65535 || line * g->h > 1u << 30) return x_no(c, VU_E_LIMIT, "the picture is too large for a TGA file");
    h[2] = ch == 1 ? 3 : 2; h[12] = (uint8_t)g->w; h[13] = (uint8_t)(g->w >> 8); h[14] = (uint8_t)g->h; h[15] = (uint8_t)(g->h >> 8); h[16] = (uint8_t)(8 * ch); h[17] = (uint8_t)(32 | (ch == 4 ? 8 : 0));
    uint8_t *r = (uint8_t *)malloc((size_t)line + 1); if (!r) return x_big(c);
    wjb_put(&b, h, 18);
    for (uint32_t i = 0; i < g->h; i++) {
        for (uint32_t j = 0; j < g->w; j++) { xfo_rgba(g, xi_at(g, 0, i, j), q); uint8_t *w = r + (uint64_t)j * ch; if (ch == 1) w[0] = q[0]; else { w[0] = q[2]; w[1] = q[1]; w[2] = q[0]; if (ch == 4) w[3] = q[3]; } }
        wjb_put(&b, r, line);
    }
    wjb_put(&b, "\0\0\0\0\0\0\0\0TRUEVISION-XFILE.\0", 26); free(r); return xv_buf(c, XV_BYTES, &b, o);
}

/* ---------------------------------------------------------------- WebP without loss: VP8L */

typedef struct { const uint8_t *p, *end; uint64_t acc; int n, over; } XfoBits;      /* the lowest bit first */
static void xfo_fill(XfoBits *b) { while (b->n <= 56) { if (b->p < b->end) b->acc |= (uint64_t)*b->p++ << b->n; else b->over++; b->n += 8; } }
static uint32_t xfo_bits(XfoBits *b, int n) { if (!n) return 0; if (b->n < n) xfo_fill(b); const uint32_t v = (uint32_t)(b->acc & (((uint64_t)1 << n) - 1)); b->acc >>= n; b->n -= n; return v; }
typedef struct { uint16_t look[512], count[16], *sym; int one; } XfoCode;      /* one >= 0: the only sign there is, it takes no bits */
static int xfo_code(XfoCode *h, const uint8_t *len, uint32_t n) {
    uint32_t first[16] = {0}, at[16] = {0}, used = 0, last = 0, left = 0;
    memset(h->look, 0, sizeof h->look); memset(h->count, 0, sizeof h->count); h->one = -1;
    for (uint32_t k = 0; k < n; k++) if (len[k]) { h->count[len[k]]++; used++; last = k; }
    if (used <= 1) { h->one = (int)last; return used ? 0 : -1; }
    for (int l = 1; l < 16; l++) { left += (uint32_t)h->count[l] << (15 - l); if (l > 1) { first[l] = (first[l - 1] + h->count[l - 1]) << 1; at[l] = at[l - 1] + h->count[l - 1]; } }
    if (left != 1u << 15) return -1;
    for (uint32_t k = 0; k < n; k++) {
        const int l = len[k]; if (!l) continue;
        const uint32_t code = first[l]++; h->sym[at[l]++] = (uint16_t)k;
        if (l > 9) continue;
        uint32_t back = 0; for (int i = 0; i < l; i++) back |= (code >> i & 1) << (l - 1 - i);
        for (uint32_t x = back; x < 512; x += 1u << l) h->look[x] = (uint16_t)((uint32_t)l << 12 | k);
    }
    return 0;
}
static int xfo_sym(XfoBits *b, const XfoCode *h) {
    if (h->one >= 0) return h->one;
    if (b->n < 16) xfo_fill(b);
    const uint32_t q = h->look[b->acc & 511]; if (q) { b->acc >>= q >> 12; b->n -= (int)(q >> 12); return (int)(q & 4095); }
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= (int)(b->acc & 1); b->acc >>= 1; b->n--;
        const int m = h->count[l]; if (code - m < first) return h->sym[index + code - first];
        index += m; first = (first + m) << 1; code <<= 1;
    }
    return -1;
}
/* the lengths of one prefix code, and the code. sym: room for n numbers */
static int xfo_read_code(XfoBits *b, uint32_t n, XfoCode *h, uint16_t *sym) {
    static const uint8_t order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8_t len[256 + 24 + 2048] = {0}, few[19] = {0}; uint16_t room[19]; XfoCode t; h->sym = sym; t.sym = room;
    if (xfo_bits(b, 1)) {
        const uint32_t two = xfo_bits(b, 1), wide = xfo_bits(b, 1), s = xfo_bits(b, wide ? 8 : 1), z = two ? xfo_bits(b, 8) : s;
        if (s >= n || z >= n) return -1;
        len[s] = len[z] = 1; return xfo_code(h, len, n);
    }
    const uint32_t many = 4 + xfo_bits(b, 4); for (uint32_t k = 0; k < many; k++) few[order[k]] = (uint8_t)xfo_bits(b, 3);
    uint32_t most = n; if (xfo_bits(b, 1)) { const uint32_t w = 2 + 2 * xfo_bits(b, 3); most = 2 + xfo_bits(b, (int)w); }
    if (most > n || xfo_code(&t, few, 19)) return -1;
    uint32_t was = 8;
    for (uint32_t k = 0; k < n && most; most--) {
        const int s = xfo_sym(b, &t); if (s < 0) return -1;
        if (s < 16) { len[k++] = (uint8_t)s; if (s) was = (uint32_t)s; continue; }
        uint32_t m = s == 16 ? 3 + xfo_bits(b, 2) : s == 17 ? 3 + xfo_bits(b, 3) : 11 + xfo_bits(b, 7); if (m > n - k) return -1;
        for (; m; m--) len[k++] = (uint8_t)(s == 16 ? was : 0);
    }
    return b->over > 8 ? -1 : xfo_code(h, len, n);
}
static uint32_t xfo_far(XfoBits *b, uint32_t s) { if (s < 4) return s + 1; const uint32_t extra = (s - 2) >> 1; return ((2 + (s & 1)) << extra) + xfo_bits(b, (int)extra) + 1; }      /* a length or a distance */
/* w x h colours as 0xAARRGGBB. whole: the picture itself, which may have several groups of codes; free it with free() */
static uint32_t *xfo_vp8l_pixels(XfoBits *b, uint32_t w, uint32_t h, int whole, int deep) {
    static const int8_t place[120][2] = {
        {0, 1}, {1, 0}, {1, 1}, {-1, 1}, {0, 2}, {2, 0}, {1, 2}, {-1, 2}, {2, 1}, {-2, 1}, {2, 2}, {-2, 2}, {0, 3}, {3, 0}, {1, 3}, {-1, 3}, {3, 1}, {-3, 1}, {2, 3}, {-2, 3}, {3, 2}, {-3, 2}, {0, 4}, {4, 0},
        {1, 4}, {-1, 4}, {4, 1}, {-4, 1}, {3, 3}, {-3, 3}, {2, 4}, {-2, 4}, {4, 2}, {-4, 2}, {0, 5}, {3, 4}, {-3, 4}, {4, 3}, {-4, 3}, {5, 0}, {1, 5}, {-1, 5}, {5, 1}, {-5, 1}, {2, 5}, {-2, 5}, {5, 2}, {-5, 2},
        {4, 4}, {-4, 4}, {3, 5}, {-3, 5}, {5, 3}, {-5, 3}, {0, 6}, {6, 0}, {1, 6}, {-1, 6}, {6, 1}, {-6, 1}, {2, 6}, {-2, 6}, {6, 2}, {-6, 2}, {4, 5}, {-4, 5}, {5, 4}, {-5, 4}, {3, 6}, {-3, 6}, {6, 3}, {-6, 3},
        {0, 7}, {7, 0}, {1, 7}, {-1, 7}, {5, 5}, {-5, 5}, {7, 1}, {-7, 1}, {4, 6}, {-4, 6}, {6, 4}, {-6, 4}, {2, 7}, {-2, 7}, {7, 2}, {-7, 2}, {3, 7}, {-3, 7}, {7, 3}, {-7, 3}, {5, 6}, {-5, 6}, {6, 5}, {-6, 5},
        {8, 0}, {4, 7}, {-4, 7}, {7, 4}, {-7, 4}, {8, 1}, {8, 2}, {6, 6}, {-6, 6}, {8, 3}, {5, 7}, {-5, 7}, {7, 5}, {-7, 5}, {8, 4}, {6, 7}, {-6, 7}, {7, 6}, {-7, 6}, {8, 5}, {7, 7}, {-7, 7}, {8, 6}, {8, 7}};
    const uint64_t N = (uint64_t)w * h; uint32_t cache = 0, groups = 1, gbits = 0, gw = 0, *which = NULL, *px = NULL, *keep = NULL; XfoCode *code = NULL; uint16_t *room = NULL; uint64_t k = 0; int ok = 0;
    if (xfo_bits(b, 1)) { cache = xfo_bits(b, 4); if (!cache || cache > 11) return NULL; }
    if (whole && xfo_bits(b, 1)) {
        gbits = xfo_bits(b, 3) + 2; gw = (w + (1u << gbits) - 1) >> gbits; const uint32_t gh = (h + (1u << gbits) - 1) >> gbits;
        if (deep || !(which = xfo_vp8l_pixels(b, gw, gh, 0, 1))) return NULL;
        for (uint64_t i = 0; i < (uint64_t)gw * gh; i++) { which[i] = which[i] >> 8 & 65535; if (which[i] >= groups) groups = which[i] + 1; }
    }
    const uint32_t greens = 280 + (cache ? 1u << cache : 0), each = greens + 256 * 3 + 40, size[5] = {greens, 256, 256, 256, 40}, start[5] = {0, greens, greens + 256, greens + 512, greens + 768};
    if (groups > (uint64_t)(b->end - b->p) + 16) goto out;           /* every group takes 20 bits or more */
    code = (XfoCode *)malloc((size_t)groups * 5 * sizeof *code); room = (uint16_t *)malloc((size_t)groups * each * 2); px = (uint32_t *)malloc((size_t)N * 4 + 4); keep = (uint32_t *)calloc(2048, 4);
    if (!code || !room || !px || !keep) goto out;
    for (uint32_t g = 0; g < groups; g++) for (uint32_t i = 0; i < 5; i++) if (xfo_read_code(b, size[i], &code[g * 5 + i], room + (uint64_t)g * each + start[i])) goto out;
    while (k < N) {
        const XfoCode *q = code + 5 * (uint64_t)(which ? which[(k / w >> gbits) * gw + (k % w >> gbits)] : 0); const int s = xfo_sym(b, q);
        if (s < 0 || b->over > 8) goto out;
        if (s < 256) { const int r = xfo_sym(b, q + 1), l = xfo_sym(b, q + 2), a = xfo_sym(b, q + 3); if ((r | l | a) < 0) goto out; px[k] = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)s << 8 | (uint32_t)l; }
        else if (s < 280) {
            const uint32_t len = xfo_far(b, (uint32_t)s - 256); const int t = xfo_sym(b, q + 4); if (t < 0) goto out;
            const uint32_t v = xfo_far(b, (uint32_t)t); int64_t dist = v > 120 ? (int64_t)v - 120 : place[v - 1][0] + (int64_t)place[v - 1][1] * w; if (dist < 1) dist = 1;
            if ((uint64_t)dist > k || len > N - k) goto out;
            for (uint32_t i = 0; i < len; i++, k++) { px[k] = px[k - (uint64_t)dist]; if (cache) keep[(px[k] * 0x1e35a7bdu) >> (32 - cache)] = px[k]; }
            continue;
        }
        else px[k] = keep[s - 280];
        if (cache) keep[(px[k] * 0x1e35a7bdu) >> (32 - cache)] = px[k];
        k++;
    }
    ok = 1;
out:
    free(which); free(code); free(room); free(keep);
    if (!ok) { free(px); px = NULL; }
    return px;
}
static uint32_t xfo_plus(uint32_t a, uint32_t b) { return (((a & 0xFF00FF00u) + (b & 0xFF00FF00u)) & 0xFF00FF00u) | (((a & 0x00FF00FFu) + (b & 0x00FF00FFu)) & 0x00FF00FFu); }
static uint32_t xfo_minus(uint32_t a, uint32_t b) { uint32_t r = 0; for (int s = 0; s < 32; s += 8) r |= (((a >> s) - (b >> s)) & 255u) << s; return r; }
static uint32_t xfo_mid(uint32_t a, uint32_t b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }
static int xfo_clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static uint32_t xfo_guess(uint32_t mode, uint32_t l, uint32_t t, uint32_t tr, uint32_t tl) {
    switch (mode) {
    case 1: return l; case 2: return t; case 3: return tr; case 4: return tl; case 5: return xfo_mid(xfo_mid(l, tr), t); case 6: return xfo_mid(l, tl); case 7: return xfo_mid(l, t); case 8: return xfo_mid(tl, t); case 9: return xfo_mid(t, tr);
    case 10: return xfo_mid(xfo_mid(l, tl), xfo_mid(t, tr));
    case 11: { int a = 0, b = 0; for (int s = 0; s < 32; s += 8) { const int L = (int)(l >> s & 255), T = (int)(t >> s & 255), Z = (int)(tl >> s & 255); a += abs(T - Z); b += abs(L - Z); } return a < b ? l : t; }
    case 12: { uint32_t r = 0; for (int s = 0; s < 32; s += 8) r |= (uint32_t)xfo_clip((int)(l >> s & 255) + (int)(t >> s & 255) - (int)(tl >> s & 255)) << s; return r; }
    case 13: { const uint32_t m = xfo_mid(l, t); uint32_t r = 0; for (int s = 0; s < 32; s += 8) { const int a = (int)(m >> s & 255); r |= (uint32_t)xfo_clip(a + (a - (int)(tl >> s & 255)) / 2) << s; } return r; }
    default: return 0xFF000000u;
    }
}
/* what stands behind the head of a VP8L chunk -> w x h colours, free(). */
static uint32_t *xfo_vp8l(const uint8_t *p, uint64_t n, uint32_t *w, uint32_t *h, int *alpha) {
    XfoBits b = {p + 1, p + n, 0, 0, 0}; struct { uint32_t kind, bits, w, *v; } t[4] = {{0}}; uint32_t many = 0, seen = 0, *px = NULL;
    if (n < 6 || p[0] != 0x2F) return NULL;
    *w = xfo_bits(&b, 14) + 1; *h = xfo_bits(&b, 14) + 1; *alpha = (int)xfo_bits(&b, 1); if (xfo_bits(&b, 3)) return NULL;
    uint32_t x = *w;
    if ((uint64_t)*w * *h > XG_MOST / 4) return NULL;
    while (xfo_bits(&b, 1)) {
        const uint32_t kind = xfo_bits(&b, 2); if (many == 4 || seen >> kind & 1) goto out;
        seen |= 1u << kind; t[many].kind = kind; t[many].w = x; t[many].bits = 0; t[many].v = NULL; many++;
        if (kind < 2) { const uint32_t s = xfo_bits(&b, 3) + 2; t[many - 1].bits = s; if (!(t[many - 1].v = xfo_vp8l_pixels(&b, (x + (1u << s) - 1) >> s, (*h + (1u << s) - 1) >> s, 0, 1))) goto out; }
        else if (kind == 3) {
            const uint32_t m = xfo_bits(&b, 8) + 1, s = m <= 2 ? 3 : m <= 4 ? 2 : m <= 16 ? 1 : 0; uint32_t *in = xfo_vp8l_pixels(&b, m, 1, 0, 1), *all = (uint32_t *)calloc(256, 4);
            if (!in || !all) { free(in); free(all); goto out; }
            for (uint32_t k = 0; k < m; k++) all[k] = k ? xfo_plus(in[k], all[k - 1]) : in[k];
            free(in); t[many - 1].v = all; t[many - 1].bits = s; x = (x + (1u << s) - 1) >> s;
        }
    }
    if (!(px = xfo_vp8l_pixels(&b, x, *h, 1, 0))) goto out;
    while (many) {                                                   /* undone from the last to the first */
        const uint32_t kind = t[--many].kind, s = t[many].bits, W = t[many].w, *v = t[many].v, bw = (W + (1u << s) - 1) >> s;
        if (kind == 2) { for (uint64_t k = 0; k < (uint64_t)W * *h; k++) { const uint32_t g = px[k] >> 8 & 255; px[k] = xfo_plus(px[k], g << 16 | g); } }
        else if (kind == 1) { for (uint32_t i = 0; i < *h; i++) for (uint32_t j = 0; j < W; j++) { uint32_t *q = px + (uint64_t)i * W + j; const uint32_t e = v[(uint64_t)(i >> s) * bw + (j >> s)]; const int g = (int8_t)(*q >> 8); const uint32_t r = ((*q >> 16) + (uint32_t)((int8_t)e * g >> 5)) & 255u, l = (*q + (uint32_t)((int8_t)(e >> 8) * g >> 5) + (uint32_t)((int8_t)(e >> 16) * (int8_t)r >> 5)) & 255u; *q = (*q & 0xFF00FF00u) | r << 16 | l; } }
        else if (kind == 0) {
            for (uint32_t i = 0; i < *h; i++) for (uint32_t j = 0; j < W; j++) {
                uint32_t *q = px + (uint64_t)i * W + j;
                const uint32_t g = !i && !j ? 0xFF000000u : !i ? q[-1] : !j ? q[-(int64_t)W] : xfo_guess(v[(uint64_t)(i >> s) * bw + (j >> s)] >> 8 & 15, q[-1], q[-(int64_t)W], q[1 - (int64_t)W], q[-1 - (int64_t)W]);
                *q = xfo_plus(*q, g);
            }
        } else {
            uint32_t *z = (uint32_t *)malloc((size_t)W * *h * 4 + 4); if (!z) { free(px); px = NULL; many++; goto out; }
            const uint32_t each = 8u >> s, mask = (1u << each) - 1;
            for (uint32_t i = 0; i < *h; i++) for (uint32_t j = 0; j < W; j++) z[(uint64_t)i * W + j] = v[(px[(uint64_t)i * bw + (j >> s)] >> 8 & 255) >> (j & ((1u << s) - 1)) * each & mask];
            free(px); px = z;
        }
        free(t[many].v);
    }
    return px;
out:
    while (many) free(t[--many].v);
    return NULL;
}
/* the next chunk of a RIFF file: its data p[*b .. *b + *len), *at behind it. 0: none */
static int xfo_chunk(const uint8_t *p, uint64_t n, uint64_t *at, const uint8_t **name, uint64_t *b, uint64_t *len) {
    if (*at >= n || n - *at < 8) return 0;
    *name = p + *at; *len = xg_l32(p + *at + 4); *b = *at + 8; if (*len > n - *b) *len = n - *b;
    *at = *b + *len + (*len & 1); return 1;
}
/* codecs/entry.c: films */
static int xk_film(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, int64_t from, int64_t to, int64_t step, XGim *o);
static int xk_raw(XCtx *c, const uint8_t *p, uint64_t n, XGim *o);
static int xad_picture(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, XGim *o);      /* utils/addons/media.c: -3 when there is no add-on for it */
static int xfo_webp(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    const int film = f->kind == XG_VIDEO; const uint32_t many = film ? (uint32_t)f->frames : 1; uint64_t at = 12, b, len; const uint8_t *name; uint32_t k = 0;
    if (!f->w || !f->h || f->frames > n / 16 + 1) return -1;
    if (xg_new(c, &xfo_as, f->w, f->h, f->ch, many, o)) return -2;
    o->film = film; o->fps = f->fps; const uint64_t each = (uint64_t)f->w * f->h * f->ch; double *canvas = xla_room(c, each); if (!canvas) return -2;
    while (k < many && xfo_chunk(p, n, &at, &name, &b, &len)) {
        uint32_t x = 0, y = 0, w, h; int blend = 0, drop = 0, alpha; uint64_t from = b, size = len;
        if (!memcmp(name, "ANMF", 4) && len >= 16) {
            const uint8_t *q = p + b; x = 2 * (xg_l16(q) | (uint32_t)q[2] << 16); y = 2 * (xg_l16(q + 3) | (uint32_t)q[5] << 16); blend = !(q[15] & 2); drop = q[15] & 1;
            uint64_t in = b + 16; int have = 0;
            while (!have && xfo_chunk(p, b + len, &in, &name, &from, &size)) have = !memcmp(name, "VP8L", 4) || !memcmp(name, "VP8 ", 4);
            if (!have) return -1;
        } else if (memcmp(name, "VP8L", 4) && memcmp(name, "VP8 ", 4)) continue;
        if (name[3] != 'L') { const int rc = f->frames > 1 ? -3 : xad_picture(c, p, n, f, o); if (rc != -3) return rc; x_no(c, VU_E_UNSUPPORTED, "this WebP picture is packed with loss (VP8), which is not read here; its size can be asked for"); return -2; }
        uint32_t *px = xfo_vp8l(p + from, size, &w, &h, &alpha); if (!px) return -1;
        if (x + w > f->w || y + h > f->h) { free(px); return -1; }
        for (uint32_t i = 0; i < h; i++) for (uint32_t j = 0; j < w; j++) {
            const uint32_t u = px[(uint64_t)i * w + j]; double *d = canvas + ((uint64_t)(y + i) * f->w + x + j) * f->ch; const double a = f->ch == 4 && blend ? (u >> 24) / 255.0 : 1, under = f->ch == 4 ? d[3] / 255 * (1 - a) : 0, sum = a + under;
            for (int q = 0; q < 3; q++) d[q] = sum > 0 ? nearbyint(((u >> (16 - 8 * q) & 255) * a + d[q] * under) / sum) : 0;
            if (f->ch == 4) d[3] = blend ? nearbyint(sum * 255) : u >> 24;
        }
        free(px); memcpy(xi_at(o, k++, 0, 0), canvas, (size_t)each * 8);
        if (drop) for (uint32_t i = 0; i < h; i++) memset(canvas + ((uint64_t)(y + i) * f->w + x) * f->ch, 0, (size_t)w * f->ch * 8);
    }
    return k == many ? 0 : -1;
}

/* writing: bits, the lowest first */
typedef struct { uint8_t *p; uint64_t n, cap, acc; int have, bad; } XfoOut;
static void xfo_say(XfoOut *w, uint32_t v, int bits) {
    w->acc |= (uint64_t)v << w->have; w->have += bits;
    while (w->have >= 8) {
        if (w->n == w->cap) { const uint64_t cap = w->cap * 2 + 4096; uint8_t *q = (uint8_t *)realloc(w->p, (size_t)cap); if (!q) { w->bad = 1; w->have = 0; w->acc = 0; return; } w->p = q; w->cap = cap; }
        w->p[w->n++] = (uint8_t)w->acc; w->acc >>= 8; w->have -= 8;
    }
}
/* the lengths of the best prefix code with at most `most` bits (Huffman; too long: the counts are made more alike) */
static void xfo_lengths(const uint32_t *count, uint32_t n, uint32_t most, uint8_t *len) {
    uint64_t v[2 * 280] = {0}; uint32_t up[2 * 280] = {0}, list[280], used = 0; memset(len, 0, n);
    for (uint32_t k = 0; k < n; k++) if (count[k]) list[used++] = k;
    if (used == 1) len[list[0]] = 1;
    if (used < 2) return;
    for (uint32_t soft = 0;; soft++) {
        uint32_t live[280], m = used, next = n, top = 0;
        for (uint32_t k = 0; k < used; k++) { live[k] = list[k]; v[list[k]] = (count[list[k]] >> soft) + 1; }
        while (m > 1) {                                              /* the two rarest become one */
            uint32_t a = 0, b = 1; if (v[live[1]] < v[live[0]]) { a = 1; b = 0; }
            for (uint32_t k = 2; k < m; k++) { if (v[live[k]] < v[live[a]]) { b = a; a = k; } else if (v[live[k]] < v[live[b]]) b = k; }
            v[next] = v[live[a]] + v[live[b]]; up[live[a]] = up[live[b]] = next; const uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
            live[lo] = next++; live[hi] = live[--m];
        }
        for (uint32_t k = 0; k < used; k++) { uint32_t d = 0; for (uint32_t q = list[k]; q != next - 1; q = up[q]) d++; len[list[k]] = (uint8_t)(d > 255 ? 255 : d); if (d > top) top = d; }
        if (top <= most) return;
    }
}
typedef struct { uint8_t len[280]; uint16_t code[280]; } XfoPut;     /* the codes with their bits turned round; len 0 where nothing has to be said */
static void xfo_codes(XfoPut *q, const uint8_t *len, uint32_t n) {
    uint32_t next[17] = {0}, count[17] = {0}, used = 0, code = 0; memset(q, 0, sizeof *q);
    for (uint32_t k = 0; k < n; k++) if (len[k]) { count[len[k]]++; used++; }
    if (used < 2) return;
    for (int l = 1; l < 16; l++) { code = (code + count[l - 1]) << 1; next[l] = code; }
    for (uint32_t k = 0; k < n; k++) if (len[k]) { const uint32_t v = next[len[k]]++; uint32_t back = 0; for (int i = 0; i < len[k]; i++) back |= (v >> i & 1) << (len[k] - 1 - i); q->len[k] = len[k]; q->code[k] = (uint16_t)back; }
}
static void xfo_say_code(XfoOut *w, const uint32_t *count, uint32_t n, XfoPut *q) {
    static const uint8_t order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint32_t used = 0, a = 0, b = 0; uint8_t len[280]; for (uint32_t k = 0; k < n; k++) if (count[k]) { if (!used) a = k; b = k; used++; }
    if (used <= 2 && b < 256) {                                      /* one or two signs are named */
        xfo_say(w, 1, 1); xfo_say(w, used == 2, 1); xfo_say(w, 1, 1); xfo_say(w, a, 8); if (used == 2) xfo_say(w, b, 8);
        memset(len, 0, sizeof len); len[a] = len[b] = 1; xfo_codes(q, len, n); return;
    }
    xfo_lengths(count, n, 15, len); xfo_codes(q, len, n);
    uint8_t t[280], extra[280], few[19]; uint32_t m = 0, hist[19] = {0}; XfoPut s;
    for (uint32_t k = 0; k < n;) {
        uint32_t r = 1; while (k + r < n && len[k + r] == len[k] && r < 138) r++;
        if (!len[k] && r >= 3) { t[m] = r > 10 ? 18 : 17; extra[m] = (uint8_t)(r > 10 ? r - 11 : r - 3); k += r; }
        else { t[m] = len[k++]; extra[m] = 0; }
        hist[t[m++]]++;
    }
    xfo_lengths(hist, 19, 7, few); xfo_codes(&s, few, 19); xfo_say(w, 0, 1); xfo_say(w, 15, 4);
    for (uint32_t k = 0; k < 19; k++) xfo_say(w, few[order[k]], 3);
    xfo_say(w, 0, 1);
    for (uint32_t k = 0; k < m; k++) { xfo_say(w, s.code[t[k]], s.len[t[k]]); if (t[k] > 16) xfo_say(w, extra[k], t[k] == 17 ? 3 : 7); }
}
static uint32_t xfo_split(uint32_t v, uint32_t *extra, int *bits) { if (v <= 4) { *extra = 0; *bits = 0; return v - 1; } const uint32_t d = v - 1; const int top = 31 - __builtin_clz(d); *bits = top - 1; *extra = d & ((1u << (top - 1)) - 1); return 2 * (uint32_t)top + (d >> (top - 1) & 1); }
/* one picture as VP8L -> free(w->p). 0, or -1: no memory */
static int xfo_vp8l_out(const XGim *g, uint32_t f, XfoOut *w) {
    const uint32_t W = g->w, H = g->h; const uint64_t N = (uint64_t)W * H; uint32_t *px = (uint32_t *)malloc((size_t)N * 4 + 4), *d = (uint32_t *)malloc((size_t)N * 4 + 4), (*h)[280] = (uint32_t (*)[280])calloc(5, sizeof *h); XfoPut *code = (XfoPut *)malloc(5 * sizeof *code); int alpha = 0;
    if (!px || !d || !h || !code) { free(px); free(d); free(h); free(code); return -1; }
    for (uint64_t k = 0; k < N; k++) { uint8_t q[4]; xfo_rgba(g, xi_at(g, f, 0, 0) + k * g->ch, q); alpha |= q[3] != 255; px[k] = (uint32_t)q[3] << 24 | (uint32_t)(uint8_t)(q[0] - q[1]) << 16 | (uint32_t)q[1] << 8 | (uint32_t)(uint8_t)(q[2] - q[1]); }
    for (uint32_t i = 0; i < H; i++) for (uint32_t j = 0; j < W; j++) { const uint32_t *q = px + (uint64_t)i * W + j; d[(uint64_t)i * W + j] = xfo_minus(*q, !i && !j ? 0xFF000000u : !i ? q[-1] : !j ? q[-(int64_t)W] : xfo_guess(11, q[-1], q[-(int64_t)W], 0, q[-1 - (int64_t)W])); }
    for (int turn = 0; turn < 2; turn++) {                           /* counted first, then written; places like the one before are copied */
        if (turn) {
            xfo_say(w, 0x2F, 8); xfo_say(w, W - 1, 14); xfo_say(w, H - 1, 14); xfo_say(w, (uint32_t)alpha, 1); xfo_say(w, 0, 3);
            xfo_say(w, 1, 1); xfo_say(w, 2, 2);                      /* green is taken from red and blue */
            xfo_say(w, 1, 1); xfo_say(w, 0, 2); xfo_say(w, 7, 3); xfo_say(w, 0, 1); static const uint8_t only[5] = {11, 0, 0, 255, 0};      /* predictor 11 for all blocks */
            for (int k = 0; k < 5; k++) { xfo_say(w, 1, 1); xfo_say(w, 0, 1); xfo_say(w, 1, 1); xfo_say(w, only[k], 8); }
            xfo_say(w, 0, 1); xfo_say(w, 0, 1); xfo_say(w, 0, 1);    /* no more transforms, no cache, one group */
            for (int k = 0; k < 5; k++) xfo_say_code(w, h[k], k == 0 ? 280 : k == 4 ? 40 : 256, &code[k]);
        }
        for (uint64_t k = 0; k < N;) {
            uint32_t r = 0; if (k) while (r < 4096 && k + r < N && d[k + r] == d[k - 1]) r++;
            if (r >= 3) {
                uint32_t e; int bits; const uint32_t s = 256 + xfo_split(r, &e, &bits);
                if (!turn) { h[0][s]++; h[4][1]++; } else { xfo_say(w, code[0].code[s], code[0].len[s]); xfo_say(w, e, bits); xfo_say(w, code[4].code[1], code[4].len[1]); }      /* 1: the distance (1, 0) */
                k += r; continue;
            }
            const uint32_t v = d[k++], part[4] = {v >> 8 & 255, v >> 16 & 255, v & 255, v >> 24};
            for (int q = 0; q < 4; q++) { if (!turn) h[q][part[q]]++; else xfo_say(w, code[q].code[part[q]], code[q].len[part[q]]); }
        }
    }
    xfo_say(w, 0, 7); free(px); free(d); free(h); free(code); return w->bad ? -1 : 0;
}
static int xfo_webp_out(XCtx *c, const XGim *g, XVal *o) {
    WJBuf b = {0}; if (g->w > 16384 || g->h > 16384) return x_no(c, VU_E_LIMIT, "a WebP picture has at most 16384 places in a line");
    wjb_put(&b, "RIFF\0\0\0\0WEBP", 12); const uint32_t ms = (uint32_t)nearbyint(1000 / xi_fps(g));
    if (g->film) { wjb_put(&b, "VP8X", 4); xfo_put(&b, 10, 4, 0); xfo_put(&b, 2 | (g->ch == 2 || g->ch == 4 ? 16 : 0), 4, 0); xfo_put(&b, g->w - 1, 3, 0); xfo_put(&b, g->h - 1, 3, 0); wjb_put(&b, "ANIM", 4); xfo_put(&b, 6, 4, 0); xfo_put(&b, 0, 6, 0); }
    for (uint32_t f = 0; f < g->frames; f++) {
        XfoOut w = {0}; if (xfo_vp8l_out(g, f, &w)) { free(w.p); free(b.p); return x_big(c); }
        const uint64_t pad = w.n & 1;
        if (b.n + w.n > 0xFFFFF000u) { free(w.p); free(b.p); return x_no(c, VU_E_LIMIT, "the film is too long for a WebP file"); }
        if (g->film) { wjb_put(&b, "ANMF", 4); xfo_put(&b, 24 + w.n + pad, 4, 0); xfo_put(&b, 0, 6, 0); xfo_put(&b, g->w - 1, 3, 0); xfo_put(&b, g->h - 1, 3, 0); xfo_put(&b, ms ? ms : 1, 3, 0); xfo_put(&b, 2, 1, 0); }
        wjb_put(&b, "VP8L", 4); xfo_put(&b, w.n, 4, 0); wjb_put(&b, w.p, w.n); if (pad) xfo_put(&b, 0, 1, 0);
        free(w.p);
    }
    xfo_patch(&b, 4, (uint32_t)(b.n - 8)); return xv_buf(c, XV_BYTES, &b, o);
}

/* ---------------------------------------------------------------- JPEG, written */

typedef struct { uint8_t *p; uint64_t n, cap; uint32_t acc; int have; } XfoJ;
static void xfo_jbits(XfoJ *w, uint32_t v, int bits) {               /* the highest first; the caller has seen to the room */
    while (bits > 0) {
        const int k = bits < 8 ? bits : 8; bits -= k; w->acc = w->acc << k | (v >> bits & ((1u << k) - 1)); w->have += k;
        if (w->have >= 8) { const uint8_t x = (uint8_t)(w->acc >> (w->have - 8)); w->p[w->n++] = x; if (x == 0xFF) w->p[w->n++] = 0; w->have -= 8; }
    }
}
static void xfo_block(XfoJ *w, double (*const C)[8], const double *s, const uint8_t *q, const JpHuff *dc, const JpHuff *ac, int *was) {
    double t[8][8], f[64]; int z[64];
    for (int y = 0; y < 8; y++) for (int u = 0; u < 8; u++) { double a = 0; for (int x = 0; x < 8; x++) a += C[u][x] * s[8 * y + x]; t[y][u] = a; }
    for (int v = 0; v < 8; v++) for (int u = 0; u < 8; u++) { double a = 0; for (int y = 0; y < 8; y++) a += C[v][y] * t[y][u]; f[8 * v + u] = a; }
    for (int k = 0; k < 64; k++) z[k] = (int)nearbyint(fmax(-1023, fmin(1023, f[jp_zig[k]] / q[k])));
    const int d = z[0] - *was, n = jp_bits((uint32_t)abs(d)); *was = z[0];
    xfo_jbits(w, dc->code[n], dc->len[n]); xfo_jbits(w, (uint32_t)(d < 0 ? d - 1 : d), n);
    int run = 0;
    for (int k = 1; k < 64; k++) {
        if (!z[k]) { run++; continue; }
        while (run > 15) { xfo_jbits(w, ac->code[0xF0], ac->len[0xF0]); run -= 16; }
        const int m = jp_bits((uint32_t)abs(z[k])); xfo_jbits(w, ac->code[run << 4 | m], ac->len[run << 4 | m]); xfo_jbits(w, (uint32_t)(z[k] < 0 ? z[k] - 1 : z[k]), m); run = 0;
    }
    if (run) xfo_jbits(w, ac->code[0], ac->len[0]);
}
/* one picture of g as a whole file; 0, or -1: no memory */
static int xfo_jpeg_one(const XGim *g, uint32_t f, int quality, WJBuf *b) {
    uint8_t *dict = (uint8_t *)malloc(JP_DICT), q[128]; JpHuff *h = (JpHuff *)malloc(4 * sizeof *h); XfoJ w = {0}; const uint32_t nc = g->ch < 3 ? 1 : 3, two = nc == 3 && quality < 90 ? 2 : 1, M = 8 * two; int was[3] = {0}, rc = -1; double C[8][8];
    for (int u = 0; u < 8; u++) for (int x = 0; x < 8; x++) C[u][x] = cos((2 * x + 1) * u * XEA_PI / 16) * (u ? 0.5 : 0.35355339059327376);
    if (!dict || !h) goto out;
    jp_dict(dict); const uint8_t *codes = dict + 51 * 128;
    for (int k = 0; k < 128; k++) { const int v = quality >= 50 ? dict[(quality - 50) * 128 + k] : (dict[k] * (5000 / quality) + 50) / 100; q[k] = (uint8_t)(v < 1 ? 1 : v > 255 ? 255 : v); }
    for (uint64_t at = 0, k = 0; k < 4 && at + 17 <= 416; k++) {     /* class and number, how many of each length, the signs */
        int m = 0; for (int i = 1; i < 17; i++) m += codes[at + (uint64_t)i];
        if (at + 17 + (uint64_t)m > 416 || jp_huff(&h[(codes[at] >> 4) * 2 + (codes[at] & 1)], codes + at + 1, codes + at + 17, m)) goto out;
        at += 17 + (uint64_t)m;
    }
    wjb_put(b, "\xFF\xD8\xFF\xE0\0\x10JFIF\0\1\1\0\0\1\0\1\0\0", 20);
    for (uint32_t k = 0; k < (nc == 3 ? 2u : 1u); k++) { wjb_put(b, "\xFF\xDB\0\x43", 4); xfo_put(b, k, 1, 1); wjb_put(b, q + 64 * k, 64); }
    wjb_put(b, "\xFF\xC0", 2); xfo_put(b, 8 + 3 * nc, 2, 1); xfo_put(b, 8, 1, 1); xfo_put(b, g->h, 2, 1); xfo_put(b, g->w, 2, 1); xfo_put(b, nc, 1, 1);
    for (uint32_t k = 0; k < nc; k++) { xfo_put(b, k + 1, 1, 1); xfo_put(b, k ? 0x11 : two * 17, 1, 1); xfo_put(b, k > 0, 1, 1); }
    wjb_put(b, "\xFF\xC4", 2); xfo_put(b, 418, 2, 1); wjb_put(b, codes, 416);
    wjb_put(b, "\xFF\xDA", 2); xfo_put(b, 6 + 2 * nc, 2, 1); xfo_put(b, nc, 1, 1);
    for (uint32_t k = 0; k < nc; k++) { xfo_put(b, k + 1, 1, 1); xfo_put(b, k ? 0x11 : 0, 1, 1); }
    xfo_put(b, 0x3F00, 3, 1);                                        /* 0, 63, 0 */
    for (uint32_t y = 0; y < g->h; y += M) for (uint32_t x = 0; x < g->w; x += M) {
        double s[3][256], part[64]; uint8_t p[4];
        if (w.cap - w.n < 4096) { const uint64_t cap = w.cap * 2 + 65536; uint8_t *r = (uint8_t *)realloc(w.p, (size_t)cap); if (!r) goto out; w.p = r; w.cap = cap; }      /* 6 blocks of 64 numbers of at most 27 bits, doubled: below 2.6 KiB */
        for (uint32_t i = 0; i < M; i++) for (uint32_t j = 0; j < M; j++) {
            xfo_rgba(g, xi_at(g, f, y + i < g->h ? y + i : g->h - 1, x + j < g->w ? x + j : g->w - 1), p); const uint32_t k = i * M + j;
            if (nc == 1) { s[0][k] = p[0] - 128.0; continue; }
            s[0][k] = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2] - 128; s[1][k] = -0.168735892 * p[0] - 0.331264108 * p[1] + 0.5 * p[2]; s[2][k] = 0.5 * p[0] - 0.418687589 * p[1] - 0.081312411 * p[2];
        }
        for (uint32_t k = 0; k < two * two; k++) { for (uint32_t i = 0; i < 64; i++) part[i] = s[0][(k / two * 8 + i / 8) * M + k % two * 8 + i % 8]; xfo_block(&w, C, part, q, &h[0], &h[2], &was[0]); }
        for (uint32_t k = 1; k < nc; k++) {
            for (uint32_t i = 0; i < 64; i++) { if (two == 1) { part[i] = s[k][i]; continue; } const uint32_t e = i / 8 * 2 * M + i % 8 * 2; part[i] = (s[k][e] + s[k][e + 1] + s[k][e + M] + s[k][e + M + 1]) / 4; }
            xfo_block(&w, C, part, q + 64, &h[1], &h[3], &was[k]);
        }
    }
    if (w.have) xfo_jbits(&w, 127, 8 - w.have);                      /* the last byte is filled with ones */
    wjb_put(b, w.p, w.n); wjb_put(b, "\xFF\xD9", 2); rc = 0;
out:
    free(dict); free(h); free(w.p); return rc;
}

/* ---------------------------------------------------------------- colours: as few as possible, and GIF */

/* the colours of v (n places of ch numbers, 0 .. 255) -> at most k of them in pal: all of them when there are no more, else median cut. The box with the widest spread, weighted by its places, is cut where half of them lie */
typedef struct { uint32_t at, n; uint64_t many; double wide; int axis; } XfoBox;
typedef struct { uint8_t c[3]; uint32_t many; } XfoCol;
static int xfo_c0(const void *a, const void *b) { return ((const XfoCol *)a)->c[0] - ((const XfoCol *)b)->c[0]; }
static int xfo_c1(const void *a, const void *b) { return ((const XfoCol *)a)->c[1] - ((const XfoCol *)b)->c[1]; }
static int xfo_c2(const void *a, const void *b) { return ((const XfoCol *)a)->c[2] - ((const XfoCol *)b)->c[2]; }
static void xfo_box(const XfoCol *v, XfoBox *b) {
    int lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0}; b->many = 0;
    for (uint32_t k = b->at; k < b->at + b->n; k++) { b->many += v[k].many; for (int q = 0; q < 3; q++) { if (v[k].c[q] < lo[q]) lo[q] = v[k].c[q]; if (v[k].c[q] > hi[q]) hi[q] = v[k].c[q]; } }
    b->axis = 1; for (int q = 0; q < 3; q += 2) if (hi[q] - lo[q] > hi[b->axis] - lo[b->axis]) b->axis = q;
    b->wide = b->n < 2 ? 0 : (hi[b->axis] - lo[b->axis]) * sqrt((double)b->many);
}
static int xfo_colours(XCtx *c, const uint8_t *rgba, uint64_t n, uint32_t k, uint8_t *pal, uint32_t *have) {
    enum { ALL = 1 << 18 };                                          /* 6 bits of every colour */
    static int (*const by[3])(const void *, const void *) = {xfo_c0, xfo_c1, xfo_c2}; uint32_t m = 0, boxes = 1; uint8_t few[256][3]; uint32_t nfew = 0; int exact = 1;
    for (uint64_t i = 0; i < n && exact; i++) {
        const uint8_t *p = rgba + 4 * i; if (p[3] < 128) continue;
        uint32_t q = nfew; while (q > 0 && memcmp(few[q - 1], p, 3)) q--;
        if (q) continue;
        if (nfew == k) { exact = 0; break; }
        memcpy(few[nfew++], p, 3);
    }
    if (exact) { memcpy(pal, few, (size_t)nfew * 3); if (!nfew) memset(pal, 0, 3); *have = nfew ? nfew : 1; return 0; }
    uint64_t *sum = (uint64_t *)xm_get(c->mem, (uint64_t)ALL * 32); if (!sum) return x_big(c);
    memset(sum, 0, (size_t)ALL * 32);
    for (uint64_t i = 0; i < n; i++) { const uint8_t *p = rgba + 4 * i; if (p[3] < 128) continue; uint64_t *s = sum + 4 * (uint64_t)((uint32_t)(p[0] >> 2) << 12 | (uint32_t)(p[1] >> 2) << 6 | p[2] >> 2); s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; s[3]++; }
    for (uint32_t i = 0; i < ALL; i++) m += sum[4 * (uint64_t)i + 3] > 0;
    XfoCol *v = (XfoCol *)xm_get(c->mem, (uint64_t)m * sizeof *v + 8); XfoBox box[256]; if (!v) return x_big(c);
    m = 0; for (uint32_t i = 0; i < ALL; i++) { const uint64_t *s = sum + 4 * (uint64_t)i; if (!s[3]) continue; for (int q = 0; q < 3; q++) v[m].c[q] = (uint8_t)((s[q] + s[3] / 2) / s[3]); v[m++].many = (uint32_t)(s[3] > UINT32_MAX ? UINT32_MAX : s[3]); }
    box[0].at = 0; box[0].n = m; xfo_box(v, &box[0]);
    while (boxes < k) {
        uint32_t b = 0; for (uint32_t i = 1; i < boxes; i++) if (box[i].wide > box[b].wide) b = i;
        if (box[b].wide <= 0) break;
        qsort(v + box[b].at, box[b].n, sizeof *v, by[box[b].axis]);
        uint64_t s = 0; uint32_t cut = 1; for (; cut < box[b].n; cut++) { s += v[box[b].at + cut - 1].many; if (2 * s >= box[b].many) break; }
        if (cut >= box[b].n) cut = box[b].n - 1;
        box[boxes].at = box[b].at + cut; box[boxes].n = box[b].n - cut; box[b].n = cut; xfo_box(v, &box[b]); xfo_box(v, &box[boxes++]);
    }
    for (uint32_t i = 0; i < boxes; i++) { double s[3] = {0}, w = 0; for (uint32_t q = box[i].at; q < box[i].at + box[i].n; q++) { w += v[q].many; for (int z = 0; z < 3; z++) s[z] += (double)v[q].c[z] * v[q].many; } for (int z = 0; z < 3; z++) pal[3 * i + (uint32_t)z] = (uint8_t)nearbyint(s[z] / (w > 0 ? w : 1)); }
    *have = boxes; return 0;
}
static uint32_t xfo_nearest(const uint8_t *pal, uint32_t n, double r, double g, double b) { uint32_t at = 0; double best = INFINITY; for (uint32_t k = 0; k < n; k++) { const double x = r - pal[3 * k], y = g - pal[3 * k + 1], z = b - pal[3 * k + 2], d = x * x + y * y + z * z; if (d < best) { best = d; at = k; } } return at; }
/* every place -> the number of its colour. dither: what is lost goes to the neighbours, 7 3 5 1 of 16 */
static int xfo_index(XCtx *c, const uint8_t *rgba, uint32_t w, uint32_t h, const uint8_t *pal, uint32_t n, int dither, uint8_t *ix) {
    if (!dither) {
        uint32_t key[1024], val[1024]; memset(key, 255, sizeof key);
        for (uint64_t k = 0; k < (uint64_t)w * h; k++) { const uint8_t *p = rgba + 4 * k; const uint32_t v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2], s = v * 2654435761u >> 22; if (key[s] != v) { key[s] = v; val[s] = xfo_nearest(pal, n, p[0], p[1], p[2]); } ix[k] = (uint8_t)val[s]; }
        return 0;
    }
    const uint64_t line = 3 * ((uint64_t)w + 2); double *now = xla_room(c, 2 * line), *next = now + line; if (!now) return -1;
    for (uint32_t y = 0; y < h; y++) {
        memset(next, 0, (size_t)line * 8);
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *p = rgba + 4 * ((uint64_t)y * w + x); double v[3]; for (uint32_t q = 0; q < 3; q++) v[q] = fmin(255, fmax(0, p[q] + now[3 * (x + 1) + q]));
            const uint32_t k = xfo_nearest(pal, n, v[0], v[1], v[2]); ix[(uint64_t)y * w + x] = (uint8_t)k;
            for (uint32_t q = 0; q < 3; q++) { const double e = (v[q] - pal[3 * k + q]) / 16; now[3 * (x + 2) + q] += 7 * e; next[3 * x + q] += 3 * e; next[3 * (x + 1) + q] += 5 * e; next[3 * (x + 2) + q] += e; }
        }
        double *t = now; now = next; next = t;
    }
    return 0;
}
static int xfo_gif_out(XCtx *c, const XGim *g, int most, XVal *o) {
    const uint64_t N = (uint64_t)g->w * g->h; WJBuf b = {0}; uint8_t pal[768]; uint32_t have; const uint32_t cs = (uint32_t)fmax(2, nearbyint(100 / xi_fps(g)));
    uint8_t *px = (uint8_t *)xm_get(c->mem, N * 5 + 8), *ix = px + 4 * N; uint16_t *tab = (uint16_t *)xm_get(c->mem, 16384 * 2); uint32_t *key = (uint32_t *)xm_get(c->mem, 16384 * 4); if (!px || !tab || !key) return x_big(c);
    if (g->w > 65535 || g->h > 65535) return x_no(c, VU_E_LIMIT, "a GIF picture has at most 65535 places in a line");
    wjb_put(&b, "GIF89a", 6); xfo_put(&b, g->w, 2, 0); xfo_put(&b, g->h, 2, 0); xfo_put(&b, 0x70, 1, 0); xfo_put(&b, 0, 2, 0);
    if (g->frames > 1) wjb_put(&b, "\x21\xFF\x0BNETSCAPE2.0\3\1\0\0\0", 19);
    for (uint32_t f = 0; f < g->frames; f++) {
        int see = 0; for (uint64_t k = 0; k < N; k++) { xfo_rgba(g, xi_at(g, f, 0, 0) + k * g->ch, px + 4 * k); see |= px[4 * k + 3] < 128; }
        if (xfo_colours(c, px, N, (uint32_t)(see && most > 255 ? 255 : most), pal, &have) || xfo_index(c, px, g->w, g->h, pal, have, 0, ix)) { free(b.p); return -1; }
        if (see) { for (uint64_t k = 0; k < N; k++) if (px[4 * k + 3] < 128) ix[k] = (uint8_t)have; memset(pal + 3 * have, 0, 3); }
        const uint32_t all = have + (uint32_t)see; uint32_t deep = 1; while (1u << deep < all) deep++;
        wjb_put(&b, "\x21\xF9\4", 3); xfo_put(&b, see ? 9 : 4, 1, 0); xfo_put(&b, g->frames > 1 ? cs : 0, 2, 0); xfo_put(&b, see ? have : 0, 1, 0); xfo_put(&b, 0, 1, 0);
        xfo_put(&b, 0x2C, 1, 0); xfo_put(&b, 0, 4, 0); xfo_put(&b, g->w, 2, 0); xfo_put(&b, g->h, 2, 0); xfo_put(&b, 128 | (deep - 1), 1, 0);
        for (uint32_t k = 0; k < 1u << deep; k++) { if (k < all) wjb_put(&b, pal + 3 * k, 3); else xfo_put(&b, 0, 3, 0); }
        const uint32_t least = deep < 2 ? 2 : deep, clear = 1u << least; XfoOut w = {0}; uint32_t next = clear + 2, bits = least + 1, cur = ix[0]; memset(key, 255, 16384 * 4);
        xfo_put(&b, least, 1, 0); xfo_say(&w, clear, (int)bits);
        for (uint64_t k = 1; k < N; k++) {                           /* LZW: the longest piece that has been there, then one more */
            const uint32_t v = cur << 8 | ix[k]; uint32_t s = v * 2654435761u >> 18; while (key[s] != UINT32_MAX && key[s] != v) s = (s + 1) & 16383;
            if (key[s] == v) { cur = tab[s]; continue; }
            xfo_say(&w, cur, (int)bits); cur = ix[k];
            if (next < 4096) { key[s] = v; tab[s] = (uint16_t)next++; if (next == (1u << bits) + 1 && bits < 12) bits++; }
            else { xfo_say(&w, clear, (int)bits); memset(key, 255, 16384 * 4); next = clear + 2; bits = least + 1; }
        }
        xfo_say(&w, cur, (int)bits); next++; if (next == (1u << bits) + 1 && bits < 12) bits++;
        xfo_say(&w, clear + 1, (int)bits); xfo_say(&w, 0, 7); if (w.bad) { free(w.p); free(b.p); return x_big(c); }
        for (uint64_t k = 0; k < w.n; k += 255) { const uint64_t m = w.n - k < 255 ? w.n - k : 255; xfo_put(&b, m, 1, 0); wjb_put(&b, w.p + k, m); }
        xfo_put(&b, 0, 1, 0); free(w.p);
    }
    xfo_put(&b, 0x3B, 1, 0); return xv_buf(c, XV_BYTES, &b, o);
}

/* ---------------------------------------------------------------- AVI: JPEG pictures, plain sound */

static int xfo_avi_out(XCtx *c, const XGim *g, const XSnd *s, int quality, XVal *o) {
    WJBuf b = {0}, ix = {0}; const double fps = xi_fps(g); const uint32_t us = (uint32_t)nearbyint(1e6 / fps), rate = s ? (uint32_t)nearbyint(s->rate) : 0, ch = s ? s->ch : 0; uint64_t done = 0;
    if (g->w > 65535 || g->h > 65535) return x_no(c, VU_E_LIMIT, "the pictures are too large");
    wjb_put(&b, "RIFF\0\0\0\0AVI LIST\0\0\0\0hdrlavih", 28); xfo_put(&b, 56, 4, 0); const uint64_t hdrl = 16;
    const uint32_t top[14] = {us, 0, 0, 0x10, g->frames, 0, s ? 2 : 1, 0, g->w, g->h, 0, 0, 0, 0}; for (int k = 0; k < 14; k++) xfo_put(&b, top[k], 4, 0);
    wjb_put(&b, "LIST", 4); const uint64_t v = b.n; xfo_put(&b, 0, 4, 0); wjb_put(&b, "strlstrh", 8); xfo_put(&b, 56, 4, 0); wjb_put(&b, "vidsMJPG", 8);
    const uint32_t vid[10] = {0, 0, 0, us, 1000000, 0, g->frames, 0, UINT32_MAX, 0}; for (int k = 0; k < 10; k++) xfo_put(&b, vid[k], 4, 0);
    xfo_put(&b, 0, 4, 0); xfo_put(&b, g->w, 2, 0); xfo_put(&b, g->h, 2, 0); wjb_put(&b, "strf", 4); xfo_put(&b, 40, 4, 0);
    const uint32_t bmp[10] = {40, g->w, g->h, 1 | 24 << 16, 0x47504A4D, 0, 0, 0, 0, 0}; for (int k = 0; k < 10; k++) xfo_put(&b, bmp[k], 4, 0);
    xfo_patch(&b, v, (uint32_t)(b.n - v - 4));
    if (s) {
        wjb_put(&b, "LIST", 4); const uint64_t a = b.n; xfo_put(&b, 0, 4, 0); wjb_put(&b, "strlstrh", 8); xfo_put(&b, 56, 4, 0); wjb_put(&b, "auds\0\0\0\0", 8);
        const uint32_t aud[12] = {0, 0, 0, 1, rate, 0, (uint32_t)s->n, 0, UINT32_MAX, 2 * ch, 0, 0}; for (int k = 0; k < 12; k++) xfo_put(&b, aud[k], 4, 0);
        wjb_put(&b, "strf", 4); xfo_put(&b, 16, 4, 0); xfo_put(&b, 1, 2, 0); xfo_put(&b, ch, 2, 0); xfo_put(&b, rate, 4, 0); xfo_put(&b, (uint64_t)rate * 2 * ch, 4, 0); xfo_put(&b, 2 * ch, 2, 0); xfo_put(&b, 16, 2, 0); xfo_patch(&b, a, (uint32_t)(b.n - a - 4));
    }
    xfo_patch(&b, hdrl, (uint32_t)(b.n - hdrl - 4)); wjb_put(&b, "LIST", 4); const uint64_t movi = b.n; xfo_put(&b, 0, 4, 0); wjb_put(&b, "movi", 4);
    for (uint32_t f = 0; f < g->frames; f++) {                       /* a picture, then the sound that belongs to it */
        const uint64_t at = b.n; wjb_put(&b, "00dc", 4); xfo_put(&b, 0, 4, 0);
        if (xfo_jpeg_one(g, f, quality, &b)) { free(b.p); free(ix.p); return x_big(c); }
        const uint64_t len = b.n - at - 8; xfo_patch(&b, at + 4, (uint32_t)len); if (len & 1) xfo_put(&b, 0, 1, 0);
        wjb_put(&ix, "00dc", 4); xfo_put(&ix, 16, 4, 0); xfo_put(&ix, at - movi - 4, 4, 0); xfo_put(&ix, len, 4, 0);
        if (s) {
            uint64_t to = f + 1 == g->frames ? s->n : (uint64_t)((f + 1) / fps * s->rate); if (to > s->n) to = s->n;
            if (to > done) {
                const uint64_t from = b.n, m = (to - done) * ch * 2; wjb_put(&b, "01wb", 4); xfo_put(&b, m, 4, 0);
                for (uint64_t k = done * ch; k < to * ch; k++) { const double x = nearbyint(s->v[k] * 32767); xfo_put(&b, (uint64_t)(int64_t)(x < -32768 ? -32768 : x > 32767 ? 32767 : x), 2, 0); }
                wjb_put(&ix, "01wb", 4); xfo_put(&ix, 16, 4, 0); xfo_put(&ix, from - movi - 4, 4, 0); xfo_put(&ix, m, 4, 0); done = to;
            }
        }
        if (b.n > 0x7F000000u) { free(b.p); free(ix.p); return x_no(c, VU_E_LIMIT, "the film is too long for an AVI file, which ends at 2 GiB"); }
    }
    xfo_patch(&b, movi, (uint32_t)(b.n - movi - 4)); wjb_put(&b, "idx1", 4); xfo_put(&b, ix.n, 4, 0); wjb_put(&b, ix.p, ix.n); free(ix.p);
    xfo_patch(&b, 4, (uint32_t)(b.n - 8)); return xv_buf(c, XV_BYTES, &b, o);
}
/* walks through the pieces inside movi (also in rec lists). want: 'd' pictures, 'w' sound */
static int xfo_avi_next(const uint8_t *p, uint64_t n, uint64_t *at, int want, uint64_t *b, uint64_t *len) {
    const uint8_t *name; uint64_t was = *at;
    while (xfo_chunk(p, n, at, &name, b, len)) {
        if ((!memcmp(name, "LIST", 4) || !memcmp(name, "RIFF", 4)) && *len >= 4) { *at = was + 12; was = *at; continue; }
        if (name[0] >= '0' && name[0] <= '9' && name[1] >= '0' && name[1] <= '9' && name[2] == want && *len) return 1;
        was = *at;
    }
    return 0;
}
static int xfo_avi(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    uint64_t at = 12, b, len; uint32_t many = 0, k = 0; XgInfo in; XGim one = {0};
    uint8_t *dict = (uint8_t *)xm_get(c->mem, JP_DICT + 8); if (!dict) { x_big(c); return -2; }
    jp_dict(dict);
    while (xfo_avi_next(p, n, &at, 'd', &b, &len)) many++;
    if (!many) return -3;
    for (at = 12; xfo_avi_next(p, n, &at, 'd', &b, &len); k++) {
        const uint8_t *q = p + b; uint64_t m = len;
        if (len < 4 || q[0] != 0xFF || q[1] != 0xD8) return -3;
        int own = 0; { uint64_t i = 0, x, y; int mark; while ((mark = jp_marker(q, len, &i, &x, &y)) > 0 && mark != 0xDA && mark != 0xD9) own |= mark == 0xC4; }
        if (!own) {                                                  /* many cameras leave out the codes that everybody knows */
            uint8_t *z = (uint8_t *)xm_get(c->mem, len + 424); if (!z) { x_big(c); return -2; }
            memcpy(z, "\xFF\xD8\xFF\xC4\x01\xA2", 6); memcpy(z + 6, dict + 51 * 128, 416); memcpy(z + 422, q + 2, (size_t)len - 2); q = z; m = len + 420;
        }
        if (xg_info(q, m, &in) || strcmp(in.format, "jpeg")) return -1;
        const int rc = xg_jpeg(c, q, m, &in, &one); if (rc) return rc;
        if (!k && xg_new(c, &one, one.w, one.h, one.ch, many, o)) return -2;
        if (one.w != o->w || one.h != o->h || one.ch != o->ch) return -1;
        memcpy(xi_at(o, k, 0, 0), one.v, (size_t)one.w * one.h * one.ch * 8);
    }
    o->film = 1; o->fps = f->fps; return 0;
}

/* ---------------------------------------------------------------- sounds: G.711, AIFF, AU, FLAC */

static double xfo_ulaw(uint8_t u) { u = (uint8_t)~u; const int t = ((((u & 15) << 3) + 132) << (u >> 4 & 7)) - 132; return (u & 128 ? -t : t) / 32768.0; }
static double xfo_alaw(uint8_t a) { a ^= 0x55; const int e = a >> 4 & 7; int t = (a & 15) << 4; t = e ? (t + 264) << (e - 1) : t + 8; return (a & 128 ? t : -t) / 32768.0; }
/* samples of `bits` as they lie in files. kind: 0 whole numbers, 1 floating point, 2 u-law, 3 A-law */
static void xfo_samples(const uint8_t *b, uint64_t n, uint32_t bits, int kind, int big, double *v) {
    const uint32_t w = bits / 8;
    for (uint64_t k = 0; k < n; k++, b += w) {
        uint64_t u = 0; for (uint32_t i = 0; i < w; i++) u = u << 8 | b[big ? i : w - 1 - i];
        if (kind == 2) v[k] = xfo_ulaw(b[0]);
        else if (kind == 3) v[k] = xfo_alaw(b[0]);
        else if (kind == 1 && w == 4) { const uint32_t x = (uint32_t)u; float f; memcpy(&f, &x, 4); v[k] = isfinite(f) ? f : 0; }
        else if (kind == 1) { double f; memcpy(&f, &u, 8); v[k] = isfinite(f) ? f : 0; }
        else v[k] = (int32_t)((uint32_t)u << (32 - bits)) / 2147483648.0;
    }
}
static double xfo_wide(const uint8_t *p) { const int e = (int)(xg_b16(p) & 32767) - 16383 - 63; return ldexp((double)xg_b64(p + 2), e); }      /* 80 bits */
typedef struct { const uint8_t *data; uint64_t len, frames; uint32_t ch, bits; int kind, big; double rate; const char *codec; } XfoPcm;
static int xfo_aiff_head(const uint8_t *p, uint64_t n, XfoPcm *h) {
    memset(h, 0, sizeof *h); h->big = 1; h->codec = "pcm";
    for (uint64_t at = 12; at < n && n - at >= 8;) {
        uint64_t len = xg_b32(p + at + 4); const uint8_t *b = p + at + 8; if (len > n - at - 8) len = n - at - 8;
        if (!memcmp(p + at, "COMM", 4) && len >= 18) {
            h->ch = xg_b16(b); h->frames = xg_b32(b + 2); h->bits = (xg_b16(b + 6) + 7) / 8 * 8; h->rate = xfo_wide(b + 8);
            if (xg_is(p, n, 8, "AIFC") && len >= 22) {
                const uint8_t *t = b + 18;
                if (!memcmp(t, "sowt", 4)) h->big = 0;
                else if (!memcmp(t, "fl32", 4) || !memcmp(t, "FL32", 4) || !memcmp(t, "fl64", 4)) { h->kind = 1; h->bits = t[2] == '6' ? 64 : 32; }
                else if (!memcmp(t, "ulaw", 4) || !memcmp(t, "alaw", 4)) { h->kind = t[0] == 'u' ? 2 : 3; h->bits = 8; h->codec = t[0] == 'u' ? "ulaw" : "alaw"; }
                else if (memcmp(t, "NONE", 4)) return -1;
            }
        }
        if (!memcmp(p + at, "SSND", 4) && len >= 8) { const uint64_t skip = xg_b32(b); if (skip > len - 8) return -1; h->data = b + 8 + skip; h->len = len - 8 - skip; }
        at += 8 + len + (len & 1);
    }
    if (!h->data || !h->ch || !(h->rate > 0 && h->rate < 1e8) || !h->bits || h->bits > 64 || (h->bits > 32 && h->kind != 1)) return -1;
    const uint64_t have = h->len / ((uint64_t)h->ch * (h->bits / 8)); if (!h->frames || h->frames > have) h->frames = have;
    return 0;
}
static int xfo_au_head(const uint8_t *p, uint64_t n, XfoPcm *h) {
    static const uint8_t bits[8] = {0, 8, 8, 16, 24, 32, 32, 64}; memset(h, 0, sizeof *h);
    const uint32_t at = xg_b32(p + 4), size = xg_b32(p + 8), e = xg_b32(p + 12); if (at < 24 || at > n) return -1;
    h->big = 1; h->codec = e == 1 ? "ulaw" : e == 27 ? "alaw" : "pcm"; h->kind = e == 1 ? 2 : e == 27 ? 3 : e == 6 || e == 7 ? 1 : 0; h->bits = e == 27 ? 8 : e < 8 ? bits[e] : 0; h->rate = xg_b32(p + 16); h->ch = xg_b32(p + 20);
    if (!h->bits || !h->ch || h->ch > 65535 || !(h->rate > 0)) return -1;
    h->data = p + at; h->len = size < n - at ? size : n - at; h->frames = h->len / ((uint64_t)h->ch * (h->bits / 8)); return 0;
}

typedef struct { const uint8_t *p; uint64_t n, at; } XfoHigh;        /* the highest bit first; at counts bits */
static uint32_t xfo_high(XfoHigh *b, uint32_t bits) {
    uint64_t v = 0; if (!bits) return 0;
    const uint64_t from = b->at / 8; const uint32_t off = (uint32_t)(b->at % 8);
    for (uint64_t k = 0; k < 5; k++) v = v << 8 | (from + k < b->n ? b->p[from + k] : 0);
    b->at += bits; return (uint32_t)(v >> (40 - off - bits) & (((uint64_t)1 << bits) - 1));
}
static int64_t xfo_highs(XfoHigh *b, uint32_t bits) { if (!bits) return 0; const uint32_t v = xfo_high(b, bits); return (int64_t)v - (v >> (bits - 1) & 1 ? (int64_t)1 << bits : 0); }
static uint64_t xfo_unary(XfoHigh *b) { uint64_t k = 0; while (b->at < 8 * b->n) { if (!(b->at & 7) && !b->p[b->at / 8]) { k += 8; b->at += 8; continue; } const int one = b->p[b->at / 8] >> (7 - b->at % 8) & 1; b->at++; if (one) return k; k++; } return UINT64_MAX; }
static const int xfo_fixed[5][4] = {{0}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
static int xfo_flac_part(XfoHigh *b, uint32_t bits, uint32_t n, int64_t *v) {      /* one channel of one block */
    if (xfo_high(b, 1)) return -1;
    const uint32_t kind = xfo_high(b, 6); uint32_t waste = 0, order = 0; int64_t co[32] = {0}; int shift = 0;
    if (xfo_high(b, 1)) { const uint64_t w = xfo_unary(b); if (w + 1 >= bits) return -1; waste = (uint32_t)w + 1; bits -= waste; }
    if (bits > 32) return -1;
    if (kind == 0) { const int64_t x = xfo_highs(b, bits); for (uint32_t k = 0; k < n; k++) v[k] = x; }
    else if (kind == 1) { for (uint32_t k = 0; k < n; k++) v[k] = xfo_highs(b, bits); }
    else {
        if (kind >= 8 && kind <= 12) { order = kind - 8; for (uint32_t k = 0; k < order; k++) co[k] = xfo_fixed[order][k]; }
        else if (kind >= 32) order = kind - 31;
        else return -1;
        if (order > n) return -1;
        for (uint32_t k = 0; k < order; k++) v[k] = xfo_highs(b, bits);
        if (kind >= 32) { const uint32_t fine = xfo_high(b, 4) + 1; if (fine == 16) return -1; shift = (int)xfo_highs(b, 5); if (shift < 0) return -1; for (uint32_t k = 0; k < order; k++) co[k] = xfo_highs(b, fine); }
        const uint32_t way = xfo_high(b, 2), wide = way ? 5 : 4, parts = xfo_high(b, 4); uint32_t k = order; if (way > 1 || n >> parts << parts != n || n >> parts < order) return -1;
        for (uint32_t q = 0; q < 1u << parts; q++) {
            const uint32_t rice = xfo_high(b, wide), to = (q + 1) * (n >> parts);
            if (rice == (way ? 31u : 15u)) { const uint32_t raw = xfo_high(b, 5); for (; k < to; k++) v[k] = xfo_highs(b, raw); continue; }
            for (; k < to; k++) { const uint64_t top = xfo_unary(b); if (top > (uint64_t)1 << 32) return -1; const uint64_t u = top << rice | xfo_high(b, rice); v[k] = (int64_t)(u >> 1) ^ -(int64_t)(u & 1); }
        }
        for (k = order; k < n; k++) { int64_t s = 0; for (uint32_t i = 0; i < order; i++) s += co[i] * v[k - 1 - i]; v[k] += s >> shift; if (v[k] > (int64_t)1 << 33 || v[k] < -((int64_t)1 << 33)) return -1; }
    }
    if (waste) for (uint32_t k = 0; k < n; k++) v[k] *= (int64_t)1 << waste;
    return 0;
}
static uint8_t xfo_crc8(const uint8_t *p, uint64_t n) { uint32_t c = 0; for (uint64_t k = 0; k < n; k++) { c ^= p[k]; for (int i = 0; i < 8; i++) c = c & 128 ? (c << 1 ^ 7) & 255 : c << 1; } return (uint8_t)c; }
static uint16_t xfo_crc16(const uint8_t *p, uint64_t n) { uint32_t c = 0; for (uint64_t k = 0; k < n; k++) { c ^= (uint32_t)p[k] << 8; for (int i = 0; i < 8; i++) c = c & 32768 ? (c << 1 ^ 0x8005) & 65535 : c << 1; } return (uint16_t)c; }
static int xfo_flac(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XSnd *o) {
    static const uint8_t deep[8] = {0, 8, 12, 0, 16, 20, 24, 32}; const XSnd as = {.file = 1}; uint64_t at = 4, done = 0, cap; uint32_t most;
    for (int last = 0; !last;) { if (n - at < 4) return -1; last = p[at] >> 7; const uint64_t len = xg_b32(p + at) & 0xFFFFFF; if (len > n - at - 4) return -1; at += 4 + len; if (at >= n && !last) return -1; }
    const uint32_t ch = f->channels, all = f->bits; most = xg_b16(p + 10); if (!most || !ch || all < 4) return -1;
    cap = f->frames; if (cap > (n - at) / 8 * 65536 + 65536) return -1;
    if (!cap) cap = 65536;                                           /* the length may be missing: the room grows with the blocks */
    if (xg_wave(c, cap, ch, &as, o)) return -2;
    int64_t *v = (int64_t *)xm_get(c->mem, 65536 * 8 * (uint64_t)ch); if (!v) { x_big(c); return -2; }
    const double scale = ldexp(1, 1 - (int)all);
    while (at < n && n - at >= 6 && (!f->frames || done < f->frames)) {
        if (p[at] != 0xFF || (p[at + 1] & 0xFE) != 0xF8) { at++; continue; }
        XfoHigh b = {p + at, n - at, 16}; const uint32_t bs = xfo_high(&b, 4), rs = xfo_high(&b, 4), cs = xfo_high(&b, 4), ds = xfo_high(&b, 3), zero = xfo_high(&b, 1); uint32_t m, lead = xfo_high(&b, 8);
        for (uint32_t bit = 64; lead >= 192 && lead & bit; bit >>= 1) (void)xfo_high(&b, 8);      /* the number of the block, written as in UTF-8 */
        m = bs == 0 ? 0 : bs == 1 ? 192 : bs < 6 ? 576u << (bs - 2) : bs == 6 ? xfo_high(&b, 8) + 1 : bs == 7 ? xfo_high(&b, 16) + 1 : 256u << (bs - 8);
        if (rs == 12) (void)xfo_high(&b, 8); else if (rs == 13 || rs == 14) (void)xfo_high(&b, 16);
        const uint64_t head = b.at / 8; const uint32_t bits = ds ? deep[ds] : all, sub = cs < 8 ? cs + 1 : 2;
        if (!m || m > 65536 || rs == 15 || zero || cs > 10 || sub != ch || !bits || head >= b.n || xfo_crc8(p + at, head) != xfo_high(&b, 8)) { at++; continue; }      /* no block begins here */
        int bad = 0; for (uint32_t q = 0; q < sub && !bad; q++) bad = xfo_flac_part(&b, bits + ((cs == 8 && q == 1) || (cs == 9 && q == 0) || (cs == 10 && q == 1)), m, v + (uint64_t)q * 65536);
        if (bad || b.at > 8 * b.n) return done ? 0 : -1;             /* cut off or damaged: what there is */
        if (done + m > o->n) {
            if (f->frames) m = (uint32_t)(o->n - done);
            else { XSnd w = {0}; if (xg_wave(c, 2 * o->n + m, ch, o, &w)) return -2; memcpy(w.v, o->v, (size_t)(done * ch) * 8); *o = w; }
        }
        for (uint32_t k = 0; k < m; k++) {
            int64_t x = v[k], y = sub > 1 ? v[65536 + k] : 0;
            if (cs == 8) y = x - y; else if (cs == 9) x += y; else if (cs == 10) { const int64_t mid = x * 2 + (y & 1); x = (mid + y) >> 1; y = (mid - y) >> 1; }
            for (uint32_t q = 0; q < ch; q++) o->v[(done + k) * ch + q] = (double)(q == 0 ? x : q == 1 ? y : v[(uint64_t)q * 65536 + k]) * scale;
        }
        done += m; at += (b.at + 7) / 8 + 2;
    }
    o->n = done; o->rate = f->rate; return done ? 0 : -1;
}
/* the highest bit first, for FLAC */
static void xfo_tell(XfoOut *w, uint64_t v, int bits) {
    while (bits > 0) {
        const int k = bits > 8 ? 8 : bits; bits -= k; w->acc = w->acc << k | (v >> bits & ((1u << k) - 1)); w->have += k;
        if (w->have < 8) continue;
        if (w->n == w->cap) { const uint64_t cap = w->cap * 2 + 4096; uint8_t *q = (uint8_t *)realloc(w->p, (size_t)cap); if (!q) { w->bad = 1; w->have = 0; return; } w->p = q; w->cap = cap; }
        w->p[w->n++] = (uint8_t)(w->acc >> (w->have - 8)); w->have -= 8; w->acc &= 255;
    }
}
static void xfo_flac_say(XfoOut *w, const int64_t *v, uint32_t n, int bits, int64_t *e) {      /* one channel: the best fixed predictor, Rice codes in parts */
    uint32_t order = 0, same = 1; uint64_t least = UINT64_MAX; for (uint32_t k = 1; k < n && same; k++) same = v[k] == v[0];
    if (same) { xfo_tell(w, 0, 8); xfo_tell(w, (uint64_t)v[0], bits); return; }
    for (uint32_t q = 0; q < 5 && q < n; q++) { uint64_t s = 0; for (uint32_t k = q; k < n; k++) { int64_t x = v[k]; for (uint32_t i = 0; i < q; i++) x -= xfo_fixed[q][i] * v[k - 1 - i]; s += (uint64_t)(x < 0 ? -x : x); } if (s < least) { least = s; order = q; } }
    for (uint32_t k = order; k < n; k++) { int64_t x = v[k]; for (uint32_t i = 0; i < order; i++) x -= xfo_fixed[order][i] * v[k - 1 - i]; e[k] = x >= 0 ? 2 * x : -2 * x - 1; }
    uint32_t parts = 0, bestp = 0; uint64_t best = UINT64_MAX; uint8_t rice[64], keep[64] = {0};
    for (; parts < 7 && n >> parts << parts == n && n >> parts > order + 15; parts++) {
        uint64_t all = 0; uint32_t k = order;
        for (uint32_t q = 0; q < 1u << parts; q++) {
            const uint32_t from = k, to = (q + 1) * (n >> parts); uint64_t s = 0, cost = UINT64_MAX; for (; k < to; k++) s += (uint64_t)e[k];
            const uint32_t m = to - from; int r = 0; while (r < 29 && (uint64_t)m << (r + 1) <= s) r++;
            for (int t = r > 0 ? r - 1 : 0; t <= r + 1; t++) { uint64_t z = 5 + (uint64_t)m * (uint64_t)(t + 1); for (uint32_t i = from; i < to; i++) z += (uint64_t)e[i] >> t; if (z < cost) { cost = z; rice[q] = (uint8_t)t; } }
            all += cost;
        }
        if (all < best) { best = all; bestp = parts; memcpy(keep, rice, sizeof keep); }
        if (parts == 6) break;
    }
    if (best >= (uint64_t)n * (uint64_t)bits) { xfo_tell(w, 2, 8); for (uint32_t k = 0; k < n; k++) xfo_tell(w, (uint64_t)v[k], bits); return; }      /* also for blocks that are too short */
    xfo_tell(w, (8 + order) << 1, 8); for (uint32_t k = 0; k < order; k++) xfo_tell(w, (uint64_t)v[k], bits);
    xfo_tell(w, 1, 2); xfo_tell(w, bestp, 4); uint32_t k = order;
    for (uint32_t q = 0; q < 1u << bestp; q++) {
        const uint32_t r = keep[q]; xfo_tell(w, r, 5);
        for (; k < (q + 1) * (n >> bestp); k++) { uint64_t top = (uint64_t)e[k] >> r; for (; top >= 32; top -= 32) xfo_tell(w, 0, 32); xfo_tell(w, 1, (int)top + 1); xfo_tell(w, (uint64_t)e[k] & (((uint64_t)1 << r) - 1), (int)r); }
    }
}
static int xfo_flac_out(XCtx *c, const XSnd *s, int bits, XVal *o) {
    enum { EACH = 4096 }; const uint32_t ch = s->ch, rate = (uint32_t)nearbyint(s->rate); XfoOut w = {0}; WJBuf b = {0}; const double top = ldexp(1, bits - 1);
    if (ch > 8 || rate > 655350 || s->n >> 36) return x_no(c, VU_E_LIMIT, "a FLAC file has at most 8 channels and 655350 samples in a second");
    int64_t *v = (int64_t *)xm_get(c->mem, (uint64_t)EACH * 8 * (ch + 2)), *side = v + (uint64_t)EACH * ch, *e = side + EACH; if (!v) return x_big(c);
    wjb_put(&b, "fLaC\x80\0\0\x22", 8); xfo_put(&b, EACH, 2, 1); xfo_put(&b, EACH, 2, 1); xfo_put(&b, 0, 6, 1); xfo_put(&b, (uint64_t)rate << 44 | (uint64_t)(ch - 1) << 41 | (uint64_t)(bits - 1) << 36 | s->n, 8, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, 0, 8, 1);      /* no checksum of the whole: 0 means so */
    for (uint64_t at = 0, no = 0; at < s->n; at += EACH, no++) {
        const uint32_t m = s->n - at < EACH ? (uint32_t)(s->n - at) : EACH; const uint64_t from = w.n; uint64_t lr = 0, ls = 0; int joint = 0;
        for (uint32_t q = 0; q < ch; q++) for (uint32_t k = 0; k < m; k++) { const double x = nearbyint(s->v[(at + k) * ch + q] * top); v[(uint64_t)q * EACH + k] = (int64_t)(x < -top ? -top : x > top - 1 ? top - 1 : x); }
        if (ch == 2) { for (uint32_t k = 0; k < m; k++) { side[k] = v[k] - v[EACH + k]; if (k) { lr += (uint64_t)llabs(v[EACH + k] - v[EACH + k - 1]); ls += (uint64_t)llabs(side[k] - side[k - 1]); } } joint = ls < lr; }
        xfo_tell(&w, 0xFFF8, 16); xfo_tell(&w, 7, 4); xfo_tell(&w, 0, 4); xfo_tell(&w, joint ? 8 : ch - 1, 4); xfo_tell(&w, 0, 4);
        if (no < 128) xfo_tell(&w, no, 8);
        else { int more = 1; while (no >> (6 * more + 6 - more)) more++; xfo_tell(&w, (0xFF00u >> (more + 1) & 255) | no >> 6 * more, 8); for (int k = more; k-- > 0;) xfo_tell(&w, 128 | (no >> 6 * k & 63), 8); }
        xfo_tell(&w, m - 1, 16); if (w.bad) break;
        xfo_tell(&w, xfo_crc8(w.p + from, w.n - from), 8);
        for (uint32_t q = 0; q < ch; q++) xfo_flac_say(&w, joint && q == 1 ? side : v + (uint64_t)q * EACH, m, bits + (joint && q == 1), e);
        if (w.have) xfo_tell(&w, 0, 8 - w.have);
        if (w.bad) break;
        xfo_tell(&w, xfo_crc16(w.p + from, w.n - from), 16);
    }
    if (w.bad) { free(w.p); free(b.p); return x_big(c); }
    wjb_put(&b, w.p, w.n); free(w.p); return xv_buf(c, XV_BYTES, &b, o);
}
static int xfo_big_out(XCtx *c, const XSnd *s, int bits, int aiff, XVal *o) {      /* AIFF, AU */
    const uint32_t w = (uint32_t)bits / 8, rate = (uint32_t)nearbyint(s->rate); const uint64_t len = s->n * s->ch * w; WJBuf b = {0}; const double top = ldexp(1, bits - 1);
    if (len > 0xFFFFF000u || s->ch > 65535) return x_no(c, VU_E_LIMIT, "the sound is too long for a file");
    if (aiff) {
        const int e = rate ? 31 - __builtin_clz(rate) : 0;
        wjb_put(&b, "FORM", 4); xfo_put(&b, 46 + len + (len & 1), 4, 1); wjb_put(&b, "AIFFCOMM", 8); xfo_put(&b, 18, 4, 1); xfo_put(&b, s->ch, 2, 1); xfo_put(&b, s->n, 4, 1); xfo_put(&b, (uint64_t)bits, 2, 1);
        xfo_put(&b, (uint64_t)(16383 + e), 2, 1); xfo_put(&b, (uint64_t)rate << (63 - e), 8, 1); wjb_put(&b, "SSND", 4); xfo_put(&b, len + 8, 4, 1); xfo_put(&b, 0, 8, 1);
    } else { wjb_put(&b, ".snd", 4); xfo_put(&b, 24, 4, 1); xfo_put(&b, len, 4, 1); xfo_put(&b, (uint64_t)(bits == 8 ? 2 : bits / 8 + 1), 4, 1); xfo_put(&b, rate, 4, 1); xfo_put(&b, s->ch, 4, 1); }
    uint8_t *r = (uint8_t *)malloc((size_t)len + 1), *q = r; if (!r) { free(b.p); return x_big(c); }
    for (uint64_t k = 0; k < s->n * s->ch; k++) { double x = nearbyint(s->v[k] * top); x = x < -top ? -top : x > top - 1 ? top - 1 : x; const uint64_t u = (uint64_t)(int64_t)x; for (uint32_t i = w; i-- > 0;) *q++ = (uint8_t)(u >> 8 * i); }
    wjb_put(&b, r, len); if (aiff && len & 1) xfo_put(&b, 0, 1, 1);
    free(r); return xv_buf(c, XV_BYTES, &b, o);
}

/* ---------------------------------------------------------------- what media.c asks */

/* TGA files of the first version say nowhere what they are: every number of the header has to make sense, and what is not packed has to be as long as it says */
static int xfo_old_tga(const uint8_t *p, uint64_t n, XgInfo *f) {
    if (n < 19 || p[1] > 1 || p[2] & 0xF4 || !(p[2] & 3) || p[17] & 0xC0 || (p[17] & 15) > 8) return -1;
    const uint32_t kind = p[2] & 3, w = xg_l16(p + 12), h = xg_l16(p + 14), npal = p[1] ? xg_l16(p + 5) : 0, by = p[16] / 8u; if (!w || !h || (p[1] ? p[7] != 24 && p[7] != 32 : xg_l16(p + 3) || xg_l16(p + 5) || p[7])) return -1;
    if (kind == 2 ? p[16] != 24 && p[16] != 32 : p[16] != 8 || (kind == 1) != p[1]) return -1;
    const uint64_t at = 18 + (uint64_t)p[0] + (uint64_t)npal * (p[7] / 8u), all = (uint64_t)w * h * by; if (at >= n || (p[2] & 8 ? (n - at) * 128 / (by + 1u) < (uint64_t)w * h : n - at < all)) return -1;
    memset(f, 0, sizeof *f); f->format = "tga"; f->codec = p[2] & 8 ? "rle" : "raw"; f->kind = XG_IMAGE; f->w = w; f->h = h; f->bits = 8; f->ch = kind == 3 ? 1 : kind == 1 ? p[7] / 8u : by; f->bytes = n; return 0;
}
/* 0: known. -1: none of these */
static int xfo_info(const uint8_t *p, uint64_t n, XgInfo *o) {
    XfoPcm h;
    if (xg_is(p, n, 0, "qoif") && n >= 22) { o->format = o->codec = "qoi"; o->kind = XG_IMAGE; o->w = xg_b32(p + 4); o->h = xg_b32(p + 8); o->ch = p[12] == 4 ? 4 : 3; o->bits = 8; return 0; }
    if (xg_is(p, n, 0, "FORM") && (xg_is(p, n, 8, "AIFF") || xg_is(p, n, 8, "AIFC"))) { if (xfo_aiff_head(p, n, &h)) return -1; o->format = "aiff"; o->codec = h.codec; o->kind = XG_SOUND; o->rate = h.rate; o->channels = h.ch; o->bits = h.bits; o->frames = h.frames; o->seconds = (double)h.frames / h.rate; return 0; }
    if (xg_is(p, n, 0, ".snd") && n >= 24) { if (xfo_au_head(p, n, &h)) return -1; o->format = "au"; o->codec = h.codec; o->kind = XG_SOUND; o->rate = h.rate; o->channels = h.ch; o->bits = h.bits; o->frames = h.frames; o->seconds = (double)h.frames / h.rate; return 0; }
    if (n >= 44 && !memcmp(p + n - 18, "TRUEVISION-XFILE.", 17)) { o->format = "tga"; o->codec = p[2] & 8 ? "rle" : "raw"; o->kind = XG_IMAGE; o->w = xg_l16(p + 12); o->h = xg_l16(p + 14); o->bits = 8; o->ch = (p[2] & 7) == 3 ? 1 : (p[2] & 7) == 1 ? p[7] == 32 ? 4 : 3 : p[16] == 32 ? 4 : 3; return 0; }
    return xfo_old_tga(p, n, o);
}
/* the streams of an AVI file */
static void xfo_avi_info(const uint8_t *p, uint64_t n, XgInfo *o) {
    uint64_t at = 12, b, len; const uint8_t *name; int kind = 0;
    for (uint64_t was = at; xfo_chunk(p, n, &at, &name, &b, &len); was = at) {
        if (!memcmp(name, "LIST", 4) && len >= 4) {
            if (!memcmp(p + b, "movi", 4)) return;
            at = was + 12; continue;
        }
        if (!memcmp(name, "strh", 4) && len >= 28) {
            kind = !memcmp(p + b, "vids", 4) ? 1 : !memcmp(p + b, "auds", 4) ? 2 : 0;
            if (kind == 1 && xg_l32(p + b + 20)) o->fps = (double)xg_l32(p + b + 24) / xg_l32(p + b + 20);
        }
        if (!memcmp(name, "strf", 4) && kind == 1 && len >= 20) o->codec = xg_is(p, n, b + 16, "MJPG") || xg_is(p, n, b + 16, "mjpg") ? "mjpeg" : xg_is(p, n, b + 16, "H264") || xg_is(p, n, b + 16, "h264") ? "h264" : xg_is(p, n, b + 16, "XVID") || xg_is(p, n, b + 16, "DX50") ? "mpeg4" : "other";
        if (!memcmp(name, "strf", 4) && kind == 2 && len >= 16 && !o->sound) { const uint32_t t = xg_l16(p + b); o->sound = t == 1 || t == 3 ? "pcm" : t == 6 ? "alaw" : t == 7 ? "ulaw" : t == 0x55 ? "mp3" : t == 0xFF ? "aac" : t == 0x2000 ? "ac3" : "other"; o->channels = xg_l16(p + b + 2); o->rate = xg_l32(p + b + 4); }
    }
}
/* a moving WebP file: how many pictures, how fast */
static void xfo_webp_film(const uint8_t *p, uint64_t n, XgInfo *o) {
    uint64_t at = 12, b, len, ms = 0, many = 0; const uint8_t *name;
    while (xfo_chunk(p, n, &at, &name, &b, &len)) if (!memcmp(name, "ANMF", 4) && len >= 16) { many++; ms += xg_l16(p + b + 12) | (uint32_t)p[b + 14] << 16; }
    if (!many) return;
    o->kind = XG_VIDEO; o->frames = many; o->seconds = (double)ms / 1000; if (ms) o->fps = (double)many * 1000 / (double)ms;
}
/* the kinds of pictures that media.c does not read itself. -3: not read here either */
static int xfo_picture(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XGim *o) {
    const char *t = f->format;
    if (!strcmp(t, "avi")) return xfo_avi(c, p, n, f, o);
    if (!strcmp(t, "heic") || !strcmp(t, "avif")) return xad_picture(c, p, n, f, o);      /* no decoder for them is part of Vcol */
    if (!f->w || !f->h) return -1;
    if (f->codec && !strcmp(f->codec, "sensor")) return xk_raw(c, p, n, o);
    return !strcmp(t, "tiff") ? xfo_tiff(c, p, n, o) : !strcmp(t, "webp") ? xfo_webp(c, p, n, f, o) : !strcmp(t, "qoi") ? xfo_qoi(c, p, n, f, o) : !strcmp(t, "tga") ? xfo_tga(c, p, n, f, o) : f->kind == XG_VIDEO ? xk_film(c, p, n, f, 0, INT64_MAX, 1, o) : -3;
}
/* and of sounds. As xfo_picture: -1 damaged, -2 said already, -3 not read here */
static int xk_sound(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XSnd *o);      /* codecs/entry.c */
static int xfo_sound(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *f, XSnd *o) {
    const XSnd as = {.file = 1}; XfoPcm h = {0}; const char *t = f->format;
    if (!strcmp(t, "flac")) return xfo_flac(c, p, n, f, o);
    if (!strcmp(t, "aiff") || !strcmp(t, "au")) {
        if (t[1] == 'i' ? xfo_aiff_head(p, n, &h) : xfo_au_head(p, n, &h)) return -1;
        if (!h.frames) return -1;
        if (xg_wave(c, h.frames, h.ch, &as, o)) return -2;
        o->rate = h.rate; xfo_samples(h.data, h.frames * h.ch, h.bits, h.kind, h.big, o->v); return 0;
    }
    if (!strcmp(t, "avi")) {                                         /* the first plain sound of the film */
        uint64_t at = 12, b, len, all = 0; const uint8_t *name; uint32_t kind = 0, ch = 0, rate = 0, bits = 0; int sound = 0;
        for (uint64_t was = at; xfo_chunk(p, n, &at, &name, &b, &len); was = at) {
            if (!memcmp(name, "LIST", 4) && len >= 4) { if (!memcmp(p + b, "movi", 4)) break; at = was + 12; continue; }
            if (!memcmp(name, "strh", 4) && len >= 4) sound = !memcmp(p + b, "auds", 4);
            if (!memcmp(name, "strf", 4) && sound && !ch && len >= 16) { kind = xg_l16(p + b); ch = xg_l16(p + b + 2); rate = xg_l32(p + b + 4); bits = xg_l16(p + b + 14); }
        }
        if (!ch) { x_no(c, VU_E_DATA, "this film has no sound"); return -2; }
        if (!rate || !((kind == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || ((kind == 6 || kind == 7) && bits == 8) || (kind == 3 && bits == 32))) return xk_sound(c, p, n, f, o);
        for (at = 12; xfo_avi_next(p, n, &at, 'w', &b, &len);) all += len;
        const uint32_t w = bits / 8; all /= (uint64_t)w * ch; if (!all) return -1;
        if (xg_wave(c, all, ch, &as, o)) return -2;
        uint64_t done = 0; for (at = 12; done < all * ch && xfo_avi_next(p, n, &at, 'w', &b, &len);) { uint64_t m = len / w; if (m > all * ch - done) m = all * ch - done; xfo_samples(p + b, m, bits, kind == 3 ? 1 : kind == 7 ? 2 : kind == 6 ? 3 : 0, 0, o->v + done); if (kind == 1 && bits == 8) for (uint64_t k = 0; k < m; k++) o->v[done + k] = (p[b + k] - 128) / 128.0; done += m; }
        o->rate = rate; return 0;
    }
    return xk_sound(c, p, n, f, o);
}
/* media_convert into the kinds of this file. q: its name; with: quality, colours or bits. 1: none of them */
static int xfo_write(XCtx *c, const XVal *a, uint32_t n, const char *q, XVal *o) {
    static const char *const kinds[] = {"jpeg", "jpg", "gif", "webp", "tiff", "tif", "qoi", "tga", "avi", "flac", "aiff", "aif", "au"}; int k = 0; XGim g = {0}; XSnd s = {0}; int64_t with = 0;
    while (k < 13 && strcmp(q, kinds[k])) k++;
    if (k == 13) return 1;
    if (k >= 9) {
        if (xea_whole(c, a, n, 2, 16, 8, 32, &with) || xg_sound(c, a, 1, &s)) return -1;
        if (with % 8 || (k == 9 && (with == 8 || with == 32))) return x_no(c, VU_E_DATA, k == 9 ? "a FLAC file is written with 16 or 24 bits" : "a sound has 8, 16, 24 or 32 bits");
        return k == 9 ? xfo_flac_out(c, &s, (int)with, o) : xfo_big_out(c, &s, (int)with, k < 12, o);
    }
    if (k < 2 || k == 8) { if (xea_whole(c, a, n, 2, 85, 1, 100, &with)) return -1; }
    else if (k == 2 && xea_whole(c, a, n, 2, 256, 2, 256, &with)) return -1;
    if (xg_picture(c, a, &g)) return -1;
    if (k == 8) {                                                    /* a film keeps its sound */
        XgInfo f; const int sound = a->t == XV_BYTES && !xg_info(a->v.p, a->n, &f) && !strcmp(f.format, "avi") && f.sound && !xg_sound(c, a, 1, &s);
        if (!sound) c->code = 0;
        return xfo_avi_out(c, &g, sound ? &s : NULL, (int)with, o);
    }
    if (g.frames > 1 && (k < 2 || k == 6 || k == 7)) return x_no(c, VU_E_DATA, "such a file holds one picture; a film can be apng, gif, webp, tiff or avi");
    if (k < 2) { WJBuf b = {0}; if (g.w > 65535 || g.h > 65535) return x_no(c, VU_E_LIMIT, "a JPEG picture has at most 65535 places in a line"); if (xfo_jpeg_one(&g, 0, (int)with, &b)) { free(b.p); return x_big(c); } return xv_buf(c, XV_BYTES, &b, o); }
    return k == 2 ? xfo_gif_out(c, &g, (int)with, o) : k == 3 ? xfo_webp_out(c, &g, o) : k < 6 ? xfo_tiff_out(c, &g, o) : k == 6 ? xfo_qoi_out(c, &g, o) : xfo_tga_out(c, &g, o);
}
#endif
