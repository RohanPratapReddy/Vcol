/* linker.c: see linker.h. Part of vcol.c, which includes it behind md, hex, text, docx and pdf, and behind the archive and the file system
 *
 * A copy lies in CACHE/open/ID/files/NAME, and CACHE/open/ID/about says where it comes from and which bytes it had. So everything is known again after a crash, and no list is kept in memory. */
#include "linker.h"
#ifdef _WIN32
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#else
#include <dirent.h>
#include <spawn.h>
#ifdef __APPLE__
#include <CoreServices/CoreServices.h>
#endif
extern char **environ;
#endif

/* ================================================================ names */

/* folders of Windows, which Linux inside Windows puts into PATH: no program of Linux lies there, and every look into them takes a millisecond or more */
static int lkn_far(const char *p, size_t l) {
#ifdef __linux__
    return l >= 6 && !memcmp(p, "/mnt/", 5) && (l == 6 || p[6] == '/') && getenv("WSL_DISTRO_NAME") != NULL;
#else
    (void)p; (void)l; return 0;
#endif
}
static const char *lkn_end(const char *name) { const char *d = strrchr(name, '.'); return d && d != name && d[1] ? d + 1 : ""; }
static int lkn_in(const char *list, const char *w) { const size_t n = strlen(w); for (const char *p = list; n && *p;) { const char *e = strchr(p, ' '); const size_t l = e ? (size_t)(e - p) : strlen(p); if (l == n && !strncasecmp(p, w, n)) return 1; p += l + (e != NULL); } return 0; }
/* opening these means running them */
static int lkn_runs(const char *name) {
    return lkn_in("exe com bat cmd scr pif cpl msi msp mst msc ps1 ps1xml ps2 psc1 psd1 psm1 vb vbe vbs js jse ws wsf wsh wsc hta jar jnlp lnk url inf reg scf sct shb gadget application appref-ms appx appxbundle msix msixbundle desktop sh bash zsh csh ksh fish run bin elf appimage command tool action workflow app pkg mpkg dmg "
                  "deb rpm apk ipa scpt scptd applescript terminal py pyw pyc pl rb php lua ahk xll wll settingcontent-ms library-ms search-ms searchconnector-ms iso img vhd vhdx website webloc fileloc inetloc diagcab chm hlp osd", lkn_end(name));
}
static char *lkn_clean(const char *name) {                            /* a name that every system takes, with nothing of a path in it */
    const char *a = name; for (const char *p = name; *p; p++) if (*p == '/' || *p == '\\') a = p + 1;
    char *o = vu_dup(a, strlen(a)); size_t n = 0; for (const char *p = a; *p; p++) o[n++] = (uint8_t)*p < 32 || *p == 127 || strchr("<>:\"|?*", *p) ? '_' : *p;
    while (n && (o[n - 1] == ' ' || o[n - 1] == '.')) n--;
    o[n] = 0; size_t from = 0; while (o[from] == '.' || o[from] == ' ' || o[from] == '-') from++;      /* no hidden file, and nothing that looks like an option */
    memmove(o, o + from, n - from + 1); n -= from;
    if (n > 120) { const char *e = lkn_end(o); const size_t l = strlen(e); if (l && l < 20) { size_t cut = 118 - l; while (cut && ((uint8_t)o[cut] & 0xC0) == 0x80) cut--; memmove(o + cut + 1, e, l + 1); o[cut] = '.'; } else { size_t cut = 118; while (cut && ((uint8_t)o[cut] & 0xC0) == 0x80) cut--; o[cut] = 0; } }
    char stem[8]; const size_t s = strcspn(o, "."); if (s < sizeof stem) { memcpy(stem, o, s); stem[s] = 0; if (lkn_in("con prn aux nul com1 com2 com3 com4 com5 com6 com7 com8 com9 lpt1 lpt2 lpt3 lpt4 lpt5 lpt6 lpt7 lpt8 lpt9", stem)) { char *q = vu_join("_", o); free(o); o = q; } }
    if (!*o) { free(o); o = vu_dup("file", 4); }
    return o;
}

/* ================================================================ programs of this computer */

