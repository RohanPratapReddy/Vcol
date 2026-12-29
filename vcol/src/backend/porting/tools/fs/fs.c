/* fs.c: part of vcol.c, which includes it behind fs/ and porting/tools/archive/archive.c (ap_n, ap_i, ap_s). See fs.h */
#include "fs.h"

enum { PF_MAKE = 1, PF_OPEN, PF_CLOSE, PF_STAT, PF_LIST, PF_FOLDER, PF_PUT, PF_WRITE, PF_READ, PF_CUT, PF_REMOVE, PF_MOVE, PF_LINK, PF_NAME, PF_TIME, PF_ATTRS, PF_ATTR, PF_ATTR_SET, PF_ATTR_REMOVE,
       PF_VERSIONS, PF_VERSION_SAVE, PF_VERSION_READ, PF_VERSION_RESTORE, PF_VERSION_DROP, PF_VERSIONS_KEEP, PF_PERM, PF_OWNER, PF_POLICY, PF_RULES, PF_RULE_ADD, PF_RULE_REMOVE, PF_WHY,
       PF_USERS, PF_USER_ADD, PF_USER_SUSPEND, PF_MEMBERS, PF_MEMBER_ADD, PF_MEMBER_REMOVE, PF_TENANTS, PF_TENANT_ADD, PF_TENANT_LIMITS, PF_TENANT_SUSPEND, PF_TENANT_REMOVE,
       PF_LOG, PF_DATA_FILES, PF_CHECK, PF_CLEAN, PF_JOIN, PF_ALIKE, PF_CARE, PF_CARE_STATE, PF_CARE_STOP };
typedef struct { const char *name; int what, change, bytes; const char *need; } PfOp;      /* change: the file is opened for writing. bytes: it takes some. need: what has to be there; "file" and "handle" alone are special */
static const PfOp pf_ops[] = {
    {"make", PF_MAKE, 1, 0, "file"}, {"open", PF_OPEN, 1, 0, "file"}, {"close", PF_CLOSE, 0, 0, "handle"},
    {"stat", PF_STAT, 0, 0, "path"}, {"list", PF_LIST, 0, 0, "path"}, {"folder", PF_FOLDER, 1, 0, "path"}, {"put", PF_PUT, 1, 1, "path"}, {"write", PF_WRITE, 1, 1, "path start"}, {"read", PF_READ, 0, 0, "path"},
    {"cut", PF_CUT, 1, 0, "path size"}, {"remove", PF_REMOVE, 1, 0, "path"}, {"move", PF_MOVE, 1, 0, "path to"}, {"link", PF_LINK, 1, 0, "path target"}, {"name", PF_NAME, 1, 0, "path to"},
    {"time", PF_TIME, 1, 0, "path mtime_ms"}, {"attrs", PF_ATTRS, 0, 0, "path"}, {"attr", PF_ATTR, 0, 0, "path name"}, {"attr_set", PF_ATTR_SET, 1, 1, "path name"}, {"attr_remove", PF_ATTR_REMOVE, 1, 0, "path name"},
    {"versions", PF_VERSIONS, 0, 0, "path"}, {"version_save", PF_VERSION_SAVE, 1, 0, "path"}, {"version_read", PF_VERSION_READ, 0, 0, "path no"}, {"version_restore", PF_VERSION_RESTORE, 1, 0, "path no"},
    {"version_drop", PF_VERSION_DROP, 1, 0, "path"}, {"versions_keep", PF_VERSIONS_KEEP, 1, 0, "most"}, {"perm", PF_PERM, 1, 0, "path mode perm"}, {"owner", PF_OWNER, 1, 0, "path owner"},
    {"policy", PF_POLICY, 1, 0, "path policy"}, {"rules", PF_RULES, 0, 0, "path"}, {"rule_add", PF_RULE_ADD, 1, 0, "path principal effect rights"}, {"rule_remove", PF_RULE_REMOVE, 1, 0, "path id"},
    {"why", PF_WHY, 0, 0, "path"}, {"users", PF_USERS, 0, 0, ""}, {"user_add", PF_USER_ADD, 1, 0, "name"}, {"user_suspend", PF_USER_SUSPEND, 1, 0, "who suspended"}, {"members", PF_MEMBERS, 0, 0, ""},
    {"member_add", PF_MEMBER_ADD, 1, 0, "member of"}, {"member_remove", PF_MEMBER_REMOVE, 1, 0, "member of"}, {"tenants", PF_TENANTS, 0, 0, ""}, {"tenant_add", PF_TENANT_ADD, 1, 0, "name"},
    {"tenant_limits", PF_TENANT_LIMITS, 1, 0, "id bytes_most entries_most"}, {"tenant_suspend", PF_TENANT_SUSPEND, 1, 0, "id suspended"}, {"tenant_remove", PF_TENANT_REMOVE, 1, 0, "id"},
    {"log", PF_LOG, 1, 0, ""}, {"data_files", PF_DATA_FILES, 1, 0, "most"}, {"check", PF_CHECK, 0, 0, ""}, {"clean", PF_CLEAN, 1, 0, ""}, {"join", PF_JOIN, 1, 0, ""}, {"alike", PF_ALIKE, 1, 0, ""},
    {"care", PF_CARE, 0, 0, "file"}, {"care_state", PF_CARE_STATE, 0, 0, "care"}, {"care_stop", PF_CARE_STOP, 0, 0, "care"}
};
#define PF_NAMES " do file handle path user read_only wait_ms idle_ms level mode perm after most text data64 start count size all to replace target name mtime_ms no gap_ms owner group policy own_grants" \
    " principal effect rights reach from_ms to_ms id who kind tenant signin suspended member of bytes_most entries_most what quick care every_s alike join clean check "

