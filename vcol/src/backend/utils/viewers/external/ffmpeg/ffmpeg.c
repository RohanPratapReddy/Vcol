/* ffmpeg.c: see ffmpeg.h. Part of vcol.c, which includes it behind ../libreoffice/libreoffice.c: extern.c there (xtn_) finds, switches and runs programs */
#include "ffmpeg.h"

static const char *const ffm_files[] = {"ffmpeg", NULL};
static const XtnKind ffm_kind = {"ffmpeg", "FFmpeg", "https://ffmpeg.org", ffm_files, "ffmpeg version", NULL}, ffm_look = {"ffmpeg", "ffprobe", "https://ffmpeg.org", ffm_files, "ffprobe version", NULL};
/* the readers it may use: those of one file. Not in it: hls, dash, concat, sdp, rtsp, image2 (names with %d), and everything that asks a device */
#define FFM_READERS "matroska,mov,mp4,avi,flv,asf,mpeg,mpegts,mpegvideo,m4v,h264,hevc,vvc,obu,ivf,rm,mxf,nut,gxf,wtv,dv,ogg,mp3,flac,wav,w64,aiff,aac,ac3,eac3,ac4,dts,dtshd,truehd,mlp,amr,amrnb,amrwb,ape,wv,tta,tak,caf,au,voc,dsf,mpc,mpc8,gsm," \
    "gif,apng,ico,png_pipe,jpeg_pipe,jpegls_pipe,bmp_pipe,tiff_pipe,webp_pipe,jpegxl_pipe,jpegxl_anim,j2k_pipe,psd_pipe,dds_pipe,exr_pipe,hdr_pipe,qoi_pipe,pcx_pipe,sgi_pipe,pam_pipe,pbm_pipe,pgm_pipe,ppm_pipe,pfm_pipe,phm_pipe,sunrast_pipe,xbm_pipe,xpm_pipe,xwd_pipe,dpx_pipe,cri_pipe,gem_pipe,pictor_pipe,yuv4mpegpipe"
/* pictures come through its input: then its reader for series of pictures, which goes by names, has nothing to go by. .heic and .avif are films to it, and it has to jump in them */
#define FFM_PICTURES "png jpg jpeg jpe jfif jls bmp dib tif tiff webp jxl jp2 j2k jpf jpx psd dds exr hdr qoi pcx sgi rgb pam pbm pgm ppm pnm pfm phm ras sun xbm xpm xwd dpx cin cri"
#define FFM_STILL FFM_PICTURES " heic heif avif gif ico"
static const struct { const char *end, *how; char kind; } ffm_writes[] = {      /* v film, a sound, i picture; how: its writer */
    {"mp4", "mp4", 'v'}, {"m4v", "mp4", 'v'}, {"mov", "mov", 'v'}, {"mkv", "matroska", 'v'}, {"webm", "webm", 'v'}, {"avi", "avi", 'v'}, {"mpg", "mpeg", 'v'}, {"ts", "mpegts", 'v'}, {"ogv", "ogv", 'v'}, {"gif", "gif", 'v'},
    {"mp3", "mp3", 'a'}, {"m4a", "ipod", 'a'}, {"aac", "adts", 'a'}, {"flac", "flac", 'a'}, {"wav", "wav", 'a'}, {"ogg", "ogg", 'a'}, {"opus", "opus", 'a'}, {"aiff", "aiff", 'a'}, {"mka", "matroska", 'a'}, {"ac3", "ac3", 'a'},
    {"png", "image2", 'i'}, {"jpg", "image2", 'i'}, {"webp", "image2", 'i'}, {"bmp", "image2", 'i'}, {"tiff", "image2", 'i'}, {"avif", "avif", 'i'}, {"jxl", "image2", 'i'}};
#define FFM_WRITES (sizeof ffm_writes / sizeof *ffm_writes)

