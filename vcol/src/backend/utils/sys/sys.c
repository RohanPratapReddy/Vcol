/* sys.c: see sys.h. vcol.c includes this file first of all, everything else may use it; compiled by itself it is empty. */
#ifndef VCOL_UTILS_INSIDE
typedef int sys_part_of_vcol_c;
#else
#include "sys.h"
#ifdef _WIN32
#include <winioctl.h>
#endif
#ifndef _WIN32
#include <dirent.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#ifdef __linux__
#include <sys/auxv.h>
#endif
#if defined(__APPLE__)
#include <libproc.h>
#endif
#endif

/* ================================================================ errors */

const char *sys_strerror(int e) {
    switch (e) {
    case 0: return "no error";
    case EPERM: return "operation not permitted";
    case ENOENT: return "no such file or folder";
    case EINTR: return "interrupted";
    case EIO: return "the device failed";
    case E2BIG: return "too many arguments";
    case EBADF: return "bad file descriptor";
    case ECHILD: return "no child process";
    case EAGAIN: return "try again";
    case ENOMEM: return "out of memory";
    case EACCES: return "permission denied";
    case EBUSY: return "in use";
    case EEXIST: return "it exists already";
    case EXDEV: return "on another file system";
    case ENODEV: return "no such device";
    case ENOTDIR: return "not a folder";
    case EISDIR: return "it is a folder";
    case EINVAL: return "invalid argument";
    case ENFILE: return "too many open files in the system";
    case EMFILE: return "too many open files";
    case EFBIG: return "file too large";
    case ENOSPC: return "no space left on the device";
    case ESPIPE: return "not possible on a pipe";
    case EROFS: return "read-only file system";
    case EPIPE: return "the other side is gone";
    case ERANGE: return "out of range";
    case EDEADLK: return "this would be a deadlock";
    case ENAMETOOLONG: return "name too long";
    case ENOSYS: return "not supported by this system";
    case ENOTEMPTY: return "the folder is not empty";
    case ETIMEDOUT: return "timed out";
    case ECONNREFUSED: return "nobody listens there";
    case ECONNRESET: return "the connection was cut";
    case EADDRINUSE: return "the address is in use";
    case ENETUNREACH: return "the network cannot be reached";
    case EILSEQ: return "text that is not valid";
#ifdef EOPNOTSUPP
#if EOPNOTSUPP != ENOSYS
    case EOPNOTSUPP: return "not supported here";
#endif
#endif
#ifdef ELOOP
    case ELOOP: return "a link, or too many links";
#endif
#ifdef EDQUOT
    case EDQUOT: return "over the quota";
#endif
#ifdef ESTALE
    case ESTALE: return "the file is gone from the server";
#endif
#ifdef ETXTBSY
    case ETXTBSY: return "the program is running";
#endif
    default: return "unknown error of the system";
    }
}
int sys_classify(int e) {
    switch (e) {
    case 0: return VU_OK;
    case ENOENT: case ENOTDIR: return VU_E_NOTFOUND;
    case EEXIST: case ENOTEMPTY: return VU_E_EXISTS;
    case EACCES: case EPERM: case EROFS: return VU_E_PERM;
    case ENOSPC: case EMFILE: case ENFILE: case EFBIG: case ENOMEM: return VU_E_FULL;
#ifdef EDQUOT
    case EDQUOT: return VU_E_FULL;
#endif
    case EAGAIN: case EBUSY: case EADDRINUSE: return VU_E_BUSY;
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK: return VU_E_BUSY;
#endif
#ifdef ETXTBSY
    case ETXTBSY: return VU_E_BUSY;
#endif
    case EINVAL: case EISDIR: case ENAMETOOLONG: case EBADF: case ESPIPE: case EILSEQ: return VU_E_ARG;
#ifdef ELOOP
    case ELOOP: return VU_E_ARG;
#endif
    case EIO: case EINTR: case ETIMEDOUT: case ECONNRESET: case ECONNREFUSED: case ENETUNREACH: case EPIPE: return VU_E_IO;
#ifdef ESTALE
    case ESTALE: return VU_E_IO;
#endif
#ifdef EBADMSG
    case EBADMSG: return VU_E_CORRUPT;
#endif
    case ENOSYS: return VU_E_UNSUPPORTED;
#ifdef EOPNOTSUPP
#if EOPNOTSUPP != ENOSYS
    case EOPNOTSUPP: return VU_E_UNSUPPORTED;
#endif
#endif
    default: return VU_E_OTHER;
    }
}