/* ================================================================ what is open, by number: one that was closed is an error and no crash */

typedef struct PfOpen { uint64_t id; struct PfOpen *next; Vfs *v; VfsCaring *care; pthread_mutex_t one; uint32_t refs; } PfOpen;      /* one: the call that uses it; v and care NULL: closed */
static struct { pthread_mutex_t lock; PfOpen *all; uint64_t last; } pf = {PTHREAD_MUTEX_INITIALIZER, NULL, 0};

static void pf_give(PfOpen *h) {
    pthread_mutex_unlock(&h->one);
    pthread_mutex_lock(&pf.lock);
    const int last = !--h->refs;
    pthread_mutex_unlock(&pf.lock);
    if (last) { pthread_mutex_destroy(&h->one); free(h); }
}
static PfOpen *pf_take(uint64_t id, int care) {                      /* waits for the call that uses it. pf_give */
    pthread_mutex_lock(&pf.lock);
    PfOpen *h = pf.all;
    while (h && h->id != id) h = h->next;
    if (h) h->refs++;
    pthread_mutex_unlock(&pf.lock);
    if (!h) return NULL;
    pthread_mutex_lock(&h->one);
    if (care ? h->care != NULL : h->v != NULL) return h;
    pf_give(h);
    return NULL;
}
static int pf_shut(PfOpen *h, char *err, size_t errlen) {            /* h is taken and stays so */
    pthread_mutex_lock(&pf.lock);
    PfOpen **p = &pf.all;
    while (*p && *p != h) p = &(*p)->next;
    if (*p) { *p = h->next; h->refs--; }
    pthread_mutex_unlock(&pf.lock);
    Vfs *v = h->v;
    VfsCaring *c = h->care;
    h->v = NULL; h->care = NULL;
    return v ? vfs_close(v, err, errlen) : c ? vfs_care_stop(c, err, errlen) : VU_OK;
}
static void pf_end(void) {                                            /* the end of the program. One that is in use is left as it is */
    for (;;) {
        pthread_mutex_lock(&pf.lock);
        PfOpen *h = pf.all;
        while (h && pthread_mutex_trylock(&h->one)) h = h->next;
        if (h) h->refs++;
        pthread_mutex_unlock(&pf.lock);
        if (!h) return;
        char e[300];
        if (pf_shut(h, e, sizeof e)) vcol_log_emit(VCOL_LVL_WARN, VCOL_SUB_PORT, __FILE__, __LINE__, __func__, "a file system could not be closed: %s", e);
        pf_give(h);
    }
}
#ifndef _WIN32
static void pf_forked(void) { pthread_mutex_init(&pf.lock, NULL); pf.all = NULL; }      /* they are those of the parent */
#endif
static void pf_first(void) {
#ifndef _WIN32
    pthread_atfork(NULL, NULL, pf_forked);
#endif
    vos_at_end(pf_end);
}
static uint64_t pf_keep(Vfs *v, VfsCaring *care) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, pf_first);
    PfOpen *h = (PfOpen *)box_xcalloc(sizeof *h);
    pthread_mutex_init(&h->one, NULL);
    h->v = v; h->care = care; h->refs = 1;
    pthread_mutex_lock(&pf.lock);
    const uint64_t id = h->id = ++pf.last;
    h->next = pf.all; pf.all = h;
    pthread_mutex_unlock(&pf.lock);
    return id;
}

/* ================================================================ options */

static const char *const pf_right[16] = {"read", "write", "append", "delete", "execute", "export", "write-acl", "audit", "read-meta", "write-meta", "lock", "rename", "discover", "delegate", "read-acl", "own"};      /* by bit */
static const char *const pf_kind[] = {"", "folder", "file", "link"}, *const pf_who[] = {"", "user", "group", "role", "everybody"}, *const pf_mode[] = {"linux", "mask8", "mask16"},
    *const pf_effect[] = {"", "grant", "limit", "deny"}, *const pf_reach[] = {"", "this", "below", "both"}, *const pf_logs[] = {"read", "change", "look", "must"}, *const pf_class[] = {"owner", "group", "others"};

