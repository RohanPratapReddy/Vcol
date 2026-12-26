/* print.c: rows as a table, tab-separated text, CSV or JSON lines */

#define C_HOLD 256                                                     /* rows a table waits for before the widths of its columns are fixed */
#define C_CELL 48                                                      /* a longer value is cut in a table, except with --wide */

static int c_form(const CArgs *a) { return c_has(a, "json") ? CP_JSON : c_has(a, "csv") ? CP_CSV : c_has(a, "tsv") ? CP_TSV : c_has(a, "grid") ? CP_TABLE : CP_AUTO; }
static int c_wide, c_no_header;

static const char *c_size(uint64_t b, char out[24]) {
    static const char *const u[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    double x = (double)b;
    int k = 0;
    while (x >= 1024 && k < 6) { x /= 1024; k++; }
    snprintf(out, 24, k && x < 10 ? "%.1f %s" : "%.0f %s", x, u[k]);
    return out;
}
static void c_out_open(COut *o, int form, uint32_t nc, const char *const *names) {
    memset(o, 0, sizeof *o);
    o->f = c_file ? c_file : stdout;
    o->tty = c_tty(o->f);
    o->form = form != CP_AUTO ? form : o->tty ? CP_TABLE : CP_TSV;
    o->wide = c_wide; o->header = !c_no_header; o->open = 1;
    o->nc = nc;
    o->name = (char **)c_get((nc + 1) * sizeof *o->name);
    o->w = (uint32_t *)c_get((nc + 1) * sizeof *o->w);
    for (uint32_t k = 0; k < nc; k++) o->name[k] = c_dup(names[k], strlen(names[k]));
    o->named = o->form == CP_TABLE || o->form == CP_JSON || !o->header;
}
static void c_out_names(COut *o) {                                     /* the first line of CSV and of tab-separated text */
    if (o->named) return;
    o->named = 1;
    for (uint32_t k = 0; k < o->nc; k++) c_out(o, CT_TEXT, o->name[k], strlen(o->name[k]));
    o->rows = 0;
}
static void c_line(COut *o) {                                          /* a whole line goes out */
    if (o->tty && o->form != CP_TABLE) { o->tmp.n = 0; c_clean(o->line.p, o->line.n, 0, &o->tmp); fwrite(o->tmp.p, 1, (size_t)o->tmp.n, o->f); }
    else if (o->line.n) fwrite(o->line.p, 1, (size_t)o->line.n, o->f);
    fputc('\n', o->f);
    o->line.n = 0;
}
static void c_pad(WJBuf *b, uint32_t n) { while (n--) wjb_put(b, " ", 1); }
static void c_table_row(COut *o, const uint8_t *text, const uint64_t *end, uint64_t from, const uint8_t *type) {
    for (uint32_t k = 0; k < o->nc; k++) {
        uint64_t a = k ? end[k - 1] : from, n = end[k] - a;
        int right = type[k] == CT_NUMBER;
        o->tmp.n = 0;
        uint32_t w = c_clean(text + a, n, o->wide ? 0 : C_CELL, &o->tmp), room = o->w[k] > w ? o->w[k] - w : 0;
        if (k) c_put(&o->line, "  ");
        if (right) c_pad(&o->line, room);
        if (c_colour && type[k] == CT_NULL) c_put(&o->line, "\x1b[90m");
        wjb_put(&o->line, o->tmp.p, o->tmp.n);
        if (c_colour && type[k] == CT_NULL) c_put(&o->line, "\x1b[0m");
        if (!right && k + 1 < o->nc) c_pad(&o->line, room);
    }
    c_line(o);
}
static void c_table_out(COut *o) {                                     /* the rows that waited */
    uint64_t rows = o->nc ? o->ncell / o->nc : 0;
    if (!o->known) {
        o->known = 1;
        uint8_t *num = (uint8_t *)c_get(o->nc + 1);
        for (uint32_t k = 0; k < o->nc; k++) {
            int seen = 0, all = 1;
            o->tmp.n = 0;
            o->w[k] = c_clean((const uint8_t *)o->name[k], strlen(o->name[k]), o->wide ? 0 : C_CELL, &o->tmp);
            for (uint64_t r = 0; r < rows; r++) {
                uint64_t c = r * o->nc + k, a = c ? o->end[c - 1] : 0;
                o->tmp.n = 0;
                uint32_t w = c_clean(o->held.p + a, o->end[c] - a, o->wide ? 0 : C_CELL, &o->tmp);
                if (w > o->w[k]) o->w[k] = w;
                if (o->type[c] != CT_NULL) { seen = 1; all &= o->type[c] == CT_NUMBER; }
            }
            num[k] = seen && all;
        }
        if (o->header) {
            for (int line = 0; line < 2; line++) {
                if (c_colour) c_put(&o->line, line ? "\x1b[90m" : "\x1b[1m");
                for (uint32_t k = 0; k < o->nc; k++) {
                    if (k) c_put(&o->line, "  ");
                    if (line) { for (uint32_t q = 0; q < o->w[k]; q++) c_put(&o->line, "-"); continue; }
                    o->tmp.n = 0;
                    uint32_t w = c_clean((const uint8_t *)o->name[k], strlen(o->name[k]), o->wide ? 0 : C_CELL, &o->tmp);
                    if (num[k]) c_pad(&o->line, o->w[k] - w);
                    wjb_put(&o->line, o->tmp.p, o->tmp.n);
                    if (!num[k] && k + 1 < o->nc) c_pad(&o->line, o->w[k] - w);
                }
                if (c_colour) c_put(&o->line, "\x1b[0m");
                c_line(o);
            }
        }
        free(num);
    }
    for (uint64_t r = 0; r < rows; r++) c_table_row(o, o->held.p, o->end + r * o->nc, r ? o->end[r * o->nc - 1] : 0, o->type + r * o->nc);
    o->ncell = 0; o->held.n = 0;
}
static void c_text_json(const uint8_t *p, uint64_t n, WJBuf *out) {
    if (wj_utf8(p, n)) { wj_quote(p, n, 0, out); return; }
    c_put(out, "\"");                                                  /* not text: as \x hex, so that nothing is lost */
    c_put(out, "\\\\x");
    for (uint64_t k = 0; k < n; k++) c_putf(out, "%02x", p[k]);
    c_put(out, "\"");
}
static void c_out(COut *o, int type, const void *q, uint64_t n) {
    c_out_names(o);
    const uint8_t *p = (const uint8_t *)q;
    WJBuf hex = {NULL, 0, 0};
    uint32_t k = o->at;
    if (type == CT_BYTES) { c_put(&hex, "\\x"); for (uint64_t b = 0; b < n; b++) c_putf(&hex, "%02x", p[b]); p = hex.p; n = hex.n; type = CT_TEXT; }
    if (o->form == CP_TABLE) {
        if (o->ncell == o->cap) { o->cap = o->cap ? o->cap * 2 : 256; o->end = (uint64_t *)c_more(o->end, (size_t)o->cap * 8); o->type = (uint8_t *)c_more(o->type, (size_t)o->cap); }
        if (type == CT_NULL) c_put(&o->held, "null"); else wjb_put(&o->held, p, n);
        o->end[o->ncell] = o->held.n; o->type[o->ncell++] = (uint8_t)type;
    } else if (o->form == CP_JSON) {
        c_put(&o->line, k ? "," : "{");
        c_text_json((const uint8_t *)o->name[k], strlen(o->name[k]), &o->line);
        c_put(&o->line, ":");
        if (type == CT_NULL) c_put(&o->line, "null");
        else if (type == CT_NUMBER && n && (p[n - 1] < '0' || p[n - 1] > '9')) c_text_json(p, n, &o->line);      /* nan and infinity are no JSON */
        else if (type == CT_TEXT) c_text_json(p, n, &o->line);
        else wjb_put(&o->line, p, n);
    } else if (o->form == CP_CSV) {
        if (k) c_put(&o->line, ",");
        int quote = type != CT_NULL && !n;                             /* "" is an empty text, nothing at all is null */
        for (uint64_t b = 0; type != CT_NULL && b < n; b++) quote |= p[b] == ',' || p[b] == '"' || p[b] == '\n' || p[b] == '\r';
        if (type != CT_NULL && quote) { c_put(&o->line, "\""); for (uint64_t b = 0; b < n; b++) { if (p[b] == '"') c_put(&o->line, "\""); wjb_put(&o->line, p + b, 1); } c_put(&o->line, "\""); }
        else if (type != CT_NULL) wjb_put(&o->line, p, n);
    } else {                                                           /* as COPY of PostgreSQL writes it: \N is null */
        if (k) c_put(&o->line, "\t");
        if (type == CT_NULL) c_put(&o->line, "\\N");
        else for (uint64_t b = 0; b < n; b++) {
            const char *e = p[b] == '\t' ? "\\t" : p[b] == '\n' ? "\\n" : p[b] == '\r' ? "\\r" : p[b] == '\\' ? "\\\\" : NULL;
            if (e) c_put(&o->line, e); else wjb_put(&o->line, p + b, 1);
        }
    }
    free(hex.p);
    if (++o->at < o->nc) return;
    o->at = 0; o->rows++;
    if (o->form == CP_TABLE) { if (o->ncell >= (uint64_t)C_HOLD * o->nc || o->held.n > 8u << 20) c_table_out(o); return; }
    if (o->form == CP_JSON) c_put(&o->line, "}");
    c_line(o);
}
static void c_outf(COut *o, int type, const char *format, ...) {
    char t[1024];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(t, sizeof t, format, ap);
    va_end(ap);
    c_out(o, type, t, n < 0 ? 0 : (size_t)n < sizeof t ? (uint64_t)n : sizeof t - 1);
}
static void c_out_json(COut *o, const char *j, uint64_t n) {
    if (!n || (n == 4 && !memcmp(j, "null", 4))) { c_out(o, CT_NULL, NULL, 0); return; }
    if (j[0] == '"') {
        WJDoc d;
        wj_init(&d);
        int64_t x = wj_parse(&d, (const uint8_t *)j, n);
        if (x >= 0 && d.node[x].t == WJ_STR) c_out(o, CT_TEXT, d.text + d.node[x].v.s.a, d.node[x].v.s.b); else c_out(o, CT_TEXT, j, n);
        wj_free(&d);
        return;
    }
    c_out(o, j[0] == '-' || (j[0] >= '0' && j[0] <= '9') ? CT_NUMBER : j[0] == 't' || j[0] == 'f' ? CT_BOOL : j[0] == '{' || j[0] == '[' ? CT_JSON : CT_NUMBER, j, n);
}
static void c_out_drop(COut *o) {                                       /* without a last word: no rows, no names */
    if (!o->open) return;
    for (uint32_t k = 0; k < o->nc; k++) free(o->name[k]);
    free(o->name); free(o->w); free(o->end); free(o->type); free(o->line.p); free(o->held.p); free(o->tmp.p);
    memset(o, 0, sizeof *o);
}
static void c_out_close(COut *o) {
    if (!o->open) return;
    c_out_names(o);
    if (o->form == CP_TABLE && o->nc) c_table_out(o);
    fflush(o->f);
    c_out_drop(o);
}
