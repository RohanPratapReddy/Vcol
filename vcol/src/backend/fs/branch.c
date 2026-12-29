/* branch.c: one branch of the tree in memory: its rules, searching, putting in and taking out, and cutting and joining branches so that none is too large. Part of vcol.c.
 * ORDER. The nodes stand breadth first: first those directly in the folder of the branch, then the entries of each of them. So a parent stands before its entries, the entries of one folder
 *   lie side by side, and a name is found by halving. fsb_sort makes that order again after every change; it is also what finds a circle.
 * INDEX. When all nodes on top are of the kind VFS_BRANCH the branch is an index: each names a branch with a range of the entries, from its own name up to the next one. The first one also
 *   takes the names before its own. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_branch_part_of_vcol_c;
#else

#define FSB_JOIN (VFS_NODES_MOST / 4)                                 /* below this a branch looks for another one to go together with, */
#define FSB_ROOM (VFS_NODES_MOST / 4 * 3)                             /* when both have no more than this */
#define FSB_DEEP 64u                                                  /* indexes in each other; one with 1,024 nodes at each step needs 7 for all ids there are */

static void fsn_free(FsNode *n) { free(n->name); free(n->target); memset(n, 0, sizeof *n); }
static int fsn_cmp(const char *a, uint64_t na, const char *b, uint64_t nb) {
    const uint64_t m = na < nb ? na : nb;
    const int c = m ? memcmp(a, b, (size_t)m) : 0;
    return c ? c : na < nb ? -1 : na > nb;
}
static int fsn_name_ok(const char *p, uint64_t n) {
    if (!n || n > VFS_NAME_MOST || memchr(p, '/', (size_t)n) || memchr(p, 0, (size_t)n)) return 0;
    return !(p[0] == '.' && (n == 1 || (n == 2 && p[1] == '.')));
}
static int fsn_cmp_id(const void *a, const void *b) { uint64_t x, y; memcpy(&x, a, 8); memcpy(&y, b, 8); return x < y ? -1 : x > y; }

/* ================================================================ the rules */