static int pf_word(LpOpt *o, const char *key, const char *const *of, int from, int n, int none) {      /* which of these words */
    const char *t = lp_text(o, key);
    if (!t) return none;
    for (int k = from; k < n; k++) if (!strcmp(of[k], t)) return k;
    lp_bad(o, key, "one of the words that stand for it");
    return none;
}
static int64_t pf_ns(LpOpt *o, const char *key) { return lp_in(o, o->x, key, 0, -9000000000000, 9000000000000) * 1000000; }
static uint64_t pf_n(LpOpt *o, const char *key) { return (uint64_t)lp_in(o, o->x, key, 0, 0, INT64_MAX); }
static uint32_t pf_bits(LpOpt *o, const char *key, const char *const *of, int n) {      /* a list of words -> their bits; an empty list: 0 */
    const WJNode *l = lp_get(o, o->x, key);
    uint32_t m = 0, r = 0;
    if (!l || (l->t == WJ_ARR && !l->n)) return 0;
    const char *const *t = lp_texts(o, key, &m);
    for (uint32_t k = 0; k < m && !o->rc; k++) {
        int q = 0;
        if (n == 16 && !strcmp(t[k], "all")) { r = VFS_ALL; continue; }
        while (q < n && strcmp(of[q], t[k])) q++;
        if (q == n) lp_bad(o, key, "a list of the words that stand for it"); else r |= 1u << q;
    }
    free((void *)(uintptr_t)t);
    return r;
}
/* the bytes of put, write, attr_set. own: those of data64; free() */
static int pf_bytes(LpOpt *o, const void *data, uint64_t nd, const uint8_t **p, uint64_t *n, uint8_t **own) {
    const WJNode *text = lp_get(o, o->x, "text"), *raw = lp_get(o, o->x, "data64");
    if ((data != NULL) + !!text + !!raw != 1) return lp_bad(o, "text", "alone: one of text, data64 and bytes");
    *p = (const uint8_t *)data; *n = nd;
    if (text) { if (text->t != WJ_STR) return lp_bad(o, "text", "a text"); *p = o->d.text + text->v.s.a; *n = text->v.s.b; }
    if (raw) {
        WJBuf b = {0};
        if (raw->t != WJ_STR || cv_unb64(o->d.text + raw->v.s.a, raw->v.s.b, &b)) { free(b.p); return lp_bad(o, "data64", "bytes as base64"); }
        *own = b.p; *p = b.p ? b.p : (const uint8_t *)""; *n = b.n;
    }
    return VU_OK;
}
typedef struct { const char *name; uint64_t id; uint32_t found; } PfWho;
static int pf_is(void *who, const VfsPrincipal *p) { PfWho *w = (PfWho *)who; if (!strcmp(p->name, w->name)) { w->found++; w->id = p->id; } return 0; }
/* a user, group or role: a number, or a name, which only the administrator can look up. 0: not there, when it need not be */
static uint64_t pf_somebody(LpOpt *o, Vfs *v, const char *key, char *err, size_t errlen) {
    const WJNode *b = lp_get(o, o->x, key);
    if (!b || o->rc) return 0;
    if (b->t != WJ_STR) return (uint64_t)lp_in(o, o->x, key, 0, 0, INT64_MAX);
    PfWho w = {lp_node_text(o, b, key), 0, 0};
    if (o->rc || (o->rc = vfs_principals(v, pf_is, &w, err, errlen))) return 0;
    if (w.found != 1) o->rc = vu_fail(err, errlen, w.found ? VU_E_ARG : VU_E_NOTFOUND, w.found ? "several are called '%.200s': take the number" : "nobody is called '%.200s'", w.name);
    return w.id;
}

/* ================================================================ results */

