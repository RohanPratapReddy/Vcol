/* extern.c: programs of others that the user has downloaded: which one, whether it may be used, and how it is run. For ../libreoffice/libreoffice.c and ../ffmpeg/ffmpeg.c. Part of vcol.c, through libreoffice.c.
 *
 * NOTHING of these programs is in Vcol: no code, no header, no library that is linked or loaded, and Vcol never downloads one or proposes to. Each is off until the user of this account switches it on, by a question that no
 * file and no environment can put. The choice stands in config/addon.json (before 2026-12-31: CONFIG/external.json, which is taken over once). The program then runs as one of its own and gets the names of files and options; that is all that passes between the two.
 * Which licence and which patents count for the program that somebody downloads is between them and whoever made it.
 *
 * A program of others is run on files of others, so: no shell, a fixed list of arguments, a folder of its own that goes afterwards, few words of the environment, a limit of time, and the end of all it has started when it is
 * over. This is no locked box: the program has the rights of this account. */
#ifndef _WIN32
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#endif

#include "../external.h"

static V9_THREAD_LOCAL V9Work xtn_watch;
void vcol_external_watch(const volatile int *stop, void (*tell)(void *ctx, uint64_t done, uint64_t total), void *ctx) {
    if (!stop && !tell) { if (v9_work == &xtn_watch) v9_work = NULL; return; }
    xtn_watch.stop = stop; xtn_watch.tell = tell; xtn_watch.ctx = ctx; v9_work = &xtn_watch;
}

#define XTN_OLD_MS (7 * 86400000ll)                                   /* what a killed program left in the cache goes after so long */
typedef struct { const char *key, *name, *site, *const *file, *says, *also; } XtnKind;      /* file: names of the program, best first; says: what its --version has in it, or `also` */
static pthread_mutex_t xtn_mu = PTHREAD_MUTEX_INITIALIZER;            /* the file with the choices, of this process */

/* ================================================================ the program */

