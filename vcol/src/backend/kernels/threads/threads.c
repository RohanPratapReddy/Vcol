/* kernels/threads/threads.c: see threads.h. Part of vcol.c, which includes it. */
static V9_THREAD_LOCAL int threads_here;                             /* threads_let; 0: nothing was said */
static V9_THREAD_LOCAL uint32_t tl_limit;
static V9_THREAD_LOCAL uint64_t change_here;                         /* the change of a sealed file that this thread works for, 0: none (utils/os/vfile.c). Threads that help it have the same */
void v9_set_thread_limit(uint32_t n) { tl_limit = n; }
static inline int threads_let(int n) { const int was = threads_here; threads_here = n; return was; }
static inline int threads_for(int said) {
    if (said > 0) return said > THREADS_MOST ? THREADS_MOST : said;
    if (threads_here > 0) return threads_here;
    if (tl_limit) return tl_limit > THREADS_ALONE ? THREADS_ALONE : (int)tl_limit;
    const char *e = sys_env("VCOL_THREADS");
    if (e && *e) { const long n = strtol(e, NULL, 10); if (n >= 1) return n > THREADS_ALONE ? THREADS_ALONE : (int)n; }
    const int n = cpus_allowed();
    return n > THREADS_ALONE ? THREADS_ALONE : n;
}
