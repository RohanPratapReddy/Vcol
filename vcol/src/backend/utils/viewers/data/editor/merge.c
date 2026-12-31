/* merge.c: the file and the table side by side, row by row. Part of vcol.c, through ../data.c
 *
 * Both are read from front to back in batches, so neither has to fit into memory. A row of the table knows by its id which row of the file it was (DtaRun). */

typedef struct {
    VcolData *v; const DtaForm *f; DtaRead rd; W5Many *t; W5Scan *sc; uint32_t *col; W5Val *val, *was; W5In *in; W5Keep keep; uint64_t *id, nval, q, row, r, out; uint8_t *same; int all, got; WJBuf b;      /* val[k], q: the value in the table; was[k], r: in the file; row: of the table, for val[..][0]; id: of all its rows; all: no cell differs */
} DtaMerge;
typedef int (*DtaEmit)(DtaMerge *m, int what, void *who, char *err, size_t errlen);      /* what: k: in both, n: only in the table, d: only in the file */

static void dta_merge_end(DtaMerge *m) {
    if (m->got) for (uint32_t k = 0; k < m->f->n; k++) w5v_free(&m->val[k]);
    if (m->sc) w5scan_close(m->sc);
    if (m->t) w5set_close(m->t);
    dta_end(&m->rd); w5b_keep_free(&m->keep); free(m->col); free(m->val); free(m->was); free(m->in); free(m->id); free(m->same); free(m->b.p);
}
static int dta_merge_table(DtaMerge *m, char *err, size_t errlen) {   /* the next rows of the table: 1, 0: none, < 0 */
    if (m->got) for (uint32_t k = 0; k < m->f->n; k++) w5v_free(&m->val[k]);
    m->got = 0; m->row += m->nval; m->nval = m->q = 0; const int rc = w5scan_next(m->sc, m->val, &m->nval, err, errlen); if (rc < 0) return dta_e(err);
    if (!rc) return 0;
    m->got = 1; return m->row + m->nval > w5set_rows(m->t) ? vu_fail(err, errlen, VU_E_CORRUPT, "the table gives more rows than it has") : 1;
}
static int dta_merge_file(DtaMerge *m, char *err, size_t errlen) {    /* the next rows of the file, with the types of the form */
    int rc = dta_next(m->v, &m->rd, err, errlen); if (rc <= 0) return rc;
    w5b_keep_free(&m->keep); memset(&m->keep, 0, sizeof m->keep); m->r = 0; rc = 1;
    for (uint32_t k = 0; k < m->f->n; k++) if (m->f->c[k].from >= 0) { const int bad = dta_in(&m->rd.c[m->f->c[k].from], &m->f->c[k], &m->in[k], &m->keep, err, errlen); if (bad) return bad; vu_val(&m->in[k], &m->was[k]); if (m->f->c[k].is.t == DT_JSON) m->was[k].json = 1; }
    return rc;
}
static int dta_kind_ok(DtaType t, uint32_t dtype, const W5Val *v) {   /* somebody may have changed the columns of the table itself */
    switch (t.t) {
    case DT_TEXT: return dtype == W5T_TEXT; case DT_JSON: return dtype == W5T_JSON; case DT_BYTES: return dtype == W5T_BYTES || dtype == W5T_BYTE; case DT_BOOL: return !v || (v->kind == W5V_NUMBERS && v->w == 1);
    case DT_INT: case DT_UINT: case DT_FLOAT: return !v || (v->kind == W5V_NUMBERS && v->w == (t.t == DT_FLOAT ? t.w : 8) && v->k == (t.t == DT_INT ? 'i' : t.t == DT_UINT ? 'u' : 'f'));
    case DT_TIME: return !v || (v->kind == W5V_DATETIME && v->unit == t.unit); case DT_DEC: return !v || (v->kind == W5V_DECIMAL && v->places == t.places);
    }
    return 0;
}
static int dta_merge(VcolData *v, const DtaForm *f, DtaEmit emit, void *who, char *err, size_t errlen) {
    DtaMerge m; W5ScanOpt o; int rc = VU_OK, file = 0, table = 0, checked = 0; memset(&m, 0, sizeof m); memset(&o, 0, sizeof o); m.v = v; m.f = f; dta_begin(v, &m.rd);
    m.col = (uint32_t *)edit_xcalloc((f->n + 1ull) * 4); m.val = (W5Val *)edit_xcalloc((f->n + 1ull) * sizeof *m.val); m.was = (W5Val *)edit_xcalloc((f->n + 1ull) * sizeof *m.was); m.in = (W5In *)edit_xcalloc((f->n + 1ull) * sizeof *m.in); m.same = (uint8_t *)edit_xcalloc(f->n + 1ull);
    if (f->none) table = 2; else if (!(m.t = w5set_open(f->table, 2, err, errlen))) rc = dta_e(err);
    if (!rc && m.t && w5set_ncols(m.t) != f->n) rc = vu_fail(err, errlen, VU_E_SCHEMA, "the table has other columns than the file. Columns are changed with 'column'");
    for (uint32_t k = 0; k < f->n && !rc && m.t; k++) { const int64_t c = w5set_find_name(m.t, (const uint8_t *)f->c[k].name, (uint32_t)strlen(f->c[k].name)); if (c < 0 || !dta_kind_ok(f->c[k].is, w5set_dtype(m.t, (uint32_t)c), NULL)) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%.200s' is gone from the table, or has another type", f->c[k].name); else m.col[k] = (uint32_t)c; }
    o.cols = m.col; o.nc = f->n; o.batch_rows = DTA_ROWS; o.batch_bytes = DTA_BYTES; if (!rc && m.t && !(m.sc = w5scan_open_opt(m.t, &o, err, errlen))) rc = dta_e(err);
    if (!rc && m.t && w5set_rows(m.t) && !(m.id = ids_all(m.t, NULL, err, errlen))) rc = dta_e(err);      /* all at once, 8 bytes a row: every call goes through the whole table */
    int64_t last = -1;
    while (!rc) {
        if (!file && (rc = dta_merge_file(&m, err, errlen)) < 0) break;
        if (!file) { file = rc > 0 ? 1 : 2; rc = 0; }                 /* 2: the end */
        if (!table && (rc = dta_merge_table(&m, err, errlen)) < 0) break;
        if (!table) { table = rc > 0 ? 1 : 2; rc = 0; if (table == 1 && !checked) { checked = 1; for (uint32_t k = 0; k < f->n && !rc; k++) if (!dta_kind_ok(f->c[k].is, w5set_dtype(m.t, m.col[k]), &m.val[k])) rc = vu_fail(err, errlen, VU_E_SCHEMA, "column '%.200s' has another type in the table now", f->c[k].name); if (rc) break; } }
        if (file == 2 && table == 2) break;
        const int64_t is = table == 1 ? dta_origin(f, m.id[m.row + m.q]) : -1, at = file == 1 ? (int64_t)(m.rd.first + m.r) : INT64_MAX;
        if (table == 1 && is < 0) { memset(m.same, 0, f->n); m.all = 0; if ((rc = emit(&m, 'n', who, err, errlen))) break; m.out++; if (++m.q == m.nval) table = 0; continue; }
        if (table == 1 && (is <= last || is < at)) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the rows of the table stand in another order than in the file"); break; }
        if (table == 1 && is == at) {
            m.all = 1; for (uint32_t k = 0; k < f->n; k++) { m.same[k] = f->c[k].from >= 0 ? (uint8_t)dta_same(&m.was[k], m.r, &m.val[k], m.q) : (uint8_t)dta_isnull(&m.val[k], m.q); m.all &= m.same[k]; }
            last = is; if ((rc = emit(&m, 'k', who, err, errlen))) break;
            m.out++; if (++m.q == m.nval) table = 0;
        } else if (file == 2) { rc = vu_fail(err, errlen, VU_E_CORRUPT, "the table has a row that is not in the file"); break; }
        else if ((rc = emit(&m, 'd', who, err, errlen))) break;
        if (++m.r == m.rd.n_rows) file = 0;
    }
    dta_merge_end(&m); return rc;
}

/* ================================================================ the table once more, with other types or columns */

typedef struct { DtaForm *f; const int64_t *old; DtaCells *c; const DtaCells **pc; W5StreamWriter *w; uint64_t rows, wrote; } DtaAnew;
static int dta_anew_out(DtaAnew *a, char *err, size_t errlen) { const int rc = dta_push(&a->w, a->f, a->pc, err, errlen); for (uint32_t k = 0; k < a->f->n; k++) dta_empty(&a->c[k]); a->wrote += a->rows; a->rows = 0; return rc; }
static int dta_anew_row(DtaMerge *m, int what, void *who, char *err, size_t errlen) {
    DtaAnew *a = (DtaAnew *)who; uint64_t bytes = 0; if (what == 'd') return VU_OK;
    for (uint32_t k = 0; k < a->f->n; k++) {
        const int64_t j = a->old[k]; DtaCells *c = &a->c[k]; if (j < 0) { dta_put(c, 0, NULL, 0, 0, 0); continue; }
        const DtaCol *q = &m->f->c[j];
        if (what == 'k' && m->same[j] && q->from >= 0) { const DtaCells *s = &m->rd.c[q->from]; uint64_t n; const uint8_t *p = dta_get(s, m->r, &n); dta_put(c, s->k[m->r], p, n, 0, 0); }      /* as the file has it: 1.50 stays 1.50 when the column becomes text */
        else { const int kind = dta_cell(&m->val[j], m->q, q->is, &m->b); dta_put(c, kind, m->b.p, m->b.n, 0, 0); }
        bytes += c->b.n;
    }
    if (what == 'k') dta_run(a->f, a->wrote + a->rows, m->rd.first + m->r);
    return ++a->rows == DTA_ROWS || bytes > DTA_BYTES ? dta_anew_out(a, err, errlen) : VU_OK;
}
static int dta_anew(VcolData *v, DtaForm *next, const int64_t *old, char *err, size_t errlen) {      /* old[k]: the column of the form that is there now, -1: a new one */
    DtaAnew a; memset(&a, 0, sizeof a); a.f = next; a.old = old; a.c = (DtaCells *)edit_xcalloc((next->n + 1ull) * sizeof *a.c); a.pc = (const DtaCells **)edit_xmalloc((next->n + 1ull) * sizeof *a.pc); for (uint32_t k = 0; k < next->n; k++) a.pc[k] = &a.c[k];
    int rc = dta_merge(v, v->now, dta_anew_row, &a, err, errlen); if (!rc && a.rows) rc = dta_anew_out(&a, err, errlen);
    next->none = !a.wrote;
    rc = dta_done(a.w, rc, err, errlen); for (uint32_t k = 0; k < next->n; k++) dta_drop(&a.c[k]);
    free(a.c); free(a.pc); return rc;
}
static int dta_flush(DtaOut *o, uint64_t most, char *err, size_t errlen) { if (o->b.n <= most) return VU_OK; if (wall(o->fd, o->b.p, o->b.n, o->at)) return vu_fail(err, errlen, vu_classify(errno, NULL), "the new file cannot be written: %s", strerror(errno)); o->at += o->b.n; o->b.n = 0; return VU_OK; }
