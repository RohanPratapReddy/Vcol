/* app.c: vcol app. Part of cmd.c */
#include "../utils/app/app.h"
#include "browse.c"
static void c_app_ready(void *ctx, const char *address) {
    printf("%s\n", address); fflush(stdout);
    if (*(const int *)ctx && !c_browse(address)) c_note("the browser opens. If it does not: this address works once, within 30 seconds, on this computer. Ctrl-C ends it");
    else c_note("open this address in a browser on this computer, within 30 seconds; it counts once. Ctrl-C ends it"); }
static void c_app_said(void *ctx, const char *text) { (void)ctx; c_note("%s", text); }
static int c_app(CArgs *a) {
    char err[512] = "", *own[17]; int open = c_has(a, "browser") || (isatty(1) && !c_has(a, "no-browser"));      /* a script that reads the address opens it itself */
    uint32_t n = 0; WapServe s; int rc = CX_OK;
    memset(&s, 0, sizeof s);
    for (uint32_t k = 0; k < a->n || (!a->n && !k); k++) {            /* of a file its folder */
        const char *p = a->n ? c_path(a->pos[k]) : ".";
        const char *cut = NULL; V9Stat st;
        for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') cut = q;
        own[n++] = !v9_stat(p, &st) && V9_ISDIR(st.st_mode) ? c_dup(p, strlen(p)) : cut ? c_dup(p, (size_t)(cut - p) + (cut == p)) : c_dup(".", 1);
    }
    s.folder = (const char *const *)own; s.nfolder = n; s.stop = &c_stop; s.ready = c_app_ready; s.said = c_app_said; s.ctx = &open; s.idle_ms = (uint32_t)c_num(a, "idle", 0) * 1000;
    if (c_num(a, "port", 0) > 65535) { while (n) free(own[--n]); return c_usage("--port: 1 to 65535"); }
    s.port = (uint16_t)c_num(a, "port", 0);
    static const char *const apps[] = {"databases", "hub", "archive", "files", "versions", "dataset"}; const char *of = c_opt(a, "of"); size_t w = 0;
    while (of && w < sizeof apps / sizeof *apps && strcmp(of, apps[w])) w++;
    if (w == sizeof apps / sizeof *apps) { while (n) free(own[--n]); return c_usage("--of: databases, hub, archive, files, versions or dataset"); }
    s.of = w ? apps[w] : NULL;
    /* when there is a file of users, nobody gets past it: without its key the service does not start */
    VslKey *key = NULL; char *users = NULL;
    int r = vuc_place(&users, err, sizeof err);
    const int is = r ? 0 : vu_exists(users);
    if (is < 0) rc = c_say(is, "%s: it cannot be told whether there are users", users);
    else if (is) { if (!(rc = c_users_key(a, "key", "master-file", "Password of the file of users: ", 0, &key)) && (r = vuc_open(&s.users, key, VUC_OPEN, err, sizeof err))) rc = c_say(r, "%s", err); }
    else if (c_has(a, "key") || c_has(a, "master-file")) rc = c_usage("there is no file of users yet (vcol users init)");
    free(users);
    if (rc) { vsl_key_free(key); while (n) free(own[--n]); return rc; }
    if (!s.of && !wap_real(NULL)) c_note("this program was built without the pages of the app: only a bare page to try the service is there");
    else if (s.users) c_note("the pages of the app have no form to sign in yet: until then nobody gets further with them while there is a file of users");
    c_until_stopped();
    r = wap_serve(&s, err, sizeof err);
    c_stoppable = 0;
    if (r) rc = c_say(r, "%s", err);
    if (s.users && (r = vuc_close(s.users, err, sizeof err)) && !rc) rc = c_say(r, "%s", err);      /* the times of the last sign-ins */
    vsl_key_free(key);
    while (n) free(own[--n]);
    return rc;
}
