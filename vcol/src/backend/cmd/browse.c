/* browse.c: opens an address in the browser of this account, for vcol app only. Part of cmd.c.
 * The address is the one that vcol app has just made itself, http://127.0.0.1:PORT/#CODE: nothing from a file ever gets here. It is one argument, no shell reads it.
 * BROWSER names another program; its answer is not waited for. -> 0, or -1: there is none, and the printed address is all */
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
static int c_browse(const char *url) {
    if (strncmp(url, "http://127.0.0.1:", 17)) return -1;
    for (const char *p = url; *p; p++) if (!isalnum((uint8_t)*p) && !strchr(":/.#-_", *p)) return -1;
#ifdef _WIN32
    wchar_t w[300]; size_t n = strlen(url); if (n >= 300) return -1;
    for (size_t k = 0; k <= n; k++) w[k] = (wchar_t)(uint8_t)url[k];
    return (INT_PTR)ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL) > 32 ? 0 : -1;
#else
    const char *own = getenv("BROWSER"); if (own && *own) { const char *const v[] = {own, url, NULL}; return c_spawn(v); }
#ifdef __APPLE__
    const char *const v[] = {"/usr/bin/open", url, NULL}; return c_spawn(v);
#else
    if (getenv("WSL_DISTRO_NAME")) { const char *const v[] = {"/mnt/c/Windows/System32/rundll32.exe", "url.dll,FileProtocolHandler", url, NULL}; if (!access(v[0], X_OK)) return c_spawn(v); }      /* the browser of Windows */
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) return -1;   /* logged in from afar: there is no screen here */
    const char *const v[] = {"xdg-open", url, NULL}; return c_spawn(v);
#endif
#endif
}
