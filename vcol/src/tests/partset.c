/* Partition files (SPEC 19.2) and what stands on them: the 64 bytes in the header, both readers, changes, error correction and signatures after a new salt, forged correction
 * blocks, database files, checkpoints, rescue files, clean-up, values kept for some days, sets with a lookup file. Includes the library itself: most of this has no public name.
 *   partset [SEED]      writes into $TMPDIR */
#include "../backend/vcol.c"
#include "../backend/utils/checks/check.h"
#include "companion.h"

static uint64_t seed = 88172645463325252ull, checks, failed;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf(" | %s\n", e); } } e[0] = 0; } while (0)
static char dir[400], e[600];
enum { ROWS_MOST = 60000 };
static int64_t want_id[ROWS_MOST]; static double want_x[ROWS_MOST]; static uint64_t rows;      /* what the table has to show */

static void name_of(char o[600], const char *n) { snprintf(o, 600, "%s/partset-%s", dir, n); remove(o); }
static uint8_t *t_get(const char *p, uint64_t *n) {
    size_t z; uint8_t *b = co_slurp(p, &z); if (!b) { printf("%s cannot be read\n", p); exit(2); }
    *n = z; return b;
}
static void t_put(const char *p, const uint8_t *b, uint64_t n) { co_spill(p, b, n); }
static void poke(const char *p, uint64_t at, const void *b, uint64_t n) { FILE *f = fopen(p, "r+b"); if (!f || fseek(f, (long)at, SEEK_SET) || fwrite(b, 1, n, f) != n || fclose(f)) { printf("%s cannot be changed\n", p); exit(2); } }

static uint64_t t_end(const char *p) {                                /* without the correction block */
    V9Stat st;
    const int fd = v9_open(p, O_RDONLY | O_CLOEXEC | O_BINARY);
    if (fd < 0 || v9_fstat(fd, &st)) { printf("%s cannot be read\n", p); exit(2); }
    const uint64_t n = w5_fec_logical_end_fd(fd, (uint64_t)st.st_size);
    v9_close_fd(fd);
    return n;
}
static void t_two(W5In in[2], const int64_t *id, const double *x, uint64_t n) {
    memset(in, 0, 2 * sizeof *in);
    in[0].name = (const uint8_t *)"id"; in[0].name_len = 2; in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].rows = n; in[0].values = id;
    in[1].name = (const uint8_t *)"x"; in[1].name_len = 1; in[1].kind = W5I_NUMBERS; in[1].nk = 'f'; in[1].nw = 8; in[1].rows = n; in[1].values = x;
}
static void t_more(uint64_t n) { for (; n; n--, rows++) { want_id[rows] = (int64_t)rows * 3 - 50; want_x[rows] = (double)(rnd() % 100000) / 8; } }
static W5Write opts(void) { W5Write w; w5_write_defaults(&w); w.level = 1; w.threads = 2; return w; }
static void stamp_new(W5Stamp *s, int kind) {
    PtnId d;
    memset(s, 0, sizeof *s); memset(&d, 0, sizeof d);
    for (int k = 0; k < 16; k++) d.set[k] = (uint8_t)rnd();
    d.number = rnd(); d.kind = (uint8_t)kind; d.version = PTN_ID_VERSION;
    OK(!ptn_id_put(&d, s->id, e, sizeof e), "an id");
}
static int has(const char *p, const W5Stamp *s) {
    uint8_t b[VCOL_STAMP_LEN];
    return stamp_of(p, b) == 1 && !memcmp(b + VCOL_SALT_LEN, s->id, 32);
}
static uint8_t uid_was[VCOL_UID_LEN];                                 /* what uid_keep saw last */
static int uid_keep(const char *p) { VHead k; if (hdr_head(p, &k) <= 0 || !k.ident || lku_zero(k.uid, 0, VCOL_UID_LEN)) return 0; memcpy(uid_was, k.uid, VCOL_UID_LEN); return 1; }
static int uid_same(const char *p) { VHead k; return hdr_head(p, &k) > 0 && k.ident && !memcmp(k.uid, uid_was, VCOL_UID_LEN); }
static int uid_other(const char *p) { return !id_give(p, p, 1, e, sizeof e) && !uid_same(p) && uid_keep(p); }
static int shows(W5Many *m) {                                         /* 1: exactly the wanted rows */
    if (!m || w5set_rows(m) != rows) return 0;
    W5Val a, b;
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    int ok = !w5set_values(m, 0, 0, rows, &a, e, sizeof e) && !w5set_values(m, 1, 0, rows, &b, e, sizeof e) && !memcmp(a.data, want_id, rows * 8) && !memcmp(b.data, want_x, rows * 8);
    w5v_free(&a); w5v_free(&b);
    return ok;
}
static int good(const char *p) { W5Many *m = w5set_open(p, 2, e, sizeof e); const int ok = shows(m) && !w5set_verify(m, e, sizeof e); if (m) w5set_close(m); return ok; }
static int checker(const char *p) {                                    /* every image in the file: one, or those of its trailer */
    W5State st;
    memset(&st, 0, sizeof st);
    if (w5box_is(p) == 1 && w5box_state(p, &st, e, sizeof e)) return 0;
    int ok = 1;
    for (uint32_t k = 0; ok && k < (st.nseg ? st.nseg : 1); k++) {
        V5cFile *f = v5c_open(p, st.nseg ? st.seg[k].off : 0, st.nseg ? st.seg[k].len : 0, 2, e, sizeof e);
        ok = f && !v5c_verify(f, e, sizeof e);
        if (f) v5c_close(f);
    }
    free(st.seg);
    return ok;
}
static int refused(const char *p) {                                   /* by the reader and by the checker */
    char no[300];
    W5Many *m = w5set_open(p, 2, no, sizeof no); V5cFile *f = v5c_open(p, 0, 0, 2, no, sizeof no);
    const int ok = !m && !f;
    if (m) w5set_close(m);
    if (f) v5c_close(f);
    return ok;
}
static void fresh(const char *p, uint64_t n, const W5Stamp *s, uint8_t fec) {
    W5In in[2]; W5Write w = opts();
    rows = 0; t_more(n); t_two(in, want_id, want_x, rows);
    w.fec_pct = fec;
    OK(!(s ? w5_write_stamped(p, in, 2, &w, s, e, sizeof e) : w5_write(p, in, 2, &w, e, sizeof e)), "write %llu rows", (unsigned long long)n);
}

static int file_is(const char *p, const uint8_t *b, uint64_t n) { uint64_t m; uint8_t *c = t_get(p, &m); const int ok = m == n && !memcmp(b, c, n); free(c); return ok; }

/* ================================================================ the header */

static void t_header(void) {
    char a[600], p[600];
    W5Stamp s, bad;
    uint64_t n;
    name_of(a, "plain.vcol"); name_of(p, "part.vcol");
    stamp_new(&s, VCOL_KIND_IMAGE);
    fresh(a, 1000, NULL, 0);
    uint8_t *b = t_get(a, &n);
    OK(good(a) && checker(a), "a normal file");
    OK(!b[50] && b[51] == (VCOL_S_NEW | VCOL_S_IDENT) && r64(b + VCOL_OFF_SIZE) == n && r64(b + VCOL_HDR_BLOCK + VCOL_B_LEN) == n, "the prefix of a normal file");
    free(b);
    fresh(p, 1000, &s, 0);
    b = t_get(p, &n);
    OK(good(p) && checker(p) && has(p, &s), "a partition file");
    OK(b[50] == VCOL_F_PARTITION && b[51] == (VCOL_S_NEW | VCOL_S_IDENT) && !memcmp(b + VCOL_OFF_PLACE, s.id, 32) && uid_keep(p) && !memcmp(b + VCOL_OFF_UID, uid_was, VCOL_UID_LEN) && r64(b + VCOL_HDR_BLOCK + VCOL_B_LEN) == n && !(r64(b + VCOL_HDR_BLOCK + VCOL_B_HLEN) % 8), "the places of its fields");
    for (uint32_t at = 50; at < VCOL_HDR_BLOCK; at++) {
        const uint8_t bit = (uint8_t)(1u << rnd() % 8);
        b[at] ^= bit; t_put(p, b, n);
        OK(refused(p), "byte %u is wrong", at);
        b[at] ^= bit;
    }
    t_put(p, b, n);
    OK(uid_other(p) && has(p, &s) && good(p) && checker(p), "a new uid touches nothing else");
    free(b);
    /* what cannot be a partition file */
    b = t_get(a, &n);
    W5In in[2]; W5Write w = opts();
    t_two(in, want_id, want_x, rows);
    bad = s; bad.id[3] ^= 1; OK(w5_write_stamped(a, in, 2, &w, &bad, e, sizeof e), "a damaged id is not written");
    stamp_new(&bad, VCOL_KIND_DB); OK(w5_write_stamped(a, in, 2, &w, &bad, e, sizeof e), "the id of a database file");
    OK(w5_append_stamped(a, in, 2, &w, NULL, 0, NULL, e, sizeof e), "an append to a file that is none");
    OK(file_is(a, b, n), "that file is as it was"); free(b);
    OK(vdb_init(p, NULL, e, sizeof e) == VU_E_UNSUPPORTED, "a partition file becomes no database");
    remove(a); remove(p);
}

/* ================================================================ changes keep salt and id */

