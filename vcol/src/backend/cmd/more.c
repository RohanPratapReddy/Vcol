/* more.c: paste get sum rules note scope dataset */

/* the columns of CSV or JSON lines beside those that are there, row by row */
static int c_paste(CArgs *a) {
    char *at, err[512] = "";
    VuBatch b;
    uint64_t made;
    int rc = c_load(a->pos[1], c_opt(a, "from"), &b, a);
    if (rc) return rc;
    if (!(rc = c_table(a, a->pos[0], &at))) {
        W5Write w = c_write(a, &made);
        if (w5_append_columns(at, b.in, b.n, &w, NULL, err, sizeof err)) rc = c_w5(err); else { c_note("%s", c_n(b.n, "column")); c_made(made); }
        free(at);
    }
    vu_batch_free(&b);
    return rc;
}
/* one value as it is, in pieces: a file, a text or a document, however long */
static int c_get_cmd(CArgs *a) {
    char *at, err[512] = "";
    uint64_t size = 0, row;
    int rc;
    const char *col = c_opt(a, "columns"), *r = c_opt(a, "row");
    if (!col || !r || c_number(r, &row)) return c_usage("which value? -c COLUMN --row N, the first row is 0");
    if ((rc = c_table(a, a->pos[0], &at))) return rc;
    W5Many *s = c_open(a, at, &rc);
    free(at);
    if (!s) return rc;
    FILE *f = c_file ? c_file : stdout;
    int64_t c = w5set_find_col(s, (const uint8_t *)col, (uint32_t)strlen(col)), n = 0;
    W5Blob *b = NULL;
    if (c < 0) rc = c_say(VU_E_SCHEMA, "there is no column '%s'", col);
    else if (row >= w5set_rows(s)) rc = c_say(VU_E_ARG, "row %llu is not there: the table has %llu, from 0 on", (unsigned long long)row, (unsigned long long)w5set_rows(s));
    else {
        int e = w5blob_open(s, (uint32_t)c, row, &b, &size, err, sizeof err);
        if (e < 0) rc = c_w5(err);
        else if (e) { c_note("null"); rc = CX_NONE; }
        else {
            uint8_t *t = (uint8_t *)c_get(1 << 20);
            int tty = c_tty(f);
            c_stoppable = 1;
            while (!c_stop && (n = w5blob_read(b, t, 1 << 20, err, sizeof err)) > 0) {
                if (tty) { WJBuf o = {NULL, 0, 0}; for (int64_t k = 0, from = 0; k <= n; k++) if (k == n || t[k] == '\n') { if (from) c_put(&o, "\n"); c_clean(t + from, (uint64_t)(k - from), 0, &o); from = k + 1; } fwrite(o.p, 1, (size_t)o.n, f); free(o.p); }
                else if (fwrite(t, 1, (size_t)n, f) != (size_t)n) break;
            }
            c_stoppable = 0;
            if (tty) fputc('\n', f);
            if (n < 0 || c_stop) rc = c_stop ? c_say(VU_E_OTHER, "stopped") : c_w5(err);
            w5blob_close(b); free(t);
        }
    }
    w5set_close(s);
    return rc;
}
/* SHA-256 in the form of sha256sum, and the other way round with --check */
static int c_sum(CArgs *a) {
    char err[512] = "", hex[65];
    int rc = CX_OK, r, bad = 0;
    FILE *f = c_file ? c_file : stdout;
    for (uint32_t k = 0; !rc && k < a->n; k++) {
        c_slice_file(a, 0, k);
        if (!c_has(a, "check")) { if ((r = vu_digest(c_path(a->pos[k]), hex, NULL, err, sizeof err))) rc = c_say(r, "%s", err); else fprintf(f, "%s  %s\n", hex, a->pos[k]); continue; }
        WJBuf b = {NULL, 0, 0};
        if ((rc = c_slurp(a->pos[k], 64ull << 20, &b))) { free(b.p); break; }
        wjb_put(&b, "", 1);
        for (char *s = (char *)b.p, *e; *s; s = e) {
            e = s + strcspn(s, "\n");
            if (*e) *e++ = 0;
            size_t n = strlen(s);
            if (n && s[n - 1] == '\r') s[--n] = 0;
            if (!n) continue;
            if (n < 67 || s[64] != ' ' || strspn(s, "0123456789abcdefABCDEF") != 64) { rc = c_say(VU_E_DATA, "%s: '%.40s' is no line of a list of sums", a->pos[k], s); break; }
            s[64] = 0;
            r = vu_check_digest(c_path(s + 66), s, err, sizeof err);
            if (r) bad = 1;
            fprintf(f, "%s: %s\n", s + 66, !r ? "good" : r == VU_E_CORRUPT ? "DIFFERENT" : err);
        }
        free(b.p);
    }
    return rc ? rc : bad ? CX_NONE : CX_OK;
}

