/* vfile.c: files that a function hands out, and changes that can be taken back (vfile.h). Part of vcol.c, which includes it before the modules; at its end the names v9_open and so on are given
 * new meanings for all that follows. This file itself uses the plain ones. */
#include "vfile.h"
#include "../sys/sys.h"
#ifdef VCOL_UTILS_INSIDE

static int vfi_say(char *err, size_t errlen, int code, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return code;
}
static int vfi_sys(char *err, size_t errlen, const char *what) { const int e = errno, c = sys_classify(e); return vfi_say(err, errlen, c ? c : VU_E_IO, "%s: %s", what, sys_strerror(e)); }
static char *vfi_text(const char *a, size_t n, const char *b) {
    const size_t m = strlen(b);
    char *p = (char *)malloc(n + m + 1);
    if (!p) { fputs("vcol: out of memory\n", stderr); abort(); }
    memcpy(p, a, n); memcpy(p + n, b, m + 1);
    return p;
}

/* ================================================================ 1. names and handles */

typedef struct VfiFile {
    struct VfiFile *next;
    char id[33];
    VfiIo io;
    V9Stat st;
    uint32_t refs;                                                    /* one for the name, one for every handle */
    void *g; size_t ng;                                               /* a VgdFile: its bytes are encrypted where they stand */
} VfiFile;
#define VFI_FD0 (1 << 29)                                              /* no system gives such numbers */
static pthread_mutex_t vfi_mu = PTHREAD_MUTEX_INITIALIZER;             /* the list and the handles */
static VfiFile *vfi_files, **vfi_fds;
static int vfi_nfds;
static int vfi_locked;                                                 /* safe/box.c: this process may not ask the system for anything any more */
static _Thread_local char vfi_reason[300];

const char *vfi_why(void) { return vfi_reason; }
void vfi_why_set(const char *text) { snprintf(vfi_reason, sizeof vfi_reason, "%s", text); }
static void vfi_drop(VfiFile *f) {                                      /* without vfi_mu */
    pthread_mutex_lock(&vfi_mu);
    const int last = !--f->refs;
    pthread_mutex_unlock(&vfi_mu);
    if (!last) return;
    if (f->io.close) f->io.close(f->io.ctx);
    if (f->g) { OPENSSL_cleanse(f->g, f->ng); free(f->g); }
    free(f);
}
int vfi_is(const char *path) { return path && strchr(path, VFI_MARK) != NULL; }
/* 0: an ordinary name; 1: *f, held; -1: nothing that exists: a name beside such a file, or a file that is not mounted */
static VfiFile *vfi_new(const VfiIo *io, const V9Stat *st);
static int vfi_find(const char *path, VfiFile **f) {
    const char *m = path ? strrchr(path, VFI_MARK) : NULL;
    if (!m) return 0;
    const size_t n = strlen(m + 1);
    const int in = n > 33 && (m[33] == '/' || m[33] == '\\');         /* a file of a folder that is mounted */
    if (n != 32 && !in) return -1;
    int rc = -1;
    pthread_mutex_lock(&vfi_mu);
    for (VfiFile *q = vfi_files; q && rc < 0; q = q->next) if (!memcmp(q->id, m + 1, 32)) { q->refs++; *f = q; rc = 1; }
    pthread_mutex_unlock(&vfi_mu);
    if (rc == 1 && in) {
        VfiFile *d = *f; VfiIo io; V9Stat st; char *rel = vfi_text(m + 34, n - 33, "");
        for (char *q = rel; *q; q++) if (*q == '\\') *q = '/';
        memset(&io, 0, sizeof io); *f = NULL; rc = -1;
        if (d->io.inside && d->io.inside(d->io.ctx, rel, &io, &st)) { if ((*f = vfi_new(&io, &st))) rc = 1; else if (io.close) io.close(io.ctx); }
        free(rel); vfi_drop(d);
    }
    return rc;
}
int vfi_mount(const char *path, const VfiIo *io, char **name) {
    uint8_t r[16];
    VfiFile *f = (VfiFile *)calloc(1, sizeof *f);
    *name = NULL;
    if (!f) { errno = ENOMEM; return -1; }
    if (io->st) f->st = *io->st;
    if ((!io->st && v9_stat(path, &f->st)) || v9_random_bytes(r, sizeof r)) { const int e = errno; free(f); errno = e ? e : EIO; return -1; }
    for (int k = 0; k < 16; k++) snprintf(f->id + 2 * k, 3, "%02x", r[k]);
    f->io = *io; f->io.st = NULL; f->refs = 1;
#ifdef _WIN32
    f->st.st_size = (int64_t)io->size;
#else
    f->st.st_size = (off_t)io->size;
#endif
    pthread_mutex_lock(&vfi_mu);
    f->next = vfi_files; vfi_files = f;
    pthread_mutex_unlock(&vfi_mu);
    char end[40];
    snprintf(end, sizeof end, "%c%s", VFI_MARK, f->id);
    *name = vfi_text(path, strlen(path), end);
    return 0;
}
void vfi_unmount(const char *name) {
    VfiFile *f = NULL;
    if (vfi_find(name, &f) != 1) return;
    int there = 0;
    pthread_mutex_lock(&vfi_mu);
    for (VfiFile **q = &vfi_files; *q; q = &(*q)->next) if (*q == f) { *q = f->next; there = 1; break; }
    pthread_mutex_unlock(&vfi_mu);
    if (there) vfi_drop(f);
    vfi_drop(f);
}
int vfi_member(const char *set, const char *path, char **name) {
    VfiFile *f = NULL;
    *name = NULL;
    if (vfi_find(set, &f) != 1) return 0;
    const int yes = f->io.member ? f->io.member(f->io.ctx, path, name) : 0;
    vfi_drop(f);
    return yes;
}
void vfi_clean(char *text) {
    if (!text) return;
    for (char *m; (m = strchr(text, VFI_MARK));) {
        size_t n = 1;
        while (n < 33 && ((m[n] >= '0' && m[n] <= '9') || (m[n] >= 'a' && m[n] <= 'f'))) n++;
        memmove(m, m + n, strlen(m + n) + 1);
    }
}
static int vfi_fd_new(VfiFile *f) {                                     /* takes over one hold on f */
    int k = 0;
    pthread_mutex_lock(&vfi_mu);
    while (k < vfi_nfds && vfi_fds[k]) k++;
    if (k == vfi_nfds) {
        VfiFile **g = (VfiFile **)realloc(vfi_fds, (size_t)(vfi_nfds * 2 + 16) * sizeof *g);
        if (!g) { pthread_mutex_unlock(&vfi_mu); vfi_drop(f); errno = ENOMEM; return -1; }
        memset(g + vfi_nfds, 0, (size_t)(vfi_nfds + 16) * sizeof *g);
        vfi_fds = g; vfi_nfds = vfi_nfds * 2 + 16;
    }
    vfi_fds[k] = f;
    pthread_mutex_unlock(&vfi_mu);
    return VFI_FD0 + k;
}
static VfiFile *vfi_of(int fd, int take) {                              /* take: the handle is given back */
    VfiFile *f = NULL;
    pthread_mutex_lock(&vfi_mu);
    if (fd - VFI_FD0 < vfi_nfds && (f = vfi_fds[fd - VFI_FD0])) { if (take) vfi_fds[fd - VFI_FD0] = NULL; }
    pthread_mutex_unlock(&vfi_mu);
    if (!f) errno = EBADF;
    return f;
}
/* utils/config/config.c: files that lie in the Config.vcol of their folder. 0: this one does not; 1: done; -1: errno, for EBADMSG with vcf_code and vcf_text */
static int vcf_is(const char *path);                                  /* 1: a name of this kind */
static int vcf_open(const char *path, int flags, VfiFile **f);
static int vcf_stat(const char *path, V9Stat *st);
static int vcf_rename(const char *from, const char *to);
static int vcf_link(const char *from, const char *to);
static int vcf_unlink(const char *path);
static _Thread_local int vcf_code;                                    /* VU_E_ */
static _Thread_local char vcf_text[400];
static VfiFile *vfi_new(const VfiIo *io, const V9Stat *st) {          /* without a name: for one handle */
    VfiFile *f = (VfiFile *)calloc(1, sizeof *f);
    if (!f) { errno = ENOMEM; return NULL; }
    f->io = *io; f->io.st = NULL; f->refs = 1;
    if (st) f->st = *st;
    return f;
}

/* ================================================================ 3b. files that are encrypted where they stand */

typedef struct VgdBase { struct VgdBase *next; char *base, *stem; size_t nbase, nstem; uint8_t *key; int on; pthread_mutex_t mu; uint32_t turn; } VgdBase;      /* stem: with .qvcol in place of .vcol. turn: odd while somebody writes */
#define VGD_FDS 65536
enum { VGD_UNIT = 512, VGD_PIECE = 1 << 20, VGD_HEAD = 512 };
/* in front of each file: "VCOLPROT", 1 (4 bytes), 0 (4 bytes), 32 random bytes, 32 bytes that prove the key, zeros. It is not counted in sizes and places here. Keys of the file: made of the data key and
 * the random bytes, so that no two files share one; the first 64 bytes are for XTS, the others for the end of the file */
typedef struct { VgdBase *g; int refs; uint8_t key[96]; } VgdFile;
static VgdFile *vgd_fd[VGD_FDS];
static VgdBase *vgd_all;                             /* they stay until the process ends: what works in the background may come back to such a file at any time */

