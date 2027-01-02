/* settings.c: which config/ counts, and making it (settings.h). Part of vcol.c, which includes it after safe/box.c: the program vcol is known there.
 * What is in addon.json is read and checked by the port in Rust (_safe/addons/src/wishes.rs); here only the folder is found and the files are made. */
#include "settings.h"
#include "../addons/addons.h"

static const char *const vst_files[] = {"settings.json", "addon.json", "commands.json", "allowlist.json", "denylist.json"};
static const char vst_named[] = "settings-at";                        /* in the account's folder: the one that vcol setup has made */

/* may it be taken? NULL: yes; else why not. A folder that others can change could hold an addon.json that starts their programs */
static const char *vst_closed(const char *dir) {
#ifdef _WIN32
    V9Stat st;
    return v9_stat(dir, &st) || !V9_ISDIR(st.st_mode) ? "it is no folder" : NULL;
#else
    struct stat st;
    if (stat(dir, &st)) return "it is not there";
    if (!S_ISDIR(st.st_mode)) return "it is no folder";
    if (st.st_uid != geteuid()) return "it belongs to another account (settings of the administrator for everybody are not built yet)";
    if (st.st_mode & 022) return "other accounts can write into it (chmod go-w repairs that)";
    return NULL;
#endif
}
/* the program vcol: what vcol_box_program was told, or VCOL_BOX. NULL: not known (a program in another language that has not said where vcol is) */
static char *vst_program(void) {
    char *p = NULL;
    pthread_mutex_lock(&bx_mu);
    const char *b = bx_prog ? bx_prog : sys_privileged() ? NULL : getenv("VCOL_BOX");
    if (b && *b) p = v9_strdup(b);
    pthread_mutex_unlock(&bx_mu);
    if (!p) return NULL;
    char full[PATH_MAX + 1];
    char *r = v9_realpath(p, full) ? v9_strdup(full) : NULL;             /* links are followed: the folder is where the program really lies */
    free(p);
    return r;
}
static char *vst_beside(void) {                                       /* .../Vcol/config of the program; NULL: none known */
    char *p = vst_program();
    if (!p) return NULL;
    char *slash = strrchr(p, '/');
#ifdef _WIN32
    char *back = strrchr(p, '\\'); if (back && (!slash || back > slash)) slash = back;
#endif
    char *r = NULL;
    if (slash) { *slash = 0; r = vu_path(*p ? p : "/", "config"); }
    free(p);
    return r;
}
static int vst_is_file(const char *dir, const char *name) { char *p = vu_path(dir, name); const int r = vu_exists(p) == 1; free(p); return r; }
/* the folder named by vcol setup; NULL: none, or it may not be taken (why) */
static char *vst_named_dir(const char *account, const char **why) {
    char *f = vu_path(account, vst_named), *r = NULL; uint8_t *b = NULL; uint64_t n = 0; char e[200];
    *why = NULL;
    if (vu_exists(f) == 1) {
#ifndef _WIN32
        struct stat st;
        if (stat(f, &st) || st.st_uid != geteuid() || (st.st_mode & 022)) *why = "settings-at may be changed by other accounts";
        else
#endif
        if (vu_get_file(f, 8192, &b, &n, e, sizeof e)) *why = "settings-at cannot be read";
        else {
            while (n && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = 0;
            if (!n || memchr(b, 0, (size_t)n) || memchr(b, '\n', (size_t)n)) *why = "settings-at does not hold one folder";
            else r = vu_dup(b, (size_t)n);
        }
    }
    free(b); free(f);
    return r;
}
/* the whole search; passed: JSON of the folders that were passed over, may be NULL */
static int vst_find(int make, char **out, int *how, WJBuf *passed, char *err, size_t errlen) {
    char *d = NULL, *account = NULL; const char *why;
    *out = NULL; if (how) *how = 0;
#define VST_PASS(dir, text) do { if (passed) { if (passed->n > 1) vu_s(passed, ","); vu_s(passed, "{\"folder\":"); (void)wj_quote((const uint8_t *)(dir), strlen(dir), 0, passed); vu_s(passed, ",\"why\":"); (void)wj_quote((const uint8_t *)(text), strlen(text), 0, passed); vu_s(passed, "}"); } } while (0)
    const char *env = sys_privileged() ? NULL : getenv("VCOL_CONFIG_DIR");
    if (env && *env) { int rc = vos_dir(VOS_CONFIG, make, out, err, errlen); if (!rc && how) *how = VCOL_SETTINGS_ENV; return rc; }
    if ((d = vst_beside())) {
        if (!vst_is_file(d, "settings.json")) { { V9Stat st; if (!v9_stat(d, &st) && V9_ISDIR(st.st_mode)) VST_PASS(d, "settings.json is not in it"); } }
        else if ((why = vst_closed(d))) VST_PASS(d, why);
        else { *out = d; if (how) *how = VCOL_SETTINGS_BESIDE; return VU_OK; }
        free(d); d = NULL;
    }
    int rc = vos_dir(VOS_CONFIG, 0, &account, err, errlen);
    if (rc) return rc;
    if ((d = vst_named_dir(account, &why))) {
        const char *no = vst_closed(d);
        if (!no) { free(account); *out = d; if (how) *how = VCOL_SETTINGS_NAMED; return VU_OK; }
        VST_PASS(d, no); free(d);
    } else if (why) VST_PASS(account, why);
    free(account);
    rc = vos_dir(VOS_CONFIG, make, out, err, errlen);
    if (!rc && how) *how = VCOL_SETTINGS_ACCOUNT;
    return rc;
#undef VST_PASS
}
int vcol_settings_dir(int make, char **out, int *how, char *err, size_t errlen) { return vst_find(make, out, how, NULL, err, errlen); }

int vcol_settings_where(char **out, char *err, size_t errlen) {
    static const char *const said[] = {"", "VCOL_CONFIG_DIR", "beside the program", "named by vcol setup", "folder of the account"};
    WJBuf passed = {NULL, 0, 0}, o = {NULL, 0, 0}; char *d = NULL, *own = NULL; int how = 0;
    vu_s(&passed, "[");
    int rc = vst_find(0, &d, &how, &passed, err, errlen);
    vu_s(&passed, "]");
    if (!rc) rc = vos_dir(VOS_CONFIG, 0, &own, err, errlen);
    if (!rc) {
        vu_s(&o, "{\"folder\":"); (void)wj_quote((const uint8_t *)d, strlen(d), 0, &o);
        vu_f(&o, ",\"how\":\"%s\",\"files\":{", said[how > 0 && how < 5 ? how : 0]);
        for (size_t k = 0; k < sizeof vst_files / sizeof *vst_files; k++) vu_f(&o, "%s\"%s\":%s", k ? "," : "", vst_files[k], vst_is_file(d, vst_files[k]) ? "true" : "false");
        vu_s(&o, "},\"passed over\":"); wjb_put(&o, passed.p, passed.n);
        vu_s(&o, ",\"private\":"); (void)wj_quote((const uint8_t *)own, strlen(own), 0, &o);
        vu_s(&o, "}"); wjb_put(&o, "", 1);
        *out = (char *)o.p; o.p = NULL;
    }
    free(o.p); free(passed.p); free(d); free(own);
    return rc;
}

static int vst_make_file(const char *dir, const char *name, const char *text, int *made, char *err, size_t errlen) {      /* never over one that is there */
    char *p = vu_path(dir, name); int rc = VU_OK; *made = 0;
    const int fd = sys_open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600);
    if (fd < 0) { if (errno != EEXIST) rc = VU_SYS(p); }
    else { *made = 1; if (wall(fd, text, strlen(text), 0)) rc = VU_SYS(p); if (v9_close_fd(fd) && !rc) rc = VU_SYS(p); if (rc) (void)v9_unlink(p); }
    free(p); return rc;
}
/* a file from the folder that counted before, when there was one: what was linked stays linked, what was blocked stays blocked */
static int vst_carry(const char *from, const char *name, const char *to, int *made, char *err, size_t errlen) {
    char *a = from ? vu_path(from, name) : NULL; uint8_t *b = NULL; uint64_t n = 0; int rc = VU_OK; *made = 0;
    if (a && vu_exists(a) == 1 && !vu_get_file(a, 4u << 20, &b, &n, err, errlen)) rc = vst_make_file(to, name, (const char *)b, made, err, errlen);
    free(a); free(b); return rc;
}
int vcol_settings_setup(const char *folder, char **out, char *err, size_t errlen) {
    char *base = folder ? v9_strdup(folder) : NULL, *before = NULL, *account = NULL; int rc = VU_OK, named = 0;
    WJBuf made = {NULL, 0, 0}, kept = {NULL, 0, 0}, o = {NULL, 0, 0};
    *out = NULL;
    if (!base) { char *b = vst_beside(); if (b) { base = vu_dup(b, strlen(b) - strlen("/config")); free(b); } }
    if (!base) return vu_fail(err, errlen, VU_E_ARG, "where this program lies is not known here: name the folder, vcol setup FOLDER");
    char *dir = vu_path(base, "config"), *links = vu_path(dir, "links");
    { char e[300]; if (vst_find(0, &before, NULL, NULL, e, sizeof e)) before = NULL; }
    if ((rc = vos_make(dir, err, errlen)) || (rc = vos_make(links, err, errlen))) goto done;
    { const char *why = vst_closed(dir); if (why) { rc = vu_fail(err, errlen, VU_E_PERM, "%s: %s", dir, why); goto done; } }
    vu_s(&made, "["); vu_s(&kept, "[");
    for (size_t k = 0; k < sizeof vst_files / sizeof *vst_files && !rc; k++) {
        int m = 0;
        if (k == 1) {
            if (!(rc = vst_carry(before && strcmp(before, dir) ? before : NULL, "addon.json", dir, &m, err, errlen)) && !m && vcol_addon_json_make(dir, &m, err, errlen)) rc = VU_E_IO;
        } else if (k == 2) { if (!(rc = vst_carry(before && strcmp(before, dir) ? before : NULL, vst_files[k], dir, &m, err, errlen)) && !m && vcol_commands_make(dir, &m, err, errlen)) rc = VU_E_IO;
        } else if (k > 2) { if (!(rc = vst_carry(before && strcmp(before, dir) ? before : NULL, vst_files[k], dir, &m, err, errlen)) && !m && vcol_lists_make(dir, k == 4, &m, err, errlen)) rc = VU_E_IO; }
        else if (!(rc = vst_carry(before && strcmp(before, dir) ? before : NULL, vst_files[k], dir, &m, err, errlen)) && !m && vcol_settings_change(dir, 5, 0, NULL, &m, err, errlen)) rc = VU_E_IO;
        WJBuf *b = m ? &made : &kept; if (b->n > 1) vu_s(b, ","); vu_f(b, "\"%s\"", vst_files[k]);
    }
    vu_s(&made, "]"); vu_s(&kept, "]");
    if (rc) goto done;
    /* other programs of this account (SDKs) find it through the account's folder, unless it is that folder */
    if (!(rc = vos_dir(VOS_CONFIG, 1, &account, err, errlen))) {
        char real_a[PATH_MAX + 1], real_d[PATH_MAX + 1];
        const int same = v9_realpath(account, real_a) && v9_realpath(dir, real_d) && !strcmp(real_a, real_d);
        if (!same) {
            char *f = vu_path(account, vst_named), *t = vu_join(v9_realpath(dir, real_d) ? real_d : dir, "\n");
            (void)v9_unlink(f);
            int m = 0; rc = vst_make_file(account, vst_named, t, &m, err, errlen); named = !rc;
            free(f); free(t);
        }
    }
    if (!rc) {
        vu_s(&o, "{\"folder\":"); (void)wj_quote((const uint8_t *)dir, strlen(dir), 0, &o);
        vu_s(&o, ",\"made\":"); wjb_put(&o, made.p, made.n); vu_s(&o, ",\"kept\":"); wjb_put(&o, kept.p, kept.n);
        vu_f(&o, ",\"named\":%s}", named ? "true" : "false"); wjb_put(&o, "", 1);
        *out = (char *)o.p; o.p = NULL;
    }
done:
    free(o.p); free(made.p); free(kept.p); free(base); free(dir); free(links); free(before); free(account);
    return rc;
}

