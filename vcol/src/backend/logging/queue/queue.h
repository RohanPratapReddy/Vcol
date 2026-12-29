/* queue.h: the ring between the threads that log and the one that writes. Every slot has a number that says whose turn it is (Vyukov's bounded queue): a record is seen
 * only when it is there whole, and several threads may take records out. Nobody ever waits to put one in. */
#ifndef VCOL_LOG_QUEUE_H
#define VCOL_LOG_QUEUE_H
#include "../logging.h"
typedef struct { uint64_t turn; vcol_log_record r; } VlogSlot;
typedef struct {
    VlogSlot *slot;
    uint64_t mask;
    char pad0[64]; uint64_t in;                 /* the next place to fill */
    char pad1[64]; uint64_t out;                /* the next one to take */
    char pad2[64]; int asleep, called;          /* the writer waits on more; it was called for something else than a record */
    pthread_mutex_t lock; pthread_cond_t more;
} VlogQueue;
int vlog_queue_init(VlogQueue *q, uint32_t slots);                    /* -1: no memory */
void vlog_queue_free(VlogQueue *q);
int vlog_queue_put(VlogQueue *q, const vcol_log_record *r, int urgent);        /* 0: it is in. -1: full. The last eighth is for urgent ones */
int vlog_queue_take(VlogQueue *q, vcol_log_record *r);                /* 1, or 0: nothing is ready */
void vlog_queue_wake(VlogQueue *q, int always);                       /* always: also when no record came; it is not forgotten when the writer is not asleep yet */
void vlog_queue_sleep(VlogQueue *q, uint32_t ms);                     /* until something is there, or for ms */
uint64_t vlog_queue_depth(const VlogQueue *q);
/* the k-th newest record (0: the last one put in), also one that was taken out already, for a crash report: only loads. NULL: none, or it is being written */
const vcol_log_record *vlog_queue_recent(const VlogQueue *q, uint32_t k, uint64_t *turn);
int vlog_queue_still(const VlogQueue *q, const vcol_log_record *r, uint64_t turn);      /* 1: it was not changed since */
#endif
