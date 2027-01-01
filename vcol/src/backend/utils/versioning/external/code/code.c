/* code.c: see code.h. Part of vcol.c, through ../external.c, behind git/git.c, of which it uses a few helpers
 *
 * Whatever a build has written is taken for what somebody else has written: no link in the copy is ever followed, neither when files are laid out nor when results are fetched. */
#include "../../../archive/archive.h"
#ifndef _WIN32
#include <sys/file.h>
#endif
#define LGX_FILES_MOST 500000u                                        /* files of a folder, */
#define LGX_BYTES_MOST (16ull << 30)                                  /* and their bytes */
#define LGX_OLD_MS (sys_setting_num("versions.copiesDays", 30) * 86400000ll)                                  /* a copy that nobody used goes after so long */
#define LGX_FAR 2                                                     /* so many runs for others at the same time */
#include "kinds.c"
#include "config.c"

typedef struct { const char *path, *target; uint64_t id, size; int64_t time /* in the file system */, disk /* of the copy */; int kind /* 'f', 'x', 'l'; 0: not there yet */, room_kind; } LgxFile;
typedef struct { LgxFile *p; uint32_t n, room; } LgxFiles;
typedef struct { const char *path, *root; char number[40]; int state /* 0: not looked, 1: there, 2: not linked, 3: from the store */; } LgxHave;
struct Lgx {
    Vfs *v; LpOpt *q; W5Keep keep; const char *folder, *user; char *err; size_t errlen; int far, less, held, limited; uint64_t folder_id, limit_ms, start; LgxConf c; LgxHave t[LGX_TOOLS]; LgxFiles now, laid; const char **left; uint32_t nleft;
    char *home, *work, *src, *libs, *prog, id[33], tid[33]; XtnRoom room; W5Lock lock; int locked, slot; uint32_t temps;
};
#define LX_E char *const err = l->err; const size_t errlen = l->errlen; (void)err; (void)errlen
static const char *lgx_keep(Lgx *l, const char *s, size_t n) { return (const char *)edit_kept(&l->keep, vu_dup(s, n)); }
static const char *lgx_own(Lgx *l, char *s) { return (const char *)edit_kept(&l->keep, s); }
static const char *lgx_at(Lgx *l, const char *dir, const char *rel) { return *rel ? lgx_own(l, vu_path(dir, rel)) : dir; }
static const char *lgx_in_fs(Lgx *l, const char *rel) { char *a = strcmp(l->folder, "/") ? vu_join(l->folder, "/") : vu_dup("/", 1), *b = vu_join(a, rel); free(a); return lgx_own(l, b); }
static void lgx_hex(const uint8_t *h, int n, char *to) { for (int k = 0; k < n; k++) snprintf(to + 2 * k, 3, "%02x", h[k]); }
static void lgx_key(WJBuf *o, const char *key, const char *s) { vu_f(o, "%s\"%s\":", o->n && o->p[o->n - 1] != '{' ? "," : "", key); if (s) gt_quote(o, (const uint8_t *)s, strlen(s)); else vu_s(o, "null"); }
static int lgx_same(const void *a, const void *b) { return strcmp(((const LgxFile *)a)->path, ((const LgxFile *)b)->path); }
static LgxFile *lgx_file(const LgxFiles *f, const char *path) { LgxFile k; memset(&k, 0, sizeof k); k.path = path; return f->n ? (LgxFile *)bsearch(&k, f->p, f->n, sizeof k, lgx_same) : NULL; }
static void lgx_push(LgxFiles *f, const LgxFile *e) { if (f->n == f->room) { f->room = f->room ? f->room * 2 : 256; f->p = (LgxFile *)edit_xrealloc(f->p, f->room * sizeof *f->p); } f->p[f->n++] = *e; }

/* ================================================================ the folder in the file system */