/* ---- allowlist.json, denylist.json. A program that runs with the rights of somebody else, or for an account without a folder, has only the lists that Vcol came with */
static void vst_two(char **dir, char **own) { char e[300]; *dir = *own = NULL; if (sys_privileged()) return; if (vst_find(0, dir, NULL, NULL, e, sizeof e)) *dir = NULL; if (vos_dir(VOS_CONFIG, 0, own, e, sizeof e)) *own = NULL; }
/* settings.json, "utilities": parts that are switched off. NULL: this one belongs to none */
static const char *vst_part(const char *name) {
    static const char *const w[][2] = {{"libreoffice", "office"}, {"ffmpeg", "media"}, {"git", "git"}, {"mount", "mount"}, {"tui", "terminal"}, {"terminal", "terminal"}, {"desktop", "app"}};
    if (!strncmp(name, "addon:", 6)) return "addons";
    if (!strncmp(name, "dev:", 4)) return "code";
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) if (!strcmp(name, w[k][0])) return w[k][1];
    return NULL;
}
int vcol_utility(const char *part, char *err, size_t errlen) {
    char key[64]; snprintf(key, sizeof key, "utilities.%s", part);
    return sys_setting_on(key, 1) ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "this is switched off: %s is false in settings.json (vcol settings set %s true)", key, key);
}
int vcol_may_start(const char *name, const char *program, char *err, size_t errlen) {
    const char *part = name ? vst_part(name) : NULL; const int off = part ? vcol_utility(part, err, errlen) : VU_OK; if (off) return off;
    char *dir, *own; vst_two(&dir, &own);
    const int why = vcol_lists_may(dir, own, name, program, err, errlen);
    free(dir); free(own); return why ? VU_E_PERM : VU_OK;
}
int vcol_settings_list(int what, const char *name, const char *note, int *changed, char *err, size_t errlen) {
    char *dir = NULL, *own = NULL; int rc = vst_find(1, &dir, NULL, NULL, err, errlen); *changed = 0;
    if (!rc) rc = vos_dir(VOS_CONFIG, 1, &own, err, errlen);
    if (!rc) rc = vcol_addons_code(vcol_lists_change(dir, own, what, name, note, changed, err, errlen));
    free(dir); free(own); return rc;
}
int vcol_settings_lists(char **out, char *err, size_t errlen) {
    char *dir, *own; vst_two(&dir, &own); *out = NULL;
    const int rc = vcol_addons_code(vcol_lists_show(dir, own, out, err, errlen));
    free(dir); free(own); return rc;
}

