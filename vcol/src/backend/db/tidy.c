/* part of vcol.c, included after db/db.c
 *
 * Old values of a database. UPDATE and DELETE append a small piece that hides the old values and leave the table as it is: nothing names them any more, but they are still in the
 * file. Here they go, with one rewrite for all of them: when a file was left alone for a while (one task of the workers for all files of the program), and when a handle that wrote is closed.
 * The rewrite itself is cln_tables (utils/cleanup): it is compared with what everybody still sees before it counts. VdbOpt.purge_now: they go with every change, as with W5_PURGE_NOW. Values that a version keeps stay */

/* 1: changes without a version wait in this table. The caller has the lock */
static int td_waits(const char *a) {
    char e[200];
    W5Many *s = w5set_open_ex(a, 2, 0, e, sizeof e);
    const int yes = ov_waits(s);
    w5set_close(s);
    return yes;
}
/* 1: some table has pieces that wait, or versions (one may be over). Reads only the lists */
static int td_any(VReg *r) {
    char e[200];
    for (uint32_t k = 0; k < r->ndb; k++) {
        VrDb *b = &r->db[k];
        if (vr_db_in(r, b, e, sizeof e)) return 0;
        for (uint32_t q = 0; q < b->nt; q++) {
            if (!b->t[q].nseg || vr_segs(r, &b->t[q], e, sizeof e)) continue;
            for (uint32_t z = 0; z < b->t[q].nseg; z++) if (b->t[q].seg[z].flags) return 1;
        }
    }
    return 0;
}
/* ---- the task. All of it is under td_mu, which is never held while a file is touched */
typedef struct TdFile { double fold; char *file; uint32_t refs, tries; int waits, running, busy, soon, wanted, no_companion, leased; double due; struct TdFile *next; } TdFile;
static TdFile *td_all;
static pthread_mutex_t td_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t td_cv = PTHREAD_COND_INITIALIZER;
static WkTask *td_task;
static __thread int cln_small;                                       /* cln_tables: only what is quickly done (utils/cleanup) */
static int td_state;                                                 /* 0: no task, 1: it is there, 2: it was told to end and somebody waits for that */
#define TD_SET(v) __atomic_store_n(&td_state, v, __ATOMIC_RELAXED)   /* td_want looks at it without the lock */

