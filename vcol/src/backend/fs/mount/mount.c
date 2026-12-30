/* mount.c: the core of a mounted file system (mount.h): numbers for entries, open files, bytes that wait to be written. Part of vcol.c.
 * NUMBERS. The number of an entry is its id, which is never given a second time. A node keeps the names under which the entry was seen, each with the node of its folder; the path is put together
 *   from them. Another program may have moved the entry since: so every call says which id it means (Vfs.want), and finds nothing when something else is there now.
 * LOCKS, in this order: names (shared by all calls, alone for those that change a name), the bytes of a file (VmtNode.mu), then for a moment either the table of nodes (Vmt.mu) or a Vfs.
 * RIGHTS are looked at by fs.c, at every call. Reading and writing an open file is the exception: there they were looked at when it was opened, as everywhere. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_mount_part_of_vcol_c;
#else
#include "mount.h"

#define VMT_READERS 4
#define VMT_FILE_WAITS (8ull << 20)
#define VMT_ALL_WAITS (32ull << 20)
#define VMT_PARTS 1024u
#define VMT_CHUNK 512u                                                /* entries of an open folder in memory */
#define VMT_HIDDEN ".vcol-open-"

typedef struct VmtNode VmtNode;
typedef struct { VmtNode *in; char *s; } VmtName;
typedef struct { uint64_t at, n, cap; uint8_t *p; } VmtPart;
struct VmtNode {
    uint64_t no; VmtNode *next;                                       /* 1: the top folder */
    uint64_t looks; uint32_t pins, kids, open;                        /* it stays as long as one of them is not 0. kids: names that lie in it */
    uint16_t first;                                                   /* rights that who made the file has when it is opened for the first time, whatever its letters say: open(O_CREAT, 0444) */
    VmtName *name; uint32_t nname; int hidden;                        /* the last one that was seen first. hidden: it was deleted and is still open */
    pthread_mutex_t mu;                                               /* for the rest */
    VmtPart *part; uint32_t npart, cpart; uint64_t bytes, since, last; int64_t mtime; int bad;      /* rising, none touches another. bad: what went wrong while nobody was waiting for it */
};
struct VmtHandle {
    VmtNode *node; int how;
    pthread_mutex_t mu; VmtEntry *e; uint32_t n; uint64_t at; int end; char *last;      /* a folder: entries at .. at + n - 1 */
};
typedef struct { Vfs *v; pthread_mutex_t mu; } VmtSlot;
struct Vmt {
    VmtOpt o; uint64_t top;                                           /* the id of the top folder */
    VmtSlot r[VMT_READERS], w; uint32_t turn;
    pthread_rwlock_t names;
    pthread_mutex_t mu; VmtNode **bucket; uint64_t nbucket, nnode; uint64_t *late; uint32_t nlate, clate; uint64_t waits;
    char *file; VcolAutosave save; uint64_t asked;                     /* by the thread that calls vmt_autosave */
};

/* ================================================================ nodes. All with m->mu */

static VmtNode *vmt_at(Vmt *m, uint64_t no) { VmtNode *n = m->bucket[no & (m->nbucket - 1)]; while (n && n->no != no) n = n->next; return n; }
static void vmt_drop(Vmt *m, VmtNode *n) {                            /* when nobody needs it; then its folder, perhaps */
    while (n && n->no != 1 && !n->looks && !n->pins && !n->kids && !n->open) {
        VmtNode **q = &m->bucket[n->no & (m->nbucket - 1)], *up = NULL;
        while (*q != n) q = &(*q)->next;
        *q = n->next; m->nnode--;
        for (uint32_t k = 0; k < n->nname; k++) {
            VmtNode *in = n->name[k].in;
            in->kids--; free(n->name[k].s);
            if (k + 1 < n->nname) vmt_drop(m, in); else up = in;
        }
        for (uint32_t k = 0; k < n->npart; k++) free(n->part[k].p);
        pthread_mutex_destroy(&n->mu); free(n->part); free(n->name); free(n);
        n = up;
    }
}
static VmtNode *vmt_new(Vmt *m, uint64_t no) {
    if (m->nnode >= m->nbucket) {
        const uint64_t size = 2 * m->nbucket;
        VmtNode **q = (VmtNode **)box_xcalloc((size_t)size * sizeof *q);
        for (uint64_t k = 0; k < m->nbucket; k++) for (VmtNode *x = m->bucket[k], *z; x; x = z) { z = x->next; x->next = q[x->no & (size - 1)]; q[x->no & (size - 1)] = x; }
        free(m->bucket); m->bucket = q; m->nbucket = size;
    }
    VmtNode *n = (VmtNode *)box_xcalloc(sizeof *n);
    n->no = no; pthread_mutex_init(&n->mu, NULL);
    n->next = m->bucket[no & (m->nbucket - 1)]; m->bucket[no & (m->nbucket - 1)] = n; m->nnode++;
    return n;
}
static void vmt_unname(Vmt *m, VmtNode *n, VmtNode *in, const char *s) {
    for (uint32_t k = 0; k < n->nname; k++) {
        if (n->name[k].in != in || strcmp(n->name[k].s, s)) continue;
        free(n->name[k].s);
        memmove(&n->name[k], &n->name[k + 1], (size_t)(n->nname - k - 1) * sizeof *n->name);
        n->nname--; in->kids--;
        vmt_drop(m, in);
        return;
    }
}
static void vmt_named(Vmt *m, VmtNode *n, VmtNode *in, const char *s) {      /* seen under this name just now */
    if (n->nname && n->name[0].in == in && !strcmp(n->name[0].s, s)) return;
    in->kids++;                                                       /* first: so that it does not go in vmt_unname */
    vmt_unname(m, n, in, s);
    if (n->nname >= 16) vmt_unname(m, n, n->name[n->nname - 1].in, n->name[n->nname - 1].s);      /* more are not needed to find it */
    VmtName *q = (VmtName *)box_xmalloc(((size_t)n->nname + 1) * sizeof *q);
    if (n->nname) memcpy(q + 1, n->name, (size_t)n->nname * sizeof *q);
    q[0].in = in; q[0].s = (char *)fst_dup(s, strlen(s));
    free(n->name); n->name = q; n->nname++;
}
/* the path of a node, with a name behind it (or NULL). free(). NULL: no name of it is known any more */
static char *vmt_path(Vmt *m, const VmtNode *n, const char *name) {
    const char *s[VFS_DEEP_MOST + 2];
    uint32_t k = 0;
    size_t len = 2;
    if (name) { s[k++] = name; len += strlen(name) + 1; }
    pthread_mutex_lock(&m->mu);
    for (; n->no != 1; n = n->name[0].in) {
        if (!n->nname || k > VFS_DEEP_MOST) { pthread_mutex_unlock(&m->mu); return NULL; }
        s[k++] = n->name[0].s; len += strlen(n->name[0].s) + 1;
    }
    char *p = (char *)box_xmalloc(len), *q = p;
    if (!k) *q++ = '/';
    while (k) { const size_t z = strlen(s[--k]); *q++ = '/'; memcpy(q, s[k], z); q += z; }
    *q = 0;
    pthread_mutex_unlock(&m->mu);
    return p;
}
static VmtNode *vmt_get(Vmt *m, uint64_t no) { pthread_mutex_lock(&m->mu); VmtNode *n = vmt_at(m, no); if (n) n->pins++; pthread_mutex_unlock(&m->mu); return n; }      /* then vmt_put */
static void vmt_put(Vmt *m, VmtNode *n) { if (!n) return; pthread_mutex_lock(&m->mu); n->pins--; vmt_drop(m, n); pthread_mutex_unlock(&m->mu); }

