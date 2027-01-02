/* fs.c: the functions of fs.h: walking down a path with the rights of every step, and what is done at its end. Part of vcol.c, after the other files of this folder.
 * Every function: fsk_begin (a transaction, who asks, the walk), what it needs to be allowed, the work in memory, fsk_end (all of it into the file, or nothing).
 * The time of a folder does not change when its entries do: that would write one more branch for every new file. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_part_of_vcol_c;
#else
#include "../logging/audit/audit.h"

/* ================================================================ paths */

typedef struct { const char *p; uint64_t left; } FsPath;
static int fsk_path(const char *path, FsPath *o, char *err, size_t errlen) {
    const uint64_t n = path ? strlen(path) : 0;
    memset(o, 0, sizeof *o);
    if (!n || path[0] != '/' || n > VFS_TARGET_MOST) return FST_ARG("a path begins with '/' and has no more than %u bytes", VFS_TARGET_MOST);
    o->p = path + 1; o->left = n - 1;
    for (const char *a = o->p, *end = path + n; o->left;) {
        const char *z = (const char *)memchr(a, '/', (size_t)(end - a));
        if (!fsn_name_ok(a, (uint64_t)((z ? z : end) - a))) return FST_ARG("'%s' is no path: names with a '/' between them, none at the end, no '.' or '..', up to %u bytes each", path, VFS_NAME_MOST);
        if (!z) break;
        a = z + 1;
    }
    return VU_OK;
}
static int fsk_next(FsPath *o, const char **name, uint32_t *len) {    /* 0: no more */
    if (!o->left) return 0;
    const char *z = (const char *)memchr(o->p, '/', (size_t)o->left);
    *name = o->p; *len = (uint32_t)(z ? (uint64_t)(z - o->p) : o->left);
    o->left -= *len + (z != NULL); o->p += *len + (z != NULL);
    return 1;
}

/* ================================================================ the walk */

enum { FSK_WRITE = 1, FSK_NEW = 2 /* the last name need not be there */, FSK_ACL = 4 /* the administrator comes everywhere: to change rights */, FSK_ANY = 8 /* nobody is stopped: only for vfs_why */ };
typedef struct {
    FsPlace p; int found;                                             /* found 0: p is where the entry belongs, below node `under` */
    int32_t under; const char *name; uint32_t len;                    /* the last name */
    FsNode x;                                                         /* a look at the entry, or at its folder when it is not there. Its texts belong to the branch */
    FsShared *s;                                                      /* a file with several names: x is what this row says */
    uint64_t tenant; int top;                                         /* whose it is; 1: "/" for this user, for one of a tenant the folder of that */
    uint64_t *path; uint32_t npath, cap;                              /* the ids of the folders above the entry */
    FsSum carry, here; VcolSafeFsStep *step; uint32_t nstep, cstep;
    VfsWhy why, up; FsNode dad;                                       /* at the entry; at its folder */
    uint64_t user; int64_t now;
} FsWalk;

static void fsk_free(FsWalk *w) { fsw_free(&w->p); free(w->path); free(w->step); memset(w, 0, sizeof *w); }
static void fsk_root(const Vfs *v, FsNode *x) {                       /* the top folder as a node */
    memset(x, 0, sizeof *x);
    x->kind = VFS_FOLDER; x->parent = -1; x->link = FST_ROOT; x->mode = (uint32_t)v->st.s[FSS_MODE]; x->perm = v->st.s[FSS_PERM]; x->owner = v->st.s[FSS_OWNER]; x->group = v->st.s[FSS_GROUP];
    x->policy = v->st.s[FSS_POLICY]; x->marks = (uint32_t)v->st.s[FSS_MARKS]; memcpy(&x->mtime, &v->st.s[FSS_MTIME], 8);
}
static int fsk_step(Vfs *v, FsWalk *w, char *err, size_t errlen) {    /* w->x is where we are now: what counts here */
    const int own = (w->x.marks & FS_OWN_GRANTS) != 0;
    if (w->nstep) { VcolSafeFsStep *z = &w->step[w->nstep - 1]; z->here = 0; if (!z->policy && !z->own_grants) w->nstep--; }      /* the one before is a folder above now */
    if (w->nstep == w->cstep) {
        const uint32_t cap = w->cstep ? 2 * w->cstep : 16;
        VcolSafeFsStep *q = (VcolSafeFsStep *)box_xmalloc((size_t)cap * sizeof *q);
        if (w->nstep) memcpy(q, w->step, (size_t)w->nstep * sizeof *q);
        free(w->step); w->step = q; w->cstep = cap;
    }
    w->step[w->nstep++] = (VcolSafeFsStep){w->x.policy, (uint32_t)own, 1};
    const int rc = fsr_step(v->people, w->x.policy, own, w->now, &w->carry, &w->here, err, errlen);
    return rc ? rc : fsr_right(v->people, &w->x, w->tenant, &w->here, w->step, w->nstep, w->now, &w->why, err, errlen);
}
static int fsk_no(char *err, size_t errlen, const char *what) { return vu_fail(err, errlen, VU_E_PERM, "not allowed: %s", what); }
static int fsk_walk(Vfs *v, FsWalk *w, const char *path, int how, uint64_t user, char *err, size_t errlen) {
    FsPath o;
    memset(w, 0, sizeof *w);
    w->user = user; w->now = vu_now_ms(); w->carry = fsr_nothing; w->p.at = -1; w->found = 1; w->name = "";
    int rc = fsk_path(path, &o, err, errlen);
    if (!rc) rc = fsr_who(v, user, w->now, err, errlen);
    if (rc) return rc;
    const int all = how & FSK_ANY || (how & FSK_ACL && user == VFS_ADMIN);
    const FsPrincipal *me = fsr_principal(v->people, user);
    FsTenant *own = NULL;
    if (me && me->tenant && (rc = fsx_tenant(v, me->tenant, &own, err, errlen))) return rc;
    fsk_root(v, &w->x);
    if ((rc = fsk_step(v, w, err, errlen))) return rc;
    w->top = !own;
    for (int first = own != NULL;; first = 0) {                       /* first: for somebody of a tenant every path begins in its folder */
        if (first) { w->name = own->name; w->len = (uint32_t)strlen(own->name); }
        else if (!fsk_next(&o, &w->name, &w->len)) break;
        if (w->x.kind != VFS_FOLDER) return vu_fail(err, errlen, VU_E_NOTFOUND, "'%s': a name in the middle is no folder", path);
        if (!first && !all && !(w->why.right & VFS_EXECUTE)) return fsk_no(err, errlen, "to enter a folder of this path");
        if (w->p.at >= 0) {
            if (w->npath == VFS_DEEP_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "more than %u folders in each other", VFS_DEEP_MOST);
            if (w->npath == w->cap) { w->cap = w->cap ? 2 * w->cap : 16; uint64_t *q = (uint64_t *)box_xmalloc((size_t)w->cap * 8); if (w->npath) memcpy(q, w->path, (size_t)w->npath * 8); free(w->path); w->path = q; }
            w->path[w->npath++] = w->x.key;
        }
        w->up = w->why; w->dad = w->x;
        if ((rc = fsw_enter(v, &w->p, w->path, w->npath, w->name, w->len, &w->under, err, errlen))) return rc;
        if (w->p.b->tenant != w->tenant) return FST_BAD("file system: branch %llu belongs to another tenant", VU_U(w->p.b->id));
        const int64_t at = fsb_find(w->p.b, w->under, w->name, w->len);
        w->s = NULL;
        if (at < 0) {
            if (first) return FST_BAD("file system: the folder of tenant '%s' is not there", own->name);
            if (how & FSK_NEW && !o.left) { w->found = 0; w->top = 0; return VU_OK; }
            return vu_fail(err, errlen, VU_E_NOTFOUND, "'%s' is not there", path);
        }
        w->p.at = at; w->x = w->p.b->node[at];
        if ((rc = fsx_whole(v, w->tenant, &w->x, &w->s, err, errlen))) return rc;
        if (!w->tenant && !w->npath) w->tenant = fsr_home(v->people, w->x.key);      /* a folder in "/" */
        if (first && (w->x.key != own->home || w->tenant != own->id)) return FST_BAD("file system: '%s' is not the folder of its tenant", own->name);
        w->top = first;
        if ((rc = fsk_step(v, w, err, errlen))) return rc;
    }
    return VU_OK;
}
static uint64_t fsk_id(const FsNode *x) { return x->key ? x->key : FST_ROOT; }      /* as programs see it, and for its attributes */
static int fsk_must(const Vfs *v, int write, char *err, size_t errlen) {
    return v->st.s[FSS_LOG] & VFS_LOG_MUST && v->st.s[FSS_LOG] & (write ? VFS_LOG_CHANGE : VFS_LOG_READ | VFS_LOG_LOOK) && vcol_audit_running(NULL, NULL) != 1
        ? vu_fail(err, errlen, VU_E_PERM, "every access has to be written down here, and no audit trail is running") : VU_OK;
}
static int fsk_begin(Vfs *v, FsWalk *w, const char *path, int how, char *err, size_t errlen) {
    memset(w, 0, sizeof *w);
    const int rc = fst_begin(v, (how & FSK_WRITE) != 0, err, errlen);
    if (rc) return rc;
    int r = fsk_must(v, how & FSK_WRITE, err, errlen);
    if (r) return r;
    r = fsk_walk(v, w, path, how, v->user, err, errlen);
    return !r && v->want && (!w->found || fsk_id(&w->x) != v->want) ? vu_fail(err, errlen, VU_E_NOTFOUND, "something else is at '%s' now", path) : r;
}
static int fsk_audit(const Vfs *v, const char *what, const char *path, uint64_t id, uint64_t tenant, int rc) {      /* 0: it is written down */
    if (vcol_audit_running(NULL, NULL) != 1) return -1;
    char e[200];
    vcol_kv kv[4];
    memset(kv, 0, sizeof kv);
    kv[0].key = "user"; kv[0].type = VCOL_KV_U64; kv[0].v.u = v->user;
    kv[1].key = "path"; kv[1].type = VCOL_KV_NAME; kv[1].v.s = path ? path : "";
    kv[2].key = "entry"; kv[2].type = VCOL_KV_U64; kv[2].v.u = id;      /* 0: it was not found */
    kv[3].key = "tenant"; kv[3].type = VCOL_KV_U64; kv[3].v.u = tenant;      /* not 0: the path is one inside its folder, when somebody of it asked */
    return vcol_audit_event(NULL, what, v->file, rc >= 0 ? VCOL_AUDIT_OK : rc == VU_E_PERM ? VCOL_AUDIT_DENIED : VCOL_AUDIT_ERROR, kv, 4, e, sizeof e);    /* one that is missed is counted there */
}
static int fsk_log_new(Vfs *v, const char *what, uint64_t id) {       /* 0: this was written down less than a minute ago */
    const uint64_t now = sys_mono_ms();
    int hit = 0;
    pthread_mutex_lock(&v->log_mu);
    for (uint32_t k = 0; k < FST_SAID && !hit; k++) hit = v->said_at[k].what && v->said_at[k].user == v->user && v->said_at[k].id == id && !strcmp(v->said_at[k].what, what) && now - v->said_at[k].ms < 60000;
    if (!hit) { const uint32_t k = v->said_next++ % FST_SAID; v->said_at[k].user = v->user; v->said_at[k].id = id; v->said_at[k].ms = now; v->said_at[k].what = what; }      /* what: always a constant */
    pthread_mutex_unlock(&v->log_mu);
    return !hit;
}
static int fsk_end(Vfs *v, FsWalk *w, const char *what, const char *path, int rights, int rc, char *err, size_t errlen) {
    const int log = v->in ? (int)v->st.s[FSS_LOG] : 0, kind = v->write ? VFS_LOG_CHANGE : !strcmp(what, "fs.read") || !strcmp(what, "fs.version.read") ? VFS_LOG_READ : VFS_LOG_LOOK;
    const uint64_t id = w && !rc ? fsk_id(&w->x) : 0, tenant = w && !rc ? w->tenant : 0;
    if (w) fsk_free(w);
    rc = fst_end(v, rc, err, errlen);
    if (rights || rc == VU_E_PERM) fsk_audit(v, what, path, id, tenant, rc);
    else if (!rc && log & kind && fsk_log_new(v, what, id) && fsk_audit(v, what, path, id, tenant, rc) && log & VFS_LOG_MUST && kind != VFS_LOG_CHANGE)
        rc = vu_fail(err, errlen, VU_E_IO, "this access could not be written down, so it does not count");      /* a change has happened already: the trail counts it as missed */
    return rc;
}
/* what every function looks at first */
#define FSK_ARGS(ok) VU_ERR; if (!v) return FST_ARG("no file system is open"); if (!(ok)) return FST_ARG("invalid argument"); FsWalk w; int rc

/* may the entry go away from its folder, or get another name (bit: VFS_DELETE, VFS_RENAME)? With masks the entry says so, with Linux its folder */
static int fsk_may_go(const FsWalk *w, uint16_t bit) {
    const uint16_t open = (uint16_t)(w->why.limit & ~w->why.deny & bit);
    if (w->x.mode != VFS_LINUX) return (w->why.right & bit) != 0;
    if (!open) return 0;
    if (w->why.grant & bit) return 1;
    if ((w->up.right & (VFS_WRITE | VFS_EXECUTE)) != (VFS_WRITE | VFS_EXECUTE)) return 0;
    return w->dad.mode != VFS_LINUX || !(w->dad.perm & FSP_STICKY) || w->x.owner == w->user || w->dad.owner == w->user;
}
static int fsk_fixed(const FsWalk *w, char *err, size_t errlen) {     /* "/", and the folder of a tenant */
    return w->top || w->p.at < 0 || w->tenant != w->p.b->tenant ? FST_ARG("a top folder stays where it is") : VU_OK;
}
static int fsk_acl(const FsWalk *w) { return w->user == VFS_ADMIN || (w->why.right & VFS_WRITE_ACL); }

/* ================================================================ extensions: only for searching, the name stays whole */

