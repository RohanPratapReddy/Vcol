/* text.c: what is written and run in <name>.qvcol itself: texts of commands, SQL, documents, keys and cluster in one, each with a name. They lie there as kind "text". db.c includes this, after step.c.
 * Running one moves what it says to where it belongs: tables, rows, documents and keys into the .vcol; triggers, functions, procedures, scripts, users, rights, sheets as objects into the .qvcol. The
 * text stays as it was written. A command that was carried out is marked as done, and the next run passes it by; one that only looks (SELECT, SHOW, find, KEY get ..), USE and SET run every time.
 * So a text can be run again and nothing happens twice. "again" carries out a done command once more, "clear" takes the done ones out.
 *
 * The head of the object says what is done: {"done": [[from, to], ..]}, places in bytes, in order, those that touch are one. From: with the comments before the command; to: behind its semicolon.
 *
 * NOTHING TWICE, NOT EVEN AFTER A POWER CUT. Before a commit to the .vcol the head also says {"mark": a random one, "from", "to": what this commit carries out}. The commit takes the mark into the
 * head of the .vcol ("ran"), in the same write as the rows. Then the place joins "done". Whoever finds a mark in the object compares: the same in the .vcol: it was done; another one: it was not.
 * The .vcol knows the last mark only, so a run first settles the marks of all texts. Commands about the .qvcol and their being done are one change of that file. Only what works on other files,
 * or on other nodes of a cluster, can be done again after a power cut in the wrong moment.
 *
 * Changes of rows and keys that follow each other are one commit, up to TX_MANY of them or TX_LONG seconds; one that fails there is tried alone, so its error is its own. One run of a file at a
 * time: <name>.qvcol.run.lock. Everything here needs the right to grant, on the whole file; the commands need their own rights as always. */

static int cq_keeps(const char *t, uint64_t n);                       /* utils/blocks/calc.c */
#define TX_MANY 1000u
#define TX_LONG 0.5
enum { TX_STAYS, TX_ROWS, TX_CODE, TX_ALONE, TX_BEGIN };
typedef struct { char *text; uint64_t n, from, to; char mark[33]; int have; uint64_t *did; uint64_t ndid, room; char *why; uint64_t wfrom, wto; } TxObj;      /* why: the last run stopped at the command wfrom .. wto with this mistake; from, to: what the mark speaks about; did: ndid pairs, what is done */
typedef struct { uint64_t from, own, end, next; uint32_t line, col, len; int what, how, state, done, open; char *kind; WJBuf said; double ms; } TxCmd;      /* in the text as it was when the run began. from: with the comments before it, own: without; next: behind its semicolon and the end of its line */
typedef struct { Vdb *d; const char *name, *all; TxCmd *c; uint32_t n, rows; const uint8_t *pick; TxObj now; uint32_t bad; char *err; size_t errlen; } TxRun;      /* n: commands up to there are run. pick: of them only these, NULL: all */

static int vk_reads(const char *w, uint64_t n);                       /* keys.c: a command that changes no key */
static int vk_writes(const char *w, uint64_t n);

/* a .. b is done */
static void tx_did(TxObj *t, uint64_t a, uint64_t b) {
    uint64_t k = t->ndid, to; if (a >= b) return;
    while (k && t->did[2 * k - 2] > a) k--;                           /* nearly always at the end */
    if (k && t->did[2 * k - 1] >= a) { k--; a = t->did[2 * k]; if (t->did[2 * k + 1] > b) b = t->did[2 * k + 1]; }
    for (to = k; to < t->ndid && t->did[2 * to] <= b; to++) if (t->did[2 * to + 1] > b) b = t->did[2 * to + 1];
    if (to == k) {
        if (t->ndid == t->room) { const uint64_t room = t->room ? 2 * t->room : 16; uint64_t *p = (uint64_t *)edit_xmalloc((size_t)room * 2 * sizeof *p); if (t->ndid) memcpy(p, t->did, (size_t)t->ndid * 2 * sizeof *p); free(t->did); t->did = p; t->room = room; }
        memmove(t->did + 2 * k + 2, t->did + 2 * k, (size_t)(t->ndid - k) * 2 * sizeof *t->did); t->ndid++;
    } else if (to > k + 1) { memmove(t->did + 2 * k + 2, t->did + 2 * to, (size_t)(t->ndid - to) * 2 * sizeof *t->did); t->ndid -= to - k - 1; }
    t->did[2 * k] = a; t->did[2 * k + 1] = b;
}
static void tx_let(TxObj *t) { free(t->text); free(t->did); free(t->why); memset(t, 0, sizeof *t); }
/* the object, with the mark looked after: what an interrupted run has done is done. *odd: it is not what the file says */
static int tx_get(Vdb *d, const char *name, TxObj *t, int *odd, char *err, size_t errlen) {
    QvCache *c; int rc = qv_look(d, &c, err, errlen); memset(t, 0, sizeof *t); *odd = 0; if (rc) return rc;
    const QvObj *x = c->have ? qv_find(&c->f, QV_TEXT, VR_NONE, name) : NULL; if (!x) return VU_OK;
    t->have = 1; t->text = vu_dup(x->text, x->ntext); t->n = x->ntext;
    WJDoc j; wj_init(&j); const int64_t o = wj_parse(&j, (const uint8_t *)x->head, x->nhead), a = o < 0 ? -1 : ov_get(&j, o, "from"), b = o < 0 ? -1 : ov_get(&j, o, "to"); char *m = o < 0 ? NULL : vj_dup(&j, ov_get(&j, o, "mark"));
    const int64_t l = o < 0 ? -1 : ov_get(&j, o, "done"); uint64_t last = 0;
    { const int64_t f = o < 0 ? -1 : ov_get(&j, o, "failed"); const WJNode *p = f < 0 ? NULL : &j.node[f]; if (p && p->t == WJ_ARR && p->n == 3 && p[1].t == WJ_INT && p[2].t == WJ_INT && p[3].t == WJ_STR && p[1].v.i >= 0 && p[2].v.i > p[1].v.i && (uint64_t)p[2].v.i <= t->n) { t->wfrom = (uint64_t)p[1].v.i; t->wto = (uint64_t)p[2].v.i; t->why = vj_dup(&j, f + 3); } }
    if (l >= 0) {
        int good = j.node[l].t == WJ_ARR; uint64_t at = (uint64_t)l + 1;
        for (uint64_t k = 0; good && k < j.node[l].n; k++, at = wj_next(&j, at)) {
            const WJNode *p = &j.node[at]; good = p->t == WJ_ARR && p->n == 2 && p[1].t == WJ_INT && p[2].t == WJ_INT && p[1].v.i >= 0 && (uint64_t)p[1].v.i >= last && p[2].v.i > p[1].v.i && (uint64_t)p[2].v.i <= t->n;
            if (good) { tx_did(t, (uint64_t)p[1].v.i, (uint64_t)p[2].v.i); last = (uint64_t)p[2].v.i; }
        }
        if (!good) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the text '%s' says of places that do not fit it that they are done", name);
    }
    if (m && !rc) {
        VReg *r = vd_look(d, err, errlen); *odd = 1;
        if (!r) rc = vu_classify(0, err);
        else {
            char *ran = vj_text(r->head ? r->head : (const uint8_t *)"{}", r->head ? r->head_len : 2, "ran"); vr_free(r);
            if (ran && !strcmp(ran, m)) {
                const int64_t f = a >= 0 && j.node[a].t == WJ_INT ? j.node[a].v.i : -1, e = b >= 0 && j.node[b].t == WJ_INT ? j.node[b].v.i : -1;
                if (f < 0 || e < f || (uint64_t)e > t->n) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the text '%s' has a mark that does not fit it", name);
                else tx_did(t, (uint64_t)f, (uint64_t)e);
            }
            free(ran);
        }
    }
    free(m); wj_free(&j); vt_code = 0;
    return rc;
}
static int tx_blank(const char *t) { while (isspace((uint8_t)*t)) t++; return !*t; }
/* the object as t says it; nothing but blanks: it goes */
static int tx_put(Vdb *d, const char *name, const TxObj *t, int64_t rev, char *err, size_t errlen) {
    WJBuf h = {0}; QvObj o; memset(&o, 0, sizeof o); QvCache *c; int rc = qv_look(d, &c, err, errlen); if (rc) return rc;
    const int none = tx_blank(t->text), had = c->have && qv_find(&c->f, QV_TEXT, VR_NONE, name);
    o.kind = QV_TEXT; o.lang = 1; o.db = o.tab = VR_NONE; o.name = (char *)(uintptr_t)name; o.nname = (uint32_t)strlen(name); o.text = t->text; o.ntext = (uint32_t)t->n;
    if (none && !had) return VU_OK;
    vu_s(&h, "{"); if (t->ndid) { vu_s(&h, "\"done\":["); for (uint64_t k = 0; k < t->ndid; k++) vu_f(&h, "%s[%llu,%llu]", k ? "," : "", VU_U(t->did[2 * k]), VU_U(t->did[2 * k + 1])); vu_s(&h, "]"); }
    if (*t->mark) vu_f(&h, "%s\"mark\":\"%s\",\"from\":%llu,\"to\":%llu", t->ndid ? "," : "", t->mark, VU_U(t->from), VU_U(t->to));
    if (t->why) { vu_f(&h, "%s\"failed\":[%llu,%llu,", t->ndid || *t->mark ? "," : "", VU_U(t->wfrom), VU_U(t->wto)); vu_q(&h, t->why); vu_s(&h, "]"); }
    vu_s(&h, "}"); o.nhead = (uint32_t)h.n; wjb_put(&h, "", 1); o.head = (char *)h.p;
    const QvEdit e = {none ? NULL : &o, none ? &o : NULL, 1};
    rc = qv_edit(d, &e, 1, rev, err, errlen); free(h.p);
    return rc;
}

