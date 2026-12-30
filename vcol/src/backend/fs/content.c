/* content.c: the bytes of files: blobs and the pieces that name them. Part of vcol.c.
 * A blob has up to 16 MiB, packed in frames of 128 KiB, each by itself, so a small read unpacks one frame. A frame that zstd makes no smaller is kept as it is. A blob is never changed:
 *   writing into a file adds a blob with the new bytes, and the pieces around them name parts of the old ones.
 * The pieces of a file are a tree of rows: the row on top has the number of the file, level 0 has the pieces themselves, each level above it rows and their lengths. So a place in a file is
 *   found in a few steps, and a change writes one row of each level.
 * Frames that are all zeros are not stored. Same files are found by size and SHA-256 and then compared byte by byte; the second one names the same blobs, never the first file.
 * DIFFERENCES. When a file gets all its bytes anew, they are compared with the old ones: what is the same at the begin and at the end, and in between the stretches that the cutting of the archive finds
 *   (utils/archive/algo/dedup.c). Those stretches name the old blobs, only the rest is stored. So a difference never refers to a difference, and reading takes the same steps as before. */
#ifndef VCOL_UTILS_INSIDE
typedef int vfs_content_part_of_vcol_c;
#else

#define FSC_CHUNK (1u << 20)

/* ================================================================ the rules */

static uint64_t fsc_key(const uint8_t check[32]) { const uint64_t x = fst_get64(check) & (VFS_ID_MOST - 1); return x ? x : 1; }      /* 0: no checksum */
static int fsc_check(const FsRow *r, uint64_t next, uint64_t blob, char *err, size_t errlen) {
#define ID(x) ((x) >= FST_FIRST && (x) < next)
    const int top = r->id == r->file;
    if (!ID(r->id) || !ID(r->file) || r->level > VFS_LEVELS_MOST || r->n > VFS_NODES_MOST || r->size > VFS_SIZE_MOST) return FST_BAD("file system: pieces %llu are damaged", VU_U(r->id));
    if (!top && (r->size || r->version || r->checked)) return FST_BAD("file system: pieces %llu say what only the first row of a file may say", VU_U(r->id));
    if (r->checked ? r->sum != fsc_key(r->check) : r->sum != 0) return FST_BAD("file system: the checksum of pieces %llu makes no sense", VU_U(r->id));
    if (r->level && !r->n) return FST_BAD("file system: pieces %llu name no rows", VU_U(r->id));
    uint64_t sum = 0, *id = (uint64_t *)box_xmalloc(((size_t)r->n + 1) * 8), n = 0;
    const char *bad = NULL;
    uint32_t k = 0;
    for (; k < r->n; k++) {
        const FsPiece *x = &r->p[k];
        if (!x->len || x->len > VFS_SIZE_MOST - sum) { bad = "its length cannot be"; break; }
        sum += x->len;
        if (r->level ? x->kind != FS_ROW : x->kind != FS_BYTES && x->kind != FS_ZEROS) { bad = "a kind that does not belong here"; break; }
        if (x->kind == FS_BYTES && (!x->where || x->where >= blob || !x->raw || x->raw > VFS_BLOB_MOST || x->off >= x->raw || x->len > x->raw - x->off)) { bad = "it is not inside its blob"; break; }
        if (x->kind != FS_BYTES && (x->off || x->raw)) { bad = "it says more than it may"; break; }
        if (x->kind == FS_ZEROS && x->where) { bad = "it says more than it may"; break; }
        if (x->kind == FS_ROW) { if (!ID(x->where) || x->where == r->file || x->where == r->id) { bad = "a row that cannot be"; break; } id[n++] = x->where; }
    }
    int rc = bad ? FST_BAD("file system: pieces %llu, piece %u: %s", VU_U(r->id), k, bad) : VU_OK;
    if (!rc && top && sum != r->size) rc = FST_BAD("file system: file %llu has %llu bytes and says %llu", VU_U(r->id), VU_U(sum), VU_U(r->size));
    qsort(id, (size_t)n, 8, fsn_cmp_id);
    for (uint64_t q = 1; q < n && !rc; q++) if (id[q] == id[q - 1]) rc = FST_BAD("file system: pieces %llu name row %llu twice", VU_U(r->id), VU_U(id[q]));
    free(id);
    return rc;
#undef ID
}
static uint64_t fsc_sum(const FsRow *r) { uint64_t s = 0; for (uint32_t k = 0; k < r->n; k++) s += r->p[k].len; return s; }
/* the row that piece x of r names */
static int fsc_down(Vfs *v, const FsRow *r, const FsPiece *x, FsRow **out, char *err, size_t errlen) {
    FsRow *c;
    const int rc = fst_row(v, x->where, &c, err, errlen);
    if (rc) return rc;
    if (c->file != r->file || c->id == c->file || c->level + 1 != r->level || fsc_sum(c) != x->len) return FST_BAD("file system: pieces %llu do not belong to pieces %llu", VU_U(c->id), VU_U(r->id));
    *out = c;
    return VU_OK;
}
static int fsc_top(Vfs *v, uint64_t file, uint64_t size, FsRow **out, char *err, size_t errlen) {      /* size: as the tree of folders says */
    FsRow *r = NULL;
    const int rc = fst_row(v, file, &r, err, errlen);
    if (rc) return rc;
    if (r->file != r->id || r->size != size) return FST_BAD("file system: file %llu is not what its folder says", VU_U(file));
    *out = r;
    return VU_OK;
}

/* ================================================================ blobs */

