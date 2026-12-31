/* viewers.c: "vcol md", "vcol hex", "vcol lines", "vcol docx", "vcol pdf", "vcol data", "vcol media": files of other programs, in the terminal; "vcol open": a file in another program. utils/viewing and utils/viewers do the work.
 * FILE may also lie in a .vcol: 'backup.vcol::2026/notes.md', 'files.vcol::data[7]' */
#include "../utils/viewers/regex/regex.h"
#ifdef _WIN32
#include <io.h>
#endif

static uint32_t c_view_wide(void) {                                   /* columns of the terminal; 80 in a pipe */
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO i; if (!c_file && GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &i)) return (uint32_t)(i.srWindow.Right - i.srWindow.Left + 1);
#else
    struct winsize w; if (!c_file && !ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) && w.ws_col) return w.ws_col;
#endif
    return 80;
}
/* a text of a viewer as it is: signs that would change the terminal are written out there already, and colours come only when they were asked for. Texts that nobody made for a terminal: plain */
static void c_view_say(const char *s, size_t n, int plain) {
    FILE *f = c_file ? c_file : stdout; WJBuf t = {0};
    if (plain && c_tty(f)) {                                          /* line by line: c_clean takes line ends away */
        for (size_t at = 0; at < n;) { const char *e = (const char *)memchr(s + at, '\n', n - at); const size_t m = e ? (size_t)(e - s) - at : n - at; t.n = 0; c_clean((const uint8_t *)s + at, m, 0, &t); fwrite(t.p, 1, (size_t)t.n, f); if (e) fputc('\n', f); at += m + (e != NULL); }
    } else fwrite(s, 1, n, f);
    free(t.p);
}
/* the member `key` of an answer, which is a text. 1: there was one, and something in it */
static int c_view_text(const WJBuf *b, const char *key, int plain) {
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, b->p, b->n), t = x < 0 ? -1 : c_member(&j, x, key); size_t n = 0;
    if (t >= 0 && j.node[t].t == WJ_STR && (n = (size_t)j.node[t].v.s.b)) c_view_say((const char *)j.text + j.node[t].v.s.a, n, plain);
    if (n && plain && c_tty(c_file ? c_file : stdout) && j.text[j.node[t].v.s.a + n - 1] != '\n') fputc('\n', c_file ? c_file : stdout);
    wj_free(&j); return n != 0;
}
/* the file of --html and --svg: it appears when it is whole */
static int c_view_write(const CArgs *a, const char *name, const WJBuf *b, const char *key) {
    if (!strcmp(name, "-")) { c_view_text(b, key, 1); return CX_OK; }
    WJDoc j; VuStage g; char err[600] = ""; wj_init(&j); const char *p = c_path(name); const int64_t x = wj_parse(&j, b->p, b->n), t = x < 0 ? -1 : c_member(&j, x, key); int rc;
    if (t < 0 || j.node[t].t != WJ_STR) rc = c_say(VU_E_OTHER, "no text came");
    else if (vu_exists(p) == 1 && !c_has(a, "force")) rc = c_say(VU_E_EXISTS, "%s: it exists already (--force replaces it)", name);
    else if (vu_is_vcol(p) == 1) rc = c_say(VU_E_ARG, "%s: that is a .vcol file, and this would be text", name);
    else if ((rc = vu_stage_open(p, &g, err, sizeof err))) rc = c_say(rc, "%s", err);
    else {
        FILE *f = v9_fopen(g.tmp, "wb"); int bad = !f; if (f) { bad = fwrite(j.text + j.node[t].v.s.a, 1, (size_t)j.node[t].v.s.b, f) != (size_t)j.node[t].v.s.b; bad |= fclose(f) != 0; }
        if (bad) { vu_stage_abort(&g); rc = c_say(VU_E_IO, "%s: it cannot be written", name); } else if ((rc = vu_stage_commit(&g, VU_REPLACE, NULL, err, sizeof err))) rc = c_say(rc, "%s", err);
    }
    wj_free(&j); return rc;
}
static const char *c_view_more;                                       /* what a kind of file is told when it is opened */
static VcolView *c_view_open(const CArgs *a, const char *kind, int change, int *rc) {
    const char *in = vcol_in_place(a->pos[0]); VcolViewOpt o; VcolView *v = NULL; char err[1200] = "", *pass = NULL, *host = in ? c_dup(a->pos[0], (size_t)(in - a->pos[0])) : NULL; memset(&o, 0, sizeof o); *rc = CX_OK;
    o.kind = kind; o.place = in ? in + 2 : NULL; o.change = change; o.more = c_view_more; if (!strcmp(kind, "markdown") || !strcmp(kind, "text") || !strcmp(kind, "data")) o.as = c_opt(a, "as");
    if (!strcmp(kind, "pdf") && (c_has(a, "password") || c_has(a, "password-file"))) { pass = c_password(a, 0, rc); o.password = pass; }
    if (!*rc) { const int r = vcol_view_open(c_path(host ? host : a->pos[0]), &o, &v, err, sizeof err); if (r) *rc = c_say(r, "%s", err); }
    c_forget(pass); free(host); c_stoppable = v != NULL; return v;      /* Ctrl+C: the copy of a file in a .vcol goes before the program ends */
}
static int c_view_end(VcolView *v, int rc) { vcol_view_close(v); c_stoppable = 0; return c_stop ? CX_STOPPED : rc; }
static int c_view_ask(VcolView *v, const char *ask, WJBuf *out) {     /* an error is said */
    char err[1200] = ""; out->n = 0; const int r = vcol_view_ask(v, ask, strlen(ask), out, err, sizeof err); return r ? c_say(r, "%s", err) : CX_OK;
}
static uint64_t c_view_num(const WJBuf *b, const char *key) { WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, b->p, b->n); const uint64_t n = x < 0 ? 0 : c_member_num(&j, x, key); wj_free(&j); return n; }
static int c_view_true(const WJBuf *b, const char *key) { WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, b->p, b->n), t = x < 0 ? -1 : c_member(&j, x, key); const int yes = t >= 0 && j.node[t].t == WJ_TRUE; wj_free(&j); return yes; }

