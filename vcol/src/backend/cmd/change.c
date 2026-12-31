/* change.c: append set rm mv cp merge split touch. rm works on what is inside a file; it never takes the file itself away */

/* ================================================================ rows from outside */

enum { CI_AUTO, CI_CSV, CI_JSONL, CI_VCOL, CI_FILE, CI_EXCEL };                 /* FILE: trees or graphs of another program */
static int c_ends(const char *s, const char *end) { size_t n = strlen(s), m = strlen(end); return n >= m && !v9_strcasecmp(s + n - m, end); }
static int c_input_kind(const char *path, const char *from) {
    const char *s = from ? from : path;
    if (!strcmp(s, "csv") || c_ends(s, ".csv")) return CI_CSV;
    if (!strcmp(s, "jsonl") || !strcmp(s, "json") || c_ends(s, ".jsonl") || c_ends(s, ".ndjson")) return CI_JSONL;
    if (!strcmp(s, "vcol") || c_ends(s, ".vcol")) return CI_VCOL;
    if (!strcmp(s, "xlsx") || c_ends(s, ".xlsx") || c_ends(s, ".xlsm")) return CI_EXCEL;
    return w5_file_format(from, from ? NULL : path) ? CI_FILE : CI_AUTO;
}
/* standard input as a file: the readers want to look at it twice. The name is new and nobody else can read it; the caller removes it */
static int c_stdin_file(char **out, int *kind) {
    char *dir;
#ifdef _WIN32
    char t[MAX_PATH + 1];
    DWORD len = GetTempPathA(sizeof t, t);
    dir = len && len < sizeof t ? c_dup(t, len) : c_dup(".\\", 2);
#else
    const char *e = getenv("TMPDIR");
    e = e && *e ? e : "/tmp";
    dir = c_dup(e, strlen(e));
#endif
    uint64_t r;
    if (v9_random64(&r)) { free(dir); return c_say(VU_E_OTHER, "the system gives no random numbers"); }
    char *p = (char *)c_get(strlen(dir) + 40), *buf = (char *)c_get(1 << 16);
    sprintf(p, "%s/vcol-%016llx.in", dir, (unsigned long long)r);
    free(dir); { extern void vos_made(const char *path); vos_made(p); }      /* utils/os/made.c: a killed program leaves nothing for good */
    int fd = v9_open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600), rc = CX_OK, seen = 0;
    if (fd < 0) { rc = c_say(vu_classify(errno, NULL), "%s: %s", p, strerror(errno)); free(p); free(buf); return rc; }
    size_t n;
    while (!rc && (n = fread(buf, 1, 1 << 16, stdin)) > 0) {
        for (size_t k = 0; !seen && k < n; k++) if (buf[k] != ' ' && buf[k] != '\n' && buf[k] != '\r' && buf[k] != '\t') { seen = 1; if (*kind == CI_AUTO) *kind = buf[k] == '{' ? CI_JSONL : CI_CSV; }
        for (size_t at = 0; at < n && !rc;) { int64_t w = v9_write(fd, buf + at, n - at); if (w > 0) at += (size_t)w; else if (w == 0 || errno != EINTR) rc = c_say(vu_classify(errno, NULL), "%s: %s", p, strerror(errno)); }
    }
    if (!rc && ferror(stdin)) rc = c_say(VU_E_IO, "standard input cannot be read");
    v9_close_fd(fd); free(buf);
    if (rc) { v9_unlink(p); free(p); return rc; }
    *out = p;
    return CX_OK;
}
/* --names source=from,target=to,.. and the other options for trees and graphs. names holds the texts */
#define C_FILES "graphml, node-link, mtx, nested, newick, nexus, objects (or pickle, marshal, java, v8, gob)"
static int c_file_opt(const CArgs *a, W5FileOpt *o, CNames *names) {
    const struct { const char *word; const char **to; } role[] = {{"id", &o->id}, {"source", &o->source}, {"target", &o->target}, {"parent", &o->parent}, {"nodes", &o->nodes}, {"edges", &o->edges}, {"children", &o->children}, {"weight", &o->weight}, {"name", &o->name}, {"length", &o->length}};
    memset(o, 0, sizeof *o);
    *names = c_split(c_opt(a, "names"));
    o->strict = c_has(a, "strict"); o->directed = c_has(a, "directed") ? 1 : c_has(a, "undirected") ? -1 : 0;
    if (c_has(a, "directed") && c_has(a, "undirected")) return c_usage("--directed or --undirected");
    for (uint32_t k = 0; k < names->n; k++) {
        char *eq = strchr(names->p[k], '=');
        size_t z = 0;
        if (eq) *eq = 0;
        while (z < sizeof role / sizeof *role && strcmp(names->p[k], role[z].word)) z++;
        if (!eq || !eq[1] || z == sizeof role / sizeof *role) return c_usage("--names ROLE=NAME,..: the roles are id, source, target, parent, nodes, edges, children, weight, name, length");
        *role[z].to = eq + 1;
    }
    return CX_OK;
}
static void c_notes(char *notes) { for (char *p = notes, *e; p && *p; p = e + 1) { if (!(e = strchr(p, '\n'))) break; *e = 0; c_note("%s", p); } free(notes); }
static int c_load(const char *path, const char *from, VuBatch *b, const CArgs *a);
/* a file of trees or graphs, one row for each; tables of edges or parents: one row */
static int c_load_file(const char *path, const char *shown, int format, VuBatch *b, const CArgs *a) {
    static W5In in[2];                                                 /* the columns of the batch: only one of this sort is open at a time */
    char err[512] = "", *notes = NULL;
    W5FileOpt o; CNames names;
    int rc = c_file_opt(a, &o, &names);
    if (!rc && (format == W5FILE_EDGES || format == W5FILE_PARENTS)) {
        const char *also = format == W5FILE_EDGES ? c_opt(a, "nodes") : NULL;
        VuBatch t, n;
        memset(&n, 0, sizeof n);
        const char *form = c_input_kind(path, NULL) == CI_JSONL ? "jsonl" : "csv";
        if (!(rc = c_load(path, form, &t, NULL))) {
            if (!also || !(rc = c_load(also, c_input_kind(also, NULL) == CI_JSONL ? "jsonl" : "csv", &n, NULL))) {
                W5In x;
                if (format == W5FILE_EDGES ? w5_graph_of_tables(t.in, t.n, also ? n.in : NULL, n.n, &o, &x, &t.keep, err, sizeof err) : w5_tree_of_table(t.in, t.n, &o, &x, &t.keep, err, sizeof err)) rc = c_say(VU_E_DATA, "%s: %s", shown, err);
                else {                                                 /* its own copy: the tables go */
                    b->in = in;
                    if (w5b_copy(&x, b->in, &b->keep, err, sizeof err)) { rc = c_w5(err); b->in = NULL; }
                    else { b->n = 1; b->in[0].name = (const uint8_t *)(format == W5FILE_EDGES ? "graph" : "tree"); b->in[0].name_len = format == W5FILE_EDGES ? 5 : 4; }
                }
            }
            vu_batch_free(&t); vu_batch_free(&n);
        }
    } else if (!rc && format != W5FILE_NONE) {
        WJBuf text = {NULL, 0, 0};
        if (!(rc = c_slurp(path, UINT64_MAX, &text))) {
            const int r = w5_graph_parse(format, text.p, text.n, &o, in, &b->n, &b->keep, &notes, err, sizeof err);
            if (r) { rc = c_say(VU_E_DATA, "%s: %s", shown, err); } else b->in = in;
            c_notes(notes);
        }
        free(text.p);
    }
    c_names_free(&names);
    return rc;
}
/* CSV, JSON lines, or trees and graphs, whole, as one batch */
static int c_load(const char *path, const char *from, VuBatch *b, const CArgs *a) {
    char err[512] = "", *own = NULL;
    int kind = c_input_kind(strcmp(path, "-") ? path : "", from), rc = CX_OK;
    memset(b, 0, sizeof *b);
    if (from && kind != CI_CSV && kind != CI_JSONL && kind != CI_FILE && kind != CI_EXCEL) return c_usage("--from %s: csv, jsonl, xlsx, " C_FILES ", edges or parents", from);
    if (!strcmp(path, "-")) { if ((rc = c_stdin_file(&own, &kind))) return rc; if (kind == CI_AUTO) kind = CI_CSV; }
    if (kind == CI_AUTO) return c_usage("%s: what is it? --from csv or --from jsonl", path);
    const char *p = own ? own : c_path(path);
    if (kind == CI_FILE) {
        rc = c_load_file(p, path, w5_file_format(from, from ? NULL : path), b, a);
        if (own) { v9_unlink(own); free(own); }
        if (rc) vu_batch_free(b); else b->rows = b->n ? b->in[0].rows : 0;
        return rc;
    }
    W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = a ? c_opt(a, "sheet") : NULL; how.no_names = a && c_has(a, "no-names");
    if (kind != CI_EXCEL && (how.sheet || how.no_names)) { if (own) { v9_unlink(own); free(own); } return c_usage("--sheet and --no-names are for files of Excel"); }
    int r = kind == CI_EXCEL ? w5_read_xlsx(p, &how, &b->in, &b->n, &b->keep, err, sizeof err) : kind == CI_CSV ? w5_read_csv(p, &b->in, &b->n, &b->keep, err, sizeof err) : w5_read_jsonl(p, &b->in, &b->n, &b->keep, err, sizeof err);
    if (own) { v9_unlink(own); free(own); }
    if (r < 0) { rc = c_w5(err); vu_batch_free(b); return rc; }
    b->rows = b->n ? b->in[0].rows : 0;
    if (how.errors) c_note("%s of the sheet had an error like #N/A: nulls now", c_n(how.errors, "cell"));
    return CX_OK;
}
/* --types: some columns get the type that is asked for */
static int c_types(VuBatch *b, const char *types) {
    char err[512] = "";
    CNames n = c_split(types);
    VuSchema s;
    int rc = CX_OK, r;
    memset(&s, 0, sizeof s);
    for (uint32_t c = 0; c < n.n && !rc; c++) {
        char *eq = strrchr(n.p[c], '='), *places = eq ? strchr(eq, ':') : NULL;
        uint64_t x = 0;
        uint32_t k = 0;
        const int list = eq && !strncmp(eq + 1, "enum:", 5);              /* its names follow: enum:open|paid */
        if (eq && !strcmp(eq + 1, "struct")) { rc = c_usage("--types: '%s': the fields of a struct cannot be said here; rows for a table that has the struct fit without --types", n.p[c]); break; }
        if (!eq || !eq[1] || !strcmp(eq + 1, "enum") || (places && !list && c_number(places + 1, &x)) || x > (eq && !strncmp(eq + 1, "bytes:", 6) ? INT32_MAX : 1000u)) { rc = c_usage("--types COLUMN=TYPE,..: '%s'", n.p[c]); break; }
        *eq = 0; if (places) *places = 0;
        char *one = list ? places + 1 : NULL;
        while (k < b->n && (b->in[k].name_len != strlen(n.p[c]) || memcmp(b->in[k].name, n.p[c], b->in[k].name_len))) k++;
        if (k == b->n) rc = c_say(VU_E_SCHEMA, "--types: there is no column '%s'", n.p[c]);
        else if (vu_schema_find(&s, n.p[c], strlen(n.p[c])) >= 0) rc = c_usage("--types: '%s' is there twice", n.p[c]);
        else if (!strcmp(eq + 1, "date") && !places) (void)vu_schema_add(&s, n.p[c], "datetime", 3, 1);
        else if (vu_schema_add(&s, n.p[c], eq + 1, places || strcmp(eq + 1, "datetime") ? (int)x : 8, 1)) rc = c_usage("--types: there is no type '%s'", eq + 1);
        else if (one || !strcmp(eq + 1, "bytes") || !strcmp(eq + 1, "complex") || !strcmp(eq + 1, "fraction")) {      /* complex:4 = two f4, fraction:8, bytes:16 */
            WJBuf f = {NULL, 0, 0};
            if (one) {
                c_put(&f, "{\"names\":[");
                for (char *z = one, *e; z; z = e) { if ((e = strchr(z, '|'))) *e++ = 0; if (z != one) c_put(&f, ","); wj_quote((const uint8_t *)z, strlen(z), 1, &f); }
                c_put(&f, "]}");
            } else if (eq[1] == 'b') { if (x) c_putf(&f, "{\"size\":%llu}", (unsigned long long)x); else c_put(&f, "{}"); }
            else c_putf(&f, "{\"of\":\"%c%llu\"}", eq[1] == 'c' ? 'f' : 'u', (unsigned long long)(places ? x : 8));
            s.f[s.n - 1].form = c_dup((const char *)f.p, (size_t)f.n);
            free(f.p);
        }
    }
    if (!rc && s.n) {
        VuBatch t = *b;                                                /* only these columns */
        t.in = (W5In *)c_get(s.n * sizeof *t.in); t.n = s.n;
        W5In *own = t.in;
        for (uint32_t k = 0; k < b->n; k++) { int64_t z = vu_schema_find(&s, (const char *)b->in[k].name, b->in[k].name_len); if (z >= 0) t.in[z] = b->in[k]; }
        if ((r = vu_coerce(&t, &s, 0, VU_BAD_FAIL, NULL, NULL, err, sizeof err))) rc = c_say(r, "%s", err);
        b->keep = t.keep;                                              /* it has grown */
        for (uint32_t k = 0; !rc && k < b->n; k++) {
            int64_t z = vu_schema_find(&s, (const char *)b->in[k].name, b->in[k].name_len);
            if (z < 0) continue;
            const uint8_t *name = b->in[k].name;                       /* that of t belongs to the schema */
            b->in[k] = t.in[z]; b->in[k].name = name;
        }
        free(own);
    }
    vu_schema_free(&s); c_names_free(&n);
    return rc;
}
/* the types that the table has. every: a column that is not given becomes nulls; else it is left out, and a database fills in its default */
static int c_fit(const char *address, VuBatch *b, int every) {
    char err[512] = "";
    VuSchema s;
    memset(&s, 0, sizeof s);
    int r = vu_schema_read(address, &s, err, sizeof err);
    if (!r) {
        VuSchema q = s;
        q.f = (VuField *)c_get((s.n + 1) * sizeof *q.f); q.n = 0;
        for (uint32_t k = 0; k < s.n; k++) {
            int there = every;
            for (uint32_t c = 0; !there && c < b->n; c++) there = b->in[c].name_len == s.f[k].name_len && !memcmp(b->in[c].name, s.f[k].name, s.f[k].name_len);
            if (there) { q.f[q.n] = s.f[k]; q.f[q.n++].nullable = 1; }
        }
        r = vu_coerce(b, &q, 1, VU_BAD_FAIL, NULL, NULL, err, sizeof err);
        free(q.f);                                                     /* the names are those of s */
    }
    vu_schema_free(&s);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_made(uint64_t v) { if (v) c_note("version %llu", (unsigned long long)v); return CX_OK; }

static char *c_table_of(const char *file, const char *address, char **db);
static int c_append(CArgs *a) {
    char *at, err[512] = "";
    uint64_t made, rows = 0;
    int rc = c_table(a, a->pos[0], &at), db = vdb_is(c_path(a->pos[0])) == 1;
    if (rc) return rc;
    if (vu_exists(c_path(a->pos[0])) <= 0) { free(at); return c_say(VU_E_NOTFOUND, "%s: there is no such file. vcol import makes one", a->pos[0]); }
    static const char *const in[] = {"-"};
    const char *const *src = a->n > 1 ? a->pos + 1 : in;
    W5Write w = c_write(a, &made);
    for (uint32_t k = 0; !rc && k < (a->n > 1 ? a->n - 1 : 1); k++) {
        VuWriteOpt o;
        VuWriter *q = NULL;
        VuBatch b;
        int r = 0;
        memset(&o, 0, sizeof o);
        o.mode = c_has(a, "key") ? VU_UPSERT : VU_APPEND; o.key = c_opt(a, "key"); o.w = &w;
        if (c_input_kind(src[k], c_opt(a, "from")) == CI_VCOL) {
            VuMetrics m;
            const char *one[1] = {c_path(src[k])};
            memset(&m, 0, sizeof m);
            VuReadOpt ro;                                              /* i4 of the table takes i1 of the file, when every value fits */
            VuSchema want;
            memset(&ro, 0, sizeof ro); memset(&want, 0, sizeof want);
            if ((r = vu_schema_read(at, &want, err, sizeof err))) { rc = c_say(r, "%s", err); continue; }
            for (uint32_t q = 0; q < want.n; q++) want.f[q].nullable = 1;
            if (want.n) { ro.schema = &want; ro.extra = 1; }
            r = vu_merge(one, 1, at, &ro, &o, &m, err, sizeof err);
            vu_schema_free(&want);
            if (r) rc = c_say(r, "%s: %s", src[k], err); else rows += m.rows_out;
            continue;
        }
        if ((rc = c_load(src[k], c_opt(a, "from"), &b, a))) break;
        if (db) {                                                /* through the rules: what is left out gets its default */
            char *use, *name = c_table_of(a->pos[0], at, &use);
            VuSchema said;
            int declared = !c_norows || (!vu_schema_read(at, &said, err, sizeof err) && said.n);      /* a table that nobody described takes the types of its first rows */
            if (c_norows) vu_schema_free(&said);
            if ((!declared || !(rc = c_fit(at, &b, 0))) && b.rows) {
                W5Op op;
                memset(&op, 0, sizeof op);
                op.op = o.key ? W5OP_UPSERT : W5OP_APPEND; op.in = b.in; op.ncols = b.n; op.key = o.key;
                Vdb *d = c_db(a->pos[0], 0, &rc);
                if (d && c_keeps(a)) vdb_keep(d, &w);
                if (d) { if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_change(d, name, &op, 1, err, sizeof err))) rc = c_say(r, "%s: %s", src[k], err); else rows += b.rows; rc = c_db_close(d, rc); }
            }
            free(name); free(use); vu_batch_free(&b);
            continue;
        }
        if (!(rc = c_fit(at, &b, !db)) && b.rows) {
            r = vu_writer_open(at, &o, &q, err, sizeof err);
            if (!r && (r = vu_writer_push(q, &b, err, sizeof err))) { vu_writer_abort(q); q = NULL; }
            if (!r) r = vu_writer_finish(q, NULL, err, sizeof err);
            if (r) rc = c_say(r, "%s: %s", src[k], err); else rows += b.rows;
        }
        vu_batch_free(&b);
    }
    if (rows) c_note("%s", c_n(rows, "row"));
    if (rc && rows) c_note("the files before the one that failed are in");
    free(at);
    return rc ? rc : c_made(made);
}

