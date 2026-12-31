/* Safe files (SPEC-SAFE.md): good ones, one bad one for every rule, and many damaged at random with their checksums made right again. The safe open of the library and the
 * independent checker must give the same verdict and the same bytes. With a directory as argument all files are left there, with a list of verdicts, for the Rust reader:
 *   safe [DIR [HOW_MANY_DAMAGED [SEED]]] */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/utils/checks/check.h"
#include "../backend/utils/config/config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef C_ALONE                                                          /* the rules in C must hold without the reader in Rust, too. Only here is it left out */
int vcol_safe_check(const uint8_t *p, size_t n, const VcolSafeOpt *o, VcolSafeFound *f, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)f; (void)err; (void)errlen; return 1; }
int64_t vcol_safe_unseal(const uint8_t *p, size_t n, const uint8_t *k, uint8_t *out, char *err, size_t errlen) { (void)p; (void)n; (void)k; (void)out; (void)err; (void)errlen; return -1; }
int64_t vcol_safe_unseal_with(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)out; (void)err; (void)errlen; return -1; }
int64_t vcol_safe_reveal(const uint8_t *p, size_t n, const VcolSafeOpt *o, uint8_t *out, VcolSafeFound *f, char *err, size_t errlen) { (void)p; (void)n; (void)o; (void)out; (void)f; (void)err; (void)errlen; return -1; }
VcolSafeParts *vcol_safe_parts_open(const char *path, const VcolSafeOpt *o, VcolSafeFound *f, char *err, size_t errlen) { (void)path; (void)o; (void)f; (void)err; (void)errlen; return NULL; }
int vcol_safe_parts_table(const VcolSafeParts *f, uint64_t k, uint64_t *rows, uint64_t *columns, char *name, size_t room) { (void)f; (void)k; (void)rows; (void)columns; (void)name; (void)room; return 1; }
int vcol_safe_parts_read(const VcolSafeParts *f, void *out, size_t n, uint64_t off, char *err, size_t errlen) { (void)f; (void)out; (void)n; (void)off; (void)err; (void)errlen; return -1; }
void vcol_safe_parts_close(VcolSafeParts *f) { (void)f; }
int vcol_safe_programs(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen) { (void)p; (void)n; (void)digest; (void)err; (void)errlen; return -1; }
int vcol_safe_dataset(const uint8_t *p, size_t n, uint8_t digest[32], char *err, size_t errlen) { (void)p; (void)n; (void)digest; (void)err; (void)errlen; return -1; }
int vcol_safe_here(void) { return 0; }
int vcol_safe_config(VcolSafeRead r, void *c, uint64_t n, VcolSafeConfig *o, char *err, size_t errlen) { (void)r; (void)c; (void)n; (void)o; (void)err; (void)errlen; return -1; }
int vcol_safe_list(const uint8_t *p, size_t n, uint64_t files, uint64_t low, uint64_t end, int package, char *err, size_t errlen) { (void)p; (void)n; (void)files; (void)low; (void)end; (void)package; (void)err; (void)errlen; return -1; }
int vcol_safe_package(VcolSafeRead r, void *c, uint64_t n, VcolSafePackage *o, char *err, size_t errlen) { (void)r; (void)c; (void)n; (void)o; (void)err; (void)errlen; return -1; }
int vcol_safe_part(VcolSafeRead r, void *c, uint64_t n, VcolSafePart *o, char *err, size_t errlen) { (void)r; (void)c; (void)n; (void)o; (void)err; (void)errlen; return -1; }
int vcol_safe_filelog(const uint8_t *p, size_t n, VcolSafeLog *out, char *err, size_t errlen) { (void)p; (void)n; (void)out; (void)err; (void)errlen; return -1; }
int vcol_lepton_here(void) { return 0; }
uint64_t vcol_lepton_pack(const uint8_t *p, uint64_t n, uint8_t *out) { (void)p; (void)n; (void)out; return 0; }
int vcol_lepton_unpack(const uint8_t *p, uint64_t n, uint8_t *out, uint64_t size) { (void)p; (void)n; (void)out; (void)size; return -1; }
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
    int64_t image = v5c_signed(b, n, err, 300);
    if (image < 0) return 0;
    V5cFile *f = v5c_open_buf(b, (uint64_t)image, 0 | V5C_KNOWS, err, 300);
    int ok = f && !v5c_verify(f, err, 300) && !v5c_safe(f, no_nan, err, 300);
    if (f) v5c_close(f);
    return ok;
}
/* a digest over the bytes of every column, hidden ones too: what the Rust reader must get */
static void digest_of(const uint8_t *b, uint64_t n, char hex[65]) {
    char e[300] = ""; uint8_t dg[32];
    int64_t image = v5c_signed(b, n, e, sizeof e);
    V5cFile *f = image < 0 ? NULL : v5c_open_buf(b, (uint64_t)image, 0 | V5C_KNOWS, e, sizeof e);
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
static int old_;                                                        /* images of footer version 5, made from those that the writer makes */
static void both(const char *name, const uint8_t *b, uint64_t n, int want, const char *rule) {
    char e1[300] = "", e2[300] = "", hex[65] = "-", p[600], v5[120];
    if (old_) { snprintf(v5, sizeof v5, "v5-%s", name); name = v5; }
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

/* ---- all checksums of a changed image made right again. The digests of version 6 are written down here once more, from SPEC.md 19.2.1 alone */
static void tagged(int tag, const uint8_t *p, uint64_t n, uint8_t out[32]) {      /* a negative tag: none */
    if (tag < 0) { v9_sha256(p, n, out); return; }
    uint8_t *x = (uint8_t *)malloc(n + 1);
    x[0] = (uint8_t)tag; if (n) memcpy(x + 1, p, n);
    v9_sha256(x, n + 1, out); free(x);
}
static int is6(const uint8_t *b, uint64_t n) { return b[n - 68] == 6; }
static void rehash(uint8_t *b, uint64_t n) {                            /* the record vcol.hashes; stops where a damaged image points outside of itself. After crcs, before reseal */
#define INSIDE(at, l) ((at) <= n && (uint64_t)(l) <= n - (at))
    if (n < 552) return;
    uint64_t md = g64(b + vcol_hdr_at(b)) + 72, m = g64(b + n - 32), x = 0;
    if (!INSIDE(md, 16) || !INSIDE(m, 32)) return;
    for (uint32_t i = 0, k = b[md + 6]; i < k && INSIDE(md + 16 + 32ull * i, 32); i++) if (g32(b + md + 16 + 32 * i) == 6) x = md + g64(b + md + 16 + 32 * i + 8);
    if (!x || !INSIDE(x, 16)) return;
    const uint64_t r = x + 16 + 24ull * g32(b + x + 4) + 11;               /* the first record; those of a partition file may follow it */
    if (!INSIDE(r, 48) || memcmp(b + r, "HSH5", 4)) return;
    uint64_t np = g32(b + m + 4), pa = g64(b + m + 16), pl = g64(b + m + 24), list = r + 48 + 16 * np;
    if (INSIDE(pa, pl)) tagged(is6(b, n) ? 0 : -1, b + pa, pl, b + r + 16);
    for (uint64_t i = 0; i < np; i++) {
        uint64_t e = m + 32 + 80 * i, d = r + 48 + 16 * i;
        if (!INSIDE(e, 80) || !INSIDE(d, 16)) return;
        uint64_t off = g64(b + e), len = g64(b + e + 8), chunks = g32(b + e + 16), ow = b[e + 20] & 15, table = g32(b + e + 36), blobs = g64(b + e + 40), first = g64(b + d), s = b[d + 12];
        if (!INSIDE(off, len) || blobs > len || ow > 4 || s > 16 || first > n) return;
        uint64_t from = 0, to = blobs;
        for (uint64_t g = 0; g < g32(b + d + 8); g++) {                  /* 0: what is before the chunks */
            if (g) {
                uint64_t q = g << s, t = off + table + (q >> 8) * (8 + 256 * ow), v = 0;
                from = to; to = len;
                if (q < chunks) {
                    if (!INSIDE(t, 8 + 256 * ow)) return;
                    if (q & 255) memcpy(&v, b + t + 8 + ((q & 255) - 1) * ow, ow);
                    to = blobs + v + g64(b + t);
                }
            }
            uint64_t h = list + 32 * (first + g);
            if (from > to || to > len || !INSIDE(h, 32)) return;
            tagged(is6(b, n) ? 0 : -1, b + off + from, to - from, b + h);
        }
    }
#undef INSIDE
}
/* of the partition that a record describes; as it was when its chunk table points outside */
static void part_digest6(const uint8_t *b, uint64_t n, const uint8_t *rec, uint8_t out[32]) {
    uint64_t off = g64(rec), len = g64(rec + 8), chunks = g32(rec + 16), ow = rec[20] & 15, su = rec[20] >> 4, one = ow + (rec[21] & 1), s = rec[21] >> 3, table = g32(rec + 36), blobs = g64(rec + 40);
    uint64_t groups = (chunks + (1ull << s) - 1) >> s, from = 0, to = blobs;
    if (off > n || len > n - off || blobs > len || ow > 4 || !groups || groups > len / 8 + 1) return;
    uint8_t *all = (uint8_t *)malloc(32 * (groups + 1));
    for (uint64_t g = 0; g <= groups; g++) {
        if (g) {
            uint64_t q = g << s, t = table + (q >> 8) * (8 + 256 * one), v = 0;
            from = to; to = len;
            if (q < chunks) {
                if (t > len || 8 + 256 * one > len - t) { free(all); return; }
                if (q & 255) memcpy(&v, b + off + t + 8 + ((q & 255) - 1) * ow, ow);
                to = blobs + (v << su) + g64(b + off + t);
            }
        }
        if (from > to || to > len) { free(all); return; }
        tagged(0, b + off + from, to - from, all + 32 * g);
    }
    tagged(1, all, 32 * (groups + 1), out); free(all);
}
static void reseal_as(uint8_t *b, uint64_t n, int tree) {
    uint8_t *const at = b + vcol_hdr_at(b);                             /* the image header */
    if (n < 552) return;
    uint64_t hlen = g64(b + vcol_hdr_at(b)), ds = g64(b + n - 48), mo = g64(b + n - 32), ml = g64(b + n - 24);
    if (hlen > n || hlen < 480 || ds > n || ds < hlen + 72 || mo > n - 72 || mo < ds || ml > n - 72 - mo || ml < 36) return;
    uint8_t *m = b + mo, *md = b + hlen + 72;
    uint32_t np = g32(m + 4);
    uint64_t pa = g64(m + 16), pl = g64(m + 24);
    if (32 + 80ull * np <= ml) for (uint32_t i = 0; i < np; i++) {
        uint8_t *r = m + 32 + 80ull * i; uint64_t off = g64(r), len = g64(r + 8);
        if (tree) part_digest6(b, n, r, r + 48); else if (off <= n && len <= n - off) v9_sha256(b + off, len, r + 48);
    }
    const uint32_t nm = g32(m + 8);
    if (32 + 80ull * np + 64ull * nm <= ml) for (uint32_t i = 0; i < nm; i++) {
        uint8_t *r = m + 32 + 80ull * np + 64ull * i; uint64_t off = g64(r), len = g64(r + 8);
        if (off <= n && len <= n - off) tagged(tree ? 0 : -1, b + off, len, r + 32);
    }
    if (pa <= n && pl <= n - pa) p32(m + 12, v5_crc(0, b + pa, pl));
    v9_sha256(m, ml, at + 168);
    p32(b + n - 72 + 56, v5_crc(0, m, ml)); p32(b + n - 72 + 60, v5_crc(0, b + n - 72, 60));
    memcpy(b + hlen, b + n - 72, 72);
    if (!tree) v9_sha256(b + ds, n - 72 - ds, at + 16);
    else if (pa <= n && pl <= n - pa) { uint8_t two[64]; tagged(0, b + pa, pl, two); memcpy(two + 32, at + 168, 32); tagged(2, two, 64, at + 16); }
    uint32_t k = md[6] | (uint32_t)md[7] << 8; uint64_t mn = ds - hlen - 72;
    if (16 + 32ull * k <= mn) {
        for (uint32_t i = 0; i < k; i++) { uint8_t *d = md + 16 + 32 * i; uint64_t o = g64(d + 8), l = g64(d + 16); if (o <= mn && l <= mn - o) p32(d + 24, v5_crc(0, md + o, l)); }
        p32(md + 8, v5_crc(v5_crc(0, md, 8), md + 16, 32ull * k));
    }
    v9_sha256(md, mn, at + 136); memcpy(b + 144, at + 136, 32); memcpy(b + 176, at + 16, 32);
    uint8_t *h = (uint8_t *)malloc(hlen);                               /* the size, this digest and the places of the repair bytes count as zeros */
    memcpy(h, b, hlen); memset(h + 88, 0, 8); memset(h + 112, 0, 32); memset(h + 208, 0, 48);
    v9_sha256(h, hlen, b + 112); free(h);
}
static void reseal(uint8_t *b, uint64_t n) { if (n >= 552) reseal_as(b, n, is6(b, n)); }
/* the same file as version 5 had it: other digests, no leaves in the records */
static void as5(uint8_t *b, uint64_t n) {
    uint64_t m = g64(b + n - 32), md = g64(b + vcol_hdr_at(b)) + 72;
    b[n - 68] = 5;
    for (uint32_t i = 0; i < g32(b + m + 4); i++) b[m + 32 + 80ull * i + 21] &= 7;
    for (uint32_t i = 0; i < b[md + 6]; i++) { uint8_t *d = b + md + 16 + 32 * i, *x = b + md + g64(d + 8); if (g32(d) == 6 && !memcmp(x + 27 + 24 * g32(x + 4), "HSH5", 4)) x[31 + 24 * g32(x + 4)] = 1; }
    rehash(b, n); reseal(b, n);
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
static void *kept[2000]; static int nkept;
static void *keep(size_t n) { void *p = calloc(1, n); if (nkept < 2000) kept[nkept++] = p; return p; }                    /* until the program ends */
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
    uint8_t *b = slurp(tmp, len);
    CHECK(is6(b, *len), "not version 6");
    if (old_) { as5(b, *len); spit(tmp, b, *len); }
    return b;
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
    if (w5_assemble(en, w5b_rows(b), content, NULL, 0, 0, NULL, 0, &kind, more, &rl, nx ? 1 : 0, tmp, e, sizeof e)) CHECK(0, "%s", e);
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
TWIST(t_huge, c[0].nshape = 3; c[0].shape[0] = c[0].shape[1] = 1u << 16; c[0].shape[2] = 1u << 10)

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
/* S8 and 4.2: what a partition file says about itself, alone, together and behind vcol.hashes */
static const uint8_t *part_rec(uint32_t nc, uint32_t nt, int group, uint64_t *len) {
    static uint8_t r[400];
    memset(r, 0, sizeof r);
    p32(r, 1); p32(r + 4, 7); p32(r + 8, nc); p32(r + 12, nt);
    for (uint32_t k = 0; k < nc; k++) p32(r + 16 + 4 * k, 3 + k);
    const uint64_t head = 16 + (4ull * nc + 7) / 8 * 8;
    *len = head + (uint64_t)nt * (group ? 136 : 72);
    memset(r + head, 0xAB, *len - head);
    return r;
}
static W5Ext ext_(const char *name, const uint8_t *d, uint64_t n) { return (W5Ext){(const uint8_t *)name, (uint32_t)strlen(name), -1, 0, 0, d, n}; }
static void with_ext(const char *name, const Tab *t, const W5Ext *x, uint32_t nx, int want) {
    uint64_t n; char nm[80];
    uint8_t *b = built(t, NULL, NULL, x, nx, 0, &n);
    snprintf(nm, sizeof nm, "%s-S8-%s", want ? "good" : "bad", name); both(nm, b, n, want, "S8"); free(b);
}
static void partition_records(const Tab *t) {
    static const uint8_t table[19] = {1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 't', 'a', 'b'};      /* cut 2, name "t", rule "ab" */
    uint8_t bad[400], bt[20]; char e[300] = ""; uint64_t l, n;
    const uint8_t *r = part_rec(1, 1, 0, &l);
    W5Ext p = ext_("vcol.part", r, l), q = ext_("vcol.part.table", table, sizeof table), x[4];
    with_ext("part", t, &p, 1, 1); with_ext("table", t, &q, 1, 1);
    x[0] = p; x[1] = q; with_ext("both", t, x, 2, 1);
    x[0] = q; x[1] = p; with_ext("both-turned", t, x, 2, 1);
#define OTHER(name, rec, ...) do { x[0] = rec; __VA_ARGS__; with_ext(name, t, x, 1, 0); } while (0)
    OTHER("part-column", p, x[0].column = 0); OTHER("part-critical", p, x[0].critical = 1); OTHER("part-flag", p, x[0].follows = 1); OTHER("table-flag", q, x[0].follows = 1);
    OTHER("part-short", p, x[0].len--); OTHER("part-head", p, x[0].len = 15); OTHER("part-empty", p, x[0].len = 0); OTHER("table-short", q, x[0].len--); OTHER("table-head", q, x[0].len = 12);
    OTHER("part-name", p, x[0].name = (const uint8_t *)"vcol.parx");
    memset(bad, 0, sizeof bad); memcpy(bad, r, l); memset(bt, 0, sizeof bt); memcpy(bt, table, sizeof table);
#define PART(name, k, v) do { const uint8_t was = bad[k]; bad[k] = (v); OTHER(name, p, x[0].data = bad); bad[k] = was; } while (0)
    PART("part-version", 0, 2); PART("part-columns", 8, 3); PART("part-tiles", 12, 2); PART("part-huge", 15, 0xFF); PART("part-huge-columns", 11, 0xFF); PART("part-zeros", 20, 1);
    OTHER("part-long", p, x[0].data = bad; x[0].len++);
#undef PART
    bt[0] = 2; OTHER("table-version", q, x[0].data = bt); bt[0] = 1;
    bt[15] = 0xFF; OTHER("table-huge", q, x[0].data = bt); bt[15] = 0;
    OTHER("table-long", q, x[0].data = bt; x[0].len++);
#undef OTHER
    x[0] = p; x[1] = q; x[2] = ext_("my.thing", table, 4); with_ext("third", t, x, 3, 0);
    x[3] = ext_("my.other", table, 4); with_ext("four", t, x, 4, 0);
    x[0] = p; x[1] = ext_("vcol.hashes", table, sizeof table); x[1].follows = 1; with_ext("hashes-second", t, x, 2, 0);
    x[0] = p; x[1] = ext_("vcol.parx", r, l);                              /* the writer does not write one twice: the second gets its name afterwards */
    uint8_t *b = built(t, NULL, NULL, x, 2, 0, &n), *at = b ? (uint8_t *)v9_memmem(b, n, "vcol.parx", 9) : NULL;
    CHECK(at != NULL, "no second record");
    if (at) { at[8] = 't'; reseal(b, n); both("bad-S8-part-twice", b, n, 0, "S8"); }
    free(b);
    r = part_rec(2, 2, 1, &l); p = ext_("vcol.part", r, l); with_ext("part-group", t, &p, 1, 1);
    r = part_rec(0, 0, 0, &l); p = ext_("vcol.part", r, l); with_ext("part-none", t, &p, 1, 1);      /* the file of a map */
    /* the writer: with and without vcol.hashes; and what it refuses */
    r = part_rec(3, 1, 0, &l); x[0] = ext_("vcol.part", r, l); x[1] = q;
    for (int h = 0; h < 2; h++) {
        W5Write w; w5_write_defaults(&w); w.safe = 1; w.hashes = h; w.partition_rows = 100; w.chunk_bytes = 64; w.ext = x; w.next = 2;
        if (w5_write(tmp, t->in, t->n, &w, e, sizeof e)) { CHECK(0, "write: %s", e); continue; }
        W5Many *s = w5set_open(tmp, 2, e, sizeof e);
        W5R *f = s ? w5set_file(s, 0, NULL) : NULL;
        CHECK(f && w5r_next(f) == 2u + (uint32_t)h, "%u records: %s", f ? w5r_next(f) : 0, e);
        for (uint32_t k = 0; f && k < w5r_next(f); k++) {
            const uint8_t *nm, *d; uint32_t nl; int64_t col; int crit, foll; uint64_t dl;
            w5r_ext(f, k, &nm, &nl, &col, &crit, &foll, &d, &dl);
            if (h && !k) { CHECK(nl == 11 && !memcmp(nm, "vcol.hashes", 11) && foll, "vcol.hashes is not the first"); continue; }
            const W5Ext *y = &x[k - (uint32_t)h];
            CHECK(nl == y->name_len && !memcmp(nm, y->name, nl) && dl == y->len && !memcmp(d, y->data, dl) && col < 0 && !crit && !foll, "record %u is not what was given", k);
        }
        w5set_close(s);
        b = slurp(tmp, &n);
        if (old_) as5(b, n);
        both(h ? "good-partition-hashes" : "good-partition", b, n, 1, NULL);
        if (h) {                                                        /* the hashes count behind other records too */
            uint8_t *md = b + g64(b + vcol_hdr_at(b)) + 72, *z = md + g64(md + 16 + 96 + 8), *g = z + 16 + 24 * g32(z + 4) + 11;
            CHECK(!memcmp(g, "HSH5", 4), "no vcol.hashes");
            g[g32(z + 36) - 1] ^= 1; reseal(b, n); both("bad-4.1-partition", b, n, 0, "vcol.hashes");
        }
        free(b);
    }
    for (int k = 0; k < 4; k++) {
        W5Write w; w5_write_defaults(&w); w.safe = 1; w.next = 1;
        W5Ext y = x[0]; w.ext = &y;
        if (k == 0) y = ext_("my.thing", table, 4); else if (k == 1) y.column = 0; else if (k == 2) y.len--; else y.critical = 1;
        e[0] = 0; CHECK(w5_write(tmp, t->in, t->n, &w, e, sizeof e) && strstr(e, "extension records"), "record %d: %s", k, e);
    }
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
    BYTES("bad-S2-state", NULL, 1, c[51] = 0);
    BYTES("bad-S2-flags", NULL, 1, c[50] = 16);
    BYTES("bad-S2-kind", NULL, 1, c[50] = 32);
    BYTES("bad-S3-size", "S3", 1, c[88] ^= 1);
    BYTES("bad-S3-ecc1", "S3", 1, c[208] = 1);
    BYTES("bad-S3-ecc2", "S3", 1, c[224] = 1);
    BYTES("bad-S3-ecc3", "S3", 1, c[248] = 1);
    BYTES("bad-prefix-types", NULL, 1, memset(c + 56, 0, 32));
    BYTES("bad-prefix-rows", NULL, 1, c[96] ^= 1);
    BYTES("bad-prefix-columns", NULL, 1, c[104] ^= 1);
    BYTES("bad-S4-footer", NULL, 0, c[g64(c + vcol_hdr_at(c)) + 6] = 1);
    BYTES("bad-S6-copy", NULL, 0, c[144] ^= 1);
    BYTES("bad-S6-data", NULL, 0, c[176] ^= 1);
    BYTES("bad-S7-content", "S7", 1, c[vcol_hdr_at(c) + 66] = 1);
    BYTES("bad-S11-special", "S11", 1, c[vcol_hdr_at(c) + 82] = 1);
    BYTES("bad-S11-null", "S11", 1, c[vcol_hdr_at(c) + 86] = 1);
    BYTES("bad-S16-block", NULL, 1, uint8_t *r = c + g64(c + n - 32) + 32; CHECK(c[g64(r) + g64(r + 8) - 1] == 0, "no padding"); c[g64(r) + g64(r + 8) - 1] = 1);
    BYTES("bad-S16-table", NULL, 1, uint8_t *r = c + g64(c + n - 32) + 32; c[g64(r) + g64(r + 40) - 1] = 1);
    BYTES("bad-S16-meta", NULL, 1, uint64_t q = g64(c + n - 48); if (c[q - 1] == 0) c[q - 1] = 1);
    BYTES("bad-crc-chunk", "CRC", 1, uint8_t *r = c + g64(c + n - 32) + 32; c[g64(r) + g64(r + 40)] ^= 1);
    BYTES("bad-crc-value", "CRC", 1, uint8_t *z = rows_at(c, n, 0, 0, 0, &l, NULL, NULL); z[5] ^= 1);
    BYTES("bad-digest-value", "digest", 0, uint8_t *z = rows_at(c, n, 0, 0, 0, &l, NULL, NULL); z[5] ^= 1; crcs(c, n));
    /* the leaves: their size, and digests of one version in a file of the other */
    BYTES("bad-leaf-size", "partition record", 1, uint8_t *r = c + g64(c + n - 32) + 32; r[21] |= 31 << 3);
    BYTES("bad-leaf-size1", "partition record", 1, uint8_t *r = c + g64(c + n - 32) + 32; CHECK(g32(r + 16) == 1, "more than one chunk"); r[21] = (uint8_t)((r[21] & 7) | 1 << 3));
    BYTES("bad-other-tree", "digest", 0, reseal_as(c, n, old_));
    BYTES("bad-other-version", "digest", 0, c[n - 68] = old_ ? 6 : 5; reseal_as(c, n, !old_));
    BYTES("bad-version-7", NULL, 1, c[n - 68] = 7);
    BYTES("bad-version-4", NULL, 1, c[n - 68] = 4);
    memcpy(c, b, n); both("bad-short", c, n - 8, 0, NULL); both("bad-none", c, 0, 0, NULL); memset(c + n, 0, 8); both("bad-longer", c, n + 8, 0, NULL);
    free(b); free(c);
    /* S1 */
    free(image(one.in, 1, 0, 0, &n));
    CHECK(!w5_fec_add(tmp, 10, e, sizeof e), "%s", e); b = slurp(tmp, &n); both("good-S1-fec", b, n, 1, NULL);
    for (int k = 0; k < 4; k++) {                                    /* other repair bytes: the content is whole. Another place or size: not S3 */
        const uint64_t at = k == 0 ? n - 100 : k == 1 ? 208 : k == 2 ? 88 : n - 56;
        b[at] ^= 8; both(k ? "bad-S3-fec" : "good-S1-fec-bytes", b, n, !k, NULL); b[at] ^= 8;
    }
    both("bad-S3-fec-short", b, n - 8, 0, NULL);
    if (list) { char p[600], hx[65]; uint64_t m; free(image(one.in, 1, 0, 0, &m)); uint8_t *a = slurp(tmp, &m); digest_of(a, m, hx); free(a); snprintf(p, sizeof p, "%s/good-S1-fec.vcol", dir); spit(p, b, n); fprintf(list, "good-S1-fec.vcol %s\n", hx); }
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
    partition_records(&one);
    /* 4.1: vcol.hashes, everything else right */
    hashes_ = 1;
    b = image(one.in, 1, 100, 64, &n); hashes_ = 0; both("good-hashes", b, n, 1, NULL); c = malloc(n);
    if (!old_) {                                                        /* leaves of another size are as good, but not beside a list of others */
        memcpy(c, b, n); { uint8_t *r = c + g64(c + n - 32) + 32; CHECK(g32(r + 16) > 1, "one chunk"); r[21] += 8; } reseal(c, n); both("bad-leaf-list", c, n, 0, "vcol.hashes");
        uint64_t m; uint8_t *a = image(one.in, 1, 0, 64, &m); const uint32_t chunks = g32(a + g64(a + m - 32) + 32 + 16); CHECK(chunks > 4, "%u chunks", chunks);
        for (int k = 0; k < 12; k++) {
            const int fits = !k || chunks > 1u << (k - 1); char nm[40]; uint8_t *r = a + g64(a + m - 32) + 32;
            r[21] = (uint8_t)((r[21] & 7) | k << 3); reseal(a, m); snprintf(nm, sizeof nm, "%s-leaf-%d", fits ? "good" : "bad", k); both(nm, a, m, fits, NULL);
        }
        free(a);
    }
#define RECORD(name, ...) do { memcpy(c, b, n); uint8_t *md = c + g64(c + vcol_hdr_at(c)) + 72, *x = md + g64(md + 16 + 96 + 8), *r = x + 51; uint64_t len = g32(x + 36); (void)len; CHECK(!memcmp(r, "HSH5", 4), "no record"); \
        __VA_ARGS__; reseal(c, n); both("bad-4.1-" name, c, n, 0, "vcol.hashes"); } while (0)
    RECORD("magic", r[0] = 'X'); RECORD("version", r[4] ^= 3); RECORD("version3", r[4] = 3); RECORD("kind", r[5] = 2); RECORD("zero", r[7] = 1); RECORD("parts", r[8]++); RECORD("zero2", r[12] = 1);
    RECORD("programs", r[16] ^= 1); RECORD("first", r[48]++); RECORD("count", r[56]++); RECORD("shift", r[60]++); RECORD("shift17", r[60] = 17); RECORD("zero3", r[61] = 1);
    RECORD("tables", r[48 + 16 * g32(r + 8)] ^= 1); RECORD("last", r[len - 1] ^= 1);
    free(c); free(b);
    /* S9: the descriptions of two time columns in the other order */
    Tab tt = {{tim.in[0], tim.in[0]}, 2}; tt.in[1].name = (const uint8_t *)"u";
    b = image(tt.in, 2, 0, 0, &n); { uint8_t *md = b + g64(b + vcol_hdr_at(b)) + 72, *cm = md + g64(md + 16 + 32 + 8); uint32_t a1 = g32(cm + 32), a2 = g32(cm + 72); CHECK(a1 && a2, "no extras"); p32(cm + 32, a2); p32(cm + 72, a1); reseal(b, n); both("bad-S9-order", b, n, 0, "S9"); } free(b);
    b = image(tt.in, 2, 0, 0, &n); { uint8_t *md = b + g64(b + vcol_hdr_at(b)) + 72, *cm = md + g64(md + 16 + 32 + 8); p32(cm + 72, g32(cm + 32)); reseal(b, n); both("bad-S9-shared", b, n, 0, "S9"); } free(b);
    /* S14: two columns that are given each other's values */
    Tab sm = two; sm.in[0].rows = sm.in[1].rows = 50;
    b = image(sm.in, 2, 0, 0, &n); { uint8_t *g = b + g64(b + g64(b + n - 32) + 16) + 8; CHECK(g[1] == 2, "not in one partition"); p32(g + 8 + 12, 1); p32(g + 8 + 28, 0); reseal(b, n); both("bad-S14-swapped", b, n, 0, "S14"); } free(b);
    refused("S10", "model", &one, NULL, t_model); refused("S12", "stage", &one, NULL, t_stage); refused("S12", "kid", &te, NULL, t_stage_kid);
    refused("S15", "twice", &two, t_dup, NULL); refused("S15", "zero", &one, t_zero, NULL); refused("S15", "utf8", &one, t_utf, NULL); refused("S15", "hidden", &nul, t_kid_name, NULL);
    refused("3", "quality", &one, t_quality, NULL); refused("3", "order", &one, t_order, NULL); refused("3", "target", &one, t_target, NULL); refused("3", "tail", &one, t_tail, NULL);
    refused("3", "unit", &tim, t_unit, NULL); refused("3", "unit2", &tim, t_unit2, NULL); refused("3", "nulls", &one, t_nulls, NULL); refused("3", "nulls2", &tim, t_nulls, NULL);
    refused("3", "labels", &(Tab){{num("x", 'u', 1, bo, 900, NULL)}, 1}, t_label, NULL); refused("3", "role", &nul, t_role, NULL); refused("3", "kidnulls", &te, t_kid_nulls, NULL);
    refused("3", "kidtype", &nul, t_kid_type, NULL); refused("3", "places", &tim, t_places, NULL); refused("3", "rank", &ve, t_rank, NULL); refused("3", "boolvec", &ve, t_bool_vec, NULL);
    { Tab none = ve; none.in[0].rows = 0; refused("3", "hugerow", &none, NULL, t_huge); }      /* 0 rows of 4 TiB each: every reader says no */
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
    b = image(one.in, 1, 0, 256, &n); { uint8_t *r = b + g64(b + n - 32) + 32, *t = b + g64(r); CHECK((r[21] & 7) == 4, "no level table"); int64_t lo = (int64_t)g64(t + 16) + 1; memcpy(t + 16, &lo, 8); reseal(b, n); both("bad-level-table", b, n, 0, "level table"); } free(b);
    /* NaN only on request */
    fl[3] = 0.0f / 0.0f * 0; memcpy(&fl[3], (const uint32_t[]){0x7FC00000}, 4); memcpy(&dd[4], (const uint64_t[]){0x7FF0000000000000ull}, 8);
    uint16_t hf[4] = {0, 0x7C00, 0x3C00, 1};
    W5In nn[3] = {num("f", 'f', 4, fl, 900, NULL), num("d", 'f', 8, dd, 900, NULL), num("h", 'f', 2, hf, 4, NULL)};
    for (int k = 0; k < 3; k++) { char e2[300] = ""; b = image(&nn[k], 1, 0, 0, &n); both(k == 0 ? "good-nan-f4" : k == 1 ? "good-inf-f8" : "good-inf-f2", b, n, 1, NULL); CHECK(!main_says(b, n, 1, e) && strstr(e, "NaN") && !check_says(b, n, 1, e2), "NaN: %s, %s", e, e2); free(b); }
    /* what the writer refuses */
    W5In lb = num("l", 'u', 4, NULL, 2, NULL); lb.kind = W5I_LABELS; CHECK(write_safe(tmp, &lb, 1, 0, 0, e) && strstr(e, "labels"), "%s", e);
    lb.kind = W5I_DOCS; CHECK(write_safe(tmp, &lb, 1, 0, 0, e) && strstr(e, "documents"), "%s", e);
    static const uint32_t shapes[] = {1, 2}; ve.in[0].rows = 2; ve.in[0].arr.shape = NULL; ve.in[0].arr.shapes = shapes; CHECK(write_safe(tmp, ve.in, 1, 0, 0, e) && strstr(e, "one shape"), "%s", e);
    w5_write_defaults(&w); w.safe = 1; w.fec_pct = 5; CHECK(!w5_write(tmp, one.in, 1, &w, e, sizeof e), "%s", e); w5set_close(w5set_open_safe(tmp, NULL, NULL, e, sizeof e)); CHECK(!e[0], "with repair bytes: %s", e);
    free(image(one.in, 1, 0, 0, &n)); w.fec_pct = 0; CHECK(!w5_append(tmp, one.in, 1, &w, NULL, e, sizeof e), "%s", e);
#ifndef C_ALONE                                                         /* a file of several images is read through the reader in Rust only */
    W5Many *m2 = w5set_open_safe(tmp, NULL, NULL, e, sizeof e); CHECK(m2 != NULL, "a safe file with new rows: %s", e); w5set_close(m2);
#endif
}
static void options(void) {
    char e[300] = ""; uint64_t n; Tab t = every_type(300);
    free(image(t.in, t.n, 0, 0, &n));
    for (int k = 0; k < 2; k++) {                                       /* who asks for a signed name or version must never get a table that has none */
        W5SafeOpt q = {.file = k ? "x" : NULL, .min_version = k ? 0 : 3}; uint64_t l; uint8_t *b = slurp(tmp, &l);
        CHECK(!w5set_open_safe_buf(b, l, &q, e, sizeof e) && strstr(e, "w5set_open_safe"), "%s", e);
        CHECK(!w5set_open_safe(tmp, &q, NULL, e, sizeof e) && strstr(e, "without a key"), "%s", e);
    }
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
/* what the prefix says of the size of a file without repair bytes; the digests leave it out */
static void hdr_plain_size(uint8_t *b, uint64_t size) { memcpy(b + VCOL_OFF_SIZE, &size, 8); memset(b + VCOL_OFF_HDR_ECC, 0, 48); memcpy(b + VCOL_OFF_DATA_ECC, &size, 8); }
/* the block SIG5 behind an image */
static void sums5(uint8_t *b, uint64_t n) { uint64_t z = g64(b + n - 24); if (z >= 40 && z <= n) p32(b + n - 16, v5_crc(0, b + n - z, z - 16)); }
static void inside(void) {
    char e[300] = "", k_[9][620], p_[9][620], f_[9][65], fp[65], at[4097]; uint64_t n, m;
    for (int k = 0; k < 9; k++) {
        snprintf(k_[k], 620, "%s.k%d", tmp, k); snprintf(p_[k], 620, "%s.p%d", tmp, k);
        CHECK(!w5_keygen(k_[k], p_[k], NULL, f_[k], e, sizeof e), "%s", e);
    }
    Tab t = every_type(40); hashes_ = 1; uint8_t *plain = image(t.in, t.n, 20, 64, &n), *b; hashes_ = 0;
    const char *one[] = {p_[0]}, *two[] = {p_[1]}, *both_[] = {p_[1], p_[0]};
    W5SafeOpt o = {.keys = one, .nkeys = 1, .attributes = at}; W5Many *s;
    CHECK(w5_sign_inside(tmp, k_[0], NULL, "a\nb", NULL, -1, fp, e, sizeof e), "a line end in a name");
    CHECK(w5_sign_inside(tmp, k_[0], NULL, "a", "2026-13", -1, fp, e, sizeof e), "a bad time");
    CHECK(w5_sign_inside(tmp, p_[0], NULL, "a", NULL, -1, fp, e, sizeof e), "a public key cannot sign");
    b = slurp(tmp, &m); CHECK(m == n && !memcmp(b, plain, n), "a refused signature changes nothing"); free(b);
    CHECK(!w5_sign_inside(tmp, k_[0], NULL, "w\xC3\xA9.vcol", "2026-12-24T10:00:00Z", 7, fp, e, sizeof e) && !strcmp(fp, f_[0]), "%s", e);
    b = slurp(tmp, &m); hdr_plain_size(b, n); CHECK(m > n && !memcmp(b, plain, n), "the image is the same"); hdr_plain_size(b, m);
    both("good-6-signed", b, m, 1, NULL);
    s = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(s && !strcmp(fp, f_[0]), "%s", e); w5set_close(s);
#ifndef C_ALONE
    CHECK(!strcmp(at, "file=w\xC3\xA9.vcol\ntime=2026-12-24T10:00:00Z\nversion=7\n"), "%s", at);
    o.file = "w\xC3\xA9.vcol"; o.min_version = 7; s = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(s != NULL, "%s", e); w5set_close(s);
    o.min_version = 8; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "older"), "%s", e);
    o.min_version = 0; o.file = "x"; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "another file name"), "%s", e); o.file = NULL;
