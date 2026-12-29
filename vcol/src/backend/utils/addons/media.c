/* media.c: from the functions for pictures, films, sounds, tags and networks to the add-ons. db/exec/exec.c includes it behind codecs/feed.c; codecs/entry.c, formats.c, tags.c and detect.c ask here
 * before they say that something is not read here.
 *
 * Vcol takes the file apart itself and sends packets, and only those that are needed. What comes back was tested by the port. The functions return what their callers do: 0 fine, -2 said already,
 * -3 nobody is there who could do it. */
#include "addons.h"
#include "kernels.c"

static void x_where(const XCtx *c, const char **file, const char **account, int *far);      /* db/sql/query.c: from which file a command reads, for whom, and whether it came over the network. NULL: not known */

static __thread const char *xad_by_hand;                              /* the file of vcol addon run, which belongs to no database */
static int xad_fail(XCtx *c, int why, const char *err) { x_no(c, vcol_addons_code(why), "%s", err); return -2; }
/* fills in who asks, about which file, and when. *path: free() when nothing is opened with q any more */
static int xad_who(const XCtx *c, VcolAddonAsk *q, char **path) {
    char err[400] = ""; int far = 0; const char *file = NULL; *path = NULL;
    if (vcol_addons_ready(err, sizeof err) || !vcol_addon_here(q->operation, q->codec)) return -3;
    x_where(c, &file, &q->account, &far); if (!file && !c->run) file = xad_by_hand;
    if (far) q->asker = VCOL_ADDON_SERVER;
    if (file) {
#ifdef _WIN32
        *path = _fullpath(NULL, file, 0);
#else
        *path = realpath(file, NULL);
#endif
    }
    q->path = *path; vcol_addons_clock(&q->now, &q->offset); if (!q->threads) q->threads = (uint32_t)threads_for(0);
    return 0;
}
static int xad_start(XCtx *c, const VcolAddonAsk *q, VcolAddon **s) {
    char err[400] = ""; int why = 0; *s = vcol_addon_open(q, &why, err, sizeof err);
    return *s ? 0 : why == VCOL_ADDON_NOBODY ? -3 : xad_fail(c, why, err);
}
static int xad_open(XCtx *c, VcolAddonAsk *q, VcolAddon **s) {
    char *path; *s = NULL; if (xad_who(c, q, &path)) return -3;
    const int rc = xad_start(c, q, s); free(path); q->path = NULL; return rc;
}

/* one picture that is a file of its own (HEIC, AVIF, WebP with loss ..) */
static int xad_picture(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, XGim *o) {
    VcolAddonAsk q; VcolAddon *s; VcolAddonAnswer a; char err[400] = ""; int why = 0, rc, got; const XGim as = {.file = 1, .top = 255, .whole = 1};
    memset(&q, 0, sizeof q); q.operation = VCOL_ADDON_PICTURE; q.codec = i->codec && strcmp(i->codec, "other") ? i->codec : i->format; q.width = i->w; q.height = i->h; q.count = 1;
    rc = xad_open(c, &q, &s); if (rc == -3 && q.codec != i->format) { q.codec = i->format; rc = xad_open(c, &q, &s); }      /* a row may name the packing or the kind of file */
    if (rc) return rc;
    if ((why = vcol_addon_file(s, p, n, err, sizeof err)) || (why = vcol_addon_finish(s, err, sizeof err))) rc = xad_fail(c, why, err);
    else if ((got = vcol_addon_next(s, 1, &a, &why, err, sizeof err)) < 0) rc = xad_fail(c, why, err);
    else if (!got) rc = xad_fail(c, VCOL_ADDON_DAMAGED, "the add-on gave no picture");
    else if (xg_new(c, &as, a.width, a.height, a.channels, 1, o)) rc = -2;
    else { o->flat = a.channels == 1; if (a.bits > 8) o->top = 65535; if (ad_picture(&a, o->v, threads_for(0))) rc = xad_fail(c, VCOL_ADDON_BROKEN, "the add-on gave a picture of a wrong size"); }
    if (!rc && (got = vcol_addon_next(s, 1, &a, &why, err, sizeof err))) rc = got < 0 ? xad_fail(c, why, err) : xad_fail(c, VCOL_ADDON_BROKEN, "the add-on gave more than one picture");
    vcol_addon_close(s); return rc;
}

