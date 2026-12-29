/* codecs/vorbis.c - Vorbis I. Own code after the specification of Xiph.Org. */

/* bits, the lowest first */
typedef struct { const uint8_t *p; uint64_t n, at; } XkvBits;
static uint32_t xkv_peek(const XkvBits *b, uint32_t k) { uint64_t v = 0; const uint64_t at = b->at >> 3, all = b->n >> 3; for (uint32_t i = 0; i < 5 && at + i < all; i++) v |= (uint64_t)b->p[at + i] << (8 * i); return (uint32_t)(v >> (b->at & 7) & ((1ull << k) - 1)); }
static uint32_t xkv_get(XkvBits *b, uint32_t k) { const uint32_t v = xkv_peek(b, k); b->at += k; return v; }
static uint32_t xkv_width(uint32_t v) { uint32_t k = 0; while (v) { k++; v >>= 1; } return k; }        /* how many bits v takes */
static float xkv_float(uint32_t v) { const double m = (double)(v & 0x1FFFFFu); return (float)ldexp(v >> 31 ? -m : m, (int)(v >> 21 & 1023u) - 788); }

typedef struct { uint32_t dim, entries, nodes; int32_t (*kid)[2]; int32_t fast[256]; uint8_t skip[256]; float *vec; } XkvBook;      /* kid: >= 0 the next node, < 0 the entry ~v, 0 nothing; fast: where 8 bits lead */
typedef struct { uint32_t type, parts, mult, n, x[256], order[256], low[256], high[256]; uint8_t cls[32], dim[16], sub[16], master[16]; int16_t book[16][8]; uint32_t rate, map, ampbits, ampoff, nbooks, ncoef; uint8_t books[16]; } XkvFloor;
typedef struct { uint32_t type, begin, end, size, classes, book; int16_t books[64][8]; } XkvResidue;
typedef struct { uint32_t submaps, steps; uint8_t mag[256], ang[256], mux[256], floor[16], residue[16]; } XkvMap;
typedef struct {
    uint32_t ch, rate, size[2], nbook, nfloor, nres, nmap, nmode; XkvBook *book; XkvFloor *floor; XkvResidue *res; XkvMap *map; uint8_t big[64], mapof[64];
    XkImdct t[2]; float *rise[2], *x, *y, *old, *room; uint32_t nold;                              /* rise: the rising half of both windows; old: the second half of the window before */
} XkvState;

static void xkv_free(XkvState *s) {
    if (!s) return;
    if (s->book) for (uint32_t i = 0; i < s->nbook; i++) { free(s->book[i].kid); free(s->book[i].vec); }
    free(s->book); free(s->floor); free(s->res); free(s->map); xk_imdct_free(&s->t[0]); xk_imdct_free(&s->t[1]); free(s->rise[0]); free(s->rise[1]); free(s->x); free(s);
}