static void t_changes(uint8_t fec) {
    char p[600];
    W5Stamp s;
    W5In in[2];
    W5Write w = opts();
    name_of(p, "change.vcol");
    stamp_new(&s, VCOL_KIND_IMAGE);
    fresh(p, 700, &s, fec);
    OK(uid_keep(p), "a uid");
    for (int k = 0; k < 40; k++) {                                    /* small ones: table/join.c makes larger segments of them */
        const uint64_t was = rows, n = 1 + rnd() % 30;
        t_more(n); t_two(in, want_id + was, want_x + was, n);
        OK(!w5_append_stamped(p, in, 2, &w, NULL, 0, NULL, e, sizeof e), "append %d", k);
        OK(has(p, &s) && uid_same(p), "after append %d", k);
    }
    OK(good(p), "after the appends");
    for (int k = 0; k < 6; k++) {
        const uint64_t at = rnd() % (rows - 20), n = 1 + rnd() % 20;
        if (k & 1) {
            OK(!w5_delete(p, at, n, &w, e, sizeof e), "delete");
            memmove(want_id + at, want_id + at + n, (rows - at - n) * 8); memmove(want_x + at, want_x + at + n, (rows - at - n) * 8); rows -= n;
        } else {
            for (uint64_t z = 0; z < n; z++) { want_id[at + z] = (int64_t)(rnd() % 999); want_x[at + z] = 0.5 * (double)z; }
            t_two(in, want_id + at, want_x + at, n);
            OK(!w5_update(p, at, in, 2, &w, e, sizeof e), "update");
        }
        OK(has(p, &s) && uid_same(p) && good(p), "after change %d", k);
    }
    OK(!w5_compact(p, &w, e, sizeof e) && has(p, &s) && uid_same(p) && good(p) && checker(p), "after a fold");
    if (w5_fec_pct(p)) { uint32_t n = 9; OK(!w5_fec_verify(p, &n, e, sizeof e) && !n, "its error correction fits"); }
    t_two(in, want_id, want_x, rows);
    OK(!w5_write(p, in, 2, &w, e, sizeof e) && good(p) && !has(p, &s), "w5_write makes a new, normal file");
    remove(p);
}

/* ================================================================ error correction */

static void t_repair(uint64_t many) {
    char p[600];
    W5Stamp s;
    uint64_t n;
    uint32_t bad = 9;
    name_of(p, "fec.vcol");
    stamp_new(&s, VCOL_KIND_IMAGE);
    fresh(p, many, &s, 40);
    OK(!w5_fec_verify(p, &bad, e, sizeof e) && !bad && good(p), "new");
    bad = 9;
    OK(uid_keep(p) && uid_other(p) && !w5_fec_verify(p, &bad, e, sizeof e) && !bad && good(p), "a new uid is no damage");
    uint8_t *b = t_get(p, &n);
    const uint64_t end = t_end(p);
    const uint64_t at[] = {0, 50, 55, 90, 119, 130, 300, end / 2, end - 1};
    for (size_t k = 0; k < sizeof at / sizeof *at; k++) {
        const uint8_t x = (uint8_t)(b[at[k]] ^ 0x41);
        poke(p, at[k], &x, 1);
        OK(!w5_fec_repair(p, 1, &bad, e, sizeof e) && bad, "repair of byte %llu", (unsigned long long)at[k]);
        uint64_t m; uint8_t *c = t_get(p, &m);
        OK(m == n && !memcmp(b, c, n), "byte %llu: the file is as it was, with the new uid", (unsigned long long)at[k]);
        t_put(p, b, n); free(c);
    }
    free(b); remove(p);
}
/* a block whose own checksum is right and whose numbers are not those of the file: nothing may be read or written by them */
static void t_forged(uint64_t many) {
    char p[600];
    uint64_t n;
    name_of(p, "forged.vcol");
    fresh(p, many, NULL, 20);
    uint8_t *b = t_get(p, &n);
    const uint64_t start = r64(b + n - FEC5_FOOTER + 8), body = n - FEC5_FOOTER - start, dir1 = start + FEC5_HDR;
    const struct { uint64_t at; int w; int64_t by; const char *what; } t[] = {
        {start + 6, 2, -1, "fewer shards in a stripe"}, {start + 6, 2, 60000, "60,000 shards in a stripe"}, {start + 12, 4, 8, "larger shards"}, {start + 12, 4, -8, "smaller shards"},
        {start + 24, 4, 1, "one stripe more"}, {start + 24, 4, -1, "one stripe less"}, {dir1, 2, 1, "a shard more in the first stripe"}, {dir1, 2, -1, "a shard less in it"},
        {dir1 + 4, 4, 1, "a byte more in it"}, {dir1 + 4, 4, 0x7FFFFFF0, "2 GB in it"}, {dir1 + 4, 4, -1, "a byte less in it"},
    };
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) {
        uint8_t *c = (uint8_t *)malloc(n);
        memcpy(c, b, n);
        uint64_t v = 0;
        for (int z = 0; z < t[k].w; z++) v |= (uint64_t)c[t[k].at + (uint64_t)z] << 8 * z;
        v += (uint64_t)t[k].by;
        for (int z = 0; z < t[k].w; z++) c[t[k].at + (uint64_t)z] = (uint8_t)(v >> 8 * z);
        v9_sha256(c + start, body, c + n - FEC5_FOOTER + 32);
        t_put(p, c, n);
        uint32_t bad = 0;
        OK(w5_fec_verify(p, &bad, e, sizeof e), "verify: %s", t[k].what);
        OK(w5_fec_repair(p, 1, &bad, e, sizeof e), "repair: %s", t[k].what);
        uint64_t m; uint8_t *d = t_get(p, &m);
        OK(m == n && !memcmp(c, d, n), "nothing was written: %s", t[k].what);
        free(c); free(d);
    }
    free(b); remove(p);
}

/* ================================================================ signatures */

static void t_signed(void) {
    char p[600], k1[600], k2[600], fp[65], got[65];
    W5Stamp s;
    W5In in[2];
    W5Write w = opts();
    name_of(p, "signed.vcol"); name_of(k1, "key"); name_of(k2, "key.pub");
    stamp_new(&s, VCOL_KIND_IMAGE);
    rows = 0; t_more(500); t_two(in, want_id, want_x, rows);
    w5_write_defaults(&w); w.safe = 1;
    OK(!w5_write_stamped(p, in, 2, &w, &s, e, sizeof e), "a safe partition file");
    OK(!w5_keygen(k1, k2, NULL, fp, e, sizeof e) && !w5_sign_inside(p, k1, NULL, "a", NULL, 3, got, e, sizeof e), "signed");
    const char *keys[1] = {k2};
    W5SafeOpt o = {.keys = keys, .nkeys = 1};
    for (int k = 0; k < 4; k++) {
        W5Many *m = w5set_open_safe(p, &o, got, e, sizeof e);
        OK(m && !strcmp(fp, got) && shows(m) && has(p, &s), "opened with the key, %d", k);
        if (m) w5set_close(m);
        OK(uid_keep(p) && !id_give(p, p, 1, e, sizeof e) && uid_same(p), "what is signed keeps its uid");
    }
    PtnId d;
    OK(!ptn_id_get(s.id, &d, e, sizeof e), "its id");
    d.number++;
    OK(!ptn_id_put(&d, s.id, e, sizeof e), "another id, a good one");
    poke(p, VCOL_OFF_PLACE, s.id, 32);
    W5Many *m = w5set_open_safe(p, &o, got, e, sizeof e);
    OK(!m, "the id is signed");
    if (m) w5set_close(m);
    remove(p); remove(k1); remove(k2);
}

/* ================================================================ database files */

static int t_run(Vdb *d, const char *sql) { VdbResult *r = NULL; const int rc = vdb_exec(d, sql, NULL, 0, NULL, &r, e, sizeof e); if (r) vdb_result_free(r); return rc; }
static void t_db(void) {
    char p[600], q[600];
    W5Stamp s, bad;
    Vdb *d = NULL;
    name_of(p, "db.vcol"); name_of(q, "db2.vcol");
    stamp_new(&s, VCOL_KIND_DB); stamp_new(&bad, VCOL_KIND_IMAGE);
    OK(vdb_init_stamped(p, "main", &bad, e, sizeof e) == VU_E_ARG, "the id of a plain file");
    OK(!vdb_init_stamped(p, "main", &s, e, sizeof e) && has(p, &s), "a new one");
    OK(vdb_init_stamped(p, "main", &s, e, sizeof e) == VU_E_EXISTS, "it is there");
    if (vdb_open(p, NULL, &d, e, sizeof e)) { OK(0, "open"); return; }
    OK(!t_run(d, "CREATE TABLE t (a INTEGER, b TEXT)"), "a table");
    for (int k = 0; k < 12; k++) { char c[100]; snprintf(c, sizeof c, "INSERT INTO t VALUES (%d, 'row %d')", k, k); OK(!t_run(d, c), "a row"); }
    OK(!t_run(d, "UPDATE t SET b = 'x' WHERE a < 4") && !t_run(d, "DELETE FROM t WHERE a = 7") && has(p, &s), "changes");
    OK(!vdb_vacuum(d, NULL, e, sizeof e) && has(p, &s), "vacuum in place");
    OK(!vdb_vacuum(d, q, e, sizeof e) && has(p, &s) && !has(q, &s) && vdb_is(q) == 1, "vacuum into another file: that is no partition file");
    OK(!vdb_close(d, e, sizeof e) && vdb_is(p) == 1 && has(p, &s), "closed");
    OK(v5c_db_verify(p, e, sizeof e) >= 1 && v5c_db_verify(q, e, sizeof e) >= 1, "the checker");
    W5Many *m = w5set_open_table(p, "main", "t", 2, e, sizeof e);
    OK(m && w5set_rows(m) == 11, "its rows");
    if (m) w5set_close(m);
    remove(p); remove(q);
}