/* Markdown and Word: the whole file */
static int c_view_note(const CArgs *a, const char *kind) {
    int rc; const char *html = c_opt(a, "html"); VcolView *v = c_view_open(a, kind, 0, &rc); WJBuf o = {0}, q = {0}; if (!v) return rc;
    if (html) {
        const char *t = a->pos[0]; for (const char *p = t; *p; p++) if (*p == '/' || *p == '\\') t = p + 1;
        c_put(&q, "{\"do\":\"html\""); c_set_text(&q, "title", t); c_put(&q, "}"); wjb_put(&q, "", 1);
        if (!(rc = c_view_ask(v, (const char *)q.p, &o))) rc = c_view_write(a, html, &o, "html");
    } else if (c_has(a, "plain")) { if (!(rc = c_view_ask(v, "{\"do\":\"text\"}", &o))) c_view_text(&o, "text", 1); }
    else {
        uint64_t w = c_num(a, "width", c_view_wide()); if (w < 20) w = 20; else if (w > 10000) w = 10000;
        c_putf(&q, "{\"do\":\"show\",\"width\":%llu,\"colour\":%s}", (unsigned long long)w, c_colour ? "true" : "false"); wjb_put(&q, "", 1);
        if (!(rc = c_view_ask(v, (const char *)q.p, &o))) c_view_text(&o, "text", 0);
    }
    free(q.p); free(o.p); return c_view_end(v, rc);
}
static int c_md(CArgs *a) { return c_view_note(a, "markdown"); }
static int c_docx(CArgs *a) { return c_view_note(a, "docx"); }

