/* args.c: options, conditions, lists of names. The same on every system: -n 10, -n10, --rows 10, --rows=10, -abc, and -- before arguments that begin with a dash */

static void *c_get(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); exit(CX_FAIL); } return p; }
static void *c_more(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); exit(CX_FAIL); } return p; }
static char *c_dup(const char *s, size_t n) { char *p = (char *)c_get(n + 1); if (n) memcpy(p, s, n); return p; }
static void c_put(WJBuf *b, const char *s) { wjb_put(b, s, strlen(s)); }
static void c_putf(WJBuf *b, const char *format, ...) {
    char t[512];
    va_list ap, again;
    va_start(ap, format); va_copy(again, ap);
    int n = vsnprintf(t, sizeof t, format, ap);
    va_end(ap);
    if (n > 0 && (size_t)n < sizeof t) wjb_put(b, t, (uint64_t)n);
    else if (n > 0) { char *p = (char *)c_get((size_t)n + 1); vsnprintf(p, (size_t)n + 1, format, again); wjb_put(b, p, (uint64_t)n); free(p); }
    va_end(again);
}

/* for every command */
static const COpt c_common[] = {
    {'h', "help", CO_FLAG, NULL, "what the command does"},
    {'o', "output", CO_TEXT, "FILE", "write there, not to the terminal"},
    {'q', "quiet", CO_FLAG, NULL, "only errors and results"},
    {'y', "yes", CO_FLAG, NULL, "do not ask"},
    {0, "progress", CO_FLAG, NULL, "how far it is, for programs: JSON lines on standard error (a person sees percent on a terminal)"},
    {0, "json", CO_FLAG, NULL, "one JSON object in a line for every row"},
    {0, "csv", CO_FLAG, NULL, "CSV"},
    {0, "tsv", CO_FLAG, NULL, "tab-separated text (as it is in a pipe)"},
    {0, "grid", CO_FLAG, NULL, "a table for people (as it is on a terminal)"},
    {0, "no-header", CO_FLAG, NULL, "without the line of names"},
    {0, "wide", CO_FLAG, NULL, "do not cut long values in a table"},
    {0, "color", CO_TEXT, "WHEN", "auto, always or never"},
#ifndef C_QUERY_ALONE
    {0, "metrics", CO_FLAG, NULL, "at the end, what the library did and how long it took"},
    {0, "seal-key", CO_TEXT, "FILE", "a sealed file: check it with this key while it is read; with the private one it can be changed"},
    {0, "seal-password", CO_FLAG, NULL, "the same with the password of the seal"},
    {0, "seal-password-file", CO_TEXT, "FILE", "the same, read from FILE"},
    {0, "seal-to", CO_TEXT, "FILE", "a change of a file that was hidden for receivers: their public keys, again for more"},
    {0, "seal-set", CO_TEXT, "FILE", "with --untrusted: the lookup file (*.ptn.lku) of the sealed set that the file belongs to"},
    {0, "seal-trust", CO_FLAG, NULL, "with --untrusted: whoever sealed it is trusted with what is in it, so files that are not in the safe class are read too"},
    {0, "seal-change", CO_FLAG, NULL, "commands that can read and write (sql, shell, archive, import, ...): change the sealed file, and seal it again"},
#endif
    {0, NULL, 0, NULL, NULL}
};
static const COpt *c_find(const CCmd *c, const char *name, size_t n, char s) {
    const COpt *const l[] = {c->opt, c_common};
    for (int k = 0; k < 2; k++) for (const COpt *o = l[k]; o && o->name; o++) if (name ? strlen(o->name) == n && !memcmp(o->name, name, n) : o->c && o->c == s) return o;
    return NULL;
}
static void c_give(CArgs *a, const COpt *o, const char *val) { a->v = (COptVal *)c_more(a->v, (a->nv + 1) * sizeof *a->v); a->v[a->nv++] = (COptVal){o, val, 0}; }
static int c_number(const char *s, uint64_t *out) {                    /* 20, 20k, 5M, 1G (powers of 1024) */
    char *end;
    if (*s < '0' || *s > '9') return -1;
    errno = 0;
    unsigned long long x = strtoull(s, &end, 10);
    int shift = *end == 'k' || *end == 'K' ? 10 : *end == 'm' || *end == 'M' ? 20 : *end == 'g' || *end == 'G' ? 30 : 0;
    if (errno || end[shift != 0] || (shift && x >> (64 - shift))) return -1;
    *out = (uint64_t)x << shift;
    return 0;
}

