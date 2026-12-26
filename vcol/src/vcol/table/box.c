/* table/box.c: containers, and several segments read as one table. Part of vcol.c, which includes it. */

/* Containers and reading several segments as one table, see w5box.h. */

#define ENTRY 48
#define FOOT 72
#define SEG_LEAST (56 + 32 + FOOT + ENTRY)                          /* what one segment takes in a file at least, with its entry: nothing is reserved for more than there can be */
#define VERSION 3                                                    /* the list in one piece; only read */
#define VERSION_CHANGES 4                                            /* the same, and it holds change or history segments */
#define VERSION_PAGES 6                                              /* the list in pages. 5 is a database file */
#define PAGE_REF 24                                                  /* a page in the root of a list */
#define PAGE_SEGS 64
#define BOUND 24

static inline int cmp_row(const void *a, const void *b) { const W5Seg *x = a, *y = b; return x->row_start < y->row_start ? -1 : x->row_start > y->row_start; }

/* ---------------------------------------------------------------- lists in pages (SPEC 15.1): segments here, dead ranges in db.c
 * Every entry knows the page it was read from. A page whose entries are all there still, one after the other, stays where it is in the file; only the others are written */
typedef struct { uint32_t at, n; int old; } PageRun;
#define PG_OF(base, stride, k) ((const W5Page *)(const void *)((const uint8_t *)(base) + (size_t)(k) * (stride)))
static uint32_t page_whole(const void *pg, size_t stride, uint32_t at, uint32_t n) {      /* entries of the page that begins at entry `at`, 0: it is not whole */
    const W5Page *p = PG_OF(pg, stride, at);
    if (!p->off || !p->n || p->n > n - at) return 0;
    for (uint32_t k = 1; k < p->n; k++) if (PG_OF(pg, stride, at + k)->off != p->off) return 0;
    return p->n;
}
/* pg: the page of entry 0, that of the next one lies stride bytes further. A small page beside entries that are written is written with them, so that small ones do not add up */
static PageRun *page_runs(const void *pg, size_t stride, uint32_t n, uint32_t most, uint32_t *out) {
    PageRun *r = (PageRun *)box_xcalloc(((size_t)n + 1) * sizeof *r);
    uint32_t m = 0;
    for (uint32_t k = 0; k < n;) {
        uint32_t w = page_whole(pg, stride, k, n);
        const int beside = (m && !r[m - 1].old) || (w && k + w < n && !page_whole(pg, stride, k + w, n)), small = w && w < most / 2;
        if (w && !(small && beside)) { r[m++] = (PageRun){k, w, 1}; k += w; continue; }
        if (!w) w = 1;
        for (; w; w--, k++) { if (!m || r[m - 1].old || r[m - 1].n == most) r[m++] = (PageRun){k, 0, 0}; r[m - 1].n++; }
    }
    *out = m;
    return r;
}
static void seg_know(int fd, W5Seg *s);
#define BOUND_READ (1u << 20)                                        /* a column of so many bytes is read for its bounds when no table has them */
#define BOUND_COLS 256
/* the bounds of column k of a segment. tables: only when its level tables say them. 0: it has none */
static int seg_bound(W5R *r, uint32_t k, int tables, W5Bound *b, int *rising) {
    uint32_t nc;
    if (k >= w5r_ncols(r)) return 0;
    const uint32_t i = w5r_named(r, k);
    const V5Col *c = &w5r_cols(r, &nc)[i];
    char e[128];
    memset(b, 0, sizeof *b);
    b->col = k; b->unit = 255;
    if (c->dtype == 0x43) { const int u = dt_unit(r, i); if (u >= 0) b->unit = (uint8_t)u; }
    const int uc = w5r_kid(r, i, rd2_UNIQUE);
    if (c->dtype == 0x43 && b->unit != 255 && !c->rank && uc >= 0 && w5r_kid(r, i, rd2_INDEX) >= 0) {      /* a time tree is in order */
        const uint64_t n = w5r_cols(r, &nc)[uc].rows;
        uint8_t *t = tables ? NULL : w5r_raw(r, (uint32_t)uc, &(uint64_t){0}, &n, 1, e, sizeof e);
        W5TimeTree *tt = t ? w5tt_open(t, n, e, sizeof e) : NULL;
        W5DateTime x, y; int64_t p, q;
        const uint32_t u = tt ? w5tt_count(tt) : 0;
        const int ok = u && !w5tt_reverse(tt, 0, &x) && !w5tt_reverse(tt, u - 1, &y) && !w5_dt_to_epoch(&x, b->unit, &p) && !w5_dt_to_epoch(&y, b->unit, &q) && p <= q;
        if (tt) w5tt_close(tt);
        free(t);
        if (ok) { b->kind = 3; b->lo = (uint64_t)p; b->hi = (uint64_t)q; }
        return ok;
    }
    char kind = w5r_ends_of(r, k, &b->lo, &b->hi, rising);
    if (!kind) {                                                     /* a small column has no tables */
        kind = tables ? 0 : plain_kind(r, i);
        uint8_t *x = kind && c->rows && c->rows <= BOUND_READ / c->width ? w5r_raw(r, i, &(uint64_t){0}, &c->rows, 1, e, sizeof e) : NULL;
        if (!x) return 0;
        if (kind == 'f') { double lo = INFINITY, hi = -INFINITY; vk()->minmaxf(x, c->rows, (unsigned)c->width, &lo, &hi); memcpy(&b->lo, &lo, 8); memcpy(&b->hi, &hi, 8); }
        else vk()->minmax(x, c->rows, (unsigned)c->width, kind == 'i', &b->lo, &b->hi);
        free(x);
    }
    b->kind = kind == 'i' ? 0 : kind == 'u' ? 1 : 2;
    return 1;
}
static int cmp_bound(const void *a, const void *b) { const W5Bound *x = (const W5Bound *)a, *y = (const W5Bound *)b; return x->col < y->col ? -1 : x->col > y->col; }
/* the bounds of a segment that is in the file: of W5SEG_BOUNDS columns at most, first of those whose values rise, then of the first ones */
static void seg_know(int fd, W5Seg *s) {
    char e[128];
    W5R *r = w5r_open_part(fd, NULL, s->off + s->len, s->off, s->len, 2, e, sizeof e);
    if (!r) return;
    const uint32_t nc = w5r_ncols(r) < BOUND_COLS ? w5r_ncols(r) : BOUND_COLS;
    int rising = 0;
    if (nc > W5SEG_BOUNDS) for (uint32_t k = 0; k < nc && s->nb < W5SEG_BOUNDS; k++) if (seg_bound(r, k, 1, &s->b[s->nb], &rising) && rising) s->nb++;
    for (uint32_t k = 0; k < nc && s->nb < W5SEG_BOUNDS; k++) {
        int had = 0;
        for (uint32_t q = 0; q < s->nb; q++) had |= s->b[q].col == k;
        if (!had && seg_bound(r, k, 0, &s->b[s->nb], &rising)) s->nb++;
    }
    for (uint32_t k = s->nb; k < W5SEG_BOUNDS; k++) memset(&s->b[k], 0, sizeof s->b[k]);
    qsort(s->b, s->nb, sizeof *s->b, cmp_bound);
    w5r_close(r);
}
static const W5Bound *seg_has(const W5Seg *s, uint32_t col) { for (uint32_t k = 0; k < s->nb; k++) if (s->b[k].col == col) return &s->b[k]; return NULL; }
static uint64_t seg_page_len(const W5Seg *s, uint32_t n) { uint64_t len = (uint64_t)n * ENTRY; for (uint32_t k = 0; k < n; k++) len += (uint64_t)s[k].nb * BOUND; return len; }
static void seg_page_out(const W5Seg *s, uint32_t n, uint8_t *p) {   /* the entries, then the bounds of all of them */
    uint8_t *b = p + (uint64_t)n * ENTRY;
    for (uint32_t k = 0; k < n; k++, p += ENTRY) {
        memcpy(p, &s[k].off, 8); memcpy(p + 8, &s[k].len, 8); memcpy(p + 16, &s[k].row_start, 8); memcpy(p + 24, &s[k].nrows, 8);
        memcpy(p + 32, &s[k].group, 4); memcpy(p + 36, &s[k].flags, 4); memcpy(p + 40, &s[k].footer_crc, 4); memcpy(p + 44, &s[k].nb, 4);
        for (uint32_t q = 0; q < s[k].nb; q++, b += BOUND) { const W5Bound *x = &s[k].b[q]; memcpy(b, &x->lo, 8); memcpy(b + 8, &x->hi, 8); memcpy(b + 16, &x->col, 4); b[20] = x->kind; b[21] = x->unit; b[22] = b[23] = 0; }
    }
}
/* the pages of this list that are not in the file yet, from *pos on (a multiple of 8), and its root, free(): PAGE_REF bytes for each of the *np pages. The bounds of segments that
 * no page has yet are looked up in the file. -> 0, or -1 and errno */
static int segs_save(int fd, uint64_t *pos, W5Seg *s, uint32_t n, uint8_t **root, uint32_t *np) {
    uint32_t m;
    for (uint32_t k = 0; k < n; k++) if (!s[k].page.off && !s[k].flags && !s[k].nb) seg_know(fd, &s[k]);
    PageRun *r = page_runs(&s->page, sizeof *s, n, PAGE_SEGS, &m);
    uint8_t *o = (uint8_t *)box_xcalloc((uint64_t)m * PAGE_REF + 1), *b = (uint8_t *)box_xmalloc(PAGE_SEGS * (ENTRY + W5SEG_BOUNDS * BOUND));
    int rc = 0;
    for (uint32_t k = 0; k < m && !rc; k++) {
        W5Seg *x = &s[r[k].at];
        const uint64_t len = seg_page_len(x, r[k].n);
        seg_page_out(x, r[k].n, b);
        W5Page p = {*pos, (uint32_t)len, r[k].n, box_crc(b, len), 0};
        if (r[k].old && x->page.len == p.len && x->page.crc == p.crc) p = x->page;
        else { rc = wall(fd, b, len, *pos); *pos += len; }
        for (uint32_t q = 0; q < r[k].n; q++) x[q].page = p;
        memcpy(o + (uint64_t)k * PAGE_REF, &p, PAGE_REF);
    }
    free(b); free(r);
    if (rc) { free(o); return -1; }
    *root = o; *np = m;
    return 0;
}
static void seg_entry(const uint8_t *e, W5Seg *s) {
    s->off = box_g64(e); s->len = box_g64(e + 8); s->row_start = box_g64(e + 16); s->nrows = box_g64(e + 24); s->group = box_g32(e + 32); s->flags = box_g32(e + 36); s->footer_crc = box_g32(e + 40);
}
/* n segments from the np pages of a root; the pages end before most. buf NULL: from the file fd. What an entry says of its segment is for the caller to judge */
static int segs_load(const uint8_t *buf, int fd, uint64_t most, const uint8_t *root, uint32_t np, W5Seg *s, uint32_t n, char *err, size_t errlen) {
    uint32_t at = 0;
    uint8_t *own = buf ? NULL : (uint8_t *)box_xmalloc(PAGE_SEGS * (ENTRY + W5SEG_BOUNDS * BOUND));
    const char *bad = NULL;
    for (uint32_t k = 0; k < np && !bad; k++) {
        W5Page p;
        memcpy(&p, root + (uint64_t)k * PAGE_REF, PAGE_REF);
        if (!p.off || p.off % 8 || p.zero || !p.n || p.n > PAGE_SEGS || p.n > n - at || p.len < p.n * ENTRY || p.len > p.n * (ENTRY + W5SEG_BOUNDS * BOUND) || p.off > most || p.len > most - p.off) { bad = "bad page of a segment list"; break; }
        if (own && v9_pread(fd, own, p.len, p.off) != (int64_t)p.len) { bad = "read failed"; break; }
        const uint8_t *e = own ? own : buf + p.off, *b = e + (uint64_t)p.n * ENTRY, *z = e + p.len;
        if (box_crc(e, p.len) != p.crc) { bad = "segment list CRC mismatch"; break; }
        for (uint32_t q = 0; q < p.n && !bad; q++, e += ENTRY) {
            W5Seg *x = &s[at++];
            seg_entry(e, x);
            x->page = p; x->nb = box_g32(e + 44);
            if (x->nb > W5SEG_BOUNDS || (x->nb && x->flags) || (uint64_t)(z - b) < (uint64_t)x->nb * BOUND) { bad = "bad segment entry"; break; }
            for (uint32_t i = 0; i < x->nb; i++, b += BOUND) {
                W5Bound *y = &x->b[i];
                y->lo = box_g64(b); y->hi = box_g64(b + 8); y->col = box_g32(b + 16); y->kind = b[20]; y->unit = b[21];
                if (y->kind > 3 || (y->unit > 9 && y->unit != 255) || b[22] || b[23] || (i && y->col <= x->b[i - 1].col) || !bits_rise("iufi"[y->kind], y->lo, y->hi)) { bad = "bad bounds of a segment"; break; }
            }
        }
        if (!bad && b != z) bad = "bad page of a segment list";
    }
    free(own);
    if (!bad && at != n) bad = "the pages of a segment list do not fit";
    return bad ? box_fail(err, errlen, "%s", bad) : 0;
}
typedef struct { uint64_t a, b; } box_Span;
static inline int cmp_span(const void *x, const void *y) { const box_Span *a = x, *b = y; return a->a < b->a ? -1 : a->a > b->a; }
static void spans_sort(box_Span *s, uint32_t n) { for (uint32_t k = 1; k < n; k++) if (s[k].a < s[k - 1].a) { qsort(s, n, sizeof *s, cmp_span); return; } }
/* no two segments of the file overlap (those in a write-ahead log are left out), and those of every group tile the rows. NULL, or what is wrong */
static const char *segs_wrong(const W5Seg *s, uint32_t n, uint32_t ng, uint64_t rows) {
    box_Span *by = (box_Span *)box_xmalloc(((size_t)n + 1) * sizeof *by);
    uint64_t *pos = (uint64_t *)box_xcalloc((size_t)ng * 8);
    const char *bad = NULL;
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) if (!s[k].reserved) by[m++] = (box_Span){s[k].off, s[k].off + s[k].len};
    spans_sort(by, m);
    for (uint32_t k = 1; k < m && !bad; k++) if (by[k - 1].b > by[k].a) bad = "segments overlap";
    for (uint32_t k = 0; k < n; k++) by[k] = (box_Span){s[k].row_start, k};
    spans_sort(by, n);
    for (uint32_t k = 0; k < n && !bad; k++) {
        const W5Seg *x = &s[by[k].b];
        if (x->flags) continue;
        if (x->row_start != pos[x->group]) bad = "a group's segments do not tile the rows";
        pos[x->group] += x->nrows;
    }
    for (uint32_t g = 0; g < ng && !bad; g++) if (pos[g] != rows) bad = "a group does not cover every row";
    free(by); free(pos);
    return bad;
}

