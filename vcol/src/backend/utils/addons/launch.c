/* launch.c: the launcher of add-ons. The program vcol does nothing else when it is started as "vcol __addon": it sets the locks and becomes the wrapper of the add-on, or starts it. utils/cmd/addon.c
 * includes it. The port in Rust (_safe/addons/src/process.rs) starts it and has its pipes; the add-on gets them as its standard input, output and error output.
 *
 * The locks are set here, before the first byte of the add-on runs, so that they hold for every language and no add-on can leave them out.
 *
 *              files                             network                programs                              memory
 *   Linux      Landlock                          seccomp                seccomp, and Landlock for execute     RLIMIT_DATA
 *   macOS      sandbox profile                   sandbox profile        sandbox profile                       looked at ten times in a second
 *   Windows    AppContainer                      AppContainer           child process policy, job object       job object
 *   others     none: an add-on starts only when its owner has allowed that all locks are missing
 *
 * A lock that cannot be set, or that was tried and does not hold, is an error, unless the owner has allowed that it is missing (without=).
 *
 * Hardware (devices=) is open only when the owner has said so for this add-on: graphics cards and chips for networks, which make decoding and detection faster. Then the add-on also reaches the driver, a
 * large program inside the system; that is why it needs a yes of its own.
 *
 * Words: folder= (Vcol's copy of the add-on) work= (an empty folder, where it starts) run= (the wrapper) with= (its interpreter) memory= (MiB) without= (bits) devices= (bits) threads= helpers= (0, 1) parent= (process) -- words.. */
enum { LA_FILES = 1, LA_NETWORK = 2, LA_PROGRAMS = 4, LA_MEMORY = 8, LA_ALL = 15 };      /* as in _safe/addons/src/conditions.rs */
enum { LA_GPU = 1, LA_NPU = 2 };                                     /* the same */
enum { LA_FAILED = 125 };                                            /* from 120 on the port knows that it was not the add-on that ended */
typedef struct { const char *folder, *work, *run, *with; uint64_t memory; int without, helpers, devices, threads; long parent; char **words; int n; } LaAsk;
static int la_no(const char *format, ...) {
    va_list a;
    va_start(a, format); fputs("vcol: ", stderr); vfprintf(stderr, format, a); fputc('\n', stderr); va_end(a);
    return LA_FAILED;
}
static int la_ask(int argc, char **argv, LaAsk *a) {
    memset(a, 0, sizeof *a);
    int k = 0;
    for (; k < argc && strcmp(argv[k], "--"); k++) {
        const char *v = strchr(argv[k], '=');
        if (!v) return -1;
        const size_t n = (size_t)(v++ - argv[k]);
#define LA_IS(w) (n == sizeof(w) - 1 && !memcmp(argv[k], w, n))
        if (LA_IS("folder")) a->folder = v; else if (LA_IS("work")) a->work = v; else if (LA_IS("run")) a->run = v; else if (LA_IS("with")) a->with = v;
        else {
            char *end;
            const unsigned long long x = strtoull(v, &end, 10);
            if (end == v || *end) return -1;
            if (LA_IS("memory")) a->memory = x; else if (LA_IS("without")) a->without = (int)(x & LA_ALL); else if (LA_IS("devices")) a->devices = (int)(x & (LA_GPU | LA_NPU)); else if (LA_IS("threads")) a->threads = x < 1024 ? (int)x : 1024; else if (LA_IS("helpers")) a->helpers = x != 0; else if (LA_IS("parent")) a->parent = (long)x; else return -1;
        }
#undef LA_IS
    }
    if (k == argc || !a->folder || !a->work || !a->run || a->memory < 16 || a->memory > 1 << 20) return -1;
    a->words = argv + k + 1; a->n = argc - k - 1;
    return a->n >= 1 && a->n <= 64 ? 0 : -1;
}

#ifndef _WIN32
#include <fcntl.h>
#include <pwd.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

/* the folder that an interpreter needs beside its own file: /opt/py for /opt/py/bin/python. NULL: none, or one that holds more than programs. free() */
static char *la_prefix(const char *with) {
    char *p = v9_strdup(with), *cut;
    for (int k = 0; p && k < 2; k++) {
        if (!(cut = strrchr(p, '/')) || cut == p) { free(p); return NULL; }
        *cut = 0;
        if (!k && strcmp(strrchr(p, '/') ? strrchr(p, '/') + 1 : p, "bin")) { free(p); return NULL; }
    }
    const struct passwd *me = getpwuid(getuid());
    if (p && me && me->pw_dir && !strncmp(me->pw_dir, p, strlen(p)) && (me->pw_dir[strlen(p)] == 0 || me->pw_dir[strlen(p)] == '/')) { free(p); return NULL; }      /* ~/bin: that would be everything the user has */
    return p;
}
static void la_limits(void) {
    const struct { int what; uint64_t most; } l[] = {{RLIMIT_CORE, 0}, {RLIMIT_FSIZE, 0}, {RLIMIT_CPU, 3600}, {RLIMIT_NOFILE, 1024}};
    for (size_t k = 0; k < sizeof l / sizeof *l; k++) {
        struct rlimit r;
        if (getrlimit(l[k].what, &r)) continue;
        if (r.rlim_max == RLIM_INFINITY || r.rlim_max > l[k].most) r.rlim_max = (rlim_t)l[k].most;
        r.rlim_cur = r.rlim_max;
        setrlimit(l[k].what, &r);
    }
}
static void la_close_from(int first) {
#if defined(__linux__) && defined(SYS_close_range)
    if (!syscall(SYS_close_range, (unsigned)first, ~0u, 0u)) return;
#endif
    for (int k = first; k < 4096; k++) close(k);
}
#endif

