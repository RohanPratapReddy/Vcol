/* desk.c: the pages in the same program, see desk.h */
#define VDK_FOLDERS 256
#define VDK_KEPT 8                                                    /* folders that are remembered; the oldest goes */
typedef struct VdkAsk { struct VdkAsk *next; uint64_t n; uint8_t p[]; } VdkAsk;
typedef struct VdkPage { struct VdkDesk *d; WapConn *c; pthread_t t; pthread_cond_t some; VdkAsk *first, **last; int quit; } VdkPage;
struct VdkDesk { Wap a; WapServe o; VslKey *key; int stop; pthread_mutex_t mu; VdkPage *page; };      /* mu: page, its list, and new folders */

static void *vdk_thread(void *own) {
    VdkPage *g = (VdkPage *)own; VdkDesk *d = g->d; WapConn *c = g->c; Wap *a = c->a; WJBuf o = {NULL, 0, 0}; int known = 0;
    pthread_mutex_lock(&d->mu);
    for (;;) {
        if (!g->first && !g->quit) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += WAP_SEE_MS / 1000; pthread_cond_timedwait(&g->some, &d->mu, &t); }
        if (g->quit) break;
        VdkAsk *q = g->first; if (q && !(g->first = q->next)) g->last = &g->first;
        pthread_mutex_unlock(&d->mu);
        int over = 0;
        if (known) wap_stay(c, &o);
        if (q) {
            const WJBuf in = {q->p, q->n, q->n}; const int was = known; over = wap_ask(c, &in, &o, &known);
            if (!was && known) { pthread_mutex_lock(&a->mu); a->pages++; pthread_mutex_unlock(&a->mu); }
            OPENSSL_cleanse(q->p, (size_t)q->n); free(q);
        } else { if (a->o->users) wap_left_see(a); (void)wap_work_any(a); }
        if (o.cap > 1u << 20) { free(o.p); memset(&o, 0, sizeof o); }
        pthread_mutex_lock(&d->mu);
        if (over) break;
    }
    g->quit = 1;
    pthread_mutex_unlock(&d->mu);
    pthread_mutex_lock(&c->lm); c->broken = 1; c->say(c->say_ctx, NULL, 0); pthread_mutex_unlock(&c->lm);      /* nobody is told anything after this */
    wap_leave(c, 1);
    if (known) { pthread_mutex_lock(&a->mu); a->pages--; a->alone = sys_mono_ms(); pthread_mutex_unlock(&a->mu); }
    free(o.p); OPENSSL_thread_stop();
    pthread_mutex_lock(&a->mu); a->on[c->slot] = 0; a->n--; pthread_cond_signal(&a->gone); pthread_mutex_unlock(&a->mu);
    pthread_mutex_destroy(&c->lm); free(c);
    return NULL;
}
static void vdk_page_end(VdkDesk *d) {
    pthread_mutex_lock(&d->mu); VdkPage *g = d->page; d->page = NULL; if (g) { g->quit = 1; pthread_cond_signal(&g->some); } pthread_mutex_unlock(&d->mu);
    if (!g) return;
    pthread_join(g->t, NULL);
    while (g->first) { VdkAsk *q = g->first; g->first = q->next; OPENSSL_cleanse(q->p, (size_t)q->n); free(q); }
    pthread_cond_destroy(&g->some); free(g);
}
int vdk_page(VdkDesk *d, void (*say)(void *ctx, const uint8_t *p, uint64_t n), void *ctx, char *err, size_t errlen) {
    if (!d || !say) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    vdk_page_end(d);
    VdkPage *g = (VdkPage *)edit_xcalloc(sizeof *g); WapConn *c = g->c = (WapConn *)edit_xcalloc(sizeof *c); Wap *a = &d->a;
    g->d = d; g->last = &g->first; pthread_cond_init(&g->some, NULL);
    __atomic_store_n(&a->pc_change, 0, __ATOMIC_RELEASE); __atomic_store_n(&a->pc_who, 0, __ATOMIC_RELEASE);      /* a window begins with Look */
    c->a = a; c->fd = VSO_NOFD; c->say = say; c->say_ctx = ctx; pthread_mutex_init(&c->lm, NULL);
    pthread_mutex_lock(&a->mu); while (a->on[c->slot]) c->slot++; a->on[c->slot] = 1; a->n++; pthread_mutex_unlock(&a->mu);      /* the one before it has gone: there is room */
    pthread_mutex_lock(&d->mu);
    const int bad = pthread_create(&g->t, NULL, vdk_thread, g); if (!bad) d->page = g;
    pthread_mutex_unlock(&d->mu);
    if (!bad) return VU_OK;
    pthread_mutex_lock(&a->mu); a->on[c->slot] = 0; a->n--; pthread_mutex_unlock(&a->mu);
    pthread_mutex_destroy(&c->lm); pthread_cond_destroy(&g->some); free(c); free(g);
    return vu_fail(err, errlen, VU_E_LIMIT, "no thread");
}
int vdk_ask(VdkDesk *d, const uint8_t *p, uint64_t n) {
    if (!d || !p || !n || n > WAP_ASK) return -1;
    VdkAsk *q = (VdkAsk *)edit_xmalloc(sizeof *q + (size_t)n); q->next = NULL; q->n = n; memcpy(q->p, p, (size_t)n);
    pthread_mutex_lock(&d->mu); VdkPage *g = d->page; const int ok = g && !g->quit;
    if (ok) { *g->last = q; g->last = &q->next; pthread_cond_signal(&g->some); }
    pthread_mutex_unlock(&d->mu);
    if (!ok) free(q);
    return ok ? 0 : -1;
}

