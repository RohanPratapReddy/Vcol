/* versioning.c: the family of versions of a dataset, see versioning.h: init, open, names, reading, commit, branches, labels, status, history. Part of vcol.c, behind lookups/parser.c and diff.c;
 * compiled by itself it is empty.
 *
 * ORDER OF EVERY CHANGE: the lock of the branch | the new files, complete and flushed, under names nobody knows | the lock of the lookup file: number, final name, ONE record | the working file.
 *   A crash before the record leaves files that no row names (status and clean list them), a crash after it leaves an older working file: it looks like changes that are not committed. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvr_versioning_part_of_vcol_c;
#else

#define VVR_SEP '\x1d'                                                /* "<lookup file>\x1d<number>\x1f<database>\x1f<table>": a table of a version (vvr_address) */

struct Vvr { Vvl *p; char *lku, *dir, *sub, *stem; int kind, broken; char *aside; };       /* dir: "" or "a/b/"; stem: "sales"; sub: "sales.versions" */

static int vvs_save_facts(const char *path, PlkFile *f, char *err, size_t errlen);      /* setver.c */
static int vvs_store(Vvr *v, const char *ptn, const char *to, char *err, size_t errlen);
static int vvr_about_put(const Vvr *v, uint64_t number, const VvlId *id, const VvdVer *ver, const PlkFile *f, char *err, size_t errlen);
static int vvs_changes(Vvr *v, uint64_t file, VvdState *to, char *err, size_t errlen);
static int vvs_out(Vvr *v, uint64_t version, const char *folder, int mode, char *err, size_t errlen);
static int vvs_state(const char *ptn, VvdState *s, char *err, size_t errlen);
/* filever.c: any other file. Its versions stand in "<path>.kept/list.ver.lku" */
#define VVF_END ".kept"
#define VVF_LIST "/list" VVL_EXT
static int vvf_no(char *err, size_t errlen);
static int vvf_init(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen);
static int vvf_commit(Vvr *v, const VvrCommit *o, uint64_t *version, char *err, size_t errlen);
static int vvf_out(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen);
static int vvf_back(Vvr *v, uint64_t version, int lose, char *err, size_t errlen);
static int vvf_status(Vvr *v, WJBuf *out, int *changed, char *err, size_t errlen);
static int vvf_compare(Vvr *v, uint64_t a, uint64_t b, WJBuf *out, char *err, size_t errlen);
static void vvf_say(const PlkFile *f, WJBuf *out);
static int vvf_clean(Vvr *v, const VvrClean *o, VvrResult *r, char *err, size_t errlen);
static int vvf_verify(Vvr *v, uint64_t version, WJBuf *out, uint64_t *bad, char *err, size_t errlen);
static int vvf_rebuild(const char *lku, WJBuf *out, char *err, size_t errlen);
static char *vvf_work_path(const Vvr *v);
static int vvf_lost(const Vvr *v, char *err, size_t errlen);
#define VVF_NOT(v) do { if ((v)->kind == VVR_FILE) return vvf_no(err, errlen); } while (0)
static int vvm_waits(Vvr *v, uint32_t branch);                        /* merge.c: 1: a merge of this branch waits for decisions */

/* ================================================================ names of files */

static char *vvr_cat(const char *a, const char *b, const char *c) {
    const size_t x = strlen(a), y = strlen(b), z = strlen(c);
    char *o = (char *)box_xmalloc(x + y + z + 1);
    memcpy(o, a, x); memcpy(o + x, b, y); memcpy(o + x + y, c, z + 1);
    return o;
}
static char *vvr_full(const Vvr *v, const char *name) { return vvr_cat(v->dir, name, ""); }
static int vvr_ends(const char *s, const char *e) { const size_t a = strlen(s), b = strlen(e); return a >= b && !strcmp(s + a - b, e); }
/* what belongs to other data, and may stand in their Config.vcol instead of on the disk */
static int vvr_beside(const char *path) {
    static const char *const own[] = {".dvcol", ".avcol", ".vvcol", ".fvcol", ".qvcol"};
    for (size_t k = 0; k < sizeof own / sizeof *own; k++) if (vvr_ends(path, own[k])) return 1;
    return name_kind_of(v9_base(path), 0) != 0;
}
/* 1: a file that has its versions the way any file has: its name does not say that it holds tables, and neither does its content. A file that is not there: 0 */
static int vvr_any(const char *path) {
    V9Stat st;
    if (vvr_ends(path, ".vcol") || vvr_ends(path, ".ptn.lku") || vvl_is_name(path) || strchr(path, VT_SEP) || v9_stat(path, &st) || !V9_ISREG(st.st_mode)) return 0;
    return !vvr_beside(path) && vu_is_vcol(path) != 1;
}
/* 1: versions of any file stand beside this name, also when the file itself is gone */
static int vvr_kept(const char *path) {
    if (vvr_ends(path, ".vcol") || vvr_ends(path, ".ptn.lku") || vvl_is_name(path)) return 0;
    char *l = vvr_cat(path, VVF_END, VVF_LIST);
    const int is = vu_exists(l) == 1;
    free(l);
    return is;
}
/* "a/sales.vcol" -> "a/sales.ver.lku"; "a/report.docx" -> "a/report.docx.kept/list.ver.lku" */
static char *vvr_lku_of(const char *path) {
    if (!vvr_ends(path, ".vcol") && !vvr_ends(path, ".ptn.lku") && !vvl_is_name(path)) {
        char *l = vvr_cat(path, VVF_END, VVF_LIST);
        V9Stat st;
        if (!v9_stat(l, &st) || vvr_any(path)) return l;
        free(l);
    }
    static const char *const ends[] = {VVL_EXT, ".ptn.lku", ".vcol"};
    const size_t n = strlen(path);
    size_t cut = n;
    for (int k = 0; k < 3; k++) { const size_t e = strlen(ends[k]); if (n > e && !strcmp(path + n - e, ends[k]) && path[n - e - 1] != '/') { cut = n - e; break; } }
    char *a = vu_dup(path, cut), *o = vvr_cat(a, VVL_EXT, "");
    free(a);
    return o;
}
static void vvr_drop_file(const char *path) {                         /* a file of our own, that no row names, and what stands beside it */
    static const char *const more[] = {"", ".db", ".lease"};
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) { char *x = vvr_cat(path, more[k], ""); v9_unlink(x); free(x); }
    char *q = qv_path(path); v9_unlink(q); free(q); dv_unlink(path);
    tmp_beside(path);
}
static char *vvr_tmp(const Vvr *v, const char *kind) { char *a = vvr_cat(v->dir, v->sub, "/new"), *t = tmp_name(a, kind); free(a); return t; }
static int vvr_folder(const Vvr *v, char *err, size_t errlen) { char *a = vvr_full(v, v->sub); const int rc = vu_mkdirs(a, err, errlen); free(a); return rc; }

/* ================================================================ facts of a file: what its row says about it */

static int vvr_checkpoint(const char *path, char *err, size_t errlen) {      /* what waits in the write-ahead log of a database goes into the file */
    if (vr_is(path) <= 0) return VU_OK;
    const int w = vr_waits(path, err, errlen);
    if (w <= 0) return w;
    Vdb *d = NULL;
    VdbOpt o = {0};
    int rc = vdb_open(path, &o, &d, err, errlen);
    if (!rc) { char e[300] = ""; rc = vdb_checkpoint(d, err, errlen); const int c = vdb_close(d, e, sizeof e); if (!rc && c) rc = vu_fail(err, errlen, c, "%s", e); }
    return rc;
}
static int vvr_facts(int kind, const char *path, PlkFile *f, char *err, size_t errlen) {
    if (kind == VVR_SET) return vvs_save_facts(path, f, err, errlen);
    const int rc = vpt_facts(path, f, err, errlen);
    if (!rc) f->flags = (f->flags & ~(uint32_t)(VVL_F_CONTAINER | VVL_F_DB)) | (kind == VVR_DATABASE || vr_is(path) > 0 ? VVL_F_DB : f->gen ? VVL_F_CONTAINER : 0);
    return rc;
}
static int vvr_same_state(const PlkFile *a, const PlkFile *b) { return a->end == b->end && a->gen == b->gen && !memcmp(a->end_hash, b->end_hash, 32); }
/* the file of row fi: by its name, else by looking at what lies in the folders. free(*path) */
static int vvr_file(Vvr *v, uint64_t fi, char **path, char *err, size_t errlen) {
    const PlkFile *f = &vvl_files(v->p, NULL)[fi];
    char *name = vu_dup(vvl_text(v->p, f->name_off), f->name_len), *p = vvr_full(v, name);
    uint64_t size, end; uint32_t crc;
    free(name);
    *path = NULL;
    if (v->kind == VVR_FILE) {
        free(p);
        if (!(f->flags & VVL_F_WORK)) return vvf_no(err, errlen);
        if (vu_exists(p = vvf_work_path(v)) == 1) { *path = p; return VU_OK; }
        free(p); return vvf_lost(v, err, errlen);
    }
    if (f->flags & VVL_F_REMOVED) { free(p); return vu_fail(err, errlen, VU_E_NOTFOUND, "the file of this version was removed"); }
    if (f->flags & (VVL_F_WORK | VVL_F_SET) ? vu_exists(p) == 1 : vpt_how(p, f, &size, &end, &crc) == VPT_HOW_EXACT) { *path = p; return VU_OK; }
    if (!(f->flags & (VVL_F_WORK | VVL_F_SET))) {
        char *sub = vvr_full(v, v->sub);
        const char *const dirs[2] = {sub, *v->dir ? v->dir : "."};
        for (int k = 0; k < 2 && !*path; k++) {
            VuFile *l = NULL; uint32_t n = 0;
            char e[200];
            if (vu_list(dirs[k], "*.vcol", &l, &n, e, sizeof e)) continue;
            for (uint32_t q = 0; q < n && !*path; q++) if (l[q].size == f->size && vpt_how(l[q].path, f, &size, &end, &crc) == VPT_HOW_EXACT) *path = v9_strdup(l[q].path);
            vu_files_free(l, n);
        }
        free(sub);
    }
    const int rc = *path ? VU_OK : vu_exists(p) == 1 ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: it is not the file that was committed", p) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: the file of a version is missing", p);
    if (*path) VCOL_LOG_WARN(VCOL_SUB_UTILS, "%s: found as %s", p, *path);
    free(p);
    return rc;
}

/* ================================================================ open, close */

static int vvr_new(const char *lku, int write, Vvr **out, char *err, size_t errlen) {
    Vvl *p = NULL;
    int rc = vvl_open(lku, write, &p, err, errlen);
    *out = NULL;
    if (rc) return rc;
    Vvr *v = (Vvr *)box_xcalloc(sizeof *v);
    const char *s = v9_base(lku);
    v->p = p; v->lku = v9_strdup(lku); v->dir = vu_dup(lku, (size_t)(s - lku));
    v->stem = vu_dup(s, strlen(s) - (vvl_is_name(s) ? strlen(VVL_EXT) : 0)); v->sub = vvr_cat(v->stem, ".versions", "");
    {                                                                 /* ".../report.docx.kept/list.ver.lku" */
        char *up = vu_dup(lku, s > lku ? (size_t)(s - lku - 1) : 0);
        if (!strcmp(s, &VVF_LIST[1]) && vvr_ends(up, VVF_END)) {
            const char *b = v9_base(up);
            free(v->dir); free(v->stem); free(v->sub);
            v->dir = vu_dup(up, (size_t)(b - up)); v->sub = v9_strdup(b); v->stem = vu_dup(b, strlen(b) - strlen(VVF_END));
        }
        free(up);
    }
    uint64_t nf;
    const PlkFile *f = vvl_files(p, &nf);
    VvlId id;
    if (!nf) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: no files", lku);
    else if (!(rc = vvl_id_get(f[0].id, &id, err, errlen))) v->kind = id.kind;
    if (!rc && (v->kind < VVR_TABLE || v->kind > VVR_FILE || (v->kind == VVR_FILE) != vvr_ends(v->sub, VVF_END))) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: versions of a kind this program does not know", lku);
    if (rc) { vvr_close(v); return rc; }
    *out = v;
    return VU_OK;
}
int vvr_open(const char *path, Vvr **out, char *err, size_t errlen) {
    VU_ERR;
    if (!path || !*path || !out) return vu_fail(err, errlen, VU_E_ARG, "which dataset?");
    char *l = vvl_is_name(path) ? v9_strdup(path) : vvr_lku_of(path);
    int rc = vvr_new(l, 0, out, err, errlen);
    if (rc == VU_E_NOTFOUND) vu_fail(err, errlen, rc, "%s: it has no versions yet (no file %s)", path, l);
    free(l);
    return rc;
}
void vvr_close(Vvr *v) { if (!v) return; vvl_close(v->p); free(v->lku); free(v->dir); free(v->sub); free(v->stem); free(v->aside); free(v); }
int vvr_refresh(Vvr *v, char *err, size_t errlen) {
    VU_ERR;
    if (!vvl_moved(v->p)) return VU_OK;
    Vvl *p = NULL;
    const int rc = vvl_open(v->lku, 0, &p, err, errlen);
    if (rc) return rc;
    vvl_close(v->p); v->p = p;
    return VU_OK;
}
int vvr_is(const char *path) {
    if (!path || !*path || strchr(path, VT_SEP)) return 0;
    char *l = vvl_is_name(path) ? v9_strdup(path) : vvr_lku_of(path), e[200];
    const int r = vu_exists(l) == 1 && vvl_detect(l, e, sizeof e) == 1;
    free(l);
    return r;
}
int vvr_kind(const Vvr *v) { return v->kind; }

/* ================================================================ one record */