static const char *xtn_plain(const char *path) { return !strncmp(path, "\\\\?\\", 4) ? path + 4 : path; }      /* other programs do not take the long form of Windows */
static char *xtn_whole(const char *path) {                            /* a file that need not be there, from the root on; NULL: its folder is not there. The program runs somewhere else */
    size_t n = strlen(path); while (n && path[n - 1] != '/' && path[n - 1] != '\\') n--;
    char *d = n ? vu_dup(path, n) : vu_dup(".", 1), *r = mde_real(d), *o = r ? vu_path(r, path + n) : NULL; free(d); free(r); return o;
}
static int xtn_own(char *err, size_t errlen) { return sys_privileged() ? vu_fail(err, errlen, VU_E_PERM, "a program that runs with the rights of somebody else starts no others") : VU_OK; }
static int xtn_ok(const char *path, char *err, size_t errlen) {       /* may this file be run? */
    V9Stat st;
    if (v9_stat(path, &st)) return VU_SYS(path);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no program", path);
#ifndef _WIN32
    if (access(path, X_OK)) return VU_SYS(path);
    if (st.st_mode & 0002) return vu_fail(err, errlen, VU_E_PERM, "%s: everybody may change this file, so it is not run", path);
    if (!strncmp(path, "/snap/", 6)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a snap cannot read the private folder of Vcol. The package of the system or the one of the makers works", path);
#endif
    return VU_OK;
}
static int xtn_there(const char *path) { char no[300]; return vu_exists(path) == 1 && !xtn_ok(path, no, sizeof no); }
static char *xtn_find(const XtnKind *k) {                             /* where it usually is; NULL: not found. Nothing is started */
#ifdef _WIN32
    const char sep = ';'; const char *const end = ".exe";
#else
    const char sep = ':'; const char *const end = "";
#endif
    char *o = NULL; const char *path = getenv("PATH");
    for (int i = 0; k->file[i] && !o; i++) {
        char *name = strchr(k->file[i], '.') ? vu_dup(k->file[i], strlen(k->file[i])) : vu_join(k->file[i], end);
        for (const char *p = path ? path : ""; *p && !o;) {
            size_t l = 0; while (p[l] && p[l] != sep) l++;
            if (l && !lkn_far(p, l) && (*p == '/' || (l > 2 && p[1] == ':'))) { char *d = vu_dup(p, l), *f = vu_path(d, name); if (xtn_there(f)) o = f; else free(f); free(d); }      /* never from the folder one happens to be in */
            p += l + (p[l] == sep);
        }
#ifdef _WIN32
        static const char *const var[] = {"ProgramFiles", "ProgramW6432", "ProgramFiles(x86)", "LOCALAPPDATA"}, *const in[] = {"\\LibreOffice\\program\\", "\\ffmpeg\\bin\\", "\\Microsoft\\WinGet\\Links\\"};
        for (size_t v = 0; v < sizeof var / sizeof *var && !o; v++) { const char *d = getenv(var[v]); for (size_t w = 0; w < sizeof in / sizeof *in && !o && d && *d; w++) { char *a = vu_join(d, in[w]), *f = vu_join(a, name); if (xtn_there(f)) o = f; else free(f); free(a); } }
#else
        static const char *const in[] = {"/usr/bin", "/usr/local/bin", "/opt/homebrew/bin", "/opt/local/bin", "/usr/lib/libreoffice/program", "/usr/lib64/libreoffice/program", "/opt/libreoffice/program", "/Applications/LibreOffice.app/Contents/MacOS"};
        for (size_t w = 0; w < sizeof in / sizeof *in && !o; w++) { char *f = vu_path(in[w], name); if (xtn_there(f)) o = f; else free(f); }
        char **l = NULL; const int64_t n = o ? 0 : sys_names("/opt", &l);      /* the packages of libreoffice.org: /opt/libreoffice25.8 */
        for (int64_t w = 0; w < n; w++) { if (!o && !strncmp(l[w], "libreoffice", 11)) { char *a = vu_path("/opt", l[w]), *b = vu_path(a, "program"), *f = vu_path(b, name); if (xtn_there(f)) o = f; else free(f); free(a); free(b); } free(l[w]); }
        free(l);
#endif
        free(name);
    }
    return o;
}

/* ---- the choice: {"libreoffice":{"path":".."},"ffmpeg":{"path":".."}}. A key that is not there: off */
static int xtn_file(int make, char **out, char *err, size_t errlen) { char *c = NULL; int rc = xtn_own(err, errlen); if (!rc) rc = vos_dir(VOS_CONFIG, make, &c, err, errlen); if (!rc) *out = vu_path(c, "external.json"); free(c); return rc; }
static int xtn_read(char **at, uint8_t **p, uint64_t *n, int make, char *err, size_t errlen) {      /* no file: *n = 0 */
    int rc = xtn_file(make, at, err, errlen); *p = NULL; *n = 0; if (rc) return rc;
    return vu_exists(*at) == 0 ? VU_OK : vu_get_file(*at, 1u << 16, p, n, err, errlen);
}
static char *xtn_text(const WJDoc *d, int64_t x) { return x >= 0 && d->node[x].t == WJ_STR ? vu_dup((const char *)d->text + d->node[x].v.s.a, (size_t)d->node[x].v.s.b) : NULL; }
/* ---- since 2026-12-31 the choice stands in addon.json (utils/settings/settings.h, _safe/addons/src/wishes.rs), as {"name": "office" | "ffmpeg" | "git", "lang": "any", "type": "program", "path", "link",
 * "hash", "for"}. A link in config/links/ leads to the program: nothing is searched. The hash (secrets.rs) says whether the file behind it is the one of the yes; one that differs does not start until
 * vcol addon sync has asked again. The program is started by its path, after the check: on Linux too it is not started from the opened file yet (install-folder.md 4b). The user may change or delete the entry by hand. What stood in external.json is taken over once; that file is then external.json.taken */
/* the name in addon.json: libreoffice is "office"; a '+' is not allowed in names there, so the compilers code-g++ and code-clang++ are code-gxx and code-clangxx */
typedef struct { char s[64]; } XtnName;
static XtnName xtn_entry_of(const char *key) {
    XtnName n; size_t j = 0;
    if (!strcmp(key, "libreoffice")) key = "office";
    for (; *key && j + 1 < sizeof n.s; key++) n.s[j++] = *key == '+' ? 'x' : *key;
    n.s[j] = 0;
    return n;
}
#define xtn_entry(k) (xtn_entry_of((k)->key).s)
/* what it is for: viewers; git: versions; the compilers of vcol dev (code-..., utils/versioning/external/code): code */
static const char *xtn_for_of(const char *key) { return !strcmp(key, "git") ? "versions" : !strncmp(key, "code-", 5) ? "code" : "viewers"; }
#define xtn_for(k) xtn_for_of((k)->key)
/* the folder of addon.json; and the port for add-ons set up, since addon.dat (the numbers of the hashes) lies beside its registry, in the folder of this account */
static int xtn_settings(char **out, char *err, size_t errlen) {
    char *c = NULL; int rc = xtn_own(err, errlen);
    if (!rc) rc = vos_dir(VOS_CONFIG, 1, &c, err, errlen);
    free(c);
    if (!rc) { const int why = vcol_addons_ready(err, errlen); if (why) rc = vcol_addons_code(why); }
    return rc ? rc : vcol_settings_dir(1, out, NULL, err, errlen);
}
static int xtn_taken;                                                 /* external.json was looked at in this process (xtn_mu) */
/* every program that stands in external.json, also the compilers of vcol dev; the file is renamed only when each of them stands in addon.json */
static void xtn_take_over(const char *dir) {
    char *at = NULL, e[300]; uint8_t *p = NULL; uint64_t n = 0; int all = 1;
    pthread_mutex_lock(&xtn_mu);
    if (xtn_taken) { pthread_mutex_unlock(&xtn_mu); return; }
    xtn_taken = 1;
    if (!xtn_read(&at, &p, &n, 0, e, sizeof e) && n) {
        WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, p, n);
        uint64_t *ks = NULL, *vs = NULL;
        const uint32_t m = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &ks, &vs) : 0;
        for (uint32_t k = 0; k < m; k++) {
            char key[64]; const uint64_t kl = d.node[ks[k]].v.s.b;
            if (kl == 0 || kl >= sizeof key) { all = 0; continue; }
            memcpy(key, d.text + d.node[ks[k]].v.s.a, kl); key[kl] = 0;
            char *path = xtn_text(&d, ov_get(&d, (int64_t)vs[k], "path")), *was = NULL; int state = 0;
            if (path) {
                const XtnName nm = xtn_entry_of(key);
                if (vcol_addon_program(dir, nm.s, xtn_for_of(key), &state, &was, e, sizeof e)) all = 0;
                else if (state == 0 && vcol_addon_program_set(dir, nm.s, path, xtn_for_of(key), e, sizeof e)) all = 0;
            }
            vcol_addon_free(was); free(path);
        }
        free(ks); free(vs);
        if (x < 0 || d.node[x].t != WJ_OBJ) all = 0;                  /* not JSON: it stays where it is */
        wj_free(&d);
        if (all) { char *to = vu_join(at, ".taken"); (void)v9_rename_replace(at, to); free(to); }
    }
    pthread_mutex_unlock(&xtn_mu);
    free(at); free(p);
}
/* the program that is switched on; *out NULL: it is off */
static int xtn_choice(const XtnKind *k, char **out, char *err, size_t errlen) {
    char *dir = NULL, *p = NULL; int state = 0; *out = NULL;
    int rc = xtn_settings(&dir, err, errlen);
    if (!rc) { xtn_take_over(dir); if (vcol_addon_program(dir, xtn_entry(k), xtn_for(k), &state, &p, err, errlen)) rc = VU_E_DATA; }
    if (!rc && state == 1 && p) *out = v9_strdup(p);
    vcol_addon_free(p); free(dir);
    return rc;
}
static int xtn_choose(const XtnKind *k, const char *path, char *err, size_t errlen) {      /* NULL: off */
    char *dir = NULL;
    int rc = xtn_settings(&dir, err, errlen);
    if (!rc) { xtn_take_over(dir); if (vcol_addon_program_set(dir, xtn_entry(k), path, xtn_for(k), err, errlen)) rc = VU_E_IO; }
    free(dir);
    return rc;
}
/* before every use */
static int xtn_use(const XtnKind *k, char **out, char *err, size_t errlen) {
    int rc = xtn_choice(k, out, err, errlen); if (rc) return rc;
    if (!*out) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s is not switched on. Vcol does not come with it: whoever has it, or gets it from %s, switches it on with {\"do\":\"on\"}", k->name, k->site);
    if ((rc = xtn_ok(*out, err, errlen))) { free(*out); *out = NULL; }
    return rc;
}