/* ---- settings.json. Read when the program starts, and again when it has changed the file itself. What was read before stays: other threads may hold its texts */
static VcolSettings *vst_now;
static const char *vst_ask(int var, const char *name) { return vcol_settings_text(__atomic_load_n(&vst_now, __ATOMIC_ACQUIRE), var, name); }
int vcol_settings_start(char *err, size_t errlen) {
    char *dir, *own; VcolSettings *b = NULL; const int in = vlog_inside; vlog_inside = 1;      /* the log asks for its settings: it begins behind this */
    vst_two(&dir, &own); const int rc = vcol_addons_code(vcol_settings_open(dir, &b, err, errlen)); vlog_inside = in;
    free(dir); free(own); if (rc) return rc;
    __atomic_store_n(&vst_now, b, __ATOMIC_RELEASE); sys_settings_from(vst_ask); return VU_OK;
}
/* A program that stays, such as the service: is the file another one than when it was looked at last? Then it is read again. One that cannot be understood, half written perhaps, changes nothing:
 * what was read before still counts, and it is looked at again when it is another one once more. -> 1: it was read again */
int vcol_settings_fresh(void) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static V9Stat was; static int began;
    char *dir, *own, e[1200]; V9Stat st; int is = 0; memset(&st, 0, sizeof st);
    if (!vcol_settings_loaded()) return 0;
    vst_two(&dir, &own); char *f = vu_path(dir, "settings.json"); if (v9_stat(f, &st)) memset(&st, 0, sizeof st);
    free(f); free(dir); free(own);
