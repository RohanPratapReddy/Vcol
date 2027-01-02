/* sys.h: what Vcol asks the operating system for (design: .dmp/design/os-sys-replication.md, section 4). Internal, not installed.
 *
 * sys.c also has, from vcol.c: how many threads a call may use, w5_map (work for several threads), mono_now and wall_ms.
 * The v9_ functions for files, clocks and mapping stay in vcol.h for now: the Python module and the tests use them from there.
 * Functions that fail return -1 with errno set, on Windows too, unless it says something else. */
#ifndef VCOL_SYS_H
#define VCOL_SYS_H
#include "../../vcol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- errors */
const char *sys_strerror(int e);                                      /* always the same English text, whatever setlocale says; never NULL. For several threads */
int sys_classify(int e);                                              /* the VU_E_ class of an errno; 0 for 0 */
#ifdef _WIN32
int sys_errno_of(unsigned long win);                                  /* the errno that says the same as a GetLastError() */
wchar_t *sys_wide(const char *path);                                  /* malloc'ed. UTF-8, or else the code page of the process; long absolute paths get \\?\ in front. NULL with errno */
char *sys_narrow(const wchar_t *w);                                   /* malloc'ed UTF-8 */
#endif

/* ---- files. Paths are UTF-8 */
int sys_open(const char *path, int flags, int mode);                  /* as v9_open. Children do not inherit it when O_CLOEXEC is in flags */
int sys_flush(int fd);                                                /* through to the disk itself: on macOS fsync alone stops at the memory of the disk */
int sys_rename(const char *from, const char *to);                     /* replaces */
int sys_link(const char *from, const char *to);
int sys_unlink(const char *path);
int sys_mkdir(const char *path, int mode);                            /* mode: not on Windows */
/* 1: nobody on this computer has the file open or mapped, this program neither; it has one name. 0: somebody has. -1: the system does not say it for certain (Linux: only the owner of the
 * file is told; macOS: the owner, for a file that nobody else may open), or it has several names. Who opens it in the next instant is not seen */
int sys_alone(const char *path);
#ifdef _WIN32
char *sys_link_of(const wchar_t *path);                                /* where it leads; free(), or NULL */
#endif
int sys_far(const char *path);                                        /* 1: only its name is here, and reading it would fetch it from a cloud (Windows); 0 */
int sys_is_link(const char *path);                                    /* 1: a link, or a junction on Windows; 0 */
/* the names in a folder, sorted, without . and ..; free every one and the list. -> number, or -1 */
int64_t sys_names(const char *dir, char ***out);

/* ---- settings.json (utils/settings), for the modules below it. Nothing is read here: utils/settings hands over how to ask, and until then there are only variables and defaults.
 * sys_env: a variable of the system, else what settings.json says instead of it; NULL: neither, or it is empty. The others: a setting by its name, `none` where the default counts */
void sys_settings_from(const char *(*ask)(int var, const char *name));
const char *sys_env(const char *name);
const char *sys_setting(const char *key);
int64_t sys_setting_num(const char *key, int64_t none);
int sys_setting_on(const char *key, int none);
int sys_privileged(void);                                             /* 1: this program runs with more rights than its user (setuid): the environment is not to be trusted */
uint64_t sys_mono_ms(void);

/* ---- a stream between two processes of one user on one machine: a socket in the file system, on Windows a named pipe (path: any name; it becomes \\.\pipe\vcol-<hash>) */
typedef struct SysChan SysChan;
enum { SYS_CLOSED = 0, SYS_FAILED = -1, SYS_AGAIN = -2 };
int sys_listen(const char *path, SysChan **out);                      /* the socket has mode 0600. One that a dead process left is replaced; EADDRINUSE: somebody listens */
int sys_accept(SysChan *l, uint32_t ms, SysChan **out);               /* 0, SYS_AGAIN: nobody came, SYS_FAILED. Other users are turned away */
int sys_connect(const char *path, SysChan **out);
/* read: at least one byte; SYS_CLOSED; SYS_AGAIN: nothing for a second. write: all of it, or SYS_FAILED. A side that is gone never raises SIGPIPE. For VrepIo */
int64_t sys_chan_read(void *chan, void *p, size_t n);
int64_t sys_chan_write(void *chan, const void *p, size_t n);
void sys_chan_close(void *chan);                                      /* that of sys_listen also takes its file away */

#ifdef __cplusplus
}
#endif
#endif