/* ================================================================ a folder for one run */

typedef struct { char id[17], *dir; } XtnRoom;
static int xtn_home(int make, char **out, char *err, size_t errlen) { char *c = NULL; const int rc = vos_dir(VOS_CACHE, make, &c, err, errlen); if (rc) return rc; *out = vu_path(c, "external"); free(c); return make && v9_mkdir_own(*out) && errno != EEXIST ? VU_SYS(*out) : VU_OK; }
static void xtn_clear(const char *path, int deep) {                   /* only what lies in it; links go, and what they lead to stays */
    V9Stat st; if (sys_is_link(path)) { (void)v9_unlink(path); return; }
    if (v9_stat(path, &st)) return;
    if (!V9_ISDIR(st.st_mode)) {
#ifdef _WIN32
        (void)_chmod(path, _S_IREAD | _S_IWRITE);
#endif
        (void)v9_unlink(path); return;
    }
    char **l = NULL;
#ifndef _WIN32
    if ((st.st_mode & 0700) != 0700) (void)chmod(path, 0700);         /* a folder that somebody has closed */
#endif
    const int64_t n = deep < 400 ? sys_names(path, &l) : 0;
    for (int64_t k = 0; k < n; k++) { if (strcmp(l[k], ".") && strcmp(l[k], "..")) { char *p = vu_path(path, l[k]); xtn_clear(p, deep + 1); free(p); } free(l[k]); }
    free(l);
#ifdef _WIN32
    (void)_rmdir(path);
#else
    (void)rmdir(path);
#endif
}
static void xtn_leave(XtnRoom *r) { if (r->dir) xtn_clear(r->dir, 0); free(r->dir); memset(r, 0, sizeof *r); }
static int xtn_enter(XtnRoom *r, char *err, size_t errlen) {          /* CACHE/external/ID with in, out, home and tmp */
    static const char *const part[] = {"in", "out", "home", "tmp"}; char *home = NULL, **l = NULL; uint8_t b[8]; memset(r, 0, sizeof *r);
    int rc = xtn_home(1, &home, err, errlen); if (rc) { free(home); return rc; }
    const int64_t n = sys_names(home, &l), now = vu_now_ms();
    for (int64_t k = 0; k < n; k++) { if (strlen(l[k]) == 16 && lkc_id(l[k])) { V9Stat st; char *p = vu_path(home, l[k]); if (!v9_stat(p, &st) && now - (int64_t)st.st_mtime * 1000 > XTN_OLD_MS) xtn_clear(p, 0); free(p); } free(l[k]); }
    free(l);
    if (v9_random_bytes(b, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    else {
        for (int k = 0; k < 8; k++) snprintf(r->id + 2 * k, 3, "%02x", b[k]);
        r->dir = vu_path(home, r->id); if (v9_mkdir_own(r->dir)) { rc = VU_SYS(r->dir); free(r->dir); r->dir = NULL; }      /* one that is there already is not ours */
        for (int k = 0; k < 4 && !rc; k++) { char *p = vu_path(r->dir, part[k]); if (v9_mkdir_own(p)) rc = VU_SYS(p); free(p); }
    }
    if (rc) xtn_leave(r);
    free(home); return rc;
}
static char *xtn_at(const XtnRoom *r, const char *part, const char *name) { char *d = vu_path(r->dir, part), *p = name ? vu_path(d, name) : d; if (name) free(d); return p; }
/* {"do":"close","id"}: what `view` has made goes */
static int xtn_close(LpOpt *q, WJBuf *o) {
    const char *id = lp_text(q, "id"); char *home = NULL, *dir; int rc = q->rc; if (rc) return rc;
    if (!id || strlen(id) != 16 || !lkc_id(id)) return lp_bad(q, "id", "one that 'view' gave");
    if ((rc = xtn_home(0, &home, q->err, q->errlen))) return rc;
    dir = vu_path(home, id); xtn_clear(dir, 0); V9Stat st; const int there = !v9_stat(dir, &st); free(home); free(dir);
    if (there) return vu_fail(q->err, q->errlen, VU_E_BUSY, "something still has a file of %s open", id);
    vu_f(o, "{\"id\":\"%s\",\"closed\":true}", id); return VU_OK;
}
/* the result, which appears under its name at once or not at all */
static int xtn_put(const char *from, const char *to, int replace, char *err, size_t errlen) {
    V9Stat st; if (v9_stat(from, &st) || !V9_ISREG(st.st_mode) || !st.st_size) return vu_fail(err, errlen, VU_E_DATA, "nothing came out of it");
    return vu_copy(from, to, replace ? VU_REPLACE : VU_CREATE, err, errlen);
}
static int xtn_target(const char *to, int replace, char *err, size_t errlen) {      /* asked before the long work */
    if (vu_is_vcol(to) == 1) return vu_fail(err, errlen, VU_E_ARG, "%s: that is a file of Vcol, and is not replaced this way", to);
    return vu_exists(to) == 1 && !replace ? vu_fail(err, errlen, VU_E_EXISTS, "%s: it is there already ('replace' puts the new one in its place)", to) : VU_OK;
}
static int xtn_source(const char *path, char **real, char *err, size_t errlen) {
    V9Stat st; if (!(*real = mde_real(path))) return VU_SYS(path);
    const int rc = v9_stat(*real, &st) ? VU_SYS(path) : !V9_ISREG(st.st_mode) ? vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path) : vu_is_vcol(*real) == 1 ? vu_fail(err, errlen, VU_E_ARG, "%s: a file of Vcol is not for other programs", path) : VU_OK;
    if (rc) { free(*real); *real = NULL; }
    return rc;
}

/* ================================================================ running it */

typedef struct { const char **v; char **mine; uint32_t n, m; } XtnArgs;      /* mine: those to be freed */
static void xtn_arg(XtnArgs *a, const char *s) { a->v = (const char **)edit_xrealloc(a->v, (a->n + 2) * sizeof *a->v); a->v[a->n++] = s; a->v[a->n] = NULL; }
static void xtn_args(XtnArgs *a, const char *const *s) { while (*s) xtn_arg(a, *s++); }
static void xtn_mine(XtnArgs *a, char *s) { a->mine = (char **)edit_xrealloc(a->mine, (a->m + 1) * sizeof *a->mine); a->mine[a->m++] = s; xtn_arg(a, s); }
static void xtn_num(XtnArgs *a, const char *before, int64_t n, const char *behind) { char t[100]; const int l = snprintf(t, sizeof t, "%s%lld%s", before, (long long)n, behind); xtn_mine(a, vu_dup(t, (size_t)l)); }
static void xtn_args_free(XtnArgs *a) { for (uint32_t k = 0; k < a->m; k++) free(a->mine[k]); free(a->mine); free(a->v); memset(a, 0, sizeof *a); }

/* in: a file that it reads as its input, NULL: nothing. heard: what it writes to its output, piece by piece; not 0: enough, it is ended. done, total: how far it is, for whoever started this work (v9_step) */
typedef struct { const char *in; int (*heard)(void *ctx, const uint8_t *p, size_t n); void *ctx; uint64_t limit_ms, done, total; const char *reads[4]; int nreads; const char *writes[2]; int nwrites; int formula; uint32_t memory; } XtnRun;      /* reads: files it may read besides its room, such as the film it is given by name; writes: folders it may change besides its room (the profile of utils/addons/hosts/office); formula: all locks, whatever the owner lets go for viewers; memory: MiB, 0: 2048 */
static int xtn_into(void *ctx, const uint8_t *p, size_t n) { WJBuf *b = (WJBuf *)ctx; if (b->n + n > 64u << 20) return 1; wjb_put(b, p, n); return 0; }

/* what it may know of the environment. Its home and its folder for temporary files are its own, and the way to the network leads nowhere: files can name pictures that lie elsewhere, and whoever put them there would hear of it */
static char **xtn_env(const XtnRoom *r) {
    static const char *const keep[] = {"PATH", "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "SystemRoot", "SystemDrive", "windir", "ComSpec", "PATHEXT", "ProgramData", "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "CommonProgramFiles", "CommonProgramFiles(x86)", "CommonProgramW6432", "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE"};
    static const char *const set[] = {"LANG=C.UTF-8", "LC_ALL=C.UTF-8", "SAL_USE_VCLPLUGIN=svp", "http_proxy=http://127.0.0.1:9", "https_proxy=http://127.0.0.1:9", "all_proxy=http://127.0.0.1:9", "no_proxy="};
    static const char *const home[] = {"HOME=", "USERPROFILE=", "APPDATA=", "LOCALAPPDATA=", "XDG_CONFIG_HOME=", "XDG_CACHE_HOME=", "XDG_DATA_HOME="}, *const temp[] = {"TMPDIR=", "TMP=", "TEMP="};
    const size_t nk = sizeof keep / sizeof *keep, ns = sizeof set / sizeof *set, nh = sizeof home / sizeof *home, nt = sizeof temp / sizeof *temp; char **e = (char **)edit_xcalloc((nk + ns + nh + nt + 1) * sizeof *e), *h = xtn_at(r, "home", NULL), *t = xtn_at(r, "tmp", NULL); size_t n = 0;
    for (size_t k = 0; k < nk; k++) { const char *v = getenv(keep[k]); if (v) { char *a = vu_join(keep[k], "="); e[n++] = vu_join(a, v); free(a); } }
    for (size_t k = 0; k < ns; k++) e[n++] = vu_dup(set[k], strlen(set[k]));
    for (size_t k = 0; k < nh; k++) e[n++] = vu_join(home[k], xtn_plain(h));
    for (size_t k = 0; k < nt; k++) e[n++] = vu_join(temp[k], xtn_plain(t));
    free(h); free(t); return e;
}
/* the end of what it said on its error output, as one line */
static void xtn_said(const XtnRoom *r, char *out, size_t room) {
    char *f = xtn_at(r, "tmp", "said"), no[8]; uint8_t *p = NULL; uint64_t n = 0; size_t k = 0; *out = 0;
    if (!vu_get_file(f, 16u << 20, &p, &n, no, sizeof no)) {
        while (n && p[n - 1] <= ' ') n--;
        uint64_t from = n > room - 1 ? n - (room - 1) : 0; while (from < n && (p[from] & 0xC0) == 0x80) from++;      /* not from the middle of a character */
        for (; from < n; from++) out[k++] = p[from] < 32 || p[from] == 127 ? ' ' : (char)p[from];
        out[k] = 0;
    }
    free(p); free(f);
}
enum { XTN_WELL, XTN_LATE, XTN_STOPPED, XTN_ENOUGH };
#ifdef _WIN32
static void xtn_word(WJBuf *b, const char *s) {                       /* as programs of Windows take their line apart: \ counts only in front of a quote */
    size_t back = 0; if (b->n) vu_s(b, " ");
    vu_s(b, "\""); for (; *s; s++) { if (*s == '\\') back++; else { if (*s == '"') for (back++; back; back--) vu_s(b, "\\"); back = 0; } wjb_put(b, s, 1); }
    while (back--) vu_s(b, "\\");
    vu_s(b, "\"");
}
static int xtn_order(const void *a, const void *b) { return _wcsicmp(*(wchar_t *const *)a, *(wchar_t *const *)b); }
static int xtn_go(const XtnRoom *r, const char *const *argv, char **env, XtnRun *w, int *code, int *how, char *err, size_t errlen) {
    WJBuf l = {NULL, 0, 0}; for (int k = 0; argv[k]; k++) xtn_word(&l, xtn_plain(argv[k])); wjb_put(&l, "", 1);
    size_t n = 0, room = 1; while (env[n]) n++;
    wchar_t **e = (wchar_t **)edit_xcalloc((n + 1) * sizeof *e), *line = lkw_wide((const char *)l.p), *prog = lkw_wide(argv[0]), *all, *z; for (size_t k = 0; k < n; k++) { e[k] = lkw_wide(env[k]); room += wcslen(e[k]) + 1; }
    qsort(e, n, sizeof *e, xtn_order); z = all = (wchar_t *)edit_xcalloc((room + 1) * sizeof *all); for (size_t k = 0; k < n; k++) { const size_t m = wcslen(e[k]) + 1; memcpy(z, e[k], m * sizeof *z); z += m; free(e[k]); } free(e);
    char *f = xtn_at(r, "tmp", "said"), *d = xtn_at(r, "tmp", NULL); wchar_t *said = lkw_wide(f), *dir = lkw_wide(xtn_plain(d)), *in = w->in ? lkw_wide(w->in) : NULL; free(f); free(d);
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE}; HANDLE h[3], from = NULL, job = CreateJobObjectW(NULL, NULL); JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim; STARTUPINFOEXW s; PROCESS_INFORMATION p; SIZE_T size = 0; int rc = VU_OK, ready = 0;
    memset(&lim, 0, sizeof lim); memset(&s, 0, sizeof s); memset(&p, 0, sizeof p); h[1] = NULL;
    h[0] = CreateFileW(in ? in : L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, OPEN_EXISTING, 0, NULL); h[2] = CreateFileW(said, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, NULL);
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; s.StartupInfo.cb = sizeof s; InitializeProcThreadAttributeList(NULL, 1, 0, &size); s.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)edit_xcalloc(size);
    if (h[0] == INVALID_HANDLE_VALUE || h[2] == INVALID_HANDLE_VALUE || !job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim) || !CreatePipe(&from, &h[1], &sa, 1u << 16) || !SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0)
        || !(ready = InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &size) != 0) || !UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, h, sizeof h, NULL, NULL)) rc = vu_fail(err, errlen, VU_E_OTHER, "%s cannot be prepared (error %lu)", argv[0], GetLastError());
    s.StartupInfo.dwFlags = STARTF_USESTDHANDLES; s.StartupInfo.hStdInput = h[0]; s.StartupInfo.hStdOutput = h[1]; s.StartupInfo.hStdError = h[2];
    /* it stands still until it is in the job */
    if (!rc && !CreateProcessW(prog, line, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, all, dir, &s.StartupInfo, &p)) rc = vu_fail(err, errlen, VU_E_OTHER, "%s cannot be started (error %lu)", argv[0], GetLastError());
    if (!rc && !AssignProcessToJobObject(job, p.hProcess)) { rc = vu_fail(err, errlen, VU_E_OTHER, "%s cannot be held together with what it starts", argv[0]); TerminateProcess(p.hProcess, 1); }
    if (ready) DeleteProcThreadAttributeList(s.lpAttributeList);
    free(s.lpAttributeList); if (h[0] != INVALID_HANDLE_VALUE) CloseHandle(h[0]); if (h[1]) CloseHandle(h[1]); if (h[2] != INVALID_HANDLE_VALUE) CloseHandle(h[2]);
    if (!rc) {
        uint8_t *b = (uint8_t *)edit_xmalloc(1u << 16); const uint64_t start = sys_mono_ms(); DWORD c = 1; *how = XTN_WELL; ResumeThread(p.hThread);
        for (;;) {
            DWORD there = 0, got = 0; const int gone = WaitForSingleObject(p.hProcess, 0) == WAIT_OBJECT_0;      /* asked first: what it wrote last is read behind that */
            while (*how == XTN_WELL && PeekNamedPipe(from, NULL, 0, NULL, &there, NULL) && there && ReadFile(from, b, there < 1u << 16 ? there : 1u << 16, &got, NULL) && got) { if (w->heard && w->heard(w->ctx, b, got)) *how = XTN_ENOUGH; if (v9_step(w->done, w->total)) *how = XTN_STOPPED; }
            if (gone || *how != XTN_WELL) break;
            if (v9_step(w->done, w->total)) *how = XTN_STOPPED; else if (sys_mono_ms() - start > w->limit_ms) *how = XTN_LATE; else WaitForSingleObject(p.hProcess, 30);
        }
        if (*how == XTN_WELL) GetExitCodeProcess(p.hProcess, &c);
        TerminateJobObject(job, 1); WaitForSingleObject(p.hProcess, 5000); *code = (int)c; free(b);
    }
    if (p.hThread) CloseHandle(p.hThread);
    if (p.hProcess) CloseHandle(p.hProcess);
    if (from) CloseHandle(from);
    if (job) CloseHandle(job);
    free(l.p); free(line); free(prog); free(all); free(said); free(dir); free(in); return rc;
}
#else
static int xtn_go(const XtnRoom *r, const char *const *argv, char **env, XtnRun *w, int *code, int *how, char *err, size_t errlen) {
    posix_spawn_file_actions_t f; posix_spawnattr_t at; sigset_t none, all; pid_t pid = 0; int p[2]; short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP;      /* a group of its own: with it goes all that it started */
#ifdef __APPLE__
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;                             /* nothing else that is open goes over */
#endif
    if (pipe(p)) return VU_SYS("a pipe");
    for (int k = 0; k < 2; k++) {                                     /* not one of 0, 1 and 2, which the program gets: they are free when the one around us has closed them */
        const int n = fcntl(p[k], F_DUPFD_CLOEXEC, 3), e = errno; close(p[k]); if (n < 0) { close(p[1 - k]); errno = e; return VU_SYS("a pipe"); }
        p[k] = n;
    }
    char *said = xtn_at(r, "tmp", "said"); sigemptyset(&none); sigfillset(&all); sigdelset(&all, SIGKILL); sigdelset(&all, SIGSTOP); posix_spawn_file_actions_init(&f); posix_spawnattr_init(&at);
    posix_spawn_file_actions_addopen(&f, 0, w->in ? w->in : "/dev/null", O_RDONLY, 0); posix_spawn_file_actions_adddup2(&f, p[1], 1); posix_spawn_file_actions_addopen(&f, 2, said, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    posix_spawnattr_setflags(&at, flags); posix_spawnattr_setpgroup(&at, 0); posix_spawnattr_setsigmask(&at, &none); posix_spawnattr_setsigdefault(&at, &all);
    const int bad = posix_spawn(&pid, argv[0], &f, &at, (char *const *)(uintptr_t)argv, env);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&at); close(p[1]); free(said);
    if (bad) { close(p[0]); return vu_fail(err, errlen, VU_E_OTHER, "%s cannot be started: %s", argv[0], strerror(bad)); }
    uint8_t *b = (uint8_t *)edit_xmalloc(1u << 16); const uint64_t start = sys_mono_ms(); int open = 1, over = 0; *how = XTN_WELL; *code = 0;
    while (!over && *how == XTN_WELL) {
        if (open) {
            struct pollfd q = {p[0], POLLIN, 0}; const int is = poll(&q, 1, 100);
            if (is > 0) { const ssize_t n = read(p[0], b, 1u << 16); if (n > 0) { if (w->heard && w->heard(w->ctx, b, (size_t)n)) *how = XTN_ENOUGH; } else if (!n || errno != EINTR) open = 0; }
            else if (!is) { siginfo_t s; memset(&s, 0, sizeof s); over = !waitid(P_PID, (id_t)pid, &s, WEXITED | WNOHANG | WNOWAIT) && s.si_pid == pid; }      /* gone, although something it started still holds the pipe */
        } else {                                                      /* WNOWAIT: its number stays taken until the rest of the group has ended */
            siginfo_t s; memset(&s, 0, sizeof s); const int no = waitid(P_PID, (id_t)pid, &s, WEXITED | WNOHANG | WNOWAIT); over = no ? errno != EINTR : s.si_pid == pid; if (!over) v9_sleep_ms(20);
        }
        if (over || *how != XTN_WELL) break;
        if (v9_step(w->done, w->total)) *how = XTN_STOPPED; else if (sys_mono_ms() - start > w->limit_ms) *how = XTN_LATE;
    }
    kill(-pid, SIGKILL);
    int st = 0; pid_t was; while ((was = waitpid(pid, &st, 0)) < 0 && errno == EINTR) {}
    if (was == pid) *code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);      /* else the program around us does not want to know of children: then what came out has to say it */
    close(p[0]); free(b); return VU_OK;
}
#endif
/* LibreOffice and ffmpeg run behind the locks of utils/addons/work.c (.dmp/design/addon-office-ffmpeg.md section 4): their room is all they may write; their own folder and what they are given
 * they may read; no network, LibreOffice only sockets of this computer for its own pipe. A lock that cannot be set: it does not start, unless the owner let that lock go for it in addon.json
 * ("limits": {"locks": "all-but-.."}). Others (git, compilers) have their own ways. *wrapped: the words for the launcher, NULL when it is none of the two */