static VmtSlot *vmt_reader(Vmt *m) {                                  /* one that is free, or the next one in turn. Then vmt_done */
    for (uint32_t k = 0; k < VMT_READERS; k++) if (!pthread_mutex_trylock(&m->r[k].mu)) return &m->r[k];
    pthread_mutex_lock(&m->mu);
    VmtSlot *s = &m->r[m->turn++ % VMT_READERS];
    pthread_mutex_unlock(&m->mu);
    pthread_mutex_lock(&s->mu);
    return s;
}
static int vmt_writer(Vmt *m, VmtSlot **s, char *err, size_t errlen) {
    if (m->o.read_only) return vu_fail(err, errlen, VU_E_PERM, "it is mounted for reading only");
    pthread_mutex_lock(&m->w.mu);
    *s = &m->w;
    return VU_OK;
}
static void vmt_done(VmtSlot *s) { s->v->want = 0; pthread_mutex_unlock(&s->mu); }
static uint64_t vmt_id(const Vmt *m, const VmtNode *n) { return n->no == 1 ? m->top : n->no; }
static uint64_t vmt_no(const Vmt *m, uint64_t id) { return id == m->top ? 1 : id; }
static int vmt_stale(char *err, size_t errlen) { return vu_fail(err, errlen, VU_E_NOTFOUND, "the entry is no longer where it was"); }
static int vmt_name_ok(const char *s, char *err, size_t errlen) { return strncmp(s, VMT_HIDDEN, sizeof VMT_HIDDEN - 1) ? VU_OK : vu_fail(err, errlen, VU_E_ARG, "names that begin with %s are for files that were deleted and are still open", VMT_HIDDEN); }

/* ================================================================ what is known of an entry */

static void vmt_say(const Vmt *m, const VfsEntry *e, VmtAttr *o) {
    uint64_t p;
    memset(o, 0, sizeof *o);
    o->no = vmt_no(m, e->id); o->size = e->kind == VFS_LINK ? e->target_len : e->size; o->names = e->names; o->mtime = e->mtime; o->kind = e->kind; o->right = e->right;
    o->mine = e->owner == (m->o.user ? m->o.user : VFS_ADMIN);
    o->mode = vfs_perm_convert(e->mode, e->perm, VFS_LINUX, e->kind, &p, NULL) ? 0 : (uint32_t)(p & 07777);
}
static int vmt_stat(Vmt *m, const char *path, uint64_t want, VmtAttr *o, int *mode, char *err, size_t errlen) {      /* mode (or NULL): VFS_LINUX .. */
    VfsEntry e;
    VmtSlot *s = vmt_reader(m);
    s->v->want = want;
    const int rc = vfs_stat(s->v, path, &e, err, errlen);
    if (!rc) { vmt_say(m, &e, o); if (mode) *mode = e.mode; }
    vmt_done(s);
    return rc;
}
static uint64_t vmt_part_end(const VmtNode *n) { return n->npart ? n->part[n->npart - 1].at + n->part[n->npart - 1].n : 0; }
static void vmt_newer(VmtNode *n, VmtAttr *o) {                       /* what waits counts, too */
    pthread_mutex_lock(&n->mu);
    if (n->npart) { if (vmt_part_end(n) > o->size) o->size = vmt_part_end(n); o->mtime = n->mtime; }
    pthread_mutex_unlock(&n->mu);
}
static int vmt_known(Vmt *m, VmtNode *n, VmtAttr *o, int *mode, char *err, size_t errlen) {      /* with names */
    char *p = vmt_path(m, n, NULL);
    const int rc = p ? vmt_stat(m, p, vmt_id(m, n), o, mode, err, errlen) : vmt_stale(err, errlen);
    free(p);
    if (!rc) vmt_newer(n, o);
    return rc;
}
static VmtNode *vmt_give(Vmt *m, VmtNode *in, const char *name, uint64_t no) {      /* the number is given out once more */
    pthread_mutex_lock(&m->mu);
    VmtNode *n = vmt_at(m, no);
    if (!n) n = vmt_new(m, no);
    n->looks++;
    if (no != 1) vmt_named(m, n, in, name);
    pthread_mutex_unlock(&m->mu);
    return n;
}
/* every call with a number: names are held shared, or alone. Then VMT_OUT */
#define VMT_IN(no, alone) VU_ERR; VmtNode *n = vmt_get(m, no); if (!n) return vmt_stale(err, errlen); if (alone) pthread_rwlock_wrlock(&m->names); else pthread_rwlock_rdlock(&m->names); int rc = VU_OK
#define VMT_OUT() do { pthread_rwlock_unlock(&m->names); vmt_put(m, n); return rc; } while (0)

