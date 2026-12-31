/* Pure-C test suite for vcol version 5 (v0.0.0).
 * Uses $TMPDIR (or .dmp/build/test_tmp) — never /tmp. Cleans up its own temporary directory. */
#define _GNU_SOURCE
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

static int g_pass = 0, g_fail = 0;
static char g_dir[256];

#include "jpeg_samples.h"
#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); g_fail++; return; } \
} while (0)

#define CHECKF(cond, fmt, ...) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: " fmt "\n", __FILE__, __LINE__, __VA_ARGS__); g_fail++; return; } \
} while (0)

static char **g_only; static int g_nonly;                        /* names given on the command line: only these tests run */
static void run_test(const char *name, void (*fn)(void)) {
    int before = g_fail, want = !g_nonly;
    for (int k = 0; k < g_nonly; k++) want |= !strcmp(g_only[k], name);
    if (!want) return;
    fn();
    if (g_fail == before) { g_pass++; printf("  PASS  %s\n", name); }
    else printf("  FAIL  %s\n", name);
    fflush(stdout);
}
static void tpath(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", g_dir, name);
}
static W5In mk_num(const char *name, char nk, int nw, const void *vals, uint64_t rows, const uint8_t *valid) {
    W5In c = {0};
    c.kind = W5I_NUMBERS; c.name = (const uint8_t *)name; c.name_len = (uint32_t)strlen(name);
    c.rows = rows; c.valid = valid; c.nk = nk; c.nw = nw; c.values = vals;
    return c;
}
static W5In mk_text(const char *name, const uint8_t *bytes, const uint64_t *ends, uint64_t rows, const uint8_t *valid) {
    W5In c = {0};
    c.kind = W5I_TEXT; c.name = (const uint8_t *)name; c.name_len = (uint32_t)strlen(name);
    c.rows = rows; c.valid = valid; c.bytes = bytes; c.ends = ends;
    return c;
}
static void build_text(const char *const *strs, uint64_t n, const uint8_t *valid, uint8_t **out_b, uint64_t **out_e) {
    uint64_t total = 0;
    uint64_t *ends = (uint64_t *)malloc(n * 8 + 8);
    for (uint64_t i = 0; i < n; i++) {
        size_t l = (valid && !valid[i]) || !strs[i] ? 0 : strlen(strs[i]);
        total += l;
        ends[i] = total;
    }
    uint8_t *buf = (uint8_t *)malloc(total + 1);
    uint64_t at = 0;
    for (uint64_t i = 0; i < n; i++) {
        size_t l = (valid && !valid[i]) || !strs[i] ? 0 : strlen(strs[i]);
        if (l) { memcpy(buf + at, strs[i], l); at += l; }
    }
    *out_b = buf; *out_e = ends;
}
static uint64_t rng_s = 0x5A17C0FFEE123456ull;
static uint64_t rng(void) {
    uint64_t x = rng_s;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_s = x;
    return x;
}

static void test_types_roundtrip(void) {
    enum { N = 512 };
    int8_t ci8[N]; int32_t ci32[N]; int64_t ci64[N], ts[N], dec[N];
    uint64_t cu64[N]; double cf8[N]; uint8_t cb[N], cv[N];
    uint32_t ch[N], nom[N];
    static const char *lvl[] = {"cat", "dog", "bird"};
    uint8_t *lb; uint64_t *le;
    build_text(lvl, 3, NULL, &lb, &le);
    for (int i = 0; i < N; i++) {
        cv[i] = (uint8_t)(i % 11 != 0);
        ci8[i] = (int8_t)((i % 200) - 100);
        ci32[i] = i * 7919 - 100000;
        ci64[i] = (int64_t)i * 1000003LL - 50000000LL;
        cu64[i] = (uint64_t)i * 0x9E3779B9ull;
        cf8[i] = (double)(i - 256) * 0.5;
        cb[i] = (uint8_t)(i & 1);
        ts[i] = 1700000000000LL + (int64_t)i * 1000LL;
        dec[i] = (int64_t)(i - 100) * 25;
        ch[i] = cv[i] ? (uint32_t)('a' + (i % 26)) : 0;
        nom[i] = cv[i] ? (uint32_t)(i % 3) : 0;
    }
    cf8[1] = -0.0; cf8[2] = INFINITY; cf8[3] = -INFINITY; cf8[4] = NAN;
    W5In cols[10] = {
        mk_num("i8", 'i', 1, ci8, N, NULL), mk_num("i32", 'i', 4, ci32, N, cv),
        mk_num("i64", 'i', 8, ci64, N, NULL), mk_num("u64", 'u', 8, cu64, N, NULL),
        mk_num("f8", 'f', 8, cf8, N, cv), mk_num("b", 'b', 1, cb, N, NULL),
    };
    cols[6].kind = W5I_DATETIME; cols[6].name = (const uint8_t *)"ts"; cols[6].name_len = 2; cols[6].rows = N; cols[6].values = ts; cols[6].unit = 7; cols[6].valid = cv;
    cols[7].kind = W5I_DECIMAL;  cols[7].name = (const uint8_t *)"dec"; cols[7].name_len = 3; cols[7].rows = N; cols[7].values = dec; cols[7].places = 2;
    cols[8].kind = W5I_CHAR;     cols[8].name = (const uint8_t *)"ch"; cols[8].name_len = 2; cols[8].rows = N; cols[8].codes = ch; cols[8].valid = cv;
    cols[9].kind = W5I_LABELS;   cols[9].name = (const uint8_t *)"nom"; cols[9].name_len = 3; cols[9].rows = N; cols[9].codes = nom; cols[9].lbytes = lb; cols[9].lends = le; cols[9].nlevels = 3; cols[9].valid = cv;

    char p[512], e[512] = "";
    tpath(p, sizeof p, "types.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, cols, 10, &w, e, sizeof e) == 0, "write: %s", e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "open: %s", e);
    CHECKF(w5r_verify(r, e, sizeof e) == 0, "verify: %s", e);
    CHECK(w5r_rows(r) == N && w5r_ncols(r) == 10, "dims");

    W5Val v = {0};
    CHECKF(w5r_values(r, 1, 0, N, &v, e, sizeof e) == 0, "read i32: %s", e);
    CHECK(v.valid != NULL, "i32 valid");
    for (int i = 0; i < N; i++) {
        CHECK(v.valid[i] == cv[i], "i32 valid[i]");
        if (cv[i]) CHECK(((int32_t *)v.data)[i] == ci32[i], "i32 val");
    }
    w5v_free(&v);

    CHECKF(w5r_values(r, 4, 0, N, &v, e, sizeof e) == 0, "read f8: %s", e);
    CHECK(isinf(((double *)v.data)[2]) && ((double *)v.data)[2] > 0, "+inf");
    CHECK(isinf(((double *)v.data)[3]) && ((double *)v.data)[3] < 0, "-inf");
    CHECK(isnan(((double *)v.data)[4]), "nan");
    CHECK(signbit(((double *)v.data)[1]), "-0.0");
    w5v_free(&v);

    CHECKF(w5r_values(r, 7, 0, N, &v, e, sizeof e) == 0, "read dec: %s", e);
    CHECK(v.kind == W5V_DECIMAL && v.places == 2, "dec meta");
    for (int i = 0; i < N; i++) CHECK(((int64_t *)v.data)[i] == dec[i], "dec val");
    w5v_free(&v);

    CHECKF(w5r_values(r, 9, 0, N, &v, e, sizeof e) == 0, "read nom: %s", e);
    CHECK(v.kind == W5V_LABELS && v.nlevels == 3, "nom meta");
    for (int i = 0; i < N; i++) if (cv[i]) CHECK(((uint32_t *)v.data)[i] == nom[i], "nom val");
    w5v_free(&v);

    w5r_close(r);
    free(lb); free(le);
}

static void test_text_vocab_and_cluster(void) {
    enum { N = 400 };
    const char *ss[N]; char *own[N]; uint8_t valid[N];
    for (int i = 0; i < N; i++) {
        valid[i] = (uint8_t)(i % 13 != 0);
        own[i] = (char *)malloc(64);
        snprintf(own[i], 64, "item-%03d-%s", i % 20, (i & 1) ? "alpha" : "beta-\xc3\xa9");
        ss[i] = own[i];
    }
    uint8_t *tb; uint64_t *te;
    build_text(ss, N, valid, &tb, &te);
    int64_t k[N];
    for (int i = 0; i < N; i++) k[i] = (N - i) % 50;
    W5In cols[] = { mk_num("k", 'i', 8, k, N, NULL), mk_text("s", tb, te, N, valid) };
    W5Write w; w5_write_defaults(&w);
    w.vocabulary = 1;
    w.cluster_by = (const uint8_t *)"k"; w.cluster_len = 1;
    char p[512], e[512] = "";
    tpath(p, sizeof p, "cluster.vcol");
    CHECKF(w5_write(p, cols, 2, &w, e, sizeof e) == 0, "write: %s", e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "open: %s", e);
    CHECK(w5r_cluster(r) == 0, "cluster col");
    uint64_t *orig = w5r_original_rows(r, e, sizeof e);
    CHECK(orig != NULL, "orig rows");
    free(orig);
    W5Val v = {0};
    CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "read k: %s", e);
    for (int i = 1; i < N; i++) CHECK(((int64_t *)v.data)[i - 1] <= ((int64_t *)v.data)[i], "sorted");
    w5v_free(&v);
    uint64_t *rows = NULL, nr = 0;
    CHECKF(w5r_find(r, 0, (const uint8_t *)"7", 1, (const uint8_t *)"7", 1, &rows, &nr, e, sizeof e) == 0, "find k=7: %s", e);
    CHECK(nr == N / 50, "find count");
    free(rows);
    w5r_close(r);
    free(tb); free(te);
    for (int i = 0; i < N; i++) free(own[i]);
}

static void test_documents_and_hash_key(void) {
    enum { N = 64 };
    const char *docs[N], *keys[N]; char *own[N], *kown[N];
    for (int i = 0; i < N; i++) {
        kown[i] = (char *)malloc(16);
        snprintf(kown[i], 16, "u%d", i);
        keys[i] = kown[i];
        own[i] = (char *)malloc(96);
        snprintf(own[i], 96, "{\"id\":\"u%d\",\"val\":%d,\"nested\":{\"ok\":true}}", i, i * 3);
        docs[i] = own[i];
    }
    uint8_t *db, *kb; uint64_t *de, *ke;
    build_text(docs, N, NULL, &db, &de);
    build_text(keys, N, NULL, &kb, &ke);
    W5In cols[2] = {0};
    cols[0] = mk_text("id", kb, ke, N, NULL);
    cols[1].kind = W5I_DOCS; cols[1].name = (const uint8_t *)"d"; cols[1].name_len = 1;
    cols[1].rows = N; cols[1].bytes = db; cols[1].ends = de; cols[1].mode = 2;
    cols[1].key = (const uint8_t *)"id"; cols[1].key_len = 2;
    char p[512], e[512] = "";
    tpath(p, sizeof p, "docs.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, cols, 2, &w, e, sizeof e) == 0, "write: %s", e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "open: %s", e);
    int64_t got = w5r_row_of(r, 1, 0, (const uint8_t *)"u19", 3, 0, e, sizeof e);
    CHECK(got == 19, "row_of u19");
    int64_t miss = w5r_row_of(r, 1, 0, (const uint8_t *)"nope", 4, 0, e, sizeof e);
    CHECK(miss == -1, "row_of miss");
    WJBuf jb = {0};
    CHECKF(w5r_field(r, 1, 19, (const uint8_t *)"val", 3, &jb, e, sizeof e) == 0, "field val: %s", e);
    CHECK(jb.n == 2 && !memcmp(jb.p, "57", 2), "field val == 57");
    jb.n = 0;
    CHECKF(w5r_fields(r, 1, &jb, e, sizeof e) == 0, "fields: %s", e);
    CHECK(jb.n > 10, "fields non-empty");
    free(jb.p);
    w5r_close(r);
    free(db); free(de); free(kb); free(ke);
    for (int i = 0; i < N; i++) { free(own[i]); free(kown[i]); }
}

static void test_lossy_codecs_and_related(void) {
    enum { N = 64, H = 16, W = 16 };
    uint8_t imgs[N * H * W];
    for (int i = 0; i < N; i++)
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                imgs[i * H * W + y * W + x] = (uint8_t)((x * 10 + y * 6 + i * 2) & 255);
    uint32_t shape[2] = {H, W};
    W5In col = {0};
    col.kind = W5I_ARRAY; col.name = (const uint8_t *)"img"; col.name_len = 3; col.rows = N;
    col.arr = (W5Arr){0xE1, 'u', 1, imgs, 2, shape, NULL, 1, 5.0, 0, 0};
    char p[512], e[512] = "";
    tpath(p, sizeof p, "lossy.vcol");
    W5Write w; w5_write_defaults(&w);
    col.arr.code = 0xE0; CHECK(w5_write(p, &col, 1, &w, e, sizeof e) != 0, "a type that no reader knows was written"); col.arr.code = 0xE1;
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "write: %s", e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "open: %s", e);
    W5Val v = {0};
    CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "read: %s", e);
    double sse = 0;
    for (int i = 0; i < N * H * W; i++) {
        double d = (double)v.data[i] - (double)imgs[i];
        sse += d * d;
    }
    double rmse = sqrt(sse / (double)(N * H * W));
    CHECKF(rmse <= 5.01, "rmse %f > 5.0", rmse);
    w5v_free(&v);
    w5r_close(r);
}

/* rows longer than the pieces that threads read (1 MiB), and tensors of one axis, which are stored as vectors are. Every part of the rows is read */
static void long_rows(int code, uint32_t ndim, uint32_t len, int own_shapes, int safe) {
    enum { N = 5 };
    uint32_t shape[2] = {len, 1}, shapes[2 * N];
    uint64_t at[N + 1] = {0};
    if (ndim == 2) { shape[0] = 64; shape[1] = len / 64; }
    for (uint32_t r = 0; r < N; r++) {
        for (uint32_t k = 0; k < ndim; k++) shapes[r * ndim + k] = shape[k] - (own_shapes && !k ? r : 0);
        at[r + 1] = at[r] + (uint64_t)shapes[r * ndim] * (ndim == 2 ? shapes[r * ndim + 1] : 1);
    }
    uint8_t *x = (uint8_t *)malloc(at[N]);
    CHECK(x != NULL, "memory");
    for (uint64_t k = 0; k < at[N]; k++) x[k] = (uint8_t)(k / 4096 * 7 + k / len);
    W5In col = {0};
    col.kind = W5I_ARRAY; col.name = (const uint8_t *)"t"; col.name_len = 1; col.rows = N;
    col.arr = (W5Arr){code, 'u', 1, x, ndim, own_shapes ? NULL : shape, own_shapes ? shapes : NULL, 0, 0, 0, 0};
    char p[512], e[512] = "";
    tpath(p, sizeof p, "long_rows.vcol");
    W5Write o; w5_write_defaults(&o);
    o.safe = safe;
    CHECKF(w5_write(p, &col, 1, &o, e, sizeof e) == 0, "write %x, %u bytes: %s", (unsigned)code, len, e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "open: %s", e);
    for (uint64_t from = 0; from < N; from++) for (uint64_t n = 1; n <= N - from; n++) {
        W5Val v = {0};
        CHECKF(w5r_values(r, 0, from, n, &v, e, sizeof e) == 0, "read %x, %u bytes, own shapes %d, safe %d: %s", (unsigned)code, len, own_shapes, safe, e);
        CHECKF(v.ndim == ndim && !memcmp(v.data, x + at[from], at[from + n] - at[from]), "%x, %u bytes: rows %d+%d", (unsigned)code, len, (int)from, (int)n);
        w5v_free(&v);
    }
    w5r_close(r); free(x);
}
static void test_long_rows(void) {
    static const uint32_t len[] = {64, 1u << 16, (1u << 16) + 64, (1u << 20) - 64, 1u << 20, (1u << 20) + 64, 3u << 20};
    for (size_t z = 0; z < sizeof len / sizeof *len; z++) for (int own = 0; own < 2; own++) for (int safe = 0; safe < 2 - own; safe++) {
        long_rows(0xE4, 1, len[z], own, safe);
        long_rows(0xE5, 2, len[z], own, safe);
        long_rows(0xE6, 1, len[z], own, safe);
        long_rows(0xE6, 2, len[z], own, safe);
    }
}

static void test_lzma_and_budget(void) {
    static const char *para =
        "Columnar storage with bounded programs, checksums, independent checking, and built-in LZMA coding "
        "without external liblzma dependencies. ";
    enum { N = 32 };
    const char *ss[N]; char *own[N];
    for (int i = 0; i < N; i++) {
        own[i] = (char *)malloc(512);
        snprintf(own[i], 512, "%s%srow=%d", para, para, i);
        ss[i] = own[i];
    }
    uint8_t *tb; uint64_t *te;
    build_text(ss, N, NULL, &tb, &te);
    W5In col = mk_text("txt", tb, te, N, NULL);
    char p1[512], p2[512], e[512] = "";
    tpath(p1, sizeof p1, "lzma_opt.vcol");
    tpath(p2, sizeof p2, "lzma_bud.vcol");
    W5Write w; w5_write_defaults(&w); w.optimize = 1;
    CHECKF(w5_write(p1, &col, 1, &w, e, sizeof e) == 0, "opt write: %s", e);
    W5R *r = w5r_open(p1, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "opt verify: %s", e);
    w5r_close(r);
    w5_write_defaults(&w); w.budget = 0.5;
    CHECKF(w5_write(p2, &col, 1, &w, e, sizeof e) == 0, "budget write: %s", e);
    r = w5r_open(p2, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "budget verify: %s", e);
    w5r_close(r);
    free(tb); free(te);
    for (int i = 0; i < N; i++) free(own[i]);
}

static void test_hashdir(void) {
    enum { N = 40000 };
    int64_t *ids = (int64_t *)malloc(N * sizeof *ids);
    double *flts = (double *)malloc(N * sizeof *flts);
    char **own = (char **)malloc(N * sizeof *own);
    const char **strs = (const char **)malloc(N * sizeof *strs);
    rng_s = 0x1122334455667788ull;
    for (int i = 0; i < N; i++) {
        ids[i] = (int64_t)rng();
        flts[i] = (double)(i == 100 ? -0.0 : (double)(i % 10000) * 0.25);
        own[i] = (char *)malloc(32);
        snprintf(own[i], 32, "key-%08x", (uint32_t)(i * 2654435761u));
        strs[i] = own[i];
    }
    ids[12345] = 424242424242LL;
    int64_t target_id = 424242424242LL;
    char target_s[32];
    snprintf(target_s, sizeof target_s, "%s", strs[25000]);
    uint8_t *sb; uint64_t *se;
    build_text(strs, N, NULL, &sb, &se);
    W5In cols[] = {
        mk_num("id", 'i', 8, ids, N, NULL),
        mk_num("flt", 'f', 8, flts, N, NULL),
        mk_text("s", sb, se, N, NULL)
    };
    char p_no[512], p_hd[512], e[512] = "";
    tpath(p_no, sizeof p_no, "hd_no.vcol");
    tpath(p_hd, sizeof p_hd, "hd_yes.vcol");

    W5Write w; w5_write_defaults(&w);
    w.chunk_bytes = 2048;
    CHECKF(w5_write(p_no, cols, 3, &w, e, sizeof e) == 0, "write no-hd: %s", e);
    static const char *const hd[] = {"id", "flt", "s"};
    w.hash_dir = hd; w.nhash_dir = 3;
    CHECKF(w5_write(p_hd, cols, 3, &w, e, sizeof e) == 0, "write hd: %s", e);

    char qid[64];
    snprintf(qid, sizeof qid, "%lld", (long long)target_id);
    W5R *r_no = w5r_open(p_no, 0, 0, 2, e, sizeof e);
    W5R *r_hd = w5r_open(p_hd, 0, 0, 2, e, sizeof e);
    CHECK(r_no && r_hd, "open both");

    uint64_t st_no[2], st_hd[2], *got_no = NULL, n_no = 0, *got_hd = NULL, n_hd = 0;
    v5_stats(w5r_core(r_no), st_no, 1);
    CHECKF(w5r_find(r_no, 0, (const uint8_t *)qid, strlen(qid), (const uint8_t *)qid, strlen(qid), &got_no, &n_no, e, sizeof e) == 0, "find no-hd: %s", e);
    v5_stats(w5r_core(r_no), st_no, 1);

    v5_stats(w5r_core(r_hd), st_hd, 1);
    CHECKF(w5r_find(r_hd, 0, (const uint8_t *)qid, strlen(qid), (const uint8_t *)qid, strlen(qid), &got_hd, &n_hd, e, sizeof e) == 0, "find hd: %s", e);
    v5_stats(w5r_core(r_hd), st_hd, 1);

    CHECK(n_no == 1 && n_hd == 1 && got_no[0] == 12345 && got_hd[0] == 12345, "id match");
    CHECKF(st_hd[1] * 4 < st_no[1], "hashdir should read far fewer bytes: hd=%llu no=%llu", (unsigned long long)st_hd[1], (unsigned long long)st_no[1]);
    free(got_no); free(got_hd);

    /* float -0.0 == 0.0 */
    CHECKF(w5r_find(r_hd, 1, (const uint8_t *)"0", 1, (const uint8_t *)"0", 1, &got_hd, &n_hd, e, sizeof e) == 0, "find 0.0: %s", e);
    CHECK(n_hd >= 1 && got_hd[0] == 0 && got_hd[1] == 100, "float -0.0 normalized");
    free(got_hd);

    /* text exact lookup */
    CHECKF(w5r_find(r_hd, 2, (const uint8_t *)target_s, strlen(target_s), (const uint8_t *)target_s, strlen(target_s), &got_hd, &n_hd, e, sizeof e) == 0, "find s: %s", e);
    CHECK(n_hd == 1 && got_hd[0] == 25000, "text match");
    free(got_hd);

    /* absent value */
    CHECKF(w5r_find(r_hd, 0, (const uint8_t *)"999999999999", 12, (const uint8_t *)"999999999999", 12, &got_hd, &n_hd, e, sizeof e) == 0, "find miss: %s", e);
    CHECK(n_hd == 0, "miss == 0");
    free(got_hd);

    w5r_close(r_no);
    w5r_close(r_hd);

    /* update renews vcol.hashdir */
    int64_t new_id = 777777777777LL;
    W5In upd = mk_num("id", 'i', 8, &new_id, 1, NULL);
    W5Write uw; w5_write_defaults(&uw);
    uw.chunk_bytes = 2048; uw.purge = W5_PURGE_NOW;                  /* one image again, which is what w5r_open reads */
    CHECKF(w5_update(p_hd, 12345, &upd, 1, &uw, e, sizeof e) == 0, "update: %s", e);
    r_hd = w5r_open(p_hd, 0, 0, 2, e, sizeof e);
    CHECKF(r_hd != NULL, "reopen after update: %s", e);
    CHECK(w5r_find(r_hd, 0, (const uint8_t *)qid, strlen(qid), (const uint8_t *)qid, strlen(qid), &got_hd, &n_hd, e, sizeof e) == 0 && n_hd == 0, "old id gone");
    free(got_hd);
    CHECK(w5r_find(r_hd, 0, (const uint8_t *)"777777777777", 12, (const uint8_t *)"777777777777", 12, &got_hd, &n_hd, e, sizeof e) == 0 && n_hd == 1 && got_hd[0] == 12345, "new id found");
    free(got_hd);
    w5r_close(r_hd);

    free(ids); free(flts); free(sb); free(se);
    for (int i = 0; i < N; i++) free(own[i]);
    free(own); free(strs);
}

static void test_readahead_window(void) {
    enum { N = 131072 };
    uint64_t *vals = (uint64_t *)malloc(N * sizeof *vals);
    rng_s = 0xABCDEF0123456789ull;
    for (int i = 0; i < N; i++) vals[i] = rng();
    W5In col = mk_num("x", 'u', 8, vals, N, NULL);
    char p[512], e[512] = "";
    tpath(p, sizeof p, "stream.vcol");
    W5Write w; w5_write_defaults(&w);
    w.chunk_bytes = 8192;
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "write: %s", e);

    int prev = v9_get_no_mmap();
    v9_set_no_mmap(1);
    V5File *f = v5_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(f != NULL, "open no_mmap: %s", e);
    uint64_t w0 = v5_readahead_window(f);
    CHECK(w0 == (256ull << 10), "initial window 256 KiB");
    uint64_t *buf = (uint64_t *)malloc(1024 * sizeof *buf);
    uint64_t st[2];
    v5_stats(f, st, 1);
    uint64_t max_w = w0;
    for (uint64_t off = 0; off < N; off += 1024) {
        uint64_t cnt = 1024;
        CHECKF(v5_read(f, 0, &off, &cnt, 1, (uint8_t *)buf, cnt * 8, e, sizeof e) == 0, "seq read: %s", e);
        CHECK(!memcmp(buf, vals + off, cnt * 8), "seq data match");
        uint64_t cur = v5_readahead_window(f);
        if (cur > max_w) max_w = cur;
    }
    v5_stats(f, st, 1);
    CHECKF(max_w > w0, "window should grow on sequential scan: w0=%llu max=%llu", (unsigned long long)w0, (unsigned long long)max_w);
    CHECKF(st[0] < 64, "buffered sequential reads should do fewer syscalls than chunks: reads=%llu", (unsigned long long)st[0]);

    /* random jumps shrink window */
    uint64_t jumps[] = {N - 1024, 0, N / 2, 1024 * 3, N - 4096, 1024 * 7, N / 3, 1024 * 2, N - 8192, 0};
    for (size_t j = 0; j < sizeof jumps / sizeof *jumps; j++) {
        uint64_t cnt = 1024;
        CHECKF(v5_read(f, 0, &jumps[j], &cnt, 1, (uint8_t *)buf, cnt * 8, e, sizeof e) == 0, "rand read: %s", e);
        CHECK(!memcmp(buf, vals + jumps[j], cnt * 8), "rand data match");
    }
    CHECKF(v5_readahead_window(f) < max_w, "window should shrink on random access: cur=%llu max=%llu", (unsigned long long)v5_readahead_window(f), (unsigned long long)max_w);

    v5_close(f);
    v9_set_no_mmap(prev);
    free(buf);
    free(vals);
}

static void test_container_edits_and_repair(void) {
    enum { N = 100 };
    int64_t a[N], b[N];
    for (int i = 0; i < N; i++) { a[i] = i; b[i] = i * 10; }
    W5In cols[] = { mk_num("a", 'i', 8, a, N, NULL), mk_num("b", 'i', 8, b, N, NULL) };
    char p[512], e[512] = "";
    tpath(p, sizeof p, "box.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, cols, 2, &w, e, sizeof e) == 0, "write: %s", e);

    uint64_t gen = 0;
    CHECKF(w5_append(p, cols, 2, &w, &gen, e, sizeof e) == 0, "append: %s", e);
    uint64_t gens, rows; uint32_t segs;
    CHECKF(w5box_verify_chain(p, &gens, &segs, &rows, e, sizeof e) == 0, "verify_chain: %s", e);
    CHECK(segs == 2 && rows == 2 * N, "chain stats");

    /* simulate truncated append and repair */
    FILE *fp = fopen(p, "ab");
    CHECK(fp != NULL, "fopen ab");
    uint8_t junk[32] = {1, 2, 3, 4};
    fwrite(junk, 1, sizeof junk, fp);
    fclose(fp);
    char status[128]; uint64_t cut = 0;
    CHECKF(w5box_repair(p, 1, NULL, status, sizeof status, &cut, e, sizeof e) == 0, "repair: %s", e);
    CHECK(!strcmp(status, "repaired"), "status repaired");
    CHECKF(w5box_verify_chain(p, &gens, &segs, &rows, e, sizeof e) == 0, "verify after repair: %s", e);

    CHECKF(w5_delete(p, 10, 5, &w, e, sizeof e) == 0, "delete: %s", e);
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL && w5set_rows(s) == 2 * N - 5, "rows after delete");
    w5set_close(s);

    CHECKF(w5_compact(p, &w, e, sizeof e) == 0, "compact: %s", e);
    CHECK(w5box_is(p) == 0, "compacted is single file");
}

static void test_signatures_and_csv(void) {
    enum { N = 10 };
    int64_t a[N];
    for (int i = 0; i < N; i++) a[i] = i;
    W5In col = mk_num("a", 'i', 8, a, N, NULL);
    char p[512], priv[512], pub[512], sig[512], csv[512], e[512] = "", fp[65], out[4200];
    tpath(p, sizeof p, "sig.vcol");
    tpath(priv, sizeof priv, "ed.key");
    tpath(pub, sizeof pub, "ed.pub");
    tpath(sig, sizeof sig, "sig.vcol.sig");
    tpath(csv, sizeof csv, "dump.csv");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "write: %s", e);
    CHECKF(w5_keygen(priv, pub, NULL, fp, e, sizeof e) == 0, "keygen: %s", e);
    CHECKF(w5_sign(p, priv, sig, NULL, out, sizeof out, e, sizeof e) == 0, "sign: %s", e);
    CHECKF(w5_check_sig(p, pub, sig, fp, e, sizeof e) == 0, "check_sig: %s", e);

    /* CSV export and re-import */
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL, "open for dump");
    FILE *f = fopen(csv, "wb");
    CHECK(f != NULL, "fopen csv");
    CHECKF(w5_dump(s, NULL, 0, NULL, 0, -1, 0, 0, 1, f, e, sizeof e) == 0, "dump csv: %s", e);
    fclose(f);
    w5set_close(s);

    W5Keep keep = {0}; W5In *in = NULL; uint32_t nc = 0;
    CHECKF(w5_read_csv(csv, &in, &nc, &keep, e, sizeof e) >= 0 && nc == 1 && in[0].rows == N, "read_csv: %s", e);
    w5b_keep_free(&keep);
}

