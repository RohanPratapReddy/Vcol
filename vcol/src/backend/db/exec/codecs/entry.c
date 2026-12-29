/* codecs/entry.c - from a file to its sound: finds the packets of the first sound track and gives them to their decoder. */

static int xk_vorbis(const XkFeed *f, const uint8_t *p, uint64_t n, XkOut *o) {
    const uint8_t *head = NULL, *setup = NULL; uint64_t nh = 0, ns = 0, first = 3;
    if (f->t.conf) {                                                 /* Matroska: the three heads in one piece, two sizes before them */
        const uint8_t *b = f->t.conf; const uint64_t m = f->t.nconf; uint64_t at = 1, size[2] = {0, 0}; if (!m || b[0] != 2) return -1;
        for (int k = 0; k < 2; k++) while (at < m) { size[k] += b[at]; if (b[at++] != 255) break; }
        if (at >= m || size[0] > m - at || size[1] > m - at - size[0]) return -1;
        head = b + at; nh = size[0]; setup = head + size[0] + size[1]; ns = m - at - size[0] - size[1]; first = 0;
    } else { if (f->k.n < 4) return -1; head = xk_packet(f, 0, p, n, &nh); setup = xk_packet(f, 2, p, n, &ns); }
    XkvState *s = (XkvState *)calloc(1, sizeof *s); if (!s) return -2;
    if (xkv_start(s, head, nh, setup, ns)) { xkv_free(s); return -1; }
    o->ch = s->ch; o->rate = s->rate; for (uint64_t k = first; k < f->k.n && !o->full; k++) { uint64_t len; const uint8_t *q = xk_packet(f, k, p, n, &len); xkv_packet(s, q, len, o); }
    xkv_free(s); if (f->end > 0 && (uint64_t)f->end < o->n) o->n = (uint64_t)f->end;
    return 0;
}
/* 0 fine, -1 damaged, -2 said already, -3 packed in a way that is not read here */
static int xk_sound(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, XSnd *o) {
    XkOut w = {0}; XkFeed f; int rc = 0;
    if (!strcmp(i->format, "mp3")) { rc = xkm_read(p, n, &w); if (rc && !w.full) { free(w.v); return -1; } return xk_out(c, &w, o); }
    if (!strcmp(i->format, "aac")) return xad_sound(c, p, n, i, NULL, "aac", o);      /* no decoder for it is part of Vcol */
    if (!strcmp(i->format, "avi")) {                            /* MP3 in AVI: its pieces, one behind the other */
        memset(&f, 0, sizeof f); uint64_t b, len; if (!i->sound || strcmp(i->sound, "mp3")) return -3;
        for (uint64_t at = 12; xfo_avi_next(p, n, &at, 'w', &b, &len);) wjb_put(&f.room, p + b, len);
        if (!f.room.p) rc = -1; else rc = xkm_read(f.room.p, f.room.n, &w);
    } else {
        rc = xk_feed(p, n, i, 2, &f); const char *codec = f.t.codec;
        if (rc == -1 && i->kind == XG_VIDEO && !f.k.n) { xk_feed_free(&f); x_no(c, VU_E_DATA, "this film has no sound"); return -2; }
        if (rc) codec = "";                                          /* what is wrong is told below */
        else if (!strcmp(codec, "vorbis")) rc = xk_vorbis(&f, p, n, &w);
        else if (!strcmp(codec, "mp3") || !strcmp(codec, "flac")) {
            WJBuf b = {0}; const int flac = codec[0] == 'f'; const uint64_t skip = flac && f.t.entry ? 4 : 0;        /* MP4 puts four bytes before the blocks of FLAC, Matroska keeps "fLaC" */
            if (flac) { if (!f.t.conf || f.t.nconf < skip + 4) rc = -1; else { if (skip) wjb_put(&b, "fLaC", 4); wjb_put(&b, f.t.conf + skip, f.t.nconf - skip); } }
            for (uint64_t k = 0; k < f.k.n && !rc; k++) { uint64_t len; const uint8_t *q = xk_packet(&f, k, p, n, &len); wjb_put(&b, q, len); }
            if (!b.p) rc = -1;
            if (!rc && !flac) rc = xkm_read(b.p, b.n, &w);
            if (!rc && flac) { XgInfo in; rc = xg_info(b.p, b.n, &in) || strcmp(in.format, "flac") ? -1 : xfo_flac(c, b.p, b.n, &in, o); free(b.p); xk_feed_free(&f); return rc; }
            free(b.p);
        } else if (f.t.entry && f.t.ch && (!strcmp(codec, "pcm") || !strcmp(codec, "ulaw") || !strcmp(codec, "alaw"))) {
            const char *e = (const char *)f.t.entry + 4; const int law = codec[0] != 'p'; const uint32_t bits = law ? 8 : !memcmp(e, "in24", 4) ? 24 : !memcmp(e, "in32", 4) || !memcmp(e, "fl32", 4) ? 32 : !memcmp(e, "fl64", 4) ? 64 : f.t.bits, kind = codec[0] == 'u' ? 2 : codec[0] == 'a' ? 3 : e[0] == 'f' ? 1 : 0;
            WJBuf b = {0}; const XSnd as = {.file = 1}; if (!memcmp(e, "lpcm", 4) || (bits != 8 && bits != 16 && bits != 24 && bits != 32 && bits != 64)) { xk_feed_free(&f); return -3; }
            const uint64_t each = (uint64_t)f.t.ch * bits / 8; uint64_t from = 0;
            for (uint64_t k = 0; k < f.k.n; k++) {                   /* a size of 1 means one moment: its real place follows from the first of its heap */
                const XtaPacket *q = &f.k.v[k]; if (!k || q->at != q[-1].at + 1) from = k;
                const uint64_t at = q->size == 1 && each > 1 ? f.k.v[from].at + (k - from) * each : q->at; uint64_t len = q->size == 1 ? each : q->size; if (at >= n) break;
                if (len > n - at) len = n - at;
                wjb_put(&b, p + at, len);
            }
            const uint64_t all = b.n / each; if (!all) rc = -1; else if (xg_wave(c, all, f.t.ch, &as, o)) rc = -2; else { o->rate = f.t.rate; xfo_samples(b.p, all * f.t.ch, bits, (int)kind, memcmp(e, "sowt", 4) != 0, o->v); }
            free(b.p); xk_feed_free(&f); return rc;
        } else { rc = xad_sound(c, p, n, i, &f, codec, o); xk_feed_free(&f); return rc; }
    }
    xk_feed_free(&f); if (rc) { free(w.v); if (rc == -2 || w.full) { x_big(c); return -2; } return rc; }
    return xk_out(c, &w, o);
}