#ifdef _WIN32
int sys_errno_of(unsigned long w) {
    switch (w) {
    case ERROR_SUCCESS: return 0;
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_DRIVE: case ERROR_BAD_NETPATH: case ERROR_MOD_NOT_FOUND: return ENOENT;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return EEXIST;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY;
    case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: case ERROR_PRIVILEGE_NOT_HELD: return EACCES;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_BUSY: case ERROR_PIPE_BUSY: case ERROR_USER_MAPPED_FILE: return EBUSY;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_TOO_MANY_OPEN_FILES: return EMFILE;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: return ENOMEM;
    case ERROR_NOT_SAME_DEVICE: return EXDEV;
    case ERROR_BROKEN_PIPE: case ERROR_NO_DATA: case ERROR_PIPE_NOT_CONNECTED: return EPIPE;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG;
    case ERROR_NO_UNICODE_TRANSLATION: return EILSEQ;
    case ERROR_INVALID_HANDLE: return EBADF;
    case ERROR_INVALID_PARAMETER: case ERROR_INVALID_NAME: case ERROR_BAD_PATHNAME: return EINVAL;
    case ERROR_NOT_SUPPORTED: case ERROR_CALL_NOT_IMPLEMENTED: case ERROR_INVALID_FUNCTION: return ENOSYS;
    case WAIT_TIMEOUT: case ERROR_SEM_TIMEOUT: return ETIMEDOUT;
    default: return EIO;
    }
}
static int sys_win_fail(void) { errno = sys_errno_of(GetLastError()); return -1; }
wchar_t *sys_wide(const char *path) {
    UINT cp = CP_UTF8;
    int n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!n) { cp = CP_ACP; n = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, path, -1, NULL, 0); }      /* callers from before this was UTF-8 */
    if (!n) { errno = EILSEQ; return NULL; }
    wchar_t *w = (wchar_t *)malloc(((size_t)n + 8) * sizeof *w);
    if (!w) { errno = ENOMEM; return NULL; }
    MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, path, -1, w, n);
    if (n <= MAX_PATH - 12 || !wcsncmp(w, L"\\\\?\\", 4) || !wcsncmp(w, L"\\\\.\\", 4)) return w;      /* a folder must leave room for a short name: 12 */
    DWORD m = GetFullPathNameW(w, 0, NULL, NULL);                     /* \\?\ takes a path as it is: whole, with \ and without .. */
    wchar_t *f = m ? (wchar_t *)malloc(((size_t)m + 8) * sizeof *f) : NULL;
    if (!f) { free(w); errno = m ? ENOMEM : EINVAL; return NULL; }
    int unc;
    wchar_t *at = f + 8;
    DWORD got = GetFullPathNameW(w, m, at, NULL);
    free(w);
    if (!got || got >= m) { free(f); errno = EINVAL; return NULL; }
    unc = at[0] == L'\\' && at[1] == L'\\';
    const wchar_t *head = unc ? L"\\\\?\\UNC\\" : L"\\\\?\\";
    if (unc) at += 2;
    size_t hl = wcslen(head);
    memmove(f + hl, at, (wcslen(at) + 1) * sizeof *f);
    memcpy(f, head, hl * sizeof *f);
    return f;
}
char *sys_narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = n ? (char *)malloc((size_t)n) : NULL;
    if (!s) { errno = n ? ENOMEM : EILSEQ; return NULL; }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}
#endif

/* ================================================================ files */

