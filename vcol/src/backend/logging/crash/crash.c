/* crash.c: whatever runs after a crash uses its own stack and write(), nothing else: no malloc, no printf, no lock */
#include "crash.h"
#include "../data/data.h"
#include "../queue/queue.h"
#ifndef _WIN32
#include <dlfcn.h>
#if defined(__has_include) && (defined(__linux__) || defined(__APPLE__))      /* the BSDs want another library for it */
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define VLOG_BACKTRACE 1
#endif
#endif
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef VCOL_VERSION
#define VCOL_VERSION "unknown"
#endif

const VlogQueue *vlog_ring(void);                                      /* logging.c: the ring of the running log, or NULL */
static int vlog_crash_fd = -1, vlog_crash_on, vlog_crash_reports;
static int vlog_crash_never;                                           /* this is a Go program: its runtime needs the signals (goport.c) */
static uintptr_t vlog_crash_base;
static char vlog_crash_file[512];
static pthread_mutex_t vlog_crash_lock = PTHREAD_MUTEX_INITIALIZER;    /* install and remove; never the handler */

typedef struct { char b[1024]; size_t n; int fd; } VlogRaw;
static void vlog_raw_out(VlogRaw *o) {
    for (size_t at = 0; at < o->n;) {
        int64_t w = v9_write(o->fd, o->b + at, o->n - at);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        at += (size_t)w;
    }
    o->n = 0;
}
static void vlog_raw_c(VlogRaw *o, char c) { if (o->n == sizeof o->b) vlog_raw_out(o); o->b[o->n++] = c; }
static void vlog_raw_s(VlogRaw *o, const char *s) { while (*s) vlog_raw_c(o, *s++); }
static void vlog_raw_u(VlogRaw *o, uint64_t v, unsigned base) {
    char t[24]; int n = 0;
    do t[n++] = "0123456789abcdef"[v % base]; while ((v /= base));
    if (base == 16) vlog_raw_s(o, "0x");
    while (n) vlog_raw_c(o, t[--n]);
}
static void vlog_raw_records(VlogRaw *o) {
    static vcol_log_record r;                                          /* one thread at a time is here; the stack may be small */
    const VlogQueue *q = vlog_ring();
    if (!q) return;
    vlog_raw_s(o, "last records, newest first:\n");
    for (uint32_t k = 0; k < 32; k++) {
        uint64_t turn;
        const vcol_log_record *x = vlog_queue_recent(q, k, &turn);
        if (!x) continue;
        for (size_t b = 0; b < sizeof r; b++) ((volatile char *)&r)[b] = ((const volatile char *)x)[b];
        if (!vlog_queue_still(q, x, turn) || r.msg_len > VCOL_LOG_TEXT) continue;      /* it was changed meanwhile */
        vlog_raw_s(o, "  "); vlog_raw_u(o, r.seq, 10); vlog_raw_c(o, ' '); vlog_raw_u(o, r.wall_ns / 1000000, 10); vlog_raw_c(o, ' ');
        vlog_raw_s(o, vcol_log_level_name(r.level)); vlog_raw_c(o, ' '); vlog_raw_s(o, vcol_log_subsystem_name(r.subsystem)); vlog_raw_s(o, "  ");
        for (uint32_t c = 0; c < r.msg_len; c++) { uint8_t b = (uint8_t)r.text[c]; vlog_raw_c(o, b < 32 || b == 127 ? '.' : (char)b); }
        vlog_raw_c(o, '\n');
    }
}
static void vlog_raw_head(VlogRaw *o) {
    vlog_raw_s(o, "\n=== vcol crash report, version "); vlog_raw_s(o, VCOL_VERSION); vlog_raw_s(o, ", time "); vlog_raw_u(o, (uint64_t)time(NULL), 10); vlog_raw_c(o, '\n');
}
static void vlog_raw_stack(VlogRaw *o, void *const *a, int n) {
    vlog_raw_s(o, "library "); vlog_raw_s(o, vlog_crash_file[0] ? vlog_crash_file : "?"); vlog_raw_s(o, " at "); vlog_raw_u(o, vlog_crash_base, 16); vlog_raw_s(o, "\nstack:\n");
    for (int k = 0; k < n; k++) { vlog_raw_s(o, "  "); vlog_raw_u(o, (uintptr_t)a[k], 16); vlog_raw_c(o, '\n'); }
}
static int vlog_crash_open(const char *path, char *err, size_t errlen) {      /* sets vlog_crash_fd */
    if (!path) { vlog_crash_fd = 2; return 0; }
    vlog_crash_fd = v9_open(path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_BINARY, 0600);
    if (vlog_crash_fd >= 0) return 0;
    int e = errno;
    if (err && errlen) snprintf(err, errlen, "%s: %s", path, strerror(e));
    return vu_classify(e, NULL);
}
static void vlog_crash_shut(void) { int fd = __atomic_exchange_n(&vlog_crash_fd, -1, __ATOMIC_ACQ_REL); if (fd > 2) v9_close_fd(fd); }

