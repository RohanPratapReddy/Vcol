/* pc_posix.c: part of pc.c. Folders, names and details on Linux and macOS. What differs between the two: pc_linux.c, pc_mac.c */
#include <dirent.h>
#include <grp.h>
#include <pwd.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
typedef struct { int fd; } PcDir;
static int pcx_below(int top, const char *rel);                       /* the folder below an open one, without a link on the way. -1 with errno, maybe ENOSYS: step by step then */
static void pcx_entry(int fd, const char *name, const struct stat *st, PcEntry *e);      /* made, cloud, mount */
#ifndef O_PATH
#define O_PATH O_RDONLY
#endif
#define PCX_WAY (O_PATH | O_DIRECTORY | O_CLOEXEC)

static int pcs_dir(const char *root, const char *rel, PcDir *d) {
    int fd = open(*root ? root : "/", PCX_WAY); d->fd = -1; if (fd < 0) return -1;
    if (!*rel) { d->fd = fd; return 0; }
    int in = pcx_below(fd, rel);
    if (in < 0 && (errno == ENOSYS || errno == EPERM || errno == EINVAL)) {
        char *w = vu_dup(rel, strlen(rel)), *p = w; in = dup(fd); errno = 0;
        while (in >= 0 && p) {
            char *z = strchr(p, '/'); if (z) *z++ = 0;
            int next = openat(in, p, PCX_WAY | O_NOFOLLOW), e = errno; struct stat st;
            if (next < 0 && !fstatat(in, p, &st, AT_SYMLINK_NOFOLLOW) && S_ISLNK(st.st_mode)) e = ELOOP;      /* ENOTDIR on Linux */
            close(in); in = next; errno = e; p = z;
        }
        free(w);
    }
    const int e = errno; close(fd); errno = e; d->fd = in; return in < 0 ? -1 : 0;
}
static void pcs_shut(PcDir *d) { if (d->fd >= 0) close(d->fd); d->fd = -1; }
static int pcx_kind(mode_t m) { return S_ISREG(m) ? PC_FILE : S_ISDIR(m) ? PC_FOLDER : S_ISLNK(m) ? PC_LINK : PC_OTHER; }
static int pcs_entry(const PcDir *d, const char *name, PcEntry *e) {
    struct stat st; memset(e, 0, sizeof *e); if (fstatat(d->fd, name, &st, AT_SYMLINK_NOFOLLOW)) return -1;
    e->kind = (uint8_t)pcx_kind(st.st_mode); e->size = (uint64_t)st.st_size; e->disk = (uint64_t)st.st_blocks * 512; e->dev = (uint64_t)st.st_dev; e->ino = (uint64_t)st.st_ino; e->names = (uint32_t)st.st_nlink; e->mode = (uint32_t)st.st_mode & 07777;
    e->mtime = (int64_t)st.st_mtime * 1000; e->opened = (int64_t)st.st_atime * 1000; e->hidden = *name == '.' && name[1]; e->full = 1;
    if (e->kind <= PC_FOLDER) e->may = (uint8_t)((faccessat(d->fd, name, R_OK, AT_EACCESS) ? 0 : PC_MAY_READ) | (faccessat(d->fd, name, W_OK, AT_EACCESS) ? 0 : PC_MAY_WRITE));
    pcx_entry(d->fd, name, &st, e); return 0;
}
static int pcs_read(const PcDir *d, int hidden, const volatile int *stop, PcNames *l) {
    const int fd = openat(d->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC); DIR *dir = fd < 0 ? NULL : fdopendir(fd); if (!dir) { const int e = errno; if (fd >= 0) close(fd); errno = e; return -1; }
    int e = 0; for (struct dirent *x; (errno = 0, x = readdir(dir)) != NULL;) {
        const char *s = x->d_name; if (*s == '.' && (!hidden || !s[1] || (s[1] == '.' && !s[2]))) continue;
        PcEntry t; memset(&t, 0, sizeof t); t.kind = x->d_type == DT_REG ? PC_FILE : x->d_type == DT_DIR ? PC_FOLDER : x->d_type == DT_LNK ? PC_LINK : PC_OTHER;
        if (x->d_type == DT_UNKNOWN && pcs_entry(d, s, &t)) continue;
        pc_entry_add(l, s, strlen(s), &t); if (!(l->n & 4095) && v9_told(stop)) { e = EINTR; break; }
    }
    if (!e) e = errno;
    closedir(dir); errno = e; return e ? -1 : 0;
}
static char *pcs_link(const PcDir *d, const char *name) {             /* free(), or NULL */
    char t[PATH_MAX + 1]; const ssize_t n = readlinkat(d->fd, name, t, PATH_MAX); return n < 0 ? NULL : vu_dup(t, (size_t)n);
}
static char *pcs_real(const char *path) { char *r = realpath(path, NULL); if (r && !r[1]) *r = 0; return r; }      /* "/" is "" here */
static ssize_t pcx_attrs(int fd, char *b, size_t n);
static ssize_t pcx_attr(int fd, const char *name);
static void pcs_more(const PcDir *d, const char *name, const PcEntry *e, WJBuf *out) {
    struct stat st; char b[2048], r[10]; struct passwd p, *u = NULL; struct group g, *w = NULL; vu_f(out, ",\"made_ms\":%lld,\"opened_ms\":%lld,\"disk_size\":%llu,\"names\":%u", (long long)e->made, (long long)e->opened, VU_U(e->disk), e->names);
    if (!fstatat(d->fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
        if (getpwuid_r(st.st_uid, &p, b, sizeof b, &u) || !u) snprintf(b, sizeof b, "%lu", (unsigned long)st.st_uid);
        vu_s(out, ",\"owner\":"); vu_q(out, u ? u->pw_name : b);
        if (getgrgid_r(st.st_gid, &g, b, sizeof b, &w) || !w) snprintf(b, sizeof b, "%lu", (unsigned long)st.st_gid);
        vu_s(out, ",\"group\":"); vu_q(out, w ? w->gr_name : b);
    }
    for (int k = 0; k < 9; k++) r[k] = e->mode >> (8 - k) & 1 ? "rwxrwxrwx"[k] : '-';
    r[9] = 0; vu_f(out, ",\"rights\":\"%s\"", r);
    int from = 0, some = 0; vu_s(out, ",\"streams\":[");
    const int fd = e->kind <= PC_FOLDER && !e->cloud ? openat(d->fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) : -1;      /* files and folders only: a pipe would wait */
    if (fd >= 0) {
        char *l = (char *)edit_xmalloc(65537); const ssize_t n = pcx_attrs(fd, l, 65536);
        if (n > 0) { l[n] = 0; for (char *s = l; s < l + n; s += strlen(s) + 1) { const ssize_t z = pcx_attr(fd, s); from |= !strcmp(s, "user.xdg.origin.url") || !strcmp(s, "com.apple.quarantine"); vu_s(out, some++ ? ",{\"name\":" : "{\"name\":"); vu_q(out, s); vu_f(out, ",\"size\":%lld}", (long long)(z < 0 ? 0 : z)); } }
        free(l); close(fd);
    }
    vu_f(out, "],\"from_internet\":%s", from ? "true" : "false");
}
static char *pcx_home(void) {                                         /* with no link in it. free(), or NULL */
    const char *h = getenv("HOME"); char b[2048]; struct passwd p, *u = NULL; if (!h || *h != '/') h = !getpwuid_r(getuid(), &p, b, sizeof b, &u) && u ? u->pw_dir : NULL;
    return h ? realpath(h, NULL) : NULL;
}
static const char *const pcx_as[] = {"home", "documents", "downloads", "desktop", "pictures", "music", "videos"};
static void pcx_known(int k, const char *path) {                      /* one of the known folders, when it is there */
    struct stat st; char *r = realpath(path, NULL); if (r && r[1] && !stat(r, &st) && S_ISDIR(st.st_mode)) pc_drive(r, strrchr(r, '/') + 1, "place", pcx_as[k], (uint32_t)(PC_FIRST + k));
    free(r);
}
#ifdef __APPLE__
#include "pc_mac.c"
#else
#include "pc_linux.c"
#endif
