/* archive.c: part of vcol.c, which includes it behind porting/tools/logs/logs.c (lp_) and before workers/workport.c, whose task "archive" calls ap_do. See archive.h */
#include "archive.h"

enum { AP_PACK = 1, AP_UNPACK, AP_LIST, AP_STAT, AP_FIND, AP_GREP, AP_READ, AP_PUT, AP_REMOVE, AP_MOVE, AP_INFO, AP_TEST, AP_CLEAN, AP_REPACK, AP_IS, AP_OPEN, AP_REFRESH, AP_BEGIN, AP_COMMIT, AP_ROLLBACK, AP_CLOSE };
/* need: P path and no handle, H a handle, f from, t to, n name, N names, p pattern, x text; w: it changes the archive */
typedef struct { const char *name; int what; const char *need; } ApOp;
static const ApOp ap_ops[] = {
    {"pack", AP_PACK, "Pfw"}, {"unpack", AP_UNPACK, "t"}, {"list", AP_LIST, ""}, {"stat", AP_STAT, "n"}, {"find", AP_FIND, "p"}, {"grep", AP_GREP, "x"}, {"read", AP_READ, "n"},
    {"put", AP_PUT, "w"}, {"remove", AP_REMOVE, "Nw"}, {"move", AP_MOVE, "ftw"}, {"info", AP_INFO, ""}, {"test", AP_TEST, ""}, {"clean", AP_CLEAN, "w"}, {"repack", AP_REPACK, "Pw"},
    {"is", AP_IS, "P"}, {"open", AP_OPEN, "P"}, {"refresh", AP_REFRESH, "H"}, {"begin", AP_BEGIN, "H"}, {"commit", AP_COMMIT, "H"}, {"rollback", AP_ROLLBACK, "H"}, {"close", AP_CLOSE, "H"}
};
#define AP_ITEM " name from text data64 kind mode mtime_ms only_if "
#define AP_NAMES " do path handle to names items pattern write threads cores group owners xattr sha256 keep_packed lepton max_total max_file max_files max_memory purge_now idle_ms wait_ms cache " \
    "depth start count nocase binary most replace links_out restore setuid flat untrusted seal_keys seal_password need_seal min_seal" AP_ITEM

/* ================================================================ open archives, by number: one that was closed is an error and no crash */

/* an archive from somebody else ("untrusted"): there is nothing open between two calls, each starts a locked process (vac_boxed) that looks at the seal again. own: these texts are ours */
typedef struct { char *path, **keys, *password, by[65]; uint32_t nkeys; int need, own; uint64_t least; } ApBox;
static void ap_box_free(ApBox *x) {
    if (!x) return;
    if (x->own) {
        for (uint32_t k = 0; k < x->nkeys; k++) free(x->keys[k]);
        if (x->password) { OPENSSL_cleanse(x->password, strlen(x->password)); free(x->password); }
        free(x->path);
    }
    free(x->keys); free(x);
}
typedef struct ApOpen { uint64_t id; struct ApOpen *next; Vac *a; ApBox *box; pthread_mutex_t one; uint32_t refs; } ApOpen;      /* one: the call that uses it; a and box NULL: closed */
static struct { pthread_mutex_t lock; ApOpen *all; uint64_t last; } ap = {PTHREAD_MUTEX_INITIALIZER, NULL, 0};

static void ap_drop(ApOpen *h) {                                     /* a use that ends */
    pthread_mutex_lock(&ap.lock);
    const int last = !--h->refs;
    pthread_mutex_unlock(&ap.lock);
    if (last) { pthread_mutex_destroy(&h->one); free(h); }
}
static ApOpen *ap_take(uint64_t id) {                                /* waits for the call that uses it. ap_give */
    pthread_mutex_lock(&ap.lock);
    ApOpen *h = ap.all;
    while (h && h->id != id) h = h->next;
    if (h) h->refs++;
    pthread_mutex_unlock(&ap.lock);
    if (!h) return NULL;
    pthread_mutex_lock(&h->one);
    if (h->a || h->box) return h;
    pthread_mutex_unlock(&h->one);
    ap_drop(h);
    return NULL;
}
static void ap_give(ApOpen *h) { pthread_mutex_unlock(&h->one); ap_drop(h); }
static int ap_shut(ApOpen *h, char *err, size_t errlen) {            /* h is taken and stays so */
    pthread_mutex_lock(&ap.lock);
    ApOpen **p = &ap.all;
    while (*p && *p != h) p = &(*p)->next;
    if (*p) { *p = h->next; h->refs--; }                             /* that of the list; the caller has one */
    pthread_mutex_unlock(&ap.lock);
    Vac *a = h->a;
    h->a = NULL;
    if (h->box) { ap_box_free(h->box); h->box = NULL; return VU_OK; }
    return vac_close(a, err, errlen);
}
/* the end of the program: removed bytes leave the files. One that is in use is left as it is */
static void ap_end(void) {
    for (;;) {
        pthread_mutex_lock(&ap.lock);
        ApOpen *h = ap.all;
        while (h && pthread_mutex_trylock(&h->one)) h = h->next;
        if (h) h->refs++;
        pthread_mutex_unlock(&ap.lock);
        if (!h) return;
        char e[300];
        if (ap_shut(h, e, sizeof e)) vcol_log_emit(VCOL_LVL_WARN, VCOL_SUB_PORT, __FILE__, __LINE__, __func__, "an archive could not be closed: %s", e);
        ap_give(h);
    }
}
#ifndef _WIN32
static void ap_forked(void) { pthread_mutex_init(&ap.lock, NULL); ap.all = NULL; }      /* they are those of the parent, with its threads */
#endif
static void ap_first(void) {
#ifndef _WIN32
    pthread_atfork(NULL, NULL, ap_forked);
#endif
    vos_at_end(ap_end);
}
static uint64_t ap_keep(Vac *a, ApBox *box) {                       /* one of them */
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, ap_first);                                   /* after vac_open: so it runs before the end of the database files */
    ApOpen *h = (ApOpen *)edit_xcalloc(sizeof *h);
    pthread_mutex_init(&h->one, NULL);
    h->a = a; h->box = box; h->refs = 1;
    pthread_mutex_lock(&ap.lock);
    const uint64_t id = h->id = ++ap.last;
    h->next = ap.all; ap.all = h;
    pthread_mutex_unlock(&ap.lock);
    return id;
}