static int fsb_check(const FsBranch *b, uint64_t next, char *err, size_t errlen) {
#define ID(x) ((x) >= FST_FIRST && (x) < next)
    if (!(b->id == FST_ROOT || ID(b->id)) || b->form > 1 || b->npath > VFS_DEEP_MOST || b->n > VFS_NODES_MOST) return FST_BAD("file system: branch %llu is damaged", VU_U(b->id));
    if (b->id == FST_ROOT ? b->form || b->npath : !b->form && !b->npath) return FST_BAD("file system: branch %llu says that it is somewhere else", VU_U(b->id));
    uint64_t *id = (uint64_t *)box_xmalloc(((size_t)b->npath + 2 * (size_t)b->n + 1) * 8), n = 0;
    uint32_t *deep = (uint32_t *)box_xmalloc((size_t)b->n * 4 + 4);
    int rc = VU_OK;
    const char *bad = NULL;
    uint32_t k = 0;
    id[n++] = b->id;
    for (uint32_t q = 0; q < b->npath; q++) { if (!ID(b->path[q])) bad = "a folder above it has an id that was never given"; id[n++] = b->path[q]; }
    const int index = b->n && b->node[0].kind == VFS_BRANCH;
    for (; k < b->n && !bad; k++) {
        const FsNode *x = &b->node[k];
        if (x->kind < VFS_FOLDER || x->kind > VFS_BRANCH) { bad = "unknown kind"; break; }
        if ((x->kind == VFS_BRANCH) != index) { bad = "an index with entries, or entries with an index"; break; }
        if (x->parent < -1 || x->parent >= (int64_t)k || (k && x->parent < x[-1].parent)) { bad = "the nodes are not in their order"; break; }
        if (x->parent >= 0 && (b->node[x->parent].kind != VFS_FOLDER || b->node[x->parent].link)) { bad = "entries below something that has none here"; break; }
        deep[k] = x->parent < 0 ? 1 : deep[x->parent] + 1;
        if (b->npath + deep[k] > VFS_DEEP_MOST) { bad = "too many folders in each other"; break; }
        if (!fsn_name_ok(x->name, x->name_len)) { bad = "a name that is not allowed"; break; }
        if (k && x->parent == x[-1].parent && fsn_cmp(x[-1].name, x[-1].name_len, x->name, x->name_len) >= 0) { bad = "the names do not rise"; break; }
        if (!ID(x->key)) { bad = "an id that was never given"; break; }
        id[n++] = x->key;
        if (index) {
            if (x->link != x->key || x->parent != -1 || x->ext || x->size || x->mtime || x->mode || x->perm || x->owner || x->group || x->policy || x->marks || x->target_len) { bad = "an index says more than it may"; break; }
            continue;
        }
        if (x->marks & ~(uint32_t)(FS_OWN_GRANTS | FS_RAW_NAME | FS_SHARED | FS_ATTRS | FS_VERSIONS) || !(x->marks & FS_RAW_NAME) != !!wj_utf8((const uint8_t *)x->name, x->name_len)) { bad = "wrong marks"; break; }
        if (x->marks & FS_SHARED) {                                   /* a file with several names: two of them may be in one branch */
            if (x->kind != VFS_FILE || !ID(x->link) || x->size || x->mtime || x->mode || x->perm || x->owner || x->group || x->policy || x->target_len || x->marks & ~(uint32_t)(FS_SHARED | FS_RAW_NAME) || x->ext >= next) { bad = "a name of a shared file says more than it may"; break; }
            continue;
        }
        if (x->marks & FS_VERSIONS && x->kind != VFS_FILE) { bad = "versions of something that is no file"; break; }
        if (x->link) { if (!ID(x->link)) { bad = "a number that was never given"; break; } id[n++] = x->link; }
        if (!vfs_perm_ok((int)x->mode, x->perm, (int)x->kind) || !x->owner || x->owner >= next || x->group >= next || x->policy >= next || x->ext >= next) { bad = "rights, owner or policy make no sense"; break; }
        if (x->kind == VFS_FILE && x->target_len) { if (x->link || x->size != x->target_len || x->size > VFS_SMALL_MOST) { bad = "bytes in the tree that cannot be"; break; } continue; }      /* the bytes of a small file stand here */
        if (x->kind == VFS_FILE ? x->size > VFS_SIZE_MOST || !x->link != !x->size : x->size || x->ext) { bad = "a size or an extension that cannot be"; break; }
        if (x->kind == VFS_LINK ? !x->target_len || x->target_len > VFS_TARGET_MOST || x->link || memchr(x->target, 0, x->target_len) != NULL : x->target_len != 0) { bad = "the target of a link is wrong"; break; }
    }
    if (bad) rc = FST_BAD("file system: branch %llu, node %u: %s", VU_U(b->id), k, bad);
    else {
        qsort(id, (size_t)n, 8, fsn_cmp_id);
        for (uint64_t q = 1; q < n && !rc; q++) if (id[q] == id[q - 1]) rc = FST_BAD("file system: branch %llu: id %llu is there twice", VU_U(b->id), VU_U(id[q]));
    }
    free(id); free(deep);
    return rc;
#undef ID
}

/* ================================================================ searching */

