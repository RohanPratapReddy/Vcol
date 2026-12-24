/* lock.c */
#include "lock.h"
#include "../data/data.h"
#ifdef VCOL_LOG_LOCKS
#define VLOG_KINDS 64
#define VLOG_HELD 32
typedef struct { const char *file; uint32_t line; } VlogAt;
typedef struct { const char *name; uint64_t taken, waited, wait_ns, wait_most, hold_most; VlogAt longest; } VlogKind;
static VlogKind vlog_kind[VLOG_KINDS];
static uint32_t vlog_kinds;
static struct { int seen, told; VlogAt first, second; } vlog_order[VLOG_KINDS][VLOG_KINDS];      /* [a][b]: b was taken while a was held */
static pthread_mutex_t vlog_kind_lock = PTHREAD_MUTEX_INITIALIZER;     /* guards all three; nothing else is taken while it is held */
typedef struct { const void *what; int fd; uint32_t kind, turn; uint64_t since; VlogAt at; } VlogHeld;
static _Thread_local struct { VlogHeld h[VLOG_HELD]; uint32_t n; } vlog_held;
/* a file lock may be let go by another thread than the one that took it. Every unlock and close of a descriptor turns its number on; what a thread holds with an older one is gone */
static uint32_t vlog_fd_turn[4096];
static uint32_t *vlog_turn_of(int fd) { return &vlog_fd_turn[(uint32_t)fd % 4096u]; }
static void vlog_held_clean(void) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < vlog_held.n; k++) if (vlog_held.h[k].fd < 0 || vlog_held.h[k].turn == __atomic_load_n(vlog_turn_of(vlog_held.h[k].fd), __ATOMIC_ACQUIRE)) vlog_held.h[n++] = vlog_held.h[k];
    vlog_held.n = n;
}

static uint32_t vlog_kind_of(const char *name) {                       /* under the lock. VLOG_KINDS: the table is full */
    for (uint32_t k = 0; k < vlog_kinds; k++) if (!strcmp(vlog_kind[k].name, name)) return k;
    if (vlog_kinds == VLOG_KINDS) return VLOG_KINDS;
    vlog_kind[vlog_kinds].name = name;
    return vlog_kinds++;
}
static const char *vlog_short(const char *f) { const char *b = f ? f : ""; for (const char *p = b; *p; p++) if (*p == '/' || *p == '\\') b = p + 1; return b; }

