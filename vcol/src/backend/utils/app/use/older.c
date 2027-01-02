/* older.c: part of use.c. Versions: utils/versioning beside the file, and the older states inside it. porting/tools/version does what the engine can; here is what a page needs beside that */
typedef struct { VvdChain c; int open; W5Many *s; int64_t t; } WuTab;  /* one table of a version, or as it is now */
static void wu_tab_end(WuTab *o) { if (o->s) w5set_close(o->s); if (o->open) vvd_chain_free(&o->c); memset(o, 0, sizeof *o); }
/* version 0: now. s NULL with VU_OK: it has no rows. none: it need not be there, then t is -1 */
static int wu_tab(const WuAsk *q, Vvr *v, const char *path, uint64_t version, const char *db, const char *table, int none, WuTab *o) {
    memset(o, 0, sizeof *o); int rc = version ? vvr_chain(v, version, &o->c, WU_ERR(q)) : vvd_chain_open(&path, 1, NULL, &o->c, WU_ERR(q)); if (rc) return rc;
    o->open = 1; o->t = vvr_table_of(vvd_top(&o->c), o->c.kind, db, table, WU_ERR(q));
    if (o->t < 0) rc = none ? VU_OK : VU_E_NOTFOUND; else rc = vvd_open_table(&o->c, (uint32_t)o->t, NULL, &o->s, NULL, WU_ERR(q));
    if (rc) wu_tab_end(o);
    return rc;
}
static int wu_version_of(const WuAsk *q, Vvr *v, const char *key, uint64_t *version) {      /* a number or a name; it is not there: the newest of the open branch */
    const int64_t x = ov_get(&q->d, q->x, key); char t[24], *s = x >= 0 && q->d.node[x].t == WJ_STR ? vj_dup(&q->d, x) : NULL; if (x >= 0 && q->d.node[x].t == WJ_INT) snprintf(t, sizeof t, "%lld", (long long)q->d.node[x].v.i); else *t = 0;
    const int rc = vvr_find(v, s ? s : t, version, WU_ERR(q)); free(s); return rc;
}

/* ---- what is there */
static int wu_closed(const char *path) { int closed = 0; (void)wu_kind(path, &closed); return closed; }
static int wu_sort_then(Vvr *v) {                                           /* what kind of file this is, when it cannot be asked itself: its newest whole version says it */
    uint64_t n; const VvlVersion *x = vvl_versions(v->p, &n); int is = 0;
    while (n-- && !is) if (!(x[n].flags & VVL_V_REMOVED) && x[n].flags & VVL_V_COMPLETE) { char *p = NULL, e[300]; if (!vvr_file(v, x[n].file, &p, e, sizeof e)) is = wu_kind(p, NULL); free(p); }
    return is ? is : v->kind == VVR_DATABASE ? WU_DATABASE : WU_DATASET;
}
static int wu_brief(const WuAsk *q, const char *path, WJBuf *out) {
    V9Stat st; Vvr *v = NULL; const int kind = wu_kind(path, NULL), closed = wu_closed(path), any = vvr_any(path) || vvr_kept(path), broken = !kind && !closed && !any && vvr_is(path); char *store = NULL; if (!kind && !any && !broken) return vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "this is no file with data that can be read here");
    const int gone = v9_stat(path, &st) != 0; if (gone) { if (!any && !broken) return vu_fail(WU_ERR(q), VU_E_IO, "the file cannot be read"); st.st_size = 0; }
    uint64_t n = 0, changes = 0, bytes = (uint64_t)st.st_size; int64_t when = 0; char *note = NULL; int rc = VU_OK, changed = 0, sort = kind;
    if (vvr_is(path)) {
        WJBuf s = {NULL, 0, 0}; WJDoc d; wj_init(&d); if ((rc = vvr_open(path, &v, WU_ERR(q)))) return rc;
        uint64_t nv; const VvlVersion *x = vvl_versions(v->p, &nv), *last = NULL; for (uint64_t k = 0; k < nv; k++) if (!(x[k].flags & VVL_V_REMOVED)) { n++; last = &x[k]; bytes += vvl_files(v->p, NULL)[x[k].file].size; }
        if (v->kind == VVR_FILE && (store = vvf_store_path(v)) && !v9_stat(store, &st)) bytes = (uint64_t)st.st_size;      /* what they take up, without the file itself: equal stretches stand in it once */
        free(store);
        if (last) { when = last->time; note = vu_dup(vvl_text(v->p, last->note_off), last->note_len); }
        if (broken) { sort = wu_sort_then(v); changes = !gone; } else if (!gone && !(rc = vvr_status(v, NULL, &s, &changed, WU_ERR(q))) && changed) {
            static const char *const of[] = {"rows_in", "rows_out", "cells", "columns_in", "columns_out"}; const int64_t r = wj_parse(&d, s.p, s.n), l = r < 0 ? -1 : ov_get(&d, r, "tables");
            if (l >= 0 && d.node[l].t == WJ_ARR) { uint64_t at = (uint64_t)l + 1; for (uint32_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) for (int c = 0; c < 5; c++) { const int64_t m = vj_int(&d, (int64_t)at, of[c], 0); if (m > 0) changes += (uint64_t)m; } }
            if (!changes) changes = 1;                                /* a name, a rule, or a merge that waits */
        }
        wj_free(&d); free(s.p); vvr_close(v);
    }
    if (!rc) { vu_s(out, "{"); wu_q(out, "sort", any ? "file" : wu_word(sort)); wu_n(out, "versions", n); if (any) { char *at = vvr_cat(v9_base(path), VVF_END, ""); wu_q(out, "where", at); free(at); } if (gone) wu_b(out, "gone", 1); else if (broken) wu_b(out, "damaged", 1); wu_q(out, "note", note ? note : ""); wu_i(out, "time", when); wu_n(out, "changes", changes); wu_n(out, "bytes", bytes); vu_s(out, "}"); }
    free(note); return rc;
}
static int wu_lost(const char *path, WJBuf *out) {                    /* versions whose list has gone; of a file that had another name: that name */
    uint32_t n = 0; char e[200];
    if (vvr_any(path) || vvr_kept(path)) {
        char *was = NULL; if (!vvr_is(path)) { Vvr v; vvf_names(&v, path); if (!(n = (uint32_t)vvf_lost_list(&v))) was = vvf_was(path); vvf_names_end(&v); }
        vu_f(out, "{\"lost\":%u", n); if (was) wu_q(out, "was", was); vu_s(out, "}"); free(was); return VU_OK;
    }
    if (!vvr_is(path) && wap_ends(path, ".vcol")) { char *a = vu_dup(path, strlen(path) - 5), *dir = vu_join(a, ".versions"); VuFile *l = NULL; if (!vu_list(dir, "*.vcol", &l, &n, e, sizeof e)) vu_files_free(l, n); else n = 0; free(a); free(dir); }
    vu_f(out, "{\"lost\":%u}", n); return VU_OK;
}
static int wu_all(const WuAsk *q, Vvr *v, WJBuf *out) {               /* of all branches, the newest first */
    uint64_t n; const VvlVersion *x = vvl_versions(v->p, &n); uint64_t *no = (uint64_t *)edit_xmalloc((size_t)(n + 1) * 8), m = 0; int rc = VU_OK;
    for (uint64_t k = n; k--;) if (!(x[k].flags & VVL_V_REMOVED)) no[m++] = x[k].number;
    vu_s(out, "["); for (uint64_t k = 0; k < m && !rc; k++) { if (k) vu_s(out, ","); if (!(rc = vvr_show(v, no[k], out, WU_ERR(q)))) rc = wu_left(q); }
    vu_s(out, "]"); free(no); return rc;
}