/* the entries of node `parent` (-1: those on top): *first .. *first + returned */
static uint32_t fsb_kids(const FsBranch *b, int32_t parent, uint32_t *first) {
    uint32_t at[2];
    for (int q = 0; q < 2; q++) {                                     /* the first node whose parent is not before `parent`, then not before the one after it */
        uint32_t lo = 0, hi = b->n;
        while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (b->node[m].parent < parent + q) lo = m + 1; else hi = m; }
        at[q] = lo;
    }
    *first = at[0];
    return at[1] - at[0];
}
static int64_t fsb_find(const FsBranch *b, int32_t parent, const char *name, uint64_t len) {      /* -1: not there */
    uint32_t lo, n = fsb_kids(b, parent, &lo), hi = lo + n;
    const uint32_t end = hi;
    while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (fsn_cmp(b->node[m].name, b->node[m].name_len, name, len) < 0) lo = m + 1; else hi = m; }
    return lo < end && !fsn_cmp(b->node[lo].name, b->node[lo].name_len, name, len) ? (int64_t)lo : -1;
}
static int fsb_index(const FsBranch *b) { return b->n && b->node[0].kind == VFS_BRANCH; }
static uint32_t fsb_range(const FsBranch *b, const char *name, uint64_t len) {      /* of an index: the last range that does not begin behind this name, or the first */
    uint32_t lo = 0, hi = b->n;
    while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (fsn_cmp(b->node[m].name, b->node[m].name_len, name, len) <= 0) lo = m + 1; else hi = m; }
    return lo ? lo - 1 : 0;
}

/* ================================================================ changing */

