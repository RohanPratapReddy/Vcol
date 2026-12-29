/* Generates deterministic version 6 conformance vectors in .dmp/conformance/ (pure C).
 *   .dmp/build/make_vectors [OUT_DIR]    (default: .dmp/conformance) */
#define _GNU_SOURCE
#include "../backend/vcol.h"
#include "../backend/utils/statemachine/statemachine.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rng_s = 0x123456789ABCDEF0ull;
static uint64_t rng(void) {
    uint64_t x = rng_s;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    rng_s = x;
    return x;
}
static void path_of(char *dst, size_t cap, const char *dir, const char *name) {
    snprintf(dst, cap, "%s/%s", dir, name);
}
static void must(int rc, const char *what, const char *err) {
    if (rc) { fprintf(stderr, "make_vectors: %s failed: %s\n", what, err ? err : ""); exit(1); }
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

static void gen_numeric(const char *dir) {
    enum { N = 1024 };
    int8_t ci8[N]; int16_t ci16[N]; int32_t ci32[N]; int64_t ci64[N];
    uint8_t cu8[N], cb[N], cv[N]; uint16_t cu16[N]; uint32_t cu32[N]; uint64_t cu64[N];
    float cf4[N]; double cf8[N];
    for (int i = 0; i < N; i++) {
        ci8[i] = (int8_t)((i % 251) - 125);
        ci16[i] = (int16_t)((i * 37) - 18000);
        ci32[i] = (int32_t)(i * 100003 - 50000000);
        ci64[i] = (int64_t)i * 1000000007LL - 500000000000LL;
        cu8[i] = (uint8_t)(i & 255);
        cu16[i] = (uint16_t)(i * 53);
        cu32[i] = (uint32_t)(i * 2654435761u);
        cu64[i] = (uint64_t)i * 0x9E3779B97F4A7C15ull;
        cf4[i] = (float)(i - 512) * 0.25f;
        cf8[i] = (double)(i - 512) * 0.125;
        cb[i] = (uint8_t)(i & 1);
        cv[i] = (uint8_t)(i % 13 != 0);
    }
    cf8[0] = -0.0; cf8[1] = 0.0; cf8[2] = INFINITY; cf8[3] = -INFINITY; cf8[4] = NAN;
    cf4[0] = -0.0f; cf4[1] = INFINITY; cf4[2] = -INFINITY; cf4[3] = NAN;
    ci64[5] = INT64_MIN; ci64[6] = INT64_MAX;
    cu64[5] = 0; cu64[6] = UINT64_MAX;
    W5In cols[] = {
        mk_num("i8", 'i', 1, ci8, N, NULL), mk_num("i16", 'i', 2, ci16, N, NULL),
        mk_num("i32", 'i', 4, ci32, N, cv), mk_num("i64", 'i', 8, ci64, N, NULL),
        mk_num("u8", 'u', 1, cu8, N, NULL), mk_num("u16", 'u', 2, cu16, N, NULL),
        mk_num("u32", 'u', 4, cu32, N, NULL), mk_num("u64", 'u', 8, cu64, N, NULL),
        mk_num("f4", 'f', 4, cf4, N, NULL), mk_num("f8", 'f', 8, cf8, N, cv),
        mk_num("flag", 'b', 1, cb, N, cv)
    };
    W5Write w; w5_write_defaults(&w);
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "numeric.vcol");
    must(w5_write(p, cols, 11, &w, e, sizeof e), "numeric.vcol", e);
}

static void gen_text_nulls(const char *dir) {
    enum { N = 600 };
    static const char *dict[] = {"alpha", "beta", "gamma", "delta", "", "caf\xc3\xa9", "na\xc3\xafve", "\xf0\x9f\x9a\x80"};
    const char *ds[N], *fs[N];
    uint8_t dv[N], fv[N];
    char *own[N];
    for (int i = 0; i < N; i++) {
        dv[i] = (uint8_t)(i % 9 != 0);
        ds[i] = dict[i % 8];
        fv[i] = (uint8_t)(i % 11 != 0);
        own[i] = (char *)malloc(64);
        snprintf(own[i], 64, "record-%04d: %s value #%d", i, dict[i % 8], (i * 17) % 997);
        fs[i] = own[i];
    }
    uint8_t *db, *fb; uint64_t *de, *fe;
    build_text(ds, N, dv, &db, &de);
    build_text(fs, N, fv, &fb, &fe);
    W5In cols[] = {
        mk_text("cat", db, de, N, dv),
        mk_text("msg", fb, fe, N, fv)
    };
    W5Write w; w5_write_defaults(&w);
    w.vocabulary = 1;
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "text_nulls.vcol");
    must(w5_write(p, cols, 2, &w, e, sizeof e), "text_nulls.vcol", e);
    free(db); free(de); free(fb); free(fe);
    for (int i = 0; i < N; i++) free(own[i]);
}