typedef struct { char *id, *name, *exec, *icon; int usual; } LkApp;
typedef struct { LkApp *a; uint32_t n; } LkApps;
static void lka_free(LkApps *s) { for (uint32_t k = 0; k < s->n; k++) { free(s->a[k].id); free(s->a[k].name); free(s->a[k].exec); free(s->a[k].icon); } free(s->a); memset(s, 0, sizeof *s); }
static LkApp *lka_add(LkApps *s, const char *id, const char *name) { for (uint32_t k = 0; k < s->n; k++) if (!strcmp(s->a[k].id, id)) return NULL; s->a = (LkApp *)edit_xrealloc(s->a, (s->n + 1) * sizeof *s->a); LkApp *a = &s->a[s->n++]; memset(a, 0, sizeof *a); a->id = vu_dup(id, strlen(id)); a->name = vu_dup(name, strlen(name)); return a; }
#ifndef _WIN32
/* starts a program and does not wait for it. argv[0]: a whole path or a name from PATH. Every argument stays one, whatever is in it */
static int lka_start(const char *const *argv) {
    posix_spawn_file_actions_t f; posix_spawnattr_t at; sigset_t none, all; pid_t pid; short how = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#ifdef POSIX_SPAWN_SETSID
    how |= POSIX_SPAWN_SETSID;                                        /* it goes on when Vcol ends */
#endif
    sigemptyset(&none); sigfillset(&all); sigdelset(&all, SIGKILL); sigdelset(&all, SIGSTOP); posix_spawn_file_actions_init(&f); posix_spawnattr_init(&at);
    for (int k = 0; k < 3; k++) posix_spawn_file_actions_addopen(&f, k, "/dev/null", k ? O_WRONLY : O_RDONLY, 0);
    posix_spawnattr_setflags(&at, how); posix_spawnattr_setsigmask(&at, &none); posix_spawnattr_setsigdefault(&at, &all);
    const int bad = posix_spawnp(&pid, argv[0], &f, &at, (char *const *)(uintptr_t)argv, environ);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&at); return bad;      /* an errno */
}
#endif
#if !defined(_WIN32) && !defined(__APPLE__)
/* Linux and the BSDs: *.desktop files and mimeapps.list, as freedesktop.org describes them */
static char **lkd_dirs(uint32_t *n) {                                 /* the most important one first */
    const char *home = getenv("HOME"), *own = getenv("XDG_DATA_HOME"), *all = getenv("XDG_DATA_DIRS"); char **o = NULL; *n = 0; if (!all || !*all) all = "/usr/local/share:/usr/share";
#define LKD_ADD(s_) (o = (char **)edit_xrealloc(o, (*n + 1) * sizeof *o), o[(*n)++] = (s_))
    if (own && *own == '/') LKD_ADD(vu_dup(own, strlen(own))); else if (home && *home == '/') LKD_ADD(vu_join(home, "/.local/share"));
    for (const char *p = all; *p;) { const size_t l = strcspn(p, ":"); if (l && *p == '/') LKD_ADD(vu_dup(p, l)); p += l + (p[l] == ':'); }
    if (home && *home == '/') { LKD_ADD(vu_join(home, "/.local/share/flatpak/exports/share")); }
    LKD_ADD(vu_dup("/var/lib/flatpak/exports/share", 30)); LKD_ADD(vu_dup("/var/lib/snapd/desktop", 22)); return o;
}
static char *lkd_file(const char *path, uint64_t most) { uint8_t *p = NULL; uint64_t n = 0; char no[8]; return vu_get_file(path, most, &p, &n, no, sizeof no) ? NULL : (char *)p; }      /* a zero byte follows */
static char *lkd_value(const char *text, const char *group, const char *key) {      /* KEY=value in [group]; the text is not changed */
    int in = 0; const size_t g = strlen(group), k = strlen(key);
    for (const char *p = text; p && *p;) {
        const char *e = strchr(p, '\n'); size_t l = e ? (size_t)(e - p) : strlen(p); while (l && (p[l - 1] == '\r' || p[l - 1] == ' ')) l--;
        if (l && *p == '[') in = l == g + 2 && !memcmp(p + 1, group, g) && p[l - 1] == ']';
        else if (in && l > k && !memcmp(p, key, k)) { size_t q = k; while (q < l && p[q] == ' ') q++; if (q < l && p[q] == '=') { q++; while (q < l && p[q] == ' ') q++; return vu_dup(p + q, l - q); } }
        p = e ? e + 1 : NULL;
    }
    return NULL;
}
static int lkd_has(const char *list, const char *w) { const size_t n = strlen(w); for (const char *p = list; p && *p;) { const size_t l = strcspn(p, ";"); if (l == n && !strncasecmp(p, w, n)) return 1; p += l + (p[l] == ';'); } return 0; }
static char *lkd_type(const char *name) {                             /* the type of a name, from the tables of the computer */
    static const struct { const char *end, *type; } known[] = {{"pdf", "application/pdf"}, {"doc", "application/msword"}, {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"}, {"xls", "application/vnd.ms-excel"}, {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"}, {"xlsm", "application/vnd.ms-excel.sheet.macroEnabled.12"},
        {"ppt", "application/vnd.ms-powerpoint"}, {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"}, {"odt", "application/vnd.oasis.opendocument.text"}, {"ods", "application/vnd.oasis.opendocument.spreadsheet"}, {"odp", "application/vnd.oasis.opendocument.presentation"}, {"rtf", "application/rtf"}, {"csv", "text/csv"}, {"tsv", "text/tab-separated-values"},
        {"txt", "text/plain"}, {"md", "text/markdown"}, {"json", "application/json"}, {"html", "text/html"}, {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"}, {"tif", "image/tiff"}, {"tiff", "image/tiff"}, {"heic", "image/heif"}, {"heif", "image/heif"}, {"avif", "image/avif"}, {"jxl", "image/jxl"}, {"psd", "image/vnd.adobe.photoshop"},
        {"svg", "image/svg+xml"}, {"mp4", "video/mp4"}, {"m4v", "video/mp4"}, {"mov", "video/quicktime"}, {"mkv", "video/x-matroska"}, {"webm", "video/webm"}, {"avi", "video/x-msvideo"}, {"wmv", "video/x-ms-wmv"}, {"mpg", "video/mpeg"}, {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"wma", "audio/x-ms-wma"}, {"flac", "audio/flac"}, {"ogg", "audio/ogg"}, {"opus", "audio/ogg"}, {"wav", "audio/x-wav"}, {"zip", "application/zip"}};
    const char *end = lkn_end(name); uint32_t n = 0; char **dir = lkd_dirs(&n), *o = NULL;
    for (uint32_t k = 0; k < n && !o && *end; k++) {
        char *f = vu_join(dir[k], "/mime/globs2"), *t = lkd_file(f, 16u << 20); int best = -1;      /* 50:image/png:*.png */
        for (char *p = t; p && *p;) { char *e = strchr(p, '\n'); if (e) *e = 0; char *a = strchr(p, ':'), *b = a ? strchr(a + 1, ':') : NULL; if (b && *p != '#' && b[1] == '*' && b[2] == '.') { const size_t l = strcspn(b + 3, ":"); if (l == strlen(end) && !strncasecmp(b + 3, end, l) && atoi(p) > best) { best = atoi(p); free(o); o = vu_dup(a + 1, (size_t)(b - a - 1)); } } p = e ? e + 1 : NULL; }
        free(f); free(t);
    }
    for (size_t k = 0; !o && k < sizeof known / sizeof *known; k++) if (!strcasecmp(known[k].end, end)) o = vu_dup(known[k].type, strlen(known[k].type));
    for (uint32_t k = 0; k < n; k++) free(dir[k]);
    free(dir); return o;
}
static int lkd_there(const char *exec) {                              /* is the program itself there? */
    if (*exec == '/') return !access(exec, X_OK);
    const char *path = getenv("PATH"); for (const char *p = path ? path : ""; *p;) { const size_t l = strcspn(p, ":"); if (l && !lkn_far(p, l)) { char *d = vu_dup(p, l), *f = vu_path(d, exec); const int ok = !access(f, X_OK); free(d); free(f); if (ok) return 1; } p += l + (p[l] == ':'); }
    return 0;
}
static void lkd_take(LkApps *s, const char *file, const char *id, const char *type) {      /* one *.desktop file */
    char *t = lkd_file(file, 1u << 20); if (!t) return;
    static const char g[] = "Desktop Entry"; char *mime = lkd_value(t, g, "MimeType"), *kind = lkd_value(t, g, "Type"), *hid = lkd_value(t, g, "Hidden"), *term = lkd_value(t, g, "Terminal"), *exec = lkd_value(t, g, "Exec"), *tr = lkd_value(t, g, "TryExec"), *name = lkd_value(t, g, "Name"), *icon = lkd_value(t, g, "Icon");
    if (exec && name && (!type || (mime && lkd_has(mime, type))) && kind && !strcmp(kind, "Application") && !(hid && !strcmp(hid, "true")) && !(term && !strcmp(term, "true")) && (!tr || !*tr || lkd_there(tr))) { LkApp *a = lka_add(s, id, name); if (a) { a->exec = exec; exec = NULL; a->icon = icon; icon = NULL; } }
    free(t); free(mime); free(kind); free(hid); free(term); free(exec); free(tr); free(name); free(icon);
}
static void lkd_look(LkApps *s, const char *dir, const char *under, const char *type, int deep) {
    char *at = *under ? vu_path(dir, under) : vu_dup(dir, strlen(dir)); DIR *d = opendir(at); struct dirent *e;
    while (d && s->n < 500 && (e = readdir(d)) != NULL) {
        const size_t l = strlen(e->d_name); if (e->d_name[0] == '.') continue;
        char *rel = *under ? vu_path(under, e->d_name) : vu_dup(e->d_name, l);
        if (l > 8 && !strcmp(e->d_name + l - 8, ".desktop")) { char *f = vu_path(dir, rel); for (char *p = rel; *p; p++) if (*p == '/') *p = '-'; lkd_take(s, f, rel, type); free(f); }      /* its id is the path with - for / */
        else if (deep < 3) { char *f = vu_path(at, e->d_name); V9Stat st; if (!v9_stat(f, &st) && V9_ISDIR(st.st_mode)) lkd_look(s, dir, rel, type, deep + 1); free(f); }
        free(rel);
    }
    if (d) closedir(d);
    free(at);
}
static void lkd_lists(char **dir, uint32_t n, const char *type, char ***usual, uint32_t *nu, char **gone) {      /* what the user set: programs that come first, and those taken away */
    const char *home = getenv("HOME"), *conf = getenv("XDG_CONFIG_HOME"); WJBuf no = {NULL, 0, 0}; *usual = NULL; *nu = 0;
    for (uint32_t k = 0; k < n + 2; k++) {
        char *f = k == 0 ? conf && *conf == '/' ? vu_join(conf, "/mimeapps.list") : home ? vu_join(home, "/.config/mimeapps.list") : NULL : k == 1 ? vu_dup("/etc/xdg/mimeapps.list", 22) : vu_join(dir[k - 2], "/applications/mimeapps.list"), *t = f ? lkd_file(f, 4u << 20) : NULL;
        static const char *const part[] = {"Default Applications", "Added Associations", "Removed Associations"};
        for (int i = 0; t && i < 3; i++) { char *w = lkd_value(t, part[i], type); if (w && i == 2) { vu_s(&no, w); vu_s(&no, ";"); } else for (const char *p = w; p && *p;) { const size_t l = strcspn(p, ";"); if (l) { *usual = (char **)edit_xrealloc(*usual, (*nu + 1) * sizeof **usual); (*usual)[(*nu)++] = vu_dup(p, l); } p += l + (p[l] == ';'); } free(w); }
        free(f); free(t);
    }
    wjb_put(&no, "", 1); *gone = (char *)no.p;
}
static int lkd_wsl(void) { return getenv("WSL_DISTRO_NAME") && !access("/mnt/c/Windows/explorer.exe", X_OK); }
static void lka_find(const char *name, char **type, LkApps *s) {
    uint32_t n = 0, nu = 0; char **dir = lkd_dirs(&n), **usual = NULL, *gone = NULL; *type = lkd_type(name); if (lkd_wsl()) { (void)lka_add(s, "system:choose", "Choose a program of Windows"); (void)lka_add(s, "system:usual", "The usual program of Windows"); }
    if (*type && (getenv("DISPLAY") || getenv("WAYLAND_DISPLAY"))) {  /* without a screen there is nothing to open */
        lkd_lists(dir, n, *type, &usual, &nu, &gone); LkApps all = {NULL, 0};
        for (uint32_t u = 0; u < nu; u++) for (uint32_t k = 0; k < n; k++) { char *a = vu_join(dir[k], "/applications/"), *f = vu_join(a, usual[u]); if (!strchr(usual[u], '/')) lkd_take(&all, f, usual[u], NULL); free(a); free(f); }
        if (all.n) all.a[0].usual = 1;
        for (uint32_t k = 0; k < n; k++) { char *a = vu_join(dir[k], "/applications"); lkd_look(&all, a, "", *type, 0); free(a); }
        for (uint32_t k = 0; k < all.n; k++) if (!lkd_has(gone, all.a[k].id) || all.a[k].usual) { LkApp *a = lka_add(s, all.a[k].id, all.a[k].name); if (a) { a->usual = all.a[k].usual; a->exec = all.a[k].exec; all.a[k].exec = NULL; a->icon = all.a[k].icon; all.a[k].icon = NULL; } }
        lka_free(&all);
    }
    for (uint32_t k = 0; k < n; k++) free(dir[k]);
    for (uint32_t k = 0; k < nu; k++) free(usual[k]);
    free(dir); free(usual); free(gone);
}
/* a line Exec= with the file: words, quotes and %f %F %u %U as in the description. What is in the name of the file is never read as part of the line */
static int lkd_run(const LkApp *a, const char *file, char *err, size_t errlen) {
    char *v[64], *url = NULL; uint32_t n = 0; int put = 0, rc; const char *p = a->exec; WJBuf u = {NULL, 0, 0}; vu_s(&u, "file://"); for (const char *c = file; *c; c++) if (isalnum((uint8_t)*c) || strchr("/-_.~", *c)) wjb_put(&u, c, 1); else vu_f(&u, "%%%02X", (uint8_t)*c);
    wjb_put(&u, "", 1); url = (char *)u.p;
    while (*p && n < 62) {
        while (*p == ' ') p++;
        if (!*p) break;
        WJBuf w = {NULL, 0, 0}; int quoted = 0, whole = 1; 
        for (; *p && (quoted || *p != ' '); p++) {
            if (*p == '"') { quoted = !quoted; continue; }
            if (*p == '\\' && p[1]) { p++; if (*p == '\\' && quoted && p[1] && strchr("\"`$\\", p[1])) p++; wjb_put(&w, p, 1); continue; }
            if (*p != '%') { wjb_put(&w, p, 1); continue; }
            p++; if (!*p) break;
            if (*p == '%') wjb_put(&w, "%", 1); else if (*p == 'f' || *p == 'F') { vu_s(&w, file); put = 1; } else if (*p == 'u' || *p == 'U') { vu_s(&w, url); put = 1; } else if (*p == 'c') vu_s(&w, a->name); else if (*p == 'i') { if (a->icon && *a->icon && n < 61) { v[n++] = vu_dup("--icon", 6); vu_s(&w, a->icon); } else whole = 0; } else whole = w.n > 0;      /* %k and old ones: nothing */
        }
        if (!w.n && !whole) { free(w.p); continue; }
        wjb_put(&w, "", 1); v[n++] = (char *)w.p;
    }
    if (!put) v[n++] = vu_dup(file, strlen(file));
    v[n] = NULL; rc = vcol_may_start("open-with", v[0], err, errlen); const int bad = rc ? 0 : n > 1 || !put ? lka_start((const char *const *)v) : EINVAL; if (!rc) rc = bad ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it cannot be started: %s", a->name, strerror(bad)) : VU_OK;
    for (uint32_t k = 0; k < n; k++) free(v[k]);
    free(url); return rc;
}
static int lka_open(const LkApp *a, const char *file, char *err, size_t errlen) {
    if (strncmp(a->id, "system:", 7)) return lkd_run(a, file, err, errlen);
    WJBuf w = {NULL, 0, 0};                                           /* the path as Windows calls it */
    if (!strncmp(file, "/mnt/", 5) && isalpha((uint8_t)file[5]) && file[6] == '/') { vu_f(&w, "%c:", toupper((uint8_t)file[5])); vu_s(&w, file + 6); } else { vu_s(&w, "//wsl.localhost/"); vu_s(&w, getenv("WSL_DISTRO_NAME")); vu_s(&w, file); }
    for (uint64_t k = 0; k < w.n; k++) if (w.p[k] == '/') w.p[k] = '\\';
    wjb_put(&w, "", 1); const char *const pick[] = {"/mnt/c/Windows/System32/rundll32.exe", "shell32.dll,OpenAs_RunDLL", (const char *)w.p, NULL}, *const usual[] = {"/mnt/c/Windows/explorer.exe", (const char *)w.p, NULL};
    { const int no = vcol_may_start("open-with", NULL, err, errlen); if (no) { free(w.p); return no; } }
    const int bad = lka_start(!strcmp(a->id, "system:choose") ? pick : usual); free(w.p); return bad ? vu_fail(err, errlen, VU_E_NOTFOUND, "Windows cannot be asked: %s", strerror(bad)) : VU_OK;
}
#elif defined(__APPLE__)
static char *lkm_text(CFStringRef s) { char t[1024]; return s && CFStringGetCString(s, t, sizeof t, kCFStringEncodingUTF8) ? vu_dup(t, strlen(t)) : NULL; }
static char *lkm_path(CFURLRef u) { char t[PATH_MAX]; return u && CFURLGetFileSystemRepresentation(u, true, (UInt8 *)t, sizeof t) ? vu_dup(t, strlen(t)) : NULL; }
static void lkm_add(LkApps *s, CFURLRef u, int usual) { char *p = lkm_path(u); if (!p) return; const char *cut = strrchr(p, '/'); char *n = vu_dup(cut ? cut + 1 : p, strlen(cut ? cut + 1 : p)); const size_t l = strlen(n); if (l > 4 && !strcmp(n + l - 4, ".app")) n[l - 4] = 0; LkApp *a = lka_add(s, p, n); if (a) a->usual = usual; free(p); free(n); }
/* the newer way to the type of an ending is only there for Objective-C; this one still works */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static void lka_find(const char *name, char **type, LkApps *s) {      /* Launch Services: the id of a program is where it lies */
    CFStringRef e = CFStringCreateWithCString(NULL, lkn_end(name), kCFStringEncodingUTF8), t = e ? UTTypeCreatePreferredIdentifierForTag(kUTTagClassFilenameExtension, e, NULL) : NULL; *type = lkm_text(t);
    CFArrayRef ids = t ? LSCopyAllRoleHandlersForContentType(t, kLSRolesViewer | kLSRolesEditor) : NULL; CFURLRef first = t ? LSCopyDefaultApplicationURLForContentType(t, kLSRolesAll, NULL) : NULL;
    if (first) { lkm_add(s, first, 1); CFRelease(first); }
    for (CFIndex k = 0; ids && k < CFArrayGetCount(ids); k++) { CFArrayRef u = LSCopyApplicationURLsForBundleIdentifier((CFStringRef)CFArrayGetValueAtIndex(ids, k), NULL); if (u && CFArrayGetCount(u)) lkm_add(s, (CFURLRef)CFArrayGetValueAtIndex(u, 0), 0); if (u) CFRelease(u); }
    if (ids) CFRelease(ids);
    if (t) CFRelease(t);
    if (e) CFRelease(e);
}
#pragma clang diagnostic pop
static int lka_open(const LkApp *a, const char *file, char *err, size_t errlen) { const char *const v[] = {"/usr/bin/open", "-a", a->id, file, NULL}; const int no = vcol_may_start("open-with", a->id, err, errlen); if (no) return no; const int bad = lka_start(v); return bad ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it cannot be started: %s", a->name, strerror(bad)) : VU_OK; }
#else
static wchar_t *lkw_wide(const char *s) { const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0); wchar_t *o = (wchar_t *)edit_xcalloc(((size_t)(n > 0 ? n : 0) + 1) * sizeof *o); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, o, n); return o; }
static char *lkw_utf8(const wchar_t *s) { const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL); char *o = (char *)edit_xcalloc((size_t)(n > 0 ? n : 0) + 1); if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s, -1, o, n, NULL, NULL); return o; }
/* the programs that Windows has for an ending. want NULL: all of them into s; else the one with this id opens the file. -> 1: it did */
static int lkw_each(const char *end, LkApps *s, const char *want, const wchar_t *file) {
    IEnumAssocHandlers *e = NULL; IAssocHandler *h = NULL; ULONG got = 0; int did = 0; char *dot = vu_join(".", end); wchar_t *w = lkw_wide(dot); const HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED); free(dot);
    if (*end && SUCCEEDED(SHAssocEnumHandlers(w, ASSOC_FILTER_NONE, &e))) while (!did && e->lpVtbl->Next(e, 1, &h, &got) == S_OK && got) {
        LPWSTR id = NULL, name = NULL;
        if (SUCCEEDED(h->lpVtbl->GetName(h, &id)) && SUCCEEDED(h->lpVtbl->GetUIName(h, &name))) {
            char *i = lkw_utf8(id), *n = lkw_utf8(name);
            if (!want) { LkApp *a = lka_add(s, i, n); if (a) a->usual = h->lpVtbl->IsRecommended(h) == S_OK && s->n == 1; }
            else if (!strcmp(i, want)) { IShellItem *it = NULL; IDataObject *o = NULL; if (SUCCEEDED(SHCreateItemFromParsingName(file, NULL, &IID_IShellItem, (void **)&it)) && SUCCEEDED(it->lpVtbl->BindToHandler(it, NULL, &BHID_DataObject, &IID_IDataObject, (void **)&o))) { did = SUCCEEDED(h->lpVtbl->Invoke(h, o)); o->lpVtbl->Release(o); } if (it) it->lpVtbl->Release(it); }
            free(i); free(n);
        }
        if (id) CoTaskMemFree(id);
        if (name) CoTaskMemFree(name);
        h->lpVtbl->Release(h); h = NULL;
    }
    if (e) e->lpVtbl->Release(e);
    if (SUCCEEDED(com)) CoUninitialize();
    free(w); return did;
}
static void lka_find(const char *name, char **type, LkApps *s) { *type = vu_join(".", lkn_end(name)); (void)lkw_each(lkn_end(name), s, NULL, NULL); (void)lka_add(s, "system:choose", "Choose another program"); (void)lka_add(s, "system:usual", "The usual program"); }
static int lka_open(const LkApp *a, const char *file, char *err, size_t errlen) {
    { const int no = vcol_may_start("open-with", NULL, err, errlen); if (no) return no; }
    wchar_t *w = lkw_wide(file); int ok; for (wchar_t *p = w; *p; p++) if (*p == L'/') *p = L'\\';
    if (!strncmp(a->id, "system:", 7)) ok = (INT_PTR)ShellExecuteW(NULL, !strcmp(a->id, "system:choose") ? L"openas" : L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32; else ok = lkw_each(lkn_end(file), NULL, a->id, w);
    free(w); return ok ? VU_OK : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: it cannot be started", a->name);
}
#endif

/* ================================================================ where the bytes come from, and go back to */

typedef struct { char kind, *file, *in, *column; int64_t row; } LkFrom;      /* t a cell of a table, a archive, d file system */
static void lkf_free(LkFrom *f) { free(f->file); free(f->in); free(f->column); memset(f, 0, sizeof *f); }
static int lkf_big(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_LIMIT, "the file is larger than %llu GB", VU_U(VCOL_LINK_MOST >> 30)); }
typedef struct { int fd; uint64_t at; Sha sha; int bad; } LkSink;
static int lkf_sink(void *who, const uint8_t *p, uint64_t n) { LkSink *s = (LkSink *)who; sha_update(&s->sha, p, n); if (s->at + n > VCOL_LINK_MOST) { s->bad = 2; return 1; } if (s->fd >= 0 && wall(s->fd, p, n, s->at)) { s->bad = 1; return 1; } s->at += n; return 0; }
/* all bytes into fd (-1: only their digest) */
static int lkf_get(const LkFrom *f, int fd, uint8_t sum[32], char *err, size_t errlen) {
    LkSink s; memset(&s, 0, sizeof s); s.fd = fd; sha_init_big(&s.sha); int rc = VU_OK; uint8_t *b = (uint8_t *)edit_xmalloc(1u << 20); const int e0 = errno; errno = 0;
    if (f->kind == 't') {
        W5Many *t = w5set_open(f->file, 2, err, errlen); W5Blob *x = NULL; uint64_t size = 0; int64_t got = 0; int null = 0; if (!t) rc = vu_classify(0, err);
        const int64_t col = t ? w5set_find_name(t, (const uint8_t *)f->column, (uint32_t)strlen(f->column)) : -1;
        if (!rc && col < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no column '%s'", f->file, f->column);
        if (!rc && (uint64_t)f->row >= w5set_rows(t)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no row %lld", f->file, (long long)f->row);
        if (!rc && (null = w5blob_open(t, (uint32_t)col, (uint64_t)f->row, &x, &size, err, errlen)) < 0) rc = vu_classify(0, err);
        if (!rc && null) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no file in this cell");
        while (!rc && (got = w5blob_read(x, b, 1u << 20, err, errlen)) > 0 && !lkf_sink(&s, b, (uint64_t)got)) {}
        if (!rc && got < 0) rc = vu_classify(0, err);
        if (x) w5blob_close(x);
        if (t) w5set_close(t);
    } else if (f->kind == 'a') { Vac *a = NULL; rc = vac_open(f->file, NULL, &a, err, errlen); if (!rc) { rc = vac_show(a, f->in, 0, VAC_NONE, lkf_sink, &s, err, errlen); (void)vac_close(a, NULL, 0); } }
    else { Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; uint64_t got = 0; rc = vfs_open(f->file, &o, &v, err, errlen); if (!rc) { do rc = vfs_read(v, f->in, s.at, b, 1u << 20, &got, err, errlen); while (!rc && got && !lkf_sink(&s, b, got)); (void)vfs_close(v, NULL, 0); } }
    if (s.bad) rc = s.bad == 2 ? lkf_big(err, errlen) : vu_fail(err, errlen, VU_E_IO, "the copy cannot be written: %s", strerror(errno));
    sha_final(&s.sha, sum); free(b); errno = e0; return rc;
}
static int lkf_put(const LkFrom *f, const char *path, char *err, size_t errlen) {      /* the bytes of a file on the disk into that place */
    uint8_t *p = NULL; uint64_t n = 0; int rc;
    if (f->kind == 'a') { Vac *a = NULL; VacOpen o; VacPut it; VacPack pack; VacReport r; VacEntry e; memset(&o, 0, sizeof o); memset(&it, 0, sizeof it); memset(&pack, 0, sizeof pack); memset(&r, 0, sizeof r); o.flags = VAC_WRITE; if ((rc = vac_open(f->file, &o, &a, err, errlen))) return rc; it.path = f->in; it.from = path; if (!(rc = vac_stat(a, f->in, &e, err, errlen))) { it.only_if = 1; it.was = e.content; rc = vac_put(a, &it, 1, &pack, &r, err, errlen); } (void)vac_close(a, NULL, 0); return rc; }
    if ((rc = vu_get_file(path, VCOL_LINK_MOST, &p, &n, err, errlen))) return rc;
    if (f->kind == 'd') { Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); if (!(rc = vfs_open(f->file, &o, &v, err, errlen))) { rc = vfs_put(v, f->in, p, n, err, errlen); if (rc) (void)vfs_close(v, NULL, 0); else rc = vfs_close(v, err, errlen); } free(p); return rc; }
    W5Many *t = w5set_open(f->file, 2, err, errlen); W5In in; W5Keep keep = {NULL, 0, 0}; W5Write w; const uint64_t row = (uint64_t)f->row; const int64_t col = t ? w5set_find_name(t, (const uint8_t *)f->column, (uint32_t)strlen(f->column)) : -1; const uint32_t type = col >= 0 ? w5set_dtype(t, (uint32_t)col) : 0; memset(&in, 0, sizeof in); w5_write_defaults(&w);
    if (!t) { free(p); return vu_classify(0, err); }
    in.name = (const uint8_t *)f->column; in.name_len = (uint32_t)strlen(f->column); in.rows = 1; in.bytes = p; in.ends = &n;
    if (type >= 0xE1 && type <= 0xE6) { in.kind = W5I_FILES; in.arr.code = (int)type; } else if (type == W5T_BYTES) in.kind = W5I_BYTES; else if (type == W5T_TEXT) { in.kind = W5I_TEXT; if (n && !wj_utf8(p, n)) rc = vu_fail(err, errlen, VU_E_DATA, "the column holds texts, and what was saved is no text in UTF-8"); } else rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "column '%s' does not hold files, bytes or texts", f->column);
    w5set_close(t); if (!rc && w5_update_rows(f->file, &row, 1, &in, 1, &w, err, errlen)) rc = vu_classify(0, err);
    w5b_keep_free(&keep); free(p); return rc;
}

