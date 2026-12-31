/* source.c: from the file to samples. Part of ../media.c
 *
 * PCM is read where it stands, any part of it, so nothing is copied and the length does not matter. What is packed (FLAC, MP3, Vorbis) is unpacked once, block by block, into a room of floating point numbers; only then every
 * moment can be reached at once, as cutting, playing backwards and drawing the wave need it. */

/* at, len: PCM in the file; mine: samples of our own instead (4 bytes, floating point), or the PCM of a film put together. kind: 0 whole numbers, 1 floating point, 2 mu-law, 3 A-law, 4 whole numbers of 8 bits around 128 */
typedef struct { uint64_t n, at; uint32_t ch, bits; int kind, big, own; double rate; MdaRoom mine; } MdsPcm;

/* m moments from `from` on, all channels, 4 bytes each. base: the file */
static void mds_raw(const MdsPcm *s, const uint8_t *base, uint64_t from, uint64_t m, float *o) {
    const uint32_t w = s->bits / 8; const uint8_t *p = (s->own ? s->mine.p : base + s->at) + from * s->ch * w; m *= s->ch;
    if (s->kind == 1 && w == 4 && !s->big) { memcpy(o, p, (size_t)m * 4); return; }      /* all computers that Vcol runs on have the lowest byte first */
    for (uint64_t k = 0; k < m; k++, p += w) {
        if (s->kind == 4) { o[k] = (float)(p[0] - 128) / 128.0f; continue; }
        if (s->kind == 2 || s->kind == 3) { o[k] = (float)(s->kind == 2 ? xfo_ulaw(p[0]) : xfo_alaw(p[0])); continue; }
        uint64_t u = 0; for (uint32_t i = 0; i < w; i++) u = u << 8 | p[s->big ? i : w - 1 - i];
        if (s->kind == 1) { double d; float f; if (w == 4) { const uint32_t x = (uint32_t)u; memcpy(&f, &x, 4); d = f; } else memcpy(&d, &u, 8); o[k] = isfinite(d) ? (float)d : 0; }
        else o[k] = (float)((double)(int32_t)((uint32_t)u << (32 - s->bits)) / 2147483648.0);
    }
}
static void mds_mine(MdsPcm *s, uint32_t ch, double rate) { s->own = 1; s->kind = 1; s->bits = 32; s->big = 0; s->at = 0; s->ch = ch; s->rate = rate; s->n = ch ? s->mine.n / (4ull * ch) : 0; }

