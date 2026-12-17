/* libFuzzer harness for the WRITER: the input decides a table (row count, column types, null patterns, value patterns, text), the write options (level, threads,
 * encodings, raw text, clustering) and where the spill writer cuts the rows. The table is written in memory (v9t_write) and through the spill writer (v9s) and
 * the two files must be byte for byte equal; the file must pass verify; and reading it back (libvcol, which restores the row order) must give every input value
 * (nulls aside, whose stored value is unspecified). Any crash, sanitizer report, difference or failed round trip is a finding.
 * Build: make fuzzw9 (clang). Scratch files go to $TMPDIR (or the current directory). */
#define _GNU_SOURCE
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../native/vcol.h"
#include "../native/vcol9_read.h"
#include "../native/vcol9_write.h"

#define MAXC 6
#define FAIL(msg) do { fprintf(stderr, "FUZZ FINDING: %s (line %d): %s\n", msg, __LINE__, err); abort(); } while (0)

typedef struct { const uint8_t *p; size_t n, i; uint64_t s; } In;
static uint8_t in_u8(In *r) { uint8_t b = r->n ? r->p[r->i % r->n] : 0; r->i++; return b; }
static uint64_t in_rnd(In *r) {                                  /* xorshift seeded by the input bytes; mutations of the input change the stream */
    if (!r->s) { r->s = 0x9E3779B97F4A7C15ull; for (size_t k = 0; k < r->n && k < 64; k++) r->s = (r->s ^ r->p[k]) * 0x100000001B3ull; if (!r->s) r->s = 1; }
    r->s ^= r->s << 13; r->s ^= r->s >> 7; r->s ^= r->s << 17;
    return r->s;
}

typedef struct {
    int kind, dtype, unit, nullable, mode;
    uint32_t isz;
    uint8_t *data, *valid;
    int64_t *offs; uint8_t *text; size_t tcap;
    char name[8];
} Col;

static const uint32_t ISZ[12] = {0, 1, 2, 4, 8, 1, 2, 4, 8, 4, 8, 2};
static const char ALPHA[] = "abcdefghij klm\xc3\xa9\xce\xb4\xf0\x9f\x98\x80\xe2\x82\xac";      /* ASCII, then complete UTF-8 characters below */
static const char *const GLYPH[] = {"a", "b", "c", "d", "e", "f", " ", "-", "_", "\xc3\xa9", "\xce\xb4", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "0", "9", "Z"};