static int fsk_ext_type(const char *p) {                              /* 0 not known, 1 program, 2 archive, 3 text, 4 picture, sound or film, 5 table or database */
    static const char *const known[] = {"", " exe dll so dylib msi com bat cmd ps1 sh ", " zip gz tgz xz bz2 zst 7z rar tar jar vcola ", " txt md rst c h cpp rs py js ts go java json yaml yml toml xml html css log ini ",
                                        " jpg jpeg png gif webp bmp tif tiff svg mp3 wav flac ogg opus mp4 mkv mov avi webm ", " vcol csv tsv xlsx parquet db sqlite "};
    char want[40];
    snprintf(want, sizeof want, " %s ", p);
    for (int k = 1; k < 6; k++) if (strstr(known[k], want)) return k;
    return 0;
}
static int fsk_ext(Vfs *v, const char *name, uint32_t len, uint64_t *id, char *err, size_t errlen) {
    char t[33];
    uint32_t n = 0, dot = len;
    *id = 0;
    while (dot > 1 && name[dot - 1] != '.') dot--;                    /* ".bashrc" has none */
    if (dot < 2 || dot == len || len - dot > 32) return VU_OK;
    for (uint32_t k = dot; k < len; k++) { const char c = name[k]; if ((unsigned char)c < 33 || (unsigned char)c > 126) return VU_OK; t[n++] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
    t[n] = 0;
    if (!v->ext_known) {
        FsRead r;
        int rc = fst_read_begin(v, FST_EXTENSIONS, 1u << FST_EX_ID | 1u << FST_EX_NAME, &r, err, errlen);
        if (rc) return rc;
        if (r.rows > FSR_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "file system: too many extensions");
        v->ext = (FsExt *)box_xcalloc(((size_t)r.rows + 1) * sizeof *v->ext);
        while (r.s && (rc = fst_read_next(&r, err, errlen)) > 0) for (uint64_t i = 0; i < r.got; i++) { uint64_t m; const uint8_t *p = fst_b(&r, FST_EX_NAME, i, &m); v->ext[v->next++] = (FsExt){fst_u(&r, FST_EX_ID, i), (char *)fst_dup(p, p ? m : 0)}; }
        fst_read_drop(&r);
        if (rc) return rc;
        v->ext_known = 1;
    }
    for (uint32_t k = 0; k < v->next; k++) if (!strcmp(v->ext[k].name, t)) { *id = v->ext[k].id; return VU_OK; }
    int rc = fst_id(v, id, err, errlen);
    if (rc) return rc;
    FsRows w;
    fst_rows_new(&w, fst_tab[FST_EXTENSIONS].col, fst_ncols(FST_EXTENSIONS), 1);
    fst_set_u(&w, FST_EX_ID, 0, *id); fst_set_b(&w, FST_EX_NAME, 0, t, n); fst_set_u(&w, FST_EX_KIND, 0, (uint64_t)fsk_ext_type(t));
    rc = fst_change(v, FST_EXTENSIONS, W5OP_APPEND, NULL, 0, &w, err, errlen);
    fst_rows_free(&w);
    FsExt *q = (FsExt *)box_xmalloc(((size_t)v->next + 1) * sizeof *q);
    if (v->next) memcpy(q, v->ext, (size_t)v->next * sizeof *q);
    q[v->next++] = (FsExt){*id, (char *)fst_dup(t, n)};
    free(v->ext); v->ext = q;
    return rc;
}

/* ================================================================ opening */

int vfs_make(const char *file, int mode, uint64_t perm, char *err, size_t errlen) {
    { const int no = file ? ro_is(file, err, errlen) : 0; if (no) return no; }
    VU_ERR;
    if (!file || mode < VFS_LINUX || mode > VFS_MASK16) return FST_ARG("invalid argument");
    if (!perm) perm = fsp_usual(mode, VFS_FOLDER); else if (mode == VFS_LINUX && !(perm & FSP_IFMT)) perm |= FSP_IFDIR;
    if (!vfs_perm_ok(mode, perm, VFS_FOLDER)) return FST_ARG("these are no rights for a folder");
    struct stat st;
    if (vcol_name_free(file, err, errlen)) return VU_E_ARG;
    if (!stat(file, &st)) return vu_fail(err, errlen, VU_E_EXISTS, "%s is there already", file);
    Vdb *d = NULL;
    VdbOpt o;
    memset(&o, 0, sizeof o);
    o.idle_ms = UINT32_MAX;
    const VHead what = {.flags = VCOL_F_FS, .may = VCOL_MAY_ALL, .ident = 1};
    int rc = vdb_init_head(file, FST_DB, &what, err, errlen);
    if (rc) return rc;
    if (!(rc = vdb_open(file, &o, &d, err, errlen))) rc = fst_make(d, mode, perm, err, errlen);
    if (!rc) rc = vdb_wal(d, 1, err, errlen);                         /* a commit is one flush of the log */
    if (d) { char e[300] = ""; const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    return rc;                                                        /* after an error the file stays: it has no table "state", so vfs_open refuses it */
}
int vfs_open(const char *file, const VfsOpt *o, Vfs **out, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !out) return FST_ARG("invalid argument");
    *out = NULL;
    Vfs *v = (Vfs *)box_xcalloc(sizeof *v);
    if (o) v->o = *o;
    v->user = v->o.user ? v->o.user : VFS_ADMIN;
    VdbOpt d;
    memset(&d, 0, sizeof d);
    d.wait_ms = v->o.wait_ms; d.durability = VDB_NORMAL; /* fst_end flushes */ d.read_only = v->o.read_only; d.idle_ms = v->o.idle_ms;
    int rc = vdb_open(file, &d, &v->d, err, errlen);
    if (rc) { free(v); return rc; }
    v->file = (char *)fst_dup(file, strlen(file));
    pthread_mutex_init(&v->mu, NULL); pthread_mutex_init(&v->log_mu, NULL);
    rc = fst_begin(v, 0, err, errlen);
    if (!rc) rc = fsr_who(v, v->user, vu_now_ms(), err, errlen);
    rc = fst_end(v, rc, err, errlen);
    if (rc) { char e[8]; vfs_close(v, e, sizeof e); return rc; }
    *out = v;
    return VU_OK;
}
int vfs_close(Vfs *v, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return VU_OK;
    fsd_close(v);
    const int rc = vdb_close(v->d, err, errlen);
    fst_forget(v); fsr_forget(v);
    for (uint32_t g = 0; g < FST_NGATHERED; g++) free(fst_cache_of(v, fst_gathered[g])->p);
    free(v->blob.p); free(v->said); free(v->aimed); free(v->file);
    for (int k = 0; k < v->ncctx; k++) if (v->cctx[k]) v9z_cctx_free(v->cctx[k]);
    free(v->cctx);
    pthread_mutex_destroy(&v->mu); pthread_mutex_destroy(&v->log_mu);
    free(v);
    return rc;
}
int vfs_as(Vfs *v, uint64_t user, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    int rc = fst_begin(v, 0, err, errlen);
    if (!rc) rc = fsr_who(v, user, vu_now_ms(), err, errlen);
    if (!rc) v->user = user;
    return fst_end(v, rc, err, errlen);
}

/* ================================================================ looking */

static void fsk_entry(const FsNode *x, const FsShared *s, uint16_t right, VfsEntry *o) {      /* without READ_META only that it is there */
    memset(o, 0, sizeof *o);
    o->kind = (int)x->kind; o->id = fsk_id(x); o->names = s ? s->names : 1; o->right = right; o->name = x->name ? x->name : ""; o->name_len = x->name_len; o->unicode = !(x->marks & FS_RAW_NAME);
    if (!(right & VFS_READ_META)) return;
    o->size = x->size; o->mtime = x->mtime; o->mode = (int)x->mode; o->perm = x->perm; o->owner = x->owner; o->group = x->group; o->policy = x->policy; o->own_grants = (x->marks & FS_OWN_GRANTS) != 0;
    o->attributes = (x->marks & FS_ATTRS) != 0; o->versions = (x->marks & FS_VERSIONS) != 0;
    if (x->kind == VFS_LINK) { o->target = x->target; o->target_len = x->target_len; }      /* that of a file is its bytes: only for who may read them */
}
int vfs_stat(Vfs *v, const char *path, VfsEntry *out, char *err, size_t errlen) {
    FSK_ARGS(path && out);
    memset(out, 0, sizeof *out);
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc && !(w.why.right & VFS_READ_META)) rc = fsk_no(err, errlen, "to see what is known of this entry");
    if (!rc) {
        VfsEntry e;
        fsk_entry(&w.x, w.s, w.why.right, &e);
        free(v->said); free(v->aimed);                                /* the branch may be thrown away with the next call */
        e.name = v->said = (char *)fst_dup(e.name, e.name_len); e.target = v->aimed = (uint8_t *)fst_dup(e.target, e.target_len);
        *out = e;
    }
    return fsk_end(v, &w, "fs.stat", path, 0, rc, err, errlen);
}

typedef struct { Vfs *v; FsWalk *w; const uint64_t *path; uint32_t npath; const char *after; uint64_t nafter; int (*each)(void *, const VfsEntry *); void *who; int stop, any; } FsList2;      /* any: rights are not asked */
static int fsk_list(FsList2 *l, const FsBranch *b, int32_t parent, const FsNode *low, const FsNode *high, uint32_t deep, char *err, size_t errlen) {
    uint32_t first;
    const uint32_t n = fsb_kids(b, parent, &first);
    if (deep > FSB_DEEP) return FST_BAD("file system: the ranges of a folder lie in a circle");
    uint8_t can[VFS_NODES_MOST];                                      /* 0: this one is certainly not seen. 1: ask */
    const int many = !l->any && n >= 32 && n <= VFS_NODES_MOST && !fsb_index(b);
    if (many) fsr_seen(l->v->people, &l->w->carry, &b->node[first], n, can);
    for (uint32_t k = first; k < first + n && !l->stop; k++) {
        const FsNode *x = &b->node[k];
        int rc;
        if (many && !can[k - first]) continue;
        if (x->kind == VFS_BRANCH) {
            const FsNode *next = k + 1 < first + n ? x + 1 : high;
            FsBranch *c;
            if (l->after && next && fsn_cmp(next->name, next->name_len, l->after, l->nafter) <= 0) continue;      /* all of this range is before it */
            if ((rc = fsw_branch(l->v, x->link, 1, l->path, l->npath, k > first ? x : low, next, &c, err, errlen)) || (rc = fsk_list(l, c, -1, k > first ? x : low, next, deep + 1, err, errlen))) return rc;
            continue;
        }
        if (l->after && fsn_cmp(x->name, x->name_len, l->after, l->nafter) <= 0) continue;
        FsWalk *w = l->w;                                             /* one step down and back again */
        const FsSum carry = w->carry, here = w->here;
        const FsNode was = w->x;
        const VfsWhy why = w->why;
        const VcolSafeFsStep last = w->step[w->nstep - 1];
        const uint32_t nstep = w->nstep;
        const uint64_t tenant = w->tenant;
        FsNode y = *x;
        FsShared *s;
        if (b->tenant != tenant) return FST_BAD("file system: branch %llu belongs to another tenant", VU_U(b->id));
        if ((rc = fsx_whole(l->v, tenant, &y, &s, err, errlen))) return rc;
        if (!tenant && !l->npath) w->tenant = fsr_home(l->v->people, y.key);
        w->x = y;
        rc = fsk_step(l->v, w, err, errlen);
        const uint16_t right = w->why.right;
        w->carry = carry; w->here = here; w->x = was; w->why = why; w->tenant = tenant; w->nstep = nstep; w->step[nstep - 1] = last;
        if (rc) return rc;
        if (!l->any && y.mode != VFS_LINUX && !(right & VFS_DISCOVER)) continue;      /* with Linux the folder alone decides which names are seen */
        VfsEntry e;
        fsk_entry(&y, s, right, &e);
        if (l->each(l->who, &e)) l->stop = 1;
    }
    return VU_OK;
}
/* any: also what the one who asks may not see. Only to find out whether something is still there: nothing of it goes to them */
static int fsk_list_of(Vfs *v, const char *path, const char *after, int any, int (*each)(void *who, const VfsEntry *e), void *who, char *err, size_t errlen) {
    FSK_ARGS(path && each);
    rc = fsk_begin(v, &w, path, any ? FSK_ANY : 0, err, errlen);
    if (!rc && w.x.kind != VFS_FOLDER) rc = FST_ARG("'%s' is no folder", path);
    if (!rc && !any && !(w.why.right & VFS_READ)) rc = fsk_no(err, errlen, "to list this folder");
    if (!rc) {
        uint64_t *ids = (uint64_t *)box_xmalloc(((size_t)w.npath + 1) * 8);
        uint32_t n = w.npath;
        if (n) memcpy(ids, w.path, (size_t)n * 8);
        if (w.p.at >= 0) ids[n++] = w.x.key;
        FsList2 l = {v, &w, ids, n, after, after ? strlen(after) : 0, each, who, 0, any};
        if (!w.x.link) rc = fsk_list(&l, w.p.b, (int32_t)w.p.at, NULL, NULL, 0, err, errlen);
        else { FsBranch *b; if (!(rc = fsw_branch(v, w.x.link, 0, ids, n, NULL, NULL, &b, err, errlen))) rc = fsk_list(&l, b, -1, NULL, NULL, 0, err, errlen); }
        free(ids);
    }
    return fsk_end(v, &w, "fs.list", path, 0, rc, err, errlen);
}
int vfs_list(Vfs *v, const char *path, const char *after, int (*each)(void *who, const VfsEntry *e), void *who, char *err, size_t errlen) { return fsk_list_of(v, path, after, 0, each, who, err, errlen); }

/* ================================================================ new entries, and those that go */

static int fsk_spill(Vfs *v, FsWalk *w, char *err, size_t errlen);     /* below, at the bytes */