static uint32_t fsc_frames(uint32_t raw) { return (raw + VFS_FRAME - 1) / VFS_FRAME; }
static uint32_t fsc_frame_raw(uint32_t raw, uint32_t no) { const uint32_t a = no * VFS_FRAME; return raw - a < VFS_FRAME ? raw - a : VFS_FRAME; }
static int fsc_blob(Vfs *v, uint64_t id, FsBlob **out, char *err, size_t errlen) {      /* what is known of a blob, without its bytes */
    FsBlob *b = (FsBlob *)fst_cache_get(&v->blob, id);
    if (b) { *out = b; return VU_OK; }
    FsRead r;
    int64_t row;
    int rc = fst_read_begin(v, FST_BLOBS, (1u << FST_BL_FRAMES << 1) - 1, &r, err, errlen);
    if (!rc) rc = fst_row_of(r.s, FST_BLOBS, id, &row, err, errlen);
    if (!rc && row < 0) rc = FST_BAD("file system: blob %llu is not there", VU_U(id));
    if (!rc) rc = fst_read_rows(&r, (uint64_t)row, 1, err, errlen);
    if (!rc) {
        uint64_t n, at = 0;
        const uint8_t *p = fst_b(&r, FST_BL_FRAMES, 0, &n);
        const uint64_t raw = fst_u(&r, FST_BL_RAW, 0), packed = fst_u(&r, FST_BL_PACKED, 0), file = fst_u(&r, FST_BL_FILE, 0);
        int ok = fst_u(&r, FST_BL_ID, 0) == id && id < v->was.s[FSS_BLOB] && raw && raw <= VFS_BLOB_MOST && packed && packed <= raw && file <= v->was.s[FSS_FILE] && p && n == 8ull * fsc_frames((uint32_t)raw);
        if (ok) {
            b = (FsBlob *)box_xcalloc(sizeof *b);
            b->id = id; b->file = file; b->raw = (uint32_t)raw; b->packed = (uint32_t)packed; b->n = (uint32_t)(n / 8);
            b->len = (uint32_t *)box_xmalloc((size_t)b->n * 4); b->crc = (uint32_t *)box_xmalloc((size_t)b->n * 4); b->at = (uint64_t *)box_xmalloc((size_t)b->n * 8);
            for (uint32_t k = 0; k < b->n && ok; k++) { b->len[k] = fst_get32(p + 8 * (size_t)k); b->crc[k] = fst_get32(p + 8 * (size_t)k + 4); b->at[k] = at; at += b->len[k]; ok = b->len[k] && b->len[k] <= fsc_frame_raw(b->raw, k); }
            ok = ok && at == packed;
        }
        if (!ok) { fst_blob_free(b); b = NULL; rc = FST_BAD("file system: blob %llu is damaged", VU_U(id)); }
    }
    fst_read_drop(&r);
    if (rc) return rc;
    fst_cache_put(&v->blob, b);
    *out = b;
    return VU_OK;
}
static int fsc_data(Vfs *v, const FsBlob *b, char *err, size_t errlen) {      /* opens the bytes of a blob */
    if (v->data && v->data_id == b->id) return VU_OK;
    fst_data_close(v);
    char name[40];
    uint32_t col = 0;
    uint64_t size = 0;
    Vdb *d = v->d;
    if (b->file) { FsData *f; const int rc = fsd_open(v, b->file, &f, err, errlen); if (rc) return rc; d = f->d; }
    snprintf(name, sizeof name, "%s#%llu", fst_tab[FST_DATA].name, VU_U(b->id));
    err[0] = 0;
    vt_as_begun = b->id < v->was.s[FSS_BLOB];                         /* it was there before this transaction, and a blob never changes */
    v->data = vdb_table(d, name, err, errlen);
    vt_as_begun = 0;
    if (!v->data) { const int rc = err[0] ? vu_classify(0, err) : VU_E_NOTFOUND; return rc == VU_E_NOTFOUND ? FST_BAD("file system: the bytes of blob %llu are not there", VU_U(b->id)) : rc; }
    const uint64_t rows = w5set_rows(v->data);                        /* in a data file there can be older ones before it: files.c */
    int rc = rows == 1 || (rows && b->file) ? fst_col(v->data, FST_DATA, FST_DA_BYTES, &col, err, errlen) : FST_BAD("file system: the table of blob %llu is damaged", VU_U(b->id));
    if (!rc) {
        const int null = w5blob_open(v->data, col, rows - 1, &v->piece, &size, err, errlen);
        rc = null < 0 ? vu_classify(0, err) : null || size != b->packed ? FST_BAD("file system: blob %llu does not have the size it should have", VU_U(b->id)) : VU_OK;
    }
    if (rc) fst_data_close(v); else v->data_id = b->id;
    return rc;
}
/* frames first .. of a blob, unpacked and compared with their checksums on several threads */
typedef struct { const FsBlob *b; const uint8_t *packed; uint32_t first; uint8_t *out[FST_FRAMES / 2], bad[FST_FRAMES / 2]; } FsUnpack;
static void fsc_unpack(uint64_t k, void *ctx) {
    FsUnpack *u = (FsUnpack *)ctx;
    const uint32_t no = u->first + (uint32_t)k, raw = fsc_frame_raw(u->b->raw, no), n = u->b->len[no];
    const uint8_t *q = u->packed + (u->b->at[no] - u->b->at[u->first]);
    if (n == raw) memcpy(u->out[k], q, raw); else if (v9z_decompress(u->out[k], raw, q, n)) { u->bad[k] = 1; return; }
    u->bad[k] = crc32_of(u->out[k], raw) != u->b->crc[no];
}
static FsFrame *fsc_kept(Vfs *v, uint64_t blob, uint32_t no) { for (uint32_t k = 0; k < FST_FRAMES; k++) if (v->frame[k].p && v->frame[k].blob == blob && v->frame[k].no == no) return &v->frame[k]; return NULL; }
/* the bytes of a frame, until the next call. want: how many the caller will ask for one after the other, this one included */
static int fsc_frame(Vfs *v, const FsBlob *b, uint32_t no, uint32_t want, const uint8_t **out, char *err, size_t errlen) {
    const int on = v->seq_blob == b->id && v->seq_no + 1 == no;
    v->seq_blob = b->id; v->seq_no = no;
    FsFrame *f = fsc_kept(v, b->id, no);
    if (f) { *out = f->p; return VU_OK; }
    int rc = b->own ? VU_OK : fsc_data(v, b, err, errlen);
    if (rc) return rc;
    if (on && want < 8) want = 8;                                     /* who reads in order goes on: 1 MiB ahead */
    if (want > FST_FRAMES / 2) want = FST_FRAMES / 2;                 /* so nothing that this call puts there is pushed out by it */
    if (want > b->n - no) want = b->n - no;
    uint32_t n = 1;
    while (n < want && !fsc_kept(v, b->id, no + n)) n++;
    const uint64_t bytes = b->at[no + n - 1] + b->len[no + n - 1] - b->at[no];
    uint8_t *q = (uint8_t *)box_xmalloc((size_t)bytes);
    uint64_t have = 0;
    if (b->own) { memcpy(q, b->own + b->at[no], (size_t)bytes); have = bytes; }
    else w5blob_seek(v->piece, b->at[no]);
    for (int64_t got = 1; have < bytes && got > 0 && !rc; have += (uint64_t)got) if ((got = w5blob_read(v->piece, q + have, bytes - have, err, errlen)) < 0) { rc = vu_classify(0, err); break; }
    if (!rc && have != bytes) rc = FST_BAD("file system: blob %llu is shorter than it says", VU_U(b->id));
    if (!rc) {
        FsUnpack u;
        memset(&u, 0, sizeof u);
        u.b = b; u.packed = q; u.first = no;
        for (uint32_t k = 0; k < n; k++) u.out[k] = (uint8_t *)box_xmalloc(fsc_frame_raw(b->raw, no + k));
        w5_map(n > 1 ? threads_for(0) : 1, n, fsc_unpack, &u);
        for (uint32_t k = 0; k < n; k++) {
            if (u.bad[k]) { free(u.out[k]); if (!k) rc = FST_BAD("file system: frame %u of blob %llu is damaged", no, VU_U(b->id)); continue; }      /* a later one: that is said when it is asked for */
            f = &v->frame[v->frame_at++ % FST_FRAMES];
            free(f->p);
            *f = (FsFrame){b->id, no + k, fsc_frame_raw(b->raw, no + k), u.out[k]};
            if (!k) *out = f->p;
        }
    }
    free(q);
    return rc;
}
/* frames of a new blob, packed on several threads. Each packed one is unpacked again and compared: what is stored is what was given */
typedef struct { Vfs *v; const uint8_t *p; uint32_t raw; int level; uint8_t *all, **scratch; uint32_t *len, *crc; uint8_t *bad; size_t cap; } FsPack;
static void fsc_pack(void *ctx, uint32_t k, int hand) {
    FsPack *w = (FsPack *)ctx;
    const uint8_t *x = w->p + (size_t)k * VFS_FRAME;
    const uint32_t n = fsc_frame_raw(w->raw, k);
    uint8_t *q = w->scratch[hand], *to = w->all + (size_t)k * VFS_FRAME;
    w->crc[k] = crc32_of(x, n); w->len[k] = n;
    if (v9z_have_compress()) {
        if (!w->v->cctx[hand]) w->v->cctx[hand] = v9z_cctx_new();     /* only this hand uses it */
        const int64_t m = w->v->cctx[hand] ? v9z_compress(w->v->cctx[hand], q, w->cap, x, n, w->level) : 0;
        if (m > 0 && m < (int64_t)n) {
            w->bad[k] = v9z_decompress(to, n, q, (size_t)m) || memcmp(to, x, n);
            memcpy(to, q, (size_t)m); w->len[k] = (uint32_t)m;
            return;
        }
    }
    memcpy(to, x, n);
}
/* room for the packed bytes of one more new blob: the oldest ones go. What fsc_diff compares, at most FSC_DIFF_MOST, is always still there */
#define FSC_HELD_MOST ((64u << 20) + 2 * VFS_BLOB_MOST)
static void fsc_hold(Vfs *v, uint64_t more) {
    v->held += more;
    while (v->held > FSC_HELD_MOST) {
        FsBlob *old = NULL;
        for (uint32_t k = 0; k < v->blob.n; k++) { FsBlob *q = (FsBlob *)v->blob.p[k]; if (q->own && (!old || q->id < old->id)) old = q; }
        if (!old) return;
        free(old->own); old->own = NULL; v->held -= old->packed;
    }
}
static int fsc_number(Vfs *v, uint64_t *id, char *err, size_t errlen) {
    if (v->st.s[FSS_BLOB] >= VFS_ID_MOST) return vu_fail(err, errlen, VU_E_FULL, "file system: no free numbers for blobs are left");
    *id = v->st.s[FSS_BLOB]++;
    return VU_OK;
}
static int fsc_blob_new(Vfs *v, uint64_t id, const uint8_t *p, uint32_t raw, FsBlob **out, char *err, size_t errlen) {      /* id 0: the next number */
    if (!id) {                                                        /* the rows of "blobs" and "data" come in the order of their numbers */
        int r = fsc_beside_out(v, err, errlen);
        if (!r) r = fsc_number(v, &id, err, errlen);
        if (r) return r;
    }
    FsBlob *b = (FsBlob *)box_xcalloc(sizeof *b);
    b->id = id; b->raw = raw; b->n = fsc_frames(raw);
    b->len = (uint32_t *)box_xmalloc((size_t)b->n * 4); b->crc = (uint32_t *)box_xmalloc((size_t)b->n * 4); b->at = (uint64_t *)box_xmalloc((size_t)b->n * 8);
    int threads = b->n > 1 ? threads_for(0) : 1, rc = VU_OK;
    if (threads < 1) threads = 1;
    if ((uint32_t)threads > b->n) threads = (int)b->n;
    if (threads > v->ncctx) {
        void **q = (void **)box_xcalloc((size_t)threads * sizeof *q);
        if (v->ncctx) memcpy(q, v->cctx, (size_t)v->ncctx * sizeof *q);
        free(v->cctx); v->cctx = q; v->ncctx = threads;
    }
    FsPack w = {v, p, raw, v->o.level ? v->o.level : 3, NULL, NULL, b->len, b->crc, NULL, v9z_bound(VFS_FRAME)};
    w.all = (uint8_t *)box_xmalloc(raw); w.bad = (uint8_t *)box_xcalloc(b->n); w.scratch = (uint8_t **)box_xmalloc((size_t)threads * sizeof *w.scratch);
    for (int k = 0; k < threads; k++) w.scratch[k] = (uint8_t *)box_xmalloc(w.cap);
    spread_work(threads, b->n, fsc_pack, &w);
    WJBuf frames = {0};
    uint64_t at = 0;
    for (uint32_t k = 0; k < b->n; k++) {                             /* each lies where its unpacked bytes would: together now */
        if (w.bad[k]) rc = vu_fail(err, errlen, VU_E_OTHER, "file system: zstd did not give back the bytes that it got, so nothing is stored");
        b->at[k] = at;
        if (at != (uint64_t)k * VFS_FRAME) memmove(w.all + at, w.all + (size_t)k * VFS_FRAME, b->len[k]);
        at += b->len[k];
        fst_put32(&frames, b->len[k]); fst_put32(&frames, b->crc[k]);
    }
    b->packed = (uint32_t)at;
    FsRows c;
    if (!rc) rc = fsd_next(v, at, &b->file, err, errlen);
    if (!rc) {
        fst_rows_new(&c, fst_tab[FST_DATA].col, fst_ncols(FST_DATA), 1);
        fst_set_i(&c, FST_DA_BLOB, 0, (int64_t)b->id);
        c.ends[FST_DA_BYTES][0] = at; c.in[FST_DA_BYTES].bytes = w.all;      /* not copied here */
        rc = fsd_put(v, b->file, &c, err, errlen);
        fst_rows_free(&c);
    }
    if (!rc) {
        fst_rows_new(&c, fst_tab[FST_BLOBS].col, fst_ncols(FST_BLOBS), 1);
        fst_set_u(&c, FST_BL_ID, 0, b->id); fst_set_u(&c, FST_BL_RAW, 0, raw); fst_set_u(&c, FST_BL_PACKED, 0, at); fst_set_u(&c, FST_BL_FILE, 0, b->file); fst_set_b(&c, FST_BL_FRAMES, 0, frames.p, frames.n);
        rc = fst_change(v, FST_BLOBS, W5OP_APPEND, NULL, 0, &c, err, errlen);
        fst_rows_free(&c);
    }
    for (int k = 0; k < threads; k++) free(w.scratch[k]);
    if (!rc) { b->own = w.all; w.all = NULL; fsc_hold(v, at); }
    free(w.scratch); free(w.all); free(w.bad); free(frames.p);
    if (rc) { fst_blob_free(b); return rc; }
    fst_cache_put(&v->blob, b);
    *out = b;
    return VU_OK;
}

