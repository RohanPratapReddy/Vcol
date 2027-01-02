/* term.c: the terminal, on Linux, macOS, BSD and Windows (cmd.exe, PowerShell, Windows Terminal) */

#ifdef _WIN32
static UINT c_was_out, c_was_in; static DWORD c_was_mode; static int c_had_mode;
static void c_term_back(void) {
    if (c_was_out) SetConsoleOutputCP(c_was_out);
    if (c_was_in) SetConsoleCP(c_was_in);
    if (c_had_mode) SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), c_was_mode);
}
static BOOL WINAPI c_ctrl(DWORD what) {
    if (what != CTRL_C_EVENT && what != CTRL_BREAK_EVENT) return FALSE;
    if (c_stoppable && !c_stop) { c_stop = 1; return TRUE; }
    c_term_back();
    ExitProcess(CX_STOPPED);
}
/* the arguments in UTF-8: those of main have lost what the code page cannot say */
static void c_start(int *argc, char ***argv) {
    int n = 0;
    LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (w && n) {
        char **v = (char **)c_get(((size_t)n + 1) * sizeof *v);
        for (int k = 0; k < n; k++) { int m = WideCharToMultiByte(CP_UTF8, 0, w[k], -1, NULL, 0, NULL, NULL); v[k] = (char *)c_get((size_t)m + 1); WideCharToMultiByte(CP_UTF8, 0, w[k], -1, v[k], m, NULL, NULL); }
        *argc = n; *argv = v;
    }
    if (w) LocalFree(w);
    _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);       /* no \r is added, no 0x1A ends a file */
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (_isatty(_fileno(stdout)) || _isatty(_fileno(stderr))) {
        c_was_out = GetConsoleOutputCP(); c_was_in = GetConsoleCP();
        SetConsoleOutputCP(CP_UTF8); SetConsoleCP(CP_UTF8);
        if (GetConsoleMode(h, &c_was_mode)) { c_had_mode = 1; c_vt = SetConsoleMode(h, c_was_mode | ENABLE_PROCESSED_OUTPUT | 0x0004 /* ENABLE_VIRTUAL_TERMINAL_PROCESSING */) != 0; }
        atexit(c_term_back);
    }
    SetConsoleCtrlHandler(c_ctrl, TRUE);
}
/* With the manifest of cmd.rc (Windows 10 from 1903 on) paths are UTF-8 for the C library. On older systems only what the code page can say can be opened */
static const char *c_path(const char *s) {
    const char *m = c_st->path ? c_st->path(s) : NULL;
    if (m) return m;
    int ascii = 1;
    for (const char *p = s; *p; p++) ascii &= (uint8_t)*p < 128;
    if (ascii || GetACP() == CP_UTF8) return s;
    wchar_t w[PATH_MAX]; BOOL lost = FALSE;
    static char out[4][PATH_MAX]; static int at;
    char *o = out[at++ & 3];
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, PATH_MAX) || !WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1, o, PATH_MAX, NULL, &lost) || lost) {
        c_say(VU_E_ARG, "%s: this version of Windows cannot hand this name over: rename the file", s);
        exit(CX_USAGE);
    }
    return o;
}
static int c_tty(FILE *f) { return _isatty(_fileno(f)); }
static int c_can_colour(void) { return c_vt; }
/* a line without echo; NULL: no terminal */
static char *c_hidden(const char *ask) {
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD mode, n = 0;
    wchar_t w[512];
    if (in == INVALID_HANDLE_VALUE) return NULL;
    if (!GetConsoleMode(in, &mode)) { CloseHandle(in); return NULL; }
    fputs(ask, stderr); fflush(stderr);
    SetConsoleMode(in, (mode | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT) & ~(DWORD)ENABLE_ECHO_INPUT);
    BOOL ok = ReadConsoleW(in, w, 511, &n, NULL);
    SetConsoleMode(in, mode); CloseHandle(in);
    fputc('\n', stderr);
    if (!ok) return NULL;
    while (n && (w[n - 1] == L'\n' || w[n - 1] == L'\r')) n--;
    w[n] = 0;
    char *out = (char *)c_get(2048);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, 2048, NULL, NULL);
    SecureZeroMemory(w, sizeof w);
    return out;
}
#else
static void c_int(int s) {
    (void)s;
    if (c_stoppable && !c_stop) { c_stop = 1; return; }
    signal(SIGINT, SIG_DFL); raise(SIGINT);                            /* so that the shell sees how it ended */
}
static void c_start(int *argc, char ***argv) {
    (void)argc; (void)argv;
    struct sigaction s;
    memset(&s, 0, sizeof s);
    s.sa_handler = c_int; sigemptyset(&s.sa_mask);                     /* no SA_RESTART: a read that waits comes back */
    sigaction(SIGINT, &s, NULL);
    signal(SIGPIPE, SIG_DFL);                                          /* vcol cat x | head: the end of the pipe ends the program, without a word */
}
static const char *c_path(const char *s) { const char *m = c_st->path ? c_st->path(s) : NULL; return m ? m : s; }
static int c_tty(FILE *f) { return isatty(fileno(f)); }
static int c_can_colour(void) { const char *t = getenv("TERM"); return t && strcmp(t, "dumb"); }
static char *c_hidden(const char *ask) {
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    struct termios was, now;
    if (fd < 0) return NULL;
    if (tcgetattr(fd, &was)) { close(fd); return NULL; }
    now = was; now.c_lflag &= ~(tcflag_t)(ECHO | ISIG);                /* no signal in between: the echo would stay off */
    tcsetattr(fd, TCSADRAIN, &now);                                   /* not FLUSH: what was typed or pasted while a command ran is kept */
    char *out = (char *)c_get(2048);
    size_t n = 0; char ch; int64_t r; int left = 0;
    if (v9_write(fd, ask, strlen(ask)) < 0) left = 1;
    while (!left && (r = v9_read(fd, &ch, 1)) != 0) { if (r < 0) { if (errno == EINTR) continue; left = 1; } else if (ch == 3) left = 1; else if (ch == '\n' || ch == '\r') break; else if (n < 2047) out[n++] = ch; }
    tcsetattr(fd, TCSADRAIN, &was);
    if (v9_write(fd, "\n", 1) < 0) left = 1;
    close(fd);
    if (left) { memset(out, 0, 2048); free(out); return NULL; }
    return out;
}
#endif

