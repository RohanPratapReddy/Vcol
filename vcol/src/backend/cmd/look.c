/* look.c: ls cat head tail wc stat du file schema diff, and grep find cut */

/* ================================================================ patterns
 * . [a-z] [^a-z] * + ? ^ $ | and \d \w \s \D \W \S; a backslash takes the meaning of any other sign away. No groups. The same on every system, and no pattern takes for ever:
 * only single characters are repeated. */
typedef struct { const char *p; size_t n; int fixed, fold; const char *has; size_t nhas; int all; } CRe;      /* has: plain text that stands in everything the pattern fits; all: it is the pattern */

static uint32_t re_fold(uint32_t c, int fold) { return fold && c >= 'A' && c <= 'Z' ? c + 32 : c; }
static uint32_t re_char(const uint8_t *s, uint64_t n, uint32_t *c) { uint32_t l = c_utf8(s, n, c); if (!l) { *c = 0x110000u + s[0]; l = 1; } return l; }
static size_t re_atom(const char *p, const char *e) {                  /* its length, 0: it is not whole */
    uint32_t c;
    if (*p == '\\') return p + 1 < e ? 1 + re_char((const uint8_t *)p + 1, (uint64_t)(e - p - 1), &c) : 0;
    if (*p != '[') return re_char((const uint8_t *)p, (uint64_t)(e - p), &c);
    const char *q = p + 1;
    if (q < e && *q == '^') q++;
    if (q < e && *q == ']') q++;
    for (; q < e && *q != ']'; q++) if (*q == '\\' && ++q == e) return 0;
    return q < e ? (size_t)(q - p) + 1 : 0;
}
static int re_kind(char k, uint32_t c) {                               /* \d \w \s; -1: k is not one of them */
    int d = c >= '0' && c <= '9', w = d || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 128 && c < 0x110000u), s = c == ' ' || (c >= 9 && c <= 13);
    switch (k) { case 'd': return d; case 'D': return !d; case 'w': return w; case 'W': return !w; case 's': return s; case 'S': return !s; default: return -1; }
}
static uint32_t re_one(const char *p, size_t n, const uint8_t *s, const uint8_t *e, int fold) {      /* bytes of s that the atom takes, 0: it does not fit */
    uint32_t c, l, x;
    if (s >= e) return 0;
    l = re_char(s, (uint64_t)(e - s), &c); c = re_fold(c, fold);
    if (*p == '.') return l;
    if (*p == '\\') { int k = re_kind(p[1], c); if (k >= 0) return k ? l : 0; re_char((const uint8_t *)p + 1, n - 1, &x); return re_fold(x, fold) == c ? l : 0; }
    if (*p != '[') { re_char((const uint8_t *)p, n, &x); return re_fold(x, fold) == c ? l : 0; }
    const char *q = p + 1, *end = p + n - 1;
    int not = *q == '^', in = 0;
    if (not) q++;
    while (q < end) {
        uint32_t a, b;
        if (*q == '\\') { int k = re_kind(q[1], c); if (k >= 0) { in |= k; q += 2; continue; } q++; }
        q += re_char((const uint8_t *)q, (uint64_t)(end - q), &a); b = a;
        if (q + 1 < end && *q == '-') { q++; if (*q == '\\') q++; q += re_char((const uint8_t *)q, (uint64_t)(end - q), &b); }
        in |= (c >= re_fold(a, fold) && c <= re_fold(b, fold)) || (c >= a && c <= b);
    }
    return in != not ? l : 0;
}
static int re_here(const char *p, const char *pe, const uint8_t *s, const uint8_t *e, int fold) {
    while (p < pe) {
        if (*p == '$' && p + 1 == pe) return s == e;
        size_t n = re_atom(p, pe);
        char q = p + n < pe ? p[n] : 0;
        if (q != '*' && q != '+' && q != '?') { uint32_t l = re_one(p, n, s, e, fold); if (!l) return 0; s += l; p += n; continue; }
        const uint8_t *t = s;
        uint32_t l;
        const char *rest = p + n + 1;
        if (q == '?') { if ((l = re_one(p, n, s, e, fold)) && re_here(rest, pe, s + l, e, fold)) return 1; p = rest; continue; }
        if (q == '+') { if (!(l = re_one(p, n, t, e, fold))) return 0; t += l; }
        for (;;) { if (re_here(rest, pe, t, e, fold)) return 1; if (!(l = re_one(p, n, t, e, fold))) return 0; t += l; }
    }
    return 1;
}
static int re_check(const CRe *r) {
    if (r->fixed) return CX_OK;
    int signs = 0;
    for (const char *p = r->p, *e = p + r->n; p < e;) {
        size_t n = re_atom(p, e);
        if (!n) return c_usage("the pattern ends in the middle of [..] or \\. For plain text there is --fixed");
        if (*p == '(' || *p == ')') return c_usage("patterns have no groups: \\( is a bracket, or use --fixed");
        if ((*p == '*' || *p == '+' || *p == '?') && (p == r->p || p[-1] == '|')) return c_usage("nothing stands before '%c': \\%c is the sign itself, or use --fixed", *p, *p);
        p += n;
        if (p < e && (*p == '*' || *p == '+' || *p == '?')) { signs++; p++; if (p < e && (*p == '*' || *p == '+' || *p == '?')) return c_usage("'%c' cannot be repeated", p[-1]); }
    }
    return signs > 8 ? c_usage("a pattern can have 8 of * + ?") : CX_OK;      /* the time grows with the length of the text for each of them */
}
static void re_plain(CRe *r) {                                        /* the longest row of characters that stand for themselves, once each, in a pattern without | */
    if (r->fold) return;
    if (r->fixed) { r->has = r->p; r->nhas = r->n; r->all = 1; return; }
    const char *from = r->p, *e = r->p + r->n;
    for (const char *p = r->p; p < e;) {
        const size_t n = re_atom(p, e);
        const char q = p + n < e ? p[n] : 0;
        if (*p == '|') { r->nhas = 0; return; }
        const int plain = !strchr(".[\\^$", *p) && q != '*' && q != '?';
        if (plain && (size_t)(p + n - from) > r->nhas) { r->has = from; r->nhas = (size_t)(p + n - from); }
        p += n;
        if (q == '*' || q == '?' || q == '+') p++;
        if (!plain || q == '+') from = p;
    }
    r->all = r->nhas == r->n;
}
static int re_find(const CRe *r, const uint8_t *s, uint64_t n) {
    const uint8_t *e = s + n;
    if (r->nhas) { const int in = v9_memmem(s, (size_t)n, r->has, r->nhas) != NULL; if (!in || r->all) return in; }
    if (r->fixed) {
        for (const uint8_t *t = s; (uint64_t)(e - t) >= r->n; t++) { size_t k = 0; while (k < r->n && re_fold(t[k], r->fold) == re_fold((uint8_t)r->p[k], r->fold)) k++; if (k == r->n) return 1; }
        return 0;
    }
    for (const char *p = r->p, *pe = r->p + r->n;;) {
        const char *q = p;
        while (q < pe && *q != '|') q += re_atom(q, pe);
        if (p < q && *p == '^') { if (re_here(p + 1, q, s, e, r->fold)) return 1; }
        else for (const uint8_t *t = s;;) { uint32_t c; if (re_here(p, q, t, e, r->fold)) return 1; if (t >= e) break; t += re_char(t, (uint64_t)(e - t), &c); }
        if (q >= pe) return 0;
        p = q + 1;
    }
}