/* ================================================================ lists of pieces */

typedef struct { FsPiece *p; uint32_t n, cap; } FsList;
static void fsc_push(FsList *l, FsPiece x) {                          /* what goes on from the last piece is put together with it */
    if (!x.len) return;
    FsPiece *z = l->n ? &l->p[l->n - 1] : NULL;
    if (z && z->kind == x.kind && x.kind != FS_ROW && z->where == x.where && (x.kind == FS_ZEROS || z->off + z->len == x.off)) { z->len += x.len; return; }
    if (l->n == l->cap) {
        const uint32_t cap = l->cap ? 2 * l->cap : 16;
        FsPiece *q = (FsPiece *)box_xmalloc((size_t)cap * sizeof *q);
        if (l->n) memcpy(q, l->p, (size_t)l->n * sizeof *q);
        free(l->p); l->p = q; l->cap = cap;
    }
    l->p[l->n++] = x;
}
static void fsc_give(FsRow *r, FsList *l) { free(r->p); r->p = l->p; r->n = l->n; r->cap = l->cap; r->dirty = 1; memset(l, 0, sizeof *l); }
static FsPiece fsc_part(const FsPiece *x, uint64_t from, uint64_t len) { FsPiece y = *x; if (y.kind == FS_BYTES) y.off += from; y.len = len; return y; }