/* ================================================================ Linux */
#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#define LA_HERE 1

/* Landlock, from the description of the kernel: headers of older systems do not have it */
typedef struct { uint64_t fs, net, scoped; } LaRules;
typedef struct __attribute__((packed)) { uint64_t allowed; int32_t fd; } LaBeneath;
enum { LL_CREATE = 444, LL_ADD = 445, LL_RESTRICT = 446 };
enum { LL_EXECUTE = 1, LL_READ_FILE = 1 << 2, LL_READ_DIR = 1 << 3, LL_FILE = 1 | 1 << 1 | 1 << 2 | 1 << 14 | 1 << 15, LL_V1 = (1 << 13) - 1, LL_REFER = 1 << 13, LL_TRUNCATE = 1 << 14, LL_IOCTL = 1 << 15 };
static int la_let(int rules, const char *path, uint64_t rights, uint64_t known, int must) {
    struct stat st;
    const int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) return must ? -1 : 0;
    if (fstat(fd, &st)) { close(fd); return -1; }
    LaBeneath b = {rights & known, fd};
    if (!S_ISDIR(st.st_mode)) b.allowed &= LL_FILE;
    const long r = b.allowed ? syscall(LL_ADD, rules, 1, &b, 0u) : 0;
    close(fd);
    return r ? -1 : 0;
}
/* the loader that a program names in itself: it is started by the kernel, so it needs the right to run. "" when there is none; -1: no program for this processor */
static int la_loader(const char *path, char *out, size_t room) {
    uint8_t h[64];
    out[0] = 0;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = pread(fd, h, sizeof h, 0) == (ssize_t)sizeof h && !memcmp(h, "\x7f" "ELF\x02\x01", 6) ? 0 : -1;
    uint64_t at = 0; uint16_t each = 0, many = 0;
    if (!rc) { memcpy(&at, h + 32, 8); memcpy(&each, h + 54, 2); memcpy(&many, h + 56, 2); if (each < 56 || at > 1u << 30) rc = -1; }
    for (uint32_t k = 0; !rc && k < many && k < 256; k++) {
        uint8_t e[56]; uint32_t type; uint64_t off, len;
        if (pread(fd, e, sizeof e, (off_t)(at + (uint64_t)k * each)) != (ssize_t)sizeof e) { rc = -1; break; }
        memcpy(&type, e, 4); memcpy(&off, e + 8, 8); memcpy(&len, e + 32, 8);
        if (type != 3) continue;
        if (len < 2 || len > room || off > 1u << 30 || pread(fd, out, (size_t)len, (off_t)off) != (ssize_t)len || out[len - 1]) { out[0] = 0; rc = -1; }
        break;
    }
    close(fd);
    return rc;
}
static int la_files(const LaAsk *a, int *scoped) {                   /* 0; -1 with errno */
    const long abi = syscall(LL_CREATE, NULL, (size_t)0, 1u);
    if (abi < 1) return -1;
    const uint64_t known = LL_V1 | (abi >= 2 ? LL_REFER : 0) | (abi >= 3 ? LL_TRUNCATE : 0) | (abi >= 5 ? LL_IOCTL : 0), see = LL_READ_FILE | LL_READ_DIR;
    const LaRules r = {known, abi >= 4 && !(a->without & LA_NETWORK) ? 3 : 0, abi >= 6 ? 3 : 0};      /* no port of TCP; no signals and no nameless sockets to processes outside */
    const int rules = (int)syscall(LL_CREATE, &r, (size_t)(abi >= 6 ? 24 : abi >= 4 ? 16 : 8), 0u);
    if (rules < 0) return -1;
    static const char *const system[] = {"/lib", "/lib64", "/usr/lib", "/usr/lib64", "/usr/local/lib", "/usr/share/zoneinfo", "/etc/ld.so.cache", "/etc/localtime", "/dev/zero", "/dev/random", "/dev/urandom", "/proc/self", "/proc/meminfo", "/proc/cpuinfo", "/sys/devices/system/cpu"};
    int bad = la_let(rules, a->folder, see | (a->helpers ? LL_EXECUTE : 0), known, 1) || la_let(rules, a->work, see, known, 1) || la_let(rules, a->run, LL_READ_FILE | (a->with ? 0 : LL_EXECUTE), known, 1) || la_let(rules, "/dev/null", LL_READ_FILE | 1 << 1, known, 0);
    for (size_t k = 0; !bad && k < sizeof system / sizeof *system; k++) bad = la_let(rules, system[k], see, known, 0);
    if (!bad && a->devices) {                                        /* what is not there is left out, and the add-on works without it */
        static const char *const node[] = {"/dev/nvidiactl", "/dev/nvidia-uvm", "/dev/nvidia-uvm-tools", "/dev/nvidia-modeset", "/dev/nvidia-caps", "/dev/dri", "/dev/dxg", "/dev/kfd"};
        static const char *const about[] = {"/proc/driver/nvidia", "/proc/devices", "/proc/modules", "/sys/devices", "/sys/dev/char", "/sys/class", "/sys/bus/pci", "/sys/module", "/etc/vulkan", "/usr/share/vulkan", "/usr/share/glvnd", "/usr/share/libdrm", "/etc/OpenCL", "/opt/rocm", "/opt/intel"};
        const uint64_t work = LL_READ_FILE | LL_READ_DIR | 1 << 1 | LL_IOCTL;      /* reading, writing and orders to the driver, but no new files */
        char one[32];
        if (a->devices & LA_GPU) {
            for (size_t k = 0; !bad && k < sizeof node / sizeof *node; k++) bad = la_let(rules, node[k], work, known, 0);
            for (int k = 0; !bad && k < 16; k++) { snprintf(one, sizeof one, "/dev/nvidia%d", k); bad = la_let(rules, one, work, known, 0); }
        }
        if (!bad && a->devices & LA_NPU) bad = la_let(rules, "/dev/accel", work, known, 0);
        for (size_t k = 0; !bad && k < sizeof about / sizeof *about; k++) bad = la_let(rules, about[k], see, known, 0);
    }
    char loader[4096];
    if (!bad && a->with) {
        char *p = la_prefix(a->with);
        bad = la_let(rules, a->with, LL_READ_FILE | LL_EXECUTE, known, 1) || (p && la_let(rules, p, see, known, 0));
        free(p);
        char *real = realpath(a->with, NULL);                          /* an environment of Python has its library where the real program is */
        if (real && !bad) { char *q = la_prefix(real); if (q) bad = la_let(rules, q, see, known, 0); free(q); }
        free(real);
    }
    if (!bad && !la_loader(a->with ? a->with : a->run, loader, sizeof loader) && loader[0]) bad = la_let(rules, loader, LL_READ_FILE | LL_EXECUTE, known, 1);
    if (!bad) bad = syscall(LL_RESTRICT, rules, 0u) != 0;
    const int e = errno;
    close(rules);
    errno = e;
    *scoped = abi >= 6;
    return bad ? -1 : 0;
}