/* ================================================================ results as JSON */

static void ap_n(WJBuf *b, const char *key, uint64_t v) { vu_f(b, "\"%s\":%llu", key, VU_U(v)); }
static void ap_i(WJBuf *b, const char *key, int64_t v) { vu_f(b, "\"%s\":%lld", key, (long long)v); }
static void ap_s(WJBuf *b, const char *key, const void *p, uint64_t n) {      /* bytes that are no text: "key":null,"key64":".." */
    vu_f(b, "\"%s\":", key);
    if (!p) { vu_s(b, "null"); return; }
    if (wj_utf8((const uint8_t *)p, n)) { wj_quote((const uint8_t *)p, n, 0, b); return; }
    vu_f(b, "null,\"%s64\":", key);
    b64((const uint8_t *)p, n, b);
}
static void ap_entry(WJBuf *b, const VacEntry *e) {
    static const char *const kinds[] = {"other", "file", "folder", "symlink", "hardlink"};
    vu_s(b, "{"); ap_s(b, "path", e->path, strlen(e->path));
    vu_f(b, ",\"kind\":\"%s\",", kinds[e->kind >= VAC_FILE && e->kind <= VAC_HARDLINK ? e->kind : 0]);
    ap_n(b, "size", e->size); vu_s(b, ","); ap_n(b, "mode", e->mode); vu_s(b, ","); ap_i(b, "mtime_ms", e->mtime / 1000000 - (e->mtime % 1000000 < 0)); vu_s(b, ",");
    ap_n(b, "content", e->content); vu_s(b, ","); ap_s(b, "target", e->target, e->target ? strlen(e->target) : 0);
    if (e->uid >= 0) { vu_s(b, ","); ap_i(b, "uid", e->uid); }
    if (e->gid >= 0) { vu_s(b, ","); ap_i(b, "gid", e->gid); }
    vu_s(b, "}");
}
static void ap_info(WJBuf *b, const VacInfo *i) {                    /* without the last brace */
    static const char *const key[] = {"files", "folders", "contents", "groups", "bytes", "size", "index", "dead", "above"};
    const uint64_t v[] = {i->files, i->folders, i->contents, i->groups, i->bytes, i->size, i->index, i->dead, i->above};
    for (size_t k = 0; k < sizeof v / sizeof *v; k++) { vu_s(b, k ? "," : "{"); ap_n(b, key[k], v[k]); }
    vu_s(b, i->encrypted ? ",\"encrypted\":true" : ",\"encrypted\":false");
}
static void ap_report(WJBuf *b, const VacReport *r) {
    vu_s(b, "{"); ap_n(b, "files", r->files); vu_s(b, ","); ap_n(b, "bytes", r->bytes); vu_s(b, ","); ap_n(b, "packed", r->packed); vu_s(b, ",\"notes\":[");
    for (uint64_t k = 0; k < r->n; k++) {
        const VacNote *t = &r->note[k];
        const char *path = t->path ? t->path : "", *text = t->text ? t->text : "";
        vu_s(b, k ? ",{" : "{"); ap_s(b, "path", path, strlen(path)); vu_s(b, ","); ap_i(b, "code", t->code);
        vu_s(b, ",\"name\":"); vu_q(b, vu_error_name(t->code)); vu_s(b, ","); ap_s(b, "error", text, strlen(text)); vu_s(b, "}");
    }
    vu_s(b, "]}");
}
typedef struct { WJBuf *b; uint64_t n, most; const volatile int *stop; } ApList;      /* most 0: all of them */
static int ap_see(void *who, const VacEntry *e) {
    ApList *l = (ApList *)who;
    if (l->n++) vu_s(l->b, ",");
    ap_entry(l->b, e);
    return (l->most && l->n >= l->most) || v9_told(l->stop);
}
static int ap_hit(void *who, const VacHit *h) {
    ApList *l = (ApList *)who;
    vu_s(l->b, l->n++ ? ",{" : "{"); ap_s(l->b, "path", h->path, strlen(h->path)); vu_s(l->b, ","); ap_n(l->b, "line", h->line); vu_s(l->b, ","); ap_n(l->b, "at", h->at);
    vu_s(l->b, ","); ap_s(l->b, "text", h->len ? h->text : "", h->len); vu_s(l->b, "}");
    return (l->most && l->n >= l->most) || v9_told(l->stop);
}
static int ap_sink(void *who, const uint8_t *p, uint64_t n) {        /* most: bytes that may come */
    ApList *l = (ApList *)who;
    if (n > l->most - l->n || v9_told(l->stop)) return 1;
    wjb_put(l->b, p, n);
    l->n += n;
    return 0;
}
static int ap_go(void *who, uint64_t done, uint64_t all) { const volatile int *stop = (const volatile int *)who; (void)done; (void)all; return v9_told(stop); }