static void gen_clustered(const char *dir) {
    enum { N = 1500 };
    int64_t k[N], v[N];
    rng_s = 0xCAFEBABE1234ull;
    for (int i = 0; i < N; i++) { k[i] = (int64_t)(rng() % 200); v[i] = i; }
    W5In cols[] = { mk_num("key", 'i', 8, k, N, NULL), mk_num("val", 'i', 8, v, N, NULL) };
    W5Write w; w5_write_defaults(&w);
    w.cluster_by = (const uint8_t *)"key"; w.cluster_len = 3;
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "clustered.vcol");
    must(w5_write(p, cols, 2, &w, e, sizeof e), "clustered.vcol", e);
}

static void gen_dates_decimals_labels(const char *dir) {
    enum { N = 500 };
    int64_t ts[N], dec[N];
    uint32_t ch[N], nom[N], ord[N];
    uint8_t valid[N];
    static const char *l1[] = {"red", "green", "blue", "yellow"};
    static const char *l2[] = {"low", "medium", "high"};
    uint8_t *lb1, *lb2; uint64_t *le1, *le2;
    build_text(l1, 4, NULL, &lb1, &le1);
    build_text(l2, 3, NULL, &lb2, &le2);
    for (int i = 0; i < N; i++) {
        valid[i] = (uint8_t)(i % 17 != 0);
        ts[i] = 1700000000000000LL + (int64_t)i * 60000000LL;
        dec[i] = (int64_t)(i - 250) * 125;
        ch[i] = valid[i] ? (uint32_t)('A' + (i % 26)) : 0;
        nom[i] = valid[i] ? (uint32_t)(i % 4) : 0;
        ord[i] = valid[i] ? (uint32_t)(i % 3) : 0;
    }
    W5In cols[5] = {0};
    cols[0].kind = W5I_DATETIME; cols[0].name = (const uint8_t *)"ts"; cols[0].name_len = 2; cols[0].rows = N; cols[0].values = ts; cols[0].unit = 8; cols[0].valid = valid;
    cols[1].kind = W5I_DECIMAL;  cols[1].name = (const uint8_t *)"price"; cols[1].name_len = 5; cols[1].rows = N; cols[1].values = dec; cols[1].places = 2; cols[1].valid = valid;
    cols[2].kind = W5I_CHAR;     cols[2].name = (const uint8_t *)"grade"; cols[2].name_len = 5; cols[2].rows = N; cols[2].codes = ch; cols[2].valid = valid;
    cols[3].kind = W5I_LABELS;   cols[3].name = (const uint8_t *)"color"; cols[3].name_len = 5; cols[3].rows = N; cols[3].codes = nom; cols[3].lbytes = lb1; cols[3].lends = le1; cols[3].nlevels = 4; cols[3].valid = valid;
    cols[4].kind = W5I_LABELS;   cols[4].name = (const uint8_t *)"prio"; cols[4].name_len = 4; cols[4].rows = N; cols[4].codes = ord; cols[4].lbytes = lb2; cols[4].lends = le2; cols[4].nlevels = 3; cols[4].ordered = 1; cols[4].valid = valid;
    W5Write w; w5_write_defaults(&w);
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "dates_decimals_labels.vcol");
    must(w5_write(p, cols, 5, &w, e, sizeof e), "dates_decimals_labels.vcol", e);
    free(lb1); free(le1); free(lb2); free(le2);
}

static void gen_documents(const char *dir) {
    enum { N = 128 };
    int64_t ids[N];
    const char *docs[N];
    char *own[N];
    for (int i = 0; i < N; i++) {
        ids[i] = i;
        own[i] = (char *)malloc(128);
        snprintf(own[i], 128, "{\"id\":%d,\"name\":\"user_%d\",\"score\":%.2f,\"tags\":[\"a\",\"b%d\"]}", i, i % 16, (double)(i % 50) * 1.5, i % 5);
        docs[i] = own[i];
    }
    uint8_t *db; uint64_t *de;
    build_text(docs, N, NULL, &db, &de);
    W5In cols[2] = {0};
    cols[0] = mk_num("id", 'i', 8, ids, N, NULL);
    cols[1].kind = W5I_DOCS; cols[1].name = (const uint8_t *)"doc"; cols[1].name_len = 3;
    cols[1].rows = N; cols[1].bytes = db; cols[1].ends = de; cols[1].mode = 2;
    cols[1].key = (const uint8_t *)"id"; cols[1].key_len = 2;
    static const uint8_t seed[16] = {'V','C','O','L','D','O','C','S','E','E','D','0','0','0','0','1'};
    W5Write w; w5_write_defaults(&w);
    w.seed = seed;
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "documents.vcol");
    must(w5_write(p, cols, 2, &w, e, sizeof e), "documents.vcol", e);
    free(db); free(de);
    for (int i = 0; i < N; i++) free(own[i]);
}

