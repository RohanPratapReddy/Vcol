/* fuse.c: a mounted file system on Linux. Speaks the protocol of <linux/fuse.h> with /dev/fuse itself, without a library. Part of vcol.c.
 * The program fusermount3 of the system opens the device, mounts, and gives the open device to us: so no administrator is needed. Always nosuid and nodev.
 * The kernel keeps names and attributes for one second. All who use a mount are the same user of the file system (mount.h), so nobody sees there what was meant for somebody else.
 * What comes from the kernel is checked for its length, and every name for its end, before it is used. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_fuse_part_of_vcol_c;
#elif defined(__linux__)
#include <linux/fuse.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <sys/wait.h>

#define VMF_WRITE (256u << 10)                                        /* bytes of one read or write */
#define VMF_BUFFER (VMF_WRITE + 8192)                                 /* a request with its head */
#define VMF_XATTR (64u << 10)
#define VMF_SECONDS 1u

typedef struct {
    int fd; Vmt *m; const char *file; VmtOpt o;
    const volatile int *stop; int end; uint32_t uid, gid; int ready;
} Vmf;                                                                /* end: several threads look at it */
static void vmf_end(Vmf *f) { __atomic_store_n(&f->end, 1, __ATOMIC_RELEASE); }
static int vmf_over(const Vmf *f) { return __atomic_load_n(&f->end, __ATOMIC_ACQUIRE); }

static int vmf_errno(int rc) {
    switch (rc) {
    case VU_OK: return 0;
    case VU_E_ARG: return EINVAL;
    case VU_E_NOTFOUND: return ENOENT;
    case VU_E_EXISTS: return EEXIST;
    case VU_E_PERM: return EACCES;
    case VU_E_BUSY: return EBUSY;
    case VU_E_FULL: return ENOSPC;
    case VU_E_LIMIT: return EFBIG;
    case VU_E_UNSUPPORTED: return EPERM;
    case VMT_E_NOTEMPTY: return ENOTEMPTY;
    case VMT_E_NOTFOLDER: return ENOTDIR;
    case VMT_E_FOLDER: return EISDIR;
    case VMT_E_NOATTR: return ENODATA;
    default: return EIO;
    }
}
static void vmf_answer(const Vmf *f, uint64_t unique, int error, const void *p, size_t n) {
    struct fuse_out_header h;
    struct iovec v[2];
    memset(&h, 0, sizeof h);
    if (error) n = 0;
    h.len = (uint32_t)(sizeof h + n); h.error = -error; h.unique = unique;
    v[0].iov_base = &h; v[0].iov_len = sizeof h; v[1].iov_base = (void *)(uintptr_t)p; v[1].iov_len = n;
    ssize_t r;
    do r = writev(f->fd, v, n ? 2 : 1); while (r < 0 && errno == EINTR);      /* ENOENT: whoever asked has been interrupted. Nothing to do then */
}
static void vmf_attr(const Vmf *f, const VmtAttr *a, struct fuse_attr *o) {
    memset(o, 0, sizeof *o);
    int64_t s = a->mtime / 1000000000, ns = a->mtime % 1000000000;
    if (ns < 0) { ns += 1000000000; s--; }
    o->ino = a->no; o->size = a->size; o->blocks = a->size / 512 + (a->size % 512 != 0);
    o->atime = o->mtime = o->ctime = (uint64_t)s; o->atimensec = o->mtimensec = o->ctimensec = (uint32_t)ns;
    o->mode = a->mode | (a->kind == VFS_FOLDER ? S_IFDIR : a->kind == VFS_LINK ? S_IFLNK : S_IFREG);
    o->nlink = a->kind == VFS_FOLDER ? 2 : a->names > UINT32_MAX ? UINT32_MAX : (uint32_t)a->names;
    o->uid = a->mine ? f->uid : 65534; o->gid = a->mine ? f->gid : 65534; o->blksize = VFS_FRAME;
}
static void vmf_entry(const Vmf *f, uint64_t unique, int rc, const VmtAttr *a) {
    struct fuse_entry_out o;
    memset(&o, 0, sizeof o);
    if (!rc) { o.nodeid = a->no; o.generation = 1; o.entry_valid = o.attr_valid = VMF_SECONDS; vmf_attr(f, a, &o.attr); }
    vmf_answer(f, unique, vmf_errno(rc), &o, sizeof o);
}
/* a name in a request -> the bytes behind it. NULL: it has no end */
static const uint8_t *vmf_name(const uint8_t *p, const uint8_t *end, const char **out) {
    const uint8_t *z = p < end ? (const uint8_t *)memchr(p, 0, (size_t)(end - p)) : NULL;
    *out = (const char *)p;
    return z ? z + 1 : NULL;
}
static int vmf_how(uint32_t flags) {
    const uint32_t a = flags & O_ACCMODE;
    return (a != O_WRONLY ? VMT_READ : 0) | (a != O_RDONLY ? (flags & O_APPEND ? VMT_APPEND : VMT_WRITE) : 0) | (flags & O_TRUNC && a != O_RDONLY ? VMT_CUT : 0);
}
static VmtHandle *vmf_handle(uint64_t fh) { return (VmtHandle *)(uintptr_t)fh; }      /* the kernel gives back only what it got from us */