static char *ffm_probe(const char *prog) {                            /* the ffprobe beside this ffmpeg */
    size_t n = strlen(prog); while (n && prog[n - 1] != '/' && prog[n - 1] != '\\') n--;
    char *d = vu_dup(prog, n), *o = vu_join(d, !strcasecmp(lkn_end(prog + n), "exe") ? "ffprobe.exe" : "ffprobe"); free(d); return o;
}
static int ffm_picture(const char *path) { return lkn_in(FFM_PICTURES, lkn_end(path)); }
/* the file as input, behind the limits that count for it. The word in front of the name keeps it a name, whatever it begins with */
static void ffm_input(XtnArgs *a, XtnRun *w, const char *real) {
    const int pic = ffm_picture(real); xtn_args(a, (const char *const[]){"-protocol_whitelist", pic ? "pipe" : "file", "-format_whitelist", FFM_READERS, "-max_pixels", "300000000", "-i", NULL});
    if (pic) { w->in = real; xtn_arg(a, "pipe:0"); } else { xtn_mine(a, vu_join("file:", xtn_plain(real))); if (w->nreads < 4) w->reads[w->nreads++] = real; }      /* behind the locks it may read this one file */
}

/* ================================================================ info */

static double ffm_real(const WJDoc *d, int64_t x) {                   /* numbers come as texts, too */
    if (x < 0) return 0;
    const WJNode *b = &d->node[x]; if (b->t == WJ_INT) return (double)b->v.i;
    if (b->t == WJ_FLOAT) return b->v.f;
    char *s = xtn_text(d, x); const double v = s ? strtod(s, NULL) : 0; free(s); return v > 0 && v < 9e15 ? v : 0;
}
static void ffm_copy(const WJDoc *d, int64_t x, const char *from, const char *to, WJBuf *o) {      /* a text or a number as it is */
    const int64_t v = ov_get(d, x, from); if (v < 0 || d->node[v].t == WJ_NULL || ov_is(d, v, "unknown") || ov_is(d, v, "0/0")) return;
    vu_f(o, ",\"%s\":", to); wj_dump(d, (uint64_t)v, 0, o);
}
static void ffm_number(const WJDoc *d, int64_t x, const char *from, const char *to, double by, WJBuf *o) { const double v = ffm_real(d, ov_get(d, x, from)); if (v > 0) vu_f(o, ",\"%s\":%llu", to, VU_U(v * by + 0.5)); }
static int ffm_ask(const XtnRoom *r, const char *prog, const char *real, WJBuf *out, uint64_t limit_ms, char *err, size_t errlen) {      /* what ffprobe says, as it says it */
    char *look = ffm_probe(prog); XtnArgs a; XtnRun w; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); int rc = xtn_ok(look, err, errlen);
    if (!rc) {
        w.heard = xtn_into; w.ctx = out; w.limit_ms = limit_ms; xtn_args(&a, (const char *const[]){look, "-v", "error", "-of", "json", "-show_format", "-show_streams", "-show_chapters", NULL}); ffm_input(&a, &w, real);
        rc = xtn_run(r, "ffprobe", a.v, &w, err, errlen);
    }
    xtn_args_free(&a); free(look); return rc;
}
typedef struct { uint64_t ms; int film, sound, cover; } FfmHas;        /* film: moving or still pictures that are no cover */
static int ffm_has(const XtnRoom *r, const char *prog, const char *real, FfmHas *h, char *err, size_t errlen) {
    WJBuf b = {NULL, 0, 0}; memset(h, 0, sizeof *h); int rc = ffm_ask(r, prog, real, &b, 120000, err, errlen);
    if (!rc) {
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b.p, b.n), s = x < 0 ? -1 : ov_get(&d, x, "streams");
        if (s < 0 || d.node[s].t != WJ_ARR || !d.node[s].n) rc = vu_fail(err, errlen, VU_E_DATA, "ffprobe finds no picture and no sound in it");
        else {
            uint64_t at = (uint64_t)s + 1; h->ms = (uint64_t)(ffm_real(&d, ov_get(&d, ov_get(&d, x, "format"), "duration")) * 1000);
            for (uint32_t k = 0; k < d.node[s].n; k++, at = wj_next(&d, at)) {
                const int64_t t = ov_get(&d, (int64_t)at, "codec_type"); const int cover = ffm_real(&d, ov_get(&d, ov_get(&d, (int64_t)at, "disposition"), "attached_pic")) > 0;
                if (ov_is(&d, t, "video")) { if (cover) h->cover = 1; else h->film = 1; } else if (ov_is(&d, t, "audio")) h->sound = 1;
            }
        }
        wj_free(&d);
    }
    free(b.p); return rc;
}
static int ffmj_info(LpOpt *q, const char *prog, const char *real, uint64_t limit_ms, WJBuf *o) {
    XtnRoom r; WJBuf b = {NULL, 0, 0}; WJDoc d; int rc = xtn_enter(&r, q->err, q->errlen); if (rc) return rc;
    rc = ffm_ask(&r, prog, real, &b, limit_ms, q->err, q->errlen); xtn_leave(&r); wj_init(&d);
    const int64_t x = rc ? -1 : wj_parse(&d, b.p, b.n), f = x < 0 ? -1 : ov_get(&d, x, "format"), s = x < 0 ? -1 : ov_get(&d, x, "streams"), c = x < 0 ? -1 : ov_get(&d, x, "chapters");
    if (!rc && (f < 0 || d.node[f].t != WJ_OBJ)) rc = vu_fail(q->err, q->errlen, VU_E_DATA, "ffprobe says nothing about it");
    if (!rc) {
        WJBuf t = {NULL, 0, 0}; ffm_copy(&d, f, "format_name", "format", &t); ffm_copy(&d, f, "format_long_name", "about", &t); ffm_number(&d, f, "duration", "ms", 1000, &t); ffm_number(&d, f, "size", "bytes", 1, &t); ffm_number(&d, f, "bit_rate", "rate", 1, &t); ffm_copy(&d, f, "tags", "tags", &t);
        vu_s(o, "{"); if (t.n) { wjb_put(o, t.p + 1, t.n - 1); vu_s(o, ","); } free(t.p); vu_s(o, "\"streams\":[");
        if (s >= 0 && d.node[s].t == WJ_ARR) { uint64_t at = (uint64_t)s + 1; for (uint32_t k = 0; k < d.node[s].n; k++, at = wj_next(&d, at)) {
            const int64_t i = (int64_t)at; vu_f(o, "%s{\"index\":%u", k ? "," : "", k); ffm_copy(&d, i, "codec_type", "kind", o); ffm_copy(&d, i, "codec_name", "codec", o); ffm_copy(&d, i, "profile", "profile", o);
            ffm_number(&d, i, "width", "w", 1, o); ffm_number(&d, i, "height", "h", 1, o); ffm_copy(&d, i, "pix_fmt", "pixels", o); ffm_copy(&d, i, "avg_frame_rate", "fps", o);
            ffm_number(&d, i, "sample_rate", "sound", 1, o); ffm_number(&d, i, "channels", "channels", 1, o); ffm_copy(&d, i, "channel_layout", "layout", o); ffm_number(&d, i, "bits_per_raw_sample", "bits", 1, o); ffm_number(&d, i, "bit_rate", "rate", 1, o);
            if (ffm_real(&d, ov_get(&d, ov_get(&d, i, "disposition"), "attached_pic")) > 0) vu_s(o, ",\"cover\":true");
            ffm_copy(&d, i, "tags", "tags", o); vu_s(o, "}");
        } }
        vu_s(o, "],\"chapters\":[");
        if (c >= 0 && d.node[c].t == WJ_ARR) { uint64_t at = (uint64_t)c + 1; for (uint32_t k = 0; k < d.node[c].n; k++, at = wj_next(&d, at)) {
            const int64_t i = (int64_t)at; vu_f(o, "%s{\"from\":%llu,\"to\":%llu", k ? "," : "", VU_U(ffm_real(&d, ov_get(&d, i, "start_time")) * 1000), VU_U(ffm_real(&d, ov_get(&d, i, "end_time")) * 1000)); ffm_copy(&d, ov_get(&d, i, "tags"), "title", "title", o); vu_s(o, "}");
        } }
        vu_s(o, "]}");
    }
    wj_free(&d); free(b.p); return rc;
}
static int ffmj_codecs(LpOpt *q, const char *prog, WJBuf *o) {        /* " V..... libx264   about": behind a line of dashes */
    XtnRoom r; WJBuf b = {NULL, 0, 0}, two[2] = {{NULL, 0, 0}, {NULL, 0, 0}}; XtnRun w; const char *const v[] = {prog, "-hide_banner", "-v", "error", "-encoders", NULL}; int rc = xtn_enter(&r, q->err, q->errlen), list = 0; if (rc) return rc;
    memset(&w, 0, sizeof w); w.heard = xtn_into; w.ctx = &b; w.limit_ms = 60000; rc = xtn_run(&r, "FFmpeg", v, &w, q->err, q->errlen); xtn_leave(&r); wjb_put(&b, "", 1);
    for (char *p = rc ? NULL : (char *)b.p; p && *p;) {
        char *e = strchr(p, '\n'); if (e) *e = 0;
        p[strcspn(p, "\r")] = 0; while (*p == ' ') p++;
        if (*p == '-') list = 1;
        else if (list && (*p == 'V' || *p == 'A') && strlen(p) > 8) {
            WJBuf *t = &two[*p == 'A']; char *name = p + strcspn(p, " "); while (*name == ' ') name++;
            char *about = name + strcspn(name, " "); if (*about) { *about++ = 0; while (*about == ' ') about++; }
            if (*name) { vu_s(t, t->n ? ",{\"name\":" : "{\"name\":"); vu_q(t, name); vu_s(t, ",\"about\":"); vu_q(t, about); vu_s(t, "}"); }
        }
        p = e ? e + 1 : NULL;
    }
    if (!rc) { vu_s(o, "{\"video\":["); if (two[0].n) wjb_put(o, two[0].p, two[0].n); vu_s(o, "],\"audio\":["); if (two[1].n) wjb_put(o, two[1].p, two[1].n); vu_s(o, "]}"); }
    free(b.p); free(two[0].p); free(two[1].p); return rc;
}

