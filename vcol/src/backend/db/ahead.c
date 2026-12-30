/* ahead.c: the images of a change, made before the writers' lock, and transactions that do not fit into memory. Part of db.c (before vdb_change).
 *
 * 1. AHEAD. Encoding and packing takes most of the time of a commit. So it is done from the state that the transaction reads (d->was, d->snap), without any lock, by the same code that would do it
 *    under the lock (enc_ahead, table/edit.c). Under the lock the images are only copied into the file, if they still fit: new rows need the same columns, rules and storage of the table, everything
 *    else the same state of it. Otherwise the change is encoded under the lock, as if nothing had been prepared. All checks of rules, keys and references are made under the lock as before.
 *    If others were faster, the row numbers are moved (vg_move) and the images made again without the lock, three times at most: then the lock is kept, so that everybody gets through.
 * 2. OUT OF MEMORY. From vx_most bytes on the values of waiting changes go into files beside the database: new rows as the images that the commit puts in, new values of old rows and upserts as plain
 *    tables. They are named by tmp_name: encrypted with a protected database, with the rights of it, and deleted when the transaction ends, or by the next program if this one was killed. */

static uint64_t vx_most = 16u << 20;                                  /* tests make it smaller */
#define VA_LEAST (32u << 10)                                          /* below it there is nothing to gain */
#define VA_TRIES 3