int vmt_attr(Vmt *m, uint64_t no, VmtAttr *out, char *err, size_t errlen) { VMT_IN(no, 0); rc = vmt_known(m, n, out, NULL, err, errlen); VMT_OUT(); }
static int vmt_look(Vmt *m, VmtNode *n, const char *name, VmtAttr *out, char *err, size_t errlen) {
    char *p = vmt_path(m, n, name);
    const int rc = p ? vmt_stat(m, p, 0, out, NULL, err, errlen) : vmt_stale(err, errlen);
    free(p);
    if (!rc) vmt_newer(vmt_give(m, n, name, out->no), out);
    return rc;
}
int vmt_lookup(Vmt *m, uint64_t in, const char *name, VmtAttr *out, char *err, size_t errlen) {
    VMT_IN(in, 0);
    rc = strncmp(name, VMT_HIDDEN, sizeof VMT_HIDDEN - 1) ? vmt_look(m, n, name, out, err, errlen) : vu_fail(err, errlen, VU_E_NOTFOUND, "'%s' is not there", name);
    VMT_OUT();
}
int vmt_up(Vmt *m, uint64_t no, VmtAttr *out, char *err, size_t errlen) {
    VMT_IN(no, 0);
    pthread_mutex_lock(&m->mu);
    VmtNode *up = no == 1 ? n : n->nname ? n->name[0].in : NULL;
    if (up) up->looks++;
    pthread_mutex_unlock(&m->mu);
    rc = up ? vmt_known(m, up, out, NULL, err, errlen) : vmt_stale(err, errlen);
    if (rc && up) vmt_forget(m, up->no, 1);
    VMT_OUT();
}
int vmt_may(Vmt *m, uint64_t in, const char *name, uint16_t bit, char *err, size_t errlen) {
    VMT_IN(in, 0);
    char *p = vmt_path(m, n, name);
    if (!p) rc = vmt_stale(err, errlen);
    else { VmtSlot *s = vmt_reader(m); rc = fsk_may(s->v, p, bit, err, errlen); vmt_done(s); }
    free(p);
    VMT_OUT();
}
void vmt_forget(Vmt *m, uint64_t no, uint64_t times) {
    pthread_mutex_lock(&m->mu);
    VmtNode *n = vmt_at(m, no);
    if (n) { n->looks -= times < n->looks ? times : n->looks; vmt_drop(m, n); }
    pthread_mutex_unlock(&m->mu);
}
int vmt_target(Vmt *m, uint64_t no, char **out, char *err, size_t errlen) {
    VMT_IN(no, 0);
    char *p = vmt_path(m, n, NULL);
    *out = NULL;
    if (!p) rc = vmt_stale(err, errlen);
    else {
        VfsEntry e;
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, n);
        rc = vfs_stat(s->v, p, &e, err, errlen);
        if (!rc && e.kind != VFS_LINK) rc = vu_fail(err, errlen, VU_E_ARG, "this is no link");
        if (!rc) *out = (char *)fst_dup(e.target, e.target_len);
        vmt_done(s);
    }
    free(p);
    VMT_OUT();
}

/* ================================================================ bytes that wait. All with n->mu, and with names */

