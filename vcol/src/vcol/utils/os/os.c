/* os.c: see os.h: folders, marks, locks, temporary names, mapping whole files. vcol.c includes this file before table/; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int vos_part_of_vcol_c;
#else
#include "os.h"

static int vos_fail(char *err, size_t errlen, int code, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return code;
}

/* ================================================================ folders */

static int vos_absolute(const char *p) {
#ifdef _WIN32
    return (p[0] && p[1] == ':' && (p[2] == '\\' || p[2] == '/')) || (p[0] == '\\' && p[1] == '\\');
#else
    return p[0] == '/';
#endif
}
static char *vos_env(const char *name) {                              /* malloc'ed; NULL: not set, or not a whole path */
#ifdef _WIN32
    wchar_t w[32], *v;
    size_t k = 0;
    for (; name[k] && k < 31; k++) w[k] = (wchar_t)name[k];
    w[k] = 0;
    DWORD n = GetEnvironmentVariableW(w, NULL, 0);
    if (!n || !(v = (wchar_t *)malloc((size_t)n * sizeof *v))) return NULL;
    DWORD got = GetEnvironmentVariableW(w, v, n);
    char *s = got && got < n ? sys_narrow(v) : NULL;
    free(v);
#else
    const char *e = getenv(name);
    char *s = e ? v9_strdup(e) : NULL;
#endif
    if (s && !vos_absolute(s)) { free(s); s = NULL; }
    return s;
}
static char *vos_below(char *dir /* taken */, const char *rest) {
    if (!dir) return NULL;
    size_t n = strlen(dir), m = strlen(rest);
    char *r = (char *)malloc(n + m + 2);
    if (r) {
        while (n > 1 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) n--;
        memcpy(r, dir, n);
        if (dir[n - 1] != '/') r[n++] = '/';
        memcpy(r + n, rest, m + 1);
    }
    free(dir);
    return r;
}
static char *vos_usual(int kind) {
#if defined(_WIN32)
    static const char *const below[] = {"vcol/data", "vcol/state", "vcol/cache", "vcol/config", "vcol/run", "vcol/logs"};
    if (kind == VOS_TMP) {
        wchar_t t[MAX_PATH + 2];
        DWORD n = GetTempPathW(MAX_PATH + 1, t);
        return n && n <= MAX_PATH ? sys_narrow(t) : NULL;
    }
    return vos_below(vos_env(kind == VOS_CONFIG ? "APPDATA" : "LOCALAPPDATA"), below[kind]);
#else
    if (kind == VOS_TMP) { char *t = sys_privileged() ? NULL : vos_env("TMPDIR"); return t ? t : v9_strdup("/var/tmp"); }
    if (sys_privileged()) return NULL;                                /* HOME is somebody else's word there */
#if defined(__APPLE__)
    static const char *const below[] = {"Library/Application Support/vcol", "Library/Application Support/vcol/state", "Library/Caches/vcol", "Library/Preferences/vcol",
                                        "Library/Application Support/vcol/run", "Library/Logs/vcol"};
#else
    static const char *const xdg[] = {"XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "XDG_STATE_HOME"};
    static const char *const in[] = {"vcol", "vcol", "vcol", "vcol", "vcol", "vcol/logs"};
    static const char *const below[] = {".local/share/vcol", ".local/state/vcol", ".cache/vcol", ".config/vcol", ".local/state/vcol/run", ".local/state/vcol/logs"};
    char *x = vos_env(xdg[kind]);
    if (x) return vos_below(x, in[kind]);
#endif
    return vos_below(vos_env("HOME"), below[kind]);
#endif
}
static int vos_make(char *d, char *err, size_t errlen) {              /* every folder of the path that is missing */
    for (size_t k = 1;; k++) {
        char c = d[k];
        if (c && c != '/' && c != '\\') continue;
        d[k] = 0;
        int bad = sys_mkdir(d, 0700) && errno != EEXIST ? errno : 0;
        if (bad) { V9Stat st; if (!v9_stat(d, &st) && V9_ISDIR(st.st_mode)) bad = 0; }      /* "C:", or a folder above that is there and not ours */
        if (bad) { int rc = vos_fail(err, errlen, sys_classify(bad), "%s: %s", d, sys_strerror(bad)); d[k] = c; return rc; }
        d[k] = c;
        if (!c) return VU_OK;
    }
}
int vos_dir(int kind, int make, char **out, char *err, size_t errlen) {
    static const char *const vars[] = {"VCOL_DATA_DIR", "VCOL_STATE_DIR", "VCOL_CACHE_DIR", "VCOL_CONFIG_DIR", "VCOL_RUN_DIR", "VCOL_LOG_DIR", "VCOL_TMP_DIR"};
    *out = NULL;
    if (kind < 0 || kind >= VOS_DIRS) return vos_fail(err, errlen, VU_E_ARG, "no such kind of folder");
    char *d = sys_privileged() ? NULL : vos_env(vars[kind]);
    if (!d) d = vos_usual(kind);
    if (!d) return vos_fail(err, errlen, VU_E_NOTFOUND, "no folder is known for this: set %s to a whole path", vars[kind]);
    int rc = make ? vos_make(d, err, errlen) : VU_OK;
#ifndef _WIN32
    if (!rc && make && kind == VOS_RUN) {                             /* sockets lie there: whoever can put files into it can pose as somebody else */
        struct stat st;
        if (lstat(d, &st)) rc = vos_fail(err, errlen, sys_classify(errno), "%s: %s", d, sys_strerror(errno));
        else if (!S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077)) rc = vos_fail(err, errlen, VU_E_PERM, "%s: this must be a folder of this user that is closed to all others (mode 0700)", d);
    }
#endif
    if (rc) free(d); else *out = d;
    return rc;
}

