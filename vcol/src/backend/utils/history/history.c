/* history.c: see history.h. Part of vcol.c, after the modules that know databases, plain files with tables, and versions. */
#include "history.h"

#define VHS_RUNS 65536u                                              /* bytes of a list of rows; what is longer is said to be the whole table */

static char *vhs_name(const char *path) { return vu_join(path, ".hist"); }
int vhs_is(const char *path) { char *h = vhs_name(path); V9Stat st; const int is = !v9_stat(h, &st); free(h); return is; }

/* ---- SQL on the history, which is a database like any other */
typedef struct { Vdb *d; char *err; size_t errlen; int rc; } Hst;
static VdbCell hc_u(uint64_t v) {                                    /* beyond 2^63 as a text of digits */
    static __thread char t[16][24]; static __thread int k; VdbCell c; memset(&c, 0, sizeof c);
    if (v <= INT64_MAX) { c.type = VDB_T_INT; c.i = (int64_t)v; return c; }
    char *s = t[k++ & 15]; c.n = (uint64_t)snprintf(s, 24, "%llu", (unsigned long long)v); c.type = VDB_T_DECIMAL; c.p = s; return c;
}
static VdbCell hc_s(const char *s) { VdbCell c; memset(&c, 0, sizeof c); if (s) { c.type = VDB_T_TEXT; c.p = s; c.n = strlen(s); } return c; }
static uint64_t hc_get(const VdbCell *c) { return !c || c->type == VDB_T_NULL ? 0 : c->type == VDB_T_INT ? (uint64_t)c->i : c->p ? strtoull(c->p, NULL, 10) : 0; }
static VdbResult *hst_do(Hst *h, const char *sql, const VdbCell *p, uint32_t n) {
    VdbResult *r = NULL;
    if (!h->rc) h->rc = vdb_exec(h->d, sql, p, n, NULL, &r, h->err, h->errlen);
    return r;
}
static void hst_run(Hst *h, const char *sql, const VdbCell *p, uint32_t n) { vdb_result_free(hst_do(h, sql, p, n)); }

