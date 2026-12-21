/* vcol: the command line tool.
 *   vcol inspect FILE [--json]                    columns, types, rows, segments
 *   vcol verify FILE                              every block and checksum (a container: every generation)
 *   vcol dump FILE [--columns a,b] [--where COL=LOW[:HIGH]]... [--format csv|jsonl] [--limit N] [--row-id] [--escape-formulas]
 *   vcol convert SRC DST [--from F] [--to F] [--level N] [--optimize] [--budget SECONDS] [--cluster-by COL] [--vocabulary] [--hash-dir COL,...] [--force] [--columns a,b] [--escape-formulas]
 *                                                 csv / jsonl -> vcol, vcol -> csv / jsonl
 *   vcol append FILE SRC [--level N]              rows of a CSV / JSON lines file as a new segment
 *   vcol update FILE START SRC                    rows START.. of the columns in SRC get its values
 *   vcol delete FILE START COUNT
 *   vcol compact FILE [--level N] [--optimize] [--budget SECONDS] [--hash-dir COL,...]  one file again, from a container
 *   vcol repair FILE [--fix] [--backup PATH]
 *   vcol advise FILE
 *   vcol find FILE COL LOW [HIGH]                 row numbers
 *   vcol get FILE COL KEY [--int]                 the row of a key in a hashed document column
 *   vcol field FILE COL ROW PATH                  one field of one document
 *   vcol fields FILE COL                          the paths of a document column and their types
 *   vcol history FILE                             schema changes
 *   vcol keygen PRIVATE PUBLIC [--password-env VAR]
 *   vcol sign FILE --key PRIVATE [-o SIG] [--password-env VAR]
 *   vcol check-sig FILE --pubkey PUBLIC [--sig SIG]
 * Global: --untrusted (256 MiB cap per decoded column, no memory mapping), --limit-mb N. Exit status 0 ok, 1 error, 2 a check failed. */
#define _GNU_SOURCE
#include "../vcol/vcol.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

static char err[1024];
static int die(void) { fprintf(stderr, "vcol: %s\n", err); return 1; }
static int usage(void) { fputs("usage: vcol {inspect|verify|dump|convert|append|update|delete|compact|repair|advise|find|get|field|fields|history|keygen|sign|check-sig} ... (see the top of cli.c in the sources)\n", stderr); return 1; }

/* options after the positional arguments */
typedef struct { const char *name; int has_value; const char *value; int set; } Opt;
static int parse(int argc, char **argv, Opt *o, int no, const char **pos, int *npos, int maxpos) {
    *npos = 0;
    for (int k = 0; k < argc; k++) {
        if (argv[k][0] == '-' && argv[k][1] && !(argv[k][1] >= '0' && argv[k][1] <= '9')) {
            int j;
            for (j = 0; j < no; j++) if (!strcmp(argv[k], o[j].name)) break;
            if (j == no) { snprintf(err, sizeof err, "unknown option %s", argv[k]); return -1; }
            o[j].set++;
            if (o[j].has_value) { if (k + 1 >= argc) { snprintf(err, sizeof err, "%s needs a value", argv[k]); return -1; } o[j].value = argv[++k]; }
        } else {
            if (*npos >= maxpos) { snprintf(err, sizeof err, "too many arguments"); return -1; }
            pos[(*npos)++] = argv[k];
        }
    }
    return 0;
}
static const char *ext(const char *p) { const char *d = strrchr(p, '.'), *s = strrchr(p, '/'); return d && (!s || d > s) ? d + 1 : ""; }
static const char *format_of(const char *p, const char *forced) {
    if (forced) return forced;
    const char *e = ext(p);
    if (!strcasecmp(e, "vcol")) return "vcol";
    if (!strcasecmp(e, "csv")) return "csv";
    if (!strcasecmp(e, "jsonl") || !strcasecmp(e, "ndjson") || !strcasecmp(e, "json")) return "jsonl";
    return NULL;
}
static char **split(const char *s, uint32_t *n) {
    char *c = strdup(s), **o = NULL;
    *n = 0;
    for (char *t = strtok(c, ","); t; t = strtok(NULL, ",")) { o = realloc(o, (*n + 1) * sizeof *o); o[(*n)++] = t; }
    if (!*n) free(c);
    return o;
}
static int read_src(const char *src, const char *fmt, W5In **cols, uint32_t *n, W5Keep *keep) {
    fmt = format_of(src, fmt);
    if (!fmt || !strcmp(fmt, "vcol")) { snprintf(err, sizeof err, "cannot read %s: use a .csv or .jsonl file (or --from csv|jsonl)", src); return -1; }
    return !strcmp(fmt, "csv") ? w5_read_csv(src, cols, n, keep, err, sizeof err) : w5_read_jsonl(src, cols, n, keep, err, sizeof err);
}
static void put_json(const WJBuf *b) { fwrite(b->p, 1, b->n, stdout); fputc('\n', stdout); }

