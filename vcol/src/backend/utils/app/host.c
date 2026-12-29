/* host.c: the questions of the database app from another computer. A client of `vcol net serve` says VSO_M_APP; from then on its connection carries the messages of app.proto, answered by the same code as those
 * of a page here (app.c), with the rights of its line in the list: without w nothing can be changed. Every handle of a database knows whose key asks (vdb_as), so the rights in the file hold as well. Programs
 * are not made, changed or approved from afar: that belongs to the computer where the file is.
 *
 * WHAT BECAME OF IT. When a connection breaks, whoever asked for a change cannot know whether it was done. So the end of every change is kept for ten minutes under the token of the connection and the number of
 * the question, and the next connection of the same key can ask for it (Ended); before that is answered, the old connection is ended for good. Long work goes on without its connection, as with pages. */

#define WAP_KEEP_MS 600000
#define WAP_ENDS 512
typedef struct WapEnd { struct WapEnd *next; uint8_t token[16]; char who[72]; uint64_t id, at; int over, open, rows; uint8_t *p; uint64_t n; } WapEnd;      /* over: 0 still at it; open: it stood in a transaction that was not finished; p: its last Say, none: too long */

static void wap_end_new(WapFile *f, uint64_t id) {                    /* on the thread of the connection, before anybody works on it */
    WapConn *c = f->c; Wap *a = c->a; WapEnd *e = (WapEnd *)edit_xcalloc(sizeof *e), **p; uint32_t n = 0;
    memcpy(e->token, c->token, 16); memcpy(e->who, c->who, sizeof e->who); e->id = id; e->at = sys_mono_ms();
    pthread_mutex_lock(&a->em);
    e->next = a->ends; a->ends = e;
    for (p = &a->ends; *p;) { WapEnd *x = *p; if (x->over && (++n > WAP_ENDS || e->at - x->at > WAP_KEEP_MS)) { *p = x->next; free(x->p); free(x); } else p = &x->next; }
    pthread_mutex_unlock(&a->em);
}
static WapEnd *wap_end_of(Wap *a, const uint8_t token[16], const char *who, uint64_t id) { WapEnd *e = a->ends; while (e && (e->id != id || memcmp(e->token, token, 16) || strcmp(e->who, who))) e = e->next; return e; }      /* with a->em */
/* o: the last message of its answer. open: a transaction is open behind it */
static void wap_end_is(WapFile *f, uint64_t id, const WJBuf *o, int open, int rows) {
    WapConn *c = f->c; Wap *a = c->a;
    pthread_mutex_lock(&a->em);
    WapEnd *e = wap_end_of(a, c->token, c->who, id);
    if (e) {
        e->over = 1; e->open = open; e->rows = rows; e->at = sys_mono_ms();
        if (o->n > WSK_ROOM && o->n < 65536) { e->n = o->n - WSK_ROOM; e->p = (uint8_t *)edit_xmalloc((size_t)e->n); memcpy(e->p, o->p + WSK_ROOM, (size_t)e->n); }
    }
    pthread_mutex_unlock(&a->em);
}
/* Ended: first the connection with this token goes, with everything it had begun; until then the answer is "still at it" */
static int wap_ended(WapConn *c, WJBuf *o, uint64_t id, PbIn r) {
    Wap *a = c->a; uint8_t token[16]; int have = 0, there = 1; uint64_t of = 0;
    while (pb_next(&r)) { if (r.f == 1 && r.w == 2 && r.v == 16) { memcpy(token, r.s, 16); have = 1; } else if (r.f == 2 && !r.w) of = r.v; }
    if (r.bad || !have || !memcmp(token, c->token, 16)) { char e[] = "a broken question"; return wap_fail(c, o, id, VU_E_ARG, e); }
    for (int k = 0; k < 100 && there; k++) {                          /* a second: mostly it is gone at once */
        if (k) v9_sleep_ms(10);
        there = 0;
        pthread_mutex_lock(&a->em);
        for (WapConn *x = a->conn; x; x = x->next) if (!memcmp(x->token, token, 16) && !strcmp(x->who, c->who)) { there = 1; if (!k) vso_fd_stop(x->fd); }
        pthread_mutex_unlock(&a->em);
    }
    wap_new(o, id); const uint64_t at = pb_open(o, 24);
    pthread_mutex_lock(&a->em);
    const WapEnd *e = wap_end_of(a, token, c->who, of);
    if (there || (e && !e->over)) pb_num(o, 1, 1);
    else if (e && e->open) pb_num(o, 1, 3);
    else if (e) { pb_num(o, 1, 2); if (e->n) pb_raw(o, 2, e->p, e->n); if (e->rows) pb_num(o, 3, 1); }
    pthread_mutex_unlock(&a->em);
    pb_shut(o, at); return wap_out(c, o, 1);
}
/* may this client ask that? The rights inside of the file are asked by the engine */
static int wap_host_may(const WapConn *c, uint32_t kind, int change, uint64_t what, PbIn r, char *err, size_t errlen) {
    static const uint8_t look[] = {VDB_DO_USE, VDB_DO_VERIFY, VDB_DO_STATE, VDB_DO_DATABASES, VDB_DO_TABLES, VDB_DO_BLOCK, VDB_DO_CODE_LIST, VDB_DO_CODE_CHECK, VDB_DO_CODE_LOOK, VDB_DO_CODE_SET, VDB_DO_CODE_CHANGES, VDB_DO_CODE_USES,
        VDB_DO_CODE_STEP, VDB_DO_CODE_TEXT, VDB_DO_LOGIN, VDB_DO_FAULTS},
        alter[] = {VDB_DO_BEGIN, VDB_DO_BEGIN_NOW, VDB_DO_COMMIT, VDB_DO_ROLLBACK, VDB_DO_SAVEPOINT, VDB_DO_RELEASE, VDB_DO_CREATE_DB, VDB_DO_RENAME_DB, VDB_DO_DROP_DB, VDB_DO_RENAME, VDB_DO_DROP, VDB_DO_FOLD};
    int need = change || kind == 20 || kind == 21;
    if (kind == 4) while (pb_next(&r)) need |= r.f == 3 && r.v;
    if (kind == 22) while (pb_next(&r)) if (r.f == 2 && r.w == 2) need |= !(r.v == 6 && (!memcmp(r.s, "export", 6) || !memcmp(r.s, "backup", 6) || !memcmp(r.s, "verify", 6)));
    if (kind == 10 && !memchr(look, (int)what, sizeof look)) {
        if (what > 255 || !memchr(alter, (int)what, sizeof alter)) return vu_fail(err, errlen, VU_E_PERM, "this can only be done on the computer where the file is: programs and their approval belong to it");
        need = 1;
    }
    return need && !c->may ? vu_fail(err, errlen, VU_E_PERM, "this key may only read on this server") : VU_OK;
}