/* Any language has to run, so this is a list of what is closed, not of what is open; what is opened by a name is closed by Landlock. */
static int la_calls(const LaAsk *a, int scoped) {
    struct sock_filter f[400];
    unsigned short n = 0;
    const uint32_t me = (uint32_t)getpid();                          /* stays the same when this process becomes the add-on */
#define LA_OP(...) f[n++] = (struct sock_filter)__VA_ARGS__
#define LA_LOAD(what) LA_OP(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)(what)))
#define LA_NR LA_LOAD(offsetof(struct seccomp_data, nr))
#define LA_ARG(k) LA_LOAD(offsetof(struct seccomp_data, args[k]))      /* the lower half: both processors have it first */
#define LA_SAY(e) LA_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((uint32_t)(e) & SECCOMP_RET_DATA)))
#define LA_LET LA_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW))
#define LA_IF(op, v, yes, no) LA_OP(BPF_JUMP(BPF_JMP | (op) | BPF_K, (uint32_t)(v), yes, no))
#define LA_NOT(nr, e) do { LA_IF(BPF_JEQ, nr, 0, 1); LA_SAY(e); } while (0)
    LA_LOAD(offsetof(struct seccomp_data, arch));
#if defined(__x86_64__)
    LA_IF(BPF_JEQ, AUDIT_ARCH_X86_64, 1, 0);
#else
    LA_IF(BPF_JEQ, AUDIT_ARCH_AARCH64, 1, 0);
#endif
    LA_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    LA_NR;
    LA_IF(BPF_JGE, 0x40000000u, 0, 1);                               /* x32: the same calls by other numbers */
    LA_OP(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    /* other processes, the kernel, rights of files, memory that is a file: nothing that decodes needs them. io_uring would go around this list */
    static const int never[] = {
        SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev, SYS_kcmp, SYS_tkill, SYS_rt_sigqueueinfo, SYS_rt_tgsigqueueinfo, SYS_unshare, SYS_setns, SYS_mount, SYS_umount2, SYS_pivot_root, SYS_chroot,
        SYS_bpf, SYS_perf_event_open, SYS_userfaultfd, SYS_keyctl, SYS_add_key, SYS_request_key, SYS_name_to_handle_at, SYS_open_by_handle_at, SYS_fanotify_init, SYS_execveat, SYS_memfd_create,
        SYS_setsid, SYS_setpgid, SYS_setuid, SYS_setgid, SYS_setreuid, SYS_setregid, SYS_setresuid, SYS_setresgid, SYS_setgroups, SYS_capset, SYS_personality,
        SYS_fchmod, SYS_fchmodat, SYS_fchown, SYS_fchownat, SYS_setxattr, SYS_lsetxattr, SYS_fsetxattr, SYS_removexattr, SYS_lremovexattr, SYS_fremovexattr, SYS_utimensat,
        SYS_shmget, SYS_shmat, SYS_shmctl, SYS_msgget, SYS_msgsnd, SYS_msgrcv, SYS_msgctl, SYS_semget, SYS_semop, SYS_semctl, SYS_mq_open, SYS_mq_unlink,
        SYS_quotactl, SYS_swapon, SYS_swapoff, SYS_reboot, SYS_init_module, SYS_finit_module, SYS_delete_module, SYS_kexec_load, SYS_acct, SYS_syslog,
#if defined(__x86_64__)
        SYS_chmod, SYS_chown, SYS_lchown, SYS_utime, SYS_utimes, SYS_futimesat,
#endif
        424 /* pidfd_send_signal */, 425, 426, 427 /* io_uring */, 428, 429, 430, 431, 432, 433 /* the newer ways to mount */, 434 /* pidfd_open */, 438 /* pidfd_getfd */, 440 /* process_madvise */,
        442 /* mount_setattr */, 447 /* memfd_secret */, 452 /* fchmodat2 */,
    };
    for (size_t k = 0; k < sizeof never / sizeof *never; k++) LA_NOT(never[k], EPERM);
    LA_NOT(435, ENOSYS);                                             /* clone3 has its wishes in memory, where nobody can look at them; the C library then takes clone */
    /* signals: to itself. Landlock keeps the others away where it can; then the programs of an add-on may stop each other */
    LA_IF(BPF_JEQ, SYS_tgkill, 0, 4); LA_ARG(0); LA_IF(BPF_JEQ, me, 0, 1); LA_LET; LA_SAY(EPERM);
    if (!(a->helpers && scoped)) { LA_IF(BPF_JEQ, SYS_kill, 0, 4); LA_ARG(0); LA_IF(BPF_JEQ, me, 0, 1); LA_LET; LA_SAY(EPERM); }
    LA_IF(BPF_JEQ, SYS_prlimit64, 0, 5); LA_ARG(0); LA_IF(BPF_JEQ, 0, 1, 0); LA_IF(BPF_JEQ, me, 0, 1); LA_LET; LA_SAY(EPERM);
    if (!(a->without & LA_NETWORK)) { LA_NOT(SYS_socket, EPERM); LA_NOT(SYS_connect, EPERM); LA_NOT(SYS_bind, EPERM); LA_NOT(SYS_listen, EPERM); }
    if (!(a->without & LA_PROGRAMS)) {
        LA_IF(BPF_JEQ, SYS_clone, 0, 4);
        LA_ARG(0);
        if (a->helpers) LA_IF(BPF_JSET, 0x7E020000u, 1, 0); else LA_IF(BPF_JSET, CLONE_THREAD, 0, 1);      /* registered programs may start, but not in a world of their own; without any only threads */
        LA_LET;
        LA_SAY(EPERM);
#if defined(__x86_64__)
        if (!a->helpers) { LA_NOT(SYS_fork, EPERM); LA_NOT(SYS_vfork, EPERM); }
#endif
    }
    LA_LET;
    const struct sock_fprog p = {n, f};
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p, 0, 0) ? -1 : 0;
#undef LA_OP
#undef LA_LOAD
#undef LA_NR
#undef LA_ARG
#undef LA_SAY
#undef LA_LET
#undef LA_IF
#undef LA_NOT
}
static int la_lock(const LaAsk *a) {
    int scoped = 0;
    if (!(a->without & LA_MEMORY)) { const struct rlimit r = {(rlim_t)(a->memory << 20), (rlim_t)(a->memory << 20)}; if (setrlimit(RLIMIT_DATA, &r)) return la_no("the limit for memory cannot be set: %s", strerror(errno)); }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return la_no("the locks of this system are not there: %s", strerror(errno));
    if (!(a->without & LA_FILES) && la_files(a, &scoped)) return la_no("the lock for files (Landlock) cannot be set here: %s. The owner of the add-on can allow that it is missing: locks=all-but-files", strerror(errno));
    if (la_calls(a, scoped)) return la_no("the locks for network and programs (seccomp) cannot be set here: %s", strerror(errno));
    /* what holds is what was tried */
    if (!(a->without & LA_FILES)) { const int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (fd >= 0) return close(fd), la_no("the lock for files was set and does not hold"); }
    if (!(a->without & LA_NETWORK)) { const int fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd >= 0) return close(fd), la_no("the lock for the network was set and does not hold"); }
    return 0;
}

