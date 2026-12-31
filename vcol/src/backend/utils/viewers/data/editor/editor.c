/* editor.c: changes of the table, undo, and the way back into the file. Part of vcol.c, through ../data.c */

/* ================================================================ steps */

static void dta_forget(VcolData *v, uint32_t from) { for (uint32_t k = from; k < v->nstep; k++) dta_form_free(v->step[k].form, 1); v->nstep = from; if (v->done > from) v->done = from; if (v->saved > (int64_t)from) v->saved = -1; }
static void dta_step(VcolData *v, int with, uint64_t version, DtaForm *form) {
    dta_forget(v, v->done); if (v->nstep == v->cstep) { v->cstep = v->cstep ? 2 * v->cstep : 16; v->step = (DtaStep *)edit_xrealloc(v->step, v->cstep * sizeof *v->step); }
    v->step[v->nstep++] = (DtaStep){with, version, form}; v->done = v->nstep;
}
static int dta_version(const DtaForm *f, uint64_t *last, char *err, size_t errlen) { W5VersionInfo *a = NULL; uint32_t n = 0; *last = 0; if (f->none) return VU_OK; if (w5_versions(f->table, &a, &n, err, errlen)) return dta_e(err); for (uint32_t k = 0; k < n; k++) if (a[k].version > *last) *last = a[k].version; w5_versions_free(a, n); return VU_OK; }
/* nobody else may change the table. Who took its permissions away and did it all the same: what was done before cannot be taken back any more, and there is something to save */
static int dta_sync(VcolData *v, char *err, size_t errlen) { uint64_t now; const int rc = dta_version(v->now, &now, err, errlen); if (!rc && now != v->kept) { dta_forget(v, 0); v->saved = -1; v->kept = now; } return rc; }
static int dta_turn(VcolData *v, DtaStep *s, char *err, size_t errlen) {      /* the state before a step for the one behind it, or back */
    if (s->form) { DtaForm *f = v->now; v->now = s->form; s->form = f; return dta_version(v->now, &v->kept, err, errlen); }
    uint64_t made = 0; W5Write w; dta_how(&w); w.versioned = 1; w.version_made = &made; perm_pass++; const int bad = w5_restore(v->now->table, s->version, NULL, &w, err, errlen); perm_pass--; if (bad) return dta_e(err);
    if (made) s->version = made;
    return dta_version(v->now, &v->kept, err, errlen);
}
static int dta_undo(VcolData *v, char *err, size_t errlen) { int more = 1, rc = VU_OK; while (more && v->done && !rc) { DtaStep *s = &v->step[v->done - 1]; more = s->with; if (!(rc = dta_turn(v, s, err, errlen))) v->done--; } return rc; }
static int dta_redo(VcolData *v, char *err, size_t errlen) { int rc = VU_OK; do { if (!(rc = dta_turn(v, &v->step[v->done], err, errlen))) v->done++; } while (!rc && v->done < v->nstep && v->step[v->done].with); return rc; }

/* ================================================================ may the file have it? */

