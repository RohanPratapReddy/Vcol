/* kernels/threads/threads.h: how many threads a call may use, and who does the work. Part of vcol.c.
 *
 * There is one group of threads in a process, started by the first job that needs it; they sleep between jobs. Who has a job works on it too, so everything runs when no thread
 * can be started. A job inside a job goes to the same threads, and all of them together never use more than the outer job may. */
#ifndef VCOL_KERNELS_THREADS_H
#define VCOL_KERNELS_THREADS_H
#define THREADS_MOST 64                                              /* that a caller can ask for */
#define THREADS_ALONE 8                                              /* that Vcol takes when nobody says a number */
/* said: the number of the call itself, 0: none. Then: threads_let() of a call around this one, v9_set_thread_limit, VCOL_THREADS, the processors of this process */
static inline int threads_for(int said);
/* what calls inside this one may use, for this thread and those that work for it. Returns what it was, for the end of the call */
static inline int threads_let(int n);
#endif