/* ---- the folders of the last time: a path in each line, the newest at the end */
static char *vdk_kept(int make) {
    char *d, *p, e[300];
    if (vos_dir(VOS_STATE, make, &d, e, sizeof e)) return NULL;
    p = vu_path(d, "app-last"); free(d); if (make && v9_mkdir_own(p) && errno != EEXIST) { free(p); return NULL; }
    d = vu_path(p, "folders"); free(p); return d;
}
static void vdk_load(VdkDesk *d) {
    char *p = vdk_kept(0), e[300], line[PATH_MAX + 2]; FILE *f = p ? v9_fopen(p, "rb") : NULL;
    while (f && d->a.nfolder < VDK_KEPT && fgets(line, sizeof line, f)) { uint32_t no; line[strcspn(line, "\n")] = 0; if (*line) (void)wap_folder(&d->a, line, &no, e, sizeof e); }      /* one that is not there any more is left out */
    if (f) fclose(f);
    free(p);
}
static void vdk_keep(const VdkDesk *d) {                              /* without it the person opens the folder again: no reason to stop */
    WJBuf b = {NULL, 0, 0}; char *p = vdk_kept(1), *t = p ? tmp_name(p, "last") : NULL;
    for (uint32_t k = d->a.nfolder > VDK_KEPT ? d->a.nfolder - VDK_KEPT : 0; k < d->a.nfolder; k++) if (!strchr(d->a.folder[k].root, '\n')) { wjb_put(&b, d->a.folder[k].root, strlen(d->a.folder[k].root)); wjb_put(&b, "\n", 1); }
    const int fd = t ? v9_open(t, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1; int bad = fd < 0 || wall(fd, b.p, b.n, 0);
    if (fd >= 0) v9_close_fd(fd);
    if (!bad) bad = v9_rename_replace(t, p) != 0;
    if (bad && fd >= 0) v9_unlink(t);
    free(t); free(p); free(b.p);
}
int vdk_folder(VdkDesk *d, const char *path, uint32_t *no, char *err, size_t errlen) {
    V9Stat st; int rc; if (!d || !path || !no) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (v9_stat(path, &st)) return VU_SYS(path);
    const char *cut = NULL; for (const char *q = path; *q; q++) if (*q == '/' || *q == '\\') cut = q;
    char *dir = V9_ISDIR(st.st_mode) ? vu_dup(path, strlen(path)) : cut ? vu_dup(path, (size_t)(cut - path) + (cut == path)) : vu_dup(".", 1);
    pthread_mutex_lock(&d->mu); const uint32_t was = d->a.nfolder;
    if (was == VDK_FOLDERS) rc = vu_fail(err, errlen, VU_E_LIMIT, "too many folders are open: close Vcol and start it again");
    else if (!(rc = wap_folder(&d->a, dir, no, err, errlen)) && d->a.nfolder != was) vdk_keep(d);
    pthread_mutex_unlock(&d->mu);
    free(dir); return rc;
}
int vdk_name(const VdkDesk *d, uint32_t no, char *name, size_t room) {
    if (!d || no >= __atomic_load_n(&d->a.nfolder, __ATOMIC_ACQUIRE)) return -1;
    return snprintf(name, room, "%s", d->a.folder[no].name) < (int)room ? 0 : -1;
}

int vdk_open(VdkDesk **out, const char *password, int *locked, char *err, size_t errlen) {
    int rc, is; char *users = NULL;
    if (!out || !locked) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *out = NULL; *locked = 0;
    VdkDesk *d = (VdkDesk *)edit_xcalloc(sizeof *d);
    /* as in vcol app: when there is a file of users, nobody gets past it */
    if (!(rc = vuc_place(&users, err, errlen)) && (is = vu_exists(users)) != 0) {
        if (is < 0) rc = vu_fail(err, errlen, is, "it cannot be told whether there are users");
        else if (!password || !*password) { *locked = 1; rc = vu_fail(err, errlen, VU_E_PERM, "the password of the file of users is needed"); }
        else if (!(rc = vsl_key_password(&d->key, password, err, errlen))) { rc = vuc_open(&d->o.users, d->key, VUC_OPEN, err, errlen); *locked = rc == VU_E_PERM; }
    }
    free(users);
    if (rc) { vsl_key_free(d->key); free(d); return rc; }
    d->o.stop = &d->stop; d->a.o = &d->o; d->a.desk = 1;
    d->a.folder = (WapFolder *)edit_xcalloc(VDK_FOLDERS * sizeof *d->a.folder);
    wap_hex(d->a.secret, 32); wap_ready(&d->a); pthread_mutex_init(&d->mu, NULL); d->a.alone = sys_mono_ms();
    vdk_load(d);
    *out = d; return VU_OK;
}
void vdk_close(VdkDesk *d) {
    char e[300]; if (!d) return;
    __atomic_store_n(&d->a.closing, 1, __ATOMIC_RELAXED);
    vdk_page_end(d); wap_over(&d->a); wap_folders_free(&d->a);
    if (d->o.users) (void)vuc_close(d->o.users, e, sizeof e);         /* the times of the last sign-ins */
    vsl_key_free(d->key); pthread_mutex_destroy(&d->mu); OPENSSL_cleanse(d->a.secret, sizeof d->a.secret); free(d);
}
