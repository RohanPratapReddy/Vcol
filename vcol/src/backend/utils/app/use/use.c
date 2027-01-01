/* use.c: part of view.c. Use (36): what the pages of the five uses ask besides tables: archives, file systems, versions, pages, settings, packages. See app.proto.
 *
 * `ask` is the JSON of the engine (porting/tools/.., utils/dataset, utils/blocks ..) without any name of a file on the disk: those are said with folder and path, and with to_folder and to_path for a second
 * file. A whole path, a number of something open, or who asks is refused in it and put in here. The rights are looked at for every question.
 *
 *   use.c      one question, and what all of them need         files.c    file: bytes, copies, what lies inside
 *   arc.c      archives                                        disk.c     file systems
 *   older.c    versions                                        pages.c    tables, pages and sheets of a dataset
 *   flow.c     rows from and to other files                doubt.c    what may be wrong in a table
 *   tool.c     seals, keys, sets of files, folders as one table, trees, live copies and more: what the languages have as tasks
 *   bring.c    files from the computer of the person, and dumps
 *   part.c     a smaller file with some pages, pages of another file
 *   places.c   what the hub knows about all files              term.c     Term (37): vcol tui in a terminal of its own */
typedef struct {
    WapConn *c; Wap *a; uint64_t id; const char *text, *name; int64_t user; const volatile int *stop;
    char *of, *rel, *to, *json, *what; uint64_t folder, to_folder; const uint8_t *data; uint64_t ndata; WJDoc d; int64_t x;
    int has_data, bytes; uint64_t last, done, total; struct WuState *state; int manage; WJBuf o; char *err; size_t errlen;      /* bytes: the answer is no JSON */
} WuAsk;
#define WU_ERR(q) (q)->err, (q)->errlen
#define WU_CHANGE (RG_SELECT | RG_INSERT | RG_UPDATE | RG_DELETE)

/* ---- the words of a question */
static char *wu_text(const WuAsk *q, const char *key) { return vj_dup(&q->d, ov_get(&q->d, q->x, key)); }
static int64_t wu_int(const WuAsk *q, const char *key, int64_t none) { return vj_int(&q->d, q->x, key, none); }
static int wu_yes(const WuAsk *q, const char *key) { return wap_flag(&q->d, q->x, key); }
static int wu_has(const WuAsk *q, const char *key) { return ov_get(&q->d, q->x, key) >= 0; }
static int wu_is(const WuAsk *q, const char *what) { return !strcmp(q->what, what); }
static int wu_in(const char *list, const char *word) {                /* " a b c " */
    const size_t n = strlen(word); for (const char *p = list; n && (p = strstr(p, word)); p += n) if (p > list && p[-1] == ' ' && p[n] == ' ') return 1; return 0;
}
static int wu_left(const WuAsk *q) { return v9_told(q->stop) ? vu_fail(WU_ERR(q), VU_E_OTHER, "stopped") : VU_OK; }
static int wu_unknown(const WuAsk *q) { return vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "%s: there is no such question about it", q->what); }
static void wu_q(WJBuf *w, const char *key, const char *s) { vu_f(w, "%s\"%s\":", w->n && w->p[w->n - 1] != '{' && w->p[w->n - 1] != '[' ? "," : "", key); if (s) wj_quote((const uint8_t *)s, strlen(s), 0, w); else vu_s(w, "null"); }
static void wu_n(WJBuf *w, const char *key, uint64_t v) { vu_f(w, "%s\"%s\":%llu", w->n && w->p[w->n - 1] != '{' && w->p[w->n - 1] != '[' ? "," : "", key, VU_U(v)); }
static void wu_i(WJBuf *w, const char *key, int64_t v) { vu_f(w, "%s\"%s\":%lld", w->n && w->p[w->n - 1] != '{' && w->p[w->n - 1] != '[' ? "," : "", key, (long long)v); }
static void wu_b(WJBuf *w, const char *key, int yes) { vu_f(w, "%s\"%s\":%s", w->n && w->p[w->n - 1] != '{' && w->p[w->n - 1] != '[' ? "," : "", key, yes ? "true" : "false"); }
/* the question for the engine, without its last brace. drop: words that are for the service; refuse: words that only it may say */
static int wu_words(const WuAsk *q, WJBuf *w, const char *drop, const char *refuse) {
    vu_s(w, "{"); uint64_t at = (uint64_t)q->x + 1; char seen[512] = " ";
    for (uint64_t e = wj_next(&q->d, (uint64_t)q->x); at < e;) {
        const uint64_t v = wj_next(&q->d, at); char *key = vj_dup(&q->d, (int64_t)at); int rc = VU_OK; const size_t n = key ? strlen(key) : 0, m = strlen(seen);
        if (!key || !n || strchr(key, ' ') || n > 40 || m + n + 2 > sizeof seen) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a broken question");
        else if (wu_in(seen, key)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "'%s' is there twice", key);      /* readers of JSON differ in which of two counts */
        else if (wu_in(refuse, key)) rc = vu_fail(WU_ERR(q), VU_E_PERM, "'%s' is not said by a page: files are named with folder and path", key);
        else { memcpy(seen + m, key, n); memcpy(seen + m + n, " ", 2); if (!wu_in(drop, key)) { if (w->p[w->n - 1] != '{') vu_s(w, ","); wj_dump(&q->d, at, 0, w); vu_s(w, ":"); wj_dump(&q->d, v, 0, w); } }
        free(key); if (rc) return rc;
        at = wj_next(&q->d, v);
    }
    return VU_OK;
}