/* ================================================================ text that is safe to show */

static uint32_t c_utf8(const uint8_t *s, uint64_t n, uint32_t *cp) {   /* -> bytes, 0: not UTF-8 */
    if (s[0] < 0x80) { *cp = s[0]; return 1; }
    uint32_t l = s[0] >= 0xF0 && s[0] < 0xF5 ? 4 : s[0] >= 0xE0 && s[0] < 0xF0 ? 3 : s[0] >= 0xC2 && s[0] < 0xE0 ? 2 : 0;
    if (!l || l > n) return 0;
    uint32_t c = s[0] & (0xFFu >> (l + 1));
    for (uint32_t k = 1; k < l; k++) { if ((s[k] & 0xC0) != 0x80) return 0; c = c << 6 | (s[k] & 0x3F); }
    if ((l == 3 && c < 0x800) || (l == 4 && (c < 0x10000 || c > 0x10FFFF)) || (c >= 0xD800 && c < 0xE000)) return 0;
    *cp = c;
    return l;
}
static uint32_t c_cols(uint32_t c) {                                   /* places a character takes: near enough for tables */
    if ((c >= 0x300 && c < 0x370) || (c >= 0x483 && c < 0x48A) || (c >= 0x591 && c < 0x5C0) || (c >= 0x610 && c < 0x61B) || (c >= 0x64B && c < 0x660) || (c >= 0x1AB0 && c < 0x1B00) || (c >= 0x1DC0 && c < 0x1E00) ||
        c == 0x200B || c == 0x200C || c == 0x200D || (c >= 0x20D0 && c < 0x2100) || (c >= 0xFE00 && c < 0xFE10) || (c >= 0xFE20 && c < 0xFE30) || (c >= 0xE0100 && c < 0xE01F0)) return 0;
    return (c >= 0x1100 && c < 0x1160) || (c >= 0x2E80 && c < 0xA4D0 && c != 0x303F) || (c >= 0xAC00 && c < 0xD7A4) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE70) || (c >= 0xFF00 && c < 0xFF61) ||
        (c >= 0xFFE0 && c < 0xFFE7) || (c >= 0x1F300 && c < 0x1F650) || (c >= 0x1F680 && c < 0x1F700) || (c >= 0x1F900 && c < 0x1FA00) || (c >= 0x20000 && c < 0x3FFFE) ? 2 : 1;
}
static uint32_t c_clean(const uint8_t *s, uint64_t n, uint32_t most, WJBuf *out) {
    uint32_t w = 0;
    uint64_t back = out->n;                                            /* where "…" would go */
    uint32_t back_w = 0;
    for (uint64_t k = 0; k < n;) {
        uint32_t cp = 0, l = c_utf8(s + k, n - k, &cp), m;
        char t[16];
        if (!l) { snprintf(t, sizeof t, "\\x%02x", s[k]); l = 1; m = 4; }
        else if (cp == '\n' || cp == '\r' || cp == '\t') { snprintf(t, sizeof t, "\\%c", cp == '\n' ? 'n' : cp == '\r' ? 'r' : 't'); m = 2; }
        else if (cp < 32 || cp == 127) { snprintf(t, sizeof t, "\\x%02x", (unsigned)cp); m = 4; }
        else if ((cp >= 0x80 && cp < 0xA0) || cp == 0x200E || cp == 0x200F || cp == 0x2028 || cp == 0x2029 || (cp >= 0x202A && cp < 0x202F) || (cp >= 0x2066 && cp < 0x206A)) { snprintf(t, sizeof t, "\\u%04x", (unsigned)cp); m = 6; }
        else { memcpy(t, s + k, l); t[l] = 0; m = c_cols(cp); }
        if (most && w + m > most) { out->n = back; wjb_put(out, "\xE2\x80\xA6", 3); return back_w + 1; }
        c_put(out, t);
        w += m; k += l;
        if (most && w < most) { back = out->n; back_w = w; }
    }
    return w;
}

