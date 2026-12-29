/* more.c: part of query.c, which includes it before qd_command: MERGE, changing commands in WITH, EXPLAIN, information_schema, prepared commands, cursors, settings, COPY,
 * sequences, materialized views, comments. */
#ifndef VCOL_DB_H
typedef int vdb_more_part_of_vcol_c;
#else

/* ================================================================ 1. what a handle keeps between commands */

typedef struct QHeld { char *name, *sql; VdbResult *res; int64_t at; struct QHeld *next; } QHeld;      /* sql: PREPARE; res: a cursor, at: the row it stands on, 0: before the first */
typedef struct { QHeld *held; uint32_t wait; char *seq; int64_t last; } QSession;      /* wait: ms for one command, 0: no limit. seq, last: the last number of nextval */
static QSession *qm_session(Vdb *d) { if (!d->session) d->session = edit_xcalloc(sizeof(QSession)); return (QSession *)d->session; }
static QHeld **qm_find(Vdb *d, const char *name, int cursor) { QHeld **h = &qm_session(d)->held; while (*h && ((*h)->res != NULL) != cursor) h = &(*h)->next; while (*h && (((*h)->res != NULL) != cursor || strcmp((*h)->name, name))) h = &(*h)->next; return h; }
static void qm_drop(QHeld **h) { QHeld *x = *h; *h = x->next; free(x->name); free(x->sql); vdb_result_free(x->res); free(x); }
static void qm_drop_all(Vdb *d, int cursor) { for (QHeld **h = &qm_session(d)->held; *h;) if (((*h)->res != NULL) == cursor) qm_drop(h); else h = &(*h)->next; }
static void qm_close(Vdb *d) { QSession *s = (QSession *)d->session; if (!s) return; while (s->held) qm_drop(&s->held); free(s->seq); free(s); d->session = NULL; }
static int qm_rest(Qp *p) { while (sq_next(&p->q) != SQ_END && !sq_is(&p->q, ";")) {} p->q.back = 1; return p->q.bad; }
static VdbResult *qm_result(void) { return (VdbResult *)edit_xcalloc(sizeof(VdbResult)); }
/* the writers' lock for a transaction that has only read so far */
static int qm_lock(Vdb *d, int nowait, char *err, size_t errlen) {
    if (d->now) return VU_OK;
    if (d->nchg || d->nsave || d->still || (d->temp && (d->temp->nchg || d->temp->live))) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a lock has to come first in a transaction, or begin it with BEGIN IMMEDIATE");
    const uint32_t was = d->o.wait_ms;
    int rc = vdb_rollback(d, NULL, err, errlen);
    if (rc) return rc;
    if (nowait) d->o.wait_ms = 1;
    rc = vdb_begin(d, 1, err, errlen);
    d->o.wait_ms = was;
    if (rc && !d->in) { char e[300]; vdb_begin(d, 0, e, sizeof e); }  /* the transaction goes on without the lock */
    return rc;
}
static int qm_cells(QRun *r, XE **e, uint32_t n, VdbCell **out) {     /* values of a command without tables, as parameters for another one */
    QScope sc; QPlan p; QSel q; memset(&sc, 0, sizeof sc); memset(&p, 0, sizeof p); memset(&q, 0, sizeof q); p.q = &q; sc.p = &p;
    VdbCell *c = (VdbCell *)qr_get(r, (n + 1ull) * sizeof *c); QFrame none = {NULL, NULL, NULL, NULL}; XCtx x = qx_ctx(r, &none, r->mem);
    if (!c) return QR_BIG();
    for (uint32_t k = 0; k < n; k++) {
        XVal v, t; int rc = qn_bind(r, e[k], &sc);
        if (rc) return rc;
        if (x_eval(&x, e[k], &v)) return x.code;
        c[k].type = v.t == XV_SPAN ? VDB_T_TEXT : v.t; c[k].i = v.v.i; if (v.t == XV_FLOAT) c[k].f = v.v.f;
        if (v.t > XV_FLOAT) { if (v.t == XV_BYTES) t = v; else if (x_text(&x, &v, &t)) return x.code; c[k].p = (const char *)t.v.p; c[k].n = t.n; }
    }
    *out = c;
    return VU_OK;
}

/* the levels and rights of a transaction. SERIALIZABLE holds the writers' lock from its begin: nobody changes what it reads */
static int qm_modes(Qp *p, int *now, int *still, int *only) {
    Sq *q = &p->q;
    for (;;) {
        if (sq_take(q, "isolation")) {
            if (qp_want(p, "level")) return -1;
            if (sq_take(q, "serializable")) *now = 1; else if (sq_take(q, "repeatable")) { *still = 1; if (qp_want(p, "read")) return -1; }
            else if (qp_want(p, "read") || (!sq_take(q, "committed") && qp_want(p, "uncommitted"))) return -1;
        } else if (sq_take(q, "read")) { if (sq_take(q, "only")) *only = 1; else if (qp_want(p, "write")) return -1; }
        else if (sq_take(q, "with")) { if (qp_want(p, "consistent") || qp_want(p, "snapshot")) return -1; }
        else return q->bad ? -1 : 0;
        sq_take(q, ",");
    }
}
static void qm_quote(const char *name, WJBuf *o) { const char *dot = strrchr(name, '.'); if (dot) { char *a = vu_dup(name, (size_t)(dot - name)); sq_out_name(VDB_POSTGRES, a, o); free(a); vu_s(o, "."); name = dot + 1; } sq_out_name(VDB_POSTGRES, name, o); }

/* ================================================================ 2. the tables of information_schema */

typedef struct { WJBuf b; WJDoc d; int64_t x; uint32_t n; uint64_t at; } QNames;      /* a list of objects with "name" */
static int qm_names(QRun *r, int dbs, QNames *o) { memset(o, 0, sizeof *o); wj_init(&o->d); int rc = dbs ? vdb_db_list(r->d, &o->b, r->err, r->errlen) : vdb_tables(r->d, &o->b, r->err, r->errlen); if (!rc && (o->x = wj_parse(&o->d, o->b.p, o->b.n)) >= 0) { o->n = o->d.node[o->x].n; o->at = (uint64_t)o->x + 1; } return rc; }
static char *qm_next(QRun *r, QNames *o, int64_t *rows) { (void)r; if (!o->n) return NULL; char *z = vj_dup(&o->d, ov_get(&o->d, (int64_t)o->at, "name")); if (rows) *rows = vj_int(&o->d, (int64_t)o->at, "rows", 0); o->at = wj_next(&o->d, o->at); o->n--; return z; }
static void qm_names_free(QNames *o) { wj_free(&o->d); free(o->b.p); }
static char *qm_comment(QRun *r, const char *tab, const char *col) {  /* free() */
    WJBuf b = {0}; WJDoc j; char e[300], *z = NULL; wj_init(&j);
    if (vdb_note_get(r->d, tab, &b, NULL, e, sizeof e) == 1) { int64_t x = wj_parse(&j, b.p, b.n), c = ov_get(&j, x, "comments"); if (c >= 0 && (x = ov_get(&j, c, col ? col : "")) >= 0) z = vj_dup(&j, x); }
    wj_free(&j); free(b.p);
    return z;
}
static XVal qm_give(QRun *r, char *z) { const XVal v = qs_text(r, z); free(z); return v; }
static void qm_cname(char out[400], const char *tab, const VNames *c, const char *end) { size_t n = (size_t)snprintf(out, 400, "%s", tab); for (uint32_t k = 0; c && k < c->n && n < 399; k++) n += (size_t)snprintf(out + n, 400 - n, "_%s", c->c[k]); if (n < 399) snprintf(out + n, 400 - n, "_%s", end); }
enum { QM_SCHEMATA, QM_TABLES, QM_COLUMNS, QM_VIEWS, QM_CONSTRAINTS, QM_KEYS };
static int qm_rules(QRun *r, const QTab *t, const char *db, int what, VdbResult *s) {      /* the keys, unique rules, foreign keys and checks of a table */
    const VRules *u = t->ru; char name[400]; XVal *x;
    for (uint32_t k = 0; k < u->nuniq + u->nfk + (what == QM_CONSTRAINTS ? u->nchk : 0); k++) {
        const int fk = k >= u->nuniq && k < u->nuniq + u->nfk, chk = k >= u->nuniq + u->nfk; const VrFk *f = fk ? &u->fk[k - u->nuniq] : NULL; const VNames *c = chk ? NULL : fk ? &f->col : &u->uniq[k]; VrTab *to = fk ? vr_find_no(t->b, f->table) : NULL;
        if (to && vr_head(r->d->was, to, r->err, r->errlen)) return VU_E_OTHER;
        if (chk) snprintf(name, sizeof name, "%s", u->chk_name[k - u->nuniq - u->nfk] ? u->chk_name[k - u->nuniq - u->nfk] : "check"); else if (!k && u->has_key) snprintf(name, sizeof name, "%.390s_pkey", t->name); else qm_cname(name, t->name, c, fk ? "fkey" : "key");
        if (what == QM_CONSTRAINTS) { if (!(x = qs_row(r, s))) return VU_E_LIMIT; x[0] = qs_text(r, db); x[1] = qs_text(r, t->name); x[2] = qs_text(r, name); x[3] = qs_text(r, chk ? "CHECK" : fk ? "FOREIGN KEY" : !k && u->has_key ? "PRIMARY KEY" : "UNIQUE"); continue; }
        for (uint32_t z = 0; z < c->n; z++) { if (!(x = qs_row(r, s))) return VU_E_LIMIT; x[0] = qs_text(r, name); x[1] = qs_text(r, db); x[2] = qs_text(r, t->name); x[3] = qs_text(r, c->c[z]); x[4] = xv_int(z + 1); x[5] = to && to->name ? qs_text(r, to->name) : xv_null(); x[6] = fk && z < f->to.n ? qs_text(r, f->to.c[z]) : xv_null(); }
    }
    return VU_OK;
}
static int qm_views(QRun *r, const char *db, int what, VdbResult *s) {
    WJBuf n = {0}; WJDoc j; uint64_t *kk = NULL, *vv = NULL; char e[300]; int rc = VU_OK; wj_init(&j);
    const int64_t v = vdb_note_get(r->d, NULL, &n, NULL, e, sizeof e) == 1 ? ov_get(&j, wj_parse(&j, n.p, n.n), "views") : -1;
    const uint32_t m = v >= 0 && j.node[v].t == WJ_OBJ ? wj_items(&j, (uint64_t)v, &kk, &vv) : 0;
    for (uint32_t k = 0; k < m && !rc; k++) { XVal *x = qs_row(r, s); if (!x) { rc = VU_E_LIMIT; break; } x[0] = qs_text(r, db); x[1] = qs_node(r, &j, (int64_t)kk[k]); x[2] = what == QM_VIEWS ? qs_node(r, &j, ov_get(&j, (int64_t)vv[k], "sql")) : qs_text(r, "VIEW"); }
    free(kk); free(vv); wj_free(&j); free(n.p);
    return rc;
}
static int qm_table(QRun *r, const QFrom *f, QItem *t) {
    static const struct { const char *name; uint32_t n; const char *col[11]; } w[] = {
        {"schemata", 2, {"schema_name", "tables"}}, {"tables", 5, {"table_schema", "table_name", "table_type", "rows", "comment"}},
        {"columns", 10, {"table_schema", "table_name", "column_name", "ordinal_position", "column_default", "is_nullable", "data_type", "numeric_scale", "is_identity", "comment"}},
        {"views", 3, {"table_schema", "table_name", "view_definition"}}, {"table_constraints", 4, {"table_schema", "table_name", "constraint_name", "constraint_type"}},
        {"key_column_usage", 7, {"constraint_name", "table_schema", "table_name", "column_name", "ordinal_position", "referenced_table_name", "referenced_column_name"}}};
    const char *name = f->name + strlen("information_schema."); int what = 0, rc; char *was = r->d->use; VdbResult s; QNames db;
    while (what < 6 && strcmp(name, w[what].name)) what++;
    if (what == 6) return QR_NO(VU_E_NOTFOUND, "information_schema has the tables schemata, tables, columns, views, table_constraints and key_column_usage, not '%.60s'", name);
    memset(&s, 0, sizeof s);
    if ((rc = qs_head(r, &s, w[what].n, w[what].col))) return rc;
    rc = qm_names(r, 1, &db);
    for (char *d; !rc && (d = qm_next(r, &db, NULL)); free(d)) {
        QNames tab; r->d->use = d; int64_t rows; XVal *x;
        if ((rc = qm_names(r, 0, &tab))) { qm_names_free(&tab); free(d); break; }
        if (what == QM_SCHEMATA) { if (!(x = qs_row(r, &s))) rc = VU_E_LIMIT; else { x[0] = qs_text(r, d); x[1] = xv_int(tab.n); } }
        WJBuf note = {0}; WJDoc nj; wj_init(&nj); int64_t mat = -1;     /* materialized views are tables with a note */
        if (what == QM_TABLES && vdb_note_get(r->d, NULL, &note, NULL, r->err, r->errlen) == 1) mat = ov_get(&nj, wj_parse(&nj, note.p, note.n), "materialized");
        r->err[0] = 0; vt_code = 0;
        if (what != QM_SCHEMATA && what != QM_VIEWS) for (char *n; !rc && (n = qm_next(r, &tab, &rows)); free(n)) {
            QTab q;
            if (what == QM_TABLES) { if (!(x = qs_row(r, &s))) rc = VU_E_LIMIT; else { x[0] = qs_text(r, d); x[1] = qs_text(r, n); x[2] = qs_text(r, mat >= 0 && ov_get(&nj, mat, n) >= 0 ? "MATERIALIZED VIEW" : "BASE TABLE"); x[3] = xv_int(rows); x[4] = qm_give(r, qm_comment(r, n, NULL)); } continue; }
            if (qw_tab(r, n, &q)) { r->err[0] = 0; continue; }        /* a table without columns yet */
            if (what >= QM_CONSTRAINTS) rc = qm_rules(r, &q, d, what, &s);
            else for (uint32_t k = 0; k < q.c.n && !rc; k++) {
                const VuField *c = &q.c.f[k]; int64_t nn = qw_rule(&q, c, "not_null"); int key = q.ru->has_key && vn_has(&q.ru->uniq[0], c->name); char *src = vj_dup(&q.ru->d, qw_rule(&q, c, "source"));
                if (!(x = qs_row(r, &s))) rc = VU_E_LIMIT;
                else { x[0] = qs_text(r, d); x[1] = qs_text(r, n); x[2] = qs_text(r, c->name); x[3] = xv_int(k + 1); x[4] = qs_node(r, &q.ru->d, qw_rule(&q, c, "default")); x[5] = qs_text(r, key || (nn >= 0 && q.ru->d.node[nn].t == WJ_TRUE) ? "NO" : "YES"); x[6] = qs_text(r, qd_type(c, src)); if (!strcmp(c->type, "decimal")) x[7] = xv_int(c->places); x[8] = qs_text(r, qw_rule(&q, c, "identity") >= 0 ? "YES" : "NO"); x[9] = qm_give(r, qm_comment(r, n, c->name)); }
                free(src);
            }
            vu_schema_free(&q.c);
        }
        if (!rc && (what == QM_TABLES || what == QM_VIEWS)) rc = qm_views(r, d, what, &s);
        qm_names_free(&tab); wj_free(&nj); free(note.p);
    }
    qm_names_free(&db); r->d->use = was;
    if (rc) return rc == VU_E_LIMIT ? QR_BIG() : rc;
    t->col = s.name; t->w = w[what].n; t->rows = s.rows; t->made = t->cached = 1;
    if (!(t->dec = (uint8_t *)qr_get(r, t->w + 1ull))) return QR_BIG();
    return f->ncols ? qn_cols(r, &t->col, &t->w, t->col, t->w, f->cols, f->ncols, name) : VU_OK;
}

