/* Pure-C test suite for vcol version 5 (v0.0.0).
 * Uses $TMPDIR (or .dmp/build/test_tmp) — never /tmp. Cleans up its own temporary directory. */
#define _GNU_SOURCE
#include "../vcol/vcol.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;
static char g_dir[256];

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); g_fail++; return; } \
} while (0)

#define CHECKF(cond, fmt, ...) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: " fmt "\n", __FILE__, __LINE__, __VA_ARGS__); g_fail++; return; } \
} while (0)

static void run_test(const char *name, void (*fn)(void)) {
    int before = g_fail;
    fn();
    if (g_fail == before) { g_pass++; printf("  PASS  %s\n", name); }
    else printf("  FAIL  %s\n", name);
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
    uw.chunk_bytes = 2048;
    CHECKF(w5_update(p_hd, 12345, &upd, 1, &uw, e, sizeof e) == 0, "update: %s", e);
    r_hd = w5r_open(p_hd, 0, 0, 2, e, sizeof e);
    CHECK(r_hd != NULL, "reopen after update");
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
    CHECK(!memcmp(orig, after, orig_size), "existing bytes [0..orig_size) must be untouched");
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
    for (int i = 50; i < 56; i++) CHECK(hdr[i] == 0, "prefix pad zero");
    CHECK(vcol_hdr_magic_ok(hdr) && vcol_hdr_prefix_ok(hdr), "prefix helpers accept valid header");

    W5R *r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "magic verify: %s", e);
    W5Integrity ig = {0};
    CHECK(w5r_integrity(r, &ig) == 0, "w5r_integrity");
    int nz_h = 0, nz_m = 0, nz_d = 0;
    for (int i = 0; i < 32; i++) { nz_h |= ig.hdr_sha256[i]; nz_m |= ig.meta_sha256[i]; nz_d |= ig.data_sha256[i]; }
    CHECK(nz_h && nz_m && nz_d, "three SHA-256 digests populated");
    CHECK(ig.hdr_ecc_bit == 0 && ig.meta_ecc_bit == 0 && ig.data_ecc_bit == 0, "ECC bit offsets 0 without FEC5");
    w5r_close(r);

    /* Leading footer at hlen must match trailing footer at total - 72 */
    V9Stat sb; v9_stat(p, &sb);
    uint64_t v_hlen = 0;
    fp = fopen(p, "rb");
    CHECK(fp && fseek(fp, VCOL_OFF_HLEN, SEEK_SET) == 0 && fread(&v_hlen, 8, 1, fp) == 1, "read hlen");
    uint8_t lft[72] = {0}, tft[72] = {0};
    CHECK(fp && fseek(fp, (long)v_hlen, SEEK_SET) == 0 && fread(lft, 1, 72, fp) == 72, "read leading footer");
    CHECK(fp && fseek(fp, (long)(sb.st_size - 72), SEEK_SET) == 0 && fread(tft, 1, 72, fp) == 72, "read trailing footer");
    if (fp) fclose(fp);
    CHECK(!memcmp(lft, tft, 72) && !memcmp(lft, "VCLF", 4) && !memcmp(lft + 64, "FLCVFCLV", 8), "leading footer mirrors trailing footer");

    /* Adding FEC5 populates all three ECC bit offsets from EOF */
    CHECKF(w5_fec_add(p, 20, e, sizeof e) == 0, "magic fec_add: %s", e);
    r = w5r_open(p, 0, 0, 2, e, sizeof e);
    CHECKF(r != NULL && w5r_verify(r, e, sizeof e) == 0, "magic verify with fec: %s", e);
    CHECK(w5r_integrity(r, &ig) == 0, "w5r_integrity with fec");
    CHECK(ig.hdr_ecc_bit > 0 && ig.meta_ecc_bit > 0 && ig.data_ecc_bit > 0, "ECC bit offsets populated after fec_add");
    CHECK((ig.hdr_ecc_bit % 8) == 0 && (ig.meta_ecc_bit % 8) == 0 && (ig.data_ecc_bit % 8) == 0, "ECC bit offsets byte-aligned");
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

int main(void) {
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

    rm_rf_dir(g_dir);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
