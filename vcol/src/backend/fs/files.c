/* files.c: data files beside the main one: NAME.data/1.vcol, 2.vcol .. Part of vcol.c.
 * Each is a database file with the table "data", as the main one has it, and a table "member" with the random number of the set and its own number, so that a file of another set is never read.
 * WHO NAMES WHAT. Only the main file says which blobs there are and in which data file each one lies. Order of a change: the bytes into the data file, flushed, then the commit of the main file. After
 *   a crash in between a data file has blobs that nobody names. Their numbers are given again; then the partition of that number has two rows, and the last one is right.
 * WRITERS. Whoever writes has the turn of the main file, so there is only one writer for all data files as well.
 * Names of data files are made from the name of the main file and a number. No name from inside a file is ever opened. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_files_part_of_vcol_c;
#else

static const FsCol fsd_member[3] = {{"set_a", 'u', 0}, {"set_b", 'u', 0}, {"number", 'u', 0}};

static char *fsd_path(const Vfs *v, uint64_t no, const char *end) {   /* free(). no 0: the folder */
    const size_t n = strlen(v->file) + strlen(end) + 48;
    char *p = (char *)box_xmalloc(n);
    if (no) snprintf(p, n, "%s.data/%llu.vcol%s", v->file, VU_U(no), end); else snprintf(p, n, "%s.data", v->file);
    return p;
}
static int fsd_shut(Vfs *v, FsData *f, char *err, size_t errlen) {
    if (!f->d) return VU_OK;
    fst_data_close(v);                                                /* it may read from there */
    const int rc = vdb_close(f->d, err, errlen);
    memset(f, 0, sizeof *f);
    return rc;
}
static void fsd_close(Vfs *v) { char e[8]; for (uint32_t k = 0; k < FST_FILES; k++) fsd_shut(v, &v->file_of[k], e, sizeof e); }
static int fsd_is_ours(const Vfs *v, Vdb *d, uint64_t no, char *err, size_t errlen) {
    uint64_t x[3] = {0};
    err[0] = 0;
    int rc = vdb_use(d, FST_DB, err, errlen);
    W5Many *s = rc ? NULL : vdb_table(d, "member", err, errlen);
    int ok = s && w5set_rows(s) == 1;
    for (uint32_t c = 0; c < 3 && ok; c++) {
        W5Val w;
        const int64_t k = w5set_find_name(s, (const uint8_t *)fsd_member[c].name, (uint32_t)strlen(fsd_member[c].name));
        memset(&w, 0, sizeof w);
        ok = k >= 0 && !w5set_values(s, (uint32_t)k, 0, 1, &w, err, errlen) && w.rows == 1 && w.kind == W5V_NUMBERS && w.k == 'u' && w.w == 8 && !(w.valid && !w.valid[0]);
        if (ok) memcpy(&x[c], w.data, 8);
        w5v_free(&w);
    }
    if (s) w5set_close(s);
    return ok && x[0] == v->st.s[FSS_SET_A] && x[1] == v->st.s[FSS_SET_B] && x[2] == no ? VU_OK : FST_BAD("%s.data/%llu.vcol does not belong to this file system", v->file, VU_U(no));
}
static int fsd_open(Vfs *v, uint64_t no, FsData **out, char *err, size_t errlen) {
    FsData *f = NULL;
    for (uint32_t k = 0; k < FST_FILES; k++) {
        FsData *x = &v->file_of[k];
        if (x->d && x->no == no) { x->used = ++v->file_used; *out = x; return VU_OK; }
        if (!x->in && (!f || !x->d || (f->d && x->used < f->used))) f = x;      /* a free one, or the one that was not used for longest */
    }
    if (!f) return vu_fail(err, errlen, VU_E_LIMIT, "file system: too many data files in one change");
    int rc = fsd_shut(v, f, err, errlen);
    if (rc) return rc;
    char *path = fsd_path(v, no, "");
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.wait_ms = v->o.wait_ms; o.durability = v->o.durability; o.read_only = v->o.read_only; o.idle_ms = v->o.idle_ms;
    if (vu_exists(path) == 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s is missing. It belongs to %s and has bytes of its files", path, v->file);
    if (!rc) rc = vdb_open(path, &o, &f->d, err, errlen);
    if (!rc && (rc = fsd_is_ours(v, f->d, no, err, errlen))) { char e[8]; vdb_close(f->d, e, sizeof e); f->d = NULL; }
    free(path);
    if (rc) { memset(f, 0, sizeof *f); return rc; }
    f->no = no; f->used = ++v->file_used;
    *out = f;
    return VU_OK;
}
/* a new data file. It gets its name when it is whole */
static int fsd_make(Vfs *v, uint64_t no, char *err, size_t errlen) {
    char *dir = fsd_path(v, 0, ""), *path = fsd_path(v, no, ""), *tmp = fsd_path(v, no, ".new");
    int rc = VU_OK;
    Vdb *d = NULL;
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.idle_ms = UINT32_MAX;
    const int there = vu_exists(path);
    if (there < 0) rc = vu_fail(err, errlen, VU_E_IO, "%s: it cannot be told whether it is there", path);
    if (rc || there) goto out;                                        /* from a change that did not come to its end. fsd_open looks whose it is */
    if (sys_mkdir(dir, 0700) && errno != EEXIST) { const int e = errno; rc = vu_fail(err, errlen, sys_classify(e), "%s: %s", dir, sys_strerror(e)); goto out; }
    if (sys_is_link(dir) == 1) { rc = vu_fail(err, errlen, VU_E_PERM, "%s is a link: the data files have to lie beside the file", dir); goto out; }
    if ((rc = vu_remove(tmp, 1, err, errlen)) || (rc = vdb_init(tmp, FST_DB, err, errlen))) goto out;
    if (!(rc = vdb_open(tmp, &o, &d, err, errlen))) rc = vdb_use(d, FST_DB, err, errlen);
    for (int k = 0; k < 2 && !rc; k++) {
        FsRows c;
        VdbTable t;
        fst_rows_new(&c, k ? fsd_member : fst_tab[FST_DATA].col, k ? 3 : fst_ncols(FST_DATA), k ? 1 : 0);
        if (k) { fst_set_u(&c, 0, 0, v->st.s[FSS_SET_A]); fst_set_u(&c, 1, 0, v->st.s[FSS_SET_B]); fst_set_u(&c, 2, 0, no); }
        memset(&t, 0, sizeof t);
        t.name = k ? "member" : fst_tab[FST_DATA].name; t.cols = c.in; t.ncols = c.n; t.storage = k ? NULL : fst_tab[FST_DATA].storage;
        t.block.form = VDB_SQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH;
        rc = vdb_create(d, &t, err, errlen);
        fst_rows_free(&c);
    }
    if (d) { char e[300] = ""; const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    if (!rc) rc = vdb_move(tmp, path, err, errlen);
out:
    free(dir); free(path); free(tmp);
    return rc;
}
/* where the next blob with so many packed bytes goes: *no 0: into this file */
static int fsd_next(Vfs *v, uint64_t packed, uint64_t *no, char *err, size_t errlen) {
    uint64_t *s = v->st.s;
    int rc = VU_OK;
    *no = 0;
    if (s[FSS_FILE_MOST]) {
        if (s[FSS_FILE_BYTES] && s[FSS_FILE_BYTES] + packed > s[FSS_FILE_MOST]) {
            if (s[FSS_FILE] >= VFS_ID_MOST) return vu_fail(err, errlen, VU_E_FULL, "file system: no free numbers for data files are left");
            if ((rc = fsd_make(v, s[FSS_FILE] + 1, err, errlen))) return rc;
            s[FSS_FILE]++; s[FSS_FILE_BYTES] = 0;
        }
        *no = s[FSS_FILE];
    }
    if (*no || !s[FSS_FILE]) s[FSS_FILE_BYTES] += packed;
    return rc;
}
static int fsd_put(Vfs *v, uint64_t no, FsRows *w, char *err, size_t errlen) {      /* a row of "data" */
    FsData *f;
    W5Op op;
    if (!no) return fst_change(v, FST_DATA, W5OP_APPEND, NULL, 0, w, err, errlen);
    int rc = fsd_open(v, no, &f, err, errlen);
    if (!rc && !f->in && !(rc = vdb_begin(f->d, 1, err, errlen))) f->in = 1;
    if (rc) return rc;
    memset(&op, 0, sizeof op);
    op.op = W5OP_APPEND; op.in = w->in; op.ncols = w->n;
    return vdb_change(f->d, fst_tab[FST_DATA].name, &op, 1, err, errlen);
}
static int fsd_commit(Vfs *v, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint32_t k = 0; k < FST_FILES && !rc; k++) if (v->file_of[k].in && !(rc = vdb_commit(v->file_of[k].d, err, errlen))) v->file_of[k].in = 0;
    return rc;
}
static void fsd_rollback(Vfs *v) {
    for (uint32_t k = 0; k < FST_FILES; k++) { FsData *f = &v->file_of[k]; if (f->in && f->d->in) vdb_rollback(f->d, NULL, NULL, 0); f->in = 0; }
}
#endif

/* is there a file system at path that has data files now? For the versions, which copy one file */
static int vfs_beside(const char *path) {
    char at[4200]; V9Stat st; char e[300]; Vfs *v = NULL; VfsOpt o; int is = 0;
    if (snprintf(at, sizeof at, "%s.data", path) >= (int)sizeof at || v9_stat(at, &st) || !V9_ISDIR(st.st_mode)) return 0;
    memset(&o, 0, sizeof o); o.read_only = 1;
    if (vfs_open(path, &o, &v, e, sizeof e)) return 0;                /* another file that is called so */
    for (uint64_t k = v->st.s[FSS_FILE]; k && !is; k--) is = snprintf(at, sizeof at, "%s.data/%llu.vcol", path, VU_U(k)) < (int)sizeof at && !v9_stat(at, &st);
    (void)vfs_close(v, e, sizeof e);
    return is;
}
/* What lies beside a file system goes along with it. what 0: is there room for it under the new name? 1: copy it, 2: it gets the new name, 3: it goes away again. A copy: the main file first, then this. A blob that the main
 * file names is in its data file before, and stays there until one vfs_clean after nobody names it; vfs_along_whole looks whether two of them came in between */
static int fsd_number(const char *s) { size_t n = 0; while (s[n] >= '0' && s[n] <= '9') n++; return n && n < 20 && s[0] != '0' && !strcmp(s + n, ".vcol"); }
static int fsd_rename(const char *a, const char *b) {                  /* a folder */
#ifdef _WIN32
    if (MoveFileExA(a, b, MOVEFILE_WRITE_THROUGH)) return 0;
    errno = GetLastError() == ERROR_NOT_SAME_DEVICE ? EXDEV : EACCES; return -1;
#else
    return rename(a, b);
#endif
}
static int vfs_along(const char *from, const char *to, int what, char *err, size_t errlen) {
    char *a = vu_join(from, ".data"), *b = vu_join(to, ".data"), **name = NULL; V9Stat st, at; int rc = VU_OK, made = 0, some = 0;
    const int64_t n = v9_stat(what == 3 ? b : a, &st) || !V9_ISDIR(st.st_mode) ? 0 : sys_names(what == 3 ? b : a, &name);
    if (n < 0) rc = VU_SYS(a);
    for (int64_t k = 0; k < n; k++) some |= fsd_number(name[k]);
    if (some && what < 3 && !v9_stat(b, &at)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already, and what lies beside %s has to go there", b, from);
    else if (some && sys_is_link(what == 3 ? b : a) == 1) rc = vu_fail(err, errlen, VU_E_PERM, "%s is a link: the data files have to lie beside the file", what == 3 ? b : a);
    else if (some && what == 2) { if (fsd_rename(a, b)) rc = VU_SYS(b); }
    else if (some && what == 1) {
        if (sys_mkdir(b, 0700)) rc = VU_SYS(b); else made = 1;
        for (int64_t k = 0; k < n && !rc; k++) if (fsd_number(name[k])) { char *p = vu_path(a, name[k]), *q = vu_path(b, name[k]); rc = vdb_backup_go(p, q, 0, err, errlen); free(p); free(q); }
        if (!rc) { v9_fsync_dir(b); char *d = vu_dir_of(b); v9_fsync_dir(*d ? d : "."); free(d); }
    }
    if ((rc && made) || (some && what == 3)) {                        /* only names that this wrote */
        for (int64_t k = 0; k < n; k++) if (fsd_number(name[k])) { char *q = vu_path(b, name[k]); v9_unlink(q); tmp_beside(q); free(q); }
        (void)cv_rmdir(b);
    }
    for (int64_t k = 0; k < n; k++) free(name[k]);
    if (n >= 0) free(name);
    free(a); free(b); return rc ? rc : what == 1 ? some : VU_OK;      /* 1: there was something to copy */
}