/* new bytes -> blobs, and the pieces that name them */
static int fsc_store(Vfs *v, const uint8_t *p, uint64_t n, FsList *out, char *err, size_t errlen) {
    const uint32_t cap = n < VFS_BLOB_MOST ? (uint32_t)n : VFS_BLOB_MOST;
    uint8_t *buf = (uint8_t *)box_xmalloc(cap);
    FsList wait = {0};                                                /* pieces whose blob has no number yet: they lie in buf */
    uint32_t have = 0;
    int rc = VU_OK;
    for (uint64_t at = 0; !rc;) {
        const uint32_t m = n - at < VFS_FRAME ? (uint32_t)(n - at) : VFS_FRAME;
        if (have && (!m || have + m > cap)) {
            FsBlob *b;
            if ((rc = fsc_blob_new(v, 0, buf, have, &b, err, errlen))) break;
            for (uint32_t k = 0; k < wait.n; k++) { FsPiece x = wait.p[k]; if (x.kind == FS_BYTES) { x.where = b->id; x.raw = b->raw; } fsc_push(out, x); }
            wait.n = 0; have = 0;
        }
        if (!m) break;
        if (fk()->zeros(p + at, m) == m) fsc_push(&wait, (FsPiece){FS_ZEROS, 0, 0, 0, m});
        else { memcpy(buf + have, p + at, m); fsc_push(&wait, (FsPiece){FS_BYTES, 0, 0, have, m}); have += m; }
        at += m;
    }
    for (uint32_t k = 0; k < wait.n && !rc; k++) fsc_push(out, wait.p[k]);      /* zeros behind the last blob */
    free(buf); free(wait.p);
    return rc;
}

