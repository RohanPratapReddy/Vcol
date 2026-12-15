/* Stress test for native/vcol9_engine.c, built with TSan / ASan:  engine_check INPUT.vcol WORKDIR
 * Concurrent optimistic and pessimistic publishers, client threads sharing one engine (fetch, jobs, take, column reads, cache), lock deadlock. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../native/vcol9_engine.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #c, err); exit(1); } } while (0)
static const char *input, *ds;
static int writers = 6, per = 3;
static char err[512];

static void copy_to(const char *dst) {
    FILE *a = fopen(input, "rb"), *b = fopen(dst, "wb");
    char buf[1 << 16];
    size_t n;
    if (!a || !b) { perror("copy"); exit(1); }
    while ((n = fread(buf, 1, sizeof buf, a)) > 0) fwrite(buf, 1, n, b);
    fclose(a);
    fclose(b);
}

static void *writer(void *a) {
    long w = (long)a;
    char e[512], p[1024];
    for (int j = 0; j < per; j++) {
        snprintf(p, sizeof p, "%s/.cp-%ld-%d.part", ds, w, j);
        copy_to(p);
        uint64_t v;
        uint32_t r;
        if (v9e_publish(ds, p, (int)((w + j) & 1), -1, 60000, 100000, &v, &r, e, sizeof e)) { fprintf(stderr, "publish: %s\n", e); exit(1); }
    }
    return NULL;
}

static V9File *ref;
static V9Engine *eng;
static uint64_t per_file;
static uint32_t col_month, col_id, col_x;
static uint64_t want_one, *r1;     /* reference answer, computed once (a V9File handle is not shared between threads) */
static double *ref_x;
static uint32_t col_w;
static uint32_t *ref_ids;                /* ids of column w at the reference rows */
static const uint8_t *ref_tab;           /* string table of w in the reference file */
static uint32_t ref_cnt;

static void *client(void *a) {
    long c = (long)a;
    char e[512];
    V9Pred p = {col_month, 0, 5, 0};
    uint64_t *rows = NULL, cnt = 0;
    uint32_t ns = v9e_nsegments(eng);
    for (int it = 0; it < 6; it++) {
        if (v9e_fetch(eng, &p, 1, &rows, &cnt, e, sizeof e) || cnt != want_one * ns) { fprintf(stderr, "fetch %s\n", e); exit(1); }
        for (uint64_t i = 1; i < cnt; i++) if (rows[i] <= rows[i - 1]) { fprintf(stderr, "not ascending\n"); exit(1); }
        double *x = malloc(cnt * 8 + 8);
        if (v9e_take(eng, col_x, rows, cnt, x, cnt * 8, e, sizeof e)) { fprintf(stderr, "take %s\n", e); exit(1); }
        double *xr = ref_x;
        for (uint64_t i = 0; i < cnt; i++) if (x[i] != xr[i % want_one]) { fprintf(stderr, "take value\n"); exit(1); }
        {   /* strings: gathered by the engine, compared with the reference table; lookups of the first row's string in every segment */
            uint64_t *off = NULL, dlen = 0;
            uint8_t *dat = NULL;
            if (v9e_take_text(eng, col_w, rows, cnt, &off, &dat, &dlen, e, sizeof e)) { fprintf(stderr, "take_text %s\n", e); exit(1); }
            for (uint64_t i = 0; i < cnt; i++) {
                uint32_t id = ref_ids[i % want_one], a0, b0;
                memcpy(&a0, ref_tab + 4 * (uint64_t)id, 4);
                memcpy(&b0, ref_tab + 4 * ((uint64_t)id + 1), 4);
                if (off[i + 1] - off[i] != b0 - a0 || memcmp(dat + off[i], ref_tab + 4ull * (ref_cnt + 1ull) + a0, b0 - a0)) { fprintf(stderr, "string differs\n"); exit(1); }
            }
            v9_free(off); v9_free(dat);
            if (want_one) {
                uint32_t id = ref_ids[0], a0, b0;
                memcpy(&a0, ref_tab + 4 * (uint64_t)id, 4);
                memcpy(&b0, ref_tab + 4 * ((uint64_t)id + 1), 4);
                int64_t idx[64];
                if (v9e_text_find(eng, col_w, ref_tab + 4ull * (ref_cnt + 1ull) + a0, b0 - a0, idx, e, sizeof e)) { fprintf(stderr, "find %s\n", e); exit(1); }
                for (uint32_t k = 0; k < ns; k++) if (idx[k] != (int64_t)id) { fprintf(stderr, "find result\n"); exit(1); }
                if (v9e_text_find(eng, col_w, (const uint8_t *)"no such word", 12, idx, e, sizeof e)) exit(1);
                for (uint32_t k = 0; k < ns; k++) if (idx[k] != -1) { fprintf(stderr, "find absent\n"); exit(1); }
            }
        }
        free(x); v9_free(rows);
        uint32_t segs[3] = {(uint32_t)(c % ns), (uint32_t)((c + 1) % ns), (uint32_t)((c + 2) % ns)}, np[3] = {1, 1, 1};
        V9Pred ps[3] = {p, p, p};
        uint64_t *rr[3], cc[3];
        if (v9e_fetch_jobs(eng, 3, segs, ps, np, rr, cc, e, sizeof e)) { fprintf(stderr, "jobs %s\n", e); exit(1); }
        for (int k = 0; k < 3; k++) { if (cc[k] != want_one || (cc[k] && rr[k][0] != r1[0] + (uint64_t)segs[k] * per_file)) { fprintf(stderr, "jobs result\n"); exit(1); } v9_free(rr[k]); }
        int64_t *ids = malloc(per_file * ns * 8);
        if (v9e_read_column(eng, col_id, ids, per_file * ns * 8, e, sizeof e)) { fprintf(stderr, "col %s\n", e); exit(1); }
        for (uint64_t i = 0; i < per_file * ns; i += 997) if (ids[i] != (int64_t)(i % per_file)) { fprintf(stderr, "id value\n"); exit(1); }
        free(ids);
    }
    return NULL;
}

