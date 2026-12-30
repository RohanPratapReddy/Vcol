/* shell.c: shell. Commands of query.c line by line, with a line that can be edited on every system: arrows, Home, End, Ctrl+A E B F K U W L, history, Tab.
 *
 * What was typed is kept in memory only. --history FILE keeps it in a file, which nobody else can read; a line that begins with a blank is never kept. */

typedef struct {
    CQuery q;
    char **old; uint32_t n; const char *keep;                          /* history, the oldest first */
    WJBuf held;                                                        /* lines of a command that is not whole */
    int quit, fancy, deep, last;                                       /* deep: \i inside of \i; last: how the last command ended */
} CShell;

/* ================================================================ keys */

enum { KY_END = -1, KY_NONE = -2, KY_LEFT = -3, KY_RIGHT = -4, KY_UP = -5, KY_DOWN = -6, KY_HOME = -7, KY_LAST = -8, KY_DEL = -9, KY_WLEFT = -10, KY_WRIGHT = -11 };
#ifdef _WIN32
static uint32_t c_width(void) { CONSOLE_SCREEN_BUFFER_INFO i; return GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &i) ? (uint32_t)(i.srWindow.Right - i.srWindow.Left + 1) : 80; }
static HANDLE sh_in; static DWORD sh_mode;
static int sh_raw(int on) {
    if (on) { sh_in = GetStdHandle(STD_INPUT_HANDLE); if (!GetConsoleMode(sh_in, &sh_mode)) return -1; return SetConsoleMode(sh_in, sh_mode & ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT)) ? 0 : -1; }
    return SetConsoleMode(sh_in, sh_mode) ? 0 : -1;
}
static int32_t sh_key(void) {                                          /* a character (its code point), or KY_ */
    static uint32_t high;
    INPUT_RECORD r;
    DWORD n;
    for (;;) {
        if (!ReadConsoleInputW(sh_in, &r, 1, &n) || !n) return KY_END;
        if (r.EventType != KEY_EVENT || (!r.Event.KeyEvent.bKeyDown && !(r.Event.KeyEvent.wVirtualKeyCode == VK_MENU && r.Event.KeyEvent.uChar.UnicodeChar))) continue;
        int ctrl = (r.Event.KeyEvent.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        uint32_t c = r.Event.KeyEvent.uChar.UnicodeChar;
        if (!c) switch (r.Event.KeyEvent.wVirtualKeyCode) {
            case VK_LEFT: return ctrl ? KY_WLEFT : KY_LEFT;
            case VK_RIGHT: return ctrl ? KY_WRIGHT : KY_RIGHT;
            case VK_UP: return KY_UP;
            case VK_DOWN: return KY_DOWN;
            case VK_HOME: return KY_HOME;
            case VK_END: return KY_LAST;
            case VK_DELETE: return KY_DEL;
            default: continue;
        }
        if (c >= 0xD800 && c < 0xDC00) { high = c; continue; }
        if (c >= 0xDC00 && c < 0xE000) { if (!high) continue; c = 0x10000 + ((high - 0xD800) << 10) + (c - 0xDC00); high = 0; }
        return (int32_t)c;
    }
}
#else
#include <poll.h>
static uint32_t c_width(void) { struct winsize w; return !ioctl(1, TIOCGWINSZ, &w) && w.ws_col ? w.ws_col : 80; }
static struct termios sh_was;
static int sh_raw(int on) {
    if (!on) return tcsetattr(0, TCSADRAIN, &sh_was);                  /* DRAIN, not FLUSH: lines that were pasted stay */
    if (tcgetattr(0, &sh_was)) return -1;
    struct termios t = sh_was;
    t.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IXON | BRKINT | ISTRIP); t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG | IEXTEN); t.c_cc[VMIN] = 1; t.c_cc[VTIME] = 0;
    return tcsetattr(0, TCSADRAIN, &t);
}
static int sh_byte(int wait) {                                         /* wait: ms, -1: for ever. -1: nothing, or the end */
    uint8_t c;
    struct pollfd p = {0, POLLIN, 0};
    if (wait >= 0 && poll(&p, 1, wait) <= 0) return -1;
    for (;;) { int64_t r = v9_read(0, &c, 1); if (r == 1) return c; if (r < 0 && errno == EINTR) continue; return -1; }
}
static int32_t sh_key(void) {
    static int paste;
    int c = sh_byte(-1);
    if (c < 0) return KY_END;
    if (c == 27) {
        int d = sh_byte(50), num = 0, mod = 0, second = 0;
        if (d < 0) return KY_NONE;
        if (d == 'b') return KY_WLEFT;
        if (d == 'f') return KY_WRIGHT;
        if (d != '[' && d != 'O') return KY_NONE;
        while ((d = sh_byte(50)) >= 0 && ((d >= '0' && d <= '9') || d == ';')) { if (d == ';') second = 1; else if (second) mod = (mod * 10 + d - '0') % 1000; else num = (num * 10 + d - '0') % 1000; }
        switch (d) {
        case 'A': return KY_UP;
        case 'B': return KY_DOWN;
        case 'C': return mod == 5 || mod == 3 ? KY_WRIGHT : KY_RIGHT;
        case 'D': return mod == 5 || mod == 3 ? KY_WLEFT : KY_LEFT;
        case 'H': return KY_HOME;
        case 'F': return KY_LAST;
        case '~': if (num == 200) paste = 1; else if (num == 201) paste = 0; return num == 3 ? KY_DEL : num == 1 || num == 7 ? KY_HOME : num == 4 || num == 8 ? KY_LAST : KY_NONE;
        default: return KY_NONE;
        }
    }
    if (c == '\t' && paste) return ' ';                                /* not a question for names */
    if (c < 0x80) return c;
    uint8_t b[4] = {(uint8_t)c};
    uint32_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2, cp;
    for (uint32_t k = 1; k < n; k++) { int d = sh_byte(50); if (d < 0) return KY_NONE; b[k] = (uint8_t)d; }
    return c_utf8(b, n, &cp) ? (int32_t)cp : KY_NONE;
}
#endif