static int fsk_kind_of(FsNode *x, char *err, size_t errlen) {         /* rights as the caller gave them -> as they are kept */
    if (!x->perm) x->perm = fsp_usual((int)x->mode, (int)x->kind);
    else if (x->mode == VFS_LINUX && !(x->perm & FSP_IFMT)) x->perm |= fsp_format((int)x->kind);
    return vfs_perm_ok((int)x->mode, x->perm, (int)x->kind) ? VU_OK : FST_ARG("these rights make no sense for this kind of entry");
}
static uint64_t fsk_letters(const FsWalk *w, int kind, int letters) { return letters >= 0 && w->x.mode == VFS_LINUX ? fsp_format(kind) | (uint64_t)letters : 0; }      /* w->x: the folder */
static int fsk_new_ok(const FsWalk *w, const char *path, char *err, size_t errlen) {
    if (w->found) return vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", path);
    return (w->why.right & (VFS_WRITE | VFS_EXECUTE)) == (VFS_WRITE | VFS_EXECUTE) ? VU_OK : fsk_no(err, errlen, "to put something into this folder");
}
/* a node with this name where the walk has ended. Its rights, owner, time and bytes are set; the branch has its texts afterwards */
static int fsk_hang(Vfs *v, FsWalk *w, FsNode *x, char *err, size_t errlen) {
    int rc = w->npath + 1 > VFS_DEEP_MOST ? vu_fail(err, errlen, VU_E_LIMIT, "more than %u folders in each other", VFS_DEEP_MOST) : fst_id(v, &x->key, err, errlen);
    if (!rc && x->kind == VFS_FILE) rc = fsk_ext(v, w->name, w->len, &x->ext, err, errlen);
    if (!rc) rc = fsx_use(v, w->tenant, 0, x->size, 1, err, errlen);
    if (rc) return rc;
    x->parent = w->under;
    x->name = (char *)fst_dup(w->name, w->len); x->name_len = w->len; if (!wj_utf8((const uint8_t *)w->name, w->len)) x->marks |= FS_RAW_NAME;
    fsb_append(w->p.b, x);
    memset(x, 0, sizeof *x);
    rc = fsb_sort(w->p.b, err, errlen);
    return rc ? rc : fsb_fit(v, w->p.via, w->p.nvia, err, errlen);
}
/* a new entry. kind, mode (< 0: that of the folder), perm, and what the kind needs are set */
static int fsk_add(Vfs *v, FsWalk *w, FsNode *x, int mode, char *err, size_t errlen) {
    x->mode = mode < 0 ? w->x.mode : (uint32_t)mode;
    const int rc = fsk_kind_of(x, err, errlen);
    if (rc) return rc;
    x->owner = w->user; x->group = w->x.group; if (!x->mtime) x->mtime = fst_now_ns();
    return fsk_hang(v, w, x, err, errlen);
}
int vfs_folder(Vfs *v, const char *path, int mode, uint64_t perm, char *err, size_t errlen) {
    FSK_ARGS(path && mode <= VFS_MASK16);
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_NEW, err, errlen);
    if (!rc) rc = fsk_new_ok(&w, path, err, errlen);
    if (!rc) { FsNode x = {.kind = VFS_FOLDER, .perm = perm}; rc = fsk_add(v, &w, &x, mode, err, errlen); }
    return fsk_end(v, &w, "fs.folder", path, 0, rc, err, errlen);
}
int vfs_link(Vfs *v, const char *path, const uint8_t *target, uint64_t len, char *err, size_t errlen) {
    FSK_ARGS(path && target && len && len <= VFS_TARGET_MOST && !memchr(target, 0, (size_t)len));
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_NEW, err, errlen);
    if (!rc) rc = fsk_new_ok(&w, path, err, errlen);
    if (!rc) {
        FsNode x = {.kind = VFS_LINK, .target = (uint8_t *)fst_dup(target, len), .target_len = (uint32_t)len};
        rc = fsk_add(v, &w, &x, -1, err, errlen);
        free(x.target);                                               /* NULL when the branch has taken it */
    }
    return fsk_end(v, &w, "fs.link", path, 0, rc, err, errlen);
}
/* the branch of a folder without entries, and the ranges below it, go. An entry anywhere: VU_E_ARG */
static int fsk_empty(Vfs *v, uint64_t link, const uint64_t *path, uint32_t npath, uint32_t form, uint32_t deep, char *err, size_t errlen) {
    FsBranch *b;
    int rc = fsw_branch(v, link, form, path, npath, NULL, NULL, &b, err, errlen);
    if (!rc && b->n && !fsb_index(b)) rc = FST_ARG("the folder is not empty");
    if (!rc && deep > FSB_DEEP) rc = FST_BAD("file system: the ranges of a folder lie in a circle");
    for (uint32_t k = 0; !rc && k < b->n; k++) rc = fsk_empty(v, b->node[k].link, path, npath, 1, deep + 1, err, errlen);
    if (!rc) b->gone = 1;
    return rc;
}
/* the entry goes. Then fsb_join. A folder that is not empty: VU_E_ARG */
static int fsk_out(Vfs *v, FsWalk *w, char *err, size_t errlen) {
    int rc = VU_OK;
    if (w->x.kind == VFS_FOLDER) {
        uint32_t first;
        if (!w->x.link) { if (fsb_kids(w->p.b, (int32_t)w->p.at, &first)) rc = FST_ARG("the folder is not empty"); }
        else {
            uint64_t *ids = (uint64_t *)box_xmalloc(((size_t)w->npath + 1) * 8);
            if (w->npath) memcpy(ids, w->path, (size_t)w->npath * 8);
            ids[w->npath] = w->x.key;
            rc = fsk_empty(v, w->x.link, ids, w->npath + 1, 0, 0, err, errlen);
            free(ids);
        }
    }
    if (!rc && w->s && w->s->names > 1) { w->s->names--; w->s->dirty = 1; }      /* the file has other names */
    else if (!rc) {
        rc = fsx_gone(v, &w->x, w->p.b->tenant, err, errlen);
        if (!rc) rc = fsr_uses(v, w->x.policy, -1, err, errlen);
        if (!rc && w->s) w->s->gone = 1;
    }
    if (!rc) rc = fsx_use(v, w->p.b->tenant, 0, 0, -1, err, errlen);
    if (!rc) {
        uint8_t *mark = (uint8_t *)box_xcalloc(w->p.b->n);
        mark[w->p.at] = 1;
        rc = fsb_take(w->p.b, mark, NULL, -1, err, errlen);
        free(mark);
    }
    return rc;
}
static int fsk_may(Vfs *v, const char *path, uint16_t bit, char *err, size_t errlen) {      /* VU_OK: it could go (bit: VFS_DELETE, VFS_RENAME). For mount/: Windows asks before it does it */
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc) rc = fsk_fixed(&w, err, errlen);
    if (!rc && !fsk_may_go(&w, bit)) rc = fsk_no(err, errlen, "to delete or move this entry");
    return fsk_end(v, &w, "fs.may", path, 0, rc, err, errlen);
}
int vfs_remove(Vfs *v, const char *path, char *err, size_t errlen) {
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc) rc = fsk_fixed(&w, err, errlen);
    if (!rc && !fsk_may_go(&w, VFS_DELETE)) rc = fsk_no(err, errlen, "to delete this entry");
    if (!rc) rc = fsk_out(v, &w, err, errlen);
    if (!rc) rc = fsb_join(v, w.p.via, w.p.nvia, err, errlen);
    return fsk_end(v, &w, "fs.remove", path, 0, rc, err, errlen);
}

static int fsk_same_rules(const FsWalk *a, const FsWalk *b) {         /* do the same policies come from above? a has been found, b has not */
    uint32_t na = a->nstep - 1, nb = b->nstep;                        /* the last step of a is the entry itself */
    if (nb && !b->step[nb - 1].policy && !b->step[nb - 1].own_grants) nb--;
    if (na != nb) return 0;
    for (uint32_t k = 0; k < na; k++) if (a->step[k].policy != b->step[k].policy || a->step[k].own_grants != b->step[k].own_grants) return 0;
    return 1;
}
int vfs_name(Vfs *v, const char *path, const char *as, char *err, size_t errlen) {
    FSK_ARGS(path && as);
    FsWalk z;
    memset(&z, 0, sizeof z);
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc && w.x.kind != VFS_FILE) rc = FST_ARG("'%s' is no file, and only files have several names", path);
    if (!rc) rc = fsk_walk(v, &z, as, FSK_NEW, v->user, err, errlen);
    if (!rc) rc = fsk_new_ok(&z, as, err, errlen);
    if (!rc && z.tenant != w.tenant) rc = fsk_no(err, errlen, "to share a file between tenants");
    if (!rc && v->user != VFS_ADMIN && w.x.owner != v->user && (w.why.right & (VFS_READ | VFS_WRITE)) != (VFS_READ | VFS_WRITE)) rc = fsk_no(err, errlen, "to give another name to a file of somebody else that one may not read and write");
    if (!rc && !fsk_same_rules(&w, &z) && !(w.why.right & VFS_WRITE_ACL)) rc = fsk_no(err, errlen, "other rules hold there, and to change those of this file is not allowed");
    if (!rc && w.s && w.s->names >= VFS_NAMES_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "a file has at most %u names", VFS_NAMES_MOST);
    if (!rc) rc = fsk_spill(v, &w, err, errlen);
    if (!rc && !w.s) {                                                /* the second name: all but the name goes into a row of its own, with the id of the entry */
        FsNode *x = &w.p.b->node[w.p.at];
        uint64_t key = 0;
        if (!(rc = fst_id(v, &key, err, errlen))) {
            FsShared *n = (FsShared *)box_xcalloc(sizeof *n);
            n->id = x->key; n->dirty = n->fresh = 1; n->names = 1; n->tenant = w.tenant;
            n->x = w.x; n->x.name = NULL; n->x.name_len = 0; n->x.marks &= ~(uint32_t)FS_RAW_NAME; n->x.ext = 0; n->x.parent = -1;
            fst_cache_put(&v->shared, n);
            x->key = key; x->link = n->id; x->marks = (x->marks & FS_RAW_NAME) | FS_SHARED;
            x->size = 0; x->mtime = 0; x->mode = 0; x->perm = x->owner = x->group = x->policy = 0;
            w.p.b->dirty = 1; w.s = n;
        }
    }
    if (!rc) {
        FsNode x = {.kind = VFS_FILE, .marks = FS_SHARED, .link = w.s->id};
        w.s->names++; w.s->dirty = 1;
        rc = fsk_hang(v, &z, &x, err, errlen);
    }
    fsk_free(&z);
    return fsk_end(v, &w, "fs.name", path, 0, rc, err, errlen);
}
int vfs_move(Vfs *v, const char *from, const char *to, int over, char *err, size_t errlen) {
    FSK_ARGS(from && to);
    FsWalk z;
    FsBranch t;
    int none = 0;                                                     /* 1: there is nothing to do */
    memset(&z, 0, sizeof z); memset(&t, 0, sizeof t);
    rc = fsk_begin(v, &w, from, FSK_WRITE, err, errlen);
    if (!rc) rc = fsk_fixed(&w, err, errlen);
    if (!rc) rc = fsk_walk(v, &z, to, FSK_NEW, v->user, err, errlen);
    if (!rc && z.found && !over) rc = vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", to);
    if (!rc && !fsk_may_go(&w, VFS_RENAME)) rc = fsk_no(err, errlen, "to move this entry or to give it another name");
    for (uint32_t k = 0; k < z.npath && !rc; k++) if (z.path[k] == w.x.key) rc = FST_ARG("a folder cannot go into itself");
    if (!rc && z.tenant != w.tenant) rc = fsk_no(err, errlen, "to move something from one tenant to another");
    if (!rc && z.found) {
        rc = fsk_fixed(&z, err, errlen);
        if (!rc && z.x.key == w.x.key) none = 1;                      /* the same entry, or two names of one file: both stay, as on Linux */
        else if (!rc && (z.x.kind == VFS_FOLDER) != (w.x.kind == VFS_FOLDER)) rc = FST_ARG("a folder does not take the place of something else, nor the other way round");
        else if (!rc && !fsk_may_go(&z, VFS_DELETE)) rc = fsk_no(err, errlen, "to delete the entry that is there");
        else if (!rc && !(rc = fsk_out(v, &z, err, errlen)) && !(rc = fsb_join(v, z.p.via, z.p.nvia, err, errlen))) {      /* places in the branches have changed: both ways once more */
            fsk_free(&z); fsk_free(&w);
            if (!(rc = fsk_walk(v, &w, from, 0, v->user, err, errlen))) rc = fsk_walk(v, &z, to, FSK_NEW, v->user, err, errlen);
        }
    }
    if (!rc && !none) rc = fsk_new_ok(&z, to, err, errlen);
    if (!rc && !none && !fsk_same_rules(&w, &z) && !(w.why.right & VFS_WRITE_ACL)) rc = fsk_no(err, errlen, "other rules hold there, and to change those of this entry is not allowed");
    if (!rc && !none) {
        const uint64_t below = z.under >= 0 ? z.p.b->node[z.under].key : 0;      /* its place changes when something is taken out before it */
        const int far = w.npath != z.npath || (w.npath && memcmp(w.path, z.path, (size_t)w.npath * 8));
        uint8_t *mark = (uint8_t *)box_xcalloc(w.p.b->n);
        mark[w.p.at] = 1; fsb_mark_below(w.p.b, mark);
        rc = fsb_take(w.p.b, mark, &t, -1, err, errlen);
        free(mark);
        if (!rc) {                                                    /* node 0 is the entry, the others are below it */
            FsNode *x = &t.node[0];
            free(x->name);
            x->name = (char *)fst_dup(z.name, z.len); x->name_len = z.len;
            x->marks = (x->marks & ~(uint32_t)FS_RAW_NAME) | (wj_utf8((const uint8_t *)z.name, z.len) ? 0 : FS_RAW_NAME);
            if (x->kind == VFS_FILE) rc = fsk_ext(v, z.name, z.len, &x->ext, err, errlen);
        }
        if (!rc && far) {
            uint32_t deep = 1;
            for (int32_t k = (int32_t)t.n - 1; k >= 0; k = t.node[k].parent) deep += t.node[k].parent >= 0;      /* breadth first: the last one lies deepest */
            if (z.npath + deep > VFS_DEEP_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "there would be more than %u folders in each other", VFS_DEEP_MOST);
            mark = (uint8_t *)box_xmalloc(t.n);
            memset(mark, 1, t.n);
            if (!rc) rc = fsw_repath(v, &t, mark, w.npath, z.path, z.npath, err, errlen);
            free(mark);
        }
        int32_t under = -1;
        for (uint32_t k = 0; k < z.p.b->n && below; k++) if (z.p.b->node[k].key == below) under = (int32_t)k;
        if (!rc && below && under < 0) rc = vu_fail(err, errlen, VU_E_OTHER, "file system: the folder is gone");
        if (!rc) rc = fsb_take_all(&t, z.p.b, under, err, errlen);
        if (!rc) rc = fsb_fit(v, z.p.via, z.p.nvia, err, errlen);
        if (!rc) rc = fsb_join(v, w.p.via, w.p.nvia, err, errlen);
        for (uint32_t k = 0; k < t.n; k++) fsn_free(&t.node[k]);
        free(t.node);
    }
    fsk_free(&z);
    return fsk_end(v, &w, "fs.move", from, 0, rc, err, errlen);
}

static void fsk_set(Vfs *v, FsWalk *w, const FsNode *x) {             /* mode, perm, owner, group, policy, marks and time of the entry */
    if (w->p.at < 0) {
        v->st.s[FSS_MODE] = x->mode; v->st.s[FSS_PERM] = x->perm; v->st.s[FSS_OWNER] = x->owner; v->st.s[FSS_GROUP] = x->group; v->st.s[FSS_POLICY] = x->policy; v->st.s[FSS_MARKS] = x->marks & FS_ATTRS;
        memcpy(&v->st.s[FSS_MTIME], &x->mtime, 8);
        return;
    }
    FsNode *z = w->s ? &w->s->x : &w->p.b->node[w->p.at];
    z->mode = x->mode; z->perm = x->perm; z->owner = x->owner; z->group = x->group; z->policy = x->policy; z->marks = w->s ? x->marks & ~(uint32_t)FS_RAW_NAME : x->marks; z->mtime = x->mtime;
    if (w->s) w->s->dirty = 1; else w->p.b->dirty = 1;
}
static int fsk_admin(Vfs *v, int write, char *err, size_t errlen) {
    int rc = fst_begin(v, write, err, errlen);
    if (!rc) rc = fsr_who(v, v->user, vu_now_ms(), err, errlen);
    return rc ? rc : v->user == VFS_ADMIN ? VU_OK : fsk_no(err, errlen, "only the administrator does this");
}