#endif
    s = w5set_open_safe(tmp, NULL, fp, e, sizeof e); CHECK(s && !fp[0], "not asked for: %s", e); w5set_close(s);
    o.keys = two; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && !fp[0] && strstr(e, "not signed by a key"), "%s", e);
    o.keys = both_; o.nkeys = 2; s = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(s && !strcmp(fp, f_[0]), "%s", e); w5set_close(s);
    s = w5set_open(tmp, 0, e, sizeof e); CHECK(!s, "a reader that does not know the block refuses the file"); if (s) w5set_close(s);
    /* every byte of the block: with its checksum as it was, and made right again */
    uint64_t names = g32(b + n + 16); int through = 0;
    o.keys = one; o.nkeys = 1;
    for (uint64_t k = n; k < m; k++) for (int fix = 0; fix < 2; fix++) {
        uint8_t *x = (uint8_t *)malloc(m); memcpy(x, b, m); x[k] ^= 1; if (fix) sums5(x, m);
        spit(tmp, x, m); s = w5set_open_safe(tmp, &o, fp, e, sizeof e);
        if (s && !(fix && k >= m - 16 && k < m - 12)) through++;          /* the checksum itself, made right again, is the file as it was */
        if (s) w5set_close(s);
        if (!(fix && k % 5)) { char nm[60]; snprintf(nm, sizeof nm, "sig5-%04d-%d", (int)(k - n), fix); both(nm, x, m, -1, NULL); }
        free(x);
    }
    CHECK(!through, "%d changed blocks were accepted", through); CHECK(names == 50, "%d", (int)names);
    /* the block of another file; cut blocks */
    Tab u = every_type(41); uint64_t un; uint8_t *other = image(u.in, u.n, 0, 0, &un), *x = (uint8_t *)malloc(un + m);
    memcpy(x, other, un); memcpy(x + un, b + n, m - n); spit(tmp, x, un + m - n); CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e), "the block of another file");
    memcpy(x + un + 8, &un, 8); sums5(x, un + m - n); hdr_plain_size(x, un + m - n); spit(tmp, x, un + m - n); CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "verify"), "%s", e);
    both("sig5-other", x, un + m - n, 1, NULL); free(x); free(other);
    for (uint64_t k = 1; k < m - n; k += 7) { spit(tmp, b, m - k); CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e), "a cut block"); }
    /* more signatures: both must be right, and a second one says the same */
    spit(tmp, b, m);
    CHECK(w5_sign_inside(tmp, k_[1], NULL, "z", NULL, -1, fp, e, sizeof e) && strstr(e, "another name"), "%s", e);
    for (int k = 1; k < 8; k++) CHECK(!w5_sign_inside(tmp, k_[k], NULL, NULL, NULL, -1, fp, e, sizeof e), "%s", e);
    CHECK(!w5_sign_inside(tmp, k_[1], NULL, NULL, NULL, -1, fp, e, sizeof e), "the same key again: %s", e);
    CHECK(w5_sign_inside(tmp, k_[8], NULL, NULL, NULL, -1, fp, e, sizeof e) && strstr(e, "at most 8"), "%s", e);
    free(b); b = slurp(tmp, &m); both("good-6-eight", b, m, 1, NULL);
    for (int k = 0; k < 9; k++) { o.keys = &(const char *){p_[k]}; s = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(k < 8 ? s && !strcmp(fp, f_[k]) : !s, "key %d: %s", k, e); if (s) w5set_close(s); }
    for (int k = 0; k < 8; k++) {                                        /* one bad signature among two trusted keys */
        char id[65]; const uint8_t *q = b + n + 24 + 56 + 104 * k; for (int j = 0; j < 32; j++) sprintf(id + 2 * j, "%02x", q[j]);
        if (strcmp(id, f_[1])) continue;
        b[n + 24 + 56 + 104 * k + 40] ^= 1; sums5(b, m); spit(tmp, b, m);
        o.keys = one; o.nkeys = 1; s = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(s != NULL, "the other key: %s", e); if (s) w5set_close(s);
        o.keys = both_; o.nkeys = 2; CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e) && strstr(e, "verify"), "%s", e);
    }
    CHECK(!w5_sign_remove(tmp, e, sizeof e), "%s", e); free(b); b = slurp(tmp, &m); CHECK(m == n && !memcmp(b, plain, n), "without its signatures");
    CHECK(w5_sign_remove(tmp, e, sizeof e), "there is none to take off");
    W5Write w; w5_write_defaults(&w); CHECK(!w5_write(tmp, t.in, t.n, &w, e, sizeof e) && w5_sign_inside(tmp, k_[0], NULL, NULL, NULL, -1, fp, e, sizeof e), "a normal file is not signed inside");
    free(b); free(plain);
    for (int k = 0; k < 9; k++) { remove(k_[k]); remove(p_[k]); }
}
#ifndef C_ALONE
static int same(W5Many *a, W5Many *b, uint64_t from, uint64_t count, char *e) {      /* every column; -1: b refuses, 0: not the same */
    for (uint32_t c = 0; c < w5set_ncols(a); c++) {
        W5Val x, y; int r = w5set_values(a, c, from, count, &x, e, 300);
        if (r) return 0;
        if (w5set_values(b, c, from, count, &y, e, 300)) { w5v_free(&x); return -1; }
        uint64_t total = x.kind == W5V_BYTES && count ? x.ends[count - 1] : 0;
        int ok = x.kind == y.kind && x.rows == y.rows && !x.valid == !y.valid && (!x.valid || !memcmp(x.valid, y.valid, count)) && (!x.ends || !memcmp(x.ends, y.ends, 8 * count)) && (!total || !memcmp(x.bytes, y.bytes, total)) &&
                 (!x.data || x.kind == W5V_ARRAY || !memcmp(x.data, y.data, count * (uint64_t)x.w));
        w5v_free(&x); w5v_free(&y);
        if (!ok) return 0;
    }
    return 1;
}
static void parts(void) {
    char e[300] = "", key[620], pub[620], fp[65], sealed[620]; uint64_t n, m; uint8_t secret[32], other[32];
    for (int k = 0; k < 32; k++) { secret[k] = (uint8_t)(k * 7 + 1); other[k] = (uint8_t)k; }
    snprintf(key, sizeof key, "%s.k", tmp); snprintf(pub, sizeof pub, "%s.p", tmp); snprintf(sealed, sizeof sealed, "%sx", tmp);
    CHECK(!w5_keygen(key, pub, NULL, fp, e, sizeof e), "%s", e);
    Tab t = every_type(500); hashes_ = 1; uint8_t *b = image(t.in, t.n, 200, 64, &n); hashes_ = 0;
    W5SafeOpt o = {.parts = 1}, sec = {.parts = 1, .secret = secret};
    W5Many *w = w5set_open_safe(tmp, NULL, NULL, e, sizeof e), *p = w5set_open_safe(tmp, &o, NULL, e, sizeof e);
    CHECK(w && p, "%s", e);
    if (!w || !p) return;
    for (int k = 0; k < 40; k++) { uint64_t a = rng() % 500, c = rng() % (500 - a + 1); int r = same(w, p, a, c, e); CHECK(r == 1, "rows %d + %d: %d %s", (int)a, (int)c, r, e); }
    /* a file that is changed while it is open: what was not read yet is refused or right, never wrong */
    int refused = 0, wrong = 0;
    for (int k = 0; k < 300; k++) {
        uint8_t *x = (uint8_t *)malloc(n); memcpy(x, b, n); uint64_t at = rng() % n; x[at] ^= (uint8_t)(1u << rng() % 8);
        FILE *f = fopen(tmp, "r+b"); fseek(f, (long)at, SEEK_SET); fwrite(x + at, 1, 1, f); fclose(f);
        W5Many *q = w5set_open_safe(tmp, &o, NULL, e, sizeof e);
        if (!q) refused++; else { int r = same(w, q, 0, 500, e); refused += r < 0; wrong += !r; w5set_close(q); }
        f = fopen(tmp, "r+b"); fseek(f, (long)at, SEEK_SET); fwrite(b + at, 1, 1, f); fclose(f);
        free(x);
    }
    CHECK(!wrong && refused > 250, "%d of 300 refused, %d wrong", refused, wrong);
    w5set_close(p); p = w5set_open_safe(tmp, &o, NULL, e, sizeof e);
    FILE *f = fopen(tmp, "r+b"); uint8_t *zeros = (uint8_t *)calloc(1, n); fwrite(zeros, 1, n, f); fclose(f); free(zeros);
    int r = same(w, p, 0, 500, e); CHECK(r == -1 && strstr(e, "SHA-256"), "overwritten while open: %d %s", r, e);
    spit(tmp, b, n); w5set_close(p); p = w5set_open_safe(tmp, &o, NULL, e, sizeof e);
    CHECK(p && !truncate(tmp, 1000), "%s", e); r = same(w, p, 0, 500, e); CHECK(r == -1, "shortened while open: %d", r); w5set_close(p);
    /* signed inside, and by a file of its own */
    spit(tmp, b, n); o.keys = &(const char *){pub}; o.nkeys = 1;
    CHECK(!w5set_open_safe(tmp, &o, fp, e, sizeof e), "not signed");
    CHECK(!w5_sign_inside(tmp, key, NULL, "p", "now", 1, NULL, e, sizeof e), "%s", e);
    p = w5set_open_safe(tmp, &o, fp, e, sizeof e); CHECK(p && fp[0] && same(w, p, 0, 500, e) == 1, "%s", e); w5set_close(p);
    /* encrypted: whole, in parts, back as a file, and as a normal table */
    free(b); b = slurp(tmp, &n);
    CHECK(!w5_seal(tmp, sealed, secret, e, sizeof e), "%s", e);
    for (int k = 0; k < 2; k++) { sec.parts = k; sec.keys = o.keys; sec.nkeys = 1; p = w5set_open_safe(sealed, &sec, fp, e, sizeof e); CHECK(p && fp[0] && same(w, p, 0, 500, e) == 1, "encrypted, parts %d: %s", k, e); if (p) w5set_close(p); }
    sec.secret = other; CHECK(!w5set_open_safe(sealed, &sec, NULL, e, sizeof e) && strstr(e, "encryption"), "%s", e);
    CHECK(!w5set_open_safe(sealed, NULL, NULL, e, sizeof e), "an encrypted file without its key"); CHECK(!w5set_open(sealed, 2, e, sizeof e), "the same, as a normal file");
    CHECK(w5_unseal(sealed, tmp, other, e, sizeof e) && strstr(e, "another key"), "%s", e);
    CHECK(!w5_unseal(sealed, tmp, secret, e, sizeof e), "%s", e); uint8_t *x = slurp(tmp, &m); CHECK(m == n && !memcmp(x, b, n), "decrypted"); free(x);
    uint64_t zn; uint8_t *z = slurp(sealed, &zn); int out = 0, all = 0;
    for (int k = 0; k < 400; k++) {
        uint64_t at = k < 80 ? (uint64_t)k : rng() % zn, cut = k % 10 == 9 ? 1 + rng() % (zn - 1) : zn;
        z[at] ^= 1; spit(sealed, z, cut); z[at] ^= 1; all++;
        out += w5_unseal(sealed, tmp, secret, e, sizeof e) != 0;
        sec.secret = secret; sec.parts = k & 1; p = w5set_open_safe(sealed, &sec, NULL, e, sizeof e);
        if (p) { CHECK(sec.parts && same(w, p, 0, 500, e) != 0, "a changed encrypted file"); w5set_close(p); }
    }
    CHECK(out == all, "%d of %d changed encrypted files refused", out, all);
    /* lengths around a frame, made here and read by the reader in Rust, too */
    static const uint64_t sizes[] = {256, 65535, 65536, 65537, 131072, 200000};
    for (int k = 0; k < 6; k++) {
        uint8_t *y = (uint8_t *)malloc(sizes[k] + 1), *back = (uint8_t *)malloc(sizes[k] + 65536 + 200); for (uint64_t i = 0; i < sizes[k]; i++) y[i] = (uint8_t)rng();
        spit(tmp, y, sizes[k]); CHECK(!w5_seal(tmp, sealed, secret, e, sizeof e) && !w5_unseal(sealed, tmp, secret, e, sizeof e), "%s", e);
        x = slurp(tmp, &m); CHECK(m == sizes[k] && !memcmp(x, y, m), "%d bytes", (int)m); free(x);
        free(z); z = slurp(sealed, &zn); int64_t got = vcol_safe_unseal(z, zn, secret, back, e, sizeof e); CHECK(got == (int64_t)sizes[k] && !memcmp(back, y, sizes[k]), "%d: %s", (int)got, e);
        free(y); free(back);
    }
    W5Write d; w5_write_defaults(&d); CHECK(!w5_write(tmp, t.in, t.n, &d, e, sizeof e) && !w5_seal(tmp, sealed, secret, e, sizeof e), "%s", e);
    p = w5set_open_sealed(sealed, secret, 2, e, sizeof e); CHECK(p && same(w, p, 0, 500, e) == 1, "a compressed file, encrypted: %s", e); if (p) w5set_close(p);
    CHECK(!w5set_open_sealed(sealed, other, 2, e, sizeof e), "another key");
    /* without the record it is checked whole */
    free(image(t.in, t.n, 200, 64, &n)); W5SafeOpt q = {.parts = 1}; p = w5set_open_safe(tmp, &q, NULL, e, sizeof e); CHECK(p && same(w, p, 0, 500, e) == 1, "%s", e); if (p) w5set_close(p);
    w5set_close(w); free(b); free(z); remove(key); remove(pub); remove(sealed);
}
#endif
/* a normal, compressed file with models: both readers say that it is right, and that it is not with any bit of it changed. Only the pointers to error correction are not covered */
static void normal(void) {
    char e[300] = "", c[300] = ""; uint64_t n, at = 0; enum { ROWS = 6000 }; Tab t = every_type(ROWS); W5Write w; w5_write_defaults(&w); w.partition_rows = 4000; w.chunk_bytes = 4096; w.vocabulary = 1;
    static const char *const word[] = {"delivered ", "customer ", "Amsterdam ", "Hyderabad ", "tomorrow ", "invoice ", "returned ", "warehouse ", "the ", "and ", "of ", "waiting ", "because ", "address ", "unknown ", "again "};
    uint8_t *s = (uint8_t *)malloc(ROWS * 80); uint64_t *ends = (uint64_t *)malloc(ROWS * 8);
    for (int k = 0; k < ROWS; k++) { for (int j = 0; j < 7; j++) { const char *x = word[rng() % 16]; memcpy(s + at, x, strlen(x)); at += strlen(x); } ends[k] = at; }
    t.in[0] = txt("s", s, ends, ROWS, NULL); t.n = 2;
    CHECK(!w5_write(tmp, t.in, t.n, &w, e, sizeof e), "%s", e);
    uint8_t *b = slurp(tmp, &n);
    if (old_) as5(b, n);
    CHECK(g32(b + g64(b + n - 32) + 8) > 0, "no models");
    for (at = 0; at <= n; at += at < 400 || at + 200 > n ? 1 : at + 1000 > n ? 1 + rng() % 5 : 1 + rng() % 80) {
        if (at < n) b[at] ^= (uint8_t)(1u << at % 8);
        V5File *f = v5_open_buf(b, n, 2, e, sizeof e); V5cFile *q = v5c_open_buf(b, n, 2, c, sizeof c);
        const int one = f && !v5_verify(f, e, sizeof e), two = q && !v5c_verify(q, c, sizeof c), want = at == n || (at >= 88 && at < 96) || (at >= 208 && at < 256);      /* the size of the file: only who opens a whole file from the disk compares it */
        CHECK(one == want && two == want, "version %d, byte %llu of %llu: main %s, checker %s", old_ ? 5 : 6, (unsigned long long)at, (unsigned long long)n, one ? "accepts" : e, two ? "accepts" : c);
        if (f) v5_close(f);
        if (q) v5c_close(q);
        if (at < n) b[at] ^= (uint8_t)(1u << at % 8);
    }
    free(b); free(s); free(ends);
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
        uint64_t hlen = g64(b + vcol_hdr_at(b)), ds = g64(b + n[k] - 48), mo = g64(b + n[k] - 32);
        for (int j = 1 + (int)(rng() % 3); j; j--) {
            uint64_t a = 0, z = n[k];
            switch (rng() % 5) { case 0: a = 0; z = hlen; break; case 1: a = hlen + 72; z = ds; break; case 2: a = g64(b + mo + 16); z = n[k]; break; case 3: a = ds; z = mo; break; default: break; }
            if (z > n[k] || a >= z) { a = 0; z = n[k]; }
            uint64_t at = a + rng() % (z - a);
            switch (rng() % 4) { case 0: b[at] ^= (uint8_t)(1u << rng() % 8); break; case 1: b[at] = (uint8_t)rng(); break; case 2: b[at] = (uint8_t)(b[at] + 1); break; default: { uint64_t from = rng() % n[k], l = 1 + rng() % 8; if (from + l <= n[k] && at + l <= n[k]) memmove(b + at, b + from, l); } }
        }
        int how = (int)(rng() % 4);
        if (how) { if (how == 2 && g64(b + n[k] - 32) == mo && !memcmp(b + mo, src[k] + mo, n[k] - mo)) { crcs(b, n[k]); rehash(b, n[k]); } reseal(b, n[k]); }
        char nm[60]; snprintf(nm, sizeof nm, "damaged-%05d", i);
        char e[300]; yes += main_says(b, n[k], 0, e);
        both(nm, b, n[k], -1, NULL); free(b);
    }
    for (int k = 0; k < 5; k++) free(src[k]);
    printf("%d damaged files, %d of them still valid\n", many, yes);
}