/* ================================================================ checkpoints */

static void t_checkpoint(int stamped) {
    char p[600];
    W5Stamp s;
    uint64_t n;
    Vck k;
    name_of(p, "ckpt.vcol");
    stamp_new(&s, VCOL_KIND_IMAGE);
    fresh(p, 3000, stamped ? &s : NULL, 20);
    uint8_t *b = t_get(p, &n);
    const uint64_t end = t_end(p);
    OK(!vck_begin(p, VCK_APPEND, NULL, NULL, 0, e, sizeof e) && vck_read(p, &k, e, sizeof e) == VCK_GOOD, "a record");
    OK(k.was.end == end && k.was.size == n && k.kept == n - end && !memcmp(k.prefix, b, VCOL_HDR_PREFIX_LEN), "what it says");
    /* the append cut the repair bytes off and died */
    uint8_t *c = (uint8_t *)malloc(n);
    memcpy(c, b, n);
    c[VCOL_OFF_STATE] |= VCOL_S_GROWS;
    memset(c + VCOL_OFF_SIZE, 0, 24); memset(c + VCOL_OFF_META_SHA, 0, 64); memset(c + VCOL_OFF_HDR_ECC, 0, 48);
    t_put(p, c, end);
    OK(!vck_put_back(p, &k, e, sizeof e), "put back");
    uint64_t m; uint8_t *d = t_get(p, &m);
    OK(m == n && !memcmp(b, d, n), "the file is as it was, salt and id too");
    Vck none;
    OK(!vck_done(p, e, sizeof e) && vck_read(p, &none, e, sizeof e) == VCK_NONE && good(p), "the record is gone");
    vck_free(&k); free(b); free(c); free(d); remove(p);
}

/* ================================================================ a set */

static int set_shows(VptSet *s, uint32_t table) {
    VptRead r;
    memset(&r, 0, sizeof r);
    if (vpt_read_ids(s, table, NULL, 0, 0, rows, 2, &r, e, sizeof e)) return 0;
    uint8_t *seen = (uint8_t *)calloc(rows + 1, 1);
    uint64_t n = 0;
    int ok = 1;
    for (uint64_t k = 0; k < r.n; k++)
        for (uint32_t c = 0; c < r.piece[k].nc; c++)
            for (uint64_t z = 0; z < r.piece[k].n && ok; z++) {
                const VptPiece *q = &r.piece[k];
                const uint64_t id = q->ids ? q->ids[z] : q->first_id + z;
                if (id >= rows || q->which[c] > 1 || seen[id] & 1 << q->which[c]) { ok = 0; break; }
                seen[id] |= (uint8_t)(1 << q->which[c]); n++;
                ok = !memcmp(q->v[c].data + z * 8, q->which[c] ? (const void *)&want_x[id] : (const void *)&want_id[id], 8);
            }
    free(seen); vpt_read_free(&r);
    return ok && n == 2 * rows;
}
static void t_set(int how, int db) {
    char lku[600], again[600], where[400];
    VptSet *s = NULL;
    uint32_t table = 0;
    W5In in[2];
    const W5Write w = opts();
    static uint32_t owner[ROWS_MOST];
    snprintf(where, sizeof where, "%.300s/partset-set-%d-%d-%llu", dir, how, db, (unsigned long long)rnd());
    if (v9_mkdir(where)) { printf("%s cannot be made\n", where); exit(2); }
    snprintf(lku, sizeof lku, "%s/a.ptn.lku", where); snprintf(again, sizeof again, "%s/b.ptn.lku", where);
    rows = 0; t_more(5000); t_two(in, want_id, want_x, rows);
    for (uint64_t k = 0; k < rows; k++) owner[k] = (uint32_t)(rnd() % 4);
    VptCut cut;
    memset(&cut, 0, sizeof cut);
    cut.rows = how; cut.cut = -1; cut.rows_per_file = 1300; cut.files = 4; cut.owner = owner; cut.db = db; cut.seed = 5;
    if (vpt_create(lku, NULL, &s, e, sizeof e)) { OK(0, "create"); return; }
    OK(!vpt_write_table(s, "t", in, 2, &cut, &w, &table, e, sizeof e), "write, cut %d", how);
    OK(vpt_files(s) >= 4 && set_shows(s, table), "read, cut %d, database %d", how, db);
    for (uint64_t f = 0; f < vpt_files(s); f++) {
        uint8_t a[VCOL_STAMP_LEN]; uint64_t nf = 0;
        const char *p = vpt_file_path(s, f); const PlkFile *r = vpt_frows(s, &nf);
        OK(p && stamp_of(p, a) == 1 && vpt_file_state(s, f) == VPT_F_GOOD, "file %llu is a partition file", (unsigned long long)f);
        OK(p && !uid_same(p) && uid_keep(p) && f < nf && !memcmp(r[f].uid, uid_was, VCOL_UID_LEN), "the lookup file knows its uid");
    }
    vpt_close(s); s = NULL;
    const VptOpen o = {VPT_WRITE, 0};
    if (vpt_open(lku, &o, &s, e, sizeof e)) { OK(0, "open again"); return; }
    OK(!vpt_warning(s, 0) && set_shows(s, table), "opened again: %s", vpt_warning(s, 0) ? vpt_warning(s, 0) : "");
    if (how != VPT_ROWS_MAP && how != VPT_ROWS_SHUFFLED) {
        const uint64_t was = rows;
        t_more(900); t_two(in, want_id + was, want_x + was, 900);
        OK(!vpt_append(s, table, in, 2, &w, e, sizeof e) && set_shows(s, table), "append");
    }
    for (int k = 0; k < 9; k++) want_id[100 + k] = -k;
    t_two(in, want_id + 100, want_x + 100, 9);
    OK(!vpt_update(s, table, 100, in, 1, &w, e, sizeof e) && set_shows(s, table), "update");
    {                                                                 /* somebody copies a file of the set: the copy keeps the uid until the next writer sees it */
        char from[700], to[720], *cp = NULL; uint64_t cur = 0;
        snprintf(from, sizeof from, "%s", vpt_file_path(s, 0)); snprintf(to, sizeof to, "%.600s.copy.vcol", from); vpt_close(s); s = NULL;
        OK(uid_keep(from) && !vu_copy(from, to, VU_CREATE, e, sizeof e) && uid_same(to), "a copy of a file of the set: %s", e);
        OK(!vpt_open(lku, &o, &s, e, sizeof e) && set_shows(s, table) && vpt_copy(s, 0, (const char **)&cp, &cur) == 1 && cur == 0 && uid_same(from) && !uid_same(to), "it becomes a file of its own");
        if (!s) return;
        vpt_close(s); s = NULL; v9_unlink(to);
    }
    /* the lookup file is lost */
    remove(lku);
    OK(!vpt_rebuild(again, NULL, e, sizeof e), "made again from the files");
    if (!vpt_open(again, NULL, &s, e, sizeof e)) { const int64_t t = vpt_table(s, "t"); OK(t >= 0 && set_shows(s, (uint32_t)t), "read after that"); vpt_close(s); } else OK(0, "open the new one");
}

/* ================================================================ rescue files */

