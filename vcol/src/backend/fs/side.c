/* side.c: what stands beside the tree: files with several names, extended attributes, older versions, tenants and what they use. Part of vcol.c.
 * SHARED FILES. When a file gets its second name, all but the name moves into a row of "shared" that takes over the id of the entry: so the number that programs see, its attributes and its versions
 *   stay what they were. It stays there when only one name is left; the row goes with the last one.
 * LISTS. All attributes of an entry are one row, and so are all versions of a file: one search, one row to write. check.h has their form.
 * A VERSION is a file of its own in "contents" that nothing but the list names. Its rows are copied, its blobs are not. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_side_part_of_vcol_c;
#else

#define FSX_VERSION 48u                                               /* bytes of a version in its list */
#define FSX_ATTRS_COUNT 4096u

/* ================================================================ the rules */

static int fsx_ask(int (*f)(const uint8_t *, uint64_t, char *, size_t), WJBuf *o, const char *what, uint64_t id, char *err, size_t errlen) {
    char why[300] = "";
    const int no = f(o->p, o->n, why, sizeof why);
    free(o->p);
    return no ? FST_BAD("file system: %s of %llu: %s", what, VU_U(id), why) : VU_OK;
}
static int fsx_shared_check(const FsShared *s, uint64_t next, char *err, size_t errlen) {
    const FsNode *x = &s->x;
#define ID(q) ((q) >= FST_FIRST && (q) < next)
    if (!ID(s->id) || !s->names || s->names > VFS_NAMES_MOST || s->tenant >= next || x->kind != VFS_FILE || x->marks & ~(uint32_t)(FS_OWN_GRANTS | FS_ATTRS | FS_VERSIONS) || (x->link && (!ID(x->link) || x->link == s->id))
        || x->size > VFS_SIZE_MOST || !x->link != !x->size || !vfs_perm_ok((int)x->mode, x->perm, VFS_FILE) || !x->owner || x->owner >= next || x->group >= next || x->policy >= next) return FST_BAD("file system: shared file %llu is damaged", VU_U(s->id));
#undef ID
    WJBuf o = {0};
    wjb_put(&o, "VFSH", 4); fst_put32(&o, 1); fst_put64(&o, next); fst_put64(&o, s->id); fst_put64(&o, s->names); fst_put64(&o, s->tenant); fst_put32(&o, x->mode); fst_put32(&o, x->marks);
    fst_put64(&o, x->link); fst_put64(&o, x->size); fst_put64(&o, (uint64_t)x->mtime); fst_put64(&o, x->perm); fst_put64(&o, x->owner); fst_put64(&o, x->group); fst_put64(&o, x->policy);
    return fsx_ask(vcol_safe_fs_shared, &o, "shared file", s->id, err, errlen);
}
static int fsx_check(int table, uint64_t id, const uint8_t *p, uint64_t n, uint64_t next, char *err, size_t errlen) {      /* a list */
    const int attrs = table == FST_ATTRIBUTES;
    const char *what = attrs ? "the attributes" : "the versions";
    if (n < 4 || (attrs ? n > VFS_ATTRS_MOST : n > 4ull + (uint64_t)VFS_VERSIONS_MOST * FSX_VERSION)) return FST_BAD("file system: %s of %llu are damaged", what, VU_U(id));
    const uint32_t m = fst_get32(p);
    uint64_t at = 4, last = 0;
    const uint8_t *before = NULL;
    uint32_t nbefore = 0;
    int bad = !m || (attrs ? m > FSX_ATTRS_COUNT : n != 4 + (uint64_t)m * FSX_VERSION);
    for (uint32_t k = 0; k < m && !bad; k++) {
        if (attrs) {
            if ((bad = n - at < 8)) break;
            const uint32_t a = fst_get32(p + at), b = fst_get32(p + at + 4);
            at += 8;
            if ((bad = !a || a > VFS_ATTR_NAME_MOST || b > VFS_ATTR_MOST || n - at < (uint64_t)a + b)) break;
            bad = memchr(p + at, 0, a) != NULL || (k && fsn_cmp((const char *)before, nbefore, (const char *)p + at, a) >= 0);
            before = p + at; nbefore = a; at += (uint64_t)a + b;
        } else {
            const uint64_t no = fst_get64(p + at), file = fst_get64(p + at + 8), size = fst_get64(p + at + 16);
            bad = no <= last || no > VFS_ID_MOST || file < FST_FIRST || file >= next || !size || size > VFS_SIZE_MOST || !fst_get64(p + at + 32) || fst_get64(p + at + 32) >= next;
            last = no; at += FSX_VERSION;
        }
    }
    if (bad || at != n) return FST_BAD("file system: %s of %llu are damaged", what, VU_U(id));
    WJBuf o = {0};
    wjb_put(&o, attrs ? "VFSA" : "VFSV", 4); fst_put32(&o, 1); fst_put64(&o, id); fst_put64(&o, next); wjb_put(&o, p, n);
    return fsx_ask(attrs ? vcol_safe_fs_attributes : vcol_safe_fs_versions, &o, what, id, err, errlen);
}

