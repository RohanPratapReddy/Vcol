/* table/parts.c: the rows of a large table in pieces, and a clean-up that writes only the pieces it has to. Part of vcol.c.
 *
 * A piece is a data segment (SPEC 15) like one that an append makes: a whole image with its own columns, unique values and checksums, and nothing in it points outside. The list of segments
 * says where each one stands, which rows it holds, and the smallest and largest value of some columns. So a piece can be written again without the others.
 *
 * - A table is cut every PART_ROWS rows, or earlier at about PART_BYTES stored bytes. Pieces that would be smaller than PART_LEAST take more rows: every image costs some hundred bytes for each column.
 * - Or in small blobs: a piece (then called a cluster) is PART_BLOBS images side by side, so that a change writes about 16,000 rows again and not 250,000. Every blob is a whole image: it shares
 *   nothing with the others, only the search for the best way to store the columns is made once for a cluster (EncSame in write/encode.c). A new table gets small blobs when they are no more than
 *   PART_MORE larger: its first piece is written, and some blobs of the same rows. The record "vcol.blobs" (u64: rows of a blob) in the first image says so to later writes; a caller who gives it (W5Write.ext) decides himself, with 0 for
 *   large pieces.
 * - A piece begins at a multiple of PART_PAGE (small segments of appends do not: they would grow by it).
 * - Safe files, sorted tables, files of a set and files with several tables stay in one piece.
 * - The clean-up (parts_fold) writes a piece again because some value in it was replaced or deleted, whatever its share is. Pieces without one stay, byte for byte; what remains of small ones is
 *   written together with a neighbour. Everything else is for the fold of the whole table (fold_go).
 * - Row ids: a segment can have a record "vcol.rowids" of its own (ids_open). A piece that is written again always gets one, so the ids of the rows behind it do not change. */
#ifndef PART_ROWS                                                    /* tests make them small, so that small tables are cut */
#define PART_ROWS 250000u
#define PART_LEAST (512ull << 10)
#endif
#define PART_BYTES (16ull << 20)
#define PART_BLOBS 16u                                               /* blobs of a cluster */
#ifndef PART_MORE
#define PART_MORE 1.01                                               /* small blobs may take so many times the bytes of large pieces */
#endif
#define PART_DECIDE UINT64_MAX                                       /* unit: a new table, look which is better. 0: large pieces, else the rows of a blob */
#define PART_PAGE 4096u
#ifndef PART_ALIGN
#define PART_ALIGN (256ull << 10)                                    /* segments from here on begin at a page */
#endif