int sys_open(const char *path, int flags, int mode) {
#ifdef _WIN32
    (void)mode;
    wchar_t *w = sys_wide(path);
    if (!w) return -1;
    DWORD acc = (flags & _O_WRONLY) ? GENERIC_WRITE : (flags & _O_RDWR) ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
    DWORD disp = (flags & _O_CREAT) ? ((flags & _O_EXCL) ? CREATE_NEW : (flags & _O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS) : (flags & _O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, (flags & _O_NOINHERIT) ? FALSE : TRUE};
    HANDLE h = CreateFileW(w, acc, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa, disp, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return sys_win_fail();
    int fd = _open_osfhandle((intptr_t)h, (flags & (_O_RDONLY | _O_WRONLY | _O_RDWR | _O_APPEND | _O_NOINHERIT)) | _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
#else
    int fd;
    do fd = open(path, flags, mode); while (fd < 0 && errno == EINTR);
    return fd;
#endif
}
int sys_flush(int fd) {
    int rc;
#ifdef __APPLE__
    do rc = fcntl(fd, F_FULLFSYNC); while (rc < 0 && errno == EINTR);
    if (rc >= 0) return 0;
    if (errno != ENOTSUP && errno != EINVAL && errno != ENOTTY) return -1;      /* a real failure must not be hidden by a weaker call that succeeds */
#endif
    do rc = v9_fsync(fd); while (rc < 0 && errno == EINTR);
    return rc;
}
int sys_rename(const char *from, const char *to) {
#ifdef _WIN32
    wchar_t *a = sys_wide(from), *b = a ? sys_wide(to) : NULL;
    int rc = -1;
    if (b) rc = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : sys_win_fail();
    free(a); free(b);
    return rc;
#else
    return rename(from, to);
#endif
}
int sys_link(const char *from, const char *to) {
#ifdef _WIN32
    wchar_t *a = sys_wide(from), *b = a ? sys_wide(to) : NULL;
    int rc = -1;
    if (b) rc = CreateHardLinkW(b, a, NULL) ? 0 : sys_win_fail();
    free(a); free(b);
    return rc;
#else
    return link(from, to);
#endif
}
int sys_unlink(const char *path) {
#ifdef _WIN32
    wchar_t *w = sys_wide(path);
    if (!w) return -1;
    int rc = DeleteFileW(w) ? 0 : sys_win_fail();
    free(w);
    return rc;
#else
    return unlink(path);
#endif
}
int sys_mkdir(const char *path, int mode) {
#ifdef _WIN32
    (void)mode;
    if (path[0] && path[1] == ':' && !path[2]) { errno = EEXIST; return -1; }      /* "C:": it is there; Windows says "access denied", and the runtime of Microsoft cannot stat it */
    wchar_t *w = sys_wide(path);
    if (!w) return -1;
    int rc = CreateDirectoryW(w, NULL) ? 0 : sys_win_fail();
    free(w);
    return rc;
#else
    return mkdir(path, (mode_t)mode);
#endif
}
int sys_alone(const char *path) {
    int yes = 0;
#if defined(_WIN32)
    wchar_t *w = sys_wide(path);
    if (!w) return -1;
    BY_HANDLE_FILE_INFORMATION i;                                     /* with no sharing at all it opens only when nobody else has a handle. Vcol keeps one for whatever it has mapped */
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION ? 0 : -1;
    yes = GetFileInformationByHandle(h, &i) && i.nNumberOfLinks == 1 ? 1 : -1;
    CloseHandle(h);
#elif defined(__linux__) && defined(F_SETLEASE) && defined(F_SETSIG)
    /* a write lease is given only to the only one who has a file open. Who asks for the file in the instant in which there is one sends a signal, so it is set to one that nobody notices */
    struct stat st;
    const int fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    yes = -1;
    if (!fstat(fd, &st) && st.st_nlink == 1 && !fcntl(fd, F_SETSIG, SIGURG)) {
        if (!fcntl(fd, F_SETLEASE, F_WRLCK)) yes = fcntl(fd, F_SETLEASE, F_UNLCK) ? -1 : 1;
        else if (errno == EAGAIN) yes = 0;
    }
    close(fd);
#elif defined(__APPLE__)
    struct stat st;                                                   /* programs of other users are not listed, unless root asks: so they must not be able to open it */
    pid_t who[16];
    if (stat(path, &st) || st.st_nlink != 1 || (geteuid() && (st.st_uid != geteuid() || (st.st_mode & 077)))) return -1;
    const int n = proc_listpidspath(PROC_ALL_PIDS, 0, path, 0, who, (int)sizeof who);
    yes = n < 0 ? -1 : n == 0;
#else
    (void)path;
    yes = -1;
#endif
    return yes;
}
#ifdef _WIN32
/* where a link or a junction leads, as it is written there. free(), or NULL */
char *sys_link_of(const wchar_t *w) {
    HANDLE h = CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL, NULL); if (h == INVALID_HANDLE_VALUE) return NULL;
    uint8_t *b = (uint8_t *)calloc(1, 16384 + 2); DWORD n = 0, tag; char *o = NULL; uint16_t v[4];
    if (b && DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, b, 16384, &n, NULL) && n >= 16) {      /* tag 4, length 2, 2, then where the two names are */
        memcpy(&tag, b, 4); memcpy(v, b + 8, 8); const size_t at = tag == IO_REPARSE_TAG_SYMLINK ? 20 : 16;
        if (tag == 0xA000001Du && n > 12) { if ((o = (char *)malloc(n - 11))) { memcpy(o, b + 12, n - 12); o[n - 12] = 0; } }      /* of WSL: UTF-8 */
        else if (tag == IO_REPARSE_TAG_SYMLINK || tag == IO_REPARSE_TAG_MOUNT_POINT) {
            const size_t k = v[3] ? 2 : 0, from = at + v[k], m = v[k + 1];      /* the name for people, else the other one */
            if (from + m <= n) { wchar_t *t = (wchar_t *)calloc(1, m + 2); if (t) { memcpy(t, b + from, m); o = sys_narrow(wcsncmp(t, L"\\??\\", 4) ? t : t + 4); free(t); } }
        }
    }
    CloseHandle(h); free(b); return o;
}
#endif
int sys_far(const char *path) {
#ifdef _WIN32
    wchar_t *w = sys_wide(path); const DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES; free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & (0x00400000u | 0x00040000u | FILE_ATTRIBUTE_OFFLINE)) != 0;      /* RECALL_ON_DATA_ACCESS, RECALL_ON_OPEN */
#else
    (void)path; return 0;
#endif
}
int sys_is_link(const char *path) {
#ifdef _WIN32
    wchar_t *w = sys_wide(path);
    if (!w) return 0;
    DWORD a = GetFileAttributesW(w), tag = 0;
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT)) {      /* files in a cloud and packed ones have the mark too, and are no links: the kind tells */
        FILE_ATTRIBUTE_TAG_INFO t; HANDLE h = CreateFileW(w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL, NULL);
        tag = 0x20000000u;                                            /* not known: taken for a link */
        if (h != INVALID_HANDLE_VALUE) { if (GetFileInformationByHandleEx(h, FileAttributeTagInfo, &t, sizeof t)) tag = t.ReparseTag; CloseHandle(h); }
    }
    free(w);
    return (tag & 0x20000000u) != 0;
