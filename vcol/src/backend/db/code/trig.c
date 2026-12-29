/* trig.c: triggers, and the commands that make, show, run and drop programs. db.c includes this file behind run.c.
 * Triggers hang on vdb_change, which SQL, documents and keys all use. BEFORE runs there, row by row, and may set NEW or refuse; AFTER is noted there and runs when the command is through
 * (tg_flush); AFTER COMMIT when the transaction is. A table with triggers has flag 4 in its block: a program that does not know triggers does not write it. */

typedef struct { PgProg *p; PgRow *nw, *ol; } TgOne;
typedef struct TgBatch { XMem mem; VuSchema c; TgOne *e; uint32_t n; char *db, *table; } TgBatch;      /* the rows of one change that triggers are still to see */
typedef struct TgBusy { const char *db, *table; struct TgBusy *up; } TgBusy;      /* a table in the middle of a change: its rows must stay where they are */

static void tg_batch_free(Vdb *d, TgBatch *b) { vu_schema_free(&b->c); xm_free(&b->mem); free(b->e); free(b->db); free(b->table); free(b); ((QvCache *)d->prog)->runs--; }
static void tg_drop(Vdb *d, uint32_t from) { while (d->nev > from) tg_batch_free(d, (TgBatch *)d->ev[--d->nev]); }
static void tg_late(Vdb *d, uint32_t from) { while (d->nlate > from) tg_batch_free(d, (TgBatch *)d->late[--d->nlate]); }      /* what was to run after a commit that does not come */
static void tg_forget(Vdb *d) { tg_drop(d, 0); tg_late(d, 0); free(d->ev); free(d->late); d->ev = d->late = NULL; }
static void tg_push(void ***v, uint32_t *n, TgBatch *b) { *v = (void **)conv_xrealloc(*v, ((size_t)*n + 1) * sizeof **v); (*v)[(*n)++] = b; }

static int tg_run(QRun *r, PgProg *p, PgRow *nw, PgRow *ol, WJBuf *note) {
    PgFrame *f = pg_enter(r, p, note); Vdb *d = r->d; if (!f) return VU_E_LIMIT;
    QvCache *c = (QvCache *)d->prog; const int still = d->still; int rc = VU_OK, go = 1; d->told = 0; f->nw = nw; f->ol = ol; c->runs++; d->still = 1;
    if (p->cond) { XMem *was = r->mem; void *up = d->frame; r->mem = &f->mem; d->frame = f; rc = pg_true(r, f, p->cond, &go); r->mem = was; d->frame = up; if (rc && !d->told) { char *w = v9_strdup(r->err); snprintf(r->err, r->errlen, "trigger '%s', WHEN: %s", p->name, w); free(w); } }
    if (!rc && go) rc = pg_go(r, f);
    d->still = still; c->runs--; pg_leave(f);
    return rc;
}
static void tg_say(Vdb *d, WJBuf *n) { if (n->n && (!d->said || strlen(d->said) < 4000)) { wjb_put(n, "", 1); if (d->said) { char *a = d->said; const size_t l = strlen(a) + (size_t)n->n + 2; d->said = (char *)edit_xmalloc(l); snprintf(d->said, l, "%s\n%s", a, (const char *)n->p); free(a); } else d->said = v9_strdup((const char *)n->p); } free(n->p); }
static QRun tg_begin(Vdb *d, XMem *m, char *err, size_t errlen) { QRun r; memset(&r, 0, sizeof r); m->max = d->mem_max ? d->mem_max : 256ull << 20; r.d = d; r.mem = m; r.now = vu_now_ms() * 1000; r.err = err; r.errlen = errlen; r.stop = d->stop; return r; }
/* what was noted since from: at the end of a command */
static int tg_flush(Vdb *d, uint32_t from, char *err, size_t errlen) {
    int rc = VU_OK; XMem m = {0}; QRun r = tg_begin(d, &m, err, errlen); WJBuf note = {0}; PgProg **once = NULL; uint32_t nonce = 0;
    for (uint32_t k = from; k < d->nev && !rc; k++) {                 /* the triggers' own commands put theirs behind and take them away again */
        TgBatch *b = (TgBatch *)d->ev[k]; TgBatch *late = NULL; char *use = d->use; d->use = b->db;
        for (uint32_t z = 0; z < b->n && !rc; z++) {
            const TgOne *e = &b->e[z]; int had = 0;
            if (e->p->when == 2) { late = b; continue; }
            if (!e->p->each) { for (uint32_t q = 0; q < nonce; q++) had |= once[q] == e->p; if (had) continue; once = (PgProg **)conv_xrealloc(once, ((size_t)nonce + 1) * sizeof *once); once[nonce++] = e->p; }
            rc = tg_run(&r, e->p, e->nw, e->ol, &note); xm_clear(&m);
        }
        d->use = use;
        if (late && !rc) { uint32_t w = 0; for (uint32_t z = 0; z < b->n; z++) if (b->e[z].p->when == 2) b->e[w++] = b->e[z]; b->n = w; tg_push(&d->late, &d->nlate, b); memmove(&d->ev[k], &d->ev[k + 1], (d->nev - k - 1) * sizeof *d->ev); d->nev--; k--; }
    }
    tg_drop(d, from); free(once); tg_say(d, &note); xm_free(&m);
    return rc;
}
/* after a commit: each change in a transaction of its own. What goes wrong there cannot take the change back: it is told */
static void tg_after(Vdb *d) {
    void **v = d->late; const uint32_t n = d->nlate; if (!n || d->in) return;
    d->late = NULL; d->nlate = 0; XMem m = {0}; char err[600] = ""; QRun r = tg_begin(d, &m, err, sizeof err); WJBuf note = {0};
    for (uint32_t k = 0; k < n; k++) {
        TgBatch *b = (TgBatch *)v[k]; char *use = d->use; d->use = b->db;
        for (uint32_t z = 0; z < b->n; z++) {
            int rc = VU_OK;
            for (int t = 0; t < 8; t++) { err[0] = 0; if ((rc = vdb_begin(d, t > 2, err, sizeof err))) break; if (!(rc = tg_run(&r, b->e[z].p, b->e[z].nw, b->e[z].ol, &note))) rc = vdb_commit_go(d, err, sizeof err); if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); } xm_clear(&m); if (rc != VU_E_CONFLICT) break; }
            if (rc) { if (note.n) vu_s(&note, "\n"); vu_s(&note, "after the commit: "); vu_s(&note, err); }
        }
        d->use = use; tg_batch_free(d, b);
    }
    free(v); tg_say(d, &note); xm_free(&m); vt_code = 0;
}