static void gen_arrays_media(const char *dir) {
    enum { N = 64, H = 16, W = 16 };
    uint8_t imgs[N * H * W];
    float vecs[N * 16];
    for (int i = 0; i < N; i++) {
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                imgs[i * H * W + y * W + x] = (uint8_t)((x * 12 + y * 8 + i * 3) & 255);
        for (int j = 0; j < 16; j++)
            vecs[i * 16 + j] = (float)sin((double)(i + j) * 0.3);
    }
    static const uint8_t png[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13};
    static const uint8_t jpg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1};
    uint8_t *fb = (uint8_t *)malloc(N * 12);
    uint64_t fe[N];
    for (int i = 0; i < N; i++) {
        memcpy(fb + i * 12, (i & 1) ? jpg : png, 12);
        fe[i] = (uint64_t)(i + 1) * 12;
    }
    W5In cols[3] = {0};
    uint32_t img_shape[2] = {H, W}, vec_shape[1] = {16};
    cols[0].kind = W5I_ARRAY; cols[0].name = (const uint8_t *)"img"; cols[0].name_len = 3; cols[0].rows = N;
    cols[0].arr = (W5Arr){0xE1, 'u', 1, imgs, 2, img_shape, NULL, 1, 4.0, 0, 0};
    cols[1].kind = W5I_ARRAY; cols[1].name = (const uint8_t *)"vec"; cols[1].name_len = 3; cols[1].rows = N;
    cols[1].arr = (W5Arr){0xE4, 'f', 4, vecs, 1, vec_shape, NULL, 0, 0.0, 0, 0};
    cols[2].kind = W5I_FILES; cols[2].name = (const uint8_t *)"blob"; cols[2].name_len = 4; cols[2].rows = N;
    cols[2].bytes = fb; cols[2].ends = fe; cols[2].arr.code = 0xE1;
    W5Write w; w5_write_defaults(&w);
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "arrays_media.vcol");
    must(w5_write(p, cols, 3, &w, e, sizeof e), "arrays_media.vcol", e);
    free(fb);
}

static void gen_related(const char *dir) {
    enum { N = 2000 };
    int64_t cust[N], city[N], state[N], a[N], b[N], sum[N];
    rng_s = 0xDEADBEEF42ull;
    for (int i = 0; i < N; i++) {
        cust[i] = (int64_t)(rng() % 20);
        city[i] = cust[i] % 5;
        state[i] = city[i] % 2;
        a[i] = (int64_t)(rng() % 1000);
        b[i] = (int64_t)(rng() % 1000);
        sum[i] = a[i] + b[i];
    }
    W5In cols[] = {
        mk_num("cust", 'i', 8, cust, N, NULL), mk_num("city", 'i', 8, city, N, NULL),
        mk_num("state", 'i', 8, state, N, NULL), mk_num("a", 'i', 8, a, N, NULL),
        mk_num("b", 'i', 8, b, N, NULL), mk_num("sum", 'i', 8, sum, N, NULL)
    };
    W5Write w; w5_write_defaults(&w);
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "related.vcol");
    must(w5_write(p, cols, 6, &w, e, sizeof e), "related.vcol", e);
}

static void gen_hashdir(const char *dir) {
    enum { N = 4096 };
    int64_t id[N];
    const char *keys[N];
    char *own[N];
    rng_s = 0x9988776655443322ull;
    for (int i = 0; i < N; i++) {
        id[i] = (int64_t)rng();
        own[i] = (char *)malloc(32);
        snprintf(own[i], 32, "k-%08x", (uint32_t)(id[i] & 0xFFFFFFFFu));
        keys[i] = own[i];
    }
    uint8_t *kb; uint64_t *ke;
    build_text(keys, N, NULL, &kb, &ke);
    W5In cols[] = {
        mk_num("id", 'i', 8, id, N, NULL),
        mk_text("k", kb, ke, N, NULL)
    };
    static const char *const hd[] = {"id", "k"};
    static const uint8_t seed[16] = {'V','C','O','L','H','D','I','S','E','E','D','0','0','0','0','1'};
    W5Write w; w5_write_defaults(&w);
    w.chunk_bytes = 2048;
    w.hash_dir = hd; w.nhash_dir = 2;
    w.seed = seed;
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "hashdir.vcol");
    must(w5_write(p, cols, 2, &w, e, sizeof e), "hashdir.vcol", e);
    free(kb); free(ke);
    for (int i = 0; i < N; i++) free(own[i]);
}

static void gen_lzma_optimize(const char *dir) {
    static const char *para =
        "The quick brown fox jumps over the lazy dog while the columnar storage format encodes structured tables, "
        "documents, media assets, and dense tensors into a single memory-mappable binary archive with checksums. ";
    enum { N = 40 };
    const char *ps[N];
    char *own[N];
    for (int i = 0; i < N; i++) {
        own[i] = (char *)malloc(1024);
        snprintf(own[i], 1024, "%s%s%s(entry %d) ", para, para, para, i);
        ps[i] = own[i];
    }
    uint8_t *pb; uint64_t *pe;
    build_text(ps, N, NULL, &pb, &pe);
    W5In col = mk_text("prose", pb, pe, N, NULL);
    W5Write w; w5_write_defaults(&w);
    w.optimize = 1;
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "lzma_optimize.vcol");
    must(w5_write(p, &col, 1, &w, e, sizeof e), "lzma_optimize.vcol", e);
    free(pb); free(pe);
    for (int i = 0; i < N; i++) free(own[i]);
}

