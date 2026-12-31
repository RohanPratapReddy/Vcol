/* cli.c: part of the program vcol (cmd/cmd.c includes it): "vcol external": the LibreOffice, the ffmpeg and the git of this computer are linked to Vcol, or no longer; "vcol office" and "vcol ffmpeg" use them.
 * Thin: every command becomes one question to vcol_office or vcol_ffmpeg (libreoffice/libreoffice.h, ffmpeg/ffmpeg.h), which also check everything */

typedef int (*CExtAsk)(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen);
static int c_ext_git(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) { return vcol_git(NULL, ask, n, out, err, errlen); }      /* only state, on, off: these need no file */
static const struct { const char *name; CExtAsk ask; } c_ext[] = {{"libreoffice", vcol_office}, {"ffmpeg", vcol_ffmpeg}, {"git", c_ext_git}};
enum { C_EXTS = sizeof c_ext / sizeof *c_ext };

typedef struct { uint64_t at; int shown; } CExtFar;
static void c_ext_far(void *ctx, uint64_t done, uint64_t total) {     /* how far it is, for somebody who looks on */
    CExtFar *f = (CExtFar *)ctx; if (!total || c_quiet || !c_tty(stderr)) return;
    const uint64_t p = done >= total ? 100 : done * 100 / total; if (f->shown && f->at == p) return;
    f->at = p; f->shown = 1; fprintf(stderr, "\r%3u%%", (unsigned)p); fflush(stderr);
}
/* one question; q: without its last brace. An error is said */
static int c_ext_ask(CExtAsk ask, WJBuf *q, WJBuf *o) {
    char err[1200] = ""; CExtFar f = {0, 0}; c_put(q, "}"); o->n = 0;
    c_stoppable = 1; vcol_external_watch(&c_stop, c_ext_far, &f); const int r = ask((const char *)q->p, q->n, o, err, sizeof err); vcol_external_watch(NULL, NULL, NULL); c_stoppable = 0;
    if (f.shown) fputs("\r    \r", stderr);
    return c_stop ? CX_STOPPED : r ? c_say(r, "%s", err) : CX_OK;
}
static int c_external(CArgs *a) {
    static const char *const keys[] = {"name", "on", "path", "site", NULL}; WJBuf q = {0}, o = {0}, all = {0}; int k = 0, rc = CX_OK; const char *what = a->n ? a->pos[0] : "list";
    if (!strcmp(what, "list")) {
        if (a->n > 1) return c_usage("vcol external list stands alone");
        c_put(&all, "["); for (k = 0; k < C_EXTS && !rc; k++) { q.n = 0; c_put(&q, "{\"do\":\"state\""); if (!(rc = c_ext_ask(c_ext[k].ask, &q, &o))) { if (k) c_put(&all, ","); wjb_put(&all, o.p, o.n); } }
        c_put(&all, "]"); if (!rc) { c_list(c_form(a), &all, NULL, keys); c_note("on: Vcol may use it. vcol external link NAME switches one on that is installed; Vcol does not come with them"); }
    } else {
        const int on = !strcmp(what, "link"); if (!on && strcmp(what, "unlink")) return c_usage("vcol external list, link NAME [PATH] or unlink NAME");
        if (a->n < 2 || (!on && a->n > 2)) return c_usage("vcol external %s NAME%s: libreoffice, ffmpeg or git", what, on ? " [PATH]" : "");
        while (k < C_EXTS && strcmp(c_ext[k].name, a->pos[1])) k++;
        if (k == C_EXTS) return c_usage("%s: only libreoffice, ffmpeg and git can be linked", a->pos[1]);
        c_put(&q, on ? "{\"do\":\"on\"" : "{\"do\":\"off\""); if (a->n > 2) c_set_text(&q, "path", a->pos[2]);
        if (!(rc = c_ext_ask(c_ext[k].ask, &q, &o))) {
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); char *path = c_member_text(&j, x, "path"), *version = c_member_text(&j, x, "version");
            if (on) c_note("linked: %s (%s)", path ? path : a->pos[1], version ? version : ""); else c_note("%s is no longer used. The program itself stays", a->pos[1]);
            free(path); free(version); wj_free(&j);
        }
    }
    free(q.p); free(o.p); free(all.p); return rc;
}