#ifdef _WIN32
/* cmd.exe and PowerShell hand *.vcol over as it is */
static void c_star(CArgs *a, const char *s) {
    size_t n = strlen(s), cut = 0;
    for (size_t k = 0; k < n; k++) if (s[k] == '/' || s[k] == '\\' || (k == 1 && s[k] == ':')) cut = k + 1;
    char *dir = cut ? c_dup(s, cut) : c_dup(".", 1);
    uint32_t was = a->n;
    WIN32_FIND_DATAW fd;
    wchar_t w[PATH_MAX];
    if (strpbrk(s + cut, "*?") && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, PATH_MAX)) {
        HANDLE h = FindFirstFileW(w, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char u[PATH_MAX * 3];
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, u, sizeof u, NULL, NULL)) continue;
                size_t m = strlen(u);
                char *p = (char *)c_get(cut + m + 1);
                memcpy(p, s, cut); memcpy(p + cut, u, m);
                a->pos = (const char **)c_more(a->pos, (a->n + 1) * sizeof *a->pos); a->pos[a->n++] = p;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    free(dir);
    if (a->n == was) { a->pos = (const char **)c_more(a->pos, (a->n + 1) * sizeof *a->pos); a->pos[a->n++] = s; }      /* nothing fits: the name itself, as in sh */
}
#endif

/* -> CX_OK or CX_USAGE */
static int c_parse(CArgs *a, const CCmd *cmd, int argc, char **argv) {
    int plain = 0;
    memset(a, 0, sizeof *a);
    a->cmd = cmd;
    for (int k = 0; k < argc; k++) {
        const char *s = argv[k];
        if (plain || s[0] != '-' || !s[1]) {                          /* "-" alone: standard input */
#ifdef _WIN32
            if ((cmd->flags & CF_FILES) && strpbrk(s, "*?")) c_star(a, s); else
#endif
            { a->pos = (const char **)c_more(a->pos, (a->n + 1) * sizeof *a->pos); a->pos[a->n++] = s; }
            if ((cmd->flags & CF_RAW) && a->n > 1 && !strpbrk(s, " \t\r\n")) plain = 1;
            continue;
        }
        if (s[1] == '-' && !s[2]) { plain = 1; continue; }
        if (s[1] == '-') {
            const char *eq = strchr(s, '=');
            const COpt *o = c_find(cmd, s + 2, eq ? (size_t)(eq - s - 2) : strlen(s + 2), 0);
            if (!o) return c_usage("there is no option %s", s);
            if (o->kind == CO_FLAG) { if (eq) return c_usage("--%s takes no value", o->name); c_give(a, o, ""); }
            else if (eq) c_give(a, o, eq + 1);
            else if (k + 1 < argc) c_give(a, o, argv[++k]);
            else return c_usage("--%s needs %s", o->name, o->arg);
            continue;
        }
        if ((cmd->flags & CF_NUMBER) && s[1] >= '0' && s[1] <= '9') { c_give(a, c_find(cmd, NULL, 0, 'n'), s + 1); continue; }
        for (const char *p = s + 1; *p; p++) {
            const COpt *o = c_find(cmd, NULL, 0, *p);
            if (!o) return c_usage("there is no option -%c", *p);
            if (o->kind == CO_FLAG) { c_give(a, o, ""); continue; }
            if (p[1]) c_give(a, o, p + 1);
            else if (k + 1 < argc) c_give(a, o, argv[++k]);
            else return c_usage("-%c needs %s", *p, o->arg);
            break;
        }
    }
    for (uint32_t k = 0; k < a->nv; k++) {
        uint64_t x;
        if (a->v[k].o->kind == CO_NUM && c_number(a->v[k].val, &x)) return c_usage("--%s: '%s' is not a number", a->v[k].o->name, a->v[k].val);
    }
    if (c_has(a, "help")) return CX_OK;
    if (a->n < cmd->min) return c_usage("too few arguments");
    if (a->n > cmd->max) return c_usage("too many arguments: %s", a->pos[cmd->max]);
    return CX_OK;
}
static int c_has(const CArgs *a, const char *name) { return c_opt(a, name) != NULL; }
static const char *c_opt(const CArgs *a, const char *name) { const char *r = NULL; for (uint32_t k = a->nv; k-- > 0;) if (!strcmp(a->v[k].o->name, name)) { a->v[k].seen = 1; if (!r) r = a->v[k].val; } return r; }
static uint64_t c_num(const CArgs *a, const char *name, uint64_t none) { const char *s = c_opt(a, name); uint64_t x = none; if (s) c_number(s, &x); return x; }

/* ================================================================ lists of names, and of row numbers */

