/* checks.h: for test builds: from here on the library allocates and closes files through leaks/ and locks/. vcol.c includes it behind hooks.h, so every module after it is
 * watched without a word in it; locks have names (VCOL_LOCK, VCOL_FLOCK) and handles have owners (VLOG_ENTER in hooks.h). Without the switches this file changes nothing.
 *
 * A name with ( behind it is replaced, so `free` given as a pointer stays the plain one. Memory that plain malloc gave may come to these names, and the reverse:
 * a test that frees what the library made should include this file as well (make watch does it with -include), or it looks like a leak until the address is used again. */
#ifndef VCOL_LOG_CHECKS_H
#define VCOL_LOG_CHECKS_H
#include "locks/lock.h"
#include "leaks/leak.h"
#include "race/race.h"
#if defined(VCOL_LOG_LOCKS) || defined(VCOL_LOG_LEAKS) || defined(VCOL_LOG_RACE)
/* one JSON object: leaks, locks, owner mistakes, as far as they are built in. When the process ends it goes to the file VCOL_CHECKS, else mistakes alone are told on stderr */
void vcol_checks_report(WJBuf *out);
#endif
#ifdef VCOL_LOG_LEAKS
#undef malloc
#undef calloc
#undef realloc
#undef strdup
#undef free
#define malloc(n) vcol_leak_malloc(n, __FILE__, __LINE__)
#define calloc(n, each) vcol_leak_calloc(n, each, __FILE__, __LINE__)
#define realloc(p, n) vcol_leak_realloc(p, n, __FILE__, __LINE__)
#define strdup(s) vcol_leak_strdup(s, __FILE__, __LINE__)
#define v9_strdup(s) vcol_leak_strdup(s, __FILE__, __LINE__)
#define free(p) vcol_leak_free(p)
#endif
#ifdef VCOL_LOG_LOCKS
#define v9_close_fd(fd) vcol_lock_close(fd)                            /* closing a file lets its lock go */
#endif
#endif
