/* part of vcol.c, included after db/db.c
 *
 * Old values of a database. UPDATE and DELETE append a small piece that hides the old values and leave the table as it is: nothing names them any more, but they are still in the
 * file. Here they go, with one rewrite for all of them: when a file was left alone for a while (one thread for all files of the program), and when a handle that wrote is closed.
 * VdbOpt.purge_now: they go with every change, as with W5_PURGE_NOW. Values that a version keeps stay */

/* 1: changes without a version wait in this table. The caller has the lock */
static int td_waits(const char *a) {
    char e[200];
    W5Many *s = w5set_open_ex(a, 2, 0, e, sizeof e);
    int yes = 0;
    for (uint32_t k = 0; s && s->ov && k < s->ov->nlog && !yes; k++) { const OvLog *g = &s->ov->log[k]; yes = !g->ver && !g->hist && g->xr != OV_BASE && (g->kind == OV_UPDATE || g->kind == OV_DELETE || g->kind == OV_DROP); }
    w5set_close(s);
    return yes;
}
/* 1: some table has pieces that wait, with or without a version. Reads only the lists */
static int td_any(VReg *r) {
    char e[200];
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if (vr_db_in(r, b, e, sizeof e)) return 0;
        for (uint32_t q = 0; q < b->nt; q++) {
            if (!b->t[q].nseg || vr_segs(r, &b->t[q], e, sizeof e)) continue;
            for (uint32_t z = 0; z < b->t[q].nseg; z++) if (b->t[q].seg[z].flags == 1) return 1;
        }
    }
    return 0;
}
/* inside a change of the file: every table with old values is written again without them */
static int td_fold(char *err, size_t errlen) {
    VTx *x = vt_tx;
    int rc = VU_OK, first = 1;
    for (uint32_t k = 0; k < x->r->ndb && !rc; k++) {
        if ((rc = vr_db_in(x->r, &x->r->db[k], err, errlen))) break;
        for (uint32_t q = 0; q < x->r->db[k].nt && !rc; q++) {
            VrDb *b = &x->r->db[k]; VrTab *t = &b->t[q];
            int some = 0;
            if (!t->nseg) continue;
            if ((rc = vr_segs(x->r, t, err, errlen))) break;
            for (uint32_t z = 0; z < t->nseg && !some; z++) some = t->seg[z].flags == 1;
            if (!some || (rc = vr_head(x->r, t, err, errlen))) continue;
            char *a = vdb_address(x->file, b->name, t->name);
            if (td_waits(a)) {
                W5Write w; w5_write_defaults(&w);
                if (first) { rc = vt_to_file(x, err, errlen); first = 0; }
                if (!rc && w5_compact(a, &w, err, errlen)) rc = vu_classify(0, err);
            }
            free(a);
        }
    }
    return rc;
}

/* ---- the thread. All of it is under td_mu, which is never held while a file is touched */
typedef struct TdFile { char *file; uint32_t refs, tries; int waits, running, wanted, no_companion, leased; double due; struct TdFile *next; } TdFile;
static TdFile *td_all;
static pthread_mutex_t td_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t td_cv = PTHREAD_COND_INITIALIZER;
static pthread_t td_id;
static int td_state;                                                 /* 0: no thread, 1: it runs, 2: it was told to end and somebody waits for that */
#define TD_SET(v) __atomic_store_n(&td_state, v, __ATOMIC_RELAXED)   /* td_want looks at it without the lock */

