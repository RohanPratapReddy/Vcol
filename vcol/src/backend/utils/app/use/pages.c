/* pages.c: part of use.c. Tables, sheets and pages of a file: utils/dataset and utils/blocks answer most of it. Here is which database a table is in, and every change of rows and columns that a page asks for.
 * A row is found again by its key, or by its place, and only changed when it still has the values that the page has seen. All of a question is done, or nothing. flow.c: rows that come from or go to another file */
typedef struct { char *path, *dir; Vdb *d; int plain, in; WJBuf t; WJDoc j; int64_t l; uint32_t ndb; } WuData;      /* in: it lies inside another file. l: the tables of the database in use */

static void wu_data_end(WuData *o) {
    char e[300]; if (o->d) { if (o->d->in) (void)vdb_rollback(o->d, NULL, e, sizeof e); (void)vdb_close(o->d, e, sizeof e); }
    if (o->dir) { wap_sweep(o->dir, 1); free(o->dir); }
    wj_free(&o->j); free(o->t.p); free(o->path); memset(o, 0, sizeof *o);
}
static int wu_data_at(const WuAsk *q, const char *path, int change, WuData *o) {      /* path: whole, looked at */
    memset(o, 0, sizeof *o); wj_init(&o->j); o->l = -1; int closed; const int kind = wu_kind(path, &closed); VdbOpt v; memset(&v, 0, sizeof v);
    if (kind != WU_DATASET && kind != WU_DATABASE && !closed) return vu_fail(WU_ERR(q), VU_E_ARG, "%s holds no tables", v9_base(path));
    o->path = vu_dup(path, strlen(path)); o->plain = vdb_is(path) != 1; v.read_only = o->plain || !change;
    int rc = vdb_open(path, &v, &o->d, WU_ERR(q)); if (!rc) rc = wap_whose(q->a, o->d, NULL, 0, WU_ERR(q));
    if (rc) wu_data_end(o); else vdb_limits(o->d, 0, q->stop);
    return rc;
}
static int wu_data(const WuAsk *q, int change, WuData *o) {
    char *path = NULL, *in = wu_text(q, "inside"); memset(o, 0, sizeof *o); int rc = wu_own(q, change ? WU_CHANGE : RG_SELECT, WU_THERE, &path);
    if (!rc && in && change) rc = vu_fail(WU_ERR(q), VU_E_PERM, "it lies inside another file, and is only looked at");
    if (!rc && in) {                                                  /* its name is that of its table, so the copy has it too */
        char *dir = wap_aside(path, WU_ERR(q)), *tmp = NULL; const char *b = in; for (const char *p = in; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
        if (!dir) rc = VU_E_IO;
        else {
            tmp = vu_path(dir, *b ? b : "one.vcol"); WuSink s = {q, NULL, v9_fopen(tmp, "wb"), 0, UINT64_MAX, 0};
            if (!s.f) rc = vu_fail(WU_ERR(q), VU_E_IO, "there is no place for it"); else { rc = wu_inside(q, path, in, &s); if (fclose(s.f) && !rc) rc = vu_fail(WU_ERR(q), VU_E_IO, "there is no place for it"); }
            if (!rc) rc = wu_data_at(q, tmp, 0, o);
            if (rc) { wap_sweep(dir, 1); free(dir); } else { o->dir = dir; o->in = 1; }
        }
        free(tmp);
    } else if (!rc) rc = wu_data_at(q, path, change, o);
    free(path); free(in); return rc;
}
/* ---- which table is meant */
static int wu_list(const WuAsk *q, WuData *o) {                       /* the tables of the database in use */
    wj_free(&o->j); wj_init(&o->j); o->t.n = 0; int rc = vdb_tables(o->d, &o->t, WU_ERR(q)); if (!rc && ((o->l = wj_parse(&o->j, o->t.p, o->t.n)) < 0 || o->j.node[o->l].t != WJ_ARR)) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the list of the tables cannot be read"); return rc;
}
static int64_t wu_listed(const WuData *o, const char *table) {
    uint64_t at = (uint64_t)o->l + 1; for (uint64_t k = 0; k < o->j.node[o->l].n; k++, at = wj_next(&o->j, at)) { char *n = vj_dup(&o->j, ov_get(&o->j, (int64_t)at, "name")); const int is = n && !strcmp(n, table); free(n); if (is) return (int64_t)at; }
    return -1;
}
static int wu_dbs(const WuAsk *q, const WuData *o, VNames *n) {       /* the names of the databases */
    WJBuf b = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l = -1; int rc = vdb_db_list(o->d, &b, WU_ERR(q)); if (!rc && ((l = wj_parse(&d, b.p, b.n)) < 0 || d.node[l].t != WJ_ARR)) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the list of the databases cannot be read");
    uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; !rc && k < d.node[l].n; k++, at = wj_next(&d, at)) { char *s = vj_dup(&d, ov_get(&d, (int64_t)at, "name")); if (s) vn_add(n, s); free(s); }
    wj_free(&d); free(b.p); return rc;
}
static char *wu_paged(const WuData *o) {                              /* the database that the pages of this file speak of; NULL: they do not say it */
    WJBuf b = {NULL, 0, 0}; WJDoc d; wj_init(&d); char e[300], *db = NULL; int64_t l, no = 0;
    if (!vcol_dataset_at(o->d, 2, "{\"do\":\"list\"}", &b, e, sizeof e) && (l = wj_parse(&d, b.p, b.n)) >= 0 && (l = ov_get(&d, l, "objects")) >= 0) {
        uint64_t at = (uint64_t)l + 1; for (uint64_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) { char *s = vj_dup(&d, ov_get(&d, (int64_t)at, "kind")); if (s && !strcmp(s, "dataset")) no = vj_int(&d, (int64_t)at, "number", 0); free(s); }
    }
    wj_free(&d);
    if (no > 0) { char ask[64]; snprintf(ask, sizeof ask, "{\"do\":\"get\",\"number\":%lld}", (long long)no); b.n = 0; wj_init(&d); if (!vcol_dataset_at(o->d, 2, ask, &b, e, sizeof e) && (l = wj_parse(&d, b.p, b.n)) >= 0) db = vj_dup(&d, ov_get(&d, ov_get(&d, l, "text"), "database")); wj_free(&d); }
    free(b.p); return db;
}
/* the database in use becomes the one with this table: db, else that of the pages, else the first one that has it. table NULL: only the database */
static int wu_table_in(const WuAsk *q, WuData *o, const char *db, const char *table) {
    int rc = VU_OK; VNames all; memset(&all, 0, sizeof all);
    if (o->plain) rc = wu_list(q, o);
    else if (db && *db) { if (!(rc = vdb_use(o->d, db, WU_ERR(q)))) rc = wu_list(q, o); }
    else if (!(rc = wu_dbs(q, o, &all)) && !(o->ndb = all.n)) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no database in it");
    else if (!rc) {
        char *mine = all.n > 1 ? wu_paged(o) : NULL; const char *first = mine && vn_has(&all, mine) ? mine : NULL; if (first) rc = vdb_use(o->d, first, WU_ERR(q)); else if (!o->d->use) rc = vdb_use(o->d, all.c[0], WU_ERR(q));
        first = first ? first : o->d->use; char *was = first ? vu_dup(first, strlen(first)) : NULL; if (!rc) rc = wu_list(q, o);
        if (!rc && table && wu_listed(o, table) < 0) {
            int hit = 0; for (uint32_t k = 0; k < all.n && !rc && !hit; k++) if (!(rc = vdb_use(o->d, all.c[k], WU_ERR(q))) && !(rc = wu_list(q, o))) hit = wu_listed(o, table) >= 0;
            if (!rc && !hit && was && !(rc = vdb_use(o->d, was, WU_ERR(q)))) rc = wu_list(q, o);
        }
        free(was); free(mine);
    }
    if (!rc && table && wu_listed(o, table) < 0) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no table '%s'", table);
    vnames_free(&all); return rc;
}
static int wu_table(const WuAsk *q, WuData *o, const char *table) { char *db = wu_text(q, "database"); const int rc = wu_table_in(q, o, db, table); free(db); return rc; }
static int wu_open(const WuAsk *q, int change, WuData *o, char **table) {      /* the file, and the table that the question names */
    *table = wu_text(q, "table"); int rc = *table && **table ? wu_data(q, change, o) : vu_fail(WU_ERR(q), VU_E_ARG, "which table?"); if (!*table || !**table) { memset(o, 0, sizeof *o); return rc; }
    if (!rc && (rc = wu_table(q, o, *table))) wu_data_end(o);
    return rc;
}
/* ---- the engine of the sheets. ask: without its last brace. d, *l: its answer, and one member of it */
static int wu_engine(const WuAsk *q, const WuData *o, WJBuf *ask, WJDoc *d, const char *key, int64_t *l) {
    WJBuf r = {NULL, 0, 0}; vu_s(ask, "}"); int rc = vcol_blocks_at(o->d, 1, (const char *)ask->p, ask->n, &r, WU_ERR(q)); wj_init(d);
    if (!rc && ((*l = wj_parse(d, r.p, r.n)) < 0 || (key && (*l = ov_get(d, *l, key)) < 0))) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the engine said something else");
    free(r.p); return rc;
}
static void wu_name(WJBuf *w, const char *s) { wap_name(w, s); }
/* why nothing can be changed in this file, "": it can */
static void wu_fixed(const WuAsk *q, const WuData *o, char *why, size_t room) {
    uint32_t whole = 0; char e[300] = ""; *why = 0;
    if (o->in) snprintf(why, room, "it lies inside another file");
    else if (q->text && ((void)rg_text_on(q->text, o->path, 0, &whole), (whole & WU_CHANGE) != WU_CHANGE)) snprintf(why, room, "you may only read this file");
    else if (may_go(o->path, VCOL_MAY_UPDATE, e, sizeof e) || may_go(o->path, VCOL_MAY_APPEND, e, sizeof e)) { snprintf(why, room, "%s", e); vt_code = 0; }
}
static int wu_facts(const WuAsk *q, WuData *o, WJBuf *out) {
    VNames all; memset(&all, 0, sizeof all); char why[320]; V9Stat st; int rc = o->plain ? VU_OK : wu_dbs(q, o, &all), put = 0; char *mine = all.n > 1 ? wu_paged(o) : NULL; wu_fixed(q, o, why, sizeof why);
    vu_f(out, "{\"database\":%s,\"bytes\":%llu,\"tables\":[", o->plain ? "false" : "true", VU_U(v9_stat(o->path, &st) ? 0 : st.st_size));
    for (uint32_t z = 0; z < (o->plain ? 1 : 2 * all.n) && !rc; z++) {      /* those of the pages first: a page takes the first table of a name */
        const char *db = o->plain ? "" : all.c[z % all.n]; if (!o->plain && (z < all.n) != (mine ? !strcmp(mine, db) : z % all.n == 0)) continue;
        if ((!o->plain && (rc = vdb_use(o->d, db, WU_ERR(q)))) || (rc = wu_list(q, o))) break;
        const uint32_t n = o->j.node[o->l].n; uint64_t at = (uint64_t)o->l + 1;
        for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&o->j, at)) {
            const int64_t x = (int64_t)at; char *name = vj_dup(&o->j, ov_get(&o->j, x, "name")), *no = vj_dup(&o->j, ov_get(&o->j, x, "read_only")); const int64_t rules = ov_get(&o->j, x, "rules"), key = rules < 0 ? -1 : ov_get(&o->j, rules, "key"); const uint64_t bytes = (uint64_t)vj_int(&o->j, x, "bytes", 0);
            WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t c = -1; vu_s(&w, "{\"do\":\"columns\""); wu_q(&w, "table", name); rc = wu_engine(q, o, &w, &d, "columns", &c);
            if (!rc) {
                const int has = key >= 0 && o->j.node[key].t == WJ_ARR && o->j.node[key].n; vu_s(out, put++ ? ",{" : "{"); wu_q(out, "name", name); wu_q(out, "database", db); wu_n(out, "rows", (uint64_t)vj_int(&o->j, x, "rows", 0)); vu_s(out, ",\"columns\":"); wj_dump(&d, (uint64_t)c, 0, out);
                vu_s(out, ",\"key\":"); if (has) wj_dump(&o->j, (uint64_t)key, 0, out); else vu_s(out, "[]");
                wu_q(out, "fixed", *why ? why : no && *no ? no : !has && vj_int(&o->j, x, "partitions", 0) > 0 ? "its rows lie in parts, and no column says which row is meant: it needs a key" : ""); wu_n(out, "bytes", o->plain && n == 1 ? (uint64_t)(v9_stat(o->path, &st) ? 0 : st.st_size) : bytes); vu_s(out, "}");
            }
            wj_free(&d); free(w.p); free(name); free(no);
        }
    }
    vu_s(out, "],\"programs\":[");
    if (!rc && !o->plain && !o->in) {
        WJBuf b = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l; char e[300];
        if (!vdb_code_list(o->d, 0, &b, e, sizeof e) && (l = wj_parse(&d, b.p, b.n)) >= 0) {
            const int64_t ok = ov_get(&d, l, "approved"), a = ov_get(&d, l, "objects"); uint64_t at = (uint64_t)a + 1;
            for (uint64_t k = 0; a >= 0 && k < d.node[a].n; k++, at = wj_next(&d, at)) { char *n = vj_dup(&d, ov_get(&d, (int64_t)at, "name")), *kind = vj_dup(&d, ov_get(&d, (int64_t)at, "kind")); vu_s(out, k ? ",{" : "{"); wu_q(out, "name", n); wu_q(out, "kind", kind); wu_b(out, "approved", ok >= 0 && d.node[ok].t == WJ_TRUE); vu_s(out, "}"); free(n); free(kind); }
        }
        wj_free(&d); free(b.p);
    }
    vu_s(out, "]}"); free(mine); vnames_free(&all); return rc;
}

