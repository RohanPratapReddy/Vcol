/* excel.c: one sheet of an Excel file (.xlsx, .xlsm; ECMA-376). Part of vcol.c, through ../data.c. The archive, XML and the workbook: table/xlsx.c. Neither the sheet nor its changes lie in memory as a whole
 *
 * Only the cells that were changed are written anew into the XML of the sheet; everything else, also formats, charts, macros and the other sheets, keeps its bytes. Formulas are shown with their last value and are not changed:
 * Excel calculates all of them when it opens the file. Rows come and go only at the end, because formulas and charts name cells by their place. */

/* the next tag in p from *i on. *from: where it begins. 0: there is none */
static int dtx_tag(const uint8_t *p, uint64_t n, uint64_t *i, XlTok *t, uint64_t *from) {
    for (uint64_t k = *i; k < n;) {
        const uint8_t *q = (const uint8_t *)memchr(p + k, '<', (size_t)(n - k)); if (!q) break;
        k = (uint64_t)(q - p); const char *stop = n - k > 4 && !memcmp(q, "<!--", 4) ? "-->" : n - k > 9 && !memcmp(q, "<![CDATA[", 9) ? "]]>" : n - k > 2 && q[1] == '?' ? "?>" : NULL;
        if (stop) { const uint8_t *e = (const uint8_t *)v9_memmem(q + 2, (size_t)(n - k - 2), stop, strlen(stop)); if (!e) break; k = (uint64_t)(e - p) + strlen(stop); continue; }
        uint64_t e = k + 1; uint8_t in = 0; for (; e < n; e++) { if (in) { if (p[e] == in) in = 0; } else if (p[e] == '"' || p[e] == '\'') in = p[e]; else if (p[e] == '>') break; }
        if (e >= n) break;
        uint64_t a = k + 1; t->kind = XT_OPEN; t->self = p[e - 1] == '/'; if (p[a] == '/') { t->kind = XT_CLOSE; t->self = 0; a++; }
        uint64_t z = a; const uint64_t last = t->self ? e - 1 : e; while (z < last && p[z] > ' ') { if (p[z] == ':') a = z + 1; z++; }
        t->name = p + a; t->nn = (uint32_t)(z - a); t->a = p + z; t->na = last - z; *from = k; *i = e + 1; return 1;
    }
    *i = n; return 0;
}
static int dtx_ref(const uint8_t *p, uint64_t n, uint64_t *row, uint32_t *col) {      /* B12, $B$12 -> from 0 */
    uint64_t k = 0, r = 0; uint32_t c = 0; if (k < n && p[k] == '$') k++;
    for (; k < n && (p[k] | 32) >= 'a' && (p[k] | 32) <= 'z' && c <= XL_COLS; k++) c = c * 26 + (p[k] | 32u) - 96;
    if (k < n && p[k] == '$') k++;
    for (; k < n && p[k] >= '0' && p[k] <= '9' && r <= XL_ROWS; k++) r = r * 10 + p[k] - 48u;
    if (k < n || !r || !c || r > XL_ROWS || c > XL_COLS) return 0;
    *row = r - 1; *col = c - 1; return 1;
}
/* the places of rows and cells, as they are counted when they do not say it themselves */
typedef struct { uint64_t row, nrow; uint32_t col; } DtxAt;
static int dtx_at(DtxAt *a, const XlTok *t) {                         /* 1: a row, 2: a cell, 0: something else */
    uint64_t n = 0; const uint8_t *v; int64_t x; uint64_t r; uint32_t c;
    if (t->kind != XT_OPEN) return 0;
    if (xl_is(t, "row")) { v = xl_attr(t, "r", &n); a->row = v && as_int(v, n, &x) && x > 0 && x <= XL_ROWS ? (uint64_t)x - 1 : a->nrow; a->nrow = a->row + 1; a->col = 0; return 1; }
    if (!xl_is(t, "c")) return 0;
    if ((v = xl_attr(t, "r", &n)) != NULL && dtx_ref(v, n, &r, &c)) a->col = c;
    return 2;                                                         /* the caller counts a->col on */
}
/* ---- formulas: rows of a column that follow each other are one run, so a million of them take 8 bytes */
static DtxCol *dtx_col(VcolData *v, uint32_t c) { if (c >= v->ncols) { const uint32_t n = c + 1 > 2 * v->ncols ? c + 1 : 2 * v->ncols; v->col = (DtxCol *)edit_xrealloc(v->col, n * sizeof *v->col); memset(v->col + v->ncols, 0, (n - v->ncols) * sizeof *v->col); for (; v->ncols < n; v->ncols++) v->col[v->ncols].style = v->col[v->ncols].day = -1; } return &v->col[c]; }
static void dtx_mark(DtxCol *c, uint32_t row) {
    if (c->n && c->run[2 * c->n - 1] + 1 >= row) { c->run[2 * c->n - 1] = row; return; }
    if (c->n == c->cap) { c->cap = c->cap ? 2 * c->cap : 4; c->run = (uint32_t *)edit_xrealloc(c->run, c->cap * 8ull); }
    c->run[2 * c->n] = c->run[2 * c->n + 1] = row; c->n++;
}
static int dtx_formula(const VcolData *v, uint64_t row, uint32_t col) {
    if (col >= v->ncols) return 0;
    const DtxCol *c = &v->col[col]; uint32_t a = 0, b = c->n; while (a < b) { const uint32_t m = (a + b) / 2; if (c->run[2 * m + 1] < row) a = m + 1; else b = m; }
    return a < c->n && c->run[2 * a] <= row;
}
static int dtx_formulas_in(const VcolData *v, uint64_t row) { for (uint32_t c = 0; c < v->ncols; c++) if (v->col[c].n && dtx_formula(v, row, c)) return 1; return 0; }

/* ================================================================ the texts that cells share: in memory up to 64 MB, then in a file of the private folder */