static void vmt_parts_free(Vmt *m, VmtNode *n) {
    for (uint32_t k = 0; k < n->npart; k++) free(n->part[k].p);
    pthread_mutex_lock(&m->mu); m->waits -= n->bytes; pthread_mutex_unlock(&m->mu);
    n->npart = 0; n->bytes = 0;
}
/* they go into the file, as one change. VU_E_BUSY: they still wait. After any other error they are gone: the program is told, as with every file system */
typedef struct { const Vfs *v; uint64_t owes, a, b; } VmtOwes;        /* commits that are not flushed yet */
static int vmt_flush_as(Vmt *m, VmtNode *n, VmtOwes *all, char *err, size_t errlen) {      /* all: the caller flushes, for many files at once */
    VmtSlot *s = NULL;
    if (!n->npart) return VU_OK;
    char *p = vmt_path(m, n, NULL);
    int rc = p ? vmt_writer(m, &s, err, errlen) : vmt_stale(err, errlen);
    if (!rc) {
        VfsPart *q = (VfsPart *)box_xmalloc((size_t)n->npart * sizeof *q);
        for (uint32_t k = 0; k < n->npart; k++) q[k] = (VfsPart){n->part[k].at, n->part[k].p, n->part[k].n};
        s->v->want = vmt_id(m, n);
        s->v->later = 1; s->v->owes = 0;
        rc = fsk_writes(s->v, p, q, n->npart, FSK_ANY, err, errlen);
        const uint64_t owes = s->v->owes, a = s->v->st.s[FSS_SET_A], b = s->v->st.s[FSS_SET_B];
        const Vfs *v = s->v;
        s->v->later = 0;
        vmt_done(s);
        if (!rc && owes && all) {
            if (all->owes && (all->a != a || all->b != b)) rc = fsg_wait(all->v, all->a, all->b, all->owes, err, errlen);      /* a file of another place: hardly ever */
            *all = (VmtOwes){v, owes, a, b};
        } else if (!rc && owes) rc = fsg_wait(v, a, b, owes, err, errlen);      /* other files are written meanwhile, and share the flush */
        free(q);
    }
    free(p);
    if (rc != VU_E_BUSY) vmt_parts_free(m, n);
    return rc;
}
static int vmt_flush(Vmt *m, VmtNode *n, char *err, size_t errlen) { return vmt_flush_as(m, n, NULL, err, errlen); }
static void vmt_wait(Vmt *m, VmtNode *n, uint64_t at, const uint8_t *p, uint64_t len) {
    uint32_t a = 0, b;
    uint64_t was = 0;
    if (n->npart && vmt_part_end(n) <= at) a = n->npart - (vmt_part_end(n) == at);      /* the usual case: behind the last one */
    else while (a < n->npart && n->part[a].at + n->part[a].n < at) a++;
    for (b = a; b < n->npart && n->part[b].at <= at + len; b++) was += n->part[b].n;      /* parts a .. b - 1 touch it, and become one */
    if (b == a) {
        if (n->npart == n->cpart) {
            n->cpart = n->cpart ? 2 * n->cpart : 4;
            VmtPart *q = (VmtPart *)box_xmalloc((size_t)n->cpart * sizeof *q);
            if (n->npart) memcpy(q, n->part, (size_t)n->npart * sizeof *q);
            free(n->part); n->part = q;
        }
        memmove(&n->part[a + 1], &n->part[a], (size_t)(n->npart - a) * sizeof *n->part);
        n->part[a] = (VmtPart){at, len, len, (uint8_t *)box_xmalloc((size_t)len)};
        memcpy(n->part[a].p, p, (size_t)len);
        n->npart++;
    } else {
        VmtPart *x = &n->part[a], *z = &n->part[b - 1];
        const uint64_t from = x->at < at ? x->at : at, end = z->at + z->n > at + len ? z->at + z->n : at + len, need = end - from;
        if (from != x->at || need > x->cap) {
            const uint64_t cap = need > x->cap ? (from == x->at ? need + need / 2 : need) : x->cap;
            uint8_t *q = (uint8_t *)box_xmalloc((size_t)cap);
            memcpy(q + (x->at - from), x->p, (size_t)x->n);
            free(x->p); x->p = q; x->cap = cap;
        }
        for (uint32_t k = a + 1; k < b; k++) { memcpy(x->p + (n->part[k].at - from), n->part[k].p, (size_t)n->part[k].n); free(n->part[k].p); }
        memcpy(x->p + (at - from), p, (size_t)len);
        x->at = from; x->n = need;
        memmove(&n->part[a + 1], &n->part[b], (size_t)(n->npart - b) * sizeof *n->part);
        n->npart -= b - a - 1;
    }
    const uint64_t more = n->part[a].n - was;
    pthread_mutex_lock(&m->mu);
    m->waits += more;
    if (!n->bytes) {                                                  /* vmt_tick looks after it */
        if (m->nlate == m->clate) { m->clate = m->clate ? 2 * m->clate : 64; uint64_t *q = (uint64_t *)box_xmalloc((size_t)m->clate * 8); if (m->nlate) memcpy(q, m->late, (size_t)m->nlate * 8); free(m->late); m->late = q; }
        m->late[m->nlate++] = n->no; n->since = sys_mono_ms();
    }
    pthread_mutex_unlock(&m->mu);
    n->bytes += more; n->mtime = fst_now_ns(); n->last = sys_mono_ms();
}
static int vmt_flushed(Vmt *m, VmtNode *n, char *err, size_t errlen) { pthread_mutex_lock(&n->mu); const int rc = vmt_flush(m, n, err, errlen); pthread_mutex_unlock(&n->mu); return rc; }
static void vmt_due(Vmt *m, uint64_t after, uint64_t every) {        /* ms since the last write, since the first one that waits. UINT64_MAX: never */
    VmtOwes all = {NULL, 0, 0, 0}; uint64_t *did = NULL; uint32_t ndid = 0;
    pthread_mutex_lock(&m->mu);
    uint64_t *l = m->late;
    const uint32_t c = m->nlate;
    m->late = NULL; m->nlate = m->clate = 0;
    pthread_mutex_unlock(&m->mu);
    for (uint32_t k = 0; k < c; k++) {
        char err[300] = "";
        int again = 0;
        VmtNode *n = vmt_get(m, l[k]);
        if (!n) continue;
        pthread_rwlock_rdlock(&m->names);
        pthread_mutex_lock(&n->mu);
        const uint64_t now = sys_mono_ms();
        if (n->npart && (now - n->last >= after || now - n->since >= every)) {
            const int rc = vmt_flush_as(m, n, &all, err, sizeof err);
            if (rc && rc != VU_E_BUSY) n->bad = rc;
            if (!rc) { if (!did) did = (uint64_t *)box_xmalloc((size_t)c * 8); did[ndid++] = l[k]; }
        }
        again = n->npart != 0;
        pthread_mutex_unlock(&n->mu);
        pthread_rwlock_unlock(&m->names);
        if (again) {
            pthread_mutex_lock(&m->mu);
            if (m->nlate == m->clate) { m->clate = m->clate ? 2 * m->clate : 64; uint64_t *q = (uint64_t *)box_xmalloc((size_t)m->clate * 8); if (m->nlate) memcpy(q, m->late, (size_t)m->nlate * 8); free(m->late); m->late = q; }
            m->late[m->nlate++] = n->no;
            pthread_mutex_unlock(&m->mu);
        }
        vmt_put(m, n);
    }
    if (all.owes) {
        char err[300] = "";
        const int rc = fsg_wait(all.v, all.a, all.b, all.owes, err, sizeof err);
        for (uint32_t k = 0; rc && k < ndid; k++) { VmtNode *n = vmt_get(m, did[k]); if (!n) continue; pthread_mutex_lock(&n->mu); n->bad = rc; pthread_mutex_unlock(&n->mu); vmt_put(m, n); }      /* whoever has the file open hears of it */
    }
    free(did); free(l);
}
void vmt_tick(Vmt *m, uint64_t older_ms) { vmt_due(m, UINT64_MAX, older_ms); }
int vmt_times(Vmt *m, uint64_t *after, uint64_t *every) {
    const uint64_t now = sys_mono_ms();
    if (!m->asked || now - m->asked >= 2000) { vcol_autosave_of(m->file, &m->save); m->asked = now; }
    *after = m->save.on && m->save.after_ms ? m->save.after_ms : UINT64_MAX; *every = m->save.on && m->save.every_ms ? m->save.every_ms : UINT64_MAX;
    return *after != UINT64_MAX || *every != UINT64_MAX;
}
void vmt_autosave(Vmt *m) { uint64_t after, every; if (vmt_times(m, &after, &every)) vmt_due(m, after, every); }      /* else: close, fsync, a full memory and the end still write */

/* ================================================================ open files and folders */