typedef struct { uint8_t *p; uint64_t n, cap; } VmfNames;
static int vmf_names(void *who, const char *name, const uint8_t *p, uint64_t n) {
    VmfNames *l = (VmfNames *)who;
    const size_t z = strlen(name) + 1;
    (void)p; (void)n;
    if (strncmp(name, "user.", 5)) return 0;
    if (l->n + z <= l->cap) memcpy(l->p + l->n, name, z);
    l->n += z;
    return 0;
}
static void vmf_setattr(Vmf *f, const struct fuse_in_header *h, const struct fuse_setattr_in *in, char *err, size_t errlen) {
    struct fuse_attr_out o;
    VmtAttr a;
    const uint32_t w = in->valid;
    int rc = vmt_attr(f->m, h->nodeid, &a, err, errlen), e = vmf_errno(rc);
    if (!e && ((w & FATTR_UID && in->uid != (a.mine ? f->uid : 65534)) || (w & FATTR_GID && in->gid != (a.mine ? f->gid : 65534)))) e = EPERM;      /* owners here are users of the file system: vcol fs chown */
    if (!e && w & FATTR_SIZE) e = vmf_errno(vmt_cut(f->m, h->nodeid, w & FATTR_FH ? vmf_handle(in->fh) : NULL, in->size, err, errlen));
    if (!e && w & FATTR_MODE) e = vmf_errno(vmt_mode(f->m, h->nodeid, in->mode & 07777, err, errlen));
    if (!e && w & (FATTR_MTIME | FATTR_MTIME_NOW)) {
        const int64_t s = (int64_t)in->mtime;
        if (!(w & FATTR_MTIME_NOW) && (s > 9000000000ll || s < -9000000000ll)) e = EINVAL;      /* more does not fit into ns */
        else e = vmf_errno(vmt_time(f->m, h->nodeid, w & FATTR_MTIME_NOW ? fst_now_ns() : s * 1000000000 + in->mtimensec % 1000000000, err, errlen));
    }
    if (!e) e = vmf_errno(vmt_attr(f->m, h->nodeid, &a, err, errlen));
    memset(&o, 0, sizeof o);
    if (!e) { o.attr_valid = VMF_SECONDS; vmf_attr(f, &a, &o.attr); }
    vmf_answer(f, h->unique, e, &o, sizeof o);
}
static void vmf_readdir(Vmf *f, const struct fuse_in_header *h, const struct fuse_read_in *in, uint8_t *out, char *err, size_t errlen) {
    const uint32_t most = in->size < VMF_WRITE ? in->size : VMF_WRITE;
    uint32_t n = 0;
    int rc = VU_OK;
    for (uint64_t at = in->offset;; at++) {                           /* 0: ".", 1: "..", then the entries */
        VmtEntry e = {NULL, h->nodeid, VFS_FOLDER};
        if (at >= 2) { if ((rc = vmt_entry(f->m, vmf_handle(in->fh), at - 2, &e, err, errlen)) <= 0) break; }
        const char *name = at >= 2 ? e.name : at ? ".." : ".";
        const uint32_t len = (uint32_t)strlen(name), all = (uint32_t)FUSE_DIRENT_ALIGN(FUSE_NAME_OFFSET + len);
        const int full = all > most - n;
        if (!full) {
            struct fuse_dirent d;
            memset(&d, 0, sizeof d);
            d.ino = e.no; d.off = at + 1; d.namelen = len; d.type = e.kind == VFS_FOLDER ? 4 : e.kind == VFS_LINK ? 10 : 8;      /* DT_DIR, DT_LNK, DT_REG */
            memset(out + n, 0, all);
            memcpy(out + n, &d, FUSE_NAME_OFFSET); memcpy(out + n + FUSE_NAME_OFFSET, name, len);
            n += all;
        }
        free(e.name);
        if (full) break;
    }
    vmf_answer(f, h->unique, n ? 0 : vmf_errno(rc < 0 ? rc : 0), out, n);
}
static void vmf_init(Vmf *f, const struct fuse_in_header *h, const uint8_t *p, size_t n) {
    struct fuse_init_in in;
    struct fuse_init_out o;
    memset(&in, 0, sizeof in); memset(&o, 0, sizeof o);
    memcpy(&in, p, n < sizeof in ? n : sizeof in);
    o.major = FUSE_KERNEL_VERSION; o.minor = 31;                      /* what this file was written for */
    if (in.major > FUSE_KERNEL_VERSION) { vmf_answer(f, h->unique, 0, &o, sizeof o); return; }      /* it asks again, as we speak */
    if (in.major < FUSE_KERNEL_VERSION || in.minor < 28) { vmf_answer(f, h->unique, EPROTO, NULL, 0); vmf_end(f); return; }      /* Linux before 4.20 */
    if (in.minor < o.minor) o.minor = in.minor;
    o.max_readahead = in.max_readahead; o.max_write = VMF_WRITE; o.time_gran = 1; o.max_background = 16; o.congestion_threshold = 12;
    o.max_pages = (uint16_t)(VMF_WRITE / (uint32_t)sysconf(_SC_PAGESIZE));
    if (!o.max_pages) o.max_pages = 1;
    o.flags = in.flags & (FUSE_ASYNC_READ | FUSE_BIG_WRITES | FUSE_AUTO_INVAL_DATA | FUSE_PARALLEL_DIROPS | FUSE_MAX_PAGES);
    f->ready = 1;
    vmf_answer(f, h->unique, 0, &o, sizeof o);
}
/* one request. b: all of it, n bytes; out: VMF_BUFFER bytes for an answer */
static void vmf_do(Vmf *f, const uint8_t *b, size_t n, uint8_t *out) {
    char err[512] = "";
    struct fuse_in_header h;
    VmtAttr a;
    const char *s, *t;
    int rc, e;
    if (n < sizeof h) return;
    memcpy(&h, b, sizeof h);
    if (h.len != n) return;
    const uint8_t *p = b + sizeof h, *end = b + n;
    const size_t len = n - sizeof h;
#define TAKE(type, in) type in; if (len < sizeof in) goto bad; memcpy(&in, p, sizeof in); p += sizeof in
#define NAME(x) if (!(p = vmf_name(p, end, &x))) goto bad
#define EMPTY(rc) vmf_answer(f, h.unique, vmf_errno(rc), NULL, 0)
    if (!f->ready && h.opcode != FUSE_INIT) { vmf_answer(f, h.unique, EIO, NULL, 0); return; }
    switch (h.opcode) {
    case FUSE_INIT: if (len < 16) goto bad; vmf_init(f, &h, p, len); return;
    case FUSE_DESTROY: vmt_tick(f->m, 0); vmf_answer(f, h.unique, 0, NULL, 0); vmf_end(f); return;
    case FUSE_FORGET: { TAKE(struct fuse_forget_in, in); vmt_forget(f->m, h.nodeid, in.nlookup); return; }      /* these three have no answer */
    case FUSE_BATCH_FORGET: {
        TAKE(struct fuse_batch_forget_in, in);
        for (uint32_t k = 0; k < in.count && (size_t)(end - p) >= sizeof(struct fuse_forget_one); k++) { struct fuse_forget_one x; memcpy(&x, p, sizeof x); p += sizeof x; vmt_forget(f->m, x.nodeid, x.nlookup); }
        return;
    }
    case FUSE_INTERRUPT: return;                                      /* no call here takes long */
    case FUSE_LOOKUP: NAME(s); rc = vmt_lookup(f->m, h.nodeid, s, &a, err, sizeof err); vmf_entry(f, h.unique, rc, &a); return;
    case FUSE_GETATTR: {
        struct fuse_attr_out o;
        memset(&o, 0, sizeof o);
        if (!(rc = vmt_attr(f->m, h.nodeid, &a, err, sizeof err))) { o.attr_valid = VMF_SECONDS; vmf_attr(f, &a, &o.attr); }
        vmf_answer(f, h.unique, vmf_errno(rc), &o, sizeof o);
        return;
    }
    case FUSE_SETATTR: { TAKE(struct fuse_setattr_in, in); vmf_setattr(f, &h, &in, err, sizeof err); return; }
    case FUSE_READLINK: { char *z; rc = vmt_target(f->m, h.nodeid, &z, err, sizeof err); vmf_answer(f, h.unique, vmf_errno(rc), z, z ? strlen(z) : 0); free(z); return; }
    case FUSE_SYMLINK: NAME(s); NAME(t); rc = vmt_make(f->m, h.nodeid, s, VFS_LINK, 0777, t, &a, err, sizeof err); vmf_entry(f, h.unique, rc, &a); return;
    case FUSE_MKDIR: { TAKE(struct fuse_mkdir_in, in); NAME(s); rc = vmt_make(f->m, h.nodeid, s, VFS_FOLDER, in.mode & 07777, NULL, &a, err, sizeof err); vmf_entry(f, h.unique, rc, &a); return; }
    case FUSE_MKNOD: {
        TAKE(struct fuse_mknod_in, in); NAME(s);
        if (in.mode & S_IFMT && !S_ISREG(in.mode)) { vmf_answer(f, h.unique, EPERM, NULL, 0); return; }      /* no devices, pipes or sockets */
        rc = vmt_make(f->m, h.nodeid, s, VFS_FILE, in.mode & 07777, NULL, &a, err, sizeof err); vmf_entry(f, h.unique, rc, &a);
        return;
    }
    case FUSE_UNLINK: NAME(s); EMPTY(vmt_remove(f->m, h.nodeid, s, 0, err, sizeof err)); return;
    case FUSE_RMDIR: NAME(s); EMPTY(vmt_remove(f->m, h.nodeid, s, 1, err, sizeof err)); return;
    case FUSE_RENAME: { TAKE(struct fuse_rename_in, in); NAME(s); NAME(t); EMPTY(vmt_rename(f->m, h.nodeid, s, in.newdir, t, 1, err, sizeof err)); return; }
    case FUSE_RENAME2: {
        TAKE(struct fuse_rename2_in, in); NAME(s); NAME(t);
        if (in.flags & ~1u) { vmf_answer(f, h.unique, EINVAL, NULL, 0); return; }      /* 1: RENAME_NOREPLACE. Exchanging two entries is not there */
        EMPTY(vmt_rename(f->m, h.nodeid, s, in.newdir, t, !(in.flags & 1), err, sizeof err));
        return;
    }
    case FUSE_LINK: { TAKE(struct fuse_link_in, in); NAME(s); rc = vmt_name(f->m, in.oldnodeid, h.nodeid, s, &a, err, sizeof err); vmf_entry(f, h.unique, rc, &a); return; }
    case FUSE_OPEN: case FUSE_OPENDIR: {
        struct fuse_open_out o;
        VmtHandle *x;
        TAKE(struct fuse_open_in, in);
        memset(&o, 0, sizeof o);
        rc = vmt_begin(f->m, h.nodeid, h.opcode == FUSE_OPENDIR ? 0 : vmf_how(in.flags), &x, err, sizeof err);
        o.fh = (uint64_t)(uintptr_t)x;
        vmf_answer(f, h.unique, vmf_errno(rc), &o, sizeof o);
        return;
    }
    case FUSE_CREATE: {
        struct { struct fuse_entry_out e; struct fuse_open_out o; } r;
        VmtHandle *x = NULL;
        TAKE(struct fuse_create_in, in); NAME(s);
        memset(&r, 0, sizeof r);
        rc = vmt_make(f->m, h.nodeid, s, VFS_FILE, in.mode & 07777, NULL, &a, err, sizeof err);
        if (rc == VU_E_EXISTS && !(in.flags & O_EXCL)) rc = vmt_lookup(f->m, h.nodeid, s, &a, err, sizeof err);      /* somebody was faster */
        if (!rc && (rc = vmt_begin(f->m, a.no, vmf_how(in.flags), &x, err, sizeof err))) vmt_forget(f->m, a.no, 1);
        if (!rc) { r.e.nodeid = a.no; r.e.generation = 1; r.e.entry_valid = r.e.attr_valid = VMF_SECONDS; vmf_attr(f, &a, &r.e.attr); r.o.fh = (uint64_t)(uintptr_t)x; }
        vmf_answer(f, h.unique, vmf_errno(rc), &r, sizeof r);
        return;
    }
    case FUSE_RELEASE: case FUSE_RELEASEDIR: { TAKE(struct fuse_release_in, in); EMPTY(vmt_end(f->m, vmf_handle(in.fh), err, sizeof err)); return; }
    case FUSE_READ: {
        uint64_t got;
        TAKE(struct fuse_read_in, in);
        rc = vmt_read(f->m, vmf_handle(in.fh), in.offset, out, in.size < VMF_WRITE ? in.size : VMF_WRITE, &got, err, sizeof err);
        vmf_answer(f, h.unique, vmf_errno(rc), out, rc ? 0 : (size_t)got);
        return;
    }
    case FUSE_WRITE: {
        struct fuse_write_out o;
        TAKE(struct fuse_write_in, in);
        if (in.size > (size_t)(end - p)) goto bad;
        rc = vmt_write(f->m, vmf_handle(in.fh), in.offset, p, in.size, err, sizeof err);
        memset(&o, 0, sizeof o); o.size = in.size;
        vmf_answer(f, h.unique, vmf_errno(rc), &o, sizeof o);
        return;
    }
    case FUSE_FLUSH: { TAKE(struct fuse_flush_in, in); EMPTY(vmt_sync(f->m, vmf_handle(in.fh), err, sizeof err)); return; }      /* close: here the program still hears of an error */
    case FUSE_FSYNC: { TAKE(struct fuse_fsync_in, in); EMPTY(vmt_sync(f->m, vmf_handle(in.fh), err, sizeof err)); return; }
    case FUSE_FSYNCDIR: vmf_answer(f, h.unique, 0, NULL, 0); return;  /* names are on the disk at once */
    case FUSE_READDIR: { TAKE(struct fuse_read_in, in); vmf_readdir(f, &h, &in, out, err, sizeof err); return; }
    case FUSE_STATFS: {
        struct fuse_statfs_out o;
        struct statvfs v;
        memset(&o, 0, sizeof o);
        e = statvfs(f->file, &v) ? errno : 0;                         /* the room is that of the disk with the file */
        if (!e) { o.st.blocks = v.f_blocks; o.st.bfree = v.f_bfree; o.st.bavail = v.f_bavail; o.st.files = v.f_files; o.st.ffree = v.f_ffree; o.st.bsize = (uint32_t)v.f_bsize; o.st.frsize = (uint32_t)v.f_frsize; o.st.namelen = VFS_NAME_MOST; }
        vmf_answer(f, h.unique, e, &o, sizeof o);
        return;
    }
    case FUSE_ACCESS: {
        TAKE(struct fuse_access_in, in);
        rc = vmt_attr(f->m, h.nodeid, &a, err, sizeof err);
        e = vmf_errno(rc);
        if (!e && ((in.mask & R_OK && !(a.right & VFS_READ)) || (in.mask & W_OK && (f->o.read_only || !(a.right & (VFS_WRITE | VFS_APPEND)))) || (in.mask & X_OK && !(a.right & VFS_EXECUTE)))) e = EACCES;
        vmf_answer(f, h.unique, e, NULL, 0);
        return;
    }
    case FUSE_SETXATTR: {
        struct { uint32_t size, flags; } in;                          /* the short form: we did not ask for the long one */
        if (len < sizeof in) goto bad;
        memcpy(&in, p, sizeof in); p += sizeof in;
        NAME(s);
        if (in.size > (size_t)(end - p)) goto bad;
        if (strncmp(s, "user.", 5)) { vmf_answer(f, h.unique, EOPNOTSUPP, NULL, 0); return; }      /* the others change what the system allows */
        rc = vmt_attr_set(f->m, h.nodeid, s, p, in.size, in.flags & 1 ? 1 : in.flags & 2 ? 2 : 0, err, sizeof err);
        vmf_answer(f, h.unique, rc == VU_E_LIMIT ? E2BIG : vmf_errno(rc), NULL, 0);
        return;
    }
    case FUSE_REMOVEXATTR: NAME(s); if (strncmp(s, "user.", 5)) vmf_answer(f, h.unique, EOPNOTSUPP, NULL, 0); else EMPTY(vmt_attr_set(f->m, h.nodeid, s, NULL, 0, 0, err, sizeof err)); return;
    case FUSE_GETXATTR: case FUSE_LISTXATTR: {
        uint64_t have = 0;
        struct fuse_getxattr_out o;
        TAKE(struct fuse_getxattr_in, in);
        const uint64_t cap = in.size < VMF_WRITE ? in.size : VMF_WRITE;
        if (h.opcode == FUSE_GETXATTR) {
            NAME(s);
            rc = strncmp(s, "user.", 5) ? VMT_E_NOATTR : vmt_attr_get(f->m, h.nodeid, s, out, cap, &have, err, sizeof err);
        } else { VmfNames l = {out, 0, cap}; rc = vmt_attr_list(f->m, h.nodeid, vmf_names, &l, err, sizeof err); have = l.n; }
        memset(&o, 0, sizeof o); o.size = (uint32_t)have;
        if (rc) EMPTY(rc);
        else if (!in.size) vmf_answer(f, h.unique, h.opcode == FUSE_LISTXATTR && have > VMF_XATTR ? E2BIG : 0, &o, sizeof o);
        else vmf_answer(f, h.unique, have > cap ? ERANGE : 0, out, (size_t)have);
        return;
    }
    case FUSE_FALLOCATE: {
        TAKE(struct fuse_fallocate_in, in);
        if (in.mode == 3) { EMPTY(vmt_hole(f->m, vmf_handle(in.fh), in.offset, in.length, err, sizeof err)); return; }      /* KEEP_SIZE | PUNCH_HOLE */
        if (in.mode & ~1u) { vmf_answer(f, h.unique, EOPNOTSUPP, NULL, 0); return; }
        rc = vmt_attr(f->m, h.nodeid, &a, err, sizeof err);           /* room cannot be kept free, because it is not known how well the bytes will pack: only the size changes */
        if (!rc && in.length > VFS_SIZE_MOST - (in.offset < VFS_SIZE_MOST ? in.offset : VFS_SIZE_MOST)) rc = VU_E_LIMIT;
        if (!rc && !in.mode && in.offset + in.length > a.size) rc = vmt_cut(f->m, h.nodeid, vmf_handle(in.fh), in.offset + in.length, err, sizeof err);
        EMPTY(rc);
        return;
    }
    default: vmf_answer(f, h.unique, ENOSYS, NULL, 0); return;        /* the kernel does it itself, or tells the program. Locks: it does them itself */
    }
bad:
    vmf_answer(f, h.unique, EIO, NULL, 0);
#undef TAKE
#undef NAME
#undef EMPTY
}
static void *vmf_loop(void *who) {
    Vmf *f = (Vmf *)who;
    uint8_t *b = (uint8_t *)box_xmalloc(VMF_BUFFER), *out = (uint8_t *)box_xmalloc(VMF_BUFFER);
    while (!vmf_over(f) && !v9_told(f->stop)) {
        struct pollfd w = {f->fd, POLLIN, 0};
        const int r = poll(&w, 1, 250);
        if (r < 0 && errno != EINTR) break;
        if (r <= 0) continue;
        const ssize_t n = read(f->fd, b, VMF_BUFFER);                 /* not blocking: another thread may have taken it */
        if (n > 0) { vmf_do(f, b, (size_t)n, out); continue; }
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == ENOENT)) continue;
        vmf_end(f);                                                   /* ENODEV: unmounted */
    }
    free(b); free(out);
    return NULL;
}
static void *vmf_ticks(void *who) {
    Vmf *f = (Vmf *)who;
    for (uint32_t k = 1; !vmf_over(f); k++) { poll(NULL, 0, 250); if (k % 2 == 0) vmt_autosave(f->m); }
    return NULL;
}