static void test_parallel_and_fast_path(void) {
    enum { N = 16384 };
    int64_t *a = (int64_t *)malloc(N * sizeof *a);
    int64_t *b = (int64_t *)malloc(N * sizeof *b);
    int64_t *low = (int64_t *)malloc(N * sizeof *low);
    for (int i = 0; i < N; i++) { a[i] = i; b[i] = (int64_t)i * 7 - 500; low[i] = i % 4; }
    W5In cols[3] = {
        mk_num("a", 'i', 8, a, N, NULL),
        mk_num("b", 'i', 8, b, N, NULL),
        mk_num("low", 'i', 8, low, N, NULL),
    };
    char p[512], e[512] = "";
    tpath(p, sizeof p, "fast.vcol");
    W5Write w; w5_write_defaults(&w);
    w.level = 1;
    w.chunk_bytes = 2048;
    static const char *const hd[] = {"a", "low"};
    w.hash_dir = hd; w.nhash_dir = 2;
    CHECKF(w5_write(p, cols, 3, &w, e, sizeof e) == 0, "lvl1 write: %s", e);

    /* verify low-cardinality column skipped HDI5 while high-cardinality column kept it */
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECKF(s != NULL, "open: %s", e);
    W5R *r = w5set_file(s, 0, NULL);
    int has_a = 0, has_low = 0;
    for (uint32_t q = 0; q < w5r_next(r); q++) {
        const uint8_t *nm, *dt; uint32_t nl; int64_t col; int cr, fl; uint64_t dl;
        w5r_ext(r, q, &nm, &nl, &col, &cr, &fl, &dt, &dl);
        if (nl == 12 && !memcmp(nm, "vcol.hashdir", 12)) {
            if (col == 0) has_a = 1;
            if (col == 2) has_low = 1;
        }
    }
    CHECK(has_a == 1, "high-card column keeps hashdir");
    CHECK(has_low == 0, "low-card column skips hashdir");

    /* parallel multi-column read matches values */
    uint32_t cids[3] = {0, 1, 2};
    W5Val outs[3] = {0};
    CHECKF(w5set_read_columns(s, cids, 3, 0, N, 4, outs, e, sizeof e) == 0, "read_columns: %s", e);
    for (int i = 0; i < N; i++) {
        CHECK(((int64_t *)outs[0].data)[i] == a[i], "par col a");
        CHECK(((int64_t *)outs[1].data)[i] == b[i], "par col b");
        CHECK(((int64_t *)outs[2].data)[i] == low[i], "par col low");
    }
    for (int k = 0; k < 3; k++) w5v_free(&outs[k]);
    w5set_close(s);

    /* append second segment and test parallel multi-segment find */
    uint64_t gen = 0;
    CHECKF(w5_append(p, cols, 3, &w, &gen, e, sizeof e) == 0, "append: %s", e);
    s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL, "reopen container");
    uint64_t *found = NULL, nf = 0;
    CHECKF(w5set_find(s, 0, (const uint8_t *)"123", 3, (const uint8_t *)"123", 3, &found, &nf, e, sizeof e) == 0, "par find: %s", e);
    CHECK(nf == 2 && found[0] == 123 && found[1] == N + 123, "par find rows");
    free(found);
    w5set_close(s);

    free(a); free(b); free(low);
}

static void test_timetree(void) {
    /* 1. Year encoding/decoding: leap, non-leap century, BCE, millennium & 256-yr timeframe boundaries */
    int32_t ys[] = {0, 1, 255, 256, 511, 512, 767, 768, 999, 1000, 1900, 1970, 2000, 2024, 2100, 15999, -44, -2000, -15999};
    for (size_t i = 0; i < sizeof ys / sizeof *ys; i++) {
        uint16_t code = w5_year_encode(ys[i]);
        int leap = 0, bce = 0;
        int32_t dec = w5_year_decode(code, &leap, &bce);
        CHECKF(dec == ys[i], "year roundtrip %d -> %d (code=0x%04x)", ys[i], dec, code);
        CHECKF(bce == (ys[i] < 0), "bce flag %d", ys[i]);
        int exp_leap = (ys[i] % 4 == 0 && ys[i] % 100 != 0) || (ys[i] % 400 == 0);
        CHECKF(leap == exp_leap, "leap flag %d", ys[i]);
    }

    /* 2. Dynamic level pruning: date-only (year/month/day -> 0x0007) */
    W5DateTime d_date[4] = {
        {.year = 2024, .month = 2, .day = 29},
        {.year = 2024, .month = 1, .day = 1},
        {.year = 2024, .month = 2, .day = 29},
        {.year = 2025, .month = 12, .day = 31},
    };
    uint8_t *tbuf = NULL; uint64_t tlen = 0; uint32_t ids[4] = {0}, U = 0; int hn = 0;
    char e[256] = "";
    CHECKF(w5tt_build(d_date, 4, NULL, 3, &tbuf, &tlen, ids, &U, &hn, e, sizeof e) == 0, "tt date build: %s", e);
    CHECK(U == 3 && !hn, "date unique count");
    CHECK(ids[0] == ids[2] && ids[1] < ids[0] && ids[0] < ids[3], "date sorted ids");
    W5TimeTree *tt = w5tt_open(tbuf, tlen, e, sizeof e);
    CHECKF(tt != NULL, "tt date open: %s", e);
    CHECKF(w5tt_level_mask(tt) == 0x0007u, "date mask=0x%04x", w5tt_level_mask(tt));
    for (int i = 0; i < 4; i++) {
        CHECK(w5tt_lookup(tt, &d_date[i]) == (int64_t)ids[i], "tt date fwd");
        W5DateTime rev;
        CHECK(w5tt_reverse(tt, ids[i], &rev) == 0, "tt date rev");
        CHECK(rev.year == d_date[i].year && rev.month == d_date[i].month && rev.day == d_date[i].day, "tt date rev match");
    }
    uint32_t f_id = 0, l_id = 0;
    CHECK(w5tt_range(tt, &d_date[1], &d_date[0], &f_id, &l_id) && f_id == 0 && l_id == 1, "tt date range");
    w5tt_close(tt); free(tbuf);

    /* 3. Full 12-level sub-nanosecond (ps, fs, as -> mask 0x0FFF) */
    W5DateTime d_full[2] = {
        {.year = 2026, .month = 6, .day = 15, .hour = 12, .minute = 34, .second = 56, .ms = 789, .us = 123, .ns = 456, .ps = 321, .fs = 654, .as_ = 987},
        {.year = 2026, .month = 6, .day = 15, .hour = 12, .minute = 34, .second = 56, .ms = 789, .us = 123, .ns = 456, .ps = 321, .fs = 654, .as_ = 988},
    };
    uint32_t id2[2] = {0};
    CHECKF(w5tt_build(d_full, 2, NULL, 12, &tbuf, &tlen, id2, &U, &hn, e, sizeof e) == 0, "tt full build: %s", e);
    tt = w5tt_open(tbuf, tlen, e, sizeof e);
    CHECKF(tt != NULL && w5tt_level_mask(tt) == 0x0FFFu, "full 12-level mask=0x%04x", tt ? w5tt_level_mask(tt) : 0);
    W5DateTime rev;
    CHECK(w5tt_reverse(tt, 0, &rev) == 0 && rev.ps == 321 && rev.fs == 654 && rev.as_ == 987, "full rev sub-ns");
    CHECK(w5tt_lookup(tt, &d_full[1]) == 1, "full fwd lookup");
    w5tt_close(tt); free(tbuf);

    /* 4. End-to-end v5 file round-trip + NaT + w5r_find + space savings on 100k repeated timestamps */
    enum { N = 100000 };
    int64_t *ts = (int64_t *)malloc(N * 8);
    int64_t base = 1704067200000000LL; /* 2024-01-01T00:00:00Z in us */
    for (int i = 0; i < N; i++) ts[i] = (i % 1000 == 0) ? INT64_MIN : base + (int64_t)(i % 64) * 3600000000LL;
    W5In col = {0};
    col.kind = W5I_DATETIME; col.name = (const uint8_t *)"ts"; col.name_len = 2; col.rows = N; col.values = ts; col.unit = 8;
    char p[512]; tpath(p, sizeof p, "timetree.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "tt write: %s", e);
    V9Stat st; v9_stat(p, &st);
    CHECKF(st.st_size < 120000, "timetree should compress 800KB repeated timestamps far down: %lld bytes", (long long)st.st_size);

    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "tt verify: %s", e);
    W5Val v = {0};
    CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "tt read: %s", e);
    CHECK(v.kind == W5V_DATETIME && v.unit == 8, "tt meta");
    for (int i = 0; i < N; i++) CHECKF(((int64_t *)v.data)[i] == ts[i], "tt val mismatch at %d", i);
    w5v_free(&v);

    /* range find on timetree */
    char lo_s[64], hi_s[64];
    snprintf(lo_s, sizeof lo_s, "%lld", (long long)(base + 5LL * 3600000000LL));
    snprintf(hi_s, sizeof hi_s, "%lld", (long long)(base + 5LL * 3600000000LL));
    uint64_t *found = NULL, nf = 0;
    CHECKF(w5r_find(r, 0, (const uint8_t *)lo_s, strlen(lo_s), (const uint8_t *)hi_s, strlen(hi_s), &found, &nf, e, sizeof e) == 0, "tt find: %s", e);
    uint64_t expect = 0;
    for (int i = 0; i < N; i++) if (ts[i] == base + 5LL * 3600000000LL) expect++;
    CHECKF(nf == expect, "tt find count %llu != %llu", (unsigned long long)nf, (unsigned long long)expect);
    free(found);
    w5r_close(r);
    free(ts);
    /* a level that says 2^30 + 1 entries: four times that is 4 in 32 bits */
    uint8_t big[40] = {0}; uint16_t two = 3; uint32_t many = (1u << 30) + 1, one = 1, left = many; size_t end = 26;
    memcpy(big, "DTR5", 4); big[4] = 1; memcpy(big + 6, &two, 2); memcpy(big + 8, &many, 4); memcpy(big + 16, &one, 4); memcpy(big + 20, &many, 4);
    for (; left > 127; left >>= 7) big[end++] = (uint8_t)(left | 128);
    big[end++] = (uint8_t)left;
    CHECK(w5tt_open(big, end + 8, e, sizeof e) == NULL, "tt with more entries than bytes");
}

static void test_semantic_strings(void) {
    char e[512] = "";
    enum { N = 400 };
    static const char *const urls[] = {
        "https://hr.eu.bbc.co.uk:8443/news/world?page=1#top",
        "http://www.example.com/index.html",
        "https://api.example.com/v1/items?id=42",
        "https://sub.a.b.bbc.co.uk/article",
        "http://192.168.1.10:8080/status",
        "http://localhost:3000/health",
        "https://user:pass@shop.example.co.in/cart",
        "not-a-url-fallback"
    };
    static const char *const emails[] = {
        "jane+work@hr.eu.bbc.co.uk",
        "alice@example.com",
        "bob@api.example.com",
        "admin@[192.168.1.10]",
        "support@bbc.co.uk",
        "fallback-not-email"
    };
    static const char *const phones[] = {
        "+1 6175550199",
        "+1 (617) 555-0199 ext. 402",
        "+39 0612345678",
        "+91 9876543210",
        "+44 8001111",
        "+1-416-555-0144"
    };
    uint8_t *ub = NULL, *eb = NULL, *pb = NULL;
    uint64_t *ue = (uint64_t *)malloc(N * 8), *ee = (uint64_t *)malloc(N * 8), *pe = (uint64_t *)malloc(N * 8);
    uint8_t *uv = (uint8_t *)malloc(N);
    uint64_t ul = 0, el = 0, pl = 0;
    for (int i = 0; i < N; i++) {
        uv[i] = (i % 50 == 0) ? 0 : 1;
        const char *us = uv[i] ? urls[i % 8] : "";
        const char *es = emails[i % 6];
        const char *ps = phones[i % 6];
        size_t un = strlen(us), en = strlen(es), pn = strlen(ps);
        ub = (uint8_t *)realloc(ub, ul + un + 1); if (un) memcpy(ub + ul, us, un); ul += un; ue[i] = ul;
        eb = (uint8_t *)realloc(eb, el + en + 1); memcpy(eb + el, es, en); el += en; ee[i] = el;
        pb = (uint8_t *)realloc(pb, pl + pn + 1); memcpy(pb + pl, ps, pn); pl += pn; pe[i] = pl;
    }
    W5In cols[3] = {0};
    cols[0].kind = W5I_URL;   cols[0].name = (const uint8_t *)"url";   cols[0].name_len = 3; cols[0].rows = N; cols[0].bytes = ub; cols[0].ends = ue; cols[0].valid = uv;
    cols[1].kind = W5I_EMAIL; cols[1].name = (const uint8_t *)"email"; cols[1].name_len = 5; cols[1].rows = N; cols[1].bytes = eb; cols[1].ends = ee;
    cols[2].kind = W5I_PHONE; cols[2].name = (const uint8_t *)"phone"; cols[2].name_len = 5; cols[2].rows = N; cols[2].bytes = pb; cols[2].ends = pe;

    char p[512]; tpath(p, sizeof p, "semantic.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, cols, 3, &w, e, sizeof e) == 0, "sem write: %s", e);

    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "sem verify: %s", e);

    for (int c = 0; c < 3; c++) {
        W5Val v = {0};
        CHECKF(w5r_values(r, (uint32_t)c, 0, N, &v, e, sizeof e) == 0, "sem read col %d: %s", c, e);
        CHECK(v.kind == W5V_BYTES, "sem bytes kind");
        for (int i = 0; i < N; i++) {
            if (c == 0 && !uv[i]) { CHECK(v.valid && !v.valid[i], "url null"); continue; }
            const char *exp = c == 0 ? urls[i % 8] : c == 1 ? emails[i % 6] : phones[i % 6];
            uint64_t a = i ? v.ends[i - 1] : 0, l = v.ends[i] - a;
            CHECKF(l == strlen(exp) && !memcmp(v.bytes + a, exp, l), "col %d row %d mismatch: got '%.*s' exp '%s'", c, i, (int)l, (const char *)v.bytes + a, exp);
        }
        w5v_free(&v);
    }

    /* Domain lookup on URL5 (bbc.co.uk hits indices 0 and 3 mod 8, skipping nulls) */
    uint64_t *found = NULL, nf = 0, exp_bbc = 0;
    for (int i = 0; i < N; i++) if (uv[i] && (i % 8 == 0 || i % 8 == 3)) exp_bbc++;
    CHECKF(w5r_url_find_domain(r, 0, "bbc", "co.uk", &found, &nf, e, sizeof e) == 0, "url domain find: %s", e);
    CHECKF(nf == exp_bbc, "url domain bbc.co.uk count %llu != %llu", (unsigned long long)nf, (unsigned long long)exp_bbc);
    free(found);

    /* Domain lookup on EML5 (example.com hits indices 1 and 2 mod 6) */
    uint64_t exp_ex = 0;
    for (int i = 0; i < N; i++) if (i % 6 == 1 || i % 6 == 2) exp_ex++;
    CHECKF(w5r_url_find_domain(r, 1, "example", "com", &found, &nf, e, sizeof e) == 0, "eml domain find: %s", e);
    CHECKF(nf == exp_ex, "eml domain example.com count %llu != %llu", (unsigned long long)nf, (unsigned long long)exp_ex);
    free(found);

    /* Calling code lookup on PHN5 (+39 hits index 2 mod 6, preserving leading zero) */
    uint64_t exp_it = 0;
    for (int i = 0; i < N; i++) if (i % 6 == 2) exp_it++;
    CHECKF(w5r_phone_find_cc(r, 2, "39", &found, &nf, e, sizeof e) == 0, "phone cc find: %s", e);
    CHECKF(nf == exp_it, "phone cc 39 count %llu != %llu", (unsigned long long)nf, (unsigned long long)exp_it);
    free(found);

    /* Exact w5r_find on PHN5 */
    const char *qph = "+39 0612345678";
    CHECKF(w5r_find(r, 2, (const uint8_t *)qph, strlen(qph), (const uint8_t *)qph, strlen(qph), &found, &nf, e, sizeof e) == 0, "phone exact find: %s", e);
    CHECKF(nf == exp_it, "phone exact count %llu != %llu", (unsigned long long)nf, (unsigned long long)exp_it);
    free(found);

    w5r_close(r);
    free(ub); free(eb); free(pb); free(ue); free(ee); free(pe); free(uv);
}

static void test_fec_repair(void) {
    char e[512] = "", status[256] = "";
    enum { N = 4096 };
    int64_t *vals = (int64_t *)malloc(N * 8);
    for (int i = 0; i < N; i++) vals[i] = (int64_t)i * 1009LL - 123456LL;
    W5In col = mk_num("v", 'i', 8, vals, N, NULL);
    char p[512]; tpath(p, sizeof p, "fec.vcol");
    W5Write w; w5_write_defaults(&w);
    w.fec_pct = 20;
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "fec write: %s", e);

    uint32_t bad = 0;
    CHECKF(w5_fec_verify(p, &bad, e, sizeof e) == 0 && bad == 0, "fec verify healthy: bad=%u %s", bad, e);
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "fec read healthy: %s", e);
    w5r_close(r);

    /* Corrupt header byte 0..7 and a payload byte in the middle */
    V9Stat sb; v9_stat(p, &sb);
    int fd = v9_open(p, O_RDWR | O_BINARY);
    CHECK(fd >= 0, "open rw");
    uint8_t junk[8] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04};
    CHECK(v9_pwrite(fd, junk, 8, 0) == 8, "corrupt header");
    uint64_t mid = (uint64_t)sb.st_size / 3;
    CHECK(v9_pwrite(fd, junk, 4, mid) == 4, "corrupt mid");
    v9_close_fd(fd);

    r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECK(r == NULL, "corrupted file should be refused");

    uint64_t cut = 0;
    CHECKF(w5box_repair(p, 0, NULL, status, sizeof status, &cut, e, sizeof e) == 0, "fec check: %s", e);
    CHECKF(!strcmp(status, "repairable (fec)"), "expected repairable (fec), got '%s'", status);

    CHECKF(w5box_repair(p, 1, NULL, status, sizeof status, &cut, e, sizeof e) == 0, "fec repair: %s", e);
    CHECKF(!strcmp(status, "repaired (fec)"), "expected repaired (fec), got '%s'", status);

    r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "verify after fec repair: %s", e);
    W5Val v = {0};
    CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "read after fec repair: %s", e);
    for (int i = 0; i < N; i++) CHECKF(((int64_t *)v.data)[i] == vals[i], "fec val mismatch %d", i);
    w5v_free(&v);
    w5r_close(r);
    free(vals);
}

static void test_append_columns(void) {
    char e[512] = "";
    enum { N = 300, M = 100 };
    int64_t *a = (int64_t *)malloc((N + M) * 8);
    double *b = (double *)malloc((N + M) * 8);
    int64_t *c = (int64_t *)malloc((N + M) * 8);
    for (int i = 0; i < N + M; i++) { a[i] = i; b[i] = (double)i * 0.5; c[i] = (int64_t)i * 10 - 50; }
    W5In base_cols[2] = { mk_num("a", 'i', 8, a, N, NULL), mk_num("b", 'f', 8, b, N, NULL) };
    char p[512]; tpath(p, sizeof p, "colgrp.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, base_cols, 2, &w, e, sizeof e) == 0, "cg write: %s", e);

    V9Stat st0; v9_stat(p, &st0);
    uint64_t orig_size = (uint64_t)st0.st_size;
    uint8_t *orig = (uint8_t *)malloc(orig_size);
    FILE *fp = fopen(p, "rb"); CHECK(fp && fread(orig, 1, orig_size, fp) == orig_size, "snap orig"); if (fp) fclose(fp);

    /* Append column c without rewriting [0..orig_size) */
    W5In new_col[1] = { mk_num("c", 'i', 8, c, N, NULL) };
    uint64_t gen = 0;
    CHECKF(w5_append_columns(p, new_col, 1, &w, &gen, e, sizeof e) == 0, "append_columns: %s", e);

    uint8_t *after = (uint8_t *)malloc(orig_size);
    fp = fopen(p, "rb"); CHECK(fp && fread(after, 1, orig_size, fp) == orig_size, "snap after"); if (fp) fclose(fp);
    CHECK(orig_size > VCOL_HDR_PREFIX_LEN && !memcmp(orig + VCOL_HDR_PREFIX_LEN, after + VCOL_HDR_PREFIX_LEN, orig_size - VCOL_HDR_PREFIX_LEN), "existing bytes [256..orig_size) must be untouched");      /* the prefix says that the file grows */
    free(orig); free(after);

    uint64_t gens = 0, rows = 0; uint32_t segs = 0;
    CHECKF(w5box_verify_chain(p, &gens, &segs, &rows, e, sizeof e) == 0, "verify chain: %s", e);
    CHECK(rows == N && segs == 2, "chain rows/segs");

    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL && w5set_ncols(s) == 3 && w5set_rows(s) == N, "open colgrp");
    W5Val vc = {0};
    CHECK(w5set_values(s, 2, 0, N, &vc, e, sizeof e) == 0, "read appended col");
    for (int i = 0; i < N; i++) CHECKF(((int64_t *)vc.data)[i] == c[i], "c mismatch %d", i);
    w5v_free(&vc);
    w5set_close(s);

    /* Append M more rows across all 3 columns (spans both column groups) */
    W5In more[3] = {
        mk_num("a", 'i', 8, a + N, M, NULL),
        mk_num("b", 'f', 8, b + N, M, NULL),
        mk_num("c", 'i', 8, c + N, M, NULL)
    };
    CHECKF(w5_append(p, more, 3, &w, &gen, e, sizeof e) == 0, "append rows on colgrp: %s", e);
    CHECKF(w5box_verify_chain(p, &gens, &segs, &rows, e, sizeof e) == 0, "verify chain after rows: %s", e);
    CHECK(rows == N + M && segs == 4, "chain rows/segs after append");

    s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL && w5set_ncols(s) == 3 && w5set_rows(s) == N + M, "reopen after rows");
    uint32_t cids[3] = {0, 1, 2};
    W5Val outs[3] = {0};
    CHECKF(w5set_read_columns(s, cids, 3, 0, N + M, 2, outs, e, sizeof e) == 0, "read_columns colgrp: %s", e);
    for (int i = 0; i < N + M; i++) {
        CHECK(((int64_t *)outs[0].data)[i] == a[i], "a mismatch");
        CHECK(((double *)outs[1].data)[i] == b[i], "b mismatch");
        CHECK(((int64_t *)outs[2].data)[i] == c[i], "c mismatch");
    }
    for (int k = 0; k < 3; k++) w5v_free(&outs[k]);
    w5set_close(s);

    /* Compact collapses multi-group container back into single image */
    CHECKF(w5_compact(p, &w, e, sizeof e) == 0, "compact colgrp: %s", e);
    s = w5set_open(p, 2, e, sizeof e);
    CHECKF(s != NULL && w5set_ncols(s) == 3 && w5set_rows(s) == N + M && w5set_verify(s, e, sizeof e) == 0, "verify after compact: %s", e);
    w5set_close(s);

    free(a); free(b); free(c);
}

static void test_unstructured_docs(void) {
    char e[512] = "";
    /* 1. Uniform object-array lifting (TableRef \x04) + w5r_doc_find on lifted child path + multi-segment append */
    {
        enum { N = 120, M = 40 };
        uint8_t *jb = NULL; uint64_t jl = 0;
        uint64_t *je = (uint64_t *)malloc((N + M) * 8);
        for (int i = 0; i < N + M; i++) {
            char doc[1024];
            int p = snprintf(doc, sizeof doc, "{\"id\":%d,\"env\":\"%s\",\"orders\":[", i, (i % 3 == 0) ? "prod" : "dev");
            for (int k = 0; k < 5; k++) {
                p += snprintf(doc + p, sizeof doc - (size_t)p, "%s{\"sku\":\"SKU-%02d\",\"qty\":%d,\"price\":%.2f}",
                              k ? "," : "", (i + k) % 12, (k + 1) * 2, 1.5 * (double)(k + 1));
            }
            p += snprintf(doc + p, sizeof doc - (size_t)p, "]}");
            jb = (uint8_t *)realloc(jb, jl + (size_t)p + 1);
            memcpy(jb + jl, doc, (size_t)p);
            jl += (uint64_t)p;
            je[i] = jl;
        }
        W5In col = {0};
        col.kind = W5I_DOCS; col.name = (const uint8_t *)"doc"; col.name_len = 3;
        col.rows = N; col.bytes = jb; col.ends = je; col.mode = 1;
        char path[512]; tpath(path, sizeof path, "tableref.vcol");
        W5Write w; w5_write_defaults(&w);
        CHECKF(w5_write(path, &col, 1, &w, e, sizeof e) == 0, "tableref write: %s", e);

        W5R *r = w5r_open(path, 0, 0, 2, e, sizeof e);
        CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "tableref verify: %s", e);
        W5Val v = {0};
        CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "tableref read: %s", e);
        for (int i = 0; i < N; i++) {
            uint64_t ea = i ? je[i - 1] : 0, el = je[i] - ea;
            uint64_t ga = i ? v.ends[i - 1] : 0, gl = v.ends[i] - ga;
            /* Compare parsed key fields by checking exact JSON text (numbers may format 1.5 vs 1.50) */
            CHECK(gl > 20 && memchr(v.bytes + ga, '{', gl) != NULL, "tableref json valid");
            char tag[32]; snprintf(tag, sizeof tag, "\"id\":%d,", i);
            CHECK(el > 0 && v9_memmem(v.bytes + ga, gl, tag, strlen(tag)) != NULL, "tableref id preserved");
            char sku[32]; snprintf(sku, sizeof sku, "\"sku\":\"SKU-%02d\"", i % 12);
            CHECK(v9_memmem(v.bytes + ga, gl, sku, strlen(sku)) != NULL, "tableref lifted sku preserved");
        }
        w5v_free(&v);

        /* Predicate pushdown on lifted array path orders[].sku == "SKU-00" */
        uint64_t *found = NULL, nf = 0;
        CHECKF(w5r_doc_find(r, 0, "orders[].sku", (const uint8_t *)"SKU-00", 6, (const uint8_t *)"SKU-00", 6, &found, &nf, e, sizeof e) == 0, "doc_find orders[].sku: %s", e);
        uint64_t exp = 0;
        for (int i = 0; i < N; i++) {
            for (int k = 0; k < 5; k++) if ((i + k) % 12 == 0) { exp++; break; }
        }
        CHECKF(nf == exp, "doc_find SKU-00 count %llu != %llu", (unsigned long long)nf, (unsigned long long)exp);
        free(found);
        w5r_close(r);

        /* Multi-segment w5set_doc_find after w5_append */
        uint64_t *je2 = (uint64_t *)malloc(M * 8);
        uint64_t base_off = je[N - 1];
        for (int i = 0; i < M; i++) je2[i] = je[N + i] - base_off;
        W5In more = col; more.rows = M; more.bytes = jb + base_off; more.ends = je2;
        uint64_t gen = 0;
        CHECKF(w5_append(path, &more, 1, &w, &gen, e, sizeof e) == 0, "tableref append: %s", e);
        W5Many *s = w5set_open(path, 2, e, sizeof e);
        CHECK(s != NULL && w5set_rows(s) == N + M, "tableref reopen");
        CHECKF(w5set_doc_find(s, 0, "env", (const uint8_t *)"prod", 4, (const uint8_t *)"prod", 4, &found, &nf, e, sizeof e) == 0, "w5set_doc_find env: %s", e);
        uint64_t exp_prod = 0;
        for (int i = 0; i < N + M; i++) if (i % 3 == 0) exp_prod++;
        CHECKF(nf == exp_prod, "w5set_doc_find prod %llu != %llu", (unsigned long long)nf, (unsigned long long)exp_prod);
        free(found);
        w5set_close(s);
        free(je2); free(jb); free(je);
    }

    /* 2. Subtree deduplication (DPL5 vcol.docpool) + dynamic-key churn guard */
    {
        enum { N = 100 };
        uint8_t *jb = NULL; uint64_t jl = 0;
        uint64_t *je = (uint64_t *)malloc(N * 8);
        const char *shared_policy = "{\"550e8400-e29b-41d4-a716-446655440000\":\"allow-read-write-delete-admin-scope\",\"policy_ver\":3}";
        for (int i = 0; i < N; i++) {
            char doc[512];
            int p = snprintf(doc, sizeof doc, "{\"req\":%d,\"env\":\"prod\",\"policy\":%s,\"dyn\":{\"550e8400-e29b-41d4-a716-%012d\":%d}}",
                             i, shared_policy, i, i * 7);
            jb = (uint8_t *)realloc(jb, jl + (size_t)p + 1);
            memcpy(jb + jl, doc, (size_t)p);
            jl += (uint64_t)p;
            je[i] = jl;
        }
        W5In col = {0};
        col.kind = W5I_DOCS; col.name = (const uint8_t *)"ev"; col.name_len = 2;
        col.rows = N; col.bytes = jb; col.ends = je; col.mode = 1;
        char path[512]; tpath(path, sizeof path, "docpool.vcol");
        W5Write w; w5_write_defaults(&w);
        w.max_shred_cols = 16;
        CHECKF(w5_write(path, &col, 1, &w, e, sizeof e) == 0, "docpool write: %s", e);

        W5R *r = w5r_open(path, 0, 0, 2, e, sizeof e);
        CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "docpool verify: %s", e);
        /* Verify vcol.docpool extension record exists */
        int has_dp = 0;
        for (uint32_t q = 0; q < w5r_next(r); q++) {
            const uint8_t *nm, *dt; uint32_t nl; int64_t c; int cr, fl; uint64_t dl;
            w5r_ext(r, q, &nm, &nl, &c, &cr, &fl, &dt, &dl);
            if (nl == 12 && !memcmp(nm, "vcol.docpool", 12)) has_dp = 1;
        }
        CHECK(has_dp, "expected vcol.docpool extension");
        /* Verify exact JSON round-trip */
        W5Val v = {0};
        CHECKF(w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0, "docpool read: %s", e);
        for (int i = 0; i < N; i++) {
            uint64_t ea = i ? je[i - 1] : 0, el = je[i] - ea;
            uint64_t ga = i ? v.ends[i - 1] : 0, gl = v.ends[i] - ga;
            CHECKF(gl == el && !memcmp(v.bytes + ga, jb + ea, el), "docpool row %d mismatch", i);
        }
        w5v_free(&v);
        w5r_close(r);
        free(jb); free(je);
    }

    /* 3. Lossless YAML sidecar (vcol.rawyaml / RYM5) */
    {
        static const char *const yamls[] = {
            "# prod service config\nservice: api\nreplicas: 4\n",
            "# staging config\nservice: worker\nreplicas: 2\n",
            "# prod web config\nservice: web\nreplicas: 6\n"
        };
        uint8_t *yb = NULL; uint64_t yl = 0;
        uint64_t ye[3];
        for (int i = 0; i < 3; i++) {
            size_t n = strlen(yamls[i]);
            yb = (uint8_t *)realloc(yb, yl + n + 1);
            memcpy(yb + yl, yamls[i], n);
            yl += n; ye[i] = yl;
        }
        W5In col = {0};
        col.kind = W5I_DOCS; col.name = (const uint8_t *)"cfg"; col.name_len = 3;
        col.rows = 3; col.bytes = yb; col.ends = ye; col.yaml = 1; col.mode = 1; col.lossless_yaml = 1;
        char path[512]; tpath(path, sizeof path, "rawyaml.vcol");
        W5Write w; w5_write_defaults(&w);
        CHECKF(w5_write(path, &col, 1, &w, e, sizeof e) == 0, "rawyaml write: %s", e);

        W5R *r = w5r_open(path, 0, 0, 2, e, sizeof e);
        CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "rawyaml verify: %s", e);
        for (int i = 0; i < 3; i++) {
            WJBuf raw = {0};
            CHECKF(w5r_raw_yaml(r, 0, (uint64_t)i, &raw, e, sizeof e) == 0, "raw_yaml row %d: %s", i, e);
            CHECK(raw.n == strlen(yamls[i]) && !memcmp(raw.p, yamls[i], raw.n), "raw_yaml exact comment match");
            free(raw.p);
        }
        uint64_t *found = NULL, nf = 0;
        CHECKF(w5r_doc_find(r, 0, "replicas", (const uint8_t *)"4", 1, (const uint8_t *)"6", 1, &found, &nf, e, sizeof e) == 0, "yaml doc_find: %s", e);
        CHECK(nf == 2 && found[0] == 0 && found[1] == 2, "yaml doc_find matches rows 0 and 2");
        free(found);
        w5r_close(r);
        free(yb);
    }
}

