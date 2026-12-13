/*
 * vcol - command line tool for VCL7 files and VCL8 containers (no Python needed).
 *
 *   vcol inspect [--json] [--verify] FILE
 *   vcol verify FILE
 *   vcol dump [--format csv|jsonl] [--columns a,b] [--where col=value]... [--limit N] [--row-id]
 *             [--max-column-bytes N] FILE
 *
 * Exit status: 0 success, 1 error (message on stderr), 2 usage.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#include "vcol_core.h"
#include "vcol_read.h"

#define MAX_LIST 256
#define VERSION "0.1"

typedef struct { uint64_t off, len, row_off, n_rows; uint32_t crc; } RowGroup;

static int usage(void) {
    fputs("usage:\n"
          "  vcol inspect [--json] [--verify] FILE\n"
          "  vcol verify FILE\n"
          "  vcol dump [--format csv|jsonl] [--columns a,b,..] [--where col=value]... [--limit N] [--row-id]\n"
          "            [--max-column-bytes N] FILE\n"
          "  vcol --version\n", stderr);
    return 2;
}

static int is_container(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char m[4];
    int ok = fread(m, 1, 4, f) == 4 && memcmp(m, "VCL8", 4) == 0;
    fclose(f);
    return ok;
}

static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t u64(const uint8_t *p) { return (uint64_t)u32(p) | ((uint64_t)u32(p + 4) << 32); }

/* Reads and validates the container footer (trailer, footer CRC and every row-group extent). */
static int load_container(const char *path, RowGroup **out, uint32_t *n, char *err, size_t errlen) {
    uint8_t *dir = NULL;
    uint64_t dlen = 0;
    int64_t rc = vcol_rg_read_directory(path, &dir, &dlen);
    if (rc < 0) { snprintf(err, errlen, "not a valid VCL8 container (code %lld)", (long long)rc); return -1; }
    struct stat st;
    if (stat(path, &st) != 0) { vcol_free_buffer(dir); snprintf(err, errlen, "cannot stat %s", path); return -1; }
    uint64_t footer_off = (uint64_t)st.st_size - VCOL_TRAILER_SIZE - dlen;
    int bad = dlen < 16;
    uint32_t nrg = 0;
    RowGroup *rg = NULL;
    if (!bad) {
        nrg = u32(dir);
        uint32_t nst = u32(dir + 4), pool = u32(dir + 8);
        if ((uint64_t)nrg > (1u << 28) || nst > (1u << 28) || 16 + (uint64_t)nrg * 64 + (uint64_t)nst * 32 + pool > dlen) bad = 1;
        else {
            rg = (RowGroup *)calloc(nrg ? nrg : 1, sizeof(RowGroup));
            if (!rg) bad = 1;
            uint64_t prev_end = 32, row = 0;
            for (uint32_t i = 0; !bad && i < nrg; ++i) {
                const uint8_t *e = dir + 16 + (uint64_t)i * 64;
                rg[i].off = u64(e); rg[i].len = u64(e + 8); rg[i].row_off = u64(e + 16); rg[i].n_rows = u64(e + 24);
                rg[i].crc = u32(e + 40);
                if ((rg[i].off & 7) || rg[i].off < prev_end || rg[i].len < VCOL_PREFIX_SIZE || rg[i].off > footer_off ||
                    rg[i].len > footer_off - rg[i].off || rg[i].row_off != row) bad = 1;
                prev_end = rg[i].off + rg[i].len;
                row += rg[i].n_rows;
            }
        }
    }
    vcol_free_buffer(dir);
    if (bad) { free(rg); snprintf(err, errlen, "corrupt VCL8 footer"); return -1; }
    *out = rg; *n = nrg;
    return 0;
}