static int fsb_order(const void *a, const void *b, void *p) {
    const FsNode *n = (const FsNode *)p, *x = &n[*(const uint32_t *)a], *y = &n[*(const uint32_t *)b];
    return x->parent != y->parent ? (x->parent < y->parent ? -1 : 1) : fsn_cmp(x->name, x->name_len, y->name, y->name_len);
}
/* the order of the head of this file, whatever it was. The parents have to be numbers of nodes. -> VU_E_CORRUPT: there is a circle */
static int fsb_sort(FsBranch *b, char *err, size_t errlen) {
    const uint32_t n = b->n;
    uint32_t *by = (uint32_t *)box_xmalloc((size_t)n * 4 + 4), *first = (uint32_t *)box_xcalloc(((size_t)n + 2) * 4), *out = (uint32_t *)box_xmalloc((size_t)n * 4 + 4), done = 0;
    FsNode *q = (FsNode *)box_xmalloc(((size_t)n + 1) * sizeof *q);
    for (uint32_t k = 0; k < n; k++) { by[k] = k; first[b->node[k].parent + 2]++; }      /* first[p + 1]: where the entries of p begin in `by` */
    for (uint32_t k = 1; k < n + 2; k++) first[k] += first[k - 1];
    v9_qsort_r(by, n, 4, fsb_order, b->node);
    for (uint32_t k = first[0]; k < first[1]; k++) out[done++] = by[k];
    for (uint32_t k = 0; k < done; k++) for (uint32_t x = first[out[k] + 1]; x < first[out[k] + 2]; x++) out[done++] = by[x];
    int rc = VU_OK;
    if (done != n) rc = FST_BAD("file system: folders of branch %llu lie in a circle", VU_U(b->id));
    else {
        for (uint32_t k = 0; k < n; k++) by[out[k]] = k;              /* old place -> new place */
        for (uint32_t k = 0; k < n; k++) { q[k] = b->node[out[k]]; if (q[k].parent >= 0) q[k].parent = (int32_t)by[q[k].parent]; }
        free(b->node);
        b->node = q; b->cap = n + 1; q = NULL;
    }
    free(by); free(first); free(out); free(q);
    return rc;
}
static void fsb_append(FsBranch *b, const FsNode *x) {                /* x belongs to b afterwards. Then fsb_sort */
    if (b->n == b->cap) {
        const uint32_t cap = b->cap ? 2 * b->cap : 16;
        FsNode *q = (FsNode *)box_xmalloc((size_t)cap * sizeof *q);
        if (b->n) memcpy(q, b->node, (size_t)b->n * sizeof *q);
        free(b->node); b->node = q; b->cap = cap;
    }
    b->node[b->n++] = *x; b->dirty = 1;
}
/* the marked nodes go from b to `to`, below node `under` there (-1: on top); to NULL: they are gone. With a node all below it has to be marked. The marks are those before the call */
static int fsb_take(FsBranch *b, const uint8_t *mark, FsBranch *to, int32_t under, char *err, size_t errlen) {
    int32_t *now = (int32_t *)box_xmalloc((size_t)b->n * 4 + 4);
    uint32_t left = 0;
    for (uint32_t k = 0; k < b->n; k++) {
        FsNode x = b->node[k];
        const int32_t p = x.parent;
        if (!mark[k]) { if (p >= 0) x.parent = now[p]; now[k] = (int32_t)left; b->node[left++] = x; continue; }
        if (!to) { fsn_free(&x); continue; }
        x.parent = p >= 0 && mark[p] ? now[p] : under;
        now[k] = (int32_t)to->n;
        fsb_append(to, &x);
    }
    free(now);
    b->n = left; b->dirty = 1;
    const int rc = fsb_sort(b, err, errlen);
    return rc || !to ? rc : fsb_sort(to, err, errlen);
}
static void fsb_mark_below(const FsBranch *b, uint8_t *mark) { for (uint32_t k = 0; k < b->n; k++) if (b->node[k].parent >= 0 && mark[b->node[k].parent]) mark[k] = 1; }      /* a parent stands before its entries */
static int fsb_take_all(FsBranch *b, FsBranch *to, int32_t under, char *err, size_t errlen) {
    uint8_t *mark = (uint8_t *)box_xmalloc((size_t)b->n + 1);
    memset(mark, 1, (size_t)b->n + 1);
    const int rc = fsb_take(b, mark, to, under, err, errlen);
    free(mark);
    return rc;
}
static void fsb_name_range(FsBranch *in, const FsBranch *range, const FsNode *first) {      /* a node for a range, with this first name. Then fsb_sort */
    FsNode x;
    memset(&x, 0, sizeof x);
    x.kind = VFS_BRANCH; x.parent = -1; x.key = x.link = range->id; x.name = (char *)fst_dup(first->name, first->name_len); x.name_len = first->name_len;
    fsb_append(in, &x);
}
static int64_t fsb_named(const FsBranch *b, uint64_t link) {          /* the node that names a branch */
    for (uint32_t k = 0; k < b->n; k++) if (b->node[k].link == link && (b->node[k].kind == VFS_BRANCH || b->node[k].kind == VFS_FOLDER)) return k;
    return -1;
}
/* the ids of the folders above the entries of node `at` (-1: of the branch itself) -> how many; out: room for npath + n */
static uint32_t fsb_path(const FsBranch *b, int64_t at, uint64_t *out) {
    uint32_t deep = 0;
    for (int64_t k = at; k >= 0; k = b->node[k].parent) deep++;
    if (b->npath) memcpy(out, b->path, (size_t)b->npath * 8);
    uint32_t q = b->npath + deep;
    for (int64_t k = at; k >= 0; k = b->node[k].parent) out[--q] = b->node[k].key;
    return b->npath + deep;
}

/* ================================================================ cutting and joining. via: the branches from the top to the one that was changed, each named by the one before it */