/* ---- files on the disk */
enum { WU_THERE, WU_NEW, WU_OVER, WU_ANY, WU_KEY, WU_KEY_NEW, WU_DIR, WU_DIR_NEW, WU_DIR_SOME, WU_DIR_WAY };               /* a file that is there; a new one; also in the place of one that is no Vcol file; one that the engine looks for itself; a file with keys, a new one: they are never shown; a folder, one that need not be there: the rights are those on all of it; both again where a right on something in it is enough, because each file is looked at, or the folder is only on the way */
static int wu_file(const WuAsk *q, uint64_t folder, const char *rel, uint32_t need, int how, char **path) {
    V9Stat st; uint32_t whole = 0; int rc; *path = NULL; const int dir = how >= WU_DIR;
    if (folder >= WAP_FAR) return vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "files on servers are not opened this way: get the file first");
    const char *root = wap_root_of(q->a, folder, rel); if (!root || (!dir && (!rel || !*rel))) return vu_fail(WU_ERR(q), VU_E_ARG, "which file?");
    if (!rel) rel = "";
    if ((rc = wap_below(folder, root, rel, 1, path, WU_ERR(q)))) return rc;
    if (((need & ~(uint32_t)RG_SELECT) || how == WU_NEW || how == WU_OVER || how == WU_KEY_NEW || how == WU_DIR_NEW) && (rc = wap_pc_change(q->a, folder, *path, WU_ERR(q)))) { free(*path); *path = NULL; return rc; }
    const int is = !v9_stat(*path, &st);
    if ((*rel && !wap_viewable(wap_tail(rel)) && !((how == WU_KEY || how == WU_KEY_NEW) && wap_ends(rel, ".key"))) || strstr(rel, ".take-")) rc = vu_fail(WU_ERR(q), VU_E_PERM, "this file is not shown here");
    else if (is && (dir ? !V9_ISDIR(st.st_mode) : !V9_ISREG(st.st_mode))) rc = vu_fail(WU_ERR(q), VU_E_ARG, dir ? "%s: this is no folder" : "%s: this is no file", rel);
    else if (!is && (how == WU_THERE || how == WU_KEY || how == WU_DIR || how == WU_DIR_SOME)) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "%s is not there", rel);
    else if (is && (how == WU_NEW || how == WU_KEY_NEW || (how == WU_OVER && (wap_of_vcol(wap_tail(rel)) || vu_is_vcol(*path) == 1)))) rc = vu_fail(WU_ERR(q), VU_E_EXISTS, "%s is there already", rel);
    else if (q->text) {
        if (is && how == WU_OVER) need |= RG_DROP;
        const uint32_t any = rg_text_on(q->text, *path, dir, &whole); if (how >= WU_DIR_SOME) whole = any;
        if ((whole & need) != need) rc = vu_fail(WU_ERR(q), VU_E_PERM, "this user has no right for that on %s as a whole", *rel ? rel : "the folder");
    }
    if (!rc && is && !dir && q->a->o->users) rc = vuc_guard(q->a->o->users, *path, 0, WU_ERR(q));
    if (rc) { free(*path); *path = NULL; }
    return rc;
}
static int wu_own(const WuAsk *q, uint32_t need, int how, char **path) { return wu_file(q, q->folder, q->rel, need, how, path); }
/* a file, or one that was deleted while its versions stand there: they are still shown, and bring it back. The rights are those on its name */
static int wu_kept(const WuAsk *q, uint32_t need, char **path) {
    int rc = wu_own(q, need, WU_THERE, path); if (rc != VU_E_NOTFOUND) return rc;
    char e[300], *p = NULL; WuAsk w = *q; w.err = e; w.errlen = sizeof e; if (wu_file(&w, q->folder, q->rel, need, WU_ANY, &p)) return rc;
    if (!vvr_kept(p) && !vvr_is(p)) { free(p); return rc; }
    *path = p; *q->err = 0; return VU_OK;
}
static int wu_other(const WuAsk *q, uint32_t need, int how, char **path) { if (!q->to) { *path = NULL; return vu_fail(WU_ERR(q), VU_E_ARG, "which other file?"); } return wu_file(q, q->to_folder, q->to, need, how, path); }
static int wu_target(const WuAsk *q, char **path) { return wu_other(q, RG_CREATE, wu_yes(q, "replace") ? WU_OVER : WU_NEW, path); }
/* what this file is: hdr_use, and a file system is 7. 0: no Vcol file; closed: encrypted as a whole */
enum { WU_DATASET = 1, WU_DATABASE, WU_VERSION, WU_FS0, WU_ARCHIVE, WU_PACKAGE, WU_FS };
static int wu_kind(const char *path, int *closed) {
    uint8_t use = 0; int locked = 0; char e[300]; if (closed) *closed = 0;
    if (vu_is_vcol(path) != 1 || ns_use(path, &use, &locked, e, sizeof e)) return 0;
    if (closed) *closed = locked;
    return !locked && use == WU_DATABASE && ns_is_fs(path, use) ? WU_FS : use == WU_FS0 ? WU_FS : use;
}
static const char *wu_word(int kind) { static const char *const w[] = {"other", "dataset", "database", "dataset", "fs", "archive", "other", "fs"}; return w[kind]; }
/* whole paths of the folders of this service in an answer become names below them. For answers of the engine that say where something was written */
static void wu_mute(const WuAsk *q, WJBuf *t) {
    const Wap *a = q->a;
    for (uint32_t k = 0; k < a->nfolder + 3; k++) {
        const uint64_t pc = k == a->nfolder + 1 ? q->folder : k == a->nfolder + 2 ? q->to_folder : 0; const char *root = k < a->nfolder ? a->folder[k].root : k == a->nfolder ? a->drop : wap_is_pc(pc) ? wap_root_of(a, pc, "") : NULL; if (!root) continue;
        WJBuf r = {NULL, 0, 0}, o = {NULL, 0, 0}; wj_quote((const uint8_t *)root, strlen(root), 0, &r); const int top = r.n == 2;      /* "/": only at the beginning of a text */
        const uint8_t *s = r.p + !top; const uint64_t n = top ? 1 : r.n - 2; uint64_t had = 0;
        for (uint64_t at = 0; at + n < t->n;) {
            if (t->p[at] != s[0] || memcmp(t->p + at, s, (size_t)n) || (t->p[at + n] != '/' && t->p[at + n] != '\\') || (top && at && t->p[at - 1] != ':' && t->p[at - 1] != ',' && t->p[at - 1] != '[')) { at++; continue; }
            if (top) { at++; wjb_put(&o, t->p + had, at - had); had = ++at; continue; }
            wjb_put(&o, t->p + had, at - had); at += n + 1; if (t->p[at - 1] == '\\' && t->p[at] == '\\') at++;
            had = at;
        }
        if (had) { wjb_put(&o, t->p + had, t->n - had); free(t->p); *t = o; } else free(o.p);
        free(r.p);
    }
}
/* a new file, which appears under its name when it is whole */
static int wu_store(const WuAsk *q, const char *path, const uint8_t *p, uint64_t n) {
    VuStage g; int rc = vu_stage_open(path, &g, WU_ERR(q)); if (rc) return rc;
    FILE *f = v9_fopen(g.tmp, "wb"); int bad = !f; if (f) { bad = n && fwrite(p, 1, (size_t)n, f) != n; bad |= fclose(f) != 0; }
    if (bad) { rc = vu_fail(WU_ERR(q), VU_E_IO, "%s could not be written: %s", v9_base(path), strerror(errno)); vu_stage_abort(&g); return rc; }
    return vu_stage_commit(&g, wu_yes(q, "replace") ? VU_REPLACE : VU_CREATE, NULL, WU_ERR(q));
}
static int wu_load(const WuAsk *q, const char *path, uint64_t most, WJBuf *out) {
    V9Stat st; const int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY); int rc = VU_OK;
    if (fd < 0 || v9_fstat(fd, &st)) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be read", v9_base(path));
    else if ((uint64_t)st.st_size > most) rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "%s has %llu MB; at most %llu MB go this way", v9_base(path), VU_U((uint64_t)st.st_size >> 20), VU_U(most >> 20));
    else for (uint64_t at = 0, size = (uint64_t)st.st_size; at < size && !rc;) {
        uint8_t b[1 << 16]; const uint64_t n = size - at < sizeof b ? size - at : sizeof b;
        if (read_full(fd, b, n, at) != (int64_t)n) rc = vu_fail(WU_ERR(q), VU_E_IO, "%s cannot be read", v9_base(path)); else wjb_put(out, b, n);
        at += n;
    }
    if (fd >= 0) v9_close_fd(fd);
    return rc;
}

