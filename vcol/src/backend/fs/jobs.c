/* jobs.c: work on the stored bytes that changes no file: short blobs are joined, stretches that are the same in similar files are kept once, and a task that does this by itself. Part of vcol.c.
 * STEPS. What there is to do is found out as a reader, without keeping anybody from writing. Then come short changes, one after the other, each a commit of its own. In between files may have
 *   changed: a step looks at every row anew, and what is not as it was is left as it is. The old blobs stay until vfs_clean finds that nobody names them.
 * SAFE. A blob is only ever joined with those of the same tenant, and files are only compared with those of the same tenant. After a comparison the bytes of the file are read back and compared. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_jobs_part_of_vcol_c;
#else

#define FSJ_FILLS 8u                                                  /* new blobs in one step */
#define FSJ_SHORT 64u                                                 /* so many short blobs are joined even when they do not fill half of one */
#define FSJ_BATCH (32ull << 20)                                       /* bytes of files that are compared at once: they lie in memory */
#define FSJ_FILE_MOST (FSJ_BATCH / 2)                                 /* two of them always fit */

static int fsj_stop(const volatile int *stop) { return stop && *stop; }
static int fsj_row(Vfs *v, uint64_t id, FsRow **out, char *err, size_t errlen) {      /* *out NULL: it has gone since */
    int64_t row = 0;
    *out = (FsRow *)fst_cache_get(&v->row, id);
    if (*out) { if ((*out)->gone) *out = NULL; return VU_OK; }
    W5Many *s = NULL;
    int rc = fst_set(v, FST_CONTENTS, &s, err, errlen);
    if (rc || !s) return rc;
    if ((rc = fst_row_of(s, FST_CONTENTS, id, &row, err, errlen)) || row < 0) return rc;
    return fst_row(v, id, out, err, errlen);
}

/* ================================================================ short blobs */

typedef struct { uint64_t blob, off, len, row, tenant; } FsUse;       /* a piece of a file */
typedef struct { uint64_t blob, off, len, at; uint32_t raw; int used; } FsLive;      /* bytes of a blob that somebody names; at: where they are in the new one */
typedef struct { uint64_t a, b, tenant, bytes; uint32_t blobs; int waste; } FsFill;      /* live ranges a .. b - 1 become one blob. waste: one of them is less than half used */