static int dta_allow(const VcolData *v, const DtaForm *f, uint32_t k, uint64_t row, const W5Val *val, uint64_t q, char *err, size_t errlen) {      /* row: where the row will be, from 0 */
    if (v->format == DTA_JSON) return VU_OK;
    if (v->format == DTA_CSV) { uint64_t n; const uint8_t *p; if (val->kind != W5V_BYTES || dta_isnull(val, q)) return VU_OK; p = dta_bytes(val, q, &n); return n && memchr(p, 0, (size_t)n) ? vu_fail(err, errlen, VU_E_DATA, "a CSV file cannot hold a character with the number 0") : VU_OK; }
    WJBuf a = {NULL, 0, 0}, b = {NULL, 0, 0}; int rc;
    if (v->format == DTA_PARQUET) { const DtpCol *c = &v->pq->c[k]; rc = dta_isnull(val, q) ? c->need ? vu_fail(err, errlen, VU_E_DATA, "this column cannot be empty") : VU_OK : c->phys == DTP_BOOL ? VU_OK : dtp_put(c, val, q, &a, err, errlen); }
    else { const uint64_t at = v->base + (v->header ? 1 : 0) + row; rc = at >= XL_ROWS ? vu_fail(err, errlen, VU_E_LIMIT, "a sheet of Excel has at most %d rows", XL_ROWS) : dtx_may(v, at, v->at[f->c[k].from], err, errlen); if (!rc && (rc = dtx_value(v, &f->c[k], val, q, &a, &b, err, errlen)) > 0) rc = VU_OK; }
    free(a.p); free(b.p); return rc;
}
typedef struct { uint64_t cells, added, removed; uint32_t wrong; WJBuf o; } DtaCheck;
static void dta_wrong(DtaCheck *s, uint64_t row, const char *column, const char *why) { if (s->wrong++ >= 100) return; vu_f(&s->o, "%s{\"row\":%llu,\"column\":", s->wrong > 1 ? "," : "", VU_U(row)); if (column) (void)wj_quote((const uint8_t *)column, strlen(column), 0, &s->o); else vu_s(&s->o, "null"); vu_s(&s->o, ",\"why\":"); vu_q(&s->o, why); vu_s(&s->o, "}"); }
static int dta_check_row(DtaMerge *m, int what, void *who, char *err, size_t errlen) {
    DtaCheck *s = (DtaCheck *)who; const VcolData *v = m->v; char why[300]; (void)err; (void)errlen;
    if (what == 'd') { s->removed++; if (v->format == DTA_EXCEL && dtx_formulas_in(v, v->base + (v->header ? 1 : 0) + m->rd.first + m->r)) dta_wrong(s, m->out, NULL, "a removed row has formulas in it"); return VU_OK; }
    s->added += what == 'n'; if (what == 'k' && v->format == DTA_EXCEL && m->out != m->rd.first + m->r && s->wrong < 100) dta_wrong(s, m->out, NULL, "in an Excel file rows can only be added and removed at the end");
    for (uint32_t k = 0; k < m->f->n && !(what == 'k' && m->all); k++) if (!m->same[k]) { s->cells += what == 'k'; if (dta_allow(v, m->f, k, m->out, &m->val[k], m->q, why, sizeof why)) dta_wrong(s, m->out, m->f->c[k].name, why); }
    return VU_OK;
}
static int dta_check(VcolData *v, WJBuf *o, char *err, size_t errlen) {
    DtaCheck s; memset(&s, 0, sizeof s); const int rc = dta_merge(v, v->now, dta_check_row, &s, err, errlen);
    if (!rc) { vu_f(o, "{\"cells\":%llu,\"added\":%llu,\"removed\":%llu,\"wrong\":[", VU_U(s.cells), VU_U(s.added), VU_U(s.removed)); if (s.o.n) wjb_put(o, s.o.p, s.o.n); vu_s(o, "]}"); }
    free(s.o.p); return rc;
}

/* ================================================================ changing */

