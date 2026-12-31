/* viewers.c: see viewers.h. Part of vcol.c, which includes it behind all viewers, linker.c, external/libreoffice/libreoffice.c and external/ffmpeg/ffmpeg.c */
#include "viewers.h"
#include "md/md.h"
#include "hex/hex.h"
#include "text/text.h"
#include "docx/docx.h"
#include "pdf/pdf.h"
#include "data/data.h"
#include "media/media.h"
#include "external/external.h"

enum { VSH_NONE, VSH_MD, VSH_HEX, VSH_TEXT, VSH_DOCX, VSH_PDF, VSH_DATA, VSH_MEDIA, VSH_KINDS };
enum { VSH_ALONE, VSH_OFFICE, VSH_FFMPEG };
static const char *const vsh_name[] = {"", "markdown", "hex", "text", "docx", "pdf", "data", "media"}, *const vsh_program[] = {NULL, "libreoffice", "ffmpeg"};
#define VSH_DATA_ENDS "csv tsv tab json jsonl ndjson xlsx xlsm parquet"
/* what LibreOffice reads and no viewer here does. The second ones are texts, which else would open as such */
#define VSH_OFFICE_ENDS "doc dot dotx dotm odt ott sxw wps wpd wri abw lwp hwp pages xls xlsb xlt xltx xltm ods ots sxc dbf wk1 wks 123 wb2 numbers ppt pptx pptm pps ppsx pot potx odp otp sxi key odg otg sxd vsd vsdx vsdm vdx pub cdr cgm wmf emf odf sxm"
#define VSH_OFFICE_TEXTS "rtf fodt fods fodp fodg"
#define VSH_FFMPEG_ENDS "mkv avi wmv wma flv f4v m2ts mts ts vob mpg mpeg m2v 3gp 3g2 rm rmvb asf mxf ogv dv amr ac3 eac3 dts ape wv tta mka opus m4a m4b aac psd jxl jp2 j2k jpf jls dds exr heic heif avif xwd dpx"

/* kind: the viewer; by: through which program; on: it is switched on; plain: the viewer without it */
typedef struct { int kind, by, on, plain; } VshPlan;
/* path: the file; copy: what the viewer has open, when it came through a program: then id names it, and `to` is its ending. owed: the copy was saved, and the file not yet. took: the file as it was then */
struct VcolShow { VshPlan plan; int fresh, change, owed; char *path, *copy, id[17], to[8], why[200]; MdeFile took; void *p; };

static int vsh_kind(const char *s) { for (int k = 1; s && k < VSH_KINDS; k++) if (!strcmp(vsh_name[k], s)) return k; return VSH_NONE; }
static int vsh_run(int kind, void *p, const char *ask, uint64_t n, WJBuf *o, char *err, size_t errlen) {
    switch (kind) {
    case VSH_MD: return vcol_note((VcolNote *)p, ask, n, o, err, errlen);
    case VSH_HEX: return vcol_bytes((VcolBytes *)p, ask, n, o, err, errlen);
    case VSH_TEXT: return vcol_text((VcolText *)p, ask, n, o, err, errlen);
    case VSH_DOCX: return vcol_paper((VcolPaper *)p, ask, n, o, err, errlen);
    case VSH_PDF: return vcol_pdf((VcolPdf *)p, ask, n, o, err, errlen);
    case VSH_DATA: return vcol_data((VcolData *)p, ask, n, o, err, errlen);
    default: return vcol_media((VcolMedia *)p, ask, n, o, err, errlen);
    }
}
static void vsh_shut(int kind, void *p) {
    switch (p ? kind : 0) {
    case VSH_MD: vcol_note_close((VcolNote *)p); break;
    case VSH_HEX: vcol_bytes_close((VcolBytes *)p); break;
    case VSH_TEXT: vcol_text_close((VcolText *)p); break;
    case VSH_DOCX: vcol_paper_close((VcolPaper *)p); break;
    case VSH_PDF: vcol_pdf_close((VcolPdf *)p); break;
    case VSH_DATA: vcol_data_close((VcolData *)p); break;
    case VSH_MEDIA: vcol_media_close((VcolMedia *)p); break;
    default: break;
    }
}