/* ================================================================ rows */

/* bytes are shown as they are written in a condition: x'0a1b' */
static int c_is_bytes(const W5Val *v) { return v->kind == W5V_BYTES && (v->dtype == W5T_BYTE || v->dtype == W5T_BYTES); }
static void c_hex(const W5Val *v, uint64_t r, WJBuf *t) {
    c_put(t, "x'"); w5v_hex(v, r, t); c_put(t, "'");
}
static void c_value(COut *o, const W5Val *v, uint64_t r, WJBuf *t) {
    if (v->valid && !v->valid[r]) { c_out(o, CT_NULL, NULL, 0); return; }
    if (c_is_bytes(v)) { t->n = 0; c_hex(v, r, t); c_out(o, CT_TEXT, t->p, t->n); return; }
    if (v->kind == W5V_BYTES && !v->json && !v->formats) { uint64_t a = r ? v->ends[r - 1] : 0; c_out(o, CT_TEXT, v->bytes + a, v->ends[r] - a); return; }
    t->n = 0;
    if (w5v_json(v, r, 0, t)) { t->n = 0; if (w5v_json(v, r, 1, t)) { c_out(o, CT_TEXT, "(cannot be shown)", 17); return; } }
    c_out_json(o, (const char *)t->p, t->n);
}
static int c_value_fits(const CRe *re, const W5Val *v, uint64_t r, WJBuf *t) {
    if (v->valid && !v->valid[r]) return 0;
    if (c_is_bytes(v)) { t->n = 0; c_hex(v, r, t); return re_find(re, t->p, t->n); }
    if (v->kind == W5V_BYTES && !v->json && !v->formats) { uint64_t a = r ? v->ends[r - 1] : 0; return re_find(re, v->bytes + a, v->ends[r] - a); }
    t->n = 0;
    if (w5v_json(v, r, 0, t)) return 0;
    if (t->n < 2 || t->p[0] != '"') return re_find(re, t->p, t->n);
    WJDoc d;
    wj_init(&d);
    int64_t x = wj_parse(&d, t->p, t->n);
    int hit = x >= 0 && d.node[x].t == WJ_STR && re_find(re, d.text + d.node[x].v.s.a, d.node[x].v.s.b);
    wj_free(&d);
    return hit;
}
typedef struct {
    const CArgs *a;
    COut o;                                                            /* opened by the first table */
    CNames cols; CWhere w;
    const CRe *re; int invert, count;                                  /* grep */
    int number;                                                        /* with the number of every row */
    uint64_t skip, most, found;                                        /* found: rows that passed */
} CShow;
enum { RE_SLICE = 4096 };
typedef struct { const CRe *re; const W5Val *v; uint32_t nc; uint64_t n; uint8_t *hit; } CFits;
static void c_fits_slice(uint64_t k, void *p) {
    const CFits *x = (const CFits *)p;
    WJBuf t = {NULL, 0, 0};
    for (uint64_t r = k * RE_SLICE, end = x->n - r < RE_SLICE ? x->n : r + RE_SLICE; r < end; r++) { int hit = 0; for (uint32_t c = 0; c < x->nc && !hit; c++) hit = c_value_fits(x->re, &x->v[c], r, &t); x->hit[r] = (uint8_t)hit; }
    free(t.p);
}
static int c_show(CShow *h, const char *address) {
    char err[512] = "";
    int rc;
    W5Many *s = c_open(h->a, address, &rc);
    if (!s) return rc;
    uint32_t *cols = NULL, nc = 0;
    W5Pred *p = NULL;
    W5Scan *sc = NULL;
    W5Val *v = NULL;
    uint64_t *ids = NULL;
    uint8_t *hits = NULL;
    WJBuf t = {NULL, 0, 0};
    if ((rc = c_cols_of(s, &h->cols, &cols, &nc)) || (rc = c_preds(s, &h->w, &p))) goto out;
    if (!nc) { rc = c_say(VU_E_SCHEMA, "the table has no columns"); goto out; }
    if (!h->o.open && !h->count) {
        const char **names = (const char **)c_get((nc + 1) * sizeof *names);
        if (h->number) names[0] = "row";
        for (uint32_t k = 0; k < nc; k++) { uint32_t l; const uint8_t *m = w5set_col_name(s, cols[k], &l); names[k + (uint32_t)h->number] = c_dup((const char *)m, l); }
        c_out_open(&h->o, c_form(h->a), nc + (uint32_t)h->number, names);
        for (uint32_t k = 0; k < nc; k++) free((void *)(uintptr_t)names[k + (uint32_t)h->number]);
        free((void *)names);
    }
    W5ScanOpt so;
    memset(&so, 0, sizeof so);
    so.cols = cols; so.nc = nc; so.preds = p; so.npreds = h->w.n; so.match_any = h->w.any; so.batch_bytes = 64ull << 20;
    if (!h->re && !h->w.n) {                                           /* plain rows: only what is asked for is read */
        uint64_t rows = w5set_rows(s);
        if (h->skip >= rows) { h->skip -= rows; goto out; }
        so.start = h->skip; h->skip = 0;
        if (h->most < rows - so.start) { if (!h->most) goto out; so.count = h->most; }
    }
    if (h->most < 65536) so.batch_rows = h->re ? 65536 : h->most ? h->most : 1;
    if (!(sc = w5scan_open_opt(s, &so, err, sizeof err))) { rc = c_w5(err); goto out; }
    v = (W5Val *)c_get((nc + 1) * sizeof *v);
    c_stoppable = 1;
    while (!rc && h->most && !c_stop) {
        uint64_t n = 0;
        int more = w5scan_next(sc, v, &n, err, sizeof err);
        if (more < 0) { rc = c_w5(err); break; }
        if (!more) break;
        if (h->number) { ids = (uint64_t *)c_more(ids, (size_t)(n + 1) * 8); w5scan_rows(sc, ids); }
        if (h->re) {
            CFits x = {h->re, v, nc, n, hits = (uint8_t *)c_more(hits, (size_t)n + 1)};
            w5_map((int)v9_ncpus(), (n + RE_SLICE - 1) / RE_SLICE, c_fits_slice, &x);
        }
        for (uint64_t r = 0; r < n && h->most; r++) {
            if (h->re && hits[r] == h->invert) continue;
            if (h->skip) { h->skip--; continue; }
            h->found++; h->most--;
            if (h->count) continue;
            if (h->number) c_outf(&h->o, CT_NUMBER, "%llu", (unsigned long long)ids[r]);
            for (uint32_t k = 0; k < nc; k++) c_value(&h->o, &v[k], r, &t);
        }
        for (uint32_t k = 0; k < nc; k++) w5v_free(&v[k]);
        if (h->o.open && ferror(h->o.f)) rc = c_say(VU_E_IO, "the output cannot be written");
    }
    c_stoppable = 0;
    if (c_stop && !rc) { c_out_close(&h->o); rc = c_say(VU_E_OTHER, "stopped"); }
out:
    if (sc) w5scan_close(sc);
    w5set_close(s);
    free(cols); free(p); free(v); free(ids); free(hits); free(t.p);
    return rc;
}
static int c_total(const CArgs *a, const CTabs *t, const CWhere *w, uint64_t *out) {      /* rows that pass */
    int rc = CX_OK;
    *out = 0;
    for (uint32_t k = 0; !rc && !c_norows && k < t->n; k++) {
        W5Many *s = c_open(a, t->p[k], &rc);
        if (!s) break;
        if (!w->n) *out += w5set_rows(s);
        else {
            char err[512] = "";
            W5Pred *p; uint64_t *rows = NULL, n = 0;
            if (!(rc = c_preds(s, w, &p))) { if (w5set_filter(s, p, w->n, !w->any, &rows, &n, err, sizeof err)) rc = c_w5(err); else *out += n; free(rows); free(p); }
        }
        w5set_close(s);
    }
    return rc;
}
static int c_show_none(CShow *h, const char *address) {                /* a table without rows: its columns */
    char err[512] = "";
    VuSchema s;
    memset(&s, 0, sizeof s);
    int r = vu_schema_read(address, &s, err, sizeof err);
    if (r) return c_say(r, "%s", err);
    uint32_t n = 0, all = h->cols.n ? h->cols.n : s.n;
    char **names = (char **)c_get((all + 2) * sizeof *names);
    if (h->number) names[n++] = c_dup("row", 3);
    int rc = CX_OK;
    for (uint32_t k = 0; !rc && k < all; k++) {
        if (h->cols.n && s.n && vu_schema_find(&s, h->cols.p[k], strlen(h->cols.p[k])) < 0) rc = c_say(VU_E_SCHEMA, "there is no column '%s'", h->cols.p[k]);
        else names[n++] = h->cols.n ? c_dup(h->cols.p[k], strlen(h->cols.p[k])) : c_dup(s.f[k].name, s.f[k].name_len);
    }
    if (!rc && !h->count && !h->o.open && n) c_out_open(&h->o, c_form(h->a), n, (const char *const *)names);
    for (uint32_t k = 0; k < n; k++) free(names[k]);
    free(names); vu_schema_free(&s);
    return rc;
}
enum { SH_CAT, SH_HEAD, SH_TAIL, SH_GREP, SH_FIND, SH_CUT };
static int c_rows_cmd(CArgs *a, int which) {
    CShow h;
    CRe re = {NULL, 0, 0, 0, NULL, 0, 0};
    uint32_t first = 0;
    uint64_t found = 0;
    int rc;
    memset(&h, 0, sizeof h);
    h.a = a;
    if (which == SH_GREP) {
        re = (CRe){a->pos[0], strlen(a->pos[0]), c_has(a, "fixed"), c_has(a, "ignore-case"), NULL, 0, 0};
        first = 1;
        if ((rc = re_check(&re))) return rc;
        re_plain(&re);
        h.re = &re; h.invert = c_has(a, "invert"); h.count = c_has(a, "count");
    }
    if (which == SH_CUT && !c_has(a, "columns")) return c_usage("which columns? -c a,b");
    if (which == SH_FIND && !c_has(a, "where")) return c_usage("which rows? -w \"price >= 10\"");
    if ((rc = c_where(a, &h.w))) return rc;
    h.cols = c_split(c_opt(a, "columns"));
    h.number = c_has(a, "number") || which == SH_FIND;
    uint64_t most = c_num(a, "rows", which == SH_HEAD || which == SH_TAIL ? 10 : UINT64_MAX);
    for (uint32_t k = first; !rc && k < a->n; k++) {
        CTabs t;
        char *db = NULL, *view;
        c_slice_file(a, first, k);
        
        if ((view = vq_view(a, a->pos[k], &db))) {
            uint64_t n = 0;
            if (which == SH_GREP || which == SH_FIND) rc = c_usage("'%s' is a view: rows of tables have numbers and can be searched. vcol cat -w, or vcol sql", view);
            else rc = vq_view_rows(a, a->pos[k], db, view, &h.cols, &h.w, c_num(a, "skip", 0), most, which == SH_TAIL, &n);
            found += n;
            free(view); free(db);
            continue;
        }
        if ((rc = c_tables(a, a->pos[k], &t))) break;
        if (a->n - first > 1 && !h.count && !c_quiet) { fflush(stdout); fprintf(stderr, "%s==> ", k > first ? "\n" : ""); fflush(stderr); c_note("%s <==", a->pos[k]); }
        h.skip = c_num(a, "skip", 0); h.most = most; h.found = 0;
        if (c_norows) rc = c_show_none(&h, t.p[0]);
        else if (which == SH_TAIL) { uint64_t n; if (!(rc = c_total(a, &t, &h.w, &n))) h.skip = n > most ? n - most : 0; }
        for (uint32_t q = 0; !rc && !c_norows && q < t.n; q++) rc = c_show(&h, t.p[q]);
        c_out_close(&h.o);
        if (!rc && h.count) fprintf(c_file ? c_file : stdout, "%llu\n", (unsigned long long)h.found);
        found += h.found;
        c_tabs_free(&t);
    }
    c_names_free(&h.cols); c_where_free(&h.w);
    return rc ? rc : (which == SH_GREP || which == SH_FIND) && !found ? CX_NONE : CX_OK;
}
static int c_cat(CArgs *a) { return c_rows_cmd(a, SH_CAT); }
static int c_tail(CArgs *a) { return c_rows_cmd(a, SH_TAIL); }
static int c_grep(CArgs *a) { return c_rows_cmd(a, SH_GREP); }
static int c_find_cmd(CArgs *a) { return c_rows_cmd(a, SH_FIND); }
static int c_cut(CArgs *a) { return c_rows_cmd(a, SH_CUT); }
static int c_head(CArgs *a) {
    if (!c_has(a, "sample")) return c_rows_cmd(a, SH_HEAD);
    /* rows from all over the table, the same ones for the same --seed */
    CNames cols = c_split(c_opt(a, "columns"));
    char err[512] = "", *at = NULL;
    int rc = CX_OK;
    if (c_has(a, "where") || c_has(a, "skip") || c_has(a, "untrusted") || c_has(a, "secret-file")) rc = c_usage("--sample goes with --rows, --columns, --seed and --at only");
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        VuReadOpt ro;
        VuBatch b;
        WJBuf t = {NULL, 0, 0};
        memset(&ro, 0, sizeof ro);
        ro.cols = (const char *const *)cols.p; ro.ncols = cols.n; ro.version = c_num(a, "at", 0);
        if ((rc = c_table(a, a->pos[k], &at))) break;
        int r = vu_peek(at, VU_SAMPLE, c_num(a, "rows", 10), c_num(a, "seed", 1), &ro, &b, err, sizeof err);
        if (r) rc = c_say(r, "%s", err);
        else {
            COut o;
            char **names = (char **)c_get((b.n + 1) * sizeof *names);
            for (uint32_t c = 0; c < b.n; c++) names[c] = c_dup((const char *)b.in[c].name, b.in[c].name_len);
            c_out_open(&o, c_form(a), b.n, (const char *const *)names);
            for (uint64_t q = 0; b.n && q < b.rows; q++) for (uint32_t c = 0; c < b.n; c++) { t.n = 0; if (vu_cell_json(&b.in[c], q, &t)) c_out(&o, CT_TEXT, "(cannot be shown)", 17); else c_out_json(&o, (const char *)t.p, t.n); }
            c_out_close(&o);
            for (uint32_t c = 0; c < b.n; c++) free(names[c]);
            free(names); vu_batch_free(&b);
        }
        free(t.p); free(at); at = NULL;
    }
    c_names_free(&cols);
    return rc;
}

