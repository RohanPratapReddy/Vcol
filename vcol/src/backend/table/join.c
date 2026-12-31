/* table/join.c: small segments become larger ones, in steps. Part of vcol.c.
 *
 * Every append makes a segment. Sizes are steps of JOIN_AT: 1 to 7 rows, 8 to 63, 64 to 511 and so on. When the last segments of up to one size have, all together, enough rows for the next
 * size, they are written as one. So a table has at most seven segments of every size, and each row is written again once for every size it passes, not once for every few appends.
 *
 * - The first segment stays as it is: the ids of all rows are counted from it (vcol.rowids).
 * - Nothing is joined while changes or versions are laid over the table: a fold does that.
 * - The list stays in the order of the rows, and rows from before and after a group of columns was added stay apart: changes that come later are read in that order (ov_open).
 * - Segments that differ in their history (a field that came later) stay apart: the file says at which row it came.
 * - In a database file the segment is new and the old ones are dead space. A plain file only grows, so there the file is written again: what stays is copied byte for byte. */
#define JOIN_AT 8
#define JOIN_MOST (16ull << 20)                                      /* stored bytes that become one segment: an append does not stand still for longer, and no piece of table/parts.c gets larger */
#ifndef PART_ROWS
#define JOIN_ROWS 250000u                                            /* the same for its rows */
#else
#define JOIN_ROWS PART_ROWS
#endif

