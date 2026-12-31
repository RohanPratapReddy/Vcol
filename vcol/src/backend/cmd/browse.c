/* browse.c: opens an address in the browser of this account, for vcol app only. Part of cmd.c.
 * The address is the one that vcol app has just made itself, http://127.0.0.1:PORT/#CODE, and behind the code which file was named, in hexadecimal digits: nothing else gets here. It is one argument, no shell reads it.
 * A window of its own, without the bars of a browser: Chrome, Edge and Chromium have an option for this (--app). BROWSER names another program, which then gets the address and nothing else.
 * Its answer is not waited for. */
#include <ctype.h>
#ifndef _WIN32
#include <spawn.h>
extern char **environ;
static int c_spawn(const char *const *argv) {
    posix_spawn_file_actions_t f; posix_spawnattr_t at; sigset_t none, all; pid_t pid; short how = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#ifdef POSIX_SPAWN_SETSID
    how |= POSIX_SPAWN_SETSID;                                        /* Ctrl-C ends the service, not the browser */
#endif
    sigemptyset(&none); sigfillset(&all); sigdelset(&all, SIGKILL); sigdelset(&all, SIGSTOP);
    posix_spawn_file_actions_init(&f); posix_spawnattr_init(&at);
    for (int k = 0; k < 3; k++) posix_spawn_file_actions_addopen(&f, k, "/dev/null", k ? O_WRONLY : O_RDONLY, 0);
    posix_spawnattr_setflags(&at, how); posix_spawnattr_setsigmask(&at, &none); posix_spawnattr_setsigdefault(&at, &all);
    const int bad = posix_spawnp(&pid, argv[0], &f, &at, (char *const *)(uintptr_t)argv, environ);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&at); return bad ? -1 : 0;
}
#else
#include <shellapi.h>
#endif
enum { CB_NONE = -1, CB_TAB, CB_WINDOW };                              /* nothing was opened; a normal tab; a window of its own */
static int c_browse_ok(const char *url) {
    if (strncmp(url, "http://127.0.0.1:", 17)) return 0;
    for (const char *p = url; *p; p++) if (!isalnum((uint8_t)*p) && !strchr(":/.#-_", *p)) return 0;
    return 1;
}
#ifdef _WIN32
static int c_shell(const wchar_t *what, const wchar_t *more) {        /* Windows finds these programs by their names; without a message of its own when one is not there */
    SHELLEXECUTEINFOW e; memset(&e, 0, sizeof e); e.cbSize = sizeof e; e.fMask = SEE_MASK_FLAG_NO_UI; e.lpVerb = L"open"; e.lpFile = what; e.lpParameters = more; e.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&e) ? 0 : -1;
}
static int c_window(const char *url) {
    static const wchar_t *const prog[] = {L"chrome.exe", L"msedge.exe", L"chromium.exe"};
    wchar_t w[2100]; size_t n = strlen(url), k; if (n > 2000) return -1;
    wcscpy(w, L"--app="); for (k = 0; k <= n; k++) w[6 + k] = (wchar_t)(uint8_t)url[k];
    for (k = 0; k < sizeof prog / sizeof *prog; k++) if (!c_shell(prog[k], w)) return 0;
    return -1;
}
static int c_tab(const char *url) {
    wchar_t w[2100]; const size_t n = strlen(url); if (n > 2000) return -1;
    for (size_t k = 0; k <= n; k++) w[k] = (wchar_t)(uint8_t)url[k];
    return c_shell(w, NULL);
}
#else
#ifndef __APPLE__
static int c_wsl(void) { return getenv("WSL_DISTRO_NAME") && !access("/mnt/c/Windows/System32/rundll32.exe", X_OK); }      /* then it is a browser of Windows */
#endif
static int c_screen(void) {                                           /* logged in from afar: there is no screen here */
#ifdef __APPLE__
    return 1;
#else
    return c_wsl() || getenv("DISPLAY") || getenv("WAYLAND_DISPLAY");
#endif
}
static int c_window(const char *url) {
#ifdef __APPLE__
    static const char *const prog[] = {"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge", "/Applications/Chromium.app/Contents/MacOS/Chromium", NULL};
#else
    static const char *const here[] = {"google-chrome", "google-chrome-stable", "microsoft-edge", "microsoft-edge-stable", "chromium", "chromium-browser", NULL};
    static const char *const win[] = {"/mnt/c/Program Files/Google/Chrome/Application/chrome.exe", "/mnt/c/Program Files (x86)/Google/Chrome/Application/chrome.exe",
        "/mnt/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe", "/mnt/c/Program Files/Microsoft/Edge/Application/msedge.exe", NULL};
    const char *const *prog = c_wsl() ? win : here;
#endif
    WJBuf b = {NULL, 0, 0}; int rc = -1; c_put(&b, "--app="); c_put(&b, url); char *as = c_dup((const char *)b.p, b.n); free(b.p);
    for (int k = 0; rc && prog[k]; k++) { const char *const v[] = {prog[k], as, NULL}; if (*prog[k] != '/' || !access(prog[k], X_OK)) rc = c_spawn(v); }
    free(as); return rc;
}
static int c_tab(const char *url) {
#ifdef __APPLE__
    const char *const v[] = {"/usr/bin/open", url, NULL};
#else
    const char *const far[] = {"/mnt/c/Windows/System32/rundll32.exe", "url.dll,FileProtocolHandler", url, NULL}; if (c_wsl()) return c_spawn(far);
    const char *const v[] = {"xdg-open", url, NULL};
#endif
    return c_spawn(v);
}
#endif
/* without: the address for a normal tab when there is no program for a window; the page then says why. tab: a normal tab is wanted -> CB_ */
static int c_browse(const char *url, const char *without, int tab) {
    if (!c_browse_ok(url) || !c_browse_ok(without)) return CB_NONE;
    { char e[600] = ""; const char *prog = NULL;
#ifndef _WIN32
      prog = getenv("BROWSER"); if (prog && !*prog) prog = NULL;
#endif
      if (vcol_may_start("browser", prog, e, sizeof e)) { c_note("%s", e); return CB_NONE; } }
#ifndef _WIN32
    const char *own = getenv("BROWSER"); if (own && *own) { const char *const v[] = {own, url, NULL}; return c_spawn(v) ? CB_NONE : CB_TAB; }
    if (!c_screen()) return CB_NONE;
#endif
    if (!tab && !c_window(url)) return CB_WINDOW;
    return c_tab(tab ? url : without) ? CB_NONE : CB_TAB;
}

