/* client.c: the other side of server.c (socks.h). What is said and how files are sent: protocol.c */
#ifdef VCOL_UTILS_INSIDE

struct VsoClient {
    pthread_mutex_t mu;                                               /* one question at a time */
    char *address; VslKey *key; char server[65];
    VsoLink *l; uint64_t last;                                        /* last: when something was heard */
    WJBuf about, in;
    uint32_t refs;                                                    /* whoever opened it, and every file that is mounted */
    uint64_t moved;                                                   /* by the last vso_get or vso_put */
    int used;                                                         /* vso_follow has the connection */
};
#define VSO_TRIES 4

static void vso_drop(VsoClient *c) { vso_link_close(c->l); c->l = NULL; }
static int vso_connect(VsoClient *c, char *err, size_t errlen) {
    VsoMsg m;
    int rc;
    if (c->used) return vu_fail(err, errlen, VU_E_ARG, "this connection was used for a copy: open another one");
    if (c->l) return VU_OK;
    if ((rc = vso_link_open(c->address, c->key, c->server, 0, &c->l, err, errlen))) return rc;
    rc = vso_hear(c->l, &m, &c->about, 65536, 15000, NULL, err, errlen);
    if (rc > 0 || (!rc && m.kind != VSO_M_YES)) rc = vu_fail(err, errlen, VU_E_IO, "%s: the server has ended the connection", c->address);
    if (rc) { vso_drop(c); return rc; }
    c->last = sys_mono_ms();
    return VU_OK;
}
static int vso_answer(VsoClient *c, VsoMsg *m, uint64_t most, char *err, size_t errlen) {      /* the next message that is no sign of life. A broken connection is dropped */
    int rc;
    V9Part tell; memset(&tell, 0, sizeof tell);
    for (;;) {
        rc = vso_hear(c->l, m, &c->in, most, VSO_SILENT_MS, NULL, err, errlen);
        if (rc || m->kind != VSO_M_WAIT) break;
        if (!(m->a & VSO_FAR)) continue;
        if (!tell.w) v9_part_begin(&tell, "running", 1000);
        const uint64_t far = m->a & ~VSO_FAR;
        v9_part_to(&tell, far < 1000 ? far : 1000);
    }
    v9_part_end(&tell);
    if (rc > 0) rc = vu_fail(err, errlen, VU_E_IO, "%s: the server has ended the connection", c->address);
    if (rc && (m->kind != VSO_M_NO || rc == VU_E_LIMIT)) vso_drop(c); else c->last = sys_mono_ms();
    return rc;
}
/* a question and the first message of its answer, in c->in. again: it changes nothing, so it may be asked twice */
static int vso_ask(VsoClient *c, uint32_t kind, uint64_t a, const void *p, uint64_t n, int again, uint64_t most, VsoMsg *m, char *err, size_t errlen) {
    int rc = VU_OK;
    if (!again && c->l && sys_mono_ms() - c->last > 30000 && (rc = vso_ask(c, VSO_M_PING, 0, NULL, 0, 1, 0, m, err, errlen))) return rc;      /* is it still there? */
    for (int k = 0;; k++) {
        memset(m, 0, sizeof *m);
        const int sent = !(rc = vso_connect(c, err, errlen));
        if (sent && !(rc = vso_say(c->l, kind, a, p, n, err, errlen))) rc = vso_answer(c, m, most, err, errlen);
        else if (sent) vso_drop(c);
        if (!rc && m->kind != VSO_M_YES && m->kind != VSO_M_DATA) { vso_drop(c); rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: an answer that makes no sense", c->address); }
        if (rc != VU_E_IO || m->kind == VSO_M_NO) return rc;
        if (sent && !again) { char t[300]; snprintf(t, sizeof t, "%s", err); return vu_fail(err, errlen, VU_E_IO, "%s. Whether it was done is not known: look before you do it again", t); }
        if (k + 1 >= VSO_TRIES || (!sent && !again)) return rc;
        v9_sleep_ms(200 << (2 * k));                                 /* 0.2, 0.8, 3.2 seconds */
    }
}
static void vso_let_go(VsoClient *c) {
    pthread_mutex_lock(&c->mu);
    const int last = !--c->refs;
    pthread_mutex_unlock(&c->mu);
    if (!last) return;
    vso_drop(c);
    pthread_mutex_destroy(&c->mu);
    vsl_key_free(c->key);
    free(c->address); free(c->about.p); free(c->in.p); free(c);
}
int vso_open(const char *address, const VslKey *key, const char *server, VsoClient **out, char *err, size_t errlen) {
    VU_ERR;
    if (!out || !address || !key || key->kind != VSL_PRIVATE || !server || strlen(server) != 64) return vu_fail(err, errlen, VU_E_ARG, "an address, a private key (vcol keygen NAME --pq) and the key of the server are needed");
    VsoClient *c = (VsoClient *)edit_xcalloc(sizeof *c);
    *out = NULL;
    pthread_mutex_init(&c->mu, NULL);
    c->refs = 1;
    c->address = vu_dup(address, strlen(address)); memcpy(c->server, server, 65);
    if (!(c->key = vsl_key_new(VSL_PRIVATE))) { vso_let_go(c); return vu_fail(err, errlen, VU_E_OTHER, "out of memory"); }
    *c->key = *key;
    const int rc = vso_connect(c, err, errlen);
    if (rc) vso_let_go(c); else *out = c;
    return rc;
}
void vso_close(VsoClient *c) { if (c) vso_let_go(c); }
const char *vso_about(VsoClient *c) { return c->about.p ? (const char *)c->about.p : "{}"; }
int vso_ping(VsoClient *c, double *ms, char *err, size_t errlen) {
    VU_ERR;
    VsoMsg m;
    pthread_mutex_lock(&c->mu);
    int rc = vso_connect(c, err, errlen);
    const double t = mono_now();
    if (!rc) rc = vso_ask(c, VSO_M_PING, 1, NULL, 0, 1, 0, &m, err, errlen);
    if (!rc && ms) *ms = (mono_now() - t) * 1000;
    pthread_mutex_unlock(&c->mu);
    return rc;
}
static int vso_simple(VsoClient *c, uint32_t kind, const void *p, uint64_t n, int again, uint64_t most, WJBuf *out, char *err, size_t errlen) {
    VsoMsg m;
    pthread_mutex_lock(&c->mu);
    const int rc = vso_ask(c, kind, 0, p, n, again, most, &m, err, errlen);
    if (!rc && out) wjb_put(out, c->in.p, c->in.n);
    pthread_mutex_unlock(&c->mu);
    return rc;
}
int vso_list(VsoClient *c, const char *folder, WJBuf *out, char *err, size_t errlen) { VU_ERR; return vso_simple(c, VSO_M_LIST, folder, strlen(folder), 1, VSO_ANSWER_MOST, out, err, errlen); }
int vso_stat(VsoClient *c, const char *path, WJBuf *out, char *err, size_t errlen) { VU_ERR; return vso_simple(c, VSO_M_STAT, path, strlen(path), 1, 65536, out, err, errlen); }
int vso_work(VsoClient *c, const char *task, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    if (!task || n > VSO_TEXT_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "a task has at most 64 MiB: send a file, or fewer rows at a time");
    return vso_simple(c, VSO_M_WORK, task, n, 0, VSO_ANSWER_MOST, out, err, errlen);
}

/* a new round begins with a new connection, or when the file was changed there. What has come already stays: the pieces that are still right are taken over */
int vso_get(VsoClient *c, const char *path, const char *to, int mode, uint64_t *bytes, char *err, size_t errlen) {
    VU_ERR;
    VsoTake t;
    VsoMsg m;
    int rc = vso_target_ok(to, mode, err, errlen);
    if (rc) return rc;
    const int base = vu_exists(to) > 0;
    memset(&t, 0, sizeof t);
    V9Part tell; memset(&tell, 0, sizeof tell);
    pthread_mutex_lock(&c->mu);
    for (int k = 0, round = 0;; k++, round++) {
        const uint64_t was = t.moved;
        uint8_t id[32];
        int told = 0;
        if ((rc = vso_ask(c, VSO_M_PLAN, !base && !round, path, strlen(path), 1, VSO_TEXT_MOST, &m, err, errlen))) break;      /* vso_ask has tried often enough itself */
        const int all = m.a == 1;
        if (m.kind != VSO_M_YES) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: an answer that makes no sense", c->address);
        sha256(c->in.p, c->in.n, id);
        if (!rc && (!t.have || memcmp(id, t.plan.id, 32))) {
            VsoTake x;
            if (!(rc = vso_take_begin(&x, to, c->in.p, c->in.n, err, errlen))) {
                x.moved = t.moved;
                if (t.have) vso_take_fill(&x, t.fd, &t.plan, t.have);
                vso_take_drop(&t);
                t = x;
                if (base) vso_take_base(&t, to, NULL);
            }
        }
        if (!rc) {                                                   /* what is here already counts as done */
            uint64_t here = 0;
            for (uint32_t z = 0; z < t.plan.n; z++) if (t.have[z]) here += t.plan.p[z].len;
            if (!tell.w) v9_part_begin(&tell, "copying", t.plan.size);
            v9_part_to(&tell, here);
        }
        if (!rc && all) rc = vso_take_hear(&t, c->l, 1, &c->in, NULL, &told, err, errlen);
        else if (!rc) {
            WJBuf w = {NULL, 0, 0};
            uint64_t a;
            memcpy(&a, id, 8);
            vso_take_want(&t, &w);
            if (w.n && !(rc = vso_say(c->l, VSO_M_WANT, a, w.p, w.n, err, errlen))) rc = vso_take_hear(&t, c->l, 0, &c->in, NULL, &told, err, errlen);
            free(w.p);
        }
        if (rc && !told) vso_drop(c); else c->last = sys_mono_ms();      /* the rest may still be on its way */
        if (t.moved > was) k = 0;                                    /* it gets on */
        if (!rc || (rc != VU_E_IO && rc != VU_E_CONFLICT) || k + 1 >= VSO_TRIES || round >= 100) break;      /* a file that changes all the time is given up some day */
        v9_sleep_ms(200 << (2 * k));
    }
    v9_part_end(&tell);
    c->moved = t.moved;
    pthread_mutex_unlock(&c->mu);
    const uint64_t size = t.plan.size;
    if (rc) vso_take_drop(&t); else rc = vso_take_end(&t, mode, 0, err, errlen);
    if (!rc && bytes) *bytes = size;
    return rc;
}
/* the number at the beginning makes it safe to ask again: the server knows what has come, and whether all was done */
int vso_put(VsoClient *c, const char *from, const char *path, int mode, uint64_t *bytes, char *err, size_t errlen) {
    VU_ERR;
    VsoFile f;
    VsoPlan p;
    VsoMsg m;
    WJBuf q = {NULL, 0, 0};
    uint8_t id[16];
    uint64_t least = UINT64_MAX, moved = 0;
    const size_t npath = strlen(path);
    const uint16_t n = (uint16_t)npath;
    if (mode != VU_CREATE && mode != VU_REPLACE) return vu_fail(err, errlen, VU_E_ARG, "the mode is VU_CREATE or VU_REPLACE");
    if (!npath || npath > 1024) return vu_fail(err, errlen, VU_E_ARG, "a name has 1 to 1024 bytes");
    if (v9_random_bytes(id, sizeof id)) return vu_fail(err, errlen, VU_E_OTHER, "no random numbers");
    int rc = vso_file_open(&f, from, 1, err, errlen);
    if (rc) return rc;
    if ((rc = vso_plan_make(f.fd, f.size, 0, NULL, &p, err, errlen))) { vso_file_close(&f); return rc; }
    wjb_put(&q, id, 16); vu_s(&q, mode == VU_REPLACE ? "1" : "0"); wjb_put(&q, &n, 2); vu_s(&q, path);
    vso_plan_text(&p, &q);
    rc = vso_file_read(&f, NULL, 0, 0, err, errlen);                 /* did it stay the same while it was looked at? */
    V9Part tell; memset(&tell, 0, sizeof tell);
    pthread_mutex_lock(&c->mu);
    for (int k = 0; !rc; k++) {
        int net = 0;
        rc = vso_ask(c, VSO_M_SEND, f.size, q.p, q.n, 1, VSO_TEXT_MOST, &m, err, errlen);
        if (rc == VU_E_BUSY && m.kind == VSO_M_NO && k + 1 < VSO_TRIES) { rc = VU_OK; v9_sleep_ms(200 << (2 * k)); continue; }
        if (rc || (m.kind == VSO_M_YES && m.a == 1)) break;
        const uint64_t missing = m.kind == VSO_M_YES ? vso_want_bytes(&p, c->in.p, c->in.n) : UINT64_MAX;
        if (missing == UINT64_MAX) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: an answer that makes no sense", c->address); vso_drop(c); break; }
        if (missing < least) { least = missing; k = 0; }             /* it gets on */
        if (!tell.w) v9_part_begin(&tell, "copying", f.size);
        if (f.size > missing) v9_part_to(&tell, f.size - missing);
        if ((rc = vso_give(c->l, &f, &p, c->in.p, c->in.n, NULL, &moved, &net, err, errlen)) && !net) { vso_drop(c); break; }      /* the file here: the server throws away what it has */
        rc = vso_answer(c, &m, 0, err, errlen);                      /* also when it takes nothing any more: it may have said why */
        if (!rc && (net || m.kind != VSO_M_YES)) rc = vu_fail(err, errlen, VU_E_IO, "%s: the connection broke", c->address);
        if (rc && (m.kind != VSO_M_NO || net)) vso_drop(c);
        if (rc != VU_E_IO || m.kind == VSO_M_NO || k + 1 >= VSO_TRIES) break;
        rc = VU_OK;
        v9_sleep_ms(200 << (2 * k));
    }
    if (rc == VU_E_IO && least != UINT64_MAX && !c->l) { char t[300]; snprintf(t, sizeof t, "%.299s", err); vu_fail(err, errlen, rc, "%s. Whether the file is there is not known: look before you send it again", t); }
    v9_part_end(&tell);
    c->moved = moved;
    pthread_mutex_unlock(&c->mu);
    if (!rc && bytes) *bytes = f.size;
    free(q.p);
    vso_plan_free(&p);
    vso_file_close(&f);
    return rc;
}
uint64_t vso_moved(const VsoClient *c) { return c->moved; }

/* ================================================================ a file that is read where it is */

#define VSO_BLOCK (256u << 10)
#define VSO_BLOCKS 64                                                 /* 16 MiB for each file */
#define VSO_AHEAD (VSO_READ_MOST / VSO_BLOCK)
typedef struct {
    VsoClient *c;
    pthread_mutex_t mu;
    char etag[33]; uint64_t size;
    WJBuf q; uint64_t npath;                                          /* the question: number, etag, name */
    uint8_t *mem; uint64_t block[VSO_BLOCKS], used[VSO_BLOCKS], clock;      /* block: + 1; 0: nothing */
    uint64_t next; uint32_t run;                                      /* who reads on where the last one ended gets more each time */
} VsoView;
static void vso_view_free(void *ctx) {
    VsoView *v = (VsoView *)ctx;
    vso_let_go(v->c);
    pthread_mutex_destroy(&v->mu);
    free(v->q.p); free(v->mem); free(v);
}
static int vso_view_find(const VsoView *v, uint64_t b) { for (int k = 0; k < VSO_BLOCKS; k++) if (v->block[k] == b + 1) return k; return -1; }
static int vso_view_load(VsoView *v, uint64_t b, uint64_t want, char *err, size_t errlen) {      /* want: blocks */
    VsoMsg m;
    v->run = b == v->next && v->run ? (v->run * 2 < VSO_AHEAD ? v->run * 2 : VSO_AHEAD) : 1;
    if (want < v->run) want = v->run;
    if (want > VSO_AHEAD) want = VSO_AHEAD;
    for (uint64_t k = 1; k < want; k++) if (vso_view_find(v, b + k) >= 0) want = k;
    const uint64_t off = b * VSO_BLOCK;
    const uint32_t n = (uint32_t)(v->size - off < want * VSO_BLOCK ? v->size - off : want * VSO_BLOCK);
    memcpy(v->q.p, &n, 4);
    pthread_mutex_lock(&v->c->mu);
    int rc = vso_ask(v->c, VSO_M_READ, off, v->q.p, v->q.n, 1, VSO_READ_MOST, &m, err, errlen);
    if (!rc && (m.kind != VSO_M_DATA || m.a != off || m.n != n)) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "an answer that makes no sense");
    for (uint64_t at = 0; !rc && at < n; at += VSO_BLOCK, b++) {
        int old = 0;
        for (int k = 1; k < VSO_BLOCKS; k++) if (v->used[k] < v->used[old]) old = k;
        memcpy(v->mem + (size_t)old * VSO_BLOCK, v->c->in.p + at, n - at < VSO_BLOCK ? (size_t)(n - at) : VSO_BLOCK);
        v->block[old] = b + 1; v->used[old] = ++v->clock;
    }
    pthread_mutex_unlock(&v->c->mu);
    if (!rc) v->next = b;
    return rc;
}
static int64_t vso_view_pread(void *ctx, void *out, size_t n, uint64_t off) {
    VsoView *v = (VsoView *)ctx;
    char err[300] = "";
    if (off >= v->size || !n) return 0;
    if (n > v->size - off) n = (size_t)(v->size - off);
    const uint64_t b = off / VSO_BLOCK, in = off % VSO_BLOCK;
    pthread_mutex_lock(&v->mu);
    int k = vso_view_find(v, b);
    if (k < 0) {
        if (vso_view_load(v, b, (in + n + VSO_BLOCK - 1) / VSO_BLOCK, err, sizeof err)) { pthread_mutex_unlock(&v->mu); vfi_why_set(err); return -1; }
        k = vso_view_find(v, b);
    }
    if (n > VSO_BLOCK - in) n = (size_t)(VSO_BLOCK - in);
    memcpy(out, v->mem + (size_t)k * VSO_BLOCK + in, n);
    v->used[k] = ++v->clock;
    pthread_mutex_unlock(&v->mu);
    return (int64_t)n;
}
int vso_mount(VsoClient *c, const char *path, char **name, char *err, size_t errlen) {
    VU_ERR;
    WJBuf s = {NULL, 0, 0};
    WJDoc d;
    V9Stat st;
    if (!c || !path || !name) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *name = NULL;
    int rc = vso_stat(c, path, &s, err, errlen);
    if (rc) { free(s.p); return rc; }
    VsoView *v = (VsoView *)edit_xcalloc(sizeof *v);
    wj_init(&d);
    const int64_t x = wj_parse(&d, s.p, s.n), e = x < 0 ? -1 : ov_get(&d, x, "etag"), z = x < 0 ? -1 : ov_get(&d, x, "size"), w = x < 0 ? -1 : ov_get(&d, x, "waiting");
    if (e < 0 || z < 0 || d.node[e].t != WJ_STR || d.node[e].v.s.b != 32 || d.node[z].t != WJ_INT || d.node[z].v.i < 0) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "an answer that makes no sense");
    else if (w >= 0 && d.node[w].t == WJ_TRUE) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: the last commits of this database are in its log. Fetch the file (get), or ask with a task", path);
    else {
        const uint32_t none = 0;
        uint64_t ino = 0;
        memcpy(v->etag, d.text + d.node[e].v.s.a, 32);
        v->size = (uint64_t)d.node[z].v.i;
        wjb_put(&v->q, &none, 4); wjb_put(&v->q, v->etag, 32); vu_s(&v->q, path);
        for (int k = 0; k < 15; k++) ino = ino << 4 | (uint64_t)((v->etag[k] & 15) + (v->etag[k] > '9' ? 9 : 0));
        memset(&st, 0, sizeof st);                                    /* it stands on no disk here: numbers that are the same as long as the file is */
#ifdef _WIN32
        st.st_mode = _S_IFREG | _S_IREAD; st.st_ino = ino;
#else
        st.st_mode = S_IFREG | 0400; st.st_ino = (ino_t)ino; st.st_uid = geteuid(); st.st_nlink = 1;
#endif
        st.st_mtime = (int)(ino & 0x3fffffff);
        if (!(v->mem = (uint8_t *)malloc((size_t)VSO_BLOCKS * VSO_BLOCK))) rc = vu_fail(err, errlen, VU_E_LIMIT, "out of memory");
    }
    wj_free(&d); free(s.p);
    if (rc) { free(v->q.p); free(v); return rc; }
    pthread_mutex_init(&v->mu, NULL);
    v->c = c;
    pthread_mutex_lock(&c->mu); c->refs++; pthread_mutex_unlock(&c->mu);
    VfiIo io;
    memset(&io, 0, sizeof io);
    io.pread = vso_view_pread; io.close = vso_view_free; io.ctx = v; io.size = v->size; io.st = &st;
    char *shown = vu_join("vcol-net:", path);
    if (vfi_mount(shown, &io, name)) { rc = VU_SYS(path); vso_view_free(v); }
    free(shown);
    return rc;
}
void vso_unmount(const char *name) { if (name) vfi_unmount(name); }

