/* history.c: log restore fold versions. Only changes that were made with --keep (or versioned by a program) are there */

static int c_log(CArgs *a) {
    static const char *const names[] = {"version", "time", "rows", "bytes", "what", "label", "scope", "waiting", "until"};
    char *at, err[512] = "", t[32];
    int rc = c_table(a, a->pos[0], &at);
    if (rc) return rc;
    W5VersionInfo *v = NULL;
    uint32_t n = 0;
    if (w5_versions(at, &v, &n, err, sizeof err)) rc = c_w5(err);
    else {
        COut o;
        uint64_t most = c_num(a, "rows", UINT64_MAX);
        c_out_open(&o, c_form(a), 9, names);
        for (uint32_t k = n; k-- > 0 && most--;) {                     /* the newest first */
            c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)v[k].version);
            c_when(v[k].time, t); c_out(&o, CT_TEXT, t, strlen(t));
            c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)v[k].rows); c_outf(&o, CT_NUMBER, "%llu", (unsigned long long)v[k].bytes);
            const char *const s[] = {v[k].what, v[k].label, v[k].scope};
            for (int q = 0; q < 3; q++) if (s[q] && *s[q]) c_out(&o, CT_TEXT, s[q], strlen(s[q])); else c_out(&o, CT_NULL, NULL, 0);
            c_out(&o, CT_BOOL, v[k].pending ? "true" : "false", v[k].pending ? 4 : 5);
            if (v[k].until) { c_when(v[k].until, t); c_out(&o, CT_TEXT, t, strlen(t)); } else c_out(&o, CT_NULL, NULL, 0);
        }
        c_out_close(&o);
        w5_versions_free(v, n);
        if (!n) c_note("no versions: a change keeps one with --keep");
    }
    free(at);
    return rc;
}
static int c_undo(CArgs *a) {
    char err[512] = "", *part = NULL;
    const char *f = a->pos[0];
    if (a->n > 1 || c_has(a, "table") || c_has(a, "db") || c_has(a, "scope") || c_has(a, "keep") || c_num(a, "keep-days", 0) || c_has(a, "label")) return c_usage("--undo takes a FILE and nothing else");
    if (!c_sure("%s: its last change is taken back", f)) return CX_USAGE;
    const int r = vrc_undo(c_path(f), &part, err, sizeof err);
    if (r) return c_say(r, "%s", err);
    if (part) c_note("what the change wrote is in %s", part);
    free(part);
    return CX_OK;
}
static int c_restore(CArgs *a) {
    char *at, err[512] = "";
    uint64_t v, made;
    if (c_has(a, "undo")) return c_undo(a);
    if (a->n < 2) return c_usage("a VERSION is missing: vcol log lists them. --undo takes back the last change");
    if (c_number(a->pos[1], &v) || !v) return c_usage("'%s' is no version: vcol log lists them", a->pos[1]);
    int rc = c_table(a, a->pos[0], &at);
    if (rc) return rc;
    W5Write w = c_write(a, &made);
    if (!c_keeps(a) && !c_sure("%s: the table becomes what it was before change %llu; what it is now is lost (--keep keeps it)", a->pos[0], (unsigned long long)v)) rc = CX_USAGE;
    else if (vdb_is(c_path(a->pos[0])) == 1) {                         /* also tables with triggers: none of them runs */
        char *use, *name = c_table_of(a->pos[0], at, &use);
        int r;
        Vdb *d = c_db(a->pos[0], 0, &rc);
        if (d) {
            if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_restore(d, name, v, c_opt(a, "scope"), &w, err, sizeof err))) rc = c_say(r, "%s", err); else c_made(made);
            rc = c_db_close(d, rc);
        }
        free(use); free(name);
    }
    else if (w5_restore(at, v, c_opt(a, "scope"), &w, err, sizeof err)) rc = c_w5(err);
    else c_made(made);
    free(at);
    return rc;
}
static int c_fold(CArgs *a) {
    char *at, err[512] = "";
    int rc = !c_has(a, "table") && !c_has(a, "if-changes") && !c_has(a, "storage") && c_lists(c_path(a->pos[0])) ? (at = c_dup(c_path(a->pos[0]), strlen(c_path(a->pos[0]))), CX_OK) : c_table(a, a->pos[0], &at), r;      /* a plain file: all of its tables */
    if (rc) return rc;
    W5Write w = c_write(a, NULL);
    if (c_has(a, "storage") && vdb_is(c_path(a->pos[0])) != 1) { free(at); return c_say(VU_E_ARG, "%s: only tables of database files have a storage", a->pos[0]); }
    if (c_has(a, "storage")) {
        char *use, *name = c_table_of(a->pos[0], at, &use);
        Vdb *d = c_db(a->pos[0], 0, &rc);
        if (d) {
            if ((r = vdb_use(d, use, err, sizeof err)) || (r = vdb_storage(d, name, c_opt(a, "storage"), err, sizeof err)) || (r = vdb_fold(d, name, &w, err, sizeof err))) rc = c_say(r, "%s", err);
            rc = c_db_close(d, rc);
        }
        free(use); free(name);
    }
    else if (c_has(a, "if-changes")) { if ((r = vu_compact_if(at, c_num(a, "if-changes", 0), 0, &w, err, sizeof err)) < 0) rc = c_say(r, "%s", err); else c_note(r ? "done" : "not needed yet"); }
    else if (w5_compact(at, &w, err, sizeof err)) rc = c_w5(err);
    free(at);
    return rc;
}
static int c_versions(CArgs *a) {
    char *at, err[512] = "";
    if (!c_has(a, "drop-before") && !c_has(a, "pack") && !c_has(a, "scopes")) return c_log(a);
    int rc = c_table(a, a->pos[0], &at);
    if (rc) return rc;
    W5Write w = c_write(a, NULL);
    if (c_has(a, "drop-before")) {
        uint64_t v = c_num(a, "drop-before", 0);
        if (!c_sure("%s: the versions below %llu go for good", a->pos[0], (unsigned long long)v)) rc = CX_USAGE;
        else if (w5_versions_drop(at, v, &w, err, sizeof err)) rc = c_w5(err);
    }
    if (!rc && c_has(a, "pack") && w5_versions_pack(at, 0, &w, err, sizeof err)) rc = c_w5(err);
    if (!rc && c_has(a, "scopes")) { WJBuf b = {NULL, 0, 0}; if (w5_scopes(at, &b, err, sizeof err)) rc = c_w5(err); else c_json_line(&b); free(b.p); }
    free(at);
    return rc;
}
