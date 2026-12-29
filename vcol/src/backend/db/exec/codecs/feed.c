/* codecs/feed.c - the packets of the first sound or picture track of a file, one after the other. */
typedef struct { const uint8_t *base; XtaPackets k; WJBuf room; XtaTrack t; uint32_t kind; int64_t end; } XkFeed;      /* base: what the places in k count from; end: the moments that count, -1 unknown */
static void xk_feed_free(XkFeed *f) { free(f->k.v); free(f->room.p); }
static int xk_feed_ogg(const uint8_t *p, uint64_t n, XkFeed *f) {    /* the packets of the first stream, put together from its pages */
    uint32_t serial = 0; int open = 0, any = 0; uint64_t from = 0; f->end = -1;
    for (uint64_t at = 0; at < n && n - at >= 27;) {
        if (memcmp(p + at, "OggS", 4)) { at++; continue; }
        const uint32_t segs = p[at + 26], own = xg_l32(p + at + 14); uint64_t d = at + 27 + segs, len = 0; if (d > n) break;
        for (uint32_t k = 0; k < segs; k++) len += p[at + 27 + k];
        if (!any) { serial = own; any = 1; }
        if (own != serial || len > n - d) { at = len > n - d ? at + 4 : d + len; continue; }
        if (!(p[at + 5] & 1) && open) { f->room.n = from; open = 0; }                      /* the end of a packet is lost */
        for (uint32_t k = 0; k < segs; k++) {
            const uint32_t m = p[at + 27 + k]; if (!open) { from = f->room.n; open = 1; }
            wjb_put(&f->room, p + d, m); d += m;
            if (m < 255) { const XtaPacket q = {0, 0, 0, from, f->room.n - from, 1}; open = 0; if (xta_packet(&f->k, &q)) return -2; }
        }
        const uint64_t g = xg_l32(p + at + 6) | (uint64_t)xg_l32(p + at + 10) << 32; if (g != UINT64_MAX && g < (uint64_t)INT64_MAX) f->end = (int64_t)g;
        at = d;
    }
    f->base = f->room.p;
    if (f->k.n > 2 && f->k.v[0].size >= 19 && !memcmp(f->base + f->k.v[0].at, "OpusHead", 8)) {      /* the first packet is for the decoder, the second one has the tags */
        const uint8_t *h = f->base + f->k.v[0].at; f->t.conf = h; f->t.nconf = f->k.v[0].size; f->t.type = 2; f->t.ch = h[9]; f->t.rate = 48000; f->t.start = xg_l16(h + 10) / 48000.0;
        if (f->end > 0) f->t.lasts = fmax(0, (double)f->end / 48000 - f->t.start);
        f->end = -1; f->k.n -= 2; memmove(f->k.v, f->k.v + 2, (size_t)f->k.n * sizeof *f->k.v);
    }
    return f->k.n ? 0 : -1;
}
static int xk_feed(const uint8_t *p, uint64_t n, const XgInfo *i, uint32_t type, XkFeed *f) {       /* 0 fine, -1 damaged or nothing there, -2 no memory */
    memset(f, 0, sizeof *f); f->k.most = UINT64_MAX; f->base = p; f->end = -1; f->t.codec = "other";
    if (!strcmp(i->format, "ogg")) { f->t.codec = i->codec; return type == 2 ? xk_feed_ogg(p, n, f) : -1; }
    if (!strcmp(i->format, "matroska") || !strcmp(i->format, "webm")) {
        XtaTrack *t = (XtaTrack *)malloc(XTA_TRACKS * sizeof *t); if (!t) return -2;
        const uint32_t many = xta_mkv(p, n, t, 0, NULL); uint32_t k = 0; while (k < many && t[k].type != type) k++;
        if (k == many) { free(t); return -1; }
        f->t = t[k]; xta_mkv(p, n, t, f->t.id, &f->k); free(t); return f->k.n ? 0 : -1;
    }
    if (n > 12 && !memcmp(p + 4, "ftyp", 4)) {
        XtaTrack *t = (XtaTrack *)malloc(XTA_TRACKS * sizeof *t); if (!t) return -2;
        const uint32_t many = xta_mp4_tracks(p, n, t); uint32_t k = 0; while (k < many && t[k].type != type) k++;
        if (k < many) { f->t = t[k]; xta_mp4_packets(p, n, &f->t, &f->k); for (uint64_t z = 0; z < f->k.n; z++) { f->k.v[z].pts -= f->t.start; f->k.v[z].dts -= f->t.start; } }
        free(t); return f->k.n ? 0 : -1;
    }
    return -1;
}
static const uint8_t *xk_packet(const XkFeed *f, uint64_t k, const uint8_t *p, uint64_t n, uint64_t *len) {     /* packet k; what would lie behind the file is cut off */
    const XtaPacket *q = &f->k.v[k]; const uint64_t all = f->base == p ? n : f->room.n; if (q->at > all) { *len = 0; return f->base; }
    *len = q->size < all - q->at ? q->size : all - q->at; return f->base + q->at;
}
static int xk_out(XCtx *c, XkOut *w, XSnd *o) {                       /* what the decoder made, as the numbers everything else works with */
    const XSnd as = {.file = 1}; int rc = 0;
    if (w->full) { x_no(c, VU_E_LIMIT, "the sound is too long, or there is not enough memory"); rc = -2; }
    else if (!w->n || !w->ch) rc = -1;
    else if (xg_wave(c, w->n, w->ch, &as, o)) rc = -2;
    if (!rc) { o->rate = w->rate; for (uint64_t k = 0; k < w->n * w->ch; k++) { const float v = w->v[k]; o->v[k] = isfinite(v) ? v : 0; } }
    free(w->v); w->v = NULL; return rc;
}