static int fsb_cut(Vfs *v, FsBranch *b, FsBranch *above, char *err, size_t errlen) {      /* one cut */
    const uint32_t n = b->n;
    uint32_t *below = (uint32_t *)box_xcalloc((size_t)n * 4), best = 0, nbest = 0, first, roots;
    uint8_t *mark = (uint8_t *)box_xcalloc(n);
    uint64_t *path = (uint64_t *)box_xmalloc(((size_t)b->npath + n) * 8);
    FsBranch *o = NULL, *l = NULL;
    int rc;
    for (uint32_t k = n; k-- > 0;) if (b->node[k].parent >= 0) below[b->node[k].parent] += below[k] + 1;
    for (uint32_t k = 0; k < n; k++) if (below[k] > nbest) { best = k; nbest = below[k]; }
    if (nbest >= n / 4) {                                             /* a large folder gets a branch of its own */
        const uint32_t np = fsb_path(b, best, path);
        if ((rc = fst_branch_new(v, 0, b->tenant, path, np, &o, err, errlen))) goto out;
        b->node[best].link = o->id;
        mark[best] = 1; fsb_mark_below(b, mark); mark[best] = 0;
        for (uint32_t k = 0; k < n; k++) if (mark[k] && b->node[k].parent == (int32_t)best) b->node[k].parent = -1;      /* the folder itself stays */
        rc = fsb_take(b, mark, o, -1, err, errlen);
        goto out;
    }
    roots = fsb_kids(b, -1, &first);                                  /* many small ones: cut by name. None of them has a quarter of the nodes, so there are more than two */
    uint32_t r = 0;
    for (uint32_t sum = 0; r + 1 < roots && (!r || sum < n / 2); r++) sum += below[r] + 1;
    for (uint32_t k = r; k < roots; k++) mark[k] = 1;
    fsb_mark_below(b, mark);
    if ((rc = fst_branch_new(v, 1, b->tenant, b->path, b->npath, &o, err, errlen))) goto out;
    if (above) {
        const int64_t me = fsb_named(above, b->id);
        if (me < 0) { rc = FST_BAD("file system: branch %llu is not named where it should be", VU_U(b->id)); goto out; }
        FsNode *x = &above->node[me];
        if (fsn_cmp(b->node[r].name, b->node[r].name_len, x->name, x->name_len) <= 0) {      /* the first range also has the names before its own: now its own has to be right */
            free(x->name);
            x->name = (char *)fst_dup(b->node[0].name, b->node[0].name_len); x->name_len = b->node[0].name_len;
        }
        fsb_name_range(above, o, &b->node[r]);
        if (!(rc = fsb_take(b, mark, o, -1, err, errlen))) rc = fsb_sort(above, err, errlen);
        goto out;
    }
    if ((rc = fst_branch_new(v, 1, b->tenant, b->path, b->npath, &l, err, errlen)) || (rc = fsb_take(b, mark, o, -1, err, errlen)) || (rc = fsb_take_all(b, l, -1, err, errlen))) goto out;
    fsb_name_range(b, l, &l->node[0]);
    fsb_name_range(b, o, &o->node[0]);
    rc = fsb_sort(b, err, errlen);
out:
    free(below); free(mark); free(path);
    return rc;
}
static int fsb_fit(Vfs *v, const uint64_t *via, uint32_t nvia, char *err, size_t errlen) {      /* cuts until every branch is small enough */
    int rc = VU_OK;
    const uint64_t from = v->st.s[FSS_NEXT];
    for (uint32_t k = nvia; k-- > 0 && !rc;) {
        FsBranch *b, *above = NULL;
        rc = fst_branch(v, via[k], &b, err, errlen);
        if (!rc && b->form && k) rc = fst_branch(v, via[k - 1], &above, err, errlen);
        while (!rc && b->n > VFS_NODES_MOST) rc = fsb_cut(v, b, above, err, errlen);
    }
    for (uint64_t id = from; id < v->st.s[FSS_NEXT] && !rc; id++) {   /* the new ones: too large only when something large was moved into a branch */
        FsBranch *b = (FsBranch *)fst_cache_get(&v->branch, id);
        if (b && b->n > VFS_NODES_MOST) rc = fsb_fit(v, &id, 1, err, errlen);      /* a range becomes an index of its own then */
    }
    return rc;
}
static int fsb_join(Vfs *v, const uint64_t *via, uint32_t nvia, char *err, size_t errlen) {      /* after something was taken out */
    for (uint32_t k = nvia; k-- > 0;) {
        FsBranch *b, *up, *o;
        int rc = fst_branch(v, via[k], &b, err, errlen);
        while (!rc && b->n == 1 && fsb_index(b)) {                    /* an index of one range: it takes the entries itself */
            if ((rc = fst_branch(v, b->node[0].link, &o, err, errlen))) break;
            fsn_free(&b->node[0]); b->n = 0; b->dirty = 1;
            rc = fsb_take_all(o, b, -1, err, errlen);
            o->gone = 1;
        }
        if (rc || !k || b->n >= FSB_JOIN) return rc;
        if ((rc = fst_branch(v, via[k - 1], &up, err, errlen))) return rc;
        const int64_t me = fsb_named(up, b->id);
        if (me < 0) return VU_OK;                                     /* the same change has cut `up`: b stays small until the next time */
        if (!b->form) {                                               /* the entries go back to their folder */
            if (fsb_index(b) || up->n + b->n > FSB_ROOM || b->tenant != up->tenant) return VU_OK;      /* the folder of a tenant always has a branch of its own: that says whose it is */
            up->node[me].link = 0;
            if ((rc = fsb_take_all(b, up, (int32_t)me, err, errlen))) return rc;
            b->gone = 1;
            continue;
        }
        if (up->n < 2) continue;                                      /* `up` takes them, one step further */
        const uint32_t right = me + 1 < (int64_t)up->n ? (uint32_t)me + 1 : (uint32_t)me;      /* the right one of the two goes into the left one */
        FsBranch *l, *r;
        if ((rc = fst_branch(v, up->node[right - 1].link, &l, err, errlen)) || (rc = fst_branch(v, up->node[right].link, &r, err, errlen))) return rc;
        if (l->n + r->n > FSB_ROOM || (l->n && r->n && fsb_index(l) != fsb_index(r))) return VU_OK;      /* an empty one always fits */
        if (fsb_index(r)) {                                           /* its first range may have names before its own. It is not the first one afterwards, so it gets the name of r */
            free(r->node[0].name);
            r->node[0].name = (char *)fst_dup(up->node[right].name, up->node[right].name_len); r->node[0].name_len = up->node[right].name_len;
        }
        if ((rc = fsb_take_all(r, l, -1, err, errlen))) return rc;
        r->gone = 1;
        fsn_free(&up->node[right]);
        memmove(&up->node[right], &up->node[right + 1], (size_t)(up->n - right - 1) * sizeof *up->node);
        up->n--; up->dirty = 1;
    }
    return VU_OK;
}

