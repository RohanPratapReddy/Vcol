/* media.c: see media.h. Part of vcol.c, which includes it behind db/db.c, ../md/md.c (mde_: saving) and ../data/data.c
 *
 * A file is read once, when that is needed: into pixels, samples or a list of pictures (.. /source.c), which lie in memory while they are small and in a private file when they are not (store.c). A change is one more stage behind
 * them (.. /stages.c) and is computed only for what somebody looks at, and once more while the file is written (.. /write.c), so nothing is ever held twice and the size of a file does not matter. `undo` takes the last stage away.
 * Films and sounds whose packets Vcol does not decode are changed without looking into them (videos/packets.c). */
#include "media.h"

#define MDA_ROOM (2ull << 30)                                         /* memory for one step that the functions of queries do (db/exec): every number takes 8 bytes there */
#define MDA_MOST (1ull << 30)                                         /* the largest file that is given to them. What is read and written here itself has no such limit */

static int mda_code(const char *err) { const int c = vu_classify(0, err); return c ? c : VU_E_IO; }
/* fn of db/exec, with a file and k more values -> a file, or a text. Nothing: o stays empty */
static int mda_call(const char *fn, const uint8_t *p, uint64_t n, const XVal *more, uint32_t k, WJBuf *o, char *err, size_t errlen) {
    XMem m; XCtx c; XVal a[9], r = xv_null(); int known = 0, rc = VU_OK; const struct XFn *f = x_fn(fn, strlen(fn), k + 1, &known); if (!f || k > 8) return vu_fail(err, errlen, VU_E_ARG, "%s: not with these values", fn);
    if (n > MDA_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "files of this format are changed here up to 1 GB");
    memset(&m, 0, sizeof m); memset(&c, 0, sizeof c); m.max = MDA_ROOM; c.mem = &m; c.err = err; c.errlen = errlen; c.now_us = vu_now_ms() * 1000; a[0] = xv_bytes(XV_BYTES, p, n);
    for (uint32_t i = 0; i < k; i++) a[i + 1] = more[i];
    if (f->f(&c, a, k + 1, f->how, &r)) rc = c.code ? c.code : VU_E_DATA;
    else if (xv_long(&r)) wjb_put(o, r.v.p, r.n);
    else if (r.t != XV_NULL) rc = vu_fail(err, errlen, VU_E_DATA, "%s: a file was expected", fn);
    xm_free(&m); return rc;
}
#include "store.c"
#include "images/stages.c"
#include "images/source.c"
#include "images/notes.c"
#include "images/write.c"
#include "audios/source.c"
#include "audios/stages.c"
#include "audios/mp3.c"
#include "audios/write.c"
#include "videos/source.c"
#include "videos/packets.c"
#include "videos/write.c"
#include "images/images.c"
#include "audios/audios.c"
#include "videos/videos.c"

#define MDA_KEYS " do at length at_ms width columns from_ms to_ms left top height method degrees whole way by x1 y1 x2 y2 colour thick x y across down text size from to in out set path backup replace links anyway quality part loss "
/* what is there after a change. pic, snd: so many stages; tim: of a film, and of what is only cut; set: the new tags as JSON; strip: all notes go; raw: nothing but notes was changed so far */
typedef struct { uint32_t pic, snd; MdfTime tim; int quarter, mute, cut, raw, stripped; const MdaJob *job; char *set; } MdaStep;
/* is: of the file. held: how the camera was held. got: it is decoded; packed: it cannot be, but its packets are copied; deaf: the pictures of this film are read, its sound is not. step[0]: the file itself. seen: another form of it for a page, seen_part: of its sound */
struct VcolMedia { char *path; MdeFile file; int change, fresh, lost, got, packed, deaf, sound; XgInfo is; uint32_t held, n, done, npic, nsnd; MdiPix px; MdsPcm pcm; MdfSrc film; MdiStage *pic; MdsStage *snd; MdaStep *step; MdaRoom seen; const char *type; int seen_part; char why[256]; };
typedef struct { const uint8_t *p; uint64_t n; conv_Map m; int mapped; } MdaIn;