/* the codes follow from their lengths alone: each entry takes the lowest one still free */
static int xkv_codes(XkvBook *k, const uint8_t *len) {
    uint32_t open[33] = {0}, used = 0, last = 0; for (uint32_t i = 0; i < k->entries; i++) if (len[i]) { used++; last = i; }
    uint64_t room = 1; for (uint32_t i = 0; i < k->entries; i++) room += len[i];
    if (room > 1u << 24) return -1;
    k->kid = (int32_t (*)[2])calloc((size_t)room + 1, sizeof *k->kid); if (!k->kid) return -1;
    k->nodes = 1; int first = 1;
    for (uint32_t i = 0; i < k->entries; i++) {
        const uint32_t l = len[i]; uint32_t code = 0; if (!l) continue;
        if (first) { first = 0; for (uint32_t q = 1; q <= l; q++) open[q] = 1u << (32 - q); }
        else { uint32_t z = l; while (z && !open[z]) z--; if (!z) return -1; code = open[z]; open[z] = 0; for (uint32_t q = l; q > z; q--) open[q] = code + (1u << (32 - q)); }
        uint32_t at = 0;
        for (uint32_t q = 0; q < l; q++) {
            int32_t *to = &k->kid[at][code >> (31 - q) & 1u];
            if (q + 1 == l) { if (*to) return -1; *to = ~(int32_t)i; }
            else { if (*to < 0) return -1; if (!*to) { if (k->nodes > room) return -1; *to = (int32_t)k->nodes++; } at = (uint32_t)*to; }
        }
    }
    if (used == 1 && !k->kid[0][1]) k->kid[0][1] = ~(int32_t)last;                /* one entry only: either bit means it */
    for (uint32_t v = 0; v < 256; v++) { int32_t at = 0; uint32_t q = 0; do at = k->kid[at][v >> q++ & 1u]; while (at > 0 && q < 8); k->fast[v] = at; k->skip[v] = (uint8_t)q; }
    return 0;
}
static int32_t xkv_entry(const XkvBook *k, XkvBits *b) {             /* the next entry, -1: at the end or damaged */
    if (!k->kid) return -1;
    const uint32_t v = xkv_peek(b, 8); int32_t at = k->fast[v]; b->at += k->skip[v];
    while (at > 0 && b->at < b->n) at = k->kid[at][xkv_get(b, 1)];
    return at < 0 && b->at <= b->n ? ~at : -1;
}
static int xkv_book(XkvBits *b, XkvBook *k) {
    if (xkv_get(b, 24) != 0x564342) return -1;
    k->dim = xkv_get(b, 16); k->entries = xkv_get(b, 24); if (!k->entries || !k->dim || k->entries > (b->n - b->at) * 32 + 64 || k->entries > 1u << 22) return -1;
    uint8_t *len = (uint8_t *)calloc(k->entries, 1); if (!len) return -1;
    int bad = 0;
    if (!xkv_get(b, 1)) { const uint32_t some = xkv_get(b, 1); for (uint32_t i = 0; i < k->entries && b->at < b->n; i++) if (!some || xkv_get(b, 1)) len[i] = (uint8_t)(xkv_get(b, 5) + 1); }
    else { uint32_t l = xkv_get(b, 5) + 1; for (uint32_t i = 0; i < k->entries && !bad; l++) { const uint32_t m = xkv_get(b, xkv_width(k->entries - i)); if (l > 32 || m > k->entries - i) { bad = 1; break; } memset(len + i, (int)l, m); i += m; } }
    if (!bad) bad = xkv_codes(k, len);
    free(len); if (bad) return -1;
    const uint32_t look = xkv_get(b, 4); if (look > 2) return -1;
    if (!look) return 0;
    const float least = xkv_float(xkv_get(b, 32)), unit = xkv_float(xkv_get(b, 32)); const uint32_t bits = xkv_get(b, 4) + 1, chain = xkv_get(b, 1); uint64_t many = (uint64_t)k->entries * k->dim;
    if (many > 1u << 23) return -1;
    if (look == 1) { uint32_t r = 1; for (;;) { uint64_t v = 1; for (uint32_t i = 0; i < k->dim && v <= k->entries; i++) v *= r + 1; if (v > k->entries) break; r++; } many = r; }
    if (many * bits > b->n - b->at) return -1;
    float *m = (float *)malloc((size_t)many * sizeof *m); k->vec = (float *)malloc((size_t)k->entries * k->dim * sizeof *k->vec); if (!m || !k->vec) { free(m); return -1; }
    for (uint64_t i = 0; i < many; i++) m[i] = (float)xkv_get(b, bits) * unit + least;
    for (uint32_t e = 0; e < k->entries; e++) { float last = 0; uint32_t rest = e; for (uint32_t i = 0; i < k->dim; i++) { const float v = (look == 1 ? m[rest % many] : m[(uint64_t)e * k->dim + i]) + last; if (look == 1) rest /= (uint32_t)many; k->vec[(size_t)e * k->dim + i] = v; if (chain) last = v; } }
    free(m); return 0;
}
static int xkv_floor(XkvState *s, XkvBits *b, XkvFloor *f) {
    f->type = xkv_get(b, 16); if (f->type > 1) return -1;
    if (!f->type) {
        f->ncoef = xkv_get(b, 8); f->rate = xkv_get(b, 16); f->map = xkv_get(b, 16); f->ampbits = xkv_get(b, 6); f->ampoff = xkv_get(b, 8); f->nbooks = xkv_get(b, 4) + 1;
        for (uint32_t i = 0; i < f->nbooks; i++) { f->books[i] = (uint8_t)xkv_get(b, 8); if (f->books[i] >= s->nbook || !s->book[f->books[i]].vec) return -1; }
        return f->ncoef && f->rate && f->map && f->ampbits <= 32 ? 0 : -1;
    }
    f->parts = xkv_get(b, 5); uint32_t most = 0; for (uint32_t i = 0; i < f->parts; i++) { f->cls[i] = (uint8_t)xkv_get(b, 4); if (f->cls[i] + 1u > most) most = f->cls[i] + 1u; }
    for (uint32_t i = 0; i < most; i++) {
        f->dim[i] = (uint8_t)(xkv_get(b, 3) + 1); f->sub[i] = (uint8_t)xkv_get(b, 2); if (f->sub[i]) { f->master[i] = (uint8_t)xkv_get(b, 8); if (f->master[i] >= s->nbook) return -1; }
        for (uint32_t k = 0; k < 1u << f->sub[i]; k++) { f->book[i][k] = (int16_t)((int)xkv_get(b, 8) - 1); if (f->book[i][k] >= (int)s->nbook) return -1; }
    }
    f->mult = xkv_get(b, 2) + 1; const uint32_t bits = xkv_get(b, 4); f->x[0] = 0; f->x[1] = 1u << bits; f->n = 2;
    for (uint32_t i = 0; i < f->parts; i++) for (uint32_t k = 0; k < f->dim[f->cls[i]]; k++) { if (f->n == 256) return -1; f->x[f->n++] = xkv_get(b, bits); }
    for (uint32_t i = 0; i < f->n; i++) { uint32_t at = i; while (at && f->x[f->order[at - 1]] > f->x[i]) { f->order[at] = f->order[at - 1]; at--; } f->order[at] = i; }
    for (uint32_t i = 1; i < f->n; i++) if (f->x[f->order[i]] == f->x[f->order[i - 1]]) return -1;
    for (uint32_t i = 2; i < f->n; i++) { uint32_t lo = 0, hi = 1; for (uint32_t k = 0; k < i; k++) { if (f->x[k] < f->x[i] && f->x[k] > f->x[lo]) lo = k; if (f->x[k] > f->x[i] && f->x[k] < f->x[hi]) hi = k; } f->low[i] = lo; f->high[i] = hi; }
    return 0;
}
static int xkv_setup(XkvState *s, const uint8_t *p, uint64_t n) {
    XkvBits bits = {p, n * 8, 56}, *b = &bits; if (n < 8 || memcmp(p, "\5vorbis", 7)) return -1;
    s->nbook = xkv_get(b, 8) + 1; s->book = (XkvBook *)calloc(s->nbook, sizeof *s->book); if (!s->book) return -1;
    for (uint32_t i = 0; i < s->nbook; i++) if (xkv_book(b, &s->book[i])) return -1;
    for (uint32_t i = xkv_get(b, 6) + 1; i; i--) if (xkv_get(b, 16)) return -1;
    s->nfloor = xkv_get(b, 6) + 1; s->floor = (XkvFloor *)calloc(s->nfloor, sizeof *s->floor); if (!s->floor) return -1;
    for (uint32_t i = 0; i < s->nfloor; i++) if (xkv_floor(s, b, &s->floor[i])) return -1;
    s->nres = xkv_get(b, 6) + 1; s->res = (XkvResidue *)calloc(s->nres, sizeof *s->res); if (!s->res) return -1;
    for (uint32_t i = 0; i < s->nres; i++) {
        XkvResidue *r = &s->res[i]; uint8_t has[64]; r->type = xkv_get(b, 16); r->begin = xkv_get(b, 24); r->end = xkv_get(b, 24); r->size = xkv_get(b, 24) + 1; r->classes = xkv_get(b, 6) + 1; r->book = xkv_get(b, 8);
        if (r->type > 2 || r->end < r->begin || r->book >= s->nbook) return -1;
        for (uint32_t k = 0; k < r->classes; k++) { const uint32_t lo = xkv_get(b, 3); has[k] = (uint8_t)(lo | (xkv_get(b, 1) ? xkv_get(b, 5) << 3 : 0)); }
        for (uint32_t k = 0; k < r->classes; k++) for (uint32_t q = 0; q < 8; q++) { r->books[k][q] = -1; if (has[k] >> q & 1) { r->books[k][q] = (int16_t)xkv_get(b, 8); if (r->books[k][q] >= (int)s->nbook || !s->book[r->books[k][q]].vec) return -1; } }
    }
    s->nmap = xkv_get(b, 6) + 1; s->map = (XkvMap *)calloc(s->nmap, sizeof *s->map); if (!s->map) return -1;
    for (uint32_t i = 0; i < s->nmap; i++) {
        XkvMap *m = &s->map[i]; if (xkv_get(b, 16)) return -1;
        m->submaps = xkv_get(b, 1) ? xkv_get(b, 4) + 1 : 1; m->steps = xkv_get(b, 1) ? xkv_get(b, 8) + 1 : 0; const uint32_t w = xkv_width(s->ch - 1);
        for (uint32_t k = 0; k < m->steps; k++) { const uint32_t u = xkv_get(b, w), v = xkv_get(b, w); if (u == v || u >= s->ch || v >= s->ch || k > 255) return -1; m->mag[k] = (uint8_t)u; m->ang[k] = (uint8_t)v; }
        if (xkv_get(b, 2)) return -1;
        if (m->submaps > 1) for (uint32_t k = 0; k < s->ch; k++) { m->mux[k] = (uint8_t)xkv_get(b, 4); if (m->mux[k] >= m->submaps) return -1; }
        for (uint32_t k = 0; k < m->submaps; k++) { xkv_get(b, 8); m->floor[k] = (uint8_t)xkv_get(b, 8); m->residue[k] = (uint8_t)xkv_get(b, 8); if (m->floor[k] >= s->nfloor || m->residue[k] >= s->nres) return -1; }
    }
    s->nmode = xkv_get(b, 6) + 1;
    for (uint32_t i = 0; i < s->nmode; i++) { s->big[i] = (uint8_t)xkv_get(b, 1); if (xkv_get(b, 32)) return -1; s->mapof[i] = (uint8_t)xkv_get(b, 8); if (s->mapof[i] >= s->nmap) return -1; }
    return b->at < b->n && xkv_get(b, 1) ? 0 : -1;
}
static int xkv_start(XkvState *s, const uint8_t *head, uint64_t nhead, const uint8_t *setup, uint64_t nsetup) {
    if (nhead < 30 || memcmp(head, "\1vorbis", 7) || xg_l32(head + 7)) return -1;
    s->ch = head[11]; s->rate = xg_l32(head + 12); s->size[0] = 1u << (head[28] & 15); s->size[1] = 1u << (head[28] >> 4);
    if (!s->ch || !s->rate || s->size[0] < 64 || s->size[1] > 8192 || s->size[0] > s->size[1] || xkv_setup(s, setup, nsetup)) return -1;
    const size_t half = s->size[1] / 2; s->x = (float *)calloc(half * s->ch * 4 + half, sizeof(float)); if (!s->x) return -1;
    s->y = s->x + half * s->ch; s->old = s->y + 2 * half * s->ch; s->room = s->old + half * s->ch;
    for (int k = 0; k < 2; k++) {
        const uint32_t h = s->size[k] / 2; s->rise[k] = (float *)malloc(h * sizeof(float)); if (!s->rise[k] || xk_imdct_plan(&s->t[k], h)) return -1;
        for (uint32_t i = 0; i < h; i++) { const double q = sin(XK_PI / 2 * (i + 0.5) / h); s->rise[k][i] = (float)sin(XK_PI / 2 * q * q); }
    }
    return 0;
}

