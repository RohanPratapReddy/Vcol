/* drop.c: part of app.c. Files that a page gets from the computer of the person (dropped on it, or chosen there) and brings here, so that all that looks into files finds them: Use of "drop" (use/bring.c).
 *
 * They lie in a private folder in the cache of this account, which is folder WAP_DROP for the pages and in no list of folders. Below it is one folder for each time something was brought, with a name of 128 random
 * bits: only the page that brought it hears that name, and who knows it may do everything with what is in there. It goes when the page goes; what a killed service left goes when the next one makes such a folder */
#define WAP_DROP 900
/* the folder of this account in which Vcol puts an example, so that nothing is written among the files of the person: folder WAP_MINE for the pages, in no list of folders. NULL: there is none yet, and make is 0 */
#define WAP_MINE 899
static const char *wap_own_dir(int make) {
    static char *at; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; char *d = NULL, *p, e[300]; pthread_mutex_lock(&mu);
    if (!at && !vos_dir(VOS_DATA, make, &d, e, sizeof e)) {
        p = vu_path(d, "examples"); free(d); if (make) (void)v9_mkdir_own(p);
        V9Stat st; if (!v9_stat(p, &st) && V9_ISDIR(st.st_mode)) at = p; else free(p);      /* it stays as long as the program runs */
#ifdef _WIN32
        for (char *q = at; q && *q; q++) if (*q == '\\') *q = '/';
#endif
    }
    const char *r = at; pthread_mutex_unlock(&mu); return r;
}
static pthread_mutex_t wdr_mu = PTHREAD_MUTEX_INITIALIZER;
static void wap_sweep(const char *dir, int deep);
static int wdr_id(const char *rel) { return rel && strspn(rel, "0123456789abcdef") == 32 && rel[32] == '/' && rel[33]; }
/* Drives of this computer (utils/pc, use/pc.c), folders PC_FIRST to PC_LAST: only in the program with a window, which alone sets `desk` (vdk_open), and there, when there is a file of users, only while somebody is
 * signed in who may manage them (wap_ask). On macOS not before somebody has tried it on a Mac */