/* n rows from row a on, of one input */
static int parts_slice(const W5In *in, uint64_t a, uint64_t n, W5In *o, W5Keep *k, char *err, size_t errlen) { const edit_Piece p = {in, a, a + n}; return join_in(&p, 1, o, k, err, errlen); }
/* about how many bytes the values are before anything is packed. Kinds made of several arrays count little: the first piece shows what they need */
static uint64_t parts_raw(const W5In *c) {
    uint64_t t = 0;
    switch (c->kind) {
    case W5I_NUMBERS: t = c->rows * (uint64_t)c->nw; break;
    case W5I_BYTES: t = c->nw ? c->rows * (uint64_t)c->nw : c->rows ? c->ends[c->rows - 1] : 0; break;
    case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: case W5I_DOCS: case W5I_TABLE: case W5I_FILES: t = c->rows ? c->ends[c->rows - 1] : 0; break;
    case W5I_ARRAY: case W5I_CLIPS:
        for (int z = 0; z < (c->kind == W5I_CLIPS ? 2 : 1); z++) {
            const W5Arr *a = z ? &c->audio : &c->arr; uint64_t one = (uint64_t)a->ew;
            if (a->shapes) { for (uint64_t r = 0; r < c->rows; r++) { uint64_t m = c->valid && !c->valid[r] ? 0 : one; for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[r * a->ndim + j]; t += m; } }
            else { for (uint32_t j = 0; j < a->ndim; j++) one *= a->shape[j]; t += one * c->rows; }
        }
        break;
    default: t = c->rows * 4;
    }
    return t;
}
/* the bytes before packing, 0: this table stays in one piece */
static uint64_t parts_unit(const W5Write *w) {                        /* the record of a table that is written anew: 0 says large pieces. None: PART_DECIDE */
    for (uint32_t q = 0; q < w->next; q++) if (w->ext[q].name_len == 10 && !memcmp(w->ext[q].name, "vcol.blobs", 10) && w->ext[q].len == 8) { const uint64_t u = box_g64(w->ext[q].data); return u < PART_ROWS ? u : 0; }
    return PART_DECIDE;
}
static uint64_t parts_blobs(W5Many *s) {                             /* the same of an open table */
    W5R *r = s->ngroups && s->gn[0] ? s->gf[0][0] : NULL;
    for (uint32_t q = 0; r && q < w5r_next(r); q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
        if (nl == 10 && !memcmp(nm, "vcol.blobs", 10) && dl == 8) { const uint64_t u = box_g64(dt); return u < PART_ROWS ? u : 0; }
    }
    return 0;
}
static uint64_t parts_may(const W5In *in, uint32_t n, const W5Write *w, uint64_t unit) {
    if (!n || in[0].rows < 2 || w->safe || w->hashes || w->cluster_by || w->order || w->collection || w->fec_pct || w->budget > 0 || w5_sink || (w5_head && hdr_in_set(w5_head))) return 0;
    for (uint32_t q = 0; q < w->next; q++) if (w->ext[q].name_len == 9 && !memcmp(w->ext[q].name, "vcol.part", 9)) return 0;      /* a file of a set: its lookup file counts segments */
    if (w->partition_rows >= 1ull << 31) return 0;                   /* "layout": "contiguous" */
    uint64_t raw = 1;
    for (uint32_t k = 0; k < n; k++) { if (in[k].rows != in[0].rows) return 0; raw += parts_raw(&in[k]); }
    return in[0].rows > (unit && unit != PART_DECIDE ? unit + unit / 2 : PART_ROWS) || raw > PART_BYTES ? raw : 0;
}
/* the record of these row ids; next: the first one that no row up to here had */
static int parts_ids(const uint64_t *ids, uint64_t rows, uint64_t next, int safe, W5Ext *x, W5Keep *keep, char *err, size_t errlen) {
    uint64_t runs = 0, *b = (uint64_t *)edit_xmalloc(rows * 16 + 8);
    b[0] = next;
    for (uint64_t q = 0; q < rows; q++) { if (runs && b[2 * runs - 1] + b[2 * runs] == ids[q]) b[2 * runs]++; else { runs++; b[2 * runs - 1] = ids[q]; b[2 * runs] = 1; } }
    const uint64_t raw = 8 + 16 * runs;
    if (safe) { *x = (W5Ext){(const uint8_t *)"vcol.rowids.raw", 15, -1, 0, 1, (const uint8_t *)edit_kept(keep, b), raw}; return 0; }      /* the safe class: nothing is compressed */
    const size_t cap = ZSTD_compressBound(raw);
    uint8_t *r = (uint8_t *)kalloc(keep, cap + 8);
    memcpy(r, &raw, 8);
    const size_t z = ZSTD_compress(r + 8, cap, b, raw, 3);
    free(b);
    if (ZSTD_isError(z)) return edit_fail(err, errlen, "zstd: %s", ZSTD_getErrorName(z));
    *x = (W5Ext){(const uint8_t *)"vcol.rowids", 11, -1, 0, 1, r, z + 8};
    return 0;
}
#define PART_TELL 1024                                               /* so finely is told what is done of a row */
/* one piece: rows at .. at + t of the input. Pieces are made side by side (w5_map), so what belongs to the thread is handed on */
typedef struct { V9Part *tell; const W5In *in; uint32_t n; const W5Write *w; const uint64_t *ids; uint64_t next; const VHead *head; char **path; uint64_t at, each, rows; uint64_t *size; EncSame *same; uint64_t unit; const uint32_t *no; int bad; char why[400]; pthread_mutex_t mu; } PartJob;
static uint64_t parts_from(const PartJob *j, uint64_t k) { const uint64_t a = j->at + k * j->each; return a < j->rows ? a : j->rows; }
static void parts_one(uint64_t q, void *p) {
    PartJob *j = (PartJob *)p;
    const uint64_t k = j->no ? j->no[q] : q;
    char err[400] = "";
    const uint64_t at = parts_from(j, k), t = parts_from(j, k + 1) - at;
    W5Keep keep = {0};
    W5In *c = NULL;
    W5Write o = *j->w;
    int rc = 0;
    if (t < j->rows) {
        c = (W5In *)edit_xcalloc(j->n * sizeof *c);
        for (uint32_t q = 0; q < j->n && !rc; q++) rc = parts_slice(&j->in[q], at, t, &c[q], &keep, err, sizeof err);
    }
    if (at) { o.ext = NULL; o.next = 0; o.events = NULL; o.nevents = 0; }
    if (j->ids && !rc) {
        W5Ext *x = (W5Ext *)kalloc(&keep, (o.next + 1ull) * sizeof *x);
        if (o.next) memcpy(x, o.ext, o.next * sizeof *x);
        rc = parts_ids(j->ids + at, t, j->next, o.safe, &x[o.next], &keep, err, sizeof err);
        o.ext = x; o.next++;
    }
    uint8_t unit[8];
    if (!at && j->unit && parts_unit(&o) == PART_DECIDE) {
        W5Ext *x = (W5Ext *)kalloc(&keep, (o.next + 1ull) * sizeof *x);
        if (o.next) memcpy(x, o.ext, o.next * sizeof *x);
        memcpy(unit, &j->unit, 8);
        x[o.next] = (W5Ext){(const uint8_t *)"vcol.blobs", 10, -1, 0, 0, unit, 8};
        o.ext = x; o.next++;
    }
    const VHead *was = w5_head; const int scratch = w5_scratch; EncSame *const same = enc_same;
    enc_same = j->same ? &j->same[k / PART_BLOBS] : NULL;
    w5_head = at ? NULL : j->head; w5_scratch = 1;                  /* it is copied into a file that is flushed itself; parts_new flushes the one that is not */
    V9Share share = {j->tell, t * PART_TELL, 0};
    if (j->tell) v9_share = &share;
    if (!rc) rc = write_in(j->path[k], c ? c : j->in, j->n, &o, err, sizeof err);
    if (j->tell) { v9_share = NULL; v9_share_end(&share); }
    w5_head = was; w5_scratch = scratch; enc_same = same;
    w5b_keep_free(&keep); free(c);
    V9Stat st;
    if (!rc && v9_stat(j->path[k], &st)) rc = edit_fail(err, sizeof err, "%s: %s", j->path[k], strerror(errno));
    if (!rc) { j->size[k] = (uint64_t)st.st_size + 1; return; }
    pthread_mutex_lock(&j->mu);
    if (!j->bad) { j->bad = 1; memcpy(j->why, err, sizeof err); }
    pthread_mutex_unlock(&j->mu);
}
#define PART_SIDE 16                                                 /* so many pieces are made at the same time at most, */
#define PART_AIR (192ull << 20)                                      /* .. and so many bytes of values: they are copied for it */
/* the rows as one image or several, behind those that f has; path: they are made beside it. first: the number of the first row in the table. ids NULL: they need no record.
 * The changes of the schema and the records of the caller go into the first one. head: of the first image, NULL: the usual one */