/* a table with versions, a waiting change and rows appended after them */
static void gen_versions(const char *dir) {
    enum { N = 60 };
    int64_t id[N]; double x[N];
    for (int i = 0; i < N; i++) { id[i] = i; x[i] = i * 0.25; }
    W5In c[2]; memset(c, 0, sizeof c);
    c[0].kind = c[1].kind = W5I_NUMBERS; c[0].name = (const uint8_t *)"id"; c[1].name = (const uint8_t *)"x"; c[0].name_len = 2; c[1].name_len = 1;
    c[0].rows = c[1].rows = N; c[0].nk = 'i'; c[1].nk = 'f'; c[0].nw = c[1].nw = 8; c[0].values = id; c[1].values = x;
    W5Write w; w5_write_defaults(&w);
    char p[512], e[512] = "";
    path_of(p, sizeof p, dir, "versions.vcol");
    must(w5_write(p, c, 2, &w, e, sizeof e), "versions.vcol", e);
    uint64_t rows[3] = {3, 7, 50}, gone[2] = {0, 9}, gen;
    double y[3] = {-1, -2, -3};
    W5In u = c[1]; u.rows = 3; u.values = y;
    w.versioned = 1; w.version_label = "first";
    must(w5_update_rows(p, rows, 3, &u, 1, &w, e, sizeof e), "versions.vcol", e);
    must(w5_compact(p, &w, e, sizeof e), "versions.vcol", e);              /* the change becomes history */
    w.version_label = NULL;
    must(w5_delete_rows(p, gone, 2, &w, e, sizeof e), "versions.vcol", e);  /* this one waits */
    c[0].rows = c[1].rows = 5; w.versioned = 0;
    must(w5_append(p, c, 2, &w, &gen, e, sizeof e), "versions.vcol", e);
}
/* old values as differences, in loose images and in a pack; and a text coded by the slow text model */
static void gen_history(const char *dir) {
    enum { N = 40, LEN = 300 };
    static uint8_t t[N * LEN]; uint64_t ends[N]; int64_t id[N];
    for (int i = 0; i < N; i++) { id[i] = i * 1000003ll; ends[i] = (uint64_t)(i + 1) * LEN; for (int k = 0; k < LEN; k++) t[i * LEN + k] = (uint8_t)('a' + ((unsigned)(i * 7919 + k * k * 31 + k / 7) >> 2) % 26); }
    char p[512], e[512] = "";
    W5Write w; w5_write_defaults(&w);
    W5In c[2]; c[0] = mk_num("id", 'i', 8, id, N, NULL); c[1] = mk_text("t", t, ends, N, NULL);
    path_of(p, sizeof p, dir, "history.vcol");
    must(w5_write(p, c, 2, &w, e, sizeof e), "history.vcol", e);
    w.versioned = 1; w.purge = W5_PURGE_NOW;
    uint64_t rows[N / 2];
    for (int v = 0; v < 12; v++) {
        for (int i = 0; i < N / 2; i++) { rows[i] = (uint64_t)i; id[i] += v - 5; t[i * LEN + (v * 37 + i) % LEN] = 'Z'; }
        c[0].rows = c[1].rows = N / 2;
        must(w5_update_rows(p, rows, N / 2, c, 2, &w, e, sizeof e), "history.vcol", e);
        if (v == 7) { w.versioned = 0; must(w5_versions_pack(p, 0, &w, e, sizeof e), "history.vcol", e); w.versioned = 1; }
    }
    w5_write_defaults(&w); w.optimize = 1; w.vocabulary = 0; w.read_speed = 0.0001;
    path_of(p, sizeof p, dir, "text_model.vcol");
    c[1] = mk_text("t", t, ends, N, NULL);
    must(w5_write(p, &c[1], 1, &w, e, sizeof e), "text_model.vcol", e);
}
/* trees in both orders, with every part a tree can have (SPEC 19.16) */
static void gen_trees(const char *dir) {
    /* rows: 0(1(2, 3), 4(5)); null; no nodes; one node; a chain of 4 */
    static const uint64_t ends[5] = {6, 6, 6, 7, 11}, slot[11] = {0, 1, 0, 7, 4, 2, 0, 0, 9, 3, 1};
    static const uint8_t valid[5] = {1, 0, 1, 1, 1}, nval[11] = {1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1};
    static const int64_t parent[11] = {-1, 0, 1, 1, 0, 4, -1, -1, 0, 1, 2}, mixed[11] = {1, -1, 1, 0, 0, 2, -1, 1, 2, 3, -1}, id[11] = {100, 101, 102, 103, 104, 105, 100, 7, 8, 9, 10};
    static const double size[11] = {0, 1.5, 2, 3.25, 4, 5, 6, 7, 8, 9, 10};
    static const uint32_t kind[11] = {0, 0, 1, 1, 0, 1, 1, 0, 0, 0, 1};
    static const uint8_t lab[] = "dirfile"; static const uint64_t lends[2] = {3, 7};
    static const char *const name[11] = {"root", "src", "", "b.c", "doc", "x.md", "alone", "a", "", "c", "d"};
    uint8_t *nb; uint64_t *ne;
    build_text(name, 11, nval, &nb, &ne);
    W5In f[2] = {mk_num("size", 'f', 8, size, 11, NULL), mk_text("name", nb, ne, 11, nval)}, key = mk_num("key", 'i', 8, id, 11, NULL), k = {0};
    k.name = (const uint8_t *)"kind"; k.name_len = 4; k.kind = W5I_LABELS; k.rows = 11; k.codes = kind; k.lbytes = lab; k.lends = lends; k.nlevels = 2;
    W5TreeIn t[3] = {{0}, {0}, {0}};
    t[0].given = t[1].given = t[2].given = W5TREE_PARENT;
    t[0].parent = parent; t[0].kind = &k; t[0].key = &key; t[0].fields = f; t[0].nfields = 2;
    t[1] = t[0]; t[1].bfs = 1; t[1].reach = 1; t[1].slot = slot;
    t[2] = t[0]; t[2].parent = mixed; t[2].structure = W5TREE_LINK; t[2].reach = 1; t[2].many = 1; t[2].key = NULL;
    W5In in[3];
    memset(in, 0, sizeof in);
    static const char *const names[3] = {"depth", "breadth", "mixed"};
    for (int j = 0; j < 3; j++) { in[j].name = (const uint8_t *)names[j]; in[j].name_len = (uint32_t)strlen(names[j]); in[j].kind = W5I_TREE; in[j].rows = 5; in[j].valid = valid; in[j].ends = ends; in[j].tree = &t[j]; }
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    char p[512], err[512] = "";
    path_of(p, sizeof p, dir, "trees.vcol");
    must(w5_write(p, in, 3, &w, err, sizeof err), "trees.vcol", err);
    free(nb); free(ne);
}