static uint64_t t_plus(const char *p, uint64_t n) {                   /* n rows more. -> the size of the file */
    W5In in[2]; const W5Write w = opts(); V9Stat st;
    const uint64_t was = rows;
    t_more(n); t_two(in, want_id + was, want_x + was, n);
    OK(!w5_append(p, in, 2, &w, NULL, e, sizeof e), "append %llu rows", (unsigned long long)n);
    return v9_stat(p, &st) ? 0 : (uint64_t)st.st_size;
}
static void t_rescue(void) {
    char p[600], part[700];
    uint64_t n, m;
    VrcReport r;
    VrcImage *im = NULL;
    uint32_t k = 0;
    char *saved = NULL;
    name_of(p, "rescue.vcol");
    snprintf(part, sizeof part, "%s.rescue-1.vcol.part", p); remove(part);
    fresh(p, 3000, NULL, 0);
    t_plus(p, 50);
    uint8_t *b = t_get(p, &n);
    t_plus(p, 30);
    uint8_t *c = t_get(p, &m);
    rows -= 30;
    OK(m > n + 100 && !memcmp(b, c, n), "an append leaves what is there");
    /* a writer died before its last bytes */
    t_put(p, c, m - 40);
    OK(!vrc_look(p, 0, &r, e, sizeof e) && r.left & VRC_TAIL && file_is(p, c, m - 40), "looking says so and writes nothing");
    vrc_free(&r);
    OK(!vrc_fix(p, 0, &r, e, sizeof e) && !r.left && r.end == n && r.rescue && !strcmp(r.rescue, part), "saved, then cut off: %s", r.what);
    vrc_free(&r);
    OK(file_is(p, b, n) && good(p), "the state before");
    OK(!vrc_images(part, &im, &k, e, sizeof e) && k == 1 && im[0].rows == 30 && im[0].cols == 2 && !im[0].change, "one image with 30 rows in it: %u", k);
    free(im);
    OK(!vrc_add_rows(part, 0, p, e, sizeof e), "its rows");
    rows += 30;
    OK(good(p) && checker(p), "are in the file again");
    OK(vrc_add_rows(part, 1, p, e, sizeof e) == VU_E_NOTFOUND && good(p), "there is no second image");
    uint64_t q; uint8_t *d = t_get(part, &q);
    d[q / 2] ^= 1; t_put(part, d, q);
    OK(vrc_images(part, &im, &k, e, sizeof e) == VU_E_CORRUPT, "a damaged rescue file");
    free(im); free(d); remove(part);
    /* the next writer does the same by itself */
    t_put(p, c, m - 40); rows -= 30;
    t_plus(p, 7);
    OK(good(p) && !remove(part), "a writer after it: its rows are there, the rest was saved");
    /* nothing in it: nothing to save */
    uint8_t *z = (uint8_t *)calloc(n + 4096, 1);
    memcpy(z, b, n); t_put(p, z, n + 4096); rows -= 7;
    OK(!vrc_fix(p, 0, &r, e, sizeof e) && !r.left && !r.rescue && file_is(p, b, n), "zeros at the end");
    vrc_free(&r); free(z);
    /* the last change is taken back */
    t_plus(p, 30); rows -= 30;
    OK(!vrc_undo(p, &saved, e, sizeof e) && saved && file_is(p, b, n) && good(p), "undo");
    if (saved) OK(!vrc_images(saved, &im, &k, e, sizeof e) && k == 1 && im[0].rows == 30 && !remove(saved), "what it wrote");
    free(im); free(saved);
    /* a finished state that is damaged is no reason to cut anything off */
    d = (uint8_t *)malloc(n); memcpy(d, b, n); d[n - 40] ^= 1; t_put(p, d, n);
    OK(!vrc_fix(p, 1, &r, e, sizeof e) && r.left & VRC_DAMAGED && file_is(p, d, n) && v9_unlink(part), "damage: nothing is written");
    vrc_free(&r); free(d); free(b); free(c); remove(p);
}

/* ================================================================ old values leave the file */

static void t_noise(uint64_t from, uint64_t n) { for (uint64_t k = from; k < from + n; k++) want_id[k] = (int64_t)rnd(); }      /* nothing makes them smaller: they stand in the file as they are */
static int t_inside(const char *p, const void *what, uint64_t w) {
    uint64_t n; uint8_t *b = t_get(p, &n); int yes = 0;
    for (uint64_t k = 0; k + w <= n && !yes; k++) yes = !memcmp(b + k, what, w);
    free(b);
    return yes;
}
#define T_HOLDS(p, v) t_inside(p, &(v), 7)
static void noisy(const char *p, uint64_t n, uint8_t fec) {
    W5In in[2]; W5Write w = opts();
    rows = 0; t_more(n); t_noise(0, n); t_two(in, want_id, want_x, rows);
    w.fec_pct = fec;
    OK(!w5_write(p, in, 2, &w, e, sizeof e), "write");
}
static int64_t t_set1(const char *p, uint64_t at, const W5Write *w) {  /* another id in row at. -> the one before */
    W5In in[2];
    const int64_t was = want_id[at];
    want_id[at] = (int64_t)rnd(); t_two(in, want_id + at, want_x + at, 1);
    OK(!w5_update(p, at, in, 1, w, e, sizeof e), "update of row %llu", (unsigned long long)at);
    return was;
}
/* what the clean-up takes for the same text of a tree or graph */
static int fields_alike(const char *a, const char *b) {
    ClnSum x = {0, 0}, y = {0, 0};
    cln_fields(&x, (const uint8_t *)a, strlen(a)); cln_fields(&y, (const uint8_t *)b, strlen(b));
    return x.a == y.a && x.b == y.b;
}
static void t_fields(void) {
    static const char *const same[][2] = {{"{\"\1id\":1,\2\"b\":2}", "{\2\"b\":2,\"\1id\":1}"}, {"[{\2\"b\":[1,2],\2\"a\":{\"x\":null}}]", "[{\2\"a\":{\"x\":null},\2\"b\":[1,2]}]"}, {"[]", "[]"}, {"", ""}},
        *const other[][2] = {{"{\2\"a\":1}", "{\2\"a\":2}"}, {"{\2\"a\":1}", "{\2\"b\":1}"}, {"{\2\"id\":1}", "{\"\1id\":1}"}, {"[1,2]", "[2,1]"}, {"[null]", "[]"}, {"{}", "[]"}, {"{\"a\":\"null\"}", "{\"a\":null}"}, {"{\"a\":{\"b\":1}}", "{\"b\":{\"a\":1}}"},
                             {"{\"a\":1,\"b\":2}", "{\"b\":2,\"a\":1}"}, {"{\"a\":1,\"b\":null}", "{\"a\":1}"}, {"[[1],2]", "[1,[2]]"}, {"{\2\"a\":\"x\\\"}\"}", "{\2\"a\":\"x\\\"\"}"}, {"{\2\"a\":1,\2\"b\":2}", "{\2\"a\":2,\2\"b\":1}"},
                             {"\"\"", "\"a\""}, {"[{\2\"a\":1},{\2\"b\":1}]", "[{\2\"a\":1,\2\"b\":1},{}]"}};
    for (size_t k = 0; k < sizeof same / sizeof *same; k++) OK(fields_alike(same[k][0], same[k][1]), "%s is %s", same[k][0], same[k][1]);
    for (size_t k = 0; k < sizeof other / sizeof *other; k++) OK(!fields_alike(other[k][0], other[k][1]), "%s is not %s", other[k][0], other[k][1]);
    enum { DEEP = 100000 };                                           /* deeper than any stack of calls */
    char *d = (char *)malloc(2 * DEEP + 2), *c;
    memset(d, '[', DEEP); d[DEEP] = '1'; memset(d + DEEP + 1, ']', DEEP); d[2 * DEEP + 1] = 0;
    c = strdup(d); OK(fields_alike(d, c), "a deep one"); c[DEEP] = '2'; OK(!fields_alike(d, c), "and another");
    free(d); free(c);
}
static void t_clean(uint8_t fec) {
    char p[600], q[600], next[700];
    W5Write w = opts();
    name_of(p, "clean.vcol"); name_of(q, "clean-copy.vcol");
    noisy(p, 20000, fec);
    int64_t old = t_set1(p, 17, &w);
    OK(good(p) && T_HOLDS(p, old) && cln_waits(p, e, sizeof e) == 1, "hidden, but still there");
    OK(!vu_copy(p, q, VU_CREATE, e, sizeof e) && !T_HOLDS(q, old) && good(q) && cln_waits(q, e, sizeof e) == 0, "a copy does not have it");
    OK(!cln_file(p, e, sizeof e) && !T_HOLDS(p, old) && good(p) && checker(p) && cln_waits(p, e, sizeof e) == 0, "gone");
    if (fec) { uint32_t bad = 9; OK(w5_fec_pct(p) == fec && !w5_fec_verify(p, &bad, e, sizeof e) && !bad, "its error correction fits"); }
    w.purge = W5_PURGE_NOW; old = t_set1(p, 18, &w); w.purge = W5_PURGE_AUTO;
    OK(!T_HOLDS(p, old) && good(p), "at once");
    /* a rewrite that died: the new file is only a copy */
    snprintf(next, sizeof next, "%s.new-0123456789abcdef", p);
    OK(!vck_begin(p, VCK_REWRITE, next, NULL, 0, e, sizeof e), "a record");
    t_put(next, (const uint8_t *)"half", 4);
    old = t_set1(p, 19, &w);
    Vck k; V9Stat st;
    OK(vck_read(p, &k, e, sizeof e) == VCK_NONE, "the next writer removes the record"); vck_free(&k); OK(v9_stat(next, &st), "and the new file"); OK(good(p), "it is whole");
    /* one that is damaged keeps everything */
    uint64_t n; uint8_t *b = t_get(p, &n);
    if (!fec) {
        uint8_t *c = (uint8_t *)malloc(n);
        memcpy(c, b, n); c[n / 3] ^= 1; t_put(p, c, n);
        OK(cln_file(p, e, sizeof e) == VU_E_CORRUPT && file_is(p, c, n), "a damaged file is not cleaned");
        free(c); t_put(p, b, n);
    }
    free(b);
    OK(!cln_before(p, e, sizeof e) && !T_HOLDS(p, old) && good(p), "before it is given away");
    remove(p); remove(q);
}

/* ================================================================ kept for some days */

