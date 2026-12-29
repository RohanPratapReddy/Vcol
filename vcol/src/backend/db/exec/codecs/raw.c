/* codecs/raw.c - what the sensor of a camera saw: DNG, CR2, and NEF, ARW and others built like TIFF when their numbers are plain or packed as JPEG without loss.
 * Own code after the TIFF, DNG and JPEG (lossless) papers. The packings of Nikon and Sony are not read: no paper describes them.
 * This product includes DNG technology under license by Adobe Systems Incorporated. */

enum { XKR_DNG = 1, XKR_CR2, XKR_NEF, XKR_ARW, XKR_ANY };
typedef struct {
    const uint8_t *p, *np; uint64_t n, nn, ifd, root, note, at, len; int big, nbig, kind;       /* ifd: where the picture stands; note: the notes of the maker, inside np */
    uint32_t w, h, bits, pack, photo, spp, x, y, cw, ch; uint8_t cfa[4];                        /* x y cw ch: what is given out */
    double black[4], white, wb[3], lift, m[9]; int own;                                         /* own: the file has a colour matrix */
} XkRaw;

/* ---------------------------------------------------------------- bits and trees of codes */
typedef struct { const uint8_t *p, *e; uint64_t v; int have, stuffed; } XkrBits;                /* stuffed: a zero follows every 0xFF, as in JPEG */
typedef struct { uint16_t of[65536]; } XkrTree;                      /* for the next 16 bits: length << 8 | value, 0: no code */
static uint32_t xkr_peek(XkrBits *b, int k) {
    while (b->have <= 48) {
        uint32_t t = 0;
        if (b->p < b->e) { t = *b->p; if (b->stuffed && t == 255) { if (b->p + 1 < b->e && !b->p[1]) b->p += 2; else t = 0; } else b->p++; }
        b->v = b->v << 8 | t; b->have += 8;
    }
    return k ? (uint32_t)(b->v >> (b->have - k)) & ((1u << k) - 1) : 0;
}
static uint32_t xkr_get(XkrBits *b, int k) { const uint32_t v = xkr_peek(b, k); b->have -= k; return v; }
static int xkr_grow(XkrTree *t, const uint8_t *many, const uint8_t *val, uint32_t nval) {       /* many: codes of 1 .. 16 bits */
    uint32_t at = 0, k = 0; memset(t, 0, sizeof *t);
    for (uint32_t l = 1; l <= 16; l++) for (uint32_t i = 0; i < many[l - 1]; i++) { const uint32_t span = 1u << (16 - l); if (k >= nval || at + span > 65536) return -1; for (uint32_t j = 0; j < span; j++) t->of[at + j] = (uint16_t)(l << 8 | val[k]); at += span; k++; }
    return 0;
}
static int xkr_code(XkrBits *b, const XkrTree *t) { const uint32_t v = t->of[xkr_peek(b, 16)]; if (!v) return -1; b->have -= (int)(v >> 8); return (int)(v & 255); }