/* ---- older states inside the file itself */
typedef struct { uint64_t version, values, rows; int64_t time; uint32_t t; } WuInside;
static int wu_inside_cmp(const void *a, const void *b) { const WuInside *x = (const WuInside *)a, *y = (const WuInside *)b; return x->time != y->time ? x->time < y->time ? 1 : -1 : x->version < y->version ? 1 : -1; }
static char *wu_at(const char *path, const char *db, const char *table) {      /* a table of a database file as a name; a plain file: itself */
    if (wu_kind(path, NULL) != WU_DATABASE || !table || !*table) return vu_dup(path, strlen(path));
    char *s = (char *)edit_xmalloc(strlen(path) + strlen(table) + (db ? strlen(db) : 0) + 3); sprintf(s, "%s\x1f%s\x1f%s", path, db ? db : "", table); return s;
}
static int wu_states(const WuAsk *q, const char *path, WJBuf *out) {
    VvdChain c; int rc = vvd_chain_open(&path, 1, NULL, &c, WU_ERR(q)); if (rc) return rc;
    const VvdState *s = vvd_top(&c); WuInside *a = NULL; size_t n = 0;
    for (uint32_t t = 0; t < s->n && !rc; t++) {
        char *at = wu_at(path, s->t[t].db, s->t[t].name); W5VersionInfo *i = NULL; uint32_t m = 0;
        if (w5_versions(at, &i, &m, WU_ERR(q))) rc = vpt_w5(q->err, VU_E_DATA);
        else {
            for (uint32_t k = 0; k < m; k++) { if (!(n & 63)) a = (WuInside *)conv_xrealloc(a, (n + 64) * sizeof *a); const int gone = i[k].what && strstr(i[k].what, "delete") != NULL; a[n++] = (WuInside){i[k].version, gone ? 0 : i[k].rows, gone ? i[k].rows : 0, i[k].time, t}; }
            w5_versions_free(i, m);
        }
        free(at); if (!rc) rc = wu_left(q);
    }
    if (n) qsort(a, n, sizeof *a, wu_inside_cmp);
    vu_s(out, "["); for (size_t k = 0; k < n && !rc; k++) { vu_s(out, k ? ",{" : "{"); wu_q(out, "table", s->t[a[k].t].name); wu_q(out, "database", s->t[a[k].t].db); wu_n(out, "version", a[k].version); wu_i(out, "time", a[k].time); wu_n(out, "values", a[k].values); wu_n(out, "rows", a[k].rows); vu_s(out, "}"); }
    vu_s(out, "]"); free(a); vvd_chain_free(&c); return rc;
}
static int wu_inside_back(const WuAsk *q, const char *path) {
    const int64_t version = wu_int(q, "version", 0), days = wu_int(q, "keep_days", 0); if (version < 1 || days < 0 || days > 36500) return vu_fail(WU_ERR(q), VU_E_ARG, "which state, and for how many days?");
    char *table = wu_text(q, "table"), *db = wu_text(q, "database"), *at = wu_at(path, db, table); W5Write *w = w5_change_options(days > 0, NULL, NULL, 0, NULL); int rc;
    if (!w) rc = vu_fail(WU_ERR(q), VU_E_OTHER, "no memory"); else { if (days) w5_change_days(w, (uint32_t)days); rc = w5_restore(at, (uint64_t)version, NULL, w, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK; }
    free(w); free(at); free(table); free(db); return rc;
}

/* ---- tables of a version */
static int wu_rows(const WuAsk *q, const WuTab *t, WJBuf *out) {      /* rows: these; else count of them from start */
    enum { MOST = 10000 }; const int64_t l = ov_get(&q->d, q->x, "rows"); int64_t start = wu_int(q, "start", 0), count = wu_int(q, "count", 100); uint64_t *no = NULL, n = 0; int rc = VU_OK;
    const uint64_t all = t->s ? w5set_rows(t->s) : 0; const uint32_t nc = t->s ? w5set_ncols(t->s) : 0;
    if (start < 0 || count < 0 || (l >= 0 && q->d.node[l].t != WJ_ARR)) return vu_fail(WU_ERR(q), VU_E_ARG, "which rows?");
    if (l >= 0 && q->d.node[l].n > MOST) return vu_fail(WU_ERR(q), VU_E_LIMIT, "at most %d rows at once", MOST);
    if (count > MOST) count = MOST;
    if (l >= 0) {
        no = (uint64_t *)edit_xmalloc(((size_t)q->d.node[l].n + 1) * 8); uint64_t at = (uint64_t)l + 1;
        for (uint32_t k = 0; k < q->d.node[l].n && !rc; k++, at = wj_next(&q->d, at)) { const WJNode *x = &q->d.node[at]; if (x->t != WJ_INT || x->v.i < 0 || (uint64_t)x->v.i >= all) rc = vu_fail(WU_ERR(q), VU_E_NOTFOUND, "the table has no such row"); else no[n++] = (uint64_t)x->v.i; }
    } else { n = (uint64_t)start < all ? all - (uint64_t)start : 0; if (n > (uint64_t)count) n = (uint64_t)count; no = (uint64_t *)edit_xmalloc((size_t)(n + 1) * 8); for (uint64_t k = 0; k < n; k++) no[k] = (uint64_t)start + k; }
    uint32_t *cols = (uint32_t *)edit_xmalloc((nc + 1ull) * sizeof *cols); InList in; memset(&in, 0, sizeof in);
    for (uint32_t c = 0; c < nc; c++) cols[c] = c;
    if (!rc && n && nc) rc = vvd_input(t->s, cols, nc, no, 0, n, &in, WU_ERR(q));
    if (!rc) {
        vu_s(out, "{\"columns\":["); for (uint32_t c = 0; c < nc; c++) { uint32_t m; const uint8_t *s = w5set_col_name(t->s, c, &m); if (c) vu_s(out, ","); wj_quote(s, m, 1, out); }
        vu_s(out, "],\"rows\":["); for (uint64_t k = 0; k < n; k++) { vu_s(out, k ? ",[" : "["); for (uint32_t c = 0; c < nc; c++) { if (c) vu_s(out, ","); if (vu_cell_json(&in.c[c], k, out)) vu_s(out, "\"(a value that is not text)\""); } vu_s(out, "]"); }
        vu_s(out, "]}");
    }
    in_free(&in); free(cols); free(no); return rc;
}
static int wu_cells(const WuAsk *q, Vvr *v, const char *path, const char *db, const char *table, WJBuf *out) {      /* how many values of each column are others */
    uint64_t a, b = 0; WuTab x, y; int rc = wu_version_of(q, v, "from", &a); if (rc || (!wu_has(q, "work") && (rc = wu_version_of(q, v, "to", &b)))) return rc;
    if ((rc = wu_tab(q, v, path, b, db, table, 1, &y))) return rc;
    memset(&x, 0, sizeof x); x.t = -1; if (y.t >= 0 && !(rc = vvr_chain(v, a, &x.c, WU_ERR(q)))) { x.open = 1; x.t = vvd_was(vvd_top(&x.c), &vvd_top(&y.c)->t[y.t]); if (x.t >= 0) rc = vvd_open_table(&x.c, (uint32_t)x.t, NULL, &x.s, NULL, WU_ERR(q)); }
    vu_s(out, "{");
    if (!rc && x.s && y.s) {
        VvdDelta d; memset(&d, 0, sizeof d); char *key = vvd_key_of(&vvd_top(&y.c)->t[y.t]);
        if (!(rc = vvd_delta(x.s, y.s, NULL, NULL, key, &d, WU_ERR(q)))) for (uint32_t c = 0, put = 0; c < d.ncol; c++) if (d.col[c].n) { uint32_t m; const uint8_t *s = w5set_col_name(y.s, c, &m); if (put++) vu_s(out, ","); wj_quote(s, m, 1, out); vu_f(out, ":%llu", VU_U(d.col[c].n)); }
        vvd_delta_free(&d); free(key);
    }
    vu_s(out, "}"); wu_tab_end(&x); wu_tab_end(&y); return rc;
}
/* the engine of the sheets over a version. It looks for a table in the database in use, so that has to be the right one */
static int wu_over(const WuAsk *q, const char *file, const char *db, const WJBuf *ask, WJBuf *r) {
    Vdb *d = NULL; VdbOpt o; char e[300]; memset(&o, 0, sizeof o); o.read_only = 1; int rc = vdb_open(file, &o, &d, WU_ERR(q)); if (rc) return rc;
    if (!(rc = wap_whose(q->a, d, NULL, 0, WU_ERR(q))) && !(db && *db && vdb_is(file) == 1 && (rc = vdb_use(d, db, WU_ERR(q))))) { vdb_limits(d, 0, q->stop); rc = vcol_blocks_at(d, 1, (const char *)ask->p, ask->n, r, WU_ERR(q)); }
    vdb_close(d, e, sizeof e); return rc;
}
/* steps: a list. free(j) */
static int wu_steps(const WuAsk *q, const char *file, const char *db, const char *table, const WJBuf *steps, WJDoc *d, int64_t *rows) {
    WJBuf w = {NULL, 0, 0}, r = {NULL, 0, 0}; vu_s(&w, "{\"do\":\"run\",\"count\":100000"); if (wu_kind(file, NULL) == WU_DATABASE && table && *table) wu_q(&w, "table", table);
    vu_s(&w, ",\"steps\":"); wjb_put(&w, steps->p, steps->n); vu_s(&w, "}"); int rc = wu_over(q, file, db, &w, &r);
    if (!rc) { const int64_t x = wj_parse(d, r.p, r.n); if (x < 0 || (*rows = ov_get(d, x, "rows")) < 0) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the engine said something else"); }
    free(w.p); free(r.p); return rc;
}
static int wu_groups(const WuAsk *q, const char *file, const char *db, const char *table, WJBuf *out) {
    char *by = wu_text(q, "by"), *sum = wu_text(q, "sum"); WJBuf s = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t l = -1; int rc = by && sum ? VU_OK : vu_fail(WU_ERR(q), VU_E_ARG, "by which column, and the sum of which?");
    if (!rc) { vu_s(&s, "[{\"do\":\"group\",\"by\":["); wj_quote((const uint8_t *)by, strlen(by), 0, &s); vu_s(&s, "],\"values\":[{\"do\":\"sum\""); wu_q(&s, "column", sum); wu_q(&s, "name", "sum of it"); vu_s(&s, "}]}]"); rc = wu_steps(q, file, db, table, &s, &d, &l); }
    vu_s(out, "["); if (!rc) { uint64_t at = (uint64_t)l + 1; for (uint32_t k = 0; k < d.node[l].n; k++, at = wj_next(&d, at)) { const uint64_t key = at + 1, v = wj_next(&d, key); vu_s(out, k ? ",{\"key\":" : "{\"key\":"); wj_dump(&d, key, 0, out); vu_s(out, ",\"sum\":"); if (d.node[v].t == WJ_NULL) vu_s(out, "0"); else wj_dump(&d, v, 0, out); vu_s(out, "}"); } }
    vu_s(out, "]"); wj_free(&d); free(s.p); free(by); free(sum); return rc;
}
/* what the values of every column are: twenty columns in one question */
static int wu_columns(const WuAsk *q, const char *file, const char *db, const char *table, uint64_t rows, WJBuf *out) {
    WJBuf w = {NULL, 0, 0}, r = {NULL, 0, 0}; WJDoc c; wj_init(&c); int64_t l = -1; vu_s(&w, "{\"do\":\"columns\""); int rc;
    if (wu_kind(file, NULL) == WU_DATABASE && table && *table) wu_q(&w, "table", table);
    vu_s(&w, "}"); if (!(rc = wu_over(q, file, db, &w, &r)) && ((l = wj_parse(&c, r.p, r.n)) < 0 || (l = ov_get(&c, l, "columns")) < 0)) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the engine said something else");
    const uint32_t n = rc ? 0 : c.node[l].n; uint64_t at = rc ? 0 : (uint64_t)l + 1; vu_s(out, "[");
    for (uint32_t from = 0; from < n && !rc; from += 20) {
        char *name[20], *type[20]; const uint32_t m = n - from < 20 ? n - from : 20; WJBuf s = {NULL, 0, 0}; WJDoc d; wj_init(&d); int64_t a = -1; int put = 0;
        vu_s(&s, "[{\"do\":\"group\",\"by\":[],\"values\":[");
        for (uint32_t k = 0; k < m; k++, at = wj_next(&c, at)) {
            name[k] = vj_dup(&c, ov_get(&c, (int64_t)at, "name")); type[k] = vj_dup(&c, ov_get(&c, (int64_t)at, "type")); const int num = type[k] && !strcmp(type[k], "number"), plain = type[k] && wu_in(" number text date datetime time ", type[k]);
            static const char *const all[] = {"count_values", "count_unique", "min", "max", "sum", "average"};
            for (int j = 0; j < (num ? 6 : plain ? 4 : 1); j++) { char as[24]; snprintf(as, sizeof as, "%u.%d", k, j); vu_s(&s, put++ ? ",{" : "{"); wu_q(&s, "do", all[j]); wu_q(&s, "column", name[k]); wu_q(&s, "name", as); vu_s(&s, "}"); }
        }
        vu_s(&s, "]}]"); if (rows) rc = wu_steps(q, file, db, table, &s, &d, &a);
        if (!rc && rows && !d.node[a].n) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "the engine said something else");
        uint64_t x = rc || !rows ? 0 : (uint64_t)a + 2;               /* the first value of the only row */
        for (uint32_t k = 0; k < m; k++) {
            const int num = type[k] && !strcmp(type[k], "number"), plain = type[k] && wu_in(" number text date datetime time ", type[k]), has = num ? 6 : plain ? 4 : 1; static const char *const as[] = {"", "different", "least", "most", "sum", "mean"};
            if (!rc) {
                vu_s(out, from + k ? ",{" : "{"); wu_q(out, "name", name[k]); wu_q(out, "type", type[k]); wu_n(out, "rows", rows);
                for (int j = 0; j < 6; j++) {
                    if (!j) { const uint64_t full = rows && d.node[x].t == WJ_INT ? (uint64_t)d.node[x].v.i : 0; wu_n(out, "empty", rows - (full < rows ? full : rows)); }
                    else { vu_f(out, ",\"%s\":", as[j]); if (!rows || j >= has) vu_s(out, j == 1 && plain ? "0" : "null"); else wj_dump(&d, x, 0, out); }
                    if (rows && j < has) x = wj_next(&d, x);
                }
                vu_s(out, "}");
            }
            free(name[k]); free(type[k]);
        }
        wj_free(&d); free(s.p); if (!rc) rc = wu_left(q);
    }
    vu_s(out, "]"); wj_free(&c); free(w.p); free(r.p); return rc;
}
static int wu_count_rows(const WuAsk *q, Vvr *v, const char *db, const char *table, WJBuf *out) {      /* in every version: how many rows pass */
    LpOpt o; uint32_t nt = 0; int rc = lp_open(&o, q->json, strlen(q->json), " do database table where any ", WU_ERR(q)); VuTest *t = NULL; uint64_t n, *no; if (rc) return rc;
    if (!(t = vp_tests(&o, &nt))) { rc = o.rc ? o.rc : VU_E_ARG; lp_close(&o); return rc; }
    const int any = lp_flag(&o, "any"); const VvlVersion *x = vvl_versions(v->p, &n); no = (uint64_t *)edit_xmalloc((size_t)(n + 1) * 8); uint64_t m = 0; for (uint64_t k = n; k--;) if (!(x[k].flags & VVL_V_REMOVED)) no[m++] = x[k].number;
    vu_s(out, "[");
    for (uint64_t k = 0; k < m && !rc; k++) {
        VvdChain c; uint64_t hits = 0; wu_tell((void *)q, k, m); if ((rc = vvr_chain(v, no[k], &c, WU_ERR(q)))) break;
        const VvdState *s = vvd_top(&c);
        for (uint32_t j = 0; j < s->n && !rc; j++) {
            W5Many *f = NULL; uint64_t *rows = NULL, h = 0; if (!s->t[j].rows || s->t[j].parts || !vvc_is_table(&s->t[j], db, table)) continue;
            if (!(rc = vvd_open_table(&c, j, NULL, &f, NULL, WU_ERR(q))) && f) rc = vvc_rows(f, t, nt, any, &rows, &h, WU_ERR(q));
            if (rc == VU_E_SCHEMA) { rc = VU_OK; h = 0; }             /* it had no such column then */
            hits += h; free(rows); w5set_close(f);
        }
        vvd_chain_free(&c); if (!rc) { vu_f(out, "%s{\"version\":%llu,\"rows\":%llu}", k ? "," : "", VU_U(no[k]), VU_U(hits)); rc = wu_left(q); }
    }
    vu_s(out, "]"); free(no); free(t); lp_close(&o); return rc;
}
static int wu_proof(const WuAsk *q, Vvr *v, const char *path, uint64_t version, WJBuf *out) {
    WJBuf t = {NULL, 0, 0}; uint64_t bad = 0; WuOld old; char sha[65] = ""; memset(&old, 0, sizeof old); int rc = vvr_verify(v, version, &t, &bad, WU_ERR(q));
    if (!rc && !bad && !(rc = wu_old(q, path, version, &old))) rc = vu_digest(old.path, sha, NULL, WU_ERR(q));
    if (!rc) { vu_s(out, "{"); wu_q(out, "sha256", sha); wu_n(out, "bad", bad); vu_s(out, "}"); }
    wu_old_end(&old); free(t.p); return rc;
}
static int wu_where(const WuAsk *q, const char *path, WJBuf *out) {    /* a whole path as folder and path */
    for (uint32_t k = 0; k < q->a->nfolder; k++) { const char *r = q->a->folder[(q->folder + k) % q->a->nfolder].root; const size_t n = strlen(r); if (!strncmp(path, r, n) && (path[n] == '/' || path[n] == '\\')) { vu_s(out, "{"); wu_n(out, "folder", (q->folder + k) % q->a->nfolder); wu_q(out, "path", path + n + 1); vu_s(out, "}"); return VU_OK; } }
    return vu_fail(WU_ERR(q), VU_E_PERM, "it lies outside of the folders of this service");
}

/* ---- back from a version. What is there now is kept first, as a version with the note `was` */
static int wu_keep(const WuAsk *q, Vvr *v, const char *key) {
    char *was = wu_text(q, key), *who = wu_text(q, "author"); VvrCommit c; memset(&c, 0, sizeof c); c.note = was; c.author = who; uint64_t n; int rc = vvr_commit(v, &c, &n, WU_ERR(q)); if (rc == 1) { rc = VU_OK; *q->err = 0; } free(was); free(who); return rc;
}
static int wu_same_columns(W5Many *a, W5Many *b) {                    /* by names and types; their order may be another */
    if (!a || !b || w5set_ncols(a) != w5set_ncols(b)) return !a || !b;
    for (uint32_t c = 0; c < w5set_ncols(a); c++) { uint32_t n; const uint8_t *s = w5set_col_name(a, c, &n); const int64_t k = w5set_find_name(b, s, n); if (k < 0 || w5set_col_dtype(b, (uint32_t)k) != w5set_col_dtype(a, c)) return 0; }
    return 1;
}
static int wu_bring_table(const WuAsk *q, Vvr *v, const char *path, uint64_t version, const char *db, const char *table, WJBuf *out) {
    enum { SOME = 20 }; WuTab was, now; VvdDelta d; memset(&d, 0, sizeof d); memset(&now, 0, sizeof now); char *how = wu_text(q, "how"), *to = wu_text(q, "to"), *key = NULL; const int dry = wu_yes(q, "dry"); uint64_t *gone = NULL, n = 0, done = 0; uint32_t *cols = NULL; InList in; memset(&in, 0, sizeof in);
    const int beside = how && !strcmp(how, "beside"), back = how && !strcmp(how, "back"), stays = how && !strcmp(how, "stays"); int rc = wu_tab(q, v, path, version, db, table, 0, &was);
    if (rc) { free(how); free(to); return rc; }
    if (!beside && !back && !stays) rc = vu_fail(WU_ERR(q), VU_E_ARG, "how? stays, back or beside");
    if (!rc) rc = wu_tab(q, v, path, 0, db, table, 1, &now);
    const uint64_t then = was.s ? w5set_rows(was.s) : 0, have = now.s ? w5set_rows(now.s) : 0; const int fits = now.t >= 0 && wu_same_columns(was.s, now.s); uint64_t others = now.t >= 0 ? have : 0;
    if (!rc && was.s && now.s) {                                      /* rows of then that have no partner now */
        key = vvd_key_of(&vvd_top(&now.c)->t[now.t]);
        if (!(rc = vvd_delta(was.s, now.s, NULL, NULL, key, &d, WU_ERR(q)))) { vvd_views(&d, 0, &gone, &n); others = d.in; for (uint32_t c = 0; c < d.ncol; c++) others += d.col[c].n; }
    } else if (!rc && was.s) { n = then; gone = (uint64_t *)edit_xmalloc((size_t)(n + 1) * 8); for (uint64_t k = 0; k < n; k++) gone[k] = k; }
    const uint32_t nc = was.s ? w5set_ncols(was.s) : 0; cols = (uint32_t *)edit_xmalloc((nc + 1ull) * sizeof *cols); for (uint32_t c = 0; c < nc; c++) cols[c] = c;
    if (rc) {}
    else if (dry) {
        const uint64_t m = n < SOME ? n : SOME; if (m && nc) rc = vvd_input(was.s, cols, nc, gone, 0, m, &in, WU_ERR(q));
        if (!rc) {
            vu_s(out, "{"); wu_n(out, "missing", n); wu_n(out, "changed", others); wu_n(out, "now", have); wu_n(out, "then", then);
            vu_s(out, ",\"columns\":["); for (uint32_t c = 0; c < nc; c++) { uint32_t l; const uint8_t *s = w5set_col_name(was.s, c, &l); if (c) vu_s(out, ","); wj_quote(s, l, 1, out); }
            vu_s(out, "],\"rows\":["); for (uint64_t k = 0; k < m; k++) { vu_s(out, k ? ",[" : "["); for (uint32_t c = 0; c < nc; c++) { if (c) vu_s(out, ","); if (vu_cell_json(&in.c[c], k, out)) vu_s(out, "\"(a value that is not text)\""); } vu_s(out, "]"); }
            vu_s(out, "],\"tests\":[{"); wu_b(out, "ok", !stays || now.t >= 0); wu_q(out, "text", now.t >= 0 ? "the table is there" : stays ? "the table is no longer there: bring the whole table back" : "the table is no longer there, and comes back");
            vu_s(out, "},{"); wu_b(out, "ok", !stays || fits); wu_q(out, "text", fits ? "the columns are the same" : stays ? "the columns are others now: the rows do not fit" : "the columns are others now"); vu_s(out, "}]}");
        }
    } else if (stays && !fits) rc = vu_fail(WU_ERR(q), VU_E_SCHEMA, "the columns are others now: the rows do not fit. Bring the table back beside the one of now");
    else if (beside && (!to || !*to || strpbrk(to, "/\\") || strchr(to, '\x1f') || *to == '.')) rc = vu_fail(WU_ERR(q), VU_E_ARG, "under which name?");
    else if (!(rc = wu_keep(q, v, "was"))) {
        if (back) { rc = vvr_back(v, version, db, table, NULL, WU_ERR(q)); done = then; }
        else if (beside && v->kind == VVR_DATABASE) { rc = vvr_back(v, version, db, table, to, WU_ERR(q)); done = then; }
        else if (beside) {                                            /* a file of one table: another file in the same folder */
            const size_t l = strlen(q->rel), m = strlen(v9_base(q->rel)); WuAsk o = wu_twin(q); char *at = (char *)edit_xmalloc(l + strlen(to) + 8), *full = NULL; sprintf(at, "%.*s%s.vcol", (int)(l - m), q->rel, to); o.rel = at;
            if (!(rc = wu_own(&o, RG_CREATE, WU_NEW, &full))) rc = vvr_export(v, version, full, VU_CREATE, WU_ERR(q));
            done = then; free(full); free(at);
        } else if (n) {
            char *at = wu_at(path, vvd_top(&was.c)->t[was.t].db, table); if (v->kind == VVR_TABLE) { free(at); at = vu_dup(path, strlen(path)); }
            if (!(rc = vvd_input(was.s, cols, nc, gone, 0, n, &in, WU_ERR(q)))) { W5Write *w = w5_change_options(0, NULL, NULL, 0, NULL); rc = !w ? vu_fail(WU_ERR(q), VU_E_OTHER, "no memory") : w5_append(at, in.c, nc, w, NULL, WU_ERR(q)) ? vpt_w5(q->err, VU_E_DATA) : VU_OK; free(w); }      /* all of them or none; rules of the table count */
            done = n; free(at);
        }
        if (!rc) { vu_s(out, "{"); wu_n(out, "done", done); vu_s(out, "}"); }
    }
    in_free(&in); free(cols); free(gone); free(key); vvd_delta_free(&d); wu_tab_end(&now); wu_tab_end(&was); free(how); free(to); return rc;
}
/* only what is different: to give something another owner is for few */
static int wu_rights_back(Vfs *v, const char *path, int mode, uint64_t perm, uint64_t owner, uint64_t group, char *err, size_t errlen) {
    VfsEntry x; int rc = vfs_stat(v, path, &x, err, errlen); const int other = !rc && (x.owner != owner || x.group != group);
    if (!rc && (x.mode != mode || x.perm != perm)) rc = vfs_perm(v, path, mode, perm, err, errlen);
    return !rc && other ? vfs_owner(v, path, owner, group, err, errlen) : rc;
}
/* one file of an old file system into the one of now. rights: also its letters, owner and group. 1: it is there, but without those, and err says why */
static int wu_file_back(const WuAsk *q, Vfs *old, Vfs *v, const char *from, const char *to, int rights) {
    VfsEntry x, was; char e[300]; int rc = vfs_stat(old, from, &x, WU_ERR(q)); if (rc) return rc;
    if (x.kind == VFS_LINK) { uint8_t *t = (uint8_t *)edit_xmalloc(x.target_len + 1ull); const uint32_t n = x.target_len; if (n) memcpy(t, x.target, n); if (!vfs_stat(v, to, &was, e, sizeof e)) rc = vfs_remove(v, to, WU_ERR(q)); if (!rc) rc = vfs_link(v, to, t, n, WU_ERR(q)); free(t); return rc; }
    if (x.kind != VFS_FILE) return vu_fail(WU_ERR(q), VU_E_ARG, "%s is no file", from);
    const int64_t mtime = x.mtime; const int mode = x.mode; const uint64_t size = x.size, perm = x.perm, owner = x.owner, group = x.group; const int there = !vfs_stat(v, to, &was, e, sizeof e);
    if (there && was.kind != VFS_FILE) return vu_fail(WU_ERR(q), VU_E_EXISTS, "something else is called %s now", to);
    if (there && was.size) { uint64_t no; if ((rc = vfs_version_save(v, to, &no, WU_ERR(q))) && rc != VU_E_PERM) return rc; rc = VU_OK; *q->err = 0; }
    enum { PIECE = 4 << 20 }; uint8_t *b = (uint8_t *)edit_xmalloc(PIECE); uint64_t at = 0, got = 0;
    do { if (!(rc = vfs_read(old, from, at, b, PIECE, &got, WU_ERR(q)))) rc = at ? got ? vfs_write(v, to, at, b, got, WU_ERR(q)) : VU_OK : vfs_put(v, to, b, got, WU_ERR(q)); at += got; if (!rc) rc = wu_left(q); } while (!rc && got == PIECE);
    if (!rc && at != size) rc = vu_fail(WU_ERR(q), VU_E_CORRUPT, "%s has other bytes than its entry says", from);
    free(b); if (!rc) (void)vfs_time(v, to, mtime, e, sizeof e);
    if (!rc && rights && wu_rights_back(v, to, mode, perm, owner, group, e, sizeof e)) { (void)vu_fail(WU_ERR(q), VU_E_PERM, "it is back, but not with its rights: %s", e); return 1; }
    return rc;
}
typedef struct { const WuAsk *q; Vfs *old, *v; const char *how; char day[16]; int rights; uint64_t done, seen; WJBuf notes; } WuBring;
static char *wu_dated(const char *path, const char *day) {            /* /a/b.txt -> /a/b of 2026-12-30.txt */
    const char *n = strrchr(path, '/'), *dot = strrchr(n ? n : path, '.'); if (!dot || dot == (n ? n + 1 : path)) dot = path + strlen(path);
    char *s = (char *)edit_xmalloc(strlen(path) + 24); sprintf(s, "%.*s of %s%s", (int)(dot - path), path, day, dot); return s;
}
static int wu_bring_it(void *who, const WuEntry *e) {
    WuBring *b = (WuBring *)who; VfsEntry x, y; char err[400] = ""; WuAsk q = *b->q; q.err = err; q.errlen = sizeof err; if (!e->name) return 0;
    const int there = !vfs_stat(b->v, e->path, &x, err, sizeof err); int rc = VU_OK; *err = 0; wu_tell((void *)(uintptr_t)b->q, ++b->seen, 0);
    if (e->kind == VFS_FOLDER) {
        if (!there && !(rc = vfs_stat(b->old, e->path, &y, err, sizeof err))) { const uint64_t owner = y.owner, group = y.group, perm = y.perm; const int mode = y.mode; if (!(rc = vfs_folder(b->v, e->path, mode, perm, err, sizeof err)) && b->rights) rc = wu_rights_back(b->v, e->path, mode, perm, owner, group, err, sizeof err); }
    } else if (!there) { if (!(rc = wu_file_back(&q, b->old, b->v, e->path, e->path, b->rights)) || rc == 1) b->done++; }
    else if (strcmp(b->how, "stays") && x.kind == e->kind && (x.size != e->size || x.mtime != e->mtime)) {
        char *to = !strcmp(b->how, "both") ? wu_dated(e->path, b->day) : NULL; if (!(rc = wu_file_back(&q, b->old, b->v, e->path, to ? to : e->path, b->rights)) || rc == 1) b->done++; free(to);
    }
    if (rc) { if (v9_told(b->q->stop)) return 1; vu_s(&b->notes, b->notes.n ? ",{" : "{"); wu_q(&b->notes, "path", e->path); wu_q(&b->notes, "error", err); vu_s(&b->notes, "}"); }
    return 0;
}
static void wu_day(time_t t, char *out, size_t room) {
    struct tm m;
#ifdef _WIN32
    const int ok = !gmtime_s(&m, &t);
#else
    const int ok = gmtime_r(&t, &m) != NULL;
#endif
    if (ok) strftime(out, room, "%Y-%m-%d", &m);
}
static int wu_bring_files(const WuAsk *q, Vvr *v, const char *path, uint64_t version, WJBuf *out) {
    WuBring b; WuOld old; uint64_t own, user; int both, rc; memset(&b, 0, sizeof b); memset(&old, 0, sizeof old); char *how = wu_text(q, "how"), *folder = wu_text(q, "folder"), e[300]; b.q = q; b.how = how; b.rights = wu_yes(q, "rights");
    if (wu_kind(path, NULL) != WU_FS) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "only a file system has folders to bring back: take a file");
    else if (!how || !wu_in(" stays back both ", how) || !folder || *folder != '/') rc = vu_fail(WU_ERR(q), VU_E_ARG, "which folder, and how? stays, back or both");
    else {
        const VvlVersion *x = vvr_ver(v, version); const time_t t = x ? (time_t)(x->time / 1000) : 0; wu_day(t, b.day, sizeof b.day);
        if (!(rc = wu_keep(q, v, "was")) && !(rc = wu_old(q, path, version, &old)) && !(rc = wu_vfs_who(q, path, 1, &b.v, &own, &user, &both))) rc = wu_vfs(q, old.path, 0, &b.old);
        if (!rc && (rc = wu_walk(q, b.old, folder, 0, wu_bring_it, &b)) > 0) rc = wu_left(q);
    }
    if (b.old) vfs_close(b.old, e, sizeof e);
    if (b.v) { const int z = vfs_close(b.v, e, sizeof e); if (!rc && z) rc = vu_fail(WU_ERR(q), z, "%s", e); }
    if (!rc) { vu_s(out, "{"); wu_n(out, "done", b.done); vu_s(out, ",\"notes\":["); if (b.notes.n) wjb_put(out, b.notes.p, b.notes.n); vu_s(out, "]}"); }
    wu_old_end(&old); free(b.notes.p); free(how); free(folder); return rc;
}
static int wu_bring_file(const WuAsk *q, Vvr *v, const char *path, uint64_t version) {
    char *in = wu_text(q, "path"), *to = wu_text(q, "to"), e[300]; const int kind = wu_kind(path, NULL); WuOld old; memset(&old, 0, sizeof old); int rc = in && *in && to && *to ? VU_OK : vu_fail(WU_ERR(q), VU_E_ARG, "which file, and under which name?");
    if (!rc && kind != WU_FS && kind != WU_ARCHIVE) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "there are no files in it");
    if (!rc && wu_has(q, "was")) rc = wu_keep(q, v, "was");
    if (!rc) rc = wu_old(q, path, version, &old);
    if (!rc && kind == WU_FS) {
        Vfs *a = NULL, *b = NULL; if (!(rc = wu_vfs(q, path, 1, &b)) && !(rc = wu_vfs(q, old.path, 0, &a))) rc = wu_file_back(q, a, b, in, to, 0);
        if (a) vfs_close(a, e, sizeof e);
        if (b) { const int z = vfs_close(b, e, sizeof e); if (!rc && z) rc = vu_fail(WU_ERR(q), z, "%s", e); }
    } else if (!rc) {                                                 /* out of the old archive, and in again */
        WJBuf w = {NULL, 0, 0}, b = {NULL, 0, 0}, s = {NULL, 0, 0}, t = {NULL, 0, 0}; WJDoc d; wj_init(&d); vu_s(&w, "{\"do\":\"stat\""); wu_q(&w, "path", old.path); wu_q(&w, "name", in); vu_s(&w, "}"); rc = vcol_port_archive((const char *)w.p, w.n, NULL, 0, &s, WU_ERR(q));
        w.n = 0; vu_s(&w, "{\"do\":\"read\""); wu_q(&w, "path", old.path); wu_q(&w, "name", in); vu_s(&w, "}"); if (!rc) rc = vcol_port_archive((const char *)w.p, w.n, NULL, 0, &b, WU_ERR(q));
        w.n = 0; vu_s(&w, "{\"do\":\"put\""); wu_q(&w, "path", path); wu_q(&w, "name", to); if (!rc) { const int64_t x = wj_parse(&d, s.p, s.n), m = x < 0 ? 0 : vj_int(&d, x, "mtime_ms", 0); if (m) wu_i(&w, "mtime_ms", m); }
        vu_s(&w, "}"); if (!rc) rc = vcol_port_archive((const char *)w.p, w.n, b.p ? b.p : (const uint8_t *)"", b.n, &t, WU_ERR(q));
        wj_free(&d); free(w.p); free(b.p); free(s.p); free(t.p);
    }
    wu_old_end(&old); free(in); free(to); return rc;
}
static int wu_bring(const WuAsk *q, Vvr *v, uint64_t version, WJBuf *out) {       /* everything, and that is a version of its own */
    char *work = NULL; V9Stat st; const int64_t b = vvr_branch_row(v, NULL, WU_ERR(q)); const uint64_t w = b < 0 ? VVL_NONE : vvl_branches(v->p, NULL)[b].work; if (v->kind == VVR_FILE) work = vvf_work_path(v); else if (w != VVL_NONE) { const PlkFile *f = &vvl_files(v->p, NULL)[w]; char *name = vu_dup(vvl_text(v->p, f->name_off), f->name_len); work = vvr_full(v, name); free(name); }
    const int gone = work && v9_stat(work, &st) && errno == ENOENT; free(work);      /* it was deleted: there is nothing to keep */
    V9Part tell; v9_part_begin(&tell, "bringing back", 100); v9_part_room(&tell, 40);
    int rc = gone ? VU_OK : wu_keep(q, v, "was"); if (rc == VU_E_CORRUPT && v->kind != VVR_FILE) { rc = VU_OK; *q->err = 0; }      /* damaged: vvr_back puts it aside */
    v9_part_to(&tell, 40); v9_part_room(&tell, 50); if (!rc) rc = vvr_back(v, version, NULL, NULL, NULL, WU_ERR(q));
    v9_part_to(&tell, 90); v9_part_room(&tell, 10); if (rc) { v9_part_end(&tell); return rc; }
    if (v->aside) { vu_s(out, "{"); wu_q(out, "aside", v->aside); vu_s(out, "}"); }
    rc = wu_keep(q, v, "note"); v9_part_end(&tell); return rc;
}