/* ================================================================ bytes */

static int fsk_file(const FsWalk *w, const char *path, char *err, size_t errlen) { return w->x.kind == VFS_FILE ? VU_OK : FST_ARG("'%s' is no file", path); }
static void fsk_touch(FsWalk *w, uint64_t link, uint64_t size) {     /* new bytes. The marks may have changed, too */
    FsNode *x = w->s ? &w->s->x : &w->p.b->node[w->p.at];
    x->link = link; x->size = size; x->mtime = fst_now_ns();
    if (w->s) { x->marks = w->x.marks & ~(uint32_t)FS_RAW_NAME; w->s->dirty = 1; } else { x->marks = w->x.marks; w->p.b->dirty = 1; }
}
/* ---- a small file: its bytes stand in the tree, as the target of its node. One with several names or with versions has pieces like the large ones */
static int fsk_small_ok(const FsWalk *w, uint64_t n) {                /* may n bytes stand there? */
    uint64_t all = n;
    if (n > VFS_SMALL_MOST || w->s) return 0;
    for (uint32_t k = 0; k < w->p.b->n; k++) if (w->p.b->node[k].kind == VFS_FILE && (int64_t)k != w->p.at) all += w->p.b->node[k].target_len;
    return all <= VFS_SMALL_ALL;
}
static void fsk_small_set(FsWalk *w, const uint8_t *p, uint64_t n) {  /* p may be the old ones. n 0: none */
    FsNode *x = &w->p.b->node[w->p.at];
    uint8_t *q = n ? (uint8_t *)fst_dup(p, n) : NULL;
    free(x->target);
    x->target = w->x.target = q; x->target_len = w->x.target_len = (uint32_t)n;
}
static int fsk_spill(Vfs *v, FsWalk *w, char *err, size_t errlen) {   /* they get pieces. The file stays the same */
    uint64_t file = 0;
    if (w->x.kind != VFS_FILE || !w->x.target_len) return VU_OK;
    const int rc = fsc_put(v, &file, 0, w->tenant, w->x.target, w->x.target_len, err, errlen);
    if (rc) return rc;
    fsk_small_set(w, NULL, 0);
    w->p.b->node[w->p.at].link = w->x.link = file; w->p.b->dirty = 1;
    return VU_OK;
}
static int fsk_old(Vfs *v, FsWalk *w, uint64_t size, char *err, size_t errlen) {      /* before a file changes: the old bytes are kept if they are to be, and there is room for the new ones */
    uint64_t no;
    int rc = v->st.s[FSS_KEEP] ? fsk_spill(v, w, err, errlen) : VU_OK;
    if (rc) return rc;
    rc = fsx_version_save(v, &w->x, w->tenant, 0, &no, err, errlen);
    return rc ? rc : fsx_use(v, w->tenant, w->x.size, size, 0, err, errlen);
}
/* the bytes of a file where the walk has ended. letters: of a new one in a folder with the rights of Linux its nine letters rwx, -1: the usual ones. mtime 0: now */
static int fsk_put(Vfs *v, FsWalk *w, const char *path, const uint8_t *p, uint64_t n, int letters, int64_t mtime, char *err, size_t errlen) {
    int rc;
    if (w->found) {
        rc = fsk_file(w, path, err, errlen);
        if (!rc && !(w->why.right & VFS_WRITE)) rc = fsk_no(err, errlen, "to write into this file");
        if (!rc) rc = fsk_old(v, w, n, err, errlen);
        uint64_t file = w->x.link;
        const int small = !rc && n && fsk_small_ok(w, n);
        if (!rc) rc = fsc_put(v, &file, w->x.size, w->tenant, p, small ? 0 : n, err, errlen);      /* small: the pieces go */
        if (!rc && !w->s) fsk_small_set(w, p, small ? n : 0);
        if (!rc) fsk_touch(w, file, n);
        if (!rc && mtime) *(w->s ? &w->s->x.mtime : &w->p.b->node[w->p.at].mtime) = mtime;
    } else if (!(rc = fsk_new_ok(w, path, err, errlen))) {
        FsNode x = {.kind = VFS_FILE, .size = n, .mtime = mtime, .perm = fsk_letters(w, VFS_FILE, letters)};
        if (n && fsk_small_ok(w, n)) { x.target = (uint8_t *)fst_dup(p, n); x.target_len = (uint32_t)n; }
        else rc = fsc_put(v, &x.link, 0, w->tenant, p, n, err, errlen);
        if (!rc) rc = fsk_add(v, w, &x, -1, err, errlen);
        free(x.target);                                               /* NULL when the branch has taken it */
    }
    return rc;
}
int vfs_put(Vfs *v, const char *path, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    FSK_ARGS(path && (p || !n));
    if (n > VFS_SIZE_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_NEW, err, errlen);
    if (!rc) rc = fsk_put(v, &w, path, p, n, -1, 0, err, errlen);
    return fsk_end(v, &w, "fs.put", path, 0, rc, err, errlen);
}
/* ---- many entries in one step */
static int fsk_item(Vfs *v, FsWalk *w, const VfsItem *it, char *err, size_t errlen) {
    int rc = fsk_walk(v, w, it->path, FSK_WRITE | (it->kind ? FSK_NEW : FSK_ACL), v->user, err, errlen);
    if (rc) return rc;
    if (it->kind == VFS_FILE) return fsk_put(v, w, it->path, it->p, it->n, it->letters, it->mtime, err, errlen);
    if (!it->kind) {                                                  /* only the letters of what is there */
        if (w->x.mode != VFS_LINUX || (w->x.perm & 0777) == (uint64_t)it->letters) return VU_OK;
        if (!fsk_acl(w)) return fsk_no(err, errlen, "to change the rights of this entry");
        FsNode x = w->x;
        x.perm = (x.perm & ~(uint64_t)0777) | (uint64_t)it->letters;
        fsk_set(v, w, &x);
        return VU_OK;
    }
    if (it->kind == VFS_FOLDER && w->found && w->x.kind == VFS_FOLDER && it->mtime) {
        if (!(w->why.right & VFS_WRITE_META)) return fsk_no(err, errlen, "to change the time of this entry");
        FsNode x = w->x;
        x.mtime = it->mtime;
        fsk_set(v, w, &x);
        return VU_OK;
    }
    if (it->kind == VFS_FOLDER && w->found) return w->x.kind == VFS_FOLDER ? VU_OK : vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there and is no folder", it->path);
    if ((rc = fsk_new_ok(w, it->path, err, errlen))) return rc;
    FsNode x = {.kind = (uint32_t)it->kind, .mtime = it->mtime, .perm = it->kind == VFS_FOLDER ? fsk_letters(w, VFS_FOLDER, it->letters) : 0};
    if (it->kind == VFS_LINK) { x.target = (uint8_t *)fst_dup(it->p, it->n); x.target_len = (uint32_t)it->n; }
    rc = fsk_add(v, w, &x, -1, err, errlen);
    free(x.target);
    return rc;
}
/* all of them or none. *bad: the one that failed; n: it was none of them */
static int fsk_items(Vfs *v, const VfsItem *it, uint32_t n, uint32_t *bad, char *err, size_t errlen) {
    static const char *const what[] = {"fs.perm", "fs.folder", "fs.put", "fs.link"};
    uint64_t *id = (uint64_t *)box_xcalloc((size_t)n * 16);           /* and the tenant */
    int rc = fst_begin(v, 1, err, errlen);
    if (!rc) rc = fsk_must(v, 1, err, errlen);
    *bad = n;
    v->beside.on = !rc && n > 1;                                      /* one alone is stored as by vfs_put */
    for (uint32_t k = 0; k < n && !rc; k++) {
        FsWalk w;
        if ((rc = fsk_item(v, &w, &it[k], err, errlen))) *bad = k;
        else { id[2 * k] = w.found ? fsk_id(&w.x) : 0; id[2 * k + 1] = w.tenant; }
        fsk_free(&w);
    }
    const int log = v->in ? (int)v->st.s[FSS_LOG] : 0;
    rc = fst_end(v, rc, err, errlen);
    if (rc == VU_E_PERM && *bad < n) fsk_audit(v, what[it[*bad].kind], it[*bad].path, 0, 0, rc);
    for (uint32_t k = 0; k < n && !rc; k++)
        if (!it[k].kind || (log & VFS_LOG_CHANGE && (!id[2 * k] || fsk_log_new(v, what[it[k].kind], id[2 * k])))) fsk_audit(v, what[it[k].kind], it[k].path, id[2 * k], id[2 * k + 1], VU_OK);
    free(id);
    return rc;
}
int vfs_many(Vfs *v, const VfsItem *it, uint32_t n, uint32_t *done, char *err, size_t errlen) {
    VU_ERR;
    uint32_t at = 0, bad;
    int rc = VU_OK;
    if (done) *done = 0;
    if (!v) return FST_ARG("no file system is open");
    for (uint32_t k = 0; k < n; k++) {
        const VfsItem *x = it ? &it[k] : NULL;
        if (!x || !x->path || x->kind < 0 || x->kind > VFS_LINK || (x->n && !x->p) || x->letters < -1 || x->letters > 0777 || (!x->kind && x->letters < 0)
            || (x->kind == VFS_LINK && (!x->n || x->n > VFS_TARGET_MOST || memchr(x->p, 0, (size_t)x->n)))) return FST_ARG("entry %u: invalid argument", k);
        if (x->n > VFS_SIZE_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    }
    while (at < n && !rc) {
        uint32_t m = 0;
        for (uint64_t bytes = 0; at + m < n && m < VFS_MANY && (!m || bytes + it[at + m].n <= VFS_BLOB_MOST); m++) bytes += it[at + m].n;
        rc = fsk_items(v, it + at, m, &bad, err, errlen);
        if (rc && bad < m && m > 1) {                                 /* nothing of it is there: those before the bad one once more, then that one alone, as if each had been a call */
            rc = bad ? fsk_items(v, it + at, bad, &m, err, errlen) : VU_OK;
            if (rc) break;
            at += bad;
            rc = fsk_items(v, it + at, 1, &bad, err, errlen);
            m = 1;
        }
        if (!rc) at += m;
    }
    if (done) *done = at;
    return rc;
}
/* how FSK_ANY: the right was looked at before, when the file was opened (mount/) */
static int fsk_writes(Vfs *v, const char *path, const VfsPart *part, uint32_t n, int how, char *err, size_t errlen) {
    FSK_ARGS(path && (part || !n));
    rc = fsk_begin(v, &w, path, FSK_WRITE | how, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(how & FSK_ANY) && !(w.why.right & VFS_WRITE) && !(n && part[0].at == w.x.size && w.why.right & VFS_APPEND)) rc = fsk_no(err, errlen, "to write there");
    uint64_t file, size = w.x.size, all = 0, end = size, last = 0;
    int plain = 1;                                                    /* they rise, and none lies on another */
    for (uint32_t k = 0; k < n && !rc; k++) {
        plain &= part[k].at >= last && (part[k].p || !part[k].n);
        if (part[k].at > VFS_SIZE_MOST || part[k].n > VFS_SIZE_MOST - part[k].at) rc = vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
        else if (part[k].n) { all += part[k].n; if (part[k].at + part[k].n > end) end = part[k].at + part[k].n; }
        last = part[k].at + part[k].n;
    }
    if (!rc && all) rc = fsk_old(v, &w, end, err, errlen);
    if (!rc && all && plain && !w.x.link && fsk_small_ok(&w, end)) {
        uint8_t b[VFS_SMALL_MOST] = {0};
        if (w.x.target_len) memcpy(b, w.x.target, w.x.target_len);
        for (uint32_t k = 0; k < n; k++) if (part[k].n) memcpy(b + part[k].at, part[k].p, (size_t)part[k].n);
        fsk_small_set(&w, b, end); fsk_touch(&w, 0, end);
    } else if (!rc && all && !(rc = fsk_spill(v, &w, err, errlen))) {
        file = w.x.link;
        if (!(rc = fsc_writes(v, &file, &size, w.tenant, part, n, err, errlen))) fsk_touch(&w, file, size);
    }
    return fsk_end(v, &w, "fs.write", path, 0, rc, err, errlen);
}
int vfs_writes(Vfs *v, const char *path, const VfsPart *part, uint32_t n, char *err, size_t errlen) { return fsk_writes(v, path, part, n, 0, err, errlen); }
int vfs_write(Vfs *v, const char *path, uint64_t at, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    const VfsPart one = {at, p, n};
    return fsk_writes(v, path, &one, 1, 0, err, errlen);
}
static int fsk_cut(Vfs *v, const char *path, uint64_t size, int how, char *err, size_t errlen) {
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, FSK_WRITE | how, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(how & FSK_ANY) && !(w.why.right & VFS_WRITE)) rc = fsk_no(err, errlen, "to change the size of this file");
    if (!rc && size > VFS_SIZE_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    if (!rc && size != w.x.size && !(rc = fsk_old(v, &w, size, err, errlen))) {
        uint64_t file, now = w.x.size;
        if (!w.x.link && fsk_small_ok(&w, size)) {
            uint8_t b[VFS_SMALL_MOST] = {0};
            if (w.x.target_len) memcpy(b, w.x.target, w.x.target_len < size ? w.x.target_len : (size_t)size);
            fsk_small_set(&w, b, size); fsk_touch(&w, 0, size);
        } else if (!(rc = fsk_spill(v, &w, err, errlen))) {
            file = w.x.link;
            if (!(rc = fsc_resize(v, &file, &now, w.tenant, size, err, errlen))) fsk_touch(&w, file, now);
        }
    }
    return fsk_end(v, &w, "fs.cut", path, 0, rc, err, errlen);
}
int vfs_cut(Vfs *v, const char *path, uint64_t size, char *err, size_t errlen) { return fsk_cut(v, path, size, 0, err, errlen); }
static int fsk_hole(Vfs *v, const char *path, uint64_t from, uint64_t len, int how, char *err, size_t errlen) {      /* zeros that take no room; the size stays */
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, FSK_WRITE | how, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(how & FSK_ANY) && !(w.why.right & VFS_WRITE)) rc = fsk_no(err, errlen, "to write there");
    if (!rc && !(rc = fsk_old(v, &w, w.x.size, err, errlen))) {
        if (!w.x.target_len) rc = fsc_zero(v, w.x.link, w.x.size, from, len, err, errlen);
        else if (from < w.x.size) memset(w.x.target + from, 0, (size_t)(len < w.x.size - from ? len : w.x.size - from));      /* those of the node itself */
        if (!rc) fsk_touch(&w, w.x.link, w.x.size);
    }
    return fsk_end(v, &w, "fs.hole", path, 0, rc, err, errlen);
}
static int fsk_read(Vfs *v, const char *path, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, int how, char *err, size_t errlen) {
    FSK_ARGS(path && got && (out || !n));
    *got = 0;
    rc = fsk_begin(v, &w, path, how, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(how & FSK_ANY) && !(w.why.right & VFS_READ)) rc = fsk_no(err, errlen, "to read this file");
    if (!rc && at < w.x.size && n) {
        FsRow *top;
        const uint64_t m = n < w.x.size - at ? n : w.x.size - at;
        if (w.x.target_len) { memcpy(out, w.x.target + at, (size_t)m); *got = m; }
        else if (!(rc = fsc_top(v, w.x.link, w.x.size, &top, err, errlen)) && !(rc = fsc_read(v, top, at, out, m, err, errlen))) *got = m;
    }
    return fsk_end(v, &w, "fs.read", path, 0, rc, err, errlen);
}
int vfs_read(Vfs *v, const char *path, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, char *err, size_t errlen) { return fsk_read(v, path, at, out, n, got, 0, err, errlen); }

