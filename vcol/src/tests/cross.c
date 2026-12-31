/* Reads version 5 files with both readers, the main one (src/backend/vcol.c) and the independent checker (src/backend/utils/checks/check.c), and requires the same
 * verdict and the same bytes everywhere: open, info, model kinds, every column's metadata, spaces, metadata parts 5 and 6, every partition (v5_part),
 * every column's rows (whole and a few random ranges, with the same call on both) and verify. A file one reader refuses must be refused by the other.
 *
 *   cross FILE...            files by path (v5_open / v5c_open)
 *   cross --fuzz FILE...     the same through v5_open_buf / v5c_open_buf, as the fuzz harness does
 * Exit status: 0 when both agree on every file, 1 otherwise; every disagreement is printed. Refusals that come from a size limit of the main reader only
 * (MAIN_LIMITS below) are counted apart and are not disagreements. Build: see the Makefile.
 * src/tests/fuzz/fuzz.c includes this file (FUZZ_CROSS) with V5_CROSS_NO_MAIN. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../backend/vcol.h"
#include "../backend/utils/checks/check.h"

#define CROSS_MAX_READ (64ull << 20)          /* larger reads are left out (in pieces they are still compared) */

typedef struct { const char *name; int bad; int quiet; } Cross;

/* The main reader has size limits that the format (and v5py.py, which the checker follows) does not have; a file it refuses with one of these messages while the
 * checker reads it is counted apart, not as a disagreement. */
static const char *const MAIN_LIMITS[] = {"a row is too large", "too many partitions", "a chunk is larger than the size limit"};
static uint64_t main_limits;

static int main_limit(const char *e) {
    for (size_t i = 0; i < sizeof MAIN_LIMITS / sizeof *MAIN_LIMITS; i++) if (strstr(e, MAIN_LIMITS[i])) return 1;
    return 0;
}

