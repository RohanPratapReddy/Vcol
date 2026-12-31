/* box.c: files from others that are packed: compressed tables, tables with old versions, archives. Part of vcol.c, which includes it after the archives.
 *
 * The reader in Rust knows plain values only, and there will be no second set of decoders. So the readers in C unpack such a file, but in a process of its own, in which they can do no harm: the
 * program vcol, started anew, with one socket and nothing else. Before it sees the first byte of the file it gives up everything: no files, no network, no other processes, no new code in its
 * memory, a limit for its memory and its time. How: seccomp (Linux on x86-64 and ARM64), the sandbox profile "pure computation" (macOS), Capsicum (FreeBSD), pledge (OpenBSD). Then it tries to
 * open a file and to reach the network; when one of that works, it says so and ends. macOS has no limit for the memory of a process: there the process outside looks at it and ends the box. It asks for the bytes of the file through the socket, and sends back what it made of them:
 *     a table       as a safe file. The reader in Rust judges that one like any other from a stranger, and only then does this process read it;
 *     an archive    as a stream of names and bytes. Every name is tested here, every file is written here.
 * Whoever makes such a file can at most make its own content say something else, which it can anyway. When the file is sealed, the reader in Rust proves that and compares each MiB before the box
 * gets it.
 *
 * The program: vcol_box_program, or VCOL_BOX in the environment. Without one nothing changes: files that are not in the safe class are refused. Other systems (Windows, NetBSD, DragonFly): refused too.
 *
 * The socket. To the box: BxAsk, then its texts, each with a 0 at its end; later, for each R: int32 (0: right), uint32 n, n bytes (of a reason, when it is not 0).
 * From the box: frames: the letter, three zeros, uint32 n, n bytes. */
#if (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#define BX_HERE 1
#include <netinet/in.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#if defined(__linux__)
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sandbox.h>
#elif defined(__FreeBSD__)
#include <sys/capsicum.h>
#endif
#ifndef MSG_NOSIGNAL                                                  /* macOS: SO_NOSIGPIPE does it, once for the socket */
#define MSG_NOSIGNAL 0
#endif
#else
#define BX_HERE 0
#endif

enum { BX_TABLE = 1, BX_TABLES = 2, BX_LIST = VAC_DO_LIST, BX_FIND = VAC_DO_FIND, BX_GREP = VAC_DO_GREP, BX_SHOW = VAC_DO_SHOW, BX_GET = VAC_DO_GET, BX_INFO = VAC_DO_INFO, BX_TEST = VAC_DO_TEST };
enum { BX_FRAME = 1 << 20, BX_FRAME_MOST = (1 << 20) + 65536, BX_TEXT_MOST = 64 << 20, BX_NAME_MOST = 32768 };
typedef struct { char magic[8]; uint64_t size, memory, number; uint32_t op, flags, ntext, len; } BxAsk;
typedef struct { uint64_t size, content; int64_t mtime, uid, gid; int32_t kind; uint32_t mode, npath, ntarget; } BxEntry;      /* then the path and the target; ntarget all ones: none */
typedef struct { uint64_t line, at; uint32_t npath, ntext; } BxHit;
typedef struct { int32_t code; uint32_t npath; } BxNote;               /* then the path, the rest is text */
typedef struct { uint64_t rows, columns; } BxTab;                      /* then database 0x1F table, or nothing */

static char *bx_prog;                                                 /* vcol_box_program */
static pthread_mutex_t bx_mu = PTHREAD_MUTEX_INITIALIZER;
void vcol_box_program(const char *path) {
    pthread_mutex_lock(&bx_mu);
    free(bx_prog);
    bx_prog = path && *path ? v9_strdup(path) : NULL;
    pthread_mutex_unlock(&bx_mu);
}
static char *bx_program(void) {                                       /* free(); NULL: none was named */
    pthread_mutex_lock(&bx_mu);
    const char *p = bx_prog ? bx_prog : sys_privileged() ? NULL : getenv("VCOL_BOX");
    char *r = p && *p ? v9_strdup(p) : NULL;
    pthread_mutex_unlock(&bx_mu);
    return r;
}

/* the names of all tables of a file; of one that is a single table: one without a name */
typedef void (*BxName)(void *who, const char *database, const char *table, uint64_t rows, uint64_t columns);
static int bx_names(const char *path, BxName name, void *who, char *err, size_t errlen) {
    int rc = VU_OK;
    if (!vr_is(path)) {
        W5Many *s = w5set_open(path, 2, err, errlen);
        if (!s) return vu_classify(0, err);
        name(who, "", "", w5set_rows(s), w5set_ncols(s));
        w5set_close(s);
        return VU_OK;
    }
    VReg *r = vr_look(path, err, errlen);
    if (!r) return vu_classify(0, err);
    for (uint32_t k = 0; k < r->ndb && !rc; k++) {
        VrDb *b = &r->db[k];
        if ((rc = vr_db_in(r, b, err, errlen))) break;
        for (uint32_t q = 0; q < b->nt; q++) if (b->t[q].parent == UINT32_MAX) name(who, b->name, b->t[q].name, b->t[q].rows, 0);
    }
    vr_free(r);
    return rc;
}

#if BX_HERE
/* ================================================================ 1. inside the box */

enum { BX_BLOCK = 256 << 10, BX_BLOCKS = 64 };
static struct { uint64_t size, no[BX_BLOCKS]; uint32_t n[BX_BLOCKS]; uint8_t *b; } bx_in;      /* what was read last: many reads are small, and each one would be a question */

static void bx_get_all(void *p, size_t n) {
    uint8_t *q = (uint8_t *)p;
    while (n) {
        const ssize_t k = read(0, q, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) _exit(3);                                         /* nobody is there any more */
        q += k; n -= (size_t)k;
    }
}
static void bx_put_all(const void *p, size_t n) {
    const uint8_t *q = (const uint8_t *)p;
    while (n) {
        const ssize_t k = write(1, q, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) _exit(3);
        q += k; n -= (size_t)k;
    }
}
static void bx_say(char what, const void *a, size_t na, const void *b, size_t nb, const void *c, size_t nc) {
    uint8_t h[8] = {(uint8_t)what};
    const uint32_t n = (uint32_t)(na + nb + nc);
    memcpy(h + 4, &n, 4);
    bx_put_all(h, sizeof h);
    if (na) bx_put_all(a, na);
    if (nb) bx_put_all(b, nb);
    if (nc) bx_put_all(c, nc);
}
static void bx_bytes(const uint8_t *p, uint64_t n) { for (uint64_t k; n; p += k, n -= k) { k = n < BX_FRAME ? n : BX_FRAME; bx_say('O', p, (size_t)k, NULL, 0, NULL, 0); } }
static int64_t bx_ask(void *out, size_t n, uint64_t off) {
    const uint64_t q[2] = {off, n};
    int32_t rc;
    uint32_t len;
    bx_say('R', q, sizeof q, NULL, 0, NULL, 0);
    bx_get_all(&rc, 4); bx_get_all(&len, 4);
    if (!rc) { if (len != n) _exit(3); bx_get_all(out, n); return (int64_t)n; }
    char why[256];
    if (len >= sizeof why) _exit(3);
    bx_get_all(why, len); why[len] = 0;
    vfi_why_set(why);
    return -1;
}
static int64_t bx_pread(void *ctx, void *out, size_t n, uint64_t off) {
    (void)ctx;
    if (off >= bx_in.size) return 0;
    if (n > bx_in.size - off) n = (size_t)(bx_in.size - off);
    if (n >= BX_BLOCK) return bx_ask(out, n < BX_FRAME ? n : BX_FRAME, off);
    const uint64_t no = off / BX_BLOCK, at = off % BX_BLOCK, k = no % BX_BLOCKS;
    uint8_t *b = bx_in.b + k * BX_BLOCK;
    if (!bx_in.n[k] || bx_in.no[k] != no) {
        const uint64_t left = bx_in.size - no * BX_BLOCK;
        const uint32_t len = left < BX_BLOCK ? (uint32_t)left : BX_BLOCK;
        bx_in.n[k] = 0;
        if (bx_ask(b, len, no * BX_BLOCK) < 0) return -1;
        bx_in.no[k] = no; bx_in.n[k] = len;
    }
    if (n > bx_in.n[k] - at) n = (size_t)(bx_in.n[k] - at);
    memcpy(out, b + at, n);
    return (int64_t)n;
}

