/* say.c: what compilers and tests say, as a list of places and numbers. Part of code.c. The forms are those that people see, so it also works for the words of a task. What is in none of them is only in the text */
typedef struct { WJBuf steps, msgs, out; uint32_t nmsg; int ok, tests; int64_t passed, failed; } LgxAll;

static const char *lgx_place(Lgx *l, const char *in, const char *p, size_t n) {      /* a path of a message -> of the folder. NULL: it is none of its files */
    if (n > 8 && !strncmp(p, "file:///", 8)) { p += 7; n -= 7; } if (!n || n > 3000) return NULL;
    char *t = vu_dup(p, n), *full; const char *o = NULL; const size_t s = strlen(l->src); for (char *c = t; *c; c++) if (*c == '\\') *c = '/';
    char *real = mde_real(l->src); const size_t r = real ? strlen(real) : 0; if (!strncmp(t, l->src, s) && t[s] == '/') full = vu_dup(t + s + 1, strlen(t + s + 1)); else if (r && !strncmp(t, real, r) && t[r] == '/') full = vu_dup(t + r + 1, strlen(t + r + 1)); else if (*t == '/') { free(t); free(real); return NULL; } else { char *a = *in ? vu_join(in, "/") : vu_dup("", 0); full = vu_join(a, t); free(a); }
    char *w = full, *c = full; while (*c) {                           /* ./ and ../ away */
        const size_t k = strcspn(c, "/"); const int last = !c[k];      /* asked before the '/' below may take the place of the end */
        if (k == 1 && *c == '.') {} else if (k == 2 && c[0] == '.' && c[1] == '.') { if (w == full) { w = NULL; break; } w--; while (w > full && w[-1] != '/') w--; } else { memmove(w, c, k); w += k; *w++ = '/'; } if (last) break; c += k; while (*c == '/') c++; }
    if (w && w > full) { w[-1] = 0; const LgxFile *f = lgx_file(&l->now, full); if (f) o = f->path; }
    free(t); free(full); free(real); return o;
}
static void lgx_msg(LgxAll *a, const char *path, uint64_t line, uint64_t col, const char *kind, const char *text, size_t n) {
    if (a->nmsg++ >= 1000) return;
    while (n && (uint8_t)text[n - 1] <= ' ') n--;
    vu_s(&a->msgs, a->msgs.n ? ",{" : "{"); lgx_key(&a->msgs, "path", path); vu_f(&a->msgs, ",\"line\":%llu,\"column\":%llu,\"kind\":\"%s\",\"text\":", VU_U(line), VU_U(col), kind); gt_quote(&a->msgs, (const uint8_t *)text, n < 2000 ? n : 2000); vu_s(&a->msgs, "}");
}
static size_t lgx_kind(const char *s, const char **kind) {            /* "fatal error: ..", "error TS2322: ..", "warning: .." -> how much of it is that word */
    static const struct { const char *word, *kind; } w[] = {{"fatal error", "error"}, {"error", "error"}, {"warning", "warning"}, {"note", "note"}, {"help", "note"}};
    for (size_t k = 0; k < sizeof w / sizeof *w; k++) { const size_t n = strlen(w[k].word); if (strncmp(s, w[k].word, n) || (s[n] != ':' && s[n] != '[' && s[n] != ' ')) continue; const char *c = strchr(s + n, ':'); if (!c || c - s > 40) continue; *kind = w[k].kind; return (size_t)(c - s) + 1; }
    return 0;
}
static void lgx_say_line(Lgx *l, const char *in, LgxAll *a, const char *s, char *head, size_t room, const char **pend, uint64_t *at, int *next) {
    const char *t = s, *kind = "error"; while (*t == ' ' || *t == '\t') t++;
    unsigned long long x = 0, y = 0; int end = 0;
    if (*next) { *next = 0; lgx_msg(a, *pend, *at, 0, "error", t, strlen(t)); *pend = NULL; return; }      /* the line behind "panicked at" */
    if (!strncmp(t, "--> ", 4)) {                                     /* rustc: the text stands above */
        const char *p = t + 4, *c = strrchr(p, ':'), *b = c; while (b && b > p && b[-1] != ':') b--; if (*head && c && b && b > p && sscanf(b, "%llu:%llu", &x, &y) == 2) { const size_t m = lgx_kind(head, &kind); lgx_msg(a, lgx_place(l, in, p, (size_t)(b - p - 1)), x, y, kind, head + m + (head[m] == ' '), strlen(head + m + (head[m] == ' '))); } *head = 0; return; }
    if (t == s && lgx_kind(s, &kind)) { size_t n = strlen(s); if (n >= room) n = room - 1; memcpy(head, s, n); head[n] = 0; }      /* may be for the next "-->" */
    const char *pan = strstr(t, " panicked at "); if (pan) { const char *p = pan + 13, *c = strchr(p, ':'); const char *path = c && sscanf(c, ":%llu:%llu:%n", &x, &y, &end) == 2 && end ? lgx_place(l, in, p, (size_t)(c - p)) : NULL; if (path) { *pend = path; *at = x; *next = 1; } return; }
    if (!strncmp(t, "File \"", 6)) { const char *e = strchr(t + 6, '"'); const char *path = e && sscanf(e, "\", line %llu", &x) == 1 ? lgx_place(l, in, t + 6, (size_t)(e - t - 6)) : NULL; if (path) { *pend = path; *at = x; } return; }      /* Python: the last one of ours before the name of the error counts */
    if (*pend && t == s && *s >= 'A' && *s <= 'z') { const size_t k = strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_."); if (k > 4 && (!s[k] || s[k] == ':' || s[k] == ' ') && ((k >= 5 && !strncmp(s + k - 5, "Error", 5)) || (k >= 9 && !strncmp(s + k - 9, "Exception", 9)))) { lgx_msg(a, *pend, *at, 0, "error", s, strlen(s)); *pend = NULL; return; } }
    if (!strncmp(t, "vet: ", 5)) t += 5;
    for (const char *c = t; (c = strpbrk(c, ":(")); c++) {            /* PATH:LINE:COLUMN: TEXT, PATH:LINE: TEXT, PATH(LINE,COLUMN): TEXT */
        x = y = 0; end = 0; if (c == t || c[1] < '0' || c[1] > '9') { if (*c == ':' && c[1] == ' ') break; continue; }
        int n = 0; if (*c == '(') { if (sscanf(c, "(%llu,%llu): %n", &x, &y, &n) != 2 || !n) continue; end = n; } else if (sscanf(c, ":%llu:%llu:%n", &x, &y, &n) == 2 && n) end = n; else { y = 0; n = 0; if (sscanf(c, ":%llu%n", &x, &n) != 1 || !n) continue; if (c[n] == ':') end = n + 1; else if (!c[n]) { const char *path = lgx_place(l, in, t, (size_t)(c - t)); if (path) { *pend = path; *at = x; } return; } else continue; }
        const char *path = lgx_place(l, in, t, (size_t)(c - t)), *text = c + end; while (*text == ' ') text++;
        const size_t m = lgx_kind(text, &kind); if (!path && (!m || t != s)) return;
        if (!m) kind = "error"; else if (strncmp(text, "error TS", 8)) { text += m; while (*text == ' ') text++; } else text += 6;
        if (path && *text) lgx_msg(a, path, x, y, kind, text, strlen(text));
        return;
    }
    if (strstr(t, "undefined reference to ") || strstr(t, "Undefined symbols for ")) lgx_msg(a, NULL, 0, 0, "error", t, strlen(t));
}
static void lgx_say_test(LgxAll *a, const char *s) {
    long long p = 0, f = 0, e = 0; const char *t; char w[20];
#define LGX_TEST(p_, f_) do { a->tests = 1; a->passed += (p_); a->failed += (f_); } while (0)
    if (!strncmp(s, "test result: ", 13)) { if (sscanf(s, "test result: %19[a-zA-Z]. %lld passed; %lld failed", w, &p, &f) == 3) LGX_TEST(p, f); }
    else if (!strncmp(s, "--- PASS: ", 10)) LGX_TEST(1, 0);
    else if (!strncmp(s, "--- FAIL: ", 10)) LGX_TEST(0, 1);
    else if (sscanf(s, "Ran %lld test%19s", &p, w) == 2) LGX_TEST(p, 0);      /* Python: how many of them were wrong comes behind it */
    else if (!strncmp(s, "FAILED (", 8)) { if ((t = strstr(s, "failures="))) f = atoll(t + 9); if ((t = strstr(s, "errors="))) e = atoll(t + 7); LGX_TEST(-(f + e), f + e); }
    else if (*s == '=' && (strstr(s, " passed") || strstr(s, " failed"))) { for (t = s; *t; t++) if (*t >= '0' && *t <= '9' && t[-1] == ' ') { long long k = 0; if (sscanf(t, "%lld %19[a-z]", &k, w) == 2) { if (!strcmp(w, "passed")) p = k; else if (!strcmp(w, "failed") || !strncmp(w, "error", 5)) f += k; } } LGX_TEST(p, f); }      /* pytest */
    else if (sscanf(s, "# pass %lld", &p) == 1 || sscanf(s, "\xE2\x84\xB9 pass %lld", &p) == 1) LGX_TEST(p, 0);      /* node */
    else if (sscanf(s, "# fail %lld", &f) == 1 || sscanf(s, "\xE2\x84\xB9 fail %lld", &f) == 1) LGX_TEST(0, f);
    else if ((t = strstr(s, "% tests passed, ")) && sscanf(t, "%% tests passed, %lld tests failed out of %lld", &f, &p) == 2) LGX_TEST(p - f, f);      /* ctest */
}
static void lgx_say(Lgx *l, const char *in, const WJBuf *b, LgxAll *a) {
    char head[600] = "", line[4096]; const char *pend = NULL; uint64_t at = 0; int next = 0; size_t n = 0;
    for (uint64_t k = 0; k <= b->n; k++) {
        const uint8_t c = k < b->n ? b->p[k] : '\n';
        if (c == 27 && k + 1 < b->n && b->p[k + 1] == '[') { for (k += 2; k < b->n && !(b->p[k] >= '@' && b->p[k] <= '~'); k++) {} continue; }      /* colours */
        if (c != '\n') { if (n < sizeof line - 1 && c && c != '\r') line[n++] = (char)c; continue; }
        line[n] = 0; if (n) { lgx_say_test(a, line); lgx_say_line(l, in, a, line, head, sizeof head, &pend, &at, &next); } n = 0;
    }
}
