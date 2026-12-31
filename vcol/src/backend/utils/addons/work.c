/* work.c: the second launcher: "vcol __work" runs a compiler, or what somebody built with it, for utils/versioning/external/code. launch.c includes it, and is explained there.
 *
 * What is different from an add-on: it may start programs, and write where it was told to. Everything else is closed: other files, the network, other processes.
 *
 *   the program that asked -> L "vcol __work" -> S, which looks after it -> C, which sets the locks and becomes the compiler -> all that it starts
 *
 * S is outside of the locks. It counts memory and threads of all that C started, and ends all of it when C has ended, when a limit is passed, or when L is gone, however that came. On Linux nothing gets away from it: what
 * loses its parent becomes its child. While anything of it runs, S holds a lock on the file hold=, so whoever asks next knows when the folder is quiet.
 *
 *              files              network            memory, threads                      what gets away
 *   Linux      Landlock           seccomp            S and limits of the kernel           nothing
 *   macOS      sandbox profile    sandbox profile    S, five times in a second            a program that leaves its group at once
 *   Windows    -                  -                  job object                           nothing
 *   others     -                  -                  S                                    as macOS
 *
 * Words: dir= (where it starts) write= read= (may be there often; to read is also to run) net= (0 none, 1 the network, 2 only its own local stream sockets, which it may make and wait on but never connect to, as LibreOffice needs them) sock= (a folder where it may only make sockets, nothing else; at most 4) less= (0, 1) memory= (MiB of all together) threads= hold= parent= -- words..   The environment goes over as it is.
 * First line on the error output: "locks" and those that hold. less=1: one that cannot be set is left out; else nothing runs. What is said by the launcher begins with "vcol: "; the program says all of its own on the output */
enum { LW_READS = 64, LW_WRITES = 16, LW_SOCKS = 4, LW_WORDS = 20000 };
typedef struct { const char *dir, *read[LW_READS], *write[LW_WRITES], *sock[LW_SOCKS], *hold; int nread, nwrite, nsock, net, less, threads, n; uint64_t memory; long parent; char **words; } LwAsk;
static int lw_ask(int argc, char **argv, LwAsk *a) {
    int k = 0; memset(a, 0, sizeof *a);
    for (; k < argc && strcmp(argv[k], "--"); k++) {
        const char *v = strchr(argv[k], '='); if (!v) return -1;
        const size_t n = (size_t)(v++ - argv[k]);
#define LW_IS(w) (n == sizeof(w) - 1 && !memcmp(argv[k], w, n))
        if (LW_IS("dir")) a->dir = v; else if (LW_IS("hold")) a->hold = v;
        else if (LW_IS("read")) { if (a->nread == LW_READS) return -1; a->read[a->nread++] = v; } else if (LW_IS("write")) { if (a->nwrite == LW_WRITES) return -1; a->write[a->nwrite++] = v; }
        else if (LW_IS("sock")) { if (a->nsock == LW_SOCKS) return -1; a->sock[a->nsock++] = v; }
        else {
            char *end; const unsigned long long x = strtoull(v, &end, 10); if (end == v || *end) return -1;
            if (LW_IS("net")) { if (x > 2) return -1; a->net = (int)x; } else if (LW_IS("less")) a->less = x != 0; else if (LW_IS("memory")) a->memory = x; else if (LW_IS("threads")) a->threads = x < 100000 ? (int)x : 100000; else if (LW_IS("parent")) a->parent = (long)x; else return -1;
        }
#undef LW_IS
    }
    if (k == argc || !a->dir || !a->hold || a->memory < 16 || a->memory > 1 << 24 || a->threads < 1) return -1;
    a->words = argv + k + 1; a->n = argc - k - 1; return a->n >= 1 && a->n <= LW_WORDS ? 0 : -1;
}
enum { LW_FILES = 1, LW_NETWORK = 2 };

#ifndef _WIN32
#include <poll.h>
#include <dirent.h>
#include <sys/file.h>
#ifdef __linux__
#include <sys/sysinfo.h>
#endif