/* ================================================================ rows that are there: set, rm */

static int c_pick(const CArgs *a, W5Many *s, const CWhere *w, uint64_t **rows, uint64_t *n) {
    char err[512] = "";
    uint64_t total = w5set_rows(s);
    if (c_has(a, "row")) {
        int rc = c_rows(c_opt(a, "row"), rows, n);
        if (!rc && *n && (*rows)[*n - 1] >= total) { rc = c_say(VU_E_ARG, "row %llu is not there: the table has %llu, from 0 on", (unsigned long long)(*rows)[*n - 1], (unsigned long long)total); free(*rows); *rows = NULL; }
        return rc;
    }
    W5Pred *p;
    int rc = c_preds(s, w, &p);
    if (rc) return rc;
    if (w5set_filter(s, p, w->n, !w->any, rows, n, err, sizeof err)) rc = c_w5(err);
    free(p);
    return rc;
}
static int c_same(const uint64_t *a, uint64_t n, const uint64_t *b, uint64_t m) { return n == m && (!n || !memcmp(a, b, (size_t)n * 8)); }
/* the name of the table in an address, behind its last separator byte */
static char *c_table_of(const char *file, const char *address, char **db) {
    size_t p = strlen(c_path(file));
    const char *d = address + p + 1, *t = strchr(d, address[p]);
    if (db) *db = c_dup(d, (size_t)(t - d));
    return c_dup(t + 1, strlen(t + 1));
}
/* before "are you sure?": what the file does not allow is no question */
static int c_allowed(const char *at, uint32_t need) { char err[512] = ""; const int r = vcol_may(at, need, err, sizeof err); return r ? c_say(r, "%s", err) : 0; }
/* deletes the picked rows (pairs NULL), or gives them values. Who says "yes" says it to these rows: they are looked for again just before the change, and if somebody changed the
 * table meanwhile nothing is done. In a database that happens under the writers' lock. In a plain file there is a moment between the two that no function of the library closes */
