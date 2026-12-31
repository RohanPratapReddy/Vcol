/* write.c: a film into a file, one picture after the other, with its sound. Part of ../media.c
 *
 * AVI and MOV hold JPEG pictures and sound that is not packed: both formats and what is in them are old, open and free. If nothing was done to the pictures themselves (a part, faster, backwards ..), the JPEG files of the film are
 * copied as they are and lose nothing. */
typedef struct { const char *as; const MdfSrc *f; const uint8_t *base; uint64_t n; const MdfTime *t; const MdiStage *s; uint32_t ns; const MdsView *snd; int quality, said; const XtaTags *tags; MdiPix px; uint64_t have; WJBuf full; } MdfRun;      /* snd NULL: silent. said: somebody asked for this quality. have: 1 + the picture that is in px */

static int mdf_view(MdfRun *r, uint64_t j, MdiView *v, char *err, size_t errlen) {      /* picture j as it is shown */
    const uint64_t k = mdf_which(r->f, r->t, j); int rc; if (r->have != k + 1) { mdr_free(&r->px.r); r->have = 0; if ((rc = mdf_get(r->f, r->base, r->n, k, &r->px, err, errlen))) return rc; r->have = k + 1; }
    v->px = &r->px; v->s = r->s; v->n = r->ns; return VU_OK;
}
static int mdf_give(void *who, uint32_t k, MdiView *v, char *err, size_t errlen) { return mdf_view((MdfRun *)who, k, v, err, errlen); }
static void mdf_done(MdfRun *r) { mdr_free(&r->px.r); free(r->full.p); r->full.p = NULL; r->have = 0; }
/* picture j as a JPEG file */
static int mdf_jpeg(MdfRun *r, uint64_t j, MdaSink *k) {
    if (r->f->kind == MDF_JPEG && !r->ns && !r->said) { const MdfPic *q = &r->f->v[mdf_which(r->f, r->t, j)]; uint64_t len = q->len; const uint8_t *p = mdf_jpeg_full(r->base + q->at, &len, &r->full); if (!p) return vu_fail(k->err, k->errlen, VU_E_DATA, "a picture of this film is damaged"); mdk_put(k, p, len); return k->rc; }
    MdiView v; const MdiHow how = {"jpeg", r->quality, NULL, NULL}; const int rc = mdf_view(r, j, &v, k->err, k->errlen); return rc ? rc : mdi_out(&v, &how, k);
}
/* the sound that belongs to picture j of `many`: moments *from .. *to */
static void mdf_moments(const MdfRun *r, uint64_t j, uint64_t many, uint64_t *from, uint64_t *to) { uint64_t n; uint32_t ch; double rate; mds_shape(r->snd, r->snd->n, &n, &ch, &rate); const double a = floor((double)j / r->t->fps * rate), b = floor((double)(j + 1) / r->t->fps * rate); *from = a > (double)n ? n : (uint64_t)a; *to = j + 1 == many || b > (double)n ? n : (uint64_t)b; }
static int mdf_sound(const MdfRun *r, uint64_t from, uint64_t to, uint32_t ch, MdaSink *k) {
    float *b = (float *)malloc((size_t)MDS_PIECE * ch * sizeof *b); uint8_t *o = (uint8_t *)malloc((size_t)MDS_PIECE * ch * 2); int rc = b && o ? VU_OK : mds_full(k);
    for (uint64_t at = from; at < to && !rc; at += MDS_PIECE) { const uint64_t m = to - at < MDS_PIECE ? to - at : MDS_PIECE; if (mds_read(r->snd, r->snd->n, at, m, b)) rc = mds_full(k); else { mds_pcm(b, m * ch, 16, 0, 0, o); mdk_put(k, o, m * ch * 2); rc = k->rc; } }
    free(b); free(o); return rc;
}
static int mdf_avi_out(MdfRun *r, uint32_t w, uint32_t h, MdaSink *k) {      /* laid out as xfo_avi_out in db/exec/formats.c does it */
    const uint64_t many = mdf_many(r->t); const uint32_t us = (uint32_t)nearbyint(1e6 / r->t->fps); uint64_t ns = 0; uint32_t ch = 0; double rate = 0; int rc = VU_OK; WJBuf ix = {NULL, 0, 0}; if (r->snd) mds_shape(r->snd, r->snd->n, &ns, &ch, &rate);
    const uint32_t hz = (uint32_t)(rate + 0.5); if (w > 32767 || h > 32767 || many > UINT32_MAX || ns > UINT32_MAX) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "this film is too large for an AVI file: save it as .mov");
    mdk_put(k, "RIFF\0\0\0\0AVI LIST", 16); const uint64_t hdrl = mdk_at(k); mdk_num(k, 0, 4, 0); mdk_put(k, "hdrlavih", 8); mdk_num(k, 56, 4, 0);
    const uint32_t top[14] = {us, 0, 0, 0x10, (uint32_t)many, 0, r->snd ? 2 : 1, 0, w, h, 0, 0, 0, 0}; for (int i = 0; i < 14; i++) mdk_num(k, top[i], 4, 0);
    mdk_put(k, "LIST", 4); mdk_num(k, 116, 4, 0); mdk_put(k, "strlstrh", 8); mdk_num(k, 56, 4, 0); mdk_put(k, "vidsMJPG", 8); { const uint32_t v[10] = {0, 0, 0, us, 1000000, 0, (uint32_t)many, 0, UINT32_MAX, 0}; for (int i = 0; i < 10; i++) mdk_num(k, v[i], 4, 0); }
    mdk_num(k, 0, 4, 0); mdk_num(k, w, 2, 0); mdk_num(k, h, 2, 0); mdk_put(k, "strf", 4); mdk_num(k, 40, 4, 0); { const uint32_t v[10] = {40, w, h, 1 | 24 << 16, 0x47504A4D, 0, 0, 0, 0, 0}; for (int i = 0; i < 10; i++) mdk_num(k, v[i], 4, 0); }
    if (r->snd) {
        mdk_put(k, "LIST", 4); mdk_num(k, 92, 4, 0); mdk_put(k, "strlstrh", 8); mdk_num(k, 56, 4, 0); mdk_put(k, "auds\0\0\0\0", 8); { const uint32_t v[12] = {0, 0, 0, 1, hz, 0, (uint32_t)ns, 0, UINT32_MAX, 2 * ch, 0, 0}; for (int i = 0; i < 12; i++) mdk_num(k, v[i], 4, 0); }
        mdk_put(k, "strf", 4); mdk_num(k, 16, 4, 0); mdk_num(k, 1, 2, 0); mdk_num(k, ch, 2, 0); mdk_num(k, hz, 4, 0); mdk_num(k, (uint64_t)hz * 2 * ch, 4, 0); mdk_num(k, 2 * ch, 2, 0); mdk_num(k, 16, 2, 0);
    }
    mdk_patch(k, hdrl, mdk_at(k) - hdrl - 4, 4, 0); mds_info(k, r->tags); mdk_put(k, "LIST", 4); const uint64_t movi = mdk_at(k); mdk_num(k, 0, 4, 0); mdk_put(k, "movi", 4);
    for (uint64_t j = 0; j < many && !rc; j++) {
        const uint64_t at = mdk_at(k); mdk_put(k, "00dc\0\0\0\0", 8); if ((rc = mdf_jpeg(r, j, k))) break;
        const uint64_t len = mdk_at(k) - at - 8; mdk_patch(k, at + 4, len, 4, 0); if (len & 1) mdk_num(k, 0, 1, 0);
        wjb_put(&ix, "00dc", 4); xfo_put(&ix, 16, 4, 0); xfo_put(&ix, at - movi - 4, 4, 0); xfo_put(&ix, len, 4, 0);
        uint64_t from = 0, to = 0; if (r->snd) mdf_moments(r, j, many, &from, &to);
        if (to > from) { const uint64_t a = mdk_at(k), m = (to - from) * ch * 2; mdk_put(k, "01wb", 4); mdk_num(k, m, 4, 0); rc = mdf_sound(r, from, to, ch, k); wjb_put(&ix, "01wb", 4); xfo_put(&ix, 16, 4, 0); xfo_put(&ix, a - movi - 4, 4, 0); xfo_put(&ix, m, 4, 0); }
        if (!rc && mdk_at(k) + ix.n > 0x7F000000ull) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "the film is too long for an AVI file, which ends at 2 GB: save it as .mov");
    }
    if (!rc) { mdk_patch(k, movi, mdk_at(k) - movi - 4, 4, 0); mdk_put(k, "idx1", 4); mdk_num(k, ix.n, 4, 0); mdk_put(k, ix.p, ix.n); mdk_patch(k, 4, mdk_at(k) - 8, 4, 0); }
    free(ix.p); return rc ? rc : k->rc;
}
/* ---- MOV: pictures and sound first, the lists of them at the end; places have 8 bytes, so it may be of any size */
static void mdf_matrix(WJBuf *b) { static const uint32_t m[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000}; for (int i = 0; i < 9; i++) xfo_put(b, m[i], 4, 1); }
/* the head of a track up to its tables. unit, len: of the track; all: length in the unit of the film */
static void mdf_track(WJBuf *b, uint32_t id, int film, uint32_t w, uint32_t h, uint32_t unit, uint64_t len, uint64_t all, uint64_t open[4]) {
    uint64_t t; open[0] = xta_box_open(b, "trak"); t = xta_box_open(b, "tkhd"); xfo_put(b, 0x01000003, 4, 1); xfo_put(b, 0, 8, 1); xfo_put(b, 0, 8, 1); xfo_put(b, id, 4, 1); xfo_put(b, 0, 4, 1); xfo_put(b, all, 8, 1); xfo_put(b, 0, 8, 1); xfo_put(b, film ? 0 : 1, 4, 1); xfo_put(b, film ? 0 : 0x01000000, 4, 1); mdf_matrix(b); xfo_put(b, (uint64_t)w << 16, 4, 1); xfo_put(b, (uint64_t)h << 16, 4, 1); xta_box_shut(b, t);
    open[1] = xta_box_open(b, "mdia"); t = xta_box_open(b, "mdhd"); xfo_put(b, 0x01000000, 4, 1); xfo_put(b, 0, 8, 1); xfo_put(b, 0, 8, 1); xfo_put(b, unit, 4, 1); xfo_put(b, len, 8, 1); xfo_put(b, 0x55C40000, 4, 1); xta_box_shut(b, t);
    t = xta_box_open(b, "hdlr"); xfo_put(b, 0, 4, 1); wjb_put(b, film ? "mhlrvide" : "mhlrsoun", 8); xfo_put(b, 0, 8, 1); xfo_put(b, 0, 5, 1); xta_box_shut(b, t);
    open[2] = xta_box_open(b, "minf"); if (film) { t = xta_box_open(b, "vmhd"); xfo_put(b, 1, 4, 1); xfo_put(b, 0, 8, 1); } else { t = xta_box_open(b, "smhd"); xfo_put(b, 0, 8, 1); } xta_box_shut(b, t);
    const uint64_t di = xta_box_open(b, "dinf"), dr = xta_box_open(b, "dref"); xfo_put(b, 0, 4, 1); xfo_put(b, 1, 4, 1); t = xta_box_open(b, "url "); xfo_put(b, 1, 4, 1); xta_box_shut(b, t); xta_box_shut(b, dr); xta_box_shut(b, di);
    open[3] = xta_box_open(b, "stbl");
}
static void mdf_shut(WJBuf *b, const uint64_t open[4]) { for (int k = 3; k >= 0; k--) xta_box_shut(b, open[k]); }
static int mdf_mov_out(MdfRun *r, uint32_t w, uint32_t h, MdaSink *k) {
    const uint64_t many = mdf_many(r->t); const uint32_t unit = (uint32_t)nearbyint(r->t->fps * 1000); uint64_t ns = 0; uint32_t ch = 0; double rate = 0; int rc = VU_OK; if (r->snd) mds_shape(r->snd, r->snd->n, &ns, &ch, &rate);
    if (w > 65535 || h > 65535 || many > UINT32_MAX || ns > UINT32_MAX || rate > 65535) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "this film is too large for a MOV file, or its sound has more than 65535 samples in a second");
    WJBuf sizes = {NULL, 0, 0}, at = {NULL, 0, 0}, sat = {NULL, 0, 0}, sin = {NULL, 0, 0}, b = {NULL, 0, 0}; uint64_t parts = 0, runs = 0, was = 0;
    mdk_num(k, 20, 4, 1); mdk_put(k, "ftypqt  ", 8); mdk_num(k, 0, 4, 1); mdk_put(k, "qt  ", 4); mdk_num(k, 1, 4, 1); mdk_put(k, "mdat", 4); const uint64_t size = mdk_at(k); mdk_num(k, 0, 8, 1);
    for (uint64_t j = 0; j < many && !rc; j++) {
        const uint64_t a = mdk_at(k); if ((rc = mdf_jpeg(r, j, k))) break;
        xfo_put(&sizes, mdk_at(k) - a, 4, 1); xfo_put(&at, a, 8, 1); uint64_t from = 0, to = 0; if (r->snd) mdf_moments(r, j, many, &from, &to);
        if (to > from) { xfo_put(&sat, mdk_at(k), 8, 1); parts++; if (to - from != was) { was = to - from; xfo_put(&sin, parts, 4, 1); xfo_put(&sin, was, 4, 1); xfo_put(&sin, 1, 4, 1); runs++; } rc = mdf_sound(r, from, to, ch, k); }
    }
    if (!rc) {
        mdk_patch(k, size, mdk_at(k) - size + 8, 8, 1); const uint64_t moov = xta_box_open(&b, "moov"), all = many * 1000; uint64_t t = xta_box_open(&b, "mvhd"), o[4], e; WJBuf one = {NULL, 0, 0};
        xfo_put(&b, 0x01000000, 4, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, unit, 4, 1); xfo_put(&b, all, 8, 1); xfo_put(&b, 0x10000, 4, 1); xfo_put(&b, 0x0100, 2, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, 0, 2, 1); mdf_matrix(&b); for (int i = 0; i < 3; i++) xfo_put(&b, 0, 8, 1); xfo_put(&b, 3, 4, 1); xta_box_shut(&b, t);
        mdf_track(&b, 1, 1, w, h, unit, all, all, o); t = xta_box_open(&b, "stsd"); xfo_put(&b, 0, 4, 1); xfo_put(&b, 1, 4, 1); e = xta_box_open(&b, "jpeg"); xfo_put(&b, 0, 6, 1); xfo_put(&b, 1, 2, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, 512, 4, 1); xfo_put(&b, 512, 4, 1); xfo_put(&b, w, 2, 1); xfo_put(&b, h, 2, 1); xfo_put(&b, 0x480000, 4, 1); xfo_put(&b, 0x480000, 4, 1); xfo_put(&b, 0, 4, 1); xfo_put(&b, 1, 2, 1); wjb_put(&b, "\x0CPhoto - JPEG\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 32); xfo_put(&b, 24, 2, 1); xfo_put(&b, 0xFFFF, 2, 1); xta_box_shut(&b, e); xta_box_shut(&b, t);
        xfo_put(&one, many, 4, 1); xfo_put(&one, 1000, 4, 1); mdf_table(&b, "stts", 1, &one); one.n = 0; for (int i = 0; i < 3; i++) xfo_put(&one, 1, 4, 1); mdf_table(&b, "stsc", 1, &one);
        t = xta_box_open(&b, "stsz"); xfo_put(&b, 0, 8, 1); xfo_put(&b, many, 4, 1); wjb_put(&b, sizes.p, sizes.n); xta_box_shut(&b, t); mdf_table(&b, "co64", many, &at); mdf_shut(&b, o);
        if (parts) {
            const uint32_t hz = (uint32_t)(rate + 0.5); mdf_track(&b, 2, 0, 0, 0, hz, ns, all, o); t = xta_box_open(&b, "stsd"); xfo_put(&b, 0, 4, 1); xfo_put(&b, 1, 4, 1); e = xta_box_open(&b, "sowt"); xfo_put(&b, 0, 6, 1); xfo_put(&b, 1, 2, 1); xfo_put(&b, 0, 8, 1); xfo_put(&b, ch, 2, 1); xfo_put(&b, 16, 2, 1); xfo_put(&b, 0, 4, 1); xfo_put(&b, (uint64_t)hz << 16, 4, 1); xta_box_shut(&b, e); xta_box_shut(&b, t);
            one.n = 0; xfo_put(&one, ns, 4, 1); xfo_put(&one, 1, 4, 1); mdf_table(&b, "stts", 1, &one); mdf_table(&b, "stsc", runs, &sin); t = xta_box_open(&b, "stsz"); xfo_put(&b, 0, 4, 1); xfo_put(&b, 2 * ch, 4, 1); xfo_put(&b, ns, 4, 1); xta_box_shut(&b, t); mdf_table(&b, "co64", parts, &sat); mdf_shut(&b, o);
        }
        if (r->tags && r->tags->n) mdp_udta(NULL, 0, r->tags, &b);
        xta_box_shut(&b, moov); free(one.p); if (b.n > 0xFFFFFFF0u) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "this film is too long"); else mdk_put(k, b.p, b.n);
    }
    free(sizes.p); free(at.p); free(sat.p); free(sin.p); free(b.p); return rc ? rc : k->rc;
}
/* ---- Y4M: nothing is packed; programs hand films to each other so. No sound */
static int mdf_y4m_out(MdfRun *r, uint32_t w, uint32_t h, uint32_t ch, MdaSink *k) {
    const uint64_t many = mdf_many(r->t); uint32_t a, b; char t[160]; xta_ratio(r->t->fps, 1000000, &a, &b); snprintf(t, sizeof t, "YUV4MPEG2 W%u H%u F%u:%u Ip A1:1 %s\n", w, h, a, b, ch == 1 ? "Cmono" : "C420jpeg"); mdk_put(k, t, strlen(t));
    const uint64_t half = (w + 1) / 2, tall = (h + 1) / 2; float *c = (float *)malloc((size_t)(half * tall) * 2 * sizeof *c); uint8_t *o = (uint8_t *)malloc((size_t)w + (size_t)half); int rc = c && o ? VU_OK : mds_full(k);
    for (uint64_t j = 0; j < many && !rc; j++) {
        MdiView v; MdiOut in; if ((rc = mdf_view(r, j, &v, k->err, k->errlen))) break;
        mdk_put(k, "FRAME\n", 6); rc = mdi_out_open(&in, &v, 8, k); memset(c, 0, (size_t)(half * tall) * 2 * sizeof *c);
        for (uint32_t y = 0; y < h && !rc; y++) {
            if ((rc = mdi_next(&in))) break;
            const uint8_t *q = in.line; for (uint32_t x = 0; x < w; x++, q += ch) { if (ch == 1) { o[x] = (uint8_t)(16.5 + q[0] * 219 / 255.0); continue; } o[x] = (uint8_t)(16.5 + 0.256788 * q[0] + 0.504129 * q[1] + 0.097906 * q[2]); float *e = c + ((uint64_t)(y / 2) * half + x / 2) * 2; e[0] += (float)(-0.148223 * q[0] - 0.290993 * q[1] + 0.439216 * q[2]); e[1] += (float)(0.439216 * q[0] - 0.367788 * q[1] - 0.071427 * q[2]); }
            mdk_put(k, o, w);
        }
        for (int p = 0; p < 2 && ch > 1 && !rc; p++) for (uint64_t y = 0; y < tall; y++) { for (uint64_t x = 0; x < half; x++) { const int m = (2 * x + 1 < w ? 2 : 1) * (2 * y + 1 < h ? 2 : 1); o[x] = (uint8_t)(128.5 + c[(y * half + x) * 2 + (uint64_t)p] / m); } mdk_put(k, o, half); }      /* a colour for four points */
        mdi_out_close(&in); if (!rc) rc = k->rc;
    }
    free(c); free(o); return rc;
}
static int mdf_apng_out(MdfRun *r, MdaSink *k) {
    const uint64_t many = mdf_many(r->t); uint32_t seq = 0, a, b; uint8_t t[26]; int rc = VU_OK; if (many > INT32_MAX) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "the film is too long");
    xta_ratio(1 / r->t->fps, 65535, &a, &b);
    for (uint64_t j = 0; j < many && !rc; j++) {
        MdiView v; MdiOut o; if ((rc = mdf_view(r, j, &v, k->err, k->errlen))) break;
        if (!(rc = mdi_out_open(&o, &v, r->px.bits, k))) {
            if (!j) { mdi_png_head(k, o.w, o.h, o.ch, o.bits); xg_put32(t, (uint32_t)many); xg_put32(t + 4, 0); mdi_chunk(k, "acTL", t, 8); mdi_png_text(k, r->tags); }
            memset(t, 0, sizeof t); xg_put32(t, seq++); xg_put32(t + 4, o.w); xg_put32(t + 8, o.h); t[20] = (uint8_t)(a >> 8); t[21] = (uint8_t)a; t[22] = (uint8_t)(b >> 8); t[23] = (uint8_t)b; mdi_chunk(k, "fcTL", t, 26); rc = mdi_png_body(&o, j ? "fdAT" : "IDAT", j ? &seq : NULL);
        }
        mdi_out_close(&o);
    }
    mdi_chunk(k, "IEND", NULL, 0); return rc ? rc : k->rc;
}
static int mdf_out(MdfRun *r, MdaSink *k) {
    MdiPix like; memset(&like, 0, sizeof like); like.w = r->f->w; like.h = r->f->h; like.ch = r->f->ch; like.bits = r->f->bits; const MdiView v = {&like, r->s, r->ns}; const char *as = r->as; uint32_t w, h, ch; int rc; mdi_size(&v, v.n, &w, &h, &ch); MdiStage *s = NULL;
    if (!strcmp(as, "y4m") && (ch == 2 || ch == 4)) { s = (MdiStage *)edit_xcalloc(((size_t)r->ns + 1) * sizeof *s); if (r->ns) memcpy(s, r->s, r->ns * sizeof *s); s[r->ns] = (MdiStage){.op = MDI_SOLID, .w = w, .h = h, .ch = ch - 1}; r->s = s; r->ns++; ch--; }
    if (!strcmp(as, "avi")) rc = mdf_avi_out(r, w, h, k); else if (!strcmp(as, "mov")) rc = mdf_mov_out(r, w, h, k); else if (!strcmp(as, "y4m")) rc = mdf_y4m_out(r, w, h, ch, k); else if (!strcmp(as, "apng")) rc = mdf_apng_out(r, k);
    else { WJBuf b = {NULL, 0, 0}; const uint64_t many = mdf_many(r->t); if (many > 100000) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "the film is too long for a .%s file: save it as .mov", as); else if (!(rc = mdi_whole_out(mdf_give, r, (uint32_t)many, r->t->fps, as, &b, k->err, k->errlen))) { mdk_put(k, b.p, b.n); rc = k->rc; } free(b.p); }
    if (s) { r->ns--; r->s = NULL; free(s); }
    mdf_done(r); return rc;
}
