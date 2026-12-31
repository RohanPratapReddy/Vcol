/* delimited.c: CSV, TSV and their like (RFC 4180, and what programs really write). Part of vcol.c, through ../data.c
 *
 * An empty cell is a null, "" is an empty text. What was not changed keeps its bytes: quotes, blanks, line ends, short rows, empty lines. */

/* one field from *i on into t. *stop: the end of its bytes in the file. *i: behind the separator or the line end. 1: another field follows, 0: the row ends here, -1: a quote that is never closed */
static int dtc_field(const VcolData *v, uint64_t *i, WJBuf *t, int *quoted, uint64_t *stop) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n; const uint8_t sep = (uint8_t)v->sep; uint64_t k = *i; t->n = 0; *quoted = 0;
    if (k < n && p[k] == '"') {
        *quoted = 1; k++;
        for (;;) {
            const uint8_t *q = k < n ? (const uint8_t *)memchr(p + k, '"', (size_t)(n - k)) : NULL; if (!q) return -1;
            const uint64_t e = (uint64_t)(q - p); wjb_put(t, p + k, e - k); k = e + 1; if (k < n && p[k] == '"') { wjb_put(t, "\"", 1); k++; } else break;
        }
    }
    const uint64_t a = k; while (k < n && p[k] != sep && p[k] != '\n' && p[k] != '\r') k++;
    if (k > a) wjb_put(t, p + a, k - a);                              /* also what stands behind a closed quote */
    *stop = k; if (k < n && p[k] == sep) { *i = k + 1; return 1; }
    if (k < n && p[k] == '\r') k++;
    if (k < n && p[k] == '\n') k++;
    *i = k; return 0;
}
static int dtc_next(VcolData *v, DtaRead *r, char *err, size_t errlen) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n, first = r->at;
    while (r->n_rows < DTA_ROWS && r->at - first < DTA_BYTES) {
        const uint64_t from = r->at; uint64_t i = from, stop = from; uint32_t k = 0; int more = 1, quoted; if (r->n > 1) while (i < n && (p[i] == '\n' || p[i] == '\r')) i++;      /* empty lines are no rows, unless there is only one column */
        if (i >= n) { r->end = 1; break; }
        const uint64_t begin = i;
        while (more) {
            const uint64_t at = i; more = dtc_field(v, &i, &r->t, &quoted, &stop);
            if (more < 0) return vu_fail(err, errlen, VU_E_DATA, "row %llu: a quote is opened and never closed. As a text the file can be opened", VU_U(r->first + r->n_rows + 1));
            if (k == r->n) { if (!r->grow || k == DTA_COLS) return vu_fail(err, errlen, VU_E_LIMIT, "row %llu has more than %u cells", VU_U(r->first + r->n_rows + 1), k); dta_wide(r, k + 1); while (r->c[k].n < r->n_rows) dta_put(&r->c[k], 'm', NULL, 0, 0, 0); }
            dta_put(&r->c[k++], quoted ? r->t.n ? 'u' : 's' : r->t.n ? 'u' : 0, r->t.p, r->t.n, at, stop - at);
        }
        for (; k < r->n; k++) dta_put(&r->c[k], 'm', NULL, 0, stop, 0);
        dta_row(r, from, begin, stop, i); r->at = i;
    }
    return VU_OK;
}

/* ================================================================ opening */