static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static void test_header_magic(void) {
    char e[512] = "";
    int64_t x[4] = {1, 2, 3, 4};
    W5In col = mk_num("x", 'i', 8, x, 4, NULL);
    char p[512]; tpath(p, sizeof p, "magic.vcol");
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "magic write: %s", e);

    uint8_t hdr[VCOL_HDR_PREFIX_LEN];
    FILE *fp = fopen(p, "rb");
    CHECK(fp && fread(hdr, 1, sizeof hdr, fp) == sizeof hdr, "read header prefix");
    if (fp) fclose(fp);

    static const uint8_t want[34] = {
        0x76, 0x6F, 0x6C, 0x75, 0x6D, 0x65, 0x74, 0x72, 0x69, 0x63, 0x20,
        0x63, 0x6F, 0x6C, 0x75, 0x6D, 0x6E, 0x61, 0x72, 0x20,
        0x73, 0x74, 0x6F, 0x72, 0x61, 0x67, 0x65, 0x20,
        0x66, 0x6F, 0x72, 0x6D, 0x61, 0x74
    };
    CHECK(!memcmp(hdr, want, 34), "magic bytecode matches");
    CHECK(!memcmp(hdr + 34, VCOL_HDR_VERSION, VCOL_HDR_VERSION_LEN), "version matches");
    CHECK(!hdr[VCOL_OFF_FLAGS] && hdr[VCOL_OFF_STATE] == (VCOL_S_NEW | VCOL_S_IDENT) && hdr[VCOL_OFF_MAY] == VCOL_MAY_ALL, "kind, state and permissions of a new file");
    for (int i = 53; i < 56; i++) CHECK(hdr[i] == 0, "prefix pad zero");
    CHECK(hdr[VCOL_OFF_TYPES] == 1 << VCOL_T_INT && !hdr[VCOL_OFF_TYPES + 1], "the one type that is in it");
    CHECK(rd64(hdr + VCOL_OFF_ROWS) == 4 && rd64(hdr + VCOL_OFF_COLS) == 1, "rows and columns");
    CHECK(vcol_hdr_magic_ok(hdr) && vcol_hdr_prefix_ok(hdr), "prefix helpers accept valid header");

    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "magic verify: %s", e);
    W5Integrity ig = {0};
    CHECK(w5r_integrity(r, &ig) == 0, "w5r_integrity");
    int nz_h = 0, nz_m = 0, nz_d = 0;
    for (int i = 0; i < 32; i++) { nz_h |= ig.hdr_sha256[i]; nz_m |= ig.meta_sha256[i]; nz_d |= ig.data_sha256[i]; }
    CHECK(nz_h && nz_m && nz_d, "three SHA-256 digests populated");
    CHECK(!ig.hdr_ecc_size && !ig.meta_ecc_size && !ig.data_ecc_size && !ig.hdr_ecc_start && !ig.meta_ecc_start, "no repair bytes");
    w5r_close(r);

    /* Leading footer at hlen must match trailing footer at total - 72 */
    V9Stat sb; v9_stat(p, &sb);
    CHECK(ig.data_ecc_start == (uint64_t)sb.st_size && rd64(hdr + VCOL_OFF_SIZE) == (uint64_t)sb.st_size, "start and size give the end of the file");
    uint64_t v_hlen = 0;
    fp = fopen(p, "rb");
    CHECK(fp && fseek(fp, VCOL_HDR_BLOCK + VCOL_B_HLEN, SEEK_SET) == 0 && fread(&v_hlen, 8, 1, fp) == 1, "read hlen");
    uint8_t lft[72] = {0}, tft[72] = {0};
    CHECK(fp && fseek(fp, (long)v_hlen, SEEK_SET) == 0 && fread(lft, 1, 72, fp) == 72, "read leading footer");
    CHECK(fp && fseek(fp, (long)(sb.st_size - 72), SEEK_SET) == 0 && fread(tft, 1, 72, fp) == 72, "read trailing footer");
    if (fp) fclose(fp);
    CHECK(!memcmp(lft, tft, 72) && !memcmp(lft, "VCLF", 4) && !memcmp(lft + 64, "FLCVFCLV", 8), "leading footer mirrors trailing footer");

    /* Adding FEC5: the three parts touch, and the last one ends with the file */
    CHECKF(w5_fec_add(p, 20, e, sizeof e) == 0, "magic fec_add: %s", e);
    r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "magic verify with fec: %s", e);
    CHECK(w5r_integrity(r, &ig) == 0, "w5r_integrity with fec");
    v9_stat(p, &sb);
    CHECK(ig.hdr_ecc_size && ig.data_ecc_size && ig.hdr_ecc_start + ig.hdr_ecc_size == ig.meta_ecc_start && ig.meta_ecc_start + ig.meta_ecc_size == ig.data_ecc_start, "the parts touch");
    CHECK(ig.data_ecc_start + ig.data_ecc_size == (uint64_t)sb.st_size, "the last one ends with the file");
    CHECK(ig.hdr_ecc_start % 8 == 0 && ig.meta_ecc_start % 8 == 0 && ig.data_ecc_start % 8 == 0, "they begin at multiples of 8");
    w5r_close(r);

    /* Corrupting any byte of the 34-byte magic must be rejected */
    int fd = v9_open(p, O_RDWR | O_BINARY);
    CHECK(fd >= 0, "open rw");
    uint8_t bad = 'X';
    CHECK(v9_pwrite(fd, &bad, 1, 0) == 1, "corrupt byte 0");
    v9_close_fd(fd);
    CHECK(w5r_open(p, 0, 0, 2, e, sizeof e) == NULL, "corrupted magic must be refused");

    /* Corrupting leading footer on a fresh file must be rejected */
    char p2[512]; tpath(p2, sizeof p2, "magic_lft.vcol");
    CHECKF(w5_write(p2, &col, 1, &w, e, sizeof e) == 0, "magic_lft write: %s", e);
    fd = v9_open(p2, O_RDWR | O_BINARY);
    CHECK(fd >= 0 && v9_pwrite(fd, &bad, 1, v_hlen) == 1, "corrupt leading footer");
    if (fd >= 0) v9_close_fd(fd);
    CHECK(w5r_open(p2, 0, 0, 2, e, sizeof e) == NULL, "corrupted leading footer must be refused");
}

static int poke(const char *p, uint64_t at, const void *b, size_t n) { int fd = v9_open(p, O_RDWR | O_BINARY); int ok = fd >= 0 && v9_pwrite(fd, b, n, at) == (int64_t)n; if (fd >= 0) v9_close_fd(fd); return ok; }
/* what no digest covers is checked by itself: version, pointers to the correction block. And files from others are verified before the first value */
static void test_untrusted(void) {
    char e[512] = "", p[512], q[512]; tpath(p, sizeof p, "unt.vcol"); tpath(q, sizeof q, "unt2.vcol");
    int64_t x[300]; for (int i = 0; i < 300; i++) x[i] = i * 1000003;
    W5In col = mk_num("x", 'i', 8, x, 300, NULL);
    W5Write w; w5_write_defaults(&w); w.level = -1;
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "%s", e);
    CHECK(poke(p, 48, "1", 1) && !w5r_open(p, 0, 0, 2, e, sizeof e), "another version is refused");
    CHECK(poke(p, 48, "0", 1) && !w5_fec_stale(p), "size and places of a new file are right");
    CHECKF(w5_fec_add(p, 20, e, sizeof e) == 0, "%s", e);
    for (int k = 0; k < 6; k++) {                                    /* start and size, three times */
        W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e); W5Integrity ig = {0};
        CHECKF(r && !w5r_integrity(r, &ig), "%s", e); w5r_close(r);
        const uint64_t all[6] = {ig.hdr_ecc_start, ig.hdr_ecc_size, ig.meta_ecc_start, ig.meta_ecc_size, ig.data_ecc_start, ig.data_ecc_size}, at = VCOL_OFF_HDR_ECC + 8 * (uint64_t)k;
        uint64_t v = all[k], no = v ? 0 : 8, off = v + 64;
        CHECK(poke(p, at, &off, 8) && !w5r_open(p, 0, 0, 2, e, sizeof e) && strstr(e, "repair bytes"), "a wrong place is refused");
        CHECK(poke(p, at, &no, 8) && !w5r_open(p, 0, 0, 2, e, sizeof e), "a missing place is refused");
        CHECK(poke(p, at, &v, 8), "put back");
    }
    CHECK(!w5_fec_stale(p), "the block is there");
    /* another size in the prefix than the file has: noticed before anything is read */
    CHECKF(w5_write(q, &col, 1, &w, e, sizeof e) == 0, "%s", e);
    V9Stat sq; v9_stat(q, &sq);
    uint64_t v = 4800, good = (uint64_t)sq.st_size; CHECK(poke(q, VCOL_OFF_SIZE, &v, 8) && w5_fec_stale(q) == 1 && !w5r_open(q, 0, 0, 2, e, sizeof e), "a wrong size is refused");
    CHECK(poke(q, VCOL_OFF_SIZE, &good, 8), "put back");
    W5R *r = w5r_open(q, 0, 0, 2, e, sizeof e); CHECKF(r && !w5r_verify(r, e, sizeof e), "%s", e); w5r_close(r);
    /* a changed value byte: a table opened as untrusted never gives one out */
    V9Stat sb; v9_stat(q, &sb);
    uint8_t *b = (uint8_t *)malloc((size_t)sb.st_size); FILE *fp = fopen(q, "rb"); CHECK(fp && fread(b, 1, (size_t)sb.st_size, fp) == (size_t)sb.st_size, "read"); if (fp) fclose(fp);
    uint64_t at; memcpy(&at, b + sb.st_size - 72 + 24, 8); uint8_t one = (uint8_t)(b[at + 90] ^ 1); free(b);
    CHECK(poke(q, at + 90, &one, 1), "a byte of the data");
    W5Many *s = w5set_open(q, 2, e, sizeof e); CHECKF(s != NULL, "opens as before: %s", e); w5set_close(s);
    uint64_t lim = v9_get_default_limit(); int nm = v9_get_no_mmap();
    v9_set_untrusted(1);
    CHECK(v9_get_untrusted() == 1 && v9_get_no_mmap() == 1 && v9_get_default_limit() == 256ull << 20, "settings");
    CHECK(!w5set_open(q, 2, e, sizeof e), "refused before a value is read");
    s = w5set_open(p, 2, e, sizeof e); CHECKF(s != NULL, "a good file opens: %s", e); w5set_close(s);
    v9_set_untrusted(0); v9_set_no_mmap(nm); v9_set_default_limit(lim);
    CHECK(!v9_get_untrusted(), "off again");
}

/* ---- Phase 1–5 Backend Extension Tests ---- */

static void test_stats_and_schema_diff(void) {
    CHECK(w5_version() && w5_version()[0] != 0, "version non-empty");
    uint64_t caps = w5_capabilities();
    CHECK((caps & W5_CAP_ZSTD) && (caps & W5_CAP_FEC5) && (caps & W5_CAP_ARROW_C) && (caps & W5_CAP_VIRTUAL_IO), "caps bits set");

    enum { N = 32 };
    int64_t id[N];
    double val[N];
    uint8_t valid[N];
    for (int i = 0; i < N; i++) { id[i] = i; val[i] = (double)i * 2.5; valid[i] = (i % 5 == 0) ? 0 : 1; }
    W5In cols_a[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",  .name_len = 2, .rows = N, .nk = 'i', .nw = 8, .values = id },
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"val", .name_len = 3, .rows = N, .nk = 'f', .nw = 8, .values = val, .valid = valid },
    };
    W5In cols_b[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",    .name_len = 2, .rows = N, .nk = 'i', .nw = 8, .values = id },
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"score", .name_len = 5, .rows = N, .nk = 'f', .nw = 8, .values = val },
    };
    W5Write w; w5_write_defaults(&w);
    char pa[512], pb[512], e[256] = "";
    tpath(pa, sizeof pa, "ext_a.vcol");
    tpath(pb, sizeof pb, "ext_b.vcol");
    CHECKF(w5_write(pa, cols_a, 2, &w, e, sizeof e) == 0, "write a: %s", e);
    CHECKF(w5_write(pb, cols_b, 2, &w, e, sizeof e) == 0, "write b: %s", e);

    W5Many *sa = w5set_open(pa, 2, e, sizeof e);
    W5Many *sb = w5set_open(pb, 2, e, sizeof e);
    CHECK(sa && sb, "open a and b");

    W5FileStats st;
    CHECK(w5set_stats(sa, &st, e, sizeof e) == 0, "w5set_stats");
    CHECK(st.rows == N && st.ncols == 2 && st.ngroups == 1 && st.nsegments == 1 && st.file_bytes > 0 && !st.has_fec, "stats fields");

    W5ColInfo ci;
    CHECK(w5set_col_info(sa, 1, &ci) == 0, "w5set_col_info");
    CHECK(ci.name_len == 3 && !memcmp(ci.name, "val", 3) && ci.nulls == 7, "col info nulls=7");

    WJBuf diff = {0};
    CHECK(w5_schema_diff(sa, sb, &diff) == 0 && diff.p != NULL, "w5_schema_diff");
    CHECK(v9_memmem(diff.p, diff.n, "\"score\"", 7) != NULL && v9_memmem(diff.p, diff.n, "\"val\"", 5) != NULL, "diff has added/removed");
    free(diff.p);

    CHECK(w5_schema_compatible(sa, cols_a, 2, e, sizeof e) == 0, "compat ok");
    CHECK(w5_schema_compatible(sa, cols_b, 2, e, sizeof e) != 0, "compat mismatch");

    w5set_close(sa);
    w5set_close(sb);
}

static void test_scan_and_stream_writer(void) {
    char p[512], e[256] = "";
    tpath(p, sizeof p, "ext_stream.vcol");
    W5Write w; w5_write_defaults(&w);
    W5StreamWriter *sw = w5sw_open(p, &w, e, sizeof e);
    CHECKF(sw != NULL, "w5sw_open: %s", e);
    for (int b = 0; b < 3; b++) {
        int64_t ids[10];
        for (int i = 0; i < 10; i++) ids[i] = (int64_t)(b * 10 + i);
        W5In col = { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id", .name_len = 2, .rows = 10, .nk = 'i', .nw = 8, .values = ids };
        CHECKF(w5sw_push(sw, &col, 1, e, sizeof e) == 0, "w5sw_push %d: %s", b, e);
    }
    uint64_t total = 0;
    CHECK(w5sw_finish(sw, &total, e, sizeof e) == 0 && total == 30, "w5sw_finish total=30");

    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s && w5set_rows(s) == 30, "open streamed file");
    W5Scan *sc = w5scan_open(s, NULL, 0, 12, 0, e, sizeof e);
    CHECK(sc != NULL, "w5scan_open");
    uint64_t seen = 0, got = 0;
    int batches = 0;
    W5Val val;
    while (1) {
        int rc = w5scan_next(sc, &val, &got, e, sizeof e);
        CHECK(rc >= 0, "w5scan_next ok");
        if (rc == 0) break;
        const int64_t *d = (const int64_t *)val.data;
        for (uint64_t i = 0; i < got; i++) CHECK(d[i] == (int64_t)(seen + i), "scan value match");
        seen += got;
        batches++;
        w5v_free(&val);
    }
    CHECK(seen == 30 && batches == 3, "scan read 30 rows in 3 batches");
    w5scan_close(sc);
    w5set_close(s);
}

static void test_take_and_filter(void) {
    enum { N = 40 };
    int64_t id[N];
    uint8_t bytes[N * 8];
    uint64_t ends[N];
    uint8_t valid[N];
    uint64_t cur = 0;
    for (int i = 0; i < N; i++) {
        id[i] = i;
        valid[i] = (i == 3) ? 0 : 1;
        char buf[16];
        int l = snprintf(buf, sizeof buf, "%s_%02d", (i % 2 == 0) ? "alpha" : "beta", i);
        memcpy(bytes + cur, buf, (size_t)l);
        cur += (uint64_t)l;
        ends[i] = cur;
    }
    W5In cols[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",  .name_len = 2, .rows = N, .nk = 'i', .nw = 8, .values = id, .valid = valid },
        { .kind = W5I_TEXT,    .name = (const uint8_t *)"tag", .name_len = 3, .rows = N, .bytes = bytes, .ends = ends },
    };
    W5Write w; w5_write_defaults(&w);
    char p[512], e[256] = "";
    tpath(p, sizeof p, "ext_filter.vcol");
    CHECKF(w5_write(p, cols, 2, &w, e, sizeof e) == 0, "write filter: %s", e);

    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL, "open filter");

    /* AND: id >= 10 AND tag PREFIX "alpha" -> even ids in [10..38] = 15 rows */
    W5Pred preds[2] = {
        { .col = 0, .op = W5_OP_GE, .val = (const uint8_t *)"10", .val_len = 2 },
        { .col = 1, .op = W5_OP_PREFIX, .val = (const uint8_t *)"alpha", .val_len = 5 },
    };
    uint64_t *rows = NULL, rn = 0;
    CHECK(w5set_filter(s, preds, 2, 1, &rows, &rn, e, sizeof e) == 0 && rn == 15, "filter AND count=15");
    free(rows);

    /* IS_NULL on id -> row 3 */
    W5Pred pnull = { .col = 0, .op = W5_OP_IS_NULL };
    CHECK(w5set_filter(s, &pnull, 1, 1, &rows, &rn, e, sizeof e) == 0 && rn == 1 && rows[0] == 3, "filter IS_NULL row=3");
    free(rows);

    /* Sparse gather in reverse/non-monotonic order */
    uint64_t want[3] = { 35, 2, 20 };
    uint32_t cidx[2] = { 0, 1 };
    W5Val outs[2];
    CHECK(w5set_take(s, cidx, 2, want, 3, outs, e, sizeof e) == 0, "w5set_take");
    const int64_t *got_id = (const int64_t *)outs[0].data;
    CHECK(got_id[0] == 35 && got_id[1] == 2 && got_id[2] == 20, "take id order preserved");
    uint64_t s1 = outs[1].ends[0], l1 = outs[1].ends[1] - s1;
    CHECK(l1 == 8 && !memcmp(outs[1].bytes + s1, "alpha_02", 8), "take text row 2");
    w5v_free(&outs[0]);
    w5v_free(&outs[1]);
    w5set_close(s);
}

static void test_delete_rows_and_upsert(void) {
    int64_t id[5] = { 1, 2, 3, 4, 5 };
    int64_t val[5] = { 10, 20, 30, 40, 50 };
    W5In cols[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",  .name_len = 2, .rows = 5, .nk = 'i', .nw = 8, .values = id },
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"val", .name_len = 3, .rows = 5, .nk = 'i', .nw = 8, .values = val },
    };
    W5Write w; w5_write_defaults(&w);
    char p[512], e[256] = "";
    tpath(p, sizeof p, "ext_upsert.vcol");
    CHECKF(w5_write(p, cols, 2, &w, e, sizeof e) == 0, "write upsert: %s", e);

    uint64_t del[2] = { 1, 3 }; /* drop rows with id=2,4 -> leaves 1,3,5 */
    CHECKF(w5_delete_rows(p, del, 2, &w, e, sizeof e) == 0, "w5_delete_rows: %s", e);
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s && w5set_rows(s) == 3, "after delete rows=3");
    w5set_close(s);

    /* Upsert: update id=3 -> 300, insert id=6 -> 600 */
    int64_t uid[2] = { 3, 6 };
    int64_t uval[2] = { 300, 600 };
    W5In ucols[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",  .name_len = 2, .rows = 2, .nk = 'i', .nw = 8, .values = uid },
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"val", .name_len = 3, .rows = 2, .nk = 'i', .nw = 8, .values = uval },
    };
    CHECKF(w5_upsert(p, "id", ucols, 2, &w, e, sizeof e) == 0, "w5_upsert: %s", e);
    s = w5set_open(p, 2, e, sizeof e);
    CHECK(s && w5set_rows(s) == 4, "after upsert rows=4");
    W5Val vi, vv;
    CHECK(w5set_values(s, 0, 0, 4, &vi, e, sizeof e) == 0 && w5set_values(s, 1, 0, 4, &vv, e, sizeof e) == 0, "read upserted");
    const int64_t *ri = (const int64_t *)vi.data, *rv = (const int64_t *)vv.data;
    int found3 = 0, found6 = 0;
    for (int i = 0; i < 4; i++) {
        if (ri[i] == 3) { CHECK(rv[i] == 300, "id=3 updated to 300"); found3 = 1; }
        if (ri[i] == 6) { CHECK(rv[i] == 600, "id=6 inserted as 600"); found6 = 1; }
    }
    CHECK(found3 && found6, "both upserted keys present");
    w5v_free(&vi); w5v_free(&vv);
    w5set_close(s);
}

static void test_arrow_c_data(void) {
    enum { N = 16 };
    int64_t id[N];
    uint8_t txt[N * 8];
    uint64_t ends[N];
    uint64_t cur = 0;
    for (int i = 0; i < N; i++) {
        id[i] = i * 3;
        char b[16];
        int l = snprintf(b, sizeof b, "row%d", i);
        memcpy(txt + cur, b, (size_t)l);
        cur += (uint64_t)l;
        ends[i] = cur;
    }
    W5In cols[2] = {
        { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id",  .name_len = 2, .rows = N, .nk = 'i', .nw = 8, .values = id },
        { .kind = W5I_TEXT,    .name = (const uint8_t *)"txt", .name_len = 3, .rows = N, .bytes = txt, .ends = ends },
    };
    W5Write w; w5_write_defaults(&w);
    char p1[512], p2[512], e[256] = "";
    tpath(p1, sizeof p1, "ext_arrow1.vcol");
    tpath(p2, sizeof p2, "ext_arrow2.vcol");
    CHECKF(w5_write(p1, cols, 2, &w, e, sizeof e) == 0, "write arrow1: %s", e);

    W5Many *s = w5set_open(p1, 2, e, sizeof e);
    CHECK(s != NULL, "open arrow1");
    struct ArrowSchema sc;
    struct ArrowArray ar;
    CHECKF(w5set_export_arrow(s, NULL, 0, 0, N, &sc, &ar, e, sizeof e) == 0, "export arrow: %s", e);
    CHECK(!strcmp(sc.format, "+s") && sc.n_children == 2 && ar.length == N, "arrow struct ok");
    CHECK(!strcmp(sc.children[0]->format, "l") && !strcmp(sc.children[1]->format, "U"), "arrow child formats");

    CHECKF(w5_write_arrow(p2, &sc, &ar, &w, e, sizeof e) == 0, "write arrow2: %s", e);
    sc.release(&sc);
    ar.release(&ar);
    w5set_close(s);

    W5Many *s2 = w5set_open(p2, 2, e, sizeof e);
    CHECK(s2 && w5set_rows(s2) == N && w5set_ncols(s2) == 2, "reopen arrow2");
    W5Val v;
    CHECK(w5set_values(s2, 0, 0, N, &v, e, sizeof e) == 0, "read arrow2 id");
    const int64_t *d = (const int64_t *)v.data;
    for (int i = 0; i < N; i++) CHECK(d[i] == (int64_t)(i * 3), "arrow2 id match");
    w5v_free(&v);
    w5set_close(s2);
}

typedef struct { const uint8_t *buf; uint64_t len; uint64_t calls; int closed; } MemIO;
static int64_t mem_io_pread(void *ctx, void *out, size_t n, uint64_t off) {
    MemIO *m = (MemIO *)ctx;
    m->calls++;
    if (off >= m->len) return 0;
    size_t avail = (size_t)(m->len - off);
    if (n > avail) n = avail;
    memcpy(out, m->buf + off, n);
    return (int64_t)n;
}
static uint64_t mem_io_size(void *ctx) { return ((MemIO *)ctx)->len; }
static void mem_io_close(void *ctx) { ((MemIO *)ctx)->closed = 1; }

static void test_virtual_io(void) {
    int64_t id[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    W5In col = { .kind = W5I_NUMBERS, .name = (const uint8_t *)"id", .name_len = 2, .rows = 8, .nk = 'i', .nw = 8, .values = id };
    W5Write w; w5_write_defaults(&w);
    char p[512], e[256] = "";
    tpath(p, sizeof p, "ext_vio.vcol");
    CHECKF(w5_write(p, &col, 1, &w, e, sizeof e) == 0, "write vio: %s", e);

    FILE *fp = fopen(p, "rb");
    CHECK(fp != NULL, "fopen vio");
    fseek(fp, 0, SEEK_END);
    uint64_t flen = (uint64_t)ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)flen);
    CHECK(fread(buf, 1, (size_t)flen, fp) == (size_t)flen, "read vio bytes");
    fclose(fp);

    MemIO m = { buf, flen, 0, 0 };
    W5IO io = { .pread = mem_io_pread, .pwrite = NULL, .size = mem_io_size, .close = mem_io_close, .ctx = &m };
    W5R *r = w5r_open_io(&io, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL, "w5r_open_io: %s", e);
    CHECK(w5r_rows(r) == 8 && m.calls > 0, "vio rows & pread called");
    W5Val v;
    CHECK(w5r_values(r, 0, 0, 8, &v, e, sizeof e) == 0, "vio read values");
    const int64_t *d = (const int64_t *)v.data;
    for (int i = 0; i < 8; i++) CHECK(d[i] == id[i], "vio value match");
    w5v_free(&v);
    w5r_close(r);
    CHECK(m.closed == 1, "vio close callback invoked");
    free(buf);
}

/* upsert by a key: every old row whose key is in the input goes and null keys match nothing, for whole-number,
   decimal and datetime keys; an input whose type, decimal scale or datetime unit differs from the file's is refused and changes nothing */
static void upsert_rows(const char *p, const char *key, const W5In *in, uint32_t n, uint64_t want, const char *what) {
    W5Write w; w5_write_defaults(&w); char e[256] = "";
    CHECKF(w5_upsert(p, key, in, n, &w, e, sizeof e) == 0, "%s: %s", what, e);
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECKF(s && w5set_rows(s) == want, "%s: %llu rows, want %llu", what, s ? (unsigned long long)w5set_rows(s) : 0ull, (unsigned long long)want);
    w5set_close(s);
}
static void test_upsert_keys(void) {
    enum { N = 3000, M = 500 };
    static int64_t id[N], dec[N], ts[N], v[N];
    static uint8_t ok[N];
    for (int i = 0; i < N; i++) { id[i] = i; dec[i] = i * 100; ts[i] = 1600000000LL + i; v[i] = -i; ok[i] = 1; }
    W5In c[4] = {mk_num("id", 'i', 8, id, N, ok), mk_num("v", 'i', 8, v, N, NULL), {0}, {0}};
    c[2].kind = W5I_DECIMAL; c[2].name = (const uint8_t *)"dec"; c[2].name_len = 3; c[2].rows = N; c[2].places = 2; c[2].values = dec;
    c[3].kind = W5I_DATETIME; c[3].name = (const uint8_t *)"ts"; c[3].name_len = 2; c[3].rows = N; c[3].unit = 6; c[3].values = ts;
    W5Write w; w5_write_defaults(&w); char p[512], e[256] = "";
    tpath(p, sizeof p, "upsert_keys.vcol");
    CHECKF(w5_write(p, c, 4, &w, e, sizeof e) == 0, "write: %s", e);
    /* 500 new rows, keys 2750..3249, with a null key in place of 2753 */
    static int64_t nid[M], ndec[M], nts[M], nv[M];
    static uint8_t nok[M];
    for (int i = 0; i < M; i++) { nid[i] = 2750 + i; ndec[i] = (2750 + i) * 100; nts[i] = 1600000000LL + 2750 + i; nv[i] = 1; nok[i] = i != 3; }
    W5In u[4] = {mk_num("id", 'i', 8, nid, M, nok), mk_num("v", 'i', 8, nv, M, NULL), c[2], c[3]};
    u[2].rows = u[3].rows = M; u[2].values = ndec; u[3].values = nts;
    upsert_rows(p, "id", u, 4, N - 249 + M, "int key");                /* 249 old rows go (2753 stays: null matches nothing), 500 come */
    if (g_fail) return;
    upsert_rows(p, "dec", u, 4, N - 249 + M - 1, "decimal key");      /* the 500 rows of the last input and old row 2753 go, 500 come */
    if (g_fail) return;
    upsert_rows(p, "ts", u, 4, N - 249 + M - 1, "datetime key");      /* 500 go, 500 come */
    if (g_fail) return;
    static uint64_t uid[M];
    for (int i = 0; i < M; i++) uid[i] = (uint64_t)nid[i];
    W5In un[4] = {u[0], u[1], u[2], u[3]}, ms[4] = {u[0], u[1], u[2], u[3]}, sc[4] = {u[0], u[1], u[2], u[3]};
    un[0].nk = 'u'; un[0].values = uid;
    CHECK(w5_upsert(p, "id", un, 4, &w, e, sizeof e) != 0, "an unsigned column for a signed one is refused");
    static int64_t tms[M];
    for (int i = 0; i < M; i++) tms[i] = nts[i] * 1000;
    ms[3].unit = 7; ms[3].values = tms; sc[2].places = 3;
    CHECK(w5_upsert(p, "id", ms, 4, &w, e, sizeof e) != 0, "a datetime in another unit is refused");
    CHECK(w5_upsert(p, "id", sc, 4, &w, e, sizeof e) != 0, "a decimal at another scale is refused");
    uint64_t gen;
    CHECK(w5_append(p, ms, 4, &w, &gen, e, sizeof e) != 0, "append refuses another unit too");
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECKF(s && w5set_rows(s) == N - 249 + M - 1, "refused upserts changed the rows: %llu", s ? (unsigned long long)w5set_rows(s) : 0ull);
    w5set_close(s);
}