/* ---- FLAC, as xfo_flac in db/exec/formats.c reads it, but block by block. at: behind the heads */
static int mds_flac(const uint8_t *p, uint64_t n, MdsPcm *s, char *err, size_t errlen) {
    static const uint8_t deep[8] = {0, 8, 12, 0, 16, 20, 24, 32}; uint64_t at = 4, done = 0; const uint32_t ch = (p[20] >> 1 & 7) + 1u, all = ((p[20] & 1u) << 4 | p[21] >> 4) + 1u; const double rate = xg_b32(p + 18) >> 12; const uint64_t frames = (uint64_t)(p[21] & 15) << 32 | xg_b32(p + 22); int rc = VU_OK;
    for (int last = 0; !last;) { if (at > n || n - at < 4) return vu_fail(err, errlen, VU_E_DATA, "the FLAC file is damaged"); last = p[at] >> 7; at += 4 + (uint64_t)(xg_b32(p + at) & 0xFFFFFF); }
    if (at > n || all < 4 || !(rate > 0)) return vu_fail(err, errlen, VU_E_DATA, "the FLAC file is damaged");
    if (frames && (rc = mdr_fits(frames <= (n - at) * 512 ? frames * ch * 4 : 0, err, errlen))) return rc;
    int64_t *v = (int64_t *)edit_xmalloc(65536 * 8 * (size_t)ch); float *f = (float *)edit_xmalloc(65536 * 4 * (size_t)ch); const double scale = ldexp(1, 1 - (int)all);
    while (!rc && at < n && n - at >= 6 && (!frames || done < frames)) {
        if (p[at] != 0xFF || (p[at + 1] & 0xFE) != 0xF8) { at++; continue; }
        const uint64_t room = n - at < 65536ull * 4 * 8 + 4096 ? n - at : 65536ull * 4 * 8 + 4096; XfoHigh b = {p + at, room, 16}; const uint32_t bs = xfo_high(&b, 4), rs = xfo_high(&b, 4), cs = xfo_high(&b, 4), ds = xfo_high(&b, 3), zero = xfo_high(&b, 1); uint32_t m, lead = xfo_high(&b, 8);
        for (uint32_t bit = 64; lead >= 192 && lead & bit; bit >>= 1) (void)xfo_high(&b, 8);
        m = bs == 0 ? 0 : bs == 1 ? 192 : bs < 6 ? 576u << (bs - 2) : bs == 6 ? xfo_high(&b, 8) + 1 : bs == 7 ? xfo_high(&b, 16) + 1 : 256u << (bs - 8);
        if (rs == 12) (void)xfo_high(&b, 8); else if (rs == 13 || rs == 14) (void)xfo_high(&b, 16);
        const uint64_t head = b.at / 8; const uint32_t bits = ds ? deep[ds] : all, sub = cs < 8 ? cs + 1 : 2;
        if (!m || m > 65536 || rs == 15 || zero || cs > 10 || sub != ch || !bits || head >= b.n || xfo_crc8(p + at, head) != xfo_high(&b, 8)) { at++; continue; }
        int bad = 0; for (uint32_t q = 0; q < sub && !bad; q++) bad = xfo_flac_part(&b, bits + ((cs == 8 && q == 1) || (cs == 9 && q == 0) || (cs == 10 && q == 1)), m, v + (uint64_t)q * 65536);
        if (bad || b.at > 8 * b.n) break;                             /* cut off or damaged: what there is */
        if (frames && done + m > frames) m = (uint32_t)(frames - done);
        for (uint32_t k = 0; k < m; k++) {
            int64_t x = v[k], y = sub > 1 ? v[65536 + k] : 0; if (cs == 8) y = x - y; else if (cs == 9) x += y; else if (cs == 10) { const int64_t mid = x * 2 + (y & 1); x = (mid + y) >> 1; y = (mid - y) >> 1; }
            for (uint32_t q = 0; q < ch; q++) f[(uint64_t)k * ch + q] = (float)((double)(q == 0 ? x : q == 1 ? y : v[(uint64_t)q * 65536 + k]) * scale);
        }
        rc = mdr_put(&s->mine, f, (uint64_t)m * ch * 4, err, errlen); done += m; at += (b.at + 7) / 8 + 2;
    }
    free(v); free(f); if (!rc && !done) rc = vu_fail(err, errlen, VU_E_DATA, "the FLAC file is damaged");
    if (!rc) rc = mdr_done(&s->mine, err, errlen);
    if (!rc) mds_mine(s, ch, rate);
    return rc;
}
/* ---- MP3, as xkm_read in db/exec/codecs/mp3.c reads it, but frame by frame */
static int mds_mp3(const uint8_t *p, uint64_t n, MdsPcm *s, char *err, size_t errlen) {
    XkmState *x = (XkmState *)edit_xmalloc(sizeof *x); uint64_t at = 0, front = 0, back = 0, got = 0; XkmHead h, k; uint32_t ch = 0, rate = 0; int first = 1, rc = VU_OK; float t[2304], u[2304]; xkm_start(x);
    while (at < n && !rc) {
        if (xkm_head(p + at, n - at, &h) || h.len > n - at || (first && at + h.len + 4 <= n && (xkm_head(p + at + h.len, n - at - h.len, &k) || k.rate != h.rate))) {
            if (n - at > 10 && !memcmp(p + at, "ID3", 3)) { const uint64_t m = 10 + ((uint64_t)(p[at + 6] & 127) << 21 | (uint64_t)(p[at + 7] & 127) << 14 | (uint64_t)(p[at + 8] & 127) << 7 | (p[at + 9] & 127)); if (m < n - at) { at += m; continue; } }
            at++; continue;
        }
        if (first) {
            ch = h.ch; rate = h.rate; first = 0; const uint64_t tag = at + 4 + (h.v1 ? (h.ch == 1 ? 17 : 32) : h.ch == 1 ? 9 : 17); const uint8_t *q = p + tag;
            if (tag + 8 < at + h.len && (!memcmp(q, "Xing", 4) || !memcmp(q, "Info", 4))) {
                const uint32_t has = q[7]; const uint64_t e = 8 + (has & 1 ? 4u : 0u) + (has & 2 ? 4u : 0u) + (has & 4 ? 100u : 0u) + (has & 8 ? 4u : 0u);
                if (tag + e + 24 < at + h.len && q[e]) { front = ((uint32_t)q[e + 21] << 4 | q[e + 22] >> 4) + 529u; back = ((uint32_t)(q[e + 22] & 15) << 8 | q[e + 23]); back = back > 529 ? back - 529 : 0; }
                at += h.len; continue;
            }
        }
        if (h.rate != rate) { at += h.len; continue; }
        memset(t, 0, sizeof t); xkm_frame(x, &h, p + at, t); const float *give = t; at += h.len;
        if (h.ch != ch) { for (uint32_t i = 0; i < h.moments; i++) { if (ch == 1) u[i] = (t[2 * i] + t[2 * i + 1]) / 2; else u[2 * i] = u[2 * i + 1] = t[i]; } give = u; }
        for (uint32_t i = 0; i < h.moments * ch; i++) if (!isfinite(give[i])) { memset(t, 0, sizeof t); give = t; break; }
        const uint32_t skip = got < front ? front - got < h.moments ? (uint32_t)(front - got) : h.moments : 0; got += h.moments;      /* what the packing added in front is left out */
        if (skip < h.moments) rc = mdr_put(&s->mine, give + (size_t)skip * ch, (uint64_t)(h.moments - skip) * ch * 4, err, errlen);
    }
    free(x); if (!rc && !s->mine.n) rc = vu_fail(err, errlen, VU_E_DATA, "the MP3 file is damaged");
    if (!rc) rc = mdr_done(&s->mine, err, errlen);
    if (!rc) { mds_mine(s, ch, rate); if (back < s->n) s->n -= back; }
    return rc;
}
static int mds_vorbis(const uint8_t *p, uint64_t n, const XkFeed *f, MdsPcm *s, char *err, size_t errlen) {
    /* the three heads come first: as packets in Ogg, in one piece in Matroska (how many less one, two lengths, the three) */
    const uint8_t *head = NULL, *setup = NULL; uint64_t nh = 0, ns = 0, len, first = 0; int rc = VU_OK; if (f->t.conf && f->t.nconf > 3 && f->t.conf[0] == 2) { uint64_t at = 1, l[2] = {0, 0}; for (int k = 0; k < 2; k++) { while (at < f->t.nconf && f->t.conf[at] == 255) l[k] += f->t.conf[at++]; if (at < f->t.nconf) l[k] += f->t.conf[at++]; } if (at + l[0] + l[1] < f->t.nconf) { head = f->t.conf + at; nh = l[0]; setup = head + l[0] + l[1]; ns = f->t.nconf - at - l[0] - l[1]; } }
    else if (f->k.n > 3) { head = xk_packet(f, 0, p, n, &nh); setup = xk_packet(f, 2, p, n, &ns); first = 3; }
    XkvState *x = (XkvState *)edit_xcalloc(sizeof *x); XkOut o; memset(&o, 0, sizeof o); if (!head || xkv_start(x, head, nh, setup, ns)) { xkv_free(x); return vu_fail(err, errlen, VU_E_DATA, "the Vorbis sound is damaged"); }
    o.ch = x->ch; o.rate = x->rate; const uint32_t ch = x->ch; const double rate = x->rate;
    for (uint64_t k = first; k < f->k.n && !rc; k++) {
        const uint8_t *q = xk_packet(f, k, p, n, &len); xkv_packet(x, q, len, &o); if (o.full) { rc = vu_fail(err, errlen, VU_E_DATA, "the Vorbis sound is damaged"); break; }
        for (uint64_t i = 0; i < o.n * ch; i++) if (!isfinite(o.v[i])) o.v[i] = 0;
        if (o.n) rc = mdr_put(&s->mine, o.v, o.n * ch * 4, err, errlen);
        o.n = 0;
    }
    free(o.v); xkv_free(x); if (!rc && !s->mine.n) rc = vu_fail(err, errlen, VU_E_DATA, "the Vorbis sound is damaged");
    if (!rc) rc = mdr_done(&s->mine, err, errlen);
    if (!rc) { mds_mine(s, ch, rate); if (f->end > 0 && (uint64_t)f->end < s->n) s->n = (uint64_t)f->end; }
    return rc;
}

