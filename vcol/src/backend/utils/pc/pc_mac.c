/* pc_mac.c: part of pc_posix.c. macOS: getmntinfo, the fixed names of the known folders. The window does not show it before somebody has tried it on a Mac (use/pc.c); the command line does */
#include <sys/mount.h>
#include <sys/param.h>
static int pcx_below(int top, const char *rel) { (void)top; (void)rel; errno = ENOSYS; return -1; }
static void pcx_entry(int fd, const char *name, const struct stat *st, PcEntry *e) {
    e->made = (int64_t)st->st_birthtimespec.tv_sec * 1000; e->hidden |= (st->st_flags & UF_HIDDEN) != 0; e->cloud = (st->st_flags & 0x40000000u) != 0;      /* SF_DATALESS: the bytes are in a cloud */
    struct stat up; e->mount = e->kind == PC_FOLDER && name[0] != '.' && !fstat(fd, &up) && up.st_dev != st->st_dev;
}
static ssize_t pcx_attrs(int fd, char *b, size_t n) { return flistxattr(fd, b, n, 0); }
static ssize_t pcx_attr(int fd, const char *name) { return fgetxattr(fd, name, NULL, 0, 0, 0); }
static ssize_t pcx_attr_read(int fd, const char *name, void *p, size_t n) { return fgetxattr(fd, name, p, n, 0, 0); }
static int pcx_attr_write(int fd, const char *name, const void *p, size_t n) { return fsetxattr(fd, name, p, n, 0, 0); }
static int pcx_rename(int fd, const char *from, const char *to) { return renameatx_np(fd, from, fd, to, RENAME_EXCL); }
static int pcs_clone(int from, int to) { (void)from; (void)to; errno = ENOTSUP; return -1; }      /* fclonefileat makes a file of its own, with the attributes and rights of the first: the pieces do */
static void pcx_hurry(int fd) { (void)fd; }
static void pcx_forget(int fd) { (void)fcntl(fd, F_NOCACHE, 1); }
static void pcs_drives(void) {                                        /* nothing in a known folder is read: macOS would ask the person for it before they went there */
    static const char *const usual[] = {NULL, "Documents", "Downloads", "Desktop", "Pictures", "Music", "Movies"}; char *home = pcx_home();
    if (home) { pcx_known(0, home); for (int k = 1; k < 7; k++) { char *p = vu_path(home, usual[k]); pcx_known(k, p); free(p); } }
    free(home); pc_drive("", "/", "disk", "", 910);
    struct statfs *m = NULL; const int n = getmntinfo_r_np(&m, MNT_NOWAIT);      /* NOWAIT: what is known, no server is asked */
    for (int k = 0; k < n; k++) {
        const char *at = m[k].f_mntonname; if (!at[1] || (m[k].f_flags & MNT_DONTBROWSE) || !strcmp(m[k].f_fstypename, "devfs") || !strcmp(m[k].f_fstypename, "autofs")) continue;
        pc_drive(at, strrchr(at, '/') + 1, !(m[k].f_flags & MNT_LOCAL) ? "network" : !strcmp(m[k].f_fstypename, "cd9660") || !strcmp(m[k].f_fstypename, "udf") ? "cd" : (m[k].f_flags & MNT_REMOVABLE) ? "usb" : "disk", "", 0);
    }
    free(m);
}
static int pcs_ask(const char *path, const char *kind, PcFacts *f) {
    struct statfs s; (void)kind; if (statfs(*path ? path : "/", &s)) return -1;
    f->size = (uint64_t)s.f_blocks * s.f_bsize; f->free = (uint64_t)s.f_bavail * s.f_bsize; f->read_only = (s.f_flags & MNT_RDONLY) != 0; snprintf(f->system, sizeof f->system, "%s", !strcmp(s.f_fstypename, "apfs") ? "APFS" : s.f_fstypename);
    return 0;
}