/* from here on: its memory, its socket, the clock. Anything else gets EPERM, and code for another kind of processor or of system calls ends it */
#if defined(__linux__)
static int bx_lock(void) {
#if defined(__x86_64__)
#define BX_ARCH AUDIT_ARCH_X86_64
#else
#define BX_ARCH AUDIT_ARCH_AARCH64
#endif
    static const int let[] = {
        SYS_read, SYS_write, SYS_readv, SYS_writev, SYS_close, SYS_munmap, SYS_brk, SYS_mremap, SYS_madvise, SYS_futex, SYS_exit, SYS_exit_group, SYS_rt_sigreturn, SYS_rt_sigprocmask,
        SYS_rt_sigaction, SYS_clock_gettime, SYS_clock_nanosleep, SYS_nanosleep, SYS_gettimeofday, SYS_getrandom, SYS_sched_yield, SYS_getpid, SYS_gettid, SYS_getuid, SYS_geteuid, SYS_getgid,
        SYS_getegid, SYS_sysinfo, SYS_restart_syscall, SYS_sched_getaffinity,
    };
    static const int look[] = {SYS_mmap, SYS_mprotect};               /* not for memory that can be run */
    struct sock_filter f[16 + 2 * sizeof let / sizeof *let + 4 * sizeof look / sizeof *look];
    unsigned short n = 0;
#define BX_OP(...) f[n++] = (struct sock_filter)__VA_ARGS__
    BX_OP(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)offsetof(struct seccomp_data, arch)));
    BX_OP(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, BX_ARCH, 1, 0));
    BX_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    BX_OP(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)offsetof(struct seccomp_data, nr)));
    BX_OP(BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1));    /* x32: the same calls by other numbers */
    BX_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    for (size_t k = 0; k < sizeof let / sizeof *let; k++) { BX_OP(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)let[k], 0, 1)); BX_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)); }
    for (size_t k = 0; k < sizeof look / sizeof *look; k++) {         /* the third argument is prot for both; the jump over three leads to the next number, which is still loaded */
        BX_OP(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)look[k], 0, 3));
        BX_OP(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)offsetof(struct seccomp_data, args[2])));
        BX_OP(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 1, 0));
        BX_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
    BX_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)));
#undef BX_OP
    const struct sock_fprog p = {n, f};
    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p, 0, 0) ? -1 : 0;
}
#elif defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"         /* Apple has no other call for a program without an app around it, and uses this one itself */
static int bx_lock(void) {
    char *why = NULL;
    if (!sandbox_init(kSBXProfilePureComputation, SANDBOX_NAMED, &why)) return 0;
    sandbox_free_error(why);
    errno = EPERM;
    return -1;
}
#pragma clang diagnostic pop
#elif defined(__FreeBSD__)
static int bx_lock(void) {
    const struct rlimit none = {0, 0};
    cap_rights_t in, out;
    cap_rights_init(&in, CAP_READ); cap_rights_init(&out, CAP_WRITE);      /* the socket, both ends of it; and no new processes, which Capsicum would allow */
    return cap_rights_limit(0, &in) || cap_rights_limit(1, &out) || setrlimit(RLIMIT_NPROC, &none) || cap_enter() ? -1 : 0;
}
#else
static int bx_lock(void) { return pledge("stdio", NULL); }           /* no files, no network, no processes, no memory that can be run: the first try ends the process */
#endif
/* what holds is what was tried. 1: something still works that must not */
static int bx_still_open(void) {
#if defined(__OpenBSD__)
    return 0;                                                         /* a try would end the process, which is the proof and no help */
#else
    static const char *const some[] = {"/", "/etc/passwd", "."};
    for (size_t k = 0; k < sizeof some / sizeof *some; k++) { const int fd = open(some[k], O_RDONLY | O_CLOEXEC); if (fd >= 0) { close(fd); return 1; } }
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
#if defined(__FreeBSD__)                                              /* a socket may be made there, and leads nowhere */
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET; to.sin_len = sizeof to; to.sin_port = htons(9); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int reach = !connect(s, (const struct sockaddr *)&to, sizeof to);
    close(s);
    return reach;
#else
    close(s);
    return 1;
#endif
#endif
}
static void bx_limit(int what, uint64_t most) {
    struct rlimit l;
    if (getrlimit(what, &l)) return;
    if (l.rlim_max == RLIM_INFINITY || l.rlim_max > most) l.rlim_max = (rlim_t)most;
    l.rlim_cur = l.rlim_max;
    setrlimit(what, &l);
}