/* ================================================================ the log of access */

int vfs_log(Vfs *v, int what, char *err, size_t errlen) {
    VU_ERR;
    if (!v || what < 0 || what > 15) return FST_ARG("invalid argument");
    const int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) v->st.s[FSS_LOG] = (uint64_t)what;
    return fsk_end(v, NULL, "fs.log", NULL, 1, rc, err, errlen);      /* also that nothing is written down any more is written down */
}
int vfs_logged(Vfs *v, int *what, char *err, size_t errlen) {
    VU_ERR;
    if (!v || !what) return FST_ARG("invalid argument");
    const int rc = fst_begin(v, 0, err, errlen);
    if (!rc) *what = (int)v->st.s[FSS_LOG];
    return fst_end(v, rc, err, errlen);
}

/* ================================================================ older versions */

int vfs_versions_keep(Vfs *v, uint32_t most, uint64_t gap_ms, char *err, size_t errlen) {
    VU_ERR;
    if (!v || most > VFS_VERSIONS_MOST) return FST_ARG(v ? "at most %u versions of a file" : "no file system is open", VFS_VERSIONS_MOST);
    const int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) { v->st.s[FSS_KEEP] = most; v->st.s[FSS_GAP] = gap_ms; }
    return fsk_end(v, NULL, "fs.versions.keep", NULL, 0, rc, err, errlen);
}
int vfs_version_save(Vfs *v, const char *path, uint64_t *no, char *err, size_t errlen) {
    FSK_ARGS(path && no);
    *no = 0;
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(w.why.right & VFS_WRITE)) rc = fsk_no(err, errlen, "to keep a version of this file");
    if (!rc) rc = fsk_spill(v, &w, err, errlen);
    if (!rc) rc = fsx_version_save(v, &w.x, w.tenant, 1, no, err, errlen);
    if (!rc) fsk_set(v, &w, &w.x);
    rc = fsk_end(v, &w, "fs.version.save", path, 0, rc, err, errlen);
    if (rc) *no = 0;
    return rc;
}
int vfs_versions(Vfs *v, const char *path, int (*each)(void *who, const VfsVersion *x), void *who, char *err, size_t errlen) {
    FSK_ARGS(path && each);
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(w.why.right & VFS_READ_META)) rc = fsk_no(err, errlen, "to see what is known of this file");
    if (!rc && w.x.marks & FS_VERSIONS) {
        FsSide *s;
        VfsVersion x;
        rc = fsx_side(v, FST_VERSIONS, w.x.key, 0, &s, err, errlen);
        for (uint32_t k = 0; !rc && k < fsx_versions_n(s); k++) { fsx_version_get(s, k, &x); if (each(who, &x)) break; }
    }
    return fsk_end(v, &w, "fs.versions", path, 0, rc, err, errlen);
}
int vfs_version_read(Vfs *v, const char *path, uint64_t no, uint64_t at, uint8_t *out, uint64_t n, uint64_t *got, char *err, size_t errlen) {
    FSK_ARGS(path && got && (out || !n));
    FsSide *s;
    FsRow *top;
    VfsVersion x;
    uint32_t k;
    uint64_t file;
    *got = 0;
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(w.why.right & VFS_READ)) rc = fsk_no(err, errlen, "to read this file");
    if (!rc) rc = fsx_version_find(v, &w.x, no, &s, &k, &x, &file, err, errlen);
    if (!rc && at < x.size && n) {
        const uint64_t m = n < x.size - at ? n : x.size - at;
        if (!(rc = fsc_top(v, file, x.size, &top, err, errlen)) && !(rc = fsc_read(v, top, at, out, m, err, errlen))) *got = m;
    }
    return fsk_end(v, &w, "fs.version.read", path, 0, rc, err, errlen);
}
int vfs_version_restore(Vfs *v, const char *path, uint64_t no, char *err, size_t errlen) {
    FSK_ARGS(path);
    FsSide *s;
    FsRow *old, *copy = NULL, *now;
    VfsVersion x;
    uint32_t k;
    uint64_t file, made;
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !(w.why.right & VFS_WRITE)) rc = fsk_no(err, errlen, "to write into this file");
    if (!rc) rc = fsx_version_find(v, &w.x, no, &s, &k, &x, &file, err, errlen);
    if (!rc) rc = fsk_spill(v, &w, err, errlen);
    if (!rc && !(rc = fsc_top(v, file, x.size, &old, err, errlen))) rc = fsc_copy(v, old, 0, &copy, err, errlen);      /* first: keeping what is there now may push this one out */
    if (!rc) rc = fsx_version_save(v, &w.x, w.tenant, 1, &made, err, errlen);
    if (!rc) rc = fsx_use(v, w.tenant, w.x.size, x.size, 0, err, errlen);
    if (!rc && w.x.link && !(rc = fsc_top(v, w.x.link, w.x.size, &now, err, errlen))) rc = fsc_drop(v, now, err, errlen);
    if (!rc) fsk_touch(&w, copy->id, x.size);
    return fsk_end(v, &w, "fs.version.restore", path, 0, rc, err, errlen);
}
int vfs_version_drop(Vfs *v, const char *path, uint64_t no, char *err, size_t errlen) {
    FSK_ARGS(path);
    FsSide *s;
    VfsVersion x;
    uint32_t k = 0;
    uint64_t file;
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc) rc = fsk_file(&w, path, err, errlen);
    if (!rc && !fsk_may_go(&w, VFS_DELETE)) rc = fsk_no(err, errlen, "to delete versions of this file");
    if (!rc && (no || w.x.marks & FS_VERSIONS)) {
        rc = no ? fsx_version_find(v, &w.x, no, &s, &k, &x, &file, err, errlen) : fsx_side(v, FST_VERSIONS, w.x.key, 0, &s, err, errlen);
        if (!rc) rc = fsx_versions_drop(v, s, k, no ? k + 1 : UINT32_MAX, w.tenant, err, errlen);
        if (!rc && s->gone) { w.x.marks &= ~(uint32_t)FS_VERSIONS; fsk_set(v, &w, &w.x); }
    }
    return fsk_end(v, &w, "fs.version.drop", path, 0, rc, err, errlen);
}

/* ================================================================ extended attributes */

static int fsk_attr_name(const char *name, char *err, size_t errlen) {
    const size_t n = name ? strlen(name) : 0;
    return n && n <= VFS_ATTR_NAME_MOST ? VU_OK : FST_ARG("the name of an attribute has 1 to %u bytes", VFS_ATTR_NAME_MOST);
}
static int fsk_attr_put(Vfs *v, const char *path, const char *name, const uint8_t *p, uint64_t n, const char *what, char *err, size_t errlen) {      /* p NULL: it goes */
    FSK_ARGS(path);
    uint32_t left = 0;
    if ((rc = fsk_attr_name(name, err, errlen))) return rc;
    if (n > VFS_ATTR_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "an attribute has at most %u bytes", VFS_ATTR_MOST);
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc && !(w.why.right & VFS_WRITE_META)) rc = fsk_no(err, errlen, "to change the attributes of this entry");
    if (!rc) rc = fsx_attr_put(v, fsk_id(&w.x), (w.x.marks & FS_ATTRS) != 0, name, p, n, &left, err, errlen);
    if (!rc) { FsNode x = w.x; x.marks = (x.marks & ~(uint32_t)FS_ATTRS) | (left ? FS_ATTRS : 0); if (x.marks != w.x.marks) fsk_set(v, &w, &x); }
    return fsk_end(v, &w, what, path, 0, rc, err, errlen);
}
int vfs_attr_set(Vfs *v, const char *path, const char *name, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    if (!p && n) { VU_ERR; return FST_ARG("invalid argument"); }
    return fsk_attr_put(v, path, name, p ? p : (const uint8_t *)"", n, "fs.attr.set", err, errlen);
}
int vfs_attr_remove(Vfs *v, const char *path, const char *name, char *err, size_t errlen) { return fsk_attr_put(v, path, name, NULL, 0, "fs.attr.remove", err, errlen); }
int vfs_attr_get(Vfs *v, const char *path, const char *name, uint8_t *out, uint64_t cap, uint64_t *n, char *err, size_t errlen) {
    FSK_ARGS(path && n && (out || !cap));
    FsSide *s = NULL;
    FsAttr a;
    *n = 0;
    if ((rc = fsk_attr_name(name, err, errlen))) return rc;
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc && !(w.why.right & VFS_READ_META)) rc = fsk_no(err, errlen, "to see the attributes of this entry");
    if (!rc && w.x.marks & FS_ATTRS) rc = fsx_side(v, FST_ATTRIBUTES, fsk_id(&w.x), 0, &s, err, errlen);
    if (!rc && (!s || !fsx_attr_find(s, name, &a))) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no attribute '%s'", name);
    if (!rc) { *n = a.n; if (a.n && a.n <= cap) memcpy(out, a.p, a.n); }
    return fsk_end(v, &w, "fs.attr.get", path, 0, rc, err, errlen);
}
int vfs_attr_list(Vfs *v, const char *path, int (*each)(void *who, const char *name, const uint8_t *p, uint64_t n), void *who, char *err, size_t errlen) {
    FSK_ARGS(path && each);
    rc = fsk_begin(v, &w, path, 0, err, errlen);
    if (!rc && !(w.why.right & VFS_READ_META)) rc = fsk_no(err, errlen, "to see the attributes of this entry");
    if (!rc && w.x.marks & FS_ATTRS) {
        FsSide *s;
        FsAttr a;
        uint64_t at = 0;
        char name[VFS_ATTR_NAME_MOST + 1];
        rc = fsx_side(v, FST_ATTRIBUTES, fsk_id(&w.x), 0, &s, err, errlen);
        while (!rc && fsx_attr_next(s, &at, &a)) { memcpy(name, a.name, a.len); name[a.len] = 0; if (each(who, name, a.p, a.n)) break; }
    }
    return fsk_end(v, &w, "fs.attr.list", path, 0, rc, err, errlen);
}

/* ================================================================ rights at an entry */