#if defined(__linux__)
#include <sys/un.h>
/* LibreOffice makes its pipe in /tmp (when access() says it may write there, which the locks do not change; TMPDIR does not move it). Behind the locks it may make it there (sock=/tmp),
 * not remove it. So Vcol removes, outside the locks, what is left: only sockets of this account named like that pipe, and only when nothing answers on them. A LibreOffice of the user that
 * runs answers, so its pipe stays */
static void xtn_office_pipes(void) {
    DIR *d = opendir("/tmp"); if (!d) return;
    struct dirent *e; const uid_t me = getuid();
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "OSL_PIPE_", 9) || !strstr(e->d_name, "SingleOfficeIPC_")) continue;
        struct sockaddr_un u; memset(&u, 0, sizeof u); u.sun_family = AF_UNIX;
        if (snprintf(u.sun_path, sizeof u.sun_path, "/tmp/%s", e->d_name) >= (int)sizeof u.sun_path) continue;
        struct stat s; if (lstat(u.sun_path, &s) || !S_ISSOCK(s.st_mode) || s.st_uid != me) continue;
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (fd < 0) continue;
        const int dead = connect(fd, (struct sockaddr *)&u, sizeof u) && errno == ECONNREFUSED; close(fd);
        if (dead) unlink(u.sun_path);
    }
    closedir(d);
}
#else
static void xtn_office_pipes(void) {}
#endif
static const char *xtn_entry_named(const char *name) { return !strcmp(name, "LibreOffice") ? "office" : !strcmp(name, "FFmpeg") || !strcmp(name, "ffprobe") ? "ffmpeg" : NULL; }
static char *xtn_root(const char *prog) {                             /* the folder that the program comes with: LibreOffice/program/.. , Name.app, or where it lies */
    char buf[PATH_MAX + 1]; if (!v9_realpath(prog, buf)) return NULL; char *real = vu_dup(buf, strlen(buf));
    for (char *s = strrchr(real, '/'); s && s != real; s = strrchr(real, '/')) { if (s - real > 4 && !strncmp(s - 4, ".app", 4)) { *s = 0; return real; } *s = 0; if (strstr(real, ".app/")) continue; const char *b = strrchr(real, '/'); if (b && !strcmp(b + 1, "program")) { char *u = strrchr(real, '/'); if (u && u != real) *u = 0; } return real; }
    return real;
}
static int xtn_wrap(const XtnRoom *r, const char *name, const char *const *argv, const XtnRun *w, XtnArgs *a, char *err, size_t errlen) {
    const char *entry = xtn_entry_named(name); memset(a, 0, sizeof *a); if (!entry) return VU_OK;
    char *prog = bx_program(), *dir = NULL, e[300]; uint32_t without = 0; int rc = VU_OK;
    if (!prog) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s runs behind the locks that the program vcol sets, and nobody has said where it is (VCOL_BOX)", name);
    if (!w->formula && !xtn_settings(&dir, err, errlen) && vcol_addon_program_locks(dir, entry, &without, e, sizeof e)) without = 0;      /* what cannot be read lets nothing go */
    free(dir);
    char *root = xtn_root(argv[0]), *hold = xtn_at(r, "tmp", "hold");
    xtn_mine(a, prog); xtn_arg(a, "__work"); xtn_mine(a, vu_join("dir=", r->dir)); xtn_mine(a, vu_join("write=", r->dir)); xtn_mine(a, vu_join("hold=", hold));
    if (root) xtn_mine(a, vu_join("read=", root));
    if (!strcmp(entry, "office")) {                                   /* the packages of Linux keep its settings (registry, sofficerc) in /etc/libreoffice, and fonts are set up in /etc/fonts */
        static const char *const etc[] = {"/etc/libreoffice", "/etc/fonts"};
        for (size_t k = 0; k < sizeof etc / sizeof *etc; k++) { V9Stat s; if (!v9_stat(etc[k], &s) && V9_ISDIR(s.st_mode)) xtn_mine(a, vu_join("read=", etc[k])); }
#if defined(__linux__)
        xtn_arg(a, "sock=/tmp");                                      /* its pipe: only a socket may be made there */
#endif
    }
    for (int k = 0; k < w->nreads && k < 4; k++) if (w->reads[k]) xtn_mine(a, vu_join("read=", w->reads[k]));
    for (int k = 0; k < w->nwrites && k < 2; k++) if (w->writes[k]) xtn_mine(a, vu_join("write=", w->writes[k]));
    xtn_num(a, "net=", !strcmp(entry, "office") ? 2 : 0, ""); xtn_num(a, "less=", without != 0, ""); xtn_num(a, "memory=", w->memory ? w->memory : 2048, ""); xtn_num(a, "threads=", 256, ""); xtn_num(a, "parent=", v9_getpid(), "");
    xtn_arg(a, "--"); xtn_args(a, argv); free(root); free(hold);
    return rc;
}
/* runs it to its end. name: how it is called in messages */
/* allowlist.json, denylist.json: name as in XtnKind; argv[0] is the program itself, not yet the launcher */
static int xtn_may(const char *name, const char *program, char *err, size_t errlen) {
    char as[80]; const char *e = !strcmp(name, "LibreOffice") ? "libreoffice" : !strcmp(name, "FFmpeg") || !strcmp(name, "ffprobe") ? "ffmpeg" : !strcmp(name, "Git") || !strcmp(name, "git") ? "git" : NULL;
    if (!e) { snprintf(as, sizeof as, "dev:%s", name); e = as; }
    return vcol_may_start(e, program, err, errlen);
}
static int xtn_run(const XtnRoom *r, const char *name, const char *const *argv, XtnRun *w, char *err, size_t errlen) {
    XtnArgs locked; int rc = xtn_may(name, argv[0], err, errlen); if (rc) return rc;
    rc = xtn_wrap(r, name, argv, w, &locked, err, errlen); if (rc) return rc;
    const int office = xtn_entry_named(name) && !strcmp(xtn_entry_named(name), "office");
    if (office) xtn_office_pipes();
    char **env = xtn_env(r), said[500]; int code = 0, how = XTN_WELL; rc = xtn_go(r, locked.v ? locked.v : argv, env, w, &code, &how, err, errlen);
    /* a new profile: LibreOffice ends with 81 and starts itself again, and that second start finds the pipe of the first, which it could not remove behind the locks. Once more, after cleaning */
    if (office && !rc && how == XTN_WELL && code) { xtn_office_pipes(); code = 0; rc = xtn_go(r, locked.v ? locked.v : argv, env, w, &code, &how, err, errlen); }
    xtn_args_free(&locked);
    if (office) xtn_office_pipes();
    for (size_t k = 0; env[k]; k++) free(env[k]);
    free(env); if (rc) return rc;
    if (how == XTN_STOPPED) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
    if (how == XTN_LATE) return vu_fail(err, errlen, VU_E_LIMIT, "%s was not done after %llu seconds, and was ended ('limit_s' gives it longer)", name, VU_U(w->limit_ms / 1000));
    if (how == XTN_ENOUGH) return vu_fail(err, errlen, VU_E_LIMIT, "%s says more than fits here", name);
    if (!code) return VU_OK;
    xtn_said(r, said, sizeof said); return *said ? vu_fail(err, errlen, VU_E_DATA, "%s: %s", name, said) : vu_fail(err, errlen, VU_E_DATA, "%s ended with an error (%d)", name, code);
}