static void tg_schema(const VuSchema *a, VuSchema *b) { b->f = (VuField *)edit_xcalloc(((size_t)a->n + 1) * sizeof *b->f); b->n = a->n; for (uint32_t k = 0; k < a->n; k++) { b->f[k] = a->f[k]; b->f[k].name = vu_dup(a->f[k].name, a->f[k].name_len); b->f[k].paths = a->f[k].paths ? v9_strdup(a->f[k].paths) : NULL; b->f[k].form = a->f[k].form ? v9_strdup(a->f[k].form) : NULL; } }
static int tg_col(const VuSchema *c, const char *name) { for (uint32_t z = 0; z < c->n; z++) if (!strcasecmp(c->f[z].name, name)) return (int)z; return -1; }
static int tg_hit(const PgProg *p, int ev, const W5Op *o) {           /* OF: only when one of these columns is in the change */
    if (!(p->events & ev)) return 0;
    if (ev != 2 || !p->nof || o->op != W5OP_UPDATE) return 1;
    for (uint32_t k = 0; k < p->nof; k++) for (uint32_t z = 0; z < o->ncols; z++) if (o->in[z].name_len == strlen(p->of[k]) && !strncasecmp((const char *)o->in[z].name, p->of[k], o->in[z].name_len)) return 1;
    return 0;
}
static PgRow tg_row(XMem *m, const W5In *in, uint32_t n, uint64_t at, const W5In *more, uint32_t nmore, uint64_t mat, const VuSchema *c, const VRules *ru) {
    PgRow w; memset(&w, 0, sizeof w); w.in = in; w.n = n; w.at = at; w.more = more; w.nmore = nmore; w.mat = mat; w.c = c; w.ru = ru; w.mem = m;
    w.v = (XVal *)xm_get(m, ((uint64_t)c->n + 1) * sizeof *w.v); w.st = (uint8_t *)xm_get(m, (uint64_t)c->n + 1); if (!w.v) w.st = NULL; if (w.st) memset(w.st, 0, (size_t)c->n + 1);
    return w;
}
/* all of it, for later: cells of kinds that programs cannot read stay unread */
static PgRow *tg_keep(TgBatch *b, PgRow *w, QRun *r) {
    PgRow *o = (PgRow *)xm_get(&b->mem, sizeof *o); if (!o || !w->st) return NULL;
    *o = tg_row(&b->mem, NULL, 0, 0, NULL, 0, 0, &b->c, NULL); if (!o->st) return NULL;
    for (uint32_t k = 0; k < b->c.n; k++) { XVal v; char e[300] = "", *was = r->err; const size_t n = r->errlen; r->err = e; r->errlen = sizeof e; const int rc = pg_cell(r, w, b->c.f[k].name, &v); r->err = was; r->errlen = n; o->st[k] = rc ? 3 : 1; if (rc) continue; if (xv_long(&v)) { uint8_t *p = (uint8_t *)xm_get(&b->mem, v.n + 1); if (!p) return NULL; if (v.n) memcpy(p, v.v.p, (size_t)v.n); p[v.n] = 0; v.v.p = p; } o->v[k] = v; }
    return o;
}
static int tg_back(const TgBack *b, uint64_t row, const char *col, XVal v, XCtx *c) {
    int64_t at = -1; if (b->c) at = vu_schema_find(b->c, col, strlen(col)); else for (uint32_t a = 0; a < b->it->w; a++) if (!strcmp(b->it->col[a], col)) at = a;
    if (at < 0) return VU_OK;
    c->mem = b->mem; if (xv_long(&v) && xv_copy(c, v.t, v.v.p, v.n, &b->row[row][at])) return c->code;
    if (!xv_long(&v)) b->row[row][at] = v;
    return VU_OK;
}
static int vdb_change_go(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen);
/* 1: this table has none, go on */
static int tg_change(Vdb *d, const char *table, const W5Op *ops, uint32_t n, char *err, size_t errlen) {
    if (d->tg_in || !d->use || d->o.read_only || !n || !table || !ops) return 1;
    VrDb *b; VrTab *t, *root; VRules *ru; QvCache *c; int rc, own = !d->in, flag;
    for (const TgBusy *y = (const TgBusy *)d->busy; y; y = y->up) if (!strcmp(y->db, d->use) && !strcmp(y->table, table)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' is in the middle of a change: a BEFORE trigger cannot change it, AFTER can", table);
    VReg *g = d->in ? d->was : vd_look(d, err, errlen); if (!g) return 1;      /* the way without triggers says what is wrong */
    flag = !vd_tab(d, g, table, &b, &t, err, errlen) && (root = t->parent == VR_NONE ? t : vr_find_no(b, t->parent)) && !vr_head(g, root, err, errlen) && !vt_rules(g, root, &ru, err, errlen) && (ru->flags & VDB_F_PROGRAMS);
    if (!d->in) vr_free(g);
    vt_code = 0; if (!flag) return 1;
    if (own && (rc = vdb_begin(d, 1, err, errlen))) return rc;
    const uint32_t mark = d->nev; const TgBack *back = (const TgBack *)d->back; d->back = NULL; PgProg **p = NULL; uint32_t np = 0; int bef = 0, aft = 0; XMem m = {0}, tmp = {0}; QRun run = tg_begin(d, &m, err, errlen), *r = &run; tmp.max = m.max;
    VuSchema s; memset(&s, 0, sizeof s); W5Keep keep = {0}; W5Many *now = NULL; W5Op *o = NULL; TgBatch *ba = NULL; WJBuf note = {0}; uint32_t *set = NULL, nset = 0; int runs = 0; TgBusy busy = {d->use, table, (TgBusy *)d->busy};
    if ((rc = qv_may_run(d, &c, err, errlen))) goto out;
    if (!c->have) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "table '%s' has triggers, and their file is missing beside %s: it is not written without them", table, d->file); goto out; }
    if ((rc = vd_tab(d, d->was, table, &b, &t, err, errlen)) || (rc = vt_rules(d->was, t, &ru, err, errlen))) goto out;
    { const uint32_t no = t->parent == VR_NONE ? t->no : t->parent; const VSnap *was = vt_snap; vt_snap = &d->snap; rc = vt_fields(d->file, d->was, b, t, &s, err, errlen); vt_snap = was; if (rc) { rc = vt_class(err); goto out; }
      c->runs++; runs = 1; p = (PgProg **)edit_xcalloc(((size_t)c->f.n + 1) * sizeof *p);
      for (uint32_t k = 0; k < c->f.n && !rc; k++) { QvObj *x = &c->f.o[k]; if (x->kind != QV_TRIGGER || (x->flags & 1) || x->db != b->no || x->tab != no) continue; if (!(rc = pg_ready(x, &p[np], err, errlen))) { bef |= !p[np]->when; aft |= p[np]->when; np++; } } }
    if (rc) goto out;
    if (!s.n) for (uint32_t k = 0; k < n && !s.n; k++) if (ops[k].in) vt_schema_in(ops[k].in, ops[k].ncols, &s);
    o = (W5Op *)edit_xmalloc(((size_t)n + 1) * sizeof *o); memcpy(o, ops, n * sizeof *o);
    if (!np || !s.n) goto change;
    if (t->parent == VR_NONE && vt_parted(t)) { for (uint32_t k = 0; k < n && !rc; k++) if (ops[k].op != W5OP_APPEND) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "table '%s' has partitions and triggers: its rows are changed partition by partition, vdb_parts names them", table); if (rc) goto out; }
    else if (!(now = vdb_table(d, table, err, errlen)) && err[0]) { rc = vu_classify(0, err); goto out; }
    if (aft) { ba = (TgBatch *)edit_xcalloc(sizeof *ba); ba->mem.max = m.max; tg_schema(&s, &ba->c); ba->db = v9_strdup(d->use); ba->table = v9_strdup(table); c->runs++; }
    set = (uint32_t *)edit_xcalloc(((size_t)s.n + 1) * sizeof *set);      /* the columns that BEFORE may set */
    for (uint32_t k = 0; k < np; k++) if (!p[k]->when) for (uint32_t i = 0; i < p[k]->ni; i++) for (uint32_t z = 0; z < p[k]->i[i].ninto; z++) { const char *w = p[k]->i[i].into[z].col; const int at = w ? tg_col(&s, w) : -1; int had = at < 0; for (uint32_t q = 0; q < nset; q++) had |= set[q] == (uint32_t)at; if (!had) set[nset++] = (uint32_t)at; }
    for (uint32_t k = 0; k < n && !rc; k++) {
        const int put = o[k].op == W5OP_APPEND || o[k].op == W5OP_UPSERT; const uint64_t rows = put ? (o[k].ncols ? o[k].in[0].rows : 0) : o[k].nrows; uint64_t *there = NULL; int evs = 0;
        if (!rows || o[k].op > W5OP_UPSERT) continue;
        if (put) { W5In *in; if ((rc = vd_full(ru, &s, &o[k], &in, &keep, err, errlen))) { rc = vt_class(err); break; } o[k].in = in; o[k].ncols = s.n; }
        if (o[k].op == W5OP_UPSERT && now) {
            const int ci = o[k].key ? is_named(o[k].in, o[k].ncols, (const uint8_t *)o[k].key, (uint32_t)strlen(o[k].key)) : -1; uint64_t *hit = NULL, *ends = (uint64_t *)kalloc(&keep, (size_t)rows * 8 + 8); there = (uint64_t *)kalloc(&keep, (size_t)rows * 8 + 8);
            const int64_t col = ci < 0 ? -1 : w5set_find_name(now, o[k].in[ci].name, o[k].in[ci].name_len);
            if (col < 0 || w5set_find_many(now, (uint32_t)col, &o[k].in[ci], &hit, ends, err, errlen)) { rc = ci < 0 ? vu_fail(err, errlen, VU_E_ARG, "an upsert needs a key column") : vu_classify(0, err); free(hit); break; }
            for (uint64_t q = 0; q < rows; q++) there[q] = ends[q] > (q ? ends[q - 1] : 0) ? hit[q ? ends[q - 1] : 0] : UINT64_MAX;
            free(hit);
        }
        for (uint64_t q = 0; q < rows; q++) evs |= !put ? (o[k].op == W5OP_UPDATE ? 2 : 4) : there && there[q] != UINT64_MAX ? 2 : 1;
        uint32_t *cols = (uint32_t *)kalloc(&keep, ((size_t)s.n + 1) * 4), nc = 0;
        for (uint32_t z = 0; z < s.n && now; z++) { const int64_t x = w5set_find_name(now, (const uint8_t *)s.f[z].name, s.f[z].name_len); if (x >= 0) cols[nc++] = (uint32_t)x; }
        for (int pass = 0; pass < 2 && !rc; pass++) {                 /* 0: BEFORE, 1: what AFTER will want to see, of the change as it is then */
            XVal *val = NULL; int each = 0; if (pass ? !aft : !bef) continue;
            W5Op seen = o[k];                                         /* AFTER sees the computed columns of the final values; the change itself makes them again */
            if (pass && put) { W5In *in; if ((rc = vd_full(ru, &s, &seen, &in, &keep, err, errlen))) { rc = vt_class(err); break; } seen.in = in; }
            else if (pass && seen.op == W5OP_UPDATE && ru->calc && now && (rc = vd_calc_set(now, ru, &s, &seen, &keep, err, errlen))) { rc = vt_class(err); break; }
            for (uint32_t z = 0; z < np && !rc; z++) if (!!p[z]->when == pass) {
                int hit = 0; for (int ev = 1; ev < 8; ev *= 2) hit |= (evs & ev) && tg_hit(p[z], ev, &o[k]);
                if (!hit) continue;
                if (p[z]->each) { each = 1; continue; }
                if (!pass) { d->busy = &busy; rc = tg_run(r, p[z], NULL, NULL, &note); d->busy = busy.up; }
                else { ba->e = (TgOne *)conv_xrealloc(ba->e, ((size_t)ba->n + 1) * sizeof *ba->e); ba->e[ba->n++] = (TgOne){p[z], NULL, NULL}; }
            }
            if (rc || !each) continue;
            const uint32_t ns = pass || o[k].op == W5OP_DELETE ? 0 : nset; if (ns && !(val = (XVal *)xm_get(&m, rows * ns * sizeof *val))) { rc = QR_BIG(); break; }
            for (uint64_t a = 0; a < rows && !rc; a += 256) {
                const uint64_t w = rows - a < 256 ? rows - a : 256; uint64_t pick[256]; uint32_t nold = 0; VRows v; memset(&v, 0, sizeof v);
                for (uint64_t q = 0; q < w; q++) { const uint64_t x = !put ? o[k].rows[a + q] : there ? there[a + q] : UINT64_MAX; if (x != UINT64_MAX) pick[nold++] = x; }
                if (nold && (!now || vt_rows_get(now, cols, nc, pick, 0, nold, &v, err, errlen))) { rc = now ? vu_classify(0, err) : vu_fail(err, errlen, VU_E_ARG, "the table has no such row"); break; }
                for (uint64_t q = 0, y = 0; q < w && !rc; q++) {
                    const int old = !put || (there && there[a + q] != UINT64_MAX), ev = !old ? 1 : o[k].op == W5OP_DELETE ? 4 : 2; const uint64_t at = y; y += (uint64_t)old;
                    PgRow ow = tg_row(&tmp, v.in, nc, at, NULL, 0, 0, &s, ru), nw = tg_row(&tmp, seen.in, seen.ncols, a + q, old ? v.in : NULL, old ? nc : 0, at, &s, ru); PgRow *op = old ? &ow : NULL, *nn = ev == 4 ? NULL : &nw, *ko = NULL, *kn = NULL;
                    if (!ow.st || !nw.st) { rc = QR_BIG(); break; }
                    r->mem = &tmp;
                    for (uint32_t z = 0; z < np && !rc; z++) {
                        if (!!p[z]->when != pass || !p[z]->each || !tg_hit(p[z], ev, &o[k])) continue;
                        if (!pass) { d->busy = &busy; rc = tg_run(r, p[z], nn, op, &note); d->busy = busy.up; continue; }
                        if ((op && !ko && !(ko = tg_keep(ba, op, r))) || (nn && !kn && !(kn = tg_keep(ba, nn, r)))) { rc = QR_BIG(); break; }
                        if (!(ba->n & (ba->n - 1))) ba->e = (TgOne *)conv_xrealloc(ba->e, (size_t)(ba->n ? 2 * ba->n : 1) * sizeof *ba->e);
                        ba->e[ba->n++] = (TgOne){p[z], kn, ko};
                    }
                    for (uint32_t z = 0; z < ns && !rc; z++) { XVal x; if (!(rc = pg_cell(r, &nw, s.f[set[z]].name, &x))) { XCtx cx; memset(&cx, 0, sizeof cx); cx.mem = &m; cx.err = err; cx.errlen = errlen; if (xv_long(&x) && xv_copy(&cx, x.t, x.v.p, x.n, &x)) rc = cx.code; val[(a + q) * ns + z] = x; if (!rc && back && n == 1 && back->n == rows) rc = tg_back(back, a + q, s.f[set[z]].name, x, &cx); } }
                    r->mem = &m; xm_clear(&tmp);
                }
                if (nold) vt_rows_free(&v);
            }
            if (rc || !ns) continue;
            W5In *in = (W5In *)kalloc(&keep, ((size_t)o[k].ncols + ns + 1) * sizeof *in); uint32_t ni = o[k].ncols; if (ni) memcpy(in, o[k].in, ni * sizeof *in);
            QTab q; memset(&q, 0, sizeof q); q.db = d->use; q.name = table; q.b = b; q.t = t; q.ru = ru; q.c = s;
            for (uint32_t z = 0; z < ns && !rc; z++) { W5In x; const VuField *f = &s.f[set[z]]; if ((rc = qw_in(r, &q, set[z], val + z, ns, rows, &x, &keep))) break; const int at = is_named(in, ni, (const uint8_t *)f->name, f->name_len); if (at >= 0) in[at] = x; else in[ni++] = x; }
            o[k].in = in; o[k].ncols = ni;
        }
    }
