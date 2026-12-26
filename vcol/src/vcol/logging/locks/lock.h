/* lock.h: for test builds (VCOL_LOG_LOCKS): who waits for which lock, for how long, and in which order locks are taken. "A then B" in one place and "B then A" in another
 * can hang one day: it is reported with both places, though nothing hung. In every other build the names below are the plain calls.
 * name: a literal that stands for all locks of a kind ("wal", "registry"). */
#ifndef VCOL_LOG_LOCK_H
#define VCOL_LOG_LOCK_H
#include "../logging.h"
#ifdef VCOL_LOG_LOCKS
int vcol_lock_mutex(pthread_mutex_t *m, const char *name, const char *file, uint32_t line);
int vcol_unlock_mutex(pthread_mutex_t *m);
int vcol_lock_wait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until, const char *file, uint32_t line);      /* until NULL: for ever */
int vcol_lock_file(int fd, int nonblock, const char *name, const char *file, uint32_t line);
int vcol_lock_file_shared(int fd, const char *name, const char *file, uint32_t line);
int vcol_lock_file_shared_nb(int fd, const char *name, const char *file, uint32_t line);
int vcol_unlock_file(int fd);
int vcol_lock_close(int fd);                                            /* v9_close_fd, which lets the lock go as well */
void vcol_locks_report(WJBuf *out);                                    /* JSON: every name with its numbers, and the pairs taken in both orders */
uint64_t vcol_locks_mistakes(void);                                    /* how many such pairs */
#define VCOL_LOCK(m, name) vcol_lock_mutex(m, name, __FILE__, __LINE__)
#define VCOL_UNLOCK(m) vcol_unlock_mutex(m)
#define VCOL_COND_WAIT(c, m) vcol_lock_wait(c, m, NULL, __FILE__, __LINE__)
#define VCOL_COND_TIMEDWAIT(c, m, t) vcol_lock_wait(c, m, t, __FILE__, __LINE__)
#define VCOL_FLOCK(fd, nonblock, name) vcol_lock_file(fd, nonblock, name, __FILE__, __LINE__)
#define VCOL_FLOCK_SH(fd, name) vcol_lock_file_shared(fd, name, __FILE__, __LINE__)
#define VCOL_FLOCK_SH_NB(fd, name) vcol_lock_file_shared_nb(fd, name, __FILE__, __LINE__)
#define VCOL_FUNLOCK(fd) vcol_unlock_file(fd)
#else
#define VCOL_LOCK(m, name) pthread_mutex_lock(m)
#define VCOL_UNLOCK(m) pthread_mutex_unlock(m)
#define VCOL_COND_WAIT(c, m) pthread_cond_wait(c, m)
#define VCOL_COND_TIMEDWAIT(c, m, t) pthread_cond_timedwait(c, m, t)
#define VCOL_FLOCK(fd, nonblock, name) v9_flock_ex(fd, nonblock)
#define VCOL_FLOCK_SH(fd, name) v9_flock_sh(fd)
#define VCOL_FLOCK_SH_NB(fd, name) v9_flock_sh_nb(fd)
#define VCOL_FUNLOCK(fd) v9_funlock(fd)
#endif
#endif