static int dtx_spill(DtxSpill *s, const void *p, uint64_t n, char *err, size_t errlen) {
    wjb_put(&s->o.b, p, n); if (s->o.b.n < DTA_BYTES) return VU_OK;
    if (!s->open) { (void)v9_unlink(s->file); if ((s->o.fd = v9_open(s->file, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600)) < 0) return VU_SYS(s->file); s->open = 1; }
    return dta_flush(&s->o, 0, err, errlen);
}
static int dtx_spilled(DtxSpill *s, char *err, size_t errlen) {
    if (!s->open) { s->p = s->o.b.p; return VU_OK; }
    int rc = dta_flush(&s->o, 0, err, errlen); if (v9_close_fd(s->o.fd) && !rc) rc = VU_SYS(s->file);
    s->open = 0; free(s->o.b.p); memset(&s->o, 0, sizeof s->o); if (rc) return rc;
    if (map(s->file, &s->m, err, errlen)) return dta_e(err);
    s->mapped = 1; s->p = s->m.p; return VU_OK;
}
static void dtx_unspill(DtxSpill *s) { if (s->open) v9_close_fd(s->o.fd); if (s->mapped) conv_unmap(&s->m); if (s->file) { (void)v9_unlink(s->file); free(s->file); } free(s->o.b.p); memset(s, 0, sizeof *s); }
static int dtx_shared(VcolData *v, char *err, size_t errlen) {        /* as xl_shared, but not all of it in memory */
    XlBook *b = &v->book; XlPart part; XlIn x; XlTok t; int rc = b->texts ? xl_find(&b->z, b->texts, &part) : 0, in = 0, sound = 0, bad = 0; conv_Buf w = {0}; uint64_t end = 0;
    v->nword = 0; v->words.file = vu_path(v->dir, "words"); v->ends.file = vu_path(v->dir, "ends"); if (rc < 0 || (rc && xl_begin(&x, &b->z, &part))) return dta_e(err);
    if (!rc) return VU_OK;
    while (!(rc = xl_next(&x, &t)) && t.kind != XT_END && !bad) {
        if (t.kind == XT_TEXT || t.kind == XT_RAW) { if (in && !sound) xl_words(&w, &t, 1); continue; }
        const int go = t.kind == XT_OPEN && !t.self;
        if (xl_is(&t, "t")) in = go; else if (xl_is(&t, "rPh")) sound = go;
        else if (xl_is(&t, "si") && (t.kind == XT_CLOSE || t.self)) { end += w.n; if ((w.n && (bad = dtx_spill(&v->words, w.p, w.n, err, errlen))) || (bad = dtx_spill(&v->ends, &end, 8, err, errlen))) break; v->nword++; w.n = 0; in = sound = 0; }
    }
    xl_done(&x); free(w.p); if (bad) return bad;
    if (rc) return dta_e(err);
    if ((rc = dtx_spilled(&v->words, err, errlen))) return rc;
    return dtx_spilled(&v->ends, err, errlen);
}
static const uint8_t *dtx_word(const VcolData *v, uint64_t k, uint64_t *n) { uint64_t a = 0, e; if (k) memcpy(&a, v->ends.p + 8 * (k - 1), 8); memcpy(&e, v->ends.p + 8 * k, 8); *n = e - a; return v->words.p + a; }

/* ================================================================ row by row: never more than one of them in memory */