/* ================================================================ sound as a drawing */

typedef struct { int16_t *peak; uint32_t columns; uint64_t at, each; uint8_t half; int odd; } FfmWave;      /* 8000 samples a second, one channel; half: a sample that came in two pieces */
static int ffm_wave(void *ctx, const uint8_t *p, size_t n) {
    FfmWave *w = (FfmWave *)ctx; size_t k = 0;
    while (k < n) {
        uint16_t u; if (w->odd) { u = (uint16_t)(w->half | p[k++] << 8); w->odd = 0; } else if (k + 1 < n) { u = (uint16_t)(p[k] | p[k + 1] << 8); k += 2; } else { w->half = p[k++]; w->odd = 1; break; }
        const int16_t s = (int16_t)u; const uint64_t c = w->at++ / w->each; int16_t *q = w->peak + 2 * (c < w->columns ? c : w->columns - 1);
        if (s < q[0]) q[0] = s;
        if (s > q[1]) q[1] = s;
    }
    return 0;
}
static int ffmj_wave(LpOpt *q, const char *prog, const char *real, uint64_t limit_ms, WJBuf *o) {
    const int64_t columns = lp_in(q, q->x, "columns", 1000, 1, 20000); XtnRoom r; FfmHas h; FfmWave v; XtnArgs a; XtnRun w; int rc = q->rc; if (rc || (rc = xtn_enter(&r, q->err, q->errlen))) return rc;
    memset(&v, 0, sizeof v); memset(&a, 0, sizeof a); memset(&w, 0, sizeof w);
    if (!(rc = ffm_has(&r, prog, real, &h, q->err, q->errlen)) && !h.sound) rc = vu_fail(q->err, q->errlen, VU_E_NOTFOUND, "there is no sound in it");
    if (!rc && !h.ms) rc = vu_fail(q->err, q->errlen, VU_E_UNSUPPORTED, "the file does not say how long it is");
    if (!rc) {
        v.columns = (uint32_t)columns; v.each = h.ms * 8 / v.columns + 1; v.peak = (int16_t *)edit_xcalloc(2 * (size_t)columns * sizeof *v.peak); w.heard = ffm_wave; w.ctx = &v; w.limit_ms = limit_ms;
        xtn_args(&a, (const char *const[]){prog, "-hide_banner", "-nostdin", "-nostats", "-v", "error", NULL}); ffm_input(&a, &w, real); xtn_args(&a, (const char *const[]){"-map", "0:a:0", "-ac", "1", "-ar", "8000", "-c:a", "pcm_s16le", "-f", "s16le", "pipe:1", NULL});
        rc = xtn_run(&r, "FFmpeg", a.v, &w, q->err, q->errlen);
    }
    if (!rc) { vu_f(o, "{\"ms\":%llu,\"peaks\":[", VU_U(h.ms)); for (uint32_t k = 0; k < v.columns; k++) vu_f(o, "%s[%d,%d]", k ? "," : "", v.peak[2 * k], v.peak[2 * k + 1]); vu_s(o, "]}"); }
    xtn_args_free(&a); free(v.peak); xtn_leave(&r); return rc;
}