static int c_change_rows(CArgs *a, const char *const *pairs, uint32_t np) {
    char *at, err[512] = "";
    CWhere w;
    uint64_t *rows = NULL, n = 0, *now = NULL, m = 0, made;
    int given = (c_has(a, "where") != 0) + (c_has(a, "row") != 0) + (c_has(a, "all") != 0), rc, r = 0, db = vdb_is(c_path(a->pos[0])) == 1;
    if (given != 1) return c_usage("which rows? One of --where, --row and --all");
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    if (c_norows) { c_note("the table has no rows"); free(at); return CX_NONE; }
    if ((rc = c_where(a, &w))) { free(at); return rc; }
    VuBatch b;
    memset(&b, 0, sizeof b);
    W5Many *s = c_open(a, at, &rc);
    if (s) { rc = c_pick(a, s, &w, &rows, &n); w5set_close(s); }
    if (rc) goto out;
    if (!n) { c_note("no rows"); rc = CX_NONE; goto out; }
    if (c_has(a, "dry-run")) { c_note("%s would be %s", c_n(n, "row"), pairs ? "changed" : "deleted"); goto out; }
    if (pairs) {                                                       /* every row the same text, which then becomes the type of the column */
        b.in = (W5In *)c_get((np + 1) * sizeof *b.in); b.n = np; b.rows = n;
        b.keep.p = (void **)c_get((np * 4 + 2) * sizeof(void *)); b.keep.cap = np * 4 + 2; b.keep.p[b.keep.n++] = b.in;
        for (uint32_t k = 0; k < np && !rc; k++) {
            const char *eq = strchr(pairs[k], '=');
            int null = 0;
            if (!eq || eq == pairs[k]) { rc = c_usage("'%s': column=value is meant", pairs[k]); break; }
            size_t nl = (size_t)(eq - pairs[k]), l;
            const char *v = eq + 1;
            if (pairs[k][nl - 1] == ':') { nl--; if (strcmp(v, "null") || !nl) { rc = c_usage("'%s': only null can stand behind :=", pairs[k]); break; } null = 1; v = ""; }
            l = strlen(v);
            if (l && n > (1ull << 32) / l) { rc = c_say(VU_E_LIMIT, "too much text for one change: change fewer rows at a time"); break; }
            char *name = c_dup(pairs[k], nl), *text = (char *)c_get((size_t)(l * n + 1));
            uint64_t *ends = (uint64_t *)c_get((size_t)n * 8);
            uint8_t *valid = null ? (uint8_t *)c_get((size_t)n) : NULL;      /* all 0 */
            for (uint64_t q = 0; q < n; q++) { memcpy(text + l * q, v, l); ends[q] = l * (q + 1); }
            b.keep.p[b.keep.n++] = name; b.keep.p[b.keep.n++] = text; b.keep.p[b.keep.n++] = ends;
            if (valid) b.keep.p[b.keep.n++] = valid;
            W5In *i = &b.in[k];
            i->kind = W5I_TEXT; i->name = (const uint8_t *)name; i->name_len = (uint32_t)nl; i->rows = n; i->valid = valid; i->bytes = (const uint8_t *)text; i->ends = ends;
        }
        if (rc || (rc = c_fit(at, &b, 0))) goto out;
    }
    if ((rc = c_allowed(at, pairs ? VCOL_MAY_UPDATE : VCOL_MAY_DELETE))) goto out;
    if ((!pairs || n > 1) && !c_keeps(a) && !c_sure("%s: %s will be %s, and the old values are gone for good (--keep keeps them)", a->pos[0], c_n(n, "row"), pairs ? "changed" : "deleted")) { rc = CX_USAGE; goto out; }
    W5Write opt = c_write(a, &made);
    if (db) {
        char *name, *use;
        Vdb *d = c_db(a->pos[0], 0, &rc);
        if (!d) goto out;
        if (c_keeps(a)) vdb_keep(d, &opt);
        name = c_table_of(a->pos[0], at, &use);
        if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_begin(d, 1, err, sizeof err))) rc = c_say(r, "%s", err);
        else {
            if (!(s = vdb_table(d, name, err, sizeof err))) rc = c_say(*err ? vu_classify(0, err) : VU_E_CONFLICT, "%s", *err ? err : "the table has no rows any more");
            else { rc = c_pick(a, s, &w, &now, &m); w5set_close(s); }
            if (!rc && !c_same(rows, n, now, m)) rc = c_say(VU_E_CONFLICT, "somebody changed the table meanwhile: nothing was done");
            if (!rc) {
                W5Op op;
                memset(&op, 0, sizeof op);
                op.op = pairs ? W5OP_UPDATE : W5OP_DELETE; op.rows = rows; op.nrows = n; op.in = b.in; op.ncols = pairs ? b.n : 0;
                if ((r = vdb_change(d, name, &op, 1, err, sizeof err)) || (r = vdb_commit(d, err, sizeof err))) rc = c_say(r, "%s", err);
            }
        }
        free(name); free(use);
        rc = c_db_close(d, rc);                                       /* rolls back what was not committed */
    } else {
        if ((s = c_open(a, at, &rc))) { rc = c_pick(a, s, &w, &now, &m); w5set_close(s); }
        if (!rc && !c_same(rows, n, now, m)) rc = c_say(VU_E_CONFLICT, "somebody changed the table meanwhile: nothing was done");
        if (!rc) { r = pairs ? w5_update_rows(at, rows, n, b.in, b.n, &opt, err, sizeof err) : w5_delete_rows(at, rows, n, &opt, err, sizeof err); if (r) rc = r < -1 ? c_say(r, "%s", err) : c_w5(err); }
    }
    if (!rc) { c_note("%s %s", c_n(n, "row"), pairs ? "changed" : "deleted"); c_made(made); }