static uint64_t va_bytes(const W5Op *op, uint32_t n) {
    uint64_t t = 0;
    for (uint32_t k = 0; k < n; k++) { t += op[k].nrows * 8; for (uint32_t c = 0; op[k].op != W5OP_DELETE && op[k].in && c < op[k].ncols; c++) t += op[k].in[c].rows + (op[k].in[c].rows ? parts_raw(&op[k].in[c]) : 0); }
    return t;
}
/* what new rows depend on: the head of the table without the numbers given out for its rows */
static void va_head(const VrTab *t, WJBuf *o) {
    const uint32_t a = box_g32(t->head), b = box_g32(t->head + 4);
    o->n = 0;
    vj_set(t->head + 8, a, "next", NULL, 0, o); wjb_put(o, t->head + 8 + a, b);
}
static int va_fits(const VAhead *h, const VrTab *t) {
    WJBuf now = {0};
    va_head(t, &now);
    const int yes = h->made && now.n == h->head.n && !memcmp(now.p, h->head.p, now.n) && (h->adds || h->gen == t->gen);
    free(now.p);
    return yes;
}
static void va_free(VAhead *h) { if (!h) return; enc_free(h->made); w5b_keep_free(&h->keep); free(h->op); free(h->head.p); memset(h, 0, sizeof *h); }
/* all rows of these operations as one: under the lock nothing is joined any more */
static int va_join(W5Op *op, uint32_t *n, W5Keep *keep, char *err, size_t errlen) {
    if (*n < 2) return 0;
    for (uint32_t k = 1; k < *n; k++) {
        if (op[k].ncols != op[0].ncols) return 1;
        for (uint32_t c = 0; c < op[0].ncols; c++) if (op[k].in[c].name_len != op[0].in[c].name_len || memcmp(op[k].in[c].name, op[0].in[c].name, op[0].in[c].name_len) || op[k].in[c].kind != op[0].in[c].kind) return 1;
    }
    W5In *in = (W5In *)kalloc(keep, ((size_t)op[0].ncols + 1) * sizeof *in);
    edit_Piece *p = (edit_Piece *)edit_xmalloc(((size_t)*n + 1) * sizeof *p);
    int bad = 0;
    for (uint32_t c = 0; c < op[0].ncols && !bad; c++) {
        uint32_t m = 0;
        for (uint32_t k = 0; k < *n; k++) if (op[k].in[c].rows) p[m++] = (edit_Piece){&op[k].in[c], 0, op[k].in[c].rows};
        if (!m) { in[c] = op[0].in[c]; continue; }
        if (m == 1) in[c] = *p[0].c; else bad = join_in(p, m, &in[c], keep, err, errlen);
    }
    free(p);
    if (bad) return -1;
    op[0].in = in; *n = 1;
    return 0;
}
/* g, snap: the state that the operations are meant for. h stays empty when it is not worth it, or when something is wrong: then the usual way finds the same and says so */
static void vd_ahead(Vdb *d, const VReg *g, const VSnap *snap, const char *db, const char *table, const W5Op *ops, uint32_t n, VKeep v, VAhead *h) {
    char err[400] = ""; const size_t errlen = sizeof err;
    memset(h, 0, sizeof *h);
    if (d->live || d->now || v.keep || !n || enc_ahead || vt_tx || va_bytes(ops, n) < VA_LEAST) return;
    h->adds = 1;
    for (uint32_t k = 0; k < n; k++) { h->adds &= ops[k].op == W5OP_APPEND; if (ops[k].op != W5OP_DELETE && (!ops[k].in || !ops[k].ncols)) return; }
    if (!h->adds && d->o.keep_days) return;                          /* it becomes a version */
    const VSnap *was = vt_snap; EncMade *const made = enc_made; VFaults *const faults = vt_faults; const int calc = vt_calc_ok, code = vt_code, leased = vt_leased, alone = vt_no_companion;
    vt_snap = snap; enc_made = NULL; vt_faults = NULL; vt_leased = d->leased; vt_no_companion = d->o.no_companion;
    VrDb *b; VrTab *t; VRules *r = NULL; VuSchema c = {0}; VPart p = {0};
    char *a = vdb_address(d->file, db, table);
    int rc = vr_need(g, db, table, &b, &t, err, errlen);
    if (!rc) rc = vt_may_write(g, a, t, &r, err, errlen);
    if (!rc) rc = vt_fields(d->file, g, b, t, &c, err, errlen);
    if (!rc) rc = t->parent != VR_NONE || (r->calc && !h->adds && !v.calc) ? -1 : vp_of(t, &p, err, errlen);
    h->op = (W5Op *)edit_xcalloc(((size_t)n + 1) * sizeof *h->op); h->n = n;
    for (uint32_t k = 0; k < n && !rc; k++) {
        W5In *in;
        h->op[k] = ops[k];
        if ((ops[k].op != W5OP_APPEND && ops[k].op != W5OP_UPSERT) || !c.n) continue;
        if (!(rc = vd_full(r, &c, &ops[k], &in, &h->keep, err, errlen))) { h->op[k].in = in; h->op[k].ncols = c.n; }
    }
    if (!rc && h->adds && va_join(h->op, &h->n, &h->keep, err, errlen) < 0) rc = -1;
    if (!rc) {
        va_head(t, &h->head); h->gen = t->gen;
        enc_ahead = 1; vt_calc_ok = 1;
        if (!p.parted) { W5Write w; w5_write_defaults(&w); w.purge = d->o.purge_now ? W5_PURGE_NOW : W5_PURGE_LATER; rc = w5_apply_go(a, h->op, h->n, &w, err, errlen); }
        else for (uint32_t k = 0; k < h->n && !rc; k++) if (h->op[k].op != W5OP_UPDATE && h->op[k].op != W5OP_DELETE && h->op[k].in[0].rows) rc = vd_route(NULL, g, d->file, b, t, &p, db, &h->op[k], h->op[k].in, h->op[k].ncols, err, errlen);
        enc_ahead = 0; vt_calc_ok = calc;
    }
    h->made = enc_made;
    enc_made = made; vt_snap = was; vt_faults = faults; vt_code = code; vt_leased = leased; vt_no_companion = alone;
    vnames_free(&p.by); vu_schema_free(&c); free(a);
    if (rc || !h->made) va_free(h);
}
/* for a change without a transaction: from the state that is there now */
static void vd_ahead_now(Vdb *d, const char *table, const W5Op *ops, uint32_t n, VKeep v, VAhead *h) {
    char err[200];
    memset(h, 0, sizeof *h);
    if (d->live || d->now || v.keep || va_bytes(ops, n) < VA_LEAST) return;
    VReg *g = vr_look(d->file, err, sizeof err);
    if (!g) return;
    const VSnap s = {d->file, g->ino, g->end, g->salt, g->wal_end, g->walfd + 1};
    vd_ahead(d, g, &s, d->use, table, ops, n, v, h);
    vr_free(g);
}

