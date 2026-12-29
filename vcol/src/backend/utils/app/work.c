/* work.c: long work for the pages of `vcol app`: files into tables, tables and answers of queries into files, copies, checks. app.c includes it. It runs in a thread of its own for each open file, with a
 * handle of its own, so neither reading nor changing waits for it; one work after the other. What is to be read comes as pieces from the page (Take, Part), which has it from the person who chose the file:
 * no path is ever taken from there. What is written goes into one of the folders of the service and appears under its name when it is whole. Stopped or failed: nothing has changed. */

#define WAP_TAKE (4ull << 30)                                         /* bytes of a file that comes in: it is read whole */
#define WAP_MEM (4ull << 30)                                          /* for the answer of one query that is written to a file */
typedef struct { WapLane *l; uint64_t id, at, rows; const char *phase; WJBuf o; } WapTell;

/* ---- files that come in */
static void wap_sweep(const char *dir, int deep) {                    /* only for folders that were made here */
    char **name = NULL; const int64_t n = sys_names(dir, &name);
    for (int64_t k = 0; k < n; k++) { char *p = vu_path(dir, name[k]); V9Stat st; if (!sys_is_link(p) && !v9_stat(p, &st) && V9_ISDIR(st.st_mode)) { if (deep) wap_sweep(p, deep - 1); } else v9_unlink(p); free(p); free(name[k]); }
    free(name); cv_rmdir(dir);
}
static void wap_take_free(WapTake *t) {
    if (t->f) fclose(t->f);
    vu_batch_free(&t->b);
    if (t->dir) wap_sweep(t->dir, 2);
    free(t->dir); free(t->path); free(t->as); memset(t, 0, sizeof *t);
}
static WapTake *wap_take_of(WapFile *f, uint64_t no) { for (uint32_t k = 0; k < WAP_TAKES && no; k++) if (f->take[k].no == no) return &f->take[k]; return NULL; }
/* a new one -> its number */
static int64_t wap_take(WapFile *f, PbIn r, char *err, size_t errlen) {
    char *name = NULL; uint64_t size = 0; int bad = 0; int64_t rc = VU_OK; WapTake *t = NULL;
    while (pb_next(&r)) { if (r.f == 2) { free(name); bad |= !(name = wap_text(&r)); } else if (r.f == 3) size = r.v; }
    if (bad || r.bad || !name) { free(name); return vu_fail(err, errlen, VU_E_ARG, "a broken question"); }
    if (size > WAP_TAKE) { free(name); return vu_fail(err, errlen, VU_E_LIMIT, "a file of more than 4 GB cannot be sent: use vcol import"); }
    if (!vso_part_ok(name, strlen(name)) || strlen(name) > 200) {     /* tables of dumps are called like the file, so it keeps its name where that is one */
        const char *dot = strrchr(name, '.'); char e[12] = ""; size_t n = 0; for (const char *p = dot ? dot + 1 : ""; *p && n < 10; p++) if (isalnum((unsigned char)*p)) e[n++] = *p;
        e[n] = 0; free(name); name = (char *)edit_xmalloc(20); sprintf(name, "file%s%s", n ? "." : "", e);
    }
    pthread_mutex_lock(&f->mu);
    for (uint32_t k = 0; k < WAP_TAKES && !t; k++) if (!f->take[k].no) t = &f->take[k];
    if (!t) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many files at once");
    else if (!(t->dir = tmp_name(f->path, "take")) || v9_mkdir_own(t->dir)) rc = t->dir ? VU_SYS(t->dir) : vu_fail(err, errlen, VU_E_IO, "no random bytes");
    else {
        t->path = vu_path(t->dir, name); t->size = size;
        if (!(t->f = v9_fopen(t->path, "wb"))) rc = VU_SYS(t->path);
        else { rc = (int64_t)(t->no = ++f->taken); if (!size) { fclose(t->f); t->f = NULL; } }
    }
    if (rc < 0 && t) wap_take_free(t);
    pthread_mutex_unlock(&f->mu);
    free(name); return rc;
}
static int wap_part(WapFile *f, PbIn r, char *err, size_t errlen) {
    uint64_t no = 0, n = 0; const uint8_t *p = NULL; int rc = VU_OK;
    while (pb_next(&r)) { if (r.f == 2 && !r.w) no = r.v; else if (r.f == 3 && r.w == 2) { p = r.s; n = r.v; } }
    if (r.bad) return vu_fail(err, errlen, VU_E_ARG, "a broken question");
    pthread_mutex_lock(&f->mu);
    WapTake *t = wap_take_of(f, no);
    if (!t) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "this file is not being sent");
    else if (!t->f || n > t->size - t->got) rc = vu_fail(err, errlen, VU_E_ARG, "more than was said");
    else if (n && fwrite(p, 1, (size_t)n, t->f) != n) rc = VU_SYS(t->path);
    else if ((t->got += n) == t->size) { FILE *q = t->f; t->f = NULL; if (fclose(q)) rc = VU_SYS(t->path); }
    pthread_mutex_unlock(&f->mu);
    return rc;
}

