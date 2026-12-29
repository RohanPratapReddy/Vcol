/* age.c: documents that go by themselves. An index with expireAfterSeconds, or a time series with it: a document whose date is that old is gone for every command at once; what is left of it
 * in the file goes with later writes. A capped collection loses its oldest documents to the new ones. doc.c includes this file. */

/* is this document past its time? */
static int mc_old(MColl *c, const MV *doc, int *old) {
    MQ *q = c->q; *old = 0;
    for (uint32_t k = 0; k < c->nold && !*old; k++) {
        MV v; int rc = me_path(q, doc, c->old[k].path, &v); if (rc) return rc;
        const int64_t last = q->now - c->old[k].secs * 1000;
        if (v.t == M_DATE) *old = v.u.i <= last;
        else if (v.t == M_ARR) for (uint32_t z = 0; z < v.n; z++) *old |= v.u.v[z].t == M_DATE && v.u.v[z].u.i <= last;      /* the earliest one counts */
    }
    return VU_OK;
}
/* the rules of a collection that this file keeps */
static int mc_ages(MColl *c) {
    MQ *q = c->q; const MV *ix = mv_at(&c->app, "indexes"), *ts = mv_at(&c->app, "timeseries"), *es = mv_at(&c->app, "expireAfterSeconds"), *ca = mv_at(&c->app, "capped"), *tf = ts && ts->t == M_OBJ ? mv_at(ts, "timeField") : NULL, *v; int64_t s;
    const uint32_t n = ix && ix->t == M_ARR ? ix->n : 0;
    if (!(c->old = (MOld *)xm_get(q->m, ((uint64_t)n + 1) * sizeof *c->old))) return MQ_BIG();
    for (uint32_t k = 0; k < n; k++) { const MV *x = &ix->u.v[k], *key = mv_at(x, "key"); if (key && key->t == M_OBJ && key->n == 1 && (v = mv_at(x, "expireAfterSeconds")) && mv_whole(v, &s) && s >= 0 && s <= INT32_MAX) c->old[c->nold++] = (MOld){key->u.v[0].k, s}; }
    if (tf && tf->t == M_STR) { c->time = tf->u.s; if (es && mv_whole(es, &s) && s >= 0 && s <= INT32_MAX) c->old[c->nold++] = (MOld){c->time, s}; }
    if (ca && mv_true(ca)) { if ((v = mv_at(&c->app, "size")) && mv_whole(v, &s) && s > 0) c->most = (uint64_t)s; if ((v = mv_at(&c->app, "max")) && mv_whole(v, &s) && s > 0) c->many = (uint64_t)s; }
    return VU_OK;
}
static uint64_t mc_size(const MV *doc) { WJBuf b = {0}; mv_put(&b, doc); const uint64_t n = b.n; free(b.p); return n; }      /* of a document, as text with its _id: what "size" counts */

