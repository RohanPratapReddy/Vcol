/* fs.c: part of vcol.c, which includes it behind fs/ and porting/tools/archive/archive.c (ap_n, ap_i, ap_s). See fs.h */
#include "fs.h"
#include "../../../utils/versioning/external/external.h"

enum { PFS_MAKE = 1, PFS_OPEN, PFS_CLOSE, PFS_STAT, PFS_LIST, PFS_FOLDER, PFS_PUT, PFS_WRITE, PFS_READ, PFS_CUT, PFS_REMOVE, PFS_MOVE, PFS_LINK, PFS_NAME, PFS_TIME, PFS_ATTRS, PFS_ATTR, PFS_ATTR_SET, PFS_ATTR_REMOVE,
       PFS_VERSIONS, PFS_VERSION_SAVE, PFS_VERSION_READ, PFS_VERSION_RESTORE, PFS_VERSION_DROP, PFS_VERSIONS_KEEP, PFS_PERM, PFS_OWNER, PFS_POLICY, PFS_RULES, PFS_RULE_ADD, PFS_RULE_REMOVE, PFS_WHY,
       PFS_USERS, PFS_USER_ADD, PFS_USER_SUSPEND, PFS_MEMBERS, PFS_MEMBER_ADD, PFS_MEMBER_REMOVE, PFS_TENANTS, PFS_TENANT_ADD, PFS_TENANT_LIMITS, PFS_TENANT_SUSPEND, PFS_TENANT_REMOVE,
       PFS_LOG, PFS_DATA_FILES, PFS_CHECK, PFS_CLEAN, PFS_JOIN, PFS_ALIKE, PFS_CARE, PFS_CARE_STATE, PFS_CARE_STOP, PFS_MANY, PFS_GIT, PFS_CODE };