/* ---- what a command is */
static int tx_first(const char *t, uint64_t n, const char **w, uint64_t *len) {      /* the first name of a document command: {"find": ..} */
    uint64_t k = 0; while (k < n && t[k] != '{') k++;
    while (k < n && !isalpha((uint8_t)t[k])) k++;
    *w = t + k; const uint64_t a = k; while (k < n && isalnum((uint8_t)t[k])) k++;
    *len = k - a; return *len > 0;
}
static int tx_in(const char *w, uint64_t n, const char *const *all) { for (; *all; all++) if (strlen(*all) == n && !strncasecmp(*all, w, (size_t)n)) return 1; return 0; }
/* does one of these words stand in the command, outside of quotes and comments? */
static int tx_has(const char *t, uint64_t n, const char *const *all) {
    char e[300]; CvIn in; Sq q; int hit = 0; tl_open(&q, &in, t, n, e, sizeof e);
    while (!hit && sq_next(&q) != SQ_END && !q.bad) if (q.t == SQ_WORD) hit = tx_in((const char *)q.s.p, q.s.n, all);
    tl_shut(&q, &in); return hit;
}
static int tx_how(const TlCmd *c, const char *t) {
    static const char *const changes[] = {"insert", "update", "delete", "merge", "replace", "into", NULL}, *const looks[] = {"select", "values", "table", "with", "explain", "describe", NULL}, *const rows[] = {"insert", "update", "delete", "replace", "merge", "truncate", NULL},
        *const docs[] = {"find", "aggregate", "count", "distinct", "listCollections", "listIndexes", "listDatabases", "collStats", "dbStats", "ping", "hello", "buildInfo", "explain", NULL}, *const puts[] = {"insert", "update", "delete", "findAndModify", NULL},
        *const nodes[] = {"info", "slots", "nodes", "shards", "myid", "keyslot", "countkeysinslot", "getkeysinslot", "links", "help", NULL};
    const char *s = t + c->from, *w; const uint64_t n = c->end - c->from; uint64_t l; const size_t k = strcspn(c->kind, " ");
    if (!strncmp(c->kind, "show", k) && k == 4) return TX_STAYS;
    if (c->what == PGC_DOC) { if (!tx_first(s, n, &w, &l)) return TX_ALONE; if (tx_in(w, l, puts)) return TX_ROWS; if (!tx_in(w, l, docs)) return TX_ALONE; for (uint64_t z = 0; z + 5 < n; z++) if (!memcmp(s + z, "\"$out", 5) || !memcmp(s + z, "\"$mer", 5)) return TX_ALONE; return TX_STAYS; }
    if (c->what == PGC_KEY || c->what == PGC_CLUSTER) {
        uint64_t z = c->what == PGC_KEY ? 3 : 7; while (z < n && !isalpha((uint8_t)s[z])) z++;
        w = s + z; while (z < n && (isalnum((uint8_t)s[z]) || s[z] == '_' || s[z] == '.')) z++;
        l = (uint64_t)(s + z - w); if (c->what == PGC_CLUSTER) return tx_in(w, l, nodes) ? TX_STAYS : TX_ALONE;
        return vk_reads(w, l) ? TX_STAYS : vk_writes(w, l) ? TX_ROWS : TX_ALONE;
    }
    if (c->what == PGC_SHOW || c->what == PGC_TEXT) return TX_STAYS;
    if ((c->what >= PGC_MAKE && c->what <= PGC_ALTER) || c->what == PGC_RIGHTS || c->what == PGC_SHEET || c->what == PGC_CALCSET) return TX_CODE;
    if (c->what) return TX_ALONE;                                     /* CALL, RUN, other files */
    if (tx_in(c->kind, k, looks)) return tx_has(s, n, changes) ? TX_ALONE : TX_STAYS;
    if (!strncmp(c->kind, "use", k) || !strncmp(c->kind, "set", k)) return TX_STAYS;
    if (tx_in(c->kind, k, rows)) return TX_ROWS;
    return (k == 5 && !strncmp(c->kind, "begin", 5)) || (k == 5 && !strncmp(c->kind, "start", 5)) ? TX_BEGIN : TX_ALONE;
}
static int tx_ends(const TxCmd *c) { static const char *const w[] = {"commit", "end", NULL}; return !c->what && tx_in(c->kind, strcspn(c->kind, " "), w); }
static void tx_cmds_free(TxCmd *c, uint32_t n) { for (uint32_t k = 0; c && k < n; k++) { free(c[k].kind); free(c[k].said.p); } free(c); }
/* the commands of a text; t: what of it is done */
static int tx_cmds(const char *all, const TxObj *t, TxCmd **out, uint32_t *n, char *err, size_t errlen) {
    TlCmds a; *out = NULL; *n = 0; int rc = tl_split(all, strlen(all), 0, &a, err, errlen); if (rc) return rc;
    TlPlace p = {all, 0, 1, 1}; uint64_t at = 0, q = 0; TxCmd *v = (TxCmd *)edit_xcalloc(((size_t)a.n + 1) * sizeof *v);
    for (uint32_t k = 0; k < a.n; k++) {
        const TlCmd *x = &a.c[k]; TxCmd *c = &v[k]; c->from = at; c->own = x->from; c->what = x->what; c->open = x->open; c->how = tx_how(x, all); c->kind = v9_strdup(x->kind); tl_goto(&p, x->from); c->line = p.line; c->col = p.col; c->len = tl_chars(all, x->from, x->end);
        uint64_t e = x->end, z = e; while (isspace((uint8_t)all[z])) z++;
        if (all[z] == ';') e = z + 1;
        while (all[e] == ' ' || all[e] == '\t' || all[e] == '\r') e++;
        if (all[e] == '\n') e++;
        c->end = x->end; at = c->next = e;
        while (t && q < t->ndid && t->did[2 * q + 1] < c->end) q++;
        c->done = t && q < t->ndid && t->did[2 * q] <= c->own && t->did[2 * q + 1] >= c->end;
    }
    *out = v; *n = a.n; tl_cmds_free(&a);
    return VU_OK;
}
static int tx_open(const TxCmd *c, uint32_t n, char *e, size_t en) {      /* a command without an end takes those behind it into itself */
    for (uint32_t k = 0; k < n; k++) if (c[k].open) { snprintf(e, en, "command %u, line %u, has no end: a quote or an END is missing", k + 1, c[k].line); return 1; }
    return 0;
}
/* behind the command that starts at k: BEGIN .. COMMIT belongs together */
static uint32_t tx_unit(const char *all, const TxCmd *c, uint32_t n, uint32_t k) {
    static const char *const part[] = {"to", NULL};
    if (c[k].how != TX_BEGIN) return k + 1;
    for (uint32_t z = k + 1; z < n; z++) if (tx_ends(&c[z]) || (!c[z].what && !strncmp(c[z].kind, "rollback", 8) && !tx_has(all + c[z].own, c[z].end - c[z].own, part))) return z + 1;
    return n;
}

