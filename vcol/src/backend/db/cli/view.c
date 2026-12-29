/* view.c: a view is a name that stands for a SELECT. vcol cat, head, tail and cut show its rows like those of a table */

/* ---- views: a name that stands for a SELECT, in the notes of a database: {"views":{name:{"sql"}}} */
char *vq_view(const CArgs *a, const char *file, char **db) {
    const char *t = c_opt(a, "table"), *use = c_opt(a, "db"), *dot = t && !use ? strchr(t, '.') : NULL;
    char err[256], *name = NULL;
    Vdb *d = NULL;
    VdbOpt o;
    WJBuf b = {NULL, 0, 0};
    WJDoc w;
    *db = NULL;
    if (!t || vdb_is(c_path(file)) != 1) return NULL;
    memset(&o, 0, sizeof o); o.read_only = 1;
    if (vdb_open(c_path(file), &o, &d, err, sizeof err)) return NULL;
    char *own = dot ? c_dup(t, (size_t)(dot - t)) : use ? c_dup(use, strlen(use)) : NULL;
    wj_init(&w);
    if (dot) t = dot + 1;
    if ((!own || !vdb_use(d, own, err, sizeof err)) && vdb_rows(d, t, err, sizeof err) == VU_E_NOTFOUND && vdb_note_get(d, NULL, &b, NULL, err, sizeof err) == 1) {
        int64_t v = c_member(&w, c_member(&w, wj_parse(&w, b.p, b.n), "views"), t);
        if (v >= 0) {
            name = c_dup(t, strlen(t));
            if (vdb_using(d)) *db = c_dup(vdb_using(d), strlen(vdb_using(d)));
        }
    }
    wj_free(&w); free(b.p); free(own);
    vdb_close(d, err, sizeof err);
    return name;
}
static void c_q_quoted(WJBuf *o, const char *s, char q) { wjb_put(o, &q, 1); for (; *s; s++) { if (*s == q) wjb_put(o, s, 1); wjb_put(o, s, 1); } wjb_put(o, &q, 1); }
/* its rows: SELECT with the conditions, columns and limits of the call. most: UINT64_MAX all. tail: the last ones -> found */
int vq_view_rows(const CArgs *a, const char *file, const char *db, const char *name, const CNames *cols, const CWhere *w, uint64_t skip, uint64_t most, int tail, uint64_t *found) {
    static const char *const no[] = {"at", "untrusted", "key", "secret-file", "number", "sample", "ignore-case", "fixed", "invert", "count"};
    static const struct { int op; const char *sign; } ops[] = {{W5_OP_EQ, "="}, {W5_OP_NE, "<>"}, {W5_OP_LT, "<"}, {W5_OP_LE, "<="}, {W5_OP_GT, ">"}, {W5_OP_GE, ">="}};
    char err[1024] = "";
    const char q = '"';
    CQuery c;
    int rc = CX_OK, r = 0;
    WJBuf from = {NULL, 0, 0}, s = {NULL, 0, 0};
    VdbResult *res = NULL;
    *found = 0;
    for (size_t k = 0; k < sizeof no / sizeof *no; k++) if (c_has(a, no[k])) return c_usage("'%s' is a view, and --%s is for tables. vcol sql can do more", name, no[k]);
    memset(&c, 0, sizeof c);
    c.form = c_form(a);
    if (!(c.d = c_db(file, 1, &rc))) return rc;
    c_put(&from, " FROM "); c_q_quoted(&from, name, q);
    for (uint32_t k = 0; k < w->n; k++) {
        const VuTest *t = &w->t[k];
        c_put(&from, k ? w->any ? " OR " : " AND " : " WHERE ");
        if (t->op == W5_OP_PREFIX) { c_put(&from, "SUBSTR("); c_q_quoted(&from, t->col, q); c_putf(&from, ", 1, %u) = ", c_clean((const uint8_t *)t->val, strlen(t->val), 0, &s)); s.n = 0; c_q_quoted(&from, t->val, '\''); continue; }
        c_q_quoted(&from, t->col, q);
        if (t->op == W5_OP_IS_NULL || t->op == W5_OP_IS_NOT_NULL) c_put(&from, t->op == W5_OP_IS_NULL ? " IS NULL" : " IS NOT NULL");
        else if (t->op == W5_OP_BETWEEN) { c_put(&from, " BETWEEN "); c_q_quoted(&from, t->val, '\''); c_put(&from, " AND "); c_q_quoted(&from, t->val2, '\''); }
        else for (size_t z = 0; z < sizeof ops / sizeof *ops; z++) if (ops[z].op == t->op) { c_putf(&from, " %s ", ops[z].sign); c_q_quoted(&from, t->val, '\''); }
    }
    vdb_limits(c.d, 0, &c_stop);
    c_stoppable = 1;
    if (db) r = vdb_use(c.d, db, err, sizeof err);
    if (!r && tail) {
        c_put(&s, "SELECT count(*)"); wjb_put(&s, from.p, from.n); wjb_put(&s, "", 1);
        if (!(r = vdb_exec(c.d, (const char *)s.p, NULL, 0, NULL, &res, err, sizeof err))) { const VdbCell *v = vdb_result_cell(res, 0, 0); uint64_t n = v ? (uint64_t)v->i : 0; skip = n > most ? n - most : 0; vdb_result_free(res); res = NULL; }
    }
    if (!r) {
        s.n = 0;
        c_put(&s, "SELECT ");
        for (uint32_t k = 0; k < cols->n; k++) { if (k) c_put(&s, ", "); c_q_quoted(&s, cols->p[k], q); }
        if (!cols->n) c_put(&s, "*");
        wjb_put(&s, from.p, from.n);
        if (skip || most != UINT64_MAX) c_putf(&s, " LIMIT %llu OFFSET %llu", (unsigned long long)(most > INT64_MAX ? INT64_MAX : most), (unsigned long long)skip);
        wjb_put(&s, "", 1);
        r = vdb_exec(c.d, (const char *)s.p, NULL, 0, NULL, &res, err, sizeof err);
    }
    if (r) rc = c_say(r, "%s", err); else { *found = vdb_result_rows(res); c_q_result(&c, res); vdb_result_free(res); }
    c_stoppable = 0;
    free(from.p); free(s.p);
    return c_db_close(c.d, rc);
}