/* ================================================================ one line */

static uint32_t sh_put_utf8(uint32_t c, uint8_t o[4]) {
    if (c < 0x80) { o[0] = (uint8_t)c; return 1; }
    if (c < 0x800) { o[0] = (uint8_t)(0xC0 | c >> 6); o[1] = (uint8_t)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (uint8_t)(0xE0 | c >> 12); o[1] = (uint8_t)(0x80 | (c >> 6 & 63)); o[2] = (uint8_t)(0x80 | (c & 63)); return 3; }
    o[0] = (uint8_t)(0xF0 | c >> 18); o[1] = (uint8_t)(0x80 | (c >> 12 & 63)); o[2] = (uint8_t)(0x80 | (c >> 6 & 63)); o[3] = (uint8_t)(0x80 | (c & 63));
    return 4;
}
static uint64_t sh_left(const WJBuf *b, uint64_t at) { if (at) do at--; while (at && (b->p[at] & 0xC0) == 0x80); return at; }
static uint64_t sh_right(const WJBuf *b, uint64_t at) { if (at < b->n) do at++; while (at < b->n && (b->p[at] & 0xC0) == 0x80); return at; }
static uint64_t sh_word_left(const WJBuf *b, uint64_t at) { while (at && b->p[at - 1] == ' ') at--; while (at && b->p[at - 1] != ' ') at--; return at; }
static uint64_t sh_word_right(const WJBuf *b, uint64_t at) { while (at < b->n && b->p[at] == ' ') at++; while (at < b->n && b->p[at] != ' ') at++; return at; }
static void sh_show(const char *ask, const WJBuf *b, uint64_t at) {     /* one row of the screen, which moves along with the cursor */
    WJBuf o = {NULL, 0, 0};
    uint32_t wide = c_width(), l = (uint32_t)strlen(ask), room = wide > l + 2 ? wide - l - 1 : 10, w = 0, cur = 0;
    uint64_t from = at;
    while (from) { uint64_t p = sh_left(b, from); uint32_t c, n = c_utf8(b->p + p, from - p, &c), m = n ? c_cols(c) : 4; if (w + m >= room) break; w += m; from = p; }
    cur = w;
    c_put(&o, "\r"); c_put(&o, ask);
    uint64_t to = from;
    w = 0;
    while (to < b->n) { uint64_t p = sh_right(b, to); uint32_t c, n = c_utf8(b->p + to, p - to, &c), m = n ? c_cols(c) : 4; if (w + m > room) break; w += m; to = p; }
    if (to > from) c_clean(b->p + from, to - from, 0, &o);
    c_put(&o, "\x1b[K\r");
    if (l + cur) c_putf(&o, "\x1b[%uC", l + cur);
    fwrite(o.p, 1, (size_t)o.n, stdout); fflush(stdout);
    free(o.p);
}
static void sh_insert(WJBuf *b, uint64_t *at, const uint8_t *p, uint64_t n) { wjb_put(b, p, n); memmove(b->p + *at + n, b->p + *at, (size_t)(b->n - n - *at)); memcpy(b->p + *at, p, (size_t)n); *at += n; }
static void sh_cut(WJBuf *b, uint64_t a, uint64_t z) { if (z > a) { memmove(b->p + a, b->p + z, (size_t)(b->n - z)); b->n -= z - a; } }
static void sh_set(WJBuf *b, uint64_t *at, const char *s) { b->n = 0; c_put(b, s); *at = b->n; }

