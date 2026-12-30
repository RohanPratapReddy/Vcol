/* made.c: temporary files that a killed program leaves behind. Part of os.c.
 * Every program that makes one writes its path into a list of its own, <state folder>/made/<16 hex digits>, and keeps the lock of that list until it ends. The system gives the lock back when the
 * program is gone, however it went: so a list that can be locked belongs to a dead program, and only the files that are in it are deleted, never one because of its name or its age.
 * The first line says on which computer, and since which start of it. A list from another computer (a home folder in the network) is left alone: its lock may not be seen here.
 * All of this is a help, no duty: without a state folder, or with one of somebody else, nothing is written and nothing deleted, and no error comes of it */
#define VMD_AGAIN 60000u                                              /* ms */
#define VMD_MOST (64u << 10)                                          /* then the list is written anew, without what is gone */
static pthread_mutex_t vmd_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { int fd, off; long pid; uint64_t at; char *path; uint64_t swept; } vmd = {-1, 0, 0, 0, NULL, 0};      /* swept: when it last looked for the lists of dead programs */

/* .KIND-<12 or 16 hex digits> at the end, as tmp_name and the writers make them, or vcol-<16>.in, what vcol read from standard input */
static int vmd_name(const char *p) {
    const char *b = p; for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
    size_t n = strlen(b), h = 0, k = 0;
    const int in = n == 24 && !memcmp(b, "vcol-", 5) && !memcmp(b + 21, ".in", 3);
    if (in) n -= 3;
    while (h < n && ((b[n - 1 - h] >= '0' && b[n - 1 - h] <= '9') || (b[n - 1 - h] >= 'a' && b[n - 1 - h] <= 'f'))) h++;
    if (in) return h == 16;
    if ((h != 12 && h != 16) || n < h + 4 || b[n - h - 1] != '-') return 0;
    n -= h + 1;
    while (k < n && ((b[n - 1 - k] >= 'a' && b[n - 1 - k] <= 'z') || (b[n - 1 - k] >= '0' && b[n - 1 - k] <= '9'))) k++;
    return k && n > k + 1 && b[n - k - 1] == '.';
}
static void vmd_here(char out[200]) {                                 /* the first line: start of the system, computer */
    char name[70] = "", id[40] = "";
#ifdef _WIN32
    DWORD n = sizeof name; if (!GetComputerNameA(name, &n)) name[0] = 0;
#else
    if (gethostname(name, sizeof name - 1)) name[0] = 0;
    name[sizeof name - 1] = 0;
    const int fd = v9_open("/etc/machine-id", O_RDONLY | O_CLOEXEC); if (fd >= 0) { const int64_t n = v9_read(fd, id, 32); id[n > 0 ? n : 0] = 0; v9_close_fd(fd); }
#endif
    for (char *p = name; *p; p++) if ((uint8_t)*p <= ' ') *p = '_';
    for (char *p = id; *p; p++) if ((uint8_t)*p <= ' ') { *p = 0; break; }
    snprintf(out, 200, "vcol-made 1 %08x %s/%s\n", (unsigned)mark_boot(), name, id);
}
static int vmd_same(const char *a, size_t n, const char *here) {      /* is the first line of a list from this computer? */
    if (n < 22 || memcmp(a, here, 12) || a[20] != ' ') return 0;
    if (!memcmp(a + 12, here + 12, 8) && memcmp(a + 12, "00000000", 8)) return 1;      /* the same start: also from a container, where the name differs */
    return n == strlen(here) && here[21] != '/' && !memcmp(a + 20, here + 20, n - 20);
}
static char *vmd_dir(void) {                                          /* NULL: none, or not of this account (sudo keeps HOME) */
    char *d = NULL, e[8];
    if (vos_dir(VOS_STATE, 0, &d, e, sizeof e)) return NULL;
    char *p = vos_below(d, "made"); if (!p) return NULL;
#ifndef _WIN32
    char *up = v9_strdup(p); struct stat st; int ok = 0;
    for (;;) {
        if (!lstat(up, &st)) { if (S_ISLNK(st.st_mode) && stat(up, &st)) break; ok = S_ISDIR(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 022); break; }
        char *s = strrchr(up, '/'); if (!s || s == up) break;
        *s = 0;
    }
    free(up);
    if (!ok) { free(p); return NULL; }
#endif
    if (vos_make(p, e, sizeof e)) { free(p); return NULL; }
    return p;
}
static char *vmd_slurp(int fd, size_t *n) {
    V9Stat st; *n = 0;
    if (v9_fstat(fd, &st) || !V9_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > 16 * (int64_t)VMD_MOST) return NULL;
#ifndef _WIN32
    if (st.st_uid != geteuid() || (st.st_mode & 022)) return NULL;
#endif
    char *b = (char *)malloc((size_t)st.st_size + 1); if (!b) return NULL;
    if (st.st_size && fec_read_all(fd, (uint8_t *)b, (uint64_t)st.st_size, 0)) { free(b); return NULL; }
    b[*n = (size_t)st.st_size] = 0; return b;
}
static int vmd_there(const char *p) {                                 /* 1: a file, 2: a folder, 0: nothing of ours */
#ifdef _WIN32
    V9Stat st; if (v9_stat(p, &st)) return 0;
#else
    struct stat st; if (lstat(p, &st)) return 0;
#endif
    return V9_ISREG(st.st_mode) ? 1 : V9_ISDIR(st.st_mode) ? 2 : 0;
}
static int cv_rmdir(const char *p);
static int vmd_drop(const char *p) {                                  /* 0: it is gone, with what lies beside it */
    static const char *const more[] = {".db", ".db.lock", ".undo", ".lease"};
    const int is = vmd_there(p);
    if (is == 2) (void)cv_rmdir(p);                                   /* only an empty one */
    else if (is && v9_unlink(p) && errno != ENOENT) return -1;
    tmp_beside(p);
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) { char *q = lock_path(p, more[k]); v9_unlink(q); free(q); }
    return 0;
}
/* the lists of programs that are gone: what is in them goes, then the list */
static void vmd_sweep(const char *dir, const char *here) {
    char **l = NULL; const int64_t n = sys_names(dir, &l);
    for (int64_t k = 0; k < n; k++) {
        char *p; int fd;
        if (k < 256 && strlen(l[k]) == 16 && strspn(l[k], "0123456789abcdef") == 16 && (p = lock_path(dir, "/"))) {
            char *f = lock_path(p, l[k]); free(p);
#ifdef _WIN32
            fd = v9_open(f, O_RDWR | O_CLOEXEC | O_BINARY);
#else
            fd = v9_open(f, O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
#endif
            if (fd >= 0) {
                size_t m = 0; char *b = NULL; int left = 1;
                if (!v9_flock_ex(fd, 1) && (b = vmd_slurp(fd, &m))) {
                    char *e = (char *)memchr(b, '\n', m); left = 0;
                    if (e && !vmd_same(b, (size_t)(e - b) + 1, here)) left = 1;
                    for (char *q = e ? e + 1 : NULL; q && !left && (e = strchr(q, '\n')); q = e + 1) { *e = 0; if (vos_absolute(q) && vmd_name(q) && vmd_drop(q)) left = 1; }      /* a line without its end was being written: no file yet */
                }
                free(b); v9_close_fd(fd);
                if (!left) v9_unlink(f);
            }
            free(f);
        }
        free(l[k]);
    }
    free(l);
}
#ifndef _WIN32
static void vmd_forked(void) { pthread_mutex_init(&vmd_mu, NULL); }
#endif
/* the program ends: its list goes, unless something is left that the next program has to see to */
static void vmd_end(void) {
    if (pthread_mutex_trylock(&vmd_mu)) return;
    if (vmd.fd >= 0 && vmd.pid == (long)v9_getpid()) {
        size_t n; char *b = vmd_slurp(vmd.fd, &n); int left = !b;
        char *q = b ? strchr(b, '\n') : NULL;
        for (char *e; q && !left && (e = strchr(q + 1, '\n')); q = e) { *e = 0; left = vmd_there(q + 1) != 0; }
        free(b); v9_close_fd(vmd.fd); vmd.fd = -1; vmd.pid = 0;                    /* what is still made after this gets a new list */
        if (!left) v9_unlink(vmd.path);
        free(vmd.path); vmd.path = NULL;
    }
    pthread_mutex_unlock(&vmd_mu);
}
static void vmd_start(void) {
    static int once; char here[200], *dir = vmd_dir();
    vmd.fd = -1; vmd.at = 0; vmd.path = NULL; vmd.off = 1; vmd.pid = (long)v9_getpid();
    if (!dir) return;
    vmd_here(here); vmd_sweep(dir, here); vmd.swept = sys_mono_ms();
    for (int t = 0; t < 3 && vmd.off; t++) {
        uint8_t r[8]; char nm[20]; V9Stat st; if (v9_random_bytes(r, 8)) break;
        nm[0] = '/'; for (int k = 0; k < 8; k++) sprintf(nm + 1 + 2 * k, "%02x", r[k]);
        char *p = lock_path(dir, nm); const int fd = v9_open(p, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600);
        if (fd < 0) { free(p); break; }
        if (!v9_flock_ex(fd, 1) && !v9_stat(p, &st) && !wall(fd, here, strlen(here), 0)) { vmd.fd = fd; vmd.path = p; vmd.at = strlen(here); vmd.off = 0; }      /* else: just swept away as an empty list */
        else { v9_close_fd(fd); v9_unlink(p); free(p); }
    }
    free(dir);
    if (once || vmd.off) return;
    once = 1; vos_at_end(vmd_end);
#ifndef _WIN32
    pthread_atfork(NULL, NULL, vmd_forked);
#endif
}
static void vmd_short(void) {                                         /* without what is gone. The last 64 may not be made yet */
    size_t n; char *b = vmd_slurp(vmd.fd, &n), *q; if (!b) { vmd.off = 1; return; }
    uint32_t lines = 0, k = 0; for (size_t i = 0; i < n; i++) lines += b[i] == '\n';
    char *o = (char *)malloc(n + 1); size_t m = 0; if (!o) { free(b); vmd.off = 1; return; }
    q = b;
    for (char *e; (e = strchr(q, '\n')); q = e + 1, k++) { *e = 0; if (!k || k + 64 >= lines || vmd_there(q)) { memcpy(o + m, q, (size_t)(e - q)); m += (size_t)(e - q); o[m++] = '\n'; } }
    if (wall(vmd.fd, o, m, 0) || v9_ftruncate(vmd.fd, (int64_t)m)) vmd.off = 1; else vmd.at = m;
    if (m > VMD_MOST / 2) vmd.off = 1;                                /* that many files at once: the rest is not written down */
    free(o); free(b);
}
void vos_made(const char *path) {
    const int e = errno; const char *b = path;
    for (const char *p = path; *p; p++) {
#ifdef _WIN32
        if (*p == '\\') b = p + 1;
#endif
        if (*p == '/') b = p + 1;
    }
    if (strpbrk(path, "\n\x1f") || !vmd_name(path)) return;
    char *dir = b == path ? v9_strdup(".") : v9_strdup(path), *full = NULL, *line = NULL;
    if (dir && b != path) dir[b - path] = 0;
#ifdef _WIN32
    full = dir ? (char *)malloc(4 * MAX_PATH + 8) : NULL; if (full && !v9_realpath(dir, full)) { free(full); full = NULL; }
#else
    full = dir ? v9_realpath(dir, NULL) : NULL;
#endif
    if (full && !strchr(full, '\n') && (line = (char *)malloc(strlen(full) + strlen(b) + 3))) {
        const size_t fl = strlen(full); const int n = sprintf(line, "%s%s%s\n", full, fl && full[fl - 1] == '/' ? "" : "/", b);
        pthread_mutex_lock(&vmd_mu);
        if (vmd.pid != (long)v9_getpid()) vmd_start();                /* first use, or the child of a fork: a list of its own. That of the mother stays locked by the child as well, it may read those files */
        else if (!vmd.off && sys_mono_ms() - vmd.swept >= VMD_AGAIN) { char here[200], *d = vmd_dir(); if (d) { vmd_here(here); vmd_sweep(d, here); free(d); } vmd.swept = sys_mono_ms(); }      /* a program that runs for months: others die meanwhile. Its own list is locked */
        if (!vmd.off) {
            if (vmd.at + (uint64_t)n > VMD_MOST) vmd_short();
            if (!vmd.off) { if (wall(vmd.fd, line, (uint64_t)n, vmd.at)) vmd.off = 1; else vmd.at += (uint64_t)n; }
        }
        pthread_mutex_unlock(&vmd_mu);
    }
    free(line); free(full); free(dir); errno = e;
}