/* ================================================================ 3. WITH before a changing command, and changing commands inside it */

static int qm_attach(Qp *p, QSel *q, const QWith *w, uint32_t n, int rec) {      /* these names come before those the command has itself */
    if (!n || !q) return 0;
    QWith *v = (QWith *)qp_get(p, (n + (uint64_t)q->nwith) * sizeof *v);
    if (!v) return -1;
    memcpy(v, w, n * sizeof *v); if (q->nwith) memcpy(v + n, q->with, q->nwith * sizeof *v);
    q->with = v; q->nwith += n; q->recursive |= rec;
    return 0;
}
static int qc_merge(QRun *r, const QCmd *q, VdbResult *s);
static int qm_change(QRun *r, const QCmd *c, VdbResult *s, int own) { return c->what == QC_INSERT ? qc_insert(r, c, s, own) : c->what == QC_MERGE ? qc_merge(r, c, s) : qc_rows(r, c, s); }
static int qm_with(QRun *r, Qp *p, QWith *w, uint32_t n) {            /* runs the changing ones in their order; what they return is what their names stand for */
    for (uint32_t k = 0; k < n; k++) {
        QCmd *c = w[k].cmd; VdbResult s; int rc;
        if (!c) continue;
        memset(&s, 0, sizeof s);
        if (qm_attach(p, c->q, w, k, 0)) return QR_BIG();
        if ((rc = qm_change(r, c, &s, 0))) return rc;
        c->nset = c->what == QC_DELETE ? (uint32_t)(s.changed > UINT32_MAX ? UINT32_MAX : s.changed) : c->nset;
        QSel *q = (QSel *)qr_get(r, sizeof *q); const uint64_t m = s.rows.n ? s.rows.n : 1; const uint32_t cols = s.ncol ? s.ncol : 1; XVal zero = xv_int(0);
        if (!q || !(q->rows = (XE ***)qr_get(r, m * sizeof *q->rows))) return QR_BIG();
        if (m > UINT32_MAX) return QR_NO(VU_E_LIMIT, "WITH '%s': too many rows", w[k].name);
        for (uint64_t y = 0; y < m; y++) {
            XE *e = (XE *)qr_get(r, cols * sizeof *e);
            if (!e || !(q->rows[y] = (XE **)qr_get(r, cols * sizeof **q->rows))) return QR_BIG();
            for (uint32_t z = 0; z < cols; z++) { e[z].op = XO_CONST; e[z].v = s.rows.n ? s.rows.v[y * s.rows.w + z] : xv_null(); q->rows[y][z] = &e[z]; }
        }
        q->nrows = (uint32_t)m; q->width = cols;
        if (!s.rows.n) { XE *l = (XE *)qr_get(r, sizeof *l); if (!l) return QR_BIG(); l->op = XO_CONST; l->v = zero; q->limit = l; }
        if (!w[k].ncols && s.ncol) { w[k].cols = s.name; w[k].ncols = s.ncol; }
        w[k].q = q;
    }
    return VU_OK;
}

/* ================================================================ 4. MERGE */