/* ================================================================ the options */

static const ApOp *ap_op(LpOpt *o) {
    const char *t = lp_text(o, "do");
    for (size_t k = 0; t && k < sizeof ap_ops / sizeof *ap_ops; k++) if (!strcmp(ap_ops[k].name, t)) return &ap_ops[k];
    if (!o->rc) o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, t ? "'%.60s' is nothing that is done with an archive" : "'do' is needed%.0s", t ? t : "");
    return NULL;
}
static uint64_t ap_most(LpOpt *o, const char *key) { const int64_t v = lp_in(o, o->x, key, 0, -1, INT64_MAX); return v < 0 ? VAC_NONE : (uint64_t)v; }
static VacLimits ap_limits(LpOpt *o) { VacLimits l; l.total = ap_most(o, "max_total"); l.file = ap_most(o, "max_file"); l.files = ap_most(o, "max_files"); l.memory = ap_most(o, "max_memory"); return l; }
static uint32_t ap_threads(LpOpt *o) { return (uint32_t)lp_in(o, o->x, "threads", 0, 0, 1024); }
static VacPack ap_pack(LpOpt *o, const volatile int *stop) {
    VacPack p;
    memset(&p, 0, sizeof p);
    p.flags = (lp_flag(o, "owners") ? VAC_OWNERS : 0) | (lp_flag(o, "xattr") ? VAC_XATTR : 0) | (lp_flag(o, "keep_packed") ? VAC_NO_OPEN : 0) | (lp_flag(o, "sha256") ? VAC_SHA256 : 0) | (lp_flag(o, "lepton") ? VAC_LEPTON : 0);
    p.threads = ap_threads(o); p.cores = (uint32_t)lp_in(o, o->x, "cores", 0, 0, 4096); p.group = (uint32_t)lp_in(o, o->x, "group", 0, 0, VAC_GROUP_MOST);
    p.limits = ap_limits(o); p.go = ap_go; p.who = (void *)(uintptr_t)stop;
    return p;
}
static VacOpen ap_how(LpOpt *o, int write) {
    VacOpen v;
    memset(&v, 0, sizeof v);
    const int64_t idle = lp_in(o, o->x, "idle_ms", 0, -1, UINT32_MAX - 1ll);
    v.flags = write ? VAC_WRITE : 0; v.threads = ap_threads(o); v.wait_ms = (uint32_t)lp_in(o, o->x, "wait_ms", 0, 0, UINT32_MAX);
    v.idle_ms = idle < 0 ? UINT32_MAX : (uint32_t)idle; v.purge_now = lp_flag(o, "purge_now"); v.cache = ap_most(o, "cache"); v.limits = ap_limits(o);
    return v;
}
/* one thing to put, from the object x. own: the bytes of a data64 */
static int ap_item(LpOpt *o, int64_t x, VacPut *p, W5Keep *own) {
    const WJNode *name = lp_get(o, x, "name"), *from = lp_get(o, x, "from"), *text = lp_get(o, x, "text"), *raw = lp_get(o, x, "data64"), *kind = lp_get(o, x, "kind");
    if (name) p->path = lp_node_text(o, name, "name");
    if (!o->rc && (!p->path || !*p->path)) return lp_bad(o, "name", "given");
    if (from) p->from = lp_node_text(o, from, "from");
    if (!!from + !!text + !!raw + (p->data != NULL) > 1) return lp_bad(o, "from", "alone: one of from, text, data64 and bytes");
    if (text) { if (text->t != WJ_STR) return lp_bad(o, "text", "a text"); p->data = o->d.text + text->v.s.a; p->n = text->v.s.b; }
    if (raw) {
        WJBuf b = {0};
        if (raw->t != WJ_STR || cv_unb64(o->d.text + raw->v.s.a, raw->v.s.b, &b)) { free(b.p); return lp_bad(o, "data64", "bytes as base64"); }
        wjb_put(&b, "", 1);                                          /* a symbolic link: its target ends */
        p->n = b.n - 1; p->data = edit_kept(own, b.p);
    }
    if (kind) {
        const char *k = lp_node_text(o, kind, "kind");
        p->kind = !k ? 0 : !strcmp(k, "file") ? VAC_FILE : !strcmp(k, "folder") ? VAC_FOLDER : !strcmp(k, "symlink") ? VAC_SYMLINK : -1;
        if (p->kind < 0) return lp_bad(o, "kind", "file, folder or symlink");
        if (from) return lp_bad(o, "kind", "for what comes from the disk: it has its own");
    }
    if (!o->rc && !from && !p->data && p->kind != VAC_FOLDER) return lp_bad(o, "from", "given, nor are text, data64 or bytes");
    if (from && (lp_get(o, x, "mode") || lp_get(o, x, "mtime_ms"))) return lp_bad(o, "mode, mtime_ms", "for what comes from the disk: it has its own");
    p->mode = (uint32_t)lp_in(o, x, "mode", 0, 0, 07777);
    p->mtime = lp_in(o, x, "mtime_ms", 0, -9000000000000, 9000000000000) * 1000000;
    if (lp_get(o, x, "only_if")) { p->only_if = 1; p->was = (uint64_t)lp_in(o, x, "only_if", 0, 0, INT64_MAX); }
    return o->rc;
}
static VacPut *ap_items(LpOpt *o, const void *data, uint64_t nd, uint64_t *n, W5Keep *own) {      /* NULL: o->rc */
    const int64_t l = ov_get(&o->d, o->x, "items");
    const int many = l >= 0 && o->d.node[l].t != WJ_NULL;
    *n = many ? o->d.node[l].n : 1;
    if (many && (o->d.node[l].t != WJ_ARR || !*n || data || lp_get(o, o->x, "name"))) { lp_bad(o, "items", "a list with something in it, in the place of name and bytes"); return NULL; }
    VacPut *p = (VacPut *)edit_xcalloc((size_t)(*n + 1) * sizeof *p);
    if (!many) { p->data = data; p->n = nd; ap_item(o, o->x, p, own); }
    else {
        uint64_t at = (uint64_t)l + 1;
        for (uint64_t k = 0; k < *n && !o->rc; k++, at = wj_next(&o->d, at)) {
            if (o->d.node[at].t != WJ_OBJ) lp_bad(o, "items", "a list of objects");
            else if (!lp_known(o, (int64_t)at, AP_ITEM)) ap_item(o, (int64_t)at, &p[k], own);
        }
    }
    if (o->rc) { free(p); return NULL; }
    return p;
}
/* what every call needs, looked at before anything is done. *write: it changes the archive */
static const ApOp *ap_check(LpOpt *o, int *write) {
    const ApOp *op = ap_op(o);
    if (!op) return NULL;
    const char *path = lp_text(o, "path");
    const uint64_t id = (uint64_t)lp_in(o, o->x, "handle", 0, 1, INT64_MAX);
    *write = 0;
    if (!o->rc && !id && (!path || !*path)) lp_bad(o, "path", "given, nor is a handle");
    if (!o->rc && id && path) lp_bad(o, "path", "for a call with a handle");
    for (const char *p = op->need; *p && !o->rc; p++) switch (*p) {
        case 'P': if (id) lp_bad(o, "handle", "for this: it takes a path"); break;
        case 'H': if (!id) lp_bad(o, "handle", "given: it comes from 'open'"); break;
        case 'f': if (!lp_get(o, o->x, "from")) lp_bad(o, "from", "given"); break;
        case 't': if (!lp_get(o, o->x, "to")) lp_bad(o, "to", "given"); break;
        case 'n': if (!lp_get(o, o->x, "name")) lp_bad(o, "name", "given"); break;
        case 'N': if (!lp_get(o, o->x, "names")) lp_bad(o, "names", "given"); break;
        case 'p': if (!lp_get(o, o->x, "pattern")) lp_bad(o, "pattern", "given"); break;
        case 'x': if (!lp_get(o, o->x, "text")) lp_bad(o, "text", "given"); break;
        case 'w': *write = 1; break;
        default: break;
    }
    return o->rc ? NULL : op;
}