/* ---- small files side by side in one blob: only within vfs_many. The pieces name a blob that has its number already and is made later. Each blob holds bytes of one tenant only */
#define FSC_BESIDE_MOST (256u << 10)                                  /* bytes of a file that goes in there */
typedef struct FsBeside { uint8_t check[32]; uint32_t off, len; } FsBeside;
static void fsc_beside_drop(Vfs *v) { free(v->beside.p); free(v->beside.seen); memset(&v->beside, 0, sizeof v->beside); }
static int fsc_beside_out(Vfs *v, char *err, size_t errlen) {         /* now it is full: the blob, and its length into the pieces */
    if (!v->beside.n) return VU_OK;
    const uint64_t id = v->beside.id;
    const uint32_t raw = v->beside.n;
    FsBlob *b;
    v->beside.n = v->beside.nseen = 0;
    const int rc = fsc_blob_new(v, id, v->beside.p, raw, &b, err, errlen);
    for (uint32_t k = 0; k < v->row.n && !rc; k++) {
        FsRow *r = (FsRow *)v->row.p[k];
        if (r->dirty && !r->level) for (uint32_t q = 0; q < r->n; q++) if (r->p[q].kind == FS_BYTES && r->p[q].where == id) r->p[q].raw = raw;
    }
    return rc;
}
static int fsc_beside(Vfs *v, uint64_t tenant, const uint8_t check[32], const uint8_t *p, uint32_t n, FsList *out, char *err, size_t errlen) {
    int rc = VU_OK;
    if (fk()->zeros(p, n) == n) { fsc_push(out, (FsPiece){FS_ZEROS, 0, 0, 0, n}); return VU_OK; }
    if (v->beside.n && (v->beside.tenant != tenant || n > VFS_BLOB_MOST - v->beside.n)) rc = fsc_beside_out(v, err, errlen);
    if (!rc && !v->beside.n) { rc = fsc_number(v, &v->beside.id, err, errlen); v->beside.tenant = tenant; }
    if (rc) return rc;
    for (uint32_t k = 0; k < v->beside.nseen; k++) {                  /* the same file once more */
        const FsBeside *x = &v->beside.seen[k];
        if (x->len == n && !memcmp(x->check, check, 32) && !memcmp(v->beside.p + x->off, p, n)) { fsc_push(out, (FsPiece){FS_BYTES, VFS_BLOB_MOST, v->beside.id, x->off, n}); return VU_OK; }
    }
    if (v->beside.cap - v->beside.n < n) {
        uint32_t cap = v->beside.cap ? v->beside.cap : 1u << 20;
        while (cap - v->beside.n < n) cap *= 2;                       /* VFS_BLOB_MOST is a power of two */
        uint8_t *q = (uint8_t *)box_xmalloc(cap);
        if (v->beside.n) memcpy(q, v->beside.p, v->beside.n);
        free(v->beside.p); v->beside.p = q; v->beside.cap = cap;
    }
    if (v->beside.nseen == v->beside.cseen) {
        const uint32_t cap = v->beside.cseen ? 2 * v->beside.cseen : 256;
        FsBeside *q = (FsBeside *)box_xmalloc((size_t)cap * sizeof *q);
        if (v->beside.nseen) memcpy(q, v->beside.seen, (size_t)v->beside.nseen * sizeof *q);
        free(v->beside.seen); v->beside.seen = q; v->beside.cseen = cap;
    }
    FsBeside *x = &v->beside.seen[v->beside.nseen++];
    memcpy(x->check, check, 32); x->off = v->beside.n; x->len = n;
    memcpy(v->beside.p + v->beside.n, p, n);
    v->beside.n += n;
    fsc_push(out, (FsPiece){FS_BYTES, VFS_BLOB_MOST, v->beside.id, x->off, n});
    return VU_OK;
}

/* ================================================================ the tree of pieces */

static int fsc_drop(Vfs *v, FsRow *r, char *err, size_t errlen) {     /* this row and all below it go. The blobs stay until vfs_clean */
    for (uint32_t k = 0; r->level && k < r->n; k++) {
        FsRow *c;
        int rc = fsc_down(v, r, &r->p[k], &c, err, errlen);
        if (rc || (rc = fsc_drop(v, c, err, errlen))) return rc;      /* at most VFS_LEVELS_MOST calls in each other: every one has a lower level */
    }
    r->gone = 1;
    return VU_OK;
}
/* a row that has become too long: it keeps the first part, new ones take the rest. refs: gets a piece for each */
static int fsc_split(Vfs *v, FsRow *c, FsList *refs, char *err, size_t errlen) {
    const uint32_t most = VFS_NODES_MOST / 4 * 3, n = c->n;
    if (n <= VFS_NODES_MOST) { fsc_push(refs, (FsPiece){FS_ROW, 0, c->id, 0, fsc_sum(c)}); return VU_OK; }
    const uint32_t parts = (n + most - 1) / most;
    FsRow *o = c;
    for (uint32_t q = 1; q < parts; q++) {
        const uint32_t a = (uint32_t)((uint64_t)n * q / parts), b = (uint32_t)((uint64_t)n * (q + 1) / parts);
        const int rc = fst_row_new(v, c->file, c->level, c->tenant, &o, err, errlen);
        if (rc) return rc;
        o->p = (FsPiece *)box_xmalloc((size_t)(b - a) * sizeof *o->p);
        memcpy(o->p, c->p + a, (size_t)(b - a) * sizeof *o->p);
        o->n = o->cap = b - a;
        if (q == 1) { c->n = a; c->dirty = 1; fsc_push(refs, (FsPiece){FS_ROW, 0, c->id, 0, fsc_sum(c)}); }      /* what is behind c->n stays readable until the end */
        fsc_push(refs, (FsPiece){FS_ROW, 0, o->id, 0, fsc_sum(o)});
    }
    return VU_OK;
}
/* bytes [at, at + cut) below this row are replaced by the pieces `in` */
static int fsc_splice(Vfs *v, FsRow *r, uint64_t at, uint64_t cut, const FsPiece *in, uint32_t nin, char *err, size_t errlen) {
    FsList l = {0};
    const uint64_t end = at + cut;
    uint64_t a = 0;
    int done = !nin, rc = VU_OK;
    for (uint32_t k = 0; k < r->n && !rc; k++) {
        const FsPiece x = r->p[k];
        const uint64_t b = a + x.len;
        if (!r->level) {
            if (a < at) fsc_push(&l, fsc_part(&x, 0, (b < at ? b : at) - a));
            if (b > at && !done) { for (uint32_t q = 0; q < nin; q++) fsc_push(&l, in[q]); done = 1; }
            if (b > end) { const uint64_t from = a > end ? a : end; fsc_push(&l, fsc_part(&x, from - a, b - from)); }
        } else {
            const int hit = a < end && b > at, here = !done && (b > at || k + 1 == r->n);
            if (!hit && !here) fsc_push(&l, x);
            else {
                FsRow *c;
                const uint64_t from = at > a ? at : a, to = end < b ? end : b;
                if ((rc = fsc_down(v, r, &x, &c, err, errlen))) break;
                if (!here && from == a && to == b) rc = fsc_drop(v, c, err, errlen);
                else {
                    rc = fsc_splice(v, c, from - a, hit ? to - from : 0, in, here ? nin : 0, err, errlen);
                    if (!rc && !c->n) c->gone = 1; else if (!rc) rc = fsc_split(v, c, &l, err, errlen);
                }
                done |= here;
            }
        }
        a = b;
    }
    if (!rc && !done) for (uint32_t q = 0; q < nin; q++) fsc_push(&l, in[q]);      /* behind the end; rows above level 0 always have one below them */
    if (rc) { free(l.p); return rc; }
    fsc_give(r, &l);
    return VU_OK;
}
/* the same for a whole file: its size, its version, and the number of its levels */
static int fsc_edit(Vfs *v, FsRow *top, uint64_t at, uint64_t cut, const FsList *in, char *err, size_t errlen) {
    uint64_t more = 0;
    for (uint32_t k = 0; k < in->n; k++) more += in->p[k].len;
    if (more > VFS_SIZE_MOST - (top->size - cut)) return vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    int rc = fsc_splice(v, top, at, cut, in->p, in->n, err, errlen);
    if (rc) return rc;
    top->size = top->size - cut + more; top->version++; top->checked = 0; top->sum = 0;
    while (top->n > VFS_NODES_MOST) {                                 /* one level more */
        FsRow *c;
        FsList refs = {0};
        if (top->level == VFS_LEVELS_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "a file is in too many pieces");
        if ((rc = fst_row_new(v, top->file, top->level, top->tenant, &c, err, errlen))) return rc;
        c->p = top->p; c->n = top->n; c->cap = top->cap; top->p = NULL; top->n = top->cap = 0;
        if ((rc = fsc_split(v, c, &refs, err, errlen))) { free(refs.p); return rc; }
        top->level++;
        fsc_give(top, &refs);
    }
    while (top->level && top->n <= 1) {                               /* one less */
        if (!top->n) { top->level = 0; break; }
        FsRow *c;
        if ((rc = fsc_down(v, top, &top->p[0], &c, err, errlen))) return rc;
        free(top->p);
        top->p = c->p; top->n = c->n; top->cap = c->cap; top->level = c->level;
        c->p = NULL; c->n = c->cap = 0; c->gone = 1;
    }
    return VU_OK;
}
static int fsc_read(Vfs *v, const FsRow *top, uint64_t at, uint8_t *out, uint64_t n, char *err, size_t errlen) {      /* at + n <= size */
    while (n) {
        const FsRow *r = top;
        uint64_t from = at;
        const FsPiece *x;
        for (;;) {
            uint32_t k = 0;
            while (k < r->n && from >= r->p[k].len) from -= r->p[k++].len;
            if (k == r->n) return FST_BAD("file system: file %llu is shorter than it says", VU_U(top->id));
            x = &r->p[k];
            if (!r->level) break;
            FsRow *c;
            const int rc = fsc_down(v, r, x, &c, err, errlen);
            if (rc) return rc;
            r = c;
        }
        uint64_t m = x->len - from < n ? x->len - from : n;
        if (x->kind == FS_ZEROS) memset(out, 0, (size_t)m);
        else {
            FsBlob *b;
            const uint8_t *p;
            int rc = fsc_blob(v, x->where, &b, err, errlen);
            if (!rc && b->raw != x->raw) rc = FST_BAD("file system: blob %llu has another size than before", VU_U(b->id));
            if (rc) return rc;
            const uint64_t place = x->off + from;                     /* < raw: fsc_check */
            const uint32_t no = (uint32_t)(place / VFS_FRAME), in = (uint32_t)(place % VFS_FRAME), have = fsc_frame_raw(b->raw, no) - in;
            const uint64_t left = m > have ? m - have : 0;
            if (m > have) m = have;
            if ((rc = fsc_frame(v, b, no, 1 + (uint32_t)((left + VFS_FRAME - 1) / VFS_FRAME < FST_FRAMES ? (left + VFS_FRAME - 1) / VFS_FRAME : FST_FRAMES), &p, err, errlen))) return rc;
            memcpy(out, p + in, (size_t)m);
        }
        at += m; out += m; n -= m;
    }
    return VU_OK;
}