/* ================================================================ macOS */
#elif defined(__APPLE__)
#include <libproc.h>
#include <netinet/in.h>
#define LA_HERE 1
/* not in a header of Apple's, but there since 10.6; browsers use it for the same */
extern int sandbox_init_with_parameters(const char *profile, uint64_t flags, const char *const parameters[], char **error);
extern void sandbox_free_error(char *error);
static int la_lock(const LaAsk *a) {
    if ((a->without & (LA_FILES | LA_NETWORK | LA_PROGRAMS)) == (LA_FILES | LA_NETWORK | LA_PROGRAMS)) return 0;
    char *prefix = a->with ? la_prefix(a->with) : NULL, *why = NULL, *folder = realpath(a->folder, NULL), *work = realpath(a->work, NULL), *run = realpath(a->run, NULL), *with = a->with ? realpath(a->with, NULL) : NULL, *second = with ? la_prefix(with) : NULL;
    if (!folder || !work || !run || (a->with && !with)) return la_no("the files of the add-on are not there: %s", strerror(errno));
    /* the python of a framework (python.org, Homebrew) only becomes another program of the same folder */
    char app[PATH_MAX + 64];
    snprintf(app, sizeof app, "%s/Resources/Python.app/Contents/MacOS/Python", second ? second : "/nowhere");
    /* an interpreter of Homebrew takes its libraries from the packages beside it. Only these folders: etc and var hold settings and data of the user */
    const char *brew = !with ? "" : !strncmp(with, "/opt/homebrew/", 14) ? "(allow file-read* (subpath \"/opt/homebrew/opt\") (subpath \"/opt/homebrew/Cellar\") (subpath \"/opt/homebrew/lib\"))\n"
        : !strncmp(with, "/usr/local/Cellar/", 18) ? "(allow file-read* (subpath \"/usr/local/opt\") (subpath \"/usr/local/Cellar\") (subpath \"/usr/local/lib\"))\n" : "";
    const char *const p[] = {"FOLDER", folder, "WORK", work, "RUN", run, "WITH", with ? with : run, "PREFIX", prefix ? prefix : folder, "SECOND", second ? second : folder, "APP", app, NULL};
    char t[8192];
    snprintf(t, sizeof t, "(version 1)\n(deny default)\n(allow sysctl-read)\n(allow signal (target self))\n(allow file-read-metadata)\n(allow file-map-executable)\n%s%s%s%s%s",
             a->without & LA_FILES ? "(allow file*)\n" :
             "(allow file-read* (literal \"/\") (subpath (param \"FOLDER\")) (subpath (param \"WORK\")) (literal (param \"WITH\")) (subpath (param \"PREFIX\")) (subpath (param \"SECOND\")) (subpath \"/usr/lib\") (subpath \"/usr/share\")"
             " (subpath \"/System/Library\") (subpath \"/System/Volumes/Preboot/Cryptexes\") (subpath \"/private/var/db/dyld\") (literal \"/dev/null\") (literal \"/dev/zero\") (literal \"/dev/random\") (literal \"/dev/urandom\"))\n"
             "(allow file-write-data (literal \"/dev/null\"))\n",
             a->without & LA_FILES ? "" : brew, a->without & LA_NETWORK ? "(allow network*)\n(allow system-socket)\n" : "",
             a->without & LA_PROGRAMS ? "(allow process*)\n" : a->helpers ? "(allow process-fork)\n(allow process-exec (subpath (param \"FOLDER\")) (literal (param \"WITH\")) (literal (param \"APP\")))\n" : "(allow process-exec (literal (param \"RUN\")) (literal (param \"WITH\")) (literal (param \"APP\")))\n",
             !a->devices ? "" : a->devices == LA_NPU ? "(allow iokit-open)\n(allow mach-lookup (global-name \"com.apple.appleneuralengine\"))\n" :
             "(allow iokit-open)\n(allow mach-lookup (global-name \"com.apple.MTLCompilerService\") (global-name \"com.apple.cvmsServ\") (global-name \"com.apple.appleneuralengine\") (global-name \"com.apple.coremedia.videodecoder\"))\n");
    const int bad = sandbox_init_with_parameters(t, 0, p, &why);
    if (bad) { la_no("the locks of macOS cannot be set: %s", why ? why : "it does not say why"); if (why) sandbox_free_error(why); }
    free(prefix); free(folder); free(work); free(run); free(with); free(second);
    if (bad) return LA_FAILED;
    if (!(a->without & LA_FILES)) { const int fd = open("/etc/passwd", O_RDONLY | O_CLOEXEC); if (fd >= 0) return close(fd), la_no("the lock for files was set and does not hold"); }
    if (!(a->without & LA_NETWORK)) {                                /* macOS lets a socket be made; nothing may be sent, connected or waited for with it */
        struct sockaddr_in to;
        memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); to.sin_port = htons(9);
        const int u = socket(AF_INET, SOCK_DGRAM, 0), t2 = socket(AF_INET, SOCK_STREAM, 0);
        int open_ = u >= 0 && (sendto(u, "", 1, 0, (struct sockaddr *)&to, sizeof to) >= 0 || errno != EPERM);
        open_ |= t2 >= 0 && (!connect(t2, (struct sockaddr *)&to, sizeof to) || errno != EPERM);
        to.sin_port = 0;
        open_ |= t2 >= 0 && (!bind(t2, (struct sockaddr *)&to, sizeof to) || errno != EPERM);
        if (u >= 0) close(u);
        if (t2 >= 0) close(t2);
        if (open_) return la_no("the lock for the network was set and does not hold");
    }
    return 0;
}
#elif !defined(_WIN32)
#define LA_HERE 1
static int la_lock(const LaAsk *a) { return a->without == LA_ALL ? 0 : la_no("this system has no locks that Vcol can set for an add-on. The owner can allow that: locks=all-but-files,network,programs,memory"); }
#endif

