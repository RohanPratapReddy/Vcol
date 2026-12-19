/* v9os.h: the operating-system layer of the C sources (readers, engine, writer, libvcol, the Python module).
 * On POSIX systems the system headers are used as they are and the v9_* helpers are thin inlines. On Windows (MinGW-w64, 64-bit) the helpers are built from the
 * Win32 API and no pthreads DLL is needed: threads, mutexes, condition variables, read/write locks and once-init come from here (pthread_* names, the subset
 * the sources use), so the extension depends on nothing but the C runtime and zlib.
 * Everything in the sources that is not portable goes through a name that starts with v9_ (or pthread_ / clock_gettime on Windows). */
#ifndef V9OS_H
#define V9OS_H

#ifdef _WIN32
#ifndef __USE_MINGW_ANSI_STDIO
#define __USE_MINGW_ANSI_STDIO 1            /* C99 printf (%zu, %llu) */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif

/* ------------------------------------------------------------------ clocks */
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#endif
#define clock_gettime v9_clock_gettime
static inline int v9_clock_gettime(int which, struct timespec *t) {
    if (which == CLOCK_MONOTONIC) {
        static LARGE_INTEGER freq;
        LARGE_INTEGER c;
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&c);
        t->tv_sec = (time_t)(c.QuadPart / freq.QuadPart);
        t->tv_nsec = (long)((c.QuadPart % freq.QuadPart) * 1000000000LL / freq.QuadPart);
    } else {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        uint64_t u = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ull;      /* 100 ns since 1970 */
        t->tv_sec = (time_t)(u / 10000000ull);
        t->tv_nsec = (long)(u % 10000000ull) * 100;
    }
    return 0;
}
static inline void v9_sleep_ms(double ms) { Sleep(ms < 1 ? 1 : (DWORD)ms); }
static inline void v9_yield(void) { SwitchToThread(); }

/* ------------------------------------------------------------------ threads (the subset of pthreads the sources use) */
typedef struct { HANDLE h; } pthread_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef INIT_ONCE pthread_once_t;
typedef struct { SRWLOCK m; CONDITION_VARIABLE c; int readers, writer; } pthread_rwlock_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER CONDITION_VARIABLE_INIT
#define PTHREAD_ONCE_INIT INIT_ONCE_STATIC_INIT