/* ================================================================ how far it is */

static int c_see_how;                                                 /* 0: nobody looks, 1: percent on a terminal, 2: JSON lines for a program */
static struct { const char *step; double begun, last; uint64_t done; int shown; } c_at;
static int c_see_own;                                                 /* 1: the command tells how far it is by itself, not what the library does for it (utils/cmd/fs.c) */
static int c_seen(void) { return c_see_how; }
static void c_see_off(void) { if (c_at.shown) { fputs("\r                                                  \r", stderr); fflush(stderr); c_at.shown = 0; } }      /* that line goes */
/* The whole of a command. plan: its steps in their order, each with the share of the time it usually takes ("reading 40 packing 60"); steps that do not come at all give theirs to the others.
 * lo..hi: the part of the whole that runs now, one of several files or commands. It never goes back, and 100 percent is only said by the end of the command. No plan: the whole is not known */
#define c_all (c_st->all)
static void c_slice(double lo, double hi) { c_all.lo = lo; c_all.hi = hi; c_all.first = c_all.now = -1; if (c_all.best < lo) c_all.best = lo; }
/* file k of those that stand from first on in the command: as large a part as its bytes are */
static void c_slice_file(const CArgs *a, uint32_t first, uint32_t k) {
    static double all; static const CArgs *of; static double at; V9Stat st;
    if (a->n <= first + 1) return;
    if (of != a || k == first) { all = at = 0; of = a; for (uint32_t z = first; z < a->n; z++) all += v9_stat(c_path(a->pos[z]), &st) ? 1 : (double)st.st_size + 1; }
    const double n = v9_stat(c_path(a->pos[k]), &st) ? 1 : (double)st.st_size + 1;
    c_slice(at / all, (at + n) / all);
    at += n;
}
/* the steps of the commands, and which part of the time each takes about: measured with tables of a million rows */
static void c_plan(const CArgs *a) {
    c_all.plan = NULL; c_all.best = 0; c_slice(0, 1);
    if (!a->cmd) return;
    static const struct { const char *name, *plan; } p[] = {{"import", "reading 40 packing 60"}, {"append", "reading 40 packing 60"}, {"paste", "reading 40 packing 60"}, {"pack", "reading 40 packing 60"}, {"merge", "reading 60 packing 40"},
        {"export", "working 100"}, {"verify", "checking 100"}, {"sum", "checking 100"}, {"backup", "copying 100"}, {"cp", "reading 40 packing 60 copying 100"}, {"fold", "packing 100"}, {"vacuum", "packing 60 copying 40"},
        {"set", "searching 40 packing 60"}, {"rm", "searching 40 packing 60"}, {"restore", "comparing 40 packing 60"}, {"cat", "searching 30 reading 70"}, {"head", "searching 30 reading 70"}, {"tail", "searching 30 reading 70"},
        {"find", "searching 30 reading 70"}, {"grep", "searching 100"}, {"archive", "packing 100 working 100"}, {"partitions", "searching 40 reading 60 packing 100"}, {"dataset", "searching 40 reading 60 packing 100"}, {"fs", "copying 100"}, {"pc", "copying 100"},
        {"net", "copying 100 running 100"}, {"ver", "comparing 50 writing 50 copying 10"}, {"sql", "running 100"}, {"query", "running 100"}, {"doc", "running 100"}};
    for (size_t k = 0; k < sizeof p / sizeof *p; k++) if (!strcmp(p[k].name, a->cmd->name)) c_all.plan = p[k].plan;
    static const char *const joins[] = {"merge", "rebase", "pick", "revert", "finish"};
    if (!strcmp(a->cmd->name, "ver") && a->n > 1) for (size_t k = 0; k < sizeof joins / sizeof *joins; k++) if (!strcmp(a->pos[1], joins[k])) c_all.plan = "merging 85 writing 15";
}
static double c_whole(const char *step, double part) {               /* 0 to 0.99, or -1 */
    if (!c_all.plan) return -1;
    char w[24]; int n = 0, k = 0, me = -1; double share[8], sum = 0, before = 0;
    for (const char *p = c_all.plan; k < 8 && sscanf(p, "%23s %lf%n", w, &share[k], &n) == 2; p += n, k++) if (!strcmp(w, step) && (me < 0 || k <= c_all.now)) me = k;
    if (me < 0) return c_all.best > 0 ? c_all.best : -1;
    if (c_all.first < 0) c_all.first = me;
    if (me < c_all.first) return c_all.best;
    c_all.now = me;
    for (int z = c_all.first; z < k; z++) { sum += share[z]; if (z < me) before += share[z]; }
    const double x = c_all.lo + (c_all.hi - c_all.lo) * (before + share[me] * part) / sum;
    if (x > c_all.best) c_all.best = x < 0.99 ? x : 0.99;
    return c_all.best;
}
/* who NULL: the command itself. step NULL: it has ended. At most four times a second; on a terminal only from half a second on, so short work shows nothing */
static void c_see(void *who, const char *step, uint64_t done, uint64_t total) {
    if (!c_see_how || (who && c_see_own)) return;
    if (!step || !total) { c_see_off(); if (c_at.step) (void)c_whole(c_at.step, 1); c_at.step = NULL; return; }
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    const double now = (double)t.tv_sec + (double)t.tv_nsec / 1e9;
    if (c_at.step != step || !done) { c_see_off(); c_at.step = step; c_at.begun = now; c_at.last = c_see_how == 2 ? 0 : now + 0.25; c_at.done = 0; }
    if (done > total) done = total;
    if (!done || done < c_at.done || now - c_at.last < 0.25) return;             /* never back */
    c_at.done = done; c_at.last = now;
    const double part = (double)done / (double)total, whole = c_whole(step, part);
    if (c_see_how == 2 && whole >= 0) fprintf(stderr, "{\"progress\":\"%s\",\"done\":%llu,\"total\":%llu,\"whole\":%.1f}\n", step, (unsigned long long)done, (unsigned long long)total, whole * 100);
    else if (c_see_how == 2) fprintf(stderr, "{\"progress\":\"%s\",\"done\":%llu,\"total\":%llu}\n", step, (unsigned long long)done, (unsigned long long)total);
    else { if (whole >= 0) fprintf(stderr, "\r%u %% (%s)      ", (unsigned)(whole * 100), step); else fprintf(stderr, "\r%s: %u %% of this step   ", step, (unsigned)(part * 100)); c_at.shown = 1; }
    fflush(stderr);
}
static void c_see_start(int lines) {
    const char *v = getenv("VCOL_PROGRESS");
    c_see_how = lines || (v && !strcmp(v, "json")) ? 2 : !c_quiet && c_tty(stderr) ? 1 : 0;
    if (c_see_how) vcol_progress(c_see, &c_at);
}

