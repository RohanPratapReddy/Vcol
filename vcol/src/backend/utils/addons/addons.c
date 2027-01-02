/* addons.c: what the port for add-ons (_safe/addons, in Rust) has to know about this program. Part of vcol.c, which includes it after safe/box.c.
 *
 * The list of add-ons and Vcol's copies of them lie in "addons" below the folder for settings of this account (utils/os/os.h: VCOL_CONFIG_DIR, or as the system does it). A program that runs with the
 * rights of somebody else has no such folder, and so no add-ons. What the owner wants linked stands in addon.json, in the folder of utils/settings/settings.h, which may be another one. */
#include "addons.h"
#include <time.h>

static pthread_mutex_t ad_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { char *launcher; uint32_t asker; int (*ask)(const char *, const char *); int at_end; } ad = {NULL, VCOL_ADDON_PROGRAM, NULL, 0};

void vcol_addons_program(uint32_t asker, const char *launcher, int (*ask)(const char *name, const char *operation)) {
    pthread_mutex_lock(&ad_mu);
    free(ad.launcher);
    ad.launcher = launcher && *launcher ? v9_strdup(launcher) : NULL;
    ad.asker = asker; ad.ask = ask;
    pthread_mutex_unlock(&ad_mu);
}
/* for the threads that write into a pipe whose other end may be gone: there the error is enough */
static void ad_quiet(int fd) {
#ifdef F_SETNOSIGPIPE                                                 /* macOS sends the signal to the program and not to the thread: only the pipe itself can say that it is not wanted */
    if (fd >= 0) fcntl(fd, F_SETNOSIGPIPE, 1);
#endif
    (void)fd;
#ifndef _WIN32
    sigset_t s;
    sigemptyset(&s); sigaddset(&s, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &s, NULL);
#endif
}
static void ad_log(const char *text) { VCOL_LOG_INFO(VCOL_SUB_UTILS, "%s", text); (void)text; }

int vcol_addons_ready(char *err, size_t errlen) {
    char *config = NULL, *folder = NULL, *program = NULL;
    int rc = vos_dir(VOS_CONFIG, 0, &config, err, errlen);
    if (rc) return VCOL_ADDON_NOBODY;
    const size_t n = strlen(config) + sizeof "/addons";
    pthread_mutex_lock(&ad_mu);
    if (ad.launcher) program = v9_strdup(ad.launcher);
    else {                                                           /* the one that also unpacks files from others: vcol_box_program, or VCOL_BOX */
        pthread_mutex_lock(&bx_mu);
        const char *p = bx_prog ? bx_prog : sys_privileged() ? NULL : getenv("VCOL_BOX");
        if (p && *p) program = v9_strdup(p);
        pthread_mutex_unlock(&bx_mu);
    }
    char *settings = NULL, e[300];                                    /* the folder of addon.json (utils/settings/settings.h); none: the registry alone counts */
    if (vcol_settings_dir(0, &settings, NULL, e, sizeof e)) settings = NULL;
    VcolAddonSetup s = {NULL, program, ad.asker, ad_quiet, ad.ask, ad_log, settings};
    const int first = !ad.at_end;
    ad.at_end = 1;
    pthread_mutex_unlock(&ad_mu);
    if ((folder = (char *)malloc(n))) { snprintf(folder, n, "%s/addons", config); s.folder = folder; rc = vcol_addon_setup(&s, err, errlen); }
    else { vu_fail(err, errlen, VU_E_LIMIT, "out of memory"); rc = VCOL_ADDON_IO; }
    if (first) vos_at_end(vcol_addon_end);
    free(folder); free(config); free(program); free(settings);
    return rc;
}
int vcol_addons_code(int why) {
    switch (why) {
    case 0: return VU_OK;
    case VCOL_ADDON_NOBODY: case VCOL_ADDON_UNSUPPORTED: return VU_E_UNSUPPORTED;
    case VCOL_ADDON_NOT_ALLOWED: return VU_E_PERM;
    case VCOL_ADDON_TOO_LARGE: return VU_E_LIMIT;
    case VCOL_ADDON_INVALID: return VU_E_ARG;
    case VCOL_ADDON_IO: return VU_E_IO;
    default: return VU_E_DATA;
    }
}
/* the offset out of the two forms of one moment: no function for it is there on all systems */
void vcol_addons_clock(int64_t *now, int32_t *offset) {
    const time_t t = time(NULL);
    struct tm l, u;
#ifdef _WIN32
    const int bad = localtime_s(&l, &t) || gmtime_s(&u, &t);
#else
    const int bad = !localtime_r(&t, &l) || !gmtime_r(&t, &u);
#endif
    *now = (int64_t)t; *offset = 0;
    if (bad) return;
    const int day = l.tm_year != u.tm_year ? (l.tm_year > u.tm_year ? 1 : -1) : l.tm_yday - u.tm_yday;
    *offset = (int32_t)(day * 1440 + (l.tm_hour - u.tm_hour) * 60 + l.tm_min - u.tm_min);
}