/* A film. It is cut at key pictures into parts, and each part has a process of its own, as many as the conditions and the processors allow. A part begins with the last key picture before the first
 * picture that is wanted of it, and ends with the last packet that shows something before its end: so pictures behind a key picture that still need the ones before it are whole in both */
typedef struct {
    XCtx *c; const uint8_t *p; uint64_t n; const XkFeed *f; const double *t; const VcolAddonAsk *q; XGim *o; uint8_t *have;
    uint64_t all, many; int64_t from, step; double fps; int by_order, threads; const uint64_t *cut;      /* cut: part k is the wanted pictures cut[k] .. cut[k + 1] */
    pthread_mutex_t lock; int rc; uint64_t got;                      /* under the lock: these, c, and the first picture, which says how large all are */
} XadFilm;
typedef struct { XadFilm *f; uint64_t lo, hi, next, got; } XadPart;

static int xad_say(XadFilm *f, int why, const char *err) {           /* the first error is the one that counts */
    pthread_mutex_lock(&f->lock); if (!f->rc) f->rc = xad_fail(f->c, why, err); const int rc = f->rc; pthread_mutex_unlock(&f->lock); return rc;
}
static int xad_going(XadFilm *f) {                                   /* 0, or what another part or the owner of the command has said */
    pthread_mutex_lock(&f->lock); if (!f->rc && f->c->stop && f->c->stop(f->c)) f->rc = -2; const int rc = f->rc; pthread_mutex_unlock(&f->lock); return rc;
}
static uint64_t xad_nearest(const XadFilm *f, double time) {         /* times are rounded on the way */
    uint64_t lo = 0, hi = f->all; while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (f->t[m] < time) lo = m + 1; else hi = m; }
    return lo == f->all || (lo && time - f->t[lo - 1] < f->t[lo] - time) ? lo - 1 : lo;
}
static int xad_early(const XadFilm *f, double time) { return time < f->t[0] - 0.5 / f->fps; }      /* before the film begins */
static double xad_time(const XadFilm *f, uint64_t k) { return f->t[(uint64_t)f->from + k * (uint64_t)f->step]; }
static int xad_frame(XadPart *x, const VcolAddonAnswer *a) {         /* puts a picture where its time says; one that nobody wants is dropped */
    XadFilm *f = x->f; uint64_t k = x->next; const XGim as = {.film = 1, .file = 1, .top = a->bits > 8 ? 65535 : 255, .whole = 1}; int rc = 0;
    if (f->by_order) x->next++;
    else { const int64_t d = (int64_t)xad_nearest(f, a->time) - f->from; if (xad_early(f, a->time) || d < 0 || d % f->step) return 0; k = (uint64_t)(d / f->step); }
    if (k < x->lo || k >= x->hi || f->have[k]) return 0;
    pthread_mutex_lock(&f->lock); XGim *o = f->o;
    if (f->rc) rc = f->rc;
    else if (!o->v) { if (xg_new(f->c, &as, a->width, a->height, a->channels, (uint32_t)f->many, o)) rc = f->rc = -2; else { o->fps = f->fps; o->flat = 0; } }
    else if (a->width != o->w || a->height != o->h || a->channels != o->ch || (a->bits > 8) != (o->top > 255)) rc = f->rc = xad_fail(f->c, VCOL_ADDON_BROKEN, "the add-on gave pictures of different sizes");
    pthread_mutex_unlock(&f->lock); if (rc) return rc;
    if (ad_picture(a, o->v + k * o->w * o->h * o->ch, f->threads)) return xad_say(f, VCOL_ADDON_BROKEN, "the add-on gave a picture of a wrong size");
    f->have[k] = 1; x->got++; return 0;                              /* no other part has this k */
}
static int xad_drain(XadPart *x, VcolAddon *s, int wait) {
    VcolAddonAnswer a; char err[400] = ""; int why = 0, r;
    while ((r = vcol_addon_next(s, wait, &a, &why, err, sizeof err)) > 0) { const int rc = xad_frame(x, &a); if (rc) return rc; if ((r = xad_going(x->f))) return r; }
    return r < 0 ? xad_say(x->f, why, err) : 0;
}
static void xad_part(uint64_t part, void *ctx) {
    XadFilm *f = (XadFilm *)ctx; XadPart x = {f, f->cut[part], f->cut[part + 1], f->cut[part], 0}; VcolAddonAsk q = *f->q; VcolAddon *s; char err[400] = ""; int why = 0, rc;
    const double first = xad_time(f, x.lo), last = xad_time(f, x.hi - 1); uint64_t k0 = 0, k1 = f->f->k.n;
    if (xad_going(f)) return;
    q.from = fmax(0, first); q.to = fmax(0, last + 1 / f->fps); q.count = x.hi - x.lo;
    if (!(s = vcol_addon_open(&q, &why, err, sizeof err))) { (void)xad_say(f, why, err); return; }
    const int wants = vcol_addon_wants(s);
    if (!wants) {
        for (uint64_t k = 0; k < f->f->k.n; k++) { const XtaPacket *z = &f->f->k.v[k]; if (z->key && z->pts <= first) k0 = k; if (z->pts <= last) k1 = k + 1; }
        if (k1 <= k0) k1 = f->f->k.n;
    }
    rc = wants == 2 && (why = vcol_addon_file(s, f->p, f->n, err, sizeof err)) ? xad_say(f, why, err) : 0;
    for (uint64_t k = k0; wants != 2 && k < k1 && !rc; k++) {
        uint64_t len; const uint8_t *b = xk_packet(f->f, k, f->p, f->n, &len); const double pts = f->f->k.v[k].pts;
        const int64_t d = (int64_t)xad_nearest(f, pts) - f->from; const int show = !xad_early(f, pts) && d >= 0 && !(d % f->step) && (uint64_t)(d / f->step) >= x.lo && (uint64_t)(d / f->step) < x.hi;
        if (!(rc = xad_going(f))) rc = (why = vcol_addon_packet(s, pts, f->f->k.v[k].key, show, b, len, err, sizeof err)) ? xad_say(f, why, err) : xad_drain(&x, s, 0);
    }
    if (!rc && (why = vcol_addon_finish(s, err, sizeof err))) rc = xad_say(f, why, err);
    if (!rc) rc = xad_drain(&x, s, 1);
    vcol_addon_close(s);
    pthread_mutex_lock(&f->lock); f->got += x.got; pthread_mutex_unlock(&f->lock);
}
/* where to cut `many` wanted pictures into at most `parts` parts -> how many it became. cut: room for parts + 1 */
static uint32_t xad_cuts(const XadFilm *f, uint32_t parts, uint64_t *cut) {
    uint32_t n = 0; cut[0] = 0; const uint64_t least = (f->many + parts - 1) / parts;
    for (uint64_t k = 0; k < f->f->k.n && n + 1 < parts; k++) {
        const XtaPacket *z = &f->f->k.v[k]; if (!z->key) continue;
        uint64_t lo = cut[n], hi = f->many; while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (xad_time(f, m) < z->pts) lo = m + 1; else hi = m; }      /* the first wanted one that this key picture is enough for */
        if (lo < f->many && lo - cut[n] >= least) cut[++n] = lo;
    }
    cut[++n] = f->many; return n;
}
/* pictures from, from + step .. below to of a film whose packets are in f; t: the times of all of them, in order */
static int xad_film(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, const XkFeed *f, const double *t, uint64_t all, int64_t from, int64_t to, int64_t step, XGim *o) {
    enum { AT_LEAST = 24 };                                          /* pictures for which one more process is worth its start (measured: 25 pictures of 640x360 gain nothing, 50 gain 6 %, 300 are 2.4 times as fast) */
    VcolAddonAsk q; char err[400] = "", *path; const uint64_t many = (uint64_t)((to - from + step - 1) / step); uint64_t cut[THREADS_MOST + 1] = {0, many}; int wants = 0, why; uint32_t most = 1, parts = 1;
    const double fps = i->fps > 0 ? i->fps : all > 1 && t[all - 1] > t[0] ? (double)(all - 1) / (t[all - 1] - t[0]) : 25;
    if (many > UINT32_MAX) return x_big(c), -2;
    memset(o, 0, sizeof *o); memset(&q, 0, sizeof q);
    q.operation = VCOL_ADDON_FRAMES; q.codec = f->t.codec; q.config = f->t.conf; q.config_len = f->t.conf ? f->t.nconf : 0; q.width = f->t.w ? f->t.w : i->w; q.height = f->t.h ? f->t.h : i->h;
    q.length = i->seconds > 0 ? i->seconds : 0; q.step = (double)step / fps;
    if (xad_who(c, &q, &path)) return -3;
    if ((why = vcol_addon_plan(&q, &wants, &most, err, sizeof err))) { free(path); return why == VCOL_ADDON_NOBODY ? -3 : xad_fail(c, why, err); }
    XadFilm x = {.c = c, .p = p, .n = n, .f = f, .t = t, .q = &q, .o = o, .all = all, .many = many, .from = from, .step = step, .fps = fps, .by_order = wants != 0, .cut = cut};
    const uint32_t hands = q.threads; if (most > hands) most = hands; if (most > many / AT_LEAST) most = (uint32_t)(many / AT_LEAST); if (most > THREADS_MOST) most = THREADS_MOST;
    if (!wants && most > 1) parts = xad_cuts(&x, most, cut);
    q.threads = hands / parts ? hands / parts : 1; x.threads = (int)q.threads;
    if (!(x.have = (uint8_t *)xm_get(c->mem, many))) { free(path); return x_big(c), -2; }
    memset(x.have, 0, (size_t)many); pthread_mutex_init(&x.lock, NULL);
    w5_map((int)parts, parts, xad_part, &x);
    pthread_mutex_destroy(&x.lock); free(path); if (x.rc) return x.rc;
    if (!x.got) return xad_fail(c, VCOL_ADDON_DAMAGED, "the add-on gave none of the pictures that were asked for");
    const size_t each = (size_t)o->w * o->h * o->ch;                 /* what is missing shows the picture before it, or the first that there is */
    uint64_t first = 0; while (!x.have[first]) first++;
    for (uint64_t j = 0; j < many; j++) if (!x.have[j]) memcpy(o->v + j * each, o->v + (j ? j - 1 : first) * each, each * 8);
    return 0;
}

