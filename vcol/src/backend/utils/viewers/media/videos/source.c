/* source.c: from a film to its pictures. Part of ../media.c
 *
 * Read here: films whose pictures are JPEG files (AVI, MOV, MP4, Matroska), pictures that are not packed at all (AVI, Y4M), and GIF, APNG, WebP without loss and TIFF with several pages. A picture is read when somebody asks for it,
 * so the length of a film does not matter; only the last four are read whole. */
enum { MDF_JPEG = 1, MDF_PLAIN, MDF_Y4M, MDF_WHOLE };
enum { MDF_BGR = 1, MDF_YUYV, MDF_UYVY, MDF_I420, MDF_YV12, MDF_I422, MDF_I444, MDF_MONO };
typedef struct { uint64_t at, len; double t; } MdfPic;                /* where it lies in the file, and when it begins */
typedef struct { int kind, how, up; uint32_t w, h, ch, bits, deep; uint64_t n, cap; double fps, length; MdfPic *v; MdaRoom all; } MdfSrc;      /* how, up, deep: of pictures that are not packed: up: the first line is the last one; deep: bits of a point. n: pictures */
typedef struct { double a, b, len, fps; } MdfTime;                    /* second t of the film that is shown is second a + b * t of the file */

static void mdf_free(MdfSrc *s) { free(s->v); mdr_free(&s->all); memset(s, 0, sizeof *s); }
static void mdf_add(MdfSrc *s, uint64_t at, uint64_t len, double t) { if (s->n == s->cap) { s->cap = s->cap * 2 + 1024; s->v = (MdfPic *)edit_xrealloc(s->v, (size_t)s->cap * sizeof *s->v); } s->v[s->n++] = (MdfPic){at, len, t}; }