typedef struct { uint64_t row, seq, at, n; uint32_t col; int k; } DtaChange;      /* rows behind those of the table are new ones */
typedef struct { DtaChange *c; uint64_t n, cap; WJBuf b; int typed, pick; uint64_t wrong; } DtaChanges;      /* pick: what the file cannot have is left out and counted, not refused */
static int dta_find(const DtaForm *f, const uint8_t *p, uint64_t n, uint32_t *near) { for (uint32_t z = 0; z < f->n; z++) { const uint32_t k = (*near + z) % f->n; if (strlen(f->c[k].name) == n && !memcmp(f->c[k].name, p, (size_t)n)) { *near = k + 1; return (int)k; } } return -1; }
static int dta_typed(DtaType t, const uint8_t *p, uint64_t n) {       /* "typed": what a person wrote into a cell of a JSON file, read by the type of its column */
    DtaValue x; if (t.t == DT_BOOL) return (n == 4 && !memcmp(p, "true", 4)) || (n == 5 && !memcmp(p, "false", 5)) ? 'b' : 's';
    if ((t.t != DT_INT && t.t != DT_UINT && t.t != DT_FLOAT) || !dta_fit(t, 'n', p, n, &x)) return 's';
    WJDoc d; wj_init(&d); const int64_t at = wj_parse(&d, p, n); const int ok = at >= 0 && d.node[at].t != WJ_STR && d.node[at].t != WJ_ARR && d.node[at].t != WJ_OBJ && d.node[at].t != WJ_TRUE && d.node[at].t != WJ_FALSE && d.node[at].t != WJ_NULL; wj_free(&d); return ok ? 'n' : 's';
}
static int dta_given(const VcolData *v, DtaChanges *s, const WJDoc *d, uint64_t x, uint64_t row, uint32_t col, char *err, size_t errlen) {      /* a value of the call */
    const WJNode *w = &d->node[x]; const int json = v->format == DTA_JSON; const uint64_t at = s->b.n; int k = 0;
    if (w->t == WJ_STR) { const uint8_t *p = d->text + w->v.s.a; const uint64_t n = w->v.s.b; if (v->now->c[col].is.t == DT_BYTES) { if (cv_unb64(p, n, &s->b)) return vu_fail(err, errlen, VU_E_DATA, "column '%.200s' holds bytes, which are given in base64", v->now->c[col].name); k = 'x'; } else { if (n && !wj_utf8(p, n)) return vu_fail(err, errlen, VU_E_DATA, "a value is no text in UTF-8"); wjb_put(&s->b, p, n); k = json || !n ? 's' : 'u'; if (json && s->typed) k = dta_typed(v->now->c[col].is, p, n); } }
    else if (w->t != WJ_NULL) {
        if (!json && (w->t == WJ_ARR || w->t == WJ_OBJ)) return vu_fail(err, errlen, VU_E_DATA, "a cell of this file cannot hold a list or an object");
        if (wj_dump(d, x, 0, &s->b)) return vu_fail(err, errlen, VU_E_DATA, "a value is no text in UTF-8");
        k = w->t == WJ_TRUE || w->t == WJ_FALSE ? 'b' : w->t == WJ_ARR || w->t == WJ_OBJ ? 'j' : 'n';
    }
    if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 64; s->c = (DtaChange *)edit_xrealloc(s->c, (size_t)s->cap * sizeof *s->c); }
    s->c[s->n] = (DtaChange){row, s->n, at, s->b.n - at, col, k}; s->n++; return VU_OK;
}
static int dta_change_order(const void *a, const void *b) { const DtaChange *x = (const DtaChange *)a, *y = (const DtaChange *)b; if (x->col != y->col) return x->col < y->col ? -1 : 1; if (x->row != y->row) return x->row < y->row ? -1 : 1; return x->seq < y->seq ? -1 : x->seq > y->seq; }
static int dta_number_order(const void *a, const void *b) { const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static int dta_fits(const VcolData *v, DtaType t, int k, const uint8_t *p, uint64_t n) { DtaValue x; return dta_null(k) || (dta_fit(t, k, p, n, &x) && !(v->format == DTA_JSON && t.t == DT_TEXT && k != 's')); }
static DtaType dta_wider(const VcolData *v, DtaType t, int k, const uint8_t *p, uint64_t n) {      /* a type for the values of t and this one */
    DtaType o = {DT_FLOAT, 8, 0, 0}; if (dta_fits(v, t, k, p, n)) return t;
    if ((t.t == DT_INT || t.t == DT_FLOAT) && dta_fits(v, o, k, p, n)) return o;
    if (t.t == DT_TIME && (k == 'u' || k == 'd') && dta_unit(p, n) >= 0) { t.unit = (uint8_t)dta_unit(p, n); return t; }
    o = (DtaType){v->format == DTA_JSON ? DT_JSON : DT_TEXT, 0, 0, 0}; return o;
}
/* the table with other types; as: per column. The table before is kept for undo */
static int dta_retype(VcolData *v, const DtaType *as, int with, char *err, size_t errlen) {
    const DtaForm *f = v->now; DtaForm *g = dta_form_new(v, ++v->made, f->n); int64_t *old = (int64_t *)edit_xmalloc((f->n + 1ull) * 8);
    for (uint32_t k = 0; k < f->n; k++) { g->c[k] = f->c[k]; g->c[k].name = vu_dup(f->c[k].name, strlen(f->c[k].name)); if (memcmp(&g->c[k].is, &as[k], sizeof as[k])) { g->c[k].loose = as[k].t == DT_TEXT; g->c[k].is = as[k]; } old[k] = k; }
    const int rc = dta_anew(v, g, old, err, errlen); free(old); if (rc) { dta_form_free(g, 1); return rc; }
    dta_step(v, with, 0, v->now); v->now = g; return dta_version(g, &v->kept, err, errlen);
}
static int dta_write_done(VcolData *v, int bad, int *with, uint64_t made, char *err, size_t errlen) {      /* behind each change of the table */
    if (bad) return dta_e(err);
    if (made) { dta_step(v, *with, made, NULL); *with = 1; } else { dta_forget(v, 0); v->saved = -1; }      /* no version of it: nothing before it can be taken back */
    return dta_version(v->now, &v->kept, err, errlen);
}
static int dta_table_rows(const VcolData *v, uint64_t *n, char *err, size_t errlen) { *n = 0; if (v->now->none) return VU_OK; W5Many *t = w5set_open(v->now->table, 2, err, errlen); if (!t) return dta_e(err); *n = w5set_rows(t); w5set_close(t); return VU_OK; }
/* the table without its rows, or with the first ones (c, n of them): a form of its own, as a plain file of Vcol has at least one row */
static int dta_bare(VcolData *v, DtaCells *c, uint64_t n, int with, char *err, size_t errlen) {
    const DtaForm *f = v->now; DtaForm *g = dta_form_new(v, ++v->made, f->n); int rc = VU_OK; for (uint32_t k = 0; k < f->n; k++) { g->c[k] = f->c[k]; g->c[k].name = vu_dup(f->c[k].name, strlen(f->c[k].name)); }
    if (n) { W5StreamWriter *w = NULL; const DtaCells **pc = (const DtaCells **)edit_xmalloc((f->n + 1ull) * sizeof *pc); for (uint32_t k = 0; k < f->n; k++) pc[k] = &c[k]; rc = dta_push(&w, g, pc, err, errlen); rc = dta_done(w, rc, err, errlen); free(pc); }
    if (rc) { dta_form_free(g, 1); return rc; }
    g->none = !n; dta_step(v, with, 0, v->now); v->now = g; return dta_version(g, &v->kept, err, errlen);
}
static int dta_apply(VcolData *v, DtaChanges *s, uint64_t rows, uint64_t adds, const uint64_t *gone, uint64_t ngone, int *with, char *err, size_t errlen) {
    uint64_t m = 0; int rc = VU_OK, wide = 0; if (s->n) qsort(s->c, (size_t)s->n, sizeof *s->c, dta_change_order);
    for (uint64_t k = 0; k < s->n; k++) if (k + 1 == s->n || s->c[k].col != s->c[k + 1].col || s->c[k].row != s->c[k + 1].row) s->c[m++] = s->c[k];      /* the last one for a cell counts */
    s->n = m; const uint32_t nc = v->now->n; DtaType *as = (DtaType *)edit_xmalloc((nc + 1ull) * sizeof *as); for (uint32_t k = 0; k < nc; k++) as[k] = v->now->c[k].is;
#define DTA_AT(c_) (s->b.p ? s->b.p + (c_)->at : (const uint8_t *)"")
    for (uint64_t k = 0; k < m; k++) { const DtaChange *c = &s->c[k]; if (!dta_fits(v, as[c->col], c->k, DTA_AT(c), c->n)) { as[c->col] = dta_wider(v, as[c->col], c->k, DTA_AT(c), c->n); wide = 1; if (v->format == DTA_PARQUET) { rc = vu_fail(err, errlen, VU_E_DATA, "'%.*s' does not fit into column '%.200s' of the type %s", (int)(c->n > 60 ? 60 : c->n), (const char *)DTA_AT(c), v->now->c[c->col].name, dta_name(v->now->c[c->col].is)); break; } } }
    for (uint64_t k = 0; k < m && wide && !rc; k++) { const DtaChange *c = &s->c[k]; if (!dta_fits(v, as[c->col], c->k, DTA_AT(c), c->n)) as[c->col] = (DtaType){v->format == DTA_JSON ? DT_JSON : DT_TEXT, 0, 0, 0}; }      /* values that only a text can hold together */
    if (!rc && wide && (rc = dta_retype(v, as, *with, err, errlen)) == VU_E_DATA) {      /* whole numbers that are too long for a number with a point */
        for (uint32_t k = 0; k < nc; k++) if (memcmp(&as[k], &v->now->c[k].is, sizeof as[k])) as[k] = (DtaType){v->format == DTA_JSON ? DT_JSON : DT_TEXT, 0, 0, 0};
        rc = dta_retype(v, as, *with, err, errlen);
    }
    if (!rc && wide) *with = 1;
    free(as); const DtaForm *f = v->now; W5Write w; uint64_t made = 0; dta_how(&w); w.versioned = 1; w.version_made = &made; int bad;
    DtaCells *more = (DtaCells *)edit_xcalloc((nc + 1ull) * sizeof *more); W5Val val;
    /* first all of it is checked, then the table is changed */
    for (int go = 0; go < 2 && !rc; go++) for (uint64_t k = 0; k < m && !rc;) {
        if (go && !k && s->wrong) { uint64_t left = 0; for (uint64_t z = 0; z < m; z++) if (s->c[z].row != UINT64_MAX) s->c[left++] = s->c[z]; s->n = m = left; if (!m) break; }
        const uint32_t col = s->c[k].col; DtaCells c; W5In in; W5Keep keep = {NULL, 0, 0}; uint64_t e = k, *at; memset(&c, 0, sizeof c); while (e < m && s->c[e].col == col) e++;
        at = (uint64_t *)edit_xmalloc((size_t)(e - k) * 8 + 8); uint64_t n = 0;
        for (uint64_t z = k; z < e; z++) if (!go || s->c[z].row < rows) { at[n++] = s->c[z].row; dta_put(&c, s->c[z].k, DTA_AT(&s->c[z]), s->c[z].n, 0, 0); }
        if (n && !(rc = dta_in(&c, &f->c[col], &in, &keep, err, errlen))) {
            if (go) { made = 0; perm_pass++; bad = w5_update_rows(f->table, at, n, &in, 1, &w, err, errlen); perm_pass--; rc = dta_write_done(v, bad, with, made, err, errlen); }
            else { char why[300]; vu_val(&in, &val); if (f->c[col].is.t == DT_JSON) val.json = 1; for (uint64_t z = 0; z < n && !rc; z++) if ((rc = dta_allow(v, f, col, at[z] < rows ? at[z] : at[z] - ngone, &val, z, why, sizeof why))) { if (s->pick) { s->c[k + z].row = UINT64_MAX; s->wrong++; rc = VU_OK; } else rc = vu_fail(err, errlen, rc, "row %llu, column '%.200s': %s", VU_U(at[z]), f->c[col].name, why); } }
        }
        dta_drop(&c); w5b_keep_free(&keep); free(at); k = e;
    }
    if (!rc && adds) {
        W5In *in = (W5In *)edit_xcalloc((nc + 1ull) * sizeof *in); W5Keep keep = {NULL, 0, 0}; uint64_t z = 0; made = 0;
        for (uint32_t k = 0; k < nc && !rc; k++) {
            while (z < m && (s->c[z].col < k || (s->c[z].col == k && s->c[z].row < rows))) z++;
            for (uint64_t a = 0; a < adds; a++) if (z < m && s->c[z].col == k && s->c[z].row == rows + a) { dta_put(&more[k], s->c[z].k, DTA_AT(&s->c[z]), s->c[z].n, 0, 0); z++; } else dta_put(&more[k], 0, NULL, 0, 0, 0);
            rc = dta_in(&more[k], &f->c[k], &in[k], &keep, err, errlen); if (!rc && v->format == DTA_PARQUET && v->pq->c[k].need && more[k].n) for (uint64_t a = 0; a < adds && !rc; a++) if (dta_null(more[k].k[a])) rc = vu_fail(err, errlen, VU_E_DATA, "column '%.200s' cannot be empty in a new row", f->c[k].name);
        }
        if (!rc && f->none) { rc = dta_bare(v, more, adds, *with, err, errlen); if (!rc) *with = 1; }
        else if (!rc) { perm_pass++; bad = w5_append(f->table, in, nc, &w, NULL, err, errlen); perm_pass--; rc = dta_write_done(v, bad, with, made, err, errlen); }
        free(in); w5b_keep_free(&keep);
    }
    if (!rc && ngone && ngone == rows && !adds) rc = dta_bare(v, NULL, 0, *with, err, errlen);
    else if (!rc && ngone) { made = 0; perm_pass++; bad = w5_delete_rows(f->table, gone, ngone, &w, err, errlen); perm_pass--; rc = dta_write_done(v, bad, with, made, err, errlen); }
    for (uint32_t k = 0; k < nc; k++) dta_drop(&more[k]);
    free(more); return rc;
#undef DTA_AT
}
static int dta_change(VcolData *v, LpOpt *q) {
    char *err = q->err; const size_t errlen = q->errlen; const WJDoc *d = &q->d; DtaChanges s; uint64_t rows = 0, adds = 0, *gone = NULL, ngone = 0; uint32_t near = 0; memset(&s, 0, sizeof s); s.typed = lp_flag(q, "typed");
    const int64_t cells = ov_get(d, q->x, "cells"), add = ov_get(d, q->x, "add"), rem = ov_get(d, q->x, "remove"); int rc = dta_table_rows(v, &rows, err, errlen), with = 0; if (rc) return rc;
    for (int z = 0; z < 3; z++) { const int64_t x = z == 0 ? cells : z == 1 ? add : rem; if (x >= 0 && d->node[x].t != WJ_ARR) return lp_bad(q, z == 0 ? "cells" : z == 1 ? "add" : "remove", "a list"); }
    if (cells >= 0) { uint64_t x = (uint64_t)cells + 1; for (uint32_t k = 0; k < d->node[cells].n && !rc; k++, x = wj_next(d, x)) {
        if (d->node[x].t != WJ_OBJ) { rc = lp_bad(q, "cells", "a list of objects"); break; }
        const int64_t r = ov_get(d, (int64_t)x, "row"), c = ov_get(d, (int64_t)x, "column"), val = ov_get(d, (int64_t)x, "value"); if (r < 0 || c < 0 || val < 0 || d->node[r].t != WJ_INT || d->node[r].v.i < 0 || d->node[c].t != WJ_STR) { rc = vu_fail(err, errlen, VU_E_ARG, "a cell has a row, a column and a value"); break; }
        if ((uint64_t)d->node[r].v.i >= rows) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no row %lld", (long long)d->node[r].v.i); break; }
        const int col = dta_find(v->now, d->text + d->node[c].v.s.a, d->node[c].v.s.b, &near); rc = col < 0 ? vu_fail(err, errlen, VU_E_NOTFOUND, "there is no column '%.*s'", (int)(d->node[c].v.s.b > 200 ? 200 : d->node[c].v.s.b), (const char *)d->text + d->node[c].v.s.a) : dta_given(v, &s, d, (uint64_t)val, (uint64_t)d->node[r].v.i, (uint32_t)col, err, errlen);
    } }
    if (add >= 0 && !rc) { uint64_t x = (uint64_t)add + 1; for (uint32_t k = 0; k < d->node[add].n && !rc; k++, x = wj_next(d, x)) {
        if (d->node[x].t != WJ_OBJ) { rc = lp_bad(q, "add", "a list of objects"); break; }
        uint64_t at = x + 1; for (uint32_t j = 0; j < d->node[x].n && !rc; j += 2, at = wj_next(d, at + 1)) { const WJNode *w = &d->node[at]; const int col = dta_find(v->now, d->text + w->v.s.a, w->v.s.b, &near); rc = col < 0 ? vu_fail(err, errlen, VU_E_NOTFOUND, "there is no column '%.*s'", (int)(w->v.s.b > 200 ? 200 : w->v.s.b), (const char *)d->text + w->v.s.a) : dta_given(v, &s, d, at + 1, rows + adds, (uint32_t)col, err, errlen); }
        adds++;
    } }
    if (rem >= 0 && !rc) { gone = (uint64_t *)edit_xmalloc((d->node[rem].n + 1ull) * 8); uint64_t x = (uint64_t)rem + 1; for (uint32_t k = 0; k < d->node[rem].n && !rc; k++, x = wj_next(d, x)) { if (d->node[x].t != WJ_INT || d->node[x].v.i < 0 || (uint64_t)d->node[x].v.i >= rows) rc = lp_bad(q, "remove", "a list of rows that are there"); else gone[ngone++] = (uint64_t)d->node[x].v.i; } }
    if (ngone) { uint64_t m = 0; qsort(gone, (size_t)ngone, 8, dta_number_order); for (uint64_t k = 0; k < ngone; k++) if (!m || gone[m - 1] != gone[k]) gone[m++] = gone[k]; ngone = m; }
    if (!rc && ngone && v->format == DTA_EXCEL) {
        if (gone[0] != rows - ngone) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "in an Excel file rows can only be removed at the end: formulas and charts name cells by their place");
        for (uint64_t k = 0; k < ngone && !rc; k++) if (dtx_formulas_in(v, v->base + (v->header ? 1 : 0) + gone[k])) rc = vu_fail(err, errlen, VU_E_PERM, "row %llu has formulas and cannot be removed here", VU_U(gone[k]));
    }
    if (!rc && (s.n || adds || ngone)) { const uint32_t was = v->done; rc = dta_apply(v, &s, rows, adds, gone, ngone, &with, err, errlen); if (rc && v->done > was) { char no[300]; (void)dta_undo(v, no, sizeof no); dta_forget(v, v->done); } }      /* none of it */
    free(s.c); free(s.b.p); free(gone); return rc;
}
static int dta_column(VcolData *v, LpOpt *q) {
    char *err = q->err; const size_t errlen = q->errlen; const char *add = lp_text(q, "add"), *drop = lp_text(q, "drop"), *name = lp_text(q, "rename"), *to = lp_text(q, "to"), *want = add ? add : to; const DtaForm *f = v->now; uint32_t near = 0, n = 0; if (q->rc) return q->rc;
    if (v->format == DTA_EXCEL || v->format == DTA_PARQUET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, v->format == DTA_EXCEL ? "the columns of an Excel file are not changed here: formulas and charts name cells by their place" : "the columns of a Parquet file are not changed here: programs that read it expect them");
    if ((add != NULL) + (drop != NULL) + (name != NULL) != 1 || (name != NULL) != (to != NULL)) return vu_fail(err, errlen, VU_E_ARG, "one of add, drop, and rename with to");
    if (want && (!*want || strlen(want) > 1000 || !wj_utf8((const uint8_t *)want, strlen(want)))) return vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 1000 bytes in UTF-8");
    if (want && dta_find(f, (const uint8_t *)want, strlen(want), &near) >= 0) return vu_fail(err, errlen, VU_E_EXISTS, "there is a column '%.200s' already", want);
    if (name && v->format == DTA_CSV && !v->header) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the file has no row with names");
    const char *old = drop ? drop : name; const int at = old ? dta_find(f, (const uint8_t *)old, strlen(old), &near) : -1; if (old && at < 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no column '%.200s'", old);
    if (drop && f->n == 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a table keeps at least one column");
    if (add && f->n == DTA_COLS) return vu_fail(err, errlen, VU_E_LIMIT, "a table has at most %u columns here", DTA_COLS);
    DtaForm *g = dta_form_new(v, ++v->made, f->n + 1); int64_t *was = (int64_t *)edit_xmalloc((f->n + 2ull) * 8);
    for (uint32_t k = 0; k < f->n; k++) if (!drop || (int)k != at) { const char *t = name && (int)k == at ? to : f->c[k].name; g->c[n] = f->c[k]; g->c[n].name = vu_dup(t, strlen(t)); was[n++] = k; }
    if (add) { memset(&g->c[n], 0, sizeof g->c[n]); g->c[n].name = vu_dup(add, strlen(add)); g->c[n].from = -1; g->c[n].is.t = v->format == DTA_JSON ? DT_JSON : DT_TEXT; was[n++] = -1; }
    g->n = n; const int rc = dta_anew(v, g, was, err, errlen); free(was); if (rc) { dta_form_free(g, 1); return rc; }
    dta_step(v, 0, 0, v->now); v->now = g; return dta_version(g, &v->kept, err, errlen);
}

/* ================================================================ saving */

static int dta_write_csv(VcolData *v, DtaOut *o, char *err, size_t errlen) { DtcSave s; memset(&s, 0, sizeof s); s.o = *o; dtc_head(&s, v, v->now); const int rc = dta_merge(v, v->now, dtc_emit, &s, err, errlen); *o = s.o; return rc; }
static int dta_write_json(VcolData *v, DtaOut *o, char *err, size_t errlen) {
    DtjSave s; const DtaForm *f = v->now; memset(&s, 0, sizeof s); s.o = *o; s.form = (int64_t *)edit_xmalloc((v->ncol + 1ull) * 8); for (uint32_t k = 0; k < v->ncol; k++) s.form[k] = -1;
    for (uint32_t k = 0; k < f->n; k++) if (f->c[k].from >= 0) { s.form[f->c[k].from] = k; s.other |= strcmp(f->c[k].name, v->name[f->c[k].from]) != 0; }
    for (uint32_t k = 0; k < v->ncol; k++) s.other |= s.form[k] < 0;
    wjb_put(&s.o.b, v->map.p, v->start); const int rc = dta_merge(v, f, dtj_emit, &s, err, errlen);
    if (!rc) { if (!s.rows) vu_s(&s.o.b, v->eol); wjb_put(&s.o.b, v->map.p + v->tail, v->map.n - v->tail); }
    free(s.form); *o = s.o; return rc;
}
static int dta_reopen(VcolData *v, char *err, size_t errlen) {        /* the saved file is the one that is open now: its rows are those of the table, in that order */
    DtaForm *f = v->now; W5Many *t; uint64_t *id = NULL; int rc = VU_OK;
    if (v->format == DTA_CSV || v->format == DTA_JSON) {
        for (uint32_t k = 0; k < v->ncol; k++) free(v->name[k]);
        w5map_free(&v->names); w5map_init(&v->names); v->ncol = f->n; v->name = (char **)edit_xrealloc(v->name, (f->n + 1ull) * sizeof *v->name);
        for (uint32_t k = 0; k < f->n; k++) { int added = 0; v->name[k] = vu_dup(f->c[k].name, strlen(f->c[k].name)); (void)w5map_put(&v->names, f->c[k].name, strlen(f->c[k].name), &added); f->c[k].from = k; }
    }
    if (f->none) { v->rows = f->nrun = 0; return dta_source(v, 0, NULL, err, errlen); }
    if (!(t = w5set_open(f->table, 2, err, errlen))) return dta_e(err);
    v->rows = w5set_rows(t); f->nrun = 0; if (v->rows && !(id = ids_all(t, NULL, err, errlen))) rc = dta_e(err);
    for (uint64_t k = 0; k < v->rows && !rc; k++) dta_run(f, id[k], k);
    free(id); w5set_close(t); if (f->nrun) qsort(f->run, (size_t)f->nrun, sizeof *f->run, dta_idorder);
    return rc ? rc : dta_source(v, 0, NULL, err, errlen);
}
static int dta_write(void *who, int fd, char *err, size_t errlen) {   /* the new file. Then the old one is let go: Windows puts nothing in the place of a file that is mapped */
    VcolData *v = (VcolData *)who; DtaOut o; memset(&o, 0, sizeof o); o.fd = fd;
    int rc = v->format == DTA_CSV ? dta_write_csv(v, &o, err, errlen) : v->format == DTA_JSON ? dta_write_json(v, &o, err, errlen) : v->format == DTA_EXCEL ? dtx_save(v, &o, err, errlen) : dtp_save(v, v->now, &o, err, errlen);
    if (!rc) rc = dta_flush(&o, 0, err, errlen);
    free(o.b.p); if (!rc) dta_unsource(v);
    return rc;
}
static int dta_write_as(VcolData *v, LpOpt *q) {                      /* a file in another encoding: at most 1 GB, so once in UTF-8 and once as it was */
    char *err = q->err, *out = vu_path(v->dir, "out"); const size_t errlen = q->errlen; conv_Map m; WJBuf as = {NULL, 0, 0}; int rc; memset(&m, 0, sizeof m); (void)v9_unlink(out);
    const int fd = v9_open(out, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); if (fd < 0) { rc = VU_SYS(out); free(out); return rc; }
    rc = dta_write(v, fd, err, errlen); if (v9_close_fd(fd) && !rc) rc = VU_SYS(out);
    if (!rc && map(out, &m, err, errlen)) rc = dta_e(err);
    if (!rc) rc = m.n > DTA_RECODE ? vu_fail(err, errlen, VU_E_LIMIT, "a file in another encoding than UTF-8 has at most 1 GB") : hx_of_utf8(v->as, m.p, m.n, &as, err, errlen);
    if (m.p) conv_unmap(&m);
    if (!rc) rc = mde_put(&v->path, &v->file, &v->fresh, q, 0, as.p, as.n);
    free(as.p); if (!rc && v9_rename_replace(out, v->source)) { (void)v9_unlink(v->source); v->change = 0; }      /* it is saved; dta_reopen says the rest */
    (void)v9_unlink(out); free(out); return rc;
}
static int dta_save(VcolData *v, LpOpt *q) {
    char *err = q->err, why[300] = ""; const size_t errlen = q->errlen; if (q->rc) return q->rc;
    if (!v->change && !lp_get(q, q->x, "path")) return vu_fail(err, errlen, VU_E_PERM, "%s", v->why);
    const int recode = v->as && strcmp(v->as, "utf-8"); const MdeWhat w = {NULL, v->file.size, 0, dta_write, v}; int rc = recode ? dta_write_as(v, q) : mde_put_by(&v->path, &v->file, &v->fresh, q, &w);
    if (rc) { if (!v->mapped && !v->booked && dta_source(v, 0, NULL, why, sizeof why)) { v->change = 0; snprintf(v->why, sizeof v->why, "it has to be opened again"); } return rc; }      /* nothing was saved, and all is as before */
    int forms = 0; for (uint32_t k = 0; k < v->nstep; k++) forms |= v->step[k].form != NULL;
    if (forms) dta_forget(v, 0);                                      /* the tables before a change of types speak of the file as it was */
    v->saved = v->done; if (!recode) rc = dta_take(v, v->file.size, why, sizeof why);
    if (!rc) rc = dta_reopen(v, why, sizeof why);
    if (rc) { v->change = 0; snprintf(v->why, sizeof v->why, "it was saved, but it has to be opened again"); return vu_fail(err, errlen, rc, "%s: it was saved, but it has to be opened again: %s", v->path, why); }
    return VU_OK;
}
