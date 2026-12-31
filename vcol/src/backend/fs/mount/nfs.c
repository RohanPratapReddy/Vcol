/* nfs.c: a mounted file system on macOS, as an NFS server (version 3, RFC 1813, with its MOUNT protocol) that only this computer reaches. macOS has the other side built in: so there is nothing to
 * install, no part of the system to change, and no administrator is needed for a folder of one's own. Part of vcol.c. The server is also there on Linux, for the tests; there fuse.c is what mounts.
 * WHO GETS IN. It listens on 127.0.0.1 only, but every program of this computer can reach that. So whoever asks needs the secret of this mount: 24 random bytes in every file handle. The path that is
 *   mounted has a secret of its own, which "ps" and "mount" show. It is exchanged for a handle only while mount_nfs runs, and only on one connection: is somebody faster, the mount fails and says so.
 *   Then only the system itself has a handle. What it asks for users other than ours is refused, unless allow_other is set. Who is root can read all of this, as always.
 * WHAT IS DIFFERENT FROM fuse.c.
 *   - NFS has no "open" and no "close": a file is opened here when it is read or written, and closed when nothing was asked for a while. fsync and close are there as COMMIT: when it was answered, the
 *     bytes are on the disk.
 *   - No extended attributes: macOS puts them into files of its own, "._name".
 *   - Locks hold on this computer only (locallocks), and not against vcol fs.
 * Everything that comes in is checked for its length before it is used. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_nfs_part_of_vcol_c;
#elif !defined(_WIN32)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/statvfs.h>

#define VMN_BYTES (128u << 10)                                        /* of one READ or WRITE */
#define VMN_BUFFER (VMN_BYTES + 4096u)
#define VMN_CONNS 8u
#define VMN_FILES 256u                                                /* open at once */
#define VMN_IDLE 3000u                                                /* ms after which a file is closed that nobody asks for */
#define VMN_IDLE_LONG 60000u                                          /* the same for a folder, and for a file that could not be opened a second time */
#define VMN_FORGET 3600000u                                           /* ms after which a number may be forgotten that nobody asked for */
#define VMN_SECRET 24u
#define VMN_HANDLE (VMN_SECRET + 8u)

enum { VMN_OK = 0, VMN_PERM = 1, VMN_NOENT = 2, VMN_IO = 5, VMN_ACCES = 13, VMN_EXIST = 17, VMN_NOTDIR = 20, VMN_ISDIR = 21, VMN_INVAL = 22, VMN_FBIG = 27, VMN_NOSPC = 28, VMN_ROFS = 30,
       VMN_NOTEMPTY = 66, VMN_STALE = 70, VMN_BADHANDLE = 10001, VMN_NOT_SYNC = 10002, VMN_NOTSUPP = 10004, VMN_TOOSMALL = 10005, VMN_BADTYPE = 10007, VMN_LATER = 10008 };

typedef struct { uint64_t no; VmtHandle *h; int how, first; uint32_t refs; uint64_t used; } VmnFile;      /* how 0: a folder. first: opened with the rights of who made it. h NULL: a free place */
typedef struct VmnConn { struct Vmn *s; int fd, fits; pthread_mutex_t in, out; uint32_t threads; int gone; uint64_t began; } VmnConn;      /* fits: it has shown the secret. threads: with s->mu */
struct Vmn {
    Vmt *m; VmtOpt o; char *file; uint32_t uid, gid;
    int fd; volatile int end, open; VmnConn *first;                   /* open: the path can still be exchanged. first: the connection that has done so */
    uint8_t secret[VMN_SECRET], verf[8]; char path[1024];
    pthread_mutex_t mu; pthread_cond_t none; VmnConn *conn[VMN_CONNS]; uint32_t nthread;
    pthread_t listen, tick; int nstart;
    VmnFile f[VMN_FILES]; uint32_t serial;
    uint64_t *no; uint64_t nno, cno, most;                            /* numbers that were given out: pairs of a number and when it was asked for last. Each is held once in the core */
    struct { uint64_t in, no; uint8_t verf[8]; } made[64]; uint32_t nmade;      /* files made with "exclusive": the same call may come twice */
};