/* ---- a text is written anew: which of its commands are done? Those that were done and are still there letter by letter, wherever they stand now. One that was changed is a new one. Two that are the
 * same: first those at their old place count, then one for one. A comment before a command does not belong to it. All of this rule is in here */
typedef struct { const char *p; uint64_t n; uint32_t at; } TxSame;
static int tx_same_cmp(const void *a, const void *b) {
    const TxSame *x = (const TxSame *)a, *y = (const TxSame *)b; if (x->n != y->n) return x->n < y->n ? -1 : 1;
    const int c = memcmp(x->p, y->p, (size_t)x->n); return c ? c : x->at < y->at ? -1 : x->at > y->at;
}
static int tx_keep(const TxObj *was, TxObj *now, char *err, size_t errlen) {
    if (!was->ndid) return VU_OK;
    const uint64_t most = was->n < now->n ? was->n : now->n; uint64_t pre = 0, suf = 0; char e[600] = ""; TxCmd *c; uint32_t n = 0, nold = 0, nnew = 0; int rc = VU_OK;
    while (pre < most && was->text[pre] == now->text[pre]) pre++;
    while (suf < most && was->text[was->n - 1 - suf] == now->text[now->n - 1 - suf]) suf++;
    /* both as long as they get, also one over the other: INSERT .. (1) put before INSERT .. (2) shares its beginning, and the second one is still there as a whole */
    const int whole = !tx_cmds(now->text, NULL, &c, &n, e, sizeof e) && !tx_open(c, n, e, sizeof e); vt_code = 0;
    if (!whole) {                                                    /* half written: only what stands where it stood. The rest would be lost, and carried out a second time later on */
        for (uint64_t k = 0; k < was->ndid; k++) {
            const uint64_t a = was->did[2 * k], b = was->did[2 * k + 1];
            if (b <= pre) tx_did(now, a, b); else if (a >= was->n - suf) tx_did(now, a - was->n + now->n, b - was->n + now->n);
            else {                                                   /* the change is in here: what lies before and behind it stays */
                char *s = vu_dup(was->text + a, b - a); TxCmd *v; uint32_t m = 0; char e2[300]; if (tx_cmds(s, NULL, &v, &m, e2, sizeof e2)) nold += 2; else for (uint32_t z = 0, u; z < m; z = u) {
                    u = tx_unit(s, v, m, z); const uint64_t f = a + v[z].from, own = a + v[z].own, end = a + v[u - 1].end, g = a + v[u - 1].next;      /* somebody may write between a comment and its command */
                    if (end <= pre) tx_did(now, f, g <= pre ? g : end); else if (own >= was->n - suf) tx_did(now, (f >= was->n - suf ? f : own) - was->n + now->n, g - was->n + now->n); else nold++;
                }
                tx_cmds_free(v, m); free(s);
            }
        }
        vt_code = 0; tx_cmds_free(c, n);
        return nold > 1 ? vu_fail(err, errlen, VU_E_ARG, "%s. Nothing was saved: %u done commands would count as new ones", e, nold) : VU_OK;      /* one: that is the one being written */
    }
    TxSame *old = NULL, *neu = (TxSame *)edit_xcalloc(((size_t)n + 1) * sizeof *neu); uint32_t room = 0; char **keep = (char **)edit_xcalloc(((size_t)was->ndid + 1) * sizeof *keep);
    uint32_t *first = (uint32_t *)edit_xcalloc(((size_t)n + 1) * sizeof *first); uint32_t units = 0; for (uint32_t k = 0; k < n; k = tx_unit(now->text, c, n, k)) first[units++] = k;
    first[units] = n; uint8_t *known = (uint8_t *)edit_xcalloc((size_t)units + 1);      /* it stood there before, done or not */
#define TX_END(u) c[first[(u) + 1] - 1].end
    for (uint32_t u = 0; u < units; u++) known[u] = TX_END(u) <= pre && (TX_END(u) < pre || pre == was->n) ? 1 : c[first[u]].own >= now->n - suf ? 2 : 0;
    for (uint64_t k = 0; k < was->ndid && !rc; k++) {                /* the done ones: each place is a text of whole commands */
        const uint64_t a = was->did[2 * k]; char *s = keep[k] = vu_dup(was->text + a, was->did[2 * k + 1] - a); TxCmd *v; uint32_t m = 0; if ((rc = tx_cmds(s, NULL, &v, &m, err, errlen))) break;
        for (uint32_t z = 0, u; z < m; z = u) {
            u = tx_unit(s, v, m, z); const uint64_t f = a + v[z].own, g = a + v[u - 1].end; uint64_t at = f; int side = 0;
            if (g <= pre) side = 1; else if (f >= was->n - suf) { side = 2; at = f - was->n + now->n; }
            if (side) {                                              /* at its place, if it still ends where it did */
                uint32_t lo = 0, hi = units; while (lo < hi) { const uint32_t mid = lo + (hi - lo) / 2; if (c[first[mid]].own < at) lo = mid + 1; else hi = mid; }
                if (lo < units && c[first[lo]].own == at && TX_END(lo) - at == g - f) { tx_did(now, c[first[lo]].from, c[first[lo + 1] - 1].next); known[lo] = 1; continue; }
            }
            if (nold == room) { const uint32_t r2 = room ? 2 * room : 64; TxSame *p = (TxSame *)edit_xmalloc((size_t)r2 * sizeof *p); if (nold) memcpy(p, old, (size_t)nold * sizeof *p); free(old); old = p; room = r2; }
            old[nold] = (TxSame){s + v[z].own, g - f, nold}; nold++;
        }
        tx_cmds_free(v, m);
    }
    for (uint32_t u = 0; u < units; u++) if (!known[u]) neu[nnew++] = (TxSame){now->text + c[first[u]].own, TX_END(u) - c[first[u]].own, u};
#undef TX_END
    if (nold) qsort(old, nold, sizeof *old, tx_same_cmp);
    if (nnew) qsort(neu, nnew, sizeof *neu, tx_same_cmp);
    for (uint32_t a = 0, b = 0; a < nold && b < nnew;) {
        const int x = old[a].n != neu[b].n ? (old[a].n < neu[b].n ? -1 : 1) : memcmp(old[a].p, neu[b].p, (size_t)old[a].n);
        if (x < 0) a++; else if (x > 0) b++; else { tx_did(now, c[first[neu[b].at]].from, c[first[neu[b].at + 1] - 1].next); a++; b++; }
    }
    for (uint64_t k = 0; k < was->ndid; k++) free(keep[k]);
    free(keep); free(old); free(neu); free(first); free(known); tx_cmds_free(c, n); vt_code = 0;
    return rc;
}