static void td_until(double at) {                                    /* waits for a sign, or until then */
    double left = at - mono_now();
    if (left <= 0) return;
    if (left > 3600) left = 3600;
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    long long ns = t.tv_nsec + (long long)(left * 1e9);
    t.tv_sec += (time_t)(ns / 1000000000); t.tv_nsec = (long)(ns % 1000000000);
    VCOL_COND_TIMEDWAIT(&td_cv, &td_mu, &t);
}
static int td_run(const char *file, int no_companion, int leased) {  /* -> 0: nothing waits any more */
    char e[300]; W5Lock l; V9Stat st;
    if (v9_stat(file, &st) || vrep_may_write(file, NULL, 0)) return 0;      /* it was removed: no lock file for it */
    vt_code = 0; vt_wait_ms = 1; vt_no_companion = no_companion; vt_leased = leased;
    int rc = vt_enter(file, &l, e, sizeof e);
    if (!rc) rc = vt_leave(&l, td_fold(e, sizeof e), e, sizeof e);
    vt_wait_ms = 0; vt_no_companion = 0; vt_leased = 0; vt_code = 0;
    return rc;
}
static void *td_work(void *none) {
    (void)none;
    VCOL_LOCK(&td_mu, "old values");
    while (td_state == 1) {
        TdFile *f = NULL;
        for (TdFile *g = td_all; g; g = g->next) if (g->waits && (!f || g->due < f->due)) f = g;
        double now = mono_now();
        if (!f || f->due > now) { td_until(f ? f->due : now + 3600); continue; }
        if (f->wanted) { f->due = now + 0.1; continue; }             /* somebody is about to write */
        f->running = 1; f->waits = 0;                                /* f stays while it is running: td_drop waits */
        int no_companion = f->no_companion, leased = f->leased;      /* others may set them as soon as the lock is gone; the name never changes */
        VCOL_UNLOCK(&td_mu);
        int rc = td_run(f->file, no_companion, leased);
        VCOL_LOCK(&td_mu, "old values");
        f->running = 0;
        if (!rc) f->tries = 0;
        else if (++f->tries < 12) { f->waits = 1; f->due = mono_now() + 0.25 * (double)(1u << (f->tries < 8 ? f->tries : 8)); }      /* others write: later. After that closing has to do it */
        pthread_cond_broadcast(&td_cv);
    }
    VCOL_UNLOCK(&td_mu);
    return NULL;
}
static void td_end(void) {                                           /* under td_mu: ends the thread and waits for it */
    if (td_state != 1) return;
    TD_SET(2);
    pthread_cond_broadcast(&td_cv);
    VCOL_UNLOCK(&td_mu);
    pthread_join(td_id, NULL);
    VCOL_LOCK(&td_mu, "old values");
    TD_SET(0);
    pthread_cond_broadcast(&td_cv);
}
static void td_let(TdFile *f) {                                      /* one user less */
    if (--f->refs) return;
    TdFile **p = &td_all;
    while (*p != f) p = &(*p)->next;
    *p = f->next;
    free(f->file); free(f);
    if (!td_all) td_end();
}
static int td_start(void) {                                          /* signals are for the threads of the program, not for this one */
#ifndef _WIN32
    sigset_t all, was;
    sigfillset(&all);
    int set = !pthread_sigmask(SIG_SETMASK, &all, &was), rc = pthread_create(&td_id, NULL, td_work, NULL);
    if (set) pthread_sigmask(SIG_SETMASK, &was, NULL);
    return rc;
#else
    return pthread_create(&td_id, NULL, td_work, NULL);
#endif
}
#ifndef _WIN32
static void td_forked(void) { pthread_mutex_init(&td_mu, NULL); pthread_cond_init(&td_cv, NULL); td_all = NULL; TD_SET(0); }      /* the thread is not in the child, and the handles are not its own */
static void td_exit(void) { VCOL_LOCK(&td_mu, "old values"); td_end(); VCOL_UNLOCK(&td_mu); }      /* the program ends without closing: not in the middle of a rewrite */
static void td_watch(void) { pthread_atfork(NULL, NULL, td_forked); atexit(td_exit); }
#endif
/* a change by this handle is done. old: it left old values */
static void td_note(Vdb *d, int old, uint64_t size) {
    d->wrote = 1;
    if (d->o.idle_ms == UINT32_MAX || (!old && !d->idle)) return;
#ifndef _WIN32
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, td_watch);
#endif
    /* the larger the file, the longer a rewrite may take, and the longer nobody must have written: 1 ms for 4 KiB */
    double wait = d->o.idle_ms ? d->o.idle_ms / 1000.0 : 2 + (double)(size >> 12) / 1000;
    VCOL_LOCK(&td_mu, "old values");
    TdFile *f = (TdFile *)d->idle;
    if (!f) {
        for (f = td_all; f && strcmp(f->file, d->file); f = f->next) {}
        if (!f) { f = (TdFile *)edit_xcalloc(sizeof *f); f->file = v9_strdup(d->file); f->next = td_all; td_all = f; }
        f->refs++; d->idle = f;
    }
    f->no_companion = d->o.no_companion; f->leased = d->leased;
    f->waits |= old; f->due = mono_now() + wait;
    while (td_state == 2) VCOL_COND_WAIT(&td_cv, &td_mu);
    if (td_state) pthread_cond_broadcast(&td_cv);
    else { TD_SET(1); if (td_start()) TD_SET(0); }                   /* no thread to be had: closing does it */
    VCOL_UNLOCK(&td_mu);
}
/* A change is about to take the writers' lock, or has it now (on 0). The thread does not begin meanwhile, and what it has begun is waited for here: it is no other writer that a caller has to be told of */
static void td_want(Vdb *d, int on) {
    TdFile *f = (TdFile *)d->wants;
    if (on ? !__atomic_load_n(&td_state, __ATOMIC_RELAXED) : !f) return;
    VCOL_LOCK(&td_mu, "old values");
    if (on) {
        for (f = td_all; f && strcmp(f->file, d->file); f = f->next) {}
        if (f) { f->wanted++; f->refs++; d->wants = f; while (f->running) VCOL_COND_WAIT(&td_cv, &td_mu); }
    } else { f->wanted--; d->wants = NULL; td_let(f); }
    VCOL_UNLOCK(&td_mu);
}
static void td_drop(Vdb *d) {                                        /* the handle is closed */
    TdFile *f = (TdFile *)d->idle;
    if (!f) return;
    d->idle = NULL;
    VCOL_LOCK(&td_mu, "old values");
    while (f->running) VCOL_COND_WAIT(&td_cv, &td_mu);
    td_let(f);
    VCOL_UNLOCK(&td_mu);
}