/* the pieces of bytes [from, from + len) of a file */
static int fsc_slice(Vfs *v, const FsRow *r, uint64_t from, uint64_t len, FsList *out, char *err, size_t errlen) {
    uint64_t a = 0;
    for (uint32_t k = 0; k < r->n && len; a += r->p[k++].len) {
        const FsPiece *x = &r->p[k];
        if (from >= a + x->len) continue;
        const uint64_t in = from - a, m = x->len - in < len ? x->len - in : len;
        if (!r->level) fsc_push(out, fsc_part(x, in, m));
        else {
            FsRow *c;
            int rc = fsc_down(v, r, x, &c, err, errlen);
            if (rc || (rc = fsc_slice(v, c, in, m, out, err, errlen))) return rc;
        }
        from += m; len -= m;
    }
    return len ? FST_BAD("file system: pieces %llu are shorter than they say", VU_U(r->id)) : VU_OK;
}
static void fsc_list_part(const FsList *l, uint64_t from, uint64_t len, FsList *out) {      /* the same of a list. What is behind its end is left out */
    uint64_t a = 0;
    for (uint32_t k = 0; k < l->n && len; a += l->p[k++].len) {
        const FsPiece *x = &l->p[k];
        if (from >= a + x->len) continue;
        const uint64_t in = from - a, m = x->len - in < len ? x->len - in : len;
        fsc_push(out, fsc_part(x, in, m));
        from += m; len -= m;
    }
}
static uint64_t fsc_list_sum(const FsList *l) { uint64_t s = 0; for (uint32_t k = 0; k < l->n; k++) s += l->p[k].len; return s; }
/* the rows of a file once more, with numbers of their own; the blobs are the same. file 0: this is the row on top */
static int fsc_copy(Vfs *v, const FsRow *r, uint64_t file, FsRow **out, char *err, size_t errlen) {
    FsRow *o;
    int rc = fst_row_new(v, file, r->level, r->tenant, &o, err, errlen);
    if (rc) return rc;
    o->p = (FsPiece *)box_xmalloc(((size_t)r->n + 1) * sizeof *o->p);
    if (r->n) memcpy(o->p, r->p, (size_t)r->n * sizeof *o->p);
    o->n = r->n; o->cap = r->n + 1;
    if (!file) { o->size = r->size; o->version = r->version; o->sum = r->sum; o->checked = r->checked; memcpy(o->check, r->check, sizeof o->check); }
    for (uint32_t k = 0; r->level && k < r->n && !rc; k++) {
        FsRow *c, *n;
        if (!(rc = fsc_down(v, r, &r->p[k], &c, err, errlen)) && !(rc = fsc_copy(v, c, o->file, &n, err, errlen))) o->p[k].where = n->id;
    }
    *out = o;
    return rc;
}

/* ================================================================ whole files */