/* the sound of a file. f NULL: it has no container, the whole file is one packet */
static int xad_sound(XCtx *c, const uint8_t *p, uint64_t n, const XgInfo *i, const XkFeed *f, const char *codec, XSnd *o) {
    VcolAddonAsk q; VcolAddon *s; VcolAddonAnswer a; char err[400] = ""; int rc, why = 0, r = 0; XkOut w = {0};
    memset(&q, 0, sizeof q); q.operation = VCOL_ADDON_SAMPLES; q.codec = codec; q.length = i->seconds > 0 ? i->seconds : 0; q.to = q.length;
    q.rate = f && f->t.rate >= 1 && f->t.rate < 1e6 ? (uint32_t)f->t.rate : i->rate >= 1 && i->rate < 1e6 ? (uint32_t)i->rate : 0; q.channels = f && f->t.ch ? f->t.ch : i->channels;
    if (f && f->t.conf) { q.config = f->t.conf; q.config_len = f->t.nconf; }
    if ((rc = xad_open(c, &q, &s))) return rc;
    const int wants = vcol_addon_wants(s); const uint64_t all = f && wants != 2 ? f->k.n : 1;
    for (uint64_t k = 0; k <= all && !rc; k++) {                     /* the last round only fetches */
        if (k < all) {
            uint64_t len = n; const uint8_t *b = f && wants != 2 ? xk_packet(f, k, p, n, &len) : p;
            if (c->stop && c->stop(c)) { rc = -2; break; }
            why = wants == 2 ? vcol_addon_file(s, b, len, err, sizeof err) : vcol_addon_packet(s, f ? f->k.v[k].pts : 0, 1, 1, b, len, err, sizeof err);
        } else why = vcol_addon_finish(s, err, sizeof err);
        if (why) { rc = xad_fail(c, why, err); break; }
        while (!rc && (r = vcol_addon_next(s, k == all, &a, &why, err, sizeof err)) > 0) {
            if (!w.ch) { w.ch = a.channels; w.rate = a.rate; }
            if (!a.channels || (a.bits != 16 && a.bits != 32) || a.channels != w.ch || (double)a.rate != w.rate) { rc = xad_fail(c, VCOL_ADDON_BROKEN, "the add-on changes the number of channels or the rate within one sound"); break; }
            const uint64_t m = a.len / (a.bits / 8 * (uint64_t)a.channels); float *to = xk_more(&w, m);
            if (!to) { x_no(c, VU_E_LIMIT, "the sound is too long, or there is not enough memory"); rc = -2; } else ad_kernels()->samples(to, a.data, m * a.channels, a.bits, a.real != 0);
        }
        if (!rc && r < 0) rc = xad_fail(c, why, err);
    }
    vcol_addon_close(s);
    if (!rc && q.length > 0 && (double)w.n > (q.length + 1) * w.rate + 65536) rc = xad_fail(c, VCOL_ADDON_BROKEN, "the add-on gave more sound than the file is long");
    if (!rc && f && wants != 2 && w.ch) {                            /* the lead-in of the encoder, and what it has filled up at the end. Who takes the whole file cuts it off already */
        const uint64_t early = f->t.start > 0 ? (uint64_t)fmin((double)w.n, rint(f->t.start * w.rate)) : 0; w.n -= early; if (early) memmove(w.v, w.v + early * w.ch, (size_t)(w.n * w.ch) * sizeof *w.v);
        const uint64_t late = (uint64_t)fmin((double)w.n, rint(f->k.surplus * w.rate)); w.n -= late;
        const double most = f->t.lasts > 0 ? rint(f->t.lasts * w.rate) : f->end > 0 ? (double)f->end : (double)w.n; if (most < (double)w.n) w.n = (uint64_t)most;
    }
    if (rc) { free(w.v); return rc; }
    if (!w.n) { free(w.v); return xad_fail(c, VCOL_ADDON_DAMAGED, "the add-on gave no sound"); }
    return xk_out(c, &w, o);
}

