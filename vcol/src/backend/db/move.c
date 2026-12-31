/* move.c: another name for a file (db.h, vdb_move). What belongs to it by its name goes along: the programs and rights (.qvcol), summaries and pages (.dvcol), the history (.vcol.hist), signatures (.sig), its versions (NAME.ver.lku and the folder NAME.versions).
 *
 * The programs come first: they are copied to the new name, then the data get it, then the old copy goes. So there is no moment, and no power cut, in which the data are somewhere without their rights.
 * What a stopped move leaves is the old or the new file, whole and with all that belongs to it, and perhaps second copies under the other name: the next move of the same file takes them over. */
#if defined(__linux__)
#include <sys/syscall.h>
#endif

/* never over a file that is there */
static int mv_name(const char *from, const char *to, char *err, size_t errlen) {
    if (name_kind(to)) return name_says(name_kind(to), to, err, errlen);      /* whatever name_own says: that is about the old name */
#if defined(_WIN32)
    if (MoveFileExA(from, to, MOVEFILE_WRITE_THROUGH)) return VU_OK;
    errno = GetLastError() == ERROR_ALREADY_EXISTS || GetLastError() == ERROR_FILE_EXISTS ? EEXIST : GetLastError() == ERROR_NOT_SAME_DEVICE ? EXDEV : EACCES;
#else
#if defined(__linux__) && defined(SYS_renameat2)
    if (!syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, to, 1)) return VU_OK;      /* 1: RENAME_NOREPLACE */
    if (errno == EINVAL || errno == ENOSYS)                           /* a file system that cannot say it in one step */
#endif
    { V9Stat st; if (!v9_stat(to, &st)) errno = EEXIST; else if (!rename(from, to)) return VU_OK; }
#endif
    if (errno == EEXIST) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", to);
    if (errno == EXDEV) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: on another disk: make a copy there and delete this one", to);
    return VU_SYS(from);
}
/* What lies beside the data gets the new name as a second one before the data move, and loses the old one afterwards: so it is beside them whenever the program is stopped. Where a disk knows no second
 * names it moves right after them */