/* ================================================================ the calls */

#define AP_TASK_BYTES (256ull << 20)                                 /* a file that comes as JSON; larger ones: unpack, or a call that gives bytes */

/* with an open archive */
static int ap_with(LpOpt *o, const ApOp *op, Vac *a, const void *data, uint64_t nd, WJBuf *b, int json, const volatile int *stop, char *err, size_t errlen) {
    const char *name = lp_text(o, "name"), *from = lp_text(o, "from"), *to = lp_text(o, "to"), *pattern = lp_text(o, "pattern");
    const uint64_t most = (uint64_t)lp_in(o, o->x, "most", 0, 0, INT64_MAX), start = (uint64_t)lp_in(o, o->x, "start", 0, 0, INT64_MAX);
    const int64_t count = lp_in(o, o->x, "count", -1, -1, INT64_MAX);
    ApList l = {b, 0, most, stop};
    VacReport r;
    int rc = o->rc;
    if (rc) return rc;
    memset(&r, 0, sizeof r);
    switch (op->what) {
    case AP_LIST: {
        const uint32_t depth = (uint32_t)lp_in(o, o->x, "depth", 0, 0, VAC_DEPTH_MOST);
        if ((rc = o->rc)) return rc;
        vu_s(b, "[");
        rc = vac_list(a, name ? name : "", depth, ap_see, &l, err, errlen);
        vu_s(b, "]");
        return rc;
    }
    case AP_FIND: vu_s(b, "["); rc = vac_find(a, pattern, ap_see, &l, err, errlen); vu_s(b, "]"); return rc;
    case AP_STAT: { VacEntry e; if (!(rc = vac_stat(a, name, &e, err, errlen))) ap_entry(b, &e); return rc; }
    case AP_GREP: {
        const WJNode *t = lp_get(o, o->x, "text");
        const int flags = (lp_flag(o, "nocase") ? VAC_GREP_NOCASE : 0) | (lp_flag(o, "binary") ? VAC_GREP_BINARY : 0);
        if (t->t != WJ_STR || !t->v.s.b) lp_bad(o, "text", "a text with something in it");
        if (o->rc) return o->rc;
        vu_s(b, "[");
        rc = vac_grep(a, name ? name : "", (const char *)o->d.text + t->v.s.a, t->v.s.b, flags, ap_hit, &l, err, errlen);
        vu_s(b, "]");
        return rc;
    }
    case AP_READ: {
        WJBuf raw = {0};
        l.b = json ? &raw : b; l.most = json ? AP_TASK_BYTES : UINT64_MAX;
        rc = vac_show(a, name, start, count < 0 ? VAC_NONE : (uint64_t)count, ap_sink, &l, err, errlen);
        if (rc == VU_E_OTHER && json && !v9_told(stop)) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: more than %llu bytes are not given as JSON: unpack it, or read a part", name, VU_U(AP_TASK_BYTES));
        if (!rc && json) { vu_s(b, "{"); ap_n(b, "bytes", raw.n); vu_s(b, ","); ap_s(b, "text", raw.n ? (const void *)raw.p : "", raw.n); vu_s(b, "}"); }
        free(raw.p);
        return rc;
    }
    case AP_UNPACK: {
        VacOut x;
        uint32_t n = 0;
        memset(&x, 0, sizeof x);
        const char *const *names = lp_texts(o, "names", &n);
        x.flags = (lp_flag(o, "replace") ? VAC_OVER : 0) | (lp_flag(o, "links_out") ? VAC_LINKS_OUT : 0) | (lp_flag(o, "restore") ? VAC_RESTORE : 0) | (lp_flag(o, "setuid") ? VAC_SETUID : 0) | (lp_flag(o, "flat") ? VAC_FLAT : 0);
        x.threads = ap_threads(o); x.limits = ap_limits(o); x.go = ap_go; x.who = (void *)(uintptr_t)stop;
        if (!(rc = o->rc) && !(rc = vac_get(a, names, n, to, &x, &r, err, errlen))) ap_report(b, &r);
        free((void *)(uintptr_t)names);
        break;
    }
    case AP_PUT: {
        W5Keep own;
        uint64_t n = 0;
        memset(&own, 0, sizeof own);
        VacPut *p = ap_items(o, data, nd, &n, &own);
        VacPack k = ap_pack(o, stop);
        if (!(rc = o->rc) && !(rc = vac_put(a, p, n, &k, &r, err, errlen))) ap_report(b, &r);
        free(p); w5b_keep_free(&own);
        break;
    }
    case AP_REMOVE: {
        uint32_t n = 0;
        const char *const *names = lp_texts(o, "names", &n);
        if (!(rc = o->rc) && !(rc = vac_remove(a, names, n, &r, err, errlen))) ap_report(b, &r);
        free((void *)(uintptr_t)names);
        break;
    }
    case AP_MOVE: return vac_move(a, from, to, err, errlen);
    case AP_INFO: {
        VacInfo i;
        if ((rc = vac_info(a, &i, err, errlen))) return rc;
        ap_info(b, &i); vu_s(b, "}");
        return VU_OK;
    }
    case AP_TEST:                                                    /* damaged files are the answer, not an error of the call */
        rc = vac_test(a, ap_go, (void *)(uintptr_t)stop, &r, err, errlen);
        if (rc == VU_E_CORRUPT && r.n) rc = VU_OK;
        if (!rc) ap_report(b, &r);
        break;
    case AP_CLEAN: {
        VacCleaned c;
        if ((rc = vac_clean(a, &c, err, errlen))) return rc;
        vu_s(b, "{"); ap_n(b, "groups_gone", c.groups_gone); vu_s(b, ","); ap_n(b, "groups_new", c.groups_new); vu_s(b, ","); ap_n(b, "bytes_gone", c.bytes_gone); vu_s(b, "}");
        return VU_OK;
    }
    case AP_REFRESH: if ((rc = vac_refresh(a, err, errlen)) < 0) return rc; vu_s(b, rc ? "true" : "false"); return VU_OK;
    case AP_BEGIN: return vac_begin(a, err, errlen);
    case AP_COMMIT: if (!(rc = vac_commit(a, &r, err, errlen))) ap_report(b, &r); break;
    case AP_ROLLBACK: return vac_rollback(a, err, errlen);
    default: return vu_fail(err, errlen, VU_E_ARG, "unknown call");
    }
    vac_report_free(&r);
    return rc;
}
/* ---- archives from others: read by a process of their own that can do nothing else */