/* ================================================================ Linux */
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
static const char *const lw_system[] = {"/usr", "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/nix/store", "/gnu/store", "/etc/ld.so.cache", "/etc/ld.so.conf", "/etc/ld.so.conf.d", "/etc/alternatives", "/etc/localtime", "/etc/ssl", "/etc/ca-certificates", "/etc/pki", "/etc/mime.types",
    "/etc/os-release", "/etc/lsb-release", "/etc/debian_version", "/etc/redhat-release", "/etc/fedora-release", "/etc/arch-release", "/etc/alpine-release",      /* which system this is: pip chooses files by it */

    "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom", "/proc/self", "/proc/meminfo", "/proc/cpuinfo", "/proc/stat", "/proc/loadavg", "/proc/version", "/proc/filesystems", "/sys/devices/system/cpu", "/sys/fs/cgroup", "/sys/kernel/mm/transparent_hugepage"};
static const char *const lw_names[] = {"/etc/resolv.conf", "/etc/hosts", "/etc/nsswitch.conf", "/etc/host.conf", "/etc/gai.conf", "/etc/services"};      /* only with the network */
static int lw_files(const LwAsk *a) {                                 /* 0; -1 with errno */
    const long abi = syscall(LL_CREATE, NULL, (size_t)0, 1u); if (abi < 1) return -1;
    const uint64_t known = LL_V1 | (abi >= 2 ? LL_REFER : 0) | (abi >= 3 ? LL_TRUNCATE : 0) | (abi >= 5 ? LL_IOCTL : 0), see = LL_READ_FILE | LL_READ_DIR | LL_EXECUTE, all = known & ~(uint64_t)(1 << 6 | 1 << 11);      /* no devices */
    const LaRules r = {known, abi >= 4 && a->net != 1 ? 3 : 0, abi >= 6 ? 3 : 0};                 /* local sockets: no TCP, and no abstract names outside (version 6) */ const int rules = (int)syscall(LL_CREATE, &r, (size_t)(abi >= 6 ? 24 : abi >= 4 ? 16 : 8), 0u); if (rules < 0) return -1;
    int bad = la_let(rules, "/dev/null", LL_READ_FILE | 1 << 1 | LL_TRUNCATE | LL_IOCTL, known, 0);
    for (int k = 0; !bad && k < a->nwrite; k++) bad = la_let(rules, a->write[k], all, known, 1);
    for (int k = 0; !bad && k < a->nread; k++) bad = la_let(rules, a->read[k], see, known, 1);
    for (int k = 0; !bad && k < a->nsock; k++) bad = la_let(rules, a->sock[k], (uint64_t)1 << 9, known, 1);      /* sock=: only to make sockets there (MAKE_SOCK); LibreOffice puts its pipe in /tmp, whatever TMPDIR says */
    for (size_t k = 0; !bad && k < sizeof lw_system / sizeof *lw_system; k++) bad = la_let(rules, lw_system[k], see, known, 0);
    for (size_t k = 0; !bad && a->net == 1 && k < sizeof lw_names / sizeof *lw_names; k++) bad = la_let(rules, lw_names[k], see, known, 0);
    if (!bad) bad = syscall(LL_RESTRICT, rules, 0u) != 0;
    const int e = errno; close(rules); errno = e; return bad ? -1 : 0;
}
typedef struct { struct sock_filter f[400]; unsigned short n; } LwRules;
static void lw_op(LwRules *r, uint32_t code, uint32_t k, uint32_t yes, uint32_t no) { r->f[r->n++] = (struct sock_filter){(unsigned short)code, (unsigned char)yes, (unsigned char)no, k}; }
static void lw_load(LwRules *r, size_t at) { lw_op(r, BPF_LD | BPF_W | BPF_ABS, (uint32_t)at, 0, 0); }
static void lw_if(LwRules *r, uint32_t op, uint32_t v, uint32_t yes, uint32_t no) { lw_op(r, BPF_JMP | op | BPF_K, v, yes, no); }
static void lw_say(LwRules *r, int e) { lw_op(r, BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((uint32_t)e & SECCOMP_RET_DATA), 0, 0); }
static void lw_let(LwRules *r) { lw_op(r, BPF_RET | BPF_K, SECCOMP_RET_ALLOW, 0, 0); }
static void lw_not(LwRules *r, int nr, int e) { lw_if(r, BPF_JEQ, (uint32_t)nr, 0, 1); lw_say(r, e); }
#define LW_ARG(k) offsetof(struct seccomp_data, args[k])              /* the lower half, on both processors */
static int lw_calls(const LwAsk *a) {
    LwRules r; r.n = 0; lw_load(&r, offsetof(struct seccomp_data, arch));
#if defined(__x86_64__)
    lw_if(&r, BPF_JEQ, AUDIT_ARCH_X86_64, 1, 0);
#else
    lw_if(&r, BPF_JEQ, AUDIT_ARCH_AARCH64, 1, 0);
#endif
    lw_op(&r, BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS, 0, 0); lw_load(&r, offsetof(struct seccomp_data, nr)); lw_if(&r, BPF_JGE, 0x40000000u, 0, 1); lw_op(&r, BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS, 0, 0);
    /* other processes, the kernel, a world of its own. Unlike an add-on it may change rights and times of its files, and make groups of processes */
    static const int never[] = {
        SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev, SYS_kcmp, SYS_unshare, SYS_setns, SYS_mount, SYS_umount2, SYS_pivot_root, SYS_chroot, SYS_bpf, SYS_perf_event_open, SYS_userfaultfd, SYS_keyctl, SYS_add_key,
        SYS_request_key, SYS_name_to_handle_at, SYS_open_by_handle_at, SYS_fanotify_init, SYS_setuid, SYS_setgid, SYS_setreuid, SYS_setregid, SYS_setresuid, SYS_setresgid, SYS_setgroups, SYS_capset, SYS_personality,
        SYS_shmget, SYS_shmat, SYS_shmctl, SYS_msgget, SYS_msgsnd, SYS_msgrcv, SYS_msgctl, SYS_semget, SYS_semop, SYS_semctl, SYS_mq_open, SYS_mq_unlink, SYS_quotactl, SYS_swapon, SYS_swapoff, SYS_reboot, SYS_init_module,
        SYS_finit_module, SYS_delete_module, SYS_kexec_load, SYS_acct, SYS_syslog, 428, 429, 430, 431, 432, 433 /* the newer ways to mount */, 438 /* pidfd_getfd */, 440 /* process_madvise */, 442 /* mount_setattr */};
    /* posix_spawn of glibc sets the effective number to the own one when it is asked to (make 4.3 does): that changes nothing, and is let through */
    const uint32_t own[2][2] = {{SYS_setresuid, (uint32_t)getuid()}, {SYS_setresgid, (uint32_t)getgid()}};
    for (int k = 0; k < 2; k++) { lw_if(&r, BPF_JEQ, own[k][0], 0, 8); lw_load(&r, LW_ARG(0)); lw_if(&r, BPF_JEQ, ~0u, 0, 4); lw_load(&r, LW_ARG(1)); lw_if(&r, BPF_JEQ, own[k][1], 0, 2); lw_load(&r, LW_ARG(2)); lw_if(&r, BPF_JEQ, ~0u, 1, 0); lw_say(&r, EPERM); lw_let(&r); }
    for (size_t k = 0; k < sizeof never / sizeof *never; k++) lw_not(&r, never[k], EPERM);
    static const int unknown[] = {424, 434 /* signals by handles of processes */, 425, 426, 427 /* io_uring: it would go around this list */, 435 /* clone3 has its wishes in memory */};
    for (size_t k = 0; k < sizeof unknown / sizeof *unknown; k++) lw_not(&r, unknown[k], ENOSYS);
    lw_if(&r, BPF_JEQ, SYS_clone, 0, 4); lw_load(&r, LW_ARG(0)); lw_if(&r, BPF_JSET, 0x7E020000u, 0, 1); lw_say(&r, EPERM); lw_let(&r);
    /* a pair of datagram sockets could still write to a socket with a name */
    lw_if(&r, BPF_JEQ, SYS_socketpair, 0, 6); lw_load(&r, LW_ARG(1)); lw_op(&r, BPF_ALU | BPF_AND | BPF_K, 0xF, 0, 0); lw_if(&r, BPF_JEQ, 2 /* SOCK_DGRAM */, 0, 1); lw_say(&r, EPERM); lw_let(&r); lw_let(&r);
    /* net=2: it may make a socket of its own and wait on it (LibreOffice's pipe), but never reach one outside: behind a socket with a path may be the session bus,
       which starts programs outside the locks, or Docker, and Landlock does not stop connect() there. So: only AF_UNIX streams, and every connect() finds nobody
       (as a dead pipe would). Without connect, a stream socket cannot send anywhere; datagrams, which could send to a path, are not made at all */
    if (a->net == 2) {
        lw_if(&r, BPF_JEQ, SYS_socket, 0, 7); lw_load(&r, LW_ARG(0)); lw_if(&r, BPF_JEQ, 1 /* AF_UNIX */, 0, 3); lw_load(&r, LW_ARG(1)); lw_op(&r, BPF_ALU | BPF_AND | BPF_K, 0xF, 0, 0);
        lw_if(&r, BPF_JEQ, 1 /* SOCK_STREAM */, 1, 0); lw_say(&r, EAFNOSUPPORT); lw_let(&r);
        lw_not(&r, SYS_connect, ECONNREFUSED);
    }
    else if (a->net) { lw_if(&r, BPF_JEQ, SYS_socket, 0, 6); lw_load(&r, LW_ARG(0)); lw_if(&r, BPF_JEQ, AF_INET, 3, 0); lw_if(&r, BPF_JEQ, AF_INET6, 2, 0); lw_if(&r, BPF_JEQ, 16 /* AF_NETLINK: names of hosts */, 1, 0); lw_say(&r, EAFNOSUPPORT); lw_let(&r); }      /* never sockets with names in the file system: behind them are services of this computer */
    else { static const int net[] = {SYS_socket, SYS_connect, SYS_bind, SYS_listen}; for (size_t k = 0; k < sizeof net / sizeof *net; k++) lw_not(&r, net[k], EPERM); }
    lw_let(&r); const struct sock_fprog p = {r.n, r.f}; return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p, 0, 0) ? -1 : 0;
}
static int lw_lock(const LwAsk *a, int *held) {
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) && !a->less) return la_no("the locks of this system are not there: %s", strerror(errno));
    if (!lw_files(a)) *held |= LW_FILES; else if (!a->less) return la_no("the lock for files (Landlock) cannot be set here: %s", strerror(errno));
    if (!lw_calls(a)) *held |= LW_NETWORK; else if (!a->less) return la_no("the lock for the network and other processes (seccomp) cannot be set here: %s", strerror(errno));
    if (*held & LW_FILES) { const int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (fd >= 0) return close(fd), la_no("the lock for files was set and does not hold"); }
    if (*held & LW_NETWORK && a->net != 1) { const int fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd >= 0) return close(fd), la_no("the lock for the network was set and does not hold"); }
    return 0;
}

