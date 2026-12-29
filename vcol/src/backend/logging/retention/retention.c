/* retention.c */
#include "retention.h"
#include "../data/data.h"
#include "../format/format.h"
#include "../telemetry/telemetry.h"
#include <zstd.h>
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

static const int64_t vlog_limit_else[5] = {30, 100, (int64_t)1 << 30, (int64_t)50 << 20, 1};
static int64_t vlog_limit[5] = {30, 100, (int64_t)1 << 30, (int64_t)50 << 20, 1};      /* in the order of vcol_log_limits_t */

static void vlog_limits_list(const vcol_log_limits_t *l, int64_t v[5]) { v[0] = l->max_age_days; v[1] = l->max_files; v[2] = l->max_total_bytes; v[3] = l->max_file_bytes; v[4] = l->compress_after_days; }
const char *vlog_limits_start(const vcol_log_limits_t *l, int env) {
    static const char *const names[5] = {"VCOL_LOG_MAX_DAYS", "VCOL_LOG_MAX_FILES", "VCOL_LOG_MAX_TOTAL_MB", "VCOL_LOG_MAX_FILE_MB", "VCOL_LOG_COMPRESS_DAYS"};
    const char *bad = NULL;
    int64_t v[5];
    vlog_limits_list(l, v);
    for (int k = 0; k < 5; k++) {
        const char *s = !v[k] && env ? vlog_env(names[k]) : NULL;
        if (s) {
            char *end;
            errno = 0;
            long long x = strtoll(s, &end, 10);
            if (errno || *end || end == s || x < -1 || x > (1ll << 40)) bad = names[k];
            else v[k] = (k == 2 || k == 3) && x > 0 ? (int64_t)x << 20 : (int64_t)x;
        }
        __atomic_store_n(&vlog_limit[k], v[k] ? v[k] : vlog_limit_else[k], __ATOMIC_RELAXED);
    }
    return bad;
}
int vcol_log_limits(const vcol_log_limits_t *l, char *err, size_t errlen) {
    int64_t v[5];
    if (!l) { if (err && errlen) snprintf(err, errlen, "no limits"); return VU_E_ARG; }
    vlog_limits_list(l, v);
    for (int k = 0; k < 5; k++) if (v[k] < -1) { if (err && errlen) snprintf(err, errlen, "a limit is a number, 0 (as it is) or -1 (none)"); return VU_E_ARG; }
    for (int k = 0; k < 5; k++) if (v[k]) __atomic_store_n(&vlog_limit[k], v[k], __ATOMIC_RELAXED);
    return 0;
}
void vlog_limits_now(vcol_log_limits_t *o) {
    int64_t v[5];
    for (int k = 0; k < 5; k++) v[k] = __atomic_load_n(&vlog_limit[k], __ATOMIC_RELAXED);
    *o = (vcol_log_limits_t){v[0], v[1], v[2], v[3], v[4]};
}

void vlog_file_name(char out[VLOG_NAME_MOST], const char *app, uint64_t ns, int pid) {
    uint64_t ms = ns / 1000000, t = ms / 1000 % 86400;
    int y; unsigned m, d;
    vcol_civil((int64_t)(ms / 86400000), &y, &m, &d);
    snprintf(out, VLOG_NAME_MOST, "%.32s-%04d%02u%02uT%02u%02u%02u%03uZ-%d.log", app, y % 10000, m, d, (unsigned)(t / 3600), (unsigned)(t / 60 % 60), (unsigned)(t % 60), (unsigned)(ms % 1000), pid);
}
static int vlog_digits(const char **p, int n, uint64_t *v) {
    *v = 0;
    for (int k = 0; k < n; k++, ++*p) { if (**p < '0' || **p > '9') return 0; *v = *v * 10 + (uint64_t)(**p - '0'); }
    return 1;
}
int vlog_file_parse(const char *s, const char *app, uint64_t *ms, long *pid, int *packed) {
    size_t n = strlen(app);
    uint64_t y, mo, d, h, mi, se, f, id = 0;
    if (strncmp(s, app, n) || s[n] != '-') return 0;
    s += n + 1;
    if (!vlog_digits(&s, 4, &y) || !vlog_digits(&s, 2, &mo) || !vlog_digits(&s, 2, &d) || *s++ != 'T') return 0;
    if (!vlog_digits(&s, 2, &h) || !vlog_digits(&s, 2, &mi) || !vlog_digits(&s, 2, &se) || !vlog_digits(&s, 3, &f) || *s++ != 'Z' || *s++ != '-') return 0;
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 59 || *s < '1' || *s > '9') return 0;
    for (int k = 0; *s >= '0' && *s <= '9'; k++, s++) { if (k == 10) return 0; id = id * 10 + (uint64_t)(*s - '0'); }
    if (strcmp(s, ".log") && strcmp(s, ".log.zst")) return 0;
    if (id > 0x7FFFFFFFu) return 0;
    *packed = s[4] != 0;
    *pid = (long)id;
    *ms = ((uint64_t)vcol_days((int)y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + se) * 1000 + f;
    return 1;
}