/* a table: every column as the safe class has it. Labels become their texts; documents, nested tables, trees, graphs, state machines and code the JSON in which Vcol shows them */
static int bx_text(W5Many *s, uint32_t c, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    const uint64_t n = w5set_rows(s);
    uint32_t nl;
    const uint8_t *nm = w5set_col_name(s, c, &nl);
    W5Val v;
    if (w5set_values(s, c, 0, n, &v, err, errlen)) return -1;
    int rc = 0;
    memset(o, 0, sizeof *o);
    if (v.kind != W5V_BYTES || !v.ends) rc = edit_fail(err, errlen, "column '%.*s': its values have no form as text", (int)(nl > 200 ? 200 : nl), nm);
    else {
        o->kind = W5I_TEXT; o->rows = n; o->name = (const uint8_t *)kdup(keep, nm, nl); o->name_len = nl;
        o->bytes = (const uint8_t *)kdup(keep, v.bytes, n ? v.ends[n - 1] : 0); o->ends = (const uint64_t *)kdup(keep, v.ends, n * 8);
        if (v.valid) o->valid = (const uint8_t *)kdup(keep, v.valid, n);
    }
    w5v_free(&v);
    return rc;
}
static int bx_labels(W5In *o, W5Keep *keep, char *err, size_t errlen) {
    uint64_t *ends = (uint64_t *)kalloc(keep, o->rows * 8 + 8), n = 0;
    uint8_t *b;
    for (int pass = 0; pass < 2; pass++) {
        b = pass ? (uint8_t *)kalloc(keep, n + 1) : NULL;
        n = 0;
        for (uint64_t r = 0; r < o->rows; r++) {
            if (!o->valid || o->valid[r]) {
                const uint32_t k = o->codes[r];
                if (k >= o->nlevels) return edit_fail(err, errlen, "a label that is not there");
                const uint64_t a = k ? o->lends[k - 1] : 0, z = o->lends[k];
                if (z < a) return edit_fail(err, errlen, "labels whose ends fall");
                if (pass) memcpy(b + n, o->lbytes + a, (size_t)(z - a));
                n += z - a;
            }
            ends[r] = n;
        }
    }
    o->kind = W5I_TEXT; o->bytes = b; o->ends = ends; o->codes = NULL; o->lbytes = NULL; o->lends = NULL; o->nlevels = 0; o->ordered = 0;
    return 0;
}
/* a clip is two arrays of one row; the safe class has no name for the pair, so they come out as two columns: NAME.video and NAME.audio. How fast they run is not kept */
static void bx_clips(W5In *video, W5In *audio, W5Keep *keep) {
    static const char *const end[2] = {".video", ".audio"};
    W5In *to[2] = {video, audio}, c = *video;
    for (int k = 0; k < 2; k++) {
        uint8_t *name = (uint8_t *)kalloc(keep, c.name_len + 7ull);
        memcpy(name, c.name, c.name_len); memcpy(name + c.name_len, end[k], 6);
        *to[k] = (W5In){.kind = W5I_ARRAY, .name = name, .name_len = c.name_len + 6, .rows = c.rows, .valid = c.valid, .arr = k ? c.audio : c.arr};
    }
}
static int bx_table(const char *at, char *err, size_t errlen) {
    W5Many *s = w5set_open(at, 2, err, errlen);
    if (!s) return vu_classify(0, err);
    const uint32_t n = w5set_ncols(s);
    W5In *in = (W5In *)edit_xcalloc((2ull * n + 1) * sizeof *in);
    W5Keep keep = {0};
    W5Sink to = {0};
    W5Write w;
    w5_write_defaults(&w);
    w.safe = 1; w.threads = 1;
    int bad = 0;
    uint32_t m = 0;
    for (uint32_t c = 0; c < n && !bad; c++, m++) {
        const uint32_t d = w5set_col_dtype(s, c);
        if (d >= W5T_JSON && d <= W5T_CODE) { bad = bx_text(s, c, &in[m], &keep, err, errlen); continue; }
        bad = w5_column_in(s, c, &in[m], &keep, err, errlen) || (in[m].kind == W5I_LABELS && bx_labels(&in[m], &keep, err, errlen));
        in[m].arr.lossy = in[m].arr.has_similarity = in[m].audio.lossy = in[m].audio.has_similarity = 0;      /* how it was packed; the values are what they are */
        if (!bad && in[m].kind == W5I_CLIPS) { bx_clips(&in[m], &in[m + 1], &keep); m++; }
    }
    w5set_close(s);
    if (!bad) { w5_sink = &to; bad = write_in("the unpacked table", in, m, &w, err, errlen); w5_sink = NULL; }
    if (!bad) bx_bytes(to.p, to.n);
    return bad ? vu_classify(0, err) : VU_OK;                         /* nothing is freed: the process ends */
}
static void bx_name(void *who, const char *database, const char *table, uint64_t rows, uint64_t columns) {
    const BxTab t = {rows, columns};
    char *a = *table ? vu_join(database, "\x1f") : v9_strdup("");
    (void)who;
    bx_say('T', &t, sizeof t, a, strlen(a), table, strlen(table));
    free(a);
}

typedef struct { VacEntry *e; uint64_t n, cap; uint64_t cut; int *twice; } BxAll;
static void bx_entry(const VacEntry *e, const char *path) {
    const size_t np = strlen(path), nt = e->target ? strlen(e->target) : 0;
    BxEntry b = {e->size, e->content, e->mtime, e->uid, e->gid, e->kind, e->mode, (uint32_t)np, e->target ? (uint32_t)nt : UINT32_MAX};
    if (np > BX_NAME_MOST || nt > BX_NAME_MOST) return;
    bx_say('e', &b, sizeof b, path, np, e->target, nt);
}
static int bx_see(void *who, const VacEntry *e) { (void)who; bx_entry(e, e->path); return 0; }
static int bx_keep(void *who, const VacEntry *e) {
    BxAll *l = (BxAll *)who;
    VacEntry x = *e;
    x.path = vac_dup(e->path); x.target = vac_dup(e->target);
    VAC_PUSH(l->e, l->n, l->cap, x);
    return 0;
}
static int bx_hit(void *who, const VacHit *h) {
    const size_t np = strlen(h->path);
    const BxHit b = {h->line, h->at, (uint32_t)np, (uint32_t)h->len};
    (void)who;
    if (np <= BX_NAME_MOST && h->len <= BX_FRAME) bx_say('h', &b, sizeof b, h->path, np, h->text, (size_t)h->len);
    return 0;
}
static int bx_sink(void *who, const uint8_t *p, uint64_t n) { (void)who; bx_bytes(p, n); return 0; }
static int bx_get(Vac *v, const char *const *path, uint32_t n, int flat, char *err, size_t errlen) {
    static const char *const root[1] = {""};
    if (!n) { path = root; n = 1; }
    int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc; k++) { VacEntry e; if (*path[k]) rc = vac_stat(v, path[k], &e, err, errlen); }      /* all of them are there, before anything is written */
    for (uint32_t k = 0; k < n && !rc; k++) {
        BxAll l;
        VacEntry e;
        memset(&l, 0, sizeof l);
        const uint64_t cut = flat ? (uint64_t)(vac_base(path[k]) - path[k]) : 0;
        if (*path[k] && !vac_stat(v, path[k], &e, err, errlen) && e.kind == VAC_FOLDER) bx_keep(&l, &e);
        if ((rc = vac_list(v, path[k], 0, bx_keep, &l, err, errlen))) break;
        for (uint64_t q = 0; q < l.n; q++) {
            const VacEntry *x = &l.e[q];
            if (strlen(x->path) < cut || (q && !strcmp(x->path, l.e[q - 1].path))) continue;
            bx_entry(x, x->path + cut);
            if (x->kind == VAC_FILE || x->kind == VAC_HARDLINK) {     /* a hard link comes as a file of its own */
                char why[300] = "";
                const int32_t bad = vac_show(v, x->path, 0, VAC_NONE, bx_sink, NULL, why, sizeof why);
                vfi_clean(why);
                bx_say('f', &bad, sizeof bad, why, strlen(why), NULL, 0);
            }
        }
        for (uint64_t q = 0; q < l.n; q++) { free((void *)(uintptr_t)l.e[q].path); free((void *)(uintptr_t)l.e[q].target); }
        free(l.e);
    }
    return rc;
}
static int bx_archive(const char *name, const BxAsk *a, const char *const *text, char *err, size_t errlen) {
    Vac *v = NULL;
    VacOpen o;
    memset(&o, 0, sizeof o);
    o.threads = 1; o.limits.memory = a->memory / 2;
    int rc = vac_open(name, &o, &v, err, errlen);
    if (rc) return rc;
    const char *first = a->ntext ? text[0] : "";
    switch (a->op) {
    case BX_LIST: rc = vac_list(v, first, (uint32_t)a->number, bx_see, NULL, err, errlen); break;
    case BX_FIND: rc = vac_find(v, first, bx_see, NULL, err, errlen); break;
    case BX_GREP: rc = a->ntext < 2 ? VU_E_ARG : vac_grep(v, first, text[1], strlen(text[1]), (int)a->flags, bx_hit, NULL, err, errlen); break;
    case BX_SHOW: for (uint32_t k = 0; k < a->ntext && !rc; k++) rc = vac_show(v, text[k], 0, VAC_NONE, bx_sink, NULL, err, errlen); break;
    case BX_GET: rc = bx_get(v, text, a->ntext, (a->flags & VAC_FLAT) != 0, err, errlen); break;
    case BX_INFO: { VacInfo i; memset(&i, 0, sizeof i); if (!(rc = vac_info(v, &i, err, errlen))) bx_say('I', &i, sizeof i, NULL, 0, NULL, 0); break; }
    case BX_TEST: {
        VacReport r;
        memset(&r, 0, sizeof r);
        rc = vac_test(v, NULL, NULL, &r, err, errlen);
        for (uint64_t k = 0; k < r.n; k++) {
            const char *p = r.note[k].path ? r.note[k].path : "", *t = r.note[k].text ? r.note[k].text : "";
            const BxNote b = {r.note[k].code, (uint32_t)strlen(p)};
            if (b.npath <= BX_NAME_MOST) bx_say('N', &b, sizeof b, p, b.npath, t, strlen(t));
        }
        const uint64_t did[2] = {r.files, r.bytes};
        bx_say('D', did, sizeof did, NULL, 0, NULL, 0);
        break;
    }
    default: rc = vu_fail(err, errlen, VU_E_ARG, "the box does not know what to do");
    }
    return rc;
}
/* the whole life of the box: the program vcol does nothing else when it is started as "vcol __box" */
int vcol_box_serve(void) {
    BxAsk a;
    char err[512] = "", *name = NULL;
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);                                 /* elsewhere the end of the socket ends it, at the next byte */
#endif
    signal(SIGPIPE, SIG_IGN); signal(SIGINT, SIG_DFL);                /* Ctrl-C ends the box, and with it the call outside */
