/* tui.c: vcol tui: the interface for the terminal. It is a program of its own (apps/terminal), which does everything through commands of this one. Part of cmd.c */

static char *c_here(void) {                                           /* the full path of this program. NULL: the system does not say it */
#if defined(_WIN32)
    wchar_t w[4096]; char p[12288];
    const DWORD n = GetModuleFileNameW(NULL, w, 4096);
    return n && n < 4096 && WideCharToMultiByte(CP_UTF8, 0, w, -1, p, sizeof p, NULL, NULL) ? c_dup(p, strlen(p)) : NULL;
#else
    const char *at = c_program; char *r = at && *at ? realpath(at, NULL) : NULL, *s = r ? c_dup(r, strlen(r)) : NULL;
    free(r);
    return s;
#endif
}
#ifdef _WIN32
static BOOL WINAPI c_tui_keys(DWORD what) { return what == CTRL_C_EVENT || what == CTRL_BREAK_EVENT; }      /* they are for the interface */
static wchar_t *c_tui_wide(const char *s, int quoted) {              /* quoted: as one argument, the way programs of Windows take a line apart */
    WJBuf b = {NULL, 0, 0}; size_t back = 0;
    if (quoted) c_put(&b, "\"");
    for (const char *p = s; *p; p++) { if (quoted && *p == '"') { while (back--) c_put(&b, "\\"); c_put(&b, "\\"); } back = *p == '\\' ? back + 1 : 0; wjb_put(&b, p, 1); }
    if (quoted) { while (back--) c_put(&b, "\\"); c_put(&b, "\""); }
    wjb_put(&b, "", 1);
    const int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)b.p, -1, NULL, 0); wchar_t *w = (wchar_t *)c_get((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, (const char *)b.p, -1, w, n); free(b.p);
    return w;
}
#define C_TUI "vcol-tui.exe"
#else
#define C_TUI "vcol-tui"
#endif
static int c_tui(CArgs *a) {
    const char *arg[8]; int n = 0;
    char *me = c_here(), *beside = NULL;
    if (me) {
        size_t k = strlen(me); V9Stat st;
        while (k && !C_SLASH(me[k - 1])) k--;
        beside = (char *)c_get(k + sizeof C_TUI);
        memcpy(beside, me, k); memcpy(beside + k, C_TUI, sizeof C_TUI);
        if (v9_stat(beside, &st) || !V9_ISREG(st.st_mode)) { free(beside); beside = NULL; }
    }
    arg[n++] = beside ? beside : C_TUI;                               /* else where the system looks for programs */
    if (c_has(a, "ask")) arg[n++] = "--ask";
    if (c_has(a, "look")) arg[n++] = "--look";
    if (c_has(a, "plain")) arg[n++] = "--plain";
    if (a->n) { arg[n++] = "--"; arg[n++] = a->pos[0]; }
    arg[n] = NULL;
    { char e[600] = ""; const int no = vcol_may_start("tui", arg[0], e, sizeof e); if (no) { free(beside); free(me); return c_say(no, "%s", e); } }
    fflush(stdout); fflush(stderr);
#ifdef _WIN32
    wchar_t *w[8]; intptr_t r;
    _putenv_s("VCOL_COMMANDS", "plain");                              /* as below */
    if (me) { wchar_t *v = c_tui_wide(me, 0); _wputenv_s(L"VCOL", v); free(v); }
    wchar_t *prog = c_tui_wide(arg[0], 0);
    for (int k = 0; k < n; k++) w[k] = c_tui_wide(arg[k], 1);
    w[n] = NULL;
    SetConsoleCtrlHandler(c_tui_keys, TRUE);
    r = _wspawnvp(_P_WAIT, prog, (const wchar_t *const *)w);
    const int e = errno;
    SetConsoleCtrlHandler(c_tui_keys, FALSE);
    for (int k = 0; k < n; k++) free(w[k]);
    free(prog); free(beside); free(me);
    if (r >= 0) return (int)r;
    errno = e;
#else
    if (me) setenv("VCOL", me, 1);
    setenv("VCOL_COMMANDS", "plain", 1);                              /* the interface reads what vcol ls writes, whatever ls is called in commands.json */
    execvp(arg[0], (char *const *)(uintptr_t)arg);                    /* comes back only when it cannot be started */
    const int e = errno;
    free(beside); free(me);
    errno = e;
#endif
    if (errno == ENOENT) return c_say(VU_E_NOTFOUND, "%s is not there. It is a program of its own (apps/terminal): put it beside vcol, or into a folder of PATH", C_TUI);
    return c_say(VU_E_IO, "%s cannot be started: %s", C_TUI, strerror(errno));
}