/* ================================================================ what is in a file */

static void c_when(int64_t ms, char out[32]) {
    time_t t = (time_t)(ms / 1000);
    struct tm m;
#ifdef _WIN32
    if (localtime_s(&m, &t)) { out[0] = 0; return; }
#else
    if (!localtime_r(&t, &m)) { out[0] = 0; return; }
#endif
    strftime(out, 32, "%Y-%m-%d %H:%M:%S", &m);
}
static int c_schema_out(CArgs *a, const char *file) {
    CTabs t;
    int rc = c_tables(a, file, &t);
    if (!rc) rc = c_schema_show(c_form(a), t.p[0], c_has(a, "personal"));
    c_tabs_free(&t);
    return rc;
}
/* methods that are stored as words. They are shown; there is nothing that could run them */
static int c_code(CArgs *a) {
    char *at, err[512] = "";
    uint64_t row = 0;
    int rc;
    const char *col = c_opt(a, "columns"), *one = c_opt(a, "row"), *name = a->n > 1 ? a->pos[1] : NULL;
    if (one && c_number(one, &row)) return c_usage("--row is the number of a row, the first one is 0");
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    W5Many *s = c_open(a, at, &rc);
    free(at);
    if (!s) return rc;
    int64_t c = col ? w5set_find_name(s, (const uint8_t *)col, (uint32_t)strlen(col)) : -1;
    for (uint32_t k = 0; !col && c < 0 && k < w5set_ncols(s); k++) if (w5set_col_dtype(s, k) == W5T_CODE) c = k;
    if (c < 0) rc = c_say(VU_E_SCHEMA, col ? "there is no column '%s'" : "%s: no column holds code", col ? col : a->pos[0]);
    else if (w5set_col_dtype(s, (uint32_t)c) != W5T_CODE) rc = c_say(VU_E_SCHEMA, "column '%s' holds no code", col);
    else if (one && row >= w5set_rows(s)) rc = c_say(VU_E_ARG, "row %llu is not there", (unsigned long long)row);
    else {
        const uint64_t rows = one ? row + 1 : w5set_rows(s);
        uint64_t found = 0;
        for (uint64_t r = row; !rc && r < rows; r++) {
            WJBuf b = {NULL, 0, 0};
            if (!w5c_print(s, (uint32_t)c, r, name, c_has(a, "touches"), &b, err, sizeof err)) {
                char head[60]; WJBuf o = {NULL, 0, 0};
                if (rows - row > 1) wjb_put(&o, head, (uint64_t)snprintf(head, sizeof head, "%srow %llu\n", found ? "\n" : "", (unsigned long long)r));
                if (b.n) wjb_put(&o, b.p, b.n - 1);                   /* the end of the last line comes from c_json_line */
                if (o.n) c_json_line(&o);
                free(o.p); found++;
            } else if (!name || !strstr(err, "no method")) rc = c_w5(err);
            free(b.p);
        }
        if (!rc && name && !found) { c_note("no method is called %s", name); rc = CX_NONE; }
    }
    w5set_close(s);
    return rc;
}
static int c_schema(CArgs *a) {
    int rc = c_schema_out(a, a->pos[0]);
    if (rc || !c_has(a, "rules")) return rc;
    char *at = NULL, err[512] = "";
    if (vdb_is(c_path(a->pos[0])) != 1) return c_say(VU_E_UNSUPPORTED, "%s: only tables of database files have rules", a->pos[0]);
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    /* the address ends with the name of the database and that of the table, each behind a separator byte that no path holds */
    size_t n = strlen(at), cut = n;
    char sep = at[strlen(c_path(a->pos[0]))];
    while (cut && at[cut - 1] != sep) cut--;
    char *table = c_dup(at + cut, n - cut);
    size_t from = strlen(c_path(a->pos[0])) + 1;
    char *db = c_dup(at + from, cut - 1 - from);
    Vdb *d = c_db(a->pos[0], 1, &rc);
    if (d) {
        WJBuf b = {NULL, 0, 0};
        int r = vdb_use(d, db, err, sizeof err);
        if (!r) r = (int)vdb_do(d, VDB_DO_BLOCK, table, NULL, &b, err, sizeof err);
        if (r < 0) rc = c_say(r, "%s", err); else c_json_line(&b);
        free(b.p);
        rc = c_db_close(d, rc);
    }
    free(db); free(table); free(at);
    return rc;
}
/* the tables of all databases, or of --db */
static int c_db_tables(CArgs *a, const char *file) {
    static const char *const names[] = {"database", "table", "rows", "size", "segments", "partitions", "form"};
    int rc, r;
    char err[512] = "", s[24];
    const char *only = c_opt(a, "db");
    Vdb *d = c_db(file, 1, &rc);
    if (!d) return rc;
    WJBuf l = {NULL, 0, 0};
    WJDoc j;
    COut o;
    wj_init(&j);
    if ((r = vdb_db_list(d, &l, err, sizeof err))) rc = c_say(r, "%s", err);
    int64_t x = rc ? -1 : wj_parse(&j, l.p, l.n);
    uint64_t c = (uint64_t)x + 1, seen = 0;
    c_out_open(&o, c_form(a), 7, names);
    for (uint64_t k = 0; !rc && x >= 0 && k < j.node[x].n; k++, c = wj_next(&j, c)) {
        char *db = c_member_text(&j, (int64_t)c, "name");
        if (db && (!only || !strcmp(only, db))) {
            WJBuf t = {NULL, 0, 0};
            WJDoc q;
            wj_init(&q);
            seen++;
            if ((r = vdb_use(d, db, err, sizeof err)) || (r = vdb_tables(d, &t, err, sizeof err))) rc = c_say(r, "%s", err);
            int64_t y = rc ? -1 : wj_parse(&q, t.p, t.n);
            uint64_t e = (uint64_t)y + 1;
            for (uint64_t m = 0; y >= 0 && m < q.node[y].n; m++, e = wj_next(&q, e)) {
                c_out(&o, CT_TEXT, db, strlen(db));
                c_out_node(&o, &q, c_member(&q, (int64_t)e, "name"));
                c_out_node(&o, &q, c_member(&q, (int64_t)e, "rows"));
                uint64_t b = c_member_num(&q, (int64_t)e, "bytes");
                if (o.form == CP_TABLE) { c_size(b, s); c_out(&o, CT_TEXT, s, strlen(s)); } else c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)b);
                c_out_node(&o, &q, c_member(&q, (int64_t)e, "segments"));
                c_out_node(&o, &q, c_member(&q, (int64_t)e, "partitions"));
                c_out_node(&o, &q, c_member(&q, (int64_t)e, "form"));
            }
            wj_free(&q); free(t.p);
            WJBuf note = {NULL, 0, 0};                               /* its views stand in the notes */
            WJDoc w;
            wj_init(&w);
            if (!rc && vdb_note_get(d, NULL, &note, NULL, err, sizeof err) == 1) {
                int64_t v = c_member(&w, wj_parse(&w, note.p, note.n), "views");
                uint64_t *kk = NULL, *vv = NULL;
                uint32_t nv = v >= 0 && w.node[v].t == WJ_OBJ ? wj_items(&w, (uint64_t)v, &kk, &vv) : 0;
                for (uint32_t m = 0; m < nv; m++) { c_out(&o, CT_TEXT, db, strlen(db)); c_out_node(&o, &w, (int64_t)kk[m]); for (int z = 0; z < 4; z++) c_out(&o, CT_NULL, NULL, 0); c_out(&o, CT_TEXT, "view", 4); }
                free(kk); free(vv);
            }
            wj_free(&w); free(note.p);
        }
        free(db);
    }
    c_out_close(&o);
    if (!rc && only && !seen) rc = c_say(VU_E_NOTFOUND, "%s: there is no database '%s'", file, only);
    wj_free(&j); free(l.p);
    return c_db_close(d, rc);
}
/* a folder: its .vcol files; a database: its tables; a table: its columns */
static int c_ls_stranger(const CArgs *a, const char *file) {          /* the tables of a file from somebody else; an archive: what is in its first folder */
    static const char *const names[] = {"database", "table", "rows"};
    if (c_has(a, "table")) return c_usage("ls --untrusted lists the tables. head --untrusted shows the columns of one");
    W5SafeTable *l = NULL;
    uint32_t n = 0;
    COut o;
    int rc = c_safe_list(a, file, c_opt(a, "db"), &l, &n);
    if (rc) return rc;
    if (n && !strcmp(l[0].database, "archive") && !c_has(a, "db")) rc = c_arc_stranger(a, file, VAC_DO_LIST);
    else {
        c_out_open(&o, c_form(a), 3, names);
        for (uint32_t k = 0; k < n; k++) {
            if (*l[k].name) { c_out(&o, CT_TEXT, l[k].database, strlen(l[k].database)); c_out(&o, CT_TEXT, l[k].name, strlen(l[k].name)); }
            else { c_out(&o, CT_NULL, NULL, 0); c_out(&o, CT_NULL, NULL, 0); }
            c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)l[k].rows);
        }
        c_out_close(&o);
    }
    w5_safe_tables_free(l, n);
    return rc;
}
static int c_ls(CArgs *a) {
    static const char *const dot = ".";
    int rc = CX_OK;
    uint32_t n = a->n ? a->n : 1;
    for (uint32_t k = 0; !rc && k < n; k++) {
        const char *p = a->n ? a->pos[k] : dot;
        V9Stat st;
        if (n > 1) c_note("%s%s:", k ? "\n" : "", p);
        if (v9_stat(c_path(p), &st)) { rc = c_say(vu_classify(errno, NULL), "%s: %s", p, strerror(errno)); break; }
        if (!V9_ISDIR(st.st_mode) && c_pkg_is(p)) { rc = c_pkg_list(a, p); continue; }
        if (!V9_ISDIR(st.st_mode) && c_has(a, "untrusted")) { rc = c_ls_stranger(a, p); continue; }
        if (!V9_ISDIR(st.st_mode)) { rc = c_has(a, "table") || (vdb_is(c_path(p)) != 1 && !c_lists(c_path(p))) ? c_schema_out(a, p) : !c_has(a, "db") && vac_is(c_path(p)) ? c_arc_ls(a, p) : c_db_tables(a, p); continue; }
        static const char *const names[] = {"file", "size", "changed", "kind", "permissions"};
        char err[512] = "", s[32];
        VuFile *f = NULL;
        uint32_t m = 0;
        int r = vu_list(c_path(p), c_has(a, "recursive") ? "**/*.vcol" : "*.vcol", &f, &m, err, sizeof err);
        if (r) { rc = c_say(r, "%s", err); break; }
        COut o;
        c_out_open(&o, c_form(a), 5, names);
        for (uint32_t q = 0; q < m; q++) {
            char *full = f[q].path, *own = NULL;
            V9Stat x;
            if (v9_stat(full, &x)) { own = (char *)c_get(strlen(p) + strlen(full) + 2); sprintf(own, "%s/%s", c_path(p), full); full = own; }      /* names from the folder on */
            const char *kind = c_kind(full);
            c_out(&o, CT_TEXT, f[q].path, strlen(f[q].path));
            if (o.form == CP_TABLE) { c_size(f[q].size, s); c_out(&o, CT_TEXT, s, strlen(s)); } else c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)f[q].size);
            c_when(f[q].mtime_ms, s); c_out(&o, CT_TEXT, s, strlen(s));
            if (kind) c_out(&o, CT_TEXT, kind, strlen(kind)); else c_out(&o, CT_NULL, NULL, 0);
            VcolPerms may;
            if (!vcol_perms_get(full, &may, err, sizeof err)) { vcol_perms_text(may.bits, s); c_out(&o, CT_TEXT, s, 8); } else c_out(&o, CT_NULL, NULL, 0);
            free(own);
        }
        c_out_close(&o);
        vu_files_free(f, m);
    }
    return rc;
}
static int c_wc(CArgs *a) {
    static const char *const names[] = {"rows", "columns", "bytes", "file"};
    COut o;
    CWhere w;
    uint64_t sum = 0, bytes = 0;
    int rc = c_where(a, &w);
    if (rc) return rc;
    c_out_open(&o, c_form(a), 4, names);
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        CTabs t;
        uint64_t n = 0;
        V9Stat st;
        if ((rc = c_tables(a, a->pos[k], &t))) break;
        if (!(rc = c_total(a, &t, &w, &n))) {
            VuSchema sc;
            memset(&sc, 0, sizeof sc);
            W5Many *s = c_norows ? NULL : c_open(a, t.p[0], &rc);
            if (c_norows) vu_schema_read(t.p[0], &sc, (char[256]){0}, 256);
            if (!rc) {
                uint64_t size = v9_stat(c_path(a->pos[k]), &st) ? 0 : (uint64_t)st.st_size;
                c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)n); c_outf(&o, CT_NUMBER, "%u", s ? w5set_ncols(s) : sc.n); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)size);
                c_out(&o, CT_TEXT, a->pos[k], strlen(a->pos[k]));
                sum += n; bytes += size;
                if (s) w5set_close(s);
            }
            vu_schema_free(&sc);
        }
        c_tabs_free(&t);
    }
    if (!rc && a->n > 1) { c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)sum); c_out(&o, CT_NULL, NULL, 0); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)bytes); c_out(&o, CT_TEXT, "total", 5); }
    c_out_close(&o);
    c_where_free(&w);
    return rc;
}
static void c_facts(const CArgs *a, const WJBuf *j) {                   /* the simple members of an object, one in a line */
    static const char *const names[] = {"what", "value"};
    WJDoc d;
    COut o;
    if (c_form(a) == CP_JSON) { c_json_line(j); return; }
    wj_init(&d);
    int64_t x = wj_parse(&d, j->p, j->n);
    uint64_t *k = NULL, *v = NULL;
    uint32_t n = x >= 0 && d.node[x].t == WJ_OBJ ? wj_items(&d, (uint64_t)x, &k, &v) : 0;
    c_out_open(&o, c_form(a), 2, names);
    for (uint32_t q = 0; q < n; q++) if (d.node[v[q]].t < WJ_ARR) { c_out_node(&o, &d, (int64_t)k[q]); c_out_node(&o, &d, (int64_t)v[q]); }
    c_out_close(&o);
    free(k); free(v); wj_free(&d);
}
static void c_waits(const char *f) {                                  /* for stat and verify: nobody can read them with Vcol, but the bytes are still there */
    char err[512] = "";
    if (cln_waits(c_path(f), err, sizeof err) == 1) c_note("%s: deleted or replaced values are still in its bytes. They go with vcol fold, or when it is changed next", f);
}
static void c_sealed(const char *f) {                                 /* the same: a seal, never shown as if it had been checked */
    char err[512] = "";
    VslInfo i;
    const int r = vsl_info(c_path(f), &i, err, sizeof err);
    if (r == VU_E_CORRUPT) c_note("%s: %s", f, err);
    if (r || !i.sealed) return;
    if (i.level == 3) { c_note("%s: encrypted with a seal inside", f); return; }
    if (i.level == 2) c_note("%s: its structure is hidden", f);
    c_note("%s: sealed, not checked: seal %llu%s%s (vcol check)", f, (unsigned long long)i.number, i.nproofs ? ", it says by " : "", i.nproofs ? i.fp[0] : "");
}
/* the permissions as the first member of an object */
static void c_permits(const char *f, WJBuf *b) {
    VcolPerms p;
    char err[200], s[9];
    if (vcol_perms_get(c_path(f), &p, err, sizeof err) || b->n < 2 || b->p[0] != '{') return;
    WJBuf o = {NULL, 0, 0};
    vcol_perms_text(p.bits, s);
    c_putf(&o, "{\"permissions\":\"%s\"%s%s%.*s", s, p.inner ? "" : ",\"internal_versions\":false", b->p[1] == '}' ? "" : ",", (int)(b->n - 1 > INT_MAX ? INT_MAX : b->n - 1), (const char *)b->p + 1);
    free(b->p);
    *b = o;
}
static int c_stat(CArgs *a) {
    int rc = CX_OK;
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        const char *f = a->pos[k];
        char err[512] = "";
        WJBuf b = {NULL, 0, 0};
        int r;
        if (a->n > 1) c_note("%s%s:", k ? "\n" : "", f);
        if ((vdb_is(c_path(f)) == 1 || c_lists(c_path(f))) && !c_has(a, "table")) {
            Vdb *d = c_db(f, 1, &rc);
            if (!d) break;
            if ((r = vdb_state(d, &b, err, sizeof err))) rc = c_say(r, "%s", err); else { c_permits(f, &b); c_facts(a, &b); }
            rc = c_db_close(d, rc);
        } else {
            char *at;
            if ((rc = c_table(a, f, &at))) break;
            VcolPerms p;
            if (c_has(a, "deep") && !vcol_perms_get(c_path(f), &p, err, sizeof err) && !(p.bits & VCOL_MAY_READ)) { rc = c_say(VU_E_PERM, "%s: reading is not allowed here, so --deep has nothing to show; vcol perms %s --allow r", f, f); free(at); break; }
            if ((r = vu_stats(at, c_has(a, "deep"), &b, err, sizeof err))) rc = c_say(r, "%s", err);
            else {
                static const char *const deep[] = {"name", "type", "nulls", "min", "max", NULL};
                c_permits(f, &b);
                c_facts(a, &b);
                if (c_has(a, "deep") && c_form(a) != CP_JSON) { fputc('\n', c_file ? c_file : stdout); c_list(c_form(a), &b, "fields", deep); }
            }
            free(at);
        }
        free(b.p);
        if (!rc) { c_waits(f); c_sealed(f); }
    }
    return rc;
}
static int c_du(CArgs *a) {
    static const char *const names[] = {"bytes", "size", "what"};
    COut o;
    char s[24], err[512] = "";
    int rc = CX_OK;
    c_out_open(&o, c_form(a), 3, names);
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        const char *f = a->pos[k];
        V9Stat st;
        if (v9_stat(c_path(f), &st)) { rc = c_say(vu_classify(errno, NULL), "%s: %s", f, strerror(errno)); break; }
        c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)st.st_size); c_size((uint64_t)st.st_size, s); c_out(&o, CT_TEXT, s, strlen(s)); c_out(&o, CT_TEXT, f, strlen(f));
        if (vdb_is(c_path(f)) != 1) continue;
        Vdb *d = c_db(f, 1, &rc);
        if (!d) break;
        WJBuf b = {NULL, 0, 0};
        WJDoc j;
        wj_init(&j);
        int r = vdb_state(d, &b, err, sizeof err);
        int64_t x = r ? -1 : wj_parse(&j, b.p, b.n);
        if (r) rc = c_say(r, "%s", err);
        static const char *const part[] = {"live", "deleted", "dead", "waiting", "wal"}, *const says[] = {"in use", "of these about, rows that were deleted", "not used any more: vacuum gives it back", "old values that somebody still reads", "in the WAL, not in the file yet"};
        for (int q = 0; x >= 0 && q < 5; q++) {
            uint64_t v = c_member_num(&j, x, part[q]);
            c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)v); c_size(v, s); c_out(&o, CT_TEXT, s, strlen(s)); c_outf(&o, CT_TEXT, "%s: %s", f, says[q]);
        }
        wj_free(&j); free(b.p);
        rc = c_db_close(d, rc);
    }
    c_out_close(&o);
    return rc;
}
static int c_file_cmd(CArgs *a) {
    static const char *const names[] = {"file", "kind"};
    COut o;
    int none = 0, rc = CX_OK;
    c_out_open(&o, c_form(a), 2, names);
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        int there = vu_exists(c_path(a->pos[k]));
        if (there <= 0) { rc = c_say(there ? there : VU_E_NOTFOUND, "%s: %s", a->pos[k], there ? "it cannot be read" : "there is no such file"); break; }
        const char *kind = c_kind(c_path(a->pos[k]));
        VcolPerms may;
        char err[512];
        const int fixed = kind && !vcol_perms_get(c_path(a->pos[k]), &may, err, sizeof err) && !(may.bits & VCOL_MAY_WRITE);
        c_out(&o, CT_TEXT, a->pos[k], strlen(a->pos[k]));
        if (kind) c_outf(&o, CT_TEXT, "vcol: %s%s", kind, fixed ? ", read only" : ""); else { c_out(&o, CT_TEXT, "not a vcol file", 15); none = 1; }
    }
    c_out_close(&o);
    return rc ? rc : none ? CX_NONE : CX_OK;
}