static int inspect(const char *path, int json) {
    W5Many *s = w5set_open(path, 2, err, sizeof err);
    if (!s) return die();
    W5R *r = w5set_file(s, 0, NULL);
    int box = w5box_is(path);
    struct stat st;
    stat(path, &st);
    WJBuf b = {0};
    if (json) {
        printf("{\"rows\": %llu, \"bytes\": %llu, \"segments\": %u, \"mode\": %d, \"columns\": [", (unsigned long long)w5set_rows(s), (unsigned long long)st.st_size, w5set_nfiles(s), w5r_mode(r));
        for (uint32_t c = 0; c < w5r_ncols(r); c++) {
            uint32_t nl;
            const uint8_t *nm = w5r_name(r, c, &nl);
            b.n = 0;
            wj_quote(nm, nl, 0, &b);
            printf("%s{\"name\": %.*s, \"type\": \"%s\"}", c ? ", " : "", (int)b.n, b.p, w5r_type_name(w5r_dtype(r, c)));
        }
        int64_t cl = w5r_cluster(r);
        printf("], \"cluster_by\": ");
        if (cl >= 0) { uint32_t nl; const uint8_t *nm = w5r_name(r, (uint32_t)cl, &nl); b.n = 0; wj_quote(nm, nl, 0, &b); printf("%.*s}\n", (int)b.n, b.p); }
        else printf("null}\n");
    } else {
        printf("%s: %llu rows, %u columns, %llu bytes%s", path, (unsigned long long)w5set_rows(s), w5r_ncols(r), (unsigned long long)st.st_size, box ? "" : "\n");
        if (box) printf(", container of %u segments\n", w5set_nfiles(s));
        int64_t cl = w5r_cluster(r);
        for (uint32_t c = 0; c < w5r_ncols(r); c++) {
            uint32_t nl;
            const uint8_t *nm = w5r_name(r, c, &nl);
            printf("  %-24.*s %s%s\n", (int)nl, nm, w5r_type_name(w5r_dtype(r, c)), (int64_t)c == cl ? "  (rows sorted by it)" : "");
        }
    }
    free(b.p);
    w5set_close(s);
    return 0;
}
static int verify(const char *path) {
    int box = w5box_is(path);
    if (box > 0) {
        uint64_t g, rows; uint32_t n;
        if (w5box_verify_chain(path, &g, &n, &rows, err, sizeof err)) { fprintf(stderr, "vcol: %s\n", err); return 2; }
        printf("ok: %llu generations, %u segments, %llu rows\n", (unsigned long long)g, n, (unsigned long long)rows);
        return 0;
    }
    W5Many *s = w5set_open(path, 2, err, sizeof err);
    if (!s) { fprintf(stderr, "vcol: %s\n", err); return 2; }
    int rc = w5set_verify(s, err, sizeof err);
    w5set_close(s);
    if (rc) { fprintf(stderr, "vcol: %s\n", err); return 2; }
    puts("ok");
    return 0;
}
/* rows that meet every condition COL=LOW[:HIGH] (sorted, malloc'ed) */
static int where(W5Many *s, char **cond, int nc, uint64_t **rows, uint64_t *n) {
    W5R *r = w5set_file(s, 0, NULL);
    *rows = NULL; *n = 0;
    for (int k = 0; k < nc; k++) {
        char *eq = strchr(cond[k], '=');
        if (!eq) { snprintf(err, sizeof err, "--where takes COLUMN=LOW[:HIGH], not %s", cond[k]); return -1; }
        int64_t col = w5r_find_name(r, (const uint8_t *)cond[k], (uint32_t)(eq - cond[k]));
        if (col < 0) { snprintf(err, sizeof err, "no column '%.*s'", (int)(eq - cond[k]), cond[k]); return -1; }
        const char *lo = eq + 1, *colon = strchr(lo, ':'), *hi = colon ? colon + 1 : lo;
        uint64_t ll = colon ? (uint64_t)(colon - lo) : strlen(lo);
        uint64_t *got, m;
        if (w5set_find(s, (uint32_t)col, (const uint8_t *)lo, ll, (const uint8_t *)hi, strlen(hi), &got, &m, err, sizeof err)) return -1;
        if (!k) { *rows = got; *n = m; continue; }
        uint64_t a = 0, b = 0, o = 0;                                /* both lists are sorted: keep the rows in both */
        while (a < *n && b < m) { if ((*rows)[a] < got[b]) a++; else if ((*rows)[a] > got[b]) b++; else { (*rows)[o++] = (*rows)[a]; a++; b++; } }
        *n = o;
        free(got);
    }
    return 0;
}
static int dump(int argc, char **argv) {
    Opt o[] = {{"--columns", 1}, {"--where", 1}, {"--format", 1}, {"--limit", 1}, {"--row-id", 0}, {"--escape-formulas", 0}};
    const char *pos[1];
    int np;
    char **conds = NULL;
    int nconds = 0;
    for (int k = 0; k < argc; k++) if (!strcmp(argv[k], "--where") && k + 1 < argc) { conds = realloc(conds, (nconds + 1) * sizeof *conds); conds[nconds++] = argv[k + 1]; }
    if (parse(argc, argv, o, 6, pos, &np, 1) || np != 1) { free(conds); return np != 1 && !*err ? usage() : die(); }
    W5Many *s = w5set_open(pos[0], 2, err, sizeof err);
    if (!s) { free(conds); return die(); }
    uint32_t nc = 0;
    char **cols = o[0].set ? split(o[0].value, &nc) : NULL;
    uint64_t *rows = NULL, m = 0;
    int rc = nconds ? where(s, conds, nconds, &rows, &m) : 0;
    int jsonl = o[2].set && !strcmp(o[2].value, "jsonl");
    if (o[2].set && !jsonl && strcmp(o[2].value, "csv")) { snprintf(err, sizeof err, "--format is csv or jsonl"); rc = -1; }
    if (!rc) rc = w5_dump(s, (const char *const *)cols, nc, nconds ? rows : NULL, m, o[3].set ? atoll(o[3].value) : -1, jsonl, o[4].set, o[5].set, stdout, err, sizeof err);
    if (cols) { free(cols[0]); free(cols); }
    free(rows); free(conds);
    w5set_close(s);
    return rc ? die() : 0;
}
static void write_opts(W5Write *w, Opt *level, Opt *optimize, Opt *budget) {
    w5_write_defaults(w);
    if (level && level->set) w->level = atoi(level->value);
    if (optimize && optimize->set) w->optimize = 1;
    if (budget && budget->set) w->budget = atof(budget->value);
}
/* path.tmp-RANDOM, created later by the writer */
static char *temp_name(const char *path) {
    uint8_t r[8];
    if (getrandom(r, 8, 0) != 8) return NULL;
    char *t = malloc(strlen(path) + 32);
    sprintf(t, "%s.tmp-%02x%02x%02x%02x%02x%02x%02x%02x", path, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
    return t;
}
static int convert(int argc, char **argv) {
    Opt o[] = {{"--from", 1}, {"--to", 1}, {"--level", 1}, {"--optimize", 0}, {"--cluster-by", 1}, {"--vocabulary", 0}, {"--force", 0}, {"--columns", 1}, {"--escape-formulas", 0}, {"--budget", 1}, {"--hash-dir", 1}, {"--fec", 1}};
    const char *pos[2];
    int np;
    if (parse(argc, argv, o, 12, pos, &np, 2)) return die();
    if (np != 2) return usage();
    const char *from = format_of(pos[0], o[0].value), *to = format_of(pos[1], o[1].value);
    if (!from || !to) { snprintf(err, sizeof err, "cannot tell the format of %s: use .vcol, .csv or .jsonl, or --from / --to", from ? pos[1] : pos[0]); return die(); }
    struct stat st;
    if (!o[6].set && !stat(pos[1], &st)) { snprintf(err, sizeof err, "%s exists (use --force to overwrite)", pos[1]); return die(); }
    char *tmp = temp_name(pos[1]);
    int rc = -1;
    if (!strcmp(from, "vcol")) {
        if (!strcmp(to, "vcol")) { snprintf(err, sizeof err, "the input is already a .vcol file (vcol compact writes it again)"); free(tmp); return die(); }
        W5Many *s = w5set_open(pos[0], 2, err, sizeof err);
        if (!s) { free(tmp); return die(); }
        FILE *f = fopen(tmp, "wx");
        if (!f) { snprintf(err, sizeof err, "%s: %s", tmp, strerror(errno)); w5set_close(s); free(tmp); return die(); }
        uint32_t nc = 0;
        char **cols = o[7].set ? split(o[7].value, &nc) : NULL;
        rc = w5_dump(s, (const char *const *)cols, nc, NULL, 0, -1, !strcmp(to, "jsonl"), 0, o[8].set, f, err, sizeof err);
        if (fclose(f)) rc = -1;
        if (!rc) printf("%s -> %s: %llu rows\n", pos[0], pos[1], (unsigned long long)w5set_rows(s));
        if (cols) { free(cols[0]); free(cols); }
        w5set_close(s);
    } else {
        if (strcmp(to, "vcol")) { snprintf(err, sizeof err, "convert reads .csv / .jsonl into .vcol, or .vcol into .csv / .jsonl"); free(tmp); return die(); }
        W5Keep keep = {0};
        W5In *cols;
        uint32_t n;
        if (read_src(pos[0], o[0].value, &cols, &n, &keep) >= 0) {
            W5Write w;
            write_opts(&w, &o[2], &o[3], &o[9]);
            if (o[4].set) { w.cluster_by = (const uint8_t *)o[4].value; w.cluster_len = (uint32_t)strlen(o[4].value); }
            if (o[5].set) w.vocabulary = 1;
            uint32_t nhd = 0;
            char **hd = o[10].set ? split(o[10].value, &nhd) : NULL;
            w.hash_dir = (const char *const *)hd; w.nhash_dir = nhd;
            if (o[11].set) w.fec_pct = (uint8_t)atoi(o[11].value);
            rc = w5_write(tmp, cols, n, &w, err, sizeof err);
            if (hd) { free(hd[0]); free(hd); }
            if (!rc) printf("%s -> %s: %llu rows, %u columns\n", pos[0], pos[1], (unsigned long long)(n ? cols[0].rows : 0), n);
        }
        w5b_keep_free(&keep);
    }
    if (!rc && rename(tmp, pos[1])) { snprintf(err, sizeof err, "%s: %s", pos[1], strerror(errno)); rc = -1; }
    if (rc) unlink(tmp);
    free(tmp);
    return rc ? die() : 0;
}
static int append(int argc, char **argv) {
    Opt o[] = {{"--level", 1}, {"--from", 1}};
    const char *pos[2];
    int np;
    if (parse(argc, argv, o, 2, pos, &np, 2)) return die();
    if (np != 2) return usage();
    W5Keep keep = {0};
    W5In *cols;
    uint32_t n;
    int rc = -1;
    W5Many *s = w5set_open(pos[0], 2, err, sizeof err);
    if (!s) return die();
    uint64_t before = w5set_rows(s);
    W5R *r = w5set_file(s, 0, NULL);
    if (read_src(pos[1], o[1].value, &cols, &n, &keep) >= 0) {
        /* the columns in the order of the file */
        W5In *in = calloc(w5r_ncols(r) + 1, sizeof *in);
        rc = 0;
        if (n != w5r_ncols(r)) { snprintf(err, sizeof err, "%s has %u columns, the file %u", pos[1], n, w5r_ncols(r)); rc = -1; }
        for (uint32_t c = 0; c < n && !rc; c++) {
            int64_t i = w5r_find_name(r, cols[c].name, cols[c].name_len);
            if (i < 0) { snprintf(err, sizeof err, "the file has no column '%.*s'", (int)cols[c].name_len, cols[c].name); rc = -1; }
            else in[i] = cols[c];
        }
        w5set_close(s); s = NULL;
        W5Write w;
        write_opts(&w, &o[0], NULL, NULL);
        uint64_t gen;
        if (!rc) rc = w5_append(pos[0], in, n, &w, &gen, err, sizeof err);
        if (!rc) printf("%s: %llu + %llu = %llu rows\n", pos[0], (unsigned long long)before, (unsigned long long)cols[0].rows, (unsigned long long)(before + cols[0].rows));
        free(in);
    }
    w5set_close(s);
    w5b_keep_free(&keep);
    return rc ? die() : 0;
}
static int edit(const char *cmd, int argc, char **argv) {
    Opt o[] = {{"--level", 1}, {"--optimize", 0}, {"--from", 1}, {"--budget", 1}, {"--hash-dir", 1}};
    const char *pos[3];
    int np;
    if (parse(argc, argv, o, 5, pos, &np, 3)) return die();
    W5Write w;
    write_opts(&w, &o[0], &o[1], &o[3]);
    int rc;
    if (!strcmp(cmd, "compact")) {
        if (np != 1) return usage();
        struct stat a, b;
        stat(pos[0], &a);
        uint32_t nhd = 0;
        char **hd = o[4].set ? split(o[4].value, &nhd) : NULL;
        w.hash_dir = (const char *const *)hd; w.nhash_dir = nhd;
        rc = w5_compact(pos[0], &w, err, sizeof err);
        if (hd) { free(hd[0]); free(hd); }
        stat(pos[0], &b);
        if (!rc) printf("%s: %llu -> %llu bytes\n", pos[0], (unsigned long long)a.st_size, (unsigned long long)b.st_size);
    } else if (!strcmp(cmd, "delete")) {
        if (np != 3) return usage();
        rc = w5_delete(pos[0], strtoull(pos[1], NULL, 10), strtoull(pos[2], NULL, 10), &w, err, sizeof err);
        if (!rc) printf("%s: rows %s.. (%s) taken out\n", pos[0], pos[1], pos[2]);
    } else {
        if (np != 3) return usage();
        W5Keep keep = {0};
        W5In *cols;
        uint32_t n;
        rc = read_src(pos[2], o[2].value, &cols, &n, &keep) < 0 ? -1 : w5_update(pos[0], strtoull(pos[1], NULL, 10), cols, n, &w, err, sizeof err);
        if (!rc) printf("%s: %llu rows of %u columns changed\n", pos[0], (unsigned long long)cols[0].rows, n);
        w5b_keep_free(&keep);
    }
    return rc ? die() : 0;
}
static int repair(int argc, char **argv) {
    Opt o[] = {{"--fix", 0}, {"--backup", 1}};
    const char *pos[1];
    int np;
    if (parse(argc, argv, o, 2, pos, &np, 1)) return die();
    if (np != 1) return usage();
    char status[512];
    uint64_t cut;
    struct stat st;
    stat(pos[0], &st);
    if (w5box_repair(pos[0], o[0].set, o[1].value, status, sizeof status, &cut, err, sizeof err)) return die();
    printf("%s: %s", pos[0], status);
    if (cut) printf(", %llu bytes after byte %llu are an incomplete append", (unsigned long long)st.st_size - cut, (unsigned long long)cut);
    putchar('\n');
    return strcmp(status, "ok") && strcmp(status, "repaired") && strcmp(status, "repaired (fec)") ? 2 : 0;
}
static int append_cols(int argc, char **argv) {
    Opt o[] = {{"--level", 1}, {"--from", 1}, {"--fec", 1}};
    const char *pos[2];
    int np;
    if (parse(argc, argv, o, 3, pos, &np, 2)) return die();
    if (np != 2) return usage();
    W5Keep keep = {0};
    W5In *cols;
    uint32_t n;
    if (read_src(pos[1], o[1].value, &cols, &n, &keep) < 0) { w5b_keep_free(&keep); return die(); }
    W5Write w;
    write_opts(&w, &o[0], NULL, NULL);
    uint64_t gen = 0;
    int rc = w5_append_columns(pos[0], cols, n, &w, &gen, err, sizeof err);
    if (!rc && o[2].set) rc = w5_fec_add(pos[0], (uint8_t)atoi(o[2].value), err, sizeof err);
    if (!rc) printf("%s: appended %u columns (gen %llu)\n", pos[0], n, (unsigned long long)gen);
    w5b_keep_free(&keep);
    return rc ? die() : 0;
}
static int fec_cmd(int argc, char **argv) {
    if (argc < 2) return usage();
    const char *sub = argv[0];
    Opt o[] = {{"--fec", 1}};
    const char *pos[1];
    int np;
    if (parse(argc - 1, argv + 1, o, 1, pos, &np, 1)) return die();
    if (np != 1) return usage();
    if (!strcmp(sub, "add")) {
        uint8_t pct = o[0].set ? (uint8_t)atoi(o[0].value) : 10;
        if (w5_fec_add(pos[0], pct, err, sizeof err)) return die();
        printf("%s: FEC5 added (%u%%)\n", pos[0], (unsigned)pct);
        return 0;
    }
    if (!strcmp(sub, "check")) {
        uint32_t bad = 0;
        if (w5_fec_verify(pos[0], &bad, err, sizeof err)) return die();
        printf("%s: %u bad shard(s)\n", pos[0], bad);
        return bad ? 2 : 0;
    }
    return usage();
}
static int doc_find_cmd(int argc, char **argv) {
    if (argc < 4 || argc > 5) return usage();
    W5Many *s = w5set_open(argv[0], 2, err, sizeof err);
    if (!s) return die();
    int64_t col = w5set_find_name(s, (const uint8_t *)argv[1], (uint32_t)strlen(argv[1]));
    if (col < 0) { snprintf(err, sizeof err, "no column '%s'", argv[1]); w5set_close(s); return die(); }
    const char *lo = argv[3], *hi = argc == 5 ? argv[4] : argv[3];
    uint64_t *rows = NULL, n = 0;
    int rc = w5set_doc_find(s, (uint32_t)col, argv[2], (const uint8_t *)lo, strlen(lo), (const uint8_t *)hi, strlen(hi), &rows, &n, err, sizeof err);
    if (!rc) { for (uint64_t i = 0; i < n; i++) printf("%llu\n", (unsigned long long)rows[i]); }
    free(rows);
    w5set_close(s);
    return rc ? die() : 0;
}
static int advise(const char *path) {
    W5State st;
    if (w5box_state(path, &st, err, sizeof err)) return die();
    uint32_t small = 0;
    for (uint32_t k = 0; k < st.nseg; k++) small += st.seg[k].nrows * 50 < st.rows;
    printf("%s: %llu rows, %llu bytes, %u segments\n", path, (unsigned long long)st.rows, (unsigned long long)st.size, st.nseg);
    int any = 0;
    if (st.nseg > 16) { printf("  %u segments (more than 16): every condition visits each one\n", st.nseg); any = 1; }
    if (st.nseg >= 4 && small * 2 > st.nseg) { printf("  %u of %u segments hold under 2%% of the rows\n", small, st.nseg); any = 1; }
    puts(any ? "  advice: vcol compact FILE" : "  nothing to do");
    free(st.seg);
    return 0;
}
static int lookups(const char *cmd, int argc, char **argv) {
    Opt o[] = {{"--int", 0}};
    const char *pos[4];
    int np;
    if (parse(argc, argv, o, 1, pos, &np, 4)) return die();
    if (np < 1) return usage();
    W5Many *s = w5set_open(pos[0], 2, err, sizeof err);
    if (!s) return die();
    W5R *r = w5set_file(s, 0, NULL);
    int64_t col = -1;
    if (np >= 2) {
        col = w5r_find_name(r, (const uint8_t *)pos[1], (uint32_t)strlen(pos[1]));
        if (col < 0) { snprintf(err, sizeof err, "no column '%s'", pos[1]); w5set_close(s); return die(); }
    }
    WJBuf b = {0};
    int rc = 0;
    if (!strcmp(cmd, "find")) {
        if (np < 3) { w5set_close(s); return usage(); }
        uint64_t *rows, n;
        const char *hi = np > 3 ? pos[3] : pos[2];
        rc = w5set_find(s, (uint32_t)col, (const uint8_t *)pos[2], strlen(pos[2]), (const uint8_t *)hi, strlen(hi), &rows, &n, err, sizeof err);
        if (!rc) { for (uint64_t k = 0; k < n; k++) printf("%llu\n", (unsigned long long)rows[k]); free(rows); }
    } else if (!strcmp(cmd, "get")) {
        if (np != 3) { w5set_close(s); return usage(); }
        int64_t row = w5set_row_of(s, (uint32_t)col, o[0].set, (const uint8_t *)pos[2], strlen(pos[2]), o[0].set ? strtoll(pos[2], NULL, 10) : 0, err, sizeof err);
        if (row == -2) rc = -1;
        else if (row < 0) { puts("not found"); rc = 0; w5set_close(s); return 2; }
        else printf("%lld\n", (long long)row);
    } else if (!strcmp(cmd, "field")) {
        if (np != 4) { w5set_close(s); return usage(); }
        int got = w5set_field(s, (uint32_t)col, strtoull(pos[2], NULL, 10), (const uint8_t *)pos[3], strlen(pos[3]), &b, err, sizeof err);
        if (got < 0) rc = -1;
        else if (got == 1) { puts("not there"); free(b.p); w5set_close(s); return 2; }
        else put_json(&b);
    } else if (!strcmp(cmd, "fields")) {
        if (np != 2) { w5set_close(s); return usage(); }
        rc = w5r_fields(r, (uint32_t)col, &b, err, sizeof err);
        if (!rc) put_json(&b);
    } else {
        rc = w5r_history(r, &b, err, sizeof err);
        if (!rc) put_json(&b);
    }
    free(b.p);
    w5set_close(s);
    return rc ? die() : 0;
}
static int signing(const char *cmd, int argc, char **argv) {
    Opt o[] = {{"--password-env", 1}, {"--key", 1}, {"-o", 1}, {"--output", 1}, {"--pubkey", 1}, {"--sig", 1}};
    const char *pos[2];
    int np;
    if (parse(argc, argv, o, 6, pos, &np, 2)) return die();
    const char *pw = o[0].set ? getenv(o[0].value) : NULL;
    if (pw && !*pw) pw = NULL;
    char fp[65], out[4200];
    if (!strcmp(cmd, "keygen")) {
        if (np != 2) return usage();
        if (w5_keygen(pos[0], pos[1], pw, fp, err, sizeof err)) return die();
        printf("fingerprint %s\n", fp);
    } else if (!strcmp(cmd, "sign")) {
        if (np != 1 || !o[1].set) return usage();
        if (w5_sign(pos[0], o[1].value, o[2].set ? o[2].value : o[3].value, pw, out, sizeof out, err, sizeof err)) return die();
        puts(out);
    } else {
        if (np != 1 || !o[4].set) return usage();
        if (w5_check_sig(pos[0], o[4].value, o[5].value, fp, err, sizeof err)) { fprintf(stderr, "vcol: %s\n", err); return 2; }
        printf("good signature, key %s\n", fp);
    }
    return 0;
}

int main(int argc, char **argv) {
    int k = 1;
    for (; k < argc && argv[k][0] == '-'; k++) {
        if (!strcmp(argv[k], "--untrusted")) { v9_set_default_limit(256ull << 20); setenv("VCOL_NO_MMAP", "1", 1); }
        else if (!strcmp(argv[k], "--limit-mb") && k + 1 < argc) v9_set_default_limit(strtoull(argv[++k], NULL, 10) << 20);
        else if (!strcmp(argv[k], "-h") || !strcmp(argv[k], "--help")) { usage(); return 0; }
        else return usage();
    }
    if (k >= argc) return usage();
    const char *cmd = argv[k];
    int n = argc - k - 1;
    char **a = argv + k + 1;
    if (!strcmp(cmd, "inspect")) return n >= 1 ? inspect(a[0], n > 1 && !strcmp(a[1], "--json")) : usage();
    if (!strcmp(cmd, "verify")) return n == 1 ? verify(a[0]) : usage();
    if (!strcmp(cmd, "dump")) return dump(n, a);
    if (!strcmp(cmd, "convert")) return convert(n, a);
    if (!strcmp(cmd, "append")) return append(n, a);
    if (!strcmp(cmd, "update") || !strcmp(cmd, "delete") || !strcmp(cmd, "compact")) return edit(cmd, n, a);
    if (!strcmp(cmd, "repair")) return repair(n, a);
    if (!strcmp(cmd, "append-cols")) return append_cols(n, a);
    if (!strcmp(cmd, "fec")) return fec_cmd(n, a);
    if (!strcmp(cmd, "doc-find")) return doc_find_cmd(n, a);
    if (!strcmp(cmd, "advise")) return n == 1 ? advise(a[0]) : usage();
    if (!strcmp(cmd, "find") || !strcmp(cmd, "get") || !strcmp(cmd, "field") || !strcmp(cmd, "fields") || !strcmp(cmd, "history")) return lookups(cmd, n, a);
    if (!strcmp(cmd, "keygen") || !strcmp(cmd, "sign") || !strcmp(cmd, "check-sig")) return signing(cmd, n, a);
    return usage();
}