/* ---- the run */
static int tx_skip(const TxRun *r, uint32_t k) { return r->c[k].done || (r->pick && !r->pick[k]); }
static int tx_sets(const TxCmd *c) { return c->how == TX_STAYS && !c->what && (!strncmp(c->kind, "use", 3) || !strncmp(c->kind, "set", 3)); }      /* what stands behind it depends on it */
static void tx_tell(TxRun *r, uint32_t a, uint32_t b) { if (r->d->lookers) for (; a < b && a < r->n; a++) st_after(r->d, a, r->c[a].state, &r->c[a].said, r->c[a].ms, r->err); }      /* whoever looks at the run */
/* which commands are meant: list, a JSON list of their numbers, none: all. BEGIN .. COMMIT is one thing: a part of it means the whole */
static int tx_pick(const WJDoc *j, int64_t list, const char *all, const TxCmd *c, uint32_t n, uint8_t **out, char *err, size_t errlen) {
    *out = NULL; if (list < 0 || j->node[list].t == WJ_NULL) return VU_OK;
    if (j->node[list].t != WJ_ARR || !j->node[list].n) return vu_fail(err, errlen, VU_E_ARG, "'commands' is a list of numbers of commands, from 1");
    uint8_t *p = (uint8_t *)edit_xcalloc((size_t)n + 1); uint64_t at = (uint64_t)list + 1;
    for (uint64_t k = 0; k < j->node[list].n; k++, at = wj_next(j, at)) {
        if (j->node[at].t != WJ_INT || j->node[at].v.i < 1 || j->node[at].v.i > (int64_t)n) { free(p); return vu_fail(err, errlen, VU_E_NOTFOUND, "the text has %u commands: one that was named is not there", n); }
        p[j->node[at].v.i - 1] = 1;
    }
    for (uint32_t a = 0, b; a < n; a = b) { int any = 0; b = tx_unit(all, c, n, a); for (uint32_t z = a; z < b; z++) any |= p[z]; for (uint32_t z = a; z < b; z++) p[z] = (uint8_t)any; }
    *out = p; return VU_OK;
}
static int tx_one(TxRun *r, uint32_t k) {                            /* one command. Its answer is kept; a mistake: r->bad */
    TxCmd *c = &r->c[k]; char *s = vu_dup(r->all + c->from, c->end - c->from); VdbResult *a = NULL; const double t = mono_now(); r->err[0] = 0;
    const int rc = c->what == PGC_CALC ? cq_run(r->d, r->all + c->own, c->end - c->own, &a, r->err, r->errlen) : vdb_exec_go(r->d, s, NULL, 0, NULL, &a, r->err, r->errlen); c->ms = (mono_now() - t) * 1000; c->said.n = 0;
    if (!rc) { st_said(a, r->rows, &c->said); vdb_result_free(a); }
    c->state = rc ? SC_ERROR : SC_OK; free(s);
    return rc > 0 ? VU_E_OTHER : rc;
}
static int tx_mark(TxRun *r, uint32_t k, uint32_t to) {              /* what the next commit carries out */
    uint8_t id[16]; if (v9_random_bytes(id, 16)) return vu_fail(r->err, r->errlen, VU_E_IO, "no random bytes");
    qv_hex(id, 16, r->now.mark); r->now.from = r->c[k].from; r->now.to = r->c[to - 1].next;
    return tx_put(r->d, r->name, &r->now, -1, r->err, r->errlen);
}
static int tx_done(TxRun *r, uint32_t k, uint32_t to) { tx_did(&r->now, r->c[k].from, r->c[to - 1].next); *r->now.mark = 0; return tx_put(r->d, r->name, &r->now, -1, r->err, r->errlen); }
static void tx_unmark(TxRun *r) { char e[600]; if (!*r->now.mark) return; *r->now.mark = 0; (void)tx_put(r->d, r->name, &r->now, -1, e, sizeof e); }      /* not possible: the next run sees that it did not happen */
static void tx_back(Vdb *d) { char e[300]; if (d->in) vdb_rollback(d, NULL, e, sizeof e); d->broken = 0; vt_code = 0; }
static int tx_alone(TxRun *r, uint32_t k) {
    int rc = tx_mark(r, k, k + 1); if (rc) return rc;
    vt_mark = r->now.mark; rc = tx_one(r, k); vt_mark = NULL;
    if (rc) { r->bad = k + 1; if (r->d->in) tx_back(r->d); tx_unmark(r); tx_tell(r, k, k + 1); return rc; }
    rc = tx_done(r, k, k + 1); tx_tell(r, k, k + 1);
    return rc;
}
/* rows and keys from command k on, as one commit. *to: behind the last one that was carried out */
static int tx_rows(TxRun *r, uint32_t k, uint32_t *to) {
    Vdb *d = r->d; char e[600]; uint32_t at = k, most = k; const double t = mono_now(); int rc;
    const int slow = st_slow(d);
    while (most < r->n && most - k < (slow ? 1 : TX_MANY) && r->c[most].how == TX_ROWS && !tx_skip(r, most)) most++;
    if (most - k > 1) {
        if ((rc = vdb_begin(d, 1, r->err, r->errlen))) return rc;
        for (; at < most && mono_now() - t < TX_LONG && !(d->stop && v9_told(d->stop)) && !(at > k && st_slow(d)); at++) {
            if (vdb_savepoint(d, " one", e, sizeof e)) break;
            if (tx_one(r, at)) { vdb_rollback(d, " one", e, sizeof e); d->broken = 0; break; }
            vdb_release(d, " one", e, sizeof e);
        }
        vt_code = 0; r->err[0] = 0;
        if (at > k) {
            if ((rc = tx_mark(r, k, at))) { tx_back(d); return rc; }
            vt_mark = r->now.mark; rc = vdb_commit(d, r->err, r->errlen); vt_mark = NULL;
            if (!rc) { *to = at; rc = tx_done(r, k, at); tx_tell(r, k, at); return rc; }
        }
        tx_back(d); tx_unmark(r); r->err[0] = 0;                     /* one after the other: whose mistake it is */
        for (uint32_t z = k; z <= at && z < r->n; z++) r->c[z].state = SC_WAIT;
    }
    *to = k + 1;
    return tx_alone(r, k);
}
/* BEGIN .. COMMIT of the text: one commit, all or nothing */
static int tx_block(TxRun *r, uint32_t k, uint32_t *to) {
    Vdb *d = r->d; int rc = tx_one(r, k); uint32_t at = k;
    tx_tell(r, k, k + 1); if (rc) { r->bad = k + 1; return rc; }
    while (d->in && ++at < r->n) {
        st_before(d, at);
        if (d->stop && v9_told(d->stop)) { rc = vu_fail(r->err, r->errlen, VU_E_OTHER, "stopped"); break; }
        const int end = tx_ends(&r->c[at]); if (end && (rc = tx_mark(r, k, at + 1))) break;
        if (end) vt_mark = r->now.mark;
        rc = tx_one(r, at); vt_mark = NULL; if (rc) break;
        tx_tell(r, at, at + 1);
    }
    if (!rc && d->in) { at = k; rc = vu_fail(r->err, r->errlen, VU_E_ARG, "this transaction has no COMMIT and no ROLLBACK"); r->c[k].state = SC_ERROR; }
    if (rc) { r->bad = at + 1; tx_back(d); tx_unmark(r); for (uint32_t z = k; z < r->n; z++) if (z != at) { r->c[z].state = SC_WAIT; r->c[z].said.n = 0; } tx_tell(r, k, tx_unit(r->all, r->c, r->n, k)); return rc; }
    *to = at + 1;
    return tx_done(r, k, at + 1);
}
/* commands about the .qvcol, one after the other, and their being done: one change of it. What stands before a mistake is saved */
static int tx_code(TxRun *r, uint32_t k, uint32_t *to) {
    Vdb *d = r->d; char *p = qv_path(d->file); W5Lock l = {-1, -1}; QvCache *c = NULL; uint8_t was[32]; HdrOf was_of = {{0}, {0}}; int had = 0; uint64_t rev = 0; uint32_t at = k;
    int rc = vcf_lock(p, &l, r->err, r->errlen); if (!rc) rc = qv_may_run(d, &c, r->err, r->errlen);
    if (!rc) {
        had = c->have; rev = had ? c->f.rev : 0; if (had) { memcpy(was, c->f.hash, 32); was_of = c->f.of; }
        c->held = 1;
        while (at < r->n && r->c[at].how == TX_CODE && !tx_skip(r, at) && !(at > k && st_slow(d)) && !(rc = tx_one(r, at))) at++;
        if (rc) r->bad = at + 1;
        if (at > k) {
            char e[1000] = "", *err = r->err; const size_t errlen = r->errlen; r->err = e; r->errlen = sizeof e; tx_did(&r->now, r->c[k].from, r->c[at - 1].next);      /* the mistake of the command counts more */
            int no = tx_put(d, r->name, &r->now, -1, e, sizeof e); if (!no && c->held == 2) { c->f.rev = rev; no = qv_save(p, &c->f, &was_of, had ? was : NULL, e, sizeof e); }
            r->err = err; r->errlen = errlen;
            if (no) { snprintf(err, errlen, "%s", e); rc = no; r->bad = 0; for (uint32_t z = k; z <= at && z < r->n; z++) { r->c[z].state = SC_WAIT; r->c[z].said.n = 0; } }      /* none of it is in the file */
        }
        c->held = 0; qv_free(&c->f); c->have = 0;                    /* read again, from the file */
        tx_tell(r, k, r->bad ? at + 1 : at);
    }
    w5box_unlock(&l); free(p); vt_code = 0; *to = at;
    return rc;
}
static int tx_run(TxRun *r, uint32_t k) {
    Vdb *d = r->d; int rc = VU_OK; uint32_t last = r->n; if (r->pick) while (last && !r->pick[last - 1]) last--;
    for (uint32_t to; k < last && !rc; k = to) {
        to = k + 1; if (tx_skip(r, k) && !(r->pick && tx_sets(&r->c[k]))) continue;      /* USE and SET count for what stands behind them */
        st_before(d, k);
        if (d->stop && v9_told(d->stop)) { rc = vu_fail(r->err, r->errlen, VU_E_OTHER, "stopped"); break; }
        switch (r->c[k].how) {
        case TX_STAYS: if ((rc = tx_one(r, k))) r->bad = k + 1; tx_tell(r, k, k + 1); break;
        case TX_ROWS: rc = tx_rows(r, k, &to); break;
        case TX_CODE: rc = tx_code(r, k, &to); break;
        case TX_BEGIN: rc = tx_block(r, k, &to); break;
        default: rc = tx_alone(r, k);
        }
    }
    return rc;
}