static int wap_pc_ok(const struct Wap *a) {
#ifdef __APPLE__
    (void)a; return 0;
#else
    return a->desk && !a->host_side && __atomic_load_n(&a->pc_who, __ATOMIC_ACQUIRE);
#endif
}
static int wap_is_pc(uint64_t folder) { return folder >= PC_FIRST && folder <= PC_LAST; }
/* something is to be written there: only after the person has switched this window to Change, and never into Vcol's own folders. path: NULL, or the whole name */
static int wap_pc_change(const struct Wap *a, uint64_t folder, const char *path, char *err, size_t errlen) {
    if (!wap_is_pc(folder)) return VU_OK;
    if (!__atomic_load_n(&a->pc_change, __ATOMIC_ACQUIRE)) return vu_fail(err, errlen, VU_E_PERM, "This window only looks at the files of this computer. Switch to Change under This computer first.");
    return path && pc_ours(path) ? vu_fail(err, errlen, VU_E_PERM, "this is a folder of Vcol itself, with settings or keys: nothing is changed in it from here") : VU_OK;
}
/* the folder behind a number; NULL: there is none, or this name is not one for it */
static const char *wap_root_of(const struct Wap *a, uint64_t folder, const char *rel) {
    if (folder >= PC_FIRST && folder <= PC_LAST) return wap_pc_ok(a) ? pc_root_of(folder) : NULL;
    if (folder == WAP_MINE) return wap_own_dir(0);
    if (folder == WAP_DROP) return wdr_id(rel) ? __atomic_load_n(&a->drop, __ATOMIC_ACQUIRE) : NULL;
    return folder < a->nfolder ? a->folder[folder].root : NULL;
}
/* a name below it -> the whole name; no link on the way. kind: 0: only files of Vcol, as vso_path */
static int wap_below(uint64_t folder, const char *root, const char *rel, int kind, char **out, char *err, size_t errlen) {
    if (!wap_is_pc(folder)) return vso_path(root, rel, strlen(rel), kind, out, err, errlen);
    const int rc = pc_path(root, rel, out, NULL, err, errlen); if (rc || kind || vso_kind_ok(*out, strlen(*out))) return rc;
    free(*out); *out = NULL; return vu_fail(err, errlen, VU_E_PERM, "only files .vcol, .vcolx, .lku and .sig are opened this way");
}
static int wdr_in(const char *root, const char *path, const char **rel) { const size_t n = root ? strlen(root) : 0; if (!n || strncmp(path, root, n) || (path[n] != '/' && path[n] != '\\')) return 0; *rel = path + n + 1; return 1; }
static void wdr_old(const char *top) {                                /* folders of services that are gone: nobody holds their lock */
    char **name = NULL; const int64_t n = sys_names(top, &name);
    for (int64_t k = 0; k < n; k++) {
        if (strlen(name[k]) == 16 && strspn(name[k], "0123456789abcdef") == 16) {
            char *dir = vu_path(top, name[k]), *lock = vu_path(dir, "lock"); V9Stat st; int dead = 0; const int fd = v9_open(lock, (O_RDWR | O_CLOEXEC) | O_BINARY);
            if (fd >= 0) { if (!VCOL_FLOCK(fd, 1, "drop")) { dead = 1; VCOL_FUNLOCK(fd); } v9_close_fd(fd); }
            else if (!sys_is_link(dir) && !v9_stat(dir, &st) && V9_ISDIR(st.st_mode)) dead = time(NULL) - st.st_mtime > 86400;      /* killed before it had a lock; a new one gets it in a moment */
            if (dead) wap_sweep(dir, 80);
            free(dir); free(lock);
        }
        free(name[k]);
    }
    if (n >= 0) free(name);
}
static int wdr_home(struct Wap *a, char *err, size_t errlen) {
    int rc = VU_OK; pthread_mutex_lock(&wdr_mu);
    if (!a->drop) {
        char *c = NULL, *top = NULL, *dir = NULL, id[17], full[PATH_MAX]; uint8_t r[8];
        if (!(rc = vos_dir(VOS_CACHE, 1, &c, err, errlen))) {
            top = vu_path(c, "drop"); if (v9_mkdir_own(top) && errno != EEXIST) rc = vu_fail(err, errlen, VU_E_IO, "there is no place for files from this page: %s", strerror(errno));
            if (!rc) { wdr_old(top); if (v9_random_bytes(r, 8)) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); }
            if (!rc) { for (int k = 0; k < 8; k++) snprintf(id + 2 * k, 3, "%02x", r[k]); dir = vu_path(top, id); if (v9_mkdir_own(dir) || !v9_realpath(dir, full)) rc = vu_fail(err, errlen, VU_E_IO, "there is no place for files from this page: %s", strerror(errno)); }
            if (!rc) {
#ifdef _WIN32
                for (char *p = full; *p; p++) if (*p == '\\') *p = '/';
#endif
                char *lock = vu_path(full, "lock"); a->drop_lock = v9_open(lock, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); free(lock);
                if (a->drop_lock < 0 || VCOL_FLOCK(a->drop_lock, 1, "drop")) { rc = vu_fail(err, errlen, VU_E_IO, "there is no place for files from this page"); if (a->drop_lock >= 0) v9_close_fd(a->drop_lock); a->drop_lock = -1; wap_sweep(full, 1); }
                else __atomic_store_n(&a->drop, vu_dup(full, strlen(full)), __ATOMIC_RELEASE);
            }
        }
        free(c); free(top); free(dir);
    }
    pthread_mutex_unlock(&wdr_mu); return rc;
}
static void wdr_end(struct Wap *a) {                                  /* the service ends, and nobody asks any more */
    if (!a->drop) return;
    VCOL_FUNLOCK(a->drop_lock); v9_close_fd(a->drop_lock); wap_sweep(a->drop, 80); free(a->drop); a->drop = NULL;
}
