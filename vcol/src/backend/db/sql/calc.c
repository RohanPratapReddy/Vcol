/* calc.c: expressions that belong to a table and not to a command: computed columns, and the tests of unique rules for some rows. db.c includes it behind sql/more.c.
 * They see one row, in the order of the schema of the table. Nothing in them may depend on time, on chance or on other rows. */

static int qz_free_of(const XE *e, const char **why) {               /* may it stand in a table? */
    static const char *const no[] = {"now", "current_timestamp", "current_date", "curdate", "clock_timestamp", "current_database", "current_user", "session_user", "uuid", "gen_random_uuid", "uuidv4", "uuidv7", "random", "version", "archive_read", "archive_text"};
    if (!e) return 1;
    if (e->op == XO_SLOT) { *why = "an aggregate"; return 0; }
    if (e->op == XO_CALL) { *why = "a subquery or a sequence"; return 0; }
    if (e->op == XO_PARAM) { *why = "a parameter"; return 0; }
    if (e->op == XO_FN && e->fn) for (size_t k = 0; k < sizeof no / sizeof *no; k++) if (!strcmp(e->fn->name, no[k])) { *why = "a function that gives something else each time"; return 0; }
    for (uint32_t k = 0; k < e->n; k++) if (!qz_free_of(e->a[k], why)) return 0;
    return 1;
}
/* names become places in cols; used (may be NULL) gets the columns */
static int qz_bind(XE *e, const VNames *cols, VNames *used, const char **bad) {
    if (!e) return 0;
    if (e->op == XO_COL && e->at == UINT32_MAX) {
        const QName *n = (const QName *)e->own; const char *c = sd_col(cols, n->col);
        *bad = n->col;
        if (n->tab) return -1;
        for (uint32_t k = 0; k < cols->n && e->at == UINT32_MAX; k++) if (!strcmp(cols->c[k], c)) e->at = k;
        if (e->at == UINT32_MAX) return -1;
        if (used) vn_add(used, cols->c[e->at]);
        return 0;
    }
    for (uint32_t k = 0; k < e->n; k++) if (qz_bind(e->a[k], cols, used, bad)) return -1;
    return 0;
}
static XE *qz_tree(const char *text, const VNames *cols, VNames *used, XMem *mem, char *err, size_t errlen) {
    Qp p; const char *why = "", *bad = "";
    memset(&p, 0, sizeof p);
    cv_mem(&p.in, text, strlen(text));
    p.q.in = &p.in; p.q.kind = SQ_VCOL; p.q.max = strlen(text) + 1; p.q.err = err; p.q.errlen = errlen; p.mem = mem;
    XE *e = qp_expr(&p);
    if (e && sq_next(&p.q) != SQ_END && !p.q.bad) { vu_fail(err, errlen, VU_E_ARG, "the expression goes on after its end, with '%.60s'", (const char *)p.q.s.p); e = NULL; }
    if (p.q.bad) e = NULL;
    free(p.q.s.p); cv_close(&p.in);
    if (e && !qz_free_of(e, &why)) { vu_fail(err, errlen, VU_E_UNSUPPORTED, "the expression of a table cannot have %s", why); e = NULL; }
    if (e && qz_bind(e, cols, used, &bad)) { vu_fail(err, errlen, VU_E_SCHEMA, "the expression names a column '%s' that the table does not have", bad); e = NULL; }
    return e;
}
static void qz_cols(const VuSchema *s, VNames *o) {                  /* all of them, in their order: vn_add would leave out a second one of the same name, which no table has */
    for (uint32_t k = 0; k < s->n; k++) vn_add(o, s->f[k].name);
}
static int qz_open(const VRules *r, const VuSchema *s, QCalc *o, XMem *mem, int strict, char *err, size_t errlen) {
    VNames cols = {0}; int rc = VU_OK;
    memset(o, 0, sizeof *o);
    if (!r->calc) return VU_OK;
    o->at = (uint32_t *)xm_get(mem, ((uint64_t)r->ncol + 1) * 4); o->e = (XE **)xm_get(mem, ((uint64_t)r->ncol + 1) * sizeof *o->e);
    if (!o->at || !o->e) return vu_fail(err, errlen, VU_E_LIMIT, "the command needs more memory than it may use");
    qz_cols(s, &cols);
    for (uint32_t k = 0; k < r->ncol && !rc; k++) {
        const VrCol *c = &r->col[k]; VNames used = {0}; char e[300] = "";
        if (!c->calc) continue;
        const int64_t at = vu_schema_find(s, c->name, strlen(c->name));
        if (at < 0) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "the rules name a column '%s' that the table does not have", c->name); break; }
        if (!(o->e[o->n] = qz_tree(c->calc, &cols, &used, mem, e, sizeof e))) rc = vu_fail(err, errlen, VU_E_DATA, "computed column '%s': %s", c->name, e);
        for (uint32_t q = 0; q < used.n && !rc && strict; q++) {
            if (!vn_has(&c->from, used.c[q])) rc = vu_fail(err, errlen, VU_E_DATA, "computed column '%s': 'from' has to name column '%s'", c->name, used.c[q]);
            for (uint32_t z = 0; z < r->ncol && !rc; z++) if (r->col[z].calc && !strcmp(r->col[z].name, used.c[q])) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "computed column '%s' cannot be made of '%s', which is computed as well", c->name, used.c[q]);
        }
        vnames_free(&used);
        o->at[o->n++] = (uint32_t)at;
    }
    vnames_free(&cols);
    return rc;
}
static int qz_ok(const VRules *r, const VuSchema *s, char *err, size_t errlen) {
    XMem m = {0}; QCalc c; const int rc = qz_open(r, s, &c, &m, 1, err, errlen);
    xm_free(&m);
    return rc ? (vt_code = rc) : rc;
}
/* a cell of a batch as commands see it */
static int qz_cell(XCtx *c, const VRules *r, const VuField *f, const W5In *in, uint64_t row, XVal *o) {
    WJBuf t = {0}; VCell v; int rc = 0;
    if (vc_cell(in, row, &t, &v)) rc = -1;
    else switch (v.t) {
    case VC_NULL: *o = xv_null(); break;
    case VC_BOOL: *o = xv_bool(v.i != 0); break;
    case VC_INT: *o = xv_int(v.i); break;
    case VC_UINT: *o = xv_dec((__int128)(uint64_t)v.i, 0); break;
    case VC_FLOAT: *o = xv_float(v.f); break;
    case VC_DEC: *o = xv_dec(v.i, v.sc); break;
    case VC_DATE: memset(o, 0, sizeof *o); o->t = XV_DATE; o->sc = (uint8_t)v.sc; o->v.i = v.i; break;
    case VC_TEXT: {
        uint8_t *p = (uint8_t *)xm_get(c->mem, v.n + 1);
        if (!p) { rc = x_no(c, VU_E_LIMIT, "the command needs more memory than it may use"); break; }
        if (v.n) memcpy(p, v.p, (size_t)v.n);
        *o = xv_bytes(strcmp(f->type, "json") ? XV_TEXT : XV_JSON, p, v.n);
        if (qd_wide(r, f, NULL, NULL)) { const XVal w = *o; rc = x_cast(c, &w, XV_DEC, 255, o); }
        break; }
    default: rc = x_no(c, VU_E_UNSUPPORTED, "column '%s' has the type %s: no other column can be computed from it", f->name, f->type);
    }
    free(t.p);
    if (rc && !c->code) return x_no(c, VU_E_UNSUPPORTED, "column '%s' of type %s cannot be read here", f->name, f->type);
    return rc;
}
/* one row, in the order of the schema: its computed columns */
static int qz_row(QRun *r, const QTab *t, const QCalc *k, XVal *row) {
    QFrame none = {NULL, NULL, NULL, NULL}; XCtx c = qx_ctx(r, &none, r->mem);
    c.col = row; c.ncol = t->c.n;
    for (uint32_t z = 0; z < k->n; z++) { XVal v; if (x_eval(&c, k->e[z], &v) || qw_fit(&c, &t->c.f[k->at[z]], &v, &row[k->at[z]])) return c.code; }
    return VU_OK;
}
/* the same for a row as a plan has it, whose columns are those of it */
static int qz_item(QRun *r, const QTab *t, const QCalc *k, const QItem *it, XVal *v) {
    XVal *row = (XVal *)qr_get(r, ((uint64_t)t->c.n + 1) * sizeof *row); int rc;
    if (!row) return QR_BIG();
    memset(row, 0, t->c.n * sizeof *row);
    for (uint32_t a = 0; a < it->w; a++) { const int64_t x = vu_schema_find(&t->c, it->col[a], strlen(it->col[a])); if (x >= 0) row[x] = v[a]; }
    if ((rc = qz_row(r, t, k, row))) return rc;
    for (uint32_t a = 0; a < it->w; a++) for (uint32_t z = 0; z < k->n; z++) if (!strcmp(it->col[a], t->c.f[k->at[z]].name)) v[a] = row[k->at[z]];
    return VU_OK;
}
/* a batch with a place for every column of the table: those that are computed are filled in. A place without a name: this column is not at hand, and what needs it is left out */
static int qz_fill(const VRules *r, const VuSchema *s, W5In *in, W5Keep *keep, char *err, size_t errlen) {
    XMem mem = {0}, each = {0}; QCalc k; uint64_t rows = 0; VNames cols = {0};
    int rc = qz_open(r, s, &k, &mem, 0, err, errlen);
    QTab t; memset(&t, 0, sizeof t); t.ru = (VRules *)(uintptr_t)r; t.c = *s;
    QRun run; memset(&run, 0, sizeof run); run.mem = &each; run.err = err; run.errlen = errlen;
    for (uint32_t q = 0; q < s->n; q++) if (in[q].name && !rows) rows = in[q].rows;
    qz_cols(s, &cols);
    for (uint32_t z = 0; z < k.n && !rc; z++) {
        const VrCol *c = NULL; int all = 1;
        for (uint32_t q = 0; q < r->ncol; q++) if (r->col[q].calc && !strcmp(r->col[q].name, s->f[k.at[z]].name)) c = &r->col[q];
        for (uint32_t q = 0; c && q < c->from.n; q++) { const int64_t x = vu_schema_find(s, c->from.c[q], strlen(c->from.c[q])); all &= x >= 0 && in[x].name; }
        if (!c || !all) continue;
        VuField own = s->f[k.at[z]]; { int n, p; if (qd_wide(r, &own, &n, &p)) { own.unit = n; own.places = p < 0 ? INT_MIN : -1 - p; } }      /* as qw_tab: more than 18 digits stand in a text */
        XVal *row = (XVal *)xm_get(&mem, ((uint64_t)s->n + 1) * sizeof *row), *out = (XVal *)xm_get(&mem, (rows + 1) * sizeof *out);
        if (!row || !out) { rc = vu_fail(err, errlen, VU_E_LIMIT, "too many rows at once for a computed column"); break; }
        memset(row, 0, s->n * sizeof *row);
        for (uint64_t q = 0; q < rows && !rc; q++) {
            QFrame none = {NULL, NULL, NULL, NULL}; XCtx x = qx_ctx(&run, &none, &each); XVal v;
            x.col = row; x.ncol = s->n;
            for (uint32_t a = 0; a < c->from.n && !rc; a++) { const int64_t y = vu_schema_find(s, c->from.c[a], strlen(c->from.c[a])); if (qz_cell(&x, r, &s->f[y], &in[y], q, &row[y])) rc = x.code; }
            if (!rc && (x_eval(&x, k.e[z], &v) || qw_fit(&x, &own, &v, &out[q]))) rc = x.code;
            if (!rc && out[q].t >= XV_TEXT && out[q].n) { uint8_t *p = (uint8_t *)xm_get(&mem, out[q].n); if (!p) rc = vu_fail(err, errlen, VU_E_LIMIT, "too much text at once for a computed column"); else { memcpy(p, out[q].v.p, (size_t)out[q].n); out[q].v.p = p; } }
            xm_clear(&each);
        }
        if (!rc) rc = qw_in(&run, &t, k.at[z], out, 1, rows, &in[k.at[z]], keep);
    }
    x_done(); xm_free(&each); xm_free(&mem); vnames_free(&cols);
    return rc ? (vt_code = rc) : rc;
}
/* what the reader of CREATE TABLE and ADD COLUMN leaves open: the columns each expression is made of */
static int qz_from(CvTab *t, const VNames *cols, char *err, size_t errlen) {
    for (uint32_t k = 0; k < t->n; k++) {
        XMem m = {0}; char e[300] = ""; int bad;
        if (!t->c[k].calc) continue;
        bad = !qz_tree(t->c[k].calc, cols, &t->c[k].from, &m, e, sizeof e);
        xm_free(&m);
        if (bad) return vu_fail(err, errlen, VU_E_ARG, "computed column '%s': %s", t->c[k].f.name, e);
        if (t->c[k].dflt.n || t->c[k].ident) return vu_fail(err, errlen, VU_E_ARG, "computed column '%s' has neither a default nor numbers of its own", t->c[k].f.name);
    }
    return VU_OK;
}
/* the test of a unique rule for some rows, on a row in the order of the schema. NULL with an empty err: the rule holds for all */
static XE *qz_only(QRun *r, const QTab *t, uint32_t k) {
    WJBuf j = {0}, q = {0}; VNames cols = {0}; XE *e = NULL;
    if (t->ru->uif[k] < 0) return NULL;
    wj_dump(&t->ru->d, (uint64_t)t->ru->uif[k], 0, &j); wjb_put(&j, "", 1);
    qz_cols(&t->c, &cols);
    if (!vdb_test_to_sql((const char *)j.p, VDB_POSTGRES, &q, r->err, r->errlen)) { wjb_put(&q, "", 1); e = qz_tree((const char *)q.p, &cols, NULL, r->mem, r->err, r->errlen); }
    vnames_free(&cols); free(j.p); free(q.p);
    return e;
}