/* ================================================================ all systems like Unix */
#ifndef _WIN32
static int la_become(const LaAsk *a) {                               /* from here on this process is the add-on */
    char home[4200], tmp[4200], *argv[68];
    int n = 0;
    snprintf(home, sizeof home, "HOME=%s", a->work); snprintf(tmp, sizeof tmp, "TMPDIR=%s", a->work);
    /* what most libraries for arithmetic look at: more threads than this only take them from others */
    char omp[40], blas[40], mkl[40], own[40];
    const int most = a->threads > 0 ? a->threads : 1;
    snprintf(omp, sizeof omp, "OMP_NUM_THREADS=%d", most); snprintf(blas, sizeof blas, "OPENBLAS_NUM_THREADS=%d", most); snprintf(mkl, sizeof mkl, "MKL_NUM_THREADS=%d", most); snprintf(own, sizeof own, "VCOL_ADDON_THREADS=%d", most);
    /* OpenSSL (in Node, Ruby, Python) reads the settings of the system at its start; the locks deny them, and a denied file stops Node. A missing one in its own folder is passed over */
    char ssl[4200];
    snprintf(ssl, sizeof ssl, "OPENSSL_CONF=%s/.no-openssl.cnf", a->work);
    char *const env[] = {home, tmp, omp, blas, mkl, own, ssl, (char *)"CUDA_CACHE_DISABLE=1", (char *)"LANG=C.UTF-8", (char *)"PYTHONDONTWRITEBYTECODE=1", (char *)"PYTHONNOUSERSITE=1", NULL};
    if (a->with) argv[n++] = (char *)a->with;
    argv[n++] = (char *)a->run;
    for (int k = 0; k < a->n; k++) argv[n++] = a->words[k];
    argv[n] = NULL;
    if (chdir(a->work)) return la_no("%s: %s", a->work, strerror(errno));
    la_limits();
    const int rc = la_lock(a);
    if (rc) return rc;
    execve(argv[0], argv, env);
    const int e = errno;
    return la_no("%s cannot be started: %s%s", argv[0], strerror(e), e == ENOEXEC || e == EACCES || e == ENOENT ? ". A script needs its interpreter: vcol addon add PATH --with /usr/bin/python3" : "");
}
/* When the add-on may start programs, or when the system does not end a process with its parent, two more processes stay: this one waits for the add-on, and a second one waits for the end of this one, however it
 * comes, and then ends the whole group. On Linux an add-on cannot leave its group: setsid and setpgid are closed. On macOS a program that does is not found again; it still has all the locks. */
