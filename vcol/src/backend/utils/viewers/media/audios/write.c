/* write.c: samples into a file, block by block. Part of ../media.c */
typedef struct { const char *as; int bits, kbps; const XtaTags *tags; } MdsHow;      /* as: wav, aiff, au, caf, flac, mp3; tags NULL: none */

static int mds_full(MdaSink *k) { return k->rc ? k->rc : vu_fail(k->err, k->errlen, VU_E_LIMIT, "out of memory"); }
/* whole numbers or, with 32 bits, floating point */
static void mds_pcm(const float *b, uint64_t m, int bits, int big, int around, uint8_t *o) {
    const int w = bits / 8; const double top = ldexp(1, bits - 1);
    for (uint64_t k = 0; k < m; k++, o += w) {
        uint32_t u; if (bits == 32) { const float f = b[k]; memcpy(&u, &f, 4); } else { double x = nearbyint((double)b[k] * top); x = x < -top ? -top : x > top - 1 ? top - 1 : x; u = (uint32_t)(int32_t)x; if (around) u += 128; }
        for (int i = 0; i < w; i++) o[big ? w - 1 - i : i] = (uint8_t)(u >> 8 * i);
    }
}
static void mds_eighty(MdaSink *k, double rate) { int e; const double f = frexp(rate, &e); mdk_num(k, (uint64_t)(16382 + e), 2, 1); mdk_num(k, (uint64_t)ldexp(f, 64), 8, 1); }      /* a number of 80 bits */
static void mds_info(MdaSink *k, const XtaTags *t) {                  /* LIST INFO of a WAV file */
    WJBuf b = {NULL, 0, 0}; if (!t || !t->n) return;
    for (uint32_t q = 0; q < t->n; q++) for (size_t i = 0; i < sizeof xta_info / sizeof *xta_info; i++) if (!strcmp(t->t[q].name, xta_info[i][1])) { const uint64_t m = t->t[q].v.n + 1; wjb_put(&b, xta_info[i][0], 4); xfo_put(&b, m, 4, 0); wjb_put(&b, t->t[q].v.p, m - 1); xfo_put(&b, 0, m & 1 ? 2 : 1, 0); break; }
    if (b.n) { mdk_put(k, "LIST", 4); mdk_num(k, b.n + 4, 4, 0); mdk_put(k, "INFO", 4); mdk_put(k, b.p, b.n); }
    free(b.p);
}
static int mds_plain_out(const MdsView *v, const MdsHow *how, MdaSink *k) {
    uint64_t n; uint32_t ch; double rate; mds_shape(v, v->n, &n, &ch, &rate); const int bits = how->bits, w = bits / 8, real = bits == 32, wav = how->as[0] == 'w', aiff = !strcmp(how->as, "aiff"), au = !strcmp(how->as, "au"), big = aiff || au; const uint64_t all = n * ch * (uint64_t)w, hz = (uint64_t)(rate + 0.5); int rc = 0;
    if (ch > 65535 || (aiff && all > 0xFFFF0000ull - (how->tags ? how->tags->ncover + (64u << 20) : 0))) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "an AIFF file ends at 4 GB: save it as .wav, .caf or .flac");
    WJBuf id = {NULL, 0, 0}; const int wide = wav && all > 0xF0000000ull; if (aiff && how->tags) xta_make_id3(how->tags, &id);
    if (wav) {                                                        /* over 4 GB: RF64, where the true sizes stand in a piece of their own */
        mdk_put(k, wide ? "RF64" : "RIFF", 4); mdk_num(k, wide ? 0xFFFFFFFF : 0, 4, 0); mdk_put(k, "WAVE", 4); if (wide) { mdk_put(k, "ds64", 4); mdk_num(k, 28, 4, 0); mdk_num(k, 0, 8, 0); mdk_num(k, all, 8, 0); mdk_num(k, n, 8, 0); mdk_num(k, 0, 4, 0); }
        const int ext = ch > 2; mdk_put(k, "fmt ", 4); mdk_num(k, ext ? 40 : 16, 4, 0); mdk_num(k, ext ? 0xFFFE : real ? 3 : 1, 2, 0); mdk_num(k, ch, 2, 0); mdk_num(k, hz, 4, 0); mdk_num(k, hz * ch * (uint64_t)w, 4, 0); mdk_num(k, ch * (uint64_t)w, 2, 0); mdk_num(k, (uint64_t)bits, 2, 0);
        if (ext) { mdk_num(k, 22, 2, 0); mdk_num(k, (uint64_t)bits, 2, 0); mdk_num(k, ch == 6 ? 0x3F : ch == 8 ? 0x63F : 0, 4, 0); mdk_num(k, real ? 3 : 1, 2, 0); mdk_put(k, "\0\0\0\0\x10\0\x80\0\0\xAA\0\x38\x9B\x71", 14); }
        mdk_put(k, "data", 4); mdk_num(k, wide ? 0xFFFFFFFF : all, 4, 0);
    } else if (aiff) {
        const char *const kind = real ? "AIFC" : "AIFF"; mdk_put(k, "FORM", 4); mdk_num(k, 0, 4, 1); mdk_put(k, kind, 4); if (real) { mdk_put(k, "FVER", 4); mdk_num(k, 4, 4, 1); mdk_num(k, 0xA2805140, 4, 1); }
        mdk_put(k, "COMM", 4); mdk_num(k, real ? 24 : 18, 4, 1); mdk_num(k, ch, 2, 1); mdk_num(k, n, 4, 1); mdk_num(k, (uint64_t)bits, 2, 1); mds_eighty(k, rate); if (real) mdk_put(k, "fl32\0\0", 6);
        if (id.n) { mdk_put(k, "ID3 ", 4); mdk_num(k, id.n, 4, 1); mdk_put(k, id.p, id.n); if (id.n & 1) mdk_num(k, 0, 1, 0); }
        mdk_put(k, "SSND", 4); mdk_num(k, all + 8, 4, 1); mdk_num(k, 0, 8, 1);
    } else if (au) { mdk_put(k, ".snd", 4); mdk_num(k, 24, 4, 1); mdk_num(k, all > 0xFFFFFFFEull ? 0xFFFFFFFF : all, 4, 1); mdk_num(k, bits == 8 ? 2 : bits == 16 ? 3 : bits == 24 ? 4 : 6, 4, 1); mdk_num(k, hz, 4, 1); mdk_num(k, ch, 4, 1); }
    else {                                                            /* CAF: sizes have 8 bytes, so it may be of any length */
        uint64_t u; memcpy(&u, &rate, 8); mdk_put(k, "caff\0\1\0\0desc", 12); mdk_num(k, 32, 8, 1); mdk_num(k, u, 8, 1); mdk_put(k, "lpcm", 4); mdk_num(k, real ? 3 : 2, 4, 1); mdk_num(k, ch * (uint64_t)w, 4, 1); mdk_num(k, 1, 4, 1); mdk_num(k, ch, 4, 1); mdk_num(k, (uint64_t)bits, 4, 1);
        if (how->tags && how->tags->n) {                              /* pairs of texts that end with 0 */
            WJBuf b = {NULL, 0, 0}; xfo_put(&b, how->tags->n, 4, 1); for (uint32_t q = 0; q < how->tags->n; q++) { const XtaTag *t = &how->tags->t[q]; wjb_put(&b, t->name, strlen(t->name) + 1); wjb_put(&b, t->v.p, t->v.n); xfo_put(&b, 0, 1, 0); }
            mdk_put(k, "info", 4); mdk_num(k, b.n, 8, 1); mdk_put(k, b.p, b.n); free(b.p);
        }
        mdk_put(k, "data", 4); mdk_num(k, all + 4, 8, 1); mdk_num(k, 0, 4, 1);
    }
    free(id.p); float *b = (float *)malloc((size_t)MDS_PIECE * ch * sizeof *b); uint8_t *o = (uint8_t *)malloc((size_t)MDS_PIECE * ch * (size_t)w); if (!b || !o) rc = mds_full(k);
    for (uint64_t at = 0; at < n && !rc && !k->rc; at += MDS_PIECE) { const uint64_t m = n - at < MDS_PIECE ? n - at : MDS_PIECE; if (mds_read(v, v->n, at, m, b)) rc = mds_full(k); else { mds_pcm(b, m * ch, bits, big, wav && bits == 8, o); mdk_put(k, o, m * ch * (uint64_t)w); } }
    free(b); free(o); if (rc) return rc;
    if (!au && all & 1) mdk_num(k, 0, 1, 0);
    if (wav) { mds_info(k, how->tags); if (wide) mdk_patch(k, 20, mdk_at(k) - 8, 8, 0); else mdk_patch(k, 4, mdk_at(k) - 8, 4, 0); }
    if (aiff) mdk_patch(k, 4, mdk_at(k) - 8, 4, 1);
    return k->rc;
}
static int mds_flac_out(const MdsView *v, const MdsHow *how, MdaSink *k) {      /* the blocks as xfo_flac_out in db/exec/formats.c writes them */
    enum { EACH = 4096 }; uint64_t n; uint32_t ch; double r; mds_shape(v, v->n, &n, &ch, &r); const uint64_t rate = (uint64_t)(r + 0.5); const int bits = how->bits > 16 ? 24 : how->bits == 8 ? 8 : 16; const double top = ldexp(1, bits - 1); int rc = 0;
    if (ch > 8 || rate > 655350 || n >> 36) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "a FLAC file has at most 8 channels and 655350 samples in a second");
    mdk_put(k, "fLaC\0\0\0\x22", 8); mdk_num(k, EACH, 2, 1); mdk_num(k, EACH, 2, 1); mdk_num(k, 0, 6, 1); mdk_num(k, rate << 44 | (uint64_t)(ch - 1) << 41 | (uint64_t)(bits - 1) << 36 | n, 8, 1); mdk_num(k, 0, 8, 1); mdk_num(k, 0, 8, 1);      /* no checksum of the whole: 0 means so */
    WJBuf t = {NULL, 0, 0}; const XtaTags none = {.n = 0}; xta_make_vorbis(how->tags ? how->tags : &none, &t); const uint64_t pic = how->tags && how->tags->cover ? how->tags->ncover : 0; const int cover = pic > 0 && pic < 0xF00000; if (t.n > 0xFFFFFF) { free(t.p); return vu_fail(k->err, k->errlen, VU_E_LIMIT, "the tags are too long"); }
    mdk_num(k, (uint64_t)(cover ? 4 : 0x84) << 24 | t.n, 4, 1); mdk_put(k, t.p, t.n); free(t.p);
    if (cover) { const char *kind = xta_kind(how->tags->cover, pic); XgInfo f; const int no = xg_info(how->tags->cover, pic, &f); const uint64_t m = strlen(kind); mdk_num(k, 0x86000000ull | (32 + m + pic), 4, 1); mdk_num(k, 3, 4, 1); mdk_num(k, m, 4, 1); mdk_put(k, kind, m); mdk_num(k, 0, 4, 1); mdk_num(k, no ? 0 : f.w, 4, 1); mdk_num(k, no ? 0 : f.h, 4, 1); mdk_num(k, no ? 0 : 24, 4, 1); mdk_num(k, 0, 4, 1); mdk_num(k, pic, 4, 1); mdk_put(k, how->tags->cover, pic); }
    int64_t *s = (int64_t *)malloc((size_t)EACH * 8 * (ch + 2)), *side = s ? s + (size_t)EACH * ch : NULL, *e = s ? side + EACH : NULL; float *b = (float *)malloc((size_t)EACH * ch * sizeof *b); XfoOut w; memset(&w, 0, sizeof w); if (!s || !b) rc = mds_full(k);
    for (uint64_t at = 0, no = 0; at < n && !rc && !k->rc; at += EACH, no++) {
        const uint32_t m = n - at < EACH ? (uint32_t)(n - at) : EACH; uint64_t lr = 0, ls = 0; int joint = 0; if (mds_read(v, v->n, at, m, b)) { rc = mds_full(k); break; }
        w.n = 0; w.acc = 0; w.have = 0; for (uint32_t q = 0; q < ch; q++) for (uint32_t i = 0; i < m; i++) { const double x = nearbyint((double)b[(size_t)i * ch + q] * top); s[(size_t)q * EACH + i] = (int64_t)(x < -top ? -top : x > top - 1 ? top - 1 : x); }
        if (ch == 2) { for (uint32_t i = 0; i < m; i++) { side[i] = s[i] - s[EACH + i]; if (i) { lr += (uint64_t)llabs(s[EACH + i] - s[EACH + i - 1]); ls += (uint64_t)llabs(side[i] - side[i - 1]); } } joint = ls < lr; }
        xfo_tell(&w, 0xFFF8, 16); xfo_tell(&w, 7, 4); xfo_tell(&w, 0, 4); xfo_tell(&w, joint ? 8 : ch - 1, 4); xfo_tell(&w, 0, 4);
        if (no < 128) xfo_tell(&w, no, 8); else { int more = 1; while (no >> (6 * more + 6 - more)) more++; xfo_tell(&w, (0xFF00u >> (more + 1) & 255) | no >> 6 * more, 8); for (int i = more; i-- > 0;) xfo_tell(&w, 128 | (no >> 6 * i & 63), 8); }
        xfo_tell(&w, m - 1, 16); if (!w.bad) xfo_tell(&w, xfo_crc8(w.p, w.n), 8);
        for (uint32_t q = 0; q < ch && !w.bad; q++) xfo_flac_say(&w, joint && q == 1 ? side : s + (size_t)q * EACH, m, bits + (joint && q == 1), e);
        if (w.have && !w.bad) xfo_tell(&w, 0, 8 - w.have);
        if (!w.bad) xfo_tell(&w, xfo_crc16(w.p, w.n), 16);
        if (w.bad) rc = mds_full(k); else mdk_put(k, w.p, w.n);
    }
    free(w.p); free(s); free(b); return rc ? rc : k->rc;
}
static int mds_mp3_out(const MdsView *v, const MdsHow *how, MdaSink *k) {
    uint64_t n; uint32_t ch; double r; mds_shape(v, v->n, &n, &ch, &r); int rc = 0;      /* the caller has seen to 1 or 2 channels and to one of three rates */
    const uint64_t frames = (n + 1057 + 1151) / 1152, start = 1057; const uint32_t back = (uint32_t)(frames * 1152 - start - n); Mpw *m = mpw_new((uint32_t)(r + 0.5), (uint32_t)how->kbps, ch); float *b = (float *)malloc((size_t)1152 * ch * sizeof *b); XfoOut w; memset(&w, 0, sizeof w); if (!b) rc = mds_full(k);      /* 1057: by so much the two filters and the transform are late */
    WJBuf t = {NULL, 0, 0}; if (how->tags) xta_make_id3(how->tags, &t); mdk_put(k, t.p, t.n); free(t.p);
    uint64_t bytes = 0; for (uint64_t f = 0; f <= frames; f++) { int pad; bytes += mpw_len(m, f, &pad); }
    { uint8_t info[2048]; int pad; const uint32_t len = mpw_len(m, 0, &pad); mpw_info(m, frames, bytes, 528, back + 529, info); mdk_put(k, info, len); }      /* the decoder adds 529 of its own */
    for (uint64_t f = 0; f < frames && !rc && !k->rc; f++) { if (mds_wide(v, v->n, (int64_t)(f * 1152), 1152, b)) rc = mds_full(k); else { mpw_frame(m, f + 1, b, &w); if (w.bad) rc = mds_full(k); else mdk_put(k, w.p, w.n); } }
    free(w.p); free(b); free(m); return rc ? rc : k->rc;
}
/* what an MP3 can hold differs: another rate, two channels. more: room for two stages behind those of v */
static void mds_mp3_shape(MdsView *v, MdsStage *more) {
    uint64_t n; uint32_t ch; double rate; mds_shape(v, v->n, &n, &ch, &rate); const double to = rate == 44100 || rate == 48000 || rate == 32000 ? rate : fmod(rate, 11025) == 0 ? 44100 : rate > 32000 ? 48000 : 32000;
    if (ch > 2) { MdsStage *s = &more[v->n++]; memset(s, 0, sizeof *s); s->op = MDS_MONO; s->n = n; s->ch = 1; s->rate = rate; s->by = 1; ch = 1; }
    if (to != rate) { MdsStage *s = &more[v->n++]; memset(s, 0, sizeof *s); s->op = MDS_RATE; s->ch = ch; s->rate = to; s->by = rate / to; s->n = (uint64_t)((double)n / s->by + 0.5); if (!s->n) s->n = 1; }
}
static int mds_out(const MdsView *v, const MdsHow *how, MdaSink *k) {
    if (strcmp(how->as, "mp3")) return !strcmp(how->as, "flac") ? mds_flac_out(v, how, k) : mds_plain_out(v, how, k);
    MdsStage *s = (MdsStage *)edit_xmalloc(((size_t)v->n + 2) * sizeof *s); if (v->n) memcpy(s, v->s, v->n * sizeof *s);
    MdsView w = *v; w.s = s; mds_mp3_shape(&w, s); const int rc = mds_mp3_out(&w, how, k); free(s); return rc;
}