/* ---- how far it is */
static void wap_say(WapTell *t, uint64_t done, uint64_t total) {
    wap_new(&t->o, t->id); const uint64_t at = pb_open(&t->o, 20); pb_str(&t->o, 1, t->phase); if (done) pb_num(&t->o, 2, done); if (total) pb_num(&t->o, 3, total); pb_shut(&t->o, at);
    (void)wap_out(t->l->f->c, &t->o, 0); t->at = sys_mono_ms();
}
static void wap_told(void *ctx, uint64_t done, uint64_t total) { WapTell *t = (WapTell *)ctx; if (done && sys_mono_ms() - t->at >= 100) wap_say(t, done, total); }
static int wap_next(WapTell *t, const char *phase, uint64_t total, char *err, size_t errlen) {      /* the next part of the work begins, unless it was stopped */
    if (v9_told(&t->l->stop)) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
    t->phase = phase; wap_say(t, 0, total); return VU_OK;
}

/* ---- in */
static const char *const wap_dumps[] = {"dump", "postgres", "mysql", "sqlite", "mongo", "redis"};      /* VDB_AUTO .. */
static int wap_dump_kind(const char *s) { for (int k = 0; s && k < 6; k++) if (!strcmp(s, wap_dumps[k])) return k; return -1; }
static int wap_flag(const WJDoc *j, int64_t o, const char *key) { const int64_t x = ov_get(j, o, key); return x >= 0 && j->node[x].t == WJ_TRUE; }
static int wap_ends(const char *s, const char *end) { const size_t n = strlen(s), m = strlen(end); return n >= m && !strcasecmp(s + n - m, end); }
static const char *wap_guess(const char *path) {                      /* from the name */
    return wap_ends(path, ".csv") || wap_ends(path, ".txt") ? "csv" : wap_ends(path, ".jsonl") || wap_ends(path, ".ndjson") || wap_ends(path, ".json") ? "jsonl" : wap_ends(path, ".xlsx") || wap_ends(path, ".xlsm") ? "xlsx" : "dump";
}
static int wap_load(WapTake *t, const char *as, const char *sheet, int no_names, uint64_t *errors, char *err, size_t errlen) {
    char *key = (char *)edit_xmalloc(strlen(as) + (sheet ? strlen(sheet) : 0) + 8); sprintf(key, "%s%c%s", as, no_names ? '1' : '0', sheet ? sheet : "");
    if (t->as && !strcmp(t->as, key)) { free(key); *errors = t->errors; return VU_OK; }      /* it was just looked at */
    free(t->as); t->as = NULL; vu_batch_free(&t->b); memset(&t->b, 0, sizeof t->b);
    W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = sheet; how.no_names = no_names; VuBatch *b = &t->b;
    const int r = !strcmp(as, "xlsx") ? w5_read_xlsx(t->path, &how, &b->in, &b->n, &b->keep, err, errlen) : !strcmp(as, "csv") ? w5_read_csv(t->path, &b->in, &b->n, &b->keep, err, errlen) : w5_read_jsonl(t->path, &b->in, &b->n, &b->keep, err, errlen);
    if (r < 0) { free(key); vu_batch_free(b); memset(b, 0, sizeof *b); const int c = vu_classify(0, err); return c == VU_E_OTHER ? VU_E_DATA : c; }
    b->rows = b->n ? b->in[0].rows : 0; t->as = key; *errors = t->errors = how.errors;
    return VU_OK;
}
static void wap_forget(WapTake *t) { free(t->as); t->as = NULL; vu_batch_free(&t->b); memset(&t->b, 0, sizeof t->b); }
static void wap_cell(const W5In *c, uint64_t r, WJBuf *o) {           /* a value to be shown: at most about 200 characters */
    WJBuf v = {NULL, 0, 0};
    if (vu_cell_json(c, r, &v)) vu_s(o, "null");
    else if (v.n <= 300) wjb_put(o, v.p, v.n);
    else { WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, v.p, v.n); uint64_t n = 200; const uint8_t *p = v.p; if (x >= 0 && d.node[x].t == WJ_STR) p = d.text + d.node[x].v.s.a; while (n && (p[n] & 0xC0) == 0x80) n--; wj_quote(p, n, 0, o); wj_free(&d); }
    free(v.p);
}
/* what is in the file, nothing changes: {"format","rows","errors","sheets","columns":[{"name","type","first"}]}, first: of the first row that has one; of a dump {"format":"dump","databases":[{"name","tables":[vdb_tables]}],"report","other": the first 64 KB of the commands that are no tables} */
static int wap_look(WapTell *t, WapTake *k, const char *as, const char *sheet, int no_names, WJBuf *o, char *err, size_t errlen) {
    int rc = wap_next(t, "read", 0, err, errlen); const int kind = wap_dump_kind(as);
    if (rc) return rc;
    if (kind >= 0) {                                                  /* it is taken over into a file that nobody sees, and that one is looked at */
        char *to = vu_path(k->dir, "trial.vcol"); VdbConvert c; WJBuf rep = {NULL, 0, 0}, l = {NULL, 0, 0}; Vdb *d = NULL; VdbOpt ro; WJDoc j; memset(&c, 0, sizeof c); memset(&ro, 0, sizeof ro); ro.read_only = 1; c.kind = kind; wj_init(&j); char e[300];
        rc = vdb_import(k->path, to, &c, &rep, err, errlen);
        if (!rc && !(rc = vdb_open(to, &ro, &d, err, errlen))) rc = vdb_db_list(d, &l, err, errlen);
        const int64_t a = rc ? -1 : wj_parse(&j, l.p, l.n); vu_s(o, "{\"format\":\"dump\",\"databases\":[");
        for (uint64_t z = 0, x = (uint64_t)a + 1; a >= 0 && !rc && z < j.node[a].n; z++, x = wj_next(&j, x)) {
            char *name = vj_dup(&j, ov_get(&j, (int64_t)x, "name")); if (z) vu_s(o, ",");
            vu_s(o, "{\"name\":"); vu_q(o, name ? name : ""); vu_s(o, ",\"tables\":"); if (!(rc = vdb_use(d, name, err, errlen))) rc = vdb_tables(d, o, err, errlen);
            vu_s(o, "}"); free(name);
        }
        vu_s(o, "],\"report\":"); if (rep.n) wjb_put(o, rep.p, rep.n); else vu_s(o, "null");
        { char *p = vu_join(to, ".import/other.sql"); FILE *f = v9_fopen(p, "rb"); if (f) { char *b = (char *)edit_xmalloc((1 << 16) + 1); size_t n = fread(b, 1, 1 << 16, f); if (n == 1 << 16) while (n && b[n - 1] != '\n') n--; b[n] = 0; vu_s(o, ",\"other\":"); vu_q(o, b); free(b); fclose(f); } free(p); }
        vu_s(o, "}");
        if (d) vdb_close(d, e, sizeof e);
        static const char *const more[] = {"", ".db", ".db.lock", ".lock", ".readers", ".wal"};
        for (size_t z = 0; z < sizeof more / sizeof *more; z++) { char *p = vu_join(to, more[z]); v9_unlink(p); free(p); }
        { char *p = vu_join(to, ".import"); wap_sweep(p, 0); free(p); }
        wj_free(&j); free(l.p); free(rep.p); free(to); return rc;
    }
    uint64_t errors = 0;
    if ((rc = wap_load(k, as, sheet, no_names, &errors, err, errlen))) return rc;
    vu_f(o, "{\"format\":\"%s\",\"rows\":%llu,\"errors\":%llu,\"sheets\":", as, VU_U(k->b.rows), VU_U(errors));
    if (strcmp(as, "xlsx")) vu_s(o, "null"); else if (w5_xlsx_sheets(k->path, o, err, errlen)) return VU_E_DATA;
    VuSchema s; memset(&s, 0, sizeof s); vt_schema_in(k->b.in, k->b.n, &s); vu_s(o, ",\"columns\":[");
    for (uint32_t c = 0; c < s.n; c++) {
        const W5In *in = &k->b.in[c]; uint64_t r = 0; while (r < in->rows && vu_null(in, r)) r++;
        vu_s(o, c ? ",{\"name\":" : "{\"name\":"); vu_q(o, s.f[c].name); vu_f(o, ",\"type\":\"%s\"", s.f[c].type); if (!strcmp(s.f[c].type, "datetime")) vu_f(o, ",\"unit\":\"%s\"", vu_units[s.f[c].unit]);
        vu_s(o, ",\"first\":");
        if (r < in->rows) wap_cell(in, r, o); else vu_s(o, "null");
        vu_s(o, "}");
    }
    vu_s(o, "]}"); vu_schema_free(&s);
    return VU_OK;
}
/* the batch gets the columns that are wanted, under their new names. names: what has to be freed later */
static int wap_choose(const VuBatch *b, const WJDoc *j, int64_t cols, W5In **out, uint32_t *nout, VNames *names, char *err, size_t errlen) {
    if (cols < 0 || j->node[cols].t != WJ_ARR || !j->node[cols].n) return vu_fail(err, errlen, VU_E_ARG, "no column is chosen");
    W5In *in = (W5In *)edit_xcalloc((size_t)(j->node[cols].n + 1) * sizeof *in); uint32_t n = 0; int rc = VU_OK;
    for (uint64_t z = 0, x = (uint64_t)cols + 1; z < j->node[cols].n && !rc; z++, x = wj_next(j, x)) {
        char *from = vj_dup(j, ov_get(j, (int64_t)x, "from")), *to = vj_dup(j, ov_get(j, (int64_t)x, "to")); uint32_t c = 0;
        while (from && c < b->n && (b->in[c].name_len != strlen(from) || memcmp(b->in[c].name, from, b->in[c].name_len))) c++;
        if (!from || !to || !*to || c == b->n) rc = vu_fail(err, errlen, VU_E_ARG, "there is no column '%s' in the file", from ? from : "");
        for (uint32_t q = 0; q < n && !rc; q++) if (!strcmp(names->c[q], to)) rc = vu_fail(err, errlen, VU_E_ARG, "two columns of the file go into '%s'", to);
        if (!rc) { vn_add(names, to); in[n] = b->in[c]; in[n].name = (const uint8_t *)names->c[names->n - 1]; in[n++].name_len = (uint32_t)strlen(to); }
        free(from); free(to);
    }
    *out = in; *nout = n; return rc;
}
/* a value that does not fit into the column: which one it was, as vdb_faults says such things. err: "row 1: the value of column 'price' does not fit", rows from 0 */
static void wap_misfit(WapTake *k, const char *as, const char *sheet, int no_names, const WJDoc *j, int64_t cols, const char *table, const char *err, WJBuf *o) {
    unsigned long long row; const char *a = strstr(err, "column '"), *e = a ? strrchr(a, '\'') : NULL; char x[600]; uint64_t errors;
    if (sscanf(err, "row %llu:", &row) != 1 || !e || e < a + 8) return;
    char *to = vu_dup(a + 8, (size_t)(e - a - 8)), *from = NULL;
    for (uint64_t z = 0, y = (uint64_t)cols + 1; z < j->node[cols].n && !from; z++, y = wj_next(j, y)) if (ov_is(j, ov_get(j, (int64_t)y, "to"), to)) from = vj_dup(j, ov_get(j, (int64_t)y, "from"));
    wap_forget(k);                                                    /* it has been changed while it was tried */
    if (from && !wap_load(k, as, sheet, no_names, &errors, x, sizeof x)) for (uint32_t c = 0; c < k->b.n; c++) if (k->b.in[c].name_len == strlen(from) && !memcmp(k->b.in[c].name, from, k->b.in[c].name_len) && row < k->b.rows) {
        vu_s(o, "{\"faults\":[{\"table\":"); vu_q(o, table); vu_f(o, ",\"kind\":\"type\",\"text\":\"the value does not fit\",\"given\":%llu,\"columns\":[", row); vu_q(o, to); vu_s(o, "],\"values\":{"); vu_q(o, to); vu_s(o, ":");
        wap_cell(&k->b.in[c], row, o); vu_s(o, "}}],\"total\":1,\"more\":true}"); break;
    }
    free(to); free(from);
}
/* {"format","sheet","no_names","database","table","new":bool,"columns":[{"from","to"}],"key": rows with the same value of it replace the old ones}; of a dump: {"format","database": how its database is to be called,"strict"} -> {"rows"} */
static int64_t wap_import(WapTell *t, WapTake *k, const WJDoc *j, int64_t top, const char *as, const char *sheet, int no_names, WJBuf *o, WJBuf *faults, char *err, size_t errlen) {
    Vdb *d = t->l->d; int64_t rc; const int kind = wap_dump_kind(as); char *db = vj_dup(j, ov_get(j, top, "database")), *table = vj_dup(j, ov_get(j, top, "table")), *key = vj_dup(j, ov_get(j, top, "key")); uint64_t errors = 0;
    if (kind >= 0) {
        VdbConvert c; memset(&c, 0, sizeof c); c.kind = kind; c.strict = wap_flag(j, top, "strict"); c.target = db && *db ? db : NULL;
        if (!(rc = rg_need(d, NULL, NULL, RG_ALL | RG_GRANT, err, errlen)) && !(rc = wap_next(t, "add", 0, err, errlen))) rc = vdb_import(k->path, d->file, &c, o, err, errlen);
        free(db); free(table); free(key); return rc;
    }
    W5In *in = NULL, *own; uint32_t n = 0; VNames names; memset(&names, 0, sizeof names); const int64_t cols = ov_get(j, top, "columns");
    if (!table || !*table || !db) rc = vu_fail(err, errlen, VU_E_ARG, "into which table?");
    else if (!(rc = vdb_use(d, db, err, errlen)) && !(rc = wap_next(t, "read", 0, err, errlen)) && !(rc = wap_load(k, as, sheet, no_names, &errors, err, errlen))) rc = wap_choose(&k->b, j, cols, &in, &n, &names, err, errlen);
    const uint64_t rows = k->b.rows; own = in;                        /* later, in may stand in the memory of the batch */
    if (!rc) rc = wap_next(t, "add", rows, err, errlen);
    if (!rc && wap_flag(j, top, "new")) {
        VdbTable x; memset(&x, 0, sizeof x); x.name = table; x.cols = in; x.ncols = n; x.block.form = VDB_SQL; x.block.outer = VDB_TABLE; x.block.inner = VDB_BOTH;
        rc = vdb_create(d, &x, err, errlen);
    } else if (!rc && !(rc = rg_need(d, db, table, RG_INSERT, err, errlen))) {
        char *at = vdb_address(d->file, db, table); VuSchema s, q; memset(&s, 0, sizeof s);
        if (!(rc = vu_schema_read(at, &s, err, errlen)) && s.n) {      /* the types of the table; a column that the file has not gets its default later */
            q = s; q.f = (VuField *)edit_xcalloc((s.n + 1) * sizeof *q.f); q.n = 0;
            for (uint32_t c = 0; c < s.n; c++) if (is_named(in, n, (const uint8_t *)s.f[c].name, s.f[c].name_len) >= 0) { q.f[q.n] = s.f[c]; q.f[q.n++].nullable = 1; }
            VuBatch b = k->b; b.in = in; b.n = n;
            rc = vu_coerce(&b, &q, 1, VU_BAD_FAIL, NULL, NULL, err, errlen); k->b.keep = b.keep; in = b.in; n = b.n;      /* the memory has grown */
            free(q.f); if (rc) wap_misfit(k, as, sheet, no_names, j, cols, table, err, faults);
        }
        if (!rc && !(rc = wap_next(t, "add", rows, err, errlen)) && rows) {
            W5Op op; memset(&op, 0, sizeof op); op.op = key ? W5OP_UPSERT : W5OP_APPEND; op.in = in; op.ncols = n; op.key = key;
            VFaults *const had = vf_begin(d); rc = vdb_change(d, table, &op, 1, err, errlen); vf_leave(d, had, (int)rc, err);
            if (rc && !vdb_faults(d, faults)) faults->n = 0;
        }
        vu_schema_free(&s); free(at);
    }
    if (!rc) vu_f(o, "{\"rows\":%llu}", VU_U(rows));
    vnames_free(&names); if (in) wap_forget(k);                       /* its columns were changed, or are not wanted again */
    free(own); free(db); free(table); free(key); return rc;
}