static int la_guard(const LaAsk *a) {
    int life[2], state = 0;
    if (pipe(life)) return la_no("no pipe: %s", strerror(errno));
    const pid_t it = fork();
    if (it < 0) return la_no("no process: %s", strerror(errno));
    if (!it) {
        close(life[0]); close(life[1]);
        setpgid(0, 0);
#ifdef __linux__
        prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
        _exit(la_become(a));
    }
    setpgid(it, it);
    const pid_t watch = fork();
    if (!watch) {
        char c;
        setpgid(0, 0);
        close(life[1]); close(0); close(1); close(2);
        while (read(life[0], &c, 1) < 0 && errno == EINTR) {}
        kill(-it, SIGKILL);
        _exit(0);
    }
    close(life[0]); close(0); close(1);
    if (watch < 0) { kill(-it, SIGKILL); return la_no("no process: %s", strerror(errno)); }
#if defined(__linux__)
    while (waitpid(it, &state, 0) < 0 && errno == EINTR) {}
#else
    for (;;) {
        const pid_t r = waitpid(it, &state, WNOHANG);
        if (r == it || (r < 0 && errno != EINTR)) break;
        if (getppid() != (pid_t)a->parent) { kill(-it, SIGKILL); continue; }
#if defined(__APPLE__)
        struct proc_taskinfo i;
        if (!(a->without & LA_MEMORY) && proc_pidinfo(it, PROC_PIDTASKINFO, 0, &i, sizeof i) == (int)sizeof i && i.pti_resident_size > a->memory << 20) { la_no("it needs more than %llu MiB of memory", (unsigned long long)a->memory); kill(-it, SIGKILL); continue; }
#endif
        const struct timespec t = {0, 100000000};
        nanosleep(&t, NULL);
    }
#endif
    kill(-it, SIGKILL);                                              /* programs that it has left behind */
    return WIFEXITED(state) ? WEXITSTATUS(state) : 124;
}
static int vcol_addon_launch(int argc, char **argv) {
    LaAsk a;
    if (la_ask(argc, argv, &a)) return la_no("this is how Vcol starts add-ons, and nothing for people");
    signal(SIGPIPE, SIG_DFL);
    sigset_t none;
    sigemptyset(&none); sigprocmask(SIG_SETMASK, &none, NULL);
    la_close_from(3);                                                /* what the program that started us forgot to close */
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (a.parent && getppid() != (pid_t)a.parent) return la_no("the program that wanted the add-on has ended");
    if (!a.helpers) { setpgid(0, 0); return la_become(&a); }
#endif
    return la_guard(&a);
}
#else

/* ================================================================ Windows */
#include <aclapi.h>
#ifndef PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES
#define PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES 0x00020009
#endif
#ifndef PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY
#define PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY 0x0002000E
#endif
#ifndef PROC_THREAD_ATTRIBUTE_HANDLE_LIST
#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST 0x00020002
#endif
#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif
typedef struct { PSID sid; void *capabilities; DWORD many, reserved; } LaBox;      /* SECURITY_CAPABILITIES: older headers do not have it */
typedef HRESULT(WINAPI *LaMake)(PCWSTR name, PCWSTR shown, PCWSTR what, void *capabilities, DWORD many, PSID *sid);
typedef HRESULT(WINAPI *LaFind)(PCWSTR name, PSID *sid);