/* ---------------------------------------------------------------- JPEG without loss */
typedef struct { uint32_t w, h, ch, bits, turn; uint64_t body; int guess, less; uint8_t use[4]; } XkrHead;
static int xkr_head(const uint8_t *p, uint64_t n, XkrHead *h, XkrTree *t, int *has) {           /* t may be NULL: only the sizes */
    uint64_t at = 2; uint8_t name[4] = {0}; memset(h, 0, sizeof *h); if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return -1;
    while (n - at >= 4) {
        if (p[at] != 0xFF) return -1;
        if (p[at + 1] == 0xFF) { at++; continue; }
        const int m = p[at + 1]; const uint32_t len = xg_b16(p + at + 2); const uint8_t *b = p + at + 4; if (len < 2 || len > n - at - 2) return -1;
        const uint32_t k = len - 2;
        if (m == 0xC3) {
            if (k < 6 || b[5] < 1 || b[5] > 4 || k < 6 + 3u * b[5]) return -1;
            h->bits = b[0]; h->h = xg_b16(b + 1); h->w = xg_b16(b + 3); h->ch = b[5]; for (uint32_t i = 0; i < h->ch; i++) { name[i] = b[6 + 3 * i]; if (b[7 + 3 * i] != 0x11) return -3; }
            if (h->bits < 2 || h->bits > 16 || !h->w || !h->h) return -1;
        } else if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) return -3;
        else if (m == 0xC4 && t) {
            for (uint32_t i = 0; i < k;) { if (k - i < 17) return -1; uint32_t all = 0; for (int j = 1; j <= 16; j++) all += b[i + (uint32_t)j]; if (all > k - i - 17 || (b[i] & 15) > 3) return -1; const int id = b[i] & 15; if (xkr_grow(&t[id], b + i + 1, b + i + 17, all)) return -1; *has |= 1 << id; i += 17 + all; }
        } else if (m == 0xDD && k >= 2) h->turn = xg_b16(b);
        else if (m == 0xDA) {
            if (!h->ch || k < 1 || b[0] != h->ch || k < 4 + 2u * h->ch) return -1;
            for (uint32_t i = 0; i < h->ch; i++) for (uint32_t j = 0; j < h->ch; j++) if (name[j] == b[1 + 2 * i]) h->use[j] = b[2 + 2 * i] >> 4 & 3;
            h->guess = b[1 + 2 * h->ch]; h->less = b[3 + 2 * h->ch] & 15; h->body = at + 2 + len; return h->guess < 1 || h->guess > 7 || (uint32_t)h->less >= h->bits ? -1 : 0;
        }
        at += 2 + len;
    }
    return -1;
}
/* -> h->w * h->ch numbers in every line, free(). *rc: -1 damaged, -2 no memory, -3 not read here */
static uint16_t *xkr_plain(const uint8_t *p, uint64_t n, XkrHead *h, int *rc) {
    XkrTree *t = (XkrTree *)malloc(4 * sizeof *t); int has = 0; if (!t) { *rc = -2; return NULL; }
    *rc = xkr_head(p, n, h, t, &has); const uint64_t line = (uint64_t)h->w * h->ch, all = line * h->h;
    for (uint32_t k = 0; k < h->ch && !*rc; k++) if (!(has >> h->use[k] & 1)) *rc = -1;
    if (!*rc && (all > XG_MOST || all > 8 * n)) *rc = -1;
    if (!*rc && h->turn % h->w) *rc = -3;
    uint16_t *o = *rc ? NULL : (uint16_t *)calloc((size_t)all, 2); if (!o) { if (!*rc) *rc = -2; free(t); return NULL; }
    XkrBits b = {p + h->body, p + n, 0, 0, 1}; const uint32_t rows = h->turn / h->w; const int first = 1 << (h->bits - (uint32_t)h->less - 1); const uint32_t ch = h->ch;
    for (uint32_t y = 0; y < h->h; y++) {
        uint16_t *d = o + line * y; const uint16_t *u = d - (y ? line : 0); const int fresh = !y || (rows && y % rows == 0);
        if (y && fresh) {                                            /* the bits begin again behind a mark */
            b.v = 0; b.have = 0; while (b.p + 1 < b.e && !(b.p[0] == 0xFF && b.p[1] >= 0xD0 && b.p[1] <= 0xD7)) b.p++;
            if (b.p + 1 < b.e) b.p += 2;
        }
        for (uint64_t x = 0; x < line; x++) {
            const int s = xkr_code(&b, &t[h->use[x % ch]]); int e = 0, g; if (s < 0 || s > 16) { free(o); free(t); *rc = -1; return NULL; }
            if (s == 16) e = 32768; else if (s) { e = (int)xkr_get(&b, s); if (!(e >> (s - 1))) e -= (1 << s) - 1; }
            if (x < ch) g = fresh ? first : u[x];
            else if (fresh) g = d[x - ch];
            else { const int l = d[x - ch], a = u[x], c = u[x - ch]; switch (h->guess) { case 1: g = l; break; case 2: g = a; break; case 3: g = c; break; case 4: g = l + a - c; break; case 5: g = l + ((a - c) >> 1); break; case 6: g = a + ((l - c) >> 1); break; default: g = (l + a) >> 1; break; } }
            d[x] = (uint16_t)(g + e);
        }
    }
    if (h->less) for (uint64_t k = 0; k < all; k++) o[k] = (uint16_t)(o[k] << h->less);
    free(t); return o;
}