/* ---- values that lie in files */

/* can these values be read back as they were given? Kinds with parts, or with lists of names that grow, stay in memory */
static int vo_can(const W5Op *o) {
    for (uint32_t k = 0; k < o->ncols; k++) {
        const W5In *c = &o->in[k];
        if (c->rows != o->in[0].rows || c->plain || c->states || c->old_names) return 0;
        switch (c->kind) {
        case W5I_NUMBERS: case W5I_DATETIME: case W5I_DECIMAL: case W5I_CHAR: case W5I_TEXT: case W5I_BYTES: case W5I_ARRAY: break;
        case W5I_DOCS: if (c->mode || c->yaml || c->lossless_yaml || c->types_len) return 0; break;
        default: return 0;
        }
    }
    return o->ncols && o->in[0].rows;
}
/* what is left of a column in memory: what it is, not what is in it */
static W5In vo_ghost(const W5In *c, W5Keep *k) {
    W5In o = *c;
    o.name = (const uint8_t *)kdup(k, c->name, c->name_len + 1ull > 1 ? c->name_len : 1);
    o.valid = NULL; o.values = NULL; o.bytes = NULL; o.ends = NULL; o.codes = NULL; o.text = NULL; o.text_ends = NULL; o.arr = (W5Arr){0}; o.arr.ew = c->arr.ew; o.arr.ndim = 0; o.audio = (W5Arr){0};
    return o;
}
static void vo_done(VLoad *l) { free(l->op); w5b_keep_free(&l->keep); memset(l, 0, sizeof *l); }
/* the operations ops (those of c, perhaps with other row numbers) with their values */
static int vo_load(const VChg *c, const W5Op *ops, VLoad *l, char *err, size_t errlen) {
    memset(l, 0, sizeof *l);
    l->op = (W5Op *)edit_xmalloc(((size_t)c->n + 1) * sizeof *l->op);
    memcpy(l->op, ops, c->n * sizeof *l->op);
    const VSnap *was = vt_snap; int rc = VU_OK; uint32_t file = 0;
    vt_snap = NULL;
    for (uint32_t k = 0; k < c->n && !rc; k++) {
        const W5Op *o = &ops[k];
        if (o->op == W5OP_DELETE || !o->ncols || !o->in[0].rows) continue;
        const Files *f = c->a ? &c->a->made->f : &c->val; const uint32_t from = c->a ? 0 : file++, to = c->a ? f->n : from + 1;
        W5In *part = (W5In *)edit_xcalloc(((size_t)(to - from) * o->ncols + 1) * sizeof *part), *in = (W5In *)kalloc(&l->keep, ((size_t)o->ncols + 1) * sizeof *in);
        VRows *v = (VRows *)edit_xcalloc((to - from + 1ull) * sizeof *v); uint32_t *cols = (uint32_t *)edit_xmalloc(((size_t)o->ncols + 1) * 4);
        edit_Piece *p = (edit_Piece *)edit_xmalloc((to - from + 1ull) * sizeof *p);
        for (uint32_t z = from; z < to && !rc; z++) {
            W5Many *s = w5set_open(f->p[z], 2, err, errlen);
            if (!s) { rc = vu_classify(0, err); break; }
            for (uint32_t q = 0; q < o->ncols && !rc; q++) { const int64_t x = w5set_find_name(s, o->in[q].name, o->in[q].name_len); if (x < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a column is missing", f->p[z]); else cols[q] = (uint32_t)x; }
            if (!rc && vt_rows_get(s, cols, o->ncols, NULL, 0, w5set_rows(s), &v[z - from], err, errlen)) rc = vu_classify(0, err);
            w5set_close(s);
        }
        for (uint32_t q = 0; q < o->ncols && !rc; q++) {
            for (uint32_t z = from; z < to; z++) { part[(size_t)q * (to - from) + z - from] = v[z - from].in[q]; p[z - from] = (edit_Piece){&part[(size_t)q * (to - from) + z - from], 0, v[z - from].rows}; }
            if (join_in(p, to - from, &in[q], &l->keep, err, errlen)) rc = vu_classify(0, err);      /* a copy: the values read go below */
            else { in[q].name = o->in[q].name; in[q].name_len = o->in[q].name_len; if (in[q].rows != o->in[q].rows) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: %llu rows, not %llu", f->p[from], VU_U(in[q].rows), VU_U(o->in[q].rows)); }
        }
        l->op[k].in = in;
        for (uint32_t z = 0; z < to - from; z++) vt_rows_free(&v[z]);
        free(v); free(part); free(cols); free(p);
    }
    vt_snap = was;
    if (rc) vo_done(l);
    return rc;
}
/* the values of this change go into files. It stays as it is when that is not possible */
static void vo_put(Vdb *d, VChg *c) {
    char err[400]; uint32_t puts = 0;
    if (c->gone || c->kept) return;
    for (uint32_t k = 0; k < c->n; k++) if (c->op[k].op != W5OP_DELETE && c->op[k].ncols && c->op[k].in[0].rows) { if (!vo_can(&c->op[k])) return; puts++; }
    if (!puts) return;
    VAhead h = {0};
    if (c->adds && c->n == 1) vd_ahead(d, d->was, &d->snap, c->db, c->table, c->op, c->n, (VKeep){0, NULL, NULL, 1, 0}, &h);
    if (h.made && (h.made->next || h.made->rows != c->op[0].in[0].rows || strchr(h.made->path, '#'))) va_free(&h);      /* in partitions: the rows have to be found again */
    Files f = {0};
    int rc = 0;
    if (!h.made) for (uint32_t k = 0; k < c->n && !rc; k++) {
        const W5Op *o = &c->op[k];
        if (o->op == W5OP_DELETE || !o->ncols || !o->in[0].rows) continue;
        W5Write w; w5_write_defaults(&w); w.vocabulary = 0; w.level = 1;
        char *t = files_new(&f, d->file, "tx", 0, 0, 0, o->in[0].rows);
        const int scratch = w5_scratch;
        w5_scratch = 1;
        rc = t ? w5_write(t, o->in, o->ncols, &w, err, sizeof err) : -1;
        w5_scratch = scratch;
    }
    if (rc) { files_free(&f); return; }
    W5Keep keep = {0}; uint32_t nc = 0;
    for (uint32_t k = 0; k < c->n; k++) nc += c->op[k].op != W5OP_DELETE ? c->op[k].ncols : 0;
    c->top = (int64_t *)edit_xcalloc(((size_t)nc + 1) * 8); nc = 0;
    for (uint32_t k = 0; k < c->n; k++) {
        W5Op *o = &c->op[k];
        if (o->nrows) o->rows = (const uint64_t *)kdup(&keep, o->rows, (size_t)o->nrows * 8);
        if (o->key) o->key = (const char *)kdup(&keep, o->key, strlen(o->key) + 1);
        if (o->op == W5OP_DELETE) continue;
        W5In *in = (W5In *)kalloc(&keep, ((size_t)o->ncols + 1) * sizeof *in);
        for (uint32_t q = 0; q < o->ncols; q++, nc++) {
            const W5In *i = &o->in[q];
            if (i->kind == W5I_NUMBERS && (i->nk == 'i' || i->nk == 'u')) {      /* the numbers after it have to be larger (qi_numbers) */
                const W5A a = w5a(i->values, i->rows, i->nw, i->nk);
                for (uint64_t z = 0; z < i->rows; z++) { if (i->valid && !i->valid[z]) continue; const int64_t x = i->nk == 'u' ? (int64_t)w5a_u(a, z) : w5a_i(a, z); if (x > c->top[nc]) c->top[nc] = x; }
            }
            in[q] = vo_ghost(i, &keep);
        }
        o->in = in;
    }
    w5b_keep_free(&c->keep); c->keep = keep;
    c->gone = 1; c->val = f;
    if (h.made) {
        h.made->stays = 1;                                           /* the transaction may still take this change back, or look at it */
        c->a = (VAhead *)edit_xmalloc(sizeof *c->a); *c->a = h;
        free(c->a->op); c->a->op = NULL; w5b_keep_free(&c->a->keep); memset(&c->a->keep, 0, sizeof c->a->keep);
    }
}
static uint64_t vo_held(const VChg *c) { return 1024 + (c->gone ? 0 : va_bytes(c->op, c->n)); }
/* many small changes one after the other become one, from change `from` on: no savepoint and no running command knows the number of a later one */
static void vo_merge(Vdb *d, uint32_t from) {
    for (uint32_t k = from; k < d->nchg;) {
        VChg *c = &d->chg[k]; uint32_t e = k + 1, m = c->n; char err[200];
        while (c->adds && !c->kept && !c->gone && e < d->nchg && d->chg[e].adds && !d->chg[e].kept && !d->chg[e].gone && !strcmp(c->db, d->chg[e].db) && !strcmp(c->table, d->chg[e].table)) m += d->chg[e++].n;
        if (m > 1 && c->adds && !c->gone) {
            W5Op *all = (W5Op *)edit_xmalloc(((size_t)m + 1) * sizeof *all); W5Keep keep = {0}; uint32_t at = 0, one;
            for (uint32_t q = k; q < e; q++) { memcpy(all + at, d->chg[q].op, d->chg[q].n * sizeof *all); at += d->chg[q].n; }
            one = m;
            if (!va_join(all, &one, &keep, err, sizeof err) && one == 1) {
                W5In *in = (W5In *)(uintptr_t)all[0].in;
                for (uint32_t q = 0; q < all[0].ncols; q++) {        /* what join_in did not copy */
                    W5In x;
                    if (all[0].in[q].name) in[q].name = (const uint8_t *)kdup(&keep, in[q].name, in[q].name_len ? in[q].name_len : 1);
                    if (in[q].rows && (in[q].kind == W5I_LABELS || in[q].kind >= W5I_STRUCT) && !w5b_copy(&in[q], &x, &keep, err, sizeof err)) { x.name = in[q].name; in[q] = x; }
                }
                if (all[0].key) all[0].key = NULL;
                for (uint32_t q = k + 1; q < e; q++) vd_chg_free(&d->chg[q]);
                for (uint32_t q = d->nmine; q-- > 0;) { VMine *y = &d->mine[q]; if (y->at >= e) y->at -= e - k - 1; else if (y->at > k) vd_mine_drop(d, q); }
                w5b_keep_free(&c->keep); free(c->op); c->keep = keep; c->op = all; c->n = 1;
                memmove(&d->chg[k + 1], &d->chg[e], (d->nchg - e) * sizeof *d->chg);
                d->nchg -= e - k - 1;
                k++; continue;
            }
            free(all); w5b_keep_free(&keep);
        }
        k = e;
    }
}
/* after a change was noted, and before a command begins */
static void vd_pack(Vdb *d) {
    uint64_t held = 0, left = 0;
    if (!d->in || d->live || d->weight < vx_most || d->weight < d->weight_next || d->pid != v9_getpid()) return;
    uint32_t from = d->nsave ? d->save[d->nsave - 1].n : 0;
    if (from < d->floor) from = d->floor;
    vo_merge(d, from);
    for (uint32_t k = 0; k < d->nchg; k++) { held = vo_held(&d->chg[k]); if (held >= VA_LEAST) vo_put(d, &d->chg[k]); left += vo_held(&d->chg[k]); }
    d->weight = left; d->weight_next = 2 * left;                         /* what cannot go is not tried again and again */
}

/* ---- plain files (free_go, table/edit.c): the rows that are meant, from the state a to the state b. 0, or -1: somebody has changed one of them, or nobody can say where it is */
static int free_moved(W5Many *a, W5Many *b, const char *path, char *err, size_t errlen) {
    uint64_t m = 0, k, nb = w5set_rows(b); const uint64_t na = w5set_rows(a);
    for (uint32_t z = 0; z < plf.n; z++) m += plf.op[z].nrows;
    if (!m) return 0;
    if (a->ngroups != b->ngroups || !same_columns(a, b)) return edit_fail(err, errlen, "somebody else changed the columns of %s meanwhile: read it again", path);
    uint64_t *ia = ids_all(a, NULL, err, errlen), *ib = ia ? ids_all(b, NULL, err, errlen) : NULL, *pair, *from, *to;
    int bad = !ib, up = 1;
    if (bad) { free(ia); return -1; }
    pair = (uint64_t *)edit_xmalloc((size_t)nb * 16 + 16); from = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8); to = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
    for (k = 0; k < nb; k++) { pair[2 * k] = ib[k]; pair[2 * k + 1] = k; up &= !k || ib[k - 1] < ib[k]; }
    if (!up) qsort(pair, (size_t)nb, 16, cmp_pair);
    k = 0;
    for (uint32_t z = 0; z < plf.n && !bad; z++) for (uint64_t q = 0; q < plf.op[z].nrows && !bad; q++) {
        const uint64_t r = plf.op[z].rows[q];
        if (r >= na) { if (plf.op[z].op == W5OP_DELETE) { continue; } bad = 2; break; }
        uint64_t lo = 0, hi = nb;
        while (lo < hi) { const uint64_t c = lo + (hi - lo) / 2; if (pair[2 * c] < ia[r]) lo = c + 1; else hi = c; }
        if (lo == nb || pair[2 * lo] != ia[r]) bad = 1; else { from[k] = r; to[k++] = pair[2 * lo + 1]; }
    }
    if (!bad && k) {                                                 /* the same values: also when a rewrite gave out new ids */
        uint8_t *x = (uint8_t *)edit_xmalloc((size_t)k * 16 + 1), *y = (uint8_t *)edit_xmalloc((size_t)k * 16 + 1);
        const int e = vg_sums(a, from, k, x, err, errlen), f = e ? e : vg_sums(b, to, k, y, err, errlen);
        bad = f < 0 ? -1 : f || memcmp(x, y, (size_t)k * 16) != 0;
        free(x); free(y);
    }
    if (!bad) {
        k = 0;
        for (uint32_t z = 0; z < plf.n; z++) {
            W5Op *o = &plf.op[z];
            if (!o->nrows) continue;
            uint64_t *r = (uint64_t *)edit_xmalloc((size_t)o->nrows * 8 + 8);
            for (uint64_t q = 0; q < o->nrows; q++) r[q] = o->rows[q] >= na ? UINT64_MAX : to[k++];      /* rows that are not there are no error when they are to go */
            free(plf.rows[z]); plf.rows[z] = r; o->rows = r;
        }
    }
    free(ia); free(ib); free(pair); free(from); free(to);
    if (bad == 2) return edit_fail(err, errlen, "rows out of range");
    return bad > 0 ? edit_fail(err, errlen, "%s: somebody else changed the same rows meanwhile: read them again", path) : bad;
}
