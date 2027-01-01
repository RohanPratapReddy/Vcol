/* view.c: part of app.c. Files that are no tables, for the page: View (33) through utils/viewing, Link (34) through utils/viewers/linker.c, Extern (35): outside.c. See app.proto.
 *
 * Eight threads for a connection, made when they are needed: one for the viewers, one for other programs, two for LibreOffice and ffmpeg, one for git, one for searching (search.c), two for the uses (use/use.c: short and long), so that a large file which is taken out for another program holds up nobody who types. Each answers in the order of
 * the questions. Everything about a view, also whether it is open, belongs to the first thread; only the queues are shared.
 *
 * The page names files as always: a folder of this service and a name below it. No whole path comes from it, and none goes to it. The rights are looked at for every question, by the thread that answers it. */
#include "../viewing/viewing.h"
#include "../viewers/linker.h"
#include "../viewers/regex/regex.h"
#include "../viewers/external/external.h"
#include "../versioning/external/external.h"

#define WAP_SIDES 9
#define WAP_COPIES 32                                                 /* files that LibreOffice or ffmpeg made for one page to look at */
#define WAP_VIEWS 32                                                  /* open views of one page */
enum { WAPV_OPEN = 1, WAPV_ASK, WAPV_CLOSE, WAPV_KIND, WAPV_PLAIN };
enum { WAPL_APPS = 1, WAPL_OPEN, WAPL_LIST, WAPL_STATE, WAPL_TAKE, WAPL_CLOSE };
typedef struct WapAsked { struct WapAsked *next; uint64_t id; int off, save; uint8_t *p; uint64_t n; char *text, *name; int64_t user; int manage; } WapAsked;      /* text: the permissions of who asks, NULL: there are no users. save: it writes a file. user, name: who has signed in, 0: there are no users */
typedef struct { WapConn *c; int link, on, quit, busy; volatile int stop; uint64_t now; pthread_t t; pthread_mutex_t mu; pthread_cond_t some; WapAsked *first, *last; uint32_t n; } WapSide;
typedef struct { uint64_t no; uint32_t folder; char *rel, *place; int change, copied; VcolView *v; } WapView;
typedef struct { char id[17], *rel, *path; uint64_t folder; } WapCopy;      /* folder, rel: the file it was made of */
typedef struct WapViews { WapSide side[WAP_SIDES]; WapView v[WAP_VIEWS]; pthread_mutex_t cmu; WapCopy copy[WAP_COPIES]; struct WuState *state; struct WapTerm *term[8]; } WapViews;      /* link: 0 viewers, 1 programs, 2 short and 3 long work of LibreOffice and ffmpeg */
typedef struct { uint64_t view, what, folder; char *rel, *place, *kind, *as, *password, *json, *copy; int change, make; } WapLooks;

static void wap_wipe(char *s);
static void wap_asked_free(WapAsked *j) { if (j->p) OPENSSL_cleanse(j->p, (size_t)j->n); free(j->p); free(j->text); free(j->name); free(j); }
static void wap_looks_free(WapLooks *q) { free(q->rel); free(q->place); free(q->kind); free(q->as); wap_wipe(q->password); free(q->json); free(q->copy); }
static const char *wap_tail(const char *rel) { const char *s = strrchr(rel, '/'); return s ? s + 1 : rel; }
/* all files but keys, what is on its way, and what belongs to the files here. Hidden names and links: vso_path */
static int wap_viewable(const char *name) { return name_kind_of(name, 0) != NAME_CONFIG && !wap_ends(name, ".key") && !strstr(name, ".take-"); }
/* files of Vcol and what lies beside them (.wal, .lock, .hist ..) are only looked at this way: they are changed by what knows them */
static int wap_of_vcol(const char *name) { return strstr(name, ".vcol") || strstr(name, ".qvcol") || strstr(name, ".dvcol") || strstr(name, ".avcol") || strstr(name, ".vvcol") || strstr(name, ".fvcol") || wap_ends(name, ".vcolx") || wap_ends(name, ".lku") || wap_ends(name, ".sig"); }