/* ================================================================ macOS */
#elif defined(__APPLE__)
static int lw_lock(const LwAsk *a, int *held) {
    char *t = NULL, *why = NULL, name[2 * (LW_READS + LW_WRITES)][12]; size_t size = 0; const char *p[2 * (LW_READS + LW_WRITES) + 1]; int n = 0; FILE *f = open_memstream(&t, &size); if (!f) return la_no("out of memory");
    fputs("(version 1)\n(deny default)\n(allow sysctl-read)\n(allow signal (target same-sandbox))\n(allow process-fork)\n(allow process-info* (target same-sandbox))\n(allow file-read-metadata)\n(allow file-map-executable)\n(allow file-ioctl (literal \"/dev/null\"))\n(allow file-read* file-write-data (literal \"/dev/null\"))\n"
          "(allow file-read* process-exec (subpath \"/usr\") (subpath \"/bin\") (subpath \"/sbin\") (subpath \"/System\") (subpath \"/Library/Developer\") (subpath \"/Applications/Xcode.app\") (subpath \"/opt/homebrew\") (subpath \"/nix/store\"))\n"
          "(allow file-read* (literal \"/\") (subpath \"/private/var/db/dyld\") (subpath \"/private/var/db/xcode_select_link\") (subpath \"/private/etc/ssl\") (literal \"/dev/zero\") (literal \"/dev/random\") (literal \"/dev/urandom\"))\n", f);
    if (a->net == 2) fputs("(allow system-socket)\n(allow network-bind network-inbound (local unix-socket))\n", f);      /* as on Linux: its own socket, no way to one outside */
    else if (a->net) fputs("(allow network-outbound (remote ip))\n(allow system-socket)\n(allow file-read* (literal \"/private/etc/resolv.conf\") (literal \"/private/etc/hosts\"))\n(allow network-outbound (literal \"/private/var/run/mDNSResponder\"))\n(allow mach-lookup (global-name \"com.apple.trustd\") (global-name \"com.apple.SystemConfiguration.configd\"))\n", f);
    for (int k = 0; k < a->nwrite + a->nread; k++) {
        const int w = k < a->nwrite; char *real = realpath(w ? a->write[k] : a->read[k - a->nwrite], NULL); if (!real) { fclose(f); free(t); return la_no("%s: %s", w ? a->write[k] : a->read[k - a->nwrite], strerror(errno)); }
        snprintf(name[n / 2], sizeof name[0], "P%d", k); p[n] = name[n / 2]; p[n + 1] = real; n += 2; fprintf(f, "(allow file-read* process-exec%s (subpath (param \"P%d\")))\n", w ? " file-write* file-ioctl" : "", k);
    }
    p[n] = NULL; fclose(f); const int bad = sandbox_init_with_parameters(t, 0, p, &why); for (int k = 1; k < n; k += 2) free((void *)(uintptr_t)p[k]);
    free(t); if (bad) { if (!a->less) la_no("the locks of macOS cannot be set: %s", why ? why : "it does not say why"); if (why) sandbox_free_error(why); return a->less ? 0 : LA_FAILED; }
    *held = LW_FILES | LW_NETWORK; int fd = open("/etc/passwd", O_RDONLY | O_CLOEXEC); if (fd >= 0) return close(fd), la_no("the lock for files was set and does not hold");
    if (a->net != 1) { struct sockaddr_in to; memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(9); to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd >= 0) { const int open = !connect(fd, (struct sockaddr *)&to, sizeof to); close(fd); if (open) return la_no("the lock for the network was set and does not hold"); } }
    return 0;
}
#else
static int lw_lock(const LwAsk *a, int *held) { *held = 0; return a->less ? 0 : la_no("this system has no locks for files and network that Vcol can set"); }
#endif