/* command number k, done or one that only looks, once more: with the USE and SET that stand before it, and the whole of a BEGIN .. COMMIT. It stays done, whatever comes of it now */
static int tx_again(TxRun *r, uint32_t k) {
    const uint32_t all = r->n; uint32_t a = 0, b = 0; int rc = VU_OK;
    for (; b <= k; ) { a = b; b = tx_unit(r->all, r->c, all, a); }
    if (!r->c[a].done && r->c[a].how != TX_STAYS) return vu_fail(r->err, r->errlen, VU_E_ARG, "command %u was not carried out yet: a run does that", k + 1);
    for (uint32_t z = 0; z < a && !rc; z = tx_unit(r->all, r->c, all, z)) if (tx_sets(&r->c[z]) && (rc = tx_one(r, z))) r->bad = z + 1;
    if (rc) return rc;
    for (uint32_t z = a; z < b; z++) r->c[z].done = 0;
    r->n = b; rc = tx_run(r, a); r->n = all;
    for (uint32_t z = a; z < b; z++) r->c[z].done = r->c[z].state == SC_WAIT && r->c[a].how != TX_STAYS;
    return rc;
}

/* ---- commands with a formula (CALC) that were carried out are taken from the text, with a comment right before them, to save room. Not those that say KEEP, and none after SET CALC KEEP ON.
 * It is done behind the run: until then they are marked as done like all others, so that nothing runs twice; what a power cut leaves goes with the next run */
static int cq_versions(QvCache *q) { const QvObj *x = q->have ? qv_find(&q->f, QV_SETTING, VR_NONE, "versions keep") : NULL; return x && !strcmp(x->text, "on"); }
/* SET CALC KEEP, SET VERSIONS KEEP. The second is for programs with which people change rows (vcol app): on, they end every change with KEEP VERSION. The engine only keeps the wish; SHOW VERSIONS KEEP
 * says it to everybody who may do anything in the file */
