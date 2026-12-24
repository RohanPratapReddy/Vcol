/* queue.c */
#include "queue.h"

/* slot k starts with turn k. in = p may fill it when turn == p, and leaves p + 1; out = p may take it when turn == p + 1, and leaves p + size */
int vlog_queue_init(VlogQueue *q, uint32_t slots) {
    uint64_t n = 16;
    while (n < slots && n < 1u << 20) n *= 2;
    memset(q, 0, sizeof *q);
    if (!(q->slot = (VlogSlot *)calloc(n, sizeof *q->slot))) return -1;
    for (uint64_t k = 0; k < n; k++) q->slot[k].turn = k;
    q->mask = n - 1;
    pthread_mutex_init(&q->lock, NULL); pthread_cond_init(&q->more, NULL);
    return 0;
}
void vlog_queue_free(VlogQueue *q) {
    if (!q->slot) return;
    pthread_cond_destroy(&q->more); pthread_mutex_destroy(&q->lock);
    free(q->slot); q->slot = NULL;
}
static void vlog_copy(vcol_log_record *to, const vcol_log_record *r) { memcpy(to, r, offsetof(vcol_log_record, text) + r->msg_len + r->fields_len); }
uint64_t vlog_queue_depth(const VlogQueue *q) {
    uint64_t out = __atomic_load_n(&q->out, __ATOMIC_ACQUIRE), in = __atomic_load_n(&q->in, __ATOMIC_ACQUIRE);
    return in - out;                                                   /* out first: never negative */
}
int vlog_queue_put(VlogQueue *q, const vcol_log_record *r, int urgent) {
    uint64_t size = q->mask + 1, p = __atomic_load_n(&q->in, __ATOMIC_RELAXED);
    if (!urgent && vlog_queue_depth(q) >= size - size / 8) return -1;
    for (;;) {
        VlogSlot *s = &q->slot[p & q->mask];
        int64_t d = (int64_t)(__atomic_load_n(&s->turn, __ATOMIC_ACQUIRE) - p);
        if (d < 0) return -1;
        if (!d) {
            if (__atomic_compare_exchange_n(&q->in, &p, p + 1, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                vlog_copy(&s->r, r);
                __atomic_store_n(&s->turn, p + 1, __ATOMIC_RELEASE);
                return 0;
            }
        } else p = __atomic_load_n(&q->in, __ATOMIC_RELAXED);
    }
}
int vlog_queue_take(VlogQueue *q, vcol_log_record *r) {
    uint64_t p = __atomic_load_n(&q->out, __ATOMIC_RELAXED);
    for (;;) {
        VlogSlot *s = &q->slot[p & q->mask];
        int64_t d = (int64_t)(__atomic_load_n(&s->turn, __ATOMIC_ACQUIRE) - (p + 1));
        if (d < 0) return 0;
        if (!d) {
            if (__atomic_compare_exchange_n(&q->out, &p, p + 1, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                vlog_copy(r, &s->r);
                __atomic_store_n(&s->turn, p + q->mask + 1, __ATOMIC_RELEASE);
                return 1;
            }
        } else p = __atomic_load_n(&q->out, __ATOMIC_RELAXED);
    }
}
/* the writer says that it sleeps and looks once more; a thread puts its record in and looks whether the writer sleeps. With a full fence on both sides one of them sees the other */
void vlog_queue_wake(VlogQueue *q, int always) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!always && !__atomic_load_n(&q->asleep, __ATOMIC_RELAXED)) return;
    pthread_mutex_lock(&q->lock);
    if (always) q->called = 1;
    pthread_cond_signal(&q->more);
    pthread_mutex_unlock(&q->lock);
}
void vlog_queue_sleep(VlogQueue *q, uint32_t ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    pthread_mutex_lock(&q->lock);
    __atomic_store_n(&q->asleep, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!vlog_queue_depth(q) && !q->called) pthread_cond_timedwait(&q->more, &q->lock, &t);
    q->called = 0;
    __atomic_store_n(&q->asleep, 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&q->lock);
}
const vcol_log_record *vlog_queue_recent(const VlogQueue *q, uint32_t k, uint64_t *turn) {
    uint64_t in = __atomic_load_n(&q->in, __ATOMIC_ACQUIRE);
    if (!q->slot || k >= in || k > q->mask) return NULL;
    uint64_t p = in - 1 - k;
    const VlogSlot *s = &q->slot[p & q->mask];
    *turn = __atomic_load_n(&s->turn, __ATOMIC_ACQUIRE);
    return *turn == p + 1 || *turn == p + q->mask + 1 ? &s->r : NULL;
}
int vlog_queue_still(const VlogQueue *q, const vcol_log_record *r, uint64_t turn) {
    const VlogSlot *s = (const VlogSlot *)(const void *)((const char *)r - offsetof(VlogSlot, r));
    uint64_t in = __atomic_load_n(&q->in, __ATOMIC_ACQUIRE), now = __atomic_load_n(&s->turn, __ATOMIC_ACQUIRE);
    uint64_t at = (uint64_t)(s - q->slot);
    int full = ((turn - 1) & q->mask) == at;                           /* turn is p + 1: filled; else p + size: taken out before */
    uint64_t again = full ? turn + q->mask : turn;                     /* p + size: the next record that goes into this slot */
    return (now == turn || now == again) && in <= again;               /* taken out meanwhile: the text is still the same */
}