static const MdaStep *mda_now(const VcolMedia *v) { return &v->step[v->done]; }
static void mda_unsee(VcolMedia *v) { mdr_free(&v->seen); v->type = NULL; v->seen_part = 0; }
static void mda_forget(VcolMedia *v) {                                /* the changes that were taken back cannot be done again any more */
    for (uint32_t k = v->done + 1; k <= v->n; k++) free(v->step[k].set);
    for (uint32_t k = mda_now(v)->pic; k < v->npic; k++) free(v->pic[k].text);
    for (uint32_t k = mda_now(v)->snd; k < v->nsnd; k++) free(v->snd[k].at);
    v->n = v->done; v->npic = mda_now(v)->pic; v->nsnd = mda_now(v)->snd;
}
static void mda_clear(VcolMedia *v) {                                 /* as if it was just opened */
    if (v->step) { v->done = 0; v->step[0].pic = v->step[0].snd = 0; mda_forget(v); }
    mdr_free(&v->px.r); mdr_free(&v->pcm.mine); mdf_free(&v->film); mda_unsee(v); memset(&v->px, 0, sizeof v->px); memset(&v->pcm, 0, sizeof v->pcm); v->got = v->packed = v->deaf = v->sound = 0; v->why[0] = 0;
}
static int mda_outside(const VcolMedia *v) { V9Stat st; if (v9_stat(v->path, &st)) return 1; const MdeFile now = mde_file(&st); return mde_other(&now, &v->file); }
static int mda_in(VcolMedia *v, MdaIn *in, char *err, size_t errlen) {      /* the bytes on the disk */
    memset(in, 0, sizeof *in); if (mda_outside(v)) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it since it was opened: open it again", v->path);
    if (map(v->path, &in->m, err, errlen)) return mda_code(err);
    in->mapped = 1; in->p = in->m.p; in->n = in->m.n; return VU_OK;
}
static void mda_out(MdaIn *in) { if (in->mapped) conv_unmap(&in->m); memset(in, 0, sizeof *in); }
static int mda_first(VcolMedia *v, char *err, size_t errlen) {        /* what it is */
    conv_Map m; memset(&m, 0, sizeof m); if (map(v->path, &m, err, errlen)) return mda_code(err);
    int rc = VU_OK; if (mda_look(m.p, m.n, &v->is)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this is no picture, sound or film that is known here", v->path); v->held = !rc && v->is.kind == XG_IMAGE ? mdi_orient(m.p, m.n) : 1;
    if (!v->step) v->step = (MdaStep *)edit_xcalloc(sizeof *v->step);
    memset(&v->step[0], 0, sizeof v->step[0]); v->step[0].raw = 1; v->step[0].tim = (MdfTime){0, 1, v->is.seconds > 0 && isfinite(v->is.seconds) ? v->is.seconds : 0, v->is.fps}; conv_unmap(&m); return rc;
}
/* its container, if the packets in it can be copied. 1: MP4, 2: Matroska */
static int mda_box(const VcolMedia *v) { static const char *const mp4[] = {"mp4", "mov", "m4a"}; for (size_t k = 0; k < 3; k++) if (!strcmp(v->is.format, mp4[k])) return 1; return !strcmp(v->is.format, "webm") || !strcmp(v->is.format, "matroska") ? 2 : 0; }

/* decodes it, once */
static int mda_ready(VcolMedia *v, const MdaIn *in, char *err, size_t errlen) {
    int rc = VU_OK; MdaStep *z = &v->step[0]; if (v->got) return VU_OK;
    if (v->is.kind == XG_IMAGE) {
        if ((rc = mdi_open(in->p, in->n, &v->is, &v->px, err, errlen))) return rc;
        MdiStage s[2]; const uint32_t k = mdi_held(v->held, v->px.w, v->px.h, v->px.ch, s); v->pic = (MdiStage *)edit_xrealloc(v->pic, 2 * sizeof *v->pic); if (k) memcpy(v->pic, s, k * sizeof *s); v->npic = z->pic = k;
    } else if (v->is.kind == XG_SOUND || !mdf_can(in->p, in->n, &v->is)) {
        char no[256] = ""; rc = v->is.kind == XG_SOUND ? mds_open(in->p, in->n, &v->is, &v->pcm, no, sizeof no) : VU_E_UNSUPPORTED;
        if (!rc) v->sound = 1; else if (rc == VU_E_UNSUPPORTED && mda_box(v)) { v->packed = 1; rc = VU_OK; } else if (rc == VU_E_UNSUPPORTED && v->is.kind != XG_SOUND) return vu_fail(err, errlen, rc, "the pictures of this film are packed as %s, which is not read here", v->is.codec ? v->is.codec : "something unknown"); else return vu_fail(err, errlen, rc, "%s", no);
        if (v->packed && !(z->tim.len > 0)) z->tim.len = 1e9;         /* a file that does not say how long it is */
    } else {
        if ((rc = mdf_open(in->p, in->n, &v->is, &v->film, err, errlen))) return rc;
        z->tim = (MdfTime){0, 1, v->film.length, v->film.fps};
        if (v->is.sound) {
            if (mds_open(in->p, in->n, &v->is, &v->pcm, v->why, sizeof v->why)) v->deaf = 1;
            else {                                                    /* as long as the pictures, so that both can be cut in the same way */
                v->sound = 1; const uint64_t want = (uint64_t)(z->tim.len * v->pcm.rate + 0.5); if (want && want != v->pcm.n) { v->snd = (MdsStage *)edit_xrealloc(v->snd, sizeof *v->snd); v->snd[0] = (MdsStage){.op = MDS_FIT, .n = want, .ch = v->pcm.ch, .rate = v->pcm.rate, .by = 1}; v->nsnd = z->snd = 1; }
            }
        }
    }
    for (uint32_t k = 1; k <= v->n; k++) { v->step[k].pic = z->pic; v->step[k].snd = z->snd; v->step[k].tim = z->tim; }      /* only notes were changed before */
    v->got = 1; return VU_OK;
}
static MdsView mda_heard(const VcolMedia *v, const MdaIn *in) { return (MdsView){&v->pcm, in->p, v->snd, mda_now(v)->snd}; }
static MdiView mda_drawn(const VcolMedia *v, MdiPix *like) {          /* a film: only its size counts */
    if (v->is.kind == XG_IMAGE) return (MdiView){&v->px, v->pic, mda_now(v)->pic};
    memset(like, 0, sizeof *like); like->w = v->film.w; like->h = v->film.h; like->ch = v->film.ch; like->bits = v->film.bits; return (MdiView){like, v->pic, mda_now(v)->pic};
}
static MdfRun mda_run(const VcolMedia *v, const MdaIn *in, const MdsView *snd) { MdfRun r; memset(&r, 0, sizeof r); r.f = &v->film; r.base = in->p; r.n = in->n; r.t = &mda_now(v)->tim; r.s = v->pic; r.ns = mda_now(v)->pic; r.snd = snd; r.quality = 92; return r; }

/* ================================================================ changes */

static void mda_names(const char *with, char *o, size_t room) {       /* " do left top .. " for lp_known */
    size_t n = (size_t)snprintf(o, room, " do "); while (*with) { const size_t l = strcspn(with, ":"), all = strcspn(with, " "); n += (size_t)snprintf(o + n, room - n, "%.*s ", (int)l, with); with += all; if (*with) with++; }
}
static int mda_values(const MdaJob *j, LpOpt *q, XVal *a) {
    uint32_t k = 0;
    for (const char *p = j->with; *p; k++) {
        const size_t l = strcspn(p, ":"), all = strcspn(p, " "); char key[24]; snprintf(key, sizeof key, "%.*s", (int)l, p); const char t = p[l + 1]; const int may = p[l + 2] == '?'; const WJNode *b = lp_get(q, q->x, key); p += all; if (*p) p++;
        if (!b || b->t == WJ_NULL) { if (!may) return lp_bad(q, key, "given"); continue; }
        if (t == 'n') { if (b->t == WJ_INT) a[k] = xv_int(b->v.i); else if (b->t == WJ_FLOAT) a[k] = xv_float(b->v.f); else return lp_bad(q, key, "a number"); }
        else if (t == 'b') { if (b->t != WJ_TRUE && b->t != WJ_FALSE) return lp_bad(q, key, "true or false"); a[k] = xv_bool(b->t == WJ_TRUE); }
        else if (t == 't') { const char *s = lp_node_text(q, b, key); if (!s) return q->rc; a[k] = xv_bytes(XV_TEXT, s, strlen(s)); }
        else { WJBuf w = {NULL, 0, 0}; if (wj_dump(&q->d, (uint64_t)(b - q->d.node), 0, &w)) { free(w.p); return lp_bad(q, key, "a value that can be used"); } wjb_put(&w, "", 1); const char *s = (const char *)edit_kept(&q->keep, w.p); a[k] = xv_bytes(XV_JSON, s, strlen(s)); }
    }
    return VU_OK;
}
static const MdaJob *mda_job(const VcolMedia *v, const char *what) {
    const MdaJob *const all[] = {mda_jobs, v->is.kind == XG_SOUND ? mds_jobs : v->is.kind == XG_VIDEO ? mdf_jobs : mdi_jobs, v->is.kind == XG_VIDEO ? mdi_jobs : NULL};
    for (size_t k = 0; k < 3; k++) for (const MdaJob *j = all[k]; j && j->name; j++) if (!strcmp(j->name, what)) return j;
    return NULL;
}
/* tags have a place in these; notes go out of these too */
static int mda_tagged(const char *f, int strip) { return lkn_in("mp3 flac ogg mp4 mov m4a wav png apng", f) || (strip && lkn_in("jpeg webp", f)); }
/* a change of what is only copied: a part of it, turned by quarters, silent */
static int mda_packed(VcolMedia *v, const MdaJob *j, LpOpt *q, const XVal *a, MdaStep *s) {
    const int sound = v->is.kind == XG_SOUND, mp4 = mda_box(v) == 1; const double g = fmod(mdi_n(&a[0]), 360);
    if (!strcmp(j->name, sound ? "keep" : "part")) { MdfTime t = s->tim; const int rc = mdf_timed(q, "part", a, &t); if (rc) return rc; s->tim = t; s->cut = 1; return VU_OK; }
    if (!strcmp(j->name, "mute") && !sound) { s->mute = 1; return VU_OK; }
    if (!strcmp(j->name, "turn") && mp4 && !sound && fmod(g, 90) == 0) { s->quarter = (s->quarter + (int)((g < 0 ? g + 360 : g) / 90)) % 4; return VU_OK; }
    return vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "this %s is packed as %s, which is not unpacked here. Without that %s possible; all else takes a program of your own (ffmpeg)", sound ? "sound" : "film", v->is.codec ? v->is.codec : "something unknown", sound ? "only 'keep', 'tags' and 'strip' are" : mp4 ? "only 'part', 'mute', 'turn' by quarters, 'tags' and 'strip' are" : "only 'part' and 'mute' are");
}
static int mda_change(VcolMedia *v, const MdaJob *j, LpOpt *q) {
    char names[200], *err = q->err; const size_t errlen = q->errlen; XVal a[8]; MdaIn in; int rc; for (int k = 0; k < 8; k++) a[k] = xv_null();
    mda_names(j->with, names, sizeof names); if ((rc = lp_known(q, q->x, names)) || (rc = mda_values(j, q, a))) return rc;
    if (!v->change) return vu_fail(err, errlen, VU_E_PERM, "it was opened only to look at it");
    if ((rc = mda_in(v, &in, err, errlen))) return rc;
    if (!j->raw) rc = mda_ready(v, &in, err, errlen);
    MdaStep s = *mda_now(v); s.job = j; s.set = NULL; s.raw &= j->raw; MdiStage pic; MdsStage snd; int np = 0, ns = 0; memset(&pic, 0, sizeof pic); memset(&snd, 0, sizeof snd);
    if (rc) { mda_out(&in); return rc; }
    if (j->raw) {
        const int strip = j->name[0] == 's'; if (s.raw && !mda_tagged(v->is.format, strip)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s has no place for %s that could be changed here", v->is.format, strip ? "notes" : "tags");
        else if (strip) s.stripped = 1; else { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, a[0].v.p, a[0].n); if (x < 0 || d.node[x].t != WJ_OBJ) rc = lp_bad(q, "set", "an object: {\"title\":\"..\"}"); else s.set = vu_dup((const char *)a[0].v.p, (size_t)a[0].n); wj_free(&d); }
    } else if (v->packed) rc = mda_packed(v, j, q, a, &s);
    else {
        const MdsView heard = mda_heard(v, &in); const int film = v->is.kind == XG_VIDEO, sound = v->sound && !s.mute; int time = 0; for (const MdaJob *t = mdf_jobs; film && t->name; t++) time |= t == j;
        if (!film && v->is.kind == XG_SOUND) { if (!(rc = mds_stage(q, j->name, a, &heard, s.snd, &snd))) ns = 1; }
        else if (time && !strcmp(j->name, "mute")) s.mute = 1;
        else if (time) {                                              /* the sound goes along; at another number of pictures in a second it stays as it is */
            if (!strcmp(j->name, "part") && a[1].t == XV_NULL) a[1] = xv_float(s.tim.len);
            if (!(rc = mdf_timed(q, j->name, a, &s.tim)) && sound && strcmp(j->name, "fps") && !(rc = mds_stage(q, !strcmp(j->name, "part") ? "keep" : j->name, a, &heard, s.snd, &snd))) ns = 1;
        } else { MdiPix like; const MdiView w = mda_drawn(v, &like); uint32_t W, H, ch; mdi_size(&w, w.n, &W, &H, &ch); if (!(rc = mdi_stage(q, j->name, a, W, H, ch, &pic))) np = 1; }
    }
    mda_out(&in); if (rc) { free(s.set); free(pic.text); free(snd.at); return rc; }
    mda_forget(v); mda_unsee(v);
    if (np) { v->pic = (MdiStage *)edit_xrealloc(v->pic, (v->npic + 3ull) * sizeof *v->pic); v->pic[v->npic++] = pic; s.pic = v->npic; }
    if (ns) { v->snd = (MdsStage *)edit_xrealloc(v->snd, (v->nsnd + 1ull) * sizeof *v->snd); v->snd[v->nsnd++] = snd; s.snd = v->nsnd; }
    v->step = (MdaStep *)edit_xrealloc(v->step, (v->n + 2ull) * sizeof *v->step); v->step[++v->n] = s; v->done = v->n; return VU_OK;
}