typedef struct { uint32_t col, style; int kind, formula; uint64_t v, n; } DtxGot;      /* v: a number, the bits of one, the number of a shared text, or a place in the text of the row */
typedef struct { VcolData *v; XlIn x; conv_Buf w, text; uint64_t next, row; DtxGot *c; uint32_t n, cap; int over, have, end; int32_t *to, *cell; } DtxRows;      /* next: the row after the last one, from 0. For dtx_next: have: `row` waits to be used; to: column of the sheet -> of the file; cell: column of the file -> its cell in this row, -1 */
static int dtx_rows(VcolData *v, DtxRows *r, char *err, size_t errlen) {
    XlPart part; memset(r, 0, sizeof *r); r->v = v; v->book.z.err = err; v->book.z.errlen = errlen; const int rc = xl_find(&v->book.z, v->part, &part);
    if (rc <= 0) return rc < 0 ? dta_e(err) : vu_fail(err, errlen, VU_E_CORRUPT, "%s: the sheet is not in it", v->path);
    return xl_begin(&r->x, &v->book.z, &part) ? dta_e(err) : VU_OK;
}
static void dtx_rows_end(DtxRows *r) { xl_done(&r->x); free(r->w.p); free(r->text.p); free(r->c); free(r->to); free(r->cell); memset(r, 0, sizeof *r); }
static void dtx_end(DtaRead *r) { DtxRows *q = (DtxRows *)r->own; dtx_rows_end(q); free(q); r->own = NULL; }
/* what the cell holds, by the rules of table/xlsx.c */
static int dtx_kind(DtxRows *r, int type, uint32_t style, DtxGot *g, char *err, size_t errlen) {
    const VcolData *v = r->v; const XlBook *b = &v->book; const conv_Buf *w = &r->w; int64_t i = 0; double d = 0; g->kind = XK_NONE; g->v = g->n = 0;
    if (type == 'x' || type == 'd') {
        int ok = 0; const int unit = type == 'd' ? date_unit(w->p, w->n) : -1; const int64_t ms = unit >= 0 ? w5_parse_datetime(w->p, w->n, 7, &ok) : 0;
        if (ok) { d = (double)ms / 86400000.0 + (b->from1904 ? 24107 : 25569); if (!b->from1904 && d < 61) d -= 1; g->kind = XK_DATE; memcpy(&g->v, &d, 8); } else g->kind = w->n ? XK_TEXT : XK_EMPTY;
    } else if (type == 's') {
        if (!as_int(w->p, w->n, &i) || i < 0 || (uint64_t)i >= v->nword) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: a cell names a text that is not there", v->path);
        (void)dtx_word(v, (uint64_t)i, &g->n); g->kind = g->n ? XK_WORD : XK_EMPTY; g->v = (uint64_t)i;
    } else if (type == 'e') g->kind = XK_ERROR;
    else if (type == 'b') { if (w->n) { g->kind = XK_BOOL; g->v = *w->p == '1' || (*w->p | 32) == 't'; } }
    else if (w->n) {
        if (as_int(w->p, w->n, &i)) { g->kind = XK_INT; g->v = (uint64_t)i; d = (double)i; } else if (as_float(w->p, w->n, &d) && isfinite(d)) { g->kind = XK_FLOAT; memcpy(&g->v, &d, 8); } else g->kind = XK_TEXT;
        if (style < b->ndate && b->date[style] && g->kind != XK_TEXT && d >= 0 && d < 2958466) { g->kind = XK_DATE; memcpy(&g->v, &d, 8); }
    }
    if (g->kind == XK_TEXT) { g->v = r->text.n; g->n = w->n; conv_put(&r->text, w->p, w->n); }
    return VU_OK;
}
static void dtx_behind(VcolData *v, const XlTok *t) {                 /* what stands behind the cells: merged ones, a locked sheet */
    uint64_t n = 0; const uint8_t *s;
    if (xl_is(t, "sheetProtection")) { s = xl_attr(t, "sheet", &n); if (s && ((n == 1 && *s == '1') || (n == 4 && !memcmp(s, "true", 4)))) { v->change = 0; snprintf(v->why, sizeof v->why, "the sheet is locked: in Excel its protection can be taken away"); } }
    else if (xl_is(t, "mergeCell")) {
        s = xl_attr(t, "ref", &n); const uint8_t *m = s ? (const uint8_t *)memchr(s, ':', (size_t)n) : NULL; uint64_t r0, r1; uint32_t c0, c1;
        if (m && dtx_ref(s, (uint64_t)(m - s), &r0, &c0) && dtx_ref(m + 1, n - (uint64_t)(m - s) - 1, &r1, &c1)) { v->merged = (DtaBox *)edit_xrealloc(v->merged, (v->nmerged + 1ull) * sizeof *v->merged); v->merged[v->nmerged++] = (DtaBox){(uint32_t)r0, c0, (uint32_t)r1, c1}; }
    }
}
/* the next row: 1; 0: there is none; < 0. m: the first time, also what stands behind the cells */
static int dtx_row(DtxRows *r, VcolData *m, char *err, size_t errlen) {
    XlTok t; int rc, in = 0, words = 0, sound = 0, type = 'n', inside = 0, formula = 0; uint32_t style = 0, col = 0; r->n = 0; r->text.n = 0;
    while (!(rc = xl_next(&r->x, &t)) && t.kind != XT_END) {
        if (t.kind == XT_TEXT || t.kind == XT_RAW) { if (words && !sound) { if (type == 'n' && t.kind == XT_TEXT) conv_put(&r->w, t.a, t.na); else xl_words(&r->w, &t, type != 'n'); } continue; }
        const int go = t.kind == XT_OPEN; uint64_t n; const uint8_t *a; int64_t to;
        if (r->over) { if (go && m) dtx_behind(m, &t); continue; }
        if (xl_is(&t, "row")) {
            if (!go) { if (inside) return 1; continue; }
            r->row = r->next; if ((a = xl_attr(&t, "r", &n)) != NULL) { if (!as_int(a, n, &to) || to <= (int64_t)r->next || to > XL_ROWS) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: the rows of the sheet are not in order", r->v->path); r->row = (uint64_t)to - 1; }
            if (r->row >= XL_ROWS) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: a sheet has at most %d rows", r->v->path, (int)XL_ROWS);
            r->next = r->row + 1; if (t.self) return 1;
            inside = 1; col = 0;
        } else if (xl_is(&t, "c")) {
            if (go) {
                if (!inside) continue;
                if ((a = xl_attr(&t, "r", &n)) != NULL) { uint64_t q = 0; uint32_t c = 0; while (q < n && q < 4 && (a[q] | 32) >= 'a' && (a[q] | 32) <= 'z') c = c * 26 + (a[q++] | 32u) - 96; if (!c || c > XL_COLS) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: a cell has no place", r->v->path); col = c; }
                else if (++col > XL_COLS) return vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: a sheet has at most %d columns", r->v->path, (int)XL_COLS);
                type = 'n'; if ((a = xl_attr(&t, "t", &n)) != NULL && n) type = n == 1 ? *a : *a == 's' || *a == 'i' ? 'x' : 'n';      /* str, inlineStr */
                style = 0; if ((a = xl_attr(&t, "s", &n)) != NULL && as_int(a, n, &to) && to > 0 && to < INT32_MAX) style = (uint32_t)to;
                r->w.n = 0; in = !t.self; words = sound = formula = 0; continue;
            }
            if (!in) continue;
            in = words = 0; if (r->n == r->cap) { r->cap = r->cap ? 2 * r->cap : 64; r->c = (DtxGot *)edit_xrealloc(r->c, r->cap * sizeof *r->c); }
            DtxGot *g = &r->c[r->n]; g->col = col - 1; g->style = style; g->formula = formula; if ((rc = dtx_kind(r, type, style, g, err, errlen))) return rc;
            r->n++;
        } else if (xl_is(&t, "f")) formula |= go && in;
        else if (xl_is(&t, "v") || xl_is(&t, "t")) words = go && !t.self && in; else if (xl_is(&t, "rPh")) sound = go && !t.self;
        else if (xl_is(&t, "sheetData") && (!go || t.self)) { if (!m) return 0; r->over = 1; }
    }
    return rc ? dta_e(err) : inside && !r->over ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is damaged: a row ends in the middle", r->v->path) : 0;
}
static const uint8_t *dtx_text(const DtxRows *r, const DtxGot *g, uint64_t *n) { if (g->kind == XK_WORD) return dtx_word(r->v, g->v, n); *n = g->n; return r->text.p + g->v; }

/* ================================================================ opening */

static void dtx_close(VcolData *v) {
    if (v->booked) xl_close(&v->book);
    v->booked = 0; dtx_unspill(&v->words); dtx_unspill(&v->ends); for (uint32_t k = 0; k < v->ncols; k++) { free(v->col[k].run); free(v->col[k].name.p); }
    free(v->col); v->col = NULL; v->ncols = 0; free(v->merged); v->merged = NULL; v->nmerged = 0;
}
static int dtx_dated(const VcolData *v, int64_t s) { return s >= 0 && s < (int64_t)v->book.ndate && v->book.date[s]; }
/* all rows once: where the table is, its names, what may not be changed, and how new cells look */
static int dtx_scan(VcolData *v, int grow, uint64_t *rows, char *err, size_t errlen) {
    DtxRows r; int rc = dtx_rows(v, &r, err, errlen), odd = 0; uint64_t base = grow ? UINT64_MAX : v->base, last = 0; XlGrid g; memset(&g, 0, sizeof g); g.b = &v->book; *rows = 0;
    while (!rc && (rc = dtx_row(&r, v, err, errlen)) > 0) {
        rc = 0; int64_t was = -1;
        for (uint32_t k = 0; k < r.n; k++) {
            const DtxGot *c = &r.c[k]; DtxCol *q = dtx_col(v, c->col); odd |= (int64_t)c->col <= was; was = c->col; if (c->formula) dtx_mark(q, (uint32_t)r.row);
            if (base == UINT64_MAX && (c->kind == XK_NONE || c->kind == XK_EMPTY || c->kind == XK_ERROR)) continue;      /* the table begins with something */
            if (base == UINT64_MAX) base = r.row;
            if (r.row >= base + (v->header ? 1 : 0)) { q->style = c->style; if (dtx_dated(v, c->style)) q->day = c->style; }
            if (c->kind == XK_NONE) continue;
            q->used = 1; last = r.row; if (!grow || !v->header || r.row != base) continue;
            q->name.n = 0; if (c->kind == XK_TEXT || c->kind == XK_WORD) { uint64_t n; const uint8_t *p = dtx_text(&r, c, &n); wjb_put(&q->name, p, n); }
            else if (c->kind != XK_EMPTY && c->kind != XK_ERROR) { uint8_t kind = (uint8_t)c->kind; uint64_t val = c->v; XlCol one; memset(&one, 0, sizeof one); one.k = &kind; one.v = &val; one.rows = 1; xl_as_text(&g, &one, 0, &q->name); }
        }
    }
    dtx_rows_end(&r); if (rc) return rc;
    if (odd) { v->change = 0; snprintf(v->why, sizeof v->why, "the cells of a row are not in order in it"); }
    if (base != UINT64_MAX) { v->base = base; *rows = last >= base ? last - base + 1 : 0; }
    return VU_OK;
}
/* grow: the first time, with the names of the columns; else the sheet is read again after it was saved, and stays what it was */
static int dtx_open(VcolData *v, const char *sheet, int grow, char *err, size_t errlen) {
    XlBook *b = &v->book; XlPart sign; uint64_t rows; dtx_close(v); v->booked = 1; int rc = xl_book(b, v->source, err, errlen); if (rc) return dta_e(err);
    if (grow) { const int at = xl_sheet_no(b, sheet); if (at < 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such sheet with cells", v->path); v->sheet = (uint32_t)at; }
    if (v->sheet >= b->n || !b->s[v->sheet].grid || !b->s[v->sheet].part) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "'%.200s' is a chart, not a sheet of cells", v->sheet < b->n ? b->s[v->sheet].name : "");
    free(v->part); v->part = vu_dup(b->s[v->sheet].part, strlen(b->s[v->sheet].part)); if (xl_styles(b)) return dta_e(err);
    if ((rc = dtx_shared(v, err, errlen))) return rc;
    if (xl_find(&b->z, "_xmlsignatures/origin.sigs", &sign) == 1) { v->change = 0; snprintf(v->why, sizeof v->why, "the file is signed, and a change would break the signature"); }
    if ((rc = dtx_scan(v, grow, &rows, err, errlen)) || !grow) return rc;
    if (!rows) return vu_fail(err, errlen, VU_E_DATA, "%s: the sheet '%.200s' is empty", v->path, b->s[v->sheet].name);
    v->rows = rows - (v->header ? 1 : 0); v->name = (char **)edit_xcalloc((v->ncols + 1ull) * sizeof *v->name); v->at = (uint32_t *)edit_xcalloc((v->ncols + 1ull) * 4);
    for (uint32_t k = 0; k < v->ncols; k++) if (v->col[k].used) {     /* a column with nothing in it is left out */
        WJBuf *t = &v->col[k].name; char l[8]; uint64_t s = 0; while (s < t->n && t->p[s] <= ' ') s++;
        if (s == t->n) { t->n = 0; xl_letters(k, l); vu_s(t, l); }
        v->name[v->ncol] = dta_unique(&v->names, t->p, t->n, v->ncol); v->at[v->ncol++] = k;
    }
    return VU_OK;
}
static void dtx_give(const DtxRows *r, const DtxGot *c, DtaCells *o, WJBuf *b) {      /* one cell as those of all formats; NULL: there is none */
    XlGrid g; char t[32]; uint64_t n; const uint8_t *p; memset(&g, 0, sizeof g); g.b = &r->v->book; b->n = 0;
    switch (c ? c->kind : XK_NONE) {
    case XK_INT: dta_put(o, 'n', (const uint8_t *)t, (uint64_t)snprintf(t, sizeof t, "%lld", (long long)c->v), 0, 0); break;
    case XK_FLOAT: wj_float(xl_bits(c->v), b); dta_put(o, 'n', b->p, b->n, 0, 0); break;
    case XK_BOOL: dta_put(o, 'b', (const uint8_t *)(c->v ? "true" : "false"), c->v ? 4 : 5, 0, 0); break;
    case XK_DATE: { const int64_t ms = xl_ms(&g, xl_bits(c->v)); if (ms % 86400000 == 0) w5_iso(ms / 86400000, 3, b); else if (ms % 1000 == 0) w5_iso(ms / 1000, 6, b); else w5_iso(ms, 7, b); dta_put(o, 'd', b->p, b->n, 0, 0); break; }
    case XK_TEXT: case XK_WORD: p = dtx_text(r, c, &n); dta_put(o, 's', p, n, 0, 0); break;
    case XK_EMPTY: dta_put(o, 's', NULL, 0, 0, 0); break;
    case XK_ERROR: dta_put(o, 'e', NULL, 0, 0, 0); break;
    default: dta_put(o, 0, NULL, 0, 0, 0);
    }
}
static int dtx_next(VcolData *v, DtaRead *r, char *err, size_t errlen) {
    DtxRows *q = (DtxRows *)r->own; const uint64_t skip = v->base + (v->header ? 1 : 0); int rc = VU_OK; v->book.z.err = err; v->book.z.errlen = errlen;
    if (!q) {
        r->own = q = (DtxRows *)edit_xcalloc(sizeof *q); r->excel = 1; if ((rc = dtx_rows(v, q, err, errlen))) return rc;
        q->to = (int32_t *)edit_xmalloc(XL_COLS * 4); q->cell = (int32_t *)edit_xmalloc((r->n + 1ull) * 4); for (uint32_t k = 0; k < XL_COLS; k++) q->to[k] = -1;
        for (uint32_t k = 0; k < v->ncol; k++) q->to[v->at[k]] = (int32_t)k;
    }
    for (uint64_t bytes = 0; r->n_rows < 16384 && r->first + r->n_rows < v->rows && bytes < DTA_BYTES;) {
        const uint64_t want = skip + r->first + r->n_rows; bytes = 0;
        while (!q->end && (!q->have || q->row < want)) { if ((rc = dtx_row(q, NULL, err, errlen)) < 0) return rc; q->have = rc; q->end = !rc; }
        for (uint32_t k = 0; k < r->n; k++) q->cell[k] = -1;
        if (q->have && q->row == want) for (uint32_t k = 0; k < q->n; k++) { const int32_t c = q->to[q->c[k].col]; if (c >= 0 && q->c[k].kind != XK_NONE) q->cell[c] = (int32_t)k; }
        for (uint32_t k = 0; k < r->n; k++) { dtx_give(q, q->cell[k] < 0 ? NULL : &q->c[q->cell[k]], &r->c[k], &r->t); bytes += r->c[k].b.n; }
        dta_row(r, 0, 0, 0, 0);
    }
    r->end = r->first + r->n_rows >= v->rows; return VU_OK;
}

/* ================================================================ saving: the old sheet goes past and the new one is packed at the same time */

typedef struct { uint32_t col; int kind; uint64_t at, n; } DtxCell;   /* kind: 0 empty, n, b, s, d */
typedef struct {
    VcolData *v; DtaOut *o; XlIn x; z_stream z; int held, in_all, drop; uint64_t i, done, from, size, packed, seen; uint32_t crc, was;      /* i: behind the last tag, from: where it begins, done: up to here it is written; held: 1 a row, 2 the end of the rows: it waits. in_all: the empty sheet was opened for rows. was: of the old bytes */
    XlTok t; DtxAt a; int begun; char pre[40]; DtxCell *c; uint32_t n, cap; WJBuf b, w; int rc; char *err; size_t errlen;      /* pre: the letters before every name ("x:"), mostly none. c, b: the changed cells of one row */
} DtxSave;
/* what the cell holds is put into b as Excel has it -> its kind, 0: nothing, < 0: Excel cannot hold it */
static int dtx_value(const VcolData *v, const DtaCol *c, const W5Val *val, uint64_t q, WJBuf *t, WJBuf *b, char *err, size_t errlen) {
    int kind = dta_cell(val, q, c->is, t); if (!kind) return 0;
    double f; if (kind == 'j') kind = 's';
    if (kind == 's' && c->loose && t->n && dta_float(t->p, t->n, &f)) kind = 'n';      /* a column of numbers and texts */
    if (kind == 'n') { if (c->is.t != DT_FLOAT && xl_digits(t->p, t->n) > 15) return vu_fail(err, errlen, VU_E_DATA, "Excel keeps 15 digits of a number: %.*s would be changed", (int)(t->n > 40 ? 40 : t->n), (const char *)t->p); wjb_put(b, t->p, t->n); return kind; }
    if (kind == 'b') { vu_s(b, *t->p == 't' ? "1" : "0"); return kind; }
    if (kind == 'd') {
        static const int64_t per[] = {0, 0, 0, 1, 24, 1440, 86400, 86400000, 86400000000, 86400000000000}; const int64_t x = dta_i64(val, q), u = per[c->is.unit], day = floordiv(x, u), rest = x - day * u; const double part = (double)rest / (double)u;
        const int64_t serial = v->book.from1904 ? day + 24107 : day + (day < -25508 ? 25568 : 25569);
        if (serial < (v->book.from1904 ? 0 : 1) || day > 2932896 || (c->is.unit > 7 && rest % (u / 86400000))) return vu_fail(err, errlen, VU_E_DATA, "Excel holds times from %d to 9999, to a thousandth of a second", v->book.from1904 ? 1904 : 1900);
        if (rest) wj_float((double)serial + part, b); else wj_int(serial, b);
        return kind;
    }
    conv_Buf x = {0}; const int bad = xl_quote(&x, t->n ? t->p : (const uint8_t *)"", t->n, 1, XL_TEXT); if (!bad) wjb_put(b, x.p, x.n);
    free(x.p); return bad ? vu_fail(err, errlen, VU_E_DATA, "a cell of Excel holds at most %d characters", XL_TEXT) : 's';
}
/* may this cell be changed at all? row: of the sheet */
static int dtx_may(const VcolData *v, uint64_t row, uint32_t col, char *err, size_t errlen) {
    char l[8]; xl_letters(col, l); if (dtx_formula(v, row, col)) return vu_fail(err, errlen, VU_E_PERM, "cell %s%llu is calculated by a formula, which can only be changed in a program for tables", l, VU_U(row + 1));
    for (uint32_t k = 0; k < v->nmerged; k++) { const DtaBox *m = &v->merged[k]; if (row >= m->r0 && row <= m->r1 && col >= m->c0 && col <= m->c1 && (row != m->r0 || col != m->c0)) return vu_fail(err, errlen, VU_E_PERM, "cell %s%llu is covered by a merged one", l, VU_U(row + 1)); }
    return VU_OK;
}
static void dtx_out(DtxSave *s, const void *p, uint64_t n, int last) { /* packed, into the new file */
    uint8_t t[32768]; const uint8_t *q = (const uint8_t *)p; if (s->rc) return;
    do {
        const uint64_t k = n < 1u << 30 ? n : 1u << 30; if (k) { s->crc = (uint32_t)crc32(s->crc, q, (uInt)k); s->z.next_in = (Bytef *)(uintptr_t)q; s->z.avail_in = (uInt)k; s->size += k; q += k; n -= k; }
        int r; do { s->z.next_out = t; s->z.avail_out = sizeof t; r = deflate(&s->z, last && !n ? Z_FINISH : Z_NO_FLUSH); if (r == Z_STREAM_ERROR) { s->rc = vu_fail(s->err, s->errlen, VU_E_OTHER, "the sheet could not be packed"); return; } wjb_put(&s->o->b, t, sizeof t - s->z.avail_out); s->packed += sizeof t - s->z.avail_out; } while (!s->z.avail_out || (last && !n && r != Z_STREAM_END));
        s->rc = dta_flush(s->o, 1u << 20, s->err, s->errlen);
    } while (n && !s->rc);
}
static void dtx_to(DtxSave *s, uint64_t x) { if (x > s->done && !s->drop) dtx_out(s, s->x.b + s->done, x - s->done, 0); if (x > s->done) s->done = x; }
static void dtx_say(DtxSave *s) { if (s->w.n) dtx_out(s, s->w.p, s->w.n, 0); s->w.n = 0; }
static int dtx_more(DtxSave *s) {                                     /* the next bytes of the old sheet; what is written leaves the memory */
    const uint64_t gone = s->done; s->x.at = gone; const int r = xl_more(&s->x); if (r < 0) { s->rc = dta_e(s->err); return 0; }
    const uint64_t got = s->x.out - s->seen; s->i -= gone; s->done = 0; if (got) s->was = (uint32_t)crc32(s->was, s->x.b + s->x.n - got, (uInt)got);
    s->seen = s->x.out; return r;
}
static int dtx_tok(DtxSave *s) {                                      /* the next tag: 1, 0: the end, or s->rc */
    while (!s->rc) { uint64_t i = s->i; if (dtx_tag(s->x.b, s->x.n, &i, &s->t, &s->from)) { s->i = i; return 1; } dtx_to(s, s->i); if (!dtx_more(s)) return 0; }
    return 0;
}
/* everything before this row goes over as it is. Then held is 1, a row at or behind it waits, or 2 */
static void dtx_upto(DtxSave *s, uint64_t row) {
    if (s->held == 2 || (s->held == 1 && s->a.row >= row)) return;
    s->held = 0;
    while (dtx_tok(s)) {
        if (xl_is(&s->t, "sheetData")) {
            const uint64_t l = (uint64_t)(s->t.name - (s->x.b + s->from)) - (s->t.kind == XT_CLOSE ? 2 : 1); if (l < sizeof s->pre) { memcpy(s->pre, s->t.name - l, (size_t)l); s->pre[l] = 0; }
            if (s->t.kind == XT_OPEN && !s->t.self) { s->begun = 1; continue; }
            s->held = 2; return;
        }
        if (s->begun && dtx_at(&s->a, &s->t) == 1 && s->a.row >= row) { s->held = 1; return; }
    }
    if (!s->rc) s->rc = vu_fail(s->err, s->errlen, VU_E_CORRUPT, "the sheet is written in a way that cannot be changed here");
}
/* the look of a cell: its own, else that of the last one in its column; a time needs one that is a time */
static int64_t dtx_style(DtxSave *s, const DtxCell *c, int64_t own) {
    const VcolData *v = s->v; const DtxCol *q = c->col < v->ncols ? &v->col[c->col] : NULL; const int64_t x = own >= 0 ? own : q ? q->style : -1; if (c->kind != 'd' || dtx_dated(v, x)) return x;
    if (q && q->day >= 0) return q->day;
    for (uint32_t k = 0; k < v->book.ndate; k++) if (v->book.date[k]) return k;
    if (!s->rc) s->rc = vu_fail(s->err, s->errlen, VU_E_UNSUPPORTED, "the file has no look for times");
    return -1;
}
static void dtx_cell(DtxSave *s, uint64_t row, const DtxCell *c, int64_t own) {
    WJBuf *o = &s->w; const char *pre = s->pre; char l[8]; const int text = c->kind == 's'; const int64_t style = dtx_style(s, c, own); xl_letters(c->col, l); if (!c->kind && style <= 0) return;      /* nothing in it, and no look */
    vu_f(o, "<%sc r=\"%s%llu\"", pre, l, VU_U(row + 1)); if (style > 0) vu_f(o, " s=\"%lld\"", (long long)style);
    if (!c->kind) { vu_s(o, "/>"); return; }
    vu_s(o, c->kind == 'b' ? " t=\"b\">" : text ? " t=\"inlineStr\">" : ">"); if (text) vu_f(o, "<%sis><%st xml:space=\"preserve\">", pre, pre); else vu_f(o, "<%sv>", pre);
    wjb_put(o, s->b.p + c->at, c->n); if (text) vu_f(o, "</%st></%sis></%sc>", pre, pre, pre); else vu_f(o, "</%sv></%sc>", pre, pre);
}
static void dtx_skip(DtxSave *s, const char *name) { s->drop = 1; while (dtx_tok(s) && !(s->t.kind == XT_CLOSE && xl_is(&s->t, name))) {} dtx_to(s, s->i); s->drop = 0; }      /* behind its end, and nothing of it is written */
static void dtx_change(DtxSave *s, uint64_t row) {                    /* the cells in s->c, by column, into this row */
    uint32_t k = 0; dtx_upto(s, row); if (s->rc) return;
    if (s->held == 1 && s->a.row == row) {
        s->held = 0; if (s->t.self) { dtx_to(s, s->i - 2); vu_s(&s->w, ">"); for (; k < s->n; k++) dtx_cell(s, row, &s->c[k], -1); vu_f(&s->w, "</%srow>", s->pre); dtx_say(s); s->done = s->i; return; }
        while (dtx_tok(s)) {
            if (s->t.kind == XT_CLOSE && xl_is(&s->t, "row")) { dtx_to(s, s->from); for (; k < s->n; k++) dtx_cell(s, row, &s->c[k], -1); dtx_say(s); return; }
            if (dtx_at(&s->a, &s->t) != 2) continue;
            const uint32_t col = s->a.col++; if (k == s->n || s->c[k].col > col) continue;
            dtx_to(s, s->from); while (k < s->n && s->c[k].col < col) dtx_cell(s, row, &s->c[k++], -1);
            if (k < s->n && s->c[k].col == col) { uint64_t l; const uint8_t *z = xl_attr(&s->t, "s", &l); int64_t own = 0; if (!z || !as_int(z, l, &own)) own = 0; dtx_cell(s, row, &s->c[k++], own); dtx_say(s); if (s->t.self) s->done = s->i; else dtx_skip(s, "c"); }
            else dtx_say(s);
        }
        if (!s->rc) s->rc = vu_fail(s->err, s->errlen, VU_E_CORRUPT, "a row of the sheet ends in the middle");
        return;
    }
    dtx_to(s, s->from); if (s->held == 2 && s->t.kind == XT_OPEN && !s->in_all) { vu_f(&s->w, "<%ssheetData>", s->pre); s->done = s->i; s->in_all = 1; }      /* <sheetData/> */
    vu_f(&s->w, "<%srow r=\"%llu\">", s->pre, VU_U(row + 1)); for (; k < s->n; k++) dtx_cell(s, row, &s->c[k], -1); vu_f(&s->w, "</%srow>", s->pre); dtx_say(s);
}
static int dtx_emit(DtaMerge *m, int what, void *who, char *err, size_t errlen) {
    DtxSave *s = (DtxSave *)who; const VcolData *v = m->v; const DtaForm *f = m->f; const uint64_t skip = v->base + (v->header ? 1 : 0), row = skip + m->out, was = skip + m->rd.first + m->r; s->err = err; s->errlen = errlen;
    if (what == 'd') {
        if (dtx_formulas_in(v, was)) return vu_fail(err, errlen, VU_E_PERM, "row %llu of the sheet has formulas and cannot be removed here", VU_U(was + 1));
        if (was < row) return VU_OK;                                  /* a new row stands there already */
        dtx_upto(s, was); if (!s->rc && s->held == 1 && s->a.row == was) { s->held = 0; dtx_to(s, s->from); if (s->t.self) s->done = s->i; else dtx_skip(s, "row"); }
        return s->rc;
    }
    if (what == 'k' && row != was) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "in an Excel file rows can only be added and removed at the end: formulas and charts name cells by their place");
    if (row >= XL_ROWS) return vu_fail(err, errlen, VU_E_LIMIT, "a sheet of Excel has at most %d rows", (int)XL_ROWS);
    if (what == 'k' && m->all) return VU_OK;
    s->n = 0; s->b.n = 0;
    for (uint32_t k = 0; k < f->n; k++) {
        if (what == 'k' && m->same[k]) continue;
        const uint32_t col = v->at[f->c[k].from]; int rc = dtx_may(v, row, col, err, errlen); if (rc) return rc;
        const uint64_t at = s->b.n; const int kind = dtx_value(v, &f->c[k], &m->val[k], m->q, &m->b, &s->b, err, errlen); if (kind < 0) return kind;
        if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 64; s->c = (DtxCell *)edit_xrealloc(s->c, s->cap * sizeof *s->c); }
        s->c[s->n++] = (DtxCell){col, kind, at, s->b.n - at};
    }
    dtx_change(s, row); return s->rc;
}
/* the sheet anew -> what the list of parts says about it */
static int dtx_sheet(VcolData *v, DtaOut *o, uint32_t crc, uint32_t is[3], char *err, size_t errlen) {
    DtxSave s; XlPart part; memset(&s, 0, sizeof s); s.v = v; s.o = o; s.err = err; s.errlen = errlen; s.crc = s.was = (uint32_t)crc32(0, NULL, 0); int rc = xl_find(&v->book.z, v->part, &part);
    if (rc <= 0 || xl_begin(&s.x, &v->book.z, &part)) return dta_e(err);
    if (deflateInit2(&s.z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { xl_done(&s.x); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
    rc = dta_merge(v, v->now, dtx_emit, &s, err, errlen); s.err = err; s.errlen = errlen; if (!rc) { dtx_upto(&s, UINT64_MAX); rc = s.rc; }
    if (!rc) {
        dtx_to(&s, s.in_all ? s.i : s.from); if (s.in_all) { vu_f(&s.w, "</%ssheetData>", s.pre); dtx_say(&s); }
        do dtx_to(&s, s.x.n); while (!s.rc && dtx_more(&s));
        dtx_out(&s, NULL, 0, 1); rc = s.rc;
    }
    if (!rc && s.was != crc) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the sheet is damaged in the file", v->path);
    if (!rc && (s.size >= UINT32_MAX || s.packed >= UINT32_MAX)) rc = vu_fail(err, errlen, VU_E_LIMIT, "a sheet of more than 4 GB is not written");
    is[0] = s.crc; is[1] = (uint32_t)s.packed; is[2] = (uint32_t)s.size; deflateEnd(&s.z); xl_done(&s.x); free(s.c); free(s.b.p); free(s.w.p); return rc;
}
static void dtx_u(uint8_t *p, uint64_t v, int w) { for (int k = 0; k < w; k++) p[k] = (uint8_t)(v >> 8 * k); }
/* workbook.xml: all formulas are calculated anew when Excel opens the file. 1: it is put out */
static int dtx_again(VcolData *v, const char *name, DtaOut *o, uint32_t is[3], char *err, size_t errlen) {
    XlPart part; XlIn x; XlTok t; uint64_t i = 0, from, n, at = UINT64_MAX; int r = xl_find(&v->book.z, name, &part); if (r <= 0 || xl_begin(&x, &v->book.z, &part)) return dta_e(err);
    while ((r = xl_more(&x)) > 0) {}
    if (r < 0) { xl_done(&x); return dta_e(err); }
    while (at == UINT64_MAX && dtx_tag(x.b, x.n, &i, &t, &from)) if (t.kind == XT_OPEN && xl_is(&t, "calcPr")) { if (xl_attr(&t, "fullCalcOnLoad", &n)) break; at = (uint64_t)(t.a - x.b); }
    if (at == UINT64_MAX) { xl_done(&x); return 0; }
    DtxSave s; memset(&s, 0, sizeof s); s.o = o; s.err = err; s.errlen = errlen; s.crc = (uint32_t)crc32(0, NULL, 0); if (deflateInit2(&s.z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) { xl_done(&x); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
    dtx_out(&s, x.b, at, 0); dtx_out(&s, " fullCalcOnLoad=\"1\"", 19, 0); dtx_out(&s, x.b + at, x.n - at, 1); deflateEnd(&s.z); xl_done(&x); is[0] = s.crc; is[1] = (uint32_t)s.packed; is[2] = (uint32_t)s.size; return s.rc ? s.rc : 1;
}
/* the whole archive anew, piece by piece: parts that were not changed go over as they are packed */
static int dtx_save(VcolData *v, DtaOut *o, char *err, size_t errlen) {
    XlZip *z = &v->book.z; const uint8_t *p = z->m.p; const uint64_t n = z->m.n; uint64_t at = z->dir; WJBuf dir = {NULL, 0, 0}; int rc = VU_OK, seen = 0; z->err = err; z->errlen = errlen;
    for (uint32_t k = 0; k < z->n && !rc; k++) {
#define DTX_BAD { rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the list of its parts is damaged", v->path); break; }
        if (at + 46 > n || memcmp(p + at, "PK\1\2", 4)) DTX_BAD
        const uint32_t nl = xl_u(p + at + 28, 2); const uint64_t next = at + 46 + nl + xl_u(p + at + 30, 2) + xl_u(p + at + 32, 2), from = xl_u(p + at + 42, 4); uint32_t is[3] = {xl_u(p + at + 16, 4), xl_u(p + at + 20, 4), xl_u(p + at + 24, 4)};
        if (next > n || from + 30 > n || memcmp(p + from, "PK\3\4", 4)) DTX_BAD
        const uint64_t head = 30ull + xl_u(p + from + 26, 2) + xl_u(p + from + 28, 2); if (from + head > n || is[1] > n - from - head) DTX_BAD
#undef DTX_BAD
        const uint64_t to = o->at + o->b.n, record = dir.n, old = is[1]; char *name = vu_dup(p + at + 46, nl); int own = 0; wjb_put(&o->b, p + from, head); wjb_put(&dir, p + at, next - at);
        if (!strcasecmp(name, v->part)) { rc = dtx_sheet(v, o, is[0], is, err, errlen); own = seen = 1; }
        else if (!strcasecmp(name, "workbook.xml") || xl_ends(name, "/workbook.xml")) { own = dtx_again(v, name, o, is, err, errlen); if (own < 0) rc = own; }
        for (uint64_t g = 0; !own && g < old && !rc; g += 1u << 20) { wjb_put(&o->b, p + from + head + g, old - g < 1u << 20 ? old - g : 1u << 20); rc = dta_flush(o, 1u << 20, err, errlen); }
        if (!rc) rc = dta_flush(o, 0, err, errlen);
        if (!rc && o->at >= UINT32_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "the file would be larger than 4 GB");
        if (!rc) {                                                    /* now the sizes are known: into both places. A copy of them behind the data is not needed then */
            uint8_t h[20], *d = dir.p + record; const uint32_t flags = xl_u(p + at + 8, 2) & ~8u, how = own ? 8 : xl_u(p + at + 10, 2); memcpy(h, p + from + 6, 20); dtx_u(h, flags, 2); dtx_u(h + 2, how, 2); dtx_u(d + 8, flags, 2); dtx_u(d + 10, how, 2); dtx_u(d + 42, to, 4);
            for (int q = 0; q < 3; q++) { dtx_u(h + 8 + 4 * q, is[q], 4); dtx_u(d + 16 + 4 * q, is[q], 4); }
            if (wall(o->fd, h, 20, to + 6)) rc = vu_fail(err, errlen, vu_classify(errno, NULL), "the new file cannot be written: %s", strerror(errno));
        }
        free(name); at = next;
    }
    if (!rc && !seen) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the sheet is not in it", v->path);
    if (!rc) { uint8_t e[22] = {'P', 'K', 5, 6}; const uint64_t to = o->at + o->b.n; dtx_u(e + 8, z->n, 2); dtx_u(e + 10, z->n, 2); dtx_u(e + 12, dir.n, 4); dtx_u(e + 16, to, 4); if (dir.n) wjb_put(&o->b, dir.p, dir.n); wjb_put(&o->b, e, 22); }
    free(dir.p); return rc;
}