/* ================================================================ the rules of a table, and the notes beside a file */

/* the text behind the file name, or --file. 0: none was given */
static int c_text_given(const CArgs *a, WJBuf *b, int *rc) {
    const char *file = c_opt(a, "file");
    *rc = CX_OK;
    if (file && a->n > 1) { *rc = c_usage("a text, or --file: not both"); return 0; }
    if (a->n > 1) c_put(b, a->pos[1]); else if (!file) return 0; else if ((*rc = c_slurp(file, 64ull << 20, b))) return 0;
    wjb_put(b, "", 1); b->n--;
    return 1;
}
static Vdb *c_db_of(const CArgs *a, char **table, int write, int *rc) {      /* the database of -t, in use */
    char *at, *use, err[512] = "";
    if (vdb_is(c_path(a->pos[0])) != 1) { Vdb *d = c_db(a->pos[0], 1, rc); if (d) c_db_close(d, 0); return NULL; }      /* says why not */
    if ((*rc = c_table(a, a->pos[0], &at))) return NULL;
    *table = c_table_of(a->pos[0], at, &use);
    Vdb *d = c_db(a->pos[0], !write, rc);
    int r = d ? vdb_use(d, use, err, sizeof err) : 0;
    if (r) { *rc = c_db_close(d, c_say(r, "%s", err)); d = NULL; }
    if (!d) { free(*table); *table = NULL; }
    free(use); free(at);
    return d;
}
static int c_rules(CArgs *a) {
    char *table = NULL, err[512] = "";
    WJBuf b = {NULL, 0, 0};
    int rc, r, set = c_text_given(a, &b, &rc);
    Vdb *d = rc ? NULL : c_db_of(a, &table, set, &rc);
    if (d) {
        VdbBlock now, next;
        if ((r = vdb_block(d, table, &now, err, sizeof err))) rc = c_say(r, "%s", err);
        else {
            next = now;
            if (set) { next.body = (char *)b.p; next.len = b.n; if ((r = vdb_alter(d, table, &next, now.version, err, sizeof err))) rc = c_say(r, "%s", err); }
            else { WJBuf o = {(uint8_t *)now.body, now.len, now.len}; if (o.n) c_json_line(&o); else fputs("{}\n", c_file ? c_file : stdout); }
            vdb_block_free(&now);
        }
        rc = c_db_close(d, rc);
    }
    free(table); free(b.p);
    return rc;
}
static int c_note_cmd(CArgs *a) {
    char *table = NULL, err[512] = "";
    WJBuf b = {NULL, 0, 0};
    int rc, r, stale = 0, set = c_text_given(a, &b, &rc), none = c_has(a, "remove");
    if (!rc && set && none) rc = c_usage("a note, or --remove: not both");
    Vdb *d = NULL;
    if (!rc && c_has(a, "table")) d = c_db_of(a, &table, set || none, &rc);
    else if (!rc && (d = c_db(a->pos[0], !(set || none), &rc)) && c_opt(a, "db") && (r = vdb_use(d, c_opt(a, "db"), err, sizeof err))) rc = c_say(r, "%s", err);
    if (d) {
        if (!rc && (set || none)) { if ((r = vdb_note_set(d, table, none ? NULL : (const char *)b.p, err, sizeof err))) rc = c_say(r, "%s", err); }
        else if (!rc) {
            r = vdb_note_get(d, table, &b, &stale, err, sizeof err);
            if (r < 0) rc = c_say(r, "%s", err);
            else if (!r) rc = CX_NONE;
            else { c_json_line(&b); if (stale) c_note("the rules of the table changed after this was written"); }
        }
        rc = c_db_close(d, rc);
    }
    free(table); free(b.p);
    return rc;
}