static int c_text_there(VcolView *v, uint64_t line) {                 /* 1: the text has this line */
    char q[100], e[300]; WJBuf o = {0}; snprintf(q, sizeof q, "{\"do\":\"lines\",\"line\":%llu,\"count\":1,\"wide\":1}", (unsigned long long)line); const int r = vcol_view_ask(v, q, strlen(q), &o, e, sizeof e); free(o.p); return !r;
}
static int c_text_cmd(CArgs *a) {
    int rc, some = 0; const char *find = c_opt(a, "find"); const uint64_t most = c_num(a, "rows", UINT64_MAX), wide = c_num(a, "width", 0); uint64_t line = c_num(a, "line", 1), left = most; char q[200];
    VcolView *v = c_view_open(a, "text", 0, &rc); WJBuf o = {0}, w = {0}; if (!v) return rc;
    if (!line) line = 1;
    if (find) {                                                       /* the lines in which it is */
        uint64_t at = 0, col = 0, shown = 0;
        while (left && !rc && !c_stop) {
            w.n = 0; c_put(&w, "{\"do\":\"find\""); c_set_text(&w, "find", find); c_putf(&w, ",\"case\":%s,\"regex\":%s", c_has(a, "ignore-case") ? "false" : "true", c_has(a, "regex") ? "true" : "false"); if (at) c_putf(&w, ",\"from\":[%llu,%llu]", (unsigned long long)at, (unsigned long long)col); else c_putf(&w, ",\"from\":[%llu,0]", (unsigned long long)line); c_put(&w, "}"); wjb_put(&w, "", 1);
            if ((rc = c_view_ask(v, (const char *)w.p, &o))) break;
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), f = c_member(&j, x, "from"), nx = c_member(&j, x, "next"), p = f >= 0 && j.node[f].t == WJ_ARR ? f : nx >= 0 && j.node[nx].t == WJ_ARR ? nx : -1; const int hit = p >= 0 && p == f;
            const uint64_t l = p < 0 || j.node[p].n < 2 ? 0 : (uint64_t)j.node[p + 1].v.i, k = l ? (uint64_t)j.node[p + 2].v.i : 0; wj_free(&j);
            if (!l) break;
            if (!hit) { if (l == at && k == col) break; at = l; col = k; continue; }
            if (l != shown) { snprintf(q, sizeof q, "{\"do\":\"show\",\"line\":%llu,\"count\":1,\"colour\":%s}", (unsigned long long)l, c_colour ? "true" : "false"); if ((rc = c_view_ask(v, q, &o))) break; c_view_text(&o, "text", 0); shown = l; some = 1; left--; }
            at = l + 1; col = 0;                                      /* the next line; behind the last one nothing is found */
            if (!c_text_there(v, at)) break;
        }
        free(o.p); free(w.p); return c_view_end(v, rc ? rc : some ? CX_OK : CX_NONE);
    }
    while (left && !rc && !c_stop) {
        const uint64_t n = left < 1000 ? left : 1000;
        snprintf(q, sizeof q, "{\"do\":\"lines\",\"line\":%llu,\"count\":%llu,\"wide\":1}", (unsigned long long)line, (unsigned long long)n); if ((rc = c_view_ask(v, q, &o))) break;
        WJDoc j; wj_init(&j); const int64_t r = c_member(&j, wj_parse(&j, o.p, o.n), "rows"); uint64_t got = r < 0 ? 0 : j.node[r].n; wj_free(&j); if (!got) break;      /* how many there are */
        for (uint64_t k = 0; k < got && !rc;) {                       /* one answer has at most a few MB: what is missing is asked for again */
            snprintf(q, sizeof q, "{\"do\":\"show\",\"line\":%llu,\"count\":%llu,\"wide\":%llu,\"colour\":%s}", (unsigned long long)(line + k), (unsigned long long)(got - k), (unsigned long long)(wide ? wide : 4000), c_colour ? "true" : "false");
            if ((rc = c_view_ask(v, q, &o))) break;
            wj_init(&j); const int64_t t = c_member(&j, wj_parse(&j, o.p, o.n), "text"); uint64_t ends = 0; if (t >= 0 && j.node[t].t == WJ_STR) for (uint64_t i = 0; i < j.node[t].v.s.b; i++) ends += j.text[j.node[t].v.s.a + i] == '\n'; wj_free(&j);
            if (!ends) break;
            c_view_text(&o, "text", 0); k += ends;
        }
        line += got; left -= got; if (got < n || (left && !c_text_there(v, line))) break;
    }
    free(o.p); free(w.p); return c_view_end(v, rc);
}

