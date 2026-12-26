/* Partition files (SPEC 19.2) and what stands on them: the 64 bytes in the header, both readers, changes, error correction and signatures after a new salt, forged correction
 * blocks, database files, checkpoints, rescue files, clean-up, values kept for some days, sets with a lookup file. Includes the library itself: most of this has no public name.
 *   partset [SEED]      writes into $TMPDIR */
#include "../vcol/vcol.c"
#include "../vcol/utils/checks/check.h"

static uint64_t seed = 88172645463325252ull, checks, failed;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf(" | %s\n", e); } } e[0] = 0; } while (0)
static char dir[400], e[600];
enum { ROWS_MOST = 60000 };
static int64_t want_id[ROWS_MOST]; static double want_x[ROWS_MOST]; static uint64_t rows;      /* what the table has to show */

static void name_of(char o[600], const char *n) { snprintf(o, 600, "%s/partset-%s", dir, n); remove(o); }
static uint8_t *t_get(const char *p, uint64_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) { printf("%s cannot be read\n", p); exit(2); }
    fseek(f, 0, SEEK_END); *n = (uint64_t)ftell(f); rewind(f);
    uint8_t *b = (uint8_t *)malloc(*n + 1);
    if (!b || fread(b, 1, *n, f) != *n) exit(2);
    fclose(f);
    return b;
}
static void t_put(const char *p, const uint8_t *b, uint64_t n) { FILE *f = fopen(p, "wb"); if (!f || fwrite(b, 1, n, f) != n || fclose(f)) { printf("%s cannot be written\n", p); exit(2); } }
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
    for (int k = 0; k < 32; k++) s->salt[k] = (uint8_t)rnd();
    for (int k = 0; k < 16; k++) d.set[k] = (uint8_t)rnd();
    d.number = rnd(); d.kind = (uint8_t)kind; d.version = PTN_ID_VERSION;
    OK(!ptn_id_put(&d, s->id, e, sizeof e), "an id");
}
static int has(const char *p, const W5Stamp *s) {
    uint8_t b[VCOL_STAMP_LEN];
    return stamp_of(p, b) == 1 && !memcmp(b, s->salt, 32) && !memcmp(b + 32, s->id, 32);
}
static int shows(W5Many *m) {                                         /* 1: exactly the wanted rows */
    if (!m || w5set_rows(m) != rows) return 0;
    W5Val a, b;
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    int ok = !w5set_values(m, 0, 0, rows, &a, e, sizeof e) && !w5set_values(m, 1, 0, rows, &b, e, sizeof e) && !memcmp(a.data, want_id, rows * 8) && !memcmp(b.data, want_x, rows * 8);
    w5v_free(&a); w5v_free(&b);
    return ok;
}
static int good(const char *p) { W5Many *m = w5set_open(p, 2, e, sizeof e); const int ok = shows(m) && !w5set_verify(m, e, sizeof e); if (m) w5set_close(m); return ok; }
static int checker(const char *p) { V5cFile *f = v5c_open(p, 0, 0, 2, e, sizeof e); const int ok = f && !v5c_verify(f, e, sizeof e); if (f) v5c_close(f); return ok; }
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
    OK(!b[50] && r64(b + VCOL_OFF_TOTAL) == n, "a normal file is as it was");
    free(b);
    fresh(p, 1000, &s, 0);
    b = t_get(p, &n);
    OK(good(p) && checker(p) && has(p, &s), "a partition file");
    OK(b[50] == 1 && !memcmp(b + 56, s.salt, 32) && !memcmp(b + 88, s.id, 32) && r64(b + 64 + VCOL_OFF_TOTAL) == n && !(r64(b + 64 + VCOL_OFF_HLEN) % 8), "the places of its fields");
    for (uint32_t at = 50; at < 120; at++) {
        if (at >= 56 && at < 88) continue;
        const uint8_t bit = (uint8_t)(1u << rnd() % 8);
        b[at] ^= bit; t_put(p, b, n);
        OK(refused(p), "byte %u is wrong", at);
        b[at] ^= bit;
    }
    for (int k = 0; k < 32; k++) b[56 + k] = (uint8_t)rnd();
    t_put(p, b, n);
    OK(good(p) && checker(p), "a new salt touches nothing else");
    free(b);
    /* what cannot be a partition file */
    W5In in[2]; W5Write w = opts();
    t_two(in, want_id, want_x, rows);
    bad = s; bad.id[3] ^= 1; OK(w5_write_stamped(a, in, 2, &w, &bad, e, sizeof e), "a damaged id is not written");
    stamp_new(&bad, VCOL_KIND_DB); OK(w5_write_stamped(a, in, 2, &w, &bad, e, sizeof e), "the id of a database file");
    OK(w5_append_stamped(a, in, 2, &w, NULL, 0, NULL, e, sizeof e), "an append to a file that is none");
    OK(good(a), "that file is as it was");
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
    for (int k = 0; k < 40; k++) {                                    /* small ones: table/join.c makes larger segments of them */
        const uint64_t was = rows, n = 1 + rnd() % 30;
        t_more(n); t_two(in, want_id + was, want_x + was, n);
        OK(!w5_append_stamped(p, in, 2, &w, NULL, 0, NULL, e, sizeof e), "append %d", k);
        OK(has(p, &s), "after append %d", k);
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
        OK(has(p, &s) && good(p), "after change %d", k);
    }
    OK(!w5_compact(p, &w, e, sizeof e) && has(p, &s) && good(p) && checker(p), "after a fold");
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
    for (int k = 0; k < 32; k++) s.salt[k] = (uint8_t)rnd();
    poke(p, VCOL_OFF_SALT, s.salt, 32);
    bad = 9;
    OK(!w5_fec_verify(p, &bad, e, sizeof e) && !bad && good(p), "a new salt is no damage");
    uint8_t *b = t_get(p, &n);
    const uint64_t end = t_end(p);
    const uint64_t at[] = {0, 50, 55, 90, 119, 130, 300, end / 2, end - 1};
    for (size_t k = 0; k < sizeof at / sizeof *at; k++) {
        const uint8_t x = (uint8_t)(b[at[k]] ^ 0x41);
        poke(p, at[k], &x, 1);
        OK(!w5_fec_repair(p, 1, &bad, e, sizeof e) && bad, "repair of byte %llu", (unsigned long long)at[k]);
        uint64_t m; uint8_t *c = t_get(p, &m);
        OK(m == n && !memcmp(b, c, n), "byte %llu: the file is as it was, with the new salt", (unsigned long long)at[k]);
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
        OK(m && !strcmp(fp, got) && shows(m) && has(p, &s), "opened with the key, salt %d", k);
        if (m) w5set_close(m);
        for (int z = 0; z < 32; z++) s.salt[z] = (uint8_t)rnd();
        poke(p, VCOL_OFF_SALT, s.salt, 32);
    }
    PtnId d;
    OK(!ptn_id_get(s.id, &d, e, sizeof e), "its id");
    d.number++;
    OK(!ptn_id_put(&d, s.id, e, sizeof e), "another id, a good one");
    poke(p, VCOL_OFF_PART_ID, s.id, 32);
    W5Many *m = w5set_open_safe(p, &o, got, e, sizeof e);
    OK(!m, "the id is signed");
    if (m) w5set_close(m);
    remove(p); remove(k1); remove(k2);
}