/* ================================================================ which viewer */

static int vsh_on(int by, int *on, char *err, size_t errlen) {        /* only the choice is read; nothing is started */
    char *p = NULL; const int rc = by == VSH_ALONE ? VU_OK : xtn_choice(by == VSH_OFFICE ? &lof_kind : &ffm_kind, &p, err, errlen); *on = !rc && p != NULL; free(p); return rc;
}
static char *vsh_member(const WJBuf *b, const char *key) { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b->p, b->n); char *s = x < 0 ? NULL : lkc_text(&d, x, key); wj_free(&d); return s; }
/* by what is in the file, and by its name where that says more */
static int vsh_look(const char *path, VshPlan *o, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0}, a = {NULL, 0, 0}; const char *end = lkn_end(path); memset(o, 0, sizeof *o);
    vu_s(&q, "{\"do\":\"kind\",\"path\":"); if (wj_quote((const uint8_t *)path, strlen(path), 0, &q)) { free(q.p); return vu_fail(err, errlen, VU_E_ARG, "the name is no UTF-8"); }
    vu_s(&q, "}"); int rc = vcol_text(NULL, (const char *)q.p, q.n, &a, err, errlen); char *s = rc ? NULL : vsh_member(&a, "kind"); if (!rc) wjb_put(&a, "", 1);
    const int unsure = !rc && strstr((const char *)a.p, "\"sure\":false") != NULL; free(q.p); free(a.p); if (rc) return rc;      /* that answer holds no text of the file or its name */
    const int k = vsh_kind(s), text = k == VSH_TEXT, own = s && !strcmp(s, "vcol"), maybe = text && unsure; free(s);      /* k 0: bytes, or a file of Vcol */
    o->kind = o->plain = k ? k : VSH_HEX; if (own || k == VSH_PDF || k == VSH_DOCX || k == VSH_MD) return VU_OK;
    if (lkn_in(VSH_DATA_ENDS, end)) { o->kind = VSH_DATA; return VU_OK; }
    if (lkn_in(VSH_OFFICE_TEXTS, end) || (!text && lkn_in(VSH_OFFICE_ENDS, end))) o->by = VSH_OFFICE;
    else if (!text || maybe) {                                        /* bytes that could be letters of an old encoding, as those of a picture in qoi */
        conv_Map m; XgInfo f; memset(&m, 0, sizeof m); if (map(path, &m, err, errlen)) return mda_code(err);
        if (!mda_look(m.p, m.n, &f)) { o->kind = o->plain = VSH_MEDIA; if (mda_foreign(m.p, m.n, &f)) o->by = VSH_FFMPEG; } else if (!text && lkn_in(VSH_FFMPEG_ENDS, end)) o->by = VSH_FFMPEG;
        conv_unmap(&m);
    }
    return vsh_on(o->by, &o->on, err, errlen);
}
/* can the program write this format again? to: what it is asked for, NULL: what it shows best. *why stays empty when it can be changed */
static const char *vsh_back(const char *path, int by, char *why, size_t room) {
    const char *end = lkn_end(path), *w = NULL; *why = 0;
    if (by == VSH_OFFICE) {
        const int f = lof_of(path); if (f != LOF_TEXT && f != LOF_SHEET) snprintf(why, room, "slides and drawings are only shown here; they are changed in their own program");
        else if (!lof_filter(end, f, &w)) snprintf(why, room, "LibreOffice does not write .%.20s; it can be made into another file with `convert`", end); else return f == LOF_TEXT ? "docx" : "xlsx";
        return NULL;
    }
    size_t k = 0; const char *e = lkn_in("jpeg jpe jfif", end) ? "jpg" : lkn_in("tif", end) ? "tiff" : lkn_in("aif", end) ? "aiff" : end; while (k < FFM_WRITES && strcasecmp(ffm_writes[k].end, e)) k++;
    if (k == FFM_WRITES) snprintf(why, room, "ffmpeg is not asked to write .%.20s here; it can be made into another file with `convert`", end); else if (ffm_writes[k].kind == 'v') snprintf(why, room, "a film is changed with `convert` of ffmpeg, which goes from the file itself");
    return NULL;
}