/* ================================================================ scopes: parts of a table that are kept as versions of their own */

static int c_scope(CArgs *a) {
    char *at, err[512] = "";
    const char *name = a->n > 1 ? a->pos[1] : NULL;
    int rc = c_table(a, a->pos[0], &at);
    if (rc) return rc;
    if (!name) { WJBuf b = {NULL, 0, 0}; if (w5_scopes(at, &b, err, sizeof err)) rc = c_w5(err); else c_json_line(&b); free(b.p); free(at); return rc; }
    if (c_has(a, "drop")) { if (w5_scope_drop(at, name, err, sizeof err)) rc = c_w5(err); free(at); return rc; }
    CWhere w;
    if ((rc = c_where(a, &w))) { free(at); return rc; }
    CNames cols = c_split(c_opt(a, "columns"));
    uint64_t *rows = NULL, *ids = NULL, n = 0;
    W5ScopeTest *t = (W5ScopeTest *)c_get((w.n + 1) * sizeof *t);
    for (uint32_t k = 0; k < w.n; k++) t[k] = (W5ScopeTest){w.t[k].col, (uint8_t)w.t[k].op, (const uint8_t *)w.t[k].val, w.t[k].val ? strlen(w.t[k].val) : 0, (const uint8_t *)w.t[k].val2, w.t[k].val2 ? strlen(w.t[k].val2) : 0};
    if (w.any) rc = c_usage("a scope joins its conditions with 'and'");
    else if (!cols.n && !w.n && !c_has(a, "row")) rc = c_usage("which part? -c COLUMNS, -w CONDITION or --row N,M");
    else if (c_has(a, "row") && !(rc = c_rows(c_opt(a, "row"), &rows, &n))) {      /* a scope wants the ids of rows, which stay when others are deleted */
        W5Many *s = c_open(a, at, &rc);
        ids = (uint64_t *)c_get((size_t)(n + 1) * 8);
        for (uint64_t k = 0; s && !rc && k < n; k++) if (rows[k] >= w5set_rows(s)) rc = c_say(VU_E_ARG, "row %llu is not there", (unsigned long long)rows[k]); else if (w5set_row_ids(s, rows[k], 1, &ids[k], err, sizeof err)) rc = c_w5(err);
        if (s) w5set_close(s);
    }
    if (!rc) {
        W5ScopePart p = {ids, n, (const char *const *)cols.p, cols.n, t, w.n};
        W5Scope s = {&p, 1};
        if (w5_scope_save(at, name, &s, err, sizeof err)) rc = c_w5(err);
    }
    free(t); free(rows); free(ids); free(at);
    c_names_free(&cols); c_where_free(&w);
    return rc;
}

/* ================================================================ dataset: a folder of files that is one table, with its states */

