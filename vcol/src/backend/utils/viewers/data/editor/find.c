/* find.c: searching in the cells of a table, and replacing. Part of vcol.c, through ../data.c. A cell is looked at as `rows` shows it: a text as it is, a number or a date as it is written. Bytes are not looked at */
typedef struct { WJBuf text; int fold; } DtfWant;
typedef struct { uint8_t *u; uint32_t *map; uint64_t room; WJBuf one; } DtfRoom;      /* a text in small letters, and where each of its bytes stands in the text as it is */
static uint32_t vtx_fold(uint32_t c);                                 /* ../../text/editor/find.c */
static void dtf_low(const uint8_t *p, uint64_t n, WJBuf *o) { for (uint64_t k = 0; k < n;) { uint32_t c = 0; k += mdv_cp(p + k, n - k, &c); mdv_put(o, vtx_fold(c)); } }
static int dtf_want(LpOpt *q, DtfWant *w) {
    uint64_t n = 0; const uint8_t *s = mde_given(q, q->x, "find", &n); w->fold = !lp_flag(q, "case"); memset(&w->text, 0, sizeof w->text);
    if (!q->rc && !n) lp_bad(q, "find", "a text to look for");
    if (!q->rc && n > 4096) lp_bad(q, "find", "at most 4096 bytes long");
    if (q->rc) return q->rc;
    if (w->fold) dtf_low(s, n, &w->text); else wjb_put(&w->text, s, n);
    return VU_OK;
}
/* the first hit at `from` or behind it, in the bytes of the text. 0: none */
static int dtf_next(const DtfWant *w, const uint8_t *u, uint64_t n, uint64_t from, uint64_t *at) {
    const uint64_t l = w->text.n; const uint8_t *t = w->text.p;
    for (uint64_t k = from; n >= l && k <= n - l; k++) { const uint8_t *e = (const uint8_t *)memchr(u + k, t[0], (size_t)(n - l + 1 - k)); if (!e) return 0; k = (uint64_t)(e - u); if (!memcmp(e, t, (size_t)l)) { *at = k; return 1; } }
    return 0;
}
static const uint8_t *dtf_text(const DtfWant *w, DtfRoom *r, const uint8_t *p, uint64_t n, uint64_t *un, const uint32_t **map) {      /* what is searched. *map NULL: every byte stands where it stood */
    *un = n; *map = NULL; if (!w->fold || !n) return p;
    if (4 * n + 8 > r->room) { r->room = 8 * n + 64; r->u = (uint8_t *)edit_xrealloc(r->u, (size_t)r->room); r->map = (uint32_t *)edit_xrealloc(r->map, (size_t)r->room * sizeof *r->map); }
    uint64_t k = 0; for (; k < n && p[k] < 128; k++) r->u[k] = (uint8_t)(p[k] + 32 * (p[k] >= 'A' && p[k] <= 'Z'));
    if (k == n) return r->u;
    uint64_t m = k; for (uint64_t z = 0; z < k; z++) r->map[z] = (uint32_t)z;
    while (k < n) { uint32_t c = 0; const uint32_t at = (uint32_t)k; k += mdv_cp(p + k, n - k, &c); r->one.n = 0; mdv_put(&r->one, vtx_fold(c)); for (uint64_t z = 0; z < r->one.n; z++) { r->u[m] = r->one.p[z]; r->map[m++] = at; } }
    r->map[m] = (uint32_t)n; *un = m; *map = r->map; return r->u;
}
static int dtf_col(const DtaForm *f, LpOpt *q, const WJNode *c) {     /* a number from 0, or a name. -1: there is none */
    if (c->t == WJ_INT) return c->v.i >= 0 && (uint64_t)c->v.i < f->n ? (int)c->v.i : -1;
    uint32_t near = 0; return c->t == WJ_STR ? dta_find(f, q->d.text + c->v.s.a, c->v.s.b, &near) : -1;
}
/* the cells in the order of the rows, forward from the one that is named, or back from the one before it. It stops after about a second, and says where it goes on */
static int dta_finds(VcolData *v, LpOpt *q, WJBuf *o) {
    char *err = q->err; const size_t errlen = q->errlen; const DtaForm *f = v->now; const int back = lp_flag(q, "back"); DtfWant w; DtfRoom room = {NULL, NULL, 0, {NULL, 0, 0}}; WJBuf cell = {NULL, 0, 0}; int rc = dtf_want(q, &w); if (rc) return rc;
    const int64_t x = ov_get(&q->d, q->x, "from"); uint64_t rows = 0, row = 0; uint32_t col = 0; const uint32_t nc = f->n; int hit = 0, more = 0;
    if (!(rc = dta_table_rows(v, &rows, err, errlen)) && back) row = rows;
    if (!rc && x >= 0 && q->d.node[x].t != WJ_NULL) {
        const int64_t r = q->d.node[x].t == WJ_OBJ ? ov_get(&q->d, x, "row") : -1, c = r < 0 ? -1 : ov_get(&q->d, x, "column"); int at = 0;
        if (r < 0 || q->d.node[r].t != WJ_INT || q->d.node[r].v.i < 0 || (c >= 0 && (at = dtf_col(f, q, &q->d.node[c])) < 0)) rc = lp_bad(q, "from", "a cell: its row, and its column");
        else { row = (uint64_t)q->d.node[r].v.i; col = (uint32_t)at; if (row >= rows) { row = rows; col = 0; } }
    }
    /* forward: cells >= (row, col); back: cells < (row, col) */
    W5Many *t = rc || f->none ? NULL : w5set_open(f->table, 2, err, errlen); if (!rc && !f->none && !t) rc = dta_e(err);
    W5Val *val = (W5Val *)edit_xcalloc((nc + 1ull) * sizeof *val); const uint64_t start = sys_mono_ms(); uint64_t step = 256;
    while (t && !rc && !hit && (back ? row || col : row < rows)) {
        if (sys_mono_ms() - start > 1000) { more = 1; break; }
        const uint64_t end = back ? row + (col > 0) : rows - row < step ? rows : row + step, at = back ? end > step ? end - step : 0 : row, n = end - at; uint32_t got = 0;
        for (; got < nc && !rc; got++) if (w5set_values(t, got, at, n, &val[got], err, errlen)) { rc = dta_e(err); break; }
        for (uint64_t i = 0; i < n && !rc && !hit; i++) {
            const uint64_t r = back ? end - 1 - i : at + i;
            for (uint32_t z = 0; z < nc && !hit; z++) {
                const uint32_t c = back ? nc - 1 - z : z; if ((!back && r == row && c < col) || (back && r == row && c >= col)) continue;
                const int k = dta_cell(&val[c], r - at, f->c[c].is, &cell); uint64_t un, h; const uint32_t *map; if (!k || k == 'x') continue;
                const uint8_t *u = dtf_text(&w, &room, cell.p, cell.n, &un, &map); if (dtf_next(&w, u, un, 0, &h)) { hit = 1; row = r; col = c; }
            }
        }
        for (uint32_t c = 0; c < got; c++) w5v_free(&val[c]);
        if (!hit) { row = back ? at : end; col = 0; if (step < 8192) step *= 2; }
    }
    if (t) w5set_close(t);
    if (!rc && hit) { vu_f(o, "{\"row\":%llu,\"column\":%u,\"name\":", VU_U(row), col); (void)wj_quote((const uint8_t *)f->c[col].name, strlen(f->c[col].name), 0, o); vu_s(o, "}"); }
    else if (!rc && more) vu_f(o, "{\"row\":null,\"column\":null,\"next\":{\"row\":%llu,\"column\":%u}}", VU_U(row), col);
    else if (!rc) vu_s(o, "null");
    free(val); free(cell.p); free(w.text.p); free(room.u); free(room.one.p); free(room.map); return rc;
}
/* a new text for a cell whose column stays what it is. 0: it does not fit */
static int dtf_put(const VcolData *v, DtaChanges *s, DtaType is, uint64_t row, uint32_t col, const uint8_t *p, uint64_t n) {
    int k = n ? 'u' : 's'; WJBuf own = {NULL, 0, 0};
    if (v->format == DTA_JSON) {
        k = 's'; WJDoc d; wj_init(&d); const int64_t x = is.t == DT_TEXT ? -1 : wj_parse(&d, p, n);
        if (is.t != DT_TEXT) {
            if (x < 0) { wj_free(&d); return 0; }
            const WJNode *w = &d.node[x]; k = w->t == WJ_STR ? 's' : w->t == WJ_TRUE || w->t == WJ_FALSE ? 'b' : w->t == WJ_NULL ? 0 : w->t == WJ_ARR || w->t == WJ_OBJ ? 'j' : 'n';
            if (k == 's') { wjb_put(&own, d.text + w->v.s.a, w->v.s.b); p = own.p ? own.p : (const uint8_t *)""; n = own.n; }
        }
        wj_free(&d);
    } else if (!n && is.t != DT_TEXT) return 0;                       /* nothing is no number */
    if (!dta_fits(v, is, k, p, n)) { free(own.p); return 0; }
    if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 64; s->c = (DtaChange *)edit_xrealloc(s->c, (size_t)s->cap * sizeof *s->c); }
    s->c[s->n] = (DtaChange){row, s->n, s->b.n, n, col, k}; s->n++; if (n) wjb_put(&s->b, p, n);
    free(own.p); return 1;
}
#define DTF_CELLS 5000000u
#define DTF_BYTES (512ull << 20)
/* every hit in every cell, or in one column. A cell whose new text does not fit the type of its column, or that has a formula, stays as it is and is counted. One step for undo */
static int dta_replace(VcolData *v, LpOpt *q, uint64_t *cells, uint64_t *wrong) {
    char *err = q->err; const size_t errlen = q->errlen; const DtaForm *f = v->now; DtfWant w; DtfRoom room = {NULL, NULL, 0, {NULL, 0, 0}}; WJBuf cell = {NULL, 0, 0}, o = {NULL, 0, 0}; DtaChanges s; memset(&s, 0, sizeof s); s.pick = 1; uint64_t rows = 0, wn = 0; int only = -1, with = 0;
    const uint8_t *put = mde_given(q, q->x, "with", &wn); const int64_t c1 = ov_get(&q->d, q->x, "column"); int rc = q->rc ? q->rc : !put ? lp_bad(q, "with", "a text") : dtf_want(q, &w); if (rc) return rc;
    if (c1 >= 0 && q->d.node[c1].t != WJ_NULL && (only = dtf_col(f, q, &q->d.node[c1])) < 0) rc = lp_bad(q, "column", "one that is there");
    if (!rc) rc = dta_table_rows(v, &rows, err, errlen);
    W5Many *t = rc || f->none ? NULL : w5set_open(f->table, 2, err, errlen); if (!rc && !f->none && !t) rc = dta_e(err);
    for (uint32_t c = only < 0 ? 0 : (uint32_t)only; t && !rc && c < (only < 0 ? f->n : (uint32_t)only + 1); c++) for (uint64_t at = 0; at < rows && !rc; at += 8192) {
        const uint64_t n = rows - at < 8192 ? rows - at : 8192; W5Val val; if (w5set_values(t, c, at, n, &val, err, errlen)) { rc = dta_e(err); break; }
        for (uint64_t r = 0; r < n && !rc; r++) {
            const int k = dta_cell(&val, r, f->c[c].is, &cell); uint64_t un, h, from = 0, had = 0; const uint32_t *map; if (!k || k == 'x') continue;
            const uint8_t *u = dtf_text(&w, &room, cell.p, cell.n, &un, &map); if (!dtf_next(&w, u, un, 0, &h)) continue;
            o.n = 0; do { const uint64_t a = map ? map[h] : h, z = map ? map[h + w.text.n] : h + w.text.n; wjb_put(&o, cell.p + had, a - had); if (wn) wjb_put(&o, put, wn); had = z; from = h + w.text.n; } while (dtf_next(&w, u, un, from, &h));
            wjb_put(&o, cell.p + had, cell.n - had); if (o.n == cell.n && !memcmp(o.p, cell.p, (size_t)o.n)) continue;
            if (!dtf_put(v, &s, f->c[c].is, at + r, c, o.p ? o.p : (const uint8_t *)"", o.n)) ++*wrong;
            else if (s.n > DTF_CELLS || s.b.n > DTF_BYTES) rc = vu_fail(err, errlen, VU_E_LIMIT, "that is in more than %u cells, or 512 MB of text: replace it column by column", DTF_CELLS);
        }
        w5v_free(&val);
    }
    if (t) w5set_close(t);
    if (!rc && s.n) { const uint32_t was = v->done; rc = dta_apply(v, &s, rows, 0, NULL, 0, &with, err, errlen); if (rc && v->done > was) { char no[300]; (void)dta_undo(v, no, sizeof no); dta_forget(v, v->done); } }
    *cells = s.n; *wrong += s.wrong; free(s.c); free(s.b.p); free(cell.p); free(o.p); free(w.text.p); free(room.u); free(room.one.p); free(room.map); return rc;
}