/* ================================================================ notes and tags */

/* title, artist .. as they are now: those of the file, and what was said since. Free with xta_free */
static XtaTags *mda_tags(const VcolMedia *v, const MdaIn *in, char *err, size_t errlen) {
    XCtx c; XMem m; memset(&m, 0, sizeof m); memset(&c, 0, sizeof c); m.max = MDA_ROOM; c.mem = &m; c.err = err; c.errlen = errlen; XtaTags *t = xta_read(&c, in->p, in->n); xm_free(&m); if (!t) return NULL;
    for (uint32_t k = 1; k <= v->done; k++) {
        const MdaStep *s = &v->step[k]; if (!s->job->raw) continue;
        if (!s->set) { for (uint32_t i = 0; i < t->n; i++) free(t->t[i].v.p); memset(t->t, 0, sizeof t->t); t->n = 0; t->cover = NULL; t->ncover = 0; continue; }
        WJDoc d; uint64_t *keys = NULL, *vals = NULL; wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)s->set, strlen(s->set)); const uint32_t many = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &keys, &vals) : 0;
        for (uint32_t i = 0; i < many; i++) {                         /* null takes one out, the others stay */
            const WJNode *key = &d.node[keys[i]], *val = &d.node[vals[i]]; const char *name = (const char *)d.text + key->v.s.a; const uint64_t nn = key->v.s.b; if (!nn || nn > 63 || memchr(name, 0, (size_t)nn)) continue;
            XtaTag *was = xta_named(t, name, nn); if (was) { free(was->v.p); *was = t->t[--t->n]; memset(&t->t[t->n], 0, sizeof t->t[0]); }
            if (val->t == WJ_STR) xta_add(t, name, nn, d.text + val->v.s.a, val->v.s.b); else if (val->t != WJ_NULL) { WJBuf w = {NULL, 0, 0}; if (!wj_dump(&d, vals[i], 0, &w)) xta_add(t, name, nn, w.p, w.n); free(w.p); }
        }
        free(keys); free(vals); wj_free(&d);
    }
    return t;
}
static int mda_notes(const VcolMedia *v, const MdaIn *in, WJBuf *o, char *err, size_t errlen) {
    static const char *const fn[] = {"media_exif", "media_gps"}, *const name[] = {",\"exif\":", ",\"place\":"}; XtaTags *t = mda_tags(v, in, err, errlen); if (!t) return VU_E_LIMIT;
    vu_s(o, "{\"tags\":{"); for (uint32_t k = 0, any = 0; k < t->n; k++) { if (!strcmp(t->t[k].name, "xml:com.adobe.xmp")) continue; if (any++) vu_s(o, ","); xta_quote(o, (const uint8_t *)t->t[k].name, strlen(t->t[k].name)); vu_s(o, ":"); xta_quote(o, t->t[k].v.p, t->t[k].v.n); } vu_s(o, "}"); xta_free(t);
    for (int k = 0; k < 2; k++) { WJBuf b = {NULL, 0, 0}; const int ask = in->n <= MDA_MOST && !mda_now(v)->stripped && v->is.kind == XG_IMAGE, rc = ask ? mda_call(fn[k], in->p, in->n, NULL, 0, &b, err, errlen) : VU_OK; if (rc && rc != VU_E_DATA && rc != VU_E_UNSUPPORTED) { free(b.p); return rc; } vu_s(o, name[k]); if (!rc && b.n) wjb_put(o, b.p, b.n); else vu_s(o, "null"); free(b.p); }
    vu_s(o, "}"); return VU_OK;
}
static int mda_cover(const VcolMedia *v, const MdaIn *in, WJBuf *o, char *err, size_t errlen) {
    XgInfo f; XtaTags *t = mda_tags(v, in, err, errlen); if (!t) return VU_E_LIMIT;
    const char *type = t->cover && !xg_info(t->cover, t->ncover, &f) && f.format && f.kind != XG_SOUND ? mda_type(f.format) : NULL;
    if (type) { vu_f(o, "{\"type\":\"%s\",\"data\":\"", type); cl_b64(t->cover, t->ncover, o); vu_s(o, "\"}"); } else vu_s(o, "null");
    xta_free(t); return VU_OK;
}