/* ---- out */
static void wap_name(WJBuf *o, const char *s) { vu_s(o, "\""); for (; *s; s++) { if (*s == '"') vu_s(o, "\""); wjb_put(o, s, 1); } vu_s(o, "\""); }
static int wap_run(Vdb *d, WJBuf *sql, char *err, size_t errlen) { VdbResult *s = NULL; wjb_put(sql, "", 1); const int rc = vdb_exec(d, (const char *)sql->p, NULL, 0, NULL, &s, err, errlen); vdb_result_free(s); return rc; }
static int wap_xl_none(void *arg, uint64_t row, uint32_t col, W5XlCell *o) { (void)arg; (void)row; (void)col; (void)o; return 0; }
/* s NULL: a table without rows, of which d and table say the columns */
static int wap_write(const char *to, const char *format, const char *name, W5Many *s, Vdb *d, const char *table, const char *const *cols, uint32_t ncols, int escape, char *err, size_t errlen) {
    int rc = VU_OK, r = 0; VdbResult *q = NULL; const char **nm = NULL; uint32_t n = 0;
    if (!s) {
        WJBuf sql = {NULL, 0, 0}; vu_s(&sql, "SELECT "); for (uint32_t c = 0; c < ncols; c++) { if (c) vu_s(&sql, ","); wap_name(&sql, cols[c]); } if (!ncols) vu_s(&sql, "*"); vu_s(&sql, " FROM "); wap_name(&sql, table); vu_s(&sql, " LIMIT 0"); wjb_put(&sql, "", 1);
        rc = vdb_query(d, (const char *)sql.p, NULL, 0, &q, err, errlen); free(sql.p); if (rc) return rc;
        n = vdb_result_cols(q); nm = (const char **)edit_xcalloc((n + 1ull) * sizeof *nm); for (uint32_t c = 0; c < n; c++) nm[c] = vdb_result_name(q, c);
    }
    if (!strcmp(format, "xlsx")) {
        W5Xlsx *x = w5_xlsx_new(to, NULL, 0, err, errlen);
        r = !x ? -1 : s ? w5_xlsx_sheet(x, name, s, ncols ? cols : NULL, ncols, NULL, 0, -1, err, errlen) : w5_xlsx_cells(x, name, nm, n, 0, wap_xl_none, NULL, err, errlen);
        if (x) { char e[300]; const int z = w5_xlsx_end(x, !r, r ? e : err, r ? sizeof e : errlen); if (!r) r = z; }
    } else {
        FILE *f = v9_fopen(to, "wb"); if (!f) rc = VU_SYS(to);
        else {
            if (s) r = w5_dump(s, ncols ? cols : NULL, ncols, NULL, 0, -1, !strcmp(format, "jsonl"), 0, escape, f, err, errlen);
            else if (!strcmp(format, "csv")) { WJBuf h = {NULL, 0, 0}; for (uint32_t c = 0; c < n; c++) { if (c) vu_s(&h, ","); csv_cell(&h, (const uint8_t *)nm[c], strlen(nm[c]), escape); } vu_s(&h, "\n"); fwrite(h.p, 1, (size_t)h.n, f); free(h.p); }
            const int bad = ferror(f); if ((fclose(f) || bad) && r >= 0) rc = VU_SYS(to);
        }
    }
    if (r < 0) rc = vu_classify(0, err);
    vdb_result_free(q); free((void *)nm); return rc;
}
/* {"format": csv, jsonl, xlsx, vcol, postgres, mysql, sqlite, mongo, redis; "database"; "table","columns","where" or "sql","name"; or "all"; "escape","replace"} -> {"rows"}. path: whole, checked */
static int wap_export_go(WapTell *t, const char *path, const char *shown, const WJDoc *j, int64_t top, WJBuf *o, char *err, size_t errlen) {
    Vdb *d = t->l->d, *from = d; char *as = vj_dup(j, ov_get(j, top, "format")), *db = vj_dup(j, ov_get(j, top, "database")), *table = vj_dup(j, ov_get(j, top, "table")), *where = vj_dup(j, ov_get(j, top, "where")), *sql = vj_dup(j, ov_get(j, top, "sql")), *name = vj_dup(j, ov_get(j, top, "name"));
    const int all = wap_flag(j, top, "all"), over = wap_flag(j, top, "replace"), escape = wap_flag(j, top, "escape"), kind = as && strcmp(as, "dump") ? wap_dump_kind(as) : -1; int rc = VU_OK, temp = 0, staged = 0; const int64_t list = ov_get(j, top, "columns");
    static const struct { const char *as, *end; } ends[] = {{"csv", ".csv"}, {"jsonl", ".jsonl"}, {"xlsx", ".xlsx"}, {"vcol", ".vcol"}, {"postgres", ".sql"}, {"mysql", ".sql"}, {"sqlite", ".sql"}, {"redis", ".redis"}, {"mongo", ""}};
    size_t e = 0; VNames cols; memset(&cols, 0, sizeof cols); W5Many *s = NULL; uint64_t rows = 0; VuStage g; const char *of = table; V9Stat st; char x[600];
    while (as && e < sizeof ends / sizeof *ends && strcmp(ends[e].as, as)) e++;
    if (!as || e == sizeof ends / sizeof *ends) rc = vu_fail(err, errlen, VU_E_ARG, "as what?");
    else if (!wap_ends(path, ends[e].end) || (kind == VDB_MONGO && strchr(v9_base(path), '.'))) rc = vu_fail(err, errlen, VU_E_ARG, kind == VDB_MONGO ? "this becomes a folder: a name without a dot" : "the name has to end with %s", ends[e].end);
    else if (!v9_stat(path, &st) && (!over || !V9_ISREG(st.st_mode) || !strcmp(as, "vcol") || kind == VDB_MONGO)) rc = vu_fail(err, errlen, V9_ISREG(st.st_mode) && strcmp(as, "vcol") ? VU_E_EXISTS : VU_E_PERM, strcmp(as, "vcol") ? "%s: it exists already" : "%s: it exists already, and a .vcol file is never replaced here", shown);
    else if (!all && !table && !sql) rc = vu_fail(err, errlen, VU_E_ARG, "which table?");
    else if (db) rc = vdb_use(d, db, err, errlen);
    for (uint64_t z = 0, y = (uint64_t)list + 1; !rc && list >= 0 && j->node[list].t == WJ_ARR && z < j->node[list].n; z++, y = wj_next(j, y)) { char *c = vj_dup(j, (int64_t)y); if (c) vn_add(&cols, c); free(c); }
    if (!rc) rc = wap_next(t, sql || (where && *where) ? "read" : "write", 0, err, errlen);
    if (!rc && all) {
        if (!strcmp(as, "vcol")) rc = rg_need(d, NULL, NULL, RG_SELECT, err, errlen) ? VU_E_PERM : vdb_backup(d->file, path, err, errlen);
        else if ((rc = rg_need(d, db, NULL, RG_SELECT, err, errlen))) {}
        else if (kind > 0) { VdbConvert c; WJBuf r = {NULL, 0, 0}; memset(&c, 0, sizeof c); c.kind = kind; c.database = db; c.replace = over; rc = vdb_export(d->file, path, &c, &r, err, errlen); if (!rc) { vu_s(o, "{\"report\":"); wjb_put(o, r.p, r.n); vu_s(o, "}"); } free(r.p); }
        else if (!strcmp(as, "xlsx")) { VdbExcel b; WJBuf r = {NULL, 0, 0}; memset(&b, 0, sizeof b); b.database = db; b.replace = over; rc = vdb_excel_out(d->file, path, &b, &r, err, errlen); if (!rc) { vu_s(o, "{\"report\":"); wjb_put(o, r.p, r.n); vu_s(o, "}"); } free(r.p); }
        else rc = vu_fail(err, errlen, VU_E_ARG, "such a file holds one table");
    } else if (!rc) {
        const int part = sql || (where && *where) || ((kind > 0 || !strcmp(as, "vcol")) && cols.n);
        if (!part) { *err = 0; s = vdb_table(d, table, err, errlen); }
        if (part || (!s && *err)) {                                   /* what a query says, also a view or a table in partitions: as a table for a moment, so the types stay */
            WJBuf q = {NULL, 0, 0}; const char *as_name = name && *name ? name : table ? table : "result"; *err = 0; of = as_name;
            vu_s(&q, "DROP TABLE IF EXISTS temp."); wap_name(&q, of); if (d->temp) (void)wap_run(d, &q, x, sizeof x);
            q.n = 0; vu_s(&q, "CREATE TEMP TABLE "); wap_name(&q, of); vu_s(&q, " AS ");
            if (sql) vu_s(&q, sql);
            else {
                vu_s(&q, "SELECT "); for (uint32_t c = 0; c < cols.n; c++) { if (c) vu_s(&q, ","); wap_name(&q, cols.c[c]); }
                vu_s(&q, cols.n ? " FROM " : "* FROM "); if (db) { wap_name(&q, db); vu_s(&q, "."); } wap_name(&q, table); if (where && *where) { vu_s(&q, " WHERE (\n"); vu_s(&q, where); vu_s(&q, "\n)"); }
            }
            vdb_limits(d, WAP_MEM, &t->l->stop); rc = wap_run(d, &q, err, errlen); vdb_limits(d, 0, &t->l->stop); free(q.p);
            if (!rc) { temp = 1; from = d->temp; vnames_free(&cols); memset(&cols, 0, sizeof cols); s = vdb_table(from, of, err, errlen); if (!s && *err) rc = vu_classify(0, err); }
        }
        if (!rc) { rows = s ? w5set_rows(s) : 0; rc = wap_next(t, "write", rows, err, errlen); }
        if (!rc && kind > 0) {
            const char *one[1] = {of}; VdbConvert c; memset(&c, 0, sizeof c); c.kind = kind; c.tables = one; c.ntables = 1; c.database = temp ? NULL : db; c.replace = over;
            if (s) { w5set_close(s); s = NULL; }
            rc = vdb_export(from->file, path, &c, NULL, err, errlen);
        } else if (!rc && !strcmp(as, "vcol")) { if (s) { w5set_close(s); s = NULL; } rc = vdb_to_plain(from, of, path, err, errlen); }
        else if (!rc && !(rc = vu_stage_open(path, &g, err, errlen))) {
            staged = 1; rc = wap_write(g.tmp, as, of, s, from, of, (const char *const *)cols.c, cols.n, escape, err, errlen);
            if (!rc && v9_told(&t->l->stop)) rc = vu_fail(err, errlen, VU_E_OTHER, "stopped");
        }
        if (s) w5set_close(s);
        if (staged) { if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, over ? VU_REPLACE : VU_CREATE, NULL, err, errlen); }
        if (temp) { WJBuf q = {NULL, 0, 0}; vu_s(&q, "DROP TABLE temp."); wap_name(&q, of); (void)wap_run(d, &q, x, sizeof x); free(q.p); }
        if (!rc) vu_f(o, "{\"rows\":%llu}", VU_U(rows));
    }
    vnames_free(&cols); free(as); free(db); free(table); free(where); free(sql); free(name); return rc;
}
static int wap_export(WapTell *t, const char *path, const char *shown, const WJDoc *j, int64_t top, WJBuf *o, char *err, size_t errlen) {
    char *lock = vu_join(path, ".lock"); const int had = vu_exists(lock), rc = wap_export_go(t, path, shown, j, top, o, err, errlen);
    if (!had) v9_unlink(lock);                                        /* of the moment in which a file was replaced: nothing for the folder of a person */
    free(lock); return rc;
}