/* Many cameras leave out the codes that everybody knows; then they are put in. b: room for that. -> the whole JPEG file */
static const uint8_t *mdf_jpeg_full(const uint8_t *q, uint64_t *len, WJBuf *b) {
    uint64_t i = 0, x, y; int mark, own = 0; if (*len < 4 || q[0] != 0xFF || q[1] != 0xD8) return NULL;
    while ((mark = jp_marker(q, *len, &i, &x, &y)) > 0 && mark != 0xDA && mark != 0xD9) own |= mark == 0xC4;
    if (own) return q;
    uint8_t *dict = (uint8_t *)edit_xmalloc(JP_DICT + 8); jp_dict(dict); b->n = 0; wjb_put(b, "\xFF\xD8\xFF\xC4\x01\xA2", 6); wjb_put(b, dict + 51 * 128, 416); wjb_put(b, q + 2, *len - 2); free(dict); *len = b->n; return b->p;
}
/* 0: s says how the pictures lie, for AVI without packing */
static int mdf_plain(const uint8_t *p, uint64_t n, MdfSrc *s) {
    uint64_t at = 12, b, len; const uint8_t *name; int film = 0;
    for (uint64_t was = at; xfo_chunk(p, n, &at, &name, &b, &len); was = at) {
        if (!memcmp(name, "LIST", 4) && len >= 4) { if (!memcmp(p + b, "movi", 4)) return -1; at = was + 12; continue; }
        if (!memcmp(name, "strh", 4)) film = len >= 4 && !memcmp(p + b, "vids", 4);
        if (memcmp(name, "strf", 4) || !film || len < 40) continue;
        const int32_t h = (int32_t)xg_l32(p + b + 8); const uint8_t *cc = p + b + 16; s->w = xg_l32(p + b + 4); s->h = h < 0 ? 0u - (uint32_t)h : (uint32_t)h; s->up = h > 0; s->deep = xg_l16(p + b + 14); s->ch = 3; s->bits = 8;
        if (!xg_l32(cc)) s->how = s->deep == 24 || s->deep == 32 ? MDF_BGR : 0;
        else { s->up = 0; s->how = !memcmp(cc, "YUY2", 4) ? MDF_YUYV : !memcmp(cc, "UYVY", 4) ? MDF_UYVY : !memcmp(cc, "I420", 4) || !memcmp(cc, "IYUV", 4) ? MDF_I420 : !memcmp(cc, "YV12", 4) ? MDF_YV12 : 0; }
        return s->how && s->w && s->h && s->w <= MDI_SIDE && s->h <= MDI_SIDE ? 0 : -1;
    }
    return -1;
}
static uint64_t mdf_bytes(const MdfSrc *s) {                          /* of one picture that is not packed */
    const uint64_t w = s->w, h = s->h, half = (w + 1) / 2; switch (s->how) { case MDF_BGR: return (w * s->deep / 8 + 3) / 4 * 4 * h; case MDF_YUYV: case MDF_UYVY: return half * 4 * h; case MDF_I420: case MDF_YV12: return w * h + half * ((h + 1) / 2) * 2; case MDF_I422: return w * h + half * h * 2; case MDF_I444: return w * h * 3; default: return w * h; }
}
/* the head of a Y4M file: letters and values behind blanks. *at: behind it */
static int mdf_y4m_head(const uint8_t *p, uint64_t n, MdfSrc *s, uint64_t *at) {
    const uint8_t *end = n > 10 && !memcmp(p, "YUV4MPEG2 ", 10) ? (const uint8_t *)memchr(p, '\n', (size_t)(n < 1024 ? n : 1024)) : NULL; if (!end) return -1;
    char t[1024]; const size_t m = (size_t)(end - p); memcpy(t, p, m); t[m] = 0; s->how = MDF_I420; s->ch = 3; s->bits = 8; s->fps = 25;
    for (char *q = t + 10; *q; q += strcspn(q, " ")) {
        while (*q == ' ') q++;
        const size_t l = strcspn(q, " "); if (*q == 'W') s->w = (uint32_t)strtoul(q + 1, NULL, 10); else if (*q == 'H') s->h = (uint32_t)strtoul(q + 1, NULL, 10);
        else if (*q == 'F') { char *e; const double a = strtod(q + 1, &e), b = *e == ':' ? strtod(e + 1, NULL) : 1; if (a > 0 && b > 0) s->fps = a / b; }
        else if (*q == 'C') s->how = (l == 4 && !memcmp(q, "C420", 4)) || (l > 4 && (!memcmp(q, "C420jpeg", l) || !memcmp(q, "C420mpeg2", l) || !memcmp(q, "C420paldv", l))) ? MDF_I420 : l == 4 && !memcmp(q, "C422", 4) ? MDF_I422 : l == 4 && !memcmp(q, "C444", 4) ? MDF_I444 : l == 5 && !memcmp(q, "Cmono", 5) ? MDF_MONO : 0;
        if (!*q) break;
    }
    if (s->how == MDF_MONO) s->ch = 1;
    *at = m + 1; return s->how && s->w && s->h && s->w <= MDI_SIDE && s->h <= MDI_SIDE ? 0 : -1;
}
static int mdf_y4m(const uint8_t *p, uint64_t n, MdfSrc *s, int list) {      /* list 0: only count the pictures */
    uint64_t at; if (mdf_y4m_head(p, n, s, &at)) return -1;
    const uint64_t each = mdf_bytes(s); uint64_t many = 0;
    while (at < n && n - at > 6 && !memcmp(p + at, "FRAME", 5)) { const uint8_t *e = (const uint8_t *)memchr(p + at, '\n', (size_t)(n - at < 1024 ? n - at : 1024)); if (!e) break; at = (uint64_t)(e - p) + 1; if (n - at < each) break; if (list) mdf_add(s, at, each, (double)many / s->fps); many++; at += each; }
    s->n = many; return many ? 0 : -1;
}
static int mdf_know(const uint8_t *p, uint64_t n, XgInfo *f) {
    MdfSrc s; memset(&s, 0, sizeof s); if (mdf_y4m(p, n, &s, 0)) return -1;
    memset(f, 0, sizeof *f); f->format = "y4m"; f->codec = "raw"; f->kind = XG_VIDEO; f->w = s.w; f->h = s.h; f->ch = s.ch; f->bits = 8; f->fps = s.fps; f->frames = s.n; f->seconds = (double)s.n / s.fps; f->bytes = n; return 0;
}
/* 1: Vcol reads the pictures of this film */
static int mdf_can(const uint8_t *p, uint64_t n, const XgInfo *f) {
    static const char *const whole[] = {"gif", "apng", "webp", "tiff", "y4m"}; MdfSrc s; for (size_t k = 0; k < sizeof whole / sizeof *whole; k++) if (!strcmp(f->format, whole[k])) return 1;
    if (f->codec && !strcmp(f->codec, "mjpeg")) return 1;
    memset(&s, 0, sizeof s); return !strcmp(f->format, "avi") && !mdf_plain(p, n, &s);
}
static int mdf_get(const MdfSrc *s, const uint8_t *base, uint64_t n, uint64_t k, MdiPix *o, char *err, size_t errlen);
static int mdf_open(const uint8_t *p, uint64_t n, const XgInfo *f, MdfSrc *s, char *err, size_t errlen) {
    int rc = VU_OK; memset(s, 0, sizeof *s); s->fps = f->fps > 0 && isfinite(f->fps) && f->fps <= 1000 ? f->fps : !strcmp(f->format, "tiff") ? 1 : 25;      /* pages have no time: one in a second */
    if (!strcmp(f->format, "y4m")) { s->kind = MDF_Y4M; if (mdf_y4m(p, n, s, 1)) rc = vu_fail(err, errlen, VU_E_DATA, "this film is damaged"); }
    else if (!strcmp(f->format, "avi")) {
        const int plain = !mdf_plain(p, n, s); if (!plain) s->w = s->h = 0;      /* the pictures say it themselves */
        uint64_t at = 12, b, len, each = plain ? mdf_bytes(s) : 4; s->kind = plain ? MDF_PLAIN : MDF_JPEG; while (xfo_avi_next(p, n, &at, 'd', &b, &len)) if (len >= each) mdf_add(s, b, len, (double)s->n / s->fps);
    } else if (f->codec && !strcmp(f->codec, "mjpeg")) {
        XkFeed d; s->kind = MDF_JPEG; if (xk_feed(p, n, f, 1, &d) || d.base != p) rc = vu_fail(err, errlen, VU_E_DATA, "the pictures of this film cannot be found");
        else { const double from = d.k.n ? d.k.v[0].pts : 0; double end = 0; for (uint64_t k = 0; k < d.k.n; k++) { const XtaPacket *q = &d.k.v[k]; if (q->at < n && q->size <= n - q->at) { mdf_add(s, q->at, q->size, q->pts - from); end = q->pts - from + (q->len > 0 ? q->len : 1 / s->fps); } } s->length = end; }
        xk_feed_free(&d);
    } else {
        XMem m; XCtx c; XGim g; const XVal a = xv_bytes(XV_BYTES, p, n); memset(&m, 0, sizeof m); memset(&c, 0, sizeof c); m.max = MDA_ROOM; c.mem = &m; c.err = err; c.errlen = errlen; s->kind = MDF_WHOLE;
        if (n > MDA_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "a %s film of more than 1 GB is not read here", f->format); else if (xg_picture(&c, &a, &g)) rc = c.code ? c.code : VU_E_DATA;
        for (uint32_t k = 0; !rc && k < g.frames; k++) { MdiPix one; MdiIn in; memset(&one, 0, sizeof one); memset(&in, 0, sizeof in); in.p = p; in.n = n; in.err = err; in.errlen = errlen; in.format = f->format; in.o = &one; rc = mdi_of(&g, k, &in); free(in.line); if (!rc) rc = mdr_done(&one.r, err, errlen); if (!rc) rc = mdr_put(&s->all, one.r.p, one.r.n, err, errlen); s->w = one.w; s->h = one.h; s->ch = one.ch; s->bits = one.bits; s->n++; mdr_free(&one.r); }
        xm_free(&m); if (!rc) rc = mdr_done(&s->all, err, errlen);
    }
    if (!rc && !s->n) rc = vu_fail(err, errlen, VU_E_DATA, "there are no pictures in this film");
    if (!rc && s->kind == MDF_JPEG) { MdiPix one; if (!(rc = mdf_get(s, p, n, 0, &one, err, errlen))) { s->w = one.w; s->h = one.h; s->ch = one.ch; s->bits = one.bits; mdr_free(&one.r); } }
    if (!(s->length > 0)) s->length = (double)s->n / s->fps;
    if (rc) mdf_free(s);
    return rc;
}