typedef struct { Vvr *v; PlkLog l; WJBuf t; uint64_t t0, f, ver, b, lab, c; int open; } VvrRec;      /* f ..: bytes of the sections after what is in l */
/* the writer's handle takes the place of v->p until vvr_rec_end: rows must be looked up again behind this */
static int vvr_rec_begin(Vvr *v, VvrRec *r, char *err, size_t errlen) {
    { const int no = ro_is(v->lku, err, errlen); if (no) return no; }
    memset(r, 0, sizeof *r);
    Vvl *p = NULL;
    const int rc = vvl_open(v->lku, 1, &p, err, errlen);
    if (rc) return rc;
    vvl_close(v->p); v->p = p;
    r->v = v; r->open = 1;
    plk_log_init(&r->l);
    r->t0 = vvl_bytes(p, VVL_SEC_TEXTS); r->f = vvl_bytes(p, VVL_SEC_FILES); r->ver = vvl_bytes(p, VVL_SEC_VERSIONS); r->b = vvl_bytes(p, VVL_SEC_BRANCHES);
    r->lab = vvl_bytes(p, VVL_SEC_LABELS); r->c = vvl_bytes(p, VVL_SEC_CHANGES);
    return VU_OK;
}
static uint64_t vvr_rec_text(VvrRec *r, const char *s) { const uint64_t at = r->t0 + r->t.n; vu_s(&r->t, s); return at; }
static uint64_t vvr_rec_add(VvrRec *r, uint32_t sec, uint64_t *have, const void *row, uint32_t w) { const uint64_t k = *have / w; vvl_log_add(&r->l, sec, *have, row, w); *have += w; return k; }
static uint64_t vvr_rec_file(VvrRec *r, const PlkFile *f) { return vvr_rec_add(r, VVL_SEC_FILES, &r->f, f, sizeof *f); }
static int vvr_rec_end(VvrRec *r, int rc, char *err, size_t errlen) {      /* rc != 0: nothing is written */
    Vvr *v = r->v;
    if (!r->open) return rc;
    if (!rc && r->t.n) vvl_log_add(&r->l, VVL_SEC_TEXTS, r->t0, r->t.p, r->t.n);
    if (!rc) rc = vvl_commit(v->p, &r->l, err, errlen); else plk_log_free(&r->l);
    free(r->t.p);
    r->open = 0;
    Vvl *p = NULL;
    char e[300];
    vvl_close(v->p); v->p = NULL;                                     /* the lock goes with it */
    const int c = vvl_open(v->lku, 0, &p, e, sizeof e);
    v->p = p;
    return rc ? rc : c ? vu_fail(err, errlen, c, "%s", e) : VU_OK;
}
#define VVR_BEGIN(v) VU_ERR; if (!(v) || !(v)->p) return vu_fail(err, errlen, VU_E_ARG, "no versions are open"); { const int rc_ = vvr_refresh(v, err, errlen); if (rc_) return rc_; }

/* one operation at a time on a branch. Versions and other branches are not kept waiting */
static int vvr_branch_lock(Vvr *v, uint32_t branch, W5Lock *l, char *err, size_t errlen) {
    char b[48];
    snprintf(b, sizeof b, "/branch-%u", branch);
    char *p = vvr_cat(v->dir, v->sub, b);
    int rc = vvr_folder(v, err, errlen);
    if (!rc && lock_name(p, l, err, errlen)) { rc = vu_classify(errno, err); if (!rc) rc = VU_E_BUSY; }
    free(p);
    if (!rc && (rc = vvr_refresh(v, err, errlen))) w5box_unlock(l);
    return rc;
}

/* ================================================================ names of versions */

static int64_t vvr_branch_row(Vvr *v, const char *name, char *err, size_t errlen) {      /* NULL, "": the open one */
    const int64_t r = name && *name ? vvl_find_branch(v->p, name, strlen(name)) : vvl_open_branch(v->p);
    if (r < 0) (void)vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch '%s'", name ? name : "");
    return r;
}
static const VvlVersion *vvr_ver(const Vvr *v, uint64_t number) { const int64_t r = vvl_find_version(v->p, number); return r < 0 ? NULL : &vvl_versions(v->p, NULL)[r]; }
static int vvr_ver_ok(Vvr *v, uint64_t number, char *err, size_t errlen) {
    const VvlVersion *x = vvr_ver(v, number);
    if (!x) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no version %llu", VVD_U(number));
    return x->flags & VVL_V_REMOVED ? vu_fail(err, errlen, VU_E_NOTFOUND, "version %llu was cleaned up", VVD_U(number)) : VU_OK;
}
int vvr_find(Vvr *v, const char *name, uint64_t *version, char *err, size_t errlen) {
    VVR_BEGIN(v);
    const char *t = name ? strchr(name, '~') : NULL, *s = name ? name : "";
    const size_t n = t ? (size_t)(t - s) : strlen(s);
    uint64_t back = 0, k = 0;
    if (t) {
        const char *q = t + 1;
        if (!*q) back = 1;
        for (; *q; q++) { if (*q < '0' || *q > '9' || back > 1000000000u) return vu_fail(err, errlen, VU_E_ARG, "'%s': a number stands behind ~", name); back = back * 10 + (uint64_t)(*q - '0'); }
    }
    int64_t r = n ? vvl_find_branch(v->p, s, n) : vvl_open_branch(v->p);
    if (r >= 0) k = vvl_branches(v->p, NULL)[r].newest;
    else if ((r = vvl_find_label(v->p, s, n)) >= 0) k = vvl_labels(v->p, NULL)[r].version;
    else {
        size_t q = 0;
        for (; q < n && s[q] >= '0' && s[q] <= '9' && k < UINT64_MAX / 20; q++) k = k * 10 + (uint64_t)(s[q] - '0');
        if (!n || q < n) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch, label or version '%.*s'", (int)n, s);
    }
    int rc = vvr_ver_ok(v, k, err, errlen);
    for (; !rc && back; back--) {
        const VvlVersion *x = vvr_ver(v, k);
        if (x->parent == VVL_NONE) return vu_fail(err, errlen, VU_E_NOTFOUND, "'%s': there are not so many versions", name);
        k = x->parent;
        rc = vvr_ver_ok(v, k, err, errlen);
    }
    if (!rc) *version = k;
    return rc;
}

/* ================================================================ reading */

