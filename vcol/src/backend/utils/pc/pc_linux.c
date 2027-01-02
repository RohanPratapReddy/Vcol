/* pc_linux.c: part of pc_posix.c. Linux: openat2, statx, /proc/self/mountinfo, the folders of user-dirs.dirs */
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
static int pcx_below(int top, const char *rel) {
#ifndef SYS_openat2
#define SYS_openat2 437                                               /* the same number everywhere */
#endif
    const struct { uint64_t flags, mode, resolve; } how = {PCX_WAY, 0, 0x08 | 0x04 | 0x02};      /* RESOLVE_BENEATH, NO_SYMLINKS, NO_MAGICLINKS */
    return (int)syscall(SYS_openat2, top, rel, &how, sizeof how);
}
static void pcx_entry(int fd, const char *name, const struct stat *st, PcEntry *e) {
    (void)st;
#ifdef STATX_BTIME
    struct statx x; if (statx(fd, name, AT_SYMLINK_NOFOLLOW | AT_STATX_DONT_SYNC | AT_NO_AUTOMOUNT, STATX_BTIME, &x)) return;
    if (x.stx_mask & STATX_BTIME) e->made = (int64_t)x.stx_btime.tv_sec * 1000;
    e->mount = e->kind == PC_FOLDER && (x.stx_attributes & 0x2000 /* STATX_ATTR_MOUNT_ROOT */) && name[0] != '.';
#else
    (void)fd; (void)name; (void)e;
#endif
}
static ssize_t pcx_attrs(int fd, char *b, size_t n) { return flistxattr(fd, b, n); }
static ssize_t pcx_attr(int fd, const char *name) { return fgetxattr(fd, name, NULL, 0); }

static ssize_t pcx_attr_read(int fd, const char *name, void *p, size_t n) { return fgetxattr(fd, name, p, n); }
static int pcx_attr_write(int fd, const char *name, const void *p, size_t n) { return fsetxattr(fd, name, p, n, 0); }
static int pcx_rename(int fd, const char *from, const char *to) {
#ifdef SYS_renameat2
    return (int)syscall(SYS_renameat2, fd, from, fd, to, 1);          /* RENAME_NOREPLACE */
#else
    (void)fd; (void)from; (void)to; errno = ENOSYS; return -1;
#endif
}
static int pcs_clone(int from, int to) { return ioctl(to, FICLONE, from); }      /* Btrfs, XFS, bcachefs. Others say no */
static void pcx_hurry(int fd) { (void)sync_file_range(fd, 0, 0, SYNC_FILE_RANGE_WRITE); }
static void pcx_forget(int fd) { (void)posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED); }