/* ================================================================ writing */

/* as: a format, or "same": the packets or bytes of the file. sound: of a film only that. said: somebody asked for this quality */
typedef struct { VcolMedia *v; MdaIn *in; const char *as; int quality, said, sound; } MdaMake;
static int mda_same(const MdaMake *m, const XtaTags *t, MdaSink *k) {      /* nothing is decoded */
    const VcolMedia *v = m->v; const MdaStep *now = mda_now(v); const char *f = v->is.format; const uint8_t *p = m->in->p; const uint64_t n = m->in->n; int noted = now->stripped, set = 0, rc = VU_OK; for (uint32_t i = 1; i <= v->done; i++) set |= v->step[i].set != NULL;
    noted |= set; const XtaTags *with = set && (t->n || !now->stripped) ? t : NULL; if (!v->done && !m->sound) { mdk_put(k, p, n); return k->rc; }
    if (mda_box(v)) {
        const MdpHow how = {now->tim.a, now->cut ? now->tim.a + now->tim.len : -1, now->quarter, v->is.kind == XG_VIDEO && !m->sound, !now->mute || m->sound, noted, now->stripped, with};
        return mda_box(v) == 1 ? mdp_mp4_out(p, n, &how, k) : mdp_mkv_out(p, n, &how, k);
    }
    if (!strcmp(f, "mp3") || !strcmp(f, "flac") || (!strcmp(f, "wav"))) return mdp_retag(p, n, f, with, k);
    WJBuf b = {NULL, 0, 0};
    for (uint32_t i = 1; i <= v->done && !rc; i++) {                  /* one after the other, as they were said */
        WJBuf w = {NULL, 0, 0}; const MdaStep *s = &v->step[i]; const XVal a[1] = {s->set ? xv_bytes(XV_JSON, s->set, strlen(s->set)) : xv_null()}; rc = mda_call(s->set ? "media_set_tags" : "media_strip", i > 1 ? b.p : p, i > 1 ? b.n : n, a, s->set ? 1 : 0, &w, k->err, k->errlen); free(b.p); b = w; if (!rc && !b.n) rc = vu_fail(k->err, k->errlen, VU_E_DATA, "nothing came out of it");
    }
    if (!rc) mdk_put(k, b.p, b.n);
    free(b.p); return rc ? rc : k->rc;
}
static int mda_make(const MdaMake *m, MdaSink *k) {
    VcolMedia *v = m->v; const MdaStep *now = mda_now(v); int rc; XtaTags *t = mda_tags(v, m->in, k->err, k->errlen); if (!t) return VU_E_LIMIT;
    if (!strcmp(m->as, "same")) { rc = mda_same(m, t, k); xta_free(t); return rc; }
    if ((rc = mda_ready(v, m->in, k->err, k->errlen))) { xta_free(t); return rc; }
    if (v->is.kind == XG_IMAGE) {
        MdiNotes notes; MdiPix like; const MdiView w = mda_drawn(v, &like); uint32_t W, H, ch; mdi_size(&w, w.n, &W, &H, &ch); memset(&notes, 0, sizeof notes); if (!now->stripped && mdi_holds(m->as)) mdi_notes(m->in->p, m->in->n, W, H, strcmp(m->as, "gif") && strcmp(m->as, "webp") ? ch : 3, &notes);
        const MdiHow how = {m->as, m->quality, &notes, t}; rc = mdi_out(&w, &how, k); mdi_notes_free(&notes);
    } else if (v->is.kind == XG_SOUND || m->sound) {
        const MdsView w = mda_heard(v, m->in); uint64_t n; uint32_t ch; double rate; mds_shape(&w, w.n, &n, &ch, &rate); const int bits = v->pcm.own && v->pcm.kind == 1 ? !strcmp(v->is.format, "flac") && v->is.bits > 16 ? 24 : 16 : v->pcm.kind == 4 ? 8 : v->pcm.kind == 2 || v->pcm.kind == 3 ? 16 : v->pcm.kind == 1 ? 32 : (int)v->pcm.bits;      /* as fine as the file was */
        const MdsHow how = {m->as, bits == 32 && v->pcm.kind != 1 ? 24 : bits, m->said ? m->quality : ch > 1 ? 256 : 128, t}; rc = v->sound ? mds_out(&w, &how, k) : vu_fail(k->err, k->errlen, VU_E_UNSUPPORTED, "%s", v->why[0] ? v->why : "this sound is packed in a way that is not read here");
    } else {
        const MdsView w = mda_heard(v, m->in); MdfRun r = mda_run(v, m->in, v->sound && !now->mute ? &w : NULL); if (v->packed) rc = vu_fail(k->err, k->errlen, VU_E_UNSUPPORTED, "the pictures of this film are packed as %s, which is not read here: another format takes a program of your own (ffmpeg)", v->is.codec ? v->is.codec : "something unknown");
        else { r.as = m->as; r.quality = m->quality; r.said = m->said; r.tags = t; rc = mdf_out(&r, k); }
    }
    xta_free(t); return rc;
}