/* ---- where the PCM of a file begins. 0, or -1: it is no such file, or packed in a way that is not read here. Also those that db/exec does not know: CAF, W64, RF64, VOC */
static int mds_wav_head(const uint8_t *p, uint64_t n, MdsPcm *s) {
    static const uint8_t w64[16] = {'r', 'i', 'f', 'f', 0x2E, 0x91, 0xCF, 0x11, 0xA5, 0xD6, 0x28, 0xDB, 0x04, 0xC1, 0, 0}; const int wide = n > 40 && !memcmp(p, w64, 16), rf = xg_is(p, n, 0, "RF64") || xg_is(p, n, 0, "BW64"); uint64_t big = 0, size = 0; uint32_t kind = 0, bits = 0, each = 0; int have = 0;
    if (!wide && !rf && !xg_is(p, n, 0, "RIFF")) return -1;
    for (uint64_t at = wide ? 40 : 12; at < n && n - at >= (wide ? 24u : 8u) && !have;) {
        const uint64_t head = wide ? 24 : 8; uint64_t m = wide ? (uint64_t)xg_l32(p + at + 16) | (uint64_t)xg_l32(p + at + 20) << 32 : xg_l32(p + at + 4); if (wide) { if (m < 24) return -1; m -= 24; }
        const uint8_t *b = p + at + head; const uint64_t left = n - at - head; if (!memcmp(p + at, "ds64", 4) && m >= 28 && left >= 28) big = (uint64_t)xg_l32(b + 8) | (uint64_t)xg_l32(b + 12) << 32;
        if (!memcmp(p + at, "fmt ", 4) && m >= 16 && left >= 26) { kind = xg_l16(b); s->ch = xg_l16(b + 2); s->rate = xg_l32(b + 4); each = xg_l16(b + 12); bits = xg_l16(b + 14); if (kind == 0xFFFE && m >= 26) kind = xg_l16(b + 24); }
        if (!memcmp(p + at, "data", 4)) { if (rf && m == 0xFFFFFFFF && big) m = big; size = m < left ? m : left; s->at = at + head; have = 1; break; }
        if (m > left) break;
        at += head + (wide ? (m + 7) / 8 * 8 : m + (m & 1));
    }
    const uint32_t w = (bits + 7) / 8; if (!have || !s->ch || !(s->rate > 0) || each != w * s->ch) return -1;
    if (kind == 1 ? w < 1 || w > 4 : kind == 3 ? w != 4 && w != 8 : (kind != 6 && kind != 7) || w != 1) return -1;
    s->bits = 8 * w; s->kind = kind == 1 ? w == 1 ? 4 : 0 : kind == 3 ? 1 : kind == 6 ? 3 : 2; s->n = size / each; return 0;
}
static double mds_double(const uint8_t *p) { double d; const uint64_t u = xg_b64(p); memcpy(&d, &u, 8); return d; }
static int mds_caf_head(const uint8_t *p, uint64_t n, MdsPcm *s) {
    uint32_t each = 0; int known = 0; if (!xg_is(p, n, 0, "caff") || n < 64) return -1;
    for (uint64_t at = 8; at < n && n - at >= 12;) {
        const uint64_t left = n - at - 12; uint64_t m = xg_b64(p + at + 4); const uint8_t *b = p + at + 12;
        if (!memcmp(p + at, "desc", 4) && left >= 32) { const uint32_t flags = xg_b32(b + 12); s->rate = mds_double(b); each = xg_b32(b + 16); s->ch = xg_b32(b + 24); s->bits = xg_b32(b + 28); known = !memcmp(b + 8, "lpcm", 4) ? 1 : !memcmp(b + 8, "ulaw", 4) ? 2 : !memcmp(b + 8, "alaw", 4) ? 3 : 0; s->big = !(flags & 2); s->kind = known > 1 ? known : flags & 1 ? 1 : 0; if (known > 1) s->bits = 8; }
        if (!memcmp(p + at, "data", 4) && known && left >= 4) { if (m > left) m = left; if (!s->ch || !s->bits || s->bits % 8 || s->bits > 64 || each != s->ch * s->bits / 8 || (s->kind == 1 ? s->bits < 32 : s->bits > 32) || !(s->rate > 0)) return -1; s->at = at + 16; s->n = (m - 4) / each; return 0; }
        if (m > left) break;
        at += 12 + m;
    }
    return -1;
}
static int mds_voc(const uint8_t *p, uint64_t n, MdsPcm *s, char *err, size_t errlen) {      /* its blocks are put together */
    int rc = VU_OK; if (!xg_is(p, n, 0, "Creative Voice File\x1a") || n < 26) return -1;
    for (uint64_t at = xg_l16(p + 20); !rc && at < n && p[at] && n - at >= 4;) {
        uint64_t m = xg_l32(p + at) >> 8, skip = 0; const uint8_t *b = p + at + 4; const int kind = p[at]; if (m > n - at - 4) m = n - at - 4;
        if (kind == 1 && m >= 2 && !s->ch) { if (b[1]) return -1; s->ch = 1; s->bits = 8; s->kind = 4; s->rate = 1e6 / (256 - b[0]); skip = 2; } else if (kind == 1) skip = 2; else if (kind == 9 && m >= 12) { const uint32_t c = xg_l16(b + 6); if (!s->ch) { s->rate = xg_l32(b); s->bits = b[4]; s->ch = b[5]; s->kind = c == 6 ? 3 : c == 7 ? 2 : s->bits == 8 ? 4 : 0; if (c && c != 4 && c != 6 && c != 7) return -1; } skip = 12; } else skip = kind == 2 ? 0 : m;
        if (m > skip) rc = mdr_put(&s->mine, b + skip, m - skip, err, errlen);
        at += 4 + m;
    }
    if (!rc && (!s->ch || (s->bits != 8 && s->bits != 16) || !(s->rate > 0) || !s->mine.n)) return -1;
    if (!rc) rc = mdr_done(&s->mine, err, errlen);
    s->own = 1; if (!rc) s->n = s->mine.n / ((uint64_t)s->ch * s->bits / 8); return rc;
}
/* 0: f says what it is, for the kinds that db/exec does not know */
static int mds_know(const uint8_t *p, uint64_t n, XgInfo *f) {
    MdsPcm s; memset(&s, 0, sizeof s); memset(f, 0, sizeof *f); f->bytes = n; f->kind = XG_SOUND; f->codec = "pcm";
    if (xg_is(p, n, 0, "caff")) f->format = "caf"; else if (xg_is(p, n, 0, "RF64") || xg_is(p, n, 0, "BW64")) f->format = "wav"; else if (xg_is(p, n, 0, "riff")) f->format = "w64"; else if (xg_is(p, n, 0, "Creative Voice File\x1a") && n > 26) { f->format = "voc"; f->bits = 8; f->channels = 1; return 0; } else return -1;
    if (mds_caf_head(p, n, &s) && mds_wav_head(p, n, &s)) return -1;
    f->channels = s.ch; f->bits = s.bits; f->rate = s.rate; f->frames = s.n; f->seconds = (double)s.n / s.rate; if (s.kind == 2 || s.kind == 3) f->codec = s.kind == 2 ? "ulaw" : "alaw";
    return 0;
}
/* the sound of a film: its pieces, put together */
static int mds_film(const uint8_t *p, uint64_t n, const XgInfo *f, MdsPcm *s, char *err, size_t errlen) {
    XkFeed d; MdaRoom r; int rc = VU_OK; uint64_t at = 12, b, len; memset(&r, 0, sizeof r); memset(&d, 0, sizeof d); const int avi = !strcmp(f->format, "avi"); const char *codec = f->sound ? f->sound : ""; uint32_t bits = 16, kind = 0, ch = f->channels; double rate = f->rate; int big = 0;
    if (avi) {
        if (strcmp(codec, "pcm") && strcmp(codec, "mp3") && strcmp(codec, "ulaw") && strcmp(codec, "alaw")) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this film is packed as %s, which is not read here", codec);
        const uint8_t *name; for (uint64_t was = 12, a = 12; xfo_chunk(p, n, &a, &name, &b, &len); was = a) { if (!memcmp(name, "LIST", 4) && len >= 4) { if (!memcmp(p + b, "movi", 4)) break; a = was + 12; continue; } if (!memcmp(name, "strh", 4)) kind = len >= 4 && !memcmp(p + b, "auds", 4); if (!memcmp(name, "strf", 4) && kind == 1 && len >= 16) { bits = xg_l16(p + b + 14); if (xg_l16(p + b) == 3) kind = 9; else kind = 8; } }
        const int real = kind == 9; kind = codec[0] == 'u' ? 2 : codec[0] == 'a' ? 3 : real ? 1 : bits == 8 ? 4 : 0; if (kind == 2 || kind == 3) bits = 8;
        while (!rc && xfo_avi_next(p, n, &at, 'w', &b, &len)) rc = mdr_put(&r, p + b, len, err, errlen);
    } else {
        const int no = xk_feed(p, n, f, 2, &d); codec = d.t.codec ? d.t.codec : ""; if (no) { xk_feed_free(&d); return vu_fail(err, errlen, VU_E_DATA, "the sound of this film cannot be found"); }
        if (!strcmp(codec, "vorbis")) { rc = mds_vorbis(p, n, &d, s, err, errlen); xk_feed_free(&d); return rc; }
        const int flac = !strcmp(codec, "flac"), pcm = !strcmp(codec, "pcm") || !strcmp(codec, "ulaw") || !strcmp(codec, "alaw"); ch = d.t.ch; rate = d.t.rate;
        if (!flac && !pcm && strcmp(codec, "mp3")) { xk_feed_free(&d); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this film is packed as %s, which is not read here", codec); }
        if (pcm) {
            const char *e = d.t.entry ? (const char *)d.t.entry + 4 : "sowt"; const int law = codec[0] != 'p'; bits = law ? 8 : !memcmp(e, "in24", 4) ? 24 : !memcmp(e, "in32", 4) || !memcmp(e, "fl32", 4) ? 32 : !memcmp(e, "fl64", 4) ? 64 : d.t.bits; kind = law ? codec[0] == 'u' ? 2 : 3 : e[0] == 'f' ? 1 : 0; big = memcmp(e, "sowt", 4) != 0;
            if (!memcmp(e, "lpcm", 4) || !ch || !(rate > 0) || (bits != 8 && bits != 16 && bits != 24 && bits != 32 && bits != 64) || (kind != 1 && bits > 32)) { xk_feed_free(&d); return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this film is written in a way that is not read here"); }
        }
        if (flac) { const uint64_t skip = d.t.entry ? 4 : 0; if (!d.t.conf || d.t.nconf < skip + 4) rc = vu_fail(err, errlen, VU_E_DATA, "the sound of this film is damaged"); else { if (skip) rc = mdr_put(&r, "fLaC", 4, err, errlen); if (!rc) rc = mdr_put(&r, d.t.conf + skip, d.t.nconf - skip, err, errlen); } }
        const uint64_t each = (uint64_t)ch * bits / 8; uint64_t from = 0;
        for (uint64_t k = 0; k < d.k.n && !rc; k++) {
            const XtaPacket *q = &d.k.v[k]; if (!k || q->at != q[-1].at + 1) from = k;      /* a size of 1 means one moment: its real place follows from the first of its heap */
            const uint64_t to = pcm && q->size == 1 && each > 1 ? d.k.v[from].at + (k - from) * each : q->at; len = pcm && q->size == 1 ? each : q->size; if (to >= n) break;
            rc = mdr_put(&r, p + to, len < n - to ? len : n - to, err, errlen);
        }
        xk_feed_free(&d);
    }
    if (!rc) rc = mdr_done(&r, err, errlen);
    if (!rc && !strcmp(codec, "mp3")) { rc = mds_mp3(r.p, r.n, s, err, errlen); mdr_free(&r); return rc; }
    if (!rc && !strcmp(codec, "flac")) { rc = r.n < 42 || memcmp(r.p, "fLaC", 4) ? vu_fail(err, errlen, VU_E_DATA, "the sound of this film is damaged") : mds_flac(r.p, r.n, s, err, errlen); mdr_free(&r); return rc; }
    if (!rc && (!ch || !bits || bits % 8 || bits > 64 || !(rate > 0))) rc = vu_fail(err, errlen, VU_E_DATA, "the sound of this film is damaged");
    if (rc) { mdr_free(&r); return rc; }
    s->mine = r; s->own = 1; s->ch = ch; s->bits = bits; s->kind = (int)kind; s->big = big; s->rate = rate; s->n = r.n / ((uint64_t)ch * bits / 8); return VU_OK;
}
static int mds_open(const uint8_t *p, uint64_t n, const XgInfo *f, MdsPcm *s, char *err, size_t errlen) {
    XfoPcm h; int rc = VU_OK; memset(s, 0, sizeof *s);
    if (f->kind == XG_VIDEO) rc = mds_film(p, n, f, s, err, errlen);
    else if (!strcmp(f->format, "flac")) rc = n < 42 ? vu_fail(err, errlen, VU_E_DATA, "the FLAC file is damaged") : mds_flac(p, n, s, err, errlen);
    else if (!strcmp(f->format, "mp3")) rc = mds_mp3(p, n, s, err, errlen);
    else if (!strcmp(f->format, "voc")) { rc = mds_voc(p, n, s, err, errlen); if (rc < 0 && rc != VU_E_FULL && !err[0]) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this VOC file is packed in a way that is not read here"); }
    else if (!strcmp(f->format, "aiff") || !strcmp(f->format, "au")) {
        if (f->format[1] == 'i' ? xfo_aiff_head(p, n, &h) : xfo_au_head(p, n, &h)) rc = vu_fail(err, errlen, VU_E_DATA, "this file is damaged, or of a kind that is not read here");
        else { s->at = (uint64_t)(h.data - p); s->n = h.frames; s->ch = h.ch; s->bits = h.bits; s->kind = h.kind; s->big = h.big; s->rate = h.rate; }
    } else if (!strcmp(f->format, "wav") || !strcmp(f->format, "w64")) { if (mds_wav_head(p, n, s)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "this WAV file is damaged, or its samples are packed"); }
    else if (!strcmp(f->format, "caf")) { if (mds_caf_head(p, n, s)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this CAF file is packed in a way that is not read here"); }
    else {
        XkFeed d; if (xk_feed(p, n, f, 2, &d)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this %s file is not read here", f->format);
        else if (d.t.codec && !strcmp(d.t.codec, "vorbis")) rc = mds_vorbis(p, n, &d, s, err, errlen);
        else { xk_feed_free(&d); return mds_film(p, n, f, s, err, errlen); }
        xk_feed_free(&d);
    }
    if (!rc && (!s->n || !s->ch || s->ch > 64)) rc = vu_fail(err, errlen, VU_E_DATA, "there is no sound in it");
    if (rc) { mdr_free(&s->mine); memset(s, 0, sizeof *s); }
    return rc;
}
