/* packets.c: films and sounds that Vcol does not decode (H.264, AAC, VP9 ..): what can be done without looking into their packets. Part of ../media.c
 *
 * The packets are copied as they are and the lists of the file are written anew. That is enough for a part of the film, for turning it by quarters, for taking the sound or the pictures out, and for new tags; it loses nothing,
 * and no decoder or encoder is needed, so no patent is touched. MP4, MOV and M4A, and Matroska and WebM.
 * A part has to begin with a picture that needs no other one. In MP4 the file says that the pictures before the wanted moment are not shown (edit list); Matroska has no such thing: there the part begins a little earlier. */
typedef struct { double from, to; int quarter, pictures, sound, tag, bare; const XtaTags *tags; } MdpHow;      /* seconds; to < 0: all of it. quarter: against the clock. pictures, sound: they stay. tag: the tags become these; with NULL all notes go, with bare those that were there */
typedef struct { uint64_t at; int64_t dts; int32_t late; uint32_t size, len; uint8_t key, track; } MdpOne;
typedef struct { MdpOne *v; uint64_t n, cap; } MdpList;
typedef struct { XtaTrack r; const uint8_t *box; uint64_t nbox, first; int64_t begin; double lasts; int keep; WJBuf stts, ctts, stsc, stsz, co64, stss; uint64_t nstts, nctts, nstsc, nstss, n, run; uint32_t len, each; int32_t late; uint32_t nlen, nlate; int signs, same; } MdpTrack;      /* begin: the moment of the first packet that is shown, from the first one that is there */