static char *ap_dup(const char *s) { char *t = v9_strdup(s); if (!t) abort(); return t; }
/* what the options say about it; own: the texts are copied, for a handle. NULL: o->rc */
static ApBox *ap_box(LpOpt *o, const char *path, int own) {
    uint32_t n = 0;
    const char *const *keys = lp_texts(o, "seal_keys", &n);
    const char *password = lp_text(o, "seal_password");
    const int need = lp_flag(o, "need_seal");
    const uint64_t least = (uint64_t)lp_in(o, o->x, "min_seal", 0, 0, INT64_MAX);
    if (!o->rc && n > 64) lp_bad(o, "seal_keys", "a list of at most 64 files");
    if (!o->rc && least && !n && !password) lp_bad(o, "min_seal", "of use without seal_keys or seal_password");
    if (o->rc) { free((void *)(uintptr_t)keys); return NULL; }
    ApBox *x = (ApBox *)edit_xcalloc(sizeof *x);
    x->need = need; x->least = least; x->nkeys = n; x->own = own;
    x->keys = (char **)edit_xcalloc((n + 1ull) * sizeof *x->keys);
    for (uint32_t k = 0; k < n; k++) x->keys[k] = own ? ap_dup(keys[k]) : (char *)(uintptr_t)keys[k];
    free((void *)(uintptr_t)keys);
    if (own) {                                                       /* the folder that the program works in may be another one at the next call */
        char full[PATH_MAX];
        x->path = ap_dup(v9_realpath(path, full) ? full : path);
        x->password = password ? ap_dup(password) : NULL;
    } else { x->path = (char *)(uintptr_t)path; x->password = (char *)(uintptr_t)password; }
    return x;
}
typedef struct { ApList l; const char *want; uint64_t skip, left; int enough, over; } ApSeek;      /* left: bytes that may still come */
static int ap_seek_see(void *who, const VacEntry *e) {               /* the one entry of "stat" */
    ApSeek *s = (ApSeek *)who;
    if (strcmp(e->path, s->want)) return v9_told(s->l.stop);
    ap_entry(s->l.b, e);
    return s->enough = 1;
}
static int ap_seek_sink(void *who, const uint8_t *p, uint64_t n) {   /* the part of a file that was asked for */
    ApSeek *s = (ApSeek *)who;
    if (v9_told(s->l.stop)) return 1;
    const uint64_t pass = n < s->skip ? n : s->skip;
    s->skip -= pass; p += pass; n -= pass;
    if (n > s->left) { n = s->left; s->enough = 1; }
    if (n > s->l.most - s->l.n) return s->over = 1;
    wjb_put(s->l.b, p, n);
    s->l.n += n; s->left -= n;
    return s->enough || (s->enough = !s->left);
}
static int ap_boxed(LpOpt *o, const ApOp *op, ApBox *x, WJBuf *b, int json, const volatile int *stop, char *err, size_t errlen) {
    const char *name = lp_text(o, "name"), *text[2] = {name ? name : "", NULL};
    const uint64_t most = (uint64_t)lp_in(o, o->x, "most", 0, 0, INT64_MAX), start = (uint64_t)lp_in(o, o->x, "start", 0, 0, INT64_MAX);
    const int64_t count = lp_in(o, o->x, "count", -1, -1, INT64_MAX);
    ApSeek s;
    VacBoxed v;
    VacOut t;
    VacReport r;
    VacInfo i;
    W5SafeOpt q;
    WJBuf raw = {0};
    const char *const *names = NULL;
    char *up = NULL;
    int rc;
    memset(&s, 0, sizeof s); memset(&v, 0, sizeof v); memset(&t, 0, sizeof t); memset(&r, 0, sizeof r); memset(&i, 0, sizeof i); memset(&q, 0, sizeof q);
    s.l = (ApList){b, 0, most, stop};
    t.limits = ap_limits(o); t.go = ap_go; t.who = (void *)(uintptr_t)stop;
    q.seal_keys = x->nkeys ? (const char *const *)x->keys : NULL; q.nseal_keys = x->nkeys; q.seal_password = x->password; q.need_seal = x->need; q.min_seal = x->least; q.sealed_by = x->by;
    x->by[0] = 0;
    v.text = text; v.ntext = 1; v.out = &t; v.see = ap_see; v.hit = ap_hit; v.who = &s.l; v.report = &r;
    switch (op->what) {
    case AP_OPEN: case AP_INFO: v.op = VAC_DO_INFO; v.ntext = 0; v.info = &i; break;
    case AP_LIST: v.op = VAC_DO_LIST; v.number = (uint64_t)lp_in(o, o->x, "depth", 0, 0, VAC_DEPTH_MOST); break;
    case AP_FIND: v.op = VAC_DO_FIND; text[0] = lp_text(o, "pattern"); break;
    case AP_GREP:
        v.op = VAC_DO_GREP; v.ntext = 2; text[1] = lp_text(o, "text");
        v.flags = (lp_flag(o, "nocase") ? VAC_GREP_NOCASE : 0) | (lp_flag(o, "binary") ? VAC_GREP_BINARY : 0);
        if (!o->rc && !*text[1]) lp_bad(o, "text", "a text with something in it");
        break;
    case AP_STAT: {                                                  /* what is in the folder above it, until it comes */
        size_t n = strlen(text[0]);
        up = ap_dup(text[0]);
        while (n && up[n - 1] == '/') up[--n] = 0;
        if (!n) { lp_bad(o, "name", "the name of something in the archive"); break; }
        s.want = edit_kept(&o->keep, ap_dup(up));
        char *cut = strrchr(up, '/');
        if (cut) *cut = 0; else *up = 0;
        v.op = VAC_DO_LIST; v.number = 1; text[0] = up; v.see = ap_seek_see; v.who = &s;
        break;
    }
    case AP_READ:
        v.op = VAC_DO_SHOW; v.sink = ap_seek_sink; v.who = &s;
        s.l.b = json ? &raw : b; s.l.most = json ? AP_TASK_BYTES : UINT64_MAX; s.skip = start; s.left = count < 0 ? UINT64_MAX : (uint64_t)count;
        break;
    case AP_UNPACK:
        v.op = VAC_DO_GET; v.dir = lp_text(o, "to"); names = lp_texts(o, "names", &v.ntext); v.text = names;
        t.flags = (lp_flag(o, "replace") ? VAC_OVER : 0) | (lp_flag(o, "links_out") ? VAC_LINKS_OUT : 0) | (lp_flag(o, "restore") ? VAC_RESTORE : 0) | (lp_flag(o, "setuid") ? VAC_SETUID : 0) | (lp_flag(o, "flat") ? VAC_FLAT : 0);
        break;
    case AP_TEST: v.op = VAC_DO_TEST; v.ntext = 0; break;
    default: rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "'%s': an archive from somebody else is read, not changed", op->name); goto done;
    }
    if ((rc = o->rc)) goto done;
    const int rows = v.op == VAC_DO_LIST || v.op == VAC_DO_FIND || v.op == VAC_DO_GREP;
    if (rows && op->what != AP_STAT) vu_s(b, "[");
    rc = vac_boxed(x->path, &q, &v, err, errlen);
    if (rows && op->what != AP_STAT) vu_s(b, "]");
    switch (op->what) {
    case AP_STAT: if (!rc && !s.enough) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: not in the archive", name); break;
    case AP_READ:
        if (rc && s.over) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: more than %llu bytes are not given as JSON: unpack it, or read a part", name, VU_U(AP_TASK_BYTES));
        else if (rc && s.enough) { rc = VU_OK; err[0] = 0; }          /* we ended it ourselves */
        if (!rc && json) { vu_s(b, "{"); ap_n(b, "bytes", raw.n); vu_s(b, ","); ap_s(b, "text", raw.n ? (const void *)raw.p : "", raw.n); vu_s(b, "}"); }
        break;
    case AP_INFO: if (!rc) { ap_info(b, &i); vu_s(b, ","); ap_s(b, "sealed_by", x->by, strlen(x->by)); vu_s(b, "}"); } break;
    case AP_TEST: if (rc == VU_E_CORRUPT && r.n) rc = VU_OK; if (!rc) ap_report(b, &r); break;      /* damaged files are the answer, as in ap_with */
    case AP_UNPACK: if (!rc) ap_report(b, &r); break;
    default: break;
    }