#else
    struct stat st;
    return !lstat(path, &st) && S_ISLNK(st.st_mode);
#endif
}

static int sys_cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int sys_name_add(char ***l, uint64_t *n, uint64_t *cap, char *name /* taken */) {
    if (!name) return -1;
    if (!strcmp(name, ".") || !strcmp(name, "..")) { free(name); return 0; }
    if (*n == *cap) {
        uint64_t c = *cap * 2 + 16;
        char **q = (char **)realloc(*l, (size_t)c * sizeof *q);
        if (!q) { free(name); errno = ENOMEM; return -1; }
        *l = q; *cap = c;
    }
    (*l)[(*n)++] = name;
    return 0;
}
int64_t sys_names(const char *dir, char ***out) {
    char **l = NULL;
    uint64_t n = 0, cap = 0;
    int bad = 0, e = 0;
    *out = NULL;
#ifdef _WIN32
    size_t dl = strlen(dir);
    char *pat = (char *)malloc(dl + 3);
    if (!pat) { errno = ENOMEM; return -1; }
    memcpy(pat, dir, dl);
    if (dl && dir[dl - 1] != '/' && dir[dl - 1] != '\\') pat[dl++] = '\\';
    pat[dl] = '*'; pat[dl + 1] = 0;
    wchar_t *w = sys_wide(pat);
    free(pat);
    if (!w) return -1;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return sys_win_fail();
    do bad = sys_name_add(&l, &n, &cap, sys_narrow(fd.cFileName)); while (!bad && FindNextFileW(h, &fd));
    if (bad) e = errno;
    else if (GetLastError() != ERROR_NO_MORE_FILES) { sys_win_fail(); e = errno; bad = 1; }
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return -1;
    while (!bad) {
        errno = 0;
        struct dirent *x = readdir(d);
        if (!x) { if ((e = errno)) bad = 1; break; }
        if (sys_name_add(&l, &n, &cap, v9_strdup(x->d_name))) { bad = 1; e = errno ? errno : ENOMEM; }
    }
    closedir(d);
#endif
    if (bad) { while (n) free(l[--n]); free(l); errno = e; return -1; }
    if (n) qsort(l, (size_t)n, sizeof *l, sys_cmp_name);
    *out = l;
    return (int64_t)n;
}

