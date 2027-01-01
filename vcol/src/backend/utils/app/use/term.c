/* term.c: part of use.c. `vcol tui` of this service in a terminal of its own, seen in the page: nothing else is started, and no shell. Its keys come as Term (37), what it writes goes as pieces of Say.bytes under the number of the question that opened it, and Done says that it has ended.
 * Each has a thread that reads. Where the keys are put, nobody waits: what the program does not take yet is kept, up to a bound */
#ifndef _WIN32
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <spawn.h>
#endif
#define WTM_MOST 8                                                    /* at the same time, for one page */
#define WTM_KEYS (1u << 20)
#define WTM_PIECE 65536
enum { WTM_OPEN = 1, WTM_KEY, WTM_SIZE, WTM_END };
typedef struct WapTerm {
    WapConn *c; uint64_t no, id; pthread_t t; pthread_mutex_t mu; WJBuf keys; int stop, over; uint32_t cols, rows; int sized;      /* mu: keys, stop, over, cols, rows, sized; over: the program has ended, only the thread is to be joined */
#ifdef _WIN32
    HANDLE in, out, prog; void *con;
#else
    int fd, wake[2]; pid_t pid;
#endif
} WapTerm;
static char *wtm_program(void) {                                      /* this program itself. NULL: it was not named, as in a window of its own */
    pthread_mutex_lock(&bx_mu); const char *p = bx_prog ? bx_prog : sys_privileged() ? NULL : getenv("VCOL_BOX"); char *s = p && *p ? v9_strdup(p) : NULL; pthread_mutex_unlock(&bx_mu); return s;
}
static int wtm_said(WapTerm *t, WJBuf *o, const uint8_t *p, uint64_t n) { wap_new(o, t->id); const uint64_t z = pb_open(o, 23); pb_num(o, 2, n); pb_raw(o, 3, p, n); pb_shut(o, z); return wap_out(t->c, o, 0); }
static void wtm_ended(WapTerm *t, WJBuf *o) { pthread_mutex_lock(&t->mu); t->over = 1; pthread_mutex_unlock(&t->mu); (void)wap_done(t->c, o, t->id, 0, NULL); free(o->p); }
#ifdef _WIN32
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
typedef HRESULT(WINAPI *WtmMake)(COORD, HANDLE, HANDLE, DWORD, void **); typedef HRESULT(WINAPI *WtmSize)(void *, COORD); typedef void(WINAPI *WtmShut)(void *);      /* Windows 10 from 1809 on */
static FARPROC wtm_call(const char *name) { return GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name); }
static wchar_t *wtm_wide(const char *s) { const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0); wchar_t *w = (wchar_t *)edit_xcalloc((size_t)(n > 0 ? n : 1) * sizeof *w); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n); return w; }
static void wtm_quote(WJBuf *b, const char *s) {                      /* one argument, the way programs of Windows take a line apart */
    size_t back = 0; if (b->n) vu_s(b, " ");
    vu_s(b, "\""); for (const char *p = s; *p; p++) { if (*p == '"') { while (back--) vu_s(b, "\\"); vu_s(b, "\\"); } back = *p == '\\' ? back + 1 : 0; wjb_put(b, p, 1); }
    while (back--) vu_s(b, "\\");
    vu_s(b, "\"");
}
static void *wtm_run(void *own) {
    WapTerm *t = (WapTerm *)own; WJBuf o = {NULL, 0, 0}; uint8_t *b = (uint8_t *)edit_xmalloc(WTM_PIECE); int gone = 0;
    for (;;) {
        DWORD n = 0, got = 0; const int dead = WaitForSingleObject(t->prog, 0) == WAIT_OBJECT_0;      /* asked first: what it wrote last is still read */
        pthread_mutex_lock(&t->mu); const int stop = t->stop, sized = t->sized; t->sized = 0; const COORD z = {(SHORT)t->cols, (SHORT)t->rows}; WJBuf k = t->keys; memset(&t->keys, 0, sizeof t->keys); pthread_mutex_unlock(&t->mu);
        if (sized) ((WtmSize)(void (*)(void))wtm_call("ResizePseudoConsole"))(t->con, z);
        for (uint64_t at = 0; at < k.n && !stop && !dead; at += got) if (!WriteFile(t->in, k.p + at, (DWORD)(k.n - at), &got, NULL) || !got) break;
        free(k.p); if (stop || gone) TerminateProcess(t->prog, 1);
        if (PeekNamedPipe(t->out, NULL, 0, NULL, &n, NULL) && n) { if (!ReadFile(t->out, b, n < WTM_PIECE ? n : WTM_PIECE, &got, NULL)) break; if (!gone && wtm_said(t, &o, b, got)) gone = 1; continue; }
        if (dead) break;
        Sleep(8);
    }
    free(b); wtm_ended(t, &o); return NULL;
}
static int wtm_start(WapTerm *t, const char *const *arg, char *err, size_t errlen) {
    const WtmMake make = (WtmMake)(void (*)(void))wtm_call("CreatePseudoConsole"); HANDLE in = NULL, out = NULL; const COORD z = {(SHORT)t->cols, (SHORT)t->rows}; SIZE_T n = 0; STARTUPINFOEXW s; PROCESS_INFORMATION p; WJBuf line = {NULL, 0, 0}; memset(&s, 0, sizeof s);
    if (!make) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "this Windows has no terminal for other programs (from Windows 10, 1809 on)");
    if (!CreatePipe(&in, &t->in, NULL, 0)) return vu_fail(err, errlen, VU_E_FULL, "no terminal could be made");
    if (!CreatePipe(&t->out, &out, NULL, 0)) { CloseHandle(in); CloseHandle(t->in); return vu_fail(err, errlen, VU_E_FULL, "no terminal could be made"); }
    const HRESULT made = make(z, in, out, 0, &t->con); CloseHandle(in); CloseHandle(out); if (FAILED(made)) { CloseHandle(t->in); CloseHandle(t->out); return vu_fail(err, errlen, VU_E_FULL, "no terminal could be made"); }
    InitializeProcThreadAttributeList(NULL, 1, 0, &n); s.StartupInfo.cb = sizeof s; s.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)edit_xmalloc(n);
    for (int k = 0; arg[k]; k++) wtm_quote(&line, arg[k]);
    wjb_put(&line, "", 1); wchar_t *w = wtm_wide((const char *)line.p), *prog = wtm_wide(arg[0]);
    const int ok = InitializeProcThreadAttributeList(s.lpAttributeList, 1, 0, &n) && UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, t->con, sizeof t->con, NULL, NULL) && CreateProcessW(prog, w, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &s.StartupInfo, &p);
    free(w); free(prog); free(line.p); free(s.lpAttributeList);
    if (!ok) { ((WtmShut)(void (*)(void))wtm_call("ClosePseudoConsole"))(t->con); CloseHandle(t->in); CloseHandle(t->out); return vu_fail(err, errlen, VU_E_IO, "vcol tui cannot be started"); }
    CloseHandle(p.hThread); t->prog = p.hProcess; return VU_OK;
}
static void wtm_shut(WapTerm *t) { CloseHandle(t->in); CloseHandle(t->out); ((WtmShut)(void (*)(void))wtm_call("ClosePseudoConsole"))(t->con); CloseHandle(t->prog); }
static void wtm_wake(WapTerm *t) { (void)t; }
#else
static void wtm_set(int fd, uint32_t cols, uint32_t rows) { struct winsize w; memset(&w, 0, sizeof w); w.ws_col = (unsigned short)cols; w.ws_row = (unsigned short)rows; (void)ioctl(fd, TIOCSWINSZ, &w); }
static void wtm_wake(WapTerm *t) { while (write(t->wake[1], "", 1) < 0 && errno == EINTR) {} }
static void *wtm_run(void *own) {
    WapTerm *t = (WapTerm *)own; WJBuf o = {NULL, 0, 0}; uint8_t *b = (uint8_t *)edit_xmalloc(WTM_PIECE); int gone = 0, asked = 0, st; uint64_t until = 0; sigset_t all; sigfillset(&all); pthread_sigmask(SIG_BLOCK, &all, NULL);
    for (;;) {
        pthread_mutex_lock(&t->mu); const int stop = t->stop || gone, wants = t->keys.n != 0; if (t->sized) { wtm_set(t->fd, t->cols, t->rows); t->sized = 0; } pthread_mutex_unlock(&t->mu);
        if (stop && !asked) { asked = 1; until = sys_mono_ms() + 2000; kill(-t->pid, SIGHUP); } else if (stop && sys_mono_ms() >= until) kill(-t->pid, SIGKILL);      /* it may put its files in order first */
        struct pollfd p[2] = {{t->fd, (short)(POLLIN | (wants ? POLLOUT : 0)), 0}, {t->wake[0], POLLIN, 0}};
        if (poll(p, 2, stop ? 50 : -1) < 0) { if (errno == EINTR) continue; break; }
        if (p[1].revents) while (read(t->wake[0], b, 256) > 0) {}
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {            /* also after the end: what it wrote last is still there */
            const ssize_t n = read(t->fd, b, WTM_PIECE); if (n > 0) { if (!gone && wtm_said(t, &o, b, (uint64_t)n)) gone = 1; } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) break;      /* EIO: nobody has the other end any more */
        }
        if (p[0].revents & POLLOUT) {
            pthread_mutex_lock(&t->mu); const ssize_t n = write(t->fd, t->keys.p, (size_t)t->keys.n); if (n > 0) { memmove(t->keys.p, t->keys.p + n, (size_t)(t->keys.n - (uint64_t)n)); t->keys.n -= (uint64_t)n; } pthread_mutex_unlock(&t->mu);
        }
    }
    for (int k = 0; waitpid(t->pid, &st, WNOHANG) == 0; k++) { if (k == 0) kill(t->pid, SIGHUP); if (k == 200) kill(t->pid, SIGKILL); usleep(10000); }      /* its terminal is gone; it is this process that waits for it, so the number is still its own */
    free(b); wtm_ended(t, &o); return NULL;
}
static int wtm_start(WapTerm *t, const char *const *arg, char *err, size_t errlen) {
    extern char **environ; char name[256] = ""; uint32_t n = 0, k = 0; while (environ[n]) n++;
    char **env = (char **)edit_xcalloc((n + 3ull) * sizeof *env); for (n = 0; environ[n]; n++) if (strncmp(environ[n], "TERM=", 5) && strncmp(environ[n], "COLORTERM=", 10) && strncmp(environ[n], "LINES=", 6) && strncmp(environ[n], "COLUMNS=", 8)) env[k++] = environ[n];
    env[k++] = (char *)(uintptr_t)"TERM=xterm-256color"; env[k] = (char *)(uintptr_t)"COLORTERM=truecolor"; const char *s = NULL; int bad = (t->fd = posix_openpt(O_RDWR | O_NOCTTY)) < 0;
    if (!bad) { (void)fcntl(t->fd, F_SETFD, FD_CLOEXEC); bad = grantpt(t->fd) || unlockpt(t->fd) || !(s = ptsname(t->fd)) || strlen(s) >= sizeof name; }      /* ptsname: only the thread of the connections of one page comes here; what it says is copied at once */
    if (!bad) { memcpy(name, s, strlen(s) + 1); bad = pipe(t->wake) != 0; }
    if (bad) { if (t->fd >= 0) close(t->fd); free(env); return vu_fail(err, errlen, VU_E_FULL, "no terminal could be made: %s", strerror(errno)); }
    for (int z = 0; z < 2; z++) { (void)fcntl(t->wake[z], F_SETFD, FD_CLOEXEC); (void)fcntl(t->wake[z], F_SETFL, O_NONBLOCK); }
    wtm_set(t->fd, t->cols, t->rows); pid_t pid = 0; int e = ENOTSUP;
#ifdef POSIX_SPAWN_SETSID
    /* a session of its own; the first terminal that it opens becomes the one it is controlled by. No signal of ours is blocked or ignored in it, and nothing that is open here goes over */
    posix_spawn_file_actions_t f; posix_spawnattr_t a; sigset_t none, all; sigemptyset(&none); sigfillset(&all); sigdelset(&all, SIGKILL); sigdelset(&all, SIGSTOP); posix_spawn_file_actions_init(&f); posix_spawnattr_init(&a);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSID; e = posix_spawn_file_actions_addopen(&f, 0, name, O_RDWR, 0);
    if (!e) e = posix_spawn_file_actions_adddup2(&f, 0, 1);
    if (!e) e = posix_spawn_file_actions_adddup2(&f, 0, 2);
#ifdef __APPLE__
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#elif defined(__GLIBC__) && __GLIBC_PREREQ(2, 34)
    if (!e) e = posix_spawn_file_actions_addclosefrom_np(&f, 3);
#else
    long most = sysconf(_SC_OPEN_MAX); if (most < 0 || most > 4096) most = 4096;
    for (int z = 3; z < (int)most && !e; z++) if (fcntl(z, F_GETFD) >= 0) e = posix_spawn_file_actions_addclose(&f, z);
#endif
    posix_spawnattr_setflags(&a, flags); posix_spawnattr_setsigmask(&a, &none); posix_spawnattr_setsigdefault(&a, &all);
    if (!e) e = posix_spawn(&pid, arg[0], &f, &a, (char *const *)(uintptr_t)arg, env);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&a);