done:
    free((void *)(uintptr_t)names); free(up); free(raw.p);
    vac_report_free(&r);
    return rc;
}
/* o was opened with AP_NAMES among its names. json: the bytes of "read" as JSON too. stop: NULL, or a flag that ends it */
static int ap_do(LpOpt *o, const void *data, uint64_t nd, WJBuf *out, int json, const volatile int *stop, char *err, size_t errlen) {
    WJBuf none = {0}, *b = out ? out : &none;
    const uint64_t was = b->n;
    int rc, write;
    o->err = err; o->errlen = errlen;
    const ApOp *op = ap_check(o, &write);
    if (!op) return o->rc;
    const int box = lp_flag(o, "untrusted"), seal = lp_get(o, o->x, "seal_keys") || lp_get(o, o->x, "seal_password") || lp_get(o, o->x, "need_seal") || lp_get(o, o->x, "min_seal");
    if (!o->rc && seal && !box) lp_bad(o, "untrusted", "given: only then is a seal looked at");
    if (!o->rc && box && lp_get(o, o->x, "handle")) lp_bad(o, "untrusted", "for a call with a handle: it belongs to 'open'");
    if (!o->rc && box && (write || op->what == AP_PACK || op->what == AP_REPACK || lp_flag(o, "write"))) lp_bad(o, "untrusted", "for what changes an archive: one from somebody else is read");
    if (o->rc) return o->rc;
    if (data && op->what != AP_PUT) return vu_fail(err, errlen, VU_E_ARG, "bytes are for 'put'");
    const char *path = lp_text(o, "path"), *from = lp_text(o, "from"), *to = lp_text(o, "to");
    const uint64_t id = (uint64_t)lp_in(o, o->x, "handle", 0, 1, INT64_MAX);
    if (op->what == AP_PACK || op->what == AP_REPACK) {
        VacPack p = ap_pack(o, stop);
        VacReport r;
        memset(&r, 0, sizeof r);
        if (!(rc = o->rc)) rc = op->what == AP_PACK ? vac_create(from, path, &p, &r, err, errlen) : vac_repack(path, to, &p, err, errlen);
        if (!rc && op->what == AP_PACK) ap_report(b, &r);
        vac_report_free(&r);
    } else if (op->what == AP_IS) { vu_s(b, vac_is(path) ? "true" : "false"); rc = VU_OK; }
    else if (id) {
        ApOpen *h = ap_take(id);
        if (!h) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no open archive %llu", VU_U(id));
        else { rc = op->what == AP_CLOSE ? ap_shut(h, err, errlen) : h->box ? ap_boxed(o, op, h->box, b, json, stop, err, errlen) : ap_with(o, op, h->a, data, nd, b, json, stop, err, errlen); ap_give(h); }
    } else if (box) {
        ApBox *x = ap_box(o, path, op->what == AP_OPEN);
        if (!(rc = o->rc)) rc = ap_boxed(o, op, x, b, json, stop, err, errlen);      /* "open" looks whether it is one, and at its seal */
        if (!rc && op->what == AP_OPEN) {
            vu_s(b, "{"); ap_s(b, "sealed_by", x->by, strlen(x->by));
            const uint64_t n = ap_keep(NULL, x);
            x = NULL;
            vu_s(b, ","); ap_n(b, "handle", n); vu_s(b, "}");
        }
        ap_box_free(x);
    } else {
        Vac *a = NULL;
        const VacOpen v = ap_how(o, write || (op->what == AP_OPEN && lp_flag(o, "write")));
        if (!(rc = o->rc) && !(rc = vac_open(path, &v, &a, err, errlen))) {
            if (op->what == AP_OPEN) { const uint64_t n = ap_keep(a, NULL); vu_s(b, "{"); ap_n(b, "handle", n); vu_s(b, "}"); }
            else {
                char e[512] = "";
                rc = ap_with(o, op, a, data, nd, b, json, stop, err, errlen);
                const int r = vac_close(a, rc ? e : err, rc ? sizeof e : errlen);
                if (!rc) rc = r;
            }
        }
    }
    if (op->what == AP_UNPACK && vlog_audit_on()) vaud_call("archive.unpack", VCOL_SUB_PORT, path ? path : to, 0, rc);
    if (v9_told(stop) && rc) rc = vu_fail(err, errlen, WK_GONE, "cancelled");
    if (rc) b->n = was;                                              /* no half of a result */
    free(none.p);
    return rc;
}
int vcol_port_archive(const char *options, uint64_t n, const void *data, uint64_t ndata, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o;
    int rc = lp_open(&o, options, n, AP_NAMES, err, errlen);
    if (!rc) rc = ap_do(&o, data, ndata, out, 0, NULL, err, errlen);
    lp_close(&o);
    return rc;
}