static int c_ext_files(const CArgs *a) {                              /* before anything is started */
    if (vcol_in_place(a->pos[0])) return c_usage("%s: this file lies in a .vcol; take it out first, as with vcol archive FILE unpack FOLDER", a->pos[0]);
    if (a->n > 1 && vu_exists(c_path(a->pos[1])) == 1 && !c_has(a, "force")) return c_say(VU_E_EXISTS, "%s: it exists already (--force replaces it)", a->pos[1]);
    return CX_OK;
}
static void c_ext_make(const CArgs *a, WJBuf *q) {                    /* what both have */
    const uint64_t limit = c_num(a, "limit", 0); const char *to = c_opt(a, "to");
    c_put(q, "{\"do\":\"convert\""); c_set_text(q, "path", c_path(a->pos[0])); c_set_text(q, "out", c_path(a->pos[1])); if (to) c_set_text(q, "to", to);
    if (c_has(a, "force")) c_put(q, ",\"replace\":true");
    if (limit) c_putf(q, ",\"limit_s\":%llu", (unsigned long long)limit);
}
static int c_office(CArgs *a) {
    WJBuf q = {0}, o = {0}; int rc; const uint64_t sheet = c_num(a, "sheet", 0);
    if (c_has(a, "kinds")) { if (a->n) return c_usage("--kinds stands alone"); c_put(&q, "{\"do\":\"kinds\""); if (!(rc = c_ext_ask(vcol_office, &q, &o))) c_json_line(&o); }
    else if (a->n != 2) return c_usage("vcol office FILE NEW: the ending of NEW says what it becomes, or --to");
    else if (!(rc = c_ext_files(a))) { c_ext_make(a, &q); if (sheet) c_putf(&q, ",\"sheet\":%llu", (unsigned long long)sheet); if (!(rc = c_ext_ask(vcol_office, &q, &o))) c_note("%s", a->pos[1]); }
    free(q.p); free(o.p); return rc;
}

/* 90, 90.5, 1:30, 0:01:30.25 -> milliseconds; -1: no time */
static int64_t c_ext_time(const char *s) {
    uint64_t ms = 0, part = 0; int digits = 0, colons = 0;
    for (; *s && *s != '.'; s++) { if (*s == ':') { if (!digits || ++colons > 2) return -1; ms = (ms + part) * 60; part = 0; digits = 0; } else if (*s >= '0' && *s <= '9' && ++digits < 9) part = part * 10 + (uint64_t)(*s - '0'); else return -1; }
    if (!digits || (colons && part > 59)) return -1;
    ms = (ms + part) * 1000; if (*s == '.') { uint64_t by = 100; if (!*++s) return -1; for (; *s; s++, by /= 10) { if (*s < '0' || *s > '9') return -1; ms += by * (uint64_t)(*s - '0'); } }
    return (int64_t)ms;
}
static int c_ffmpeg(CArgs *a) {
    static const struct { const char *option, *key; } number[] = {{"width", "width"}, {"height", "height"}, {"fps", "fps"}, {"quality", "quality"}, {"video-k", "video_k"}, {"audio-k", "audio_k"}, {"sound", "sound"}, {"channels", "channels"}}, time[] = {{"from", "from_ms"}, {"length", "length_ms"}}, text[] = {{"video", "video"}, {"audio", "audio"}}, flag[] = {{"silent", "silent"}, {"no-tags", "no_tags"}};
    static const char *const stream[] = {"index", "kind", "codec", "w", "h", "fps", "sound", "channels", "rate", NULL}, *const codec[] = {"name", "about", NULL}; WJBuf q = {0}, o = {0}; int rc;
    if (c_has(a, "codecs")) {
        if (a->n) return c_usage("--codecs stands alone");
        c_put(&q, "{\"do\":\"codecs\""); if (!(rc = c_ext_ask(vcol_ffmpeg, &q, &o))) { c_note("for --video:"); c_list(c_form(a), &o, "video", codec); c_note("for --audio:"); c_list(c_form(a), &o, "audio", codec); }
    } else if (!a->n) return c_usage("which file? vcol ffmpeg FILE says what is in it, vcol ffmpeg FILE NEW makes another one of it");
    else if ((rc = c_ext_files(a))) {}
    else if (a->n == 1) {
        c_put(&q, "{\"do\":\"info\""); c_set_text(&q, "path", c_path(a->pos[0]));
        if (!(rc = c_ext_ask(vcol_ffmpeg, &q, &o))) {
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); char *about = c_member_text(&j, x, "about"); const uint64_t s = c_member_num(&j, x, "ms") / 1000;
            c_note("%s, %llu:%02llu:%02llu", about ? about : "", (unsigned long long)(s / 3600), (unsigned long long)(s / 60 % 60), (unsigned long long)(s % 60)); free(about); wj_free(&j); c_list(c_form(a), &o, "streams", stream);
        }
    } else {
        c_ext_make(a, &q);
        for (size_t k = 0; k < sizeof number / sizeof *number; k++) if (c_has(a, number[k].option)) c_putf(&q, ",\"%s\":%llu", number[k].key, (unsigned long long)c_num(a, number[k].option, 0));
        for (size_t k = 0; k < sizeof time / sizeof *time && !rc; k++) { const char *s = c_opt(a, time[k].option); const int64_t ms = s ? c_ext_time(s) : 0; if (ms < 0) rc = c_usage("--%s %s: a time like 90, 1:30 or 0:01:30.5", time[k].option, s); else if (s) c_putf(&q, ",\"%s\":%lld", time[k].key, (long long)ms); }
        for (size_t k = 0; k < sizeof text / sizeof *text; k++) { const char *s = c_opt(a, text[k].option); if (s) c_set_text(&q, text[k].key, s); }
        for (size_t k = 0; k < sizeof flag / sizeof *flag; k++) if (c_has(a, flag[k].option)) c_putf(&q, ",\"%s\":true", flag[k].key);
        if (!rc && !(rc = c_ext_ask(vcol_ffmpeg, &q, &o))) c_note("%s", a->pos[1]);
    }
    free(q.p); free(o.p); return rc;
}