/* a name from the page -> the file, when it may be used so. need: RG_ of it as a whole; make: 1: it need not be there, 2: and one that is there may go */
static int wap_view_file(Wap *a, const char *text, uint64_t folder, const char *rel, uint32_t need, int make, char **path, char *err, size_t errlen) {
    V9Stat st; uint32_t whole = 0; int rc; *path = NULL;
    if (folder >= WAP_FAR) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "files on servers are not opened this way: get the file first");
    const char *root = rel && *rel ? wap_root_of(a, folder, rel) : NULL; if (!root) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    if ((rc = wap_below(folder, root, rel, 1, path, err, errlen))) return rc;
    if ((make || (need & ~(uint32_t)RG_SELECT)) && (rc = wap_pc_change(a, folder, *path, err, errlen))) { free(*path); *path = NULL; return rc; }
    const int is = !v9_stat(*path, &st);
    if (!wap_viewable(wap_tail(rel)) || strstr(rel, ".take-")) rc = vu_fail(err, errlen, VU_E_PERM, "this file is not shown here");
    else if (is && !V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", rel);
    else if (!is && !make && !vvr_kept(*path)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", rel);      /* deleted, with versions: a place "@7:" of it is still looked at */
    else if (make && wap_of_vcol(wap_tail(rel))) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is a name for files of Vcol", rel);
    else if (text) {
        if (make == 2 && is) need |= RG_DROP;
        (void)rg_text_on(text, *path, 0, &whole);
        if ((whole & need) != need) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no right for that on the whole file");
    }
    if (!rc && is && a->o->users) rc = vuc_guard(a->o->users, *path, 0, err, errlen);
    if (rc) { free(*path); *path = NULL; }
    return rc;
}
/* whole paths in an answer ("path", "file") -> folder and name. A quote inside of a text is written \", so these keys are found by their letters. Files in no folder of this service: own: that name is said, strict: an error,
 * neither: null. strict 2: own in any case, for the copy of a file that lies in another one */
static int wap_view_say(const Wap *a, const char *own, int strict, WJBuf *t, char *err, size_t errlen) {
    WJBuf o = {NULL, 0, 0}; uint64_t at = 0, had = 0; int rc = VU_OK;
    while (!rc && at + 8 < t->n) {
        if (memcmp(t->p + at, "\"path\":\"", 8) && memcmp(t->p + at, "\"file\":\"", 8)) { at++; continue; }
        uint64_t z = at + 8; while (z < t->n && t->p[z] != '"') z += t->p[z] == '\\' ? 2 : 1;
        if (z >= t->n) { rc = vu_fail(err, errlen, VU_E_OTHER, "an answer is broken"); break; }
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, t->p + at + 7, z - at - 6); const char *rel = NULL; int k = -1;
        char *s = x >= 0 && d.node[x].t == WJ_STR ? vu_dup((const char *)d.text + d.node[x].v.s.a, (size_t)d.node[x].v.s.b) : NULL; wj_free(&d);
        if (s && strict != 2) { k = wap_inside(a, s, &rel); if (k >= 0) for (char *p = s; *p; p++) if (*p == '\\') *p = '/'; }
        wjb_put(&o, t->p + had, at - had);
        if (k >= 0) { vu_s(&o, "\"path\":"); wj_quote((const uint8_t *)rel, strlen(rel), 0, &o); vu_f(&o, ",\"folder\":%d", k); }
        else if (strict == 1) rc = vu_fail(err, errlen, VU_E_PERM, "that file lies in none of the folders that vcol app was started with");
        else { vu_s(&o, "\"path\":"); if (own) wj_quote((const uint8_t *)own, strlen(own), 0, &o); else vu_s(&o, "null"); }
        free(s); at = had = z + 1;
    }
    if (!rc && had) { wjb_put(&o, t->p + had, t->n - had); free(t->p); *t = o; } else free(o.p);
    return rc;
}