typedef struct { WJBuf *b; uint64_t n, most; } PfList;
static void pf_next(PfList *l) { vu_s(l->b, l->n++ ? ",{" : "{"); }
static void pf_words(WJBuf *b, const char *key, uint32_t bits, const char *const *of, int n) {
    int some = 0;
    vu_f(b, "\"%s\":[", key);
    if (n == 16 && bits == VFS_ALL) vu_s(b, "\"all\"");
    else for (int k = 0; k < n; k++) if (bits >> k & 1) vu_f(b, "%s\"%s\"", some++ ? "," : "", of[k]);
    vu_s(b, "]");
}
static void pf_ms(WJBuf *b, const char *key, int64_t ns) { ap_i(b, key, ns / 1000000 - (ns % 1000000 < 0)); }
static void pf_yes(WJBuf *b, const char *key, int yes) { vu_f(b, "\"%s\":%s", key, yes ? "true" : "false"); }
static void pf_entry(WJBuf *b, const VfsEntry *e) {                  /* without the first brace */
    ap_n(b, "id", e->id); vu_s(b, ","); ap_s(b, "name", e->name ? e->name : "", e->name_len);
    vu_f(b, ",\"kind\":\"%s\",\"mode\":\"%s\",", pf_kind[e->kind >= VFS_FOLDER && e->kind <= VFS_LINK ? e->kind : 0], pf_mode[e->mode >= 0 && e->mode < 3 ? e->mode : 0]);
    ap_n(b, "size", e->size); vu_s(b, ","); ap_n(b, "perm", e->perm); vu_s(b, ","); ap_n(b, "owner", e->owner); vu_s(b, ","); ap_n(b, "group", e->group); vu_s(b, ","); ap_n(b, "policy", e->policy); vu_s(b, ",");
    pf_ms(b, "mtime_ms", e->mtime); vu_s(b, ","); ap_n(b, "names", e->names); vu_s(b, ","); pf_yes(b, "attributes", e->attributes); vu_s(b, ","); pf_yes(b, "versions", e->versions); vu_s(b, ",");
    pf_yes(b, "own_grants", e->own_grants); vu_s(b, ","); pf_words(b, "rights", e->right, pf_right, 16); vu_s(b, ","); ap_s(b, "target", e->target, e->target_len);
    vu_s(b, "}");
}
static int pf_see(void *who, const VfsEntry *e) { PfList *l = (PfList *)who; pf_next(l); pf_entry(l->b, e); return l->most && l->n >= l->most; }
static int pf_attr(void *who, const char *name, const uint8_t *p, uint64_t n) { PfList *l = (PfList *)who; pf_next(l); ap_s(l->b, "name", name, strlen(name)); vu_s(l->b, ","); ap_s(l->b, "text", n ? (const void *)p : "", n); vu_s(l->b, "}"); return 0; }
static int pf_version(void *who, const VfsVersion *x) {
    PfList *l = (PfList *)who;
    pf_next(l); ap_n(l->b, "no", x->no); vu_s(l->b, ","); ap_n(l->b, "size", x->size); vu_s(l->b, ","); ap_n(l->b, "by", x->by); vu_s(l->b, ","); pf_ms(l->b, "mtime_ms", x->mtime); vu_s(l->b, ","); ap_i(l->b, "saved_ms", x->saved); vu_s(l->b, "}");
    return 0;
}
static void pf_times(WJBuf *b, int64_t from, int64_t to) { if (from != VFS_EVER_FROM) { vu_s(b, ","); ap_i(b, "from_ms", from); } if (to != VFS_EVER_TO) { vu_s(b, ","); ap_i(b, "to_ms", to); } }
static int pf_rule(void *who, const VfsRule *r) {
    PfList *l = (PfList *)who;
    pf_next(l); ap_n(l->b, "id", r->id); vu_s(l->b, ","); ap_n(l->b, "principal", r->principal); vu_s(l->b, ","); ap_n(l->b, "by", r->by);
    vu_f(l->b, ",\"effect\":\"%s\",\"reach\":\"%s\",", pf_effect[r->effect & 3], pf_reach[r->reach & 3]); pf_words(l->b, "rights", r->mask, pf_right, 16); pf_times(l->b, r->from, r->to); vu_s(l->b, "}");
    return 0;
}
static int pf_user(void *who, const VfsPrincipal *p) {
    PfList *l = (PfList *)who;
    pf_next(l); ap_n(l->b, "id", p->id); vu_s(l->b, ","); ap_s(l->b, "name", p->name, strlen(p->name)); vu_f(l->b, ",\"kind\":\"%s\",", pf_who[p->kind >= 1 && p->kind <= 4 ? p->kind : 0]);
    ap_n(l->b, "tenant", p->tenant); vu_s(l->b, ","); ap_n(l->b, "signin", p->signin); vu_s(l->b, ","); pf_yes(l->b, "suspended", p->suspended); vu_s(l->b, "}");
    return 0;
}
static int pf_member(void *who, const VfsMember *m) { PfList *l = (PfList *)who; pf_next(l); ap_n(l->b, "member", m->member); vu_s(l->b, ","); ap_n(l->b, "of", m->of); pf_times(l->b, m->from, m->to); vu_s(l->b, "}"); return 0; }
static int pf_tenant(void *who, const VfsTenant *t) {
    PfList *l = (PfList *)who;
    pf_next(l); ap_n(l->b, "id", t->id); vu_s(l->b, ","); ap_s(l->b, "name", t->name, strlen(t->name)); vu_s(l->b, ","); pf_yes(l->b, "suspended", t->suspended); vu_s(l->b, ","); ap_n(l->b, "bytes", t->bytes); vu_s(l->b, ",");
    ap_n(l->b, "entries", t->entries); vu_s(l->b, ","); ap_n(l->b, "bytes_most", t->bytes_most); vu_s(l->b, ","); ap_n(l->b, "entries_most", t->entries_most); vu_s(l->b, "}");
    return 0;
}
static void pf_report(WJBuf *b, const VfsReport *r) {
    static const char *const key[] = {"folders", "files", "links", "branches", "rows", "bytes", "blobs", "blobs_unused", "packed", "names", "versions", "data_files", "joined", "moved", "alike", "shared"};
    const uint64_t v[] = {r->folders, r->files, r->links, r->branches, r->rows, r->bytes, r->blobs, r->blobs_unused, r->packed, r->names, r->versions, r->data_files, r->joined, r->moved, r->alike, r->shared};
    for (size_t k = 0; k < sizeof v / sizeof *v; k++) { vu_s(b, k ? "," : "{"); ap_n(b, key[k], v[k]); }
    vu_s(b, "}");
}
static void pf_id(WJBuf *b, const char *key, uint64_t id) { vu_s(b, "{"); ap_n(b, key, id); vu_s(b, "}"); }

/* ================================================================ the calls */

