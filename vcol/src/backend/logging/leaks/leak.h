/* leak.h: for test builds (VCOL_LOG_LEAKS): what was allocated through these names and not freed, added up for each place in the code. It shows memory that grows during a
 * long run. Whether something leaks is decided by the address sanitizer and valgrind. In every other build the names are the plain calls. */
#ifndef VCOL_LOG_LEAK_H
#define VCOL_LOG_LEAK_H
#include "../logging.h"
#ifdef VCOL_LOG_LEAKS
void *vcol_leak_malloc(size_t n, const char *file, uint32_t line);
void *vcol_leak_calloc(size_t n, size_t each, const char *file, uint32_t line);
void *vcol_leak_realloc(void *p, size_t n, const char *file, uint32_t line);
char *vcol_leak_strdup(const char *s, const char *file, uint32_t line);
void vcol_leak_free(void *p);                                          /* also for memory that came from elsewhere */
int vcol_leaks_report(WJBuf *out);                                     /* JSON [{"at","count","bytes"}], most bytes first */
uint64_t vcol_leaks_bytes(void);                                       /* all that is allocated now */
#define VCOL_MALLOC(n) vcol_leak_malloc(n, __FILE__, __LINE__)
#define VCOL_CALLOC(n, each) vcol_leak_calloc(n, each, __FILE__, __LINE__)
#define VCOL_REALLOC(p, n) vcol_leak_realloc(p, n, __FILE__, __LINE__)
#define VCOL_STRDUP(s) vcol_leak_strdup(s, __FILE__, __LINE__)
#define VCOL_FREE(p) vcol_leak_free(p)
#else
#define VCOL_MALLOC(n) malloc(n)
#define VCOL_CALLOC(n, each) calloc(n, each)
#define VCOL_REALLOC(p, n) realloc(p, n)
#define VCOL_STRDUP(s) v9_strdup(s)
#define VCOL_FREE(p) free(p)
#endif
#endif
