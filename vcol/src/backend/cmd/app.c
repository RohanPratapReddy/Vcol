/* app.c: vcol app. Part of cmd.c */
#include "../utils/app/app.h"
#include "browse.c"
/* Behind the code the address says what the page shall do first: -oK.HEX: open this file of folder K, -qK.HEX: and its programs, -t: say that there was no program for a window. The page
 * asks the service for the file like for any other, so this gives no right to anything */
typedef struct { int open, tab; WJBuf more; } CApp;
#define C_APP_MORE 1700                                               /* bytes: Windows takes about 2000 for an address */
static void c_app_ready(void *ctx, const char *address) {
    CApp *c = (CApp *)ctx; WJBuf b = {NULL, 0, 0}; int how = CB_NONE;
    c_put(&b, address); if (c->more.n) wjb_put(&b, c->more.p, c->more.n);
    char *url = c_dup((const char *)b.p, b.n); c_put(&b, "-t"); char *without = c_dup((const char *)b.p, b.n); free(b.p);
    printf("%s\n", url); fflush(stdout);
    if (c->open) how = c_browse(url, without, c->tab);
    if (how == CB_WINDOW) c_note("Vcol opens in a window of its own. If it does not: this address works once, within 30 seconds, on this computer. Ctrl-C ends it");
    else if (how == CB_TAB) c_note("the browser opens. If it does not: this address works once, within 30 seconds, on this computer. Ctrl-C ends it");
    else c_note("open this address in a browser on this computer, within 30 seconds; it counts once. Ctrl-C ends it");
    free(url); free(without); }
static void c_app_said(void *ctx, const char *text) { (void)ctx; c_note("%s", text); }
static void c_app_file(CApp *c, uint32_t folder, const char *name) {
    size_t n = strlen(name); int prog = 0;
    if (n > 6 && !strcmp(name + n - 6, ".qvcol")) { prog = 1; n -= 6; }
    else if (!((n > 5 && !strcmp(name + n - 5, ".vcol")) || (n > 6 && !strcmp(name + n - 6, ".vcolx")))) return;
    if (c->more.n + 2 * n + 20 > C_APP_MORE) return;                  /* then it is found on the page "Files" */
    c_putf(&c->more, "-%c%u.", prog ? 'q' : 'o', (unsigned)folder);
    for (size_t k = 0; k < n; k++) c_putf(&c->more, "%02x", (unsigned)(uint8_t)name[k]);
    if (prog) c_put(&c->more, "2e76636f6c");                          /* .vcol */
}
static int c_app(CArgs *a) {
    const char *how = c_has(a, "no-browser") || c_has(a, "browser") || c_has(a, "tab") ? NULL : vcol_setting("app.opens"); if (!how) how = "";      /* settings.json: browser, tab or nothing */
    char err[512] = "", *own[17]; const int none = c_has(a, "no-browser") || *how == 'n'; CApp c = {c_has(a, "browser") || (isatty(1) && !none), c_has(a, "tab") || *how == 't', {NULL, 0, 0}};      /* a script that reads the address opens it itself */
    uint32_t n = 0; WapServe s; int rc = CX_OK;
    memset(&s, 0, sizeof s);
    if (isatty(1) && !none && !*how && !vcol_setting("app.port") && !vcol_setting("app.start") && !c_has(a, "browser") && !c_has(a, "tab") && !c_has(a, "port") && !c_has(a, "idle") && !c_has(a, "key") && !c_has(a, "master-file") && !c_has(a, "of")) {
        const char **path = (const char **)c_get((a->n + 1) * sizeof *path); for (uint32_t k = 0; k < a->n; k++) path[k] = c_path(a->pos[k]);
        path[a->n] = "."; const int gone = c_desk(path, a->n ? a->n : 1); free(path);
        if (!gone) { c_note("Vcol opens in a window of its own (--browser: in a browser instead)"); return CX_OK; }
    }
    for (uint32_t k = 0; k < a->n || (!a->n && !k); k++) {            /* of a file its folder */
        const char *p = a->n ? c_path(a->pos[k]) : ".";
        const char *cut = NULL; V9Stat st;
        for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') cut = q;
        const int dir = !v9_stat(p, &st) && V9_ISDIR(st.st_mode); uint32_t at = 0;
        own[n] = dir ? c_dup(p, strlen(p)) : cut ? c_dup(p, (size_t)(cut - p) + (cut == p)) : c_dup(".", 1);
        while (strcmp(own[at], own[n])) at++;                         /* several files of one folder: it is there once */
        if (at < n) free(own[n]); else n++;
        if (!dir) { const char *name = a->pos[k]; for (const char *q = name; *q; q++) if (*q == '/' || *q == '\\') name = q + 1; c_app_file(&c, at, name); }
    }
    s.folder = (const char *const *)own; s.nfolder = n; s.stop = &c_stop; s.ready = c_app_ready; s.said = c_app_said; s.ctx = &c; s.idle_ms = (uint32_t)c_num(a, "idle", (uint64_t)vcol_setting_num("app.idleSeconds", 0)) * 1000;
    if (c_num(a, "port", 0) > 65535) { free(c.more.p); while (n) free(own[--n]); return c_usage("--port: 1 to 65535"); }
    s.port = (uint16_t)c_num(a, "port", (uint64_t)vcol_setting_num("app.port", 0));
    static const char *const apps[] = {"databases", "hub", "archive", "files", "versions", "dataset"}; const char *of = c_has(a, "of") ? c_opt(a, "of") : vcol_setting("app.start"); size_t w = 0;
    while (of && w < sizeof apps / sizeof *apps && strcmp(of, apps[w])) w++;
    if (w == sizeof apps / sizeof *apps) { free(c.more.p); while (n) free(own[--n]); return c_usage("--of: databases, hub, archive, files, versions or dataset"); }
    s.of = w ? apps[w] : NULL;
    /* when there is a file of users, nobody gets past it: without its key the service does not start */
    VslKey *key = NULL; char *users = NULL;
    int r = vuc_place(&users, err, sizeof err);
    const int is = r ? 0 : vu_exists(users);
    if (is < 0) rc = c_say(is, "%s: it cannot be told whether there are users", users);
    else if (is) { if (!(rc = c_users_key(a, "key", "master-file", "Password of the file of users: ", 0, &key)) && (r = vuc_open(&s.users, key, VUC_OPEN, err, sizeof err))) rc = c_say(r, "%s", err); }
    else if (c_has(a, "key") || c_has(a, "master-file")) rc = c_usage("there is no file of users yet (vcol users init)");
    free(users);
    if (rc) { vsl_key_free(key); free(c.more.p); while (n) free(own[--n]); return rc; }
    if (!s.of && !wap_real(NULL)) c_note("this program was built without the pages of the app: only a bare page to try the service is there");
    else if (s.users) c_note("the pages of the app have no form to sign in yet: until then nobody gets further with them while there is a file of users");
    c_until_stopped();
    r = wap_serve(&s, err, sizeof err);
    c_stoppable = 0;
    if (r) rc = c_say(r, "%s", err);
    if (s.users && (r = vuc_close(s.users, err, sizeof err)) && !rc) rc = c_say(r, "%s", err);      /* the times of the last sign-ins */
    vsl_key_free(key); free(c.more.p);
    while (n) free(own[--n]);
    return rc;
}