static int vgd_name(const char *path, const char *base, size_t n) { return n && !strncmp(path, base, n) && (!path[n] || (path[n] == '.' && strncmp(path + n, ".lock", 5))); }      /* locks have no content */
static VgdBase *vgd_of_path(const char *path) {
    VgdBase *g = __atomic_load_n(&vgd_all, __ATOMIC_ACQUIRE);
    for (; g && path; g = g->next) if (__atomic_load_n(&g->on, __ATOMIC_ACQUIRE) && (vgd_name(path, g->base, g->nbase) || vgd_name(path, g->stem, g->nstem))) return g;
    return NULL;
}
/* the bytes of a file as they stand on the disk, also of one that lies in another file */
static int vfi_close(int fd);
static int64_t vgd_rd(int fd, void *b, size_t n, uint64_t at) {
    if (fd < VFI_FD0) return v9_pread(fd, b, n, at);
    const VfiFile *f = vfi_of(fd, 0);
    return f ? f->io.pread(f->io.ctx, b, n, at) : -1;
}
static int64_t vgd_wr(int fd, const void *b, size_t n, uint64_t at) {
    if (fd < VFI_FD0) return v9_pwrite(fd, b, n, at);
    const VfiFile *f = vfi_of(fd, 0);
    if (f && !f->io.pwrite) errno = EROFS;
    return f && f->io.pwrite ? f->io.pwrite(f->io.ctx, b, n, at) : -1;
}
static int vgd_st(int fd, V9Stat *st) {
    if (fd < VFI_FD0) return v9_fstat(fd, st);
    const VfiFile *f = vfi_of(fd, 0);
    if (!f) return -1;
    if (f->io.stat) return f->io.stat(f->io.ctx, st);
    *st = f->st;
    return 0;
}
static int vgd_tr(int fd, uint64_t size) {
    if (fd < VFI_FD0) return v9_ftruncate(fd, size);
    const VfiFile *f = vfi_of(fd, 0);
    if (f && !f->io.cut) errno = EROFS;
    return f && f->io.cut ? f->io.cut(f->io.ctx, size) : -1;
}
static VgdFile *vgd_of(int fd) { if (fd >= VFI_FD0) { const VfiFile *f = vfi_of(fd, 0); return f ? (VgdFile *)f->g : NULL; } return fd >= 0 && fd < VGD_FDS ? __atomic_load_n(&vgd_fd[fd], __ATOMIC_ACQUIRE) : NULL; }
int vfi_guarded(const char *path) { return vgd_of_path(path) != NULL; }
void vfi_guard_off(const char *path) { for (VgdBase *g = __atomic_load_n(&vgd_all, __ATOMIC_ACQUIRE); g; g = g->next) if (!strcmp(g->base, path)) __atomic_store_n(&g->on, 0, __ATOMIC_RELEASE); }
int vfi_guard(const char *path, const uint8_t key[VFI_KEY]) {
    int rc = 0;
    pthread_mutex_lock(&vfi_mu);
    VgdBase *g = vgd_all;
    while (g && strcmp(g->base, path)) g = g->next;
    if (g) { if (memcmp(g->key, key, VFI_KEY)) { errno = EEXIST; rc = -1; } else __atomic_store_n(&g->on, 1, __ATOMIC_RELEASE); }
    else {
        const size_t n = strlen(path), cut = n > 5 && !strcmp(path + n - 5, ".vcol") ? n - 5 : n;
        g = (VgdBase *)calloc(1, sizeof *g);
        uint8_t *k = g ? (uint8_t *)malloc(VFI_KEY) : NULL;
        if (!k) { free(g); errno = ENOMEM; rc = -1; }
        else {
            memcpy(k, key, VFI_KEY);
            g->key = k; g->base = vfi_text(path, n, ""); g->nbase = n; g->stem = vfi_text(path, cut, ".qvcol"); g->nstem = cut + 6; g->on = 1;
            pthread_mutex_init(&g->mu, NULL);
            g->next = vgd_all; __atomic_store_n(&vgd_all, g, __ATOMIC_RELEASE);
        }
    }
    pthread_mutex_unlock(&vfi_mu);
    return rc;
}
static int64_t vgd_raw(int fd, uint8_t *p, uint64_t n, uint64_t at) {      /* at: as the disk counts */
    uint64_t have = 0;
    while (have < n) { const int64_t k = vgd_rd(fd, p + have, (size_t)(n - have), at + have); if (k < 0) { if (errno == EINTR) continue; return -1; } if (!k) break; have += (uint64_t)k; }
    return (int64_t)have;
}
static int vgd_out(int fd, const uint8_t *p, uint64_t n, uint64_t at) {
    while (n) { const int64_t k = vgd_wr(fd, p, (size_t)n, at); if (k <= 0) { if (k < 0 && errno == EINTR) continue; if (!k) errno = EIO; return -1; } p += k; n -= (uint64_t)k; at += (uint64_t)k; }
    return 0;
}
static int vgd_mac(const EVP_MD *md, const uint8_t *data, const char *what, const uint8_t *salt, uint8_t *to) {
    uint8_t m[48] = {0};
    unsigned l = 0;
    memcpy(m, what, strlen(what)); memcpy(m + 16, salt, 32);
    return HMAC(md, data, VFI_KEY, m, sizeof m, to, &l) ? 0 : -1;
}
/* 1: this head was made with this data key, and key is that of the file; 0: with another one, -1 */
static int vgd_keys(const uint8_t *data, const uint8_t *head, uint8_t key[96]) {
    uint8_t is[32];
    if (vgd_mac(EVP_sha256(), data, "vcol check", head + 16, is) || vgd_mac(EVP_sha512(), data, "vcol file", head + 16, key) || vgd_mac(EVP_sha256(), data, "vcol end", head + 16, key + 64)) { errno = EIO; return -1; }
    return !CRYPTO_memcmp(is, head + 48, 32);
}
static int vgd_head_new(const uint8_t *data, uint8_t head[VGD_HEAD]) {
    memset(head, 0, VGD_HEAD);
    memcpy(head, "VCOLPROT\1", 9);
    if (v9_random_bytes(head + 16, 32) || vgd_mac(EVP_sha256(), data, "vcol check", head + 16, head + 48)) { errno = EIO; return -1; }
    return 0;
}
static int vgd_head_is(const uint8_t *head, int64_t n) { return n == VGD_HEAD && !memcmp(head, "VCOLPROT\1\0\0\0", 12); }
/* a new handle of a file that is guarded. Its head says whether it is encrypted; an empty one that is written to becomes so. It is then the caller's or, after an error, closed: -1 */
static int vgd_take(int fd, const char *path, int writes) {
    if (fd < 0 || !__atomic_load_n(&vgd_all, __ATOMIC_ACQUIRE)) return fd;
    VgdBase *g = vgd_of_path(path);
    uint8_t head[VGD_HEAD];
    V9Stat st;
    int e = 0;
    if (!g) return fd;
    VgdFile *f = (VgdFile *)calloc(1, sizeof *f);
    if (!f) e = ENOMEM;
    else if (fd >= VGD_FDS && fd < VFI_FD0) e = EMFILE;
    else if (vgd_st(fd, &st)) e = errno;
    else if (V9_ISREG(st.st_mode)) {
        if (!st.st_size && writes) {
            pthread_mutex_lock(&g->mu);
            if (!vgd_st(fd, &st) && !st.st_size && (vgd_head_new(g->key, head) || vgd_out(fd, head, VGD_HEAD, 0))) e = errno ? errno : EIO;
            pthread_mutex_unlock(&g->mu);
        }
        const int64_t n = e ? 0 : vgd_raw(fd, head, VGD_HEAD, 0);
        const int k = e || n < 0 ? -1 : vgd_head_is(head, n) ? vgd_keys(g->key, head, f->key) : 2;
        if (k < 0) { if (!e) e = errno; }
        else if (!k) e = EACCES;
        else if (k == 1 && fd >= VFI_FD0) { VfiFile *v = vfi_of(fd, 0); f->g = g; f->refs = 1; v->g = f; v->ng = sizeof *f; f = NULL; }
        else if (k == 1) { f->g = g; f->refs = 1; __atomic_store_n(&vgd_fd[fd], f, __ATOMIC_RELEASE); f = NULL; }      /* 2: an ordinary file */
    }
    if (f) { OPENSSL_cleanse(f, sizeof *f); free(f); }
    if (e) { if (fd >= VFI_FD0) vfi_close(fd); else v9_close_fd(fd); errno = e; return -1; }
    return fd;
}
static void vgd_drop(int fd) {                                        /* before the number can belong to another file */
    VgdFile *f = fd < VFI_FD0 ? vgd_of(fd) : NULL;
    if (!f) return;
    __atomic_store_n(&vgd_fd[fd], (VgdFile *)NULL, __ATOMIC_RELEASE);
    if (!__atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL)) { OPENSSL_cleanse(f, sizeof *f); free(f); }
}
/* the size of a guarded file as everybody else counts it. path or fd */
static void vgd_shorter(V9Stat *st) { if (st->st_size >= VGD_HEAD) st->st_size -= VGD_HEAD; }
static void vgd_stat(const char *path, V9Stat *st) {
    uint8_t head[VGD_HEAD];
    if (!V9_ISREG(st->st_mode) || st->st_size < VGD_HEAD || !vgd_of_path(path)) return;
    const int e = errno, fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (fd >= 0) { if (vgd_head_is(head, vgd_raw(fd, head, VGD_HEAD, 0))) vgd_shorter(st); v9_close_fd(fd); }
    errno = e;
}
/* p: n bytes from `at`, a multiple of 512, of a file that has `size` bytes; it ends at a multiple of 512 or at the end of the file. on: encrypts, else decrypts.
 * 16 zeros on the disk are zeros: a hole, or what was made longer and never written to. No encrypted ones look like that but by a chance of 1 in 2^128 */
static int vgd_code(const uint8_t *key, int on, uint64_t at, uint8_t *p, uint64_t n, uint64_t size) {
    static const uint8_t none[16];
    const uint64_t whole = at + n == size ? n & ~15ull : n;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int l, ok = c && EVP_CipherInit_ex(c, EVP_aes_256_xts(), NULL, key, NULL, on) == 1;
    for (uint64_t k = 0; ok && k < whole; k += VGD_UNIT) {
        const uint32_t m = (uint32_t)(whole - k < VGD_UNIT ? whole - k : VGD_UNIT);
        const uint64_t unit = (at + k) / VGD_UNIT;
        uint32_t zero = 0;
        uint8_t iv[16] = {0};
        for (int z = 0; z < 8; z++) iv[z] = (uint8_t)(unit >> 8 * z);
        if (!on) for (uint32_t b = 0; b < m / 16; b++) if (!memcmp(p + k + 16 * b, none, 16)) zero |= 1u << b;
        ok = EVP_CipherInit_ex(c, NULL, NULL, NULL, iv, on) == 1 && EVP_CipherUpdate(c, p + k, &l, p + k, (int)m) == 1 && l == (int)m;
        for (uint32_t b = 0; zero && b < m / 16; b++) if (zero >> b & 1) memset(p + k + 16 * b, 0, 16);
    }
    if (ok && whole < n) {
        uint8_t s[32] = "vcol tail";
        const uint64_t block = (at + whole) / 16;
        for (int z = 0; z < 8; z++) s[8 + z] ^= (uint8_t)(block >> 8 * z);
        ok = EVP_CipherInit_ex(c, EVP_aes_256_ecb(), NULL, key + 64, NULL, 1) == 1 && EVP_CIPHER_CTX_set_padding(c, 0) == 1 && EVP_CipherUpdate(c, s + 16, &l, s, 16) == 1 && l == 16;
        for (uint64_t k = whole; ok && k < n; k++) p[k] ^= s[16 + k - whole];
        OPENSSL_cleanse(s, sizeof s);
    }
    EVP_CIPHER_CTX_free(c);
    if (!ok) errno = EIO;
    return ok ? 0 : -1;
}
static int64_t vgd_size(int fd) { V9Stat st; return vgd_st(fd, &st) ? -1 : st.st_size < VGD_HEAD ? 0 : (int64_t)st.st_size - VGD_HEAD; }
/* at most VGD_PIECE bytes. How many there are, -1: errno, -2: the file was changed in between */
static int64_t vgd_get(const VgdFile *f, int fd, uint8_t *to, uint64_t n, uint64_t off) {
    const int64_t size = vgd_size(fd);
    if (size < 0) return -1;
    if (off >= (uint64_t)size || !n) return 0;
    if (n > (uint64_t)size - off) n = (uint64_t)size - off;
    const uint64_t a = off & ~(uint64_t)(VGD_UNIT - 1);
    uint64_t z = (off + n + VGD_UNIT - 1) & ~(uint64_t)(VGD_UNIT - 1);
    if (z > (uint64_t)size) z = (uint64_t)size;
    uint8_t *b = (uint8_t *)malloc((size_t)(z - a));
    if (!b) { errno = ENOMEM; return -1; }
    const int64_t k = vgd_raw(fd, b, z - a, a + VGD_HEAD);
    int64_t rc = k < 0 ? -1 : (uint64_t)k != z - a || vgd_size(fd) != size ? -2 : vgd_code(f->key, 0, a, b, z - a, (uint64_t)size) ? -1 : (int64_t)n;
    if (rc > 0) memcpy(to, b + (off - a), (size_t)n);
    free(b);
    return rc;
}
static int64_t vgd_pread(const VgdFile *f, int fd, uint8_t *to, uint64_t n, uint64_t off) {
    VgdBase *const g = f->g;
    uint64_t have = 0;
    while (have < n) {
        const uint64_t want = n - have < VGD_PIECE ? n - have : VGD_PIECE;
        int64_t k = -2;
        for (int t = 0; k == -2 && t < 4; t++) {                      /* without the lock, unless somebody writes all the time */
            const uint32_t turn = __atomic_load_n(&g->turn, __ATOMIC_ACQUIRE);
            if (turn & 1) break;
            k = vgd_get(f, fd, to + have, want, off + have);
            if (__atomic_load_n(&g->turn, __ATOMIC_ACQUIRE) != turn) k = -2;
        }
        for (int t = 0; k == -2 && t < 100; t++) { pthread_mutex_lock(&g->mu); k = vgd_get(f, fd, to + have, want, off + have); pthread_mutex_unlock(&g->mu); }      /* -2 here: another process */
        if (k < 0) { if (k == -2) errno = EAGAIN; return -1; }
        if (!k) break;
        have += (uint64_t)k;
    }
    return (int64_t)have;
}
/* the plain bytes b of [a, z) go out; a is a multiple of 512, the file will have `size` bytes. from: what stands before it is the same as on the disk and is not written again */
static int vgd_lay(const VgdFile *f, int fd, uint8_t *b, uint64_t a, uint64_t z, uint64_t from, uint64_t size) {
    if (vgd_code(f->key, 1, a, b, z - a, size)) return -1;
    from &= ~15ull;
    return vgd_out(fd, b + (from - a), z - from, from + VGD_HEAD);
}
/* with the lock. The block of 16 bytes in which the file ended or will end changes its kind of encryption */
static int vgd_cut(const VgdFile *f, int fd, uint64_t size) {
    uint8_t b[VGD_UNIT];
    const int64_t was = vgd_size(fd);
    if (was < 0) return -1;
    if ((uint64_t)was == size) return 0;
    const uint64_t less = size < (uint64_t)was ? size : (uint64_t)was, a = less & ~(uint64_t)(VGD_UNIT - 1);
    memset(b, 0, sizeof b);
    if (less > a && vgd_get(f, fd, b, less - a, a) != (int64_t)(less - a)) { errno = EIO; return -1; }
    if (vgd_tr(fd, size + VGD_HEAD)) return -1;
    if (size > less && less & 15) {                                   /* it was the last block, and is one like all others now, or a longer last one */
        const uint64_t z = size < a + VGD_UNIT ? size : a + VGD_UNIT;
        if (vgd_lay(f, fd, b, a, z, less, size)) return -1;
        if (z == size) return 0;
    } else if (size == less) return size & 15 ? vgd_lay(f, fd, b, a, size, size, size) : 0;
    if (!(size & 15)) return 0;
    memset(b, 0, sizeof b);                                           /* the new end, in a piece that was not there: zeros must be read there */
    const uint64_t e = size & ~(uint64_t)(VGD_UNIT - 1);
    if (e == a && less > a && vgd_get(f, fd, b, less - a, a) != (int64_t)(less - a)) { errno = EIO; return -1; }
    return vgd_lay(f, fd, b, e, size, size, size);
}
static int vgd_put(const VgdFile *f, int fd, const uint8_t *p, uint64_t n, uint64_t off) {      /* with the lock; at most VGD_PIECE */
    int64_t was = vgd_size(fd);
    if (was < 0) return -1;
    if (off > (uint64_t)was) { if (vgd_cut(f, fd, off)) return -1; was = (int64_t)off; }
    const uint64_t end = off + n, size = end > (uint64_t)was ? end : (uint64_t)was, a = off & ~(uint64_t)(VGD_UNIT - 1);
    uint64_t z = (end + VGD_UNIT - 1) & ~(uint64_t)(VGD_UNIT - 1);
    if (z > size) z = size;
    const uint64_t have = (z < (uint64_t)was ? z : (uint64_t)was) - a;
    uint8_t *b = (uint8_t *)malloc((size_t)(z - a));
    if (!b) { errno = ENOMEM; return -1; }
    int bad = have && vgd_get(f, fd, b, have, a) != (int64_t)have;
    if (bad) errno = EIO;
    if (!bad) { memcpy(b + (off - a), p, (size_t)n); bad = vgd_lay(f, fd, b, a, z, off, size); }
    free(b);
    return bad ? -1 : 0;
}
static void vgd_begin(VgdBase *g) { pthread_mutex_lock(&g->mu); __atomic_add_fetch(&g->turn, 1, __ATOMIC_ACQ_REL); }
static void vgd_end(VgdBase *g) { const int e = errno; __atomic_add_fetch(&g->turn, 1, __ATOMIC_ACQ_REL); pthread_mutex_unlock(&g->mu); errno = e; }
static int64_t vgd_pwrite(const VgdFile *f, int fd, const uint8_t *p, uint64_t n, uint64_t off) {
    uint64_t done = 0;
    while (done < n) {
        const uint64_t k = n - done < VGD_PIECE ? n - done : VGD_PIECE;
        vgd_begin(f->g); const int bad = vgd_put(f, fd, p + done, k, off + done); vgd_end(f->g);
        if (bad) return done ? (int64_t)done : -1;
        done += k;
    }
    return (int64_t)done;
}
static int vgd_ftruncate(const VgdFile *f, int fd, uint64_t size) { vgd_begin(f->g); const int bad = vgd_cut(f, fd, size); vgd_end(f->g); return bad; }