/* ================================================================ looking after it */

typedef struct { pid_t pid, up; uint64_t kib, threads; int ours; } LwOne;
static int lw_by_pid(const void *a, const void *b) { const pid_t x = ((const LwOne *)a)->pid, y = ((const LwOne *)b)->pid; return (x > y) - (x < y); }
static int lw_find(const LwOne *l, int n, pid_t pid) { int a = 0, b = n; while (a < b) { const int m = a + (b - a) / 2; if (l[m].pid < pid) a = m + 1; else b = m; } return a < n && l[a].pid == pid ? a : -1; }
#ifdef __linux__
static int lw_under(pid_t up, pid_t top, const LwOne *l, int n) { for (int turn = 0; turn < 64 && up > 1; turn++) { if (up == top) return 1; int k = n - 1; while (k >= 0 && l[k].pid != up) k--; if (k < 0) return 0; up = l[k].up; } return 0; }
#endif
/* last: also puts them behind all others. All processes below `top`, with memory and threads -> how many. l: free() */
static int lw_below(pid_t top, LwOne **out, int last) {
    LwOne *l = NULL; int n = 0, room = 0; (void)last;
#if defined(__linux__)
    DIR *d = opendir("/proc"); struct dirent *e; static long page; if (!page) page = sysconf(_SC_PAGESIZE) / 1024;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        char at[64], b[1024]; snprintf(at, sizeof at, "/proc/%.20s/stat", e->d_name); const int fd = open(at, O_RDONLY | O_CLOEXEC); if (fd < 0) continue;
        const ssize_t k = read(fd, b, sizeof b - 1); close(fd); if (k <= 0) continue;
        b[k] = 0; const char *s = strrchr(b, ')'); char state; long up, threads, rss; if (!s || sscanf(s + 1, " %c %ld %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %ld %*d %*u %*u %ld", &state, &up, &threads, &rss) != 4) continue;
        if (n == room) { LwOne *m = (LwOne *)realloc(l, (size_t)(room = room ? room * 2 : 512) * sizeof *l); if (!m) break; l = m; }
        if (last && up != 1 && lw_under((pid_t)up, top, l, n)) setpriority(PRIO_PROCESS, (id_t)atol(e->d_name), 19);
        l[n++] = (LwOne){(pid_t)atol(e->d_name), (pid_t)up, state == 'Z' ? 0 : (uint64_t)rss * (uint64_t)page, (uint64_t)threads, 0};
    }
    if (d) closedir(d);