static uint32_t versions_of(const char *p, int64_t *until) { W5VersionInfo *v = NULL; uint32_t n = 0; if (w5_versions(p, &v, &n, e, sizeof e)) return 99; if (until) *until = n ? v[0].until : 0; w5_versions_free(v, n); return n; }
static int row_at(const char *p, uint64_t version, uint64_t row, int64_t want) {
    char no[300]; W5Val v;
    W5Many *m = w5set_open_at(p, 2, version, no, sizeof no);
    if (!m) return -1;
    const int got = !w5set_values(m, 0, row, 1, &v, no, sizeof no), ok = got && *(const int64_t *)(const void *)v.data == want;
    if (got) w5v_free(&v);
    w5set_close(m);
    return ok;
}
static void t_days(int fold_first) {
    char p[600];
    const int64_t day = 86400000;
    W5Write w = opts(), plain = opts(), kept = opts();
    int64_t until = 0;
    name_of(p, "days.vcol");
    noisy(p, 20000, 0);
    w.keep_days = 5; kept.versioned = 1;
    const int64_t a = t_set1(p, 17, &w);
    OK(versions_of(p, &until) == 1 && until > wall_ms() + 4 * day && until <= wall_ms() + 5 * day, "a version that ends");
    OK(row_at(p, 1, 17, a) == 1 && good(p) && !cln_waits(p, e, sizeof e), "it can be read, and nothing waits");
    if (fold_first) { OK(!w5_compact(p, &plain, e, sizeof e) && versions_of(p, &until) == 1 && until && row_at(p, 1, 17, a) == 1, "a fold keeps it, and its end"); }
    const int64_t b = t_set1(p, 18, &kept);
    ov_now = wall_ms() + 6 * day;
    OK(versions_of(p, &until) == 1 && !until && row_at(p, 1, 17, a) < 0 && row_at(p, 2, 18, b) == 1, "after 6 days only the other one is there");
    OK(w5_restore(p, 1, NULL, &plain, e, sizeof e), "it cannot be restored");
    OK(cln_waits(p, e, sizeof e) == 1 && !cln_file(p, e, sizeof e) && !T_HOLDS(p, a), "its value leaves the file");
    ov_now = 0;
    OK(good(p), "whole"); OK(row_at(p, 2, 18, b) == 1, "row of the other one"); OK(!cln_waits(p, e, sizeof e), "that of the other one stays");
    /* behind a version that does not end it stays: the older one is read through it */
    const int64_t c = t_set1(p, 19, &w);
    ov_now = wall_ms() + 6 * day;
    OK(!cln_waits(p, e, sizeof e) && row_at(p, 3, 19, c) == 1, "behind one that stays");
    OK(!w5_versions_drop(p, 3, &plain, e, sizeof e) && !versions_of(p, NULL) && !T_HOLDS(p, c), "with that one it goes too");
    ov_now = 0;
    OK(good(p), "the table");
    t_plus(p, 5);
    W5In in[2];
    const uint64_t was = rows;
    t_more(5); t_two(in, want_id + was, want_x + was, 5);
    OK(!w5_append(p, in, 2, &w, NULL, e, sizeof e) && !versions_of(p, NULL) && good(p), "new rows alone make no version");
    remove(p);
}
static void t_days_db(void) {
    char p[600];
    Vdb *d = NULL;
    const VdbOpt o = {.create = 1, .keep_days = 5, .idle_ms = UINT32_MAX};
    name_of(p, "days-db.vcol");
    if (vdb_open(p, &o, &d, e, sizeof e)) { OK(0, "open"); return; }
    OK(!t_run(d, "CREATE TABLE t (a INTEGER, b TEXT)") && !t_run(d, "INSERT INTO t VALUES (1, 'first-qzkw81'), (2, 'second-vjxm47'), (3, 'third')"), "a table");
    OK(!t_run(d, "UPDATE t SET b = 'new' WHERE a = 1") && !t_run(d, "DELETE FROM t WHERE a = 2"), "changes");
    char *a = vdb_address(p, "main", "t");
    int64_t until = 0;
    OK(versions_of(a, &until) == 2 && until > wall_ms(), "two versions that end");
    W5Many *m = w5set_open_at(a, 2, 1, e, sizeof e);
    OK(m && w5set_rows(m) == 3, "as it was");
    if (m) w5set_close(m);
    OK(!t_run(d, "CREATE TABLE u (a INTEGER, b TEXT)") && !t_run(d, "INSERT INTO u VALUES (1, 'zero-wkpq93'), (2, 'more-hjxt28')") && !t_run(d, "DELETE FROM u"), "all rows go");
    char *u = vdb_address(p, "main", "u");
    m = w5set_open_at(u, 2, 1, e, sizeof e);
    OK(versions_of(u, &until) == 1 && until > wall_ms() && vdb_rows(d, "u", e, sizeof e) == 0 && m && w5set_rows(m) == 2, "all rows are kept");
    if (m) w5set_close(m);
    OK(!vdb_vacuum(d, NULL, e, sizeof e) && versions_of(u, NULL) == 1, "a vacuum keeps them");
    m = NULL;
    OK(!vdb_vacuum(d, NULL, e, sizeof e) && versions_of(a, NULL) == 2, "vacuum keeps them");
    ov_now = wall_ms() + (int64_t)6 * 86400000;
    OK(!versions_of(a, NULL) && !versions_of(u, NULL) && !vdb_vacuum(d, NULL, e, sizeof e), "over");
    ov_now = 0;
    OK(!vdb_close(d, e, sizeof e) && !versions_of(a, NULL) && !t_inside(p, "qzkw81", 6) && !t_inside(p, "vjxm47", 6) && !t_inside(p, "wkpq93", 6) && !t_inside(p, "hjxt28", 6), "gone");
    { d = NULL; const VdbOpt again = {.idle_ms = UINT32_MAX}; OK(!vdb_open(p, &again, &d, e, sizeof e) && vdb_rows(d, "u", e, sizeof e) == 0 && !t_run(d, "INSERT INTO u VALUES (3, 'x')") && !vdb_close(d, e, sizeof e), "a table without rows, with its columns"); }
    free(u);
    m = w5set_open_table(p, "main", "t", 2, e, sizeof e);
    OK(m && w5set_rows(m) == 2, "the table");
    if (m) w5set_close(m);
    free(a); remove(p);
}

/* a plain file that loses all its rows, and keeps them for some days */
static void t_days_all(void) {
    char p[600];
    const int64_t day = 86400000;
    W5Write w = opts(), plain = opts();
    int64_t until = 0;
    name_of(p, "days-all.vcol");
    noisy(p, 3000, 0);
    const int64_t gone = t_set1(p, 11, &plain);                       /* not kept: it must not stay because of the others */
    const int64_t there = want_id[5];
    OK(w5_delete(p, 0, rows, &plain, e, sizeof e), "without keeping them a file has a row");
    w.keep_days = 5;
    OK(!w5_delete(p, 0, rows, &w, e, sizeof e), "all rows: %s", e);
    OK(!T_HOLDS(p, gone) && T_HOLDS(p, there) && !cln_waits(p, e, sizeof e), "what was to go is gone, the others are there");
    OK(versions_of(p, &until) == 1 && until > wall_ms() + 4 * day && row_at(p, 1, 5, there) == 1, "as it was");
    OK(!w5_compact(p, &plain, e, sizeof e) && versions_of(p, NULL) == 1 && row_at(p, 1, 5, there) == 1, "a fold keeps them");
    OK(!w5_restore(p, 1, NULL, &w, e, sizeof e) && good(p), "restored: %s", e);
    OK(!w5_delete(p, 0, rows, &w, e, sizeof e), "again");
    ov_now = wall_ms() + 6 * day;
    OK(cln_waits(p, e, sizeof e) == 1 && !cln_file(p, e, sizeof e), "over: %s", e);
    OK(!T_HOLDS(p, there) && !versions_of(p, NULL) && !cln_waits(p, e, sizeof e), "nothing is left");
    ov_now = 0;
    W5Many *m = w5set_open(p, 2, e, sizeof e);
    OK(m && !w5set_rows(m) && w5set_ncols(m) == 2, "a file without rows, with its columns: %s", e);
    w5set_close(m);
    W5In in[2];
    t_two(in, want_id, want_x, rows);
    OK(!w5_append(p, in, 2, &plain, NULL, e, sizeof e) && good(p), "rows come again: %s", e);
    remove(p);
}

/* ================================================================ old values in a set */