static int c_place(const char *s, uint64_t *out) {                    /* 4096, 0x1000, 4k */
    char *end; if (s[0] == '0' && (s[1] | 32) == 'x') { errno = 0; const unsigned long long x = strtoull(s + 2, &end, 16); if (errno || !s[2] || s[2] == '-' || s[2] == '+' || *end || x > INT64_MAX) return -1; *out = x; return 0; }
    return c_number(s, out) || *out > INT64_MAX ? -1 : 0;
}
/* sum and entropy go a stretch further with every question */
static int c_hex_steps(VcolView *v, const char *what, uint64_t at, uint64_t n, WJBuf *o) {
    int rc = CX_OK; char q[200]; for (;;) {
        if (n == UINT64_MAX) snprintf(q, sizeof q, "{\"do\":\"%s\",\"at\":%llu}", what, (unsigned long long)at); else snprintf(q, sizeof q, "{\"do\":\"%s\",\"at\":%llu,\"length\":%llu}", what, (unsigned long long)at, (unsigned long long)n);
        if ((rc = c_view_ask(v, q, o)) || c_view_true(o, "ready") || c_stop) return rc;
    }
}
static int c_hex_set(CArgs *a, VcolView *v) {                         /* --set AT=HEX, again for more: all of them as one change, then saved */
    WJBuf q = {0}, o = {0}; int rc = CX_OK, any = 0; c_put(&q, "{\"do\":\"change\",\"changes\":[");
    for (uint32_t k = 0; k < a->nv && !rc; k++) {
        if (strcmp(a->v[k].o->name, "set")) continue;
        const char *s = a->v[k].val, *eq = strchr(s, '='); char *at = eq ? c_dup(s, (size_t)(eq - s)) : NULL; uint64_t x = 0; a->v[k].seen = 1;
        if (!at || c_place(at, &x) || !eq[1]) rc = c_usage("--set %s: AT=BYTES, like 0x10=4D5A", s);
        else { c_putf(&q, "%s{\"at\":%llu", any++ ? "," : "", (unsigned long long)x); c_set_text(&q, "hex", eq + 1); c_put(&q, "}"); }
        free(at);
    }
    c_put(&q, "]}"); wjb_put(&q, "", 1);
    if (!rc) rc = c_view_ask(v, (const char *)q.p, &o);
    if (!rc) rc = c_view_ask(v, c_has(a, "backup") ? "{\"do\":\"save\",\"replace\":true,\"backup\":true}" : "{\"do\":\"save\"}", &o);
    if (!rc) c_note("%s: %s changed%s", a->pos[0], c_n((uint64_t)any, "place"), c_has(a, "backup") ? ", the old file is beside it (.bak)" : "");
    free(q.p); free(o.p); return rc;
}
static int c_hex_cmd(CArgs *a) {
    const char *at_ = c_opt(a, "at"), *n_ = c_opt(a, "length"), *as = c_opt(a, "as"), *find = c_opt(a, "find"), *form = c_opt(a, "to"); const uint64_t row = c_num(a, "row", 16); uint64_t at = 0, n = UINT64_MAX, size; const int set = c_has(a, "set"), sum = c_has(a, "sum"), even = c_has(a, "entropy");
    WJBuf q = {0}, o = {0}; int rc, some = 0;
    if (at_ && c_place(at_, &at)) return c_usage("--at %s: a place like 4096 or 0x1000", at_);
    if (n_ && c_place(n_, &n)) return c_usage("--length %s: how many bytes, like 256 or 0x100", n_);
    if (row != 8 && row != 16 && row != 32) return c_usage("--row 8, 16 or 32");
    if (set + sum + even + (find != NULL) + (form != NULL) > 1) return c_usage("one of --set, --sum, --entropy, --find and --to");
    VcolView *v = c_view_open(a, "hex", set, &rc); if (!v) return rc;
    if (set) rc = c_hex_set(a, v);
    else if (sum || even) { if (!(rc = c_hex_steps(v, sum ? "sum" : "entropy", at, n, &o))) c_json_line(&o); }
    else if (!(rc = c_view_ask(v, "{\"do\":\"state\"}", &o))) {
        size = c_view_num(&o, "size"); uint64_t end = at > size ? at : n > size - at ? size : at + n;
        if (find) {
            const uint64_t most = c_num(a, "rows", UINT64_MAX); uint64_t hits = 0;
            while (!rc && at < end && hits < most && !c_stop) {
                q.n = 0; c_putf(&q, "{\"do\":\"find\",\"at\":%llu", (unsigned long long)at); c_set_text(&q, as ? "text" : "pattern", find); if (as) c_set_text(&q, "as", as); c_put(&q, "}"); wjb_put(&q, "", 1);
                if ((rc = c_view_ask(v, (const char *)q.p, &o))) break;
                WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), p = c_member(&j, x, "at"), nx = c_member(&j, x, "next"); const int hit = p >= 0 && j.node[p].t == WJ_INT, on = nx >= 0 && j.node[nx].t == WJ_INT; const uint64_t w = hit ? (uint64_t)j.node[p].v.i : on ? (uint64_t)j.node[nx].v.i : end; wj_free(&j);
                if (hit && w < end) { fprintf(c_file ? c_file : stdout, "0x%llX\n", (unsigned long long)w); some = 1; hits++; at = w + 1; } else if (!hit && on && w > at) at = w; else break;
            }
            if (!rc && !some) rc = CX_NONE;
        } else {
            if (!n_ && !form && c_tty(c_file ? c_file : stdout) && end - at > 512) end = at + 512;      /* on a terminal not a whole film */
            const uint64_t step = form ? VCOL_BYTES_WINDOW / 4 / 60 * 60 : 1u << 16;      /* a notation may work in groups of 3, 4 or 5 bytes: 60 has them all */
            if (form && end - at > step && strcmp(form, "hex") && strcmp(form, "hex-small")) rc = c_usage("--to %s: at most %llu bytes at once, with --length", form, (unsigned long long)step);
            for (uint64_t k = at; k < end && !rc && !c_stop; k += step) {
                const uint64_t m = end - k < step ? end - k : step; q.n = 0; c_putf(&q, "{\"do\":\"%s\",\"at\":%llu,\"length\":%llu", form ? "write" : "show", (unsigned long long)k, (unsigned long long)m);
                if (form || as) c_set_text(&q, "as", form ? form : as);
                if (!form) c_putf(&q, ",\"row\":%llu,\"colour\":%s", (unsigned long long)row, c_colour ? "true" : "false");
                c_put(&q, "}"); wjb_put(&q, "", 1); if (!(rc = c_view_ask(v, (const char *)q.p, &o))) c_view_text(&o, "text", form != NULL);
            }
            if (!rc && end < size && !n_) c_note("%llu more bytes: --at 0x%llX, or --length %llu for all", (unsigned long long)(size - end), (unsigned long long)end, (unsigned long long)size);
        }
    }
    free(q.p); free(o.p); return c_view_end(v, rc);
}