static CNames c_split(const char *s) {
    CNames r = {NULL, 0};
    while (s && *s) {
        WJBuf b = {NULL, 0, 0};
        int quoted = 0;
        for (; *s && (quoted || *s != ','); s++) { if (*s == '"') { if (quoted && s[1] == '"') s++; else { quoted = !quoted; continue; } } wjb_put(&b, s, 1); }
        if (b.n) { r.p = (char **)c_more(r.p, (r.n + 1) * sizeof *r.p); r.p[r.n++] = c_dup((const char *)b.p, (size_t)b.n); }
        free(b.p);
        if (*s) s++;
    }
    return r;
}
static void c_names_free(CNames *n) { for (uint32_t k = 0; k < n->n; k++) free(n->p[k]); free(n->p); n->p = NULL; n->n = 0; }

static int c_u64_cmp(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return (x > y) - (x < y); }
/* 0,5,10-19 -> sorted, each once. The first row is 0 */
static int c_rows(const char *s, uint64_t **out, uint64_t *n) {
    uint64_t cap = 0;
    *out = NULL; *n = 0;
    while (*s) {
        char *end;
        errno = 0;
        uint64_t a = strtoull(s, &end, 10), b = a;
        if (*s < '0' || *s > '9' || errno) goto bad;
        if (*end == '-') { s = end + 1; b = strtoull(s, &end, 10); if (*s < '0' || *s > '9' || errno || b < a) goto bad; }
        if (*end && *end != ',') goto bad;
        if (b - a >= 1ull << 32) goto bad;
        for (uint64_t k = a;; k++) {
            if (*n == cap) *out = (uint64_t *)c_more(*out, (size_t)(cap = cap ? cap * 2 : 64) * 8);
            (*out)[(*n)++] = k;
            if (k == b) break;
        }
        s = *end ? end + 1 : end;
    }
    if (*n) {
        uint64_t m = 1;
        qsort(*out, (size_t)*n, 8, c_u64_cmp);
        for (uint64_t k = 1; k < *n; k++) if ((*out)[k] != (*out)[m - 1]) (*out)[m++] = (*out)[k];
        *n = m;
    }
    return CX_OK;
bad:
    free(*out); *out = NULL; *n = 0;
    return c_usage("--row: numbers and ranges like 0,5,10-19");
}

/* ================================================================ conditions
 *
 * name op value [and name op value ...], or with "or" between all of them. op: = != < <= > >= and, for shells in which < and > mean something else, eq ne lt le gt ge; ^= or
 * starts: begins with; between A and B; is null; is not null. Names in "" and values in '' or "" may hold anything, a quote is written twice. */