#ifndef VCOL_SAFE_RUST
/* A library that was compiled without the parts in Rust has no port, and so no add-ons: nothing here goes around it. The same as safe/safe.c does for files from others */
static int ad_none(char *err, size_t errlen) { vu_fail(err, errlen, VU_E_UNSUPPORTED, "this library was compiled without the parts in Rust, so it has no add-ons"); return VCOL_ADDON_NOBODY; }
int vcol_addon_setup(const VcolAddonSetup *s, char *err, size_t errlen) { (void)s; return ad_none(err, errlen); }
int vcol_addon_here(uint32_t operation, const char *codec) { (void)operation; (void)codec; return 0; }
VcolAddon *vcol_addon_open(const VcolAddonAsk *a, int *why, char *err, size_t errlen) { (void)a; *why = ad_none(err, errlen); return NULL; }
int vcol_addon_plan(const VcolAddonAsk *a, int *wants, uint32_t *processes, char *err, size_t errlen) { (void)a; (void)wants; (void)processes; return ad_none(err, errlen); }
int vcol_addon_wants(VcolAddon *s) { (void)s; return 2; }
int vcol_addon_packet(VcolAddon *s, double time, int key, int show, const uint8_t *p, uint64_t n, char *err, size_t errlen) { (void)s; (void)time; (void)key; (void)show; (void)p; (void)n; return ad_none(err, errlen); }
int vcol_addon_file(VcolAddon *s, const uint8_t *p, uint64_t n, char *err, size_t errlen) { (void)s; (void)p; (void)n; return ad_none(err, errlen); }
int vcol_addon_search(VcolAddon *s, const uint8_t *model, uint64_t n, const uint8_t *rgb, uint32_t w, uint32_t h, char *err, size_t errlen) { (void)s; (void)model; (void)n; (void)rgb; (void)w; (void)h; return ad_none(err, errlen); }
int vcol_addon_finish(VcolAddon *s, char *err, size_t errlen) { (void)s; return ad_none(err, errlen); }
int vcol_addon_next(VcolAddon *s, int wait, VcolAddonAnswer *out, int *why, char *err, size_t errlen) { (void)s; (void)wait; (void)out; *why = ad_none(err, errlen); return -1; }
void vcol_addon_close(VcolAddon *s) { (void)s; }
void vcol_addon_end(void) {}
void *vcol_addon_look(const char *path, const char *with, const char *conditions, int64_t now, char **out, int *why, char *err, size_t errlen) { (void)path; (void)with; (void)conditions; (void)now; (void)out; *why = ad_none(err, errlen); return NULL; }
int vcol_addon_accept(void *look, int yes, int second, char *err, size_t errlen) { (void)look; (void)yes; (void)second; return ad_none(err, errlen); }
int vcol_addon_tell(int what, const char *name, char **out, char *err, size_t errlen) { (void)what; (void)name; (void)out; return ad_none(err, errlen); }
int vcol_addon_change(int what, const char *name, const char *conditions, int *wider, char *err, size_t errlen) { (void)what; (void)name; (void)conditions; (void)wider; return ad_none(err, errlen); }
int vcol_addon_show(const VcolAddonAsk *a, char **out, char *err, size_t errlen) { (void)a; (void)out; return ad_none(err, errlen); }
void vcol_addon_free(char *s) { (void)s; }
int vcol_lists_may(const char *dir, const char *private_dir, const char *name, const char *program, char *err, size_t errlen) { (void)dir; (void)private_dir; (void)program; vu_fail(err, errlen, VU_E_PERM, "'%s' is not started: this library was compiled without the parts in Rust, which read allowlist.json and denylist.json", name); return VCOL_ADDON_NOT_ALLOWED; }
int vcol_lists_change(const char *dir, const char *private_dir, int what, const char *name, const char *note, int *changed, char *err, size_t errlen) { (void)dir; (void)private_dir; (void)what; (void)name; (void)note; *changed = 0; return ad_none(err, errlen); }
int vcol_lists_show(const char *dir, const char *private_dir, char **out, char *err, size_t errlen) { (void)dir; (void)private_dir; (void)out; return ad_none(err, errlen); }
int vcol_lists_make(const char *dir, int deny, int *made, char *err, size_t errlen) { (void)dir; (void)deny; *made = 0; return ad_none(err, errlen); }
int vcol_addon_program_check(int what, const char *name, const char *options, char **out, char *err, size_t errlen) { (void)what; (void)name; (void)options; (void)out; return ad_none(err, errlen); }
int vcol_addon_program_may(const char *settings, const char *name, const VcolAddonAsk *a, uint32_t *memory, uint32_t *seconds, char *err, size_t errlen) { (void)settings; (void)name; (void)a; *memory = *seconds = 0; return ad_none(err, errlen); }
int vcol_addon_program_locks(const char *settings, const char *name, uint32_t *without, char *err, size_t errlen) { (void)settings; (void)name; *without = 0; return ad_none(err, errlen); }
VcolAddonFn *vcol_addon_fn_find(const char *full, const VcolAddonAsk *a, VcolAddonFnInfo *info, int *why, char *err, size_t errlen) { (void)full; (void)a; (void)info; *why = ad_none(err, errlen); return NULL; }
const char *vcol_addon_fn_default(VcolAddonFn *f, uint32_t input) { (void)f; (void)input; return NULL; }
int vcol_addon_fn_call(VcolAddonFn *f, const uint8_t *p, uint64_t n, uint32_t cols, uint32_t rows, int more, const uint8_t **out, uint64_t *outlen, char *err, size_t errlen) { (void)f; (void)p; (void)n; (void)cols; (void)rows; (void)more; (void)out; (void)outlen; return ad_none(err, errlen); }
void vcol_addon_fn_close(VcolAddonFn *f) { (void)f; }
#endif