static void differ(Cross *x, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void differ(Cross *x, const char *fmt, ...) {
    x->bad++;
    if (x->quiet) return;
    va_list a;
    va_start(a, fmt);
    printf("%s: ", x->name);
    vprintf(fmt, a);
    printf("\n");
    fflush(stdout);
    va_end(a);
}

static uint64_t reads_same, reads_refused, bytes_same;
static uint64_t rnd_state = 88172645463325252ull;
static uint64_t rnd(void) { rnd_state ^= rnd_state << 13; rnd_state ^= rnd_state >> 7; rnd_state ^= rnd_state << 17; return rnd_state; }

static void cmp_read(Cross *x, V5File *f, V5cFile *g, uint32_t col, uint64_t width, const uint64_t *s, const uint64_t *n, uint64_t k, const char *what) {
    uint64_t total = 0;
    for (uint64_t i = 0; i < k; i++) total += n[i];
    if (width && total > CROSS_MAX_READ / width) return;
    uint64_t size = total * width;
    uint8_t *a = (uint8_t *)malloc(size ? size : 1), *b = (uint8_t *)malloc(size ? size : 1);
    char e1[300] = "", e2[300] = "";
    if (!a || !b) { free(a); free(b); return; }
    int r1 = v5_read(f, col, s, n, k, a, size, e1, sizeof e1), r2 = v5c_read(g, col, s, n, k, b, size, e2, sizeof e2);
    if (r1 && !r2 && main_limit(e1)) main_limits++;
    else if (!r1 != !r2) differ(x, "column %u, %s rows %llu+%llu: main %s, checker %s", col, what, (unsigned long long)s[0], (unsigned long long)n[0], r1 ? e1 : "reads", r2 ? e2 : "reads");
    else if (r1) reads_refused++;
    else if (!memcmp(a, b, size)) { reads_same++; bytes_same += size; }
    else {
        uint64_t i = 0;
        while (a[i] == b[i]) i++;
        differ(x, "column %u, %s rows %llu+%llu: other bytes (first at byte %llu: %02x vs %02x)", col, what, (unsigned long long)s[0], (unsigned long long)n[0], (unsigned long long)i, a[i], b[i]);
    }
    free(a); free(b);
}

/* compares two open files; returns the number of disagreements */
static int cross_files(Cross *x, V5File *f, V5cFile *g) {
    uint64_t i1[8], i2[8];
    v5_info(f, i1); v5c_info(g, i2);
    if (memcmp(i1, i2, sizeof i1)) { differ(x, "info differs"); return x->bad; }
    for (uint32_t m = 0; m <= i1[4]; m++) if (v5_model_kind(f, m) != v5c_model_kind(g, m)) differ(x, "model %u: kind %u vs %u", m, v5_model_kind(f, m), v5c_model_kind(g, m));
    for (uint32_t s = 0; s <= i1[3]; s++) {
        uint64_t a[3] = {0}, b[3] = {0};
        int r1 = v5_space(f, s, a), r2 = v5c_space(g, s, b);
        if (r1 != r2 || memcmp(a, b, sizeof a)) differ(x, "space %u differs", s);
    }
    for (uint32_t k = 4; k < 8; k++) {
        uint64_t l1, l2;
        const uint8_t *p1 = v5_extra(f, k, &l1), *p2 = v5c_extra(g, k, &l2);
        if (!p1 != !p2 || l1 != l2 || (p1 && memcmp(p1, p2, l1))) differ(x, "metadata part %u differs", k);
    }
    for (uint32_t i = 0; i <= i1[1]; i++) {
        V5Col a; V5cCol b;
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        int r1 = v5_col(f, i, &a), r2 = v5c_col(g, i, &b);
        if (r1 != r2) { differ(x, "column %u: v5_col %d vs %d", i, r1, r2); continue; }
        if (r1) continue;
        uint32_t t1, t2;
        memcpy(&t1, &a.target, 4); memcpy(&t2, &b.target, 4);
        if (a.name_len != b.name_len || memcmp(a.name, b.name, a.name_len) || a.extra_len != b.extra_len || memcmp(a.extra, b.extra, a.extra_len) || a.rows != b.rows ||
            a.width != b.width || a.nulls != b.nulls || a.dtype != b.dtype || a.elem != b.elem || a.parent != b.parent || a.space != b.space || a.parts != b.parts ||
            a.role != b.role || a.rank != b.rank || a.quality != b.quality || a.order != b.order || a.stages != b.stages || t1 != t2) {
            differ(x, "column %u: metadata differs", i);
            continue;
        }
        for (uint32_t k = 0; k <= a.parts; k++) {
            V5Part p; V5cPart q; char e1[300] = "", e2[300] = "";
            int s1 = v5_part(f, i, k, &p, e1, sizeof e1), s2 = v5c_part(g, i, k, &q, e2, sizeof e2);
            if (s1 && !s2 && main_limit(e1)) main_limits++;
            else if (!s1 != !s2) differ(x, "column %u, partition %u: main %s, checker %s", i, k, s1 ? e1 : "gives it", s2 ? e2 : "gives it");
            else if (!s1 && (p.first != q.first || p.rows != q.rows || p.chunks != q.chunks || p.levels != q.levels || p.flags != q.flags || p.grain != q.grain || p.chunk != q.chunk ||
                             p.ncols != q.ncols || p.tables_len != q.tables_len || memcmp(p.tables, q.tables, p.tables_len)))
                differ(x, "column %u, partition %u differs", i, k);
        }
        uint64_t s = 0, n = a.rows;
        cmp_read(x, f, g, i, a.width, &s, &n, 1, "all");
        for (int t = 0; t < 4 && a.rows; t++) {
            uint64_t ss[2], nn[2];
            ss[0] = rnd() % a.rows; nn[0] = rnd() % (a.rows - ss[0] + 1);
            ss[1] = rnd() % a.rows; nn[1] = t & 1 ? 1 : rnd() % (a.rows - ss[1] + 1);
            cmp_read(x, f, g, i, a.width, ss, nn, t < 2 ? 1 : 2, "some");
        }
        uint64_t past = a.rows, one = 1;
        cmp_read(x, f, g, i, a.width, &past, &one, 1, "past the end");
    }
    char e1[300] = "", e2[300] = "";
    int v1 = v5_verify(f, e1, sizeof e1), v2 = v5c_verify(g, e2, sizeof e2);
    if (v1 && !v2 && main_limit(e1)) main_limits++;
    else if (!v1 != !v2) differ(x, "verify: main %s, checker %s", v1 ? e1 : "passes", v2 ? e2 : "passes");
    return x->bad;
}

/* opens with both and compares; buf NULL: by path */
static int cross_one(Cross *x, const char *path, const uint8_t *buf, uint64_t len) {
    char e1[300] = "", e2[300] = "";
    int prof = 2 | V5_KNOWS;
    V5File *f = buf ? v5_open_buf(buf, len, prof, e1, sizeof e1) : v5_open(path, 0, 0, prof, e1, sizeof e1);
    V5cFile *g = buf ? v5c_open_buf(buf, len, prof, e2, sizeof e2) : v5c_open(path, 0, 0, prof, e2, sizeof e2);
    if (!f && g && main_limit(e1)) main_limits++;
    else if (!f != !g) differ(x, "open: main %s, checker %s", f ? "accepts" : e1, g ? "accepts" : e2);
    else if (f) cross_files(x, f, g);
    if (f) v5_close(f);
    if (g) v5c_close(g);
    return x->bad;
}

#ifndef V5_CROSS_NO_MAIN
static int put_file(const char *path, const uint8_t *b, uint64_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int bad = fwrite(b, 1, n, f) != n;
    return fclose(f) || bad ? -1 : 0;
}
/* every byte of a small file is changed in turn, and both readers must refuse the file at open or at verify, with one exception: the salt of a
   partition file or a version, which only its lookup file knows. Behind the image (correction block) only the verdicts are compared. tmp: a path to write to */
static int every_byte(const char *path, const char *tmp) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { printf("%s: cannot read\n", path); return 1; }
    fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint8_t *b = (uint8_t *)malloc((size_t)n + 1);
    if (!b || n < 552 || fread(b, 1, (size_t)n, fp) != (size_t)n) { printf("%s: cannot read\n", path); fclose(fp); free(b); return 1; }
    fclose(fp);
    uint64_t image = 0; memcpy(&image, b + vcol_hdr_at(b) + 8, 8);
    int bad = 0; long passed = 0;
    for (long i = 0; i < n; i++) {
        uint8_t was = b[i]; char e1[300] = "", e2[300] = "";
        b[i] ^= (uint8_t)(1u << (i & 7));
        if (put_file(tmp, b, (uint64_t)n)) { bad++; break; }
        V5File *f = v5_open(tmp, 0, 0, 2 | V5_KNOWS, e1, sizeof e1); V5cFile *g = v5c_open(tmp, 0, 0, 2 | V5C_KNOWS, e2, sizeof e2);
        int a = f && !v5_verify(f, e1, sizeof e1), c = g && !v5c_verify(g, e2, sizeof e2);
        v5_close(f); if (g) v5c_close(g);
        int may = (uint64_t)i >= image || (vcol_hdr_stamped(b) && i >= 256 && i < 288);
        if (a != c || (a && !may)) { if (bad++ < 5) printf("%s: byte %ld changed: main %s, checker %s\n", path, i, a ? "accepts" : e1, c ? "accepts" : e2); }
        passed += a;
        b[i] = was;
    }
    remove(tmp); free(b);
    printf("%s: %ld bytes changed one by one, %ld changes not noticed, %d wrong\n", path, n, passed, bad);
    return bad;
}