/* the same question with something else in it: with no buffer of its own, and quiet */
static WuAsk wu_twin(const WuAsk *q) { WuAsk w = *q; memset(&w.o, 0, sizeof w.o); w.last = UINT64_MAX; return w; }
/* ---- how far it is */
static void wu_tell(void *ctx, uint64_t done, uint64_t total) {
    WuAsk *q = (WuAsk *)ctx; const uint64_t now = sys_mono_ms(); if (q->last == UINT64_MAX || now - q->last < 200 || (done == q->done && total == q->total)) return;
    q->last = now; q->done = done; q->total = total; wap_new(&q->o, q->id); const uint64_t at = pb_open(&q->o, 20); pb_str(&q->o, 1, "work"); if (done) pb_num(&q->o, 2, done); if (total) pb_num(&q->o, 3, total); pb_shut(&q->o, at); (void)wap_out(q->c, &q->o, 0);
}
static int wu_go(void *who, uint64_t done, uint64_t all) { wu_tell(who, done, all); return v9_told(((WuAsk *)who)->stop); }      /* VacGo */

static int wu_stop(void *who, uint64_t done, uint64_t all) { (void)done; (void)all; return v9_told(((WuAsk *)who)->stop); }
static void wu_see(void *who, const char *step, uint64_t done, uint64_t all) { (void)step; wu_tell(who, done, all); }      /* the steps that v9_part counts */