static int rg_crc_ok(const char *path, const RowGroup *g) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint32_t crc = (uint32_t)crc32(0L, Z_NULL, 0);
    uint8_t buf[1 << 16];
    uint64_t left = g->len;
    int ok = fseek(f, (long)g->off, SEEK_SET) == 0;
    while (ok && left) {
        size_t want = left < sizeof buf ? (size_t)left : sizeof buf;
        if (fread(buf, 1, want, f) != want) { ok = 0; break; }
        crc = (uint32_t)crc32(crc, buf, (uInt)want);
        left -= want;
    }
    fclose(f);
    return ok && crc == g->crc;
}

static int cmd_inspect(const char *path, int json, int verify, uint64_t maxb) {
    char err[256];
    if (is_container(path)) {
        RowGroup *rg; uint32_t n;
        if (load_container(path, &rg, &n, err, sizeof err) != 0) { fprintf(stderr, "vcol: %s\n", err); return 1; }
        uint64_t rows = 0;
        for (uint32_t i = 0; i < n; ++i) rows += rg[i].n_rows;
        if (json) printf("{\"format\":\"VCL8\",\"row_groups\":%u,\"rows\":%llu}\n", n, (unsigned long long)rows);
        else {
            printf("format      VCL8 container\nrow groups  %u\nrows        %llu\n\n", n, (unsigned long long)rows);
            for (uint32_t i = 0; i < n; ++i)
                printf("  rg %-4u rows %-10llu from %-10llu offset %-12llu bytes %llu\n", i, (unsigned long long)rg[i].n_rows,
                       (unsigned long long)rg[i].row_off, (unsigned long long)rg[i].off, (unsigned long long)rg[i].len);
        }
        for (uint32_t i = 0; i < n; ++i) {
            VcolFile *f = vcolf_open(path, rg[i].off, rg[i].len, maxb, err, sizeof err);
            if (!f) { fprintf(stderr, "vcol: row group %u: %s\n", i, err); free(rg); return 1; }
            if (vcolf_rows(f) != rg[i].n_rows) { fprintf(stderr, "vcol: row group %u: row count differs from the footer\n", i); vcolf_close(f); free(rg); return 1; }
            if (i == 0 && !json) { printf("\nfirst row group:\n"); vcolf_inspect(f, stdout, 0); }
            if (verify && (!rg_crc_ok(path, &rg[i]) || vcolf_verify(f, err, sizeof err) != 0)) {
                fprintf(stderr, "vcol: row group %u: %s\n", i, err[0] ? err : "CRC mismatch"); vcolf_close(f); free(rg); return 1;
            }
            vcolf_close(f);
        }
        if (verify) fputs("verify: ok\n", stderr);
        free(rg);
        return 0;
    }
    VcolFile *f = vcolf_open(path, 0, 0, maxb, err, sizeof err);
    if (!f) { fprintf(stderr, "vcol: %s\n", err); return 1; }
    vcolf_inspect(f, stdout, json);
    if (verify) {
        if (vcolf_verify(f, err, sizeof err) != 0) { fprintf(stderr, "vcol: %s\n", err); vcolf_close(f); return 1; }
        fputs("verify: ok\n", stderr);
    }
    vcolf_close(f);
    return 0;
}