static int ra, rb;
static pthread_barrier_t bar;
static void *dl(void *a) {
    long w = (long)a;
    char e[512];
    int t = v9e_txn_begin();
    const char *first = w == 0 ? "A" : "B", *second = w == 0 ? "B" : "A";
    char p1[1024], p2[1024];
    snprintf(p1, sizeof p1, "%s/../%s", ds, first);
    snprintf(p2, sizeof p2, "%s/../%s", ds, second);
    int r = v9e_lock(t, p1, 10000, e, sizeof e);
    pthread_barrier_wait(&bar);
    if (!r) r = v9e_lock(t, p2, 10000, e, sizeof e);
    (w == 0 ? &ra : &rb)[0] = r;
    v9e_unlock_all(t);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: engine_check INPUT.vcol WORKDIR\n"); return 2; }
    input = argv[1];
    char dsb[1024], tmp[1024];
    snprintf(dsb, sizeof dsb, "%s/ds", argv[2]);
    ds = dsb;
    mkdir(argv[2], 0777);
    snprintf(tmp, sizeof tmp, "%s/A", argv[2]); mkdir(tmp, 0777);
    snprintf(tmp, sizeof tmp, "%s/B", argv[2]); mkdir(tmp, 0777);
    CHECK(v9e_dataset_init(ds, err, sizeof err) == 0);
    pthread_t th[16];
    for (long w = 0; w < writers; w++) pthread_create(&th[w], NULL, writer, (void *)w);
    for (int w = 0; w < writers; w++) pthread_join(th[w], NULL);
    ref = v9_open_path(input, 0, err, sizeof err);
    CHECK(ref);
    per_file = v9_nrows(ref);
    col_month = (uint32_t)v9_find_col(ref, "month", 5);
    col_id = (uint32_t)v9_find_col(ref, "id", 2);
    col_x = (uint32_t)v9_find_col(ref, "x", 1);
    col_w = (uint32_t)v9_find_col(ref, "w", 1);
    {
        V9Pred p = {col_month, 0, 5, 0};
        CHECK(v9_fetch(ref, &p, 1, &r1, &want_one, err, sizeof err) == 0);
        ref_x = malloc(want_one * 8 + 8);
        CHECK(v9_take(ref, col_x, r1, want_one, ref_x, want_one * 8, err, sizeof err) == 0);
        uint64_t tl;
        CHECK(v9_text_table(ref, col_w, &ref_tab, &tl, err, sizeof err) == 0);
        ref_cnt = v9_col_count(ref, col_w);
        int isz = v9_col_itemsize(ref, col_w);
        uint8_t *raw = malloc(want_one * (uint64_t)isz + 8);
        ref_ids = malloc(want_one * 4 + 4);
        CHECK(v9_take(ref, col_w, r1, want_one, raw, want_one * (uint64_t)isz, err, sizeof err) == 0);
        for (uint64_t i = 0; i < want_one; i++) ref_ids[i] = isz == 1 ? raw[i] : isz == 2 ? ((uint16_t *)(void *)raw)[i] : ((uint32_t *)(void *)raw)[i];
        free(raw);
    }
    for (int cache = 0; cache < 2; cache++) {
        eng = v9e_open(ds, 4, cache ? (64u << 20) : 0, 0, err, sizeof err);
        CHECK(eng);
        CHECK(v9e_version(eng) == (uint64_t)(1 + writers * per));
        CHECK(v9e_nsegments(eng) == (uint32_t)(writers * per));
        CHECK(v9e_nrows(eng) == per_file * (uint64_t)(writers * per));
        for (long c = 0; c < 8; c++) pthread_create(&th[c], NULL, client, (void *)c);
        for (int c = 0; c < 8; c++) pthread_join(th[c], NULL);
        uint64_t st[8];
        v9e_stats(eng, st);
        if (cache) CHECK(st[0] > 0 && st[1] > 0);
        v9e_cache_clear(eng);
        v9e_close(eng);
    }
    for (int cache = 0; cache < 2; cache++) {   /* warm-up: handles, shared CRC flags, dictionaries, string tables, cached columns; then concurrent clients */
        eng = v9e_open(ds, 4, cache ? (64u << 20) : 0, 0, err, sizeof err);
        CHECK(eng);
        V9EWarm w1, w2;
        CHECK(v9e_warm(eng, 1, 0.5, NULL, 0, &w1, err, sizeof err) == 0);
        CHECK(w1.handles == 4 * (uint64_t)v9e_nsegments(eng) && w1.blocks > 0);
        if (cache) CHECK(w1.cols > 0 && w1.bytes > 0); else CHECK(w1.cols == 0);
        CHECK(v9e_warm(eng, 1, 0.5, NULL, 0, &w2, err, sizeof err) == 0);          /* a second warm-up finds everything loaded and frees nothing twice */
        CHECK(w2.handles == w1.handles);
        for (long c = 0; c < 8; c++) pthread_create(&th[c], NULL, client, (void *)c);
        for (int c = 0; c < 8; c++) pthread_join(th[c], NULL);
        v9e_close(eng);
    }
    {   /* background verification runs next to the clients, and the preferred column is cached first */
        eng = v9e_open(ds, 4, 64u << 20, 0, err, sizeof err);
        CHECK(eng);
        CHECK(v9e_verify_background(eng) == 0);
        uint32_t pref[1] = {col_w};
        V9EWarm w;
        CHECK(v9e_warm(eng, 0, 0.001, pref, 1, &w, err, sizeof err) == 0);   /* a tiny fraction: only what fits, nothing breaks */
        for (long c = 0; c < 8; c++) pthread_create(&th[c], NULL, client, (void *)c);
        for (int c = 0; c < 8; c++) pthread_join(th[c], NULL);
        int st;
        char msg[256];
        for (int i = 0; i < 6000 && (st = v9e_verify_state(eng, msg, sizeof msg)) == 0; i++) usleep(10000);
        CHECK(v9e_verify_state(eng, msg, sizeof msg) == 1);
        v9e_close(eng);
    }
    {   /* a warm-up repeated while clients query the same engine: the write lock keeps them apart */
        eng = v9e_open(ds, 4, 64u << 20, 0, err, sizeof err);
        CHECK(eng);
        for (long c = 0; c < 8; c++) pthread_create(&th[c], NULL, client, (void *)c);
        for (int k = 0; k < 6; k++) { V9EWarm w; CHECK(v9e_warm(eng, k & 1, 0.5, NULL, 0, &w, err, sizeof err) == 0); }
        for (int c = 0; c < 8; c++) pthread_join(th[c], NULL);
        v9e_close(eng);
    }
    {   /* queries by name: translation to physical values happens in C */
        eng = v9e_open(ds, 4, 16u << 20, 0, err, sizeof err);
        CHECK(eng);
        uint32_t ns = v9e_nsegments(eng);
        V9ColInfo ci;
        CHECK(v9e_col_find(eng, "month", 5, &ci) == 0 && ci.index == col_month);
        CHECK(v9e_col_find(eng, "no such", 7, &ci) != 0);
        V9Where w[3] = {{"month", 5, V9W_INT, 5, 0, NULL, 0}, {"month", 5, V9W_INT, 99999, 0, NULL, 0}, {"month", 5, V9W_FLOAT, 0, 5.0, NULL, 0}};
        uint32_t nw[3] = {1, 1, 1};
        uint64_t *rows[3], cnt[3];
        CHECK(v9e_query_many(eng, 3, nw, w, rows, cnt, err, sizeof err) == 0);
        CHECK(cnt[0] == want_one * ns && cnt[1] == 0 && cnt[2] == cnt[0]);
        for (int q = 0; q < 3; q++) v9_free(rows[q]);
        V9Where bad = {"nonexistent", 11, V9W_INT, 1, 0, NULL, 0};
        uint32_t one = 1;
        CHECK(v9e_query_many(eng, 1, &one, &bad, rows, cnt, err, sizeof err) != 0);
        V9Where never = {"month", 5, V9W_NEVER, 0, 0, NULL, 0};
        CHECK(v9e_query_many(eng, 1, &one, &never, rows, cnt, err, sizeof err) == 0 && cnt[0] == 0);
        uint32_t zero = 0;
        CHECK(v9e_query_many(eng, 1, &zero, NULL, rows, cnt, err, sizeof err) == 0 && cnt[0] == v9e_nrows(eng));
        v9_free(rows[0]);
        v9e_close(eng);
    }
    uint32_t removed;
    CHECK(v9e_vacuum(ds, 3, &removed, err, sizeof err) == 0 && removed == 0);
    snprintf(tmp, sizeof tmp, "%s/A", argv[2]); /* deadlock: two threads, opposite order */
    pthread_barrier_init(&bar, NULL, 2);
    pthread_create(&th[0], NULL, dl, (void *)0);
    pthread_create(&th[1], NULL, dl, (void *)1);
    pthread_join(th[0], NULL);
    pthread_join(th[1], NULL);
    CHECK((ra == 0 && rb == V9E_DEADLOCK) || (rb == 0 && ra == V9E_DEADLOCK));
    v9_free(r1);
    free(ref_x);
    free(ref_ids);
    v9_close(ref);
    puts("engine-ok");
    return 0;
}