static int la_wno(const char *what) { return la_no("%s: error %lu of Windows", what, (unsigned long)GetLastError()); }
/* one container for each version of each add-on; its folder has the name with the SHA-256 */
static void la_container_name(const char *folder, wchar_t w[65]) {
    const char *name = folder;
    for (const char *p = folder; *p; p++) if (*p == '/' || *p == '\\') name = p + 1;
    memcpy(w, L"vcol.addon.", 12 * sizeof *w);                       /* at most 64 letters */
    size_t n = wcslen(w);
    const size_t len = strlen(name);
    for (const char *p = len > 64 - n ? name + len - (64 - n) : name; *p && n < 64; p++) w[n++] = (wchar_t)(unsigned char)*p;
    w[n] = 0;
}
/* the add-on is gone: its container goes too, with its folder below AppData\Local\Packages and its entry in the registry of Windows */
static int la_gone(const char *folder) {
    HMODULE m = LoadLibraryExA("userenv.dll", NULL, 0x800);
    FARPROC a = m ? GetProcAddress(m, "DeleteAppContainerProfile") : NULL;
    HRESULT(WINAPI *drop)(PCWSTR name);
    if (!a) return LA_FAILED;
    memcpy(&drop, &a, sizeof drop);
    wchar_t w[65];
    la_container_name(folder, w);
    return SUCCEEDED(drop(w)) ? 0 : LA_FAILED;
}
static PSID la_container(const char *folder) {
    HMODULE m = LoadLibraryExA("userenv.dll", NULL, 0x800);          /* only from the folder of the system */
    if (!m) return NULL;
    LaMake make; LaFind find; FARPROC a = GetProcAddress(m, "CreateAppContainerProfile"), b = GetProcAddress(m, "DeriveAppContainerSidFromAppContainerName");
    if (!a || !b) return NULL;
    memcpy(&make, &a, sizeof make); memcpy(&find, &b, sizeof find);
    wchar_t w[65];
    la_container_name(folder, w);
    PSID sid = NULL;
    HRESULT r = make(w, w, L"An add-on of Vcol", NULL, 0, &sid);
    if (r == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) r = find(w, &sid);
    return SUCCEEDED(r) ? sid : NULL;
}
static int la_may_read(const wchar_t *path, PSID who) {              /* reading and running for this container, for everything below it too */
    PACL was = NULL, now = NULL; PSECURITY_DESCRIPTOR d = NULL; EXPLICIT_ACCESSW e;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &was, NULL, &d) != ERROR_SUCCESS) return -1;
    memset(&e, 0, sizeof e);
    e.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE; e.grfAccessMode = SET_ACCESS; e.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    e.Trustee.TrusteeForm = TRUSTEE_IS_SID; e.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP; e.Trustee.ptstrName = (LPWSTR)who;
    DWORD r = SetEntriesInAclW(1, &e, was, &now);
    if (r == ERROR_SUCCESS) r = SetNamedSecurityInfoW((LPWSTR)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, now, NULL);
    if (now) LocalFree(now);
    LocalFree(d);
    return r == ERROR_SUCCESS ? 0 : -1;
}
static void la_word(wchar_t *line, size_t room, const char *w) {     /* the words are plain and the paths of files hold no quote, so quotes around each are enough */
    wchar_t *x = sys_wide(w);
    if (!x) return;
    const wchar_t *p = !wcsncmp(x, L"\\\\?\\", 4) ? x + 4 : x;
    const size_t n = wcslen(line);
    if (n + wcslen(p) + 4 < room) _snwprintf(line + n, room - n, L"%ls\"%ls\"", n ? L" " : L"", p);
    free(x);
}
static int vcol_addon_launch(int argc, char **argv) {
    LaAsk a;
    if (argc == 1 && !strncmp(argv[0], "gone=", 5)) return la_gone(argv[0] + 5);
    if (la_ask(argc, argv, &a)) return la_no("this is how Vcol starts add-ons, and nothing for people");
    const int boxed = !((a.without & LA_FILES) && (a.without & LA_NETWORK));
    if (boxed && (a.without & (LA_FILES | LA_NETWORK))) return la_no("on Windows files and network have one lock: locks=all-but-files,network");
    wchar_t *line = (wchar_t *)calloc(32768, sizeof *line), *work = sys_wide(a.work), *folder = sys_wide(a.folder), env[2048] = L"";
    if (!line || !work || !folder) return la_no("out of memory");
    if (a.with) la_word(line, 32768, a.with);
    la_word(line, 32768, a.run);
    for (int k = 0; k < a.n; k++) la_word(line, 32768, a.words[k]);
    {   /* what programs of Windows need to start at all, sorted by name */
        wchar_t root[MAX_PATH + 1] = L"";
        GetWindowsDirectoryW(root, MAX_PATH);
        size_t n = 0;
        const int most = a.threads > 0 ? a.threads : 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"CUDA_CACHE_DISABLE=1") + 1;
        const wchar_t *own = !wcsncmp(work, L"\\\\?\\", 4) ? work + 4 : work;      /* without LOCALAPPDATA Windows starts nothing in a container (error 203); it puts the folder of the container in its place */
        if (wcslen(own) > 400) return la_no("the folder in which the add-on works has too long a name");
        n += (size_t)_snwprintf(env + n, 2048 - n, L"LOCALAPPDATA=%ls", own) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"MKL_NUM_THREADS=%d", most) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"OMP_NUM_THREADS=%d", most) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"OPENBLAS_NUM_THREADS=%d", most) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"PYTHONDONTWRITEBYTECODE=1") + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"PYTHONNOUSERSITE=1") + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"SystemRoot=%ls", root) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"TEMP=%ls", own) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"TMP=%ls", own) + 1;
        n += (size_t)_snwprintf(env + n, 2048 - n, L"VCOL_ADDON_THREADS=%d", most) + 1;
        env[n] = 0;
    }
    LaBox box = {NULL, NULL, 0, 0};
    HANDLE turn = NULL;
    if (boxed) {
        /* one after the other: of two that make the same container at once, the second finds half of it. Until the add-on is started; if this process dies, Windows lets go by itself */
        turn = CreateMutexW(NULL, FALSE, L"Local\\vcol.addon.start");
        if (turn) WaitForSingleObject(turn, 20000);
        if (!(box.sid = la_container(a.folder))) return la_wno("the container for the add-on cannot be made. The owner can allow that it is missing: locks=all-but-files,network");
        if (la_may_read(folder, box.sid) || la_may_read(work, box.sid)) return la_wno("the container cannot be given the right to read the add-on");
    }
    /* the job: memory, number of processes, and the end of all of them when this process ends */
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION l;
    memset(&l, 0, sizeof l);
    l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if (!(a.without & LA_MEMORY)) { l.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY; l.JobMemoryLimit = (SIZE_T)(a.memory << 20); }
    if (!(a.without & LA_PROGRAMS)) { l.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_ACTIVE_PROCESS; l.BasicLimitInformation.ActiveProcessLimit = a.helpers ? 32 : 1; }
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &l, sizeof l)) return la_wno("the limits for the add-on cannot be set");

    STARTUPINFOEXW s; PROCESS_INFORMATION p; SIZE_T room = 0; HANDLE pipes[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)}; DWORD policy = 1 /* no child processes */;
    memset(&s, 0, sizeof s); memset(&p, 0, sizeof p);
    for (int k = 0; k < 3; k++) SetHandleInformation(pipes[k], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    s.StartupInfo.cb = sizeof s; s.StartupInfo.dwFlags = STARTF_USESTDHANDLES; s.StartupInfo.hStdInput = pipes[0]; s.StartupInfo.hStdOutput = pipes[1]; s.StartupInfo.hStdError = pipes[2];
    InitializeProcThreadAttributeList(NULL, 3, 0, &room);
    s.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)calloc(1, room);
    if (!s.lpAttributeList || !InitializeProcThreadAttributeList(s.lpAttributeList, 3, 0, &room) || !UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pipes, sizeof pipes, NULL, NULL)
        || (boxed && !UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &box, sizeof box, NULL, NULL))
        || (!a.helpers && !(a.without & LA_PROGRAMS) && !UpdateProcThreadAttribute(s.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &policy, sizeof policy, NULL, NULL)))
        return la_wno("the locks for the add-on cannot be set");
    /* it stands still until it is in the job. It has no console: for one, even a hidden one, Windows starts a program of its own (conhost), which the lock for programs does not let through */
    if (!CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_SUSPENDED | DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, env, !wcsncmp(work, L"\\\\?\\", 4) ? work + 4 : work, &s.StartupInfo, &p))
        return la_wno("the add-on cannot be started (a script needs its interpreter: --with; an interpreter has to lie where containers may read, as C:\\Program Files)");
    if (turn) { ReleaseMutex(turn); CloseHandle(turn); }
    if (!AssignProcessToJobObject(job, p.hProcess)) { TerminateProcess(p.hProcess, LA_FAILED); return la_wno("the limits for the add-on cannot be set"); }
    for (int k = 0; k < 2; k++) CloseHandle(pipes[k]);               /* or the other side would never see the end. The third one stays: here it is said why the add-on ended */
    ResumeThread(p.hThread);
    HANDLE wait[2] = {p.hProcess, OpenProcess(SYNCHRONIZE, FALSE, (DWORD)a.parent)};
    WaitForMultipleObjects(wait[1] ? 2 : 1, wait, FALSE, INFINITE);
    DWORD code = 124;
    if (WaitForSingleObject(p.hProcess, 0) == WAIT_OBJECT_0) GetExitCodeProcess(p.hProcess, &code);
    TerminateJobObject(job, LA_FAILED);
    if (code >= 120) {                                               /* a crash, or a library of it that the locks keep away */
        const char *cut = a.with ? a.with : "", *last = cut;
        for (const char *p = cut; *p; p++) if (*p == '/' || *p == '\\') last = p;
        if (a.with && boxed && (code == 0xC0000135u || code == 0xC0000022u))
            la_no("icacls \"%.*s\" /grant \"*S-1-15-2-1:(OI)(CI)RX\" is needed: add-ons may not read the folder of this interpreter", (int)(last - cut), cut);
        else la_no("the add-on ended with 0x%08lX", (unsigned long)code);
    }
    return code < 120 ? (int)code : 124;
}
#endif
#include "work.c"                                                    /* the second set of locks, for compilers */