/* what the disk has, for reading: nothing is decrypted, no change is taken off */
static int vfi_bare(const char *path) {
    VfiFile *f = NULL;
    const int in = vcf_open(path, O_RDONLY, &f);
    return in < 0 ? -1 : in ? vfi_fd_new(f) : v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
}
int vfi_protected(const char *path, const uint8_t *key) {
    uint8_t b[VGD_HEAD], k[96];
    const int fd = vfi_bare(path);
    if (fd < 0) return -1;
    const int64_t n = vgd_raw(fd, b, VGD_HEAD, 0);
    vfi_close(fd);
    if (n < 0) return -1;
    if (!vgd_head_is(b, n)) return n >= (int64_t)VCOL_HDR_PREFIX_LEN && vcol_hdr_prefix_ok(b) ? 0 : 2;
    const int is = key ? vgd_keys(key, b, k) : 1;
    OPENSSL_cleanse(k, sizeof k);
    return is < 0 ? -1 : is ? 1 : 2;
}
int vfi_recode(const char *path, const char *to, const uint8_t key[VFI_KEY], int on) {
    V9Stat st;
    uint8_t *b = (uint8_t *)malloc(VGD_PIECE), head[VGD_HEAD], k[96];
    int bad = 1, e = ENOMEM, out = -1;
    const int in = b ? vfi_bare(path) : -1;
    if (in >= 0 && !vgd_st(in, &st)) {
        const int64_t h = vgd_raw(in, head, VGD_HEAD, 0);
        const int is = h < 0 ? -1 : vgd_head_is(head, h), code = is || on;      /* a side file may be an ordinary one: then taking off is a copy */
        const uint64_t from = is > 0 ? VGD_HEAD : 0, front = on ? VGD_HEAD : 0, size = (uint64_t)st.st_size - from;
        out = v9_open(to, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, (int)(st.st_mode & 0777));
        bad = out < 0 || is < 0;
        if (!bad && is && on) { errno = EEXIST; bad = 1; }
        if (!bad && on) bad = vgd_head_new(key, head) || vgd_out(out, head, VGD_HEAD, 0);
        if (!bad && code) { const int y = vgd_keys(key, head, k); if (!y) errno = EACCES; bad = y != 1; }
        for (uint64_t at = 0; at < size && !bad; at += VGD_PIECE) {
            const uint64_t n = size - at < VGD_PIECE ? size - at : VGD_PIECE;
            if (vgd_raw(in, b, n, at + from) != (int64_t)n) { errno = EIO; bad = 1; }
            else bad = (code && vgd_code(k, on, at, b, n, size)) || vgd_out(out, b, n, at + front);
        }
        V9Stat now;
        if (!bad && (v9_fsync(out) || vgd_st(in, &now))) bad = 1;
        if (!bad && now.st_size != st.st_size) { errno = EBUSY; bad = 1; }
    }
    if (b) { e = errno; OPENSSL_cleanse(b, VGD_PIECE); free(b); }
    OPENSSL_cleanse(k, sizeof k);
    if (in >= 0) vfi_close(in);
    if (out >= 0) { v9_close_fd(out); if (bad) v9_unlink(to); }
    if (bad) errno = e ? e : EIO;
    return bad ? -1 : 0;
}