/* the trailer that ends at `end` of buf; fixed: 72 bytes to use in its place (repair) */
static inline int trailer_in(const uint8_t *buf, int fd, uint64_t size, uint64_t end, const uint8_t *fixed, W5Trailer *o, char *err, size_t errlen);
static inline int trailer_at(const uint8_t *buf, uint64_t size, uint64_t end, const uint8_t *fixed, W5Trailer *o, char *err, size_t errlen) { return trailer_in(buf, -1, size, end, fixed, o, err, errlen); }
/* buf NULL: from the file fd, of which only the trailer, the list and the footers are read */
static inline int trailer_in(const uint8_t *buf, int fd, uint64_t size, uint64_t end, const uint8_t *fixed, W5Trailer *o, char *err, size_t errlen) {
    uint8_t last[W5BOX_TRAILER], foot[FOOT];
    memset(o, 0, sizeof *o);
    if (end < W5BOX_TRAILER + ENTRY || end > size) return box_fail(err, errlen, "no trailer here");
    if (!buf && !fixed && v9_pread(fd, last, W5BOX_TRAILER, end - W5BOX_TRAILER) != W5BOX_TRAILER) return box_fail(err, errlen, "read failed");
    const uint8_t *t = fixed ? fixed : buf ? buf + end - W5BOX_TRAILER : last;
    if (memcmp(t, "VCLT", 4) || memcmp(t + 64, "TRLCVCLV", 8)) return box_fail(err, errlen, "no trailer here");
    if (box_crc(t, 60) != box_g32(t + 60)) return box_fail(err, errlen, "trailer CRC mismatch");
    uint16_t ver = box_g16(t + 4), res = box_g16(t + 6);
    uint64_t sz = box_g64(t + 8), gen = box_g64(t + 16), prev = box_g64(t + 24), eoff = box_g64(t + 32), rows = box_g64(t + 48);
    uint32_t n = box_g32(t + 40), ng = box_g32(t + 44), ecrc = box_g32(t + 56);
    if (ver == 5) return box_fail(err, errlen, "this is a database file: name one of its tables");
    if ((ver != VERSION && ver != VERSION_CHANGES && ver != VERSION_PAGES) || res) return box_fail(err, errlen, "unsupported trailer version");
    const int paged = ver == VERSION_PAGES;
    if (sz != end || gen < 1 || eoff % 8 || n < 1 || ng < 1 || ng > n || rows < 1 || n > end / SEG_LEAST || eoff > end - W5BOX_TRAILER || prev > eoff || prev < 1) return box_fail(err, errlen, "bad trailer fields");
    const uint64_t rlen = end - W5BOX_TRAILER - eoff;                /* the list itself, or the root of its pages */
    if (paged ? rlen % PAGE_REF || !rlen || rlen / PAGE_REF > n || n > rlen / PAGE_REF * PAGE_SEGS : rlen != (uint64_t)n * ENTRY) return box_fail(err, errlen, "bad trailer fields");
    uint8_t *list = buf ? NULL : (uint8_t *)box_xmalloc(rlen);
    if (list && v9_pread(fd, list, rlen, eoff) != (int64_t)rlen) { free(list); return box_fail(err, errlen, "read failed"); }
    const uint8_t *ent = buf ? buf + eoff : list;
    if (box_crc(ent, rlen) != ecrc) { free(list); return box_fail(err, errlen, "segment list CRC mismatch"); }
    W5Seg *s = (W5Seg *)box_xcalloc(n * sizeof *s);
    uint32_t flagged = 0;
    if (paged && segs_load(buf, fd, eoff, ent, (uint32_t)(rlen / PAGE_REF), s, n, err, errlen)) { free(list); free(s); return -1; }
    for (uint32_t k = 0; k < n; k++) {
        const uint8_t *e = ent + (uint64_t)k * ENTRY;
        const uint32_t rv = paged ? 0 : box_g32(e + 44);
        if (!paged) seg_entry(e, &s[k]);
        const uint32_t fl = s[k].flags;
        flagged += fl != 0;
        if (fl > 2 || (fl && (ver == VERSION || s[k].group || s[k].row_start)) || rv || s[k].off % 8 || s[k].len < 56 + 32 + FOOT || s[k].off > eoff || s[k].len > eoff - s[k].off || s[k].nrows < 1 || s[k].group >= ng || s[k].row_start > rows || (!fl && s[k].nrows > rows - s[k].row_start))
            { free(list); free(s); return box_fail(err, errlen, "bad segment entry"); }
        if (!buf && v9_pread(fd, foot, FOOT, s[k].off + s[k].len - FOOT) != FOOT) { free(list); free(s); return box_fail(err, errlen, "read failed"); }
        if (box_crc(buf ? buf + s[k].off + s[k].len - FOOT : foot, FOOT) != s[k].footer_crc) { free(list); free(s); return box_fail(err, errlen, "segment footer does not match the list"); }
    }
    free(list);
    if (!paged && (ver == VERSION_CHANGES) != (flagged != 0)) { free(s); return box_fail(err, errlen, "bad trailer version for its segments"); }
    const char *wrong = segs_wrong(s, n, ng, rows);
    if (wrong) { free(s); return box_fail(err, errlen, "%s", wrong); }
    o->gen = gen; o->prev = prev; o->entries_off = eoff; o->rows = rows; o->end = end; o->ngroups = ng; o->nseg = n; o->seg = s;
    return 0;
}
void w5box_trailer_free(W5Trailer *t) { free(t->seg); t->seg = NULL; }

/* ---- which state of a plain file is read. Who opens one looks once (plain_end), and everything below uses that */
static __thread const char *open_path;                               /* the very pointer, not its text */
static __thread PlainEnd open_at;
static uint64_t box_end(int fd, const char *path, uint64_t raw) {
    if (open_path == path) return open_at.end;
    if (mark_own && !strcmp(mark_own, path)) return w5_fec_logical_end_fd(fd, raw);
    PlainEnd e;
    plain_end(fd, path, &e);
    return e.end;
}
static uint64_t box_len(const char *path) { return open_path == path && open_at.live ? open_at.end : 0; }      /* for w5r_open: 0 is the whole file */
typedef struct { int fd; const char *path; PlainEnd at; } BoxPin;
static int pin_begin(const char *path, BoxPin *p) {                  /* -> 0: nothing to pin, the path is opened as it is */
    if (vt_is(path) || open_path == path || (mark_own && !strcmp(mark_own, path))) return 0;
    p->fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (p->fd < 0) return 0;
    p->path = open_path; p->at = open_at;
    PlainEnd e;
    plain_end(p->fd, path, &e);
    open_path = path; open_at = e;
    return 1;
}
static int pin_end(const char *path, BoxPin *p, int good) {          /* -> 1: what was read is one state. 0: the file was replaced, or changed while it could not be read: again */
    const uint64_t seq = open_at.seq;
    open_path = p->path; open_at = p->at;
    const int one = same_file(p->fd, path) && (good || mark_no(path) == seq);
    v9_close_fd(p->fd);
    return one;
}

int w5box_is(const char *path) {
    if (vt_is(path)) { int t = vt_there(path); if (!t) errno = ENOENT; return t > 0 ? 1 : -1; }
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return -1;
    V9Stat st;
    uint8_t b[8];
    int r = 0;
    if (!v9_fstat(fd, &st)) {
        uint64_t end = box_end(fd, path, (uint64_t)st.st_size);
        if (end >= W5BOX_TRAILER && v9_pread(fd, b, 8, end - 8) == 8) r = !memcmp(b, "TRLCVCLV", 8);
    }
    v9_close_fd(fd);
    return r;
}
int w5box_trailer(const char *path, W5Trailer *t, char *err, size_t errlen) {
    if (vt_is(path)) return vt_trailer(path, t, err, errlen);
    int fd = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat st;
    int rc;
    uint8_t b[8];
    if (v9_fstat(fd, &st)) { rc = box_fail(err, errlen, "%s: %s", path, strerror(errno)); v9_close_fd(fd); return rc; }
    const uint64_t end = box_end(fd, path, (uint64_t)st.st_size);
    if (end < W5BOX_TRAILER) rc = box_fail(err, errlen, "truncated file");
    else if (v9_pread(fd, b, 8, end - 8) != 8) rc = box_fail(err, errlen, "%s: %s", path, strerror(errno));
    else if (memcmp(b, "TRLCVCLV", 8)) rc = box_fail(err, errlen, "not a container (no trailer): if an append was interrupted, run repair");
    else rc = trailer_in(NULL, fd, end, end, NULL, t, err, errlen);
    v9_close_fd(fd);
    return rc;
}