/* ================================================================ the process, time */

static const char *(*sys_ask)(int var, const char *name);
void sys_settings_from(const char *(*ask)(int, const char *)) { __atomic_store_n(&sys_ask, ask, __ATOMIC_RELEASE); }
static const char *sys_asked(int var, const char *name) { const char *(*const f)(int, const char *) = __atomic_load_n(&sys_ask, __ATOMIC_ACQUIRE); return f ? f(var, name) : NULL; }
const char *sys_env(const char *name) { const char *s = getenv(name); return s && *s ? s : sys_asked(1, name); }
const char *sys_setting(const char *key) { return sys_asked(0, key); }
int64_t sys_setting_num(const char *key, int64_t none) { const char *s = sys_asked(0, key); return s ? strtoll(s, NULL, 10) : none; }
int sys_setting_on(const char *key, int none) { const char *s = sys_asked(0, key); return s ? *s == 't' : none; }
int sys_privileged(void) {
#if defined(_WIN32)
    return 0;
#elif defined(__linux__)
    return getauxval(AT_SECURE) != 0;                                 /* also file capabilities, which the user ids do not show */
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    return issetugid() != 0;
#else
    return getuid() != geteuid() || getgid() != getegid();
#endif
}
uint64_t sys_mono_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }

/* ================================================================ local streams */

