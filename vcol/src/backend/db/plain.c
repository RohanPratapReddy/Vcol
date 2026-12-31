/* db/plain.c: a plain .vcol file read as a database: "main" with the tables of its table list, or with one table called like the file. For commands in SQL and documents on every file; included by db.c.
 *
 * The registry is made in memory from the segment list of the file. Commands only read it: vdb_init makes a database of it.
 *
 * A table of a file with a table list is changed by its address (vdb_address(file, "main", name)) with the functions for tables: w5_append, w5_update_rows, w5_apply .. They work as
 * for a table of a database, with the same steps (vt_* in db.c). Only how the bytes reach the file is that of plain files, and stands here:
 * - New segments go behind the end, then a list of all segments with the directory of the tables (table/box.c). A mark says where the last state ends (mark_begin), so readers and
 *   the next writer after a crash find that one.
 * - When segments go (a fold, a table that is dropped), the file is written again under another name and renamed. Segments are copied byte for byte. An image that other tables
 *   share with one that goes is taken apart: every table that stays gets an image of its own. */

/* 1: a .vcol file that is no database. A file whose end is missing is none: it says so when it is read */
static int vr_plain(const char *file) { const int e = errno, yes = !vt_is(file) && !vr_is(file) && w5box_is(file) >= 0; errno = e; return yes; }

/* the same as long as the file is the same: from its inode and what: "db", "table", or a table of a list */
static void vr_plain_id(uint8_t id[16], uint64_t ino, const char *what) {
    uint8_t b[24] = {0};
    box_p64(b, ino); memcpy(b + 8, what, strlen(what));
    w5_blake2b(id, 16, NULL, 0, b, sizeof b);
}
/* sn: the state a transaction began with, or NULL. It is read for as long as it lasts, whatever has been added since; only a file written anew ends the transaction */
static VReg *vr_plain_load(const char *file, const VSnap *sn, int rw, char *err, size_t errlen) {
    PtList s = {0};
    V9Stat st;
    VReg *r = vr_none();
    VrDb *d; VrTab *t; uint8_t id[16];
    char *stem = NULL;
    if ((r->fd = v9_open(file, ((rw ? O_RDWR : O_RDONLY) | O_CLOEXEC) | O_BINARY)) < 0 || v9_fstat(r->fd, &st)) { VU_SYS(file); goto bad; }
    r->ino = (uint64_t)st.st_ino; r->plain = 1;
    if (sn ? sn->ino != r->ino || pt_list(file, &sn->end, &s, err, errlen) : pt_list(file, NULL, &s, err, errlen)) {
        if (sn) vu_fail(err, errlen, VU_E_CONFLICT, "%s: the file was written anew since the transaction began: begin again", file);
        goto bad;
    }
    r->end = s.end; r->named = s.named; r->next_tab = s.next; r->all = s.all; r->nall = s.nall; s.all = NULL;
    vr_plain_id(r->id, r->ino, "file"); r->ver = 2; r->gen = s.gen;
    if (!(d = vr_new_db(r, "main"))) { vu_fail(err, errlen, VU_E_IO, "no random bytes"); goto bad; }
    vr_plain_id(d->id, r->ino, "db");
    for (uint32_t k = 0; k < s.n; k++) {
        PtTab *x = &s.t[k];
        char what[16];
        snprintf(what, sizeof what, s.named ? "t%u" : "table", x->id);
        vr_plain_id(id, r->ino, what);
        if (!s.named) stem = vd_stem(file);
        vr_give_id = id; t = vr_new_tab(r, d, s.named ? x->name : stem); vr_give_id = NULL;
        vd_blank(t, VDB_SQL, VDB_BOTH);
        t->seg = x->seg; x->seg = NULL; t->in_file = s.named ? x->id + 1 : 0;
        t->nseg = x->nseg; t->ngroups = x->ngroups; t->rows = x->rows; t->gen = d->gen = s.gen;
        for (uint32_t q = 0; q < t->nseg && !s.named; q++) t->live += t->seg[q].len;
        d->live = s.named ? r->end : t->live;                         /* the tables of a list share their bytes */
    }
    for (uint32_t q = 0, z; q < r->nall && s.named; q = z) {         /* tables that share an image have equal parts of it. Its entries stand side by side */
        for (z = q + 1; z < r->nall && r->all[z].off == r->all[q].off; z++) { }
        for (uint32_t k = q; k < z; k++) {
            uint32_t a = 0, b = d->nt;
            while (a < b) { const uint32_t m = a + (b - a) / 2; if (d->t[m].in_file < r->all[k].table) a = m + 1; else b = m; }
            if (a < d->nt) d->t[a].live += r->all[q].len / (z - q) + (k == q ? r->all[q].len % (z - q) : 0);
        }
    }
    pt_free(&s);
    free(stem);
    return r;
bad:
    free(stem); pt_free(&s); vr_free(r);
    return NULL;
}
/* A command that only reads, failed, and the plain file was changed meanwhile: a file written anew (its many small segments were joined) is another file. The command is run again then. So is any command
 * on a database file that was rewritten (VACUUM, the clean-up) while it ran, if it is no part of a transaction and has saved nothing: a reader does not notice who else is there */