typedef struct { uint32_t a, b; uint64_t rows, bytes; } JoinRun;    /* segments a..b of a group, by row */
#define JOIN_DONE 99                                                 /* half a piece: it stays as it is */
static int join_size(uint64_t rows, uint64_t bytes, uint64_t full, uint64_t most) { int n = 0; if (rows >= full / 2 || bytes >= most / 2) return JOIN_DONE; while (rows >= JOIN_AT) { rows /= JOIN_AT; n++; } return n; }
/* what the segments of one group would be: runs of more than one are to be written. The same answer for the list that comes out: nothing more to do */
static JoinRun *join_plan(const W5Seg *g, uint32_t n, const W5Trailer *t, uint64_t full, uint64_t most, uint32_t *out) {      /* full, most: rows and bytes of the largest that is made */
    JoinRun *r = (JoinRun *)edit_xmalloc(((size_t)n + 1) * sizeof *r);
    uint32_t m = 0, from = 0;                                        /* from: only runs from here on can grow */
    for (uint32_t k = 1; k < n; k++) {
        for (uint32_t z = 0; t->ngroups > 1 && z < t->nseg; z++) if (t->seg[z].group && !t->seg[z].row_start && t->seg[z].nrows == g[k].row_start) from = m;
        r[m++] = (JoinRun){k, k + 1, g[k].nrows, g[k].len};
        for (int z = join_size(r[m - 1].rows, r[m - 1].bytes, full, most); z < 24; z++) {
            uint32_t q = m; uint64_t rows = 0, bytes = 0;
            while (q > from && join_size(r[q - 1].rows, r[q - 1].bytes, full, most) <= z && bytes + r[q - 1].bytes <= most && rows + r[q - 1].rows <= full) { q--; rows += r[q].rows; bytes += r[q].bytes; }
            if (m - q < 2 || join_size(rows, bytes, full, most) <= z) continue;
            r[q] = (JoinRun){r[q].a, r[m - 1].b, rows, bytes}; m = q + 1;
        }
    }
    *out = m;
    return r;
}
/* these segments of one group as a table of their own */
static W5Many *join_view(const char *path, const W5Seg *g, uint32_t n, char *err, size_t errlen) {
    W5Many *s = (W5Many *)edit_xcalloc(sizeof *s);
    s->path = v9_strdup(path); s->profile = 2; s->rfd = -2; s->fd = -1; s->ngroups = 1;
    s->gf = (W5R ***)edit_xcalloc(sizeof *s->gf); s->gfirst = (uint64_t **)edit_xcalloc(sizeof *s->gfirst); s->gn = (uint32_t *)edit_xcalloc(4); s->gseg = (W5Seg **)edit_xcalloc(sizeof *s->gseg);
    s->gf[0] = (W5R **)edit_xcalloc(((size_t)n + 1) * sizeof **s->gf); s->gfirst[0] = (uint64_t *)edit_xcalloc(((size_t)n + 1) * 8); s->gseg[0] = (W5Seg *)edit_xmalloc((size_t)n * sizeof **s->gseg);
    memcpy(s->gseg[0], g, (size_t)n * sizeof *g);
    for (uint32_t k = 0; k < n; k++) s->gfirst[0][k + 1] = s->gfirst[0][k] + g[k].nrows;
    s->gn[0] = s->n = n; s->f = s->gf[0]; s->first = s->gfirst[0]; s->rows = s->prows = s->gfirst[0][n];
    int rc = set_file(s, err, errlen);
    for (uint32_t k = 0; k < n && !rc; k++) rc = !w5set_open_seg(s, 0, k, err, errlen);
    if (rc) { w5set_close(s); return NULL; }
    w5set_build_colmap(s);
    return s;
}
/* 1: one of them says which ids its rows have (a piece that was cleaned): the others count theirs from it */
static int join_ids(const W5Many *s) {
    for (uint32_t f = 0; f < s->gn[0]; f++) for (uint32_t q = 0; q < w5r_next(s->gf[0][f]); q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fo; uint64_t dl;
        w5r_ext(s->gf[0][f], q, &nm, &nl, &c, &cr, &fo, &dt, &dl);
        if (nl == 11 && !memcmp(nm, "vcol.rowids", 11)) return 1;
    }
    return 0;
}
/* writes them as one image. -> 0, 1: they stay as they are, -1 */
static int join_one(const char *path, const W5Seg *g, uint32_t n, uint32_t group, const W5Write *given, Files *f, char *err, size_t errlen) {
    W5Many *s = join_view(path, g, n, err, errlen);
    if (!s) return -1;
    W5Keep keep = {0}; Kept k; W5In *in = NULL; uint32_t nc = 0; W5R *x = NULL;
    int rc = -1;
    memset(&k, 0, sizeof k);
    if (edit_gather(s, &k, err, errlen)) goto out;
    if (k.nev || join_ids(s)) { rc = 1; goto out; }
    if (all_specs(s, &in, &nc, &keep, err, errlen)) goto out;
    W5Write own = *given, w;
    own.cluster_by = NULL; own.order = NULL; own.fec_pct = 0; own.ext = NULL; own.next = 0; own.events = NULL; own.nevents = 0; own.hash_dir = NULL; own.nhash_dir = 0;
    with_kept(&w, &own, &k, nc, NULL);
    w.cluster_by = NULL; w.order = NULL;
    char *t = files_new(f, path, "join", 0, group, g[0].row_start, s->rows);
    if (!t) { edit_fail(err, errlen, "no random bytes"); goto out; }
    if (write_in(t, in, nc, &w, err, errlen) || !(x = w5r_open(t, 0, 0, 2, err, errlen))) goto out;
    int same = w5r_rows(x) == s->rows && w5r_ncols(x) == nc;
    for (uint32_t c = 0; c < nc && same; c++) {
        uint32_t a, b; const uint8_t *p = w5r_name(x, c, &a), *q = w5r_name(s->gf[0][0], c, &b);
        same = a == b && !memcmp(p, q, a) && w5r_dtype(x, c) == w5r_dtype(s->gf[0][0], c) && !nested_fits(s, c, x, c, err, errlen);
    }
    rc = !same;
out:
    w5r_close(x); kept_free(&k); free(in); w5b_keep_free(&keep); w5set_close(s);
    return rc;
}
static int join_copy(int from, uint64_t off, uint64_t n, int to, uint64_t at) {
    uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20);
    int rc = 0;
    while (n && !rc) { const uint64_t m = n < 1 << 20 ? n : 1 << 20; rc = fec_read_all(from, b, m, off) || wall(to, b, m, at); off += m; at += m; n -= m; }
    free(b);
    return rc;
}
/* Image of len bytes at off in `from`, to `at` in `to`, as the start of a file with the identity k, or as an image inside of a file (k NULL). Only its first bytes, the places in its master table and both
 * footers are written anew; the data go word for word. *nlen: its length there, footer_crc: that of its new footer. 0, 1: nothing done, it has another form than what is written today, -1: errno */