change:
    for (uint32_t k = 0; k < n && !rc && !own; k++) if (o[k].op == W5OP_APPEND && o[k].ncols) rc = vt_rows_ok(ru, o[k].in, o[k].ncols, 0, d->use, table, err, errlen);      /* in a transaction the CHECK rules speak at once */
    if (now) { w5set_close(now); now = NULL; }
    if (!rc) { d->tg_in = 1; rc = vdb_change_go(d, table, o, n, err, errlen); d->tg_in = 0; }
    if (!rc && ba && ba->n) { tg_push(&d->ev, &d->nev, ba); ba = NULL; }
    if (!rc && (own || !d->run)) rc = tg_flush(d, mark, err, errlen);
out:
    if (rc) tg_drop(d, mark);
    if (now) w5set_close(now);
    if (ba) tg_batch_free(d, ba);
    if (runs) c->runs--;
    tg_say(d, &note); free(set); free(p); free(o); vu_schema_free(&s); w5b_keep_free(&keep); xm_free(&tmp); xm_free(&m);
    if (own) { if (!rc) rc = vdb_commit_go(d, err, errlen); if (d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); } if (!rc) tg_after(d); }
    vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}

/* ---- commands */
enum { PGC_NONE, PGC_MAKE, PGC_SCRIPT, PGC_DROP, PGC_ALTER, PGC_SHOW, PGC_TEXT, PGC_CALL, PGC_RUN, PGC_RIGHTS, PGC_KEY, PGC_CLUSTER, PGC_DOC, PGC_FILES, PGC_SHEET, PGC_CALC, PGC_CALCSET };      /* CALC: a formula as in Excel (utils/blocks/calc.c). CALCSET: the settings SET CALC KEEP, SET and SHOW VERSIONS KEEP */
static int cq_set(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s);      /* text.c */
static int rt_command(QRun *r, const char *text, uint64_t n, int what, int alone, uint64_t *used, VdbResult *s);      /* route.c */
static int rg_about(Sq *q);
static int rg_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s);
static int pg_word(const Sq *q) { static const char *const w[] = {"", "trigger", "function", "procedure", "script"}; for (int k = 1; k < 5; k++) if (sq_is(q, w[k])) return k; return 0; }
/* is it one of these commands? */
static int sh_about(Sq *q); static int sh_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s);      /* sheet.c */
static int fl_about(Sq *q); static int fl_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s);      /* files.c */
static int pg_about(const char *sql, uint64_t n) {
    char e[8]; CvIn in; Sq q; int what = PGC_NONE; memset(&q, 0, sizeof q); cv_mem(&in, sql, n); q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = e; q.errlen = sizeof e;
    do sq_next(&q); while (sq_is(&q, ";"));
    if (sq_is(&q, "calc")) what = PGC_CALC; else if (sq_is(&q, "set")) { sq_next(&q); if (sq_is(&q, "calc") || sq_is(&q, "versions")) what = PGC_CALCSET; }
    else if (sq_is(&q, "call")) what = PGC_CALL; else if (sq_is(&q, "run")) what = PGC_RUN;
    else if (sq_is(&q, "key")) what = PGC_KEY; else if (sq_is(&q, "cluster")) what = PGC_CLUSTER; else if (sq_is(&q, "document") || sq_is(&q, "{")) what = PGC_DOC;
    else if (sq_is(&q, "create")) { sq_next(&q); if (sq_is(&q, "or")) { sq_next(&q); sq_next(&q); } const int k = pg_word(&q); what = !k ? PGC_NONE : k == QV_SCRIPT ? PGC_SCRIPT : PGC_MAKE; }
    else if (sq_is(&q, "drop")) { sq_next(&q); if (pg_word(&q)) what = PGC_DROP; }
    else if (sq_is(&q, "alter")) { sq_next(&q); if (pg_word(&q)) what = PGC_ALTER; }
    else if (sq_is(&q, "show")) { sq_next(&q); if (sq_is(&q, "programs") || sq_is(&q, "triggers") || sq_is(&q, "functions") || sq_is(&q, "procedures") || sq_is(&q, "scripts")) what = PGC_SHOW; else if (sq_is(&q, "versions")) { sq_next(&q); if (sq_is(&q, "keep")) what = PGC_CALCSET; } else if (sq_is(&q, "create")) { sq_next(&q); if (pg_word(&q)) what = PGC_TEXT; } }
    free(q.s.p); cv_close(&in);
    if (!what) { e[0] = 0; memset(&q, 0, sizeof q); cv_mem(&in, sql, n); q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = e; q.errlen = sizeof e; do sq_next(&q); while (sq_is(&q, ";")); if (rg_about(&q)) what = PGC_RIGHTS; free(q.s.p); cv_close(&in); }
    if (!what) { e[0] = 0; memset(&q, 0, sizeof q); cv_mem(&in, sql, n); q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = e; q.errlen = sizeof e; do sq_next(&q); while (sq_is(&q, ";")); if (fl_about(&q)) what = PGC_FILES; free(q.s.p); cv_close(&in); }
    if (!what) { e[0] = 0; memset(&q, 0, sizeof q); cv_mem(&in, sql, n); q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = e; q.errlen = sizeof e; do sq_next(&q); while (sq_is(&q, ";")); if (sh_about(&q)) what = PGC_SHEET; free(q.s.p); cv_close(&in); }
    return what;
}
static int pg_calc(const char *sql) { return pg_about(sql, strlen(sql)) == PGC_CALC; }
static int tg_flag(Vdb *d, const char *table, int on, char *err, size_t errlen) {
    VdbBlock b; int rc = vdb_block(d, table, &b, err, errlen); if (rc) return rc;
    if (!!(b.flags & VDB_F_PROGRAMS) != on) { b.flags ^= VDB_F_PROGRAMS; rc = vdb_alter(d, table, &b, b.version, err, errlen); }
    vdb_block_free(&b);
    return rc;
}
/* the table of a trigger by its number: its name now, NULL: gone */
static char *tg_name(Vdb *d, uint32_t db, uint32_t tab) { char e[300], *o = NULL; VReg *r = vd_look(d, e, sizeof e); VrDb *b = r ? vr_find_db_no(r, db) : NULL; if (b && !vr_db_in(r, b, e, sizeof e)) { VrTab *t = vr_find_no(b, tab); if (t && !vr_head(r, t, e, sizeof e)) o = v9_strdup(t->name); } if (r) vr_free(r); return o; }
static char *qp_dup_mem(XMem *m, const char *s) { const size_t n = strlen(s) + 1; char *p = (char *)xm_get(m, n); if (p) memcpy(p, s, n); return p; }
static int pg_nothing(const char *t, char *err, size_t errlen) { CvIn in; Sq q; memset(&q, 0, sizeof q); cv_mem(&in, t, strlen(t)); q.in = &in; q.kind = SQ_VCOL; q.max = strlen(t) + 1; q.err = err; q.errlen = errlen; do sq_next(&q); while (sq_is(&q, ";")); const int rc = q.bad ? q.bad : q.t == SQ_END ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "only one command is allowed here, but another one begins with '%.60s'", (const char *)q.s.p); free(q.s.p); cv_close(&in); return rc; }
typedef struct { PgProg *p; QvObj o; int re; const char *tab; char *use; } PgMade;      /* a program that may be saved: everything about it was looked at. tab: of a trigger, in the database use */
static void pg_plan_free(PgMade *m) { pg_free(m->p); free(m->use); memset(m, 0, sizeof *m); }
static int pg_plan(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, PgMade *m) {
    Vdb *d = r->d; PgProg *p = NULL; int re = 0; uint64_t at; QvObj o; int rc = pg_make(text, n, &p, &re, used, &at, r->err, r->errlen);
    if (rc) { uint32_t line, col; char *w = v9_strdup(r->err); pg_place(text, at, &line, &col); snprintf(r->err, r->errlen, "line %u, column %u: %s", line, col, w); free(w); return rc; }
    memset(&o, 0, sizeof o); o.kind = (uint8_t)p->kind; o.lang = 1; o.name = (char *)(uintptr_t)p->name; o.nname = (uint32_t)strlen(p->name); o.text = (char *)(uintptr_t)p->text; o.ntext = (uint32_t)strlen(p->text); o.head = (char *)(uintptr_t)"{}"; o.nhead = 2;
    m->p = p; if (*used < n && text[*used] == ';') ++*used;
    if (alone) { char *w = qp_dup_mem(r->mem, text + *used); if (w && (rc = pg_nothing(w, r->err, r->errlen))) return rc; }
    int known; if (p->kind == QV_FUNCTION && (x_fn(p->name, strlen(p->name), 0, &known) || known || qp_agg(p->name) >= 0)) rc = QR_NO(VU_E_EXISTS, "%s() is a function of Vcol: choose another name", p->name);
    if (!rc && (o.tab = VR_NONE, o.db = pg_db(d)) == VR_NONE) rc = QR_NO(VU_E_NOTFOUND, "no database '%s' in this file", d->use ? d->use : "");
    const char *tab = p->tab; char *was = d->use; QTab t; memset(&t, 0, sizeof t);
    if (!rc && tab) {
        was = qd_enter(r, &tab); int own = !d->in; if (own) rc = vdb_begin(d, 0, r->err, r->errlen);
        if (!rc && !(rc = qw_tab(r, tab, &t))) {
            o.tab = t.t->no; o.db = t.b->no; tab = qp_dup_mem(r->mem, t.t->name);
            if (vt_is_keys(t.db, t.name) && p->when != 2) rc = QR_NO(VU_E_UNSUPPORTED, "keys are held in memory and written in groups: their triggers are AFTER COMMIT");
            else if (qd_of(r, t.db) != d) rc = QR_NO(VU_E_UNSUPPORTED, "'%s' is a temporary table: it cannot have triggers", tab);
            else if (t.t->parent != VR_NONE) rc = QR_NO(VU_E_ARG, "'%s' is a partition: triggers belong to its table", tab);
            for (uint32_t k = 0; k < p->nof && !rc; k++) if (tg_col(&t.c, p->of[k]) < 0) rc = QR_NO(VU_E_SCHEMA, "the table has no column '%s'", p->of[k]);
            for (uint32_t i = 0; i < p->ni && !rc; i++) for (uint32_t z = 0; z < p->i[i].ninto && !rc; z++) if (p->i[i].into[z].col && tg_col(&t.c, p->i[i].into[z].col) < 0) rc = QR_NO(VU_E_SCHEMA, "the table has no column '%s'", p->i[i].into[z].col);
            vu_schema_free(&t.c);
        }
        if (own && d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
    }
    QvCache *c0;
    if (!rc && tab && !re && !qv_look(d, &c0, r->err, r->errlen) && c0->have) { const QvObj *x = qv_find(&c0->f, o.kind, o.db, o.name); char *t0 = x && x->tab != VR_NONE ? tg_name(d, x->db, x->tab) : NULL; if (x && !t0) re = 1; free(t0); }      /* the table of the old one is gone */
    vt_code = 0; m->o = o; m->re = re; m->tab = tab; m->use = tab && d->use ? v9_strdup(d->use) : NULL; d->use = was;
    return rc;
}
/* CREATE [OR REPLACE] SCRIPT name AS 'text' */
static int pg_plan_script(QRun *r, const char *text, uint64_t n, PgMade *m) {
    Qp own, *p = &own; const char *body = NULL; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem;
    qp_want(p, "create"); if (sq_take(&p->q, "or")) { qp_want(p, "replace"); m->re = 1; }
    qp_want(p, "script"); const char *name = qp_name(p); if (name && !qp_want(p, "as")) { if (sq_next(&p->q) != SQ_STR) QP_NO("the text of the script was expected, as 'text'"); else body = qp_dup(p, p->q.s.p, p->q.s.n); }
    if (!p->q.bad) qp_end(p, 1);
    const int rc = p->q.bad; free(p->q.s.p); cv_close(&p->in); if (rc || !name || !body) return rc ? rc : VU_E_LIMIT;
    QvObj *o = &m->o; o->kind = QV_SCRIPT; o->lang = 1; o->db = pg_db(r->d); o->tab = VR_NONE; o->name = (char *)(uintptr_t)name; o->nname = (uint32_t)strlen(name); o->head = (char *)(uintptr_t)"{}"; o->nhead = 2; o->text = (char *)(uintptr_t)body; o->ntext = (uint32_t)strlen(body);
    return o->db == VR_NONE ? vu_fail(r->err, r->errlen, VU_E_NOTFOUND, "no database '%s' in this file", r->d->use ? r->d->use : "") : VU_OK;
}
static int tg_flagged(Vdb *d, const char *table, int *had, char *err, size_t errlen) { VdbBlock b; const int rc = vdb_block(d, table, &b, err, errlen); if (rc) return rc; *had = (b.flags & VDB_F_PROGRAMS) != 0; vdb_block_free(&b); return VU_OK; }
static int pg_create(QRun *r, const char *text, uint64_t n, int64_t rev, int alone, uint64_t *used) {
    Vdb *d = r->d; PgMade m; memset(&m, 0, sizeof m); int rc = pg_plan(r, text, n, alone, used, &m); char *was = d->use;
    if (!rc) rc = qv_change(d, &m.o, NULL, m.re, rev, r->err, r->errlen);
    if (!rc && m.tab) { d->use = m.use; if ((rc = tg_flag(d, m.tab, 1, r->err, r->errlen))) { char e[300]; qv_change(d, NULL, &m.o, 0, -1, e, sizeof e); } d->use = was; }      /* without the mark it would never run */
    pg_plan_free(&m);
    return rc;
}
static int tl_alter(Vdb *d, int kind, const char *name, const char *to, int off, int64_t rev, char *err, size_t errlen);
static int tr_out(const Vdb *d);
static void tr_ran(Vdb *d);
static int pg_drop(QRun *r, int kind, const char *name, int is, int64_t rev, VdbResult *s) {
    Vdb *d = r->d; QvCache *c; QvObj o; int rc = qv_look(d, &c, r->err, r->errlen); if (rc) return rc;
    const uint32_t db = pg_db(d); QvObj *x = c->have ? qv_find(&c->f, kind, db, name) : NULL; memset(&o, 0, sizeof o);
    if (!x) { if (is) { if (s) qs_say(s, "there is no %s '%s'", qv_kind[kind], name); return VU_OK; } return QR_NO(VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[kind], name); }
    const uint32_t tab = x->tab; o.kind = (uint8_t)kind; o.db = db; o.tab = tab; o.name = (char *)(uintptr_t)name;
    if ((rc = qv_change(d, NULL, &o, 0, rev, r->err, r->errlen))) return rc;
    if (tab != VR_NONE && !(rc = qv_look(d, &c, r->err, r->errlen))) { int more = 0; for (uint32_t k = 0; k < c->f.n; k++) more |= c->f.o[k].kind == QV_TRIGGER && c->f.o[k].db == db && c->f.o[k].tab == tab; char *t = more ? NULL : tg_name(d, db, tab); if (t) rc = tg_flag(d, t, 0, r->err, r->errlen); free(t); }
    return rc;
}
static int pg_cells(QRun *r, VdbResult *s, uint32_t w, const char *const *name, const XVal *v) {      /* one more row of the answer */
    if (!s->ncol) { s->ncol = s->rows.w = w; const char **n = (const char **)qr_get(r, (w + 1) * sizeof *n); if (!n) return QR_BIG(); for (uint32_t k = 0; k < w; k++) if (!(n[k] = qp_dup_mem(&s->mem, name[k]))) return QR_BIG(); s->name = n; }
    int rc = qr_room(r, &s->mem, &s->rows); if (rc) return rc;
    XCtx c; memset(&c, 0, sizeof c); c.mem = &s->mem; c.err = r->err; c.errlen = r->errlen;
    for (uint32_t k = 0; k < w; k++) { XVal *o = &s->rows.v[s->rows.n * w + k]; *o = v[k]; if (xv_long(o) && xv_copy(&c, v[k].t, v[k].v.p, v[k].n, o)) return c.code; }
    s->rows.n++;
    return VU_OK;
}
static XVal pg_txt(const char *t) { return t ? xv_bytes(XV_TEXT, t, strlen(t)) : xv_null(); }
static int pg_call(QRun *r, const char *name, XE **a, uint32_t n, VdbResult *s) {
    Vdb *d = r->d; int rc = VU_OK; const int own = !d->in; XVal *v = (XVal *)qr_get(r, ((uint64_t)n + 1) * sizeof *v); if (!v) return QR_BIG();
    for (int t = 0;; t++) {                                           /* alone it is a transaction, and like every command it begins again when somebody else was faster */
        PgFrame *f = NULL; const uint32_t mark = d->nev; r->err[0] = 0;
        if (own && (rc = vdb_begin(d, t > 4, r->err, r->errlen))) return rc;
        QFrame none = {NULL, NULL, NULL, NULL}; QSel q; QPlan pl; QScope sc = {&pl, 0, 0, NULL, 0}; memset(&q, 0, sizeof q); memset(&pl, 0, sizeof pl); pl.q = &q; XCtx c = qx_ctx(r, &none, r->mem);
        for (uint32_t k = 0; k < n && !rc; k++) if (!(rc = t ? VU_OK : qn_bind(r, a[k], &sc)) && x_eval(&c, a[k], &v[k])) rc = c.code;
        if (!rc) rc = pg_invoke(r, name, QV_PROCEDURE, v, n, &f);
        if (!rc) rc = tg_flush(d, mark, r->err, r->errlen); else tg_drop(d, mark);
        if (!rc && own) rc = vdb_commit(d, r->err, r->errlen);
        if (own && d->in) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); }
        if (!rc) {
            const char *nm[256]; XVal o[256]; uint32_t w = 0;
            for (uint32_t k = 0; k < f->p->npar && w < 256; k++) if (f->p->v[k].mode) { nm[w] = f->p->v[k].name; o[w++] = f->v[k].v; }
            if (w) rc = pg_cells(r, s, w, nm, o);
            else if (f->last) for (uint64_t k = 0; k < f->last->rows.n && !rc; k++) rc = pg_cells(r, s, f->last->ncol, f->last->name, f->last->rows.v + k * f->last->rows.w);
            if (!rc && f->last && !w && !s->ncol) { s->ncol = s->rows.w = f->last->ncol; const char **x = (const char **)qr_get(r, ((uint64_t)s->ncol + 1) * sizeof *x); if (!x) rc = QR_BIG(); else { for (uint32_t k = 0; k < s->ncol; k++) x[k] = qp_dup_mem(&s->mem, f->last->name[k]); s->name = x; } }
            if (w > 255) rc = QR_NO(VU_E_LIMIT, "too many values");
        }
        if (f) pg_leave(f);
        if (own && rc == VU_E_CONFLICT && t < 8) { rc = VU_OK; free(d->said); d->said = NULL; v9_sleep_ms(1u << (t < 6 ? t : 6)); continue; }
        return rc;
    }
}
/* a named text of commands, one after the other: they may begin and end transactions */
static int pg_script(QRun *r, const char *name, VdbResult *s) {
    Vdb *d = r->d; int rc; if (d->frame || d->script) return QR_NO(VU_E_ARG, "RUN cannot stand inside a program or a script");
    QvObj *o = pg_object(r, QV_SCRIPT, name, &rc); if (!o) return rc ? rc : QR_NO(VU_E_NOTFOUND, "there is no script '%s'", name);
    char *text = v9_strdup(o->text); pg_let_go(d); const char *at = text; const int in = d->in && !tr_out(d); VdbResult *last = NULL; d->script = 1; tr_ran(d);
    while (!rc) {
        while (isspace((uint8_t)*at) || *at == ';') at++;
        if (!*at) break;
        const char *here = at; VdbResult *a = NULL;
        if ((rc = vdb_exec_go(d, at, NULL, 0, &at, &a, r->err, r->errlen))) { uint32_t line, col; char *w = v9_strdup(r->err); pg_place(text, (uint64_t)(here - text), &line, &col); snprintf(r->err, r->errlen, "script '%s', line %u: %s", name, line, w); free(w); break; }
        s->changed += a->changed; if (a->ncol) { vdb_result_free(last); last = a; } else vdb_result_free(a);
    }
    d->script = 0; if (!in && d->in && !tr_out(d)) { char e[8]; vdb_rollback(d, NULL, e, sizeof e); if (!rc) rc = QR_NO(VU_E_ARG, "script '%s' left its transaction open: it was rolled back", name); }
    for (uint64_t k = 0; last && k < last->rows.n && !rc; k++) rc = pg_cells(r, s, last->ncol, last->name, last->rows.v + k * last->rows.w);
    vdb_result_free(last); free(text);
    return rc;
}
/* text begins with the command. used: how much of it */
/* the end of the command: a semicolon, or nothing more */
static uint64_t pg_end(Qp *p, int alone) { if (!alone && sq_take(&p->q, ";")) return p->in.at; qp_end(p, alone); return p->in.at; }
static int pg_command(QRun *r, const char *text, uint64_t n, int what, int alone, uint64_t *used, VdbResult *s) {
    Vdb *d = r->d; int rc = VU_OK, kind = 0, is = 0, off = 0; const char *name = NULL, *to = NULL; XE **a = NULL; uint32_t na = 0; const char *body = NULL;
    if (what == PGC_RIGHTS) return rg_command(r, text, n, alone, used, s);
    if (what == PGC_FILES) return fl_command(r, text, n, alone, used, s);
    if (what == PGC_SHEET) return sh_command(r, text, n, alone, used, s);
    if (what == PGC_CALC) return QR_NO(VU_E_UNSUPPORTED, "CALC with a formula is a command of the .qvcol, not of SQL: write it there and run it (vcol-query write, vcol-query run)");
    if (what == PGC_CALCSET) return cq_set(r, text, n, alone, used, s);
    if (what >= PGC_KEY) return rt_command(r, text, n, what, alone, used, s);
    if ((what <= PGC_ALTER || what == PGC_TEXT) && (rc = rg_need(d, NULL, NULL, RG_GRANT, r->err, r->errlen))) return rc;      /* programs run with all rights */
    if (d->in && what <= PGC_ALTER) return QR_NO(VU_E_UNSUPPORTED, "programs are not made, changed or dropped inside a transaction");
    if (what <= PGC_ALTER && qv_shut(d)) return QR_NO(VU_E_PERM, "programs cannot be made, changed or dropped over this connection");
    if (what == PGC_MAKE) { while (isspace((uint8_t)*text) || *text == ';') { text++; n--; ++*used; } uint64_t u = 0; rc = pg_create(r, text, n, -1, alone, &u); *used += u; return rc; }
    Qp own, *p = &own; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem;
    do sq_next(&p->q); while (sq_is(&p->q, ";"));
    if (what == PGC_CALL) { if ((name = qp_name(p)) && !qp_want(p, "(") && !sq_take(&p->q, ")")) { do { XE *e = qp_expr(p); if (!e || qp_more(p, &a, na, sizeof *a)) break; a[na++] = e; } while (sq_take(&p->q, ",")); if (!p->q.bad) qp_want(p, ")"); } }
    else if (what == PGC_RUN) name = qp_name(p);
    else if (what == PGC_SCRIPT) { if (sq_take(&p->q, "or")) { qp_want(p, "replace"); is = 1; } sq_next(&p->q); if ((name = qp_name(p)) && !qp_want(p, "as")) { if (sq_next(&p->q) != SQ_STR) QP_NO("the text of the script was expected, as 'text'"); else body = qp_dup(p, p->q.s.p, p->q.s.n); } }
    else if (what == PGC_DROP) { sq_next(&p->q); kind = pg_word(&p->q); if (sq_take(&p->q, "if")) { qp_want(p, "exists"); is = 1; } if ((name = qp_name(p)) && kind == QV_TRIGGER && sq_take(&p->q, "on")) qp_tab(p); }
    else if (what == PGC_ALTER) { sq_next(&p->q); kind = pg_word(&p->q); off = -1; if ((name = qp_name(p))) { if (kind != QV_TRIGGER || qp_look(p, "rename")) { if (!qp_want(p, "rename") && !qp_want(p, "to")) to = qp_name(p); } else if (!(off = sq_take(&p->q, "disable")) && qp_want(p, "enable")) name = NULL; } }
    else if (what == PGC_SHOW) { sq_next(&p->q); kind = sq_is(&p->q, "triggers") ? 1 : sq_is(&p->q, "functions") ? 2 : sq_is(&p->q, "procedures") ? 3 : sq_is(&p->q, "scripts") ? 4 : 0; }
    else if (what == PGC_TEXT) { sq_next(&p->q); sq_next(&p->q); kind = pg_word(&p->q); name = qp_name(p); }
    if (!p->q.bad) { *used = pg_end(p, alone); }
    rc = p->q.bad; free(p->q.s.p); cv_close(&p->in); if (rc) return rc;
    QvCache *c;
    if (what == PGC_CALL) return p->nparam ? QR_NO(VU_E_ARG, "CALL takes values, not parameters") : pg_call(r, name, a, na, s);
    if (what == PGC_RUN) return pg_script(r, name, s);
    if (what == PGC_ALTER) return tl_alter(d, kind, name, to, off, -1, r->err, r->errlen);
    if (what == PGC_DROP) return pg_drop(r, kind, name, is, -1, s);
    if (what == PGC_SCRIPT) { QvObj o; memset(&o, 0, sizeof o); o.kind = QV_SCRIPT; o.lang = 1; o.db = pg_db(d); o.tab = VR_NONE; o.name = (char *)(uintptr_t)name; o.nname = (uint32_t)strlen(name); o.head = (char *)(uintptr_t)"{}"; o.nhead = 2; o.text = (char *)(uintptr_t)body; o.ntext = (uint32_t)strlen(body); return qv_change(d, &o, NULL, is, -1, r->err, r->errlen); }
    if ((rc = qv_look(d, &c, r->err, r->errlen))) return rc;
    const uint32_t db = pg_db(d);
    if (what == PGC_TEXT) { const QvObj *x = c->have ? qv_find(&c->f, kind, db, name) : NULL; if (!x) return QR_NO(VU_E_NOTFOUND, "there is no %s '%s'", qv_kind[kind], name); static const char *const nm[] = {"name", "text"}; const XVal v[] = {pg_txt(x->name), pg_txt(x->text)}; return pg_cells(r, s, 2, nm, v); }
    static const char *const nm[] = {"kind", "name", "table", "state"};
    for (uint32_t k = 0; c->have && k < c->f.n && !rc; k++) {
        const QvObj *x = &c->f.o[k]; if (x->db != db || (kind && x->kind != kind) || x->kind < 1 || x->kind > QV_SCRIPT) continue;
        char *t = x->tab != VR_NONE ? tg_name(d, x->db, x->tab) : NULL; const XVal v[] = {pg_txt(qv_kind[x->kind]), pg_txt(x->name), pg_txt(t), pg_txt(!c->trusted ? "not approved" : x->flags & 1 ? "off" : x->tab != VR_NONE && !t ? "without its table" : "on")}; rc = pg_cells(r, s, 4, nm, v); free(t);
    }
    if (!rc && !s->ncol) { const char **z = (const char **)qr_get(r, 4 * sizeof *z); if (!z) return QR_BIG(); memcpy(z, nm, sizeof nm); s->name = z; s->ncol = s->rows.w = 4; }
    return rc;
}