/* ---- views */
static WapView *wap_view_of(WapViews *w, uint64_t no) { for (int k = 0; k < WAP_VIEWS && no; k++) if (w->v[k].v && w->v[k].no == no) return &w->v[k]; return NULL; }
static void wap_view_shut(WapView *v) { vcol_view_close(v->v); free(v->rel); free(v->place); memset(v, 0, sizeof *v); }
static int wap_copy_find(WapViews *w, const char *id, uint64_t *folder, char **rel, char **path, char *err, size_t errlen);
/* a table that is looked at as `data` lies in a private file of this account: the page gets its lines with `rows`, and does not hear where that file is. In texts the quotes are written \", so the key is found by its letters */
static void wap_view_table(const WapView *v, WJBuf *t) {
    if (strcmp(vcol_view_kind(v->v), "data")) return;
    WJBuf o = {NULL, 0, 0}; uint64_t at = 0, had = 0;
    while (at + 9 < t->n) {
        if (memcmp(t->p + at, "\"table\":\"", 9)) { at++; continue; }
        uint64_t z = at + 9; while (z < t->n && t->p[z] != '"') z += t->p[z] == '\\' ? 2 : 1;
        if (z >= t->n) break;
        wjb_put(&o, t->p + had, at - had); vu_s(&o, "\"table\":null"); at = had = z + 1;
    }
    if (had) { wjb_put(&o, t->p + had, t->n - had); free(t->p); *t = o; } else free(o.p);
}
static int wap_view_open(WapViews *w, Wap *a, const char *text, WapLooks *q, WJBuf *out, char *err, size_t errlen) {
    WapView *v = NULL; char *path, *copy = NULL; VcolViewOpt o; WJBuf s = {NULL, 0, 0}; const int in = q->place && *q->place, copied = q->copy && *q->copy;
    if (!q->view || wap_view_of(w, q->view)) return vu_fail(err, errlen, VU_E_ARG, "each view needs a number of its own, 1 or more");
    for (int k = 0; k < WAP_VIEWS && !v; k++) if (!w->v[k].v) v = &w->v[k];
    if (!v) return vu_fail(err, errlen, VU_E_LIMIT, "%d files are open to look at: close one first", WAP_VIEWS);
    if (q->change && !q->make && !in && q->rel && wap_of_vcol(wap_tail(q->rel))) return vu_fail(err, errlen, VU_E_PERM, "%s: a file of Vcol is only looked at this way", q->rel);
    if (copied) {                                                     /* what `look` made. The rights on the file it was made of are looked at, now and for every question */
        if (q->change || q->make || in) return vu_fail(err, errlen, VU_E_ARG, "a copy is only looked at");
        free(q->rel); q->rel = NULL; const int no = wap_copy_find(w, q->copy, &q->folder, &q->rel, &copy, err, errlen); if (no) return no;
    }
    int rc = wap_view_file(a, text, q->folder, q->rel, q->make ? RG_CREATE : RG_SELECT | (q->change ? RG_UPDATE : 0u), q->make, &path, err, errlen); if (rc) { free(copy); return rc; }
    if (copied) { free(path); path = copy; }
    memset(&o, 0, sizeof o); o.program = "none"; o.more = q->json && *q->json ? q->json : NULL; o.kind = q->kind && *q->kind ? q->kind : NULL; o.place = in ? q->place : NULL; o.as = q->as && *q->as ? q->as : NULL; o.password = q->password && *q->password ? q->password : NULL; o.change = q->change; o.make = q->make;
    char *inner = NULL;
    if (in && *o.place == '@' && vvr_any(path)) {                     /* "@7:": any file, as it was in version 7: read where it is kept */
        char *e = NULL, *store = NULL; const unsigned long long n = strtoull(o.place + 1, &e, 10); Vvr *vv = NULL;
        if (!n || *e != ':' || e[1]) rc = vu_fail(err, errlen, VU_E_ARG, "which version?"); else if (!(rc = vvr_open(path, &vv, err, errlen))) rc = vvf_inside(vv, n, &store, &inner, err, errlen);
        vvr_close(vv); if (rc) { free(path); return rc; }
        free(path); path = store; o.place = inner;
    }
    if (!(rc = vcol_view_open(path, &o, &v->v, err, errlen))) {
        v->no = q->view; v->folder = (uint32_t)q->folder; v->rel = q->rel; q->rel = NULL; v->place = in ? q->place : NULL; if (in) q->place = NULL; v->change = q->change || q->make; v->copied = copied;
        if (!(rc = vcol_view_ask(v->v, "{\"do\":\"state\"}", 14, &s, err, errlen)) && !(rc = wap_view_say(a, v->rel, in || copied ? 2 : 0, &s, err, errlen))) { wap_view_table(v, &s); vu_f(out, "{\"view\":%llu,\"kind\":\"%s\",\"state\":", VU_U(v->no), vcol_view_kind(v->v)); wjb_put(out, s.p, s.n); vu_s(out, "}"); }
        if (rc) wap_view_shut(v);
    } else v->v = NULL;
    free(s.p); free(path); free(inner); return rc;
}
static int wap_view_ask(WapViews *w, Wap *a, const char *text, WapLooks *q, WJBuf *out, char *err, size_t errlen) {
    WapView *v = wap_view_of(w, q->view); char *path = NULL, *to = NULL; WJBuf s = {NULL, 0, 0}; WJDoc d; int rc, save = 0, beside = 0, replace = 0, backup = 0; const int as = q->rel && *q->rel;      /* as: under another name */
    if (!v) return vu_fail(err, errlen, VU_E_NOTFOUND, "this view is not open");
    if (!q->json) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)q->json, strlen(q->json));
    if (x < 0 || d.node[x].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "the question of a view is a JSON object");
    else if (ov_get(&d, x, "path") >= 0) rc = vu_fail(err, errlen, VU_E_PERM, "no paths here: another name is said with folder and path");
    else {
        const int64_t r = ov_get(&d, x, "replace"), b = ov_get(&d, x, "backup"); rc = VU_OK;
        save = ov_is(&d, ov_get(&d, x, "do"), "save"); beside = ov_is(&d, ov_get(&d, x, "do"), "beside"); replace = r >= 0 && d.node[r].t == WJ_TRUE; backup = b >= 0 && d.node[b].t == WJ_TRUE;
    }
    wj_free(&d);
    if (!rc && as && (!save || v->place)) rc = vu_fail(err, errlen, VU_E_ARG, "another name is for `save` of a file on the disk");
    if (!rc && v->copied && (save || beside)) rc = vu_fail(err, errlen, VU_E_ARG, "this is only a copy to look at: `convert` makes a file of it");
    /* a new file is not there before the first `save`. Then it is one like all others */
    if (!rc && (rc = wap_view_file(a, text, v->folder, v->rel, RG_SELECT | (v->change ? RG_UPDATE : 0u), 0, &path, err, errlen)) == VU_E_NOTFOUND) rc = wap_view_file(a, text, v->folder, v->rel, v->change ? RG_CREATE : RG_SELECT, 1, &path, err, errlen);
    if (!rc && as) rc = wap_view_file(a, text, q->folder, q->rel, RG_CREATE, replace ? 2 : 1, &to, err, errlen);
    if (!rc && as && vu_is_vcol(to) == 1) rc = vu_fail(err, errlen, VU_E_PERM, "%s: a file of Vcol is not replaced this way", q->rel);
    if (!rc && save && backup) {                                      /* the old one stays as NAME.bak, which is a new file */
        char *const old = vu_join(as ? q->rel : v->rel, ".bak"), *p = NULL; rc = wap_view_file(a, text, as ? q->folder : v->folder, old, RG_CREATE, replace ? 2 : 1, &p, err, errlen); free(old); free(p);
    }
    if (!rc && as) {
        size_t n = strlen(q->json); while (n && q->json[n - 1] != '}') n--;
        wjb_put(&s, q->json, n - 1); vu_s(&s, ",\"path\":"); wj_quote((const uint8_t *)to, strlen(to), 0, &s); vu_s(&s, "}");      /* there is "do" in front of it */
        if (!(rc = vcol_view_ask(v->v, (const char *)s.p, s.n, out, err, errlen))) { free(v->rel); v->rel = q->rel; q->rel = NULL; v->folder = (uint32_t)q->folder; }
    } else if (!rc) rc = vcol_view_ask(v->v, q->json, strlen(q->json), out, err, errlen);
    if (!rc) rc = wap_view_say(a, v->rel, beside ? 1 : v->place || v->copied ? 2 : 0, out, err, errlen);
    if (!rc) wap_view_table(v, out);
    free(s.p); free(path); free(to); return rc;
}
static int wap_view_does(WapViews *w, Wap *a, const char *text, WapLooks *q, WJBuf *out, char *err, size_t errlen) {
    switch (q->what) {
    case WAPV_OPEN: return wap_view_open(w, a, text, q, out, err, errlen);
    case WAPV_ASK: return wap_view_ask(w, a, text, q, out, err, errlen);
    case WAPV_CLOSE: {
        WapView *v = wap_view_of(w, q->view); if (!v) return vu_fail(err, errlen, VU_E_NOTFOUND, "this view is not open");
        if (!q->change && vcol_view_unsaved(v->v)) return vu_fail(err, errlen, VU_E_CONFLICT, "something in %s is not saved", v->rel);
        wap_view_shut(v); return VU_OK;
    }
    case WAPV_KIND: {
        char *path; int rc = wap_view_file(a, text, q->folder, q->rel, RG_SELECT, 0, &path, err, errlen); if (rc) return rc;
        WJBuf s = {NULL, 0, 0}; vu_s(&s, "{\"do\":\"kind\",\"path\":"); wj_quote((const uint8_t *)path, strlen(path), 0, &s); if (q->place && *q->place) { vu_s(&s, ",\"place\":"); wj_quote((const uint8_t *)q->place, strlen(q->place), 0, &s); } vu_s(&s, "}");
        rc = vcol_view((const char *)s.p, s.n, out, err, errlen); free(s.p); free(path); return rc;
    }
    case WAPV_PLAIN: {
        if (!q->json) break;
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, (const uint8_t *)q->json, strlen(q->json)); const int names = x >= 0 && d.node[x].t == WJ_OBJ && ov_get(&d, x, "path") >= 0; wj_free(&d);
        return names ? vu_fail(err, errlen, VU_E_PERM, "no paths here: a file is opened first") : vcol_view_plain(q->kind, q->json, strlen(q->json), out, err, errlen);
    }
    default: break;
    }
    return vu_fail(err, errlen, VU_E_ARG, "a broken question");
}