/* one graph with 4 nodes, a null, one without nodes and one with a loop and parallel edges, in every form and direction (SPEC 19.17) */
static void gen_graphs(const char *dir) {
    static const uint64_t ne[4] = {4, 4, 4, 6}, ee[4] = {6, 6, 6, 9};
    static const uint8_t valid[4] = {1, 0, 1, 1}, way[9] = {1, 0, 1, 1, 0, 0, 0, 1, 1};
    static const int64_t s[9] = {2, 0, 1, 2, 0, 2, 1, 0, 0}, d[9] = {3, 2, 2, 0, 1, 3, 1, 1, 1}, id[6] = {10, 11, 12, 13, 10, 11};
    static const double weight[9] = {0.5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5};
    static const uint32_t kind[6] = {0, 1, 0, 1, 1, 0};
    static const uint8_t lab[] = "useritem"; static const uint64_t lends[2] = {4, 8};
    static const char *const names[4] = {"list", "out", "in", "both"};
    W5In key = mk_num("key", 'i', 8, id, 6, NULL), f = mk_num("weight", 'f', 8, weight, 9, NULL), k = {0}, in[4];
    k.name = (const uint8_t *)"kind"; k.name_len = 4; k.kind = W5I_LABELS; k.rows = 6; k.codes = kind; k.lbytes = lab; k.lends = lends; k.nlevels = 2;
    W5GraphIn g[4];
    memset(g, 0, sizeof g); memset(in, 0, sizeof in);
    for (int j = 0; j < 4; j++) {
        g[j].node_ends = ne; g[j].edge_ends = ee; g[j].source = s; g[j].target = d; g[j].form = W5G_LIST + j; g[j].directed = j == 1 ? W5G_UNDIRECTED : j == 2 ? W5G_MIXED : W5G_DIRECTED; g[j].mixed = way;
        g[j].node_key = &key; g[j].node_kind = &k; g[j].edge_fields = &f; g[j].n_edge_fields = 1;
        in[j].name = (const uint8_t *)names[j]; in[j].name_len = (uint32_t)strlen(names[j]); in[j].kind = W5I_GRAPH; in[j].rows = 4; in[j].valid = valid; in[j].graph = &g[j];
    }
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    char p[512], err[512] = "";
    path_of(p, sizeof p, dir, "graphs.vcol");
    must(w5_write(p, in, 4, &w, err, sizeof err), "graphs.vcol", err);
}