#if defined(__APPLE__)                                                /* POSIX_SPAWN_CLOEXEC_DEFAULT did it */
#elif defined(__FreeBSD__) || defined(__OpenBSD__)
    closefrom(3);
#else
#ifdef SYS_close_range
    if (syscall(SYS_close_range, 3u, ~0u, 0u))
#endif
        for (int k = 3; k < 65536; k++) close(k);                     /* what the program that started us forgot to close */
#endif
    bx_get_all(&a, sizeof a);
    if (memcmp(a.magic, "VCOLBOX1", 8) || a.len > BX_TEXT_MOST || a.ntext > a.len) return 3;
    char *t = (char *)edit_xmalloc(a.len + 1ull);
    const char **text = (const char **)edit_xcalloc((a.ntext + 1ull) * sizeof *text);
    bx_get_all(t, a.len);
    t[a.len] = 0;
    uint64_t at = 0;
    for (uint32_t k = 0; k < a.ntext; k++) { if (at >= a.len) return 3; text[k] = t + at; at += strlen(t + at) + 1; }
    bx_limit(RLIMIT_CORE, 0); bx_limit(RLIMIT_FSIZE, 0); bx_limit(RLIMIT_CPU, 3600);
#if defined(__OpenBSD__)
    bx_limit(RLIMIT_DATA, a.memory);
#elif !defined(__APPLE__)
    bx_limit(RLIMIT_AS, a.memory);
#endif

    v9_set_thread_limit(1);
    uint8_t h[32];
    v9_sha256((const uint8_t *)"", 0, h);                                              /* OpenSSL reads its configuration when it is used first: that has to be over */
    bx_in.size = a.size; bx_in.b = (uint8_t *)edit_xmalloc((size_t)BX_BLOCK * BX_BLOCKS);
    const VfiIo io = {bx_pread, NULL, NULL, a.size, NULL};
    if (!bx_prog || vfi_mount(bx_prog, &io, &name)) return 3;        /* this program: a file that is there; nothing of it is seen */
    vfi_locked = 1;
    int32_t rc;
    if (bx_lock()) rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "this system does not lock a process in: %s", strerror(errno));
    else if (bx_still_open()) rc = vu_fail(err, sizeof err, VU_E_UNSUPPORTED, "this system said that the process was locked in, but it was not: nothing was read");
    else if (a.op == BX_TABLE) { char *p = vu_join(name, a.ntext ? text[0] : ""); rc = bx_table(p, err, sizeof err); }
    else if (a.op == BX_TABLES) rc = bx_names(name, bx_name, NULL, err, sizeof err);
    else rc = bx_archive(name, &a, text, err, sizeof err);
    vfi_clean(err);
    bx_say('Z', &rc, sizeof rc, err, strlen(err), NULL, 0);
    _exit(0);
}

/* ================================================================ 2. outside */

typedef struct {
    pid_t pid; int s; uint64_t memory;
    int fd; VcolSafeParts *f; uint64_t size;                          /* the file: as it is, or through the reader in Rust */
    char **keys; uint32_t nkeys;
} BxRun;
typedef int (*BxFrame)(void *who, char what, const uint8_t *p, uint32_t n, char *err, size_t errlen);      /* anything but VU_OK stops the box */

static int bx_send(int s, const void *p, size_t n) {
    const uint8_t *q = (const uint8_t *)p;
    while (n) {
        const ssize_t k = send(s, q, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        q += k; n -= (size_t)k;
    }
    return 0;
}
#if defined(__APPLE__)
static int bx_fat(const BxRun *r) {                                   /* does it have more memory than it may? */
    struct rusage_info_v2 u;
    return !proc_pid_rusage(r->pid, RUSAGE_INFO_V2, (rusage_info_t *)&u) && u.ri_phys_footprint > r->memory;
}
#else
static int bx_fat(const BxRun *r) { (void)r; return 0; }              /* the system looks at it */
#endif
static int bx_recv(const BxRun *r, void *p, size_t n) {               /* 1: the box is gone, -1: the caller wants no more */
    const int s = r->s;
    uint8_t *q = (uint8_t *)p;
    while (n) {
        const ssize_t k = recv(s, q, n, 0);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) { if (bx_fat(r)) return 1; if (lock_stop && __atomic_load_n(lock_stop, __ATOMIC_RELAXED)) return -1; continue; }
        if (k <= 0) return 1;
        q += k; n -= (size_t)k;
    }
    return 0;
}
static void bx_end(BxRun *r) {
    if (r->s >= 0) close(r->s);
    if (r->pid > 0) { kill(r->pid, SIGKILL); while (waitpid(r->pid, NULL, 0) < 0 && errno == EINTR) {} }
    if (r->fd >= 0) v9_close_fd(r->fd);
    vcol_safe_parts_close(r->f);
    sf_texts_free(r->keys, r->nkeys);
}
/* found: NULL, or what was found out about who made it. A file that is encrypted with a secret, or signed, is decrypted and proven by the reader in Rust, in memory (hold); one with only a seal
 * is read piece by piece */