static int64_t set_change(VptSet *s, uint32_t table, uint64_t id, const W5Write *w) {
    W5In in[2];
    const int64_t was = want_id[id];
    want_id[id] = (int64_t)rnd(); t_two(in, want_id + id, want_x + id, 1);
    OK(!vpt_update(s, table, id, in, 1, w, e, sizeof e), "update of row %llu", (unsigned long long)id);
    return was;
}
static uint64_t set_where(const VptSet *s, int64_t v) { for (uint64_t f = 0; f < vpt_files(s); f++) { const char *p = vpt_file_path(s, f); if (p && T_HOLDS(p, v)) return f; } return UINT64_MAX; }
static void t_set_clean(int db) {
    char lku[600], where[400], file[700], next[720];
    VptSet *s = NULL;
    uint32_t table = 0;
    W5In in[2];
    W5Write w = opts();
    const VptOpen o = {VPT_WRITE, 0};
    snprintf(where, sizeof where, "%.300s/partset-old-%d-%llu", dir, db, (unsigned long long)rnd());
    if (v9_mkdir(where)) { printf("%s cannot be made\n", where); exit(2); }
    snprintf(lku, sizeof lku, "%s/a.ptn.lku", where);
    rows = 0; t_more(5000); t_noise(0, rows); t_two(in, want_id, want_x, rows);
    VptCut cut;
    memset(&cut, 0, sizeof cut);
    cut.rows = VPT_ROWS_EVEN; cut.cut = -1; cut.rows_per_file = 1300; cut.db = db;
    if (vpt_create(lku, NULL, &s, e, sizeof e)) { OK(0, "create"); return; }
    OK(!vpt_write_table(s, "t", in, 2, &cut, &w, &table, e, sizeof e), "write");
    int64_t old = set_change(s, table, 100, &w);
    const uint64_t f = set_where(s, old), other = set_where(s, want_id[4000]);
    OK(f != UINT64_MAX && other != UINT64_MAX && f != other && set_shows(s, table), "hidden, but still there");
    if (f == UINT64_MAX || other == UINT64_MAX || f == other) { vpt_close(s); return; }
    uint64_t n; uint8_t *b = t_get(vpt_file_path(s, other), &n);
    snprintf(file, sizeof file, "%s", vpt_file_path(s, f));
    snprintf(next, sizeof next, "%.*s.new.vcol", (int)strlen(file) - 5, file);
    OK(!vpt_clean(s, e, sizeof e) && set_where(s, old) == UINT64_MAX && set_shows(s, table), "cleaned");
    OK(!strcmp(vpt_file_path(s, f), file) && vpt_file_state(s, f) == VPT_F_GOOD && !vu_exists(next), "under its old name");
    OK(file_is(vpt_file_path(s, other), b, n), "a file without old values was not touched");
    w.purge = W5_PURGE_NOW; old = set_change(s, table, 101, &w); w.purge = W5_PURGE_AUTO;
    OK(set_where(s, old) == UINT64_MAX && set_shows(s, table), "at once");
    old = set_change(s, table, 102, &w);
    const uint64_t ids[3] = {5, 6, 1400};
    w.keep_days = 5;
    const uint64_t all = rows;
    uint64_t *whole = (uint64_t *)malloc(1300 * 8);
    for (uint64_t k = 0; k < 1300; k++) whole[k] = k;
    OK(vpt_delete(s, table, whole, 1300, &w, e, sizeof e) == VU_E_UNSUPPORTED && set_shows(s, table), "all rows of a file cannot be kept");
    free(whole);
    w.keep_days = 0;
    vpt_close(s); s = NULL;
    OK(!t_inside(file, &old, 7), "closing cleans too");
    /* a crash after the record: the file has its new name still */
    OK(!rename(file, next) && !vpt_open(lku, &o, &s, e, sizeof e), "open");
    if (!s) return;
    OK(vpt_file_state(s, f) == VPT_F_GOOD && !strcmp(vpt_file_path(s, f), file) && vu_exists(next) == 0 && set_shows(s, table), "it takes its old name");
    vpt_close(s); s = NULL; free(b);
    /* before it: the new file is only a copy */
    b = t_get(file, &n); t_put(next, b, n); free(b);
    OK(!vpt_open(lku, &o, &s, e, sizeof e), "open");
    if (!s) return;
    const char *cp; uint64_t cur;
    OK(!vu_exists(next) && !vpt_copy(s, 0, &cp, &cur) && set_shows(s, table), "it is removed, and no copy of the set");
    OK(!vpt_delete(s, table, ids, 3, &w, e, sizeof e), "delete");
    const int64_t gone[3] = {want_id[5], want_id[6], want_id[1400]};
    vpt_close(s); s = NULL;
    VptRead r;
    memset(&r, 0, sizeof r);
    if (vpt_open(lku, NULL, &s, e, sizeof e)) { OK(0, "open to read"); return; }
    uint64_t have = 0;
    OK(!vpt_warning(s, 0) && !vpt_read_ids(s, table, NULL, 0, 0, all, 2, &r, e, sizeof e), "read");
    for (uint64_t k = 0; k < r.n; k++) for (uint32_t c = 0; c < r.piece[k].nc; c++) if (!r.piece[k].which[c]) have += r.piece[k].n;
    vpt_read_free(&r);
    OK(have == all - 3, "%llu rows", (unsigned long long)have);
    for (int k = 0; k < 3; k++) OK(set_where(s, gone[k]) == UINT64_MAX, "a deleted value is still there");
    vpt_close(s); s = NULL;
    if (db) return;
    /* a change that did not reach the lookup file does not count, and is not lost */
    char part[720];
    W5Many *m = w5set_open(file, 2, e, sizeof e);
    const uint64_t in_file = m ? w5set_rows(m) : 0;
    if (m) w5set_close(m);
    t_two(in, want_id, want_x, 20);
    OK(!w5_append_stamped(file, in, 2, &w, NULL, 0, NULL, e, sizeof e) && !vpt_open(lku, &o, &s, e, sizeof e), "a file that went on");
    if (!s) return;
    snprintf(part, sizeof part, "%s.rescue-1.vcol.part", file);
    VrcImage *im = NULL; uint32_t ni = 0;
    OK(vpt_file_state(s, f) == VPT_F_GOOD && vpt_warning(s, 0) && !vrc_images(part, &im, &ni, e, sizeof e) && ni == 1 && im[0].rows == 20, "saved and cut off");
    free(im);
    vpt_close(s);
    m = w5set_open(file, 2, e, sizeof e);
    OK(m && w5set_rows(m) == in_file, "as the lookup file knows it");
    if (m) w5set_close(m);
}