static void gen_col(In *r, Col *c, uint64_t n, int idx) {
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "c%d", idx);
    uint8_t sel = in_u8(r);
    uint8_t k = sel % 10;
    c->mode = (sel >> 4) % 6;                                    /* 0 constant, 1 ramp, 2 low cardinality, 3 random, 4 sparse (rare exceptions), 5 runs */
    c->nullable = (in_u8(r) % 3) == 0;
    if (k < 4) { c->kind = V9T_NUM; c->dtype = 1 + (int)(in_u8(r) % 8); }          /* signed and unsigned integers, 8 to 64 bits */
    else if (k < 6) { c->kind = V9T_NUM; c->dtype = 9 + (int)(in_u8(r) % 3); }     /* f4, f8, f2 */
    else if (k == 6) c->kind = V9T_BOOL;
    else if (k == 7) { c->kind = V9T_DATETIME; c->unit = (int)(in_u8(r) % 10); }
    else c->kind = V9T_TEXT_ARROW;
    if (c->kind == V9T_TEXT_ARROW) {
        c->offs = malloc((n + 1) * 8);
        size_t len = 0, cap = n * 4 + 64;
        c->text = malloc(cap);
        uint32_t pool = c->mode == 2 ? 1 + in_u8(r) % 9 : 0;
        for (uint64_t i = 0; i < n; i++) {
            c->offs[i] = (int64_t)len;
            uint64_t v = in_rnd(r);
            uint32_t glyphs = c->mode == 0 ? 3 : (uint32_t)(v % 9);
            uint64_t seed = c->mode == 0 ? 7 : pool ? v % pool : (c->mode == 1 ? i : v >> 8);
            for (uint32_t g = 0; g < glyphs; g++) {
                const char *s = GLYPH[(seed + g * 5) % 16];
                size_t l = strlen(s);
                if (len + l + 8 > cap) { cap = cap * 2 + l + 64; c->text = realloc(c->text, cap); }
                memcpy(c->text + len, s, l);
                len += l;
            }
        }
        c->offs[n] = (int64_t)len;
        (void)ALPHA;
    } else {
        c->isz = c->kind == V9T_BOOL ? 1 : c->kind == V9T_DATETIME ? 8 : ISZ[c->dtype];
        c->data = calloc(n + 1, c->isz);
        uint64_t base = in_rnd(r), step = in_rnd(r) % 1000 + 1, run = 1 + in_u8(r) % 40, pool = 1 + in_u8(r) % 12, cur = base;
        for (uint64_t i = 0; i < n; i++) {
            uint64_t v;
            switch (c->mode) {
            case 0: v = base; break;
            case 1: v = base + i * step; break;
            case 2: v = (in_rnd(r) % pool) * step + base; break;
            case 3: v = in_rnd(r); break;
            case 4: v = in_rnd(r) % 97 == 0 ? in_rnd(r) : base; break;
            default: if (i % run == 0) cur = in_rnd(r); v = cur; break;
            }
            uint8_t *d = c->data + i * c->isz;
            if (c->kind == V9T_BOOL) d[0] = (uint8_t)(v & 1);
            else if (c->kind == V9T_DATETIME) {
                int64_t t = (int64_t)(v >> 1) % 4000000000000ll;
                if (in_rnd(r) % 23 == 0) t = INT64_MIN;                        /* NaT */
                memcpy(d, &t, 8);
            } else if (c->dtype == 10) {                                       /* f8: decimals, huge values, specials */
                double x = ((v >> 3) % 3 == 0) ? (double)(int64_t)(v % 2000000) / 100.0 : ((v >> 3) % 3 == 1 ? (double)(int64_t)v : *(double *)&v);
                if ((v & 0x3F) == 5) x = NAN; else if ((v & 0x3F) == 6) x = -0.0; else if ((v & 0x3F) == 7) x = INFINITY;
                memcpy(d, &x, 8);
            } else if (c->dtype == 9) {
                float x = ((v >> 3) & 1) ? (float)(int64_t)(v % 100000) / 8.0f : *(float *)&(uint32_t){(uint32_t)v};
                if ((v & 0x3F) == 5) x = NAN;
                memcpy(d, &x, 4);
            } else if (c->dtype == 11) memcpy(d, &v, 2);                       /* any binary16 pattern */
            else {
                if (c->dtype == 8) v &= 0x7FFFFFFFFFFFFFFFull;                 /* 64-bit unsigned values stay below 2^63 (libvcol contract) */
                memcpy(d, &v, c->isz);
            }
        }
    }
    if (c->nullable) {
        c->valid = malloc(n + 1);
        uint32_t every = 2 + in_u8(r) % 9;
        for (uint64_t i = 0; i < n; i++) c->valid[i] = (in_rnd(r) % every) != 0;
    }
}

static void free_col(Col *c) { free(c->data); free(c->valid); free(c->offs); free(c->text); }