static int fsj_use_cmp(const void *a, const void *b) {
    const FsUse *x = (const FsUse *)a, *y = (const FsUse *)b;
    if (x->tenant != y->tenant) return x->tenant < y->tenant ? -1 : 1;
    if (x->blob != y->blob) return x->blob < y->blob ? -1 : 1;
    if (x->off != y->off) return x->off < y->off ? -1 : 1;
    return (x->len > y->len) - (x->len < y->len);
}
static const FsLive *fsj_live(const FsLive *l, uint64_t n, uint64_t blob, uint64_t off, uint64_t len) {      /* the range that has all of these bytes, NULL: none */
    uint64_t lo = 0, hi = n;
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (l[m].blob < blob || (l[m].blob == blob && l[m].off <= off)) lo = m + 1; else hi = m; }
    if (!lo) return NULL;
    const FsLive *x = &l[lo - 1];
    return x->blob == blob && off - x->off < x->len && len <= x->len - (off - x->off) ? x : NULL;
}
typedef struct { FsUse *use; uint64_t nuse; FsLive *live; uint64_t nlive; FsFill *fill; uint64_t nfill; } FsPlan;
static void fsj_plan_free(FsPlan *p) { free(p->use); free(p->live); free(p->fill); memset(p, 0, sizeof *p); }
static int fsj_plan(Vfs *v, FsPlan *p, char *err, size_t errlen) {
    FsAll a;
    VfsReport rep;
    uint64_t cap = 0;
    memset(&a, 0, sizeof a); memset(&rep, 0, sizeof rep);
    a.o = &rep;
    int rc = fsk_check_tree(v, &a, err, errlen);
    for (uint64_t k = 0; k < a.row.n && !rc; k++) {
        FsRow *r;
        if (fst_full(v)) fst_forget(v);
        if ((rc = fst_row(v, a.row.p[k], &r, err, errlen)) || r->level) continue;
        if (p->nuse + r->n > cap) {
            cap = 2 * cap + r->n + 256;
            FsUse *q = (FsUse *)box_xmalloc((size_t)cap * sizeof *q);
            if (p->nuse) memcpy(q, p->use, (size_t)p->nuse * sizeof *q);
            free(p->use); p->use = q;
        }
        for (uint32_t i = 0; i < r->n; i++) if (r->p[i].kind == FS_BYTES) p->use[p->nuse++] = (FsUse){r->p[i].where, r->p[i].off, r->p[i].len, r->id, r->tenant};
    }
    fsk_all_free(&a);
    if (rc || !p->nuse) return rc;
    qsort(p->use, (size_t)p->nuse, sizeof *p->use, fsj_use_cmp);
    p->live = (FsLive *)box_xmalloc((size_t)p->nuse * sizeof *p->live);
    p->fill = (FsFill *)box_xmalloc((size_t)p->nuse * sizeof *p->fill);
    FsFill f = {0};
    int open = 0;
#define FSJ_DONE() do { if (open && (f.waste || (f.blobs > 1 && (f.bytes >= VFS_BLOB_MOST / 2 || f.blobs >= FSJ_SHORT)))) p->fill[p->nfill++] = f; else if (open) p->nlive = f.a; open = 0; } while (0)
    for (uint64_t k = 0, e; k < p->nuse && !rc; k = e) {              /* one blob after the other */
        const uint64_t id = p->use[k].blob, tenant = p->use[k].tenant;
        uint64_t bytes = 0, end = 0, n = 0;
        FsBlob *b;
        if (v->blob.n > FST_KEEP) fst_forget(v);
        if ((rc = fsc_blob(v, id, &b, err, errlen))) break;
        for (e = k; e < p->nuse && p->use[e].blob == id && p->use[e].tenant == tenant; e++) {
            const FsUse *u = &p->use[e];
            const uint64_t to = u->off + u->len;
            if (to <= end) continue;
            const uint64_t from = u->off > end ? u->off : end;
            bytes += to - from; end = to;
        }
        const int waste = bytes <= b->raw / 2;
        if (!waste && b->raw > VFS_BLOB_MOST / 2) continue;           /* it is as it should be */
        if (open && (f.tenant != tenant || f.bytes + bytes > VFS_BLOB_MOST)) FSJ_DONE();
        if (!open) { f = (FsFill){p->nlive, p->nlive, tenant, 0, 0, 0}; open = 1; }
        for (uint64_t i = k; i < e; i++) {
            const FsUse *u = &p->use[i];
            FsLive *z = n ? &p->live[p->nlive - 1] : NULL;
            if (z && u->off <= z->off + z->len) { if (u->off + u->len > z->off + z->len) z->len = u->off + u->len - z->off; continue; }
            p->live[p->nlive++] = (FsLive){id, u->off, u->len, 0, b->raw, 0};
            n++;
        }
        f.b = p->nlive; f.bytes += bytes; f.blobs++; f.waste |= waste;
    }
    if (!rc) FSJ_DONE();
#undef FSJ_DONE
    return rc;
}
/* one new blob instead of several. The ranges of a fill lie by blob and place, so its uses are one stretch as well */
static int fsj_fill(Vfs *v, FsPlan *p, const FsFill *f, VfsReport *o, char *err, size_t errlen) {
    FsLive *l = p->live + f->a;
    const uint64_t n = f->b - f->a;
    FsIds rows = {0};
    FsList list = {0};
    uint64_t lo = 0, hi = p->nuse, all = 0;
    uint8_t *buf = NULL;
    int rc = VU_OK;
    const FsUse first = {l[0].blob, 0, 0, 0, f->tenant};
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (fsj_use_cmp(&p->use[m], &first) < 0) lo = m + 1; else hi = m; }
    for (uint64_t k = lo; k < p->nuse && p->use[k].tenant == f->tenant && p->use[k].blob <= l[n - 1].blob; k++) if (fsj_live(l, n, p->use[k].blob, p->use[k].off, p->use[k].len)) fsk_ids_add(&rows, p->use[k].row);
    fsk_ids_once(&rows);
    for (uint64_t k = 0; k < rows.n && !rc; k++) {                    /* what is still used */
        FsRow *r;
        if ((rc = fsj_row(v, rows.p[k], &r, err, errlen)) || !r || r->level || r->tenant != f->tenant) continue;
        for (uint32_t i = 0; i < r->n; i++) if (r->p[i].kind == FS_BYTES) { const FsLive *x = fsj_live(l, n, r->p[i].where, r->p[i].off, r->p[i].len); if (x) l[x - l].used = 1; }
    }
    for (uint64_t k = 0; k < n && !rc; k++) if (l[k].used) { l[k].at = all; all += l[k].len; fsc_push(&list, (FsPiece){FS_BYTES, l[k].raw, l[k].blob, l[k].off, l[k].len}); }
    if (!rc && all) {
        FsBlob *b;
        FsRow r;
        memset(&r, 0, sizeof r);
        r.id = r.file = l[0].blob; r.size = all; r.p = list.p; r.n = list.n;      /* a file that only stands here, to read them one after the other */
        buf = (uint8_t *)box_xmalloc((size_t)all);
        if (!(rc = fsc_read(v, &r, 0, buf, all, err, errlen)) && !(rc = fsc_blob_new(v, 0, buf, (uint32_t)all, &b, err, errlen))) {
            for (uint64_t k = 0; k < rows.n && !rc; k++) {
                FsRow *z;
                FsList w = {0};
                int hit = 0;
                if ((rc = fsj_row(v, rows.p[k], &z, err, errlen)) || !z || z->level || z->tenant != f->tenant) continue;
                for (uint32_t i = 0; i < z->n; i++) {
                    FsPiece x = z->p[i];
                    const FsLive *q = x.kind == FS_BYTES ? fsj_live(l, n, x.where, x.off, x.len) : NULL;
                    if (q) { x.off = q->at + (x.off - q->off); x.where = b->id; x.raw = b->raw; hit = 1; }
                    fsc_push(&w, x);
                }
                if (hit) fsc_give(z, &w); else free(w.p);
            }
            o->joined += f->blobs; o->moved += all;
        }
    }
    free(buf); free(list.p); free(rows.p);
    return rc;
}
int vfs_join(Vfs *v, const volatile int *stop, VfsReport *out, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    FsPlan p;
    VfsReport rep;
    memset(&p, 0, sizeof p); memset(&rep, 0, sizeof rep);
    int rc = fsk_admin(v, 0, err, errlen);
    if (!rc) rc = fsj_plan(v, &p, err, errlen);
    rc = fsk_end(v, NULL, "fs.join", NULL, 0, rc, err, errlen);
    for (uint64_t k = 0; k < p.nfill && !rc && !fsj_stop(stop);) {
        VfsReport was = rep;
        rc = fsk_admin(v, 1, err, errlen);
        const int known = !rc && v->st.s[FSS_ALIKE] == v->st.s[FSS_BLOB];      /* everything was compared: then the joined bytes are not new, either */
        for (uint32_t q = 0; q < FSJ_FILLS && k < p.nfill && !rc; q++, k++) { fst_trim(v); rc = fsj_fill(v, &p, &p.fill[k], &rep, err, errlen); }
        if (!rc && known) v->st.s[FSS_ALIKE] = v->st.s[FSS_BLOB];
        rc = fsk_end(v, NULL, "fs.join", NULL, 0, rc, err, errlen);
        if (rc) rep = was;                                            /* that step did not happen */
    }
    fsj_plan_free(&p);
    if (out) *out = rep;
    return rc;
}

