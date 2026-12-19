/* Round-trip test of the C logical layer (v9t_write), built with ASan / TSan:  table_check WORKDIR
 * Writes tables with numbers, nulls, bools, datetimes (with NaT), decimal doubles (scaled), plain doubles, text from Arrow buffers and from UCS4,
 * with and without clustering, at several sizes and thread counts. Reopens each file, verifies it and compares every logical value
 * (through the permutation column when rows were clustered). */
#define _GNU_SOURCE
#include <unistd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../native/vcol9_read.h"
#include "../native/vcol9_write.h"

static char err[512];
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, #c, err); exit(1); } } while (0)

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

enum { C_I32N, C_U16, C_DEC, C_DECN, C_F64, C_F32, C_BOOL, C_BOOLN, C_DT, C_TXA, C_TXAN, C_TXU, C_TXHI, C_COUNT };
static const char *NAMES[C_COUNT] = {"i32n", "u16", "dec", "decn", "f64", "f32", "bool", "booln", "dt", "txa", "txan", "txu", "txhi"};

typedef struct {
    int32_t *i32; uint8_t *i32v; uint16_t *u16; double *dec, *decn, *f64; uint8_t *decnv; float *f32; uint8_t *b, *bn, *bnv; int64_t *dt;
    int64_t *ao, *ano; uint8_t *ab, *anb, *anv;        /* arrow text: offsets / bytes / valid */
    uint32_t *u; uint32_t uw;                          /* UCS4 */
    int64_t *ho; uint8_t *hb;                          /* high cardinality */
} Data;

static const char *WORDS[] = {"alpha", "", "b\xc3\xa9ta", "gamma", "\xce\xb4", "\xf0\x9f\x98\x80 smile", "a", "ab", "abc", "z"};

static void put_word(uint8_t **b, size_t *cap, int64_t *len, const char *w, size_t wl) {
    if ((size_t)*len + wl + 16 > *cap) { *cap = *cap * 2 + wl + 4096; *b = realloc(*b, *cap); }
    memcpy(*b + *len, w, wl);
    *len += (int64_t)wl;
}