/* busy: the task has the writers' lock, or takes it now: the writers of this program wait for that, and only for that. Not 0: somebody wants to write */
static int td_gate(void *ctx, int on) {
    TdFile *f = (TdFile *)ctx; int no = 0;
    VCOL_LOCK(&td_mu, "old values");
    if (on && f->wanted) no = 1; else { f->busy = on; if (!on) pthread_cond_broadcast(&td_cv); }
    VCOL_UNLOCK(&td_mu);
    return no;
}
static int td_run(TdFile *f, const char *file, int no_companion, int leased, int clean, int fold) {      /* clean: old values go; fold: what is in the WAL goes into the file. -> 0: nothing waits any more */
    char e[300]; W5Lock l; V9Stat st;
    if (v9_stat(file, &st) || vrep_may_write(file, NULL, 0)) return 0;      /* it was removed: no lock file for it */
    vt_code = 0; vt_wait_ms = 1; vt_no_companion = no_companion; vt_leased = leased;
    int rc = clean ? cln_apart(file, 1, td_gate, f, e, sizeof e) : 0;
    vt_wait_ms = 1;
    if (!rc) rc = td_gate(f, 1);
    if (!rc) {
        cln_small = 1;
        rc = vt_enter(file, &l, e, sizeof e);
        if (!rc) {
            VTx *x = vt_tx; int no = clean ? cln_tables(e, sizeof e) : 0;
            if (!no && fold && x->r->walfd >= 0 && x->r->wal_txn > x->r->wal_first && !x->touched) { x->moves = 1; no = vt_to_file(x, e, sizeof e); }      /* as vdb_checkpoint */
            rc = vt_leave(&l, no, e, sizeof e);
        }
        cln_small = 0;
        td_gate(f, 0);
    }
    vt_wait_ms = 0; vt_no_companion = 0; vt_leased = 0; vt_code = 0;
    return rc;
}
static double td_when(const TdFile *f) { return f->waits && (f->fold <= 0 || f->due < f->fold) ? f->due : f->fold; }      /* one of them is there */
static int64_t td_step(void *none, char *err, size_t errlen) {       /* one look, one file at most */
    (void)none; (void)err; (void)errlen;
    if (wk_stopped()) return 0;
    VCOL_LOCK(&td_mu, "old values");
    TdFile *f = NULL;
    for (TdFile *g = td_all; g; g = g->next) if ((g->waits || g->fold > 0) && (!f || td_when(g) < td_when(f))) f = g;
    const double now = mono_now();
    if (f && td_when(f) <= now && f->wanted) { if (f->waits && f->due <= now) f->due = now + 0.1; if (f->fold > 0 && f->fold <= now) f->fold = now + 0.1; }      /* somebody is about to write */
    if (!f || td_when(f) > now) {
        const double left = f ? td_when(f) - now : 3600;
        const int64_t rc = wk_later(left > 3600 ? 3600000 : (uint32_t)(left * 1000) + 1);
        VCOL_UNLOCK(&td_mu);
        return rc;
    }
    const int clean = f->waits && f->due <= now, fold = f->fold > 0 && f->fold <= now;
    f->running = 1; if (clean) f->waits = f->soon = 0; if (fold) f->fold = 0;      /* f stays while it is running: td_drop waits */
    int no_companion = f->no_companion, leased = f->leased;          /* others may set them as soon as the lock is gone; the name never changes */
    VCOL_UNLOCK(&td_mu);
    int rc = td_run(f, f->file, no_companion, leased, clean, fold);
    VCOL_LOCK(&td_mu, "old values");
    f->running = 0;
    if (rc && fold && f->fold <= 0) f->fold = mono_now() + 1;
    if (!clean) {} else if (!rc) f->tries = 0;
    else if (++f->tries < 12) { f->waits = 1; f->due = mono_now() + 0.25 * (double)(1u << (f->tries < 8 ? f->tries : 8)); }      /* others write: later. After that closing has to do it */
    pthread_cond_broadcast(&td_cv);
    VCOL_UNLOCK(&td_mu);
    return WK_AGAIN;
}
static void td_end(void) {                                           /* under td_mu: ends the task and waits for it */
    if (td_state != 1) return;
    WkTask *t = td_task;
    TD_SET(2);
    td_task = NULL;
    VCOL_UNLOCK(&td_mu);
    wk_join(t);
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
static int td_start(void) { char e[200]; const WkJob j = {.fn = td_step, .flags = WK_WAITS | WK_BACK}; return wk_go(&j, &td_task, e, sizeof e); }
#ifndef _WIN32
static void td_forked(void) { pthread_mutex_init(&td_mu, NULL); pthread_cond_init(&td_cv, NULL); td_all = NULL; td_task = NULL; TD_SET(0); }      /* the task is not in the child, and the handles are not its own */
#endif
static void td_exit(void) { VCOL_LOCK(&td_mu, "old values"); td_end(); VCOL_UNLOCK(&td_mu); }      /* the program ends without closing: not in the middle of a rewrite */
static void td_watch(void) {
#ifndef _WIN32
    pthread_atfork(NULL, NULL, td_forked);
#endif
    vos_at_end(td_exit);
}
/* a change by this handle is done. old: it left old values */
static void td_note(Vdb *d, int old, uint64_t size) {
    d->wrote = 1;
    const int64_t every = td_wal_left ? sys_setting_num("database.checkpointSeconds", 0) : 0; td_wal_left = 0;
    if (d->o.idle_ms == UINT32_MAX || (!old && !d->idle && !every)) return;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, td_watch);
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
    f->waits |= old;
    if (old_many) { f->soon = 1; f->due = mono_now(); } else if (!f->soon) f->due = mono_now() + wait;      /* a file that is never quiet has its turn too */
    old_many = 0;
    if (every && f->fold <= 0) f->fold = mono_now() + (double)every;
    while (td_state == 2) VCOL_COND_WAIT(&td_cv, &td_mu);
    if (td_state) wk_kick(td_task);
    else { TD_SET(1); if (td_start()) TD_SET(0); }                   /* no thread to be had, or the program ends: closing does it */
    VCOL_UNLOCK(&td_mu);
}
/* A change is about to take the writers' lock, or has it now (on 0). The thread does not begin meanwhile, and what it has begun is waited for here: it is no other writer that a caller has to be told of */
static void td_want(Vdb *d, int on) {
    TdFile *f = (TdFile *)d->wants;
    if (on ? !__atomic_load_n(&td_state, __ATOMIC_RELAXED) : !f) return;
    VCOL_LOCK(&td_mu, "old values");
    if (on) {
        for (f = td_all; f && strcmp(f->file, d->file); f = f->next) {}
        if (f) { f->wanted++; f->refs++; d->wants = f; while (f->busy) VCOL_COND_WAIT(&td_cv, &td_mu); }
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