/* the numbers of television (16 .. 235) -> red, green, blue */
static void mdf_rgb(int y, int u, int v, uint8_t *o) { const double l = 1.164384 * (y - 16), c[3] = {l + 1.596027 * (v - 128), l - 0.391762 * (u - 128) - 0.812968 * (v - 128), l + 2.017232 * (u - 128)}; for (int k = 0; k < 3; k++) o[k] = (uint8_t)(c[k] <= 0 ? 0 : c[k] >= 255 ? 255 : c[k] + 0.5); }
static void mdf_line(const MdfSrc *s, const uint8_t *q, uint32_t y, uint8_t *o) {
    const uint64_t w = s->w, h = s->h, half = (w + 1) / 2, i = s->up ? h - 1 - y : y;
    if (s->how == MDF_BGR) { const uint32_t b = s->deep / 8; const uint8_t *r = q + i * ((w * b + 3) / 4 * 4); for (uint64_t x = 0; x < w; x++, r += b, o += 3) { o[0] = r[2]; o[1] = r[1]; o[2] = r[0]; } return; }
    if (s->how == MDF_YUYV || s->how == MDF_UYVY) { const uint8_t *r = q + i * half * 4; const int l = s->how == MDF_UYVY; for (uint64_t x = 0; x < w; x++, o += 3) { const uint8_t *e = r + x / 2 * 4; mdf_rgb(e[2 * (x & 1) + (uint64_t)l], e[1 - l], e[3 - l], o); } return; }
    const uint8_t *r = q + i * w; if (s->how == MDF_MONO) { for (uint64_t x = 0; x < w; x++) { const double v = 1.164384 * (r[x] - 16); o[x] = (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5); } return; }
    const uint64_t cw = s->how == MDF_I444 ? w : half, tall = s->how == MDF_I420 || s->how == MDF_YV12 ? (h + 1) / 2 : h, ci = tall == h ? i : i / 2; const uint8_t *u = q + w * h + ci * cw, *v = u + cw * tall; if (s->how == MDF_YV12) { const uint8_t *t = u; u = v; v = t; }
    for (uint64_t x = 0; x < w; x++, o += 3) { const uint64_t c = cw == w ? x : x / 2; mdf_rgb(r[x], u[c], v[c], o); }
}
/* picture k. Free its room afterwards */
static int mdf_get(const MdfSrc *s, const uint8_t *base, uint64_t n, uint64_t k, MdiPix *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o); if (k >= s->n) k = s->n - 1;
    if (s->kind == MDF_WHOLE) { const uint64_t each = (uint64_t)s->w * s->h * s->ch * s->bits / 8; o->w = s->w; o->h = s->h; o->ch = s->ch; o->bits = s->bits; o->r.p = s->all.p + k * each; o->r.n = each; return VU_OK; }      /* it lies in the room of the film */
    const MdfPic *q = &s->v[k]; int rc; if (q->at > n || q->len > n - q->at) return vu_fail(err, errlen, VU_E_DATA, "this film is cut off");
    if (s->kind == MDF_JPEG) {
        WJBuf b = {NULL, 0, 0}; XgInfo f; uint64_t len = q->len; const uint8_t *j = mdf_jpeg_full(base + q->at, &len, &b);
        rc = !j || xg_info(j, len, &f) || strcmp(f.format, "jpeg") ? vu_fail(err, errlen, VU_E_DATA, "picture %llu of this film is damaged", VU_U(k + 1)) : mdi_open(j, len, &f, o, err, errlen); free(b.p);
        if (!rc && s->w && (o->w != s->w || o->h != s->h || o->ch != s->ch)) { mdr_free(&o->r); rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the pictures of this film are not all of one size"); }
        return rc;
    }
    MdiIn in; memset(&in, 0, sizeof in); in.p = base; in.n = n; in.err = err; in.errlen = errlen; in.format = "avi"; in.o = o; rc = mdi_begin(&in, s->w, s->h, s->ch, 8);
    for (uint32_t y = 0; y < s->h && !rc; y++) { mdf_line(s, base + q->at, y, in.line); rc = mdi_line(&in); }
    free(in.line); if (!rc) rc = mdr_done(&o->r, err, errlen);
    if (rc) mdr_free(&o->r);
    return rc;
}