/* sets by commands (utils/partitions/sets.h): every way to cut, then changes at random, against a list in memory */
static WJBuf said;
static char *slashes(const char *q) {                                /* a path of Windows in a JSON text: with / in it */
    char *o = v9_strdup(q);
#ifdef _WIN32
    for (char *p = o; *p; p++) if (*p == '\\' && p[1] != '"') *p = '/';
#endif
    return o;
}
static int ask(const char *format, ...) {
    static char q[60000]; va_list ap; va_start(ap, format); vsnprintf(q, sizeof q, format, ap); va_end(ap);
    said.n = 0; char *own = slashes(q); const int rc = vcol_partitions(own, strlen(own), &said, e, sizeof e); free(own); wjb_put(&said, "", 1); said.n--; return rc;
}
static int ask_tables(const char *format, ...) {
    static char q[60000]; va_list ap; va_start(ap, format); vsnprintf(q, sizeof q, format, ap); va_end(ap);
    said.n = 0; char *own = slashes(q); const int rc = vcol_tables(own, strlen(own), &said, e, sizeof e); free(own); wjb_put(&said, "", 1); said.n--; return rc;
}
static uint32_t rows_text(char *o, uint32_t n, uint64_t first, int whole, double *x, int *kind) {      /* [{..}, ..] -> its length */
    uint32_t at = 0;
    for (uint32_t k = 0; k < n; k++) {
        x[k] = (double)(int64_t)(rnd() % 4001) / 4 - 500; kind[k] = rnd() % 9 ? (int)(rnd() % 5) : -1; char t[20] = "null"; if (kind[k] >= 0) snprintf(t, sizeof t, "\"k%d\"", kind[k]);
        at += (uint32_t)(whole ? sprintf(o + at, "%s{\"id\":%llu,\"kind\":%s,\"x\":%.2f}", k ? "," : "[", (unsigned long long)(first + k), t, x[k]) : sprintf(o + at, "%s{\"x\":%.2f}", k ? "," : "[", x[k]));
    }
    o[at++] = ']'; o[at] = 0; return at;
}
static void t_commands(const char *split, const char *more) {
    enum { MOST = 1500 }; static double x[MOST]; static int kind[MOST]; static uint8_t live[MOST]; static char t[50000]; char lku[600], out[600], want[200]; uint64_t n = 300, left = n;
    name_of(lku, "commands.ptn.lku"); name_of(out, "commands-out.vcol"); rows_text(t, 300, 0, 1, x, kind); memset(live, 1, sizeof live);
    char mix[600]; name_of(mix, "commands-mix.vcol");
    if (split) OK(!ask("{\"do\":\"write\",\"path\":\"%s\",\"table\":\"t\",\"rows\":%s,\"split\":%s,\"limit_rows\":150%s}", lku, t, split, more), "write %s", split);
    else {                                                            /* a table between two others in one file */
        OK(!ask_tables("{\"do\":\"add\",\"path\":\"%s\",\"table\":\"first\",\"rows\":[{\"a\":1,\"kind\":\"k1\"},{\"a\":2,\"kind\":\"k2\"}]}", mix) && !ask_tables("{\"do\":\"add\",\"path\":\"%s\",\"table\":\"t\",\"rows\":%s}", mix, t)
           && !ask_tables("{\"do\":\"add\",\"path\":\"%s\",\"table\":\"last\",\"rows\":[{\"b\":\"k3\"}]}", mix), "a file with three tables");
        OK(!ask("{\"do\":\"pack\",\"path\":\"%s\",\"files\":[\"%s\"]%s}", lku, mix, more) && !strcmp((char *)said.p, "{\"tables\":[{\"name\":\"first\",\"id\":0,\"rows\":2},{\"name\":\"t\",\"id\":1,\"rows\":300},{\"name\":\"last\",\"id\":2,\"rows\":1}]}"), "pack: %s", (char *)said.p);
        v9_unlink(mix);
    }
    for (int step = 0; step < 40; step++) {
        const int w = (int)(rnd() % 4); const uint32_t m = 1 + (uint32_t)(rnd() % 30); uint64_t a = rnd() % n;
        if (w == 0 && n + m < MOST) {
            rows_text(t, m, n, 1, x + n, kind + n); snprintf(want, sizeof want, "{\"rows\":%u,\"first_id\":%llu}", m, (unsigned long long)n);
            OK(!ask("{\"do\":\"append\",\"path\":\"%s\",\"table\":\"t\",\"rows\":%s}", lku, t) && !strcmp((char *)said.p, want), "append: %s", (char *)said.p); n += m; left += m;
        } else if (w == 1) {
            uint32_t c = 0; while (c < m && a + c < n && live[a + c]) c++;
            if (!c) { rows_text(t, 1, 0, 0, (double[1]){0}, (int[1]){0}); OK(ask("{\"do\":\"update\",\"path\":\"%s\",\"table\":\"t\",\"start\":%llu,\"rows\":%s}", lku, (unsigned long long)a, t) == VU_E_NOTFOUND || *e, "a deleted row"); continue; }
            int none[30]; rows_text(t, c, 0, 0, x + a, none); OK(!ask("{\"do\":\"update\",\"path\":\"%s\",\"table\":\"t\",\"start\":%llu,\"rows\":%s}", lku, (unsigned long long)a, t), "update");
        } else if (w == 2) {
            uint32_t at = 0; uint64_t gone = 0;
            for (uint32_t k = 0; k < m; k++) { const uint64_t id = rnd() % n; at += (uint32_t)sprintf(t + at, "%s%llu", k ? "," : "", (unsigned long long)id); gone += live[id]; live[id] = 0; }
            left -= gone; snprintf(want, sizeof want, "{\"rows\":%llu}", (unsigned long long)gone); OK(!ask("{\"do\":\"delete\",\"path\":\"%s\",\"table\":\"t\",\"ids\":[%s]}", lku, t) && !strcmp((char *)said.p, want), "delete: %s, not %s", (char *)said.p, want);
        } else {                                                     /* rows by number, and by id in any order, some of them twice */
            const int by = (int)(rnd() % 2); uint64_t ids[30]; uint32_t c = 0, at = 0;
            uint64_t last = 0; if (by) for (uint32_t k = 0; k < m; k++) { const uint64_t id = last = k % 5 == 1 ? last : k % 5 == 2 && last + 2 < n ? last + 2 : rnd() % n; at += (uint32_t)sprintf(t + at, "%s%llu", k ? "," : "", (unsigned long long)id); if (live[id]) ids[c++] = id; }
            else { uint64_t no = 0; for (uint64_t k = 0; k < n && c < m; k++) if (live[k] && no++ >= a) ids[c++] = k; }
            const int rc = by ? ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"t\",\"ids\":[%s]}", lku, t) : ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"t\",\"start\":%llu,\"count\":%u}", lku, (unsigned long long)a, m);
            WJBuf w1 = {0}; char one[200]; snprintf(one, sizeof one, "{\"rows\":%llu,\"ids\":[", (unsigned long long)left); vu_s(&w1, one);
            for (uint32_t k = 0; k < c; k++) { snprintf(one, sizeof one, "%s%llu", k ? "," : "", (unsigned long long)ids[k]); vu_s(&w1, one); }
            vu_s(&w1, "],\"data\":[");
            for (uint32_t k = 0; k < c; k++) { char v[40]; snprintf(v, sizeof v, x[ids[k]] == (double)(int64_t)x[ids[k]] ? "%.1f" : "%.10g", x[ids[k]]); snprintf(one, sizeof one, "%s{\"id\":%llu,\"kind\":", k ? "," : "", (unsigned long long)ids[k]); vu_s(&w1, one); if (kind[ids[k]] < 0) vu_s(&w1, "null"); else { snprintf(one, sizeof one, "\"k%d\"", kind[ids[k]]); vu_s(&w1, one); } snprintf(one, sizeof one, ",\"x\":%s}", v); vu_s(&w1, one); }
            vu_s(&w1, "]}"); wjb_put(&w1, "", 1);
            const char *g = (const char *)said.p, *z = (const char *)w1.p; size_t to = 0; while (g[to] && g[to] == z[to]) to++;
            to = to > 60 ? to - 60 : 0; OK(!rc && !strcmp(z, g), "read (%d), from byte %zu on: %.160s, not %.160s", by, to, g + (rc ? 0 : to), z + (rc ? 0 : to)); free(w1.p);
        }
        if (step == 20) { OK(ask("{\"do\":\"rotate\",\"path\":\"%s\"}", lku) && !ask("{\"do\":\"clean\",\"path\":\"%s\"}", lku), "clean; there is no rotate any more"); }
        if (step == 30) { OK(!v9_unlink(lku) && !ask("{\"do\":\"rebuild\",\"path\":\"%s\",\"limit_rows\":150}", lku), "rebuild"); }
    }
    if (!split) for (int k = 0; k < 2; k++) OK(!ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"%s\"}", lku, k ? "last" : "first") && !strcmp((char *)said.p, k ? "{\"rows\":1,\"ids\":[0],\"data\":[{\"b\":\"k3\"}]}" : "{\"rows\":2,\"ids\":[0,1],\"data\":[{\"a\":1,\"kind\":\"k1\"},{\"a\":2,\"kind\":\"k2\"}]}"), "its neighbours: %s", (char *)said.p);
    OK(!ask("{\"do\":\"export\",\"path\":\"%s\",\"table\":\"t\",\"to\":\"%s\"}", lku, out), "export");
    W5Many *m = w5set_open(out, 2, e, sizeof e); W5Val id, v; memset(&id, 0, sizeof id); memset(&v, 0, sizeof v);
    OK(m && w5set_rows(m) == left && !w5set_values(m, 0, 0, left, &id, e, sizeof e) && !w5set_values(m, 2, 0, left, &v, e, sizeof e), "the exported file");
    if (m && id.rows == left && v.rows == left) { uint64_t r = 0, wrong = 0; for (uint64_t k = 0; k < n; k++) if (live[k]) { wrong += ((int64_t *)(void *)id.data)[r] != (int64_t)k || ((double *)(void *)v.data)[r] != x[k]; r++; } OK(!wrong, "%llu rows of the exported file are wrong", (unsigned long long)wrong); }
    w5v_free(&id); w5v_free(&v); if (m) w5set_close(m);
    OK(!ask("{\"do\":\"list\",\"path\":\"%s\"}", lku) && strstr((char *)said.p, "\"warnings\":[]"), "list: %.200s", (char *)said.p);
    OK(ask("{\"do\":\"write\",\"path\":\"%s\",\"table\":\"t\",\"rows\":[{\"a\":1}]}", lku) == VU_E_EXISTS, "the table twice");
    v9_unlink(lku); OK(ask("{\"do\":\"write\",\"path\":\"%s\",\"table\":\"t\",\"rows\":[{\"a\":1}],\"split\":{\"by\":\"value\",\"column\":\"b\"}}", lku) == VU_E_NOTFOUND && !vu_exists(lku), "a set that came for nothing");
}