/* the files of a version, the complete one first. free() each and *paths */
static int vvr_paths(Vvr *v, uint64_t version, char ***paths, uint32_t *n, char *err, size_t errlen) {
    int rc = vvr_ver_ok(v, version, err, errlen);
    *paths = NULL; *n = 0;
    if (rc) return rc;
    const PlkFile *f = vvl_files(v->p, NULL);
    const uint64_t top = vvr_ver(v, version)->file;
    uint32_t m = 1;
    for (uint64_t k = top; f[k].flags & VVL_F_DIFF; k = f[k].current) m++;      /* always to a smaller row: it ends */
    char **p = (char **)box_xcalloc(m * sizeof *p);
    uint64_t k = top;
    for (uint32_t q = m; q-- > 0 && !rc; k = f[k].current) rc = vvr_file(v, k, &p[q], err, errlen);
    if (rc) { for (uint32_t q = 0; q < m; q++) free(p[q]); free(p); return rc; }
    *paths = p; *n = m;
    return VU_OK;
}
static int vvr_chain(Vvr *v, uint64_t version, VvdChain *c, char *err, size_t errlen) {
    char **p; uint32_t n;
    memset(c, 0, sizeof *c);
    VVF_NOT(v);
    if (v->kind == VVR_SET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a set of partition files has no single tables here: export the version, or open its lookup file");
    int rc = vvr_paths(v, version, &p, &n, err, errlen);
    if (rc) return rc;
    rc = vvd_chain_open((const char *const *)p, n, NULL, c, err, errlen);
    /* every diff says over which file it was made */
    const PlkFile *f = vvl_files(v->p, NULL);
    uint64_t k = vvr_ver(v, version)->file;
    for (uint32_t q = n; !rc && q-- > 1; k = f[k].current) {
        const PlkFile *u = &f[f[k].current];
        if (memcmp(c->f[q - 1].ver.below, u->hash, 32) || memcmp(c->f[q - 1].ver.below + 32, u->id, 32)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: it was made over another file", p[q]);
    }
    for (uint32_t q = 0; q < n; q++) free(p[q]);
    free(p);
    if (rc) vvd_chain_free(c);
    return rc;
}
/* the number of a table in a state: by name, or the only one */
static int64_t vvr_table_of(const VvdState *s, int kind, const char *db, const char *table, char *err, size_t errlen) {
    if (kind == VVR_TABLE) { if (table && *table) (void)vu_fail(err, errlen, VU_E_ARG, "this dataset is one table without a name"); else return s->n ? 0 : -1; return -1; }
    int64_t r = -1;
    uint32_t n = 0;
    for (uint32_t k = 0; k < s->n; k++) {
        if (db && *db && strcmp(s->t[k].db, db)) continue;
        if (table && *table ? strcmp(s->t[k].name, table) != 0 : strchr(s->t[k].name, '#') != NULL) continue;
        r = k; n++;
    }
    if (n == 1) return r;
    (void)vu_fail(err, errlen, n ? VU_E_ARG : VU_E_NOTFOUND, n ? "which table? There are several%s%s" : "there is no table%s%s", table && *table ? " " : "", table && *table ? table : "");
    return -1;
}
static uint64_t vvr_lku_ino(const char *lku) {                         /* from the family id: the file itself is written anew now and then, and an open version stays what it is */
    uint8_t b[16];
    const int fd = v9_open(lku, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return 0;
    const int whole = v9_pread(fd, b, 16, offsetof(VvlHead, family)) == 16;
    v9_close_fd(fd);
    return whole ? pgen_get64(b) | 1 : 0;
}
static char *vvr_address_make(const Vvr *v, uint64_t version, const char *db, const char *table) {
    char num[24], sep[2] = {VT_SEP, 0};
    snprintf(num, sizeof num, "%c%llu", VVR_SEP, VVD_U(version));
    char *a = vvr_cat(v->lku, num, sep), *b = vvr_cat(a, db, sep), *c = vvr_cat(b, table, "");
    free(a); free(b);
    return c;
}
int vvr_read(Vvr *v, uint64_t version, const char *database, const char *table, W5Many **out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    *out = NULL;
    VvdChain c;
    int rc = vvr_chain(v, version, &c, err, errlen);
    if (rc) return rc;
    const int64_t t = vvr_table_of(vvd_top(&c), c.kind, database, table, err, errlen);
    if (t < 0) rc = err[0] ? vu_classify(0, err) : VU_E_NOTFOUND;
    if (t < 0 && !rc) rc = VU_E_NOTFOUND;
    if (!rc) {
        const VvdTab *x = &vvd_top(&c)->t[t];
        char *a = vvr_address_make(v, version, x->db, x->name);
        if (!(rc = vvd_open_table(&c, (uint32_t)t, a, out, NULL, err, errlen)) && *out) { (*out)->ino = vvr_lku_ino(v->lku); (*out)->gen = version; }      /* by these another handle on it is known as the same */
        free(a);
    }
    vvd_chain_free(&c);
    return rc;
}
char *vvr_address(Vvr *v, uint64_t version, const char *database, const char *table, char *err, size_t errlen) {
    VvdChain c;
    char own[512];
    if (!err || !errlen) { err = own; errlen = sizeof own; }
    err[0] = 0;
    if (vvr_refresh(v, err, errlen) || vvr_chain(v, version, &c, err, errlen)) return NULL;
    const int64_t t = vvr_table_of(vvd_top(&c), c.kind, database, table, err, errlen);
    char *a = t < 0 ? NULL : vvr_address_make(v, version, vvd_top(&c)->t[t].db, vvd_top(&c)->t[t].name);
    vvd_chain_free(&c);
    return a;
}
static void vvr_tables_json(const VvdState *s, WJBuf *out) {
    vu_s(out, "[");
    for (uint32_t k = 0; k < s->n; k++) {
        const VvdTab *t = &s->t[k];
        vu_f(out, "%s{\"id\":%u,\"database\":", k ? "," : "", k); vu_q(out, t->db); vu_s(out, ",\"table\":"); vu_q(out, t->name);
        vu_f(out, ",\"rows\":%llu,\"columns\":[", VVD_U(t->rows));
        for (uint32_t c = 0; c < t->ncol; c++) { if (c) vu_s(out, ","); vu_q(out, t->col[c].name); }
        vu_s(out, "],\"rules\":"); vu_s(out, t->rules ? t->rules : "null");
        if (t->parts) vu_s(out, ",\"partitioned\":true");
        vu_s(out, "}");
    }
    vu_s(out, "]");
}
int vvr_tables(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind == VVR_SET) {
        char *p = NULL;
        VvdState s;
        int rc = vvr_ver_ok(v, version, err, errlen);
        if (!rc && !(rc = vvr_file(v, vvr_ver(v, version)->file, &p, err, errlen)) && !(rc = vvs_state(p, &s, err, errlen))) { vvr_tables_json(&s, out); vvd_state_free(&s); }
        free(p);
        return rc;
    }
    VvdChain c;
    const int rc = vvr_chain(v, version, &c, err, errlen);
    if (!rc) { vvr_tables_json(vvd_top(&c), out); vvd_chain_free(&c); }
    return rc;
}
int vvr_named(const char *path, char **file, const char **name) {
    if (file) *file = NULL;
    if (!path) return 0;
    const char *sep = strchr(path, VT_SEP), *end = sep ? sep : path + strlen(path), *at = NULL;
    for (const char *q = path; q < end; q++) if (*q == '@' && q > path) at = q;
    if (!at) return 0;
    char *whole = vu_dup(path, (size_t)(end - path)), *f = vu_dup(path, (size_t)(at - path));
    V9Stat st;
    const int yes = v9_stat(whole, &st) != 0 && vvr_is(f);
    free(whole);
    if (yes && name) *name = at + 1;
    if (yes && file) *file = f; else free(f);
    return yes;
}
/* called by w5set_open and what looks at a file by name, before anything else: is this the name of a version? 1: yes, *s or an error. 0 */
static int vvr_hook(const char *path, W5Many **s, char *err, size_t errlen) {
    const char *x = strchr(path, VVR_SEP);
    *s = NULL;
    if (!x && !strchr(path, '@')) return 0;
    char *file = NULL, *db = NULL, *table = NULL;
    const char *name = NULL, *sep = strchr(path, VT_SEP);
    Vvr *v = NULL;
    if (x) file = vu_dup(path, (size_t)(x - path)); else if (!vvr_named(path, &file, &name)) return 0;
    if (sep) { const char *q = strchr(sep + 1, VT_SEP); db = q ? vu_dup(sep + 1, (size_t)(q - sep - 1)) : v9_strdup(sep + 1); if (q) table = v9_strdup(q + 1); }
    uint64_t number = 0;
    int rc = vvr_open(file, &v, err, errlen);
    if (!rc && x) { for (const char *q = x + 1; *q >= '0' && *q <= '9'; q++) number = number * 10 + (uint64_t)(*q - '0'); }
    else if (!rc) {
        char *n = vu_dup(name, sep ? (size_t)(sep - name) : strlen(name)), *w = NULL;
        const size_t l = strlen(n);
        if (l >= 5 && !strcmp(n + l - 5, ":work")) {                  /* its working file, if it has one */
            n[l - 5] = 0;
            const int64_t b = vvr_branch_row(v, n, err, errlen);
            if (b < 0) rc = VU_E_NOTFOUND;
            else if (vvl_branches(v->p, NULL)[b].work == VVL_NONE) number = vvl_branches(v->p, NULL)[b].newest;
            else if (!(rc = vvr_file(v, vvl_branches(v->p, NULL)[b].work, &w, err, errlen))) *s = sep ? w5set_open_table(w, db, table, 2, err, errlen) : w5set_open(w, 2, err, errlen);
        } else rc = vvr_find(v, n, &number, err, errlen);
        free(n); free(w);
    }
    if (!rc && !*s && number) rc = vvr_read(v, number, db, table, s, err, errlen);
    if (!rc && !*s && !err[0]) (void)vu_fail(err, errlen, VU_E_NOTFOUND, "%s: this table has no rows", file);
    vvr_close(v); free(file); free(db); free(table);
    return 1;
}
/* for what asks only whether something is there (path_stat): the lookup file stands for its versions. NULL: no such name; free() */
static char *vvr_hook_file(const char *path) {
    const char *x = strchr(path, VVR_SEP);
    char *f = NULL;
    if (x) return vu_dup(path, (size_t)(x - path));
    if (!strchr(path, '@') || !vvr_named(path, &f, NULL)) return NULL;
    char *l = vvl_is_name(f) ? v9_strdup(f) : vvr_lku_of(f);
    free(f);
    return l;
}
static int vvr_path_go(Vvr *v, const char *name, char **path, int *temporary, char *err, size_t errlen);      /* below */
int vvr_path(Vvr *v, const char *name, char **path, int *temporary, char *err, size_t errlen) {
    VVR_BEGIN(v);
    *path = NULL; *temporary = 0;
    return vvr_path_go(v, name ? name : "", path, temporary, err, errlen);
}
int vvr_export(Vvr *v, uint64_t version, const char *path, int mode, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind == VVR_SET) return vvs_out(v, version, path, mode, err, errlen);
    if (v->kind == VVR_FILE) return vvf_out(v, version, path, mode, err, errlen);
    VuStage s;
    char **p; uint32_t n;
    int rc = vvr_paths(v, version, &p, &n, err, errlen);
    if (rc) return rc;
    if (!(rc = vu_stage_open(path, &s, err, errlen))) {
        char *tmp = v9_strdup(s.tmp);
        if (n == 1) { if (!(rc = vu_copy_bytes(p[0], s.tmp, 0, err, errlen))) rc = hdr_perms_put(s.tmp, VCOL_MAY_ALL, err, errlen); }      /* a copy is not frozen */
        else {
            VvdChain c;
            if (!(rc = vvr_chain(v, version, &c, err, errlen))) { rc = vvd_flatten(&c, s.tmp, err, errlen); vvd_chain_free(&c); }
        }
        if (rc) vu_stage_abort(&s);
        else if (mode == VU_REPLACE && vr_is(path) > 0 && (rc = vvr_checkpoint(path, err, errlen))) vu_stage_abort(&s);
        else rc = vu_stage_commit(&s, mode, NULL, err, errlen);
        vvr_drop_file(tmp);
        free(tmp);
    }
    for (uint32_t k = 0; k < n; k++) free(p[k]);
    free(p);
    return rc;
}
static int vvr_path_go(Vvr *v, const char *name, char **path, int *temporary, char *err, size_t errlen) {
    const size_t l = strlen(name);
    uint64_t number = 0;
    int rc;
    if (l >= 5 && !strcmp(name + l - 5, ":work")) {
        char *n = vu_dup(name, l - 5);
        const int64_t b = vvr_branch_row(v, n, err, errlen);
        free(n);
        if (b < 0) return VU_E_NOTFOUND;
        const VvlBranch *x = &vvl_branches(v->p, NULL)[b];
        if (x->work != VVL_NONE) return vvr_file(v, x->work, path, err, errlen);
        number = x->newest;
    } else if ((rc = vvr_find(v, name, &number, err, errlen))) return rc;
    const VvlVersion *x = vvr_ver(v, number);
    if (v->kind == VVR_SET || (x->flags & VVL_V_COMPLETE && v->kind != VVR_FILE)) return vvr_file(v, x->file, path, err, errlen);
    char *tmp = vvr_tmp(v, "view");
    if (tmp && v->kind == VVR_FILE) { char *t = vvr_cat(tmp, "-", v->stem); free(tmp); tmp = t; }      /* what it is, other programs see by the name */
    if (!tmp) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if ((rc = vvr_export(v, number, tmp, VU_CREATE, err, errlen))) { vvr_drop_file(tmp); free(tmp); return rc; }
    *path = tmp; *temporary = 1;
    return VU_OK;
}

/* ================================================================ init */

/* a version is one file: bytes that lie beside a file system would be missing in it, and nobody would see it before they are needed */
static int vvr_whole(const char *path, char *err, size_t errlen) {
    return vfs_beside(path) ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file system with data files beside it (%s.data) cannot have versions as files yet: they would not hold what lies there. It keeps versions of its files itself: vcol fs FILE keep N", path, path) : VU_OK;
}

static int vvr_init_go(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen) {
    { const int no = path ? ro_is(path, err, errlen) : 0; if (no) return no; }
    VU_ERR;
    static const VvrInit none = {.ecc = UINT32_MAX};
    if (!o) o = &none;
    if (out) *out = NULL;
    if (!path || !*path) return vu_fail(err, errlen, VU_E_ARG, "which dataset?");
    const char *branch = o->branch ? o->branch : "main", *author = o->author ? o->author : "", *note = o->note ? o->note : "";
    if (!vvl_name_ok(branch, strlen(branch))) return vu_fail(err, errlen, VU_E_ARG, "'%s' cannot be the name of a branch", branch);
    if (vvr_any(path)) return vvf_init(path, o, out, err, errlen);
    if (!vvr_ends(path, ".vcol") && !vvr_ends(path, ".ptn.lku") && vvr_beside(path)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s belongs to the data beside it: keep versions of those", path);
    const int kind = vvr_ends(path, ".ptn.lku") ? VVR_SET : vr_is(path) > 0 ? VVR_DATABASE : VVR_TABLE;
    int rc = vu_exists(path);
    if (rc != 1) return rc ? vu_fail(err, errlen, rc, "%s cannot be read", path) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s is not there", path);
    if (kind != VVR_SET) {
        uint8_t s[VCOL_STAMP_LEN];
        if (stamp_of(path, s) > 0) return vu_fail(err, errlen, VU_E_ARG, "%s is a partition file or a version itself: name the lookup file of its set, or the working file", path);
    }
    if ((rc = vcol_may(path, VCOL_MAY_VERSION, err, errlen)) || (kind == VVR_DATABASE && (rc = vvr_whole(path, err, errlen)))) return rc;
    char *lku = vvr_lku_of(path);
    if (vu_exists(lku) == 1) { rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: this dataset has versions already", lku); free(lku); return rc; }
    /* the same names as vvr_new makes them */
    Vvr v;
    memset(&v, 0, sizeof v);
    const char *s = v9_base(path);
    v.lku = lku; v.kind = kind; v.dir = vu_dup(path, (size_t)(s - path)); v.stem = vu_dup(lku + strlen(v.dir), strlen(lku) - strlen(v.dir) - strlen(VVL_EXT)); v.sub = vvr_cat(v.stem, ".versions", "");
    PlkFile f[2];
    VvlVersion x;
    VvlBranch b;
    VvdState st;
    memset(f, 0, sizeof f); memset(&x, 0, sizeof x); memset(&b, 0, sizeof b); memset(&st, 0, sizeof st);
    const int64_t now = vu_now_ms();
    char *name1 = vvr_cat(v.sub, kind == VVR_SET ? "/1.ptn.lku" : "/1.vcol", ""), *p1 = vvr_full(&v, name1);
    W5Lock lk;
    int locked = 0;
    WJBuf t = {0};
    VvlId id;
    memset(&id, 0, sizeof id);
    if ((rc = pgen_random(id.family, 16, err, errlen)) || (rc = vvr_folder(&v, err, errlen))) goto out;
    if (vu_exists(p1) == 1) { rc = vu_fail(err, errlen, VU_E_EXISTS, "%s: versions of an earlier family lie there: rebuild its lookup file, or move the folder away", p1); goto out; }
    if (kind != VVR_SET && (rc = vvr_checkpoint(path, err, errlen))) goto out;
    if (kind == VVR_SET) {
        if ((rc = vvs_save_facts(path, &f[1], err, errlen)) || (rc = vvs_store(&v, path, p1, err, errlen)) || (rc = vvs_save_facts(p1, &f[0], err, errlen)) || (rc = vvs_state(p1, &st, err, errlen))) goto out;
    } else {
        if ((rc = vu_lock(path, 10000, &lk, err, errlen))) goto out;
        locked = 1;
        if ((rc = vvr_facts(kind, path, &f[1], err, errlen)) || (rc = vu_copy_as(path, p1, VU_CREATE, 1, err, errlen))) goto out;      /* nobody writes: both are the same state */
        vu_unlock(&lk); locked = 0;
        if ((rc = vvd_plain(p1, err, errlen)) || (rc = hdr_perms_put(p1, VCOL_MAY_FROZEN, err, errlen)) || (rc = vvr_facts(kind, p1, &f[0], err, errlen))) goto out;
        VvdChain c;
        const char *one = p1;
        if ((rc = vvd_chain_open(&one, 1, NULL, &c, err, errlen))) goto out;
        st = c.st; memset(&c.st, 0, sizeof c.st);
        vvd_chain_free(&c);
    }
    id.kind = (uint8_t)kind; id.form = 1;
    id.number = 1; vvl_id_put(&id, f[0].id);
    id.number = VVL_WORK_NUMBER; vvl_id_put(&id, f[1].id);
    f[0].flags |= kind == VVR_SET ? VVL_F_SET : VVL_F_PLAIN; f[1].flags |= VVL_F_WORK | (kind == VVR_SET ? VVL_F_SET : VVL_F_PLAIN);
    f[0].state = f[1].state = 1; f[0].time = f[1].time = now; f[0].current = f[1].current = VVL_NONE;
    f[0].name_off = t.n; f[0].name_len = (uint32_t)strlen(name1); vu_s(&t, name1);
    f[1].name_off = t.n; f[1].name_len = (uint32_t)strlen(s); vu_s(&t, s);
    x.number = 1; x.file = 0; x.parent = x.second = x.again = VVL_NONE; x.base = 1; x.time = now; x.flags = VVL_V_COMPLETE; x.bytes = f[0].size;
    for (uint32_t k = 0; k < st.n; k++) { x.rows += st.t[k].rows; if (!strchr(st.t[k].name, '#')) { x.tables++; x.columns += st.t[k].ncol; } }
    x.note_off = t.n; x.note_len = (uint32_t)strlen(note); x.author_len = (uint32_t)strlen(author); vu_s(&t, note); vu_s(&t, author);
    { VvdVer w = {.flags = VVL_V_COMPLETE, .number = 1, .parent = VVL_NONE, .second = VVL_NONE, .time = now, .branch = (char *)(uintptr_t)branch, .author = (char *)(uintptr_t)author, .note = (char *)(uintptr_t)note}; id.number = 1; if ((rc = vvr_about_put(&v, 1, &id, &w, &f[0], err, errlen))) goto out; }
    b.prime = VVL_NONE32; b.newest = 1; b.stands = VVL_NONE; b.work = 1; b.time = b.made = now; b.name_off = t.n; b.name_len = (uint32_t)strlen(branch); b.flags = VVL_B_OPEN | VVL_B_COMPLETE; vu_s(&t, branch);
    {
        VvlBase w;
        memset(&w, 0, sizeof w);
        memcpy(w.family, id.family, 16);
        w.next_version = 2; w.most_diffs = o->most_diffs ? o->most_diffs : (uint32_t)sys_setting_num("versions.maxDiffs", 16); w.most_percent = o->most_percent ? o->most_percent : (uint32_t)sys_setting_num("versions.maxPercent", 50); w.ecc = o->ecc == UINT32_MAX ? 50 : o->ecc;
        w.files = f; w.nfiles = 2; w.versions = &x; w.nversions = 1; w.branches = &b; w.nbranches = 1; w.texts = (const uint8_t *)t.p; w.ntexts = t.n;
        rc = vvl_write(lku, &w, err, errlen);
    }
    if (!rc && out) rc = vvr_open(lku, out, err, errlen);
out:
    if (locked) vu_unlock(&lk);
    if (rc && vu_exists(lku) != 1 && rc != VU_E_EXISTS) v9_unlink(p1);
    vvd_state_free(&st);
    free(t.p); free(name1); free(p1); free(v.dir); free(v.stem); free(v.sub); free(lku);
    return rc;
}
int vvr_init(const char *path, const VvrInit *o, Vvr **out, char *err, size_t errlen) { const int rc = vvr_init_go(path, o, out, err, errlen); if (!rc) vvr_remember(path); return rc; }

/* ================================================================ what a complete version file cannot say */

/* A complete version is an ordinary file: which version it is, stands in "<name>.versions/<number>.about", so that a lost lookup file can be made again:
 *     "VAB5" | CRC-32 of the rest | id 32 (as at byte 288 of a version file) | end hash of the file 32 | the record VER5 */
static char *vvr_about_path(const Vvr *v, uint64_t number) { char b[48]; snprintf(b, sizeof b, "/%llu.about", VVD_U(number)); return vvr_cat(v->dir, v->sub, b); }
static int vvr_about_put(const Vvr *v, uint64_t number, const VvlId *id, const VvdVer *ver, const PlkFile *f, char *err, size_t errlen) {
    VptBuf b = {0};
    uint8_t h[72] = {0};
    memcpy(h, "VAB5", 4); vvl_id_put(id, h + 8); memcpy(h + 40, f->end_hash, 32);
    vpt_buf_add(&b, h, sizeof h);
    vvd_ver_put(ver, &b);
    plk_p32(b.p + 4, v5_crc(0, b.p + 8, b.n - 8));
    char *p = vvr_about_path(v, number);
    const int rc = vu_put_file(p, b.p, b.n, VU_REPLACE, 1, err, errlen);
    free(p); free(b.p);
    return rc;
}
static int vvr_about_get(const char *path, VvlId *id, uint8_t end[32], VvdVer *ver, char *err, size_t errlen) {
    uint8_t *b; uint64_t n, used;
    int rc = vu_get_file(path, 64u << 20, &b, &n, err, errlen);
    if (rc) return rc;
    if (n < 72 + 120 || memcmp(b, "VAB5", 4) || plk_g32(b + 4) != v5_crc(0, b + 8, n - 8)) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s is damaged", path);
    else if (!(rc = vvl_id_get(b + 8, id, err, errlen))) { memcpy(end, b + 40, 32); rc = vvd_ver_get(b + 72, n - 72, ver, &used, err, errlen); }
    free(b);
    return rc;
}

/* ================================================================ a new version */

/* content: a complete file with the state of the new version, that nobody changes meanwhile; d: it, open, or NULL */
typedef struct {
    uint32_t branch; const char *content; Vdb *d;
    uint64_t parent, second, again;                                   /* parent: VVL_NONE: the newest of the branch */
    const char *note, *author; int flags, force;                      /* flags: VVR_FULL, VVR_CHECKPOINT. force: also when nothing changed (a merge) */
    const PlkFile *work;                                              /* the working file of the branch has this state now, or NULL */
    int loose;                                                        /* the branch does not move: a version of a rebase or purge that is linked later */
    int root;                                                         /* it has no parent (purge of the first version) */
} VvrSave;
static void vvr_change_row(VvrRec *r, uint64_t number, uint32_t k, const VvdTab *t, int gone) {
    VvlChange c;
    memset(&c, 0, sizeof c);
    char *full = *t->db ? vvr_cat(t->db, ".", t->name) : v9_strdup(t->name);
    c.version = number; c.table = k;
    if (gone) { c.flags = VVL_C_GONE; c.rows_out = t->rows; } else { c.flags = t->flags; c.rows_in = t->rows_in; c.rows_out = t->rows_out; c.cells = t->cells; c.cols_in = t->cols_in; c.cols_out = t->cols_out; }
    c.name_len = (uint32_t)strlen(full); c.name_off = vvr_rec_text(r, full);
    vvr_rec_add(r, VVL_SEC_CHANGES, &r->c, &c, sizeof c);
    free(full);
}
/* -> VU_OK, 1: nothing has changed (then only what is known of the working file is brought up to date) */
static int vvr_save(Vvr *v, const VvrSave *o, uint64_t *number, char *err, size_t errlen) {
    const VvlBranch *b = &vvl_branches(v->p, NULL)[o->branch];
    const uint64_t parent = o->root ? VVL_NONE : o->parent == VVL_NONE ? b->newest : o->parent;
    VvlVersion pv;                                                    /* copies: the rows go when others write */
    PlkFile below;
    memset(&pv, 0, sizeof pv); memset(&below, 0, sizeof below);
    if (!o->root) { pv = *vvr_ver(v, parent); below = vvl_files(v->p, NULL)[pv.file]; }
    const VvlHead h = *vvl_head(v->p);
    uint64_t base_size = 0;
    { const VvlVersion *q = vvr_ver(v, pv.base); if (q) base_size = vvl_files(v->p, NULL)[q->file].size; }
    int full = v->kind == VVR_SET || o->root || (o->flags & VVR_FULL) || pv.steps + 1 > h.most_diffs, same = 0;
    VvdChain a, c;
    VvdState to;
    VvdVer ver;
    PlkFile f;
    memset(&a, 0, sizeof a); memset(&c, 0, sizeof c); memset(&to, 0, sizeof to); memset(&f, 0, sizeof f); memset(&ver, 0, sizeof ver);
    char *tmp = vvr_tmp(v, "version"), *final = NULL, *gone = NULL;
    int rc = tmp ? vvr_folder(v, err, errlen) : vu_fail(err, errlen, VU_E_IO, "no random bytes");
    VvrRec r = {0};
    uint64_t n = 0;
    if (rc) goto out;
    ver.flags = (o->second != VVL_NONE ? VVL_V_MERGE : 0) | VVL_V_DIFF; ver.parent = parent; ver.second = o->second; ver.time = vu_now_ms();
    memcpy(ver.below, below.hash, 32); memcpy(ver.below + 32, below.id, 32);
    ver.branch = vu_dup(vvl_text(v->p, b->name_off), b->name_len); ver.author = v9_strdup(o->author ? o->author : ""); ver.note = v9_strdup(o->note ? o->note : "");
    VvlId id;
    memset(&id, 0, sizeof id);
    id.number = h.next_version; memcpy(id.family, h.family, 16); id.kind = (uint8_t)v->kind; id.form = 1;
    if (v->kind == VVR_SET) {
        if ((rc = vvs_state(o->content, &to, err, errlen)) || (rc = vvs_store(v, o->content, tmp, err, errlen)) || (rc = vvs_changes(v, pv.file, &to, err, errlen))) goto out;
    } else {
        a.kind = v->kind;
        if ((!o->root && (rc = vvr_chain(v, parent, &a, err, errlen))) || (rc = vvd_chain_open(&o->content, 1, o->d, &c, err, errlen))) goto out;
        if (!full) {
            uint8_t stamp[VCOL_PART_ID_LEN];
            vvl_id_put(&id, stamp);
            rc = vvd_make(&a, &c, tmp, stamp, &ver, o->force, &to, err, errlen);
            if (rc < 0) goto out;
            same = rc == VVD_NOTHING;
            V9Stat st;
            if (rc == VVD_TOO_MUCH) full = 1;
            else if (!same && !v9_stat(tmp, &st) && (double)(pv.bytes - (pv.bytes < base_size ? pv.bytes : base_size) + (uint64_t)st.st_size) * 100.0 > (double)base_size * (double)h.most_percent) full = 1;
            rc = VU_OK;
            if (full) vvr_drop_file(tmp);
        }
        if (full) {                                                   /* what has changed is counted all the same */
            vvd_state_free(&to);
            if ((rc = vvd_make(&a, &c, NULL, NULL, &ver, o->force, &to, err, errlen)) < 0) goto out;
            same = rc == VVD_NOTHING && !o->root && !(o->flags & VVR_FULL && pv.flags & VVL_V_DIFF);
            rc = VU_OK;
            if (!same && ((rc = vu_copy_as(o->content, tmp, VU_CREATE, 1, err, errlen)) || (rc = vvd_plain(tmp, err, errlen)))) goto out;
        }
    }
    if (same && !o->work) { rc = 1; goto out; }
    if ((rc = vvr_rec_begin(v, &r, err, errlen))) goto out;
    b = &vvl_branches(v->p, NULL)[o->branch];                         /* its lock is ours: it did not move */
    if (!same) {
        n = vvl_head(v->p)->next_version;
        if (!full && n != id.number) { id.number = n; uint8_t raw[32]; vvl_id_put(&id, raw); if ((rc = hdr_id_put(tmp, raw, err, errlen))) goto out; }      /* another branch took the number */
        if (v->kind != VVR_SET && (rc = hdr_perms_put(tmp, VCOL_MAY_FROZEN, err, errlen))) goto out;
        if ((rc = v->kind == VVR_SET ? vvs_save_facts(tmp, &f, err, errlen) : vvr_facts(full ? v->kind : VVR_DATABASE, tmp, &f, err, errlen))) goto out;
        id.number = n; vvl_id_put(&id, f.id);
        char nm[64];
        V9Stat st;
        for (int k = 0;; k++) {                                       /* a file of that name that no row names stays as it is */
            if (k) snprintf(nm, sizeof nm, "/%llu-%d%s", VVD_U(n), k, v->kind == VVR_SET ? ".ptn.lku" : ".vcol"); else snprintf(nm, sizeof nm, "/%llu%s", VVD_U(n), v->kind == VVR_SET ? ".ptn.lku" : ".vcol");
            free(gone); gone = vvr_cat(v->sub, nm, "");
            free(final); final = vvr_full(v, gone);
            if (v9_stat(final, &st)) break;
        }
        if ((rc = vu_sync(tmp, err, errlen))) goto out;
        if (v9_rename_replace(tmp, final)) { rc = VU_SYS(final); goto out; }
        { char *d = vu_dir_of(final); v9_fsync_dir(d); free(d); }
        vvr_drop_file(tmp);
        if (full) { ver.flags = (ver.flags & ~(uint32_t)VVL_V_DIFF) | VVL_V_COMPLETE; memset(ver.below, 0, 64); ver.number = n; if ((rc = vvr_about_put(v, n, &id, &ver, &f, err, errlen))) goto out; }      /* a diff says all this itself */
        f.flags |= v->kind == VVR_SET ? VVL_F_SET : full ? VVL_F_PLAIN : VVL_F_DIFF;
        f.state = vvl_head(v->p)->state + 1; f.time = ver.time; f.current = full ? VVL_NONE : pv.file; f.tiles = 0;
        f.name_len = (uint32_t)strlen(gone); f.name_off = vvr_rec_text(&r, gone);
        const uint64_t fi = vvr_rec_file(&r, &f);
        if (!full) { PlkFile u = vvl_files(v->p, NULL)[pv.file]; u.tiles++; vvl_log_put(&r.l, VVL_SEC_FILES, pv.file, &u, sizeof u); }
        VvlVersion x;
        memset(&x, 0, sizeof x);
        x.number = n; x.file = fi; x.parent = parent; x.second = o->second; x.again = o->again; x.time = ver.time; x.branch = o->branch;
        x.base = full ? n : pv.base; x.steps = full ? 0 : pv.steps + 1; x.bytes = full ? f.size : pv.bytes + f.size;
        x.flags = (full ? VVL_V_COMPLETE : VVL_V_DIFF) | (o->second != VVL_NONE ? VVL_V_MERGE : 0) | (o->flags & VVR_CHECKPOINT ? VVL_V_CHECKPOINT : 0);
        for (uint32_t k = 0; k < to.n; k++) { x.rows += to.t[k].rows; if (!strchr(to.t[k].name, '#')) { x.tables++; x.columns += to.t[k].ncol; } }
        x.note_len = (uint32_t)strlen(ver.note); x.author_len = (uint32_t)strlen(ver.author); x.note_off = vvr_rec_text(&r, ver.note); vvr_rec_text(&r, ver.author);
        vvr_rec_add(&r, VVL_SEC_VERSIONS, &r.ver, &x, sizeof x);
        vvl_log_head(&r.l, n + 1, vvl_head(v->p)->most_diffs, vvl_head(v->p)->most_percent);
        for (uint32_t k = 0; k < to.n; k++) if (to.t[k].how == VVD_CHANGED || to.t[k].how == VVD_NEW || to.t[k].flags || to.t[k].rows_out) vvr_change_row(&r, n, k, &to.t[k], 0);
        const VvdState *sa = vvd_top(&a);
        for (uint32_t k = 0; k < sa->n; k++) {
            int there = 0;
            for (uint32_t q = 0; q < to.n && !there; q++) there = to.t[q].was_name && !strcmp(to.t[q].was_db, sa->t[k].db) && !strcmp(to.t[q].was_name, sa->t[k].name);
            if (!there) vvr_change_row(&r, n, k, &sa->t[k], 1);
        }
    }
    {
        VvlBranch y = *b;
        if (o->work && y.work != VVL_NONE) {
            PlkFile w = vvl_files(v->p, NULL)[y.work], u = *o->work;
            memcpy(u.id, w.id, 32); u.flags = (w.flags & ~3u) | (u.flags & 3u); u.state = vvl_head(v->p)->state + 1; u.time = ver.time; u.name_off = w.name_off; u.name_len = w.name_len; u.tiles = 0; u.current = VVL_NONE;
            vvl_log_put(&r.l, VVL_SEC_FILES, y.work, &u, sizeof u);
        }
        if (!same && !o->loose) { y.newest = n; vvl_log_put(&r.l, VVL_SEC_BRANCHES, o->branch, &y, sizeof y); }
    }
    rc = vvr_rec_end(&r, VU_OK, err, errlen);
    if (!rc && same) rc = 1;
    if (!rc && number) *number = n;
out:
    if (rc && r.open) rc = vvr_rec_end(&r, rc, err, errlen);
    if (rc < 0 && final && vvr_ver(v, n) == NULL) v9_unlink(final);
    if (tmp && rc) vvr_drop_file(tmp);
    vvd_chain_free(&a); vvd_chain_free(&c); vvd_state_free(&to); vvd_ver_free(&ver);
    free(tmp); free(final); free(gone);
    return rc;
}

/* ================================================================ working files */

/* the working file of a branch: *f its facts now, *changed: 1 its bytes are not those that the lookup file remembers. A branch without one: 0 */
static int vvr_work_bytes(Vvr *v, uint32_t branch, char **path, PlkFile *f, int *changed, char *err, size_t errlen) {
    const uint64_t w = vvl_branches(v->p, NULL)[branch].work;
    memset(f, 0, sizeof *f);
    *path = NULL; *changed = 0;
    if (w == VVL_NONE) return VU_OK;
    int rc = vvr_file(v, w, path, err, errlen);
    if (!rc && v->kind == VVR_DATABASE) rc = vvr_checkpoint(*path, err, errlen);
    if (!rc) rc = vvr_facts(v->kind, *path, f, err, errlen);
    if (!rc) *changed = !vvr_same_state(f, &vvl_files(v->p, NULL)[w]);
    if (rc) { free(*path); *path = NULL; }
    return rc;
}
/* the same, but *changed: 1 there is something to commit. A database file gets other bytes also when old values leave it, after a commit as well */
static int vvr_work_state(Vvr *v, uint32_t branch, char **path, PlkFile *f, int *changed, char *err, size_t errlen) {
    int rc = vvr_work_bytes(v, branch, path, f, changed, err, errlen);
    if (rc || !*changed || v->kind == VVR_SET) return rc;
    VvdChain a, c;
    VvdState to;
    const char *one = *path;
    if (!(rc = vvr_chain(v, vvl_branches(v->p, NULL)[branch].newest, &a, err, errlen))) {
        if (!(rc = vvd_chain_open(&one, 1, NULL, &c, err, errlen))) {
            if ((rc = vvd_make(&a, &c, NULL, NULL, NULL, 0, &to, err, errlen)) >= 0) { if (rc == VVD_NOTHING) *changed = 0; vvd_state_free(&to); rc = VU_OK; }
            vvd_chain_free(&c);
        }
        vvd_chain_free(&a);
    }
    if (rc) { free(*path); *path = NULL; }
    return rc;
}
static char *vvr_work_name(Vvr *v, uint32_t branch) {                 /* relative to the folder */
    const VvlBranch *b = &vvl_branches(v->p, NULL)[branch];
    char *n = vu_dup(vvl_text(v->p, b->name_off), b->name_len), safe[80], more[120];
    vpt_safe(n, safe, sizeof safe);
    const char *end = v->kind == VVR_SET ? ".work/set.ptn.lku" : ".work.vcol";
    snprintf(more, sizeof more, "/%s%s", safe, end);
    char *o = vvr_cat(v->sub, more, ""), *full = vvr_full(v, o);
    if (strcmp(n, safe) || vu_exists(full) == 1) { free(o); snprintf(more, sizeof more, "/%s-%u%s", safe, branch, end); o = vvr_cat(v->sub, more, ""); }
    free(n); free(full);
    return o;
}
/* the new complete file `tmp` becomes the working file, when that is still as `was` says */
static int vvr_swap(Vvr *v, const char *path, const PlkFile *was, const char *tmp, char *err, size_t errlen) {
    if (v->kind == VVR_SET) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: the working files of a set are not replaced", path);
    W5Lock l;
    int rc = vu_lock(path, 10000, &l, err, errlen);
    if (rc) return rc;
    PlkFile now;
    memset(&now, 0, sizeof now);
    if (vr_is(path) > 0 && vr_waits(path, err, errlen) > 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it meanwhile", path);
    else if (vu_exists(path) == 1 && !(rc = vvr_facts(v->kind, path, &now, err, errlen)) && was && !vvr_same_state(&now, was)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s: somebody else changed it meanwhile", path);
    if (!rc && !(rc = vu_sync(tmp, err, errlen)) && v9_rename_replace(tmp, path)) rc = VU_SYS(path);
    if (!rc) { char *w = vvr_cat(path, ".wal", ""), *d = vu_dir_of(path), no[300]; v9_unlink(w); vck_done(path, no, sizeof no); v9_fsync_dir(d); free(w); free(d); }
    vu_unlock(&l);
    return rc;
}
/* the branch points to `version` (VVL_NONE: stays), and its working file, if it has one, gets that state. lose: 1: changes that are not committed go; 0: they are an error */
static int vvr_point(Vvr *v, uint32_t branch, uint64_t version, int lose, char *err, size_t errlen) {
    const uint64_t to = version == VVL_NONE ? vvl_branches(v->p, NULL)[branch].newest : version;
    char *path = NULL, *tmp = NULL;
    PlkFile now, next;
    int changed = 0, rc = vvr_work_state(v, branch, &path, &now, &changed, err, errlen);
    memset(&next, 0, sizeof next);
    if (rc) return rc;
    if (changed && !lose) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s has changes that are not committed", path); goto out; }
    if (path && v->kind == VVR_SET) {                                 /* a new folder beside the old one would take its name away: the set is written again in place of what it was */
        rc = vvs_out(v, to, path, VU_REPLACE, err, errlen);
        if (!rc) rc = vvs_save_facts(path, &next, err, errlen);
    } else if (path) {
        if (!(tmp = tmp_name(path, "next"))) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); goto out; }
        if (!(rc = vvr_export(v, to, tmp, VU_CREATE, err, errlen))) rc = vvr_facts(v->kind, tmp, &next, err, errlen);
    }
    if (rc) goto out;
    {
        VvrRec r;
        if ((rc = vvr_rec_begin(v, &r, err, errlen))) goto out;
        VvlBranch b = vvl_branches(v->p, NULL)[branch];
        b.newest = to;
        vvl_log_put(&r.l, VVL_SEC_BRANCHES, branch, &b, sizeof b);
        if (path) {
            PlkFile w = vvl_files(v->p, NULL)[b.work];
            w.size = next.size; w.end = next.end; w.gen = next.gen; w.tail_crc = next.tail_crc; memcpy(w.hash, next.hash, 32); memcpy(w.uid, next.uid, VCOL_UID_LEN); memcpy(w.end_hash, next.end_hash, 32);
            w.flags = (w.flags & ~3u) | (next.flags & 3u); w.state = vvl_head(v->p)->state + 1; w.time = vu_now_ms();
            vvl_log_put(&r.l, VVL_SEC_FILES, b.work, &w, sizeof w);
        }
        rc = vvr_rec_end(&r, VU_OK, err, errlen);
    }
    if (!rc && tmp) rc = vvr_swap(v, path, &now, tmp, err, errlen);
out:
    if (tmp) vvr_drop_file(tmp);
    free(tmp); free(path);
    return rc;
}
static int vvr_work_locked(Vvr *v, uint32_t branch, char **path, char *err, size_t errlen) {      /* the branch is locked */
    const uint64_t w = vvl_branches(v->p, NULL)[branch].work;
    if (w != VVL_NONE) return vvr_file(v, w, path, err, errlen);
    char *name = vvr_work_name(v, branch), *full = vvr_full(v, name);
    PlkFile f;
    memset(&f, 0, sizeof f);
    int rc = VU_OK;
    if (v->kind == VVR_SET) { char *d = vu_dir_of(full); rc = vu_mkdirs(d, err, errlen); free(d); }
    if (!rc) rc = vvr_export(v, vvl_branches(v->p, NULL)[branch].newest, full, VU_REPLACE, err, errlen);      /* one that is there without a row is left over from a crash */
    if (!rc) rc = vvr_facts(v->kind, full, &f, err, errlen);
    if (!rc) {
        VvrRec r;
        if (!(rc = vvr_rec_begin(v, &r, err, errlen))) {
            VvlId id;
            memset(&id, 0, sizeof id);
            id.number = VVL_WORK_NUMBER + branch; memcpy(id.family, vvl_head(v->p)->family, 16); id.kind = (uint8_t)v->kind; id.form = 1;
            vvl_id_put(&id, f.id);
            f.flags |= VVL_F_WORK | (v->kind == VVR_SET ? VVL_F_SET : VVL_F_PLAIN); f.state = vvl_head(v->p)->state + 1; f.time = vu_now_ms(); f.current = VVL_NONE;
            f.name_len = (uint32_t)strlen(name); f.name_off = vvr_rec_text(&r, name);
            VvlBranch b = vvl_branches(v->p, NULL)[branch];
            b.work = vvr_rec_file(&r, &f); b.flags |= VVL_B_COMPLETE;
            vvl_log_put(&r.l, VVL_SEC_BRANCHES, branch, &b, sizeof b);
            rc = vvr_rec_end(&r, VU_OK, err, errlen);
        }
    }
    free(name);
    if (rc) free(full); else *path = full;
    return rc;
}
static int vvr_may_change(Vvr *v, uint32_t branch, int protect, char *err, size_t errlen) {
    const VvlBranch *b = &vvl_branches(v->p, NULL)[branch];
    const char *why = b->flags & VVL_B_CLOSED ? "closed" : protect && b->flags & VVL_B_PROTECTED ? "protected" : NULL;
    return why ? vu_fail(err, errlen, VU_E_PERM, "the branch %.*s is %s", (int)b->name_len, vvl_text(v->p, b->name_off), why) : VU_OK;
}
int vvr_work(Vvr *v, const char *branch, char **path, char *err, size_t errlen) {
    VVR_BEGIN(v);
    *path = NULL;
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    int rc = vvr_may_change(v, (uint32_t)b, 0, err, errlen);
    if (rc) return rc;
    if (vvl_branches(v->p, NULL)[b].work != VVL_NONE) return vvr_file(v, vvl_branches(v->p, NULL)[b].work, path, err, errlen);
    W5Lock l;
    if ((rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen))) return rc;
    rc = vvr_work_locked(v, (uint32_t)b, path, err, errlen);
    w5box_unlock(&l);
    return rc;
}
/* the working file, held still: f its facts, d it, open in a transaction (databases) */
typedef struct { char *path; Vdb *d; W5Lock l; int locked; PlkFile f; } VvrHold;
static void vvr_let_go(VvrHold *h) {
    char e[200];
    if (h->d) { (void)vdb_rollback(h->d, NULL, e, sizeof e); (void)vdb_close(h->d, e, sizeof e); }
    if (h->locked) vu_unlock(&h->l);
    free(h->path); memset(h, 0, sizeof *h);
}
static int vvr_hold(Vvr *v, const char *path, VvrHold *h, char *err, size_t errlen) {
    int rc = VU_OK;
    memset(h, 0, sizeof *h);
    h->path = v9_strdup(path);
    if (v->kind == VVR_DATABASE) {
        VdbOpt o = {0};
        if ((rc = vdb_open(path, &o, &h->d, err, errlen))) h->d = NULL;
        for (int k = 0; !rc; k++) {                                   /* somebody may commit into the log between the two calls */
            if ((rc = vdb_checkpoint(h->d, err, errlen)) || (rc = vdb_begin(h->d, 1, err, errlen))) break;
            const int w = vr_waits(path, err, errlen);
            if (!w) break;
            if (w < 0 || k > 50) { rc = w < 0 ? w : vu_fail(err, errlen, VU_E_BUSY, "%s: others change it all the time", path); break; }
            rc = vdb_rollback(h->d, NULL, err, errlen);
        }
    } else if (v->kind == VVR_TABLE) { rc = vu_lock(path, 10000, &h->l, err, errlen); h->locked = !rc; }
    if (!rc) rc = vvr_facts(v->kind, path, &h->f, err, errlen);
    if (rc) vvr_let_go(h);
    return rc;
}
/* a version is pushed: a good moment to write the working file anew without its deleted and replaced values. Before the version, so that both stand at the same state; when it is busy or cannot be done, later as ever */
static int vvr_fresh(const Vvr *v, const char *path) {
    char e[300] = "";
    if (v->kind == VVR_TABLE || v->kind == VVR_DATABASE) (void)cln_before(path, e, sizeof e);
    return 0;
}
int vvr_commit(Vvr *v, const VvrCommit *o, uint64_t *version, char *err, size_t errlen) {
    VVR_BEGIN(v);
    static const VvrCommit none;
    if (!o) o = &none;
    const int64_t b = vvr_branch_row(v, o->branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    int rc = vvr_may_change(v, (uint32_t)b, 1, err, errlen);
    if (rc) return rc;
    W5Lock l;
    VvrHold h;
    char *path = NULL;
    memset(&h, 0, sizeof h);
    if ((rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen))) return rc;
    if (v->kind == VVR_FILE) { rc = vvf_commit(v, o, version, err, errlen); w5box_unlock(&l); return rc; }
    const uint64_t w = vvl_branches(v->p, NULL)[b].work;
    if (vvm_waits(v, (uint32_t)b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge into this branch waits for decisions: finish or stop it first");
    else if (w == VVL_NONE) rc = 1;                                   /* nobody has changed anything */
    else if (!(rc = vvr_file(v, w, &path, err, errlen)) && !(rc = vcol_may(path, VCOL_MAY_VERSION, err, errlen)) && !(v->kind == VVR_DATABASE && (rc = vvr_whole(path, err, errlen))) && !vvr_fresh(v, path) && !(rc = vvr_hold(v, path, &h, err, errlen))) {
        if (vvr_same_state(&h.f, &vvl_files(v->p, NULL)[w]) && !(o->flags & VVR_FULL)) rc = 1;
        else {
            const VvrSave s = {.branch = (uint32_t)b, .content = path, .d = h.d, .parent = VVL_NONE, .second = VVL_NONE, .again = VVL_NONE, .note = o->note, .author = o->author, .flags = o->flags, .work = &h.f};
            rc = vvr_save(v, &s, version, err, errlen);
        }
    }
    vvr_let_go(&h);
    w5box_unlock(&l);
    free(path);
    v->broken = rc == VU_E_CORRUPT;                                   /* vvr_back does not throw away what could not be kept */
    return rc;
}
/* a damaged file stays, with what stands beside it, under another name: "shop (damaged).vcol" */
static int vvr_put_aside(Vvr *v, const char *path, char *err, size_t errlen) {
    const char *dot = strrchr(v9_base(path), '.');
    const size_t n = dot ? (size_t)(dot - path) : strlen(path);
    char *stem = vu_dup(path, n), *to = NULL;
    W5Lock l;
    int rc = vu_lock(path, 10000, &l, err, errlen);
    if (rc) { free(stem); return rc; }
    for (int k = 1; k < 1000; k++) {
        char add[40];
        V9Stat st;
        if (k == 1) snprintf(add, sizeof add, " (damaged)"); else snprintf(add, sizeof add, " (damaged %d)", k);
        free(to); to = vvr_cat(stem, add, path + n);
        if (v9_stat(to, &st)) break;
    }
    if (rename(path, to)) rc = errno == EACCES || errno == EBUSY ? vu_fail(err, errlen, VU_E_BUSY, "%s is open in another program: close it there, and try again. Nothing was changed", path) : VU_SYS(path);
    else { char *a = vvr_cat(path, ".wal", ""), *b = vvr_cat(to, ".wal", ""); (void)rename(a, b); free(a); free(b); }
    vu_unlock(&l);
    if (!rc) { free(v->aside); v->aside = v9_strdup(v9_base(to)); }
    free(stem); free(to);
    return rc;
}
const char *vvr_aside(const Vvr *v) { return v ? v->aside : NULL; }
/* one table of the working file as in this version. as: beside it, under this name */
static int vvr_table_back(Vvr *v, uint64_t version, const char *as, const char *path, const char *database, const char *table, char *err, size_t errlen) {
    VvdChain c;
    Vdb *d = NULL;
    VdbOpt o = {0};
    int rc = vvr_chain(v, version, &c, err, errlen);
    if (rc) return rc;
    const VvdState *st = vvd_top(&c);
    char *dbn = database && *database ? v9_strdup(database) : NULL, *tmp = NULL;
    if (!dbn) for (uint32_t k = 0; k < st->n; k++) if (!strcmp(st->t[k].name, table)) { dbn = v9_strdup(st->t[k].db); break; }
    if (!dbn && st->ndb) dbn = v9_strdup(st->db[0]);
    const int64_t k = dbn ? vvd_tab_find(st, dbn, table) : -1;
    if (k >= 0 && st->t[k].parts) rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s is partitioned: discard the whole working file, or export the version and copy the table", table);
    else if (as && k < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the version has no table %s", table);
    else if (!(rc = vdb_open(path, &o, &d, err, errlen)) && !(rc = vdb_use(d, dbn, err, errlen))) {
        int late = 0;
        if (as) rc = vdb_rows(d, as, err, errlen) >= 0 ? vu_fail(err, errlen, VU_E_EXISTS, "there is a table %s already", as) : vvd_table_new(&c, d, path, (uint32_t)k, as, &late, err, errlen);      /* late: it refers to no other table, as it is a copy */
        else if (k >= 0) {
            const VvdTab *t = &st->t[k];
            tmp = vvr_cat(table, "~again", "");
            char e[300];
            (void)vdb_drop(d, tmp, e, sizeof e);                      /* left over from a crash */
            rc = vvd_table_new(&c, d, path, (uint32_t)k, tmp, &late, err, errlen);
            if (!rc && !(rc = vdb_begin(d, 1, err, errlen))) {
                (void)vdb_drop(d, table, e, sizeof e);
                if (vdb_rows(d, table, e, sizeof e) >= 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s cannot be replaced: other tables refer to it. Discard the whole working file", table);
                if (!rc) rc = vdb_rename(d, tmp, table, err, errlen);
                if (!rc && late) { const VdbBlock b = {.form = t->form, .outer = t->outer, .inner = t->inner, .body = t->rules, .len = strlen(t->rules)}; rc = vdb_alter(d, table, &b, 0, err, errlen); }
                if (!rc) rc = vdb_commit(d, err, errlen); else (void)vdb_rollback(d, NULL, e, sizeof e);
            }
            if (rc) (void)vdb_drop(d, tmp, e, sizeof e);
        } else rc = vdb_drop(d, table, err, errlen);                  /* the version did not have it */
    }
    if (d) { char e[300] = ""; const int q = vdb_close(d, e, sizeof e); if (q && !rc) rc = vu_fail(err, errlen, q, "%s", e); }
    free(dbn); free(tmp);
    vvd_chain_free(&c);
    return rc;
}
int vvr_discard(Vvr *v, const char *branch, const char *database, const char *table, char *err, size_t errlen) {
    VVR_BEGIN(v);
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    W5Lock l;
    int rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen);
    if (rc) return rc;
    if (v->kind == VVR_FILE) rc = vvf_back(v, vvl_branches(v->p, NULL)[b].newest, 1, err, errlen);
    else if (table && *table && v->kind == VVR_DATABASE) {
        char *path = NULL;
        const uint64_t w = vvl_branches(v->p, NULL)[b].work;
        if (w != VVL_NONE && !(rc = vvr_file(v, w, &path, err, errlen))) rc = vvr_table_back(v, vvl_branches(v->p, NULL)[b].newest, NULL, path, database, table, err, errlen);
        free(path);
    } else rc = vvr_point(v, (uint32_t)b, VVL_NONE, 1, err, errlen);
    w5box_unlock(&l);
    return rc;
}
/* the working file of the open branch (or one table in it; as: beside that, under this name) becomes what it was in this version. It is a change like any other: no version goes, and what was not committed is lost */
int vvr_back(Vvr *v, uint64_t version, const char *database, const char *table, const char *as, char *err, size_t errlen) {
    VVR_BEGIN(v);
    const int64_t b = vvr_branch_row(v, NULL, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    int rc = vvr_ver_ok(v, version, err, errlen);
    if (rc || (rc = vvr_may_change(v, (uint32_t)b, 0, err, errlen))) return rc;
    if (as && (v->kind != VVR_DATABASE || !table || !*table)) return vu_fail(err, errlen, VU_E_ARG, "only a table of a database file can stand beside another one");
    W5Lock l;
    if ((rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen))) return rc;
    char *path = NULL, *tmp = NULL;
    PlkFile now;
    int changed;
    if (v->kind == VVR_FILE) rc = vvf_back(v, version, 0, err, errlen);
    else if (vvm_waits(v, (uint32_t)b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge into this branch waits for decisions: finish or stop it first");
    else if (v->kind != VVR_SET && !(table && *table) && vvl_branches(v->p, NULL)[b].work != VVL_NONE) {      /* as a whole. What is there now may be damaged, or gone */
        const PlkFile *w = &vvl_files(v->p, NULL)[vvl_branches(v->p, NULL)[b].work];
        char *name = vu_dup(vvl_text(v->p, w->name_off), w->name_len), *full = vvr_full(v, name);
        V9Stat st;
        const int there = !v9_stat(full, &st);
        if (there && !v->broken) { rc = vvr_work_bytes(v, (uint32_t)b, &path, &now, &changed, err, errlen); if (rc == VU_E_CORRUPT || (rc && vu_is_vcol(full) != 1)) { v->broken = 1; rc = VU_OK; } }
        free(path); path = full; free(name);
        if (!rc && !(tmp = tmp_name(path, "next"))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        if (!rc) rc = vvr_export(v, version, tmp, VU_CREATE, err, errlen);      /* whole, before the other one is touched */
        if (!rc && there && v->broken) rc = vvr_put_aside(v, path, err, errlen);
        if (!rc && (rc = vvr_swap(v, path, there && !v->broken ? &now : NULL, tmp, err, errlen)) && v->aside && v->broken) { char *old = vvr_cat(v->dir, v->aside, ""); if (v9_stat(path, &st) && !rename(old, path)) { free(v->aside); v->aside = NULL; } free(old); }
        if (!rc) v->broken = 0;
    }
    else if (!(rc = vvr_work_locked(v, (uint32_t)b, &path, err, errlen))) {
        if (v->kind == VVR_DATABASE && table && *table) rc = vvr_table_back(v, version, as, path, database, table, err, errlen);
        else if (v->kind == VVR_SET) rc = vvs_out(v, version, path, VU_REPLACE, err, errlen);
        else {
            free(path); path = NULL;
            if (!(rc = vvr_work_bytes(v, (uint32_t)b, &path, &now, &changed, err, errlen))) {
                if (!(tmp = tmp_name(path, "next"))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
                else if (!(rc = vvr_export(v, version, tmp, VU_CREATE, err, errlen))) rc = vvr_swap(v, path, &now, tmp, err, errlen);
            }
        }
    }
    if (tmp) vvr_drop_file(tmp);
    w5box_unlock(&l);
    free(tmp); free(path);
    return rc;
}

/* ================================================================ branches, labels */

static int vvr_row_put(Vvr *v, uint32_t branch, uint32_t set, uint32_t clear, const char *name, char *err, size_t errlen) {
    VvrRec r;
    int rc = vvr_rec_begin(v, &r, err, errlen);
    if (rc) return rc;
    VvlBranch b = vvl_branches(v->p, NULL)[branch];
    b.flags = (b.flags & ~clear) | set;
    if (name) { b.name_len = (uint32_t)strlen(name); b.name_off = vvr_rec_text(&r, name); }
    vvl_log_put(&r.l, VVL_SEC_BRANCHES, branch, &b, sizeof b);
    return vvr_rec_end(&r, VU_OK, err, errlen);
}
static int vvr_free_name(Vvr *v, const char *n, char *err, size_t errlen) {
    if (!n || !vvl_name_ok(n, strlen(n))) return vu_fail(err, errlen, VU_E_ARG, "'%s' cannot be a name: 1 to 255 bytes, none of @ ~ : / \\, not only digits", n ? n : "");
    if (vvl_find_branch(v->p, n, strlen(n)) >= 0 || vvl_find_label(v->p, n, strlen(n)) >= 0) return vu_fail(err, errlen, VU_E_EXISTS, "the name '%s' is taken", n);
    return VU_OK;
}
/* a new row for a branch on this version. flags: VVL_B_* */
static int vvr_branch_new(Vvr *v, const char *name, uint64_t from, uint32_t prime, uint32_t flags, uint32_t *id, char *err, size_t errlen) {
    VvrRec r;
    int rc = vvr_rec_begin(v, &r, err, errlen);
    if (rc) return rc;
    if (!(rc = vvr_free_name(v, name, err, errlen)) && !(rc = vvr_ver_ok(v, from, err, errlen))) {
        VvlBranch b;
        memset(&b, 0, sizeof b);
        b.id = (uint32_t)(r.b / sizeof b); b.prime = prime == VVL_NONE32 ? vvr_ver(v, from)->branch : prime; b.newest = b.stands = from; b.work = VVL_NONE; b.time = b.made = vu_now_ms(); b.flags = flags;
        b.name_len = (uint32_t)strlen(name); b.name_off = vvr_rec_text(&r, name);
        if (id) *id = b.id;
        vvr_rec_add(&r, VVL_SEC_BRANCHES, &r.b, &b, sizeof b);
    }
    return vvr_rec_end(&r, rc, err, errlen);
}
/* 1: something else than branch `but` stands on this version: another branch, a label */
static int vvr_named_by(Vvr *v, uint64_t version, int64_t but) {
    uint64_t nb, nl;
    const VvlBranch *b = vvl_branches(v->p, &nb);
    const VvlLabel *l = vvl_labels(v->p, &nl);
    for (uint64_t k = 0; k < nb; k++) if ((int64_t)k != but && !(b[k].flags & VVL_B_REMOVED) && vvl_reaches(v->p, b[k].newest, version, 1)) return 1;
    for (uint64_t k = 0; k < nl; k++) if (l[k].version != VVL_NONE && vvl_reaches(v->p, l[k].version, version, 1)) return 1;
    return 0;
}
static int vvr_branch_drop(Vvr *v, uint32_t b, int force, char *err, size_t errlen) {
    const VvlBranch x = vvl_branches(v->p, NULL)[b];
    if (x.flags & VVL_B_OPEN) return vu_fail(err, errlen, VU_E_ARG, "this branch is the open one: switch to another one first");
    if (x.prime == VVL_NONE32) return vu_fail(err, errlen, VU_E_ARG, "the first branch cannot be deleted");
    if (x.flags & VVL_B_PROTECTED) return vu_fail(err, errlen, VU_E_PERM, "this branch is protected");
    char *path = NULL;
    PlkFile f;
    int changed = 0, rc = VU_OK;
    if (!force) {
        if (!vvr_named_by(v, x.newest, b)) return vu_fail(err, errlen, VU_E_CONFLICT, "its version %llu is on no other branch: merge it, or delete it with force", VVD_U(x.newest));
        if ((rc = vvr_work_state(v, b, &path, &f, &changed, err, errlen))) return rc;
        if (changed) { rc = vu_fail(err, errlen, VU_E_CONFLICT, "%s has changes that are not committed", path); free(path); return rc; }
    } else if (x.work != VVL_NONE) { char e[200]; if (vvr_file(v, x.work, &path, e, sizeof e)) path = NULL; }
    VvrRec r;
    if ((rc = vvr_rec_begin(v, &r, err, errlen))) { free(path); return rc; }
    VvlBranch y = vvl_branches(v->p, NULL)[b];
    if (y.work != VVL_NONE) { PlkFile w = vvl_files(v->p, NULL)[y.work]; w.flags |= VVL_F_REMOVED; w.state = vvl_head(v->p)->state + 1; vvl_log_put(&r.l, VVL_SEC_FILES, y.work, &w, sizeof w); }
    y.flags = (y.flags | VVL_B_REMOVED) & ~(uint32_t)VVL_B_OPEN; y.work = VVL_NONE;
    vvl_log_put(&r.l, VVL_SEC_BRANCHES, b, &y, sizeof y);
    if (!(rc = vvr_rec_end(&r, VU_OK, err, errlen)) && path && v->kind != VVR_SET) vvr_drop_file(path);      /* the file goes last */
    free(path);
    return rc;
}
int vvr_branch(Vvr *v, const VvrBranch *o, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VVF_NOT(v);
    int rc;
    if (o->what == VVR_B_NEW) {
        uint64_t from;
        if ((rc = vvr_find(v, o->from, &from, err, errlen))) return rc;
        const int64_t p = o->from && *o->from ? vvl_find_branch(v->p, o->from, strcspn(o->from, "~")) : vvl_open_branch(v->p);
        return vvr_branch_new(v, o->name, from, p < 0 ? VVL_NONE32 : (uint32_t)p, 0, NULL, err, errlen);
    }
    const int64_t b = vvr_branch_row(v, o->name, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    if (o->what == VVR_B_RENAME) return (rc = vvr_free_name(v, o->to, err, errlen)) ? rc : vvr_row_put(v, (uint32_t)b, 0, 0, o->to, err, errlen);
    if (o->what == VVR_B_PROTECT) return vvr_row_put(v, (uint32_t)b, VVL_B_PROTECTED, 0, NULL, err, errlen);
    if (o->what == VVR_B_UNPROTECT) return vvr_row_put(v, (uint32_t)b, 0, VVL_B_PROTECTED, NULL, err, errlen);
    if (o->what == VVR_B_CLOSE) return vvr_row_put(v, (uint32_t)b, VVL_B_CLOSED, 0, NULL, err, errlen);
    if (o->what == VVR_B_REOPEN) return vvr_row_put(v, (uint32_t)b, 0, VVL_B_CLOSED, NULL, err, errlen);
    if (o->what == VVR_B_SWITCH) {
        VvrRec r;
        if ((rc = vvr_rec_begin(v, &r, err, errlen))) return rc;
        const int64_t was = vvl_open_branch(v->p);
        if (was != b) {
            VvlBranch x = vvl_branches(v->p, NULL)[was], y = vvl_branches(v->p, NULL)[b];
            x.flags &= ~(uint32_t)VVL_B_OPEN; y.flags |= VVL_B_OPEN;
            if (y.flags & (VVL_B_REMOVED | VVL_B_STASH)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no branch '%s'", o->name);
            vvl_log_put(&r.l, VVL_SEC_BRANCHES, (uint64_t)was, &x, sizeof x); vvl_log_put(&r.l, VVL_SEC_BRANCHES, (uint64_t)b, &y, sizeof y);
        }
        return vvr_rec_end(&r, rc, err, errlen);
    }
    if (o->what != VVR_B_DELETE && o->what != VVR_B_RESET) return vu_fail(err, errlen, VU_E_ARG, "what is to be done with the branch?");
    uint64_t to = 0;
    if (o->what == VVR_B_RESET && ((rc = vvr_find(v, o->from, &to, err, errlen)) || (rc = vvr_may_change(v, (uint32_t)b, 1, err, errlen)))) return rc;
    W5Lock l;
    if ((rc = vvr_branch_lock(v, (uint32_t)b, &l, err, errlen))) return rc;
    if (o->what == VVR_B_DELETE) rc = vvr_branch_drop(v, (uint32_t)b, o->force, err, errlen);
    else if (vvm_waits(v, (uint32_t)b)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "a merge into this branch waits for decisions: finish or stop it first");
    else rc = vvr_point(v, (uint32_t)b, to, o->force, err, errlen);
    w5box_unlock(&l);
    return rc;
}
int vvr_label(Vvr *v, const char *name, uint64_t version, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VvrRec r;
    int rc = vvr_rec_begin(v, &r, err, errlen);
    if (rc) return rc;
    const int64_t at = name ? vvl_find_label(v->p, name, strlen(name)) : -1;
    if (version == VVR_NONE) {
        if (at < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "there is no label '%s'", name ? name : "");
        else { VvlLabel l = vvl_labels(v->p, NULL)[at]; l.version = VVL_NONE; l.time = vu_now_ms(); vvl_log_put(&r.l, VVL_SEC_LABELS, (uint64_t)at, &l, sizeof l); }
    } else if (!(rc = vvr_ver_ok(v, version, err, errlen)) && !(rc = vvr_free_name(v, name, err, errlen))) {
        VvlLabel l;
        memset(&l, 0, sizeof l);
        l.version = version; l.time = vu_now_ms(); l.name_len = (uint32_t)strlen(name); l.name_off = vvr_rec_text(&r, name);
        vvr_rec_add(&r, VVL_SEC_LABELS, &r.lab, &l, sizeof l);
    }
    return vvr_rec_end(&r, rc, err, errlen);
}
int vvr_keep(Vvr *v, uint64_t version, int on, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VvrRec r;
    int rc = vvr_rec_begin(v, &r, err, errlen);
    if (rc) return rc;
    if (!(rc = vvr_ver_ok(v, version, err, errlen))) {
        VvlVersion x = *vvr_ver(v, version);
        x.flags = on ? x.flags | VVL_V_KEEP : x.flags & ~(uint32_t)VVL_V_KEEP;
        vvl_log_put(&r.l, VVL_SEC_VERSIONS, (uint64_t)vvl_find_version(v->p, version), &x, sizeof x);
    }
    return vvr_rec_end(&r, rc, err, errlen);
}
int vvr_limits(Vvr *v, uint32_t most_diffs, uint32_t most_percent, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VvrRec r;
    const int rc = vvr_rec_begin(v, &r, err, errlen);
    if (rc) return rc;
    const VvlHead *h = vvl_head(v->p);
    vvl_log_head(&r.l, h->next_version, most_diffs ? most_diffs : h->most_diffs, most_percent ? most_percent : h->most_percent);
    return vvr_rec_end(&r, VU_OK, err, errlen);
}

/* ================================================================ what is there */

static void vvr_qn(WJBuf *o, const char *p, uint64_t n) { wj_quote((const uint8_t *)p, n, 1, o); }
static void vvr_state_json(const VvdState *t, const VvdState *before, WJBuf *out) {      /* what vvd_make found, as a list of changed tables */
    int put = 0;
    vu_s(out, "[");
    for (uint32_t k = 0; k < t->n; k++) {
        const VvdTab *x = &t->t[k];
        if (x->how != VVD_CHANGED && x->how != VVD_NEW && !x->flags && !x->rows_out) continue;
        vu_s(out, put++ ? ",{\"database\":" : "{\"database\":"); vu_q(out, x->db); vu_s(out, ",\"table\":"); vu_q(out, x->name);
        if (x->flags & VVL_C_RENAMED) { vu_s(out, ",\"was\":"); vu_q(out, x->was_name); }
        vu_f(out, ",\"new\":%s,\"rules\":%s,\"rows_in\":%llu,\"rows_out\":%llu,\"cells\":%llu,\"columns_in\":%u,\"columns_out\":%u}", x->flags & VVL_C_NEW ? "true" : "false", x->flags & VVL_C_RULES ? "true" : "false",
             VVD_U(x->rows_in), VVD_U(x->rows_out), VVD_U(x->cells), x->cols_in, x->cols_out);
    }
    for (uint32_t k = 0; k < before->n; k++) {
        const VvdTab *x = &before->t[k];
        int there = 0;
        for (uint32_t q = 0; q < t->n && !there; q++) there = t->t[q].was_name && !strcmp(t->t[q].was_db, x->db) && !strcmp(t->t[q].was_name, x->name);
        if (there) continue;
        vu_s(out, put++ ? ",{\"database\":" : "{\"database\":"); vu_q(out, x->db); vu_s(out, ",\"table\":"); vu_q(out, x->name);
        vu_f(out, ",\"gone\":true,\"rows_in\":0,\"rows_out\":%llu,\"cells\":0,\"columns_in\":0,\"columns_out\":0}", VVD_U(x->rows));
    }
    vu_s(out, "]");
}
int vvr_status(Vvr *v, const char *branch, WJBuf *out, int *changed, char *err, size_t errlen) {
    VVR_BEGIN(v);
    const int64_t b = vvr_branch_row(v, branch, err, errlen);
    if (b < 0) return VU_E_NOTFOUND;
    if (v->kind == VVR_FILE) return vvf_status(v, out, changed, err, errlen);
    char *path = NULL;
    PlkFile f;
    int ch = 0, rc = vvr_work_bytes(v, (uint32_t)b, &path, &f, &ch, err, errlen);      /* compared below */
    if (rc) return rc;
    const VvlBranch x = vvl_branches(v->p, NULL)[b];
    const int waits = vvm_waits(v, (uint32_t)b);
    WJBuf t = {0};
    if (ch && v->kind != VVR_SET) {                                   /* other bytes: is it also something else? */
        VvdChain a, c;
        VvdState to;
        const char *one = path;
        if (!(rc = vvr_chain(v, x.newest, &a, err, errlen))) {
            if (!(rc = vvd_chain_open(&one, 1, NULL, &c, err, errlen))) {
                rc = vvd_make(&a, &c, NULL, NULL, NULL, 0, &to, err, errlen);
                if (rc >= 0) { if (rc == VVD_NOTHING) ch = 0; vvr_state_json(&to, vvd_top(&a), &t); vvd_state_free(&to); rc = VU_OK; }
                vvd_chain_free(&c);
            }
            vvd_chain_free(&a);
        }
    }
    if (!rc) {
        vu_s(out, "{\"branch\":"); vvr_qn(out, vvl_text(v->p, x.name_off), x.name_len);
        vu_s(out, ",\"prime\":"); if (x.prime == VVL_NONE32) vu_s(out, "null"); else { const VvlBranch *y = &vvl_branches(v->p, NULL)[x.prime]; vvr_qn(out, vvl_text(v->p, y->name_off), y->name_len); }
        vu_f(out, ",\"version\":%llu,\"forward\":%llu,\"backward\":%llu,\"changed\":%s,\"merge\":%s,\"work\":", VVD_U(x.newest), VVD_U(x.forward), VVD_U(x.backward), ch ? "true" : "false", waits ? "true" : "false");
        if (path) vu_q(out, path); else vu_s(out, "null");
        vu_s(out, ",\"tables\":"); if (t.n) wjb_put(out, t.p, t.n); else vu_s(out, "[]");
        /* files in the folder of the versions that no row names */
        vu_s(out, ",\"unnamed\":[");
        char *sub = vvr_full(v, v->sub), e[200];
        VuFile *l = NULL; uint32_t n = 0, put = 0;
        if (!vu_list(sub, "*.vcol", &l, &n, e, sizeof e)) {
            uint64_t nf;
            const PlkFile *w = vvl_files(v->p, &nf);
            for (uint32_t k = 0; k < n; k++) {
                char *const rel = vvr_cat(v->sub, "/", v9_base(l[k].path));      /* as the rows name them */
                int named = strstr(rel, "/merge-") != NULL;
                for (uint64_t q = 0; q < nf && !named; q++) named = !(w[q].flags & VVL_F_REMOVED) && w[q].name_len == strlen(rel) && !memcmp(vvl_text(v->p, w[q].name_off), rel, w[q].name_len);
                if (!named) { if (put++) vu_s(out, ","); vu_q(out, rel); }
                free(rel);
            }
            vu_files_free(l, n);
        }
        free(sub);
        vu_s(out, "]}");
        if (changed) *changed = ch || waits;
    }
    free(path); free(t.p);
    return rc;
}
static void vvr_version_json(Vvr *v, const VvlVersion *x, WJBuf *out) {
    uint64_t nb, nl;
    const VvlBranch *b = vvl_branches(v->p, &nb);
    const VvlLabel *l = vvl_labels(v->p, &nl);
    vu_f(out, "{\"version\":%llu,\"parent\":", VVD_U(x->number));
    if (x->parent == VVL_NONE) vu_s(out, "null"); else vu_f(out, "%llu", VVD_U(x->parent));
    if (x->second != VVL_NONE) vu_f(out, ",\"second\":%llu", VVD_U(x->second));
    if (x->again != VVL_NONE) vu_f(out, ",\"again\":%llu", VVD_U(x->again));
    vu_f(out, ",\"time\":%lld,\"branch\":", (long long)x->time); vvr_qn(out, vvl_text(v->p, b[x->branch].name_off), b[x->branch].name_len);
    vu_s(out, ",\"note\":"); vvr_qn(out, vvl_text(v->p, x->note_off), x->note_len);
    vu_s(out, ",\"author\":"); vvr_qn(out, vvl_text(v->p, x->note_off + x->note_len), x->author_len);
    vu_f(out, ",\"complete\":%s,\"checkpoint\":%s,\"keep\":%s,\"removed\":%s,\"steps\":%llu,\"rows\":%llu,\"tables\":%u,\"columns\":%u,\"bytes\":%llu,\"file_bytes\":%llu", x->flags & VVL_V_COMPLETE ? "true" : "false",
         x->flags & VVL_V_CHECKPOINT ? "true" : "false", x->flags & VVL_V_KEEP ? "true" : "false", x->flags & VVL_V_REMOVED ? "true" : "false", VVD_U(x->steps), VVD_U(x->rows), x->tables, x->columns, VVD_U(x->bytes),
         VVD_U(vvl_files(v->p, NULL)[x->file].size));
    if (v->kind == VVR_FILE) { vu_s(out, ","); vvf_say(&vvl_files(v->p, NULL)[x->file], out); }
    vu_s(out, ",\"branches\":[");
    for (uint64_t k = 0, put = 0; k < nb; k++) if (!(b[k].flags & (VVL_B_REMOVED | VVL_B_STASH)) && b[k].newest == x->number) { if (put++) vu_s(out, ","); vvr_qn(out, vvl_text(v->p, b[k].name_off), b[k].name_len); }
    vu_s(out, "],\"labels\":[");
    for (uint64_t k = 0, put = 0; k < nl; k++) if (l[k].version == x->number) { if (put++) vu_s(out, ","); vvr_qn(out, vvl_text(v->p, l[k].name_off), l[k].name_len); }
    vu_s(out, "]");
}
static int vvr_touched(Vvr *v, uint64_t version, const char *table) { /* 1: this version changed the table ("t" or "db.t") */
    uint64_t n;
    const VvlChange *c = vvl_changes(v->p, &n);
    const size_t l = strlen(table);
    uint64_t lo = 0, hi = n;
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (c[m].version < version) lo = m + 1; else hi = m; }
    for (; lo < n && c[lo].version == version; lo++) {
        const char *s = vvl_text(v->p, c[lo].name_off);
        if (c[lo].name_len >= l && !memcmp(s + c[lo].name_len - l, table, l) && (c[lo].name_len == l || s[c[lo].name_len - l - 1] == '.')) return 1;
    }
    return 0;
}
int vvr_log(Vvr *v, const char *name, uint64_t most, int all, const char *table, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    uint64_t from, nv, put = 0;
    int rc = vvr_find(v, name, &from, err, errlen);
    if (rc) return rc;
    const VvlVersion *x = vvl_versions(v->p, &nv);
    const int64_t top = vvl_find_version(v->p, from);
    uint8_t *mark = (uint8_t *)box_xcalloc((size_t)top + 1);
    mark[top] = 1;
    vu_s(out, "[");
    for (int64_t k = top; k >= 0 && (!most || put < most); k--) {     /* parents are older */
        if (!mark[k]) continue;
        int64_t q;
        if (x[k].parent != VVL_NONE && (q = vvl_find_version(v->p, x[k].parent)) >= 0) mark[q] = 1;
        if (all && x[k].second != VVL_NONE && (q = vvl_find_version(v->p, x[k].second)) >= 0) mark[q] = 1;
        if (table && *table && x[k].parent != VVL_NONE && !vvr_touched(v, x[k].number, table)) continue;
        if (put++) vu_s(out, ",");
        vvr_version_json(v, &x[k], out); vu_s(out, "}");
    }
    vu_s(out, "]");
    free(mark);
    return VU_OK;
}
int vvr_show(Vvr *v, uint64_t version, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    const VvlVersion *x = vvr_ver(v, version);
    if (!x) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no version %llu", VVD_U(version));
    uint64_t n;
    const VvlChange *c = vvl_changes(v->p, &n);
    vvr_version_json(v, x, out);
    vu_s(out, ",\"file\":"); { const PlkFile *f = &vvl_files(v->p, NULL)[x->file]; vvr_qn(out, vvl_text(v->p, f->name_off), f->name_len); }
    vu_s(out, ",\"changes\":[");
    for (uint64_t k = 0, put = 0; k < n; k++) {
        if (c[k].version != version) continue;
        vu_s(out, put++ ? ",{\"table\":" : "{\"table\":"); vvr_qn(out, vvl_text(v->p, c[k].name_off), c[k].name_len);
        vu_f(out, ",\"new\":%s,\"gone\":%s,\"renamed\":%s,\"rules\":%s,\"rows_in\":%llu,\"rows_out\":%llu,\"cells\":%llu,\"columns_in\":%u,\"columns_out\":%u}", c[k].flags & VVL_C_NEW ? "true" : "false",
             c[k].flags & VVL_C_GONE ? "true" : "false", c[k].flags & VVL_C_RENAMED ? "true" : "false", c[k].flags & VVL_C_RULES ? "true" : "false", VVD_U(c[k].rows_in), VVD_U(c[k].rows_out), VVD_U(c[k].cells), c[k].cols_in, c[k].cols_out);
    }
    vu_s(out, "]}");
    return VU_OK;
}
int vvr_branches(Vvr *v, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    uint64_t n, put = 0;
    const VvlBranch *b = vvl_branches(v->p, &n);
    vu_s(out, "[");
    for (uint64_t k = 0; k < n; k++) {
        if (b[k].flags & (VVL_B_REMOVED | VVL_B_STASH)) continue;
        vu_f(out, "%s{\"index\":%u,\"name\":", put++ ? "," : "", b[k].id); vvr_qn(out, vvl_text(v->p, b[k].name_off), b[k].name_len);
        vu_f(out, ",\"newest\":%llu,\"prime\":", VVD_U(b[k].newest));
        if (b[k].prime == VVL_NONE32) vu_s(out, "null,\"prime_index\":null,\"stands\":null"); else { vvr_qn(out, vvl_text(v->p, b[b[k].prime].name_off), b[b[k].prime].name_len); vu_f(out, ",\"prime_index\":%u,\"stands\":%llu", b[k].prime, VVD_U(b[k].stands)); }
        vu_f(out, ",\"forward\":%llu,\"backward\":%llu,\"versions\":%llu", VVD_U(b[k].forward), VVD_U(b[k].backward), VVD_U(b[k].versions));
        vu_f(out, ",\"open\":%s,\"protected\":%s,\"closed\":%s,\"work\":", b[k].flags & VVL_B_OPEN ? "true" : "false", b[k].flags & VVL_B_PROTECTED ? "true" : "false", b[k].flags & VVL_B_CLOSED ? "true" : "false");
        if (b[k].work == VVL_NONE) vu_s(out, "null"); else { const PlkFile *f = &vvl_files(v->p, NULL)[b[k].work]; vvr_qn(out, vvl_text(v->p, f->name_off), f->name_len); }
        vu_f(out, ",\"time\":%lld,\"made\":%lld}", (long long)b[k].time, (long long)b[k].made);
    }
    vu_s(out, "]");
    return VU_OK;
}
int vvr_labels(Vvr *v, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    uint64_t n, put = 0;
    const VvlLabel *l = vvl_labels(v->p, &n);
    vu_s(out, "[");
    for (uint64_t k = 0; k < n; k++) {
        if (l[k].version == VVL_NONE) continue;
        vu_s(out, put++ ? ",{\"name\":" : "{\"name\":"); vvr_qn(out, vvl_text(v->p, l[k].name_off), l[k].name_len); vu_f(out, ",\"version\":%llu,\"time\":%lld}", VVD_U(l[k].version), (long long)l[k].time);
    }
    vu_s(out, "]");
    return VU_OK;
}
static int vvr_cell(W5Many *s, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen) {      /* one value as JSON */
    InList l = {0};
    const int rc = vvd_input(s, &col, 1, &row, 0, 1, &l, err, errlen);
    if (!rc && vu_cell_json(&l.c[0], 0, out)) vu_s(out, "\"(a value that is not text)\"");
    in_free(&l);
    return rc;
}
/* what changed inside of a cell of bytes (texts, documents, files), when it is long: ,"edits":[{"kind":"remove"|"add"|"update","at","removed","added"}]; at: the byte in the value before */
#define VVR_LONG 64
static int vvr_edits(W5Many *a, uint32_t ca, uint64_t ra, W5Many *b, uint32_t cb, uint64_t rb, WJBuf *out, char *err, size_t errlen) {
    W5Val x = {0}, y = {0};
    if (nested_type(w5set_col_dtype(a, ca)) || nested_type(w5set_col_dtype(b, cb))) return VU_OK;
    int rc = w5set_take(a, &ca, 1, &ra, 1, &x, err, errlen) || w5set_take(b, &cb, 1, &rb, 1, &y, err, errlen) ? vpt_w5(err, VU_E_CORRUPT) : VU_OK;
    if (!rc && x.kind == W5V_BYTES && y.kind == W5V_BYTES && !(x.valid && !x.valid[0]) && !(y.valid && !y.valid[0]) && (x.ends[0] > VVR_LONG || y.ends[0] > VVR_LONG)) {
        box_Buf e = {0};
        OldWalk w;
        uint64_t at, gone, come, k = 0;
        const uint8_t *d;
        old_edits(y.bytes, y.ends[0], x.bytes, x.ends[0], &e);
        if (!old_walk(&w, e.p, e.n, x.ends[0])) {
            vu_s(out, ",\"edits\":[");
            while (old_walk_next(&w, &at, &gone, &come, &d)) vu_f(out, "%s{\"kind\":\"%s\",\"at\":%llu,\"removed\":%llu,\"added\":%llu}", k++ ? "," : "", !come ? "remove" : !gone ? "add" : "update", VVD_U(at), VVD_U(gone), VVD_U(come));
            vu_s(out, "]");
        }
        free(e.p);
    }
    w5v_free(&x); w5v_free(&y);
    return rc;
}
/* the places where a and b differ, at most `most` */
static int vvr_places(W5Many *a, W5Many *b, const char *key, const char *pa, const char *pb, uint64_t most, WJBuf *out, char *err, size_t errlen) {
    VvdDelta d;
    int rc = vvd_delta(a, b, pa, pb, key, &d, err, errlen);
    if (rc) return rc;
    uint64_t put = 0;
    vu_s(out, "[");
    for (int side = 0; side < 2 && !rc; side++) {
        uint64_t *p, n;
        W5Many *s = side ? b : a;
        if (!s || !(side ? d.in : d.out)) continue;
        vvd_views(&d, side, &p, &n);
        for (uint64_t k = 0; k < n && (!most || put < most) && !rc; k++) {
            vu_f(out, "%s{\"sign\":\"%s\",\"row\":%llu,\"values\":{", put++ ? "," : "", side ? "+" : "-", VVD_U(p[k]));
            for (uint32_t c = 0; c < w5set_ncols(s) && !rc; c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl); if (c) vu_s(out, ","); vvr_qn(out, (const char *)nm, nl); vu_s(out, ":"); rc = vvr_cell(s, c, p[k], out, err, errlen); }
            vu_s(out, "}}");
        }
        free(p);
    }
    for (uint32_t c = 0; c < d.ncol && !rc; c++) {
        const VvdDCol *x = &d.col[c];
        uint32_t nl; const uint8_t *nm = w5set_col_name(b, c, &nl);
        for (uint64_t k = 0; k < x->n && (!most || put < most) && !rc; k++) {
            vu_f(out, "%s{\"sign\":\"~\",\"row\":%llu,\"row_before\":%llu,\"column\":", put++ ? "," : "", VVD_U(x->pb[k]), VVD_U(x->pa[k])); vvr_qn(out, (const char *)nm, nl);
            vu_s(out, ",\"before\":"); if ((rc = vvr_cell(a, x->ca, x->pa[k], out, err, errlen))) break;
            vu_s(out, ",\"after\":"); if ((rc = vvr_cell(b, x->cb, x->pb[k], out, err, errlen)) || (rc = vvr_edits(a, x->ca, x->pa[k], b, x->cb, x->pb[k], out, err, errlen))) break;
            vu_s(out, "}");
        }
    }
    vu_s(out, "]");
    vvd_delta_free(&d);
    return rc;
}
int vvr_compare(Vvr *v, uint64_t a, uint64_t b, const char *work, const char *database, const char *table, int rows, uint64_t most, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    if (v->kind == VVR_FILE) return vvf_compare(v, a, b, out, err, errlen);
    VvdChain x, y;
    VvdState to;
    char *path = NULL;
    memset(&y, 0, sizeof y);
    int rc = vvr_chain(v, a, &x, err, errlen);
    if (rc) return rc;
    if (b == VVR_NONE) {
        const int64_t r = vvr_branch_row(v, work, err, errlen);
        if (r < 0) rc = VU_E_NOTFOUND;
        else if (vvl_branches(v->p, NULL)[r].work == VVL_NONE) rc = vvr_chain(v, vvl_branches(v->p, NULL)[r].newest, &y, err, errlen);
        else if (!(rc = vvr_file(v, vvl_branches(v->p, NULL)[r].work, &path, err, errlen))) { const char *one = path; rc = vvd_chain_open(&one, 1, NULL, &y, err, errlen); }
    } else rc = vvr_chain(v, b, &y, err, errlen);
    if (!rc && (rc = vvd_make(&x, &y, NULL, NULL, NULL, 0, &to, err, errlen)) >= 0) {
        const int differs = rc != VVD_NOTHING;
        rc = VU_OK;
        vu_s(out, "{\"tables\":"); vvr_state_json(&to, vvd_top(&x), out);
        if (rows) {
            vu_s(out, ",\"rows\":[");
            uint32_t put = 0;
            for (uint32_t k = 0; k < to.n && !rc; k++) {
                const VvdTab *t = &to.t[k];
                if ((table && *table && strcmp(t->name, table)) || (database && *database && strcmp(t->db, database)) || t->parts || (t->how != VVD_CHANGED && t->how != VVD_NEW && !t->rows_out)) continue;
                W5Many *p = NULL, *q = NULL;
                const int64_t w = t->was_name ? vvd_tab_find(vvd_top(&x), t->was_db, t->was_name) : -1;
                char *key = vvd_key_of(t);
                if (w >= 0) rc = vvd_open_table(&x, (uint32_t)w, NULL, &p, NULL, err, errlen);
                if (!rc) rc = vvd_open_table(&y, k, NULL, &q, NULL, err, errlen);
                if (!rc) {
                    vu_s(out, put++ ? ",{\"database\":" : "{\"database\":"); vu_q(out, t->db); vu_s(out, ",\"table\":"); vu_q(out, t->name); vu_s(out, ",\"places\":");
                    rc = vvr_places(p, q, key, x.nf || x.d ? NULL : x.path, y.nf || y.d ? NULL : y.path, most, out, err, errlen);
                    vu_s(out, "}");
                }
                w5set_close(p); w5set_close(q); free(key);
            }
            vu_s(out, "]");
        }
        vu_s(out, "}");
        vvd_state_free(&to);
        if (!rc) rc = differs;
    }
    vvd_chain_free(&x); vvd_chain_free(&y); free(path);
    return rc;
}
int vvr_who(Vvr *v, uint64_t version, const char *database, const char *table, const char *column, uint64_t row, WJBuf *out, char *err, size_t errlen) {
    VVR_BEGIN(v);
    VvdChain c;
    int rc = vvr_chain(v, version, &c, err, errlen);
    if (rc) return rc;
    if (!column) { vvd_chain_free(&c); return vu_fail(err, errlen, VU_E_ARG, "which column?"); }
    int64_t t = vvr_table_of(vvd_top(&c), c.kind, database, table, err, errlen);
    W5Many *s = NULL;
    if (t < 0) rc = VU_E_NOTFOUND;
    else if (!(rc = vvd_open_table(&c, (uint32_t)t, NULL, &s, NULL, err, errlen)) && (!s || row >= w5set_rows(s))) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the table has no row %llu", VVD_U(row));
    int64_t col = s ? w5set_find_name(s, (const uint8_t *)column, (uint32_t)strlen(column)) : -1;
    if (!rc && col < 0) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the table has no column '%s'", column);
    WJBuf val = {0}, old = {0};
    uint64_t above = VVL_NONE;                                        /* its row in the version before that */
    if (!rc) rc = vvr_cell(s, (uint32_t)col, row, &val, err, errlen);
    for (int found = 0; !rc && !found;) {
        const VvlVersion x = *vvr_ver(v, version);
        const VvdTab *now = &vvd_top(&c)->t[t];
        if (x.parent == VVL_NONE || vvr_ver(v, x.parent)->flags & VVL_V_REMOVED) break;      /* it was there at the begin */
        VvdChain d;
        if ((rc = vvr_chain(v, x.parent, &d, err, errlen))) break;
        const int64_t w = vvd_was(vvd_top(&d), now);
        W5Many *p = NULL;
        VvdDelta e;
        memset(&e, 0, sizeof e);
        if (w >= 0) rc = vvd_open_table(&d, (uint32_t)w, NULL, &p, NULL, err, errlen);
        char *full = *now->db ? vvr_cat(now->db, ".", now->name) : v9_strdup(now->name), *key = vvd_key_of(now);
        if (rc) { }
        else if (!p) found = 1;
        else if (!vvr_touched(v, version, full) && w5set_rows(p) == w5set_rows(s)) col = w5set_find_name(p, (const uint8_t *)column, (uint32_t)strlen(column));
        else if (!(rc = vvd_delta(p, s, NULL, NULL, key, &e, err, errlen))) {
            uint64_t before = VVL_NONE;
            for (uint64_t k = 0; k < e.n; k++) if (row >= e.r[k].b && row - e.r[k].b < e.r[k].n) before = e.r[k].a + (row - e.r[k].b);
            const VvdDCol *q = &e.col[col];
            above = before;
            found = before == VVL_NONE || q->ca == VVL_NONE32;
            for (uint64_t k = 0; k < q->n && !found; k++) if (q->pb[k] == row) { found = 1; rc = vvr_cell(p, q->ca, before, &old, err, errlen); }
            if (!found) { row = before; col = q->ca; above = VVL_NONE; }
        }
        if (!rc && col < 0) found = 1;
        vvd_delta_free(&e); free(full); free(key);
        if (rc || found) { w5set_close(p); vvd_chain_free(&d); break; }
        w5set_close(s); s = p; t = w;
        vvd_chain_free(&c); c = d;
        version = x.parent;
    }
    if (!rc) {
        vu_f(out, "{\"version\":%llu,\"row\":%llu,\"value\":", VVD_U(version), VVD_U(row)); wjb_put(out, val.p, val.n);
        vu_s(out, ",\"before\":"); if (old.n) wjb_put(out, old.p, old.n); else vu_s(out, "null");
        if (above != VVL_NONE) vu_f(out, ",\"row_before\":%llu", VVD_U(above));
        vu_s(out, ",\"by\":"); vvr_version_json(v, vvr_ver(v, version), out); vu_s(out, "}}");
    }
    free(val.p); free(old.p);
    w5set_close(s);
    vvd_chain_free(&c);
    return rc;
}
#endif
