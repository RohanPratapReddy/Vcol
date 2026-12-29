/* temp.c: temporary tables. They live in a file of their own beside the database file, which is opened with the first of them and goes with the handle; nobody else sees them, and
 * they can be made while the database is open for reading only. In a command they come first: a temporary table hides one of the same name, "temp" is the name of their database.
 * db.c lets the transactions of both files begin and end together. sql/query.c includes this. */

/* "\x1f", a letter and the name of a database: one in another file, vdb_link */
static const char *qd_real(const char *db) { return db[0] == '\x1f' ? db + 2 : db; }
static Vdb *qd_of(QRun *r, const char *db) {
    if (db[0] == '\x1f') return r->d->link[(uint8_t)db[1] - 1].d;
    return r->d->temp && !strcmp(db, "temp") ? r->d->temp : r->d;
}
static char *qt_like(QRun *r, const char *name) { return r->d->temp ? sd_like(r->d->temp, name, NULL) : NULL; }      /* the temporary table of that name, free() */
static int qt_is(QRun *r, const char *name) {
    if (!r->d->temp) return 0;
    if (!strncmp(name, "temp.", 5)) return 1;
    if (strchr(name, '.')) return 0;
    char *z = qt_like(r, name); const int is = z != NULL;
    free(z);
    return is;
}
static void vd_temp_close(Vdb *d) {
    Vdb *t = d->temp; char e[8];
    if (!t) return;
    char *f = v9_strdup(t->file); const int mine = t->pid == v9_getpid();
    d->temp = NULL; vnames_free(&t->gone); vnames_free(&t->emptied);
    t->o.read_only = 1;                                              /* nothing in it is worth a last step */
    vdb_close(t, e, sizeof e);
    if (mine) {
        static const char *const more[] = {"", ".wal", ".wal.new", ".lock", ".readers", ".db", ".db.lock"};
        tmp_beside(f);
        for (size_t k = 0; k < sizeof more / sizeof *more; k++) { char *p = vu_join(f, more[k]); v9_unlink(p); free(p); }
    }
    free(f);
}
static int qt_open(QRun *r) {
    Vdb *d = r->d; char e[300]; WJBuf b = {0}; WJDoc j;
    if (d->temp) return VU_OK;
    if (d->pid != v9_getpid()) return QR_NO(VU_E_ARG, "this handle belongs to the process that opened it: open the file again after a fork");
    if (!vdb_db_list(d, &b, e, sizeof e)) {
        int hit = 0; wj_init(&j);
        const int64_t l = wj_parse(&j, b.p, b.n); uint64_t c = (uint64_t)l + 1;
        for (uint32_t k = 0; l >= 0 && k < j.node[l].n; k++, c = wj_next(&j, c)) hit |= ov_is(&j, ov_get(&j, (int64_t)c, "name"), "temp");
        wj_free(&j); free(b.p);
        if (hit) return QR_NO(VU_E_UNSUPPORTED, "there is a database 'temp' in this file: temporary tables need that name");
    } else free(b.p);
    char *f = tmp_name(d->file, "tmp"); Vdb *t = NULL; VdbOpt o; memset(&o, 0, sizeof o);
    if (!f) return QR_NO(VU_E_IO, "no random bytes");
    o.create = 1; o.durability = VDB_NORMAL; o.idle_ms = UINT32_MAX; o.wait_ms = d->o.wait_ms; o.no_companion = 1;
    int rc = vdb_open(f, &o, &t, r->err, r->errlen);
    if (!rc) d->temp = t;
    if (!rc) rc = vdb_db_rename(t, t->use, "temp", r->err, r->errlen);
    if (!rc) rc = vdb_use(t, "temp", r->err, r->errlen);
    if (!rc && d->in) {                                              /* as if it had been there when the transaction began */
        rc = vdb_begin(t, 0, r->err, r->errlen);
        for (uint32_t k = 0; k < d->nsave && !rc; k++) rc = vdb_savepoint(t, d->save[k].name, r->err, r->errlen);
    }
    free(f);
    if (rc) vd_temp_close(d);
    return rc;
}
/* after a commit: ON COMMIT DROP and ON COMMIT DELETE ROWS */
static int qt_committed(Vdb *d, char *err, size_t errlen) {
    Vdb *t = d->temp; int rc = VU_OK;
    for (int what = 0; what < 2 && !rc; what++) for (uint32_t k = 0; k < (what ? t->emptied : t->gone).n && !rc; k++) {
        const char *n = (what ? t->emptied : t->gone).c[k]; char *z = sd_like(t, n, NULL);
        if (!z) continue;
        if (!what) rc = vdb_drop(t, z, err, errlen);
        else if (vdb_rows(t, z, err, errlen) > 0) {
            WJBuf q = {0}; VdbResult *o = NULL;
            vu_s(&q, "DELETE FROM "); sq_out_name(VDB_POSTGRES, z, &q); wjb_put(&q, "", 1);
            rc = vdb_exec(t, (const char *)q.p, NULL, 0, NULL, &o, err, errlen);
            vdb_result_free(o); free(q.p);
        }
        free(z);
    }
    vnames_free(&t->gone); memset(&t->gone, 0, sizeof t->gone);
    return rc;
}
/* is this command, which names one table that is there already, about a temporary one? */
static int qt_about(QRun *r, const char *sql, uint64_t n) {
    static const char *const first[] = {"alter", "describe", "desc", "show", "check", "comment", "optimize", "vacuum", "create", "drop", "diff", "restore"}, *const kind[] = {"unique", "index", "scope", "versions"}, *const lead[] = {"table", "on", "from", "in"}, *const skip[] = {"if", "not", "exists", "only", "table", "column", "full"};
    CvIn in; Sq q; char e[100]; int hit = -1, is = 0, col = 0;
    if (!r->d->temp) return 0;
    memset(&q, 0, sizeof q); cv_mem(&in, sql, n);
    q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = e; q.errlen = sizeof e;
    do sq_next(&q); while (sq_is(&q, ";"));
    for (size_t k = 0; k < sizeof first / sizeof *first; k++) if (sq_is(&q, first[k])) hit = (int)k;
    if (hit < 0) goto done;
    sq_next(&q);
    if (hit == 8 || hit == 9) { int ok = 0; for (size_t k = 0; k < sizeof kind / sizeof *kind; k++) ok |= sq_is(&q, kind[k]); if (!ok) goto done; }
    if (hit == 3 && (sq_is(&q, "tables") || sq_is(&q, "databases") || sq_is(&q, "schemas"))) goto done;
    if (hit != 1 && hit != 2 && hit != 7) {
        for (int at = 0; !at; sq_next(&q)) { if (q.t == SQ_END || q.bad || sq_is(&q, "database") || sq_is(&q, "schema")) goto done; for (size_t k = 0; k < sizeof lead / sizeof *lead; k++) at |= sq_is(&q, lead[k]); }
    }
    for (int more = 1; more;) { more = 0; for (size_t k = 0; k < sizeof skip / sizeof *skip; k++) if (sq_is(&q, skip[k])) { more = 1; col |= sq_is(&q, "column"); } if (more) sq_next(&q); }
    if (q.t != SQ_END && !q.bad && q.s.n) {
        WJBuf a = {0}; wjb_put(&a, q.s.p, q.s.n); wjb_put(&a, "", 1);
        if (!strcmp((const char *)a.p, "temp") && sq_take(&q, ".")) is = 1;
        else if (sq_take(&q, ".") && !col) is = 0;
        else is = qt_is(r, (const char *)a.p);
        free(a.p);
    }
done:
    free(q.s.p); cv_close(&in);
    return is;
}
/* ON COMMIT .. in CREATE TEMPORARY TABLE. how: 1 DROP, 2 DELETE ROWS */
static int qt_ends(QRun *r, const char *sql, uint64_t n, int *how) {
    CvIn in; Sq q;
    memset(&q, 0, sizeof q); cv_mem(&in, sql, n);
    q.in = &in; q.kind = SQ_VCOL; q.max = n + 1; q.err = r->err; q.errlen = r->errlen;
    int deep = 0, on = 0, bad = 0;
    while (sq_next(&q) != SQ_END && !q.bad && !(sq_is(&q, ";") && !deep)) {
        if (sq_is(&q, "(")) deep++; else if (sq_is(&q, ")")) deep--;
        if (deep) continue;
        if (on && sq_is(&q, "commit")) { if (sq_take(&q, "drop")) *how = 1; else if (sq_take(&q, "delete")) { *how = 2; bad = !sq_take(&q, "rows"); } else bad = !sq_take(&q, "preserve") || !sq_take(&q, "rows"); break; }
        on = sq_is(&q, "on");
    }
    const int rc = q.bad ? q.bad : bad ? QR_NO(VU_E_ARG, "ON COMMIT knows PRESERVE ROWS, DELETE ROWS and DROP") : VU_OK;
    free(q.s.p); cv_close(&in);
    return rc;
}
