/* Safe files (SPEC-SAFE.md): good ones, one bad one for every rule, and many damaged at random with their checksums made right again. The safe open of the library and the
 * independent checker must give the same verdict and the same bytes. With a directory as argument all files are left there, with a list of verdicts, for the Rust reader:
 *   safe [DIR [HOW_MANY_DAMAGED [SEED]]] */
#include "../vcol/vcol.h"
#include "../vcol/utils/utils.h"
#include "../vcol/checks/check.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef C_ALONE                                                          /* the rules in C must hold without the reader in Rust, too. Only here is it left out */
int vcol_safe_check(const uint8_t *p, size_t n, const VcolSafeLimits *l, VcolSafeHasher h, char *err, size_t errlen) { (void)p; (void)n; (void)l; (void)h; (void)err; (void)errlen; return 1; }
#endif
static int bad_, good_;
#define CHECK(ok, ...) do { if (ok) good_++; else { bad_++; if (bad_ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static char dir[400];
static FILE *list;
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rng(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static uint64_t g64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t g32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void p32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint8_t *slurp(const char *path, uint64_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { *n = 0; return NULL; }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = (uint8_t *)malloc((size_t)l + 1);
    *n = fread(b, 1, (size_t)l, f); fclose(f);
    return b;
}
static void spit(const char *path, const uint8_t *b, uint64_t n) { remove(path); FILE *f = fopen(path, "wb"); if (f) { fwrite(b, 1, n, f); fclose(f); } }      /* a new file: one that is cut to 0 and written again is flushed to the disk */

/* ---- the two readers */
static int main_says(const uint8_t *b, uint64_t n, int no_nan, char *err) {
    uint8_t *own = (uint8_t *)malloc(n + 1);
    memcpy(own, b, n);
    W5SafeOpt o = {.no_nan = no_nan};
    W5Many *s = w5set_open_safe_buf(own, n, &o, err, 300);
    if (s) w5set_close(s);
    return s != NULL;
}
static int check_says(const uint8_t *b, uint64_t n, int no_nan, char *err) {
    V5cFile *f = v5c_open_buf(b, n, 0 | V5C_KNOWS, err, 300);
    int ok = f && !v5c_verify(f, err, 300) && !v5c_safe(f, no_nan, err, 300);
    if (f) v5c_close(f);
    return ok;
}
/* a digest over the bytes of every column, hidden ones too: what the Rust reader must get */
static void digest_of(const uint8_t *b, uint64_t n, char hex[65]) {
    char e[300] = ""; uint8_t dg[32];
    V5cFile *f = v5c_open_buf(b, n, 0 | V5C_KNOWS, e, sizeof e);
    uint8_t *all = NULL; uint64_t at = 0, in[8];
    strcpy(hex, "-");
    if (!f) return;
    v5c_info(f, in);
    for (uint32_t i = 0; i < in[1]; i++) {
        V5cCol c; v5c_col(f, i, &c);
        uint64_t z = 0, r = c.rows, len = c.rows * c.width;
        all = (uint8_t *)realloc(all, at + len + 1);
        if (len && v5c_read(f, i, &z, &r, 1, all + at, len, e, sizeof e)) { free(all); v5c_close(f); return; }
        at += len;
    }
    v5c_close(f);
    v9_sha256(all ? all : (const uint8_t *)"", at, dg); free(all);
    for (int k = 0; k < 32; k++) sprintf(hex + 2 * k, "%02x", dg[k]);
}
static void both(const char *name, const uint8_t *b, uint64_t n, int want, const char *rule) {
    char e1[300] = "", e2[300] = "", hex[65] = "-", p[600];
    int a = main_says(b, n, 0, e1), c = check_says(b, n, 0, e2);
    CHECK(a == c, "%s: main %s, checker %s", name, a ? "accepts" : e1, c ? "accepts" : e2);
    if (want >= 0) CHECK(a == want, "%s: %s", name, a ? "accepted" : e1);
#ifdef C_ALONE
    if (rule && !a) CHECK(strstr(e1, rule) != NULL, "%s: refused, but for '%s' (checker: '%s')", name, e1, e2);
#else
    (void)rule;
#endif
    if (a) digest_of(b, n, hex);
    if (list) { snprintf(p, sizeof p, "%s/%s.vcol", dir, name); spit(p, b, n); fprintf(list, "%s.vcol %s\n", name, a ? hex : "bad"); }
}

/* ---- all checksums of a changed image made right again */
static void reseal(uint8_t *b, uint64_t n) {
    if (n < 416) return;
    uint64_t hlen = g64(b + 184), ds = g64(b + n - 48), mo = g64(b + n - 32), ml = g64(b + n - 24);
    if (hlen > n || hlen < 344 || ds > n || ds < hlen + 72 || mo > n - 72 || mo < ds || ml > n - 72 - mo || ml < 36) return;
    uint8_t *m = b + mo, *md = b + hlen + 72;
    uint32_t np = g32(m + 4);
    uint64_t pa = g64(m + 16), pl = g64(m + 24);
    if (32 + 80ull * np <= ml) for (uint32_t i = 0; i < np; i++) {
        uint8_t *r = m + 32 + 80ull * i; uint64_t off = g64(r), len = g64(r + 8);
        if (off <= n && len <= n - off) v9_sha256(b + off, len, r + 48);
    }
    if (pa <= n && pl <= n - pa) p32(m + 12, v5_crc(0, b + pa, pl));
    v9_sha256(m, ml, b + 312);
    p32(b + n - 72 + 56, v5_crc(0, m, ml)); p32(b + n - 72 + 60, v5_crc(0, b + n - 72, 60));
    memcpy(b + hlen, b + n - 72, 72);
    v9_sha256(b + ds, n - 72 - ds, b + 136);
    uint32_t k = md[6] | (uint32_t)md[7] << 8; uint64_t mn = ds - hlen - 72;
    if (16 + 32ull * k <= mn) {
        for (uint32_t i = 0; i < k; i++) { uint8_t *d = md + 16 + 32 * i; uint64_t o = g64(d + 8), l = g64(d + 16); if (o <= mn && l <= mn - o) p32(d + 24, v5_crc(0, md + o, l)); }
        p32(md + 8, v5_crc(v5_crc(0, md, 8), md + 16, 32ull * k));
    }
    v9_sha256(md, mn, b + 280); memcpy(b + 96, b + 280, 32);
    v9_sha256(b + 192, hlen - 192, b + 56);
}
/* the bytes of column c in chunk q of partition i */
static uint8_t *rows_at(uint8_t *b, uint64_t n, uint32_t i, uint32_t q, uint32_t col, uint64_t *len, uint8_t **chunk, uint64_t *clen) {
    uint8_t *r = b + g64(b + n - 32) + 32 + 80ull * i, *blk = b + g64(r), *t = blk + g32(r + 36) + (q >> 8) * (8 + 256ull * (r[20] & 15)); uint32_t ow = r[20] & 15, j = q & 255;
    uint64_t a = 0, e = 0;
    if (j) memcpy(&a, t + 8 + (j - 1) * ow, ow);
    memcpy(&e, t + 8 + j * ow, ow);
    uint8_t *c = blk + g64(r + 40) + g64(t) + a, *g = b + g64(b + g64(b + n - 32) + 16) + g32(r + 24) + 8;
    uint32_t nc = g[1], lw = g[3]; uint8_t *at = c + (4 + lw) * nc;
    if (chunk) { *chunk = c; *clen = e - a; }
    for (uint32_t k = 0; k < nc; k++) {
        uint64_t l = 0; memcpy(&l, c + 4 * nc + lw * k, lw);
        if (g32(g + ((4 + nc + 7) & ~7u) - 0 + 16 * k + 12) == col) { *len = l; return at; }
        at += l;
    }
    *len = 0;
    return NULL;
}
static void crcs(uint8_t *b, uint64_t n) {                              /* of every chunk; stops where a damaged image points outside of itself */
#define INSIDE(at, l) ((at) <= n && (uint64_t)(l) <= n - (at))          /* places, not pointers: a pointer outside of the image is already wrong */
    uint64_t m = g64(b + n - 32);
    if (!INSIDE(m, 32)) return;
    uint64_t pa = g64(b + m + 16);
    for (uint32_t i = 0; i < g32(b + m + 4); i++) {
        uint64_t r = m + 32 + 80ull * i;
        if (!INSIDE(r, 80)) return;
        uint64_t blk = g64(b + r), g = pa + g32(b + r + 24) + 8, from = 0;
        if (!INSIDE(g, 4)) return;
        uint32_t ow = b[r + 20] & 15, nc = b[g + 1], lw = b[g + 3];
        for (uint32_t q = 0; q < g32(b + r + 16); q++) {
            uint64_t t = blk + g32(b + r + 36) + (q >> 8) * (8 + 256ull * ow), e = 0;
            if (!INSIDE(t, 8 + ow * 256ull) || ow > 4 || lw > 4) return;
            memcpy(&e, b + t + 8 + (q & 255) * ow, ow); e += g64(b + t);
            uint64_t c = blk + g64(b + r + 40) + from, at = c + (4 + lw) * nc;
            if (!INSIDE(c, (4 + lw) * nc)) return;
            uint32_t h = v5_crc(0, b + c + 4 * nc, lw * nc);
            for (uint32_t k = 0; k < nc; k++) { uint64_t l = 0; memcpy(&l, b + c + 4 * nc + lw * k, lw); if (!INSIDE(at, l)) return; p32(b + c + 4 * k, v5_crc(h, b + at, l)); at += l; }
            from = e;
        }
    }
#undef INSIDE
}

/* ---- input */
static W5In num(const char *name, char nk, int nw, const void *v, uint64_t rows, const uint8_t *valid) { return (W5In){.kind = W5I_NUMBERS, .name = (const uint8_t *)name, .name_len = (uint32_t)strlen(name), .rows = rows, .valid = valid, .nk = nk, .nw = nw, .values = v}; }
static W5In txt(const char *name, const uint8_t *b, const uint64_t *e, uint64_t rows, const uint8_t *valid) { return (W5In){.kind = W5I_TEXT, .name = (const uint8_t *)name, .name_len = (uint32_t)strlen(name), .rows = rows, .valid = valid, .bytes = b, .ends = e}; }
typedef struct { W5In in[24]; uint32_t n; } Tab;
static void *kept[400]; static int nkept;
static void *keep(size_t n) { void *p = calloc(1, n); if (nkept < 400) kept[nkept++] = p; return p; }                    /* until the program ends */
static Tab every_type(uint64_t rows) {
    Tab t = {.n = 0};
    uint8_t *v = (uint8_t *)keep(rows + 1), *raw = (uint8_t *)keep(rows * 64 + 1), *b = (uint8_t *)keep(rows * 24 + 8);
    uint64_t *e = (uint64_t *)keep(rows * 8 + 8), at = 0; uint32_t *cp = (uint32_t *)keep(rows * 4 + 4);
    static const char *const w[] = {"", "a", "Grüße", "数据", "\xF0\x9F\x8E\x84", "twenty-four december", "\n"};
    double *d = (double *)keep(rows * 8 + 8); int64_t *ts = (int64_t *)keep(rows * 8 + 8); float *fl = (float *)keep(rows * 4 + 4);
    for (uint64_t r = 0; r < rows; r++) {
        v[r] = rng() % 5 != 0; cp[r] = rng() % 3 ? 'a' + (uint32_t)(rng() % 20) : 0x1F384; d[r] = (double)(int64_t)rng() / 1e15; fl[r] = (float)d[r]; ts[r] = rng() % 7 ? (int64_t)(rng() % 2000000000) : INT64_MIN;
        const char *s = w[rng() % 7]; memcpy(b + at, s, strlen(s)); at += strlen(s); e[r] = at;
    }
    for (uint64_t i = 0; i < rows * 64; i++) raw[i] = (uint8_t)rng();
    static const char *const nn[] = {"i1", "i2", "i4", "i8", "u1", "u2", "u4", "u8"};
    for (int k = 0; k < 8; k++) t.in[t.n++] = num(nn[k], k < 4 ? 'i' : 'u', 1 << (k & 3), raw, rows, k % 3 == 1 ? v : NULL);
    t.in[t.n++] = num("f2", 'f', 2, raw, rows, NULL); t.in[t.n++] = num("f4", 'f', 4, fl, rows, v); t.in[t.n++] = num("f8", 'f', 8, d, rows, NULL);
    t.in[t.n++] = num("bool", 'b', 1, v, rows, v);
    W5In c = num("char", 'u', 4, NULL, rows, v); c.kind = W5I_CHAR; c.codes = cp; t.in[t.n++] = c;
    c = num("dec", 'i', 8, ts, rows, v); c.kind = W5I_DECIMAL; c.places = 2; t.in[t.n++] = c;
    c = num("time", 'i', 8, ts, rows, NULL); c.kind = W5I_DATETIME; c.unit = 8; t.in[t.n++] = c;
    t.in[t.n++] = txt("text", b, e, rows, NULL); t.in[t.n++] = txt("text?", b, e, rows, v);
    c = txt("image", b, e, rows, v); c.kind = W5I_FILES; c.arr.code = 0xE1; t.in[t.n++] = c;
    static const uint32_t s1[] = {8}, s2[] = {2, 3};
    c = num("vec", 'f', 4, NULL, rows, NULL); c.kind = W5I_ARRAY; c.arr = (W5Arr){.code = 0xE4, .ek = 'i', .ew = 4, .data = raw, .ndim = 1, .shape = s1}; t.in[t.n++] = c;
    c.name = (const uint8_t *)"mat"; c.valid = v; c.arr = (W5Arr){.code = 0xE5, .ek = 'u', .ew = 1, .data = raw, .ndim = 2, .shape = s2}; t.in[t.n++] = c;
    return t;
}
static int hashes_;                                                     /* files with the record vcol.hashes */
static int write_safe(const char *path, const W5In *in, uint32_t n, uint64_t part, uint64_t chunk, char *e) {
    W5Write w; w5_write_defaults(&w); w.safe = 1; w.hashes = hashes_; if (part) w.partition_rows = part;
    w.chunk_bytes = chunk;
    return w5_write(path, in, n, &w, e, 300);
}
static char tmp[600];
static uint8_t *image(const W5In *in, uint32_t n, uint64_t part, uint64_t chunk, uint64_t *len) {
    char e[300] = "";
    if (write_safe(tmp, in, n, part, chunk, e)) { CHECK(0, "write: %s", e); *len = 0; return NULL; }
    return slurp(tmp, len);
}
static char *dumped(const char *path, int safe) {
    char e[300] = "", p[620]; uint64_t n;
    W5Many *s = safe ? w5set_open_safe(path, NULL, NULL, e, sizeof e) : w5set_open(path, 2, e, sizeof e);
    if (!s) { CHECK(0, "open: %s", e); return NULL; }
    snprintf(p, sizeof p, "%s.txt", path);
    FILE *f = fopen(p, "wb");
    int rc = w5_dump(s, NULL, 0, NULL, 0, -1, 1, 0, 0, f, e, sizeof e);
    fclose(f); w5set_close(s);
    CHECK(!rc, "dump: %s", e);
    char *b = (char *)slurp(p, &n);
    remove(p); b[n] = 0;
    return b;
}
static void good(void) {
    static const uint64_t rows[] = {0, 1, 2, 300, 5000}, parts[] = {0, 100, 1000}, chunks[] = {0, 64, 4096};
    char e[300], q[620], nm[80];
    snprintf(q, sizeof q, "%s.plain", tmp);
    for (int g = 0; g < 2; g++) for (int r = 0; r < 5; r++) for (int k = 0; k < 3; k++) {
        if (rows[r] < 100 && k) continue;
        hashes_ = g;
        Tab t = every_type(rows[r]);
        uint64_t n, n2; uint8_t *b = image(t.in, t.n, parts[k], chunks[k], &n);
        if (!b) continue;
        snprintf(nm, sizeof nm, g ? "good-%llu-%d-hashes" : "good-%llu-%d", (unsigned long long)rows[r], k);
        both(nm, b, n, 1, NULL);
        uint8_t *b2 = image(t.in, t.n, parts[k], chunks[k], &n2);
        CHECK(b2 && n2 == n && !memcmp(b, b2, n), "%s: another file for the same input", nm);
        W5Write w; w5_write_defaults(&w);
        CHECK(!w5_write(q, t.in, t.n, &w, e, sizeof e), "%s", e);
        char *x = dumped(tmp, 1), *y = dumped(q, 0), *z = dumped(tmp, 0);
        CHECK(x && y && !strcmp(x, y), "%s: other values than a normal file", nm);
        CHECK(x && z && !strcmp(x, z), "%s: other values in the normal reader", nm);
        free(x); free(y); free(z); free(b); free(b2);
    }
    hashes_ = 0;
    remove(q);
}

/* ---- bad ones: columns changed before the file is put together */
typedef void (*Twist)(W5Col *c, uint32_t n, W5Space *s, W5Enc *e);
static uint8_t *built(const Tab *t, Twist before, Twist after, const W5Ext *x, uint32_t nx, int content, uint64_t *len) {
    char e[300] = ""; W5Opt o; w5_options(&o, -1, 100, 0, 1 << 18, 1, 0); o.safe = 1;
    W5B *b = w5b_build(t->in, t->n, &o, NULL, 0, e, sizeof e);
    uint32_t nc, ns; W5Col *c = w5b_cols(b, &nc); W5Space *s = w5b_spaces(b, &ns);
    if (before) before(c, nc, s, NULL);
    W5Enc *en = w5_enc_new(c, nc, s, ns, &o, 1, 1 << 20);
    if (w5_enc_run(en)) CHECK(0, "encode");
    if (after) after(c, nc, s, en);
    uint8_t *rec = NULL; uint64_t rl = 0; uint32_t kind = 6;
    if (nx && w5_records(x, nx, &rec, &rl, e, sizeof e)) CHECK(0, "%s", e);
    const uint8_t *more[1] = {rec};
    if (w5_assemble(en, w5b_rows(b), content, NULL, &kind, more, &rl, nx ? 1 : 0, tmp, e, sizeof e)) CHECK(0, "%s", e);
    w5_enc_free(en); w5b_free(b); free(rec);
    return slurp(tmp, len);
}
static uint32_t role(W5Col *c, uint32_t n, int r) { for (uint32_t i = 0; i < n; i++) if (c[i].role == r) return i; return 0; }
#define TWIST(name, body) static void name(W5Col *c, uint32_t n, W5Space *s, W5Enc *e) { (void)c; (void)n; (void)s; (void)e; body; }
static const int64_t k5[8] = {5, 6, 7, 8};
static uint8_t junk[600] = "{\"x\": 1}";
TWIST(t_model, w5_model(e, 1, (const uint8_t *)k5, 32))
TWIST(t_stage, c[0].stages = 3)
TWIST(t_stage_kid, c[role(c, n, 2)].stages |= 4)
TWIST(t_quality, c[0].quality = 1)
TWIST(t_order, c[0].order = 1)
TWIST(t_target, c[0].target = 1.5)
TWIST(t_tail, c[0].tail = junk; c[0].tail_len = 8)
TWIST(t_unit, c[0].tail = (uint8_t *)"{\"datetime\": \"xs\"}"; c[0].tail_len = 18)
TWIST(t_unit2, c[0].tail = (uint8_t *)"{\"datetime\":\"us\"}"; c[0].tail_len = 17)
TWIST(t_dup, c[1].name = c[0].name; c[1].name_len = c[0].name_len)
TWIST(t_zero, c[0].name = (uint8_t *)"a\0b"; c[0].name_len = 3)
TWIST(t_utf, c[0].name = (uint8_t *)"a\xFF"; c[0].name_len = 2)
TWIST(t_nulls, c[0].nulls = 1)
TWIST(t_label, c[0].dtype = 0xE8; c[0].elem = 0x50)
TWIST(t_role, c[role(c, n, 1)].role = 14)
TWIST(t_kid_nulls, c[role(c, n, 2)].nulls = 1)
TWIST(t_kid_type, uint32_t i = role(c, n, 1); c[i].dtype = c[i].elem = 0x40)
TWIST(t_kid_name, c[role(c, n, 1)].name = (uint8_t *)"x"; c[role(c, n, 1)].name_len = 1)
TWIST(t_places, c[0].dtype = 0xC0004013u; c[0].elem = 0x43)
TWIST(t_rank, c[0].dtype = 0xE5)
TWIST(t_bool_vec, c[0].elem = 0x30)

static void refused(const char *rule, const char *name, const Tab *t, Twist a, Twist b) {
    char nm[100]; uint64_t n; uint8_t *f = built(t, a, b, NULL, 0, 0, &n);
    snprintf(nm, sizeof nm, "bad-%s-%s", rule, name);
    both(nm, f, n, 0, NULL); free(f);
}
/* one value changed, its checksums right */
static void value(const char *name, const W5In *in, uint32_t cols, uint32_t col, uint64_t at, const void *v, uint64_t nv, const char *says) {
    char nm[100]; uint64_t n, l; uint8_t *b = image(in, cols, 0, 0, &n);
    snprintf(nm, sizeof nm, "good-value-%s", name);
    both(nm, b, n, 1, NULL);
    uint8_t *x = NULL;
    for (uint32_t i = 0; i < g32(b + g64(b + n - 32) + 4) && !x; i++) x = rows_at(b, n, i, 0, col, &l, NULL, NULL);
    CHECK(x && at + nv <= l, "%s: no such value", name);
    if (x) memcpy(x + at, v, nv);
    crcs(b, n); reseal(b, n);
    snprintf(nm, sizeof nm, "bad-3-%s", name);
    both(nm, b, n, 0, says); free(b);
}
static void bad(void) {
    char e[300] = ""; uint64_t n, l;
    static int32_t x[900]; static uint8_t v[900], bo[900]; static uint32_t cp[900]; static float fl[900]; static double dd[900];
    for (int i = 0; i < 900; i++) { x[i] = i * 7 - 300; v[i] = i % 3 != 0; bo[i] = i & 1; cp[i] = 'a' + i % 26; fl[i] = (float)i; dd[i] = i; }
    static int64_t ts[900]; for (int i = 0; i < 900; i++) ts[i] = i;
    Tab one = {{num("x", 'i', 4, x, 900, NULL)}, 1}, two = {{num("x", 'i', 4, x, 900, NULL), num("y", 'i', 4, x + 1, 899, NULL)}, 2};
    two.in[0].rows = 899;
    Tab nul = {{num("x", 'i', 4, x, 900, v)}, 1}, tim = {{num("t", 'i', 8, ts, 900, NULL)}, 1};
    tim.in[0].kind = W5I_DATETIME; tim.in[0].unit = 8;
    uint8_t by[] = "one\xC3\xA9two"; uint64_t en[] = {3, 5, 8, 8}; uint8_t tv[] = {1, 1, 1, 0};
    Tab te = {{txt("s", by, en, 4, NULL)}, 1}, tn = {{txt("s", by, en, 4, tv)}, 1};
    static const uint32_t s4[] = {4};
    Tab ve = {{num("v", 'i', 4, NULL, 200, NULL)}, 1}; ve.in[0].kind = W5I_ARRAY; ve.in[0].arr = (W5Arr){.code = 0xE4, .ek = 'i', .ew = 4, .data = x, .ndim = 1, .shape = s4};
    /* structure */
    uint8_t *b = image(one.in, 1, 0, 0, &n); uint8_t *c = (uint8_t *)malloc(n + 4096);
#define BYTES(name, rule, seal, ...) do { memcpy(c, b, n); __VA_ARGS__; if (seal) reseal(c, n); both(name, c, n, 0, rule); } while (0)
    BYTES("bad-S2-version", NULL, 0, c[49] = '1');
    BYTES("bad-S3-ecc1", "S3", 1, c[88] = 1);
    BYTES("bad-S3-ecc2", "S3", 1, c[135] = 1);
    BYTES("bad-S3-ecc3", "S3", 1, c[170] = 1);
    BYTES("bad-S4-footer", NULL, 0, c[g64(c + 184) + 6] = 1);
    BYTES("bad-S6-copy", NULL, 0, c[96] ^= 1);
    BYTES("bad-S7-content", "S7", 1, c[210] = 1);
    BYTES("bad-S11-special", "S11", 1, c[226] = 1);
    BYTES("bad-S11-null", "S11", 1, c[230] = 1);
    BYTES("bad-S16-block", NULL, 1, uint8_t *r = c + g64(c + n - 32) + 32; CHECK(c[g64(r) + g64(r + 8) - 1] == 0, "no padding"); c[g64(r) + g64(r + 8) - 1] = 1);
    BYTES("bad-S16-table", NULL, 1, uint8_t *r = c + g64(c + n - 32) + 32; c[g64(r) + g64(r + 40) - 1] = 1);
    BYTES("bad-S16-meta", NULL, 1, uint64_t q = g64(c + n - 48); if (c[q - 1] == 0) c[q - 1] = 1);
    BYTES("bad-crc-chunk", "CRC", 1, uint8_t *r = c + g64(c + n - 32) + 32; c[g64(r) + g64(r + 40)] ^= 1);
    BYTES("bad-crc-value", "CRC", 1, uint8_t *z = rows_at(c, n, 0, 0, 0, &l, NULL, NULL); z[5] ^= 1);
    BYTES("bad-digest-value", "digest", 0, uint8_t *z = rows_at(c, n, 0, 0, 0, &l, NULL, NULL); z[5] ^= 1; crcs(c, n));
    memcpy(c, b, n); both("bad-short", c, n - 8, 0, NULL); both("bad-none", c, 0, 0, NULL); memset(c + n, 0, 8); both("bad-longer", c, n + 8, 0, NULL);
    free(b); free(c);
    /* S1 */
    free(image(one.in, 1, 0, 0, &n));
    CHECK(!w5_fec_add(tmp, 10, e, sizeof e), "%s", e); b = slurp(tmp, &n); CHECK(!main_says(b, n, 0, e) && strstr(e, "S1"), "FEC: %s", e);
    if (list) { char p[600]; snprintf(p, sizeof p, "%s/bad-S1-fec.vcol", dir); spit(p, b, n); fprintf(list, "bad-S1-fec.vcol bad\n"); }
    free(b); free(image(one.in, 1, 0, 0, &n));
    W5Write w; w5_write_defaults(&w); CHECK(!w5_append(tmp, one.in, 1, &w, NULL, e, sizeof e), "%s", e); b = slurp(tmp, &n); CHECK(!main_says(b, n, 0, e) && strstr(e, "S1"), "container: %s", e);
    if (list) { char p[600]; snprintf(p, sizeof p, "%s/bad-S1-container.vcol", dir); spit(p, b, n); fprintf(list, "bad-S1-container.vcol bad\n"); }
    free(b);
    /* what the normal writer makes */
    static int32_t same[900]; Tab co = {{num("x", 'i', 4, same, 900, NULL)}, 1};
    w.level = -1; CHECK(!w5_write(tmp, co.in, 1, &w, e, sizeof e), "%s", e); b = slurp(tmp, &n); both("bad-S14-raw", b, n, 0, NULL); free(b);
    w5_write_defaults(&w); CHECK(!w5_write(tmp, one.in, 1, &w, e, sizeof e), "%s", e); b = slurp(tmp, &n); both("bad-profile", b, n, 0, NULL); free(b);
    w.cluster_by = (const uint8_t *)"x"; w.cluster_len = 1; w.level = -1; CHECK(!w5_write(tmp, one.in, 1, &w, e, sizeof e), "%s", e); b = slurp(tmp, &n); both("bad-S7-sorted", b, n, 0, NULL); free(b);
    /* S8 */
    static const struct { const char *name; int col, crit, foll; const char *what; } xs[] = {{"my.thing", -1, 0, 1, "name"}, {"vcol.hashes", 0, 0, 1, "column"}, {"vcol.hashes", -1, 1, 1, "critical"}, {"vcol.hashes", -1, 0, 0, "flag"}};
    for (int k = 0; k < 4; k++) {
        W5Ext q = {(const uint8_t *)xs[k].name, (uint32_t)strlen(xs[k].name), xs[k].col, xs[k].crit, xs[k].foll, (const uint8_t *)"abcd", 4}; char nm[80];
        b = built(&one, NULL, NULL, &q, 1, 0, &n); snprintf(nm, sizeof nm, "bad-S8-%s", xs[k].what); both(nm, b, n, 0, "S8"); free(b);
    }
    /* 4.1: vcol.hashes, everything else right */
    hashes_ = 1;
    b = image(one.in, 1, 100, 64, &n); hashes_ = 0; both("good-hashes", b, n, 1, NULL); c = malloc(n);
#define RECORD(name, ...) do { memcpy(c, b, n); uint8_t *md = c + g64(c + 184) + 72, *x = md + g64(md + 16 + 96 + 8), *r = x + 51; uint64_t len = g32(x + 36); (void)len; CHECK(!memcmp(r, "HSH5", 4), "no record"); \
        __VA_ARGS__; reseal(c, n); both("bad-4.1-" name, c, n, 0, "vcol.hashes"); } while (0)
    RECORD("magic", r[0] = 'X'); RECORD("version", r[4] = 2); RECORD("kind", r[5] = 2); RECORD("zero", r[7] = 1); RECORD("parts", r[8]++); RECORD("zero2", r[12] = 1);
    RECORD("programs", r[16] ^= 1); RECORD("first", r[48]++); RECORD("count", r[56]++); RECORD("shift", r[60]++); RECORD("shift17", r[60] = 17); RECORD("zero3", r[61] = 1);
    RECORD("tables", r[48 + 16 * g32(r + 8)] ^= 1); RECORD("last", r[len - 1] ^= 1);
    free(c); free(b);
    /* S9: the descriptions of two time columns in the other order */
    Tab tt = {{tim.in[0], tim.in[0]}, 2}; tt.in[1].name = (const uint8_t *)"u";
    b = image(tt.in, 2, 0, 0, &n); { uint8_t *md = b + g64(b + 184) + 72, *cm = md + g64(md + 16 + 32 + 8); uint32_t a1 = g32(cm + 32), a2 = g32(cm + 72); CHECK(a1 && a2, "no extras"); p32(cm + 32, a2); p32(cm + 72, a1); reseal(b, n); both("bad-S9-order", b, n, 0, "S9"); } free(b);
    /* S14: two columns that are given each other's values */
    Tab sm = two; sm.in[0].rows = sm.in[1].rows = 50;
    b = image(sm.in, 2, 0, 0, &n); { uint8_t *g = b + g64(b + g64(b + n - 32) + 16) + 8; CHECK(g[1] == 2, "not in one partition"); p32(g + 8 + 12, 1); p32(g + 8 + 28, 0); reseal(b, n); both("bad-S14-swapped", b, n, 0, "S14"); } free(b);
    refused("S10", "model", &one, NULL, t_model); refused("S12", "stage", &one, NULL, t_stage); refused("S12", "kid", &te, NULL, t_stage_kid);
    refused("S15", "twice", &two, t_dup, NULL); refused("S15", "zero", &one, t_zero, NULL); refused("S15", "utf8", &one, t_utf, NULL); refused("S15", "hidden", &nul, t_kid_name, NULL);
    refused("3", "quality", &one, t_quality, NULL); refused("3", "order", &one, t_order, NULL); refused("3", "target", &one, t_target, NULL); refused("3", "tail", &one, t_tail, NULL);
    refused("3", "unit", &tim, t_unit, NULL); refused("3", "unit2", &tim, t_unit2, NULL); refused("3", "nulls", &one, t_nulls, NULL); refused("3", "nulls2", &tim, t_nulls, NULL);
    refused("3", "labels", &(Tab){{num("x", 'u', 1, bo, 900, NULL)}, 1}, t_label, NULL); refused("3", "role", &nul, t_role, NULL); refused("3", "kidnulls", &te, t_kid_nulls, NULL);
    refused("3", "kidtype", &nul, t_kid_type, NULL); refused("3", "places", &tim, t_places, NULL); refused("3", "rank", &ve, t_rank, NULL); refused("3", "boolvec", &ve, t_bool_vec, NULL);
    /* values */
    uint8_t two_ = 2, hi = 0x80, cc = 0xC3, zz = 0; uint64_t q; int32_t minus = -5; uint32_t sur = 0xD800, big = 0x110000;
    value("bool", (W5In[]){num("b", 'b', 1, bo, 900, NULL)}, 1, 0, 7, &two_, 1, "bool");
    value("valid", nul.in, 1, 1, 4, &two_, 1, "validity");
    value("undernull", nul.in, 1, 0, 0, &minus, 4, "under a null");
    value("nullcount", nul.in, 1, 1, 1, &zz, 1, NULL);
    W5In ch = num("c", 'u', 4, NULL, 900, NULL); ch.kind = W5I_CHAR; ch.codes = cp; value("char7", &ch, 1, 0, 3, &hi, 1, "character");
    cp[5] = 0x1F384; value("surrogate", &ch, 1, 0, 8, &sur, 4, "character"); value("charbig", &ch, 1, 0, 8, &big, 4, "character");
    value("nat", tim.in, 1, 0, 8, (const uint64_t[]){1ull << 63}, 8, "nulls");
    q = 1; value("endsfall", te.in, 1, 1, 8, &q, 8, "fall"); q = 7; value("lastend", te.in, 1, 1, 24, &q, 8, NULL); q = 9; value("endover", te.in, 1, 1, 24, &q, 8, NULL);
    q = 4; value("split", te.in, 1, 1, 8 - 8, &q, 8, "UTF-8"); value("utf8", te.in, 1, 2, 0, &hi, 1, "UTF-8"); value("utf8end", te.in, 1, 2, 7, &cc, 1, "UTF-8");
    q = 6; value("nullbytes", tn.in, 1, 2, 16, &q, 8, "under a null");
    /* level tables: the smallest value of a chunk said to be larger */
    b = image(one.in, 1, 0, 256, &n); { uint8_t *r = b + g64(b + n - 32) + 32, *t = b + g64(r); CHECK(r[21] == 4, "no level table"); int64_t lo = (int64_t)g64(t + 16) + 1; memcpy(t + 16, &lo, 8); reseal(b, n); both("bad-level-table", b, n, 0, "level table"); } free(b);
    /* NaN only on request */
    fl[3] = 0.0f / 0.0f * 0; memcpy(&fl[3], (const uint32_t[]){0x7FC00000}, 4); memcpy(&dd[4], (const uint64_t[]){0x7FF0000000000000ull}, 8);
    uint16_t hf[4] = {0, 0x7C00, 0x3C00, 1};
    W5In nn[3] = {num("f", 'f', 4, fl, 900, NULL), num("d", 'f', 8, dd, 900, NULL), num("h", 'f', 2, hf, 4, NULL)};
    for (int k = 0; k < 3; k++) { char e2[300] = ""; b = image(&nn[k], 1, 0, 0, &n); both(k == 0 ? "good-nan-f4" : k == 1 ? "good-inf-f8" : "good-inf-f2", b, n, 1, NULL); CHECK(!main_says(b, n, 1, e) && strstr(e, "NaN") && !check_says(b, n, 1, e2), "NaN: %s, %s", e, e2); free(b); }
    /* what the writer refuses */
    W5In lb = num("l", 'u', 4, NULL, 2, NULL); lb.kind = W5I_LABELS; CHECK(write_safe(tmp, &lb, 1, 0, 0, e) && strstr(e, "labels"), "%s", e);
    lb.kind = W5I_DOCS; CHECK(write_safe(tmp, &lb, 1, 0, 0, e) && strstr(e, "documents"), "%s", e);
    static const uint32_t shapes[] = {1, 2}; ve.in[0].rows = 2; ve.in[0].arr.shape = NULL; ve.in[0].arr.shapes = shapes; CHECK(write_safe(tmp, ve.in, 1, 0, 0, e) && strstr(e, "one shape"), "%s", e);
    w5_write_defaults(&w); w.safe = 1; w.fec_pct = 5; CHECK(w5_write(tmp, one.in, 1, &w, e, sizeof e) && strstr(e, "error correction"), "%s", e);
    free(image(one.in, 1, 0, 0, &n)); w.fec_pct = 0; CHECK(w5_append(tmp, one.in, 1, &w, NULL, e, sizeof e) && strstr(e, "not changed in place"), "%s", e);
}
static void options(void) {
    char e[300] = ""; uint64_t n; Tab t = every_type(300);
    free(image(t.in, t.n, 0, 0, &n));
    VuSchema s = {0};
    CHECK(!vu_schema_read(tmp, &s, e, sizeof e), "%s", e);
    W5SafeOpt o = {.schema = &s}; W5Many *m = w5set_open_safe(tmp, &o, NULL, e, sizeof e); CHECK(m != NULL, "schema: %s", e); w5set_close(m);
    strcpy(s.f[0].type, "i2"); CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "schema"), "%s", e); strcpy(s.f[0].type, "i1");
    s.n--; CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "schema"), "%s", e); s.n++; vu_schema_free(&s); o.schema = NULL;
    o.limits.max_file_bytes = n - 1; CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "limit"), "%s", e);
    o.limits.max_file_bytes = n; o.limits.max_rows = 299; CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "limit"), "%s", e);
    o.limits.max_rows = 300; o.limits.max_columns = t.n; CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "limit"), "%s", e);
    o.limits.max_columns = 100; o.limits.max_decoded = 1000; CHECK(!w5set_open_safe(tmp, &o, NULL, e, sizeof e) && strstr(e, "limit"), "%s", e);
    o.limits.max_decoded = n; m = w5set_open_safe(tmp, &o, NULL, e, sizeof e); CHECK(m != NULL, "%s", e);
    /* the file is gone: the table is a copy */
    char *x = dumped(tmp, 0), p[620]; spit(tmp, (const uint8_t *)"gone", 4); snprintf(p, sizeof p, "%s.txt", tmp);
    FILE *f = fopen(p, "wb"); CHECK(m && !w5_dump(m, NULL, 0, NULL, 0, -1, 1, 0, 0, f, e, sizeof e), "%s", e); fclose(f); w5set_close(m);
    char *y = (char *)slurp(p, &n); y[n] = 0; CHECK(x && !strcmp(x, y), "values after the file changed"); free(x); free(y); remove(p);
    CHECK(!w5set_open_safe(tmp, NULL, NULL, e, sizeof e), "four bytes"); CHECK(!w5set_open_safe("/dev/null", NULL, NULL, e, sizeof e), "a device");
    /* a normal file */
    W5Write w; w5_write_defaults(&w); CHECK(!w5_write(tmp, t.in, t.n, &w, e, sizeof e), "%s", e);
    CHECK(!w5set_open_safe(tmp, NULL, NULL, e, sizeof e), "a compressed file");
}
static void signatures(void) {
    char e[300] = "", k1[620], p1[620], k2[620], p2[620], sg[620], out[4200], f1[65], f2[65], fp[65]; uint64_t n;
    snprintf(k1, sizeof k1, "%s.k1", tmp); snprintf(p1, sizeof p1, "%s.p1", tmp); snprintf(k2, sizeof k2, "%s.k2", tmp); snprintf(p2, sizeof p2, "%s.p2", tmp); snprintf(sg, sizeof sg, "%s.sig", tmp);
    CHECK(!w5_keygen(k1, p1, NULL, f1, e, sizeof e) && !w5_keygen(k2, p2, NULL, f2, e, sizeof e), "%s", e);
    Tab t = every_type(40); uint8_t *b = image(t.in, t.n, 0, 0, &n);
    const char *both_[] = {p2, p1}; W5SafeOpt o = {.keys = both_, .nkeys = 2};
    CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && !fp[0], "no signature file");
    CHECK(!w5_sign(tmp, k1, NULL, NULL, out, sizeof out, e, sizeof e), "%s", e);
    W5Many *m = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(m && !strcmp(fp, f1), "signed: %s", e); w5set_close(m);
    o.nkeys = 1; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "another key") && !fp[0], "%s", e);
    o.nkeys = 0; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "trusted"), "%s", e);
    m = w5set_open_safe(tmp, NULL, fp, e, sizeof e); CHECK(m && !fp[0], "not asked for: %s", e); w5set_close(m);
    o.nkeys = 2; Tab u = every_type(41); free(image(u.in, u.n, 0, 0, &n));                      /* a good file, but not the one that was signed */
    CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "not the one"), "%s", e);
    W5Write w; w5_write_defaults(&w); CHECK(!w5_write(tmp, t.in, t.n, &w, e, sizeof e) && !w5_sign(tmp, k2, NULL, NULL, out, sizeof out, e, sizeof e), "%s", e);
    CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && !fp[0], "signed, but not a safe file");
    (void)f2;
    free(b); remove(k1); remove(p1); remove(k2); remove(p2); remove(sg);
}
/* bytes changed at random; half of the time all checksums are made right again, so that the change gets as far as it can */
static void damaged(int many) {
    int yes = 0; Tab t[3] = {every_type(3), every_type(40), every_type(300)};
    uint64_t n[5]; uint8_t *src[5];
    for (int k = 0; k < 3; k++) src[k] = image(t[k].in, t[k].n, k == 2 ? 100 : 0, k == 2 ? 128 : 0, &n[k]);
    src[3] = image(t[1].in + 15, 3, 0, 0, &n[3]);
    hashes_ = 1; src[4] = image(t[1].in, t[1].n, 20, 64, &n[4]); hashes_ = 0;
    for (int i = 0; i < many; i++) {
        int k = (int)(rng() % 5); uint8_t *b = (uint8_t *)malloc(n[k]); memcpy(b, src[k], n[k]);
        uint64_t hlen = g64(b + 184), ds = g64(b + n[k] - 48), mo = g64(b + n[k] - 32);
        for (int j = 1 + (int)(rng() % 3); j; j--) {
            uint64_t a = 0, z = n[k];
            switch (rng() % 5) { case 0: a = 192; z = hlen; break; case 1: a = hlen + 72; z = ds; break; case 2: a = g64(b + mo + 16); z = n[k]; break; case 3: a = ds; z = mo; break; default: break; }
            if (z > n[k] || a >= z) { a = 0; z = n[k]; }
            uint64_t at = a + rng() % (z - a);
            switch (rng() % 4) { case 0: b[at] ^= (uint8_t)(1u << rng() % 8); break; case 1: b[at] = (uint8_t)rng(); break; case 2: b[at] = (uint8_t)(b[at] + 1); break; default: { uint64_t from = rng() % n[k], l = 1 + rng() % 8; if (from + l <= n[k] && at + l <= n[k]) memmove(b + at, b + from, l); } }
        }
        int how = (int)(rng() % 4);
        if (how) { if (how == 2 && g64(b + n[k] - 32) == mo && !memcmp(b + mo, src[k] + mo, n[k] - mo)) crcs(b, n[k]); reseal(b, n[k]); }
        char nm[60]; snprintf(nm, sizeof nm, "damaged-%05d", i);
        char e[300]; yes += main_says(b, n[k], 0, e);
        both(nm, b, n[k], -1, NULL); free(b);
    }
    for (int k = 0; k < 5; k++) free(src[k]);
    printf("%d damaged files, %d of them still valid\n", many, yes);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *base = argc > 1 ? argv[1] : getenv("TMPDIR");
    if (!base || !strcmp(base, "/tmp")) base = ".";
    snprintf(dir, sizeof dir, "%s", base);
    const char *t = getenv("TMPDIR");                                   /* the file that is written again and again; on a disk each of its fsyncs takes time */
    snprintf(tmp, sizeof tmp, "%s/safe_test_%d.vcol", t && *t && strcmp(t, "/tmp") ? t : dir, v9_getpid());
    if (argc > 1) { char p[600]; v9_mkdir(dir); snprintf(p, sizeof p, "%s/verdicts.txt", dir); if (!(list = fopen(p, "wb"))) { perror(p); return 1; } }
    if (argc > 3) rs ^= strtoull(argv[3], NULL, 0) * 0xD1342543DE82EF95ull;
    good(); bad(); options(); signatures(); damaged(argc > 2 ? atoi(argv[2]) : 3000);
    if (list) fclose(list);
    remove(tmp);
    while (nkept) free(kept[--nkept]);
    printf("safe files: %d checks passed, %d failed\n", good_, bad_);
    return bad_ != 0;
}