static void mdp_add(MdpList *l, const MdpOne *o) { if (l->n == l->cap) { l->cap = l->cap * 2 + 4096; l->v = (MdpOne *)edit_xrealloc(l->v, (size_t)l->cap * sizeof *l->v); } l->v[l->n++] = *o; }
static int mdp_by_place(const void *a, const void *b) { const MdpOne *x = (const MdpOne *)a, *y = (const MdpOne *)b; return x->at < y->at ? -1 : x->at > y->at; }
/* the packets of a track with times in its own ticks: as xta_mp4_packets in db/exec/tags.c, which gives seconds */
static void mdp_samples(const XtaTrack *r, uint64_t n, uint8_t track, MdpList *l) {
    if (!r->stsz || !r->stco || !r->stsc || !r->nstsc) return;
    uint64_t chunk = 0, in = 0, off = 0, sc = 0, tt = 0, ct = 0, key = 0, time = 0; uint32_t left = r->nstts ? xg_b32(r->stts) : 0, cleft = r->nctts ? xg_b32(r->ctts) : 0; const uint32_t all = xg_b32(r->stsz);
    for (uint64_t s = 0; s < r->nstsz; s++) {
        while (sc + 1 < r->nstsc && chunk + 1 >= xg_b32(r->stsc + 12 * (sc + 1))) sc++;
        if (in && in >= xg_b32(r->stsc + 12 * sc + 4)) { chunk++; in = 0; while (sc + 1 < r->nstsc && chunk + 1 >= xg_b32(r->stsc + 12 * (sc + 1))) sc++; }
        if (chunk >= r->nstco) return;
        if (!in) off = r->wide ? xg_b64(r->stco + 8 * chunk) : xg_b32(r->stco + 4 * chunk);
        while (!left && tt + 1 < r->nstts) { tt++; left = xg_b32(r->stts + 8 * tt); }
        while (!cleft && ct + 1 < r->nctts) { ct++; cleft = xg_b32(r->ctts + 8 * ct); }
        while (key < r->nstss && xg_b32(r->stss + 4 * key) < s + 1) key++;
        MdpOne o; o.at = off; o.dts = (int64_t)time; o.size = all ? all : xg_b32(r->stsz + 8 + 4 * s); o.len = r->nstts ? xg_b32(r->stts + 8 * tt + 4) : 0; o.late = r->nctts ? (int32_t)xg_b32(r->ctts + 8 * ct + 4) : 0; o.key = !r->stss || (key < r->nstss && xg_b32(r->stss + 4 * key) == s + 1); o.track = track;
        if (off > n || o.size > n - off) return;
        mdp_add(l, &o); off += o.size; time += o.len; in++;
        if (left) left--;
        if (cleft) cleft--;
    }
}
/* title and so on, as xta_write_mp4 lays them out; old: the udta that was there */
static void mdp_udta(const uint8_t *udta, uint64_t nu, const XtaTags *t, WJBuf *b) {
    uint64_t nt = 0, ni = 0, k, m, at = 0, was = 0; const uint8_t *meta = udta ? xta_inside(udta, nu, "meta", &nt) : NULL, *name, *d; if (nt < 4) meta = NULL;
    const uint64_t v = meta && nt >= 8 && !memcmp(meta + 4, "hdlr", 4) ? 0 : 4, u = xta_box_open(b, "udta"); if (udta) xta_others(b, udta, nu, "meta", "meta");
    const uint64_t e = xta_box_open(b, "meta"); if (v) xfo_put(b, 0, 4, 1);
    if (!meta || !xta_inside(meta + v, nt - v, "hdlr", &k)) { const uint64_t h = xta_box_open(b, "hdlr"); xfo_put(b, 0, 8, 1); wjb_put(b, "mdirappl", 8); xfo_put(b, 0, 8, 1); xfo_put(b, 0, 1, 1); xta_box_shut(b, h); }
    if (meta) xta_others(b, meta + v, nt - v, "ilst", "ilst");
    const uint8_t *ilst = meta ? xta_inside(meta + v, nt - v, "ilst", &ni) : NULL; const uint64_t l = xta_box_open(b, "ilst"); xta_make_ilst(t, ilst, ni, b);
    if (ilst) while (xta_box(ilst, ni, &at, &name, &d, &m)) { if (!xta_mp4_known(name, d, m)) wjb_put(b, ilst + was, at - was); was = at; }
    xta_box_shut(b, l); xta_box_shut(b, e); xta_box_shut(b, u);
}
/* a table of an MP4 file: name, how many entries, their bytes */
static void mdf_table(WJBuf *b, const char *name, uint64_t many, const WJBuf *t) { const uint64_t a = xta_box_open(b, name); xfo_put(b, 0, 4, 1); xfo_put(b, many, 4, 1); wjb_put(b, t->p, t->n); xta_box_shut(b, a); }
static void mdp_say(uint8_t *p, uint64_t v, int bytes) { if (bytes == 4 && v > 0xFFFFFFFF) v = 0xFFFFFFFF; for (int k = 0; k < bytes; k++) p[bytes - 1 - k] = (uint8_t)(v >> 8 * k); }
/* a box with a head of the kind mvhd, tkhd or mdhd: another length. at: of the length in version 0; in 1 the two dates before it take 8 bytes more */
static void mdp_head(WJBuf *b, const char *name, const uint8_t *d, uint64_t m, uint64_t at, double len, double ticks) {
    const uint64_t a = xta_box_open(b, name), from = b->n; wjb_put(b, d, m); const int wide = m && d[0] == 1; const uint64_t to = at + (wide ? 8 : 0); if (len >= 0 && m >= to + (wide ? 8 : 4)) mdp_say(b->p + from + to, (uint64_t)llround(len * ticks), wide ? 8 : 4);
    xta_box_shut(b, a);
}
/* the matrix of tkhd says how the film is turned when it is shown */
static void mdp_turn(uint8_t *tkhd, uint64_t m, int quarter) {
    const uint64_t at = tkhd[0] == 1 ? 52 : 40; if (m < at + 44) return;
    uint8_t *p = tkhd + at; double v[6]; for (int k = 0; k < 6; k++) v[k] = (int32_t)xg_b32(p + 4 * (k / 2 * 3 + k % 2)) / 65536.0;      /* a b, c d, x y */
    const double w = xg_b32(p + 36) / 65536.0, h = xg_b32(p + 40) / 65536.0;
    for (; quarter > 0; quarter--) { const double a = v[0], c = v[2]; v[0] = v[1]; v[2] = v[3]; v[1] = -a; v[3] = -c; }
    v[4] = -(fmin(0, v[0] * w) + fmin(0, v[2] * h)); v[5] = -(fmin(0, v[1] * w) + fmin(0, v[3] * h));      /* its upper left corner stays at 0, 0 */
    for (int k = 0; k < 6; k++) mdp_say(p + 4 * (k / 2 * 3 + k % 2), (uint32_t)(int32_t)llround(v[k] * 65536), 4);
}
/* packets of one track that the part needs: l[lo .. *hi) of what mdp_samples gave */
static void mdp_part(const MdpTrack *t, const MdpHow *how, const MdpOne *v, uint64_t n, uint64_t *lo, uint64_t *hi, int64_t *begin) {
    const double unit = t->r.unit, from = (how->from + t->r.start) * unit, to = (how->to + t->r.start) * unit; uint64_t a = 0, b = n; const int64_t f = llround(from);
    if (t->r.type == 1) { for (uint64_t k = 0; k < n && v[k].dts <= f; k++) if (v[k].key && v[k].dts + v[k].late <= f) a = k; }
    else { while (a + 1 < n && v[a + 1].dts <= f) a++; if (t->r.codec && strcmp(t->r.codec, "pcm")) a = a > 2 ? a - 2 : 0; }      /* two packets more, from which the decoder learns; they are not heard */
    for (b = a; b < n && (b == a || (double)v[b].dts < to); b++) continue;
    *lo = a; *hi = b; *begin = f - (n ? v[a].dts : 0); if (*begin < 0) *begin = 0;
}
static void mdp_put_stts(MdpTrack *t) { if (t->nlen) { xfo_put(&t->stts, t->nlen, 4, 1); xfo_put(&t->stts, t->len, 4, 1); t->nstts++; } }
static void mdp_put_ctts(MdpTrack *t) { if (t->nlate) { xfo_put(&t->ctts, t->nlate, 4, 1); xfo_put(&t->ctts, (uint32_t)t->late, 4, 1); t->nctts++; } }
static void mdp_put_run(MdpTrack *t, uint64_t chunk) { const uint64_t k = t->stsc.n; if (t->run && (!k || xg_b32(t->stsc.p + k - 8) != t->run)) { xfo_put(&t->stsc, chunk, 4, 1); xfo_put(&t->stsc, t->run, 4, 1); xfo_put(&t->stsc, 1, 4, 1); t->nstsc++; } t->run = 0; }
static void mdp_trak(MdpTrack *t, const MdpHow *how, double movie, WJBuf *b) {
    uint64_t m, k, at = 0; const uint8_t *name, *d, *mdia = NULL, *minf = NULL; uint64_t nd = 0, nf = 0; const double len = how->to < 0 ? -1 : t->lasts; const uint64_t box = xta_box_open(b, "trak");
    while (xta_box(t->box, t->nbox, &at, &name, &d, &m)) {
        if (!memcmp(name, "tkhd", 4)) { const uint64_t was = b->n + 8; mdp_head(b, "tkhd", d, m, 20, len, movie); if (how->quarter && t->r.type == 1) mdp_turn(b->p + was, m, how->quarter); }
        else if (!memcmp(name, "edts", 4)) { if (how->to < 0) { const uint64_t e = xta_box_open(b, "edts"); wjb_put(b, d, m); xta_box_shut(b, e); } }
        else if (!memcmp(name, "mdia", 4)) { mdia = d; nd = m; }
        else if (memcmp(name, "tref", 4) && !(how->tag && !how->tags)) { const uint64_t e = xta_box_open(b, (const char *)name); wjb_put(b, d, m); xta_box_shut(b, e); }
    }
    if (how->to >= 0) { const uint64_t e = xta_box_open(b, "edts"), l = xta_box_open(b, "elst"); xfo_put(b, 0x01000000, 4, 1); xfo_put(b, 1, 4, 1); xfo_put(b, (uint64_t)llround(t->lasts * movie), 8, 1); xfo_put(b, (uint64_t)t->begin, 8, 1); xfo_put(b, 0x10000, 4, 1); xta_box_shut(b, l); xta_box_shut(b, e); }
    double ticks = 0; for (uint64_t i = 0; i + 8 <= t->stts.n; i += 8) ticks += (double)xg_b32(t->stts.p + i) * xg_b32(t->stts.p + i + 4);
    const uint64_t md = xta_box_open(b, "mdia"); for (at = 0; xta_box(mdia, nd, &at, &name, &d, &m);) { if (!memcmp(name, "mdhd", 4)) mdp_head(b, "mdhd", d, m, 16, how->to < 0 ? -1 : ticks, 1); else if (!memcmp(name, "minf", 4)) { minf = d; nf = m; } else { const uint64_t e = xta_box_open(b, (const char *)name); wjb_put(b, d, m); xta_box_shut(b, e); } }
    const uint64_t mi = xta_box_open(b, "minf"); xta_others(b, minf, nf, "stbl", "stbl"); const uint8_t *stbl = xta_inside(minf, nf, "stbl", &k); const uint64_t st = xta_box_open(b, "stbl"); if (stbl && (d = xta_inside(stbl, k, "stsd", &m))) { const uint64_t e = xta_box_open(b, "stsd"); wjb_put(b, d, m); xta_box_shut(b, e); }
    mdf_table(b, "stts", t->nstts, &t->stts); if (t->r.ctts) { mdf_table(b, "ctts", t->nctts, &t->ctts); if (t->signs) b->p[b->n - t->ctts.n - 8] = 1; }
    if (t->r.stss) mdf_table(b, "stss", t->nstss, &t->stss);
    mdf_table(b, "stsc", t->nstsc, &t->stsc); const uint64_t z = xta_box_open(b, "stsz"); xfo_put(b, 0, 4, 1); xfo_put(b, t->same ? t->each : 0, 4, 1); xfo_put(b, t->n, 4, 1); if (!t->same) wjb_put(b, t->stsz.p, t->stsz.n);
    xta_box_shut(b, z); mdf_table(b, "co64", t->co64.n / 8, &t->co64); xta_box_shut(b, st); xta_box_shut(b, mi); xta_box_shut(b, md); xta_box_shut(b, box);
}
static int mdp_mp4_out(const uint8_t *p, uint64_t n, const MdpHow *how, MdaSink *k) {
    uint64_t at = 0, m, nm = 0, nu = 0, nh = 0; const uint8_t *name, *d, *moov = NULL, *brand = NULL; uint64_t nbrand = 0; int parts = 0, rc = VU_OK; while (xta_box(p, n, &at, &name, &d, &m)) { if (!memcmp(name, "moov", 4) && !moov) { moov = d; nm = m; } if (!memcmp(name, "ftyp", 4) && !brand) { brand = d; nbrand = m; } if (!memcmp(name, "moof", 4)) parts = 1; }
    if (parts || (moov && xta_inside(moov, nm, "mvex", &m))) return vu_fail(k->err, k->errlen, VU_E_UNSUPPORTED, "this MP4 file comes in fragments, which are not put together here; a program of your own (ffmpeg) does that");
    const uint8_t *mvhd = moov ? xta_inside(moov, nm, "mvhd", &nh) : NULL; if (!mvhd || nh < 32) return vu_fail(k->err, k->errlen, VU_E_DATA, "this MP4 file is damaged");
    const double movie = xg_b32(mvhd + (mvhd[0] == 1 ? 20 : 12)) ? xg_b32(mvhd + (mvhd[0] == 1 ? 20 : 12)) : 1; XtaTrack *r = (XtaTrack *)edit_xcalloc(XTA_TRACKS * sizeof *r); MdpTrack *t = (MdpTrack *)edit_xcalloc(XTA_TRACKS * sizeof *t); const uint32_t many = xta_mp4_tracks(p, n, r); uint32_t have = 0; double longest = 0; MdpList l = {NULL, 0, 0};
    for (at = 0; have < many && xta_box(moov, nm, &at, &name, &d, &m);) {      /* the same ones, in the same order, as xta_mp4_tracks counts */
        uint64_t x, y; const uint8_t *q; if (memcmp(name, "trak", 4) || !(q = xta_inside(d, m, "mdia", &x)) || !(q = xta_inside(q, x, "minf", &y)) || !xta_inside(q, y, "stbl", &x)) continue;
        MdpTrack *o = &t[have]; o->r = r[have]; o->box = d; o->nbox = m; o->same = 1; o->keep = (o->r.type == 1 && how->pictures) || (o->r.type == 2 && how->sound); have++; if (!o->keep) continue;
        const uint64_t was = l.n; mdp_samples(&o->r, n, (uint8_t)(have - 1), &l); uint64_t lo = 0, hi = l.n - was; const MdpOne *v = l.v + was; if (l.n == was) { o->keep = 0; continue; }
        const MdpOne *z = &l.v[l.n - 1]; const double end = (double)(z->dts + z->len) / o->r.unit - o->r.start; o->lasts = end;
        if (how->to >= 0) { if (how->from >= end) { o->keep = 0; l.n = was; continue; } mdp_part(o, how, v, l.n - was, &lo, &hi, &o->begin); o->lasts = fmin(how->to, end) - how->from; memmove(l.v + was, l.v + was + lo, (size_t)(hi - lo) * sizeof *l.v); l.n = was + hi - lo; }
        longest = fmax(longest, o->lasts);
    }
    if (have != many) rc = vu_fail(k->err, k->errlen, VU_E_DATA, "this MP4 file is damaged"); else if (!l.n) rc = vu_fail(k->err, k->errlen, VU_E_DATA, "nothing of the film lies there");
    for (uint64_t q = 0; q < l.n && !rc; q++) {                       /* the tables that go by time, track by track */
        MdpTrack *o = &t[l.v[q].track]; const MdpOne *e = &l.v[q]; o->n++; if (o->nlen && o->len != e->len) { mdp_put_stts(o); o->nlen = 0; } o->len = e->len; o->nlen++;
        if (o->r.ctts) { if (o->nlate && o->late != e->late) { mdp_put_ctts(o); o->nlate = 0; } o->late = e->late; o->nlate++; o->signs |= e->late < 0; }
        if (o->r.stss && e->key) { xfo_put(&o->stss, o->n, 4, 1); o->nstss++; }
        if (o->n == 1) o->each = e->size; else if (o->each != e->size) o->same = 0;
        xfo_put(&o->stsz, e->size, 4, 1);
    }
    for (uint32_t q = 0; q < have; q++) { mdp_put_stts(&t[q]); mdp_put_ctts(&t[q]); if (t[q].same && !t[q].each) t[q].same = 0; }
    if (!rc) {
        qsort(l.v, (size_t)l.n, sizeof *l.v, mdp_by_place); WJBuf b = {NULL, 0, 0};      /* in the order in which they lay, which keeps pictures and sound close together */
        const int alone = !how->pictures && !(brand && nbrand > 3 && !memcmp(brand, "M4A", 3)); uint64_t e = xta_box_open(&b, "ftyp"); if (alone) wjb_put(&b, "M4A \0\0\0\0M4A mp42isom", 20); else if (brand) wjb_put(&b, brand, nbrand); xta_box_shut(&b, e); mdk_put(k, b.p, b.n); b.n = 0;
        mdk_num(k, 1, 4, 1); mdk_put(k, "mdat", 4); const uint64_t size = mdk_at(k); mdk_num(k, 0, 8, 1); int last = -1; uint64_t begun = 0;
        for (uint64_t q = 0; q < l.n && !k->rc; q++) { const MdpOne *o = &l.v[q]; MdpTrack *c = &t[o->track]; const uint64_t here = mdk_at(k); if (o->track != last || here - begun > 1u << 20) { if (last >= 0) mdp_put_run(&t[last], t[last].co64.n / 8); xfo_put(&c->co64, here, 8, 1); last = o->track; begun = here; } c->run++; mdk_put(k, p + o->at, o->size); }
        if (last >= 0) mdp_put_run(&t[last], t[last].co64.n / 8);
        mdk_patch(k, size, mdk_at(k) - size + 8, 8, 1); e = xta_box_open(&b, "moov"); mdp_head(&b, "mvhd", mvhd, nh, 16, how->to < 0 ? -1 : longest, movie); for (uint32_t q = 0; q < have; q++) if (t[q].keep) mdp_trak(&t[q], how, movie, &b);
        const uint8_t *udta = xta_inside(moov, nm, "udta", &nu); for (at = 0; xta_box(moov, nm, &at, &name, &d, &m);) if (memcmp(name, "mvhd", 4) && memcmp(name, "trak", 4) && memcmp(name, "udta", 4) && !(how->tag && !how->tags && !memcmp(name, "meta", 4))) { const uint64_t w = xta_box_open(&b, (const char *)name); wjb_put(&b, d, m); xta_box_shut(&b, w); }
        if (how->tag) { if (how->tags) mdp_udta(how->bare ? NULL : udta, how->bare ? 0 : nu, how->tags, &b); } else if (udta) { const uint64_t w = xta_box_open(&b, "udta"); wjb_put(&b, udta, nu); xta_box_shut(&b, w); }
        xta_box_shut(&b, e); if (b.n > 0xFFFFFFF0u) rc = vu_fail(k->err, k->errlen, VU_E_LIMIT, "this film is too long"); else mdk_put(k, b.p, b.n);
        free(b.p);
    }
    for (uint32_t q = 0; q < have; q++) { free(t[q].stts.p); free(t[q].ctts.p); free(t[q].stsc.p); free(t[q].stsz.p); free(t[q].co64.p); free(t[q].stss.p); }
    free(t); free(r); free(l.v); return rc ? rc : k->rc;
}

