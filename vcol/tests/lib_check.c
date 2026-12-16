/* libvcol check: writes tables of every column type (to a file and to memory), reads them back, and feeds damaged and invalid input to the API.
 * make libcheck   (also under ASan/UBSan: make libcheck SAN="-fsanitize=address,undefined") */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../native/vcol.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define OK(call) do { if ((call) != 0) { fprintf(stderr, "FAIL line %d: %s: %s\n", __LINE__, #call, err); fails++; } } while (0)

enum { N = 100000 };

static uint64_t rng = 88172645463325252ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void fill_text(uint64_t **off, char **txt, uint64_t *len, const uint8_t *valid) {
    static const char *W[] = {"lima", "oslo", "kyiv", "São Paulo", "東京", "", "a much longer string than the others, with some more words in it", "Zürich"};
    uint64_t *o = malloc((N + 1) * 8);
    char *t = malloc((size_t)N * 80);
    uint64_t at = 0;
    for (int i = 0; i < N; i++) {
        o[i] = at;
        const char *w = valid && !valid[i] ? "" : W[next() % 8];
        size_t l = strlen(w);
        memcpy(t + at, w, l);
        at += l;
    }
    o[N] = at;
    *off = o; *txt = t; *len = at;
}

int main(void) {
    char err[400] = {0};
    static int32_t i32[N]; static uint8_t u8[N], boo[N], vld[N], vtxt[N]; static int64_t i64[N], dt[N], dec[N];
    static double f64[N], f64d[N]; static float f32[N]; static uint16_t u16[N];
    for (int i = 0; i < N; i++) {
        i32[i] = (int32_t)(next() % 2000) - 1000;
        u8[i] = (uint8_t)(next() % 7);
        boo[i] = (uint8_t)(next() & 1);
        vld[i] = next() % 5 != 0;
        vtxt[i] = next() % 7 != 0;
        i64[i] = (int64_t)i * 3 - 5;
        dt[i] = 1700000000000LL + (int64_t)(next() % 1000000);
        if (i % 97 == 0) dt[i] = INT64_MIN;
        dec[i] = (int64_t)(next() % 2000000) - 1000000;
        f64[i] = (double)(next() % 100000) / 1000.0;           /* exact in 3 decimals: stored scaled */
        f64d[i] = (double)next() / 1e10 + 0.123456789012345;   /* not decimal */
        f32[i] = (float)(next() % 1000) / 8.0f;
        u16[i] = (uint16_t)(next() % 65536);
    }
    uint64_t *off, *off2; char *txt, *txt2; uint64_t tl, tl2;
    fill_text(&off, &txt, &tl, NULL);
    fill_text(&off2, &txt2, &tl2, vtxt);

    vcol_column cols[] = {
        {"i32", 0, VCOL_INT, 32, 0, 0, N, i32}, {"u8", 0, VCOL_UINT, 8, 0, 0, N, u8}, {"i64", 0, VCOL_INT, 64, 0, 0, N, i64},
        {"u16", 0, VCOL_UINT, 16, 0, 0, N, u16}, {"f32", 0, VCOL_FLOAT, 32, 0, 0, N, f32}, {"f64", 0, VCOL_FLOAT, 64, 0, 0, N, f64},
        {"f64d", 0, VCOL_FLOAT, 64, 0, 0, N, f64d}, {"flag", 0, VCOL_BOOL, 0, 0, 0, N, boo}, {"when", 0, VCOL_DATETIME, 64, 7, 0, N, dt},
        {"price", 0, VCOL_DECIMAL, 64, 0, 2, N, dec}, {"city", 0, VCOL_TEXT, 0, 0, 0, N, NULL, NULL, off, txt, tl},
        {"nul_i32", 0, VCOL_INT, 32, 0, 0, N, i32, vld}, {"nul_f64", 0, VCOL_FLOAT, 64, 0, 0, N, f64d, vld},
        {"nul_city", 0, VCOL_TEXT, 0, 0, 0, N, NULL, vtxt, off2, txt2, tl2},
    };
    int nc = (int)(sizeof cols / sizeof cols[0]);

    for (int pass = 0; pass < 4; pass++) {            /* 0 file, 1 memory, 2 memory with the zero profile, 3 memory clustered by i32 */
        vcol_table *t = vcol_table_new(N);
        for (int i = 0; i < nc; i++) OK(vcol_table_add(t, &cols[i], err, sizeof err));
        vcol_options o;
        vcol_options_default(&o);
        o.zero = pass == 2;
        o.cluster_by = pass == 3 ? "i32" : NULL;
        vcol_file *f = NULL;
        void *buf = NULL;
        uint64_t len = 0;
        if (pass == 0) {
            uint64_t sz = 0;
            OK(vcol_write_path(t, "lib_check.vcol", &o, &sz, err, sizeof err));
            f = vcol_open_path("lib_check.vcol", 0, err, sizeof err);
        } else {
            OK(vcol_write_mem(t, &o, &buf, &len, err, sizeof err));
            CHECK(buf && len > 100);
            f = vcol_open_mem(buf, len, 0, err, sizeof err);
        }
        vcol_table_free(t);
        if (!f) { fprintf(stderr, "open failed: %s\n", err); fails++; continue; }
        CHECK(vcol_nrows(f) == N && vcol_ncols(f) == (uint32_t)nc);
        OK(vcol_verify(f, err, sizeof err));
        for (int i = 0; i < nc; i++) {
            vcol_info in;
            CHECK(vcol_info_get(f, i, &in) == 0 && strcmp(in.name, cols[i].name) == 0 && vcol_find(f, cols[i].name) == i);
            CHECK(in.type == cols[i].type);
            CHECK(in.nullable == (cols[i].valid != NULL));
            vcol_column c;
            OK(vcol_read(f, i, &c, err, sizeof err));
            CHECK(c.n == N && c.type == cols[i].type);
            const vcol_column *w = &cols[i];
            if (w->type == VCOL_TEXT) {
                const uint8_t *vv = w->valid;
                for (int r = 0; r < N; r++) {
                    int isv = !vv || vv[r];
                    CHECK(!c.valid || c.valid[r] == isv);
                    if (isv) { uint64_t a = w->offsets[r], b = w->offsets[r + 1]; CHECK(c.offsets[r + 1] - c.offsets[r] == b - a && memcmp(c.text + c.offsets[r], w->text + a, b - a) == 0); }
                    else CHECK(c.offsets[r + 1] == c.offsets[r]);
                    if (fails > 20) break;
                }
            } else {
                size_t isz = w->type == VCOL_BOOL ? 1 : w->type == VCOL_DECIMAL || w->type == VCOL_DATETIME ? 8 : (size_t)w->bits / 8;
                for (int r = 0; r < N; r++) {
                    int isv = !w->valid || w->valid[r];
                    if (c.valid) CHECK(c.valid[r] == isv);
                    if (isv) { CHECK(memcmp((char *)c.data + isz * r, (char *)w->data + isz * r, isz) == 0); }
                    if (fails > 20) break;
                }
                CHECK(w->valid ? c.valid != NULL : 1);
            }
            vcol_column_free(&c);
        }
        uint32_t two[] = {3, 0};
        vcol_column cc[2];
        OK(vcol_read_columns(f, two, 2, cc, 0, 0, err, sizeof err));
        CHECK(memcmp(cc[0].data, u16, sizeof u16) == 0 && memcmp(cc[1].data, i32, sizeof i32) == 0);
        vcol_column_free(&cc[0]); vcol_column_free(&cc[1]);
        vcol_close(f);
        if (pass == 1) {                                 /* damage: every single flipped byte of a sample is rejected or read consistently, never a crash */
            uint8_t *m = buf;
            int bad = 0;
            for (uint64_t k = 0; k < len; k += len / 997 + 1) {
                m[k] ^= 0x41;
                vcol_file *g = vcol_open_mem(m, len, 0, err, sizeof err);
                if (g) {
                    for (uint32_t i = 0; i < vcol_ncols(g); i++) { vcol_column c; if (vcol_read(g, i, &c, err, sizeof err) == 0) vcol_column_free(&c); else { bad++; break; } }
                    vcol_close(g);
                } else bad++;
                m[k] ^= 0x41;
            }
            CHECK(bad > 500);
            CHECK(vcol_open_mem(m, len - 1, 0, err, sizeof err) == NULL);
            CHECK(vcol_open_mem(m, 10, 0, err, sizeof err) == NULL);
        }
        vcol_free(buf);
    }

    /* dictionary form: read it back from a file written in flat form, write it in dictionary form, compare */
    {
        vcol_table *t = vcol_table_new(N);
        OK(vcol_table_add(t, &cols[10], err, sizeof err));
        OK(vcol_table_add(t, &cols[13], err, sizeof err));
        void *buf; uint64_t len;
        OK(vcol_write_mem(t, NULL, &buf, &len, err, sizeof err));
        vcol_table_free(t);
        vcol_file *f = vcol_open_mem(buf, len, 0, err, sizeof err);
        vcol_column d[2];
        uint32_t ix[2] = {0, 1};
        OK(vcol_read_columns(f, ix, 2, d, 0, VCOL_DICTIONARY, err, sizeof err));
        CHECK(d[0].ids && d[0].dict_n == 8 && d[0].offsets[d[0].dict_n] == d[0].text_len);
        for (int r = 0; r < N; r++) {
            uint64_t a0 = d[0].offsets[d[0].ids[r]], b0 = d[0].offsets[d[0].ids[r] + 1];
            CHECK(b0 - a0 == off[r + 1] - off[r] && memcmp(d[0].text + a0, txt + off[r], b0 - a0) == 0);
            if (fails > 20) break;
        }
        vcol_table *t2 = vcol_table_new(N);
        vcol_column in0 = d[0], in1 = d[1];
        in0.name = "x"; in1.name = "y"; in0.name_len = in1.name_len = 0;
        OK(vcol_table_add(t2, &in0, err, sizeof err));
        OK(vcol_table_add(t2, &in1, err, sizeof err));
        void *buf2; uint64_t len2;
        OK(vcol_write_mem(t2, NULL, &buf2, &len2, err, sizeof err));
        vcol_table_free(t2);
        vcol_file *g = vcol_open_mem(buf2, len2, 0, err, sizeof err);
        vcol_column e;
        OK(vcol_read(g, 0, &e, err, sizeof err));
        CHECK(e.offsets[N] == off[N] && memcmp(e.text, txt, off[N]) == 0);
        vcol_column_free(&e);
        d[0].ids[5] = 99;                                  /* an id outside the dictionary is refused */
        vcol_table *t3 = vcol_table_new(N);
        CHECK(vcol_table_add(t3, &d[0], err, sizeof err) == -1 && strstr(err, "outside"));
        vcol_table_free(t3);
        vcol_column_free(&d[0]); vcol_column_free(&d[1]);
        vcol_close(f); vcol_close(g); vcol_free(buf); vcol_free(buf2);
    }

    /* invalid input to the writer */
    {
        vcol_table *t = vcol_table_new(4);
        int32_t x[4] = {1, 2, 3, 4};
        vcol_column a = {"a", 0, VCOL_INT, 32, 0, 0, 4, x};
        CHECK(vcol_table_add(t, &a, err, sizeof err) == 0);
        CHECK(vcol_table_add(t, &a, err, sizeof err) == -1 && strstr(err, "duplicate"));
        vcol_column s = a; s.n = 3; s.name = "short";
        CHECK(vcol_table_add(t, &s, err, sizeof err) == -1);
        vcol_column b = a; b.name = "b"; b.bits = 12;
        CHECK(vcol_table_add(t, &b, err, sizeof err) == -1);
        vcol_column e = a; e.name = "";
        CHECK(vcol_table_add(t, &e, err, sizeof err) == -1);
        uint64_t o[5] = {0, 1, 2, 3, 4};
        char bad[] = {'a', (char)0xFF, 'c', 'd'};
        vcol_column tx = {"t", 0, VCOL_TEXT, 0, 0, 0, 4, NULL, NULL, o, bad, 4};
        CHECK(vcol_table_add(t, &tx, err, sizeof err) == -1 && strstr(err, "UTF-8"));
        uint64_t o2[5] = {0, 3, 2, 3, 4};
        char ok[] = "abcd";
        tx.text = ok; tx.offsets = o2;
        CHECK(vcol_table_add(t, &tx, err, sizeof err) == -1 && strstr(err, "decrease"));
        uint64_t o3[5] = {0, 1, 2, 3, 9};
        tx.offsets = o3;
        CHECK(vcol_table_add(t, &tx, err, sizeof err) == -1);
        char two[] = "a\xC3\xA9";                          /* "aé" cut between the two bytes of é */
        uint64_t o4[5] = {0, 2, 2, 3, 3};
        tx.text = two; tx.offsets = o4; tx.text_len = 3;
        CHECK(vcol_table_add(t, &tx, err, sizeof err) == -1 && strstr(err, "inside a character"));
        vcol_options op;
        vcol_options_default(&op);
        op.cluster_by = "nope";
        void *buf; uint64_t len;
        CHECK(vcol_write_mem(t, &op, &buf, &len, err, sizeof err) == -1 && strstr(err, "cluster_by"));
        op.cluster_by = NULL; op.level = 99;
        CHECK(vcol_write_mem(t, &op, &buf, &len, err, sizeof err) == -1);
        vcol_table_free(t);
        vcol_table *z = vcol_table_new(0);
        CHECK(vcol_write_mem(z, NULL, &buf, &len, err, sizeof err) == -1);
        vcol_table_free(z);
    }
    CHECK(vcol_open_path("/nonexistent/file.vcol", 0, err, sizeof err) == NULL);
    remove("lib_check.vcol");
    free(off); free(txt); free(off2); free(txt2);
    if (fails) { fprintf(stderr, "%d checks failed\n", fails); return 1; }
    printf("lib-ok\n");
    return 0;
}