/* ================================================================ the copies */

typedef struct { char id[17], *dir, *name, *path; int edit, busy; int64_t since; uint8_t took[32]; LkFrom from; } LkCopy;      /* took: digest of the bytes in the .vcol, as the copy had them */
static void lkc_free(LkCopy *c) { free(c->dir); free(c->name); free(c->path); lkf_free(&c->from); memset(c, 0, sizeof *c); }
static int lkc_home(int make, char **out, char *err, size_t errlen) { char *c = NULL; const int rc = vos_dir(VOS_CACHE, make, &c, err, errlen); if (rc) return rc; *out = vu_path(c, "open"); free(c); return make && v9_mkdir_own(*out) && errno != EEXIST ? VU_SYS(*out) : VU_OK; }
static int lkc_id(const char *id) { for (int k = 0; k < 16; k++) if (!((id[k] >= '0' && id[k] <= '9') || (id[k] >= 'a' && id[k] <= 'f'))) return 0; return !id[16]; }
static void lkc_from(const LkFrom *f, WJBuf *o) {
    vu_s(o, "{\"file\":"); wj_quote((const uint8_t *)f->file, strlen(f->file), 0, o); vu_f(o, ",\"kind\":\"%s\"", f->kind == 't' ? "table" : f->kind == 'a' ? "archive" : "disk");
    if (f->in) { vu_s(o, ",\"entry\":"); wj_quote((const uint8_t *)f->in, strlen(f->in), 0, o); } if (f->column) { vu_s(o, ",\"column\":"); wj_quote((const uint8_t *)f->column, strlen(f->column), 0, o); vu_f(o, ",\"row\":%lld", (long long)f->row); } vu_s(o, "}");
}
static int lkc_write(const LkCopy *c, char *err, size_t errlen) {     /* the file "about" */
    WJBuf o = {NULL, 0, 0}; char *at = vu_path(c->dir, "about"); VuStage s; vu_s(&o, "{\"name\":"); wj_quote((const uint8_t *)c->name, strlen(c->name), 0, &o); vu_f(&o, ",\"edit\":%s,\"since\":%lld,\"took\":\"", c->edit ? "true" : "false", (long long)c->since); hx_hex(c->took, 32, "", "", 1, &o); vu_s(&o, "\",\"from\":"); lkc_from(&c->from, &o); vu_s(&o, "}\n");
    int rc = vu_stage_open(at, &s, err, errlen); if (!rc) { const int fd = v9_open(s.tmp, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); if (fd < 0) rc = VU_SYS(s.tmp); else { if (wall(fd, o.p, o.n, 0)) rc = VU_SYS(s.tmp); if (v9_close_fd(fd) && !rc) rc = VU_SYS(s.tmp); } if (rc) vu_stage_abort(&s); else rc = vu_commit(&s, VU_REPLACE, NULL, 0, err, errlen); }
    free(o.p); free(at); return rc;
}
static char *lkc_text(const WJDoc *d, int64_t obj, const char *key) { const int64_t x = ov_get(d, obj, key); return x >= 0 && d->node[x].t == WJ_STR ? vu_dup(d->text + d->node[x].v.s.a, d->node[x].v.s.b) : NULL; }
static int lkc_read(const char *id, LkCopy *c, char *err, size_t errlen) {
    char *home = NULL, *at; uint8_t *p = NULL; uint64_t n = 0; WJDoc d; memset(c, 0, sizeof *c); int rc = lkc_id(id) ? lkc_home(0, &home, err, errlen) : vu_fail(err, errlen, VU_E_ARG, "'id' is none of 'list'"); if (rc) { free(home); return rc; }
    memcpy(c->id, id, 17); c->dir = vu_path(home, id); free(home); at = vu_path(c->dir, "about"); rc = vu_get_file(at, 1u << 20, &p, &n, err, errlen); free(at); if (rc) { lkc_free(c); return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no open copy %s", id); }
    wj_init(&d); const int64_t x = wj_parse(&d, p, n), f = x >= 0 ? ov_get(&d, x, "from") : -1; char *took = NULL, *kind = NULL;
    if (f >= 0) { const int64_t e = ov_get(&d, x, "edit"), s = ov_get(&d, x, "since"), r = ov_get(&d, f, "row"); c->name = lkc_text(&d, x, "name"); c->edit = e >= 0 && d.node[e].t == WJ_TRUE; c->since = s >= 0 && d.node[s].t == WJ_INT ? d.node[s].v.i : 0; took = lkc_text(&d, x, "took"); kind = lkc_text(&d, f, "kind"); c->from.file = lkc_text(&d, f, "file"); c->from.in = lkc_text(&d, f, "entry"); c->from.column = lkc_text(&d, f, "column"); c->from.row = r >= 0 && d.node[r].t == WJ_INT ? d.node[r].v.i : -1; }
    char *clean = c->name ? lkn_clean(c->name) : NULL; int ok = clean && !strcmp(clean, c->name) && c->from.file && kind && took && strlen(took) == 64; free(clean);
    for (int k = 0; ok && k < 32; k++) { const int a = hx_digit((uint8_t)took[2 * k]), b = hx_digit((uint8_t)took[2 * k + 1]); if (a < 0 || b < 0) ok = 0; else c->took[k] = (uint8_t)(a << 4 | b); }
    if (ok) { c->from.kind = !strcmp(kind, "table") ? 't' : !strcmp(kind, "archive") ? 'a' : 'd'; ok = c->from.kind == 't' ? c->from.column && c->from.row >= 0 : c->from.in != NULL; }
    if (ok) { char *in = vu_path(c->dir, "files"); c->path = vu_path(in, c->name); free(in); } else rc = vu_fail(err, errlen, VU_E_CORRUPT, "the note about the copy %s is damaged; the file itself is in %s", id, c->dir);
    free(took); free(kind); free(p); wj_free(&d); if (rc) lkc_free(c);
    return rc;
}
/* the digest of the copy; busy: it was written a moment ago, or a program has left its mark beside it */
static int lkc_now(LkCopy *c, uint8_t sum[32], char *err, size_t errlen) {
    V9Stat a, b; if (v9_stat(c->path, &a)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: the copy is gone", c->path);
    const int fd = v9_open(c->path, O_RDONLY | O_CLOEXEC | O_BINARY); if (fd < 0) return VU_SYS(c->path);
    Sha s; sha_init_big(&s); uint8_t *p = (uint8_t *)edit_xmalloc(1u << 20); int64_t got; int rc = VU_OK; while ((got = (int64_t)read(fd, p, 1u << 20)) > 0) sha_update(&s, p, (uint64_t)got);
    if (got < 0) rc = VU_SYS(c->path);
    sha_final(&s, sum); v9_close_fd(fd); free(p); if (rc) return rc;
    const MdeFile x = mde_file(&a), y = v9_stat(c->path, &b) ? x : mde_file(&b); c->busy = mde_other(&x, &y) || vu_now_ms() - y.mtime / 1000000 < 1500;
    char *in = vu_path(c->dir, "files"), *lo = vu_join(".~lock.", c->name), *lo2 = vu_join(lo, "#"), *ms = vu_join("~$", c->name), *ms2 = vu_join("~$", strlen(c->name) > 2 ? c->name + 2 : c->name); const char *const mark[] = {lo2, ms, ms2}; for (int k = 0; k < 3; k++) { char *f = vu_path(in, mark[k]); if (vu_exists(f) == 1) c->busy = 1; free(f); }      /* LibreOffice, Microsoft Office */
    free(in); free(lo); free(lo2); free(ms); free(ms2); return VU_OK;
}
static int lkc_state(LkCopy *c, WJBuf *o, char *err, size_t errlen) {
    uint8_t now[32]; char e[200]; const int rc = lkc_now(c, now, e, sizeof e); if (rc && rc != VU_E_NOTFOUND) return vu_fail(err, errlen, rc, "%s", e);
    vu_f(o, "{\"id\":\"%s\",\"name\":", c->id); wj_quote((const uint8_t *)c->name, strlen(c->name), 0, o); vu_s(o, ",\"path\":"); wj_quote((const uint8_t *)c->path, strlen(c->path), 0, o); vu_s(o, ",\"from\":"); lkc_from(&c->from, o);
    vu_f(o, ",\"edit\":%s,\"there\":%s,\"changed\":%s,\"busy\":%s,\"since\":%lld}", c->edit ? "true" : "false", rc ? "false" : "true", !rc && memcmp(now, c->took, 32) ? "true" : "false", c->busy ? "true" : "false", (long long)c->since); return VU_OK;
}
static int lkc_drop(const LkCopy *c, char *err, size_t errlen) {      /* only what lies in its own folder; no link is followed */
    char *in = vu_path(c->dir, "files"), *about = vu_path(c->dir, "about"); VuFile *f = NULL; uint32_t n = 0; int rc = VU_OK;
#ifdef _WIN32
    if (vu_list(in, "*", &f, &n, err, errlen)) n = 0;
    for (uint32_t k = 0; k < n; k++) { char *p = strchr(f[k].path, '/') || strchr(f[k].path, '\\') || strchr(f[k].path, ':') ? vu_dup(f[k].path, strlen(f[k].path)) : vu_path(in, f[k].path); (void)_chmod(p, _S_IREAD | _S_IWRITE); (void)v9_unlink(p); free(p); }
    vu_files_free(f, n); (void)v9_unlink(about); (void)_rmdir(in); if (_rmdir(c->dir)) rc = VU_SYS(c->dir);
#else
    (void)f; (void)n; DIR *d = opendir(in); struct dirent *e; while (d && (e = readdir(d)) != NULL) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { char *p = vu_path(in, e->d_name); (void)unlink(p); free(p); } if (d) closedir(d);
    (void)unlink(about); (void)rmdir(in); if (rmdir(c->dir)) rc = VU_SYS(c->dir);
#endif
    free(in); free(about); return rc;
}

/* ================================================================ the jobs */

static int lkj_apps(LpOpt *q, WJBuf *o) {
    const char *name = lp_text(q, "name"); LkApps s = {NULL, 0}; char *type = NULL; if (q->rc || !name) return q->rc ? q->rc : lp_bad(q, "name", "the name of a file");
    char *w = *name == '.' ? vu_join("file", name) : vu_dup(name, strlen(name)); if (lkn_runs(w)) { free(w); return vu_fail(q->err, q->errlen, VU_E_PERM, "%s: opening such a file means running it, so it is not opened", name); }
    lka_find(w, &type, &s); vu_s(o, "{\"type\":"); if (type) vu_q(o, type); else vu_s(o, "null"); vu_s(o, ",\"apps\":["); for (uint32_t k = 0; k < s.n; k++) { vu_s(o, k ? ",{\"id\":" : "{\"id\":"); vu_q(o, s.a[k].id); vu_s(o, ",\"name\":"); vu_q(o, s.a[k].name); vu_f(o, ",\"usual\":%s}", s.a[k].usual ? "true" : "false"); }
    vu_s(o, "]}"); free(type); free(w); lka_free(&s); return VU_OK;
}
static int lkj_start(const char *file, const char *app, char *err, size_t errlen) {      /* only a program that `apps` names */
    LkApps s = {NULL, 0}; char *type = NULL; int rc = vu_fail(err, errlen, VU_E_ARG, "'app' is none of the programs that 'apps' names for this file"); lka_find(file, &type, &s); for (uint32_t k = 0; k < s.n; k++) if (!strcmp(s.a[k].id, app)) { rc = lka_open(&s.a[k], file, err, errlen); break; } free(type); lka_free(&s); return rc;
}
static int lkj_open(LpOpt *q, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; const char *app = lp_text(q, "app"), *as = lp_text(q, "name"), *path = lp_text(q, "path"), *file = lp_text(q, "file"), *column = lp_text(q, "column"), *arc = lp_text(q, "archive"), *disk = lp_text(q, "disk"), *entry = lp_text(q, "entry"); const int64_t row = lp_in(q, q->x, "row", -1, 0, INT64_MAX); const int edit = lp_flag(q, "edit"); int rc = q->rc;
    if (rc) return rc;
    if (!app) return lp_bad(q, "app", "one of the programs that 'apps' names");
    if ((path != NULL) + (file != NULL) + (arc != NULL) + (disk != NULL) != 1) return vu_fail(err, errlen, VU_E_ARG, "one of path, file, archive and disk");
    if (path) {
        V9Stat st; char *real = mde_real(path); if (!real) return VU_SYS(path);
        if (v9_stat(real, &st)) rc = VU_SYS(path); else if (!V9_ISREG(st.st_mode)) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path); else if (lkn_runs(real)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: opening such a file means running it, so it is not opened", path);
        if (!rc && !(rc = lkj_start(real, app, err, errlen))) { vu_s(o, "{\"id\":null,\"path\":"); wj_quote((const uint8_t *)real, strlen(real), 0, o); vu_s(o, ",\"copy\":false}"); }
        free(real); return rc;
    }
    if (file ? !column || row < 0 : !entry) return vu_fail(err, errlen, VU_E_ARG, file ? "a cell has a column and a row" : "'entry' is missing: which file in it");
    if (file && !as) return lp_bad(q, "name", "a name for the copy, with its ending");
    LkCopy c; memset(&c, 0, sizeof c); c.from.kind = file ? 't' : arc ? 'a' : 'd'; c.from.row = row; c.from.file = mde_real(file ? file : arc ? arc : disk); if (!c.from.file) return VU_SYS(file ? file : arc ? arc : disk);
    if (entry) { c.from.in = vu_dup(entry, strlen(entry)); } if (column) { c.from.column = vu_dup(column, strlen(column)); } c.name = lkn_clean(as ? as : entry); c.edit = edit; c.since = vu_now_ms();
    uint8_t r[8]; char *home = NULL, *in = NULL; int fd = -1; if (lkn_runs(c.name)) rc = vu_fail(err, errlen, VU_E_PERM, "%s: opening such a file means running it, so it is not opened", c.name);
    if (!rc && !(rc = lkc_home(1, &home, err, errlen)) && v9_random_bytes(r, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (!rc) { for (int k = 0; k < 8; k++) snprintf(c.id + 2 * k, 3, "%02x", r[k]); c.dir = vu_path(home, c.id); in = vu_path(c.dir, "files"); c.path = vu_path(in, c.name); if (v9_mkdir_own(c.dir) || v9_mkdir_own(in)) rc = VU_SYS(c.dir); }
    if (!rc && (fd = v9_open(c.path, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, edit ? 0600 : 0400)) < 0) rc = VU_SYS(c.path);
    if (!rc) { rc = lkf_get(&c.from, fd, c.took, err, errlen); if (v9_close_fd(fd) && !rc) rc = VU_SYS(c.path); if (!rc) rc = lkc_write(&c, err, errlen); if (!rc) rc = lkj_start(c.path, app, err, errlen); }
    if (!rc) { vu_f(o, "{\"id\":\"%s\",\"path\":", c.id); wj_quote((const uint8_t *)c.path, strlen(c.path), 0, o); vu_s(o, ",\"copy\":true}"); } else if (c.dir) { char no[200]; (void)lkc_drop(&c, no, sizeof no); }
    free(home); free(in); lkc_free(&c); return rc;
}
static int lkj_list(WJBuf *o, char *err, size_t errlen) {
    char *home = NULL; int rc = lkc_home(0, &home, err, errlen), any = 0; if (rc) return rc;
    vu_s(o, "[");
#ifdef _WIN32
    char *all = vu_path(home, "*"); wchar_t *w = lkw_wide(all); WIN32_FIND_DATAW e; const HANDLE h = FindFirstFileW(w, &e); int go = h != INVALID_HANDLE_VALUE; free(all); free(w);
    for (; go; go = FindNextFileW(h, &e)) { char *name = lkw_utf8(e.cFileName);
#else
    DIR *d = opendir(home); struct dirent *e;
    while (d && (e = readdir(d)) != NULL) { char *name = vu_dup(e->d_name, strlen(e->d_name));
#endif
        LkCopy c; char no[300]; if (strlen(name) == 16 && lkc_id(name) && !lkc_read(name, &c, no, sizeof no)) { const uint64_t had = o->n; if (any) vu_s(o, ","); if (lkc_state(&c, o, no, sizeof no)) o->n = had; else any = 1; lkc_free(&c); }
        free(name);
    }
#ifdef _WIN32
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
#else
    if (d) closedir(d);
#endif
    vu_s(o, "]"); free(home); return VU_OK;
}
static int lkj_one(LpOpt *q, char what, WJBuf *o) {                   /* s state, t take, c close */
    char *err = q->err; const size_t errlen = q->errlen; const char *id = lp_text(q, "id"); const int anyway = what == 't' && lp_flag(q, "anyway"), drop = what == 'c' && lp_flag(q, "drop"); LkCopy c; uint8_t now[32], there[32]; int rc = q->rc; if (rc || !id) return rc ? rc : lp_bad(q, "id", "one that 'list' names");
    if (strlen(id) != 16) return lp_bad(q, "id", "one that 'list' names");
    if ((rc = lkc_read(id, &c, err, errlen))) return rc;
    if (what == 's') rc = lkc_state(&c, o, err, errlen);
    else if (what == 'c') {
        rc = lkc_now(&c, now, err, errlen); if (rc == VU_E_NOTFOUND) rc = VU_OK; else if (!rc && !drop && c.edit && memcmp(now, c.took, 32)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s has changes that were not brought back. 'take' does that, 'drop' throws them away", c.name);
        if (!rc && !(rc = lkc_drop(&c, err, errlen))) vu_f(o, "{\"id\":\"%s\",\"closed\":true}", c.id);
    } else if (!(rc = lkc_now(&c, now, err, errlen))) {
        const int same = !memcmp(now, c.took, 32);
        if (!same && !c.edit) rc = vu_fail(err, errlen, VU_E_PERM, "%s was opened only to look at it", c.name);
        else if (!same && c.busy && !anyway) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: the other program still has it open, or writes it just now", c.name);
        else if (!same) {
            rc = lkf_get(&c.from, -1, there, err, errlen);
            if (rc && anyway && rc == VU_E_NOTFOUND && c.from.kind == 'd') rc = VU_OK; else if (!rc && !anyway && memcmp(there, c.took, 32)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: in the .vcol there is another file by now. 'anyway' puts this one in its place", c.name);
            if (!rc) rc = lkf_put(&c.from, c.path, err, errlen);
            if (!rc) { rc = lkf_get(&c.from, -1, there, err, errlen); if (!rc) { memcpy(c.took, there, 32); rc = lkc_write(&c, err, errlen); } }      /* what is there now, also if the program saved again in between */
        }
        if (!rc) vu_f(o, "{\"id\":\"%s\",\"taken\":%s}", c.id, same ? "false" : "true");
    }
    lkc_free(&c); return rc;
}
int vcol_link(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    static const struct { const char *name, *with; } job[] = {{"apps", " do name "}, {"open", " do app edit name path file column row archive disk entry "}, {"list", " do "}, {"state", " do id "}, {"take", " do id anyway "}, {"close", " do id drop "}};
    LpOpt q; const uint64_t had = out->n; int k = 0, rc = lp_open(&q, ask, n, " do app edit name path file column row archive disk entry id anyway drop ", err, errlen); const char *what = rc ? NULL : lp_text(&q, "do");
    if (!rc && !(rc = q.rc)) {
        while (what && k < 6 && strcmp(what, job[k].name)) k++;
        if (!what || k == 6) rc = lp_bad(&q, "do", "apps, open, list, state, take or close"); else if (!(rc = lp_known(&q, q.x, job[k].with))) rc = k == 0 ? lkj_apps(&q, out) : k == 1 ? lkj_open(&q, out) : k == 2 ? lkj_list(out, err, errlen) : lkj_one(&q, k == 3 ? 's' : k == 4 ? 't' : 'c', out);
    }
    if (rc) out->n = had;
    lp_close(&q); return rc;
}