#endif
    free(env);
    if (e) { close(t->fd); close(t->wake[0]); close(t->wake[1]); return vu_fail(err, errlen, VU_E_FULL, "vcol tui cannot be started: %s", strerror(e)); }
    t->pid = pid; (void)fcntl(t->fd, F_SETFL, fcntl(t->fd, F_GETFL) | O_NONBLOCK); return VU_OK;
}
static void wtm_shut(WapTerm *t) { close(t->fd); close(t->wake[0]); close(t->wake[1]); }
#endif
static void wtm_free(WapTerm **at) { WapTerm *t = *at; *at = NULL; pthread_mutex_lock(&t->mu); t->stop = 1; pthread_mutex_unlock(&t->mu); wtm_wake(t); pthread_join(t->t, NULL); wtm_shut(t); pthread_mutex_destroy(&t->mu); if (t->keys.n) OPENSSL_cleanse(t->keys.p, (size_t)t->keys.n); free(t->keys.p); free(t); }
static void wtm_end(WapTerm **all) {                                  /* the page has gone. All are asked before one is waited for */
    for (int k = 0; k < WTM_MOST; k++) if (all[k]) { pthread_mutex_lock(&all[k]->mu); all[k]->stop = 1; pthread_mutex_unlock(&all[k]->mu); wtm_wake(all[k]); }
    for (int k = 0; k < WTM_MOST; k++) if (all[k]) wtm_free(&all[k]);
}
static int wtm_ask(WapConn *c, WapTerm **all, uint64_t id, PbIn r, char *err, size_t errlen) {
    uint64_t no = 0, does = 0, cols = 0, rows = 0, folder = 0, ask = 0, n = 0; const uint8_t *p = NULL; char *rel = NULL, *path = NULL, *prog = NULL; int rc = VU_OK, at = -1, room = -1;
    while (pb_next(&r)) { if (r.w == 0) { if (r.f == 1) no = r.v; else if (r.f == 2) does = r.v; else if (r.f == 3) cols = r.v; else if (r.f == 4) rows = r.v; else if (r.f == 5) folder = r.v; else if (r.f == 8) ask = r.v; } else if (r.w == 2 && r.f == 7) { p = r.s; n = r.v; } else if (r.w == 2 && r.f == 6) { free(rel); if (!(rel = wap_text(&r))) r.bad = 1; } }
    for (int k = 0; k < WTM_MOST; k++) if (all[k]) { pthread_mutex_lock(&all[k]->mu); const int over = all[k]->over; pthread_mutex_unlock(&all[k]->mu); if (over) wtm_free(&all[k]); }      /* those that have ended */
    for (int k = WTM_MOST; k--;) if (!all[k]) room = k; else if (all[k]->no == no) at = k;
    cols = cols > 1000 ? 1000 : cols < 2 ? 2 : cols; rows = rows > 1000 ? 1000 : rows < 2 ? 2 : rows;
    if (r.bad || !no || does < WTM_OPEN || does > WTM_END) rc = vu_fail(err, errlen, VU_E_ARG, "a broken question");
    else if (does != WTM_OPEN) {                                      /* these get no answer: one that has just ended is no mistake */
        WapTerm *t = at < 0 ? NULL : all[at]; if (t) {
            pthread_mutex_lock(&t->mu);
            if (does == WTM_END) t->stop = 1; else if (does == WTM_SIZE) { t->cols = (uint32_t)cols; t->rows = (uint32_t)rows; t->sized = 1; } else if (n && t->keys.n + n <= WTM_KEYS) wjb_put(&t->keys, p, n);
            pthread_mutex_unlock(&t->mu); wtm_wake(t);
        }
    } else if (at >= 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "there is a terminal with this number");
    else if (room < 0) rc = vu_fail(err, errlen, VU_E_LIMIT, "%d terminals are open already: end one first", WTM_MOST);
    else if (folder >= c->a->nfolder && !(wap_is_pc(folder) && wap_root_of(c->a, folder, ""))) rc = vu_fail(err, errlen, folder >= WAP_FAR ? VU_E_UNSUPPORTED : VU_E_NOTFOUND, folder >= WAP_FAR ? "a terminal is only for files of this computer" : "there is no such folder");
    else if (ask && (rc = wap_pc_change(c->a, folder, NULL, err, errlen))) {}
    else rc = wap_below(folder, wap_root_of(c->a, folder, rel ? rel : ""), rel ? rel : "", 1, &path, err, errlen);
    if (!rc && does == WTM_OPEN && !(prog = wtm_program())) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the program vcol is not known to this service: there is no terminal");
    if (!rc && does == WTM_OPEN) {
        WapTerm *t = (WapTerm *)edit_xcalloc(sizeof *t); t->c = c; t->no = no; t->id = id; t->cols = (uint32_t)cols; t->rows = (uint32_t)rows; pthread_mutex_init(&t->mu, NULL);
        const char *const arg[] = {prog, "tui", ask ? "--ask" : "--", ask ? "--" : path, ask ? path : NULL, NULL};
        if (!(rc = vcol_may_start("terminal", prog, err, errlen)) && !(rc = wtm_start(t, arg, err, errlen))) {
            if (!pthread_create(&t->t, NULL, wtm_run, t)) all[room] = t;
            else {
#ifdef _WIN32
                TerminateProcess(t->prog, 1);
#else
                kill(-t->pid, SIGKILL); kill(t->pid, SIGKILL); (void)waitpid(t->pid, NULL, 0);
#endif
                wtm_shut(t); rc = vu_fail(err, errlen, VU_E_FULL, "no more threads");
            }
        }
        if (rc) { pthread_mutex_destroy(&t->mu); free(t); }
    }
    free(rel); free(path); free(prog); return rc;
}
_Static_assert(WTM_MOST == sizeof ((WapViews *)0)->term / sizeof ((WapViews *)0)->term[0], "WapViews.term");