/* ================================================================ through a program */

static int vsh_ask(int by, WJBuf *q, WJBuf *a, char *err, size_t errlen) { return by == VSH_OFFICE ? vcol_office((const char *)q->p, q->n, a, err, errlen) : vcol_ffmpeg((const char *)q->p, q->n, a, err, errlen); }
static void vsh_leave(VcolShow *v) {                                  /* the private copy goes */
    if (!v->id[0]) return;
    WJBuf q = {NULL, 0, 0}, a = {NULL, 0, 0}; char no[300]; vu_f(&q, "{\"do\":\"close\",\"id\":\"%s\"}", v->id); (void)vsh_ask(v->plan.by, &q, &a, no, sizeof no); free(q.p); free(a.p); v->id[0] = 0;
}
static int vsh_through(VcolShow *v, int64_t limit_s, char *err, size_t errlen) {
    const char *to = v->change ? vsh_back(v->path, v->plan.by, v->why, sizeof v->why) : NULL; WJBuf q = {NULL, 0, 0}, a = {NULL, 0, 0}; if (v->why[0]) v->change = 0;
    vu_s(&q, "{\"do\":\"view\",\"path\":"); if (wj_quote((const uint8_t *)v->path, strlen(v->path), 0, &q)) { free(q.p); return vu_fail(err, errlen, VU_E_ARG, "the name is no UTF-8"); }
    if (to) vu_f(&q, ",\"to\":\"%s\"", to);
    if (limit_s) vu_f(&q, ",\"limit_s\":%lld", (long long)limit_s);
    vu_s(&q, "}"); int rc = vsh_ask(v->plan.by, &q, &a, err, errlen); free(q.p); if (rc) { free(a.p); return rc; }
    char *id = vsh_member(&a, "id"), *path = vsh_member(&a, "path"), *end = vsh_member(&a, "to"); free(a.p);
    if (id) snprintf(v->id, sizeof v->id, "%s", id);                  /* from here on vcol_show_close takes it away */
    if (!id || !path || !end) rc = vu_fail(err, errlen, VU_E_DATA, "%s gave no copy to look at", vsh_program[v->plan.by]);
    else if (!(v->copy = mde_real(path))) rc = VU_SYS(path);
    else { snprintf(v->to, sizeof v->to, "%s", end); v->plan.kind = !strcmp(end, "pdf") ? VSH_PDF : !strcmp(end, "docx") ? VSH_DOCX : !strcmp(end, "xlsx") ? VSH_DATA : VSH_MEDIA; }
    free(id); free(path); free(end); return rc;
}
static int vsh_give(void *who, int fd, char *err, size_t errlen) {    /* the bytes of the file `who`, for mde_put_by */
    const char *from = (const char *)who; const int in = v9_open(from, O_RDONLY | O_CLOEXEC | O_BINARY); if (in < 0) return VU_SYS(from);
    uint8_t *b = (uint8_t *)edit_xmalloc(1u << 20); uint64_t at = 0; int rc = VU_OK;
    for (;;) { const int64_t n = v9_pread(in, b, 1u << 20, at); if (n < 0) rc = VU_SYS(from); if (n <= 0) break; if (wall(fd, b, (uint64_t)n, at)) { rc = VU_SYS("the new file"); break; } at += (uint64_t)n; }
    free(b); v9_close_fd(in); return rc;
}
static int vsh_save(VcolShow *v, LpOpt *q) {
    char *err = q->err, *made = NULL; const size_t errlen = q->errlen; const char *path = lp_text(q, "path"), *end = lkn_end(path ? path : v->path); const int anyway = lp_flag(q, "anyway"), replace = lp_flag(q, "replace"), loss = lp_flag(q, "loss"), same = !strcasecmp(end, v->to);
    const int64_t limit = lp_in(q, q->x, "limit_s", 0, 1, 86400); int rc = q->rc; V9Stat st; WJBuf a = {NULL, 0, 0}, w = {NULL, 0, 0}; if (rc) return rc;
    if (!v->change) return vu_fail(err, errlen, VU_E_PERM, "%s", v->why[0] ? v->why : "it was opened only to look at it");
    if (!*end) return lp_bad(q, "path", "a name with an ending, which says the format");
    if (!same && !loss) return vu_fail(err, errlen, VU_E_CONFLICT, "what .%s cannot hold is lost: say 'loss' to save it so, or save it under a name that ends with .%s", end, v->to);
    if (path) { if (vu_exists(path) == 1 && !replace) { char *r = mde_real(path); const int own = r && !strcmp(r, v->path); free(r); if (!own) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path); } }
    else if (!anyway) { if (v9_stat(v->path, &st)) return VU_SYS(v->path); const MdeFile now = mde_file(&st); if (mde_other(&now, &v->took)) return vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it since it was opened. 'anyway' writes over that", v->path); }      /* before the long work; it is looked at once more behind it */
    vu_s(&w, anyway ? "{\"do\":\"save\",\"anyway\":true}" : "{\"do\":\"save\"}"); rc = vsh_run(v->plan.kind, v->p, (const char *)w.p, w.n, &a, err, errlen); free(w.p); free(a.p); memset(&w, 0, sizeof w); memset(&a, 0, sizeof a); if (rc) return rc;
    v->owed = 1;                                                      /* the viewer thinks that all is saved; the file has nothing yet */
    if (!same) {
        size_t n = strlen(v->copy); while (n && v->copy[n - 1] != '/' && v->copy[n - 1] != '\\') n--;
        char *dir = vu_dup(v->copy, n), *name = vu_join("back.", end); made = vu_join(dir, name); free(dir); free(name);
        vu_s(&w, "{\"do\":\"convert\",\"path\":"); (void)wj_quote((const uint8_t *)v->copy, strlen(v->copy), 0, &w); vu_s(&w, ",\"out\":"); if (wj_quote((const uint8_t *)made, strlen(made), 0, &w)) rc = lp_bad(q, "path", "a name in UTF-8");
        if (limit) vu_f(&w, ",\"limit_s\":%lld", (long long)limit);
        vu_s(&w, ",\"replace\":true}"); if (!rc) rc = vsh_ask(v->plan.by, &w, &a, err, errlen);
        free(w.p); free(a.p);
    }
    const char *from = same ? v->copy : made; if (!rc && v9_stat(from, &st)) rc = VU_SYS(from);
    if (!rc) { const MdeWhat what = {NULL, (uint64_t)st.st_size, 0, vsh_give, (void *)(uintptr_t)from}; rc = mde_put_by(&v->path, &v->took, &v->fresh, q, &what); }
    if (made) { (void)v9_unlink(made); free(made); }
    if (!rc) v->owed = 0;
    return rc;
}
/* An answer of the viewer, told of the file: its name instead of the one of the copy, and whether the file (not the copy) was changed. Quotes in texts are written \", so a key can be found by its letters */
static void vsh_tell(const VcolShow *v, const WJBuf *in, WJBuf *o) {
    static const char changed[] = "\"changed\":false", outside[] = "\"outside\":false"; WJBuf was = {NULL, 0, 0}; V9Stat st; int other = v9_stat(v->path, &st) != 0; uint64_t from = 0, at = 0;
    if (!other) { const MdeFile now = mde_file(&st); other = mde_other(&now, &v->took); }
    vu_s(&was, "\"path\":"); (void)wj_quote((const uint8_t *)v->copy, strlen(v->copy), 0, &was);
#define VSH_AT(t, l) (in->n - at >= (l) && !memcmp(in->p + at, (t), (size_t)(l)))
    while (at < in->n) {
        const uint8_t *q = (const uint8_t *)memchr(in->p + at, '"', (size_t)(in->n - at)); if (!q) break;
        at = (uint64_t)(q - in->p); if (at && in->p[at - 1] == '\\') { at++; continue; }
        const int name = VSH_AT(was.p, was.n), mine = !name && v->owed && VSH_AT(changed, sizeof changed - 1), theirs = !name && !mine && other && VSH_AT(outside, sizeof outside - 1); if (!name && !mine && !theirs) { at++; continue; }
        wjb_put(o, in->p + from, at - from);
        if (name) { vu_s(o, "\"path\":"); (void)wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); at += was.n; } else if (mine) { vu_s(o, "\"changed\":true"); at += sizeof changed - 1; } else { vu_s(o, "\"outside\":true"); at += sizeof outside - 1; }
        from = at;
    }