#define PF_PIECE (1u << 20)
static int pf_read(LpOpt *o, Vfs *v, const char *path, uint64_t no, WJBuf *b, char *err, size_t errlen) {      /* no: of this version, 0: of the file */
    const uint64_t start = pf_n(o, "start");
    const int64_t count = lp_in(o, o->x, "count", -1, -1, INT64_MAX);
    const uint64_t want = count < 0 ? UINT64_MAX : (uint64_t)count;
    uint64_t got = 0;
    int rc = o->rc;
    if (rc) return rc;
    if (no) {                                                         /* a version never changes: in pieces */
        uint8_t *p = (uint8_t *)box_xmalloc(PF_PIECE);
        for (uint64_t at = 0; at < want; at += got) {
            const uint64_t n = want - at < PF_PIECE ? want - at : PF_PIECE;
            if ((rc = vfs_version_read(v, path, no, start + at, p, n, &got, err, errlen))) break;
            wjb_put(b, p, got);
            if (got < n) break;
        }
        free(p);
        return rc;
    }
    for (int again = 0;; again++) {                                   /* a file: one reading, so that it is never a mixture of two states */
        VfsEntry e;
        if ((rc = vfs_stat(v, path, &e, err, errlen))) return rc;
        const uint64_t all = e.size > start ? e.size - start : 0, n = all < want ? all + (want > all) : want;      /* one byte more than there should be: does it come, the file has grown meanwhile */
        uint8_t *p = n < SIZE_MAX / 2 ? (uint8_t *)malloc((size_t)n + 1) : NULL;
        if (!p) return vu_fail(err, errlen, VU_E_LIMIT, "%s has %llu bytes: read it in parts", path, VU_U(e.size));
        rc = vfs_read(v, path, start, p, n, &got, err, errlen);
        const int grown = !rc && got > all && got < want && again < 4;
        if (!rc && !grown) wjb_put(b, p, got);
        free(p);
        if (!grown) return rc;
    }
}
typedef struct { char **p; uint64_t n, cap; } PfNames;
static int pf_name(void *who, const VfsEntry *e) {
    PfNames *l = (PfNames *)who;
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; char **q = (char **)box_xmalloc((size_t)l->cap * sizeof *q); if (l->n) memcpy(q, l->p, (size_t)l->n * sizeof *q); free(l->p); l->p = q; }
    l->p[l->n++] = (char *)fst_dup(e->name, e->name_len);
    return 0;
}
static int pf_remove(Vfs *v, const char *path, uint32_t deep, char *err, size_t errlen) {      /* with all that is in it. An error ends it: what has gone by then has gone */
    VfsEntry e;
    int rc = vfs_stat(v, path, &e, err, errlen);
    if (!rc && deep > VFS_DEEP_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "too many folders in each other");
    if (!rc && e.kind == VFS_FOLDER) {
        PfNames l = {0};
        rc = vfs_list(v, path, NULL, pf_name, &l, err, errlen);
        for (uint64_t k = 0; k < l.n; k++) {
            if (!rc) { const size_t z = strlen(path) + strlen(l.p[k]) + 2; char *p = (char *)box_xmalloc(z); snprintf(p, z, "%s/%s", strcmp(path, "/") ? path : "", l.p[k]); rc = pf_remove(v, p, deep + 1, err, errlen); free(p); }
            free(l.p[k]);
        }
        free(l.p);
    }
    return rc ? rc : vfs_remove(v, path, err, errlen);
}
static int pf_with(LpOpt *o, const PfOp *op, Vfs *v, const void *data, uint64_t nd, WJBuf *b, char *err, size_t errlen) {
    const char *path = lp_text(o, "path"), *to = lp_text(o, "to"), *name = lp_text(o, "name");
    const uint64_t no = pf_n(o, "no"), id = pf_n(o, "id"), most = pf_n(o, "most");
    const int suspended = lp_flag(o, "suspended");
    PfList l = {b, 0, most};
    VfsReport r;
    uint64_t made = 0;
    int rc = o->rc;
    if (rc) return rc;
    memset(&r, 0, sizeof r);
#define PF_LISTED(call) do { vu_s(b, "["); rc = (call); vu_s(b, "]"); return rc; } while (0)
#define PF_MADE(key, call) do { if (o->rc) return o->rc; if (!(rc = (call))) pf_id(b, key, made); return rc; } while (0)
    switch (op->what) {
    case PF_STAT: { VfsEntry e; if (!(rc = vfs_stat(v, path, &e, err, errlen))) { vu_s(b, "{"); pf_entry(b, &e); } return rc; }
    case PF_LIST: { const char *after = lp_text(o, "after"); if (o->rc) return o->rc; PF_LISTED(vfs_list(v, path, after, pf_see, &l, err, errlen)); }
    case PF_FOLDER: { const int mode = pf_word(o, "mode", pf_mode, 0, 3, -1); const uint64_t perm = pf_n(o, "perm"); return o->rc ? o->rc : vfs_folder(v, path, mode, perm, err, errlen); }
    case PF_PUT: case PF_WRITE: case PF_ATTR_SET: {
        const uint8_t *p = NULL;
        uint8_t *own = NULL;
        uint64_t n = 0;
        const uint64_t start = pf_n(o, "start");
        if (!(rc = o->rc) && !(rc = pf_bytes(o, data, nd, &p, &n, &own)))
            rc = op->what == PF_PUT ? vfs_put(v, path, p, n, err, errlen) : op->what == PF_WRITE ? vfs_write(v, path, start, p, n, err, errlen) : vfs_attr_set(v, path, name, p, n, err, errlen);
        free(own);
        return rc;
    }
    case PF_READ: return pf_read(o, v, path, 0, b, err, errlen);
    case PF_VERSION_READ: return no ? pf_read(o, v, path, no, b, err, errlen) : lp_bad(o, "no", "the number of a version");
    case PF_CUT: { const uint64_t size = pf_n(o, "size"); return o->rc ? o->rc : vfs_cut(v, path, size, err, errlen); }
    case PF_REMOVE: { const int all = lp_flag(o, "all"); return o->rc ? o->rc : all ? pf_remove(v, path, 0, err, errlen) : vfs_remove(v, path, err, errlen); }
    case PF_MOVE: { const int over = lp_flag(o, "replace"); return o->rc ? o->rc : vfs_move(v, path, to, over, err, errlen); }
    case PF_LINK: { const char *t = lp_text(o, "target"); return o->rc ? o->rc : vfs_link(v, path, (const uint8_t *)t, strlen(t), err, errlen); }
    case PF_NAME: return vfs_name(v, path, to, err, errlen);
    case PF_TIME: { const int64_t t = pf_ns(o, "mtime_ms"); return o->rc ? o->rc : vfs_time(v, path, t, err, errlen); }
    case PF_ATTRS: PF_LISTED(vfs_attr_list(v, path, pf_attr, &l, err, errlen));
    case PF_ATTR: {
        uint8_t *p = (uint8_t *)box_xmalloc(VFS_ATTR_MOST);           /* none is larger */
        uint64_t n = 0;
        if (!(rc = vfs_attr_get(v, path, name, p, VFS_ATTR_MOST, &n, err, errlen))) wjb_put(b, p, n < VFS_ATTR_MOST ? n : VFS_ATTR_MOST);
        free(p);
        return rc;
    }
    case PF_ATTR_REMOVE: return vfs_attr_remove(v, path, name, err, errlen);
    case PF_VERSIONS: PF_LISTED(vfs_versions(v, path, pf_version, &l, err, errlen));
    case PF_VERSION_SAVE: PF_MADE("no", vfs_version_save(v, path, &made, err, errlen));
    case PF_VERSION_RESTORE: return vfs_version_restore(v, path, no, err, errlen);
    case PF_VERSION_DROP: return vfs_version_drop(v, path, no, err, errlen);
    case PF_VERSIONS_KEEP: { const uint64_t gap = (uint64_t)lp_in(o, o->x, "gap_ms", 60000, 0, INT64_MAX); if (!o->rc && most > VFS_VERSIONS_MOST) lp_bad(o, "most", "a number up to 1000"); return o->rc ? o->rc : vfs_versions_keep(v, (uint32_t)most, gap, err, errlen); }
    case PF_PERM: { const int mode = pf_word(o, "mode", pf_mode, 0, 3, -1); const uint64_t perm = pf_n(o, "perm"); return o->rc ? o->rc : vfs_perm(v, path, mode, perm, err, errlen); }
    case PF_OWNER: { const uint64_t owner = pf_somebody(o, v, "owner", err, errlen), group = pf_somebody(o, v, "group", err, errlen); return o->rc ? o->rc : vfs_owner(v, path, owner, group, err, errlen); }
    case PF_POLICY: { const uint64_t p = pf_n(o, "policy"); const int own = lp_flag(o, "own_grants"); return o->rc ? o->rc : vfs_policy(v, path, p, own, err, errlen); }
    case PF_RULES: PF_LISTED(vfs_rules(v, path, pf_rule, &l, err, errlen));
    case PF_RULE_ADD: {
        VfsRule x;
        memset(&x, 0, sizeof x);
        x.principal = pf_somebody(o, v, "principal", err, errlen); x.effect = pf_word(o, "effect", pf_effect, 1, 4, 0); x.reach = pf_word(o, "reach", pf_reach, 1, 4, VFS_BOTH); x.mask = (uint16_t)pf_bits(o, "rights", pf_right, 16);
        x.from = lp_in(o, o->x, "from_ms", VFS_EVER_FROM, INT64_MIN, INT64_MAX); x.to = lp_in(o, o->x, "to_ms", VFS_EVER_TO, INT64_MIN, INT64_MAX);
        PF_MADE("id", vfs_rule_add(v, path, &x, &made, err, errlen));
    }
    case PF_RULE_REMOVE: return vfs_rule_remove(v, path, id, err, errlen);
    case PF_WHY: {
        VfsWhy w;
        const uint64_t who = pf_somebody(o, v, "who", err, errlen);
        if (o->rc || (rc = vfs_why(v, path, who, &w, err, errlen))) return o->rc ? o->rc : rc;
        vu_s(b, "{"); pf_words(b, "rights", w.right, pf_right, 16); vu_f(b, ",\"class\":\"%s\",", pf_class[w.who >= 0 && w.who < 3 ? w.who : 2]); pf_words(b, "of_class", w.cls, pf_right, 16); vu_s(b, ",");
        pf_words(b, "grant", w.grant, pf_right, 16); vu_s(b, ","); pf_words(b, "limit", w.limit, pf_right, 16); vu_s(b, ","); pf_words(b, "deny", w.deny, pf_right, 16); vu_s(b, "}");
        return VU_OK;
    }
    case PF_USERS: PF_LISTED(vfs_principals(v, pf_user, &l, err, errlen));
    case PF_USER_ADD: {
        VfsPrincipal p;
        memset(&p, 0, sizeof p);
        p.name = name; p.kind = pf_word(o, "kind", pf_who, 1, 4, VFS_USER); p.tenant = pf_n(o, "tenant"); p.signin = pf_n(o, "signin");
        PF_MADE("id", vfs_principal_add(v, &p, &made, err, errlen));
    }
    case PF_USER_SUSPEND: { const uint64_t who = pf_somebody(o, v, "who", err, errlen); return o->rc ? o->rc : vfs_principal_suspend(v, who, suspended, err, errlen); }
    case PF_MEMBERS: PF_LISTED(vfs_members(v, pf_member, &l, err, errlen));
    case PF_MEMBER_ADD: case PF_MEMBER_REMOVE: {
        const VfsMember m = {pf_somebody(o, v, "member", err, errlen), pf_somebody(o, v, "of", err, errlen), lp_in(o, o->x, "from_ms", VFS_EVER_FROM, INT64_MIN, INT64_MAX), lp_in(o, o->x, "to_ms", VFS_EVER_TO, INT64_MIN, INT64_MAX)};
        return o->rc ? o->rc : op->what == PF_MEMBER_ADD ? vfs_member_add(v, &m, err, errlen) : vfs_member_remove(v, m.member, m.of, err, errlen);
    }
    case PF_TENANTS: PF_LISTED(vfs_tenants(v, pf_tenant, &l, err, errlen));
    case PF_TENANT_ADD: {
        VfsTenant t;
        memset(&t, 0, sizeof t);
        t.name = name; t.bytes_most = pf_n(o, "bytes_most"); t.entries_most = pf_n(o, "entries_most");
        PF_MADE("id", vfs_tenant_add(v, &t, &made, err, errlen));
    }
    case PF_TENANT_LIMITS: { const uint64_t bytes = pf_n(o, "bytes_most"), entries = pf_n(o, "entries_most"); return o->rc ? o->rc : vfs_tenant_limits(v, id, bytes, entries, err, errlen); }
    case PF_TENANT_SUSPEND: return vfs_tenant_suspend(v, id, suspended, err, errlen);
    case PF_TENANT_REMOVE: return vfs_tenant_remove(v, id, err, errlen);
    case PF_LOG: {
        int what = 0;
        if (lp_get(o, o->x, "what")) { what = (int)pf_bits(o, "what", pf_logs, 4); return o->rc ? o->rc : vfs_log(v, what, err, errlen); }
        if ((rc = vfs_logged(v, &what, err, errlen))) return rc;
        vu_s(b, "{"); pf_words(b, "what", (uint32_t)what, pf_logs, 4); vu_s(b, "}");
        return VU_OK;
    }
    case PF_DATA_FILES: return vfs_data_files(v, most, err, errlen);
    case PF_CHECK: { const int quick = lp_flag(o, "quick"); if (o->rc) return o->rc; rc = vfs_check(v, !quick, &r, err, errlen); break; }
    case PF_CLEAN: rc = vfs_clean(v, &r, err, errlen); break;
    case PF_JOIN: rc = vfs_join(v, NULL, &r, err, errlen); break;
    case PF_ALIKE: rc = vfs_alike(v, NULL, &r, err, errlen); break;
    default: return vu_fail(err, errlen, VU_E_ARG, "unknown call");
    }
    if (!rc) pf_report(b, &r);
    return rc;
#undef PF_LISTED
#undef PF_MADE
}
static int pf_care(LpOpt *o, const PfOp *op, WJBuf *b, char *err, size_t errlen) {
    int rc;
    if (op->what == PF_CARE) {
        const char *file = lp_text(o, "file");
        const VfsCare c = {(uint32_t)lp_in(o, o->x, "every_s", 0, 0, UINT32_MAX), lp_flag(o, "alike"), lp_flag(o, "join"), lp_flag(o, "clean"), lp_flag(o, "check")};
        VfsCaring *x = NULL;
        if (o->rc || (rc = vfs_care_start(file, &c, &x, err, errlen))) return o->rc ? o->rc : rc;
        pf_id(b, "care", pf_keep(NULL, x));
        return VU_OK;
    }
    const uint64_t id = pf_n(o, "care");
    if (o->rc) return o->rc;
    PfOpen *h = pf_take(id, 1);
    if (!h) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no task %llu", VU_U(id));
    if (op->what == PF_CARE_STOP) rc = pf_shut(h, err, errlen);
    else {
        VfsReport r;
        uint64_t rounds = 0;
        char e[400] = "";
        memset(&r, 0, sizeof r);
        const int code = vfs_care_state(h->care, &r, &rounds, e, sizeof e);      /* how the last round ended is the answer, not an error of this call */
        vu_s(b, "{"); ap_n(b, "rounds", rounds); vu_s(b, ","); ap_i(b, "code", code); vu_s(b, ","); ap_s(b, "error", e, strlen(e)); vu_s(b, ",\"last\":"); pf_report(b, &r); vu_s(b, "}");
        rc = VU_OK;
    }
    pf_give(h);
    return rc;
}
static int pf_open(LpOpt *o, const char *file, int change, Vfs **v, char *err, size_t errlen) {
    VfsOpt how;
    const int64_t idle = lp_in(o, o->x, "idle_ms", 0, -1, UINT32_MAX - 1ll);
    memset(&how, 0, sizeof how);
    how.read_only = !change || lp_flag(o, "read_only"); how.wait_ms = (uint32_t)lp_in(o, o->x, "wait_ms", 0, 0, UINT32_MAX); how.idle_ms = idle < 0 ? UINT32_MAX : (uint32_t)idle; how.level = (int)lp_in(o, o->x, "level", 0, 0, 22);
    if (o->rc) return o->rc;
    int rc = vfs_open(file, &how, v, err, errlen);
    if (rc) return rc;
    const uint64_t user = pf_somebody(o, *v, "user", err, errlen);    /* as the administrator */
    rc = o->rc ? o->rc : user ? vfs_as(*v, user, err, errlen) : VU_OK;
    if (rc) { char e[8]; vfs_close(*v, e, sizeof e); *v = NULL; }
    return rc;
}
static const PfOp *pf_check(LpOpt *o, const void *data) {            /* what every call needs, before anything is done */
    const char *t = lp_text(o, "do"), *file = lp_text(o, "file");
    const PfOp *op = NULL;
    if (o->rc) return NULL;
    for (size_t k = 0; t && k < sizeof pf_ops / sizeof *pf_ops; k++) if (!strcmp(pf_ops[k].name, t)) op = &pf_ops[k];
    if (!op) { o->rc = vu_fail(o->err, o->errlen, VU_E_ARG, t ? "'%.60s' is nothing that is done with a file system" : "'do' is needed%.0s", t ? t : ""); return NULL; }
    const uint64_t id = (uint64_t)lp_in(o, o->x, "handle", 0, 1, INT64_MAX);
    const int alone = op->what == PF_MAKE || op->what == PF_OPEN || op->what == PF_CARE, care = op->what == PF_CARE_STATE || op->what == PF_CARE_STOP;
    if (data && !op->bytes) lp_bad(o, "bytes", "for this call");
    if (!o->rc && file && (id || care)) lp_bad(o, "file", "for a call with a handle");
    if (!o->rc && id && (alone || care)) lp_bad(o, "handle", "for this");
    if (!o->rc && op->what == PF_CLOSE && !id) lp_bad(o, "handle", "given: it comes from 'open'");
    if (!o->rc && !care && !id && (!file || !*file)) lp_bad(o, "file", "given, nor is a handle");
    if (!o->rc && lp_get(o, o->x, "user") && (id || alone) && op->what != PF_OPEN) lp_bad(o, "user", "for this: it belongs to 'open', or to a call with a file");
    for (const char *s = op->need; *s && !o->rc;) {
        const size_t n = strcspn(s, " ");
        char key[24];
        snprintf(key, sizeof key, "%.*s", (int)n, s);
        if (strcmp(key, "file") && strcmp(key, "handle") && !lp_get(o, o->x, key)) lp_bad(o, key, "given");
        s += n; s += *s == ' ';
    }
    for (const char *const *k = (const char *const[]){"path", "to", "name", "target", NULL}; *k && !o->rc; k++) if (lp_get(o, o->x, *k)) lp_text(o, *k);      /* texts without a 0 in them */
    return o->rc ? NULL : op;
}
int vcol_port_fs(const char *options, uint64_t n, const void *data, uint64_t ndata, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o;
    WJBuf none = {0}, *b = out ? out : &none;
    const uint64_t was = b->n;
    int rc = lp_open(&o, options, n, PF_NAMES, err, errlen);
    const PfOp *op = rc ? NULL : pf_check(&o, data);
    if (!rc && !op) rc = o.rc;
    if (!rc) {
        const char *file = lp_text(&o, "file");
        const uint64_t id = pf_n(&o, "handle");
        if (op->what == PF_MAKE) { const int mode = pf_word(&o, "mode", pf_mode, 0, 3, VFS_LINUX); const uint64_t perm = pf_n(&o, "perm"); if (!(rc = o.rc)) rc = vfs_make(file, mode, perm, err, errlen); }
        else if (op->what == PF_CARE || op->what == PF_CARE_STATE || op->what == PF_CARE_STOP) rc = pf_care(&o, op, b, err, errlen);
        else if (id) {
            PfOpen *h = pf_take(id, 0);
            if (!h) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no open file system %llu", VU_U(id));
            else { rc = op->what == PF_CLOSE ? pf_shut(h, err, errlen) : pf_with(&o, op, h->v, data, ndata, b, err, errlen); pf_give(h); }
        } else {
            Vfs *v = NULL;
            if (!(rc = pf_open(&o, file, op->change, &v, err, errlen))) {
                if (op->what == PF_OPEN) pf_id(b, "handle", pf_keep(v, NULL));
                else {
                    char e[512] = "";
                    rc = pf_with(&o, op, v, data, ndata, b, err, errlen);
                    const int r = vfs_close(v, rc ? e : err, rc ? sizeof e : errlen);
                    if (!rc) rc = r;
                }
            }
        }
    }
    if (rc) b->n = was;                                               /* no half of a result */
    free(none.p);
    lp_close(&o);
    return rc;
}
