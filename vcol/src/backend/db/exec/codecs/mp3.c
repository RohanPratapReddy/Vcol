/* codecs/mp3.c - MP3: MPEG 1, 2 and 2.5, layer III. Own code after ISO 11172-3 and 13818-3. */

typedef struct { uint32_t v1, v25, rate, sr, kbps, ch, mode, ext, crc, len, moments; } XkmHead;      /* sr: line of the tables of bands; len: bytes of the frame */
static int xkm_head(const uint8_t *p, uint64_t n, XkmHead *h) {
    static const uint16_t rates[3] = {44100, 48000, 32000};
    static const uint16_t kbps[2][15] = {{0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}, {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};
    if (n < 4 || p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return -1;
    const uint32_t ver = p[1] >> 3 & 3u, layer = p[1] >> 1 & 3u, br = p[2] >> 4, r = p[2] >> 2 & 3u;
    if (ver == 1 || layer != 1 || br == 15 || !br || r == 3) return -1;
    h->v1 = ver == 3; h->v25 = ver == 0; h->rate = rates[r] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
    const uint32_t k = r + (h->v1 ? 6u : h->v25 ? 0u : 3u); h->sr = k ? k - 1 : 0;
    h->kbps = kbps[h->v1][br]; h->mode = p[3] >> 6; h->ext = h->mode == 1 ? p[3] >> 4 & 3u : 0; h->ch = h->mode == 3 ? 1 : 2; h->crc = !(p[1] & 1);
    h->moments = h->v1 ? 1152 : 576; h->len = h->moments / 8 * h->kbps * 1000 / h->rate + (p[2] >> 1 & 1u);
    return h->len > 4 + 2 * h->crc + (h->v1 ? (h->ch == 1 ? 17u : 32u) : h->ch == 1 ? 9u : 17u) ? 0 : -1;
}

typedef struct { uint32_t len, big, gain, sfc, block, mixed, table[3], region[3], sub[3], pre, scale, c1, scfsi; uint32_t nlong, nshort; const uint8_t *width; } XkmPart;
typedef struct {
    uint8_t core[4096]; uint32_t ncore;                              /* what the frames before left over */
    float over[2][32][18], v[2][16][64]; uint32_t slot[2];           /* the halves of the transform; the last 16 steps of the filter */
    float win[4][36], c36[18][18], c12[12][6], even[16][16], odd[16][16], d[16][32], cs[8], ca[8], pow43[8207];
    uint8_t pos[2][40];
} XkmState;

static void xkm_start(XkmState *s) {
    static const double alias[8] = {-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037};
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 36; i++) {
        s->win[0][i] = (float)sin(XK_PI / 36 * (i + 0.5));
        s->win[1][i] = i < 18 ? s->win[0][i] : i < 24 ? 1.0f : i < 30 ? (float)sin(XK_PI / 12 * (i - 18 + 0.5)) : 0.0f;
        s->win[2][i] = i < 12 ? (float)sin(XK_PI / 12 * (i + 0.5)) : 0.0f;
    }
    for (int i = 0; i < 36; i++) s->win[3][i] = s->win[1][35 - i];
    for (int i = 0; i < 18; i++) for (int k = 0; k < 18; k++) s->c36[i][k] = (float)cos(XK_PI / 72 * (2 * (i < 9 ? i : i + 9) + 19) * (2 * k + 1));      /* the moments 0 .. 8 and 18 .. 26; the others mirror them */
    for (int i = 0; i < 12; i++) for (int k = 0; k < 6; k++) s->c12[i][k] = (float)cos(XK_PI / 24 * (2 * i + 7) * (2 * k + 1));
    for (int q = 0; q < 16; q++) for (int k = 0; k < 16; k++) { s->even[q][k] = (float)cos(XK_PI / 32 * q * (2 * k + 1)); s->odd[q][k] = (float)cos(XK_PI / 64 * (2 * q + 1) * (2 * k + 1)); }
    for (int a = 0; a < 16; a++) for (int j = 0; j < 32; j++) { const int at = 32 * a + j; s->d[a][j] = (float)(xkm_window[at < 256 ? 256 - at : at - 256] / 65536.0 * (a >> 1 & 1 ? -1 : 1)); }
    for (int i = 0; i < 8; i++) { const double r = sqrt(1 + alias[i] * alias[i]); s->cs[i] = (float)(1 / r); s->ca[i] = (float)(alias[i] / r); }
    for (int i = 0; i < 8207; i++) s->pow43[i] = (float)pow(i, 4.0 / 3);
}

/* what stands before the numbers: how each half (granule) of each channel is written. Gives how far back the numbers begin, -1: damaged */
static int xkm_side(XkBits *b, const XkmHead *h, XkmPart g[2][2]) {
    const uint32_t parts = h->v1 ? 2 : 1; uint32_t scfsi[2] = {0, 0}; const int back = (int)xk_get(b, h->v1 ? 9 : 8);
    xk_get(b, h->v1 ? (h->ch == 1 ? 5 : 3) : h->ch == 1 ? 1 : 2);
    if (h->v1) for (uint32_t c = 0; c < h->ch; c++) scfsi[c] = xk_get(b, 4);
    for (uint32_t q = 0; q < parts; q++) for (uint32_t c = 0; c < h->ch; c++) {
        XkmPart *r = &g[q][c]; memset(r, 0, sizeof *r); r->scfsi = q ? scfsi[c] : 0;
        r->len = xk_get(b, 12); r->big = xk_get(b, 9); if (r->big > 288) return -1;
        r->gain = xk_get(b, 8); r->sfc = xk_get(b, h->v1 ? 4 : 9); r->nlong = 22; r->width = xkm_long[h->sr];
        if (xk_bit(b)) {
            r->block = xk_get(b, 2); r->mixed = xk_bit(b); if (!r->block) return -1;
            r->table[0] = xk_get(b, 5); r->table[1] = xk_get(b, 5); for (int i = 0; i < 3; i++) r->sub[i] = xk_get(b, 3);
            r->region[0] = r->block == 2 && !r->mixed ? 9 : 8; r->region[1] = 99;
            if (r->block == 2) { r->scfsi = 0; r->nlong = !r->mixed ? 0 : h->v1 ? 8 : 6; r->nshort = !r->mixed ? 39 : 30; r->width = r->mixed ? xkm_mixed[h->sr] : xkm_short[h->sr]; }
        } else { for (int i = 0; i < 3; i++) r->table[i] = xk_get(b, 5); r->region[0] = xk_get(b, 4) + 1; r->region[1] = xk_get(b, 3) + 1; r->region[2] = 99; }
        r->pre = h->v1 ? xk_bit(b) : r->sfc >= 500; r->scale = xk_bit(b); r->c1 = xk_bit(b);
    }
    return back;
}

/* the factors of the bands, as quarters of a power of two to take away; pos: the same numbers as places between left and right */
static void xkm_factors(XkBits *b, const XkmHead *h, const XkmPart *g, uint32_t c, uint8_t *pos, int32_t *f) {
    const uint8_t *part = xkm_parts[!!g->nshort + !g->nlong]; uint32_t size[4], at = 0; const uint32_t all = g->nlong + g->nshort, turn = g->scale + 1;
    if (h->v1) { const uint32_t v = xkm_scfc[g->sfc]; size[0] = size[1] = v >> 2; size[2] = size[3] = v & 3; }
    else {
        const uint32_t ist = (h->ext & 1) && c; uint32_t k = ist * 12; int32_t v = (int32_t)(g->sfc >> ist);
        for (;;) { uint32_t m = 1; for (int i = 3; i >= 0; i--) { size[i] = (uint32_t)v / m % xkm_mod[k + (uint32_t)i]; m *= xkm_mod[k + (uint32_t)i]; } v -= (int32_t)m; k += 4; if (v < 0 || k >= 24) break; }
        part += k;                                                   /* the first four are those of MPEG 1 */
    }
    for (int i = 0; i < 4 && part[i]; i++) for (uint32_t k = 0; k < part[i] && at < 40; k++, at++) {
        if (h->v1 && g->scfsi >> (3 - i) & 1u) { f[at] = pos[at]; continue; }          /* as in the half before */
        const uint32_t v = xk_get(b, size[i]); f[at] = (int32_t)v; pos[at] = (uint8_t)(!h->v1 && size[i] && v == (1u << size[i]) - 1 ? 255 : v);
    }
    for (; at < 40; at++) { f[at] = 0; pos[at] = 0; }
    if (g->nshort) for (uint32_t i = 0; i < g->nshort; i++) f[g->nlong + i] = (int32_t)((uint32_t)f[g->nlong + i] << turn) + (int32_t)(8 * g->sub[i % 3]);
    if (g->nshort) for (uint32_t i = 0; i < g->nlong; i++) f[i] = (int32_t)((uint32_t)f[i] << turn);
    if (!g->nshort) {
        static const uint8_t more[11] = {1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0};
        for (uint32_t i = 0; i < all; i++) f[i] = (int32_t)((uint32_t)(f[i] + (g->pre && i >= 11 ? more[i - 11 < 10 ? i - 11 : 10] : 0)) << turn);
    }
}

/* the numbers themselves: pairs from the tables of up to three regions, then fours of 0 and 1 */
static void xkm_numbers(const XkmState *s, XkBits *b, uint64_t end, const XkmPart *g, const int32_t *f, float *x) {
    uint32_t at = 0, band = 0, left = g->width[0], region = 0, bands = g->region[0]; const uint32_t big = g->big * 2; const uint32_t all = g->nlong + g->nshort;
    float unit = (float)pow(2, ((double)g->gain - 210 - f[0]) / 4);
    memset(x, 0, 576 * sizeof *x);
#define XKM_NEXT_BAND while (!left && band + 1 < all) { band++; left = g->width[band]; unit = (float)pow(2, ((double)g->gain - 210 - f[band]) / 4); if (bands && !--bands && region < 2) bands = g->region[++region]; }
    while (at < big && b->at < end) {
        const uint32_t t = g->table[region]; const int16_t *book = xkm_tabs + xkm_at[t]; uint32_t w = 5; int32_t leaf = book[xk_peek(b, w)];
        while (leaf < 0) { b->at += w; w = (uint32_t)leaf & 7u; leaf = book[(int32_t)xk_peek(b, w) - (leaf >> 3)]; }
        b->at += (uint32_t)leaf >> 8;
        for (int i = 0; i < 2; i++, leaf >>= 4) {
            uint32_t v = (uint32_t)leaf & 15u; if (v == 15) v += xk_get(b, xkm_linbits[t]);
            if (v) x[at] = xk_bit(b) ? -s->pow43[v] * unit : s->pow43[v] * unit;
            at++;
        }
        left -= left < 2 ? left : 2; XKM_NEXT_BAND
    }
    at = at < big ? big : at;
    while (at + 4 <= 576 && b->at < end) {
        const uint8_t *book = g->c1 ? xkm_tab33 : xkm_tab32; uint32_t leaf = book[xk_peek(b, 4)];
        if (!(leaf & 8)) { const uint32_t w = leaf & 3u, bits = xk_peek(b, 4 + w) & ((1u << w) - 1u); leaf = book[(leaf >> 3) + bits]; }
        b->at += leaf & 7u; if (b->at > end) break;
        for (uint32_t i = 0; i < 4; i++) {
            if (leaf & (128u >> i)) x[at] = xk_bit(b) ? -unit : unit;
            at++; if (left) left--;
            XKM_NEXT_BAND
        }
    }
#undef XKM_NEXT_BAND
}

/* left and right out of middle and side, or out of one channel and a place between them */
static void xkm_stereo(const XkmHead *h, const XkmPart *g, uint8_t *pos, float *l, float *r) {
    const uint32_t all = g->nlong + g->nshort, step = g->nshort ? 3 : 1; int32_t top[3] = {-1, -1, -1};
    if (h->ext & 1) {
        uint32_t at = 0;
        for (uint32_t i = 0; i < all; i++) { for (uint32_t k = 0; k < g->width[i] && at + k < 576; k++) if (r[at + k] != 0) { top[i % 3] = (int32_t)i; break; } at += g->width[i]; }
        if (g->nlong) { int32_t m = top[0] > top[1] ? top[0] : top[1]; m = m > top[2] ? m : top[2]; top[0] = top[1] = top[2] = m; }
        for (uint32_t i = 0; i < step; i++) { const uint32_t last = all - step + i, before = last - step; pos[last] = top[i] >= (int32_t)before ? (h->v1 ? 3 : 0) : pos[before]; }
    }
    uint32_t at = 0;
    for (uint32_t i = 0; i < all; i++) {
        const uint32_t p = pos[i], w = g->width[i];
        if ((h->ext & 1) && (int32_t)i > top[i % 3] && p < (h->v1 ? 7u : 64u)) {
            float a, z;
            if (h->v1) { const double t = tan(p * XK_PI / 12); a = p == 6 ? 1.0f : (float)(t / (1 + t)); z = p == 6 ? 0.0f : (float)(1 / (1 + t)); }
            else { const float q = (float)pow(2, -(double)((p + 1) >> 1) * ((g->sfc & 1) ? 2 : 1) / 4); a = p & 1 ? q : 1.0f; z = p & 1 ? 1.0f : q; }
            for (uint32_t k = at; k < at + w && k < 576; k++) { r[k] = l[k] * z; l[k] *= a; }
        } else if (h->ext & 2) for (uint32_t k = at; k < at + w && k < 576; k++) { const float m = l[k] * 0.70710678f, d = r[k] * 0.70710678f; l[k] = m + d; r[k] = m - d; }
        at += w;
    }
}

/* from the lines of one half to sound: order, the edges of the 32 bands, the transform, the filter. to: 576 moments, step apart */
static void xkm_sound(XkmState *s, const XkmPart *g, uint32_t c, float *x, float *to, uint32_t step) {
    float y[576], t[18][32]; uint32_t lines = 0;
    for (uint32_t i = 0; i < g->nlong && g->nshort; i++) lines += g->width[i];
    if (g->nshort) {                                                 /* three short windows, one behind the other: woven */
        uint32_t at = lines; memcpy(y, x, sizeof y);
        for (uint32_t i = g->nlong; i + 2 < g->nlong + g->nshort; i += 3) { const uint32_t w = g->width[i]; if (at + 3 * w > 576) break; for (uint32_t k = 0; k < w; k++) for (uint32_t q = 0; q < 3; q++) x[at + 3 * k + q] = y[at + q * w + k]; at += 3 * w; }
    }
    const uint32_t plain = g->nshort ? lines / 18 : g->mixed ? 2 : 0, edges = g->nshort ? plain : 32;
    for (uint32_t b = 1; b < edges; b++) for (uint32_t i = 0; i < 8; i++) { float *u = x + 18 * b + i, *d = x + 18 * b - 1 - i; const float p = *u, q = *d; *u = p * s->cs[i] + q * s->ca[i]; *d = q * s->cs[i] - p * s->ca[i]; }
    for (uint32_t b = 0; b < 32; b++) {
        const float *in = x + 18 * b; float o[36] = {0}; const uint32_t kind = b < plain ? 0 : g->block;
        if (kind == 2) {
            for (uint32_t w = 0; w < 3; w++) for (uint32_t i = 0; i < 12; i++) { float v = 0; for (uint32_t k = 0; k < 6; k++) v += in[3 * k + w] * s->c12[i][k]; o[6 + 6 * w + i] += v * s->win[2][i]; }
        } else for (uint32_t i = 0; i < 9; i++) {
            float v = 0, u = 0; for (uint32_t k = 0; k < 18; k++) { v += in[k] * s->c36[i][k]; u += in[k] * s->c36[i + 9][k]; }
            const float *w = s->win[kind]; o[i] = v * w[i]; o[17 - i] = -v * w[17 - i]; o[18 + i] = u * w[18 + i]; o[35 - i] = u * w[35 - i];
        }
        for (uint32_t i = 0; i < 18; i++) { const float v = o[i] + s->over[c][b][i]; t[i][b] = b & i & 1u ? -v : v; s->over[c][b][i] = o[18 + i]; }
    }
    for (uint32_t i = 0; i < 18; i++) {
        float a[16], d[16], m[32]; const float *in = t[i]; const uint32_t now = s->slot[c] = (s->slot[c] + 15) & 15u; float *v = s->v[c][now];
        for (uint32_t k = 0; k < 16; k++) { a[k] = in[k] + in[31 - k]; d[k] = in[k] - in[31 - k]; }
        for (uint32_t q = 0; q < 16; q++) { float e = 0, o = 0; for (uint32_t k = 0; k < 16; k++) { e += a[k] * s->even[q][k]; o += d[k] * s->odd[q][k]; } m[2 * q] = e; m[2 * q + 1] = o; }
        for (uint32_t k = 0; k < 16; k++) { v[k] = m[16 + k]; v[48 + k] = -m[k]; }
        v[16] = 0; for (uint32_t k = 17; k < 48; k++) v[k] = -m[48 - k];
        float out[32] = {0};
        for (uint32_t q = 0; q < 16; q++) { const float *from = s->v[c][(now + q) & 15u] + (q & 1 ? 32 : 0), *w = s->d[q]; for (uint32_t j = 0; j < 32; j++) out[j] += from[j] * w[j]; }
        for (uint32_t j = 0; j < 32; j++) to[(size_t)(32 * i + j) * step] = out[j];
    }
}

/* one frame at p, h->len bytes. o has its moments already, silent */
static void xkm_frame(XkmState *s, const XkmHead *h, const uint8_t *p, float *to) {
    XkmPart g[2][2]; memset(g, 0, sizeof g); const uint32_t head = 4 + 2 * h->crc, side = h->v1 ? (h->ch == 1 ? 17 : 32) : h->ch == 1 ? 9 : 17; XkBits b = xk_bits(p + head, side);
    const int back = xkm_side(&b, h, g); const uint32_t more = h->len - head - side; const uint32_t had = s->ncore;
    if (had + more > sizeof s->core) { s->ncore = 0; return; }
    memcpy(s->core + had, p + head + side, more); s->ncore = had + more;
    if (back >= 0 && (uint32_t)back <= had) {
        b = xk_bits(s->core + had - back, more + (uint32_t)back); int32_t f[40]; float x[2][576];
        for (uint32_t q = 0; q < (h->v1 ? 2u : 1u); q++) {
            for (uint32_t c = 0; c < h->ch; c++) { const uint64_t end = b.at + g[q][c].len; xkm_factors(&b, h, &g[q][c], c, s->pos[c], f); xkm_numbers(s, &b, end < b.n ? end : b.n, &g[q][c], f, x[c]); b.at = end; }
            if (h->ch == 2 && h->ext) { uint8_t pos[40]; memcpy(pos, s->pos[1], sizeof pos); xkm_stereo(h, &g[q][1], pos, x[0], x[1]); }
            for (uint32_t c = 0; c < h->ch; c++) xkm_sound(s, &g[q][c], c, x[c], to + (size_t)q * 576 * h->ch + c, h->ch);
        }
    }
    if (s->ncore > 511) { memmove(s->core, s->core + s->ncore - 511, 511); s->ncore = 511; }
}

/* a whole file or the sound of a film put together; *o is empty at the start. 0 fine, -1 nothing to read */
static int xkm_read(const uint8_t *p, uint64_t n, XkOut *o) {
    XkmState *s = (XkmState *)malloc(sizeof *s); if (!s) { o->full = 1; return -1; }
    xkm_start(s); uint64_t at = 0, front = 0, back = 0; XkmHead h, k; int first = 1;
    while (at < n && !o->full) {
        if (xkm_head(p + at, n - at, &h) || h.len > n - at || (first && at + h.len + 4 <= n && (xkm_head(p + at + h.len, n - at - h.len, &k) || k.rate != h.rate))) {
            if (n - at > 10 && !memcmp(p + at, "ID3", 3)) { const uint64_t m = 10 + ((uint64_t)(p[at + 6] & 127) << 21 | (uint64_t)(p[at + 7] & 127) << 14 | (uint64_t)(p[at + 8] & 127) << 7 | (p[at + 9] & 127)); if (m < n - at) { at += m; continue; } }
            at++; continue;
        }
        if (first) {
            o->ch = h.ch; o->rate = h.rate; first = 0;
            const uint64_t tag = at + 4 + (h.v1 ? (h.ch == 1 ? 17 : 32) : h.ch == 1 ? 9 : 17); const uint8_t *q = p + tag;
            if (tag + 8 < at + h.len && (!memcmp(q, "Xing", 4) || !memcmp(q, "Info", 4))) {      /* no sound: says how long the file is and what was added at both ends */
                const uint32_t has = q[7]; uint64_t e = 8 + (has & 1 ? 4u : 0u) + (has & 2 ? 4u : 0u) + (has & 4 ? 100u : 0u) + (has & 8 ? 4u : 0u);
                if (tag + e + 24 < at + h.len && q[e]) { front = ((uint32_t)q[e + 21] << 4 | q[e + 22] >> 4) + 529u; back = ((uint32_t)(q[e + 22] & 15) << 8 | q[e + 23]); back = back > 529 ? back - 529 : 0; }
                at += h.len; continue;
            }
        }
        if (h.rate != (uint32_t)o->rate) { at += h.len; continue; }
        float *to = xk_more(o, h.moments); if (!to) break;
        if (h.ch == o->ch) xkm_frame(s, &h, p + at, to);
        else {                                                       /* the number of channels changes: as the file began */
            float t[2304] = {0}; xkm_frame(s, &h, p + at, t);
            for (uint32_t i = 0; i < h.moments; i++) { if (o->ch == 1) to[i] = (t[2 * i] + t[2 * i + 1]) / 2; else to[2 * i] = to[2 * i + 1] = t[i]; }
        }
        at += h.len;
    }
    free(s); if (o->full || first || !o->n) return -1;
    xk_trim(o, front, o->n > front + back ? o->n - front - back : o->n); return 0;
}