static int bx_source(BxRun *r, const char *file, const W5SafeOpt *o, VcolSafeFound *found, char *err, size_t errlen) {
    if (o && !o->nkeys && (o->keys || o->sig_path || o->file || o->min_version)) return vu_fail(err, errlen, VU_E_ARG, "a signature means nothing without a key that is trusted");
    const int hold = o && (o->nkeys || o->secret);
    if (hold || (o && (o->nseal_keys || o->seal_password || o->need_seal || o->min_seal || o->seal_set))) {
        VcolSafeOpt q;
        VcolSafeFound *own = (VcolSafeFound *)calloc(1, sizeof *own);
        uint8_t *raw = (uint8_t *)malloc(32ull * o->nkeys + 1), *text = NULL;
        char e[300] = "";
        int rc = own && raw ? VU_OK : vu_fail(err, errlen, VU_E_OTHER, "out of memory");
        if (!rc && (!(r->keys = sf_texts(o, err, errlen)) || sf_sign_keys(o, raw, err, errlen))) rc = VU_E_ARG;
        if (rc) { free(own); free(raw); r->nkeys = r->keys ? o->nseal_keys : 0; return rc; }
        r->nkeys = o->nseal_keys;
        sf_opt(&q, o, SF_FILE); sf_seal_opt(&q, o, r->keys);
        q.trust_sealed = 1;                                           /* here that only means: hand it out once the seal is proven. The box is for the rest */
        q.hold = (uint64_t)hold; q.secret = o->secret; q.keys = raw; q.nkeys = o->nkeys; q.file = o->file; q.version = o->min_version ? o->min_version + 1 : 0;
        for (int beside = o->sig_path != NULL;; beside = 1) {         /* the signature inside; when there is none, the one in a file of its own */
            if (beside) {
                char sp[4200], no[300] = "";
                sig_of(file, o->sig_path, sp, sizeof sp);
                if (!(text = sf_load(sp, 4096, &q.sig_len, no, sizeof no))) { if (!e[0]) snprintf(e, sizeof e, "%s", no); break; }
                q.sig = text; e[0] = 0;
            }
            r->f = vcol_safe_parts_open(file, &q, own, e, sizeof e);
            if (r->f || beside || !o->nkeys || !strstr(e, "not signed by a key that is trusted")) break;
        }
        r->size = own->image;
        if (r->f && found) *found = *own;
        free(own); free(raw); free(text);
        return r->f ? VU_OK : vu_fail(err, errlen, VU_E_PERM, "%s", e[0] ? e : "nobody who is trusted has made it");
    }
    V9Stat st;
    if ((r->fd = v9_open(file, (O_RDONLY | O_CLOEXEC | O_NONBLOCK) | O_BINARY)) < 0) return VU_SYS(file);      /* a pipe would hold us up */
    if (v9_fstat(r->fd, &st)) return VU_SYS(file);
    if (!V9_ISREG(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a regular file", file);
    r->size = (uint64_t)st.st_size;
    return VU_OK;
}
static int bx_start(BxRun *r, const char *program, const BxAsk *ask, const char *const *text, char *err, size_t errlen) {
    int sv[2];
    char *argv[] = {(char *)(uintptr_t)program, (char *)(uintptr_t)"__box", NULL}, *env[4] = {(char *)(uintptr_t)"LC_ALL=C", (char *)(uintptr_t)"VCOL_THREADS=1", NULL, NULL};
#if defined(__APPLE__)
#define BX_LIBS "DYLD_LIBRARY_PATH"
    const short how = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_CLOEXEC_DEFAULT;      /* nothing else that is open goes over */
#else
#define BX_LIBS "LD_LIBRARY_PATH"
    const short how = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#endif
    const char *libs = sys_privileged() ? NULL : getenv(BX_LIBS);
    if (libs) env[2] = vu_join(BX_LIBS "=", libs);
#ifdef SOCK_CLOEXEC
    const int no = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv);
#else
    int no = socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    if (!no && (fcntl(sv[0], F_SETFD, FD_CLOEXEC) || fcntl(sv[1], F_SETFD, FD_CLOEXEC))) { close(sv[0]); close(sv[1]); no = -1; }
#endif
    if (no) { free(env[2]); return VU_SYS("a socket"); }
    posix_spawn_file_actions_t f;
    posix_spawnattr_t at;
    sigset_t none, all;
    sigemptyset(&none); sigfillset(&all);
    posix_spawn_file_actions_init(&f); posix_spawnattr_init(&at);
    posix_spawn_file_actions_adddup2(&f, sv[1], 0); posix_spawn_file_actions_adddup2(&f, sv[1], 1); posix_spawn_file_actions_addopen(&f, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_setflags(&at, how); posix_spawnattr_setsigmask(&at, &none); posix_spawnattr_setsigdefault(&at, &all);
    const int bad = posix_spawn(&r->pid, program, &f, &at, argv, env);
    posix_spawn_file_actions_destroy(&f); posix_spawnattr_destroy(&at);
    free(env[2]);
    close(sv[1]);
    r->s = sv[0];
    if (bad) { r->pid = 0; return vu_fail(err, errlen, VU_E_OTHER, "%s, which unpacks files from others, cannot be started: %s", program, strerror(bad)); }
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(r->s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
#ifdef __APPLE__
    const struct timeval tick = {0, 50000};                           /* see bx_fat */
#else
    const struct timeval tick = {1, 0};
#endif
    setsockopt(r->s, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof tick);
    int gone = bx_send(r->s, ask, sizeof *ask);
    for (uint32_t k = 0; k < ask->ntext && !gone; k++) gone = bx_send(r->s, text[k], strlen(text[k]) + 1);
    return gone ? vu_fail(err, errlen, VU_E_OTHER, "%s, which unpacks files from others, ended at once: is it the program vcol of this version?", program) : VU_OK;
}
static int bx_serve_read(BxRun *r, const uint8_t *p, uint32_t n, uint8_t *b) {      /* b: BX_FRAME bytes. -1: it is gone, or asks for what is not there */
    uint64_t off, len;
    char why[200] = "";
    if (n != 16) return -1;
    memcpy(&off, p, 8); memcpy(&len, p + 8, 8);
    if (!len || len > BX_FRAME || off > r->size || len > r->size - off) return -1;
    int32_t rc = 0;
    if (r->f) rc = vcol_safe_parts_read(r->f, b, (size_t)len, off, why, sizeof why) ? VU_E_CORRUPT : 0;
    else if (v9_pread(r->fd, b, (size_t)len, off) != (int64_t)len) { rc = VU_E_IO; snprintf(why, sizeof why, "%s", "the file cannot be read, or became shorter"); }
    const uint32_t m = rc ? (uint32_t)strlen(why) : (uint32_t)len;
    return bx_send(r->s, &rc, 4) || bx_send(r->s, &m, 4) || bx_send(r->s, rc ? (const void *)why : b, m) ? -1 : 0;
}
static int bx_run(const char *file, const W5SafeOpt *o, VcolSafeFound *found, uint32_t op, const char *const *text, uint32_t ntext, uint32_t flags, uint64_t number, uint64_t memory, BxFrame got, void *who,
                  char *err, size_t errlen) {
    BxRun r;
    memset(&r, 0, sizeof r);
    r.fd = r.s = -1; r.memory = memory;
    char *program = bx_program();
    if (!program) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: it is packed, and no program was named that could unpack it apart from this one (vcol_box_program, VCOL_BOX)", file);
    BxAsk a = {{'V', 'C', 'O', 'L', 'B', 'O', 'X', '1'}, 0, memory, number, op, flags, ntext, 0};
    uint64_t len = 0;
    for (uint32_t k = 0; k < ntext; k++) len += strlen(text[k]) + 1;
    int rc = len > BX_TEXT_MOST ? vu_fail(err, errlen, VU_E_LIMIT, "too many paths in one call") : bx_source(&r, file, o, found, err, errlen);
    a.len = (uint32_t)len; a.size = r.size;
    if (!rc) rc = vcol_may_start("box", program, err, errlen);
    if (!rc) rc = bx_start(&r, program, &a, text, err, errlen);
    uint8_t *p = rc ? NULL : (uint8_t *)edit_xmalloc(BX_FRAME_MOST), *b = rc ? NULL : (uint8_t *)edit_xmalloc(BX_FRAME);
    while (!rc) {
        uint8_t h[8];
        uint32_t n = 0;
        int gone = bx_fat(&r) ? 1 : bx_recv(&r, h, sizeof h);
        if (!gone) {
            memcpy(&n, h + 4, 4);
            if (h[1] || h[2] || h[3] || n > BX_FRAME_MOST) gone = 2; else gone = bx_recv(&r, p, n);
        }
        if (gone < 0) rc = vu_fail(err, errlen, VU_E_OTHER, "%s: cancelled", file);
        else if (gone) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the process that unpacks it died or said something that makes no sense: the file is damaged, was made to do harm, or needs more memory than the limit", file);
        else if (h[0] == 'R') { if (bx_serve_read(&r, p, n, b)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: the process that unpacks it ended", file); }
        else if (h[0] == 'Z') {
            int32_t said = VU_E_CORRUPT;
            if (n >= 4) memcpy(&said, p, 4);
            if (!said) break;
            char t[400] = "";
            for (uint32_t k = 4; k < n && k - 4 < sizeof t - 1; k++) t[k - 4] = p[k] < 32 || p[k] == 127 ? ' ' : (char)p[k];      /* a stranger may have a part in this text */
            if (said > 0 || said < -1000) said = VU_E_CORRUPT;
            rc = vu_fail(err, errlen, said, "%s: %s", file, t[0] ? t : "it cannot be unpacked");
        } else rc = got(who, (char)h[0], p, n, err, errlen);
    }
    free(p); free(b); free(program);
    bx_end(&r);
    return rc;
}
#endif

/* ---- a table */
typedef struct { uint8_t *p; uint64_t n, cap, most; } BxImage;
#if BX_HERE
static int bx_image(void *who, char what, const uint8_t *p, uint32_t n, char *err, size_t errlen) {
    BxImage *b = (BxImage *)who;
    if (what != 'O') return vu_fail(err, errlen, VU_E_CORRUPT, "the process that unpacks it said something that makes no sense");
    if (n > b->most - b->n) return vu_fail(err, errlen, VU_E_LIMIT, "limit: unpacked it has more than %llu bytes (max_file_bytes)", (unsigned long long)b->most);
    if (b->n + n > b->cap) {
        uint64_t cap = b->cap ? 2 * b->cap : 4u << 20;
        if (cap > b->most) cap = b->most;
        if (cap < b->n + n) cap = b->n + n;
        uint8_t *q = (uint8_t *)realloc(b->p, (size_t)cap);
        if (!q) return vu_fail(err, errlen, VU_E_OTHER, "out of memory");
        b->p = q; b->cap = cap;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
    return VU_OK;
}
#endif
static int bx_may(const W5SafeOpt *o) {                               /* is there a way for a file that is not in the safe class? */
#if BX_HERE
    (void)o;
    char *p = bx_program();
    free(p);
    return p != NULL;
#else
    (void)o;
    return 0;
#endif
}
/* path: also that of a table inside a database file */
static W5Many *bx_open(const char *path, const W5SafeOpt *o, char fp[65], char *err, size_t errlen) {
#if BX_HERE
    BxImage b = {NULL, 0, 0, o->limits.max_file_bytes ? o->limits.max_file_bytes : SF_FILE};
    char *file = vt_file(path);
    const char *in[1] = {path + strlen(file)};
    VcolSafeFound found = {0};
    const int rc = bx_run(file, o, &found, BX_TABLE, in, 1, 0, 0, 3 * b.most + (1ull << 30), bx_image, &b, err, errlen);
    free(file);
    if (rc) { free(b.p); return NULL; }
    if (!b.p) { box_fail(err, errlen, "it has no rows"); return NULL; }
    const W5SafeOpt judge = {.schema = o->schema, .limits = o->limits, .no_nan = o->no_nan};      /* what came out is a file from a stranger as well */
    W5Many *s = w5set_open_safe_buf_go(b.p, b.n, &judge, err, errlen);
    if (s) sf_tell(o, &found, fp);
    return s;
#else
    (void)path; (void)o; (void)fp;
    box_fail(err, errlen, "packed files from others cannot be read on this system");
    return NULL;
#endif
}

/* ---- the tables of a file */
typedef struct { W5SafeTable *t; uint32_t n, cap; } BxTabs;
static void bx_tab_add(void *who, const char *database, const char *table, uint64_t rows, uint64_t columns) {
    BxTabs *l = (BxTabs *)who;
    if (l->n == l->cap) { l->cap = l->cap * 2 + 16; l->t = (W5SafeTable *)realloc(l->t, l->cap * sizeof *l->t); if (!l->t) abort(); }
    l->t[l->n++] = (W5SafeTable){v9_strdup(database), v9_strdup(table), rows, columns};
}
static int bx_tab_split(BxTabs *l, const char *name, uint64_t rows, uint64_t columns) {      /* database 0x1F table */
    const char *m = strchr(name, '\x1f');
    if (!*name) { bx_tab_add(l, "", "", rows, columns); return 0; }
    if (!m || m == name || !m[1] || !wj_utf8((const uint8_t *)name, strlen(name))) return -1;
    for (const char *p = name; *p; p++) if (((uint8_t)*p < 32 && p != m) || *p == 127) return -1;
    char *db = v9_strdup(name);
    db[m - name] = 0;
    bx_tab_add(l, db, m + 1, rows, columns);
    free(db);
    return 0;
}
#if BX_HERE
static int bx_tab(void *who, char what, const uint8_t *p, uint32_t n, char *err, size_t errlen) {
    BxTabs *l = (BxTabs *)who;
    BxTab t;
    char name[2 * 4096 + 2];
    if (what == 'T' && n >= sizeof t && n - sizeof t < sizeof name && l->n < 1u << 20) {
        memcpy(&t, p, sizeof t); memcpy(name, p + sizeof t, n - sizeof t); name[n - sizeof t] = 0;
        if (strlen(name) == n - sizeof t && !bx_tab_split(l, name, t.rows, t.columns)) return VU_OK;
    }
    return vu_fail(err, errlen, VU_E_CORRUPT, "a list of tables that makes no sense");
}
#endif
void w5_safe_tables_free(W5SafeTable *t, uint32_t n) { for (uint32_t k = 0; k < n; k++) { free(t[k].database); free(t[k].name); } free(t); }
int w5_safe_tables(const char *path, const W5SafeOpt *o, W5SafeTable **out, uint32_t *n, char *err, size_t errlen) {
    VU_ERR;
    static const W5SafeOpt none;
    BxTabs l = {NULL, 0, 0};
    if (!path || !out || !n || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    if (!o) o = &none;
    *out = NULL; *n = 0;
    VcolSafeOpt q;
    VcolSafeFound *found = (VcolSafeFound *)calloc(1, sizeof *found);
    char **keys = found ? sf_texts(o, err, errlen) : NULL, e[300] = "", *name = NULL;
    if (!keys) { free(found); return VU_E_ARG; }
    int rc = VU_OK;
    sf_opt(&q, o, SF_FILE); sf_seal_opt(&q, o, keys);
    q.secret = o->secret;
    VcolSafeParts *f = vcol_safe_parts_open(path, &q, found, e, sizeof e);
    if (f && found->kind && o->nkeys) {                               /* many images have no signature inside: the locked process proves the one beside it */
        vcol_safe_parts_close(f); f = NULL;
        snprintf(e, sizeof e, "%s", "the signature of a file with many tables is proven together with the locked process, and no program was named for that (vcol_box_program, VCOL_BOX)");
    }
    if (f && found->judged && found->kind) {
        char *t = (char *)edit_xmalloc(16384);
        uint64_t rows, columns;
        int k = 0;
        for (uint64_t j = 0; !k && !rc; j++) { k = vcol_safe_parts_table(f, j, &rows, &columns, t, 16384); if (!k && bx_tab_split(&l, t, rows, columns)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a table with a name that is none", path); }
        if (k < 0 && !rc) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: a name that is too long", path);
        free(t);
    } else if (f && found->kind) {                                    /* whoever sealed it is trusted (trust_sealed) */
        SfParts c = {f, found->image};
        const VfiIo io = {sf_view_pread, NULL, &c, c.size, NULL};
        if (vfi_mount(path, &io, &name)) rc = VU_SYS(path);
        else { rc = bx_names(name, bx_tab_add, &l, err, errlen); vfi_unmount(name); free(name); vfi_clean(err); }
    } else {                                                          /* one image, or a file that nobody could judge yet */
        W5SafeOpt one = *o;
        one.schema = NULL;
        const char *in[1] = {""};
        char why[400] = "";
        W5Many *s = f || strstr(e, "it has no vcol.hashes") ? w5set_open_safe(path, &one, NULL, why, sizeof why) : NULL;
        if (s) { bx_tab_add(&l, "", "", w5set_rows(s), w5set_ncols(s)); w5set_close(s); }
#if BX_HERE
        else if (bx_may(o)) rc = bx_run(path, o, NULL, BX_TABLES, in, 1, 0, 0, 4ull << 30, bx_tab, &l, err, errlen);
#endif
        else rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: %s", path, why[0] ? why : e[0] ? e : "not a safe file");
        (void)in;
    }
    vcol_safe_parts_close(f);
    sf_texts_free(keys, o->nseal_keys);
    free(found);
    if (rc) { w5_safe_tables_free(l.t, l.n); return rc; }
    *out = l.t; *n = l.n;
    return VU_OK;
}

/* ---- an archive */
#if BX_HERE
typedef struct { char *rel, *target; int64_t mtime; uint32_t mode; } BxLate;
typedef struct {
    const VacBoxed *to; VacReport *r;
    Vat t; VacOut none; VacLimits l;
    VacMap seen;                                                      /* names that came already */
    BxLate *late; uint64_t nlate, caplate;                            /* links and folders, for the end */
    uint64_t files, total, size;
    int state, fd;                                                    /* state 1: the bytes of a file come; fd < 0: they are thrown away */
    char *rel, *path, *tmp;
    VaxFile f;
} BxGot;
static int bx_odd(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_CORRUPT, "the process that unpacks it said something that makes no sense"); }
/* n bytes of a text that is one: no zero in it */
static char *bx_word(const uint8_t *p, uint64_t n) { return n > BX_NAME_MOST || memchr(p, 0, (size_t)n) ? NULL : vac_dupn((const char *)p, n); }
/* the folder rel, and all above it: made, or there and no link. up: only those above it. 1: that is so */
static int bx_folders(BxGot *g, const char *rel, int up) {
    int ok = 1;
    for (const char *q = rel; ok; q++) {
        if (*q && *q != '/') continue;
        if (!*q && up) break;
        char *some = vac_dupn(rel, (uint64_t)(q - rel)), *path = vac_join(g->t.dir, some);
        V9Stat st;
        if (name_kind(some)) { vat_note(&g->t, rel, VU_E_ARG, "%s", vat_kept(some)); ok = 0; }
        else if (sys_mkdir(path, 0777)) {
            const int why = errno;
            if (why != EEXIST || sys_is_link(path) || vak_lstat(path, &st) || !S_ISDIR(st.st_mode)) {
                vat_note(&g->t, rel, why == EEXIST ? VU_E_EXISTS : sys_classify(why), "%s", why == EEXIST ? "something is there that is no folder: it is left out" : sys_strerror(why));
                ok = 0;
            }
        } else if (!vak_lstat(path, &st) && (st.st_mode & 0700) != 0700) (void)!chmod(path, (st.st_mode & 07777) | 0700);
        free(some); free(path);
        if (!*q) break;
    }
    return ok;
}
static void bx_file_end(BxGot *g, int bad) {
    const char *now = g->tmp ? g->tmp : g->path;
    if (g->fd >= 0) {
        struct stat st;
        if (!bad && !name_fits(now, g->path)) { vat_note(&g->t, g->rel, VU_E_ARG, "%s", vat_kept(g->path)); bad = 1; }
        if (!bad) vat_finish(&g->t, now, g->rel, &g->f, g->fd);
        if (!bad && !(g->t.o->flags & VAC_RESTORE) && !(g->f.mode & 0200) && !fstat(g->fd, &st)) (void)!fchmod(g->fd, st.st_mode & 07577);
        if (v9_close_fd(g->fd) && !bad) { vat_note(&g->t, g->rel, sys_classify(errno), "%s", sys_strerror(errno)); bad = 1; }
        if (!bad) vat_times(now, g->f.mtime, 0);
        if (!bad && g->tmp && vat_named(g->tmp, g->path, g->t.o->flags)) { vat_note(&g->t, g->rel, sys_classify(errno), "%s", sys_strerror(errno)); bad = 1; }
        if (bad) sys_unlink(now); else if (g->r) { g->r->files++; g->r->bytes += g->size; }
    }
    free(g->rel); free(g->path); free(g->tmp);
    g->rel = g->path = g->tmp = NULL; g->fd = -1; g->state = 0;
}
static int bx_get_entry(BxGot *g, const VacEntry *e, char *err, size_t errlen) {
    if (g->state) return bx_odd(err, errlen);
    if (++g->files > g->l.files) return vu_fail(err, errlen, VU_E_LIMIT, "more files and folders than the limit");
    const int file = e->kind == VAC_FILE || e->kind == VAC_HARDLINK;
    if (!*e->path) return file ? bx_odd(err, errlen) : VU_OK;         /* the root */
    int ok = 1;
    if (!vat_name_ok(e->path)) { vat_note(&g->t, e->path, VU_E_UNSUPPORTED, "no name for a file on this system"); ok = 0; }
    else if (!file && name_kind(e->path)) { vat_note(&g->t, e->path, VU_E_ARG, "%s", vat_kept(e->path)); ok = 0; }
    else if (vac_map_get(&g->seen, e->path)) { if (file || e->kind == VAC_SYMLINK) { vat_note(&g->t, e->path, VU_E_EXISTS, "another file with this name came already"); ok = 0; } else return VU_OK; }
    else vac_map_put(&g->seen, e->path, 1);
    if (ok) ok = bx_folders(g, e->path, e->kind != VAC_FOLDER);
    if (!file) {
        if (ok) VAC_PUSH(g->late, g->nlate, g->caplate, ((BxLate){vac_dup(e->path), e->kind == VAC_SYMLINK ? vac_dup(e->target) : NULL, e->mtime, e->mode}));
        return VU_OK;
    }
    g->state = 1; g->size = 0; g->rel = vac_dup(e->path);
    g->f = (VaxFile){.kind = VAC_FILE, .mode = e->mode, .mtime = e->mtime, .uid = e->uid, .gid = e->gid};
    if (!ok) return VU_OK;
    g->path = vac_join(g->t.dir, e->path);
    const int over = (g->t.o->flags & VAC_OVER) != 0 || name_kind(g->path);
    if (over) g->tmp = tmp_name(g->path, "new");
    g->fd = sys_open(over ? g->tmp : g->path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY | O_CLOEXEC | O_NOFOLLOW, (int)(e->mode & 0777) | 0200);
    if (g->fd < 0) { const int no = errno; vat_note(&g->t, e->path, no == EEXIST ? VU_E_EXISTS : sys_classify(no), "%s", no == EEXIST ? "it is there already" : sys_strerror(no)); }
    return VU_OK;
}
static int bx_got(void *who, char what, const uint8_t *p, uint32_t n, char *err, size_t errlen) {
    BxGot *g = (BxGot *)who;
    const VacBoxed *to = g->to;
    switch (what) {
    case 'e': {
        BxEntry b;
        if (n < sizeof b) break;
        memcpy(&b, p, sizeof b);
        const uint64_t nt = b.ntarget == UINT32_MAX ? 0 : b.ntarget;
        if (b.kind < VAC_FILE || b.kind > VAC_HARDLINK || sizeof b + (uint64_t)b.npath + nt != n || (b.kind == VAC_SYMLINK && !nt)) break;
        char *path = bx_word(p + sizeof b, b.npath), *target = b.ntarget == UINT32_MAX ? NULL : bx_word(p + sizeof b + b.npath, nt);
        int rc = path && (target || b.ntarget == UINT32_MAX) ? VU_OK : bx_odd(err, errlen);
        const VacEntry e = {.path = path, .kind = b.kind, .mode = b.mode & 07777, .size = b.size, .mtime = b.mtime, .content = b.content, .target = target, .uid = b.uid, .gid = b.gid};
        if (!rc && to->op == BX_GET) rc = bx_get_entry(g, &e, err, errlen);
        else if (!rc) rc = !to->see ? bx_odd(err, errlen) : to->see(to->who, &e) ? 1 : VU_OK;
        free(path); free(target);
        return rc;
    }
    case 'h': {
        BxHit b;
        if (n < sizeof b || !to->hit) break;
        memcpy(&b, p, sizeof b);
        if (sizeof b + (uint64_t)b.npath + b.ntext != n) break;
        char *path = bx_word(p + sizeof b, b.npath);
        if (!path) break;
        const VacHit h = {path, b.line, b.at, (const char *)p + sizeof b + b.npath, b.ntext};
        const int stop = to->hit(to->who, &h);
        free(path);
        return stop ? 1 : VU_OK;
    }
    case 'O':
        if (to->op == BX_SHOW && to->sink) return to->sink(to->who, p, n) ? vu_fail(err, errlen, VU_E_OTHER, "stopped") : VU_OK;
        if (to->op != BX_GET || !g->state) break;
        g->size += n; g->total += n;
        if (g->size > g->l.file || g->total > g->l.total) return vu_fail(err, errlen, VU_E_LIMIT, "more bytes come out than the limit");
        if (g->t.o->go && g->t.o->go(g->t.o->who, g->total, 0)) return vu_fail(err, errlen, VU_E_OTHER, "stopped");
        if (g->fd >= 0 && vat_put(g->fd, p, n)) { vat_note(&g->t, g->rel, sys_classify(errno), "%s", sys_strerror(errno)); const char *now = g->tmp ? g->tmp : g->path; v9_close_fd(g->fd); sys_unlink(now); g->fd = -1; }
        return VU_OK;
    case 'f': {
        int32_t bad;
        if (n < 4 || to->op != BX_GET || !g->state) break;
        memcpy(&bad, p, 4);
        if (bad) {
            char why[200] = "";
            for (uint32_t k = 4; k < n && k - 4 < sizeof why - 1; k++) why[k - 4] = p[k] < 32 || p[k] == 127 ? ' ' : (char)p[k];
            vat_note(&g->t, g->rel, VU_E_CORRUPT, "%s", why);
        }
        bx_file_end(g, bad != 0);
        return VU_OK;
    }
    case 'I': if (n != sizeof(VacInfo) || !to->info) break; memcpy(to->info, p, n); return VU_OK;
    case 'N': {
        BxNote b;
        if (n < sizeof b || !g->r) break;
        memcpy(&b, p, sizeof b);
        if (b.npath > n - sizeof b || b.code >= 0 || b.code < -1000) break;
        char *path = bx_word(p + sizeof b, b.npath);
        if (!path) break;
        char why[300] = "";
        for (uint32_t k = (uint32_t)sizeof b + b.npath, q = 0; k < n && q < sizeof why - 1; k++, q++) why[q] = p[k] < 32 || p[k] == 127 ? ' ' : (char)p[k];
        vac_note(g->r, path, b.code, "%s", why);
        free(path);
        return VU_OK;
    }
    case 'D': if (n != 16 || !g->r) break; memcpy(&g->r->files, p, 8); memcpy(&g->r->bytes, p + 8, 8); return VU_OK;
    default: break;
    }
    return bx_odd(err, errlen);
}
/* links last, so nothing was written through them; then rights and times of the folders, the innermost first */
static void bx_get_late(BxGot *g) {
    const int flags = g->t.o->flags;
    const mode_t mask = umask(0);
    umask(mask);
    for (uint64_t k = 0; k < g->nlate; k++) {
        const BxLate *l = &g->late[k];
        if (!l->target) continue;
        char *path = vac_join(g->t.dir, l->rel);
        VatEnt e = {l->rel, 0, VAC_NONE, 0};
        if (!(flags & VAC_LINKS_OUT) && vat_leads_out(l->rel, l->target)) vat_note(&g->t, l->rel, VU_E_PERM, "the link may lead out of the folder, to %s: left out", l->target);
        else if (vat_place(&g->t, &e, path)) {
            if (flags & VAC_OVER) sys_unlink(path);
            if (symlink(l->target, path)) vat_note(&g->t, l->rel, sys_classify(errno), "%s", sys_strerror(errno));
            else { if (g->r) g->r->files++; vat_times(path, l->mtime, 1); }
        }
        free(path);
    }
    for (uint64_t k = g->nlate; k--;) {
        const BxLate *l = &g->late[k];
        if (l->target) continue;
        char *path = vac_join(g->t.dir, l->rel);
        const uint32_t keep = flags & VAC_SETUID ? 07777 : 0777;
        if (!sys_is_link(path)) { (void)!chmod(path, (mode_t)(flags & VAC_RESTORE ? l->mode & keep : l->mode & keep & ~(uint32_t)mask)); vat_times(path, l->mtime, 0); }
        free(path);
    }
}
#endif
int vac_boxed(const char *file, const W5SafeOpt *safe, const VacBoxed *b, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !b || vt_is(file)) return vu_fail(err, errlen, VU_E_ARG, "an archive is needed");
#if BX_HERE
    BxGot g;
    memset(&g, 0, sizeof g);
    g.to = b; g.r = b->report; g.fd = -1;
    g.t.r = b->report; g.t.o = b->out ? b->out : &g.none; g.t.dir = b->dir; g.t.fd = -1;
    g.l = vax_limits(&g.t.o->limits);
    int rc = VU_OK;
    if (b->op < BX_LIST || b->op > BX_TEST || (b->op == BX_GET && (!b->dir || !*b->dir)) || (b->op == BX_SHOW && !b->sink)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (b->op == BX_GET) rc = vat_mkdirs(b->dir, err, errlen);
    if (rc) return rc;
    pthread_mutex_init(&g.t.mu, NULL);
    const uint64_t memory = 2 * g.l.memory + (2ull << 30);
    VcolSafeFound found = {0};
    rc = bx_run(file, safe, &found, (uint32_t)b->op, b->text, b->ntext, (uint32_t)(b->op == BX_GET ? g.t.o->flags : b->flags), b->number, memory, bx_got, &g, err, errlen);
    if (safe && rc >= 0) sf_tell(safe, &found, NULL);
    if (g.state) bx_file_end(&g, 1);                                  /* half a file is none */
    if (b->op == BX_GET && !rc) bx_get_late(&g);
    for (uint64_t k = 0; k < g.nlate; k++) { free(g.late[k].rel); free(g.late[k].target); }
    free(g.late); vac_map_free(&g.seen);
    pthread_mutex_destroy(&g.t.mu);
    if (rc == 1) { if (err && errlen) err[0] = 0; return VU_OK; }     /* the caller has seen enough */
    return rc;
#else
    (void)safe;
    return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: archives from others need a process that is locked in, which there is on Linux (x86-64, ARM64), macOS, FreeBSD and OpenBSD only", file);
#endif
}
#if !BX_HERE
int vcol_box_serve(void) { return 3; }
#endif