/* ---- Tab: words of the language, tables of the database and the columns of the tables that the command names */
static const char *const sh_sql[] = {"SELECT", "FROM", "WHERE", "GROUP BY", "ORDER BY", "HAVING", "LIMIT", "OFFSET", "INSERT INTO", "VALUES", "UPDATE", "SET", "DELETE FROM", "CREATE TABLE", "ALTER TABLE", "DROP TABLE", "JOIN", "LEFT JOIN",
    "BEGIN", "COMMIT", "ROLLBACK", "RETURNING", "DISTINCT", "BETWEEN", "NULL", "AND", "OR", "NOT", NULL};
static const char *const sh_doc[] = {"db.", "show databases", "show tables", "use ", "find(", "findOne(", "aggregate(", "countDocuments(", "distinct(", "insertOne(", "insertMany(", "updateOne(", "updateMany(", "replaceOne(", "deleteOne(", "deleteMany(",
    "createIndex(", "getIndexes()", "$match", "$group", "$sort", "$project", "$limit", "$lookup", "$unwind", NULL};
static const char *const sh_keys[] = {"GET", "SET", "DEL", "EXISTS", "EXPIRE", "TTL", "SCAN", "TYPE", "INCR", "MGET", "MSET", "HGET", "HSET", "HGETALL", "HDEL", "LPUSH", "RPUSH", "LRANGE", "SADD", "SMEMBERS", "ZADD", "ZRANGE", "MULTI", "EXEC", "DISCARD", NULL};
static uint8_t sh_low(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }
static void sh_offer(CNames *l, const char *s, size_t n, const uint8_t *word, uint64_t wn) {
    if (n <= wn) return;
    for (uint64_t k = 0; k < wn; k++) if (sh_low(word[k]) != sh_low((uint8_t)s[k])) return;
    for (size_t k = 0; k < n; k++) if ((uint8_t)s[k] < 32 || s[k] == 127) return;
    for (uint32_t k = 0; k < l->n; k++) if (strlen(l->p[k]) == n && !memcmp(l->p[k], s, n)) return;
    l->p = (char **)c_more(l->p, (l->n + 1) * sizeof *l->p); l->p[l->n++] = c_dup(s, n);
}
static void sh_tables(CShell *h, CNames *l) {                          /* of the database in use; nothing while the keys have the file */
    char err[256];
    WJBuf j = {NULL, 0, 0};
    WJDoc d;
    if (h->q.r) return;
    wj_init(&d);
    int64_t x = vdb_tables(h->q.d, &j, err, sizeof err) || !j.n ? -1 : wj_parse(&d, j.p, j.n);
    uint64_t c = (uint64_t)x + 1;
    for (uint64_t k = 0; x >= 0 && k < d.node[x].n; k++, c = wj_next(&d, c)) { char *m = c_member_text(&d, (int64_t)c, "name"); if (m) { l->p = (char **)c_more(l->p, (l->n + 1) * sizeof *l->p); l->p[l->n++] = m; } }
    wj_free(&d); free(j.p);
}
static void sh_tab(CShell *h, const char *ask, WJBuf *b, uint64_t *at) {
    uint64_t a = *at;
    while (a && !strchr(" \t,()='\"[]{}:;", b->p[a - 1]) && !(b->p[a - 1] == '.' && h->q.lang != QL_KEY)) a--;
    CNames l = {NULL, 0}, t = {NULL, 0};
    const uint8_t *word = b->p + a;
    uint64_t wn = *at - a;
    if (h->q.lang != QL_KEY) {
        WJBuf all = {NULL, 0, 0};
        wjb_put(&all, h->held.p, h->held.n); wjb_put(&all, b->p, b->n); wjb_put(&all, "", 1);
        sh_tables(h, &t);
        for (uint32_t k = 0; k < t.n; k++) {
            char err[256];
            sh_offer(&l, t.p[k], strlen(t.p[k]), word, wn);
            if (!strstr((const char *)all.p, t.p[k])) continue;
            W5Many *s = vdb_table(h->q.d, t.p[k], err, sizeof err);
            for (uint32_t c = 0; s && c < w5set_ncols(s); c++) { uint32_t n; const uint8_t *m = w5set_col_name(s, c, &n); sh_offer(&l, (const char *)m, n, word, wn); }
            if (s) w5set_close(s);
        }
        free(all.p);
    }
    const char *const *w = h->q.lang == QL_KEY ? sh_keys : h->q.lang == QL_DOC ? sh_doc : sh_sql;
    if (wn) for (; *w; w++) sh_offer(&l, *w, strlen(*w), word, wn);
    if (l.n) {
        size_t same = strlen(l.p[0]);
        for (uint32_t k = 1; k < l.n; k++) { size_t m = 0; while (m < same && sh_low((uint8_t)l.p[k][m]) == sh_low((uint8_t)l.p[0][m])) m++; same = m; }
        while (same && ((uint8_t)l.p[0][same] & 0xC0) == 0x80) same--;
        if (same > wn || l.n == 1) { sh_cut(b, a, *at); *at = a; sh_insert(b, at, (const uint8_t *)l.p[0], same); }
        if (l.n > 1 && same <= wn) {
            fputs("\r\n", stdout);
            for (uint32_t k = 0; k < l.n && k < 100; k++) { WJBuf o = {NULL, 0, 0}; c_clean((const uint8_t *)l.p[k], strlen(l.p[k]), 0, &o); fwrite(o.p, 1, (size_t)o.n, stdout); fputs("  ", stdout); free(o.p); }
            fputs("\r\n", stdout);
        }
    }
    c_names_free(&l); c_names_free(&t);
    sh_show(ask, b, *at);
}
/* -> 1: a line (its end is not in it), 0: the end, -1: Ctrl+C */
static int sh_plain(const char *ask, WJBuf *b) {
    int c;
    if (*ask) { fputs(ask, stdout); fflush(stdout); }
    b->n = 0;
    while ((c = getchar()) != EOF && c != '\n') { char x = (char)c; if (c) wjb_put(b, &x, 1); }
    if (c == EOF && c_stop) { clearerr(stdin); c_stop = 0; fputc('\n', stdout); return -1; }
    if (c == EOF && !b->n) return 0;
    if (b->n && b->p[b->n - 1] == '\r') b->n--;
    return 1;
}
static int sh_line(CShell *h, const char *ask, WJBuf *b) {
    if (!h->fancy) return sh_plain(ask, b);
    fflush(stdout); fflush(stderr);
    if (sh_raw(1)) { h->fancy = 0; return sh_plain(ask, b); }
    uint64_t at = 0;
    uint32_t back = 0;                                                 /* how far into the history */
    char *own = NULL;                                                  /* what was typed before that */
    int r = -2;
    b->n = 0;
#ifndef _WIN32
    fputs("\x1b[?2004h", stdout);
#endif
    sh_show(ask, b, at);
    while (r == -2) {
        int32_t k = sh_key();
        switch (k) {
        case KY_END: r = 0; break;
        case KY_NONE: break;
        case 3: r = -1; break;                                         /* Ctrl+C */
        case 4: if (!b->n) r = 0; else sh_cut(b, at, sh_right(b, at)); break;
        case KY_DEL: sh_cut(b, at, sh_right(b, at)); break;
        case '\r': case '\n': r = 1; break;
        case 8: case 127: { uint64_t p = sh_left(b, at); sh_cut(b, p, at); at = p; break; }
        case 1: case KY_HOME: at = 0; break;
        case 5: case KY_LAST: at = b->n; break;
        case 2: case KY_LEFT: at = sh_left(b, at); break;
        case 6: case KY_RIGHT: at = sh_right(b, at); break;
        case KY_WLEFT: at = sh_word_left(b, at); break;
        case KY_WRIGHT: at = sh_word_right(b, at); break;
        case 11: b->n = at; break;
        case 21: sh_cut(b, 0, at); at = 0; break;
        case 23: { uint64_t p = sh_word_left(b, at); sh_cut(b, p, at); at = p; break; }
        case 12: fputs("\x1b[H\x1b[2J", stdout); break;
        case 9: sh_tab(h, ask, b, &at); continue;
        case 16: case KY_UP: if (back < h->n) { if (!back) { free(own); own = c_dup((const char *)b->p, (size_t)b->n); } back++; sh_set(b, &at, h->old[h->n - back]); } break;
        case 14: case KY_DOWN: if (back) { back--; sh_set(b, &at, back ? h->old[h->n - back] : own); } break;
        default: if (k >= 32 && k != 127) { uint8_t u[4]; uint32_t n = sh_put_utf8((uint32_t)k, u); sh_insert(b, &at, u, n); }
        }
        if (r == -2) sh_show(ask, b, at);
    }
    sh_show(ask, b, b->n);
#ifndef _WIN32
    fputs("\x1b[?2004l", stdout);
#endif
    fputs(r == -1 ? "^C\r\n" : "\r\n", stdout); fflush(stdout);
    sh_raw(0);
    free(own);
    return r;
}
static void sh_keep(CShell *h, const WJBuf *b, int save) {
    if (!b->n || b->p[0] == ' ' || memchr(b->p, 0, (size_t)b->n)) return;
    for (uint64_t k = 0; k + 8 < b->n; k++) if (!strncasecmp((const char *)b->p + k, "password", 8)) return;      /* CREATE USER, LOGIN: a password is kept nowhere */
    if (h->n && strlen(h->old[h->n - 1]) == b->n && !memcmp(h->old[h->n - 1], b->p, (size_t)b->n)) return;
    if (h->n == 1000) { free(h->old[0]); memmove(h->old, h->old + 1, 999 * sizeof *h->old); h->n--; }
    h->old = (char **)c_more(h->old, (h->n + 1) * sizeof *h->old); h->old[h->n++] = c_dup((const char *)b->p, (size_t)b->n);
    if (!save || !h->keep) return;
    int fd = v9_open(c_path(h->keep), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_BINARY, 0600);
    WJBuf l = {NULL, 0, 0};
    wjb_put(&l, b->p, b->n); c_put(&l, "\n");
    int bad = fd < 0 || v9_write(fd, l.p, (size_t)l.n) != (int64_t)l.n;
    if (fd >= 0) bad |= v9_close_fd(fd) != 0;
    free(l.p);
    if (bad) { c_note("%s: the history cannot be written, so it is not kept any more", h->keep); h->keep = NULL; }
}
static void sh_recall(CShell *h) {
    WJBuf b = {NULL, 0, 0};
    if (vu_exists(c_path(h->keep)) != 1 || c_slurp(h->keep, 64ull << 20, &b)) { free(b.p); return; }
    for (uint64_t k = 0, from = 0; k <= b.n; k++) if (k == b.n || b.p[k] == '\n') { WJBuf l = {b.p + from, k - from, k - from}; if (l.n && l.p[l.n - 1] == '\r') l.n--; sh_keep(h, &l, 0); from = k + 1; }
    free(b.p);
}