#if defined(_WIN32)
    const int64_t ns = st.st_mtime_ns, before = was.st_mtime_ns;
#elif defined(__APPLE__)
    const long ns = st.st_mtimespec.tv_nsec, before = was.st_mtimespec.tv_nsec;
#else
    const long ns = st.st_mtim.tv_nsec, before = was.st_mtim.tv_nsec;
#endif
    pthread_mutex_lock(&mu);
    if (!began || st.st_mtime != was.st_mtime || ns != before || st.st_size != was.st_size || st.st_ino != was.st_ino) { was = st; is = began; began = 1; }
    pthread_mutex_unlock(&mu);
    return is && !vcol_settings_start(e, sizeof e);
}
int vcol_settings_loaded(void) { return __atomic_load_n(&vst_now, __ATOMIC_ACQUIRE) != NULL; }
int vcol_settings_put(int what, uint32_t n, const char *const *w, int *changed, char *err, size_t errlen) {
    char *dir = NULL; int rc = vst_find(1, &dir, NULL, NULL, err, errlen); *changed = 0;
    if (!rc) rc = vcol_addons_code(vcol_settings_change(dir, what, n, w, changed, err, errlen));
    if (!rc) rc = vcol_settings_start(err, errlen);
    free(dir); return rc;
}
int vcol_settings_json(const char *only, char **out, char *err, size_t errlen) {
    *out = NULL; if (!vcol_settings_loaded()) { const int rc = vcol_settings_start(err, errlen); if (rc) return rc; }
    return vcol_addons_code(vcol_settings_show(__atomic_load_n(&vst_now, __ATOMIC_ACQUIRE), only ? only : "", out, err, errlen));
}
const char *vcol_setting(const char *key) { return sys_setting(key); }
const char *vcol_setting_var(const char *name) { return sys_env(name); }
int64_t vcol_setting_num(const char *key, int64_t none) { return sys_setting_num(key, none); }
int vcol_setting_on(const char *key, int none) { return sys_setting_on(key, none); }

