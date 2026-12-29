/* checks.c: what the test builds found, at the end of the process (see checks.h). logging.c includes it, before checks.h changes any name */
#include "locks/lock.h"
#include "leaks/leak.h"
#include "race/race.h"
#include "data/data.h"
#if defined(VCOL_LOG_LOCKS) || defined(VCOL_LOG_LEAKS) || defined(VCOL_LOG_RACE)
void vcol_checks_report(WJBuf *o) {
    const char *next = "{";
#ifdef VCOL_LOG_LEAKS
    char t[64];
    int n = snprintf(t, sizeof t, "{\"bytes\":%llu,\"leaks\":", (unsigned long long)vcol_leaks_bytes());
    wjb_put(o, t, (uint64_t)n);                                        /* the report may hold a little of its own */
    if (vcol_leaks_report(o)) wjb_put(o, "null", 4);
    next = ",";
#endif
#ifdef VCOL_LOG_LOCKS
    wjb_put(o, next, 1); wjb_put(o, "\"order\":", 8); vcol_locks_report(o);
    next = ",";
#endif
#ifdef VCOL_LOG_RACE
    wjb_put(o, next, 1); wjb_put(o, "\"owners\":", 9); vcol_owners_report(o);
#endif
    (void)next;
    wjb_put(o, "}\n", 2);
}
__attribute__((destructor)) static void vlog_checks_end(void) {
    WJBuf b = {NULL, 0, 0};
    const char *to = vlog_env("VCOL_CHECKS");
    FILE *f = to ? v9_fopen(to, "wb") : NULL;
    if (f) { vcol_checks_report(&b); fwrite(b.p, 1, (size_t)b.n, f); fclose(f); }
#ifdef VCOL_LOG_LOCKS
    if (vcol_locks_mistakes()) fprintf(stderr, "vcol: %llu pairs of locks were taken in both orders\n", (unsigned long long)vcol_locks_mistakes());
#endif
#ifdef VCOL_LOG_RACE
    if (vcol_owner_mistakes()) fprintf(stderr, "vcol: %llu times two threads were in one handle\n", (unsigned long long)vcol_owner_mistakes());
#endif
    VCOL_FREE(b.p);
}
#endif