int main(int argc, char **argv) {
    if (argc > 3 && !strcmp(argv[1], "--bytes")) { int bad = 0; for (int i = 3; i < argc; i++) bad += every_byte(argv[i], argv[2]); return bad != 0; }
    int fuzz = 0, bad_files = 0, files = 0, refused = 0, segments = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fuzz")) { fuzz = 1; continue; }
        Cross x = {argv[i], 0, 0};
        files++;
        if (w5box_is(argv[i]) == 1) {                                 /* a container: every segment, changes and history too, is a file of its own */
            W5Trailer t; char e[300];
            if (w5box_trailer(argv[i], &t, e, sizeof e)) { printf("%s: %s\n", argv[i], e); bad_files++; continue; }
            FILE *fp = fopen(argv[i], "rb");
            for (uint32_t k = 0; fp && k < t.nseg; k++) {
                uint8_t *b = (uint8_t *)malloc(t.seg[k].len + 1);
                if (!b || fseek(fp, (long)t.seg[k].off, SEEK_SET) || fread(b, 1, t.seg[k].len, fp) != t.seg[k].len) { free(b); x.bad++; break; }
                cross_one(&x, NULL, b, t.seg[k].len);
                segments++;
                free(b);
            }
            if (fp) fclose(fp); else x.bad++;
            w5box_trailer_free(&t);
            bad_files += x.bad > 0;
            continue;
        }
        if (fuzz) {
            FILE *fp = fopen(argv[i], "rb");
            if (!fp) { printf("%s: cannot read\n", argv[i]); bad_files++; continue; }
            fseek(fp, 0, SEEK_END);
            long n = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            uint8_t *b = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
            if (!b || (n > 0 && fread(b, 1, (size_t)n, fp) != (size_t)n)) { printf("%s: cannot read\n", argv[i]); fclose(fp); free(b); bad_files++; continue; }
            fclose(fp);
            cross_one(&x, NULL, b, (uint64_t)n);
            free(b);
        } else cross_one(&x, argv[i], NULL, 0);
        char e[300];
        V5cFile *g = v5c_open(argv[i], 0, 0, 2 | V5C_KNOWS, e, sizeof e);
        if (g) v5c_close(g); else refused++;
        bad_files += x.bad > 0;
    }
    if (segments) printf("%d segments of containers\n", segments);
    printf("%d files, %d refused by the checker, %d with disagreements; reads: %llu the same (%llu bytes), %llu refused by both; %llu refusals by a size limit of the main reader only\n", files, refused,
           bad_files, (unsigned long long)reads_same, (unsigned long long)bytes_same, (unsigned long long)reads_refused, (unsigned long long)main_limits);
    return bad_files ? 1 : 0;
}
#endif