/* before a change is written: the old documents that nobody happened to meet. They are looked for once a minute at most, and for no more than a hundredth of the time */
static int mc_sweep(MColl *c) {
    Vdb *d = c->q->r->d; if (!c->nold || !c->tidy || c->parted) return VU_OK;
    MSweep *s = NULL; const double now = mono_now();
    for (uint32_t k = 0; k < d->nsweep && !s; k++) if (!memcmp(d->sweep[k].id, c->t.t->id, 16)) s = &d->sweep[k];
    if (!s) {
        if (d->nsweep == 256) d->nsweep = 0;
        d->sweep = (MSweep *)conv_xrealloc(d->sweep, ((size_t)d->nsweep + 1) * sizeof *d->sweep); s = &d->sweep[d->nsweep++]; memset(s, 0, sizeof *s); memcpy(s->id, c->t.t->id, 16);
        s->next = c->t.t->rows > 100000 ? now + 60 : now;             /* a program that writes one document into a large collection does not read all of it first */
    }
    if (now < s->next) return VU_OK;
    c->only_old = 1; const int rc = mc_scan(c, NULL, NULL, 0, mt_count, NULL); c->only_old = 0;
    if (!rc && c->ned && !strcmp(c->name, FL_LOG)) c->ed[c->ned - 1]->st = 0;      /* the newest of them stays: who waits for changes stands there */
    const double t = mono_now(); s->next = t + ((t - now) * 100 > 60 ? (t - now) * 100 : 60);
    return rc;
}
static int mc_goes(MColl *c, uint64_t no) { MRow *x = (MRow *)xm_get(c->q->m, sizeof *x); MQ *q = c->q; if (!x) return MQ_BIG(); memset(x, 0, sizeof *x); x->no = no; x->st = 2; return mc_edit(c, x); }
/* the sizes of the documents from row a on, n of them */
static int mc_sizes(MColl *c, W5Many *s, uint64_t a, uint64_t n, uint64_t *out) {
    QRun *r = c->q->r; W5Val v[2]; memset(v, 0, sizeof v); XMem tmp = {0}; uint64_t o1 = 0, o2 = 0; int rc = VU_OK; XVal x, y; tmp.max = r->mem->max;
    const uint32_t col[2] = {(uint32_t)w5set_find_name(s, (const uint8_t *)"_id", 3), (uint32_t)w5set_find_name(s, (const uint8_t *)"doc", 3)};
    if (w5set_read_columns(s, col, 2, a, n, 1, v, r->err, r->errlen)) return vu_classify(0, r->err);
    for (uint64_t k = 0; k < n && !rc; k++) { if ((rc = qx_cell(r, &tmp, &v[0], k, &o1, &x)) || (rc = qx_cell(r, &tmp, &v[1], k, &o2, &y))) break; out[k] = x.n + y.n + 7; const MRow *e = mc_ed(c, a + k); if (e) out[k] = e->st == 2 ? 0 : mc_size(&e->doc); xm_clear(&tmp); }      /* 7: "_id":, and a comma, without which an empty document does */
    w5v_free(&v[0]); w5v_free(&v[1]); xm_free(&tmp);
    return rc;
}
/* a capped collection: the oldest ones go until the rest fits. How much it holds is counted once and then known, as long as only this handle writes */
static int mc_trim(MColl *c) {
    MQ *q = c->q; QRun *r = q->r; Vdb *d = r->d; int rc = VU_OK; const VrTab *t = c->t.t; MCapped *w = &d->capped;
    if ((!c->most && !c->many) || c->parted) return VU_OK;
    uint64_t plus = 0, fresh = 0, gone = 0, sum = 0, rows = 0, at = 0, sizes[1024]; int same = 1; W5Many *s = vdb_table(d, c->t.name, r->err, r->errlen);
    if (!s && r->err[0]) return vu_classify(0, r->err);
    if (s) rows = w5set_rows(s);
    for (uint64_t k = 0; k < c->ned; k++) { const MRow *e = c->ed[k]; if (e->st == 3) { fresh++; if (c->most) plus += mc_size(&e->doc); } else { gone += e->st == 2; same = 0; } }
    if (c->most) {
        if (same && w->rows == rows && w->gen + 1 == t->gen && !memcmp(w->id, t->id, 16)) sum = w->bytes;
        else for (uint64_t a = 0; a < rows && !rc; a += 1024) { const uint64_t n = rows - a < 1024 ? rows - a : 1024; if (!(rc = mc_sizes(c, s, a, n, sizes))) for (uint64_t k = 0; k < n; k++) sum += sizes[k]; if (!rc) rc = qr_stop(r); }
        sum += plus;
    }
    uint64_t left = rows - gone + fresh, have = 0, from = 0;
#define MC_MANY ((c->many && left > c->many) || (c->most && sum > c->most))
    for (; at < rows && !rc && MC_MANY; at++) {
        if (c->most && at >= from + have) { from = at; have = rows - at < 32 ? rows - at : at < 1024 ? 32 : 1024; if (have > rows - at) have = rows - at; if ((rc = mc_sizes(c, s, from, have, sizes))) break; }
        const MRow *e = mc_ed(c, at); if (e && e->st == 2) continue;
        if (c->most) sum -= sizes[at - from];
        left--; rc = mc_goes(c, at);
    }
    for (uint64_t k = 0; k < c->ned && !rc && MC_MANY && left > 1; k++) { MRow *e = c->ed[k]; if (e->st != 3) continue; left--; if (c->most) sum -= mc_size(&e->doc); e->st = 2; }      /* more at once than it holds */
#undef MC_MANY
    if (s) w5set_close(s);
    memcpy(w->id, t->id, 16); w->gen = c->most && !rc ? t->gen : UINT64_MAX - 1; w->rows = left; w->bytes = sum;
    return rc;
}
static int mc_tidy(MColl *c) { const int rc = mc_sweep(c); return rc ? rc : mc_trim(c); }