struct QWhen { int side, act; XE *cond, **val; const char **col; uint32_t ncol, at; uint64_t n, cap, *no; uint32_t *in; QRows v; };      /* side: 0 matched, 1 not matched by the table, 2 not matched by the source. act: 0 nothing, 1 update, 2 delete, 3 insert. at: its first result column: the condition, if it has one, then the values */
static int qp_merge(Qp *p, QCmd *c) {                                 /* MERGE was read */
    Sq *q = &p->q; QSel *s = c->q = (QSel *)qp_get(p, sizeof *s); int full = 0; uint32_t outs = 0;
    c->what = QC_MERGE;
    sq_take(q, "into");
    if (!s || !(s->from = (QFrom *)qp_get(p, 2 * sizeof *s->from)) || !(s->from[1].name = c->tab = qp_tab(p))) return -1;
    s->from[1].as = qp_alias(p); s->nfrom = 2;
    if (p->q.bad || qp_want(p, "using") || qp_table(p, &s->from[0]) || qp_want(p, "on") || !(s->from[1].on = qp_expr(p))) return -1;
    while (sq_take(q, "when")) {
        QWhen *w;
        if (qp_more(p, &c->when, c->nwhen, sizeof *c->when)) return -1;
        w = &c->when[c->nwhen++]; memset(w, 0, sizeof *w);
        if (sq_take(q, "not")) { w->side = 1; if (qp_want(p, "matched")) return -1; if (sq_take(q, "by") && !sq_take(q, "target")) { if (qp_want(p, "source")) return -1; w->side = 2; full = 1; } } else if (qp_want(p, "matched")) return -1;
        if (sq_take(q, "and") && !(w->cond = qp_expr(p))) return -1;
        if (qp_want(p, "then")) return -1;
        if (sq_take(q, "do")) { if (qp_want(p, "nothing")) return -1; }
        else if (w->side != 1 && sq_take(q, "update")) { w->act = 1; if (qp_want(p, "set") || qp_set(p, &w->col, &w->val, &w->ncol)) return -1; }
        else if (w->side != 1 && sq_take(q, "delete")) w->act = 2;
        else if (w->side == 1 && !qp_want(p, "insert")) {
            uint32_t n = 0; w->act = 3;
            if (qp_look(p, "(") && qp_names(p, &w->col, &w->ncol)) return -1;
            if (qp_want(p, "values") || qp_want(p, "(")) return -1;
            do { if (qp_more(p, &w->val, n, sizeof *w->val) || !(w->val[n] = qp_or_default(p))) return -1; n++; } while (sq_take(q, ","));
            if (qp_want(p, ")")) return -1;
            if (w->ncol && w->ncol != n) return QP_NO("%u values for %u columns", n, w->ncol);
            w->cap = w->ncol; w->ncol = n;                            /* cap: how many columns were named */
        } else return QP_NO("WHEN .. THEN needs UPDATE, DELETE, INSERT (without a match) or DO NOTHING");
        w->at = outs; outs += (w->cond != NULL) + w->ncol;
    }
    if (!c->nwhen) return QP_NO("MERGE needs WHEN");
    s->from[1].join = full ? QJ_FULL : QJ_LEFT;
    if (!(s->out = (QOut *)qp_get(p, (outs + 1ull) * sizeof *s->out))) return -1;
    for (uint32_t k = 0; k < c->nwhen; k++) { const QWhen *w = &c->when[k]; uint32_t z = w->at; if (w->cond) s->out[z++].e = w->cond; for (uint32_t y = 0; y < w->ncol; y++) s->out[z++].e = w->val[y]; }
    if (!outs) { s->out[0].e = qe_const(p, xv_null()); outs = 1; }
    s->nout = outs;
    if (qp_look(p, "returning")) return QP_NOT("MERGE .. RETURNING");
    return qp_tail(p, c);
}
static int qc_merge(QRun *r, const QCmd *q, VdbResult *s) {
    QTab t; QSel *sel = q->q; int rc = qw_tab(r, q->tab, &t);
    if (rc) return rc;
    if (!(rc = qn_plan(r, sel, NULL, NULL)) && (((const QPlan *)sel->plan)->nagg || ((const QPlan *)sel->plan)->nwin)) rc = QR_NO(VU_E_ARG, "an aggregate cannot stand here");
    if (rc) { vu_schema_free(&t.c); return rc; }
    const QPlan *p = (const QPlan *)sel->plan; QItem *it = &p->it[1]; XVal *row = (XVal *)qr_get(r, ((uint64_t)p->ncol + 1) * sizeof *row); QFrame f = {p, row, NULL, NULL}; QTup tup; memset(&tup, 0, sizeof tup);
    uint32_t **at = (uint32_t **)qr_get(r, q->nwhen * sizeof *at); uint8_t *seen = NULL;
    if (!row || !at) rc = QR_BIG();
    for (uint32_t k = 0; k < q->nwhen && !rc; k++) {
        QWhen *w = &q->when[k]; w->v.w = w->ncol;
        if (!(at[k] = (uint32_t *)qr_get(r, (w->ncol + 1ull) * 4))) { rc = QR_BIG(); break; }
        for (uint32_t z = 0; z < w->ncol && !rc && w->act == 1; z++) { const int64_t x = qw_set_at(r, &t.c, w->col[z]); if (x < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", t.name, w->col[z]); else at[k][z] = (uint32_t)x; }
    }
    it->number = 1;
    if (!rc) rc = qx_from(r, p, &f, row, r->mem, &tup);
    if (!rc) seen = (uint8_t *)edit_xcalloc((size_t)it->rows.n + 1);
    for (uint64_t k = 0; k < tup.n && !rc; k++) {
        const uint64_t *u = qt_at(&tup, k); const int side = u[1] == UINT64_MAX ? 1 : u[0] == UINT64_MAX ? 2 : 0;
        if (!(k & 1023) && (rc = qr_stop(r))) break;
        qt_fill(p, u, p->nit, row);
        XCtx c = qx_ctx(r, &f, r->mem);
        for (uint32_t y = 0; y < q->nwhen && !rc; y++) {
            QWhen *w = &q->when[y]; int ok = w->side == side;
            if (ok && w->cond && (ok = x_true(&c, p->out[w->at])) < 0) { rc = c.code; break; }
            if (!ok) continue;
            if (!w->act) break;
            if (side != 1 && seen[u[1]]++) { rc = QR_NO(VU_E_DATA, "MERGE would change a row of '%s' twice: more than one row of the source fits it", t.name); break; }
            if (w->ncol && (rc = qr_room(r, r->mem, &w->v))) break;
            XVal *to = w->ncol ? w->v.v + w->v.n * w->ncol : NULL;
            for (uint32_t z = 0; z < w->ncol && !rc; z++) {
                XVal v;
                if (x_eval(&c, p->out[w->at + (w->cond != NULL) + z], &v)) rc = c.code;
                else if (w->act == 3) to[z] = v;
                else if (v.t == XV_NULL && v.sc == QV_DEFAULT) rc = qw_default(r, &c, &t, at[y][z], &to[z]);
                else if (qw_fit(&c, &t.c.f[at[y][z]], &v, &to[z])) rc = c.code;
            }
            w->v.n++;
            if (w->act == 3 || rc) break;
            if (w->n == w->cap || !w->no) {
                const uint64_t cap = w->no ? 2 * w->cap : 64; uint64_t *no = (uint64_t *)xm_get(r->mem, cap * 8); uint32_t *in = (uint32_t *)xm_get(r->mem, cap * 4);
                if (!no || !in) { rc = QR_BIG(); break; }
                if (w->n) { memcpy(no, w->no, w->n * 8); memcpy(in, w->in, w->n * 4); }
                w->no = no; w->in = in; w->cap = cap;
            }
            w->no[w->n] = it->no[u[1]]; w->in[w->n++] = it->in[u[1]];
            break;
        }
    }
    W5Op *op = (W5Op *)edit_xcalloc((q->nwhen + 1ull) * sizeof *op);
    for (uint32_t z = 0; z < it->npart && !rc; z++) {                 /* everything that changes or removes rows is one change: the row numbers are those before it */
        uint32_t n = 0; W5Keep keep = {0};
        for (uint32_t y = 0; y < q->nwhen && !rc; y++) {
            QWhen *w = &q->when[y]; uint64_t m = 0;
            if (w->act != 1 && w->act != 2) continue;
            XVal *v = (XVal *)xm_get(r->mem, (w->n * w->ncol + 1) * sizeof *v); uint64_t *no = (uint64_t *)xm_get(r->mem, w->n * 8 + 8);
            if (!v || !no) { rc = QR_BIG(); break; }
            for (uint64_t k = 0; k < w->n; k++) if (w->in[k] == z) { if (w->ncol) memcpy(v + m * w->ncol, w->v.v + k * w->ncol, w->ncol * sizeof *v); no[m++] = w->no[k]; }
            if (!m) continue;
            W5In *in = (W5In *)edit_xcalloc((w->ncol + 1ull) * sizeof *in);
            for (uint32_t k = 0; k < w->ncol && !rc; k++) rc = qw_in(r, &t, at[y][k], v + k, w->ncol, m, &in[k], &keep);
            op[n++] = (W5Op){.op = w->act == 1 ? W5OP_UPDATE : W5OP_DELETE, .rows = no, .nrows = m, .in = in, .ncols = w->act == 1 ? w->ncol : 0};
            s->changed += m;
        }
        if (!rc) rc = qw_send(r, q, t.db, it->part[z], op, n);
        for (uint32_t k = 0; k < n; k++) free((void *)(uintptr_t)op[k].in);
        w5b_keep_free(&keep);
    }
    for (uint32_t y = 0; y < q->nwhen && !rc; y++) {
        const QWhen *w = &q->when[y];
        if (w->act != 3 || !w->v.n) continue;
        QCmd c; QSel rows; VdbResult one; memset(&c, 0, sizeof c); memset(&rows, 0, sizeof rows); memset(&one, 0, sizeof one);
        XE *e = (XE *)qr_get(r, w->v.n * w->ncol * sizeof *e), **l = (XE **)qr_get(r, w->v.n * w->ncol * sizeof *l);
        if (w->v.n > UINT32_MAX || !e || !l || !(rows.rows = (XE ***)qr_get(r, w->v.n * sizeof *rows.rows))) { rc = QR_BIG(); break; }
        for (uint64_t k = 0; k < w->v.n * w->ncol; k++) { e[k].op = XO_CONST; e[k].v = w->v.v[k]; l[k] = &e[k]; }
        for (uint64_t k = 0; k < w->v.n; k++) rows.rows[k] = l + k * w->ncol;
        rows.nrows = (uint32_t)w->v.n; rows.width = w->ncol;
        c.what = QC_INSERT; c.tab = q->tab; c.col = w->col; c.ncol = w->col ? w->ncol : 0; c.q = &rows; c.keep = q->keep; c.label = q->label; c.scope = q->scope;
        if (!(rc = qc_insert(r, &c, &one, 0))) { s->changed += one.changed; if (one.last_id) s->last_id = one.last_id; }
    }
    free(op); free(seen); vu_schema_free(&t.c);
    return rc;
}

/* ================================================================ 5. EXPLAIN */

typedef struct { QRun *r; VdbResult *s; int ran, rc; } QTell;
static void qt_say(QTell *t, int deep, const char *fmt, ...) {
    char b[1200]; va_list a; size_t n = (size_t)(deep > 100 ? 200 : 2 * deep); memset(b, ' ', n);
    va_start(a, fmt); vsnprintf(b + n, sizeof b - n, fmt, a); va_end(a);
    if (t->rc) return;
    QRun *r = t->r; XVal *x = qs_row(r, t->s); if (!x) t->rc = QR_BIG(); else *x = qs_text(t->r, b);
}
static void qt_query(QTell *t, const QSel *q, int deep);
static void qt_expr(QTell *t, const XE *e, int deep) {                /* the subqueries in an expression */
    if (!e) return;
    if (e->op == XO_CALL && e->own && ((const QSub *)e->own)->how < QS_OUTER) { const QSub *b = (const QSub *)e->own; qt_say(t, deep, b->q->dep ? "subquery, for every row again" : "subquery, once"); qt_query(t, b->q, deep + 1); }
    for (uint32_t k = 0; k < e->n; k++) qt_expr(t, e->a[k], deep);
}
static void qt_query(QTell *t, const QSel *q, int deep) {
    const QPlan *p = (const QPlan *)q->plan; static const char *const set[] = {"", "union", "intersect", "except"}, *const join[] = {"", "join", "left join", "right join", "full join", "cross join"};
    if (!p || deep > 60) return;
    if (q->limit || q->offset) qt_say(t, deep, "limit%s", q->norder && !q->set ? ": only the first rows are sorted out" : "");
    if (q->norder) qt_say(t, deep, "sort by %u value%s", q->norder, q->norder == 1 ? "" : "s");
    if (q->set) { qt_say(t, deep, "%s%s", set[q->set], q->all ? " all" : ""); qt_query(t, q->left, deep + 1); qt_query(t, q->right, deep + 1); return; }
    if (q->gen) { qt_say(t, deep, "rows of a function"); return; }
    if (q->nrows) { qt_say(t, deep, "values: %u row%s", q->nrows, q->nrows == 1 ? "" : "s"); return; }
    if (q->distinct) qt_say(t, deep, "distinct");
    if (p->nwin) qt_say(t, deep, "windows: %u", p->nwin);
    if (p->grouped) qt_say(t, deep, "group by %u value%s%s, %u aggregate%s", p->ngroup, p->ngroup == 1 ? "" : "s", q->nsets ? " in sets" : "", p->nagg, p->nagg == 1 ? "" : "s");
    for (uint32_t k = 0; k < p->nit; k++) {
        const QItem *i = &p->it[k]; const QFrom *f = &q->from[k]; char head[80] = "", how[400] = ""; uint32_t here = 0, keys = 0;
        const QCond *c = p->inner ? p->c : k ? p->on[k] : p->c; const uint32_t nc = p->inner || !k ? p->nc : p->non[k];
        for (uint32_t z = 0; z < nc; z++) {
            here += !c[z].late && c[z].mask == 1ull << k;
            if (k && !c[z].late && c[z].e->op == XO_EQ) { int late = 0; const uint64_t a = qn_mask(p, c[z].e->a[0], &late), b = qn_mask(p, c[z].e->a[1], &late), me = 1ull << k; keys += (a == me && b && !(b & ~(me - 1))) || (b == me && a && !(a & ~(me - 1))); }
        }
        if (k) snprintf(head, sizeof head, "%s, ", join[f->join]);
        if (k) snprintf(how, sizeof how, i->side ? ", for every row before it" : keys ? ", found by %u key%s" : ", every pair is tested", keys, keys == 1 ? "" : "s");
        if (here) snprintf(how + strlen(how), sizeof how - strlen(how), ", %u condition%s of its own", here, here == 1 ? "" : "s");
        if (t->ran) snprintf(how + strlen(how), sizeof how - strlen(how), ", %llu rows", VU_U(i->env ? i->env->rows.n : i->rows.n));
        if (i->sub) { qt_say(t, deep, "%ssubquery %s%s", head, i->as, how); qt_query(t, i->sub, deep + 1); }
        else if (i->env) { qt_say(t, deep, "%srows of WITH %s%s", head, i->env->name, how); if (!i->env->rec) qt_query(t, i->env->q, deep + 1); }
        else {
            WJBuf b = {0}; for (uint32_t z = 0; z < i->w && z < 30; z++) vu_f(&b, "%s%.60s", z ? ", " : "", i->col[z]); if (i->w > 30) vu_s(&b, ", .."); wjb_put(&b, "", 1);
            char *was = t->r->d->use, e[300]; if (i->db) t->r->d->use = (char *)(uintptr_t)i->db; const int64_t n = i->made || !f->name ? -1 : vdb_rows(t->r->d, strrchr(f->name, '.') ? strrchr(f->name, '.') + 1 : f->name, e, sizeof e); t->r->d->use = was;
            char all[40] = ""; if (n >= 0) snprintf(all, sizeof all, " of %lld rows", (long long)n);
            qt_say(t, deep, "%sread %s%s%s, columns: %s", head, f->name ? f->name : i->as, all, how, i->w ? (const char *)b.p : "none"); free(b.p);
            if (i->npart > 1) qt_say(t, deep + 1, "%u partitions", i->npart);
        }
    }
    qt_expr(t, q->where, deep + 1); qt_expr(t, q->having, deep + 1);
    for (uint32_t k = 0; k < p->nout; k++) qt_expr(t, p->out[k], deep + 1);
    for (uint32_t k = 0; k < q->nfrom; k++) qt_expr(t, q->from[k].on, deep + 1);
}
static int qm_explain(QRun *r, Qp *p, VdbResult *s) {                 /* EXPLAIN was read */
    static const char *const h[] = {"plan"}, *const what[] = {"", "insert into", "update", "delete from", "merge into"}; Vdb *d = r->d; QCmd c; memset(&c, 0, sizeof c); QTell t = {r, s, 0, 0}; double ms = 0; int mine = 0, rc;
    const int run = sq_take(&p->q, "analyze"); sq_take(&p->q, "verbose");
    sq_next(&p->q);
    if (sq_is(&p->q, "insert") || sq_is(&p->q, "update") || sq_is(&p->q, "delete") || sq_is(&p->q, "replace")) { if (qp_change(p, &c)) return p->q.bad; }
    else if (sq_is(&p->q, "merge")) { if (qp_merge(p, &c)) return p->q.bad; }
    else { p->q.back = 1; if (!(c.q = qp_select(p))) return p->q.bad; }
    if (qp_end(p, 0)) return p->q.bad;
    if (p->nparam) return QR_NO(VU_E_ARG, "EXPLAIN takes no parameters: write a value");
    if (run && c.what) return QR_NO(VU_E_UNSUPPORTED, "EXPLAIN ANALYZE runs only commands that read");
    if ((rc = qs_head(r, s, 1, h))) return rc;
    if (!d->in) { if ((rc = vdb_begin(d, 0, r->err, r->errlen))) return rc; mine = 1; }
    if (c.q) rc = qn_plan(r, c.q, NULL, NULL);
    if (!rc && run) { QRows o; const double was = mono_now(); rc = qx_run(r, c.q, NULL, r->mem, &o); ms = (mono_now() - was) * 1000; t.ran = 1; if (!rc) qt_say(&t, 0, "%llu row%s in %.3f ms", VU_U(o.n), o.n == 1 ? "" : "s", ms); }
    if (!rc) { if (c.what) qt_say(&t, 0, "%s %s", what[c.what], c.tab); if (c.q) qt_query(&t, c.q, c.what != 0); rc = t.rc; }
    if (mine) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    return rc;
}

/* ================================================================ 6. looking at a table: SHOW CREATE TABLE, SHOW INDEXES; CREATE TABLE (LIKE t) */

static int qm_ddl(QRun *r, const QTab *t, WJBuf *h) {                 /* the command that makes this table, in the SQL of Vcol */
    const VRules *u = t->ru;
    vu_s(h, "CREATE TABLE "); sq_out_name(VDB_POSTGRES, t->name, h); vu_s(h, " (\n");
    for (uint32_t k = 0; k < t->c.n; k++) {
        const VuField *f = &t->c.f[k]; const int64_t nn = qw_rule(t, f, "not_null"), df = qw_rule(t, f, "default"); char *src = vj_dup(&u->d, qw_rule(t, f, "source")); int n, z; if (!src) src = qd_enum(t, f);
        vu_s(h, k ? ",\n    " : "    "); sq_out_name(VDB_POSTGRES, f->name, h); vu_s(h, " ");
        if (qd_wide(u, f, &n, &z)) { vu_s(h, "numeric"); if (n > 0) vu_f(h, "(%d,%d)", n, z < 0 ? 0 : z); } else if (!src && !strcmp(f->type, "decimal")) vu_f(h, "numeric(18,%d)", f->places); else vu_s(h, qd_type(f, src));
        free(src);
        if (qw_rule(t, f, "identity") >= 0) vu_s(h, " GENERATED BY DEFAULT AS IDENTITY");
        for (uint32_t c = 0; c < u->ncol; c++) if (u->col[c].calc && !strcmp(u->col[c].name, f->name)) { vu_s(h, " GENERATED ALWAYS AS ("); vu_s(h, u->col[c].calc); vu_s(h, ") STORED"); }
        if (nn >= 0 && u->d.node[nn].t == WJ_TRUE) vu_s(h, " NOT NULL");
        if (df >= 0) { const WJNode *d = &u->d.node[df]; vu_s(h, " DEFAULT "); if (d->t == WJ_TRUE || d->t == WJ_FALSE) vu_s(h, d->t == WJ_TRUE ? "true" : "false"); else if (sq_out_test(&u->d, (uint64_t)df, VDB_POSTGRES, h)) return QR_NO(VU_E_UNSUPPORTED, "column '%s' has a default that SQL cannot say", f->name); }
    }
    for (uint32_t k = 0; k < u->nuniq; k++) if (u->uif[k] < 0) { vu_s(h, u->has_key && !k ? ",\n    PRIMARY KEY " : ",\n    UNIQUE "); sq_out_names(VDB_POSTGRES, &u->uniq[k], h); }
    for (uint32_t k = 0; k < u->ncol; k++) if (u->col[k].values >= 0 && u->d.node[u->col[k].values].n) {
        const int64_t at = vu_schema_find(&t->c, u->col[k].name, strlen(u->col[k].name)); if (at >= 0 && !strcmp(t->c.f[at].type, "ordinal")) continue;      /* enum('a', 'b') says it */
        uint64_t x = (uint64_t)u->col[k].values + 1; vu_s(h, ",\n    CHECK ("); sq_out_name(VDB_POSTGRES, u->col[k].name, h); vu_s(h, " IN (");
        for (uint32_t z = 0; z < u->d.node[u->col[k].values].n; z++, x = wj_next(&u->d, x)) { if (z) vu_s(h, ", "); sq_out_test(&u->d, x, VDB_POSTGRES, h); }
        vu_s(h, "))");
    }
    for (uint32_t k = 0; k < u->nchk; k++) {
        WJBuf x = {0};
        if (sq_out_test(&u->d, (uint64_t)u->chk[k], VDB_POSTGRES, &x)) { free(x.p); return QR_NO(VU_E_UNSUPPORTED, "check '%s' is one that SQL cannot say", u->chk_name[k] ? u->chk_name[k] : ""); }
        vu_s(h, ",\n    "); if (u->chk_name[k] && *u->chk_name[k]) { vu_s(h, "CONSTRAINT "); sq_out_name(VDB_POSTGRES, u->chk_name[k], h); vu_s(h, " "); } vu_s(h, "CHECK ("); wjb_put(h, x.p, x.n); vu_s(h, ")"); free(x.p);
    }
    for (uint32_t k = 0; k < u->nfk; k++) { VrTab *o = vr_find_no(t->b, u->fk[k].table); int rc = o ? vr_head(r->d->was, o, r->err, r->errlen) : VU_OK; if (rc) return rc; if (!o || !o->name) continue; vu_s(h, ",\n    FOREIGN KEY "); sq_out_names(VDB_POSTGRES, &u->fk[k].col, h); vu_s(h, " REFERENCES "); sq_out_name(VDB_POSTGRES, o->name, h); vu_s(h, " "); sq_out_names(VDB_POSTGRES, &u->fk[k].to, h); }
    vu_s(h, "\n)");
    VPart part; { const int bad = vp_of(t->t, &part, r->err, r->errlen); if (bad) return bad; }
    if (part.parted) {
        vu_s(h, part.kind == 1 ? " PARTITION BY RANGE " : part.kind == 2 ? " PARTITION BY LIST " : " PARTITION BY HASH "); sq_out_names(VDB_POSTGRES, &part.by, h);
        if (part.kind == 3) vu_f(h, " PARTITIONS %d", part.parts); else if (part.kind == 1 && part.num > 0) vu_f(h, " STEP %.15g", part.num); else if (part.kind == 1) { vu_s(h, " STEP "); for (const char *c = part.step + 2; *c; c++) { const char x = (char)toupper((uint8_t)*c); wjb_put(h, &x, 1); } }
    }
    vnames_free(&part.by);
    for (uint32_t k = 0; k < u->nuniq; k++) if (u->uif[k] >= 0) { char n[400]; qm_cname(n, t->name, &u->uniq[k], "key"); vu_s(h, ";\nCREATE UNIQUE INDEX "); sq_out_name(VDB_POSTGRES, n, h); vu_s(h, " ON "); sq_out_name(VDB_POSTGRES, t->name, h); vu_s(h, " "); sq_out_names(VDB_POSTGRES, &u->uniq[k], h); vu_s(h, " WHERE "); if (sq_out_test(&u->d, (uint64_t)u->uif[k], VDB_POSTGRES, h)) return QR_NO(VU_E_UNSUPPORTED, "a unique rule has a test that SQL cannot say"); }
    return VU_OK;
}
static int qm_about(QRun *r, const char *tab, int ddl, VdbResult *s) {
    static const char *const h1[] = {"table", "command"}, *const h2[] = {"name", "kind", "columns"};
    QTab t; WJBuf b = {0}; XVal *x; int mine = !r->d->in, rc = mine ? vdb_begin(r->d, 0, r->err, r->errlen) : VU_OK;
    if (rc) return rc;
    if (!(rc = qw_tab(r, tab, &t))) {
        rc = ddl ? qs_head(r, s, 2, h1) : qs_head(r, s, 3, h2);
        if (!rc && ddl && !(rc = qm_ddl(r, &t, &b))) { wjb_put(&b, "", 1); if (!(x = qs_row(r, s))) rc = QR_BIG(); else { x[0] = qs_text(r, t.name); x[1] = qs_text(r, (const char *)b.p); } }
        for (uint32_t k = 0; k < t.ru->nuniq && !rc && !ddl; k++) {
            char n[400]; const int key = !k && t.ru->has_key; b.n = 0;
            for (uint32_t z = 0; z < t.ru->uniq[k].n; z++) vu_f(&b, "%s%s", z ? ", " : "", t.ru->uniq[k].c[z]);
            if (t.ru->uif[k] >= 0) { vu_s(&b, " WHERE "); sq_out_test(&t.ru->d, (uint64_t)t.ru->uif[k], VDB_POSTGRES, &b); }
            wjb_put(&b, "", 1); if (key) snprintf(n, sizeof n, "%.390s_pkey", t.name); else qm_cname(n, t.name, &t.ru->uniq[k], "key");
            if (!(x = qs_row(r, s))) rc = QR_BIG(); else { x[0] = qs_text(r, n); x[1] = qs_text(r, key ? "primary" : "unique"); x[2] = qs_text(r, (const char *)b.p); }
        }
        free(b.p); vu_schema_free(&t.c);
    }
    if (mine) { char e[8]; vdb_rollback(r->d, NULL, e, sizeof e); }
    return rc;
}
static int qm_like(QRun *r, Qp *p, const char *name, int is, VdbResult *s) {      /* CREATE TABLE name (LIKE was read */
    const char *of = qp_tab(p); int all = 0, rc; Vdb *d = r->d; QTab t; VdbBlock k; memset(&k, 0, sizeof k);
    if (!of) return p->q.bad;
    while (sq_take(&p->q, "including") || sq_take(&p->q, "excluding")) { const int in = sq_is(&p->q, "including"); sq_next(&p->q); if (in) all = 1; }
    if (qp_want(p, ")") || qp_end(p, 0)) return p->q.bad;
    if ((rc = vdb_begin(d, 0, r->err, r->errlen))) return rc;
    if (!(rc = qw_tab(r, of, &t))) {
        W5In *in = (W5In *)edit_xcalloc((t.c.n + 1ull) * sizeof *in); W5Keep keep = {0}; XVal none = xv_null(); char *was = d->use, e[8]; WJBuf body = {0};
        for (uint32_t c = 0; c < t.c.n && !rc; c++) rc = qw_in(r, &t, c, &none, 1, 0, &in[c], &keep);
        const char *from = t.name; Vdb *o = qd_of(r, t.db); char *owas = o->use; o->use = (char *)(uintptr_t)t.db;
        if (!rc && !(rc = vdb_block(o, from, &k, r->err, r->errlen))) {
            if (all && k.len) wjb_put(&body, k.body, k.len);
            else { WJDoc j; wj_init(&j); vu_s(&body, "{}"); const int64_t cs = k.len ? ov_get(&j, wj_parse(&j, (const uint8_t *)k.body, k.len), "columns") : -1; if (cs >= 0) { WJBuf o = {0}; wj_dump(&j, (uint64_t)cs, 0, &o); qd_put(&body, "columns", (const char *)o.p, o.n); free(o.p); } wj_free(&j); }      /* the types and what a column may hold belong to it */
        }
        o->use = owas; vdb_rollback(d, NULL, e, sizeof e);
        Vdb *d0 = d; r->d = d = qd_of(r, !strncmp(name, "temp.", 5) ? "temp" : ""); was = d->use;
        const char *tab = name; qd_enter(r, &tab);
        VdbTable nt = {.name = tab, .cols = in, .ncols = t.c.n, .storage = "{\"layout\":\"chunked\"}"}; nt.block.form = VDB_SQL; nt.block.body = (char *)body.p; nt.block.len = body.n;
        if (!rc) rc = vdb_create(d, &nt, r->err, r->errlen);
        d->use = was; r->d = d0;
        if (rc == VU_E_EXISTS && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "table '%s' is there already", name); }
        w5b_keep_free(&keep); free(in); free(body.p); vdb_block_free(&k); vu_schema_free(&t.c);
    } else { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    return rc;
}
static int qm_say(QRun *r, Qp *p) {                                   /* COMMENT ON was read: TABLE t IS 'text', COLUMN t.c IS NULL. Kept in the companion file */
    const int col = sq_take(&p->q, "column"); const char *tab, *c = "", *text = NULL; WJBuf n = {0}, one = {0}, all = {0}; Vdb *d = r->d;
    if ((!col && qp_want(p, "table")) || !(tab = qp_tab(p)) || qp_want(p, "is") || (!sq_take(&p->q, "null") && !(text = qp_text(p))) || qp_end(p, 0)) return p->q.bad;
    if (col) { char *z = (char *)(uintptr_t)strrchr(tab, '.'); if (!z) return QR_NO(VU_E_ARG, "COMMENT ON COLUMN needs table.column"); *z = 0; c = z + 1; }
    char *was = qd_enter(r, &tab); QTab t; int rc = vdb_begin(d, 1, r->err, r->errlen);
    if (!rc && !(rc = qw_tab(r, tab, &t))) { if (col && qw_col_at(r, &t.c, c) < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", tab, c); vu_schema_free(&t.c); }
    if (!rc && (rc = vdb_note_get(d, tab, &n, NULL, r->err, r->errlen)) >= 0) {
        WJDoc j; wj_init(&j); if (!rc) { n.n = 0; vu_s(&n, "{}"); } rc = VU_OK;
        const int64_t v = ov_get(&j, wj_parse(&j, n.p, n.n), "comments"); WJBuf had = {0}; if (v >= 0) wj_dump(&j, (uint64_t)v, 0, &had); else vu_s(&had, "{}");
        if (text) wj_quote((const uint8_t *)text, strlen(text), 0, &one);
        vj_set(had.p, had.n, c, text ? (const char *)one.p : NULL, one.n, &all); qd_put(&n, "comments", (const char *)all.p, all.n); wjb_put(&n, "", 1);
        rc = vdb_note_set(d, tab, (const char *)n.p, r->err, r->errlen);
        wj_free(&j); free(had.p);
    }
    if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    d->use = was; free(n.p); free(one.p); free(all.p);
    return rc;
}

/* {what:{name:val}} in the note of a table; val NULL: out */
static int qm_table_note(QRun *r, const char *tab, const char *what, const char *name, const char *val) {
    WJBuf n = {0}, all = {0}, had = {0}; WJDoc j; int rc = vdb_note_get(r->d, tab, &n, NULL, r->err, r->errlen);
    if (rc < 0) { free(n.p); return rc; }
    if (!rc) { n.n = 0; vu_s(&n, "{}"); }
    r->err[0] = 0; wj_init(&j);
    const int64_t v = ov_get(&j, wj_parse(&j, n.p, n.n), what); if (v >= 0) wj_dump(&j, (uint64_t)v, 0, &had); else vu_s(&had, "{}");
    vj_set(had.p, had.n, name, val, val ? strlen(val) : 0, &all); qd_put(&n, what, (const char *)all.p, all.n); wjb_put(&n, "", 1);
    rc = vdb_note_set(r->d, tab, (const char *)n.p, r->err, r->errlen);
    wj_free(&j); free(n.p); free(all.p); free(had.p);
    return rc;
}
static int qm_named(const VRules *u, const char *tab, uint32_t k, const char *name) { char n[400]; if (!k && u->has_key) snprintf(n, sizeof n, "%.390s_pkey", tab); else qm_cname(n, tab, &u->uniq[k], "key"); return !strcmp(n, name); }
/* the names that were given to rules, in the note of the table: {"names":{name: [columns] or {"foreign":[columns]} or {"some":[columns]}}}. 1: a unique rule, 3: one for some rows, 2: a foreign key, 0: none is called so */
static int qm_given(QRun *r, const char *tab, const char *name, VNames *v) {
    WJBuf n = {0}; WJDoc j; char e[300]; int k = 0; wj_init(&j);
    if (vdb_note_get(r->d, tab, &n, NULL, e, sizeof e) == 1) {
        const int64_t x = ov_get(&j, ov_get(&j, wj_parse(&j, n.p, n.n), "names"), name), f = x >= 0 && j.node[x].t == WJ_OBJ ? ov_get(&j, x, "foreign") : -1, o = x >= 0 && j.node[x].t == WJ_OBJ ? ov_get(&j, x, "some") : -1;
        if (x >= 0 && !vj_names(&j, f >= 0 ? f : o >= 0 ? o : x, v)) k = f >= 0 ? 2 : o >= 0 ? 3 : 1;
    }
    wj_free(&j); free(n.p);
    return k;
}
static int qm_same(const VNames *a, const VNames *b) { if (a->n != b->n) return 0; for (uint32_t k = 0; k < a->n; k++) if (strcasecmp(a->c[k], b->c[k])) return 0; return 1; }
static int qm_name_all(QRun *r, const char *tab, const CvTab *t) {   /* CREATE TABLE, ADD CONSTRAINT: keeps them */
    WJBuf all = {0}; WJDoc j; uint64_t *kk, *vv; int rc = VU_OK;
    if (!t->named.n) return VU_OK;
    vu_s(&all, "{"); wjb_put(&all, t->named.p, t->named.n); vu_s(&all, "}"); wj_init(&j);
    const int64_t o = wj_parse(&j, all.p, all.n);
    const uint32_t m = o < 0 ? 0 : wj_items(&j, (uint64_t)o, &kk, &vv);
    for (uint32_t k = 0; k < m && !rc; k++) { char *z = vj_dup(&j, (int64_t)kk[k]); WJBuf one = {0}; wj_dump(&j, vv[k], 0, &one); wjb_put(&one, "", 1); rc = qm_table_note(r, tab, "names", z, (const char *)one.p); free(one.p); free(z); }
    if (o >= 0) { free(kk); free(vv); }
    wj_free(&j); free(all.p);
    return rc;
}
/* takes a unique rule or a foreign key out: the one called name (as SHOW INDEXES and information_schema say, or as CREATE UNIQUE INDEX was told), or with name NULL all foreign keys to the table of */
static int qm_unrule(QRun *r, const char *tab, const char *name, uint32_t of, int unique) {
    QTab t; VdbBlock k; WJBuf body = {0}; int mine = !r->d->in, hit = 0, rc = mine ? vdb_begin(r->d, 0, r->err, r->errlen) : VU_OK; char e[300]; memset(&k, 0, sizeof k);
    if (rc) return rc;
    if ((rc = qw_tab(r, tab, &t))) { if (mine) vdb_rollback(r->d, NULL, e, sizeof e); return rc; }
    if (!(rc = vdb_block(r->d, tab, &k, r->err, r->errlen))) {
        if (k.len) wjb_put(&body, k.body, k.len); else vu_s(&body, "{}");
        VNames cols = {0}; const int given = name ? qm_given(r, tab, name, &cols) : 0; WJDoc j; wj_init(&j);
        const int64_t o = wj_parse(&j, body.p, body.n);
        if (name && t.ru->has_key && (qm_named(t.ru, t.name, 0, name) || (given == 1 && qm_same(&cols, &t.ru->uniq[0])))) { if (unique) rc = QR_NO(VU_E_ARG, "'%s' is the primary key: ALTER TABLE .. DROP PRIMARY KEY", name); else { qd_put(&body, "key", NULL, 0); hit = 1; } }
        for (int w = 0; w < (unique ? 1 : 2) && !rc && !hit; w++) {
            const char *key = w ? "foreign" : "unique"; const int64_t c = ov_get(&j, o, key); WJBuf l = {0}; uint64_t y = (uint64_t)c + 1; int out = 0;
            if (c < 0 || j.node[c].t != WJ_ARR || (!name && !w)) continue;
            vu_s(&l, "[");
            for (uint32_t z = 0; z < j.node[c].n; z++, y = wj_next(&j, y)) {
                char n[400] = ""; int is;
                if (w) { is = z < t.ru->nfk; if (is && name) { qm_cname(n, t.name, &t.ru->fk[z].col, "fkey"); is = !strcmp(n, name) || (given == 2 && qm_same(&cols, &t.ru->fk[z].col)); } else if (is) is = t.ru->fk[z].table == of; }
                else { const uint32_t at = z + (t.ru->has_key != 0); is = at < t.ru->nuniq && (qm_named(t.ru, t.name, at, name) || (given == (t.ru->uif[at] >= 0 ? 3 : 1) && qm_same(&cols, &t.ru->uniq[at]))); }
                if (is && (!name || !out)) { out = 1; continue; }
                if (l.n > 1) vu_s(&l, ",");
                wj_dump(&j, y, 0, &l);
            }
            vu_s(&l, "]");
            if (out) { hit = 1; qd_put(&body, key, (const char *)l.p, l.n); }
            free(l.p);
        }
        if (mine) { vdb_rollback(r->d, NULL, e, sizeof e); mine = 0; }  /* t.ru goes with it */
        if (!rc && hit) rc = qd_rules(r, tab, &body, &k); else if (!rc && name) rc = QR_NO(VU_E_NOTFOUND, "table '%s' has no rule '%s': information_schema.table_constraints lists them", tab, name);
        if (!rc && given) rc = qm_table_note(r, tab, "names", name, NULL);
        wj_free(&j); vnames_free(&cols);
    }
    if (mine) vdb_rollback(r->d, NULL, e, sizeof e);
    vdb_block_free(&k); free(body.p); vu_schema_free(&t.c);
    return rc;
}
static int qm_unindex(QRun *r, Qp *p, VdbResult *s) {                 /* DROP INDEX [IF EXISTS] name [ON table] */
    sq_take(&p->q, "concurrently");
    const int is = qp_if(p, 0); const char *name = qp_name(p), *tab = NULL; int rc = VU_E_NOTFOUND;
    if (!name || (sq_take(&p->q, "on") && !(tab = qp_tab(p)))) return p->q.bad;
    if (!sq_take(&p->q, "cascade")) sq_take(&p->q, "restrict");
    if (qp_end(p, 0)) return p->q.bad;
    if (tab) { char *was = qd_enter(r, &tab); rc = qm_unrule(r, tab, name, 0, 1); r->d->use = was; }
    else { QNames o; if (qm_names(r, 0, &o)) { qm_names_free(&o); return VU_E_OTHER; } for (char *n; rc == VU_E_NOTFOUND && (n = qm_next(r, &o, NULL)); free(n)) rc = qm_unrule(r, n, name, 0, 1); qm_names_free(&o); if (rc == VU_E_NOTFOUND) rc = QR_NO(rc, "there is no unique rule '%s'", name); }
    if (rc == VU_E_NOTFOUND && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "there is no '%s'", name); }
    return rc;
}
static int qm_free(QRun *r, const char *tab, VdbResult *s) {          /* DROP TABLE .. CASCADE: no foreign key may point to it any more */
    QTab t; QNames o; char e[8]; int rc = vdb_begin(r->d, 0, r->err, r->errlen); uint32_t no = 0;
    if (rc) return rc;
    if (!(rc = qw_tab(r, tab, &t))) { no = t.t->no; vu_schema_free(&t.c); }
    vdb_rollback(r->d, NULL, e, sizeof e);
    if (rc) return rc;
    if (!(rc = qm_names(r, 0, &o))) for (char *n; !rc && (n = qm_next(r, &o, NULL)); free(n)) if (strcmp(n, tab)) { if ((rc = qm_unrule(r, n, NULL, no, 0))) break; }
    qm_names_free(&o); (void)s;
    return rc;
}
/* the rules in the head of a table as they are given, without a test: only between two steps of one change */
static int qm_head(Vdb *d, const char *tab, const char *body, uint64_t len, char *err, size_t errlen) {
    VrDb *b; VrTab *t; VdbBlock k; WJBuf blk = {0}; int rc = vd_tab(d, vt_tx->r, tab, &b, &t, err, errlen);
    if (rc || (rc = vr_head(vt_tx->r, t, err, errlen))) return rc;
    const uint32_t jn = box_g32(t->head), bn = box_g32(t->head + 4);
    if ((rc = vb_unpack(t->head + 8 + jn, bn, &k, err, errlen))) return rc;
    free(k.body); k.body = vu_dup(body, (size_t)len); k.len = len; vb_pack(&k, &blk);
    WJBuf j = {0}; wjb_put(&j, t->head + 8, jn);
    vr_head_set(t, j.p, j.n, blk.p, blk.n); vt_touch(vt_tx, b, t);
    free(j.p); free(blk.p); vdb_block_free(&k);
    return VU_OK;
}
/* ALTER COLUMN col TYPE type [USING expression]: the column and those behind it are written again, so that their order stays. All or nothing */
static int qm_retype(QRun *r, Qp *p, const char *sql, const char *tab, const char *col, WJBuf *body, VdbBlock *k, VdbResult *s) {
    Vdb *d = r->d; Sq *q = &p->q; const uint64_t at = p->in.at; uint64_t end; XE *e = NULL; WJBuf def = {0}; QDef x; QTab t; int rc, mine = 0; int64_t c = -1; char say[300];
    for (;;) { end = p->in.at; sq_next(q); if (q->t == SQ_END || sq_is(q, ";") || sq_is(q, "using")) break; if (sq_is(q, "(")) sq_skip(q); }
    if (q->bad) return q->bad;
    if (sq_is(q, "using")) { if (!(e = qp_expr(p))) return q->bad; } else q->back = 1;
    if (qp_end(p, 0)) return q->bad;
    sq_out_name(VDB_POSTGRES, col, &def); vu_s(&def, " "); wjb_put(&def, sql + at, end - at);
    qd_open(r, &x, (const char *)def.p, def.n);
    CvTab *z = cv_new_tab(&x.c, tab); W5Keep keep = {0}; W5In *in = NULL; char **tmp = NULL; const char **old = NULL; uint32_t n = 0; W5Many *m = NULL; memset(&t, 0, sizeof t);
    sq_column(&x.s, z);
    if (!(rc = x.s.q.bad) && !(rc = qd_lost(r, z, s))) { rc = vdb_begin(d, 0, r->err, r->errlen); mine = !rc; }
    if (!rc && !(rc = qw_tab(r, tab, &t))) {
        const int parted = t.t->parent != VR_NONE || vt_has_parts(t.b, t.t); const uint32_t no = t.t->no; QRows o; memset(&o, 0, sizeof o);
        QSel sel; QFrom from; QOut out; QName name = {NULL, col}; XE ref; memset(&sel, 0, sizeof sel); memset(&from, 0, sizeof from); memset(&out, 0, sizeof out); memset(&ref, 0, sizeof ref);
        if ((c = qw_col_at(r, &t.c, col)) < 0) rc = QR_NO(VU_E_SCHEMA, "table '%s' has no column '%s'", tab, col);
        else if (parted) rc = QR_NO(VU_E_UNSUPPORTED, "the type of a column of a partitioned table cannot change");
        ref.op = XO_COL; ref.at = UINT32_MAX; ref.own = &name; from.name = tab; out.e = e ? e : &ref; sel.from = &from; sel.nfrom = 1; sel.out = &out; sel.nout = 1;
        if (!rc && !(rc = qn_plan(r, &sel, NULL, NULL))) rc = qx_run(r, &sel, NULL, r->mem, &o);
        if (!rc && !(m = vdb_table(d, tab, r->err, r->errlen)) && r->err[0]) rc = VU_E_OTHER;
        if (!rc) {                                                    /* the values as the new type has them */
            QTab w = t; QFrame none = {NULL, NULL, NULL, NULL}; XCtx cx = qx_ctx(r, &none, r->mem); VuSchema one = {0}; VuField *f = vu_field_new(&one, (const uint8_t *)col, (uint32_t)strlen(col)); WJDoc nj; VRules no2; memset(&no2, 0, sizeof no2); wj_init(&nj); no2.d = nj; no2.root = -1;
            vu_field_like(f, &z->c[0].f); f->nullable = 1; w.c = one; w.ru = &no2;
            n = m ? t.c.n - (uint32_t)c : 0; in = (W5In *)edit_xcalloc((n + 1ull) * sizeof *in); tmp = (char **)edit_xcalloc((n + 1ull) * sizeof *tmp); old = (const char **)edit_xcalloc((n + 1ull) * sizeof *old);
            for (uint64_t y = 0; y < o.n && !rc; y++) if (qw_fit(&cx, f, &o.v[y], &o.v[y])) rc = cx.code;
            if (!rc && n) rc = qw_in(r, &w, 0, o.v, 1, o.n, &in[0], &keep);
            for (uint32_t y = 1; y < n && !rc; y++) { const int64_t a = w5set_find_name(m, (const uint8_t *)t.c.f[c + y].name, t.c.f[c + y].name_len); if (a < 0 || w5_column_in(m, (uint32_t)a, &in[y], &keep, r->err, r->errlen)) rc = QR_NO(VU_E_OTHER, "column '%s' cannot be written again", t.c.f[c + y].name); }
            for (uint32_t y = 0; y < n && !rc; y++) { char b[40]; snprintf(b, sizeof b, "\x01%u", y); old[y] = t.c.f[c + y].name; tmp[y] = v9_strdup(b); in[y].name = (const uint8_t *)tmp[y]; in[y].name_len = (uint32_t)strlen(b); }
            if (!rc) {
                WJBuf said = {0}; WJDoc j, h; wj_init(&j); wj_init(&h); cv_body(z, 0, 0, 0, &said);
                const int64_t a = ov_get(&j, ov_get(&j, wj_parse(&j, said.p, said.n), "columns"), col), b = ov_get(&h, ov_get(&h, wj_parse(&h, body->p, body->n), "columns"), col); static const char *const keepit[] = {"default", "not_null", "identity", "values"}; WJBuf v[4] = {{0}}, neu = {0};
                for (int y = 0; y < 4; y++) { const int64_t g = ov_get(&h, b, keepit[y]); if (g >= 0) wj_dump(&h, (uint64_t)g, 0, &v[y]); }
                if (a >= 0) wj_dump(&j, (uint64_t)a, 0, &neu); else vu_s(&neu, "{}");
                qd_col(body, col, NULL, (const char *)neu.p, neu.n);
                for (int y = 0; y < 4; y++) { if (v[y].n) qd_col(body, col, keepit[y], (const char *)v[y].p, v[y].n); free(v[y].p); }
                free(neu.p); free(said.p); wj_free(&j); wj_free(&h);
            }
            if (m) { w5set_close(m); m = NULL; }
            vdb_rollback(d, NULL, say, sizeof say); mine = 0;
            W5Lock l;
            if (!rc && !(rc = vd_enter(d, VD_FOR(VCOL_MAY_UPDATE), &l, r->err, r->errlen))) {
                VrDb *b; VrTab *y; W5Write how; w5_write_defaults(&how); char *ad = vdb_address(d->file, d->use, tab); VuSchema now = {0};
                rc = vd_tab(d, vt_tx->r, tab, &b, &y, r->err, r->errlen);
                if (!rc && (y->no != no || (int64_t)o.n != vdb_rows(d, tab, say, sizeof say))) rc = QR_NO(VU_E_CONFLICT, "somebody changed table '%s' meanwhile", tab);
                if (!rc && !n) { for (uint32_t u = 0; u < t.c.n; u++) { VuField *g = vu_field_new(&now, (const uint8_t *)t.c.f[u].name, t.c.f[u].name_len); vu_field_like(g, u == (uint32_t)c ? f : &t.c.f[u]); g->nullable = 1; } vt_declare(y, &now); vt_touch(vt_tx, b, y); }
                if (!rc && n) {
                    if ((rc = qm_head(d, tab, "{}", 2, r->err, r->errlen))) {}      /* the rules name the columns that go for a moment */
                    else if (w5_append_columns(ad, in, n, &how, NULL, r->err, r->errlen) || w5_drop_columns(ad, old, n, &how, r->err, r->errlen)) rc = vu_classify(0, r->err);
                    for (uint32_t u = 0; u < n && !rc; u++) if (w5_rename_column(ad, tmp[u], old[u], r->err, r->errlen)) rc = vu_classify(0, r->err);
                    if (!rc) rc = qm_head(d, tab, k->len ? k->body : "{}", k->len ? k->len : 2, r->err, r->errlen);
                }
                if (!rc) { VdbBlock b2 = *k; b2.body = (char *)body->p; b2.len = body->n; rc = vdb_alter(d, tab, &b2, 0, r->err, r->errlen); }
                free(ad); vu_schema_free(&now);
                rc = vd_leave(d, &l, rc, r->err, r->errlen);
            }
            if (!rc) s->changed = o.n;
            wj_free(&nj); vu_schema_free(&one);
        }
        if (m) w5set_close(m);
        vu_schema_free(&t.c);
    }
    if (mine) vdb_rollback(d, NULL, say, sizeof say);
    for (uint32_t y = 0; y < n && tmp; y++) free(tmp[y]);
    free(tmp); free(old); free(in); w5b_keep_free(&keep); qd_close(&x); free(def.p);
    return rc;
}

/* ================================================================ 7. prepared commands, cursors, settings */

static int qm_prepare(QRun *r, Qp *p, const char *sql, uint64_t n) {  /* PREPARE name [(types)] AS command */
    const char *name = qp_name(p); uint32_t np; int to, sc;
    if (!name) return p->q.bad;
    if (sq_take(&p->q, "(")) { do if (qp_type(p, &to, &sc)) return p->q.bad; while (sq_take(&p->q, ",")); if (qp_want(p, ")")) return p->q.bad; }
    if (qp_want(p, "as")) return p->q.bad;
    const uint64_t at = p->in.at;
    if (qm_rest(p)) return p->q.bad;
    const uint64_t end = p->q.t == SQ_END ? n : p->in.at - 1; char *text = vu_dup(sql + at, (size_t)(end - at)), e[600];
    int rc = vdb_sql_check(text, &np, e, sizeof e);
    if (rc) { free(text); return QR_NO(rc, "%s", e); }
    QHeld **h = qm_find(r->d, name, 0);
    if (*h) { free(text); return QR_NO(VU_E_EXISTS, "there is a prepared command '%s' already", name); }
    QHeld *x = (QHeld *)edit_xcalloc(sizeof *x); x->name = v9_strdup(name); x->sql = text; x->next = *h; *h = x;
    return VU_OK;
}
static int qm_execute(QRun *r, Qp *p, VdbResult *s) {                 /* EXECUTE name [(values)] */
    const char *name = qp_name(p); XE **v = NULL; uint32_t n = 0; VdbCell *c = NULL; VdbResult *o = NULL; int rc;
    if (!name) return p->q.bad;
    if (sq_take(&p->q, "(")) { do { if (qp_more(p, &v, n, sizeof *v) || !(v[n] = qp_expr(p))) return p->q.bad; n++; } while (sq_take(&p->q, ",")); if (qp_want(p, ")")) return p->q.bad; }
    if (qp_end(p, 0)) return p->q.bad;
    const QHeld *h = *qm_find(r->d, name, 0); if (!h) return QR_NO(VU_E_NOTFOUND, "there is no prepared command '%s'", name);
    if ((rc = qm_cells(r, v, n, &c)) || (rc = vdb_exec(r->d, h->sql, c, n, NULL, &o, r->err, r->errlen))) return rc;
    const VdbResult was = *s; *s = *o; *o = was; r->mem = &s->mem;    /* the caller frees s; what this command needed goes with o */
    vdb_result_free(o);
    return VU_OK;
}
static int qm_cursor(QRun *r, Qp *p, VdbResult *s) {                  /* DECLARE name [SCROLL] CURSOR [WITH HOLD] FOR SELECT .. : its rows are worked out now */
    const char *name = qp_name(p); Vdb *d = r->d; (void)s;
    if (!name) return p->q.bad;
    if (sq_take(&p->q, "no")) { if (qp_want(p, "scroll")) return p->q.bad; } else { sq_take(&p->q, "insensitive"); sq_take(&p->q, "scroll"); }
    if (qp_want(p, "cursor") || ((sq_take(&p->q, "with") || sq_take(&p->q, "without")) && qp_want(p, "hold")) || qp_want(p, "for")) return p->q.bad;
    QSel *q = qp_select(p);
    if (!q || qp_end(p, 0)) return p->q.bad;
    if (p->nparam) return QR_NO(VU_E_ARG, "a cursor takes no parameters");
    if (*qm_find(d, name, 1)) return QR_NO(VU_E_EXISTS, "there is a cursor '%s' already", name);
    VdbResult *o = qm_result(); o->mem.max = r->mem->max; QRun in = *r; in.mem = &o->mem; int mine = 0, rc = VU_OK;
    if (!d->in) { rc = vdb_begin(d, 0, r->err, r->errlen); mine = !rc; }
    if (!rc && !(rc = qn_plan(&in, q, NULL, NULL))) rc = qx_run(&in, q, NULL, &o->mem, &o->rows);
    if (mine) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    if (rc) { vdb_result_free(o); return rc; }
    const QPlan *pl = (const QPlan *)q->plan; const char **v = (const char **)xm_get(&o->mem, (pl->nout + 1ull) * sizeof *v);
    for (uint32_t k = 0; k < pl->nout && v; k++) { const size_t n = strlen(pl->name[k]) + 1; char *z = (char *)xm_get(&o->mem, n); if (z) memcpy(z, pl->name[k], n); v[k] = z ? z : ""; }      /* the names lie in the memory of this command */
    o->name = v; o->ncol = v ? pl->nout : 0;
    QHeld *x = (QHeld *)edit_xcalloc(sizeof *x); x->name = v9_strdup(name); x->res = o; QSession *ss = qm_session(d); x->next = ss->held; ss->held = x;
    return VU_OK;
}
static int qm_fetch(QRun *r, Qp *p, int move, VdbResult *s) {         /* FETCH [NEXT | PRIOR | FIRST | LAST | ABSOLUTE n | RELATIVE n | [FORWARD | BACKWARD] [n | ALL]] [FROM | IN] name */
    Sq *q = &p->q; int64_t n = 1, to = 0; int way = 1, abs = 0, one = 1;
    if (sq_take(q, "next")) {} else if (sq_take(q, "prior")) way = -1; else if (sq_take(q, "first")) { abs = 1; to = 1; } else if (sq_take(q, "last")) { abs = 1; to = -1; }
    else if (sq_take(q, "absolute") || sq_take(q, "relative")) { abs = sq_is(q, "absolute") ? 1 : 2; const int neg = sq_take(q, "-"); if ((to = qp_whole(p)) < 0) return q->bad; if (neg) to = -to; }
    else {
        const int f = sq_take(q, "forward"), b = !f && sq_take(q, "backward"); if (b) way = -1;
        sq_next(q); q->back = 1;
        if (sq_is(q, "all")) { sq_next(q); n = INT64_MAX; one = 0; } else if (q->t == SQ_NUM || sq_is(q, "-")) { if (sq_take(q, "-")) way = -way; if ((n = qp_whole(p)) < 0) return q->bad; one = 0; }
    }
    if (!sq_take(q, "from")) sq_take(q, "in");
    const char *name = qp_name(p); if (!name || qp_end(p, 0)) return q->bad;
    QHeld *h = *qm_find(r->d, name, 1); if (!h) return QR_NO(VU_E_NOTFOUND, "there is no cursor '%s'", name);
    const int64_t all = (int64_t)h->res->rows.n; int64_t a = 0, m = 0; (void)one;      /* rows a .. a + m, counted from 1, in the direction of way */
    if (abs) { const int64_t at = abs == 2 ? h->at + to : to < 0 ? all + 1 + to : to; h->at = at < 0 ? 0 : at > all ? all + 1 : at; a = h->at; m = a >= 1 && a <= all; }
    else if (way > 0) { a = h->at + 1; m = a > all ? 0 : n > all - a + 1 ? all - a + 1 : n; h->at = n > m ? all + 1 : h->at + m; }
    else { a = h->at - 1; m = a < 1 ? 0 : n > a ? a : n; h->at = n > m ? 0 : h->at - m; }
    if (move) { s->changed = (uint64_t)m; return VU_OK; }
    int rc = qs_head(r, s, h->res->ncol, h->res->name);
    XCtx c; memset(&c, 0, sizeof c); c.mem = r->mem; c.err = r->err; c.errlen = r->errlen;
    for (uint32_t k = 0; k < s->ncol && !rc; k++) if (!(s->name[k] = (const char *)qs_text(r, h->res->name[k]).v.p)) rc = QR_BIG();
    for (int64_t k = 0; k < m && !rc; k++) {
        const XVal *v = h->res->rows.v + (uint64_t)(a - 1 + way * k) * h->res->rows.w; XVal *x = qs_row(r, s); if (!x) { rc = QR_BIG(); break; }
        for (uint32_t z = 0; z < s->ncol && !rc; z++) if (!xv_long(&v[z])) x[z] = v[z]; else if (xv_copy(&c, v[z].t, v[z].v.p, v[z].n, &x[z])) rc = c.code;
    }
    return rc;
}
static int qm_wal(Vdb *d) { WJBuf b = {0}; WJDoc j; char e[300]; int on = 0; wj_init(&j); if (!vdb_state(d, &b, e, sizeof e)) { const int64_t w = ov_get(&j, wj_parse(&j, b.p, b.n), "wal"); on = w >= 0 && j.node[w].t != WJ_NULL && j.node[w].t != WJ_FALSE; } wj_free(&j); free(b.p); return on; }
static const char *const qm_words[] = {"database", "statement_timeout", "memory_limit", "wal", "read_only", "version"};
static XVal qm_value(QRun *r, int k) {
    Vdb *d = r->d; char t[40]; const QSession *s = qm_session(d);
    switch (k) {
    case 0: return qs_text(r, d->use ? d->use : ""); case 1: snprintf(t, sizeof t, "%ums", s->wait); return qs_text(r, s->wait ? t : "0"); case 2: snprintf(t, sizeof t, "%lluMB", VU_U((d->mem_max ? d->mem_max : 256ull << 20) >> 20)); return qs_text(r, t);
    case 3: return qs_text(r, qm_wal(d) ? "on" : "off"); case 4: return qs_text(r, d->o.read_only || (d->in && d->only) ? "on" : "off"); default: return qs_text(r, VCOL_RELEASE);
    }
}
static int qm_show(QRun *r, Qp *p, VdbResult *s) {                    /* SHOW ALL, SHOW name; the word was read */
    static const char *const h[] = {"name", "value"}; int k = 0, rc;
    if (sq_is(&p->q, "all")) { if (qp_end(p, 0)) return p->q.bad; if ((rc = qs_head(r, s, 2, h))) return rc; for (; k < 6; k++) { XVal *x = qs_row(r, s); if (!x) return QR_BIG(); x[0] = qs_text(r, qm_words[k]); x[1] = qm_value(r, k); } return VU_OK; }
    while (k < 6 && !sq_is(&p->q, qm_words[k])) k++;
    if (k == 6) { QP_NO("SHOW '%.60s' is not supported", qp_here(p)); return p->q.bad; }
    if (qp_end(p, 0)) return p->q.bad;
    if ((rc = qs_head(r, s, 1, &qm_words[k]))) return rc;
    XVal *x = qs_row(r, s); if (!x) return QR_BIG(); *x = qm_value(r, k);
    return VU_OK;
}
static int qm_set(QRun *r, Qp *p, int reset) {                        /* SET name = value; RESET name */
    Sq *q = &p->q; Vdb *d = r->d; int k = 0; char v[80] = ""; double n = 0; char *e = v;
    if (!sq_take(q, "session")) sq_take(q, "local");
    const char *w = qp_name(p); if (!w) return q->bad;
    if (reset && !strcmp(w, "all")) { if (qp_end(p, 0)) return q->bad; qm_session(d)->wait = 0; d->mem_max = 0; return VU_OK; }
    if (!strcmp(w, "search_path") || !strcmp(w, "schema")) k = 0; else while (k < 6 && strcmp(w, qm_words[k])) k++;
    if (k >= 4) return QR_NO(k == 6 ? VU_E_NOTFOUND : VU_E_ARG, k == 6 ? "there is no setting '%s': SHOW ALL lists them" : "'%s' cannot be set", w);
    if (!reset) { if (!sq_take(q, "=") && qp_want(p, "to")) return q->bad; sq_next(q); if (q->t == SQ_END || q->t == SQ_SIGN || q->s.n >= sizeof v) return QR_NO(VU_E_ARG, "a value was expected for '%s'", w); snprintf(v, sizeof v, "%s", (const char *)q->s.p); }
    if (qp_end(p, 0)) return q->bad;
    n = strtod(v, &e); while (*e == ' ') e++;
    if (k == 0) { if (reset) return QR_NO(VU_E_ARG, "USE names the database"); if (d->in) return QR_NO(VU_E_ARG, "the database cannot change inside a transaction"); return vdb_use(d, v, r->err, r->errlen); }
    if (k == 1) { const double by = !*e || !strcasecmp(e, "ms") ? 1 : !strcasecmp(e, "s") ? 1000 : !strcasecmp(e, "min") ? 60000 : -1; if (!reset && (e == v || by < 0 || n < 0 || n * by > 4e9)) return QR_NO(VU_E_ARG, "statement_timeout is a time such as 500, '30s' or '2min'"); qm_session(d)->wait = reset ? 0 : (uint32_t)(n * by); return VU_OK; }
    if (k == 2) { const double by = !*e ? 1 : !strcasecmp(e, "kB") ? 1024 : !strcasecmp(e, "MB") ? 1048576 : !strcasecmp(e, "GB") ? 1073741824 : -1; if (!reset && (e == v || by < 0 || n * by < 65536 || n * by > 1e15)) return QR_NO(VU_E_ARG, "memory_limit is a size such as '512MB'"); d->mem_max = reset ? 0 : (uint64_t)(n * by); return VU_OK; }
    if (reset) return QR_NO(VU_E_ARG, "wal is a property of the file: SET wal = on or off");
    if (strcasecmp(v, "on") && strcasecmp(v, "off") && strcmp(v, "1") && strcmp(v, "0")) return QR_NO(VU_E_ARG, "wal is on or off");
    if (d->in) return QR_NO(VU_E_ARG, "wal cannot change inside a transaction");
    return vdb_wal(d, !strcasecmp(v, "on") || !strcmp(v, "1"), r->err, r->errlen);
}

/* ================================================================ 8. COPY: rows from and to files of CSV or lines of JSON */

typedef struct { int json, head; char sep, quote; char null[24]; } QCopy;
static int qm_options(Qp *p, QCopy *o) {                              /* [WITH] (FORMAT csv, HEADER, DELIMITER ';', QUOTE '"', NULL '') or WITH CSV HEADER */
    Sq *q = &p->q; int in; o->sep = ','; o->quote = '"';
    sq_take(q, "with"); in = sq_take(q, "(");
    for (;;) {
        if (sq_take(q, "format")) { sq_next(q); if (sq_is(q, "json") || (q->t == SQ_STR && ieq(q->s.p, q->s.n, "json"))) o->json = 1; else if (!sq_is(q, "csv") && !(q->t == SQ_STR && ieq(q->s.p, q->s.n, "csv"))) return QP_NO("COPY knows the formats csv and json, not '%.60s'", qp_here(p)); }
        else if (sq_take(q, "csv")) {} else if (sq_take(q, "json")) o->json = 1;
        else if (sq_take(q, "header")) { o->head = 1; if (sq_take(q, "false") || sq_take(q, "off")) o->head = 0; else if (!sq_take(q, "true")) sq_take(q, "on"); }
        else if (sq_take(q, "delimiter") || sq_take(q, "quote")) { const int d = sq_is(q, "delimiter"); const char *t = qp_text(p); if (!t) return -1; if (strlen(t) != 1) return QP_NO("this must be one character"); if (d) o->sep = *t; else o->quote = *t; }
        else if (sq_take(q, "null")) { const char *t = qp_text(p); if (!t) return -1; if (strlen(t) >= sizeof o->null) return QP_NO("the text for null is too long"); strcpy(o->null, t); }
        else break;
        if (in && !sq_take(q, ",")) break;
    }
    return in ? qp_want(p, ")") : q->bad ? -1 : 0;
}
static int qm_field(FILE *f, const QCopy *o, WJBuf *b, int *quoted) {   /* the next field of a line -> 0 another one follows, 1 the line ends, 2 the file ends (with nothing), -1 a quote is open */
    int c = getc(f); b->n = 0; *quoted = 0;
    if (c == EOF) return 2;
    for (;; c = getc(f)) {
        if (c == o->quote && !b->n && !*quoted) {
            *quoted = 1;
            for (;;) { c = getc(f); if (c == EOF) return -1; if (c == o->quote) { c = getc(f); if (c != o->quote) break; } const uint8_t u = (uint8_t)c; wjb_put(b, &u, 1); }
        }
        if (c == o->sep) return 0;
        if (c == '\r') { const int d = getc(f); if (d != '\n' && d != EOF) ungetc(d, f); return 1; }
        if (c == '\n' || c == EOF) return 1;
        const uint8_t u = (uint8_t)c; wjb_put(b, &u, 1);
    }
}
static void qm_out(FILE *f, const QCopy *o, const char *p, uint64_t n) {
    int need = n == strlen(o->null) && !memcmp(p, o->null, (size_t)n);  /* a text that would be read as null */
    for (uint64_t k = 0; k < n && !need; k++) need = p[k] == o->sep || p[k] == o->quote || p[k] == '\n' || p[k] == '\r';
    if (!need) { fwrite(p, 1, (size_t)n, f); return; }
    putc(o->quote, f); for (uint64_t k = 0; k < n; k++) { if (p[k] == o->quote) putc(o->quote, f); putc(p[k], f); } putc(o->quote, f);
}
static int qm_batch(QRun *r, const char *tab, const char **col, uint32_t w, XMem *m, XVal *v, uint32_t rows, uint64_t line, VdbResult *s) {
    QRun in = *r; in.mem = m; QCmd c; QSel q; VdbResult one; memset(&c, 0, sizeof c); memset(&q, 0, sizeof q); memset(&one, 0, sizeof one);
    XE *e = (XE *)qr_get(&in, (uint64_t)rows * w * sizeof *e + 1), **l = (XE **)qr_get(&in, (uint64_t)rows * w * sizeof *l + 1);
    if (!e || !l || !(q.rows = (XE ***)qr_get(&in, rows * sizeof *q.rows))) return QR_BIG();
    for (uint64_t k = 0; k < (uint64_t)rows * w; k++) { e[k].op = XO_CONST; e[k].v = v[k]; l[k] = &e[k]; }
    for (uint32_t k = 0; k < rows; k++) q.rows[k] = l + (uint64_t)k * w;
    q.nrows = rows; q.width = w; c.what = QC_INSERT; c.tab = tab; c.col = col; c.ncol = w; c.q = &q;
    const int rc = qc_insert(&in, &c, &one, 0);
    if (rc) { char why[600]; snprintf(why, sizeof why, "%s", r->err); return QR_NO(rc, "up to line %llu: %s", VU_U(line), why); }
    s->changed += one.changed; if (one.last_id) s->last_id = one.last_id;
    return VU_OK;
}
static int qm_copy_in(QRun *r, const char *tab, const char **col, uint32_t w, const QCopy *o, FILE *f, VdbResult *s) {
    enum { BATCH = 4096 }; int rc = VU_OK, end = 0, quoted; uint64_t line = 0; WJBuf b = {0}; QTab t; char **own = NULL; uint32_t nown = 0;
    if ((rc = qw_tab(r, tab, &t))) return rc;
    if (o->head && !o->json && !w) {                                  /* the first line says which columns these are */
        int z; do { z = qm_field(f, o, &b, &quoted); if (z == 2 || z < 0) break; own = (char **)conv_xrealloc(own, (nown + 1ull) * sizeof *own); own[nown++] = vu_dup(b.p ? (const void *)b.p : "", (size_t)b.n); } while (!z);
        col = (const char **)own; w = nown; line = 1;
    } else if (o->head && !o->json) { while (!qm_field(f, o, &b, &quoted)) {} line = 1; }
    const char **all = NULL;
    if (!w) { all = (const char **)edit_xcalloc((t.c.n + 1ull) * sizeof *all); for (uint32_t k = 0; k < t.c.n; k++) all[k] = t.c.f[k].name; col = all; w = t.c.n; }
    while (!rc && !end) {
        XMem m = {0}; m.max = r->mem->max; uint32_t n = 0; XVal *v = (XVal *)xm_get(&m, (uint64_t)BATCH * w * sizeof *v); XCtx c; memset(&c, 0, sizeof c); c.mem = &m; c.err = r->err; c.errlen = r->errlen;
        if (!v) rc = QR_BIG();
        while (!rc && n < BATCH) {
            XVal *x = v + (uint64_t)n * w; line++;
            if (o->json) {
                int ch, any = 0; b.n = 0; while ((ch = getc(f)) != EOF && ch != '\n') { const uint8_t u = (uint8_t)ch; any |= !isspace(ch); wjb_put(&b, &u, 1); }
                if (!any) { if (ch == EOF) { end = 1; break; } continue; }
                WJDoc j; wj_init(&j); const int64_t top = wj_parse(&j, b.p, b.n);
                if (top < 0 || j.node[top].t != WJ_OBJ) rc = QR_NO(VU_E_DATA, "line %llu is not a JSON object", VU_U(line));
                for (uint32_t k = 0; k < w && !rc; k++) { const XStep st = {col[k], (uint32_t)strlen(col[k]), 0, 0}; const int64_t y = xj_step(&j, top, &st); if (y < 0) { x[k] = xv_null(); x[k].sc = QV_DEFAULT; continue; } XVal z; xj_val(&j, y, &z); if (j.node[y].t >= WJ_ARR ? xj_give(&c, &j, y, 0, &z) : xv_long(&z) && xv_copy(&c, z.t, z.v.p, z.n, &z)) rc = c.code; x[k] = z; }
                wj_free(&j);
            } else {
                int z = 0; uint32_t k = 0;
                for (; !z; k++) {
                    z = qm_field(f, o, &b, &quoted);
                    if (z == 2) break;
                    if (z < 0) { rc = QR_NO(VU_E_DATA, "line %llu: a quote is not closed", VU_U(line)); break; }
                    if (z == 1 && !k && !b.n && !quoted && w > 1) { k = 0; break; }      /* an empty line */
                    if (k >= w) { rc = QR_NO(VU_E_DATA, "line %llu has more than %u fields", VU_U(line), w); break; }
                    if (!quoted && b.n == strlen(o->null) && !memcmp(b.p ? (const void *)b.p : "", o->null, (size_t)b.n)) x[k] = xv_null();
                    else if (!wj_utf8(b.p, b.n)) { rc = QR_NO(VU_E_DATA, "line %llu is not UTF-8", VU_U(line)); break; }
                    else if (xv_copy(&c, XV_TEXT, b.p, b.n, &x[k])) { rc = c.code; break; }
                }
                if (rc) break;
                if (z == 2) { end = 1; break; }
                if (!k) continue;
                if (k < w) { rc = QR_NO(VU_E_DATA, "line %llu has %u fields, not %u", VU_U(line), k, w); break; }
            }
            if (!rc) n++;
        }
        if (!rc && n) rc = qm_batch(r, tab, col, w, &m, v, n, line, s);
        if (!rc) rc = qr_stop(r);
        xm_free(&m);
    }
    for (uint32_t k = 0; k < nown; k++) free(own[k]);
    free(own); free(all); free(b.p); vu_schema_free(&t.c);
    return rc;
}
static int qm_copy(QRun *r, Qp *p, VdbResult *s) {                    /* COPY t [(a, b)] FROM 'file', COPY t | (SELECT ..) TO 'file' */
    Sq *q = &p->q; const char *tab = NULL, **col = NULL, *path; uint32_t w = 0; QSel *sel = NULL; QCopy o; memset(&o, 0, sizeof o); Vdb *d = r->d; int in = 0, mine = 0, rc = VU_OK;
    if (sq_take(q, "(")) { if (!(sel = qp_select(p)) || qp_want(p, ")")) return q->bad; } else if (!(tab = qp_tab(p)) || (qp_look(p, "(") && qp_names(p, &col, &w))) return q->bad;
    if (tab && sq_take(q, "from")) in = 1; else if (qp_want(p, "to")) return q->bad;
    if (sq_take(q, "stdin") || sq_take(q, "stdout")) return QR_NO(VU_E_UNSUPPORTED, "COPY needs a file: a program hands rows over with parameters");
    if (!(path = qp_text(p)) || qm_options(p, &o) || qp_end(p, 0)) return q->bad;
    if (d->no_files) return QR_NO(VU_E_PERM, "commands that name files are not allowed here");
    if (d->trial) return QR_NO(VU_E_UNSUPPORTED, "a test run writes and reads no other files");
    if (d->in && d->only && in) return QR_NO(VU_E_PERM, "the transaction is READ ONLY");
    if (!in && tab) {                                                 /* the rows of a table: SELECT its columns */
        if (!(sel = (QSel *)qr_get(r, sizeof *sel)) || !(sel->from = (QFrom *)qr_get(r, sizeof *sel->from)) || !(sel->out = (QOut *)qr_get(r, (w + 1ull) * sizeof *sel->out))) return QR_BIG();
        sel->from[0].name = tab; sel->nfrom = 1; sel->nout = w ? w : 1; if (!w) sel->out[0].star = 1;
        for (uint32_t k = 0; k < w; k++) { QName *n = (QName *)qr_get(r, sizeof *n); XE *e = (XE *)qr_get(r, sizeof *e); if (!n || !e) return QR_BIG(); n->col = col[k]; e->op = XO_COL; e->own = n; e->at = UINT32_MAX; sel->out[k].e = e; }
    }
    if (!d->in) { if ((rc = vdb_begin(d, in, r->err, r->errlen))) return rc; mine = 1; }
    if (!in && ((rc = qn_plan(r, sel, NULL, NULL)) || (rc = qx_run(r, sel, NULL, r->mem, &s->rows)))) { if (mine) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); } return rc; }
    FILE *f = v9_fopen(path, in ? "rb" : "wb");
    if (!f) rc = QR_NO(VU_E_IO, "%s: %s", path, strerror(errno));
    else if (in) rc = qm_copy_in(r, tab, col, w, &o, f, s);
    else {
        const QPlan *pl = (const QPlan *)sel->plan; s->name = pl->name; s->ncol = pl->nout;
        if (o.head && !o.json) { for (uint32_t k = 0; k < pl->nout; k++) { if (k) putc(o.sep, f); qm_out(f, &o, pl->name[k], strlen(pl->name[k])); } putc('\n', f); }
        for (uint64_t y = 0; y < s->rows.n && !rc; y++) {
            if (o.json) { WJBuf b = {0}; vu_s(&b, "{"); XCtx c; XMem m = {0}; memset(&c, 0, sizeof c); c.mem = &m; c.err = r->err; c.errlen = r->errlen; for (uint32_t k = 0; k < pl->nout && !rc; k++) { if (k) vu_s(&b, ","); wj_quote((const uint8_t *)pl->name[k], strlen(pl->name[k]), 0, &b); vu_s(&b, ":"); if (xj_put(&c, &s->rows.v[y * s->rows.w + k], &b)) rc = c.code; } vu_s(&b, "}\n"); fwrite(b.p, 1, (size_t)b.n, f); free(b.p); xm_free(&m); continue; }
            for (uint32_t k = 0; k < pl->nout; k++) {
                const VdbCell *c = vdb_result_cell(s, y, k); if (k) putc(o.sep, f);
                if (!c || c->type == VDB_T_NULL) { fputs(o.null, f); continue; }
                if (c->type == VDB_T_BYTES) { fputs("\\x", f); for (uint64_t z = 0; z < c->n; z++) fprintf(f, "%02x", (uint8_t)c->p[z]); } else qm_out(f, &o, c->p, c->n);
            }
            putc('\n', f);
        }
        s->changed = s->rows.n; s->ncol = 0; memset(&s->rows, 0, sizeof s->rows);
    }
    if (f && ((in && ferror(f)) || fclose(f)) && !rc) rc = QR_NO(VU_E_IO, "%s: %s", path, strerror(errno));
    if (in && !rc) rc = tg_flush(d, 0, r->err, r->errlen);
    if (mine) { if (in && !rc) rc = vdb_commit(d, r->err, r->errlen); if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); } }
    return rc;
}

