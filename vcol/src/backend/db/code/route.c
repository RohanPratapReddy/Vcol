/* route.c: one text for everything. vdb_exec takes the commands of SQL one after the other, and between them those of keys, documents and the cluster; each goes where it belongs:
 *   tables, rows, versions, documents and keys into the .vcol; triggers, functions, procedures, scripts, users, rights, sheets and the map of the cluster into the .qvcol beside it.
 *   KEY set colour 'dark red'; KEY 'incr', 'n';      words, with or without commas
 *   CLUSTER INFO;                                    the same as KEY cluster info
 *   {"insert": "docs", "documents": [{"x": 1}]};     a document command as JSON, or DOCUMENT '{..}'
 * An answer of keys is one row with one value; of documents one row for each, or one row with the whole answer. db.c includes it. */

/* where the JSON object that begins at text ends; 0: it has no end */
static uint64_t rt_json(const char *t, uint64_t n) {
    uint64_t deep = 0; int in = 0;
    for (uint64_t k = 0; k < n; k++) {
        const char c = t[k];
        if (in) { if (c == '\\') k++; else if (c == '"') in = 0; continue; }
        if (c == '"') in = 1; else if (c == '{' || c == '[') deep++; else if ((c == '}' || c == ']') && !--deep) return k + 1;
    }
    return 0;
}
/* which file a command changes */
static const char *rt_goes(int what) { return (what >= PGC_MAKE && what <= PGC_ALTER) || what == PGC_RIGHTS || what == PGC_CLUSTER || what == PGC_SHEET || what == PGC_CALCSET ? "qvcol" : "vcol"; }
/* a document as people write it: {"$numberInt":"1"} is 1. Other marks ($oid, $date ..) stay */
static void rt_plain(const WJDoc *d, uint64_t x, WJBuf *o) {
    const WJNode *n = &d->node[x]; uint64_t at = x + 1;
    if (n->t == WJ_ARR) { vu_s(o, "["); for (uint64_t k = 0; k < n->n; k++, at = wj_next(d, at)) { if (k) vu_s(o, ","); rt_plain(d, at, o); } vu_s(o, "]"); return; }
    if (n->t != WJ_OBJ) { wj_dump(d, x, 0, o); return; }
    if (n->n == 2 && d->node[x + 2].t == WJ_STR) {
        const WJNode *a = &d->node[x + 1], *b = a + 1; const uint8_t *t = d->text + a->v.s.a, *v = d->text + b->v.s.a; const uint64_t l = a->v.s.b, m = b->v.s.b;
        if (((l == 10 && !memcmp(t, "$numberInt", 10)) || (l == 11 && !memcmp(t, "$numberLong", 11)) || (l == 13 && !memcmp(t, "$numberDouble", 13))) && m && *v != 'N' && *v != 'I' && !(m > 1 && v[1] == 'I')) { wjb_put(o, v, m); return; }
    }
    vu_s(o, "{");
    for (uint64_t k = 0; k + 1 < n->n; k += 2) { if (k) vu_s(o, ","); wj_dump(d, at, 0, o); vu_s(o, ":"); at = wj_next(d, at); rt_plain(d, at, o); at = wj_next(d, at); }
    vu_s(o, "}");
}
static int rt_value(QRun *r, const WJDoc *d, uint64_t x, VdbResult *s) {
    WJBuf b = {0}; XVal *v = qs_row(r, s); uint8_t *z; rt_plain(d, x, &b); z = v ? (uint8_t *)qr_get(r, b.n + 1) : NULL;
    if (z) { memcpy(z, b.p, (size_t)b.n); z[b.n] = 0; *v = xv_bytes(XV_JSON, z, b.n); }
    free(b.p); return z ? VU_OK : QR_BIG();
}
static int rt_doc(QRun *r, const char *cmd, uint64_t n, VdbResult *s) {
    WJBuf o = {0}; WJDoc d; wj_init(&d); static const char *const one[] = {"answer"}, *const each[] = {"document"};
    int rc = vdb_doc_go(r->d, cmd, n, &o, r->err, r->errlen);
    if (rc) { free(o.p); return rc > 0 ? VU_E_OTHER : rc; }
    const int64_t x = wj_parse(&d, o.p, o.n), cu = x < 0 ? -1 : ov_get(&d, x, "cursor"), l = cu < 0 ? -1 : ov_get(&d, cu, "firstBatch"), many = x < 0 ? -1 : ov_get(&d, x, "n");
    if (x < 0) rc = QR_NO(VU_E_OTHER, "the answer cannot be read");
    else if (ov_get(&d, x, "writeErrors") >= 0) { wjb_put(&o, "", 1); rc = QR_NO(VU_E_DATA, "%.400s", (const char *)o.p); }
    else if (l >= 0 && d.node[l].t == WJ_ARR) { uint64_t at = (uint64_t)l + 1; rc = qs_head(r, s, 1, each); for (uint64_t k = 0; k < d.node[l].n && !rc; k++, at = wj_next(&d, at)) rc = rt_value(r, &d, at, s); }
    else { if (many >= 0 && d.node[many].t == WJ_INT && d.node[many].v.i > 0) s->changed = (uint64_t)d.node[many].v.i; if (!(rc = qs_head(r, s, 1, one))) rc = rt_value(r, &d, (uint64_t)x, s); }
    wj_free(&d); free(o.p);
    return rc;
}
static int rt_key(QRun *r, uint32_t na, const char **a, const uint64_t *n, VdbResult *s) {
    Vdb *d = r->d; WJBuf o = {0}, j = {0}; int rc; XVal v = xv_null(); static const char *const head[] = {"answer"};
    if (d->in) rc = pg_key_run(r, na, a, n, &o);
    else {                                                            /* a commit of its own */
        VdbKeyOpt how = {VDB_R_EACH, 0}; VdbKeys *k = NULL; char *use = d->use ? v9_strdup(d->use) : NULL, e[8];
        if (!(rc = pg_key_may(r, a, n)) && !(rc = vdb_key_open(d, &how, &k, r->err, r->errlen))) {
            VdbKeyConn *c = vdb_key_connect(k); pg_key_db(c, use);
            if ((rc = vdb_key(c, na, a, n, &o, r->err, r->errlen)) > 0) rc = VU_E_OTHER;
            vdb_key_leave(c);
            const int shut = vdb_key_close(k, rc ? e : r->err, rc ? sizeof e : r->errlen); if (shut) { vdb_key_abandon(k); if (!rc) rc = shut; }
        }
        if (use) { free(d->use); d->use = use; }
        if (!rc && o.n && o.p[0] == '-') { uint64_t w = 1; while (w < o.n && o.p[w] != '\r') w++; rc = QR_NO(VU_E_DATA, "KEY: %.*s", (int)(w - 1), (const char *)o.p + 1); }
    }
    if (!rc && o.n && !pg_answer(o.p, o.p + o.n, &j, &v, 0)) rc = QR_NO(VU_E_UNSUPPORTED, "KEY: this kind of answer cannot be shown here");
    if (!rc && !(rc = qs_head(r, s, 1, head))) {
        XVal *x = qs_row(r, s); uint8_t *z = v.t == XV_TEXT || v.t == XV_JSON || v.t == XV_BYTES ? (uint8_t *)qr_get(r, v.n + 1) : NULL;
        if (!x || (!z && xv_long(&v))) rc = QR_BIG(); else { *x = v; if (z) { memcpy(z, v.v.p, (size_t)v.n); z[v.n] = 0; x->v.p = z; } }
    }
    free(o.p); free(j.p);
    return rc;
}
static int rt_command(QRun *r, const char *text, uint64_t n, int what, int alone, uint64_t *used, VdbResult *s) {
    char e[8]; Qp own, *p = &own; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem; (void)e;
    const char *cmd = NULL, **a = NULL; uint64_t len = 0, *an = NULL; uint32_t na = 0; int rc = VU_OK;
    do sq_next(&p->q); while (sq_is(&p->q, ";"));
    if (what == PGC_DOC && sq_is(&p->q, "{")) {
        const uint64_t at = p->q.from; cmd = text + at; len = rt_json(cmd, n - at);
        if (!len) QP_NO("the JSON of this command has no end"); else p->in.at = at + len;
    } else if (what == PGC_DOC) { if ((cmd = qp_text(p))) len = strlen(cmd); }
    else {
        if (!(a = (const char **)qr_get(r, (n / 2 + 3) * sizeof *a)) || !(an = (uint64_t *)qr_get(r, (n / 2 + 3) * 8))) rc = QR_BIG();
        if (!rc && what == PGC_CLUSTER) { a[0] = "cluster"; an[0] = 7; na = 1; }
        while (!rc && !p->q.bad) {
            char sign[2] = ""; sq_next(&p->q);
            if (p->q.t == SQ_END || sq_is(&p->q, ";")) { p->q.back = 1; break; }
            if (sq_is(&p->q, ",") && na) continue;
            if (sq_is(&p->q, "-") || sq_is(&p->q, "+")) { sign[0] = (char)p->q.s.p[0]; if (sq_next(&p->q) != SQ_NUM) { QP_NO("a number was expected behind '%s': other words with signs stand in quotes", sign); break; } }
            if (p->q.t == SQ_SIGN) { QP_NO("'%.60s' cannot stand here: words with signs stand in quotes", qp_here(p)); break; }
            const size_t g = strlen(sign); char *w = (char *)qr_get(r, p->q.s.n + g + 1); if (!w) { rc = QR_BIG(); break; }
            memcpy(w, sign, g); memcpy(w + g, p->q.s.p, (size_t)p->q.s.n); w[g + p->q.s.n] = 0; a[na] = w; an[na++] = p->q.s.n + g;
        }
        if (!rc && !p->q.bad && na < 1 + (uint32_t)(what == PGC_CLUSTER)) QP_NO(what == PGC_KEY ? "KEY needs a command, like KEY set name 'value'" : "CLUSTER needs a command, like CLUSTER info");
    }
    if (!rc && !p->q.bad) *used = pg_end(p, alone);
    if (!rc) rc = p->q.bad;
    free(p->q.s.p); cv_close(&p->in);
    return rc ? rc : what == PGC_DOC ? rt_doc(r, cmd, len, s) : rt_key(r, na, a, an, s);
}