/* ---- the desktop program (apps/database/src-tauri), when it lies beside this one. The images for Docker have none: there the browser shows the pages. macOS: Vcol.app is opened by itself */
#ifdef _WIN32
#define C_DESK L"vcol-desktop.exe"
static int c_desk_path(wchar_t *out, size_t chars) {                  /* 0: it is there */
    const DWORD n = GetModuleFileNameW(NULL, out, (DWORD)chars); wchar_t *cut = n && n < chars ? wcsrchr(out, L'\\') : NULL;
    if (!cut || (size_t)(cut - out) + 1 + sizeof C_DESK / sizeof *C_DESK > chars) return -1;
    wcscpy(cut + 1, C_DESK); const DWORD how = GetFileAttributesW(out);
    return how == INVALID_FILE_ATTRIBUTES || (how & FILE_ATTRIBUTE_DIRECTORY) ? -1 : 0;
}
static int c_desk(const char *const *path, uint32_t n) {              /* 0: it runs. Names have no quotation marks on Windows; a \ before the last one would take it away */
    wchar_t me[4096], *line = (wchar_t *)c_get(32768 * sizeof *line); size_t at; int rc = -1;
    char e[600]; if (!c_desk_path(me, 4096) && !vcol_may_start("desktop", NULL, e, sizeof e)) {
        at = (size_t)swprintf(line, 32768, L"\"%ls\"", me); rc = 0;
        for (uint32_t k = 0; k < n && !rc; k++) {
            wchar_t w[4096]; const int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path[k], -1, w, 4090);
            if (got <= 1 || at + (size_t)got + 8 > 32768 || wcschr(w, L'"')) { rc = -1; break; }
            if (w[got - 2] == L'\\') { w[got - 1] = L'\\'; w[got] = 0; }
            at += (size_t)swprintf(line + at, 32768 - at, L" \"%ls\"", w);
        }
        STARTUPINFOW s; PROCESS_INFORMATION p; memset(&s, 0, sizeof s); s.cb = sizeof s;
        if (!rc && !CreateProcessW(me, line, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &s, &p)) rc = -1;
        if (!rc) { DWORD code = 0; if (WaitForSingleObject(p.hProcess, 700) == WAIT_OBJECT_0 && GetExitCodeProcess(p.hProcess, &code) && code) rc = -1; CloseHandle(p.hThread); CloseHandle(p.hProcess); }
    }
    free(line); return rc;
}
#elif defined(__linux__)
#include <sys/wait.h>
static int c_desk_path(char *out, size_t room) {
    const ssize_t n = readlink("/proc/self/exe", out, room - 1); if (n <= 0) return -1;
    out[n] = 0; char *cut = strrchr(out, '/'); if (!cut || (size_t)(cut - out) + 14 > room) return -1;
    strcpy(cut + 1, "vcol-desktop"); return access(out, X_OK);
}
static int c_desk(const char *const *path, uint32_t n) {
    char me[4096]; if ((!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) || c_desk_path(me, sizeof me)) return -1;
    { char e[600]; if (vcol_may_start("desktop", me, e, sizeof e)) return -1; }
    const char **v = (const char **)c_get((n + 2) * sizeof *v); v[0] = me; for (uint32_t k = 0; k < n; k++) v[k + 1] = path[k];
    int rc = c_spawn(v), is = 0; free(v);
    for (int k = 0; !rc && k < 14; k++) {                             /* where WebKitGTK is missing it ends at once, and the browser is taken */
        const pid_t was = waitpid(-1, &is, WNOHANG); if (was > 0) { rc = is ? -1 : 0; break; }
        usleep(50000);
    }
    return rc;
}
#else
static int c_desk(const char *const *path, uint32_t n) { (void)path; (void)n; return -1; }
#endif