#elif defined(__APPLE__)
    pid_t all[8192]; const int k = proc_listallpids(all, sizeof all); l = (LwOne *)calloc((size_t)(k > 0 ? k : 1), sizeof *l); (void)room;
    for (int i = 0; l && i < k; i++) { struct proc_taskallinfo t; if (proc_pidinfo(all[i], PROC_PIDTASKALLINFO, 0, &t, sizeof t) == (int)sizeof t) l[n++] = (LwOne){all[i], (pid_t)t.pbsd.pbi_ppid, t.ptinfo.pti_resident_size / 1024, (uint64_t)t.ptinfo.pti_threadnum, 0}; }
#else
    (void)top; (void)room;
#endif
    int m = 0; if (n > 1) qsort(l, (size_t)n, sizeof *l, lw_by_pid);
    for (int k = 0; k < n; k++) {                                     /* up to one that is known; then all of the way are known. 1: ours, 2: not, 3: on the way (numbers used anew could make a ring) */
        int i = k, is = 0; while (i >= 0 && !l[i].ours) { l[i].ours = 3; if (l[i].up == top) { is = 1; break; } i = lw_find(l, n, l[i].up); }
        if (!is) is = i >= 0 && l[i].ours == 1;
        for (i = k; i >= 0 && l[i].ours == 3;) { l[i].ours = is ? 1 : 2; i = l[i].up == top ? -1 : lw_find(l, n, l[i].up); }
    }
    for (int k = 0; k < n; k++) if (l[k].ours == 1) l[m++] = l[k];
    *out = l; return m;
}
static unsigned long lw_all(void) {                                   /* threads of the whole computer: one call, however many there are. 0: this system does not say. Linux counts to 65535 here and begins again; then the looks in turn are left */
#ifdef __linux__
    struct sysinfo s; return sysinfo(&s) ? 0 : s.procs;
#else
    return 0;
#endif
}
static void lw_end(pid_t it) {                                        /* until nothing is left */
    kill(-it, SIGKILL);
    for (int turn = 0; turn < 500; turn++) {
        LwOne *l; int st, left = 0; const int n = lw_below(getpid(), &l, 1); for (int k = 0; k < n; k++) if (l[k].threads) { kill(l[k].pid, SIGKILL); left++; }
        free(l); while (waitpid(-1, &st, WNOHANG) > 0) {}
        if (!left) return;
        const struct timespec t = {0, turn < 50 ? 1000000 : 10000000}; nanosleep(&t, NULL);
    }
}
#ifdef __linux__
static uint64_t lw_mine(void) {                                       /* threads of this account now: RLIMIT_NPROC counts all of them */
    uint64_t all = 0; DIR *d = opendir("/proc"); struct dirent *e; struct stat st; const uid_t me = getuid();
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9' || fstatat(dirfd(d), e->d_name, &st, 0) || st.st_uid != me) continue;
        char at[64], b[1024]; long threads = 1; snprintf(at, sizeof at, "/proc/%.20s/stat", e->d_name); const int fd = open(at, O_RDONLY | O_CLOEXEC); if (fd < 0) continue;
        const ssize_t k = read(fd, b, sizeof b - 1); close(fd); if (k > 0) { b[k] = 0; const char *s = strrchr(b, ')'); if (s) (void)!sscanf(s + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %ld", &threads); } all += (uint64_t)(threads > 0 ? threads : 1);
    }
    if (d) closedir(d);
    return all;
}
#endif
static void lw_limit(int what, uint64_t most) { struct rlimit r; if (getrlimit(what, &r)) return; if (r.rlim_max == RLIM_INFINITY || r.rlim_max > most) r.rlim_max = (rlim_t)most; r.rlim_cur = r.rlim_max; setrlimit(what, &r); }
extern char **environ;
static int lw_become(const LwAsk *a) {                                /* C */
    int held = 0; if (chdir(a->dir)) return la_no("%s: %s", a->dir, strerror(errno));
#ifdef __linux__
    const uint64_t mine = lw_mine(); lw_limit(RLIMIT_NPROC, mine + (uint64_t)a->threads + 2048);      /* S counts exactly. This one only holds what is faster than S, and other programs of this account may begin threads meanwhile */
    lw_limit(RLIMIT_DATA, a->memory << 20);
#endif
    lw_limit(RLIMIT_CORE, 0); lw_limit(RLIMIT_FSIZE, 16ull << 30); lw_limit(RLIMIT_NOFILE, 8192);
    const int rc = lw_lock(a, &held); if (rc) return rc;
    fprintf(stderr, "locks%s%s\n", held & LW_FILES ? " files" : "", held & LW_NETWORK ? " network" : ""); fflush(stderr);
    const int say = fcntl(2, F_DUPFD_CLOEXEC, 3); if (say < 0 || dup2(1, 2) < 0) return la_no("no room for its output: %s", strerror(errno));
    execve(a->words[0], a->words, environ);
    const int e = errno; dup2(say, 2); return la_no("%s cannot be started: %s", a->words[0], strerror(e));
}
static int lw_look(const LwAsk *a, int life) {                        /* S. life: a pipe that ends with L */
    const int hold = open(a->hold, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600); int state = 0; if (hold < 0 || flock(hold, LOCK_EX | LOCK_NB)) return la_no("%s: something still runs there", a->hold);
#ifdef __linux__
    if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0)) return la_no("this system cannot hold together what a program starts: %s", strerror(errno));