/* ================================================================ saving */

static int mda_give(void *who, int fd, char *err, size_t errlen) { MdaSink k; mdk_open(&k, fd, err, errlen); const int rc = mda_make((const MdaMake *)who, &k), end = mdk_close(&k); return rc ? rc : end; }
static const char *mda_endings(const VcolMedia *v) {                  /* JSON: what `save` can write */
    if (v->is.kind == XG_IMAGE) return "[\"png\",\"jpg\",\"webp\",\"gif\",\"tiff\",\"bmp\",\"ppm\",\"pam\",\"ff\",\"qoi\",\"tga\"]";
    if (v->got && v->packed) return v->is.kind == XG_SOUND ? mda_box(v) == 1 ? "[\"m4a\"]" : "[\"weba\"]" : mda_box(v) == 1 ? "[\"mp4\",\"mov\",\"m4a\"]" : !strcmp(v->is.format, "webm") ? "[\"webm\",\"mkv\",\"weba\"]" : "[\"mkv\",\"mka\"]";
    return v->is.kind == XG_SOUND ? "[\"wav\",\"flac\",\"mp3\",\"aiff\",\"au\",\"caf\"]" : "[\"mov\",\"avi\",\"y4m\",\"png\",\"gif\",\"webp\",\"tiff\",\"wav\",\"flac\",\"mp3\"]";
}
static int mda_save(VcolMedia *v, LpOpt *q) {
    const char *path = lp_text(q, "path"), *end = lkn_end(path ? path : v->path), *as; const int said = lp_get(q, q->x, "quality") != NULL, loss = lp_flag(q, "loss"), film = v->is.kind == XG_VIDEO; const int64_t quality = lp_in(q, q->x, "quality", 92, 1, 320); char *err = q->err; const size_t errlen = q->errlen; MdaIn in; int rc = q->rc, sound = 0; if (rc) return rc;
    const MdaStep *now = mda_now(v); if (!v->done && !path) return VU_OK;
    if ((rc = mda_in(v, &in, err, errlen))) return rc;
    const int same = path ? !strcasecmp(end, lkn_end(v->path)) : 1; as = NULL; if (now->raw && same) as = "same"; else rc = mda_ready(v, &in, err, errlen);
    if (!rc && !as && v->packed) {                                    /* the container stays; an ending for sound alone takes that out of a film */
        const int mp4 = mda_box(v) == 1; if (lkn_in(mp4 ? "m4a m4b" : "weba mka", end)) { as = "same"; sound = film; } else if (same || (film && lkn_in(mp4 ? "mp4 m4v mov" : !strcmp(v->is.format, "webm") ? "webm mkv" : "mkv", end))) as = "same";
        if (as && sound && !v->is.sound) rc = vu_fail(err, errlen, VU_E_ARG, "this film has no sound");
    } else if (!rc && !as) { as = mda_writer(end, v->is.kind, film); if (!as && film && (as = mda_writer(end, XG_SOUND, 0)) != NULL) { sound = 1; if (!v->is.sound) rc = vu_fail(err, errlen, VU_E_ARG, "this film has no sound"); } }
    if (!rc && !as) { WJBuf b = {NULL, 0, 0}; vu_s(&b, mda_endings(v)); wjb_put(&b, "", 1); rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "'.%s' is not written here. These are: %s", end, (const char *)b.p); free(b.p); }
    if (!rc && film && !sound && strcmp(as, "same") && v->is.sound && !now->mute && !loss) {
        if (v->deaf) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the sound of this film would be lost, because %s. 'loss' saves it without", v->why); else if (!lkn_in("avi mov", as)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "'.%s' has no place for the sound of this film. 'loss' saves it without; .mov and .avi keep it", end);
    }
    if (!rc && said && quality > 100 && strcmp(as, "mp3")) rc = lp_bad(q, "quality", "1 to 100, and for .mp3 64 to 320 (kbit in a second)");
    MdaMake m = {v, &in, as, (int)quality, said, sound}; const MdeWhat what = {NULL, in.n, 0, mda_give, &m}; const int lost = as && strcmp(as, "same") && !mdi_holds(as) && !lkn_in("mp3 flac wav aiff caf mov avi", as);
    if (!rc && as && !strcmp(as, "mp3") && said) { static const int step[] = {64, 80, 96, 112, 128, 160, 192, 224, 256, 320}; int k = 0; while (k < 9 && step[k] < quality) k++; m.quality = step[k]; }
    if (!rc) rc = mde_put_by(&v->path, &v->file, &v->fresh, q, &what);
    mda_out(&in); if (rc) return rc;
    mda_clear(v); v->lost = lost; return mda_first(v, err, errlen);    /* it is saved; what is wrong with it now is told */
}