static int image_move(int from, uint64_t off, uint64_t len, int to, uint64_t at, const VHead *k, uint64_t *nlen, uint32_t *footer_crc) {
    uint8_t h[HDR_READ], ft[FOOT];
    if (len < VCOL_HDR_LEAST + 2 * FOOT || len < HDR_READ) return 1;
    if (fec_read_all(from, h, sizeof h, off) || fec_read_all(from, ft, FOOT, off + len - FOOT)) return -1;
    if (!vcol_hdr_prefix_ok(h) || vcol_hdr_stamped(h) || hdr_short(h) || memcmp(ft, "VCLF\6\0", 6) || fec_r64(ft + 8) != len) return 1;
    const uint32_t a = vcol_hdr_at(h), b = k ? VCOL_HDR_BLOCK : VCOL_HDR_PREFIX_LEN;
    const uint64_t hlen = fec_r64(ft + 16), mo = fec_r64(ft + 32), mlen = fec_r64(ft + 48), more = (uint64_t)b - a;      /* modulo 2^64: it may become shorter */
    if (hlen != hdr_span(h) || hlen > len || mo > len - FOOT || mlen != len - FOOT - mo || mlen < 40 || mlen > 1u << 30 || mo < hlen + FOOT) return 1;
    uint8_t *m = (uint8_t *)edit_xmalloc((size_t)mlen), *n = (uint8_t *)edit_xcalloc((size_t)(hlen + VCOL_IDENT_LEN)), *p = NULL;
    int rc = -1;
    if (fec_read_all(from, m, mlen, off + mo) || fec_read_all(from, n + b, hlen - a, off + a)) goto out;
    const uint64_t np = fec_r32(m + 4), nm = fec_r32(m + 8), pa = fec_r64(m + 16), pn = fec_r64(m + 24);
    if (memcmp(m, "MST5", 4) || nm > 65536 || np > mlen / 80 || 36 + 80 * np + 64 * nm > mlen || pa > mo || pn != mo - pa) { rc = 1; goto out; }
    p = (uint8_t *)edit_xmalloc((size_t)pn + 1);
    if (fec_read_all(from, p, pn, off + pa)) goto out;
    hdr_p64(m + 16, pa + more);
    for (uint64_t q = 0; q < np; q++) hdr_p64(m + 32 + 80 * q, fec_r64(m + 32 + 80 * q) + more);
    for (uint64_t q = 0; q < nm; q++) hdr_p64(m + 32 + 80 * np + 64 * q, fec_r64(m + 32 + 80 * np + 64 * q) + more);
    uint8_t master[32], data[32];
    v9_sha256(m, mlen, master); dig_data(p, pn, master, data);
    hdr_p64(ft + 8, len + more); hdr_p64(ft + 16, hlen + more); hdr_p64(ft + 24, fec_r64(ft + 24) + more); hdr_p64(ft + 32, mo + more); hdr_p64(ft + 40, mo + more);
    fec_w32(ft + 56, box_crc(m, mlen)); fec_w32(ft + 60, box_crc(ft, 60));
    memcpy(n, h, VCOL_HDR_PREFIX_LEN);
    n[VCOL_OFF_STATE] = (uint8_t)(n[VCOL_OFF_STATE] & ~VCOL_S_IDENT);
    if (k) { n[VCOL_OFF_STATE] |= VCOL_S_IDENT; memcpy(n + VCOL_OFF_UID, k->uid, VCOL_UID_LEN); }
    hdr_p64(n + b + VCOL_B_HLEN, hlen + more); hdr_p64(n + b + VCOL_B_LEN, len + more); memcpy(n + b + VCOL_B_DATA_SHA, data, 32);
    hdr_p64(n + b + 120, hlen + more); memcpy(n + b + 168, master, 32);      /* the fixed body says both again */
    if (!hdr_grows(n)) { memcpy(n + VCOL_OFF_DATA_SHA, data, 32); hdr_size_put(n, len + more); }
    if (hdr_uid_make(n, hlen + more)) { errno = EIO; goto out; }
    hdr_digest(n, hlen + more, n + VCOL_OFF_HDR_SHA);
    if (wall(to, n, hlen + more, at) || wall(to, ft, FOOT, at + hlen + more) || join_copy(from, off + hlen + FOOT, mo - hlen - FOOT, to, at + hlen + more + FOOT) || wall(to, m, mlen, at + mo + more) || wall(to, ft, FOOT, at + mo + more + mlen)) goto out;
    *nlen = len + more; *footer_crc = box_crc(ft, FOOT);
    rc = 0;
out:;
    const int e = errno; free(m); free(n); free(p); errno = e;
    return rc;
}
/* 1: the image at off is the start of a file with an identity, 0: it is not, -1: errno */
static int image_ident(int fd, uint64_t off) {
    uint8_t h[56];
    return off ? 0 : fec_read_all(fd, h, sizeof h, off) ? -1 : vcol_hdr_prefix_ok(h) && vcol_hdr_ident(h);
}
/* a plain file with these segments: the first generation after its first segment. gone: what the new images replace; at: where in the list they stand */
static int join_file(const char *path, const W5Trailer *t, const uint8_t *gone, const uint32_t *at, const Files *f, uint8_t pct, char *err, size_t errlen) {
    static const uint8_t zero[8] = {0};
    char *tmp = tmp_name(path, "new");
    if (!tmp) return edit_fail(err, errlen, "no random bytes");
    W5Seg *seg = (W5Seg *)edit_xcalloc(((size_t)t->nseg + f->n) * sizeof *seg);
    int from = v9_open(path, (O_RDONLY | O_CLOEXEC) | O_BINARY), to = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, tmp_rights(tmp)), rc = from < 0 || to < 0;
    uint64_t pos = 0; uint32_t n = 0;
    for (uint32_t k = 0; k < t->nseg && !rc; k++) {
        uint32_t q = 0;
        while (q < f->n && at[q] != k) q++;
        if (gone[k] && q == f->n) continue;
        W5Seg s = t->seg[k];
        int fd = from;
        if (gone[k]) {
            V9Stat st;
            memset(&s, 0, sizeof s);
            if ((fd = v9_open(f->p[q], (O_RDONLY | O_CLOEXEC) | O_BINARY)) < 0 || v9_fstat(fd, &st)) rc = 1;
            else { s.len = (uint64_t)st.st_size; s.row_start = f->first[q]; s.nrows = f->rows[q]; s.group = f->groups[q]; }
        }
        const uint64_t pad = (8 - pos % 8) % 8;
        if (!rc) rc = wall(to, zero, pad, pos) || join_copy(fd, s.off, s.len, to, pos + pad);
        pos += pad;
        if (!rc && fd != from) { uint8_t foot[FOOT]; rc = fec_read_all(fd, foot, FOOT, s.len - FOOT); s.footer_crc = box_crc(foot, FOOT); }
        if (fd >= 0 && fd != from) v9_close_fd(fd);
        s.off = pos; pos += s.len; memset(&s.page, 0, sizeof s.page); seg[n++] = s;      /* a new file: no page of its list is there yet */
    }
    uint64_t end = 0;
    if (!rc) rc = box_list(to, pos, seg, n, NULL, t->ngroups, t->rows, 2, seg[0].len, NULL, &end);      /* 2: no state before this one, see parts_file */
    const int e = errno;
    if (from >= 0) v9_close_fd(from);
    if (to >= 0) v9_close_fd(to);
    errno = e;
    if (rc) edit_fail(err, errlen, "%s: %s", tmp, strerror(errno));
    else if (pct && fec_add_held(tmp, pct, err, errlen)) rc = 1;
    else if (rename_held(tmp, path)) { edit_fail(err, errlen, "%s: %s", path, strerror(errno)); rc = 1; }
    if (rc) v9_unlink(tmp);
    free(tmp); free(seg);
    return rc ? -1 : 0;
}
/* the caller has the writers' lock and nothing of the file open; t: its state. *did: the table has other segments now. What goes wrong before that is no error: every row
 * is where it was, and a later append tries again. -> 0, or -1: in a database file, and the change that is open has to be taken back */