/* ================================================================ similar files */

typedef struct { uint64_t tenant, ext, size, file; int fresh; uint64_t mark; } FsSome;      /* mark: fsj_mark, 0: not looked at */
typedef struct { Vfs *v; FsSome *p; uint64_t n, cap; char *err; size_t errlen; } FsSomes;

static int fsj_newest(Vfs *v, const FsRow *r, uint64_t *most, char *err, size_t errlen) {      /* the largest number of a blob in it */
    for (uint32_t k = 0; k < r->n; k++) {
        FsRow *c;
        if (r->p[k].kind == FS_BYTES && r->p[k].where > *most) *most = r->p[k].where;
        if (r->p[k].kind != FS_ROW) continue;
        const int rc = fsc_down(v, r, &r->p[k], &c, err, errlen);
        if (rc || fsj_newest(v, c, most, err, errlen)) return rc ? rc : VU_E_CORRUPT;
    }
    return VU_OK;
}
static int fsj_some(void *who, const FsNode *x, uint64_t tenant) {
    FsSomes *l = (FsSomes *)who;
    FsRow *top;
    uint64_t most = 0;
    if (x->size < 2 * FSC_LEAST || x->size > FSJ_FILE_MOST) return VU_OK;
    int rc = fsc_top(l->v, x->link, x->size, &top, l->err, l->errlen);
    if (rc || (rc = fsj_newest(l->v, top, &most, l->err, l->errlen))) return rc;
    if (l->n == l->cap) {
        l->cap = l->cap ? 2 * l->cap : 1024;
        FsSome *q = (FsSome *)box_xmalloc((size_t)l->cap * sizeof *q);
        if (l->n) memcpy(q, l->p, (size_t)l->n * sizeof *q);
        free(l->p); l->p = q;
    }
    l->p[l->n++] = (FsSome){tenant, x->ext, x->size, x->link, most >= l->v->st.s[FSS_ALIKE], 0};
    return VU_OK;
}
static int fsj_some_cmp(const void *a, const void *b) {
    const FsSome *x = (const FsSome *)a, *y = (const FsSome *)b;
    if (x->tenant != y->tenant) return x->tenant < y->tenant ? -1 : 1;
    if (x->ext != y->ext) return x->ext < y->ext ? -1 : 1;
    if (x->size != y->size) return x->size < y->size ? -1 : 1;
    return (x->file > y->file) - (x->file < y->file);
}
/* ---- When the files with one extension do not fit into one comparison, those of the same size are not the ones to put together, but those with something in common. Each file is cut where its bytes say so
 * (the rolling number of the archive), each piece gets a number, and the smallest number is the mark of the file. Two files get the same mark as often as their pieces are the same: half of them the same,
 * the same mark in one of three pairs. A mark only says who is compared with whom. */