typedef struct { const char *name; int what, change, bytes; const char *need; } PfOp;      /* change: the file is opened for writing. bytes: it takes some. need: what has to be there; "file" and "handle" alone are special */
static const PfOp pf_ops[] = {
    {"make", PFS_MAKE, 1, 0, "file"}, {"open", PFS_OPEN, 1, 0, "file"}, {"close", PFS_CLOSE, 0, 0, "handle"},
    {"stat", PFS_STAT, 0, 0, "path"}, {"list", PFS_LIST, 0, 0, "path"}, {"folder", PFS_FOLDER, 1, 0, "path"}, {"put", PFS_PUT, 1, 1, "path"}, {"write", PFS_WRITE, 1, 1, "path start"}, {"read", PFS_READ, 0, 0, "path"},
    {"cut", PFS_CUT, 1, 0, "path size"}, {"remove", PFS_REMOVE, 1, 0, "path"}, {"move", PFS_MOVE, 1, 0, "path to"}, {"link", PFS_LINK, 1, 0, "path target"}, {"name", PFS_NAME, 1, 0, "path to"},
    {"time", PFS_TIME, 1, 0, "path mtime_ms"}, {"attrs", PFS_ATTRS, 0, 0, "path"}, {"attr", PFS_ATTR, 0, 0, "path name"}, {"attr_set", PFS_ATTR_SET, 1, 1, "path name"}, {"attr_remove", PFS_ATTR_REMOVE, 1, 0, "path name"},
    {"versions", PFS_VERSIONS, 0, 0, "path"}, {"version_save", PFS_VERSION_SAVE, 1, 0, "path"}, {"version_read", PFS_VERSION_READ, 0, 0, "path no"}, {"version_restore", PFS_VERSION_RESTORE, 1, 0, "path no"},
    {"version_drop", PFS_VERSION_DROP, 1, 0, "path"}, {"versions_keep", PFS_VERSIONS_KEEP, 1, 0, "most"}, {"perm", PFS_PERM, 1, 0, "path mode perm"}, {"owner", PFS_OWNER, 1, 0, "path owner"},
    {"policy", PFS_POLICY, 1, 0, "path policy"}, {"rules", PFS_RULES, 0, 0, "path"}, {"rule_add", PFS_RULE_ADD, 1, 0, "path principal effect rights"}, {"rule_remove", PFS_RULE_REMOVE, 1, 0, "path id"},
    {"why", PFS_WHY, 0, 0, "path"}, {"users", PFS_USERS, 0, 0, ""}, {"user_add", PFS_USER_ADD, 1, 0, "name"}, {"user_suspend", PFS_USER_SUSPEND, 1, 0, "who suspended"}, {"members", PFS_MEMBERS, 0, 0, ""},
    {"member_add", PFS_MEMBER_ADD, 1, 0, "member of"}, {"member_remove", PFS_MEMBER_REMOVE, 1, 0, "member of"}, {"tenants", PFS_TENANTS, 0, 0, ""}, {"tenant_add", PFS_TENANT_ADD, 1, 0, "name"},
    {"tenant_limits", PFS_TENANT_LIMITS, 1, 0, "id bytes_most entries_most"}, {"tenant_suspend", PFS_TENANT_SUSPEND, 1, 0, "id suspended"}, {"tenant_remove", PFS_TENANT_REMOVE, 1, 0, "id"},
    {"log", PFS_LOG, 1, 0, ""}, {"data_files", PFS_DATA_FILES, 1, 0, "most"}, {"check", PFS_CHECK, 0, 0, ""}, {"clean", PFS_CLEAN, 1, 0, ""}, {"join", PFS_JOIN, 1, 0, ""}, {"alike", PFS_ALIKE, 1, 0, ""},
    {"many", PFS_MANY, 1, 1, "entries"}, {"git", PFS_GIT, 1, 0, "ask"}, {"code", PFS_CODE, 1, 0, "ask"}, {"care", PFS_CARE, 0, 0, "file"}, {"care_state", PFS_CARE_STATE, 0, 0, "care"}, {"care_stop", PFS_CARE_STOP, 0, 0, "care"}
};
#define PFS_NAMES " do file handle path user read_only wait_ms idle_ms level mode perm after most text data64 start count size all to replace target name mtime_ms no gap_ms owner group policy own_grants" \
    " principal effect rights reach from_ms to_ms id who kind tenant signin suspended member of bytes_most entries_most what quick care every_s alike join clean check entries ask "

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