static int c_pdf(CArgs *a) {
    const char *svg = c_opt(a, "svg"), *find = c_opt(a, "find"); const uint64_t page = c_num(a, "page", 0); int rc; WJBuf q = {0}, o = {0};
    if (svg && !page) return c_usage("--svg FILE: with --page N, the page that is drawn");
    VcolView *v = c_view_open(a, "pdf", 0, &rc); if (!v) return rc;
    if (svg) { c_putf(&q, "{\"do\":\"page\",\"page\":%llu}", (unsigned long long)page); wjb_put(&q, "", 1); if (!(rc = c_view_ask(v, (const char *)q.p, &o))) rc = c_view_write(a, svg, &o, "svg"); }
    else if (find || c_has(a, "outline") || c_has(a, "fields")) {
        static const char *const hit[] = {"page", "at", "n", NULL}, *const head[] = {"title", "page", "depth", NULL}, *const field[] = {"id", "name", "kind", "value", "page", NULL};
        c_putf(&q, "{\"do\":\"%s\"", find ? "find" : c_has(a, "outline") ? "outline" : "fields"); if (find) { c_set_text(&q, "find", find); c_putf(&q, ",\"case\":%s", c_has(a, "ignore-case") ? "false" : "true"); } if (page && !c_has(a, "outline")) c_putf(&q, ",\"page\":%llu", (unsigned long long)page); c_put(&q, "}"); wjb_put(&q, "", 1);
        if (!(rc = c_view_ask(v, (const char *)q.p, &o)) && !c_list(c_form(a), &o, NULL, find ? hit : c_has(a, "outline") ? head : field)) rc = CX_NONE;
    } else {
        if (page) c_putf(&q, "{\"do\":\"text\",\"page\":%llu}", (unsigned long long)page); else c_put(&q, "{\"do\":\"text\"}");
        wjb_put(&q, "", 1); if (!(rc = c_view_ask(v, (const char *)q.p, &o)) && !c_view_text(&o, "text", 1)) c_note("%s: no text in it. Scanned pages are pictures", a->pos[0]);
    }
    free(q.p); free(o.p); return c_view_end(v, rc);
}

