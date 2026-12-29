/* lock.c: SELECT .. FOR UPDATE and FOR SHARE. The rows of the answer are locked (db/sql/rows.c) before LIMIT counts them, so that SKIP LOCKED gives the next free ones. A row may have
 * been changed between the begin of the transaction and its lock: vdb_exec looks again, in the state of now, until no new lock was needed. sql/query.c includes this. */

typedef struct { QItem *it; QTab t; uint64_t base, *place; uint8_t *done; W5Many **s; int all; } QLock;      /* place: of the rows of the item that were asked for (done). all: the whole table is locked */
static int qr_place(QRun *r, QLock *l, const uint64_t *rows, uint64_t n) {
    uint64_t *no = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8), *to = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8), *out = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8); int rc = VU_OK;
    for (uint32_t z = 0; z < l->it->npart && !rc; z++) {
        uint64_t m = 0;
        for (uint64_t k = 0; k < n; k++) if (rows[k] != UINT64_MAX && l->it->in[rows[k]] == z && !l->done[rows[k]]) { l->done[rows[k]] = 1; no[m] = l->it->no[rows[k]]; to[m++] = rows[k]; }
        if (!m || (!l->s[z] && (rc = qx_open(r, l->it, z, &l->s[z])))) continue;
        rc = rl_places(l->s[z], l->t.ru, &l->t.c, l->base, no, m, out, r->err, r->errlen);
        for (uint64_t k = 0; k < m && !rc; k++) l->place[to[k]] = out[k];
    }
    free(no); free(to); free(out);
    return rc;
}
/* can the transaction go on in the state of now? Not if it has changed something or was asked to see one state only */
static int qr_can(const Vdb *d) { return !(d->nchg || d->nsave || d->still || d->live || d->only || (d->temp && (d->temp->nchg || d->temp->live))); }
/* qx_run for a query with FOR UPDATE or FOR SHARE, also one inside another command */
static int qr_locked(QRun *r, QSel *q, QFrame *up, XMem *m, QRows *out) {
    int fresh = 0; Vdb *d = r->d; uint64_t skip, most, left; uint32_t nl = 0; QLock l[8]; memset(l, 0, sizeof l);
    if (q->set || q->nrows || q->gen || q->distinct || q->non) return QR_NO(VU_E_ARG, "FOR UPDATE and FOR SHARE need rows of tables: not with UNION, VALUES or DISTINCT");
    int rc = VU_OK;
    const QPlan *p = (const QPlan *)q->plan;
    if (p->grouped || p->nwin) return QR_NO(VU_E_ARG, "FOR UPDATE and FOR SHARE need rows of tables: not with GROUP BY, aggregates or window functions");
    XVal *row = (XVal *)xm_get(m, ((uint64_t)p->ncol + 1) * sizeof *row); QFrame f = {p, row, NULL, up}; QTup tup; memset(&tup, 0, sizeof tup);
    if (!row) return QR_BIG();
    memset(row, 0, ((size_t)p->ncol + 1) * sizeof *row); memset(out, 0, sizeof *out); out->w = p->nout;
    for (uint32_t k = 0; k < q->nof; k++) { int hit = 0; for (uint32_t x = 0; x < p->nit; x++) hit |= qr_same(p->it[x].as, q->of[k]); if (!hit) return QR_NO(VU_E_ARG, "FOR UPDATE OF: there is no table '%s' in the command", q->of[k]); }
    for (uint32_t x = 0; x < p->nit && !rc; x++) {
        QItem *it = &p->it[x]; int want = !q->nof;
        for (uint32_t k = 0; k < q->nof; k++) want |= qr_same(it->as, q->of[k]);
        if (!want) continue;
        const int plain = !it->sub && !it->env && !it->made && it->npart && q->from[x].name;
        if (!plain || it->version) { if (q->nof) rc = QR_NO(VU_E_UNSUPPORTED, "'%s' is no table: its rows cannot be locked", it->as); continue; }
        if (qd_of(r, it->db) != d) continue;                          /* a temporary one: nobody else sees it */
        if (nl == 8) { rc = QR_NO(VU_E_LIMIT, "rows of 8 tables at most can be locked by one command"); break; }
        QLock *o = &l[nl];
        if ((rc = qw_tab(r, q->from[x].name, &o->t))) break;
        nl++; o->it = it; o->base = rl_table(o->t.b, o->t.t); it->number = 1;
        if (!(o->s = (W5Many **)qr_get(r, (uint64_t)it->npart * sizeof *o->s))) rc = QR_BIG(); else memset(o->s, 0, it->npart * sizeof *o->s);
    }
    if (!rc && !nl && !q->nof) for (uint32_t x = 0; x < p->nit; x++) if (p->it[x].sub || p->it[x].env) { rc = QR_NO(VU_E_UNSUPPORTED, "FOR UPDATE and FOR SHARE lock rows of tables, not those of a view or a subquery"); break; }
    if (!rc) rc = qx_limits(r, q, &f, m, &skip, &most);
    if (!rc && q->first && most > 1) most = 1;
    if (!rc) rc = qx_from(r, p, &f, row, m, &tup);
    uint64_t *i = (uint64_t *)edit_xmalloc((size_t)tup.n * 8 + 8), of[256];
    for (uint64_t k = 0; k < tup.n; k++) i[k] = k;
    for (uint32_t x = 0; x < nl; x++) { l[x].place = (uint64_t *)edit_xmalloc((size_t)l[x].it->rows.n * 8 + 8); l[x].done = (uint8_t *)edit_xcalloc((size_t)l[x].it->rows.n + 1); }
    if (!rc && p->norder) {
        QRows o; memset(&o, 0, sizeof o); o.w = p->norder;
        for (uint64_t k = 0; k < tup.n && !rc; k++) { if ((rc = qr_room(r, m, &o))) break; qt_fill(p, qt_at(&tup, k), p->nit, row); XCtx c = qx_ctx(r, &f, m); for (uint32_t z = 0; z < p->norder && !rc; z++) if (x_eval(&c, p->order[z].e, &o.v[o.n * o.w + z])) rc = c.code; o.n++; }
        QSort so = {o.v, o.w, 0, p->norder, p->order, NULL};
        if (!rc) qs_sort(&so, i, tup.n);
    }
    left = most;
    for (uint64_t k = 0; k < tup.n && !rc && left; k++) {
        int free_ = 1;
        if (!(k & 255)) {
            const uint64_t n = tup.n - k < 256 ? tup.n - k : 256;
            if ((rc = qr_stop(r))) break;
            for (uint32_t x = 0; x < nl && !rc; x++) { for (uint64_t z = 0; z < n; z++) of[z] = qt_at(&tup, i[k + z])[l[x].it - p->it]; rc = qr_place(r, &l[x], of, n); }
            if (rc) break;
        }
        const uint64_t *u = qt_at(&tup, i[k]);
        for (uint32_t x = 0; x < nl && !rc && free_; x++) {
            const uint64_t at = u[l[x].it - p->it];
            if (at == UINT64_MAX || l[x].all) continue;
            if (d->nrl >= RL_MANY && q->wait != 2) { rc = rl_take(d, l[x].base, RL_TABLE, q->lock, q->wait, &fresh, l[x].t.name, r->err, r->errlen); l[x].all = !rc; }
            else { rc = rl_take(d, l[x].place[at], 1, q->lock, q->wait, &fresh, l[x].t.name, r->err, r->errlen); if (rc == 1) { free_ = 0; rc = 0; } }
        }
        if (rc || !free_) continue;
        if (skip) { skip--; continue; }
        left--;
        qt_fill(p, u, p->nit, row);
        if ((rc = qr_room(r, m, out))) break;
        XCtx c = qx_ctx(r, &f, m); XVal *to = out->v + out->n++ * out->w;
        for (uint32_t z = 0; z < p->nout && !rc; z++) if (x_eval(&c, p->out[z], to++)) rc = c.code;
    }
    for (uint32_t x = 0; x < nl; x++) { for (uint32_t z = 0; l[x].s && z < l[x].it->npart; z++) if (l[x].s[z]) w5set_close(l[x].s[z]); free(l[x].place); free(l[x].done); vu_schema_free(&l[x].t.c); }
    free(i);
    if (!rc && fresh && r->again && qr_can(d)) { r->renew = 1; rc = QR_NO(VU_E_BUSY, "the command is run again"); }      /* qx_one does it: these rows may have been changed before they were locked */
    return rc;
}
/* the transaction goes on in the state of now, with its locks */
static int qr_renew(Vdb *d, char *err, size_t errlen) {
    d->rlkeep = 1;
    int rc = vdb_rollback(d, NULL, err, errlen);
    d->rlkeep = 0;
    return rc ? rc : vdb_begin(d, 0, err, errlen);
}