/* ================================================================ messages */

static void c_tell(const char *before, const char *format, va_list ap) {
    WJBuf raw = {NULL, 0, 0}, b = {NULL, 0, 0};
    char t[2048];
    vsnprintf(t, sizeof t, format, ap);
    vfi_clean(t);
    for (char *p = t; *p; p++) if (*p == '\x1f') *p = ':'; else if (*p == '\x1d') *p = '@';               /* the address of a table: shop.vcol:main:orders */
    c_put(&raw, t); c_see_off();
    for (uint64_t k = 0, from = 0; k <= raw.n; k++) if (k == raw.n || raw.p[k] == '\n') { if (from) c_put(&b, "\n"); c_clean(raw.p + from, k - from, 0, &b); from = k + 1; }      /* line ends of our own stay */
    fflush(stdout);
    fprintf(stderr, "%s%.*s\n", before, (int)b.n, b.n ? (const char *)b.p : "");
    fflush(stderr);                                                   /* Windows keeps it back when it is a pipe */
    free(raw.p); free(b.p);
}
static int c_exit(int code) {
    switch (code) {
    case VU_OK: return CX_OK;
    case VU_E_ARG: return CX_USAGE;
    case VU_E_NOTFOUND: return CX_NOTFOUND;
    case VU_E_BUSY: case VU_E_CONFLICT: return CX_BUSY;
    case VU_E_CORRUPT: return CX_CORRUPT;
    case VU_E_PERM: return CX_PERM;
    case VU_E_SCHEMA: case VU_E_DATA: case VU_E_EXISTS: return CX_DATA;
    default: return CX_FAIL;
    }
}
static void c_before(char *o, size_t n) { snprintf(o, n, "%s%s%s: ", c_st->program, c_name ? " " : "", c_name ? c_name : ""); }
static int c_say(int code, const char *format, ...) {
    char before[64];
    va_list ap;
    if (c_stop) { fflush(stdout); fprintf(stderr, "%s: stopped\n", c_st->program); return CX_STOPPED; }
    c_before(before, sizeof before);
    va_start(ap, format); c_tell(before, format, ap); va_end(ap);
    return c_exit(code);
}
static int c_w5(const char *err) { return c_say(vu_classify(0, err), "%s", *err ? err : "it failed"); }
static int c_usage(const char *format, ...) {
    char before[64];
    va_list ap;
    c_before(before, sizeof before);
    va_start(ap, format); c_tell(before, format, ap); va_end(ap);
    fprintf(stderr, "Try: %s help%s%s\n", c_st->program, c_name ? " " : "", c_name ? c_name : "");
    return CX_USAGE;
}
static void c_note(const char *format, ...) { if (c_quiet) return; va_list ap; va_start(ap, format); c_tell("", format, ap); va_end(ap); }
static int c_sure_as(int yes, const char *format, va_list ap) {
    if (yes) return 1;
    c_tell("", format, ap);
    if (!c_tty(stdin) || !c_tty(stderr)) { fputs("Nothing was done. In a script, say --yes\n", stderr); return 0; }
    fputs("Go on? [y/N] ", stderr); fflush(stderr);
    char t[16];
    if (!fgets(t, sizeof t, stdin) || (t[0] != 'y' && t[0] != 'Y')) { fputs("Nothing was done\n", stderr); return 0; }
    return 1;
}
static int c_sure_own(const char *format, ...) { va_list ap; va_start(ap, format); const int r = c_sure_as(c_yes, format, ap); va_end(ap); return r; }
static int c_sure(const char *format, ...) { va_list ap; va_start(ap, format); const int r = c_sure_as(c_yes || vcol_setting("permissions.confirm"), format, ap); va_end(ap); return r; }      /* its other word is "never" */