/* labels over many segments, each with names of its own: one table of names, and take, filter and find_name agree with it */
static void test_labels_over_segments(void) {
    enum { SEG = 40, R = 60 };
    char p[512], e[256] = "";
    tpath(p, sizeof p, "labels_segments.vcol");
    static uint8_t lb[R * 8]; static uint64_t le[R]; static uint32_t codes[R]; static int64_t at[R];
    for (int g = 0; g < SEG; g++) {
        uint64_t n = 0;
        for (int k = 0; k < R; k++) { n += (uint64_t)sprintf((char *)lb + n, "n%04d", g * 53 + k); le[k] = n; codes[k] = (uint32_t)((k * 7 + g) % R); at[k] = g * R + k; }
        W5In c[2] = {{0}, mk_num("at", 'i', 8, at, R, NULL)};
        c[0].kind = W5I_LABELS; c[0].name = (const uint8_t *)"lab"; c[0].name_len = 3; c[0].rows = R; c[0].codes = codes; c[0].lbytes = lb; c[0].lends = le; c[0].nlevels = R;
        W5Write w; w5_write_defaults(&w); uint64_t gen;
        CHECKF((g ? w5_append(p, c, 2, &w, &gen, e, sizeof e) : w5_write(p, c, 2, &w, e, sizeof e)) == 0, "segment %d: %s", g, e);
    }
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s && w5set_rows(s) == SEG * R, "rows");
    CHECK(w5set_find_name(s, (const uint8_t *)"lab", 3) == 0 && w5set_find_name(s, (const uint8_t *)"at", 2) == 1 && w5set_find_name(s, (const uint8_t *)"x", 1) == -1, "find_name");
    W5Val v;
    CHECKF(w5set_values(s, 0, 0, SEG * R, &v, e, sizeof e) == 0, "values: %s", e);
    CHECKF(v.nlevels == 39 * 53 + R, "%u names", v.nlevels);   /* segments overlap by 7 names */
    int good = 1;
    for (int r = 0; r < SEG * R && good; r++) {
        int g = r / R, k = r % R; uint32_t c; memcpy(&c, v.data + 4 * r, 4);
        char want[16]; snprintf(want, sizeof want, "n%04d", g * 53 + (k * 7 + g) % R);
        uint64_t a = c ? v.lends[c - 1] : 0;
        good = v.lends[c] - a == strlen(want) && !memcmp(v.lbytes + a, want, strlen(want));
    }
    CHECK(good, "label names over segments");
    uint64_t ids[5] = {2399, 0, 1234, 61, 1234};
    uint32_t col = 0;
    W5Val t;
    CHECKF(w5set_take(s, &col, 1, ids, 5, &t, e, sizeof e) == 0, "take: %s", e);
    for (int i = 0; i < 5 && good; i++) {
        uint32_t a, b; memcpy(&a, t.data + 4 * i, 4); memcpy(&b, v.data + 4 * ids[i], 4);
        uint64_t sa = a ? t.lends[a - 1] : 0, sb = b ? v.lends[b - 1] : 0;
        good = t.lends[a] - sa == v.lends[b] - sb && !memcmp(t.lbytes + sa, v.lbytes + sb, (size_t)(t.lends[a] - sa));
    }
    w5v_free(&t);
    CHECK(good, "take of labels over segments");
    W5Pred pr = {0, W5_OP_EQ, (const uint8_t *)"n0055", 5, NULL, 0};   /* in segments 0 and 1 */
    uint64_t *rows = NULL, n = 0;
    CHECKF(w5set_filter(s, &pr, 1, 1, &rows, &n, e, sizeof e) == 0, "filter: %s", e);
    CHECKF(n == 2 && rows[0] < R && rows[1] >= R && rows[1] < 2 * R, "filter found %llu", (unsigned long long)n);
    free(rows);
    w5v_free(&v);
    w5set_close(s);
}

/* filter: each operator against a count by hand, with nulls, NaN, a datetime time tree, decimals and text prefixes */
static void test_filter_operators(void) {
    enum { N = 1200 };
    static int32_t a[N]; static double f[N]; static int64_t dec[N], ts[N]; static uint8_t ok[N]; static uint8_t tb[N * 4]; static uint64_t te[N];
    uint64_t at = 0;
    for (int i = 0; i < N; i++) {
        a[i] = i % 100 - 50; f[i] = i % 37 == 0 ? NAN : i * 0.5; dec[i] = i; ts[i] = i % 97 == 0 ? INT64_MIN : 1700000000000LL + (i % 200) * 1000;
        ok[i] = i % 10 != 0;
        at += (uint64_t)sprintf((char *)tb + at, "%c%c", 'a' + i % 3, 'a' + i % 5); te[i] = at;
    }
    W5In c[5] = {mk_num("a", 'i', 4, a, N, ok), mk_num("f", 'f', 8, f, N, NULL), mk_text("t", tb, te, N, NULL), {0}, {0}};
    c[3].kind = W5I_DECIMAL; c[3].name = (const uint8_t *)"d"; c[3].name_len = 1; c[3].rows = N; c[3].places = 2; c[3].values = dec;
    c[4].kind = W5I_DATETIME; c[4].name = (const uint8_t *)"ts"; c[4].name_len = 2; c[4].rows = N; c[4].unit = 7; c[4].values = ts;
    char p[512], e[256] = "";
    tpath(p, sizeof p, "filter_ops.vcol");
    W5Write w; w5_write_defaults(&w); uint64_t gen;
    CHECKF(w5_write(p, c, 5, &w, e, sizeof e) == 0, "write: %s", e);
    CHECKF(w5_append(p, c, 5, &w, &gen, e, sizeof e) == 0, "append: %s", e);   /* two segments of the same rows */
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECK(s != NULL, "open");
    struct { uint32_t col; uint8_t op; const char *v; uint64_t want; } q[] = {
        {0, W5_OP_EQ, "0", 0}, {0, W5_OP_NE, "0", 0}, {0, W5_OP_LT, "0", 0}, {0, W5_OP_LE, "0.5", 0}, {0, W5_OP_GT, "-0.5", 0}, {0, W5_OP_GE, "49", 0},
        {0, W5_OP_IS_NULL, "", 0}, {0, W5_OP_IS_NOT_NULL, "", 0},
        {1, W5_OP_GE, "0", 0}, {1, W5_OP_NE, "1", 0}, {3, W5_OP_LT, "1.005", 0}, {3, W5_OP_GE, "11.5", 0},
        {4, W5_OP_LT, "1700000005000", 0}, {4, W5_OP_GE, "1700000195000", 0}, {4, W5_OP_IS_NULL, "", 0}, {2, W5_OP_PREFIX, "b", 0}, {2, W5_OP_LT, "b", 0},
    };
    uint32_t nq = sizeof q / sizeof q[0];
    for (uint32_t k = 0; k < nq; k++) {               /* by hand, over one copy of the rows */
        uint64_t m = 0;
        for (int i = 0; i < N; i++) {
            int hit = 0, isnull = q[k].col == 0 ? !ok[i] : q[k].col == 4 ? ts[i] == INT64_MIN : 0;
            double x = q[k].col == 0 ? a[i] : q[k].col == 1 ? f[i] : q[k].col == 3 ? dec[i] / 100.0 : (double)ts[i], y = atof(q[k].v);
            const char *tx = (const char *)tb + (i ? te[i - 1] : 0);
            if (q[k].op == W5_OP_IS_NULL) hit = isnull;
            else if (q[k].op == W5_OP_IS_NOT_NULL) hit = !isnull;
            else if (isnull) hit = 0;
            else if (x != x) hit = q[k].op == W5_OP_NE;   /* NaN: unequal to every number, and in no order */
            else if (q[k].col == 2) hit = q[k].op == W5_OP_PREFIX ? tx[0] == q[k].v[0] : memcmp(tx, q[k].v, 1) < 0;
            else if (q[k].col == 3) hit = q[k].op == W5_OP_LT ? dec[i] <= 100 : dec[i] >= 1150;   /* below 1.005: up to 1.00; from 11.5: 11.50 on */
            else switch (q[k].op) {
                case W5_OP_EQ: hit = x == y; break; case W5_OP_NE: hit = x != y; break; case W5_OP_LT: hit = x < y; break;
                case W5_OP_LE: hit = x <= y; break; case W5_OP_GT: hit = x > y; break; default: hit = x >= y;
            }
            m += hit;
        }
        q[k].want = 2 * m;
        W5Pred pr = {q[k].col, q[k].op, (const uint8_t *)q[k].v, strlen(q[k].v), NULL, 0};
        uint64_t *rows = NULL, n = 0;
        CHECKF(w5set_filter(s, &pr, 1, 1, &rows, &n, e, sizeof e) == 0, "predicate %u: %s", k, e);
        int sorted = 1;
        for (uint64_t i = 1; i < n; i++) sorted &= rows[i - 1] < rows[i];
        free(rows);
        CHECKF(n == q[k].want && sorted, "predicate %u (col %u op %u '%s'): %llu rows, want %llu", k, q[k].col, q[k].op, q[k].v, (unsigned long long)n, (unsigned long long)q[k].want);
    }
    W5Pred two[2] = {{0, W5_OP_GE, (const uint8_t *)"0", 1, NULL, 0}, {4, W5_OP_IS_NULL, (const uint8_t *)"", 0, NULL, 0}};
    uint64_t *rows = NULL, n = 0;
    CHECKF(w5set_filter(s, two, 2, 1, &rows, &n, e, sizeof e) == 0, "and: %s", e);
    uint64_t m = 0;
    for (int i = 0; i < N; i++) m += ok[i] && a[i] >= 0 && ts[i] == INT64_MIN;
    free(rows);
    CHECKF(n == 2 * m, "and: %llu rows, want %llu", (unsigned long long)n, (unsigned long long)(2 * m));
    W5Pred bad = {0, W5_OP_LT, (const uint8_t *)"x", 1, NULL, 0};
    CHECK(w5set_filter(s, &bad, 1, 1, &rows, &n, e, sizeof e) != 0, "a word is not a number");
    w5set_close(s);
}

/* JSON lines with many keys: one column per key, in order of first appearance */
static void test_jsonl_wide(void) {
    char p[512], e[256] = "";
    tpath(p, sizeof p, "wide.jsonl");
    FILE *fp = fopen(p, "w");
    CHECK(fp != NULL, "create");
    for (int r = 0; r < 300; r++) {
        fputc('{', fp);
        for (int k = 0; k < 20; k++) fprintf(fp, "%s\"k%d\": %d", k ? ", " : "", (r * 20 + k) % 2500, r);
        fputs("}\n", fp);
    }
    fclose(fp);
    W5In *cols = NULL; uint32_t nc = 0; W5Keep keep = {0};
    CHECKF(w5_read_jsonl(p, &cols, &nc, &keep, e, sizeof e) >= 0, "read: %s", e);
    int good = nc == 2500;
    for (uint32_t k = 0; k < nc && good; k++) {
        char want[16]; snprintf(want, sizeof want, "k%u", k);
        good = cols[k].rows == 300 && cols[k].name_len == strlen(want) && !memcmp(cols[k].name, want, strlen(want));
    }
    w5b_keep_free(&keep);
    CHECKF(good, "%u columns, in order of first appearance", nc);
}

static void rm_rf_dir(const char *d) {
    char cmd[512];
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "rd /s /q \"%s\"", d);
#else
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", d);
#endif
    int rc = system(cmd);
    (void)rc;
}

/* ---- changes and versions against a brute-force model: a cell is a number from which its value is made; the model keeps the numbers */
enum { MK_INT, MK_FLOAT, MK_TEXT, MK_LABEL, MK_BOOL, MK_DATE, MK_DEC, MK_VEC, MK_VARR, MK_DOC, MK_FILE, MK_KINDS };
typedef struct { char name[16]; int kind; int life; } MCol;          /* life: a column that comes back under its old name is another one */
typedef struct { uint64_t id; int v[24]; uint8_t st[24]; } MRow;          /* v < 0: null; st (versions): 0 never touched since, 1 kept, 2 lost */
typedef struct { MCol col[24]; int nc; MRow *r; int n; uint64_t ver; } MTab;
static MTab mt_copy(const MTab *t) { MTab c = *t; c.r = (MRow *)malloc((size_t)(t->n + 1) * sizeof *c.r); memcpy(c.r, t->r, (size_t)t->n * sizeof *c.r); return c; }
typedef struct { W5In in[24]; int n; void *mem[400]; int nm; } MIn;
static void *mi_mem(MIn *m, size_t n) { void *p = calloc(1, n + 1); if (m->nm == 400) abort(); m->mem[m->nm++] = p; return p; }
static void mi_free(MIn *m) { for (int k = 0; k < m->nm; k++) free(m->mem[k]); memset(m, 0, sizeof *m); }
/* column c of the model for rows with these numbers */
static void mi_col(MIn *m, const MCol *c, const int *v, int n) {
    W5In *o = &m->in[m->n++];
    memset(o, 0, sizeof *o);
    char *nm = (char *)mi_mem(m, 16); strcpy(nm, c->name);
    o->name = (uint8_t *)nm; o->name_len = (uint32_t)strlen(nm); o->rows = (uint64_t)n;
    uint8_t *valid = (uint8_t *)mi_mem(m, (size_t)n); int nulls = 0;
    for (int i = 0; i < n; i++) { valid[i] = v[i] >= 0; nulls |= v[i] < 0; }
    o->valid = nulls ? valid : NULL;
    switch (c->kind) {
    case MK_INT: case MK_DATE: case MK_DEC: {
        int64_t *x = (int64_t *)mi_mem(m, (size_t)n * 8); for (int i = 0; i < n; i++) x[i] = v[i] < 0 ? (c->kind == MK_DATE ? INT64_MIN : 0) : (int64_t)v[i] * 37 - 1000;
        o->kind = c->kind == MK_INT ? W5I_NUMBERS : c->kind == MK_DATE ? W5I_DATETIME : W5I_DECIMAL; o->nk = 'i'; o->nw = 8; o->values = x; o->unit = 7; o->places = 2; if (c->kind == MK_DATE) o->valid = NULL; break; }
    case MK_FLOAT: { double *x = (double *)mi_mem(m, (size_t)n * 8); for (int i = 0; i < n; i++) x[i] = v[i] < 0 ? 0 : v[i] / 7.0; o->kind = W5I_NUMBERS; o->nk = 'f'; o->nw = 8; o->values = x; break; }
    case MK_BOOL: { uint8_t *x = (uint8_t *)mi_mem(m, (size_t)n); for (int i = 0; i < n; i++) x[i] = v[i] > 0 && v[i] % 2; o->kind = W5I_NUMBERS; o->nk = 'b'; o->nw = 1; o->values = x; break; }
    case MK_LABEL: {
        uint32_t *x = (uint32_t *)mi_mem(m, (size_t)n * 4); uint8_t *lb = (uint8_t *)mi_mem(m, 40); uint64_t *le = (uint64_t *)mi_mem(m, 40);
        int rot = n % 5;                                                  /* another order of names in every segment */
        for (int k = 0; k < 5; k++) { lb[2 * k] = 'L'; lb[2 * k + 1] = (uint8_t)('a' + (k + rot) % 5); le[k] = 2u * (unsigned)(k + 1); }
        for (int i = 0; i < n; i++) x[i] = v[i] < 0 ? 0 : (uint32_t)((v[i] % 5 + 5 - rot) % 5);
        o->kind = W5I_LABELS; o->codes = x; o->lbytes = lb; o->lends = le; o->nlevels = 5; break; }
    case MK_VEC: {
        float *x = (float *)mi_mem(m, (size_t)n * 12); uint32_t *s = (uint32_t *)mi_mem(m, 8); s[0] = 3;
        for (int i = 0; i < n; i++) for (int j = 0; j < 3; j++) x[3 * i + j] = v[i] < 0 ? 0 : (float)(v[i] + j) * .25f;
        o->kind = W5I_ARRAY; o->arr.code = 0xE4; o->arr.ek = 'f'; o->arr.ew = 4; o->arr.data = x; o->arr.ndim = 1; o->arr.shape = s; break; }
    case MK_VARR: {
        int32_t *x = (int32_t *)mi_mem(m, (size_t)n * 4 * 5); uint32_t *s = (uint32_t *)mi_mem(m, (size_t)n * 4); size_t at = 0;
        for (int i = 0; i < n; i++) if (v[i] >= 0) { s[i] = 1 + (uint32_t)v[i] % 4; for (uint32_t j = 0; j < s[i]; j++) x[at++] = v[i] + (int)j; }
        o->kind = W5I_ARRAY; o->arr.code = 0xE4; o->arr.ek = 'i'; o->arr.ew = 4; o->arr.data = x; o->arr.ndim = 1; o->arr.shapes = s; break; }
    default: {                                                            /* texts */
        uint8_t *b = (uint8_t *)mi_mem(m, (size_t)n * 64); uint64_t *e = (uint64_t *)mi_mem(m, (size_t)n * 8), at = 0;
        for (int i = 0; i < n; i++) {
            if (v[i] >= 0) at += (uint64_t)sprintf((char *)b + at, c->kind == MK_DOC ? "{\"a\":%d,\"b\":{\"c\":\"x%d\"}}" : c->kind == MK_FILE ? "\x89PNG\r\n\x1a\n%d raw bytes" : "text %d of the row", v[i], v[i] % 9);
            e[i] = at;
        }
        o->kind = c->kind == MK_DOC ? W5I_DOCS : c->kind == MK_FILE ? W5I_FILES : W5I_TEXT; o->bytes = b; o->ends = e; o->mode = c->kind == MK_DOC; o->arr.code = 0xE1; break; }
    }
}
static int mc_new(int kind) { return rng() % 11 == 0 && kind != MK_BOOL ? -1 : (int)(rng() % (kind == MK_BOOL ? 2 : kind == MK_LABEL ? 5 : 1000)); }      /* two numbers are never one stored value */
static void mi_rows(MIn *m, const MTab *t, int from, int n) {
    int *v = (int *)malloc((size_t)(n + 1) * sizeof *v);
    for (int c = 0; c < t->nc; c++) { for (int i = 0; i < n; i++) v[i] = t->r[from + i].v[c]; mi_col(m, &t->col[c], v, n); }
    free(v);
}
/* one cell as text, from the values of a reader */
static void cell_text(const W5Val *v, uint64_t r, WJBuf *o) {
    o->n = 0;
    if (v->valid && !v->valid[r]) { wjb_put(o, "null", 4); return; }
    if (v->kind == W5V_BYTES && !v->json) { uint64_t a = r ? v->ends[r - 1] : 0; wjb_put(o, v->bytes + a, v->ends[r] - a); return; }
    if (v->kind == W5V_ARRAY) {
        uint64_t at = 0, n = 1;
        for (uint64_t q = 0; q <= r; q++) { uint64_t m = 1; if (!v->fixed && v->valid && !v->valid[q]) m = 0; else for (uint32_t j = 0; j < v->ndim; j++) m *= v->fixed ? v->shape[j] : v->shapes[q * v->ndim + j]; if (q == r) n = m; else at += m; }
        wjb_put(o, v->data + at * (uint64_t)v->w, n * (uint64_t)v->w); return;
    }
    w5v_json(v, r, 0, o);
}
static int g_step; static unsigned long long g_seed;
#define MFAIL(...) do { fprintf(stderr, "seed %llu step %d: ", g_seed, g_step); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); return -1; } while (0)
/* what a handle shows is what the model says */
static int mt_check(W5Many *s, const MTab *t, const char *ref) {
    char e[512] = "";
    if (w5set_rows(s) != (uint64_t)t->n) MFAIL("version %llu: %llu rows, expected %d", (unsigned long long)t->ver, (unsigned long long)w5set_rows(s), t->n);
    MIn m = {0}; W5Write w; w5_write_defaults(&w); w.level = 1;
    MTab u = *t; mi_rows(&m, &u, 0, t->n);
    if (w5_write(ref, m.in, (uint32_t)m.n, &w, e, sizeof e)) MFAIL("reference: %s", e);
    mi_free(&m);
    W5Many *r = w5set_open(ref, 2, e, sizeof e);
    if (!r) MFAIL("reference: %s", e);
    WJBuf a = {0}, b = {0};
    uint8_t *kept = (uint8_t *)malloc((size_t)t->n + 1);
    uint64_t *rows = (uint64_t *)malloc((size_t)t->n * 8 + 8), *ids = (uint64_t *)malloc((size_t)t->n * 8 + 8);
    if (w5set_row_ids(s, 0, (uint64_t)t->n, ids, e, sizeof e)) MFAIL("ids: %s", e);
    for (int i = 0; i < t->n; i++) if (ids[i] != t->r[i].id) MFAIL("version %llu row %d has id %llu, expected %llu", (unsigned long long)t->ver, i, (unsigned long long)ids[i], (unsigned long long)t->r[i].id);
    uint32_t shown = 0;
    for (int c = 0; c < t->nc; c++) {
        int64_t k = w5set_find_name(s, (const uint8_t *)t->col[c].name, (uint32_t)strlen(t->col[c].name));
        int all_lost = 1; uint64_t nk = 0;
        for (int i = 0; i < t->n; i++) if (t->r[i].st[c] != 2) { all_lost = 0; rows[nk++] = (uint64_t)i; }
        if (k < 0) { if (t->ver && all_lost) continue; MFAIL("version %llu: no column %s", (unsigned long long)t->ver, t->col[c].name); }
        shown++;
        if (w5set_kept(s, (uint32_t)k, 0, (uint64_t)t->n, kept, e, sizeof e)) MFAIL("kept: %s", e);
        for (int i = 0; i < t->n; i++) if (kept[i] != (t->r[i].st[c] != 2)) MFAIL("version %llu %s row %d: kept %d, expected %d", (unsigned long long)t->ver, t->col[c].name, i, kept[i], t->r[i].st[c] != 2);
        uint32_t kc = (uint32_t)k, rc = (uint32_t)c;
        W5Val x = {0}, y = {0};
        int whole = nk == (uint64_t)t->n, got = w5set_values(s, kc, 0, (uint64_t)t->n, &x, e, sizeof e);
        if (whole != !got) MFAIL("version %llu %s: whole read %s (%s)", (unsigned long long)t->ver, t->col[c].name, got ? "refused" : "given", e);
        if (!nk) continue;
        if (w5set_take(r, &rc, 1, rows, nk, &y, e, sizeof e)) MFAIL("take reference: %s", e);
        for (int pass = whole ? 0 : 1; pass < 2; pass++) {
            if (pass) { w5v_free(&x); if (w5set_take(s, &kc, 1, rows, nk, &x, e, sizeof e)) MFAIL("take: %s", e); }
            for (uint64_t q = 0; q < nk; q++) {
                cell_text(&x, q, &a); cell_text(&y, q, &b);
                if (a.n != b.n || (a.n && memcmp(a.p, b.p, a.n))) MFAIL("version %llu %s row %llu pass %d: '%.*s', expected '%.*s'", (unsigned long long)t->ver, t->col[c].name, (unsigned long long)rows[q], pass, (int)a.n, a.p, (int)b.n, b.p);
            }
        }
        if (whole && (t->col[c].kind == MK_INT || t->col[c].kind == MK_TEXT || t->col[c].kind == MK_DEC)) {   /* searches agree with the reference */
            char lo[64], hi[64]; int v = (int)(rng() % 1000);
            if (t->col[c].kind == MK_TEXT) { sprintf(lo, "text %d", v); sprintf(hi, "text %d", v + 400); } else if (t->col[c].kind == MK_INT) { sprintf(lo, "%d", v * 37 - 5000); sprintf(hi, "%d", v * 37 + 5000); } else { sprintf(lo, "%d", v / 3); sprintf(hi, "%d", v / 3 + 90); }
            for (int op = 0; op < 4; op++) {
                W5Pred p = {.col = kc, .op = op == 0 ? W5_OP_BETWEEN : op == 1 ? W5_OP_IS_NULL : op == 2 ? W5_OP_LT : W5_OP_NE, .val = (uint8_t *)lo, .val_len = strlen(lo), .val2 = (uint8_t *)hi, .val2_len = strlen(hi)}, q = p;
                q.col = rc;
                uint64_t *r1 = NULL, *r2 = NULL, n1 = 0, n2 = 0;
                if (w5set_filter(s, &p, 1, 1, &r1, &n1, e, sizeof e) || w5set_filter(r, &q, 1, 1, &r2, &n2, e, sizeof e)) MFAIL("filter: %s", e);
                if (n1 != n2 || (n1 && memcmp(r1, r2, n1 * 8))) MFAIL("version %llu %s filter %d: %llu rows, expected %llu", (unsigned long long)t->ver, t->col[c].name, op, (unsigned long long)n1, (unsigned long long)n2);
                free(r1); free(r2);
            }
        }
        if (whole && t->col[c].kind == MK_DOC && t->n) {
            uint64_t *r1 = NULL, *r2 = NULL, n1 = 0, n2 = 0;
            if (w5set_doc_find(s, kc, "b.c", (uint8_t *)"x3", 2, (uint8_t *)"x6", 2, &r1, &n1, e, sizeof e) || w5set_doc_find(r, rc, "b.c", (uint8_t *)"x3", 2, (uint8_t *)"x6", 2, &r2, &n2, e, sizeof e)) MFAIL("doc find: %s", e);
            if (n1 != n2 || (n1 && memcmp(r1, r2, n1 * 8))) MFAIL("doc find: %llu rows, expected %llu", (unsigned long long)n1, (unsigned long long)n2);
            free(r1); free(r2);
            uint64_t q = rng() % (uint64_t)t->n;
            a.n = b.n = 0;
            int f1 = w5set_field(s, kc, q, (uint8_t *)"a", 1, &a, e, sizeof e), f2 = w5set_field(r, rc, q, (uint8_t *)"a", 1, &b, e, sizeof e);
            if (f1 != f2 || a.n != b.n || (a.n && memcmp(a.p, b.p, a.n))) MFAIL("field: %d %d %s", f1, f2, e);
        }
        w5v_free(&x); w5v_free(&y);
    }
    if (shown != w5set_ncols(s)) MFAIL("version %llu: %u columns, expected %u", (unsigned long long)t->ver, w5set_ncols(s), shown);
    free(a.p); free(b.p); free(kept); free(rows); free(ids);
    w5set_close(r);
    return 0;
}
typedef struct { MTab t; MTab v[64]; int nv; uint64_t next_id, next_ver; } Model;
/* a change touched cell (row id, column) and kept its old value or not: says so in every version where it was not touched before */
static void md_touch(Model *m, uint64_t id, const char *col, int keep) {
    for (int k = 0; k < m->nv; k++) {
        MTab *t = &m->v[k];
        for (int c = 0; c < t->nc; c++) if (!strcmp(t->col[c].name, col)) for (int i = 0; i < t->n; i++) if (t->r[i].id == id && !t->r[i].st[c]) t->r[i].st[c] = keep ? 1 : 2;
    }
}
/* a column dropped for good does not come back in older versions either; what a version saved of an earlier column of that name stays */
static void md_gone(Model *m, int life) {
    for (int k = 0; k < m->nv; k++) for (int c = 0; c < m->v[k].nc; c++) if (m->v[k].col[c].life == life) for (int i = 0; i < m->v[k].n; i++) m->v[k].r[i].st[c] = 2;
}
static int model_run(unsigned long long seed, int steps) {
    char p[600], ref[600], e[512] = "";
    g_seed = seed; g_step = 0; rng_s = seed * 0x9E3779B97F4A7C15ull + 1;
    char nm[64]; snprintf(nm, sizeof nm, "model%llu.vcol", seed); tpath(p, sizeof p, nm); snprintf(nm, sizeof nm, "ref%llu.vcol", seed); tpath(ref, sizeof ref, nm);
    Model *m = (Model *)calloc(1, sizeof *m);
    int serial = 0, lives = 0;
    m->t.nc = 3 + (int)(rng() % 7);
    for (int c = 0; c < m->t.nc; c++) { m->t.col[c].kind = c ? (int)(rng() % MK_KINDS) : MK_INT; m->t.col[c].life = ++lives; sprintf(m->t.col[c].name, "c%d", serial++); }
    m->t.n = 1 + (int)(rng() % 60);
    m->t.r = (MRow *)calloc((size_t)m->t.n, sizeof *m->t.r);
    for (int i = 0; i < m->t.n; i++) { m->t.r[i].id = m->next_id++; for (int c = 0; c < m->t.nc; c++) m->t.r[i].v[c] = mc_new(m->t.col[c].kind); }
    W5Write w; w5_write_defaults(&w); w.level = 1;
    MIn in = {0};
    mi_rows(&in, &m->t, 0, m->t.n);
    if (rng() % 4 == 0) w.fec_pct = 20;
    int fec = w.fec_pct > 0;
    if (w5_write(p, in.in, (uint32_t)in.n, &w, e, sizeof e)) MFAIL("write: %s", e);
    mi_free(&in); w.fec_pct = 0; m->next_ver = 1;
    for (g_step = 1; g_step <= steps; g_step++) {
        MTab *t = &m->t;
        uint64_t made = 0;
        w.versioned = rng() % 2; w.purge = rng() % 3 == 0 ? W5_PURGE_NOW : W5_PURGE_LATER; w.version_made = &made; w.max_changes = rng() % 5 == 0 ? 3 : 0;
        /* a scope: some columns and maybe some rows */
        W5ScopePart part[2]; memset(part, 0, sizeof part); W5Scope sc = {part, 1};
        const char *scols[24]; char snames[24][16]; uint64_t sids[80]; int use = w.versioned && rng() % 2;
        w.scope = NULL; w.scope_name = NULL;
        if (use) {
            part[0].cols = scols;
            for (int c = 0; c < t->nc; c++) if (rng() % 2) { strcpy(snames[part[0].ncols], t->col[c].name); scols[part[0].ncols] = snames[part[0].ncols]; part[0].ncols++; }
            if (!part[0].ncols) part[0].cols = NULL;
            if (!part[0].cols || rng() % 2) { part[0].rows = sids; for (int i = 0; i < t->n && part[0].nrows < 80; i++) if (rng() % 2) sids[part[0].nrows++] = t->r[i].id; }
            if (rng() % 3 == 0) { char *sn = "saved"; if (w5_scope_save(p, sn, &sc, e, sizeof e)) MFAIL("scope: %s", e); w.scope_name = sn; } else w.scope = &sc;
        }
#define KEEPS(id_, col_) (w.versioned && (!use || ({ int y_ = !part[0].ncols; for (uint32_t z_ = 0; z_ < part[0].ncols; z_++) y_ |= !strcmp(scols[z_], col_); int q_ = !part[0].rows; for (uint64_t z_ = 0; z_ < part[0].nrows; z_++) q_ |= sids[z_] == (id_); y_ && q_; })))
        MTab before = mt_copy(t); before.ver = 0; for (int i = 0; i < before.n; i++) memset(before.r[i].st, 0, sizeof before.r[i].st);
        int op = (int)(rng() % 12), did = 0, rc = 0;
        if (w.versioned && m->nv < 64 && op < 9) { m->v[m->nv] = mt_copy(&before); m->v[m->nv].ver = m->next_ver; m->nv++; } else if (op < 9) w.versioned = 0;
        if (op <= 2) {                                                    /* cells */
            uint64_t *rows = (uint64_t *)malloc((size_t)t->n * 8); int nr = 0, *v = (int *)malloc((size_t)t->n * sizeof *v);
            uint32_t dens = 2 + (uint32_t)(rng() % 6);
            for (int i = 0; i < t->n; i++) if (rng() % dens == 0 || (i == t->n - 1 && !nr)) rows[nr++] = (uint64_t)i;
            if (nr > 1 && rng() % 2) { uint64_t x = rows[0]; rows[0] = rows[nr - 1]; rows[nr - 1] = x; }
            for (int c = 0; c < t->nc; c++) if (rng() % 3 == 0 || (c == t->nc - 1 && !in.n)) {
                for (int i = 0; i < nr; i++) { v[i] = mc_new(t->col[c].kind); t->r[rows[i]].v[c] = v[i]; md_touch(m, t->r[rows[i]].id, t->col[c].name, KEEPS(t->r[rows[i]].id, t->col[c].name)); }
                mi_col(&in, &t->col[c], v, nr);
            }
            rc = w5_update_rows(p, rows, (uint64_t)nr, in.in, (uint32_t)in.n, &w, e, sizeof e); did = 1;
            free(rows); free(v);
        } else if (op <= 4 && t->n > 2) {                                  /* rows go */
            uint64_t *rows = (uint64_t *)malloc((size_t)t->n * 8); int nr = 0, k = 0;
            for (int i = 0; i < t->n; i++) if (rng() % 5 == 0 && nr < t->n - 1) rows[nr++] = (uint64_t)i;
            if (!nr) rows[nr++] = 0;
            for (int i = 0; i < nr; i++) for (int c = 0; c < t->nc; c++) md_touch(m, t->r[rows[i]].id, t->col[c].name, KEEPS(t->r[rows[i]].id, t->col[c].name));
            for (int i = 0, q = 0; i < t->n; i++) { if (q < nr && rows[q] == (uint64_t)i) { q++; continue; } t->r[k++] = t->r[i]; }
            t->n = k;
            rc = w5_delete_rows(p, rows, (uint64_t)nr, &w, e, sizeof e); did = 1;
            free(rows);
        } else if (op <= 6) {                                             /* rows come: at the end, or by key */
            int add = 1 + (int)(rng() % 12), key = op == 6, from = t->n;
            MRow *nr = (MRow *)calloc((size_t)add, sizeof *nr);
            for (int i = 0; i < add; i++) for (int c = 0; c < t->nc; c++) nr[i].v[c] = mc_new(t->col[c].kind);
            if (key && t->col[0].kind != MK_INT) key = 0;
            if (key) {
                int k = 0;
                for (int i = 0; i < t->n; i++) {
                    int hit = 0;
                    for (int j = 0; j < add; j++) hit |= nr[j].v[0] >= 0 && nr[j].v[0] == t->r[i].v[0];
                    if (hit) { for (int c = 0; c < t->nc; c++) md_touch(m, t->r[i].id, t->col[c].name, KEEPS(t->r[i].id, t->col[c].name)); continue; }
                    t->r[k++] = t->r[i];
                }
                t->n = from = k;
            }
            t->r = (MRow *)realloc(t->r, (size_t)(t->n + add) * sizeof *t->r);
            for (int i = 0; i < add; i++) { nr[i].id = m->next_id++; t->r[t->n++] = nr[i]; }
            free(nr);
            mi_rows(&in, t, from, add);
            uint64_t gen;
            rc = key ? w5_upsert(p, t->col[0].name, in.in, (uint32_t)in.n, &w, e, sizeof e) : w5_append(p, in.in, (uint32_t)in.n, &w, &gen, e, sizeof e); did = 1;
        } else if (op == 7 && t->nc < 20) {                               /* a column comes */
            MCol *c = &t->col[t->nc]; c->life = ++lives; c->kind = (int)(rng() % MK_KINDS); sprintf(c->name, "c%d", rng() % 3 || !serial ? serial++ : serial);
            int *v = (int *)malloc((size_t)t->n * sizeof *v);
            for (int i = 0; i < t->n; i++) t->r[i].v[t->nc] = v[i] = mc_new(c->kind);
            mi_col(&in, c, v, t->n); t->nc++; free(v);
            serial += 1;
            uint64_t gen;
            rc = w5_append_columns(p, in.in, 1, &w, &gen, e, sizeof e); did = 1;
        } else if (op == 8 && t->nc > 2) {                                /* a column goes */
            int c = 1 + (int)(rng() % (uint64_t)(t->nc - 1)); const char *names[1]; char keep[16]; strcpy(keep, t->col[c].name); names[0] = keep;
            int some = 0;
            for (int i = 0; i < t->n; i++) { int y = KEEPS(t->r[i].id, keep); some |= y; md_touch(m, t->r[i].id, keep, y); }
            if (!some) md_gone(m, t->col[c].life);
            for (int i = 0; i < t->n; i++) memmove(&t->r[i].v[c], &t->r[i].v[c + 1], (size_t)(t->nc - 1 - c) * sizeof t->r[i].v[0]);
            memmove(&t->col[c], &t->col[c + 1], (size_t)(t->nc - 1 - c) * sizeof *t->col); t->nc--;
            rc = w5_drop_columns(p, names, 1, &w, e, sizeof e); did = 1;
        } else if (op == 9) rc = rng() % 2 ? w5_compact(p, &w, e, sizeof e) : w5_versions_pack(p, (uint32_t)(rng() % 6), &w, e, sizeof e);
        else if (op == 10 && m->nv > 1 && rng() % 3 == 0) {          /* old versions go */
            int cut = 1 + (int)(rng() % (uint64_t)m->nv); uint64_t b = cut < m->nv ? m->v[cut].ver : m->next_ver;
            rc = w5_versions_drop(p, b, &w, e, sizeof e);
            for (int k = 0; k < cut; k++) free(m->v[k].r);
            memmove(m->v, m->v + cut, (size_t)(m->nv - cut) * sizeof *m->v); m->nv -= cut;
        } else if (op == 11 && m->nv) {                                   /* back to a version, when all of it was kept */
            int k = (int)(rng() % (uint64_t)m->nv), ok = 1;
            uint8_t away[64] = {0};                                        /* columns dropped for good: the version does not show them, all else must be whole */
            { W5Many *z = w5set_open_at(p, 2, m->v[k].ver, e, sizeof e); if (!z) MFAIL("open at: %s", e);
              for (int c = 0; c < m->v[k].nc; c++) away[c] = w5set_find_name(z, (const uint8_t *)m->v[k].col[c].name, (uint32_t)strlen(m->v[k].col[c].name)) < 0;
              w5set_close(z); }
            for (int i = 0; i < m->v[k].n; i++) for (int c = 0; c < m->v[k].nc; c++) { if (away[c] && m->v[k].r[i].st[c] != 2) MFAIL("version without column %s", m->v[k].col[c].name); ok &= away[c] || m->v[k].r[i].st[c] != 2; }
            w.scope = NULL; w.scope_name = NULL; w.versioned = 0; w.version_made = NULL;
            rc = w5_restore(p, m->v[k].ver, NULL, &w, e, sizeof e);
            if (!ok) { if (!rc) { /* a dropped or lost column that is not in the version cannot be refused */ W5Many *z = w5set_open_at(p, 2, m->v[k].ver, e, sizeof e); if (z) w5set_close(z); } if (!rc) MFAIL("restore of a version with lost values was not refused"); rc = 0; }
            else if (!rc) {
                MTab now = mt_copy(&m->v[k]); now.ver = 0;
                for (int c = now.nc - 1; c >= 0; c--) if (away[c]) {
                    for (int i = 0; i < now.n; i++) { memmove(&now.r[i].v[c], &now.r[i].v[c + 1], (size_t)(now.nc - 1 - c) * sizeof now.r[i].v[0]); memmove(&now.r[i].st[c], &now.r[i].st[c + 1], (size_t)(now.nc - 1 - c) * sizeof now.r[i].st[0]); }
                    memmove(&now.col[c], &now.col[c + 1], (size_t)(now.nc - 1 - c) * sizeof *now.col); now.nc--;
                }
                for (int i = 0; i < t->n; i++) { int in_new = -1; for (int j = 0; j < now.n; j++) if (now.r[j].id == t->r[i].id) in_new = j;
                    for (int c = 0; c < t->nc; c++) { int c2 = -1; for (int j = 0; j < now.nc; j++) if (!strcmp(now.col[j].name, t->col[c].name)) c2 = j;
                        if (in_new < 0 || c2 < 0 || now.r[in_new].v[c2] != t->r[i].v[c]) { int same = in_new >= 0 && c2 >= 0; (void)same; md_touch(m, t->r[i].id, t->col[c].name, 0); } } }
                for (int c = 0; c < t->nc; c++) { int in = 0; for (int j = 0; j < now.nc; j++) in |= !strcmp(now.col[j].name, t->col[c].name); if (!in) md_gone(m, t->col[c].life); }
                for (int c = 0; c < now.nc; c++) { int l = -1; for (int j = 0; j < t->nc; j++) if (!strcmp(t->col[j].name, now.col[c].name)) l = t->col[j].life; now.col[c].life = l < 0 ? ++lives : l; }
                free(t->r); *t = now;
                W5Many *z = w5set_open(p, 2, e, sizeof e); if (!z) MFAIL("open: %s", e);        /* a column that came back is the last one */
                for (int c = 0; c < t->nc; c++) {
                    uint32_t nl; const uint8_t *nm = w5set_col_name(z, (uint32_t)c, &nl); int o = c;
                    while (o < t->nc && (strlen(t->col[o].name) != nl || memcmp(t->col[o].name, nm, nl))) o++;
                    if (o == t->nc) MFAIL("restored table has another column %.*s", (int)nl, nm);
                    MCol mc = t->col[o]; t->col[o] = t->col[c]; t->col[c] = mc;
                    for (int i = 0; i < t->n; i++) { int v = t->r[i].v[o]; t->r[i].v[o] = t->r[i].v[c]; t->r[i].v[c] = v; }
                }
                w5set_close(z);
                for (int i = 0; i < t->n; i++) memset(t->r[i].st, 0, sizeof t->r[i].st);
            }
        }
        if (getenv("VCOL_MODEL_TRACE")) fprintf(stderr, "step %d op %d versioned %d purge %d scope %d/%u cols %llu rows, made %llu, %d rows %d cols\n", g_step, op, w.versioned, w.purge, use, part[0].ncols, (unsigned long long)part[0].nrows, (unsigned long long)made, t->n, t->nc);
        mi_free(&in);
        if (rc) MFAIL("op %d: %s", op, e);
        if (did && w.versioned) { if (made != m->next_ver) MFAIL("version %llu made, expected %llu", (unsigned long long)made, (unsigned long long)m->next_ver); m->next_ver++; } else if (made) MFAIL("a version nobody asked for");
        else if (op < 9 && !did && m->nv && m->v[m->nv - 1].ver == m->next_ver) { free(m->v[--m->nv].r); }
        free(before.r);
        W5Many *s = w5set_open(p, 2, e, sizeof e);
        if (!s) MFAIL("op %d, open: %s", op, e);
        uint32_t nv = 0; W5VersionInfo *vi = NULL; uint64_t pend = 0, pb = 0;
        if (w5_versions(p, &vi, &nv, e, sizeof e) || w5_changes_pending(p, &pend, &pb, e, sizeof e)) MFAIL("versions: %s", e);
        if (!m->nv) m->next_ver = 1;                                      /* numbers start again when no version is left */
        if (nv != (uint32_t)m->nv) MFAIL("op %d: %u versions, expected %d", op, nv, m->nv);
        for (uint32_t k = 0; k < nv; k++) if (vi[k].version != m->v[k].ver) MFAIL("version numbers");
        w5_versions_free(vi, nv);
        W5State st; if (w5box_state(p, &st, e, sizeof e)) MFAIL("state: %s", e);
        int flagged = 0; for (uint32_t k = 0; k < st.nseg; k++) flagged |= st.seg[k].flags != 0;
        if (!flagged && st.nseg == 1) { m->next_id = 0; for (int i = 0; i < m->t.n; i++) m->t.r[i].id = m->next_id++; m->next_ver = 1; }     /* nothing refers to rows any more: ids start again */
        free(st.seg);
        if (w5box_is(p) > 0 && w5box_verify_chain(p, NULL, NULL, NULL, e, sizeof e)) MFAIL("verify: %s", e);
        if ((w5_fec_pct(p) != 0) != fec) MFAIL("op %d: error correction %d, expected %d", op, w5_fec_pct(p), fec);
        if (mt_check(s, &m->t, ref)) return -1;
        w5set_close(s);
        for (int k = 0; k < m->nv; k++) if (k == m->nv - 1 || rng() % 4 == 0) {
            if (!(s = w5set_open_at(p, 2, m->v[k].ver, e, sizeof e))) MFAIL("open version %llu: %s", (unsigned long long)m->v[k].ver, e);
            if (mt_check(s, &m->v[k], ref)) return -1;
            w5set_close(s);
        }
    }
    for (int k = 0; k < m->nv; k++) free(m->v[k].r);
    free(m->t.r); free(m);
    v9_unlink(p); v9_unlink(ref);
    return 0;
}
static void test_changes_model(void) {
    const char *a = getenv("VCOL_MODEL_SEEDS"), *b = getenv("VCOL_MODEL_FIRST");
    int n = a ? atoi(a) : 4, first = b ? atoi(b) : 1;
    for (int k = 0; k < n; k++) CHECKF(model_run((unsigned long long)(first + k), 25) == 0, "model seed %d", first + k);
}