#endif
    unsigned long before = lw_all();
    const pid_t it = fork(); if (it < 0) return la_no("no process: %s", strerror(errno));
    if (!it) {
        close(life); setpgid(0, 0);
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        _exit(lw_become(a));
    }
    setpgid(it, it); close(0); close(1); int over = 0, code = 124;
    while (!over) {
        struct pollfd p = {life, POLLIN, 0}; int st; pid_t r; const int gone = poll(&p, 1, 30) > 0;
        while ((r = waitpid(-1, &st, WNOHANG)) > 0) if (r == it) { state = st; over = 1; code = WIFEXITED(state) ? WEXITSTATUS(state) : 128 + (WIFSIGNALED(state) ? WTERMSIG(state) : 0); }
        if (gone) { over = 1; break; }
        /* looked at about five times in a second; and at once when this computer has that many threads more than before. One that multiplies without end leaves us hardly any time of the processor, so its group goes behind all others from then on.
         * Not SIGSTOP: a program that waits with WUNTRACED sees its children stopped, and a harmless one may be meant (the threads can be those of somebody else) */
        static int turn; const unsigned long all = lw_all(); const int many = all > before + (unsigned long)a->threads; if (over || (turn++ % 7 && !many)) continue;
        if (many) { setpriority(PRIO_PGRP, (id_t)it, 19); before = all; }
        LwOne *l; uint64_t kib = 0, threads = 0; const int n = lw_below(getpid(), &l, many); for (int k = 0; k < n; k++) { kib += l[k].kib; threads += l[k].threads; } free(l);
        if (kib >> 10 > a->memory) { la_no("it needs more than %llu MiB of memory", (unsigned long long)a->memory); over = 1; code = 124; }
        else if (threads > (uint64_t)a->threads) { la_no("it has more than %d threads and processes", a->threads); over = 1; code = 124; }
    }
    lw_end(it); return code;
}
static int vcol_work_launch(int argc, char **argv) {                  /* L */
    LwAsk a; int life[2], state = 0; if (lw_ask(argc, argv, &a)) return la_no("this is how Vcol starts compilers, and nothing for people");
    signal(SIGPIPE, SIG_DFL); signal(SIGCHLD, SIG_DFL); sigset_t none; sigemptyset(&none); sigprocmask(SIG_SETMASK, &none, NULL); la_close_from(3);
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
    if (a.parent && getppid() != (pid_t)a.parent) return la_no("the program that asked for this has ended");
    if (pipe(life)) return la_no("no pipe: %s", strerror(errno));
    const pid_t look = fork(); if (look < 0) return la_no("no process: %s", strerror(errno));
    if (!look) { close(life[1]); setpgid(0, 0); _exit(lw_look(&a, life[0])); }
    close(life[0]); close(0); close(1);
    for (;;) {
        const pid_t r = waitpid(look, &state, WNOHANG); if (r == look || (r < 0 && errno != EINTR)) break;
        if (a.parent && getppid() != (pid_t)a.parent) return LA_FAILED;      /* S sees it by the pipe */
        const struct timespec t = {0, 5000000}; nanosleep(&t, NULL);
    }
    return WIFEXITED(state) ? WEXITSTATUS(state) : 124;
}
#else