/* ================================================================ diff */

/* the same bytes: rows [r, r + n) of two values. 0: the texts have to say it */
static int c_alike(const W5Val *a, const W5Val *b, uint64_t r, uint64_t n) {
    if (a->kind != b->kind || a->dtype != b->dtype || a->k != b->k || a->w != b->w || a->unit != b->unit || a->places != b->places || a->json != b->json || !a->valid != !b->valid) return 0;
    if (a->valid && memcmp(a->valid + r, b->valid + r, (size_t)n)) return 0;
    const uint64_t w = a->kind == W5V_NUMBERS ? (uint64_t)a->w : a->kind == W5V_DATETIME || a->kind == W5V_DECIMAL ? 8 : a->kind == W5V_CHAR ? 4 : 0;
    if (w) return !memcmp(a->data + r * w, b->data + r * w, (size_t)(n * w));
    if (a->kind != W5V_BYTES) return 0;
    const uint64_t p = r ? a->ends[r - 1] : 0, q = r ? b->ends[r - 1] : 0, l = a->ends[r + n - 1] - p;
    if (b->ends[r + n - 1] - q != l || (l && memcmp(a->bytes + p, b->bytes + q, (size_t)l))) return 0;
    if (p == q) return n == 1 || !memcmp(a->ends + r, b->ends + r, (size_t)n * 8);
    return n == 1;
}
/* two tables row by row: the columns that both have. 1: they differ */
static int c_diff_rows(CArgs *a, W5Many *x, W5Many *y, int *differ) {
    static const char *const names[] = {"row", "column", "first", "second"};
    char err[512] = "";
    uint32_t nc = 0, *ca = (uint32_t *)c_get((w5set_ncols(x) + 1) * 4ull), *cb = (uint32_t *)c_get((w5set_ncols(x) + 1) * 4ull);
    for (uint32_t k = 0; k < w5set_ncols(x); k++) { uint32_t l; const uint8_t *m = w5set_col_name(x, k, &l); int64_t c = w5set_find_name(y, m, l); if (c >= 0) { ca[nc] = k; cb[nc++] = (uint32_t)c; } }
    uint64_t rx = w5set_rows(x), ry = w5set_rows(y), both = rx < ry ? rx : ry, most = c_num(a, "rows", 20), bad = 0, at = 0;
    int rc = CX_OK;
    COut o;
    W5Val *va = (W5Val *)c_get((nc + 1) * sizeof *va), *vb = (W5Val *)c_get((nc + 1) * sizeof *vb);
    WJBuf p = {NULL, 0, 0}, q = {NULL, 0, 0};
    uint8_t *same = (uint8_t *)c_get(nc + 1ull);
    c_out_open(&o, c_form(a), 4, names);
    c_stoppable = 1;
    while (!rc && nc && at < both && !c_stop) {
        uint64_t n = both - at < 32768 ? both - at : 32768;
        if (w5set_read_columns(x, ca, nc, at, n, 0, va, err, sizeof err)) { rc = c_w5(err); break; }
        if (w5set_read_columns(y, cb, nc, at, n, 0, vb, err, sizeof err)) { for (uint32_t k = 0; k < nc; k++) w5v_free(&va[k]); rc = c_w5(err); break; }
        for (uint32_t k = 0; k < nc; k++) same[k] = (uint8_t)c_alike(&va[k], &vb[k], 0, n);
        if (memchr(same, 0, nc)) for (uint64_t r = 0; r < n; r++) for (uint32_t k = 0; k < nc; k++) {
            if (same[k] || c_alike(&va[k], &vb[k], r, 1)) continue;
            p.n = q.n = 0;
            int e = w5v_json(&va[k], r, 1, &p) | w5v_json(&vb[k], r, 1, &q);
            if (!e && p.n == q.n && !memcmp(p.p, q.p, (size_t)p.n)) continue;
            if (bad++ >= most) continue;
            uint32_t l; const uint8_t *m = w5set_col_name(x, ca[k], &l);
            c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)(at + r)); c_out(&o, CT_TEXT, m, l); c_value(&o, &va[k], r, &p); c_value(&o, &vb[k], r, &q);
        }
        for (uint32_t k = 0; k < nc; k++) { w5v_free(&va[k]); w5v_free(&vb[k]); }
        at += n;
    }
    c_stoppable = 0;
    if (bad) c_out_close(&o); else c_out_drop(&o);
    if (c_stop && !rc) rc = c_say(VU_E_OTHER, "stopped");
    if (!rc) {
        if (bad > most) c_note("%llu values differ, the first %llu are shown (-n)", (unsigned long long)bad, (unsigned long long)most);
        if (rx != ry) c_note("rows: %llu and %llu", (unsigned long long)rx, (unsigned long long)ry);
        *differ |= bad || rx != ry;
    }
    free(ca); free(cb); free(va); free(vb); free(p.p); free(q.p); free(same);
    return rc;
}
static int c_diff(CArgs *a) {
    char err[512] = "";
    int rc, r, differ = 0;
    if (a->n == 1) {                                                   /* two versions of one table */
        char *at;
        WJBuf b = {NULL, 0, 0};
        if (!c_has(a, "from")) return c_usage("two files, or one file with --from VERSION");
        if ((rc = c_table(a, a->pos[0], &at))) return rc;
        if ((r = w5_diff(at, c_num(a, "from", 0), c_num(a, "to", 0), c_opt(a, "scope"), &b, err, sizeof err)) < 0) rc = c_w5(err); else c_json_line(&b);
        free(b.p); free(at);
        return rc;
    }
    CTabs x, y;
    if ((rc = c_tables(a, a->pos[0], &x))) return rc;
    if ((rc = c_tables(a, a->pos[1], &y))) { c_tabs_free(&x); return rc; }
    if (x.n > 1 || y.n > 1) rc = c_say(VU_E_UNSUPPORTED, "partitioned tables: compare two partitions, --table name#part");
    W5Many *s = rc ? NULL : c_open(a, x.p[0], &rc), *t = rc ? NULL : c_open(a, y.p[0], &rc);
    if (s && t) {
        static const char *const keys[] = {"name", "dtype", NULL};
        WJBuf b = {NULL, 0, 0};
        w5_schema_diff(s, t, &b);
        WJDoc d;
        wj_init(&d);
        int64_t o = b.n ? wj_parse(&d, b.p, b.n) : -1;
        static const char *const what[] = {"added", "removed", "changed"}, *const says[] = {"only in the second:", "only in the first:", "of another type:"};
        for (int k = 0; o >= 0 && k < 3; k++) {
            int64_t l = c_member(&d, o, what[k]);
            if (l < 0 || d.node[l].t != WJ_ARR || !d.node[l].n) continue;
            differ = 1;
            c_note("columns %s", says[k]);
            if (k < 2) c_list(c_form(a), &b, what[k], keys);
            else { WJBuf j = {NULL, 0, 0}; wj_dump(&d, (uint64_t)l, 0, &j); c_json_line(&j); free(j.p); }
        }
        wj_free(&d); free(b.p);
        if (!c_has(a, "schema")) rc = c_diff_rows(a, s, t, &differ);
    }
    if (s) w5set_close(s);
    if (t) w5set_close(t);
    c_tabs_free(&x); c_tabs_free(&y);
    return rc ? rc : differ ? CX_NONE : CX_OK;
}