/* ---- tables of other programs, and pictures, sound and film */
static int c_data(CArgs *a) {
    static const char *const word[] = {"sheet", "separator"}; const uint64_t most = c_num(a, "rows", UINT64_MAX); uint64_t at = c_num(a, "at", 0), left = most; WJBuf m = {0}, q = {0}, o = {0}; int rc, some = 0;
    c_put(&m, "{\"header\":"); c_put(&m, c_has(a, "no-names") ? "false" : "true"); for (size_t k = 0; k < sizeof word / sizeof *word; k++) { const char *s = c_opt(a, word[k]); if (s) c_set_text(&m, word[k], k == 1 && !strcmp(s, "\\t") ? "\t" : s); } c_put(&m, "}"); wjb_put(&m, "", 1);
    c_view_more = (const char *)m.p; VcolView *v = c_view_open(a, "data", 0, &rc); c_view_more = NULL; free(m.p); if (!v) return rc;
    if (!(rc = c_view_ask(v, "{\"do\":\"state\"}", &o))) {
        if (c_has(a, "info")) c_json_line(&o);
        else {
            WJDoc j; COut t; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), c = c_member(&j, x, "columns"); const uint32_t nc = c < 0 ? 0 : (uint32_t)j.node[c].n; char **name = (char **)c_get((nc + 1ull) * sizeof *name);
            uint64_t y = (uint64_t)c + 1; for (uint32_t k = 0; k < nc; k++, y = wj_next(&j, y)) { name[k] = c_member_text(&j, (int64_t)y, "name"); if (!name[k]) name[k] = c_dup("", 0); }
            wj_free(&j); if (nc) c_out_open(&t, c_form(a), nc, (const char *const *)name);
            while (nc && left && !rc && !c_stop) {
                const uint64_t want = left < 5000 ? left : 5000; uint64_t got = 0; q.n = 0; c_putf(&q, "{\"do\":\"rows\",\"at\":%llu,\"count\":%llu}", (unsigned long long)at, (unsigned long long)want); wjb_put(&q, "", 1);
                if ((rc = c_view_ask(v, (const char *)q.p, &o))) break;
                wj_init(&j); const int64_t r = c_member(&j, wj_parse(&j, o.p, o.n), "rows"); got = r < 0 ? 0 : j.node[r].n;
                uint64_t w = (uint64_t)r + 1; for (uint64_t k = 0; k < got; k++, w = wj_next(&j, w)) { uint64_t z = w + 1; for (uint32_t i = 0; i < nc; i++) { if (i < j.node[w].n) { c_out_node(&t, &j, (int64_t)z); z = wj_next(&j, z); } else c_out(&t, CT_NULL, NULL, 0); } }
                wj_free(&j); at += got; left -= got; some |= got != 0; if (got < want) break;
            }
            if (nc) c_out_close(&t);
            for (uint32_t k = 0; k < nc; k++) free(name[k]);
            free(name); if (!rc && !some) rc = CX_NONE;
        }
    }
    free(q.p); free(o.p); return c_view_end(v, rc);
}
static int c_media(CArgs *a) {                                        /* --do STEP, again for more, in their order; then --save */
    const char *save = c_opt(a, "save"); int rc, steps = 0; for (uint32_t k = 0; k < a->nv; k++) steps += !strcmp(a->v[k].o->name, "do"); WJBuf q = {0}, o = {0};
    if (steps && !save) return c_usage("--do changes a copy: --save NEW says where it goes");
    if (c_has(a, "notes") && save) return c_usage("--notes stands alone");
    if (save && !c_has(a, "force") && vu_exists(c_path(save)) == 1) return c_say(VU_E_EXISTS, "%s: it exists already (--force replaces it)", save);
    VcolView *v = c_view_open(a, "media", save != NULL, &rc); if (!v) return rc;
    for (uint32_t k = 0; k < a->nv && !rc && !c_stop; k++) if (!strcmp(a->v[k].o->name, "do")) {
        const char *s = a->v[k].val; a->v[k].seen = 1; WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)s, strlen(s)); if (x < 0 || c_member(&j, x, "do") < 0) rc = c_usage("--do '%s': a step like {\"do\":\"turn\",\"degrees\":90}", s); wj_free(&j);
        if (!rc) rc = c_view_ask(v, s, &o);
    }
    if (!rc && !c_stop) {
        if (save) { const uint64_t good = c_num(a, "quality", 0); c_put(&q, "{\"do\":\"save\""); c_set_text(&q, "path", c_path(save)); if (good) c_putf(&q, ",\"quality\":%llu", (unsigned long long)good); if (c_has(a, "force")) c_put(&q, ",\"replace\":true"); if (c_has(a, "loss")) c_put(&q, ",\"loss\":true"); c_put(&q, "}"); }
        else c_put(&q, c_has(a, "notes") ? "{\"do\":\"notes\"}" : "{\"do\":\"state\"}");
        wjb_put(&q, "", 1); if (!(rc = c_view_ask(v, (const char *)q.p, &o))) { if (save) c_note("%s is written", save); else c_json_line(&o); }
    }
    free(q.p); free(o.p); return c_view_end(v, rc);
}

/* ================================================================ other programs */