static int cmd_dump(const char *path, VcolDumpOpts *o, uint64_t maxb) {
    char err[256];
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    if (is_container(path)) {
        RowGroup *rg; uint32_t n;
        if (load_container(path, &rg, &n, err, sizeof err) != 0) { fprintf(stderr, "vcol: %s\n", err); return 1; }
        uint64_t left = o->limit;
        for (uint32_t i = 0; i < n; ++i) {
            VcolFile *f = vcolf_open(path, rg[i].off, rg[i].len, maxb, err, sizeof err);
            if (!f) { fprintf(stderr, "vcol: row group %u: %s\n", i, err); free(rg); return 1; }
            if (vcolf_rows(f) != rg[i].n_rows) { fprintf(stderr, "vcol: row group %u: row count differs from the footer\n", i); vcolf_close(f); free(rg); return 1; }
            VcolDumpOpts oo = *o;
            oo.limit = o->limit ? left : 0;
            int64_t w = vcolf_dump(f, stdout, &oo, rg[i].row_off, i == 0, err, sizeof err);
            vcolf_close(f);
            if (w < 0) { fflush(stdout); fprintf(stderr, "vcol: row group %u: %s\n", i, err); free(rg); return 1; }
            if (o->limit) { left -= (uint64_t)w; if (left == 0) break; }
        }
        free(rg);
        return fflush(stdout) == 0 ? 0 : 1;
    }
    VcolFile *f = vcolf_open(path, 0, 0, maxb, err, sizeof err);
    if (!f) { fprintf(stderr, "vcol: %s\n", err); return 1; }
    int64_t w = vcolf_dump(f, stdout, o, 0, 1, err, sizeof err);
    vcolf_close(f);
    if (w < 0) { fflush(stdout); fprintf(stderr, "vcol: %s\n", err); return 1; }
    return fflush(stdout) == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (strcmp(argv[1], "--version") == 0) { puts("vcol " VERSION " (VCL7/VCL8)"); return 0; }
    const char *cmd = argv[1];
    int json = 0, verify = 0;
    uint64_t maxb = 0;
    const char *path = NULL;
    const char *cols[MAX_LIST], *wcols[MAX_LIST], *wvals[MAX_LIST];
    char *colbuf = NULL, *wbuf[MAX_LIST];
    uint32_t ncols = 0, nwhere = 0;
    VcolDumpOpts o;
    memset(&o, 0, sizeof o);

    for (int i = 2; i < argc; ++i) {
        const char *a = argv[i];
        if (!strcmp(a, "--json")) json = 1;
        else if (!strcmp(a, "--verify")) verify = 1;
        else if (!strcmp(a, "--row-id")) o.row_id = 1;
        else if ((!strcmp(a, "--format") || !strcmp(a, "--columns") || !strcmp(a, "--where") || !strcmp(a, "--limit") ||
                  !strcmp(a, "--max-column-bytes")) && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(a, "--format")) {
                if (!strcmp(v, "csv")) o.format = VCOLF_CSV; else if (!strcmp(v, "jsonl")) o.format = VCOLF_JSONL; else return usage();
            } else if (!strcmp(a, "--columns")) {
                free(colbuf);
                colbuf = strdup(v);
                if (!colbuf) return 1;
                ncols = 0;
                for (char *s = strtok(colbuf, ","); s && ncols < MAX_LIST; s = strtok(NULL, ",")) cols[ncols++] = s;
            } else if (!strcmp(a, "--where")) {
                const char *eq = strchr(v, '=');
                if (!eq || nwhere >= MAX_LIST) return usage();
                wbuf[nwhere] = strdup(v);
                if (!wbuf[nwhere]) return 1;
                wbuf[nwhere][eq - v] = 0;
                wcols[nwhere] = wbuf[nwhere];
                wvals[nwhere] = wbuf[nwhere] + (eq - v) + 1;
                ++nwhere;
            } else {
                char *end;
                errno = 0;
                unsigned long long x = strtoull(v, &end, 10);
                if (*end || errno || !*v) return usage();
                if (!strcmp(a, "--limit")) o.limit = x; else maxb = x;
            }
        } else if (a[0] == '-' && a[1]) return usage();
        else if (!path) path = a;
        else return usage();
    }
    if (!path) return usage();
    o.columns = ncols ? cols : NULL; o.n_columns = ncols;
    o.where_cols = wcols; o.where_vals = wvals; o.n_where = nwhere;

    int rc;
    if (!strcmp(cmd, "inspect")) rc = cmd_inspect(path, json, verify, maxb);
    else if (!strcmp(cmd, "verify")) rc = cmd_inspect(path, 1, 1, maxb) == 0 ? 0 : 1;
    else if (!strcmp(cmd, "dump")) rc = cmd_dump(path, &o, maxb);
    else rc = usage();
    free(colbuf);
    for (uint32_t i = 0; i < nwhere; ++i) free(wbuf[i]);
    return rc;
}