/* ================================================================ looking */

static int mda_state(VcolMedia *v, WJBuf *o) {
    static const char *const kind[] = {"unknown", "picture", "sound", "film"}; const XgInfo *f = &v->is; const MdaStep *now = mda_now(v); const int film = f->kind == XG_VIDEO; uint32_t w = f->w, h = f->h, ch; const char *t = now == v->step ? mda_type(f->format) : NULL; double sec = f->seconds, rate = f->rate, fps = f->fps; uint32_t channels = f->channels; uint64_t frames = f->frames;
    if (v->held > 4) { w = f->h; h = f->w; }                          /* as it is shown */
    if (v->got && !v->packed) {
        MdiPix like; if (f->kind != XG_SOUND) { const MdiView d = mda_drawn(v, &like); mdi_size(&d, d.n, &w, &h, &ch); }
        if (v->sound && !now->mute) { const MdsView s = {&v->pcm, NULL, v->snd, now->snd}; uint64_t n; mds_shape(&s, s.n, &n, &channels, &rate); if (!film) { sec = (double)n / rate; frames = n; } }
        if (film) { sec = now->tim.len; fps = now->tim.fps; frames = mdf_many(&now->tim); }
    } else if (v->packed) { if (now->cut) { sec = now->tim.len; frames = (uint64_t)((double)f->frames * (f->seconds > 0 ? sec / f->seconds : 1) + 0.5); } if (now->quarter & 1) { w = f->h; h = f->w; } }
    if (now != v->step && now->raw) t = mda_type(f->format);
    vu_s(o, "{\"path\":"); wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); vu_f(o, ",\"kind\":\"%s\",\"format\":", kind[f->kind == XG_IMAGE ? 1 : f->kind == XG_SOUND ? 2 : film ? 3 : 0]); vu_q(o, f->format);
    vu_s(o, ",\"codec\":"); if (f->codec) vu_q(o, f->codec); else vu_s(o, "null");
    vu_s(o, ",\"sound\":"); if (f->sound && !now->mute) vu_q(o, f->sound); else vu_s(o, "null");
    vu_f(o, ",\"w\":%u,\"h\":%u,\"bits\":%u,\"ms\":%llu,\"frames\":%llu,\"rate\":%llu,\"channels\":%u,\"fps\":", w, h, f->bits, VU_U(sec > 0 ? sec * 1000 + 0.5 : 0), VU_U(frames), VU_U(rate > 0 ? rate + 0.5 : 0), channels);
    if (fps > 0 && isfinite(fps)) wj_float(fps, o); else vu_s(o, "null");
    vu_f(o, ",\"size\":%llu,\"type\":", VU_U(v->seen.p ? v->seen.n : v->file.size)); if (t) vu_q(o, t); else vu_s(o, "null");
    vu_f(o, ",\"copied\":%s,\"change\":%s,\"why\":%s", v->packed ? "true" : "false", v->change ? "true" : "false", v->change ? "null" : "\"it was opened only to look at it\"");
    vu_f(o, ",\"changed\":%s,\"undo\":%s,\"redo\":%s,\"outside\":%s,\"lost\":%s,\"writes\":%s}", v->done ? "true" : "false", v->done ? "true" : "false", v->done < v->n ? "true" : "false", mda_outside(v) ? "true" : "false", v->lost ? "true" : "false", mda_endings(v));
    return VU_OK;
}
/* what a page is given: the file itself, or another form of it, which is made here and lies in v->seen */
static int mda_show(VcolMedia *v, int part, char *err, size_t errlen) {
    static const char *const moving[] = {"gif", "apng", "webp", "tiff"}; const XgInfo *f = &v->is; const char *own = mda_type(f->format); MdaIn in; int rc; if (v->seen.p && v->seen_part == part) return VU_OK;
    mda_unsee(v); if (part && f->kind != XG_VIDEO) return vu_fail(err, errlen, VU_E_ARG, "'part' is for films: their sound");
    if (part && (!f->sound || mda_now(v)->mute)) return vu_fail(err, errlen, VU_E_NOTFOUND, "this film has no sound");
    if (!part && own && mda_now(v)->raw) { v->type = own; return VU_OK; }      /* new tags are not seen or heard */
    if ((rc = mda_in(v, &in, err, errlen))) return rc;
    MdaMake m = {v, &in, "png", 92, 0, part}; const char *type = "image/png"; rc = mda_ready(v, &in, err, errlen);
    if (!rc && v->packed) { m.as = "same"; type = part ? mda_box(v) == 1 ? "audio/mp4" : "audio/webm" : own; if (!type) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "browsers do not play this %s", f->kind == XG_SOUND ? "sound" : "film"); }
    else if (!rc && (part || f->kind == XG_SOUND)) { m.as = "wav"; type = "audio/wav"; }
    else if (!rc && f->kind == XG_VIDEO) { size_t k = 0; while (k < 4 && strcmp(moving[k], f->format)) k++; if (k == 4) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "browsers do not play this film; 'frame' gives its pictures, and 'show' with 'part':'sound' what is heard"); m.as = "apng"; type = "image/apng"; }
    if (!rc && !(rc = mdr_spill(&v->seen, err, errlen))) { rc = mda_make(&m, &v->seen.s); v->seen.n = mdk_at(&v->seen.s); if (!rc) rc = mdr_done(&v->seen, err, errlen); }
    mda_out(&in); if (rc) { mda_unsee(v); return rc; }
    v->type = type; v->seen_part = part; return VU_OK;
}
static int mda_bytes(VcolMedia *v, LpOpt *q, WJBuf *o) {
    const uint64_t at = (uint64_t)lp_in(q, q->x, "at", 0, 0, INT64_MAX), want = (uint64_t)lp_in(q, q->x, "length", VCOL_MEDIA_PIECE, 1, VCOL_MEDIA_PIECE); int rc = q->rc; if (rc) return rc;
    if (!v->type && (rc = mda_show(v, 0, q->err, q->errlen))) return rc;
    const uint64_t size = v->seen.p ? v->seen.n : v->file.size, n = at >= size ? 0 : size - at < want ? size - at : want; uint8_t *mine = NULL; const uint8_t *p = v->seen.p ? v->seen.p + (n ? at : 0) : NULL;
    if (!v->seen.p && n) {
        if (mda_outside(v)) return vu_fail(q->err, q->errlen, VU_E_CONFLICT, "%s: somebody else changed it since it was opened: open it again", v->path);
        const int fd = v9_open(v->path, O_RDONLY | O_CLOEXEC | O_BINARY); uint64_t got = 0; if (fd < 0) { char *err = q->err; const size_t errlen = q->errlen; return VU_SYS(v->path); }
        p = mine = (uint8_t *)edit_xmalloc((size_t)n); while (got < n) { const int64_t r = v9_pread(fd, mine + got, (size_t)(n - got), at + got); if (r <= 0) break; got += (uint64_t)r; }
        v9_close_fd(fd); if (got < n) { free(mine); return vu_fail(q->err, q->errlen, VU_E_IO, "%s: it cannot be read", v->path); }
    }
    vu_f(o, "{\"at\":%llu,\"size\":%llu,\"data\":\"", VU_U(at), VU_U(size)); if (n) cl_b64(p, n, o);
    vu_s(o, "\"}"); free(mine); return VU_OK;
}
/* one picture, or a rectangle of it, at most `width` wide, as a PNG file */
static int mda_frame(VcolMedia *v, const MdaIn *in, LpOpt *q, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; const int64_t at = lp_in(q, q->x, "at_ms", 0, 0, INT64_MAX / 1000000), width = lp_in(q, q->x, "width", 0, 16, 16384), x = lp_in(q, q->x, "x", 0, 0, MDI_SIDE), y = lp_in(q, q->x, "y", 0, 0, MDI_SIDE), across = lp_in(q, q->x, "across", 0, 0, MDI_SIDE), down = lp_in(q, q->x, "down", 0, 0, MDI_SIDE); int rc = q->rc; if (rc) return rc;
    if (v->is.kind == XG_SOUND) return vu_fail(err, errlen, VU_E_ARG, "a sound has no pictures; 'cover' gives the one that lies in the file");
    if ((rc = mda_ready(v, in, err, errlen))) return rc;
    if (v->packed) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the pictures of this film are packed as %s, which only the browser or a program of your own unpacks", v->is.codec ? v->is.codec : "something unknown");
    MdfRun r = mda_run(v, in, NULL); MdiView w; MdiPix like; uint32_t W, H, ch; if (v->is.kind == XG_IMAGE) w = mda_drawn(v, &like); else { const MdfTime *t = &mda_now(v)->tim; const uint64_t many = mdf_many(t); const double j = (double)at / 1000 * t->fps + 1e-6; if ((rc = mdf_view(&r, j >= (double)many ? many - 1 : (uint64_t)j, &w, err, errlen))) { mdf_done(&r); return rc; } }
    MdiStage *s = (MdiStage *)edit_xcalloc(((size_t)w.n + 2) * sizeof *s); if (w.n) memcpy(s, w.s, w.n * sizeof *s); w.s = s; mdi_size(&w, w.n, &W, &H, &ch);
    if (across || down || x || y) {
        const int64_t a = across ? across : (int64_t)W - x, d = down ? down : (int64_t)H - y; if (x >= W || y >= H) rc = vu_fail(err, errlen, VU_E_ARG, "nothing of the picture lies there: it is %u x %u", W, H);
        else { MdiStage *c = &s[w.n++]; c->op = MDI_CROP; c->v[0] = (double)x; c->v[1] = (double)y; c->w = (uint32_t)(a < W - x ? a : W - x); c->h = (uint32_t)(d < H - y ? d : H - y); c->ch = ch; W = c->w; H = c->h; }
    }
    if (!rc && width && (uint64_t)width < W) { MdiStage *c = &s[w.n++]; const double h = nearbyint((double)H * (double)width / W); c->op = MDI_SIZE; c->v[0] = 4; c->w = (uint32_t)width; c->h = h < 1 ? 1 : (uint32_t)h; c->ch = ch; W = c->w; H = c->h; }
    WJBuf b = {NULL, 0, 0}; MdaSink k; const MdiHow how = {"png", 92, NULL, NULL};
    if (!rc && (uint64_t)W * H > 64u << 20) rc = vu_fail(err, errlen, VU_E_LIMIT, "this picture is too large to be shown at once: ask for a part of it (x, y, across, down) or for a smaller one (width)");
    if (!rc) { mdk_mem(&k, &b, err, errlen); rc = mdi_out(&w, &how, &k); const int end = mdk_close(&k); if (!rc) rc = end; }
    if (!rc) { vu_f(o, "{\"type\":\"image/png\",\"w\":%u,\"h\":%u,\"data\":\"", W, H); cl_b64(b.p, b.n, o); vu_s(o, "\"}"); }
    free(b.p); free(s); mdf_done(&r); return rc;
}