int vfs_time(Vfs *v, const char *path, int64_t mtime, char *err, size_t errlen) {
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, FSK_WRITE, err, errlen);
    if (!rc && !(w.why.right & VFS_WRITE_META)) rc = fsk_no(err, errlen, "to change the time of this entry");
    if (!rc) { FsNode x = w.x; x.mtime = mtime; fsk_set(v, &w, &x); }
    return fsk_end(v, &w, "fs.time", path, 0, rc, err, errlen);
}
int vfs_perm(Vfs *v, const char *path, int mode, uint64_t perm, char *err, size_t errlen) {
    FSK_ARGS(path && mode >= VFS_LINUX && mode <= VFS_MASK16);
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_ACL, err, errlen);
    if (!rc && !fsk_acl(&w)) rc = fsk_no(err, errlen, "to change the rights of this entry");
    if (!rc) {
        FsNode x = w.x;
        x.mode = (uint32_t)mode; x.perm = perm;
        if (mode == VFS_LINUX && !(perm & FSP_IFMT)) x.perm |= fsp_format((int)x.kind);
        if (!vfs_perm_ok(mode, x.perm, (int)x.kind)) rc = FST_ARG("these rights make no sense for this kind of entry"); else fsk_set(v, &w, &x);      /* here perm 0 means that nobody has any */
    }
    return fsk_end(v, &w, "fs.perm", path, 1, rc, err, errlen);
}
int vfs_owner(Vfs *v, const char *path, uint64_t owner, uint64_t group, char *err, size_t errlen) {
    FSK_ARGS(path && owner);
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_ACL, err, errlen);
    if (!rc && v->user != VFS_ADMIN && !(w.why.right & VFS_OWN)) rc = fsk_no(err, errlen, "to give this entry another owner");
    if (!rc) {
        const FsPrincipal *a = fsr_principal(v->people, owner), *b = group ? fsr_principal(v->people, group) : NULL;
        if (!a || a->kind != VFS_USER || (a->id != VFS_ADMIN && a->tenant != w.tenant) || (group && (!b || b->kind == VFS_USER || (b->id != VFS_EVERYBODY && b->tenant != w.tenant)))) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such user or group");
        else { FsNode x = w.x; x.owner = owner; x.group = group; fsk_set(v, &w, &x); }
    }
    return fsk_end(v, &w, "fs.owner", path, 1, rc, err, errlen);
}
int vfs_policy(Vfs *v, const char *path, uint64_t policy, int own_grants, char *err, size_t errlen) {
    FSK_ARGS(path);
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_ACL, err, errlen);
    if (!rc && !fsk_acl(&w)) rc = fsk_no(err, errlen, "to change the rights of this entry");
    if (!rc && w.top && own_grants) rc = FST_ARG("nothing lies above the top folder");
    if (!rc && policy && policy != w.x.policy) {
        const FsPolicy *p = fsr_policy(v->people, policy);
        if (!p || p->tenant != w.tenant) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no policy %llu", VU_U(policy));
        else if (v->user != VFS_ADMIN) rc = fsk_no(err, errlen, "only the administrator hangs a policy on several entries");
    }
    if (!rc && policy != w.x.policy && !(rc = fsr_uses(v, w.x.policy, -1, err, errlen))) rc = fsr_uses(v, policy, 1, err, errlen);
    if (!rc) { FsNode x = w.x; x.policy = policy; x.marks = (x.marks & ~(uint32_t)FS_OWN_GRANTS) | (own_grants ? FS_OWN_GRANTS : 0); fsk_set(v, &w, &x); }
    return fsk_end(v, &w, "fs.policy", path, 1, rc, err, errlen);
}
int vfs_rule_add(Vfs *v, const char *path, const VfsRule *r, uint64_t *id, char *err, size_t errlen) {
    FSK_ARGS(path && r && r->effect >= VFS_GRANT && r->effect <= VFS_DENY && r->mask && r->reach >= VFS_THIS && r->reach <= VFS_BOTH && r->from < r->to);
    uint64_t no = 0, policy = 0;
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_ACL, err, errlen);
    if (!rc && !fsk_acl(&w)) {                                        /* DELEGATE: only to give what one has */
        if (!(w.why.right & VFS_DELEGATE) || r->effect != VFS_GRANT) rc = fsk_no(err, errlen, "to make this rule here");
        else if (r->mask & ~w.why.right) rc = fsk_no(err, errlen, "to give rights that one does not have");
    }
    if (!rc) {
        const FsPrincipal *to = fsr_principal(v->people, r->principal);
        const FsPolicy *p = w.x.policy ? fsr_policy(v->people, w.x.policy) : NULL;
        if (!to) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no user or group %llu", VU_U(r->principal));
        else if (to->id != VFS_EVERYBODY && to->tenant != (p ? p->tenant : w.tenant)) rc = fsk_no(err, errlen, "to make rules for another tenant");
        else if (p && p->uses > 1 && v->user != VFS_ADMIN) rc = fsk_no(err, errlen, "only the administrator changes a policy that hangs on several entries");
        policy = w.x.policy;
        if (!rc && !p && !(rc = fsr_policy_new(v, path, w.tenant, 1, &policy, err, errlen))) { FsNode x = w.x; x.policy = policy; fsk_set(v, &w, &x); }
        if (!rc) rc = fsr_rule_new(v, policy, r, v->user, &no, err, errlen);
    }
    rc = fsk_end(v, &w, "fs.rule.add", path, 1, rc, err, errlen);
    if (!rc && id) *id = no;
    return rc;
}
int vfs_rule_remove(Vfs *v, const char *path, uint64_t id, char *err, size_t errlen) {
    FSK_ARGS(path && id);
    rc = fsk_begin(v, &w, path, FSK_WRITE | FSK_ACL, err, errlen);
    if (!rc) {
        const FsRule *r = NULL;
        const FsPolicy *p = w.x.policy ? fsr_policy(v->people, w.x.policy) : NULL;
        for (uint32_t k = 0; k < v->people->nrule && !r; k++) if (v->people->rule[k].id == id && p && v->people->rule[k].policy == p->id) r = &v->people->rule[k];
        if (!fsk_acl(&w) && !(w.why.right & VFS_DELEGATE && r && r->by == v->user)) rc = fsk_no(err, errlen, "to take this rule away");
        else if (!r) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no rule %llu at '%s'", VU_U(id), path);
        else if (p->uses > 1 && v->user != VFS_ADMIN) rc = fsk_no(err, errlen, "only the administrator changes a policy that hangs on several entries");
        else rc = fsr_drop(v, FST_RULES, r->row, err, errlen);
    }
    return fsk_end(v, &w, "fs.rule.remove", path, 1, rc, err, errlen);
}
int vfs_rules(Vfs *v, const char *path, int (*each)(void *who, const VfsRule *r), void *who, char *err, size_t errlen) {
    FSK_ARGS(path && each);
    rc = fsk_begin(v, &w, path, FSK_ACL, err, errlen);
    if (!rc && v->user != VFS_ADMIN && !(w.why.right & VFS_READ_ACL)) rc = fsk_no(err, errlen, "to see the rules at this entry");
    for (uint32_t k = 0; !rc && w.x.policy && k < v->people->nrule; k++) {
        const FsRule *r = &v->people->rule[k];
        if (r->policy != w.x.policy) continue;
        const VfsRule x = {.id = r->id, .principal = r->principal, .by = r->by, .from = r->from, .to = r->to, .effect = (int)r->effect, .reach = (int)r->reach, .mask = (uint16_t)r->mask};
        if (each(who, &x)) break;
    }
    return fsk_end(v, &w, "fs.rules", path, 0, rc, err, errlen);
}
int vfs_why(Vfs *v, const char *path, uint64_t user, VfsWhy *out, char *err, size_t errlen) {
    FSK_ARGS(path && out);
    memset(out, 0, sizeof *out); memset(&w, 0, sizeof w);
    rc = fst_begin(v, 0, err, errlen);
    const int me = !user || user == v->user;
    if (!rc && !me && v->user != VFS_ADMIN) rc = fsk_no(err, errlen, "to ask about others");
    if (!rc) rc = fsk_walk(v, &w, path, me ? FSK_ACL : FSK_ANY, me ? v->user : user, err, errlen);
    if (!rc && me && v->user != VFS_ADMIN && !(w.why.right & VFS_READ_ACL)) rc = fsk_no(err, errlen, "to see the rights at this entry");
    if (!rc) *out = w.why;
    return fsk_end(v, &w, "fs.why", path, 0, rc, err, errlen);
}

/* ================================================================ users, groups, roles */

int vfs_principal_add(Vfs *v, const VfsPrincipal *p, uint64_t *id, char *err, size_t errlen) {
    VU_ERR;
    const uint64_t n = p && p->name ? strlen(p->name) : 0;
    if (!v || !n || n > 255 || !wj_utf8((const uint8_t *)p->name, n) || p->kind < VFS_USER || p->kind > VFS_ROLE || (p->suspended && p->kind != VFS_USER) || p->tenant > VFS_ID_MOST) return FST_ARG("invalid argument");
    uint64_t no = 0;
    FsRead r;
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc && !(rc = fst_read_begin(v, FST_PRINCIPALS, 1u << FST_PR_NAME | 1u << FST_PR_TENANT, &r, err, errlen))) {
        while (r.s && (rc = fst_read_next(&r, err, errlen)) > 0) {
            for (uint64_t i = 0; i < r.got; i++) { uint64_t m; const uint8_t *q = fst_b(&r, FST_PR_NAME, i, &m); if (q && m == n && !memcmp(q, p->name, (size_t)n) && fst_u(&r, FST_PR_TENANT, i) == p->tenant) { rc = vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", p->name); break; } }
            if (rc < 0) break;
        }
        fst_read_drop(&r);
    }
    if (!rc && p->tenant && !fsr_tenant(v->people, p->tenant)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no tenant %llu", VU_U(p->tenant));
    if (!rc) rc = fst_id(v, &no, err, errlen);
    if (!rc) {
        FsRows w;
        fst_rows_new(&w, fst_tab[FST_PRINCIPALS].col, fst_ncols(FST_PRINCIPALS), 1);
        fst_set_u(&w, FST_PR_ID, 0, no); fst_set_u(&w, FST_PR_KIND, 0, (uint64_t)p->kind); fst_set_b(&w, FST_PR_NAME, 0, p->name, n); fst_set_u(&w, FST_PR_TENANT, 0, p->tenant);
        fst_set_u(&w, FST_PR_SUSPENDED, 0, p->suspended != 0); fst_set_u(&w, FST_PR_SIGNIN, 0, p->signin);
        rc = fsr_put(v, FST_PRINCIPALS, &w, err, errlen);
    }
    rc = fsk_end(v, NULL, "fs.principal.add", p->name, 1, rc, err, errlen);
    if (!rc && id) *id = no;
    return rc;
}
int vfs_principal_suspend(Vfs *v, uint64_t id, int suspended, char *err, size_t errlen) {
    VU_ERR;
    if (!v || id == VFS_ADMIN) return FST_ARG(v ? "the administrator cannot be suspended" : "no file system is open");
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) {
        const FsPrincipal *p = fsr_principal(v->people, id);
        if (!p || p->kind != VFS_USER) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no user %llu", VU_U(id));
        else if (p->suspended != (suspended != 0)) rc = fsr_set(v, FST_PRINCIPALS, FST_PR_SUSPENDED, p->row, suspended != 0, err, errlen);
    }
    return fsk_end(v, NULL, "fs.principal.suspend", NULL, 1, rc, err, errlen);
}
int vfs_member_add(Vfs *v, const VfsMember *m, char *err, size_t errlen) {
    VU_ERR;
    if (!v || !m || !m->member || !m->of || m->from >= m->to) return FST_ARG("invalid argument");
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) {
        FsRows w;
        fst_rows_new(&w, fst_tab[FST_MEMBERS].col, fst_ncols(FST_MEMBERS), 1);
        fst_set_u(&w, FST_ME_MEMBER, 0, m->member); fst_set_u(&w, FST_ME_OF, 0, m->of); fst_set_i(&w, FST_ME_FROM, 0, m->from); fst_set_i(&w, FST_ME_TO, 0, m->to);
        rc = fsr_put(v, FST_MEMBERS, &w, err, errlen);                /* whether it may be, a circle for one, is seen before the commit: fst_end */
    }
    return fsk_end(v, NULL, "fs.member.add", NULL, 1, rc, err, errlen);
}
int vfs_member_remove(Vfs *v, uint64_t member, uint64_t of, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) {
        const FsMember *m = NULL;
        for (uint32_t k = 0; k < v->people->nmember && !m; k++) if (v->people->member[k].member == member && v->people->member[k].of == of) m = &v->people->member[k];
        rc = m ? fsr_drop(v, FST_MEMBERS, m->row, err, errlen) : vu_fail(err, errlen, VU_E_NOTFOUND, "there is no such membership");
    }
    return fsk_end(v, NULL, "fs.member.remove", NULL, 1, rc, err, errlen);
}

int vfs_principals(Vfs *v, int (*each)(void *who, const VfsPrincipal *p), void *who, char *err, size_t errlen) {
    VU_ERR;
    FsRead r;
    if (!v || !each) return FST_ARG("invalid argument");
    int rc = fsk_admin(v, 0, err, errlen), end = 0;
    if (!rc && !(rc = fst_read_begin(v, FST_PRINCIPALS, (1u << fst_ncols(FST_PRINCIPALS)) - 1, &r, err, errlen))) {
        while (!end && r.s && (rc = fst_read_next(&r, err, errlen)) > 0) {
            rc = 0;
            for (uint64_t i = 0; i < r.got && !end; i++) {
                uint64_t n;
                const uint8_t *q = fst_b(&r, FST_PR_NAME, i, &n);
                char *name = (char *)fst_dup(q, q ? n : 0);
                const VfsPrincipal p = {.id = fst_u(&r, FST_PR_ID, i), .tenant = fst_u(&r, FST_PR_TENANT, i), .signin = fst_u(&r, FST_PR_SIGNIN, i), .kind = (int)fst_u(&r, FST_PR_KIND, i), .suspended = fst_u(&r, FST_PR_SUSPENDED, i) != 0, .name = name};
                end = each(who, &p) != 0;
                free(name);
            }
        }
        fst_read_drop(&r);
    }
    return fsk_end(v, NULL, "fs.principals", NULL, 0, rc, err, errlen);
}
int vfs_members(Vfs *v, int (*each)(void *who, const VfsMember *m), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!v || !each) return FST_ARG("invalid argument");
    int rc = fsk_admin(v, 0, err, errlen);
    for (uint32_t k = 0; !rc && k < v->people->nmember; k++) {
        const FsMember *m = &v->people->member[k];
        const VfsMember x = {.member = m->member, .of = m->of, .from = m->from, .to = m->to};
        if (each(who, &x)) break;
    }
    return fsk_end(v, NULL, "fs.members", NULL, 0, rc, err, errlen);
}

/* ================================================================ tenants */