typedef struct { void *(*fn)(void *); void *arg; } V9ThreadStart;
static DWORD WINAPI v9_thread_main(LPVOID p) {
    V9ThreadStart s = *(V9ThreadStart *)p;
    free(p);
    s.fn(s.arg);
    return 0;
}
static inline int pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg) {
    (void)attr;
    V9ThreadStart *s = (V9ThreadStart *)malloc(sizeof *s);
    if (!s) return ENOMEM;
    s->fn = fn;
    s->arg = arg;
    t->h = CreateThread(NULL, (SIZE_T)8 << 20, v9_thread_main, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);      /* 8 MiB of address space, like Linux */
    if (!t->h) { free(s); return EAGAIN; }
    return 0;
}
static inline int pthread_join(pthread_t t, void **ret) {
    if (ret) *ret = NULL;
    WaitForSingleObject(t.h, INFINITE);
    CloseHandle(t.h);
    return 0;
}
static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a) { (void)a; InitializeSRWLock(m); return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive(m); return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive(m); return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *a) { (void)a; InitializeConditionVariable(c); return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *c) { WakeConditionVariable(c); return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { WakeAllConditionVariable(c); return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { SleepConditionVariableSRW(c, m, INFINITE, 0); return 0; }
/* the absolute time is on CLOCK_REALTIME, like the POSIX call */
static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abs) {
    struct timespec now;
    v9_clock_gettime(CLOCK_REALTIME, &now);
    double ms = (double)(abs->tv_sec - now.tv_sec) * 1000.0 + (double)(abs->tv_nsec - now.tv_nsec) / 1e6;
    if (ms < 0) ms = 0;
    if (ms > 4e9) ms = 4e9;
    if (!SleepConditionVariableSRW(c, m, (DWORD)ms, 0)) return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
    return 0;
}
typedef struct { void (*fn)(void); } V9Once;
static BOOL CALLBACK v9_once_main(PINIT_ONCE o, PVOID p, PVOID *ctx) { (void)o; (void)ctx; ((V9Once *)p)->fn(); return TRUE; }
static inline int pthread_once(pthread_once_t *o, void (*fn)(void)) {
    V9Once v = {fn};
    return InitOnceExecuteOnce(o, v9_once_main, &v, NULL) ? 0 : EINVAL;
}
static inline int pthread_rwlock_init(pthread_rwlock_t *l, const void *a) {
    (void)a;
    InitializeSRWLock(&l->m);
    InitializeConditionVariable(&l->c);
    l->readers = l->writer = 0;
    return 0;
}
static inline int pthread_rwlock_destroy(pthread_rwlock_t *l) { (void)l; return 0; }
static inline int pthread_rwlock_rdlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    while (l->writer) SleepConditionVariableSRW(&l->c, &l->m, INFINITE, 0);
    l->readers++;
    ReleaseSRWLockExclusive(&l->m);
    return 0;
}
static inline int pthread_rwlock_wrlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    while (l->writer || l->readers) SleepConditionVariableSRW(&l->c, &l->m, INFINITE, 0);
    l->writer = 1;
    ReleaseSRWLockExclusive(&l->m);
    return 0;
}
static inline int pthread_rwlock_unlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->m);
    if (l->writer) l->writer = 0; else l->readers--;
    ReleaseSRWLockExclusive(&l->m);
    WakeAllConditionVariable(&l->c);
    return 0;
}

/* ------------------------------------------------------------------ files */
typedef struct _stat64 V9Stat;
#define v9_fstat(fd, st) _fstat64((fd), (st))
#define v9_stat(path, st) _stat64((path), (st))
#define V9_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#define V9_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#ifndef O_BINARY
#define O_BINARY _O_BINARY
#endif
/* open() that shares delete access like POSIX does: a lock file or a segment that another process still has open can be removed (Windows keeps the name
 * until the last handle is closed, a create of the same name fails with EACCES for that moment: V9_EXCL_BUSY) */
