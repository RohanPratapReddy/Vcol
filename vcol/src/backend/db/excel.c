/* db/excel.c: workbooks of Excel to tables of a database file or to a plain file, and back. Part of vcol.c, which includes it behind db/db.c. The files themselves: table/xlsx.c */

static void ve_note(WJBuf *o, const char *sheet, const char *table, uint64_t rows, uint32_t cols, const uint64_t *errors) {
    char t[120]; if (!o) return;
    vu_s(o, o->n && o->p[o->n - 1] != '[' ? ",{\"sheet\":" : "{\"sheet\":"); vu_q(o, sheet); vu_s(o, ",\"table\":"); if (table) vu_q(o, table); else vu_s(o, "null");
    snprintf(t, sizeof t, ",\"rows\":%llu,\"columns\":%u", (unsigned long long)rows, cols); vu_s(o, t); if (errors) { snprintf(t, sizeof t, ",\"errors\":%llu", (unsigned long long)*errors); vu_s(o, t); } vu_s(o, "}");
}
static char *ve_stem(const char *path) { const char *b = path; for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; char *o = v9_strdup(*b ? b : "table"), *dot = strrchr(o, '.'); if (dot && dot > o) *dot = 0; return o; }
static int ve_member(const WJDoc *d, uint64_t x, const char *key, char **text, int *flag) { uint64_t *k, *v; int hit = 0; const uint32_t n = wj_items(d, x, &k, &v); for (uint32_t c = 0; c < n; c++) if (d->node[k[c]].v.s.b == strlen(key) && !memcmp(d->text + d->node[k[c]].v.s.a, key, strlen(key))) { const WJNode *q = &d->node[v[c]]; hit = 1; if (text) *text = q->t == WJ_STR ? vu_dup(d->text + q->v.s.a, (size_t)q->v.s.b) : NULL; if (flag) *flag = q->t == WJ_TRUE || (q->t == WJ_INT && q->v.i > 0); } free(k); free(v); return hit; }