/* ================================================================ 9. sequences and materialized views: tables with a note */

/* {"what":{name:..}} in the note of the database. val NULL: out. with: 1 it must be there, 0 it must not, -1 as it is */
static int qm_note(QRun *r, const char *what, const char *name, const char *val, uint64_t n, int with, WJBuf *had) {
    Vdb *d = r->d; WJBuf note = {0}, all = {0}, o = {0}; WJDoc j; wj_init(&j); int rc = vdb_note_get(d, NULL, &note, NULL, r->err, r->errlen);
    if (rc < 0) { free(note.p); return rc; }
    if (!rc) { note.n = 0; vu_s(&note, "{}"); }
    rc = VU_OK; r->err[0] = 0;
    const int64_t w = ov_get(&j, wj_parse(&j, note.p, note.n), what), x = w >= 0 ? ov_get(&j, w, name) : -1;
    if (with == 1 && x < 0) rc = QR_NO(VU_E_NOTFOUND, "there is no '%s' of this kind", name);
    if (had && x >= 0) wj_dump(&j, (uint64_t)x, 0, had);
    if (!rc && (val || with == -1)) {
        if (w >= 0) wj_dump(&j, (uint64_t)w, 0, &o); else vu_s(&o, "{}");
        vj_set(o.p, o.n, name, val, n, &all); qd_put(&note, what, (const char *)all.p, all.n); wjb_put(&note, "", 1);
        rc = vdb_note_set(d, NULL, (const char *)note.p, r->err, r->errlen);
    }
    wj_free(&j); free(note.p); free(all.p); free(o.p);
    return rc;
}
static int qm_sequence(QRun *r, Qp *p, int drop, VdbResult *s) {      /* CREATE SEQUENCE name [START [WITH] n], DROP SEQUENCE name: a table with one column that counts */
    const int is = qp_if(p, !drop); const char *name = qp_tab(p); int64_t start = 1; Vdb *d = r->d; int rc;
    if (!name) return p->q.bad;
    if (!drop && sq_take(&p->q, "start")) { sq_take(&p->q, "with"); if ((start = qp_whole(p)) < 1) return p->q.bad ? p->q.bad : QR_NO(VU_E_ARG, "a sequence starts at 1 or later"); }
    if (qp_end(p, 0)) return p->q.bad;
    char *was = qd_enter(r, &name);
    if (drop) { rc = qm_note(r, "sequences", name, NULL, 0, 1, NULL); if (!rc && !(rc = vdb_drop(d, name, r->err, r->errlen))) rc = qm_note(r, "sequences", name, NULL, 0, -1, NULL); if (rc == VU_E_NOTFOUND && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "there is no sequence '%s'", name); } }
    else {
        const int64_t v = start - 1; W5In in; memset(&in, 0, sizeof in); in.name = (const uint8_t *)"value"; in.name_len = 5; in.kind = W5I_NUMBERS; in.nk = 'i'; in.nw = 8; in.values = &v; in.rows = 1;
        static const char body[] = "{\"key\":[\"value\"]}"; VdbTable t = {.name = name, .cols = &in, .ncols = 1, .storage = "{\"layout\":\"contiguous\"}"}; t.block.form = VDB_SQL; t.block.body = (char *)(uintptr_t)body; t.block.len = sizeof body - 1;
        rc = vdb_create(d, &t, r->err, r->errlen);
        if (rc == VU_E_EXISTS && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "'%s' is there already", name); } else if (!rc) rc = qm_note(r, "sequences", name, "{}", 2, 0, NULL);
    }
    d->use = was;
    return rc;
}
/* nextval('s'), currval('s'). Numbers that were given out are not taken back, whatever becomes of the transaction */
static int qm_number(XCtx *c, const XE *e, XVal *out) {
    QRun *r = (QRun *)c->run; XVal v, t; QSession *s = qm_session(r->d); const int next = ((const QOuter *)e->own)->how == QS_NEXT;
    if (x_eval(c, e->a[0], &v) || x_text(c, &v, &t)) return -1;
    if (!next) { if (!s->seq || strcmp(s->seq, (const char *)t.v.p)) return x_no(c, VU_E_ARG, "currval: nextval('%.60s') was not the last one here", (const char *)t.v.p); *out = xv_int(s->last); return 0; }
    if (r->d->o.read_only || (r->d->in && r->d->only)) return x_no(c, VU_E_PERM, "nextval writes: this may only read");
    const char *name = (const char *)t.v.p; char *was = qd_enter(r, &name); WJBuf had = {0};
    int rc = qm_note(r, "sequences", name, NULL, 0, 1, &had); free(had.p);
    if (!rc) rc = vdb_next_id(r->d, name, "value", 1, &s->last, r->err, r->errlen);
    r->d->use = was;
    if (rc) { c->code = rc; return -1; }
    if (!s->seq || strcmp(s->seq, (const char *)t.v.p)) { free(s->seq); s->seq = v9_strdup((const char *)t.v.p); }
    *out = xv_int(s->last);
    return 0;
}
static int qm_again(Vdb *d, const char *sql, char *err, size_t errlen) { VdbResult *o = NULL; const int rc = vdb_exec(d, sql, NULL, 0, NULL, &o, err, errlen); vdb_result_free(o); return rc; }
static int qm_mat(QRun *r, Qp *p, const char *sql, uint64_t n, int what, VdbResult *s) {      /* 0 CREATE, 1 REFRESH, 2 DROP MATERIALIZED VIEW: a table with the rows, and the command they come from */
    const int is = what != 1 && qp_if(p, !what); const char *name = qp_tab(p), *whole = name; WJBuf cmd = {0}, one = {0}, had = {0}; Vdb *d = r->d; int rc;
    if (!name) return p->q.bad;
    if (!what) {
        if (qp_want(p, "as")) return p->q.bad;
        const uint64_t at = p->in.at; if (qm_rest(p)) return p->q.bad;
        const uint64_t end = p->q.t == SQ_END ? n : p->in.at - 1;
        vu_s(&cmd, "CREATE TABLE "); qm_quote(whole, &cmd); vu_s(&cmd, " AS "); wjb_put(&cmd, sql + at, end - at); wjb_put(&cmd, "", 1); wj_quote((const uint8_t *)sql + at, end - at, 0, &one);
    } else if (qp_end(p, 0)) return p->q.bad;
    char *was = qd_enter(r, &name); char e[8];
    rc = what ? qm_note(r, "materialized", name, NULL, 0, 1, &had) : VU_OK;
    d->use = was;
    if (!what) { if (!(rc = qm_again(d, (const char *)cmd.p, r->err, r->errlen))) { qd_enter(r, &whole); rc = qm_note(r, "materialized", whole, (const char *)one.p, one.n, 0, NULL); d->use = was; } else if (rc == VU_E_EXISTS && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "'%s' is there already", whole); } }
    else if (rc == VU_E_NOTFOUND && is) { rc = VU_OK; r->err[0] = 0; qs_say(s, "there is no materialized view '%s'", name); }
    else if (!rc && what == 2) { qd_enter(r, &whole); if (!(rc = vdb_drop(d, whole, r->err, r->errlen))) rc = qm_note(r, "materialized", whole, NULL, 0, -1, NULL); d->use = was; }
    else if (!rc) {
        WJDoc j; wj_init(&j); char *q = vj_dup(&j, wj_parse(&j, had.p, had.n)); wj_free(&j); WJBuf del = {0};
        vu_s(&del, "DELETE FROM "); qm_quote(whole, &del); wjb_put(&del, "", 1);
        vu_s(&cmd, "INSERT INTO "); qm_quote(whole, &cmd); vu_s(&cmd, " "); vu_s(&cmd, q ? q : ""); wjb_put(&cmd, "", 1);
        if (!(rc = vdb_begin(d, 1, r->err, r->errlen))) { if (!(rc = qm_again(d, (const char *)del.p, r->err, r->errlen)) && !(rc = qm_again(d, (const char *)cmd.p, r->err, r->errlen))) rc = vdb_commit(d, r->err, r->errlen); if (d->in) vdb_rollback(d, NULL, e, sizeof e); }
        free(q); free(del.p);
    }
    free(cmd.p); free(one.p); free(had.p);
    return rc;
}
#endif