static int vun_old(const char *path, VfiFile **out);
static size_t vun_side(const char *path);
static int vun_denied(const char *path);
static int vun_logical(int fd, V9Stat *st);
static int vun_mine(const char *path);
static pthread_mutex_t vfi_undo_mu = PTHREAD_MUTEX_INITIALIZER;       /* the change, and the ends of its files */
static int vfi_open(const char *path, int flags, ...) {
    VfiFile *f = NULL;
    int mode = 0;
#ifndef _WIN32
    if (flags & O_CREAT) { va_list a; va_start(a, flags); mode = va_arg(a, int); va_end(a); }
#endif
    if (flags & O_CREAT && name_gate(path)) return -1;
    const int k = vfi_find(path, &f), writes = (flags & (O_WRONLY | O_RDWR | O_CREAT)) != 0, in = k ? 0 : vcf_open(path, flags, &f);
    if (in) { const int fd = in < 0 ? -1 : vfi_fd_new(f); return fd < 0 ? -1 : vgd_take(fd, path, writes); }
    if (!k && (flags & (O_WRONLY | O_RDWR | O_CREAT)) == O_RDWR && vun_side(path) != strlen(path)) {      /* a log beside a file that somebody else is changing: only the old one, and only to read */
        const int old = vun_old(path, &f);
        if (old > 0) { vfi_drop(f); errno = EACCES; }
        if (old) return -1;
    }
    if (!k && writes && vun_denied(path)) { errno = EBUSY; return -1; }      /* another thread of this program is changing it */
    if (!k && (flags & O_WRONLY) && vfi_guarded(path)) flags = (flags & ~O_WRONLY) | O_RDWR;      /* a piece of a block is written: the rest of it has to be read */
    if (!k) {                                                         /* the file first: a change that begins after the look at its journal finds it open already, as any reader before it */
        const int fd = v9_open(path, flags, mode), e = errno, old = writes ? 0 : vun_old(path, &f);
        if (!old) { errno = e; return vgd_take(fd, path, writes); }
        const int why = errno;
        if (fd >= 0) v9_close_fd(fd);
        errno = why;
        return old < 0 ? -1 : vfi_fd_new(f);
    }
    if (k < 0) { errno = writes ? EROFS : ENOENT; return -1; }
    if (writes) { vfi_drop(f); errno = EROFS; return -1; }
    return vfi_fd_new(f);
}
static int vfi_fstat(int fd, V9Stat *st);
int vfi_stat(const char *path, V9Stat *st) {
    VfiFile *f = NULL;
    int k = vfi_find(path, &f);
    const int in = k ? 0 : vcf_stat(path, st);
    if (in) {
        if (in > 0 && vgd_of_path(path)) { const int fd = vfi_open(path, O_RDONLY); if (fd < 0) return -1; const int bad = vfi_fstat(fd, st); vfi_close(fd); return bad; }
        return in < 0 ? -1 : 0;
    }
    if (!k) {
        const int bad = v9_stat(path, st), e = errno;
        if (!(k = vun_old(path, &f))) {
            if (!bad && vun_mine(path)) {                             /* its end is ours: it does not count */
                const int fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
                if (fd >= 0) { pthread_mutex_lock(&vfi_undo_mu); vun_logical(fd, st); pthread_mutex_unlock(&vfi_undo_mu); v9_close_fd(fd); }
            }
            if (!bad) vgd_stat(path, st);
            errno = e;
            return bad;
        }
        if (k < 0) return -1;
    }
    if (k < 0) { errno = ENOENT; return -1; }
    *st = f->st;
    vfi_drop(f);
    return 0;
}
static int vfi_fstat(int fd, V9Stat *st) {
    if (vgd_of(fd)) { if (vgd_st(fd, st)) return -1; vgd_shorter(st); return 0; }
    if (fd < VFI_FD0) {                                               /* always looked for: the change may be that of another program, begun after this file was opened */
        const int on = vun_open();
        if (on) pthread_mutex_lock(&vfi_undo_mu);
#ifdef _WIN32
        const __int64 at = _telli64(fd);                              /* here a read at a place moves the place where v9_read goes on: put back */
#endif
        const int bad = vun_logical(fd, st) < 0, e = errno;
#ifdef _WIN32
        if (at >= 0) _lseeki64(fd, at, SEEK_SET);
#endif
        if (on) pthread_mutex_unlock(&vfi_undo_mu);
        errno = e;
        return bad ? -1 : 0;
    }
    return vgd_st(fd, st);
}
static int vfi_dup(int fd) {
    if (fd < VFI_FD0) {
        VgdFile *g = vgd_of(fd);
        const int to = v9_dup(fd);
        if (g && to >= VGD_FDS) { v9_close_fd(to); errno = EMFILE; return -1; }
        if (g && to >= 0) { __atomic_add_fetch(&g->refs, 1, __ATOMIC_ACQ_REL); __atomic_store_n(&vgd_fd[to], g, __ATOMIC_RELEASE); }
        return to;
    }
    VfiFile *f = vfi_of(fd, 0);
    if (!f) return -1;
    pthread_mutex_lock(&vfi_mu);
    f->refs++;
    pthread_mutex_unlock(&vfi_mu);
    return vfi_fd_new(f);
}
static int vfi_close(int fd) {
    if (fd < VFI_FD0) {
        vgd_drop(fd);
        return v9_close_fd(fd);
    }
    VfiFile *f = vfi_of(fd, 1);
    if (!f) return -1;
    vfi_drop(f);
    return 0;
}
static int vun_ask(int fd, uint64_t off, uint64_t n);
static int vun_watched(int fd);
int64_t vfi_plain_pread(int fd, void *buf, size_t n, uint64_t off) { return v9_pread(fd, buf, n, off); }
static int64_t vfi_pread(int fd, void *buf, size_t n, uint64_t off) {      /* all of it, unless the file ends before */
    vfi_reason[0] = 0;
    const VgdFile *g = vgd_of(fd);
    if (g) return vgd_pread(g, fd, (uint8_t *)buf, n, off);
    if (fd < VFI_FD0) {
        if (!vun_open()) return v9_pread(fd, buf, n, off);
        if (vun_ask(fd, off, n)) return -1;
        V9Stat st;
        pthread_mutex_lock(&vfi_undo_mu);
        const int k = vun_logical(fd, &st);
        pthread_mutex_unlock(&vfi_undo_mu);
        if (k > 0) { if (off >= (uint64_t)st.st_size) return 0; if (n > (uint64_t)st.st_size - off) n = (size_t)((uint64_t)st.st_size - off); }
        return v9_pread(fd, buf, n, off);
    }
    const VfiFile *f = vfi_of(fd, 0);                                 /* the handle holds it until it is closed */
    if (!f) return -1;
    size_t have = 0;
    while (have < n) {
        const int64_t k = f->io.pread(f->io.ctx, (uint8_t *)buf + have, n - have, off + have);
        if (k < 0) { errno = EIO; return -1; }
        if (!k) break;
        have += (size_t)k;
    }
    return (int64_t)have;
}
static void *vfi_mmap(int fd, uint64_t off, size_t len) {              /* readers then ask for pieces, and get compared ones */
    if (fd < VFI_FD0 && !vgd_of(fd) && !vun_watched(fd)) return v9_mmap_ro(fd, off, len);
    if (fd >= VFI_FD0) { const VfiFile *f = vfi_of(fd, 0); if (f && f->io.map && !f->g) return f->io.map(f->io.ctx, off, len); }
    errno = ENODEV;
    return NULL;
}
static char *vfi_realpath(const char *path, char *out) {
    if (!vfi_is(path)) {
        V9Stat st;
        const char *cut = strrchr(path, '/');
#ifdef _WIN32
        const char *other = strrchr(path, '\\');
        if (other && (!cut || other > cut)) cut = other;
#endif
        if (!vcf_is(path) || vcf_stat(path, &st) != 1) return v9_realpath(path, out);
        char *dir = cut ? vfi_text(path, (size_t)(cut - path) + 1, "") : vfi_text(".", 1, ""), at[PATH_MAX], *is = v9_realpath(dir, at);      /* its folder is there, the file is in the Config.vcol of it */
        const char *name = cut ? cut + 1 : path;
        free(dir);
        if (!is) return NULL;
        const size_t n = strlen(at), slash = n && at[n - 1] != '/' && at[n - 1] != '\\', m = strlen(name);
        if (n + slash + m + 1 > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
        if (!out && !(out = (char *)malloc(n + slash + m + 1))) return NULL;
        memcpy(out, at, n); if (slash) out[n] = '/';
        memcpy(out + n + slash, name, m + 1);
        return out;
    }
    VfiFile *f = NULL;
    if (vfi_find(path, &f) != 1) { errno = ENOENT; return NULL; }
    vfi_drop(f);
    if (vfi_locked) {                                                 /* it is mounted under a name that is whole */
        const size_t n = strlen(path) + 1;
        if (n > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
        if (!out && !(out = (char *)malloc(n))) return NULL;
        memcpy(out, path, n);
        return out;
    }
    const char *m = strrchr(path, VFI_MARK);
    char *real = vfi_text(path, (size_t)(m - path), ""), *full = v9_realpath(real, out);
    free(real);
    if (!full) return NULL;
    if (!out) { char *r = vfi_text(full, strlen(full), m); free(full); return r; }      /* only where realpath takes NULL: not on Windows */
    if (strlen(out) + 34 > PATH_MAX) { errno = ENAMETOOLONG; return NULL; }
    memcpy(out + strlen(out), m, 34);
    return out;
}

/* ================================================================ 2. the journal of a change that can be taken back
 *
 * <master>.undo: 64 bytes "VUNDO1", 0 0, id 16, CRC-32 of these 24, CRC-32 of the key, a random key 32; then records: "VUNR", CRC-32 of the rest, kind u32, number of the file u32, offset u64, length u64, bytes behind it u64,
 * these bytes, zeros up to a multiple of 8. FILE: a file and its size (all ones: it was not there); BYTES: what stood there; MOVED: another file is about to take the name, the old one also has the
 * name <file>.undo-old. A record is on the disk before what it is about happens, so a last one that is not whole means that it did not happen.
 * What stands behind the head of a record is encrypted with that key (ChaCha20, the place of those bytes in the journal as the nonce), and its CRC is that of the encrypted bytes. THE COMMIT writes
 * zeros over the head: that is one sector, and with the key everything old in the journal is gone, wherever the blocks of the removed file go (not where the storage keeps old sectors: flash, snapshots).
 * A journal without a head means nothing.
 * Beside every other file of the change lies <file>.undo with "VUNPTR1", 0, the same id, CRC-32, and the name of the journal. Without that journal it means nothing: the change was finished.

 *
 * THE END. Versions of Vcol that know no journals must not take a half-changed file for a whole one. So every file that was asked for has 64 bytes more at its end while the change is open, which no
 * version can read as an end. For this program they are not there: vfi_fstat and all others count without them. They go before the commit, when the file is as it will be. */
enum { VUN_FILE = 1, VUN_BYTES = 2, VUN_MOVED = 3, VUN_HEAD = 64, VUN_REC = 40, VUN_PIECE = 1 << 20, VUN_TAIL = 64 };
static const uint8_t vun_tail[VUN_TAIL] = "VUNTAIL1 a change of this file is not finished, see <file>.undo";
typedef struct { uint64_t a, z; } VunSpan;
typedef struct {
    char *path, *full; uint64_t dev, ino, size; int moved, marked, own;      /* own: one that was asked for, not what lies beside it */
    VunSpan *s; uint32_t n, cap;
    int (*check)(void *, int, uint64_t, uint64_t); void *ctx;         /* vun_watch */
    uint64_t newdev, newino;                                          /* own: another file has the name now, this one; 0: none */
} VunFile;
struct VunChange { char *path; int fd, secret; uint64_t at, touched; uint8_t id[16], head[VUN_HEAD], *tmp; uint32_t mode; VunFile *f; uint32_t nf, *ht, nht, nnew; };      /* ht: number + 1 of a file by its inode; nht a power of two */
static VunChange *vfi_undo;                                               /* the one of this process */
static uint64_t vfi_undo_on, vfi_undo_last;                            /* its number, 0: none, to be asked without the lock; the last one that was given */

int vun_open(void) { return __atomic_load_n(&vfi_undo_on, __ATOMIC_ACQUIRE) != 0; }
/* this thread belongs to the change: the one that began it, and those that work for it. All others see what other programs see */
static int vun_member(void) { const uint64_t k = __atomic_load_n(&vfi_undo_on, __ATOMIC_ACQUIRE); return k && change_here == k; }
static VunFile *vun_by_path(const char *path, uint32_t *k);
int vun_has(const char *path) {
    uint32_t k;
    if (!vun_member()) return 0;
    pthread_mutex_lock(&vfi_undo_mu);
    const int yes = vfi_undo && vun_by_path(path, &k);
    pthread_mutex_unlock(&vfi_undo_mu);
    return yes;
}
uint64_t vun_touched(const VunChange *u) {
    pthread_mutex_lock(&vfi_undo_mu);
    const uint64_t n = u ? u->touched : 0;
    pthread_mutex_unlock(&vfi_undo_mu);
    return n;
}
static int vun_put(int fd, const void *p, uint64_t n, uint64_t at) {
    const uint8_t *q = (const uint8_t *)p;
    while (n) {
        const int64_t k = v9_pwrite(fd, q, n > 1u << 30 ? 1u << 30 : (size_t)n, at);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; if (!k) errno = ENOSPC; return -1; }
        q += k; n -= (uint64_t)k; at += (uint64_t)k;
    }
    return 0;
}
static int vun_get(int fd, void *p, uint64_t n, uint64_t at) {
    uint8_t *q = (uint8_t *)p;
    while (n) {
        const int64_t k = v9_pread(fd, q, n > 1u << 30 ? 1u << 30 : (size_t)n, at);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; if (!k) errno = EIO; return -1; }
        q += k; n -= (uint64_t)k; at += (uint64_t)k;
    }
    return 0;
}
static uint32_t vun_crc(uint32_t c, const void *p, uint64_t n) { return (uint32_t)crc32(c, (const Bytef *)p, (uInt)n); }
static int vun_logical(int fd, V9Stat *st) {                          /* -1: errno; 1: it has the end of a change, and st says how long it is without */
    uint8_t t[VUN_TAIL];
    for (int again = 0;; again++) {
        if (v9_fstat(fd, st)) return -1;
        const uint64_t n = (uint64_t)st->st_size;
        if (n < VUN_TAIL) return 0;
        const int e = errno, got = v9_pread(fd, t, VUN_TAIL, n - VUN_TAIL) == VUN_TAIL;
        errno = e;
        if (got && !memcmp(t, vun_tail, VUN_TAIL)) { st->st_size -= VUN_TAIL; return 1; }
        V9Stat now;                                                   /* it grew just now: the end stands further back */
        if (v9_fstat(fd, &now)) return -1;
        if ((uint64_t)now.st_size == n || again == 50) return 0;
    }
}
/* the end goes from `was` to `to`, before anything is written up to there. from: where the caller writes first. What was the old end and is not written over becomes zeros */
static int vun_end_on(int fd, uint64_t was, uint64_t to, uint64_t from) {
    static const uint8_t none[VUN_TAIL];
    uint64_t z = was + VUN_TAIL < to ? was + VUN_TAIL : to;
    if (from < z) z = from;
    return vun_put(fd, vun_tail, VUN_TAIL, to) || (z > was && vun_put(fd, none, z - was, was)) ? -1 : 0;
}
static int vun_end(const char *path, int on) {                        /* puts one there, or takes it away and has that on the disk. Nothing is there, or it may not be written: 0 */
    V9Stat st;
    const int fd = v9_open(path, O_RDWR | O_CLOEXEC | O_BINARY);
    if (fd < 0) return errno == ENOENT || (on && (errno == EACCES || errno == EPERM || errno == EROFS)) ? 0 : -1;
    const int has = vun_logical(fd, &st);
    int bad = has < 0;
    if (!bad && on && !has) bad = vun_put(fd, vun_tail, VUN_TAIL, (uint64_t)st.st_size) != 0;
    if (!bad && !on && has) bad = v9_ftruncate(fd, (uint64_t)st.st_size) || sys_flush(fd);
    const int e = errno;
    v9_close_fd(fd);
    errno = e;
    return bad ? -1 : 0;
}
/* n bytes of the record whose bytes begin at rec of the journal, from its byte pos on: there and back is the same. -1: errno */
static int vun_code(const uint8_t key[32], uint64_t rec, uint64_t pos, uint8_t *p, uint64_t n) {
    uint8_t iv[16] = {0}, skip[64] = {0};
    const uint32_t block = (uint32_t)(pos / 64);
    const int first = (int)(pos % 64);
    int k = 0;
    if (!n) return 0;
    memcpy(iv, &block, 4); memcpy(iv + 4, &rec, 8);                   /* the counter, then the nonce */
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int ok = c && EVP_EncryptInit_ex(c, EVP_chacha20(), NULL, key, iv) == 1 && (!first || EVP_EncryptUpdate(c, skip, &k, skip, first) == 1);
    while (ok && n) {
        const int m = n > VUN_PIECE ? VUN_PIECE : (int)n;
        ok = EVP_EncryptUpdate(c, p, &k, p, m) == 1;
        p += m; n -= (uint64_t)m;
    }
    EVP_CIPHER_CTX_free(c);
    OPENSSL_cleanse(skip, sizeof skip);
    if (!ok) errno = EIO;
    return ok ? 0 : -1;
}
static int vun_key_ok(const uint8_t h[VUN_HEAD]) { uint32_t c; memcpy(&c, h + 28, 4); return c == vun_crc(0, h + 32, 32); }
static int vun_forget(int fd) { static const uint8_t none[VUN_HEAD]; return vun_put(fd, none, VUN_HEAD, 0) || sys_flush(fd) ? -1 : 0; }
static size_t vun_dir(const char *p) {                                /* the length of its folder, with the stroke at the end */
    size_t n = strlen(p);
#ifdef _WIN32
    while (n && p[n - 1] != '/' && p[n - 1] != '\\') n--;
#else
    while (n && p[n - 1] != '/') n--;
#endif
    return n;
}
static void vun_dir_sync(const char *p) {
    const size_t n = vun_dir(p);
    char *d = n ? vfi_text(p, n, "") : vfi_text(".", 1, "");
    v9_fsync_dir(d);
    free(d);
}
static char *vun_full(const char *path) {                             /* from the root on, also of a file that is not there. NULL: errno */
    char buf[PATH_MAX], *full;
    if (v9_realpath(path, buf)) return vfi_text(buf, strlen(buf), "");
    if (errno != ENOENT) return NULL;
    const size_t n = vun_dir(path);
    char *d = n ? vfi_text(path, n, "") : vfi_text(".", 1, ""), *r = v9_realpath(d, buf);
    free(d);
    if (!r) return NULL;
    const size_t m = strlen(r);
    char *s = m && (r[m - 1] == '/' || r[m - 1] == '\\') ? vfi_text(r, m, "") : vfi_text(r, m, "/");
    full = vfi_text(s, strlen(s), path + n);
    free(s);
    return full;
}
/* names in a journal: "./name" for a file in the same folder, so that the folder can be moved */
static char *vun_name_put(const char *journal, const char *full) {
    const size_t n = vun_dir(journal);
    return n == vun_dir(full) && !memcmp(journal, full, n) ? vfi_text("./", 2, full + n) : vfi_text(full, strlen(full), "");
}
static char *vun_name_get(const char *journal, const char *p, size_t n) {
    char *name = (char *)malloc(n + 1), *r = name;
    if (!name) return NULL;
    memcpy(name, p, n); name[n] = 0;
    if (strlen(name) != n || !n) { free(name); return NULL; }
    if (name[0] == '.' && name[1] == '/') {
        if (vun_dir(name + 2)) { free(name); return NULL; }           /* only a name, no way out of the folder */
        r = vfi_text(journal, vun_dir(journal), name + 2);
        free(name);
    }
    return r;
}
static int vun_rec(VunChange *u, uint32_t kind, uint32_t file, uint64_t off, uint64_t len, const void *p, uint64_t n) {
    static const uint8_t none[8];
    uint8_t h[VUN_REC] = {'V', 'U', 'N', 'R'};
    const uint64_t pad = (8 - n % 8) % 8;
    if (n) {
        if (n > VUN_PIECE) { errno = EINVAL; return -1; }
        if (!u->tmp && !(u->tmp = (uint8_t *)malloc(VUN_PIECE))) { errno = ENOMEM; return -1; }
        memcpy(u->tmp, p, (size_t)n);
        if (vun_code(u->head + 32, u->at + VUN_REC, 0, u->tmp, n)) return -1;
        p = u->tmp;
    }
    memcpy(h + 8, &kind, 4); memcpy(h + 12, &file, 4); memcpy(h + 16, &off, 8); memcpy(h + 24, &len, 8); memcpy(h + 32, &n, 8);
    const uint32_t c = vun_crc(vun_crc(0, h + 8, VUN_REC - 8), p, n);
    memcpy(h + 4, &c, 4);
    if (vun_put(u->fd, h, sizeof h, u->at) || vun_put(u->fd, p, n, u->at + sizeof h) || vun_put(u->fd, none, pad, u->at + sizeof h + n)) return -1;
    u->at += sizeof h + n + pad;
    return 0;
}
/* ---- the hooks. All with vfi_undo_mu held */
static uint32_t vun_slot(uint64_t dev, uint64_t ino, uint32_t n) { return (uint32_t)((ino ^ dev << 32) * 0x9E3779B97F4A7C15ull >> 32) & (n - 1); }
static int vun_table(VunChange *u) {                                  /* all files in it once more, when it is half full. -1: no memory */
    if (u->nht && 2 * u->nf < u->nht) return 0;
    const uint32_t n = u->nht ? 2 * u->nht : 64;
    uint32_t *t = (uint32_t *)calloc(n, sizeof *t);
    if (!t) return -1;
    for (uint32_t k = 0; k < u->nf; k++) { uint32_t q = vun_slot(u->f[k].dev, u->f[k].ino, n); while (t[q]) q = (q + 1) & (n - 1); t[q] = k + 1; }
    free(u->ht);
    u->ht = t; u->nht = n;
    return 0;
}
static VunFile *vun_by_fd(int fd, uint32_t *k) {
    V9Stat st;
    if (!vfi_undo->nht || v9_fstat(fd, &st)) return NULL;
    for (uint32_t q = vun_slot((uint64_t)st.st_dev, (uint64_t)st.st_ino, vfi_undo->nht); vfi_undo->ht[q]; q = (q + 1) & (vfi_undo->nht - 1)) {
        VunFile *f = &vfi_undo->f[*k = vfi_undo->ht[q] - 1];
        if (!f->moved && f->size != UINT64_MAX && f->ino == (uint64_t)st.st_ino && f->dev == (uint64_t)st.st_dev) return f;
    }
    return NULL;
}
static VunFile *vun_by_path(const char *path, uint32_t *k) {
    V9Stat st;
    const int there = !v9_stat(path, &st);
    char *full = vun_full(path);
    VunFile *g = NULL;
    for (*k = 0; *k < vfi_undo->nf; ++*k) {
        VunFile *f = &vfi_undo->f[*k];
        if (!strcmp(f->path, path) || !strcmp(f->full, path) || (full && !strcmp(f->full, full)) || (there && !f->moved && f->size != UINT64_MAX && f->ino == (uint64_t)st.st_ino && f->dev == (uint64_t)st.st_dev)) { g = f; break; }
    }
    free(full);
    return g;
}
/* a write to a file that has taken the name of one with own: it is a change of that one too */
static void vun_newer(int fd) {
    V9Stat st;
    if (!vfi_undo || !vfi_undo->nnew || v9_fstat(fd, &st)) return;
    for (uint32_t k = 0; k < vfi_undo->nf; k++) if (vfi_undo->f[k].newino && vfi_undo->f[k].newino == (uint64_t)st.st_ino && vfi_undo->f[k].newdev == (uint64_t)st.st_dev) { vfi_undo->touched++; return; }
}
/* ---- a watched file: what is read of it, or written over, is compared before */
static int vun_ask(int fd, uint64_t off, uint64_t n) {
    if (!vun_open() || !n) return 0;
    uint32_t k;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo ? vun_by_fd(fd, &k) : NULL;
    int (*check)(void *, int, uint64_t, uint64_t) = f ? f->check : NULL;
    void *ctx = f ? f->ctx : NULL;
    pthread_mutex_unlock(&vfi_undo_mu);                               /* several threads read at once */
    if (!check || !check(ctx, fd, off, n)) return 0;
    errno = EIO;
    return -1;
}
static int vun_watched(int fd) {
    if (!vun_open()) return 0;
    uint32_t k;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo ? vun_by_fd(fd, &k) : NULL;
    const int on = f && f->check;
    pthread_mutex_unlock(&vfi_undo_mu);
    return on;
}
int vun_watch(VunChange *u, const char *path, int (*check)(void *, int, uint64_t, uint64_t), void *ctx) {
    uint32_t k;
    pthread_mutex_lock(&vfi_undo_mu);
    VunFile *f = u && u == vfi_undo ? vun_by_path(path, &k) : NULL;
    if (f) { f->check = check; f->ctx = ctx; }
    pthread_mutex_unlock(&vfi_undo_mu);
    return f ? 0 : -1;
}
int vun_dirty(VunChange *u, const char *path, uint64_t piece, uint8_t *dirty, uint64_t n) {
    uint32_t k;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo && (u ? u == vfi_undo : vun_member()) ? vun_by_path(path, &k) : NULL;
    const int other = !f || f->moved || f->size == UINT64_MAX;
    for (uint32_t q = 0; !other && q < f->n; q++) for (uint64_t j = f->s[q].a / piece; j < n && j * piece < f->s[q].z; j++) dirty[j] = 1;
    pthread_mutex_unlock(&vfi_undo_mu);
    return other;
}
/* what stands at a .. z of the old file goes into the journal, unless it is there already */
static int vun_save(int fd, VunFile *f, uint32_t k, uint64_t a, uint64_t z) {
    uint8_t *b = NULL;
    int bad = 0, wrote = 0, rd = -1;                                  /* rd: for a descriptor that can only write, as that of a mark (utils/os/os.c) */
    if (z > f->size) z = f->size;
    for (uint64_t at = a; at < z && !bad;) {
        uint64_t stop = z;
        int have = 0;
        for (uint32_t q = 0; q < f->n; q++) {
            if (f->s[q].a <= at && at < f->s[q].z) { at = f->s[q].z; have = 1; break; }
            if (f->s[q].a > at && f->s[q].a < stop) stop = f->s[q].a;
        }
        if (have) continue;
        const uint64_t n = stop - at < VUN_PIECE ? stop - at : VUN_PIECE;
        if (!b && !(b = (uint8_t *)malloc(VUN_PIECE))) { if (rd >= 0) v9_close_fd(rd); errno = ENOMEM; return -1; }
        bad = vun_get(rd >= 0 ? rd : fd, b, n, at);
        if (bad && errno == EBADF && rd < 0 && (rd = v9_open(f->full, (O_RDONLY | O_CLOEXEC) | O_BINARY)) >= 0) bad = vun_get(rd, b, n, at);
        bad = bad || vun_rec(vfi_undo, VUN_BYTES, k, at, n, b, n);
        if (bad) break;
        wrote = 1;
        uint32_t q = 0;
        while (q < f->n && f->s[q].z != at) q++;
        if (q < f->n) f->s[q].z = at + n;
        else {
            if (f->n == f->cap) { VunSpan *s = (VunSpan *)realloc(f->s, (size_t)(f->cap * 2 + 16) * sizeof *s); if (!s) { bad = 1; errno = ENOMEM; break; } f->s = s; f->cap = f->cap * 2 + 16; }
            f->s[f->n++] = (VunSpan){at, at + n};
        }
        at += n;
    }
    if (!bad && wrote) bad = sys_flush(vfi_undo->fd) != 0;
    const int e = errno;
    if (rd >= 0) v9_close_fd(rd);
    free(b);
    errno = e;
    return bad ? -1 : 0;
}
static int vun_moves(VunFile *f, uint32_t k) {                        /* the name is about to go to another file, or to none */
    if (f->moved || f->size == UINT64_MAX) return 0;
    char *old = vfi_text(f->full, strlen(f->full), ".undo-old");
    v9_unlink(old);
    const int bad = v9_link(f->full, old) || vun_rec(vfi_undo, VUN_MOVED, k, 0, 0, "", 0) || sys_flush(vfi_undo->fd);
    const int e = errno;
    if (!bad) f->moved = 1;
    free(old);
    errno = e;
    return bad ? -1 : 0;
}
static int64_t vfi_pwrite(int fd, const void *buf, size_t n, uint64_t off) {
    const VgdFile *g = vgd_of(fd);
    if (g) return vgd_pwrite(g, fd, (const uint8_t *)buf, n, off);
    if (fd >= VFI_FD0) return vgd_wr(fd, buf, n, off);
    if (!vun_open()) return v9_pwrite(fd, buf, n, off);
    uint32_t k;
    int bad = 0;
    pthread_mutex_lock(&vfi_undo_mu);
    VunFile *f = vfi_undo ? vun_by_fd(fd, &k) : NULL;
    if (f && n) { bad = off < f->size && ((f->check && f->check(f->ctx, fd, off, n)) || vun_save(fd, f, k, off, off + n)); vfi_undo->touched += f->own; if (bad && !errno) errno = EIO; }
    else if (n) vun_newer(fd);
    V9Stat st;
    if (!bad && n && vun_logical(fd, &st) == 1 && off + n > (uint64_t)st.st_size) bad = vun_end_on(fd, (uint64_t)st.st_size, off + n, off);
    const int e = errno;
    pthread_mutex_unlock(&vfi_undo_mu);
    if (bad) { errno = e; return -1; }
    return v9_pwrite(fd, buf, n, off);
}
static int vfi_ftruncate(int fd, uint64_t size) {
    const VgdFile *g = vgd_of(fd);
    if (g) return vgd_ftruncate(g, fd, size);
    if (fd >= VFI_FD0) return vgd_tr(fd, size);
    if (!vun_open()) return v9_ftruncate(fd, size);
    uint32_t k;
    V9Stat st;
    int bad = 0;
    pthread_mutex_lock(&vfi_undo_mu);
    VunFile *f = vfi_undo ? vun_by_fd(fd, &k) : NULL;
    const int has = vun_logical(fd, &st);
    const uint64_t was = has < 0 ? size : (uint64_t)st.st_size;
    if (f && (has < 0 || was != size)) {
        bad = size < f->size && ((f->check && f->check(f->ctx, fd, size, f->size - size)) || vun_save(fd, f, k, size, f->size));
        vfi_undo->touched += f->own;
    } else if (!f) vun_newer(fd);
    if (!bad && has == 1 && size > was) bad = vun_end_on(fd, was, size, size) != 0;
    if (!bad && has == 1 && size < was) bad = vun_put(fd, vun_tail, VUN_TAIL, size) || v9_ftruncate(fd, size + VUN_TAIL);      /* the new end first: there is one all the time */
    const int e = errno;
    pthread_mutex_unlock(&vfi_undo_mu);
    if (bad) { errno = e; return -1; }
    return has == 1 ? 0 : v9_ftruncate(fd, size);
}
static int vfi_fsync(int fd) {
    if (fd < VFI_FD0) return v9_fsync(fd);
    const VfiFile *f = vfi_of(fd, 0);
    return !f ? -1 : f->io.sync ? f->io.sync(f->io.ctx) : 0;
}
static int vfi_rename(const char *from, const char *to) {
    if (vfi_is(from) || vfi_is(to)) { errno = EROFS; return -1; }
    if (name_gate(to)) return -1;
    const int in = vcf_rename(from, to);
    if (in) return in < 0 ? -1 : 0;
    int bad = 0, e = 0;
    if (vun_open()) {
        pthread_mutex_lock(&vfi_undo_mu);
        for (int q = 1; q >= 0 && !bad && vfi_undo; q--) {            /* a file that goes loses its end, one that takes the name gets it */
            uint32_t k;
            VunFile *f = vun_by_path(q ? from : to, &k);
            if (!f) continue;
            bad = vun_moves(f, k) || (f->own && vun_end(from, !q));
            e = errno;
            vfi_undo->touched += f->own;
        }
        pthread_mutex_unlock(&vfi_undo_mu);
    }
    if (bad) { errno = e; return -1; }
    if (v9_rename_replace(from, to)) return -1;
    if (vun_open()) {
        uint32_t k;
        V9Stat st;
        pthread_mutex_lock(&vfi_undo_mu);
        VunFile *f = vfi_undo && !v9_stat(to, &st) ? vun_by_path(to, &k) : NULL;
        if (f && f->own) { vfi_undo->nnew += !f->newino; f->newino = (uint64_t)st.st_ino; f->newdev = (uint64_t)st.st_dev; }
        pthread_mutex_unlock(&vfi_undo_mu);
    }
    return 0;
}
static int vfi_link(const char *from, const char *to) { const int in = name_gate(to) ? -1 : vcf_link(from, to); return in < 0 ? -1 : in ? 0 : v9_link(from, to); }
static FILE *vfi_fopen(const char *path, const char *mode) { return *mode != 'r' && name_gate(path) ? NULL : v9_fopen(path, mode); }
static int vfi_unlink(const char *path) {
    if (vfi_is(path)) { errno = EROFS; return -1; }
    const int in = vcf_unlink(path);
    if (in) return in < 0 ? -1 : 0;
    int bad = 0, e = 0;
    if (vun_open()) {
        uint32_t k;
        V9Stat st;
        pthread_mutex_lock(&vfi_undo_mu);
        VunFile *f = vfi_undo && !v9_stat(path, &st) ? vun_by_path(path, &k) : NULL;
        if (f) { bad = vun_moves(f, k); e = errno; vfi_undo->touched += f->own; }
        pthread_mutex_unlock(&vfi_undo_mu);
    }
    if (bad) { errno = e; return -1; }
    return v9_unlink(path);
}