int vdb_excel_in(const char *book, const char *dst, const VdbExcel *o, WJBuf *report, char *err, size_t errlen) {
    const int there = vu_exists(dst), db = there == 1 && vdb_is(dst) == 1, several = !db && (o->every || o->table) && !o->database && (o->plain || there == 1), table = !several && (db || o->every || o->table || o->database);
    VuBatch *got = NULL; W5TableIn *in = NULL; uint32_t ngot = 0; int rc = 0; Vdb *d = NULL; WJBuf l = {0}; WJDoc j; wj_init(&j); VuStage g; int staged = 0; char x[300];
    if (there < 0) return vu_fail(err, errlen, there, "%s: it cannot be read", dst);
    if (o->plain && (db || o->database)) return vu_fail(err, errlen, VU_E_ARG, db ? "%s is a database file: its tables stay in it" : "%s: a plain file has no databases", dst);
    if (there && !db && !several) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already. With the name of a table it gets one more", dst);
    if (o->every && (o->table || o->sheet)) return vu_fail(err, errlen, VU_E_ARG, "all sheets: then every table is called like its sheet, and no sheet or table can be named");
    if (report) vu_s(report, "{\"sheets\":[");
    if (o->every) { if (w5_xlsx_sheets(book, &l, err, errlen)) { free(l.p); return vu_classify(0, err); } (void)wj_parse(&j, l.p, l.n); }
    if (table && !db) {                                               /* a new file appears when all of it is right */
        if (!(rc = vu_stage_open(dst, &g, err, errlen))) { staged = 1; rc = vdb_init(g.tmp, o->database, err, errlen); }
    }
    if (!rc && table && !(rc = vdb_open(staged ? g.tmp : dst, NULL, &d, err, errlen)) && o->database) rc = vdb_use(d, o->database, err, errlen);
    if (!rc && table) rc = vdb_begin(d, 1, err, errlen);
    const uint64_t n = o->every ? j.node[0].n : 1; uint64_t at = 1; uint32_t did = 0;
    for (uint64_t k = 0; !rc && k < n; k++) {
        W5XlsxRead how; VuBatch b; char *sheet = NULL; int cells = 1; memset(&how, 0, sizeof how); memset(&b, 0, sizeof b); how.no_names = o->no_names; how.sheet = o->sheet;
        if (o->every) { (void)ve_member(&j, at, "name", &sheet, NULL); (void)ve_member(&j, at, "cells", NULL, &cells); at = wj_next(&j, at); if (!cells || !sheet) { free(sheet); continue; } how.sheet = sheet; }
        if (w5_read_xlsx(book, &how, &b.in, &b.n, &b.keep, err, errlen) < 0) {
            if (o->every && strstr(err, "' is empty")) { if (errlen) *err = 0; } else rc = vu_classify(0, err);      /* an empty sheet among others is no table */
        } else {
            b.rows = b.n ? b.in[0].rows : 0; char *own = o->table ? NULL : sheet ? v9_strdup(sheet) : ve_stem(book); const char *name = o->table ? o->table : own;
            if (several) {                                           /* all of them are written at once */
                got = (VuBatch *)edit_xrealloc(got, (ngot + 1ull) * sizeof *got); in = (W5TableIn *)edit_xrealloc(in, (ngot + 1ull) * sizeof *in);
                const W5TableIn t = {v9_strdup(name), b.in, b.n, NULL, 0}; in[ngot] = t; got[ngot++] = b; const uint64_t rows = b.rows; memset(&b, 0, sizeof b); b.rows = rows; b.n = t.n;
            } else if (table) { VdbTable t; memset(&t, 0, sizeof t); t.name = name; t.cols = b.in; t.ncols = b.n; t.block.form = VDB_SQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH; rc = vdb_create(d, &t, err, errlen); }
            else {
                VuWriteOpt w; W5Write p; VuWriter *q = NULL; memset(&w, 0, sizeof w); w5_write_defaults(&p); w.mode = VU_CREATE; w.w = &p; rc = vu_writer_open(dst, &w, &q, err, errlen);
                if (!rc && (rc = vu_writer_push(q, &b, err, errlen))) { vu_writer_abort(q); q = NULL; }
                if (!rc) rc = vu_writer_finish(q, NULL, err, errlen);
            }
            if (!rc) { did++; ve_note(report, sheet ? sheet : o->sheet ? o->sheet : "", table || several ? name : NULL, b.rows, b.n, &how.errors); }
            free(own);
        }
        vu_batch_free(&b); free(sheet);
    }
    if (!rc && !did) rc = vu_fail(err, errlen, VU_E_DATA, "%s: all of its sheets are empty", book);
    if (!rc && several) { W5Write p; w5_write_defaults(&p); rc = pt_put(dst, in, ngot, &p, err, errlen); }
    for (uint32_t k = 0; k < ngot; k++) { free((void *)in[k].name); vu_batch_free(&got[k]); }
    free(got); free(in);
    if (d) { if (!rc) rc = vdb_commit(d, err, errlen); else (void)vdb_rollback(d, NULL, x, sizeof x); const int r = vdb_close(d, rc ? x : err, rc ? sizeof x : errlen); if (!rc) rc = r; }
    if (staged) { if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen); }
    if (report) vu_s(report, "]}");
    free(l.p); wj_free(&j); return rc;
}
static int ve_none(void *arg, uint64_t row, uint32_t col, W5XlCell *o) { (void)arg; (void)row; (void)col; (void)o; return 0; }
/* a table without rows: a sheet with the names of its columns. *n: how many */
static int ve_empty(Vdb *d, W5Xlsx *x, const char *table, const char *const *columns, uint32_t ncolumns, uint32_t *n, char *err, size_t errlen) {
    WJBuf q = {0}; VdbResult *s = NULL; const char *t;
    vu_s(&q, "SELECT "); if (!ncolumns) vu_s(&q, "*");
    for (uint32_t k = 0; k <= ncolumns; k++) {
        if (k == ncolumns) vu_s(&q, " FROM "); else if (k) vu_s(&q, ",");
        vu_s(&q, "\""); for (t = k < ncolumns ? columns[k] : table; *t; t++) { if (*t == '"') vu_s(&q, "\""); wjb_put(&q, t, 1); } vu_s(&q, "\"");
    }
    vu_s(&q, " LIMIT 0"); wjb_put(&q, "", 1);
    int rc = vdb_query(d, (const char *)q.p, NULL, 0, &s, err, errlen); free(q.p); if (rc) return rc;
    *n = vdb_result_cols(s); const char **name = (const char **)edit_xcalloc((*n + 1ull) * sizeof *name); for (uint32_t c = 0; c < *n; c++) name[c] = vdb_result_name(s, c);
    if (w5_xlsx_cells(x, table, name, *n, 0, ve_none, NULL, err, errlen)) rc = vu_classify(0, err);
    free(name); vdb_result_free(s); return rc;
}
int vdb_excel_out(const char *src, const char *book, const VdbExcel *o, WJBuf *report, char *err, size_t errlen) {
    VdbOpt p; Vdb *d = NULL; VuStage g; W5Xlsx *x = NULL; WJBuf l = {0}, q = {0}; WJDoc j, y; int staged = 0; memset(&p, 0, sizeof p); p.read_only = 1; wj_init(&j); wj_init(&y);
    const int plain = vdb_is(src) != 1 && !pt_named(src); int rc = 0; char *stem = NULL;
    if (plain && (o->ntables || o->database)) return vu_fail(err, errlen, VU_E_ARG, "%s holds one table and no databases: leave tables and database out", src);
    if (report) vu_s(report, "{\"sheets\":[");
    if (!plain && !(rc = vdb_open(src, &p, &d, err, errlen)) && o->database) rc = vdb_use(d, o->database, err, errlen);
    if (!rc && !plain && !(rc = vdb_tables(d, &l, err, errlen)) && wj_parse(&j, l.p, l.n) < 0) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the list of its tables cannot be read", src);
    if (!rc && !(rc = vu_stage_open(book, &g, err, errlen))) staged = 1;
    if (!rc && !(x = w5_xlsx_new(g.tmp, NULL, o->cut, err, errlen))) rc = vu_classify(0, err);
    if (plain) stem = ve_stem(src);
    const uint64_t n = plain ? 1 : o->ntables ? o->ntables : !plain && !rc ? j.node[0].n : 0; uint64_t at = 1;
    if (!rc && !n) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table in it", src);
    for (uint64_t k = 0; !rc && k < n; k++) {
        char *name = NULL; int parts = 0;
        if (plain) name = v9_strdup(stem);
        else {
            uint64_t e = 1, hit = 0; if (!o->ntables) { hit = at; at = wj_next(&j, at); } else for (uint64_t z = 0; z < j.node[0].n && !hit; z++, e = wj_next(&j, e)) { char *t = NULL; (void)ve_member(&j, e, "name", &t, NULL); if (t && !strcmp(t, o->tables[k])) hit = e; free(t); }
            if (hit) { (void)ve_member(&j, hit, "name", &name, NULL); (void)ve_member(&j, hit, "partitions", NULL, &parts); }
            if (!name) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table '%s' in database '%s'", src, o->ntables ? o->tables[k] : "?", vdb_using(d)); break; }
        }
        uint64_t m = 1, c = 1, rows = 0; uint32_t cols = 0; int first = 1;
        if (parts) { q.n = 0; wj_clear(&y); if (!(rc = vdb_parts(d, name, &q, err, errlen))) m = wj_parse(&y, q.p, q.n) < 0 ? 0 : y.node[0].n; }
        for (uint64_t z = 0; !rc && z < m; z++) {
            char *part = NULL; if (parts) { (void)ve_member(&y, c, "name", &part, NULL); c = wj_next(&y, c); }
            char *path = plain ? v9_strdup(src) : vdb_address(src, vdb_using(d), part ? part : name); int64_t left = o->limit ? (int64_t)(o->limit > rows ? o->limit - rows : 0) : -1;
            if ((m > 1 || !plain) && vdb_rows(d, part ? part : name, err, errlen) == 0) { if (z + 1 == m && first) rc = ve_empty(d, x, name, o->columns, o->ncolumns, &cols, err, errlen); free(path); free(part); continue; }      /* an empty partition, or nothing at all */
            W5Many *s = w5set_open(path, 2, err, errlen);
            if (!s || w5_xlsx_sheet(x, first ? name : NULL, s, o->ncolumns ? o->columns : NULL, o->ncolumns, NULL, 0, left, err, errlen)) rc = vu_classify(0, err);
            else { const uint64_t have = w5set_rows(s); rows += left >= 0 && have > (uint64_t)left ? (uint64_t)left : have; cols = o->ncolumns ? o->ncolumns : w5set_ncols(s); first = 0; }
            if (s) w5set_close(s);
            free(path); free(part);
        }
        if (!rc) ve_note(report, name, plain ? NULL : name, rows, cols, NULL);
        free(name);
    }
    if (x) { const int r = w5_xlsx_end(x, !rc, err, errlen); if (r && !rc) rc = vu_classify(0, err); }
    if (staged) { if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, o->replace ? VU_REPLACE : VU_CREATE, NULL, err, errlen); }
    if (d) { char t[300]; (void)vdb_close(d, t, sizeof t); }
    if (report) vu_s(report, "]}");
    free(stem); free(l.p); free(q.p); wj_free(&j); wj_free(&y); return rc;
}