#ifndef SAFE_NO_MAIN
/* the CRC of every length and place against one computed bit by bit: each processor has its own way (codec/ops.c) */
static void sums(void) {
    static uint8_t b[70000]; uint32_t t[256]; int wrong = 0;
    for (uint32_t k = 0; k < 256; k++) { t[k] = k; for (int j = 0; j < 8; j++) t[k] = t[k] >> 1 ^ (t[k] & 1 ? 0xEDB88320u : 0); }
    for (size_t k = 0; k < sizeof b; k++) b[k] = (uint8_t)(k * k * 2654435761u >> 13);
    for (size_t n = 0; n < 2400 + 60; n++) {
        const size_t len = n < 2400 ? n : 2400 + (n - 2400) * 1117, at = n * 7 % 65; const uint32_t start = n % 3 ? (uint32_t)n * 2654435761u : 0; uint32_t c = ~start;
        for (size_t k = 0; k < len; k++) c = c >> 8 ^ t[(c ^ b[at + k]) & 255];
        wrong += v5_crc(start, b + at, len) != ~c;
    }
    if (wrong) { printf("FAIL %d CRCs are wrong\n", wrong); exit(1); }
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
    const char *only = argc > 4 ? argv[4] : "normal good bad options signatures inside parts damaged";      /* the groups to run */
    sums();
    for (old_ = 1; old_ >= 0; old_--) {                                 /* files of version 5 are read as before */
        if (strstr(only, "normal")) normal();
        if (strstr(only, "good")) good();
        if (strstr(only, "bad")) bad();
#ifndef C_ALONE
        if (strstr(only, "parts")) parts();
#endif
        if (strstr(only, "damaged")) damaged((argc > 2 ? atoi(argv[2]) : 3000) / (old_ ? 3 : 1));
    }
    old_ = 0;
    if (strstr(only, "options")) options();
    if (strstr(only, "signatures")) signatures();
    if (strstr(only, "inside")) inside();
    if (list) fclose(list);
    remove(tmp);
    while (nkept) free(kept[--nkept]);
    printf("safe files: %d checks passed, %d failed\n", good_, bad_);
    return bad_ != 0;
}
#endif