/* ---- something that lies inside: "@7:img/a.png" of version 7, or "img/a.png" as it is now. *host: the file to look into, *in: the rest of the name, which points into `inside` */
typedef struct { char *path; int temporary; Vvr *v; } WuOld;
static void wu_old_end(WuOld *o) { if (o->temporary && o->path) v9_unlink(o->path); free(o->path); if (o->v) vvr_close(o->v); memset(o, 0, sizeof *o); }
static int wu_old(const WuAsk *q, const char *path, uint64_t version, WuOld *o) {      /* a version as a file. 0: the file itself */
    char t[24]; memset(o, 0, sizeof *o); if (!version) { o->path = vu_dup(path, strlen(path)); return VU_OK; }
    int rc = vvr_open(path, &o->v, WU_ERR(q)); if (rc) return rc;
    snprintf(t, sizeof t, "%llu", VU_U(version)); if ((rc = vvr_path(o->v, t, &o->path, &o->temporary, WU_ERR(q)))) wu_old_end(o);
    return rc;
}
static int wu_split(const WuAsk *q, const char *inside, uint64_t *version, const char **in) {
    *version = 0; *in = inside; if (!inside || !*inside) return vu_fail(WU_ERR(q), VU_E_ARG, "what in it?");
    if (*inside != '@') return VU_OK;
    char *e = NULL; const unsigned long long v = strtoull(inside + 1, &e, 10); if (!v || e == inside + 1 || *e != ':') return VU_OK;      /* a file may begin with @ */
    *version = v; *in = e + 1; return VU_OK;
}