static void gen(Data *d, uint64_t n) {
    memset(d, 0, sizeof *d);
    d->i32 = malloc(n * 4 + 8); d->i32v = malloc(n + 8); d->u16 = malloc(n * 2 + 8); d->dec = malloc(n * 8 + 8); d->decn = malloc(n * 8 + 8); d->decnv = malloc(n + 8);
    d->f64 = malloc(n * 8 + 8); d->f32 = malloc(n * 4 + 8); d->b = malloc(n + 8); d->bn = malloc(n + 8); d->bnv = malloc(n + 8); d->dt = malloc(n * 8 + 8);
    d->ao = malloc((n + 1) * 8); d->ano = malloc((n + 1) * 8); d->anb = NULL; d->ab = NULL; d->anv = malloc(n + 8);
    d->uw = 6; d->u = calloc(n * 6 + 6, 4); d->ho = malloc((n + 1) * 8);
    size_t cap1 = 0, cap2 = 0, cap3 = 0;
    int64_t l1 = 0, l2 = 0, l3 = 0;
    uint8_t *hb = NULL;
    for (uint64_t i = 0; i < n; i++) {
        d->i32v[i] = rnd() % 5 != 0;
        d->i32[i] = (int32_t)(rnd() % 2000) - 1000;
        d->u16[i] = (uint16_t)(rnd() % 40);
        d->dec[i] = (double)(int64_t)(rnd() % 100000) / 100.0;
        d->decnv[i] = rnd() % 4 != 0;
        d->decn[i] = (double)(int64_t)(rnd() % 5000) / 10.0;
        d->f64[i] = (double)(rnd() >> 11) / 9007199254740992.0 * 1000.0;
        if (i % 211 == 0) d->f64[i] = NAN;
        d->f32[i] = (float)(rnd() % 1000) / 4.0f;
        d->b[i] = rnd() % 3 == 0;
        d->bnv[i] = rnd() % 6 != 0;
        d->bn[i] = rnd() % 2;
        d->dt[i] = rnd() % 11 == 0 ? INT64_MIN : (int64_t)(rnd() % 100000000);
        d->ao[i] = l1;
        const char *w = WORDS[rnd() % 10];
        put_word(&d->ab, &cap1, &l1, w, strlen(w));
        d->ano[i] = l2;
        d->anv[i] = rnd() % 5 != 0;
        w = WORDS[rnd() % 10];
        put_word(&d->anb, &cap2, &l2, w, strlen(w));
        w = WORDS[rnd() % 10];
        size_t wl = strlen(w);
        /* UCS4 needs code points, so build from the UTF-8 of the word (decode) */
        uint32_t cp[8]; int nc = 0;
        for (size_t k = 0; k < wl;) {
            unsigned char c = (unsigned char)w[k];
            if (c < 0x80) { cp[nc++] = c; k += 1; }
            else if (c < 0xE0) { cp[nc++] = ((c & 31u) << 6) | ((unsigned char)w[k + 1] & 63u); k += 2; }
            else if (c < 0xF0) { cp[nc++] = ((c & 15u) << 12) | (((unsigned char)w[k + 1] & 63u) << 6) | ((unsigned char)w[k + 2] & 63u); k += 3; }
            else { cp[nc++] = ((c & 7u) << 18) | (((unsigned char)w[k + 1] & 63u) << 12) | (((unsigned char)w[k + 2] & 63u) << 6) | ((unsigned char)w[k + 3] & 63u); k += 4; }
        }
        for (int k = 0; k < nc && k < 6; k++) d->u[i * 6 + (uint64_t)k] = cp[k];
        d->ho[i] = l3;
        char buf[40];
        int bl = snprintf(buf, sizeof buf, "k%llu_%s", (unsigned long long)(rnd() % (n / 2 + 1)), i % 17 ? "x" : "");
        put_word(&hb, &cap3, &l3, buf, (size_t)bl);
    }
    d->ao[n] = l1; d->ano[n] = l2; d->ho[n] = l3;
    d->hb = hb;
    if (!d->ab) d->ab = malloc(8);
    if (!d->anb) d->anb = malloc(8);
    if (!d->hb) d->hb = malloc(8);
}

static void freed(Data *d) {
    free(d->i32); free(d->i32v); free(d->u16); free(d->dec); free(d->decn); free(d->decnv); free(d->f64); free(d->f32); free(d->b); free(d->bn); free(d->bnv); free(d->dt);
    free(d->ao); free(d->ano); free(d->ab); free(d->anb); free(d->anv); free(d->u); free(d->ho); free(d->hb);
}