/* <file>.undo; of a table: beside its file; of a link: beside what it points to */
static char *vun_beside(const char *path) {
    char *f = vfi_text(path, strcspn(path, "\x1f"), ""), *p = NULL;
#ifndef _WIN32
    char to[8];
    if (readlink(f, to, sizeof to) >= 0) { char *full = vun_full(f); if (full) p = vfi_text(full, strlen(full), ".undo"); free(full); }
#endif
    if (!p) p = vfi_text(f, strlen(f), ".undo");
    free(f);
    return p;
}

/* ---- taking back, from what the journal on the disk says: the same way for a program that lives and for one that died */
/* A file that grew is not cut where it stands when there is room for a second one: other programs may have mapped what was appended, and they would crash. Then *fd is a new file with the
 * first `size` bytes, which takes the name when all is right. No room, or not allowed: the file itself, as before */
static void vun_apart(const char *path, uint64_t size, int *fd, char **fresh, uint8_t *b) {
    V9Stat st;
    if (v9_fstat(*fd, &st) || (uint64_t)st.st_size <= size + VUN_TAIL || size < 4096) return;      /* a file with a lock is small and stays the one it is */
    char *p = vfi_text(path, strlen(path), ".undo-new");
    v9_unlink(p);
    const int to = v9_open(p, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, (int)(st.st_mode & 0777));
    int bad = to < 0;
    for (uint64_t at = 0; at < size && !bad;) {
        const uint64_t n = size - at < VUN_PIECE ? size - at : VUN_PIECE;
        bad = vun_get(*fd, b, n, at) || vun_put(to, b, n, at);
        at += n;
    }
    if (bad) { if (to >= 0) { v9_close_fd(to); v9_unlink(p); } free(p); return; }
    v9_close_fd(*fd);
    *fd = to; *fresh = p;
}
static int vun_back(int fd, const char *journal, char *err, size_t errlen) {
    typedef struct { char *path, *fresh; uint64_t size; int moved, fd; } Old;
    Old *o = NULL;
    uint32_t n = 0;
    uint8_t h[VUN_REC], head[VUN_HEAD], *b = (uint8_t *)malloc(VUN_PIECE + 8);
    int rc = b ? VU_OK : vfi_say(err, errlen, VU_E_OTHER, "out of memory");
    V9Stat st;
    if (!rc && vun_get(fd, head, sizeof head, 0)) rc = vfi_sys(err, errlen, journal);
    if (!rc && !vun_key_ok(head)) rc = vfi_say(err, errlen, VU_E_CORRUPT, "%s: its key is damaged: nothing was taken back", journal);
    if (!rc && v9_fstat(fd, &st)) rc = vfi_sys(err, errlen, journal);
    for (int pass = 0; pass < 2 && !rc; pass++) {
        for (uint64_t at = VUN_HEAD; !rc && at + VUN_REC <= (uint64_t)st.st_size;) {
            uint32_t c, kind, k;
            uint64_t off, len, more;
            if (vun_get(fd, h, sizeof h, at)) { rc = vfi_sys(err, errlen, journal); break; }
            memcpy(&c, h + 4, 4); memcpy(&kind, h + 8, 4); memcpy(&k, h + 12, 4); memcpy(&off, h + 16, 8); memcpy(&len, h + 24, 8); memcpy(&more, h + 32, 8);
            if (memcmp(h, "VUNR", 4) || more > VUN_PIECE || more > (uint64_t)st.st_size - at - VUN_REC) break;      /* the last one was not finished: what it is about did not happen */
            if (vun_get(fd, b, more, at + VUN_REC)) { rc = vfi_sys(err, errlen, journal); break; }
            if (c != vun_crc(vun_crc(0, h + 8, VUN_REC - 8), b, more)) break;
            if (vun_code(head + 32, at + VUN_REC, 0, b, more)) { rc = vfi_sys(err, errlen, journal); break; }
            if (kind == VUN_FILE && !pass) {
                Old *g = (Old *)realloc(o, ((size_t)n + 1) * sizeof *g);
                char *name = g ? vun_name_get(journal, (const char *)b, (size_t)more) : NULL;
                if (g) o = g;
                if (!name || k != n) { free(name); rc = vfi_say(err, errlen, VU_E_CORRUPT, "%s: a record that makes no sense: nothing was taken back", journal); break; }
                o[n++] = (Old){name, NULL, off, 0, -1};
            } else if (kind != VUN_FILE && k >= n) rc = vfi_say(err, errlen, VU_E_CORRUPT, "%s: a record that makes no sense", journal);
            else if (kind == VUN_MOVED && !pass) o[k].moved = 1;
            else if (kind == VUN_BYTES && pass) {
                if (o[k].fd < 0 || off > o[k].size || len != more || len > o[k].size - off) rc = vfi_say(err, errlen, VU_E_CORRUPT, "%s: a record that makes no sense", journal);
                else if (vun_put(o[k].fd, b, len, off)) rc = vfi_sys(err, errlen, o[k].path);
            }
            at += VUN_REC + (more + 7) / 8 * 8;
        }
        for (uint32_t k = 0; !pass && k < n && !rc; k++) {            /* the old files get their names back */
            char *old = vfi_text(o[k].path, strlen(o[k].path), ".undo-old");
            if (o[k].size == UINT64_MAX) { if (v9_unlink(o[k].path) && errno != ENOENT) rc = vfi_sys(err, errlen, o[k].path); }
            else {
                if (o[k].moved && !v9_stat(old, &(V9Stat){0})) { if (v9_rename_replace(old, o[k].path)) rc = vfi_sys(err, errlen, o[k].path); else v9_unlink(old); }      /* two names of one file: rename leaves both */
                if (!rc && (o[k].fd = v9_open(o[k].path, O_RDWR | O_CLOEXEC | O_BINARY)) < 0) rc = vfi_sys(err, errlen, o[k].path);
                if (!rc) vun_apart(o[k].path, o[k].size, &o[k].fd, &o[k].fresh, b);
            }
            free(old);
        }
    }
    for (uint32_t k = 0; k < n; k++) {
        if (o[k].fd >= 0) {
            if (!rc && (v9_ftruncate(o[k].fd, o[k].size) || sys_flush(o[k].fd))) rc = vfi_sys(err, errlen, o[k].path);
            v9_close_fd(o[k].fd);
        }
        if (o[k].fresh) { if (!rc && v9_rename_replace(o[k].fresh, o[k].path)) rc = vfi_sys(err, errlen, o[k].path); if (rc) v9_unlink(o[k].fresh); }
        if (!rc) vun_dir_sync(o[k].path);
    }
    OPENSSL_cleanse(head, sizeof head);
    if (!rc) {                                                        /* the journal goes first: without it the others mean nothing */
        (void)vun_forget(fd);
        if (v9_unlink(journal)) rc = vfi_sys(err, errlen, journal);
        vun_dir_sync(journal);
        for (uint32_t k = 0; k < n && !rc; k++) { char *p = vfi_text(o[k].path, strlen(o[k].path), ".undo"); if (strcmp(p, journal)) v9_unlink(p); free(p); }
    }
    for (uint32_t k = 0; k < n; k++) { free(o[k].path); free(o[k].fresh); }
    free(o); free(b);
    return rc;
}
static int vun_mend_at(const char *path, int depth, const uint8_t *id, char *err, size_t errlen) {      /* path: a file with .undo at its end, or one that such a file names; id: which it must have */
    uint8_t h[VUN_HEAD] = {0};
    V9Stat st, now;
    int fd = v9_open(path, O_RDWR | O_CLOEXEC | O_BINARY), rc = VU_OK;
    if (fd < 0) return errno == ENOENT ? 0 : vfi_say(err, errlen, VU_E_BUSY, "%s: a change was not finished, and this journal of it cannot be opened: %s", path, sys_strerror(errno));
    if (VCOL_FLOCK(fd, 1, "undo")) { v9_close_fd(fd); return vfi_say(err, errlen, VU_E_BUSY, "%s: another writer is changing this file", path); }
    if (v9_fstat(fd, &st) || v9_stat(path, &now) || st.st_ino != now.st_ino) goto done;      /* finished meanwhile */
    const int whole = (uint64_t)st.st_size >= VUN_HEAD && !vun_get(fd, h, sizeof h, 0);
    uint32_t c;
    memcpy(&c, h + 24, 4);
    if (!whole || c != vun_crc(0, h, 24)) {                           /* it died before the first change */
        if (!id && v9_unlink(path)) rc = vfi_sys(err, errlen, path);
        goto done;
    }
    if (id && memcmp(h + 8, id, 16)) goto done;                       /* the journal of a later change */
    if (!memcmp(h, "VUNDO1\0\0", 8)) { rc = vun_back(fd, path, err, errlen); if (!rc) rc = 1; }
    else if (!memcmp(h, "VUNPTR1\0", 8) && !depth) {
        uint32_t n;
        memcpy(&n, h + 28, 4);
        char *b = n && n < 65536 && (uint64_t)st.st_size >= VUN_HEAD + (uint64_t)n ? (char *)malloc(n) : NULL;
        char *to = b && !vun_get(fd, b, n, VUN_HEAD) ? vun_name_get(path, b, n) : NULL;
        free(b);
        VCOL_FUNLOCK(fd); v9_close_fd(fd);
        if (to) rc = vun_mend_at(to, 1, h + 8, err, errlen);
        free(to);
        if (rc >= 0 && v9_unlink(path) && errno != ENOENT) rc = vfi_sys(err, errlen, path);
        return rc;
    } else rc = vfi_say(err, errlen, VU_E_CORRUPT, "%s: this is no journal of a change", path);
done:
    VCOL_FUNLOCK(fd);
    v9_close_fd(fd);
    return rc;
}
int vun_mend(const char *path, char *err, size_t errlen) {
    if (!path || vfi_is(path)) return 0;
    char *full = vun_beside(path);
    V9Stat st;
    int rc = 0, mine = 0;
    if (!v9_stat(full, &st)) {
        if (vun_open()) {
            char *f = vfi_text(path, strcspn(path, "\x1f"), "");
            uint32_t k;
            pthread_mutex_lock(&vfi_undo_mu);
            mine = vfi_undo && vun_by_path(f, &k);
            pthread_mutex_unlock(&vfi_undo_mu);
            free(f);
            if (mine && !vun_member()) rc = vfi_say(err, errlen, VU_E_BUSY, "%s: another thread of this program is changing this file", path);
        }
        if (!mine) rc = vun_mend_at(full, 0, NULL, err, errlen);
    }
    free(full);
    return rc;
}