#include "files.c"
#include "arc.c"
#include "disk.c"
#include "older.c"
#include "pages.c"
#include "flow.c"
#include "doubt.c"
#include "part.c"
#include "places.c"
#include "bring.c"
#include "tool.c"
#include "pc.c"
#include "term.c"

/* ---- settings, packages, rights of a file: the engine does it all */
static int wu_config(WuAsk *q, WJBuf *out) {
    WJBuf w = {NULL, 0, 0}; char *path = NULL, *other = NULL; const int change = !wu_in(" list check out ", q->what); int rc = wu_own(q, change ? WU_CHANGE : RG_SELECT, WU_THERE, &path);
    if (!rc && !wu_in(" list check out take drop tidy aside move ", q->what)) rc = wu_unknown(q);
    if (!rc && wu_is(q, "out")) {
        char *name = wu_text(q, "name"); if (name && wap_ends(name, ".fvcol") && q->a->o->users && !q->manage) rc = vu_fail(WU_ERR(q), VU_E_PERM, "what is said about a file system can be about files that are not for you to see: ask for 'descriptions'");
        free(name); if (!rc) rc = wu_target(q, &other);
    }
    if (!rc && wu_in(" aside move ", q->what)) {                      /* another name for it: that of other data in the same folder, or one that belongs to none */
        char *name = wu_text(q, "name"), *of = wu_text(q, "of"), *as = NULL; WJBuf x = {NULL, 0, 0}; const char *end = NULL;
        static const char *const ends[] = {".vcol.hist", ".vcol.sig", ".vcol.log", ".vcol.db", ".ptn.lku", ".ver.lku", ".dvcol", ".avcol", ".vvcol", ".fvcol", ".qvcol"};
        for (size_t k = 0; name && k < sizeof ends / sizeof *ends && !end; k++) if (wap_ends(name, ends[k])) end = ends[k];
        if (!end || strchr(name, '/') || strchr(name, '\\')) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which one?");
        else if (wu_is(q, "move") && (!of || strchr(of, '/') || strchr(of, '\\') || !wap_ends(of, ".vcol"))) rc = vu_fail(WU_ERR(q), VU_E_ARG, "to which data?");
        if (!rc) {
            char *z; if (wu_is(q, "move")) z = vu_dup(of, strlen(of) - 5); else { z = (char *)edit_xmalloc(strlen(name) + 40); sprintf(z, "%.*s-aside-%lld", (int)(strlen(name) - strlen(end)), name, (long long)time(NULL)); }
            as = vu_join(z, end); free(z);
            vu_s(&w, "{\"do\":\"rename\""); wu_q(&w, "name", name); wu_q(&w, "to", as); vu_s(&w, "}"); rc = vcol_config(path, (const char *)w.p, w.n, &x, WU_ERR(q));
        }
        if (!rc) { vu_s(out, "{"); wu_q(out, "name", as); vu_s(out, "}"); }
        free(name); free(of); free(as); free(x.p);
    } else if (!rc && !(rc = wu_words(q, &w, " replace ", " path to where "))) {
        if (other) wu_q(&w, "to", other);
        if (wu_yes(q, "replace") && wu_is(q, "take")) wu_b(&w, "replace", 1);
        vu_s(&w, "}"); rc = vcol_config(path, (const char *)w.p, w.n, out, WU_ERR(q)); if (!rc) wu_mute(q, out);
    }
    free(w.p); free(path); free(other); return rc;
}
static int wu_package(WuAsk *q, WJBuf *out) {
    WJBuf w = {NULL, 0, 0}; char *path = NULL, *other = NULL; const int pack = wu_is(q, "pack"), dir = wu_is(q, "unpack"); int rc;
    if (!wu_in(" pack list check unpack join ", q->what)) return wu_unknown(q);
    V9Stat st; char *root = NULL; int folder = 0;                     /* what is packed may be a folder */
    if (pack && wap_root_of(q->a, q->folder, q->rel) && !wap_below(q->folder, wap_root_of(q->a, q->folder, q->rel), q->rel, 1, &root, WU_ERR(q))) folder = !v9_stat(root, &st) && V9_ISDIR(st.st_mode);
    free(root); *q->err = 0; rc = wu_own(q, pack ? RG_ALL : RG_SELECT, folder ? WU_DIR : WU_THERE, &path);
    if (!rc && (pack || wu_is(q, "join"))) rc = wu_target(q, &other); else if (!rc && dir) rc = wu_other(q, RG_CREATE, WU_DIR_NEW, &other);
    if (!rc && !(rc = wu_words(q, &w, " replace ", " path what to log "))) {
        if (pack) { vu_s(&w, ",\"what\":["); wj_quote((const uint8_t *)path, strlen(path), 0, &w); vu_s(&w, "]"); } else wu_q(&w, "path", path);
        if (other) wu_q(&w, "to", other);
        vu_s(&w, "}"); if (!(rc = vcol_package((const char *)w.p, w.n, out, WU_ERR(q)))) wu_mute(q, out);
    }
    free(w.p); free(path); free(other); return rc;
}
static int wu_perms(WuAsk *q, WJBuf *out) {
    WJBuf w = {NULL, 0, 0}; char *path = NULL; int rc = wu_in(" get set ", q->what) ? wu_own(q, wu_is(q, "set") ? RG_ALL : RG_SELECT, WU_THERE, &path) : wu_unknown(q);
    if (!rc && !(rc = wu_words(q, &w, " ", " path "))) { wu_q(&w, "path", path); vu_s(&w, "}"); rc = vcol_port_perms((const char *)w.p, w.n, out, WU_ERR(q)); }
    free(w.p); free(path); return rc;
}