/* ================================================================ state, on, off: the same for each program */

static int xtn_version(const XtnKind *k, const char *path, const char *ask, char *out, size_t room, char *err, size_t errlen) {      /* its first line. It has to be the program that it is taken for */
    XtnRoom r; WJBuf b = {NULL, 0, 0}; int rc = xtn_enter(&r, err, errlen); if (rc) return rc;
    const char *const v[] = {path, ask, NULL}; XtnRun w; memset(&w, 0, sizeof w); w.heard = xtn_into; w.ctx = &b; w.limit_ms = 60000; rc = xtn_run(&r, k->name, v, &w, err, errlen); xtn_leave(&r);
    if (!rc) {
        size_t n = 0; while (n < b.n && n + 1 < room && b.p[n] && b.p[n] != '\r' && b.p[n] != '\n') { out[n] = (char)b.p[n]; n++; } out[n] = 0;
        if (!strstr(out, k->says) && !(k->also && strstr(out, k->also))) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is not %s", path, k->name);
    }
    free(b.p); return rc;
}
static void xtn_tell(const XtnKind *k, const char *on, const char *version, WJBuf *o) {
    char *found = on ? NULL : xtn_find(k); const char *p = on ? on : found;
    vu_f(o, "{\"name\":\"%s\",\"on\":%s,\"path\":", k->name, on ? "true" : "false"); if (p) vu_q(o, p); else vu_s(o, "null");
    vu_s(o, ",\"version\":"); if (version) vu_q(o, version); else vu_s(o, "null");
    vu_f(o, ",\"site\":\"%s\"}", k->site); free(found);
}
/* state: nothing is started, so the version is told by `on` alone. path of what is off: where it was found. *did 0: it was none of the three */
static int xtn_switch(const XtnKind *k, LpOpt *q, const char *what, const char *ask, WJBuf *o, int *did) {
    char *p = NULL, *err = q->err, said[300]; const size_t errlen = q->errlen; int rc = VU_OK; *did = 1;
    if (!strcmp(what, "state")) { if (!(rc = lp_known(q, q->x, " do ")) && !(rc = xtn_choice(k, &p, err, errlen))) xtn_tell(k, p, NULL, o); }
    else if (!strcmp(what, "off")) { if (!(rc = lp_known(q, q->x, " do ")) && !(rc = xtn_choose(k, NULL, err, errlen))) xtn_tell(k, NULL, NULL, o); }
    else if (!strcmp(what, "on")) {
        if ((rc = lp_known(q, q->x, " do path ")) || (rc = xtn_own(err, errlen))) return rc;
        const char *path = lp_text(q, "path"); if (q->rc) return q->rc;
        if (path && *path != '/' && !(path[0] && path[1] == ':')) return lp_bad(q, "path", "a whole path");
        p = path ? vu_dup(path, strlen(path)) : xtn_find(k);
        if (!p) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s was not found on this computer. Vcol does not come with it and does not fetch it; it is at %s. If it is somewhere else, say 'path'", k->name, k->site);
        if (!(rc = xtn_ok(p, err, errlen)) && !(rc = xtn_version(k, p, ask, said, sizeof said, err, errlen)) && !(rc = xtn_choose(k, p, err, errlen))) xtn_tell(k, p, said, o);
    } else *did = 0;
    free(p); return rc;
}