static int state_in(const char *path, W5State *s, char *err, size_t errlen) {
    memset(s, 0, sizeof *s);
    int box = w5box_is(path);
    if (box < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (box) {
        W5Trailer t;
        if (w5box_trailer(path, &t, err, errlen)) return -1;
        s->gen = t.gen; s->size = t.end; s->rows = t.rows; s->ngroups = t.ngroups; s->nseg = t.nseg; s->seg = t.seg;
        return 0;
    }
    W5R *r = w5r_open(path, 0, box_len(path), 2, err, errlen);
    if (!r) return -1;
    s->rows = w5r_rows(r);
    w5r_close(r);
    box_Map m;
    if (map_file(path, &m, err, errlen)) return -1;
    s->size = box_end(m.fd, path, m.n); s->ngroups = 1; s->nseg = 1;
    if (s->size > m.n || s->size < FOOT) { unmap(&m); return box_fail(err, errlen, "the file changed while it was read"); }
    s->seg = (W5Seg *)box_xcalloc(sizeof *s->seg);
    s->seg[0].len = s->size; s->seg[0].nrows = s->rows;
    s->seg[0].footer_crc = box_crc(m.p + s->size - FOOT, FOOT);
    unmap(&m);
    return 0;
}

int w5box_state(const char *path, W5State *s, char *err, size_t errlen) {
    for (int k = 0;; k++) {
        BoxPin p;
        const int pinned = pin_begin(path, &p), rc = state_in(path, s, err, errlen);
        if (!pinned || pin_end(path, &p, !rc) || k > 1000) return rc;
        free(s->seg); s->seg = NULL;
    }
}

/* the list of the segments at pos and the trailer behind it. -> 0, or -1 and errno */
static int box_list(int fd, uint64_t pos, W5Seg *segs, uint32_t ns, uint32_t ng, uint64_t rows, uint64_t gen, uint64_t prev, uint64_t *list, uint64_t *fin) {
    static const uint8_t zero[8] = {0};
    const uint64_t pad = (8 - pos % 8) % 8;
    const uint16_t ver = VERSION_PAGES;
    uint8_t *root; uint32_t np;
    if (wall(fd, zero, pad, pos)) return -1;
    pos += pad;
    if (segs_save(fd, &pos, segs, ns, &root, &np)) return -1;
    const uint64_t eoff = pos, rlen = (uint64_t)np * PAGE_REF, end = pos + rlen + W5BOX_TRAILER;
    const int bad = wall(fd, root, rlen, pos);
    const uint32_t ecrc = box_crc(root, rlen);
    uint8_t t[W5BOX_TRAILER] = {0};
    pos += rlen;
    free(root);
    if (bad) return -1;
    memcpy(t, "VCLT", 4); memcpy(t + 4, &ver, 2); memcpy(t + 8, &end, 8); memcpy(t + 16, &gen, 8); memcpy(t + 24, &prev, 8); memcpy(t + 32, &eoff, 8);
    memcpy(t + 40, &ns, 4); memcpy(t + 44, &ng, 4); memcpy(t + 48, &rows, 8); memcpy(t + 56, &ecrc, 4);
    const uint32_t tc = box_crc(t, 60);
    memcpy(t + 60, &tc, 4); memcpy(t + 64, "TRLCVCLV", 8);
    if (v9_fsync(fd)) return -1;                                         /* the data and the list are on disk before the trailer that makes them visible */
    if (wall(fd, t, W5BOX_TRAILER, pos) || v9_fsync(fd)) return -1;
    if (list) *list = eoff;
    *fin = end;
    return 0;
}
static int append_to(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, const W5State *known, W5Trailer *after, char *err, size_t errlen);
int w5box_append_ex(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen) {
    return w5box_append_fl(path, files, row_start, nrows, groups, NULL, n, new_ngroups, rows, expect, gen, err, errlen);
}
int w5box_append_fl(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen) {
    const int mark = mark_begin(path);
    if (mark < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    const int rc = append_to(path, files, row_start, nrows, groups, flags, n, new_ngroups, rows, expect, gen, NULL, NULL, err, errlen);
    if (rc && mark) {                                                /* as it was */
        int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY); V9Stat st;
        if (fd >= 0) { if (!v9_fstat(fd, &st) && (uint64_t)st.st_size > mark_size && w5_fec_logical_end_fd(fd, (uint64_t)st.st_size) != mark_size && v9_ftruncate(fd, mark_size)) {} v9_close_fd(fd); }
    }
    if (mark) mark_end();
    return rc;
}
/* known: the state of the file, read by a caller that has held its lock ever since; after: the state it is in then. Both may be NULL */
static int append_to(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, const uint32_t *groups, const uint32_t *flags, uint32_t n, uint32_t new_ngroups, uint64_t rows, uint64_t expect, uint64_t *gen, const W5State *known, W5Trailer *after, char *err, size_t errlen) {
    if (vt_is(path)) return vt_append(path, files, row_start, nrows, groups, flags, n, new_ngroups, rows, gen, err, errlen) || (after && w5box_trailer(path, after, err, errlen)) ? -1 : 0;
    W5State st;
    if (known) { st = *known; st.seg = (W5Seg *)box_xmalloc((st.nseg + 1ull) * sizeof *st.seg); memcpy(st.seg, known->seg, st.nseg * sizeof *st.seg); }
    else if (w5box_state(path, &st, err, errlen)) return -1;
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) { free(st.seg); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    V9Stat sb;
    v9_fstat(fd, &sb);
    uint64_t raw_size = (uint64_t)sb.st_size;
    uint64_t size = w5_fec_logical_end_fd(fd, raw_size);
    if ((size != expect && raw_size != expect) || size != st.size) { v9_close_fd(fd); free(st.seg); return box_fail(err, errlen, "the file changed while it was being appended to"); }
    if (size != raw_size && v9_ftruncate(fd, size)) { v9_close_fd(fd); free(st.seg); return box_fail(err, errlen, "truncate failed"); }
    uint32_t ng = new_ngroups ? new_ngroups : st.ngroups;
    if (ng < st.ngroups) { v9_close_fd(fd); free(st.seg); return box_fail(err, errlen, "cannot reduce column groups on append"); }
    W5Seg *segs = (W5Seg *)box_xcalloc((st.nseg + n) * sizeof *segs);
    memcpy(segs, st.seg, st.nseg * sizeof *segs);
    uint32_t ns = st.nseg;
    uint64_t pos = size;
    static const uint8_t zero[8] = {0};
    for (uint32_t k = 0; k < n; k++) {
        uint64_t pad = (8 - pos % 8) % 8;
        if (wall(fd, zero, pad, pos)) goto io;
        pos += pad;
        box_Map m;
        if (map_file(files[k], &m, err, errlen)) { v9_close_fd(fd); free(segs); free(st.seg); return -1; }
        uint64_t flen = w5_fec_logical_end_buf(m.p, m.n);
        if (flen < FOOT || wall(fd, m.p, flen, pos)) { unmap(&m); goto io; }
        segs[ns].off = pos; segs[ns].len = flen; segs[ns].row_start = row_start[k]; segs[ns].nrows = nrows[k]; segs[ns].group = groups ? groups[k] : 0; segs[ns].flags = flags ? flags[k] : 0;
        if (segs[ns].group >= ng) { unmap(&m); v9_close_fd(fd); free(segs); free(st.seg); return box_fail(err, errlen, "bad column group"); }
        segs[ns].footer_crc = box_crc(m.p + flen - FOOT, FOOT);
        ns++;
        pos += flen;
        unmap(&m);
    }
    uint64_t end, g = st.gen + 1, eoff;
    if (box_list(fd, pos, segs, ns, ng, rows, g, size, &eoff, &end)) goto io;
    VLOG_COUNT(VCOL_COUNT_BYTES_WRITTEN, end - size);
    v9_close_fd(fd); free(st.seg);
    if (after) { memset(after, 0, sizeof *after); after->gen = g; after->prev = size; after->entries_off = eoff; after->rows = rows; after->end = end; after->ngroups = ng; after->nseg = ns; after->seg = segs; }
    else free(segs);
    if (gen) *gen = g;
    return 0;
io:
    box_fail(err, errlen, "%s: %s", path, strerror(errno));
    v9_close_fd(fd); free(segs); free(st.seg);
    return -1;
}
int w5box_append(const char *path, const char *const *files, const uint64_t *row_start, const uint64_t *nrows, uint32_t n, uint64_t rows, uint64_t expect, uint64_t *gen, char *err, size_t errlen) {
    return w5box_append_ex(path, files, row_start, nrows, NULL, n, 0, rows, expect, gen, err, errlen);
}

/* the image is whole, and no value lies outside the bounds that the list gives for it */
static int seg_true(W5R *r, const W5Seg *s, char *err, size_t errlen) {
    if (w5r_verify(r, err, errlen)) return -1;
    for (uint32_t k = 0; k < s->nb; k++) {
        W5Bound b; int rising;
        if (!seg_bound(r, s->b[k].col, 0, &b, &rising) || b.kind != s->b[k].kind || b.unit != s->b[k].unit) return box_fail(err, errlen, "bounds of a column that has none like them");
        const char kind = "iufi"[b.kind];
        if (bits_before(kind, b.lo, s->b[k].lo) || bits_before(kind, s->b[k].hi, b.hi)) return box_fail(err, errlen, "a value outside the bounds of its segment");
    }
    return 0;
}
static inline int verify_ranges(const char *path, const W5Seg *s, uint32_t n, char *err, size_t errlen) {
    for (uint32_t k = 0; k < n; k++) {
        W5R *r = w5r_open(path, s[k].off, s[k].len, 2, err, errlen);
        if (!r) return -1;
        int rc = seg_true(r, &s[k], err, errlen);
        w5r_close(r);
        if (rc) return -1;
    }
    return 0;
}
/* where the list of a generation begins in the file. Its new pages stand one after the other before the root, the others are those the generation before has (older NULL: there is none) */
static int list_start(const W5Trailer *t, const W5Trailer *older, uint64_t *start) {
    uint64_t at = 0;
    *start = t->entries_off;
    for (uint32_t k = 0; k < t->nseg; k += t->seg[k].page.n) {
        const W5Page *p = &t->seg[k].page;
        if (!p->off) return 0;                                       /* a list in one piece */
        if (p->off < t->prev) { if (at || !older || k >= older->nseg || memcmp(p, &older->seg[k].page, sizeof *p)) return -1; continue; }
        if (!at) *start = p->off; else if (p->off != at) return -1;
        at = p->off + p->len;
    }
    return at && at != t->entries_off ? -1 : 0;
}
static int seg_same(const W5Seg *a, const W5Seg *b) { return !memcmp(a, b, offsetof(W5Seg, page)); }
static int ov_check(const char *path, char *err, size_t errlen);
static inline int chain(const uint8_t *buf, uint64_t size, const char *path, uint64_t *gens, uint32_t *segs, uint64_t *rows, char *err, size_t errlen) {
    W5Trailer cur, newer, older;
    if (trailer_at(buf, size, size, NULL, &cur, err, errlen)) return -1;
    if (cur.gen > size / W5BOX_TRAILER) { w5box_trailer_free(&cur); return box_fail(err, errlen, "more generations than the file has room for"); }
    box_Span *cover = (box_Span *)box_xmalloc((cur.nseg + cur.gen + 2) * sizeof *cover);
    uint32_t nc = 0;
    for (uint32_t k = 0; k < cur.nseg; k++) cover[nc++] = (box_Span){cur.seg[k].off, cur.seg[k].off + cur.seg[k].len};
    newer = cur;
    int own = 0;
    for (;;) {
        char e2[8];
        const int first = trailer_at(buf, size, newer.prev, NULL, &older, e2, sizeof e2);
        uint64_t from;
        if (list_start(&newer, first ? NULL : &older, &from)) {
            if (!first) w5box_trailer_free(&older);
            if (own) w5box_trailer_free(&newer);
            free(cover); w5box_trailer_free(&cur);
            return box_fail(err, errlen, "a page of the segment list is not where it belongs");
        }
        cover[nc++] = (box_Span){from, newer.end};
        if (first) {
            int ok = 0;
            for (uint32_t k = 0; k < newer.nseg; k++) if (newer.seg[k].off == 0) ok = newer.seg[k].len == newer.prev;
            if (own) w5box_trailer_free(&newer);
            if (!ok) { free(cover); w5box_trailer_free(&cur); return box_fail(err, errlen, "the chain of generations ends in something that is not the original file"); }
            break;
        }
        int same = older.nseg <= newer.nseg;
        for (uint32_t k = 0; k < older.nseg && same; k++) same = seg_same(&older.seg[k], &newer.seg[k]);
        if (own) w5box_trailer_free(&newer);
        if (!same || nc >= cur.nseg + cur.gen + 1) { w5box_trailer_free(&older); free(cover); w5box_trailer_free(&cur); return box_fail(err, errlen, "a generation does not extend the previous one"); }
        newer = older; own = 1;
    }
    qsort(cover, nc, sizeof *cover, cmp_span);
    uint64_t pos = 0;
    for (uint32_t k = 0; k < nc; k++) {
        if (cover[k].a < pos) { free(cover); w5box_trailer_free(&cur); return box_fail(err, errlen, "overlapping regions"); }
        for (uint64_t q = pos; q < cover[k].a; q++) if (buf[q]) { free(cover); w5box_trailer_free(&cur); return box_fail(err, errlen, "non-zero bytes between segments"); }
        pos = cover[k].b;
    }
    free(cover);
    if (pos != size) { w5box_trailer_free(&cur); return box_fail(err, errlen, "bytes after the last trailer"); }
    int rc = verify_ranges(path, cur.seg, cur.nseg, err, errlen), flagged = 0;
    for (uint32_t k = 0; k < cur.nseg; k++) flagged |= cur.seg[k].flags != 0;
    if (!rc && flagged) rc = ov_check(path, err, errlen);             /* the log can be played, forwards and backwards */
    if (gens) *gens = cur.gen;
    if (segs) *segs = cur.nseg;
    if (rows) *rows = cur.rows;
    w5box_trailer_free(&cur);
    return rc;
}
int w5box_verify_chain(const char *path, uint64_t *gens, uint32_t *segs, uint64_t *rows, char *err, size_t errlen) {
    if (vr_is(path)) return vr_verify(path, gens, segs, rows, err, errlen);
    box_Map m;
    for (int k = 0;; k++) {
        BoxPin p;
        const int pinned = pin_begin(path, &p);
        int rc = map_file(path, &m, err, errlen);
        if (!rc) {
            const uint64_t end = box_end(m.fd, path, m.n);
            rc = end > m.n ? box_fail(err, errlen, "the file changed while it was read") : chain(m.p, end, path, gens, segs, rows, err, errlen);
            unmap(&m);
        }
        if (!pinned || pin_end(path, &p, !rc) || k > 1000) return rc;
    }
}
static inline int plain_ok(const char *path, uint64_t end, char *err, size_t errlen) {
    const W5Seg s = {.len = end};
    return verify_ranges(path, &s, 1, err, errlen);
}

/* the corrected trailer when only its checksums are wrong */
static inline int box_stale(const uint8_t *buf, uint64_t size, uint64_t end, uint8_t fixed[W5BOX_TRAILER]) {
    if (end < W5BOX_TRAILER) return 0;
    const uint8_t *t = buf + end - W5BOX_TRAILER;
    if (memcmp(t, "VCLT", 4) || memcmp(t + 64, "TRLCVCLV", 8)) return 0;
    uint64_t sz = box_g64(t + 8), prev = box_g64(t + 24), eoff = box_g64(t + 32);
    uint32_t n = box_g32(t + 40);
    const int ver = box_g16(t + 4), paged = ver == VERSION_PAGES;
    if ((ver != VERSION && ver != VERSION_CHANGES && !paged) || box_g16(t + 6) || sz != end || eoff % 8 || n < 1 || n > end / ENTRY || eoff > end - W5BOX_TRAILER || !(prev > 0 && prev <= eoff)) return 0;
    const uint64_t rlen = end - W5BOX_TRAILER - eoff;
    if (paged ? rlen % PAGE_REF != 0 : rlen != (uint64_t)n * ENTRY) return 0;
    memcpy(fixed, t, W5BOX_TRAILER);
    uint32_t c = box_crc(buf + eoff, rlen);
    memcpy(fixed + 56, &c, 4);
    c = box_crc(fixed, 60);
    memcpy(fixed + 60, &c, 4);
    W5Trailer tr;
    char e[8];
    if (trailer_at(buf, size, end, fixed, &tr, e, sizeof e)) return 0;
    w5box_trailer_free(&tr);
    return 1;
}
/* mends with the repair bytes; the checkpoint says so meanwhile. Without one (the end of the file is damaged too, or an older one is there) it is mended all the same */
static int fec_mend(const char *path, uint32_t *n, char *err, size_t errlen) {
    char no[300];
    const int noted = !vck_begin(path, VCK_MEND, NULL, NULL, 0, no, sizeof no);
    const int rc = fec_repair_held(path, 1, n, err, errlen);
    if (noted) vck_done(path, no, sizeof no);
    return rc;
}
static int repair_held(const char *path, int fix, const char *backup, char *status, size_t slen, uint64_t *truncate_to, char *err, size_t errlen) {
    *truncate_to = 0;
    char e[300];
    int box = w5box_is(path);
    if (box < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    V9Stat sb;
    if (v9_stat(path, &sb)) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (box ? !w5box_verify_chain(path, NULL, NULL, NULL, e, sizeof e) : !plain_ok(path, 0, e, sizeof e)) { snprintf(status, slen, "ok"); return 0; }
    /* Before truncating, check if a valid FEC5 block can repair the damaged shards in-place */
    {
        uint32_t bad_sh = 0;
        char fe[256] = "";
        if (!w5_fec_verify(path, &bad_sh, fe, sizeof fe) && bad_sh > 0) {
            uint32_t can = 0;
            int sure = !fec_repair_held(path, 0, &can, fe, sizeof fe);
            if (!fix && sure) { snprintf(status, slen, "repairable (fec)"); return 0; }
            if (fix && sure && backup) {
                box_Map s;
                if (map_file(path, &s, err, errlen)) return -1;
                int bfd = v9_open(backup, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
                int bbad = bfd < 0 || wall(bfd, s.p, s.n, 0) || v9_fsync(bfd);
                if (bfd >= 0) v9_close_fd(bfd);
                unmap(&s);
                if (bbad) return box_fail(err, errlen, "%s: %s", backup, strerror(errno));
            }
            uint32_t fixed_sh = 0;
            if (fix && sure && !fec_mend(path, &fixed_sh, fe, sizeof fe) && fixed_sh > 0) {
                int bx2 = w5box_is(path);
                if (bx2 >= 0 && !(bx2 ? w5box_verify_chain(path, NULL, NULL, NULL, e, sizeof e) : plain_ok(path, 0, e, sizeof e))) {
                    snprintf(status, slen, "repaired (fec)");
                    return 0;
                }
            }
        }
    }
    box_Map m;
    if (map_file(path, &m, err, errlen)) return -1;
    int64_t found = -1;
    int has_fix = 0;
    uint8_t fixed[W5BOX_TRAILER];
    for (uint64_t p = m.n; p >= 8 && found < 0; p--) {               /* the newest earlier end that verifies */
        const uint8_t *q = m.p + p - 8;
        int tr = !memcmp(q, "TRLCVCLV", 8), plain = !memcmp(q, "FLCVFCLV", 8);
        if (!tr && !plain) continue;
        if (tr) {
            W5Trailer t;
            has_fix = 0;
            if (trailer_at(m.p, m.n, p, NULL, &t, e, sizeof e)) {
                if (!box_stale(m.p, m.n, p, fixed)) continue;
                has_fix = 1;
                trailer_at(m.p, m.n, p, fixed, &t, e, sizeof e);
            }
            int ok = !verify_ranges(path, t.seg, t.nseg, e, sizeof e);
            w5box_trailer_free(&t);
            if (ok) found = (int64_t)p;
        } else if (!plain_ok(path, p, e, sizeof e)) { found = (int64_t)p; has_fix = 0; }
    }
    unmap(&m);
    if (found < 0) { snprintf(status, slen, "unrecoverable: no earlier end of the file verifies"); return 0; }
    *truncate_to = (uint64_t)found;
    if (!fix) { snprintf(status, slen, "repairable"); return 0; }
    if (backup) {
        box_Map s;
        if (map_file(path, &s, err, errlen)) return -1;
        int fd = v9_open(backup, (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644);
        int bad = fd < 0 || wall(fd, s.p, s.n, 0) || v9_fsync(fd);
        if (fd >= 0) v9_close_fd(fd);
        unmap(&s);
        if (bad) return box_fail(err, errlen, "%s: %s", backup, strerror(errno));
    }
    int fd = v9_open(path, (O_RDWR | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return box_fail(err, errlen, "%s: %s", path, strerror(errno));
    if (!v9_fstat(fd, &sb) && (uint64_t)sb.st_size > (uint64_t)found && !mark_fec(fd, (uint64_t)found, (uint64_t)sb.st_size)) {      /* nothing is thrown away, with a backup or without */
        char *part = NULL;
        const int bad = vrc_save(path, fd, (uint64_t)found, (uint64_t)sb.st_size, 0, VRC_FROM_FILE, &part, err, errlen);
        free(part);
        if (bad) { v9_close_fd(fd); return -1; }
    }
    if ((has_fix && wall(fd, fixed, W5BOX_TRAILER, (uint64_t)found - W5BOX_TRAILER)) || v9_ftruncate(fd, (uint64_t)found) || v9_fsync(fd)) { v9_close_fd(fd); return box_fail(err, errlen, "%s: %s", path, strerror(errno)); }
    v9_close_fd(fd);
    box = w5box_is(path);
    if (box ? w5box_verify_chain(path, NULL, NULL, NULL, e, sizeof e) : plain_ok(path, (uint64_t)found, e, sizeof e)) { snprintf(status, slen, "cut back, but the file does not verify: %s", e); return 0; }
    snprintf(status, slen, "repaired");
    return 0;
}

/* ---------------------------------------------------------------- several segments as one table */

struct W5Many {
    W5R **f; uint64_t *first; uint32_t n;       /* group 0 aliases for backwards compat */
    uint32_t ngroups;
    W5R ***gf; uint64_t **gfirst; uint32_t *gn; /* per-group segments: a segment is opened when it is first used (w5set_at), only the first of a group at once. gfirst has one entry more: the rows */
    W5Seg **gseg; int fd; void *map; uint64_t size;      /* where they are, and the file they are in: it stays open, whoever replaces it meanwhile (gseg NULL: all segments are open) */
    uint32_t ncols;
    uint32_t *col_group; uint32_t *col_local;   /* logical col -> (group, local_col) */
    uint64_t rows; char *path; int profile;
    W5Map names; uint32_t *name_col;            /* column name -> map entry -> the first logical column of that name */
    uint64_t prows;                             /* rows in the data segments (rows: what a reader sees) */
    struct W5Over *ov; uint32_t *ov_col;        /* changes and versions laid over them, NULL: none; logical column -> column there */
    uint64_t ino, gen;                          /* which file, and which state of it */
    int rfd;                                    /* a table of a database file: the lock that says it is being read, -1: none, -2: opened by a writer */
    struct W5Many **twin; uint32_t ntwin;       /* more handles on that state, one per thread; kept from call to call while a scan is open */
    int scans;
    VCOL_OWNER_FIELD
};
static inline W5R *w5set_home(const W5Many *s, uint32_t col, uint32_t *lc);
static W5R *w5set_open_seg(const W5Many *s, uint32_t g, uint32_t k, char *err, size_t errlen);
/* segment k of a group, opened now if it was not: NULL when it is damaged or not like the first one */
static inline W5R *w5set_at(const W5Many *s, uint32_t g, uint32_t k, char *err, size_t errlen) { return s->gf[g][k] ? s->gf[g][k] : w5set_open_seg(s, g, k, err, errlen); }
static inline uint32_t w5set_seg(const uint64_t *first, uint32_t n, uint64_t row);

typedef struct { uint8_t *p; uint64_t n, cap; } box_Buf;
static inline void box_put(box_Buf *b, const void *p, uint64_t n) {
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 64; b->p = (uint8_t *)realloc(b->p, b->cap); if (!b->p) abort(); }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
}
static inline void *box_room(box_Buf *b, uint64_t n) {               /* n more bytes, filled by the caller */
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 64; b->p = (uint8_t *)realloc(b->p, b->cap); if (!b->p) abort(); }
    b->n += n;
    return b->p + (b->n - n);
}
static inline void box_rows(box_Buf *b, const uint64_t *rows, uint64_t n, uint64_t add) { uint64_t *x = (uint64_t *)box_room(b, n * 8); for (uint64_t q = 0; q < n; q++) x[q] = rows[q] + add; }
/* ---------------------------------------------------------------- rows picked from several values */

typedef struct { uint32_t src; uint64_t row, n; } VPick;            /* n rows of source src from row on */
static inline uint64_t *varr_starts(const W5Val *v) {                /* where every row of an array starts, in elements */
    uint64_t *s = (uint64_t *)box_xmalloc((v->rows + 1) * 8), at = 0, one = 1;
    if (v->fixed) for (uint32_t j = 0; j < v->ndim; j++) one *= v->shape[j];
    for (uint64_t r = 0; r < v->rows; r++) {
        s[r] = at;
        if (v->fixed) at += one;
        else if (!v->valid || v->valid[r]) { uint64_t m = 1; for (uint32_t j = 0; j < v->ndim; j++) m *= v->shapes[r * v->ndim + j]; at += m; }
    }
    s[v->rows] = at;
    return s;
}
/* the picked rows one after the other. Label names over several tables of names become one table, which o owns (in bytes and ends);
   names of one table are borrowed from its source when that borrows them too */
static int vgather(const W5Val *src, uint32_t ns, const VPick *p, uint64_t np, W5Val *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (!ns) return box_fail(err, errlen, "nothing to read");
    const W5Val *f = &src[0];
    *o = *f;
    o->valid = NULL; o->data = NULL; o->bytes = NULL; o->ends = NULL; o->shapes = NULL; o->formats = NULL; o->video = o->audio = NULL;
    o->rows = 0;
    int any_valid = 0, formats = 0, fixed = 1;
    for (uint32_t k = 0; k < ns; k++) {
        const W5Val *s = &src[k];
        any_valid |= s->valid != NULL; formats |= s->formats != NULL;
        if (s->kind != f->kind || s->w != f->w || s->k != f->k || s->ndim != f->ndim || s->unit != f->unit || s->places != f->places)
            { memset(o, 0, sizeof *o); return box_fail(err, errlen, "the segments do not agree"); }
        if (s->kind == W5V_ARRAY && (!s->fixed || memcmp(s->shape, f->shape, f->ndim * 4))) fixed = 0;
    }
    uint64_t rows = 0;
    for (uint64_t q = 0; q < np; q++) rows += p[q].n;
    o->rows = rows;
    if (any_valid) {
        o->valid = (uint8_t *)box_xmalloc(rows + 1);
        uint64_t at = 0;
        for (uint64_t q = 0; q < np; q++) { const uint8_t *v = src[p[q].src].valid; if (v) memcpy(o->valid + at, v + p[q].row, p[q].n); else memset(o->valid + at, 1, p[q].n); at += p[q].n; }
    }
    switch (o->kind) {
    case W5V_CLIPS: {
        W5Val *v = (W5Val *)box_xcalloc(ns * sizeof *v), *a = (W5Val *)box_xcalloc(ns * sizeof *a);
        for (uint32_t k = 0; k < ns; k++) { v[k] = *src[k].video; a[k] = *src[k].audio; }
        o->video = (W5Val *)box_xcalloc(sizeof *o->video); o->audio = (W5Val *)box_xcalloc(sizeof *o->audio);
        int rc = vgather(v, ns, p, np, o->video, err, errlen) || vgather(a, ns, p, np, o->audio, err, errlen);
        free(v); free(a);
        if (rc) w5v_free(o);
        return rc ? -1 : 0;
    }
    case W5V_LABELS: {
        int one = 1;
        for (uint32_t k = 0; k < ns; k++) one &= src[k].lends == f->lends && !src[k].ends;
        uint32_t *d = (uint32_t *)box_xmalloc(rows * 4 + 4);
        uint64_t at = 0;
        o->data = (uint8_t *)d;
        if (one) { for (uint64_t q = 0; q < np; q++) { memcpy(d + at, src[p[q].src].data + 4 * p[q].row, p[q].n * 4); at += p[q].n; } return 0; }
        box_Buf lb = {0}, le = {0};
        W5Map names; w5map_init(&names);
        uint32_t **map = (uint32_t **)box_xcalloc(ns * sizeof *map);
        for (uint32_t k = 0; k < ns; k++) {                          /* entries are numbered in order of first appearance */
            const W5Val *s = &src[k];
            if (k && s->lends == src[k - 1].lends && s->nlevels == src[k - 1].nlevels) { map[k] = map[k - 1]; continue; }
            map[k] = (uint32_t *)box_xmalloc((size_t)s->nlevels * 4 + 4);
            for (uint32_t c = 0; c < s->nlevels; c++) {
                uint64_t a = c ? s->lends[c - 1] : 0, len = s->lends[c] - a;
                int added = 0;
                uint64_t j = w5map_put(&names, s->lbytes + a, len, &added);
                if (added) { box_put(&lb, s->lbytes + a, len); uint64_t x = lb.n; box_put(&le, &x, 8); }
                map[k][c] = (uint32_t)j;
            }
        }
        for (uint64_t q = 0; q < np; q++) {
            const W5Val *s = &src[p[q].src];
            const uint32_t *m = map[p[q].src];
            for (uint64_t r = p[q].row; r < p[q].row + p[q].n; r++) { uint32_t c; memcpy(&c, s->data + 4 * r, 4); d[at++] = c < s->nlevels ? m[c] : 0; }
        }
        for (uint32_t k = ns; k-- > 0;) if (!k || map[k] != map[k - 1]) free(map[k]);
        free(map);
        o->nlevels = (uint32_t)names.n;
        w5map_free(&names);
        o->bytes = lb.p ? lb.p : (uint8_t *)box_xmalloc(1); o->ends = (uint64_t *)(le.p ? le.p : box_xmalloc(8));      /* where w5v_free frees them */
        o->lbytes = o->bytes; o->lends = o->ends;
        return 0;
    }
    case W5V_BYTES: {
        uint64_t total = 0, at = 0, r0 = 0;
        for (uint64_t q = 0; q < np; q++) if (p[q].n) { const uint64_t *e = src[p[q].src].ends; total += e[p[q].row + p[q].n - 1] - (p[q].row ? e[p[q].row - 1] : 0); }
        o->bytes = (uint8_t *)box_xmalloc(total + 1);
        o->ends = (uint64_t *)box_xmalloc(rows * 8 + 8);
        if (formats) o->formats = (uint8_t *)box_xcalloc(rows + 1);
        for (uint64_t q = 0; q < np; q++) {
            if (!p[q].n) continue;
            const W5Val *s = &src[p[q].src];
            uint64_t a = p[q].row ? s->ends[p[q].row - 1] : 0, b = s->ends[p[q].row + p[q].n - 1];
            if (b > a) memcpy(o->bytes + at, s->bytes + a, b - a);
            for (uint64_t r = 0; r < p[q].n; r++) o->ends[r0 + r] = s->ends[p[q].row + r] - a + at;
            if (s->formats) memcpy(o->formats + r0, s->formats + p[q].row, p[q].n);
            at += b - a; r0 += p[q].n;
        }
        return 0;
    }
    case W5V_ARRAY: {
        uint64_t **st = (uint64_t **)box_xcalloc(ns * sizeof *st);
        for (uint32_t k = 0; k < ns; k++) st[k] = varr_starts(&src[k]);
        uint64_t total = 0, at = 0, r0 = 0;
        for (uint64_t q = 0; q < np; q++) total += st[p[q].src][p[q].row + p[q].n] - st[p[q].src][p[q].row];
        uint64_t ew = (uint64_t)o->w;
        o->data = (uint8_t *)box_xmalloc(total * ew + 1);
        o->fixed = fixed;
        if (!fixed) o->shapes = (uint32_t *)box_xcalloc(rows * o->ndim * 4 + 4);
        for (uint64_t q = 0; q < np; q++) {
            const W5Val *s = &src[p[q].src];
            const uint64_t *t = st[p[q].src];
            if (fixed || !s->fixed || !s->valid) {
                uint64_t a = t[p[q].row], b = t[p[q].row + p[q].n];
                memcpy(o->data + at * ew, s->data + a * ew, (b - a) * ew); at += b - a;
            } else for (uint64_t r = p[q].row; r < p[q].row + p[q].n; r++) if (s->valid[r]) { memcpy(o->data + at * ew, s->data + t[r] * ew, (t[r + 1] - t[r]) * ew); at += t[r + 1] - t[r]; }
            if (!fixed) for (uint64_t r = 0; r < p[q].n; r++) if (!s->valid || s->valid[p[q].row + r]) memcpy(o->shapes + (r0 + r) * o->ndim, s->fixed ? s->shape : s->shapes + (p[q].row + r) * s->ndim, o->ndim * 4);
            r0 += p[q].n;
        }
        for (uint32_t k = 0; k < ns; k++) free(st[k]);
        free(st);
        return 0;
    }
    default: {
        uint64_t w = o->kind == W5V_CHAR ? 4 : (uint64_t)o->w, at = 0;
        o->data = (uint8_t *)box_xmalloc(rows * w + 1);
        for (uint64_t q = 0; q < np; q++) { memcpy(o->data + at * w, src[p[q].src].data + p[q].row * w, p[q].n * w); at += p[q].n; }
        return 0;
    }
    }
}

static inline void w5set_build_colmap(W5Many *s) {
    uint32_t total = 0;
    if (s->ov) { for (uint32_t c = 0; c < s->ov->ncol; c++) total += !s->ov->col[c].hidden; }
    else for (uint32_t g = 0; g < s->ngroups; g++) total += w5r_ncols(s->gf[g][0]);
    s->ncols = total;
    s->col_group = (uint32_t *)box_xmalloc((total + 1) * 4);
    s->col_local = (uint32_t *)box_xmalloc((total + 1) * 4);
    uint32_t at = 0;
    if (s->ov) {
        s->ov_col = (uint32_t *)box_xmalloc((total + 1) * 4);
        for (uint32_t c = 0; c < s->ov->ncol; c++) if (!s->ov->col[c].hidden) { s->col_group[at] = s->ov->col[c].grp; s->col_local[at] = s->ov->col[c].lc; s->ov_col[at++] = c; }
    } else for (uint32_t g = 0; g < s->ngroups; g++) {
        uint32_t nc = w5r_ncols(s->gf[g][0]);
        for (uint32_t c = 0; c < nc; c++) {
            s->col_group[at] = g;
            s->col_local[at] = c;
            at++;
        }
    }
    w5map_init(&s->names);
    s->name_col = (uint32_t *)box_xmalloc((total + 1) * 4);
    for (uint32_t c = 0; c < total; c++) {
        uint32_t nl = 0; int added = 0;
        const uint8_t *nm = w5set_col_name(s, c, &nl);
        uint64_t e = w5map_put(&s->names, nm, nl, &added);
        if (added) s->name_col[e] = c;                        /* a repeated name keeps its first column */
    }
}


static W5Many *w5set_open_when(const char *path, int profile, int take_lock, uint64_t version, int64_t entry, char *err, size_t errlen);
static inline W5Many *w5set_open_ex(const char *path, int profile, int take_lock, char *err, size_t errlen) { return w5set_open_when(path, profile, take_lock, 0, -1, err, errlen); }
/* version: as before that change (0: now); entry: as before that entry of the log (-1: all of it) */
/* the file of a set, once for all its segments */
static int set_file(W5Many *s, char *err, size_t errlen) {
    char *f = vt_is(s->path) ? vt_file(s->path) : v9_strdup(s->path);
    V9Stat st;
    s->fd = v9_open(f, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    int rc = s->fd < 0 || v9_fstat(s->fd, &st) ? box_fail(err, errlen, "%s: %s", f, strerror(errno)) : 0;
    free(f);
    if (rc) return -1;
    s->size = (uint64_t)st.st_size;
#ifndef __SANITIZE_ADDRESS__                                         /* as in v5_open */
    if (s->size && s->size <= SIZE_MAX && !v9_get_no_mmap()) s->map = v9_mmap_ro(s->fd, 0, (size_t)s->size);
#endif
    return 0;
}
static W5R *seg_open(const W5Many *s, const W5Seg *g, char *err, size_t errlen) {
    return g->reserved ? vt_seg_open(s->path, g, s->profile, err, errlen) : w5r_open_part(s->fd, (const uint8_t *)s->map, s->size, g->off, g->len, s->profile, err, errlen);
}
static W5R *w5set_open_seg(const W5Many *s, uint32_t g, uint32_t k, char *err, size_t errlen) {
    const W5Seg *e = &s->gseg[g][k];
    W5R *r = seg_open(s, e, err, errlen), *r0 = k ? s->gf[g][0] : r;
    if (!r) return NULL;
    int same = w5r_rows(r) == e->nrows && w5r_ncols(r) == w5r_ncols(r0);
    for (uint32_t c = 0; k && same && c < w5r_ncols(r0); c++) {
        uint32_t a, b;
        const uint8_t *x = w5r_name(r, c, &a), *y = w5r_name(r0, c, &b);
        same = a == b && !memcmp(x, y, a) && w5r_dtype(r, c) == w5r_dtype(r0, c);
    }
    if (!same) { w5r_close(r); box_fail(err, errlen, "the segments do not agree"); return NULL; }
    return s->gf[g][k] = r;
}
static __thread int open_mine;                                       /* segments in the write-ahead log are opened when they are used, too: the caller has the writers' lock, so the log stays; or it is w5set_open_few */
static W5Many *open_body(const char *path, int profile, int take_lock, uint64_t version, int64_t entry, char *err, size_t errlen) {
    int box = w5box_is(path);
    if (box < 0) { int e = errno; W5Trailer t; if (vt_is(path)) { if (!vt_trailer(path, &t, err, errlen)) { w5box_trailer_free(&t); box_fail(err, errlen, "%s: %s", path, strerror(e)); } } else box_fail(err, errlen, "%s: %s", path, strerror(e)); return NULL; }
    W5Many *s = (W5Many *)box_xcalloc(sizeof *s);
    s->path = v9_strdup(path);
    s->profile = profile;
    V9Stat sb;
    s->rfd = s->fd = -1;
    s->ino = path_stat(path, &sb) ? 0 : (uint64_t)sb.st_ino;
    if (!box) {
        if (version) { box_fail(err, errlen, "no version %llu in this file", (unsigned long long)version); free(s->path); free(s); return NULL; }
        s->ngroups = 1;
        s->gf = (W5R ***)box_xcalloc(sizeof *s->gf);
        s->gfirst = (uint64_t **)box_xcalloc(sizeof *s->gfirst);
        s->gn = (uint32_t *)box_xcalloc(sizeof *s->gn);
        s->gf[0] = (W5R **)box_xcalloc(sizeof *s->gf[0]);
        s->gfirst[0] = (uint64_t *)box_xcalloc(16);
        s->gf[0][0] = w5r_open(path, 0, box_len(path), profile, err, errlen);
        if (!s->gf[0][0]) { free(s->gf[0]); free(s->gfirst[0]); free(s->gf); free(s->gfirst); free(s->gn); free(s->path); free(s); return NULL; }
        s->gn[0] = 1; s->f = s->gf[0]; s->first = s->gfirst[0]; s->n = 1;
        s->rows = s->prows = s->gfirst[0][1] = w5r_rows(s->gf[0][0]);
        w5set_build_colmap(s);
        return s;
    }
    (void)take_lock;
    W5Trailer t;
    if (w5box_trailer(path, &t, err, errlen)) { free(s->path); free(s); return NULL; }
    s->ngroups = t.ngroups;
    s->gf = (W5R ***)box_xcalloc(t.ngroups * sizeof *s->gf);
    s->gfirst = (uint64_t **)box_xcalloc(t.ngroups * sizeof *s->gfirst);
    s->gn = (uint32_t *)box_xcalloc(t.ngroups * sizeof *s->gn);
    s->gseg = (W5Seg **)box_xcalloc(t.ngroups * sizeof *s->gseg);
    s->rows = s->prows = t.rows; s->gen = t.gen + 1;
    if (set_file(s, err, errlen)) goto bad;
    int changed = 0;
    for (uint32_t k = 0; k < t.nseg; k++) changed |= t.seg[k].flags != 0;
    for (uint32_t g = 0; g < t.ngroups; g++) {
        uint32_t cnt = 0;
        for (uint32_t k = 0; k < t.nseg; k++) if (!t.seg[k].flags && t.seg[k].group == g) cnt++;
        W5Seg *gs = s->gseg[g] = (W5Seg *)box_xmalloc((cnt + 1) * sizeof *gs);
        uint32_t at = 0;
        for (uint32_t k = 0; k < t.nseg; k++) if (!t.seg[k].flags && t.seg[k].group == g) gs[at++] = t.seg[k];
        for (uint32_t k = 1; k < cnt; k++) if (gs[k].row_start < gs[k - 1].row_start) { qsort(gs, cnt, sizeof *gs, cmp_row); break; }
        s->gf[g] = (W5R **)box_xcalloc((cnt + 1) * sizeof *s->gf[g]);
        s->gfirst[g] = (uint64_t *)box_xcalloc((cnt + 1) * 8);
        uint64_t pos = 0;
        s->gn[g] = cnt;
        for (uint32_t k = 0; k < cnt; k++) { s->gfirst[g][k] = pos; pos += gs[k].nrows; }
        s->gfirst[g][cnt] = pos;
        for (uint32_t k = 0; k < cnt; k++) if ((!k || (gs[k].reserved && !open_mine)) && !w5set_open_seg(s, g, k, err, errlen)) goto bad;      /* the write-ahead log may be gone later */
        if (pos != t.rows) { box_fail(err, errlen, "a group does not cover every row"); goto bad; }
    }
    s->f = s->gf[0]; s->first = s->gfirst[0]; s->n = s->gn[0];
    if (changed) { if (ov_open(s, &t, version, entry, err, errlen)) goto bad; }
    else if (version) { box_fail(err, errlen, "no version %llu in this file", (unsigned long long)version); goto bad; }
    w5set_build_colmap(s);
    w5box_trailer_free(&t);
    return s;
bad:
    w5box_trailer_free(&t);
    w5set_close(s);
    return NULL;
}
static W5Many *open_when(const char *path, int profile, int take_lock, uint64_t version, int64_t entry, char *err, size_t errlen) {
    int table = vt_is(path);
    if (!table && vr_is(path)) {                                     /* a database file by its name alone: its only table */
        char *a = vt_sole(path, err, errlen);
        W5Many *s = a ? open_when(a, profile, take_lock, version, entry, err, errlen) : NULL;
        free(a);
        return s;
    }
    if (!take_lock || (table && vt_inside(path))) {                  /* the lock is held already: no other thread may open the file, it would wait for ever */
        const int was = open_mine;
        open_mine = 1;
        W5Many *s = open_body(path, profile, 0, version, entry, err, errlen);
        open_mine = was;
        if (s) s->rfd = -2;
        return s;
    }
    int rfd = -1;
    W5Many *s = NULL;
    int done = 0;
    lib_fork_watch();
    if (table) {                                                     /* no lock keeps a writer out: the state is looked at before and after, and what it names is not overwritten while .readers is held */
        for (int k = 0; k < 5 && !done && !vt_old_state(); k++) {            /* it says which state it reads (vt_reader_at), so only what that one names is kept for it */
            uint64_t ino, end, b[4];
            char *f = vt_file(path);
            if ((rfd = vt_reader_at(f, &ino, &end)) < 0) { free(f); break; }
            s = open_body(path, profile, 0, version, entry, err, errlen);
            done = s && vr_mark(f, b) && b[0] == ino && b[2] == end;
            free(f);
            if (!done) { w5set_close(s); s = NULL; v9_close_fd(rfd); rfd = -1; }
        }
        if (!done && (rfd = vt_readers(path)) == -2) { box_fail(err, errlen, "%s: %s", path, strerror(errno)); return NULL; }
        char *file = vt_file(path);
        for (int k = 0; k < 200 && !done; k++) {
            uint64_t a[4], b[4];
            int known = vr_mark(file, a);
            s = open_body(path, profile, 0, version, entry, err, errlen);
            known = vr_mark(file, b) && known;
            done = !known || (s ? a[0] == b[0] && a[1] == b[1] : !memcmp(a, b, sizeof a));      /* new commits do not matter, another file or WAL does */
            if (!done) { w5set_close(s); s = NULL; v9_sleep_ms(k < 5 ? 0 : 1); }
        }
        free(file);
    }
    for (int k = 0; k < 1000 && !done && !table; k++) {              /* no lock: the last finished state is read, whoever is changing the file */
        BoxPin p;
        if (!pin_begin(path, &p)) break;
        s = open_body(path, profile, 0, version, entry, err, errlen);
        done = pin_end(path, &p, s != NULL);
        if (!done) { w5set_close(s); s = NULL; if (vr_is(path)) return open_when(path, profile, take_lock, version, entry, err, errlen); }
    }
    if (!done) s = open_body(path, profile, 0, version, entry, err, errlen);
    if (s) s->rfd = rfd; else if (rfd >= 0) v9_close_fd(rfd);
    return s;
}
static _Thread_local int box_verified;                               /* this state of the file was verified by the handle that opens it again */
static W5Many *w5set_open_when(const char *path, int profile, int take_lock, uint64_t version, int64_t entry, char *err, size_t errlen) {
    W5Many *s = open_when(path, profile, take_lock, version, entry, err, errlen);
    if (s && !box_verified && v9_get_untrusted() && w5set_verify(s, err, errlen)) { w5set_close(s); return NULL; }
    return s;
}
static W5Many *w5set_open_go(const char *path, int profile, char *err, size_t errlen) {
    return w5set_open_ex(path, profile, 1, err, errlen);
}
/* for who needs the columns, their types and how many rows there are, and values of row 0 at most */
static W5Many *w5set_open_few(const char *path, int take_lock, char *err, size_t errlen) {
    const int was = open_mine;
    open_mine = 1;
    W5Many *s = w5set_open_ex(path, 2, take_lock, err, errlen);
    open_mine = was;
    return s;
}
W5Many *w5set_open(const char *path, int profile, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_OPEN, VCOL_SUB_READER, err, errlen);
    W5Many *s_ = w5set_open_go(path, profile, err, errlen);
    VLOG_DONE(c_, s_ ? 0 : -1, path, w5set_rows(s_));
    return s_;
}
static W5Many *w5set_open_at_go(const char *path, int profile, uint64_t version, char *err, size_t errlen) {
    W5Many *s = w5set_open_when(path, profile, 1, version, -1, err, errlen);
    if (!s || !version || version >= ov_ended(s)) return s;
    w5set_close(s);
    box_fail(err, errlen, "version %llu was kept for some days, and they are over", (unsigned long long)version);
    return NULL;
}
W5Many *w5set_open_at(const char *path, int profile, uint64_t version, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_OPEN, VCOL_SUB_READER, err, errlen);
    W5Many *s_ = w5set_open_at_go(path, profile, version, err, errlen);
    VLOG_DONE(c_, s_ ? 0 : -1, path, w5set_rows(s_));
    return s_;
}
void w5set_close(W5Many *s) {
    if (!s) return;
    while (s->ntwin) w5set_close(s->twin[--s->ntwin]);
    free(s->twin);
    for (uint32_t g = 0; g < s->ngroups; g++) {
        if (s->gf && s->gf[g]) {
            for (uint32_t k = 0; k < s->gn[g]; k++) w5r_close(s->gf[g][k]);
            free(s->gf[g]);
        }
        if (s->gfirst) free(s->gfirst[g]);
        if (s->gseg) free(s->gseg[g]);
    }
    free(s->gf); free(s->gfirst); free(s->gn);
    ov_free(s->ov); free(s->ov_col);
    if (s->map) v9_munmap(s->map, (size_t)s->size);                  /* after everything that looks into it */
    if (s->gseg && s->fd >= 0) v9_close_fd(s->fd);
    free(s->gseg);
    if (s->rfd > 0) v9_close_fd(s->rfd);
    free(s->col_group); free(s->col_local);
    w5map_free(&s->names); free(s->name_col);
    free(s->path); free(s);
}
/* the segment of a group that holds row: the last k with first[k] <= row (segments hold at least one row each) */
static inline uint32_t w5set_seg(const uint64_t *first, uint32_t n, uint64_t row) {
    uint32_t lo = 0, hi = n;
    while (hi - lo > 1) { uint32_t mid = lo + (hi - lo) / 2; if (first[mid] <= row) lo = mid; else hi = mid; }
    return lo;
}
uint32_t w5set_nfiles(const W5Many *s) { return s->n; }
W5R *w5set_file(W5Many *s, uint32_t k, uint64_t *first) { char e[8]; if (first) *first = s->first[k]; return w5set_at(s, 0, k, e, sizeof e); }
uint64_t w5set_rows(const W5Many *s) { return s->rows; }
uint32_t w5set_ncols(const W5Many *s) { return s->ncols; }
uint32_t w5set_dtype(const W5Many *s, uint32_t col) { uint32_t lc; W5R *r = s && col < s->ncols ? w5set_home(s, col, &lc) : NULL; return r ? w5r_dtype(r, lc) : 0; }
const uint8_t *w5set_col_name(const W5Many *s, uint32_t col, uint32_t *len) {
    if (col >= s->ncols) { if (len) *len = 0; return NULL; }
    uint32_t lc;
    W5R *r = w5set_home(s, col, &lc);
    return w5r_name(r, lc, len);
}
uint32_t w5set_col_dtype(const W5Many *s, uint32_t col) {
    if (col >= s->ncols) return 0;
    uint32_t lc;
    W5R *r = w5set_home(s, col, &lc);
    return w5r_dtype(r, lc);
}
int64_t w5set_find_name(const W5Many *s, const uint8_t *name, uint32_t len) {
    int64_t e = w5map_get(&s->names, name, len);
    return e < 0 ? -1 : (int64_t)s->name_col[e];
}

typedef struct { W5Many *s; uint32_t col; uint64_t *starts, *counts; W5Val *parts; int *rcs; char **errs; } SegValJob;
static void seg_val_job(uint64_t idx, void *p) {
    SegValJob *j = (SegValJob *)p;
    char e[256] = "";
    j->rcs[idx] = w5r_values(j->s->f[idx], j->col, j->starts[idx], j->counts[idx], &j->parts[idx], e, sizeof e);
    if (j->rcs[idx]) j->errs[idx] = v9_strdup(e);
}
static int w5set_values_go(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    if (col >= s->ncols) return box_fail(err, errlen, "no such column");
    if (start > s->rows || count > s->rows - start) return box_fail(err, errlen, "rows out of range");
    if (!s->ov) return base_rows(s, s->col_group[col], s->col_local[col], start, count, out, err, errlen);
    OvPieces q = {0};
    int rc = ov_pieces(s, col, start, count, 0, &q, err, errlen) || ov_fetch(s, col, &q, out, err, errlen) ? -1 : 0;
    free(q.p);
    return rc;
}
int w5set_values(W5Many *s, uint32_t col, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(VCOL_OP_READ, VCOL_SUB_READER, err, errlen);
    int rc_ = w5set_values_go(s, col, start, count, out, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, count);
    VLOG_LEAVE(s);
    return rc_;
}
/* rows of the data segments */
static int base_rows(W5Many *s, uint32_t grp, uint32_t lcol, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    if (start > s->prows || count > s->prows - start) return box_fail(err, errlen, "rows out of range");
    W5R **gf = s->gf[grp]; uint64_t *gfirst = s->gfirst[grp]; uint32_t gn = s->gn[grp];
    if (gn == 1) return w5r_values(gf[0], lcol, start, count, out, err, errlen);
    uint32_t *hit = (uint32_t *)box_xmalloc((gn + 1) * 4), m = 0;
    uint64_t *starts = (uint64_t *)box_xcalloc((gn + 1) * 8);
    uint64_t *counts = (uint64_t *)box_xcalloc((gn + 1) * 8);
    uint32_t k0 = count ? w5set_seg(gfirst, gn, start) : 0, k1 = count ? w5set_seg(gfirst, gn, start + count - 1) + 1 : 0;
    for (uint32_t k = k0; k < k1; k++) {
        uint64_t n = gfirst[k + 1] - gfirst[k], a = start > gfirst[k] ? start - gfirst[k] : 0, b = start + count - gfirst[k];
        if (start + count <= gfirst[k] || a >= n) continue;
        if (b > n) b = n;
        if (!w5set_at(s, grp, k, err, errlen)) { free(hit); free(starts); free(counts); return -1; }
        hit[m] = k; starts[k] = a; counts[k] = b - a; m++;
    }
    if (!m) { free(hit); free(starts); free(counts); return w5r_values(gf[0], lcol, 0, 0, out, err, errlen); }
    if (m == 1) {
        uint32_t k = hit[0];
        uint64_t a = starts[k], c = counts[k];
        free(hit); free(starts); free(counts);
        return w5r_values(gf[k], lcol, a, c, out, err, errlen);
    }
    W5Val *all_parts = (W5Val *)box_xcalloc((gn + 1) * sizeof *all_parts);
    W5Val *parts = (W5Val *)box_xcalloc((m + 1) * sizeof *parts);
    int *rcs = (int *)box_xcalloc((gn + 1) * sizeof *rcs);
    char **errs = (char **)box_xcalloc((gn + 1) * sizeof *errs);
    int nthr = threads_for(0);
    if (nthr > (int)m) nthr = (int)m;
    W5Many grp_view = *s;
    grp_view.f = gf; grp_view.first = gfirst; grp_view.n = gn;
    SegValJob sj = {&grp_view, lcol, starts, counts, all_parts, rcs, errs};
    /* Dispatch only overlapping segments sequentially or via w5_map over m items */
    if (m <= 1 || nthr <= 1) {
        for (uint32_t i = 0; i < m; i++) seg_val_job(hit[i], &sj);
    } else {
        uint64_t *m_starts = (uint64_t *)box_xmalloc(m * 8), *m_counts = (uint64_t *)box_xmalloc(m * 8);
        int *m_rcs = (int *)box_xcalloc(m * sizeof *m_rcs);
        char **m_errs = (char **)box_xcalloc(m * sizeof *m_errs);
        W5R **m_f = (W5R **)box_xmalloc(m * sizeof *m_f);
        for (uint32_t i = 0; i < m; i++) { m_f[i] = gf[hit[i]]; m_starts[i] = starts[hit[i]]; m_counts[i] = counts[hit[i]]; }
        W5Many tmp = {0};
        tmp.f = m_f; tmp.n = m; tmp.profile = s->profile;
        SegValJob tj = {&tmp, lcol, m_starts, m_counts, parts, m_rcs, m_errs};
        w5_map(nthr, m, seg_val_job, &tj);
        for (uint32_t i = 0; i < m; i++) { rcs[hit[i]] = m_rcs[i]; errs[hit[i]] = m_errs[i]; }
        free(m_f); free(m_starts); free(m_counts); free(m_rcs); free(m_errs);
    }
    int rc = 0;
    for (uint32_t i = 0; i < m; i++) {
        uint32_t k = hit[i];
        if (rcs[k] && !rc) { rc = -1; if (err && errlen) snprintf(err, errlen, "%s", errs[k] ? errs[k] : "read error"); }
        if (m <= 1 || nthr <= 1) parts[i] = all_parts[k];
        free(errs[k]);
    }
    if (!rc) {
        VPick *pk = (VPick *)box_xmalloc(m * sizeof *pk);
        for (uint32_t i = 0; i < m; i++) pk[i] = (VPick){i, 0, parts[i].rows};
        rc = vgather(parts, m, pk, m, out, err, errlen);
        free(pk);
    }
    for (uint32_t i = 0; i < m; i++) w5v_free(&parts[i]);
    free(all_parts); free(parts); free(rcs); free(errs); free(hit); free(starts); free(counts);
    return rc;
}
/* one column of these ranges, one after another */
static int ranges_col(W5Many *s, uint32_t col, const W5Range *g, uint64_t ng, W5Val *v, char *err, size_t errlen) {
    if (ng == 1) return w5set_values_go(s, col, g->start, g->count, v, err, errlen);      /* also on other threads: the caller counts */
    OvPieces q = {0};
    uint64_t to = 0;
    int rc = 0;
    memset(v, 0, sizeof *v);
    for (uint64_t k = 0; k < ng && !rc; k++) { rc = ov_pieces(s, col, g[k].start, g[k].count, to, &q, err, errlen); to += g[k].count; }
    if (!rc) rc = ov_fetch(s, col, &q, v, err, errlen);
    free(q.p);
    if (!rc && v->valid && !memchr(v->valid, 0, v->rows)) { free(v->valid); v->valid = NULL; }
    return rc;
}
/* the bytes of a column and of all it is made of, about: the largest are read first, and threads that are done help with what is left */
static uint64_t col_weight(W5R *r, uint32_t i) { uint64_t n = r->c[i].rows * r->c[i].width; for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) n += col_weight(r, r->kids[q]); return n; }
typedef struct { uint64_t weight; uint32_t k; } ColTurn;
static int col_turn_cmp(const void *a, const void *b) { const ColTurn *x = (const ColTurn *)a, *y = (const ColTurn *)b; return x->weight != y->weight ? (x->weight < y->weight ? 1 : -1) : (x->k > y->k) - (x->k < y->k); }
/* another handle on the state that s has, or NULL: the file may have been changed or replaced since s was opened, and only the same state will do */
static W5Many *box_again(const W5Many *s) {
    V9Stat sb;
    char e[256];
    box_verified = 1;
    W5Many *ls = w5set_open_when(s->path, s->profile, 1, s->ov ? s->ov->version : 0, -1, e, sizeof e);
    box_verified = 0;
    if (ls && (ls->ino != s->ino || ls->gen != s->gen || ls->rows != s->rows || ls->ncols != s->ncols || path_stat(s->path, &sb) || (uint64_t)sb.st_ino != s->ino)) { w5set_close(ls); ls = NULL; }
    return ls;
}
typedef struct { const ColTurn *turn; W5Many *s; const uint32_t *cols; const W5Range *g; uint64_t ng; W5Val *outs; uint8_t *done; pthread_mutex_t lock; int rc; char err[256]; } ParColJob;
static void par_col_job(uint64_t idx, void *p) {
    ParColJob *j = (ParColJob *)p;
    idx = j->turn[idx].k;
    W5Many *s = j->s;
    char e[256] = "";
    VCOL_LOCK(&j->lock, "range jobs");
    W5Many *ls = s->ntwin ? s->twin[--s->ntwin] : NULL;              /* a reader keeps state while it decodes: every thread has its own */
    int stop = j->rc;
    VCOL_UNLOCK(&j->lock);
    if (stop) { if (ls) w5set_close(ls); return; }
    if (!ls && !(ls = box_again(s))) return;                         /* s reads this column itself */
    int r = ranges_col(ls, j->cols[idx], j->g, j->ng, &j->outs[idx], e, sizeof e);
    VCOL_LOCK(&j->lock, "range jobs");
    j->done[idx] = 1;
    s->twin[s->ntwin++] = ls;
    if (r && !j->rc) { j->rc = -1; snprintf(j->err, sizeof j->err, "%s", e); }
    VCOL_UNLOCK(&j->lock);
}
#define TWINS 64
static uint64_t ranges_rows(const W5Range *g, uint64_t ng) { uint64_t n = 0; for (uint64_t k = 0; k < ng; k++) n += g[k].count; return n; }
static int w5set_read_ranges_go(W5Many *s, const uint32_t *cols, uint32_t nc, const W5Range *g, uint64_t ng, int threads, W5Val *outs, char *err, size_t errlen) {
    if (!s || !outs || !cols || (ng && !g)) return box_fail(err, errlen, "bad arguments");
    memset(outs, 0, nc * sizeof *outs);
    uint64_t count = 0;
    for (uint64_t k = 0; k < ng; k++) {
        if (g[k].start > s->rows || g[k].count > s->rows - g[k].start || g[k].count > UINT64_MAX / 64 - count) return box_fail(err, errlen, "rows out of range");
        count += g[k].count;
    }
    for (uint32_t k = 0; k < nc; k++) if (cols[k] >= s->ncols) return box_fail(err, errlen, "column index %u out of range", cols[k]);
    if (nc == 0) return 0;
    threads = threads_for(threads);
    if (s->rfd == -2) threads = 1;
    const int was = threads_let(threads);                            /* all that happens inside, on whatever thread */
    uint8_t *done = (uint8_t *)box_xcalloc(nc);
    int rc = 0;
    if (nc * 2 > (uint32_t)threads && threads > 1 && count >= 8192 && s->path) {      /* many columns: a thread for each */
        if (threads > (int)nc) threads = (int)nc;
        if (!s->twin) s->twin = (W5Many **)box_xcalloc(TWINS * sizeof *s->twin);
        ColTurn *turn = (ColTurn *)box_xmalloc(nc * sizeof *turn);
        for (uint32_t k = 0; k < nc; k++) { const uint32_t gr = s->col_group[cols[k]]; turn[k] = (ColTurn){0, k}; if (gr != OV_NOGROUP && s->gn[gr]) turn[k].weight = col_weight(s->gf[gr][0], w5r_named(s->gf[gr][0], s->col_local[cols[k]])); }
        qsort(turn, nc, sizeof *turn, col_turn_cmp);
        ParColJob pj = {turn, s, cols, g, ng, outs, done, PTHREAD_MUTEX_INITIALIZER, 0, ""};
        w5_map(threads, nc, par_col_job, &pj);
        pthread_mutex_destroy(&pj.lock); free(turn);
        while (!s->scans && s->ntwin) w5set_close(s->twin[--s->ntwin]);
        if (pj.rc) { rc = -1; if (err && errlen) snprintf(err, errlen, "%s", pj.err); }
    }
    for (uint32_t k = 0; k < nc && !rc; k++) if (!done[k]) rc = ranges_col(s, cols[k], g, ng, &outs[k], err, errlen);
    threads_let(was);
    free(done);
    if (rc) { for (uint32_t k = 0; k < nc; k++) w5v_free(&outs[k]); memset(outs, 0, nc * sizeof *outs); }
    return rc;
}
int w5set_read_ranges(W5Many *s, const uint32_t *cols, uint32_t nc, const W5Range *g, uint64_t ng, int threads, W5Val *outs, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(VCOL_OP_READ, VCOL_SUB_READER, err, errlen);
    int rc_ = w5set_read_ranges_go(s, cols, nc, g, ng, threads, outs, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, ranges_rows(g, ng) * nc);
    VLOG_LEAVE(s);
    return rc_;
}
int w5set_read_columns(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t count, int threads, W5Val *outs, char *err, size_t errlen) {
    W5Range g = {start, count};
    return w5set_read_ranges(s, cols, nc, &g, 1, threads, outs, err, errlen);
}
typedef struct { W5Many *s; uint32_t col; const uint8_t *low, *high; uint64_t ll, hl; uint64_t **rs, *ns; int *rcs; char **errs; } SegFindJob;
static void seg_find_job(uint64_t k, void *p) {
    SegFindJob *j = (SegFindJob *)p;
    char e[256] = "";
    j->rcs[k] = w5r_find(j->s->f[k], j->col, j->low, j->ll, j->high, j->hl, &j->rs[k], &j->ns[k], e, sizeof e);
    if (j->rcs[k]) j->errs[k] = v9_strdup(e);
}
static int base_find(W5Many *s, uint32_t col, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen);
typedef struct { const uint8_t *low, *high; uint64_t ll, hl; const char *path; } FindCtx;
static int seg_find_in(W5R *r, uint32_t lc, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen) { FindCtx *c = (FindCtx *)ctx; return w5r_find(r, lc, c->low, c->ll, c->high, c->hl, rows, n, err, errlen); }
static int doc_find_in(W5R *r, uint32_t lc, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen) { FindCtx *c = (FindCtx *)ctx; return w5r_doc_find(r, lc, c->path, c->low, c->ll, c->high, c->hl, rows, n, err, errlen); }
int w5set_find(W5Many *s, uint32_t col, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (col >= s->ncols) return box_fail(err, errlen, "no such column");
    if (!s->ov) return base_find(s, col, low, ll, high, hl, rows, n, err, errlen);
    uint64_t *b = NULL, nb = 0;
    if (s->col_group[col] != OV_NOGROUP && base_find(s, col, low, ll, high, hl, &b, &nb, err, errlen)) return -1;
    FindCtx c = {low, high, ll, hl, NULL};
    return ov_search(s, col, seg_find_in, &c, b, nb, rows, n, err, errlen);
}
static int base_find(W5Many *s, uint32_t col, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    uint32_t grp = s->col_group[col], lcol = s->col_local[col];
    W5R **gf = s->gf[grp]; uint64_t *gfirst = s->gfirst[grp]; uint32_t gn = s->gn[grp];
    if (gn == 1) return w5r_find(gf[0], lcol, low, ll, high, hl, rows, n, err, errlen);
    uint32_t *hit = (uint32_t *)box_xmalloc((size_t)gn * 4), nh = 0; /* the segments that may have such a value: those the list rules out are not even opened */
    Bound lo = {0}, hi = {0}; int unit = -1, known = 0;
    if (s->gseg && s->gseg[grp]) {
        char e[128];
        const uint32_t d = w5r_dtype(gf[0], lcol);
        if ((d >= 0x40 && d <= 0x43) || (d >= 0x50 && d <= 0x53) || d == 0x62 || d == 0x63 || d >= 0xC0004000u) known = find_range(gf[0], w5r_named(gf[0], lcol), low, ll, high, hl, &lo, &hi, &unit, e, sizeof e) == 1;
    }
    for (uint32_t k = 0; k < gn; k++) {
        const W5Bound *b = known ? seg_has(&s->gseg[grp][k], lcol) : NULL;
        if (b && "iufi"[b->kind] == lo.k && b->unit == (unit < 0 ? 255 : unit)) {
            uint64_t from, to;
            if (lo.k == 'f') { memcpy(&from, &lo.f, 8); memcpy(&to, &hi.f, 8); } else if (lo.k == 'i') { from = (uint64_t)lo.i; to = (uint64_t)hi.i; } else { from = lo.u; to = hi.u; }
            if (bits_before(lo.k, to, b->lo) || bits_before(lo.k, b->hi, from)) continue;
        }
        if (!w5set_at(s, grp, k, err, errlen)) { free(hit); return -1; }
        hit[nh++] = k;
    }
    if (nh < 2) {                                                    /* none: the first one says whether what is looked for is a value at all */
        const uint32_t k = nh ? hit[0] : 0;
        free(hit);
        if (w5r_find(gf[k], lcol, low, ll, high, hl, rows, n, err, errlen)) return -1;
        for (uint64_t q = 0; q < *n; q++) (*rows)[q] += gfirst[k];
        return 0;
    }
    W5R **some = (W5R **)box_xmalloc((size_t)nh * sizeof *some);
    for (uint32_t k = 0; k < nh; k++) some[k] = gf[hit[k]];
    uint64_t **rs = (uint64_t **)box_xcalloc(nh * sizeof *rs);
    uint64_t *ns = (uint64_t *)box_xcalloc(nh * 8);
    int *rcs = (int *)box_xcalloc(nh * sizeof *rcs);
    char **errs = (char **)box_xcalloc(nh * sizeof *errs);
    int nthr = threads_for(0);
    if (nthr > (int)nh) nthr = (int)nh;
    W5Many grp_view = *s;
    grp_view.f = some; grp_view.n = nh;
    SegFindJob fj = {&grp_view, lcol, low, high, ll, hl, rs, ns, rcs, errs};
    w5_map(nthr, nh, seg_find_job, &fj);
    box_Buf o = {0};
    int rc = 0;
    for (uint32_t k = 0; k < nh; k++) {
        if (rcs[k] && !rc) { rc = -1; if (err && errlen) snprintf(err, errlen, "%s", errs[k] ? errs[k] : "find error"); }
        if (!rc) box_rows(&o, rs[k], ns[k], gfirst[hit[k]]);
        free(rs[k]); free(errs[k]);
    }
    free(rs); free(ns); free(rcs); free(errs); free(some); free(hit);
    if (rc) { free(o.p); return -1; }
    *rows = (uint64_t *)o.p; *n = o.n / 8;
    return 0;
}
/* with changes laid over the file: the key field of every document is compared, from the last row on */
static int64_t ov_row_of(W5Many *s, uint32_t col, int is_int, const uint8_t *key, uint64_t kl, int64_t ikey, char *err, size_t errlen) {
    uint32_t lc, tl;
    W5R *r = w5set_home(s, col, &lc);
    const uint8_t *tail = w5r_tail(r, w5r_named(r, lc), &tl);
    WJDoc d; wj_init(&d);
    int64_t m = tl ? wj_parse(&d, tail, tl) : -1, k = ov_get(&d, m, "key"), kc = -1, got = -1;
    if (k >= 0 && d.node[k].t == WJ_STR) kc = w5set_find_name(s, d.text + d.node[k].v.s.a, (uint32_t)d.node[k].v.s.b);
    wj_free(&d);
    if (kc < 0) return box_fail(err, errlen, "not a hashed document column"), -2;
    char num[32];
    if (is_int) { kl = (uint64_t)snprintf(num, sizeof num, "%lld", (long long)ikey); key = (const uint8_t *)num; }
    uint32_t dt = w5set_col_dtype(s, (uint32_t)kc);
    if (is_int != (dt != 0x90)) return -1;
    uint64_t *rows = NULL, n = 0;
    if (w5set_find(s, (uint32_t)kc, key, kl, key, kl, &rows, &n, err, errlen)) return -2;
    if (n) got = (int64_t)rows[n - 1];
    free(rows);
    return got;
}
int64_t w5set_row_of(W5Many *s, uint32_t col, int is_int, const uint8_t *key, uint64_t kl, int64_t ikey, char *err, size_t errlen) {
    if (col >= s->ncols) return box_fail(err, errlen, "no such column"), -2;
    if (s->ov) return ov_row_of(s, col, is_int, key, kl, ikey, err, errlen);
    uint32_t grp = s->col_group[col], lcol = s->col_local[col];
    for (uint32_t k = s->gn[grp]; k-- > 0;) {                         /* the newest segment first */
        W5R *x = w5set_at(s, grp, k, err, errlen);
        int64_t r = !x ? -2 : w5r_row_of(x, lcol, is_int, key, kl, ikey, err, errlen);
        if (r == -2) return -2;
        if (r >= 0) return r + (int64_t)s->gfirst[grp][k];
    }
    return -1;
}
int w5set_field(W5Many *s, uint32_t col, uint64_t row, const uint8_t *path, uint64_t pl, WJBuf *out, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at;
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen)) return -1;
    return w5r_field(r, lc, at, path, pl, out, err, errlen);
}
int w5set_raw_yaml(W5Many *s, uint32_t col, uint64_t row, WJBuf *out, char *err, size_t errlen) {
    W5R *r; uint32_t lc; uint64_t at;
    if (ov_one(s, col, row, &r, &lc, &at, err, errlen)) return -1;
    return w5r_raw_yaml(r, lc, at, out, err, errlen);
}
/* a search over the data segments of a column, then over what changes put in */
static int set_search(W5Many *s, uint32_t col, OvSearch f, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    *rows = NULL; *n = 0;
    if (col >= s->ncols) return box_fail(err, errlen, "no such column");
    uint32_t grp = s->col_group[col], lcol = s->col_local[col];
    box_Buf o = {0};
    if (grp != OV_NOGROUP) for (uint32_t k = 0; k < s->gn[grp]; k++) {
        uint64_t *part = NULL, np = 0;
        W5R *x = w5set_at(s, grp, k, err, errlen);
        if (!x || f(x, lcol, ctx, &part, &np, err, errlen)) { free(o.p); return -1; }
        box_rows(&o, part, np, s->gfirst[grp][k]);
        free(part);
    }
    if (s->ov) return ov_search(s, col, f, ctx, (uint64_t *)o.p, o.n / 8, rows, n, err, errlen);
    *rows = (uint64_t *)o.p; *n = o.n / 8;
    return 0;
}
int w5set_doc_find(W5Many *s, uint32_t col, const char *path, const uint8_t *low, uint64_t ll, const uint8_t *high, uint64_t hl, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    FindCtx c = {low, high, ll, hl, path};
    return set_search(s, col, doc_find_in, &c, rows, n, err, errlen);
}
typedef struct { const char *a, *b; } TwoStr;
static int url_find_in(W5R *r, uint32_t lc, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen) { TwoStr *c = (TwoStr *)ctx; return w5r_url_find_domain(r, lc, c->a, c->b, rows, n, err, errlen); }
static int phone_find_in(W5R *r, uint32_t lc, void *ctx, uint64_t **rows, uint64_t *n, char *err, size_t errlen) { TwoStr *c = (TwoStr *)ctx; return w5r_phone_find_cc(r, lc, c->a, rows, n, err, errlen); }
int w5set_url_find_domain(W5Many *s, uint32_t col, const char *domain, const char *suffix, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    TwoStr c = {domain, suffix};
    return set_search(s, col, url_find_in, &c, rows, n, err, errlen);
}
int w5set_phone_find_cc(W5Many *s, uint32_t col, const char *cc, uint64_t **rows, uint64_t *n, char *err, size_t errlen) {
    TwoStr c = {cc, NULL};
    return set_search(s, col, phone_find_in, &c, rows, n, err, errlen);
}
static int w5set_verify_go(W5Many *s, char *err, size_t errlen) {
    for (uint32_t g = 0; g < s->ngroups; g++)
        for (uint32_t k = 0; k < s->gn[g]; k++)
            if (!w5set_at(s, g, k, err, errlen) || (s->gseg ? seg_true(s->gf[g][k], &s->gseg[g][k], err, errlen) : w5r_verify(s->gf[g][k], err, errlen))) return -1;
    if (s->ov) for (uint32_t k = 0; k < s->ov->nx; k++) if (w5r_verify(s->ov->xr[k], err, errlen)) return -1;
    return 0;
}
int w5set_verify(W5Many *s, char *err, size_t errlen) {
    VLOG_ENTER(s, "W5Many");
    VlogHook c_ = vlog_in(-1, VCOL_SUB_READER, err, errlen);
    int rc_ = w5set_verify_go(s, err, errlen);
    VLOG_DONE(c_, rc_, s ? s->path : NULL, 0);
    VLOG_LEAVE(s);
    return rc_;
}
static int ov_check(const char *path, char *err, size_t errlen) {
    W5Many *s = w5set_open_ex(path, 2, 0, err, errlen);
    if (!s) return -1;
    uint64_t v = 0;
    if (s->ov) for (uint32_t k = 0; k < s->ov->nlog && !v; k++) v = s->ov->log[k].ver;
    w5set_close(s);
    if (!v) return 0;
    if (!(s = w5set_open_when(path, 2, 0, v, -1, err, errlen))) return -1;
    w5set_close(s);
    return 0;
}
#undef ENTRY
#undef FOOT
#undef VERSION
#undef VERSION_CHANGES