static int cq_set(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s) {
    Qp own, *p = &own; int on = -1, show, vers = 0; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem;
    do sq_next(&p->q); while (sq_is(&p->q, ";"));
    show = sq_is(&p->q, "show"); vers = sq_take(&p->q, "versions"); if (!vers) qp_want(p, "calc");
    qp_want(p, "keep"); if (show) {} else if (sq_take(&p->q, "on")) on = 1; else if (sq_take(&p->q, "off")) on = 0; else if (!p->q.bad) QP_NO("SET %s KEEP ON or OFF was expected", vers ? "VERSIONS" : "CALC");
    if (!p->q.bad) *used = pg_end(p, alone);
    int rc = p->q.bad; free(p->q.s.p); cv_close(&p->in); if (rc) return rc;
    if (show) {
        static const char *const head[] = {"keep"}; QvCache *q; if ((rc = rg_need(r->d, NULL, NULL, RG_ANY, r->err, r->errlen)) || (rc = qv_look(r->d, &q, r->err, r->errlen))) return rc;
        const XVal v[] = {pg_txt(cq_versions(q) ? "on" : "off")}; return pg_cells(r, s, 1, head, v);
    }
    if (r->d->in || r->d->frame) return QR_NO(VU_E_UNSUPPORTED, "this setting is not changed inside a transaction or a program");
    return (rc = rg_need(r->d, NULL, NULL, RG_GRANT, r->err, r->errlen)) ? rc : rg_save(r->d, QV_SETTING, vers ? "versions keep" : "calc keep", on ? "on" : "off", 1, r->err, r->errlen);
}
static uint32_t tx_sweep(Vdb *d, const char *name, TxObj *t) {
    QvCache *q; char e[600]; if (!t->ndid || qv_look(d, &q, e, sizeof e)) { vt_code = 0; return 0; }
    const QvObj *x = q->have ? qv_find(&q->f, QV_SETTING, VR_NONE, "calc keep") : NULL; if (x && !strcmp(x->text, "on")) return 0;
    TxCmd *c; uint32_t n, gone = 0; if (tx_cmds(t->text, t, &c, &n, e, sizeof e)) { tx_cmds_free(c, n); vt_code = 0; return 0; }
    TxObj o; memset(&o, 0, sizeof o); o.have = t->have; o.text = (char *)edit_xmalloc((size_t)t->n + 1); uint64_t from = 0, k2 = 0;
    for (uint32_t k = 0; k <= n; k++) {
        uint64_t a = t->n, b = t->n;
        if (k < n) {
            if (c[k].what != PGC_CALC || !c[k].done || cq_keeps(t->text + c[k].own, c[k].end - c[k].own)) continue;
            a = c[k].from; b = c[k].next; gone++;
            for (uint64_t z = a, line = a; z < c[k].own; z++) if (t->text[z] == '\n') { int blank = 1; for (uint64_t y = line; y < z; y++) if (!isspace((uint8_t)t->text[y])) blank = 0; if (blank) a = z + 1; line = z + 1; }      /* what stands above an empty line belongs to the whole text */
        }
        for (; k2 < t->ndid; k2++) {                                  /* what is done in from .. a stays done */
            const uint64_t f = t->did[2 * k2] > from ? t->did[2 * k2] : from, g = t->did[2 * k2 + 1] < a ? t->did[2 * k2 + 1] : a;
            if (f < g) tx_did(&o, f - from + o.n, g - from + o.n);
            if (t->did[2 * k2 + 1] > a) break;
        }
        if (t->why && t->wfrom >= from && t->wto <= a) { o.why = v9_strdup(t->why); o.wfrom = t->wfrom - from + o.n; o.wto = t->wto - from + o.n; }
        memcpy(o.text + o.n, t->text + from, (size_t)(a - from)); o.n += a - from; from = b;
    }
    o.text[o.n] = 0; tx_cmds_free(c, n);
    if (gone && !tx_put(d, name, &o, -1, e, sizeof e)) { tx_let(t); *t = o; } else { gone = 0; tx_let(&o); }      /* not now: the next run does it */
    vt_code = 0; return gone;
}