/* ---- Matroska and WebM: elements with a number, a length and what is in them */
static void mdp_id(WJBuf *b, uint32_t id) { xfo_put(b, id, id > 0xFFFFFF ? 4 : id > 0xFFFF ? 3 : id > 0xFF ? 2 : 1, 1); }
static uint64_t mdp_open(WJBuf *b, uint32_t id) { mdp_id(b, id); xfo_put(b, 0x0100000000000000ull, 8, 1); return b->n; }
static void mdp_shut(WJBuf *b, uint64_t at) { mdp_say(b->p + at - 8, 0x0100000000000000ull | (b->n - at), 8); }
static void mdp_uint(WJBuf *b, uint32_t id, uint64_t v) { mdp_id(b, id); xfo_put(b, 0x88, 1, 1); xfo_put(b, v, 8, 1); }
static int mdp_mkv_out(const uint8_t *p, uint64_t n, const MdpHow *how, MdaSink *k) {
    XtaTrack *r = (XtaTrack *)edit_xcalloc(XTA_TRACKS * sizeof *r), *spare = (XtaTrack *)edit_xcalloc(XTA_TRACKS * sizeof *spare); const uint32_t many = xta_mkv(p, n, r, 0, NULL); const uint8_t *tracks = NULL; uint64_t ntracks = 0, head = 0; int rc = VU_OK; MdpList l = {NULL, 0, 0}; double begin = 0, end = 0;
    for (uint64_t at = 0; at < n;) { const uint64_t id = xg_vint(p, n, &at, 1); uint64_t len = xg_vint(p, n, &at, 0); if (id == UINT64_MAX || at >= n) break; if (len > n - at) len = n - at; if (id == 0x18538067) continue; if (id == 0x1654AE6B) { tracks = p + at; ntracks = len; break; } if (id == 0x1F43B675) break; at += len; if (id == 0x1A45DFA3) head = at; }
    if (!tracks || !head) { free(r); free(spare); return vu_fail(k->err, k->errlen, VU_E_DATA, "this Matroska file is damaged"); }
    for (int turn = 1; turn < 3; turn++) for (uint32_t q = 0; q < many; q++) {      /* pictures first: they say where a part can begin */
        if (r[q].type != (uint32_t)turn || !(turn == 1 ? how->pictures : how->sound)) continue;
        XtaPackets w; memset(&w, 0, sizeof w); w.most = UINT64_MAX; (void)xta_mkv(p, n, spare, r[q].id, &w); uint64_t lo = 0, hi = w.n;
        if (how->to >= 0) {
            if (turn == 1) { for (uint64_t i = 0; i < w.n; i++) if (w.v[i].key && w.v[i].pts <= how->from + 1e-6) lo = i; if (w.n) begin = w.v[lo].pts; } else { if (!how->pictures) begin = how->from; while (lo < w.n && w.v[lo].pts < begin - 1e-6) lo++; }
            hi = lo; for (uint64_t i = lo; i < w.n; i++) if (w.v[i].pts < how->to) hi = i + 1;      /* pictures behind the end stay if one before it needs them */
        }
        for (uint64_t i = lo; i < hi; i++) { const XtaPacket *e = &w.v[i]; if (e->at > n || e->size > n - e->at || e->size > UINT32_MAX) break; const MdpOne o = {e->at, llround((e->pts - begin) * 1000), 0, (uint32_t)e->size, 0, (uint8_t)e->key, (uint8_t)q}; mdp_add(&l, &o); end = fmax(end, e->pts - begin + (e->len > 0 ? e->len : 0)); }
        free(w.v);
    }
    if (how->to >= 0) end = fmin(end, how->to - begin);
    if (!l.n) rc = vu_fail(k->err, k->errlen, VU_E_DATA, "nothing of the film lies there");
    else {
        WJBuf b = {NULL, 0, 0}, cues = {NULL, 0, 0}; uint32_t film = UINT32_MAX; qsort(l.v, (size_t)l.n, sizeof *l.v, mdp_by_place); mdk_put(k, p, head); mdp_id(&b, 0x18538067); mdk_put(k, b.p, b.n); b.n = 0; const uint64_t size = mdk_at(k); mdk_num(k, 0, 8, 1); const uint64_t seg = mdk_at(k); uint64_t to[3], e, s, place[3];
        e = mdp_open(&b, 0x114D9B74); for (int i = 0; i < 3; i++) { static const uint32_t what[3] = {0x1549A966, 0x1654AE6B, 0x1C53BB6B}; s = mdp_open(&b, 0x4DBB); mdp_id(&b, 0x53AB); xfo_put(&b, 0x84, 1, 1); xfo_put(&b, what[i], 4, 1); mdp_uint(&b, 0x53AC, 0); place[i] = b.n - 8; mdp_shut(&b, s); } mdp_shut(&b, e);
        to[0] = b.n; e = mdp_open(&b, 0x1549A966); mdp_uint(&b, 0x2AD7B1, 1000000); { uint64_t u; const double ms = end * 1000; memcpy(&u, &ms, 8); mdp_id(&b, 0x4489); xfo_put(&b, 0x88, 1, 1); xfo_put(&b, u, 8, 1); } for (int i = 0; i < 2; i++) { mdp_id(&b, i ? 0x5741 : 0x4D80); xfo_put(&b, 0x84, 1, 1); wjb_put(&b, "Vcol", 4); } mdp_shut(&b, e);
        to[1] = b.n; e = mdp_open(&b, 0x1654AE6B);
        for (uint64_t at = 0; at < ntracks;) {                        /* the descriptions of the tracks that stay, as they are */
            const uint64_t was = at, id = xg_vint(tracks, ntracks, &at, 1); const uint64_t len = xg_vint(tracks, ntracks, &at, 0); if (id == UINT64_MAX || len > ntracks - at) break;
            uint64_t type = 0; for (uint64_t i = at; i < at + len;) { const uint64_t x = xg_vint(tracks, at + len, &i, 1), y = xg_vint(tracks, at + len, &i, 0); if (x == UINT64_MAX || y > at + len - i) break; if (x == 0x83 && y) type = tracks[i + y - 1]; i += y; }
            if (id == 0xAE && ((type == 1 && how->pictures) || (type == 2 && how->sound))) wjb_put(&b, tracks + was, at + len - was);
            at += len;
        }
        mdp_shut(&b, e); for (int i = 0; i < 2; i++) mdp_say(b.p + place[i], to[i], 8); mdk_put(k, b.p, b.n); for (uint32_t q = 0; q < many && film == UINT32_MAX; q++) if (r[q].type == (how->pictures ? 1u : 2u)) film = q;
        for (uint64_t q = 0; q < l.n && !k->rc;) {                    /* clusters: they begin with a picture that needs no other, or after five seconds */
            const int64_t t0 = l.v[q].dts > 0 ? l.v[q].dts : 0; const uint64_t here = mdk_at(k) - seg, was = q; b.n = 0; const uint64_t c = mdp_open(&b, 0x1F43B675); mdp_uint(&b, 0xE7, (uint64_t)t0); int cue = 0;
            for (; q < l.n; q++) {
                const MdpOne *o = &l.v[q]; const int64_t by = o->dts - t0; if (q > was && (by > 5000 || by < -30000 || (o->track == film && o->key && how->pictures) || b.n > 16u << 20)) break;
                if (o->track == film && o->key && !cue) { cue = 1; s = mdp_open(&cues, 0xBB); mdp_uint(&cues, 0xB3, (uint64_t)(o->dts > 0 ? o->dts : 0)); const uint64_t y = mdp_open(&cues, 0xB7); mdp_uint(&cues, 0xF7, r[film].id); mdp_uint(&cues, 0xF1, here); mdp_shut(&cues, y); mdp_shut(&cues, s); }
                s = mdp_open(&b, 0xA3); if (r[o->track].id < 127) xfo_put(&b, 0x80 | r[o->track].id, 1, 1); else xfo_put(&b, 0x10000000 | r[o->track].id, 4, 1);
                xfo_put(&b, (uint16_t)(int16_t)by, 2, 1); xfo_put(&b, o->key ? 0x80 : 0, 1, 1); wjb_put(&b, p + o->at, o->size); mdp_shut(&b, s);
            }
            mdp_shut(&b, c); mdk_put(k, b.p, b.n);
        }
        to[2] = mdk_at(k) - seg; b.n = 0; e = mdp_open(&b, 0x1C53BB6B); wjb_put(&b, cues.p, cues.n); mdp_shut(&b, e); mdk_put(k, b.p, b.n); mdk_patch(k, seg + place[2], to[2], 8, 1); mdk_patch(k, size, 0x0100000000000000ull | (mdk_at(k) - seg), 8, 1);
        free(b.p); free(cues.p);
    }
    free(r); free(spare); free(l.v); return rc ? rc : k->rc;
}