static uint64_t parts_side(uint64_t each, uint64_t wide, int threads) {      /* how many of them at the same time */
    uint64_t side = PART_AIR / (each * wide + 1);
    if (side > PART_SIDE) side = PART_SIDE;
    if (side > (uint64_t)threads) side = (uint64_t)threads;
    return side ? side : 1;
}
/* rows j->at .. end in blobs of j->each rows, whole clusters side by side: the first blob of each, then those that do what it found. some: only so many of the first cluster, spread over it (a trial) */
static int parts_small(const char *path, PartJob *j, uint64_t end, uint64_t first, uint64_t wide, int threads, uint32_t some, Files *f, char *err, size_t errlen) {
    enum { MANY = PART_BLOBS * PART_SIDE };
    EncSame *same = (EncSame *)edit_xmalloc(PART_SIDE * sizeof *same);
    int rc = 0;
    while (j->at < end && !rc) {
        uint64_t m = (end - j->at + j->each - 1) / j->each, size[MANY];
        uint32_t no[MANY], lead = 0, rest = 0, nc;
        if (m > MANY) m = MANY;
        nc = (uint32_t)((m + PART_BLOBS - 1) / PART_BLOBS);
        const uint32_t had = f->n;
        for (uint64_t k = 0; k < m; k++) { const uint64_t a = parts_from(j, k); size[k] = 0; if (!files_new(f, path, "part", 0, 0, first + a, parts_from(j, k + 1) - a)) rc = edit_fail(err, errlen, "no random bytes"); }
        if (rc) break;
        j->path = f->p + had; j->size = size; j->same = same; j->no = no; j->unit = first ? 0 : j->each;
        for (uint32_t c = 0; c < nc; c++) { same_init(&same[c]); no[lead++] = c * PART_BLOBS; }
        uint64_t side = parts_side(j->each, wide, threads);
        w5_map_room((int)(side < lead ? side : lead), threads, lead, parts_one, j);
        for (uint32_t k = 0; k < m; k++) if (k % PART_BLOBS && (!some || k % (PART_BLOBS / some) == 0)) no[rest++] = k;
        if (!j->bad && rest) w5_map_room((int)(side < rest ? side : rest), threads, rest, parts_one, j);
        for (uint32_t c = 0; c < nc; c++) same_free(&same[c]);
        j->same = NULL; j->no = NULL;
        if (j->bad) rc = edit_fail(err, errlen, "%s", j->why);
        j->at = parts_from(j, m);
    }
    free(same);
    return rc;
}
/* would small blobs do as well as this piece? rows, size: of the piece, which begins at the first row */
static int parts_try(const char *path, const PartJob *big, uint64_t rows, uint64_t size, uint64_t each, uint64_t wide, int threads, char *err, size_t errlen) {
    PartJob j = *big;
    Files f = {0};
    uint64_t bytes = 0, seen = 0;
    j.at = 0; j.each = each; j.rows = rows; j.bad = 0; j.tell = NULL;
    pthread_mutex_init(&j.mu, NULL);
    int rc = parts_small(path, &j, rows, 0, wide, threads, 4, &f, err, errlen);
    pthread_mutex_destroy(&j.mu);
    for (uint32_t k = 0; k < f.n && !rc; k++) { V9Stat st; if (!v9_stat(f.p[k], &st)) { bytes += (uint64_t)st.st_size; seen += f.rows[k]; } }
    files_free(&f);
    return rc ? -1 : seen && (double)bytes / (double)seen <= PART_MORE * (double)size / (double)rows;
}
/* unit: see PART_DECIDE */
static int parts_write(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint64_t *ids, uint64_t next, uint64_t first, const VHead *head, uint64_t unit, Files *f, char *err, size_t errlen) {
    if (parts_unit(w) != PART_DECIDE) unit = parts_unit(w);
    const uint64_t rows = in[0].rows, raw = parts_may(in, n, w, unit), wide = rows ? raw / rows + 1 : 1;
    uint64_t take = rows, at = 0;
    if (raw) {
        take = PART_ROWS;
        if (wide >= 4 * PART_BYTES / PART_ROWS) take = 4 * PART_BYTES / wide;      /* large values: the first pieces are not made for nothing */
        if (!take) take = 1;
    }
    PartJob j = {.in = in, .n = n, .w = w, .ids = ids, .next = next, .head = head ? head : w5_head, .rows = rows};
    pthread_mutex_init(&j.mu, NULL);
    V9Part tell; v9_part_begin(&tell, "packing", raw ? rows * PART_TELL : 0);
    if (tell.w) j.tell = &tell;
    const int threads = threads_for(w->threads);
    uint8_t none[32]; v9_sha256(none, 0, none);                      /* OpenSSL sets itself up in this thread: what a helper sets up is not freed at the end of the program */
    int tries = 0, rc = 0;
    if (raw && unit && unit != PART_DECIDE) {
        const uint64_t m = (rows + unit - 1) / unit;
        j.each = (rows + m - 1) / m;
        rc = parts_small(path, &j, rows, first, wide, threads, 0, f, err, errlen);
        at = rows;
    }
    int look = raw && unit == PART_DECIDE && !w->optimize;
    while (!rc && at < rows) {
        const uint64_t left = rows - at, m = take >= left ? 1 : (left + take - 1) / take;
        uint64_t size[PART_SIDE] = {0}, side = look ? 1 : parts_side((left + m - 1) / m, wide, threads);
        if (side > m) side = m;
        j.at = at; j.each = (left + m - 1) / m; j.size = size;        /* all of them about the same */
        const uint32_t had = f->n;
        for (uint64_t k = 0; k < side && !rc; k++) if (parts_from(&j, k) < rows && !files_new(f, path, "part", 0, 0, first + parts_from(&j, k), parts_from(&j, k + 1) - parts_from(&j, k))) rc = edit_fail(err, errlen, "no random bytes");
        if (rc) break;
        side = f->n - had;
        j.path = f->p + had;
        w5_map_room((int)side, threads, side, parts_one, &j);
        if (j.bad) { rc = edit_fail(err, errlen, "%s", j.why); break; }
        at = parts_from(&j, side);
        if (!raw) continue;
        uint64_t all = 0, most = 0;
        for (uint64_t k = 0; k < side; k++) { all += size[k]; if (size[k] > most) most = size[k]; }
        const double each = (double)all / (double)(at - j.at);       /* stored bytes of a row */
        const uint64_t fits = (uint64_t)((double)PART_BYTES / each), least = (uint64_t)((double)PART_LEAST / each) + 1;
        uint64_t to = fits < PART_ROWS ? fits : PART_ROWS;
        if (to < least) to = least;
        if (left < 2 * to && least >= PART_ROWS) to = left;          /* not worth a cut */
        if (!to) to = 1;
        if (tries < 3 && ((most > PART_BYTES + PART_BYTES / 2 && j.each > 1) || (all / side < PART_LEAST / 2 && j.each < left && to > j.each))) {      /* once more with another number of rows */
            v9_part_back(j.tell, (at - j.at) * PART_TELL); tries++; at = j.at;
            while (f->n > had) { f->n--; v9_unlink(f->p[f->n]); free(f->p[f->n]); }
        } else {
            tries = 0;
            if (look) {                                              /* the first piece is as it stays: now some small blobs of its rows */
                uint64_t of = (at * PART_BLOBS + PART_ROWS - 1) / PART_ROWS, heavy = size[0] * PART_BLOBS / PART_BYTES + 1;      /* a blob is 1/16 of the largest piece, in rows or in bytes */
                if (of < heavy) of = heavy;
                if (of > PART_BLOBS) of = PART_BLOBS;
                const uint64_t each = (at + of - 1) / of;
                const int yes = parts_try(path, &j, at, size[0], each, wide, threads, err, errlen);
                look = 0;
                if (yes < 0) rc = -1;
                if (yes > 0) {
                    v9_part_back(j.tell, at * PART_TELL);
                    while (f->n > had) { f->n--; v9_unlink(f->p[f->n]); free(f->p[f->n]); }
                    j.at = 0; j.each = each;
                    rc = parts_small(path, &j, rows, first, wide, threads, 0, f, err, errlen);
                    at = rows;
                }
            }
        }
        take = to;
    }
    pthread_mutex_destroy(&j.mu); v9_part_end(&tell);
    return rc ? -1 : 0;
}