/* ================================================================ copies, and all in one call */

int vso_follow(VsoClient *c, const char *path, const char *to, const char *node, const volatile int *stop, char *err, size_t errlen) {
    VU_ERR;
    VsoMsg m;
    pthread_mutex_lock(&c->mu);
    int rc = vso_ask(c, VSO_M_FOLLOW, 0, path, strlen(path), 1, 0, &m, err, errlen);
    if (!rc) {
        VrepIo io;
        memset(&io, 0, sizeof io);
        io.read = vso_link_read; io.write = vso_link_write; io.ctx = c->l; io.trusted = 1;
        c->used = 1;
        rc = vrep_follow(to, node, &io, stop, err, errlen);
        vso_drop(c);
    }
    pthread_mutex_unlock(&c->mu);
    return rc;
}
int vso_do(const VsoDo *o, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    static const char *const what[] = {"ping", "list", "stat", "get", "put", "work"};
    VsoClient *c = NULL;
    VslKey *k = NULL;
    char fp[65];
    uint64_t n = 0;
    double ms = 0;
    size_t z = 0;
    while (z < 6 && strcmp(what[z], o->what ? o->what : "")) z++;
    if (z == 6) return vu_fail(err, errlen, VU_E_ARG, "'do' is ping, list, stat, get, put or work");
    if (!o->address || !o->key) return vu_fail(err, errlen, VU_E_ARG, "'address' and 'key' (a file NAME.key) are needed");
    if (((z == 2 || z == 3 || z == 4) && !o->path) || (z == 3 && !o->to) || (z == 4 && !o->from) || (z == 5 && !o->task))
        return vu_fail(err, errlen, VU_E_ARG, "'%s' needs %s", what[z], z == 2 ? "'path'" : z == 3 ? "'path' (there) and 'to' (here)" : z == 4 ? "'from' (here) and 'path' (there)" : "'task'");
    int rc = vso_who(o->server, fp, err, errlen);
    if (!rc) rc = vsl_key_read(&k, o->key, o->password, err, errlen);
    if (!rc) rc = vso_open(o->address, k, fp, &c, err, errlen);
    vsl_key_free(k);
    if (rc) return rc;
    const int mode = o->replace ? VU_REPLACE : VU_CREATE;
    switch (z) {
    case 0: if (!(rc = vso_ping(c, &ms, err, errlen))) { vu_s(out, "{\"us\":"); vu_f(out, "%llu", VU_U(ms * 1000)); vu_s(out, ",\"server\":"); wjb_put(out, vso_about(c), strlen(vso_about(c))); vu_s(out, "}"); } break;
    case 1: rc = vso_list(c, o->path ? o->path : "", out, err, errlen); break;
    case 2: rc = vso_stat(c, o->path, out, err, errlen); break;
    case 3: rc = vso_get(c, o->path, o->to, mode, &n, err, errlen); break;
    case 4: rc = vso_put(c, o->from, o->path, mode, &n, err, errlen); break;
    default: rc = vso_work(c, o->task, o->ntask, out, err, errlen);
    }
    if (!rc && (z == 3 || z == 4)) vu_f(out, "{\"bytes\":%llu,\"moved\":%llu}", VU_U(n), VU_U(vso_moved(c)));
    vso_close(c);
    return rc;
}
#endif