/* ---- bytes in and out: numbers of 4 bytes, the highest first; texts with their length, up to a multiple of 4 */
typedef struct { const uint8_t *p, *end; int bad; } VmnIn;
typedef struct { uint8_t *p; uint32_t n, cap; int bad; } VmnOut;
static uint32_t vmn_u32(VmnIn *i) { if (i->end - i->p < 4) { i->bad = 1; return 0; } const uint8_t *p = i->p; i->p += 4; return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t vmn_u64(VmnIn *i) { const uint64_t h = vmn_u32(i); return h << 32 | vmn_u32(i); }
static const uint8_t *vmn_bytes(VmnIn *i, uint32_t n) {               /* n of them. NULL: there are fewer */
    const uint64_t all = ((uint64_t)n + 3) & ~3ull;
    const uint8_t *p = i->p;
    if (i->bad || (uint64_t)(i->end - i->p) < all) { i->bad = 1; return NULL; }
    i->p += all;
    return p;
}
static const uint8_t *vmn_some(VmnIn *i, uint32_t most, uint32_t *n) { *n = vmn_u32(i); if (*n > most) i->bad = 1; return i->bad ? NULL : vmn_bytes(i, *n); }
static char *vmn_text(VmnIn *i, uint32_t most) {                      /* free(). NULL: too long, or with a 0 in it */
    uint32_t n;
    const uint8_t *p = vmn_some(i, most, &n);
    if (!p || memchr(p, 0, n)) { i->bad = 1; return NULL; }
    return (char *)fst_dup(p, n);
}
static uint8_t *vmn_room(VmnOut *o, uint32_t n) { if (o->bad || n > o->cap - o->n) { o->bad = 1; return NULL; } o->n += n; return o->p + o->n - n; }
static void vmn_set(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void vmn_w32(VmnOut *o, uint32_t v) { uint8_t *p = vmn_room(o, 4); if (p) vmn_set(p, v); }
static void vmn_w64(VmnOut *o, uint64_t v) { vmn_w32(o, (uint32_t)(v >> 32)); vmn_w32(o, (uint32_t)v); }
static void vmn_raw(VmnOut *o, const void *p, uint32_t n) { uint8_t *q = vmn_room(o, (n + 3) & ~3u); if (q) { if (n) memcpy(q, p, n); memset(q + n, 0, ((n + 3) & ~3u) - n); } }
static void vmn_wsome(VmnOut *o, const void *p, uint32_t n) { vmn_w32(o, n); vmn_raw(o, p, n); }

static uint32_t vmn_code(int rc) {
    switch (rc) {
    case VU_OK: return VMN_OK;
    case VU_E_ARG: return VMN_INVAL;
    case VU_E_NOTFOUND: return VMN_NOENT;
    case VU_E_EXISTS: return VMN_EXIST;
    case VU_E_PERM: return VMN_ACCES;
    case VU_E_BUSY: return VMN_LATER;                                 /* the system asks again by itself */
    case VU_E_FULL: return VMN_NOSPC;
    case VU_E_LIMIT: return VMN_FBIG;
    case VU_E_UNSUPPORTED: return VMN_PERM;
    case VMT_E_NOTEMPTY: return VMN_NOTEMPTY;
    case VMT_E_NOTFOLDER: return VMN_NOTDIR;
    case VMT_E_FOLDER: return VMN_ISDIR;
    default: return VMN_IO;
    }
}
static uint32_t vmn_held(int rc) { return rc == VU_E_NOTFOUND ? VMN_STALE : vmn_code(rc); }      /* for a call that has a handle and no name */

/* ================================================================ numbers and open files */

static uint64_t *vmn_no_at(Vmn *s, uint64_t no) { uint64_t at = mix64(no) & (s->cno - 1); while (s->no[2 * at] && s->no[2 * at] != no) at = (at + 1) & (s->cno - 1); return &s->no[2 * at]; }      /* with mu */
/* the core has just given a number out. NFS never says that it needs one no longer: so each is held once, and one that nobody asked for within an hour goes when there are very many */
static void vmn_given(Vmn *s, uint64_t no) {
    const uint64_t now = sys_mono_ms();
    if (no == 1) { vmt_forget(s->m, 1, 1); return; }
    pthread_mutex_lock(&s->mu);
    if (2 * (s->nno + 1) > s->cno) {
        const int sweep = s->nno > s->most;
        const uint64_t was = s->cno;
        uint64_t *old = s->no, left = 0;
        if (sweep) for (uint64_t k = 0; k < was; k++) left += old[2 * k] && now - old[2 * k + 1] < VMN_FORGET;
        else left = s->nno;
        s->cno = 1024;
        while (s->cno < 4 * (left + 1)) s->cno *= 2;
        s->no = (uint64_t *)box_xcalloc((size_t)s->cno * 16);
        for (uint64_t k = 0; k < was; k++) {
            if (!old[2 * k]) continue;
            if (sweep && now - old[2 * k + 1] >= VMN_FORGET) { vmt_forget(s->m, old[2 * k], 1); continue; }      /* open ones and folders of others stay in the core */
            memcpy(vmn_no_at(s, old[2 * k]), &old[2 * k], 16);
        }
        s->nno = left;
        if (sweep) s->most = 2 * left > 1u << 18 ? 2 * left : 1u << 18;
        free(old);
    }
    uint64_t *x = vmn_no_at(s, no);
    const int again = x[0] == no;
    if (!again) { x[0] = no; s->nno++; }
    x[1] = now;
    pthread_mutex_unlock(&s->mu);
    if (again) vmt_forget(s->m, no, 1);
}
static void vmn_asked(Vmn *s, uint64_t no) { if (no == 1) return; pthread_mutex_lock(&s->mu); if (s->cno) { uint64_t *x = vmn_no_at(s, no); if (x[0]) x[1] = sys_mono_ms(); } pthread_mutex_unlock(&s->mu); }

static void vmn_close_one(Vmn *s, VmtHandle *h, int how) {
    char e[300];
    if (!vmt_end(s->m, h, e, sizeof e) || !how) return;
    pthread_mutex_lock(&s->mu); s->verf[0]++; pthread_mutex_unlock(&s->mu);      /* bytes were lost that nobody has asked about: with another number here the system writes again what it has not seen confirmed */
    vcol_log_emit(VCOL_LVL_ERROR, VCOL_SUB_PORT, __FILE__, __LINE__, __func__, "%s: bytes could not be written: %s", s->file, e);
}
/* no 0: all that nobody has asked for lately; else the files with this number, unless they are in use right now. all: really all */
static void vmn_shut(Vmn *s, uint64_t no, int all) {
    const uint64_t now = sys_mono_ms();
    for (uint32_t k = 0; k < VMN_FILES; k++) {
        VmtHandle *h = NULL;
        VmnFile *f = &s->f[k];
        int how = 0;
        pthread_mutex_lock(&s->mu);
        if (f->h && !f->refs && (all || (no ? f->no == no && f->how : now - f->used >= (f->how && !f->first ? VMN_IDLE : VMN_IDLE_LONG)))) { h = f->h; how = f->how; f->h = NULL; }
        pthread_mutex_unlock(&s->mu);
        if (h) vmn_close_one(s, h, how);
    }
}
static void vmn_give(Vmn *s, VmnFile *f) { pthread_mutex_lock(&s->mu); f->refs--; f->used = sys_mono_ms(); pthread_mutex_unlock(&s->mu); }
static VmnFile *vmn_keep(Vmn *s, uint64_t no, VmtHandle *h, int how, int first) {      /* a place for it. NULL: there is none */
    for (int again = 0; again < 2; again++) {
        VmnFile *old = NULL;
        VmtHandle *was = NULL;
        int was_how = 0;
        pthread_mutex_lock(&s->mu);
        for (uint32_t k = 0; k < VMN_FILES; k++) {
            VmnFile *f = &s->f[k];
            if (!f->h) { *f = (VmnFile){no, h, how, first, 1, sys_mono_ms()}; pthread_mutex_unlock(&s->mu); return f; }
            if (!f->refs && (!old || f->used < old->used)) old = f;
        }
        if (old) { was = old->h; was_how = old->how; old->h = NULL; }
        pthread_mutex_unlock(&s->mu);
        if (!was) return NULL;
        vmn_close_one(s, was, was_how);
    }
    return NULL;
}
/* the open file, or it is opened now. how: VMT_READ or VMT_WRITE. Then vmn_give */
static int vmn_file(Vmn *s, uint64_t no, int how, VmnFile **out, char *err, size_t errlen) {
    VmtHandle *h;
    pthread_mutex_lock(&s->mu);
    for (uint32_t k = 0; k < VMN_FILES; k++) {
        VmnFile *f = &s->f[k];
        if (f->h && f->no == no && f->how & how) { f->refs++; pthread_mutex_unlock(&s->mu); *out = f; return VU_OK; }
    }
    pthread_mutex_unlock(&s->mu);
    int got = how, rc = vmt_begin(s->m, no, how, &h, err, errlen);
    if (rc == VU_E_PERM && how == VMT_WRITE) { got = VMT_APPEND | VMT_WRITE; rc = vmt_begin(s->m, no, VMT_APPEND, &h, err, errlen); }      /* perhaps behind its end only: the core looks at every write */
    if (rc) return rc;
    if (!(*out = vmn_keep(s, no, h, got, 0))) { char e[8]; vmt_end(s->m, h, e, sizeof e); return vu_fail(err, errlen, VU_E_BUSY, "too many files are open"); }
    return VU_OK;
}

/* ================================================================ pieces of answers */

static void vmn_when(VmnOut *o, int64_t ns) {
    int64_t s = ns / 1000000000, r = ns % 1000000000;
    if (r < 0) { r += 1000000000; s--; }
    if (s < 0) s = r = 0;                                             /* the protocol knows no time before 1970 */
    if (s > UINT32_MAX) s = UINT32_MAX;
    vmn_w32(o, (uint32_t)s); vmn_w32(o, (uint32_t)r);
}
static void vmn_attr(const Vmn *s, VmnOut *o, const VmtAttr *a) {
    vmn_w32(o, a->kind == VFS_FOLDER ? 2 : a->kind == VFS_LINK ? 5 : 1);
    vmn_w32(o, a->mode); vmn_w32(o, a->kind == VFS_FOLDER ? 2 : a->names > UINT32_MAX ? UINT32_MAX : (uint32_t)a->names);
    vmn_w32(o, a->mine ? s->uid : (uint32_t)-2); vmn_w32(o, a->mine ? s->gid : (uint32_t)-2);
    vmn_w64(o, a->size); vmn_w64(o, a->size); vmn_w64(o, 0); vmn_w64(o, 1); vmn_w64(o, a->no);
    vmn_when(o, a->mtime); vmn_when(o, a->mtime); vmn_when(o, a->mtime);
}
static void vmn_post(Vmn *s, VmnOut *o, uint64_t no) {                /* what the entry is now, or that it is not known */
    VmtAttr a;
    char e[300];
    const int ok = no && !vmt_attr(s->m, no, &a, e, sizeof e);
    vmn_w32(o, (uint32_t)ok);
    if (ok) vmn_attr(s, o, &a);
}
static void vmn_wcc(Vmn *s, VmnOut *o, uint64_t no) { vmn_w32(o, 0); vmn_post(s, o, no); }      /* what it was before is not said: then the system asks for it again */
static void vmn_whandle(const Vmn *s, VmnOut *o, uint64_t no) {
    uint8_t h[VMN_HANDLE];
    memcpy(h, s->secret, VMN_SECRET);
    vmn_set(h + VMN_SECRET, (uint32_t)(no >> 32)); vmn_set(h + VMN_SECRET + 4, (uint32_t)no);
    vmn_wsome(o, h, sizeof h);
}
static uint64_t vmn_handle(Vmn *s, VmnIn *i, uint32_t *code) {        /* the number in it. 0: *code */
    uint32_t n;
    const uint8_t *p = vmn_some(i, 64, &n);
    if (!p) return 0;
    if (n != VMN_HANDLE || CRYPTO_memcmp(p, s->secret, VMN_SECRET)) { if (!*code) *code = VMN_BADHANDLE; return 0; }
    VmnIn x = {p + VMN_SECRET, p + n, 0};
    const uint64_t no = vmn_u64(&x);
    if (!no && !*code) *code = VMN_BADHANDLE;
    vmn_asked(s, no);
    return no;
}
typedef struct { int mode, uid, gid, size, mtime; uint32_t vmode, vuid, vgid; uint64_t vsize; int64_t vmtime; } VmnSet;      /* the first five: it is to be set */
static void vmn_sets(VmnIn *i, VmnSet *x) {
    memset(x, 0, sizeof *x);
    if ((x->mode = vmn_u32(i) != 0)) x->vmode = vmn_u32(i) & 07777;
    if ((x->uid = vmn_u32(i) != 0)) x->vuid = vmn_u32(i);
    if ((x->gid = vmn_u32(i) != 0)) x->vgid = vmn_u32(i);
    if ((x->size = vmn_u32(i) != 0)) x->vsize = vmn_u64(i);
    if (vmn_u32(i) == 2) vmn_u64(i);                                  /* when it was read last is not kept */
    const uint32_t t = vmn_u32(i);
    x->mtime = t == 1 || t == 2;
    if (t == 1) x->vmtime = fst_now_ns();
    if (t == 2) { const uint32_t s = vmn_u32(i), ns = vmn_u32(i); x->vmtime = (int64_t)s * 1000000000 + ns % 1000000000; }
}
static uint32_t vmn_change(Vmn *s, uint64_t no, const VmnSet *x, char *err, size_t errlen) {
    VmtAttr a;
    int rc = vmt_attr(s->m, no, &a, err, errlen);
    if (rc) return vmn_held(rc);
    if ((x->uid && x->vuid != (a.mine ? s->uid : (uint32_t)-2)) || (x->gid && x->vgid != (a.mine ? s->gid : (uint32_t)-2))) return VMN_PERM;      /* owners here are users of the file system: vcol fs chown */
    if (x->size) {
        VmnFile *f = NULL;
        char e[300];
        if (vmn_file(s, no, VMT_WRITE, &f, e, sizeof e)) f = NULL;    /* then the core says why not */
        rc = vmt_cut(s->m, no, f ? f->h : NULL, x->vsize, err, errlen);
        if (f) vmn_give(s, f);
    }
    if (!rc && x->mode) rc = vmt_mode(s->m, no, x->vmode, err, errlen);
    if (!rc && x->mtime) rc = vmt_time(s->m, no, x->vmtime, err, errlen);
    return vmn_held(rc);
}
static int vmn_name_ok(const char *n) { return n && *n && strcmp(n, ".") && strcmp(n, "..") && !strchr(n, '/'); }

/* ================================================================ the calls */

static void vmn_new(Vmn *s, VmnOut *o, uint64_t in, uint32_t code, const VmtAttr *a) {      /* the answer to all calls that make something */
    vmn_w32(o, code);
    if (!code) { vmn_w32(o, 1); vmn_whandle(s, o, a->no); vmn_w32(o, 1); vmn_attr(s, o, a); }
    vmn_wcc(s, o, in);
}
static void vmn_do_make(Vmn *s, uint32_t proc, VmnIn *i, VmnOut *o, char *err, size_t errlen) {      /* CREATE, MKDIR, SYMLINK */
    uint32_t code = 0, how = 0;
    const uint64_t in = vmn_handle(s, i, &code);
    char *name = vmn_text(i, VFS_NAME_MOST), *target = NULL;
    const uint8_t *verf = NULL;
    VmnSet x;
    VmtAttr a;
    memset(&x, 0, sizeof x);
    if (proc == 8 && (how = vmn_u32(i)) == 2) verf = vmn_bytes(i, 8); else vmn_sets(i, &x);
    if (proc == 10) target = vmn_text(i, VFS_TARGET_MOST);
    if (how > 2) i->bad = 1;
    if (i->bad) goto out;
    if (!code && !vmn_name_ok(name)) code = VMN_INVAL;
    if (!code) {
        const int kind = proc == 8 ? VFS_FILE : proc == 9 ? VFS_FOLDER : VFS_LINK;
        const uint32_t mode = x.mode ? x.vmode : kind == VFS_FOLDER ? 0755 : 0644;
        int rc = vmt_make(s->m, in, name, kind, mode, target, &a, err, errlen), there = 0;
        if (rc == VU_E_EXISTS && kind == VFS_FILE && how != 1 && !vmt_lookup(s->m, in, name, &a, err, errlen)) {
            there = how == 0 && a.kind == VFS_FILE;
            pthread_mutex_lock(&s->mu);
            for (uint32_t k = 0; k < 64 && how == 2; k++) there |= s->made[k].no == a.no && s->made[k].in == in && !memcmp(s->made[k].verf, verf, 8);      /* the same call once more */
            pthread_mutex_unlock(&s->mu);
            if (there) rc = VU_OK; else vmt_forget(s->m, a.no, 1);
        }
        code = vmn_code(rc);
        if (!code) {
            vmn_given(s, a.no);
            if (kind == VFS_FILE && !there) {                         /* opened at once: who has made it may write it, even with the letters 0444 */
                VmtHandle *h;
                VmnFile *f;
                if (!vmt_begin(s->m, a.no, VMT_READ | VMT_WRITE, &h, err, errlen)) {
                    if ((f = vmn_keep(s, a.no, h, VMT_READ | VMT_WRITE, 1))) vmn_give(s, f);
                    else { char e[8]; vmt_end(s->m, h, e, sizeof e); }
                }
            }
            if (how == 2 && !there) { pthread_mutex_lock(&s->mu); const uint32_t k = s->nmade++ % 64; s->made[k].in = in; s->made[k].no = a.no; memcpy(s->made[k].verf, verf, 8); pthread_mutex_unlock(&s->mu); }
            x.mode = x.uid = x.gid = 0;
            if (there && !x.size) x.mtime = 0;
            if (x.size && !there && !x.vsize) x.size = 0;
            if (kind == VFS_FILE && (x.size || x.mtime)) code = vmn_change(s, a.no, &x, err, errlen);
            if (!code) code = vmn_held(vmt_attr(s->m, a.no, &a, err, errlen));
        }
    }
    vmn_new(s, o, in, code, &a);
out:
    free(name); free(target);
}
static void vmn_do_remove(Vmn *s, int folder, VmnIn *i, VmnOut *o, char *err, size_t errlen) {
    uint32_t code = 0;
    const uint64_t in = vmn_handle(s, i, &code);
    char *name = vmn_text(i, VFS_NAME_MOST);
    VmtAttr a;
    if (i->bad) { free(name); return; }
    if (!code && !vmn_name_ok(name)) code = VMN_INVAL;
    if (!code && !folder && !vmt_lookup(s->m, in, name, &a, err, errlen)) { vmn_shut(s, a.no, 0); vmt_forget(s->m, a.no, 1); }      /* what we keep open is no reason to hide it */
    if (!code) code = vmn_code(vmt_remove(s->m, in, name, folder, err, errlen));
    vmn_w32(o, code);
    vmn_wcc(s, o, in);
    free(name);
}
static void vmn_do_rename(Vmn *s, VmnIn *i, VmnOut *o, char *err, size_t errlen) {
    uint32_t code = 0;
    const uint64_t in = vmn_handle(s, i, &code);
    char *name = vmn_text(i, VFS_NAME_MOST);
    const uint64_t to = vmn_handle(s, i, &code);
    char *as = vmn_text(i, VFS_NAME_MOST);
    VmtAttr a;
    if (!i->bad) {
        if (!code && (!vmn_name_ok(name) || !vmn_name_ok(as))) code = VMN_INVAL;
        if (!code && !vmt_lookup(s->m, to, as, &a, err, errlen)) { vmn_shut(s, a.no, 0); vmt_forget(s->m, a.no, 1); }
        if (!code) code = vmn_code(vmt_rename(s->m, in, name, to, as, 1, err, errlen));
        vmn_w32(o, code);
        vmn_wcc(s, o, in); vmn_wcc(s, o, to);
    }
    free(name); free(as);
}
/* cookie: the place in the list, 1 behind "."; the verifier names the open list, so that two programs that read one folder do not disturb each other */
static void vmn_do_list(Vmn *s, VmnIn *i, VmnOut *o, char *err, size_t errlen) {
    uint32_t code = 0;
    const uint64_t no = vmn_handle(s, i, &code), from = vmn_u64(i), verf = vmn_u64(i);
    const uint32_t count = vmn_u32(i), most = count < VMN_BYTES ? count : VMN_BYTES;
    VmnFile *f = NULL;
    VmtHandle *h;
    VmtAttr up;
    if (i->bad) return;
    if (!code && from) {
        pthread_mutex_lock(&s->mu);
        for (uint32_t k = 0; k < VMN_FILES && !f; k++) if (s->f[k].h && !s->f[k].how && s->f[k].no == no && (uint64_t)s->f[k].first == verf) { f = &s->f[k]; f->refs++; }      /* first: here the number of the list */
        pthread_mutex_unlock(&s->mu);
    }
    if (!code && !f) {
        code = vmn_held(vmt_begin(s->m, no, 0, &h, err, errlen));
        pthread_mutex_lock(&s->mu); s->serial = s->serial % 0x7ffffffeu + 1; const int serial = (int)s->serial; pthread_mutex_unlock(&s->mu);
        if (!code && !(f = vmn_keep(s, no, h, 0, serial))) { vmt_end(s->m, h, err, errlen); code = VMN_LATER; }
    }
    const uint32_t at = o->n;
    vmn_w32(o, code);
    vmn_post(s, o, no);
    if (code) return;
    vmn_w64(o, (uint64_t)f->first);
    uint32_t n = 0;
    int rc = 1, full = 0;
    for (uint64_t k = from; !o->bad && !full; k++) {
        VmtEntry e = {NULL, no, VFS_FOLDER};
        if (k == 1) { if (!vmt_up(s->m, no, &up, err, errlen)) { e.no = up.no; vmt_forget(s->m, up.no, 1); } }
        else if (k > 1 && (rc = vmt_entry(s->m, f->h, k - 2, &e, err, errlen)) <= 0) break;
        const char *name = k > 1 ? e.name : k ? ".." : ".";
        const uint32_t len = (uint32_t)strlen(name);
        full = o->n - at + 24 + ((len + 3) & ~3u) + 8 > most;         /* 8: the end of the list */
        if (!full) { vmn_w32(o, 1); vmn_w64(o, e.no); vmn_wsome(o, name, len); vmn_w64(o, k + 1); n++; }
        free(e.name);
    }
    vmn_give(s, f);
    if (rc < 0 || (full && !n)) { o->n = at; vmn_w32(o, rc < 0 ? vmn_held(rc) : VMN_TOOSMALL); vmn_post(s, o, no); return; }
    vmn_w32(o, 0); vmn_w32(o, (uint32_t)!full);
}
static void vmn_nfs(Vmn *s, uint32_t proc, VmnIn *i, VmnOut *o, char *err, size_t errlen) {
    uint32_t code = 0;
    VmtAttr a;
    VmnFile *f;
    int rc;
    switch (proc) {
    case 0: return;
    case 8: case 9: case 10: vmn_do_make(s, proc, i, o, err, errlen); return;
    case 12: case 13: vmn_do_remove(s, proc == 13, i, o, err, errlen); return;
    case 14: vmn_do_rename(s, i, o, err, errlen); return;
    case 16: vmn_do_list(s, i, o, err, errlen); return;
    default: break;
    }
    const uint64_t no = vmn_handle(s, i, &code);
    if (i->bad) return;
    switch (proc) {
    case 1:                                                           /* GETATTR */
        if (!code) code = vmn_held(vmt_attr(s->m, no, &a, err, errlen));
        vmn_w32(o, code);
        if (!code) vmn_attr(s, o, &a);
        return;
    case 2: {                                                         /* SETATTR */
        VmnSet x;
        vmn_sets(i, &x);
        const int guard = vmn_u32(i) != 0;
        const uint32_t sec = guard ? vmn_u32(i) : 0, ns = guard ? vmn_u32(i) : 0;
        if (i->bad) return;
        if (!code && guard && !(code = vmn_held(vmt_attr(s->m, no, &a, err, errlen))) && (a.mtime < 0 || a.mtime / 1000000000 != sec || a.mtime % 1000000000 != ns)) code = VMN_NOT_SYNC;
        if (!code) code = vmn_change(s, no, &x, err, errlen);
        vmn_w32(o, code); vmn_wcc(s, o, no);
        return;
    }
    case 3: {                                                         /* LOOKUP */
        char *name = vmn_text(i, VFS_NAME_MOST);
        if (!name) return;
        if (!code) {
            if (!strcmp(name, "..")) code = vmn_held(vmt_up(s->m, no, &a, err, errlen));
            else if (!strcmp(name, ".")) { if (!(code = vmn_held(vmt_attr(s->m, no, &a, err, errlen)))) a.no = 0; }
            else code = !*name || strchr(name, '/') ? VMN_NOENT : vmn_code(vmt_lookup(s->m, no, name, &a, err, errlen));
        }
        free(name);
        vmn_w32(o, code);
        if (!code) {
            if (a.no) vmn_given(s, a.no); else a.no = no;
            vmn_whandle(s, o, a.no); vmn_w32(o, 1); vmn_attr(s, o, &a);
        }
        vmn_post(s, o, no);
        return;
    }
    case 4: {                                                         /* ACCESS: 1 read, 2 look up, 4 change, 8 behind the end, 16 delete in it, 32 execute */
        const uint32_t want = vmn_u32(i);
        uint32_t may = 0;
        if (i->bad) return;
        if (!code && !(code = vmn_held(vmt_attr(s->m, no, &a, err, errlen)))) {
            const int folder = a.kind == VFS_FOLDER, write = !s->o.read_only;
            const uint16_t read = folder ? VFS_READ : a.kind == VFS_LINK ? 0 : VFS_READ | VFS_EXPORT;
            may |= (a.right & read) == read ? 1 : 0;
            may |= a.right & VFS_EXECUTE ? (folder ? 2 : 32) : 0;
            may |= write && a.right & VFS_WRITE ? (folder ? 4 | 8 | 16 : 4 | 8) : 0;
            may |= write && a.right & VFS_APPEND ? 8 : 0;
            if (folder && write && a.right & VFS_DELETE) may |= 16;
        }
        vmn_w32(o, code); vmn_post(s, o, no);
        if (!code) vmn_w32(o, may & want);
        return;
    }
    case 5: {                                                         /* READLINK */
        char *t = NULL;
        if (!code) code = vmn_held(vmt_target(s->m, no, &t, err, errlen));
        vmn_w32(o, code); vmn_post(s, o, no);
        if (!code) vmn_wsome(o, t, (uint32_t)strlen(t));
        free(t);
        return;
    }
    case 6: {                                                         /* READ */
        const uint64_t at = vmn_u64(i);
        uint32_t n = vmn_u32(i);
        uint64_t got = 0;
        if (i->bad) return;
        if (n > VMN_BYTES) n = VMN_BYTES;
        uint8_t *b = (uint8_t *)box_xmalloc((size_t)n + 1);
        if (!code) {
            if (!(rc = vmn_file(s, no, VMT_READ, &f, err, errlen))) { rc = vmt_read(s->m, f->h, at, b, n, &got, err, errlen); vmn_give(s, f); }
            if (!rc) rc = vmt_attr(s->m, no, &a, err, errlen);
            code = vmn_held(rc);
        }
        vmn_w32(o, code);
        if (code) vmn_post(s, o, no);
        else { vmn_w32(o, 1); vmn_attr(s, o, &a); vmn_w32(o, (uint32_t)got); vmn_w32(o, at >= a.size || got >= a.size - at); vmn_wsome(o, b, (uint32_t)got); }
        free(b);
        return;
    }
    case 7: {                                                         /* WRITE */
        const uint64_t at = vmn_u64(i);
        const uint32_t count = vmn_u32(i), stable = vmn_u32(i);
        uint32_t n;
        uint8_t verf[8];
        const uint8_t *p = vmn_some(i, VMN_BYTES, &n);
        if (!p || n != count) { i->bad = 1; return; }
        pthread_mutex_lock(&s->mu); memcpy(verf, s->verf, 8); pthread_mutex_unlock(&s->mu);      /* before the write: is it lost later, the number is another one */
        if (!code) {
            if (!(rc = vmn_file(s, no, VMT_WRITE, &f, err, errlen))) {
                rc = vmt_write(s->m, f->h, at, p, n, err, errlen);
                if (!rc && stable) rc = vmt_sync(s->m, f->h, err, errlen);
                vmn_give(s, f);
            }
            code = vmn_held(rc);
        }
        vmn_w32(o, code); vmn_wcc(s, o, no);
        if (!code) { vmn_w32(o, n); vmn_w32(o, stable ? 2 : 0); vmn_raw(o, verf, 8); }
        return;
    }
    case 11: vmn_w32(o, VMN_BADTYPE); vmn_wcc(s, o, no); i->p = i->end; return;      /* MKNOD: no devices, pipes or sockets */
    case 15: {                                                        /* LINK */
        const uint64_t in = vmn_handle(s, i, &code);
        char *name = vmn_text(i, VFS_NAME_MOST);
        if (!name) return;
        if (!code && !vmn_name_ok(name)) code = VMN_INVAL;
        if (!code && !(code = vmn_code(vmt_name(s->m, no, in, name, &a, err, errlen)))) vmn_given(s, a.no);
        free(name);
        vmn_w32(o, code); vmn_post(s, o, no); vmn_wcc(s, o, in);
        return;
    }
    case 17: vmn_w32(o, VMN_NOTSUPP); vmn_w32(o, 0); i->p = i->end; return;      /* READDIRPLUS: the system then asks as in case 16 */
    case 18: {                                                        /* FSSTAT: the room is that of the disk with the file */
        struct statvfs v;
        if (!code && statvfs(s->file, &v)) code = VMN_IO;
        vmn_w32(o, code); vmn_post(s, o, no);
        if (code) return;
        const uint64_t z = v.f_frsize ? v.f_frsize : v.f_bsize;
        vmn_w64(o, (uint64_t)v.f_blocks * z); vmn_w64(o, (uint64_t)v.f_bfree * z); vmn_w64(o, (uint64_t)v.f_bavail * z);
        vmn_w64(o, v.f_files); vmn_w64(o, v.f_ffree); vmn_w64(o, v.f_favail); vmn_w32(o, 0);
        return;
    }
    case 19:                                                          /* FSINFO */
        vmn_w32(o, code); vmn_post(s, o, no);
        if (code) return;
        vmn_w32(o, VMN_BYTES); vmn_w32(o, VMN_BYTES); vmn_w32(o, 4096); vmn_w32(o, VMN_BYTES); vmn_w32(o, VMN_BYTES); vmn_w32(o, 4096); vmn_w32(o, 64u << 10);
        vmn_w64(o, VFS_SIZE_MOST); vmn_w32(o, 0); vmn_w32(o, 1); vmn_w32(o, 1 | 2 | 8 | 16);      /* hard links, links, the same everywhere, times can be set */
        return;
    case 20:                                                          /* PATHCONF */
        vmn_w32(o, code); vmn_post(s, o, no);
        if (code) return;
        vmn_w32(o, VFS_NAMES_MOST); vmn_w32(o, 255); vmn_w32(o, 1); vmn_w32(o, 1); vmn_w32(o, 0); vmn_w32(o, 1);      /* no cut names; only the administrator gives away; "A" is not "a"; both stay as written */
        return;
    case 21: {                                                        /* COMMIT */
        uint8_t verf[8];
        vmn_u64(i); vmn_u32(i);
        if (i->bad) return;
        if (!code) {
            VmnFile *w = NULL;
            pthread_mutex_lock(&s->mu);
            for (uint32_t k = 0; k < VMN_FILES && !w; k++) if (s->f[k].h && s->f[k].no == no && s->f[k].how & VMT_WRITE) { w = &s->f[k]; w->refs++; }
            pthread_mutex_unlock(&s->mu);
            if (w) { code = vmn_held(vmt_sync(s->m, w->h, err, errlen)); vmn_give(s, w); }      /* not open: it was written when it was closed. Did that fail, verf is another one */
        }
        pthread_mutex_lock(&s->mu); memcpy(verf, s->verf, 8); pthread_mutex_unlock(&s->mu);
        vmn_w32(o, code); vmn_wcc(s, o, no);
        if (!code) vmn_raw(o, verf, 8);
        return;
    }
    default: return;                                                  /* vmn_call has looked */
    }
}
static void vmn_mount(Vmn *s, VmnConn *c, uint32_t proc, VmnIn *i, VmnOut *o) {
    if (proc == 1) {                                                  /* MNT: the path against a handle */
        char *p = vmn_text(i, 1024);
        if (!p) return;
        pthread_mutex_lock(&s->mu);
        const int ok = s->open && (!s->first || s->first == c) && strlen(p) == strlen(s->path) && !CRYPTO_memcmp(p, s->path, strlen(p));
        if (ok) { s->first = c; __atomic_store_n(&c->fits, 1, __ATOMIC_RELEASE); }
        pthread_mutex_unlock(&s->mu);
        free(p);
        vmn_w32(o, ok ? 0 : 13);
        if (ok) { vmn_whandle(s, o, 1); vmn_w32(o, 1); vmn_w32(o, 1); }      /* one way to say who asks: AUTH_UNIX */
    } else if (proc == 2 || proc == 5) vmn_w32(o, 0);                 /* who has mounted, what can be mounted: nothing is told */
    else i->p = i->end;                                               /* NULL, UMNT, UMNTALL */
}
/* one call -> the answer in o. 0: this is no RPC, the connection ends */
static int vmn_call(Vmn *s, VmnConn *c, VmnIn *i, VmnOut *o) {
    char err[400] = "";
    const uint32_t xid = vmn_u32(i), type = vmn_u32(i), rpc = vmn_u32(i), prog = vmn_u32(i), vers = vmn_u32(i), proc = vmn_u32(i), flavor = vmn_u32(i);
    uint32_t n, uid = UINT32_MAX;
    const uint8_t *cred = vmn_some(i, 400, &n);
    vmn_u32(i);
    uint32_t nv;
    vmn_some(i, 400, &nv);
    if (i->bad || type) return 0;
    vmn_w32(o, xid); vmn_w32(o, 1);
    if (rpc != 2) { vmn_w32(o, 1); vmn_w32(o, 0); vmn_w32(o, 2); vmn_w32(o, 2); return 1; }
    if (flavor == 1) { VmnIn x = {cred, cred + n, 0}; uint32_t z; vmn_u32(&x); vmn_some(&x, 255, &z); uid = vmn_u32(&x); if (x.bad) uid = UINT32_MAX; }
    const int nfs = prog == 100003, mount = prog == 100005;
    if (nfs && proc && proc != 18 && proc != 19 && proc != 20 && !s->o.allow_other && uid && uid != s->uid) { vmn_w32(o, 1); vmn_w32(o, 1); vmn_w32(o, 5); return 1; }      /* AUTH_TOOWEAK */
    vmn_w32(o, 0); vmn_w32(o, 0); vmn_w32(o, 0);
    const uint32_t at = o->n;
    vmn_w32(o, 0);
    if (!nfs && !mount) vmn_set(o->p + at, 1);
    else if (vers != 3) { vmn_set(o->p + at, 2); vmn_w32(o, 3); vmn_w32(o, 3); }
    else if (proc > (nfs ? 21u : 5u)) vmn_set(o->p + at, 3);
    else {
        if (nfs) vmn_nfs(s, proc, i, o, err, sizeof err); else vmn_mount(s, c, proc, i, o);
        if (i->bad) { o->n = at; o->bad = 0; vmn_w32(o, 4); }         /* arguments that make no sense */
        else if (o->bad) { o->n = at; o->bad = 0; vmn_w32(o, 5); }    /* no answer is larger than the room for it; to be safe */
    }
    return 1;
}

/* ================================================================ connections */

static int vmn_get(Vmn *s, VmnConn *c, uint8_t *p, uint32_t n) {      /* all n bytes. 0: it ends */
    while (n) {
        struct pollfd w = {c->fd, POLLIN, 0};
        if (__atomic_load_n(&s->end, __ATOMIC_ACQUIRE) || __atomic_load_n(&c->gone, __ATOMIC_ACQUIRE)) return 0;
        if (!__atomic_load_n(&c->fits, __ATOMIC_ACQUIRE) && sys_mono_ms() - c->began > 30000) return 0;   /* who has not shown the secret by now only takes the place of others */
        const int r = poll(&w, 1, 250);
        if (r < 0 && errno != EINTR) return 0;
        if (r <= 0) continue;
        const ssize_t k = recv(c->fd, p, n, 0);
        if (k < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (k <= 0) return 0;
        p += k; n -= (uint32_t)k;
    }
    return 1;
}
static int vmn_send(Vmn *s, VmnConn *c, const uint8_t *p, uint32_t n) {
    while (n) {
        struct pollfd w = {c->fd, POLLOUT, 0};
        if (__atomic_load_n(&s->end, __ATOMIC_ACQUIRE) || __atomic_load_n(&c->gone, __ATOMIC_ACQUIRE)) return 0;
        const int r = poll(&w, 1, 250);
        if (r < 0 && errno != EINTR) return 0;
        if (r <= 0) continue;
#ifdef MSG_NOSIGNAL
        const ssize_t k = send(c->fd, p, n, MSG_NOSIGNAL);
#else
        const ssize_t k = send(c->fd, p, n, 0);                       /* macOS: SO_NOSIGPIPE is set */
#endif
        if (k < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (k <= 0) return 0;
        p += k; n -= (uint32_t)k;
    }
    return 1;
}
static int vmn_record(Vmn *s, VmnConn *c, uint8_t *b, uint32_t *n) {  /* one call, which may come in several pieces */
    for (*n = 0;;) {
        uint8_t h[4];
        if (!vmn_get(s, c, h, 4)) return 0;
        const uint32_t v = (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3], k = v & 0x7fffffffu;
        if (k > VMN_BUFFER - *n || (!k && !(v >> 31))) return 0;
        if (!vmn_get(s, c, b + *n, k)) return 0;
        *n += k;
        if (v >> 31) return 1;
    }
}
/* several threads for one connection: one reads a call, then the next one may, while the first works */
static void *vmn_works(void *who) {
    VmnConn *c = (VmnConn *)who;
    Vmn *s = c->s;
    uint8_t *in = (uint8_t *)box_xmalloc(VMN_BUFFER), *out = (uint8_t *)box_xmalloc(VMN_BUFFER + 4);
    for (;;) {
        uint32_t n = 0;
        pthread_mutex_lock(&c->in);
        const int ok = vmn_record(s, c, in, &n);
        if (!ok) __atomic_store_n(&c->gone, 1, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&c->in);
        if (!ok) break;
        VmnIn i = {in, in + n, 0};
        VmnOut o = {out + 4, 0, VMN_BUFFER, 0};
        if (!vmn_call(s, c, &i, &o)) { __atomic_store_n(&c->gone, 1, __ATOMIC_RELEASE); break; }
        vmn_set(out, 0x80000000u | o.n);
        pthread_mutex_lock(&c->out);
        if (!vmn_send(s, c, out, o.n + 4)) __atomic_store_n(&c->gone, 1, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&c->out);
    }
    free(in); free(out);
    pthread_mutex_lock(&s->mu);
    if (!--c->threads) {
        for (uint32_t k = 0; k < VMN_CONNS; k++) if (s->conn[k] == c) s->conn[k] = NULL;
        close(c->fd);
        pthread_mutex_destroy(&c->in); pthread_mutex_destroy(&c->out);
        free(c);                                                      /* s->first may still say its address: nobody uses it but to compare, and `open` is over soon */
    }
    s->nthread--;
    pthread_cond_broadcast(&s->none);
    pthread_mutex_unlock(&s->mu);
    return NULL;
}
static void vmn_welcome(Vmn *s, int fd) {
    const uint32_t want = s->o.threads ? (s->o.threads < 32 ? s->o.threads : 32) : 4;
    const int one = 1;
    uint32_t at = 0, got = 0;
    pthread_attr_t a;
    pthread_t t;
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_mutex_lock(&s->mu);
    while (at < VMN_CONNS && s->conn[at]) at++;
    if (at == VMN_CONNS) close(fd);
    else {
        VmnConn *c = (VmnConn *)box_xcalloc(sizeof *c);
        c->s = s; c->fd = fd; c->began = sys_mono_ms();
        pthread_mutex_init(&c->in, NULL); pthread_mutex_init(&c->out, NULL);
        while (got < want && !pthread_create(&t, &a, vmn_works, c)) got++;      /* they wait for s->mu before they could free it */
        c->threads = got; s->nthread += got;
        if (got) s->conn[at] = c; else { close(fd); pthread_mutex_destroy(&c->in); pthread_mutex_destroy(&c->out); free(c); }
    }
    pthread_mutex_unlock(&s->mu);
    pthread_attr_destroy(&a);
}
static void *vmn_listens(void *who) {
    Vmn *s = (Vmn *)who;
    while (!__atomic_load_n(&s->end, __ATOMIC_ACQUIRE)) {
        struct pollfd w = {s->fd, POLLIN, 0};
        if (poll(&w, 1, 250) <= 0) continue;
        const int fd = accept(s->fd, NULL, NULL);
        if (fd >= 0) vmn_welcome(s, fd);
        else if (errno == EMFILE || errno == ENFILE) poll(NULL, 0, 250);
    }
    return NULL;
}
static void *vmn_ticks(void *who) {
    Vmn *s = (Vmn *)who;
    for (uint32_t k = 1; !__atomic_load_n(&s->end, __ATOMIC_ACQUIRE); k++) { poll(NULL, 0, 250); if (k % 2 == 0) vmt_autosave(s->m); if (k % 4 == 0) vmn_shut(s, 0, 0); }
    return NULL;
}
void vmn_mounted(Vmn *s) { pthread_mutex_lock(&s->mu); s->open = 0; pthread_mutex_unlock(&s->mu); }
void vmn_close(Vmn *s) {
    if (!s) return;
    __atomic_store_n(&s->end, 1, __ATOMIC_RELEASE);
    if (s->nstart > 0) pthread_join(s->listen, NULL);
    if (s->nstart > 1) pthread_join(s->tick, NULL);
    pthread_mutex_lock(&s->mu);
    while (s->nthread) pthread_cond_wait(&s->none, &s->mu);
    pthread_mutex_unlock(&s->mu);
    vmn_shut(s, 0, 1);
    if (s->fd >= 0) close(s->fd);
    pthread_mutex_destroy(&s->mu); pthread_cond_destroy(&s->none);
    OPENSSL_cleanse(s->secret, sizeof s->secret);
    free(s->no); free(s->file); free(s);
}
int vmn_open(Vmt *m, const char *file, const VmtOpt *o, Vmn **out, uint16_t *port, char seen[1024], char *err, size_t errlen) {
    VU_ERR;
    if (!m || !file || !out || !port || !seen) return FST_ARG("invalid argument");
    Vmn *s = (Vmn *)box_xcalloc(sizeof *s);
    struct sockaddr_in at;
    socklen_t n = sizeof at;
    uint8_t r[16];
    *out = NULL;
    s->m = m; s->fd = -1; s->open = 1; s->uid = (uint32_t)getuid(); s->gid = (uint32_t)getgid(); s->most = 1u << 18; s->cno = 1024;
    if (o) s->o = *o;
    s->file = (char *)fst_dup(file, strlen(file));
    s->no = (uint64_t *)box_xcalloc((size_t)s->cno * 16);
    pthread_mutex_init(&s->mu, NULL); pthread_cond_init(&s->none, NULL);
    int rc = v9_random_bytes(s->secret, sizeof s->secret) || v9_random_bytes(s->verf, sizeof s->verf) || v9_random_bytes(r, sizeof r) ? vu_fail(err, errlen, VU_E_OTHER, "the system gives no random bytes") : VU_OK;
    if (!rc) {
        size_t k = (size_t)snprintf(s->path, sizeof s->path, "/vcol-");
        for (uint32_t q = 0; q < sizeof r; q++) k += (size_t)snprintf(s->path + k, sizeof s->path - k, "%02x", r[q]);
        if (strlen(file) < 600 && file[0] == '/') snprintf(s->path + k, sizeof s->path - k, "%s", file);      /* so that "mount" shows which file it is */
        memcpy(seen, s->path, sizeof s->path);
        memset(&at, 0, sizeof at);
        at.sin_family = AF_INET; at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if ((s->fd = socket(AF_INET, SOCK_STREAM, 0)) < 0 || fcntl(s->fd, F_SETFD, FD_CLOEXEC) || fcntl(s->fd, F_SETFL, O_NONBLOCK) || bind(s->fd, (struct sockaddr *)&at, sizeof at) || listen(s->fd, 16) ||
            getsockname(s->fd, (struct sockaddr *)&at, &n)) rc = vu_fail(err, errlen, sys_classify(errno), "a place on 127.0.0.1: %s", sys_strerror(errno));
    }
    if (!rc) {
        *port = ntohs(at.sin_port);
        if (!pthread_create(&s->listen, NULL, vmn_listens, s) && ++s->nstart && !pthread_create(&s->tick, NULL, vmn_ticks, s)) s->nstart++;
        if (s->nstart < 2) rc = vu_fail(err, errlen, VU_E_OTHER, "no thread can be started");
    }
    if (rc) { vmn_close(s); return rc; }
    *out = s;
    return VU_OK;
}

#ifdef __APPLE__
/* ================================================================ mounting on macOS */
#include <spawn.h>
#include <sys/mount.h>
#include <sys/wait.h>

extern char **environ;
static int vmn_run(const char *const argv[], char *err, size_t errlen) {
    pid_t p;
    int st = 0;
    const int e = posix_spawn(&p, argv[0], NULL, NULL, (char *const *)(uintptr_t)argv, environ);
    if (e) return vu_fail(err, errlen, sys_classify(e), "%s: %s", argv[0], sys_strerror(e));
    while (waitpid(p, &st, 0) < 0) if (errno != EINTR) return vu_fail(err, errlen, VU_E_OTHER, "%s: %s", argv[0], sys_strerror(errno));
    return WIFEXITED(st) && !WEXITSTATUS(st) ? VU_OK : vu_fail(err, errlen, VU_E_OTHER, "%s has failed", argv[0]);
}
#define VMN_FROM "127.0.0.1:/vcol-"
int vfs_mounts(int (*each)(void *who, const char *file, const char *folder, int read_only), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!each) return FST_ARG("invalid argument");
    const int have = getfsstat(NULL, 0, MNT_NOWAIT);
    if (have < 0) return vu_fail(err, errlen, sys_classify(errno), "the list of mounts: %s", sys_strerror(errno));
    const size_t room = ((size_t)have + 16) * sizeof(struct statfs);
    struct statfs *l = (struct statfs *)box_xmalloc(room);
    const int n = getfsstat(l, (int)room, MNT_NOWAIT);                /* NOWAIT: a mount whose program hangs would keep us */
    for (int k = 0; k < n; k++) {
        const size_t z = sizeof VMN_FROM - 1;
        if (strcmp(l[k].f_fstypename, "nfs") || strncmp(l[k].f_mntfromname, VMN_FROM, z) || strlen(l[k].f_mntfromname) < z + 32) continue;
        if (each(who, l[k].f_mntfromname + z + 32, l[k].f_mntonname, (l[k].f_flags & MNT_RDONLY) != 0)) break;
    }
    free(l);
    return n < 0 ? vu_fail(err, errlen, VU_E_OTHER, "the list of mounts cannot be read") : VU_OK;
}
typedef struct { const char *folder; int found; } VmnAt;
static int vmn_at(void *who, const char *file, const char *folder, int read_only) { VmnAt *a = (VmnAt *)who; (void)file; (void)read_only; a->found |= !strcmp(folder, a->folder); return 0; }
static int vmn_umount(const char *folder, int force, char *err, size_t errlen) { const char *const argv[] = {"/sbin/umount", force ? "-f" : folder, force ? folder : NULL, NULL}; return vmn_run(argv, err, errlen); }
static char *vmn_real(const char *folder) {                           /* free(). The path as the system writes it. Of the folder above first: a mount whose program has died does not answer */
    char *p = (char *)fst_dup(folder, strlen(folder)), *r = NULL;
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *s = strrchr(p, '/');
    const char *last = s ? s + 1 : p;
    if (!*last || !strcmp(last, ".") || !strcmp(last, "..")) { free(p); return realpath(folder, NULL); }
    if (s) *s = 0;
    char *up = realpath(s ? (*p ? p : "/") : ".", NULL);
    if (up) { const size_t z = strlen(up) + strlen(last) + 2; r = (char *)box_xmalloc(z); snprintf(r, z, "%s/%s", strcmp(up, "/") ? up : "", last); }
    free(up); free(p);
    return r;
}
int vfs_unmount(const char *folder, char *err, size_t errlen) {
    VU_ERR;
    if (!folder) return FST_ARG("invalid argument");
    char *r = vmn_real(folder);
    VmnAt a = {r, 0};
    if (!r) return vu_fail(err, errlen, sys_classify(errno), "%s: %s", folder, sys_strerror(errno));
    int rc = vfs_mounts(vmn_at, &a, err, errlen);
    if (!rc && !a.found) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s is no mount of Vcol", r);
    if (!rc && vmn_umount(r, 0, err, errlen)) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: a program still uses it, or it belongs to another user", r);
    free(r);
    return rc;
}
int vfs_mount(const char *file, const char *folder, const VmtOpt *o, const volatile int *stop, void (*ready)(void *who), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !folder) return FST_ARG("invalid argument");
    VmtOpt how;
    Vmt *m = NULL;
    Vmn *s = NULL;
    VmnAt old;
    struct stat st;
    uint16_t port = 0;
    char seen[1024], *from = NULL, opt[400];
    int mounted = 0;
    memset(&how, 0, sizeof how);
    if (o) how = *o;
    char *real = realpath(file, NULL), *at = vmn_real(folder);
    int rc = !real ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", file, sys_strerror(errno)) : !at ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", folder, sys_strerror(errno)) : VU_OK;
    if (rc) goto out;
    old = (VmnAt){at, 0};
    if ((rc = vfs_mounts(vmn_at, &old, err, errlen))) goto out;
    if (old.found) { rc = vu_fail(err, errlen, VU_E_BUSY, "%s: something of Vcol is mounted there already. Has its program ended, vcol unmount or umount -f clears it away", at); goto out; }
    if (lstat(at, &st) || !S_ISDIR(st.st_mode)) { rc = FST_ARG("%s is no folder", at); goto out; }
    const size_t n = strlen(at);
    if (!strncmp(real, at, n) && (real[n] == '/' || !strcmp(at, "/"))) { rc = FST_ARG("%s lies in the folder that would be covered by it", real); goto out; }      /* it would wait for itself */
    char **names = NULL;
    const int64_t have = sys_names(at, &names);
    for (int64_t k = 0; k < have; k++) free(names[k]);
    free(names);
    if (have) { rc = have < 0 ? vu_fail(err, errlen, sys_classify(errno), "%s: %s", at, sys_strerror(errno)) : FST_ARG("%s is not empty: what is in it could not be reached", at); goto out; }
    if ((rc = vmt_open(real, &how, &m, err, errlen)) || (rc = vmn_open(m, real, &how, &s, &port, seen, err, errlen))) goto out;
    /* deadtimeout: if this program dies, others wait so many seconds for the folder and not for ever */
    snprintf(opt, sizeof opt, "vers=3,tcp,port=%u,mountport=%u,locallocks,intr,deadtimeout=60,rsize=%u,wsize=%u,actimeo=1,nosuid,nodev%s%s", (unsigned)port, (unsigned)port, VMN_BYTES, VMN_BYTES,
             how.read_only ? ",rdonly" : "", how.no_exec ? ",noexec" : "");
    const size_t z = strlen(seen) + 16;
    from = (char *)box_xmalloc(z);
    snprintf(from, z, "127.0.0.1:%s", seen);
    const char *const argv[] = {"/sbin/mount_nfs", "-o", opt, from, at, NULL};
    if (!(rc = vcol_may_start("mount", argv[0], err, errlen))) rc = vmn_run(argv, err, errlen);      /* unmounting is always allowed */
    vmn_mounted(s);
    if (rc) goto out;
    mounted = 1;
    if (ready) ready(who);
    for (uint32_t k = 1; !(stop && *stop); k++) {                     /* until somebody has unmounted it */
        char e[300];
        poll(NULL, 0, 250);
        if (k % 4) continue;
        VmnAt a = {at, 0};
        if (!vfs_mounts(vmn_at, &a, e, sizeof e) && !a.found) { mounted = 0; break; }
    }
out:
    if (mounted) { char e[300]; if (vmn_umount(at, 0, e, sizeof e)) vmn_umount(at, 1, e, sizeof e); }      /* the server still answers: the system writes what it has kept back */
    vmn_close(s);
    if (m) { char e[300] = ""; const int r = vmt_close(m, e, sizeof e); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e); }
    free(real); free(at); free(from);
    return rc;
}
#endif
#endif