#undef VSH_AT
    wjb_put(o, in->p + from, in->n - from); free(was.p);
}

/* ================================================================ one file */

/* the options for vcol_data_open: those of the ones said here that it knows */
static int vsh_table(LpOpt *q, WJBuf *o) {
    static const char *const key[] = {"format", "separator", "header", "as", "sheet"}; int any = 0; vu_s(o, "{");
    for (size_t k = 0; k < sizeof key / sizeof *key; k++) { const int64_t x = q->x < 0 ? -1 : ov_get(&q->d, q->x, key[k]); if (x < 0) continue; vu_f(o, "%s\"%s\":", any++ ? "," : "", key[k]); if (wj_dump(&q->d, (uint64_t)x, 0, o)) return lp_bad(q, key[k], "a value that can be used"); }
    vu_s(o, "}"); return any;
}
static int vsh_open(VcolShow *v, int kind, int make, LpOpt *q) {      /* the viewer itself */
    const char *file = v->copy ? v->copy : v->path, *as = lp_text(q, "as"), *password = lp_text(q, "password"); char *err = q->err; const size_t errlen = q->errlen; const int change = v->change; WJBuf t = {NULL, 0, 0}, a = {NULL, 0, 0}; int rc = q->rc; if (rc) return rc;
    switch (v->plan.kind = kind) {
    case VSH_MD: {
        VcolNote *p = NULL; rc = make ? vcol_note_new(file, &p, err, errlen) : vcol_note_open(file, change, &p, err, errlen); v->p = p;
        if (!rc && as && !make) { vu_s(&t, "{\"do\":\"read\",\"as\":"); vu_q(&t, as); vu_s(&t, "}"); rc = vcol_note(p, (const char *)t.p, t.n, &a, err, errlen); }      /* once more, in that encoding */
        break;
    }
    case VSH_HEX: { VcolBytes *p = NULL; rc = vcol_bytes_open(file, change, &p, err, errlen); v->p = p; break; }
    case VSH_TEXT: { VcolText *p = NULL; rc = make ? vcol_text_new(file, as, &p, err, errlen) : vcol_text_open(file, change, as, &p, err, errlen); v->p = p; break; }
    case VSH_DOCX: { VcolPaper *p = NULL; rc = make ? vcol_paper_new(file, &p, err, errlen) : vcol_paper_open(file, change, &p, err, errlen); v->p = p; break; }
    case VSH_PDF: { VcolPdf *p = NULL; rc = vcol_pdf_open(file, password, change, &p, err, errlen); v->p = p; break; }
    case VSH_DATA: { VcolData *p = NULL; const int any = vsh_table(q, &t); rc = q->rc ? q->rc : vcol_data_open(file, change, any ? (const char *)t.p : NULL, any ? t.n : 0, &p, err, errlen); v->p = p; break; }
    default: { VcolMedia *p = NULL; rc = vcol_media_open(file, change, &p, err, errlen); v->p = p; break; }
    }
    free(t.p); free(a.p); return rc;
}
int vcol_show_open(const char *path, int change, const char *options, uint64_t n, VcolShow **out, char *err, size_t errlen) {
    VU_ERR; if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL; LpOpt q; int rc = lp_open(&q, options, n, " kind program limit_s new as password format separator header sheet ", err, errlen); VcolShow *v = (VcolShow *)edit_xcalloc(sizeof *v); v->change = change != 0;
    const char *want = rc ? NULL : lp_text(&q, "kind"), *by = rc ? NULL : lp_text(&q, "program"); const int kind = vsh_kind(want), make = rc ? 0 : lp_flag(&q, "new"); const int64_t limit = rc ? 0 : lp_in(&q, q.x, "limit_s", 0, 1, 86400); V9Stat st;
    if (!rc) rc = q.rc;
    if (!rc && want && !kind) rc = lp_bad(&q, "kind", "markdown, text, hex, docx, pdf, data or media");
    if (!rc && by && strcmp(by, "none") && strcmp(by, vsh_program[VSH_OFFICE]) && strcmp(by, vsh_program[VSH_FFMPEG])) rc = lp_bad(&q, "program", "none, libreoffice or ffmpeg");
    if (!rc && make) {
        const char *end = lkn_end(path); const int k = kind ? kind : lkn_in("md markdown", end) ? VSH_MD : lkn_in("docx", end) ? VSH_DOCX : VSH_TEXT;
        v->path = vu_dup(path, strlen(path)); v->change = 1; rc = k == VSH_MD || k == VSH_TEXT || k == VSH_DOCX ? vsh_open(v, k, 1, &q) : vu_fail(err, errlen, VU_E_UNSUPPORTED, "a new file is made as markdown, text or docx");
    } else if (!rc) {
        if (!(v->path = mde_real(path)) || v9_stat(v->path, &st)) rc = VU_SYS(path); else if (!V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path);
        if (!rc) { v->took = mde_file(&st); if (!kind || (by && strcmp(by, "none"))) rc = vsh_look(v->path, &v->plan, err, errlen); }      /* a kind that is said is taken: no program is needed to look at bytes */
        if (!rc && by && strcmp(by, "none")) { v->plan.by = !strcmp(by, vsh_program[VSH_OFFICE]) ? VSH_OFFICE : VSH_FFMPEG; v->plan.on = 1; } else if (kind) { v->plan.kind = v->plan.plain = kind; v->plan.by = VSH_ALONE; } else if (by) v->plan.on = 0;
        if (!rc && v->plan.by && v->plan.on) { if (!(rc = vsh_through(v, limit, err, errlen))) rc = vsh_open(v, v->plan.kind, 0, &q); }
        else if (!rc) {
            const int k = v->plan.by ? v->plan.plain : v->plan.kind; rc = vsh_open(v, k, 0, &q);
            if (rc && !kind && k == VSH_DATA && v->plan.plain == VSH_TEXT && (rc == VU_E_UNSUPPORTED || rc == VU_E_DATA)) { vsh_shut(VSH_DATA, v->p); v->p = NULL; err[0] = 0; rc = vsh_open(v, VSH_TEXT, 0, &q); }      /* .json that is no table */
        }
    }
    lp_close(&q); if (rc) { vcol_show_close(v); return rc; }
    *out = v; return VU_OK;
}
void vcol_show_close(VcolShow *v) { if (!v) return; vsh_shut(v->plan.kind, v->p); vsh_leave(v); free(v->path); free(v->copy); free(v); }      /* first the viewer lets go: Windows removes no open file */
const char *vcol_show_kind(const VcolShow *v) { return v ? vsh_name[v->plan.kind] : ""; }