/* edges with any number of nodes (SPEC 19.21): the example of the layout, a null, an edge without a node, one with the same node twice; in both forms and all directions */
static void gen_wide(const char *dir) {
    static const uint64_t ne[4] = {4, 4, 4, 6}, ee[4] = {3, 3, 3, 6}, me[6] = {3, 5, 6, 6, 8, 11};
    static const uint8_t valid[4] = {1, 0, 1, 1}, way[6] = {1, 1, 0, 0, 1, 0}, side[11] = {1, 2, 2, 0, 1, 0, 1, 2, 0, 0, 0};
    static const int64_t node[11] = {0, 1, 2, 2, 3, 1, 1, 1, 0, 1, 0}, id[6] = {10, 11, 12, 13, 10, 11};
    static const double part[11] = {0.5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5};
    static const char *const names[3] = {"list", "in", "mixed"};
    W5In key = mk_num("key", 'i', 8, id, 6, NULL), f = mk_num("part", 'f', 8, part, 11, NULL), in[3];
    W5GraphIn g[3];
    memset(g, 0, sizeof g); memset(in, 0, sizeof in);
    for (int j = 0; j < 3; j++) {
        g[j].given = W5G_MEMBERS; g[j].node_ends = ne; g[j].edge_ends = ee; g[j].member_ends = me; g[j].member = node; g[j].side = j == 1 ? side : NULL; g[j].form = j ? W5G_IN : W5G_LIST;
        g[j].directed = j == 0 ? W5G_UNDIRECTED : j == 1 ? W5G_DIRECTED : W5G_MIXED; g[j].mixed = way; g[j].node_key = &key; g[j].member_fields = &f; g[j].n_member_fields = 1;
        in[j].name = (const uint8_t *)names[j]; in[j].name_len = (uint32_t)strlen(names[j]); in[j].kind = W5I_GRAPH; in[j].rows = 4; in[j].valid = valid; in[j].graph = &g[j];
    }
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    char p[512], err[512] = "";
    path_of(p, sizeof p, dir, "wide.vcol");
    must(w5_write(p, in, 3, &w, err, sizeof err), "wide.vcol", err);
}

