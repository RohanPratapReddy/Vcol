/* sheet.c: saved views of blocks: steps, a chart, parameters, as one JSON object with a name, about one table. They lie in <name>.qvcol as kind "sheet"; nothing runs from them, so reading one needs
 * no approval. Vcol keeps the object as it is and does not look inside. A name is compared byte for byte and belongs to its database. db.c includes this, after tool.c.
 * Reading needs select on the table; saving, renaming and dropping need grant on it (on the database, when the table is gone). */

static int sh_may(Vdb *d, uint32_t db, uint32_t tab, uint32_t need, char *err, size_t errlen) {
    char *b = rg_dbname(d, db), *t = b && tab != VR_NONE ? tg_name(d, db, tab) : NULL; vt_code = 0;
    const int rc = rg_need(d, b, t, need, err, errlen); free(b); free(t); return rc;
}
static void sh_say(Vdb *d, const QvObj *x, WJBuf *o) {
    char *b = rg_dbname(d, x->db), *t = b && x->tab != VR_NONE ? tg_name(d, x->db, x->tab) : NULL; vt_code = 0;
    vu_s(o, "\"name\":"); vu_q(o, x->name); vu_s(o, ",\"database\":"); tl_str(o, b); vu_s(o, ",\"table\":"); tl_str(o, t); free(b); free(t);
}
/* save, rename, drop. Without a revision it is tried again when somebody else was faster: what it was looked at with has to be what it changes */
static int sh_change(Vdb *d, int what, uint32_t db, uint32_t tab, const char *name, const char *to, const WJBuf *text, int replace, int64_t rev, uint64_t *now, char *err, size_t errlen) {
    if (d->in) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "sheets are not saved, renamed or dropped inside a transaction");
    for (int turn = 0;; turn++) {
        QvCache *c; int rc = qv_look(d, &c, err, errlen); if (rc) return rc;
        const QvObj *x = c->have ? qv_find(&c->f, QV_SHEET, db, name) : NULL; const uint64_t at = c->have ? c->f.rev : 0;
        if (!x && what) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no sheet '%s'", name);
        if (x && !what && !replace) return vu_fail(err, errlen, VU_E_EXISTS, "there is a sheet '%s' already: with 'replace' the new one takes its place", name);
        if (x && (rc = sh_may(d, db, x->tab, RG_GRANT, err, errlen))) return rc;
        if (!what && (rc = sh_may(d, db, tab, RG_GRANT, err, errlen))) return rc;
        QvObj o, was; memset(&o, 0, sizeof o); if (x) { was = *x; was.name = v9_strdup(x->name); }
        o.kind = QV_SHEET; o.lang = 1; o.db = db; o.head = (char *)(uintptr_t)"{}"; o.nhead = 2; o.tab = what ? x->tab : tab; o.name = (char *)(uintptr_t)(what ? to : name); if (o.name) o.nname = (uint32_t)strlen(o.name);
        o.text = what ? v9_strdup(x->text) : (char *)text->p; o.ntext = (uint32_t)(what ? x->ntext : text->n - 1);
        const QvEdit e = {what == 2 ? NULL : &o, what ? &was : NULL, replace};
        rc = qv_edit(d, &e, 1, rev < 0 ? (int64_t)at : rev, err, errlen);
        if (what) free(o.text);
        if (x) free(was.name);
        if (rc == VU_E_CONFLICT && rev < 0 && turn < 100) { QvCache *z; if (!qv_look(d, &z, err, errlen) && (z->have ? z->f.rev : 0) != at) { vt_code = 0; if (errlen) *err = 0; continue; } }
        *now = (rev < 0 ? at : (uint64_t)rev) + 1;
        return rc;
    }
}
static int sh_do(Vdb *d, const WJDoc *j, int64_t x, WJBuf *o, char *err, size_t errlen) {
    static const char *const doing[] = {"save", "rename", "drop", "get", "list"}, *const known[] = {"do", "name", "database", "table", "sheet", "to", "replace", "revision"};
    char *s[4]; static const char *const key[] = {"do", "name", "database", "table"}; int what = -1, rc = VU_OK; int64_t rev = -1; uint64_t now = 0; char *to = NULL; uint32_t db = VR_NONE, tab = VR_NONE; WJBuf text = {0};
    if (x < 0 || j->node[x].t != WJ_OBJ) return vu_fail(err, errlen, VU_E_ARG, "a JSON object with 'do' was expected");
    uint64_t at = (uint64_t)x + 1;
    for (uint64_t k = 0; k + 1 < j->node[x].n; k += 2) {
        const uint8_t *w = j->text + j->node[at].v.s.a; const uint64_t n = j->node[at].v.s.b; int hit = 0; for (size_t z = 0; z < sizeof known / sizeof *known; z++) hit |= strlen(known[z]) == n && !memcmp(known[z], w, n);
        if (!hit) return vu_fail(err, errlen, VU_E_ARG, "'%.*s' is not known here", (int)(n > 60 ? 60 : n), (const char *)w);
        at = wj_next(j, at); at = wj_next(j, at);
    }
    for (int k = 0; k < 4; k++) s[k] = NULL;
    for (int k = 0; k < 4 && !rc; k++) { const int64_t v = ov_get(j, x, key[k]); if (v < 0 || j->node[v].t == WJ_NULL) continue; if (!(s[k] = vj_dup(j, v)) || strlen(s[k]) != j->node[v].v.s.b) rc = vu_fail(err, errlen, VU_E_ARG, "'%s' has to be a text without zero bytes", key[k]); }
    if (!rc) { for (int k = 0; s[0] && k < 5; k++) if (!strcmp(s[0], doing[k])) what = k; if (what < 0) rc = vu_fail(err, errlen, VU_E_ARG, "'do' is save, get, list, rename or drop"); }
    const int64_t r = ov_get(j, x, "revision"), p = ov_get(j, x, "replace"), t = ov_get(j, x, "to"), body = ov_get(j, x, "sheet");
    if (!rc && r >= 0 && j->node[r].t != WJ_NULL && (j->node[r].t != WJ_INT || (rev = j->node[r].v.i) < 0)) rc = vu_fail(err, errlen, VU_E_ARG, "a revision is a number");
    if (!rc && p >= 0 && j->node[p].t != WJ_TRUE && j->node[p].t != WJ_FALSE) rc = vu_fail(err, errlen, VU_E_ARG, "'replace' is true or false");
    if (!rc && what != 4 && !s[1]) rc = vu_fail(err, errlen, VU_E_ARG, "the name of the sheet is missing");
    if (!rc && what == 1 && (!(to = vj_dup(j, t)) || strlen(to) != j->node[t].v.s.b)) rc = vu_fail(err, errlen, VU_E_ARG, "'to' has to be the new name");
    for (int k = 0; k < 2 && !rc && what < 2; k++) { const char *n = k ? to : s[1]; if (n && (!*n || strlen(n) > 200 || !wj_utf8((const uint8_t *)n, strlen(n)))) rc = vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 200 bytes of UTF-8"); }
    if (!rc && d->plain) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "sheets belong to a database file: this is a plain file");
    if (!rc && !what) {
        if (body < 0 || j->node[body].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "'sheet' has to be a JSON object");
        else if (!s[3]) rc = vu_fail(err, errlen, VU_E_ARG, "the table of the sheet is missing");
        else if (wj_dump(j, (uint64_t)body, 0, &text) || !wj_utf8(text.p, text.n)) rc = vu_fail(err, errlen, VU_E_DATA, "this sheet cannot be saved: a text in it is not valid UTF-8");
        else wjb_put(&text, "", 1);
    }
    const char *dn = s[2] ? s[2] : d->use;
    if (!rc && !(rc = rg_number(d, dn, s[3], &db, &tab, err, errlen))) {
        if (db == VR_NONE) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "no database '%s' in this file", dn ? dn : "");
        else if (s[3] && tab == VR_NONE && (what == 0 || what == 4)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no table '%s'", s[3]);
    }
    QvCache *c = NULL;
    if (!rc && what < 3) { rc = sh_change(d, what, db, tab, s[1], to, &text, p >= 0 && j->node[p].t == WJ_TRUE, rev, &now, err, errlen); if (!rc) vu_f(o, "{\"revision\":%llu}", VU_U(now)); }
    else if (!rc && !(rc = qv_look(d, &c, err, errlen))) {
        if (what == 3) {
            const QvObj *y = c->have ? qv_find(&c->f, QV_SHEET, db, s[1]) : NULL; WJDoc q; wj_init(&q);
            if (!y) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no sheet '%s'", s[1]);
            else if (!(rc = sh_may(d, y->db, y->tab, RG_SELECT, err, errlen))) {
                const int64_t z = wj_parse(&q, (const uint8_t *)y->text, y->ntext);      /* the file can come from anywhere */
                if (z < 0 || q.node[z].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_CORRUPT, "the sheet '%s' is no JSON object", s[1]);
                else { vu_f(o, "{\"revision\":%llu,", VU_U(c->f.rev)); sh_say(d, y, o); vu_s(o, ",\"sheet\":"); wjb_put(o, y->text, y->ntext); vu_s(o, "}"); }
            }
            wj_free(&q);
        } else {
            int some = 0; vu_f(o, "{\"revision\":%llu,\"sheets\":[", VU_U(c->have ? c->f.rev : 0));
            for (uint32_t k = 0; c->have && k < c->f.n; k++) {        /* those it may read */
                const QvObj *y = &c->f.o[k]; char e[300]; if (y->kind != QV_SHEET || y->db != db || (s[3] && y->tab != tab) || sh_may(d, y->db, y->tab, RG_SELECT, e, sizeof e)) continue;
                vu_s(o, some++ ? ",{" : "{"); sh_say(d, y, o); vu_s(o, "}");
            }
            vu_s(o, "]}");
        }
    }
    for (int k = 0; k < 4; k++) free(s[k]);
    free(to); free(text.p); vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}
