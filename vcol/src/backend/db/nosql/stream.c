/* stream.c: $changeStream, the changes of a collection or of all collections of a database, from the log that db/flow.c writes. An answer has all that happened since the token it was given,
 * 1000 changes at most (or cursor.batchSize), and postBatchResumeToken for the next question; maxAwaitTimeMS waits for the first change. doc.c includes this file. */

static __thread int md_empty;                                        /* the last command was a stream without news: vdb_doc_go may wait and ask again */
static int mw_path(MQ *q, const char *at, const MV *k, const char **o, uint32_t *n) { WJBuf b = {0}; if (*at) { vu_s(&b, at); vu_s(&b, "."); } wjb_put(&b, k->k, k->kn); *o = mv_dup(q, b.p, b.n); *n = (uint32_t)b.n; free(b.p); return *o ? VU_OK : MQ_BIG(); }
static int mw_differ(MQ *q, const char *at, const MV *a, const MV *b, MV *set, MV *gone) {      /* objects are compared member by member, everything else as a whole */
    int rc; const char *p; uint32_t n;
    for (uint32_t k = 0; k < b->n; k++) {
        const MV *y = &b->u.v[k], *x = mv_get(a, y->k, y->kn); if (x && mc_same(x, y)) continue;
        if ((rc = mw_path(q, at, y, &p, &n))) return rc;
        if (x && x->t == M_OBJ && y->t == M_OBJ && y->n) { if ((rc = mw_differ(q, p, x, y, set, gone))) return rc; } else if (!mv_set(q, set, p, n, *y)) return MQ_BIG();
    }
    for (uint32_t k = 0; k < a->n; k++) if (!mv_get(b, a->u.v[k].k, a->u.v[k].kn)) { if ((rc = mw_path(q, at, &a->u.v[k], &p, &n))) return rc; if (!mv_push(q, gone, mv_s(p, n))) return MQ_BIG(); }
    return VU_OK;
}
static int64_t mw_ms(const char *p) { int64_t v = 0; for (int k = 0; k < 16; k++) v = v << 4 | (p[k] <= '9' ? p[k] - '0' : p[k] - 'a' + 10); return v; }
static int mw_token(MQ *q, const char *id, const char *tab, MV *o) { char b[80]; snprintf(b, sizeof b, "%.32s%s", id, tab); const char *z = mv_dup(q, b, strlen(b)); *o = mv(M_OBJ); return z && mv_setz(q, o, "_data", mv_z(z)) ? VU_OK : MQ_BIG(); }
/* the event that $changeStream shows */
static int mw_event(MQ *q, const MV *e, const char *id, const char *tab, int full, int before, MV *o) {
    const MV *op = mv_at(e, "op"), *db = mv_at(e, "db"), *co = mv_at(e, "coll"), *wt = mv_at(e, "wt"), *key = mv_at(e, "key"), *a = mv_at(e, "before"), *b = mv_at(e, "after"); MV t, ns = mv(M_OBJ), dk = mv(M_OBJ), ct = mv(M_TS); int rc; unsigned place = 0;
    if (!op || !db || !co || !wt || !key || op->t != M_STR) return MQ_NO(VU_E_CORRUPT, "the log of changes holds something else");
    *o = mv(M_OBJ); sscanf(id + 16, "%8x", &place); ct.u.i = (int64_t)((uint64_t)(mw_ms(id) / 1000) << 32 | (place + 1));
    if ((rc = mw_token(q, id, tab, &t))) return rc;
    if (!mv_setz(q, &ns, "db", *db) || !mv_setz(q, &ns, "coll", *co) || !mv_setz(q, &dk, "_id", *key) || !mv_setz(q, o, "_id", t) || !mv_setz(q, o, "operationType", *op) || !mv_setz(q, o, "clusterTime", ct) || !mv_setz(q, o, "wallTime", *wt)) return MQ_BIG();
    const int up = a && b;
    if (b && (!up || full) && !mv_setz(q, o, "fullDocument", *b)) return MQ_BIG();
    if (!mv_setz(q, o, "ns", ns) || !mv_setz(q, o, "documentKey", dk)) return MQ_BIG();
    if (up) { MV d = mv(M_OBJ), set = mv(M_OBJ), gone = mv(M_ARR), cut = mv(M_ARR); if ((rc = mw_differ(q, "", a, b, &set, &gone))) return rc; if (!mv_setz(q, &d, "updatedFields", set) || !mv_setz(q, &d, "removedFields", gone) || !mv_setz(q, &d, "truncatedArrays", cut) || !mv_setz(q, o, "updateDescription", d)) return MQ_BIG(); }
    if (a && before && !mv_setz(q, o, "fullDocumentBeforeChange", *a)) return MQ_BIG();
    return VU_OK;
}
static int mw_ids(MQ *q, W5Many *s, uint64_t a, uint64_t n, char (*id)[33]) {      /* the tokens of these rows */
    QRun *r = q->r; W5Val v; memset(&v, 0, sizeof v); uint64_t off = 0; int rc = VU_OK; XMem tmp = {0}; tmp.max = r->mem->max; const uint32_t c = (uint32_t)w5set_find_name(s, (const uint8_t *)"_id", 3);
    if (w5set_read_columns(s, &c, 1, a, n, 1, &v, r->err, r->errlen)) return vu_classify(0, r->err);
    for (uint64_t k = 0; k < n && !rc; k++) { XVal x; if ((rc = qx_cell(r, &tmp, &v, k, &off, &x))) break; const char *p = x.n > 42 ? (const char *)x.v.p : NULL; if (!p || memcmp(p, "{\"_data\":\"", 10) || strspn(p + 10, "0123456789abcdef") < 32) { rc = MQ_NO(VU_E_CORRUPT, "the log of changes holds something else"); break; } memcpy(id[k], p + 10, 32); id[k][32] = 0; }
    w5v_free(&v); xm_free(&tmp);
    return rc;
}
static int mw_read(MQ *q, const MV *st, const char *name, uint64_t most, MDocs *d, MV *next) {
    static const char *const k[] = {"resumeAfter", "startAfter", "startAtOperationTime", "fullDocument", "fullDocumentBeforeChange"}; static const char *const no[] = {"default", "off"};
    QRun *r = q->r; Vdb *v = r->d; const MV *a[5]; char now[200] = "", tab[33] = "", mine[33] = "", from[33] = "", last[33] = ""; int rc = VU_OK, named = 0, full = 0, before = 0; int64_t keep = -1; W5Many *s = NULL; MColl c; MV w;
    if (st->t != M_OBJ) return MQ_NO(VU_E_ARG, "$changeStream needs an object");
    for (uint32_t z = 0; z < st->n; z++) { int hit = 0; for (int y = 0; y < 5; y++) hit |= mv_is(&st->u.v[z], k[y]); if (!hit) return MQ_NO(VU_E_UNSUPPORTED, "$changeStream: '%.*s' is not supported", (int)st->u.v[z].kn, st->u.v[z].k); }
    for (int y = 0; y < 5; y++) { a[y] = mv_at(st, k[y]); if (a[y] && y < 3) named++; if (a[y] && y > 2 && a[y]->t != M_STR) return MQ_NO(VU_E_ARG, "$changeStream: %s is a text", k[y]); }
    if (named > 1) return MQ_NO(VU_E_ARG, "$changeStream: only one of resumeAfter, startAfter and startAtOperationTime");
    for (int y = 3; y < 5; y++) if (a[y] && strcmp(a[y]->u.s, no[y - 3])) { if (strcmp(a[y]->u.s, "whenAvailable") && strcmp(a[y]->u.s, "required") && (y != 3 || strcmp(a[y]->u.s, "updateLookup"))) return MQ_NO(VU_E_ARG, "$changeStream: %s cannot be \"%s\"", k[y], a[y]->u.s); if (y == 3) full = 1; else before = 1; }
    if (name) {
        if (!(rc = mc_tab(q, name, &c))) { vd_hex(c.t.t->id, mine); if (!c.t.ru->flow) rc = MQ_NO(VU_E_ARG, "'%s' does not keep its changes: {\"collMod\": \"%s\", \"changeStreamPreAndPostImages\": {\"enabled\": true}} switches it on", name, name); }
        mc_done(&c);
        if (rc == VU_E_NOTFOUND) { rc = VU_OK; r->err[0] = 0; vt_code = 0; }
        if (rc) return rc;
        memcpy(tab, mine, sizeof tab);
    }
    const MV *ta = a[0] ? a[0] : a[1], *tx = ta && ta->t == M_OBJ ? mv_at(ta, "_data") : NULL; const char *want = tx && tx->t == M_STR && tx->n == 64 ? tx->u.s + 32 : "-";      /* the table that the token is about */
    if ((rc = mc_tab(q, FL_LOG, &c)) == VU_E_NOTFOUND) rc = MQ_NO(VU_E_NOTFOUND, name && *mine ? "the log of changes '%s' is gone: switch changeStreamPreAndPostImages on again" : "no collection of this database keeps its changes ('%s' does not exist): switch changeStreamPreAndPostImages on", FL_LOG);
    if (!rc && c.nold) keep = q->now - c.old[0].secs * 1000;
    if (!rc && name) for (uint32_t z = 0; z < c.t.b->nt && !rc && *want != '-'; z++) { VrTab *t = &c.t.b->t[z]; char h[33]; vd_hex(t->id, h); if (!memcmp(h, want, 32) && !(rc = vr_head(v->was, t, r->err, r->errlen))) snprintf(now, sizeof now, "%s", t->name); }
    mc_done(&c);
    if (rc) return rc;
    if (a[0] || a[1]) {
        const MV *t = a[0] ? a[0] : a[1], *x = t->t == M_OBJ ? mv_at(t, "_data") : NULL;
        if (!x || x->t != M_STR || (x->n != 32 && x->n != 64) || strspn(x->u.s + 1, "0123456789abcdef") != x->n - 1 || (*x->u.s != 't' && !strchr("0123456789abcdef", *x->u.s))) return MQ_NO(VU_E_ARG, "$changeStream: this is no token of a stream");
        memcpy(from, x->u.s, 32); if (x->n == 64 && name) { memcpy(tab, x->u.s + 32, 32); tab[32] = 0; }
    }
    if (name && !*tab) return MQ_NO(VU_E_NOTFOUND, "collection '%s' does not exist", name);
    if ((rc = rg_need(v, v->use, name, RG_SELECT, r->err, r->errlen))) return rc;
    v->sys++; s = vdb_table(v, FL_LOG, r->err, r->errlen); v->sys--; if (!s && r->err[0]) return vu_classify(0, r->err);      /* of the log, only what is about this collection is shown */
    const uint64_t rows = s ? w5set_rows(s) : 0; uint64_t at = rows; char (*id)[33] = (char (*)[33])edit_xmalloc(1024 * 33);
#define MW_LATE() MQ_NO(VU_E_NOTFOUND, "the changes since then are no longer kept: read the collection, and begin a new stream")
    if (*from == 't') { char t[17]; memcpy(t, from + 16, 16); t[16] = 0; at = 0; if (mw_ms(t) < keep) rc = MW_LATE(); }      /* the log was empty then */
    else if (*from || a[2]) {                                         /* from the end: a program that keeps up has not far to go */
        const int64_t since = a[2] ? (int64_t)((uint64_t)a[2]->u.i >> 32) * 1000 : 0; int hit = 0;
        if (a[2] && a[2]->t != M_TS) rc = MQ_NO(VU_E_ARG, "$changeStream: startAtOperationTime is a timestamp");
        else if (a[2] && since < keep) rc = MW_LATE();
        while (at && !hit && !rc) {
            const uint64_t n = at < 1024 ? at : 1024; if ((rc = mw_ids(q, s, at - n, n, id))) break;
            for (uint64_t z = n; z-- > 0 && !hit;) { if (a[2] ? mw_ms(id[z]) < since : !memcmp(id[z], from, 32)) { hit = 1; at = at - n + z + 1; } }
            if (!hit) at -= n;
        }
        if (!rc && !hit && !a[2]) rc = MW_LATE();
        if (!a[2]) memcpy(last, from, 33);
    } else if (rows) { if (!(rc = mw_ids(q, s, rows - 1, 1, id))) memcpy(last, id[0], 33); }
    if (!rc && !*last && at) { if (!(rc = mw_ids(q, s, at - 1, 1, id))) memcpy(last, id[0], 33); }
    if (!rc && !*last) snprintf(last, sizeof last, "t%031llx", (unsigned long long)q->now);
    const int was_new = !named; if (was_new) at = rows;
    XMem tmp = {0}, *home = q->m; tmp.max = r->mem->max;
    for (; at < rows && !rc && d->n < most;) {
        const uint64_t n = rows - at < 256 ? rows - at : 256; W5Val x; memset(&x, 0, sizeof x); uint64_t off = 0, z = 0; const uint32_t cd = (uint32_t)w5set_find_name(s, (const uint8_t *)"doc", 3);
        if ((rc = qr_stop(r)) || (rc = mw_ids(q, s, at, n, id))) break;
        if (w5set_read_columns(s, &cd, 1, at, n, 1, &x, r->err, r->errlen)) { rc = vu_classify(0, r->err); break; }
        for (; z < n && !rc && d->n < most; z++) {
            XVal y; MV e, copy; if ((rc = qx_cell(r, &tmp, &x, z, &off, &y))) break;
            q->m = &tmp; rc = mv_parse(q, (const char *)y.v.p, y.n, &e); q->m = home;
            const MV *t = !rc && e.t == M_OBJ ? mv_at(&e, "tab") : NULL;
            if (!rc && (!t || t->t != M_STR)) rc = MQ_NO(VU_E_CORRUPT, "the log of changes holds something else");
            if (!rc && (!name || !strcmp(t->u.s, tab))) { const char *text = mv_dup(q, y.v.p, y.n); if (!text) rc = MQ_BIG(); else if (!(rc = mv_parse(q, text, y.n, &copy)) && !(rc = mw_event(q, &copy, id[z], name ? tab : "", full, before, &w))) rc = md_add(q, d, &w); }
            memcpy(last, id[z], 33); xm_clear(&tmp);
        }
        w5v_free(&x); at += z;
    }
    xm_free(&tmp); free(id); if (s) w5set_close(s);
    if (!rc) rc = mw_token(q, last, name ? tab : "", next);
    if (!rc && name && at >= rows && strcmp(tab, mine)) {             /* it is gone, or another one has its name now */
        for (int z = 0; z < 2 && !rc; z++) { MV ns = mv(M_OBJ), to = mv(M_OBJ), ct = mv(M_TS), wt = mv(M_DATE); ct.u.i = (int64_t)((uint64_t)(q->now / 1000) << 32 | 1); wt.u.i = q->now; w = mv(M_OBJ); if (!mv_setz(q, &w, "_id", *next) || !mv_setz(q, &w, "operationType", mv_z(z ? "invalidate" : *now ? "rename" : "drop")) || !mv_setz(q, &w, "clusterTime", ct) || !mv_setz(q, &w, "wallTime", wt) || !mv_setz(q, &ns, "db", mv_z(v->use)) || !mv_setz(q, &ns, "coll", mv_z(name)) || (!z && !mv_setz(q, &w, "ns", ns)) || (!z && *now && (!mv_setz(q, &to, "db", mv_z(v->use)) || !mv_setz(q, &to, "coll", mv_z(mv_dup(q, now, strlen(now)))) || !mv_setz(q, &w, "to", to)))) rc = MQ_BIG(); else rc = md_add(q, d, &w); }
    }
#undef MW_LATE
    md_empty = !rc && !d->n;
    return rc;
}
static int mw_run(MQ *q, const MV *cmd, const MV *pipe, const char *name, MV *o) {      /* aggregate, with $changeStream first */
    static const char *const may[] = {"$match", "$project", "$addFields", "$set", "$unset", "$replaceRoot", "$replaceWith", "$redact"}; MDocs d = {0}; MV next; int64_t n = 1000; int rc; const MV *cu = mv_at(cmd, "cursor"), *bs = cu && cu->t == M_OBJ ? mv_at(cu, "batchSize") : NULL;
    if (bs && (!mv_whole(bs, &n) || n < 0)) return MQ_NO(VU_E_ARG, "batchSize has to be a whole number that is not negative");
    if (!n || n > 100000) n = 1000;
    for (uint32_t k = 1; k < pipe->n; k++) { const MV *s = &pipe->u.v[k]; int hit = 0; for (int z = 0; z < 8; z++) hit |= s->t == M_OBJ && s->n == 1 && mv_is(&s->u.v[0], may[z]); if (!hit) return MQ_NO(VU_E_ARG, "behind $changeStream only $match, $project, $set, $unset, $replaceRoot and $redact can stand"); }
    if ((rc = mw_read(q, &pipe->u.v[0].u.v[0], name, (uint64_t)n, &d, &next)) || (rc = mg_run(q, pipe, 1, &d, 0)) || (rc = mr_cursor(q, o, name ? name : "$cmd.aggregate", d.v, d.n))) return rc;
    return mv_setz(q, mv_at(o, "cursor"), "postBatchResumeToken", next) ? VU_OK : MQ_BIG();
}
/* create and collMod: {"enabled": true}. The log is made when it is not there; it keeps a week, and collMod on it changes that */
static int mw_switch(MQ *q, const char *name, const MV *a, MV *app) {
    const MV *e = a->t == M_OBJ && a->n == 1 ? mv_at(a, "enabled") : NULL; int rc; char x[300] = "";
    if (!e || e->t != M_BOOL) return MQ_NO(VU_E_ARG, "changeStreamPreAndPostImages is {enabled: true} or {enabled: false}");
    if (e->u.i) { WJBuf p = {0}; rc = vdb_parts(q->r->d, name, &p, x, sizeof x); const int parted = !rc && memchr(p.p, '{', p.n); free(p.p); vt_code = 0; if (parted) return MQ_NO(VU_E_UNSUPPORTED, "'%s' is partitioned: its changes cannot be kept", name); }
    if (!strcmp(name, FL_LOG)) return MQ_NO(VU_E_ARG, "the log of changes does not keep its own changes");
    if (!mv_setz(q, app, "changeStreamPreAndPostImages", *a)) return MQ_BIG();
    if (!e->u.i || vdb_rows(q->r->d, FL_LOG, x, sizeof x) != VU_E_NOTFOUND) return VU_OK;
    vt_code = 0;
    MV l = mv(M_OBJ), ix = mv(M_ARR), i = mv(M_OBJ), key = mv(M_OBJ);
    if (!mv_setz(q, &key, "wt", mv_i(1)) || !mv_setz(q, &i, "key", key) || !mv_setz(q, &i, "name", mv_z("wt_1")) || !mv_setz(q, &i, "expireAfterSeconds", mv_i(604800)) || !mv_setz(q, &i, "v", mv_i(2)) || !mv_push(q, &ix, i) || !mv_setz(q, &l, "indexes", ix)) return MQ_BIG();
    rc = mc_make(q, FL_LOG, &l);
    return rc == VU_E_EXISTS ? VU_OK : rc;
}