int vmt_begin(Vmt *m, uint64_t no, int how, VmtHandle **out, char *err, size_t errlen) {
    VMT_IN(no, 0);
    VmtAttr a;
    *out = NULL;
    rc = vmt_known(m, n, &a, NULL, err, errlen);
    if (!rc && how) { pthread_mutex_lock(&m->mu); a.right |= n->first; n->first = 0; pthread_mutex_unlock(&m->mu); }
    if (!rc && !how) { if (a.kind != VFS_FOLDER) rc = vu_fail(err, errlen, VMT_E_NOTFOLDER, "this is no folder"); }
    else if (!rc && a.kind != VFS_FILE) rc = vu_fail(err, errlen, a.kind == VFS_FOLDER ? VMT_E_FOLDER : VU_E_ARG, "this is no file");
    if (!rc && how & VMT_READ && (a.right & (VFS_READ | VFS_EXPORT)) != (VFS_READ | VFS_EXPORT)) rc = vu_fail(err, errlen, VU_E_PERM, "to open this file on a drive, READ and EXPORT are needed");
    if (!rc && how & (VMT_WRITE | VMT_APPEND | VMT_CUT)) {
        if (m->o.read_only) rc = vu_fail(err, errlen, VU_E_PERM, "it is mounted for reading only");
        else if (!(a.right & VFS_WRITE) && (how & (VMT_WRITE | VMT_CUT) || !(a.right & VFS_APPEND))) rc = vu_fail(err, errlen, VU_E_PERM, "to write into this file is not allowed");
        else if (a.right & VFS_WRITE) how |= VMT_WRITE;
    }
    if (!rc) {
        VmtHandle *h = (VmtHandle *)box_xcalloc(sizeof *h);
        h->node = n; h->how = how; pthread_mutex_init(&h->mu, NULL);
        pthread_mutex_lock(&m->mu); n->open++; pthread_mutex_unlock(&m->mu);
        *out = h;
    }
    pthread_rwlock_unlock(&m->names);
    if (!rc && how & VMT_CUT && (rc = vmt_cut(m, no, *out, 0, err, errlen))) { char e[8]; vmt_end(m, *out, e, sizeof e); *out = NULL; }
    vmt_put(m, n);
    return rc;
}
static void vmt_entries_free(VmtHandle *h) { for (uint32_t k = 0; k < h->n; k++) free(h->e[k].name); h->n = 0; }
int vmt_end(Vmt *m, VmtHandle *h, char *err, size_t errlen) {
    VU_ERR;
    if (!h) return VU_OK;
    VmtNode *n = h->node;
    int rc = VU_OK;
    pthread_rwlock_rdlock(&m->names);                                 /* what takes long, while others go on */
    if (!n->hidden) rc = vmt_flushed(m, n, err, errlen);
    pthread_rwlock_unlock(&m->names);
    pthread_rwlock_wrlock(&m->names);                                 /* alone: it may be the last one of a deleted file */
    pthread_mutex_lock(&m->mu);
    const int gone = n->hidden && n->open == 1;
    pthread_mutex_unlock(&m->mu);
    pthread_mutex_lock(&n->mu);
    if (gone) vmt_parts_free(m, n); else if (!rc || rc == VU_E_BUSY) rc = vmt_flush(m, n, err, errlen);      /* what came since */
    if (!rc && n->bad) { rc = n->bad; vu_fail(err, errlen, rc, "an earlier write has failed"); }
    n->bad = 0;
    pthread_mutex_unlock(&n->mu);
    if (gone) {
        char *p = vmt_path(m, n, NULL), e[300];
        VmtSlot *s = NULL;
        if (p && !vmt_writer(m, &s, e, sizeof e)) { s->v->want = vmt_id(m, n); vfs_remove(s->v, p, e, sizeof e); vmt_done(s); }      /* else it stays under its hidden name */
        free(p);
    }
    vmt_entries_free(h);
    pthread_mutex_destroy(&h->mu); free(h->e); free(h->last); free(h);
    pthread_mutex_lock(&m->mu); n->open--; vmt_drop(m, n); pthread_mutex_unlock(&m->mu);
    pthread_rwlock_unlock(&m->names);
    return rc;
}
/* with a handle: its node stays, so no pin */
#define VMT_FILE(need) VU_ERR; if (!h || !(h->how & (need))) return vu_fail(err, errlen, VU_E_PERM, "the file was not opened for this"); VmtNode *n = h->node; int rc = VU_OK; pthread_rwlock_rdlock(&m->names)

int vmt_read(Vmt *m, VmtHandle *h, uint64_t at, uint8_t *out, uint64_t len, uint64_t *got, char *err, size_t errlen) {
    VMT_FILE(VMT_READ);
    *got = 0;
    char *p = vmt_path(m, n, NULL);
    pthread_mutex_lock(&n->mu);
    const int waits = n->npart != 0;
    if (!waits) pthread_mutex_unlock(&n->mu);                         /* else nothing of it may get into the file meanwhile */
    if (!p) rc = vmt_stale(err, errlen);
    else {
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, n);
        rc = fsk_read(s->v, p, at, out, len, got, FSK_ANY, err, errlen);
        vmt_done(s);
    }
    if (waits) {
        const uint64_t end = vmt_part_end(n), most = end > at ? (end - at < len ? end - at : len) : 0;
        if (!rc && most > *got) { memset(out + *got, 0, (size_t)(most - *got)); *got = most; }
        for (uint32_t k = 0; k < n->npart && !rc; k++) {
            const VmtPart *x = &n->part[k];
            const uint64_t a = x->at > at ? x->at : at, b = x->at + x->n < at + *got ? x->at + x->n : at + *got;
            if (a < b) memcpy(out + (a - at), x->p + (a - x->at), (size_t)(b - a));
        }
        pthread_mutex_unlock(&n->mu);
    }
    free(p);
    pthread_rwlock_unlock(&m->names);
    return rc;
}
int vmt_write(Vmt *m, VmtHandle *h, uint64_t at, const uint8_t *p, uint64_t len, char *err, size_t errlen) {
    VMT_FILE(VMT_WRITE | VMT_APPEND);
    if (at > VFS_SIZE_MOST || len > VFS_SIZE_MOST - at) rc = vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    if (!rc && !(h->how & VMT_WRITE)) {
        VmtAttr a;
        if (!(rc = vmt_known(m, n, &a, NULL, err, errlen)) && at != a.size) rc = vu_fail(err, errlen, VU_E_PERM, "this file may only be written behind its end");
    }
    if (!rc && len) {
        pthread_mutex_lock(&n->mu);
        vmt_wait(m, n, at, p, len);
        pthread_mutex_lock(&m->mu);
        const int full = m->waits > VMT_ALL_WAITS;
        pthread_mutex_unlock(&m->mu);
        if (m->o.sync || full || n->bytes > VMT_FILE_WAITS || n->npart > VMT_PARTS) rc = vmt_flush(m, n, err, errlen);
        if (rc == VU_E_BUSY && !m->o.sync && n->bytes <= 2 * VMT_FILE_WAITS) { rc = VU_OK; if (err && errlen) *err = 0; }      /* somebody else writes: later */
        pthread_mutex_unlock(&n->mu);
    }
    pthread_rwlock_unlock(&m->names);
    return rc;
}
int vmt_sync(Vmt *m, VmtHandle *h, char *err, size_t errlen) {
    VMT_FILE(VMT_READ | VMT_WRITE | VMT_APPEND);
    pthread_mutex_lock(&n->mu);
    rc = vmt_flush(m, n, err, errlen);
    if (!rc && n->bad) { rc = n->bad; vu_fail(err, errlen, rc, "an earlier write has failed"); }
    n->bad = 0;
    pthread_mutex_unlock(&n->mu);
    pthread_rwlock_unlock(&m->names);
    return rc;
}
/* what waits is written first, then fn: a change of an entry as it is */
#define VMT_CHANGE(call) do { \
        char *p = vmt_path(m, n, NULL); \
        VmtSlot *s = NULL; \
        rc = p ? vmt_flushed(m, n, err, errlen) : vmt_stale(err, errlen); \
        if (!rc && !(rc = vmt_writer(m, &s, err, errlen))) { s->v->want = vmt_id(m, n); rc = (call); vmt_done(s); } \
        free(p); \
    } while (0)