/* the machine of an order, a null, and a lamp with two states and no functions (SPEC 19.18) */
/* a tree of 300 nodes, itself again, and again with one value changed: its columns are stored in runs (SPEC 19.19) */
static void gen_runs(const char *dir) {
    enum { N = 300 };
    static uint64_t ends[3] = {N, 2 * N, 3 * N};
    static int64_t parent[3 * N], size[3 * N];
    for (int k = 0; k < 3 * N; k++) { const int i = k % N; parent[k] = i ? (i - 1) / 2 : -1; size[k] = (i * 7919) % 1009; }
    size[2 * N + 150] = -1;
    W5In f = mk_num("size", 'i', 8, size, 3 * N, NULL), in = {0};
    W5TreeIn t = {0};
    t.given = W5TREE_PARENT; t.parent = parent; t.fields = &f; t.nfields = 1;
    in.name = (const uint8_t *)"again"; in.name_len = 5; in.kind = W5I_TREE; in.rows = 3; in.ends = ends; in.tree = &t;
    W5Write w = {0};
    char err[256] = "", p[1100];
    w.level = 3; w.read_speed = 1000; w.partition_rows = 1u << 23; w.threads = 1; w.no_sharing = -1;
    path_of(p, sizeof p, dir, "runs.vcol");
    must(w5_write(p, &in, 1, &w, err, sizeof err), "runs.vcol", err);
}
/* ids of nodes and edges with an index (SPEC 19.20): numbers for one row, texts for all rows. */
static void gen_ids(const char *dir) {
    static const uint64_t ends[3] = {4, 4, 7}, edges[3] = {2, 2, 3};
    static const int64_t parent[7] = {-1, 0, 0, 2, -1, 0, 1}, id[7] = {-5, 10, 1ll << 40, 7, 10, -5, 3}, source[3] = {0, 3, 2}, target[3] = {1, 0, 2};
    static const uint8_t has[7] = {1, 1, 0, 1, 1, 1, 1};
    static const char *const name[7] = {"ann", "bob", "", "eve", "bob", "ann", "\xC3\xA4"}, *const road[3] = {"a", "b", "a"};
    uint8_t *nb, *rb; uint64_t *ne, *re;
    build_text(name, 7, has, &nb, &ne); build_text(road, 3, NULL, &rb, &re);
    W5In k = mk_num("key", 'i', 8, id, 7, NULL), n = mk_text("key", nb, ne, 7, has), e = mk_text("key", rb, re, 3, NULL), in[2] = {{0}, {0}};
    W5TreeIn t = {0}; W5GraphIn g = {0};
    t.given = W5TREE_PARENT; t.parent = parent; t.key = &k; t.find = W5IDS_ROW;
    g.given = W5G_PAIRS; g.node_ends = ends; g.edge_ends = edges; g.source = source; g.target = target; g.form = W5G_LIST; g.node_key = &n; g.edge_key = &e; g.node_find = W5IDS_ALL; g.edge_find = W5IDS_ROW;
    in[0].name = (const uint8_t *)"tree"; in[0].name_len = 4; in[0].kind = W5I_TREE; in[0].rows = 3; in[0].ends = ends; in[0].tree = &t;
    in[1].name = (const uint8_t *)"graph"; in[1].name_len = 5; in[1].kind = W5I_GRAPH; in[1].rows = 3; in[1].graph = &g;
    W5Write w = {0};
    char err[256] = "", p[1100];
    w.level = 3; w.read_speed = 1000; w.partition_rows = 1u << 23; w.threads = 1;
    path_of(p, sizeof p, dir, "ids.vcol");
    must(w5_write(p, in, 2, &w, err, sizeof err), "ids.vcol", err);
    free(nb); free(ne); free(rb); free(re);
}
static void gen_machines(const char *dir) {
    static const uint64_t se[3] = {4, 4, 6}, te[3] = {6, 6, 8}, ee[3] = {3, 3, 4}, fe[3] = {3, 3, 3}, ve[3] = {1, 1, 1};
    static const uint8_t valid[3] = {1, 0, 1}, is[6] = {1, 0, 2, 4, 1, 0}, on[8] = {0, 0, 2, 0, 1, 0, 0, 0}, goes[8] = {0, 0, 0, 1, 0, 2, 0, 0}, use[3] = {0, 1, 2}, hv[8] = {0, 0, 0, 0, 1, 0, 0, 0}, re[8] = {0, 0, 0, 0, 1, 0, 0, 0}, none[4] = {1, 0, 0, 0};
    static const int64_t source[8] = {1, 0, 0, -1, 1, 3, 0, 1}, target[8] = {2, 1, 3, -1, 1, -1, 1, 0}, event[8] = {1, 0, -1, 2, -1, 2, 0, 0}, guard[8] = {-1, 0, -1, -1, -1, -1, -1, -1}, action[8] = {1, -1, -1, -1, -1, -1, -1, -1}, enter[6] = {-1, 2, -1, -1, -1, -1}, value[8] = {0, 0, 0, 0, 42, 0, 0, 0}, tries[6] = {0, 3, 0, 0, 0, 0};
    static const uint64_t after[8] = {0, 0, 86400000000000ull, 0, 0, 0, 0, 0}, first[8] = {0, 0, 1, 0, 2, 0, 0, 0};
    static const uint64_t sn[6] = {3, 7, 11, 17, 20, 22}, en[4] = {3, 7, 11, 17}, fn[3] = {6, 11, 17}, vn[1] = {5}, pe[4] = {16, 16, 16, 16}, st[1] = {2};
    W5In name = mk_text("name", (const uint8_t *)"newpaidsentfailedoffon", sn, 6, NULL), ename = mk_text("name", (const uint8_t *)"paysendbackswitch", en, 4, NULL), fname = mk_text("name", (const uint8_t *)"amountstorenotify", fn, 3, NULL), vname = mk_text("name", (const uint8_t *)"total", vn, 1, NULL);
    W5In about = mk_text("about", (const uint8_t *)"{\"amount\":\"f64\"}", pe, 4, NULL), start = mk_text("start", (const uint8_t *)"10", st, 1, NULL), val = mk_num("value", 'i', 8, value, 8, NULL), field = mk_num("tries", 'i', 8, tries, 6, NULL);
    static const uint64_t pend[4] = {16, 16, 16, 16};
    val.valid = hv; about.kind = start.kind = W5I_DOCS; about.ends = pend; about.valid = none;
    W5MachineIn m = {.ends = {se, te, ee, fe, ve}, .unfit = W5SM_ERROR, .failed = W5SM_IGNORE, .state_name = &name, .state_is = is, .enter = enter, .state_fields = &field, .n_state_fields = 1, .source = source, .target = target, .goes = goes, .on = on,
                     .event = event, .guard = guard, .action = action, .value = &val, .after = after, .priority = first, .reenter = re, .event_name = &ename, .payload = &about, .function_name = &fname, .function_for = use, .variable_name = &vname, .variable_start = &start};
    W5In in = {.name = (const uint8_t *)"machine", .name_len = 7, .kind = W5I_MACHINE, .rows = 3, .valid = valid, .machine = &m};
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    char p[512], err[512] = "";
    path_of(p, sizeof p, dir, "machines.vcol");
    must(w5_write(p, &in, 1, &w, err, sizeof err), "machines.vcol", err);
}