static int xad_json(XCtx *c, VcolAddon *s, XVal *o) {                /* one answer that is JSON, and nothing behind it */
    VcolAddonAnswer a; char err[400] = ""; int why = 0, rc = 0, r = vcol_addon_next(s, 1, &a, &why, err, sizeof err);
    if (r < 0) return xad_fail(c, why, err);
    if (!r || a.kind != 3) return xad_fail(c, VCOL_ADDON_DAMAGED, "the add-on gave no answer");
    if (xv_copy(c, XV_JSON, a.data, a.len, o)) rc = -2;
    if (!rc && (r = vcol_addon_next(s, 1, &a, &why, err, sizeof err))) rc = r < 0 ? xad_fail(c, why, err) : xad_fail(c, VCOL_ADDON_BROKEN, "the add-on gave more than one answer");
    return rc;
}
/* tags of a file in which Vcol has found none */
static int xad_tags(XCtx *c, const uint8_t *p, uint64_t n, XVal *o) {
    VcolAddonAsk q; VcolAddon *s; XgInfo i; char err[400] = ""; int rc, why;
    memset(&q, 0, sizeof q); q.operation = VCOL_ADDON_TAGS; q.codec = xg_info(p, n, &i) ? "other" : i.format;
    if ((rc = xad_open(c, &q, &s))) return rc;
    if ((why = vcol_addon_file(s, p, n, err, sizeof err)) || (why = vcol_addon_finish(s, err, sizeof err))) rc = xad_fail(c, why, err); else rc = xad_json(c, s, o);
    vcol_addon_close(s); return rc;
}
/* a network that is no ONNX file, by what it begins with. NULL: it may be one */
static const char *xad_model(const uint8_t *p, uint64_t n) {
    return n > 8 && !memcmp(p + 4, "TFL3", 4) ? "tflite" : n > 8 && !memcmp(p, "GGUF", 4) ? "gguf" : n > 8 && !memcmp(p, "\x89HDF\r\n\x1a\n", 8) ? "hdf5" : n && p[0] != 0x08 ? "other" : NULL;      /* ONNX begins with its version, field 1 */
}
static int xad_detect(XCtx *c, const XGim *g, const uint8_t *model, uint64_t n, const char *codec, XVal *o) {
    VcolAddonAsk q; VcolAddon *s; char err[400] = ""; int rc, why;
    if (g->film) { x_no(c, VU_E_DATA, "one picture was expected, this is a film"); return -2; }
    memset(&q, 0, sizeof q); q.operation = VCOL_ADDON_DETECT; q.codec = codec; q.width = g->w; q.height = g->h;
    if ((rc = xad_open(c, &q, &s))) return rc;
    const uint64_t all = (uint64_t)g->w * g->h; uint8_t *b = (uint8_t *)xm_get(c->mem, all * 3); if (!b) { vcol_addon_close(s); return x_big(c), -2; }
    ad_rgb(g->v, all, g->ch, g->top > 0 ? 255 / g->top : 1, b, threads_for(0));
    if ((why = vcol_addon_search(s, model, n, b, g->w, g->h, err, sizeof err)) || (why = vcol_addon_finish(s, err, sizeof err))) rc = xad_fail(c, why, err); else rc = xad_json(c, s, o);
    vcol_addon_close(s); return rc;
}