int vmt_hole(Vmt *m, VmtHandle *h, uint64_t at, uint64_t len, char *err, size_t errlen) {
    VMT_FILE(VMT_WRITE);
    VMT_CHANGE(fsk_hole(s->v, p, at, len, FSK_ANY, err, errlen));
    pthread_rwlock_unlock(&m->names);
    return rc;
}
int vmt_cut(Vmt *m, uint64_t no, VmtHandle *h, uint64_t size, char *err, size_t errlen) {
    VMT_IN(no, 0);
    const int how = h && h->node == n && h->how & VMT_WRITE ? FSK_ANY : 0;
    VMT_CHANGE(fsk_cut(s->v, p, size, how, err, errlen));
    VMT_OUT();
}
int vmt_store(Vmt *m, uint64_t no, const uint8_t *q, uint64_t len, char *err, size_t errlen) { VMT_IN(no, 0); VMT_CHANGE(vfs_put(s->v, p, q, len, err, errlen)); VMT_OUT(); }
int vmt_keep(Vmt *m, uint64_t no, char *err, size_t errlen) { VMT_IN(no, 0); uint64_t v; VMT_CHANGE(vfs_version_save(s->v, p, &v, err, errlen)); VMT_OUT(); }
int vmt_time(Vmt *m, uint64_t no, int64_t mtime, char *err, size_t errlen) { VMT_IN(no, 0); VMT_CHANGE(vfs_time(s->v, p, mtime, err, errlen)); VMT_OUT(); }
static int vmt_perm(Vmt *m, VmtNode *n, uint32_t mode, char *err, size_t errlen) {
    VmtAttr a;
    int now, rc = vmt_known(m, n, &a, &now, err, errlen);
    if (rc || a.mode == (mode & 07777)) return rc;
    if (now != VFS_LINUX) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the rights of this entry are masks: vcol fs chmod changes them");
    VMT_CHANGE(vfs_perm(s->v, p, VFS_LINUX, fsp_format(a.kind) | (mode & 07777), err, errlen));
    return rc;
}
int vmt_mode(Vmt *m, uint64_t no, uint32_t mode, char *err, size_t errlen) { VMT_IN(no, 0); rc = vmt_perm(m, n, mode, err, errlen); VMT_OUT(); }

typedef struct { VmtHandle *h; const Vmt *m; } VmtFill;
static int vmt_fill(void *who, const VfsEntry *e) {
    VmtFill *f = (VmtFill *)who;
    VmtHandle *h = f->h;
    free(h->last); h->last = (char *)fst_dup(e->name, e->name_len);
    if (strncmp(h->last, VMT_HIDDEN, sizeof VMT_HIDDEN - 1)) h->e[h->n++] = (VmtEntry){(char *)fst_dup(e->name, e->name_len), vmt_no(f->m, e->id), e->kind};
    return h->n == VMT_CHUNK;
}
int vmt_entry(Vmt *m, VmtHandle *h, uint64_t k, VmtEntry *out, char *err, size_t errlen) {
    VU_ERR;
    if (!h || h->how) return vu_fail(err, errlen, VU_E_ARG, "this is no open folder");
    int rc = VU_OK;
    pthread_rwlock_rdlock(&m->names);
    pthread_mutex_lock(&h->mu);
    if (!h->e) h->e = (VmtEntry *)box_xcalloc(VMT_CHUNK * sizeof *h->e);
    if (k < h->at || !k) { vmt_entries_free(h); h->at = 0; h->end = 0; free(h->last); h->last = NULL; }      /* from the begin, as it is now */
    while (!rc && k >= h->at + h->n && !h->end) {
        VmtFill f = {h, m};
        h->at += h->n; vmt_entries_free(h);
        char *p = vmt_path(m, h->node, NULL);
        if (!p) { rc = vmt_stale(err, errlen); break; }
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, h->node);
        rc = vfs_list(s->v, p, h->last, vmt_fill, &f, err, errlen);
        vmt_done(s);
        free(p);
        h->end = h->n < VMT_CHUNK;
    }
    if (!rc && k < h->at + h->n) { *out = h->e[k - h->at]; out->name = (char *)fst_dup(out->name, strlen(out->name)); rc = 1; }
    pthread_mutex_unlock(&h->mu);
    pthread_rwlock_unlock(&m->names);
    return rc;
}

/* ================================================================ new names, other names, no names */