static void pcx_plain(char *s) {                                      /* \040 in mountinfo is a blank */
    char *o = s; for (; *s; s++) if (*s == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] && s[3]) { *o++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + s[3] - '0'); s += 3; } else *o++ = *s;
    *o = 0;
}
static int pcx_word(const char *list, const char *w) { const size_t n = strlen(w); for (const char *p = list; (p = strstr(p, w)); p += n) if (p[-1] == ' ' && p[n] == ' ') return 1; return 0; }
static int pcx_under(const char *path, const char *top) { const size_t n = strlen(top); return !strncmp(path, top, n) && (!path[n] || path[n] == '/'); }
static const char *pcx_disk(unsigned major_, unsigned minor_, const char *system) {      /* USB: that is in the name of the device below /sys */
    char p[64], *r; const char *k = "disk"; if (!strcmp(system, "iso9660") || !strcmp(system, "udf")) return "cd";
    snprintf(p, sizeof p, "/sys/dev/block/%u:%u", major_, minor_); if ((r = realpath(p, NULL)) && strstr(r, "/usb")) k = "usb";
    free(r); return k;
}
static void pcs_drives(void) {
    char *home = pcx_home(), *line = NULL; size_t cap = 0; FILE *f;
    if (home) {
        static const char *const key[] = {NULL, "XDG_DOCUMENTS_DIR", "XDG_DOWNLOAD_DIR", "XDG_DESKTOP_DIR", "XDG_PICTURES_DIR", "XDG_MUSIC_DIR", "XDG_VIDEOS_DIR"}, *const usual[] = {NULL, "Documents", "Downloads", "Desktop", "Pictures", "Music", "Videos"}; int had = 0;
        pcx_known(0, home); const char *cfg = getenv("XDG_CONFIG_HOME"); char *p = cfg && *cfg == '/' ? vu_path(cfg, "user-dirs.dirs") : vu_path(home, ".config/user-dirs.dirs");
        if ((f = fopen(p, "re"))) {
            while (getline(&line, &cap, f) > 0) for (int k = 1; k < 7; k++) {
                const size_t n = strlen(key[k]); char *s = line + strspn(line, " \t"), *e; if (strncmp(s, key[k], n) || strncmp(s + n, "=\"", 2)) continue;
                s += n + 2; if (!(e = strrchr(s, '"'))) continue;
                *e = 0; char *in = !strncmp(s, "$HOME/", 6) ? vu_path(home, s + 6) : *s == '/' ? vu_dup(s, strlen(s)) : NULL; if (in && strcmp(in, home)) pcx_known(k, in);
                had |= 1 << k; free(in);
            }
            fclose(f);
        }
        free(p); for (int k = 1; k < 7; k++) if (!(had & 1 << k)) { char *in = vu_path(home, usual[k]); pcx_known(k, in); free(in); }
    }
    free(home); pc_drive("", "/", "disk", "", 910);
    if (!(f = fopen("/proc/self/mountinfo", "re"))) { free(line); return; }
    unsigned had[400][2]; int nhad = 0;
    while (getline(&line, &cap, f) > 0) {                             /* 36 35 98:0 /root /where options .. - type source options */
        static const char made[] = " proc sysfs tmpfs devtmpfs devpts cgroup cgroup2 mqueue hugetlbfs debugfs tracefs securityfs pstore bpf configfs fusectl autofs binfmt_misc rpc_pipefs nfsd nsfs squashfs ramfs efivarfs rootfs selinuxfs smackfs overlay fuse.gvfsd-fuse fuse.portal fuse.lxcfs fuse.snapfuse resctrl ",
            net[] = " nfs nfs4 cifs smb3 smbfs ceph glusterfs fuse.glusterfs fuse.sshfs fuse.rclone davfs fuse.davfs2 ncpfs afs ";
        static const char *const inner[] = {"/proc", "/sys", "/dev", "/boot", "/run", "/snap", "/usr", "/var/lib/docker", "/var/lib/snapd", "/var/snap", "/var/lib/containers", "/mnt/wslg", "/mnt/wsl", "/Docker", "/init", "/tmp", "/etc"};
        unsigned a, b; char *w[5], *s = line, *t = strstr(line, " - "), *e; int n = 0; if (!t || sscanf(line, "%*u %*u %u:%u", &a, &b) != 2) continue;
        *t = 0; t += 3; for (; n < 5 && (w[n] = strsep(&s, " ")); n++) {}
        if (n < 5) continue;
        if ((e = strchr(t, ' '))) *e = 0;
        char *at = w[4]; pcx_plain(at); int no = !at[1] || pcx_word(made, t); struct stat st;
        for (size_t k = 0; k < sizeof inner / sizeof *inner && !no; k++) no = pcx_under(at, inner[k]) && !pcx_under(at, "/run/media");
        for (int k = 0; k < nhad && !no; k++) no = had[k][0] == a && had[k][1] == b;      /* a part of a drive that is there already, shown in a second place */
        if (nhad < 400 && (!no || !at[1])) { had[nhad][0] = a; had[nhad++][1] = b; }
        if (no) continue;
        const int far = pcx_word(net, t); if (strcmp(w[3], "/") && !strcmp(t, "ext4") && !far) { if (lstat(at, &st) || !S_ISDIR(st.st_mode)) continue; }      /* a file that a container got from outside */
        const char *last = strrchr(at, '/') + 1; char drive[3] = {0};
        if ((!strcmp(t, "9p") || !strcmp(t, "drvfs")) && !strncmp(at, "/mnt/", 5) && at[5] && !at[6]) { drive[0] = (char)toupper((unsigned char)at[5]); drive[1] = ':'; last = drive; }      /* WSL: a drive of Windows */
        pc_drive(at, last, far ? "network" : pcx_disk(a, b, t), "", 0);
    }
    fclose(f); free(line);
}
static int pcs_ask(const char *path, const char *kind, PcFacts *f) {
    struct statvfs v; struct stat st; (void)kind; const char *p = *path ? path : "/"; if (statvfs(p, &v)) return -1;
    f->size = (uint64_t)v.f_blocks * v.f_frsize; f->free = (uint64_t)v.f_bavail * v.f_frsize; f->read_only = (v.f_flag & ST_RDONLY) != 0; if (stat(p, &st)) return -1;
    FILE *m = fopen("/proc/self/mountinfo", "re"); char *line = NULL; size_t cap = 0; unsigned a, b;      /* the type stands beside the number of the device, which is another one for parts of Btrfs: then the longest folder above it */
    size_t most = 0; while (m && getline(&line, &cap, m) > 0) {
        char *t = strstr(line, " - "), *w[5], *s = line, *e; int n = 0; if (!t || sscanf(line, "%*u %*u %u:%u", &a, &b) != 2) continue;
        *t = 0; t += 3; if ((e = strchr(t, ' '))) *e = 0;
        for (; n < 5 && (w[n] = strsep(&s, " ")); n++) {}
        if (n < 5) continue;
        pcx_plain(w[4]); const size_t z = strlen(w[4]); if ((z == 1 || pcx_under(p, w[4])) && z >= most) { most = z; snprintf(f->system, sizeof f->system, "%s", !strcmp(t, "fuseblk") ? "NTFS" : t); }
    }
    if (m) fclose(m);
    free(line); DIR *d = opendir("/dev/disk/by-label");               /* names of drives */
    for (struct dirent *x; d && !*f->label && (x = readdir(d));) { struct stat y; if (*x->d_name == '.' || fstatat(dirfd(d), x->d_name, &y, 0) || !S_ISBLK(y.st_mode) || y.st_rdev != st.st_dev) continue; snprintf(f->label, sizeof f->label, "%.79s", x->d_name); }
    if (d) closedir(d);
    return 0;
}