/* one database went from the file from into d, as the database to: its programs follow. what 0: before that, may they? */
static int qv_bring(Vdb *d, const char *from, const char *name, const char *to, int what, char *err, size_t errlen) {
    Vdb *s = NULL; VdbOpt o; QvCache *c; VReg *a = NULL, *b = NULL; VrDb *x, *y; char *was = d->use; char *p = qv_path(from); V9Stat st; const int there = !v9_stat(p, &st); free(p); memset(&o, 0, sizeof o); o.read_only = 1;
    if (!there && !what) return VU_OK;
    int rc = vdb_open(from, &o, &s, err, errlen); if (rc) return rc;
    if (!(rc = qv_look(s, &c, err, errlen)) && (!(a = vd_look(s, err, errlen)) || !(b = vd_look(d, err, errlen)))) rc = vu_classify(0, err);
    if (!rc && !(rc = vr_need(a, name, NULL, &x, NULL, err, errlen))) {
        int mine = 0; for (uint32_t k = 0; c->have && k < c->f.n; k++) mine |= c->f.o[k].db == x->no;
        if (mine) rc = qv_may_run(s, &c, err, errlen);
        if (!rc && what && !(rc = vr_need(b, to, NULL, &y, NULL, err, errlen))) {
            for (uint32_t k = 0; c->have && k < c->f.n && !rc; k++) {
                QvObj q = c->f.o[k]; VrTab *t; if (q.db != x->no) continue;
                q.made = NULL; q.db = y->no;
                if (q.tab != VR_NONE) { char *n = tg_name(s, x->no, q.tab), e[300]; VrTab *u = NULL; if (n && !vr_need(b, to, n, &y, &t, e, sizeof e)) u = t; free(n); vt_code = 0; if (!u) continue; q.tab = u->no; }      /* its table is gone */
                rc = qv_change(d, &q, NULL, 1, -1, err, errlen);
            }
            d->use = v9_strdup(to);
            for (uint32_t k = 0; k < y->nt && !rc; k++) {             /* a mark without programs would only be in the way */
                VrTab *t = &y->t[k]; VRules *ru; QvCache *z; int has = 0; if (t->parent != VR_NONE || (rc = vr_head(b, t, err, errlen)) || (rc = vt_rules(b, t, &ru, err, errlen)) || !(ru->flags & VDB_F_PROGRAMS) || (rc = qv_look(d, &z, err, errlen))) continue;
                for (uint32_t q = 0; z->have && q < z->f.n; q++) has |= z->f.o[q].kind == QV_TRIGGER && z->f.o[q].db == y->no && z->f.o[q].tab == t->no;
                if (!has) rc = tg_flag(d, t->name, 0, err, errlen);
            }
            free(d->use); d->use = was;
        }
    }
    if (a) vr_free(a);
    if (b) vr_free(b);
    char e[300]; vdb_close(s, e, sizeof e); vt_code = 0;
    return rc;
}