static char dtc_sep(const uint8_t *p, uint64_t n, const char *path) { /* the one that divides the first lines into equally many parts */
    static const char all[] = ",;\t|"; uint32_t c[4] = {0, 0, 0, 0}, one[4] = {0, 0, 0, 0}, good[4] = {0, 0, 0, 0}; int in = 0, line = 0; char best = strcasecmp(lkn_end(path), "tsv") && strcasecmp(lkn_end(path), "tab") ? ',' : '\t'; uint32_t top = 0; if (n > 1u << 18) n = 1u << 18;
    for (uint64_t k = 0; k <= n && line < 50; k++) {
        if (k < n && p[k] == '"') { in = !in; continue; }
        if (in) continue;
        if (k == n || p[k] == '\n') { for (int s = 0; s < 4; s++) { if (!line) one[s] = c[s]; if (one[s] && c[s] == one[s]) good[s]++; c[s] = 0; } line++; continue; }
        for (int s = 0; s < 4; s++) c[s] += p[k] == (uint8_t)all[s];
    }
    for (int s = 0; s < 4; s++) if (good[s] * 1000 + one[s] > top && one[s]) { top = good[s] * 1000 + one[s]; best = all[s]; }
    return best;
}
static char *dta_unique(W5Map *names, const uint8_t *p, uint64_t n, uint32_t k) {      /* a name for a column: not empty, not there yet */
    WJBuf t = {NULL, 0, 0}; int added = 0; while (n && (*p <= ' ')) { p++; n--; } while (n && p[n - 1] <= ' ') n--;
    if (n > 1000) { n = 1000; while (n && (p[n] & 0xC0) == 0x80) n--; }
    if (!n || memchr(p, 0, (size_t)n)) vu_f(&t, "column %u", k + 1); else if (wj_utf8(p, n)) wjb_put(&t, p, n); else (void)hx_to_utf8("utf-8", p, n, &t);
    const uint64_t was = t.n; for (uint32_t z = 2; (void)w5map_put(names, t.p, t.n, &added), !added; z++) { t.n = was; vu_f(&t, "_%u", z); }
    wjb_put(&t, "", 1); return (char *)t.p;
}
/* the first row, and how many columns there are at most. grow: they are counted in all rows */
static int dtc_open(VcolData *v, int grow, char *err, size_t errlen) {
    const uint8_t *p = v->map.p; const uint64_t n = v->map.n; uint64_t i = n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0, stop = i; int more = 1, quoted; WJBuf t = {NULL, 0, 0}; uint32_t k = 0; int rc = VU_OK; v->start = i;
    const uint8_t *nl = n ? (const uint8_t *)memchr(p, '\n', (size_t)n) : NULL; strcpy(v->eol, nl && nl > p && nl[-1] == '\r' ? "\r\n" : !nl && n && memchr(p, '\r', (size_t)n) ? "\r" : "\n");
    while (i < n && (p[i] == '\n' || p[i] == '\r')) i++;
    if (i >= n) return vu_fail(err, errlen, VU_E_DATA, "%s: there is nothing in it", v->path);
    free(v->head); v->head = NULL; v->headrow.at = i;
    if (v->header) {
        while (more && !rc) {
            const uint64_t at = i; if ((more = dtc_field(v, &i, &t, &quoted, &stop)) < 0) { rc = vu_fail(err, errlen, VU_E_DATA, "%s: in the first row a quote is opened and never closed", v->path); break; }
            if (k == DTA_COLS) { rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: it has more than %u columns", v->path, DTA_COLS); break; }
            v->head = (DtaSpan *)edit_xrealloc(v->head, (k + 1ull) * sizeof *v->head); v->head[k] = (DtaSpan){at, stop - at};
            if (grow) { v->name = (char **)edit_xrealloc(v->name, (k + 1ull) * sizeof *v->name); v->name[k] = dta_unique(&v->names, t.p, t.n, k); v->ncol = k + 1; }
            k++;
        }
        v->headrow.n = stop - v->headrow.at; v->headline = (DtaSpan){stop, i - stop}; v->start = i;
    }
    if (!rc && grow) {
        DtaRead r; dta_begin(v, &r); r.grow = 1; while ((rc = dta_next(v, &r, err, errlen)) > 0) {}
        for (uint32_t c = v->ncol; !rc && c < r.n; c++) { v->name = (char **)edit_xrealloc(v->name, (c + 1ull) * sizeof *v->name); v->name[c] = dta_unique(&v->names, NULL, 0, c); v->ncol = c + 1; }
        dta_end(&r);
    }
    if (v->header) { v->head = (DtaSpan *)edit_xrealloc(v->head, (v->ncol + 1ull) * sizeof *v->head); for (; k < v->ncol; k++) v->head[k] = (DtaSpan){stop, 0}; }      /* columns without a name in the first row */
    free(t.p); return rc;
}

/* ================================================================ saving */

static void dtc_cell(const VcolData *v, WJBuf *o, const uint8_t *p, uint64_t n, int quote) {
    if (!n || *p == ' ' || p[n - 1] == ' ' || memchr(p, v->sep, (size_t)n) || memchr(p, '"', (size_t)n) || memchr(p, '\n', (size_t)n) || memchr(p, '\r', (size_t)n)) quote = 1;
    if (!quote) { wjb_put(o, p, n); return; }
    wjb_put(o, "\"", 1); for (uint64_t k = 0; k < n; k++) { if (p[k] == '"') wjb_put(o, "\"", 1); wjb_put(o, p + k, 1); } wjb_put(o, "\"", 1);
}
typedef struct { DtaOut o; int open; } DtcSave;                       /* open: the last row has no line end yet */
static void dtc_line(DtcSave *s, const VcolData *v) { if (s->open) vu_s(&s->o.b, v->eol); s->open = 0; }
static void dtc_head(DtcSave *s, const VcolData *v, const DtaForm *f) {
    const uint8_t *p = v->map.p; WJBuf *o = &s->o.b; if (!v->header) { wjb_put(o, p, v->start); return; }
    wjb_put(o, p, v->headrow.at); uint32_t most = 0; for (uint32_t k = 0; k < f->n; k++) if (f->c[k].from < 0 || v->head[f->c[k].from].n || strcmp(f->c[k].name, v->name[f->c[k].from])) most = k + 1;
    for (uint32_t k = 0; k < most; k++) { if (k) wjb_put(o, &v->sep, 1); const int64_t c = f->c[k].from; if (c >= 0 && !strcmp(f->c[k].name, v->name[c])) wjb_put(o, p + v->head[c].at, v->head[c].n); else dtc_cell(v, o, (const uint8_t *)f->c[k].name, strlen(f->c[k].name), 0); }
    wjb_put(o, p + v->headline.at, v->headline.n); s->open = !v->headline.n;
}
static int dtc_emit(DtaMerge *m, int what, void *who, char *err, size_t errlen) {
    DtcSave *s = (DtcSave *)who; const VcolData *v = m->v; const DtaForm *f = m->f; WJBuf *o = &s->o.b; const uint8_t *p = v->map.p; const uint64_t r = m->r; if (what == 'd') return VU_OK;
    dtc_line(s, v); int whole = what == 'k' && m->all && f->n == v->ncol; for (uint32_t k = 0; whole && k < f->n; k++) whole = f->c[k].from == (int64_t)k;
    if (whole) { wjb_put(o, p + m->rd.from[r], m->rd.to[r] - m->rd.from[r]); s->open = m->rd.to[r] == m->rd.stop[r]; return dta_flush(&s->o, 1u << 20, err, errlen); }
    uint32_t most = f->n; if (what == 'k') { wjb_put(o, p + m->rd.from[r], m->rd.begin[r] - m->rd.from[r]); while (most && m->same[most - 1] && (f->c[most - 1].from < 0 ? 0 : m->rd.c[f->c[most - 1].from].k[r] == 'm')) most--; }      /* a short row stays short */
    for (uint32_t k = 0; k < most; k++) {
        const DtaCol *c = &f->c[k]; if (k) wjb_put(o, &v->sep, 1);
        const DtaCells *q = what == 'k' && c->from >= 0 ? &m->rd.c[c->from] : NULL; if (q && m->same[k]) { wjb_put(o, p + q->at[r], q->len[r]); continue; }
        const int kind = dta_cell(&m->val[k], m->q, c->is, &m->b); if (!kind) continue;
        if (m->b.n && memchr(m->b.p, 0, (size_t)m->b.n)) return vu_fail(err, errlen, VU_E_DATA, "row %llu, column '%.200s': a CSV file cannot hold a character with the number 0", VU_U(m->out), c->name);
        if (kind == 'd' && c->blank && m->b.n > 10) m->b.p[10] = ' ';
        if (kind == 'b' && c->upper) for (uint64_t z = 0; z < m->b.n; z++) m->b.p[z] = (uint8_t)toupper(m->b.p[z]);
        dtc_cell(v, o, m->b.p, m->b.n, q && q->len[r] && p[q->at[r]] == '"');
    }
    if (what == 'k' && m->rd.to[r] > m->rd.stop[r]) wjb_put(o, p + m->rd.stop[r], m->rd.to[r] - m->rd.stop[r]); else vu_s(o, v->eol);
    return dta_flush(&s->o, 1u << 20, err, errlen);
}