/* before waiting: an order that can hang is told even when it hangs right now */
static void vlog_lock_before(const char *name, VlogAt at) {
    struct { const char *a, *b; VlogAt a1, b1, a2, b2; } bad[4];
    uint32_t nbad = 0;
    vlog_held_clean();
    if (!vlog_held.n) return;
    pthread_mutex_lock(&vlog_kind_lock);
    uint32_t b = vlog_kind_of(name);
    for (uint32_t k = 0; b < VLOG_KINDS && k < vlog_held.n; k++) {
        uint32_t a = vlog_held.h[k].kind;
        if (a >= VLOG_KINDS || a == b) continue;                       /* two of one kind have no order that could be told by name */
        if (!vlog_order[a][b].seen) { vlog_order[a][b].seen = 1; vlog_order[a][b].first = vlog_held.h[k].at; vlog_order[a][b].second = at; }
        if (vlog_order[b][a].seen && !vlog_order[a][b].told && nbad < 4) {
            vlog_order[a][b].told = vlog_order[b][a].told = 1;
            bad[nbad].a = vlog_kind[a].name; bad[nbad].b = vlog_kind[b].name;
            bad[nbad].a1 = vlog_held.h[k].at; bad[nbad].b1 = at;
            bad[nbad].b2 = vlog_order[b][a].first; bad[nbad].a2 = vlog_order[b][a].second;
            nbad++;
        }
    }
    pthread_mutex_unlock(&vlog_kind_lock);
    for (uint32_t k = 0; k < nbad; k++)
        VCOL_LOG_ERROR(VCOL_SUB_LOG, "locks in both orders: %s (%s:%u) then %s (%s:%u); elsewhere %s (%s:%u) then %s (%s:%u)", bad[k].a, vlog_short(bad[k].a1.file), (unsigned)bad[k].a1.line,
            bad[k].b, vlog_short(bad[k].b1.file), (unsigned)bad[k].b1.line, bad[k].b, vlog_short(bad[k].b2.file), (unsigned)bad[k].b2.line, bad[k].a, vlog_short(bad[k].a2.file), (unsigned)bad[k].a2.line);
}
static void vlog_lock_after(const void *what, int fd, const char *name, VlogAt at, uint64_t waited) {
    pthread_mutex_lock(&vlog_kind_lock);
    uint32_t k = vlog_kind_of(name);
    if (k < VLOG_KINDS) {
        VlogKind *x = &vlog_kind[k];
        x->taken++;
        if (waited) { x->waited++; x->wait_ns += waited; if (waited > x->wait_most) { x->wait_most = waited; x->longest = at; } }
    }
    pthread_mutex_unlock(&vlog_kind_lock);
    vlog_held_clean();
    if (vlog_held.n < VLOG_HELD) vlog_held.h[vlog_held.n++] = (VlogHeld){what, fd, k, fd < 0 ? 0 : __atomic_load_n(vlog_turn_of(fd), __ATOMIC_ACQUIRE), vlog_mono_ns(), at};
}
static void vlog_lock_gone(const void *what, int fd) {
    for (uint32_t k = vlog_held.n; k-- > 0;) {
        VlogHeld *h = &vlog_held.h[k];
        if (h->what != what || h->fd != fd) continue;
        uint64_t ns = vlog_mono_ns() - h->since;
        if (h->kind < VLOG_KINDS) {
            pthread_mutex_lock(&vlog_kind_lock);
            if (ns > vlog_kind[h->kind].hold_most) vlog_kind[h->kind].hold_most = ns;
            pthread_mutex_unlock(&vlog_kind_lock);
        }
        memmove(h, h + 1, (vlog_held.n - k - 1) * sizeof *h);
        vlog_held.n--;
        return;
    }
}
int vcol_lock_mutex(pthread_mutex_t *m, const char *name, const char *file, uint32_t line) {
    VlogAt at = {file, line};
    vlog_lock_before(name, at);
    uint64_t t = vlog_mono_ns();
    int rc = pthread_mutex_lock(m);
    uint64_t w = vlog_mono_ns() - t;
    if (!rc) vlog_lock_after(m, -1, name, at, w > 1000 ? w : 0);       /* below a microsecond nobody had it */
    return rc;
}
int vcol_unlock_mutex(pthread_mutex_t *m) { vlog_lock_gone(m, -1); return pthread_mutex_unlock(m); }
int vcol_lock_wait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until, const char *file, uint32_t line) {
    const char *name = NULL;
    pthread_mutex_lock(&vlog_kind_lock);
    for (uint32_t k = vlog_held.n; k-- > 0 && !name;) if (vlog_held.h[k].what == (const void *)m && vlog_held.h[k].kind < VLOG_KINDS) name = vlog_kind[vlog_held.h[k].kind].name;
    pthread_mutex_unlock(&vlog_kind_lock);
    vlog_lock_gone(m, -1);                                             /* the wait gives the mutex back */
    int rc = until ? pthread_cond_timedwait(c, m, until) : pthread_cond_wait(c, m);
    if (name) vlog_lock_after(m, -1, name, (VlogAt){file, line}, 0);
    return rc;
}
int vcol_lock_file(int fd, int nonblock, const char *name, const char *file, uint32_t line) {
    VlogAt at = {file, line};
    if (!nonblock) vlog_lock_before(name, at);                         /* one that does not wait cannot hang */
    uint64_t t = vlog_mono_ns();
    int rc = v9_flock_ex(fd, nonblock), e = errno;
    uint64_t w = vlog_mono_ns() - t;
    if (!rc) vlog_lock_after(NULL, fd, name, at, w > 100000 ? w : 0);
    errno = e;
    return rc;
}
int vcol_lock_file_shared(int fd, const char *name, const char *file, uint32_t line) {
    VlogAt at = {file, line};
    vlog_lock_before(name, at);
    uint64_t t = vlog_mono_ns();
    int rc = v9_flock_sh(fd), e = errno;
    uint64_t w = vlog_mono_ns() - t;
    if (!rc) vlog_lock_after(NULL, fd, name, at, w > 100000 ? w : 0);
    errno = e;
    return rc;
}
int vcol_lock_file_shared_nb(int fd, const char *name, const char *file, uint32_t line) {
    int rc = v9_flock_sh_nb(fd), e = errno;
    if (!rc) vlog_lock_after(NULL, fd, name, (VlogAt){file, line}, 0);
    errno = e;
    return rc;
}
/* the number is turned on before the descriptor can be given to somebody else */
static void vlog_file_gone(int fd) { if (fd < 0) return; vlog_lock_gone(NULL, fd); __atomic_fetch_add(vlog_turn_of(fd), 1, __ATOMIC_ACQ_REL); }
int vcol_unlock_file(int fd) { vlog_file_gone(fd); return v9_funlock(fd); }
int vcol_lock_close(int fd) { vlog_file_gone(fd); return v9_close_fd(fd); }
uint64_t vcol_locks_mistakes(void) {
    uint64_t n = 0;
    pthread_mutex_lock(&vlog_kind_lock);
    for (uint32_t a = 0; a < vlog_kinds; a++) for (uint32_t b = a + 1; b < vlog_kinds; b++) n += vlog_order[a][b].seen && vlog_order[b][a].seen;
    pthread_mutex_unlock(&vlog_kind_lock);
    return n;
}