static uint64_t vd_at(const Vdb *d) { if (!d || d->in) return 0; vt_gone = 0; return d->plain ? vu_stamp(d->file) : vt_saved + 1; }
static int vd_anew(const Vdb *d, uint64_t *at, int rc) {
    if (!*at || (rc != VU_E_CONFLICT && rc != VU_E_CORRUPT && rc != VU_E_IO && rc != VU_E_UNSUPPORTED && rc != VU_E_NOTFOUND)) return 0;
    if (!d->plain) { if (rc != VU_E_CONFLICT || !vt_gone || d->in || vt_saved + 1 != *at) return 0; vt_gone = 0; vt_code = 0; v9_sleep_ms(1); return 1; }
    const uint64_t was = *at;
    if ((*at = vu_stamp(d->file)) == was) return 0;
    v9_sleep_ms(1);
    return 1;
}

/* ================================================================ changes of a plain file with several tables */

static void vck_sync_dir(const char *file);                           /* utils/checkpoints */
/* before the first byte: the mark, and the repair bytes go off */
static int pt_ready(VTx *x, char *err, size_t errlen) {
    V9Stat st;
    if (x->noted) return VU_OK;
    const uint8_t pct = w5_fec_pct(x->file);
    if (mark_begin(x->file) < 0) return VU_SYS(x->file);
    x->noted = 1; x->fec_pct = pct;
    x->fec = pct ? fec_keep(x->file) : NULL;
    if (v9_fstat(x->r->fd, &st) || ((uint64_t)st.st_size > x->base && v9_ftruncate(x->r->fd, x->base))) return VU_SYS(x->file);
    return VU_OK;
}
static void pt_done(VTx *x) { fec_keep_free(x->fec); x->fec = NULL; x->noted = 0; mark_end(); }
/* the file as it was */
static void pt_cut(VTx *x) {
    char e[200];
    if (!x->noted) return;
    if (mark_own) {                                                  /* else another file is there already */
        if (!mark_cut(x->r->fd, x->base) && x->fec_pct) fec_again(x->file, x->fec_pct, x->fec, x->base, e, sizeof e);
    }
    pt_done(x);
}
/* the tables of r as they stand in the directory of a list; the names stay those of r. free(l->t) */
static uint64_t pt_say_all(const VReg *r, PtList *l) {
    const VrDb *d = &r->db[0];
    uint64_t rows = 0;
    memset(l, 0, sizeof *l);
    l->t = (PtTab *)box_xcalloc(((size_t)d->nt + 1) * sizeof *l->t); l->next = r->next_tab;
    for (uint32_t k = 0; k < d->nt; k++) {
        PtTab *t = &l->t[l->n++];
        t->id = d->t[k].in_file - 1; t->name = d->t[k].name; t->rows = d->t[k].rows; t->ngroups = d->t[k].ngroups; rows += t->rows;
    }
    return rows;
}
static void pt_count(PtList *l, const W5Seg *s, uint32_t n) { for (uint32_t k = 0; k < n; k++) { PtTab *t = pt_by_id(l, s[k].table - 1); if (t) t->nseg++; } }
/* an image of one table without rows: it only says the columns. A file of one table cannot say that, so it has a table list */
static int pt_empty_file(const char *tmp, const VrTab *t, const W5In *in, uint32_t n, char *err, size_t errlen) {
    W5Write w; w5_write_defaults(&w);
    const W5TableIn one = {t->name, in, n, &w, t->in_file - 1};
    const WrTabs a = {&one, 1, t->in_file};
    return write_tabs(tmp, &a, &w, err, errlen);
}
/* the columns of s, or in, without a row */
static int pt_less(W5Many *s, const W5In *in, uint32_t n, W5In **out, uint32_t *nout, W5Keep *keep, char *err, size_t errlen) {
    W5In *all = NULL; const uint64_t none = 0;
    if (s) { if (all_specs(s, &all, &n, keep, err, errlen)) { free(all); return -1; } in = all; }
    W5In *o = (W5In *)edit_xcalloc(((size_t)n + 1) * sizeof *o);
    int rc = 0;
    for (uint32_t k = 0; k < n && !rc; k++) if (in[k].rows) rc = in_pick(&in[k], &none, 0, &o[k], keep, err, errlen); else o[k] = in[k];
    free(all);
    if (rc) { free(o); return -1; }
    *out = o; *nout = n;
    return 0;
}
/* inside a change: the table keeps its columns and loses its rows */
static int pt_none(const char *path, W5Many *s, const W5In *in, uint32_t n, char *err, size_t errlen) {
    VrDb *d; VrTab *t; W5Keep keep = {0}; W5In *less = NULL; uint32_t m = 0;
    if (vt_need_tx(path, &d, &t, err, errlen)) return -1;
    char *tmp = tmp_name(path, "new");
    if (!tmp) return edit_fail(err, errlen, "no random bytes");
    int rc = pt_less(s, in, n, &less, &m, &keep, err, errlen) || pt_empty_file(tmp, t, less, m, err, errlen);
    if (!rc) {
        const W5Seg one = {0};
        vr_let_go(vt_tx->r, t);
        rc = vt_put_file(vt_tx, d, t, tmp, one, 0, err, errlen);
        t->ngroups = 1;
    }
    v9_unlink(tmp); free(tmp); free(less); w5b_keep_free(&keep);
    return rc ? -1 : 0;
}
/* segment s of table t, taken out of an image that it shares, as a file of its own: the same rows in the same order */
static int pt_apart(VTx *x, const VrTab *t, const W5Seg *s, const char *tmp, char *err, size_t errlen) {
    char *a = vdb_address(x->file, x->r->db[0].name, t->name);
    W5Many *v = join_view(a, s, 1, err, errlen);
    free(a);
    if (!v) return -1;
    W5Keep keep = {0}; Kept k; W5In *in = NULL; uint32_t n = 0;
    int rc = -1;
    memset(&k, 0, sizeof k);
    if (!s->nrows) { if (!pt_less(v, NULL, 0, &in, &n, &keep, err, errlen)) rc = pt_empty_file(tmp, t, in, n, err, errlen); }
    else if (!edit_gather(v, &k, err, errlen) && !all_specs(v, &in, &n, &keep, err, errlen)) {
        W5Write d, w;
        w5_write_defaults(&d);
        with_kept(&w, &d, &k, n, NULL);
        rc = write_in(tmp, in, n, &w, err, errlen);
    }
    kept_free(&k); free(in); w5b_keep_free(&keep); w5set_close(v);
    return rc;
}
/* 1: every table in the image of s is still there and uses it, 0: not, -1 */
static int pt_whole(const VTx *x, const W5Seg *s, char *err, size_t errlen) {
    V5File *f = v5_open_part(x->r->fd, NULL, s->off + s->len, s->off, s->len, 2 | V5_KNOWS, err, errlen);
    if (!f) return -1;
    const V5Table *t;
    const uint32_t n = v5_tables(f, &t);
    const VrDb *d = &x->r->db[0];
    int yes = 1;
    for (uint32_t k = 0; k < n && yes; k++) {
        yes = 0;
        for (uint32_t q = 0; q < d->nt && !yes; q++) if (d->t[q].in_file == t[k].id + 1) for (uint32_t z = 0; z < d->t[q].nseg && !yes; z++) yes = d->t[q].seg[z].off == s->off;
    }
    v5_close(f);
    return yes;
}
static int pt_cmp(const void *a, const void *b) { const W5Seg *x = (const W5Seg *)a, *y = (const W5Seg *)b; return x->off != y->off ? (x->off < y->off ? -1 : 1) : x->table < y->table ? -1 : x->table > y->table; }
/* permissions of the file, and the types of all its images, into the prefix of the first of them */
static int pt_head(int fd, const VHead *k, const uint8_t types[VCOL_TYPES_LEN]) {
    uint8_t h[HDR_READ];
    const int is = hdr_get(fd, h);
    if (is <= 0) { if (!is) errno = EINVAL; return -1; }
    h[VCOL_OFF_MAY] = k->may;
    h[VCOL_OFF_STATE] = (uint8_t)((h[VCOL_OFF_STATE] & ~VCOL_S_NO_INNER) | (k->state & VCOL_S_NO_INNER) | VCOL_S_GROWS);
    for (int q = 0; q < VCOL_TYPES_LEN; q++) h[VCOL_OFF_TYPES + q] |= types[q];
    memset(h + VCOL_OFF_SIZE, 0, 24); memset(h + VCOL_OFF_META_SHA, 0, 64); memset(h + VCOL_OFF_HDR_ECC, 0, 48);
    return hdr_store(fd, h, 0);
}
/* the file without what is not needed any more, in the place of the old one */
static int pt_anew(VTx *x, char *err, size_t errlen) {
    VReg *r = x->r; VrDb *d = &r->db[0];
    VHead head;
    typedef struct { uint64_t was, now; } Moved;
    uint32_t most = 1, n = 0, nm = 0;
    for (uint32_t k = 0; k < d->nt; k++) most += d->t[k].nseg;
    const int is = hdr_head(x->file, &head);
    if (is <= 0) return is ? VU_SYS(x->file) : VR_BAD("%s: bad header", x->file);
    char *tmp = tmp_name(x->file, "new"), *part = tmp_name(x->file, "segment");
    if (!tmp || !part) { free(tmp); free(part); return vu_fail(err, errlen, VU_E_IO, "no random bytes"); }
    W5Seg *seg = (W5Seg *)edit_xcalloc((size_t)most * sizeof *seg);
    Moved *mv = (Moved *)edit_xcalloc((size_t)most * sizeof *mv);      /* images that several tables share and that stay whole */
    uint8_t types[VCOL_TYPES_LEN] = {0};
    uint64_t pos = 0, end = 0;
    int to = v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0644), rc = to < 0 ? VU_SYS(tmp) : VU_OK;
    for (uint32_t q = 0; q < d->nt && !rc; q++) for (uint32_t k = 0; k < d->t[q].nseg && !rc; k++) {
        const VrTab *t = &d->t[q];
        W5Seg s = t->seg[k];
        uint32_t z = 0;
        while (z < nm && mv[z].was != s.off) z++;
        if (z < nm) { s.off = mv[z].now; memset(&s.page, 0, sizeof s.page); seg[n++] = s; continue; }
        const int strange = (head.stamped || head.ident) && !pos != !s.off;      /* the block of a partition, a version or an identity stands in the first image, and in no other */
        const int whole = strange ? 0 : pt_whole(x, &s, err, errlen);
        if (whole < 0) { rc = VU_E_CORRUPT; break; }
        if (whole) {
            const uint64_t was = s.off;
            if (vd_types(r->fd, s.off, types) || vt_copy(r->fd, s.off, s.len, to, &pos, &s.off)) rc = VU_SYS(x->file);
            else mv[nm++] = (Moved){was, s.off};
        } else {
            box_Map m;
            const VHead *was = w5_head;
            if ((head.stamped || head.ident) && !pos) w5_head = &head;
            const int bad = pt_apart(x, t, &s, part, err, errlen);
            w5_head = was;
            if (bad || map_file(part, &m, err, errlen)) rc = vu_classify(0, err);
            else {
                memset(s.b, 0, sizeof s.b); s.nb = 0;
                s.len = w5_content_end_buf(m.p, m.n); s.footer_crc = box_crc(m.p + s.len - FOOT, FOOT);
                for (int b = 0; b < VCOL_TYPES_LEN; b++) types[b] |= m.p[VCOL_OFF_TYPES + b];
                if (vr_put(to, &pos, m.p, s.len, &s.off)) rc = VU_SYS(tmp);
                unmap(&m);
            }
            v9_unlink(part);
        }
        memset(&s.page, 0, sizeof s.page);
        seg[n++] = s;
    }
    if (!rc && pt_head(to, &head, types)) rc = VU_SYS(tmp);
    if (!rc) {
        PtList l;
        qsort(seg, n, sizeof *seg, pt_cmp);
        const uint64_t rows = pt_say_all(r, &l);
        pt_count(&l, seg, n);
        if (box_list(to, pos, seg, n, &l, l.n, rows, 1, seg[0].len, NULL, &end)) rc = VU_SYS(tmp);
        free(l.t);
    }
    if (to >= 0) v9_close_fd(to);
    if (!rc && x->fec_pct && fec_add_held(tmp, x->fec_pct, err, errlen)) rc = vu_classify(0, err);
    if (!rc) {                                                       /* no handle on the file while it is replaced (Windows) */
        if (r->fd >= 0) v9_close_fd(r->fd);
        r->fd = -1;
        if (rename_held(tmp, x->file)) {
            rc = VU_SYS(x->file);
            r->fd = v9_open(x->file, (O_RDWR | O_CLOEXEC) | O_BINARY);
        } else { vck_sync_dir(x->file); VLOG_COUNT(VCOL_COUNT_BYTES_WRITTEN, end); }
    }
    if (rc) v9_unlink(tmp);
    free(tmp); free(part); free(seg); free(mv);
    return rc;
}
static int pt_publish(VTx *x, char *err, size_t errlen) {
    VReg *r = x->r; VrDb *d = &r->db[0];
    int rc = VU_OK;
    if (!d->nt) return vu_fail(err, errlen, VU_E_ARG, "a file keeps at least one table: delete the file instead");
    for (uint32_t k = 0; k < d->nt; k++) if (!d->t[k].nseg) return vu_fail(err, errlen, VU_E_OTHER, "table '%s' has no columns", d->t[k].name);
    if ((rc = vt_to_file(x, err, errlen)) || (rc = pt_ready(x, err, errlen))) return rc;
    if (r->ngone) rc = pt_anew(x, err, errlen);
    else {
        PtList l;
        uint64_t end = 0;
        const uint64_t rows = pt_say_all(r, &l);
        pt_count(&l, r->all, r->nall);
        for (uint32_t k = 0; k < l.n; k++) if (l.t[k].nseg != d->t[k].nseg && !l.t[k].nseg) { free(l.t); return vu_fail(err, errlen, VU_E_OTHER, "table '%s' would lose its segments", d->t[k].name); }
        if (hdr_grow(r->fd, NULL) < 0 || box_list(r->fd, x->pos, r->all, r->nall, &l, l.n, rows, r->gen + 1, x->base, NULL, &end)) rc = VU_SYS(x->file);
        free(l.t);
        if (!rc && x->fec_pct && fec_again(x->file, x->fec_pct, x->fec, x->base, err, errlen)) rc = VU_E_IO;
        if (!rc) VLOG_COUNT(VCOL_COUNT_BYTES_WRITTEN, end - x->base);
    }
    if (rc) return rc;                                               /* vt_undo cuts it */
    pt_done(x);
    if (vlog_on()) vcol_count_add(VCOL_COUNT_COMMITS, 1);
    if (vt_reload(x, err, errlen)) x->failed = 1;                    /* what was asked for is done; this handle cannot go on */
    return VU_OK;
}