/* ================================================================ from the tables */

static int fsx_row(Vfs *v, int table, uint64_t id, FsRead *r, char *err, size_t errlen) {      /* the one row of this id; VU_E_CORRUPT: it is not there */
    int64_t row = -1;
    int rc = fst_read_begin(v, table, (1u << fst_ncols(table)) - 1, r, err, errlen);
    if (!rc) rc = fst_row_of(r->s, table, id, &row, err, errlen);
    if (!rc && row < 0) rc = FST_BAD("file system: row %llu of table '%s' is not there", VU_U(id), fst_tab[table].name);
    return rc ? rc : fst_read_rows(r, (uint64_t)row, 1, err, errlen);
}
static int fsx_shared(Vfs *v, uint64_t id, FsShared **out, char *err, size_t errlen) {
    FsShared *s = (FsShared *)fst_cache_get(&v->shared, id);
    if (s && s->gone) return FST_BAD("file system: shared file %llu was taken out and is still named", VU_U(id));
    if (!s) {
        FsRead r;
        int rc = fsx_row(v, FST_SHARED, id, &r, err, errlen);
        if (!rc) {
            s = (FsShared *)box_xcalloc(sizeof *s);
            s->id = fst_u(&r, FST_SH_ID, 0); s->names = fst_u(&r, FST_SH_NAMES, 0); s->tenant = fst_u(&r, FST_SH_TENANT, 0);
            FsNode *x = &s->x;
            const uint64_t mode = fst_u(&r, FST_SH_MODE, 0), marks = fst_u(&r, FST_SH_MARKS, 0);
            x->kind = VFS_FILE; x->parent = -1; x->key = s->id; x->link = fst_u(&r, FST_SH_LINK, 0); x->size = fst_u(&r, FST_SH_SIZE, 0); x->mtime = fst_i(&r, FST_SH_MTIME, 0);
            x->mode = mode > UINT32_MAX ? UINT32_MAX : (uint32_t)mode; x->marks = marks > UINT32_MAX ? UINT32_MAX : (uint32_t)marks;
            x->perm = fst_u(&r, FST_SH_PERM, 0); x->owner = fst_u(&r, FST_SH_OWNER, 0); x->group = fst_u(&r, FST_SH_GROUP, 0); x->policy = fst_u(&r, FST_SH_POLICY, 0);
            rc = s->id == id ? fsx_shared_check(s, v->was.s[FSS_NEXT], err, errlen) : FST_BAD("file system: shared file %llu is damaged", VU_U(id));
        }
        fst_read_drop(&r);
        if (rc) { free(s); return rc; }
        fst_cache_put(&v->shared, s);
    }
    *out = s;
    return VU_OK;
}
/* a node as it counts: that of a shared file with all that its row says. s NULL afterwards: it is not shared */
static int fsx_whole(Vfs *v, uint64_t tenant, FsNode *x, FsShared **s, char *err, size_t errlen) {
    *s = NULL;
    if (!(x->marks & FS_SHARED)) return VU_OK;
    const int rc = fsx_shared(v, x->link, s, err, errlen);
    if (rc) return rc;
    if ((*s)->tenant != tenant) return FST_BAD("file system: shared file %llu belongs to another tenant", VU_U((*s)->id));
    const FsNode *y = &(*s)->x;
    x->marks = (x->marks & FS_RAW_NAME) | y->marks;                   /* the mark FS_SHARED is gone: whoever changes something asks for s */
    x->key = (*s)->id; x->link = y->link; x->size = y->size; x->mtime = y->mtime; x->mode = y->mode; x->perm = y->perm; x->owner = y->owner; x->group = y->group; x->policy = y->policy;
    return VU_OK;
}
/* the list of an entry. The mark says whether there is one. make 1: an empty one when there is none; it must not stay empty */
static int fsx_side(Vfs *v, int table, uint64_t id, int make, FsSide **out, char *err, size_t errlen) {
    FsCache *c = fst_cache_of(v, table);
    FsSide *s = (FsSide *)fst_cache_get(c, id);
    if (s && s->gone) {
        if (!make) return FST_BAD("file system: the list of entry %llu was taken out and is still named", VU_U(id));
        s->gone = 0; s->dirty = 1; free(s->p); s->p = NULL; s->n = 0;
    }
    if (!s) {
        s = (FsSide *)box_xcalloc(sizeof *s);
        s->id = id;
        if (make) s->dirty = s->fresh = 1;
        else {
            FsRead r;
            int rc = fsx_row(v, table, id, &r, err, errlen);
            if (!rc) {
                const uint8_t *p = fst_b(&r, FST_SI_LIST, 0, &s->n);
                if (!p) s->n = 0;
                s->p = (uint8_t *)fst_dup(p, s->n);
                rc = fst_u(&r, FST_SI_ID, 0) == id ? fsx_check(table, id, s->p, s->n, v->was.s[FSS_NEXT], err, errlen) : FST_BAD("file system: a row of table '%s' is damaged", fst_tab[table].name);
            }
            fst_read_drop(&r);
            if (rc) { fst_thing_free(table, s); return rc; }
        }
        fst_cache_put(c, s);
    }
    *out = s;
    return VU_OK;
}
static void fsx_give(FsSide *s, WJBuf *o) { free(s->p); s->p = o->p; s->n = o->n; s->dirty = 1; memset(o, 0, sizeof *o); }