/* every file that has versions, wherever it lies: as far as this page may see its place */
typedef struct { const WuAsk *q; WJBuf *out; } WuKnown;
static void wu_known_one(void *who, const char *path, int gone, int away) {
    const WuKnown *l = (const WuKnown *)who; const WuAsk *q = l->q; const char *rel = ""; const int at = wap_inside(q->a, path, &rel); if (at < 0 || at == WAP_DROP || !*rel) return;
    if (q->text && !rg_text_on(q->text, path, 0, NULL)) return;
    char *r = at >= PC_FIRST && at <= PC_LAST ? pc_rel_out(rel) : vu_dup(rel, strlen(rel)); for (char *s = r; *s; s++) if (*s == '\\' && PC_WIN) *s = '/';
    vu_s(l->out, l->out->p[l->out->n - 1] == '[' ? "{" : ",{"); wu_n(l->out, "folder", (uint64_t)at); wu_q(l->out, "path", r); if (gone) wu_b(l->out, "gone", 1); if (away) wu_b(l->out, "away", 1); vu_s(l->out, "}"); free(r);
}
static int wu_older(WuAsk *q, WJBuf *out) {
    if (wu_is(q, "known")) { WuKnown l = {q, out}; vu_s(out, "{\"files\":["); vvr_known(wu_known_one, &l); vu_s(out, "]}"); return VU_OK; }
    static const char reads[] = " find tables status show log branches labels diff who conflicts verify stashes ", own[] = " is brief lost list inside columns cells rows groups count proof export ",
        changes[] = " init rebuild commit discard branch rename delete protect unprotect close reopen switch reset label unlabel keep merge rebase pick revert squash resolve finish stop stash unstash unstash_drop clean complete purge drop follow ", mine[] = " inside_undo inside_restore work bring bring_table bring_files bring_file ";
    char *path = NULL, *other = NULL, *db = NULL, *table = NULL; Vvr *v = NULL; const int lim = wu_is(q, "limits"), set = lim && (wu_has(q, "most_diffs") || wu_has(q, "most_percent")), read = wu_in(reads, q->what), change = wu_in(changes, q->what) || wu_in(mine, q->what) || set;
    if (!read && !change && !lim && !wu_in(own, q->what)) return wu_unknown(q);
    int rc = wu_kept(q, wu_is(q, "purge") ? RG_ALL : change ? WU_CHANGE : RG_SELECT, &path); if (rc) return rc;
    if (wu_is(q, "commit")) whb_lend(q, path);
    const int now = wu_yes(q, "now"); db = wu_text(q, "database"); table = wu_text(q, "table"); uint64_t version = 0;
    if (wu_is(q, "init") && wu_kind(path, NULL) == WU_DATASET) { W5FileTables t; memset(&t, 0, sizeof t); if (!w5file_tables(path, &t, WU_ERR(q)) && t.named) rc = vu_fail(WU_ERR(q), VU_E_UNSUPPORTED, "a plain file whose tables have names of their own cannot keep versions yet: make a database of it first"); w5file_tables_free(&t); }
    vvf_go = wu_stop; vvf_who = q; if (v9_work && !v9_work->see) v9_work->see = wu_see;      /* a film takes its time: the page hears how far it is, and can stop it */
    if (!rc && wu_is(q, "follow")) { char *was = wu_text(q, "was"); if (!was || strpbrk(was, "/\\")) rc = vu_fail(WU_ERR(q), VU_E_ARG, "what was it called, in this folder?"); free(was); }
    if (rc) {}
    else if (wu_is(q, "is")) vu_s(out, vvr_is(path) ? "true" : "false");
    else if (wu_is(q, "brief")) { if (!(rc = wu_brief(q, path, out)) && vvr_is(path)) vvr_remember(path); }      /* versions that are older than the list */
    else if (wu_is(q, "lost")) rc = wu_lost(path, out);
    else if (wu_is(q, "inside")) rc = wu_states(q, path, out);
    else if (wu_is(q, "inside_restore")) rc = wu_inside_back(q, path);
    else if (wu_is(q, "inside_undo")) { char *part = NULL; rc = vrc_undo(path, &part, WU_ERR(q)); free(part); }
    else if (now && wu_is(q, "tables")) { VvdChain c; if (!(rc = vvd_chain_open((const char *const *)&path, 1, NULL, &c, WU_ERR(q)))) { vvr_tables_json(vvd_top(&c), out); vvd_chain_free(&c); } }
    else if ((read || change) && !set && !wu_in(mine, q->what)) {
        WJBuf w = {NULL, 0, 0}; if (!(rc = wu_words(q, &w, " now ", " path to_path "))) { wu_q(&w, "path", path); vu_s(&w, "}"); if (!(rc = vcol_port_versions((const char *)w.p, w.n, out, WU_ERR(q)))) wu_mute(q, out); }
        free(w.p);
    }
    else if (!now && (rc = vvr_open(path, &v, WU_ERR(q)))) {}
    else if (set) { const int64_t d = wu_int(q, "most_diffs", 0), p = wu_int(q, "most_percent", 0); rc = d < 0 || d > 1000000 || p < 0 || p > 1000 ? vu_fail(WU_ERR(q), VU_E_ARG, "at most 1000000 in a row, and 1000 %%") : vvr_limits(v, (uint32_t)d, (uint32_t)p, WU_ERR(q)); }
    else if (lim) vu_f(out, "{\"most_diffs\":%u,\"most_percent\":%u}", vvl_head(v->p)->most_diffs, vvl_head(v->p)->most_percent);
    else if (wu_is(q, "list")) rc = wu_all(q, v, out);
    else if (wu_is(q, "work")) { char *b = wu_text(q, "branch"), *at = NULL; if (!(rc = vvr_work(v, b, &at, WU_ERR(q)))) rc = wu_where(q, at, out); free(b); free(at); }
    else if (wu_is(q, "cells")) rc = now ? vu_fail(WU_ERR(q), VU_E_ARG, "from which version?") : wu_cells(q, v, path, db, table, out);
    else if (wu_is(q, "count")) rc = now ? vu_fail(WU_ERR(q), VU_E_ARG, "this is about versions") : wu_count_rows(q, v, db, table, out);
    else if (!now && (rc = wu_version_of(q, v, "version", &version))) {}
    else if (wu_is(q, "proof")) rc = now ? vu_fail(WU_ERR(q), VU_E_ARG, "of which version?") : wu_proof(q, v, path, version, out);
    else if (wu_is(q, "export")) { if (now) rc = vu_fail(WU_ERR(q), VU_E_ARG, "which version?"); else if (!(rc = wu_target(q, &other))) rc = vvr_export(v, version, other, wu_yes(q, "replace") ? VU_REPLACE : VU_CREATE, WU_ERR(q)); }
    else if (now && change) rc = vu_fail(WU_ERR(q), VU_E_ARG, "from which version?");
    else if (wu_is(q, "bring")) rc = wu_bring(q, v, version, out);
    else if (wu_is(q, "bring_table")) rc = wu_bring_table(q, v, path, version, db, table, out);
    else if (wu_is(q, "bring_files")) rc = wu_bring_files(q, v, path, version, out);
    else if (wu_is(q, "bring_file")) rc = wu_bring_file(q, v, path, version);
    else {                                                            /* rows, columns, groups */
        WuTab t; if (!(rc = wu_tab(q, v, path, version, db, table, 0, &t))) {
            if (wu_is(q, "rows")) rc = wu_rows(q, &t, out);
            else { const uint64_t n = t.s ? w5set_rows(t.s) : 0; WuOld old; if (!(rc = wu_old(q, path, version, &old))) rc = wu_is(q, "groups") ? wu_groups(q, old.path, db, table, out) : wu_columns(q, old.path, db, table, n, out); wu_old_end(&old); }
            wu_tab_end(&t);
        }
    }
    if (v) vvr_close(v);
    vvf_go = NULL; vvf_who = NULL; if (v9_work && v9_work->see == wu_see) v9_work->see = NULL; free(path); free(other); free(db); free(table); return rc;
}