/* ---- values from a page as a column of the engine: texts first, which then become the type of the column */
typedef struct { WJBuf b; uint64_t *ends, n, cap; uint8_t *valid; char *name; } WuCol;
static void wu_col_end(WuCol *c) { free(c->b.p); free(c->ends); free(c->valid); free(c->name); memset(c, 0, sizeof *c); }
static void wu_col_put(WuCol *c, const void *p, uint64_t n, int there) {
    if (c->n == c->cap) { c->cap = c->cap ? 2 * c->cap : 256; c->ends = (uint64_t *)conv_xrealloc(c->ends, (size_t)c->cap * 8); c->valid = (uint8_t *)conv_xrealloc(c->valid, (size_t)c->cap); }
    if (there && n) wjb_put(&c->b, p, n);
    c->valid[c->n] = (uint8_t)there; c->ends[c->n++] = c->b.n;
}
static void wu_col_json(WuCol *c, const WJDoc *j, int64_t v) {
    if (v < 0 || j->node[v].t == WJ_NULL) wu_col_put(c, NULL, 0, 0);
    else if (j->node[v].t == WJ_STR) wu_col_put(c, j->text + j->node[v].v.s.a, j->node[v].v.s.b, 1);
    else { WJBuf w = {NULL, 0, 0}; wj_dump(j, (uint64_t)v, 0, &w); wu_col_put(c, w.p, w.n, 1); free(w.p); }
}
static void wu_col_in(const WuCol *c, W5In *in) {
    memset(in, 0, sizeof *in); in->kind = W5I_TEXT; in->name = (const uint8_t *)c->name; in->name_len = (uint32_t)strlen(c->name); in->rows = c->n; in->ends = c->ends; in->bytes = c->b.p ? c->b.p : (const uint8_t *)"";
    for (uint64_t k = 0; k < c->n; k++) if (!c->valid[k]) { in->valid = c->valid; break; }
}
/* what the kinds of the pages are in a file: as SQL says it, and as the engine does */
static const char *wu_sql_type(const char *cls) { return !cls ? NULL : !strcmp(cls, "number") ? "DOUBLE PRECISION" : !strcmp(cls, "date") ? "DATE" : !strcmp(cls, "datetime") ? "TIMESTAMP" : !strcmp(cls, "logical") ? "BOOLEAN" : !strcmp(cls, "text") || !strcmp(cls, "any") ? "TEXT" : NULL; }
static int wu_field(const char *cls, const char *name, VuField *f) {
    memset(f, 0, sizeof *f); const char *t = !cls ? NULL : !strcmp(cls, "number") ? "f8" : !strcmp(cls, "date") || !strcmp(cls, "datetime") ? "datetime" : !strcmp(cls, "logical") ? "bool" : !strcmp(cls, "text") || !strcmp(cls, "any") ? "text" : NULL; if (!t) return 1;
    f->name = (char *)(uintptr_t)name; f->name_len = (uint32_t)strlen(name); snprintf(f->type, sizeof f->type, "%s", t); f->unit = !strcmp(cls, "date") ? 3 : 8; f->nullable = 1; return 0;
}
/* columns of texts with the types of s, by name. rc < 0: which value does not fit */
static int wu_fit(const WuAsk *q, WuCol *c, uint32_t n, const VuSchema *s, VuBatch *b) {
    memset(b, 0, sizeof *b); VuSchema t; t.f = (VuField *)edit_xcalloc((n + 1ull) * sizeof *t.f); t.n = 0; int rc = VU_OK; b->in = (W5In *)kalloc(&b->keep, (n + 1ull) * sizeof *b->in); b->n = n; b->rows = n ? c[0].n : 0;
    for (uint32_t k = 0; k < n && !rc; k++) { wu_col_in(&c[k], &b->in[k]); const int64_t at = vu_schema_find(s, c[k].name, strlen(c[k].name)); if (at < 0) rc = vu_fail(WU_ERR(q), VU_E_SCHEMA, "there is no column '%s'", c[k].name); else { t.f[t.n] = s->f[at]; t.f[t.n++].nullable = 1; } }
    if (!rc) rc = vu_coerce(b, &t, 1, VU_BAD_FAIL, NULL, NULL, WU_ERR(q));
    free(t.f); if (rc) vu_batch_free(b); return rc;
}

