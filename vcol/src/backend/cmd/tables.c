/* tables.c: "vcol tables", "vcol pack" and "vcol unpack": several tables in one plain file. Every word is a command of db/tables.h, which does the work */

static int c_tables_do(CArgs *a, WJBuf *q, const char *list, const char *const *keys) {
    WJBuf out = {NULL, 0, 0}; char err[1024] = "";
    c_put(q, "}");
    const int r = vcol_tables((const char *)q->p, q->n, &out, err, sizeof err), rc = r ? c_say(r, r == VU_E_EXISTS && !c_has(a, "force") && keys[1] && !strcmp(keys[1], "file") ? "%s (--force replaces it)" : "%s", err) : CX_OK;
    if (!rc && (!c_quiet || !strcmp(a->cmd->name, "tables"))) c_list(c_form(a), &out, list, keys);
    free(q->p); free(out.p);
    return rc;
}
static int c_tables_of(CArgs *a) {
    static const char *const keys[] = {"name", "id", "rows", NULL};
    WJBuf q = {NULL, 0, 0};
    if (vdb_is(c_path(a->pos[0])) == 1) return c_db_tables(a, a->pos[0]);
    c_put(&q, "{\"do\":\"list\""); c_set_text(&q, "path", c_path(a->pos[0]));
    return c_tables_do(a, &q, "tables", keys);
}
static int c_pack(CArgs *a) {
    static const char *const keys[] = {"name", "rows", NULL};
    WJBuf q = {NULL, 0, 0};
    c_put(&q, "{\"do\":\"pack\""); c_set_text(&q, "path", c_path(a->pos[0]));
    if (c_has(a, "append")) c_put(&q, ",\"append\":true");
    if (c_has(a, "force")) c_put(&q, ",\"replace\":true");
    c_set_num(a, &q, "level", "level");
    c_put(&q, ",\"files\":[");
    for (uint32_t k = 1; k < a->n; k++) {                              /* NAME=FILE, unless a file is called that */
        const char *p = a->pos[k], *eq = vu_exists(c_path(p)) == 1 ? NULL : strchr(p, '=');
        char *name = eq ? c_dup(p, (size_t)(eq - p)) : NULL;
        const char *f = c_path(eq ? eq + 1 : p);
        c_put(&q, k > 1 ? ",{\"path\":" : "{\"path\":"); wj_quote((const uint8_t *)f, strlen(f), 0, &q);
        c_set_text(&q, "name", name); c_set_text(&q, "table", c_opt(a, "table")); c_set_text(&q, "database", c_opt(a, "db"));
        c_put(&q, "}"); free(name);
    }
    c_put(&q, "]");
    return c_tables_do(a, &q, "tables", keys);
}
static int c_unpack(CArgs *a) {
    static const char *const keys[] = {"name", "file", "rows", NULL};
    WJBuf q = {NULL, 0, 0};
    c_put(&q, "{\"do\":\"unpack\""); c_set_text(&q, "path", c_path(a->pos[0])); c_set_text(&q, "to", c_path(a->pos[1]));
    if (c_has(a, "force")) c_put(&q, ",\"replace\":true");
    c_set_num(a, &q, "level", "level");
    if (c_opt(a, "table")) { c_put(&q, ",\"tables\":"); c_set_names(&q, c_opt(a, "table")); }
    return c_tables_do(a, &q, "tables", keys);
}