/* ---- the calls for a tool that edits programs */
int vdb_code_put(Vdb *d, const char *text, int64_t revision, char *err, size_t errlen) {
    VD_BEGIN(d); if (!text) return vu_fail(err, errlen, VU_E_ARG, "invalid argument"); if (d->in) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "programs are not made, changed or dropped inside a transaction");
    if (rg_need(d, NULL, NULL, RG_GRANT, err, errlen)) return VU_E_PERM;
    XMem m = {0}; QRun r = tg_begin(d, &m, err, errlen); uint64_t used; while (isspace((uint8_t)*text)) text++;
    const int rc = pg_create(&r, text, strlen(text), revision, 1, &used); xm_free(&m); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
int vdb_code_drop(Vdb *d, const char *kind, const char *name, int64_t revision, char *err, size_t errlen) {
    VD_BEGIN(d); int k = 0; if (!kind || !name) return vu_fail(err, errlen, VU_E_ARG, "invalid argument"); if (d->in) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "programs are not made, changed or dropped inside a transaction");
    for (int z = 1; z <= QV_SCRIPT; z++) if (!strcmp(kind, qv_kind[z])) k = z;
    if (!k) return vu_fail(err, errlen, VU_E_ARG, "there are triggers, functions, procedures and scripts, no '%s'", kind);
    if (rg_need(d, NULL, NULL, RG_GRANT, err, errlen)) return VU_E_PERM;
    XMem m = {0}; QRun r = tg_begin(d, &m, err, errlen); const int rc = pg_drop(&r, k, name, 0, revision, NULL); xm_free(&m); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