#define FSJ_CUT 0xFFF0000000000000ull                                 /* 12 bits: pieces of 4 KiB on the average */
#define FSJ_PIECE_LEAST 512u                                          /* shorter ones say little: zeros, headers */
static uint64_t fsj_mark(const uint8_t *p, uint64_t n) {
    uint64_t gear[256], end[256], num[256], least = UINT64_MAX;
    uint32_t c = 0;
    for (uint64_t k = 0; k < 256; k++) gear[k] = mix64(k + 1);
    for (uint64_t from = 0, base = 0; from < n;) {
        const uint64_t q = fk()->cut(gear, FSJ_CUT, p, from, n), to = q ? q : n;
        end[c++] = to - base;
        if (c == 256 || to == n) {
            fk()->hash(p + base, end, c, num);
            for (uint32_t k = 0; k < c; k++) if (end[k] - (k ? end[k - 1] : 0) >= FSJ_PIECE_LEAST && num[k] < least) least = num[k];
            base = to; c = 0;
        }
        from = to;
    }
    return least ? least : 1;
}
static int fsj_mark_cmp(const void *a, const void *b) {               /* files of one tenant and one extension */
    const FsSome *x = (const FsSome *)a, *y = (const FsSome *)b;
    if (x->mark != y->mark) return x->mark < y->mark ? -1 : 1;
    if (x->size != y->size) return x->size < y->size ? -1 : 1;
    return (x->file > y->file) - (x->file < y->file);
}
/* the marks of s[0 .. n - 1], some files at a time, each time as a reader */
static int fsj_marks(Vfs *v, FsSome *s, uint64_t n, const volatile int *stop, char *err, size_t errlen) {
    uint8_t *b = (uint8_t *)box_xmalloc(FSJ_FILE_MOST);
    int rc = VU_OK;
    for (uint64_t k = 0; k < n && !rc && !fsj_stop(stop);) {
        rc = fsk_admin(v, 0, err, errlen);
        for (uint64_t bytes = 0; k < n && !rc && bytes < FSJ_BATCH; k++) {
            FsRow *r;
            s[k].mark = UINT64_MAX;                                   /* one that has changed since: at the end, and left out later */
            if (!(rc = fsj_row(v, s[k].file, &r, err, errlen)) && r && r->id == r->file && r->tenant == s[k].tenant && r->size == s[k].size && !(rc = fsc_read(v, r, 0, b, r->size, err, errlen))) s[k].mark = fsj_mark(b, r->size);
            bytes += s[k].size;
        }
        rc = fsk_end(v, NULL, "fs.alike", NULL, 0, rc, err, errlen);
    }
    free(b);
    return rc;
}
static int fsj_same_list(const FsList *a, const FsList *b) {
    if (a->n != b->n) return 0;
    for (uint32_t k = 0; k < a->n; k++) if (a->p[k].kind != b->p[k].kind || a->p[k].where != b->p[k].where || a->p[k].off != b->p[k].off || a->p[k].len != b->p[k].len) return 0;
    return 1;
}
/* files s[0 .. n - 1], compared with each other */
static int fsj_compare(Vfs *v, const FsSome *s, uint32_t n, VfsReport *o, char *err, size_t errlen) {
    FsRow **top = (FsRow **)box_xcalloc((size_t)n * sizeof *top);
    VacBytes *in = (VacBytes *)box_xcalloc((size_t)n * sizeof *in);
    FsList *list = (FsList *)box_xcalloc((size_t)n * sizeof *list);
    uint64_t *more = (uint64_t *)box_xcalloc((size_t)n * 8), all = 0, at = 0, nfound = 0;
    VadPiece *found = NULL;
    uint8_t *buf = NULL;
    uint32_t m = 0;
    int rc = VU_OK;
    for (uint32_t k = 0; k < n && !rc; k++) {                         /* those that are as they were */
        FsRow *r;
        if (!(rc = fsj_row(v, s[k].file, &r, err, errlen)) && r && r->id == r->file && r->tenant == s[k].tenant && r->size == s[k].size) { top[m++] = r; all += r->size; }
    }
    if (rc || m < 2) goto out;
    buf = (uint8_t *)box_xmalloc((size_t)all);
    for (uint32_t k = 0; k < m && !rc; k++) { rc = fsc_read(v, top[k], 0, buf + at, top[k]->size, err, errlen); in[k].p = buf + at; in[k].n = top[k]->size; at += top[k]->size; }
    const VadOpt opt = {12, FSC_LEAST};
    if (rc || (rc = vad_find(in, m, &opt, 0, &found, &nfound, err, errlen))) goto out;
    for (uint64_t k = 0; k < nfound && !rc; k++) {                    /* all lists first: they name what the files have now */
        const VadPiece *x = &found[k];
        FsList mine = {0}, theirs = {0};
        if (!x->len) continue;
        if (x->in >= m || (x->of != VAC_NONE && x->of >= m)) { rc = vu_fail(err, errlen, VU_E_OTHER, "file system: a comparison names a file that is not there"); break; }
        rc = fsc_slice(v, top[x->in], x->off, x->len, &mine, err, errlen);
        if (!rc && x->of != VAC_NONE) rc = fsc_slice(v, top[x->of], x->at, x->len, &theirs, err, errlen);
        const int use = !rc && x->of != VAC_NONE && !fsj_same_list(&mine, &theirs);
        if (use) for (uint32_t i = 0; i < theirs.n; i++) { if (theirs.p[i].kind == FS_BYTES) more[x->in] += theirs.p[i].len; }
        const FsList *w = use ? &theirs : &mine;
        for (uint32_t i = 0; i < w->n && !rc; i++) fsc_push(&list[x->in], w->p[i]);
        free(mine.p); free(theirs.p);
    }
    for (uint32_t k = 0; k < m && !rc; k++) {
        FsRow *r = top[k];
        if (!more[k] || more[k] < r->size / 8 || list[k].n > 64 + r->size / FSC_DIFF_LEAST) continue;      /* too little, or it would be read slowly */
        if (fsc_list_sum(&list[k]) != r->size) { rc = vu_fail(err, errlen, VU_E_OTHER, "file system: a comparison has another length than the file"); break; }
        const uint64_t version = r->version, sum = r->sum;
        const int checked = r->checked;
        if ((rc = fsc_edit(v, r, 0, r->size, &list[k], err, errlen)) || (rc = fsc_is(v, r, in[k].p, err, errlen))) break;
        r->version = version; r->sum = sum; r->checked = checked;     /* its bytes are the same */
        o->alike++; o->shared += more[k];
    }
out:
    for (uint32_t k = 0; k < n; k++) free(list[k].p);
    free(top); free(in); free(list); free(more); free(found); free(buf);
    return rc;
}
int vfs_alike(Vfs *v, const volatile int *stop, VfsReport *out, char *err, size_t errlen) {
    VU_ERR;
    if (!v) return FST_ARG("no file system is open");
    VfsReport rep, seen;
    FsAll a;
    FsSomes l = {v, NULL, 0, 0, err, errlen};
    uint64_t upto = 0;
    int step = 0;
    memset(&rep, 0, sizeof rep); memset(&seen, 0, sizeof seen); memset(&a, 0, sizeof a);
    a.o = &seen; a.file = fsj_some; a.who = &l;
    int rc = fsk_admin(v, 0, err, errlen);
    if (!rc) { upto = v->st.s[FSS_BLOB]; if (upto != v->st.s[FSS_ALIKE]) rc = fsk_check_tree(v, &a, err, errlen); }      /* else nothing was written since the last time */
    rc = fsk_end(v, NULL, "fs.alike", NULL, 0, rc, err, errlen);
    fsk_all_free(&a);
    if (l.n) qsort(l.p, (size_t)l.n, sizeof *l.p, fsj_some_cmp);
    for (uint64_t k = 0, e; k < l.n && !rc && !fsj_stop(stop); k = e) {      /* groups that do not fit into one comparison */
        uint64_t bytes = 0;
        int fresh = 0;
        for (e = k; e < l.n && l.p[e].tenant == l.p[k].tenant && l.p[e].ext == l.p[k].ext; e++) { bytes += l.p[e].size; fresh |= l.p[e].fresh; }
        if (!fresh || (bytes <= FSJ_BATCH && e - k <= FST_KEEP / 2)) continue;
        if (!(rc = fsj_marks(v, l.p + k, e - k, stop, err, errlen))) qsort(l.p + k, (size_t)(e - k), sizeof *l.p, fsj_mark_cmp);
    }
    for (uint64_t k = 0, e; k < l.n && !rc && !(step = fsj_stop(stop)); k = e) {
        uint64_t bytes = 0;
        int fresh = 0;
        for (e = k; e < l.n && l.p[e].tenant == l.p[k].tenant && l.p[e].ext == l.p[k].ext && bytes + l.p[e].size <= FSJ_BATCH && e - k < FST_KEEP / 2; e++) { bytes += l.p[e].size; fresh |= l.p[e].fresh; }
        if (!fresh || e - k < 2) continue;
        const VfsReport was = rep;
        rc = fsk_admin(v, 1, err, errlen);
        if (!rc) rc = fsj_compare(v, l.p + k, (uint32_t)(e - k), &rep, err, errlen);
        rc = fsk_end(v, NULL, "fs.alike", NULL, 0, rc, err, errlen);
        if (rc) rep = was;
    }
    if (!rc && !step && upto) {
        rc = fsk_admin(v, 1, err, errlen);
        if (!rc && v->st.s[FSS_ALIKE] < upto) v->st.s[FSS_ALIKE] = upto;
        rc = fsk_end(v, NULL, "fs.alike", NULL, 0, rc, err, errlen);
    }
    free(l.p);
    if (out) *out = rep;
    return rc;
}