/* ---- the change */
static void vun_free(VunChange *u) {
    if (!u) return;
    for (uint32_t k = 0; k < u->nf; k++) { free(u->f[k].path); free(u->f[k].full); free(u->f[k].s); }
    free(u->ht);
    if (u->fd >= 0) { VCOL_FUNLOCK(u->fd); v9_close_fd(u->fd); }
    OPENSSL_cleanse(u->head, sizeof u->head);
    if (u->tmp) OPENSSL_cleanse(u->tmp, VUN_PIECE);
    free(u->tmp); free(u->f); free(u->path); free(u);
}
/* who may read all files of the change may read the journal, for they need it to see the old state; nobody else */
static void vun_mode(VunChange *u, const V9Stat *st) {
#ifndef _WIN32
    const uint32_t m = u->mode & (uint32_t)st->st_mode & (st->st_gid == getegid() ? 0444u : 0404u);      /* the journal belongs to this group, not to the one of the file */
    if (m != u->mode && !fchmod(u->fd, (mode_t)(m | 0600))) u->mode = m;
#else
    (void)u; (void)st;
#endif
}
int vun_begin(const char *master, VunChange **out, char *err, size_t errlen) {
    *out = NULL;
    int rc = name_change(master, err, errlen);
    if (rc) return rc;
    rc = vun_mend(master, err, errlen);
    if (rc < 0) return rc;
    char *full = vun_full(master);
    if (!full) return vfi_sys(err, errlen, master);
    VunChange *u = (VunChange *)calloc(1, sizeof *u);
    if (!u) { free(full); return vfi_say(err, errlen, VU_E_OTHER, "out of memory"); }
    uint8_t h[VUN_HEAD] = "VUNDO1";
    u->fd = -1; u->path = vfi_text(full, strlen(full), ".undo"); u->at = VUN_HEAD; u->mode = 0777;
    free(full);
    rc = v9_random_bytes(u->id, 16) || v9_random_bytes(h + 32, 32) ? vfi_say(err, errlen, VU_E_OTHER, "the system gives no random numbers") : VU_OK;
    if (!rc && (u->fd = v9_open(u->path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600)) < 0) rc = V9_EXCL_BUSY(errno) ? vfi_say(err, errlen, VU_E_BUSY, "%s: another writer is changing this file", master) : vfi_sys(err, errlen, u->path);
    if (rc) { free(u->path); free(u); return rc; }
    memcpy(h + 8, u->id, 16);
    const uint32_t c = vun_crc(0, h, 24), ck = vun_crc(0, h + 32, 32);
    memcpy(h + 24, &c, 4); memcpy(h + 28, &ck, 4);
    memcpy(u->head, h, sizeof h);
    OPENSSL_cleanse(h, sizeof h);
    if (VCOL_FLOCK(u->fd, 1, "undo")) rc = vfi_say(err, errlen, VU_E_BUSY, "%s: another writer is changing this file", master);
    else if (vun_put(u->fd, u->head, VUN_HEAD, 0) || sys_flush(u->fd)) rc = vfi_sys(err, errlen, u->path);
    if (!rc) {
        vun_dir_sync(u->path);
        pthread_mutex_lock(&vfi_undo_mu);
        if (vfi_undo) rc = vfi_say(err, errlen, VU_E_BUSY, "%s: this program is changing another sealed file: one at a time", master);
        else { vfi_undo = u; change_here = ++vfi_undo_last; __atomic_store_n(&vfi_undo_on, vfi_undo_last, __ATOMIC_RELEASE); }
        pthread_mutex_unlock(&vfi_undo_mu);
    }
    if (rc) { v9_unlink(u->path); vun_free(u); return rc; }
    *out = u;
    return VU_OK;
}
int vun_file(VunChange *u, const char *path, int own, char *err, size_t errlen) {
    uint32_t k;
    V9Stat st;
    pthread_mutex_lock(&vfi_undo_mu);
    const int known = vun_by_path(path, &k) != NULL;
    pthread_mutex_unlock(&vfi_undo_mu);
    if (known) return VU_OK;
    if (vfi_guarded(path) && vfi_protected(path, NULL) == 1) { errno = ENOTSUP; return vfi_sys(err, errlen, path); }      /* the journal knows places on the disk, and those are others here */
    VunFile f;
    memset(&f, 0, sizeof f);
    const int there = !v9_stat(path, &st);
    if (!there && errno != ENOENT) return vfi_sys(err, errlen, path);
    if (!(f.full = vun_full(path))) return vfi_sys(err, errlen, path);
    f.own = own != 0; f.path = vfi_text(path, strlen(path), ""); f.size = there ? (uint64_t)st.st_size : UINT64_MAX; f.ino = there ? (uint64_t)st.st_ino : 0; f.dev = there ? (uint64_t)st.st_dev : 0;
    char *mark = vfi_text(f.full, strlen(f.full), ".undo"), *name = vun_name_put(u->path, f.full);
    int rc = VU_OK;
    if (own && there && strcmp(mark, u->path)) {                      /* who opens this file alone finds the journal */
        char *to = vun_name_put(mark, u->path);
        uint8_t h[VUN_HEAD] = "VUNPTR1";
        const uint32_t n = (uint32_t)strlen(to);
        rc = vun_mend_at(mark, 0, NULL, err, errlen);
        if (rc > 0) rc = vfi_say(err, errlen, VU_E_CONFLICT, "%s: an unfinished change of it was taken back just now: begin again", path);
        int fd = rc ? -1 : v9_open(mark, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, (int)(st.st_mode & 0444) | 0600);
        memcpy(h + 8, u->id, 16);
        const uint32_t c = vun_crc(0, h, 24);
        memcpy(h + 24, &c, 4); memcpy(h + 28, &n, 4);
        if (!rc && (fd < 0 || vun_put(fd, h, sizeof h, 0) || vun_put(fd, to, n, sizeof h) || sys_flush(fd))) rc = vfi_sys(err, errlen, mark);
        if (fd >= 0) { v9_close_fd(fd); if (rc) v9_unlink(mark); else { f.marked = 1; vun_dir_sync(mark); } }
        free(to);
    }
    pthread_mutex_lock(&vfi_undo_mu);
    if (!rc && there) vun_mode(u, &st);
    VunFile *g = rc ? NULL : (VunFile *)realloc(u->f, ((size_t)u->nf + 1) * sizeof *g);
    if (!rc && !g) rc = vfi_say(err, errlen, VU_E_OTHER, "out of memory");
    if (g) u->f = g;
    if (!rc && (vun_rec(u, VUN_FILE, u->nf, f.size, 0, name, strlen(name)) || sys_flush(u->fd))) rc = vfi_sys(err, errlen, u->path);
    if (!rc && vun_table(u)) rc = vfi_say(err, errlen, VU_E_OTHER, "out of memory");
    if (!rc) {
        u->f[u->nf++] = f;
        uint32_t q = vun_slot(f.dev, f.ino, u->nht);
        while (u->ht[q]) q = (q + 1) & (u->nht - 1);
        u->ht[q] = u->nf;
    }
    pthread_mutex_unlock(&vfi_undo_mu);
    if (rc) { if (f.marked) v9_unlink(mark); free(f.path); free(f.full); }
    else if (own && there) {                                          /* the journal knows its size by now */
        pthread_mutex_lock(&vfi_undo_mu);
        if (vun_end(path, 1)) rc = vfi_sys(err, errlen, path);
        pthread_mutex_unlock(&vfi_undo_mu);
    }
    free(mark); free(name);
    return rc;
}
void vun_secret(void) {
    pthread_mutex_lock(&vfi_undo_mu);
    if (vfi_undo && vun_member()) vfi_undo->secret = 1;
    pthread_mutex_unlock(&vfi_undo_mu);
}
static int vun_mine(const char *path) {                               /* this thread is changing it: it has an end that does not count */
    uint32_t k;
    if (!vun_member()) return 0;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo ? vun_by_path(path, &k) : NULL;
    const int yes = f && f->own;
    pthread_mutex_unlock(&vfi_undo_mu);
    return yes;
}
static int vun_denied(const char *path) {
    uint32_t k;
    if (!vun_open() || vun_member()) return 0;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo ? vun_by_path(path, &k) : NULL;
    const int no = f && f->own;
    pthread_mutex_unlock(&vfi_undo_mu);
    return no;
}
/* a file that lost its name has bytes that nobody is to find on the free blocks. Somebody who still reads it is not disturbed: then they stay */
static int vun_blank(const char *path) {
    V9Stat st;
    if (v9_stat(path, &st)) return errno == ENOENT ? 0 : -1;
    if (sys_alone(path) != 1) return -1;
    const int fd = v9_open(path, O_RDWR | O_CLOEXEC | O_BINARY);
    uint8_t *b = (uint8_t *)calloc(1, VUN_PIECE);
    int bad = fd < 0 || !b;
    for (uint64_t at = 0; at < (uint64_t)st.st_size && !bad;) {
        const uint64_t n = (uint64_t)st.st_size - at < VUN_PIECE ? (uint64_t)st.st_size - at : VUN_PIECE;
        bad = vun_put(fd, b, n, at);
        at += n;
    }
    bad = bad || sys_flush(fd);
    if (fd >= 0) v9_close_fd(fd);
    free(b);
    return bad ? -1 : 0;
}
static void vun_off(void) {
    pthread_mutex_lock(&vfi_undo_mu);
    vfi_undo = NULL;
    __atomic_store_n(&vfi_undo_on, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&vfi_undo_mu);
}
int vun_commit(VunChange *u, char *err, size_t errlen) {
    if (!u) return VU_OK;
    int rc = VU_OK;
    pthread_mutex_lock(&vfi_undo_mu);
    for (uint32_t k = 0; k < u->nf && !rc; k++) if (u->f[k].own && vun_end(u->f[k].full, 0)) rc = vfi_sys(err, errlen, u->f[k].full);
    pthread_mutex_unlock(&vfi_undo_mu);
    if (!rc && vun_forget(u->fd)) {                                   /* THE COMMIT: from here on nobody takes anything back */
        rc = vfi_sys(err, errlen, u->path);
        (void)vun_put(u->fd, u->head, VUN_HEAD, 0);                   /* it did not happen: the key is needed once more */
    }
    if (rc) { char e[300]; vun_rollback(u, e, sizeof e); return rc; }
    v9_unlink(u->path);                                               /* one that stays means nothing, and the next change takes it away */
    vun_dir_sync(u->path);
    vun_off();
    for (uint32_t k = 0; k < u->nf; k++) {
        if (u->f[k].marked) { char *p = vfi_text(u->f[k].full, strlen(u->f[k].full), ".undo"); v9_unlink(p); free(p); }
        if (u->f[k].moved) {
            char *p = vfi_text(u->f[k].full, strlen(u->f[k].full), ".undo-old");
            if (u->secret && u->f[k].own && vun_blank(p)) VCOL_LOG_WARN(VCOL_SUB_SEAL, "%s: another program still reads the old file, or the system does not say: its bytes stay on free blocks of the disk until something is written over them", u->f[k].full);
            v9_unlink(p); free(p);
        }
    }
    vun_free(u);
    return rc;
}
int vun_rollback(VunChange *u, char *err, size_t errlen) {
    if (!u) return VU_OK;
    vun_off();
    const int rc = vun_back(u->fd, u->path, err, errlen);             /* when it fails the journal stays, and the next one who opens the file tries again */
    vun_free(u);
    return rc;
}