typedef struct { Lgx *l; const char **sub; uint32_t nsub, rsub; const char *base; uint64_t bytes; int rc; } LgxWalk;
static void lgx_left(Lgx *l, const char *path) { if (l->nleft < 1000) LGX_ADD(l->left, l->nleft, path); }
static int lgx_stays(const char *rel, const char *to) { return vaf_stays(rel, to); }
static int lgx_walk_one(void *who, const VfsEntry *e) {
    LgxWalk *w = (LgxWalk *)who; Lgx *l = w->l; LX_E; char *name = vu_dup(e->name, e->name_len), *a = *w->base ? vu_join(w->base, "/") : vu_dup("", 0); const char *path = lgx_own(l, vu_join(a, name)); free(a);
    const int ok = e->unicode && strlen(name) == e->name_len && lgx_in(name) && !strpbrk(name, "\r\n\t"), hidden = !strcasecmp(name, ".git") || !strcasecmp(name, ".vgit"); free(name); if (hidden) return 0;
    if (!ok) { lgx_left(l, path); return 0; }
    if (e->kind == VFS_FOLDER) { LGX_ADD(w->sub, w->nsub, path); return 0; }
    LgxFile f; memset(&f, 0, sizeof f); f.path = path; f.id = e->id; f.size = e->size; f.time = e->mtime; f.kind = e->kind == VFS_LINK ? 'l' : vfs_perm_class(e->mode, e->perm, VFS_FILE, VFS_OWNER) & VFS_EXECUTE ? 'x' : 'f';
    if (e->kind == VFS_LINK) { char *t = vu_dup(e->target, e->target_len); f.target = lgx_own(l, t); if (strlen(t) != e->target_len || strpbrk(t, "\r\n\t") || !lgx_stays(path, t)) { lgx_left(l, path); return 0; } }      /* a link that leads out */
    if (l->now.n >= LGX_FILES_MOST || (w->bytes += e->size) > LGX_BYTES_MOST) { w->rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: more than %u files or %llu GB are not laid out", l->folder, LGX_FILES_MOST, VU_U(LGX_BYTES_MOST >> 30)); return 1; }
    lgx_push(&l->now, &f); return 0;
}
static int lgx_walk(Lgx *l) {
    LX_E; if (l->now.n) return VU_OK;
    LgxWalk w; memset(&w, 0, sizeof w); w.l = l; w.base = ""; int rc = vfs_list(l->v, l->folder, NULL, lgx_walk_one, &w, err, errlen); if (!rc) rc = w.rc;
    for (uint32_t k = 0; !rc && k < w.nsub; k++) { w.base = w.sub[k]; rc = vfs_list(l->v, lgx_in_fs(l, w.base), NULL, lgx_walk_one, &w, err, errlen); if (!rc) rc = w.rc; }
    free((void *)w.sub); if (!rc && l->now.n) qsort(l->now.p, l->now.n, sizeof *l->now.p, lgx_same);
    return rc;
}
static int lgx_get(Lgx *l, const char *rel, uint64_t most, WJBuf *o) {      /* a whole file of the folder, with a zero byte behind it */
    LX_E; const char *path = lgx_in_fs(l, rel); VfsEntry e; GT_TRY(vfs_stat(l->v, path, &e, err, errlen)); if (e.kind != VFS_FILE) return vu_fail(err, errlen, VU_E_DATA, "%s: this is no file", path);
    if (e.size > most) return vu_fail(err, errlen, VU_E_LIMIT, "%s: %llu bytes are more than fit here", path, VU_U(e.size));
    uint8_t *p = (uint8_t *)edit_xmalloc((size_t)e.size + 1); uint64_t got = 0; const int rc = vfs_read(l->v, path, 0, p, e.size, &got, err, errlen); if (!rc) { wjb_put(o, p, got); wjb_put(o, "", 1); o->n--; }
    free(p); return rc;
}
static int lgx_config(Lgx *l, int must) {                             /* must: it has to be there and without mistakes */
    LX_E; GT_TRY(lgx_walk(l)); if (!l->c.there) {
        const int y = lgx_file(&l->now, "code.yaml") != NULL, j = lgx_file(&l->now, "code.json") != NULL; if (y && j) return vu_fail(err, errlen, VU_E_ARG, "%s has a code.yaml and a code.json: only one can count", l->folder);
        if (y || j) { WJBuf b = {NULL, 0, 0}; const char *name = y ? "code.yaml" : "code.json"; GT_TRY(lgx_get(l, name, LGX_CONF_MOST, &b)); if (strlen((const char *)b.p) != b.n || !wj_utf8(b.p, b.n)) { free(b.p); return vu_fail(err, errlen, VU_E_DATA, "%s: this is no text", name); } lgx_conf_read(l, &l->c, name, (const char *)b.p, b.n); free(b.p); }
    }
    if (must > 1 && !l->c.there) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no code.yaml. 'languages' proposes one", l->folder);
    if (must && l->c.nwrong) return vu_fail(err, errlen, VU_E_ARG, "%s, line %u: %s%s", l->c.name, l->c.wrong[0].line, l->c.wrong[0].text, l->c.nwrong > 1 ? " (there are more: 'config' tells all)" : "");
    if (!l->c.there) { l->c.minutes = 10; l->c.memory = 4096; l->c.threads = 1024; }
    return VU_OK;
}

/* ================================================================ the programs */

/* the folder that a program needs beside itself: /opt/go for /opt/go/bin/go. Never the home folder or one above it. NULL: only its own */
static const char *lgx_root(Lgx *l, const char *path) {
    char *real = mde_real(path), *home = lgx_user_home() ? mde_real(lgx_user_home()) : NULL; const char *o = NULL; if (!real) { free(home); return NULL; }
    for (int up = 0; up < 2; up++) {
        const char *b = lgx_base(real); size_t n = (size_t)(b - real); while (n && (real[n - 1] == '/' || real[n - 1] == '\\')) n--; if (n < 2) break;
        real[n] = 0; if (home && !strncmp(home, real, n) && (!home[n] || home[n] == '/' || home[n] == '\\')) break;
        o = lgx_keep(l, real, n); if (strcmp(lgx_base(real), "bin")) break;
    }
    free(real); free(home); return o;
}
typedef struct { char path[600], number[40]; int64_t time, size; } LgxKnown;
static LgxKnown lgx_known[32]; static uint32_t lgx_nknown; static pthread_mutex_t lgx_mu = PTHREAD_MUTEX_INITIALIZER;      /* versions that were asked for already; and lgx_running */
static int lgx_version(Lgx *l, int t, const char *path, char number[40]) {
    LX_E; V9Stat st; char said[300]; int k = 0; *number = 0; if (v9_stat(path, &st)) return VU_SYS(path);
    const int64_t time = (int64_t)st.st_mtime, size = (int64_t)st.st_size; pthread_mutex_lock(&lgx_mu); for (; k < 32; k++) if (!strcmp(lgx_known[k].path, path) && lgx_known[k].time == time && lgx_known[k].size == size) { snprintf(number, 40, "%s", lgx_known[k].number); break; } pthread_mutex_unlock(&lgx_mu); if (*number) return VU_OK;
    GT_TRY(xtn_version(&lgx_tool[t].k, path, lgx_tool[t].ask, said, sizeof said, err, errlen)); lgx_number(said, lgx_tool[t].last, number); if (!*number) return vu_fail(err, errlen, VU_E_DATA, "%s does not say which version it is: %.100s", path, said);
    pthread_mutex_lock(&lgx_mu); LgxKnown *n = &lgx_known[lgx_nknown++ % 32]; snprintf(n->path, sizeof n->path, "%s", strlen(path) < sizeof n->path ? path : ""); snprintf(n->number, sizeof n->number, "%s", number); n->time = time; n->size = size; pthread_mutex_unlock(&lgx_mu); return VU_OK;
}
static char *lgx_store(Lgx *l) { return vu_path(l->home, "store"); }
static const LgxSource *lgx_source(const Lgx *l, const char *name) { const LgxSource *any = NULL; for (uint32_t k = 0; k < l->c.nsource; k++) if (!strcmp(l->c.source[k].name, name)) { if (!strcmp(l->c.source[k].platform, lgx_platform())) return &l->c.source[k]; if (!strcmp(l->c.source[k].platform, "any")) any = &l->c.source[k]; } return any; }
/* what was unpacked: the folder itself, or the only one in it. NULL: it is not there */
static const char *lgx_stored(Lgx *l, const LgxSource *s) {
    char *d = lgx_store(l), *e = vu_path(d, s->sha), **n = NULL; free(d); V9Stat st; if (v9_stat(e, &st)) { free(e); return NULL; }
    const int64_t m = sys_names(e, &n); char *one = m == 1 ? vu_path(e, n[0]) : NULL; for (int64_t k = 0; k < m; k++) free(n[k]);
    if (m >= 0) free(n);
    if (one && !v9_stat(one, &st) && V9_ISDIR(st.st_mode)) { free(e); return lgx_own(l, one); } free(one); return lgx_own(l, e);
}
#ifdef __APPLE__
/* the Xcode that xcode-select (only root sets it) points to, whatever the name of its folder: /Applications/Xcode_16.4.app, Xcode-beta.app. xcrun, cc and the linker load their parts from it. The folder of the program itself: free(). NULL: none, or the
 * small package in /Library/Developer, which the launcher lets them read anyway */
static char *lgx_xcode(void) {
    char *p = realpath("/var/db/xcode_select_link", NULL), *end = p ? strstr(p, ".app/Contents/Developer") : NULL;
    if (!end || end[sizeof ".app/Contents/Developer" - 1]) { free(p); return NULL; }
    end[4] = 0; return p;
}
/* where the headers and libraries of macOS are: rustc asks xcrun for it otherwise, which does not find it behind the locks. free(), or NULL */
static char *lgx_sdk(void) {
    char *x = lgx_xcode(), *p = x ? vu_path(x, "Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk") : vu_dup("/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk", 51);
    free(x); if (p && access(p, R_OK)) { free(p); p = NULL; }
    return p;
}
/* the folder of the compilers themselves. What lies in /usr/bin under their names only looks for them, through xcodebuild, and that does not work behind the locks. free(), or NULL */
static char *lgx_compilers(void) {
    char *x = lgx_xcode(), *p = x ? vu_path(x, "Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin") : vu_dup("/Library/Developer/CommandLineTools/usr/bin", 43);
    free(x); if (p && access(p, X_OK)) { free(p); p = NULL; }
    return p;
}
static char *lgx_compiler(char *path /* taken */) {
    if (strncmp(path, "/usr/bin/", 9)) return path;
    char *d = lgx_compilers(), *p = d ? vu_path(d, path + 9) : NULL; free(d); if (!p || access(p, X_OK)) { free(p); return path; }
    free(path); return p;
}
#endif
/* a program: linked and of a fitting version, or from `sources`. *ok 0: neither, and `why` says it */
static int lgx_have(Lgx *l, int t, const char *want, const LgxSource *s, int *ok, char *why, size_t room) {
    LX_E; LgxHave *h = &l->t[t]; *ok = 0; *why = 0;
    if (!h->state) {
        char *p = NULL; GT_TRY(xtn_choice(&lgx_tool[t].k, &p, err, errlen)); h->state = 2;
#ifdef __APPLE__
        if (p) { GT_TRY(xtn_may(lgx_tool[t].k.name, p, err, errlen)); p = lgx_compiler(p); }
#endif
        if (p) { const char *path = lgx_own(l, p); if (xtn_ok(path, why, room) || lgx_version(l, t, path, h->number)) { if (!*why) snprintf(why, room, "%s", err); } else { h->path = path; h->root = lgx_root(l, path); h->state = 1; } }
    }
    if (h->state == 1 && lgx_fits(want, h->number)) { *ok = 1; return VU_OK; }
    if (h->state == 3) { *ok = lgx_fits(want, h->number); return VU_OK; }
    if (s) {
        const char *at = lgx_stored(l, s); if (at) {
            const char *path = lgx_at(l, at, s->bin); if (xtn_ok(path, why, room)) return VU_OK;
            GT_TRY(lgx_version(l, t, path, h->number)); if (!lgx_fits(want, h->number)) { snprintf(why, room, "%s is %s, and %s is wanted", path, h->number, want); return VU_OK; }
            h->path = path; h->root = at; h->state = 3; *ok = 1; return VU_OK;
        }
        snprintf(why, room, "%s is not installed yet: 'plan', then 'install'", lgx_tool[t].k.name); return VU_OK;
    }
    if (h->state == 1) snprintf(why, room, "%s: version %s is wanted, and the linked one is %s (%s)", lgx_tool[t].k.name, want, h->number, h->path); else if (!*why) snprintf(why, room, "%s is not linked: {\"do\":\"on\",\"name\":\"%s\"}, on the command line vcol dev on %s", lgx_tool[t].k.name, lgx_tool[t].k.name, lgx_tool[t].k.name);
    return VU_OK;
}
static const LgxWant *lgx_want(const Lgx *l, int lang) { for (uint32_t k = 0; k < l->c.nwant; k++) if (l->c.want[k].lang == lang) return &l->c.want[k]; return NULL; }
static int lgx_lang_tool(Lgx *l, int lang, int *tool, char *why, size_t room) {      /* *tool -1: none */
    const LgxWant *w = lgx_want(l, lang); const LgxSource *s = lgx_source(l, lgx_lang[lang].name); if (!s && lang == LL_TS) s = lgx_source(l, "javascript"); int ok = 0; char first[400] = ""; *tool = -1;
    for (int k = 0; k < 2; k++) {
        const int t = w && w->tool >= 0 ? w->tool : lgx_lang[lang].tool[k]; if (t < 0) break;
        GT_TRY(lgx_have(l, t, w ? w->version : NULL, s && !strcmp(lgx_base(s->bin), lgx_tool[t].k.file[0]) ? s : k ? NULL : s, &ok, why, room)); if (ok) { *tool = t; return VU_OK; }
        if (!*first) snprintf(first, sizeof first, "%s", why);
        if (w && w->tool >= 0) break;
    }
    snprintf(why, room, "%s", first); return VU_OK;
}
/* a language that some linked or installed program is for; must */
static int lgx_need(Lgx *l, int lang, int *tool) { LX_E; char why[400]; GT_TRY(lgx_lang_tool(l, lang, tool, why, sizeof why)); return *tool < 0 ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", why) : VU_OK; }
static int lgx_need_tool(Lgx *l, int t) {
    LX_E; char why[400]; int ok = 0; for (int k = 0; k < LGX_LANGS; k++) for (int i = 0; i < 2; i++) if (lgx_lang[k].tool[i] == t && (lgx_want(l, k) || lgx_source(l, lgx_lang[k].name))) { const LgxWant *w = lgx_want(l, k); if (!w || w->tool < 0 || w->tool == t) { const LgxSource *s = lgx_source(l, lgx_lang[k].name); GT_TRY(lgx_have(l, t, w ? w->version : NULL, s, &ok, why, sizeof why)); return ok ? VU_OK : vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", why); } }
    GT_TRY(lgx_have(l, t, NULL, NULL, &ok, why, sizeof why)); return ok ? VU_OK : vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s", why);
}
static const char *lgx_beside(Lgx *l, int t, const char *name) {      /* a program in the same folder */
    const char *p = l->t[t].path, *b = lgx_base(p); char *d = vu_dup(p, (size_t)(b - p)), *f = vu_join(d, name); free(d);
#ifdef _WIN32
    char *e = vu_join(f, ".exe"); free(f); f = e;
#endif
    const char *o = lgx_own(l, f); return xtn_there(o) ? o : NULL;
}
static const char *lgx_npm(Lgx *l, const char *which) {               /* npm is a script for node */
    const char *node = l->t[LT_NODE].path; char *real = mde_real(node); if (!real) return NULL;
    static const char *const at[] = {"../lib/node_modules/npm/bin/", "node_modules/npm/bin/", "../share/nodejs/npm/bin/", "../lib/node_modules_npm/bin/"}; char *d = vu_dup(real, (size_t)(lgx_base(real) - real)); const char *o = NULL; free(real);
    for (size_t k = 0; k < sizeof at / sizeof *at && !o; k++) { char *a = vu_path(d, at[k]), *f = vu_join(a, which), *r = mde_real(f); if (r) o = lgx_own(l, r); free(a); free(f); }
    free(d); return o;
}

/* ================================================================ the copy on the disk */

static int64_t lgx_time(const V9Stat *s) {                          /* the time of the last change of anything, which no program can set as it likes */
#ifdef _WIN32
    return (int64_t)s->st_mtime * 1000000000;
#elif defined(__APPLE__)
    return (int64_t)s->st_ctimespec.tv_sec * 1000000000 + s->st_ctimespec.tv_nsec;
#else
    return (int64_t)s->st_ctim.tv_sec * 1000000000 + s->st_ctim.tv_nsec;
#endif
}
/* the folders above a file of the copy, and the file itself when self is set. make: what is no folder goes and becomes one. 0: all are folders (and nobody can lead us elsewhere) */
static int lgx_dirs(const char *top, const char *rel, int make, int self) {
    char *p = vu_path(top, rel); int bad = 0; V9Stat st;
    for (char *c = p + strlen(p) - strlen(rel); !bad;) {
        c = strchr(c, '/'); if (!c && !self) break;
        if (c) *c = 0;
        const int is = !sys_is_link(p) && !vak_lstat(p, &st), dir = is && V9_ISDIR(st.st_mode);
        if (!dir) { if (!make) bad = 1; else { xtn_clear(p, 0); if (v9_mkdir_own(p)) bad = 1; } }
        if (!c) break;
        *c++ = '/';
    }
    free(p); return bad;
}
static int lgx_real(Lgx *l, const char *rel, V9Stat *st) { const char *p = lgx_at(l, l->src, rel); return !lgx_dirs(l->src, rel, 0, 0) && !sys_is_link(p) && !vak_lstat(p, st); }      /* 1: it is there, and no link on the way */

/* `laid`: what was laid out, one line for each file: kind id size time disk path [tab target] */
static int lgx_laid_read(Lgx *l) {
    LX_E; char *f = vu_path(l->work, "laid"); uint8_t *p = NULL; uint64_t n = 0; l->laid.n = 0; int rc = vu_exists(f) == 1 ? vu_get_file(f, 1u << 30, &p, &n, err, errlen) : VU_OK; free(f); if (rc) return rc;
    char *t = vu_dup(p, (size_t)n); free(p); lgx_own(l, t);
    for (char *s = t, *e; (e = strchr(s, '\n')); s = e + 1) {
        *e = 0; LgxFile a; memset(&a, 0, sizeof a); char kind; unsigned long long id, size; long long time, disk; int at = 0; if (sscanf(s, "%c %llu %llu %lld %lld %n", &kind, &id, &size, &time, &disk, &at) != 5 || !at) continue;
        char *tab = strchr(s + at, '\t'); if (tab) { *tab = 0; a.target = tab + 1; } a.path = s + at; a.kind = kind; a.id = id; a.size = size; a.time = time; a.disk = disk; if (gt_file_ok(a.path)) lgx_push(&l->laid, &a);
    }
    if (l->laid.n) qsort(l->laid.p, l->laid.n, sizeof *l->laid.p, lgx_same);
    return VU_OK;
}
static int lgx_laid_write(Lgx *l, const LgxFiles *f) {
    LX_E; WJBuf b = {NULL, 0, 0}; for (uint32_t k = 0; k < f->n; k++) { const LgxFile *a = &f->p[k]; if (a->kind) vu_f(&b, "%c %llu %llu %lld %lld %s%s%s\n", a->kind, VU_U(a->id), VU_U(a->size), (long long)a->time, (long long)a->disk, a->path, a->target ? "\t" : "", a->target ? a->target : ""); }
    char *p = vu_path(l->work, "laid"); const int rc = vu_put_file(p, b.p ? b.p : (uint8_t *)"", b.n, VU_REPLACE, 0, err, errlen); free(p); free(b.p); return rc;
}
static int lgx_differs(Lgx *l, const LgxFile *a) {                    /* is it still as it was laid there? */
    V9Stat st; const char *p = lgx_at(l, l->src, a->path); if (lgx_dirs(l->src, a->path, 0, 0) || (a->kind == 'l') != sys_is_link(p)) return 1;
    if (a->kind == 'l') {
#ifndef _WIN32
        char t[5000]; const ssize_t n = readlink(p, t, sizeof t - 1); return n < 0 || (t[n] = 0, strcmp(t, a->target ? a->target : "") != 0);
#else
        return 1;
#endif
    }
    return vak_lstat(p, &st) || !V9_ISREG(st.st_mode) || (uint64_t)st.st_size != a->size || lgx_time(&st) != a->disk;
}
static int lgx_lay_one(Lgx *l, LgxFile *a, uint8_t *buf) {
    LX_E; const char *p = lgx_at(l, l->src, a->path), *from = lgx_in_fs(l, a->path); V9Stat st; if (lgx_dirs(l->src, a->path, 1, 0)) return VU_SYS(p);
    xtn_clear(p, 0);                                                  /* whatever lies there. A new file: nothing that was made of the old one stays joined to it */
    if (a->kind == 'l') {
#ifndef _WIN32
        if (symlink(a->target, p)) return VU_SYS(p);
#else
        lgx_left(l, a->path); a->kind = 0;
#endif
        return VU_OK;
    }
    const int fd = v9_open(p, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, a->kind == 'x' ? 0700 : 0600); if (fd < 0) return VU_SYS(p);
    int rc = VU_OK; uint64_t at = 0; while (!rc && at < a->size) { uint64_t got = 0; if (!(rc = vfs_read(l->v, from, at, buf, 4u << 20, &got, err, errlen))) { if (!got) break; if (wall(fd, buf, got, at)) rc = VU_SYS(p); at += got; } }
    if (!rc && at != a->size) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s changed while it was read: once more", a->path);
    if (!rc && v9_fstat(fd, &st)) rc = VU_SYS(p);
    if (v9_close_fd(fd) && !rc) rc = VU_SYS(p);
    if (!rc && !v9_stat(p, &st)) a->disk = lgx_time(&st);
    return rc;
}
static int lgx_lay(Lgx *l) {                                          /* what changed since the last time */
    LX_E; GT_TRY(lgx_walk(l)); GT_TRY(lgx_laid_read(l)); LgxFiles f; memset(&f, 0, sizeof f); int rc = VU_OK; uint32_t many = 0;
    for (uint32_t k = 0; k < l->now.n; k++) {
        LgxFile a = l->now.p[k]; const LgxFile *b = lgx_file(&l->laid, a.path); a.disk = b ? b->disk : 0;
        if (!b || a.kind != b->kind || a.id != b->id || a.size != b->size || a.time != b->time || (a.target && (!b->target || strcmp(a.target, b->target))) || lgx_differs(l, b)) { a.id = UINT64_MAX; many++; } lgx_push(&f, &a);
    }
    for (uint32_t k = 0; k < f.n; k++) if (f.p[k].id == UINT64_MAX) { f.p[k].room_kind = f.p[k].kind; f.p[k].kind = 0; }
    if (many || f.n != l->laid.n) rc = lgx_laid_write(l, &f);         /* first without those that are on their way: a crash in between leaves nothing that is taken for done */
    for (uint32_t k = 0; !rc && k < l->laid.n; k++) if (!lgx_file(&f, l->laid.p[k].path) && !lgx_dirs(l->src, l->laid.p[k].path, 0, 0)) {      /* gone from the folder */
        const char *p = lgx_at(l, l->src, l->laid.p[k].path); V9Stat st; if (sys_is_link(p) || (!vak_lstat(p, &st) && V9_ISREG(st.st_mode))) (void)v9_unlink(p);
        char *d = vu_dup(l->laid.p[k].path, strlen(l->laid.p[k].path)), *s; while ((s = strrchr(d, '/'))) { *s = 0; char *x = vu_path(l->src, d); const int no = cv_rmdir(x); free(x); if (no) break; } free(d);      /* folders that are empty now */
    }
    uint8_t *buf = many ? (uint8_t *)edit_xmalloc(4u << 20) : NULL;
    for (uint32_t k = 0; !rc && k < f.n; k++) if (f.p[k].id == UINT64_MAX) { f.p[k].kind = f.p[k].room_kind; f.p[k].id = l->now.p[k].id; if (v9_step(k, f.n)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped"); else rc = lgx_lay_one(l, &f.p[k], buf); }
    free(buf); if (!rc && many) rc = lgx_laid_write(l, &f);
    free(l->laid.p); l->laid = f; return rc;
}

/* ---- opening and closing the copy */
static int lgx_dir(const char *path, char *err, size_t errlen) { return v9_mkdir_own(path) && errno != EEXIST ? VU_SYS(path) : VU_OK; }
static int lgx_quiet(const char *work) {                              /* until nothing of an older run is there any more. 0: quiet */
#ifndef _WIN32
    char *p = vu_path(work, "alive"); const int fd = v9_open(p, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600); free(p); if (fd < 0) return -1;
    int no = -1; for (int k = 0; k < 1500 && (no = flock(fd, LOCK_EX | LOCK_NB)); k++) v9_sleep_ms(20);
    close(fd); return no;
#else
    (void)work; return 0;                                             /* the job has ended all of it before the launcher ended */
#endif
}
static int lgx_homes(Lgx *l) { LX_E; char *c = NULL; if (l->home) return VU_OK; GT_TRY(xtn_own(err, errlen)); GT_TRY(vos_dir(VOS_CACHE, 1, &c, err, errlen)); l->home = vu_path(c, "code"); free(c); GT_TRY(lgx_dir(l->home, err, errlen)); char *s = lgx_store(l), *w = vu_path(l->home, "work"); int rc = lgx_dir(s, err, errlen); if (!rc) rc = lgx_dir(w, err, errlen); free(s); free(w); return rc; }
static int lgx_ids(Lgx *l) {
    LX_E; if (*l->tid) return VU_OK;
    VfsEntry e; GT_TRY(vfs_stat(l->v, l->folder, &e, err, errlen)); if (e.kind != VFS_FOLDER) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no folder", l->folder);
    char *real = mde_real(l->v->file); WJBuf b = {NULL, 0, 0}; uint8_t h[32]; l->folder_id = e.id; vu_f(&b, "%s\n%llu", real ? real : l->v->file, VU_U(e.id)); free(real); sha256(b.p, b.n, h); lgx_hex(h, 16, l->tid); vu_s(&b, "\n"); if (l->far) vu_s(&b, l->user); sha256(b.p, b.n, h); lgx_hex(h, 16, l->id); free(b.p); return VU_OK;      /* what others build here has a copy for each of them */
}
static void lgx_wipe(const char *work) {                              /* all of a copy but its locks */
    static const char *const part[] = {"src", "libs", "home", "tmp", "done", "laid", "used"}; for (size_t k = 0; k < sizeof part / sizeof *part; k++) { char *p = vu_path(work, part[k]); xtn_clear(p, 0); free(p); }
}
static void lgx_old(const char *all) {                                /* copies that nobody has used for long */
    char **n = NULL, no[200]; const int64_t m = sys_names(all, &n), now = vu_now_ms(); for (int64_t k = 0; k < m; k++) {
        char *w = vu_path(all, n[k]), *u = vu_path(w, "used"), *c = vu_path(w, "copy"); V9Stat st; W5Lock lock; if (strlen(n[k]) == 32 && gt_hex(n[k], 32) && !v9_stat(u, &st) && now - (int64_t)st.st_mtime * 1000 > LGX_OLD_MS && !vu_lock(c, 0, &lock, no, sizeof no)) { lgx_wipe(w); vu_unlock(&lock); } free(w); free(u); free(c); free(n[k]); }
    if (m >= 0) free(n);
}
static int lgx_open(Lgx *l) {
    LX_E; if (l->locked) return VU_OK;
    static const char *const part[] = {"src", "libs", "home", "tmp"}; GT_TRY(lgx_homes(l)); GT_TRY(lgx_ids(l)); char *w = vu_path(l->home, "work"); lgx_old(w); l->work = vu_path(w, l->id); free(w); GT_TRY(lgx_dir(l->work, err, errlen)); char *k = vu_path(l->work, "copy"); const int rc = vu_lock(k, 1500, &l->lock, err, errlen); free(k);
    if (rc == VU_E_BUSY) return vu_fail(err, errlen, VU_E_BUSY, "something of %s is being built or run already", l->folder);
    if (rc) return rc;
    l->locked = 1; if (lgx_quiet(l->work)) return vu_fail(err, errlen, VU_E_BUSY, "something that was started for %s does not end", l->folder);
    l->src = vu_path(l->work, "src"); l->libs = vu_path(l->work, "libs"); char *t = vu_path(l->work, "tmp"), *u = vu_path(l->work, "used"); xtn_clear(t, 0); free(t); int r = VU_OK;
    for (int i = 0; i < 4 && !r; i++) { char *p = vu_path(l->work, part[i]); if (sys_is_link(p)) xtn_clear(p, 0); r = lgx_dir(p, err, errlen); free(p); }
    WJBuf b = {NULL, 0, 0}; for (uint32_t i = 0; i < l->c.nsource; i++) vu_f(&b, "%s\n", l->c.source[i].sha); if (!r) r = vu_put_file(u, b.p ? b.p : (uint8_t *)"", b.n, VU_REPLACE, 0, err, errlen); free(b.p); free(u);
    if (!r) { char *p = vu_path(l->work, "package.json"); r = vu_put_file(p, (const uint8_t *)"{}\n", 3, VU_REPLACE, 0, err, errlen); free(p); }      /* lgx_env says why */
    return r;
}

/* ================================================================ running something */

typedef struct { const char *const *words; const char *in, *input /* a file */, *const *write, *read, *const *env; int net, fetch; int (*heard)(void *, const uint8_t *, size_t); void *ctx; } LgxDo;      /* in: a folder, whole. write NULL: the copy. read: one more. fetch: a package manager, which gets the network but nothing of the build */
typedef struct { int code, how, more; uint64_t ms; WJBuf text; char ended[400]; } LgxDone;
static int lgx_heard(void *ctx, const uint8_t *p, size_t n) { LgxDone *r = (LgxDone *)ctx; const uint64_t left = VCOL_CODE_TEXT - r->text.n; if (n > left) { n = (size_t)left; r->more = 1; } wjb_put(&r->text, p, n); return 0; }
static void lgx_env_set(char ***e, uint32_t *n, const char *key, const char *value) { char *a = vu_join(key, "="); LGX_ADD(*e, *n, vu_join(a, value)); free(a); }
static char **lgx_env(Lgx *l, const LgxDo *d) {
    char **e = NULL, *home = vu_path(l->work, "home"), *tmp = vu_path(l->work, "tmp"), *cargo = vu_path(l->libs, "cargo"), *go = vu_path(l->libs, "go"), *gomod = vu_path(go, "mod"), *gocache = vu_path(home, "go-build"), *py = vu_path(l->libs, "python"), *npm = vu_path(home, "npm"); uint32_t n = 0; WJBuf path = {NULL, 0, 0};
#ifdef _WIN32
#define LGX_SEP ";"
    static const char *const keep[] = {"SystemRoot", "SystemDrive", "windir", "ComSpec", "PATHEXT", "ProgramData", "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "CommonProgramFiles", "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE", "INCLUDE", "LIB", "LIBPATH"};
    for (size_t k = 0; k < sizeof keep / sizeof *keep; k++) { const char *v = getenv(keep[k]); if (v) lgx_env_set(&e, &n, keep[k], v); }
#else
#define LGX_SEP ":"
#endif
    for (int t = 0; t < LGX_TOOLS; t++) if (l->t[t].path) { const char *b = lgx_base(l->t[t].path); wjb_put(&path, l->t[t].path, (uint64_t)(b - l->t[t].path - 1)); vu_s(&path, LGX_SEP); }
#ifdef _WIN32
    vu_s(&path, getenv("SystemRoot") ? getenv("SystemRoot") : "C:\\Windows"); vu_s(&path, "\\System32");
#else
#ifdef __APPLE__
    { char *p = lgx_compilers(); if (p) { vu_s(&path, p); vu_s(&path, LGX_SEP); } free(p); }      /* rustc starts cc, and that ld */
#endif
    vu_s(&path, "/usr/bin:/bin");
#endif
    wjb_put(&path, "", 1); lgx_env_set(&e, &n, "PATH", (const char *)path.p); free(path.p);
    static const char *const homes[] = {"HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME"}, *const temps[] = {"TMPDIR", "TMP", "TEMP"};
    static const char *const set[][2] = {{"LANG", "C.UTF-8"}, {"LC_ALL", "C.UTF-8"}, {"NO_COLOR", "1"}, {"CARGO_TERM_COLOR", "never"}, {"GOTOOLCHAIN", "local"}, {"GOTELEMETRY", "off"}, {"GOENV", "off"}, {"PYTHONDONTWRITEBYTECODE", "1"}, {"PYTHONNOUSERSITE", "1"}, {"PIP_DISABLE_PIP_VERSION_CHECK", "1"}, {"npm_config_update_notifier", "false"}, {"npm_config_fund", "false"}, {"npm_config_audit", "false"}, {"PIP_CONFIG_FILE",
#ifdef _WIN32
        "NUL"
#else
        "/dev/null"
#endif
    }};
    for (size_t k = 0; k < sizeof homes / sizeof *homes; k++) lgx_env_set(&e, &n, homes[k], xtn_plain(home));
    for (size_t k = 0; k < sizeof temps / sizeof *temps; k++) lgx_env_set(&e, &n, temps[k], xtn_plain(tmp));
    for (size_t k = 0; k < sizeof set / sizeof *set; k++) lgx_env_set(&e, &n, set[k][0], set[k][1]);
    lgx_env_set(&e, &n, "CARGO_HOME", cargo); lgx_env_set(&e, &n, "GOPATH", go); lgx_env_set(&e, &n, "GOMODCACHE", gomod); lgx_env_set(&e, &n, "GOCACHE", gocache); lgx_env_set(&e, &n, "npm_config_cache", npm); lgx_env_set(&e, &n, "GOFLAGS", d->fetch ? "-modcacherw -buildvcs=false" : "-modcacherw -buildvcs=false -mod=readonly"); lgx_env_set(&e, &n, "GOPROXY", d->fetch ? "https://proxy.golang.org" : "off");
    /* Cargo, Go and Node look for settings in every folder above the code, up to that of the user. The locks let nobody read those, and then they end with an error: ~/.cargo/config.toml, ~/go.work, ~/package.json. So they stop
     * at the work folder. The first name is an inner one of Cargo; without it there would be the error again, and nothing would be open. Node: the package.json of lgx_open */
    lgx_env_set(&e, &n, "__CARGO_TEST_ROOT", l->work);
    { int own = 0; for (uint32_t k = 0; k < l->now.n && !own; k++) own = !strcmp(lgx_base(l->now.p[k].path), "go.work"); if (!own) lgx_env_set(&e, &n, "GOWORK", "off"); }
    if (l->t[LT_RUST].path) lgx_env_set(&e, &n, "RUSTC", l->t[LT_RUST].path);
    const int cc = l->t[LT_GCC].path ? LT_GCC : LT_CLANG, cxx = l->t[LT_GXX].path ? LT_GXX : LT_CLANGXX; if (l->t[cc].path) lgx_env_set(&e, &n, "CC", l->t[cc].path); if (l->t[cxx].path) lgx_env_set(&e, &n, "CXX", l->t[cxx].path);
    if (d->fetch || d->net) { static const char *const via[] = {"http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "all_proxy", "ALL_PROXY", "no_proxy", "NO_PROXY"}; for (size_t k = 0; d->fetch && k < sizeof via / sizeof *via; k++) { const char *v = getenv(via[k]); if (v) lgx_env_set(&e, &n, via[k], v); } } else lgx_env_set(&e, &n, "CARGO_NET_OFFLINE", "true");
    if (!d->fetch) {
        lgx_env_set(&e, &n, "PYTHONPATH", py); for (uint32_t k = 0; k < l->c.nenv; k++) LGX_ADD(e, n, vu_dup(l->c.env[k], strlen(l->c.env[k])));
        for (uint32_t k = 0; k < l->c.nsource; k++) { const LgxSource *s = &l->c.source[k]; if (s->lang >= 0 || s != lgx_source(l, s->name)) continue; const char *at = lgx_stored(l, s); char key[80]; snprintf(key, sizeof key, "VCOL_SOURCE_%s", s->name); for (char *p = key; *p; p++) *p = *p == '-' || *p == '.' ? '_' : *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p; if (at) lgx_env_set(&e, &n, key, at); }
    }
#ifdef __APPLE__
    { char *p = lgx_sdk(); if (p) lgx_env_set(&e, &n, "SDKROOT", p); free(p); }
#endif
    for (uint32_t k = 0; d->env && d->env[k]; k++) LGX_ADD(e, n, vu_dup(d->env[k], strlen(d->env[k])));
    LGX_ADD(e, n, NULL); free(home); free(tmp); free(cargo); free(go); free(gomod); free(gocache); free(py); free(npm); return e;
}
static void lgx_word_path(XtnArgs *a, const char *key, const char *path) { xtn_mine(a, vu_join(key, path)); }
/* one program, to its end. r->text: free(). An error: it could not be run at all, or was stopped */
static int lgx_go(Lgx *l, const LgxDo *d, LgxDone *r) {
    LX_E; { const char *as = "built"; for (int t = 0; t < LGX_TOOLS; t++) if (l->t[t].path && !strcmp(l->t[t].path, d->words[0])) as = lgx_tool[t].k.name;      /* else something that was built, or that came with a library */
      GT_TRY(xtn_may(as, d->words[0], err, errlen)); }
    XtnArgs a; XtnRun w; memset(&a, 0, sizeof a); memset(&w, 0, sizeof w); memset(r, 0, sizeof *r); if (!l->room.dir) GT_TRY(xtn_enter(&l->room, err, errlen)); if (!l->prog && !(l->prog = bx_program())) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the program vcol is needed, which sets the locks, and nobody has said where it is (VCOL_BOX, or box_program)");
    const uint64_t gone = sys_mono_ms() - l->start; if (gone >= l->limit_ms) return vu_fail(err, errlen, VU_E_LIMIT, "it was not done after %llu seconds ('limits' in code.yaml, or limit_s, gives it longer)", VU_U(l->limit_ms / 1000));
    xtn_arg(&a, l->prog); xtn_arg(&a, "__work"); lgx_word_path(&a, "dir=", d->in); char *alive = vu_path(l->work, "alive"), *tmp = vu_path(l->work, "tmp"), *home = vu_path(l->work, "home"), *said = NULL; lgx_word_path(&a, "hold=", alive); lgx_word_path(&a, "write=", tmp); lgx_word_path(&a, "write=", home); free(alive);
    if (!d->write) lgx_word_path(&a, "write=", l->src); else for (int k = 0; d->write[k]; k++) lgx_word_path(&a, "write=", d->write[k]);
    if (!d->fetch) lgx_word_path(&a, "read=", l->libs);
    if (d->write) lgx_word_path(&a, "read=", l->src);
    if (d->read) lgx_word_path(&a, "read=", d->read);
    { char *p = vu_path(l->work, "package.json"); lgx_word_path(&a, "read=", p); free(p); }
#ifdef __APPLE__
    { char *p = lgx_xcode(); if (p) lgx_word_path(&a, "read=", p); free(p); static const char agreed[] = "/Library/Preferences/com.apple.dt.Xcode.plist"; if (!access(agreed, R_OK)) lgx_word_path(&a, "read=", agreed); }      /* where root's yes to the licence of Xcode is kept: without it xcrun says that nobody agreed */
#endif
    for (int t = 0; t < LGX_TOOLS; t++) if (l->t[t].path) lgx_word_path(&a, "read=", l->t[t].root ? l->t[t].root : l->t[t].path);
    for (uint32_t k = 0; k < l->c.nsource; k++) if (l->c.source[k].lang < 0 && &l->c.source[k] == lgx_source(l, l->c.source[k].name)) { const char *at = lgx_stored(l, &l->c.source[k]); if (at) lgx_word_path(&a, "read=", at); }
    xtn_num(&a, "net=", d->net, ""); xtn_num(&a, "less=", l->less, ""); xtn_num(&a, "memory=", (int64_t)(l->c.memory ? l->c.memory : 4096), ""); xtn_num(&a, "threads=", l->c.threads ? l->c.threads : 1024, ""); xtn_num(&a, "parent=", v9_getpid(), ""); xtn_arg(&a, "--"); xtn_args(&a, d->words); free(tmp); free(home);
    char **env = lgx_env(l, d); w.in = d->input; w.heard = d->heard ? d->heard : lgx_heard; w.ctx = d->heard ? d->ctx : r; w.limit_ms = l->limit_ms - gone; const uint64_t t0 = sys_mono_ms(); int rc = xtn_go(&l->room, a.v, env, &w, &r->code, &r->how, err, errlen); r->ms = sys_mono_ms() - t0; for (size_t k = 0; env[k]; k++) free(env[k]);
    free(env); xtn_args_free(&a); if (rc) return rc;
    if (lgx_quiet(l->work)) return vu_fail(err, errlen, VU_E_BUSY, "something that was started for %s does not end", l->folder);
    char *f = xtn_at(&l->room, "tmp", "said"), no[8]; uint8_t *p = NULL; uint64_t n = 0; if (!vu_get_file(f, 1u << 20, &p, &n, no, sizeof no)) said = vu_dup(p, (size_t)n);
    free(p); free(f); const int ran = said && !strncmp(said, "locks", 5); if (ran) { char *e = strchr(said, '\n'); const size_t m = e ? (size_t)(e - said) : strlen(said); const int held = (m > 5 && strstr(said, " files") && strstr(said, " files") < said + m ? 1 : 0) | (strstr(said, " network") && strstr(said, " network") < said + m ? 2 : 0); l->held = l->limited++ ? l->held & held : held; }
    const char *why = said ? strstr(said, "vcol: ") : NULL; if (why) { snprintf(r->ended, sizeof r->ended, "%.*s", (int)strcspn(why + 6, "\n"), why + 6); }
    if (r->how == XTN_STOPPED) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped"); else if (r->how == XTN_LATE) snprintf(r->ended, sizeof r->ended, "it was not done after %llu seconds", VU_U(l->limit_ms / 1000));
    else if (r->how == XTN_ENOUGH) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s says more than fits here", d->words[0]);
    else if (!ran) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "it was not started: %s", *r->ended ? r->ended : "the launcher ended without a word");
    free(said); if (rc) { free(r->text.p); memset(&r->text, 0, sizeof r->text); }
    return rc;
}
/* a step of Vcol's own that has to go well: fetching, unpacking */
static int lgx_step(Lgx *l, const LgxDo *d, const char *what) {
    LX_E; LgxDone r; GT_TRY(lgx_go(l, d, &r)); int rc = VU_OK;
    if (r.code || *r.ended) {
        uint64_t n = r.text.n; while (n && r.text.p[n - 1] <= ' ') n--;
        uint64_t from = n > 700 ? n - 700 : 0; while (from < n && (r.text.p[from] & 0xC0) == 0x80) from++;
        char t[720]; size_t m = 0; for (; from < n; from++) t[m++] = r.text.p[from] < 32 || r.text.p[from] == 127 ? ' ' : (char)r.text.p[from]; t[m] = 0;
        rc = vu_fail(err, errlen, VU_E_DATA, "%s: %s%s%s", what, *r.ended ? r.ended : "", *r.ended && m ? ". " : "", m ? t : *r.ended ? "" : "it ended with an error and said nothing");
    }
    free(r.text.p); return rc;
}
static void lgx_close(Lgx *l) {
    char *t = l->work && l->locked ? vu_path(l->work, "tmp") : NULL; if (t) xtn_clear(t, 0); free(t); xtn_leave(&l->room); if (l->locked) vu_unlock(&l->lock);
    lgx_conf_free(&l->c); free(l->now.p); free(l->laid.p); free((void *)l->left); free(l->home); free(l->work); free(l->src); free(l->libs); free(l->prog); w5b_keep_free(&l->keep);
}
#include "trust.c"
#include "plan.c"
#include "say.c"
#include "jobs.c"