static int c_dataset(CArgs *a) {
    static const char *const names[] = {"file", "rows", "bytes", "sha256"};
    const char *dir = c_path(a->pos[0]), *what = a->n > 1 ? a->pos[1] : "list";
    char err[512] = "";
    int rc = CX_OK, r = 0;
    if (!strcmp(what, "list") && a->n <= 2) {
        VuDataset d;
        COut o;
        if ((r = vu_ds_open(dir, c_num(a, "at", 0), &d, err, sizeof err))) return c_say(r, "%s", err);
        c_note("state %llu, %s", (unsigned long long)d.snapshot, c_n(d.n, "file"));
        c_out_open(&o, c_form(a), 4, names);
        for (uint32_t k = 0; k < d.n; k++) {
            c_out(&o, CT_TEXT, d.f[k].path, strlen(d.f[k].path)); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)d.f[k].rows); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)d.f[k].bytes);
            c_out(&o, *d.f[k].sha256 ? CT_TEXT : CT_NULL, d.f[k].sha256, strlen(d.f[k].sha256));
        }
        c_out_close(&o);
        vu_ds_close(&d);
    } else if (!strcmp(what, "files") && a->n == 2) {                  /* by the values in the names of folders: day=2026-12-30 */
        static const char *const head[] = {"path", "bytes", "values"};
        CWhere w; VuFile *f = NULL; uint32_t n = 0; COut o;
        if ((rc = c_where(a, &w))) return rc;
        if (!(r = vu_list(dir, NULL, &f, &n, err, sizeof err))) {
            if (w.n) n = vu_prune(f, n, w.t, w.n);
            c_out_open(&o, c_form(a), 3, head);
            for (uint32_t k = 0; k < n; k++) {
                VuPart *p = NULL; const uint32_t m = vu_part_parse(f[k].path, &p); WJBuf b = {NULL, 0, 0};
                for (uint32_t q = 0; q < m; q++) { if (q) c_put(&b, ", "); c_put(&b, p[q].key); c_put(&b, "="); c_put(&b, p[q].val ? p[q].val : "null"); }
                c_out(&o, CT_TEXT, f[k].path, strlen(f[k].path)); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)f[k].size); c_out(&o, b.n ? CT_TEXT : CT_NULL, (const char *)b.p, (size_t)b.n);
                free(b.p); vu_part_free(p, m);
            }
            c_out_close(&o); vu_files_free(f, n);
        }
        c_where_free(&w);
    } else if (!strcmp(what, "read") && a->n == 2) {
        CWhere w;
        WJBuf b = {NULL, 0, 0};
        VuFind f;
        memset(&f, 0, sizeof f);
        if ((rc = c_where(a, &w))) return rc;
        CNames c = c_split(c_opt(a, "columns"));
        f.cols = (const char *const *)c.p; f.ncols = c.n; f.tests = w.t; f.ntests = w.n; f.any = w.any; f.sort = c_opt(a, "sort"); f.skip = c_num(a, "skip", 0); f.most = c_num(a, "rows", 1000);
        r = vu_ds_rows(dir, c_num(a, "at", 0), &f, &b, err, sizeof err);
        if (!r) { c_set_rows(a, &b, "data", "numbers", "row"); c_set_found(&b, "numbers"); }
        free(b.p); c_names_free(&c); c_where_free(&w);
    } else if (!strcmp(what, "add") || !strcmp(what, "remove")) {
        VuCommit c;
        uint64_t state = 0;
        int add = *what == 'a';
        if (a->n < 3) return c_usage("which files? Their paths from %s on", a->pos[0]);
        memset(&c, 0, sizeof c);
        if (add) { c.add = a->pos + 2; c.nadd = a->n - 2; } else { c.remove = a->pos + 2; c.nremove = a->n - 2; }
        c.op = add ? "append" : "remove"; c.batch_id = c_opt(a, "id"); c.digest = c_has(a, "digest");
        r = vu_ds_commit(dir, &c, &state, err, sizeof err);
        if (r >= 0) c_note(r ? "this delivery is in since state %llu" : "state %llu", (unsigned long long)state);
    } else if (!strcmp(what, "compact") && a->n == 2) {
        uint32_t n = 0;
        W5Write w = c_write(a, NULL);
        r = vu_ds_compact(dir, c_num(a, "size", 256ull << 20), &w, &n, err, sizeof err);
        if (r >= 0) c_note("%s merged", c_n(n, "file"));
    } else if (!strcmp(what, "vacuum") && a->n == 2) {
        WJBuf b = {NULL, 0, 0};
        int apply = c_yes && !c_has(a, "dry-run");
        r = vu_ds_vacuum(dir, (uint32_t)c_num(a, "states", 1), (int64_t)c_num(a, "older", 24) * 3600000, apply, &b, err, sizeof err);
        if (r >= 0) { c_json_line(&b); if (!apply) c_note("nothing was removed: --yes does it"); }
        free(b.p);
    } else return c_usage("list, read, add FILE..., remove FILE..., compact, vacuum or files");
    if (r < 0) rc = c_say(r, "%s", err);
    return rc;
}
/* ---- files by age */
static int c_tidy(CArgs *a) {
    const int gone = c_has(a, "remove"), pack = c_has(a, "compact"), apply = c_yes && !c_has(a, "dry-run"); const char *to = c_opt(a, "move"), *days = c_opt(a, "days"); char err[512] = "", *end;
    if (!days) return c_usage("--days N: how old, by the time of the last change");
    const double age = strtod(days, &end); if (*end || end == days || !(age >= 0 && age <= 1e6)) return c_usage("--days takes a number, such as 30 or 0.5");
    if (gone + pack + (to != NULL) > 1) return c_usage("--remove, --move FOLDER or --compact: one of them");
    char *folder = to ? c_dup(c_path(to), strlen(c_path(to))) : NULL; const char *dir = c_path(a->pos[0]); WJBuf q = {NULL, 0, 0}, b = {NULL, 0, 0};
    c_put(&q, "{\"path\":"); wj_quote((const uint8_t *)dir, strlen(dir), 0, &q); c_put(&q, ",\"rules\":[{\"files\":"); const char *pat = a->n > 1 ? a->pos[1] : "**.vcol"; wj_quote((const uint8_t *)pat, strlen(pat), 0, &q);
    char num[64]; snprintf(num, sizeof num, ",\"days\":%.9f,\"then\":", age); c_put(&q, num); c_put(&q, gone ? "\"remove\"" : pack ? "\"compact\"" : folder ? "\"move\",\"to\":" : "\"tell\""); if (folder) wj_quote((const uint8_t *)folder, strlen(folder), 0, &q);
    c_put(&q, apply ? "}],\"apply\":true}" : "}]}");
    int rc = vcol_tidy((const char *)q.p, q.n, &b, err, sizeof err); if (rc) rc = c_say(rc, "%s", err);
    else {
        static const char *const head[] = {"path", "then", "done", "error"}; WJDoc d; wj_init(&d); const int64_t x = wj_parse(&d, b.p, b.n), l = x < 0 ? -1 : c_member(&d, x, "files"); COut o; uint32_t bad = 0;
        c_out_open(&o, c_form(a), 4, head); uint64_t at = (uint64_t)l + 1;
        for (uint32_t k = 0; l >= 0 && k < d.node[l].n; k++, at = wj_next(&d, at)) { c_out_node(&o, &d, c_member(&d, (int64_t)at, "path")); c_out_node(&o, &d, c_member(&d, (int64_t)at, "then")); c_out_node(&o, &d, c_member(&d, (int64_t)at, "done")); const int64_t e = c_member(&d, (int64_t)at, "error"); bad += e >= 0 && d.node[e].t == WJ_STR; c_out_node(&o, &d, e); }
        c_out_close(&o); wj_free(&d);
        if (!apply && (gone || pack || folder)) c_note("nothing was changed: --yes does it");
        if (bad && apply) rc = c_say(VU_E_BUSY, "%s left as they are", c_n(bad, "file"));
    }
    free(q.p); free(b.p); free(folder); return rc;
}
