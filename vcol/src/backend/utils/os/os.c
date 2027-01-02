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
    if (!d && (kind == VOS_LOGS || kind == VOS_TMP)) { const char *s = sys_env(vars[kind]); if (s && vos_absolute(s)) d = v9_strdup(s); }      /* settings.json */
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

/* ================================================================ a plain file while it is changed */

/* A plain file has a mark as well, in the same place. While a writer is at work behind the last finished state, it says how long that state is: who opens the file reads that, and waits for nobody.
 *   0  "VNP1"   4  the start of the system it was written in (0: not known); its lowest bit: the change ends with a trailer   8  the size of the state   16  a number, odd while a writer is at work, larger with every step
 *  24  CRC-32 of the last bytes of the state   28  CRC-32 of bytes 0 to 27
 * A writer that is killed leaves it odd: the state is still the one it names, and the next writer cuts off what is behind it. After a crash of the system nobody knows which of the two files
 * reached the disk last: then a file that ends as it should is taken as it is. A change that writes behind the state puts images of tables there, each with a proper end of its own, and the
 * trailer last: only that says it is whole */
typedef struct { uint64_t end, seq; int live, open; } PlainEnd;      /* live: a writer is at work, the state ends before the file does. open: the mark of a writer stands, so more may come behind the end under the same number */
static __thread char *mark_own;                                      /* the plain file this thread is changing: it sees all of it */
static __thread uint64_t mark_seq, mark_size;                        /* mark_size: where its state before the change ends */
static __thread int mark_noted;                                      /* the file has repair bytes: <file>.ckpt keeps them while the change runs */
static __thread int mark_trails;                                     /* the change under way ends with a trailer */
static int mark_blind;                                               /* for the tests: a system that does not tell its starts apart */
static uint32_t mark_boot(void) {
    static uint32_t known; static int asked;
    if (__atomic_load_n(&mark_blind, __ATOMIC_RELAXED)) return 0;
    if (!__atomic_load_n(&asked, __ATOMIC_ACQUIRE)) {
        uint8_t b[64];
#if defined(__APPLE__)
        size_t z = sizeof b; const int64_t n = sysctlbyname("kern.bootsessionuuid", b, &z, NULL, 0) ? 0 : (int64_t)z;
#else
        int fd = v9_open("/proc/sys/kernel/random/boot_id", (O_RDONLY | O_CLOEXEC) | O_BINARY);
        int64_t n = fd < 0 ? 0 : v9_read(fd, b, sizeof b);
        if (fd >= 0) v9_close_fd(fd);
#endif
        uint32_t c = n > 0 ? (uint32_t)crc32(crc32(0, Z_NULL, 0), b, (uInt)n) & ~1u : 0;
        __atomic_store_n(&known, c, __ATOMIC_RELAXED); __atomic_store_n(&asked, 1, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&known, __ATOMIC_RELAXED);
}
/* -> 1: b is a mark, 0: there is none, -1: it is just being written */
static int mark_get(const char *path, uint8_t b[VOS_MARK]) {
    int fd = vos_mark_open(path, O_RDONLY);
    if (fd < 0) return 0;
    int64_t k;
    do k = v9_pread(fd, b, VOS_MARK, 0); while (k < 0 && errno == EINTR);
    v9_close_fd(fd);
    if (k != VOS_MARK || memcmp(b, "VNP1", 4)) return 0;
    uint32_t c; memcpy(&c, b + 28, 4);
    return c == (uint32_t)crc32(crc32(0, Z_NULL, 0), b, 28) ? 1 : -1;
}
static int mark_put(const char *path, uint64_t seq, uint64_t size, uint32_t tail) {
    uint8_t b[VOS_MARK] = {0};
    int fd = vos_mark_open(path, O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    const uint32_t boot = mark_boot() | (mark_trails != 0);
    memcpy(b, "VNP1", 4); memcpy(b + 4, &boot, 4); memcpy(b + 8, &size, 8); memcpy(b + 16, &seq, 8); memcpy(b + 24, &tail, 4);
    const uint32_t c = (uint32_t)crc32(crc32(0, Z_NULL, 0), b, 28);
    memcpy(b + 28, &c, 4);
    int64_t k;
    do k = v9_pwrite(fd, b, VOS_MARK, 0); while (k < 0 && errno == EINTR);
    if (k >= 0 && k != VOS_MARK) errno = ENOSPC;
    const int e = errno;
    v9_close_fd(fd);
    errno = e;
    return k == VOS_MARK ? 0 : -1;
}
/* Without a mark the file itself gives the number: even, and another one after every change. The last writer takes path.lock away, so a number that began at 0 again would say "nothing happened" to
 * a reader who looks before and after a change. A change that leaves file, size and time as they were (one that was taken back at once) does not let the lock file go (mark_same) */
static int64_t vu_mtime_ns(const V9Stat *st);
static uint64_t mark_bare(const char *path) {
    V9Stat st; if (v9_stat(path, &st)) return 0;
    const uint64_t w[4] = {(uint64_t)st.st_ino, (uint64_t)st.st_dev, (uint64_t)st.st_size, (uint64_t)vu_mtime_ns(&st)};
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (int k = 0; k < 4; k++) { h ^= w[k]; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 29; }
    return h & (UINT64_MAX >> 2) & ~1ull;
}
static uint64_t mark_no(const char *path) {                          /* the number in it, or that of a file without a mark */
    uint8_t b[VOS_MARK]; uint64_t no = 0; int k;
    for (int q = 0; (k = mark_get(path, b)) < 0 && q < 200; q++) v9_sleep_ms(q < 5 ? 0 : 1);
    if (k > 0) memcpy(&no, b + 16, 8); else no = mark_bare(path);
    return no;
}
static __thread V9Stat mark_was;                                     /* the file before the change under way */
static void lock_stays(const char *path);
/* after a change: could a reader take the file for the one before it? Then the mark stays, with its number */
static void mark_same(const char *path) {
    V9Stat st;
    if (v9_stat(path, &st) || (st.st_ino == mark_was.st_ino && st.st_dev == mark_was.st_dev && st.st_size <= mark_was.st_size && vu_mtime_ns(&st) - vu_mtime_ns(&mark_was) < 10000000)) lock_stays(path);
}
static int mark_tail(int fd, uint64_t size, uint32_t *c) {           /* the CRC of the last bytes of the state */
    uint8_t t[72]; const uint64_t n = size < sizeof t ? size : sizeof t;
    if (!n || fec_read_all(fd, t, n, size - n)) return -1;
    *c = (uint32_t)crc32(crc32(0, Z_NULL, 0), t, (uInt)n);
    return 0;
}
static int mark_ends(int fd, uint64_t end, int trails) { uint8_t t[8]; return end >= 8 && !fec_read_all(fd, t, 8, end - 8) && (!memcmp(t, "TRLCVCLV", 8) || (!trails && !memcmp(t, "FLCVFCLV", 8)) || !memcmp(t, "5LES5LES", 8)); }
/* the newest whole trailer behind `size`, 0: none. A mark is never flushed: after a crash of the system the one on the disk can be older than changes that were confirmed since, and the last writer may
 * have been in the middle of the next one. A trailer is written when all before it is on the disk, so one that is whole is a finished state */
static uint64_t mark_newer(int fd, uint64_t size, uint64_t raw) {
    enum { PIECE = 1 << 20 };
    uint8_t *b = (uint8_t *)edit_xmalloc(PIECE + 72); uint64_t found = 0;
    for (uint64_t z = raw; !found && z >= size + 72;) {              /* from the end; pieces overlap by one byte less than a trailer */
        const uint64_t a = z - size > PIECE ? z - PIECE : size; const size_t n = (size_t)(z - a);
        if (fec_read_all(fd, b, n, a)) break;
        for (size_t k = n; k >= 72 && !found; k--) {
            const uint8_t *t = b + k - 72; uint64_t end; uint32_t c;
            if (t[71] != 'V' || memcmp(t + 64, "TRLCVCLV", 8) || memcmp(t, "VCLT", 4)) continue;
            memcpy(&end, t + 8, 8); memcpy(&c, t + 60, 4);
            if (end == a + k && c == (uint32_t)crc32(crc32(0, Z_NULL, 0), t, 60)) found = end;
        }
        if (a == size) break;
        z = a + 71;
    }
    free(b); return found;
}
/* 1: b names a state of this file, and it is the one to read */
static int mark_counts(int fd, const uint8_t b[VOS_MARK], uint64_t raw, uint64_t *size) {
    uint64_t seq; uint32_t boot, want, got;
    memcpy(&boot, b + 4, 4); memcpy(size, b + 8, 8); memcpy(&seq, b + 16, 8); memcpy(&want, b + 24, 4);
    if (!(seq & 1) || !*size || *size > raw || mark_tail(fd, *size, &got) || got != want) return 0;      /* another file has this name now */
    const int trails = boot & 1; boot &= ~1u;
    if (boot && boot == mark_boot()) return 1;
    const uint64_t end = w5_fec_logical_end_fd(fd, raw);
    if (end == *size || mark_ends(fd, end, trails)) return 0;        /* end: nothing stands behind the state, or only its own repair bytes */
    const uint64_t newer = mark_newer(fd, *size, end);
    if (newer) *size = newer;
    return 1;
}
/* where the last finished state of a plain file ends. Nothing waits: a writer that begins meanwhile is seen by the number, and then the mark says where */
static void plain_end(int fd, const char *path, PlainEnd *e) {
    memset(e, 0, sizeof *e);
    for (int k = 0; k < 1000; k++) {
        uint8_t b[VOS_MARK]; V9Stat st;
        const int m = mark_get(path, b);
        if (m < 0) { v9_sleep_ms(k < 5 ? 0 : 1); continue; }
        if (m) memcpy(&e->seq, b + 16, 8); else e->seq = mark_bare(path);
        e->open = e->seq & 1;
        if (v9_fstat(fd, &st)) return;
        if (m && mark_counts(fd, b, (uint64_t)st.st_size, &e->end)) { e->end = w5_seal_start_fd(fd, e->end); e->live = 1; return; }
        e->end = w5_content_end_fd(fd, (uint64_t)st.st_size);
        if (mark_no(path) == e->seq) return;
    }
}
/* before the first byte of a plain file is changed; the caller has the writers' lock. -> 1: mark_end has to follow, 0: nothing to do, -1: errno. op: VCK_*, for the checkpoint.
 * The mark tells readers and the next writer where the state ends, which is all that a file without repair bytes needs. Those of a file that has some are cut off or written over by
 * every change: they go into a checkpoint first, on the disk, and stand there until there are new ones */
static int mark_begin_as(const char *path, int op) {
    if (mark_own || vt_is(path) || vos_is_temp(path)) return 0;
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return -1;
    V9Stat st; uint64_t end = 0, raw = 0; uint32_t c = 0;
    int rc = v9_fstat(fd, &st);
    if (!rc) { mark_was = st; raw = (uint64_t)st.st_size; end = w5_fec_logical_end_fd(fd, raw); rc = mark_tail(fd, end, &c); }
    int e = errno;
    v9_close_fd(fd);
    errno = e;
    if (rc) return -1;
    char no[300];
    const int noted = raw != end && w5_fec_pct(path);
    if (noted) { errno = 0; if (vck_begin(path, op, NULL, NULL, 0, no, sizeof no)) { if (!errno) errno = EIO; return -1; } }
    const uint64_t was = mark_no(path);
    mark_seq = was + (was & 1 ? 2 : 1);
    mark_size = end; mark_trails = op == VCK_APPEND;
    if (mark_put(path, mark_seq, end, c)) { e = errno; if (noted) vck_done(path, no, sizeof no); mark_trails = 0; errno = e; return -1; }
    mark_own = v9_strdup(path); mark_noted = noted;
    return 1;
}
static int mark_begin(const char *path) { return mark_begin_as(path, VCK_APPEND); }
/* the change is made, or taken back: what the file says now counts */
static void mark_end(void) {
    if (!mark_own) return;
    if (mark_put(mark_own, mark_seq + 1, 0, 0)) { int fd = vos_mark_open(mark_own, O_WRONLY); if (fd >= 0) { if (v9_ftruncate(fd, 0)) {} v9_close_fd(fd); } }
    mark_same(mark_own);
    if (mark_noted && (w5_fec_pct(mark_own) || vr_is(mark_own))) { char no[300]; vck_done(mark_own, no, sizeof no); }      /* after the mark. Without new repair bytes it stays: the next writer makes them */
    mark_noted = 0; mark_trails = 0;
    free(mark_own); mark_own = NULL;
}
/* a change of this thread did not work: what it wrote behind the state goes. When it cannot be cut off (Windows, while somebody has the file mapped) the mark stays as it is: readers keep to the
 * state it names, and the next writer cuts. Nothing may be written behind it then, no repair bytes either: -1 */
static int mark_cut(int fd, uint64_t size) {
    if (!v9_ftruncate(fd, size)) { v9_fsync(fd); return 0; }
    const int e = errno;
    mark_noted = 0; mark_trails = 0; free(mark_own); mark_own = NULL;
    errno = e;
    return -1;
}
static int mark_fec(int fd, uint64_t end, uint64_t raw) {            /* 1: what stands at end are repair bytes or a seal, whole or not: nothing of anybody is in them */
    uint8_t t[5]; const uint64_t at = (end + 7) / 8 * 8;
    return at + sizeof t <= raw && !fec_read_all(fd, t, sizeof t, at) && (!memcmp(t, "FEC5", 4) || !memcmp(t, "HID5", 4) || !memcmp(t, "SPG5", 4) || !memcmp(t, "SEL5", 4)) && t[4] == 1;
}
/* a writer that was killed left the file in the middle of a change: back to the state before it. What it wrote is saved in a rescue file first (utils/recovery). The caller has the
 * writers' lock. -> 0, or -1 and err: it could not be saved, and nothing was cut off */
static int mark_mend(const char *path, char *err, size_t errlen) {
    uint8_t b[VOS_MARK]; uint64_t size, seq; V9Stat st;
    free(mark_own); mark_own = NULL; mark_noted = 0; mark_trails = 0;
    if (mark_get(path, b) <= 0) return 0;
    memcpy(&seq, b + 16, 8);
    if (!(seq & 1)) return 0;
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return 0;                                            /* whoever wants to write says so */
    int bad = 0;
    char *part = NULL;
    const uint64_t raw = v9_fstat(fd, &st) ? 0 : (uint64_t)st.st_size;
    mark_was = st;
    if (raw && mark_counts(fd, b, raw, &size) && size < raw && w5_fec_logical_end_fd(fd, raw) != size) {      /* else only its own repair bytes stand there, whole */
        if (!mark_fec(fd, size, raw)) bad = vrc_save(path, fd, size, raw, 0, VRC_FROM_FILE, &part, err, errlen) != VU_OK;
        if (!bad && (v9_ftruncate(fd, size) || v9_fsync(fd))) { box_fail(err, errlen, "%s: %s", path, strerror(errno)); bad = 1; }
        if (!bad && VCOL_LOG_ON(VCOL_SUB_WRITER, VCOL_LVL_WARN)) {
            const vcol_kv kv[3] = {{"path", VCOL_KV_NAME, {.s = path}}, {"bytes", VCOL_KV_U64, {.u = raw - size}}, {"rescue", VCOL_KV_NAME, {.s = part}}};
            vcol_log_fields_at(VCOL_LVL_WARN, VCOL_SUB_WRITER, __FILE__, __LINE__, __func__, "a writer did not finish; what it left was cut off", kv, part ? 3 : 2);
        }
    }
    free(part);
    v9_close_fd(fd);
    if (!bad) { mark_put(path, seq + 1, 0, 0); mark_same(path); }
    return bad ? -1 : 0;
}

/* ================================================================ temporary names */

static char *lock_path(const char *path, const char *end) { size_t n = strlen(path), m = strlen(end); char *p = (char *)edit_xmalloc(n + m + 1); memcpy(p, path, n); memcpy(p + n, end, m + 1); return p; }
/* <name>.(vcol|json).<kind>-<12 or 16 hex digits>, perhaps several times, perhaps with what lies beside a file */
static const char *const tmp_ends[] = {".lock", ".lock.next", ".readers", ".readers.next", ".rows", ".wal", ".wal.new", ".commit", ".ckpt", ".ckpt.new"};
/* a temporary file is gone or has its real name now: what was made beside it while it was read or written goes too */
static void tmp_beside(const char *tmp) {
    const int e = errno;
    for (size_t k = 0; k < sizeof tmp_ends / sizeof *tmp_ends; k++) { char *p = lock_path(tmp, tmp_ends[k]); v9_unlink(p); free(p); }
    errno = e;
}
int vos_is_temp(const char *path) {
    static const char *const kinds[] = {"stage", "stream", "new", "history", "segment", "colgrp", "tmp", "pass0", "pass1", "pass2", "whole", "first", "read", "change", "part", "tx", "next", "piece"};
    const char *b = path;
    for (const char *p = path; *p; p++) {
#ifdef _WIN32
        if (*p == '\\') b = p + 1;
#endif
        if (*p == '/') b = p + 1;
    }
    size_t n = strlen(b);
    for (size_t k = 0; k < sizeof tmp_ends / sizeof *tmp_ends; k++) { size_t l = strlen(tmp_ends[k]); if (n > l && !strncmp(b + n - l, tmp_ends[k], l)) { n -= l; break; } }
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

static int path_stat(const char *path, V9Stat *st) {                  /* of a table: of its file, and "not there" while it has no rows. Of a version (sales.vcol@dev): of its lookup file */
    if (!vt_is(path) && !v9_stat(path, st)) return 0;
    {
        const int e = vt_is(path) ? 0 : errno;
        char *l = vvr_hook_file(path);
        if (l) { const int r = v9_stat(l, st); if (!r) st->st_ino = vvr_lku_ino(l); free(l); return r; }
        if (!vt_is(path)) { errno = e; return -1; }
    }
    int t = vt_there(path);
    if (t <= 0) { if (!t) errno = ENOENT; return -1; }
    char *f = vt_file(path);
    int rc = v9_stat(f, st);
    free(f);
    return rc;
}

/* a file that is only handed out in pieces (vfile.h) cannot be mapped: here is a copy of all of it */
static void *map_copy(int fd, uint64_t n) {
    uint8_t *p = (fd >= VFI_FD0 || vgd_of(fd) || vun_watched(fd)) && n < SIZE_MAX ? (uint8_t *)malloc((size_t)n + 1) : NULL;
    if (p && v9_pread(fd, p, (size_t)n, 0) != (int64_t)n) { free(p); p = NULL; errno = EIO; }
    return p;
}
static void map_gone(int copied, const void *p, uint64_t n) { if (copied) free((void *)(uintptr_t)p); else v9_munmap((void *)(uintptr_t)p, (size_t)n); }
typedef struct { const uint8_t *p; uint64_t n; int fd, copied; } box_Map;
static inline int map_file(const char *path, box_Map *m, char *err, size_t errlen) {
    m->p = NULL; m->n = 0; m->copied = 0;
    m->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (m->fd < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    if (v9_fstat(m->fd, &st)) { v9_close_fd(m->fd); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    m->n = (uint64_t)st.st_size;
    m->p = m->n ? (const uint8_t *)v9_mmap_ro(m->fd, 0, m->n) : NULL;
    if (m->n && !m->p) { m->p = (const uint8_t *)map_copy(m->fd, m->n); m->copied = m->p != NULL; }
    if (m->n && !m->p) { v9_close_fd(m->fd); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    return 0;
}
static inline void unmap(box_Map *m) { if (m->n) map_gone(m->copied, m->p, m->n); v9_close_fd(m->fd); }

static int same_file(int fd, const char *path) { V9Stat a, b; return !v9_fstat(fd, &a) && !v9_stat(path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev; }
#define LOCK_MS ((uint32_t)sys_setting_num("database.waitSeconds", 10) * 1000u)
#define LOCK_READ_MS 120000                                          /* readers of a database that cannot say which state they read, while something holds both of their files */
static __thread int lock_given = -1;                                 /* the writers' lock of the file, when this thread has it already (vdb_begin) */
static __thread const volatile int *lock_stop;                       /* a flag of the caller that ends the waiting when it is not 0 */

/* ---- waiting for a lock. All of it is done here: tries again until `most` ms are over or lock_stop is set, so nothing waits for ever.
 * path.lock        writers, one at a time, for the whole of a change
 * path.lock.next   only while somebody waits: the line they stand in, first come, first served. A writer that has just finished stands behind them
 * Readers of a plain file take no lock and no writer waits for them: the mark in path.lock says which state is finished (plain_end). A file that is written again takes the place of the old one,
 * which stays with those who have it open.
 * The extra file is taken away by the last one in line; one that a killed process left is without a lock, and the next one uses it */
enum { LK_OK, LK_SYS, LK_BUSY, LK_STOP };
/* A writer that is done can give the lock straight to a thread of the same program that waits for it, together with something (db.c: a state that is not published yet). Such a thread stands in the
 * line like all others; the lock it gets this way was never free in between */
typedef struct LockTurn { const char *path; int fd; void *with; pthread_cond_t cond; struct LockTurn *next; } LockTurn;      /* fd >= 0: it has it */
static LockTurn *turn_all; static pthread_mutex_t turn_mu = PTHREAD_MUTEX_INITIALIZER;
static __thread LockTurn *lock_turn;
static void turn_in(LockTurn *t, const char *path) {
    memset(t, 0, sizeof *t); t->path = path; t->fd = -1; pthread_cond_init(&t->cond, NULL);
    pthread_mutex_lock(&turn_mu); LockTurn **p = &turn_all; while (*p) p = &(*p)->next; *p = t; pthread_mutex_unlock(&turn_mu);
    lock_turn = t;
}
static int turn_out(LockTurn *t) {                                    /* -> the lock, or -1: nobody gave it */
    pthread_mutex_lock(&turn_mu); LockTurn **p = &turn_all; while (*p && *p != t) p = &(*p)->next; if (*p) *p = t->next; pthread_mutex_unlock(&turn_mu);
    pthread_cond_destroy(&t->cond); lock_turn = NULL;
    return t->fd;
}
static int turn_waits(const char *path) {
    int n = 0; pthread_mutex_lock(&turn_mu); for (LockTurn *t = turn_all; t; t = t->next) n += t->fd < 0 && !strcmp(t->path, path); pthread_mutex_unlock(&turn_mu); return n;
}
static int turn_give(const char *path, int fd, void *with) {          /* 1: the first one that waits has the lock now */
    int yes = 0; pthread_mutex_lock(&turn_mu);
    for (LockTurn *t = turn_all; t && !yes; t = t->next) if (t->fd < 0 && !strcmp(t->path, path)) { t->fd = fd; t->with = with; yes = 1; pthread_cond_signal(&t->cond); }
    pthread_mutex_unlock(&turn_mu); return yes;
}
static int turn_come(void) { if (!lock_turn) return 0; pthread_mutex_lock(&turn_mu); const int yes = lock_turn->fd >= 0; pthread_mutex_unlock(&turn_mu); return yes; }
static void lock_nap(uint64_t ns) {                                  /* sleeps, or until the lock is given */
    if (lock_turn) {
        struct timespec t; clock_gettime(CLOCK_REALTIME, &t); ns += (uint64_t)t.tv_nsec; t.tv_sec += (time_t)(ns / 1000000000u); t.tv_nsec = (long)(ns % 1000000000u);
        pthread_mutex_lock(&turn_mu); if (lock_turn->fd < 0) pthread_cond_timedwait(&lock_turn->cond, &turn_mu, &t); pthread_mutex_unlock(&turn_mu);
        return;
    }
#ifndef _WIN32
    const struct timespec t = {(time_t)(ns / 1000000000u), (long)(ns % 1000000000u)}; nanosleep(&t, NULL);
#else
    v9_sleep_ms((uint32_t)(ns / 1000000u ? ns / 1000000u : 1));
#endif
}
static int lock_pause(uint32_t tries, double end) {
    if (lock_stop && __atomic_load_n(lock_stop, __ATOMIC_RELAXED)) return LK_STOP;
    if (mono_now() >= end) return LK_BUSY;
    lock_nap(tries < 4 ? 1000000u : 3000000u);
    return LK_OK;
}
static int lock_soon(uint32_t tries, double end) {                   /* for the first one in line: short steps for the first 20 ms or so, or the lock would lie idle between two writers */
#ifndef _WIN32
    if (tries < 100) {
        if (lock_stop && __atomic_load_n(lock_stop, __ATOMIC_RELAXED)) return LK_STOP;
        if (mono_now() >= end) return LK_BUSY;
        lock_nap(100000);
        return LK_OK;
    }
#endif
    return lock_pause(tries, end);
}
static int lock_would(void) { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR; }
/* ---- the line of the writers: path.lock.next. Its first 8 bytes are the last number that was given out; who waits holds the byte of its number locked. First is who finds no lock on a lower one.
 * The lock of a program that dies is gone with it, so its number is passed over. The last one takes the file away. Locks belong to the open file, so threads of one program stand in line like others */
#define LINE_GIVE (1ull << 61)                                       /* locked while a number is given out or the file is taken away */
#define LINE_AT (1ull << 62)
#if defined(_WIN32)
static int line_lock(int fd, uint64_t at, uint64_t n, int how) {     /* 1: alone, 0: shared, -1: given back. Does not wait */
    if (fd < 0 || fd >= 1 << 29) { errno = EBADF; return -1; }       /* a file inside of another one (vfile.c): Microsoft's runtime ends the program at once when it is asked for such a number */
    OVERLAPPED o = {0}; o.Offset = (DWORD)at; o.OffsetHigh = (DWORD)(at >> 32);
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    const BOOL ok = how < 0 ? UnlockFileEx(h, 0, (DWORD)n, (DWORD)(n >> 32), &o) : LockFileEx(h, LOCKFILE_FAIL_IMMEDIATELY | (how ? LOCKFILE_EXCLUSIVE_LOCK : 0), 0, (DWORD)n, (DWORD)(n >> 32), &o);
    if (!ok) errno = v9_no_lock();
    return ok ? 0 : -1;
}
static int line_free(int fd, uint64_t at, uint64_t n) { if (!n) return 1; if (line_lock(fd, at, n, 0)) return 0; line_lock(fd, at, n, -1); return 1; }
#define LINE_THERE 1
#elif defined(F_OFD_SETLK)
static int line_lock(int fd, uint64_t at, uint64_t n, int how) {
    struct flock f; memset(&f, 0, sizeof f);
    f.l_type = how < 0 ? F_UNLCK : how ? F_WRLCK : F_RDLCK; f.l_whence = SEEK_SET; f.l_start = (off_t)at; f.l_len = (off_t)n;
    return fcntl(fd, F_OFD_SETLK, &f) < 0 ? -1 : 0;
}
static int line_free(int fd, uint64_t at, uint64_t n) {              /* nobody else has a lock there */
    struct flock f; memset(&f, 0, sizeof f);
    if (!n) return 1;
    f.l_type = F_WRLCK; f.l_whence = SEEK_SET; f.l_start = (off_t)at; f.l_len = (off_t)n;
    return !fcntl(fd, F_OFD_GETLK, &f) && f.l_type == F_UNLCK;
}
#define LINE_THERE 1
#else                                                                /* no such locks here: writers try in no order */
static int line_lock(int fd, uint64_t at, uint64_t n, int how) { (void)fd; (void)at; (void)n; (void)how; errno = ENOSYS; return -1; }
static int line_free(int fd, uint64_t at, uint64_t n) { (void)fd; (void)at; (void)n; return 1; }
#define LINE_THERE 0
#endif
typedef struct { int fd; uint64_t no; } Line;                        /* fd -1: not in line */
/* the end of the line. make 0: only when there is one. -> LK_OK also when no line can be made here (l->fd stays -1) */
static int line_join(const char *np, int make, double end, Line *l) {
    l->fd = -1; l->no = 0;
    if (!LINE_THERE) return LK_OK;
    for (uint32_t k = 0;; k++) {
        int fd = v9_open(np, (O_RDWR | (make ? O_CREAT : 0) | O_CLOEXEC) | O_BINARY, 0644);
        if (fd < 0) return LK_OK;
        if (!line_lock(fd, LINE_GIVE, 1, 1)) {
            uint64_t no = 0;
            if (same_file(fd, np)) {
                if (v9_pread(fd, &no, 8, 0) != 8 || no >= LINE_AT - 1) no = 0;
                no++;
                const int bad = v9_pwrite(fd, &no, 8, 0) != 8 || line_lock(fd, LINE_AT + no, 1, 1);
                line_lock(fd, LINE_GIVE, 1, -1);
                if (bad) { v9_close_fd(fd); return LK_OK; }
                l->fd = fd; l->no = no;
                return LK_OK;
            }
            line_lock(fd, LINE_GIVE, 1, -1);
        } else if (!lock_would() && errno != EACCES) { v9_close_fd(fd); return LK_OK; }
        v9_close_fd(fd);
        const int rc = lock_pause(k, end);
        if (rc) return rc;
    }
}
static void line_leave(const char *np, Line *l) {
    if (l->fd < 0) return;
    if (!line_lock(l->fd, LINE_GIVE, 1, 1)) {                        /* nobody joins now. The last one takes the file away */
        if (line_free(l->fd, LINE_AT, l->no) && line_free(l->fd, LINE_AT + l->no + 1, LINE_AT - 2 - l->no) && same_file(l->fd, np)) v9_unlink(np);
        line_lock(l->fd, LINE_GIVE, 1, -1);
    }
    line_lock(l->fd, LINE_AT + l->no, 1, -1);
    v9_close_fd(l->fd); l->fd = -1;
}
/* ---- WHAT A FILE LEAVES BESIDE ITSELF. The last one who is done with a file takes away <file>.lock, .readers, .readers.next, .rows and a .wal in which nothing stands. Always in this order: the lock on
 * it alone, without waiting; is it still the file of that name; away with it; the lock back. And whoever gets a lock on one of them looks afterwards whether it still has that name, and opens again
 * if not. So nobody guards a file with a lock that others do not see. The writers' lock is held for all of it, so no writer looks at readers or rows meanwhile, and .lock itself goes last.
 * What stays: a lock file with the mark or the note of a change that did not end; one that another user owns or that others may write, for somebody put it there; and all of them after a crash,
 * until somebody closes the file again */
typedef struct { int fd, stays; char *path; } LockOf;
static LockOf *lock_all; static uint32_t lock_nall;                  /* the writers' locks this program has. By their number: a transaction gives its lock from thread to thread */
typedef struct { char *path; uint32_t open; int seen; } Beside;      /* open: handles of a database here, seen: readers' files may be there */
static Beside *beside_all; static uint32_t beside_n;
static pthread_mutex_t lock_mu = PTHREAD_MUTEX_INITIALIZER;          /* never held while a file is touched */
static void *lock_more(void *p, size_t n) { void *q = realloc(p, n); if (!q) { fputs("vcol: out of memory\n", stderr); abort(); } return q; }
#ifndef _WIN32
static void lock_forked(void) { pthread_mutex_init(&lock_mu, NULL); lock_nall = beside_n = 0; pthread_mutex_init(&turn_mu, NULL); turn_all = NULL; lock_turn = NULL; }      /* locks and handles belong to the parent, and so does the clearing away */
static void lock_watch(void) { pthread_atfork(NULL, NULL, lock_forked); }
static pthread_once_t lock_once = PTHREAD_ONCE_INIT;
#define LOCK_WATCH() pthread_once(&lock_once, lock_watch)
#else
#define LOCK_WATCH() (void)0
#endif
static void lock_is(int fd, const char *path) {
    LOCK_WATCH();
    pthread_mutex_lock(&lock_mu);
    uint32_t k = 0; while (k < lock_nall && lock_all[k].fd != fd) k++;
    if (k == lock_nall) { lock_all = (LockOf *)lock_more(lock_all, ((size_t)lock_nall + 1) * sizeof *lock_all); lock_nall++; } else free(lock_all[k].path);      /* one that was closed without a word */
    lock_all[k] = (LockOf){fd, 0, v9_strdup(path)};
    pthread_mutex_unlock(&lock_mu);
}
static char *lock_take(int fd, int *stays) {
    char *p = NULL;
    pthread_mutex_lock(&lock_mu);
    for (uint32_t k = 0; k < lock_nall; k++) if (lock_all[k].fd == fd) { p = lock_all[k].path; *stays = lock_all[k].stays; lock_all[k] = lock_all[--lock_nall]; break; }
    pthread_mutex_unlock(&lock_mu);
    return p;
}
static void lock_stays(const char *path) {
    pthread_mutex_lock(&lock_mu);
    for (uint32_t k = 0; k < lock_nall; k++) if (!strcmp(lock_all[k].path, path)) lock_all[k].stays = 1;
    pthread_mutex_unlock(&lock_mu);
}
/* open: +1 a handle of this database, -1 it is closed, 0 a reader only. -> how many handles are open now */
static uint32_t beside_note(const char *path, int open) {
    LOCK_WATCH();
    pthread_mutex_lock(&lock_mu);
    uint32_t k = 0, n = 0; while (k < beside_n && strcmp(beside_all[k].path, path)) k++;
    if (k == beside_n && open >= 0) { beside_all = (Beside *)lock_more(beside_all, ((size_t)beside_n + 1) * sizeof *beside_all); beside_all[beside_n++] = (Beside){v9_strdup(path), 0, 0}; }
    if (k < beside_n) { Beside *b = &beside_all[k]; if (open > 0) b->open++; else if (open < 0 && b->open) b->open--; b->seen = 1; n = b->open; }
    pthread_mutex_unlock(&lock_mu);
    return n;
}
static int beside_open(const char *path) {
    pthread_mutex_lock(&lock_mu);
    uint32_t k = 0; while (k < beside_n && strcmp(beside_all[k].path, path)) k++;
    const int n = k < beside_n && beside_all[k].open;
    pthread_mutex_unlock(&lock_mu);
    return n;
}
static void beside_forget(const char *path) {
    pthread_mutex_lock(&lock_mu);
    for (uint32_t k = 0; k < beside_n; k++) if (!strcmp(beside_all[k].path, path) && !beside_all[k].open) { free(beside_all[k].path); beside_all[k] = beside_all[--beside_n]; break; }
    pthread_mutex_unlock(&lock_mu);
}
static int beside_ours(const char *p) {                              /* made by this library for this user, not put there by hand */
#ifdef _WIN32
    (void)p; return 1;
#else
    struct stat st;
    return !lstat(p, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 022);
#endif
}
/* 1: the whole of fd is locked for the moment in which its file is taken away, and by nobody else */
static int beside_whole(int fd) {
#ifdef _WIN32
    return !line_lock(fd, 0, UINT64_MAX >> 1, 1);
#else
    return !VCOL_FLOCK(fd, 1, "away") && (!LINE_THERE || !line_lock(fd, 0, INT64_MAX, 1));
#endif
}
static int vr_note_waits(const char *file);                          /* db/db.c: path.lock says where a commit began that did not end */
static int vt_wal_idle(const char *file);                            /* db/db.c: the log is not named by the state, and nothing stands in it */
/* the caller has the writers' lock */
static void beside_away(const char *path) {
    static const char *const more[] = {".readers", ".readers.next", ".rows"};
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) {
        char *p = lock_path(path, more[k]);
        const int fd = v9_open(p, (O_RDWR | O_CLOEXEC) | O_BINARY);
        if (fd >= 0) { if (beside_whole(fd) && same_file(fd, p) && beside_ours(p)) v9_unlink(p); v9_close_fd(fd); }
        free(p);
    }
    char *w = lock_path(path, ".wal"); V9Stat st;
    if (!v9_stat(w, &st) && vt_wal_idle(path) && beside_ours(w)) v9_unlink(w);
    free(w);
}
/* a lock that a thread lends to what it calls: whoever takes the writers' lock of that file there gets this one, and gives it back to here. -1: none */
static __thread int lock_lend = -1, lock_lent;
/* the writers' lock is given back; if nobody here has the file open, with all that lies beside it */
static void lock_drop(int fd) {
    if (fd >= 0 && fd == lock_lend && lock_lent) { lock_lent = 0; return; }
    const int e = errno; int stays = 0; char *path = lock_take(fd, &stays);
    if (path && !beside_open(path)) {
        beside_away(path);
        char *lp = lock_path(path, ".lock"); uint8_t b[VOS_MARK]; uint64_t no = 0; const int m = mark_get(path, b);
        if (m > 0) memcpy(&no, b + 16, 8);
        if (!stays && m >= 0 && !(no & 1) && !vr_note_waits(path) && same_file(fd, lp) && beside_ours(lp)) {
#ifdef _WIN32
            char *c = lock_path(path, ".commit"); v9_unlink(c); free(c);
#endif
            v9_unlink(lp);
        }
        free(lp); beside_forget(path);
    }
    free(path);
    VCOL_FUNLOCK(fd); v9_close_fd(fd);
    errno = e;
}
/* somebody is done with the file and has no lock on it: is something left to take away? Whoever writes it now does it afterwards */
static void beside_sweep(const char *path) {
    static const char *const any[] = {".readers", ".lock", ".rows", ".readers.next"};
    const int e = errno; int some = 0; V9Stat st;
    if (beside_open(path)) return;
    for (size_t k = 0; k < sizeof any / sizeof *any && !some; k++) { char *p = lock_path(path, any[k]); some = !v9_stat(p, &st); free(p); }
    if (!some) beside_forget(path);
    else {
        char *lp = lock_path(path, ".lock"); const int there = !v9_stat(lp, &st);
        if (!there || beside_ours(lp)) {                             /* a lock file of somebody else is no reason to make them wait */
            const int fd = v9_open(lp, (O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC) | O_BINARY, 0644);
            if (fd >= 0 && !VCOL_FLOCK(fd, 1, "writers")) { if (same_file(fd, lp)) { lock_is(fd, path); lock_drop(fd); } else { VCOL_FUNLOCK(fd); v9_close_fd(fd); } }
            else if (fd >= 0) v9_close_fd(fd);
        }
        free(lp);
    }
    errno = e;
}
/* the program ends: files that were only read */
static void beside_end(void) {
    for (;;) {
        char *p = NULL;
        pthread_mutex_lock(&lock_mu);
        for (uint32_t k = 0; k < beside_n && !p; k++) if (!beside_all[k].open) { p = beside_all[k].path; beside_all[k] = beside_all[--beside_n]; }
        pthread_mutex_unlock(&lock_mu);
        if (!p) return;
        beside_sweep(p); free(p);
    }
}
/* the writers' lock -> LK_. most 0: as good as one try; whoever only takes away a lock file is gone within that. LK_SYS: errno. First come, first served */
static int lock_writers(const char *path, uint32_t most, int *out) {
    char *lp = lock_path(path, ".lock"), *np = lock_path(path, ".lock.next");
    if (lock_lend >= 0 && !lock_lent && same_file(lock_lend, lp)) { lock_lent = 1; *out = lock_lend; free(lp); free(np); return LK_OK; }
    const double end = mono_now() + (most ? most : 2) / 1000.0;
    Line l;
    int fd = -1, rc = line_join(np, 0, end, &l);
    for (uint32_t k = 0; !rc; k++) {
        if (turn_come()) break;                                       /* the caller takes it out of the turn */
        const int first = l.fd >= 0 && line_free(l.fd, LINE_AT, l.no);
        if (l.fd < 0 || first) {
            fd = v9_open(lp, (O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC) | O_BINARY, 0644);
            if (fd < 0) { rc = LK_SYS; break; }
            if (!VCOL_FLOCK(fd, 1, "writers")) {
                if (same_file(fd, lp)) break;                        /* else somebody removed the lock file in between: this one guards nothing */
                VCOL_FUNLOCK(fd);
            } else if (!lock_would()) { int e = errno; v9_close_fd(fd); fd = -1; errno = e; rc = LK_SYS; break; }
            v9_close_fd(fd); fd = -1;
        }
        if (!k) VLOG_COUNT(VCOL_COUNT_LOCK_WAITS, 1);
        if (l.fd < 0 && most && !k) { if ((rc = line_join(np, 1, end, &l))) break; if (l.fd >= 0) continue; }      /* at once: who comes later stands behind */
        rc = first ? lock_soon(k, end) : lock_pause(k, end);
    }
    const int e = errno;
    line_leave(np, &l);
    if (lock_turn) { const int own = fd; fd = turn_out(lock_turn); if (fd >= 0) rc = LK_OK; else fd = own; }      /* also when the time was up in the same moment */
    if (!rc) lock_is(fd, path);
    free(lp); free(np);
    errno = e; *out = fd;
    return rc;
}
/* a shared lock on fd */
static int lock_shared(int fd, uint32_t most) {
    const double end = mono_now() + most / 1000.0;
    int rc = LK_OK;
    for (uint32_t k = 0; !rc && VCOL_FLOCK_SH_NB(fd, "readers"); k++) rc = lock_would() ? lock_pause(k, end) : LK_SYS;
    return rc;
}
static int lock_said(int rc, const char *path, char *err, size_t errlen) {      /* the words are looked at by vu_classify */
    if (rc == LK_SYS) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (rc == LK_STOP) return box_fail(err, errlen, "%s: waiting for a lock was cancelled", path);
    return box_fail(err, errlen, "another writer is changing this file");
}
/* of a plain file, back in its last finished state, as far as the mark of a dead writer says it. For the clean-up and for repairs; writers take lock_both */
static int lock_mended(const char *path, W5Lock *l, uint32_t most, char *err, size_t errlen) {
    l->fd = -1;
    const int rc = lock_writers(path, most, &l->mutex);
    if (rc) { l->mutex = -1; return lock_said(rc, path, err, errlen); }
    V9Stat st;
    if (v9_stat(path, &st)) { const int e = errno; w5box_unlock(l); errno = e; return lock_said(LK_SYS, path, err, errlen); }
    if (vun_mend(path, err, errlen) < 0 || mark_mend(path, err, errlen)) { w5box_unlock(l); return -1; }      /* first a change of a sealed file that did not end: it knows more than the mark */
    return 0;
}
/* under the lock: what else a crash can leave: a checkpoint, or an end that is none. Mostly two looks at the file. A file that stays damaged is no error here: who opens it says so */
static int lock_whole(const char *path, char *err, size_t errlen) {
    char *k = lock_path(path, ".ckpt");
    V9Stat st;
    int off = !v9_stat(k, &st);
    free(k);
    if (!off) {
        int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
        if (fd < 0) return 0;
        if (!v9_fstat(fd, &st)) off = !mark_ends(fd, w5_fec_logical_end_fd(fd, (uint64_t)st.st_size), 0);
        v9_close_fd(fd);
    }
    if (!off) return 0;
    VrcReport r;
    const int rc = vrc_held(path, 1, 0, &r, err, errlen);
    vrc_free(&r);
    return rc ? -1 : 0;
}
/* a sealed file is changed only by who takes the seal off or makes a new one (utils/seal/seal.c), or by what the seal does not cover: repair bytes. These say so here */
static __thread int seal_pass;
static int seal_there(const char *path) {
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), yes = 0;
    V9Stat st;
    if (fd < 0) return 0;
    if (!v9_fstat(fd, &st)) { const uint64_t end = w5_fec_logical_end_fd(fd, (uint64_t)st.st_size); yes = w5_seal_start_fd(fd, end) != end; }
    v9_close_fd(fd);
    return yes;
}
/* sealed with its structure hidden (utils/seal/seal.c, level 2): without the key it does not open, and that is no damage. 0: not; 1: a table, 2: one with changes, 3: a database */
static int seal_hides(const char *path) {
    uint8_t t[SEAL5_TAIL], h[SEAL5_HEAD];
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), yes = 0;
    V9Stat st;
    if (fd < 0) return 0;
    if (!v9_fstat(fd, &st)) {
        const uint64_t end = w5_fec_logical_end_fd(fd, (uint64_t)st.st_size);
        uint64_t area = 0, n = end >= 304 && v9_pread(fd, t, sizeof t, end - sizeof t) == (int64_t)sizeof t ? seal5_tail(t, end, &area) : 0;
        if (n && v9_pread(fd, h, sizeof h, end - n) == (int64_t)sizeof h && seal5_head(h, end - area) && (h[25] & 1)) yes = h[24];      /* bytes 16 and 17 of the statement */
    }
    v9_close_fd(fd);
    return yes;
}
/* ---- what may be done with a file (byte 52, utils/perms/perms.h). Writers ask when they have the lock, before the first byte; readers when they open a file by its name */
static __thread int perm_pass;                                        /* > 0: the bits themselves are changed, or a set has looked at all its files already */
static __thread int perm_look;                                        /* > 0: "read" is not asked for (vcol_perms_look) */
static const char may_abc[] = "rwacduvp";
static void may_letters(uint8_t bits, char out[9]) { for (int k = 0; k < 8; k++) out[k] = bits >> k & 1 ? may_abc[k] : '-'; out[8] = 0; }
static void hst_after(const char *path);                             /* utils/history/history.c */
static __thread struct { int mutex; char *path; } hst_lock[8]; static __thread uint32_t hst_nlock;      /* which plain file a lock of this thread belongs to */
static __thread char *hst_due;                                        /* a database file that this thread has just committed to */
struct Vdb;
static __thread struct { const struct Vdb *by; const char *text; char kind; } hst_cmd;      /* kind: S SQL, D documents, K keys, C clean-up, O switched on, I import, B backup, A the database app */
/* Between a commit and its entry in the history the lock is free already. Who closes a handle or cleans up in that moment would find the change of somebody else and write it down as his own: he waits
 * until it has its entry. He holds no lock then, and nobody waits for him */
static struct { char *path; uint32_t n; } hst_open_due[64]; static uint32_t hst_nopen_due;
static pthread_mutex_t hst_due_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t hst_due_c = PTHREAD_COND_INITIALIZER;
static void hst_due_count(const char *path, int more) {
    pthread_mutex_lock(&hst_due_m);
    uint32_t k = 0; while (k < hst_nopen_due && strcmp(hst_open_due[k].path, path)) k++;
    if (more && k < hst_nopen_due) hst_open_due[k].n++;
    else if (more && k < 64) { hst_open_due[k].path = v9_strdup(path); hst_open_due[k].n = 1; hst_nopen_due++; }      /* more than 64 files at the same moment: nobody waits for the rest */
    else if (!more && k < hst_nopen_due && !--hst_open_due[k].n) { free(hst_open_due[k].path); hst_open_due[k] = hst_open_due[--hst_nopen_due]; pthread_cond_broadcast(&hst_due_c); }
    pthread_mutex_unlock(&hst_due_m);
}
static void hst_due_set(const char *path) {
    if (hst_due && !strcmp(hst_due, path)) return;
    if (hst_due) { hst_due_count(hst_due, 0); free(hst_due); }
    hst_due = v9_strdup(path); hst_due_count(path, 1);
}
static __thread uint32_t hst_self;                                    /* 1: the entry that is written now is that of a change of this thread */
static int hst_due_others(const char *path) {
    pthread_mutex_lock(&hst_due_m);
    uint32_t k = 0; while (k < hst_nopen_due && strcmp(hst_open_due[k].path, path)) k++;
    const int yes = k < hst_nopen_due && hst_open_due[k].n > hst_self;
    pthread_mutex_unlock(&hst_due_m);
    return yes;
}
/* two seconds at most */
static void hst_due_wait(const char *path) {
    struct timespec end; clock_gettime(CLOCK_REALTIME, &end); end.tv_sec += 2;
    pthread_mutex_lock(&hst_due_m);
    for (int late = 0; !late;) {
        uint32_t k = 0; while (k < hst_nopen_due && strcmp(hst_open_due[k].path, path)) k++;
        if (k == hst_nopen_due || hst_open_due[k].n <= hst_self) break;
        late = pthread_cond_timedwait(&hst_due_c, &hst_due_m, &end) != 0;
    }
    pthread_mutex_unlock(&hst_due_m);
}
static __thread int hst_busy;                                         /* an entry is being written: the locks taken for it make none */
static __thread int hst_own;                                          /* > 0: utils/history writes; nobody else changes a history */
static int vcf_may(const char *path, int writes, char *err, size_t errlen);      /* utils/config/config.c: is the Config.vcol of this folder right? */
/* settings.json, permissions.readOnly: asked by may_go for everything that is changed in a file, and by what makes or changes one without may_go. Copies and exports are no changes. 0 or VU_E_PERM */
static int ro_is(const char *path, char *err, size_t errlen) {
    if (hst_own || !sys_setting_on("permissions.readOnly", 0)) return 0;
    box_fail(err, errlen, "%s: Vcol changes no file here: permissions.readOnly is true in settings.json", path); return VU_E_PERM;
}
static int may_go(const char *path, uint32_t need, char *err, size_t errlen) {
    static const char *const what[8] = {"reading", "changing it", "appending", "adding columns, tables or entries", "deleting", "updating", "keeping versions", "changing its partitions"};
    VHead k;
    if (need & ~(uint32_t)VCOL_MAY_READ && ro_is(path, err, errlen)) return -1;
    if (!name_own && !(perm_look && need == VCOL_MAY_READ)) {        /* data that were called so before these names were kept: a package's name still allows reading */
        const int is = name_kind(path);
        if (is && (is == NAME_CONFIG || need & ~(uint32_t)VCOL_MAY_READ)) { name_says(is, path, err, errlen); return -1; }
    }
    if (!hst_own && vcf_may(path, (need & ~(uint32_t)VCOL_MAY_READ) != 0, err, errlen)) return -1;
    if (!hst_own && need & ~(uint32_t)VCOL_MAY_READ) {
        char *h = vt_is(path) ? vt_file(path) : NULL; const int no = hdr_head(h ? h : path, &k) > 0 && k.history;
        if (no) box_fail(err, errlen, "%s: a history (.vcol.hist) is only written by Vcol itself, when the file beside it changes", h ? h : path);
        free(h); if (no) return -1;
    }
    if (perm_pass || (perm_look && need == VCOL_MAY_READ)) return 0;
    char *f = vt_is(path) ? vt_file(path) : NULL;
    const char *file = f ? f : path;
    int rc = 0;
    if (hdr_head(file, &k) > 0) {
        if (need & (VCOL_MAY_APPEND | VCOL_MAY_CREATE | VCOL_MAY_DELETE | VCOL_MAY_UPDATE)) need |= VCOL_MAY_WRITE;
        if (k.flags & VCOL_F_ARCHIVE && !(need & MAY_ENTRY)) need &= VCOL_MAY_READ | VCOL_MAY_WRITE;      /* the rows of its tables say nothing about entries */
        const uint32_t no = need & 0xFF & ~(uint32_t)k.may;
        char has[9];
        may_letters(k.may, has);
        if (no) {
            int b = 0;
            while (!(no >> b & 1)) b++;
            rc = box_fail(err, errlen, "%s: %s is not allowed here (%s); vcol perms %.120s --allow %c", file, what[b], has, file, may_abc[b]);
        } else if (need & MAY_INNER && k.state & VCOL_S_NO_INNER) rc = box_fail(err, errlen, "%s: keeping versions inside the file is not allowed here; vcol perms %.120s --internal on", file, file);
    }
    free(f);
    return rc;
}
#define SEAL_SAYS "%s: sealed: give the key, or take the seal off with vcol unseal"
static int lock_both(const char *path, W5Lock *l, uint32_t most, char *err, size_t errlen) {      /* of a plain file, for a writer */
    void *want = cln_want(path);                                     /* the clean-up of this program is no other writer that a caller has to be told of */
    int rc = lock_mended(path, l, most, err, errlen);
    cln_want_end(want);
    const int hidden = !rc && seal_hides(path);
    if (!rc && !hidden && (rc = lock_whole(path, err, errlen))) w5box_unlock(l);      /* nobody can say that of a hidden one */
    if (!rc && !seal_pass && seal_there(path)) { w5box_unlock(l); rc = box_fail(err, errlen, SEAL_SAYS, path); }
    if (!rc && may_go(path, VCOL_MAY_WRITE, err, errlen)) { w5box_unlock(l); rc = -1; }
    if (!rc && l->mutex >= 0 && hst_nlock < 8) { hst_lock[hst_nlock].mutex = l->mutex; hst_lock[hst_nlock++].path = v9_strdup(path); }
    return rc;
}
static int box_lock_ms(const char *path, W5Lock *l, uint32_t most, char *err, size_t errlen) {
    l->fd = l->mutex = -1;
    if (vt_is(path)) return vt_lock(path, l, err, errlen);
    if (vr_is(path)) return box_fail(err, errlen, "%s: this is a database file: change its tables, not the file", path);
    { char *f = vvr_hook_file(path); if (f) { free(f); return box_fail(err, errlen, "%s: a version of a family never changes: vvr_work (vcol ver FILE path BRANCH) gives the file to change", path); } }
    return lock_both(path, l, most, err, errlen);
}
int w5box_lock(const char *path, W5Lock *l, char *err, size_t errlen) { return box_lock_ms(path, l, 0, err, errlen); }
void w5box_unlock(W5Lock *l) {
    char *mine = NULL; const int e = errno;
    for (uint32_t k = 0; k < hst_nlock; k++) if (l->mutex >= 0 && hst_lock[k].mutex == l->mutex) { mine = hst_lock[k].path; hst_lock[k] = hst_lock[--hst_nlock]; break; }
    vt_unlock(l);
    if (l->fd >= 0) { VCOL_FUNLOCK(l->fd); v9_close_fd(l->fd); }
    if (l->mutex >= 0) lock_drop(l->mutex);
    l->fd = l->mutex = -1;
    vt_tell_log();
    const int due = hst_due != NULL;
    if (due) { free(mine); mine = hst_due; hst_due = NULL; }
    if (mine) { hst_self = (uint32_t)due; hst_after(mine); hst_self = 0; if (due) hst_due_count(mine, 0); beside_sweep(mine); free(mine); }      /* the history has read it once more */
    errno = e;
}

static inline int wall(int fd, const void *p, uint64_t n, uint64_t at) {
    const uint8_t *q = p;
    while (n) { int64_t k = v9_pwrite(fd, q, n > (1u << 30) ? 1u << 30 : n, at); if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; } q += k; n -= (uint64_t)k; at += (uint64_t)k; }
    return 0;
}

/* the rights of a new file: those of the file that it is a temporary one of, 0644 for all others (the umask counts as ever) */
int tmp_rights(const char *path) {
    int m = 0644;
#ifndef _WIN32
    if (!vos_is_temp(path)) return m;
    char *p = lock_path(path, ""); V9Stat st;
    while (vos_is_temp(p)) { char *q = strrchr(p, '-'); while (q && q > p && *q != '.') q--; if (!q || q == p) break; *q = 0; }      /* perhaps several times */
    if (!v9_stat(p, &st) && V9_ISREG(st.st_mode)) m = (int)(st.st_mode & 0666) | 0600;
    free(p);
#else
    (void)path;
#endif
    return m;
}
static inline char *tmp_name(const char *path, const char *kind) {
    uint8_t r[8];
    if (v9_random_bytes(r, 8)) return NULL;
    char *t = (char *)edit_xmalloc(strlen(path) + 48);
    size_t pl = strcspn(path, "\x1f");                                /* of a table: beside its file */
    sprintf(t, "%.*s.%s-%02x%02x%02x%02x%02x%02x%02x%02x", (int)pl, path, kind, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    vos_made(t);
    return t;
}

/* the writers' lock, waiting up to ten seconds for writers that only have their last step to do */
static int lock_wait(const char *path, W5Lock *l, char *err, size_t errlen) { return box_lock_ms(path, l, LOCK_MS, err, errlen); }
/* the same for a repair: what is damaged is still as it was found */
static int lock_as_is(const char *path, W5Lock *l, char *err, size_t errlen) {
    l->fd = l->mutex = -1;
    if (vt_is(path) || vr_is(path)) return lock_wait(path, l, err, errlen);
    void *want = cln_want(path);
    const int rc = lock_mended(path, l, LOCK_MS, err, errlen);
    cln_want_end(want);
    return rc;
}
/* only the writers' lock: the table may not exist yet */
static int lock_name(const char *path, W5Lock *l, char *err, size_t errlen) {
    l->fd = -1;
    int rc = lock_writers(path, LOCK_MS, &l->mutex);
    if (rc) { l->mutex = -1; return lock_said(rc, path, err, errlen); }
    if (vun_mend(path, err, errlen) < 0) { w5box_unlock(l); return -1; }
    return 0;
}

/* puts tmp in the place of path: the new file is the state from here on, and whoever has the old one open keeps it */
static int rename_held(const char *tmp, const char *path) {
    if (v9_rename_replace(tmp, path)) return -1;
    if (mark_own && !strcmp(mark_own, path)) mark_end();
    return 0;
}

typedef struct { const uint8_t *p; uint64_t n; int fd, copied; } conv_Map;
static inline int map(const char *path, conv_Map *m, char *err, size_t errlen) {
    m->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (m->fd < 0) return conv_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    v9_fstat(m->fd, &st);
    m->n = (uint64_t)st.st_size;
    m->p = m->n ? (const uint8_t *)v9_mmap_ro(m->fd, 0, m->n) : (const uint8_t *)"";
    m->copied = 0;
    if (!m->p) { m->p = (const uint8_t *)map_copy(m->fd, m->n); m->copied = m->p != NULL; }
    if (!m->p) { v9_close_fd(m->fd); return conv_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    return 0;
}
static inline void conv_unmap(conv_Map *m) { if (m->n) map_gone(m->copied, m->p, m->n); v9_close_fd(m->fd); }
#endif

/* ================================================================ the end of the program */

#ifdef _WIN32
/* atexit of a DLL runs when the DLL is taken down: then all other threads are gone, and a task that is not done never will be. So the runtime of the program itself is asked, which is
 * one of two DLLs. A program that has its runtime inside (built with /MT, as node.exe is) runs nothing of this when Vcol is a DLL beside it: there the packages call VCOL_WORK_END */
static void (*volatile vos_ends[16])(void);
static volatile LONG vos_nends;
static void __cdecl vos_run_ends(void) {
    FARPROC f = GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlDllShutdownInProgress");
    unsigned char (NTAPI *late)(void);
    memcpy(&late, &f, sizeof f);
    if (f && late()) return;                                         /* too late: nobody is left to wait for */
    for (LONG k = InterlockedExchange(&vos_nends, 0); k-- > 0;) if (k < 16 && vos_ends[k]) vos_ends[k]();
}
static int __cdecl vos_run_ends_too(void) { vos_run_ends(); return 0; }
static void vos_register(void) {
    HMODULE me = NULL, h;
    FARPROC f;
    int (__cdecl *put)(void (__cdecl *)(void));
    int (__cdecl *(__cdecl *old)(int (__cdecl *)(void)))(void);
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)(void *)vos_register, &me)) return;      /* it stays until the end */
    if (me == GetModuleHandleA(NULL)) { atexit(vos_run_ends); return; }
    if ((h = GetModuleHandleA("ucrtbase.dll")) && (f = GetProcAddress(h, "_crt_atexit"))) { memcpy(&put, &f, sizeof f); (void)put(vos_run_ends); }
    if ((h = GetModuleHandleA("msvcrt.dll")) && (f = GetProcAddress(h, "_onexit"))) { memcpy(&old, &f, sizeof f); (void)old(vos_run_ends_too); }      /* whichever of the two it is: the second finds nothing */
}
void vos_at_end(void (*f)(void)) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, vos_register);
    const LONG k = InterlockedIncrement(&vos_nends) - 1;
    if (k < 16) vos_ends[k] = f;
}
#else
void vos_at_end(void (*f)(void)) { atexit(f); }
#endif

#include "made.c"