/* ---- the call */
static void tx_list(WJBuf *o, const TxCmd *c, uint32_t n, int ran, const TxObj *why) {      /* the commands and how each of them stands */
    vu_s(o, "\"commands\":[");
    for (uint32_t k = 0; k < n; k++) {
        const TxCmd *y = &c[k]; const char *st = y->state == SC_OK ? "ok" : y->state == SC_ERROR ? "error" : y->done ? "done" : !ran && y->how == TX_STAYS ? "always" : "waiting";
        vu_f(o, "%s{\"number\":%u,\"kind\":", k ? "," : "", k + 1); vu_q(o, y->kind); vu_f(o, ",\"goes\":\"%s\",\"stays\":%s,", rt_goes(y->what), y->how == TX_STAYS ? "true" : "false"); tl_at(o, y->line, y->col, y->len);
        vu_f(o, ",\"state\":\"%s\"", st); if (why && !ran && !y->done && y->own >= why->wfrom && y->end <= why->wto) { vu_s(o, ",\"failed\":"); vu_q(o, why->why); } if (ran || y->state >= SC_OK) vu_f(o, ",\"ms\":%.3f", y->ms); if (y->state == SC_OK) wjb_put(o, y->said.p, y->said.n); vu_s(o, "}");
    }
    vu_s(o, "]");
}
static void tx_states(WJBuf *o, const TxObj *t) {                    /* for get and list. "error": why the text cannot be taken apart */
    TxCmd *c; uint32_t n, done = 0, waits = 0; char e[600] = ""; const int rc = tx_cmds(t->text, t, &c, &n, e, sizeof e) || tx_open(c, n, e, sizeof e); vt_code = 0;
    for (uint32_t k = 0; k < n; k++) { done += (uint32_t)c[k].done; waits += !c[k].done && c[k].how != TX_STAYS; }
    vu_f(o, ",\"done\":%u,\"waiting\":%u,\"error\":", done, waits); if (rc) vu_q(o, e); else vu_s(o, "null");
    vu_s(o, ","); tx_list(o, c, n, 0, t->why ? t : NULL); tx_cmds_free(c, n);
}
/* the marks of all texts, before a new one takes their place in the .vcol */
static int tx_settle(Vdb *d, char *err, size_t errlen) {
    QvCache *c; int rc = qv_look(d, &c, err, errlen); uint32_t n = 0; if (rc || !c->have) return rc;
    char **name = (char **)edit_xcalloc(((size_t)c->f.n + 1) * sizeof *name); for (uint32_t k = 0; k < c->f.n; k++) if (c->f.o[k].kind == QV_TEXT) name[n++] = v9_strdup(c->f.o[k].name);
    for (uint32_t k = 0; k < n; k++) { TxObj t; int odd = 0; memset(&t, 0, sizeof t); if (!rc && !(rc = tx_get(d, name[k], &t, &odd, err, errlen)) && odd) rc = tx_put(d, name[k], &t, -1, err, errlen); tx_let(&t); free(name[k]); }
    free(name); return rc;
}
static int tx_do(Vdb *d, const WJDoc *j, int64_t x, WJBuf *o, char *err, size_t errlen) {
    static const char *const doing[] = {"save", "add", "get", "list", "drop", "clear", "run", "again"}, *const known[] = {"do", "name", "text", "rows", "revision", "command", "commands", "done"}; enum { SAVE, ADD, GET, LIST, DROP, CLEAR, RUN, AGAIN };
    int what = -1, rc = VU_OK, odd = 0; int64_t rev = -1; char *w = NULL, *name = NULL, *text = NULL; TxObj t; memset(&t, 0, sizeof t); uint32_t rows = 100;
    if (x < 0 || j->node[x].t != WJ_OBJ) return vu_fail(err, errlen, VU_E_ARG, "a JSON object with 'do' was expected");
    uint64_t at = (uint64_t)x + 1;
    for (uint64_t k = 0; k + 1 < j->node[x].n; k += 2) {
        const uint64_t n = j->node[at].v.s.b; const char *z = (const char *)j->text + j->node[at].v.s.a; int hit = 0; for (size_t q = 0; q < sizeof known / sizeof *known; q++) hit |= strlen(known[q]) == n && !memcmp(known[q], z, (size_t)n);
        if (!hit) return vu_fail(err, errlen, VU_E_ARG, "'%.*s' is not known here", (int)(n > 60 ? 60 : n), z);
        at = wj_next(j, at); at = wj_next(j, at);
    }
    if ((w = vj_dup(j, ov_get(j, x, "do")))) for (int k = 0; k < 8; k++) if (!strcmp(w, doing[k])) what = k;
    free(w); if (what < 0) return vu_fail(err, errlen, VU_E_ARG, "'do' is save, add, get, list, drop, clear, run or again");
    if ((rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen))) return rc;
    if (d->plain) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "commands are kept beside a database file: this is a plain file");
    if (what != GET && what != LIST && (d->in || d->frame || d->script)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "texts are not saved or run inside a transaction or a program");
    if (what != GET && what != LIST && d->o.read_only) return vd_only_read(d, err, errlen);
    if (what != GET && what != LIST && qv_shut(d)) return vu_fail(err, errlen, VU_E_PERM, "texts of commands cannot be saved or run over this connection");
    const int64_t a = ov_get(j, x, "name"), b = ov_get(j, x, "text"), m = ov_get(j, x, "rows"), v = ov_get(j, x, "revision"), y1 = ov_get(j, x, "command");
    if (a < 0 || j->node[a].t == WJ_NULL) name = v9_strdup("main"); else if (!(name = vj_dup(j, a)) || strlen(name) != j->node[a].v.s.b || !*name || strlen(name) > 200) rc = vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 200 bytes");
    if (!rc && m >= 0 && j->node[m].t != WJ_NULL && (j->node[m].t != WJ_INT || j->node[m].v.i < 0 || j->node[m].v.i > 100000)) rc = vu_fail(err, errlen, VU_E_ARG, "'rows' is a number up to 100000"); else if (!rc && m >= 0 && j->node[m].t == WJ_INT) rows = (uint32_t)j->node[m].v.i;
    if (!rc && v >= 0 && j->node[v].t != WJ_NULL && (j->node[v].t != WJ_INT || (rev = j->node[v].v.i) < 0)) rc = vu_fail(err, errlen, VU_E_ARG, "a revision is a number");
    if (!rc && what <= ADD && (!(text = vj_dup(j, b)) || strlen(text) != j->node[b].v.s.b)) rc = vu_fail(err, errlen, VU_E_ARG, "'text' has to be a text without zero bytes");
    if (!rc && what > ADD && b >= 0) rc = vu_fail(err, errlen, VU_E_ARG, "'text' goes with save and add");
    if (!rc && (what == AGAIN) != (y1 >= 0)) rc = vu_fail(err, errlen, VU_E_ARG, "'command', the number of a command, goes with again");
    if (!rc && y1 >= 0 && (j->node[y1].t != WJ_INT || j->node[y1].v.i < 1)) rc = vu_fail(err, errlen, VU_E_ARG, "'command' is the number of a command, from 1");
    const int64_t some = ov_get(j, x, "commands"), over = ov_get(j, x, "done");
    if (!rc && some >= 0 && what != RUN) rc = vu_fail(err, errlen, VU_E_ARG, "'commands', the numbers of those that shall run, goes with run");
    if (!rc && over >= 0 && what != SAVE) rc = vu_fail(err, errlen, VU_E_ARG, "'done', the numbers of commands that were carried out already, goes with save");
    QvCache *c = NULL;
    if (!rc && what == LIST && !(rc = qv_look(d, &c, err, errlen))) {
        const int have = c->have; uint32_t n = 0; char **all = (char **)edit_xcalloc(((size_t)(have ? c->f.n : 0) + 1) * sizeof *all);
        vu_f(o, "{\"revision\":%llu,\"approved\":%s,\"texts\":[", VU_U(have ? c->f.rev : 0), !have || c->trusted ? "true" : "false");
        for (uint32_t k = 0; have && k < c->f.n; k++) if (c->f.o[k].kind == QV_TEXT) all[n++] = v9_strdup(c->f.o[k].name);
        for (uint32_t k = 0; k < n; k++) {
            if (!rc) rc = tx_get(d, all[k], &t, &odd, err, errlen);
            if (!rc && t.have) { vu_s(o, k ? ",{\"name\":" : "{\"name\":"); vu_q(o, all[k]); vu_f(o, ",\"bytes\":%llu", VU_U(t.n)); tx_states(o, &t); vu_s(o, "}"); }
            tx_let(&t); free(all[k]);
        }
        free(all);
        vu_s(o, "]}");
    } else if (!rc && what == GET && !(rc = tx_get(d, name, &t, &odd, err, errlen))) {
        if (!t.have) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no text '%s'", name);
        else if (!(rc = qv_look(d, &c, err, errlen))) { vu_f(o, "{\"revision\":%llu,\"approved\":%s,\"name\":", VU_U(c->f.rev), c->trusted ? "true" : "false"); vu_q(o, name); vu_s(o, ",\"text\":"); vu_q(o, t.text); tx_states(o, &t); vu_s(o, "}"); }
    } else if (!rc && what != LIST && what != GET) {
        char *q = qv_path(d->file), *p = vu_join(q, ".run"), *lp = lock_path(p, ".lock"); int fd = -1; const int no = lock_writers(p, what >= RUN ? 0 : 2000, &fd);
        if (no) rc = no == LK_SYS ? VU_SYS(p) : vu_fail(err, errlen, VU_E_BUSY, "a text of this file is being run");
        else {
            if (!(rc = qv_may_run(d, &c, err, errlen)) && rev >= 0 && (uint64_t)rev != (c->have ? c->f.rev : 0)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the file was changed meanwhile: it is at revision %llu, not %lld", VU_U(c->have ? c->f.rev : 0), (long long)rev);
            if (!rc && what >= RUN) rc = tx_settle(d, err, errlen);
            if (!rc) rc = tx_get(d, name, &t, &odd, err, errlen);
            if (!rc && what >= DROP && !t.have) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no text '%s'", name);
            if (!rc && what < RUN) {
                TxObj old = t; memset(&t, 0, sizeof t); t.have = old.have; if (!old.text) old.text = v9_strdup("");
                if (what == SAVE || what == DROP) { t.text = text ? text : v9_strdup(""); text = NULL; }
                else if (what == CLEAR) {                            /* the done ones go, with the comments before them */
                    char *s = t.text = (char *)edit_xmalloc((size_t)old.n + 1); uint64_t from = 0;
                    for (uint64_t k = 0; k <= old.ndid; k++) { const uint64_t to = k < old.ndid ? old.did[2 * k] : old.n; memcpy(s, old.text + from, (size_t)(to - from)); s += to - from; if (k < old.ndid) from = old.did[2 * k + 1]; }
                    *s = 0;
                } else {                                             /* the last command may have no semicolon: without one the new text would belong to it */
                    TxCmd *q1; uint32_t n1; char e1[600]; uint64_t put = old.n; int semi = 0;
                    if (!tx_cmds(old.text, NULL, &q1, &n1, e1, sizeof e1) && n1) { uint64_t z = q1[n1 - 1].end; while (isspace((uint8_t)old.text[z])) z++; if (old.text[z] != ';') { semi = 1; put = q1[n1 - 1].end; } }
                    tx_cmds_free(q1, n1); vt_code = 0;
                    WJBuf s = {0}; wjb_put(&s, old.text, put); if (semi) vu_s(&s, ";"); wjb_put(&s, old.text + put, old.n - put); if (s.n && s.p[s.n - 1] != '\n') vu_s(&s, "\n"); wjb_put(&s, text, strlen(text) + 1); t.text = (char *)s.p;
                }
                t.n = strlen(t.text);
                if (what == SAVE || what == ADD) rc = tx_keep(&old, &t, err, errlen);
                if (!rc && over >= 0) {                              /* who puts back what "clear" took out knows what of it was done */
                    TxCmd *v; uint32_t m; uint8_t *p = NULL; rc = tx_cmds(t.text, NULL, &v, &m, err, errlen); if (!rc && tx_open(v, m, err, errlen)) rc = VU_E_ARG;
                    if (!rc) rc = tx_pick(j, over, t.text, v, m, &p, err, errlen);
                    for (uint32_t k = 0; !rc && p && k < m; k++) if (p[k] && v[k].how != TX_STAYS) tx_did(&t, v[k].from, v[k].next);
                    free(p); tx_cmds_free(v, m); vt_code = 0;
                }
                if (old.why && !rc) {                                 /* the command that failed is still there as it was */
                    const uint64_t n1 = old.wto - old.wfrom; const char *at1 = t.n >= old.wto && !memcmp(t.text + old.wfrom, old.text + old.wfrom, (size_t)n1) ? t.text + old.wfrom : NULL; char *part = vu_dup(old.text + old.wfrom, n1);
                    if (!at1) at1 = strstr(t.text, part);
                    if (at1) { t.why = v9_strdup(old.why); t.wfrom = (uint64_t)(at1 - t.text); t.wto = t.wfrom + n1; } free(part);
                }
                tx_let(&old);
                if (!rc && t.n > QV_MAX) rc = vu_fail(err, errlen, VU_E_LIMIT, "a text can have 64 MiB");
                if (!rc) rc = tx_put(d, name, &t, -1, err, errlen);
                if (!rc && !(rc = qv_look(d, &c, err, errlen))) vu_f(o, "{\"revision\":%llu}", VU_U(c->have ? c->f.rev : 0));
            } else if (!rc) {
                char *all = v9_strdup(t.text), *use = d->use ? v9_strdup(d->use) : NULL; TxRun r = {d, name, all, NULL, 0, rows, NULL, t, 0, err, errlen}; uint32_t done = 0, waits = 0, was = 0; uint8_t *pick = NULL;
                rc = tx_cmds(all, &r.now, &r.c, &r.n, err, errlen);
                if (!rc && what == RUN && !(rc = tx_pick(j, some, all, r.c, r.n, &pick, err, errlen))) r.pick = pick;
                if (!rc && what == AGAIN && j->node[y1].v.i > (int64_t)r.n) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the text '%s' has %u commands", name, r.n);
                if (!rc) {
                    uint32_t taken = 0; const int had = r.now.why != NULL; free(r.now.why); r.now.why = NULL;
                    rc = what == AGAIN ? tx_again(&r, (uint32_t)j->node[y1].v.i - 1) : tx_run(&r, 0); tx_back(d);
                    const int refused = rc && what == AGAIN && !r.bad;      /* nothing was tried: a mistake of the question */
                    if (rc && r.bad && !r.c[r.bad - 1].done) { r.now.why = v9_strdup(err); r.now.wfrom = r.c[r.bad - 1].own; r.now.wto = r.c[r.bad - 1].end; }
                    { char e2[600]; if ((had || r.now.why) && !refused) (void)tx_put(d, name, &r.now, -1, e2, sizeof e2); vt_code = 0; if (!refused) taken = tx_sweep(d, name, &r.now); }
                    if (!refused) {
                    for (uint32_t k = 0; k < r.n; k++) { const TxCmd *y = &r.c[k]; if (y->state == SC_OK) done++; else if (y->state != SC_ERROR && y->done) was++; else if ((what == RUN && !pick) || y->state == SC_ERROR || y->how != TX_STAYS) waits++; }
                    vu_f(o, "{\"ok\":%s,\"done\":%u,\"before\":%u,\"waiting\":%u,\"error\":", rc ? "false" : "true", done, was, waits);
                    if (rc) { const TxCmd *b1 = r.bad ? &r.c[r.bad - 1] : NULL; vu_s(o, "{\"message\":"); vu_q(o, err); if (b1) { vu_s(o, ","); tl_at(o, b1->line, b1->col, b1->len); } vu_f(o, ",\"code\":%d}", rc); if (errlen) *err = 0; rc = VU_OK; } else vu_s(o, "null");
                    vu_s(o, ","); tx_list(o, r.c, r.n, what == RUN, NULL); vu_f(o, ",\"taken\":%u}", taken);
                    }
                }
                t = r.now; tx_cmds_free(r.c, r.n); free(pick); free(all); free(d->use); d->use = use;
            }
            v9_unlink(lp); W5Lock l = {fd, -1}; w5box_unlock(&l);     /* who waits for it sees that it is another file now */
        }
        free(lp); free(p); free(q);
    }
    tx_let(&t); free(name); free(text); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
/* for a run that is looked at (step.c): the commands of the text that wait, or that look, of those that were named. The run itself reads the text once more, at the same revision */
static int tx_plan(Vdb *d, const WJDoc *j, int64_t x, StRun *s, char *err, size_t errlen) {
    QvCache *c; TxObj t; TxCmd *v = NULL; uint32_t n = 0, m = 0; int odd, rc; uint8_t *p = NULL; memset(&t, 0, sizeof t);
    if (!(s->stored = vj_dup(j, ov_get(j, x, "name")))) return vu_fail(err, errlen, VU_E_ARG, "'name' is the name of a text");
    if ((rc = rg_need(d, NULL, NULL, RG_GRANT, err, errlen)) || (rc = qv_look(d, &c, err, errlen))) return rc;
    s->rev = c->have ? c->f.rev : 0; const int64_t rev = st_num(j, x, "revision", -1);
    if (rev >= 0 && (uint64_t)rev != s->rev) return vu_fail(err, errlen, VU_E_CONFLICT, "the file was changed meanwhile: it is at revision %llu, not %lld", VU_U(s->rev), (long long)rev);
    if (!(rc = tx_get(d, s->stored, &t, &odd, err, errlen)) && !t.have) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no text '%s'", s->stored);
    if (!rc) rc = tx_cmds(t.text, &t, &v, &n, err, errlen);
    if (!rc) rc = tx_pick(j, ov_get(j, x, "commands"), t.text, v, n, &p, err, errlen);
    if (!rc) {
        free(s->cmd); s->cmd = (StCmd *)edit_xcalloc(((size_t)n + 1) * sizeof *s->cmd);
        for (uint32_t k = 0; k < n; k++) if (!v[k].done && (!p || p[k])) { StCmd *y = &s->cmd[m++]; y->no = k; y->from = v[k].own; y->end = v[k].end; y->what = v[k].what; y->line = v[k].line; y->col = v[k].col; y->len = v[k].len; y->kind = v9_strdup(v[k].kind); }
        s->n = m; if (!m) rc = vu_fail(err, errlen, VU_E_ARG, "no command waits");
    }
    free(p); tx_cmds_free(v, n); tx_let(&t); vt_code = 0;
    return rc;
}
int vdb_code_text(Vdb *d, const char *ask, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); if (!ask || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const uint64_t n = strnlen(ask, 2 * (size_t)QV_MAX + 1); if (n > 2 * (uint64_t)QV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a text can have 64 MiB");
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)ask, n); const int rc = tx_do(d, &j, x, o, err, errlen); wj_free(&j);
    return rc;
}