/* ---- the header */
static int hst_head(const char *hist, uint8_t h[HDR_READ], char *err, size_t errlen) {
    const int fd = v9_open(hist, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    if (fd < 0) return VU_SYS(hist);
    const char *no = hdr_many_wrong(fd, 1); const int is = hdr_get(fd, h);
    v9_close_fd(fd);
    if (is < 0) return VU_SYS(hist);
    return no || !is || !vcol_hdr_history(h) ? vu_fail(err, errlen, VU_E_CORRUPT, "%s: %s", hist, no ? no : "this is no history") : VU_OK;
}
static int hst_head_put(const char *hist, uint8_t h[HDR_READ], char *err, size_t errlen) {
    const int fd = v9_open(hist, (O_RDWR | O_CLOEXEC) | O_BINARY);
    const int bad = fd < 0 || hdr_store(fd, h, 0);
    const int rc = bad ? VU_SYS(hist) : VU_OK;
    if (fd >= 0) v9_close_fd(fd);
    return rc;
}
/* what a file is, for byte 55 */
static uint8_t hst_use(const char *path) {
    VHead k;
    if (hdr_head(path, &k) <= 0) return 0;
    return k.flags & VCOL_F_ARCHIVE ? 4 : k.flags & VCOL_F_FS ? 3 : k.flags & VCOL_F_PARTITION ? 5 : k.state & VCOL_S_VERSION ? 2 : k.flags & VCOL_F_DB ? 1 : 0;
}

/* ---- the newest entry, against which the file is compared */
typedef struct { uint64_t held, ever, gen, txn, salt, wal, end; } HstLast;
static uint64_t hst_mod(uint64_t v, uint64_t most) { return most ? v % most : v; }
static void hst_last(Hst *h, const uint8_t *head, HstLast *l) {
    memset(l, 0, sizeof *l);
    VdbResult *r = hst_do(h, "SELECT count(*) FROM files", NULL, 0);
    if (!h->rc) l->held = hc_get(vdb_result_cell(r, 0, 0));
    vdb_result_free(r);
    l->ever = hdr_g64(head + VCOL_HIST_EVER);
    if (h->rc || !l->held) return;
    const VdbCell at = hc_u(l->held - 1);
    r = hst_do(h, "SELECT idx, gen, txn, salt, wal, after FROM files LIMIT 1 OFFSET $1", &at, 1);
    if (!h->rc) {
        const uint64_t most = hdr_g64(head + VCOL_HIST_MOST), idx = hc_get(vdb_result_cell(r, 0, 0));
        l->gen = hc_get(vdb_result_cell(r, 0, 1)); l->txn = hc_get(vdb_result_cell(r, 0, 2)); l->salt = hc_get(vdb_result_cell(r, 0, 3)); l->wal = hc_get(vdb_result_cell(r, 0, 4)); l->end = hc_get(vdb_result_cell(r, 0, 5));
        /* a crash between the entry and the header: the index says how many there were */
        if (l->ever < l->held || hst_mod(l->ever - 1, most) != idx) { uint64_t e = l->ever > l->held ? l->ever : l->held; if (most) e += (idx + 1 + most - e % most) % most; else e = idx + 1; l->ever = e; }
    }
    vdb_result_free(r);
}

/* ---- what one image says about itself */
static void hst_runs(WJBuf *o, const uint64_t *v, uint64_t n) {      /* rising numbers: 5-90,97 */
    for (uint64_t k = 0; k < n && o->n < VHS_RUNS;) {
        uint64_t z = k; while (z + 1 < n && v[z + 1] == v[z] + 1) z++;
        vu_f(o, z > k ? "%s%llu-%llu" : "%s%llu", k ? "," : "", (unsigned long long)v[k], (unsigned long long)v[z]); k = z + 1;
    }
}
typedef struct { uint32_t ops; int form; uint64_t version, at; WJBuf rows, cols; } HstSaid;
static void hst_said(const char *path, uint64_t off, const W5Seg *s, int first, HstSaid *o) {
    char e[300]; WJDoc d; W5R *r = w5r_open(path, off, s->len, 2, e, sizeof e);
    o->form = 2; o->ops = s->flags == 0 ? (first ? VHS_WRITE : VHS_APPEND) : s->flags == 2 ? VHS_VERSION : VHS_UPDATE;
    if (!s->flags && s->nrows) vu_f(&o->rows, "%llu-%llu", (unsigned long long)s->row_start, (unsigned long long)(s->row_start + s->nrows - 1));
    if (!r) return;
    wj_init(&d);
    const int64_t m = s->flags ? ov_meta(r, &d) : -1;
    if (m >= 0) {
        const int64_t k = ov_get(&d, m, "kind");
        const uint32_t op = ov_is(&d, k, "delete") ? VHS_DELETE : ov_is(&d, k, "insert") || ov_is(&d, k, "append") ? VHS_APPEND : ov_is(&d, k, "add") || ov_is(&d, k, "drop") ? VHS_COLUMNS : VHS_UPDATE;
        o->ops = op | (s->flags == 2 ? VHS_VERSION : 0u); o->version = ov_int(&d, m, "version"); o->at = ov_int(&d, m, "time");
    }
    for (uint32_t k = 0, n = 0; k < w5r_ncols(r); k++) {
        uint32_t nl; const char *nm = (const char *)w5r_name(r, k, &nl);
        if (nl == 10 && !memcmp(nm, "vcol.c.row", 10)) {
            uint64_t *v = NULL, c = 0;
            if (s->flags && !ov_u64s(r, k, 0, w5r_rows(r), &v, &c, e, sizeof e)) hst_runs(&o->rows, v, c);
            free(v);
        } else if (!(nl > 4 && !memcmp(nm, "vcol", 4) && nm[4] == '.')) {      /* a name with a comma or a quote stands in quotes */
            if (n++) vu_s(&o->cols, ",");
            if (memchr(nm, ',', nl) || memchr(nm, '"', nl)) { char *t = vu_dup(nm, nl); vu_q(&o->cols, t); free(t); } else wjb_put(&o->cols, nm, nl);
        }
    }
    if (o->rows.n >= VHS_RUNS) { o->rows.n = 0; o->form = 3; }
    else if (s->flags && o->rows.p && !memchr(o->rows.p, ',', (size_t)o->rows.n) && !memchr(o->rows.p, '-', (size_t)o->rows.n)) o->form = 0;
    else if (s->flags && o->cols.p && !memchr(o->cols.p, ',', (size_t)o->cols.n)) o->form = 1;
    wj_free(&d); w5r_close(r);
}

static void hst_time(int64_t ms, char out[40]) {                     /* as SQL reads it, UTC */
    const int64_t z = ms / 86400000 + 719468, in = ms % 86400000, era = z / 146097; const unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    snprintf(out, 40, "%04d-%02u-%02u %02d:%02d:%02d.%03d", (int)((int64_t)yoe + era * 400 + (m <= 2)), m, d, (int)(in / 3600000), (int)(in / 60000 % 60), (int)(in / 1000 % 60), (int)(in % 1000));
}

/* ---- an entry */
typedef struct { uint32_t ops; uint64_t version; uint32_t n; } HstSum;
static void hst_change(Hst *h, uint64_t idx, uint32_t ops, const char *db, const char *tab, int form, const char *rows, const char *cols, uint64_t version, const W5Seg *s, uint64_t off, HstSum *sum) {
    const char *cut = tab ? strchr(tab, '#') : NULL; char *t = cut ? vu_dup(tab, (size_t)(cut - tab)) : NULL;
    VdbCell c[12] = {hc_u(idx), hc_u(ops), hc_s(db), hc_s(t ? t : tab), hc_s(cut ? cut + 1 : NULL), hc_u((uint64_t)form), hc_s(rows), hc_s(cols), version ? hc_u(version) : hc_s(NULL), hc_s(NULL), hc_s(NULL), hc_s(NULL)};
    if (s) { if (off != UINT64_MAX) c[9] = hc_u(off * 8); c[10] = hc_u(s->len * 8); c[11] = hc_u(s->nrows); }
    hst_run(h, "INSERT INTO changes VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12)", c, 12);
    sum->ops |= ops; sum->n++; if (version > sum->version) sum->version = version;
    free(t);
}
/* what the file has now and the newest entry did not know */
static void hst_compare(Hst *h, const char *path, VReg *r, const HstLast *l, uint64_t idx, HstSum *sum) {
    const int anew = !l->held || r->end < l->end || r->gen < l->gen;      /* the first look, or the whole file was written again */
    VdbResult *was = hst_do(h, "SELECT id, gen, name, db FROM seen", NULL, 0);
    const uint64_t nw = h->rc ? 0 : vdb_result_rows(was); uint8_t *met = (uint8_t *)edit_xcalloc((size_t)nw + 1);
    for (uint32_t k = 0; !h->rc && k < r->ndb; k++) for (uint32_t q = 0; !h->rc && q < r->db[k].nt; q++) {
        VrDb *b = &r->db[k]; VrTab *t = &b->t[q]; char id[33], e[300]; uint64_t at = nw; const char *name = t->name ? t->name : "";
        if (r->plain) snprintf(id, sizeof id, "%u", t->in_file); else vd_hex(t->id, id);
        for (uint64_t z = 0; z < nw && at == nw; z++) { const VdbCell *c = vdb_result_cell(was, z, 0); if (c->n == strlen(id) && !memcmp(c->p, id, c->n)) at = z; }
        const uint64_t gen0 = at < nw ? hc_get(vdb_result_cell(was, at, 1)) : 0; const VdbCell *n0 = at < nw ? vdb_result_cell(was, at, 2) : NULL;
        const int renamed = n0 && (n0->n != strlen(name) || memcmp(n0->p, name, n0->n)); const uint32_t before = sum->n;
        if (at < nw) met[at] = 1; else if (l->held) hst_change(h, idx, VHS_CREATE, b->name, name, 3, NULL, NULL, 0, NULL, 0, sum);
        if (renamed) hst_change(h, idx, VHS_RENAME, b->name, name, 3, NULL, NULL, 0, NULL, 0, sum);
        if (vr_segs(r, t, e, sizeof e)) { hst_change(h, idx, VHS_UNKNOWN, b->name, name, 3, NULL, NULL, 0, NULL, 0, sum); continue; }
        const int still = at < nw && !r->plain && t->gen == gen0;    /* nothing new in it: what moved, moved from the log into the file */
        for (uint32_t z = 0; !h->rc && z < t->nseg; z++) {
            const W5Seg *s = &t->seg[z]; const int wal = s->reserved != 0;
            if (wal ? !anew && l->salt == r->salt && s->off < l->wal : !anew && s->off < l->end) continue;
            HstSaid o; memset(&o, 0, sizeof o); char *w = NULL;
            if (wal) w = vu_join(path, r->wal_new ? ".wal.new" : ".wal");
            hst_said(w ? w : path, s->off, s, !z && at == nw, &o);
            const uint32_t ops = hst_cmd.kind == 'C' ? VHS_MOVE | VHS_REWRITE : still || (anew && at < nw) ? VHS_MOVE | (anew ? VHS_REWRITE : 0u) : o.ops | (!s->flags && !z && at < nw && gen0 ? VHS_REWRITE : 0u);
            wjb_put(&o.rows, "", 1); wjb_put(&o.cols, "", 1);
            hst_change(h, idx, ops, b->name, name, o.form, o.rows.n > 1 ? (char *)o.rows.p : NULL, o.cols.n > 1 ? (char *)o.cols.p : NULL, o.version, s, wal ? UINT64_MAX : s->off, sum);
            free(w); free(o.rows.p); free(o.cols.p);
        }
        if (at < nw && !still && !r->plain && sum->n == before) hst_change(h, idx, VHS_RULES, b->name, name, 3, NULL, NULL, 0, NULL, 0, sum);      /* only its head is another */
        if (at == nw || renamed || !still) {
            const VdbCell c[4] = {hc_s(id), hc_u(t->gen), hc_s(name), hc_s(b->name)};
            hst_run(h, at == nw ? "INSERT INTO seen VALUES ($1,$2,$3,$4)" : "UPDATE seen SET gen = $2, name = $3, db = $4 WHERE id = $1", c, 4);
        }
    }
    for (uint64_t z = 0; !h->rc && z < nw; z++) if (!met[z]) {
        char *s[3]; static const uint32_t at[3] = {0, 2, 3};          /* a cell is only there until the next one is asked for */
        for (int k = 0; k < 3; k++) { const VdbCell *c = vdb_result_cell(was, z, at[k]); s[k] = c->p ? vu_dup(c->p, c->n) : v9_strdup(""); }
        const VdbCell i = hc_s(s[0]);
        hst_change(h, idx, VHS_DROP, s[2], s[1], 3, NULL, NULL, 0, NULL, 0, sum); hst_run(h, "DELETE FROM seen WHERE id = $1", &i, 1);
        for (int k = 0; k < 3; k++) free(s[k]);
    }
    free(met); vdb_result_free(was);
}
/* Room for one more: the oldest go, an eighth of all at a time, so that this is rare. Before the new entry is written, for it can get the index of the oldest */
static void hst_trim(Hst *h, uint64_t most, HstLast *l) {
    if (!most || l->held < most) return;
    uint64_t k = l->held - most + 1 + most / 8; if (k > l->held) k = l->held;
    const uint64_t a = hst_mod(l->ever - l->held, most), b = hst_mod(l->ever - l->held + k - 1, most); const VdbCell c[2] = {hc_u(a), hc_u(b)};
    hst_run(h, a <= b ? "DELETE FROM changes WHERE idx >= $1 AND idx <= $2" : "DELETE FROM changes WHERE idx >= $1 OR idx <= $2", c, 2);
    hst_run(h, a <= b ? "DELETE FROM files WHERE idx >= $1 AND idx <= $2" : "DELETE FROM files WHERE idx >= $1 OR idx <= $2", c, 2);
    l->held -= k;
}

/* ---- who, where, how. An address of the network is never written: who came over it is the name of a key */
#ifndef _WIN32
#include <pwd.h>
static void hst_account(char *o, size_t cap) {                        /* services and containers have no USER */
    const char *a = getenv("USER"); struct passwd p, *is = NULL; char b[4096];
    if (a && *a) snprintf(o, cap, "%s", a);
    else if (!getpwuid_r(geteuid(), &p, b, sizeof b, &is) && is && *is->pw_name) snprintf(o, cap, "%s", is->pw_name);
    else snprintf(o, cap, "uid:%lu", (unsigned long)geteuid());
}
#endif
static void hst_who(char who[200], char host[200], char how[64]) {
    const Vdb *d = hst_cmd.by; const char *u = d && d->user ? d->user : d && d->ident ? d->ident : d ? rg_cap_who(d) : NULL;
#ifdef _WIN32
    DWORD n = 199; char name[200] = ""; DWORD m = 199; if (!GetComputerNameA(name, &n)) name[0] = 0;
    if (u) snprintf(who, 200, "%s", u); else if (!GetUserNameA(who, &m)) who[0] = 0;
#else
    char name[200] = ""; if (gethostname(name, sizeof name - 1)) name[0] = 0;
    char a[200] = ""; if (!u) hst_account(a, sizeof a); snprintf(who, 200, "%s", u ? u : a);
#endif
    snprintf(host, 200, "%s", d && d->no_files && !(d->page && !d->ident) ? "network" : name);      /* page without ident: the database app of this computer */
    how[0] = 0;
    if (hst_cmd.kind == 'S' && hst_cmd.text) { char s[48]; int k = 0; const char *p = hst_cmd.text; while (*p && !isalpha((uint8_t)*p)) p++; while (k < 40 && isalpha((uint8_t)*p)) s[k++] = (char)toupper((uint8_t)*p++); s[k] = 0; snprintf(how, 64, "SQL %s", s); }
    else snprintf(how, 64, "%s", hst_cmd.kind == 'D' ? "documents" : hst_cmd.kind == 'K' ? "keys" : hst_cmd.kind == 'C' ? "clean-up" : hst_cmd.kind == 'O' ? "switched on" : hst_cmd.kind == 'I' ? "import" : hst_cmd.kind == 'B' ? "backup" : hst_cmd.kind == 'A' ? "app" : "library");
}

/* ---- the file of the history */
static const char *hst_type(uint64_t most) { const int w = vcol_hist_width(most); return w == 1 ? "tinyint unsigned" : w == 2 ? "smallint unsigned" : w == 4 ? "int unsigned" : "bigint unsigned"; }
static int hst_open(const char *hist, Hst *h, char *err, size_t errlen) {
    VdbOpt o; memset(&o, 0, sizeof o); o.idle_ms = UINT32_MAX; o.durability = VDB_NORMAL;      /* nobody else may clean it */
    memset(h, 0, sizeof *h); h->err = err; h->errlen = errlen;
    return h->rc = vdb_open(hist, &o, &h->d, err, errlen);
}
static int hst_shut(Hst *h, int rc) { char e[300]; if (h->d) { if (h->d->in) vdb_rollback(h->d, NULL, e, sizeof e); const int r = vdb_close(h->d, e, sizeof e); if (!rc && r) rc = vu_fail(h->err, h->errlen, r, "%s", e); } h->d = NULL; return rc; }
static uint64_t hst_gen(const char *hist) { char e[8]; VReg *r = vr_look(hist, e, sizeof e); const uint64_t g = r ? r->gen : 0; vr_free(r); return g; }
static int hst_make(const char *path, const char *hist, uint64_t most, char *err, size_t errlen) {
    char *tmp = tmp_name(hist, "stage"); if (!tmp) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    VHead k = hdr_plain; HdrOf of; char e[300]; uint8_t *b = k.hist; k.history = 1;
    b[VCOL_OFF_SORT] = VCOL_SORT_HISTORY; b[VCOL_HIST_WIDTH] = (uint8_t)vcol_hist_width(most); b[VCOL_HIST_USE] = hst_use(path); hdr_p64(b + VCOL_HIST_MOST, most);
    if (hdr_of_path(path, &of)) { k.ident = 1; memcpy(k.of, of.uid, VCOL_UID_LEN); }      /* data without a uid: the id of the database, if there is one */
    else if (vr_is(path)) { VReg *r = vr_look(path, e, sizeof e); if (r) memcpy(b + VCOL_HIST_OF, r->id, 16); vr_free(r); }
    Hst h; memset(&h, 0, sizeof h); int rc = vdb_init_go(tmp, "main", &k, err, errlen);
    if (!rc && !(rc = hst_open(tmp, &h, err, errlen))) {
        char q[400];
        snprintf(q, sizeof q, "CREATE TABLE files (idx %s, at timestamp, before bigint unsigned, after bigint unsigned, gen bigint unsigned, txn bigint unsigned, salt bigint unsigned, wal bigint unsigned, op smallint unsigned, who text, host text, how text, version bigint unsigned)", hst_type(most)); hst_run(&h, q, NULL, 0);
        snprintf(q, sizeof q, "CREATE TABLE changes (idx %s, op smallint unsigned, db text, tab text, part text, form tinyint unsigned, rows text, cols text, version bigint unsigned, place bigint unsigned, bits bigint unsigned, n bigint unsigned)", hst_type(most)); hst_run(&h, q, NULL, 0);
        hst_run(&h, "CREATE TABLE seen (id text PRIMARY KEY, gen bigint unsigned, name text, db text)", NULL, 0);
        if (!h.rc) h.rc = vdb_wal(h.d, 1, err, errlen);
        rc = hst_shut(&h, h.rc);
    }
    if (!rc && v9_rename_replace(tmp, hist)) rc = VU_SYS(hist);
    if (rc) v9_unlink(tmp);
    tmp_beside(tmp); free(tmp); return rc;
}
/* Histories stay open in this program: opening one costs more than an entry. Small commits go to its log, so an entry waits for no disk; after a power cut the last ones can be missing, which the
 * next change makes up for. The numbers in the header are put right when it is closed, and after every 100 entries */
typedef struct { char *path; Vdb *d; int pid; uint64_t ino, stamp; HstLast l; uint32_t since; } HstOpen;
static HstOpen hst_all[8]; static uint32_t hst_nall; static pthread_mutex_t hst_m = PTHREAD_MUTEX_INITIALIZER;
static int hst_numbers(HstOpen *o, char *err, size_t errlen) {       /* hst_m is held */
    uint8_t head[HDR_READ]; int rc = hst_head(o->path, head, err, errlen);
    if (rc) return rc;
    hdr_p64(head + VCOL_HIST_GEN, o->l.gen); hdr_p64(head + VCOL_HIST_HELD, o->l.held); hdr_p64(head + VCOL_HIST_EVER, o->l.ever); hdr_p64(head + VCOL_HIST_OWN, hst_gen(o->path));
    o->since = 0; return hst_head_put(o->path, head, err, errlen);
}
static void hst_put_away(uint32_t k) {                               /* hst_m is held */
    HstOpen *o = &hst_all[k]; char e[300]; V9Stat st;
    if (o->pid == (int)v9_getpid()) {                                 /* else it is the parent's */
        hst_busy++; hst_own++;
        if (o->since && !v9_stat(o->path, &st) && (uint64_t)st.st_ino == o->ino) {
            int rc = vdb_checkpoint(o->d, e, sizeof e);
            /* every entry leaves small pieces: they become one when they are most of the file. VACUUM keeps the header */
            if (!rc && !v9_stat(o->path, &st) && (uint64_t)st.st_size > 65536 + 256 * o->l.held) {
                static const char *const t[] = {"files", "changes", "seen"};
                for (int q = 0; q < 3 && !rc; q++) if (vdb_rows(o->d, t[q], e, sizeof e) > 0) rc = vdb_fold(o->d, t[q], NULL, e, sizeof e);
                if (!rc) rc = vdb_vacuum(o->d, NULL, e, sizeof e);
            }
            if (!rc) rc = hst_numbers(o, e, sizeof e);
            if (rc) VCOL_LOG_WARN(VCOL_SUB_DB, "history: %s", e);
        }
        vdb_close(o->d, e, sizeof e);
        hst_own--; hst_busy--;
    }
    free(o->path); *o = hst_all[--hst_nall];
}
static HstOpen *hst_get(const char *hist, char *err, size_t errlen) {      /* hst_m is held */
    V9Stat st; if (v9_stat(hist, &st)) { VU_SYS(hist); return NULL; }
    for (uint32_t k = 0; k < hst_nall; k++) if (!strcmp(hst_all[k].path, hist)) { if (hst_all[k].pid == (int)v9_getpid() && hst_all[k].ino == (uint64_t)st.st_ino) return &hst_all[k]; hst_put_away(k); break; }
    if (vcf_is(hist) && !vfi_disk_stat(hist, &st)) {                  /* from earlier, beside the data: it goes into Config.vcol, unless somebody is at it */
        W5Lock l; char e[300];
        if (!lock_name(hist, &l, e, sizeof e)) { if (vt_alone(hist) && vcf_take(hist)) VCOL_LOG_WARN(VCOL_SUB_DB, "history: %s: %s", hist, errno == EBADMSG ? vcf_text : strerror(errno)); w5box_unlock(&l); }
        if (v9_stat(hist, &st)) { VU_SYS(hist); return NULL; }
    }
    uint8_t head[HDR_READ]; if (hst_head(hist, head, err, errlen)) return NULL;
    if (hst_nall == 8) hst_put_away(0);
    HstOpen *o = &hst_all[hst_nall]; Hst h; memset(o, 0, sizeof *o);
    if (hst_open(hist, &h, err, errlen)) return NULL;
    o->d = h.d; o->path = v9_strdup(hist); o->pid = (int)v9_getpid(); o->ino = (uint64_t)st.st_ino; hst_nall++;
    return o;
}
/* the file is closed: its history too. NULL: all */
static void hst_close(const char *path) {
    if (hst_busy) return;
    char *hist = path ? vhs_name(path) : NULL;
    pthread_mutex_lock(&hst_m);
    for (uint32_t k = hst_nall; k-- > 0;) if (!hist || !strcmp(hst_all[k].path, hist)) hst_put_away(k);
    pthread_mutex_unlock(&hst_m); free(hist);
}
static int hst_note_in(const char *path, uint32_t ops, int late, char *err, size_t errlen) {
    char *hist = vhs_name(path); uint8_t head[HDR_READ]; Hst h; HstLast l; HstSum sum = {0, 0, 0}; VReg *r = NULL; uint64_t end = 0; const int64_t now = (int64_t)vu_now_ms();
    memset(&h, 0, sizeof h);
    pthread_mutex_lock(&hst_m);
    HstOpen *o = hst_get(hist, err, errlen); int rc = o ? VU_OK : vu_classify(0, err);
    h.err = err; h.errlen = errlen; if (o) h.d = o->d;
    if (!rc) h.rc = rc = vdb_begin(h.d, 1, err, errlen);              /* one entry after the other */
    if (!rc && !(rc = hst_head(hist, head, err, errlen)) && !head[VCOL_HIST_OFF]) {
        const uint64_t most = hdr_g64(head + VCOL_HIST_MOST); V9Stat st;
        const uint64_t stamp = vr_stamp(h.d->was);
        if (o->stamp && o->stamp == stamp) l = o->l; else hst_last(&h, head, &l);      /* nobody else has written an entry */
        rc = h.rc;
        const int rfd = vt_readers(path);
        if (!rc && (!(r = vr_load(path, 0, err, errlen)) || vr_all(r, 1, err, errlen))) rc = vu_classify(0, err);
        if (!rc) { end = r->end; if (!v9_stat(path, &st)) end = (uint64_t)st.st_size; }
        const uint64_t txn = r && r->walfd >= 0 ? r->wal_txn : 0, wal = r ? r->wal_end : 0;
        if (!rc && late && hst_due_others(path)) {}                   /* saved while this was read. The entry of that change is still to come, and holds all of it */
        else if (!rc && (ops || !l.held || l.gen != r->gen || l.salt != r->salt || l.wal != wal)) {
            const uint64_t idx = hst_mod(l.ever, most); char who[200], host[200], how[64], t[40]; hst_time(now, t);
            h.rc = 0; hst_trim(&h, most, &l); hst_compare(&h, path, r, &l, idx, &sum); if (hst_cmd.kind == 'I' && sum.n) sum.ops |= VHS_IMPORT; hst_who(who, host, how);
            const int none = (ops & VHS_UNKNOWN) != 0;               /* nobody knows whose it is */
            const VdbCell c[13] = {hc_u(idx), hc_s(t), hc_u(l.end), hc_u(end), hc_u(r->gen), hc_u(txn), hc_u(r->salt), hc_u(wal), hc_u(sum.ops | ops), hc_s(none ? NULL : who), hc_s(none ? NULL : host), hc_s(none ? NULL : how), sum.version ? hc_u(sum.version) : hc_s(NULL)};
            hst_run(&h, "INSERT INTO files VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9,$10,$11,$12,$13)", c, 13);
            l.held++; l.ever++;
            if (!(rc = h.rc)) rc = vdb_commit(h.d, err, errlen);
            if (!rc) {
                l.gen = r->gen; l.txn = txn; l.salt = r->salt; l.wal = wal; l.end = end; o->l = l; o->since++;
                VReg *own = vr_look(hist, err, errlen); o->stamp = own ? vr_stamp(own) : 0; vr_free(own);
                const uint16_t all = (uint16_t)(head[VCOL_HIST_OPS] | head[VCOL_HIST_OPS + 1] << 8 | sum.ops | ops);
                const int say = o->since >= 100 || (most && o->since >= most / 2) || ops || all != (head[VCOL_HIST_OPS] | head[VCOL_HIST_OPS + 1] << 8) || !hdr_g64(head + VCOL_HIST_FIRST);
                hdr_p64(head + VCOL_HIST_GEN, r->gen); hdr_p64(head + VCOL_HIST_HELD, l.held); hdr_p64(head + VCOL_HIST_EVER, l.ever); hdr_p64(head + VCOL_HIST_LAST, (uint64_t)now);
                if (!hdr_g64(head + VCOL_HIST_FIRST)) hdr_p64(head + VCOL_HIST_FIRST, (uint64_t)now);
                if (ops & VHS_BACKUP) { hdr_p64(head + VCOL_HIST_BACKUP, (uint64_t)now); hdr_p64(head + VCOL_HIST_BACKED, r->gen); }
                head[VCOL_HIST_OPS] = (uint8_t)all; head[VCOL_HIST_OPS + 1] = (uint8_t)(all >> 8); hdr_p64(head + VCOL_HIST_OWN, hst_gen(hist));
                if (say) { rc = hst_head_put(hist, head, err, errlen); o->since = 1; }
            }
        }
        if (rfd >= 0) v9_close_fd(rfd);
    }
    if (o && h.d->in) { char e[300]; vdb_rollback(h.d, NULL, e, sizeof e); }
    pthread_mutex_unlock(&hst_m);
    vr_free(r); free(hist);
    return rc;
}
int vhs_note(const char *path, uint32_t ops, char *err, size_t errlen) {
    VU_ERR;
    if (!path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    if (hst_busy || vt_tx) return VU_OK;                              /* a change goes on in this thread: the next entry has it all */
    if (!vhs_is(path)) return VU_OK;
    const int late = !ops && (!hst_self || hst_cmd.kind == 'C');      /* no change of a user is written down here, only what is found: whoever made it comes first */
    if (late) hst_due_wait(path);
    const VSnap *snap = vt_snap; const int code = vt_code; vt_snap = NULL; hst_busy++; hst_own++;
    const int rc = hst_note_in(path, ops, late, err, errlen);
    hst_own--; hst_busy--; vt_snap = snap; vt_code = code;
    return rc;
}
/* the switch in the header; hst_m is not held. -> 1 it was so already */
static int hst_switch(const char *hist, int off, char *err, size_t errlen) {
    uint8_t head[HDR_READ]; pthread_mutex_lock(&hst_m);
    HstOpen *o = hst_get(hist, err, errlen); int rc = o ? vdb_begin(o->d, 1, err, errlen) : vu_classify(0, err), same = 0;
    if (!rc) {
        rc = hst_head(hist, head, err, errlen); same = head[VCOL_HIST_OFF] == off;
        if (!rc && !same) { head[VCOL_HIST_OFF] = (uint8_t)off; rc = hst_head_put(hist, head, err, errlen); }
        char e[300]; vdb_rollback(o->d, NULL, e, sizeof e);
    }
    pthread_mutex_unlock(&hst_m); return rc ? rc : same;
}
/* another most: the entries get new numbers in a copy, which takes the place of the history */
static int hst_resize(const char *hist, uint64_t most, char *err, size_t errlen) {
    uint8_t head[HDR_READ]; Hst h; HstLast l; char q[300], e[300]; char *tmp = tmp_name(hist, "stage"); if (!tmp) return vu_fail(err, errlen, VU_E_IO, "no random bytes");
    memset(&h, 0, sizeof h); pthread_mutex_lock(&hst_m);
    HstOpen *o = hst_get(hist, err, errlen); int rc = o ? VU_OK : vu_classify(0, err), locked = 0;
    for (int k = 0; !rc && !locked; k++) {                           /* the copy is one file: no log beside it. Another process may switch it on again in between */
        if ((rc = vdb_wal(o->d, 0, err, errlen)) || (rc = vdb_begin(o->d, 1, err, errlen))) break;
        VReg *r = vr_look(hist, err, errlen);
        if (!r) rc = vu_classify(0, err);
        locked = !rc && !r->salt; vr_free(r);
        if (!locked) { vdb_rollback(o->d, NULL, e, sizeof e); if (!rc && k == 20) rc = vu_fail(err, errlen, VU_E_BUSY, "%s: others are writing it", hist); }
    }
    if (!rc) rc = hst_head(hist, head, err, errlen);
    const uint64_t old = rc ? 0 : hdr_g64(head + VCOL_HIST_MOST);
    if (!rc && old != most) {
        rc = vu_copy_as(hist, tmp, VU_CREATE, 0, err, errlen);
        if (!rc && !(rc = hst_open(tmp, &h, err, errlen))) {
            hst_last(&h, head, &l);
            if (!h.rc && most && l.held > most) { HstLast t = l; const uint64_t k = l.held - most; const uint64_t a = hst_mod(l.ever - l.held, old), b = hst_mod(l.ever - l.held + k - 1, old); const VdbCell c[2] = {hc_u(a), hc_u(b)};
                hst_run(&h, a <= b ? "DELETE FROM changes WHERE idx >= $1 AND idx <= $2" : "DELETE FROM changes WHERE idx >= $1 OR idx <= $2", c, 2);
                hst_run(&h, a <= b ? "DELETE FROM files WHERE idx >= $1 AND idx <= $2" : "DELETE FROM files WHERE idx >= $1 OR idx <= $2", c, 2); t.held -= k; l = t; }
            /* number of the entry = number of the oldest + how far it is behind that, going round */
            const uint64_t first = l.ever - l.held;
            for (int k = 0; k < 2 && !h.rc; k++) {
                static const char *const t[] = {"files", "changes"};
                snprintf(q, sizeof q, "ALTER TABLE %s ALTER COLUMN idx TYPE bigint unsigned", t[k]); hst_run(&h, q, NULL, 0);
                if (old) snprintf(q, sizeof q, "UPDATE %s SET idx = %llu + (idx + %llu) %% %llu", t[k], VU_U(first), VU_U((old - first % old) % old), VU_U(old)); else snprintf(q, sizeof q, "UPDATE %s SET idx = idx", t[k]);
                if (l.held) hst_run(&h, q, NULL, 0);
                if (most) { snprintf(q, sizeof q, "UPDATE %s SET idx = idx %% %llu", t[k], VU_U(most)); if (l.held) hst_run(&h, q, NULL, 0); }
                snprintf(q, sizeof q, "ALTER TABLE %s ALTER COLUMN idx TYPE %s", t[k], hst_type(most)); hst_run(&h, q, NULL, 0);
                if (!h.rc && l.held) h.rc = vdb_fold(h.d, t[k], NULL, err, errlen);
            }
            if (!h.rc) h.rc = vdb_vacuum(h.d, NULL, err, errlen);
            rc = hst_shut(&h, h.rc);
        }
        if (!rc) {
            hdr_p64(head + VCOL_HIST_MOST, most); head[VCOL_HIST_WIDTH] = (uint8_t)vcol_hist_width(most); hdr_p64(head + VCOL_HIST_HELD, l.held); hdr_p64(head + VCOL_HIST_EVER, l.ever); hdr_p64(head + VCOL_HIST_OWN, hst_gen(tmp));
            rc = hst_head_put(tmp, head, err, errlen);
        }
        if (!rc && v9_rename_replace(tmp, hist)) rc = VU_SYS(hist);
        if (rc) v9_unlink(tmp);
        tmp_beside(tmp);
    }
    if (locked) vdb_rollback(o->d, NULL, e, sizeof e);
    if (o) for (uint32_t k = hst_nall; k-- > 0;) if (&hst_all[k] == o) { hst_put_away(k); break; }      /* it is another file now */
    pthread_mutex_unlock(&hst_m); free(tmp); return rc;
}
/* the file was deleted, and its history goes with it */
static void vhs_gone(const char *path) {
    static const char *const more[] = {".wal", ".wal.new", ".readers", ".readers.next", ""};
    if (!vhs_is(path)) return;
    char *hist = vhs_name(path); uint8_t h[HDR_READ]; char e[300]; hst_close(path);
    if (hst_head(hist, h, e, sizeof e)) { free(hist); return; }       /* only what is a history: never another file of that name */
    for (size_t k = 0; k < sizeof more / sizeof *more; k++) { char *f = vu_join(hist, more[k]); v9_unlink(f); free(f); }
    free(hist);
}
int vhs_off(const char *path, char *err, size_t errlen) {
    { const int no = path ? ro_is(path, err, errlen) : 0; if (no) return no; }
    VU_ERR;
    if (!path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    if (!vhs_is(path)) return VU_OK;
    int rc = vhs_note(path, 0, err, errlen); char *hist = vhs_name(path);      /* what was done until now */
    hst_busy++; hst_own++;
    if (!rc && (rc = hst_switch(hist, 1, err, errlen)) > 0) rc = VU_OK;
    hst_own--; hst_busy--; free(hist); return rc;
}
/* It goes, and is switched off. *freed 0: its bytes still stand in the free room of Config.vcol, because somebody reads that; the next `vcol config tidy` takes them out */
static int vhs_discard(const char *path, int *freed, char *err, size_t errlen) {
    W5Lock l; V9Stat st; *freed = 1;
    if (vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    if (!vhs_is(path)) return VU_OK;
    if (vt_tx) return vu_fail(err, errlen, VU_E_ARG, "a change of a file is open in this thread");
    char *hist = vhs_name(path), *wal = vu_join(hist, ".wal"); int rc = VU_OK;
    hst_busy++; hst_own++; hst_close(path);
    if (lock_name(hist, &l, err, errlen)) rc = vu_classify(0, err);
    else { if (v9_unlink(hist) || (!v9_stat(wal, &st) && v9_unlink(wal))) rc = VU_SYS(hist); w5box_unlock(&l); }
    if (!rc && vcf_forget(path, 2000)) { if (errno == EBUSY) *freed = 0; else rc = VU_SYS(hist); }
    hst_own--; hst_busy--; free(hist); free(wal); return rc;
}
int vhs_on(const char *path, uint64_t most, char *err, size_t errlen) {
    { const int no = path ? ro_is(path, err, errlen) : 0; if (no) return no; }
    VU_ERR; V9Stat st;
    if (!path || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "a path of a file is needed");
    if (vt_tx) return vu_fail(err, errlen, VU_E_ARG, "a change of a file is open in this thread");
    if (v9_stat(path, &st)) return VU_SYS(path);
    VHead k; if (hdr_head(path, &k) <= 0) return vu_fail(err, errlen, VU_E_ARG, "%s: this is no Vcol file", path);
    if (k.history) return vu_fail(err, errlen, VU_E_ARG, "%s: this is a history already", path);
    if (most == 1) return vu_fail(err, errlen, VU_E_ARG, "a history holds at least 2 entries");
    char *hist = vhs_name(path); const int there = vhs_is(path); int rc, same = 1;
    hst_busy++; hst_own++;
    if (!there) rc = hst_make(path, hist, most == VHS_SAME ? (uint64_t)sys_setting_num("history.maxEntries", 65536) : most, err, errlen);
    else { rc = most == VHS_SAME ? VU_OK : hst_resize(hist, most, err, errlen); if (!rc && (rc = same = hst_switch(hist, 0, err, errlen)) > 0) rc = VU_OK; }
    hst_own--; hst_busy--; free(hist);
    if (rc) return rc;
    HST_ENTER(NULL, NULL, 'O'); rc = vhs_note(path, same ? 0 : VHS_UNKNOWN, err, errlen); HST_LEAVE(); return rc;      /* what the file holds now; after a time without: nobody knows who did it */
}
int vhs_state(const char *path, WJBuf *o, char *err, size_t errlen) {
    VU_ERR; uint8_t h[HDR_READ]; char *hist, id[2 * VCOL_UID_LEN + 1], e[300];
    if (!path || !o || vt_is(path)) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!vhs_is(path)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no history", path);
    hist = vhs_name(path); int rc = hst_head(hist, h, err, errlen);
    if (!rc) {                                                       /* what the header does not say yet is asked of the tables */
        Hst q; HstLast l;
        if (!(rc = hst_open(hist, &q, err, errlen))) {
            hst_last(&q, h, &l); hdr_p64(h + VCOL_HIST_HELD, l.held); hdr_p64(h + VCOL_HIST_EVER, l.ever);
            VdbResult *r = hst_do(&q, "SELECT (extract(epoch FROM min(at)) * 1000)::bigint, (extract(epoch FROM max(at)) * 1000)::bigint FROM files", NULL, 0);
            if (!q.rc) { hdr_p64(h + VCOL_HIST_FIRST, hc_get(vdb_result_cell(r, 0, 0))); hdr_p64(h + VCOL_HIST_LAST, hc_get(vdb_result_cell(r, 0, 1))); }
            vdb_result_free(r); rc = q.rc; hst_shut(&q, 0);
        }
    }
    if (!rc) {
        VReg *r = vr_look(path, e, sizeof e); const uint64_t back = hdr_g64(h + VCOL_HIST_BACKUP), gen = r ? r->gen : 0; vr_free(r);
        vu_s(o, "{\"path\":"); vu_q(o, hist); if (vcol_hdr_ident(h)) qv_hex(h + VCOL_OFF_OF, VCOL_UID_LEN, id); else vd_hex(h + VCOL_HIST_OF, id);
        vu_f(o, ",\"on\":%s,\"exists\":true", h[VCOL_HIST_OFF] ? "false" : "true");
        vu_f(o, ",\"index_bytes\":%u,\"most\":%llu,\"held\":%llu,\"ever\":%llu,\"first\":%llu,\"last\":%llu,\"of\":\"%s\"", h[VCOL_HIST_WIDTH], VU_U(hdr_g64(h + VCOL_HIST_MOST)), VU_U(hdr_g64(h + VCOL_HIST_HELD)), VU_U(hdr_g64(h + VCOL_HIST_EVER)), VU_U(hdr_g64(h + VCOL_HIST_FIRST)), VU_U(hdr_g64(h + VCOL_HIST_LAST)), id);
        if (back) vu_f(o, ",\"backup\":%llu,\"changed_since_backup\":%s}", VU_U(back), gen != hdr_g64(h + VCOL_HIST_BACKED) ? "true" : "false"); else vu_s(o, ",\"backup\":null,\"changed_since_backup\":null}");
    }
    free(hist); return rc;
}
/* ---- as JSON */
static const char *const hst_ops[15] = {"write", "append", "update", "delete", "move", "create", "drop", "rename", "columns", "rules", "rewrite", "version", "import", "backup", "unknown"};
static void hst_ops_put(WJBuf *o, uint64_t v) { vu_s(o, "["); for (int k = 0, n = 0; k < 15; k++) if (v >> k & 1) vu_f(o, "%s\"%s\"", n++ ? "," : "", hst_ops[k]); vu_s(o, "]"); }
static void hst_put(WJBuf *o, const char *key, const VdbCell *c) {   /* ,"key": the value */
    vu_f(o, ",\"%s\":", key);
    if (!c || c->type == VDB_T_NULL) vu_s(o, "null"); else if (c->type == VDB_T_INT) vu_f(o, "%lld", (long long)c->i);
    else if (c->type == VDB_T_DECIMAL) wjb_put(o, c->p, c->n); else wj_quote((const uint8_t *)c->p, c->n, 0, o);
}
static int hst_list(LpOpt *p, const char *path, WJBuf *out, char *err, size_t errlen) {
    const char *tab = lp_text(p, "table"), *op = lp_text(p, "kind"), *who = lp_text(p, "who"), *from = lp_text(p, "from"), *to = lp_text(p, "to");
    const int64_t limit = lp_in(p, p->x, "limit", 100, 1, 1000), skip = lp_in(p, p->x, "skip", 0, 0, INT64_MAX / 2); int bit = 0;
    if (p->rc) return p->rc;
    if (op) { while (bit < 15 && strcmp(hst_ops[bit], op)) bit++; if (bit == 15) return lp_bad(p, "kind", "write, append, update, delete, move, create, drop, rename, columns, rules, rewrite, version, import, backup or unknown"); }
    if (!vhs_is(path)) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s has no history", path);
    char *hist = vhs_name(path); Hst h; int rc = hst_open(hist, &h, err, errlen); free(hist);
    if (!rc) rc = h.rc = vdb_begin(h.d, 0, err, errlen);              /* one state, while others write */
    WJBuf q = {0}; VdbCell c[8]; uint32_t n = 0;
    vu_s(&q, "SELECT idx, at, before, after, op, who, host, how, version FROM files WHERE true");
    if (tab) { c[n++] = hc_s(tab); vu_f(&q, " AND idx IN (SELECT idx FROM changes WHERE tab = $%u)", n); }
    if (op) { c[n++] = hc_u(1ull << bit); c[n++] = hc_u(2ull << bit); vu_f(&q, " AND op %% $%u >= $%u", n, n - 1); }
    if (who) { c[n++] = hc_s(who); vu_f(&q, " AND who = $%u", n); }
    if (lp_flag(p, "without_cleanup")) vu_s(&q, " AND (how IS NULL OR how <> 'clean-up')");
    if (p->rc) { vdb_rollback(h.d, NULL, err, 0); free(q.p); return hst_shut(&h, p->rc); }
    if (from) { c[n++] = hc_s(from); vu_f(&q, " AND at >= $%u::timestamp", n); }
    if (to) { c[n++] = hc_s(to); vu_f(&q, " AND at <= $%u::timestamp", n); }
    vu_f(&q, " ORDER BY at DESC, gen DESC, wal DESC LIMIT %lld OFFSET %lld", (long long)limit + 1, (long long)skip); wjb_put(&q, "", 1);
    VdbResult *r = hst_do(&h, (const char *)q.p, c, n); const uint64_t all = h.rc ? 0 : vdb_result_rows(r);
    vu_s(out, "{\"entries\":[");
    for (uint64_t k = 0; k < all && k < (uint64_t)limit && !h.rc; k++) {
        static const char *const key[] = {NULL, "at", "before", "after", NULL, "who", "host", "how", "version"}, *const ck[] = {NULL, "database", "table", "part", "rows", "columns", "version", "place", "bits", "count"};
        const uint64_t idx = hc_get(vdb_result_cell(r, k, 0)); vu_f(out, "%s{\"idx\":%llu", k ? "," : "", VU_U(idx));
        for (uint32_t z = 1; z < 9; z++) if (key[z]) hst_put(out, key[z], vdb_result_cell(r, k, z)); else { vu_s(out, ",\"ops\":"); hst_ops_put(out, hc_get(vdb_result_cell(r, k, z))); }
        const VdbCell i = hc_u(idx); VdbResult *s = hst_do(&h, "SELECT op, db, tab, part, rows, cols, version, place, bits, n FROM changes WHERE idx = $1", &i, 1);
        vu_s(out, ",\"changes\":[");
        for (uint64_t y = 0; !h.rc && y < vdb_result_rows(s); y++) { vu_s(out, y ? ",{\"ops\":" : "{\"ops\":"); hst_ops_put(out, hc_get(vdb_result_cell(s, y, 0))); for (uint32_t z = 1; z < 10; z++) hst_put(out, ck[z], vdb_result_cell(s, y, z)); vu_s(out, "}"); }
        vu_s(out, "]}"); vdb_result_free(s);
    }
    vu_f(out, "],\"more\":%s}", all > (uint64_t)limit ? "true" : "false");
    vdb_result_free(r); free(q.p); return hst_shut(&h, h.rc ? h.rc : rc);
}
#define VHQ_NAMES " do path most table kind who from to skip limit without_cleanup "
static int vhq_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path"); const uint64_t at = out->n; int rc = o->rc;
    if (rc) return rc;
    if (!path || !*path) return lp_bad(o, "path", "given");
    if (vu_exists(path) != 1) return vu_fail(err, errlen, VU_E_NOTFOUND, "%s: there is no such file", path);
    if (!what || !strcmp(what, "state")) {}
    else if (!strcmp(what, "on")) { const int64_t m = lp_in(o, o->x, "most", -1, 0, INT64_MAX); if (!(rc = o->rc)) rc = vhs_on(path, m < 0 ? VHS_SAME : (uint64_t)m, err, errlen); }
    else if (!strcmp(what, "off")) rc = vhs_off(path, err, errlen);
    else if (!strcmp(what, "discard")) { int freed; rc = vhs_discard(path, &freed, err, errlen); if (!rc) vu_f(out, "{\"on\":false,\"exists\":false,\"freed\":%s}", freed ? "true" : "false"); return rc; }
    else if (!strcmp(what, "list")) { if ((rc = hst_list(o, path, out, err, errlen))) out->n = at; return rc; }
    else return lp_bad(o, "do", "state, on, off, discard or list");
    if (!rc) { if (!vhs_is(path)) vu_s(out, "{\"on\":false,\"exists\":false}"); else rc = vhs_state(path, out, err, errlen); }
    if (rc) out->n = at;
    return rc;
}
int vcol_history(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR; if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    LpOpt o; int rc = lp_open(&o, options, n, VHQ_NAMES, err, errlen);
    if (!rc) rc = vhq_do(&o, out, err, errlen);
    lp_close(&o); return rc;
}
/* the lock of a file was given back */
static void hst_after(const char *path) {
    char e[400];
    if (hst_busy || vt_tx) return;
    if (!vhs_is(path)) {                                              /* history.always: from the first change on */
        const size_t n = strlen(path);
        if (n < 6 || strcmp(path + n - 5, ".vcol") || !sys_setting_on("history.always", 0) || name_kind(path) || vhs_on(path, VHS_SAME, e, sizeof e)) return;
    }
    if (vhs_note(path, 0, e, sizeof e)) VCOL_LOG_WARN(VCOL_SUB_DB, "history: %s", e);
}
