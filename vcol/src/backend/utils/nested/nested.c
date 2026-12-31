/* nested.c: Vcol files in Vcol files, see nested.h */
#include "nested.h"

/* ================================================================ 1. windows */

typedef struct { pthread_mutex_t mu; uint8_t *mem; const uint8_t *lent; W5Many *s; W5Blob *b; Vac *a; Vfs *v; char *path; uint64_t size; } NsWin;
static int64_t nw_pread(void *ctx, void *out, size_t n, uint64_t off) {
    NsWin *w = (NsWin *)ctx; char why[400] = ""; uint64_t got = 0; int rc = 0;
    if (off >= w->size || !n) return 0;
    if (n > w->size - off) n = (size_t)(w->size - off);
    if (n > 1u << 30) n = 1u << 30;
    if (w->lent) { memcpy(out, w->lent + off, n); return (int64_t)n; }
    const VSnap *was = vt_snap; const int code = vt_code; vt_snap = NULL;      /* this read may stand in the middle of a command on another file */
    pthread_mutex_lock(&w->mu);
    if (w->b) { w5blob_seek(w->b, off); const int64_t r = w5blob_read(w->b, (uint8_t *)out, n, why, sizeof why); if (r < 0) rc = -1; else got = (uint64_t)r; }
    else rc = w->a ? vac_read(w->a, w->path, off, out, n, &got, why, sizeof why) : vfs_read(w->v, w->path, off, (uint8_t *)out, n, &got, why, sizeof why);
    pthread_mutex_unlock(&w->mu); vt_snap = was; vt_code = code;
    if (!rc && !got) { rc = -1; snprintf(why, sizeof why, "it ends too early"); }      /* the file in the file system became shorter */
    if (rc) { vfi_clean(why); vfi_why_set(why); errno = EIO; return -1; }
    return (int64_t)got;
}
static void nw_close(void *ctx) {
    NsWin *w = (NsWin *)ctx; char e[200];
    if (w->b) w5blob_close(w->b);
    w5set_close(w->s); if (w->a) vac_close(w->a, e, sizeof e);
    if (w->v) vfs_close(w->v, e, sizeof e);
    pthread_mutex_destroy(&w->mu); free(w->path); free(w->mem); free(w);
}
/* a name for w, which it takes also after an error. path: what messages say */
static int nw_mount(NsWin *w, const char *path, char **name, char *err, size_t errlen) {
    static uint32_t no; VfiIo io; V9Stat st, c; VcfEnt e; uint8_t id[16];
    memset(&io, 0, sizeof io); memset(&c, 0, sizeof c); memset(&e, 0, sizeof e); pthread_mutex_init(&w->mu, NULL);
    if (v9_random_bytes(id, sizeof id)) { nw_close(w); return VU_SYS(path); }
    e.no = __atomic_add_fetch(&no, 1, __ATOMIC_RELAXED); vcf_st(id, &e, &c, w->size, &st);      /* a number of its own: nothing that is remembered about another file counts for it */
#ifndef _WIN32
    st.st_mode = S_IFREG | 0444; st.st_uid = geteuid();
#else
    st.st_mode = _S_IFREG | _S_IREAD;
#endif
    io.pread = nw_pread; io.close = nw_close; io.ctx = w; io.size = w->size; io.st = &st;
    if (vfi_mount(path, &io, name)) { nw_close(w); return VU_SYS(path); }
    return VU_OK;
}
/* bytes in the memory of the caller, who keeps them until vfi_unmount(*name) */
static int ns_lent(const uint8_t *p, uint64_t n, const char *path, char **name, char *err, size_t errlen) {
    NsWin *w = (NsWin *)edit_xcalloc(sizeof *w); w->lent = p; w->size = n; return nw_mount(w, path, name, err, errlen);
}
static int ns_head(const char *name, uint8_t h[HDR_READ], uint64_t *n, char *err, size_t errlen) {
    const int fd = v9_open(name, O_RDONLY | O_CLOEXEC | O_BINARY); if (fd < 0) return VU_SYS(name);
    uint64_t at = 0; int64_t r = 0; while (at < HDR_READ && (r = v9_pread(fd, h + at, HDR_READ - at, at)) > 0) at += (uint64_t)r;
    *n = at; const int rc = r < 0 ? VU_SYS(name) : VU_OK; v9_close_fd(fd); return rc;
}
static int ns_use(const char *name, uint8_t *use, int *locked, char *err, size_t errlen) {      /* what it is; an error when it can lie nowhere */
    uint8_t h[HDR_READ]; uint64_t n = 0; const char *why = NULL; memset(h, 0, sizeof h); int rc = ns_head(name, h, &n, err, errlen); if (rc) return rc;
    if (!strchr(name, VFI_MARK) && vcol_package_is(name) == 6) { *use = 6; if (locked) *locked = 0; return VU_OK; }      /* a part on the disk: its others are beside it */
    if (!(*use = hdr_use(h, n, &why))) return vu_fail(err, errlen, VU_E_DATA, "%s: %s", name, why ? why : "this is no Vcol file");
    if (locked) *locked = *use != 6 && (h[VCOL_OFF_FLAGS] & VCOL_F_ENC) != 0;
    return VU_OK;
}

/* ================================================================ 2. what is in a file */

typedef struct { char *db, *name; uint64_t rows; int split, part; } NsTab; /* split: its rows are in its partitions; part: it is one of them */
              /* db NULL: a file without databases; name NULL: its only table */