/* ---- rows that were changed on a page */
static int wu_alike(const WJDoc *a, int64_t x, const WJDoc *b, int64_t y) {      /* two values, as a page has seen them */
    const int s = x < 0 ? WJ_NULL : a->node[x].t, t = y < 0 ? WJ_NULL : b->node[y].t; if (s == WJ_NULL || t == WJ_NULL) return s == t;
    if ((s == WJ_INT || s == WJ_FLOAT) && (t == WJ_INT || t == WJ_FLOAT)) return s == WJ_INT && t == WJ_INT ? a->node[x].v.i == b->node[y].v.i : (s == WJ_INT ? (double)a->node[x].v.i : a->node[x].v.f) == (t == WJ_INT ? (double)b->node[y].v.i : b->node[y].v.f);
    if (s != t) return 0;
    if (s == WJ_STR) return a->node[x].v.s.b == b->node[y].v.s.b && !memcmp(a->text + a->node[x].v.s.a, b->text + b->node[y].v.s.a, a->node[x].v.s.b);
    WJBuf v = {NULL, 0, 0}, w = {NULL, 0, 0}; wj_dump(a, (uint64_t)x, 0, &v); wj_dump(b, (uint64_t)y, 0, &w); const int same = v.n == w.n && !memcmp(v.p, w.p, v.n); free(v.p); free(w.p); return same;
}
typedef struct { int64_t x, row, key, old, now; int what; } WuRow;     /* one change: its place in the question. what: 0 changed, 1 gone, 2 new */
/* the row at `at` (a list of values) against `old`. names: the columns of the answer */
static int wu_was(const WuAsk *q, const WuRow *r, const WJDoc *d, const VNames *names, uint64_t at) {
    if (r->old < 0) return VU_OK;
    uint64_t *v = (uint64_t *)edit_xmalloc((names->n + 1ull) * 8), z = at + 1; int rc = VU_OK; for (uint32_t k = 0; k < names->n; k++, z = wj_next(d, z)) v[k] = z;
    uint64_t o = (uint64_t)r->old + 1;
    for (uint64_t k = 0; k < q->d.node[r->old].n && !rc; k += 2) {
        const uint64_t val = wj_next(&q->d, o); char *c = vj_dup(&q->d, (int64_t)o); uint32_t i = 0; while (c && i < names->n && strcmp(names->c[i], c)) i++;
        if (!c || i == names->n) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "the column '%s' is not there any more: nothing was changed", c ? c : ""); else if (!wu_alike(&q->d, (int64_t)val, d, (int64_t)v[i])) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "row %lld: somebody changed '%s' meanwhile. Nothing was saved: look at the table again", (long long)r->row + 1, c);
        free(c); o = wj_next(&q->d, val);
    }
    free(v); return rc;
}
static void wu_answer_names(const WJDoc *d, int64_t top, VNames *n) { const int64_t c = ov_get(d, top, "columns"); uint64_t at = (uint64_t)c + 1; for (uint64_t k = 0; c >= 0 && k < d->node[c].n; k++, at = wj_next(d, at)) { char *s = vj_dup(d, ov_get(d, (int64_t)at, "name")); vn_add(n, s ? s : ""); free(s); } }
static int wu_row_cmp(const void *a, const void *b) { const WuRow *x = (const WuRow *)a, *y = (const WuRow *)b; return x->row < y->row ? -1 : x->row > y->row; }
static void wu_key_text(const WJDoc *j, int64_t o, const char *k, WJBuf *w) { const int64_t v = ov_get(j, o, k); if (v >= 0 && (j->node[v].t == WJ_FLOAT || j->node[v].t == WJ_INT)) vu_f(w, "%.17g", j->node[v].t == WJ_INT ? (double)j->node[v].v.i : j->node[v].v.f); else if (v < 0) vu_s(w, "null"); else wj_dump(j, (uint64_t)v, 0, w); vu_s(w, "\x1f"); }
/* are these rows, up to 200, still as the page has seen them? By their key */
static int wu_check_keys(const WuAsk *q, const WuData *o, const char *table, const VNames *key, const WuRow *r, uint32_t n) {
    WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t top = -1; vu_s(&w, "{\"do\":\"run\",\"count\":100000"); wu_q(&w, "table", table); vu_s(&w, ",\"steps\":[{\"do\":\"filter\",\"where\":{\"any\":["); int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc; k++) {
        vu_s(&w, k ? ",{\"all\":[" : "{\"all\":[");
        for (uint32_t c = 0; c < key->n && !rc; c++) { const int64_t v = r[k].key < 0 ? -1 : ov_get(&q->d, r[k].key, key->c[c]); if (v < 0 || q->d.node[v].t == WJ_NULL) rc = vu_fail(WU_ERR(q), VU_E_ARG, "row %lld: its '%s' is missing", (long long)r[k].row + 1, key->c[c]); else { vu_s(&w, c ? ",{\"is\":\"equals\"" : "{\"is\":\"equals\""); wu_q(&w, "column", key->c[c]); vu_s(&w, ",\"value\":"); wj_dump(&q->d, (uint64_t)v, 0, &w); vu_s(&w, "}"); } }
        vu_s(&w, "]}");
    }
    vu_s(&w, "]}}]"); if (rc) { free(w.p); return rc; }
    rc = wu_engine(q, o, &w, &d, NULL, &top); VNames names; memset(&names, 0, sizeof names); W5Map map; w5map_init(&map); uint64_t *at = NULL;
    if (!rc) {
        wu_answer_names(&d, top, &names); const int64_t rows = ov_get(&d, top, "rows"); const uint64_t m = rows < 0 ? 0 : d.node[rows].n; at = (uint64_t *)edit_xmalloc((size_t)(m + 1) * 8); uint64_t z = (uint64_t)rows + 1; WJBuf t = {NULL, 0, 0};
        for (uint64_t i = 0; i < m; i++, z = wj_next(&d, z)) {
            t.n = 0; at[i] = z; for (uint32_t c = 0; c < key->n; c++) { uint64_t v = z + 1; for (uint32_t s = 0; s < names.n && strcmp(names.c[s], key->c[c]); s++) v = wj_next(&d, v); if (d.node[v].t == WJ_FLOAT || d.node[v].t == WJ_INT) vu_f(&t, "%.17g", d.node[v].t == WJ_INT ? (double)d.node[v].v.i : d.node[v].v.f); else wj_dump(&d, v, 0, &t); vu_s(&t, "\x1f"); }
            int added = 0; (void)w5map_put(&map, t.p, t.n, &added);
        }
        for (uint32_t k = 0; k < n && !rc; k++) {
            t.n = 0; for (uint32_t c = 0; c < key->n; c++) wu_key_text(&q->d, r[k].key, key->c[c], &t);
            const int64_t i = w5map_get(&map, t.p, t.n); rc = i < 0 ? vu_fail(WU_ERR(q), VU_E_CONFLICT, "row %lld: somebody took it away meanwhile. Nothing was saved: look at the table again", (long long)r[k].row + 1) : wu_was(q, &r[k], &d, &names, at[i]);
        }
        free(t.p);
    }
    free(at); w5map_free(&map); vnames_free(&names); wj_free(&d); free(w.p); return rc;
}
/* the same by their place; r is in order */
static int wu_check_places(const WuAsk *q, const WuData *o, const char *table, const WuRow *r, uint32_t n) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc;) {
        uint32_t m = k + 1; while (m < n && r[m].row - r[k].row < 2000) m++;
        WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t top = -1; VNames names; memset(&names, 0, sizeof names); vu_s(&w, "{\"do\":\"run\""); wu_n(&w, "start", (uint64_t)r[k].row); wu_n(&w, "count", (uint64_t)(r[m - 1].row - r[k].row) + 1); wu_q(&w, "table", table);
        if (!(rc = wu_engine(q, o, &w, &d, NULL, &top))) {
            wu_answer_names(&d, top, &names); const int64_t rows = ov_get(&d, top, "rows"); const uint64_t have = rows < 0 ? 0 : d.node[rows].n; uint64_t z = (uint64_t)rows + 1, i = 0;
            for (uint32_t c = k; c < m && !rc; c++) { const uint64_t want = (uint64_t)(r[c].row - r[k].row); while (i < want && i < have) { z = wj_next(&d, z); i++; } rc = i >= have ? vu_fail(WU_ERR(q), VU_E_CONFLICT, "row %lld is not there any more. Nothing was saved: look at the table again", (long long)r[c].row + 1) : wu_was(q, &r[c], &d, &names, z); }
        }
        vnames_free(&names); wj_free(&d); free(w.p); k = m;
    }
    return rc;
}
static void wu_cell(const WJDoc *j, int64_t v, const char *type, VdbCell *c, char **own) {      /* as a parameter of a command */
    memset(c, 0, sizeof *c); *own = NULL; const int t = v < 0 ? WJ_NULL : j->node[v].t; const int dec = type && !strcmp(type, "decimal"), doc = type && !strcmp(type, "json");
    if (t == WJ_NULL) c->type = VDB_T_NULL; else if (t == WJ_TRUE || t == WJ_FALSE) { c->type = VDB_T_BOOL; c->i = t == WJ_TRUE; }
    else if (t == WJ_STR && !doc) { c->type = type && !strcmp(type, "datetime") ? VDB_T_DATE : VDB_T_TEXT; c->p = (const char *)j->text + j->node[v].v.s.a; c->n = j->node[v].v.s.b; }
    else if (t == WJ_INT && !dec && !doc) { c->type = VDB_T_INT; c->i = j->node[v].v.i; } else if (t == WJ_FLOAT && !dec && !doc) { c->type = VDB_T_FLOAT; c->f = j->node[v].v.f; }
    else { WJBuf w = {NULL, 0, 0}; wj_dump(j, (uint64_t)v, 0, &w); c->type = dec && (t == WJ_INT || t == WJ_FLOAT) ? VDB_T_DECIMAL : VDB_T_JSON; c->p = *own = vu_dup((const char *)w.p, w.n); c->n = w.n; free(w.p); }
}
static char *wu_type_of(const WuData *o, int64_t tab, const char *col) {      /* the type that the file says */
    const int64_t c = ov_get(&o->j, tab, "columns"); uint64_t at = (uint64_t)c + 1; for (uint64_t k = 0; c >= 0 && k < o->j.node[c].n; k++, at = wj_next(&o->j, at)) { char *n = vj_dup(&o->j, ov_get(&o->j, (int64_t)at, "name")); const int is = n && !strcmp(n, col); free(n); if (is) return vj_dup(&o->j, ov_get(&o->j, (int64_t)at, "type")); }
    return NULL;
}
typedef struct { WJBuf s; VdbCell *c; char **own; uint32_t n, cap; } WuSql;
static void wu_sql_end(WuSql *s) { for (uint32_t k = 0; k < s->n; k++) free(s->own[k]); free(s->own); free(s->c); free(s->s.p); memset(s, 0, sizeof *s); }
static void wu_sql_val(const WuAsk *q, const WuData *o, int64_t tab, const char *col, int64_t v, WuSql *s) {
    if (s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 16; s->c = (VdbCell *)conv_xrealloc(s->c, s->cap * sizeof *s->c); s->own = (char **)conv_xrealloc(s->own, s->cap * sizeof *s->own); }
    char *t = wu_type_of(o, tab, col); wu_cell(&q->d, v, t, &s->c[s->n], &s->own[s->n]); free(t); vu_f(&s->s, "$%u", ++s->n);
}
static int wu_sql_run(const WuAsk *q, const WuData *o, WuSql *s, int64_t want) {      /* want: how many rows it has to reach, -1: any */
    VdbResult *r = NULL; wjb_put(&s->s, "", 1); int rc = vdb_exec(o->d, (const char *)s->s.p, s->c, s->n, NULL, &r, WU_ERR(q)); if (!rc && want >= 0 && vdb_result_changed(r) != (uint64_t)want) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "somebody changed these rows meanwhile, or a rule of the table left them as they are. Nothing was saved"); vdb_result_free(r); wu_sql_end(s); return rc;
}
static int wu_say(const WuAsk *q, const WuData *o, const char *a, const char *table, const char *b, const char *name, const char *z) {      /* one command: a "table" b "name" z */
    WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, a); wu_name(&s.s, table); vu_s(&s.s, b); if (name) wu_name(&s.s, name); if (z) vu_s(&s.s, z); return wu_sql_run(q, o, &s, -1);
}
/* new rows of a table of a database, those with the same columns together */
static int wu_insert(const WuAsk *q, const WuData *o, const char *table, int64_t tab, const WuRow *r, uint32_t n) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc;) {
        VNames c; memset(&c, 0, sizeof c); uint64_t at = (uint64_t)r[k].now + 1; if (r[k].now >= 0) for (uint64_t z = 0; z < q->d.node[r[k].now].n; z += 2) { char *s = vj_dup(&q->d, (int64_t)at); if (s) vn_add(&c, s); free(s); at = wj_next(&q->d, wj_next(&q->d, at)); }
        uint32_t m = k + 1; const uint32_t most = c.n ? 2000 / c.n + 1 : 1;
        for (; m < n && m - k < most; m++) { int same = r[m].now >= 0 && r[k].now >= 0 && q->d.node[r[m].now].n == q->d.node[r[k].now].n; for (uint32_t z = 0; z < c.n && same; z++) same = ov_get(&q->d, r[m].now, c.c[z]) >= 0; if (!same) break; }
        WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, "INSERT INTO "); wu_name(&s.s, table);
        if (!c.n) vu_s(&s.s, " DEFAULT VALUES");
        else {
            vu_s(&s.s, " ("); for (uint32_t z = 0; z < c.n; z++) { if (z) vu_s(&s.s, ", "); wu_name(&s.s, c.c[z]); } vu_s(&s.s, ") VALUES ");
            for (uint32_t i = k; i < m; i++) { vu_s(&s.s, i > k ? ", (" : "("); for (uint32_t z = 0; z < c.n; z++) { if (z) vu_s(&s.s, ", "); wu_sql_val(q, o, tab, c.c[z], ov_get(&q->d, r[i].now, c.c[z]), &s); } vu_s(&s.s, ")"); }
        }
        rc = wu_sql_run(q, o, &s, -1); vnames_free(&c); k = m; if (!rc) rc = wu_left(q);
    }
    return rc;
}
static int wu_fields(Vdb *d, const char *table, VuSchema *s, char *err, size_t errlen) {      /* wap_fields looks into a transaction */
    char e[300]; int own = 0; const int mine = !d->in; memset(s, 0, sizeof *s); int rc = mine ? vdb_begin(d, 0, err, errlen) : VU_OK; if (!rc) rc = wap_fields(d, table, s, &own, err, errlen); if (mine && d->in) (void)vdb_rollback(d, NULL, e, sizeof e); return rc;
}
/* the types of a table: of a database as the transaction sees it */
static int wu_schema(const WuAsk *q, const WuData *o, const char *at, const char *table, VuSchema *s) { return o->plain ? vu_schema_read(at, s, WU_ERR(q)) : wu_fields(o->d, table, s, WU_ERR(q)); }
static char *wu_plain_at(const WuData *o, const char *file, const char *table) {      /* a table of a plain file. One table can have a name of its own too, and keeps it only when it is called by it. After wu_list */
    W5FileTables t; char e[300]; memset(&t, 0, sizeof t); const int named = o->j.node[o->l].n > 1 || (!w5file_tables(file, &t, e, sizeof e) && t.named); w5file_tables_free(&t); return named ? vdb_address(file, NULL, table) : vu_dup(file, strlen(file));
}
/* changes by the place of a row, as operations of the engine. r in order of the rows: changed and gone; add: the new ones */
static int wu_apply(const WuAsk *q, const WuData *o, const char *table, const WuRow *r, uint32_t n, const WuRow *add, uint32_t nadd, const char *etag) {
    char *at = o->plain ? wu_plain_at(o, o->path, table) : NULL; VuSchema s; memset(&s, 0, sizeof s); int rc = wu_schema(q, o, at, table, &s); uint64_t *gone = (uint64_t *)edit_xmalloc((n + 1ull) * 8), **rows = NULL; uint32_t ng = 0; W5Op *op = NULL; uint32_t nop = 0; VuBatch *b = NULL;
    WuCol *c = NULL, *all = NULL; if (!rc) { c = (WuCol *)edit_xcalloc((s.n + 1ull) * sizeof *c); all = (WuCol *)edit_xcalloc((s.n + 1ull) * sizeof *all); rows = (uint64_t **)edit_xcalloc((s.n + 1ull) * sizeof *rows); op = (W5Op *)edit_xcalloc((s.n + 2ull) * sizeof *op); b = (VuBatch *)edit_xcalloc((s.n + 2ull) * sizeof *b); }
    for (uint32_t k = 0; k < n && !rc; k++) {
        if (r[k].what == 1) { gone[ng++] = (uint64_t)r[k].row; continue; }
        uint64_t x = (uint64_t)r[k].now + 1; if (r[k].now >= 0) for (uint64_t z = 0; z < q->d.node[r[k].now].n && !rc; z += 2) {
            const uint64_t v = wj_next(&q->d, x); char *name = vj_dup(&q->d, (int64_t)x); const int64_t i = name ? vu_schema_find(&s, name, strlen(name)) : -1; if (i < 0) rc = vu_fail(WU_ERR(q), VU_E_SCHEMA, "there is no column '%s'", name ? name : "");
            else { if (!c[i].name) { c[i].name = vu_dup(name, strlen(name)); rows[i] = (uint64_t *)edit_xmalloc((n + 1ull) * 8); } rows[i][c[i].n] = (uint64_t)r[k].row; wu_col_json(&c[i], &q->d, (int64_t)v); }
            free(name); x = wj_next(&q->d, v);
        }
    }
    for (uint32_t i = 0; i < s.n && !rc; i++) if (c[i].n && !(rc = wu_fit(q, &c[i], 1, &s, &b[nop]))) { op[nop].op = W5OP_UPDATE; op[nop].rows = rows[i]; op[nop].nrows = c[i].n; op[nop].in = b[nop].in; op[nop].ncols = 1; nop++; }
    if (nadd && !rc) {                                                /* a plain file takes all columns: what was not typed is empty */
        for (uint32_t i = 0; i < s.n; i++) { all[i].name = vu_dup(s.f[i].name, strlen(s.f[i].name)); for (uint32_t k = 0; k < nadd; k++) wu_col_json(&all[i], &q->d, add[k].now < 0 ? -1 : ov_get(&q->d, add[k].now, s.f[i].name)); }
        for (uint32_t k = 0; k < nadd && !rc; k++) if (add[k].now >= 0) { uint64_t x = (uint64_t)add[k].now + 1; for (uint64_t z = 0; z < q->d.node[add[k].now].n && !rc; z += 2) { char *name = vj_dup(&q->d, (int64_t)x); if (!name || vu_schema_find(&s, name, strlen(name)) < 0) rc = vu_fail(WU_ERR(q), VU_E_SCHEMA, "there is no column '%s'", name ? name : ""); free(name); x = wj_next(&q->d, wj_next(&q->d, x)); } }
        if (!rc && !(rc = wu_fit(q, all, s.n, &s, &b[nop]))) { op[nop].op = W5OP_APPEND; op[nop].in = b[nop].in; op[nop].ncols = s.n; nop++; }
    }
    if (ng) { op = (W5Op *)conv_xrealloc(op, (nop + 1ull) * sizeof *op); memset(&op[nop], 0, sizeof *op); op[nop].op = W5OP_DELETE; op[nop].rows = gone; op[nop++].nrows = ng; }
    if (!rc && nop) {
        if (!o->plain) rc = vdb_change(o->d, table, op, nop, WU_ERR(q));
        else {
            W5Write *w = w5_change_options(0, NULL, NULL, 0, NULL); char now[80]; if (!w) rc = vu_fail(WU_ERR(q), VU_E_OTHER, "no memory");
            else if ((rc = vu_etag(o->path, 0, now, WU_ERR(q)))) {} else if (strcmp(now, etag)) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "somebody changed the file meanwhile. Nothing was saved: look at the table again");
            else if (w5_apply(at, op, nop, w, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA);
            free(w);
        }
    }
    if (b) for (uint32_t k = 0; k < s.n + 1; k++) vu_batch_free(&b[k]);
    for (uint32_t i = 0; c && i < s.n; i++) { wu_col_end(&c[i]); wu_col_end(&all[i]); free(rows[i]); }
    free(b); free(op); free(rows); free(c); free(all); free(gone); vu_schema_free(&s); free(at); return rc;
}
static int wu_change(const WuAsk *q, WJBuf *out) {
    enum { WU_CHANGES = 100000 }; WuData o; char *table = NULL, etag[80] = ""; const int64_t l = ov_get(&q->d, q->x, "changes"); if (l < 0 || q->d.node[l].t != WJ_ARR) return vu_fail(WU_ERR(q), VU_E_ARG, "which changes?");
    const uint32_t n = (uint32_t)q->d.node[l].n; if (n > WU_CHANGES) return vu_fail(WU_ERR(q), VU_E_LIMIT, "at most %d rows are saved at once: import them, or make a step of a sheet", WU_CHANGES);
    WuRow *r = (WuRow *)edit_xcalloc((n + 1ull) * sizeof *r), *add = (WuRow *)edit_xcalloc((n + 1ull) * sizeof *add); uint32_t m = 0, na = 0, keyed = 0; uint64_t at = (uint64_t)l + 1; int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&q->d, at)) {
        WuRow x = {(int64_t)at, vj_int(&q->d, (int64_t)at, "row", -1), ov_get(&q->d, (int64_t)at, "key"), ov_get(&q->d, (int64_t)at, "old"), ov_get(&q->d, (int64_t)at, "now"), -1}; char *w = vj_dup(&q->d, ov_get(&q->d, (int64_t)at, "what")); x.what = !w ? -1 : !strcmp(w, "changed") ? 0 : !strcmp(w, "gone") ? 1 : !strcmp(w, "new") ? 2 : -1; free(w);
        if (x.what < 0 || (x.what < 2 && x.row < 0) || (x.now >= 0 && q->d.node[x.now].t != WJ_OBJ) || (x.old >= 0 && q->d.node[x.old].t != WJ_OBJ) || (x.key >= 0 && q->d.node[x.key].t != WJ_OBJ) || (!x.what && x.now < 0)) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a broken change");
        else if (x.what == 2) add[na++] = x; else { keyed += x.key >= 0; if (x.key < 0 && x.old < 0) rc = vu_fail(WU_ERR(q), VU_E_ARG, "a row that is changed needs its key, or its old values"); r[m++] = x; }
    }
    if (rc || (rc = wu_open(q, 1, &o, &table))) { free(r); free(add); free(table); return rc; }
    const int64_t tab = wu_listed(&o, table), rules = ov_get(&o.j, tab, "rules"), kl = rules < 0 ? -1 : ov_get(&o.j, rules, "key"); VNames key; memset(&key, 0, sizeof key);
    if (kl >= 0 && o.j.node[kl].t == WJ_ARR) { uint64_t z = (uint64_t)kl + 1; for (uint64_t k = 0; k < o.j.node[kl].n; k++, z = wj_next(&o.j, z)) { char *s = vj_dup(&o.j, (int64_t)z); if (s) vn_add(&key, s); free(s); } }
    const int by = !o.plain && key.n && keyed == m; qsort(r, m, sizeof *r, wu_row_cmp);
    if (!by) for (uint32_t k = 0; k < m && !rc; k++) { if (r[k].old < 0) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "the table has another key now. Nothing was saved: look at it again"); else if (k && r[k].row == r[k - 1].row) rc = vu_fail(WU_ERR(q), VU_E_ARG, "row %lld is there twice", (long long)r[k].row + 1); }
    if (!rc) rc = o.plain ? vu_etag(o.path, 0, etag, WU_ERR(q)) : vdb_begin(o.d, 1, WU_ERR(q));
    if (!rc && !by && m && !o.plain && vj_int(&o.j, tab, "partitions", 0) > 0) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "its rows lie in parts, and no column says which row is meant: it needs a key");
    for (uint32_t k = 0; by && k < m && !rc; k += 200) { wu_tell((void *)(uintptr_t)q, k, n); if (!(rc = wu_check_keys(q, &o, table, &key, r + k, m - k < 200 ? m - k : 200))) rc = wu_left(q); }
    if (!rc && !by) rc = wu_check_places(q, &o, table, r, m);
    if (!rc && !by) rc = wu_apply(q, &o, table, r, m, add, o.plain ? na : 0, etag);
    for (uint32_t turn = 0; by && turn < 2 && !rc; turn++) for (uint32_t k = 0; k < m && !rc; k++) {      /* rows that go make room for the values of others */
        if (r[k].what != (turn ? 0 : 1)) continue;
        WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, turn ? "UPDATE " : "DELETE FROM "); wu_name(&s.s, table);
        if (turn) { vu_s(&s.s, " SET "); uint64_t x = (uint64_t)r[k].now + 1; for (uint64_t z = 0; z < q->d.node[r[k].now].n; z += 2) { const uint64_t v = wj_next(&q->d, x); char *c = vj_dup(&q->d, (int64_t)x); if (z) vu_s(&s.s, ", "); wu_name(&s.s, c ? c : ""); vu_s(&s.s, " = "); wu_sql_val(q, &o, tab, c ? c : "", (int64_t)v, &s); free(c); x = wj_next(&q->d, v); } }
        for (uint32_t c = 0; c < key.n; c++) { vu_s(&s.s, c ? " AND " : " WHERE "); wu_name(&s.s, key.c[c]); vu_s(&s.s, " = "); wu_sql_val(q, &o, tab, key.c[c], ov_get(&q->d, r[k].key, key.c[c]), &s); }
        rc = wu_sql_run(q, &o, &s, 1); if (!(k % 64)) { wu_tell((void *)(uintptr_t)q, k, n); if (!rc) rc = wu_left(q); }
    }
    if (!rc && !o.plain && na) rc = wu_insert(q, &o, table, tab, add, na);
    if (!rc && !o.plain) rc = vdb_commit(o.d, WU_ERR(q));
    if (!rc) { vu_s(out, "{"); wu_n(out, "rows", n); vu_s(out, "}"); }
    vnames_free(&key); wu_data_end(&o); free(table); free(r); free(add); return rc;
}