/* ================================================================ 3. the state before a change, for who reads only
 *
 * The writer puts the old bytes into the journal, on the disk, before it writes over them. So who first reads the file, and then finds nothing about that place in the journal, has read the old
 * bytes; else they are in the journal. A name that went to another file: the old one still has <file>.undo-old. When the change ends the journal loses its key and its name, but whoever holds both goes on
 * reading: nothing is added to it any more, and what it does not have was not changed. After that such a reader is like every other one that opened the file before a change. */

typedef struct { uint64_t a, z, at; } VunOldSpan;                      /* a .. z of the old file stand at `at` in the journal */
typedef struct {
    int fd, jfd, moved; char *journal, *full;
    uint64_t size, at; uint32_t no;                                   /* the old size; how far the journal was read; its number there, UINT32_MAX: it is not in it */
    uint8_t key[32];
    pthread_mutex_t mu; VunOldSpan *s; uint64_t n, cap;               /* in rising order */
} VunOld;
static void vun_old_free(void *ctx) {
    VunOld *o = (VunOld *)ctx;
    if (o->fd >= 0) v9_close_fd(o->fd);
    if (o->jfd >= 0) v9_close_fd(o->jfd);
    pthread_mutex_destroy(&o->mu);
    OPENSSL_cleanse(o->key, sizeof o->key);
    free(o->journal); free(o->full); free(o->s); free(o);
}
static uint64_t vun_old_at(const VunOld *o, uint64_t off) {           /* the first span that ends behind off */
    uint64_t lo = 0, hi = o->n;
    while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (o->s[m].z <= off) lo = m + 1; else hi = m; }
    return lo;
}
static int vun_old_more(VunOld *o) {                                  /* the records that came since. With o->mu. -1: errno */
    V9Stat st;
    uint8_t h[VUN_REC], *b = NULL;
    int bad = v9_fstat(o->jfd, &st) != 0;
    while (!bad && o->at + VUN_REC <= (uint64_t)st.st_size) {
        uint32_t c, kind, k;
        uint64_t off, len, more;
        if ((bad = vun_get(o->jfd, h, sizeof h, o->at))) break;
        memcpy(&c, h + 4, 4); memcpy(&kind, h + 8, 4); memcpy(&k, h + 12, 4); memcpy(&off, h + 16, 8); memcpy(&len, h + 24, 8); memcpy(&more, h + 32, 8);
        if (memcmp(h, "VUNR", 4) || more > VUN_PIECE || more > (uint64_t)st.st_size - o->at - VUN_REC) break;      /* it is being written: what it is about has not happened yet */
        if (!b && !(b = (uint8_t *)malloc(VUN_PIECE + 8))) { errno = ENOMEM; bad = 1; break; }
        if ((bad = vun_get(o->jfd, b, more, o->at + VUN_REC))) break;
        if (c != vun_crc(vun_crc(0, h + 8, VUN_REC - 8), b, more)) break;
        if (kind == VUN_FILE && o->no == UINT32_MAX) {
            if ((bad = vun_code(o->key, o->at + VUN_REC, 0, b, more))) break;
            char *name = vun_name_get(o->journal, (const char *)b, (size_t)more);
            if (name && !strcmp(name, o->full)) { o->no = k; o->size = off; }
            free(name);
        } else if (kind == VUN_MOVED && k == o->no) o->moved = 1;
        else if (kind == VUN_BYTES && k == o->no && len && len == more) {
            if (o->n == o->cap) {
                VunOldSpan *s = (VunOldSpan *)realloc(o->s, (size_t)(o->cap * 2 + 16) * sizeof *s);
                if (!s) { errno = ENOMEM; bad = 1; break; }
                o->s = s; o->cap = o->cap * 2 + 16;
            }
            const uint64_t q = vun_old_at(o, off);
            memmove(o->s + q + 1, o->s + q, (size_t)(o->n - q) * sizeof *o->s);
            o->s[q] = (VunOldSpan){off, off + len, o->at + VUN_REC};
            o->n++;
        }
        o->at += VUN_REC + (more + 7) / 8 * 8;
    }
    const int e = errno;
    free(b);
    errno = e;
    return bad ? -1 : 0;
}
static int64_t vun_old_pread(void *ctx, void *out, size_t n, uint64_t off) {
    VunOld *o = (VunOld *)ctx;
    if (off >= o->size) return 0;
    if (n > o->size - off) n = (size_t)(o->size - off);
    if (n > 1u << 30) n = 1u << 30;
    for (int again = 0;; again++) {
        VunOldSpan s = {UINT64_MAX, UINT64_MAX, 0};
        pthread_mutex_lock(&o->mu);
        uint64_t q = vun_old_at(o, off);
        if (q < o->n) s = o->s[q];
        pthread_mutex_unlock(&o->mu);
        if (s.a <= off) {                                             /* the journal has it */
            const uint64_t k = s.z - off < n ? s.z - off : n;
            if (vun_get(o->jfd, out, k, s.at + (off - s.a)) || vun_code(o->key, s.at, off - s.a, (uint8_t *)out, k)) break;
            return (int64_t)k;
        }
        const int64_t k = v9_pread(o->fd, out, s.a - off < n ? (size_t)(s.a - off) : n, off);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) break;
        pthread_mutex_lock(&o->mu);
        const int bad = vun_old_more(o);
        q = vun_old_at(o, off);
        const uint64_t a = q < o->n ? o->s[q].a : UINT64_MAX;
        pthread_mutex_unlock(&o->mu);
        if (bad) break;
        if (a <= off) continue;                                       /* written over meanwhile */
        if (k) return a - off < (uint64_t)k ? (int64_t)(a - off) : k;
        if (again > 100) { vfi_why_set("the file became shorter than it was before the change"); return -1; }      /* cut off, and the journal has to say what stood there */
        v9_sleep_ms(1);
    }
    vfi_why_set(sys_strerror(errno));
    return -1;
}
/* the journal at path (or the one that it names), opened: 1 and *fd, *journal; 0: there is none that counts; -1: errno */
static int vun_old_journal(const char *path, const uint8_t *id, int *fd, char **journal, uint8_t key[32]) {
    uint8_t h[VUN_HEAD];
    uint32_t c, n;
    char *to = NULL;
    const int j = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (j < 0) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    int rc = 0;
    if (vun_get(j, h, sizeof h, 0)) goto out;                         /* not whole: nothing was changed yet */
    memcpy(&c, h + 24, 4); memcpy(&n, h + 28, 4);
    if (c != vun_crc(0, h, 24) || (id && memcmp(h + 8, id, 16))) goto out;
    if (!memcmp(h, "VUNDO1\0\0", 8) && vun_key_ok(h)) { memcpy(key, h + 32, 32); *fd = j; *journal = vfi_text(path, strlen(path), ""); return 1; }
    if (!memcmp(h, "VUNPTR1\0", 8) && !id && n && n < 65536) {
        char *b = (char *)malloc(n);
        if (b && !vun_get(j, b, n, VUN_HEAD)) to = vun_name_get(path, b, n);
        free(b);
    }
out:
    v9_close_fd(j);
    if (to) rc = vun_old_journal(to, h + 8, fd, journal, key);
    free(to);
    return rc;
}
static int vun_gone(int fd, const char *path) { V9Stat a, b; return v9_fstat(fd, &a) || v9_stat(path, &b) || a.st_ino != b.st_ino || a.st_dev != b.st_dev; }
static size_t vun_side(const char *path) {                            /* the length of the name of the file that this one lies beside; all of it: it is no such file. What lies beside has no mark of its own */
    static const char *const by[] = {".wal", ".wal.new", ".ckpt", ".ckpt.new", ".commit"};
    const size_t l = strlen(path);
    for (size_t k = 0; k < sizeof by / sizeof *by; k++) { const size_t m = strlen(by[k]); if (l > m && !strcmp(path + l - m, by[k])) return l - m; }
    return l;
}
/* -> 1: *out, held once, shows the file as it was before the change that is under way; 0: there is no such change, or it is that of this thread; -1: errno, ENOENT also for a file that was not there */
static int vun_old(const char *path, VfiFile **out) {
    static const char *const never[] = {".undo", ".undo-old", ".undo-new", ".lock", ".readers", ".readers.next", ".rows"};
    const size_t l = strlen(path);
    for (size_t k = 0; k < sizeof never / sizeof *never; k++) { const size_t m = strlen(never[k]); if (l > m && !strcmp(path + l - m, never[k])) return 0; }      /* locks are taken on these: always the ones that are there */
    char *file = vfi_text(path, vun_side(path), ""), *mark = vun_beside(file);
    VunOld *o = NULL;
    int rc = -1, k = 0;
    free(file);
    for (; k < 1000; k++) {
        if (k) v9_sleep_ms(k < 5 ? 0 : 1);
        if (o) vun_old_free(o);
        if (!(o = (VunOld *)calloc(1, sizeof *o))) { errno = ENOMEM; break; }
        o->fd = o->jfd = -1; o->at = VUN_HEAD; o->no = UINT32_MAX;
        pthread_mutex_init(&o->mu, NULL);
        if ((rc = vun_old_journal(mark, NULL, &o->jfd, &o->journal, o->key)) <= 0) break;
        rc = -1;
        if (vun_member()) {                                           /* who changes it sees all of it */
            pthread_mutex_lock(&vfi_undo_mu);
            const int mine = vfi_undo && !strcmp(vfi_undo->path, o->journal);
            pthread_mutex_unlock(&vfi_undo_mu);
            if (mine) { rc = 0; break; }
        }
        if (!(o->full = vun_full(path))) break;
        o->fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);       /* before the journal is read: is it not moved then, this is the old one */
        if (vun_old_more(o)) break;
        if (o->no == UINT32_MAX) { rc = 0; break; }                   /* the change is not about this one */
        if (o->moved) {
            char *old = vfi_text(o->full, strlen(o->full), ".undo-old");
            if (o->fd >= 0) v9_close_fd(o->fd);
            if ((o->fd = v9_open(old, O_RDONLY | O_CLOEXEC | O_BINARY)) < 0) o->fd = v9_open(path, O_RDONLY | O_CLOEXEC | O_BINARY);      /* it has its name back already */
            free(old);
        }
        if (vun_gone(o->jfd, o->journal)) continue;                   /* it ended meanwhile */
        if (o->size == UINT64_MAX) { errno = ENOENT; break; }
        if (o->fd < 0) { if (errno == ENOENT) continue; break; }
        VfiFile *f = (VfiFile *)calloc(1, sizeof *f);
        if (!f) { errno = ENOMEM; break; }
        if (v9_fstat(o->fd, &f->st)) { const int e = errno; free(f); errno = e; break; }
#ifdef _WIN32
        f->st.st_size = (int64_t)o->size;
#else
        f->st.st_size = (off_t)o->size;
#endif
        f->io = (VfiIo){vun_old_pread, vun_old_free, o, o->size, NULL}; f->refs = 1;
        *out = f;
        free(mark);
        return 1;
    }
    const int e = k < 1000 && errno ? errno : EBUSY;                  /* one change after the other: it never stood still */
    if (o) vun_old_free(o);
    free(mark);
    errno = e;
    return rc;
}