#define SYS_WAIT_MS 1000                                              /* a read gives the caller a chance to look around this often */
#ifdef _WIN32
struct SysChan { HANDLE h; int listens; wchar_t name[64]; };
static void sys_pipe_name(const char *path, wchar_t out[64]) {
    uint8_t d[32];
    char full[PATH_MAX * 3];
    const char *p = v9_realpath(path, full) ? full : path;            /* a socket has no file here: usually the text as it was given */
    v9_sha256((const uint8_t *)p, strlen(p), d);
    wcscpy(out, L"\\\\.\\pipe\\vcol-");
    static const wchar_t x[] = L"0123456789abcdef";
    size_t n = wcslen(out);
    for (int k = 0; k < 16; k++) { out[n++] = x[d[k] >> 4]; out[n++] = x[d[k] & 15]; }
    out[n] = 0;
}
/* the default rights of a pipe let everybody read, but only its owner, administrators and the system write: a client of somebody else cannot open it both ways */
static HANDLE sys_pipe_new(const wchar_t *name, int first) {
    return CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0), PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                            PIPE_UNLIMITED_INSTANCES, 1u << 16, 1u << 16, 0, NULL);
}
int sys_listen(const char *path, SysChan **out) {
    SysChan *c = (SysChan *)calloc(1, sizeof *c);
    if (!c) { errno = ENOMEM; return -1; }
    sys_pipe_name(path, c->name);
    c->listens = 1;
    c->h = sys_pipe_new(c->name, 1);
    if (c->h == INVALID_HANDLE_VALUE) { DWORD e = GetLastError(); free(c); errno = e == ERROR_ACCESS_DENIED ? EADDRINUSE : sys_errno_of(e); return -1; }
    *out = c;
    return 0;
}
/* one operation, ended when it takes longer than ms. -> bytes, SYS_AGAIN, SYS_FAILED */
static int64_t sys_pipe_wait(HANDLE h, OVERLAPPED *o, BOOL now, DWORD ms) {
    DWORD n = 0, e = now ? 0 : GetLastError();
    if (!now && e == ERROR_PIPE_CONNECTED) return 0;
    if (!now && e != ERROR_IO_PENDING) { errno = sys_errno_of(e); return SYS_FAILED; }
    if (!now && WaitForSingleObject(o->hEvent, ms) == WAIT_TIMEOUT) {
        CancelIoEx(h, o);
        if (GetOverlappedResult(h, o, &n, TRUE)) return (int64_t)n;   /* it was done after all */
        if (GetLastError() == ERROR_OPERATION_ABORTED) return SYS_AGAIN;
        sys_win_fail();
        return SYS_FAILED;
    }
    if (!GetOverlappedResult(h, o, &n, TRUE)) { sys_win_fail(); return SYS_FAILED; }
    return (int64_t)n;
}
int sys_accept(SysChan *l, uint32_t ms, SysChan **out) {
    OVERLAPPED o;
    memset(&o, 0, sizeof o);
    if (l->h == INVALID_HANDLE_VALUE && (l->h = sys_pipe_new(l->name, 0)) == INVALID_HANDLE_VALUE) return sys_win_fail();
    if (!(o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL))) return sys_win_fail();
    int64_t r = sys_pipe_wait(l->h, &o, ConnectNamedPipe(l->h, &o), ms);
    CloseHandle(o.hEvent);
    if (r < 0) return (int)r;
    SysChan *c = (SysChan *)calloc(1, sizeof *c);
    if (!c) { DisconnectNamedPipe(l->h); errno = ENOMEM; return SYS_FAILED; }
    c->h = l->h;
    l->h = sys_pipe_new(l->name, 0);                                  /* the next caller finds one that waits; when this fails, the next accept tries again */
    *out = c;
    return 0;
}
int sys_connect(const char *path, SysChan **out) {
    SysChan *c = (SysChan *)calloc(1, sizeof *c);
    if (!c) { errno = ENOMEM; return -1; }
    sys_pipe_name(path, c->name);
    for (int k = 0;; k++) {
        c->h = CreateFileW(c->name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (c->h != INVALID_HANDLE_VALUE) break;
        DWORD e = GetLastError();
        if (e == ERROR_PIPE_BUSY && k < 5) { WaitNamedPipeW(c->name, 1000); continue; }
        free(c);
        errno = e == ERROR_FILE_NOT_FOUND ? ECONNREFUSED : sys_errno_of(e);
        return -1;
    }
    *out = c;
    return 0;
}
int64_t sys_chan_read(void *chan, void *p, size_t n) {
    SysChan *c = (SysChan *)chan;
    OVERLAPPED o;
    memset(&o, 0, sizeof o);
    if (!(o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL))) return sys_win_fail();
    int64_t r = sys_pipe_wait(c->h, &o, ReadFile(c->h, p, (DWORD)(n > 1u << 30 ? 1u << 30 : n), NULL, &o), SYS_WAIT_MS);
    CloseHandle(o.hEvent);
    return r == SYS_FAILED && errno == EPIPE ? SYS_CLOSED : r;
}
int64_t sys_chan_write(void *chan, const void *p, size_t n) {
    SysChan *c = (SysChan *)chan;
    size_t done = 0;
    while (done < n) {
        OVERLAPPED o;
        memset(&o, 0, sizeof o);
        if (!(o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL))) return sys_win_fail();
        size_t k = n - done > 1u << 20 ? 1u << 20 : n - done;
        int64_t r = sys_pipe_wait(c->h, &o, WriteFile(c->h, (const char *)p + done, (DWORD)k, NULL, &o), 30000);
        CloseHandle(o.hEvent);
        if (r <= 0) { if (r == SYS_AGAIN) errno = ETIMEDOUT; return SYS_FAILED; }
        done += (size_t)r;
    }
    return (int64_t)n;
}
void sys_chan_close(void *chan) {
    SysChan *c = (SysChan *)chan;
    if (!c) return;
    if (c->h != INVALID_HANDLE_VALUE) { if (!c->listens) FlushFileBuffers(c->h); CloseHandle(c->h); }
    free(c);
}
#else
struct SysChan { int fd, listens, lock; char path[sizeof(((struct sockaddr_un *)0)->sun_path)]; };
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0                                                /* macOS: the socket itself says it, SO_NOSIGPIPE */
#endif
static int sys_socket(void) {
#ifdef SOCK_CLOEXEC
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    return fd;
}
static void sys_quiet(int fd) {
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
    (void)fd;
#endif
}
static int sys_address(const char *path, struct sockaddr_un *a) {
    size_t n = strlen(path);
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    if (!n || n >= sizeof a->sun_path) { errno = n ? ENAMETOOLONG : EINVAL; return -1; }
    memcpy(a->sun_path, path, n + 1);
    return 0;
}
static int sys_same_user(int fd) {
#ifdef __linux__
    struct ucred u;
    socklen_t n = sizeof u;
    return !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &n) && u.uid == geteuid();