static int c_link(const WJBuf *q, WJBuf *o) { char err[1200] = ""; o->n = 0; const int r = vcol_link((const char *)q->p, q->n, o, err, sizeof err); return r ? c_say(r, "%s", err) : CX_OK; }
static int c_open_cmd(CArgs *a) {
    static const char *const word[] = {"take", "state", "close"}, *const copies[] = {"id", "name", "changed", "busy", NULL}, *const apps[] = {"id", "name", "usual", NULL}; const char *app = c_opt(a, "app"), *id = NULL, *what = NULL; WJBuf q = {0}, o = {0}, at = {0}; char err[1200] = ""; int rc = CX_OK;
    for (int k = 0; k < 3; k++) { const char *s = c_opt(a, word[k]); if (s && what) return c_usage("one of --take, --state and --close"); if (s) { id = s; what = word[k]; } }
    if (c_has(a, "list") || what) {
        if (a->n || app || (what && c_has(a, "list"))) return c_usage("--list, --take, --state and --close stand alone");
        c_putf(&q, "{\"do\":\"%s\"", what ? what : "list"); if (id) c_set_text(&q, "id", id); if (what && *what == 't' && c_has(a, "anyway")) c_put(&q, ",\"anyway\":true"); if (what && *what == 'c' && c_has(a, "drop")) c_put(&q, ",\"drop\":true"); c_put(&q, "}");
        if (!(rc = c_link(&q, &o))) { if (what) c_json_line(&o); else if (!c_list(c_form(a), &o, NULL, copies)) rc = CX_NONE; }
        free(q.p); free(o.p); return rc;
    }
    if (a->n != 1) return c_usage("which file? vcol open FILE, or --list");
    const char *in = vcol_in_place(a->pos[0]), *name = c_opt(a, "name"); char *host = in ? c_dup(a->pos[0], (size_t)(in - a->pos[0])) : NULL; int r;
    if (in && (r = vcol_view_place(c_path(host), in + 2, &at, err, sizeof err))) rc = c_say(r, "%s", err);
    else if (!app) {                                                  /* which programs there are */
        c_put(&q, "{\"do\":\"apps\""); c_set_text(&q, "name", name ? name : in ? in + 2 : a->pos[0]); c_put(&q, "}");
        if (!(rc = c_link(&q, &o))) { if (!c_list(c_form(a), &o, "apps", apps)) { c_note("this computer knows no program for it"); rc = CX_NONE; } else c_note("vcol open '%s' --app ID opens it", a->pos[0]); }
    } else {
        c_put(&q, "{\"do\":\"open\""); c_set_text(&q, "app", app); if (name) c_set_text(&q, "name", name); if (c_has(a, "edit")) c_put(&q, ",\"edit\":true");
        if (in) { c_put(&q, ","); wjb_put(&q, at.p, at.n); } else c_set_text(&q, "path", c_path(a->pos[0]));
        c_put(&q, "}");
        if (!(rc = c_link(&q, &o))) { WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n); char *no = c_member_text(&j, x, "id"); if (no) { fprintf(c_file ? c_file : stdout, "%s\n", no); c_note(c_has(a, "edit") ? "a copy is open. vcol open --take %s brings it back when it was saved, --close %s ends it" : "a copy is open to look at. vcol open --close %s%.0s ends it", no, no); } free(no); wj_free(&j); }
    }
    free(host); free(q.p); free(o.p); free(at.p); return rc;
}