/* ================================================================ mounting */

extern char **environ;
static const char *vmf_helper(void) {                                 /* never looked for in PATH */
    static const char *const at[] = {"/usr/bin/fusermount3", "/bin/fusermount3", "/usr/sbin/fusermount3", "/usr/local/bin/fusermount3", "/run/wrappers/bin/fusermount3"};
    for (size_t k = 0; k < sizeof at / sizeof *at; k++) if (!access(at[k], X_OK)) return at[k];
    return NULL;
}
static int vmf_run(const char *const *argv, int fd, char *err, size_t errlen) {      /* fd >= 0: it is number 3 there, and named in _FUSE_COMMFD */
    posix_spawn_file_actions_t a;
    pid_t pid;
    int st = 0, n = 0, k = 0;
    if (!argv[0]) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the program fusermount3 is not there. It is in the package fuse3 of the system");
    while (environ[n]) n++;
    char **env = (char **)box_xcalloc(((size_t)n + 2) * sizeof *env), own[] = "_FUSE_COMMFD=3";
    for (int i = 0; i < n; i++) if (strncmp(environ[i], "_FUSE_COMMFD=", 13)) env[k++] = environ[i];
    if (fd >= 0) env[k++] = own;
    posix_spawn_file_actions_init(&a);
    if (fd >= 0) posix_spawn_file_actions_adddup2(&a, fd, 3);
    int e = posix_spawn(&pid, argv[0], &a, NULL, (char *const *)(uintptr_t)argv, env);
    posix_spawn_file_actions_destroy(&a);
    free(env);
    if (e) return vu_fail(err, errlen, VU_E_OTHER, "%s: %s", argv[0], sys_strerror(e));
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return vu_fail(err, errlen, VU_E_OTHER, "%s: %s", argv[0], sys_strerror(errno));
    return WIFEXITED(st) && !WEXITSTATUS(st) ? VU_OK : vu_fail(err, errlen, VU_E_OTHER, "%s has refused; what it says stands above", argv[0]);
}
static int vmf_mount(const char *folder, const char *options, int *out, char *err, size_t errlen) {
    int s[2];
    const char *argv[] = {vmf_helper(), "-o", options, "--", folder, NULL};
    { const int no = argv[0] ? vcol_may_start("mount", argv[0], err, errlen) : VU_OK; if (no) return no; }      /* unmounting is always allowed */
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s)) return vu_fail(err, errlen, VU_E_OTHER, "socketpair: %s", sys_strerror(errno));
    int rc = vmf_run(argv, s[0], err, errlen);
    close(s[0]);
    *out = -1;
    if (!rc) {
        char c, room[CMSG_SPACE(sizeof(int))];
        struct iovec v = {&c, 1};
        struct msghdr h;
        ssize_t r;
        memset(&h, 0, sizeof h); memset(room, 0, sizeof room);
        h.msg_iov = &v; h.msg_iovlen = 1; h.msg_control = room; h.msg_controllen = sizeof room;
        do r = recvmsg(s[1], &h, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
        const struct cmsghdr *m = r > 0 ? CMSG_FIRSTHDR(&h) : NULL;
        if (m && m->cmsg_level == SOL_SOCKET && m->cmsg_type == SCM_RIGHTS && m->cmsg_len == CMSG_LEN(sizeof(int))) memcpy(out, CMSG_DATA(m), sizeof(int));
        if (*out < 0) rc = vu_fail(err, errlen, VU_E_OTHER, "fusermount3 did not hand over the device");
    }
    close(s[1]);
    return rc;
}
/* /proc/self/mountinfo: .. .. .. root PLACE options .. - TYPE SOURCE ..; blanks and the like are \040 */
static void vmf_plain(char *s) {
    char *w = s;
    for (; *s; s++) {
        if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] >= '0' && s[2] <= '7' && s[3] >= '0' && s[3] <= '7') { *w++ = (char)((s[1] - '0') << 6 | (s[2] - '0') << 3 | (s[3] - '0')); s += 3; }
        else *w++ = *s;
    }
    *w = 0;
}
int vfs_mounts(int (*each)(void *who, const char *file, const char *folder, int read_only), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!each) return FST_ARG("invalid argument");
    FILE *f = fopen("/proc/self/mountinfo", "re");
    char *line = NULL;
    size_t cap = 0;
    if (!f) return vu_fail(err, errlen, sys_classify(errno), "/proc/self/mountinfo: %s", sys_strerror(errno));
    while (getline(&line, &cap, f) > 0) {
        char *w[10] = {0}, *save = NULL, *mid = strstr(line, " - ");
        int k = 0;
        if (!mid) continue;
        *mid = 0; mid += 3;
        for (char *x = strtok_r(line, " \n", &save); x && k < 6; x = strtok_r(NULL, " \n", &save)) w[k++] = x;
        char *type = strtok_r(mid, " \n", &save), *source = type ? strtok_r(NULL, " \n", &save) : NULL;
        if (k < 6 || !source || strcmp(type, "fuse.vcol")) continue;
        vmf_plain(w[4]); vmf_plain(source);
        if (each(who, source, w[4], !strncmp(w[5], "ro", 2) && (w[5][2] == ',' || !w[5][2]))) break;
    }
    free(line);
    fclose(f);
    return VU_OK;
}
typedef struct { const char *folder; int found; } VmfAt;
static int vmf_at(void *who, const char *file, const char *folder, int read_only) { VmfAt *a = (VmfAt *)who; (void)file; (void)read_only; a->found |= !strcmp(folder, a->folder); return 0; }
static int vmf_umount(const char *folder, int lazy, char *err, size_t errlen) {
    const char *argv[] = {vmf_helper(), "-u", "-q", lazy ? "-z" : "--", lazy ? "--" : folder, lazy ? folder : NULL, NULL};
    return vmf_run(argv, -1, err, errlen);
}
static char *vmf_real(const char *folder) {                           /* free(). A mount whose program has died cannot be asked for its own path: then that of the folder above */
    char *r = realpath(folder, NULL);
    if (r || (errno != ENOTCONN && errno != EACCES)) return r;
    char *p = (char *)fst_dup(folder, strlen(folder));
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *s = strrchr(p, '/');
    const char *last = s ? s + 1 : p;
    if (s) *s = 0;
    char *up = realpath(s ? (*p ? p : "/") : ".", NULL);
    if (up) { const size_t z = strlen(up) + strlen(last) + 2; r = (char *)box_xmalloc(z); snprintf(r, z, "%s/%s", strcmp(up, "/") ? up : "", last); }
    free(up); free(p);
    return r;
}
int vfs_unmount(const char *folder, char *err, size_t errlen) {
    VU_ERR;
    if (!folder) return FST_ARG("invalid argument");
    char *r = vmf_real(folder);
    VmfAt a = {r, 0};
    if (!r) return vu_fail(err, errlen, sys_classify(errno), "%s: %s", folder, sys_strerror(errno));
    int rc = vfs_mounts(vmf_at, &a, err, errlen);
    if (!rc && !a.found) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s is no mount of Vcol", r);
    if (!rc && vmf_umount(r, 0, err, errlen)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: a program still uses it, or it belongs to another user", r);
    free(r);
    return rc;
}
static void vmf_option(WJBuf *b, const char *s) { for (; *s; s++) { if (*s == ',' || *s == '\\') wjb_put(b, "\\", 1); wjb_put(b, s, 1); } }
int vfs_mount(const char *file, const char *folder, const VmtOpt *o, const volatile int *stop, void (*ready)(void *who), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !folder) return FST_ARG("invalid argument");
    Vmf f;
    VmfAt old;
    WJBuf opt = {0};
    pthread_t t[64], tick;
    uint32_t nt = 0;
    int ticks = 0, mounted = 0;
    memset(&f, 0, sizeof f);
    f.fd = -1; f.stop = stop; f.uid = (uint32_t)getuid(); f.gid = (uint32_t)getgid();
    if (o) f.o = *o;
    char *real = realpath(file, NULL), *at = vmf_real(folder);
    int rc = !real ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", file, sys_strerror(errno)) : !at ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", folder, sys_strerror(errno)) : VU_OK;
    if (rc) goto out;
    old = (VmfAt){at, 0};
    if ((rc = vfs_mounts(vmf_at, &old, err, errlen))) goto out;
    if (old.found) {                                                  /* one whose program has died is cleared away; a living one is not */
        struct stat s;
        if (!stat(at, &s) || errno != ENOTCONN) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s: something of Vcol is mounted there already", at); goto out; }
        if ((rc = vmf_umount(at, 1, err, errlen))) goto out;
    }
    const size_t n = strlen(at);
    if (!strncmp(real, at, n) && (real[n] == '/' || !strcmp(at, "/"))) { rc = FST_ARG("%s lies in the folder that would be covered by it", real); goto out; }      /* it would wait for itself */
    char **names = NULL;
    const int64_t have = sys_names(at, &names);
    for (int64_t k = 0; k < have; k++) free(names[k]);
    free(names);
    if (have) { rc = have < 0 ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", at, sys_strerror(errno)) : FST_ARG("%s is not empty: what is in it could not be reached", at); goto out; }
    if ((rc = vmt_open(real, &f.o, &f.m, err, errlen))) goto out;
    f.file = real;
    wjb_put(&opt, f.o.read_only ? "ro" : "rw", 2);
    wjb_put(&opt, ",nosuid,nodev,subtype=vcol,fsname=", 34);
    vmf_option(&opt, real);
    if (f.o.no_exec) wjb_put(&opt, ",noexec", 7);
    if (f.o.allow_other) wjb_put(&opt, ",allow_other", 12);
    wjb_put(&opt, "", 1);
    if ((rc = vmf_mount(at, (const char *)opt.p, &f.fd, err, errlen))) goto out;
    mounted = 1;
    const int fl = fcntl(f.fd, F_GETFL);
    if (fl < 0 || fcntl(f.fd, F_SETFL, fl | O_NONBLOCK)) { rc = vu_fail(err, errlen, VU_E_OTHER, "/dev/fuse: %s", sys_strerror(errno)); goto out; }
    const uint32_t want = f.o.threads ? (f.o.threads < 64 ? f.o.threads : 64) : 4;
    ticks = !f.o.read_only && !pthread_create(&tick, NULL, vmf_ticks, &f);
    while (nt + 1 < want && !pthread_create(&t[nt], NULL, vmf_loop, &f)) nt++;
    if (ready) ready(who);
    vmf_loop(&f);                                                     /* this thread, too */
    vmt_tick(f.m, 0);
    if (!vmf_over(&f)) {                                                     /* *stop: we end it. First nobody new, then the last requests of those who are in */
        char e[300];
        if (vmf_umount(at, 0, e, sizeof e)) vmf_umount(at, 1, e, sizeof e);      /* somebody is still in there: the folder is free at once, their next call gets an error */
        mounted = 0;
    }
    vmf_end(&f);
out:
    for (uint32_t k = 0; k < nt; k++) pthread_join(t[k], NULL);
    if (ticks) pthread_join(tick, NULL);
    if (rc && mounted) { char e[300]; vmf_umount(at, 1, e, sizeof e); }
    if (f.fd >= 0) close(f.fd);
    if (f.m) { char e[300] = ""; const int r = vmt_close(f.m, e, sizeof e); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e); }
    free(real); free(at); free(opt.p);
    return rc;
}
#endif