/* {"ok":true,"kind","name"} or {"ok":false,"line","column","length","message"}. Nothing is saved and nothing runs */
int vdb_code_check(const char *text, WJBuf *o, char *err, size_t errlen) {
    VU_ERR; if (!text || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    char e[500] = ""; PgProg *p; int re; uint64_t used, at = 0; uint32_t line, col; const uint64_t n = strlen(text);
    if (!pg_make(text, n, &p, &re, &used, &at, e, sizeof e)) { vu_f(o, "{\"ok\":true,\"kind\":\"%s\",\"name\":", qv_kind[p->kind]); vu_q(o, p->name); vu_s(o, "}"); pg_free(p); return VU_OK; }
    uint64_t end = at; while (end < n && (isalnum((uint8_t)text[end]) || text[end] == '_' || (text[end] & 0x80))) end++;
    pg_place(text, at, &line, &col); vu_f(o, "{\"ok\":false,\"line\":%u,\"column\":%u,\"length\":%llu,\"message\":", line, col, VU_U(end > at ? end - at : at < n)); vu_q(o, e); vu_s(o, "}");
    return VU_OK;
}
void vdb_code_watch(Vdb *d, int (*step)(void *who, Vdb *d), void *who) { if (d) { d->pause = step; d->pauser = who; } }
static void pg_json(XCtx *c, const XVal *v, WJBuf *o) { const uint64_t at = o->n; if (v->t == XV_BYTES) { vu_s(o, "\"\\\\x"); for (uint64_t k = 0; k < v->n && k < 1000; k++) vu_f(o, "%02x", v->v.p[k]); vu_s(o, "\""); } else if (xj_put(c, v, o)) { o->n = at; vu_s(o, "null"); } }
int vdb_code_state(Vdb *d, WJBuf *o, char *err, size_t errlen) {
    VU_ERR; if (!d || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    XMem m = {0}; m.max = 64u << 20; char e[300]; XCtx c; memset(&c, 0, sizeof c); c.mem = &m; c.err = e; c.errlen = sizeof e; QRun r = tg_begin(d, &m, e, sizeof e);
    vu_s(o, "[");
    for (PgFrame *f = (PgFrame *)d->frame; f; f = f->up) {
        uint32_t line, col; pg_place(f->p->text, f->p->i[f->pc].at, &line, &col); int some = 0;
        if (f != (PgFrame *)d->frame) vu_s(o, ",");
        vu_f(o, "{\"kind\":\"%s\",\"name\":", qv_kind[f->p->kind]); vu_q(o, f->p->name); vu_f(o, ",\"line\":%u,\"column\":%u,\"values\":{", line, col);
        for (uint32_t k = 0; k < f->p->nv; k++) {
            const PgDef *v = &f->p->v[k]; PgRow *w = v->kind == PV_NEW ? f->nw : v->kind == PV_OLD ? f->ol : NULL;
            if ((v->kind == PV_NEW || v->kind == PV_OLD) && !w) continue;
            if (!v->name) continue;                                  /* the value of a CASE */
            if (some++) vu_s(o, ",");
            vu_q(o, v->name); vu_s(o, ":");
            if (v->kind == PV_ONE || v->kind == PV_LOOP) pg_json(&c, &f->v[k].v, o);
            else if (w) { vu_s(o, "{"); for (uint32_t z = 0; z < w->c->n; z++) { XVal x; if (z) vu_s(o, ","); vu_q(o, w->c->f[z].name); vu_s(o, ":"); if (pg_cell(&r, w, w->c->f[z].name, &x)) x = xv_null(); pg_json(&c, &x, o); } vu_s(o, "}"); }
            else {                                                    /* the row of a loop */
                const PgVar *l = &f->v[k]; vu_s(o, "{");
                if (l->res && l->at && l->at <= l->res->rows.n) for (uint32_t z = 0; z < l->res->ncol; z++) { if (z) vu_s(o, ","); vu_q(o, l->res->name[z]); vu_s(o, ":"); pg_json(&c, &l->res->rows.v[(l->at - 1) * l->res->rows.w + z], o); }
                vu_s(o, "}");
            }
        }
        vu_s(o, "}}");
    }
    vu_s(o, "]"); xm_free(&m); vt_code = 0;
    return VU_OK;
}