/* ---- other programs */
/* the copy `id`, when its file lies in a folder of this service and who asks has the rights on it. out: what is said of it */
static int wap_link_state(Wap *a, const char *text, const char *id, uint32_t need, WJBuf *out, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0}; WJDoc d; vu_s(&q, "{\"do\":\"state\",\"id\":"); wj_quote((const uint8_t *)id, strlen(id), 0, &q); vu_s(&q, "}");
    int rc = vcol_link((const char *)q.p, q.n, out, err, errlen); free(q.p); if (rc) return rc;
    wj_init(&d); const int64_t x = wj_parse(&d, out->p, out->n), f = x < 0 ? -1 : ov_get(&d, x, "from"), s = f < 0 ? -1 : ov_get(&d, f, "file"); const char *rel = NULL;
    char *file = s >= 0 && d.node[s].t == WJ_STR ? vu_dup((const char *)d.text + d.node[s].v.s.a, (size_t)d.node[s].v.s.b) : NULL, *path = NULL; wj_free(&d);
    const int k = file ? wap_inside(a, file, &rel) : -1;
    if (k < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such copy");
    else { for (char *p = file; *p; p++) if (*p == '\\') *p = '/'; rc = wap_view_file(a, text, (uint64_t)k, rel, need, 0, &path, err, errlen); }
    free(file); free(path);
    return rc ? rc : wap_view_say(a, NULL, 0, out, err, errlen);
}
static int wap_link_does(Wap *a, const char *text, PbIn r, WJBuf *out, char *err, size_t errlen) {
    uint64_t folder = 0, what = 0; char *rel = NULL, *place = NULL, *app = NULL, *name = NULL, *id = NULL, *path = NULL; int bad = 0, edit = 0, force = 0, rc = VU_OK; WJBuf q = {NULL, 0, 0}, l = {NULL, 0, 0};
    while (pb_next(&r)) {
        char **s = r.f == 3 ? &rel : r.f == 4 ? &place : r.f == 5 ? &app : r.f == 6 ? &name : r.f == 8 ? &id : NULL;
        if (s) { free(*s); bad |= !(*s = wap_text(&r)); } else if (r.f == 1 && !r.w) folder = r.v; else if (r.f == 2 && !r.w) what = r.v; else if (r.f == 7) edit = r.v != 0; else if (r.f == 9) force = r.v != 0;
    }
    const int in = place && *place;
    if (bad || r.bad || (what == WAPL_APPS && !name) || (what == WAPL_OPEN && (!rel || !app)) || (what >= WAPL_STATE && !id)) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else switch (what) {
    case WAPL_APPS: vu_s(&q, "{\"do\":\"apps\",\"name\":"); wj_quote((const uint8_t *)name, strlen(name), 0, &q); vu_s(&q, "}"); rc = vcol_link((const char *)q.p, q.n, out, err, errlen); break;
    case WAPL_OPEN:
        if (!in && wap_of_vcol(wap_tail(rel))) { rc = vu_fail(err, errlen, VU_E_PERM, "%s: files of Vcol are not given to other programs", rel); break; }
        if ((rc = wap_view_file(a, text, folder, rel, RG_SELECT | (edit || !in ? RG_UPDATE : 0u), 0, &path, err, errlen))) break;      /* a file on the disk is opened where it is, so the program may change it */
        vu_s(&q, "{\"do\":\"open\",\"app\":"); wj_quote((const uint8_t *)app, strlen(app), 0, &q); if (name && *name) { vu_s(&q, ",\"name\":"); wj_quote((const uint8_t *)name, strlen(name), 0, &q); } if (edit) vu_s(&q, ",\"edit\":true"); vu_s(&q, ",");
        if (in) rc = vcol_view_place(path, place, &q, err, errlen); else { vu_s(&q, "\"path\":"); wj_quote((const uint8_t *)path, strlen(path), 0, &q); }
        vu_s(&q, "}");
        if (!rc && !(rc = vcol_link((const char *)q.p, q.n, out, err, errlen))) rc = wap_view_say(a, NULL, 0, out, err, errlen);
        break;
    case WAPL_LIST: {                                                 /* only copies of files that the page could open, too */
        WJDoc d; char e[600]; int some = 0; if ((rc = vcol_link("{\"do\":\"list\"}", 13, &l, err, errlen))) break;
        wj_init(&d); const int64_t x = wj_parse(&d, l.p, l.n); vu_s(out, "[");
        if (x >= 0 && d.node[x].t == WJ_ARR) { uint64_t at = (uint64_t)x + 1; for (uint64_t k = 0; k < d.node[x].n; k++, at = wj_next(&d, at)) {
            const int64_t i = ov_get(&d, (int64_t)at, "id"); if (i < 0 || d.node[i].t != WJ_STR) continue;
            char *one = vu_dup((const char *)d.text + d.node[i].v.s.a, (size_t)d.node[i].v.s.b); WJBuf s = {NULL, 0, 0};
            if (!wap_link_state(a, text, one, RG_SELECT, &s, e, sizeof e)) { if (some++) vu_s(out, ","); wjb_put(out, s.p, s.n); }
            free(s.p); free(one);
        } }
        vu_s(out, "]"); wj_free(&d); break;
    }
    case WAPL_STATE: rc = wap_link_state(a, text, id, RG_SELECT, out, err, errlen); break;
    case WAPL_TAKE: case WAPL_CLOSE:
        if ((rc = wap_link_state(a, text, id, RG_SELECT | (what == WAPL_TAKE ? RG_UPDATE : 0u), &l, err, errlen))) break;
        vu_f(&q, "{\"do\":\"%s\",\"id\":", what == WAPL_TAKE ? "take" : "close"); wj_quote((const uint8_t *)id, strlen(id), 0, &q); if (force) vu_s(&q, what == WAPL_TAKE ? ",\"anyway\":true" : ",\"drop\":true"); vu_s(&q, "}");
        if (!(rc = vcol_link((const char *)q.p, q.n, out, err, errlen))) rc = wap_view_say(a, NULL, 0, out, err, errlen);
        break;
    default: rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    }
    free(q.p); free(l.p); free(rel); free(place); free(app); free(name); free(id); free(path); return rc;
}

