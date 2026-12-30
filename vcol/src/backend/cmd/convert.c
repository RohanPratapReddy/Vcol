/* convert.c: import and export. CSV and JSON lines hold a table; the dumps of other databases are files as well: nothing is ever connected to */

static const char *const c_kinds[] = {"auto", "postgres", "mysql", "sqlite", "mongo", "redis"};
static int c_dump_kind(const char *s) { for (int k = 1; s && k < 6; k++) if (!strcmp(s, c_kinds[k])) return k; return -1; }
static char *c_stem(const char *path) {                                /* data/shop.csv -> shop */
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    const char *dot = strrchr(b, '.');
    return dot && dot > b ? c_dup(b, (size_t)(dot - b)) : c_dup(*b && strcmp(b, "-") ? b : "table", strlen(*b && strcmp(b, "-") ? b : "table"));
}
static int c_import(CArgs *a) {
    char err[1024] = "";
    const char *src = a->pos[0], *dst = a->pos[1], *from = c_opt(a, "from");
    int rc, r, kind = c_input_kind(src, from), dump = c_dump_kind(from), there = vu_exists(c_path(dst)), db = there == 1 && vdb_is(c_path(dst)) == 1;
    if ((r = vcol_name_free(c_path(dst), err, sizeof err))) return c_say(r, "%s", err);      /* before "it exists already": that would be the wrong reason */
    if (there < 0) return c_say(there, "%s: it cannot be read", dst);
    if (dump > 0 || (!from && kind == CI_AUTO && strcmp(src, "-"))) {
        if (!strcmp(src, "-")) return c_usage("a dump has to be a file or a folder");
        if (c_has(a, "table")) return c_usage("--table is for CSV and JSON lines: a dump names its tables itself");
        if (c_has(a, "lepton")) return c_usage("--lepton is for a plain file, not for the tables of a database file");
        VdbConvert o;
        WJBuf b = {NULL, 0, 0};
        memset(&o, 0, sizeof o);
        o.kind = dump > 0 ? dump : VDB_AUTO; o.strict = c_has(a, "strict"); o.target = c_opt(a, "db");
        r = vdb_import(c_path(src), c_path(dst), &o, &b, err, sizeof err);
        if (b.n && !c_quiet) c_json_line(&b);
        free(b.p);
        return r ? c_say(r, "%s", err) : CX_OK;
    }
    if (kind == CI_VCOL) return c_usage("vcol cp copies a .vcol file, vcol db attach puts a database into another file");
    if (there == 1 && !db && !c_has(a, "table") && !(kind == CI_EXCEL && c_has(a, "sheet") && !strcmp(c_opt(a, "sheet"), "*"))) return c_say(VU_E_EXISTS, "%s: it exists already. vcol append adds rows, -t NAME a table", dst);
    if (c_has(a, "plain") && (db || c_has(a, "db"))) return c_usage("--plain is for files that are no databases");
    if (c_has(a, "db") && there == 1 && !db) return c_say(VU_E_ARG, "%s is no database file: leave --db out", dst);
    if (kind == CI_EXCEL && c_has(a, "sheet") && !strcmp(c_opt(a, "sheet"), "*")) {      /* every sheet is a table */
        VdbExcel o; WJBuf j = {NULL, 0, 0}; memset(&o, 0, sizeof o); o.every = 1; o.no_names = c_has(a, "no-names"); o.plain = c_has(a, "plain"); o.database = c_opt(a, "db");
        if (c_has(a, "table") || c_has(a, "types") || c_has(a, "optimize") || c_has(a, "lepton") || c_has(a, "permissions") || c_has(a, "no-versions-inside")) return c_usage("--sheet '*' takes only --db, --plain and --no-names");
        r = vdb_excel_in(c_path(src), c_path(dst), &o, &j, err, sizeof err); if (!r && !c_quiet) c_json_line(&j); free(j.p); return r ? c_say(r, "%s", err) : CX_OK;
    }
    VuBatch b;
    if ((rc = c_load(src, from, &b, a))) return rc;
    if (c_has(a, "types") && (rc = c_types(&b, c_opt(a, "types")))) { vu_batch_free(&b); return rc; }
    if (!db && !c_has(a, "table") && !c_has(a, "db")) {                /* a plain file */
        VuWriteOpt o;
        VuWriter *w = NULL;
        W5Write opt = c_write(a, NULL);
        memset(&o, 0, sizeof o);
        o.mode = VU_CREATE; o.w = &opt;
        if (w5_change_more(&opt, 0, c_opt(a, "permissions"), c_has(a, "no-versions-inside"), err, sizeof err)) { vu_batch_free(&b); return c_usage("--permissions: %s", err); }
        if (c_has(a, "optimize")) opt.optimize = (int)c_num(a, "optimize", 1);
        r = vu_writer_open(c_path(dst), &o, &w, err, sizeof err);
        if (!r && (r = vu_writer_push(w, &b, err, sizeof err))) { vu_writer_abort(w); w = NULL; }
        if (!r) r = vu_writer_finish(w, NULL, err, sizeof err);
        if (r) rc = c_say(r, "%s", err);
    } else if (c_has(a, "permissions") || c_has(a, "no-versions-inside")) {
        rc = c_usage("--permissions and --no-versions-inside are for a new plain file; for a database file: vcol perms FILE --set WHAT");
    } else if (c_has(a, "table") && (c_has(a, "plain") || (there == 1 && !db))) {      /* one of the tables of a plain file */
        W5Write opt = c_write(a, NULL);
        if (c_has(a, "optimize")) opt.optimize = (int)c_num(a, "optimize", 1);
        if ((r = w5file_table_add(c_path(dst), c_opt(a, "table"), b.in, b.n, &opt, err, sizeof err))) rc = c_say(r, "%s", err);
    } else if (c_has(a, "lepton")) {
        rc = c_usage("--lepton is for a plain file, not for a table of a database file");
    } else {                                                           /* a table of a database file, which is made when it is not there */
        const char *t = c_opt(a, "table"), *use = c_opt(a, "db"), *dot = t && !use ? strchr(t, '.') : NULL;
        char *own = dot ? c_dup(t, (size_t)(dot - t)) : NULL, *name = t ? c_dup(dot ? dot + 1 : t, strlen(dot ? dot + 1 : t)) : c_stem(src);
        if (own) use = own;
        if (!db && (r = vdb_init(c_path(dst), use, err, sizeof err))) rc = c_say(r, "%s", err);
        Vdb *d = rc ? NULL : c_db(dst, 0, &rc);
        if (d) {
            VdbTable n;
            memset(&n, 0, sizeof n);
            n.name = name; n.cols = b.in; n.ncols = b.n;
            n.block.form = VDB_SQL; n.block.outer = VDB_TABLE; n.block.inner = VDB_BOTH;
            if ((use && (r = vdb_use(d, use, err, sizeof err))) || (r = vdb_create(d, &n, err, sizeof err))) rc = c_say(r, "%s", err);
            rc = c_db_close(d, rc);
        }
        free(own); free(name);
    }
    if (!rc) c_note("%s, %s", c_n(b.rows, "row"), c_n(b.n, "column"));
    vu_batch_free(&b);
    return rc;
}
/* text of a table into f */
static int c_export_text(CArgs *a, const CTabs *t, int jsonl, FILE *f) {
    char err[512] = "";
    CWhere w;
    int rc = c_where(a, &w);
    if (rc) return rc;
    CNames cols = c_split(c_opt(a, "columns"));
    if (t->n > 1) {                                                    /* partitions one after the other, the names once */
        CShow h;
        FILE *was = c_file;
        memset(&h, 0, sizeof h);
        if (c_has(a, "escape")) rc = c_say(VU_E_UNSUPPORTED, "--escape works on one partition at a time: -t name#part");
        h.a = a; h.cols = cols; h.w = w; h.skip = 0; h.most = c_num(a, "rows", UINT64_MAX);
        c_file = f;
        COptVal *v = a->v;
        static const COpt form[] = {{0, "json", CO_FLAG, NULL, ""}, {0, "csv", CO_FLAG, NULL, ""}};
        a->v = (COptVal *)c_get((a->nv + 1) * sizeof *a->v);
        for (uint32_t k = 0; k < a->nv; k++) a->v[k] = v[k];
        a->v[a->nv++] = (COptVal){&form[jsonl ? 0 : 1], "", 1};
        for (uint32_t k = 0; !rc && k < t->n; k++) rc = c_show(&h, t->p[k]);
        c_out_close(&h.o);
        a->nv--;
        for (uint32_t k = 0; k < a->nv; k++) v[k].seen = a->v[k].seen;
        free(a->v); a->v = v;
        c_file = was;
    } else {
        W5Many *s = c_open(a, t->p[0], &rc);
        uint64_t *rows = NULL, n = 0, most = c_num(a, "rows", UINT64_MAX);
        W5Pred *p = NULL;
        if (s && w.n && !(rc = c_preds(s, &w, &p)) && w5set_filter(s, p, w.n, !w.any, &rows, &n, err, sizeof err)) rc = c_w5(err);
        if (s && !rc && w5_dump(s, cols.n ? (const char *const *)cols.p : NULL, cols.n, rows, n, most > INT64_MAX ? -1 : (int64_t)most, jsonl, 0, c_has(a, "escape"), f, err, sizeof err) < 0) rc = c_w5(err);
        free(rows); free(p);
        if (s) w5set_close(s);
    }
    c_names_free(&cols); c_where_free(&w);
    return rc;
}
/* a sheet of Excel; partitions one after the other */
static int c_export_excel(CArgs *a, const CTabs *t, const char *src, FILE *f) {
    char err[600] = "", *stem = c_opt(a, "table") ? c_dup(c_opt(a, "table"), strlen(c_opt(a, "table"))) : c_stem(src);
    CWhere w; CNames cols = c_split(c_opt(a, "columns")); int rc = c_where(a, &w); uint64_t left = c_num(a, "rows", INT64_MAX);
    W5Xlsx *x = rc ? NULL : w5_xlsx_new(c_opt(a, "to") ? "the workbook" : a->pos[1], f, c_has(a, "cut"), err, sizeof err);
    for (uint32_t k = 0; !rc && k < t->n; k++) {
        W5Many *s = c_open(a, t->p[k], &rc); W5Pred *p = NULL; uint64_t *rows = NULL, n = 0;
        if (s && w.n && !(rc = c_preds(s, &w, &p)) && w5set_filter(s, p, w.n, !w.any, &rows, &n, err, sizeof err)) rc = c_w5(err);
        if (s && !rc && w.n && !rows) rows = (uint64_t *)c_get(8);
        if (s && !rc && w5_xlsx_sheet(x, k ? NULL : stem, s, cols.n ? (const char *const *)cols.p : NULL, cols.n, w.n ? rows : NULL, n, (int64_t)left, err, sizeof err)) rc = c_w5(err);
        if (s && !rc) { const uint64_t m = w.n ? n : w5set_rows(s); left -= m < left ? m : left; }
        free(rows); free(p); if (s) w5set_close(s);
    }
    if (x && w5_xlsx_end(x, !rc, err, sizeof err) && !rc) rc = c_w5(err);
    free(stem); c_names_free(&cols); c_where_free(&w); return rc;
}
/* trees or graphs of one column as a text of another program */
static int c_export_file(CArgs *a, const CTabs *t, int format, FILE *f) {
    char err[600] = "", *notes = NULL;
    uint8_t *text = NULL; uint64_t n = 0;
    W5FileOpt o; CNames names, cols = c_split(c_opt(a, "columns"));
    int rc = c_file_opt(a, &o, &names);
    if (!rc && t->n > 1) rc = c_usage("one partition at a time: -t name#part");
    if (!rc && (c_has(a, "where") || cols.n > 1)) rc = c_usage("trees and graphs: one column (-c), and --row N or the first -n rows");
    W5Many *s = rc ? NULL : c_open(a, t->p[0], &rc);
    if (s) {
        const uint64_t rows = w5set_rows(s), most = c_num(a, "rows", UINT64_MAX), one = c_num(a, "row", UINT64_MAX), at = one == UINT64_MAX ? 0 : one, m = one != UINT64_MAX ? 1 : most < rows ? most : rows;
        const int64_t c = w5_file_column(s, format, cols.n ? cols.p[0] : NULL, err, sizeof err);
        if (c < 0) rc = c_say(VU_E_DATA, "%s", err);
        else if (one != UINT64_MAX && one >= rows) rc = c_say(VU_E_DATA, "there is no row %llu", (unsigned long long)one);
        else if (w5_graph_print(format, s, (uint32_t)c, at, m, &o, &text, &n, &notes, err, sizeof err)) rc = c_say(VU_E_DATA, "%s", err);
        else fwrite(text, 1, (size_t)n, f);
        c_notes(notes);
        free(text);
        w5set_close(s);
    }
    c_names_free(&names); c_names_free(&cols);
    return rc;
}
/* a dump for another database. Conditions, columns and the rest: the library makes the part first, so nothing else can get into it */
static int c_export_dump(CArgs *a, int kind, const char *dst) {
    static const char *const part[] = {"where", "columns", "rows", "at", "untrusted", "key", "secret-file"};
    char err[1024] = "";
    const char *src = a->pos[0], *db = c_opt(a, "db"), *name = c_opt(a, "table"), *dot = name && !db && !strchr(name, ',') ? strchr(name, '.') : NULL;
    char *own = dot ? c_dup(name, (size_t)(dot - name)) : NULL;
    VdbConvert o;
    VuReadOpt ro;
    CWhere w;
    CSafe safe;
    WJBuf b = {NULL, 0, 0};
    int some = 0, r;
    if ((name || db) && vdb_is(c_path(src)) != 1 && !c_lists(c_path(src))) { free(own); return c_say(VU_E_ARG, "%s holds one table and no databases: leave --table and --db out", src); }
    int rc = c_where(a, &w);
    if (rc) { free(own); return rc; }
    CNames t = c_split(dot ? dot + 1 : name), cols = c_split(c_opt(a, "columns"));
    memset(&o, 0, sizeof o); memset(&ro, 0, sizeof ro);
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) some |= c_has(a, part[k]);
    o.kind = kind; o.strict = c_has(a, "strict"); o.database = own ? own : db; o.tables = (const char *const *)t.p; o.ntables = t.n; o.replace = c_has(a, "force");
    if (!(rc = c_safe(a, &safe)) && some) {
        c_safe_read(&safe, &ro);
        ro.cols = (const char *const *)cols.p; ro.ncols = cols.n; ro.tests = w.t; ro.ntests = w.n; ro.match_any = w.any; ro.version = c_num(a, "at", 0); ro.most = c_num(a, "rows", 0);
        o.read = &ro;
        if (c_has(a, "rows") && !ro.most) rc = c_usage("--rows: at least 1");
    }
    if (!rc) {
        r = vdb_export(c_path(src), c_path(dst), &o, &b, err, sizeof err);
        if (b.n && !c_quiet) c_json_line(&b);
        if (r) rc = c_say(r, r == VU_E_EXISTS && kind != VDB_MONGO && !o.replace ? "%s (--force replaces it)" : "%s", err);
    }
    c_safe_done(&safe);
    free(b.p); free(own); c_names_free(&t); c_names_free(&cols); c_where_free(&w);
    return rc;
}
/* an option that means nothing for this kind of file is an error, never ignored */
static int c_only(const CArgs *a, const char *kind, const char *const *takes) {
    for (uint32_t k = 0; k < a->nv; k++) {
        const char *n = a->v[k].o->name;
        int ok = 0;
        for (const COpt *o = c_common; o->name && !ok; o++) ok = o == a->v[k].o;
        for (const char *const *t = takes; *t && !ok; t++) ok = !strcmp(*t, n);
        if (!ok) return c_usage("--%s does nothing for %s", n, kind);
    }
    return CX_OK;
}
static void c_set_text(WJBuf *b, const char *key, const char *v);      /* sets.c */
static void c_set_names(WJBuf *b, const char *list);
/* a sheet of Excel with steps and conditional formats, those of a saved view (--sheet) or of a file (--formats): the work of utils/blocks */
static int c_export_looks(CArgs *a, const char *src, const char *dst) {
    WJBuf q = {NULL, 0, 0}, f = {NULL, 0, 0}, out = {NULL, 0, 0}; WJDoc d; char err[1024] = ""; int rc = CX_OK, r; const char *file = c_opt(a, "formats"), *s; wj_init(&d);
    c_put(&q, "{\"do\":\"excel\""); c_set_text(&q, "path", c_path(src)); c_set_text(&q, "to", c_path(dst)); c_set_text(&q, "table", c_opt(a, "table")); c_set_text(&q, "sheet", c_opt(a, "sheet"));
    if (c_has(a, "force")) c_put(&q, ",\"replace\":true");
    if (c_has(a, "cut")) c_put(&q, ",\"cut\":true");
    int64_t steps = -1;
    if (file && !(rc = c_slurp(file, 64u << 20, &f))) {               /* a list of formats, or an object with "formats", "steps" and "parameters" */
        const int64_t top = wj_parse(&d, f.p, f.n);
        if (top < 0 || (d.node[top].t != WJ_ARR && d.node[top].t != WJ_OBJ)) rc = c_usage("--formats: a JSON list of formats, or an object with \"formats\", \"steps\" and \"parameters\"");
        else if (d.node[top].t == WJ_ARR) { c_put(&q, ",\"formats\":"); wj_dump(&d, (uint64_t)top, 0, &q); }
        else { static const char *const keys[] = {"formats", "parameters", "name"}; steps = c_member(&d, top, "steps"); for (size_t k = 0; k < 3; k++) { const int64_t v = c_member(&d, top, keys[k]); if (v >= 0) { c_putf(&q, ",\"%s\":", keys[k]); wj_dump(&d, (uint64_t)v, 0, &q); } } }
    }
    if (!rc && (steps >= 0 || c_has(a, "columns") || c_has(a, "rows"))) {
        c_put(&q, ",\"steps\":["); int n = 0;
        if (steps >= 0) for (uint64_t k = 0, at = (uint64_t)steps + 1; d.node[steps].t == WJ_ARR && k < d.node[steps].n; k++, at = wj_next(&d, at)) { if (n++) c_put(&q, ","); wj_dump(&d, at, 0, &q); }
        if ((s = c_opt(a, "columns"))) { if (n++) c_put(&q, ","); c_put(&q, "{\"do\":\"select\",\"columns\":"); c_set_names(&q, s); c_put(&q, "}"); }
        if (c_has(a, "rows")) { if (n++) c_put(&q, ","); c_putf(&q, "{\"do\":\"limit\",\"count\":%llu}", (unsigned long long)c_num(a, "rows", 0)); }
        c_put(&q, "]");
    }
    c_put(&q, "}");
    if (!rc && (r = vcol_blocks((const char *)q.p, q.n, &out, err, sizeof err))) rc = c_say(r, r == VU_E_EXISTS ? "%s (--force replaces it)" : "%s", err);
    if (!rc && !c_quiet) c_json_line(&out);
    free(q.p); free(f.p); free(out.p); wj_free(&d); return rc;
}
static int c_export(CArgs *a) {
    static const char *const dumps[] = {"to", "table", "db", "columns", "where", "rows", "at", "untrusted", "key", "secret-file", "strict", "force", NULL},
        *const texts[] = {"to", "table", "db", "columns", "where", "rows", "at", "untrusted", "key", "secret-file", "escape", "force", NULL},
        *const graphs[] = {"to", "table", "db", "columns", "rows", "row", "names", "nodes", "directed", "undirected", "strict", "at", "untrusted", "key", "secret-file", "force", NULL},
        *const looks[] = {"to", "table", "columns", "rows", "sheet", "formats", "cut", "force", NULL},
        *const books[] = {"to", "table", "db", "columns", "where", "rows", "at", "untrusted", "key", "secret-file", "cut", "force", NULL},
        *const files[] = {"to", "table", "db", "columns", "where", "rows", "at", "untrusted", "key", "secret-file", "force", NULL};
    char err[1024] = "";
    const char *src = a->pos[0], *dst = a->n > 1 ? a->pos[1] : "-", *to = c_opt(a, "to");
    int rc, r, dump = c_dump_kind(to), kind = c_input_kind(dst, to);
    if (dump > 0) {
        if (!strcmp(dst, "-")) return c_usage("a dump needs the name of a new file or folder");
        return (rc = c_only(a, "a dump", dumps)) ? rc : c_export_dump(a, dump, dst);
    }
    const int format = kind == CI_FILE ? w5_file_format(to, to ? NULL : dst) : W5FILE_NONE;
    if (to && kind == CI_AUTO) return c_usage("--to %s: csv, jsonl, xlsx, vcol, " C_FILES ", dot, edges, nodes, parents, postgres, mysql, sqlite, mongo or redis", to);
    if (kind == CI_AUTO) { if (strcmp(dst, "-")) return c_usage("%s: as what? --to csv, jsonl, xlsx, vcol, " C_FILES ", dot, edges, nodes, parents, postgres, mysql, sqlite, mongo or redis", dst); kind = CI_CSV; }
    if (c_has(a, "sheet") || c_has(a, "formats")) {
        if (kind != CI_EXCEL) return c_usage("--sheet and --formats are for a file of Excel");
        if ((rc = c_only(a, "a file of Excel with formats", looks))) return rc;
        return !strcmp(dst, "-") || c_file ? c_usage("a file of Excel with formats needs a name") : c_export_looks(a, src, dst);
    }
    CTabs t;
    if ((rc = c_only(a, format ? "trees and graphs" : kind == CI_VCOL ? "a .vcol file" : kind == CI_EXCEL ? "a file of Excel" : "CSV and JSON lines", format ? graphs : kind == CI_VCOL ? files : kind == CI_EXCEL ? books : texts))) return rc;
    if (kind == CI_EXCEL && !strcmp(dst, "-") && !c_file) return c_usage("a file of Excel needs a name");
    if (kind == CI_EXCEL && !strchr(src, '@') && (vdb_is(c_path(src)) == 1 || c_lists(c_path(src))) && (!c_opt(a, "table") || strchr(c_opt(a, "table"), ','))) {      /* several tables: each one a sheet */
        static const char *const one[] = {"where", "at", "untrusted", "key", "secret-file"};
        VdbExcel o; WJBuf j = {NULL, 0, 0}; memset(&o, 0, sizeof o);
        for (size_t k = 0; k < sizeof one / sizeof *one; k++) if (c_has(a, one[k])) return c_usage("--%s is for one table: --table", one[k]);
        CNames n = c_split(c_opt(a, "table")), cols = c_split(c_opt(a, "columns"));
        o.tables = (const char *const *)n.p; o.ntables = n.n; o.columns = (const char *const *)cols.p; o.ncolumns = cols.n; o.limit = c_num(a, "rows", 0); o.database = c_opt(a, "db"); o.cut = c_has(a, "cut"); o.replace = c_has(a, "force");
        r = vdb_excel_out(c_path(src), c_path(dst), &o, &j, err, sizeof err); if (!r && !c_quiet) c_json_line(&j);
        free(j.p); c_names_free(&n); c_names_free(&cols); return r ? c_say(r, r == VU_E_EXISTS ? "%s (--force replaces it)" : "%s", err) : CX_OK;
    }
    if ((rc = c_tables(a, src, &t))) return rc;
    if (kind == CI_VCOL) rc = strcmp(dst, "-") ? c_gather(a, &t, dst) : c_usage("a .vcol file needs a name");
    else if (format && !strcmp(dst, "-")) rc = c_export_file(a, &t, format, c_file ? c_file : stdout);
    else if (kind == CI_EXCEL && !strcmp(dst, "-")) rc = c_export_excel(a, &t, src, c_file);
    else if (!strcmp(dst, "-")) rc = c_export_text(a, &t, kind == CI_JSONL, c_file ? c_file : stdout);
    else {                                                             /* it appears under its name when it is whole */
        VuStage g;
        if ((r = vu_stage_open(c_path(dst), &g, err, sizeof err))) rc = c_say(r, "%s", err);
        else {
            FILE *f = v9_fopen(g.tmp, "wb");
            if (!f) rc = c_say(vu_classify(errno, NULL), "%s: %s", g.tmp, strerror(errno));
            else { rc = format ? c_export_file(a, &t, format, f) : kind == CI_EXCEL ? c_export_excel(a, &t, src, f) : c_export_text(a, &t, kind == CI_JSONL, f); int bad = ferror(f); if ((fclose(f) || bad) && !rc) rc = c_say(VU_E_IO, "%s: it cannot be written", dst); }
            if (rc) vu_stage_abort(&g);
            else if ((r = vu_stage_commit(&g, c_has(a, "force") ? VU_REPLACE : VU_CREATE, NULL, err, sizeof err))) rc = c_say(r, r == VU_E_EXISTS ? "%s (--force replaces it)" : "%s", err);
        }
    }
    c_tabs_free(&t);
    return rc;
}