int vdb_code_sheet(Vdb *d, const char *ask, WJBuf *o, char *err, size_t errlen) {
    VD_BEGIN(d); if (!ask || !o) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const uint64_t n = strnlen(ask, QV_MAX + 1); if (n > QV_MAX) return vu_fail(err, errlen, VU_E_LIMIT, "a sheet can have 64 MiB");
    WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, (const uint8_t *)ask, n); const int rc = sh_do(d, &j, x, o, err, errlen); wj_free(&j);
    return rc;
}
/* CREATE [OR REPLACE] SHEET n ON t AS '{..}'; ALTER SHEET n RENAME TO m; DROP SHEET [IF EXISTS] n; SHOW SHEETS [FROM t]; SHOW SHEET n */
static int sh_about(Sq *q) {
    const int make = sq_is(q, "create"), show = sq_is(q, "show"); if (!make && !show && !sq_is(q, "alter") && !sq_is(q, "drop")) return 0;
    sq_next(q); if (make && sq_is(q, "or")) { sq_next(q); sq_next(q); }
    return sq_is(q, "sheet") || (show && sq_is(q, "sheets"));
}
static int sh_command(QRun *r, const char *text, uint64_t n, int alone, uint64_t *used, VdbResult *s) {
    Qp own, *p = &own; memset(p, 0, sizeof own); cv_mem(&p->in, text, n); p->q.in = &p->in; p->q.kind = SQ_VCOL; p->q.max = n + 1; p->q.err = r->err; p->q.errlen = r->errlen; p->mem = r->mem;
    WJBuf b = {0}, o = {0}; const char *name = NULL, *to = NULL, *body = NULL; int replace = 0, is = 0, list = 0;
    do sq_next(&p->q); while (sq_is(&p->q, ";"));
    const int make = sq_is(&p->q, "create"), alter = sq_is(&p->q, "alter"), show = sq_is(&p->q, "show"), drop = sq_is(&p->q, "drop"); vu_s(&b, "{");
    if (make && sq_take(&p->q, "or")) { qp_want(p, "replace"); replace = 1; }
    sq_next(&p->q); list = show && sq_is(&p->q, "sheets");
    if (drop && sq_take(&p->q, "if")) { qp_want(p, "exists"); is = 1; }
    if (list) { if (sq_take(&p->q, "from")) fl_arg(p, '@', "", &b); }
    else if ((name = fl_word(p))) {
        if (make && !qp_want(p, "on") && !fl_arg(p, '@', "", &b) && !qp_want(p, "as")) body = qp_text(p);
        else if (alter && !qp_want(p, "rename") && !qp_want(p, "to")) to = fl_word(p);
    }
    if (!p->q.bad) *used = pg_end(p, alone);
    int rc = p->q.bad; free(p->q.s.p); cv_close(&p->in);
    if (!rc) {
        fl_key(&b, "do"); vu_q(&b, make ? "save" : alter ? "rename" : drop ? "drop" : list ? "list" : "get"); if (name) { fl_key(&b, "name"); vu_q(&b, name); } if (to) { fl_key(&b, "to"); vu_q(&b, to); }
        if (replace) { fl_key(&b, "replace"); vu_s(&b, "true"); }
        if (make) { WJDoc j; wj_init(&j); if (wj_parse(&j, (const uint8_t *)body, strlen(body)) < 0) rc = QR_NO(VU_E_ARG, "the text of the sheet is no JSON"); else { fl_key(&b, "sheet"); vu_s(&b, body); } wj_free(&j); }
        vu_s(&b, "}"); wjb_put(&b, "", 1);
    }
    if (!rc) rc = vdb_code_sheet(r->d, (const char *)b.p, &o, r->err, r->errlen);
    if (rc == VU_E_NOTFOUND && is) { qs_say(s, "there is no sheet '%s'", name); rc = VU_OK; }
    else if (!rc && show) {
        WJDoc j; wj_init(&j); const int64_t x = wj_parse(&j, o.p, o.n), l = x < 0 || !list ? -1 : ov_get(&j, x, "sheets"); static const char *const nm[] = {"name", "table", "sheet"};
        if (x < 0 || (list && l < 0)) rc = QR_NO(VU_E_OTHER, "the answer cannot be read");
        uint64_t at = list ? (uint64_t)l + 1 : (uint64_t)x; const uint64_t m = list && l >= 0 ? j.node[l].n : 1;
        for (uint64_t k = 0; k < m && !rc; k++, at = wj_next(&j, at)) {
            char *a = vj_dup(&j, ov_get(&j, (int64_t)at, "name")), *t = vj_dup(&j, ov_get(&j, (int64_t)at, "table")); WJBuf w = {0}; if (!list) wj_dump(&j, (uint64_t)ov_get(&j, (int64_t)at, "sheet"), 0, &w);
            const XVal v[] = {pg_txt(a), pg_txt(t), list ? xv_null() : xv_bytes(XV_JSON, w.p, w.n)}; rc = pg_cells(r, s, list ? 2 : 3, nm, v); free(a); free(t); free(w.p);
        }
        if (!rc && !s->ncol) rc = rg_heads(r, s, 2, nm);
        wj_free(&j);
    }
    free(b.p); free(o.p);
    return rc;
}