static void ucs4_str(const uint32_t *u, uint32_t w, char *out) {
    size_t o = 0;
    uint32_t len = w;
    while (len && !u[len - 1]) len--;
    for (uint32_t k = 0; k < len; k++) {
        uint32_t c = u[k];
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xF0 | c >> 18); out[o++] = (char)(0x80 | ((c >> 12) & 63)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = 0;
}

static uint64_t col_index(V9File *f, const char *nm) { int64_t i = v9_find_col(f, nm, (uint32_t)strlen(nm)); CHECK(i >= 0); return (uint64_t)i; }

static uint8_t *readcol(V9File *f, uint32_t c, uint64_t n) {
    uint64_t bytes = n * (uint64_t)(v9_col_dtype(f, c) == 1 || v9_col_dtype(f, c) == 5 ? 1 : v9_col_dtype(f, c) == 2 || v9_col_dtype(f, c) == 6 ? 2 :
                                    v9_col_dtype(f, c) == 3 || v9_col_dtype(f, c) == 7 || v9_col_dtype(f, c) == 9 ? 4 : 8);
    uint8_t *p = malloc(bytes + 8);
    CHECK(v9_read_column(f, c, p, bytes, err, sizeof err) == 0);
    return p;
}

static uint64_t getu(const uint8_t *p, int dt, uint64_t i) {
    switch (dt) { case 1: case 5: return p[i]; case 2: case 6: return ((const uint16_t *)(const void *)p)[i]; case 3: case 7: case 9: return ((const uint32_t *)(const void *)p)[i]; default: return ((const uint64_t *)(const void *)p)[i]; }
}

static void roundtrip(const char *dir, uint64_t n, int level, uint32_t threads, int cluster, int raw_text) {
    Data d;
    if (getenv("TC_V")) fprintf(stderr, "n=%llu level=%d threads=%u cluster=%d raw=%d\n", (unsigned long long)n, level, threads, cluster, raw_text);
    gen(&d, n);
    V9TCol c[C_COUNT];
    memset(c, 0, sizeof c);
    for (int i = 0; i < C_COUNT; i++) { c[i].name = NAMES[i]; c[i].name_len = (uint32_t)strlen(NAMES[i]); }
    c[C_I32N] = (V9TCol){NAMES[C_I32N], 4, V9T_NUM, 3, 0, d.i32, d.i32v, NULL, NULL, NULL, 0};
    c[C_U16] = (V9TCol){NAMES[C_U16], 3, V9T_NUM, 6, 0, d.u16, NULL, NULL, NULL, NULL, 0};
    c[C_DEC] = (V9TCol){NAMES[C_DEC], 3, V9T_NUM, 10, 0, d.dec, NULL, NULL, NULL, NULL, 0};
    c[C_DECN] = (V9TCol){NAMES[C_DECN], 4, V9T_NUM, 10, 0, d.decn, d.decnv, NULL, NULL, NULL, 0};
    c[C_F64] = (V9TCol){NAMES[C_F64], 3, V9T_NUM, 10, 0, d.f64, NULL, NULL, NULL, NULL, 0};
    c[C_F32] = (V9TCol){NAMES[C_F32], 3, V9T_NUM, 9, 0, d.f32, NULL, NULL, NULL, NULL, 0};
    c[C_BOOL] = (V9TCol){NAMES[C_BOOL], 4, V9T_BOOL, 0, 0, d.b, NULL, NULL, NULL, NULL, 0};
    c[C_BOOLN] = (V9TCol){NAMES[C_BOOLN], 5, V9T_BOOL, 0, 0, d.bn, d.bnv, NULL, NULL, NULL, 0};
    c[C_DT] = (V9TCol){NAMES[C_DT], 2, V9T_DATETIME, 0, 6, d.dt, NULL, NULL, NULL, NULL, 0};
    c[C_TXA] = (V9TCol){NAMES[C_TXA], 3, V9T_TEXT_ARROW, 0, 0, NULL, NULL, NULL, d.ao, d.ab, 0};
    uint8_t *bits = calloc(n / 8 + 2, 1);
    for (uint64_t i = 0; i < n; i++) if (d.anv[i]) bits[i >> 3] |= (uint8_t)(1u << (i & 7));
    c[C_TXAN] = (V9TCol){NAMES[C_TXAN], 4, V9T_TEXT_ARROW, 0, 0, NULL, NULL, bits, d.ano, d.anb, 0};
    c[C_TXU] = (V9TCol){NAMES[C_TXU], 3, V9T_TEXT_UCS4, 0, 0, d.u, NULL, NULL, NULL, NULL, d.uw};
    c[C_TXHI] = (V9TCol){NAMES[C_TXHI], 4, V9T_TEXT_ARROW, 0, 0, NULL, NULL, NULL, d.ho, d.hb, 0};
    char path[1024];
    snprintf(path, sizeof path, "%s/tt.vcol", dir);
    V9TOpts o;
    memset(&o, 0, sizeof o);
    o.w = (V9WOpts){level, level, -1, V9W_BSS | V9W_DELTA | V9W_BITS, threads};
    o.raw_text = raw_text; o.cluster_col = cluster; o.scale_level = 6;
    uint64_t size = 0;
    CHECK(v9t_write(path, c, C_COUNT, n, &o, &size, err, sizeof err) == 0);
    {   /* the spill writer, fed in three chunks, gives the same file */
        static const int ISZ[11] = {0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8};
        char sp[1100];
        snprintf(sp, sizeof sp, "%s/sp.vcol", dir);
        setenv("VCOL_SPILL_MB", "1", 1);                                        /* reordered columns go through mapped temporary files */
        V9Spill *s = v9s_open(sp, &o);
        CHECK(s);
        uint64_t cut[4] = {0, (n / 3) & ~7ull, (2 * n / 3) & ~7ull, n};
        for (int part = 0; part < 3; part++) {
            uint64_t a = cut[part], m = cut[part + 1] - a;
            V9TCol q[C_COUNT];
            for (int i = 0; i < C_COUNT; i++) {
                q[i] = c[i];
                uint64_t w = c[i].kind == V9T_NUM ? (uint64_t)ISZ[c[i].dtype] : c[i].kind == V9T_DATETIME ? 8 : c[i].kind == V9T_BOOL ? 1 : c[i].kind == V9T_TEXT_UCS4 ? 4ull * c[i].width : 0;
                if (c[i].data) q[i].data = (const uint8_t *)c[i].data + a * w;
                if (c[i].valid) q[i].valid = c[i].valid + a;
                if (c[i].valid_bits) q[i].valid_bits = c[i].valid_bits + a / 8;
                if (c[i].offsets) q[i].offsets = c[i].offsets + a;
            }
            CHECK(v9s_push(s, q, C_COUNT, m, err, sizeof err) == 0);
        }
        uint64_t ssize = 0;
        {
            CHECK(v9s_finish(s, &ssize, err, sizeof err) == 0 && ssize == size);
            FILE *fa = fopen(path, "rb"), *fb = fopen(sp, "rb");
            CHECK(fa && fb);
            for (uint64_t k = 0; k < size; k++) CHECK(fgetc(fa) == fgetc(fb));
            fclose(fa); fclose(fb);
        }
        unlink(sp);
    }
    V9File *f = v9_open_path(path, 0, err, sizeof err);
    CHECK(f);
    CHECK(v9_nrows(f) == n);
    CHECK(v9_verify(f, err, sizeof err) == 0);
    uint32_t *perm = NULL;
    /* the permutation column is called "\0perm" */
    uint64_t nc = v9_ncols(f);
    if (cluster >= 0) {
        int64_t pi = v9_find_col(f, "\0perm", 5);
        CHECK(pi >= 0 && v9_col_kind(f, (uint32_t)pi) == V9_PERM);
        perm = (uint32_t *)readcol(f, (uint32_t)pi, n);
        uint8_t *seen = calloc(n + 1, 1);
        for (uint64_t i = 0; i < n; i++) { CHECK(perm[i] < n && !seen[perm[i]]); seen[perm[i]] = 1; }
        free(seen);
    }
    (void)nc;
#define SRC(i) (perm ? (uint64_t)perm[i] : (i))
    for (int ci = 0; ci < C_COUNT; ci++) {
        uint32_t col = (uint32_t)col_index(f, NAMES[ci]);
        uint32_t vcol = v9_col_valid(f, col);
        uint8_t *valid = vcol != V9_NO_COL ? readcol(f, vcol, n) : NULL;
        uint8_t *raw = readcol(f, col, n);
        int dt = v9_col_dtype(f, col);
        const uint8_t *tab = NULL; uint64_t tlen = 0; uint32_t cnt = 0;
        if (v9_col_kind(f, col) == V9_TEXT) { CHECK(v9_text_table(f, col, &tab, &tlen, err, sizeof err) == 0); cnt = v9_col_count(f, col); }
        int sorted_ok = 1;
        for (uint64_t i = 0; i < n; i++) {
            uint64_t s = SRC(i);
            int ev = 1;                                   /* expected validity */
            switch (ci) { case C_I32N: ev = d.i32v[s]; break; case C_DECN: ev = d.decnv[s]; break; case C_BOOLN: ev = d.bnv[s]; break; case C_TXAN: ev = d.anv[s]; break; default: break; }
            if (valid) CHECK((valid[i] != 0) == (ev != 0)); else CHECK(ev);
            if (!ev) continue;
            uint64_t v = getu(raw, dt, i);
            switch (ci) {
            case C_I32N: CHECK((int32_t)v == d.i32[s]); break;
            case C_U16: CHECK(v == d.u16[s]); break;
            case C_DEC: case C_DECN: {
                double e = ci == C_DEC ? d.dec[s] : d.decn[s], g;
                if (v9_col_kind(f, col) == V9_SCALED) { int64_t m = (int64_t)v; double p = 1; for (int k = 0; k < v9_col_param(f, col); k++) p *= 10; g = (double)m / p; }
                else memcpy(&g, &v, 8);
                CHECK(memcmp(&g, &e, 8) == 0);
                break;
            }
            case C_F64: { double e = d.f64[s]; CHECK(memcmp(&v, &e, 8) == 0); break; }
            case C_F32: { float e = d.f32[s]; uint32_t u32 = (uint32_t)v; CHECK(memcmp(&u32, &e, 4) == 0); break; }
            case C_BOOL: CHECK(v == (uint64_t)(d.b[s] != 0)); break;
            case C_BOOLN: CHECK(v == (uint64_t)(d.bn[s] != 0)); break;
            case C_DT: CHECK((int64_t)v == d.dt[s]); break;
            default: {
                CHECK(v < cnt);
                uint32_t a, b;
                memcpy(&a, tab + 4 * v, 4); memcpy(&b, tab + 4 * (v + 1), 4);
                const uint8_t *body = tab + 4ull * (cnt + 1ull);
                const char *want; size_t wl; char ubuf[64];
                if (ci == C_TXA) { want = (const char *)d.ab + d.ao[s]; wl = (size_t)(d.ao[s + 1] - d.ao[s]); }
                else if (ci == C_TXAN) { want = (const char *)d.anb + d.ano[s]; wl = (size_t)(d.ano[s + 1] - d.ano[s]); }
                else if (ci == C_TXHI) { want = (const char *)d.hb + d.ho[s]; wl = (size_t)(d.ho[s + 1] - d.ho[s]); }
                else { ucs4_str(d.u + s * d.uw, d.uw, ubuf); want = ubuf; wl = strlen(ubuf); }
                CHECK(b - a == wl && memcmp(body + a, want, wl) == 0);
                break;
            }
            }
        }
        (void)sorted_ok;
        free(valid); free(raw);
    }
    /* clustered: the key column must come out ordered (valid values ascending, nulls last) */
    if (cluster == C_U16) {
        uint32_t col = (uint32_t)col_index(f, "u16");
        uint8_t *raw = readcol(f, col, n);
        for (uint64_t i = 1; i < n; i++) CHECK(getu(raw, v9_col_dtype(f, col), i - 1) <= getu(raw, v9_col_dtype(f, col), i));
        free(raw);
    }
    free(perm); free(bits);
    v9_close(f);
    freed(&d);
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: table_check WORKDIR\n"); return 2; }
    mkdir(argv[1], 0777);
    CHECK(v9w_available());
    static const uint64_t sizes[] = {1, 2, 97, 5000, 120000, 300001};
    for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
        uint64_t n = sizes[s];
        roundtrip(argv[1], n, 6, 4, -1, 0);
        roundtrip(argv[1], n, 3, 1, C_U16, 0);
        roundtrip(argv[1], n, 3, 6, C_TXAN, 0);
        if (n <= 120000) {
            roundtrip(argv[1], n, -1, 3, C_TXHI, 1);              /* zero profile + raw text */
            roundtrip(argv[1], n, 1, 2, C_DECN, 0);
            roundtrip(argv[1], n, 1, 2, C_DT, 0);
            roundtrip(argv[1], n, 1, 2, C_F64, 0);
            roundtrip(argv[1], n, 1, 2, C_BOOLN, 0);
        }
    }
    puts("table-ok");
    return 0;
}
