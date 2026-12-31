/* server.c: a folder of Vcol files for those on the list (socks.h). What is said and how files are sent: protocol.c. Every connection has a thread; what it may do is looked up in the list again and again. No name that comes from outside reaches the
 * file system before vso_path has taken it apart, and no text that goes out names the folder. */
#ifdef VCOL_UTILS_INSIDE
#include "../users/ucred.h"

/* ================================================================ 1. the list */

typedef struct { int r, w, u, f, p; char *root; char folder[1025]; char *text; } VsoMay;      /* text: the permissions, when it is a user: r w u f then say what there is at all, and each file is asked for */
static void vso_may_free(VsoMay *m) { free(m->root); free(m->text); m->root = m->text = NULL; }
typedef struct VsoCopy { struct VsoCopy *next; char *path; Vrep *v; } VsoCopy;
/* a file that a client sends. It outlives the connection for ten minutes: the next one goes on with it, or hears that all was done */
typedef struct VsoPart { struct VsoPart *next; char fp[65]; uint8_t id[16]; char *path; VsoTake take; VsoLink *l; int busy, done; uint64_t last; } VsoPart;
#define VSO_PARTS 256
#define VSO_KEEP_MS 600000
struct Wap;                                                           /* the database app over the network: utils/app/host.c */
#define VSO_HANDS 32                                                  /* strangers at once: each one costs a signature */
typedef struct {
    const VsoServe *o;
    char *root;
    int closing;                                                      /* for vso_hear */
    pthread_mutex_t mu; pthread_cond_t gone;
    uint32_t n, hands;                                                /* connections; those that have not proven who they are */
    struct { VsoFd fd; uint64_t since; int on, told; } hand[VSO_HANDS];      /* these: their sockets, open as long as the lock is held and on is 1 */
    VsoCopy *copies; VsoPart *parts; struct Wap *app;                 /* app: made for the first one who asks */
} VsoServer;

static void vso_tell(const VsoServer *s, const char *form, ...) {
    char t[400];
    va_list a;
    if (!s->o->say) return;
    va_start(a, form); vsnprintf(t, sizeof t, form, a); va_end(a);
    s->o->say(s->o->ctx, t);
}
/* the line of this key. VU_E_PERM: there is none. A line that is wrong is an error for everybody: a slip must not let anyone do more than was meant */
static int vso_may(const VsoServer *s, const char *fp, VsoMay *m, char *err, size_t errlen) {
    uint64_t len = 0;
    memset(m, 0, sizeof *m);
    if (s->o->users) {
        VucNow *u = (VucNow *)edit_xcalloc(sizeof *u);
        uint32_t b = 0;
        int rc = vuc_login_key(s->o->users, fp, u, err, errlen);
        if (!rc) rc = vuc_rights(u->permissions, &b, NULL, err, errlen);
        if (!rc && !(b & (RG_ALL | RG_GRANT))) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights yet");
        if (!rc) {
            m->r = m->f = (b & RG_SELECT) != 0; m->w = (b & (RG_ALL | RG_GRANT) & ~(uint32_t)RG_SELECT) != 0; m->u = (b & RG_ALL) == RG_ALL;
            m->text = vu_dup(u->permissions, strlen(u->permissions)); m->root = vu_dup(s->root, strlen(s->root));
        }
        free(u);
        return rc;
    }
#ifndef _WIN32
    V9Stat st;
    if (v9_stat(s->o->list, &st)) return VU_SYS(s->o->list);
    if ((st.st_mode & 022) || (st.st_uid != geteuid() && st.st_uid != 0)) return vu_fail(err, errlen, VU_E_PERM, "%s: others can write to the list, so it is not used (chmod go-w)", s->o->list);
#endif
    char *b = (char *)sf_load(s->o->list, 4u << 20, &len, err, errlen);
    if (!b) { const int c = vu_classify(0, err); return c ? c : VU_E_IO; }      /* never 0: that would let somebody in */
    int rc = VU_E_PERM, line = 0;
    char *t = vu_dup(b, (size_t)len);
    free(b);
    for (char *p = t, *next; p && *p; p = next) {
        char *w[4];
        int n = 0;
        line++;
        if ((next = strchr(p, '\n'))) *next++ = 0;
        p[strcspn(p, "#\r")] = 0;
        while (n < 4 && *(p += strspn(p, " \t"))) { w[n++] = p; p += strcspn(p, " \t"); if (*p) *p++ = 0; }
        if (!n) continue;
        if (n < 2 || n > 3 || strlen(w[0]) != 64 || strspn(w[0], "0123456789abcdef") != 64 || (strspn(w[1], "rwufp") != strlen(w[1]) && strcmp(w[1], "-")) || (n == 3 && strlen(w[2]) > 1024)) {
            rc = vu_fail(err, errlen, VU_E_DATA, "%s, line %d: FINGERPRINT RIGHTS [FOLDER] is wanted, with rights of the letters r w u f p, or -", s->o->list, line);
            break;
        }
        if (rc != VU_E_PERM || strcmp(w[0], fp)) continue;           /* the first line of a key counts; the others are still looked at for mistakes */
        m->r = strchr(w[1], 'r') != NULL; m->w = strchr(w[1], 'w') != NULL; m->u = strchr(w[1], 'u') != NULL; m->f = strchr(w[1], 'f') != NULL; m->p = m->w && strchr(w[1], 'p');      /* programs change rows, so p means nothing without w */
        const char *f = n == 3 && strcmp(w[2], "/") && strcmp(w[2], ".") ? w[2] : "";
        size_t k = strlen(f);
        while (k && f[k - 1] == '/') k--;
        memcpy(m->folder, f, k); m->folder[k] = 0;
        if ((rc = vso_path(s->root, m->folder, k, 1, &m->root, err, errlen))) break;
    }
    if (rc == VU_E_PERM && !err[0]) vu_fail(err, errlen, rc, "this key is not on the list");
    free(t);
    if (rc) vso_may_free(m);
    return rc;
}