/* ================================================================ another file out of it */

typedef struct { XtnRun *w; char line[200]; size_t n; } FfmTell;       /* the lines of -progress: out_time_us=1234567 */
static int ffm_told(void *ctx, const uint8_t *p, size_t n) {
    FfmTell *t = (FfmTell *)ctx;
    for (size_t k = 0; k < n; k++) {
        if (p[k] != '\n') { if (t->n + 1 < sizeof t->line) t->line[t->n++] = (char)p[k]; continue; }
        t->line[t->n] = 0; t->n = 0; if (!strncmp(t->line, "out_time_us=", 12)) { const long long us = strtoll(t->line + 12, NULL, 10); if (us > 0) t->w->done = t->w->total && (uint64_t)us / 1000 > t->w->total ? t->w->total : (uint64_t)us / 1000; }
    }
    return 0;
}
static void ffm_time(XtnArgs *a, const char *what, int64_t ms) { char t[60]; const int l = snprintf(t, sizeof t, "%lld.%03d", (long long)(ms / 1000), (int)(ms % 1000)); xtn_arg(a, what); xtn_mine(a, vu_dup(t, (size_t)l)); }
/* how: the words between the input and the name of the new file. from, length: ms, < 0: not said */
static int ffm_make(const XtnRoom *r, const char *prog, const char *real, int64_t from, int64_t length, const XtnArgs *how, uint64_t total, const char *to, uint64_t limit_ms, char *err, size_t errlen) {
    XtnArgs a; XtnRun w; FfmTell t; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); memset(&t, 0, sizeof t); t.w = &w; w.heard = ffm_told; w.ctx = &t; w.limit_ms = limit_ms;
    { V9Stat s; if (strncmp(to, r->dir, strlen(r->dir)) && !v9_stat(to, &s)) { w.writes[0] = to; w.nwrites = 1; } }      /* behind the locks: besides its room only the one file it makes, when that is staged beside its place (a large film) */
    if (total && from > 0) total = total > (uint64_t)from ? total - (uint64_t)from : 0;
    w.total = length > 0 && (!total || (uint64_t)length < total) ? (uint64_t)length : total;
    xtn_args(&a, (const char *const[]){prog, "-hide_banner", "-nostdin", "-nostats", "-v", "error", "-y", "-progress", "pipe:1", NULL});      /* -y: the name is ours, and free */
    if (from > 0) ffm_time(&a, "-ss", from);
    ffm_input(&a, &w, real); if (length > 0) ffm_time(&a, "-t", length);
    if (how->v) xtn_args(&a, how->v);
    xtn_mine(&a, vu_join("file:", xtn_plain(to))); const int rc = xtn_run(r, "FFmpeg", a.v, &w, err, errlen); xtn_args_free(&a); return rc;
}
/* frame, view: a private copy */
static int ffmj_view(LpOpt *q, const char *prog, const char *real, int frame, uint64_t limit_ms, WJBuf *o) {
    static const char *const rest[] = {"in", "home", "tmp"}; const int64_t at = frame ? lp_in(q, q->x, "at_ms", 0, 0, INT64_MAX / 2000) : 0, width = frame ? lp_in(q, q->x, "width", 0, 16, 16384) : 0; XtnRoom r; FfmHas h; XtnArgs a; const char *end = "png"; int rc = q->rc; if (rc || (rc = xtn_enter(&r, q->err, q->errlen))) return rc;
    memset(&a, 0, sizeof a); rc = ffm_has(&r, prog, real, &h, q->err, q->errlen);
    if (!rc && !frame && !lkn_in(FFM_STILL, lkn_end(real))) end = h.film ? "webm" : h.sound ? "flac" : "png";
    if (!rc && !strcmp(end, "png") && !h.film && !h.cover) rc = vu_fail(q->err, q->errlen, VU_E_NOTFOUND, "there is no picture in it");
    if (!rc && h.ms && at && (uint64_t)at >= h.ms) rc = vu_fail(q->err, q->errlen, VU_E_ARG, "it is only %llu ms long", VU_U(h.ms));
    char *name = vu_join("view.", end), *to = rc ? NULL : xtn_at(&r, "out", name);
    if (!rc) {
        if (!strcmp(end, "png")) { xtn_args(&a, (const char *const[]){"-map", h.film ? "0:V:0" : "0:v:0", "-frames:v", "1", NULL}); if (width) { xtn_arg(&a, "-vf"); xtn_num(&a, "scale=", width, ":-1"); } xtn_args(&a, (const char *const[]){"-c:v", "png", "-f", "image2", "-update", "1", NULL}); }
        else if (!strcmp(end, "flac")) xtn_args(&a, (const char *const[]){"-map", "0:a:0", "-c:a", "flac", "-f", "flac", NULL});
        else xtn_args(&a, (const char *const[]){"-map", "0:V:0", "-map", "0:a:0?", "-sn", "-dn", "-vf", "scale=min(1280\\,iw):-2", "-pix_fmt", "yuv420p", "-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "6", "-row-mt", "1", "-crf", "34", "-b:v", "0", "-c:a", "libopus", "-ac", "2", "-b:a", "128k", "-f", "webm", NULL});
        rc = ffm_make(&r, prog, real, at, -1, &a, strcmp(end, "png") ? h.ms : 0, to, limit_ms, q->err, q->errlen);
        V9Stat st; if (!rc && (v9_stat(to, &st) || !st.st_size)) rc = vu_fail(q->err, q->errlen, VU_E_DATA, "nothing came out of it");
    }
    if (rc) xtn_leave(&r);
    else {
        for (size_t k = 0; k < sizeof rest / sizeof *rest; k++) { char *p = xtn_at(&r, rest[k], NULL); xtn_clear(p, 0); free(p); }
        vu_f(o, "{\"id\":\"%s\",\"path\":", r.id); vu_q(o, to); vu_f(o, ",\"to\":\"%s\"}", end); free(r.dir);
    }
    xtn_args_free(&a); free(name); free(to); return rc;
}
static const char *ffm_codec(LpOpt *q, const char *key) {             /* a name, and never another option */
    const char *s = lp_text(q, key); size_t n = 0; if (!s) return NULL;
    while (isalnum((unsigned char)s[n]) || (n && (s[n] == '_' || s[n] == '-'))) n++;
    if (!n || n > 60 || s[n]) { lp_bad(q, key, "the name of a codec, or \"copy\""); return NULL; }
    return s;
}
static int ffmj_convert(LpOpt *q, const char *prog, const char *real, uint64_t limit_ms, WJBuf *o) {
    const char *out = lp_text(q, "out"), *to = lp_text(q, "to"), *video = ffm_codec(q, "video"), *audio = ffm_codec(q, "audio"); const int replace = lp_flag(q, "replace"), silent = lp_flag(q, "silent"), bare = lp_flag(q, "no_tags");
    const int64_t from = lp_in(q, q->x, "from_ms", -1, 0, INT64_MAX / 2000), length = lp_in(q, q->x, "length_ms", -1, 1, INT64_MAX / 2000), width = lp_in(q, q->x, "width", 0, 16, 16384), height = lp_in(q, q->x, "height", 0, 16, 16384), fps = lp_in(q, q->x, "fps", 0, 1, 1000), quality = lp_in(q, q->x, "quality", -1, 0, 63),
        vk_ = lp_in(q, q->x, "video_k", 0, 1, 1000000), ak = lp_in(q, q->x, "audio_k", 0, 1, 10000), sound = lp_in(q, q->x, "sound", 0, 4000, 768000), channels = lp_in(q, q->x, "channels", 0, 1, 8);
    size_t k = 0; XtnRoom r; FfmHas h; XtnArgs a; VuStage g; char *tmp = NULL, *name; int rc = q->rc, stage = 0; char *err = q->err; const size_t errlen = q->errlen; if (rc) return rc;
    if (!out || !*out) return lp_bad(q, "out", "given: the name of the new file");
    if (!to) to = lkn_end(out);
    if (!strcasecmp(to, "jpeg")) to = "jpg"; else if (!strcasecmp(to, "tif")) to = "tiff"; else if (!strcasecmp(to, "mpeg")) to = "mpg"; else if (!strcasecmp(to, "aif")) to = "aiff"; else if (!strcasecmp(to, "oga")) to = "ogg";
    while (k < FFM_WRITES && strcasecmp(ffm_writes[k].end, to)) k++;
    if (k == FFM_WRITES) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "'%s' is no ending that can be written here: mp4, m4v, mov, mkv, webm, avi, mpg, ts, ogv, gif, mp3, m4a, aac, flac, wav, ogg, opus, aiff, mka, ac3, png, jpg, webp, bmp, tiff, avif, jxl", to);
    const char kind = ffm_writes[k].kind; const int same = video && !strcmp(video, "copy"), plain = audio && !strcmp(audio, "copy");
    if (kind == 'a' && (video || width || height || fps || vk_)) return vu_fail(err, errlen, VU_E_ARG, ".%s holds only sound", ffm_writes[k].end);
    if (kind == 'i' && (audio || sound || channels || ak || fps || length > 0)) return vu_fail(err, errlen, VU_E_ARG, ".%s holds one picture", ffm_writes[k].end);
    if ((same && (width || height || fps || vk_ || quality >= 0)) || (plain && (sound || channels || ak))) return vu_fail(err, errlen, VU_E_ARG, "with \"copy\" the bytes stay, so nothing about them can be changed");
    if ((rc = xtn_target(out, replace, err, errlen)) || (rc = xtn_enter(&r, err, errlen))) return rc;
    memset(&a, 0, sizeof a);
    if (!(rc = ffm_has(&r, prog, real, &h, err, errlen)) && (kind == 'a' ? !h.sound : kind == 'i' ? !h.film && !h.cover : !h.film)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, kind == 'a' ? "there is no sound in it" : "there is no picture in it");
    if (!rc && from > 0 && h.ms && (uint64_t)from >= h.ms) rc = vu_fail(err, errlen, VU_E_ARG, "it is only %llu ms long", VU_U(h.ms));
    if (!rc) {
        if (kind == 'v') { xtn_args(&a, (const char *const[]){"-map", "0:V:0", NULL}); if (silent || !strcmp(ffm_writes[k].how, "gif")) xtn_arg(&a, "-an"); else xtn_args(&a, (const char *const[]){"-map", "0:a?", NULL}); }
        else if (kind == 'a') xtn_args(&a, (const char *const[]){"-map", "0:a:0", "-vn", NULL}); else xtn_args(&a, (const char *const[]){"-map", h.film ? "0:V:0" : "0:v:0", "-frames:v", "1", "-an", NULL});
        xtn_args(&a, (const char *const[]){"-sn", "-dn", NULL}); if (bare) xtn_args(&a, (const char *const[]){"-map_metadata", "-1", "-map_chapters", "-1", NULL});
        if (width || height) { char t[80]; const int l = snprintf(t, sizeof t, "scale=%lld:%lld", (long long)(width ? width : -2), (long long)(height ? height : -2)); xtn_arg(&a, "-vf"); xtn_mine(&a, vu_dup(t, (size_t)l)); }
        if (fps) { xtn_arg(&a, "-r"); xtn_num(&a, "", fps, ""); }
        if (video) xtn_args(&a, (const char *const[]){"-c:v", video, NULL});
        if (audio) xtn_args(&a, (const char *const[]){"-c:a", audio, NULL});
        if (quality >= 0) {                                           /* what knows -crf gets that, the others their own scale */
            const int crf = video ? strstr(video, "x264") || strstr(video, "x265") || strstr(video, "vpx") || strstr(video, "av1") : kind == 'v' && lkn_in("mp4 m4v mov mkv webm", ffm_writes[k].end); xtn_arg(&a, kind == 'a' ? "-q:a" : crf ? "-crf" : "-q:v"); xtn_num(&a, "", quality, "");
            if (crf && !vk_ && ((video && strstr(video, "vpx")) || !strcmp(ffm_writes[k].how, "webm"))) xtn_args(&a, (const char *const[]){"-b:v", "0", NULL});      /* else it is only the worst that may come out */
        }
        if (vk_) { xtn_arg(&a, "-b:v"); xtn_num(&a, "", vk_, "k"); }
        if (ak) { xtn_arg(&a, "-b:a"); xtn_num(&a, "", ak, "k"); }
        if (sound) { xtn_arg(&a, "-ar"); xtn_num(&a, "", sound, ""); }
        if (channels) { xtn_arg(&a, "-ac"); xtn_num(&a, "", channels, ""); }
        if (!strcmp(ffm_writes[k].how, "mp4") || !strcmp(ffm_writes[k].how, "mov") || !strcmp(ffm_writes[k].how, "ipod")) xtn_args(&a, (const char *const[]){"-movflags", "+faststart", NULL});      /* it plays while it is still coming */
        xtn_args(&a, (const char *const[]){"-f", ffm_writes[k].how, NULL}); if (!strcmp(ffm_writes[k].how, "image2")) xtn_args(&a, (const char *const[]){"-update", "1", NULL});
        /* a picture goes over the private folder: its writer goes by the ending, and takes % in a name for a number. The others may be large, so they are written once, beside the place where they belong */
        if (kind == 'i') { name = vu_join("out.", ffm_writes[k].end); tmp = xtn_at(&r, "out", name); free(name); } else if (!(rc = vu_stage_open(out, &g, err, errlen))) { stage = 1; if (!(tmp = xtn_whole(g.tmp))) rc = VU_SYS(out); else { const int fd = v9_open(g.tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600); if (fd < 0) rc = VU_SYS(g.tmp); else v9_close_fd(fd); } }      /* made empty here, so that the locks can let it be written, and nothing else */
    }
    if (!rc) rc = ffm_make(&r, prog, real, from, length, &a, kind == 'i' ? 0 : h.ms, tmp, limit_ms, err, errlen);
    if (!rc && !stage) rc = xtn_put(tmp, out, replace, err, errlen);
    if (stage) {
        V9Stat st; if (!rc && (v9_stat(g.tmp, &st) || !st.st_size)) rc = vu_fail(err, errlen, VU_E_DATA, "nothing came out of it");
        if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, replace ? VU_REPLACE : VU_CREATE, NULL, err, errlen);
    }
    if (!rc) { vu_s(o, "{\"path\":"); vu_q(o, out); vu_f(o, ",\"to\":\"%s\"}", ffm_writes[k].end); }
    xtn_args_free(&a); free(tmp); xtn_leave(&r); return rc;
}