/* vcol search: vcol_search of utils/viewers/regex, again and again until there is no "next" */
static void c_search_line(const WJDoc *j, int64_t h, const char *file, int count) {
    FILE *f = c_file ? c_file : stdout; static const char *const where[] = {"path", "database", "table", "column"}; WJBuf o = {0}; char *t = c_member_text(j, h, "text");
    c_clean((const uint8_t *)file, strlen(file), 0, &o);
    for (int k = 0; k < 4; k++) { char *w = c_member_text(j, h, where[k]); if (w && *w && strcmp(w, c_path(file))) { c_put(&o, k == 3 ? "." : k ? ":" : "::"); c_clean((const uint8_t *)w, strlen(w), 0, &o); } free(w); }
    if (c_member(j, h, "version") >= 0) c_putf(&o, "@%llu", (unsigned long long)c_member_num(j, h, "version"));
    if (count) c_putf(&o, ":%llu", (unsigned long long)c_member_num(j, h, "hits"));
    else { if (c_member(j, h, "row") >= 0) c_putf(&o, "[%llu]", (unsigned long long)c_member_num(j, h, "row")); if (c_member(j, h, "page") >= 0) c_putf(&o, ":page %llu", (unsigned long long)c_member_num(j, h, "page")); c_putf(&o, ":%llu:", (unsigned long long)c_member_num(j, h, "line")); if (t) c_clean((const uint8_t *)t, strlen(t), 0, &o); }
    c_put(&o, "\n"); fwrite(o.p, 1, (size_t)o.n, f); free(o.p); free(t);
}
static int c_search(CArgs *a) {
    static const char *const flag[] = {"word", "hex", "across", "versions", "binary"}; const int count = c_has(a, "count"), json = c_form(a) == CP_JSON; const uint64_t most = c_num(a, "rows", UINT64_MAX); uint64_t left = most; int rc = CX_OK, some = 0, wrong = 0;
    if (c_has(a, "ignore-case") && c_has(a, "case")) return c_usage("--ignore-case or --case, not both");
    c_stoppable = 1;
    for (uint32_t i = 1; i < a->n && left && !c_stop; i++) {
        const char *p = c_path(a->pos[i]), *is = c_has(a, "bytes") ? NULL : c_kind(p), *place = !is ? "path" : !strcmp(is, "archive") ? "archive" : !strcmp(is, "file system") ? "disk" : !strcmp(is, "encrypted") ? "path" : "table"; WJBuf q = {0}, o = {0}, next = {0};
        do {
            char err[1200] = ""; const uint64_t want = left < 1000 ? left : 1000; q.n = 0; c_putf(&q, "{\"do\":\"%s\"", count ? "count" : "find"); c_set_text(&q, "pattern", a->pos[0]); c_set_text(&q, place, p);
            if (c_has(a, "ignore-case")) c_put(&q, ",\"case\":false");
            if (c_has(a, "case")) c_put(&q, ",\"case\":true");
            if (c_has(a, "plain")) c_put(&q, ",\"regex\":false");
            for (size_t k = 0; k < sizeof flag / sizeof *flag; k++) if (c_has(a, flag[k])) c_putf(&q, ",\"%s\":true", flag[k]);
            if (*place == 'a' || *place == 'd') { c_set_text(&q, "in", c_opt(a, "in")); c_set_text(&q, "name", c_opt(a, "name")); }
            if (*place == 't') c_set_text(&q, "tables", c_opt(a, "table"));
            { const char *v = c_opt(a, "version"); uint64_t n; if (v && c_number(v, &n)) c_putf(&q, ",\"version\":%llu", (unsigned long long)n); else c_set_text(&q, "version", v); }
            if (!count) c_putf(&q, ",\"most\":%llu", (unsigned long long)want);
            if (next.n) { c_put(&q, ",\"next\":"); wjb_put(&q, next.p, next.n); }
            c_put(&q, "}"); o.n = next.n = 0; const int r = vcol_search((const char *)q.p, q.n, &o, err, sizeof err); if (r) { wrong = c_say(r, "%s", err); break; }
            WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), l = c_member(&j, x, count ? "in" : "hits"), s = c_member(&j, x, "skipped"), z = c_member(&j, x, "next"); if (l < 0 || s < 0) { wj_free(&j); wrong = c_say(VU_E_OTHER, "an answer is broken"); break; }
            if (z >= 0 && j.node[z].t == WJ_OBJ) wj_dump(&j, (uint64_t)z, 0, &next);
            some |= j.node[l].n != 0; if (!count) left -= j.node[l].n < left ? j.node[l].n : left;
            if (json) c_json_line(&o); else { uint64_t y = (uint64_t)l + 1; for (uint64_t k = 0; k < j.node[l].n; k++, y = wj_next(&j, y)) c_search_line(&j, (int64_t)y, a->pos[i], count); }
            uint64_t y = (uint64_t)s + 1; for (uint64_t k = 0; k < j.node[s].n; k++, y = wj_next(&j, y)) { char *n = c_member_text(&j, (int64_t)y, "path"), *t = n ? NULL : c_member_text(&j, (int64_t)y, "table"), *u = n ? NULL : c_member_text(&j, (int64_t)y, "column"), *e = c_member_text(&j, (int64_t)y, "error"); char w[40] = ""; if (c_member(&j, (int64_t)y, "row") >= 0) snprintf(w, sizeof w, "[%llu]", (unsigned long long)c_member_num(&j, (int64_t)y, "row")); c_note("left out: %s%s%s%s%s: %s", n ? n : a->pos[i], t ? "::" : "", t ? t : "", u ? "." : "", u ? u : "", e ? e : ""); if (*w) c_note("  in row %s", w); free(n); free(t); free(u); free(e); }
            wj_free(&j);
        } while (next.n && left && !c_stop);
        free(q.p); free(o.p); free(next.p);
    }
    c_stoppable = 0; rc = c_stop ? CX_STOPPED : wrong ? wrong : some ? CX_OK : CX_NONE; return rc;
}
