/* db/tables.c: the tables of one plain file as commands; what a command may hold is written in tables.h. Part of vcol.c, which includes it behind utils/partitions/sets.c (vpq_from).
 * The changes themselves: db/plain.c */

#include "tables.h"

#define PTQ_NAMES " do path table to from from_table from_database sheet rows files tables append replace level "
#define PTQ_FILE " path name table database "
#define PTQ_WHOLE (128ull << 20)                                      /* files up to this size together are read into memory and written as one image; more go through in batches, a segment after the other */

typedef struct { char *name, *at; uint64_t bytes, rows; int none; } PtqOne;       /* a table to pack, and where it is. none: a table of a database without rows, which has no segment */
typedef struct { PtqOne *p; uint32_t n; } PtqAll;
static void ptq_free(PtqAll *l) { for (uint32_t k = 0; k < l->n; k++) { free(l->p[k].name); free(l->p[k].at); } free(l->p); memset(l, 0, sizeof *l); }
/* takes name and at */
static int ptq_add(PtqAll *l, char *name, char *at, uint64_t bytes, int none, char *err, size_t errlen) {
    int rc = !name || !at ? vu_fail(err, errlen, VU_E_ARG, "a name that no table can have") : vr_name_ok(name, err, errlen);
    for (uint32_t k = 0; k < l->n && !rc; k++) if (!strcmp(l->p[k].name, name)) rc = vu_fail(err, errlen, VU_E_EXISTS, "two tables would be called '%s': give one of them another name", name);
    if (rc) { free(name); free(at); return rc; }
    l->p = (PtqOne *)edit_xrealloc(l->p, (l->n + 1ull) * sizeof *l->p);
    const PtqOne o = {name, at, bytes, 0, none};
    l->p[l->n++] = o;
    return VU_OK;
}
/* the tables that one file gives */
static int ptq_file(PtqAll *l, const char *path, const char *name, const char *table, const char *db, char *err, size_t errlen) {
    const uint64_t bytes = vu_size(path);
    if (vu_exists(path) == 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path);
    char **all = NULL; uint8_t *none = NULL; uint32_t n = 0; int rc = VU_OK, one = 0;
    if (vdb_is(path) == 1) {
        VdbOpt q; Vdb *d = NULL; WJBuf t = {0}; WJDoc j; char x[200];
        memset(&q, 0, sizeof q); q.read_only = 1; wj_init(&j);
        if (!(rc = vdb_open(path, &q, &d, err, errlen)) && !(rc = db ? vdb_use(d, db, err, errlen) : VU_OK) && !(rc = vdb_tables(d, &t, err, errlen))) {
            if (wj_parse(&j, t.p, t.n)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the list of its tables cannot be read", path);
            else {
                all = (char **)edit_xcalloc((j.node[0].n + 1ull) * sizeof *all);
                none = (uint8_t *)edit_xcalloc(j.node[0].n + 1ull);
                uint64_t c = 1;
                for (uint32_t k = 0; k < j.node[0].n && !rc; k++, c = wj_next(&j, c)) {
                    none[n] = !vu_get_int(&j, (int64_t)c, "rows", 0);
                    all[n++] = vu_get_str(&j, (int64_t)c, "name");
                    const int64_t p = vu_get(&j, (int64_t)c, "partitions");
                    if (p >= 0 && j.node[p].t == WJ_INT && j.node[p].v.i > 0 && (!table || (all[n - 1] && !strcmp(all[n - 1], table)))) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: '%s' has partitions: vcol cp makes one file of them", path, all[n - 1] ? all[n - 1] : "?");
                }
            }
        }
        if (d) (void)vdb_close(d, x, sizeof x);
        wj_free(&j); free(t.p);
    } else {
        W5FileTables t;
        if (db && strcmp(db, "main")) return vu_fail(err, errlen, VU_E_ARG, "%s is no database file: leave the database out", path);
        if (w5file_tables(path, &t, err, errlen)) return vu_classify(0, err);
        one = !t.named; db = NULL;
        all = (char **)edit_xcalloc((t.n + 1ull) * sizeof *all);
        for (uint32_t k = 0; k < t.n; k++) { all[n++] = t.t[k].name; t.t[k].name = NULL; }
        w5file_tables_free(&t);
    }
    uint32_t hit = 0;
    for (uint32_t k = 0; k < n && !rc; k++) if (all[k] && (!table || !strcmp(all[k], table))) hit++;
    if (!rc && !hit) rc = table ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table '%s'", path, table) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table in it", path);
    if (!rc && name && hit > 1) rc = vu_fail(err, errlen, VU_E_ARG, "%s has several tables: a new name is for one of them", path);
    for (uint32_t k = 0; k < n && !rc; k++) if (all[k] && (!table || !strcmp(all[k], table))) rc = ptq_add(l, v9_strdup(name ? name : all[k]), one ? v9_strdup(path) : vdb_address(path, db ? db : "main", all[k]), bytes / hit, none && none[k], err, errlen);
    for (uint32_t k = 0; k < n; k++) free(all[k]);
    free(all); free(none);
    return rc;
}
static int ptq_files(LpOpt *o, PtqAll *l) {
    const int64_t x = ov_get(&o->d, o->x, "files");
    if (x < 0 || o->d.node[x].t != WJ_ARR || !o->d.node[x].n) return lp_bad(o, "files", "a list with something in it");
    int rc = VU_OK;
    uint64_t c = (uint64_t)x + 1;
    for (uint32_t k = 0; k < o->d.node[x].n && !rc; k++, c = wj_next(&o->d, c)) {
        const WJNode *e = &o->d.node[c];
        if (e->t == WJ_STR) { const char *p = lp_node_text(o, e, "files"); rc = p ? ptq_file(l, p, NULL, NULL, NULL, o->err, o->errlen) : o->rc; continue; }
        if (e->t != WJ_OBJ || lp_known(o, (int64_t)c, PTQ_FILE)) return o->rc ? o->rc : lp_bad(o, "files", "a list of paths, or of objects with path, name, table and database");
        char *v[4]; static const char *const key[] = {"path", "name", "table", "database"};
        for (int q = 0; q < 4; q++) { v[q] = vu_get_str(&o->d, (int64_t)c, key[q]); const int64_t y = ov_get(&o->d, (int64_t)c, key[q]); if (!v[q] && !rc && (!q || (y >= 0 && o->d.node[y].t != WJ_NULL))) rc = lp_bad(o, "files", q ? "objects with texts in them" : "objects with a path"); }
        if (!rc) rc = ptq_file(l, v[0], v[1], v[2], v[3], o->err, o->errlen);
        for (int q = 0; q < 4; q++) free(v[q]);
    }
    return rc;
}
/* every column of a table, as it is */
static int ptq_read(const PtqOne *t, VuBatch *b, char *err, size_t errlen) {
    memset(b, 0, sizeof *b);
    const char *at = t->at;
    if (t->none) {                                                     /* only its columns are written down */
        VuSchema c = {0};
        int rc = vu_schema_read(at, &c, err, errlen);
        for (uint32_t k = 0; k < c.n; k++) c.f[k].nullable = 1;
        if (!rc) rc = c.n ? vu_coerce(b, &c, 0, VU_BAD_FAIL, NULL, NULL, err, errlen) : vu_fail(err, errlen, VU_E_DATA, "a table without columns stays where it is");
        vu_schema_free(&c);
        return rc;
    }
    W5Many *m = w5set_open(at, 2, err, errlen);
    int r = 0;
    if (!m) return vu_classify(0, err);
    b->rows = w5set_rows(m); b->n = w5set_ncols(m); b->in = (W5In *)edit_kept(&b->keep, edit_xcalloc((b->n + 1ull) * sizeof *b->in));
    for (uint32_t k = 0; k < b->n && !r; k++) r = w5_column_in(m, k, &b->in[k], &b->keep, err, errlen);
    w5set_close(m);
    return r ? vu_classify(0, err) : VU_OK;
}
/* a table more, however large it is */
static int ptq_through(const char *path, PtqOne *t, const W5Write *w, char *err, size_t errlen) {
    VuReader *r = NULL; VuBatch b; VuMetrics m;
    if (t->none) {
        int bad = ptq_read(t, &b, err, errlen);
        if (!bad) bad = w5file_table_add(path, t->name, b.in, b.n, w, err, errlen);
        vu_batch_free(&b);
        return bad;
    }
    int rc = vu_open(t->at, NULL, &r, err, errlen);
    if (rc) return rc;
    if (!(rc = vu_no_rows(r, &b, err, errlen))) { rc = w5file_table_add(path, t->name, b.in, b.n, w, err, errlen); vu_batch_free(&b); }
    vu_close(r);
    if (rc) return rc;
    VuWriteOpt o; memset(&o, 0, sizeof o); memset(&m, 0, sizeof m); o.mode = VU_APPEND; o.w = w;
    char *a = vdb_address(path, "main", t->name);
    const char *const one[1] = {t->at};
    rc = vu_merge(one, 1, a, NULL, &o, &m, err, errlen);
    t->rows = m.rows_out;
    free(a);
    return rc;
}
static int ptq_pack(LpOpt *o, const char *path, const W5Write *w, WJBuf *out) {
    char *err = o->err; const size_t errlen = o->errlen;
    const int more = lp_flag(o, "append"), over = lp_flag(o, "replace"), there = vu_exists(path);
    PtqAll l = {NULL, 0};
    int rc = o->rc;
    if (!rc && more && over) rc = lp_bad(o, "append", "given, or 'replace' (one of them)");
    if (!rc && there < 0) rc = vu_fail(err, errlen, there, "%s: it cannot be read", path);
    if (!rc && there && !more && !over) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", path);
    if (!rc) rc = ptq_files(o, &l);
    uint64_t sum = 0;
    for (uint32_t k = 0; k < l.n; k++) sum += l.p[k].bytes;
    if (!rc && more && there) {                                      /* one change: all of them or none */
        W5Lock h;
        if (!(rc = pt_enter(path, 1, VCOL_MAY_CREATE, &h, err, errlen))) {
            for (uint32_t k = 0; k < l.n && !rc; k++) {
                if (l.p[k].bytes > PTQ_WHOLE) { rc = ptq_through(path, &l.p[k], w, err, errlen); continue; }
                VuBatch b;
                if (!(rc = ptq_read(&l.p[k], &b, err, errlen))) { rc = w5file_table_add(path, l.p[k].name, b.in, b.n, w, err, errlen); l.p[k].rows = b.rows; }
                vu_batch_free(&b);
            }
            rc = pt_leave(&h, rc, err, errlen);
        }
    } else if (!rc) {
        VuStage g;
        if (!(rc = vu_stage_open(path, &g, err, errlen))) {
            if (sum <= PTQ_WHOLE) {
                VuBatch *b = (VuBatch *)edit_xcalloc((l.n + 1ull) * sizeof *b);
                W5TableIn *t = (W5TableIn *)edit_xcalloc((l.n + 1ull) * sizeof *t);
                for (uint32_t k = 0; k < l.n && !rc; k++) { rc = ptq_read(&l.p[k], &b[k], err, errlen); t[k].name = l.p[k].name; t[k].in = b[k].in; t[k].n = b[k].n; l.p[k].rows = b[k].rows; }
                if (!rc && w5_write_tables(g.tmp, t, l.n, w, err, errlen)) rc = vu_classify(0, err);
                for (uint32_t k = 0; k < l.n; k++) vu_batch_free(&b[k]);
                free(b); free(t);
            } else for (uint32_t k = 0; k < l.n && !rc; k++) rc = ptq_through(g.tmp, &l.p[k], w, err, errlen);
            if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, over ? VU_REPLACE : VU_CREATE, NULL, err, errlen);
        }
    }
    if (!rc) {
        vu_s(out, "{\"tables\":[");
        for (uint32_t k = 0; k < l.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, l.p[k].name); vpq_n(out, "rows", l.p[k].rows); vu_s(out, "}"); }
        vu_s(out, "]}");
    }
    ptq_free(&l);
    return rc;
}
/* the tables of other files into one new file of a partition set (utils/partitions/sets.h: pack) */
static int vpq_pack(Vpq *p, const char *path, const W5Write *w) {
    PtqAll l = {NULL, 0}; uint32_t first = 0; int rc = ptq_files(p->o, &l);
    VuBatch *b = (VuBatch *)edit_xcalloc((l.n + 1ull) * sizeof *b); W5TableIn *t = (W5TableIn *)edit_xcalloc((l.n + 1ull) * sizeof *t);
    for (uint32_t k = 0; k < l.n && !rc; k++) {                      /* before the first byte is read: a table that a set does not take */
        if (l.p[k].none) rc = vu_fail(p->err, p->errlen, VU_E_DATA, "table '%s' has no rows: a set takes tables with rows", l.p[k].name);
        else if (vpt_table(p->s, l.p[k].name) >= 0) rc = vu_fail(p->err, p->errlen, VU_E_EXISTS, "the set has a table '%s' already", l.p[k].name);
    }
    for (uint32_t k = 0; k < l.n && !rc; k++) { rc = ptq_read(&l.p[k], &b[k], p->err, p->errlen); t[k].name = l.p[k].name; t[k].in = b[k].in; t[k].n = b[k].n; }
    char *stem = v9_strdup(vck_base(path)); stem[strlen(stem) - strlen(PLK_EXT)] = 0;      /* plk_is_name was asked */
    if (!rc) rc = vpt_write_tables(p->s, stem, t, l.n, w, &first, p->err, p->errlen);
    if (!rc) {
        vu_s(p->out, "{\"tables\":[");
        for (uint32_t k = 0; k < l.n; k++) { vu_s(p->out, k ? ",{\"name\":" : "{\"name\":"); vu_q(p->out, l.p[k].name); vpq_n(p->out, "id", first + k); vpq_n(p->out, "rows", b[k].rows); vu_s(p->out, "}"); }
        vu_s(p->out, "]}");
    }
    for (uint32_t k = 0; k < l.n; k++) vu_batch_free(&b[k]);
    free(b); free(t); free(stem); ptq_free(&l);
    return rc;
}
/* the name of a table as one of a file that every system takes: what does not fit becomes _, and -2, -3 .. stands behind one that is taken */
static char *ptq_file_name(const char *folder, const char *name, char *const *taken, uint32_t n) {
    static const char *const devices[] = {"con", "prn", "aux", "nul", "com", "lpt"};
    size_t l = strlen(name);
    if (l > 180) { l = 180; while (l && ((uint8_t)name[l] & 0xC0) == 0x80) l--; }
    char *s = (char *)edit_xmalloc(l + 2), *o = (char *)edit_xmalloc(strlen(folder) + l + 40);
    memcpy(s + 1, name, l); s[l + 1] = 0; *s = '_';
    for (size_t k = 1; k <= l; k++) if (strchr("/\\:*?\"<>|", s[k])) s[k] = '_';
    while (l && (s[l] == '.' || s[l] == ' ')) s[l--] = '_';          /* only the last ones, and each once */
    char *u = s + 1;
    if (*u == '.') *u = '_';
    for (size_t k = 0; k < sizeof devices / sizeof *devices; k++) {
        const size_t d = strcspn(u, "."), z = d == 4 && k > 3 && u[3] >= '0' && u[3] <= '9' ? 3 : d;
        if (z == 3 && (u[0] | 32) == devices[k][0] && (u[1] | 32) == devices[k][1] && (u[2] | 32) == devices[k][2] && (d == 3 ? k < 4 : 1)) { u = s; break; }
    }
    for (uint32_t t = 1;; t++) {
        int hit = 0;
        if (t == 1) sprintf(o, "%s/%s.vcol", folder, u); else sprintf(o, "%s/%s-%u.vcol", folder, u, t);
        for (uint32_t k = 0; k < n && !hit; k++) hit = !v9_strcasecmp(taken[k], o);
        if (!hit) break;
    }
    free(s);
    return o;
}
static int ptq_unpack(LpOpt *o, const char *path, const W5Write *w, WJBuf *out) {
    char *err = o->err; const size_t errlen = o->errlen;
    const char *to = lp_text(o, "to");
    const int over = lp_flag(o, "replace");
    uint32_t nn = 0;
    const char *const *names = lp_texts(o, "tables", &nn);
    if (!o->rc && (!to || !*to)) lp_bad(o, "to", "given: the folder for the files");
    PtqAll l = {NULL, 0};
    int rc = o->rc;
    if (!rc && vdb_is(path) == 1) rc = vu_fail(err, errlen, VU_E_ARG, "%s is a database file: vcol db FILE to-plain makes a file of a table", path);
    if (!rc && !nn) rc = ptq_file(&l, path, NULL, NULL, NULL, err, errlen);
    for (uint32_t k = 0; k < nn && !rc; k++) rc = ptq_file(&l, path, NULL, names[k], NULL, err, errlen);
    char **file = (char **)edit_xcalloc((l.n + 1ull) * sizeof *file);
    V9Stat st;
    const int fresh = !rc && v9_stat(to, &st);
    if (!rc && !fresh && !V9_ISDIR(st.st_mode)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it is no folder", to);
    if (fresh && v9_mkdir(to)) rc = VU_SYS(to);
    for (uint32_t k = 0; k < l.n && !rc; k++) {
        file[k] = ptq_file_name(to, l.p[k].name, file, k);
        if (!over && vu_exists(file[k])) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", file[k]);
    }
    uint32_t made = 0;
    for (; made < l.n && !rc; made++) {
        VuWriteOpt q; VuMetrics m; memset(&q, 0, sizeof q); memset(&m, 0, sizeof m); q.mode = over ? VU_REPLACE : VU_CREATE; q.w = w;
        const char *const one[1] = {l.p[made].at};
        if ((rc = vu_merge(one, 1, file[made], NULL, &q, &m, err, errlen))) break;
        l.p[made].rows = m.rows_out;
    }
    if (rc && !over) while (made) v9_unlink(file[--made]);           /* those are of this call: none of them was there before */
    if (rc && fresh) cv_rmdir(to);
    if (!rc) {
        vu_s(out, "{\"tables\":[");
        for (uint32_t k = 0; k < l.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, l.p[k].name); vu_s(out, ",\"file\":"); vu_q(out, file[k]); vpq_n(out, "rows", l.p[k].rows); vu_s(out, "}"); }
        vu_s(out, "]}");
    }
    for (uint32_t k = 0; k < l.n; k++) free(file[k]);
    free(file); free((void *)names); ptq_free(&l);
    return rc;
}