typedef struct { NsTab *t; uint32_t n, own; } NsTabs;                   /* own: without partitions */
static void nt_free(NsTabs *l) { for (uint32_t k = 0; k < l->n; k++) { free(l->t[k].db); free(l->t[k].name); } free(l->t); memset(l, 0, sizeof *l); }
static void nt_add(NsTabs *l, char *db, char *name, uint64_t rows, int part) { l->t = (NsTab *)conv_xrealloc(l->t, (l->n + 1ull) * sizeof *l->t); l->t[l->n++] = (NsTab){db, name, rows, 0, part}; l->own += !part; }
static int nt_list(const char *file, NsTabs *l, char *err, size_t errlen) {
    memset(l, 0, sizeof *l); int rc = VU_OK;
    if (!vdb_is(file)) {
        W5FileTables t; if (w5file_tables(file, &t, err, errlen)) return vu_classify(0, err);
        for (uint32_t k = 0; k < t.n; k++) nt_add(l, NULL, t.named ? v9_strdup(t.t[k].name) : NULL, t.t[k].rows, 0);
        w5file_tables_free(&t); return VU_OK;
    }
    Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); o.read_only = 1; WJBuf a = {0}; WJDoc j; wj_init(&j);
    if ((rc = vdb_open(file, &o, &d, err, errlen))) return rc;
    if (!(rc = vdb_db_list(d, &a, err, errlen))) {
        const int64_t x = wj_parse(&j, a.p, a.n); uint64_t at = (uint64_t)x + 1;
        for (uint64_t k = 0, n = x < 0 ? 0 : j.node[x].n; k < n && !rc; k++, at = wj_next(&j, at)) {
            char *db = vj_dup(&j, ov_get(&j, (int64_t)at, "name")); WJBuf b = {0}; WJDoc q; wj_init(&q); if (!db) continue;
            if (!(rc = vdb_use(d, db, err, errlen)) && !(rc = vdb_tables(d, &b, err, errlen))) {
                const int64_t y = wj_parse(&q, b.p, b.n); uint64_t z = (uint64_t)y + 1;
                for (uint64_t i = 0, m = y < 0 ? 0 : q.node[y].n; i < m; i++, z = wj_next(&q, z)) { const int64_t r = ov_get(&q, (int64_t)z, "rows"); nt_add(l, v9_strdup(db), vj_dup(&q, ov_get(&q, (int64_t)z, "name")), r >= 0 && q.node[r].t == WJ_INT ? (uint64_t)q.node[r].v.i : 0, 0);
                    const int64_t np = ov_get(&q, (int64_t)z, "partitions"); if (np < 0 || q.node[np].t != WJ_INT || q.node[np].v.i <= 0) continue;
                    WJBuf c = {0}; WJDoc w; wj_init(&w); l->t[l->n - 1].split = 1;
                    if (!(rc = vdb_parts(d, l->t[l->n - 1].name, &c, err, errlen))) { const int64_t u = wj_parse(&w, c.p, c.n); uint64_t h = (uint64_t)u + 1; for (uint64_t g = 0, e = u < 0 ? 0 : w.node[u].n; g < e; g++, h = wj_next(&w, h)) { const int64_t pr = ov_get(&w, (int64_t)h, "rows"); nt_add(l, v9_strdup(db), vj_dup(&w, ov_get(&w, (int64_t)h, "name")), pr >= 0 && w.node[pr].t == WJ_INT ? (uint64_t)w.node[pr].v.i : 0, 1); } }
                    wj_free(&w); free(c.p); if (rc) break; }
            }
            wj_free(&q); free(b.p); free(db);
        }
    }
    wj_free(&j); free(a.p); char e[200]; vdb_close(d, e, sizeof e); if (rc) nt_free(l);
    return rc;
}
static char *nt_at(const char *file, const NsTab *t) { return t->name ? vdb_address(file, t->db ? t->db : "main", t->name) : v9_strdup(file); }
/* the table `name` ("db.name" too) of a file; NULL or "": its only one. *s NULL without an error: it has no rows */
static int ns_table(const char *file, const char *name, W5Many **s, char *err, size_t errlen) {
    NsTabs l; int rc = nt_list(file, &l, err, errlen); *s = NULL; if (rc) return rc;
    const NsTab *t = NULL; uint32_t hits = 0;
    for (int turn = 0; turn < 2 && !hits; turn++) for (uint32_t k = 0; k < l.n; k++) {      /* the database main first */
        const NsTab *x = &l.t[k]; const size_t nd = x->db ? strlen(x->db) : 0; int yes;
        if (!name || !*name) yes = !x->part && (l.own == 1 || turn);
        else if (!x->name) yes = 0;                                   /* a table without a name is called by none */
        else yes = turn ? !strcmp(x->name, name) || (nd && !strncmp(name, x->db, nd) && name[nd] == '.' && !strcmp(name + nd + 1, x->name)) : (!x->db || !strcmp(x->db, "main")) && !strcmp(x->name, name);
        if (yes) { t = x; hits++; }
    }
    if (!hits) rc = name && *name ? vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table '%s' in it", file, name) : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table in it", file);
    else if (hits > 1) rc = vu_fail(err, errlen, VU_E_ARG, name && *name ? "%s: several of its databases have a table '%s'" : "%s has several tables: say which one", file, name);
    else if (t->rows || !t->db) { char *a = nt_at(file, t); if (!(*s = w5set_open(a, 2, err, errlen))) rc = vu_classify(0, err); free(a); }
    nt_free(&l); return rc;
}
static int nested_right(const uint8_t *p, uint64_t n, char *err, size_t errlen) {
    const char *why = NULL; const uint8_t use = hdr_use(p, n, &why); char *name = NULL, e[300] = ""; int rc;
    if (!use) return vu_fail(err, errlen, VU_E_DATA, "%s", why ? why : "this is no Vcol file");
    if (use != 6 && p[VCOL_OFF_FLAGS] & VCOL_F_ENC) return VU_OK;      /* it stays closed until somebody gives the key */
    const VSnap *was = vt_snap; const int code = vt_code; vt_snap = NULL;
    if ((rc = ns_lent(p, n, "the value", &name, err, errlen))) { vt_snap = was; return rc; }
    if (use == 6) { Pkg *k = NULL; if (!(rc = pk_open(name, &k, err, errlen))) { for (uint32_t z = 0; z < k->n && !rc; z++) rc = pk_digest(k, &k->e[z], -1, err, errlen); pk_let(k); } }
    else if (use == 5) { Vac *a = NULL; if (!(rc = vac_open(name, NULL, &a, err, errlen))) vac_close(a, e, sizeof e); }
    else {
        NsTabs l; if (!(rc = nt_list(name, &l, err, errlen))) {
            for (uint32_t k = 0; k < l.n && !rc; k++) if (l.t[k].rows && !l.t[k].split) { char *a = nt_at(name, &l.t[k]); W5Many *s = w5set_open(a, 2, err, errlen); if (!s) rc = vu_classify(0, err); w5set_close(s); free(a); }
            nt_free(&l);
        }
    }
    vfi_unmount(name); free(name); vfi_clean(err); vt_snap = was; vt_code = rc ? vt_code : code;
    return rc;
}

/* ================================================================ 3. one step from a file to one in it */

typedef struct { char *name, *up[VCOL_IN_LEVELS + 1]; uint32_t n; } NsOpen;
static pthread_mutex_t ns_mu = PTHREAD_MUTEX_INITIALIZER; static NsOpen *ns_open; static uint32_t ns_nopen;