static int join_small(const char *path, const W5Trailer *t, const W5Write *w, uint8_t pct, int *did, char *err, size_t errlen) {
    char e[256] = "";
    *did = 0;
    for (uint32_t k = 0; k < t->nseg; k++) if (t->seg[k].flags) return 0;
    if (!vt_is(path) && t->seg[0].off) return 0;
    Files f = {0};
    uint8_t *gone = (uint8_t *)edit_xcalloc(t->nseg);
    W5Seg *g = (W5Seg *)edit_xmalloc((size_t)t->nseg * sizeof *g); uint32_t *at = (uint32_t *)edit_xmalloc((size_t)t->nseg * 4);
    int rc = 0; int64_t unit = -1;
    for (uint32_t gr = 0; gr < t->ngroups && rc >= 0; gr++) {
        uint32_t n = 0, m;
        for (uint32_t k = 0; k < t->nseg; k++) if (t->seg[k].group == gr) g[n++] = t->seg[k];
        qsort(g, n, sizeof *g, cmp_row);
        JoinRun *r = join_plan(g, n, t, JOIN_ROWS, JOIN_MOST, &m);
        if (m < n - (n > 0) && unit < 0) {                           /* something to join: does the table stand in small blobs? The first image says it */
            unit = 0;
            for (uint32_t k = 0; k < t->nseg; k++) if (!t->seg[k].group && !t->seg[k].row_start) { W5Many *x = join_view(path, &t->seg[k], 1, e, sizeof e); if (x) unit = (int64_t)parts_blobs(x); w5set_close(x); break; }
        }
        if (unit > 0) { free(r); r = join_plan(g, n, t, (uint64_t)unit, JOIN_MOST / 16, &m); }
        for (uint32_t k = 0; k < m && rc >= 0; k++) {
            if (r[k].b - r[k].a < 2) continue;
            const uint32_t had = f.n;
            rc = join_one(path, g + r[k].a, r[k].b - r[k].a, gr, w, &f, e, sizeof e);
            if (rc && f.n > had) { f.n--; v9_unlink(f.p[f.n]); free(f.p[f.n]); }
            if (rc) continue;
            for (uint32_t q = 0; q < t->nseg; q++) {
                const W5Seg *x = &t->seg[q];
                if (x->group != gr || x->row_start < g[r[k].a].row_start || x->row_start >= g[r[k].a].row_start + r[k].rows) continue;
                gone[q] = 1;
                if (x->row_start == g[r[k].a].row_start) at[had] = q;
            }
        }
        free(r);
    }
    rc = 0;
    if (f.n) {
        if (vt_is(path)) rc = vt_join(path, gone, t->nseg, at, (const char *const *)f.p, f.first, f.rows, f.groups, f.n, err, errlen);
        else if (join_file(path, t, gone, at, &f, pct, e, sizeof e)) goto out;
        *did = !rc;
    }
out:
    files_free(&f); free(gone); free(g); free(at);
    return rc;
}