static void c_blank(const char **p) { while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r') ++*p; }
static int c_word(const char **p, const char *w) {                     /* the next word is w, in any case: taken */
    const char *s = *p;
    c_blank(&s);
    for (; *w; w++, s++) { char c = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s; if (c != *w) return 0; }
    if (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') return 0;
    *p = s;
    return 1;
}
static char *c_piece(const char **p, const char *until, W5Keep *keep) { /* a quoted or bare text; NULL: nothing there, or a quote without its end */
    WJBuf b = {NULL, 0, 0};
    const char *s = *p;
    c_blank(&s);
    if (*s == '"' || *s == '\'' || *s == '`') {
        char q = *s++;
        for (;; s++) { if (!*s) { free(b.p); return NULL; } if (*s == q) { if (s[1] != q) break; s++; } wjb_put(&b, s, 1); }
        s++;
    } else {
        while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r' && !strchr(until, *s)) wjb_put(&b, s++, 1);
        if (!b.n) return NULL;
    }
    char *r = c_dup((const char *)b.p, (size_t)b.n);
    free(b.p);
    if (keep->n == keep->cap) keep->p = (void **)c_more(keep->p, (keep->cap = keep->cap ? keep->cap * 2 : 16) * sizeof *keep->p);
    keep->p[keep->n++] = r;
    *p = s;
    return r;
}
static int c_where_bad(const char *what, const char *at, char *err, size_t errlen) { snprintf(err, errlen, "%s near '%.40s'. For example: price >= 10 and state = 'new'", what, at); return VU_E_ARG; }
static int c_where_add(CWhere *w, const char *s, char *err, size_t errlen) {
    static const struct { const char *t; int op; } sign[] = {{"==", W5_OP_EQ}, {"!=", W5_OP_NE}, {"<>", W5_OP_NE}, {"<=", W5_OP_LE}, {">=", W5_OP_GE}, {"^=", W5_OP_PREFIX}, {"=", W5_OP_EQ}, {"<", W5_OP_LT}, {">", W5_OP_GT}},
        word[] = {{"eq", W5_OP_EQ}, {"ne", W5_OP_NE}, {"lt", W5_OP_LT}, {"le", W5_OP_LE}, {"gt", W5_OP_GT}, {"ge", W5_OP_GE}, {"starts", W5_OP_PREFIX}, {"between", W5_OP_BETWEEN}};
    int joined = 0;                                                    /* 1 and, 2 or */
    for (;;) {
        VuTest t = {NULL, -1, NULL, NULL};
        c_blank(&s);
        if (!*s) return joined || !w->n ? c_where_bad("a condition is missing", s, err, errlen) : VU_OK;
        if (!(t.col = c_piece(&s, "=!<>^", &w->keep))) return c_where_bad("the name of a column is missing", s, err, errlen);
        c_blank(&s);
        if (c_word(&s, "is")) t.op = c_word(&s, "not") ? W5_OP_IS_NOT_NULL : W5_OP_IS_NULL;
        if (t.op >= 0) { if (!c_word(&s, "null")) return c_where_bad("'null' is missing", s, err, errlen); }
        else {
            for (size_t k = 0; t.op < 0 && k < sizeof sign / sizeof *sign; k++) if (!strncmp(s, sign[k].t, strlen(sign[k].t))) { t.op = sign[k].op; s += strlen(sign[k].t); }
            for (size_t k = 0; t.op < 0 && k < sizeof word / sizeof *word; k++) if (c_word(&s, word[k].t)) t.op = word[k].op;
            if (t.op < 0) return c_where_bad("a comparison is missing", s, err, errlen);
            if (!(t.val = c_piece(&s, "", &w->keep))) return c_where_bad("a value is missing", s, err, errlen);
            if (t.op == W5_OP_BETWEEN && (!c_word(&s, "and") || !(t.val2 = c_piece(&s, "", &w->keep)))) return c_where_bad("between needs two values", s, err, errlen);
        }
        if (w->n == w->cap) w->t = (VuTest *)c_more(w->t, (w->cap = w->cap ? w->cap * 2 : 8) * sizeof *w->t);
        w->t[w->n++] = t;
        c_blank(&s);
        if (!*s) break;
        int now = c_word(&s, "and") ? 1 : c_word(&s, "or") ? 2 : 0;
        if (!now) return c_where_bad("'and' or 'or' is missing", s, err, errlen);
        if (joined && joined != now) return c_where_bad("'and' and 'or' cannot be mixed here: use vcol sql", s, err, errlen);
        joined = now;
    }
    if (joined == 2) w->any = 1;
    return VU_OK;
}
static int c_where(const CArgs *a, CWhere *w) {
    char err[300];
    uint32_t given = 0;
    memset(w, 0, sizeof *w);
    for (uint32_t k = 0; k < a->nv; k++) if (!strcmp(a->v[k].o->name, "where")) {
        a->v[k].seen = 1;
        if (c_where_add(w, a->v[k].val, err, sizeof err)) { c_where_free(w); return c_usage("--where: %s", err); }
        given++;
    }
    if (given > 1 && w->any) { c_where_free(w); return c_usage("several --where must all be true, so none of them can hold 'or'"); }
    return CX_OK;
}
static void c_where_free(CWhere *w) { free(w->t); w5b_keep_free(&w->keep); memset(w, 0, sizeof *w); }

/* ================================================================ help of one command */

static void c_help_opts(FILE *f, const COpt *o) {
    for (; o->name; o++) {
        char l[64];
        int n = snprintf(l, sizeof l, "--%s%s%s", o->name, o->arg ? " " : "", o->arg ? o->arg : "");
        if (o->c) fprintf(f, "  -%c, ", o->c); else fputs("      ", f);
        fprintf(f, "%s%*s%s\n", l, n < 26 ? 27 - n : 1, "", o->help);
    }
}
static int c_help_of(const CCmd *c) {
    FILE *f = c_file ? c_file : stdout;
    fprintf(f, "%s %s%s%s\n\n%s\n", c_st->program, c->name, *c->use ? " " : "", c->use, c->what);
    if (c->more) { fputc('\n', f); for (const char *p = c->more; *p; p++) if (*p == 1) fputs(c_st->program, f); else fputc(*p, f); fputc('\n', f); }      /* 1: the name of the program */
    if (c->opt->name) { fputs("\nOptions\n", f); c_help_opts(f, c->opt); }
    fputs("\nFor every command\n", f);
    c_help_opts(f, c_common);
    return CX_OK;
}
