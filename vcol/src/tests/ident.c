/* ident.c: files with an identity (byte 51, bit 5; the uid at 256): every way in which one is made, changed, moved in and out of a database, damaged and mended. Three readers look at each file:
 * the library, the checker in C (utils/checks) and the one in Rust. ident FOLDER */
#include "../backend/vcol.h"
#include "../backend/db/db.h"
#include "../backend/utils/checks/check.h"
#include "../backend/utils/archive/archive.h"
#include "../backend/fs/fs.h"
#include <openssl/sha.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
#define setenv(name, value, over) _putenv_s(name, value)
#endif
static int all, bad, safe; static char dir[600], er[900];
#define IS(x, ...) do { all++; if (!(x)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf(" (%s)\n", er); fflush(stdout); } } while (0)
#define OK(x) do { er[0] = 0; const int rc_ = (x); IS(!rc_, "%s: %d", #x, rc_); } while (0)
static const char *in(const char *n) { static char b[6][900]; static int k; k = (k + 1) % 6; snprintf(b[k], sizeof b[k], "%s/%s", dir, n); return b[k]; }
static uint8_t *get(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); if (!f) { *n = 0; return calloc(1, 1); } fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); uint8_t *b = malloc(*n + 1); if (fread(b, 1, *n, f) != *n) *n = 0; fclose(f); return b; }
static void put(const char *p, const uint8_t *b, size_t n) { FILE *f = fopen(p, "wb"); if (!f || fwrite(b, 1, n, f) != n) { perror(p); exit(2); } fclose(f); }
typedef struct { uint8_t u[64]; } Uid;
static Uid uid(const char *p, int line) {                            /* and that the first bytes are what the design says */
    size_t n; uint8_t *b = get(p, &n); Uid u; static const uint8_t zero[64]; memset(&u, 0, sizeof u); all++;
    if (n < 400 || !(b[51] & 32) || memcmp(b + 320, zero, 64) || !memcmp(b + 256, zero, 64)) { bad++; printf("FAIL line %d: %s has no identity\n", line, p); } else memcpy(&u, b + 256, 64);
    free(b); return u;
}
#define UID(p) uid(p, __LINE__)
static int same(Uid a, Uid b) { return !memcmp(&a, &b, 64); }
static int64_t sum(const char *p, uint64_t *rows) {
    int64_t s = 0; *rows = 0; W5Many *m = w5set_open(p, 2, er, sizeof er); W5Val v; if (!m) return -1;
    *rows = w5set_rows(m); if (*rows && !w5set_values(m, 0, 0, *rows, &v, er, sizeof er)) { for (uint64_t k = 0; k < *rows; k++) s += ((int64_t *)v.data)[k]; w5v_free(&v); } else s = -1;
    if (w5set_verify(m, er, sizeof er)) s = -2;
    w5set_close(m); return s;
}
static void good(const char *p, uint64_t rows, int64_t want, int line) {      /* by all readers that take such a file: the one in Rust only reads safe ones */
    uint64_t n; er[0] = 0; const int64_t s = sum(p, &n); all += 2;
    if (n != rows || s != want) { bad++; printf("FAIL line %d: %s: %llu rows, sum %lld, not %llu and %lld (%s)\n", line, p, (unsigned long long)n, (long long)s, (unsigned long long)rows, (long long)want, er); }
    if (!safe) return;
    W5Many *m = w5set_open_safe(p, NULL, NULL, er, sizeof er); all++; if (!m || w5set_rows(m) != rows) { bad++; printf("FAIL line %d: %s: the reader in Rust: %s\n", line, p, er); }
    w5set_close(m);
}
#define GOOD(p, r, s) good(p, r, s, __LINE__)
static int64_t vals[200000];
static W5In col(uint64_t from, uint64_t n) { W5In i; memset(&i, 0, sizeof i); i.kind = W5I_NUMBERS; i.nk = 'i'; i.nw = 8; i.rows = n; i.name = (const uint8_t *)"v"; i.name_len = 1; i.values = vals + from; return i; }
static int64_t of(uint64_t from, uint64_t n) { int64_t s = 0; for (uint64_t k = 0; k < n; k++) s += vals[from + k]; return s; }
static int64_t one(const char *file, const char *q) { Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); int64_t v = -9; er[0] = 0; if (vdb_open(file, &o, &d, er, sizeof er)) return -8; VdbResult *r = NULL; if (!vdb_exec(d, q, NULL, 0, NULL, &r, er, sizeof er)) v = 0; vdb_result_free(r); char e[300]; vdb_close(d, e, sizeof e); return v; }