#define PFS_PIECE (1u << 20)
static int pf_read(LpOpt *o, Vfs *v, const char *path, uint64_t no, WJBuf *b, char *err, size_t errlen) {      /* no: of this version, 0: of the file */
    const uint64_t start = pf_n(o, "start");
    const int64_t count = lp_in(o, o->x, "count", -1, -1, INT64_MAX);
    const uint64_t want = count < 0 ? UINT64_MAX : (uint64_t)count;
    uint64_t got = 0;
    int rc = o->rc;
    if (rc) return rc;
    if (no) {                                                         /* a version never changes: in pieces */
        uint8_t *p = (uint8_t *)box_xmalloc(PFS_PIECE);
        for (uint64_t at = 0; at < want; at += got) {
            const uint64_t n = want - at < PFS_PIECE ? want - at : PFS_PIECE;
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
/* {"path","kind","size","target","letters"} of each, and the bytes of all files one after the other */
static int pf_many(LpOpt *o, Vfs *v, const uint8_t *data, uint64_t nd, WJBuf *b, char *err, size_t errlen) {
    const int64_t x = ov_get(&o->d, o->x, "entries");
    if (o->d.node[x].t != WJ_ARR) return lp_bad(o, "entries", "a list");
    const uint32_t n = o->d.node[x].n;
    VfsItem *it = (VfsItem *)box_xcalloc(((size_t)n + 1) * sizeof *it);
    uint64_t at = (uint64_t)x + 1, used = 0;
    uint32_t done = 0;
    for (uint32_t k = 0; k < n && !o->rc; k++, at = wj_next(&o->d, at)) {
        if (o->d.node[at].t != WJ_OBJ) { lp_bad(o, "entries", "a list of objects"); break; }
        if (lp_known(o, (int64_t)at, " path kind size target letters ")) break;
        const WJNode *path = lp_get(o, (int64_t)at, "path"), *kind = lp_get(o, (int64_t)at, "kind"), *to = lp_get(o, (int64_t)at, "target");
        const char *w = kind ? lp_node_text(o, kind, "kind") : "file";
        const uint64_t size = (uint64_t)lp_in(o, (int64_t)at, "size", 0, 0, INT64_MAX);
        it[k].path = path ? lp_node_text(o, path, "path") : NULL;
        it[k].letters = (int)lp_in(o, (int64_t)at, "letters", -1, 0, 0777);
        if (o->rc) break;
        if (!it[k].path) { lp_bad(o, "path", "in every entry"); break; }
        while (it[k].kind < 4 && strcmp(w, pf_kind[it[k].kind])) it[k].kind++;
        if (it[k].kind == 4) { lp_bad(o, "kind", "\"file\", \"folder\", \"link\" or \"\""); break; }
        if (it[k].kind == VFS_LINK) { const char *t = to ? lp_node_text(o, to, "target") : NULL; if (!t) { lp_bad(o, "target", "there, and a link needs one"); break; } it[k].p = (const uint8_t *)t; it[k].n = strlen(t); }
        else if (to || (size && it[k].kind != VFS_FILE)) lp_bad(o, to ? "target" : "size", "for this kind");
        else if (size > nd - used) lp_bad(o, "size", "within the bytes that were given");
        else if (it[k].kind == VFS_FILE) { it[k].p = data ? data + used : (const uint8_t *)""; it[k].n = size; used += size; }
    }
    if (!o->rc && used != nd) lp_bad(o, "size", "all of the bytes that were given: some belong to no file");
    int rc = o->rc;
    if (!rc && (rc = vfs_many(v, it, n, &done, err, errlen)) && err && errlen) { char e[600]; snprintf(e, sizeof e, "%s", err); vu_fail(err, errlen, rc, "%u of %u entries are in: %s", done, n, e); }
    if (!rc) { vu_s(b, "{\"done\":"); vu_f(b, "%u", done); vu_s(b, "}"); }
    free(it);
    return rc;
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
#define PFS_LISTED(call) do { vu_s(b, "["); rc = (call); vu_s(b, "]"); return rc; } while (0)
#define PFS_MADE(key, call) do { if (o->rc) return o->rc; if (!(rc = (call))) pf_id(b, key, made); return rc; } while (0)
    switch (op->what) {
    case PFS_STAT: { VfsEntry e; if (!(rc = vfs_stat(v, path, &e, err, errlen))) { vu_s(b, "{"); pf_entry(b, &e); } return rc; }
    case PFS_LIST: { const char *after = lp_text(o, "after"); if (o->rc) return o->rc; PFS_LISTED(vfs_list(v, path, after, pf_see, &l, err, errlen)); }
    case PFS_FOLDER: { const int mode = pf_word(o, "mode", pf_mode, 0, 3, -1); const uint64_t perm = pf_n(o, "perm"); return o->rc ? o->rc : vfs_folder(v, path, mode, perm, err, errlen); }
    case PFS_PUT: case PFS_WRITE: case PFS_ATTR_SET: {
        const uint8_t *p = NULL;
        uint8_t *own = NULL;
        uint64_t n = 0;
        const uint64_t start = pf_n(o, "start");
        if (!(rc = o->rc) && !(rc = pf_bytes(o, data, nd, &p, &n, &own)))
            rc = op->what == PFS_PUT ? vfs_put(v, path, p, n, err, errlen) : op->what == PFS_WRITE ? vfs_write(v, path, start, p, n, err, errlen) : vfs_attr_set(v, path, name, p, n, err, errlen);
        free(own);
        return rc;
    }
    case PFS_MANY: return pf_many(o, v, (const uint8_t *)data, nd, b, err, errlen);
    case PFS_READ: return pf_read(o, v, path, 0, b, err, errlen);
    case PFS_VERSION_READ: return no ? pf_read(o, v, path, no, b, err, errlen) : lp_bad(o, "no", "the number of a version");
    case PFS_CUT: { const uint64_t size = pf_n(o, "size"); return o->rc ? o->rc : vfs_cut(v, path, size, err, errlen); }
    case PFS_REMOVE: { const int all = lp_flag(o, "all"); return o->rc ? o->rc : all ? pf_remove(v, path, 0, err, errlen) : vfs_remove(v, path, err, errlen); }
    case PFS_MOVE: { const int over = lp_flag(o, "replace"); return o->rc ? o->rc : vfs_move(v, path, to, over, err, errlen); }
    case PFS_LINK: { const char *t = lp_text(o, "target"); return o->rc ? o->rc : vfs_link(v, path, (const uint8_t *)t, strlen(t), err, errlen); }
    case PFS_NAME: return vfs_name(v, path, to, err, errlen);
    case PFS_TIME: { const int64_t t = pf_ns(o, "mtime_ms"); return o->rc ? o->rc : vfs_time(v, path, t, err, errlen); }
    case PFS_ATTRS: PFS_LISTED(vfs_attr_list(v, path, pf_attr, &l, err, errlen));
    case PFS_ATTR: {
        uint8_t *p = (uint8_t *)box_xmalloc(VFS_ATTR_MOST);           /* none is larger */
        uint64_t n = 0;
        if (!(rc = vfs_attr_get(v, path, name, p, VFS_ATTR_MOST, &n, err, errlen))) wjb_put(b, p, n < VFS_ATTR_MOST ? n : VFS_ATTR_MOST);
        free(p);
        return rc;
    }
    case PFS_ATTR_REMOVE: return vfs_attr_remove(v, path, name, err, errlen);
    case PFS_VERSIONS: PFS_LISTED(vfs_versions(v, path, pf_version, &l, err, errlen));
    case PFS_VERSION_SAVE: PFS_MADE("no", vfs_version_save(v, path, &made, err, errlen));
    case PFS_VERSION_RESTORE: return vfs_version_restore(v, path, no, err, errlen);
    case PFS_VERSION_DROP: return vfs_version_drop(v, path, no, err, errlen);
    case PFS_VERSIONS_KEEP: { const uint64_t gap = (uint64_t)lp_in(o, o->x, "gap_ms", 60000, 0, INT64_MAX); if (!o->rc && most > VFS_VERSIONS_MOST) lp_bad(o, "most", "a number up to 1000"); return o->rc ? o->rc : vfs_versions_keep(v, (uint32_t)most, gap, err, errlen); }
    case PFS_PERM: { const int mode = pf_word(o, "mode", pf_mode, 0, 3, -1); const uint64_t perm = pf_n(o, "perm"); return o->rc ? o->rc : vfs_perm(v, path, mode, perm, err, errlen); }
    case PFS_OWNER: { const uint64_t owner = pf_somebody(o, v, "owner", err, errlen), group = pf_somebody(o, v, "group", err, errlen); return o->rc ? o->rc : vfs_owner(v, path, owner, group, err, errlen); }
    case PFS_POLICY: { const uint64_t p = pf_n(o, "policy"); const int own = lp_flag(o, "own_grants"); return o->rc ? o->rc : vfs_policy(v, path, p, own, err, errlen); }
    case PFS_RULES: PFS_LISTED(vfs_rules(v, path, pf_rule, &l, err, errlen));
    case PFS_RULE_ADD: {
        VfsRule x;
        memset(&x, 0, sizeof x);
        x.principal = pf_somebody(o, v, "principal", err, errlen); x.effect = pf_word(o, "effect", pf_effect, 1, 4, 0); x.reach = pf_word(o, "reach", pf_reach, 1, 4, VFS_BOTH); x.mask = (uint16_t)pf_bits(o, "rights", pf_right, 16);
        x.from = lp_in(o, o->x, "from_ms", VFS_EVER_FROM, INT64_MIN, INT64_MAX); x.to = lp_in(o, o->x, "to_ms", VFS_EVER_TO, INT64_MIN, INT64_MAX);
        PFS_MADE("id", vfs_rule_add(v, path, &x, &made, err, errlen));
    }
    case PFS_RULE_REMOVE: return vfs_rule_remove(v, path, id, err, errlen);
    case PFS_WHY: {
        VfsWhy w;
        const uint64_t who = pf_somebody(o, v, "who", err, errlen);
        if (o->rc || (rc = vfs_why(v, path, who, &w, err, errlen))) return o->rc ? o->rc : rc;
        vu_s(b, "{"); pf_words(b, "rights", w.right, pf_right, 16); vu_f(b, ",\"class\":\"%s\",", pf_class[w.who >= 0 && w.who < 3 ? w.who : 2]); pf_words(b, "of_class", w.cls, pf_right, 16); vu_s(b, ",");
        pf_words(b, "grant", w.grant, pf_right, 16); vu_s(b, ","); pf_words(b, "limit", w.limit, pf_right, 16); vu_s(b, ","); pf_words(b, "deny", w.deny, pf_right, 16); vu_s(b, "}");
        return VU_OK;
    }
    case PFS_USERS: PFS_LISTED(vfs_principals(v, pf_user, &l, err, errlen));
    case PFS_USER_ADD: {
        VfsPrincipal p;
        memset(&p, 0, sizeof p);
        p.name = name; p.kind = pf_word(o, "kind", pf_who, 1, 4, VFS_USER); p.tenant = pf_n(o, "tenant"); p.signin = pf_n(o, "signin");
        PFS_MADE("id", vfs_principal_add(v, &p, &made, err, errlen));
    }
    case PFS_USER_SUSPEND: { const uint64_t who = pf_somebody(o, v, "who", err, errlen); return o->rc ? o->rc : vfs_principal_suspend(v, who, suspended, err, errlen); }
    case PFS_MEMBERS: PFS_LISTED(vfs_members(v, pf_member, &l, err, errlen));
    case PFS_MEMBER_ADD: case PFS_MEMBER_REMOVE: {
        const VfsMember m = {pf_somebody(o, v, "member", err, errlen), pf_somebody(o, v, "of", err, errlen), lp_in(o, o->x, "from_ms", VFS_EVER_FROM, INT64_MIN, INT64_MAX), lp_in(o, o->x, "to_ms", VFS_EVER_TO, INT64_MIN, INT64_MAX)};
        return o->rc ? o->rc : op->what == PFS_MEMBER_ADD ? vfs_member_add(v, &m, err, errlen) : vfs_member_remove(v, m.member, m.of, err, errlen);
    }
    case PFS_TENANTS: PFS_LISTED(vfs_tenants(v, pf_tenant, &l, err, errlen));
    case PFS_TENANT_ADD: {
        VfsTenant t;
        memset(&t, 0, sizeof t);
        t.name = name; t.bytes_most = pf_n(o, "bytes_most"); t.entries_most = pf_n(o, "entries_most");
        PFS_MADE("id", vfs_tenant_add(v, &t, &made, err, errlen));
    }
    case PFS_TENANT_LIMITS: { const uint64_t bytes = pf_n(o, "bytes_most"), entries = pf_n(o, "entries_most"); return o->rc ? o->rc : vfs_tenant_limits(v, id, bytes, entries, err, errlen); }
    case PFS_TENANT_SUSPEND: return vfs_tenant_suspend(v, id, suspended, err, errlen);
    case PFS_TENANT_REMOVE: return vfs_tenant_remove(v, id, err, errlen);
    case PFS_LOG: {
        int what = 0;
        if (lp_get(o, o->x, "what")) { what = (int)pf_bits(o, "what", pf_logs, 4); return o->rc ? o->rc : vfs_log(v, what, err, errlen); }
        if ((rc = vfs_logged(v, &what, err, errlen))) return rc;
        vu_s(b, "{"); pf_words(b, "what", (uint32_t)what, pf_logs, 4); vu_s(b, "}");
        return VU_OK;
    }
    case PFS_GIT: case PFS_CODE: {                                    /* the answer is that of vcol_git or vcol_code, as it is */
        const int64_t x = ov_get(&o->d, o->x, "ask");
        WJBuf ask = {0};
        if (x < 0 || o->d.node[x].t != WJ_OBJ) return lp_bad(o, "ask", "an object: {\"do\": ..}");
        wj_dump(&o->d, (uint64_t)x, 0, &ask);
        rc = (op->what == PFS_GIT ? vcol_git : vcol_code)(v, (const char *)ask.p, ask.n, b, err, errlen);
        free(ask.p);
        return rc;
    }
    case PFS_DATA_FILES: return vfs_data_files(v, most, err, errlen);
    case PFS_CHECK: { const int quick = lp_flag(o, "quick"); if (o->rc) return o->rc; rc = vfs_check(v, !quick, &r, err, errlen); break; }
    case PFS_CLEAN: rc = vfs_clean(v, &r, err, errlen); break;
    case PFS_JOIN: rc = vfs_join(v, NULL, &r, err, errlen); break;
    case PFS_ALIKE: rc = vfs_alike(v, NULL, &r, err, errlen); break;
    default: return vu_fail(err, errlen, VU_E_ARG, "unknown call");
    }
    if (!rc) pf_report(b, &r);
    return rc;
#undef PFS_LISTED
#undef PFS_MADE
}
static int pf_care(LpOpt *o, const PfOp *op, WJBuf *b, char *err, size_t errlen) {
    int rc;
    if (op->what == PFS_CARE) {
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
    if (op->what == PFS_CARE_STOP) rc = pf_shut(h, err, errlen);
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
    const int alone = op->what == PFS_MAKE || op->what == PFS_OPEN || op->what == PFS_CARE, care = op->what == PFS_CARE_STATE || op->what == PFS_CARE_STOP;
    if (data && !op->bytes) lp_bad(o, "bytes", "for this call");
    if (!o->rc && file && (id || care)) lp_bad(o, "file", "for a call with a handle");
    if (!o->rc && id && (alone || care)) lp_bad(o, "handle", "for this");
    if (!o->rc && op->what == PFS_CLOSE && !id) lp_bad(o, "handle", "given: it comes from 'open'");
    if (!o->rc && !care && !id && (!file || !*file)) lp_bad(o, "file", "given, nor is a handle");
    if (!o->rc && lp_get(o, o->x, "user") && (id || alone) && op->what != PFS_OPEN) lp_bad(o, "user", "for this: it belongs to 'open', or to a call with a file");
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
    int rc = lp_open(&o, options, n, PFS_NAMES, err, errlen);
    const PfOp *op = rc ? NULL : pf_check(&o, data);
    if (!rc && !op) rc = o.rc;
    if (!rc) {
        const char *file = lp_text(&o, "file");
        const uint64_t id = pf_n(&o, "handle");
        if (op->what == PFS_MAKE) { const int mode = pf_word(&o, "mode", pf_mode, 0, 3, VFS_LINUX); const uint64_t perm = pf_n(&o, "perm"); if (!(rc = o.rc)) rc = vfs_make(file, mode, perm, err, errlen); }
        else if (op->what == PFS_CARE || op->what == PFS_CARE_STATE || op->what == PFS_CARE_STOP) rc = pf_care(&o, op, b, err, errlen);
        else if (id) {
            PfOpen *h = pf_take(id, 0);
            if (!h) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no open file system %llu", VU_U(id));
            else { rc = op->what == PFS_CLOSE ? pf_shut(h, err, errlen) : pf_with(&o, op, h->v, data, ndata, b, err, errlen); pf_give(h); }
        } else {
            Vfs *v = NULL;
            if (!(rc = pf_open(&o, file, op->change, &v, err, errlen))) {
                if (op->what == PFS_OPEN) pf_id(b, "handle", pf_keep(v, NULL));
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