/* 0: only reads, 1: changes the file; -1: no such command */
static int ptq_changes(const char *what) {
    static const char *const all[] = {"list", "unpack", "add", "drop", "rename", "pack"};
    for (int k = 0; what && k < 6; k++) if (!strcmp(what, all[k])) return k > 1;
    return -1;
}
static int ptq_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    const uint64_t was = out->n;
    W5Write w; w5_write_defaults(&w);
    o->err = err; o->errlen = errlen;
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path"), *table = lp_text(o, "table"), *to = lp_text(o, "to");
    w.level = (int)lp_in(o, o->x, "level", w.level, 1, 22);
    if (!o->rc && ptq_changes(what) < 0) lp_bad(o, "do", "list, add, drop, rename, pack or unpack");
    if (!o->rc && (!path || !*path)) lp_bad(o, "path", "given");
    if (o->rc) return o->rc;
    const int add = !strcmp(what, "add"), drop = !strcmp(what, "drop"), name = !strcmp(what, "rename");
    if ((add || drop || name) && (!table || !*table)) return lp_bad(o, "table", "given");
    int rc;
    if (add) {
        Vpq p = {o, err, errlen, NULL, out}; VuBatch b; memset(&b, 0, sizeof b);
        if (!(rc = vpq_from(&p, &b)) && !(rc = w5file_table_add(path, table, b.in, b.n, &w, err, errlen))) { vu_s(out, "{\"rows\":"); wj_uint(b.rows, out); vu_s(out, "}"); }
        vu_batch_free(&b);
    } else if (drop) rc = w5file_table_drop(path, table, err, errlen);
    else if (name) rc = to && *to ? w5file_table_rename(path, table, to, err, errlen) : lp_bad(o, "to", "given: the new name");
    else if (!strcmp(what, "pack")) rc = ptq_pack(o, path, &w, out);
    else if (!strcmp(what, "unpack")) rc = ptq_unpack(o, path, &w, out);
    else {
        W5FileTables t;
        rc = w5file_tables(path, &t, err, errlen) ? vu_classify(0, err) : VU_OK;
        if (!rc) {
            vu_s(out, "{\"tables\":[");
            for (uint32_t k = 0; k < t.n; k++) { vu_s(out, k ? ",{\"name\":" : "{\"name\":"); vu_q(out, t.t[k].name); vpq_n(out, "id", t.t[k].id); vpq_n(out, "rows", t.t[k].rows); vu_s(out, "}"); }
            vu_s(out, t.named ? "],\"named\":true}" : "],\"named\":false}");
            w5file_tables_free(&t);
        }
    }
    if (!rc && out->n == was) vu_s(out, "{}");
    if (rc) out->n = was;
    return rc;
}
int vcol_tables(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o; int rc = lp_open(&o, options, n, PTQ_NAMES, err, errlen);
    if (!rc) rc = ptq_do(&o, out, err, errlen);
    lp_close(&o);
    return rc;
}
