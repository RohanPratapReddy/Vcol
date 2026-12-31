/* sets.c: "vcol partitions": tables cut into many files. Every word is a command of utils/partitions/sets.h, which does the work */

static void c_set_text(WJBuf *b, const char *key, const char *v) { if (!v) return; c_putf(b, ",\"%s\":", key); wj_quote((const uint8_t *)v, strlen(v), 0, b); }
static void c_set_num(const CArgs *a, WJBuf *b, const char *option, const char *key) { if (c_has(a, option)) c_putf(b, ",\"%s\":%llu", key, (unsigned long long)c_num(a, option, 0)); }
static void c_set_names(WJBuf *b, const char *list) {                  /* a,b,"c,d" -> ["a","b","c,d"] */
    CNames n = c_split(list);
    c_put(b, "[");
    for (uint32_t k = 0; k < n.n; k++) { if (k) c_put(b, ","); wj_quote((const uint8_t *)n.p[k], strlen(n.p[k]), 0, b); }
    c_put(b, "]"); c_names_free(&n);
}
static int c_set_numbers(WJBuf *b, const char *key, const char *list) {
    CNames n = c_split(list); int ok = n.n > 0;
    c_putf(b, ",\"%s\":[", key);
    for (uint32_t k = 0; k < n.n; k++) { uint64_t x; if (c_number(n.p[k], &x)) { ok = 0; break; } c_putf(b, "%s%llu", k ? "," : "", (unsigned long long)x); }
    c_put(b, "]"); c_names_free(&n);
    return ok ? CX_OK : c_usage("--%s: numbers with commas between them", key);
}
/* rows of an answer: {"data":[{..}], "ids":[..]} as a table with the ids in front */
static int64_t c_set_said(const WJDoc *d, int64_t top, const char *key) { const int64_t x = top < 0 ? -1 : c_member(d, top, key); return x < 0 || d->node[x].t != WJ_INT ? -1 : d->node[x].v.i; }
static void c_set_found(const WJBuf *b, const char *ids) {           /* "20 of 5000 rows", when it was a search or a page */
    WJDoc d; wj_init(&d);
    const int64_t top = wj_parse(&d, b->p, b->n), l = top < 0 ? -1 : c_member(&d, top, ids), n = c_set_said(&d, top, "found");
    if (l >= 0 && n >= 0) c_note("%u of %llu rows", d.node[l].n, (unsigned long long)n);
    wj_free(&d);
}
static void c_set_rows(const CArgs *a, const WJBuf *b, const char *list, const char *ids, const char *id_name) {
    WJDoc d; COut o; wj_init(&d); (void)c_form(a);                      /* asked for, also when no row comes */
    const int64_t top = wj_parse(&d, b->p, b->n), l = top < 0 ? -1 : c_member(&d, top, list), i = ids && top >= 0 ? c_member(&d, top, ids) : -1;
    if (l >= 0 && d.node[l].n) {
        const char **name = NULL; char **own = NULL; uint32_t nc = 0; const int64_t r0 = l + 1; const uint32_t m = d.node[r0].n + 1;
        name = (const char **)c_get(m * sizeof *name); own = (char **)c_get(m * sizeof *own);
        if (i >= 0) name[nc++] = own[0] = c_dup(id_name, strlen(id_name));
        for (uint64_t k = (uint64_t)r0 + 1; k < d.node[r0].end; k = wj_next(&d, k + 1)) { name[nc] = own[nc] = c_dup((const char *)d.text + d.node[k].v.s.a, (size_t)d.node[k].v.s.b); nc++; }
        c_out_open(&o, c_form(a), nc, name);
        uint64_t at = (uint64_t)r0, id = i >= 0 ? (uint64_t)i + 1 : 0; WJBuf t = {NULL, 0, 0};
        for (uint32_t r = 0; r < d.node[l].n; r++, at = wj_next(&d, at)) {
            if (i >= 0) { c_outf(&o, CT_NUMBER, "%lld", (long long)d.node[id].v.i); id = wj_next(&d, id); }
            for (uint64_t k = at + 1; k < d.node[at].end; k = wj_next(&d, k + 1)) { t.n = 0; wj_dump(&d, k + 1, 0, &t); c_out_json(&o, (const char *)t.p, t.n); }
        }
        c_out_close(&o); free(t.p);
        for (uint32_t k = 0; k < nc; k++) free(own[k]);
        free(own); free((void *)name);
    }
    wj_free(&d);
}
static int c_partitions(CArgs *a) {
    /* what each word takes behind the set: a table, then a file */
    static const struct { const char *word, *what; int table, file; } w[] = {{"list", "list", 0, 0}, {"create", "create", 0, 0}, {"add", "write", 1, 1}, {"append", "append", 1, 1}, {"update", "update", 1, 1}, {"delete", "delete", 1, 0},
        {"read", "read", 1, 0}, {"export", "export", 1, 2}, {"where", "where", 1, 0}, {"limits", "limits", 0, 0}, {"clean", "clean", 0, 0}, {"rotate", "rotate", 0, 0}, {"rebuild", "rebuild", 0, 0}, {"pack", "pack", 0, 0}};
    size_t k = 0; while (k < sizeof w / sizeof *w && strcmp(a->pos[0], w[k].word)) k++;
    if (k == sizeof w / sizeof *w) return c_usage("'%s' is none of list, create, add, append, update, delete, read, export, where, limits, clean, rotate, rebuild and pack", a->pos[0]);
    const uint32_t want = 2 + (uint32_t)w[k].table + (w[k].file != 0); int rc = CX_OK;
    const int pack = !strcmp(w[k].word, "pack");                    /* as many files as there are */
    if (pack && a->n < 3) return c_usage("vcol partitions pack SET.ptn.lku [NAME=]FILE...");
    if (!pack && a->n != want) return c_usage("vcol partitions %s SET.ptn.lku%s%s", w[k].word, w[k].table ? " TABLE" : "", w[k].file == 1 ? " FILE" : w[k].file ? " NEW.vcol" : "");
    WJBuf q = {NULL, 0, 0}, out = {NULL, 0, 0}; char err[1024] = ""; const char *s;
    c_putf(&q, "{\"do\":\"%s\"", w[k].what); c_set_text(&q, "path", c_path(a->pos[1]));
    if (w[k].table) c_set_text(&q, "table", a->pos[2]);
    if (pack) {                                                      /* NAME=FILE, as in vcol pack */
        c_put(&q, ",\"files\":[");
        for (uint32_t i = 2; i < a->n; i++) {
            const char *p = a->pos[i], *is = vu_exists(c_path(p)) == 1 ? NULL : strchr(p, '=');
            c_put(&q, i > 2 ? ",{\"path\":" : "{\"path\":"); p = is ? is + 1 : p; wj_quote((const uint8_t *)c_path(p), strlen(c_path(p)), 0, &q);
            if (is && is > a->pos[i]) { c_put(&q, ",\"name\":"); wj_quote((const uint8_t *)a->pos[i], (uint64_t)(is - a->pos[i]), 0, &q); }
            c_put(&q, "}");
        }
        c_put(&q, "]");
    }
    if (w[k].file) c_set_text(&q, w[k].file == 1 ? "from" : "to", c_path(a->pos[3]));
    c_set_text(&q, "from_table", c_opt(a, "from-table")); c_set_text(&q, "sheet", c_opt(a, "sheet"));
    c_set_num(a, &q, "limit-rows", "limit_rows"); c_set_num(a, &q, "limit-bytes", "limit_bytes"); c_set_num(a, &q, "ecc", "ecc"); c_set_num(a, &q, "level", "level"); c_set_num(a, &q, "start", "start"); c_set_num(a, &q, "count", "count");
    c_set_num(a, &q, "file", "file"); c_set_num(a, &q, "folders", "folders");
    if (c_has(a, "database")) c_put(&q, ",\"database\":true");
    if (c_has(a, "safe")) c_put(&q, ",\"safe\":true");
    if (c_has(a, "force")) c_put(&q, ",\"replace\":true");
    if ((s = c_opt(a, "columns"))) { c_put(&q, ",\"columns\":"); c_set_names(&q, s); }
    if (!strcmp(w[k].what, "read") && (c_has(a, "where") || c_has(a, "sort"))) {
        static const char *const ops[] = {"=", "!=", "<", "<=", ">", ">=", "between", "null", "not-null", "^="};      /* W5_OP_ */
        CWhere t;
        if ((rc = c_where(a, &t))) { free(q.p); return rc; }
        if (t.n) c_put(&q, ",\"where\":[");
        for (uint32_t i = 0; i < t.n; i++) { c_put(&q, i ? ",{\"op\":" : "{\"op\":"); wj_quote((const uint8_t *)ops[t.t[i].op], strlen(ops[t.t[i].op]), 0, &q); c_set_text(&q, "column", t.t[i].col); c_set_text(&q, "value", t.t[i].val); c_set_text(&q, "to", t.t[i].val2); c_put(&q, "}"); }
        if (t.n) c_putf(&q, "],\"match\":\"%s\"", t.any ? "any" : "all");
        c_set_text(&q, "sort", c_opt(a, "sort"));
        c_where_free(&t);
    }
    if ((s = c_opt(a, "ids"))) rc = c_set_numbers(&q, "ids", s);
    if (!rc && w[k].table && w[k].file == 1 && !strcmp(w[k].what, "write")) {
        if ((s = c_opt(a, "column-sets"))) {                           /* id,name;photo */
            c_put(&q, ",\"column_sets\":["); int n = 0;
            for (const char *p = s, *e;; p = e + 1) { int quoted = 0; for (e = p; *e && (*e != ';' || quoted); e++) if (*e == '"') quoted = !quoted; char *one = c_dup(p, (size_t)(e - p)); if (n++) c_put(&q, ","); c_set_names(&q, one); free(one); if (!*e) break; }
            c_put(&q, "]");
        }
        const char *by = c_opt(a, "by"), *files = c_opt(a, "files"), *rows = c_opt(a, "rows"), *col = c_opt(a, "column");
        if (!by && col) by = files ? "hash" : "value";
        if (by || files || rows) {
            c_put(&q, ",\"split\":{"); c_putf(&q, "\"by\":"); if (!by) by = "rows"; wj_quote((const uint8_t *)by, strlen(by), 0, &q);
            c_set_text(&q, "column", col); c_set_text(&q, "unit", c_opt(a, "unit")); c_set_num(a, &q, "files", "files"); c_set_num(a, &q, "seed", "seed"); c_set_num(a, &q, "most", "most");
            if (rows && !strcmp(by, "sizes")) rc = c_set_numbers(&q, "sizes", rows); else c_set_num(a, &q, "rows", "rows");
            c_put(&q, "}");
        }
    }
    c_put(&q, "}");
    if (!rc && !strcmp(w[k].what, "delete") && !c_sure("delete rows of '%s' in %s?", a->pos[2], a->pos[1])) rc = CX_FAIL;
    if (!rc) { const int r = vcol_partitions((const char *)q.p, q.n, &out, err, sizeof err); if (r) rc = c_say(r, "%s", err); }
    if (!rc && !strcmp(w[k].what, "read")) { c_set_rows(a, &out, "data", "ids", "row_id"); c_set_found(&out, "ids"); }
    else if (!rc && !strcmp(w[k].what, "where")) c_set_rows(a, &out, "cells", NULL, NULL);
    else if (!rc && (!c_quiet || !strcmp(w[k].what, "list")) && strcmp((const char *)(wjb_put(&out, "", 1), out.p), "{}")) { out.n--; c_json_line(&out); }
    free(q.p); free(out.p);
    return rc;
}