out:
    vu_batch_free(&b); c_where_free(&w);
    free(rows); free(now); free(at);
    return rc;
}
static int c_set(CArgs *a) { return c_change_rows(a, a->pos + 1, a->n - 1); }
static int c_rm(CArgs *a) {
    char err[512] = "", *at;
    int rc, r;
    if (!c_has(a, "drop") && !c_has(a, "columns")) {
        if (!c_has(a, "where") && !c_has(a, "row") && !c_has(a, "all")) return c_usage("what goes? Rows: --where, --row or --all; columns: -c a,b; a table: --drop -t name. The file itself stays: that is what rm of the system is for");
        return c_change_rows(a, NULL, 0);
    }
    if (c_has(a, "where") || c_has(a, "row") || c_has(a, "all") || (c_has(a, "drop") && c_has(a, "columns"))) return c_usage("rows, columns and tables go one after the other");
    if (c_has(a, "drop") && !c_has(a, "table")) return c_usage("which table? --drop -t name");
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    if (c_has(a, "drop") && !strcmp(at, c_path(a->pos[0]))) { free(at); return c_say(VU_E_ARG, "%s holds one table: delete the file instead", a->pos[0]); }
    if (c_has(a, "drop")) {
        char *use, *name = c_table_of(a->pos[0], at, &use);
        if ((rc = c_allowed(at, VCOL_MAY_DELETE))) { }
        else if (!c_sure("%s: table '%s' of database '%s' goes for good, with all its rows and versions", a->pos[0], name, use)) rc = CX_USAGE;
        else {
            Vdb *d = NULL;
            if (vdb_is(c_path(a->pos[0])) != 1) { if ((r = w5file_table_drop(c_path(a->pos[0]), name, err, sizeof err))) rc = c_say(r, "%s", err); }
            else d = c_db(a->pos[0], 0, &rc);
            if (d) {
                if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_drop(d, name, err, sizeof err))) rc = c_say(r, "%s", err);
                rc = c_db_close(d, rc);
            }
        }
        free(name); free(use);
    } else {
        CNames n = c_split(c_opt(a, "columns"));
        uint64_t made;
        W5Write w = c_write(a, &made);
        if (!n.n) rc = c_usage("which columns? -c a,b");
        else if ((rc = c_allowed(at, VCOL_MAY_DELETE))) { }
        else if (!c_keeps(a) && !c_sure("%s: %s will be gone for good (--keep keeps the values)", a->pos[0], c_n(n.n, "column"))) rc = CX_USAGE;
        else if (w5_drop_columns(at, (const char *const *)n.p, n.n, &w, err, sizeof err)) rc = c_w5(err);
        else c_made(made);
        c_names_free(&n);
    }
    free(at);
    return rc;
}
/* mv file old new: a column; with --rename-table a table, with --rename-db a database */
static int c_mv(CArgs *a) {
    char err[512] = "";
    const char *f = a->pos[0], *from = a->pos[1], *to = a->n > 2 ? a->pos[2] : NULL, *db = c_opt(a, "db");
    int rc, r;
    if (a->n == 2) {                                                   /* the file itself */
        if (c_has(a, "rename-table") || c_has(a, "rename-db") || db || c_opt(a, "table")) return c_usage("the old name and the new one are needed");
        return (r = vdb_move(c_path(f), c_path(from), err, sizeof err)) ? c_say(r, "%s", err) : CX_OK;
    }
    if (c_has(a, "rename-table") && !db && c_lists(c_path(f))) return (r = w5file_table_rename(c_path(f), from, to, err, sizeof err)) ? c_say(r, "%s", err) : CX_OK;
    if (c_has(a, "rename-table") || c_has(a, "rename-db")) {
        Vdb *d = c_db(f, 0, &rc);
        if (!d) return rc;
        if ((!c_has(a, "rename-db") && db && (r = vdb_use(d, db, err, sizeof err))) || (r = c_has(a, "rename-db") ? vdb_db_rename(d, from, to, err, sizeof err) : vdb_rename(d, from, to, err, sizeof err))) rc = c_say(r, "%s", err);
        return c_db_close(d, rc);
    }
    char *at;
    if ((rc = c_table(a, f, &at))) return rc;
    if (vdb_is(c_path(f)) == 1) {                                      /* the rules of all tables follow */
        char *use, *name = c_table_of(f, at, &use);
        Vdb *d = c_db(f, 0, &rc);
        if (d) {
            if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_rename_column(d, name, from, to, err, sizeof err))) rc = c_say(r, "%s", err);
            rc = c_db_close(d, rc);
        }
        free(name); free(use);
    } else if (w5_rename_column(at, from, to, err, sizeof err)) rc = c_w5(err);
    free(at);
    return rc;
}