/* ================================================================ Windows: no lock for files and network that compilers are known to live with. So only with less=1 */
static int vcol_work_launch(int argc, char **argv) {
    LwAsk a; if (lw_ask(argc, argv, &a)) return la_no("this is how Vcol starts compilers, and nothing for people");
    if (!a.less) return la_no("on Windows there are no locks for files and network that Vcol can set around a compiler");
    wchar_t *line = (wchar_t *)calloc(32768, sizeof *line), *dir = sys_wide(a.dir); if (!line || !dir) return la_no("out of memory");
    for (int k = 0; k < a.n; k++) {                                   /* \ counts only in front of a quote */
        wchar_t *x = sys_wide(a.words[k]); size_t n = wcslen(line), back = 0; if (!x || n + 2 * wcslen(x) + 4 > 32767) return la_no("too many words");
        if (k) line[n++] = L' ';
        line[n++] = L'"'; for (const wchar_t *p = !k && !wcsncmp(x, L"\\\\?\\", 4) ? x + 4 : x; *p; p++) { if (*p == L'\\') back++; else { if (*p == L'"') for (back++; back; back--) line[n++] = L'\\'; back = 0; } line[n++] = *p; }
        while (back--) line[n++] = L'\\';
        line[n++] = L'"'; line[n] = 0; free(x);
    }
    HANDLE job = CreateJobObjectW(NULL, NULL); JOBOBJECT_EXTENDED_LIMIT_INFORMATION l; memset(&l, 0, sizeof l); l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION | JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    l.JobMemoryLimit = (SIZE_T)(a.memory << 20); l.BasicLimitInformation.ActiveProcessLimit = (DWORD)a.threads; if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &l, sizeof l)) return la_wno("the limits cannot be set");
    STARTUPINFOW s; PROCESS_INFORMATION p; memset(&s, 0, sizeof s); memset(&p, 0, sizeof p); s.cb = sizeof s; s.dwFlags = STARTF_USESTDHANDLES; s.hStdInput = GetStdHandle(STD_INPUT_HANDLE); s.hStdOutput = s.hStdError = GetStdHandle(STD_OUTPUT_HANDLE);
    SetHandleInformation(s.hStdInput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT); SetHandleInformation(s.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT); SetHandleInformation(GetStdHandle(STD_ERROR_HANDLE), HANDLE_FLAG_INHERIT, 0);
    fputs("locks\n", stderr); fflush(stderr);
    if (!CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, NULL, !wcsncmp(dir, L"\\\\?\\", 4) ? dir + 4 : dir, &s, &p)) return la_wno(a.words[0]);
    if (!AssignProcessToJobObject(job, p.hProcess)) { TerminateProcess(p.hProcess, LA_FAILED); return la_wno("the limits cannot be set"); }
    CloseHandle(s.hStdInput); CloseHandle(s.hStdOutput); ResumeThread(p.hThread); HANDLE wait[2] = {p.hProcess, OpenProcess(SYNCHRONIZE, FALSE, (DWORD)a.parent)}; WaitForMultipleObjects(wait[1] ? 2 : 1, wait, FALSE, INFINITE);
    DWORD code = 124; if (WaitForSingleObject(p.hProcess, 0) == WAIT_OBJECT_0) GetExitCodeProcess(p.hProcess, &code);
    TerminateJobObject(job, LA_FAILED); return code <= 255 ? (int)code : 1;
}
#endif