#ifdef _WIN32
static LPTOP_LEVEL_EXCEPTION_FILTER vlog_crash_before;
static LONG WINAPI vlog_crash_handler(EXCEPTION_POINTERS *x) {
    static LONG inside;
    if (InterlockedExchange(&inside, 1)) return EXCEPTION_EXECUTE_HANDLER;      /* a crash in here, or in a second thread: the process ends */
    VlogRaw o; void *a[64];
    o.n = 0; o.fd = vlog_crash_fd;
    if (o.fd >= 0) {
        vlog_raw_head(&o);
        vlog_raw_s(&o, "exception "); vlog_raw_u(&o, x->ExceptionRecord->ExceptionCode, 16); vlog_raw_s(&o, " at "); vlog_raw_u(&o, (uintptr_t)x->ExceptionRecord->ExceptionAddress, 16);
        vlog_raw_s(&o, ", process "); vlog_raw_u(&o, GetCurrentProcessId(), 10); vlog_raw_s(&o, ", thread "); vlog_raw_u(&o, GetCurrentThreadId(), 10); vlog_raw_c(&o, '\n');
        vlog_raw_stack(&o, a, (int)CaptureStackBackTrace(0, 64, a, NULL));
        vlog_raw_out(&o);
        vlog_raw_records(&o);
        vlog_raw_out(&o);
    }
    LONG rc = vlog_crash_before ? vlog_crash_before(x) : EXCEPTION_CONTINUE_SEARCH;
    if (rc == EXCEPTION_CONTINUE_EXECUTION) InterlockedExchange(&inside, 0);
    return rc;
}
static void vlog_crash_where(void) {
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(void *)vlog_crash_where, &m)) return;
    vlog_crash_base = (uintptr_t)m;
    if (!GetModuleFileNameA(m, vlog_crash_file, sizeof vlog_crash_file)) vlog_crash_file[0] = 0;
    vlog_crash_file[sizeof vlog_crash_file - 1] = 0;
}
int vcol_crash_thread(void) { ULONG room = 32768; return SetThreadStackGuarantee(&room) ? 0 : VU_E_OTHER; }
void vcol_crash_thread_end(void) {}
#else
static const int vlog_signals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
enum { VLOG_NSIG = sizeof vlog_signals / sizeof vlog_signals[0] };
static struct sigaction vlog_crash_before[VLOG_NSIG];
static uint32_t vlog_crash_who;                                        /* the thread that writes a report; 0: none */
static _Thread_local void *vlog_crash_stack;

