/* race.c */
#include "race.h"
#include "../data/data.h"
#ifdef VCOL_LOG_RACE
static uint64_t vlog_owner_bad;
static struct { const char *what; vcol_owner_at first, second; } vlog_owner_last[16];      /* the log may be off in a test */
static pthread_mutex_t vlog_owner_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *vlog_short_path(const char *f) { const char *b = f; for (const char *p = f; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; return b; }      /* no \ in JSON */
uint64_t vcol_owner_mistakes(void) { return __atomic_load_n(&vlog_owner_bad, __ATOMIC_RELAXED); }

int vcol_owner_enter(vcol_owner *o, const char *what, const vcol_owner_at *at) {
    uint64_t me = (uint64_t)vlog_tid() + 1, was = 0;
    /* relaxed on purpose: an acquire here would hide from the thread sanitizer the race that the caller made */
    if (__atomic_compare_exchange_n(&o->who, &was, me, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        o->depth = 1;                                                  /* only the owner touches it */
        __atomic_store_n(&o->at, at, __ATOMIC_RELAXED);
        return 1;
    }
    if (was == me) { o->depth++; return 1; }                           /* a function of the library that calls another one */
    const vcol_owner_at *other = __atomic_load_n(&o->at, __ATOMIC_RELAXED);
    pthread_mutex_lock(&vlog_owner_lock);
    uint64_t k = __atomic_fetch_add(&vlog_owner_bad, 1, __ATOMIC_RELAXED) % 16;
    vlog_owner_last[k].what = what; vlog_owner_last[k].first = other ? *other : (vcol_owner_at){"?", 0}; vlog_owner_last[k].second = *at;
    pthread_mutex_unlock(&vlog_owner_lock);
    VCOL_LOG_ERROR(VCOL_SUB_LOG, "two threads are in one %s: thread %llu at %s:%u, and this one at %s:%u", what, (unsigned long long)(was - 1), other ? other->file : "?", other ? (unsigned)other->line : 0u,
        at->file, (unsigned)at->line);
    return 0;
}
void vcol_owner_leave(vcol_owner *o) {
    uint64_t me = (uint64_t)vlog_tid() + 1;
    if (__atomic_load_n(&o->who, __ATOMIC_RELAXED) != me) return;      /* the thread that was reported */
    if (--o->depth) return;
    __atomic_store_n(&o->at, NULL, __ATOMIC_RELAXED);
    __atomic_store_n(&o->who, 0, __ATOMIC_RELAXED);
}
void vcol_owners_report(WJBuf *o) {
    char t[400];
    pthread_mutex_lock(&vlog_owner_lock);
    uint64_t n = vcol_owner_mistakes();
    int w = snprintf(t, sizeof t, "{\"mistakes\":%llu,\"last\":[", (unsigned long long)n);
    wjb_put(o, t, (uint64_t)w);
    for (uint64_t k = 0; k < n && k < 16; k++) {
        w = snprintf(t, sizeof t, "%s[\"%s\",\"%.100s:%u\",\"%.100s:%u\"]", k ? "," : "", vlog_owner_last[k].what, vlog_short_path(vlog_owner_last[k].first.file), (unsigned)vlog_owner_last[k].first.line,
            vlog_short_path(vlog_owner_last[k].second.file), (unsigned)vlog_owner_last[k].second.line);
        wjb_put(o, t, (uint64_t)w);
    }
    pthread_mutex_unlock(&vlog_owner_lock);
    wjb_put(o, "]}", 2);
}
#endif
