/* external.c: programs of others for versions, run in the way of ../../viewers/external/libreoffice/extern.c (off until the user says so, no shell, a private folder, a limit of time). Part of vcol.c, behind that file and
 * behind fs/. Different here: an end with a small number can be an answer and not an error, and a program can be given more words of the environment. */
#include "external.h"

/* most: up to this number it is no error; *code: which one it was. more: words for the environment, NULL at the end */
static int vxt_run(const XtnRoom *r, const char *name, const char *const *argv, const char *const *more, XtnRun *w, int most, int *code, int *enough, char *err, size_t errlen) {
    { const int no = xtn_may(name, argv[0], err, errlen); if (no) return no; }
    char **env = xtn_env(r), said[700]; size_t n = 0, m = 0; int how = XTN_WELL, c = 0; while (env[n]) n++; while (more && more[m]) m++;
    env = (char **)edit_xrealloc(env, (n + m + 1) * sizeof *env); for (size_t k = 0; k < m; k++) env[n + k] = vu_dup(more[k], strlen(more[k])); env[n + m] = NULL;
    const int rc = xtn_go(r, argv, env, w, &c, &how, err, errlen); for (size_t k = 0; env[k]; k++) free(env[k]);
    free(env); if (code) *code = c;
    if (enough) *enough = how == XTN_ENOUGH;
    if (rc) return rc;
    if (how == XTN_STOPPED) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
    if (how == XTN_LATE) return vu_fail(err, errlen, VU_E_LIMIT, "%s was not done after %llu seconds, and was ended ('limit_s' gives it longer)", name, VU_U(w->limit_ms / 1000));
    if (how == XTN_ENOUGH) return enough ? VU_OK : vu_fail(err, errlen, VU_E_LIMIT, "%s says more than fits here", name);
    if (c <= most) return VU_OK;
    xtn_said(r, said, sizeof said); return *said ? vu_fail(err, errlen, VU_E_DATA, "%s: %s", name, said) : vu_fail(err, errlen, VU_E_DATA, "%s ended with an error (%d)", name, c);
}
#include "git/git.c"
#include "code/code.c"