/* ================================================================ the mark before a commit */

#define VOS_MARK 32
static int vos_mark_open(const char *file, int flags) {
#ifdef _WIN32
    static const char end[] = ".commit";
#else
    static const char end[] = ".lock";                                /* where every version of the library looks */
#endif
    size_t n = strlen(file);
    char *p = (char *)malloc(n + sizeof end);
    if (!p) { errno = ENOMEM; return -1; }
    memcpy(p, file, n); memcpy(p + n, end, sizeof end);
    int fd = sys_open(p, flags | O_CLOEXEC | O_BINARY, 0644), e = errno;
    free(p);
    errno = e;
    return fd;
}
int vos_mark_put(const char *file, uint64_t size, uint64_t gen) {
    uint8_t b[VOS_MARK] = {0};
    int fd = vos_mark_open(file, O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    memcpy(b, "VNT5", 4); memcpy(b + 8, &size, 8); memcpy(b + 16, &gen, 8);
    uint32_t c = (uint32_t)crc32(crc32(0, Z_NULL, 0), b, 24);
    memcpy(b + 24, &c, 4);
    int64_t k;
    do k = v9_pwrite(fd, b, VOS_MARK, 0); while (k < 0 && errno == EINTR);
    if (k >= 0 && k != VOS_MARK) errno = ENOSPC;
    int rc = k == VOS_MARK && !sys_flush(fd) ? 0 : -1, e = errno;
    v9_close_fd(fd);
    errno = e;
    return rc;
}
int vos_mark_get(const char *file, uint64_t *size, uint64_t *gen) {
    uint8_t b[VOS_MARK];
    int fd = vos_mark_open(file, O_RDONLY);
    if (fd < 0) return 0;
    int64_t k;
    do k = v9_pread(fd, b, VOS_MARK, 0); while (k < 0 && errno == EINTR);
    v9_close_fd(fd);
    uint32_t c;
    if (k != VOS_MARK || memcmp(b, "VNT5", 4)) return 0;
    memcpy(&c, b + 24, 4);
    if (c != (uint32_t)crc32(crc32(0, Z_NULL, 0), b, 24)) return 0;
    memcpy(size, b + 8, 8); memcpy(gen, b + 16, 8);
    return 1;
}
#undef VOS_MARK

/* ================================================================ temporary names */

/* <name>.(vcol|json).<kind>-<12 or 16 hex digits>, perhaps several times, perhaps with what lies beside a file */
int vos_is_temp(const char *path) {
    static const char *const kinds[] = {"stage", "stream", "new", "history", "segment", "colgrp", "tmp", "pass0", "pass1", "pass2", "whole", "first", "read", "change"};
    static const char *const ends[] = {".lock", ".readers", ".wal", ".wal.new", ".commit"};
    const char *b = path;
    for (const char *p = path; *p; p++) {
#ifdef _WIN32
        if (*p == '\\') b = p + 1;
#endif
        if (*p == '/') b = p + 1;
    }
    size_t n = strlen(b);
    for (size_t k = 0; k < sizeof ends / sizeof *ends; k++) { size_t l = strlen(ends[k]); if (n > l && !strncmp(b + n - l, ends[k], l)) { n -= l; break; } }
    size_t h = 0;
    while (h < n && ((b[n - 1 - h] >= '0' && b[n - 1 - h] <= '9') || (b[n - 1 - h] >= 'a' && b[n - 1 - h] <= 'f'))) h++;
    if (h != 12 && h != 16) return 0;
    n -= h;
    if (!n || b[--n] != '-') return 0;
    size_t dot = n;
    while (dot && b[dot - 1] != '.') dot--;
    if (dot < 6) return 0;
    int known = 0;
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) known |= strlen(kinds[k]) == n - dot && !memcmp(b + dot, kinds[k], n - dot);
    if (!known) return 0;
    for (size_t k = 0; k + 5 < dot; k++) if ((!memcmp(b + k, ".vcol", 5) || !memcmp(b + k, ".json", 5)) && b[k + 5] == '.') return 1;      /* b[dot - 1] is the point before the kind */
    return 0;
}