/* ================================================================ 2. what can be asked */

typedef struct { VsoServer *s; VsoLink *l; VsoMay may; uint64_t looked; WJBuf in; char who[80]; VsoFile out; VsoPlan plan; int has; char clean[33]; } VsoTalk;      /* has: out is open and plan is what was said about it */
#define VSO_TOLD(rc) vso_no(t, rc, err)
static int vso_no(VsoTalk *t, int code, char *text) {                /* 0: the other side was told and the connection goes on */
    vso_hide(text, t->may.root ? t->may.root : t->s->root);
    vso_hide(text, t->s->root);
    return vso_say_no(t->l, code, *text ? text : vu_error_name(code));
}
static int vso_is_stop(const VsoServer *s) { return __atomic_load_n(&s->closing, __ATOMIC_RELAXED); }

static void vso_entry(WJBuf *o, const char *rel, size_t nrel, const char *name, const char *kind, const V9Stat *st) {
    WJBuf p = {NULL, 0, 0};
    if (nrel) { wjb_put(&p, rel, nrel); vu_s(&p, "/"); }
    vu_s(&p, name);
    vu_s(o, "{\"path\":"); wj_quote(p.p, p.n, 0, o); vu_s(o, ",\"kind\":"); vu_q(o, kind);
    if (st) vu_f(o, ",\"size\":%llu,\"mtime_ms\":%lld", VU_U(st->st_size), (long long)st->st_mtime * 1000);
    vu_s(o, "}");
    free(p.p);
}
/* the database of a file that stands beside one (its log, its programs, its pages); NULL: it is none of those. free it */
static char *vso_base(const char *path) {
    const size_t n = strlen(path);
    char *p = vu_dup(path, n);
    if (n > 6 && p[n - 6] == '.' && !strcmp(p + n - 4, "vcol") && strchr("qdavf", p[n - 5])) { memcpy(p + n - 6, ".vcol", 6); return p; }
    for (char *q = strstr(p, ".vcol"); q; q = strstr(q + 1, ".vcol")) if (q[5] == '.' && !strchr(q, '/') && !strchr(q, '\\')) { q[5] = 0; return p; }
    free(p);
    return NULL;
}
/* the rights of a user on this file, or on anything in this folder. whole (or NULL): on all of it */
static uint32_t vso_rights(const VsoTalk *t, const char *path, int folder, uint32_t *whole) {
    char *at = folder ? NULL : vso_base(path);
    const uint32_t any = rg_text_on(t->may.text, at ? at : path, folder, whole);
    free(at);
    return any;
}
static int vso_sees(const VsoTalk *t, const char *path, int folder) { return !t->may.text || vso_rights(t, path, folder, NULL); }      /* a name that nobody has rights on is not told */
static int vso_on_list(VsoTalk *t, char *err, size_t errlen) {
    char *dir, **name = NULL;
    const char *rel = (const char *)t->in.p;
    size_t nrel = (size_t)t->in.n;
    WJBuf o = {NULL, 0, 0};
    while (nrel && rel[nrel - 1] == '/') nrel--;
    int rc = vso_path(t->may.root, rel, nrel, 1, &dir, err, errlen), some = 0;
    if (!rc && nrel && !vso_sees(t, dir, 1)) { free(dir); rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights there"); }
    if (rc) return VSO_TOLD(rc);
    const int64_t n = vcf_names(dir, &name);
    if (n < 0) { rc = VU_SYS(dir); free(dir); return VSO_TOLD(rc); }
    vu_s(&o, "[");
    for (int64_t k = 0; k < n; k++) {
        char *in = vu_join(dir, "/"), *p = vu_join(in, name[k]);
        const size_t m = strlen(name[k]);
        V9Stat st;
        if (vso_part_ok(name[k], m) && !sys_is_link(p) && !v9_stat(p, &st) && ((V9_ISREG(st.st_mode) && vso_kind_ok(name[k], m)) || V9_ISDIR(st.st_mode)) && vso_sees(t, p, V9_ISDIR(st.st_mode))) {
            if (some++) vu_s(&o, ",");
            vso_entry(&o, rel, nrel, name[k], V9_ISDIR(st.st_mode) ? "folder" : "file", V9_ISDIR(st.st_mode) ? NULL : &st);
        }
        free(in); free(p); free(name[k]);
    }
    vu_s(&o, "]");
    free(name); free(dir);
    rc = o.n > VSO_ANSWER_MOST ? vso_say_no(t->l, VU_E_LIMIT, "too many files in this folder") : vso_say(t->l, VSO_M_YES, 0, o.p, o.n, err, errlen);
    free(o.p);
    return rc;
}
static int vso_on_stat(VsoTalk *t, char *err, size_t errlen) {
    char *path;
    VsoFile f;
    WJBuf o = {NULL, 0, 0};
    uint8_t h[HDR_READ];
    int rc = vso_path(t->may.root, (const char *)t->in.p, (size_t)t->in.n, 0, &path, err, errlen);
    if (!rc && !vso_sees(t, path, 0)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights there");
    if (!rc) rc = vso_file_open(&f, path, 0, err, errlen);
    if (rc) { free(path); return VSO_TOLD(rc); }
    const int base = vdb_is(path), waits = base ? vr_waits(path, err, errlen) : 0;
    const int known = hdr_get(f.fd, h) == 1 && !hdr_vague(h);          /* rows and columns, without opening the file as a table */
    vso_file_close(&f);
    free(path);
    if (waits < 0) return VSO_TOLD(waits);
    vu_s(&o, "{\"path\":"); wj_quote(t->in.p, t->in.n, 0, &o);
    vu_f(&o, ",\"size\":%llu,\"mtime_ms\":%lld", VU_U(f.size), (long long)f.mtime);
    vu_s(&o, base ? ",\"database\":true" : ",\"database\":false"); vu_s(&o, waits ? ",\"waiting\":true" : ",\"waiting\":false");
    if (known) vu_f(&o, ",\"rows\":%llu,\"columns\":%llu", VU_U(hdr_g64(h + VCOL_OFF_ROWS)), VU_U(hdr_g64(h + VCOL_OFF_COLS)));
    vu_s(&o, ",\"etag\":\""); vu_s(&o, f.etag); vu_s(&o, "\"}");
    rc = vso_say(t->l, VSO_M_YES, f.size, o.p, o.n, err, errlen);
    free(o.p);
    return rc;
}
static void vso_out_close(VsoTalk *t) { if (t->has) { vso_file_close(&t->out); vso_plan_free(&t->plan); t->has = 0; } }
/* May this client have or replace a file as it is, byte by byte? Not one with rights of its own (db.h, 7), unless it has all of them: a few rights would be all of them otherwise. The files
 * beside a database count as the database: its programs hold the rights, its log has the last changes */
static int vso_whole(const VsoTalk *t, const char *path, uint32_t need, char *err, size_t errlen) {      /* need: of the permissions of a user, on all of the file */
    char who[72];
    uint32_t whole = 0;
    if (t->may.text && ((void)vso_rights(t, path, 0, &whole), need & ~whole)) return vu_fail(err, errlen, VU_E_PERM, need == RG_SELECT ? "this user may not read all of this file" : "this user may not change all of this file");
    snprintf(who, sizeof who, "key:%.64s", vso_link_peer(t->l));
    int rc = vdb_whole_file(path, who, err, errlen);
    char *at = vso_base(path);
    if (!rc && at) rc = vdb_whole_file(at, who, err, errlen);
    free(at);
    return rc;
}
static int vso_on_give(VsoTalk *t, const uint8_t *want, uint64_t n, char *err, size_t errlen) {
    int net;
    const int rc = vso_give(t->l, &t->out, &t->plan, want, n, &t->s->closing, NULL, &net, err, errlen);
    vso_out_close(t);
    return !rc ? 0 : net ? -1 : VSO_TOLD(rc);
}
static int vso_on_plan(VsoTalk *t, int at_once, char *err, size_t errlen) {
    char *path = NULL;
    V9Stat st;
    VsoTick tick;
    WJBuf o = {NULL, 0, 0};
    vso_out_close(t);
    int rc = vso_path(t->may.root, (const char *)t->in.p, (size_t)t->in.n, 0, &path, err, errlen);
    if (!rc) rc = vso_whole(t, path, RG_SELECT, err, errlen);
    if (!rc) {
        vso_tick_begin(&tick, t->l, v9_stat(path, &st) ? 0 : (uint64_t)st.st_size);
        for (int k = 0; k < 5; k++) {                                 /* its first change alters the prefix of a file: then the plan is made once more, of the new state */
            if ((rc = vso_file_open(&t->out, path, 1, err, errlen))) break;
            if (!(rc = vso_plan_make(t->out.fd, t->out.size, 0, &t->s->closing, &t->plan, err, errlen))) rc = vso_file_read(&t->out, NULL, 0, 0, err, errlen);      /* did it stay the same? */
            if (!rc) break;
            vso_plan_free(&t->plan); vso_file_close(&t->out);
            if (rc != VU_E_CONFLICT) break;
        }
        vso_tick_end(&tick);
    }
    free(path);
    if (rc) return VSO_TOLD(rc);
    t->has = 1;
    at_once = at_once && t->out.size <= VSO_AT_ONCE;
    vso_plan_text(&t->plan, &o);
    rc = vso_say(t->l, VSO_M_YES, (uint64_t)at_once, o.p, o.n, err, errlen);
    free(o.p);
    if (rc || !at_once) return rc;
    const uint32_t all[2] = {0, t->plan.n};
    return vso_on_give(t, (const uint8_t *)all, t->plan.n ? 8 : 0, err, errlen);
}
static int vso_on_want(VsoTalk *t, uint64_t id, char *err, size_t errlen) {
    if (!t->has || memcmp(&id, t->plan.id, 8)) return vso_say_no(t->l, VU_E_CONFLICT, "this plan is not known any more: ask for it again");
    return vso_on_give(t, t->in.p, t->in.n, err, errlen);
}

/* ---- files that come. A part belongs to the thread that made it busy; the list and busy, l, done, last to s->mu */
static void vso_part_cut(VsoServer *s, VsoPart *p) {                  /* s->mu is held */
    VsoPart **q = &s->parts;
    while (*q != p) q = &(*q)->next;
    *q = p->next;
    vso_take_drop(&p->take);
    free(p->path); free(p);
}
static void vso_part_free(VsoServer *s, VsoPart *p) { pthread_mutex_lock(&s->mu); vso_part_cut(s, p); pthread_mutex_unlock(&s->mu); }
static void vso_part_rest(VsoServer *s, VsoPart *p, int done) {       /* it waits for its client */
    pthread_mutex_lock(&s->mu);
    p->busy = 0; p->l = NULL; p->last = sys_mono_ms();
    p->done |= done;
    pthread_mutex_unlock(&s->mu);
}
static void vso_part_clean(VsoServer *s, int all) {
    const uint64_t now = sys_mono_ms();
    pthread_mutex_lock(&s->mu);
    for (VsoPart *p = s->parts, *next; p; p = next) { next = p->next; if (!p->busy && (all || now - p->last > VSO_KEEP_MS)) vso_part_cut(s, p); }
    pthread_mutex_unlock(&s->mu);
}
static int vso_part_take(VsoTalk *t, const uint8_t id[16], const char *path, VsoPart **out, char *err, size_t errlen) {
    VsoServer *s = t->s;
    const char *fp = vso_link_peer(t->l);
    for (int k = 0; k < 1000 && !vso_is_stop(s); k++, v9_sleep_ms(10)) {      /* ten seconds: the thread of a connection that broke may not know it yet */
        VsoPart *p, *old = NULL;
        uint32_t n = 0;
        pthread_mutex_lock(&s->mu);
        for (p = s->parts; p && (strcmp(p->fp, fp) || memcmp(p->id, id, 16)); p = p->next) { n++; if (!p->busy && (!old || p->last < old->last)) old = p; }
        if (p && p->busy) { if (p->l) vso_fd_stop(p->l->fd); p = NULL; pthread_mutex_unlock(&s->mu); continue; }
        if (!p && n >= VSO_PARTS) { if (old) { vso_part_cut(s, old); n--; } }
        if (!p && n < VSO_PARTS) {
            p = (VsoPart *)edit_xcalloc(sizeof *p);
            memcpy(p->fp, fp, 65); memcpy(p->id, id, 16);
            p->path = vu_dup(path, strlen(path)); p->next = s->parts; s->parts = p;
        }
        if (p) { p->busy = 1; p->l = t->l; }
        pthread_mutex_unlock(&s->mu);
        *out = p;
        return p ? VU_OK : vu_fail(err, errlen, VU_E_BUSY, "too many files are being sent here");
    }
    return vu_fail(err, errlen, VU_E_BUSY, "this file is still being taken in by an earlier connection");
}
static int vso_on_send(VsoTalk *t, uint64_t size, char *err, size_t errlen) {
    const uint64_t most = t->s->o->file_most ? t->s->o->file_most : 1ull << 40;
    const uint8_t *q = t->in.p;
    char *path = NULL;
    VsoPart *p = NULL;
    VsoTick tick;
    WJBuf w = {NULL, 0, 0};
    uint8_t id[32];
    uint16_t n = 0;
    int told;
    if (t->in.n >= 19) memcpy(&n, q + 17, 2);
    if (t->in.n < 19ull + n + VSO_PLAN_HEAD) return vso_say_no(t->l, VU_E_ARG, "invalid question");
    const int mode = q[16] == '1' ? VU_REPLACE : VU_CREATE;
    const uint8_t *text = q + 19 + n;
    const uint64_t ntext = t->in.n - 19 - n;
    int rc = vso_path(t->may.root, (const char *)q + 19, n, 0, &path, err, errlen);
    if (!rc && size > most) rc = vu_fail(err, errlen, VU_E_LIMIT, "files of more than %llu bytes are not taken here", VU_U(most));
    if (!rc) rc = vso_whole(t, path, RG_ALL, err, errlen);
    if (!rc) rc = vso_part_take(t, q, path, &p, err, errlen);
    if (rc) { free(path); return VSO_TOLD(rc); }
    sha256(text, ntext, id);
    if (strcmp(p->path, path) || (p->take.have && memcmp(p->take.plan.id, id, 32))) rc = vu_fail(err, errlen, VU_E_ARG, "this number belongs to another file");
    else if (p->done) { vso_part_rest(t->s, p, 1); free(path); return vso_say(t->l, VSO_M_YES, 1, NULL, 0, err, errlen); }
    else if (!p->take.have && !(rc = vso_target_ok(path, mode, err, errlen)) && !(rc = vso_take_begin(&p->take, path, text, ntext, err, errlen))) {
        if (p->take.plan.size != size) rc = vu_fail(err, errlen, VU_E_ARG, "the plan is one of another file");
        else if (t->may.r && vu_exists(path) > 0) {                   /* only for those who may read: what is not asked for tells what is there */
            vso_tick_begin(&tick, t->l, size);
            vso_take_base(&p->take, path, &t->s->closing);
            vso_tick_end(&tick);
        }
    }
    if (rc) { vso_part_free(t->s, p); free(path); return VSO_TOLD(rc); }
    const uint64_t before = p->take.moved;
    vso_take_want(&p->take, &w);
    rc = vso_say(t->l, VSO_M_YES, 0, w.p, w.n, err, errlen);
    free(w.p);
    if (!rc) rc = vso_take_hear(&p->take, t->l, 0, &t->in, &t->s->closing, &told, err, errlen);
    if (rc) {                                                         /* what is still on its way cannot be told from questions: the connection ends */
        if (rc == VU_E_IO) vso_part_rest(t->s, p, 0); else vso_part_free(t->s, p);
        (void)VSO_TOLD(rc);
        free(path);
        return -1;
    }
    const uint64_t moved = p->take.moved - before;
    vso_tick_begin(&tick, t->l, size);
    if (!(rc = vso_target_ok(path, mode, err, errlen)) && !(rc = vso_whole(t, path, RG_ALL, err, errlen))) rc = vso_take_end(&p->take, mode, 1, err, errlen);
    vso_tick_end(&tick);
    free(path);
    if (rc) { vso_part_free(t->s, p); return VSO_TOLD(rc); }
    vso_part_rest(t->s, p, 1);
    vso_tell(t->s, "%s: a file has come, %llu bytes, %llu of them over the network", t->who, VU_U(size), VU_U(moved));
    return vso_say(t->l, VSO_M_YES, 0, NULL, 0, err, errlen);
}
/* a: from where; in: 4 bytes how many, 32 of the etag, the name. Nothing is kept from one question to the next */
static int vso_on_read(VsoTalk *t, uint64_t off, char *err, size_t errlen) {
    char *path = NULL;
    VsoFile f;
    uint32_t n;
    if (t->in.n < 37) return vso_say_no(t->l, VU_E_ARG, "invalid question");
    memcpy(&n, t->in.p, 4);
    int rc = n > VSO_READ_MOST ? vu_fail(err, errlen, VU_E_LIMIT, "too much at once") : vso_path(t->may.root, (const char *)t->in.p + 36, (size_t)t->in.n - 36, 0, &path, err, errlen);
    if (!rc) rc = vso_whole(t, path, RG_SELECT, err, errlen);
    if (!rc) rc = vso_file_open(&f, path, 0, err, errlen);
    if (!rc && strcmp(f.etag, t->clean)) {                            /* asked once for every state of the file */
        char no[300];
        if (cln_waits(path, no, sizeof no) == 1) { rc = vu_fail(err, errlen, VU_E_BUSY, "deleted or replaced values are still in the bytes of this file. They go when it is left alone for a while; get sends it without them"); vso_file_close(&f); }
        else memcpy(t->clean, f.etag, 33);
    }
    free(path);
    if (rc) return VSO_TOLD(rc);
    uint8_t *b = (uint8_t *)edit_xmalloc(n);
    if (memcmp(t->in.p + 4, f.etag, 32)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the file was changed since it was opened: open it again");
    else rc = vso_file_read(&f, b, n, off, err, errlen);
    rc = rc ? VSO_TOLD(rc) : vso_say(t->l, VSO_M_DATA, off, b, n, err, errlen);
    free(b);
    vso_file_close(&f);
    return rc;
}
/* what a task may be, and what it needs. to: "to" is a file, not a name of a column. Everything that is not here (import, export, sign, archive, family, net) names files or keys in ways of its own */
static const struct { const char *op; int w, to; } vso_ops[] = {
    {"sql", 0, 0}, {"doc", 0, 0}, {"read", 0, 0}, {"count", 0, 0}, {"stat", 0, 0}, {"versions", 0, 0}, {"check", 0, 0}, {"verify", 0, 0}, {"digest", 0, 0},
    {"step", 0, 0}, {"blocks", 0, 0}, {"key", 1, 0}, {"write", 1, 0}, {"append", 1, 0}, {"upsert", 1, 0}, {"delete", 1, 0}, {"drop_columns", 1, 0}, {"rename_column", 1, 0}, {"compact", 1, 0}, {"clean", 1, 0}, {"restore", 1, 0},
    {"drop_versions", 1, 0}, {"fec_add", 1, 0}, {"fec_repair", 1, 0}, {"copy", 1, 1}, {"backup", 1, 1}
};
/* the task with the names of this machine. What is put behind counts, because of two options with one name the last one does (ov_get) */
static int vso_task(const VsoTalk *t, WJBuf *o, char *err, size_t errlen) {
    WJDoc d;
    char *path = NULL, *to = NULL;
    int rc = VU_OK, k = 0, own;
    const int nops = (int)(sizeof vso_ops / sizeof *vso_ops);
    wj_init(&d);
    const int64_t x = wj_parse(&d, t->in.p, t->in.n), op = x < 0 ? -1 : ov_get(&d, x, "op"), p = x < 0 ? -1 : ov_get(&d, x, "path"), q = x < 0 ? -1 : ov_get(&d, x, "to");
    while (k < nops && !(op >= 0 && ov_is(&d, op, vso_ops[k].op))) k++;
    own = k < nops && (!strcmp(vso_ops[k].op, "sql") || !strcmp(vso_ops[k].op, "doc") || !strcmp(vso_ops[k].op, "blocks") || !strcmp(vso_ops[k].op, "key") || !strcmp(vso_ops[k].op, "step"));      /* those five ask for the rights themselves */
    if (x < 0 || d.node[x].t != WJ_OBJ) rc = vu_fail(err, errlen, VU_E_ARG, "a task is a JSON object");
    else if (k == nops) rc = vu_fail(err, errlen, VU_E_PERM, "this is no task that can be asked for over the network");
    else if (own && t->may.text) {}
    else if (vso_ops[k].w && !t->may.w) rc = vu_fail(err, errlen, VU_E_PERM, "this key may not change anything here");
    else if (!vso_ops[k].w && !t->may.r) rc = vu_fail(err, errlen, VU_E_PERM, "this key may not read here");
    if (rc) {}
    else if (p < 0 || d.node[p].t != WJ_STR) rc = vu_fail(err, errlen, VU_E_ARG, "'path' is not given");
    else if (vso_ops[k].to && (q < 0 || d.node[q].t != WJ_STR)) rc = vu_fail(err, errlen, VU_E_ARG, "'to' is not given");
    if (!rc) rc = vso_path(t->may.root, (const char *)d.text + d.node[p].v.s.a, (size_t)d.node[p].v.s.b, 0, &path, err, errlen);
    if (!rc && vso_ops[k].to) rc = vso_path(t->may.root, (const char *)d.text + d.node[q].v.s.a, (size_t)d.node[q].v.s.b, 0, &to, err, errlen);
    if (!rc && !own) rc = vso_whole(t, path, vso_ops[k].w && !vso_ops[k].to ? RG_ALL : RG_SELECT, err, errlen);
    if (!rc && own && !vso_sees(t, path, 0)) rc = vu_fail(err, errlen, VU_E_PERM, "this user has no rights there");
    if (!rc && to) rc = vso_whole(t, to, RG_ALL, err, errlen);
    if (!rc && to && vu_exists(to) > 0) rc = vso_target_ok(to, VU_REPLACE, err, errlen);      /* whether it may be replaced at all is for the task to say */
    if (!rc) {
        WJBuf all = {NULL, 0, 0};
        wj_dump(&d, (uint64_t)x, 0, &all);                           /* {..}, without anything around it */
        wjb_put(o, all.p, all.n - 1);
        vu_s(o, ",\"path\":"); wj_quote((const uint8_t *)path, strlen(path), 0, o);
        if (to) { vu_s(o, ",\"to\":"); wj_quote((const uint8_t *)to, strlen(to), 0, o); }
        if (strcmp(vso_ops[k].op, "rename_column")) vu_s(o, ",\"from\":null");
        vu_f(o, ",\"password\":null,\"next\":false,\"first\":false,\"priority\":0,\"as\":\"key:%.64s\",\"guard\":%d", vso_link_peer(t->l), t->may.w ? 1 : 3);
        if (own && t->may.text) { vu_s(o, ",\"cap\":"); vu_q(o, t->may.text); }
        vu_s(o, "}");
        free(all.p);
    }
    free(path); free(to);
    wj_free(&d);
    return rc;
}
static int vso_on_work(VsoTalk *t, char *err, size_t errlen) {
    WJBuf q = {NULL, 0, 0}, o = {NULL, 0, 0};
    char ask[64], no[300];
    unsigned long long id = 0;
    int rc = vso_task(t, &q, err, errlen);
    if (!rc && !(rc = vcol_port_work(VCOL_WORK_START, (const char *)q.p, q.n, &o, err, errlen))) {
        wjb_put(&o, "", 1);
        if (sscanf((const char *)o.p, "{\"task\":%llu", &id) != 1) rc = vu_fail(err, errlen, VU_E_OTHER, "the task has no number");
    }
    free(q.p);
    for (int k = 1, quiet = 0; !rc; k++) {                           /* every ten seconds a sign of life, and each second how far it is, when that is known. Whoever has gone needs no answer: what only reads is ended, a change that has begun is finished */
        const int n = snprintf(ask, sizeof ask, "{\"task\":%llu,\"ms\":1000}", id);
        o.n = 0;
        if ((rc = vcol_port_work(VCOL_WORK_WAIT, ask, (uint64_t)n, &o, err, errlen))) break;
        wjb_put(&o, "", 1);
        o.n--;
        const char *over = strstr((const char *)o.p, "\"over\":");      /* in front of every text of the task */
        if (!over || strncmp(over, "\"over\":false", 12)) break;
        const char *far = strstr((const char *)o.p, "\"far\":");
        if (!far && ++quiet % 10) continue;
        if (vso_say(t->l, VSO_M_WAIT, far ? VSO_FAR | strtoul(far + 6, NULL, 10) : (uint64_t)k, NULL, 0, no, sizeof no)) {
            const int m = snprintf(ask, sizeof ask, "{\"task\":%llu}", id);
            (void)vcol_port_work(VCOL_WORK_CANCEL, ask, (uint64_t)m, NULL, no, sizeof no);
            (void)vcol_port_work(VCOL_WORK_FORGET, ask, (uint64_t)m, NULL, no, sizeof no);
            free(o.p);
            return -1;
        }
    }
    if (rc) { free(o.p); return VSO_TOLD(rc); }
    const char *ok = strstr((const char *)o.p, "\"ok\":");
    if (ok && !strncmp(ok, "\"ok\":false", 10)) { vso_hide((char *)o.p, t->may.root); vso_hide((char *)o.p, t->s->root); o.n = strlen((const char *)o.p); }
    rc = o.n > VSO_ANSWER_MOST ? vso_say_no(t->l, VU_E_LIMIT, "the result is too long: ask for fewer rows, or get the file") : vso_say(t->l, VSO_M_YES, 0, o.p, o.n, err, errlen);
    free(o.p);
    return rc;
}
static Vrep *vso_copy_of(VsoServer *s, const char *path, char *err, size_t errlen, int *rc) {      /* one for all that follow this file; it stays open until the server ends */
    VsoCopy *c;
    Vrep *v = NULL;
    pthread_mutex_lock(&s->mu);
    for (c = s->copies; c && strcmp(c->path, path); c = c->next) {}
    if (c) v = c->v;
    else if (vso_is_stop(s)) *rc = vu_fail(err, errlen, VU_E_BUSY, "the server ends");
    else if (!(*rc = vrep_open(path, NULL, &v, err, errlen))) {
        c = (VsoCopy *)edit_xcalloc(sizeof *c);
        c->path = vu_dup(path, strlen(path)); c->v = v; c->next = s->copies; s->copies = c;
    }
    pthread_mutex_unlock(&s->mu);
    return v;
}
static int64_t vso_copy_read(void *ctx, void *p, size_t n) { VsoTalk *t = (VsoTalk *)ctx; return vso_is_stop(t->s) ? VSO_CLOSED : vso_link_read(t->l, p, n); }
static int64_t vso_copy_write(void *ctx, const void *p, size_t n) { return vso_link_write(((VsoTalk *)ctx)->l, p, n); }
static int vso_on_follow(VsoTalk *t, char *err, size_t errlen) {     /* the connection belongs to the copy from here on */
    char *path = NULL;
    int rc = vso_path(t->may.root, (const char *)t->in.p, (size_t)t->in.n, 0, &path, err, errlen);
    if (!rc) rc = vso_whole(t, path, RG_SELECT, err, errlen);
    Vrep *v = rc ? NULL : vso_copy_of(t->s, path, err, errlen, &rc);
    free(path);
    if (!v) return VSO_TOLD(rc);
    if (vso_say(t->l, VSO_M_YES, 0, NULL, 0, err, errlen)) return -1;
    VrepIo io;
    memset(&io, 0, sizeof io);
    io.read = vso_copy_read; io.write = vso_copy_write; io.ctx = t; io.trusted = 1;      /* encrypted, and its key is on the list with f */
    vso_tell(t->s, "%s: a copy follows", t->who);
    if ((rc = vrep_serve(v, &io, err, errlen))) { vso_hide(err, t->s->root); vso_tell(t->s, "%s: the copy: %s", t->who, err); }
    return -1;
}

static int wap_host(VsoTalk *t, uint64_t version, char *err, size_t errlen);
static void wap_host_clean(struct Wap *a);
static void wap_host_stop(struct Wap *a);
static void wap_notes_settle(void);
static void wap_host_end(struct Wap *a);

/* ================================================================ 3. connections */

static void vso_greet(VsoTalk *t, char *err, size_t errlen) {
    WJBuf o = {NULL, 0, 0};
    vu_f(&o, "{\"rights\":\"%s%s%s%s%s\",\"folder\":", t->may.r ? "r" : "", t->may.w ? "w" : "", t->may.u ? "u" : "", t->may.f ? "f" : "", t->may.p ? "p" : "");
    wj_quote((const uint8_t *)t->may.folder, strlen(t->may.folder), 0, &o); vu_s(&o, "}");
    (void)vso_say(t->l, VSO_M_YES, 0, o.p, o.n, err, errlen);
    free(o.p);
}
static void vso_talk(VsoTalk *t) {
    char err[512] = "";
    VsoMsg m;
    int rc = vso_may(t->s, vso_link_peer(t->l), &t->may, err, sizeof err);
    if (rc) {                                                        /* what is wrong with the list is for the owner of the server only */
        vso_tell(t->s, "%s: key %.16s.. is not let in: %s", t->who, vso_link_peer(t->l), err);
        (void)vso_say_no(t->l, VU_E_PERM, "this server does not let this key in");
        return;
    }
    vso_tell(t->s, "%s: key %.16s.. has come", t->who, vso_link_peer(t->l));
    vso_greet(t, err, sizeof err);
    t->looked = sys_mono_ms();
    for (;;) {
        err[0] = 0;
        /* a question may be a task of 64 MiB; ten minutes without one are enough */
        if (vso_hear(t->l, &m, &t->in, VSO_TEXT_MOST, 600000, &t->s->closing, err, sizeof err)) break;
        if (sys_mono_ms() - t->looked >= 2000) {
            VsoMay now;
            if (vso_may(t->s, vso_link_peer(t->l), &now, err, sizeof err)) { (void)vso_say_no(t->l, VU_E_PERM, "this server does not let this key in any more"); break; }
            vso_may_free(&t->may);
            t->may = now; t->looked = sys_mono_ms();
        }
        const int needs = m.kind == VSO_M_PING || m.kind == VSO_M_WORK ? 1 : m.kind == VSO_M_SEND ? t->may.u : m.kind == VSO_M_FOLLOW ? t->may.f : t->may.r;
        if (!needs) { if (vso_say_no(t->l, VU_E_PERM, "this key may not do that here")) break; continue; }
        switch (m.kind) {
        case VSO_M_PING: rc = vso_say(t->l, VSO_M_YES, m.a, NULL, 0, err, sizeof err); break;
        case VSO_M_LIST: rc = vso_on_list(t, err, sizeof err); break;
        case VSO_M_STAT: rc = vso_on_stat(t, err, sizeof err); break;
        case VSO_M_PLAN: rc = vso_on_plan(t, m.a == 1, err, sizeof err); break;
        case VSO_M_WANT: rc = vso_on_want(t, m.a, err, sizeof err); break;
        case VSO_M_READ: rc = vso_on_read(t, m.a, err, sizeof err); break;
        case VSO_M_SEND: rc = vso_on_send(t, m.a, err, sizeof err); break;
        case VSO_M_WORK: rc = vso_on_work(t, err, sizeof err); break;
        case VSO_M_FOLLOW: rc = vso_on_follow(t, err, sizeof err); break;
        case VSO_M_APP: rc = wap_host(t, m.a, err, sizeof err); break;
        default: rc = vso_say_no(t->l, VU_E_UNSUPPORTED, "this server does not know that");
        }
        if (rc) break;
    }
    vso_tell(t->s, "%s has gone", t->who);
}
typedef struct { VsoServer *s; VsoFd fd; uint32_t hand; char who[80]; } VsoCome;
/* all hands are taken, the lock is held: the stranger that is here for the longest time goes, so that silent ones keep nobody out. It gets a second, which is enough for a slow line */
static void vso_make_room(VsoServer *s) {
    for (int turn = 0; turn < 60 && s->hands >= VSO_HANDS && !__atomic_load_n(s->o->stop, __ATOMIC_RELAXED); turn++) {
        const uint64_t now = sys_mono_ms();
        int old = -1, going = 0;
        for (int k = 0; k < VSO_HANDS; k++) {
            if (s->hand[k].on && s->hand[k].told) going = 1;
            else if (s->hand[k].on && (old < 0 || s->hand[k].since < s->hand[old].since)) old = k;
        }
        if (!going && old >= 0 && now - s->hand[old].since >= 1000) { s->hand[old].told = 1; vso_fd_stop(s->hand[old].fd); }
        pthread_mutex_unlock(&s->mu);
        v9_sleep_ms(20);
        pthread_mutex_lock(&s->mu);
    }
}
static void *vso_thread(void *x) {
    VsoCome c = *(VsoCome *)x;
    VsoServer *s = c.s;
    char err[512] = "";
    VsoTalk t;
    free(x);
    memset(&t, 0, sizeof t);
    t.s = s;
    memcpy(t.who, c.who, sizeof t.who);
    t.l = vso_link_new(c.fd);
    const int bad = t.l ? vso_begin(t.l, s->o->key, NULL, sys_mono_ms() + 10000, err, sizeof err) : -1;
    pthread_mutex_lock(&s->mu);
    const int told = s->hand[c.hand].told;                           /* the socket is cut: also when the last step was just done */
    s->hands--; s->hand[c.hand].on = 0;
    pthread_mutex_unlock(&s->mu);
    if (told) vso_tell(s, "%s was turned away: it did not say who it is, and others wait or the server ends", t.who);
    else if (bad) vso_tell(s, "%s was turned away: %s", t.who, *err ? err : "no memory"); else vso_talk(&t);
    vso_out_close(&t);
    vso_link_close(t.l);
    vso_may_free(&t.may); free(t.in.p);
    OPENSSL_thread_stop();
    pthread_mutex_lock(&s->mu);
    s->n--;
    pthread_cond_broadcast(&s->gone);
    pthread_mutex_unlock(&s->mu);
    return NULL;
}
int vso_serve(const VsoServe *o, char *err, size_t errlen) {
    VU_ERR;
    VsoServer s;
    VsoMay m;
    VsoFd fd[VSO_LISTENS];
    V9Stat st;
    char full[PATH_MAX];
    uint32_t n = 0;
    int rc;
    memset(&s, 0, sizeof s);
    if (!o || !o->folder || !o->key || (!o->list && !o->users) || !o->stop) return vu_fail(err, errlen, VU_E_ARG, "a server needs a folder, a private key, the list of those it lets in, and a way to stop it");
    if (o->key->kind != VSL_PRIVATE) return vu_fail(err, errlen, VU_E_ARG, "a server needs a private key (vcol keygen NAME --pq)");
    if (!v9_realpath(o->folder, full) || v9_stat(full, &st)) return VU_SYS(o->folder);
    if (!V9_ISDIR(st.st_mode)) return vu_fail(err, errlen, VU_E_ARG, "%s: not a folder", o->folder);
#ifdef _WIN32
    for (char *p = full; *p; p++) if (*p == '\\') *p = '/';
#endif
    for (size_t k = strlen(full); k > 1 && full[k - 1] == '/'; k--) full[k - 1] = 0;
    if (!strcmp(full, "/")) return vu_fail(err, errlen, VU_E_ARG, "the whole disk is not served: name a folder");
    s.o = o; s.root = full;
    if (!o->users) {
        rc = vso_may(&s, "", &m, err, errlen);                       /* mistakes in the list are told now, not when somebody comes */
        if (rc != VU_E_PERM || strcmp(err, "this key is not on the list")) return rc ? rc : VU_E_DATA;
    }
    err[0] = 0;
    if ((rc = vso_tcp_listen(o->address ? o->address : VSO_HERE, fd, &n, err, errlen))) return rc;
    pthread_mutex_init(&s.mu, NULL); pthread_cond_init(&s.gone, NULL);
    wap_notes_settle();                                              /* before anybody opens a file: what was being done when it ended the last time? */
    vso_tell(&s, "ready at %s, key %s", o->address ? o->address : VSO_HERE, o->key->hex);
    while (!__atomic_load_n(o->stop, __ATOMIC_RELAXED)) {
        VsoPoll p[VSO_LISTENS];
        memset(p, 0, sizeof p);
        for (uint32_t k = 0; k < n; k++) { p[k].fd = fd[k]; p[k].events = POLLIN; }
        vso_part_clean(&s, 0);
        pthread_mutex_lock(&s.mu); struct Wap *const app = s.app; pthread_mutex_unlock(&s.mu);
        wap_host_clean(app);
        if (vso_poll(p, n, 500) <= 0) continue;
        for (uint32_t k = 0; k < n; k++) {
            char who[80];
            if (!p[k].revents) continue;
            const VsoFd c = vso_tcp_accept(fd[k], who);
            if (c == VSO_NOFD) { if (!vso_again()) v9_sleep_ms(50); continue; }      /* no more handles: a pause, not a loop at full speed */
            VsoCome *x = (VsoCome *)calloc(1, sizeof *x);
            pthread_t th;
            pthread_mutex_lock(&s.mu);
            if (s.hands >= VSO_HANDS) vso_make_room(&s);
            int full_up = !x || s.n >= (o->most ? o->most : 256) || s.hands >= VSO_HANDS;
            if (!full_up) {
                while (s.hand[x->hand].on) x->hand++;                 /* fewer than VSO_HANDS are taken */
                s.hand[x->hand].on = 1; s.hand[x->hand].told = 0; s.hand[x->hand].fd = c; s.hand[x->hand].since = sys_mono_ms();
                s.n++; s.hands++;
            }
            pthread_mutex_unlock(&s.mu);
            if (!full_up) {
                x->s = &s; x->fd = c; memcpy(x->who, who, sizeof who);
                if (pthread_create(&th, NULL, vso_thread, x)) { pthread_mutex_lock(&s.mu); s.n--; s.hands--; s.hand[x->hand].on = 0; pthread_mutex_unlock(&s.mu); full_up = 1; }
                else pthread_detach(th);
            }
            if (full_up) { vso_tell(&s, "%s was turned away: too many connections", who); vso_fd_close(c); free(x); }
        }
    }
    for (uint32_t k = 0; k < n; k++) vso_fd_close(fd[k]);
    __atomic_store_n(&s.closing, 1, __ATOMIC_RELAXED);
    pthread_mutex_lock(&s.mu);
    wap_host_stop(s.app);
    for (int k = 0; k < VSO_HANDS; k++) if (s.hand[k].on && !s.hand[k].told) { s.hand[k].told = 1; vso_fd_stop(s.hand[k].fd); }      /* nobody waits for a stranger */
    while (s.n) pthread_cond_wait(&s.gone, &s.mu);                   /* also those that follow: vso_copy_read ends them within a second */
    pthread_mutex_unlock(&s.mu);
    for (VsoCopy *c = s.copies, *next; c; c = next) { next = c->next; vrep_close(c->v); free(c->path); free(c); }      /* nobody uses them any more */
    vso_part_clean(&s, 1);
    wap_host_end(s.app);
    pthread_cond_destroy(&s.gone); pthread_mutex_destroy(&s.mu);
    return VU_OK;
}
#undef VSO_TOLD
#endif