int vfs_tenant_add(Vfs *v, const VfsTenant *t, uint64_t *id, char *err, size_t errlen) {
    FSK_ARGS(t && t->name && fsn_name_ok(t->name, strlen(t->name)) && wj_utf8((const uint8_t *)t->name, strlen(t->name)) && strlen(t->name) <= 255);
    uint64_t no = 0;
    char path[260];
    snprintf(path, sizeof path, "/%s", t->name);
    memset(&w, 0, sizeof w);
    rc = fsk_admin(v, 1, err, errlen);
    if (!rc) rc = fsk_walk(v, &w, path, FSK_NEW | FSK_ACL, v->user, err, errlen);
    if (!rc && w.found) rc = vu_fail(err, errlen, VU_E_EXISTS, "'%s' is there already", path);
    if (!rc) rc = fst_id(v, &no, err, errlen);
    if (!rc) {
        FsNode x = {.kind = VFS_FOLDER};
        FsBranch *b;
        uint64_t home = v->st.s[FSS_NEXT];                            /* the id that fsk_hang gives */
        const FsNode folder = w.x;
        if (!(rc = fst_branch_new(v, 0, no, &home, 1, &b, err, errlen))) {
            home = v->st.s[FSS_NEXT]; b->path[0] = home;
            x.link = b->id; x.mode = folder.mode;
            if (!(rc = fsk_kind_of(&x, err, errlen))) { x.owner = VFS_ADMIN; x.group = 0; x.mtime = fst_now_ns(); rc = fsk_hang(v, &w, &x, err, errlen); }
        }
        if (!rc) {
            FsTenant *n = (FsTenant *)box_xcalloc(sizeof *n);
            n->id = no; n->dirty = n->fresh = 1; n->home = home; n->name = (char *)fst_dup(t->name, strlen(t->name)); n->bytes_most = t->bytes_most; n->entries_most = t->entries_most;
            fst_cache_put(&v->tenant, n);
            v->st.s[FSS_RIGHTS]++;
        }
    }
    rc = fsk_end(v, &w, "fs.tenant.add", path, 1, rc, err, errlen);
    if (!rc && id) *id = no;
    return rc;
}
static int fsk_tenant_there(Vfs *v, uint64_t id, FsTenant **t, char *err, size_t errlen) {
    if (!fsr_tenant(v->people, id)) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no tenant %llu", VU_U(id));
    return fsx_tenant(v, id, t, err, errlen);
}
int vfs_tenant_limits(Vfs *v, uint64_t id, uint64_t bytes_most, uint64_t entries_most, char *err, size_t errlen) {
    VU_ERR;
    FsTenant *t;
    if (!v) return FST_ARG("no file system is open");
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc && !(rc = fsk_tenant_there(v, id, &t, err, errlen))) { t->bytes_most = bytes_most; t->entries_most = entries_most; t->dirty = 1; }
    return fsk_end(v, NULL, "fs.tenant.limits", NULL, 1, rc, err, errlen);
}
int vfs_tenant_suspend(Vfs *v, uint64_t id, int suspended, char *err, size_t errlen) {
    VU_ERR;
    FsTenant *t;
    if (!v) return FST_ARG("no file system is open");
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc && !(rc = fsk_tenant_there(v, id, &t, err, errlen)) && t->suspended != (suspended != 0)) { t->suspended = suspended != 0; t->dirty = 1; v->st.s[FSS_RIGHTS]++; }
    return fsk_end(v, NULL, "fs.tenant.suspend", NULL, 1, rc, err, errlen);
}
int vfs_tenant_remove(Vfs *v, uint64_t id, char *err, size_t errlen) {
    FSK_ARGS(id);
    FsTenant *t;
    char path[VFS_NAME_MOST + 2] = "/";
    memset(&w, 0, sizeof w);
    rc = fsk_admin(v, 1, err, errlen);
    if (!rc) rc = fsk_tenant_there(v, id, &t, err, errlen);
    for (uint32_t k = 0; !rc && k < v->people->nprincipal; k++) if (v->people->principal[k].tenant == id) rc = FST_ARG("tenant '%s' still has users or groups", t->name);
    if (!rc) { snprintf(path + 1, sizeof path - 1, "%s", t->name); rc = fsk_walk(v, &w, path, FSK_ACL, v->user, err, errlen); }
    if (!rc && (w.x.key != t->home || w.tenant != id)) rc = FST_BAD("file system: '%s' is not the folder of its tenant", path);
    for (uint32_t k = 0; !rc && k < v->people->npolicy; k++) if (v->people->policy[k].tenant == id && v->people->policy[k].id != w.x.policy) rc = FST_ARG("tenant '%s' still has policies", t->name);
    if (!rc) rc = fsk_out(v, &w, err, errlen);                        /* only when it is empty */
    if (!rc) rc = fsb_join(v, w.p.via, w.p.nvia, err, errlen);
    if (!rc) { t->gone = 1; v->st.s[FSS_RIGHTS]++; }
    return fsk_end(v, &w, "fs.tenant.remove", path, 1, rc, err, errlen);
}
int vfs_tenants(Vfs *v, int (*each)(void *who, const VfsTenant *t), void *who, char *err, size_t errlen) {
    VU_ERR;
    if (!v || !each) return FST_ARG("invalid argument");
    int rc = fsk_admin(v, 0, err, errlen);
    for (uint32_t k = 0; !rc && k < v->people->ntenant; k++) {
        FsTenant *t;
        if ((rc = fsx_tenant(v, v->people->tenant[k].id, &t, err, errlen))) break;
        const VfsTenant x = {t->id, t->name, t->suspended, t->bytes_most, t->entries_most, t->bytes, t->entries};
        if (each(who, &x)) break;
    }
    return fsk_end(v, NULL, "fs.tenants", NULL, 0, rc, err, errlen);
}
int vfs_data_files(Vfs *v, uint64_t file_most, char *err, size_t errlen) {
    VU_ERR;
    if (!v || (file_most && file_most < VFS_BLOB_MOST)) return FST_ARG(v ? "a data file has at least the size of one blob, %u bytes" : "no file system is open", VFS_BLOB_MOST);
    const int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) v->st.s[FSS_FILE_MOST] = file_most;
    return fsk_end(v, NULL, "fs.data_files", NULL, 0, rc, err, errlen);
}

/* ================================================================ the whole file */

typedef struct { uint64_t *p, n, cap; } FsIds;
static void fsk_ids_add(FsIds *l, uint64_t id) {
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 1024; uint64_t *q = (uint64_t *)box_xmalloc((size_t)l->cap * 8); if (l->n) memcpy(q, l->p, (size_t)l->n * 8); free(l->p); l->p = q; }
    l->p[l->n++] = id;
}
static void fsk_ids_sort(FsIds *l) { if (l->p) qsort(l->p, (size_t)l->n, 8, fsn_cmp_id); }
static void fsk_ids_once(FsIds *l) { uint64_t n = 0; fsk_ids_sort(l); for (uint64_t k = 0; k < l->n; k++) if (!n || l->p[n - 1] != l->p[k]) l->p[n++] = l->p[k]; l->n = n; }
static int fsk_ids_has(const FsIds *l, uint64_t id) { return l->n && bsearch(&id, l->p, (size_t)l->n, 8, fsn_cmp_id) != NULL; }

typedef struct { uint64_t id, tenant; uint32_t form, npath, deep; uint64_t *path; FsNode low, high; } FsTodo;      /* a branch still to be looked at. low, high: only their names, of their own; NULL: open */
typedef struct { FsTodo *p; uint32_t n, cap; } FsTodos;
static void fsk_todo(FsTodos *l, uint64_t id, uint64_t tenant, uint32_t form, uint32_t deep, const uint64_t *path, uint32_t npath, const FsNode *low, const FsNode *high) {
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; FsTodo *q = (FsTodo *)box_xmalloc((size_t)l->cap * sizeof *q); if (l->n) memcpy(q, l->p, (size_t)l->n * sizeof *q); free(l->p); l->p = q; }
    FsTodo *t = &l->p[l->n++];
    memset(t, 0, sizeof *t);
    t->id = id; t->tenant = tenant; t->form = form; t->deep = deep; t->npath = npath; t->path = (uint64_t *)fst_dup(path, (uint64_t)npath * 8);
    if (low && low->name) { t->low.name = (char *)fst_dup(low->name, low->name_len); t->low.name_len = low->name_len; }
    if (high && high->name) { t->high.name = (char *)fst_dup(high->name, high->name_len); t->high.name_len = high->name_len; }
}
static void fsk_todo_free(FsTodo *t) { free(t->path); fsn_free(&t->low); fsn_free(&t->high); }

typedef struct {
    FsIds id, row, blob, policy, shared; uint64_t nattrs, nversions, homes, older; int bytes; VfsReport *o;      /* shared: once for each name */
    uint64_t *has, nhas;                                              /* bytes and entries of each tenant, in the order of people->tenant */
    int (*file)(void *who, const FsNode *x, uint64_t tenant); void *who;      /* or NULL: every file once */
} FsAll;
static void fsk_all_free(FsAll *a) { free(a->id.p); free(a->row.p); free(a->blob.p); free(a->policy.p); free(a->shared.p); free(a->has); memset(a, 0, sizeof *a); }
static void fsk_has(const Vfs *v, FsAll *a, uint64_t tenant, uint64_t bytes, uint64_t entries) {
    const FsHouse *t = tenant ? fsr_tenant(v->people, tenant) : NULL;
    if (!a->has) { a->nhas = v->people->ntenant; a->has = (uint64_t *)box_xcalloc((size_t)a->nhas * 16 + 16); }
    if (t) { a->has[2 * (t - v->people->tenant)] += bytes; a->has[2 * (t - v->people->tenant) + 1] += entries; }
}
static int fsk_check_rows(Vfs *v, FsAll *a, const FsRow *r, char *err, size_t errlen) {
    fsk_ids_add(&a->row, r->id);
    a->o->rows++;
    for (uint32_t k = 0; k < r->n; k++) {
        if (r->p[k].kind == FS_BYTES) fsk_ids_add(&a->blob, r->p[k].where);
        if (r->p[k].kind != FS_ROW) continue;
        FsRow *c;
        int rc = fsc_down(v, r, &r->p[k], &c, err, errlen);
        if (rc || (rc = fsk_check_rows(v, a, c, err, errlen))) return rc;
    }
    if (a->blob.n > 1u << 20) fsk_ids_once(&a->blob);
    return VU_OK;
}
/* an entry with all that hangs on it. x is whole (fsx_whole); its texts are not looked at */
static int fsk_check_whole(Vfs *v, FsAll *a, const FsNode *x, uint64_t tenant, char *err, size_t errlen) {
    int rc = VU_OK;
    if (x->key) fsk_ids_add(&a->id, x->key);
    if (x->policy) fsk_ids_add(&a->policy, x->policy);
    const FsPrincipal *o = fsr_principal(v->people, x->owner), *g = x->group ? fsr_principal(v->people, x->group) : NULL;
    if (!o || o->kind != VFS_USER || (x->group && (!g || g->kind == VFS_USER)) || (x->policy && !fsr_policy(v->people, x->policy))) return FST_BAD("file system: owner, group or policy of entry %llu is not there", VU_U(x->key));
    if (x->marks & FS_ATTRS) { FsSide *s; a->nattrs++; if ((rc = fsx_side(v, FST_ATTRIBUTES, fsk_id(x), 0, &s, err, errlen))) return rc; }
    if (x->marks & FS_VERSIONS) {
        FsSide *s;
        a->nversions++;
        if ((rc = fsx_side(v, FST_VERSIONS, x->key, 0, &s, err, errlen))) return rc;
        for (uint32_t k = 0; k < fsx_versions_n(s) && !rc; k++) {
            VfsVersion q;
            FsRow *top;
            const uint64_t file = fsx_version_get(s, k, &q);
            a->o->versions++; a->older += q.size;
            fsk_has(v, a, tenant, q.size, 0);
            if (!(rc = fsc_top(v, file, q.size, &top, err, errlen))) rc = top->tenant == tenant ? fsk_check_rows(v, a, top, err, errlen) : FST_BAD("file system: a version of %llu belongs to another tenant", VU_U(x->key));
        }
        if (rc) return rc;
    }
    if (x->kind == VFS_FOLDER) a->o->folders++;
    else if (x->kind == VFS_LINK) a->o->links++;
    else {
        FsRow *top;
        a->o->files++; a->o->bytes += x->size;
        fsk_has(v, a, tenant, x->size, 0);
        if (a->file && (rc = a->file(a->who, x, tenant))) return rc;
        if (!x->link) return VU_OK;
        if ((rc = fsc_top(v, x->link, x->size, &top, err, errlen))) return rc;
        return top->tenant == tenant ? fsk_check_rows(v, a, top, err, errlen) : FST_BAD("file system: the bytes of %llu belong to another tenant", VU_U(x->key));
    }
    return VU_OK;
}
static int fsk_check_node(Vfs *v, FsAll *a, const FsNode *x, uint64_t tenant, char *err, size_t errlen) {
    fsk_has(v, a, tenant, 0, 1);
    if (!(x->marks & FS_SHARED)) return fsk_check_whole(v, a, x, tenant, err, errlen);
    fsk_ids_add(&a->id, x->key); fsk_ids_add(&a->shared, x->link);
    return VU_OK;
}
static int fsk_check_shared(Vfs *v, FsAll *a, char *err, size_t errlen) {      /* files with several names: each once, and as many names as the row says */
    int rc = VU_OK;
    fsk_ids_sort(&a->shared);
    for (uint64_t k = 0, n; k < a->shared.n && !rc; k += n) {
        FsShared *s;
        for (n = 1; k + n < a->shared.n && a->shared.p[k + n] == a->shared.p[k]; n++) ;
        if (fst_full(v)) fst_forget(v);
        if ((rc = fsx_shared(v, a->shared.p[k], &s, err, errlen))) break;
        a->o->names += n - 1;
        rc = s->names == n ? fsk_check_whole(v, a, &s->x, s->tenant, err, errlen) : FST_BAD("file system: file %llu has %llu names and says %llu", VU_U(s->id), VU_U(n), VU_U(s->names));
    }
    return rc;
}
static int fsk_check_tree(Vfs *v, FsAll *a, char *err, size_t errlen) {
    FsTodos l = {0};
    FsNode root;
    fsk_root(v, &root);
    int rc = fsk_check_node(v, a, &root, 0, err, errlen);
    fsk_todo(&l, FST_ROOT, 0, 0, 0, NULL, 0, NULL, NULL);
    while (l.n && !rc) {
        FsTodo t = l.p[--l.n];
        FsBranch *b = NULL;
        if (fst_full(v)) fst_forget(v);                               /* nothing of it is used from here on */
        if (t.deep > FSB_DEEP) rc = FST_BAD("file system: the ranges of a folder lie in a circle");
        if (!rc) rc = fsw_branch(v, t.id, t.form, t.path, t.npath, t.low.name ? &t.low : NULL, t.high.name ? &t.high : NULL, &b, err, errlen);
        if (!rc && b->tenant != t.tenant) rc = FST_BAD("file system: branch %llu belongs to another tenant", VU_U(b->id));
        if (!rc) {
            fsk_ids_add(&a->id, b->id);                               /* one that comes twice is found below: every branch, folder and file has one place */
            a->o->branches++;
            if (a->id.n > v->st.s[FSS_NEXT]) rc = FST_BAD("file system: there are more entries than ids: some are named twice");      /* also ends a circle */
        }
        uint64_t *path = (uint64_t *)box_xmalloc(((size_t)t.npath + VFS_NODES_MOST + 1) * 8);
        for (uint32_t k = 0; !rc && k < b->n; k++) {
            const FsNode *x = &b->node[k];
            if (x->kind == VFS_BRANCH) { fsk_todo(&l, x->link, t.tenant, 1, t.deep + 1, t.path, t.npath, k ? x : &t.low, k + 1 < b->n ? x + 1 : &t.high); continue; }
            const uint64_t home = !t.tenant && !t.npath && x->parent < 0 && x->kind == VFS_FOLDER ? fsr_home(v->people, x->key) : 0;
            a->homes += home != 0;
            rc = fsk_check_node(v, a, x, t.tenant, err, errlen);
            if (!rc && home && !x->link) rc = FST_BAD("file system: the folder of tenant %llu has no branch of its own", VU_U(home));
            if (!rc && x->kind == VFS_FOLDER && x->link) { const uint32_t n = fsb_path(b, k, path); fsk_todo(&l, x->link, home ? home : t.tenant, 0, 0, path, n, NULL, NULL); }
        }
        free(path);
        fsk_todo_free(&t);
    }
    while (l.n) fsk_todo_free(&l.p[--l.n]);
    free(l.p);
    if (!rc) rc = fsk_check_shared(v, a, err, errlen);
    if (!rc && a->homes != v->people->ntenant) rc = FST_BAD("file system: the folder of a tenant is not there");
    for (uint32_t k = 0; !rc && k < v->people->ntenant; k++) {
        FsTenant *x;
        fsk_has(v, a, 0, 0, 0);
        if (!(rc = fsx_tenant(v, v->people->tenant[k].id, &x, err, errlen)) && (x->bytes != a->has[2 * (size_t)k] || x->entries != a->has[2 * (size_t)k + 1])) rc = FST_BAD("file system: tenant '%s' has %llu bytes in %llu entries and says %llu in %llu", x->name, VU_U(a->has[2 * (size_t)k]), VU_U(a->has[2 * (size_t)k + 1]), VU_U(x->bytes), VU_U(x->entries));
    }
    return rc;
}
static int fsk_count(Vfs *v, int table, uint64_t want, char *err, size_t errlen) {      /* rows that nothing names are a fault too */
    W5Many *s = NULL;
    const int rc = fst_set(v, table, &s, err, errlen);
    const uint64_t n = !rc && s ? w5set_rows(s) : 0;
    return rc ? rc : n == want ? VU_OK : FST_BAD("file system: table '%s' has %llu rows, and %llu are named", fst_tab[table].name, VU_U(n), VU_U(want));
}
static int fsk_check_blobs(Vfs *v, FsAll *a, char *err, size_t errlen) {      /* sizes, unused ones, and all bytes when asked for */
    FsRead r;
    uint64_t last = 0;
    int rc = fst_read_begin(v, FST_BLOBS, 1u << FST_BL_ID | 1u << FST_BL_PACKED, &r, err, errlen);
    FsIds all = {0};
    while (!rc && r.s && (rc = fst_read_next(&r, err, errlen)) > 0) { rc = 0; for (uint64_t i = 0; i < r.got; i++) { fsk_ids_add(&all, fst_u(&r, FST_BL_ID, i)); a->o->packed += fst_u(&r, FST_BL_PACKED, i); } }
    if (!rc) fst_read_drop(&r);
    fsk_ids_sort(&all);
    for (uint64_t k = 0; k < all.n && !rc; k++) {
        FsBlob *b;
        const uint8_t *p;
        if (all.p[k] == last) { rc = FST_BAD("file system: blob %llu is there twice", VU_U(last)); break; }
        last = all.p[k];
        a->o->blobs++;
        a->o->blobs_unused += !fsk_ids_has(&a->blob, last);
        if (v->blob.n > FST_KEEP) fst_forget(v);
        rc = fsc_blob(v, last, &b, err, errlen);
        for (uint32_t q = 0; a->bytes && !rc && q < b->n; q++) rc = fsc_frame(v, b, q, b->n - q, &p, err, errlen);
    }
    free(all.p);
    return rc;
}
int vfs_check(Vfs *v, int bytes, VfsReport *out, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    VfsReport none;
    FsAll a;
    memset(&none, 0, sizeof none); memset(&a, 0, sizeof a);
    a.bytes = bytes; a.o = out ? out : &none;
    *a.o = none;
    int rc = fsk_admin(v, 0, err, errlen);
    if (!rc) { fst_forget(v); rc = fsk_check_tree(v, &a, err, errlen); }      /* from the file, not from memory */
    for (uint64_t k = 0; k < a.row.n && !rc; k++) fsk_ids_add(&a.id, a.row.p[k]);
    fsk_ids_sort(&a.id);
    for (uint64_t k = 1; k < a.id.n && !rc; k++) if (a.id.p[k] == a.id.p[k - 1]) rc = FST_BAD("file system: id %llu is there twice", VU_U(a.id.p[k]));
    if (!rc) rc = fsk_count(v, FST_TREE, a.o->branches, err, errlen);
    if (!rc) rc = fsk_count(v, FST_CONTENTS, a.o->rows, err, errlen);
    if (!rc) rc = fsk_count(v, FST_SHARED, a.shared.n - a.o->names, err, errlen);
    if (!rc) rc = fsk_count(v, FST_ATTRIBUTES, a.nattrs, err, errlen);
    if (!rc) rc = fsk_count(v, FST_VERSIONS, a.nversions, err, errlen);
    a.o->data_files = v->st.s[FSS_FILE];
    fsk_ids_sort(&a.policy);
    for (uint32_t k = 0; !rc && k < v->people->npolicy; k++) {
        const FsPolicy *p = &v->people->policy[k];
        uint64_t lo = 0, hi = a.policy.n, n = 0;
        while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (a.policy.p[m] < p->id) lo = m + 1; else hi = m; }
        while (lo + n < a.policy.n && a.policy.p[lo + n] == p->id) n++;
        if (n != p->uses) rc = FST_BAD("file system: policy %llu hangs on %llu entries and says %llu", VU_U(p->id), VU_U(n), VU_U(p->uses));
    }
    fsk_ids_once(&a.blob);
    if (!rc) rc = fsk_check_blobs(v, &a, err, errlen);
    fsk_all_free(&a);
    return fsk_end(v, NULL, "fs.check", NULL, 0, rc, err, errlen);
}