/* ================================================================ tables come, go and get names */

/* named: a file without a table list gets one here; its table is called like the file */
static int pt_enter(const char *path, int named, uint32_t need, W5Lock *l, char *err, size_t errlen) {
    uint8_t s[VCOL_STAMP_LEN]; VHead k;
    l->fd = l->mutex = -1;
    if (!path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed, not a table inside one");
    if (vr_is(path)) return vu_fail(err, errlen, VU_E_ARG, "%s: this is a database file: vdb_create, vdb_drop and vdb_rename are for its tables", path);
    if (w5box_is(path) < 0) return VU_SYS(path);
    const int inside = vt_tx && !strcmp(vt_tx->file, path) && vt_tx->r->plain && vt_tx->r->named;      /* a change of this file is going on: the file itself is between two states */
    if (need != VCOL_MAY_WRITE && stamp_of(path, s) == 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file of a set keeps its tables as they are: the lookup file names them", path);
    if (!inside && !pt_named(path)) {
        if (!named) return vu_fail(err, errlen, VU_E_ARG, "%s holds one table and no list of tables", path);
        if (stamp_of(path, s) > 0 || (hdr_head(path, &k) > 0 && k.flags)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a file of a set, a version and an archive hold what they hold: no tables beside it", path);
        W5Many *m = w5set_open(path, 2, err, errlen);
        if (!m) return vu_classify(0, err);
        const int safe = sf_is(m);                                   /* 1: nothing is in it that a safe file must not have, as in many small ones */
        w5set_close(m);
        if (safe > 1) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "%s: a safe file with hashes holds one table", path);
    }
    vt_code = 0; vt_unnamed = named;
    const int bad = vt_enter(path, l, err, errlen);
    vt_unnamed = 0;
    if (bad) return vt_code ? vt_code : vu_classify(0, err);
    VReg *r = vt_tx->r;
    int rc = r->plain ? VU_OK : vu_fail(err, errlen, VU_E_CONFLICT, "%s: the file became a database meanwhile", path);
    if (!rc && may_go(path, need, err, errlen)) rc = VU_E_PERM;
    if (!rc && !r->named) {
        VrTab *t = &r->db[0].t[0];
        if (!(rc = vr_name_ok(t->name, err, errlen))) {
            r->named = 1; r->next_tab = 1; t->in_file = 1;
            if (!r->nall) {                                          /* one image without a list of segments behind it */
                r->all = (W5Seg *)edit_xrealloc(r->all, ((size_t)t->nseg + 1) * sizeof *r->all);
                memcpy(r->all, t->seg, (size_t)t->nseg * sizeof *r->all);
                r->nall = t->nseg;
            }
            for (uint32_t q = 0; q < r->nall; q++) r->all[q].table = 1;
            for (uint32_t q = 0; q < t->nseg; q++) t->seg[q].table = 1;
        }
    }
    if (rc) { char e[8]; vt_leave(l, rc, e, sizeof e); }
    return rc;
}
/* the tables of a listed file as those of d, a new database. The segments go to a file of their own (*tmp, which the caller deletes; r->fd reads it): in a database no two tables share an image.
 * The lock is held */
static int pt_to_db(const char *path, VReg *r, VrDb *d, char **tmp, char *err, size_t errlen) {
    VTx x = {0};
    uint64_t pos = 0;
    char *part = tmp_name(path, "segment");
    if (!(*tmp = tmp_name(path, "database")) || !part) { free(part); return vu_fail(err, errlen, VU_E_IO, "no random bytes"); }
    if (!(x.r = vr_plain_load(path, NULL, 0, err, errlen))) { free(part); return vu_classify(0, err); }
    x.file = (char *)path;
    r->fd = v9_open(*tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600);
    int rc = r->fd < 0 ? VU_SYS(*tmp) : VU_OK;
    const VrDb *from = &x.r->db[0];
    for (uint32_t k = 0; k < from->nt && !rc; k++) {
        const VrTab *q = &from->t[k];
        VrTab *t = vr_new_tab(r, d, q->name);
        if (!t) { rc = vu_fail(err, errlen, VU_E_IO, "no random bytes"); break; }
        vd_blank(t, VDB_SQL, VDB_BOTH);
        if (!q->rows) {                                              /* the columns alone */
            VuSchema c = {0};
            char *a = vdb_address(path, from->name, q->name);
            W5Many *s = w5set_open(a, 2, err, errlen);
            free(a);
            if (!s) rc = vu_classify(0, err);
            else if (!(rc = vt_schema(s, &c))) vt_declare(t, &c);
            vu_schema_free(&c); w5set_close(s);
            continue;
        }
        t->seg = (W5Seg *)edit_xcalloc(((size_t)q->nseg + 1) * sizeof *t->seg);
        t->ngroups = q->ngroups; t->rows = q->rows; t->gen = q->gen;
        for (uint32_t z = 0; z < q->nseg && !rc; z++) {
            W5Seg s = q->seg[z];
            const V5Table *list;
            V5File *f = v5_open_part(x.r->fd, NULL, s.off + s.len, s.off, s.len, 2 | V5_KNOWS, err, errlen);
            if (!f) { rc = VU_E_CORRUPT; break; }
            const int alone = !v5_tables(f, &list) && !image_ident(x.r->fd, s.off);
            v5_close(f);
            if (alone) { if (vt_copy(x.r->fd, s.off, s.len, r->fd, &pos, &s.off)) rc = VU_SYS(*tmp); }
            else {
                box_Map m;
                if (pt_apart(&x, q, &s, part, err, errlen) || map_file(part, &m, err, errlen)) rc = vu_classify(0, err);
                else {
                    memset(s.b, 0, sizeof s.b); s.nb = 0;
                    s.len = w5_content_end_buf(m.p, m.n); s.footer_crc = box_crc(m.p + s.len - FOOT, FOOT);
                    if (vr_put(r->fd, &pos, m.p, s.len, &s.off)) rc = VU_SYS(*tmp);
                    unmap(&m);
                }
                v9_unlink(part);
            }
            memset(&s.page, 0, sizeof s.page); s.table = 0;
            t->seg[t->nseg++] = s; t->live += s.len;
        }
    }
    vr_free(x.r); free(part);
    return rc;
}
static int pt_leave(W5Lock *l, int rc, char *err, size_t errlen) {
    const int bad = vt_leave(l, rc, err, errlen);
    rc = !bad ? VU_OK : rc ? rc : vt_code ? vt_code : vu_classify(0, err);
    vt_code = 0;
    return rc;
}
static int pt_find(const char *name, VrTab **t, char *err, size_t errlen) {
    VrDb *d = &vt_tx->r->db[0];
    for (uint32_t k = 0; k < d->nt; k++) if (!strcmp(d->t[k].name, name)) { *t = &d->t[k]; return VU_OK; }
    return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: no table '%s'", vt_tx->file, name);
}
static int w5file_table_add_go(const char *path, const char *name, const W5In *in, uint32_t n, const W5Write *given, char *err, size_t errlen) {
    W5Write w; W5Lock l; V9Stat st; VrTab *t;
    int rc = vr_name_ok(name, err, errlen);
    if (rc) return rc;
    if (!in || !n) return vu_fail(err, errlen, VU_E_ARG, "no columns");
    if (given) w = *given; else w5_write_defaults(&w);
    if (path && !vt_is(path) && v9_stat(path, &st) && errno == ENOENT) {
        const W5TableIn one = {name, in, n, NULL, 0};
        return w5_write_tables(path, &one, 1, &w, err, errlen) ? vu_classify(0, err) : VU_OK;
    }
    if (w.safe || w.versioned || w.fec_pct) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "a new table is neither safe nor a version, and repair bytes belong to the whole file");
    char *tmp = path ? tmp_name(path, "first") : NULL;
    if (path && !tmp) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    if (tmp && in[0].rows && write_in(tmp, in, n, &w, err, errlen)) rc = vu_classify(0, err);      /* before the lock */
    if (!rc && !(rc = pt_enter(path, 1, VCOL_MAY_CREATE, &l, err, errlen))) {
        VTx *x = vt_tx; VReg *r = x->r; char no[8];
        if (!pt_find(name, &t, no, sizeof no)) rc = vu_fail(err, errlen, VU_E_EXISTS, "there is a table '%s' already", name);
        else if (r->next_tab >= V5_TABLES_MOST) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: no more numbers for tables", path);
        else if (!(t = vr_new_tab(r, &r->db[0], name))) rc = vu_fail(err, errlen, VU_E_IO, "no random bytes");
        else {
            W5Seg s = {0};
            vd_blank(t, VDB_SQL, VDB_BOTH);
            t->in_file = ++r->next_tab;
            t->ngroups = 1; t->rows = s.nrows = in[0].rows;
            if (!in[0].rows && pt_empty_file(tmp, t, in, n, err, errlen)) rc = vu_classify(0, err);
            if (!rc) rc = vt_to_file(x, err, errlen);
            if (!rc) rc = vt_put_file(x, &r->db[0], t, tmp, s, 0, err, errlen);
            x->touched = 1;
        }
        rc = pt_leave(&l, rc, err, errlen);
    }
    if (tmp) v9_unlink(tmp);
    free(tmp);
    if (!rc) VLOG_COUNT(VCOL_COUNT_ROWS_WRITTEN, in[0].rows);
    return rc;
}
int w5file_table_add(const char *path, const char *name, const W5In *in, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_WRITE, VCOL_SUB_WRITER, err, errlen);
    const int rc = w5file_table_add_go(path, name, in, n, w, err, errlen);
    VLOG_DONE(c_, rc, path, in && n ? in[0].rows : 0);
    return rc;
}
int w5file_table_drop(const char *path, const char *name, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WRITER, err, errlen);
    W5Lock l; VrTab *t;
    int rc = !name ? vu_fail(err, errlen, VU_E_ARG, "which table?") : pt_enter(path, 0, VCOL_MAY_DELETE, &l, err, errlen);
    if (!rc) {
        VReg *r = vt_tx->r;
        if (!(rc = pt_find(name, &t, err, errlen))) {
            if (r->db[0].nt == 1) rc = vu_fail(err, errlen, VU_E_ARG, "a file keeps at least one table: delete the file instead");
            else { vr_drop_tab(r, &r->db[0], t); vt_tx->touched = 1; }
        }
        rc = pt_leave(&l, rc, err, errlen);
    }
    VLOG_DONE(c_, rc, path, 0);
    return rc;
}
int w5file_table_rename(const char *path, const char *name, const char *to, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(-1, VCOL_SUB_WRITER, err, errlen);
    W5Lock l; VrTab *t, *o;
    int rc = !name ? vu_fail(err, errlen, VU_E_ARG, "which table?") : vr_name_ok(to, err, errlen);
    if (!rc && !(rc = pt_enter(path, 0, VCOL_MAY_UPDATE, &l, err, errlen))) {
        char no[8];
        if (!(rc = pt_find(name, &t, err, errlen)) && strcmp(name, to)) {
            if (!pt_find(to, &o, no, sizeof no)) rc = vu_fail(err, errlen, VU_E_EXISTS, "there is a table '%s' already", to);
            else { vd_name(vt_tx, &vt_tx->r->db[0], t, to); }
        }
        rc = pt_leave(&l, rc, err, errlen);
    }
    VLOG_DONE(c_, rc, path, 0);
    return rc;
}
/* these tables into a file: a new one that appears when it is whole, or as one change of one that is there */
static int pt_put(const char *path, const W5TableIn *t, uint32_t n, const W5Write *w, char *err, size_t errlen) {
    int rc;
    if (vu_exists(path) == 0) {
        VuStage g;
        if ((rc = vu_stage_open(path, &g, err, errlen))) return rc;
        if (w5_write_tables(g.tmp, t, n, w, err, errlen)) { rc = vu_classify(0, err); vu_stage_abort(&g); return rc; }
        return vu_stage_commit(&g, VU_CREATE, NULL, err, errlen);
    }
    W5Lock l;
    if ((rc = pt_enter(path, 1, VCOL_MAY_CREATE, &l, err, errlen))) return rc;
    for (uint32_t k = 0; k < n && !rc; k++) rc = w5file_table_add(path, t[k].name, t[k].in, t[k].n, w, err, errlen);
    return pt_leave(&l, rc, err, errlen);
}
/* 1: the address is that of a table which a plain file does not have yet, or the file is not there: whoever writes a whole table makes it */
static int pt_missing(const char *path) {
    char *f; const char *db, *tab; int yes = 0;
    const int e = errno;
    if (!vt_split(path, &f, &db, &tab) && !strcmp(db, "main") && !vr_is(f)) {
        const int there = vu_exists(f);
        W5FileTables t; char no[200];
        if (!there) yes = 1;
        else if (there == 1 && !w5file_tables(f, &t, no, sizeof no)) {
            yes = 1;
            for (uint32_t k = 0; k < t.n && yes; k++) yes = strcmp(t.t[k].name, tab) != 0;
            w5file_tables_free(&t);
        }
    }
    free(f); errno = e;
    return yes;
}
static int pt_make(const char *path, const W5In *in, uint32_t n, const W5Write *given, char *err, size_t errlen) {
    char *f; const char *db, *tab;
    W5Write w = *given;
    w.versioned = 0;
    const int rc = vt_split(path, &f, &db, &tab) ? VU_E_ARG : w5file_table_add_go(f, tab, in, n, &w, err, errlen);
    free(f);
    return rc ? -1 : 0;
}
/* the file tmp, which a stream has written, as such a table: with its columns first, then with all rows; both are one change where the file is there */
static int pt_take(const char *path, const char *tmp, char *err, size_t errlen) {
    char *f; const char *db, *tab;
    W5In *in = NULL; uint32_t n = 0; W5Keep keep = {0}; W5Write w; W5Lock l, o;
    w5_write_defaults(&w);
    if (vt_split(path, &f, &db, &tab)) { free(f); return -1; }
    W5Many *m = w5set_open(tmp, 2, err, errlen);
    int rc = !m || pt_less(m, NULL, 0, &in, &n, &keep, err, errlen) ? -1 : 0;
    w5set_close(m);
    if (!rc && !vu_exists(f)) {                                      /* under another name, until it is whole */
        VuStage g;
        if (vu_stage_open(f, &g, err, errlen)) rc = -1;
        else {
            char *a = vdb_address(g.tmp, db, tab);
            rc = w5file_table_add_go(g.tmp, tab, in, n, &w, err, errlen) || vt_adopt(a, tmp, err, errlen) ? -1 : 0;
            free(a);
            if (rc) vu_stage_abort(&g); else rc = vu_stage_commit(&g, VU_CREATE, NULL, err, errlen) ? -1 : 0;
        }
    } else if (!rc && !(rc = pt_enter(f, 1, VCOL_MAY_CREATE, &o, err, errlen) ? -1 : 0)) {
        rc = w5file_table_add_go(f, tab, in, n, &w, err, errlen);
        if (!rc) rc = vt_enter(path, &l, err, errlen) ? -1 : vt_leave(&l, vt_all_new(path, tmp, err, errlen), err, errlen);
        rc = pt_leave(&o, rc, err, errlen) ? -1 : 0;
    }
    free(in); w5b_keep_free(&keep); free(f);
    return rc;
}
/* all tables, with one rewrite of the file */
static int pt_compact(const char *path, const W5Write *w, char *err, size_t errlen) {
    W5Lock l;
    int rc = pt_enter(path, 0, VCOL_MAY_WRITE, &l, err, errlen);
    if (rc) return -1;
    const VrDb *d = &vt_tx->r->db[0];
    for (uint32_t k = 0; k < d->nt && !rc; k++) {
        char *a = vdb_address(path, d->name, d->t[k].name);
        rc = d->t[k].rows ? w5_compact(a, w, err, errlen) : 0;
        free(a);
    }
    return pt_leave(&l, rc, err, errlen) ? -1 : 0;
}