/* ---- columns. A plain file is changed in a copy that takes its place when all is done */
typedef struct { VuStage g; char etag[80], *at; } WuCopy;
static int wu_copy_open(const WuAsk *q, const WuData *o, const char *table, WuCopy *c) {
    memset(c, 0, sizeof *c); uint8_t sha[32]; int rc = vu_etag(o->path, 0, c->etag, WU_ERR(q)); if (!rc) rc = vu_stage_open(o->path, &c->g, WU_ERR(q)); if (rc) return rc;
    (void)v9_unlink(c->g.tmp); if ((rc = ns_copy_out(o->path, c->g.tmp, sha, WU_ERR(q)))) { vu_stage_abort(&c->g); return rc; }
    c->at = wu_plain_at(o, c->g.tmp, table); return VU_OK;
}
static int wu_copy_end(const WuAsk *q, WuCopy *c, int rc) {
    char *t = vu_dup(c->g.tmp, strlen(c->g.tmp)); if (rc) vu_stage_abort(&c->g); else rc = vu_stage_commit(&c->g, VU_REPLACE, c->etag, WU_ERR(q));
    tmp_beside(t); free(t); free(c->at); return rc;
}
static void wu_now(W5Write *w) { w5_write_defaults(w); w->purge = W5_PURGE_NOW; }      /* a copy has no time to wait */
/* the column `in` into the table at `at`: behind `after` (NULL: at the end), or in the place of the column of its name (swap). What comes behind it is written again */
static int wu_column_in(const WuAsk *q, const char *at, const W5In *in, const char *after, int swap) {
    W5Write w; wu_now(&w); W5Many *s = w5set_open(at, 2, WU_ERR(q)); if (!s) return vu_classify(0, q->err);
    const uint32_t nc = w5set_ncols(s); char *name = vu_dup((const char *)in->name, in->name_len); const int64_t was = w5set_find_name(s, in->name, in->name_len), a = after ? w5set_find_name(s, (const uint8_t *)after, (uint32_t)strlen(after)) : -1; uint32_t p = swap ? (uint32_t)was + 1 : a >= 0 ? (uint32_t)a + 1 : nc; int rc = VU_OK;
    if (swap ? was < 0 : was >= 0) rc = swap ? vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no column '%s'", name) : vu_fail(WU_ERR(q), VU_E_EXISTS, "there is a column '%s' already", name);
    InList l; memset(&l, 0, sizeof l); const uint32_t m = nc - p; uint32_t *c = (uint32_t *)edit_xmalloc((m + 1ull) * 4); const char **n = (const char **)edit_xcalloc((m + 1ull) * sizeof *n); for (uint32_t k = 0; k < m; k++) c[k] = p + k;
    if (!rc && m) rc = vvd_input(s, c, m, NULL, 0, w5set_rows(s), &l, WU_ERR(q));
    w5set_close(s); const char *one = name;
    if (!rc && swap && nc == 1) {                                     /* a table keeps at least one column */
        W5In x = *in; x.name = (const uint8_t *)"new values"; x.name_len = 10; if (w5_append_columns(at, &x, 1, &w, NULL, WU_ERR(q)) || w5_drop_columns(at, &one, 1, &w, WU_ERR(q)) || w5_rename_column(at, "new values", name, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA);
    } else if (!rc) {
        if ((swap && w5_drop_columns(at, &one, 1, &w, WU_ERR(q))) || w5_append_columns(at, in, 1, &w, NULL, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA);
        for (uint32_t k = 0; k < m; k++) n[k] = vu_dup((const char *)l.c[k].name, l.c[k].name_len);
        if (!rc && m && (w5_drop_columns(at, n, m, &w, WU_ERR(q)) || w5_append_columns(at, l.c, m, &w, NULL, WU_ERR(q)))) rc = vpt_w5(q->err, VU_E_DATA);
        for (uint32_t k = 0; k < m; k++) free((char *)(uintptr_t)n[k]);
    }
    in_free(&l); free(n); free(c); free(name); return rc;
}
/* the summaries, sheets and pages follow a new name of the data */
static int wu_follow(const WuAsk *q, const char *path, const char *table, const char *column, const char *to) {
    WuData o; WJBuf b = {NULL, 0, 0}, w = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l = -1; int rc = wu_data_at(q, path, 0, &o); if (rc) return rc;
    if (!(rc = wu_table(q, &o, column ? table : to)) && !(rc = vcol_dataset_at(o.d, 2, "{\"do\":\"list\"}", &b, WU_ERR(q))) && (l = wj_parse(&d, b.p, b.n)) >= 0) {
        const int64_t a = ov_get(&d, l, "objects"), other = ov_get(&d, l, "other_file"); if (a >= 0 && d.node[a].n && other < 0) { vu_s(&w, "{\"do\":\"rename\""); wu_i(&w, "revision", vj_int(&d, l, "revision", 0)); wu_q(&w, "table", table); if (column) wu_q(&w, "column", column); wu_q(&w, "to", to); vu_s(&w, "}"); wjb_put(&w, "", 1); b.n = 0; rc = vcol_dataset_at(o.d, 0, (const char *)w.p, &b, WU_ERR(q)); }
    }
    wj_free(&d); free(b.p); free(w.p); wu_data_end(&o); return rc;
}
static int wu_column(const WuAsk *q, WJBuf *out) {
    WuData o; char *table = NULL, *what = wu_text(q, "what"), *col = wu_text(q, "column"), *to = wu_text(q, "to"), *type = wu_text(q, "type"), *after = wu_text(q, "after"), *path = NULL; const int add = what && !strcmp(what, "add"), drop = what && !strcmp(what, "drop"), ren = what && !strcmp(what, "rename"), turn = what && !strcmp(what, "type"); VuField f;
    int rc = !add && !drop && !ren && !turn ? vu_fail(WU_ERR(q), VU_E_ARG, "what? add, drop, rename or type") : !col || !*col || (ren && (!to || !*to)) ? vu_fail(WU_ERR(q), VU_E_ARG, "which column?") : (add || turn) && (!wu_sql_type(type) || wu_field(type, col, &f)) ? vu_fail(WU_ERR(q), VU_E_ARG, "which type?") : VU_OK;
    if (rc || (rc = wu_open(q, 1, &o, &table))) goto out;
    path = vu_dup(o.path, strlen(o.path));
    if (!o.plain) {
        if (add) { WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, "ALTER TABLE "); wu_name(&s.s, table); vu_s(&s.s, " ADD COLUMN "); wu_name(&s.s, col); vu_s(&s.s, " "); vu_s(&s.s, wu_sql_type(type)); rc = wu_sql_run(q, &o, &s, -1); }
        else if (drop) rc = wu_say(q, &o, "ALTER TABLE ", table, " DROP COLUMN ", col, NULL);
        else if (turn) { WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, "ALTER TABLE "); wu_name(&s.s, table); vu_s(&s.s, " ALTER COLUMN "); wu_name(&s.s, col); vu_s(&s.s, " TYPE "); vu_s(&s.s, wu_sql_type(type)); rc = wu_sql_run(q, &o, &s, -1); }
        else rc = vdb_rename_column(o.d, table, col, to, WU_ERR(q));
    } else {
        WuCopy c; rc = wu_copy_open(q, &o, table, &c); const uint64_t rows = (uint64_t)vj_int(&o.j, wu_listed(&o, table), "rows", 0); VuSchema one = {&f, 1};
        if (!rc) {
            const char *name = col; W5Write w; wu_now(&w); VuBatch b; memset(&b, 0, sizeof b);
            if (drop) rc = w5_drop_columns(c.at, &name, 1, &w, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK;
            else if (ren) rc = w5_rename_column(c.at, col, to, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK;
            else if (add) { WuCol x; memset(&x, 0, sizeof x); x.name = vu_dup(col, strlen(col)); for (uint64_t k = 0; k < rows; k++) wu_col_put(&x, NULL, 0, 0); if (!(rc = wu_fit(q, &x, 1, &one, &b))) { rc = wu_column_in(q, c.at, b.in, after, 0); vu_batch_free(&b); } wu_col_end(&x); }
            else {
                InList l; memset(&l, 0, sizeof l); W5Many *s = w5set_open(c.at, 2, WU_ERR(q)); const int64_t i = s ? w5set_find_name(s, (const uint8_t *)col, (uint32_t)strlen(col)) : -1; const uint32_t k = (uint32_t)i;
                rc = !s ? vu_classify(0, q->err) : i < 0 ? vu_fail(WU_ERR(q), VU_E_NOTFOUND, "there is no column '%s'", col) : vvd_input(s, &k, 1, NULL, 0, w5set_rows(s), &l, WU_ERR(q)); if (s) w5set_close(s);
                if (!rc) { b.in = (W5In *)kalloc(&b.keep, sizeof *b.in); *b.in = l.c[0]; b.n = 1; b.rows = l.c[0].rows; if (!(rc = vu_coerce(&b, &one, 1, VU_BAD_FAIL, NULL, NULL, WU_ERR(q)))) rc = wu_column_in(q, c.at, b.in, NULL, 1); vu_batch_free(&b); }
                in_free(&l);
            }
            rc = wu_copy_end(q, &c, rc);
        }
    }
    wu_data_end(&o); if (!rc && ren) rc = wu_follow(q, path, table, col, to);
    if (!rc) vu_s(out, "{\"done\":1}");
out:
    free(path); free(table); free(what); free(col); free(to); free(type); free(after); return rc;
}
/* ---- a formula as a column of the table. kept, live: the database works it out; values: once, now */
static int wu_calc(const WuAsk *q, WJBuf *out) {
    WuData o; char *table = NULL, *name = wu_text(q, "name"), *formula = wu_text(q, "formula"), *way = wu_text(q, "way"), *type = NULL, *sql = NULL; const int dry = wu_yes(q, "dry"), kept = way && !strcmp(way, "kept"), live = way && !strcmp(way, "live"), once = way && !strcmp(way, "values"); WJBuf w = {NULL, 0, 0}, say = {NULL, 0, 0}; WJDoc d; int64_t x = -1; wj_init(&d);
    int rc = !name || !*name || !formula ? vu_fail(WU_ERR(q), VU_E_ARG, "which formula, and what is it called?") : !kept && !live && !once ? vu_fail(WU_ERR(q), VU_E_ARG, "way is kept, live or values") : VU_OK;
    if (rc || (rc = wu_open(q, !dry, &o, &table))) goto out;
    vu_s(&w, "{\"do\":\"check\""); wu_q(&w, "table", table); wu_q(&w, "formula", formula); rc = wu_engine(q, &o, &w, &d, NULL, &x);
    if (!rc) {
        const int64_t ok = ov_get(&d, x, "ok"); type = vj_dup(&d, ov_get(&d, x, "type")); sql = vj_dup(&d, ov_get(&d, x, "sql")); char *no = vj_dup(&d, ov_get(&d, x, "error"));
        if (ok < 0 || d.node[ok].t != WJ_TRUE || !sql) rc = vu_fail(WU_ERR(q), VU_E_ARG, "%s", no ? no : "this formula cannot be worked out"); else if (!wu_sql_type(type)) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "a list or an object cannot be a column of a table");
        free(no);
    }
    if (!rc && !once && o.plain) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "only a database keeps a formula up to date: make one of this file first, or take the values only");
    if (!rc && !once) {                                               /* the names of the table stand in front of the columns, and a rule of a table has none */
        vu_s(&say, "ALTER TABLE "); wu_name(&say, table); vu_s(&say, " ADD COLUMN "); wu_name(&say, name); vu_s(&say, " "); vu_s(&say, wu_sql_type(type)); vu_s(&say, " GENERATED ALWAYS AS ("); int bad = 0;
        for (const char *p = sql; *p;) {
            if (*p == '\'' || *p == '"') { const char c = *p, *e = p + 1; while (*e && (*e != c || e[1] == c)) e += *e == c ? 2 : 1; if (*e) e++; wjb_put(&say, p, (uint64_t)(e - p)); p = e; continue; }
            if (isalpha((unsigned char)*p) || *p == '_') { const char *e = p; while (isalnum((unsigned char)*e) || *e == '_') e++; const size_t n = (size_t)(e - p); if ((*p == 'b' || *p == 'c') && *e == '.' && n > 1 && isdigit((unsigned char)p[1])) { bad |= n != 2 || p[1] != '1' || *p != 'b'; p = e + 1; continue; } bad |= (n == 6 && !memcmp(p, "SELECT", 6)) || (n == 4 && !memcmp(p, "OVER", 4)); wjb_put(&say, p, n); p = e; continue; }
            wjb_put(&say, p++, 1);
        }
        vu_s(&say, kept ? ") STORED" : ") VIRTUAL"); if (bad) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "it looks at other rows or tables, and a column that follows its row cannot: take it as a step of a sheet, or the values only");
        wjb_put(&say, "", 1); if (!rc && !dry) { WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, (const char *)say.p); rc = wu_sql_run(q, &o, &s, -1); }
    } else if (!rc) {
        WJDoc e; int64_t y = -1; w.n = 0; vu_s(&w, "{\"do\":\"sql\""); wu_q(&w, "table", table); vu_s(&w, ",\"steps\":[{\"do\":\"formula\""); wu_q(&w, "name", name); wu_q(&w, "formula", formula); vu_s(&w, "}]"); rc = wu_engine(q, &o, &w, &e, "sql", &y);
        char *all = rc ? NULL : vj_dup(&e, y); if (all) { vu_s(&say, "SELECT "); wu_name(&say, name); vu_s(&say, " FROM ("); vu_s(&say, all); vu_s(&say, ") AS t"); wjb_put(&say, "", 1); } wj_free(&e);
        VuField f; WuCol c; memset(&c, 0, sizeof c); c.name = vu_dup(name, strlen(name)); if (!rc && wu_field(type, name, &f)) rc = VU_E_ARG;
        const uint64_t rows = (uint64_t)vj_int(&o.j, wu_listed(&o, table), "rows", 0); VdbResult *r = NULL;
        if (!rc && !dry) {
            if (!o.plain) rc = vj_int(&o.j, wu_listed(&o, table), "partitions", 0) > 0 ? vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "its rows lie in parts: this is done with a command, UPDATE") : vdb_begin(o.d, 1, WU_ERR(q));
            vdb_limits(o.d, WAP_MEM, q->stop); if (!rc) rc = vdb_query(o.d, (const char *)say.p, NULL, 0, &r, WU_ERR(q));
            if (!rc && vdb_result_rows(r) != rows) rc = vu_fail(WU_ERR(q), VU_E_CONFLICT, "somebody changed the table meanwhile: try again");
            for (uint64_t k = 0; k < rows && !rc; k++) {
                const VdbCell *v = vdb_result_cell(r, k, 0); char t[40]; if (!v) { rc = vu_fail(WU_ERR(q), VU_E_LIMIT, "too much at once"); break; }
                if (v->type == VDB_T_NULL) wu_col_put(&c, NULL, 0, 0); else if (v->type == VDB_T_BOOL) wu_col_put(&c, v->i ? "true" : "false", v->i ? 4 : 5, 1); else if (v->type == VDB_T_FLOAT) { snprintf(t, sizeof t, "%.17g", v->f); wu_col_put(&c, t, strlen(t), isfinite(v->f)); } else wu_col_put(&c, v->p, v->n, 1);
            }
            VuSchema one = {&f, 1}; VuBatch b; memset(&b, 0, sizeof b);
            if (!rc && !o.plain) { WuSql s; memset(&s, 0, sizeof s); vu_s(&s.s, "ALTER TABLE "); wu_name(&s.s, table); vu_s(&s.s, " ADD COLUMN "); wu_name(&s.s, name); vu_s(&s.s, " "); vu_s(&s.s, wu_sql_type(type)); rc = wu_sql_run(q, &o, &s, -1); }
            VuSchema now; memset(&now, 0, sizeof now); if (!rc && !o.plain) rc = wu_schema(q, &o, NULL, table, &now);
            if (!rc && rows && !(rc = wu_fit(q, &c, 1, o.plain ? &one : &now, &b))) {
                if (o.plain) { WuCopy z; if (!(rc = wu_copy_open(q, &o, table, &z))) rc = wu_copy_end(q, &z, wu_column_in(q, z.at, b.in, NULL, 0)); }
                else { uint64_t *no = (uint64_t *)edit_xmalloc((size_t)(rows + 1) * 8); for (uint64_t k = 0; k < rows; k++) no[k] = k; W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_UPDATE; op.rows = no; op.nrows = rows; op.in = b.in; op.ncols = 1; rc = vdb_change(o.d, table, &op, 1, WU_ERR(q)); free(no); }
                vu_batch_free(&b);
            }
            vu_schema_free(&now); if (!rc && !o.plain) rc = vdb_commit(o.d, WU_ERR(q));
        }
        vdb_result_free(r); wu_col_end(&c); free(all);
    }
    if (!rc) { vu_s(out, "{"); wu_q(out, "sql", say.p ? (const char *)say.p : ""); vu_s(out, "}"); }
    wu_data_end(&o);