/* ---- one question */
static int wu_read(PbIn r, WuAsk *q) {
    int bad = 0;
    while (pb_next(&r)) {
        char **s = r.f == 1 ? &q->of : r.f == 3 ? &q->rel : r.f == 4 ? &q->json : r.f == 6 ? &q->to : NULL;
        if (s) { free(*s); bad |= !(*s = wap_text(&r)); } else if (r.f == 2 && !r.w) q->folder = r.v; else if (r.f == 5 && !r.w) q->to_folder = r.v; else if (r.f == 7 && r.w == 2) { q->data = r.v ? r.s : (const uint8_t *)""; q->ndata = r.v; q->has_data = 1; }
    }
    if (!q->rel) q->rel = vu_dup("", 0);
    return bad || r.bad || !q->of || !q->json;
}
/* which questions take long: they have a thread of their own, so that nobody who only looks waits for them */
static int wu_long(PbIn r) {
    static const char *const many = " check tidy test clean repack pack unpack join alike verify rebuild purge squash complete export import copy part out mend merge revert finish bring bring_table bring_files count proof take check_table cell_out cell_put database commit init below find fetch hold let drop ";
    int yes = 0; char *of = NULL;
    while (pb_next(&r)) if (r.f == 1 && r.w == 2) { free(of); of = wap_text(&r); } else if (r.f == 4 && r.w == 2) { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, r.s, r.v); char *w = x >= 0 && d.node[x].t == WJ_OBJ ? vj_dup(&d, ov_get(&d, x, "do")) : NULL; const WuTool *t = of && w && wt_of(of, NULL) ? wt_of(of, w) : NULL; yes = of && wt_of(of, NULL) ? t && (t->flags & WT_LONG) : w && ((of && !strcmp(of, "pc") && strcmp(w, "may")) || wu_in(many, w) || ((!strcmp(w, "from") || !strcmp(w, "keep")) && of && strcmp(of, "file"))); free(w); wj_free(&d); }
    free(of); return yes;
}
static int wu_run(WapConn *c, const WapAsked *j, const volatile int *stop, int64_t *value, WJBuf *out, char *err, size_t errlen) {
    static const struct { const char *of; int (*does)(WuAsk *q, WJBuf *out); } does[] = {
        {"file", wu_files}, {"settings", wu_settings}, {"archive", wu_arc}, {"fs", wu_disk}, {"versions", wu_older}, {"pages", wu_pages}, {"blocks", wu_blocks}, {"places", wu_places}, {"config", wu_config}, {"package", wu_package}, {"perms", wu_perms}, {"drop", wu_drop}, {"database", wu_base}, {"pc", wu_pc}};
    WuAsk q; memset(&q, 0, sizeof q); q.c = c; q.a = c->a; q.id = j->id; q.text = j->text; q.user = j->user; q.name = j->name; q.state = c->views->state; q.manage = j->manage; q.stop = stop; q.err = err; q.errlen = errlen; *err = 0; wj_init(&q.d); q.x = -1;
    int rc = wu_read(pb_in(j->p, j->n), &q) ? vu_fail(err, errlen, VU_E_ARG, "a broken question") : VU_OK;
    if (!rc && ((q.x = wj_parse(&q.d, (const uint8_t *)q.json, strlen(q.json))) < 0 || q.d.node[q.x].t != WJ_OBJ || !(q.what = wu_text(&q, "do")) || strchr(q.what, ' '))) rc = vu_fail(err, errlen, VU_E_ARG, "ask has to be a JSON object with `do`");
    if (!rc) {
        size_t k = 0; while (k < sizeof does / sizeof *does && strcmp(does[k].of, q.of)) k++;
        V9Work w = {stop, wu_tell, &q}, *was = v9_work; v9_work = &w;
        const vcol_span span = vcol_trace_start_span(k < sizeof does / sizeof *does ? does[k].of : wt_of(q.of, NULL) ? "tool" : "unknown");      /* a name of ours, no text of a page */
        rc = k < sizeof does / sizeof *does ? does[k].does(&q, out) : wt_of(q.of, NULL) ? wu_tool(&q, out) : vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: this service knows no such use", q.of);
        vcol_trace_end_span(&span); v9_work = was; whb_lend(&q, NULL);
    }
    if (!rc && q.bytes) {
        const uint64_t all = out->n; uint64_t at = 0; *value = (int64_t)all;
        do {
            const uint64_t n = all - at < WAPX_MOST ? all - at : WAPX_MOST; wap_new(&q.o, j->id); const uint64_t z = pb_open(&q.o, 23); pb_num(&q.o, 2, all); if (n) pb_raw(&q.o, 3, out->p + at, n); pb_shut(&q.o, z);
            if (wap_out(c, &q.o, 0)) rc = vu_fail(err, errlen, VU_E_IO, "the connection broke");
            at += n;
        } while (at < all && !rc && !(rc = wu_left(&q)));
        out->n = 0;
    }
    if (rc > 0) rc = VU_E_OTHER;
    if (rc && !*err) vu_fail(err, errlen, rc, "it did not work");
    free(q.of); free(q.rel); free(q.to); free(q.json); free(q.what); wj_free(&q.d); free(q.o.p); return rc;
}