#define FSC_LEAST (4u << 10)                                          /* a stretch that is named has at least so many bytes */
#define FSC_DIFF_LEAST (64u << 10)                                    /* files of this size are compared with what they were, */
#define FSC_DIFF_MOST (64u << 20)                                     /* up to this one: both lie in memory */
typedef struct { uint64_t off, len, at; } FsNew;                      /* bytes off .. of the content are new; they stand at `at` of all new ones */
static int fsc_place(const FsNew *w, uint32_t n, const FsList *stored, uint64_t from, uint64_t len, FsList *out) {      /* 0: these bytes of the content are all new, and out has their pieces */
    while (len) {
        uint32_t lo = 0, hi = n;
        while (lo < hi) { const uint32_t m = lo + (hi - lo) / 2; if (w[m].off <= from) lo = m + 1; else hi = m; }
        if (!lo || from - w[lo - 1].off >= w[lo - 1].len) return -1;
        const uint64_t in = from - w[lo - 1].off, m = w[lo - 1].len - in < len ? w[lo - 1].len - in : len;
        fsc_list_part(stored, w[lo - 1].at + in, m, out);
        from += m; len -= m;
    }
    return 0;
}
static int fsc_is(Vfs *v, const FsRow *top, const uint8_t *p, char *err, size_t errlen) {      /* the bytes of the file are p, whatever its pieces are now */
    uint8_t *q = (uint8_t *)box_xmalloc(FSC_CHUNK);
    int rc = VU_OK;
    for (uint64_t at = 0; at < top->size && !rc; at += FSC_CHUNK) {
        const uint64_t m = top->size - at < FSC_CHUNK ? top->size - at : FSC_CHUNK;
        if (!(rc = fsc_read(v, top, at, q, m, err, errlen)) && memcmp(q, p + at, (size_t)m)) rc = vu_fail(err, errlen, VU_E_OTHER, "file system: file %llu would have got other bytes, so nothing was changed", VU_U(top->id));
    }
    free(q);
    return rc;
}
/* p as stretches of what the file has now, and new blobs for the rest. *out empty: too little is the same, or this is not worth it */
static int fsc_diff(Vfs *v, const FsRow *top, const uint8_t *p, uint64_t n, FsList *out, char *err, size_t errlen) {
    if (n < FSC_DIFF_LEAST || n > FSC_DIFF_MOST || top->size < FSC_DIFF_LEAST || top->size > FSC_DIFF_MOST) return VU_OK;
    const uint64_t size = top->size;
    uint8_t *old = (uint8_t *)box_xmalloc((size_t)size), *fresh = NULL;
    VadPiece *found = NULL;
    FsNew *w = NULL;
    FsList l = {0}, stored = {0};
    uint64_t nfound = 0, more = 0;
    uint32_t nw = 0;
    int rc = fsc_read(v, top, 0, old, size, err, errlen);
    if (rc) goto out;
    const uint64_t least = n < size ? n : size, head = fk()->same(old, p, least), tail = fk()->same_end(old + (size - (least - head)), p + (n - (least - head)), least - head);
    const uint64_t was = size - head - tail, now = n - head - tail;   /* what is left in the middle of both */
    const VacBytes in[2] = {{old + head, was}, {p + head, now}};
    const VadOpt opt = {12, FSC_LEAST};
    if (now && (rc = vad_find(in, 2, &opt, 0, &found, &nfound, err, errlen))) goto out;
    w = (FsNew *)box_xmalloc(((size_t)nfound + 1) * sizeof *w);
    for (uint64_t k = 0; k < nfound; k++) if (found[k].in == 1 && found[k].of == VAC_NONE && found[k].len) { if (nw == UINT32_MAX) goto out; w[nw++] = (FsNew){found[k].off, found[k].len, more}; more += found[k].len; }
    if (more > n - n / 8) goto out;                                   /* less than an eighth is the same */
    if (more) {
        fresh = (uint8_t *)box_xmalloc((size_t)more);
        for (uint32_t k = 0; k < nw; k++) memcpy(fresh + w[k].at, p + head + w[k].off, (size_t)w[k].len);
        if ((rc = fsc_store(v, fresh, more, &stored, err, errlen))) goto out;
    }
    if (head) rc = fsc_slice(v, top, 0, head, &l, err, errlen);
    for (uint64_t k = 0; k < nfound && !rc; k++) {
        const VadPiece *x = &found[k];
        if (x->in != 1 || !x->len) continue;
        if (x->of == 0) rc = fsc_slice(v, top, head + x->at, x->len, &l, err, errlen);
        else if (fsc_place(w, nw, &stored, x->of == VAC_NONE ? x->off : x->at, x->len, &l)) rc = vu_fail(err, errlen, VU_E_OTHER, "file system: a difference names bytes that are not there");
    }
    if (!rc && tail) rc = fsc_slice(v, top, size - tail, tail, &l, err, errlen);
    if (!rc && fsc_list_sum(&l) != n) rc = vu_fail(err, errlen, VU_E_OTHER, "file system: a difference has another length than the file");
    if (!rc && l.n <= 64 + n / FSC_DIFF_LEAST) { *out = l; memset(&l, 0, sizeof l); }      /* in more pieces than that it would be read slowly: then it is stored whole. vfs_clean finds the blob above */
out:
    free(old); free(fresh); free(found); free(w); free(l.p); free(stored.p);
    return rc;
}