/* ================================================================ attributes. In a list: u32 how many, then u32 name_len, u32 value_len, name, value */

typedef struct { const uint8_t *name, *p; uint32_t len, n; uint64_t at, end; } FsAttr;
static int fsx_attr_next(const FsSide *s, uint64_t *at, FsAttr *a) {  /* *at 0: the first one. The list was checked -> 0: no more */
    if (!*at) *at = 4;
    if (!s->n || *at >= s->n) return 0;
    a->at = *at; a->len = fst_get32(s->p + *at); a->n = fst_get32(s->p + *at + 4); a->name = s->p + *at + 8; a->p = a->name + a->len;
    *at = a->end = a->at + 8 + a->len + a->n;
    return 1;
}
static int fsx_attr_find(const FsSide *s, const char *name, FsAttr *a) {      /* 0: not there; a->at, a->end: where it belongs */
    uint64_t at = 0, end = s->n ? s->n : 4;
    const size_t n = strlen(name);
    while (fsx_attr_next(s, &at, a)) {
        const int c = fsn_cmp((const char *)a->name, a->len, name, n);
        if (!c) return 1;
        if (c > 0) { a->end = a->at; return 0; }
    }
    a->at = a->end = end;
    return 0;
}
/* p NULL: it goes. *left: how many there are then; 0: the row is gone and the mark has to go */
static int fsx_attr_put(Vfs *v, uint64_t id, int there, const char *name, const uint8_t *p, uint64_t n, uint32_t *left, char *err, size_t errlen) {
    FsSide *s;
    FsAttr a;
    const uint32_t len = (uint32_t)strlen(name);
    if (!there && !p) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no attribute '%s'", name);
    int rc = fsx_side(v, FST_ATTRIBUTES, id, !there, &s, err, errlen);
    if (rc) return rc;
    const int found = fsx_attr_find(s, name, &a);
    if (!found && !p) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no attribute '%s'", name);
    const uint32_t many = (s->n ? fst_get32(s->p) : 0) + (p && !found) - (!p && found);
    *left = many;
    if (!many) { s->gone = 1; return VU_OK; }
    const uint64_t size = (s->n ? s->n : 4) - (a.end - a.at) + (p ? 8 + len + n : 0);
    if (many > FSX_ATTRS_COUNT || size > VFS_ATTRS_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "one entry has at most %u attributes, with %u bytes together", FSX_ATTRS_COUNT, VFS_ATTRS_MOST);
    WJBuf o = {0};
    fst_put32(&o, many);
    if (a.at > 4) wjb_put(&o, s->p + 4, a.at - 4);
    if (p) { fst_put32(&o, len); fst_put32(&o, (uint32_t)n); wjb_put(&o, name, len); if (n) wjb_put(&o, p, n); }
    if (s->n > a.end) wjb_put(&o, s->p + a.end, s->n - a.end);
    fsx_give(s, &o);
    return VU_OK;
}

/* ================================================================ tenants */