int vmt_make(Vmt *m, uint64_t in, const char *name, int kind, uint32_t mode, const char *target, VmtAttr *out, char *err, size_t errlen) {
    VMT_IN(in, 1);
    char *p = vmt_path(m, n, name);
    VmtSlot *s = NULL;
    int now;
    uint16_t first = 0;
    if (!p) rc = vmt_stale(err, errlen);
    if (!rc) rc = vmt_name_ok(name, err, errlen);
    if (!rc && kind == VFS_FILE && !vmt_stat(m, p, 0, out, NULL, err, errlen)) rc = vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", p);
    if (!rc && !(rc = vmt_writer(m, &s, err, errlen))) {
        if (err && errlen) *err = 0;
        rc = kind == VFS_FOLDER ? vfs_folder(s->v, p, -1, 0, err, errlen) : kind == VFS_LINK ? vfs_link(s->v, p, (const uint8_t *)target, strlen(target), err, errlen) : vfs_put(s->v, p, NULL, 0, err, errlen);
        vmt_done(s);
    }
    if (!rc && kind != VFS_LINK && !(rc = vmt_stat(m, p, 0, out, &now, err, errlen)) && now == VFS_LINUX && out->mode != (mode & 07777) && !(rc = vmt_writer(m, &s, err, errlen))) {      /* with masks it has those that are usual there */
        s->v->want = out->no;
        if (kind == VFS_FILE) first = out->right;
        rc = vfs_perm(s->v, p, VFS_LINUX, fsp_format(kind) | (mode & 07777), err, errlen);
        vmt_done(s);
    }
    if (!rc) rc = vmt_look(m, n, name, out, err, errlen);
    if (!rc && first) { pthread_mutex_lock(&m->mu); VmtNode *x = vmt_at(m, out->no); if (x) x->first = first; pthread_mutex_unlock(&m->mu); }
    free(p);
    VMT_OUT();
}
int vmt_name(Vmt *m, uint64_t no, uint64_t in, const char *name, VmtAttr *out, char *err, size_t errlen) {
    VMT_IN(no, 1);
    VmtNode *to = vmt_get(m, in);
    char *z = to ? vmt_path(m, to, name) : NULL;
    rc = z ? vmt_name_ok(name, err, errlen) : vmt_stale(err, errlen);
    if (!rc && n->hidden) rc = vmt_stale(err, errlen);
    if (!rc) VMT_CHANGE(vfs_name(s->v, p, z, err, errlen));
    if (!rc) rc = vmt_look(m, to, name, out, err, errlen);
    free(z);
    vmt_put(m, to);
    VMT_OUT();
}
static void vmt_hidden(const VmtNode *n, char out[64]) { snprintf(out, 64, VMT_HIDDEN "%llu", VU_U(n->no)); }
static VmtNode *vmt_is_open(Vmt *m, const VmtAttr *a) {               /* a file that is open and would lose its last name; pinned */
    VmtNode *n = a->kind == VFS_FILE && a->names == 1 ? vmt_get(m, a->no) : NULL;
    if (n && !n->open) { vmt_put(m, n); n = NULL; }                   /* names is held alone: nobody opens or closes now */
    return n;
}
static void vmt_lost(Vmt *m, uint64_t no, VmtNode *in, const char *name) {
    pthread_mutex_lock(&m->mu);
    VmtNode *x = vmt_at(m, no);
    if (x) { vmt_unname(m, x, in, name); vmt_drop(m, x); }
    pthread_mutex_unlock(&m->mu);
}
int vmt_remove(Vmt *m, uint64_t in, const char *name, int folder, char *err, size_t errlen) {
    VMT_IN(in, 1);
    VmtAttr a;
    VmtSlot *s = NULL;
    char *p = vmt_path(m, n, name);
    rc = !p ? vmt_stale(err, errlen) : vmt_name_ok(name, err, errlen) ? VU_E_NOTFOUND : vmt_stat(m, p, 0, &a, NULL, err, errlen);
    if (!rc && folder != (a.kind == VFS_FOLDER)) rc = vu_fail(err, errlen, folder ? VMT_E_NOTFOLDER : VMT_E_FOLDER, folder ? "this is no folder" : "this is a folder");
    if (!rc) {
        VmtNode *x = vmt_is_open(m, &a);
        char hide[64], *z = NULL;
        if (x) { vmt_hidden(x, hide); z = vmt_path(m, n, hide); if (!z) rc = vmt_stale(err, errlen); }
        if (!rc && !(rc = vmt_writer(m, &s, err, errlen))) {
            s->v->want = a.no;
            rc = z ? vfs_move(s->v, p, z, 0, err, errlen) : vfs_remove(s->v, p, err, errlen);
            vmt_done(s);
        }
        if (!rc && x) { pthread_mutex_lock(&m->mu); x->hidden = 1; vmt_named(m, x, n, hide); pthread_mutex_unlock(&m->mu); }
        if (!rc) vmt_lost(m, a.no, n, name);
        if (rc == VU_E_ARG && folder) rc = VMT_E_NOTEMPTY;
        free(z);
        vmt_put(m, x);
    }
    free(p);
    VMT_OUT();
}
int vmt_rename(Vmt *m, uint64_t in, const char *name, uint64_t to, const char *as, int over, char *err, size_t errlen) {
    VMT_IN(in, 1);
    VmtNode *t = vmt_get(m, to), *x = NULL;
    VmtAttr a, b;
    VmtSlot *s = NULL;
    char *p = vmt_path(m, n, name), *q = t ? vmt_path(m, t, as) : NULL, *z = NULL, hide[64], e[8];
    int there = 0;
    rc = !p || !q ? vmt_stale(err, errlen) : (rc = vmt_name_ok(name, err, errlen)) || (rc = vmt_name_ok(as, err, errlen)) ? rc : vmt_stat(m, p, 0, &a, NULL, err, errlen);
    if (!rc) {
        const int r = vmt_stat(m, q, 0, &b, NULL, err, errlen);
        if (r && r != VU_E_NOTFOUND) rc = r;
        there = !r;
        if (err && errlen && !rc) *err = 0;
    }
    if (!rc && there && a.no == b.no) goto out;                       /* the same file: nothing happens */
    if (!rc && there && over && (a.kind == VFS_FOLDER) != (b.kind == VFS_FOLDER)) rc = vu_fail(err, errlen, b.kind == VFS_FOLDER ? VMT_E_FOLDER : VMT_E_NOTFOLDER, "a folder does not take the place of something else, nor the other way round");
    if (!rc && there && over && (x = vmt_is_open(m, &b))) {           /* a second name first: so the place is never empty, and the old file can still be read */
        vmt_hidden(x, hide);
        if (!(z = vmt_path(m, t, hide))) rc = vmt_stale(err, errlen);
        else if (!(rc = vmt_writer(m, &s, err, errlen))) { s->v->want = b.no; rc = vfs_name(s->v, q, z, err, errlen); vmt_done(s); }
    }
    if (!rc && !(rc = vmt_writer(m, &s, err, errlen))) {
        s->v->want = a.no;
        rc = vfs_move(s->v, p, q, over, err, errlen);
        s->v->want = 0;
        if (rc && x) vfs_remove(s->v, z, e, sizeof e);
        vmt_done(s);
        if (rc == VU_E_ARG && there && b.kind == VFS_FOLDER) rc = VMT_E_NOTEMPTY;
    }
    if (!rc) {
        if (x) { pthread_mutex_lock(&m->mu); x->hidden = 1; vmt_named(m, x, t, hide); pthread_mutex_unlock(&m->mu); }
        if (there) vmt_lost(m, b.no, t, as);
        VmtNode *y = vmt_get(m, a.no);
        if (y) { pthread_mutex_lock(&m->mu); vmt_named(m, y, t, as); vmt_unname(m, y, n, name); pthread_mutex_unlock(&m->mu); vmt_put(m, y); }
    }
out:
    free(p); free(q); free(z);
    vmt_put(m, x); vmt_put(m, t);
    VMT_OUT();
}