/* "1 row", "2 rows", for messages. Two at a time */
static const char *c_n(uint64_t n, const char *what) {
    static char t[2][64];
    static int at;
    char *o = t[at++ & 1];
    snprintf(o, 64, "%llu %s%s", (unsigned long long)n, what, n == 1 ? "" : "s");
    return o;
}

/* the whole of a file, or of standard input for "-" */
static int c_slurp(const char *path, uint64_t most, WJBuf *out) {
    char t[65536];
    size_t r;
    FILE *f = strcmp(path, "-") ? v9_fopen(c_path(path), "rb") : stdin;
    if (!f) return c_say(vu_classify(errno, NULL), "%s: %s", path, strerror(errno));
    while ((r = fread(t, 1, sizeof t, f)) > 0) { if (out->n + r > most) { if (f != stdin) fclose(f); return c_say(VU_E_LIMIT, "%s: more than %llu bytes", path, (unsigned long long)most); } wjb_put(out, t, r); }
    int bad = ferror(f), e = errno;
    if (f != stdin) fclose(f);
    memset(t, 0, sizeof t);
    return bad ? c_say(vu_classify(e, NULL), "%s: %s", path, strerror(e)) : CX_OK;
}
static char *c_password(const CArgs *a, int again, int *rc) { return c_password_as(a, "password", "password-file", again, rc); }
static char *c_password_as(const CArgs *a, const char *asks, const char *from, int again, int *rc) {
    const char *file = c_opt(a, from);
    *rc = CX_OK;
    if (!file && !c_has(a, asks)) return NULL;
    if (file) {
        WJBuf b = {NULL, 0, 0};
        if ((*rc = c_slurp(file, 4096, &b))) { free(b.p); return NULL; }
        while (b.n && (b.p[b.n - 1] == '\n' || b.p[b.n - 1] == '\r')) b.n--;
        char *s = c_dup((const char *)b.p, (size_t)b.n);
        if (b.p) memset(b.p, 0, (size_t)b.n);
        free(b.p);
        if (!*s) { free(s); *rc = c_usage("%s: no password in it", file); return NULL; }
        return s;
    }
    return c_ask_password(again, rc);
}
static char *c_ask_password(int again, int *rc) {
    *rc = CX_OK;
    char *s = c_hidden("Password: ");
    if (!s || !*s) { free(s); *rc = c_say(VU_E_ARG, "a password is needed: from a terminal, or with --password-file"); return NULL; }
    if (again) {
        char *t = c_hidden("Again: ");
        int same = t && !strcmp(s, t);
        if (t) memset(t, 0, strlen(t));
        free(t);
        if (!same) { memset(s, 0, strlen(s)); free(s); *rc = c_say(VU_E_ARG, "the two are not the same"); return NULL; }
    }
    return s;
}
static void c_forget(char *s) { if (s) { volatile char *p = s; while (*p) *p++ = 0; free(s); } }