typedef struct { char name[VLOG_NAME_MOST]; uint64_t ms, size; long pid; int packed, gone; } VlogFile;
static int vlog_file_cmp(const void *a, const void *b) {
    const VlogFile *x = (const VlogFile *)a, *y = (const VlogFile *)b;
    return x->ms != y->ms ? (x->ms < y->ms ? -1 : 1) : x->pid != y->pid ? (x->pid < y->pid ? -1 : 1) : x->packed - y->packed;
}
static int vlog_file_add(VlogFile **l, size_t *n, size_t *cap, const char *app, const char *name, uint64_t size) {
    VlogFile f;
    memset(&f, 0, sizeof f);
    if (strlen(name) >= VLOG_NAME_MOST || !vlog_file_parse(name, app, &f.ms, &f.pid, &f.packed)) return 0;
    if (*n == *cap) {
        size_t c = *cap ? *cap * 2 : 64;
        VlogFile *p = (VlogFile *)realloc(*l, c * sizeof *p);
        if (!p) return -1;
        *l = p; *cap = c;
    }
    memcpy(f.name, name, strlen(name) + 1);                            /* it fits: looked at above */
    f.size = size;
    (*l)[(*n)++] = f;
    return 0;
}
/* only regular files that lie directly in the folder; a link is never followed */
static VlogFile *vlog_file_list(const char *dir, const char *app, size_t *n) {
    VlogFile *l = NULL;
    size_t cap = 0;
    char path[PATH_MAX];
    *n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA x;
    if (snprintf(path, sizeof path, "%s\\*", dir) >= (int)sizeof path) return NULL;
    HANDLE h = FindFirstFileA(path, &x);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    do {
        if (x.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (vlog_file_add(&l, n, &cap, app, x.cFileName, (uint64_t)x.nFileSizeHigh << 32 | x.nFileSizeLow)) break;
    } while (FindNextFileA(h, &x));
    FindClose(h);
#else
    DIR *h = opendir(dir);
    if (!h) return NULL;
    for (struct dirent *x; (x = readdir(h));) {
        struct stat st;
        if (snprintf(path, sizeof path, "%s/%s", dir, x->d_name) >= (int)sizeof path || lstat(path, &st) || !S_ISREG(st.st_mode)) continue;
        if (vlog_file_add(&l, n, &cap, app, x->d_name, (uint64_t)st.st_size)) break;
    }
    closedir(h);
#endif
    if (*n) qsort(l, *n, sizeof *l, vlog_file_cmp);
    return l;
}
static int vlog_write_plain(int fd, const char *p, size_t n) {
    while (n) {
        int64_t w = v9_write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w; n -= (size_t)w;
    }
    return 0;
}
/* from -> to (a new file), piece by piece. 0: it is on the disk */
static int vlog_pack(const char *from, const char *to, uint64_t *size) {
    const size_t piece = 1 << 17;
    int in = v9_open(from, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_BINARY), out = in < 0 ? -1 : v9_open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600), rc = -1;
    char *a = (char *)malloc(piece), *b = (char *)malloc(piece);
    ZSTD_CCtx *c = ZSTD_createCCtx();
    *size = 0;
    if (in >= 0 && out >= 0 && a && b && c) {
        ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, 3);
        ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
        for (int last = 0; !last;) {
            int64_t n = v9_read(in, a, piece);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) goto out;
            last = !n;
            ZSTD_inBuffer i = {a, (size_t)n, 0};
            for (size_t left = 1; last ? left != 0 : i.pos < i.size;) {
                ZSTD_outBuffer o = {b, piece, 0};
                left = ZSTD_compressStream2(c, &o, &i, last ? ZSTD_e_end : ZSTD_e_continue);
                if (ZSTD_isError(left) || vlog_write_plain(out, b, o.pos)) goto out;
                *size += o.pos;
            }
        }
        rc = v9_fsync(out) ? -1 : 0;
    }