/* "table.column[7]" -> the table (NULL: none is named), the column and the row. Both names may have dots in them: the first way that fits counts */
typedef struct { char *file, *table; W5Many *s; uint32_t col; uint64_t row; } NsCell;
static void nc_free(NsCell *c) { w5set_close(c->s); free(c->table); free(c->file); memset(c, 0, sizeof *c); }
static int nc_row(W5Many *s, const char *k, size_t n, uint64_t *row, char *err, size_t errlen) {
    const char *eq = (const char *)memchr(k, '=', n); int64_t v = 0;
    if (!eq) {
        if (!as_int((const uint8_t *)k, n, &v) || v < 0) return vu_fail(err, errlen, VU_E_ARG, "[%.*s]: the number of a row, the first is 0, or [column=value]", (int)n, k);
        if ((uint64_t)v >= w5set_rows(s)) return vu_fail(err, errlen, VU_E_NOTFOUND, "row %lld is not there: the table has %llu, from 0 on", (long long)v, VU_U(w5set_rows(s)));
        *row = (uint64_t)v; return VU_OK;
    }
    const size_t nk = (size_t)(eq - k); const char *val = eq + 1; size_t nv = n - nk - 1; const int64_t c = w5set_find_name(s, (const uint8_t *)k, (uint32_t)nk);
    if (c < 0) return vu_fail(err, errlen, VU_E_SCHEMA, "there is no column '%.*s'", (int)nk, k);
    if (nv > 1 && (*val == '"' || *val == '\'') && val[nv - 1] == *val) { val++; nv -= 2; }
    const uint32_t t = w5set_dtype(s, (uint32_t)c); const char *tn = w5r_type_name(t); const int whole = tn && ((tn[0] == 'i' || tn[0] == 'u') && tn[1] >= '1' && tn[1] <= '8' && !tn[2]);
    if (whole && !as_int((const uint8_t *)val, nv, &v)) return vu_fail(err, errlen, VU_E_ARG, "'%.*s': the column '%.*s' has whole numbers", (int)nv, val, (int)nk, k);
    int64_t r = -1;
    for (uint64_t at = 0, all = w5set_rows(s); at < all && r < 0; ) {      /* any column, the first row that has it */
        const uint64_t m = all - at < 65536 ? all - at : 65536; W5Val x; if (w5set_values(s, (uint32_t)c, at, m, &x, err, errlen)) return vu_classify(0, err);
        const int text = x.kind == W5V_BYTES && x.bytes && !x.json, name = x.kind == W5V_LABELS && x.data;
        if (!(whole && x.kind == W5V_NUMBERS && x.data) && !text && !name) { w5v_free(&x); return vu_fail(err, errlen, VU_E_ARG, "a row is named by a column of whole numbers or texts, and '%.*s' is none", (int)nk, k); }
        for (uint64_t q = 0; q < m && r < 0; q++) {
            if (x.valid && !x.valid[q]) continue;
            if (whole) { uint64_t u = 0; memcpy(&u, x.data + q * (uint64_t)x.w, (size_t)x.w); const int sh = 64 - 8 * x.w; const int64_t i = x.k == 'i' ? (int64_t)(u << sh) >> sh : (int64_t)u; if (i == v && (x.k == 'i' || i >= 0)) r = (int64_t)(at + q); continue; }
            uint64_t from, z; const uint8_t *t;
            if (name) { uint64_t u = 0; memcpy(&u, x.data + q * (uint64_t)x.w, (size_t)x.w); if (u >= x.nlevels) continue; from = u ? x.lends[u - 1] : 0; z = x.lends[u]; t = x.lbytes; } else { from = q ? x.ends[q - 1] : 0; z = x.ends[q]; t = x.bytes; }
            if (z - from == nv && !memcmp(t + from, val, nv)) r = (int64_t)(at + q);
        }
        w5v_free(&x); at += m;
    }
    if (r < 0) return vu_fail(err, errlen, VU_E_NOTFOUND, "there is no row with %.*s", (int)n, k);
    *row = (uint64_t)r; return VU_OK;
}
static int nc_find(const char *file, const char *step, NsCell *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c); const size_t n = strlen(step); const char *br = n && step[n - 1] == ']' ? strrchr(step, '[') : NULL; int rc = VU_E_NOTFOUND;
    if (!br || br == step) return vu_fail(err, errlen, VU_E_ARG, "'%s': table.column[row] is meant", step);
    const char *q = strchr(step, '['), *tail = br; if (memchr(q, '=', (size_t)(step + n - q))) tail = q;      /* a value of a key may have brackets in it */
    char *head = vu_dup(step, (size_t)(tail - step)), first[600] = "";
    for (char *dot = head + strlen(head); ; ) {                       /* the last dot first, then those before it, then without a table */
        while (dot > head && *--dot != '.') {}
        const int bare = dot == head; char *table = bare ? NULL : vu_dup(head, (size_t)(dot - head)); const char *col = bare ? head : dot + 1; W5Many *s = NULL;
        rc = ns_table(file, table, &s, err, errlen); int64_t at = -1;
        if (!rc && !s) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: the table has no rows", step);
        else if (!rc && (at = w5set_find_name(s, (const uint8_t *)col, (uint32_t)strlen(col))) < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "%s: there is no column '%s'", file, col);
        if (!rc) { c->s = s; c->table = table; c->col = (uint32_t)at; c->file = v9_strdup(file); break; }
        w5set_close(s); free(table); if (!*first) snprintf(first, sizeof first, "%s", err);
        if (bare) break;
    }
    if (rc) snprintf(err, errlen, "%s", first);
    else if ((rc = nc_row(c->s, tail + 1, (size_t)(step + n - 1 - tail - 1), &c->row, err, errlen))) nc_free(c);
    free(head); return rc;
}
static int nc_blob(NsCell *c, W5Blob **b, uint64_t *size, char *err, size_t errlen) {
    const uint32_t t = w5set_dtype(c->s, c->col);
    if (t != W5T_VCOL && t != W5T_BYTES && !(t >= 0xE1 && t <= 0xE5)) return vu_fail(err, errlen, VU_E_SCHEMA, "this column holds no files: its type is %s", w5r_type_name(t));
    const int r = w5blob_open(c->s, c->col, c->row, b, size, err, errlen); return r < 0 ? vu_classify(0, err) : r ? vu_fail(err, errlen, VU_E_NOTFOUND, "the value is null") : VU_OK;
}
/* a file of an archive or a file system as a window; VU_E_NOTFOUND */
static int ns_member(const char *file, uint8_t use, const char *path, NsWin **out, char *err, size_t errlen) {
    NsWin *w = (NsWin *)edit_xcalloc(sizeof *w); int rc; char e[200]; *out = NULL;
    if (use == 5) {
        VacEntry x; if (!(rc = vac_open(file, NULL, &w->a, err, errlen)) && !(rc = vac_stat(w->a, path, &x, err, errlen))) { if (x.kind == VAC_FOLDER) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is a folder", path); else w->size = x.size; }
        if (!rc && !w->size) { uint8_t one[1]; uint64_t got = 0, at = 0, step = 1; while (!(rc = vac_read(w->a, path, at, one, 1, &got, err, errlen)) && got) { at += step; step *= 2; } w->size = at; }      /* a link says no size */
    } else {
        VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; VfsEntry x; w->path = path[0] == '/' ? v9_strdup(path) : lock_path("/", path);
        if (!(rc = vfs_open(file, &o, &w->v, err, errlen)) && !(rc = vfs_stat(w->v, w->path, &x, err, errlen))) { if (x.kind != VFS_FILE) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", path); else w->size = x.size; }
    }
    if (!w->path) w->path = v9_strdup(path);
    if (rc) { if (w->a) vac_close(w->a, e, sizeof e); if (w->v) vfs_close(w->v, e, sizeof e); free(w->path); free(w); return rc; }
    *out = w; return VU_OK;
}
/* a file system: its header says so (use 4). Those made before 2026-12-30 say that they are databases and have to be opened */
static int ns_is_fs(const char *file, uint8_t use) { if (use != 2) return use == 4; char e[300]; Vfs *v = NULL; VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; const int code = vt_code, yes = vdb_is(file) && !vfs_open(file, &o, &v, e, sizeof e); if (v) vfs_close(v, e, sizeof e); vt_code = code; return yes; }
/* from somebody else: a copy on the disk goes through all checks for such files */
static int ns_stranger(const char *file, char *err, size_t errlen) {
    char *dir = NULL, *near_ = NULL, *tmp = NULL, *at = NULL; uint8_t *b = NULL; int rc = vos_dir(VOS_TMP, 1, &dir, err, errlen); if (rc) return rc;
    uint8_t use; int out = -1, in = -1; if ((rc = ns_use(file, &use, NULL, err, errlen))) { free(dir); return rc; }
    if (use == 6) { WJBuf q = {0}, o = {0}; vu_s(&q, "{\"do\":\"check\",\"untrusted\":true,\"path\":"); vu_q(&q, file); vu_s(&q, "}"); rc = vcol_package((const char *)q.p, q.n, &o, err, errlen); wjb_put(&o, "", 1); if (!rc && !strstr((const char *)o.p, "\"wrong\":0}")) rc = vu_fail(err, errlen, VU_E_CORRUPT, "%s: a file in it is damaged or refused", file); free(q.p); free(o.p); free(dir); return rc; }
    near_ = vu_path(dir, "stranger.vcol"); tmp = tmp_name(near_, "in"); out = tmp ? v9_open(tmp, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600) : -1; if (out < 0) rc = VU_SYS(near_);
    else if ((in = v9_open(file, O_RDONLY | O_CLOEXEC | O_BINARY)) < 0) rc = VU_SYS(file);
    b = (uint8_t *)edit_xmalloc(1 << 20); int64_t r = 0; for (uint64_t x = 0; !rc && (r = v9_pread(in, b, 1 << 20, x)) > 0; x += (uint64_t)r) if (vgd_out(out, b, (size_t)r, x)) rc = VU_SYS(tmp);
    if (!rc && r < 0) rc = VU_SYS(file);
    if (in >= 0) v9_close_fd(in);
    if (out >= 0 && v9_close_fd(out) && !rc) rc = VU_SYS(tmp);
    if (!rc) {
        W5SafeOpt o; memset(&o, 0, sizeof o); W5SafeTable *t = NULL; uint32_t n = 0; char why[600] = ""; rc = w5_safe_tables(tmp, &o, &t, &n, why, sizeof why);
        for (uint32_t k = 0; k < n && !rc; k++) if (t[k].rows || !*t[k].name) { at = *t[k].name ? vdb_address(tmp, t[k].database, t[k].name) : v9_strdup(tmp); W5Many *s = w5set_open_safe(at, &o, NULL, why, sizeof why); if (!s) rc = VU_E_CORRUPT; w5set_close(s); free(at); }
        w5_safe_tables_free(t, n); if (rc) rc = vu_fail(err, errlen, rc < 0 && rc > -100 ? rc : VU_E_CORRUPT, "%s: %s", file, *why ? why : "refused");
    }
    if (out >= 0) { v9_unlink(tmp); tmp_beside(tmp); }
    free(tmp); free(near_); free(dir); free(b); return rc;
}
/* one step. 0: *next is a window, *own what vfi_unmount takes for it. 1: the step names a table, *next is its address (at the end only) */
static int ns_step(const char *file, const char *step, char **next, char **own, char *err, size_t errlen) {
    uint8_t use; int locked = 0, rc = ns_use(file, &use, &locked, err, errlen); NsWin *w = NULL; *next = *own = NULL; if (rc) return rc;
    if (locked) return vu_fail(err, errlen, VU_E_PERM, "%s is encrypted: take it out (vcol get) and open it with its key", file);
    if (!*step) return vu_fail(err, errlen, VU_E_ARG, "%s: something is missing behind ::", file);
    if (use == 6) {
        char *one = NULL; if ((rc = pk_mount(file, own, &one, err, errlen))) return rc;
        char *q = lock_path(*own, "/"), *p = lock_path(q, step); V9Stat st; free(q);
        if (!v9_stat(p, &st)) { free(one); *next = p; return 0; }
        free(p); if (!one) { rc = vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no file %s in it", file, step); vfi_unmount(*own); free(*own); *own = NULL; return rc; }
        char *deep = NULL; rc = ns_step(one, step, next, &deep, err, errlen); free(one);      /* it has one file: the step is one in there */
        if (deep) { vfi_unmount(*own); free(*own); *own = deep; }       /* that window holds the package open by itself */
        else if (rc < 0) { vfi_unmount(*own); free(*own); *own = NULL; }
        return rc;
    }
    if (use == 5 || (ns_is_fs(file, use))) { if ((rc = ns_member(file, use, step, &w, err, errlen))) return rc; }
    else {
        const size_t n = strlen(step);
        if (step[n - 1] != ']') {
            NsTabs l; if ((rc = nt_list(file, &l, err, errlen))) return rc;
            for (int turn = 0; turn < 2 && !*next; turn++) for (uint32_t k = 0; k < l.n && !*next; k++) {
                const NsTab *t = &l.t[k]; if (!t->name) continue;
                const size_t nd = t->db ? strlen(t->db) : 0;
                if (turn ? !strcmp(t->name, step) || (nd && !strncmp(step, t->db, nd) && step[nd] == '.' && !strcmp(step + nd + 1, t->name)) : (!t->db || !strcmp(t->db, "main")) && !strcmp(t->name, step)) *next = nt_at(file, t);
            }
            nt_free(&l); return *next ? 1 : vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no table '%s' in it; a file in a cell is named table.column[row]", file, step);
        }
        NsCell c; W5Blob *b = NULL; uint64_t size = 0; if ((rc = nc_find(file, step, &c, err, errlen))) return rc;
        if ((rc = nc_blob(&c, &b, &size, err, errlen))) { nc_free(&c); return rc; }
        w = (NsWin *)edit_xcalloc(sizeof *w); w->size = size;
        if (size >= 1u << 20) { w->b = b; w->s = c.s; c.s = NULL; }
        else {                                                        /* it lies packed with others: unpacked once */
            w->mem = (uint8_t *)edit_xmalloc((size_t)size + 1); w->lent = w->mem; uint64_t at = 0; int64_t r = 0; while (at < size && (r = w5blob_read(b, w->mem + at, size - at, err, errlen)) > 0) at += (uint64_t)r;
            w5blob_close(b); if (at < size) { free(w->mem); free(w); nc_free(&c); return r < 0 ? vu_classify(0, err) : vu_fail(err, errlen, VU_E_CORRUPT, "%s: the value is too short", step); }
        }
        nc_free(&c);
    }
    char *shown = NULL; { WJBuf s = {0}; char *clean = v9_strdup(file); vfi_clean(clean); for (char *q = clean; *q; q++) if (*q == VT_SEP) *q = ':'; vu_s(&s, clean); vu_s(&s, "::"); vu_s(&s, step); wjb_put(&s, "", 1); free(clean); shown = (char *)s.p; }
    if (!(rc = nw_mount(w, shown, own, err, errlen))) *next = v9_strdup(*own);
    free(shown); return rc;
}

const char *vcol_in_place(const char *name) {
    V9Stat st; const char *p = name ? strstr(name, "::") : NULL; if (!p || !v9_stat(name, &st)) return NULL;
    const char *best = NULL; for (; p; p = strstr(p + 1, "::")) { if (p == name) continue; char *q = vu_dup(name, (size_t)(p - name)); if (!v9_stat(q, &st) && !V9_ISDIR(st.st_mode)) best = p; free(q); }
    return best;                                                      /* the longest name that is a file */
}
static const char *ns_next(const char *place) {                       /* where the step ends: "::" outside of [ ] */
    int in = 0; for (const char *p = place; *p; p++) { if (*p == '[') in = 1; else if (*p == ']') in = 0; else if (!in && p[0] == ':' && p[1] == ':') return p; }
    return NULL;
}
static void ns_drop(NsOpen *o) { while (o->n) { char *u = o->up[--o->n]; vfi_unmount(u); free(u); } free(o->name); memset(o, 0, sizeof *o); }
int vcol_open_in(const char *host, const char *place, int flags, char **name, char *err, size_t errlen) {
    VU_ERR; if (!host || !name) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    *name = NULL; NsOpen o; memset(&o, 0, sizeof o); int rc = VU_OK, end = 0; uint32_t had = 0; const VSnap *was = vt_snap; vt_snap = NULL;
    for (const char *p = host; (p = strchr(p, VFI_MARK)); p++) had++;      /* a name of this function may be the host of another one */
    char *at = v9_strdup(host); const char *p = place ? place : "";
    if (flags & VCOL_IN_UNTRUSTED) rc = ns_stranger(host, err, errlen);
    while (!rc && *p) {
        const char *e = ns_next(p); char *step = e ? vu_dup(p, (size_t)(e - p)) : v9_strdup(p), *next = NULL, *own = NULL;
        if (end) rc = vu_fail(err, errlen, VU_E_ARG, "nothing can stand behind the name of a table");
        else if (had + o.n >= VCOL_IN_LEVELS) rc = vu_fail(err, errlen, VU_E_LIMIT, "files can lie in each other %d deep", VCOL_IN_LEVELS);
        else if ((rc = ns_step(at, step, &next, &own, err, errlen)) >= 0) {
            if (own) o.up[o.n++] = own;
            if (rc) { end = 1; rc = VU_OK; } else { uint8_t use; if (!(rc = ns_use(next, &use, NULL, err, errlen)) && flags & VCOL_IN_UNTRUSTED) rc = ns_stranger(next, err, errlen); }
            free(at); at = next;
        }
        free(step); p = e ? e + 2 : p + strlen(p); if (!rc && e && !*p) rc = vu_fail(err, errlen, VU_E_ARG, "something is missing behind ::");
    }
    vt_snap = was;
    if (rc) { ns_drop(&o); free(at); vfi_clean(err); return rc; }
    o.name = v9_strdup(at); *name = at;
    pthread_mutex_lock(&ns_mu); ns_open = (NsOpen *)conv_xrealloc(ns_open, (ns_nopen + 1ull) * sizeof *ns_open); ns_open[ns_nopen++] = o; pthread_mutex_unlock(&ns_mu);
    return VU_OK;
}
void vcol_close_in(const char *name) {
    NsOpen o; memset(&o, 0, sizeof o); if (!name) return;
    pthread_mutex_lock(&ns_mu);
    for (uint32_t k = 0; k < ns_nopen; k++) if (!strcmp(ns_open[k].name, name)) { o = ns_open[k]; ns_open[k] = ns_open[--ns_nopen]; break; }
    if (!ns_nopen) { free(ns_open); ns_open = NULL; }
    pthread_mutex_unlock(&ns_mu);
    if (o.name) ns_drop(&o);
}

/* ================================================================ 4. what it is, and whether it is right */

static int ns_info_of(const char *file, WJBuf *out, char *err, size_t errlen) {
    uint8_t use; int locked = 0, rc = ns_use(file, &use, &locked, err, errlen); V9Stat st; if (rc) return rc;
    if (v9_stat(file, &st)) return VU_SYS(file);
    const int fs = !locked && ns_is_fs(file, use); static const char *const word[] = {"dataset", "database", "version", "filesystem", "archive", "package"};
    vu_f(out, "{\"use\":\"%s\",\"bytes\":%llu", word[(fs ? 4 : use) - 1], VU_U(st.st_size)); if (locked) { vu_s(out, ",\"encrypted\":true}"); return VU_OK; }
    if (use == 5) { Vac *a = NULL; VacInfo i; if (!(rc = vac_open(file, NULL, &a, err, errlen))) { if (!(rc = vac_info(a, &i, err, errlen))) vu_f(out, ",\"files\":%llu,\"rows\":0", VU_U(i.files)); char e[200]; vac_close(a, e, sizeof e); } }
    else if (use == 6) { Pkg *p = NULL; if (!(rc = pk_open(file, &p, err, errlen))) { vu_s(out, ",\"files\":["); for (uint32_t k = 0; k < p->n; k++) { if (k) vu_s(out, ","); vu_q(out, p->e[k].name); } vu_s(out, "]"); pk_let(p); } }
    else {
        NsTabs l; uint64_t rows = 0; if (!(rc = nt_list(file, &l, err, errlen))) {
            vu_s(out, ",\"tables\":["); for (uint32_t k = 0; k < l.n; k++) { if (l.t[k].part) continue; vu_s(out, k ? ",{" : "{"); if (l.t[k].db) { vu_s(out, "\"database\":"); vu_q(out, l.t[k].db); vu_s(out, ","); } vu_s(out, "\"name\":"); if (l.t[k].name) vu_q(out, l.t[k].name); else vu_s(out, "null"); vu_f(out, ",\"rows\":%llu}", VU_U(l.t[k].rows)); rows += l.t[k].rows; }
            vu_f(out, "],\"rows\":%llu", VU_U(rows)); nt_free(&l);
        }
    }
    vu_s(out, "}"); return rc;
}
static int ns_info(const uint8_t *p, uint64_t n, WJBuf *out, char *err, size_t errlen) {      /* VCOL_INFO(value) */
    char *name = NULL; const uint64_t at = out->n; const VSnap *was = vt_snap; vt_snap = NULL; int rc = ns_lent(p, n, "the value", &name, err, errlen);
    if (!rc) { rc = ns_info_of(name, out, err, errlen); vfi_unmount(name); free(name); }
    vt_snap = was; if (rc) { out->n = at; vfi_clean(err); }
    return rc;
}
typedef struct { WJBuf *wrong; uint64_t files, bad; int flags; const char *file; uint8_t use; uint32_t level; const char *place; char **path; uint64_t npath; } NsAll;
static int na_file(NsAll *a, const char *file, const char *place, uint32_t level);
static void na_bad(NsAll *a, const char *place, char *why) { vfi_clean(why); vu_s(a->wrong, a->bad++ ? ",{\"place\":" : "{\"place\":"); vu_q(a->wrong, place); vu_s(a->wrong, ",\"why\":"); vu_q(a->wrong, why); vu_s(a->wrong, "}"); }
static int na_in(NsAll *a, const char *file, const char *place, const char *step, uint32_t level) {      /* the file at this step, and all in it */
    WJBuf p = {0}; if (*place) { vu_s(&p, place); vu_s(&p, "::"); } vu_s(&p, step); wjb_put(&p, "", 1); char *next = NULL, *own = NULL, err[600] = ""; int rc = VU_OK;
    if (level >= VCOL_IN_LEVELS) { snprintf(err, sizeof err, "it lies more than %d deep", VCOL_IN_LEVELS); na_bad(a, (const char *)p.p, err); }
    else { const int r = ns_step(file, step, &next, &own, err, sizeof err); if (r < 0) na_bad(a, (const char *)p.p, err); else rc = na_file(a, next, (const char *)p.p, level + 1); }
    if (own) vfi_unmount(own);
    free(own); free(next); free(p.p); return rc;
}
static int na_name(void *who, const char *path) { NsAll *a = (NsAll *)who; const size_t n = strlen(path); if (n > 5 && !strcmp(path + n - 5, ".vcol")) { a->path = (char **)conv_xrealloc(a->path, (size_t)(a->npath + 1) * sizeof *a->path); a->path[a->npath++] = v9_strdup(path); } return 0; }
static int na_vac(void *who, const VacEntry *e) { return e->kind == VAC_FILE || e->kind == VAC_HARDLINK ? na_name(who, e->path) : 0; }
typedef struct { NsAll *a; const char *dir; char **sub; uint64_t n; } NsDir;
static int na_dir(void *who, const VfsEntry *e) {
    NsDir *d = (NsDir *)who; char *q = (char *)edit_xmalloc(strlen(d->dir) + e->name_len + 2); const size_t n = (size_t)sprintf(q, "%s%s", d->dir, d->dir[1] ? "/" : ""); memcpy(q + n, e->name, e->name_len); q[n + e->name_len] = 0;
    if (e->kind == VFS_FOLDER) { d->sub = (char **)conv_xrealloc(d->sub, (size_t)(d->n + 1) * sizeof *d->sub); d->sub[d->n++] = q; } else { if (e->kind == VFS_FILE) na_name(d->a, q); free(q); }
    return 0;
}
static int na_file(NsAll *a, const char *file, const char *place, uint32_t level) {
    char err[600] = "", e[200]; uint8_t use; int locked = 0, rc = wk_stopped() ? WK_GONE : VU_OK; if (rc) return rc;
    a->files++; char **path = a->path; const uint64_t npath = a->npath; a->path = NULL; a->npath = 0;
    int r = a->flags & VCOL_IN_UNTRUSTED && level ? ns_stranger(file, err, sizeof err) : VU_OK; if (!r) r = ns_use(file, &use, &locked, err, sizeof err);
    if (!r && !locked) {
        if (use == 6) { Pkg *p = NULL; char *folder = NULL;
            if (!(r = pk_open(file, &p, err, sizeof err)) && !(r = pk_mount(file, &folder, NULL, err, sizeof err))) for (uint32_t k = 0; k < p->n && !r; k++) {
                int member = 0;                                       /* a file of a set is no value by itself: it is looked at here, too */
                if (p->e[k].kind == PK_DATA) { uint8_t h[HDR_READ]; uint64_t got = 0; char *q = vu_path(folder, p->e[k].name); memset(h, 0, sizeof h); if (!(r = ns_head(q, h, &got, err, sizeof err))) member = got == HDR_READ && vcol_hdr_prefix_ok(h) && vcol_hdr_placed(h) && !(h[VCOL_OFF_STATE] & VCOL_S_VERSION); free(q); if (r) break; if (!member) na_name(a, p->e[k].name); }
                r = p->e[k].kind == PK_CONF || member ? pk_check_one(p, &p->e[k], folder, 0, err, sizeof err) : pk_digest(p, &p->e[k], -1, err, sizeof err);      /* what lies in a Config.vcol is no step of a place: it is looked at here */
            }
            if (folder) vfi_unmount(folder);
            free(folder); if (p) pk_let(p); }
        else if (use == 5) { Vac *v = NULL; if (!(r = vac_open(file, NULL, &v, err, sizeof err))) { if (!(r = vac_test(v, NULL, NULL, NULL, err, sizeof err))) r = vac_list(v, "", 0, na_vac, a, err, sizeof err); vac_close(v, e, sizeof e); } }
        else {
            const int fs = ns_is_fs(file, use); NsTabs l; if (!(r = nt_list(file, &l, err, sizeof err))) {
                for (uint32_t k = 0; k < l.n && !r && !rc; k++) {
                    if ((!l.t[k].rows && l.t[k].db) || l.t[k].split) continue;
                    char *at = nt_at(file, &l.t[k]); W5Many *s = w5set_open(at, 2, err, sizeof err); free(at); if (!s || w5set_verify(s, err, sizeof err)) r = -1;
                    for (uint32_t c = 0; !r && !rc && !fs && c < w5set_ncols(s); c++) if (w5set_dtype(s, c) == W5T_VCOL) {
                        uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl);
                        for (uint64_t y = 0; y < w5set_rows(s) && !rc && !r; y++) {
                            W5Blob *b = NULL; const int no = w5blob_open(s, c, y, &b, NULL, err, sizeof err); if (b) w5blob_close(b);
                            if (no) { if (no < 0) r = -1; continue; }
                            WJBuf w = {0}; if (l.t[k].name) { if (l.t[k].db && strcmp(l.t[k].db, "main")) { vu_s(&w, l.t[k].db); vu_s(&w, "."); } vu_s(&w, l.t[k].name); vu_s(&w, "."); }
                            wjb_put(&w, nm, nl); vu_f(&w, "[%llu]", VU_U(y)); wjb_put(&w, "", 1); rc = na_in(a, file, place, (const char *)w.p, level); free(w.p);
                        }
                    }
                    w5set_close(s);
                }
                nt_free(&l);
            }
            if (!r && !rc && fs) {
                VfsOpt o; memset(&o, 0, sizeof o); o.read_only = 1; Vfs *v = NULL; char **todo = (char **)edit_xmalloc(sizeof *todo); uint64_t n = 1; todo[0] = v9_strdup("/");
                r = vfs_open(file, &o, &v, err, sizeof err);
                while (n) { char *dir = todo[--n]; NsDir d = {a, dir, NULL, 0}; if (!r) r = vfs_list(v, dir, NULL, na_dir, &d, err, sizeof err); todo = (char **)conv_xrealloc(todo, (size_t)(n + d.n + 1) * sizeof *todo); for (uint64_t k = 0; k < d.n; k++) todo[n++] = d.sub[k]; free(d.sub); free(dir); }
                free(todo); if (v) vfs_close(v, e, sizeof e);
            }
        }
    }
    if (r) na_bad(a, place, err);
    char **mine = a->path; const uint64_t m = a->npath; a->path = path; a->npath = npath;
    for (uint64_t k = 0; k < m; k++) { if (!r && !rc) rc = na_in(a, file, place, mine[k], level); free(mine[k]); }
    free(mine); return rc;
}
int vcol_nested(const char *ask, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!ask || !out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const uint64_t had = out->n; LpOpt o; int rc = lp_open(&o, ask, n, " do path place name untrusted ", err, errlen);
    if (!rc) {
        const char *what = lp_text(&o, "do"), *path = lp_text(&o, "path"), *place = lp_text(&o, "place"), *nm = lp_text(&o, "name"); const int flags = lp_flag(&o, "untrusted") ? VCOL_IN_UNTRUSTED : 0; char *at = NULL;
        if ((rc = o.rc)) {}
        else if (!what) rc = vu_fail(err, errlen, VU_E_ARG, "'do' is missing: info, verify, open or close");
        else if (!strcmp(what, "close")) { if (!nm) rc = vu_fail(err, errlen, VU_E_ARG, "'name' is missing"); else { vcol_close_in(nm); vu_s(out, "{}"); } }
        else if (strcmp(what, "info") && strcmp(what, "verify") && strcmp(what, "open")) rc = vu_fail(err, errlen, VU_E_ARG, "do \"%s\": info, verify, open or close", what);
        else if (!path) rc = vu_fail(err, errlen, VU_E_ARG, "'path' is missing");
        else if (!(rc = vcol_open_in(path, place, flags, &at, err, errlen))) {
            if (*what == 'o') { vu_s(out, "{\"name\":"); vu_q(out, at); vu_s(out, "}"); }
            else if (strchr(at, VT_SEP)) rc = vu_fail(err, errlen, VU_E_ARG, "'%s' names a table: a file is meant", place);
            else if (*what == 'i') rc = ns_info_of(at, out, err, errlen);
            else { WJBuf w = {0}; NsAll a; memset(&a, 0, sizeof a); a.wrong = &w; a.flags = flags; rc = na_file(&a, at, place ? place : "", 0); if (rc) vu_fail(err, errlen, rc, "stopped"); else { vu_f(out, "{\"files\":%llu,\"wrong\":[", VU_U(a.files)); wjb_put(out, w.p, w.n); vu_s(out, "]}"); vt_code = 0; } free(w.p); }
            if (rc || *what != 'o') vcol_close_in(at);
            free(at);
        }
    }
    lp_close(&o); if (rc) { out->n = had; vfi_clean(err); }
    return rc;
}

/* ================================================================ 5. out, changed, and back */

typedef struct { uint8_t *p; uint64_t n; } NsBytes;
static int ns_slurp(const char *file, NsBytes *b, char *err, size_t errlen) {      /* all of a file */
    V9Stat st; memset(b, 0, sizeof *b); if (v9_stat(file, &st)) return VU_SYS(file);
    const int fd = v9_open(file, O_RDONLY | O_CLOEXEC | O_BINARY); if (fd < 0) return VU_SYS(file);
    b->n = (uint64_t)st.st_size; if (!(b->p = (uint8_t *)malloc((size_t)b->n + 1))) { v9_close_fd(fd); return vu_fail(err, errlen, VU_E_LIMIT, "%s: not enough memory for it: a value is written as a whole", file); }
    uint64_t at = 0; int64_t r = 0; while (at < b->n && (r = v9_pread(fd, b->p + at, (size_t)(b->n - at > 1u << 30 ? 1u << 30 : b->n - at), at)) > 0) at += (uint64_t)r;
    const int rc = at < b->n ? VU_SYS(file) : VU_OK; v9_close_fd(fd); if (rc) { free(b->p); memset(b, 0, sizeof *b); } return rc;
}
/* the cell as it is now, against the digest it had when it was taken out */
static int nb_same(W5Many *s, uint32_t col, uint64_t row, const uint8_t was[32], char *err, size_t errlen) {
    W5Blob *b = NULL; uint64_t size = 0; uint8_t now[32], *t; int64_t r = -1; if (row >= w5set_rows(s)) return vu_fail(err, errlen, VU_E_CONFLICT, "somebody took the row away meanwhile: nothing was done");
    const int no = w5blob_open(s, col, row, &b, &size, err, errlen); if (no < 0) return vu_classify(0, err);
    if (!no) { Sha h; sha_init_big(&h); t = (uint8_t *)edit_xmalloc(1 << 20); while ((r = w5blob_read(b, t, 1 << 20, err, errlen)) > 0) sha_update(&h, t, (size_t)r); sha_final(&h, now); free(t); w5blob_close(b); if (r < 0) return vu_classify(0, err); }
    return no || memcmp(now, was, 32) ? vu_fail(err, errlen, VU_E_CONFLICT, "somebody changed the value meanwhile: nothing was done") : VU_OK;
}
static int ns_put_cell(const NsCell *c, const NsBytes *v, const uint8_t was[32], char *err, size_t errlen) {
    uint32_t nl; const uint8_t *nm = w5set_col_name(c->s, c->col, &nl); W5In in; memset(&in, 0, sizeof in); int rc = VU_OK; const uint64_t row = c->row;
    in.kind = W5I_FILES; in.arr.code = W5T_VCOL; in.name = nm; in.name_len = nl; in.rows = 1; in.bytes = v->p; in.ends = &v->n;
    if (vdb_is(c->file)) {
        NsTabs l; const char *db = "main", *t = c->table; Vdb *d = NULL; char e[200]; if ((rc = nt_list(c->file, &l, err, errlen))) return rc;
        for (uint32_t k = 0; k < l.n; k++) { const size_t nd = strlen(l.t[k].db); if (!t ? l.own == 1 && !l.t[k].part : !strcmp(l.t[k].name, t) ? strcmp(db, "main") || k == 0 || !strcmp(l.t[k].db, "main") : !strncmp(t, l.t[k].db, nd) && t[nd] == '.' && !strcmp(t + nd + 1, l.t[k].name)) { db = l.t[k].db; if (!t || strcmp(l.t[k].name, t)) { t = l.t[k].name; break; } if (!strcmp(db, "main")) break; } }
        if (!(rc = vdb_open(c->file, NULL, &d, err, errlen)) && !(rc = vdb_use(d, db, err, errlen)) && !(rc = vdb_begin(d, 1, err, errlen))) {
            W5Many *s = vdb_table(d, t, err, errlen); const int64_t col = s ? w5set_find_name(s, nm, nl) : -1;
            if (!s) rc = *err ? vu_classify(0, err) : vu_fail(err, errlen, VU_E_CONFLICT, "the table has no rows any more"); else if (col < 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the column is gone"); else rc = nb_same(s, (uint32_t)col, row, was, err, errlen);
            w5set_close(s); W5Op op; memset(&op, 0, sizeof op); op.op = W5OP_UPDATE; op.rows = &row; op.nrows = 1; op.in = &in; op.ncols = 1;
            if (!rc && !(rc = vdb_change(d, t, &op, 1, err, errlen))) rc = vdb_commit(d, err, errlen);
        }
        if (d) { const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
        nt_free(&l); return rc;
    }
    char *at = c->table ? vdb_address(c->file, "main", c->table) : v9_strdup(c->file); W5Lock l; W5Many *s = begin(at, &l, err, errlen); if (!s) { free(at); return vu_classify(0, err); }
    const int64_t col = w5set_find_name(s, nm, nl); W5Keep keep = {0}; uint64_t pos = row; const int64_t sorted = sorted_by(s, &in, 1);
    if (col < 0) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the column is gone"); else if (sorted >= 0) rc = vu_fail(err, errlen, VU_E_ARG, "the rows are sorted by this column"); else rc = nb_same(s, (uint32_t)col, row, was, err, errlen);
    if (!rc) { SetPart part = {&pos, 1, &in, 1}; Change ch = {.what = "update", .set = &part, .nset = 1}; W5Write w; w5_write_defaults(&w); if (commit(at, &s, &ch, &w, NULL, NULL, err, errlen)) rc = vu_classify(0, err); }
    w5set_close(s); w5b_keep_free(&keep); w5box_unlock(&l); free(at); return rc;
}
static int ns_copy_out(const char *from, const char *to, uint8_t sha[32], char *err, size_t errlen) {
    int rc = VU_OK; const int in = v9_open(from, O_RDONLY | O_CLOEXEC | O_BINARY), out = in < 0 ? -1 : v9_open(to, (O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC) | O_BINARY, 0600); V9Stat st;
    if (in < 0 || out < 0) rc = VU_SYS(in < 0 ? from : to);
    if (!rc && v9_stat(from, &st)) rc = VU_SYS(from);
    if (!rc) { Sha h; sha_init_big(&h); uint8_t *b = (uint8_t *)edit_xmalloc(1 << 20); int64_t r = 0; uint64_t x = 0; for (; !rc && (r = v9_pread(in, b, 1 << 20, x)) > 0; x += (uint64_t)r) { sha_update(&h, b, (size_t)r); if (vgd_out(out, b, (size_t)r, x)) rc = VU_SYS(to); } if (!rc && r < 0) rc = VU_SYS(from); sha_final(&h, sha); free(b); }
    if (in >= 0) v9_close_fd(in);
    if (out >= 0 && v9_close_fd(out) && !rc) rc = VU_SYS(to);
    return rc;
}
/* the changed copy: closed, nothing beside it that would be lost */
static int ns_ready(const char *file, const char *dir, char *err, size_t errlen) {
    int rc = VU_OK; if (vdb_is(file)) { Vdb *d = NULL; char e[300] = ""; if ((rc = vdb_open(file, NULL, &d, err, errlen))) return rc; rc = vdb_checkpoint(d, err, errlen); const int r = vdb_close(d, e, sizeof e); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", e); }
    char *c = vu_path(dir, VCF_NAME); VcfState *s = NULL; V9Stat st;
    if (!rc && !v9_stat(c, &st) && vcf_get(c, &s, NULL, &st) == 1) for (uint32_t k = 0; k < s->n && !rc; k++) if (s->e[k].len) rc = vu_fail(err, errlen, VU_E_ARG, "%s belongs to the file now, and a cell has no place for it: take the value out, and put the file in as a package (vcol pkg). Nothing was changed", s->e[k].name);
    if (s) vcf_let(s);
    free(c); return rc;
}
static int ns_change(const char *host, const char *place, uint32_t level, int (*change)(void *, const char *, char *, size_t), void *who, char *err, size_t errlen) {
    const char *e = ns_next(place); char *step = e ? vu_dup(place, (size_t)(e - place)) : v9_strdup(place), *next = NULL, *own = NULL, *base = NULL, *dir = NULL, *file = NULL, *near_ = NULL, x_[200]; const char *rest = e ? e + 2 : NULL;
    uint8_t use, was[32]; int locked = 0, rc = ns_use(host, &use, &locked, err, errlen); NsCell c; memset(&c, 0, sizeof c); Vac *a = NULL; Vfs *v = NULL; uint64_t content = 0; VfsEntry fe; memset(&fe, 0, sizeof fe); NsBytes b = {0}; const int fs = !rc && !locked && ns_is_fs(host, use);
    if (rc) {}
    else if (level >= VCOL_IN_LEVELS) rc = vu_fail(err, errlen, VU_E_LIMIT, "files can lie in each other %d deep", VCOL_IN_LEVELS);
    else if (use == 6) rc = vu_fail(err, errlen, VU_E_PERM, "%s: a package is never changed: unpack it, change the file and pack it anew", host);
    else if (use == 5) { VacOpen o; memset(&o, 0, sizeof o); o.flags = VAC_WRITE; VacEntry x; if (!(rc = vac_open(host, &o, &a, err, errlen)) && !(rc = vac_stat(a, step, &x, err, errlen))) { if (x.kind != VAC_FILE && x.kind != VAC_HARDLINK) rc = vu_fail(err, errlen, VU_E_ARG, "%s: this is no file", step); content = x.content; } }
    else if (fs) { VfsOpt o; memset(&o, 0, sizeof o); char *q = *step == '/' ? v9_strdup(step) : lock_path("/", step); free(step); step = q; if (!(rc = vfs_open(host, &o, &v, err, errlen))) rc = vfs_stat(v, step, &fe, err, errlen); }
    else if (!(rc = nc_find(host, step, &c, err, errlen)) && w5set_dtype(c.s, c.col) != W5T_VCOL) rc = vu_fail(err, errlen, VU_E_SCHEMA, "only a column of the type vcol is changed so");
    if (!rc && (rc = ns_step(host, step, &next, &own, err, errlen)) > 0) rc = vu_fail(err, errlen, VU_E_ARG, "a table is changed with the file it is in: leave '%s' out", step);
    if (!rc) rc = vos_dir(VOS_TMP, 1, &base, err, errlen);
    if (!rc) { near_ = vu_path(base, "edit"); dir = tmp_name(near_, "in"); if (!dir || v9_mkdir(dir)) { rc = VU_SYS(near_); free(dir); dir = NULL; } }
    if (!rc) { file = vu_path(dir, "value.vcol"); rc = ns_copy_out(next, file, was, err, errlen); }
    if (own) { vfi_unmount(own); free(own); own = NULL; }
    if (!rc) rc = rest ? ns_change(file, rest, level + 1, change, who, err, errlen) : change(who, file, err, errlen);
    if (!rc && !(rc = ns_ready(file, dir, err, errlen)) && !(rc = ns_slurp(file, &b, err, errlen)) && !(rc = nested_right(b.p, b.n, err, errlen))) {
        uint8_t now[32]; Sha h; sha_init_big(&h); sha_update(&h, b.p, (size_t)b.n); sha_final(&h, now);
        if (!memcmp(now, was, 32)) {}                                 /* nothing changed */
        else if (a) { VacPut p; memset(&p, 0, sizeof p); p.path = step; p.data = b.p; p.n = b.n; p.only_if = 1; p.was = content; rc = vac_put(a, &p, 1, NULL, NULL, err, errlen); }
        else if (v) { VfsEntry x; const uint64_t id = fe.id, size = fe.size; const int64_t t = fe.mtime; if (!(rc = vfs_stat(v, step, &x, err, errlen)) && (x.id != id || x.size != size || x.mtime != t)) rc = vu_fail(err, errlen, VU_E_CONFLICT, "somebody changed %s meanwhile: nothing was done", step); if (!rc) rc = vfs_put(v, step, b.p, b.n, err, errlen); }
        else rc = ns_put_cell(&c, &b, was, err, errlen);
    }
    nc_free(&c); if (a) { const int r = vac_close(a, x_, sizeof x_); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", x_); }
    if (v) { const int r = vfs_close(v, x_, sizeof x_); if (!rc && r) rc = vu_fail(err, errlen, r, "%s", x_); }
    if (dir) pk_clear(dir, 0);
    free(b.p); free(file); free(dir); free(near_); free(base); free(next); free(step); return rc;
}
int vcol_change_in(const char *host, const char *place, int (*change)(void *, const char *, char *, size_t), void *who, char *err, size_t errlen) {
    VU_ERR; if (!host || !place || !*place || !change) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    const int rc = ns_change(host, place, 0, change, who, err, errlen); if (rc) vfi_clean(err);
    return rc;
}