#else
    uid_t u; gid_t g;
    return !getpeereid(fd, &u, &g) && u == geteuid();
#endif
}
static SysChan *sys_chan_of(int fd) {
    SysChan *c = (SysChan *)calloc(1, sizeof *c);
    if (!c) { close(fd); errno = ENOMEM; return NULL; }
    c->fd = fd; c->lock = -1;
    sys_quiet(fd);
    return c;
}
/* a lock beside the socket says whether somebody listens: a file that a dead process left can be taken away without taking that of a living one */
int sys_listen(const char *path, SysChan **out) {
    struct sockaddr_un a;
    if (sys_address(path, &a)) return -1;
    char lp[sizeof a.sun_path + 8];
    snprintf(lp, sizeof lp, "%s.lock", path);
    int lock = sys_open(lp, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600), fd = -1, e;
    if (lock < 0) return -1;
    if (v9_flock_ex(lock, 1)) { e = errno == EWOULDBLOCK ? EADDRINUSE : errno; goto bad; }
    struct stat st;
    if (!lstat(path, &st)) {
        if (!S_ISSOCK(st.st_mode)) { e = EEXIST; goto bad; }          /* nobody's file is removed because of a wrong name */
        if (unlink(path)) { e = errno; goto bad; }
    }
    if ((fd = sys_socket()) < 0) { e = errno; goto bad; }
    /* until chmod the mode is what the umask leaves. Whoever gets in meanwhile is turned away by sys_accept; the umask belongs to the whole process and is not touched */
    if (bind(fd, (struct sockaddr *)&a, sizeof a) || chmod(path, 0600) || listen(fd, 16)) { e = errno; goto bad; }
    SysChan *c = sys_chan_of(fd);
    if (!c) { fd = -1; e = ENOMEM; goto bad; }
    c->listens = 1; c->lock = lock;
    memcpy(c->path, a.sun_path, sizeof c->path);
    *out = c;
    return 0;
bad:
    if (fd >= 0) close(fd);
    close(lock);
    errno = e;
    return -1;
}
static int sys_ready(int fd, short what, uint32_t ms) {               /* 1, 0: not in this time, -1 */
    uint64_t end = sys_mono_ms() + ms;
    for (;;) {
        struct pollfd p = {fd, what, 0};
        uint64_t now = sys_mono_ms(), left = end > now ? end - now : 0;
        int r = poll(&p, 1, left > INT_MAX ? INT_MAX : (int)left);
        if (r > 0) return 1;
        if (!r) return 0;
        if (errno != EINTR) return -1;
    }
}
int sys_accept(SysChan *l, uint32_t ms, SysChan **out) {
    int r = sys_ready(l->fd, POLLIN, ms);
    if (r <= 0) return r ? SYS_FAILED : SYS_AGAIN;
#ifdef __linux__
    int fd = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
#else
    int fd = accept(l->fd, NULL, NULL);
#endif
    if (fd < 0) return errno == EINTR || errno == ECONNABORTED || errno == EAGAIN ? SYS_AGAIN : SYS_FAILED;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (!sys_same_user(fd)) { close(fd); return SYS_AGAIN; }
    return (*out = sys_chan_of(fd)) ? 0 : SYS_FAILED;
}
int sys_connect(const char *path, SysChan **out) {
    struct sockaddr_un a;
    if (sys_address(path, &a)) return -1;
    int fd = sys_socket();
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { int e = errno; close(fd); errno = e; return -1; }
    if (!sys_same_user(fd)) { close(fd); errno = EACCES; return -1; }      /* somebody else made this socket */
    return (*out = sys_chan_of(fd)) ? 0 : -1;
}
int64_t sys_chan_read(void *chan, void *p, size_t n) {
    SysChan *c = (SysChan *)chan;
    int r = sys_ready(c->fd, POLLIN, SYS_WAIT_MS);
    if (r <= 0) return r ? SYS_FAILED : SYS_AGAIN;
    ssize_t k = recv(c->fd, p, n > 1u << 30 ? 1u << 30 : n, 0);
    if (k >= 0) return (int64_t)k;
    return errno == EINTR || errno == EAGAIN ? SYS_AGAIN : errno == ECONNRESET ? SYS_CLOSED : SYS_FAILED;
}
int64_t sys_chan_write(void *chan, const void *p, size_t n) {
    SysChan *c = (SysChan *)chan;
    size_t done = 0;
    while (done < n) {
        int r = sys_ready(c->fd, POLLOUT, 30000);
        if (r <= 0) { if (!r) errno = ETIMEDOUT; return SYS_FAILED; }      /* the other side takes nothing for 30 seconds */
        ssize_t k = send(c->fd, (const char *)p + done, n - done > 1u << 30 ? 1u << 30 : n - done, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (k < 0) { if (errno == EINTR || errno == EAGAIN) continue; return SYS_FAILED; }
        done += (size_t)k;
    }
    return (int64_t)n;
}
void sys_chan_close(void *chan) {
    SysChan *c = (SysChan *)chan;
    if (!c) return;
    if (c->listens) unlink(c->path);                                  /* while the lock is held: it is ours */
    close(c->fd);
    if (c->lock >= 0) close(c->lock);
    free(c);
}
#endif
#undef SYS_WAIT_MS

/* ================================================================ moved here from vcol.c */

/* memory for a large result: one page of 2 MiB costs the system far less than 512 small ones. free() as always */
static inline void *big_alloc(size_t n) {
    void *p = malloc(n ? n : 1);
#if defined(__linux__) && defined(MADV_HUGEPAGE)
    const uintptr_t page = (uintptr_t)2 << 20;
    if (p && n >= 2 * page) { const uintptr_t a = ((uintptr_t)p + page - 1) & ~(page - 1), b = ((uintptr_t)p + n) & ~(page - 1); if (b > a) { const int e = errno; (void)madvise((void *)a, b - a, MADV_HUGEPAGE); errno = e; } }
#endif
    return p;
}

static inline double mono_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec; }

static inline int64_t wall_ms(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
#endif