static int same_file(const char *a, const char *b) {
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    int ok = fa && fb;
    while (ok) {
        int x = fgetc(fa), y = fgetc(fb);
        if (x != y) ok = 0;
        if (x == EOF || y == EOF) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return ok;
}

static char dir[512];
static void workdir(void) {
    if (dir[0]) return;
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/vcolfuzzw-XXXXXX", t && *t ? t : ".");
    if (!mkdtemp(dir)) { perror("mkdtemp"); exit(1); }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 4) return 0;
    workdir();
    In r = {data, size, 0, 0};
    uint8_t sz = in_u8(&r);
    uint64_t n = (sz & 7) < 4 ? 1 + in_u8(&r) % 40 : (sz & 7) < 6 ? 1 + (uint64_t)in_u8(&r) * 16 : (sz & 7) == 6 ? 1 + (uint64_t)in_u8(&r) * 97 : 1 + (uint64_t)in_u8(&r) * 211;      /* mostly small; up to about 54,000 rows (several 64 KiB blocks) */
    uint32_t nc = 1 + in_u8(&r) % MAXC;
    Col col[MAXC];
    V9TCol t[MAXC];
    char err[512] = "";
    for (uint32_t i = 0; i < nc; i++) {
        gen_col(&r, &col[i], n, (int)i);
        t[i] = (V9TCol){col[i].name, (uint32_t)strlen(col[i].name), col[i].kind, col[i].dtype, col[i].unit, col[i].data, col[i].valid, NULL, col[i].offs, col[i].text, 0, 0};
    }
    uint8_t ob = in_u8(&r);
    V9TOpts o;
    memset(&o, 0, sizeof o);
    int level = 1 + ob % 4;
    o.w = (V9WOpts){ob & 0x80 ? -1 : level, ob & 0x80 ? -1 : level, -1, (int)((ob >> 3) & 7), 1 + (uint32_t)((ob >> 6) & 1)};
    o.raw_text = (ob >> 2) & 1;
    o.scale_level = 3;
    o.cluster_col = -1;
    uint8_t cb = in_u8(&r);
    if (cb & 1) { uint32_t ci = (cb >> 1) % nc; if (col[ci].kind == V9T_NUM || col[ci].kind == V9T_DATETIME) o.cluster_col = (int)ci; }
    char a[600], b[600];
    snprintf(a, sizeof a, "%s/mem.vcol", dir);
    snprintf(b, sizeof b, "%s/spill.vcol", dir);
    uint64_t size_a = 0, size_b = 0;
    if (v9t_write(a, t, nc, n, &o, &size_a, err, sizeof err) != 0) FAIL("write failed");
    {   /* the spill writer, fed in three chunks (cuts at multiples of 8), every physical column through mapped temporary files */
        setenv("VCOL_SPILL_MB", "1", 1);
        V9TOpts so = o;
        so.spill_above = 1;
        V9Spill *s = v9s_open(b, &so);
        if (!s) FAIL("spill open failed");
        uint64_t c1 = (n / 3) & ~7ull, c2 = (2 * n / 3) & ~7ull, cut[4] = {0, c1, c2, n};
        for (int part = 0; part < 3; part++) {
            uint64_t lo = cut[part], m = cut[part + 1] - lo;
            if (!m) continue;
            V9TCol q[MAXC];
            for (uint32_t i = 0; i < nc; i++) {
                q[i] = t[i];
                if (t[i].data) q[i].data = (const uint8_t *)t[i].data + lo * col[i].isz;
                if (t[i].valid) q[i].valid = t[i].valid + lo;
                if (t[i].offsets) q[i].offsets = t[i].offsets + lo;
            }
            if (v9s_push(s, q, nc, m, err, sizeof err) != 0) { v9s_abort(s); FAIL("spill push failed"); }
        }
        if (v9s_finish(s, &size_b, err, sizeof err) != 0) FAIL("spill finish failed");
    }
    if (size_a != size_b || !same_file(a, b)) FAIL("the spill writer and the in-memory writer wrote different files");
    {   /* verify, then read every column back through the public C library and compare */
        vcol_file *f = vcol_open_path(a, 0, err, sizeof err);
        if (!f) FAIL("cannot open the file just written");
        if (vcol_verify(f, err, sizeof err) != 0) FAIL("verify failed on a file the writer produced");
        if (vcol_nrows(f) != n || vcol_ncols(f) != nc) FAIL("row or column count differs");
        for (uint32_t i = 0; i < nc; i++) {
            int64_t ix = vcol_find(f, col[i].name);
            if (ix < 0) FAIL("column missing");
            vcol_column out;
            memset(&out, 0, sizeof out);
            if (vcol_read(f, (uint32_t)ix, &out, err, sizeof err) != 0) FAIL("read failed");
            for (uint64_t k = 0; k < n; k++) {
                int want_valid = !col[i].valid || col[i].valid[k];
                if (col[i].kind == V9T_DATETIME && !col[i].valid) { int64_t tv; memcpy(&tv, col[i].data + k * 8, 8); if (tv == INT64_MIN) want_valid = 0; }
                if (out.valid && !out.valid[k] && want_valid) FAIL("a value came back null");
                if (!want_valid) { if (out.valid && out.valid[k] && col[i].kind != V9T_DATETIME) FAIL("a null came back as a value"); continue; }
                if (col[i].kind == V9T_TEXT_ARROW) {
                    int64_t wl = col[i].offs[k + 1] - col[i].offs[k];
                    int64_t gl = (int64_t)(out.offsets[k + 1] - out.offsets[k]);
                    if (wl != gl || memcmp(col[i].text + col[i].offs[k], out.text + out.offsets[k], (size_t)wl) != 0) FAIL("text differs");
                } else if (col[i].kind == V9T_NUM && col[i].dtype >= 9 && out.bits == 64 && col[i].dtype != 10) {
                    FAIL("unexpected widening");
                } else if (col[i].kind == V9T_NUM && col[i].dtype == 10) {
                    if (memcmp(col[i].data + k * 8, (uint8_t *)out.data + k * 8, 8) != 0) FAIL("f8 differs");
                } else {
                    uint32_t w = col[i].isz;
                    if (col[i].kind == V9T_BOOL) { if ((col[i].data[k] != 0) != (((uint8_t *)out.data)[k] != 0)) FAIL("bool differs"); }
                    else if (memcmp(col[i].data + k * w, (uint8_t *)out.data + k * w, w) != 0) FAIL("value differs");
                }
            }
            vcol_column_free(&out);
        }
        vcol_close(f);
    }
    for (uint32_t i = 0; i < nc; i++) free_col(&col[i]);
    unlink(a);
    unlink(b);
    return 0;
}