static const char *const mv_beside[] = {".hist", ".hist.wal", ".sig"};
#define MV_BESIDE 3
static int mv_one(const char *a, const char *b) { V9Stat x, y; return vcf_twins(a, b) || (!v9_stat(a, &x) && !v9_stat(b, &y) && x.st_ino && x.st_ino == y.st_ino && x.st_dev == y.st_dev); }      /* two names of the same bytes? */
static int mv_there(const char *path, const char *end) { char *p = vu_join(path, end); V9Stat st; const int is = !v9_stat(p, &st); free(p); return is; }
/* step 0: may the new names be taken? 1: second names, 2: the old names go, 3: the second names go again */
static int mv_with(const char *path, const char *to, int step, char *err, size_t errlen) {
    int rc = VU_OK, mine = 0;
    for (int z = 0; z < MV_BESIDE && !rc; z++) {
        const int k = step == 2 ? MV_BESIDE - 1 - z : z;             /* the history itself goes last: by it the rest is known */
        char *a = vu_join(path, mv_beside[k]), *b = vu_join(to, mv_beside[k]), e[400]; V9Stat st;
        const int from = !v9_stat(a, &st), there = !v9_stat(b, &st), same = from && there && mv_one(a, b);
        if (!k) mine = same;                                          /* a move of this file was stopped: what else is there is of it as well */
        if (step == 0) { if (there && !same && !(k == 1 && mine)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", b); }
        else if (step == 1) { if (there && !same) v9_unlink(b); if (from && !same) (void)v9_link(a, b); }
        else if (step == 2) { if (same) v9_unlink(a); else if (from && !there && mv_name(a, b, e, sizeof e)) VCOL_LOG_WARN(VCOL_SUB_DB, "move: %s", e); }
        else if (same) v9_unlink(b);
        free(a); free(b);
    }
    return rc;
}
/* programs (pages 0), pages (1) and what has their form (2 ..: dv_sorts). What is there already is that of a move that was stopped: the same bytes */
static int mv_programs(const char *path, const char *to, int pages, char *err, size_t errlen) {
    char *a = pages ? dv_side(path, pages - 1) : qv_path(path), *b = pages ? dv_side(to, pages - 1) : qv_path(to); V9Stat st; int rc = VU_OK; const uint64_t room = pages ? DV_ROOM : QV_ROOM;
    if (v9_stat(b, &st)) rc = pages ? dv_copy_one(path, to, pages - 1, 1, err, errlen) : qv_copy(path, to, 1, err, errlen);
    else {
        uint64_t na = 0, nb = 0; char no[300]; uint8_t *x = v9_stat(a, &st) ? NULL : vd_slurp(a, room, &na, no, sizeof no), *y = vd_slurp(b, room, &nb, no, sizeof no);
        if (!x || !y || na != nb || memcmp(x, y, (size_t)na)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", b);
        free(x); free(y);
    }
    free(a); free(b); return rc;
}
/* ---- the versions: a lookup file and a folder, whose names stand in that file. First the new lookup file, then the folder, then the data, then the old lookup file goes. Stopped in between, the same command
 * once more goes on: what is under the new name is of the same family then */
typedef struct { char *lku, *lku2, *sub, *sub2; Vvl *p; W5Lock *busy; uint32_t nbusy; int moved; } MvVer;
static void mv_ver_let(MvVer *m) { for (uint32_t k = 0; k < m->nbusy; k++) w5box_unlock(&m->busy[k]); m->nbusy = 0; }
static void mv_ver_free(MvVer *m) { mv_ver_let(m); vvl_close(m->p); free(m->busy); free(m->lku); free(m->lku2); free(m->sub); free(m->sub2); memset(m, 0, sizeof *m); }
static char *mv_ver_sub(const char *lku) { char *stem = vu_dup(lku, strlen(lku) - strlen(VVL_EXT)), *o = vu_join(stem, ".versions"); free(stem); return o; }
static int mv_ver_family(const char *lku, const uint8_t family[16]) {      /* 1: a lookup file of these versions */
    Vvl *p = NULL; char e[300]; if (vvl_open(lku, 0, &p, e, sizeof e)) return 0;
    const int same = !memcmp(vvl_head(p)->family, family, 16); vvl_close(p); return same;
}
/* the new lookup file and the folder; nothing is done when the file has no versions */
static int mv_ver_go(MvVer *m, const char *path, const char *to, char *err, size_t errlen) {
    memset(m, 0, sizeof *m); if (!vvr_is(path)) return VU_OK;
    const char *was = v9_base(path), *now = v9_base(to), *a, *b; uint64_t nb = 0, nf = 0; int rc, ours = 0;
    m->lku = vvr_lku_of(path); m->lku2 = vvr_lku_of(to); m->sub = mv_ver_sub(m->lku); m->sub2 = mv_ver_sub(m->lku2); a = v9_base(m->sub); b = v9_base(m->sub2);
    if ((rc = vvl_open(m->lku, 0, &m->p, err, errlen))) return rc;
    (void)vvl_branches(m->p, &nb); const PlkFile *f = vvl_files(m->p, &nf); const size_t la = strlen(a), lw = strlen(was);
    for (uint64_t k = 0; k < nf; k++) ours |= f[k].flags & VVL_F_WORK && f[k].name_len == lw && !memcmp(vvl_text(m->p, f[k].name_off), was, lw);
    if (!ours) { mv_ver_free(m); return VU_OK; }                     /* versions of another file with a name like this one: NAME.ptn.lku */
    for (uint64_t k = 0; k < nf && !rc; k++) {
        const char *n = vvl_text(m->p, f[k].name_off); const uint32_t l = f[k].name_len;
        if (!(f[k].flags & VVL_F_REMOVED) && !(l == lw && !memcmp(n, was, lw)) && !(l > la && !memcmp(n, a, la) && n[la] == '/')) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: its versions have a file elsewhere: %.*s", path, (int)l, n);
    }
    const int other = strcmp(m->lku, m->lku2) != 0; V9Stat st;
    if (!rc && other && !v9_stat(m->lku2, &st) && !mv_ver_family(m->lku2, vvl_head(m->p)->family)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", m->lku2);
    const int there = !v9_stat(m->sub, &st), new = other && !v9_stat(m->sub2, &st);
    if (!rc && new && (there || v9_stat(m->lku2, &st))) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", m->sub2);
    if (rc) return rc;
    m->busy = (W5Lock *)edit_xcalloc((size_t)(nb + 1) * sizeof *m->busy);      /* nobody commits, merges or cleans up meanwhile */
    for (uint64_t k = 0; k < nb && there && !rc; k++) { char t[48]; snprintf(t, sizeof t, "/branch-%llu", VU_U(k)); char *p = vu_join(m->sub, t); if (lock_name(p, &m->busy[m->nbusy], err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; } else m->nbusy++; free(p); }
    vvl_close(m->p); m->p = NULL; if (rc || (rc = vvl_open(m->lku, 1, &m->p, err, errlen))) return rc;
    const VvlHead *h = vvl_head(m->p); VvlBase w; WJBuf t = {0}; memset(&w, 0, sizeof w); memcpy(w.family, h->family, 16);
    w.state = h->state; w.next_version = h->next_version; w.most_diffs = h->most_diffs; w.most_percent = h->most_percent; w.ecc = h->ecc;
    w.versions = vvl_versions(m->p, &w.nversions); w.branches = vvl_branches(m->p, &w.nbranches); w.labels = vvl_labels(m->p, &w.nlabels); w.changes = vvl_changes(m->p, &w.nchanges);
    f = vvl_files(m->p, &nf); PlkFile *g = (PlkFile *)edit_xcalloc((size_t)(nf + 1) * sizeof *g); if (nf) memcpy(g, f, (size_t)nf * sizeof *g);
    const uint64_t nt = vvl_bytes(m->p, VVL_SEC_TEXTS); if (nt) wjb_put(&t, vvl_text(m->p, 0), nt);
    for (uint64_t k = 0; k < nf; k++) {
        const char *n = vvl_text(m->p, f[k].name_off); const uint32_t l = f[k].name_len; const uint64_t at = t.n;
        if (l == lw && !memcmp(n, was, lw)) vu_s(&t, now); else if (l > la && !memcmp(n, a, la) && n[la] == '/') { vu_s(&t, b); wjb_put(&t, n + la, l - la); } else continue;
        g[k].name_off = at; g[k].name_len = (uint32_t)(t.n - at);
    }
    w.files = g; w.nfiles = nf; w.texts = t.p; w.ntexts = t.n;
#ifdef _WIN32
    if (!other) { vvl_close(m->p); m->p = NULL; }                    /* an open file cannot be replaced there */
#endif
    rc = vvl_write(m->lku2, &w, err, errlen); free(g); free(t.p);
#ifdef _WIN32
    mv_ver_let(m);                                                    /* and a folder with open files in it gets no other name */
#endif
    if (!rc && other && there) { if ((rc = mv_name(m->sub, m->sub2, err, errlen))) v9_unlink(m->lku2); else m->moved = 1; }
    return rc;
}
/* ok: the data have the new name; else everything goes back */
static void mv_ver_end(MvVer *m, const char *path, const char *to, int ok) {
    if (m->lku && strcmp(m->lku, m->lku2)) {
        char e[300];
        if (ok) { vvl_close(m->p); m->p = NULL; v9_unlink(m->lku); }
        else if (!m->moved || !mv_name(m->sub2, m->sub, e, sizeof e)) v9_unlink(m->lku2); else VCOL_LOG_WARN(VCOL_SUB_DB, "move: %s", e);
    } else if (m->lku && !ok) { MvVer back; char e[300]; vvl_close(m->p); m->p = NULL; mv_ver_let(m); if (mv_ver_go(&back, to, path, e, sizeof e)) VCOL_LOG_WARN(VCOL_SUB_DB, "move: %s", e); mv_ver_free(&back); }
    mv_ver_free(m);
}
static void mv_back(const char *p, const char *b) { V9Stat st; if (!v9_stat(p, &st)) v9_unlink(b); }
static void mv_back_all(const char *path, const char *to) { for (int k = 0; k <= DV_SORTS; k++) { char *a = k ? dv_side(path, k - 1) : qv_path(path), *b = k ? dv_side(to, k - 1) : qv_path(to); mv_back(a, b); free(a); free(b); } }
/* nobody writes; the file is whole without its log */
static int mv_held(const char *path, const char *to, char *err, size_t errlen) {
    char *p = qv_path(path), *g = dv_path(path); W5Lock l = {-1, -1}, m = {-1, -1}; int rc = lock_name(p, &l, err, errlen) || lock_name(g, &m, err, errlen) ? vu_classify(0, err) : VU_OK;      /* nor the programs and pages */
    if (!rc && !vt_alone(path)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: somebody reads it", path);      /* a writer under the new name would not see them */
    if (!rc && !(rc = mv_with(path, to, 0, err, errlen)) && !(rc = mv_programs(path, to, 0, err, errlen))) {
        for (int k = 1; k <= DV_SORTS && !rc; k++) rc = mv_programs(path, to, k, err, errlen);
        if (rc) mv_back_all(path, to);
        else {
            hst_close(path); (void)mv_with(path, to, 1, err, errlen);
            MvVer ver; rc = mv_ver_go(&ver, path, to, err, errlen);
            if (!rc) rc = mv_name(path, to, err, errlen);
            else mv_ver_free(&ver);
            if (ver.lku) mv_ver_end(&ver, path, to, !rc);
            if (rc) { mv_back_all(path, to); (void)mv_with(path, to, 3, NULL, 0); }
            else {
                v9_unlink(p); dv_unlink(path);
                (void)mv_with(path, to, 2, NULL, 0);
                char *a = vu_dir_of(path), *b = vu_dir_of(to); v9_fsync_dir(b); if (strcmp(a, b)) v9_fsync_dir(a); free(a); free(b);
            }
        }
    }
    w5box_unlock(&m); w5box_unlock(&l); free(p); free(g); return rc;
}
static int mv_go(const char *path, const char *to, char *err, size_t errlen) {
    VU_ERR; VHead h; V9Stat st, was; char e[300];
    if (!path || !*path || !to || !*to || vt_is(path) || vt_is(to)) return vu_fail(err, errlen, VU_E_ARG, "two names of files are needed");
    if (vt_tx) return vu_fail(err, errlen, VU_E_ARG, "not inside a transaction");
    { const int own = name_own; name_own = 0; const int no = vcol_name_free(to, err, errlen); name_own = own; if (no) return no; }
    if (v9_stat(path, &was)) return VU_SYS(path);
    if (!V9_ISREG(was.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a file", path);
    if (!v9_stat(to, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", to);
    static const char *const left[] = {".wal", ".repl"};
    for (size_t k = 0; k < sizeof left / sizeof *left; k++) if (mv_there(to, left[k])) return vu_fail(err, errlen, VU_E_EXISTS, "%s%s: it exists already", to, left[k]);
    if (vvr_hook_file(path) || hdr_head(path, &h) <= 0) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: only a file of Vcol gets another name here", path);
    if (h.history) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a history goes with its file", path);
    if (h.flags & VCOL_F_PARTITION || h.state & (VCOL_S_VERSION | VCOL_S_DIFF) || vvl_is_name(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: other files know it by this name: it belongs to a set or to versions", path);
    if (mv_there(path, ".repl")) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it has replicas, or is one", path);
    if (may_go(path, VCOL_MAY_WRITE, err, errlen)) return VU_E_PERM;
    int rc; char *const was_real = asv_real(path);                    /* asv_along: by its whole old name, which nobody can look up any more */
    if (vdb_is(path) == 1) {
        VdbOpt o; Vdb *d = NULL; W5Lock l; int ready = 0; memset(&o, 0, sizeof o); o.wait_ms = 10000;
        if ((rc = vdb_open(path, &o, &d, err, errlen))) { free(was_real); return rc; }
        for (int k = 0; !rc && !ready; k++) {                        /* the lock of a writer, without a look of our own at the file: that would count as a reader */
            if ((rc = vdb_wal(d, 0, err, errlen)) || (rc = vd_enter(d, 0, &l, err, errlen))) break;
            ready = !vt_tx->r->salt;
            if (!ready) { vd_leave(d, &l, VU_E_OTHER, e, sizeof e); if (k == 20) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: others are writing it", path); }
        }
        if (!rc && !(rc = vfs_along(path, to, 0, err, errlen)) && !(rc = vfs_along(path, to, 2, err, errlen)) && (rc = mv_held(path, to, err, errlen))) (void)vfs_along(to, path, 2, NULL, 0);      /* what lies beside a file system */
        if (ready) vd_leave(d, &l, VU_E_OTHER, e, sizeof e);         /* nothing was changed in it */
        vdb_close(d, e, sizeof e);
    } else {
        W5Lock l;
        if (lock_wait(path, &l, err, errlen)) { free(was_real); return vu_classify(0, err); }
        rc = mv_held(path, to, err, errlen);
        w5box_unlock(&l);
    }
    if (!rc && vhs_is(to)) (void)vhs_note(to, VHS_RENAME, e, sizeof e);
    if (!rc) asv_along(was_real, to, 1);
    free(was_real);
    return rc;
}
int vdb_move(const char *path, const char *to, char *err, size_t errlen) {
    name_own++;                                                       /* data that have a kept name since before it was kept get another one by this call only */
    const int rc = mv_go(path, to, err, errlen);
    name_own--;
    return rc;
}