static const char *vlog_signal_name(int s) { return s == SIGSEGV ? "SIGSEGV" : s == SIGBUS ? "SIGBUS" : s == SIGFPE ? "SIGFPE" : s == SIGILL ? "SIGILL" : "SIGABRT"; }
static uint32_t vlog_crash_tid(void) {                                 /* without the thread-local copy: its first use may allocate */
#if defined(__linux__)
    return (uint32_t)syscall(SYS_gettid);
#else
    return (uint32_t)((uintptr_t)pthread_self() >> 4) | 1u;
#endif
}
static void vlog_crash_default(int sig) {
    struct sigaction d;
    memset(&d, 0, sizeof d);
    d.sa_handler = SIG_DFL;
    sigemptyset(&d.sa_mask);
    sigaction(sig, &d, NULL);
    raise(sig);                                                        /* held back until the handler returns, then it ends the process as without Vcol */
}
static void vlog_crash_handler(int sig, siginfo_t *info, void *ctx) {
    int e = errno, k = 0;
    uint32_t me = vlog_crash_tid(), was = 0;
    if (!__atomic_compare_exchange_n(&vlog_crash_who, &was, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (was == me) { static const char t[] = "\nvcol: a second crash while the first was reported\n"; (void)!write(2, t, sizeof t - 1); _exit(128 + sig); }
        struct timespec t = {0, 10000000};                             /* another thread crashed first: let it finish its report, 2 seconds at most */
        for (int q = 0; q < 200 && __atomic_load_n(&vlog_crash_who, __ATOMIC_ACQUIRE); q++) nanosleep(&t, NULL);
    } else {
        VlogRaw o;
        o.n = 0; o.fd = __atomic_load_n(&vlog_crash_fd, __ATOMIC_ACQUIRE);
        if (o.fd >= 0 && __atomic_add_fetch(&vlog_crash_reports, 1, __ATOMIC_RELAXED) <= 3) {
            vlog_raw_head(&o);
            vlog_raw_s(&o, vlog_signal_name(sig)); vlog_raw_s(&o, ", code "); if (info->si_code < 0) vlog_raw_c(&o, '-');
            vlog_raw_u(&o, info->si_code < 0 ? (uint64_t)-(int64_t)info->si_code : (uint64_t)info->si_code, 10);
            if (sig != SIGABRT) { vlog_raw_s(&o, ", address "); vlog_raw_u(&o, (uintptr_t)info->si_addr, 16); }
            vlog_raw_s(&o, ", process "); vlog_raw_u(&o, (uint64_t)getpid(), 10); vlog_raw_s(&o, ", thread "); vlog_raw_u(&o, me, 10); vlog_raw_c(&o, '\n');
            vlog_raw_out(&o);                                          /* this much is there even if the stack cannot be walked */
#ifdef VLOG_BACKTRACE
            void *a[64];
            vlog_raw_stack(&o, (void *const *)a, backtrace(a, 64));
            vlog_raw_out(&o);
#endif
            vlog_raw_records(&o);
            vlog_raw_out(&o);
        }
        __atomic_store_n(&vlog_crash_who, 0, __ATOMIC_RELEASE);        /* the handler from before may repair the fault, and another crash may come much later */
    }
    while (k < VLOG_NSIG - 1 && vlog_signals[k] != sig) k++;
    const struct sigaction *b = &vlog_crash_before[k];
    errno = e;
    if (b->sa_flags & SA_SIGINFO) { if (b->sa_sigaction) b->sa_sigaction(sig, info, ctx); else vlog_crash_default(sig); }
    else if (b->sa_handler == SIG_DFL || b->sa_handler == SIG_IGN) vlog_crash_default(sig);      /* a real fault cannot be ignored */
    else b->sa_handler(sig);
    errno = e;
}
static void vlog_crash_where(void) {
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
    Dl_info i;
    if (!dladdr((void *)(uintptr_t)vlog_crash_where, &i)) return;
    vlog_crash_base = (uintptr_t)i.dli_fbase;
    snprintf(vlog_crash_file, sizeof vlog_crash_file, "%s", i.dli_fname ? i.dli_fname : "");
#endif
}
int vcol_crash_thread(void) {
    const size_t room = 1 << 16;
    stack_t now, s;
    if (vlog_crash_stack) return 0;
    if (!sigaltstack(NULL, &now) && !(now.ss_flags & SS_DISABLE)) return 0;      /* the program or its runtime has one */
    memset(&s, 0, sizeof s);
    if (!(s.ss_sp = malloc(room))) return VU_E_OTHER;
    s.ss_size = room;
    if (sigaltstack(&s, NULL)) { free(s.ss_sp); return VU_E_OTHER; }
    vlog_crash_stack = s.ss_sp;
    return 0;
}
void vcol_crash_thread_end(void) {
    stack_t now, off;
    if (!vlog_crash_stack) return;
    memset(&off, 0, sizeof off);
    off.ss_flags = SS_DISABLE;
    off.ss_size = 1 << 16;                                             /* macOS wants a size here too */
    if (!sigaltstack(NULL, &now) && now.ss_sp == vlog_crash_stack && sigaltstack(&off, NULL)) return;
    free(vlog_crash_stack); vlog_crash_stack = NULL;
}
#endif

/* a thread of the library, before each of its tasks: the reports may have been switched on since it began */
static inline void vlog_crash_worker(void) { static _Thread_local int have; if (!have && __atomic_load_n(&vlog_crash_on, __ATOMIC_RELAXED)) have = !vcol_crash_thread(); }

int vcol_crash_install(const char *path, char *err, size_t errlen) {
    int rc;
    if (__atomic_load_n(&vlog_crash_never, __ATOMIC_RELAXED)) { if (err && errlen) snprintf(err, errlen, "no crash reports in Go programs: the runtime needs these signals"); return VU_E_UNSUPPORTED; }
    pthread_mutex_lock(&vlog_crash_lock);
    if (vlog_crash_on && vlog_crash_fd < 0) {                          /* our handlers stayed behind others of the program */
        rc = vlog_crash_open(path, err, errlen);
        if (!rc) __atomic_store_n(&vlog_crash_reports, 0, __ATOMIC_RELAXED);
        pthread_mutex_unlock(&vlog_crash_lock);
        return rc;
    }
    if (vlog_crash_on) { pthread_mutex_unlock(&vlog_crash_lock); if (err && errlen) snprintf(err, errlen, "crash reports are on already"); return VU_E_EXISTS; }
    if (!(rc = vlog_crash_open(path, err, errlen))) {
        vlog_crash_where();
        vcol_crash_thread();
        __atomic_store_n(&vlog_crash_reports, 0, __ATOMIC_RELAXED);
#ifdef _WIN32
        vlog_crash_before = SetUnhandledExceptionFilter(vlog_crash_handler);
#else
#ifdef VLOG_BACKTRACE
        void *a[4]; (void)backtrace(a, 4);                             /* the first call loads a library, which allocates: not in the handler */
#endif
        struct sigaction s;
        memset(&s, 0, sizeof s);
        s.sa_sigaction = vlog_crash_handler;
        s.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&s.sa_mask);
        for (int k = 0; k < VLOG_NSIG; k++) sigaction(vlog_signals[k], NULL, &vlog_crash_before[k]);      /* known before the first handler can run */
        for (int k = 0; !rc && k < VLOG_NSIG; k++) if (sigaction(vlog_signals[k], &s, NULL)) {
            int e = errno;
            while (k-- > 0) sigaction(vlog_signals[k], &vlog_crash_before[k], NULL);
            rc = vu_classify(e, NULL);
            if (err && errlen) snprintf(err, errlen, "no signal handler: %s", strerror(e));
            break;
        }
#endif
        if (rc) vlog_crash_shut(); else __atomic_store_n(&vlog_crash_on, 1, __ATOMIC_RELAXED);
    }
    pthread_mutex_unlock(&vlog_crash_lock);
    return rc;
}
void vcol_crash_remove(void) {
    pthread_mutex_lock(&vlog_crash_lock);
    if (vlog_crash_on) {
        int all = 1;
#ifdef _WIN32
        LPTOP_LEVEL_EXCEPTION_FILTER now = SetUnhandledExceptionFilter(vlog_crash_before);
        if (now != vlog_crash_handler) { SetUnhandledExceptionFilter(now); all = 0; }
#else
        for (int k = 0; k < VLOG_NSIG; k++) {
            struct sigaction now;
            if (!sigaction(vlog_signals[k], NULL, &now) && (now.sa_flags & SA_SIGINFO) && now.sa_sigaction == vlog_crash_handler) sigaction(vlog_signals[k], &vlog_crash_before[k], NULL);
            else all = 0;
        }
#endif
        vlog_crash_shut();                                             /* from here on the handler writes nothing and only passes on */
        if (all) __atomic_store_n(&vlog_crash_on, 0, __ATOMIC_RELAXED);                                    /* somebody who came later may still call it, so it must keep what was there before */
    }
    pthread_mutex_unlock(&vlog_crash_lock);
}
/* VCOL_CRASH, once in a process. Nobody asked in the code, so whoever handles these signals already goes first */
static void vlog_crash_from_env(void) {
    char why[400] = "";
    const char *to = vlog_env("VCOL_CRASH");
    if (!to) return;
#ifndef _WIN32
    for (int k = 0; k < VLOG_NSIG && !why[0]; k++) {
        struct sigaction now;
        if (sigaction(vlog_signals[k], NULL, &now) || (now.sa_flags & SA_SIGINFO) || (now.sa_handler != SIG_DFL && now.sa_handler != SIG_IGN))
            snprintf(why, sizeof why, "the program handles %s itself", vlog_signal_name(vlog_signals[k]));
    }
#endif
    if (why[0] || vcol_crash_install(strcmp(to, "stderr") ? to : NULL, why, sizeof why)) fprintf(stderr, "vcol: VCOL_CRASH is ignored: %s\n", why);
}
#undef VLOG_BACKTRACE