/* a field may sit in a column of its own, in the text of the skeleton, or in the pool of repeated objects: a search finds it in all of them */
static void test_doc_find_everywhere(void) {
    enum { N = 400 };
    char p[512], e[512] = ""; tpath(p, sizeof p, "docfind.vcol");
    char *b = (char *)malloc(N * 160); uint64_t *ends = (uint64_t *)malloc(N * 8), at = 0; int want[3] = {0, 0, 0};
    for (int i = 0; i < N; i++) {
        int k = i % 7, x = i * 13 % 50;
        at += (uint64_t)sprintf(b + at, "{\"n\":%d,\"o\":{\"c\":\"%s%d\"},\"l\":[{\"s\":\"q%d\",\"v\":1},{\"s\":\"r%d\",\"v\":2}]%s}", x, k < 3 ? "same" : "one", k < 3 ? k : i, i % 5, i % 11, i % 97 ? "" : ",\"rare\":7.5");
        ends[i] = at; want[0] += k == 1; want[1] += x >= 9 && x <= 10; want[2] += i % 11 == 3;
    }
    for (int mode = 0; mode < 2; mode++) for (int cap = 0; cap < 2; cap++) {
        W5In c = {0}; c.kind = W5I_DOCS; c.name = (const uint8_t *)"d"; c.name_len = 1; c.rows = N; c.bytes = (uint8_t *)b; c.ends = ends; c.mode = mode;
        W5Write w; w5_write_defaults(&w); w.max_shred_cols = cap ? 2 : 0;
        CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
        W5Many *s = w5set_open(p, 2, e, sizeof e);
        CHECKF(s != NULL, "open: %s", e);
        if (!s) break;
        static const char *const q[4][3] = {{"o.c", "same1", "same1"}, {"n", "9", "10"}, {"l[].s", "r3", "r3"}, {"rare", "7.25", "8"}};
        for (int k = 0; k < 4; k++) {
            uint64_t *r = NULL, n = 0, exp = k < 3 ? (uint64_t)want[k] : 5;
            CHECKF(w5set_doc_find(s, 0, q[k][0], (const uint8_t *)q[k][1], strlen(q[k][1]), (const uint8_t *)q[k][2], strlen(q[k][2]), &r, &n, e, sizeof e) == 0 && n == exp, "mode %d cap %d %s: %llu rows, expected %llu %s", mode, cap, q[k][0], (unsigned long long)n, (unsigned long long)exp, e);
            free(r);
        }
        w5set_close(s);
    }
    free(b); free(ends);
}
static int file_has(const char *p, const char *what) {
    FILE *f = fopen(p, "rb"); if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)n + 1); size_t got = fread(b, 1, (size_t)n, f); fclose(f);
    size_t l = strlen(what); int hit = 0;
    for (size_t i = 0; !hit && i + l <= got; i++) hit = !memcmp(b + i, what, l);
    free(b);
    return hit;
}
/* what a permanent change overwrites is not in the file any more; what a version keeps is, until the version goes */
static void test_purge(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "purge.vcol");
    const char *old = "secretOLDvalue-7f3a", *neu = "replacement";
    for (int how = 0; how < 3; how++) {
        char b[4000]; uint64_t ends[40], at = 0;
        for (int i = 0; i < 40; i++) { if (i == 7) at += (uint64_t)sprintf(b + at, "%s", old); else at += (uint64_t)sprintf(b + at, "row %d", i); ends[i] = at; }
        W5In c; c = mk_text("t", (uint8_t *)b, ends, 40, NULL);
        W5Write w; w5_write_defaults(&w); w.level = -1;
        CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
        int plain = file_has(p, old);
        uint64_t one = strlen(neu); W5In u; u = mk_text("t", (const uint8_t *)neu, &one, 1, NULL);
        w.versioned = how == 2; w.purge = how == 1 ? W5_PURGE_LATER : W5_PURGE_NOW;
        CHECKF(w5_update(p, 7, &u, 1, &w, e, sizeof e) == 0, "update: %s", e);
        uint64_t n, by;
        CHECKF(w5_changes_pending(p, &n, &by, e, sizeof e) == 0 && n == (how ? 1u : 0u), "how %d: %llu waiting", how, (unsigned long long)n);
        CHECK(file_has(p, old) == (how ? plain : 0), "file_has(p, old) == (how ? plain : 0)");
        w.versioned = 0;
        CHECKF(w5_compact(p, &w, e, sizeof e) == 0, "compact: %s", e);
        if (how < 2) CHECK(file_has(p, old) == 0, "file_has(p, old) == 0");
        else {
            W5Many *s = w5set_open_at(p, 2, 1, e, sizeof e); uint32_t col = 0; uint64_t row = 7; W5Val v = {0};
            CHECKF(s && !w5set_take(s, &col, 1, &row, 1, &v, e, sizeof e) && v.ends[0] == strlen(old) && !memcmp(v.bytes, old, strlen(old)), "old value: %s", e);
            w5v_free(&v); w5set_close(s);
            CHECKF(w5_versions_drop(p, UINT64_MAX, &w, e, sizeof e) == 0, "drop: %s", e);
            CHECK(file_has(p, old) == 0 && w5box_is(p) == 0, "file_has(p, old) == 0 && w5box_is(p) == 0");
        }
    }
}
/* ---- old values as differences: every kind of column, many versions, each read back whole */
enum { OH_ROWS = 300, OH_VERS = 90 };
typedef struct { int64_t n[OH_ROWS]; double f[OH_ROWS]; uint8_t b[OH_ROWS]; int64_t d[OH_ROWS], when[OH_ROWS]; char t[OH_ROWS][320]; int doc[OH_ROWS][3]; float a[OH_ROWS][16]; uint8_t file[OH_ROWS][90]; uint8_t null[OH_ROWS]; } OhState;
typedef struct { W5In in[9]; uint8_t *mem[12]; int nm; } OhIn;
static void *oh_mem(OhIn *o, size_t n) { return o->mem[o->nm++] = (uint8_t *)malloc(n + 1); }
static void oh_free(OhIn *o) { for (int k = 0; k < o->nm; k++) free(o->mem[k]); }
static uint32_t oh_cols(OhIn *o, const OhState *s, const uint64_t *rows, uint64_t n) {
    static const char *names[9] = {"n", "f", "b", "dec", "when", "t", "doc", "arr", "file"};
    static const uint32_t shape[1] = {16};
    memset(o, 0, sizeof *o);
    int64_t *vn = (int64_t *)oh_mem(o, n * 8), *vd = (int64_t *)oh_mem(o, n * 8), *vw = (int64_t *)oh_mem(o, n * 8);
    double *vf = (double *)oh_mem(o, n * 8);
    uint8_t *vb = (uint8_t *)oh_mem(o, n), *ok = (uint8_t *)oh_mem(o, n), *vt = (uint8_t *)oh_mem(o, n * 320), *vj = (uint8_t *)oh_mem(o, n * 400), *vx = (uint8_t *)oh_mem(o, n * 90);
    float *va = (float *)oh_mem(o, n * 64);
    uint64_t *ends = (uint64_t *)oh_mem(o, n * 24), at = 0, jt = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t r = rows ? rows[i] : i;
        vn[i] = s->n[r]; vd[i] = s->d[r]; vw[i] = s->when[r]; vf[i] = s->f[r]; vb[i] = s->b[r]; ok[i] = !s->null[r];
        size_t l = strlen(s->t[r]); memcpy(vt + at, s->t[r], l); at += l; ends[i] = at;
        jt += (uint64_t)sprintf((char *)vj + jt, "{\"id\":%d,\"note\":\"%.60s\",\"l\":[{\"s\":\"a%d\",\"q\":1},{\"s\":\"b%d\",\"q\":2}]}", s->doc[r][0], s->t[r], s->doc[r][1], s->doc[r][2]); ends[n + i] = jt;
        memcpy(va + 16 * i, s->a[r], 64); memcpy(vx + 90 * i, s->file[r], 90); ends[2 * n + i] = 90 * (i + 1);
    }
    W5In *c = o->in;
    for (int k = 0; k < 9; k++) { c[k].name = (const uint8_t *)names[k]; c[k].name_len = (uint32_t)strlen(names[k]); c[k].rows = n; }
    c[0].kind = W5I_NUMBERS; c[0].nk = 'i'; c[0].nw = 8; c[0].values = vn; c[0].valid = ok;
    c[1].kind = W5I_NUMBERS; c[1].nk = 'f'; c[1].nw = 8; c[1].values = vf;
    c[2].kind = W5I_NUMBERS; c[2].nk = 'b'; c[2].nw = 1; c[2].values = vb;
    c[3].kind = W5I_DECIMAL; c[3].places = 2; c[3].values = vd;
    c[4].kind = W5I_DATETIME; c[4].unit = 8; c[4].values = vw;
    c[5].kind = W5I_TEXT; c[5].bytes = vt; c[5].ends = ends;
    c[6].kind = W5I_DOCS; c[6].bytes = vj; c[6].ends = ends + n; c[6].mode = 1;
    c[7].kind = W5I_ARRAY; c[7].arr.code = 0xE4; c[7].arr.ek = 'f'; c[7].arr.ew = 4; c[7].arr.data = va; c[7].arr.ndim = 1; c[7].arr.shape = shape;
    c[8].kind = W5I_FILES; c[8].bytes = vx; c[8].ends = ends + 2 * n; c[8].arr.code = 0xE1;
    return 9;
}
static int oh_same(const char *p, uint64_t ver, const OhState *s, char *e, size_t en) {
    W5Many *m = w5set_open_at(p, 2, ver, e, en);
    if (!m) return 0;
    OhIn o; oh_cols(&o, s, NULL, OH_ROWS);
    int good = w5set_rows(m) == OH_ROWS && w5set_ncols(m) == 9;
    for (uint32_t c = 0; c < 9 && good; c++) {
        W5Val v = {0};
        if (w5set_values(m, c, 0, OH_ROWS, &v, e, en)) { good = 0; break; }
        const W5In *w = &o.in[c];
        for (uint64_t r = 0; r < OH_ROWS && good; r++) {
            int ok = !w->valid || w->valid[r];
            good = (!v.valid || v.valid[r]) == ok;
            if (!ok || !good) continue;
            uint64_t a = r ? v.ends ? v.ends[r - 1] : 0 : 0, b = r && w->ends ? w->ends[r - 1] : 0;
            if (w->ends) good = v.ends[r] - a == w->ends[r] - b && !memcmp(v.bytes + a, w->bytes + b, w->ends[r] - b);
            else if (w->kind == W5I_ARRAY) good = !memcmp(v.data + 64 * r, (const uint8_t *)w->arr.data + 64 * r, 64);
            else { size_t z = w->kind == W5I_NUMBERS ? (size_t)w->nw : 8; good = v.w * 1u == z && !memcmp(v.data + z * r, (const uint8_t *)w->values + z * r, z); }
        }
        if (!good) snprintf(e, en, "column %u is not what it was", c);
        w5v_free(&v);
    }
    oh_free(&o); w5set_close(m);
    return good;
}
static int64_t oh_size(const char *p) { FILE *f = fopen(p, "rb"); if (!f) return -1; fseek(f, 0, SEEK_END); int64_t n = ftell(f); fclose(f); return n; }
static void oh_step(OhState *s, uint64_t r) {
    s->n[r] += (int64_t)(rng() % 9) - 4; s->f[r] += 0.25; s->b[r] ^= rng() % 2; s->d[r] += 5; s->when[r] += 1000000; s->null[r] = rng() % 12 == 0;
    size_t l = strlen(s->t[r]);
    for (int k = 0; k < 3; k++) s->t[r][rng() % l] = (char)('a' + rng() % 26);
    if (rng() % 4 == 0 && l > 100) { memmove(s->t[r] + 40, s->t[r] + 45, l - 44); }
    s->doc[r][rng() % 3] += 1; s->a[r][rng() % 16] += 1.0f; s->file[r][rng() % 90] ^= 0x5A;
}
static void test_old_values(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "oldvalues.vcol");
    OhState *s = (OhState *)calloc(OH_VERS + 1, sizeof *s), *now = s;
    rng_s = 77;
    for (int r = 0; r < OH_ROWS; r++) {
        now->n[r] = (int64_t)rng(); now->f[r] = (double)(rng() % 100000) / 7; now->b[r] = rng() % 2; now->d[r] = (int64_t)(rng() % 100000000); now->when[r] = 1700000000000000 + (int64_t)(rng() % 1000000000000);
        for (int k = 0; k < 300; k++) now->t[r][k] = (char)(rng() % 6 ? 'a' + rng() % 26 : ' ');
        for (int k = 0; k < 3; k++) now->doc[r][k] = (int)(rng() % 100000);
        for (int k = 0; k < 16; k++) now->a[r][k] = (float)(rng() % 65536) / 256;
        for (int k = 0; k < 90; k++) now->file[r][k] = (uint8_t)rng();
    }
    OhIn o; W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, o.in, oh_cols(&o, now, NULL, OH_ROWS), &w, e, sizeof e) == 0, "write: %s", e);
    oh_free(&o);
    w.versioned = 1; w.purge = W5_PURGE_NOW;
    uint64_t rows[60], raw = 0, first = (uint64_t)oh_size(p);
    for (int v = 1; v <= OH_VERS; v++) {
        s[v] = s[v - 1]; now = &s[v];
        int n = 0;
        for (uint64_t r = (uint64_t)v % 5; r < OH_ROWS && n < 60; r += 5) { rows[n++] = r; oh_step(now, r); }
        uint32_t nc = oh_cols(&o, now, rows, (uint64_t)n);
        raw += (uint64_t)n * (8 * 4 + 1 + 300 + 90 + 90 + 64);
        CHECKF(w5_update_rows(p, rows, (uint64_t)n, o.in, nc, &w, e, sizeof e) == 0, "update %d: %s", v, e);
        oh_free(&o);
        if (v % 11 == 0 || v == OH_VERS) for (int k = v % 3; k < v; k += 7) CHECKF(oh_same(p, (uint64_t)k + 1, &s[k], e, sizeof e), "after %d, version %d: %s", v, k + 1, e);
    }
    int64_t loose = oh_size(p);
    CHECKF((uint64_t)loose - first < raw * 2 / 3, "history %lld bytes for %llu of plain old values", (long long)loose - (long long)first, (unsigned long long)raw);
    w.versioned = 0;
    static const uint32_t deep[3] = {1, 5, 0};
    for (int d = 0; d < 3; d++) {
        CHECKF(w5_versions_pack(p, deep[d], &w, e, sizeof e) == 0, "pack %u: %s", deep[d], e);
        for (int k = 0; k <= OH_VERS; k += d == 1 ? 1 : 9) CHECKF(oh_same(p, k == OH_VERS ? 0 : (uint64_t)k + 1, &s[k], e, sizeof e), "packed %u, version %d: %s", deep[d], k + 1, e);
    }
    CHECKF(oh_size(p) < loose, "packed %lld, loose %lld", (long long)oh_size(p), (long long)loose);
    if (getenv("VCOL_SIZES")) fprintf(stderr, "table %llu, old values %llu, loose %lld, packed %lld\n", (unsigned long long)first, (unsigned long long)raw, (long long)loose, (long long)oh_size(p));
    /* a permanent change takes the newest values away: what older versions build on them stays readable */
    OhState *last = (OhState *)malloc(sizeof *last); *last = s[OH_VERS];
    for (int n = 0; n < 60; n++) { rows[n] = (uint64_t)n * 5; oh_step(last, rows[n]); }
    uint32_t nc = oh_cols(&o, last, rows, 60);
    CHECKF(w5_update_rows(p, rows, 60, o.in, nc, &w, e, sizeof e) == 0, "permanent update: %s", e);
    oh_free(&o);
    CHECKF(oh_same(p, 0, last, e, sizeof e), "now: %s", e);
    uint8_t kept[OH_ROWS];
    W5Many *m = w5set_open_at(p, 2, OH_VERS, e, sizeof e);
    CHECKF(m && w5set_kept(m, 0, 0, OH_ROWS, kept, e, sizeof e) == 0, "kept: %s", e);
    w5set_close(m);
    CHECKF(oh_same(p, 1, &s[0], e, sizeof e), "version 1 after a permanent change: %s", e);      /* every row changed at least once after version 1 */
    CHECKF(w5_versions_drop(p, 40, &w, e, sizeof e) == 0, "drop: %s", e);
    CHECKF(oh_same(p, 45, &s[44], e, sizeof e), "version 45 after a drop: %s", e);
    CHECKF(w5box_verify_chain(p, NULL, NULL, NULL, e, sizeof e) == 0, "verify: %s", e);
    free(last); free(s);
}
/* what only a difference leads to must not outlive the newer value: neither may be found in the bytes */
static void test_old_values_purge(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "oldpurge.vcol");
    char a[400], b[400], c2[400];
    for (int k = 0; k < 399; k++) a[k] = (char)('A' + (k * 7 + k / 13) % 26);
    a[399] = 0; memcpy(b, a, 400); memcpy(b + 200, "middleSECRET99", 14); memcpy(c2, a, 400); memcpy(c2 + 200, "middlePUBLIC11", 14);
    uint64_t one = 399, zero = 0; W5In c; c = mk_text("t", (const uint8_t *)a, &one, 1, NULL);
    W5Write w; w5_write_defaults(&w); w.level = -1; w.versioned = 0;
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    w.versioned = 1; w.purge = W5_PURGE_NOW;
    c = mk_text("t", (const uint8_t *)b, &one, 1, NULL);
    CHECKF(w5_update_rows(p, &zero, 1, &c, 1, &w, e, sizeof e) == 0, "to b: %s", e);
    w.versioned = 0;
    c = mk_text("t", (const uint8_t *)c2, &one, 1, NULL);
    CHECKF(w5_update_rows(p, &zero, 1, &c, 1, &w, e, sizeof e) == 0, "to c: %s", e);
    CHECK(file_has(p, "middleSECRET99") == 0, "the value a permanent change took away is gone");
    W5Many *s = w5set_open_at(p, 2, 1, e, sizeof e); W5Val v = {0};
    CHECKF(s && !w5set_values(s, 0, 0, 1, &v, e, sizeof e) && v.ends[0] == 399 && !memcmp(v.bytes, a, 399), "version 1: %s", e);
    w5v_free(&v); w5set_close(s);
}
/* a scope on a place inside documents keeps the whole old document, and only where that place changes */
static void test_path_scopes(void) {
    char p[512], e[512] = "";
    for (int yaml = 0; yaml < 2; yaml++) {
        tpath(p, sizeof p, "pathscope.vcol");
        char old[1200], neu[1200]; uint64_t oe[10], ne[10], at = 0, nt = 0;
        for (int i = 0; i < 10; i++) {       /* rows 0-4: the sku changes; 5-9: only the price */
            at += (uint64_t)sprintf(old + at, "{\"id\":%d,\"orders\":[{\"sku\":\"s%d\",\"price\":1},{\"sku\":\"z\",\"price\":2}]}", i, i); oe[i] = at;
            nt += (uint64_t)sprintf(neu + nt, "{\"id\":%d,\"orders\":[{\"sku\":\"%s%d\",\"price\":%d},{\"sku\":\"z\",\"price\":2}]}", i, i < 5 ? "new" : "s", i, i < 5 ? 1 : 9); ne[i] = nt;
        }
        W5In c = {0}; c.kind = W5I_DOCS; c.name = (const uint8_t *)"doc"; c.name_len = 3; c.rows = 10; c.bytes = (uint8_t *)old; c.ends = oe; c.mode = 1; c.yaml = yaml;
        W5Write w; w5_write_defaults(&w);
        CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
        const char *path = "doc.orders[].sku", *none = "doc.nothing.here", *wrong = "dok.id"; W5ScopePart part = {0}; W5Scope sc = {&part, 1};
        part.cols = &path; part.ncols = 1; w.versioned = 1; w.scope = &sc;
        uint64_t rows[10]; for (int i = 0; i < 10; i++) rows[i] = (uint64_t)i;
        c.bytes = (uint8_t *)neu; c.ends = ne;
        CHECKF(w5_update_rows(p, rows, 10, &c, 1, &w, e, sizeof e) == 0, "update: %s", e);
        W5Many *s = w5set_open_at(p, 2, 1, e, sizeof e); uint8_t kept[10]; W5Val v = {0};
        CHECKF(s && !w5set_kept(s, 0, 0, 10, kept, e, sizeof e), "kept: %s", e);
        for (int i = 0; i < 10; i++) CHECKF(kept[i] == (i < 5), "yaml %d row %d kept %d", yaml, i, kept[i]);
        CHECKF(s && !w5set_values(s, 0, 0, 5, &v, e, sizeof e) && v.ends[4] == oe[4] && !memcmp(v.bytes, old, oe[4]), "old documents: %s", e);
        w5v_free(&v); w5set_close(s);
        WJBuf j = {0};
        CHECKF(w5_diff(p, 1, 0, NULL, &j, e, sizeof e) == 0 && j.n, "diff: %s", e);
        free(j.p);
        part.cols = &none;                                             /* the place is nowhere: nothing to keep */
        c.bytes = (uint8_t *)old; c.ends = oe;
        CHECKF(w5_update_rows(p, rows, 10, &c, 1, &w, e, sizeof e) == 0, "update back: %s", e);
        s = w5set_open_at(p, 2, 2, e, sizeof e);
        CHECKF(s && !w5set_kept(s, 0, 0, 10, kept, e, sizeof e), "kept 2: %s", e);
        for (int i = 0; i < 10; i++) CHECKF(!kept[i], "row %d is kept for a place it does not have", i);
        w5set_close(s);
        part.cols = &wrong;
        CHECKF(w5_update_rows(p, rows, 10, &c, 1, &w, e, sizeof e) == 0, "a name that is no column here keeps nothing, like a plain one: %s", e);
        s = w5set_open_at(p, 2, 3, e, sizeof e); CHECKF(s && !w5set_kept(s, 0, 0, 10, kept, e, sizeof e) && !kept[0], "kept 3: %s", e); w5set_close(s);
        part.cols = &path;                                             /* deleted rows: every document with the place is kept */
        CHECKF(w5_delete_rows(p, rows, 3, &w, e, sizeof e) == 0, "delete: %s", e);
        s = w5set_open(p, 2, e, sizeof e); CHECKF(s && w5set_rows(s) == 7, "rows: %s", e); w5set_close(s);
        uint32_t nv = 0; W5VersionInfo *vi = NULL;
        CHECKF(w5_versions(p, &vi, &nv, e, sizeof e) == 0 && nv, "versions: %s", e);
        uint64_t lastv = nv ? vi[nv - 1].version : 0; w5_versions_free(vi, nv);
        s = w5set_open_at(p, 2, lastv, e, sizeof e); memset(&v, 0, sizeof v);
        CHECKF(s && w5set_rows(s) == 10 && !w5set_values(s, 0, 0, 10, &v, e, sizeof e) && v.ends[9] == oe[9] && !memcmp(v.bytes, old, oe[9]), "before the delete: %s", e);
        w5v_free(&v); w5set_close(s);
        w.versioned = 0; w.scope = NULL;
        CHECKF(w5_restore(p, lastv, NULL, &w, e, sizeof e) == 0, "restore: %s", e);
    }
}
static const struct ArrowArray *ac_kid(const struct ArrowSchema *s, const struct ArrowArray *a, const char *name, const char *format) {
    for (int64_t k = 0; k < s->n_children; k++) if (!strcmp(s->children[k]->name, name)) return strcmp(s->children[k]->format, format) ? NULL : a->children[k];
    return NULL;
}
static int ac_ok(const struct ArrowArray *a, int64_t i) { const uint8_t *b = (const uint8_t *)a->buffers[0]; return !b || (b[i >> 3] >> (i & 7) & 1); }
static int ac_text(const struct ArrowArray *a, int64_t i, const char *want) { const int64_t *o = (const int64_t *)a->buffers[1]; size_t l = strlen(want); return ac_ok(a, i) && (size_t)(o[i + 1] - o[i]) == l && !memcmp((const char *)a->buffers[2] + o[i], want, l); }
/* documents as typed Arrow columns, from shredded columns, from texts, over changes and over segments */
static void test_arrow_paths(void) {
    enum { N = 700 };
    char p[512], e[512] = ""; tpath(p, sizeof p, "arrowpaths.vcol");
    for (int mode = 0; mode < 4; mode++) {
        char *b = (char *)malloc(N * 300); uint64_t *ends = (uint64_t *)malloc(N * 8), at = 0; uint8_t valid[N];
        for (int i = 0; i < N; i++) {
            valid[i] = i % 50 != 49;
            if (valid[i]) {
                at += (uint64_t)sprintf(b + at, "{\"id\":%d,\"x\":%s,\"ok\":%s,\"o\":{\"deep\":\"t%d\"},\"mix\":%s", i * 3, i % 2 ? "1.5" : "2", i % 3 ? "true" : "false", i % 9, i % 4 ? "7" : "\"seven\"");
                if (i % 5) at += (uint64_t)sprintf(b + at, ",\"name\":%s", i % 7 ? "\"bob\"" : "null");
                at += (uint64_t)sprintf(b + at, ",\"l\":[");
                for (int k = 0; k < i % 4; k++) at += (uint64_t)sprintf(b + at, k % 2 ? "%s{\"s\":\"q%d\"}" : "%s{\"s\":\"q%d\",\"n\":%d}", k ? "," : "", i + k, k);
                at += (uint64_t)sprintf(b + at, "],\"tags\":[%s]", i % 3 == 0 ? "" : i % 3 == 1 ? "4" : "5,6");
                at += (uint64_t)sprintf(b + at, "}");
            }
            ends[i] = at;
        }
        W5In c = {0}; c.kind = W5I_DOCS; c.name = (const uint8_t *)"d"; c.name_len = 1; c.rows = N; c.bytes = (uint8_t *)b; c.ends = ends; c.mode = mode > 0; c.valid = valid;
        W5Write w; w5_write_defaults(&w);
        CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
        if (mode == 2) {                                             /* some documents written again as they are: now they lie in a change */
            uint64_t rows[3] = {10, 11, 12}, en[3]; for (int k = 0; k < 3; k++) en[k] = ends[10 + k] - ends[9];
            W5In u = c; u.rows = 3; u.valid = NULL; u.bytes = (uint8_t *)b + ends[9]; u.ends = en; w.versioned = 1; w.purge = W5_PURGE_LATER;
            CHECKF(w5_update_rows(p, rows, 3, &u, 1, &w, e, sizeof e) == 0, "update: %s", e);
        }
        int total = N;
        if (mode == 3) { uint64_t g; CHECKF(w5_append(p, &c, 1, &w, &g, e, sizeof e) == 0, "append: %s", e); total = 2 * N; }
        W5Many *s = w5set_open(p, 2, e, sizeof e);
        CHECKF(s != NULL, "open: %s", e);
        for (int from = 0; s && from < 200; from += 133) {
            struct ArrowSchema sc; struct ArrowArray ar;
            int rc = w5set_export_arrow_docs(s, NULL, 0, (uint64_t)from, (uint64_t)(total - from), 1, &sc, &ar, e, sizeof e);
            CHECKF(rc == 0, "mode %d export: %s", mode, e);
            if (rc) break;
            const struct ArrowSchema *ds = sc.children[0]; const struct ArrowArray *d = ar.children[0];
            const struct ArrowArray *id = ac_kid(ds, d, "id", "l"), *x = ac_kid(ds, d, "x", "g"), *ok = ac_kid(ds, d, "ok", "b"), *deep = ac_kid(ds, d, "o.deep", "U"), *mix = ac_kid(ds, d, "mix", "U"), *name = ac_kid(ds, d, "name", "U"), *ls = ac_kid(ds, d, "l[].s", "+L"), *ln = ac_kid(ds, d, "l[].n", "+L"), *tags = ac_kid(ds, d, "tags[]", "+L");
            CHECKF(!strcmp(ds->format, "+s") && ds->n_children == 9 && id && x && ok && deep && mix && name && ls && ln && tags, "mode %d: %d columns", mode, (int)ds->n_children);
            if (!(id && x && ok && deep && mix && name && ls && ln && tags)) { sc.release(&sc); ar.release(&ar); break; }
            int bad = -1; char t[32];
            for (int64_t r = 0; r < total - from && bad < 0; r++) {
                int i = (int)(r + from) % N, good = ac_ok(d, r) == valid[i];
                const int64_t *so = (const int64_t *)ls->buffers[1], *no = (const int64_t *)ln->buffers[1], *to = (const int64_t *)tags->buffers[1];
                if (valid[i]) {
                    good &= ac_ok(id, r) && ((const int64_t *)id->buffers[1])[r] == i * 3 && ((const double *)x->buffers[1])[r] == (i % 2 ? 1.5 : 2.0);
                    good &= (((const uint8_t *)ok->buffers[1])[r >> 3] >> (r & 7) & 1) == (i % 3 != 0);
                    sprintf(t, "t%d", i % 9); good &= ac_text(deep, r, t);
                    good &= ac_text(mix, r, i % 4 ? "7" : "\"seven\"");
                    good &= i % 5 && i % 7 ? ac_text(name, r, "bob") : !ac_ok(name, r);
                    good &= so[r + 1] - so[r] == i % 4 && no[r + 1] - no[r] == i % 4 && to[r + 1] - to[r] == i % 3 && ac_ok(ls, r) && ac_ok(tags, r);
                    for (int k = 0; good && k < i % 4; k++) {
                        sprintf(t, "q%d", i + k); good &= ac_text(ls->children[0], so[r] + k, t);
                        good &= ac_ok(ln->children[0], no[r] + k) == !(k % 2) && (k % 2 || ((const int64_t *)ln->children[0]->buffers[1])[no[r] + k] == k);
                    }
                    for (int k = 0; good && k < i % 3; k++) good &= ((const int64_t *)tags->children[0]->buffers[1])[to[r] + k] == (i % 3 == 1 ? 4 : 5 + k);
                } else good &= !ac_ok(id, r) && !ac_ok(ls, r) && so[r + 1] == so[r];
                if (!good) bad = (int)r;
            }
            CHECKF(bad < 0, "mode %d from %d: row %d is wrong", mode, from, bad);
            sc.release(&sc); ar.release(&ar);
        }
        w5set_close(s);
        free(b); free(ends);
    }
}
/* the slow text model gives back what went in, and refuses what is cut or longer */
static void test_text_model(void) {
    enum { N = 60000 };
    static const char *words[16] = {"the ", "column ", "of ", "value", "s\n", "model ", "reads ", "and ", "0x1F ", "table", ", ", "every ", "byte ", "\xC3\xA9t\xC3\xA9 ", "is ", "small "};
    uint8_t *a = (uint8_t *)malloc(N + 16), *z = (uint8_t *)malloc(2 * N + 100), *o = (uint8_t *)malloc(N + 16);
    rng_s = 5;
    for (int kind = 0; kind < 3; kind++) {
        size_t n = 0;
        while (n < N) { if (kind == 1) a[n++] = (uint8_t)rng(); else if (kind == 2) a[n++] = 0; else { const char *x = words[rng() % 16]; size_t l = strlen(x); if (n + l > N) l = N - n; memcpy(a + n, x, l); n += l; } }
        for (size_t m = 1; m <= N; m = m < 20 ? m + 1 : m * 3 + 1 > N && m < N ? N : m * 3 + 1) {
            uint32_t arg = 0; int64_t l = v5_text_pack(z, 2 * N + 100, a, m, &arg);
            CHECKF(l > 4 && v5o_text(z + 4, (uint64_t)l - 4, arg, o, m) == 0 && !memcmp(a, o, m), "kind %d, %llu bytes", kind, (unsigned long long)m);
            CHECK(v5o_text(z + 4, (uint64_t)l - 5, arg, o, m) != 0, "a cut stream is refused");
            z[l] = 0; CHECK(v5o_text(z + 4, (uint64_t)l - 3, arg, o, m) != 0, "a longer stream is refused");
        }
    }
    CHECK(v5_text_pack(z, 40, a, N, &(uint32_t){0}) == -1 || a[0] == 0, "no room");
    /* in a file only when the asked read speed pays for it */
    size_t n = 0; uint64_t ends[60];
    for (int r = 0; r < 60; r++) { for (int k = 0; k < 160 && n + 10 < N; k++) { const char *x = words[rng() % 16]; memcpy(a + n, x, strlen(x)); n += strlen(x); } ends[r] = n; }
    char p[512], q[512], e[512] = ""; tpath(p, sizeof p, "slowtext.vcol"); tpath(q, sizeof q, "fasttext.vcol");
    W5In c; c = mk_text("t", a, ends, 60, NULL);
    W5Write w; w5_write_defaults(&w); w.optimize = 1; w.vocabulary = 0;
    CHECKF(w5_write(q, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    w.read_speed = 0.0001;
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    if (getenv("VCOL_SIZES")) fprintf(stderr, "text %llu: slow %lld, other %lld\n", (unsigned long long)n, (long long)oh_size(p), (long long)oh_size(q));
    CHECKF(oh_size(p) < oh_size(q), "slow model %lld, others %lld", (long long)oh_size(p), (long long)oh_size(q));
    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e); W5Val v = {0};
    CHECKF(r && w5r_values(r, 0, 0, 60, &v, e, sizeof e) == 0 && v.ends[59] == n && !memcmp(v.bytes, a, n), "read: %s", e);
    w5v_free(&v); w5r_close(r);
    free(a); free(z); free(o);
}
/* JPEG files come back byte for byte: stored as they are at every setting, and with the option lepton as Lepton files, also after a change, a fold and an append */
static void jpeg_files_as(int pack) {
    enum { N = 60 };
    char p[512], q[512], e[512] = ""; tpath(p, sizeof p, "jpegs.vcol"); tpath(q, sizeof q, "jpegs_fast.vcol");
    uint8_t *b = (uint8_t *)malloc(N * 4000 + sizeof jpg_photo), valid[N]; uint64_t ends[N], at = 0;
    for (int i = 0; i < N; i++) {
        valid[i] = i % 11 != 10;
        if (valid[i]) {
            const uint8_t *x = jpg_samples[i % 5].p; uint64_t n = jpg_samples[i % 5].n;      /* the small ones share their headers: with them alone the column stays plain */
            if (i == 2) { x = jpg_photo; n = sizeof jpg_photo; }
            if (i % 13 == 5 || (i > 14 && i % 5 != 3)) { memcpy(b + at, "J\001 is no picture", 16); at += 16; }
            else if (i % 13 == 7) { memcpy(b + at, x, n / 2); at += n / 2; }
            else { memcpy(b + at, x, n); at += n; if (i % 4 == 1) b[at++] = (uint8_t)i; }
        }
        ends[i] = at;
    }
    W5In c = {0}; c.kind = W5I_FILES; c.name = (const uint8_t *)"img"; c.name_len = 3; c.rows = N; c.valid = valid; c.bytes = b; c.ends = ends; c.arr.code = 0xE1;
    W5Write w; w5_write_defaults(&w); w.lepton = pack;
    CHECKF(w5_write(q, &c, 1, &w, e, sizeof e) == 0 && file_has(q, "vcol.jpeg") == 0 && file_has(q, "vcol.lepton") == pack, "write: %s", e);
    w.optimize = 1;
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0 && file_has(p, "vcol.jpeg") == 0 && file_has(p, "vcol.lepton") == pack, "write: %s", e);
    w.lepton = 0;                                                    /* the file itself says from now on that it goes on like that */
    W5R *r = w5r_open(q, 0, 0, 1, e, sizeof e); W5Val v = {0};
    CHECKF(r && (w5r_values(r, 0, 0, N, &v, e, sizeof e) == 0) == !pack, "profile 1 reads plain files and no others: %s", e); w5v_free(&v);
    w5r_close(r);
    uint64_t g, row = 3; w.versioned = 1;
    W5In u = c; u.rows = 1; u.valid = NULL; u.bytes = jpg_samples[0].p; uint64_t one = jpg_samples[0].n; u.ends = &one;
    CHECKF(w5_update_rows(p, &row, 1, &u, 1, &w, e, sizeof e) == 0, "update: %s", e);
    w.versioned = 0;
    for (int step = 0; step < 3; step++) {                               /* a waiting change; folded; with rows appended */
        if (step == 1) CHECKF(w5_compact(p, &w, e, sizeof e) == 0 && file_has(p, "vcol.lepton") == pack, "fold: %s", e);
        if (step == 2) CHECKF(w5_append(p, &c, 1, &w, &g, e, sizeof e) == 0, "append: %s", e);
        for (uint64_t ver = 0; ver < 2; ver++) {
            W5Many *s = w5set_open_at(p, 2, ver, e, sizeof e);
            uint64_t all = step == 2 && !ver ? 2 * N : N;
            CHECKF(s && w5set_rows(s) == all && w5set_values(s, 0, 0, all, &v, e, sizeof e) == 0, "read: %s", e);
            for (uint64_t k = 0; k < all; k++) {
                uint64_t i = k % N, a = i ? ends[i - 1] : 0, len = ends[i] - a, va = k ? v.ends[k - 1] : 0; const uint8_t *x = b + a;
                if (k == 3 && !ver) { x = u.bytes; len = one; }
                CHECKF((!v.valid || v.valid[k]) == valid[i] && v.ends[k] - va == len && !memcmp(v.bytes + va, x, len) && v.formats[k] == (valid[i] ? w5_format_of(x, len) : 0), "step %d version %d row %d", step, (int)ver, (int)k);
            }
            w5v_free(&v);
            for (uint64_t k = 0; k < N; k += 7) { CHECKF(w5set_values(s, 0, k, 1, &v, e, sizeof e) == 0 && v.ends[0] == (k == 3 ? one : ends[k] - (k ? ends[k - 1] : 0)), "row %d: %s", (int)k, e); w5v_free(&v); }
            w5set_close(s);
        }
    }
    free(b);
}
static void test_jpeg_files(void) {
    char e[512] = "";
    jpeg_files_as(0);
    CHECK(((w5_capabilities() & W5_CAP_JPEG) != 0) == vcol_lepton_here(), "what the library says it can do");
    if (!vcol_lepton_here()) return;
    jpeg_files_as(1);
    int some = 0;
    for (int k = 0; k < 5; k++) {
        const uint8_t *x = jpg_samples[k].p; const uint64_t n = jpg_samples[k].n;
        uint8_t *z = NULL, *back = (uint8_t *)malloc((size_t)n + 1); uint64_t size = 0; const int64_t m = w5_lepton_pack(x, n, &z);
        if (m > 0) {
            some++;
            CHECK((uint64_t)m < n && w5_lepton_is(z, (uint64_t)m) && w5_lepton_size(z, (uint64_t)m, &size) == 0 && size == n, "size");
            CHECK(w5_lepton_unpack(z, (uint64_t)m, back, n) == 0 && !memcmp(back, x, (size_t)n), "the same file");
            CHECK(w5_lepton_unpack(z, (uint64_t)m, back, n - 1) != 0 && w5_lepton_unpack(z, (uint64_t)m / 2, back, n) != 0 && w5_lepton_unpack(z, 27, back, n) != 0, "another size, half of it, only the start");
            for (int64_t at = 0; at < m; at += 1 + m / 40) { z[at] ^= 0x55; w5_lepton_unpack(z, (uint64_t)m, back, n); z[at] ^= 0x55; }       /* damaged: any answer, but no crash */
        }
        free(z); free(back);
    }
    CHECK(some > 0, "some are packed");
    char p[512]; tpath(p, sizeof p, "jpeg_safe.vcol"); W5Write w; w5_write_defaults(&w); w.safe = w.lepton = 1; int64_t one = 1; W5In c = mk_num("a", 'i', 8, &one, 1, NULL);
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) != 0 && strstr(e, "lepton"), "a safe file with lepton: %s", e);
}
/* ---- streams: every kind of column pushed in batches of any size, read back against the model */
static int st_same(const W5Val *a, uint64_t ra, const W5Val *b, uint64_t rb) {
    WJBuf x = {0}, y = {0}; cell_text(a, ra, &x); cell_text(b, rb, &y);
    int ok = x.n == y.n && (!x.n || !memcmp(x.p, y.p, x.n)); free(x.p); free(y.p); return ok;
}
static int st_check(const char *p, MTab *t, int own_ids) {
    char e[512] = "", ref[600]; snprintf(ref, sizeof ref, "%s.ref", p);
    W5Many *s = w5set_open(p, 2, e, sizeof e);
    if (!s) { fprintf(stderr, "open: %s\n", e); return -1; }
    if (own_ids && w5set_rows(s) == (uint64_t)t->n) { uint64_t *id = (uint64_t *)malloc((size_t)t->n * 8 + 8); w5set_row_ids(s, 0, (uint64_t)t->n, id, e, sizeof e); for (int i = 0; i < t->n; i++) t->r[i].id = id[i]; free(id); }
    int rc = mt_check(s, t, ref);
    w5set_close(s); remove(ref);
    return rc;
}
static MTab st_table(int n, int nk) {
    MTab t; memset(&t, 0, sizeof t); t.nc = 1 + nk; t.n = n; t.r = (MRow *)calloc((size_t)n + 1, sizeof *t.r);
    strcpy(t.col[0].name, "k"); t.col[0].kind = MK_INT;
    static const int order[MK_KINDS] = {MK_INT, MK_FLOAT, MK_TEXT, MK_LABEL, MK_BOOL, MK_DATE, MK_DEC, MK_VEC, MK_VARR, MK_DOC, MK_FILE};
    for (int c = 0; c < nk; c++) { sprintf(t.col[c + 1].name, "c%d", c); t.col[c + 1].kind = order[c]; }
    for (int i = 0; i < n; i++) { t.r[i].id = (uint64_t)i; t.r[i].v[0] = i; for (int c = 1; c < t.nc; c++) t.r[i].v[c] = mc_new(t.col[c].kind); }
    return t;
}
static void st_push(W5StreamWriter *w, const MTab *t, int from, int to, int most, char *e, size_t en) {
    while (from < to) { int n = (int)(rng() % (unsigned)(most + 1)); if (n > to - from) n = to - from; MIn m = {0}; mi_rows(&m, t, from, n); CHECKF(w5sw_push(w, m.in, (uint32_t)m.n, e, en) == 0, "push: %s", e); mi_free(&m); from += n; }
}
static void st_scan(const char *p, uint64_t bytes, int filter) {
    char e[512] = ""; W5Many *s = w5set_open(p, 2, e, sizeof e), *q = w5set_open(p, 2, e, sizeof e);
    uint32_t cols[24], nc = 0, all = w5set_ncols(s);
    for (uint32_t c = 0; c < all; c++) if (rng() % 3 || !nc) cols[nc++] = c;
    uint64_t total = w5set_rows(s), a = rng() % (total / 2), n = 1 + rng() % (total - a), *want = NULL, nw = 0, *hit = (uint64_t *)malloc(total * 8 + 8), nh = 0;
    char lo[32]; sprintf(lo, "%d", (int)(rng() % 4000));
    W5Pred pr[2] = {{.col = 0, .op = W5_OP_GE, .val = (uint8_t *)lo, .val_len = strlen(lo)}, {.col = 3, .op = W5_OP_IS_NOT_NULL}};
    W5ScanOpt o = {.cols = cols, .nc = nc, .start = a, .count = n, .batch_rows = 1 + rng() % 200, .batch_bytes = bytes, .preds = pr, .npreds = filter ? 2 : 0, .match_any = filter == 2};
    if (filter) { CHECKF(w5set_filter(q, pr, 2, filter == 1, &want, &nw, e, sizeof e) == 0, "%s", e); for (uint64_t k = 0; k < nw; k++) if (want[k] >= a && want[k] < a + n) hit[nh++] = want[k]; }
    else for (uint64_t k = 0; k < n; k++) hit[nh++] = a + k;
    W5Scan *sc = w5scan_open_opt(s, &o, e, sizeof e); CHECKF(sc != NULL, "scan: %s", e);
    W5Val *full = (W5Val *)calloc(nc, sizeof *full), *v = (W5Val *)calloc(nc, sizeof *v); uint64_t ids[256], at = 0, got; int rc, jumped = 0;
    CHECKF(w5set_take(q, cols, nc, hit, nh, full, e, sizeof e) == 0, "take: %s", e);
    while ((rc = w5scan_next(sc, v, &got, e, sizeof e)) == 1) {
        CHECK(got && got <= o.batch_rows && w5scan_rows(sc, NULL) == got && w5scan_rows(sc, ids) == got, "batch size");
        uint64_t size = 0;
        for (uint32_t c = 0; c < nc; c++) {
            if (v[c].kind == W5V_BYTES) size += v[c].ends[got - 1];
            for (uint64_t r = 0; r < got; r++) CHECKF(at + r < nh && ids[r] == hit[at + r] && st_same(&v[c], r, &full[c], at + r), "scan column %d row %d", (int)cols[c], (int)(at + r));
            w5v_free(&v[c]);
        }
        CHECKF(!bytes || got == 1 || size <= bytes, "%d bytes of texts in a batch of at most %d", (int)size, (int)bytes);
        at += got;
        if (!jumped && rng() % 4 == 0 && nh) { uint64_t to = rng() % nh; jumped = 1; w5scan_seek(sc, hit[to]); at = to; }
    }
    CHECKF(rc == 0 && at == nh, "scan ended at %d of %d: %s", (int)at, (int)nh, e);
    for (uint32_t c = 0; c < nc; c++) w5v_free(&full[c]);
    free(full); free(v); free(hit); free(want); w5scan_close(sc); w5set_close(s); w5set_close(q);
}
static void test_streams_model(void) {
    enum { N = 700 };
    char p[512], q[512], e[512] = ""; tpath(p, sizeof p, "st.vcol"); tpath(q, sizeof q, "st2.vcol");
    for (int round = 0; round < 3; round++) {
        g_seed = (unsigned long long)round; g_step = 0;
        MTab t = st_table(N, MK_KINDS);
        W5Write w; w5_write_defaults(&w); uint64_t total = 0, wait = 0;
        FILE *f = fopen(p, "wb"); fputs("something else", f); fclose(f);
        W5StreamOpt o = {.mode = W5SW_NEW, .batch_rows = 40 + rng() % 250, .batch_bytes = round == 1 ? 9000 : 0};      /* less than are written before the end, so that some went out */
        W5StreamWriter *sw = w5sw_open_opt(p, &w, &o, e, sizeof e); CHECKF(sw != NULL, "%s", e);
        t.n = N / 2; st_push(sw, &t, 0, N / 2, 60, e, sizeof e);
        CHECK(w5sw_rows(sw, &wait) == N / 2 && wait < N / 2 && file_has(p, "something else") == 1 && oh_size(p) == 14, "nothing is seen before the end");
        CHECKF(w5sw_finish(sw, &total, e, sizeof e) == 0 && total == N / 2, "finish: %s", e);
        CHECK(st_check(p, &t, 0) == 0, "new"); g_step++;
        o.mode = W5SW_APPEND; w.versioned = round == 2;
        sw = w5sw_open_opt(p, &w, &o, e, sizeof e); t.n = N; st_push(sw, &t, N / 2, N, 60, e, sizeof e);
        CHECKF(w5sw_finish(sw, &total, e, sizeof e) == 0 && total == N - N / 2, "append: %s", e);
        CHECK(st_check(p, &t, 0) == 0, "append"); g_step++;
        o.mode = W5SW_UPDATE; sw = w5sw_open_opt(p, &w, &o, e, sizeof e);
        for (int k = 0; k < 25; k++) {                                   /* some columns of rows in any order, some rows again and again */
            uint64_t ids[8]; int n = 1 + (int)(rng() % 8), v[8]; MIn m = {0};
            for (int i = 0; i < n; i++) { again: ids[i] = rng() % (k % 2 ? N : 20); for (int j = 0; j < i; j++) if (ids[j] == ids[i]) goto again; }
            for (int c = 1; c < t.nc; c++) if (c == 1 + k / 5 || (k / 5 == 2 && c > 5)) { for (int i = 0; i < n; i++) v[i] = t.r[ids[i]].v[c] = mc_new(t.col[c].kind); mi_col(&m, &t.col[c], v, n); }
            CHECKF(w5sw_push_rows(sw, ids, (uint64_t)n, m.in, (uint32_t)m.n, e, sizeof e) == 0, "update: %s", e); mi_free(&m);
        }
        CHECKF(w5sw_finish(sw, NULL, e, sizeof e) == 0, "update: %s", e);
        CHECK(st_check(p, &t, 0) == 0, "update"); g_step++;
        o.mode = W5SW_UPSERT; o.key = "k"; sw = w5sw_open_opt(p, &w, &o, e, sizeof e);
        for (int k = 0; k < 20; k++) {
            MTab u = t; MRow r[6]; int n = 1 + (int)(rng() % 6); u.r = r; u.n = n;
            for (int i = 0; i < n; i++) { memset(&r[i], 0, sizeof r[i]); r[i].v[0] = (int)(rng() % 6) * 6 + i + (k % 3 ? N - 20 : 0); for (int c = 1; c < t.nc; c++) r[i].v[c] = mc_new(t.col[c].kind); }
            MIn m = {0}; mi_rows(&m, &u, 0, n); CHECKF(w5sw_push(sw, m.in, (uint32_t)m.n, e, sizeof e) == 0, "upsert: %s", e); mi_free(&m);
            t.r = (MRow *)realloc(t.r, (size_t)(t.n + n + 1) * sizeof *t.r); int to = 0;
            for (int i = 0; i < t.n; i++) { int gone = 0; for (int j = 0; j < n; j++) gone |= r[j].v[0] == t.r[i].v[0]; if (!gone) t.r[to++] = t.r[i]; }
            for (int j = 0; j < n; j++) t.r[to++] = r[j];
            t.n = to;
        }
        CHECKF(w5sw_finish(sw, NULL, e, sizeof e) == 0, "upsert: %s", e);
        CHECK(st_check(p, &t, 1) == 0, "upsert"); g_step++;
        o.mode = W5SW_DELETE; sw = w5sw_open_opt(p, &w, &o, e, sizeof e); uint8_t gone[N + 200] = {0}; uint64_t ng = 0; int to = 0;
        for (int k = 0; k < 10; k++) { uint64_t ids[9]; for (int i = 0; i < 9; i++) { ids[i] = rng() % (uint64_t)t.n; ng += !gone[ids[i]]; gone[ids[i]] = 1; } CHECKF(w5sw_push_rows(sw, ids, 9, NULL, 0, e, sizeof e) == 0, "delete: %s", e); }
        CHECKF(w5sw_finish(sw, &total, e, sizeof e) == 0 && total == ng, "delete: %s", e);
        for (int i = 0; i < t.n; i++) if (!gone[i]) t.r[to++] = t.r[i];
        t.n = to;
        CHECK(st_check(p, &t, 1) == 0, "delete"); g_step++;
        for (int k = 0; k < 12; k++) st_scan(p, k % 3 == 0 ? 0 : k % 3 == 1 ? 700 : 20000, k % 4 == 3 ? 1 + k % 8 / 4 : 0);
        /* a filtered copy straight from one table into another */
        W5Many *s = w5set_open(p, 2, e, sizeof e); W5Pred pr = {.col = 0, .op = W5_OP_LT, .val = (const uint8_t *)"9000", .val_len = 4};
        W5ScanOpt so = {.preds = &pr, .npreds = 1, .batch_rows = 90}; W5Scan *sc = w5scan_open_opt(s, &so, e, sizeof e);
        o.mode = W5SW_NEW; o.key = NULL; w.versioned = 0; sw = w5sw_open_opt(q, &w, &o, e, sizeof e);
        CHECKF(w5sw_push_scan(sw, sc, e, sizeof e) == 0 && w5sw_finish(sw, NULL, e, sizeof e) == 0, "copy: %s", e);
        w5scan_close(sc); w5set_close(s);
        MTab u = mt_copy(&t); to = 0; for (int i = 0; i < u.n; i++) if (u.r[i].v[0] * 37 - 1000 < 9000) u.r[to++] = u.r[i];
        u.n = to; CHECK(to > 0 && to < t.n && st_check(q, &u, 1) == 0, "filtered copy"); g_step++;
        free(u.r); free(t.r);
    }
}
/* many operations in one call against the same operations done one by one on a model */
static void test_many_changes(void) {
    enum { N = 400, OPS = 9 };
    char p[512], e[512] = ""; tpath(p, sizeof p, "ap.vcol");
    for (int round = 0; round < 3; round++) {
        g_seed = (unsigned long long)round; g_step = 0;
        MTab t = st_table(N, MK_KINDS); MIn first = {0}; mi_rows(&first, &t, 0, N);
        W5Write w; w5_write_defaults(&w); w.versioned = round == 1; remove(p);
        CHECKF(w5_write(p, first.in, (uint32_t)first.n, &w, e, sizeof e) == 0, "%s", e); mi_free(&first);
        for (int step = 0; step < 12; step++) {
            W5Op op[OPS]; memset(op, 0, sizeof op); MIn m[OPS]; memset(m, 0, sizeof m); uint64_t ids[OPS][12]; int n0 = t.n, nops = 1 + (int)(rng() % OPS), ups = (int)(rng() % 3);
            uint8_t *gone = (uint8_t *)calloc((size_t)n0 + 200, 1), *dead = (uint8_t *)calloc((size_t)n0 + 200, 1);      /* gone: from the old table; dead: a new row an upsert replaced */
            t.r = (MRow *)realloc(t.r, (size_t)(n0 + 200) * sizeof *t.r);
            for (int k = 0; k < nops; k++) {
                int kind = (int)(rng() % 4), n = 1 + (int)(rng() % 9);
                if (kind == 3 && !ups) kind = 0;
                if (kind == 1) {                                         /* columns of old rows, some of them more than once */
                    int v[12]; for (int i = 0; i < n; i++) ids[k][i] = rng() % (uint64_t)(rng() % 2 ? n0 : 12);
                    int which = (int)(rng() % 4);
                    for (int c = 1; c < t.nc; c++) if (which == 0 ? c == 3 : which == 1 ? c < 4 : which == 2 ? c % 2 : 1) {
                        for (int i = 0; i < n; i++) t.r[ids[k][i]].v[c] = v[i] = mc_new(t.col[c].kind);
                        mi_col(&m[k], &t.col[c], v, n);
                    }
                    op[k] = (W5Op){.op = W5OP_UPDATE, .rows = ids[k], .nrows = (uint64_t)n, .in = m[k].in, .ncols = (uint32_t)m[k].n};
                } else if (kind == 2) {
                    for (int i = 0; i < n; i++) { ids[k][i] = rng() % (uint64_t)n0; gone[ids[k][i]] = 1; }
                    op[k] = (W5Op){.op = W5OP_DELETE, .rows = ids[k], .nrows = (uint64_t)n};
                } else {
                    MTab u = t; u.r = t.r + t.n; u.n = n;
                    for (int i = 0; i < n; i++) {
                        MRow *r = &u.r[i]; memset(r, 0, sizeof *r);
                        r->v[0] = kind == 3 || rng() % 2 ? (int)(rng() % 40) : 5000 + (int)(rng() % 30); for (int c = 1; c < t.nc; c++) r->v[c] = mc_new(t.col[c].kind);
                        for (int j = 0; kind == 3 && j < t.n + i; j++) if (t.r[j].v[0] == r->v[0]) { if (j < n0) gone[j] = 1; else dead[j] = 1; }
                    }
                    mi_rows(&m[k], &u, 0, n);
                    op[k] = (W5Op){.op = kind == 3 ? W5OP_UPSERT : W5OP_APPEND, .in = m[k].in, .ncols = (uint32_t)m[k].n, .key = kind == 3 ? "k" : NULL};
                    t.n += n;
                }
            }
            W5VersionInfo *vi = NULL; uint32_t v0 = 0, v1 = 0; CHECK(w5_versions(p, &vi, &v0, e, sizeof e) == 0, e); w5_versions_free(vi, v0); vi = NULL;
            CHECKF(w5_apply(p, op, (uint32_t)nops, &w, e, sizeof e) == 0, "apply: %s", e);
            CHECK(w5_versions(p, &vi, &v1, e, sizeof e) == 0, e); w5_versions_free(vi, v1); CHECKF(v1 - v0 <= (uint32_t)w.versioned, "%d new versions", (int)(v1 - v0));
            int to = 0; for (int i = 0; i < t.n; i++) if (!gone[i] && !dead[i]) t.r[to++] = t.r[i];
            t.n = to; for (int k = 0; k < nops; k++) mi_free(&m[k]);
            free(gone); free(dead);
            CHECK(st_check(p, &t, 1) == 0, "many changes"); g_step++;
        }
        /* a refused call changes nothing */
        uint64_t far = 1u << 30, r0 = 0; W5Op bad[2] = {{.op = W5OP_DELETE, .rows = &r0, .nrows = 1}, {.op = W5OP_DELETE, .rows = &far, .nrows = 1}}; int64_t size = oh_size(p);
        CHECK(w5_apply(p, bad, 2, &w, e, sizeof e) != 0 && oh_size(p) == size && st_check(p, &t, 1) == 0, "refused as a whole");
        CHECK(w5_apply(p, NULL, 0, &w, e, sizeof e) == 0 && oh_size(p) == size, "nothing to do");
        /* ranges, picked rows and keys against plain reads */
        W5Many *s = w5set_open(p, 2, e, sizeof e); uint64_t rows = w5set_rows(s); uint32_t cols[MK_KINDS + 1]; for (int c = 0; c < t.nc; c++) cols[c] = (uint32_t)c;
        for (int k = 0; k < 20; k++) {
            W5Range g[30]; uint64_t ng = k ? rng() % 30 : 0, all = 0, *id = (uint64_t *)malloc(rows * 30 * 8 + 8); W5Val a[MK_KINDS + 1], b[MK_KINDS + 1];
            for (uint64_t q = 0; q < ng; q++) { g[q].start = rng() % (rows + 1); g[q].count = rng() % (rows - g[q].start + 1) % (q % 3 ? 4 : 60); for (uint64_t z = 0; z < g[q].count; z++) id[all++] = g[q].start + z; }
            CHECKF(w5set_read_ranges(s, cols, (uint32_t)t.nc, g, ng, k % 3, a, e, sizeof e) == 0 && w5set_take(s, cols, (uint32_t)t.nc, id, all, b, e, sizeof e) == 0, "ranges: %s", e);
            WJBuf x = {0}, y = {0};
            for (int c = 0; c < t.nc; c++) {
                CHECK(a[c].rows == all && b[c].rows == all, "rows of ranges");
                for (uint64_t r = 0; r < all; r += 1 + rng() % 5) {
                    W5Val one; CHECKF(w5set_values(s, cols[c], id[r], 1, &one, e, sizeof e) == 0, "%s", e); x.n = y.n = 0;
                    w5v_json(&a[c], r, 0, &x); w5v_json(&one, 0, 0, &y); CHECKF(x.n == y.n && !memcmp(x.p, y.p, x.n), "range, column %d row %d", c, (int)id[r]);
                    x.n = 0; w5v_json(&b[c], r, 0, &x); CHECKF(x.n == y.n && !memcmp(x.p, y.p, x.n), "take, column %d row %d", c, (int)id[r]); w5v_free(&one);
                }
                w5v_free(&a[c]); w5v_free(&b[c]);
            }
            free(x.p); free(y.p); free(id);
        }
        W5Range out[2] = {{0, 1}, {rows, 1}}; W5Val v; CHECK(w5set_read_ranges(s, cols, 1, out, 2, 0, &v, e, sizeof e) == -1, "a range past the end");
        MTab u = t; MRow kr[60]; memset(kr, 0, sizeof kr); u.r = kr; u.n = 60; for (int i = 0; i < 60; i++) kr[i].v[0] = i % 7 == 6 ? 77777 : t.r[rng() % (uint64_t)t.n].v[0];
        MIn mk = {0}; mi_rows(&mk, &u, 0, 60); uint8_t some[60]; for (int i = 0; i < 60; i++) some[i] = i % 11 != 3; mk.in[0].valid = some;
        uint64_t *hit = NULL, ends[60], at = 0; CHECKF(w5set_find_many(s, 0, &mk.in[0], &hit, ends, e, sizeof e) == 0, "%s", e);
        for (int i = 0; i < 60; i++) { for (int r = 0; r < t.n && some[i]; r++) if (t.r[r].v[0] == kr[i].v[0]) { CHECKF(at < ends[i] && hit[at] == (uint64_t)r, "key %d", i); at++; } CHECKF(at == ends[i], "rows of key %d", i); }
        free(hit); mi_free(&mk); w5set_close(s); free(t.r);
    }
}
/* a table read by several threads while it is changed and replaced: every batch comes from the state that was opened */
static void test_reading_beside_writers(void) {
    enum { N = 60000, C = 12 };
    char p[512], e[512] = "", names[C][16]; tpath(p, sizeof p, "tw.vcol"); int64_t *x = (int64_t *)malloc(N * 8), *y = (int64_t *)malloc(N * 8); W5In a[C], b[C];
    for (int i = 0; i < N; i++) { x[i] = i * 3; y[i] = -1 - i; }
    for (int c = 0; c < C; c++) { snprintf(names[c], 16, "c%d", c); a[c] = mk_num(names[c], 'i', 8, x, N, NULL); b[c] = mk_num(names[c], 'i', 8, y, N, NULL); }
    W5Write w; w5_write_defaults(&w); CHECKF(w5_write(p, a, C, &w, e, sizeof e) == 0, "%s", e);
    for (int k = 0; k < 2; k++) {
        W5Many *s = w5set_open(p, 2, e, sizeof e); uint64_t n, at = 0, rows = w5set_rows(s); W5ScanOpt o = {.batch_rows = 20000, .threads = 6}; W5Scan *sc = w5scan_open_opt(s, &o, e, sizeof e); W5Val v[C]; int more;
        while ((more = w5scan_next(sc, v, &n, e, sizeof e)) == 1) {
            for (int c = 0; c < C; c++) { for (uint64_t r = 0; r < n; r++) CHECKF(((int64_t *)(void *)v[c].data)[r] == (at + r < N ? x[at + r] : y[at + r - N]), "round %d column %d row %d", k, c, (int)(at + r)); w5v_free(&v[c]); }
            if (!at && !k) CHECKF(w5_append(p, b, C, &w, NULL, e, sizeof e) == 0, "%s", e);      /* the same file, a newer state */
            if (!at && k) CHECKF(w5_write(p, b, C, &w, e, sizeof e) == 0, "%s", e);              /* another file under the name */
            at += n;
        }
        CHECKF(more == 0 && at == rows && rows == (uint64_t)N * (uint64_t)(k + 1), "%s", e); w5scan_close(sc); w5set_close(s);
    }
    free(x); free(y);
}
/* batches that are read ahead: the same rows, sizes and errors as with one thread; jumps, an early end, another use of the table in between, a child process */
/* the sums of CRC-32 against the definition, for every length that a fast version treats in its own way */
static uint32_t crc_slow(uint32_t c, const uint8_t *p, size_t n) {
    for (c = ~c; n--; p++) { c ^= *p; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return ~c;
}
static void test_crc(void) {
    static uint8_t b[70000];
    uint64_t x = 7;
    for (size_t i = 0; i < sizeof b; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; b[i] = (uint8_t)(x >> 20); }
    for (size_t n = 0; n < 1200; n++) { const size_t at = n * 7 % 61; const uint32_t c = (uint32_t)(n * 2654435761u); CHECK(v5_crc(c, b + at, n) == crc_slow(c, b + at, n), "a sum of CRC-32"); }
    for (size_t n = 60000; n < 60040; n++) CHECK(v5_crc(v5_crc(0, b, 5000), b + 5000, n) == crc_slow(0, b, 5000 + n), "a sum in two parts");
    CHECK(v5_crc(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u, "the known sum");
}
static void test_read_ahead(void) {
    enum { N = 400000 };
    char p[512], e[512] = ""; tpath(p, sizeof p, "ahead.vcol"); int64_t *x = (int64_t *)malloc(N * 8); uint64_t *te = (uint64_t *)malloc(N * 8), tn = 0; uint8_t *tb = (uint8_t *)malloc(N * 24ull), *ok = (uint8_t *)malloc(N);
    for (int i = 0; i < N; i++) { x[i] = (int64_t)(rng() >> 20); ok[i] = rng() % 9 != 0; tn += (uint64_t)snprintf((char *)tb + tn, 24, "t%llu", (unsigned long long)(rng() % 100000000)); te[i] = tn; }
    W5In in[2] = {mk_num("x", 'i', 8, x, N, ok), {.name = (const uint8_t *)"t", .name_len = 1, .kind = W5I_TEXT, .bytes = tb, .ends = te, .rows = N}}; W5Write w; w5_write_defaults(&w); CHECKF(w5_write(p, in, 2, &w, e, sizeof e) == 0, "%s", e);
    for (int k = 0; k < 12; k++) {
        W5Many *s[2]; W5Scan *sc[2];
        W5ScanOpt o = {.batch_rows = k % 3 == 2 ? 0 : 50000 + rng() % 30000, .batch_bytes = k % 3 == 1 ? 700000 : 0, .start = k % 4 == 3 ? 12345 : 0, .count = k % 4 == 3 ? 300000 : 0};
        for (int z = 0; z < 2; z++) { o.threads = z ? 2 + k % 7 : 1; CHECKF((s[z] = w5set_open(p, 2, e, sizeof e)) && (sc[z] = w5scan_open_opt(s[z], &o, e, sizeof e)), "%s", e); }
        for (int turn = 0;; turn++) {
            W5Val a[2], b[2], one; uint64_t n, m; int r = w5scan_next(sc[0], a, &n, e, sizeof e), q = w5scan_next(sc[1], b, &m, e, sizeof e);
            CHECKF(r == q && n == m && r >= 0, "round %d batch %d: %d rows, not %d: %s", k, turn, (int)m, (int)n, e); if (!r) break;
            CHECK(!memcmp(a[0].data, b[0].data, n * 8) && !memcmp(a[0].valid, b[0].valid, n) && a[1].ends[n - 1] == b[1].ends[n - 1] && !memcmp(a[1].bytes, b[1].bytes, a[1].ends[n - 1]) && !memcmp(a[1].ends, b[1].ends, n * 8), "the values of a batch");
            uint64_t *i0 = (uint64_t *)malloc(n * 8), *i1 = (uint64_t *)malloc(n * 8); CHECK(w5scan_rows(sc[0], i0) == n && w5scan_rows(sc[1], i1) == n && !memcmp(i0, i1, n * 8), "the numbers of the rows"); free(i0); free(i1);
            uint64_t at = rng() % N; CHECKF(!w5set_values(s[1], 0, at, 1, &one, e, sizeof e) && (!ok[at] || !memcmp(one.data, &x[at], 8)), "the table beside its scan: %s", e); w5v_free(&one);
            for (int c = 0; c < 2; c++) { w5v_free(&a[c]); w5v_free(&b[c]); }
            if (turn == 3 && k % 3 != 1) { uint64_t to = rng() % N; w5scan_seek(sc[0], to); w5scan_seek(sc[1], to); }
            if (turn == 5 && k % 5 == 4) break;                      /* the end comes while the next batch is under way */
        }
        for (int z = 0; z < 2; z++) { w5scan_close(sc[z]); w5set_close(s[z]); }
    }
#ifndef _WIN32
    { /* a child: the thread that reads ahead is not in it */
        W5Many *s = w5set_open(p, 2, e, sizeof e); W5ScanOpt o = {.batch_rows = 40000, .threads = 4}; W5Scan *sc = w5scan_open_opt(s, &o, e, sizeof e); W5Val v[2]; uint64_t n, at = 0; int good = 1, st = 0;
        for (int k = 0; k < 4; k++) { CHECK(w5scan_next(sc, v, &n, e, sizeof e) == 1, "next"); at += n; w5v_free(&v[0]); w5v_free(&v[1]); }
        pid_t c = fork(); if (!c) alarm(60);
        while (w5scan_next(sc, v, &n, e, sizeof e) == 1) { for (uint64_t r = 0; r < n; r++) good &= !ok[at + r] || ((int64_t *)(void *)v[0].data)[r] == x[at + r]; at += n; w5v_free(&v[0]); w5v_free(&v[1]); }
        good &= at == N;
        if (!c) { w5scan_close(sc); w5set_close(s); _exit(good ? 0 : 1); }
        w5scan_close(sc); w5set_close(s); CHECK(waitpid(c, &st, 0) == c && st == 0 && good, "a scan that goes on in a parent and its child");
    }
#endif
    { /* damage in the middle: the batches before it come, then the error, every time */
        FILE *f = fopen(p, "r+b"); fseek(f, 0, SEEK_END); long size = ftell(f); uint8_t z[64]; memset(z, 0x5A, sizeof z); fseek(f, size / 4, SEEK_SET); fwrite(z, 1, sizeof z, f); fclose(f);
        int got[2] = {0, 0}, end[2]; char why[2][512] = {"", ""};
        for (int q = 0; q < 2; q++) { W5Many *s = w5set_open(p, 2, e, sizeof e); if (!s) { end[q] = -2; continue; } W5ScanOpt o = {.batch_rows = 40000, .threads = q ? 4 : 1}; W5Scan *sc = w5scan_open_opt(s, &o, e, sizeof e); W5Val v[2]; uint64_t n; while ((end[q] = w5scan_next(sc, v, &n, why[q], 512)) == 1) { got[q]++; w5v_free(&v[0]); w5v_free(&v[1]); } w5scan_close(sc); w5set_close(s); }
        CHECKF(end[0] < 0 && end[0] == end[1] && got[0] == got[1] && !strcmp(why[0], why[1]), "damage: %d batches and '%s', with threads %d and '%s'", got[0], why[0], got[1], why[1]);
    }
    free(x); free(te); free(tb); free(ok);
}
/* a new table in many batches, written behind: the same bytes as with one thread; what is wrong is said by the end, and an end before the end leaves nothing */
/* two files made of the same data: everything is the same but the counter in the uid and the digest over it */
static int twin_files(uint8_t *f, uint8_t *g, size_t n) {
    if (n < VCOL_HDR_BLOCK || !memcmp(f + VCOL_OFF_UID + 32, g + VCOL_OFF_UID + 32, 32)) return 0;
    memcpy(g + VCOL_OFF_UID + 32, f + VCOL_OFF_UID + 32, 32); memcpy(g + VCOL_OFF_HDR_SHA, f + VCOL_OFF_HDR_SHA, 32);
    return !memcmp(f, g, n);
}
static uint8_t *whole_file(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); *n = 0; if (!f) return NULL; fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); uint8_t *b = (uint8_t *)malloc(*n + 1); if (fread(b, 1, *n, f) != *n) *n = 0; fclose(f); return b; }
static void test_write_behind(void) {
    enum { N = 600000, M = 7000 };
    char p[2][512], e[512] = ""; int64_t *x = (int64_t *)malloc(N * 8); uint64_t *te = (uint64_t *)malloc(M * 8); uint8_t *tb = (uint8_t *)malloc(M * 24), *ok = (uint8_t *)malloc(N); uint32_t *codes = (uint32_t *)malloc(N * 4);
    for (int i = 0; i < N; i++) { x[i] = (int64_t)(rng() >> 30); ok[i] = rng() % 5 != 0; codes[i] = (uint32_t)(rng() % 3); }
    uint64_t le[3] = {1, 3, 6};
    for (int k = 0; k < 8; k++) {
        W5StreamOpt so = {.batch_rows = k % 2 ? 0 : 60000 + rng() % 50000, .batch_bytes = k % 2 ? 1500000 : 0}; uint64_t seed = rng(), total[2] = {0, 0}, sum = 0;
        for (int z = 0; z < 2; z++) {
            snprintf(p[z], 512, "%s/behind%d.vcol", g_dir, z); remove(p[z]); W5Write w; w5_write_defaults(&w); w.threads = z ? 2 + k : 1; W5StreamWriter *sw = w5sw_open_opt(p[z], &w, &so, e, sizeof e); CHECKF(sw != NULL, "%s", e);
            sum = 0;
            for (int at = 0, t = 0; at + M <= N; t++) {
                int n = 1 + (int)((seed >> (t % 40)) % M); uint64_t tn = 0; for (int i = 0; i < n; i++) { tn += (uint64_t)snprintf((char *)tb + tn, 24, "%lld", (long long)(x[at + i] % 9999)); te[i] = tn; }
                W5In in[3] = {mk_num("x", 'i', 8, x + at, (uint64_t)n, t % 3 ? ok + at : NULL), {.name = (const uint8_t *)"t", .name_len = 1, .kind = W5I_TEXT, .bytes = tb, .ends = te, .rows = (uint64_t)n},
                              {.name = (const uint8_t *)"l", .name_len = 1, .kind = W5I_LABELS, .codes = codes + at, .lbytes = (const uint8_t *)"abbccc", .lends = le, .nlevels = 3, .rows = (uint64_t)n, .ordered = 0}};
                CHECKF(w5sw_push(sw, in, 3, e, sizeof e) == 0, "push: %s", e); memset(tb, 'z', (size_t)tn); at += n; sum += (uint64_t)n;      /* the caller's memory is his again */
                CHECKF(w5sw_rows(sw, NULL) == sum, "%d rows", (int)w5sw_rows(sw, NULL)); if (t == 20) CHECKF(w5sw_flush(sw, e, sizeof e) == 0, "flush: %s", e);
            }
            CHECKF(w5sw_finish(sw, &total[z], e, sizeof e) == 0 && total[z] == sum, "finish: %s", e);
        }
        size_t a, b; uint8_t *f = whole_file(p[0], &a), *g = whole_file(p[1], &b); CHECKF(a > 100000 && a == b && twin_files(f, g, a), "round %d: %d and %d bytes, not the same", k, (int)a, (int)b); free(f); free(g);
    }
    for (int k = 0; k < 3; k++) {                                    /* a code without a name: found when the batch is written */
        snprintf(p[0], 512, "%s/never%d.vcol", g_dir, k); W5Write w; w5_write_defaults(&w); w.threads = 4; W5StreamOpt so = {.batch_rows = 200000}; W5StreamWriter *sw = w5sw_open_opt(p[0], &w, &so, e, sizeof e); int bad = 0;
        for (int at = 0; at < N && !bad; at += 100000) { codes[250000] = k < 2 ? 77 : 1; W5In in[2] = {mk_num("x", 'i', 8, x + at, 100000, NULL), {.name = (const uint8_t *)"l", .name_len = 1, .kind = W5I_LABELS, .codes = codes + at, .lbytes = (const uint8_t *)"abbccc", .lends = le, .nlevels = 3, .rows = 100000}}; bad = w5sw_push(sw, in, 2, e, sizeof e) != 0; if (k == 1 && at == 200000) break; }
        if (k < 2) { CHECK(w5sw_finish(sw, NULL, e, sizeof e) < 0, "a bad batch was taken"); } else w5sw_abort(sw);
        size_t a; uint8_t *f = whole_file(p[0], &a); CHECK(!f, "a table that never came to its end has a file");
    }
    free(x); free(te); free(tb); free(ok); free(codes);
}
/* columns of many texts: the same files for every number of threads, equal texts found wherever they are, and only UTF-8, in every text of its own */
static void test_many_texts(void) {
    enum { N = 100000 };
    static uint64_t te[N]; static uint8_t ok[N]; uint8_t *tb = (uint8_t *)malloc(N * 64);
    char p[2][512], e[512] = ""; const uint32_t c0 = 0;
    for (int kind = 0; kind < 8; kind++) {                           /* few values, one, all different, near the 60 % that decide, long ones, empty ones, with nulls */
        uint64_t n = 0, fresh = 0;
        for (int i = 0; i < N; i++) {
            const uint64_t r = rng(); char t[80]; int l = 0; ok[i] = kind != 6 || r % 7 != 0;
            if (kind == 0 || kind == 6) l = snprintf(t, sizeof t, "v%d\xC3\xA9", (int)(r % 13));
            else if (kind == 1) l = snprintf(t, sizeof t, "same");
            else if (kind == 2) l = snprintf(t, sizeof t, "%d", i * 7);
            else if (kind == 3 || kind == 7) l = snprintf(t, sizeof t, "n%d", (int)(!i || r % 1000 < (kind == 3 ? 595u : 605u) ? fresh++ : rng() % fresh));
            else if (kind == 4) l = snprintf(t, sizeof t, "a text of more than sixteen bytes, number %d", (int)(r % 30000));
            else l = r % 3 ? 0 : snprintf(t, sizeof t, "%d", (int)(r % 50000));
            memcpy(tb + n, t, (size_t)l); if (!ok[i] && l) tb[n] = 0xFF;      /* what lies under a null is nobody's business */
            n += (uint64_t)l; te[i] = n;
        }
        W5In in = {.name = (const uint8_t *)"t", .name_len = 1, .kind = W5I_TEXT, .bytes = tb, .ends = te, .rows = N, .valid = kind == 6 ? ok : NULL};
        size_t a, b;
        for (int z = 0; z < 2; z++) { snprintf(p[z], 512, "%s/texts%d.vcol", g_dir, z); remove(p[z]); W5Write w; w5_write_defaults(&w); w.threads = z ? 3 + kind : 1; CHECKF(w5_write(p[z], &in, 1, &w, e, sizeof e) == 0, "%s", e); }
        uint8_t *f = whole_file(p[0], &a), *g = whole_file(p[1], &b); CHECKF(a > 100 && a == b && twin_files(f, g, a), "kind %d: %d and %d bytes, not the same", kind, (int)a, (int)b); free(f); free(g);
        W5Many *m = w5set_open(p[1], 2, e, sizeof e); W5Val v; memset(&v, 0, sizeof v); CHECKF(m && w5set_read_columns(m, &c0, 1, 0, N, 4, &v, e, sizeof e) == 0 && v.rows == N, "%s", e);
        for (int i = 0; i < N; i++) {
            const uint64_t x = i ? te[i - 1] : 0, y = i ? v.ends[i - 1] : 0, l = ok[i] ? te[i] - x : 0;
            CHECKF(v.ends[i] - y == l && (!l || !memcmp(v.bytes + y, tb + x, (size_t)l)) && (!v.valid || v.valid[i] == ok[i]), "kind %d row %d", kind, i);
        }
        w5v_free(&v); w5set_close(m);
    }
    for (int k = 0; k < 6; k++) {                                    /* a character cut in two between rows, also where pieces of the work meet; half of one at the end; ends that go back */
        const uint64_t cut[6] = {777, 32768, 65536, N - 1, 40000, 5};
        for (uint64_t i = 0; i < N; i++) te[i] = 4 * (i + 1);
        memset(tb, 'x', 4 * N);
        if (k < 3) { tb[4 * cut[k] - 1] = 0xC3; tb[4 * cut[k]] = 0xA9; } else if (k == 3) tb[4 * N - 1] = 0xC3; else te[cut[k]] = k == 4 ? 7 : 4000000;
        W5In in = {.name = (const uint8_t *)"t", .name_len = 1, .kind = W5I_TEXT, .bytes = tb, .ends = te, .rows = N};
        for (int z = 0; z < 2; z++) { W5Write w; w5_write_defaults(&w); w.threads = z ? 8 : 1; e[0] = 0; CHECKF(w5_write(p[0], &in, 1, &w, e, sizeof e) != 0 && strstr(e, k < 4 ? "not UTF-8" : "ends go back"), "cut %d was taken: %s", k, e); }
    }
    free(tb);
}
static void test_streams_arrow(void) {
    char p[512], q[512], e[512] = ""; tpath(p, sizeof p, "sa.vcol"); tpath(q, sizeof q, "sa2.vcol");
    MTab t = st_table(500, 7); W5Write w; w5_write_defaults(&w);
    W5StreamOpt o = {.batch_rows = 130}; W5StreamWriter *sw = w5sw_open_opt(p, &w, &o, e, sizeof e);
    st_push(sw, &t, 0, t.n, 50, e, sizeof e); CHECKF(w5sw_finish(sw, NULL, e, sizeof e) == 0, "%s", e);
    for (int k = 0; k < 2; k++) {
        W5Pred pr = {.col = 0, .op = W5_OP_GE, .val = (const uint8_t *)"2700", .val_len = 4};     /* rows 100 .. */
        W5ScanOpt so = {.batch_rows = 37, .preds = &pr, .npreds = (uint32_t)k}; struct ArrowArrayStream st;
        CHECKF(w5_arrow_stream(p, 2, 0, &so, 0, &st, e, sizeof e) == 0, "stream: %s", e);
        remove(q); o.mode = W5SW_APPEND; sw = w5sw_open_opt(q, &w, &o, e, sizeof e);
        CHECKF(w5sw_push_arrow_stream(sw, &st, e, sizeof e) == 0 && w5sw_finish(sw, NULL, e, sizeof e) == 0, "from arrow: %s", e);
        st.release(&st);
        MTab u = t; if (k) { u.r += 100; u.n -= 100; }
        CHECK(st_check(q, &u, 1) == 0, "arrow and back");
    }
    /* a slice of rows, and a count of nulls that is not known */
    struct ArrowSchema sc; struct ArrowArray a; W5Many *s = w5set_open(p, 2, e, sizeof e);
    CHECKF(w5set_export_arrow(s, NULL, 0, 0, 500, &sc, &a, e, sizeof e) == 0, "%s", e); w5set_close(s);
    a.offset = 11; a.length = 200; for (int64_t c = 0; c < a.n_children; c++) a.children[c]->null_count = -1;
    CHECKF(w5_write_arrow(q, &sc, &a, NULL, e, sizeof e) == 0, "slice: %s", e);
    sc.release(&sc); a.release(&a);
    MTab u = t; u.r += 11; u.n = 200; CHECK(st_check(q, &u, 1) == 0, "slice of an arrow table");
    free(t.r);
}
static void st_blob(W5Many *s, uint32_t col, uint64_t row, const char *what) {
    char e[512] = ""; W5Val v = {0}; W5Blob *b = NULL; uint64_t size = 9; int rc = w5blob_open(s, col, row, &b, &size, e, sizeof e);
    CHECKF(w5set_values(s, col, row, 1, &v, e, sizeof e) == 0, "%s", e);
    if (v.valid && !v.valid[0]) { CHECKF(rc == 1 && !b && !size, "%s: null", what); w5v_free(&v); return; }
    CHECKF(rc == 0 && size == v.ends[0] && w5blob_size(b) == size, "%s: %s", what, e);
    uint8_t *o = (uint8_t *)malloc(size + 10); uint64_t at = 0; int64_t n;
    while ((n = w5blob_read(b, o + at, 1 + rng() % (size / 3 + 9), e, sizeof e)) > 0) at += (uint64_t)n;
    CHECKF(n == 0 && at == size && !memcmp(o, v.bytes, size), "%s: read %d of %d %s", what, (int)at, (int)size, e);
    for (int k = 0; k < 12; k++) {
        uint64_t f = rng() % (size + 3), c = rng() % (size / (k % 2 ? 1 : 50) + 5), want = f > size ? 0 : size - f < c ? size - f : c; if (c > size + 9) c = size + 9;
        w5blob_seek(b, f); n = w5blob_read(b, o, c, e, sizeof e); CHECKF(n == (int64_t)want && !memcmp(o, v.bytes + (want ? f : 0), want), "%s: piece at %d", what, (int)f);
    }
    free(o); w5blob_close(b); w5v_free(&v);
}
static void test_streams_pieces(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "sp.vcol");
    enum { BIG = 3500000 }; uint8_t *big = (uint8_t *)malloc(BIG); for (int i = 0; i < BIG; i++) big[i] = i % 7 ? (uint8_t)"abcdefgh"[rng() % 8] : (uint8_t)rng();
    W5Write w; w5_write_defaults(&w); w.optimize = 0; W5StreamWriter *sw = w5sw_open(p, &w, e, sizeof e);
    uint64_t sizes[6] = {0, 1, 70000, BIG, 1100000, 5};
    for (int r = 0; r < 6; r++) {                                        /* a file and a text in pieces, taking turns */
        int64_t id = r; uint64_t no = 0, nd; uint8_t yes = r != 5, null = 0; char doc[40]; nd = (uint64_t)sprintf(doc, "{\"a\":%d,\"b\":[1,{\"c\":2}]}", r);
        W5In c[4]; c[0] = mk_num("id", 'i', 8, &id, 1, NULL); c[1] = mk_text("file", (const uint8_t *)"", &no, 1, r == 2 ? &null : &yes); c[1].kind = W5I_FILES; c[1].arr.code = 0xE1;
        c[2] = mk_text("t", (const uint8_t *)"", &no, 1, NULL); c[3] = mk_text("doc", (const uint8_t *)doc, &nd, 1, NULL); c[3].kind = W5I_DOCS; c[3].mode = 1;
        CHECKF(w5sw_begin(sw, NULL, c, 4, e, sizeof e) == 0, "begin: %s", e);
        CHECK(w5sw_push(sw, c, 4, e, sizeof e) != 0 && w5sw_more(sw, 0, big, 1, e, sizeof e) != 0 && w5sw_more(sw, 9, big, 1, e, sizeof e) != 0, "not while a row is open, not into a number");
        uint64_t at = 0; if (r == 5) sizes[r] = 0;
        while (at < sizes[r]) { uint64_t n = 1 + rng() % 90000; if (n > sizes[r] - at) n = sizes[r] - at; CHECKF(w5sw_more(sw, 1, big + at, n, e, sizeof e) == 0 && w5sw_more(sw, 2, (const uint8_t *)"some text ", 10, e, sizeof e) == 0, "%s", e); at += n; }
        CHECKF(w5sw_end(sw, e, sizeof e) == 0 && w5sw_more(sw, 1, big, 1, e, sizeof e) != 0, "end: %s", e);
        if (r == 3) CHECKF(w5sw_flush(sw, e, sizeof e) == 0, "flush: %s", e);
    }
    CHECKF(w5sw_finish(sw, NULL, e, sizeof e) == 0, "%s", e);
    W5Many *s = w5set_open(p, 2, e, sizeof e); CHECK(s && w5set_rows(s) == 6, "rows");
    for (uint64_t r = 0; r < 6; r++) {
        for (uint32_t c = 1; c < 4; c++) st_blob(s, c, r, c == 1 ? "file" : c == 2 ? "text" : "document");
        W5Blob *b = NULL; uint64_t z; int rc = w5blob_open(s, 1, r, &b, &z, e, sizeof e); CHECKF(rc == (r == 5) && z == sizes[r], "size of row %d", (int)r); w5blob_close(b);
    }
    W5Blob *b; CHECK(w5blob_open(s, 0, 0, &b, NULL, e, sizeof e) == -1 && w5blob_open(s, 1, 6, &b, NULL, e, sizeof e) == -1 && w5blob_open(s, 7, 0, &b, NULL, e, sizeof e) == -1, "refused");
    /* batches cut by bytes before anything large is read */
    W5ScanOpt o = {.batch_bytes = 1200000}; W5Scan *sc = w5scan_open_opt(s, &o, e, sizeof e); W5Val v[4]; uint64_t n, k = 0, want[4] = {3, 1, 2, 0};
    while (w5scan_next(sc, v, &n, e, sizeof e) == 1) { CHECKF(k < 3 && n == want[k], "batch %d has %d rows", (int)k, (int)n); k++; for (int c = 0; c < 4; c++) w5v_free(&v[c]); }
    CHECK(k == 3, "three batches"); w5scan_close(sc); w5set_close(s);
    /* an old version, repeated texts, and JPEG files */
    w.versioned = 1; uint64_t row = 3, one = 9; W5In u = mk_text("file", (const uint8_t *)"new value", &one, 1, NULL); u.kind = W5I_FILES; u.arr.code = 0xE1;
    CHECKF(w5_update_rows(p, &row, 1, &u, 1, &w, e, sizeof e) == 0, "%s", e);
    for (uint64_t ver = 0; ver < 2; ver++) { s = w5set_open_at(p, 2, ver, e, sizeof e); CHECKF(s != NULL, "%s", e); st_blob(s, 1, 3, "changed"); st_blob(s, 1, 4, "beside it"); w5set_close(s); }
    uint8_t *tb = (uint8_t *)malloc(300 * 1400); uint64_t te[300], fe[300], a1 = 0, a2 = 0; uint8_t *fb = (uint8_t *)malloc(300 * 1400);
    for (int r = 0; r < 300; r++) { a1 += (uint64_t)sprintf((char *)tb + a1, "one of a few long texts, number %d", r % 5); te[r] = a1; memcpy(fb + a2, jpg_samples[r % 5].p, jpg_samples[r % 5].n); fe[r] = a2 += jpg_samples[r % 5].n; }
    W5In c[2]; c[0] = mk_text("t", tb, te, 300, NULL); c[1] = mk_text("f", fb, fe, 300, NULL); c[1].kind = W5I_FILES; c[1].arr.code = 0xE1; w5_write_defaults(&w); w.optimize = 1;
    CHECKF(w5_write(p, c, 2, &w, e, sizeof e) == 0 && file_has(p, "vcol.jpeg") == 0, "%s", e);
    s = w5set_open(p, 2, e, sizeof e); for (uint64_t r = 0; r < 300; r += 37) { st_blob(s, 0, r, "repeated text"); st_blob(s, 1, r, "jpeg"); } w5set_close(s);
    free(tb); free(fb); free(big);
}
static void test_streams_edges(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "se.vcol"); W5Write w; w5_write_defaults(&w);
    int64_t x[4] = {1, 2, 3, 4}; double d[4] = {1, 2, 3, 4}; W5In c = mk_num("a", 'i', 8, x, 4, NULL), f = mk_num("a", 'f', 8, d, 4, NULL);
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "%s", e); int64_t was = oh_size(p); uint64_t n = 7;
    W5StreamOpt o = {.batch_rows = 4}; W5StreamWriter *sw = w5sw_open_opt(p, &w, &o, e, sizeof e);
    CHECK(w5sw_push(sw, &c, 1, e, sizeof e) == 0 && w5sw_push(sw, &c, 1, e, sizeof e) == 0, "push"); w5sw_abort(sw);
    CHECK(oh_size(p) == was, "abort leaves the old table");
    sw = w5sw_open(p, &w, e, sizeof e); CHECK(w5sw_finish(sw, &n, e, sizeof e) == 0 && n == 0 && oh_size(p) == was, "nothing pushed, nothing changed");
    sw = w5sw_open(p, &w, e, sizeof e); CHECK(w5sw_push(sw, &c, 1, e, sizeof e) == 0 && w5sw_push(sw, &f, 1, e, sizeof e) != 0 && w5sw_push(sw, &c, 1, e, sizeof e) == 0, "another type is refused, the rest goes on");
    CHECK(w5sw_finish(sw, &n, e, sizeof e) == 0 && n == 8, "8 rows");
    o.mode = W5SW_APPEND; sw = w5sw_open_opt(p, &w, &o, e, sizeof e); CHECK(w5sw_push(sw, &f, 1, e, sizeof e) != 0 && w5sw_push(sw, &c, 1, e, sizeof e) != 0 && w5sw_finish(sw, &n, e, sizeof e) != 0 && n == 0, "a failed append stays failed");
    o.mode = W5SW_UPSERT; CHECK(!w5sw_open_opt(p, &w, &o, e, sizeof e), "no key"); o.key = "zz"; sw = w5sw_open_opt(p, &w, &o, e, sizeof e); CHECK(w5sw_push(sw, &c, 1, e, sizeof e) != 0, "no such key column"); w5sw_abort(sw);
    o.mode = 9; CHECK(!w5sw_open_opt(p, &w, &o, e, sizeof e), "no such mode");
    W5Many *s = w5set_open(p, 2, e, sizeof e); CHECK(s && w5set_rows(s) == 8, "still 8 rows"); W5ScanOpt so = {.start = 9}; CHECK(!w5scan_open_opt(s, &so, e, sizeof e), "rows out of range");
    so = (W5ScanOpt){.start = 8}; W5Scan *sc = w5scan_open_opt(s, &so, e, sizeof e); W5Val v; CHECK(sc && w5scan_next(sc, &v, &n, e, sizeof e) == 0, "empty scan"); w5scan_close(sc); w5set_close(s);
    /* characters, ordered labels in two orders, clips: as one write gives them */
    uint32_t ch[3] = {'a', 0x1F600, 'z'}, code[3] = {0, 1, 1}, vs[3] = {2, 2, 2}, as[2] = {4, 2}; uint64_t l1[2] = {1, 2}; uint8_t pix[3 * 8]; int16_t snd[3 * 8]; for (int i = 0; i < 24; i++) { pix[i] = (uint8_t)(i * 9); snd[i] = (int16_t)(i * 300); }
    W5In k[3]; memset(k, 0, sizeof k); for (int i = 0; i < 3; i++) { k[i].name = (const uint8_t *)"clv" + i; k[i].name_len = 1; k[i].rows = 3; }
    k[0].kind = W5I_CHAR; k[0].codes = ch; k[1].kind = W5I_LABELS; k[1].ordered = 1; k[1].codes = code; k[1].lbytes = (const uint8_t *)"xy"; k[1].lends = l1; k[1].nlevels = 2;
    k[2].kind = W5I_CLIPS; k[2].arr = (W5Arr){.code = 0xE7, .ek = 'u', .ew = 1, .data = pix, .ndim = 3, .shape = vs}; k[2].audio = (W5Arr){.code = 0xE7, .ek = 'i', .ew = 2, .data = snd, .ndim = 2, .shape = as};
    char q[512]; tpath(q, sizeof q, "se2.vcol"); o = (W5StreamOpt){0};
    int direct = w5_write(q, k, 3, &w, e, sizeof e); CHECKF(direct == 0, "clips: %s", e);
    sw = w5sw_open_opt(p, &w, &o, e, sizeof e);
    CHECKF(w5sw_push(sw, k, 3, e, sizeof e) == 0 && w5sw_push(sw, k, 3, e, sizeof e) == 0, "%s", e); k[1].lbytes = (const uint8_t *)"yx"; CHECKF(w5sw_push(sw, k, 3, e, sizeof e) == 0 && w5sw_rows(sw, &n) == 9 && n == 3, "ordered labels in another order: a segment of their own %s", e);
    CHECKF(w5sw_finish(sw, NULL, e, sizeof e) == 0, "%s", e);
    W5Many *a = w5set_open(q, 2, e, sizeof e); s = w5set_open(p, 2, e, sizeof e); CHECKF(s && w5set_rows(s) == 9, "%s", e);
    for (uint32_t col = 0; col < 3; col++) { W5Val y; CHECK(w5set_values(a, col, 0, 3, &y, e, sizeof e) == 0 && w5set_values(s, col, 0, 6, &v, e, sizeof e) == 0, "read"); for (uint64_t r = 0; r < 6; r++) CHECKF(col == 2 ? st_same(v.video, r, y.video, r % 3) && st_same(v.audio, r, y.audio, r % 3) : st_same(&v, r, &y, r % 3), "column %d row %d", (int)col, (int)r); w5v_free(&v); w5v_free(&y); }
    w5set_close(a); w5set_close(s);
}
/* a change that stops half way leaves the table as it was: every shorter file is refused and repair cuts it back */
static void test_change_crash(void) {
    char p[512], q[512], e[512] = ""; tpath(p, sizeof p, "crash.vcol"); tpath(q, sizeof q, "crash_cut.vcol");
    int64_t v[200]; for (int i = 0; i < 200; i++) v[i] = i * 3;
    W5In c; c = mk_num("v", 'i', 8, v, 200, NULL);
    W5Write w; w5_write_defaults(&w); w.versioned = 1;
    uint64_t gone[2] = {4, 9};
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0 && w5_delete_rows(p, gone, 2, &w, e, sizeof e) == 0, "setup: %s", e);
    W5State a, b; CHECK(w5box_state(p, &a, e, sizeof e) == 0, "w5box_state(p, &a, e, sizeof e) == 0");
    int64_t x = 77; W5In u; u = mk_num("v", 'i', 8, &x, 1, NULL);
    CHECKF(w5_update(p, 0, &u, 1, &w, e, sizeof e) == 0 && w5box_state(p, &b, e, sizeof e) == 0, "update: %s", e);
    FILE *f = fopen(p, "rb"); char *all = (char *)malloc(b.size); size_t got = fread(all, 1, b.size, f); fclose(f);
    CHECK(got == b.size && a.size < b.size, "got == b.size && a.size < b.size");
    for (uint64_t cut = a.size; cut < b.size; cut += 1 + (b.size - a.size) / 23) {
        f = fopen(q, "wb"); fwrite(all, 1, cut, f); fclose(f);
        W5Many *s = w5set_open(q, 2, e, sizeof e);
        CHECKF(cut == a.size ? s != NULL : s == NULL, "cut at %llu", (unsigned long long)cut);
        w5set_close(s);
        char st[128]; uint64_t cb = 0;
        CHECKF(w5box_repair(q, 1, NULL, st, sizeof st, &cb, e, sizeof e) == 0, "repair at %llu: %s", (unsigned long long)cut, e);
        s = w5set_open(q, 2, e, sizeof e); W5Val y = {0};
        CHECKF(s && w5set_rows(s) == 198 && !w5set_values(s, 0, 0, 1, &y, e, sizeof e) && *(int64_t *)y.data == 0, "after repair at %llu: %s", (unsigned long long)cut, e);
        w5v_free(&y); w5set_close(s);
    }
    free(all); free(a.seg); free(b.seg);
}
typedef struct { const char *p; int base; int rc; char e[256]; } Appender;
static void append_job(uint64_t k, void *ctx) {
    Appender *a = (Appender *)ctx + k;
    for (int r = 0; r < 5 && !a->rc; r++) {
        int64_t v[50]; for (int i = 0; i < 50; i++) v[i] = a->base * 1000 + r * 50 + i;
        W5In c; c = mk_num("v", 'i', 8, v, 50, NULL);
        W5Write w; w5_write_defaults(&w); uint64_t g;
        a->rc = w5_append(a->p, &c, 1, &w, &g, a->e, sizeof a->e);
    }
}
/* several writers at once: no row is lost, doubled or torn */
static void test_concurrent_writers(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "writers.vcol");
    int64_t zero = -1; W5In c; c = mk_num("v", 'i', 8, &zero, 1, NULL);
    W5Write w; w5_write_defaults(&w);
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    Appender a[4]; memset(a, 0, sizeof a);
    for (int k = 0; k < 4; k++) { a[k].p = p; a[k].base = k; }
    w5_map(4, 4, append_job, a);
    for (int k = 0; k < 4; k++) CHECKF(a[k].rc == 0, "writer %d: %s", k, a[k].e);
    W5Many *s = w5set_open(p, 2, e, sizeof e); W5Val v = {0};
    CHECKF(s && w5set_rows(s) == 1001 && !w5set_values(s, 0, 0, 1001, &v, e, sizeof e), "%llu rows %s", s ? (unsigned long long)w5set_rows(s) : 0ull, e);
    if (v.data) {
        uint8_t seen[4000] = {0}; int bad = 0;
        for (int i = 1; i < 1001; i++) { int64_t x = ((int64_t *)v.data)[i]; if (x < 0 || x >= 4000 || seen[x]) bad++; else seen[x] = 1; }
        CHECKF(!bad, "%d rows wrong", bad);
    }
    w5v_free(&v); w5set_close(s);
    CHECKF(w5box_verify_chain(p, NULL, NULL, NULL, e, sizeof e) == 0, "chain: %s", e);
}
/* error correction stays through appends and changes, and the dry run says so when it cannot help */
static void test_fec_changes(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "fecch.vcol");
    enum { N = 6000 };
    int64_t *v = (int64_t *)malloc(N * 8); for (int i = 0; i < N; i++) v[i] = (int64_t)(rng() >> 8);
    W5In c; c = mk_num("v", 'i', 8, v, N, NULL);
    W5Write w; w5_write_defaults(&w); w.fec_pct = 13;
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    w.fec_pct = 0; uint64_t g; c.rows = 100;
    CHECKF(w5_append(p, &c, 1, &w, &g, e, sizeof e) == 0 && w5_fec_pct(p) == 13, "append: %d %s", w5_fec_pct(p), e);
    CHECKF(w5_delete(p, 5, 10, &w, e, sizeof e) == 0 && w5_fec_pct(p) == 13, "delete: %d %s", w5_fec_pct(p), e);
    uint32_t bad = 0; char st[128]; uint64_t cut;
    CHECK(w5_fec_verify(p, &bad, e, sizeof e) == 0 && !bad, "w5_fec_verify(p, &bad, e, sizeof e) == 0 && !bad");
    FILE *f = fopen(p, "r+b"); fseek(f, 3000, SEEK_SET); fputs("scratch", f); fclose(f);
    CHECKF(w5box_repair(p, 0, NULL, st, sizeof st, &cut, e, sizeof e) == 0 && !strcmp(st, "repairable (fec)"), "one shard: %s %s", st, e);
    f = fopen(p, "r+b"); for (long at = 1000; at < 40000; at += 700) { fseek(f, at, SEEK_SET); fputs("scratch", f); } fclose(f);
    st[0] = 0;
    CHECK(w5_fec_repair(p, 0, &bad, e, sizeof e) != 0, "w5_fec_repair(p, 0, &bad, e, sizeof e) != 0");
    w5box_repair(p, 0, NULL, st, sizeof st, &cut, e, sizeof e);
    CHECKF(strcmp(st, "repairable (fec)"), "%s: too much damage must not be called repairable", st);
    free(v);
}
/* a column read on many threads holds the same bytes as one read in small pieces */
static void test_parallel_column(void) {
    char p[512], e[512] = ""; tpath(p, sizeof p, "par.vcol");
    enum { N = 1500000 };
    int64_t *v = (int64_t *)malloc((size_t)N * 8); for (int i = 0; i < N; i++) v[i] = i % 1000 ? v[i - 1] + (int64_t)(rng() % 9) : (int64_t)(rng() >> 20);
    W5In c; c = mk_num("v", 'i', 8, v, N, NULL);
    W5Write w; w5_write_defaults(&w); w.level = 1;
    CHECKF(w5_write(p, &c, 1, &w, e, sizeof e) == 0, "write: %s", e);
    W5Many *s = w5set_open(p, 2, e, sizeof e); W5Val x = {0};
    for (int pass = 0; pass < 2; pass++) { CHECKF(s && !w5set_values(s, 0, (uint64_t)(pass * 777), (uint64_t)(N - pass * 1000), &x, e, sizeof e) && !memcmp(x.data, v + pass * 777, (size_t)(N - pass * 1000) * 8), "parallel read %d: %s", pass, e); w5v_free(&x); }
    w5set_close(s); free(v);
}