/* ---------------------------------------------------------------- vcol addon run */

static double *xk_times(const XkFeed *f, uint64_t *many);
int vcol_addons_run(const char *name, const char *operation, const char *file, double from, double to, uint32_t w, uint32_t h, int show, char **out, char *err, size_t errlen) {
    static const char *const word[] = {"video.frames", "picture.decode", "sound.samples", "tags.read"}; uint32_t op = 0; *out = NULL;
    while (op < 4 && strcmp(word[op], operation)) op++;
    if (op == 4) return vu_fail(err, errlen, VU_E_ARG, "'%s' is no operation for one file: video.frames, picture.decode, sound.samples, tags.read", operation);
    op++;
    XMem mem = {0}; XCtx c; XgInfo i; XkFeed f; WJBuf b = {0}; struct { uint8_t *p; uint64_t n; } m; int fed = 0, rc; uint64_t all = 0; double *t = NULL; memset(&c, 0, sizeof c); memset(&f, 0, sizeof f);
    mem.max = 4ull << 30; c.mem = &mem; c.err = err; c.errlen = errlen;
    if (!(m.p = vd_slurp(file, 2ull << 30, &m.n, err, errlen))) return vu_classify(errno, err);
    const int known = !xg_info(m.p, m.n, &i); if (!known) memset(&i, 0, sizeof i);
    const char *codec = op == VCOL_ADDON_TAGS ? known ? i.format : "other" : op == VCOL_ADDON_PICTURE ? i.codec && strcmp(i.codec, "other") ? i.codec : i.format : NULL;
    if (op == VCOL_ADDON_FRAMES || op == VCOL_ADDON_SAMPLES) {
        if (known && !xk_feed(m.p, m.n, &i, op == VCOL_ADDON_FRAMES ? 1 : 2, &f)) { fed = 1; codec = f.t.codec; } else if (op == VCOL_ADDON_SAMPLES) codec = known && (!strcmp(i.format, "aac") || !strcmp(i.format, "mp3")) ? i.format : NULL;
    }
    int why = vcol_addons_ready(err, errlen); if (why) { rc = vcol_addons_code(why); goto done; }
    if (codec && op == VCOL_ADDON_PICTURE && !vcol_addon_here(op, codec)) codec = i.format;      /* a row may name the packing or the kind of file */
    if (!codec) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: Vcol cannot take this file apart for %s", file, operation); goto done; }

    VcolAddonAsk q; memset(&q, 0, sizeof q); q.operation = op; q.codec = codec; q.width = fed && f.t.w ? f.t.w : i.w; q.height = fed && f.t.h ? f.t.h : i.h; q.want_width = w; q.want_height = h; q.length = i.seconds; q.from = from; q.to = to > 0 ? to : i.seconds;
    q.step = i.fps > 0 ? 1 / i.fps : 0.04; q.count = op == VCOL_ADDON_FRAMES ? (uint64_t)fmax(1, ceil((q.to - from) * (i.fps > 0 ? i.fps : 25) - 1e-6)) : 1; q.rate = i.rate > 0 && i.rate < 1e6 ? (uint32_t)i.rate : 0; q.channels = i.channels;
    char *said = NULL; const size_t nn = strlen(name); vcol_addons_clock(&q.now, &q.offset);
#ifdef _WIN32
    char *path = _fullpath(NULL, file, 0);
#else
    char *path = realpath(file, NULL);
#endif
    q.path = path; why = vcol_addon_show(&q, &said, err, errlen);
    free(path); q.path = NULL;
    if (why) { rc = vcol_addons_code(why); goto done; }
    if (strncmp(said, name, nn) || said[nn] != ' ') { rc = vu_fail(err, errlen, VU_E_ARG, "%s for %s is answered by another add-on: %s", operation, codec, said); vcol_addon_free(said); goto done; }
    vu_s(&b, "{"); xta_str(&b, "operation", operation); xta_str(&b, "codec", codec); xta_str(&b, "add-on", name); xta_str(&b, "command", said + nn + 1); vcol_addon_free(said); rc = 0;
    if (!show) {
        xad_by_hand = file;
        if (op == VCOL_ADDON_TAGS) { XVal v; rc = xad_tags(&c, m.p, m.n, &v); if (!rc) { xta_key(&b, "answer"); wjb_put(&b, v.v.p, v.n); } }
        else if (op == VCOL_ADDON_SAMPLES) { XSnd s; rc = xad_sound(&c, m.p, m.n, &i, fed ? &f : NULL, codec, &s); if (!rc) { xta_num(&b, "channels", s.ch); xta_num(&b, "sample_rate", s.rate); xta_num(&b, "seconds", (double)s.n / s.rate); } }
        else {
            XGim g; int64_t lo = 0, hi;
            if (op == VCOL_ADDON_PICTURE) rc = xad_picture(&c, m.p, m.n, &i, &g);
            else if (!(t = xk_times(&f, &all))) rc = x_big(&c);
            else {
                while (lo < (int64_t)all - 1 && t[lo] < from - 1e-6) lo++;
                for (hi = lo + 1; hi < (int64_t)all && t[hi] < q.to - 1e-6;) hi++;
                rc = xad_film(&c, m.p, m.n, &i, &f, t, all, lo, hi, 1, &g);
            }
            if (!rc) { xta_num(&b, "pictures", g.frames); xta_num(&b, "width", g.w); xta_num(&b, "height", g.h); xta_num(&b, "channels", g.ch); }
        }
        if (rc == -3) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "no add-on for %s is switched on", codec); else if (rc) rc = c.code ? c.code : VU_E_OTHER;
    }
    vu_s(&b, "}"); wjb_put(&b, "", 1);
    if (!rc) { *out = (char *)b.p; b.p = NULL; }
done:
    xad_by_hand = NULL;
    free(b.p); free(t); xk_feed_free(&f);
    free(m.p); xm_free(&mem); return rc;
}