static void every(void) {
    W5Write w; w5_write_defaults(&w); w.safe = safe; w.level = 1; W5In a = col(0, 5000), b = col(5000, 700); const char *p = in("a.vcol"), *q = in("b.vcol");
    char pa[900], pb[900]; snprintf(pa, sizeof pa, "%s", p); snprintf(pb, sizeof pb, "%s", q); p = pa; q = pb;
    OK(w5_write(p, &a, 1, &w, er, sizeof er)); OK(w5_write(q, &a, 1, &w, er, sizeof er));
    const Uid u = UID(p), v = UID(q);
    IS(!memcmp(u.u, v.u, 32), "the same data: the same first hash"); IS(memcmp(u.u + 32, v.u + 32, 32), "but another counter");
    GOOD(p, 5000, of(0, 5000));
    { size_t n; uint8_t *x = get(p, &n); uint8_t h[32], was[32]; memcpy(was, x + 112, 32); uint64_t hl; memcpy(&hl, x + 384, 8); memset(x + 88, 0, 8); memset(x + 112, 0, 32); memset(x + 208, 0, 48);
      SHA256(x, hl, h); IS(!memcmp(h, was, 32), "the uid is in the digest"); memset(x + 256, 0, 64); SHA256(x, hl, h); IS(!memcmp(h, u.u, 32), "the upper half is the digest with 64 zeros"); free(x); }
    { char e[400]; V5cFile *f = v5c_open(p, 0, 0, 2, e, sizeof e); IS(f != NULL, "the checker in C: %s", e); if (f) v5c_close(f); }
    /* it keeps it, whatever is done to it */
    OK(w5_append(p, &b, 1, &w, NULL, er, sizeof er)); IS(same(u, UID(p)), "rows added"); GOOD(p, 5700, of(0, 5700));
    OK(w5_delete(p, 0, 100, &w, er, sizeof er)); IS(same(u, UID(p)), "rows deleted"); GOOD(p, 5600, of(100, 5600));
    OK(w5_compact(p, &w, er, sizeof er)); IS(same(u, UID(p)), "written anew"); GOOD(p, 5600, of(100, 5600));
    OK(w5_write(p, &b, 1, &w, er, sizeof er)); IS(same(u, UID(p)), "other rows in the same file"); GOOD(p, 700, of(5000, 700));
    { W5Write f = w; f.permissions = 256 + VCOL_MAY_READ + VCOL_MAY_WRITE; const char *z = in("may.vcol"); OK(w5_write(z, &a, 1, &f, er, sizeof er)); UID(z); size_t n; uint8_t *x = get(z, &n); IS(x[52] == (VCOL_MAY_READ | VCOL_MAY_WRITE), "permissions %d", x[52]); free(x); }
    /* large ones in pieces: the first image has it, no other one */
    { const char *z = in("large.vcol"); char zz[900]; snprintf(zz, sizeof zz, "%s", z); W5In l = col(0, 200000); W5Write f = w; OK(w5_write(zz, &l, 1, &f, er, sizeof er)); const Uid x = UID(zz);
      for (int k = 0; k < 6; k++) OK(w5_append(zz, &l, 1, &w, NULL, er, sizeof er));
      OK(w5_delete(zz, 0, 150000, &w, er, sizeof er)); GOOD(zz, 1250000, 7 * of(0, 200000) - of(0, 150000)); OK(w5_compact(zz, &w, er, sizeof er)); IS(same(x, UID(zz)), "in pieces, written anew"); GOOD(zz, 1250000, 7 * of(0, 200000) - of(0, 150000)); }
    /* a finished file taken in as a piece of another one leaves its uid outside */
    { char z[900], y[900]; snprintf(z, sizeof z, "%s", in("may.vcol")); snprintf(y, sizeof y, "%s", in("two.vcol")); OK(w5_write(y, &b, 1, &w, er, sizeof er)); const Uid x = UID(z), t = UID(y); W5State st; OK(w5box_state(z, &st, er, sizeof er)); free(st.seg);
      const char *f[1] = {y}; const uint64_t at = 5000, m = 700; OK(w5box_append(z, f, &at, &m, 1, 5700, st.size, NULL, er, sizeof er)); IS(same(x, UID(z)) && same(t, UID(y)), "both as before"); GOOD(z, 5700, of(0, 5700)); GOOD(y, 700, of(5000, 700)); char e[400]; IS(v5c_db_verify(z, e, sizeof e) >= 0 || strstr(e, "database"), "%s", e); remove(y); }
    /* several tables in a plain file */
    { char z[900]; snprintf(z, sizeof z, "%s", in("two.vcol")); W5Write o = w; o.safe = 0; W5TableIn t[2] = {{"x", &a, 1, &o, 0}, {"y", &b, 1, &o, 1}}; OK(w5_write_tables(z, t, 2, &o, er, sizeof er)); const Uid x = UID(z); char ad[1000]; snprintf(ad, sizeof ad, "%s\x1fmain\x1fy", z); (void)ad; char e[400]; V5cFile *f = v5c_open(z, 0, 0, 2, e, sizeof e); IS(f != NULL, "%s", e); if (f) v5c_close(f); IS(same(x, UID(z)), "two tables"); }
    /* a database: new, made of a plain file, and a table out of it */
    { char z[900], y[900]; snprintf(z, sizeof z, "%s", in("d.vcol")); OK(vdb_init(z, NULL, er, sizeof er)); const Uid x = UID(z);
      IS(!one(z, "CREATE TABLE t (a INTEGER, b TEXT)"), "create"); IS(!one(z, "INSERT INTO t VALUES (1,'x'),(2,'y')"), "insert"); IS(same(x, UID(z)), "a database that is written to"); IS(!one(z, "VACUUM"), "vacuum"); IS(same(x, UID(z)), "a database written anew");
      snprintf(y, sizeof y, "%s", in("c.vcol")); OK(w5_write(y, &a, 1, &w, er, sizeof er)); const Uid c = UID(y); OK(vdb_init(y, NULL, er, sizeof er)); const Uid c2 = UID(y); IS(same(c, c2), "a plain file that becomes a database is still the same file");
      size_t n; uint8_t *f = get(y, &n); int in_it = 0; for (size_t k = 384; k + 56 < n; k += 8) if (!memcmp(f + k, VCOL_HDR_MAGIC, 34)) in_it += (f[k + 51] & 32) != 0; IS(!in_it, "%d images with a uid inside", in_it); free(f); IS(v5c_db_verify(y, er, sizeof er) >= 0, "the checker in C, the database"); IS(v5c_db_verify(z, er, sizeof er) >= 0, "the checker in C, the new database");
      char adr[1000]; char *ad = vdb_address(y, "main", "c"); snprintf(adr, sizeof adr, "%s", ad ? ad : ""); free(ad); GOOD(adr, 5000, of(0, 5000));
      Vdb *d = NULL; VdbOpt o; memset(&o, 0, sizeof o); OK(vdb_open(y, &o, &d, er, sizeof er)); char t[900]; snprintf(t, sizeof t, "%s", in("out.vcol")); if (d) OK(vdb_to_plain(d, "c", t, er, sizeof er)); vdb_close(d, er, sizeof er); er[0] = 0; const Uid g = UID(t); IS(!same(c, g), "a table that goes out is a file of its own"); GOOD(t, 5000, of(0, 5000)); char e[400]; V5cFile *k = v5c_open(t, 0, 0, 2, e, sizeof e); IS(k != NULL, "the checker in C: %s", e); if (k) v5c_close(k);
      OK(w5_append(t, &b, 1, &w, NULL, er, sizeof er)); IS(same(g, UID(t)), "changed afterwards"); GOOD(t, 5700, of(0, 5700)); }
    /* archives and file systems: databases with a use of their own */
    if (!safe) { char z[900], y[900]; snprintf(z, sizeof z, "%s", in("arc.vcol")); snprintf(y, sizeof y, "%s", in("fs.vcol")); remove(z); remove(y); (void)mkdir(in("tree"), 0755); put(in("tree/note.txt"), (const uint8_t *)"hello", 5);
      OK(vac_create(in("tree"), z, NULL, NULL, er, sizeof er)); const Uid x = UID(z); Vac *v = NULL; OK(vac_open(z, NULL, &v, er, sizeof er)); if (v) { OK(vac_test(v, NULL, NULL, NULL, er, sizeof er)); OK(vac_close(v, er, sizeof er)); }
      IS(same(x, UID(z)), "an archive that was read"); IS(v5c_db_verify(z, er, sizeof er) >= 0, "the checker in C, the archive");
      Vfs *f = NULL; OK(vfs_make(y, VFS_LINUX, 0, er, sizeof er)); const Uid u2 = UID(y); OK(vfs_open(y, NULL, &f, er, sizeof er)); if (f) { OK(vfs_put(f, "/a.txt", (const uint8_t *)"text", 4, er, sizeof er)); OK(vfs_close(f, er, sizeof er)); }
      IS(same(u2, UID(y)), "a file system that was written to"); IS(v5c_db_verify(y, er, sizeof er) >= 0, "the checker in C, the file system"); }
    /* every byte of the block, and bit 5 */
    { size_t n; uint8_t *x = get(q, &n); int through = 0, rust = 0; char z[900]; snprintf(z, sizeof z, "%s", in("damaged.vcol"));
      for (int k = 255; k < 384; k++) { const int at = k == 255 ? 51 : k; x[at] ^= 32; put(z, x, n); x[at] ^= 32; char e[300]; W5R *r = w5r_open(z, 0, 0, 2, e, sizeof e); through += r != NULL; w5r_close(r); W5Many *s = w5set_open_safe(z, NULL, NULL, e, sizeof e); rust += safe && s != NULL; w5set_close(s); V5cFile *f = v5c_open(z, 0, 0, 2, e, sizeof e); through += f != NULL; if (f) v5c_close(f); }
      IS(!through && !rust, "damage that was not seen: %d, %d", through, rust); free(x); }
    /* repair bytes bring it back, a damaged prefix is made again with the same uid */
    { char z[900]; snprintf(z, sizeof z, "%s", in("fec.vcol")); W5In l = col(0, 100000); OK(w5_write(z, &l, 1, &w, er, sizeof er)); OK(w5_fec_add(z, 20, er, sizeof er)); const Uid x = UID(z); size_t n; uint8_t *y = get(z, &n); for (int k = 250; k < 390; k++) y[k] ^= 0x5A; put(z, y, n); uint32_t m = 0; er[0] = 0; const int rc = w5_fec_repair(z, 1, &m, er, sizeof er); IS(rc >= 0, "repair %d", rc); IS(same(x, UID(z)), "the uid came back"); GOOD(z, 100000, of(0, 100000)); free(y);
      y = get(q, &n); y[60] ^= 1; put(z, y, n); char st[300]; uint64_t cut = 0; (void)w5box_repair(z, 1, NULL, st, sizeof st, &cut, er, sizeof er); IS(same(v, UID(z)), "a mended prefix"); GOOD(z, 5000, of(0, 5000)); free(y); }
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    snprintf(dir, sizeof dir, "%s", argv[1]); setenv("VCOL_DATA_DIR", in("data"), 1);
    for (int k = 0; k < 200000; k++) vals[k] = (int64_t)k * 7919 % 100003;
    static const char *const made[] = {"a", "b", "may", "large", "two", "d", "c", "out", "damaged", "fec"};
    for (safe = 0; safe < 2; safe++) {
        for (size_t k = 0; k < sizeof made / sizeof *made; k++) { char n[40]; snprintf(n, sizeof n, "%s.vcol", made[k]); remove(in(n)); }
        printf("%s files\n", safe ? "safe" : "compressed"); every();
    }
    printf("ident: %d checks, %d failed\n", all, bad);
    return bad != 0;
}
