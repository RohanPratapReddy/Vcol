/* pc_posix.c: part of pc.c. Folders, names and details on Linux and macOS. What differs between the two: pc_linux.c, pc_mac.c */
#include <dirent.h>
#include <grp.h>
#include <pwd.h>
#include <sys/statvfs.h>
#include <sys/xattr.h>
typedef struct { int fd; } PcDir;
static int pcx_below(int top, const char *rel);                       /* the folder below an open one, without a link on the way. -1 with errno, maybe ENOSYS: step by step then */
static void pcx_entry(int fd, const char *name, const struct stat *st, PcEntry *e);      /* made, cloud, mount */
static int pcx_rename(int fd, const char *from, const char *to);      /* in one folder, never over what is there. EINVAL, ENOSYS, ENOTSUP: this drive cannot say it in one step */
static int pcs_clone(int from, int to);                               /* 0: `to` has the bytes of `from` without taking room for them */
static void pcx_forget(int fd);
static void pcx_hurry(int fd);
static ssize_t pcx_attr_read(int fd, const char *name, void *p, size_t n);
static int pcx_attr_write(int fd, const char *name, const void *p, size_t n);
#ifdef __APPLE__
#define PCX_NS(st) ((int64_t)(st).st_mtimespec.tv_sec * 1000000000 + (st).st_mtimespec.tv_nsec)
#define PCX_MAC 1
#else
#define PCX_NS(st) ((int64_t)(st).st_mtim.tv_sec * 1000000000 + (st).st_mtim.tv_nsec)
#define PCX_MAC 0
#endif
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
    e->mtime = PCX_NS(st) >= 0 ? PCX_NS(st) / 1000000 : (PCX_NS(st) - 999999) / 1000000; e->opened = (int64_t)st.st_atime * 1000; e->hidden = *name == '.' && name[1]; e->full = 1;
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
/* ---- for copy.c. A file is an open number on every system, and lies in an open folder */
static int pcs_take(const PcDir *d, const char *name, const PcEntry *was, int64_t *ns) {      /* for reading: this very file, and only a file */
    const int fd = openat(d->fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); struct stat st; int e = 0; if (fd < 0) return -1;
    if (fstat(fd, &st)) e = errno; else if (!S_ISREG(st.st_mode)) e = EINVAL; else if (was->ino && ((uint64_t)st.st_ino != was->ino || (uint64_t)st.st_dev != was->dev)) e = ESTALE;
    if (e) { close(fd); errno = e; return -1; }
    *ns = PCX_NS(st); return fd;
}
static int pcs_still(int fd, uint64_t *size, int64_t *ns) { struct stat st; if (fstat(fd, &st)) return -1; *size = (uint64_t)st.st_size; *ns = PCX_NS(st); return 0; }
static int pcs_new(const PcDir *d, const char *name) { return openat(d->fd, name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600); }
static int pcs_gone(const PcDir *d, const char *name) { return unlinkat(d->fd, name, 0); }
static int pcs_folder(const PcDir *d, const char *name) { return mkdirat(d->fd, name, 0777); }
static int pcs_link_new(const PcDir *d, const char *name, const char *target, int folder) { (void)folder; return symlinkat(target, d->fd, name); }
static int pcs_twin(const PcDir *d, const char *name, const PcDir *to, const char *as) { return linkat(d->fd, name, to->fd, as, 0); }
static int pcs_name(const PcDir *d, const char *from, const char *to, int over) {      /* over 0: never onto something that is there */
    if (over) return renameat(d->fd, from, d->fd, to);
    if (!pcx_rename(d->fd, from, to)) return 0;
    if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP && errno != EOPNOTSUPP) return -1;
    if (!linkat(d->fd, from, d->fd, to, 0)) { (void)unlinkat(d->fd, from, 0); return 0; }      /* a drive without that call: a second name never replaces either */
    if (errno == EEXIST) return -1;
    struct stat st; if (!fstatat(d->fd, to, &st, AT_SYMLINK_NOFOLLOW)) { errno = EEXIST; return -1; }      /* FAT: only a look before. Weaker, and there is no other way */
    return renameat(d->fd, from, d->fd, to);
}
static int pcx_umask(void) {                                          /* of this program; asking for it means setting it, so once */
    static int m = -1; int v = __atomic_load_n(&m, __ATOMIC_ACQUIRE); if (v < 0) { const mode_t u = umask(077); umask(u); v = (int)u; __atomic_store_n(&m, v, __ATOMIC_RELEASE); } return v;
}
static int pcs_letters(const PcEntry *e) { return (int)(e->mode & 0777); }
/* the last things: rights and time. letters -1: the usual ones. A drive that knows no rights says no to them, which is fine */
static void pcs_seal(int fd, int64_t ns, int letters, int folder) {
    (void)fchmod(fd, ((mode_t)(letters >= 0 ? letters : folder ? 0777 : 0666) & ~(mode_t)pcx_umask()) | (folder ? 0700 : letters >= 0 && !(letters & 0200) ? 0400 : 0600));
    struct timespec t[2]; int64_t s = ns / 1000000000, r = ns % 1000000000; if (r < 0) { r += 1000000000; s--; } t[0].tv_sec = 0; t[0].tv_nsec = UTIME_OMIT; t[1].tv_sec = (time_t)s; t[1].tv_nsec = (long)r; (void)futimens(fd, t);
}
static void pcs_folder_seal(const PcDir *d, const char *name, int64_t ns, int letters) { const int fd = openat(d->fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); if (fd >= 0) { pcs_seal(fd, ns, letters, 1); close(fd); } }
static void pcs_settle(const PcDir *d) { const int fd = openat(d->fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (fd >= 0) { (void)fsync(fd); close(fd); } }      /* the names are on the disk */
static void pcs_hurry(int fd) { pcx_hurry(fd); }                     /* its bytes may go to the disk now; nobody waits */
static void pcs_unread(int fd) { pcx_forget(fd); }                    /* reading it again asks the disk, where the system lets itself be told */
/* extra attributes that go along: user.*, and the mark that a file came from the internet. In Vcol all of them have names that begin with user. */
static void pcs_attrs(const PcDir *d, const char *name, int fd, void (*each)(void *who, const char *name, const uint8_t *p, size_t n), void *who) {
    (void)d; (void)name; char *l = (char *)edit_xmalloc(65537); uint8_t *b = (uint8_t *)edit_xmalloc(65536); const ssize_t n = pcx_attrs(fd, l, 65536); char as[300];
    if (n > 0) { l[n] = 0; for (char *s = l; s < l + n; s += strlen(s) + 1) {
        const int mark = !strcmp(s, "com.apple.quarantine"); if (!mark && strncmp(s, "user.", 5)) continue;
        const ssize_t z = pcx_attr_read(fd, s, b, 65536); if (z < 0 || snprintf(as, sizeof as, "%s%s", mark ? "user." : "", s) >= (int)sizeof as) continue;
        each(who, as, b, (size_t)z);
    } }
    free(l); free(b);
}
static int pcs_attr_put(const PcDir *d, const char *name, int fd, const char *as, const uint8_t *p, size_t n) { (void)d; (void)name; return pcx_attr_write(fd, strcmp(as, "user.com.apple.quarantine") || !PCX_MAC ? as : as + 5, p, n); }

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