static int fsx_tenant(Vfs *v, uint64_t id, FsTenant **out, char *err, size_t errlen) {
    FsTenant *t = (FsTenant *)fst_cache_get(&v->tenant, id);
    if (t && t->gone) return FST_BAD("file system: tenant %llu was taken out and is still named", VU_U(id));
    if (!t) {
        FsRead r;
        uint64_t n = 0;
        int rc = fsx_row(v, FST_TENANTS, id, &r, err, errlen);
        if (!rc) {
            const uint8_t *p = fst_b(&r, FST_TE_NAME, 0, &n);
            const uint64_t home = fst_u(&r, FST_TE_HOME, 0);
            if (fst_u(&r, FST_TE_ID, 0) != id || !p || !fsn_name_ok((const char *)p, n) || home < FST_FIRST || home >= v->was.s[FSS_NEXT]) rc = FST_BAD("file system: tenant %llu is damaged", VU_U(id));
            else {
                t = (FsTenant *)box_xcalloc(sizeof *t);
                t->id = id; t->name = (char *)fst_dup(p, n); t->home = home; t->suspended = fst_u(&r, FST_TE_SUSPENDED, 0) != 0;
                t->bytes_most = fst_u(&r, FST_TE_BYTES_MOST, 0); t->entries_most = fst_u(&r, FST_TE_ENTRIES_MOST, 0); t->bytes = fst_u(&r, FST_TE_BYTES, 0); t->entries = fst_u(&r, FST_TE_ENTRIES, 0);
            }
        }
        fst_read_drop(&r);
        if (rc) return rc;
        fst_cache_put(&v->tenant, t);
    }
    *out = t;
    return VU_OK;
}
/* a tenant has more or fewer bytes and entries now. More than it may have: VU_E_FULL. What was too much before may always get less */
static int fsx_use(Vfs *v, uint64_t tenant, uint64_t bytes_was, uint64_t bytes_is, int entries, char *err, size_t errlen) {
    FsTenant *t;
    if (!tenant || (bytes_was == bytes_is && !entries)) return VU_OK;
    int rc = fsx_tenant(v, tenant, &t, err, errlen);
    if (rc) return rc;
    if (t->bytes < bytes_was || (entries < 0 && !t->entries)) return FST_BAD("file system: tenant '%s' has more than it says", t->name);
    const uint64_t bytes = t->bytes - bytes_was + bytes_is;           /* each is at most VFS_SIZE_MOST */
    if (bytes_is > bytes_was && t->bytes_most && bytes > t->bytes_most) return vu_fail(err, errlen, VU_E_FULL, "there is room for %llu bytes, and with this it would be %llu", VU_U(t->bytes_most), VU_U(bytes));
    if (bytes > VFS_ID_MOST) return vu_fail(err, errlen, VU_E_FULL, "file system: one tenant cannot have more bytes");
    if (entries > 0 && t->entries_most && t->entries >= t->entries_most) return vu_fail(err, errlen, VU_E_FULL, "there may be %llu files and folders, and so many there are", VU_U(t->entries_most));
    t->bytes = bytes; t->entries += (uint64_t)(int64_t)entries; t->dirty = 1;
    return VU_OK;
}

/* ================================================================ older versions. In a list: u32 how many, then u64 no, file, size, i64 mtime, u64 by, i64 saved */

static uint32_t fsx_versions_n(const FsSide *s) { return s->n ? fst_get32(s->p) : 0; }
static uint64_t fsx_version_get(const FsSide *s, uint32_t k, VfsVersion *x) {      /* -> its file */
    const uint8_t *p = s->p + 4 + (size_t)k * FSX_VERSION;
    x->no = fst_get64(p); x->size = fst_get64(p + 16); x->mtime = (int64_t)fst_get64(p + 24); x->by = fst_get64(p + 32); x->saved = (int64_t)fst_get64(p + 40);
    return fst_get64(p + 8);
}
/* versions a .. b - 1 go. Afterwards s->n 0: there are none, and the row is gone */
static int fsx_versions_drop(Vfs *v, FsSide *s, uint32_t a, uint32_t b, uint64_t tenant, char *err, size_t errlen) {
    const uint32_t n = fsx_versions_n(s);
    int rc = VU_OK;
    if (b > n) b = n;
    if (a >= b) return VU_OK;
    for (uint32_t k = a; k < b && !rc; k++) {
        VfsVersion x;
        FsRow *top;
        const uint64_t file = fsx_version_get(s, k, &x);
        if (!(rc = fsc_top(v, file, x.size, &top, err, errlen)) && !(rc = fsc_drop(v, top, err, errlen))) rc = fsx_use(v, tenant, x.size, 0, 0, err, errlen);
    }
    if (rc) return rc;
    WJBuf o = {0};
    if (n > b - a) {
        fst_put32(&o, n - (b - a));
        if (a) wjb_put(&o, s->p + 4, (uint64_t)a * FSX_VERSION);
        if (b < n) wjb_put(&o, s->p + 4 + (size_t)b * FSX_VERSION, (uint64_t)(n - b) * FSX_VERSION);
    } else s->gone = 1;
    fsx_give(s, &o);
    return VU_OK;
}
/* the bytes that file x has now are kept, before they change. force 0: only when the settings want it. *no: its number, 0: none was made. x->marks may change: the caller writes them back.
 * x is the whole node (fsx_whole) */