static int wap_ask(WapConn *c, const WJBuf *q, WJBuf *o, int *known);

/* ---- a connection */
static void wap_give_back(Wap *a) { pthread_mutex_destroy(&a->wm); pthread_mutex_destroy(&a->em); pthread_mutex_destroy(&a->sm); pthread_cond_destroy(&a->gone); pthread_mutex_destroy(&a->mu); }
static Wap *wap_host_new(const char *root) {
    static const WapServe none; Wap *a = (Wap *)edit_xcalloc(sizeof *a);
    a->o = &none; a->hide = vu_dup(root, strlen(root)); a->host_side = 1;
    pthread_mutex_init(&a->mu, NULL); pthread_mutex_init(&a->wm, NULL); pthread_mutex_init(&a->em, NULL); pthread_mutex_init(&a->sm, NULL); pthread_cond_init(&a->gone, NULL);
    if (v9_random_bytes(a->run, sizeof a->run)) { wap_give_back(a); free(a->hide); free(a); return NULL; }
    return a;
}
static int wap_host(VsoTalk *t, uint64_t version, char *err, size_t errlen) {      /* the connection belongs to the app from here on */
    VsoServer *s = t->s; VsoMsg m; WJBuf in = {NULL, 0, 0}, o = {NULL, 0, 0}; int known = 1; uint64_t looked = sys_mono_ms();
    if (version != 1) return vso_say_no(t->l, VU_E_UNSUPPORTED, "this server has another version of Vcol");
    if (t->in.n != 16) return vso_say_no(t->l, VU_E_ARG, "invalid question");
    pthread_mutex_lock(&s->mu); if (!s->app) s->app = wap_host_new(s->root); Wap *const a = s->app; pthread_mutex_unlock(&s->mu);
    if (!a) return vso_say_no(t->l, VU_E_OTHER, "no random numbers");
    WapConn *c = (WapConn *)edit_xcalloc(sizeof *c); c->a = a; c->l = t->l; c->fd = t->l->fd; c->may = t->may.w; c->root = t->may.root;
    snprintf(c->who, sizeof c->who, "key:%.64s", vso_link_peer(t->l)); memcpy(c->token, t->in.p, 16); pthread_mutex_init(&c->lm, NULL);
    pthread_mutex_lock(&a->em); c->next = a->conn; a->conn = c; pthread_mutex_unlock(&a->em);
    vso_tell(s, "%s: the app", t->who);
    int rc = vso_say(t->l, VSO_M_YES, 0, a->run, sizeof a->run, err, errlen);
    while (!rc && !vso_hear(t->l, &m, &in, VSO_TEXT_MOST, 90000, &s->closing, err, errlen)) {
        if (sys_mono_ms() - looked >= 2000) {                         /* with other rights it has to come again */
            VsoMay now; const int gone = vso_may(s, vso_link_peer(t->l), &now, err, errlen), other = gone || now.w != t->may.w || now.r != t->may.r || strcmp(now.root, t->may.root);
            if (!gone) free(now.root);
            looked = sys_mono_ms(); if (other) break;
        }
        if (m.kind == VSO_M_PING) { pthread_mutex_lock(&c->lm); rc = vso_say(t->l, VSO_M_YES, m.a, NULL, 0, err, errlen); pthread_mutex_unlock(&c->lm); }
        else if (m.kind != VSO_M_APP) break;
        else rc = wap_ask(c, &in, &o, &known);
        if (in.p) OPENSSL_cleanse(in.p, (size_t)in.n);
        if (in.cap > 1u << 20) { free(in.p); memset(&in, 0, sizeof in); }
    }
    pthread_mutex_lock(&c->lm); c->broken = 1; pthread_mutex_unlock(&c->lm);
    wap_work_let_go(c);
    for (uint32_t k = 0; k < WAP_FILES; k++) if (c->file[k]) wap_file_leave(c->file[k]);
    pthread_mutex_lock(&a->em); for (WapConn **p = &a->conn; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; } pthread_mutex_unlock(&a->em);
    pthread_mutex_destroy(&c->lm); free(c); free(in.p); free(o.p);
    return -1;
}
static void wap_host_clean(Wap *a) {                                  /* twice a second: ends that nobody has asked for */
    if (!a) return;
    pthread_mutex_lock(&a->wm);
    for (WapWork **p = &a->work, *w; (w = *p);) {
        pthread_mutex_lock(&w->mu); const int old = w->state == 2 && !w->c && !w->brief && sys_mono_ms() - w->over_at > WAP_KEEP_MS; pthread_mutex_unlock(&w->mu);
        if (old) { *p = w->next; wap_work_free(w); } else p = &w->next;
    }
    pthread_mutex_unlock(&a->wm);
}
static void wap_left_stop(Wap *a) { __atomic_store_n(&a->closing, 1, __ATOMIC_RELAXED); for (WapFile *f = a->left; f; f = f->next) { pthread_mutex_lock(&f->mu); f->left = 2; __atomic_store_n(&f->lane[2].stop, 1, __ATOMIC_RELEASE); pthread_mutex_unlock(&f->mu); } }      /* with a->mu */
static void wap_host_stop(Wap *a) { if (!a) return; pthread_mutex_lock(&a->mu); wap_left_stop(a); pthread_mutex_unlock(&a->mu); }
static void wap_host_end(Wap *a) {                                    /* nobody is connected any more */
    if (!a) return;
    pthread_mutex_lock(&a->mu); wap_left_stop(a); while (a->left) pthread_cond_wait(&a->gone, &a->mu); pthread_mutex_unlock(&a->mu);
    while (a->work) wap_work_drop(a, a->work);
    for (WapEnd *e = a->ends, *n; e; e = n) { n = e->next; free(e->p); free(e); }
    wap_give_back(a); free(a->hide); free(a);
}