/* ---- time. The film that is shown has mdf_many pictures, one every 1 / fps seconds; each is the one that stood in the middle of its time */
static uint64_t mdf_many(const MdfTime *t) { const double n = nearbyint(t->len * t->fps); return n < 1 ? 1 : (uint64_t)n; }
static uint64_t mdf_which(const MdfSrc *s, const MdfTime *t, uint64_t j) {
    const double x = t->a + t->b * ((double)j + 0.5) / t->fps; if (!(x > 0)) return 0;
    if (!s->v || s->kind == MDF_PLAIN || s->kind == MDF_Y4M) { const double k = floor(x * s->fps + 1e-6); return k >= (double)s->n ? s->n - 1 : (uint64_t)k; }
    uint64_t lo = 0, hi = s->n; while (hi - lo > 1) { const uint64_t mid = lo + (hi - lo) / 2; if (s->v[mid].t <= x + 1e-6) lo = mid; else hi = mid; }
    return lo;
}
static int mdf_timed(LpOpt *q, const char *what, const XVal *a, MdfTime *t) {
    const double x = mdi_n(&a[0]), y = a[1].t == XV_NULL ? t->len : mdi_n(&a[1]);
    if (!strcmp(what, "part")) { if (!(x >= 0) || !(y > x) || x >= t->len) return vu_fail(q->err, q->errlen, VU_E_ARG, "'from' and 'to' are seconds, 'to' lies behind 'from', and the film is %.3f seconds long", t->len); t->a += t->b * x; t->len = fmin(y, t->len) - x; }
    else if (!strcmp(what, "speed")) { if (!(x >= 0.1 && x <= 10)) return lp_bad(q, "by", "0.1 to 10"); t->b *= x; t->len /= x; }
    else if (!strcmp(what, "backwards")) { t->a += t->b * t->len; t->b = -t->b; }
    else { if (!(x >= 0.1 && x <= 240)) return lp_bad(q, "to", "0.1 to 240 pictures in a second"); t->fps = x; }
    return VU_OK;
}
