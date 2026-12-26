/* kernels/threads/concurrent/concurrent.h: work that goes on while its owner does something else. Part of vcol.c.
 *
 * One piece of work, done by a thread of the group. When no thread has begun it by the time its owner wants the result, the owner does it: it never waits for work that nobody does. */
#ifndef VCOL_KERNELS_CONCURRENT_H
#define VCOL_KERNELS_CONCURRENT_H
typedef struct Later Later;
/* f(ctx) some time from now; what it calls may use up to `threads` threads. ctx stays as it is until later_end */
static Later *later_begin(int threads, void (*f)(void *ctx), void *ctx);
/* waits until f is done, and frees l. 1: it is done. 0: this process is a child (fork) and the thread that had it stayed with the parent: ctx is lost, nobody writes to it */
static int later_end(Later *l);
#endif