/* what a document has to be, besides the validator */
static int mc_fits(MColl *c, const MV *doc) {
    MQ *q = c->q; const MV *v = c->time ? mv_at(doc, c->time) : NULL;
    if (c->time && (!v || v->t != M_DATE)) return MQ_NO(VU_E_DATA, "'%s' must be present and contain a date: this is a time series", c->time);
    if (c->most && mc_size(doc) > c->most) return MQ_NO(VU_E_DATA, "the document is larger than its capped collection");
    return VU_OK;
}

/* ---- the options of create and collMod */

static int mc_seconds(MQ *q, const MV *v) { int64_t s; return mv_whole(v, &s) && s >= 0 && s <= INT32_MAX ? VU_OK : MQ_NO(VU_E_ARG, "expireAfterSeconds has to be a whole number from 0 to %d", INT32_MAX); }
static int mc_ages_index(MQ *q, const MV *x, const MV *key) {        /* an index of createIndexes */
    const MV *v = mv_at(x, "expireAfterSeconds"); if (!v) return VU_OK;
    if (key->n != 1 || mv_is(&key->u.v[0], "_id") || !mv_num(&key->u.v[0])) return MQ_NO(VU_E_ARG, "expireAfterSeconds needs an index on one field, which is not _id");
    return mc_seconds(q, v);
}
static int mc_cap(MQ *q, MV *app, const MV *size, const MV *max) {
    int64_t s = 0;
    if (size) { if (!mv_whole(size, &s) || s < 1) return MQ_NO(VU_E_ARG, "'size' has to be a whole number above 0"); if (!mv_setz(q, app, "size", mv_l(s))) return MQ_BIG(); }
    if (max) { if (!mv_whole(max, &s) || s < 0) return MQ_NO(VU_E_ARG, "'max' has to be a whole number"); if (!mv_setz(q, app, "max", mv_l(s))) return MQ_BIG(); }
    return VU_OK;
}
static int mc_ages_make(MQ *q, const MV *cmd, MV *app) {
    const MV *ca = mv_at(cmd, "capped"), *ts = mv_at(cmd, "timeseries"), *es = mv_at(cmd, "expireAfterSeconds"), *si = mv_at(cmd, "size"), *mx = mv_at(cmd, "max"); int rc;
    const int cap = ca && mv_true(ca);
    if (!cap && (si || mx)) return MQ_NO(VU_E_ARG, "'size' and 'max' belong to a capped collection: capped: true");
    if (cap) {
        if (!si) return MQ_NO(VU_E_ARG, "a capped collection needs 'size'");
        if (ts) return MQ_NO(VU_E_ARG, "a time series cannot be capped");
        if (!mv_setz(q, app, "capped", mv_b(1))) return MQ_BIG();
        if ((rc = mc_cap(q, app, si, mx))) return rc;
    }
    if (ts) {
        static const char *const k[] = {"timeField", "metaField", "granularity", "bucketMaxSpanSeconds", "bucketRoundingSeconds"}; const MV *tf, *mf, *gr, *bm, *br; int64_t a = 0, b = 0;
        if (ts->t != M_OBJ || !(tf = mv_at(ts, "timeField")) || tf->t != M_STR || !tf->n) return MQ_NO(VU_E_ARG, "timeseries needs a timeField");
        for (uint32_t z = 0; z < ts->n; z++) { int hit = 0; for (int y = 0; y < 5; y++) hit |= mv_is(&ts->u.v[z], k[y]); if (!hit) return MQ_NO(VU_E_ARG, "timeseries: '%.*s' is an unknown field", (int)ts->u.v[z].kn, ts->u.v[z].k); }
        if (strchr(tf->u.s, '.') || *tf->u.s == '$' || !strcmp(tf->u.s, "_id")) return MQ_NO(VU_E_ARG, "timeField has to be a field of the document itself, and not _id");
        if ((mf = mv_at(ts, "metaField")) && (mf->t != M_STR || !mf->n || !strcmp(mf->u.s, "_id") || !strcmp(mf->u.s, tf->u.s) || strchr(mf->u.s, '.') || *mf->u.s == '$')) return MQ_NO(VU_E_ARG, "metaField has to be another field of the document itself, and not _id");
        if ((gr = mv_at(ts, "granularity")) && (gr->t != M_STR || (strcmp(gr->u.s, "seconds") && strcmp(gr->u.s, "minutes") && strcmp(gr->u.s, "hours")))) return MQ_NO(VU_E_ARG, "granularity is \"seconds\", \"minutes\" or \"hours\"");
        bm = mv_at(ts, "bucketMaxSpanSeconds"); br = mv_at(ts, "bucketRoundingSeconds");
        if ((bm || br) && (gr || !bm || !br || !mv_whole(bm, &a) || !mv_whole(br, &b) || a != b || a < 1 || a > 31536000)) return MQ_NO(VU_E_ARG, "bucketMaxSpanSeconds and bucketRoundingSeconds have the same value, from 1 to 31536000, and stand without granularity");
        if (!mv_setz(q, app, "timeseries", *ts)) return MQ_BIG();
    }
    if (es) { if (!ts) return MQ_NO(VU_E_ARG, "expireAfterSeconds belongs to a time series here; for other collections it belongs to an index"); if ((rc = mc_seconds(q, es))) return rc; if (!mv_setz(q, app, "expireAfterSeconds", *es)) return MQ_BIG(); }
    return VU_OK;
}
/* collMod: index {keyPattern or name, expireAfterSeconds}, expireAfterSeconds of a time series ("off": never), cappedSize, cappedMax */
static int mc_ages_mod(MQ *q, const MV *cmd, MV *app, MV *o, int *did) {
    const MV *in = mv_at(cmd, "index"), *es = mv_at(cmd, "expireAfterSeconds"), *cs = mv_at(cmd, "cappedSize"), *cm = mv_at(cmd, "cappedMax"), *ca = mv_at(app, "capped"); int rc;
    if (in) {
        const MV *kp = in->t == M_OBJ ? mv_at(in, "keyPattern") : NULL, *nm = in->t == M_OBJ ? mv_at(in, "name") : NULL, *v = in->t == M_OBJ ? mv_at(in, "expireAfterSeconds") : NULL; MV *ix = mv_at(app, "indexes"); int hit = 0;
        if (!v || (!kp && !nm)) return MQ_NO(VU_E_ARG, "index needs expireAfterSeconds, and keyPattern or name");
        for (uint32_t k = 0; k < in->n; k++) if (!mv_is(&in->u.v[k], "keyPattern") && !mv_is(&in->u.v[k], "name") && !mv_is(&in->u.v[k], "expireAfterSeconds")) return MQ_NO(VU_E_UNSUPPORTED, "index: '%.*s' is not supported", (int)in->u.v[k].kn, in->u.v[k].k);
        for (uint32_t k = 0; ix && ix->t == M_ARR && k < ix->n && !hit; k++) {
            MV *x = &ix->u.v[k]; const MV *key = mv_at(x, "key"), *n = mv_at(x, "name"), *was = mv_at(x, "expireAfterSeconds");
            if (!key || key->t != M_OBJ || (kp ? mv_cmp(kp, key) != 0 : !n || mv_cmp(nm, n))) continue;
            MV y = *x, before; hit = 1; if (was) before = *was; else before = mv(M_GONE);
            if (!mv_setz(q, &y, "expireAfterSeconds", *v)) return MQ_BIG();
            if ((rc = mc_ages_index(q, &y, key))) return rc;
            *x = y; *did = 1;
            if (before.t != M_GONE && !mv_setz(q, o, "expireAfterSeconds_old", before)) return MQ_BIG();
            if (!mv_setz(q, o, "expireAfterSeconds_new", *v)) return MQ_BIG();
        }
        if (!hit) return MQ_NO(VU_E_NOTFOUND, "there is no such index");
    }
    if (es) {
        if (!mv_at(app, "timeseries")) return MQ_NO(VU_E_ARG, "expireAfterSeconds belongs to a time series here; for other collections it belongs to an index");
        if (es->t == M_STR && !strcmp(es->u.s, "off")) { MV *x = mv_at(app, "expireAfterSeconds"); if (x) mv_drop(app, x); } else { if ((rc = mc_seconds(q, es))) return rc; if (!mv_setz(q, app, "expireAfterSeconds", *es)) return MQ_BIG(); }
        *did = 1;
    }
    if (cs || cm) { if (!ca || !mv_true(ca)) return MQ_NO(VU_E_ARG, "cappedSize and cappedMax need a capped collection"); if ((rc = mc_cap(q, app, cs, cm))) return rc; *did = 1; }
    return VU_OK;
}
static int mc_ages_say(MQ *q, const MV *app, MV *o) {                /* the options of listCollections */
    static const char *const k[] = {"capped", "size", "max", "timeseries", "expireAfterSeconds", "validator", "changeStreamPreAndPostImages"};
    for (int z = 0; z < 7; z++) { const MV *v = app && app->t == M_OBJ ? mv_at(app, k[z]) : NULL; if (v && !mv_setz(q, o, k[z], *v)) return MQ_BIG(); }
    return VU_OK;
}