out:
    if (in >= 0) v9_close_fd(in);
    if (out >= 0) { if (v9_close_fd(out)) rc = -1; if (rc) v9_unlink(to); }
    ZSTD_freeCCtx(c); free(a); free(b);
    return rc;
}

void vlog_retention(const char *dir, const char *app, const char *writing) {
    char path[PATH_MAX], to[PATH_MAX];
    vcol_log_limits_t l;
    size_t n = 0;
    if (snprintf(path, sizeof path, "%s/.%s.lock", dir, app) >= (int)sizeof path) return;
    int lock = v9_open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600);
    if (lock < 0) return;
    if (v9_flock_ex(lock, 1)) { v9_close_fd(lock); return; }
    VlogFile *f = vlog_file_list(dir, app, &n);
    uint64_t now = vlog_wall_ns() / 1000000, total = 0, count = n;
    const uint64_t day = 86400000;
    int me = v9_getpid();
    vlog_limits_now(&l);
    for (size_t k = 0; k < n; k++) total += f[k].size;
    for (size_t k = 0; k < n; k++) {
        VlogFile *x = &f[k];
        uint64_t age = now > x->ms ? now - x->ms : 0;
        int in_use = writing && !strcmp(x->name, writing), mine = x->pid == me;
        if (x->gone || in_use || !(mine || age > 2 * day || v9_pid_gone(x->pid))) continue;      /* another process may still write to it */
        if (snprintf(path, sizeof path, "%s/%s", dir, x->name) >= (int)sizeof path) continue;
        if (x->packed && k && !f[k - 1].packed && f[k - 1].ms == x->ms && f[k - 1].pid == x->pid && !f[k - 1].gone) continue;      /* looked at with the .log before it */
        int twin = !x->packed && k + 1 < n && f[k + 1].packed && f[k + 1].ms == x->ms && f[k + 1].pid == x->pid;
        if (twin) {                                                    /* packing was interrupted: the .log is whole, the .zst perhaps not */
            snprintf(to, sizeof to, "%s/%s", dir, f[k + 1].name);
            if (v9_unlink(to)) continue;
            f[k + 1].gone = 1; total -= f[k + 1].size; count--;
        }
        if ((l.max_age_days > 0 && age / day >= (uint64_t)l.max_age_days) || (l.max_files > 0 && count > (uint64_t)l.max_files) || (l.max_total_bytes > 0 && total > (uint64_t)l.max_total_bytes)) {
            if (!v9_unlink(path)) { x->gone = 1; total -= x->size; count--; VLOG_ADD(files_deleted, 1); }
        } else if (!x->packed && l.compress_after_days > 0 && age / day >= (uint64_t)l.compress_after_days && snprintf(to, sizeof to, "%s.zst", path) < (int)sizeof to) {
            uint64_t size;
            if (!vlog_pack(path, to, &size)) {
                v9_fsync_dir(dir);                                     /* the new name is on the disk before the old one goes */
                if (!v9_unlink(path)) { total = total - x->size + size; VLOG_ADD(files_compressed, 1); }
            }
        }
    }
    free(f);
    v9_funlock(lock); v9_close_fd(lock);
}