/* ---- new tags in a sound of any size: the head is written anew, the sound itself is copied. t NULL: all notes go. mp3, flac, wav */
static int mdp_retag(const uint8_t *p, uint64_t n, const char *format, const XtaTags *t, MdaSink *k) {
    if (!strcmp(format, "mp3")) { WJBuf b = {NULL, 0, 0}; uint64_t from = xta_id3_size(p, n); const uint64_t to = n - from >= 128 && !memcmp(p + n - 128, "TAG", 3) ? n - 128 : n; if (t) xta_make_id3(t, &b); mdk_put(k, b.p, b.n); free(b.p); mdk_put(k, p + from, to - from); return k->rc; }
    if (!strcmp(format, "flac")) {
        uint64_t at = 4; WJBuf b = {NULL, 0, 0}; wjb_put(&b, "fLaC", 4); uint64_t tag = 4;
        for (int last = 0, first = 1; !last; first = 0) {
            const uint64_t len = at < n && n - at >= 4 ? xg_b32(p + at) & 0xFFFFFF : UINT64_MAX; if (len == UINT64_MAX || len > n - at - 4) { free(b.p); return vu_fail(k->err, k->errlen, VU_E_DATA, "the FLAC file is damaged"); }
            const int kind = p[at] & 127; last = p[at] >> 7; if (kind != 4 && kind != 1 && !(kind == 6 && !t)) { tag = b.n; wjb_put(&b, p + at, 4 + len); b.p[tag] &= 127; }
            if (first && t) { WJBuf w = {NULL, 0, 0}; xta_make_vorbis(t, &w); if (w.n > 0xFFFFFF) { free(w.p); free(b.p); return vu_fail(k->err, k->errlen, VU_E_LIMIT, "the tags are too long"); } tag = b.n; xfo_put(&b, 4u << 24 | w.n, 4, 1); wjb_put(&b, w.p, w.n); free(w.p); }
            at += 4 + len;
        }
        b.p[tag] |= 128; mdk_put(k, b.p, b.n); free(b.p); mdk_put(k, p + at, n - at); return k->rc;
    }
    const int wide = xg_is(p, n, 0, "RF64") || xg_is(p, n, 0, "BW64"); uint64_t big = 0, riff = 0; mdk_put(k, p, 12);
    for (uint64_t at = 12; at < n && n - at >= 8;) {
        uint64_t len = xg_l32(p + at + 4); const uint8_t *d = p + at + 8; const uint64_t left = n - at - 8; if (!memcmp(p + at, "ds64", 4) && len >= 28 && left >= 28) { big = (uint64_t)xg_l32(d + 8) | (uint64_t)xg_l32(d + 12) << 32; riff = mdk_at(k) + 8; }
        const uint32_t said = (uint32_t)len; if (wide && !memcmp(p + at, "data", 4) && len == 0xFFFFFFFF) len = big;
        if (len > left) len = left;
        if (!((!memcmp(p + at, "LIST", 4) && len >= 4 && !memcmp(d, "INFO", 4)) || !memcmp(p + at, "id3 ", 4) || !memcmp(p + at, "ID3 ", 4) || (!t && (!memcmp(p + at, "bext", 4) || !memcmp(p + at, "iXML", 4) || !memcmp(p + at, "_PMX", 4))))) { mdk_put(k, p + at, 4); mdk_num(k, wide && said == 0xFFFFFFFF ? said : len, 4, 0); mdk_put(k, d, len); if (len & 1) mdk_num(k, 0, 1, 0); }
        if (len >= left) break;
        at += 8 + len + (len & 1);
    }
    mds_info(k, t); const uint64_t all = mdk_at(k) - 8; if (riff) mdk_patch(k, riff, all, 8, 0); else if (all > 0xFFFFFFFF) return vu_fail(k->err, k->errlen, VU_E_LIMIT, "a WAV file of this kind ends at 4 GB"); else mdk_patch(k, 4, all, 4, 0);
    return k->rc;
}