/* ================================================================ database files */

static int t_run(Vdb *d, const char *sql) { VdbResult *r = NULL; const int rc = vdb_exec(d, VDB_SQLITE, sql, NULL, 0, NULL, &r, e, sizeof e); if (r) vdb_result_free(r); return rc; }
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
    const uint32_t far = stamped ? 64 : 0;
    const uint64_t end = t_end(p);
    OK(!vck_begin(p, VCK_APPEND, NULL, NULL, 0, e, sizeof e) && vck_read(p, &k, e, sizeof e) == VCK_GOOD, "a record");
    OK(k.was.end == end && k.was.size == n && k.kept == n - end && !memcmp(k.dist, b + far + 88, 8) && !memcmp(k.dist + 8, b + far + 128, 8) && !memcmp(k.dist + 16, b + far + 168, 8), "what it says");
    /* the append cut the repair bytes off and died */
    uint8_t *c = (uint8_t *)malloc(n);
    memcpy(c, b, n);
    memset(c + far + 88, 0, 8); memset(c + far + 128, 0, 8); memset(c + far + 168, 0, 8);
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
        uint8_t a[VCOL_STAMP_LEN], b[VCOL_STAMP_LEN];
        const char *p = vpt_file_path(s, f);
        OK(p && stamp_of(p, a) == 1, "file %llu is a partition file", (unsigned long long)f);
        if (!p) continue;
        OK(!vpt_rotate(s, f, e, sizeof e) && vpt_file_state(s, f) == VPT_F_GOOD, "a new salt for file %llu", (unsigned long long)f);
        p = vpt_file_path(s, f);
        OK(p && stamp_of(p, b) == 1 && memcmp(a, b, 32) && !memcmp(a + 32, b + 32, 32), "another salt, the same id");
    }
    OK(set_shows(s, table), "read after new salts");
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
    vpt_close(s); s = NULL;
    /* the lookup file is lost */
    remove(lku);
    OK(!vpt_rebuild(again, NULL, e, sizeof e), "made again from the files");
    if (!vpt_open(again, NULL, &s, e, sizeof e)) { const int64_t t = vpt_table(s, "t"); OK(t >= 0 && set_shows(s, (uint32_t)t), "read after that"); vpt_close(s); } else OK(0, "open the new one");
}