static int fsx_version_save(Vfs *v, FsNode *x, uint64_t tenant, int force, uint64_t *no, char *err, size_t errlen) {
    const uint64_t most = v->st.s[FSS_KEEP];
    const int64_t now = vu_now_ms();
    FsSide *s;
    FsRow *top, *copy;
    VfsVersion last = {0};
    *no = 0;
    if (!x->link || (!force && !most)) return VU_OK;
    int rc = fsx_side(v, FST_VERSIONS, x->key, !(x->marks & FS_VERSIONS), &s, err, errlen);
    if (rc) return rc;
    uint32_t n = fsx_versions_n(s);
    if (n) fsx_version_get(s, n - 1, &last);
    if (n && !force && last.by == v->user && now >= last.saved && (uint64_t)(now - last.saved) < v->st.s[FSS_GAP]) return VU_OK;      /* one run of small changes */
    const uint32_t room = most && !force ? (uint32_t)most : VFS_VERSIONS_MOST;
    if (n >= room) { if ((rc = fsx_versions_drop(v, s, 0, n - room + 1, tenant, err, errlen))) return rc; n = fsx_versions_n(s); s->gone = 0; }
    if ((rc = fsx_use(v, tenant, 0, x->size, 0, err, errlen)) || (rc = fsc_top(v, x->link, x->size, &top, err, errlen)) || (rc = fsc_copy(v, top, 0, &copy, err, errlen))) return rc;
    WJBuf o = {0};
    fst_put32(&o, n + 1);
    if (n) wjb_put(&o, s->p + 4, (uint64_t)n * FSX_VERSION);
    fst_put64(&o, last.no + 1); fst_put64(&o, copy->id); fst_put64(&o, x->size); fst_put64(&o, (uint64_t)x->mtime); fst_put64(&o, v->user); fst_put64(&o, (uint64_t)now);
    fsx_give(s, &o);
    x->marks |= FS_VERSIONS;
    *no = last.no + 1;
    return VU_OK;
}
static int fsx_version_find(Vfs *v, const FsNode *x, uint64_t no, FsSide **s, uint32_t *k, VfsVersion *out, uint64_t *file, char *err, size_t errlen) {
    if (x->marks & FS_VERSIONS) {
        const int rc = fsx_side(v, FST_VERSIONS, x->key, 0, s, err, errlen);
        if (rc) return rc;
        for (*k = 0; *k < fsx_versions_n(*s); ++*k) { *file = fsx_version_get(*s, *k, out); if (out->no == no) return VU_OK; }
    }
    return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no version %llu of this file", VU_U(no));
}
/* an entry goes for good: attributes, versions, bytes, and what hangs on it */
static int fsx_gone(Vfs *v, const FsNode *x, uint64_t tenant, char *err, size_t errlen) {
    FsSide *s;
    int rc = VU_OK;
    if (x->marks & FS_ATTRS && !(rc = fsx_side(v, FST_ATTRIBUTES, x->key, 0, &s, err, errlen))) s->gone = 1;
    if (!rc && x->marks & FS_VERSIONS && !(rc = fsx_side(v, FST_VERSIONS, x->key, 0, &s, err, errlen))) rc = fsx_versions_drop(v, s, 0, UINT32_MAX, tenant, err, errlen);
    if (!rc && x->kind == VFS_FILE && x->link) { FsRow *top; if (!(rc = fsc_top(v, x->link, x->size, &top, err, errlen)) && !(rc = fsc_drop(v, top, err, errlen))) rc = fsx_use(v, tenant, x->size, 0, 0, err, errlen); }
    if (!rc && x->kind == VFS_FILE && x->target_len) rc = fsx_use(v, tenant, x->size, 0, 0, err, errlen);      /* a small one: its bytes go with its node */
    return rc;
}
#endif