/* ---------------------------------------------------------------- films */

/* Only films whose pictures are JPEG files are read here. Everything else (H.264, H.265, VP8, VP9, AV1) has no decoder in Vcol, because others claim patents on them: it goes to an add-on, if the user has one */
static int xk_by_time(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
/* the times of all pictures that are seen, in order; free(). NULL: none, or no memory */
static double *xk_times(const XkFeed *f, uint64_t *many) {
    double *t = (double *)malloc((size_t)(f->k.n + 1) * sizeof *t); *many = 0; if (!t) return NULL;
    for (uint64_t k = 0; k < f->k.n; k++) if (f->k.v[k].pts > -1e-4) t[(*many)++] = f->k.v[k].pts;      /* what lies before the beginning is only there for the decoder */
    if (!*many) for (uint64_t k = 0; k < f->k.n; k++) t[(*many)++] = f->k.v[k].pts;
    if (!*many) { free(t); return NULL; }
    qsort(t, (size_t)*many, sizeof *t, xk_by_time); return t;
}
/* pictures from, from + step ... below to. 0 fine, -1 damaged, -2 said already, -3 not read here */
static int xk_film(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, int64_t from, int64_t to, int64_t step, XGim *o) {
    XkFeed f; int rc = xk_feed(p, n, i, 1, &f); uint64_t all = 0; double *t = NULL; uint8_t *have; const XGim as = {.film = 1, .file = 1, .top = 255, .whole = 1};
    if (rc) { xk_feed_free(&f); if (rc == -2) x_big(c); return rc; }
    if (!(t = xk_times(&f, &all))) { xk_feed_free(&f); x_big(c); return -2; }
    if (to > (int64_t)all) to = (int64_t)all;
    const uint32_t w = f.t.w ? f.t.w : i->w, h = f.t.h ? f.t.h : i->h; if (from < 0 || from >= to || step < 1) { free(t); xk_feed_free(&f); x_no(c, VU_E_DATA, "no picture of the film would be left"); return -2; }
    if (strcmp(f.t.codec, "mjpeg")) { rc = xad_film(c, p, n, i, &f, t, all, from, to, step, o); free(t); xk_feed_free(&f); return rc; }
    const uint64_t many = (uint64_t)((to - from + step - 1) / step); uint64_t k = 0, got = 0;
    if (many > UINT32_MAX || xg_new(c, &as, w, h, 3, (uint32_t)many, o)) { free(t); xk_feed_free(&f); if (!c->code) x_big(c); return -2; }
    o->fps = i->fps > 0 ? i->fps : all > 1 && t[all - 1] > t[0] ? (double)(all - 1) / (t[all - 1] - t[0]) : 0; const uint64_t each = (uint64_t)w * h * 3;
    if (!(have = (uint8_t *)xm_get(c->mem, many))) { free(t); xk_feed_free(&f); x_big(c); return -2; }
    memset(have, 0, (size_t)many);
    int bad = 0; for (; k < f.k.n && got < many && !rc; k++) {
        uint64_t len; const uint8_t *q = xk_packet(&f, k, p, n, &len); const double pts = f.k.v[k].pts; if (pts < t[0]) continue;
        uint64_t at = 0; while (at < all && t[at] < pts) at++;
        const int64_t d = (int64_t)at - from; if (d < 0 || d % step || d / step >= (int64_t)many || have[d / step]) continue;
        XgInfo in; XGim one = {0}; if (xg_info(q, len, &in) || strcmp(in.format, "jpeg")) { bad = 1; continue; }
        const int r = xg_jpeg(c, q, len, &in, &one); if (r == -2) rc = -2; else if (r || one.w != w || one.h != h || one.ch != 3) bad = 1; else { memcpy(xi_at(o, (uint32_t)(d / step), 0, 0), one.v, (size_t)each * 8); have[d / step] = 1; got++; }
    }
    free(t); xk_feed_free(&f); if (rc) return rc;
    if (!got) return -1;
    if (bad || got < many) {                         /* what could not be read shows the picture before it, or the first that there is */
        uint64_t first = 0; while (!have[first]) first++;
        for (uint64_t j = 0; j < many; j++) if (!have[j]) memcpy(xi_at(o, (uint32_t)j, 0, 0), xi_at(o, (uint32_t)(j ? j - 1 : first), 0, 0), (size_t)each * 8);
    }
    return 0;
}
/* VIDEO.FRAME, FRAME_AT, TRIM and TO_FRAMES of a film in MP4 or Matroska: only what is asked for is read */
static int xk_cut(XCtx *c, const XVal *a, uint32_t n, int how, XVal *o) {
    XgInfo i; if (xg_info(a->v.p, a->n, &i) || i.kind != XG_VIDEO || (strcmp(i.format, "mp4") && strcmp(i.format, "mov") && strcmp(i.format, "webm") && strcmp(i.format, "matroska"))) return 1;
    XkFeed f; uint64_t all = 0; const int bad = xk_feed(a->v.p, a->n, &i, 1, &f); double *t = bad ? NULL : xk_times(&f, &all); const double span = t && all > 1 ? t[all - 1] - t[0] : 0; free(t); xk_feed_free(&f); if (!all) return 1;
    const double fps = i.fps > 0 ? i.fps : span > 0 ? (double)(all - 1) / span : 25, count = (double)all; double v[3] = {0, count, 1}; int64_t from = 0, to, step = 1; XGim g;
    if (how == XF_FRAME) { if (xq_int(c, &a[1], 0, (int64_t)all - 1, &from)) return -1; to = from + 1; }
    else if (how == XF_AT) { if (xl_float(c, &a[1], v)) return -1; if (!(v[0] >= 0 && v[0] * fps < count)) return x_no(c, VU_E_DATA, "the film is %g seconds long", count / fps); from = (int64_t)floor(xl_cut(v[0] * fps)); to = from + 1; }
    else {
        if (how == XF_TRIM) v[1] = count / fps;
        if (xi_more(c, a, n, 1, v, how == XF_TRIM ? 2 : 3)) return -1;
        if (how == XF_TRIM) { v[0] = ceil(v[0] * fps - 1e-6); v[1] = ceil(v[1] * fps - 1e-6); } else { if (!(v[2] >= 1)) return x_no(c, VU_E_DATA, "the step is a number from 1"); v[0] = trunc(v[0]); v[1] = ceil(v[1]); step = v[2] < count ? (int64_t)v[2] : (int64_t)all; }
        from = v[0] > 0 ? v[0] < count ? (int64_t)v[0] : (int64_t)all : 0; to = v[1] > 0 ? v[1] < count ? (int64_t)v[1] : (int64_t)all : 0; if (from >= to) return x_no(c, VU_E_DATA, "no picture of the film would be left");
    }
    const int rc = xk_film(c, a->v.p, a->n, &i, from, to, step, &g); if (rc == -3) return x_no(c, VU_E_UNSUPPORTED, "the pictures of this %s file are packed as %s in a way that is not read here", i.format, i.codec ? i.codec : "something unknown");
    if (rc) return rc == -2 ? -1 : x_no(c, VU_E_DATA, "the %s file is damaged", i.format);
    if (how == XF_FRAME || how == XF_AT) g.film = 0;
    if (how == XF_TO) g.file = 0;
    return xg_give(c, &g, o);
}
