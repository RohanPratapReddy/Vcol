/* kernels/threads/concurrent/concurrent.c: see concurrent.h. Part of vcol.c, which includes it. */

struct Later { Job j; void (*f)(void *); void *ctx; int pid; };
static void later_do(uint64_t k, void *p) { (void)k; Later *l = (Later *)p; l->f(l->ctx); }
static Later *later_begin(int threads, void (*f)(void *ctx), void *ctx) {
    Later *l = (Later *)calloc(1, sizeof *l);
    if (!l) { fputs("vcol: out of memory\n", stderr); abort(); }
    if (threads < 1) threads = 1;
    if (threads > THREADS_MOST) threads = THREADS_MOST;
    l->f = f; l->ctx = ctx; l->pid = v9_getpid();
    /* the owner goes on: he is one of the threads until he waits. let: what is inside may count on all of them, and gets those that are there */
    l->j = (Job){.f = later_do, .ctx = l, .n = 1, .most = threads > 1 ? threads - 1 : 1, .room = threads > 1 ? threads - 1 : 1, .let = threads};
    l->j.outer = &l->j;
    pthread_cond_init(&l->j.left, NULL);
    pthread_mutex_lock(&pool.lock);
    pool_grow(threads);
    Job **p = &pool.jobs;                                            /* behind all others: who waits for his job comes first */
    while (*p) p = &(*p)->link;
    *p = &l->j;
    pthread_cond_signal(&pool.work);
    pthread_mutex_unlock(&pool.lock);
    return l;
}
static int later_end(Later *l) {
    if (l->pid != v9_getpid()) return 0;                             /* what it has is left alone */
    Job *const j = &l->j;
    pthread_mutex_lock(&pool.lock);
    const int mine = v9_atomic_fetch_add_u64(&j->next, 1) == 0;      /* nobody has it yet */
    if (mine) j->most = j->room = j->let > 1 ? j->let - 1 : 0;       /* helpers beside this thread */
    else { j->most = j->room = j->let; if (pool.jobs) pthread_cond_signal(&pool.work); }      /* this thread sleeps: one more for the others */
    if (mine) {
        pthread_mutex_unlock(&pool.lock);
        Job *const around = job_around;
        const int was = threads_let(j->let);
        job_around = j;
        l->f(l->ctx);
        job_around = around;
        (void)threads_let(was);
        pthread_mutex_lock(&pool.lock);
    }
    while (j->in) pthread_cond_wait(&j->left, &pool.lock);
    for (Job **p = &pool.jobs; *p; p = &(*p)->link) if (*p == j) { *p = j->link; break; }
    pthread_mutex_unlock(&pool.lock);
    pthread_cond_destroy(&j->left);
    free(l);
    return 1;
}