#include "outside.c"
#include "search.c"
#include "use/use.c"

/* ---- the threads */
static int wap_looks_read(PbIn r, WapLooks *q) {
    int bad = 0; memset(q, 0, sizeof *q);
    while (pb_next(&r)) {
        char **s = r.f == 4 ? &q->rel : r.f == 5 ? &q->place : r.f == 6 ? &q->kind : r.f == 9 ? &q->as : r.f == 10 ? &q->password : r.f == 11 ? &q->json : r.f == 12 ? &q->copy : NULL;
        if (s) { wap_wipe(*s); bad |= !(*s = wap_text(&r)); } else if (r.f == 1 && !r.w) q->view = r.v; else if (r.f == 2 && !r.w) q->what = r.v; else if (r.f == 3 && !r.w) q->folder = r.v; else if (r.f == 7) q->change = r.v != 0; else if (r.f == 8) q->make = r.v != 0;
    }
    return bad || r.bad;
}
static void *wap_side_run(void *own) {
    WapSide *s = (WapSide *)own; WapViews *w = s->c->views; WJBuf o = {NULL, 0, 0};
    pthread_mutex_lock(&s->mu);
    for (;;) {
        WapAsked *j = s->first;
        if (!j) { if (s->quit) break; pthread_cond_wait(&s->some, &s->mu); continue; }
        if (s->quit) {                                                /* the page has gone. What it wanted to have saved is saved, with the changes that were asked for before; the rest nobody waits for */
            int more = 0; for (const WapAsked *k = j; k; k = k->next) more |= k->save && !k->off;
            if (!more) j->off = 1;
        }
        if (!(s->first = j->next)) s->last = NULL;
        s->n--; const int off = j->off; s->busy = 1; s->now = j->id; if (!s->quit) __atomic_store_n(&s->stop, 0, __ATOMIC_RELEASE); pthread_mutex_unlock(&s->mu);
        WJBuf out = {NULL, 0, 0}; char err[1200] = "stopped"; int rc = VU_E_OTHER; int64_t value = 0;
        if (off) {}
        else if (s->link == 6 || s->link == 7) rc = wu_run(s->c, j, &s->stop, &value, &out, err, sizeof err);
        else if (s->link == 5) rc = waps_does(s->c->a, j, &out, err, sizeof err);
        else if (s->link >= 2)      /* 8: compilers */ rc = wapx_run(s->c, j, &s->stop, &value, &out, err, sizeof err);
        else if (s->link) rc = wap_link_does(s->c->a, j->text, pb_in(j->p, j->n), &out, err, sizeof err);
        else { WapLooks q; rc = wap_looks_read(pb_in(j->p, j->n), &q) ? vu_fail(err, sizeof err, VU_E_ARG, "a broken question") : wap_view_does(w, s->c->a, j->text, &q, &out, err, sizeof err); wap_looks_free(&q); }
        if (rc) wap_fail(s->c, &o, j->id, rc, err); else wap_done(s->c, &o, j->id, value, &out);
        free(out.p); wap_asked_free(j);
        pthread_mutex_lock(&s->mu); s->busy = 0; s->now = 0;
    }
    pthread_mutex_unlock(&s->mu);
    if (!s->link) for (int k = 0; k < WAP_VIEWS; k++) if (w->v[k].v) wap_view_shut(&w->v[k]);      /* what was not saved goes with the page */
    x_done(); free(o.p); return NULL;
}
static int wap_side_saves(PbIn r) {                                   /* does this View write a file? */
    uint64_t what = 0; const uint8_t *p = NULL; uint64_t n = 0; int yes = 0;
    while (pb_next(&r)) { if (r.f == 2 && !r.w) what = r.v; else if (r.f == 11 && r.w == 2) { p = r.s; n = r.v; } }
    if (what == WAPV_ASK && p) { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, p, n); yes = x >= 0 && d.node[x].t == WJ_OBJ && ov_is(&d, ov_get(&d, x, "do"), "save"); wj_free(&d); }
    return yes;
}
static void wap_views(WapConn *c) {                                   /* only the thread of the connection comes here */
    if (!c->views) {
        c->views = (WapViews *)edit_xcalloc(sizeof *c->views); pthread_mutex_init(&c->views->cmu, NULL); c->views->state = wu_state_new();
        for (int k = 0; k < WAP_SIDES; k++) { WapSide *s = &c->views->side[k]; s->c = c; s->link = k; pthread_mutex_init(&s->mu, NULL); pthread_cond_init(&s->some, NULL); }
    }
}
/* kind 33 to 35; the thread of the connection only hands them on */
static int wap_view(WapConn *c, uint64_t id, uint32_t kind, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    if (c->l) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "only files on the computer of this service are opened this way");
    if (kind == 37) { if (c->a->o->users && !c->now.manage) return vu_fail(err, errlen, VU_E_PERM, "a terminal works as the account of this service: only who may manage the users opens one"); wap_views(c); return wtm_ask(c, c->views->term, id, pb_in(p, n), err, errlen); }
    if (kind != 33 && kind != 36 && kind != 38 && !(kind == 35 && wapx_what(pb_in(p, n)) >= WAPX_GIT) && c->a->o->users && !c->now.manage) return vu_fail(err, errlen, VU_E_PERM, "other programs run as the account of this service: only who may manage the users starts them");
    wap_views(c);
    WapSide *s = &c->views->side[kind == 36 ? wu_long(pb_in(p, n)) ? 7 : 6 : kind == 38 ? 5 : kind == 35 ? wapx_side(pb_in(p, n)) : kind == 34]; const char *text = wap_text_of(c); int rc = VU_OK;
    WapAsked *j = (WapAsked *)edit_xcalloc(sizeof *j); j->id = id; j->n = n; j->p = (uint8_t *)edit_xmalloc((size_t)n + 1); if (n) memcpy(j->p, p, (size_t)n); j->text = wdr_text(c, text); if (c->a->o->users) { j->user = c->user; j->manage = c->now.manage; j->name = vu_dup(c->now.name, strlen(c->now.name)); } j->save = kind == 34 || (kind == 33 && wap_side_saves(pb_in(p, n)));
    pthread_mutex_lock(&s->mu);
    if (s->n >= WAP_JOBS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many questions wait already");
    else if (!s->on && pthread_create(&s->t, NULL, wap_side_run, s)) rc = vu_fail(err, errlen, VU_E_FULL, "no more threads");
    else { s->on = 1; if (s->last) s->last->next = j; else s->first = j; s->last = j; s->n++; pthread_cond_signal(&s->some); }
    pthread_mutex_unlock(&s->mu);
    if (rc) wap_asked_free(j);
    return rc;
}
static void wap_view_cancel(WapConn *c, uint64_t id) {                /* LibreOffice and ffmpeg are ended; what else has begun ends by itself: the long questions go in steps */
    for (int k = 0; k < WAP_SIDES && c->views && id; k++) { WapSide *s = &c->views->side[k]; pthread_mutex_lock(&s->mu); for (WapAsked *j = s->first; j; j = j->next) if (j->id == id) j->off = 1; if (s->link >= 2 && s->now == id) __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE); pthread_mutex_unlock(&s->mu); }
}
static int wap_view_busy(WapConn *c) {
    int yes = 0; for (int k = 0; k < WAP_SIDES && c->views; k++) { WapSide *s = &c->views->side[k]; pthread_mutex_lock(&s->mu); yes |= s->n || s->busy; pthread_mutex_unlock(&s->mu); } return yes;
}
static void wap_view_end(WapConn *c) {
    if (!c->views) return;
    wtm_end(c->views->term);
    for (int k = 0; k < WAP_SIDES; k++) { WapSide *s = &c->views->side[k]; pthread_mutex_lock(&s->mu); s->quit = 1; __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE); pthread_cond_signal(&s->some); pthread_mutex_unlock(&s->mu); }
    for (int k = 0; k < WAP_SIDES; k++) { WapSide *s = &c->views->side[k]; if (s->on) pthread_join(s->t, NULL); pthread_cond_destroy(&s->some); pthread_mutex_destroy(&s->mu); }
    wap_copies_end(c->views); pthread_mutex_destroy(&c->views->cmu); wu_state_free(c->views->state); free(c->views); c->views = NULL;
}
