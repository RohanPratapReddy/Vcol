/* flow.c: the log of changes. A collection of documents with "changeStreamPreAndPostImages": {"enabled": true} writes every change into the collection system.changes of its database, in the
 * same commit: whoever changes it, with documents or with SQL. $changeStream reads it (nosql/stream.c). Its documents go by themselves after some days (nosql/age.c). db.c includes this file.
 *   _id {"_data": 16 hex digits of the time in ms, 8 of the place in its commit, 8 random}; op, tab (the id of the table), db, coll, wt (the time), key, before, after */

#define FL_LOG "system.changes"
typedef struct { VuBuild b[2]; VuField f[2]; uint32_t n, rnd; int64_t ms; int on; } VFlow;
static void fl_free(VFlow *l) { if (l->on) { vu_build_free(&l->b[0]); vu_build_free(&l->b[1]); } l->on = 0; }
static void fl_full(WJBuf *o, const char *name, const WJBuf *id, const uint8_t *d, uint64_t n) {      /* ,"name":{"_id":..,the rest} */
    vu_f(o, ",\"%s\":{\"_id\":", name); wjb_put(o, id->p, id->n);
    uint64_t k = 1; while (k < n && isspace(d[k])) k++;
    if (k < n && d[k] != '}') { vu_s(o, ","); wjb_put(o, d + k, n - k); } else vu_s(o, "}");
}
/* one change. before, after: the texts of the document without its _id, NULL: there is none */
static int fl_add(VFlow *l, const VrDb *b, const VrTab *t, const WJBuf *id, const WJBuf *before, const WJBuf *after, char *err, size_t errlen) {
    WJBuf o = {0}; char key[64], tab[33];
    if (before && after && before->n == after->n && !memcmp(before->p, after->p, after->n)) return VU_OK;
    vd_hex(t->id, tab);
    snprintf(key, sizeof key, "{\"_data\":\"%016llx%08x%08x\"}", (unsigned long long)l->ms, l->n++, l->rnd);
    vu_f(&o, "{\"op\":\"%s\",\"tab\":\"%s\",\"db\":", !before ? "insert" : after ? "update" : "delete", tab); vu_q(&o, b->name); vu_s(&o, ",\"coll\":"); vu_q(&o, t->name);
    vu_f(&o, ",\"wt\":{\"$date\":{\"$numberLong\":\"%lld\"}},\"key\":", (long long)l->ms); wjb_put(&o, id->p, id->n);
    if (before) fl_full(&o, "before", id, before->p, before->n);
    if (after) fl_full(&o, "after", id, after->p, after->n);
    vu_s(&o, "}");
    int rc = vu_build_put(&l->b[0], &l->f[0], (const uint8_t *)key, strlen(key)) || vu_build_put(&l->b[1], &l->f[1], o.p, o.n) ? vu_fail(err, errlen, VU_E_DATA, "a change does not fit into the log of changes") : VU_OK;
    free(o.p);
    return rc;
}
static int fl_text(const W5In *c, uint64_t r, WJBuf *o) { WJBuf t = {0}; const uint8_t *p; uint64_t n; o->n = 0; const int bad = vu_null(c, r) || vu_cell_text(c, r, &t, &p, &n); if (!bad) wjb_put(o, p, n); free(t.p); return bad; }
/* what these operations will change, before they do. The caller has the writers' lock */
static int fl_look(VFlow *l, VTx *x, VrDb *b, VrTab *t, const VRules *r, const W5Op *ops, uint32_t n, char *err, size_t errlen) {
    memset(l, 0, sizeof *l);
    if (!r->flow || t->parent != VR_NONE) return VU_OK;
    uint8_t z[4]; if (v9_random_bytes(z, 4)) return vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    l->on = 1; l->rnd = box_g32(z); l->ms = vu_now_ms(); W5Many *s = NULL; int rc = VU_OK; WJBuf id = {0}, was = {0}, now = {0};
    l->f[0].name = (char *)(uintptr_t)"_id"; l->f[0].name_len = 3; strcpy(l->f[0].type, "text"); l->f[1].name = (char *)(uintptr_t)"doc"; l->f[1].name_len = 3; strcpy(l->f[1].type, "json");
    uint32_t col[2] = {0, 0};
    if (t->nseg) { if (!(s = vt_open_tab(x->file, x->r, b, t, err, errlen))) { rc = vu_classify(0, err); goto out; } const int64_t c0 = w5set_find_name(s, (const uint8_t *)"_id", 3), c1 = w5set_find_name(s, (const uint8_t *)"doc", 3); if (c0 < 0 || c1 < 0) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "table '%s' is no collection: its changes cannot be kept", t->name); goto out; } col[0] = (uint32_t)c0; col[1] = (uint32_t)c1; }
    for (uint32_t k = 0; k < n && !rc; k++) {
        const W5Op *o = &ops[k]; const int put = o->op == W5OP_APPEND || o->op == W5OP_UPSERT; const int ci = o->in ? is_named(o->in, o->ncols, (const uint8_t *)"_id", 3) : -1, cd = o->in ? is_named(o->in, o->ncols, (const uint8_t *)"doc", 3) : -1;
        uint64_t m = put ? (o->ncols ? o->in[0].rows : 0) : o->nrows, *there = NULL;
        if (put && m && (ci < 0 || cd < 0)) { rc = vu_fail(err, errlen, VU_E_SCHEMA, "table '%s' is no collection: its changes cannot be kept", t->name); break; }
        if (o->op == W5OP_UPSERT && s && m) {                         /* which of them are there already */
            uint64_t *rows = NULL, *ends = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8); there = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
            if (w5set_find_many(s, col[0], &o->in[ci], &rows, ends, err, errlen)) rc = vu_classify(0, err);
            else for (uint64_t q = 0; q < m; q++) there[q] = ends[q] > (q ? ends[q - 1] : 0) ? rows[q ? ends[q - 1] : 0] : UINT64_MAX;
            free(rows); free(ends);
        }
        for (uint64_t a = 0; a < m && !rc; a += 1024) {
            const uint64_t c = m - a < 1024 ? m - a : 1024; uint64_t pick[1024]; uint32_t np = 0; VRows v = {0};
            if (!put || there) { for (uint64_t q = 0; q < c; q++) { const uint64_t w = put ? there[a + q] : o->rows[a + q]; if (w != UINT64_MAX) pick[np++] = w; } if (np && (!s || vt_rows_get(s, col, 2, pick, 0, np, &v, err, errlen))) { rc = s ? vu_classify(0, err) : vu_fail(err, errlen, VU_E_ARG, "the table has no such row"); break; } }
            for (uint64_t q = 0, y = 0; q < c && !rc; q++) {
                const int old = !put || (there && there[a + q] != UINT64_MAX); int bad = 0;
                if (old) { bad = fl_text(&v.in[0], y, &id) || fl_text(&v.in[1], y, &was); y++; }
                else bad = fl_text(&o->in[ci], a + q, &id);
                if (o->op != W5OP_DELETE && cd >= 0) bad |= fl_text(&o->in[cd], a + q, &now);
                if (bad) rc = vu_fail(err, errlen, VU_E_DATA, "table '%s': a document cannot be written to the log of changes", t->name);
                else if (o->op == W5OP_DELETE || cd >= 0) rc = fl_add(l, b, t, &id, old ? &was : NULL, o->op == W5OP_DELETE ? NULL : &now, err, errlen);
            }
            if (np) vt_rows_free(&v);
        }
        free(there);
    }
out:
    free(id.p); free(was.p); free(now.p); if (s) w5set_close(s);
    if (rc) fl_free(l);
    return rc;
}
static int fl_put(VFlow *l, VTx *x, const char *db, char *err, size_t errlen) {      /* the change itself is written, in this transaction */
    if (!l->on) return VU_OK;
    int rc = VU_OK;
    if (l->b[0].rows) {
        W5In in[2]; W5Keep keep = {0}; memset(in, 0, sizeof in); l->on = 0;
        for (int k = 0; k < 2; k++) vu_build_done(&l->b[k], &l->f[k], &in[k], &keep);
        const W5Op op = {.op = W5OP_APPEND, .in = in, .ncols = 2}; VrDb *b; VrTab *t;
        if (vr_need(x->r, db, FL_LOG, &b, &t, err, errlen)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the log of changes '%s' is gone: switch changeStreamPreAndPostImages on again with collMod, or off", FL_LOG);
        else rc = vd_run(x, db, FL_LOG, &op, 1, (VKeep){0, NULL, NULL, 0, 0}, NULL, err, errlen);
        w5b_keep_free(&keep);
    }
    fl_free(l);
    return rc;
}