/* ================================================================ whole files */

/* --mask email=hash,phone=last4,name=fixed,note=null -> a mask for each */
static int c_masks(const CArgs *a, VuMask **out, uint32_t *n, WJBuf *key, CNames *l) {
    *out = NULL; *n = 0;
    *l = c_split(c_opt(a, "mask"));
    const char *file = c_opt(a, "mask-key");
    int rc = file ? c_slurp(file, 4096, key) : CX_OK;
    *out = (VuMask *)c_get((l->n + 1) * sizeof **out);
    for (uint32_t k = 0; !rc && k < l->n; k++) {
        char *eq = strrchr(l->p[k], '=');
        VuMask *m = &(*out)[k];
        if (!eq) return c_usage("--mask: '%s': COLUMN=HOW is meant", l->p[k]);
        *eq++ = 0; m->col = l->p[k];
        if (!strcmp(eq, "null")) m->how = VU_MASK_NULL;
        else if (!strcmp(eq, "fixed")) m->how = VU_MASK_FIXED;
        else if (!strcmp(eq, "hash")) { m->how = VU_MASK_HASH; m->key = key->p; m->key_len = key->n; if (!key->n) return c_usage("--mask %s=hash needs --mask-key FILE: hashes without a secret can be guessed", m->col); }
        else if (!strncmp(eq, "last", 4) && eq[4] >= '1' && eq[4] <= '9' && !eq[5]) { m->how = VU_MASK_LAST; m->keep = (uint32_t)(eq[4] - '0'); }
        else return c_usage("--mask: '%s' is none of null, fixed, hash, last1 to last9", eq);
        ++*n;
    }
    return rc;
}
/* tables into a new plain file: all of it appears at once, or nothing does */
static int c_gather(CArgs *a, const CTabs *t, const char *dst) {
    char err[512] = "";
    CWhere w;
    int rc = c_where(a, &w);
    if (rc) return rc;
    CNames cols = c_split(c_opt(a, "columns"));
    VuReadOpt ro;
    VuWriteOpt wo;
    VuMetrics m;
    W5Write opt = c_write(a, NULL);
    memset(&ro, 0, sizeof ro); memset(&wo, 0, sizeof wo); memset(&m, 0, sizeof m);
    ro.cols = (const char *const *)cols.p; ro.ncols = cols.n; ro.tests = w.t; ro.ntests = w.n; ro.match_any = w.any; ro.version = c_num(a, "at", 0);
    opt.versioned = 0;
    if (c_has(a, "optimize")) opt.optimize = (int)c_num(a, "optimize", 1);
    if (c_has(a, "level")) opt.level = (int)c_num(a, "level", 3);
    opt.safe = c_has(a, "safe"); opt.hashes = c_has(a, "hashes");
    wo.mode = c_has(a, "force") ? VU_REPLACE : VU_CREATE; wo.w = &opt;
    VuMask *mask;
    WJBuf key = {NULL, 0, 0};
    CNames masked = {NULL, 0};
    CSafe safe;
    if ((rc = c_safe(a, &safe))) { mask = NULL; goto out; }
    c_safe_read(&safe, &ro);
    if (c_has(a, "rows") && !(ro.most = c_num(a, "rows", 0))) { mask = NULL; rc = c_usage("--rows: at least 1"); goto out; }
    if ((rc = c_masks(a, &mask, &wo.nmasks, &key, &masked))) goto out;
    wo.masks = mask;
    int r = vu_merge((const char *const *)t->p, t->n, c_path(dst), &ro, &wo, &m, err, sizeof err);
    if (r) rc = c_say(r, r == VU_E_EXISTS ? "%s (--force replaces it)" : "%s", err); else c_note("%s", c_n(m.rows_out, "row"));
out:
    c_safe_done(&safe);
    if (key.p) memset(key.p, 0, (size_t)key.n);
    free(mask); free(key.p); c_names_free(&masked);
    c_names_free(&cols); c_where_free(&w);
    return rc;
}
static int c_cp(CArgs *a) {
    char err[512] = "";
    const char *src = a->pos[0], *dst = a->pos[1];
    int r;
    static const char *const part[] = {"table", "db", "columns", "where", "at", "optimize", "level", "safe", "hashes", "lepton", "mask", "mask-key", "untrusted", "key", "secret-file"};      /* with any of them it is written again, and what it is read with counts */
    for (size_t k = 0; k < sizeof part / sizeof *part; k++) if (c_has(a, part[k])) {
        CTabs t;
        int rc = c_tables(a, src, &t);
        if (!rc) rc = c_gather(a, &t, dst);
        c_tabs_free(&t);
        return rc;
    }
    if (vdb_is(c_path(src)) == 1) {                                    /* with what is in its WAL */
        if (c_has(a, "force")) return c_usage("--force does not go with a whole database: choose a new name");
        r = vdb_backup(c_path(src), c_path(dst), err, sizeof err);
    } else r = vu_copy(c_path(src), c_path(dst), c_has(a, "force") ? VU_REPLACE : VU_CREATE, err, sizeof err);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_merge(CArgs *a) {
    CTabs t = {NULL, 0};
    int rc = CX_OK;
    for (uint32_t k = 1; !rc && k < a->n; k++) {
        CTabs one;
        if ((rc = c_tables(a, a->pos[k], &one))) break;
        for (uint32_t q = 0; q < one.n; q++) c_tabs_add(&t, c_dup(one.p[q], strlen(one.p[q])));
        c_tabs_free(&one);
    }
    if (!rc) rc = c_gather(a, &t, a->pos[0]);
    c_tabs_free(&t);
    return rc;
}
static int c_split_cmd(CArgs *a) {
    char *at, err[512] = "";
    uint32_t parts = 0;
    uint64_t rows = c_num(a, "rows", 0);
    if (!rows) return c_usage("how many rows in a part? -n 1000000");
    int rc = c_table(a, a->pos[0], &at), r;
    if (rc) return rc;
    if ((r = vu_split(at, c_path(a->pos[1]), rows, NULL, NULL, &parts, err, sizeof err))) rc = c_say(r, "%s", err); else c_note("%s, %s-00000.vcol and on", c_n(parts, "file"), a->pos[1]);
    free(at);
    return rc;
}
static int c_touch(CArgs *a) {
    char err[512] = "";
    for (uint32_t k = 0; k < a->n; k++) { int r = vu_touch(c_path(a->pos[k]), err, sizeof err); if (r) return c_say(r, "%s", err); }
    return CX_OK;
}