/* ================================================================ steps from folder to folder */

typedef struct { uint64_t *via; uint32_t nvia, cap; FsBranch *b; int64_t at; } FsPlace;      /* node `at` of b, which is the last of via. at -1: the top folder "/" */
static void fsw_free(FsPlace *p) { free(p->via); memset(p, 0, sizeof *p); }
static void fsw_via(FsPlace *p, uint64_t id) {
    if (p->nvia == p->cap) {
        const uint32_t cap = p->cap ? 2 * p->cap : 16;
        uint64_t *q = (uint64_t *)box_xmalloc((size_t)cap * 8);
        if (p->nvia) memcpy(q, p->via, (size_t)p->nvia * 8);
        free(p->via); p->via = q; p->cap = cap;
    }
    p->via[p->nvia++] = id;
}
/* a branch that was named: it has to be what the name says. low, high: between which names its entries lie, NULL: open */
static int fsw_branch(Vfs *v, uint64_t id, uint32_t form, const uint64_t *path, uint32_t npath, const FsNode *low, const FsNode *high, FsBranch **out, char *err, size_t errlen) {
    FsBranch *b;
    int rc = fst_branch(v, id, &b, err, errlen);
    if (rc) return rc;
    if (b->form != form || b->npath != npath || (npath && memcmp(b->path, path, (size_t)npath * 8))) return FST_BAD("file system: branch %llu is not where it says it is", VU_U(id));
    if (!b->seen) {
        if ((low || high) && b->n) {
            uint32_t first;
            const uint32_t n = fsb_kids(b, -1, &first);
            const FsNode *a = &b->node[first], *z = &b->node[first + n - 1];
            if ((low && fsn_cmp(a->name, a->name_len, low->name, low->name_len) < 0) || (high && fsn_cmp(z->name, z->name_len, high->name, high->name_len) >= 0)) return FST_BAD("file system: branch %llu has names of another range", VU_U(id));
            rc = fst_branch_look(b, v->st.s[FSS_NEXT], low ? low->name : NULL, low ? low->name_len : 0, high ? high->name : NULL, high ? high->name_len : 0, 0, err, errlen);
            if (rc) return rc;
        }
        b->seen = 1;
    }
    *out = b;
    return VU_OK;
}
/* p is a folder, path the ids of the folders down to it, it included. Afterwards p->b is the branch where its entry of this name is or belongs, *under the node it stands below there */
static int fsw_enter(Vfs *v, FsPlace *p, const uint64_t *path, uint32_t npath, const char *name, uint64_t len, int32_t *under, char *err, size_t errlen) {
    const uint64_t link = p->at < 0 ? FST_ROOT : p->b->node[p->at].link;
    if (!link) { *under = (int32_t)p->at; return VU_OK; }
    const FsNode *low = NULL, *high = NULL;
    FsBranch *b;
    int rc = fsw_branch(v, link, 0, path, npath, NULL, NULL, &b, err, errlen);
    if (rc) return rc;
    fsw_via(p, b->id);
    for (uint32_t deep = 0; fsb_index(b); deep++) {
        if (deep == FSB_DEEP) return FST_BAD("file system: the ranges of branch %llu lie in a circle", VU_U(link));
        const uint32_t k = fsb_range(b, name, len);
        if (k) low = &b->node[k];
        if (k + 1 < b->n) high = &b->node[k + 1];
        if ((rc = fsw_branch(v, b->node[k].link, 1, path, npath, low, high, &b, err, errlen))) return rc;
        fsw_via(p, b->id);
    }
    p->b = b; *under = -1;
    return VU_OK;
}
/* all branches below the marked nodes of b lie behind other folders now: their paths begin with `path` instead of the first `was` ids */
static int fsw_repath(Vfs *v, const FsBranch *b, const uint8_t *mark, uint32_t was, const uint64_t *path, uint32_t npath, char *err, size_t errlen) {
    uint64_t *todo = NULL;
    uint32_t n = 0, cap = 0;
    int rc = VU_OK;
    const FsBranch *x = b;
    for (;;) {
        for (uint32_t k = 0; k < x->n; k++) {
            if ((x == b && !mark[k]) || (x->node[k].kind != VFS_FOLDER && x->node[k].kind != VFS_BRANCH) || !x->node[k].link) continue;
            if (n == cap) { cap = cap ? 2 * cap : 64; uint64_t *q = (uint64_t *)box_xmalloc((size_t)cap * 8); if (n) memcpy(q, todo, (size_t)n * 8); free(todo); todo = q; }
            todo[n++] = x->node[k].link;
        }
        if (!n || rc) break;
        FsBranch *y;
        if ((rc = fst_branch(v, todo[--n], &y, err, errlen))) break;
        if (y->npath <= was) { rc = FST_BAD("file system: branch %llu is not where it says it is", VU_U(y->id)); break; }
        const uint32_t rest = y->npath - was;
        if (npath + rest > VFS_DEEP_MOST) { rc = vu_fail(err, errlen, VU_E_LIMIT, "there would be more than %u folders in each other", VFS_DEEP_MOST); break; }
        uint64_t *q = (uint64_t *)box_xmalloc(((size_t)npath + rest) * 8);
        if (npath) memcpy(q, path, (size_t)npath * 8);
        memcpy(q + npath, y->path + was, (size_t)rest * 8);
        free(y->path); y->path = q; y->npath = npath + rest; y->dirty = 1;
        x = y;
    }
    free(todo);
    return rc;
}
#endif