/* ---------------------------------------------------------------- a table made of old segments and new images */

typedef struct { W5Seg s; int64_t file; } PartAt;                    /* file: the image of Files, or -1: the segment s stays, as s says */

static uint64_t parts_pad(uint64_t pos, uint64_t len) { const uint64_t a = len >= PART_ALIGN ? PART_PAGE : 8; return (a - pos % a) % a; }
/* a plain file of them, at path (which is not there yet). from: the file of the old ones, NULL: there are none. Its first generation says 2: there is no state before it (vcol undo) */
static int parts_file(const char *path, const char *from, const PartAt *p, uint32_t n, const Files *f, uint64_t rows, char *err, size_t errlen) {
    static const uint8_t zero[PART_PAGE] = {0};
    uint8_t bits[VCOL_TYPES_LEN] = {0}, h[HDR_READ];
    W5Seg *seg = (W5Seg *)edit_xcalloc(((size_t)n + 1) * sizeof *seg);
    int in = from ? v9_open(from, (O_RDONLY | O_CLOEXEC) | O_BINARY) : -1, to = v9_open(path, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(path)), rc = (from && in < 0) || to < 0;
    uint64_t pos = 0;
    if (!rc && f->n) rc = hdr_types_of((const char *const *)f->p, f->n, bits);
    if (!rc && in >= 0) { rc = hdr_get(in, h) <= 0; for (int q = 0; q < VCOL_TYPES_LEN && !rc; q++) bits[q] |= h[VCOL_OFF_TYPES + q]; }
    for (uint32_t k = 0; k < n && !rc; k++) {
        W5Seg s = p[k].s;
        int fd = in;
        if (p[k].file >= 0) {
            V9Stat st;
            if ((fd = v9_open(f->p[p[k].file], (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0 || v9_fstat(fd, &st)) rc = 1;
            else { s.off = 0; s.len = (uint64_t)st.st_size; s.nb = 0; }
        }
        const uint64_t pad = parts_pad(pos, s.len);
        if (!rc) rc = (pad && wall(to, zero, pad, pos)) || join_copy(fd, s.off, s.len, to, pos + pad);
        pos += pad;
        if (!rc && p[k].file >= 0) { uint8_t foot[FOOT]; rc = fec_read_all(fd, foot, FOOT, s.len - FOOT); s.footer_crc = box_crc(foot, FOOT); }
        if (fd >= 0 && fd != in) v9_close_fd(fd);
        s.off = pos; pos += s.len; memset(&s.page, 0, sizeof s.page); seg[k] = s;
    }
    uint64_t end = 0;
    if (!rc) rc = hdr_grow(to, bits) < 0 || box_list(to, pos, seg, n, NULL, 1, rows, 2, seg[0].len, NULL, &end);
    const int e = errno;
    if (in >= 0) v9_close_fd(in);
    if (to >= 0) v9_close_fd(to);
    free(seg);
    errno = e;
    if (rc) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); v9_unlink(path); }
    return rc ? -1 : 0;
}
/* a table written whole, at path (which is not there yet): one image as ever, or a file with several */
static int parts_new(const char *path, const W5In *in, uint32_t n, const W5Write *w, const uint64_t *ids, uint64_t next, const VHead *head, char *err, size_t errlen) {
    const uint64_t unit = ids || head ? 0 : PART_DECIDE;             /* a table that was there keeps its kind */
    if (!ids && !head && !parts_may(in, n, w, parts_unit(w))) return write_in(path, in, n, w, err, errlen);
    Files f = {0};
    int rc = parts_write(path, in, n, w, ids, next, 0, head, unit, &f, err, errlen);
    if (!rc && f.n == 1) {
        if (!w5_scratch) {                                           /* its bytes are on the disk before its name is there */
            const int fd = v9_open(f.p[0], (O_RDWR | O_CLOEXEC) | O_BINARY);
            if (fd < 0 || v9_fsync(fd)) rc = edit_fail(err, errlen, "%s: %s", path, strerror(errno));
            if (fd >= 0) v9_close_fd(fd);
        }
        if (!rc && v9_rename_replace(f.p[0], path)) rc = edit_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    else if (!rc) {
        PartAt *p = (PartAt *)edit_xcalloc(f.n * sizeof *p);
        for (uint32_t k = 0; k < f.n; k++) { p[k].file = k; p[k].s.row_start = f.first[k]; p[k].s.nrows = f.rows[k]; }
        rc = parts_file(path, NULL, p, f.n, &f, in[0].rows, err, errlen);
        free(p);
    }
    files_free(&f);
    return rc;
}

static int vt_parts(const char *path, const PartAt *p, uint32_t n, const Files *f, uint64_t rows, char *err, size_t errlen);      /* db/db.c */

/* ---------------------------------------------------------------- the clean-up of some pieces */

/* n rows of a column from row a on, as a reader sees them */
static int parts_column(W5Many *s, uint32_t k, uint64_t a, uint64_t n, const uint64_t *rows, W5In *o, W5Keep *keep, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (nested_type(w5set_col_dtype(s, k))) return native_in(s, k, rows, n, o, keep, err, errlen) || enum_whole(s, k, NULL, 0, o, keep, err, errlen) ? -1 : 0;
    uint32_t lc;
    W5R *r0 = w5set_home(s, k, &lc);
    W5Val v;
    if (w5set_values(s, k, a, n, &v, err, errlen)) return -1;
    int rc = val_in(r0, lc, &v, o, keep, err, errlen);
    w5v_free(&v);
    if (!rc) rc = enum_whole(s, k, NULL, 0, o, keep, err, errlen);
    return rc ? rc : yaml_in(s, k, rows, n, o, keep, err, errlen);
}
/* which segments of the only group show all their rows as they are stored: one[k] = 1, and the first of them is row view[k] of the table; live[k]: how many of its rows are shown.
 * 0: the table has another form (groups, columns that came or went, rows that are only in an image) */
static int parts_state(W5Many *s, uint8_t **one, uint64_t **view, uint64_t **live) {
    *one = NULL; *view = *live = NULL;
    const W5Over *o = s->ov;
    if (s->ngroups != 1 || !s->gseg || !s->gn[0] || s->ncols != w5r_ncols(s->gf[0][0]) || (o && o->nghost)) return 0;
    for (uint32_t c = 0; c < s->ncols; c++) if (s->col_group[c] != 0 || s->col_local[c] != c) return 0;
    const uint32_t n = s->gn[0]; const uint64_t *first = s->gfirst[0];
    uint8_t *w = *one = (uint8_t *)edit_xmalloc(n); uint64_t *v = *view = (uint64_t *)edit_xcalloc((n + 1ull) * 8), *l = *live = (uint64_t *)edit_xcalloc((n + 1ull) * 8);
    memset(w, 1, n);
    if (!o) { for (uint32_t k = 0; k < n; k++) { v[k] = first[k]; l[k] = first[k + 1] - first[k]; } v[n] = s->rows; return 1; }
    uint32_t k = 0;
    uint64_t last = 0;
    for (uint64_t q = 0; q < o->nrun; q++) {                         /* rising, else the rows moved */
        uint64_t a = o->run[q].phys, b = a + o->run[q].n;
        if (a < last || b > first[n]) return 0;
        last = b;
        while (a < b) { while (first[k + 1] <= a) k++; const uint64_t e = b < first[k + 1] ? b : first[k + 1]; l[k] += e - a; a = e; }
    }
    for (uint32_t z = 0; z < n; z++) { v[z + 1] = v[z] + l[z]; if (l[z] != first[z + 1] - first[z]) w[z] = 0; }
    if (v[n] != s->rows) return 0;
    for (uint32_t c = 0; c < s->ncols; c++) {
        const OvCol *x = &o->col[s->ov_col[c]];
        for (uint64_t q = 0; q < x->n; q++) if (x->c[q].phys < first[n]) w[w5set_seg(first, n, x->c[q].phys)] = 0;
    }
    return 1;
}
/* segments a..b written again as they are shown: images behind those of f */
static int parts_again(const char *path, W5Many *s, uint32_t a, uint32_t b, const uint64_t *view, const uint64_t *ids, uint64_t next, const W5Write *given, const VHead *head, Files *f, char *err, size_t errlen) {
    W5Many *x = join_view(path, s->gseg[0] + a, b - a, err, errlen);      /* without the changes: what the images themselves keep */
    if (!x) return -1;
    const uint64_t n = view[b] - view[a];
    W5Keep keep = {0}; Kept k; int rc = -1;
    W5In *in = (W5In *)edit_xcalloc((s->ncols + 1ull) * sizeof *in);
    uint64_t *rows = (uint64_t *)edit_xmalloc(n * 8 + 8);
    for (uint64_t q = 0; q < n; q++) rows[q] = view[a] + q;
    memset(&k, 0, sizeof k);
    if (edit_gather(x, &k, err, errlen)) goto out;
    if (k.cluster) { rc = 1; goto out; }                             /* a sorted table: the order of its rows counts through all of it */
    for (uint32_t c = 0; c < s->ncols; c++) if (parts_column(s, c, view[a], n, rows, &in[c], &keep, err, errlen)) goto out;
    W5Write w;
    with_kept(&w, given, &k, s->ncols, NULL);
    w.fec_pct = 0;
    rc = parts_write(path, in, s->ncols, &w, ids + view[a], next, view[a], head, parts_blobs(s), f, err, errlen);
out:
    w5b_keep_free(&keep); kept_free(&k); free(in); free(rows); w5set_close(x);
    return rc;
}
/* fold_go, when some pieces can stay. -> 0 done, 1: it has to be the whole table, -1. *sp is closed on 0. first, tail: the history that stays, from this entry of the log on */
static int parts_fold(const char *path, W5Many **sp, const W5Write *given, uint32_t first, int tail, const WJBuf *scopes, const VHead *head, uint8_t pct, char *err, size_t errlen) {
    W5Many *s = *sp;
    if (given->cluster_by || given->safe || w5_name_from || vt_plain(path) || hdr_in_set(head) || !s->gseg || s->ngroups != 1 || s->gn[0] < 2 || sf_is(s)) return 1;
    uint8_t *one; uint64_t *view, *live, *ids = NULL;
    IdMap m; memset(&m, 0, sizeof m);
    Files f = {0};
    PartAt *p = NULL;
    char *tmp = NULL;
    uint32_t np = 0, again = 0;
    int rc = 1;
    if (!parts_state(s, &one, &view, &live)) goto out;
    const uint32_t n = s->gn[0];
    const uint64_t unit = parts_blobs(s), few = (unit ? unit : PART_ROWS) / 2 + (unit ? 1 : 0), light = PART_BYTES / 2 / (unit ? PART_BLOBS : 1);      /* what counts as small */
    for (uint32_t k = 0; k < n; k++) {                               /* the rows behind a piece that is gone count their ids from it: the next one says them itself, or the one before says where to go on */
        if (live[k]) continue;
        uint32_t z = k + 1;
        while (z < n && !live[z]) z++;
        if (z == n) { z = k; while (z > 0 && !live[z]) z--; }
        one[z] = 0;
    }
    for (uint32_t k = 0; k + 1 < n; k++)                             /* two small ones side by side become one: a small table is one image after a clean-up, as ever */
        if (live[k] < few && live[k + 1] < few && s->gseg[0][k].len < light && s->gseg[0][k + 1].len < light) one[k] = one[k + 1] = 0;
    for (uint32_t k = 0; k < n; k++) again += !one[k];
    if (!again && !tail && !s->ov) goto out;                         /* nothing is old: somebody wants the table written anew */
    if (again == n || w5r_cluster(s->gf[0][0]) >= 0) goto out;
    /* what is left of a small one goes together with the next, or the one before */
    for (uint32_t a = 0; a < n; a++) {
        if (one[a]) continue;
        uint32_t b = a; uint64_t rows = 0;
        while (b < n && !one[b]) rows += live[b++];
        if (rows < few && b < n && live[b] < few && s->gseg[0][b].len < light) { one[b] = 0; again++; a--; continue; }
        if (rows < few && a && one[a - 1] && live[a - 1] < few && s->gseg[0][a - 1].len < light) { one[a - 1] = 0; again++; rows += live[a - 1]; }
        a = b;
    }
    if (again == n) goto out;
    rc = -1;
    if (ids_open(s, &m, err, errlen) || !(ids = ids_all(s, NULL, err, errlen))) goto out;
    W5Write w = *given;
    if (tail || w.order) w.order = NULL;
    for (uint32_t a = 0; a < n;) {
        if (one[a]) {
            p = (PartAt *)conv_xrealloc(p, (np + 1ull) * sizeof *p);
            p[np].s = s->gseg[0][a]; p[np].s.row_start = view[a]; p[np++].file = -1; a++;
            continue;
        }
        uint32_t b = a;
        while (b < n && !one[b]) b++;
        const uint32_t had = f.n;
        if (view[b] > view[a]) { rc = parts_again(path, s, a, b, view, ids, m.after[b - 1], &w, a ? NULL : head, &f, err, errlen); if (rc) goto out; rc = -1; }
        p = (PartAt *)conv_xrealloc(p, (np + (f.n - had) + 1ull) * sizeof *p);
        for (uint32_t q = had; q < f.n; q++) { memset(&p[np], 0, sizeof *p); p[np].s.row_start = f.first[q]; p[np].s.nrows = f.rows[q]; p[np++].file = q; }
        a = b;
    }
    if (!np || (view[n] && p[0].file < 0 && !vt_is(path) && p[0].s.off)) { rc = 1; goto out; }
    for (uint32_t k = 1; head->ident && k < np; k++) if (p[k].file < 0 && !p[k].s.off) { rc = 1; goto out; }      /* the image with the uid is always the first one */
    if (!(tmp = tmp_name(path, "new"))) { edit_fail(err, errlen, "no random bytes"); goto out; }
    if (tail) {
        const uint32_t had = f.n;
        if (first < s->ov->nlog && keep_history(&f, tmp, path, s->ov, first, 0, given, err, errlen)) goto out;
        if (scopes->n) {
            WJBuf meta = {0};
            js(&meta, "{\"kind\":\"scopes\",\"what\":\"scopes\",\"dummy\":1,\"scopes\":"); wjb_put(&meta, scopes->p, scopes->n); js(&meta, "}");
            const int bad = put_image(&f, tmp, 2, NULL, 0, &meta, given, err, errlen);
            free(meta.p);
            if (bad) goto out;
        }
        p = (PartAt *)conv_xrealloc(p, (np + (f.n - had) + 1ull) * sizeof *p);
        for (uint32_t q = had; q < f.n; q++) { memset(&p[np], 0, sizeof *p); p[np].s.row_start = f.first[q]; p[np].s.nrows = f.rows[q]; p[np].s.group = f.groups[q]; p[np].s.flags = f.flags[q]; p[np++].file = q; }
    }
    const uint64_t rows = view[n];
    if (vt_is(path)) {
        w5set_close(s); *sp = s = NULL;
        rc = vt_parts(path, p, np, &f, rows, err, errlen) || vt_publish(path, err, errlen) ? -1 : 0;
    } else {
        rc = parts_file(tmp, path, p, np, &f, rows, err, errlen);
        w5set_close(s); *sp = s = NULL;                              /* no handle on the file while it is replaced (Windows) */
        if (!rc && pct) rc = fec_add_held(tmp, pct, err, errlen);
        if (!rc && rename_held(tmp, path)) rc = edit_fail(err, errlen, "%s: %s", path, strerror(errno));
        if (rc) v9_unlink(tmp);
    }
out:
    free(tmp); free(p); free(one); free(view); free(live); free(ids); ids_free(&m); files_free(&f);
    return rc;
}