void vcol_locks_report(WJBuf *o) {
    char t[512];
    int n, first = 1;
    wjb_put(o, "{\"locks\":[", 10);
    pthread_mutex_lock(&vlog_kind_lock);
    for (uint32_t k = 0; k < vlog_kinds; k++) {
        const VlogKind *x = &vlog_kind[k];
        n = snprintf(t, sizeof t, "%s{\"name\":\"%.60s\",\"taken\":%llu,\"waited\":%llu,\"wait_ns\":%llu,\"longest_wait_ns\":%llu,\"longest_hold_ns\":%llu,\"longest_at\":\"%.60s:%u\"}", k ? "," : "", x->name,
            (unsigned long long)x->taken, (unsigned long long)x->waited, (unsigned long long)x->wait_ns, (unsigned long long)x->wait_most, (unsigned long long)x->hold_most, vlog_short(x->longest.file),
            (unsigned)x->longest.line);
        wjb_put(o, t, (uint64_t)n);
    }
    wjb_put(o, "],\"both_orders\":[", 17);
    for (uint32_t a = 0; a < vlog_kinds; a++) for (uint32_t b = a + 1; b < vlog_kinds; b++) if (vlog_order[a][b].seen && vlog_order[b][a].seen) {
        n = snprintf(t, sizeof t, "%s[\"%.60s\",\"%.60s\",\"%.60s:%u\",\"%.60s:%u\"]", first ? "" : ",", vlog_kind[a].name, vlog_kind[b].name, vlog_short(vlog_order[a][b].second.file),
            (unsigned)vlog_order[a][b].second.line, vlog_short(vlog_order[b][a].second.file), (unsigned)vlog_order[b][a].second.line);
        wjb_put(o, t, (uint64_t)n); first = 0;
    }
    pthread_mutex_unlock(&vlog_kind_lock);
    wjb_put(o, "]}", 2);
}
#undef VLOG_KINDS
#undef VLOG_HELD
#endif