/* ================================================================ extended attributes */

int vmt_attr_get(Vmt *m, uint64_t no, const char *name, uint8_t *out, uint64_t cap, uint64_t *len, char *err, size_t errlen) {
    VMT_IN(no, 0);
    char *p = vmt_path(m, n, NULL);
    VmtAttr a;
    rc = p ? vmt_stat(m, p, vmt_id(m, n), &a, NULL, err, errlen) : vmt_stale(err, errlen);      /* so that "not there" can only mean the attribute */
    if (!rc) {
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, n);
        if ((rc = vfs_attr_get(s->v, p, name, out, cap, len, err, errlen)) == VU_E_NOTFOUND) rc = VMT_E_NOATTR;
        vmt_done(s);
    }
    free(p);
    VMT_OUT();
}
int vmt_attr_set(Vmt *m, uint64_t no, const char *name, const uint8_t *q, uint64_t len, int must, char *err, size_t errlen) {
    VMT_IN(no, 1);                                                    /* alone: nothing comes between looking and setting */
    if (must) {
        char *p = vmt_path(m, n, NULL);
        uint64_t have;
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, n);
        const int r = p ? vfs_attr_get(s->v, p, name, NULL, 0, &have, err, errlen) : VU_E_NOTFOUND;
        vmt_done(s);
        free(p);
        if (must == 1 && !r) rc = vu_fail(err, errlen, VU_E_EXISTS, "this attribute is there already");
        else if (r && r != VU_E_NOTFOUND) rc = r;
        else if (must == 2 && r) rc = VMT_E_NOATTR;
    }
    if (!rc) VMT_CHANGE(q ? vfs_attr_set(s->v, p, name, q, len, err, errlen) : vfs_attr_remove(s->v, p, name, err, errlen));
    if (!q && rc == VU_E_NOTFOUND) rc = VMT_E_NOATTR;
    VMT_OUT();
}
int vmt_attr_list(Vmt *m, uint64_t no, int (*each)(void *who, const char *name, const uint8_t *p, uint64_t n), void *who, char *err, size_t errlen) {
    VMT_IN(no, 0);
    char *p = vmt_path(m, n, NULL);
    if (!p) rc = vmt_stale(err, errlen);
    else {
        VmtSlot *s = vmt_reader(m);
        s->v->want = vmt_id(m, n);
        rc = vfs_attr_list(s->v, p, each, who, err, errlen);
        vmt_done(s);
    }
    free(p);
    VMT_OUT();
}

/* ================================================================ begin and end */

int vmt_open(const char *file, const VmtOpt *o, Vmt **out, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !out) return FST_ARG("invalid argument");
    Vmt *m = (Vmt *)box_xcalloc(sizeof *m);
    VfsOpt v;
    VfsEntry e;
    memset(&v, 0, sizeof v);
    if (o) m->o = *o;
    m->file = v9_strdup(file);
    *out = NULL;
    v.user = m->o.user;
    pthread_rwlock_init(&m->names, NULL); pthread_mutex_init(&m->mu, NULL); pthread_mutex_init(&m->w.mu, NULL);
    m->nbucket = 256; m->bucket = (VmtNode **)box_xcalloc((size_t)m->nbucket * sizeof *m->bucket);
    for (int k = 0; k < VMT_READERS; k++) pthread_mutex_init(&m->r[k].mu, NULL);
    int rc = m->o.read_only ? VU_OK : vfs_open(file, &v, &m->w.v, err, errlen);      /* always VDB_FULL: a file that was closed is on the disk */
    v.read_only = 1;
    for (int k = 0; k < VMT_READERS && !rc; k++) rc = vfs_open(file, &v, &m->r[k].v, err, errlen);
    if (!rc) rc = vfs_stat(m->r[0].v, "/", &e, err, errlen);
    if (!rc) { m->top = e.id; vmt_new(m, 1); }
    if (rc) { char z[8]; vmt_close(m, z, sizeof z); return rc; }
    *out = m;
    return VU_OK;
}
int vmt_close(Vmt *m, char *err, size_t errlen) {
    VU_ERR;
    int rc = VU_OK;
    char e[300];
    if (!m) return VU_OK;
    for (uint64_t k = 0; k < m->nbucket; k++) for (VmtNode *n = m->bucket[k]; n; n = n->next) { const int r = vmt_flushed(m, n, e, sizeof e); if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e); }
    for (uint64_t k = 0; k < m->nbucket; k++) for (VmtNode *n = m->bucket[k], *z; n; n = z) {      /* all of them, whoever still counts on them */
        z = n->next;
        for (uint32_t i = 0; i < n->nname; i++) free(n->name[i].s);
        for (uint32_t i = 0; i < n->npart; i++) free(n->part[i].p);
        pthread_mutex_destroy(&n->mu); free(n->name); free(n->part); free(n);
    }
    for (int k = 0; k <= VMT_READERS; k++) {
        VmtSlot *s = k < VMT_READERS ? &m->r[k] : &m->w;
        const int r = vfs_close(s->v, e, sizeof e);
        if (r && !rc) rc = vu_fail(err, errlen, r, "%s", e);
        pthread_mutex_destroy(&s->mu);
    }
    pthread_rwlock_destroy(&m->names); pthread_mutex_destroy(&m->mu);
    free(m->bucket); free(m->late); free(m->file); free(m);
    return rc;
}
#endif