static int vshj_kind(LpOpt *q, WJBuf *o) {
    const char *path = lp_text(q, "path"); char why[200] = ""; VshPlan p; if (q->rc) return q->rc;
    if (!path || !*path) return lp_bad(q, "path", "given");
    char *real = mde_real(path); if (!real) { char *err = q->err; const size_t errlen = q->errlen; return VU_SYS(path); }
    const int rc = vsh_look(real, &p, q->err, q->errlen); int kind = p.kind; if (rc) { free(real); return rc; }
    if (p.by && p.on) { (void)vsh_back(real, p.by, why, sizeof why); const int f = p.by == VSH_OFFICE ? lof_of(real) : -1; kind = p.by == VSH_FFMPEG ? VSH_MEDIA : f == LOF_SHEET ? VSH_DATA : f == LOF_TEXT && !why[0] ? VSH_DOCX : VSH_PDF; } else if (p.by) kind = p.plain;
    vu_f(o, "{\"kind\":\"%s\",\"program\":", vsh_name[kind]); if (p.by) vu_q(o, vsh_program[p.by]); else vu_s(o, "null");
    vu_f(o, ",\"on\":%s,\"change\":%s}", p.on ? "true" : "false", vu_is_vcol(real) == 1 || why[0] ? "false" : "true"); free(real); return VU_OK;
}
static int vshj_programs(WJBuf *o, char *err, size_t errlen) {
    static const char q[] = "{\"do\":\"state\"}"; vu_s(o, "["); int rc = vcol_office(q, sizeof q - 1, o, err, errlen); if (rc) return rc;
    vu_s(o, ","); if ((rc = vcol_ffmpeg(q, sizeof q - 1, o, err, errlen))) return rc;
    vu_s(o, "]"); return VU_OK;
}
static void vshj_about(const VcolShow *v, WJBuf *o) {
    vu_f(o, "{\"kind\":\"%s\",\"path\":", vsh_name[v->plan.kind]); (void)wj_quote((const uint8_t *)v->path, strlen(v->path), 0, o); vu_s(o, ",\"program\":"); if (v->plan.by) vu_q(o, vsh_program[v->plan.by]); else vu_s(o, "null");
    vu_f(o, ",\"on\":%s,\"from\":", v->copy ? "true" : "false"); if (v->copy) { vu_q(o, lkn_end(v->path)); vu_f(o, ",\"to\":\"%s\"", v->to); } else vu_s(o, "null,\"to\":null");
    vu_f(o, ",\"change\":%s,\"why\":", v->change ? "true" : "false"); if (v->why[0]) vu_q(o, v->why); else vu_s(o, "null");
    vu_s(o, "}");
}
int vcol_show(VcolShow *v, const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const char state[] = "{\"do\":\"state\"}"; const uint64_t had = out->n; WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)ask, n), what = x < 0 || d.node[x].t != WJ_OBJ ? -1 : ov_get(&d, x, "do");
    const int about = ov_is(&d, what, "about"), save = ov_is(&d, what, "save"), kind = ov_is(&d, what, "kind"), programs = ov_is(&d, what, "programs"); wj_free(&d); int rc = VU_OK;
    if (!v) {
        LpOpt q; if (!(rc = lp_open(&q, ask, n, kind ? " do path " : " do ", err, errlen))) rc = kind ? vshj_kind(&q, out) : programs ? vshj_programs(out, err, errlen) : lp_bad(&q, "do", "kind or programs, as long as no file is open");
        lp_close(&q);
    } else if (about) vshj_about(v, out);
    else if (!v->copy) rc = vsh_run(v->plan.kind, v->p, ask, n, out, err, errlen);
    else {
        WJBuf a = {NULL, 0, 0}; LpOpt q;
        if (save) { if (!(rc = lp_open(&q, ask, n, " do path backup replace links anyway loss limit_s ", err, errlen))) rc = vsh_save(v, &q); lp_close(&q); if (!rc) rc = vsh_run(v->plan.kind, v->p, state, sizeof state - 1, &a, err, errlen); }
        else rc = vsh_run(v->plan.kind, v->p, ask, n, &a, err, errlen);
        if (!rc) vsh_tell(v, &a, out);
        free(a.p);
    }
    if (rc) out->n = had;
    return rc;
}