int vcol_media_open(const char *path, int change, VcolMedia **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL; V9Stat st; char *real = mde_real(path); int rc; if (!real) return VU_SYS(path);
    VcolMedia *v = (VcolMedia *)edit_xcalloc(sizeof *v); v->path = real; v->change = change != 0;
    if (v9_stat(real, &st)) rc = VU_SYS(real); else if (!V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", real);
    else { v->file = mde_file(&st); rc = mda_first(v, err, errlen); }
    if (rc) vcol_media_close(v); else *out = v;
    return rc;
}
void vcol_media_close(VcolMedia *v) { if (!v) return; mda_clear(v); free(v->step); free(v->pic); free(v->snd); free(v->path); free(v); }
int vcol_media_is(const char *path) { conv_Map m; XgInfo f; char no[256]; memset(&m, 0, sizeof m); if (!path || map(path, &m, no, sizeof no)) return 0; const int is = !mda_look(m.p, m.n, &f); conv_unmap(&m); return is; }
int vcol_media(VcolMedia *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!v || !ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    enum { MDJ_STATE, MDJ_SHOW, MDJ_BYTES, MDJ_FRAME, MDJ_WAVE, MDJ_NOTES, MDJ_COVER, MDJ_UNDO, MDJ_REDO, MDJ_SAVE, MDJ_ALL };
    static const struct { const char *name, *with; } job[MDJ_ALL] = {{"state", " do "}, {"show", " do part "}, {"bytes", " do at length "}, {"frame", " do at_ms width x y across down "}, {"wave", " do columns from_ms to_ms "}, {"notes", " do "}, {"cover", " do "}, {"undo", " do "}, {"redo", " do "}, {"save", " do path backup replace links anyway quality loss "}};
    LpOpt q; MdaIn in; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, MDA_KEYS, err, errlen); const char *what = rc ? NULL : lp_text(&q, "do"), *part = rc ? NULL : lp_text(&q, "part"); const MdaJob *j = what ? mda_job(v, what) : NULL;
    if (!rc && !(rc = q.rc)) {
        while (what && k < MDJ_ALL && strcmp(what, job[k].name)) k++;
        if (j) rc = mda_change(v, j, &q);
        else if (!what || k == MDJ_ALL) rc = lp_bad(&q, "do", v->is.kind == XG_SOUND ? "state, show, bytes, wave, notes, cover, tags, strip, undo, redo, save, or a change of a sound" : "state, show, bytes, frame, notes, tags, strip, undo, redo, save, or a change of a picture");
        else if (!(rc = lp_known(&q, q.x, job[k].with))) switch (k) {
        case MDJ_SHOW:
            if (part && strcmp(part, "sound")) rc = lp_bad(&q, "part", "\"sound\"");
            else if (!(rc = mda_show(v, part != NULL, err, errlen))) vu_f(out, "{\"type\":\"%s\",\"size\":%llu,\"made\":%s}", v->type, VU_U(v->seen.p ? v->seen.n : v->file.size), v->seen.p ? "true" : "false");
            break;
        case MDJ_BYTES: rc = mda_bytes(v, &q, out); break;
        case MDJ_FRAME: case MDJ_WAVE: case MDJ_NOTES: case MDJ_COVER:
            if ((rc = mda_in(v, &in, err, errlen))) break;
            if (k == MDJ_FRAME) rc = mda_frame(v, &in, &q, out); else if (k == MDJ_NOTES) rc = mda_notes(v, &in, out, err, errlen); else if (k == MDJ_COVER) rc = mda_cover(v, &in, out, err, errlen);
            else if (!(rc = mda_ready(v, &in, err, errlen))) { const MdsView w = mda_heard(v, &in); rc = v->sound ? mds_wave(&w, &q, out) : vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", v->why[0] ? v->why : "there is no sound in it that is read here"); }
            mda_out(&in); break;
        case MDJ_UNDO: if (v->done) { v->done--; mda_unsee(v); } else rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is nothing to take back"); break;
        case MDJ_REDO: if (v->done < v->n) { v->done++; mda_unsee(v); } else rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is nothing to do again"); break;
        case MDJ_SAVE: rc = !v->change && !lp_text(&q, "path") ? vu_fail(err, errlen, VU_E_PERM, "it was opened only to look at it") : mda_save(v, &q); break;
        default: break;
        }
        if (!rc && (j || k == MDJ_STATE || k >= MDJ_UNDO)) rc = mda_state(v, out);
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