int vcol_ffmpeg(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
#define FFM_CONVERT " do path out to replace from_ms length_ms video audio width height fps quality video_k audio_k sound channels silent no_tags limit_s "
    static const struct { const char *name, *with; int64_t limit_s; } job[] = {{"close", " do id ", 0}, {"codecs", " do ", 0}, {"info", " do path limit_s ", 120}, {"frame", " do path at_ms width limit_s ", 120}, {"wave", " do path columns limit_s ", 120}, {"view", " do path limit_s ", 86400}, {"convert", FFM_CONVERT, 86400}};
    LpOpt q; const uint64_t had = out->n; const int jobs = (int)(sizeof job / sizeof *job); int k = 0, did = 0, rc = lp_open(&q, ask, n, FFM_CONVERT "id at_ms columns ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do"); char *prog = NULL, *real = NULL;
    if (!rc && !(rc = q.rc)) {
        if (what) rc = xtn_switch(&ffm_kind, &q, what, "-version", out, &did);
        if (did && !rc && !strcmp(what, "on")) {                      /* the other one has to be there, too; else it stays off */
            char said[300]; if (!(rc = xtn_choice(&ffm_kind, &prog, err, errlen)) && prog) { char *look = ffm_probe(prog); if (!(rc = xtn_ok(look, err, errlen))) rc = xtn_version(&ffm_look, look, "-version", said, sizeof said, err, errlen); free(look); if (rc) { char no[300]; (void)xtn_choose(&ffm_kind, NULL, no, sizeof no); } }
        }
        if (!did) {
            while (what && k < jobs && strcmp(what, job[k].name)) k++;
            if (!what || k == jobs) rc = lp_bad(&q, "do", "state, on, off, codecs, info, frame, wave, view, convert or close");
            else if ((rc = lp_known(&q, q.x, job[k].with))) {}
            else if (!k) rc = xtn_close(&q, out);
            else if ((rc = xtn_use(&ffm_kind, &prog, err, errlen))) {}
            else if (k == 1) rc = ffmj_codecs(&q, prog, out);
            else {
                const char *path = lp_text(&q, "path"); const uint64_t limit = (uint64_t)lp_in(&q, q.x, "limit_s", job[k].limit_s, 1, 7 * 86400) * 1000;
                if (q.rc) rc = q.rc; else if (!path || !*path) rc = lp_bad(&q, "path", "given");
                else if (!(rc = xtn_source(path, &real, err, errlen))) switch (k) {
                case 2: rc = ffmj_info(&q, prog, real, limit, out); break;
                case 3: case 5: rc = ffmj_view(&q, prog, real, k == 3, limit, out); break;
                case 4: rc = ffmj_wave(&q, prog, real, limit, out); break;
                default: rc = ffmj_convert(&q, prog, real, limit, out); break;
                }
            }
        }
    }
    if (rc) out->n = had;
    free(prog); free(real); lp_close(&q); return rc;
}