/* after a copy: is every blob that the new main file lists in the file where it says? Only names are compared, no bytes */
static int fsk_parts(Vdb *d, FsIds *out, char *err, size_t errlen) {
    const char *table = fst_tab[FST_DATA].name; const size_t n = strlen(table); WJBuf o = {0}; WJDoc j; wj_init(&j);
    int rc = vdb_use(d, FST_DB, err, errlen); if (!rc && (rc = vdb_parts(d, table, &o, err, errlen)) > 0) rc = VU_E_OTHER;
    const int64_t x = rc ? -1 : wj_parse(&j, o.p, o.n); if (!rc && (x < 0 || j.node[x].t != WJ_ARR)) rc = vu_fail(err, errlen, VU_E_OTHER, "the list of the blobs cannot be read");
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; !rc && k < j.node[x].n; k++, at = wj_next(&j, at)) { char *s = vj_dup(&j, ov_get(&j, (int64_t)at, "name")); if (s && !strncmp(s, table, n) && s[n] == '#') fsk_ids_add(out, strtoull(s + n + 1, NULL, 10)); free(s); }
    wj_free(&j); free(o.p); fsk_ids_sort(out); return rc;
}
static int vfs_along_whole(const char *path, char *err, size_t errlen) {
    Vfs *v = NULL; VfsOpt o; char e[300]; FsRead r; FsIds id = {0}, file = {0}; memset(&o, 0, sizeof o); o.read_only = 1;
    int rc = vfs_open(path, &o, &v, err, errlen); if (rc) return rc;
    if (!(rc = fsk_admin(v, 0, err, errlen))) rc = fst_read_begin(v, FST_BLOBS, 1u << FST_BL_ID | 1u << FST_BL_FILE, &r, err, errlen);
    if (!rc) {
        while (r.s && (rc = fst_read_next(&r, err, errlen)) > 0) { rc = 0; for (uint64_t i = 0; i < r.got; i++) { fsk_ids_add(&id, fst_u(&r, FST_BL_ID, i)); fsk_ids_add(&file, fst_u(&r, FST_BL_FILE, i)); } }
        if (!rc) fst_read_drop(&r);
    }
    for (uint64_t no = 0; !rc && no <= v->st.s[FSS_FILE]; no++) {
        FsData *f = NULL; FsIds have = {0}; int some = 0;
        for (uint64_t k = 0; k < file.n && !some; k++) some = file.p[k] == no;
        if (!some) continue;
        if (!no || !(rc = fsd_open(v, no, &f, err, errlen))) rc = fsk_parts(no ? f->d : v->d, &have, err, errlen);
        for (uint64_t k = 0; k < id.n && !rc; k++) if (file.p[k] == no && !fsk_ids_has(&have, id.p[k])) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: bytes that it names (blob %llu) are not beside it: they are missing in the original too, or it was cleaned twice while it was copied. Try again", path, VU_U(id.p[k]));
        free(have.p);
    }
    free(id.p); free(file.p); rc = fsk_end(v, NULL, "fs.check", NULL, 0, rc, err, errlen); (void)vfs_close(v, e, sizeof e); return rc;
}

/* files, folders, their bytes, those of older versions, and those of blobs that nothing names any more. As the administrator */
static int vfs_sums(Vfs *v, uint64_t out[5], char *err, size_t errlen) {
    VfsReport r; FsAll a; FsRead t; memset(&r, 0, sizeof r); memset(&a, 0, sizeof a); a.o = &r; uint64_t left = 0;
    int rc = fsk_admin(v, 0, err, errlen); if (!rc) rc = fsk_check_tree(v, &a, err, errlen);
    fsk_ids_once(&a.blob);
    if (!rc && !(rc = fst_read_begin(v, FST_BLOBS, 1u << FST_BL_ID | 1u << FST_BL_RAW, &t, err, errlen))) {
        while (t.s && (rc = fst_read_next(&t, err, errlen)) > 0) { rc = 0; for (uint64_t i = 0; i < t.got; i++) if (!fsk_ids_has(&a.blob, fst_u(&t, FST_BL_ID, i))) left += fst_u(&t, FST_BL_RAW, i); }
        if (!rc) fst_read_drop(&t);
    }
    out[0] = r.files; out[1] = r.folders ? r.folders - 1 : 0; out[2] = r.bytes; out[3] = a.older; out[4] = left; fsk_all_free(&a);
    return fsk_end(v, NULL, "fs.check", NULL, 0, rc, err, errlen);
}

/* the tables of blobs in d that neither `alive` nor `later` names go. next: numbers from here on belong to somebody who came later */
static int fsk_drop_data(Vdb *d, const FsIds *alive, const FsIds *later, uint64_t next, char *err, size_t errlen) {
    const char *table = fst_tab[FST_DATA].name;
    const size_t n = strlen(table);
    WJBuf o = {0};
    int rc = vdb_use(d, FST_DB, err, errlen);
    if (!rc && (rc = vdb_parts(d, table, &o, err, errlen)) > 0) rc = VU_E_OTHER;
    if (rc) { free(o.p); return rc; }
    WJDoc j;
    wj_init(&j);
    const int64_t x = wj_parse(&j, o.p, o.n);
    if (x < 0 || j.node[x].t != WJ_ARR) rc = vu_fail(err, errlen, VU_E_OTHER, "the list of the blobs cannot be read");
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; !rc && k < j.node[x].n; k++, at = wj_next(&j, at)) {
        const int64_t q = ov_get(&j, (int64_t)at, "name");
        char name[64];
        if (q < 0 || j.node[q].t != WJ_STR || j.node[q].v.s.b >= sizeof name || j.node[q].v.s.b < n + 2) continue;
        memcpy(name, j.text + j.node[q].v.s.a, (size_t)j.node[q].v.s.b);
        name[j.node[q].v.s.b] = 0;
        if (memcmp(name, table, n) || name[n] != '#') continue;
        uint64_t id = 0;
        int ok = 1;
        for (const char *p = name + n + 1; *p && ok; p++) { ok = *p >= '0' && *p <= '9' && id < VFS_ID_MOST / 10; if (ok) id = 10 * id + (uint64_t)(*p - '0'); }
        if (!ok || !id || id >= next || fsk_ids_has(alive, id) || (later && fsk_ids_has(later, id))) continue;
        rc = vdb_drop(d, name, err, errlen);
        if (rc == VU_E_NOTFOUND) { rc = VU_OK; err[0] = 0; }          /* somebody else was faster */
    }
    wj_free(&j);
    free(o.p);
    return rc;
}
/* the same for the data files. named: those with a blob that somebody may still read. A full one with none goes as a whole */
static int fsk_clean_files(Vfs *v, const FsIds *alive, const FsIds *dead, const FsIds *named, uint64_t next, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint64_t no = 1; no <= v->st.s[FSS_FILE] && !rc; no++) {
        char *path = fsd_path(v, no, "");
        const int there = vu_exists(path);
        FsData *f;
        if (there == 1 && (rc = fsd_open(v, no, &f, err, errlen)) == VU_OK) {      /* opened first: so it is one of this set */
            if (fsk_ids_has(named, no) || no == v->st.s[FSS_FILE]) rc = fsk_drop_data(f->d, alive, dead, next, err, errlen);
            else if (!(rc = fsd_shut(v, f, err, errlen)) && (rc = vu_remove(path, 1, err, errlen)) == VU_E_BUSY) { rc = VU_OK; err[0] = 0; }      /* the next time */
        } else if (!there && fsk_ids_has(named, no)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s is missing. It has bytes of files of %s", path, v->file);
        free(path);
    }
    return rc;
}
/* First the rows of the blobs, as one change; then their bytes, table by table, because tables cannot be dropped inside a transaction. After a crash in between the bytes go the next time.
 * This file keeps what a reader of an older state sees; a data file does not, so there the bytes of what went now go the next time */
int vfs_clean(Vfs *v, VfsReport *out, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    VfsReport rep;
    FsAll a;
    FsIds alive = {0}, rows = {0}, dead = {0}, named = {0};
    FsRead r;
    memset(&rep, 0, sizeof rep); memset(&a, 0, sizeof a);
    a.o = &rep;
    uint64_t next = 0;
    int rc = fsk_admin(v, 1, err, errlen);
    if (!rc) { fst_forget(v); rc = fsk_check_tree(v, &a, err, errlen); }      /* a damaged tree would make blobs look unused: then nothing goes */
    if (!rc) rc = fsk_count(v, FST_CONTENTS, rep.rows, err, errlen);
    if (!rc) {
        fsk_ids_once(&a.blob);
        next = v->st.s[FSS_BLOB];
        rc = fst_read_begin(v, FST_BLOBS, 1u << FST_BL_ID | 1u << FST_BL_PACKED | 1u << FST_BL_FILE, &r, err, errlen);
        while (!rc && r.s && (rc = fst_read_next(&r, err, errlen)) > 0) {
            rc = 0;
            for (uint64_t i = 0; i < r.got; i++) {
                const uint64_t id = fst_u(&r, FST_BL_ID, i);
                const uint64_t file = fst_u(&r, FST_BL_FILE, i);
                rep.blobs++;
                if (file) fsk_ids_add(&named, file);
                if (named.n > 1u << 20) fsk_ids_once(&named);
                if (fsk_ids_has(&a.blob, id)) { fsk_ids_add(&alive, id); rep.packed += fst_u(&r, FST_BL_PACKED, i); }
                else { fsk_ids_add(&rows, r.at + i); fsk_ids_add(&dead, id); rep.blobs_unused++; }
            }
        }
        fst_read_drop(&r);
        if (!rc && rows.n) rc = fst_change(v, FST_BLOBS, W5OP_APPEND, rows.p, rows.n, NULL, err, errlen);
        fst_forget(v);
    }
    rc = fsk_end(v, NULL, "fs.clean", NULL, 0, rc, err, errlen);
    fsk_ids_sort(&alive); fsk_ids_sort(&dead); fsk_ids_once(&named);
    if (!rc) {
        pthread_mutex_lock(&v->mu);
        rc = fsk_drop_data(v->d, &alive, NULL, next, err, errlen);
        if (!rc) rc = fsk_clean_files(v, &alive, &dead, &named, next, err, errlen);
        rep.data_files = v->st.s[FSS_FILE];
        pthread_mutex_unlock(&v->mu);
    }
    if (out) *out = rep;
    fsk_all_free(&a);
    free(alive.p); free(rows.p); free(dead.p); free(named.p);
    return rc;
}
#endif