/* the folder of this run, which has nothing else in it */
static void clear(const char *d) {
    char **l = NULL;
    const int64_t n = sys_names(d, &l);
    for (int64_t k = 0; k < n; k++) {
        char *p = vu_path(d, l[k]);
        V9Stat st;
        if (!v9_stat(p, &st) && V9_ISDIR(st.st_mode)) clear(p); else v9_unlink(p);
        free(p); free(l[k]);
    }
    if (n >= 0) free(l);
    if (cv_rmdir(d)) printf("%s is still there\n", d);
}/* a set whose tables lie in one file */
static int read_is(const char *lku, const char *table, const char *want) { return !ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"%s\"}", lku, table) && !strcmp((char *)said.p, want); }
static void t_packed(int fec) {
    char lku[600], one[600], member[700], back[720]; W5In in[2]; W5TableIn t[3]; uint32_t first = 9; VptSet *s = NULL; W5Write w = opts(); w.fec_pct = (uint8_t)fec;
    name_of(lku, "packed.ptn.lku"); name_of(one, "packed-one.vcol"); rows = 0; t_more(900); t_two(in, want_id, want_x, rows); memset(t, 0, sizeof t);
    W5In few[2] = {in[0], in[1]}; few[0].rows = few[1].rows = 7;
    t[0].name = "a"; t[0].in = few; t[0].n = 2; t[1].name = "big"; t[1].in = in; t[1].n = 2; t[2].name = "c"; t[2].in = few; t[2].n = 1;
    if (vpt_create(lku, NULL, &s, e, sizeof e)) { OK(0, "create"); return; }
    OK(!vpt_write_tables(s, "all of them", t, 3, &w, &first, e, sizeof e) && first == 0 && vpt_files(s) == 1 && set_shows(s, 1), "three tables in one file");
    OK(vpt_write_tables(s, NULL, t, 3, &w, NULL, e, sizeof e) == VU_E_EXISTS && vpt_files(s) == 1, "a name twice");
    t[0].name = t[2].name = "same"; t[1].name = "other"; OK(vpt_write_tables(s, NULL, t, 3, &w, NULL, e, sizeof e) == VU_E_ARG, "two tables with one name");
    few[0].rows = few[1].rows = 0; t[2].name = "empty"; OK(vpt_write_tables(s, NULL, t, 3, &w, NULL, e, sizeof e) == VU_E_ARG && vpt_files(s) == 1, "a table without rows");
    if (vpt_files(s) != 1 || !vpt_file_path(s, 0)) { vpt_close(s); return; }
    snprintf(member, sizeof member, "%s", vpt_file_path(s, 0)); snprintf(back, sizeof back, "%s.copy", member); OK(checker(member) && w5_fec_pct(member) == fec, "the file by itself, with %d%%", fec);
    /* one change of each kind, seen from the set and after opening it again */
    t_more(100); W5In more[2]; t_two(more, want_id + 900, want_x + 900, 100); w.fec_pct = 0;
    OK(!vpt_append(s, 1, more, 2, &w, e, sizeof e) && vpt_files(s) == 1 && set_shows(s, 1), "rows behind the others, in the same file");
    for (int k = 0; k < 5; k++) (void)set_change(s, 1, 17 + 200 * (uint64_t)k, &w);
    OK(set_shows(s, 1), "changed cells"); vpt_close(s); s = NULL;
    const VptOpen ro = {0, 0}, rw = {VPT_WRITE, 0};
    OK(!vpt_open(lku, &ro, &s, e, sizeof e) && !vpt_warning(s, 0) && set_shows(s, 1), "opened again"); if (s) vpt_close(s);
    OK(!cln_waits(member, e, sizeof e) && checker(member) && w5_fec_pct(member) == fec, "closed: no old values, whole, still with its repair bytes");
    /* a change that the lookup file does not know: a reader says so, the next writer saves it and goes back */
    uint64_t n; uint8_t *b = t_get(lku, &n); s = NULL;
    OK(!vpt_open(lku, &rw, &s, e, sizeof e) && !vpt_append(s, 1, more, 2, &w, e, sizeof e), "100 rows more"); if (s) vpt_close(s);
    t_put(lku, b, n); free(b); s = NULL;
    OK(!vpt_open(lku, &ro, &s, e, sizeof e) && vpt_file_state(s, 0) == VPT_F_AHEAD, "ahead"); if (s) vpt_close(s);
    s = NULL; OK(!vpt_open(lku, &rw, &s, e, sizeof e) && vpt_file_state(s, 0) == VPT_F_GOOD && vpt_warning(s, 0) && set_shows(s, 1), "gone back: %s", s && vpt_warning(s, 0) ? vpt_warning(s, 0) : "");
    /* then the lookup file is lost */
    if (s) { vpt_close(s); s = NULL; }
    co_gone(lku); OK(!vpt_rebuild(lku, NULL, e, sizeof e) && !vpt_open(lku, &rw, &s, e, sizeof e) && set_shows(s, 1) && vpt_table(s, "a") == 0 && vpt_table(s, "c") == 2, "made again from the file");
    if (!s) return;
    /* a table loses all its rows, the others stay; then a rebuild has to know that as well */
    const uint64_t ids[7] = {0, 1, 2, 3, 4, 5, 6}; uint64_t row;
    OK(!vpt_delete(s, 0, ids, 7, &w, e, sizeof e) && vpt_tab(s, 0, &row)->rows == 0 && set_shows(s, 1), "an empty table in the file"); vpt_close(s); s = NULL;
    co_gone(lku); OK(!vpt_rebuild(lku, NULL, e, sizeof e) && !vpt_open(lku, &rw, &s, e, sizeof e) && set_shows(s, 1) && vpt_table(s, "a") == 0 && vpt_tab(s, 0, &row)->rows == 0, "and once more");
    if (!s) return;
    few[0].rows = few[1].rows = 7; OK(!vpt_append(s, 0, few, 2, &w, e, sizeof e) && vpt_tab(s, 0, &row)->rows == 7 && vpt_tab(s, 0, &row)->next_row == 14, "it takes rows again"); vpt_close(s); s = NULL;
    /* damage is seen */
    OK(!vu_copy_bytes(member, back, 0, e, sizeof e), "a copy"); v9_unlink(back);
    b = t_get(member, &n); const uint8_t bad = (uint8_t)(b[n / 3] ^ 0x40); poke(member, n / 3, &bad, 1); s = NULL;
    const int opened = !vpt_open(lku, &ro, &s, e, sizeof e); W5Many *m = NULL; int seen = !opened || vpt_file_state(s, 0) != VPT_F_GOOD || vpt_file_open(s, 0, PLK_NONE32, 1, &m, e, sizeof e);
    if (!seen) seen = w5set_verify(m, e, sizeof e) != 0;
    if (s) vpt_close(s);
    e[0] = 0; OK(seen, "a damaged byte"); t_put(member, b, n); free(b);
    /* a missing file is named */
    char away[720]; snprintf(away, sizeof away, "%s.away", member); s = NULL; OK(!v9_rename_replace(member, away) && !vpt_open(lku, &ro, &s, e, sizeof e) && vpt_file_state(s, 0) == VPT_F_MISSING && !set_shows(s, 1), "missing"); if (s) vpt_close(s);
    OK(!v9_rename_replace(away, member), "back again");
    /* commands: database files as a source, one table of several, two at once, all or none */
    static char like[4000]; OK(!ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"c\"}", lku) && said.n < sizeof like, "table c"); snprintf(like, sizeof like, "%s", (char *)said.p);
    OK(!ask("{\"do\":\"pack\",\"path\":\"%s\",\"files\":[{\"path\":\"%s\",\"table\":\"c\",\"name\":\"c2\"},{\"path\":\"%s\",\"table\":\"c\",\"name\":\"c3\"}]}", lku, member, member) && read_is(lku, "c3", like), "tables of a member again: %s", (char *)said.p);
    OK(ask("{\"do\":\"pack\",\"path\":\"%s\",\"files\":[{\"path\":\"%s\",\"table\":\"c\",\"name\":\"c4\"},{\"path\":\"%s\",\"table\":\"c\",\"name\":\"c2\"}]}", lku, member, member) == VU_E_EXISTS && ask("{\"do\":\"read\",\"path\":\"%s\",\"table\":\"c4\"}", lku) == VU_E_NOTFOUND, "none of them");
    OK(ask("{\"do\":\"pack\",\"path\":\"%s\",\"files\":[]}", lku) == VU_E_ARG && ask("{\"do\":\"pack\",\"path\":\"%s-none.ptn.lku\",\"files\":[\"%s-none.vcol\"]}", lku, lku), "no files, a missing one");
    char none[700]; snprintf(none, sizeof none, "%s-none.ptn.lku", lku); OK(!vu_exists(none), "a set that came for nothing");
    OK(!ask("{\"do\":\"list\",\"path\":\"%s\"}", lku) && strstr((char *)said.p, "\"inside\":1") && strstr((char *)said.p, "\"warnings\":[]"), "list: %.900s", (char *)said.p);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%.300s/vcol_partset_%ld", t && *t ? t : ".", (long)v9_getpid());      /* of this run alone */
    if (vu_mkdirs(dir, e, sizeof e)) { printf("%s\n", e); return 2; }
    if (argc > 1) seed += strtoull(argv[1], NULL, 10) * 7919;
    t_header(); printf("header: %llu checks\n", (unsigned long long)checks);
    t_changes(0); t_changes(20); printf("changes: %llu\n", (unsigned long long)checks);
    t_repair(200); t_repair(50000); t_forged(200); t_forged(50000); printf("error correction: %llu\n", (unsigned long long)checks);
    t_signed(); printf("signatures: %llu\n", (unsigned long long)checks);
    t_db(); printf("databases: %llu\n", (unsigned long long)checks);
    t_checkpoint(0); t_checkpoint(1); printf("checkpoints: %llu\n", (unsigned long long)checks);
    t_rescue(); printf("rescue files: %llu\n", (unsigned long long)checks);
    t_fields(); t_clean(0); t_clean(20); printf("clean-up: %llu\n", (unsigned long long)checks);
    t_days(0); t_days(1); t_days_db(); t_days_all(); printf("kept for days: %llu\n", (unsigned long long)checks);
    t_set_clean(0); t_set_clean(1); printf("old values in sets: %llu\n", (unsigned long long)checks);
    t_packed(0); clear(dir); (void)vu_mkdirs(dir, e, sizeof e); e[0] = 0; t_packed(20); printf("several tables in a member: %llu\n", (unsigned long long)checks);
    t_set(VPT_ROWS_EVEN, 0); t_set(VPT_ROWS_EVEN, 1); t_set(VPT_ROWS_SHUFFLED, 0); t_set(VPT_ROWS_MAP, 0);
    printf("%llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    if (!failed) clear(dir);                                          /* the sets of before; a rebuild takes every file of its folder */
    snprintf(dir, sizeof dir, "%.300s/vcol_partcmd_%ld", t && *t ? t : ".", (long)v9_getpid());
    static const char *const ways[][2] = {{"{\"rows\":70}", ""}, {"{\"files\":4}", ",\"column_sets\":[[\"id\",\"kind\"]]"}, {"{\"by\":\"value\",\"column\":\"kind\"}", ""}, {"{\"by\":\"hash\",\"column\":\"id\",\"files\":5}", ",\"column_sets\":[[\"x\"],[\"id\"]]"},
        {"{\"by\":\"shuffle\",\"files\":3,\"seed\":7}", ""}, {"{\"by\":\"sizes\",\"sizes\":[10,250,40]}", ""}, {"{\"files\":3}", ",\"database\":true"}, {"null", ",\"safe\":true"}, {NULL, ""}, {NULL, ",\"level\":1"}};
    for (size_t k = 0; !failed && k < sizeof ways / sizeof *ways; k++) { if (vu_mkdirs(dir, e, sizeof e)) break; e[0] = 0; t_commands(ways[k][0], ways[k][1]); if (!failed) clear(dir); }
    free(said.p); printf("%llu checks, %llu failed (with sets by commands)\n", (unsigned long long)checks, (unsigned long long)failed);
    if (failed) printf("the files are in %s\n", dir);
    return failed != 0;
}