/* ---- commands.json. Read once, when the program starts; from then on it is only looked at, so every thread may ask */
static VcolBook *vst_book;
static __thread int vst_step;                                         /* a step of an entry runs: "deny" as the default does not hold it, "frozen" does */
static int vst_gate(int use, const void *text, uint64_t n, char *err, size_t errlen) { return vcol_commands_text(vst_book, use, (const uint8_t *)text, (size_t)n, vst_step, err, errlen) ? VU_E_PERM : VU_OK; }
int vcol_commands_start(char *err, size_t errlen) {
    char *dir, *own; VcolBook *b = NULL; vst_two(&dir, &own);
    const int rc = vcol_addons_code(vcol_commands_open(dir, &b, err, errlen));
    free(dir); free(own); if (rc) return rc;
    vcol_commands_close(vst_book); vst_book = b;
    vdb_gate_set(vcol_commands_holds(b, VCMD_SQL) || vcol_commands_holds(b, VCMD_DOC) || vcol_commands_holds(b, VCMD_KEY) ? vst_gate : NULL);
    return VU_OK;
}
int vcol_command_step(int on) { const int was = vst_step; vst_step = on; return was; }
int vcol_command_may(int use, uint32_t n, const char *const *w, int *ask, char *err, size_t errlen) { *ask = 0; return vst_book && vcol_commands_may(vst_book, use, n, w, vst_step, ask, err, errlen) ? VU_E_PERM : VU_OK; }
int vcol_command_is(int use, const char *word, size_t n) { return vst_book && !vst_step && vcol_commands_is(vst_book, use, word, n); }
int vcol_command_plan(int use, uint32_t n, const char *const *w, char **out, char *err, size_t errlen) { *out = NULL; return !vst_book || vst_step ? VU_OK : vcol_addons_code(vcol_commands_plan(vst_book, use, n, w, out, err, errlen)); }
int vcol_command_set(int what, const char *use, const char *name, const char *note, const char *run, int keep_going, const char *known, int *changed, char *err, size_t errlen) {
    char *dir = NULL; int rc = vst_find(1, &dir, NULL, NULL, err, errlen); *changed = 0;
    if (!rc) rc = vcol_addons_code(vcol_commands_change(dir, what, use, name, note, run, keep_going, known, changed, err, errlen));
    free(dir); return rc;
}
int vcol_command_list(const char *known, char **out, char *err, size_t errlen) { *out = NULL; return vst_book ? vcol_addons_code(vcol_commands_show(vst_book, known, out, err, errlen)) : vu_fail(err, errlen, VU_E_ARG, "commands.json was not read"); }