/* ================================================================ moved here from vcol.c */

static int path_stat(const char *path, V9Stat *st) {                  /* of a table: of its file, and "not there" while it has no rows */
    if (!vt_is(path)) return v9_stat(path, st);
    int t = vt_there(path);
    if (t <= 0) { if (!t) errno = ENOENT; return -1; }
    char *f = vt_file(path);
    int rc = v9_stat(f, st);
    free(f);
    return rc;
}

typedef struct { const uint8_t *p; uint64_t n; int fd; } box_Map;
static inline int map_file(const char *path, box_Map *m, char *err, size_t errlen) {
    m->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (m->fd < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    if (v9_fstat(m->fd, &st)) { v9_close_fd(m->fd); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    m->n = (uint64_t)st.st_size;
    m->p = m->n ? (const uint8_t *)v9_mmap_ro(m->fd, 0, m->n) : NULL;
    if (m->n && !m->p) { v9_close_fd(m->fd); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    return 0;
}
static inline void unmap(box_Map *m) { if (m->n) v9_munmap((void *)m->p, m->n); v9_close_fd(m->fd); }

static int same_file(int fd, const char *path) { V9Stat a, b; return !v9_fstat(fd, &a) && !v9_stat(path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev; }
#define LOCK_MS 10000
static __thread int lock_given = -1;                                 /* the writers' lock of the file, when this thread has it already (vdb_begin) */
static __thread W5Lock *box_held;                                    /* the lock this thread holds on a file: a fold that replaces the file moves it over */
static int lock_file(const char *path, W5Lock *l, char *err, size_t errlen);
int w5box_lock(const char *path, W5Lock *l, char *err, size_t errlen) {
    l->fd = l->mutex = -1;
    if (vt_is(path)) return vt_lock(path, l, err, errlen);
    if (vr_is(path)) return box_fail(err, errlen, "%s: this is a database file: change its tables, not the file", path);
    return lock_file(path, l, err, errlen);
}
static int lock_file(const char *path, W5Lock *l, char *err, size_t errlen) {
    char *lp = (char *)box_xmalloc(strlen(path) + 6);
    sprintf(lp, "%s.lock", path);
    l->fd = -1;
    l->mutex = lock_given; lock_given = -1;
    while (l->mutex < 0) {
        l->mutex = v9_open(lp, (O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC) | O_BINARY, 0644);
        if (l->mutex < 0) { free(lp); return box_fail(err, errlen, "%s.lock: %s", path, strerror(errno)); }
        if (VCOL_FLOCK(l->mutex, 1, "writers")) { v9_close_fd(l->mutex); free(lp); return box_fail(err, errlen, "another writer is changing this file"); }
        if (same_file(l->mutex, lp)) break;
        v9_close_fd(l->mutex); l->mutex = -1;
    }
    free(lp);
#ifndef _WIN32
    int waited = 0;
    for (;;) {
        l->fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (l->fd < 0) { int e = errno; w5box_unlock(l); return box_fail(err, errlen, "%s: %s", path, strerror(e)); }
        while (VCOL_FLOCK(l->fd, 1, "file")) {
            if (errno != EWOULDBLOCK && errno != EINTR) { int e = errno; w5box_unlock(l); return box_fail(err, errlen, "%s: %s", path, strerror(e)); }
            if (waited >= LOCK_MS) { w5box_unlock(l); return box_fail(err, errlen, "a reader has kept this file locked for %d seconds", LOCK_MS / 1000); }
            v9_sleep_ms(2); waited += 2;
        }
        if (same_file(l->fd, path)) break;
        v9_close_fd(l->fd); l->fd = -1;
    }
#endif
    box_held = l;
    return 0;
}
void w5box_unlock(W5Lock *l) {
    vt_unlock(l);
    if (box_held == l) box_held = NULL;
    if (l->fd >= 0) { VCOL_FUNLOCK(l->fd); v9_close_fd(l->fd); }
    if (l->mutex >= 0) { VCOL_FUNLOCK(l->mutex); v9_close_fd(l->mutex); }
    l->fd = l->mutex = -1;
}

static inline int wall(int fd, const void *p, uint64_t n, uint64_t at) {
    const uint8_t *q = p;
    while (n) { int64_t k = v9_pwrite(fd, q, n > (1u << 30) ? 1u << 30 : n, at); if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; } q += k; n -= (uint64_t)k; at += (uint64_t)k; }
    return 0;
}

static inline char *tmp_name(const char *path, const char *kind) {
    uint8_t r[8];
    if (v9_random_bytes(r, 8)) return NULL;
    char *t = (char *)edit_xmalloc(strlen(path) + 48);
    size_t pl = strcspn(path, "\x1f");                                /* of a table: beside its file */
    sprintf(t, "%.*s.%s-%02x%02x%02x%02x%02x%02x%02x%02x", (int)pl, path, kind, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    return t;
}

/* the writers' lock, waiting up to ten seconds for writers that only have their last step to do */
static int lock_wait(const char *path, W5Lock *l, char *err, size_t errlen) {
    char e[300];
    for (int k = 0; k < 5000; k++) {
        if (!w5box_lock(path, l, e, sizeof e)) return 0;
        if (!strstr(e, "another writer")) break;
        if (!k && !vt_is(path)) VLOG_COUNT(VCOL_COUNT_LOCK_WAITS, 1);
        v9_sleep_ms(2);
    }
    return edit_fail(err, errlen, "%s", e);
}
/* only the writers' lock: the table may not exist yet */
static int lock_name(const char *path, W5Lock *l, char *err, size_t errlen) {
    char *lp = (char *)edit_xmalloc(strlen(path) + 6);
    sprintf(lp, "%s.lock", path);
    l->fd = l->mutex = -1;
    for (int k = 0; k < 5000; k++) {
        l->mutex = v9_open(lp, (O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC) | O_BINARY, 0644);
        if (l->mutex < 0) { free(lp); return edit_fail(err, errlen, "%s.lock: %s", path, strerror(errno)); }
        if (!VCOL_FLOCK(l->mutex, 1, "writers")) { if (same_file(l->mutex, lp)) { free(lp); return 0; } }
        if (!k) VLOG_COUNT(VCOL_COUNT_LOCK_WAITS, 1);
        v9_close_fd(l->mutex); l->mutex = -1; v9_sleep_ms(2);
    }
    free(lp);
    return edit_fail(err, errlen, "another writer is changing this file");
}

/* puts tmp in the place of path. The lock on the data goes over to the new file before it can be seen: a second change in the same call must not find readers in it */
static int rename_held(const char *tmp, const char *path) {
#ifndef _WIN32
    if (box_held && box_held->fd >= 0 && same_file(box_held->fd, path)) {
        int fd = v9_open(tmp, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (fd < 0) return -1;
        if (VCOL_FLOCK(fd, 1, "file") || v9_rename_replace(tmp, path)) { int e = errno; v9_close_fd(fd); errno = e; return -1; }
        VCOL_FUNLOCK(box_held->fd); v9_close_fd(box_held->fd);
        box_held->fd = fd;
        return 0;
    }
#endif
    return v9_rename_replace(tmp, path);
}

typedef struct { const uint8_t *p; uint64_t n; int fd; } conv_Map;
static inline int map(const char *path, conv_Map *m, char *err, size_t errlen) {
    m->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (m->fd < 0) return conv_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    v9_fstat(m->fd, &st);
    m->n = (uint64_t)st.st_size;
    m->p = m->n ? (const uint8_t *)v9_mmap_ro(m->fd, 0, m->n) : (const uint8_t *)"";
    if (!m->p) { v9_close_fd(m->fd); return conv_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    return 0;
}
static inline void conv_unmap(conv_Map *m) { if (m->n) v9_munmap((void *)m->p, m->n); v9_close_fd(m->fd); }
#endif