/* ================================================================ commands of the shell itself */

static const char sh_help[] =
    "\\sql                    SQL                                   \\doc \\key     documents, keys and values\n"
    "\\l                      databases of the file                 \\use NAME      take another one\n"
    "\\d [TABLE]              tables, or the columns of one         \\timing        how long a command takes, on or off\n"
    "\\grid \\csv \\tsv \\json   how rows are printed                  \\o [FILE]      into a file, or back to the terminal\n"
    "\\i FILE                 commands from a file                  \\? \\q          this, and the end\n"
    "SQL ends with ;  Documents end when all brackets are closed.  Keys take one line.  Ctrl+C stops a command, not the shell.";
static int sh_text(CShell *h, const char *file);
static int sh_command(CShell *h, const char *line) {
    static const struct { const char *name; int lang; } langs[] = {{"sql", QL_SQL}, {"doc", QL_DOC}, {"key", QL_KEY}};
    static const struct { const char *name; int form; } forms[] = {{"grid", CP_TABLE}, {"csv", CP_CSV}, {"tsv", CP_TSV}, {"json", CP_JSON}};
    static const char *const tables[] = {"name", "rows", "bytes", "form", NULL}, *const dbs[] = {"name", "tables", "rows", "bytes", NULL};
    CQuery *q = &h->q;
    char err[512] = "", w[32] = "";
    size_t n = strcspn(line, " \t"), k;
    int rc = CX_OK, r = 0;
    if (n < sizeof w) memcpy(w, line, n);
    const char *x = line + n;
    x += strspn(x, " \t");
    size_t xn = strlen(x);
    while (xn && (x[xn - 1] == ' ' || x[xn - 1] == '\t' || x[xn - 1] == ';')) xn--;
    char *arg = c_dup(x, xn);
    for (k = 0; k < sizeof langs / sizeof *langs; k++) if (!strcmp(w, langs[k].name)) { q->lang = langs[k].lang; goto out; }
    for (k = 0; k < sizeof forms / sizeof *forms; k++) if (!strcmp(w, forms[k].name)) { q->form = forms[k].form; goto out; }
    if (!strcmp(w, "q") || !strcmp(w, "quit") || !strcmp(w, "exit")) h->quit = 1;
    else if (!strcmp(w, "?") || !strcmp(w, "h") || !strcmp(w, "help")) puts(sh_help);
    else if (!strcmp(w, "timing")) { q->timing = !q->timing; c_note("timing is %s", q->timing ? "on" : "off"); }
    else if (!strcmp(w, "i")) rc = *arg ? sh_text(h, arg) : c_say(VU_E_ARG, "\\i FILE");
    else if (!strcmp(w, "o")) {
        if (c_file && fclose(c_file)) rc = c_say(VU_E_IO, "the output could not be written");
        c_file = NULL;
        if (*arg && vu_is_vcol(c_path(arg)) == 1) rc = c_say(VU_E_ARG, "%s is a .vcol file: choose another name", arg);
        else if (*arg && (r = vcol_name_free(c_path(arg), err, sizeof err))) rc = c_say(r, "%s", err);
        else if (*arg && !(c_file = v9_fopen(c_path(arg), "wb"))) rc = c_say(vu_classify(errno, NULL), "%s: %s", arg, strerror(errno));
    }
    else if (!strcmp(w, "l") || !strcmp(w, "d") || !strcmp(w, "use")) {
        WJBuf b = {NULL, 0, 0};
        if ((rc = c_q_keys_close(q))) { free(b.p); goto out; }
        if (*w == 'l') { if (!(r = vdb_db_list(q->d, &b, err, sizeof err))) c_list(q->form, &b, NULL, dbs); }
        else if (*w == 'u') r = *arg ? vdb_use(q->d, arg, err, sizeof err) : 0;
        else if (!*arg) { if (!(r = vdb_tables(q->d, &b, err, sizeof err))) c_list(q->form, &b, NULL, tables); }
        else { char *at = vdb_address(c_path(q->file), vdb_using(q->d), arg); rc = c_schema_show(q->form, at, 0); free(at); }
        if (r) rc = c_say(r, "%s", err);
        free(b.p);
    }
    else rc = c_say(VU_E_ARG, "there is no \\%s: \\? lists what there is", w);
out:
    free(arg);
    return rc;
}
static int sh_whole(CShell *h) {                                       /* is what is held a command, or does more of it come? */
    if (h->q.lang == QL_KEY) return 1;
    if (h->q.lang == QL_DOC) return c_doc_whole((const char *)h->held.p);
    for (const char *s = (const char *)h->held.p;;) {
        int whole, empty;
        const char *e = c_sql_end(s, &whole, &empty);
        if (!*e) return empty;
        s = e + 1;
    }
}
static void sh_run(CShell *h) {                                        /* what is held */
    wjb_put(&h->held, "", 1); h->held.n--;
    int rc = c_q_text(&h->q, (const char *)h->held.p, h->held.n);
    h->held.n = 0; h->last = rc; c_stop = 0;
    if (c_file) fflush(c_file);
}
static void sh_feed(CShell *h, const WJBuf *line) {
    uint64_t k = 0;
    while (k < line->n && (line->p[k] == ' ' || line->p[k] == '\t')) k++;
    if (!h->held.n && k == line->n) return;
    if (!h->held.n && line->p[k] == '\\') { char *s = c_dup((const char *)line->p + k + 1, (size_t)(line->n - k - 1)); h->last = sh_command(h, s); free(s); c_stop = 0; return; }
    if (h->held.n) c_put(&h->held, "\n");
    wjb_put(&h->held, line->p, line->n);
    wjb_put(&h->held, "", 1); h->held.n--;
    if (sh_whole(h)) sh_run(h);
}
static int sh_text(CShell *h, const char *file) {
    WJBuf b = {NULL, 0, 0};
    if (h->deep > 8) return c_say(VU_E_LIMIT, "\\i inside of \\i, too deep");
    int rc = c_slurp(file, 1ull << 30, &b);
    if (rc) { free(b.p); return rc; }
    h->deep++; h->last = CX_OK;
    uint64_t from = b.n >= 3 && !memcmp(b.p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    for (uint64_t k = from; k <= b.n && !h->quit && (!h->last || h->q.go_on); k++) if (k == b.n || b.p[k] == '\n') {
        WJBuf l = {b.p + from, k - from, k - from};
        if (l.n && l.p[l.n - 1] == '\r') l.n--;
        sh_feed(h, &l);
        from = k + 1;
    }
    if (h->held.n && !h->last) sh_run(h);
    h->held.n = 0; h->deep--;
    free(b.p);
    return h->last;
}
static int c_shell(CArgs *a) {
    CShell h;
    WJBuf b = {NULL, 0, 0};
    int rc, r, lang = c_has(a, "doc") ? QL_DOC : c_has(a, "key") ? QL_KEY : QL_SQL, talk = c_tty(stdin) && c_tty(stdout);
    memset(&h, 0, sizeof h);
    if ((rc = c_q_open(&h.q, a, a->pos[0], lang))) return rc;
    if (h.q.npar) { rc = c_usage("--param is for %s sql", c_st->program); return c_q_close(&h.q, rc); }
    h.fancy = talk && c_can_colour();
    if (talk) { h.keep = c_opt(a, "history"); if (h.keep) sh_recall(&h); c_note("%s. \\? is help, \\q the end", a->pos[0]); }
    while (!h.quit) {
        char ask[96] = "";
        static const char *const names[] = {"", "sql", "doc", "key"};
        if (talk) { const char *u = vdb_using(h.q.d); int plain = u != NULL; for (const char *p = u; p && *p; p++) plain &= *p > 32 && *p < 127; snprintf(ask, sizeof ask, h.held.n ? "%s %s. " : "%s %s> ", plain && strlen(u) < 64 ? u : "vcol", names[h.q.lang]); }
        r = sh_line(&h, ask, &b);
        if (r < 0) { h.held.n = 0; c_stop = 0; continue; }
        if (!r) break;
        if (talk) sh_keep(&h, &b, 1);
        sh_feed(&h, &b);
        if (!talk && h.last && !h.q.go_on) break;
    }
    if (h.held.n && !h.quit) { if (talk) c_note("the last command was not whole, and was not run"); else if (!h.last || h.q.go_on) sh_run(&h); }
    if (c_file && c_file != stdout && talk) fflush(c_file);
    free(b.p); free(h.held.p);
    for (uint32_t k = 0; k < h.n; k++) free(h.old[k]);
    free(h.old);
    return c_q_close(&h.q, talk ? CX_OK : h.last);
}