/* a class with two methods, one inside of the other, with a catch and constants; a null; a method whose words are not known (SPEC 19.23) */
static void gen_code(const char *dir) {
    static const char text[] = "{\"about\":{\"class\":\"Shop\",\"language\":\"cpython 3.14\"},\"methods\":[{\"id\":\"Shop.total\",\"about\":{\"arguments\":[\"self\"]},\"words\":[[\"seal\",0],[\"int\",0],[\"put local\",1],[\"get local\",0],[\"get attribute\",2],"
        "[\"iter for loop\",0],[\"next\",7],[\"put local\",3],[\"get local\",1],[\"get local\",3],[\"math +\",1],[\"put local\",1],[\"go always\",-6],[\"drop end of loop\",0],[\"drop iterator\",0],[\"get local\",1],[\"return\",0],[\"handler begin\",0],[\"const\",0],[\"drop value\",0],[\"again\",0],[\"const\",1],[\"return\",0]],"
        "\"lines\":[0,2,2,3,3,3,3,3,4,4,4,4,4,3,3,5,5,6,6,6,6,7,7],\"catches\":[[3,6,17,0,0]],\"names\":[\"self\",\"sum\",\"prices\",\"p\"],\"constants\":[{\"method\":1},null,{\"bytes\":\"00ff\"},1.5]},"
        "{\"id\":\"Shop.total.<lambda>\",\"words\":[[\"seal\",0],[\"const\",0],[\"return\",0]],\"constants\":[\"text\"],\"source\":\"lambda: 'text'\"}]}{\"methods\":[{\"id\":\"old\",\"about\":{\"unknown\":\"another language\"}}]}";
    const uint64_t cut = (uint64_t)(strstr(text, "}{\"methods") - text) + 1, ends[3] = {cut, cut, sizeof text - 1};
    static const uint8_t valid[3] = {1, 0, 1};
    W5In t = mk_text("code", (const uint8_t *)text, ends, 3, valid), in; W5Keep k = {0};
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    char p[512], err[512] = "";
    must(w5_nested_json(&t, W5I_CODE, NULL, 0, &in, &k, err, sizeof err), "code.vcol", err);
    path_of(p, sizeof p, dir, "code.vcol");
    must(w5_write(p, &in, 1, &w, err, sizeof err), "code.vcol", err);
    w5b_keep_free(&k);
}

/* struct, complex, fraction, bytes, enum (SPEC 19.24): each from JSON texts, with a null in it */
static void gen_forms(const char *dir) {
    enum { N = 300 };
    static const char *const type[] = {"struct", "enum", "complex", "fraction", "bytes", "bytes"};
    static const char *const form[] = {"{\"fields\":[{\"name\":\"x\",\"type\":\"f8\"},{\"name\":\"city\",\"type\":\"text\"}],\"called\":\"Place\"}", "{\"names\":[\"open\",\"paid\",\"sent\"]}",
        "{\"of\":\"f8\"}", "{\"of\":\"u4\"}", "{\"size\":3}", "{}"};
    static const char *const name[] = {"place", "state", "z", "price", "three", "any"};
    static const char *const states[] = {"\"open\"", "\"paid\"", "\"sent\""}, *const threes[] = {"\"AAEC\"", "\"/wAB\""}, *const anys[] = {"\"\"", "\"AQ==\"", "\"/////w==\""};
    W5In cols[6]; W5Keep k = {0};
    char err[512] = "", p[512], one[96];
    char *text[6];
    static uint64_t ends[6][N];
    static uint8_t valid[N];
    for (int r = 0; r < N; r++) valid[r] = r % 10 != 3;
    for (int c = 0; c < 6; c++) {
        uint64_t at = 0;
        text[c] = (char *)malloc(N * sizeof one);
        for (int r = 0; r < N; r++) {
            if (!valid[r]) snprintf(one, sizeof one, "null");
            else if (c == 0 && r % 7 == 1) snprintf(one, sizeof one, "{\"x\":%d.25,\"city\":null}", r);
            else if (c == 0) snprintf(one, sizeof one, "{\"x\":%d.5,\"city\":\"c%d\"}", r, r % 5);
            else if (c == 2) snprintf(one, sizeof one, "{\"re\":%d.5,\"im\":-%d.0}", r, r % 4);
            else if (c == 3) snprintf(one, sizeof one, "\"%s%d/%d\"", r % 3 == 0 && r ? "-" : "", r, 1 + r % 8);
            else snprintf(one, sizeof one, "%s", c == 1 ? states[r % 3] : c == 4 ? threes[r % 2] : anys[r % 3]);
            const size_t n = strlen(one);
            memcpy(text[c] + at, one, n); at += n; ends[c][r] = at;
        }
        W5In t = mk_text(name[c], (const uint8_t *)text[c], ends[c], N, valid);
        must(w5_form_in(&t, W5F_JSON, type[c], form[c], &cols[c], &k, err, sizeof err), "forms.vcol", err);
    }
    W5Write w = {0};
    w.level = 3; w.read_speed = 100.0; w.partition_rows = 1u << 20; w.threads = 1;
    path_of(p, sizeof p, dir, "forms.vcol");
    must(w5_write(p, cols, 6, &w, err, sizeof err), "forms.vcol", err);
    w5b_keep_free(&k);
    for (int c = 0; c < 6; c++) free(text[c]);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".dmp/conformance";
    gen_numeric(dir);
    gen_text_nulls(dir);
    gen_clustered(dir);
    gen_dates_decimals_labels(dir);
    gen_documents(dir);
    gen_arrays_media(dir);
    gen_related(dir);
    gen_hashdir(dir);
    gen_lzma_optimize(dir);
    gen_versions(dir);
    gen_history(dir);
    gen_trees(dir);
    gen_graphs(dir);
    gen_wide(dir);
    gen_machines(dir);
    gen_runs(dir);
    gen_ids(dir);
    gen_code(dir);
    gen_forms(dir);
    printf("generated 21 conformance vectors in %s\n", dir);
    return 0;
}