/* the small questions about a file, for one written for size as well */
static void test_utils_ends(void) {
    for (int size = 0; size < 3; size++) {
        char p[512], e[512] = ""; tpath(p, sizeof p, "ends.vcol");
        int64_t v[3000]; for (int k = 0; k < 3000; k++) v[k] = k * 7 % 1000;
        W5In c; c = mk_num("v", 'i', 8, v, 3000, NULL);
        W5Write w; w5_write_defaults(&w); w.optimize = size; uint64_t n = 0;
        CHECKF(!w5_write(p, &c, 1, &w, e, sizeof e), "write: %s", e);
        CHECKF(vu_is_vcol(p) == 1 && !vu_check_ends(p, e, sizeof e) && !vu_count(p, &n, e, sizeof e) && n == 3000, "optimize %d: %llu rows %s", size, (unsigned long long)n, e);
        FILE *f = fopen(p, "r+b"); CHECK(f && !fseek(f, -20, SEEK_END) && fputc('x', f) == 'x' && !fclose(f), "change a byte");
        CHECKF(vu_check_ends(p, e, sizeof e), "optimize %d: a damaged end was not noticed", size);
        remove(p);
    }
}
/* so many columns that follow from one another that their family does not fit into one program */
static void test_many_related(void) {
    enum { N = 3000, MOST = 300 };
    static const int cols[] = {60, 125, 126, 200, 252, MOST};
    int64_t *v = (int64_t *)malloc((size_t)MOST * N * 8);
    for (int i = 0; i < N; i++) { const int64_t b = (int64_t)(rng() % 1000000); for (int k = 0; k < MOST; k++) v[k * N + i] = b * (k + 1) + k * 17; }
    for (size_t q = 0; q < sizeof cols / sizeof *cols; q++) {
        char p[512], e[512] = "", names[MOST][16]; tpath(p, sizeof p, "many.vcol");
        W5In c[MOST]; for (int k = 0; k < cols[q]; k++) { snprintf(names[k], sizeof names[k], "c%d", k); c[k] = mk_num(names[k], 'i', 8, v + k * N, N, NULL); }
        W5Write w; w5_write_defaults(&w);
        CHECKF(!w5_write(p, c, (uint32_t)cols[q], &w, e, sizeof e), "%d columns: %s", cols[q], e);
        W5Many *s = w5set_open(p, 2, e, sizeof e); int wrong = 0;
        CHECKF(s != NULL, "%d columns: %s", cols[q], e);
        for (int k = 0; s && k < cols[q]; k++) { W5Val x = {0}; wrong += w5set_values(s, (uint32_t)k, 0, N, &x, e, sizeof e) || memcmp(x.data, v + k * N, N * 8); w5v_free(&x); }
        CHECKF(!wrong, "%d columns: %d are wrong %s", cols[q], wrong, e);
        w5set_close(s); remove(p);
    }
    free(v);
}
int main(int argc, char **argv) {
    g_only = argv + 1; g_nonly = argc - 1;
    const char *base = getenv("TMPDIR");
    if (!base || !*base || !strcmp(base, "/tmp")) base = ".dmp/build/test_tmp";
    v9_mkdir(".dmp");
    v9_mkdir(".dmp/build");
    v9_mkdir(base);
    snprintf(g_dir, sizeof g_dir, "%s/vcol_test_%d", base, v9_getpid());
    if (v9_mkdir(g_dir) != 0) { perror(g_dir); return 1; }

    run_test("types_roundtrip", test_types_roundtrip);
    run_test("text_vocab_and_cluster", test_text_vocab_and_cluster);
    run_test("documents_and_hash_key", test_documents_and_hash_key);
    run_test("lossy_codecs_and_related", test_lossy_codecs_and_related);
    run_test("long_rows", test_long_rows);
    run_test("lzma_and_budget", test_lzma_and_budget);
    run_test("hashdir", test_hashdir);
    run_test("readahead_window", test_readahead_window);
    run_test("container_edits_and_repair", test_container_edits_and_repair);
    run_test("signatures_and_csv", test_signatures_and_csv);
    run_test("parallel_and_fast_path", test_parallel_and_fast_path);
    run_test("timetree", test_timetree);
    run_test("semantic_strings", test_semantic_strings);
    run_test("fec_repair", test_fec_repair);
    run_test("append_columns", test_append_columns);
    run_test("unstructured_docs", test_unstructured_docs);
    run_test("header_magic", test_header_magic);
    run_test("untrusted", test_untrusted);
    run_test("stats_and_schema_diff", test_stats_and_schema_diff);
    run_test("scan_and_stream_writer", test_scan_and_stream_writer);
    run_test("take_and_filter", test_take_and_filter);
    run_test("delete_rows_and_upsert", test_delete_rows_and_upsert);
    run_test("arrow_c_data", test_arrow_c_data);
    run_test("virtual_io", test_virtual_io);
    run_test("upsert_keys", test_upsert_keys);
    run_test("labels_over_segments", test_labels_over_segments);
    run_test("filter_operators", test_filter_operators);
    run_test("jsonl_wide", test_jsonl_wide);
    run_test("doc_find_everywhere", test_doc_find_everywhere);
    run_test("purge", test_purge);
    run_test("change_crash", test_change_crash);
    run_test("concurrent_writers", test_concurrent_writers);
    run_test("fec_changes", test_fec_changes);
    run_test("parallel_column", test_parallel_column);
    run_test("old_values", test_old_values);
    run_test("old_values_purge", test_old_values_purge);
    run_test("path_scopes", test_path_scopes);
    run_test("arrow_paths", test_arrow_paths);
    run_test("text_model", test_text_model);
    run_test("jpeg_files", test_jpeg_files);
    run_test("streams_model", test_streams_model);
    run_test("many_changes", test_many_changes);
    run_test("reading_beside_writers", test_reading_beside_writers);
    run_test("crc", test_crc);
    run_test("read_ahead", test_read_ahead);
    run_test("write_behind", test_write_behind);
    run_test("many_texts", test_many_texts);
    run_test("streams_arrow", test_streams_arrow);
    run_test("streams_pieces", test_streams_pieces);
    run_test("streams_edges", test_streams_edges);
    run_test("changes_model", test_changes_model);
    run_test("utils_ends", test_utils_ends);
    run_test("many_related", test_many_related);

    rm_rf_dir(g_dir);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