/* ---- one work */
static void wap_work(WapLane *l, const WapJob *job, WJBuf *o) {
    PbIn r = pb_in(job->p, job->n); char *what = NULL, *json = NULL, *rel = NULL, *path = NULL, err[1024] = ""; uint64_t no = 0, folder = 0; int bad = 0; int64_t rc = VU_OK; WJBuf out = {NULL, 0, 0}, faults = {NULL, 0, 0};
    while (pb_next(&r)) {
        if (r.f == 2) { free(what); bad |= !(what = wap_text(&r)); } else if (r.f == 3) no = r.v; else if (r.f == 4) { free(json); bad |= !(json = wap_text(&r)); } else if (r.f == 5) folder = r.v; else if (r.f == 6) { free(rel); bad |= !(rel = wap_text(&r)); }
    }
    WJDoc j; wj_init(&j); const int64_t top = json ? wj_parse(&j, (const uint8_t *)json, strlen(json)) : -1;
    WapTell t; memset(&t, 0, sizeof t); t.l = l; t.id = job->id; t.phase = "read"; V9Work w = {&l->stop, wap_told, &t};
    pthread_mutex_lock(&l->f->mu); WapTake *k = wap_take_of(l->f, no); const int whole = k && !k->f && k->got == k->size; pthread_mutex_unlock(&l->f->mu);
    const Wap *a = l->f->c->a;
    if (bad || r.bad || !what || (json && (top < 0 || j.node[top].t != WJ_OBJ))) rc = vu_fail(err, sizeof err, VU_E_ARG, "a broken question");
    else if (!strcmp(what, "leave")) { if (k) { pthread_mutex_lock(&l->f->mu); wap_take_free(k); pthread_mutex_unlock(&l->f->mu); } }
    else if ((rc = wap_open(l, err, sizeof err))) {}
    else {
        v9_work = &w;
        const int in = !strcmp(what, "look") || !strcmp(what, "import"), to = !strcmp(what, "export") || !strcmp(what, "backup");
        if (in && !whole) rc = vu_fail(err, sizeof err, VU_E_NOTFOUND, k ? "the file has not come in whole" : "this file is not here any more: choose it again");
        else if (in) {
            char *f = vj_dup(&j, ov_get(&j, top, "format")), *sheet = vj_dup(&j, ov_get(&j, top, "sheet")); const char *as = f && *f ? f : wap_guess(k->path); const int nn = wap_flag(&j, top, "no_names");
            if (wap_dump_kind(as) < 0 && strcmp(as, "csv") && strcmp(as, "jsonl") && strcmp(as, "xlsx")) rc = vu_fail(err, sizeof err, VU_E_ARG, "there is no format '%s'", as);
            else rc = *what == 'l' ? wap_look(&t, k, as, sheet, nn, &out, err, sizeof err) : wap_import(&t, k, &j, top, as, sheet, nn, &out, &faults, err, sizeof err);
            free(f); free(sheet);
            { char *p = vu_join(k->dir, "/"); vso_hide(err, p); free(p); }
        } else if (to) {
            if (!rel || !*rel || folder >= a->nfolder) rc = vu_fail(err, sizeof err, VU_E_ARG, "under which name?");
            else if (!(rc = vso_path(a->folder[folder].root, rel, strlen(rel), 1, &path, err, sizeof err))) {
                if (*what == 'e') rc = wap_export(&t, path, rel, &j, top, &out, err, sizeof err);
                else if (!wap_ends(path, ".vcol")) rc = vu_fail(err, sizeof err, VU_E_ARG, "the name has to end with .vcol");
                else if (vu_exists(path)) rc = vu_fail(err, sizeof err, VU_E_EXISTS, "%s: it exists already", rel);
                else if (!(rc = rg_need(l->d, NULL, NULL, RG_SELECT, err, sizeof err)) && !(rc = wap_next(&t, "write", 0, err, sizeof err))) rc = vdb_backup(l->d->file, path, err, sizeof err);
                V9Stat st;
                if (!rc && !v9_stat(path, &st) && V9_ISREG(st.st_mode)) { if (out.n) out.n--; else vu_s(&out, "{"); vu_f(&out, "%s\"bytes\":%llu}", out.n > 1 ? "," : "", (unsigned long long)st.st_size); }
            }
        } else if (!strcmp(what, "verify")) { if (!(rc = wap_next(&t, "read", 0, err, sizeof err))) rc = vdb_verify(l->d, NULL, &out, err, sizeof err); }
        else if (!strcmp(what, "vacuum")) { if (!(rc = wap_next(&t, "write", 0, err, sizeof err))) rc = vdb_vacuum(l->d, NULL, err, sizeof err); }
        else rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "there is no such work");
        v9_work = NULL;
    }
    if (rc < 0 && v9_told(&l->stop)) { snprintf(err, sizeof err, "stopped"); rc = VU_E_OTHER; faults.n = 0; }
    if (rc < 0) wap_fail_for(l->f->c, o, job->id, rc, err, &faults); else wap_done(l->f->c, o, job->id, rc, &out);
    wj_free(&j); free(what); free(json); free(rel); free(path); free(out.p); free(faults.p); free(t.o.p);
}
