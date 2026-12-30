/* move.c: another name for a file (db.h, vdb_move). What belongs to it by its name goes along: the programs and rights (.qvcol), summaries and pages (.dvcol), the history (.vcol.hist), signatures (.sig).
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
/* programs and pages. What is there already is that of a move that was stopped: the same bytes */
static int mv_programs(const char *path, const char *to, int pages, char *err, size_t errlen) {
    char *a = pages ? dv_path(path) : qv_path(path), *b = pages ? dv_path(to) : qv_path(to); V9Stat st; int rc = VU_OK; const uint64_t room = pages ? DV_ROOM : QV_ROOM;
    if (v9_stat(b, &st)) rc = (pages ? dv_copy : qv_copy)(path, to, 1, err, errlen);
    else {
        uint64_t na = 0, nb = 0; char no[300]; uint8_t *x = v9_stat(a, &st) ? NULL : vd_slurp(a, room, &na, no, sizeof no), *y = vd_slurp(b, room, &nb, no, sizeof no);
        if (!x || !y || na != nb || memcmp(x, y, (size_t)na)) rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: it exists already", b);
        free(x); free(y);
    }
    free(a); free(b); return rc;
}
static void mv_back(const char *p, const char *b) { V9Stat st; if (!v9_stat(p, &st)) v9_unlink(b); }
/* nobody writes; the file is whole without its log */
static int mv_held(const char *path, const char *to, char *err, size_t errlen) {
    char *p = qv_path(path), *g = dv_path(path), *p2 = qv_path(to), *g2 = dv_path(to); W5Lock l = {-1, -1}, m = {-1, -1}; int rc = lock_name(p, &l, err, errlen) || lock_name(g, &m, err, errlen) ? vu_classify(0, err) : VU_OK;      /* nor the programs and pages */
    if (!rc && !vt_alone(path)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: somebody reads it", path);      /* a writer under the new name would not see them */
    if (!rc && !(rc = mv_with(path, to, 0, err, errlen)) && !(rc = mv_programs(path, to, 0, err, errlen))) {
        if ((rc = mv_programs(path, to, 1, err, errlen))) mv_back(p, p2);
        else {
            hst_close(path); (void)mv_with(path, to, 1, err, errlen);
            if ((rc = mv_name(path, to, err, errlen))) { mv_back(p, p2); mv_back(g, g2); (void)mv_with(path, to, 3, NULL, 0); }
            else {
                v9_unlink(p); v9_unlink(g);
                (void)mv_with(path, to, 2, NULL, 0);
                char *a = vu_dir_of(path), *b = vu_dir_of(to); v9_fsync_dir(b); if (strcmp(a, b)) v9_fsync_dir(a); free(a); free(b);
            }
        }
    }
    w5box_unlock(&m); w5box_unlock(&l); free(p); free(g); free(p2); free(g2); return rc;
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
        if (!rc) rc = mv_held(path, to, err, errlen);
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