out:
    wj_free(&d); free(w.p); free(say.p); free(type); free(sql); free(table); free(name); free(formula); free(way); return rc;
}

static int wu_flows(WuAsk *q, WJBuf *out);                            /* flow.c */
static int wu_doubts(WuAsk *q, WJBuf *out);                           /* doubt.c */
static int wu_pages(WuAsk *q, WJBuf *out) {
    int rc; WuData o;
    if (wu_is(q, "is")) { char *path = NULL; int closed; if (!(rc = wu_own(q, RG_SELECT, WU_THERE, &path))) { const int k = wu_kind(path, &closed); vu_s(out, k == WU_DATASET || k == WU_DATABASE ? "true" : "false"); } free(path); return rc; }
    if (wu_is(q, "facts")) { if (!(rc = wu_data(q, 0, &o))) { rc = wu_facts(q, &o, out); wu_data_end(&o); } return rc; }
    if (wu_is(q, "rows")) {
        char *table = NULL; if ((rc = wu_open(q, 0, &o, &table))) { free(table); return rc; }
        WJBuf w = {NULL, 0, 0}; WJDoc d; int64_t l = -1; const int64_t n = wu_int(q, "count", 200), at = wu_int(q, "start", 0); vu_s(&w, "{\"do\":\"run\""); wu_q(&w, "table", table); wu_n(&w, "start", at > 0 ? (uint64_t)at : 0); wu_n(&w, "count", n > 0 && n <= 10000 ? (uint64_t)n : 200);
        if (!(rc = wu_engine(q, &o, &w, &d, "rows", &l))) { vu_s(out, "{\"rows\":"); wj_dump(&d, (uint64_t)l, 0, out); vu_s(out, "}"); }
        wj_free(&d); free(w.p); free(table); wu_data_end(&o); return rc;
    }
    if (wu_in(" list get uses run save drop rename ", q->what)) {
        const int change = wu_in(" save drop rename ", q->what); char *path = NULL; if ((rc = wu_own(q, change ? WU_CHANGE : RG_SELECT, WU_THERE, &path))) return rc;
        WJBuf w = {NULL, 0, 0}; if (!(rc = wu_data_at(q, path, 0, &o))) { if (!(rc = wu_words(q, &w, " inside database ", " path "))) { vu_s(&w, "}"); wjb_put(&w, "", 1); rc = vcol_dataset_at(o.d, change ? 0 : 2, (const char *)w.p, out, WU_ERR(q)); } wu_data_end(&o); }
        free(w.p); free(path); return rc;
    }
    if (wu_is(q, "change")) return wu_change(q, out);
    if (wu_is(q, "column")) return wu_column(q, out);
    if (wu_is(q, "calc")) return wu_calc(q, out);
    if (wu_is(q, "database")) { char *path = NULL; if (!(rc = wu_own(q, RG_ALL, WU_THERE, &path)) && !(rc = vdb_is(path) == 1 ? VU_OK : vdb_init(path, NULL, WU_ERR(q)))) vu_s(out, "{\"done\":1}"); free(path); return rc; }
    if (wu_in(" check_table mend foreign adopt disown part ", q->what)) return wu_doubts(q, out);
    return wu_flows(q, out);
}
static int wu_blocks(WuAsk *q, WJBuf *out) {
    WJBuf w = {NULL, 0, 0}; WuData o; char *table = NULL; int rc;
    if (wu_is(q, "catalog")) return vcol_blocks_at(NULL, 1, "{\"do\":\"catalog\"}", 16, out, WU_ERR(q));
    if (wu_is(q, "excel")) return vu_fail(WU_ERR(q), VU_E_PERM, "a file is made with `out`");
    if (!(rc = wu_has(q, "table") ? wu_open(q, 0, &o, &table) : wu_data(q, 0, &o))) { if ((wu_has(q, "table") || !(rc = wu_table(q, &o, NULL))) && !(rc = wu_words(q, &w, " inside database ", " path "))) { vu_s(&w, "}"); rc = vcol_blocks_at(o.d, 1, (const char *)w.p, w.n, out, WU_ERR(q)); } wu_data_end(&o); }
    free(w.p); free(table); return rc;
}
