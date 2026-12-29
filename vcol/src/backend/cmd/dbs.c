/* dbs.c: the care of database files: init db backup vacuum checkpoint */

static int c_init(CArgs *a) {
    char err[512] = "";
    int r = vdb_init(c_path(a->pos[0]), c_opt(a, "db"), err, sizeof err);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_db_cmd(CArgs *a) {
    static const struct { const char *name; uint32_t args; int write; const char *use; } sub[] = {
        {"list", 0, 0, ""}, {"create", 1, 1, "NAME"}, {"drop", 1, 1, "NAME"}, {"rename", 2, 1, "NAME NEW"}, {"attach", 1, 1, "OTHER.vcol [--db NAME] [--as NEW]"}, {"detach", 2, 1, "NAME NEW.vcol [--copy]"},
        {"wal", 1, 1, "on|off"}, {"to-plain", 2, 0, "TABLE NEW.vcol [--db NAME]"}
    };
    static const char *const keys[] = {"name", "tables", "rows", "bytes", "generation", NULL};
    const char *what = a->n > 1 ? a->pos[1] : "list", *x = a->n > 2 ? a->pos[2] : NULL, *y = a->n > 3 ? a->pos[3] : NULL;
    int k = 0, rc, r = 0, n = (int)(sizeof sub / sizeof *sub);
    char err[512] = "";
    while (k < n && strcmp(sub[k].name, what)) k++;
    if (k == n) return c_usage("'%s' is none of list, create, drop, rename, attach, detach, wal, to-plain", what);
    if (a->n > 1 && a->n - 2 != sub[k].args) return c_usage("vcol db FILE %s %s", what, sub[k].use);
    if (k == 6 && strcmp(x, "on") && strcmp(x, "off")) return c_usage("wal on, or wal off");
    if (k == 2 && !c_sure("%s: database '%s' goes for good, with all its tables", a->pos[0], x)) return CX_USAGE;
    Vdb *d = c_db(a->pos[0], !sub[k].write, &rc);
    if (!d) return rc;
    WJBuf b = {NULL, 0, 0};
    const char *db = c_opt(a, "db");
    switch (k) {
    case 0: r = vdb_db_list(d, &b, err, sizeof err); if (!r) c_list(c_form(a), &b, NULL, keys); break;
    case 1: r = vdb_db_create(d, x, NULL, err, sizeof err); break;
    case 2: r = vdb_db_drop(d, x, err, sizeof err); break;
    case 3: r = vdb_db_rename(d, x, y, err, sizeof err); break;
    case 4: r = vdb_db_attach(d, c_path(x), db ? db : "main", c_opt(a, "as"), err, sizeof err); break;
    case 5: r = vdb_db_detach(d, x, c_path(y), c_has(a, "copy"), err, sizeof err); break;
    case 6: r = vdb_wal(d, !strcmp(x, "on"), err, sizeof err); break;
    default: if (!db || !(r = vdb_use(d, db, err, sizeof err))) r = vdb_to_plain(d, x, c_path(y), err, sizeof err);
    }
    if (r) rc = c_say(r, "%s", err);
    free(b.p);
    return c_db_close(d, rc);
}
static int c_backup(CArgs *a) {
    char err[512] = "";
    int r = vdb_is(c_path(a->pos[0])) == 1 ? vdb_backup(c_path(a->pos[0]), c_path(a->pos[1]), err, sizeof err) : vu_copy(c_path(a->pos[0]), c_path(a->pos[1]), VU_CREATE, err, sizeof err);
    return r ? c_say(r, "%s", err) : CX_OK;
}
static int c_vacuum(CArgs *a) {
    char err[512] = "";
    int rc, r;
    Vdb *d = c_db(a->pos[0], 0, &rc);
    if (!d) return rc;
    if ((r = vdb_vacuum(d, a->n > 1 ? c_path(a->pos[1]) : NULL, err, sizeof err))) rc = c_say(r, "%s", err);
    return c_db_close(d, rc);
}
static int c_checkpoint(CArgs *a) {
    char err[512] = "";
    int rc, r;
    Vdb *d = c_db(a->pos[0], 0, &rc);
    if (!d) return rc;
    if ((r = vdb_checkpoint(d, err, sizeof err))) rc = c_say(r, "%s", err);
    return c_db_close(d, rc);
}