/* ---------------------------------------------------------------- what the file says */
static uint32_t xkr_tag(const XkRaw *r, uint32_t tag, uint32_t other) { return xfo_first(r->p, r->n, r->big, r->ifd, tag, other); }
static uint32_t xkr_list(const XkRaw *r, uint64_t ifd, uint32_t tag, double *v, uint32_t most) {        /* -> how many */
    uint32_t type = 0, m = 0; const uint8_t *q = xfo_tag(r->p, r->n, r->big, ifd, tag, &type, &m); if (!q) return 0;
    if (m > most) m = most;
    for (uint32_t k = 0; k < m; k++) { v[k] = xta_value(q, type, k, r->big); if (!isfinite(v[k])) return 0; }
    return m;
}
static uint32_t xkr_shorts(const XkRaw *r, uint32_t tag, uint32_t from, double *v, uint32_t most) {      /* the same in the notes of the maker, whole numbers and quotients */
    uint32_t type = 0, m = 0; const uint8_t *q = r->note ? xfo_tag(r->np, r->nn, r->nbig, r->note, tag, &type, &m) : NULL; if (!q || m <= from) return 0;
    if (m - from < most) most = m - from;
    for (uint32_t k = 0; k < most; k++) { v[k] = xta_value(q, type, from + k, r->nbig); if (!isfinite(v[k])) return 0; }
    return most;
}
static void xkr_notes(XkRaw *r) {
    const uint32_t photo = xfo_first(r->p, r->n, r->big, r->root, 0x8769, 0); uint32_t type = 0, m = 0; const uint8_t *q = photo ? xfo_tag(r->p, r->n, r->big, photo, 0x927C, &type, &m) : NULL; if (!q) return;
    if (r->kind == XKR_NEF && m > 18 && !memcmp(q, "Nikon", 6)) { r->np = q + 10; r->nn = m - 10; r->nbig = r->np[0] == 'M'; r->note = xfo_32(r->np + 4, r->nbig); if (r->note < 8) r->note = 0; }
    if (r->kind == XKR_CR2) { r->np = r->p; r->nn = r->n; r->nbig = r->big; r->note = (uint64_t)(q - r->p); }
}
/* 0: this is a file with the numbers of a sensor; -1: it is none */
static int xkr_find(const uint8_t *p, uint64_t n, XkRaw *r) {
    memset(r, 0, sizeof *r); r->p = p; r->n = n; if (n < 16 || !((p[0] == 'I' && p[1] == 'I') || (p[0] == 'M' && p[1] == 'M'))) return -1;
    r->big = p[0] == 'M'; if (xfo_16(p + 2, r->big) != 42) return -1;
    r->root = xfo_32(p + 4, r->big); uint64_t dir[40]; uint32_t many = 0; double v[8];
    for (uint64_t at = r->root; at && many < 8 && at < n && n - at >= 2;) { dir[many++] = at; const uint64_t next = at + 2 + 12 * (uint64_t)xfo_16(p + at, r->big); if (next > n || n - next < 4) break; const uint64_t to = xfo_32(p + next, r->big); if (to <= at) break; at = to; }
    for (uint32_t k = 0, top = many; k < top; k++) { uint32_t type = 0, m = 0; const uint8_t *q = xfo_tag(p, n, r->big, dir[k], 330, &type, &m); if (q && (type == 4 || type == 13)) for (uint32_t i = 0; i < m && many < 40; i++) dir[many++] = xfo_value(q, type, i, r->big); }
    if (!many) return -1;
    uint32_t type = 0, m = 0; const uint8_t *make = xfo_tag(p, n, r->big, r->root, 271, &type, &m); r->kind = XKR_ANY; r->lift = 1; r->spp = 1;
    if (xfo_first(p, n, r->big, r->root, 50706, 0)) r->kind = XKR_DNG;
    else if (!memcmp(p + 8, "CR", 2) && p[10] == 2) r->kind = XKR_CR2;
    else if (make && m >= 5 && !memcmp(make, "NIKON", 5)) r->kind = XKR_NEF;
    else if (make && m >= 4 && !memcmp(make, "SONY", 4)) r->kind = XKR_ARW;
    if (r->kind == XKR_CR2) {
        XkrHead h; r->ifd = xfo_32(p + 12, r->big); r->at = xkr_tag(r, 273, 0); r->len = xkr_tag(r, 279, 0); if (!r->at || r->at >= n) return -1;
        if (r->len > n - r->at) r->len = n - r->at;
        const int rc = xkr_head(p + r->at, r->len, &h, NULL, NULL); if (rc && rc != -3) return -1;
        r->w = h.w * h.ch; r->h = h.h; r->bits = h.bits; r->pack = rc ? 0 : 7; r->photo = 32803; if (!r->w) { r->w = xkr_tag(r, 256, 0); r->h = xkr_tag(r, 257, 0); }
    } else {
        uint64_t best = 0;
        for (uint32_t k = 0; k < many; k++) {                        /* the largest one that came from the sensor */
            const uint32_t photo = xfo_first(p, n, r->big, dir[k], 262, 0), w = xfo_first(p, n, r->big, dir[k], 256, 0), h = xfo_first(p, n, r->big, dir[k], 257, 0); if ((photo != 32803 && photo != 34892) || (uint64_t)w * h <= best) continue;
            best = (uint64_t)w * h; r->ifd = dir[k]; r->photo = photo; r->w = w; r->h = h;
        }
        if (!best) return -1;
        r->bits = xkr_tag(r, 258, 16); r->pack = xkr_tag(r, 259, 1); r->spp = xkr_tag(r, 277, 1);
    }
    if (!r->w || !r->h || (uint64_t)r->w * r->h > XG_MOST || r->spp < 1 || r->spp > 4 || r->bits < 1 || r->bits > 32) return -1;
    xkr_notes(r); r->cw = r->w; r->ch = r->h; r->white = r->bits < 32 ? (double)((1u << r->bits) - 1) : 65535; for (int k = 0; k < 3; k++) r->wb[k] = 0;
    memcpy(r->cfa, "\0\1\1\2", 4); const uint8_t *q = xfo_tag(p, n, r->big, r->ifd, 33422, &type, &m); if (q && m == 4 && xfo_size[type] == 1) memcpy(r->cfa, q, 4); else if (q && m != 4) r->pack = 0;
    for (int k = 0; k < 4; k++) if (r->cfa[k] > 2) r->pack = 0;      /* other colours than red, green and blue */
    uint32_t x = 0, y = 0;
    if (r->kind == XKR_CR2) {                                        /* the sensor is larger than the picture; the left edge saw no light */
        double z[9]; if (xkr_shorts(r, 0xE0, 0, z, 9) == 9 && z[7] > z[5] && z[8] > z[6] && z[5] >= 0 && z[6] >= 0 && z[7] < r->w && z[8] < r->h) { r->x = (uint32_t)z[5]; r->y = (uint32_t)z[6]; r->cw = (uint32_t)(z[7] - z[5]) + 1; r->ch = (uint32_t)(z[8] - z[6]) + 1; }
    } else if (r->kind == XKR_NEF) {
        if (xkr_shorts(r, 0x0C, 0, v, 2) == 2) { r->wb[0] = v[0]; r->wb[1] = 1; r->wb[2] = v[1]; }
        if (xkr_shorts(r, 0x3D, 0, v, 4) == 4) for (int k = 0; k < 4; k++) r->black[k] = r->bits == 12 ? v[k] / 4 : v[k];
    } else if (r->kind == XKR_ARW) {
        for (int k = 0; k < 4; k++) r->black[k] = r->bits == 12 ? 128 : 512;
        r->white = r->bits == 12 ? 4092 : 16368;
        if (xkr_list(r, r->ifd, 0x7313, v, 4) == 4) { r->wb[0] = v[0]; r->wb[1] = (v[1] + v[2]) / 2; r->wb[2] = v[3]; }
        if (xkr_list(r, r->ifd, 0x7310, v, 4) == 4 && r->bits != 12) for (int k = 0; k < 4; k++) r->black[k] = v[k];
    }
    if (r->kind == XKR_DNG) {
        if (xkr_list(r, r->ifd, 50829, v, 4) == 4 && v[0] >= 0 && v[1] >= 0 && v[2] > v[0] && v[3] > v[1] && v[2] <= r->h && v[3] <= r->w) { y = (uint32_t)v[0]; x = (uint32_t)v[1]; r->ch = (uint32_t)(v[2] - v[0]); r->cw = (uint32_t)(v[3] - v[1]); }
        double dim[2] = {1, 1}, b[64]; const uint32_t two = xkr_list(r, r->ifd, 50713, dim, 2), nb = xkr_list(r, r->ifd, 50714, b, 64); const uint32_t br = two == 2 && dim[0] >= 1 && dim[0] <= 8 ? (uint32_t)dim[0] : 1, bc = two == 2 && dim[1] >= 1 && dim[1] <= 8 ? (uint32_t)dim[1] : 1;
        if (nb >= (uint64_t)br * bc) for (uint32_t k = 0; k < 4; k++) r->black[k] = b[(k / 2 % br * bc + k % 2 % bc) * (nb >= (uint64_t)br * bc * r->spp ? r->spp : 1)];
        if (xkr_list(r, r->ifd, 50717, v, 1)) r->white = v[0];
        if (xkr_list(r, r->root, 50728, v, 3) == 3 && v[0] > 0 && v[1] > 0 && v[2] > 0) for (int k = 0; k < 3; k++) r->wb[k] = 1 / v[k];
        if (xkr_list(r, r->root, 50730, v, 1) && fabs(v[0]) < 8) r->lift = exp2(v[0]);
        if (xkr_list(r, r->root, 50722, r->m, 9) == 9 || xkr_list(r, r->root, 50721, r->m, 9) == 9) r->own = 1;
    }
    if (xkr_list(r, r->ifd, 50719, v, 2) == 2 && xkr_list(r, r->ifd, 50720, v + 2, 2) == 2 && v[0] >= 0 && v[1] >= 0 && v[2] >= 1 && v[3] >= 1 && v[0] + v[2] <= r->cw && v[1] + v[3] <= r->ch) {
        r->x = (uint32_t)v[0]; r->y = (uint32_t)v[1]; r->cw = (uint32_t)v[2]; r->ch = (uint32_t)v[3];
    }
    if (x || y) {                                                    /* the colours are counted from the part with light; from here on from the first place */
        uint8_t was[4]; double b[4]; memcpy(was, r->cfa, 4); memcpy(b, r->black, sizeof b); for (uint32_t k = 0; k < 4; k++) { const uint32_t from = ((k / 2 + y) & 1) * 2 + ((k + x) & 1); r->cfa[k] = was[from]; r->black[k] = b[from]; }
        r->x += x; r->y += y;
    }
    return 0;
}
static int xkr_info(const uint8_t *p, uint64_t n, XgInfo *o) {
    static const char *const name[] = {"", "dng", "cr2", "nef", "arw", "raw"}; XkRaw r; if (xkr_find(p, n, &r)) return -1;
    o->format = name[r.kind]; o->codec = "sensor"; o->kind = XG_IMAGE; o->w = r.cw; o->h = r.ch; o->ch = 3; o->bits = r.bits; return 0;
}