/* ================================================================ rescue files */

static int file_is(const char *p, const uint8_t *b, uint64_t n) { uint64_t m; uint8_t *c = t_get(p, &m); const int ok = m == n && !memcmp(b, c, n); free(c); return ok; }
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
    OK(vck_read(p, &k, e, sizeof e) == VCK_NONE && v9_stat(next, &st) && good(p), "the next writer removes both");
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
    const int ok = !w5set_values(m, 0, row, 1, &v, no, sizeof no) && *(const int64_t *)(const void *)v.data == want;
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
    OK(good(p) && checker(p) && row_at(p, 2, 18, b) == 1 && !cln_waits(p, e, sizeof e), "that of the other one stays");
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
    OK(t_run(d, "DELETE FROM t"), "all rows cannot be kept");
    OK(!vdb_vacuum(d, NULL, e, sizeof e) && versions_of(a, NULL) == 2, "vacuum keeps them");
    ov_now = wall_ms() + (int64_t)6 * 86400000;
    OK(!versions_of(a, NULL) && !vdb_vacuum(d, NULL, e, sizeof e), "over");
    ov_now = 0;
    OK(!vdb_close(d, e, sizeof e) && !versions_of(a, NULL) && !t_inside(p, "qzkw81", 6) && !t_inside(p, "vjxm47", 6), "gone");
    m = w5set_open_table(p, "main", "t", 2, e, sizeof e);
    OK(m && w5set_rows(m) == 2, "the table");
    if (m) w5set_close(m);
    free(a); remove(p);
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

int main(int argc, char **argv) {
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%.300s", t && *t ? t : ".");
    if (argc > 1) seed += strtoull(argv[1], NULL, 10) * 7919;
    t_header(); printf("header: %llu checks\n", (unsigned long long)checks);
    t_changes(0); t_changes(20); printf("changes: %llu\n", (unsigned long long)checks);
    t_repair(200); t_repair(50000); t_forged(200); t_forged(50000); printf("error correction: %llu\n", (unsigned long long)checks);
    t_signed(); printf("signatures: %llu\n", (unsigned long long)checks);
    t_db(); printf("databases: %llu\n", (unsigned long long)checks);
    t_checkpoint(0); t_checkpoint(1); printf("checkpoints: %llu\n", (unsigned long long)checks);
    t_rescue(); printf("rescue files: %llu\n", (unsigned long long)checks);
    t_clean(0); t_clean(20); printf("clean-up: %llu\n", (unsigned long long)checks);
    t_days(0); t_days(1); t_days_db(); printf("kept for days: %llu\n", (unsigned long long)checks);
    t_set_clean(0); t_set_clean(1); printf("old values in sets: %llu\n", (unsigned long long)checks);
    t_set(VPT_ROWS_EVEN, 0); t_set(VPT_ROWS_EVEN, 1); t_set(VPT_ROWS_SHUFFLED, 0); t_set(VPT_ROWS_MAP, 0);
    printf("%llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed != 0;
}