/* a file of this tenant with these bytes, or NULL. Only one is looked at: when it is another one, the bytes are stored once more, and nothing is wrong */
static int fsc_same(Vfs *v, uint64_t tenant, const uint8_t check[32], const uint8_t *p, uint64_t n, FsRow **out, char *err, size_t errlen) {
    FsRead r;
    FsRow *o;
    uint32_t col = 0;
    *out = NULL;
    int rc = fst_read_begin(v, FST_CONTENTS, 1u << FST_CO_ID, &r, err, errlen);
    if (rc || !r.s) return rc;
    if ((rc = fst_col(r.s, FST_CONTENTS, FST_CO_SUM, &col, err, errlen))) return rc;
    int64_t row;
    if ((rc = fst_find(r.s, col, fsc_key(check), &row, err, errlen)) || row < 0) return rc;
    rc = fst_read_rows(&r, (uint64_t)row, 1, err, errlen);
    const uint64_t id = rc ? 0 : fst_u(&r, FST_CO_ID, 0);
    fst_read_drop(&r);
    FsRow *seen = rc ? NULL : (FsRow *)fst_cache_get(&v->row, id);
    if (rc || (seen && (seen->gone || seen->dirty))) return rc;
    if ((rc = fst_row(v, id, &o, err, errlen))) return rc;
    if (o->id != o->file || o->level || !o->checked || o->size != n || o->tenant != tenant || memcmp(o->check, check, 32)) return VU_OK;
    uint8_t *q = (uint8_t *)box_xmalloc(FSC_CHUNK);
    int same = 1;
    for (uint64_t at = 0; at < n && same && !rc; at += FSC_CHUNK) {
        const uint64_t m = n - at < FSC_CHUNK ? n - at : FSC_CHUNK;
        if (!(rc = fsc_read(v, o, at, q, m, err, errlen))) same = !memcmp(q, p + at, (size_t)m);
    }
    free(q);
    if (!rc && same) *out = o;
    return rc;
}
/* all bytes of a file anew. *file 0: there is no row yet (and none is made when n is 0) */
static int fsc_put(Vfs *v, uint64_t *file, uint64_t size, uint64_t tenant, const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    FsRow *top = NULL, *same = NULL;
    FsList l = {0};
    uint8_t check[32];
    int rc = VU_OK;
    if (*file) rc = fsc_top(v, *file, size, &top, err, errlen);
    if (!rc && top && top->dirty) rc = fsc_beside_out(v, err, errlen);      /* its bytes may be read below */
    if (rc) return rc;
    if (!n) { if (top) rc = fsc_drop(v, top, err, errlen); *file = 0; return rc; }
    v9_sha256(p, n, check);
    if ((rc = fsc_same(v, tenant, check, p, n, &same, err, errlen))) return rc;
    if (same && same == top) return VU_OK;                            /* nothing new */
    int other = 0;
    if (same) for (uint32_t k = 0; k < same->n; k++) fsc_push(&l, same->p[k]);
    else {
        if (top) rc = fsc_diff(v, top, p, n, &l, err, errlen);
        other = l.n != 0;
        if (!rc && !l.n) rc = v->beside.on && n <= FSC_BESIDE_MOST ? fsc_beside(v, tenant, check, p, (uint32_t)n, &l, err, errlen) : fsc_store(v, p, n, &l, err, errlen);
    }
    if (!rc && !top && !(rc = fst_row_new(v, 0, 0, tenant, &top, err, errlen))) *file = top->id;
    if (!rc) rc = fsc_edit(v, top, 0, top->size, &l, err, errlen);
    if (!rc && other) rc = fsc_is(v, top, p, err, errlen);
    if (!rc) { memcpy(top->check, check, 32); top->sum = fsc_key(check); top->checked = 1; }
    free(l.p);
    return rc;
}
/* bytes at several places, which rise and do not lie on each other. All new bytes go into blobs together. *size: as it is, and as it is afterwards */
static int fsc_writes(Vfs *v, uint64_t *file, uint64_t *size, uint64_t tenant, const VfsPart *part, uint32_t n, char *err, size_t errlen) {
    FsRow *top = NULL;
    FsList stored = {0};
    uint64_t all = 0, end = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (part[k].n && !part[k].p) return FST_ARG("a part without bytes");
        if (part[k].at > VFS_SIZE_MOST || part[k].n > VFS_SIZE_MOST - part[k].at) return vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
        if (part[k].at < end) return FST_ARG("the parts do not rise, or lie on each other");
        end = part[k].at + part[k].n; all += part[k].n;
    }
    if (!all) return VU_OK;
    int rc = *file ? fsc_top(v, *file, *size, &top, err, errlen) : fst_row_new(v, 0, 0, tenant, &top, err, errlen);
    uint8_t *q = NULL;
    const uint8_t *p = NULL;
    if (!rc) {
        if (n == 1) p = part[0].p;
        else { uint64_t at = 0; q = (uint8_t *)box_xmalloc((size_t)all); for (uint32_t k = 0; k < n; k++) { if (part[k].n) memcpy(q + at, part[k].p, (size_t)part[k].n); at += part[k].n; } p = q; }
        rc = fsc_store(v, p, all, &stored, err, errlen);
    }
    for (uint64_t k = 0, at = 0; k < n && !rc; at += part[k++].n) {
        FsList l = {0};
        const uint64_t have = top->size, from = part[k].at < have ? part[k].at : have, rest = have - from;
        if (!part[k].n) continue;
        if (part[k].at > have) fsc_push(&l, (FsPiece){FS_ZEROS, 0, 0, 0, part[k].at - have});
        fsc_list_part(&stored, at, part[k].n, &l);
        rc = fsc_edit(v, top, from, part[k].n > rest ? rest : part[k].n, &l, err, errlen);
        free(l.p);
    }
    free(q); free(stored.p);
    if (rc) return rc;
    *size = top->size; *file = top->id;
    return VU_OK;
}
/* bytes from .. from + len become zeros, which take no room; the size stays */
static int fsc_zero(Vfs *v, uint64_t file, uint64_t size, uint64_t from, uint64_t len, char *err, size_t errlen) {
    FsRow *top;
    FsList l = {0};
    if (!file || from >= size || !len) return VU_OK;
    if (len > size - from) len = size - from;
    int rc = fsc_top(v, file, size, &top, err, errlen);
    fsc_push(&l, (FsPiece){FS_ZEROS, 0, 0, 0, len});
    if (!rc) rc = fsc_edit(v, top, from, len, &l, err, errlen);
    free(l.p);
    return rc;
}
/* another size: cut, or longer with zeros */
static int fsc_resize(Vfs *v, uint64_t *file, uint64_t *size, uint64_t tenant, uint64_t to, char *err, size_t errlen) {
    FsRow *top = NULL;
    FsList l = {0};
    if (to > VFS_SIZE_MOST) return vu_fail(err, errlen, VU_E_LIMIT, "a file cannot have more than %llu bytes", VU_U(VFS_SIZE_MOST));
    if (to == *size) return VU_OK;
    int rc = *file ? fsc_top(v, *file, *size, &top, err, errlen) : fst_row_new(v, 0, 0, tenant, &top, err, errlen);
    if (rc) return rc;
    if (!to) { rc = fsc_drop(v, top, err, errlen); *file = *size = 0; return rc; }      /* an empty file has no row */
    if (to > *size) fsc_push(&l, (FsPiece){FS_ZEROS, 0, 0, 0, to - *size});
    const uint64_t from = to < *size ? to : *size;
    rc = fsc_edit(v, top, from, *size - from, &l, err, errlen);
    free(l.p);
    if (!rc) { *size = top->size; *file = top->id; }
    return rc;
}
#endif