/* ================================================================ by itself */

struct VfsCaring {
    char *file; VfsCare c; WkTask *task;
    pthread_mutex_t mu;                                               /* for the rest */
    VfsReport last; uint64_t rounds; int rc; char why[300];
};
static void fsj_care_free(VfsCaring *c) { pthread_mutex_destroy(&c->mu); free(c->file); free(c); }
static int fsj_round(const VfsCaring *c, VfsReport *o, char *err, size_t errlen) {
    const volatile int *stop = wk_stop_flag();
    const VfsCare *w = &c->c;
    Vfs *v;
    VfsReport r;
    memset(o, 0, sizeof *o);
    int rc = vfs_open(c->file, NULL, &v, err, errlen);                /* open only while it works: between two rounds the file belongs to others */
    if (rc) return rc;
    if (w->alike && !wk_stopped() && !(rc = vfs_alike(v, stop, &r, err, errlen))) { o->alike = r.alike; o->shared = r.shared; }
    if (!rc && w->join && !wk_stopped() && !(rc = vfs_join(v, stop, &r, err, errlen))) { o->joined = r.joined; o->moved = r.moved; }
    for (int k = 0; k < 2 && !rc; k++) {
        if (!(k ? w->check : w->clean) || wk_stopped()) continue;
        r = *o;
        VfsReport now;
        if (!(rc = k ? vfs_check(v, 1, &now, err, errlen) : vfs_clean(v, &now, err, errlen))) { *o = now; o->alike = r.alike; o->shared = r.shared; o->joined = r.joined; o->moved = r.moved; }
    }
    char e[300] = "";
    const int z = vfs_close(v, e, sizeof e);
    return !rc && z ? vu_fail(err, errlen, z, "%s", e) : rc;
}
static int64_t fsj_care(void *ctx, char *err, size_t errlen) {
    VfsCaring *c = (VfsCaring *)ctx;
    int rc = VU_OK;
    while (!wk_stopped()) {
        VfsReport o;
        char e[300] = "";
        rc = fsj_round(c, &o, e, sizeof e);
        pthread_mutex_lock(&c->mu);
        c->last = o; c->rc = rc; c->rounds++; memcpy(c->why, e, sizeof c->why);
        pthread_mutex_unlock(&c->mu);
        if (!c->c.every_s) return rc ? vu_fail(err, errlen, rc, "%s", e) : VU_OK;
        const uint64_t until = sys_mono_ms() + (uint64_t)c->c.every_s * 1000;     /* one that failed is tried again then: the file may just have been busy */
        while (!wk_stopped() && sys_mono_ms() < until) wk_rest(250);
    }
    return rc;
}
int vfs_care_start(const char *file, const VfsCare *c, VfsCaring **out, char *err, size_t errlen) {
    VU_ERR;
    if (!file || !out) return FST_ARG("invalid argument");
    VfsCaring *x = (VfsCaring *)box_xcalloc(sizeof *x);
    if (c) x->c = *c;
    if (!x->c.alike && !x->c.join && !x->c.clean && !x->c.check) x->c.alike = x->c.join = x->c.clean = 1;
    x->file = (char *)fst_dup(file, strlen(file));
    pthread_mutex_init(&x->mu, NULL);
    WkJob j;
    memset(&j, 0, sizeof j);
    j.fn = fsj_care; j.ctx = x; j.flags = WK_WAITS | WK_BACK; j.priority = -6;
    *out = NULL;
    const int rc = wk_go(&j, &x->task, err, errlen);
    if (rc) { fsj_care_free(x); return rc; }
    *out = x;
    return VU_OK;
}
int vfs_care_state(VfsCaring *c, VfsReport *last, uint64_t *rounds, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return FST_ARG("invalid argument");
    pthread_mutex_lock(&c->mu);
    const int rc = c->rc;
    if (last) *last = c->last;
    if (rounds) *rounds = c->rounds;
    if (rc) vu_fail(err, errlen, rc, "%s", c->why);
    pthread_mutex_unlock(&c->mu);
    return rc;
}
int vfs_care_stop(VfsCaring *c, char *err, size_t errlen) {
    VU_ERR;
    if (!c) return VU_OK;
    wk_join(c->task);
    const int rc = c->rc;
    if (rc) vu_fail(err, errlen, rc, "%s", c->why);
    fsj_care_free(c);
    return rc;
}
#endif