/* ---------------------------------------------------------------- the numbers of the sensor */
static int xkr_numbers(const XkRaw *r, uint16_t *o) {                /* w * h * spp numbers. -1 damaged, -2 no memory, -3 not read here */
    const uint8_t *p = r->p; const uint64_t n = r->n, W = (uint64_t)r->w * r->spp; int rc = 0;
    if (r->kind == XKR_CR2) {
        XkrHead h; if (r->pack != 7) return -3;
        uint16_t *z = xkr_plain(p + r->at, r->len, &h, &rc); if (!z) return rc;
        double s[3] = {0, 0, 0}; const uint32_t cut = xkr_list(r, r->ifd, 50752, s, 3) == 3 ? (uint32_t)s[0] : 0; const uint64_t one = (uint64_t)s[1], last = (uint64_t)s[2], all = W * r->h;
        if (!cut) memcpy(o, z, (size_t)all * 2);
        else if (cut * one + last != W) rc = -1;
        else { uint64_t k = 0; for (uint32_t i = 0; i <= cut; i++) { const uint64_t w = i < cut ? one : last; for (uint32_t y = 0; y < r->h; y++, k += w) memcpy(o + W * y + i * one, z + k, (size_t)w * 2); } }
        free(z); return rc;
    }
    const uint32_t tw0 = xkr_tag(r, 322, 0), th0 = xkr_tag(r, 323, 0); const int tiles = tw0 && th0; const uint32_t tw = tiles ? tw0 : r->w; uint32_t th = tiles ? th0 : xkr_tag(r, 278, r->h); if (!th || (!tiles && th > r->h)) th = r->h;
    uint32_t to = 0, no = 0, tc = 0, nc = 0; const uint8_t *off = xfo_tag(p, n, r->big, r->ifd, tiles ? 324 : 273, &to, &no), *cnt = xfo_tag(p, n, r->big, r->ifd, tiles ? 325 : 279, &tc, &nc); if (!off || !cnt || xkr_tag(r, 284, 1) != 1) return -1;
    const uint32_t across = (r->w + tw - 1) / tw, down = (r->h + th - 1) / th; if (tw > 65536 || th > 65536 || (uint64_t)across * down > no || (uint64_t)across * down > nc) return -1;
    const uint64_t line = (uint64_t)tw * r->spp;
    for (uint32_t k = 0; k < across * down; k++) {
        const uint64_t at = xfo_value(off, to, k, r->big); uint64_t len = xfo_value(cnt, tc, k, r->big); const uint32_t x0 = k % across * tw, y0 = k / across * th, ny = r->h - y0 < th ? r->h - y0 : th; const uint64_t nx = (uint64_t)(r->w - x0 < tw ? r->w - x0 : tw) * r->spp; if (at >= n) return -1;
        if (len > n - at) len = n - at;
        const uint8_t *q = p + at;
        if (r->pack == 7) {
            XkrHead h; uint16_t *z = xkr_plain(q, len, &h, &rc); if (!z) return rc;
            const uint64_t have = (uint64_t)h.w * h.ch * h.h; const int square = h.ch == 4 && r->spp == 1 && h.w * 2 == tw && h.h * 2 == th;       /* four numbers stand for two places in two lines */
            for (uint32_t y = 0; y < ny; y++) for (uint64_t x = 0; x < nx; x++) { const uint64_t i = square ? ((uint64_t)(y >> 1) * h.w + (x >> 1)) * 4 + (y & 1) * 2 + (x & 1) : line * y + x; if (i < have) o[W * (y0 + y) + (uint64_t)x0 * r->spp + x] = z[i]; }
            free(z); continue;
        }
        if (r->pack != 1 || r->bits > 16 || r->bits < 8) return -3;
        const int loose = r->bits > 8 && len >= line * ny * 2; const uint64_t wide = loose ? line * 2 : (line * r->bits + 7) / 8; if (len < wide * ny) return -1;
        for (uint32_t y = 0; y < ny; y++) {
            const uint8_t *s = q + wide * y; uint16_t *d = o + W * (y0 + y) + (uint64_t)x0 * r->spp;
            if (loose) { for (uint64_t x = 0; x < nx; x++) d[x] = (uint16_t)xfo_16(s + 2 * x, r->big); continue; }
            XkBits b = xk_bits(s, wide); for (uint64_t x = 0; x < nx; x++) d[x] = (uint16_t)xk_get(&b, r->bits);
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- from the sensor to a picture */
static int xkr_colours(const XkRaw *r, double m[9]) {                /* from the balanced colours of the camera to those of sRGB */
    static const double plain[9] = {1.70, -0.55, -0.15, -0.20, 1.50, -0.30, 0.00, -0.50, 1.50}, srgb[9] = {0.4124564, 0.3575761, 0.1804375, 0.2126729, 0.7151522, 0.0721750, 0.0193339, 0.1191920, 0.9503041}; double a[9];       /* plain: what is usual for such sensors, for files that say nothing */
    memcpy(m, plain, sizeof plain); if (!r->own) return 0;
    for (int i = 0; i < 3; i++) { double s = 0; for (int j = 0; j < 3; j++) { a[3 * i + j] = 0; for (int k = 0; k < 3; k++) a[3 * i + j] += r->m[3 * i + k] * srgb[3 * k + j]; s += a[3 * i + j]; } if (!(fabs(s) > 1e-9)) return 0; for (int j = 0; j < 3; j++) a[3 * i + j] /= s; }
    const double d = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]); if (!(fabs(d) > 1e-9)) return 0;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { const int p = (j + 1) % 3, q = (j + 2) % 3, u = (i + 1) % 3, v = (i + 2) % 3; m[3 * i + j] = (a[3 * p + u] * a[3 * q + v] - a[3 * p + v] * a[3 * q + u]) / d; }
    return 1;
}
static int64_t xkr_back(int64_t k, int64_t n) { if (k < 0) k = -k; if (k >= n) k = 2 * n - 2 - k; return k < 0 ? 0 : k; }       /* mirrored at the edge: the colours stay in their order */
static int xk_raw(XCtx *c, const uint8_t *p, uint64_t n, XGim *o) {
    XkRaw r; if (xkr_find(p, n, &r)) return -1;
    if (!r.pack) return -3;
    if (r.spp != 1 && r.spp != 3) return -3;
    const uint64_t N = (uint64_t)r.w * r.h; uint16_t *z = (uint16_t *)calloc((size_t)N * r.spp + 1, 2); float *f = (float *)malloc(((size_t)N * r.spp + 1) * sizeof *f); if (!z || !f) { free(z); free(f); x_big(c); return -2; }
    int rc = xkr_numbers(&r, z); if (rc) { free(z); free(f); if (rc == -2) x_big(c); return rc; }
    uint32_t type = 0, m = 0; const uint8_t *q = r.kind == XKR_DNG ? xfo_tag(p, n, r.big, r.ifd, 50712, &type, &m) : NULL;                 /* what the numbers stand for */
    if (q && type == 3) for (uint64_t k = 0; k < N * r.spp; k++) z[k] = (uint16_t)xfo_16(q + 2 * (uint64_t)(z[k] < m ? z[k] : m - 1), r.big);
    if (r.kind == XKR_CR2 && r.x > 12) {                             /* the edge without light tells what black is */
        double s[4] = {0}; uint64_t many[4] = {0}; for (uint32_t y = r.y; y < r.y + r.ch; y++) for (uint32_t x = 4; x + 6 < r.x; x++) { const uint32_t k = (y & 1) * 2 + (x & 1); s[k] += z[(uint64_t)y * r.w + x]; many[k]++; }
        for (int k = 0; k < 4; k++) if (many[k]) r.black[k] = s[k] / (double)many[k];
    }
    if (!(r.wb[0] > 0 && r.wb[1] > 0 && r.wb[2] > 0)) {              /* nothing said about the light: the mean of the picture is grey */
        double s[3] = {0}, k[3] = {0}; for (uint32_t y = r.y; y < r.y + r.ch; y++) for (uint32_t x = r.x; x < r.x + r.cw; x++) for (uint32_t i = 0; i < r.spp; i++) { const uint32_t at = (y & 1) * 2 + (x & 1), col = r.spp == 3 ? i : r.cfa[at]; const double v = z[((uint64_t)y * r.w + x) * r.spp + i] - r.black[at]; if (v > 0) s[col] += v; k[col]++; }
        for (int i = 0; i < 3; i++) r.wb[i] = s[i] > 0 && k[i] > 0 ? k[i] / s[i] : 0;
        for (int i = 0; i < 3; i++) if (!(r.wb[i] > 0)) r.wb[0] = r.wb[1] = r.wb[2] = 1;
    }
    double least = fmin(r.wb[0], fmin(r.wb[1], r.wb[2])), g[4][3], t[9]; for (int k = 0; k < 4; k++) for (int i = 0; i < 3; i++) g[k][i] = r.white > r.black[k] ? r.wb[i] / least / (r.white - r.black[k]) : 0;      /* the weakest colour is not made stronger: white stays white */
    for (uint32_t y = 0; y < r.h; y++) for (uint32_t x = 0; x < r.w; x++) for (uint32_t i = 0; i < r.spp; i++) { const uint32_t k = (y & 1) * 2 + (x & 1); const uint64_t at = ((uint64_t)y * r.w + x) * r.spp + i; const double v = (z[at] - r.black[k]) * g[k][r.spp == 3 ? i : r.cfa[k]]; f[at] = (float)(v > 1 ? 1 : v); }
    free(z); (void)xkr_colours(&r, t); if (xg_new(c, &xfo_as, r.cw, r.ch, 3, 1, o)) { free(f); return -2; }
    double *d = o->v; const int64_t W = r.w, H = r.h;
    for (uint32_t y = 0; y < r.ch; y++) {
        const float *w[5]; for (int k = 0; k < 5; k++) w[k] = f + (uint64_t)xkr_back((int64_t)y + r.y + k - 2, H) * r.w * r.spp;
        for (uint32_t x = 0; x < r.cw; x++, d += 3) {
            double v[3]; const uint64_t at = (uint64_t)x + r.x;
            if (r.spp == 3) for (int i = 0; i < 3; i++) v[i] = w[2][3 * at + (uint64_t)i];
            else {                                                   /* the missing colours: means of the neighbours, put right by how the known colour bends (Malvar, He and Cutler 2004) */
                const int64_t a = xkr_back((int64_t)at - 2, W), b = xkr_back((int64_t)at - 1, W), e = xkr_back((int64_t)at + 1, W), h = xkr_back((int64_t)at + 2, W); const uint32_t py = (y + r.y) & 1, px = (uint32_t)(at & 1); const int own = r.cfa[py * 2 + px];
                const double mid = w[2][at], side = w[2][b] + w[2][e], over = w[1][at] + w[3][at], far_s = w[2][a] + w[2][h], far_o = w[0][at] + w[4][at], cross = w[1][b] + w[1][e] + w[3][b] + w[3][e]; v[own] = mid;
                if (own == 1) { const int beside = r.cfa[py * 2 + (px ^ 1)], above = r.cfa[(py ^ 1) * 2 + px]; v[beside] = (5 * mid + 4 * side - cross - far_s + 0.5 * far_o) / 8; v[above] = (5 * mid + 4 * over - cross - far_o + 0.5 * far_s) / 8; if (beside == above) v[2 - beside] = mid; }
                else { v[1] = (4 * mid + 2 * (side + over) - far_s - far_o) / 8; v[2 - own] = (6 * mid + 2 * cross - 1.5 * (far_s + far_o)) / 8; }
            }
            for (int i = 0; i < 3; i++) {
                double s = 0; for (int j = 0; j < 3; j++) s += t[3 * i + j] * (v[j] < 0 ? 0 : v[j] > 1 ? 1 : v[j]);
                s *= r.lift; s = s <= 0 ? 0 : s >= 1 ? 1 : s <= 0.0031308 ? 12.92 * s : 1.055 * pow(s, 1 / 2.4) - 0.055; d[i] = nearbyint(255 * s);
            }
        }
    }
    free(f); return 0;
}