/* the same for the thread that makes the change. The old bytes are all in the journal by then, so nothing has to be compared */
int vun_before(const char *path, char **name) {
    uint32_t k;
    char *full = NULL, *journal = NULL;
    uint8_t key[32];
    *name = NULL;
    if (!vun_member() || vfi_is(path)) return 0;
    pthread_mutex_lock(&vfi_undo_mu);
    const VunFile *f = vfi_undo ? vun_by_path(path, &k) : NULL;
    if (f && !f->moved && f->size != UINT64_MAX) { full = vfi_text(f->full, strlen(f->full), ""); journal = vfi_text(vfi_undo->path, strlen(vfi_undo->path), ""); memcpy(key, vfi_undo->head + 32, 32); }
    pthread_mutex_unlock(&vfi_undo_mu);
    if (!full) return 0;
    VunOld *o = (VunOld *)calloc(1, sizeof *o);
    if (!o) { free(full); free(journal); OPENSSL_cleanse(key, sizeof key); return 0; }
    o->at = VUN_HEAD; o->no = UINT32_MAX; o->full = full; o->journal = journal;
    memcpy(o->key, key, 32);
    OPENSSL_cleanse(key, sizeof key);
    pthread_mutex_init(&o->mu, NULL);
    o->fd = v9_open(full, O_RDONLY | O_CLOEXEC | O_BINARY);
    o->jfd = v9_open(journal, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (o->fd >= 0 && o->jfd >= 0 && !vun_old_more(o) && o->no != UINT32_MAX && o->size != UINT64_MAX) {
        const VfiIo io = {vun_old_pread, vun_old_free, o, o->size, NULL};
        if (!vfi_mount(full, &io, name)) return 1;
    }
    vun_old_free(o);
    return 0;
}

/* for utils/config: files of the disk, whatever Config.vcol says */
static int vfi_disk_open(const char *path, int flags) { return v9_open(path, flags | O_CLOEXEC | O_BINARY); }
static int vfi_disk_stat(const char *path, V9Stat *st) { return v9_stat(path, st); }
static int vfi_disk_rename(const char *from, const char *to) { return v9_rename_replace(from, to); }
static int vfi_disk_unlink(const char *path) { return v9_unlink(path); }

/* ================================================================ 4. from here on these are meant */
#undef v9_open
#undef v9_stat
#undef v9_fstat
#undef v9_close_fd
#undef v9_fopen
#define v9_open vfi_open
#define v9_fopen vfi_fopen
#define v9_stat(path, st) vfi_stat((path), (st))
#define v9_fstat(fd, st) vfi_fstat((fd), (st))
#define v9_dup(fd) vfi_dup(fd)
#define v9_close_fd(fd) vfi_close(fd)
#define v9_pread(fd, buf, n, off) vfi_pread((fd), (buf), (n), (off))
#define v9_pwrite(fd, buf, n, off) vfi_pwrite((fd), (buf), (n), (off))
#define v9_ftruncate(fd, size) vfi_ftruncate((fd), (size))
#define v9_fsync(fd) vfi_fsync(fd)
#define v9_mmap_ro(fd, off, len) vfi_mmap((fd), (off), (len))
#define v9_realpath(path, out) vfi_realpath((path), (out))
#define v9_rename_replace(from, to) vfi_rename((from), (to))
#define v9_link(from, to) vfi_link((from), (to))
#define v9_unlink(path) vfi_unlink(path)
#endif