static inline int v9_open(const char *path, int flags, ...) {
    DWORD acc = (flags & _O_WRONLY) ? GENERIC_WRITE : (flags & _O_RDWR) ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
    DWORD disp = (flags & _O_CREAT) ? ((flags & _O_EXCL) ? CREATE_NEW : (flags & _O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS) : (flags & _O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, (flags & _O_NOINHERIT) ? FALSE : TRUE};
    HANDLE h = CreateFileA(path, acc, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, disp, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        errno = (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) ? EEXIST : (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? ENOENT : EACCES;
        return -1;
    }
    int fd = _open_osfhandle((intptr_t)h, (flags & (_O_RDONLY | _O_WRONLY | _O_RDWR | _O_APPEND | _O_NOINHERIT)) | _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
}
#define V9_EXCL_BUSY(e) ((e) == EEXIST || (e) == EACCES)
static inline int v9_getpid(void) { return (int)_getpid(); }
static inline int v9_fsync(int fd) { return _commit(fd); }
static inline void v9_fsync_dir(const char *dir) { (void)dir; }              /* NTFS journals the directory entry */
static inline int v9_mkdir(const char *dir) { return _mkdir(dir); }
static inline int v9_link(const char *from, const char *to) {
    if (CreateHardLinkA(to, from, NULL)) return 0;
    DWORD e = GetLastError();
    errno = (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) ? EEXIST : (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? ENOENT : EACCES;
    return -1;
}
/* absolute path of an existing file or directory */
static inline char *v9_realpath(const char *path, char *out) {
    if (!_fullpath(out, path, PATH_MAX)) return NULL;
    if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return NULL; }
    return out;
}
/* 1 if the process certainly does not exist any more */
static inline int v9_pid_gone(long pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_INVALID_PARAMETER;
    DWORD code = 0;
    int gone = GetExitCodeProcess(h, &code) && code != STILL_ACTIVE;
    CloseHandle(h);
    return gone;
}
static inline long v9_ncpus(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n ? (long)n : 1;
}
static inline long v9_pagesize(void) {                                       /* mapping offsets must be multiples of the allocation granularity */
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (long)si.dwAllocationGranularity;
}
BOOLEAN NTAPI SystemFunction036(PVOID, ULONG);                                /* RtlGenRandom (advapi32) */
static inline int v9_random64(uint64_t *out) {            /* 0 on success: bytes from the system's secure random source */
    uint64_t r = 0;
    if (!SystemFunction036(&r, (ULONG)sizeof r)) return -1;
    *out = r;
    return 0;
}
static inline uint64_t v9_random_seed(void) {
    uint64_t r = 0;
    if (!SystemFunction036(&r, (ULONG)sizeof r)) {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        r = (uint64_t)c.QuadPart ^ ((uint64_t)GetTickCount64() << 20);
    }
    return r;
}
/* read-only mapping of [off, off+len) of a file; NULL on failure */
static inline void *v9_mmap_ro(int fd, uint64_t off, size_t len) {
    HANDLE f = (HANDLE)_get_osfhandle(fd);
    if (f == INVALID_HANDLE_VALUE || !len) { errno = EINVAL; return NULL; }
    HANDLE m = CreateFileMappingA(f, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!m) { errno = ENOMEM; return NULL; }
    void *p = MapViewOfFile(m, FILE_MAP_READ, (DWORD)(off >> 32), (DWORD)(off & 0xffffffffu), len);
    CloseHandle(m);                                                           /* the view keeps the mapping alive */
    if (!p) errno = ENOMEM;
    return p;
}
static inline void v9_munmap(void *p, size_t len) { (void)len; UnmapViewOfFile(p); }
static inline void v9_willneed(void *p, size_t len) { (void)p; (void)len; }
static inline int64_t v9_pread(int fd, void *buf, size_t n, uint64_t off) {
    if (_lseeki64(fd, (__int64)off, SEEK_SET) < 0) return -1;
    return _read(fd, buf, (unsigned)(n > 0x40000000u ? 0x40000000u : n));
}
/* libzstd, loaded at run time */
static inline void *v9_dlopen(const char *name) { return (void *)LoadLibraryA(name); }
static inline void *v9_dlsym(void *h, const char *sym) { return h ? (void *)GetProcAddress((HMODULE)h, sym) : NULL; }
#define V9_ZSTD_NAMES "libzstd.dll", "zstd.dll"

#else /* ---------------------------------------------------------------- POSIX */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <sys/random.h>
#endif

#ifndef O_BINARY
#define O_BINARY 0
#endif
typedef struct stat V9Stat;
#define v9_fstat(fd, st) fstat((fd), (st))
#define v9_stat(path, st) stat((path), (st))
#define V9_ISREG(m) S_ISREG(m)
#define V9_ISDIR(m) S_ISDIR(m)
#define v9_open open
#define V9_EXCL_BUSY(e) ((e) == EEXIST)
static inline int v9_getpid(void) { return (int)getpid(); }
static inline int v9_fsync(int fd) { return fsync(fd); }
static inline void v9_fsync_dir(const char *dir) {
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
}
static inline int v9_mkdir(const char *dir) { return mkdir(dir, 0777); }
static inline int v9_link(const char *from, const char *to) { return link(from, to); }
static inline char *v9_realpath(const char *path, char *out) { return realpath(path, out); }
static inline int v9_pid_gone(long pid) { return kill((pid_t)pid, 0) != 0 && errno == ESRCH; }
static inline long v9_ncpus(void) { long c = sysconf(_SC_NPROCESSORS_ONLN); return c < 1 ? 1 : c; }
static inline long v9_pagesize(void) { return sysconf(_SC_PAGESIZE); }
static inline void v9_sleep_ms(double ms) {
    struct timespec t = {(time_t)(ms / 1000), (long)((ms - (double)((time_t)(ms / 1000)) * 1000) * 1e6)};
    nanosleep(&t, NULL);
}
static inline void v9_yield(void) { sched_yield(); }
static inline int v9_random64(uint64_t *out) {            /* 0 on success: bytes from the system's secure random source (getrandom, getentropy, then /dev/urandom) */
    uint64_t r = 0;
#if defined(__linux__) && defined(SYS_getrandom)
    if (syscall(SYS_getrandom, &r, sizeof r, 0) == (long)sizeof r) { *out = r; return 0; }
#elif defined(__APPLE__)
    if (getentropy(&r, sizeof r) == 0) { *out = r; return 0; }
#endif
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, &r, sizeof r);
    close(fd);
    if (n != (ssize_t)sizeof r) return -1;
    *out = r;
    return 0;
}
static inline uint64_t v9_random_seed(void) {
    uint64_t seed = 0;
    if (v9_random64(&seed) != 0) seed = 0;
    return seed;
}
static inline void *v9_mmap_ro(int fd, uint64_t off, size_t len) {
    void *p = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, (off_t)off);
    return p == MAP_FAILED ? NULL : p;
}
static inline void v9_munmap(void *p, size_t len) { munmap(p, len); }
static inline void v9_willneed(void *p, size_t len) { madvise(p, len, MADV_WILLNEED); }
static inline int64_t v9_pread(int fd, void *buf, size_t n, uint64_t off) { return (int64_t)pread(fd, buf, n, (off_t)off); }
static inline void *v9_dlopen(const char *name) { return dlopen(name, RTLD_NOW | RTLD_LOCAL); }
static inline void *v9_dlsym(void *h, const char *sym) { return dlsym(h ? h : RTLD_DEFAULT, sym); }
#define V9_ZSTD_NAMES "libzstd.so.1", "libzstd.so", "libzstd.1.dylib", "libzstd.dylib"
#if defined(__linux__)
#define V9_ZSTD_SYSTEM_PATHS "/usr/lib/x86_64-linux-gnu/libzstd.so.1", "/usr/lib/aarch64-linux-gnu/libzstd.so.1", "/lib/x86_64-linux-gnu/libzstd.so.1", \
    "/lib/aarch64-linux-gnu/libzstd.so.1", "/usr/lib64/libzstd.so.1", "/lib64/libzstd.so.1", "/usr/lib/libzstd.so.1", "/usr/local/lib/libzstd.so.1"
#endif
#endif


/* ---- scratch files next to an output: unpredictable names, created exclusively ---------------------------------------------------------------- */
/* 16 hex digits from the secure random source. If that source is unavailable the digits come from the clock and the process id: such a name can be guessed,
 * so the files made with it are still created with v9_fopen_excl, which fails (rather than follows a planted link or reuses a planted file). */
static inline void v9_token(char out[17]) {
    uint64_t r = 0;
    if (v9_random64(&r) != 0) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); r = ((uint64_t)t.tv_nsec << 20) ^ ((uint64_t)t.tv_sec * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)v9_getpid() << 40); }
    snprintf(out, 17, "%016llx", (unsigned long long)r);
}
/* A new empty file opened "w+b": created with O_EXCL (a file or a symbolic link already at the name makes it fail, nothing is followed), mode 0600. */
static inline FILE *v9_fopen_excl(const char *path) {
    int fd = v9_open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_BINARY, 0600);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "w+b");
    if (!f) { close(fd); unlink(path); }
    return f;
}

#endif