/* the first kind of floor: a curve out of cosines. Multiplies x with it; 0: there was none */
static int xkv_floor0(const XkvState *s, const XkvFloor *f, XkvBits *b, float *curve, uint32_t h) {
    const uint32_t amp = xkv_get(b, f->ampbits); if (!amp) return 0;
    const uint32_t q = xkv_get(b, xkv_width(f->nbooks)); if (q >= f->nbooks) return 0;
    const XkvBook *k = &s->book[f->books[q]]; float co[256 + 1]; uint32_t n = 0; float last = 0;
    while (n < f->ncoef) { const int32_t e = xkv_entry(k, b); if (e < 0) return 0; const uint32_t was = n; for (uint32_t i = 0; i < k->dim && n < f->ncoef; i++) co[n++] = k->vec[(size_t)e * k->dim + i] + last; last = co[n - 1]; if (n == was) return 0; }
    for (uint32_t i = 0; i < n; i++) co[i] = 2 * cosf(co[i]);
    const double top = 13.1 * atan(0.00074 * f->rate / 2) + 2.24 * atan(0.0000000185 * (double)f->rate * f->rate / 4) + 0.0001 * f->rate / 2; uint32_t before = UINT32_MAX; float v = 0;
    for (uint32_t i = 0; i < h; i++) {
        const double hz = (double)f->rate * i / (2.0 * h), bark = 13.1 * atan(0.00074 * hz) + 2.24 * atan(0.0000000185 * hz * hz) + 0.0001 * hz; uint32_t m = (uint32_t)(bark * f->map / top); if (m >= f->map) m = f->map - 1;
        if (m != before) {
            const double w = 2 * cos(XK_PI * m / f->map); double p = 1, r = 1; for (uint32_t j = 0; j < n; j++) { const double d = co[j] - w; if (j & 1) p *= d * d; else r *= d * d; }
            if (n & 1) { p *= 1 - w * w / 4; r /= 4; } else { p *= (1 - w / 2) / 2; r *= (1 + w / 2) / 2; }
            v = (float)exp(0.11512925 * ((double)amp * f->ampoff / ((ldexp(1, (int)f->ampbits) - 1) * sqrt(p + r)) - f->ampoff)); before = m;
        }
        curve[i] = v;
    }
    return 1;
}
/* the second kind: points joined by lines, on a scale of loudness */
static int xkv_floor1(const XkvState *s, const XkvFloor *f, XkvBits *b, float *curve, uint32_t h) {
    static const uint16_t ranges[4] = {256, 128, 86, 64}; int32_t y[256]; uint8_t set[256] = {1, 1}; const int32_t range = ranges[f->mult - 1]; if (!xkv_get(b, 1)) return 0;
    const uint32_t w = xkv_width((uint32_t)range - 1); uint32_t at = 2; y[0] = (int32_t)xkv_get(b, w); y[1] = (int32_t)xkv_get(b, w);
    for (uint32_t i = 0; i < f->parts; i++) {
        const uint32_t c = f->cls[i], bits = f->sub[c]; int32_t v = 0; if (bits && (v = xkv_entry(&s->book[f->master[c]], b)) < 0) return 0;
        for (uint32_t k = 0; k < f->dim[c]; k++) { const int book = f->book[c][(uint32_t)v & ((1u << bits) - 1u)]; v >>= bits; int32_t e = 0; if (book >= 0 && (e = xkv_entry(&s->book[book], b)) < 0) return 0; y[at++] = e; }
    }
    for (uint32_t i = 2; i < f->n; i++) {                            /* each point says how far it lies from the line between its neighbours */
        const uint32_t lo = f->low[i], hi = f->high[i]; const int32_t dy = y[hi] - y[lo], dx = (int32_t)(f->x[hi] - f->x[lo]), off = (dy < 0 ? -dy : dy) * (int32_t)(f->x[i] - f->x[lo]) / dx, guess = dy < 0 ? y[lo] - off : y[lo] + off, v = y[i];
        const int32_t above = range - guess, below = guess, room = 2 * (above < below ? above : below); set[i] = v != 0;
        if (!v) { y[i] = guess; continue; }
        set[lo] = set[hi] = 1;
        int32_t r = v >= room ? (above > below ? v - below + guess : guess - v + above - 1) : v & 1 ? guess - (v + 1) / 2 : guess + v / 2;
        y[i] = r < 0 ? 0 : r >= range ? range - 1 : r;
    }
    uint32_t x0 = 0; int32_t y0 = (y[0] < range ? y[0] : range - 1) * (int32_t)f->mult;
    for (uint32_t i = 1; i < f->n; i++) {
        const uint32_t k = f->order[i]; if (!set[k]) continue;
        const uint32_t x1 = f->x[k]; const int32_t y1 = (y[k] < range ? y[k] : range - 1) * (int32_t)f->mult, dx = (int32_t)(x1 - x0), dy = y1 - y0, whole = dy / dx, sy = dy < 0 ? whole - 1 : whole + 1, rest = abs(dy) - abs(whole) * dx; int32_t v = y0, err = 0;
        for (uint32_t x = x0; x < x1 && x < h; x++) { if (x > x0) { err += rest; if (err >= dx) { err -= dx; v += sy; } else v += whole; } curve[x] = xkv_db[v & 255]; }
        x0 = x1; y0 = y1;
    }
    for (uint32_t x = x0; x < h; x++) curve[x] = xkv_db[y0 & 255];
    return 1;
}
/* what is left of the lines once the floor is taken off: in parts, in up to eight passes */
static int xkv_residue(const XkvState *s, const XkvResidue *r, XkvBits *b, float *const *v, const uint8_t *skip, uint32_t ch, uint32_t h) {
    const uint32_t woven = r->type == 2 ? ch : 1, all = h * woven, rows = r->type == 2 ? 1 : ch; const uint32_t from = r->begin < all ? r->begin : all, to = r->end < all ? r->end : all, parts = (to - from) / r->size; const XkvBook *cb = &s->book[r->book];
    if (r->type == 2) { uint32_t any = 0; for (uint32_t c = 0; c < ch; c++) any |= !skip[c]; if (!any) return 0; }
    if (!parts) return 0;
    uint8_t *cls = (uint8_t *)calloc((size_t)parts + cb->dim, rows); if (!cls) return -1;
    const size_t line = (size_t)parts + cb->dim;
    for (uint32_t pass = 0; pass < 8; pass++) for (uint32_t at = 0; at < parts;) {
        if (!pass) for (uint32_t c = 0; c < rows; c++) if (r->type == 2 || !skip[c]) {
            int32_t e = xkv_entry(cb, b); if (e < 0) goto done;
            for (uint32_t i = cb->dim; i--;) { cls[c * line + at + i] = (uint8_t)((uint32_t)e % r->classes); e = (int32_t)((uint32_t)e / r->classes); }
        }
        for (uint32_t i = 0; i < cb->dim && at < parts; i++, at++) for (uint32_t c = 0; c < rows; c++) {
            if (r->type != 2 && skip[c]) continue;
            const int book = r->books[cls[c * line + at]][pass]; if (book < 0) continue;
            const XkvBook *k = &s->book[book]; const uint32_t begin = from + at * r->size, d = k->dim;
            if (!r->type) { const uint32_t step = r->size / d; for (uint32_t q = 0; q < step; q++) { const int32_t e = xkv_entry(k, b); if (e < 0) goto done; const float *z = k->vec + (size_t)e * d; for (uint32_t j = 0; j < d; j++) v[c][begin + q + j * step] += z[j]; } }
            else for (uint32_t q = 0; q < r->size; q += d) {
                const int32_t e = xkv_entry(k, b); if (e < 0) goto done;
                const float *z = k->vec + (size_t)e * d; const uint32_t m = d < r->size - q ? d : r->size - q;
                if (woven == 1) for (uint32_t j = 0; j < m; j++) v[c][begin + q + j] += z[j];
                else for (uint32_t j = 0; j < m; j++) { const uint32_t w = begin + q + j; v[w % ch][w / ch] += z[j]; }
            }
        }
    }
done:
    free(cls); return 0;
}
/* one packet: its moments go behind o */
static void xkv_packet(XkvState *s, const uint8_t *p, uint64_t n, XkOut *o) {
    XkvBits bits = {p, n * 8, 0}, *b = &bits; if (!n || xkv_get(b, 1)) return;
    const uint32_t mode = xkv_get(b, xkv_width(s->nmode - 1)); if (mode >= s->nmode) return;
    const uint32_t big = s->big[mode], size = s->size[big], h = size / 2, half = s->size[1] / 2; const uint32_t before = big ? xkv_get(b, 1) : 0, after = big ? xkv_get(b, 1) : 0; const XkvMap *m = &s->map[s->mapof[mode]];
    uint8_t quiet[256], none[256]; float *curve = s->y;              /* the floors lie where the sound will be */
    for (uint32_t c = 0; c < s->ch; c++) { const XkvFloor *f = &s->floor[m->floor[m->mux[c]]]; float *q = curve + (size_t)c * 2 * half; quiet[c] = none[c] = (uint8_t)!(f->type ? xkv_floor1(s, f, b, q, h) : xkv_floor0(s, f, b, q, h)); }
    for (uint32_t k = 0; k < m->steps; k++) if (!none[m->mag[k]] || !none[m->ang[k]]) none[m->mag[k]] = none[m->ang[k]] = 0;
    memset(s->x, 0, (size_t)half * s->ch * sizeof(float));
    for (uint32_t k = 0; k < m->submaps; k++) {
        float *v[256]; uint8_t skip[256]; uint32_t ch = 0; for (uint32_t c = 0; c < s->ch; c++) if (m->mux[c] == k) { v[ch] = s->x + (size_t)c * half; skip[ch++] = none[c]; }
        if (ch && xkv_residue(s, &s->res[m->residue[k]], b, v, skip, ch, h)) { o->full = 1; return; }
    }
    for (uint32_t k = m->steps; k--;) {
        float *u = s->x + (size_t)m->mag[k] * half, *a = s->x + (size_t)m->ang[k] * half;
        for (uint32_t i = 0; i < h; i++) { const float x = u[i], y = a[i]; if (x > 0) { if (y > 0) a[i] = x - y; else { a[i] = x; u[i] = x + y; } } else if (y > 0) a[i] = x + y; else { a[i] = x; u[i] = x - y; } }
    }
    const uint32_t lr = big && !before ? s->size[0] / 2 : h, rr = big && !after ? s->size[0] / 2 : h, was = s->nold, give = was ? was / 2 + h / 2 : 0; const float *left = s->rise[lr == half], *right = s->rise[rr == half];
    if (s->size[0] == s->size[1]) left = right = s->rise[0];
    float *to = give ? xk_more(o, give) : NULL; if (give && !to) return;
    for (uint32_t c = 0; c < s->ch; c++) {
        float *x = s->x + (size_t)c * half, *y = s->y + (size_t)c * 2 * half, *old = s->old + (size_t)c * half;
        if (quiet[c]) memset(y, 0, size * sizeof *y);
        else { for (uint32_t i = 0; i < h; i++) x[i] *= y[i]; xk_imdct(&s->t[big], x, y, s->room); }
        const uint32_t l0 = h / 2 - lr / 2, r0 = h + h / 2 - rr / 2;
        for (uint32_t i = 0; i < l0; i++) y[i] = 0;
        for (uint32_t i = 0; i < lr; i++) y[l0 + i] *= left[i];
        for (uint32_t i = 0; i < rr; i++) y[r0 + i] *= right[rr - 1 - i];
        for (uint32_t i = r0 + rr; i < size; i++) y[i] = 0;
        for (uint32_t i = 0; i < give; i++) { float v = i < was ? old[i] : 0; const int64_t at = (int64_t)i + h / 2 - was / 2; if (at >= 0 && at < (int64_t)h) v += y[at]; to[(size_t)i * s->ch + c] = v; }
        memcpy(old, y + h, h * sizeof *old);
    }
    s->nold = h;
}
