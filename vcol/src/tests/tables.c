/* Several tables in one plain file (SPEC 19.2.3): both readers, the writer, damaged table lists, and the file as a database. Includes the library itself: some of this has no public name.
 *   tables [FILE.vcol ..]      writes into $TMPDIR; every file becomes a table of one large file and has to come back as it was */
#include "../backend/vcol.c"
#include "../backend/utils/checks/check.h"

static uint64_t seed = 88172645463325252ull, checks, failed;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed * 0x2545F4914F6CDD1Dull; }
#define OK(c, ...) do { checks++; if (!(c)) { if (failed++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf(" | %s\n", e); } } e[0] = 0; } while (0)
static char dir[400], e[600];
static void name_of(char o[600], const char *n) { snprintf(o, 600, "%s/tables-%s", dir, n); remove(o); }
static uint8_t *t_get(const char *p, uint64_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) { printf("%s cannot be read\n", p); exit(2); }
    fseek(f, 0, SEEK_END); *n = (uint64_t)ftell(f); rewind(f);
    uint8_t *b = (uint8_t *)malloc(*n + 1);
    if (!b || fread(b, 1, *n, f) != *n) exit(2);
    fclose(f);
    return b;
}
/* all values of a table as JSON lines, names and types first */
static char *t_text(W5Many *m, uint64_t *n) {
    char p[600];
    name_of(p, "dump.txt");
    FILE *f = fopen(p, "wb");
    if (!f) exit(2);
    for (uint32_t k = 0; k < w5set_ncols(m); k++) { uint32_t l; const uint8_t *nm = w5set_col_name(m, k, &l); fprintf(f, "%.*s %u\n", (int)l, nm, w5set_dtype(m, k)); }
    if (w5_dump(m, NULL, 0, NULL, 0, -1, 1, 0, 0, f, e, sizeof e)) fprintf(f, "ERROR %s", e);
    fclose(f);
    return (char *)t_get(p, n);
}
static int t_same(W5Many *a, W5Many *b) {
    if (!a || !b || w5set_rows(a) != w5set_rows(b) || w5set_ncols(a) != w5set_ncols(b)) return 0;
    uint64_t n, m;
    char *x = t_text(a, &n), *y = t_text(b, &m);
    const int same = n == m && !memcmp(x, y, n);
    free(x); free(y);
    return same;
}
/* the checker, which shares no code with the library: 0 when it accepts the whole file */
static int t_checker(const char *p) {
    V5cFile *f = v5c_open(p, 0, 0, 2 | V5C_KNOWS, e, sizeof e);
    const int bad = !f || v5c_verify(f, e, sizeof e) || v5c_trees(f, e, sizeof e) < 0;
    v5c_close(f);
    return bad;
}

typedef struct { W5In *in; uint32_t n; W5Keep keep; W5Many *m; char *name; } Src;
static void src_free(Src *s) { free(s->in); w5b_keep_free(&s->keep); w5set_close(s->m); free(s->name); }
static int src_of(Src *s, const char *path) {
    memset(s, 0, sizeof *s);
    if (!(s->m = w5set_open(path, 2, e, sizeof e))) return -1;
    s->n = w5set_ncols(s->m); s->in = (W5In *)calloc(s->n + 1, sizeof *s->in); s->name = vd_stem(path);
    for (uint32_t k = 0; k < s->n; k++) {
        if (w5_column_in(s->m, k, &s->in[k], &s->keep, e, sizeof e)) return -1;
        s->in[k].arr.lossy = s->in[k].arr.has_similarity = s->in[k].audio.lossy = s->in[k].audio.has_similarity = 0;      /* the values as they are */
    }
    return 0;
}
/* a table of random numbers and texts; clustered: sorted by its first column */
typedef struct { W5In in[3]; int64_t *id; double *x; uint8_t *text; uint64_t *ends, rows; } TMade;
static void made_new(TMade *t, uint64_t n) {
    memset(t, 0, sizeof *t);
    t->rows = n; t->id = (int64_t *)malloc(8 * n + 8); t->x = (double *)malloc(8 * n + 8); t->text = (uint8_t *)malloc(12 * n + 1); t->ends = (uint64_t *)malloc(8 * n + 8);
    uint64_t at = 0;
    for (uint64_t k = 0; k < n; k++) { t->id[k] = (int64_t)(rnd() % 5000); t->x[k] = (double)(rnd() % 100000) / 8; at += (uint64_t)sprintf((char *)t->text + at, "t%u", (unsigned)(rnd() % 300)); t->ends[k] = at; }
    static const char *nm[] = {"id", "x", "word"};
    for (int k = 0; k < 3; k++) { t->in[k].name = (const uint8_t *)nm[k]; t->in[k].name_len = (uint32_t)strlen(nm[k]); t->in[k].rows = n; }
    t->in[0].kind = t->in[1].kind = W5I_NUMBERS; t->in[0].nk = 'i'; t->in[1].nk = 'f'; t->in[0].nw = t->in[1].nw = 8; t->in[0].values = t->id; t->in[1].values = t->x;
    t->in[2].kind = W5I_TEXT; t->in[2].bytes = t->text; t->in[2].ends = t->ends;
}
static void made_free(TMade *t) { free(t->id); free(t->x); free(t->text); free(t->ends); }

/* one number out of a command; -1e300: it failed */
static double sql_one(Vdb *d, const char *q) {
    VdbResult *r = NULL;
    double v = -1e300;
    if (!vdb_query(d, q, NULL, 0, &r, e, sizeof e) && vdb_result_rows(r) == 1) { const VdbCell *c = vdb_result_cell(r, 0, 0); v = c->type == VDB_T_FLOAT ? c->f : (double)c->i; }
    vdb_result_free(r);
    return v;
}
/* commands over a file with several tables */
static void t_sql(void) {
    char p[600];
    name_of(p, "sql.vcol");
    TMade a, b;
    made_new(&a, 700); made_new(&b, 300);
    W5Write w, by;
    w5_write_defaults(&w); w5_write_defaults(&by);
    by.cluster_by = (const uint8_t *)"id"; by.cluster_len = 2;
    const W5TableIn t[2] = {{"sale", a.in, 3, &by, 0}, {"Sale", b.in, 3, NULL, 0}};
    OK(!w5_write_tables(p, t, 2, &w, e, sizeof e), "write");
    double sa = 0, sb = 0, pairs = 0;
    for (int k = 0; k < 700; k++) sa += a.x[k];
    for (int k = 0; k < 300; k++) sb += b.x[k];
    for (int k = 0; k < 700; k++) for (int q = 0; q < 300; q++) pairs += a.id[k] == b.id[q];
    VdbOpt o; memset(&o, 0, sizeof o);
    Vdb *d = NULL;
    OK(!vdb_open(p, &o, &d, e, sizeof e), "open");
    if (d) {
        OK(sql_one(d, "select count(*) from \"sale\"") == 700 && sql_one(d, "select count(*) from \"Sale\"") == 300, "rows");
        OK(sql_one(d, "select sum(x) from \"sale\"") == sa && sql_one(d, "select sum(x) from \"Sale\"") == sb, "sums");
        OK(sql_one(d, "select count(*) from \"sale\" l join \"Sale\" r on l.id = r.id") == pairs, "a join of both");
        OK(sql_one(d, "select count(*) from \"SALE\"") == -1e300, "neither of the two");
        OK(!vdb_begin(d, 0, e, sizeof e) && sql_one(d, "select count(*) from \"sale\"") == 700, "in a transaction");
        OK(!w5_write_tables(p, t + 1, 1, &w, e, sizeof e), "written anew");
        OK(!vdb_rollback(d, NULL, e, sizeof e), "rollback");
        OK(sql_one(d, "select count(*) from \"Sale\"") == 300, "after it");
        VdbResult *r = NULL;
        OK(vdb_exec(d, "delete from \"Sale\"", NULL, 0, NULL, &r, e, sizeof e), "a change is refused");
        vdb_result_free(r);
        vdb_close(d, e, sizeof e);
    }
    made_free(&a); made_free(&b);
}

/* ---- random changes of the tables of one file, compared with rows in memory after every step */
typedef struct { char name[24]; int64_t *id; uint32_t *word; uint64_t n; int versions; } Mem;      /* a row: a number and one of 300 words */
#define MEM_MOST 9
static char pc[600];
static void mem_in(const Mem *m, const uint64_t *pick, uint64_t n, W5In in[2], uint8_t **text, uint64_t **ends, int64_t **id) {
    static const char *nm[] = {"id", "word"};
    uint64_t at = 0;
    *text = (uint8_t *)malloc(8 * n + 8); *ends = (uint64_t *)malloc(8 * n + 8); *id = (int64_t *)malloc(8 * n + 8);
    for (uint64_t k = 0; k < n; k++) { const uint64_t q = pick ? pick[k] : k; (*id)[k] = m->id[q]; at += (uint64_t)sprintf((char *)*text + at, "w%u", m->word[q]); (*ends)[k] = at; }
    memset(in, 0, 2 * sizeof *in);
    for (int k = 0; k < 2; k++) { in[k].name = (const uint8_t *)nm[k]; in[k].name_len = (uint32_t)strlen(nm[k]); in[k].rows = n; }
    in[0].kind = W5I_NUMBERS; in[0].nk = 'i'; in[0].nw = 8; in[0].values = *id;
    in[1].kind = W5I_TEXT; in[1].bytes = *text; in[1].ends = *ends;
}
static int mem_do(const Mem *m, const uint64_t *pick, uint64_t n, const char *a, const W5Write *w, int what, const uint64_t *rows) {
    W5In in[2]; uint8_t *t; uint64_t *en; int64_t *id;
    mem_in(m, pick, n, in, &t, &en, &id);
    const int rc = what == 0 ? w5_append(a, in, 2, w, NULL, e, sizeof e) : what == 1 ? w5_update_rows(a, rows, n, in, 2, w, e, sizeof e) : what == 2 ? w5_write(a, in, 2, w, e, sizeof e) : w5file_table_add(pc, m->name, in, 2, NULL, e, sizeof e);
    free(t); free(en); free(id);
    return rc;
}
static void mem_more(Mem *m, uint64_t n) {
    m->id = (int64_t *)realloc(m->id, (m->n + n + 1) * 8); m->word = (uint32_t *)realloc(m->word, (m->n + n + 1) * 4);
    for (uint64_t k = 0; k < n; k++) { m->id[m->n] = (int64_t)(rnd() % 100000); m->word[m->n++] = (uint32_t)(rnd() % 300); }
}
static int mem_same(const Mem *m) {
    char *a = vdb_address(pc, "main", m->name);
    W5Many *s = w5set_open(a, 2, e, sizeof e);
    free(a);
    if (!s) return 0;
    W5Val x, y;
    int ok = w5set_rows(s) == m->n && w5set_ncols(s) == 2;
    if (!ok) snprintf(e, sizeof e, "%s: %llu rows and %u columns, not %llu", m->name, (unsigned long long)w5set_rows(s), w5set_ncols(s), (unsigned long long)m->n);
    if (ok && m->n) {
        ok = !w5set_values(s, 0, 0, m->n, &x, e, sizeof e);
        if (ok) { ok = !memcmp(x.data, m->id, m->n * 8); if (!ok) snprintf(e, sizeof e, "%s: numbers", m->name); w5v_free(&x); }
        if (ok && !(ok = !w5set_values(s, 1, 0, m->n, &y, e, sizeof e))) { w5set_close(s); return 0; }
        if (ok) {
            WJBuf b = {0};
            for (uint64_t k = 0; k < m->n && ok; k++) { char w[16]; const uint64_t l = (uint64_t)snprintf(w, sizeof w, "\"w%u\"", m->word[k]); b.n = 0; ok = !w5v_json(&y, k, 0, &b) && b.n == l && !memcmp(b.p, w, l); }
            if (!ok) snprintf(e, sizeof e, "%s: words", m->name);
            free(b.p); w5v_free(&y);
        }
    }
    w5set_close(s);
    return ok;
}
static uint64_t some_rows(const Mem *m, uint64_t **rows) {            /* rising, at least one, never all of a table with more than one */
    uint64_t n = 0;
    *rows = (uint64_t *)malloc((m->n + 1) * 8);
    const uint64_t one = 1 + rnd() % 9;
    for (uint64_t k = 0; k < m->n; k++) if (!(rnd() % one) && n + 1 < m->n) (*rows)[n++] = k;
    if (!n && m->n) (*rows)[n++] = rnd() % m->n;
    return n;
}
static uint64_t file_len(const char *p) { V9Stat st; return v9_stat(p, &st) ? 0 : (uint64_t)st.st_size; }
static void t_changes(int steps) {
    Mem m[MEM_MOST]; int n = 0, made = 0;
    memset(m, 0, sizeof m);
    name_of(pc, "changes.vcol");
    v9_unlink(pc);
    int did[14] = {0};
    for (int step = 0; step < steps; step++) {
        W5Write w; w5_write_defaults(&w);
        int what = step < 3 ? 0 : (int)(rnd() % 14), rc = 0;
        if (what == 0 && n == MEM_MOST) what = 1;
        Mem *t = n ? &m[rnd() % (uint32_t)n] : m;
        char *a = n ? vdb_address(pc, "main", t->name) : NULL;
        uint64_t *rows = NULL, k;
        char say[80];
        snprintf(say, sizeof say, "step %d, %d on '%s' with %llu rows", step, what, n ? t->name : "", (unsigned long long)(n ? t->n : 0));
        if (what >= 5 && what <= 7 && n && !t->n) what = 1;
        switch (what) {
        case 0:                                                      /* a new table, now and then without rows */
            t = &m[n]; memset(t, 0, sizeof *t);
            snprintf(t->name, sizeof t->name, "table %c%d", "aA"[rnd() % 2], made++);
            mem_more(t, rnd() % 4 ? 1 + rnd() % 400 : 0);
            rc = mem_do(t, NULL, t->n, NULL, &w, 3, NULL); n++;
            break;
        case 1: case 2: case 3: case 4: {                            /* rows at the end */
            const uint64_t had = t->n, more = 1 + rnd() % (rnd() % 3 ? 8 : 300);
            if (t->versions) w.versioned = (int)(rnd() % 2);
            mem_more(t, more);
            Mem tail = *t; tail.id += had; tail.word += had;
            rc = mem_do(&tail, NULL, more, a, &w, 0, NULL);
            break; }
        case 5: case 6: {                                            /* other values */
            const uint64_t c = some_rows(t, &rows);
            if (!(rnd() % 4)) { w.versioned = 1; t->versions = 1; }
            if (!(rnd() % 4) && !t->versions) w.purge = W5_PURGE_NOW;
            for (k = 0; k < c; k++) { t->id[rows[k]] = (int64_t)(rnd() % 100000); t->word[rows[k]] = (uint32_t)(rnd() % 300); }
            rc = mem_do(t, rows, c, a, &w, 1, rows);
            break; }
        case 7: {                                                    /* rows go */
            const uint64_t c = some_rows(t, &rows);
            uint64_t to = 0, z = 0;
            for (k = 0; k < t->n; k++) { if (z < c && rows[z] == k) { z++; continue; } t->id[to] = t->id[k]; t->word[to++] = t->word[k]; }
            t->n = to;
            rc = w5_delete_rows(a, rows, c, &w, e, sizeof e);
            break; }
        case 8:                                                      /* another name */
            if (rnd() % 2) { char to[24]; snprintf(to, sizeof to, "other %d", made++); rc = w5file_table_rename(pc, t->name, to, e, sizeof e); memcpy(t->name, to, sizeof to); }
            break;
        case 9:                                                      /* a table goes */
            if (n > 2) { rc = w5file_table_drop(pc, t->name, e, sizeof e); free(t->id); free(t->word); *t = m[--n]; memset(&m[n], 0, sizeof m[n]); }
            break;
        case 10: rc = rnd() % 2 ? t->n ? w5_compact(a, &w, e, sizeof e) : 0 : w5_compact(pc, &w, e, sizeof e); break;
        case 11:                                                     /* repair bytes for the file, or old values out of it */
            if (rnd() % 3) { rc = cln_file(pc, e, sizeof e); OK(rc || !cln_waits(pc, say, sizeof say), "%s: still old values", say); }
            else rc = w5_fec_add(pc, 10, e, sizeof e);
            break;
        case 12:                                                     /* all rows are others, or none */
            t->n = 0; t->versions = 0; mem_more(t, rnd() % 3 ? 1 + rnd() % 200 : 0);
            rc = mem_do(t, NULL, t->n, a, &w, 2, NULL);
            break;
        case 13: {                                                   /* a change that fails leaves all as it was */
            const uint64_t was = file_len(pc);
            const uint64_t far = t->n + 5;
            OK(w5_update_rows(a, &far, 1, NULL, 0, &w, e, sizeof e), "%s", say);
            OK(w5file_table_rename(pc, "nothing", "x", e, sizeof e) == VU_E_NOTFOUND && w5file_table_add(pc, t->name, NULL, 0, NULL, e, sizeof e), "%s", say);
            if (n > 1) OK(w5file_table_rename(pc, m[0].name, m[1].name, e, sizeof e) == VU_E_EXISTS, "%s", say);
            OK(file_len(pc) <= was, "%s: longer than before", say);      /* shorter: the clean-up came in between */
            break; }
        default: break;
        }
        did[what]++;
        OK(!rc, "%s: %d", say, rc);
        uint64_t g; uint32_t sg; uint64_t rw, all = 0;
        const int box = w5box_is(pc);
        if (box) OK(!w5box_verify_chain(pc, &g, &sg, &rw, e, sizeof e), "%s: the chain", say);
        for (int q = 0; q < n; q++) { OK(mem_same(&m[q]), "%s: then '%s'", say, m[q].name); all += m[q].n; }
        if (box) OK(rw >= all, "%s: all rows", say);                  /* deleted ones count until the table is written again */
        W5FileTables l;
        const int bad = w5file_tables(pc, &l, e, sizeof e);
        OK(!bad && l.named && (int)l.n == n, "%s: the list", say);
        if (!bad) w5file_tables_free(&l);
        free(a); free(rows);
        if (failed > 20) break;
    }
    printf("changes:"); for (int k = 0; k < 14; k++) printf(" %d", did[k]); printf("\n");
    for (int k = 0; k < n; k++) { free(m[k].id); free(m[k].word); }
}

/* ---- writers that are killed, and readers beside writers: in every row the word is that of the number, in every state */
#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
static void even_rows(Mem *m, uint64_t n) { m->n = 0; mem_more(m, n); for (uint64_t k = 0; k < n; k++) m->word[k] = (uint32_t)(m->id[k] % 300); }
static int even_ok(const char *name) {                               /* -> 1, 0: a row is wrong or it does not open */
    char *a = vdb_address(pc, "main", name);
    W5Many *s = w5set_open(a, 2, e, sizeof e);
    free(a);
    if (!s) return 0;
    const uint64_t n = w5set_rows(s);
    W5Val x, y; WJBuf b = {0};
    int ok = !n || !w5set_values(s, 0, 0, n, &x, e, sizeof e);
    if (ok && n && !(ok = !w5set_values(s, 1, 0, n, &y, e, sizeof e))) w5v_free(&x);
    else if (ok && n) {
        for (uint64_t k = 0; k < n && ok; k++) { char w[16]; const uint64_t l = (uint64_t)snprintf(w, sizeof w, "\"w%u\"", (unsigned)(((const int64_t *)x.data)[k] % 300)); b.n = 0; ok = !w5v_json(&y, k, 0, &b) && b.n == l && !memcmp(b.p, w, l); }
        if (!ok) snprintf(e, sizeof e, "%s: a row of two states", name);
        w5v_free(&x); w5v_free(&y);
    }
    free(b.p); w5set_close(s);
    return ok;
}
static const char *const even_name[3] = {"one", "two", "three"};
static int even_step(Mem *m) {                                       /* one change of one of the three */
    char *a = vdb_address(pc, "main", even_name[rnd() % 3]);
    W5Write w; w5_write_defaults(&w);
    const uint64_t rows[3] = {0, 3, 7};
    int rc;
    switch (rnd() % 6) {
    case 0: case 1: even_rows(m, 1 + rnd() % 60); rc = mem_do(m, NULL, m->n, a, &w, 0, NULL); break;
    case 2: even_rows(m, 3); rc = mem_do(m, NULL, 3, a, &w, 1, rows); break;
    case 3: rc = w5_delete_rows(a, rows, 2, &w, e, sizeof e); break;
    case 4: even_rows(m, 20 + rnd() % 200); rc = mem_do(m, NULL, m->n, a, &w, 2, NULL); break;
    default: rc = rnd() % 2 ? w5_compact(a, &w, e, sizeof e) : cln_file(pc, e, sizeof e); break;
    }
    free(a);
    return rc;
}
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void t_killed(int times, double readers) {
    Mem m; memset(&m, 0, sizeof m);
    name_of(pc, "killed.vcol");
    v9_unlink(pc);
    W5In in[2]; uint8_t *t; uint64_t *en; int64_t *id;
    for (int k = 0; k < 3; k++) { even_rows(&m, 100); mem_in(&m, NULL, m.n, in, &t, &en, &id); OK(!w5file_table_add(pc, even_name[k], in, 2, NULL, e, sizeof e), "a table"); free(t); free(en); free(id); }
    OK(!w5_fec_add(pc, 10, e, sizeof e), "repair bytes");
    fflush(stdout);
    for (int k = 0; k < times; k++) {
        const uint64_t sd = rnd();
        const pid_t p = fork();
        if (!p) { seed = sd | 1; for (;;) if (even_step(&m)) { fprintf(stderr, "in the child: %s\n", e); _exit(1); } }
        struct timespec w = {0, (long)(rnd() % 40000000)};
        nanosleep(&w, NULL);
        int st = 0;
        kill(p, SIGKILL); waitpid(p, &st, 0);
        OK(WIFSIGNALED(st), "round %d: the writer had an error", k);
        for (int q = 0; q < 3; q++) OK(even_ok(even_name[q]), "round %d: read behind it", k);
        if (k % 4 == 0) { OK(!even_step(&m), "round %d: the next writer", k); uint64_t g, r; uint32_t s; OK(!w5box_verify_chain(pc, &g, &s, &r, e, sizeof e), "round %d: the chain", k); }
    }
    /* two writers and two readers */
    pid_t p[4];
    for (int q = 0; q < 4; q++) {
        const uint64_t sd = rnd();
        if ((p[q] = fork())) continue;
        seed = sd | 1;
        const double end = now_s() + readers;
        uint64_t n = 0;
        while (now_s() < end) { if (q < 2 ? even_step(&m) : !even_ok(even_name[rnd() % 3])) { fprintf(stderr, "%s %d, step %llu: %s\n", q < 2 ? "writer" : "reader", q, (unsigned long long)n, e); _exit(1); } n++; }
        fprintf(stderr, "%s %d: %llu steps\n", q < 2 ? "writer" : "reader", q, (unsigned long long)n);
        _exit(0);
    }
    for (int q = 0; q < 4; q++) { int st; waitpid(p[q], &st, 0); OK(WIFEXITED(st) && !WEXITSTATUS(st), "%s %d", q < 2 ? "writer" : "reader", q); }
    free(m.id); free(m.word);
}
#endif

/* a table that is written whole through its address: made, made anew, by a stream; then the commands of db/tables.h */
static char *slashes(const char *q) {                                /* a path of Windows in a JSON text: with / in it */
    char *o = v9_strdup(q);
#ifdef _WIN32
    for (char *p = o; *p; p++) if (*p == '\\' && p[1] != '"') *p = '/';
#endif
    return o;
}
static int say(const char *q0, WJBuf *o) { char *q = slashes(q0); o->n = 0; const int rc = vcol_tables(q, strlen(q), o, e, sizeof e); free(q); wjb_put(o, "", 1); o->n--; return rc; }
static void t_by_address(void) {
    Mem m[3]; W5Write w; w5_write_defaults(&w);
    memset(m, 0, sizeof m);
    name_of(pc, "address.vcol"); v9_unlink(pc);
    static const char *nm[3] = {"a", "b", "c"};
    for (int k = 0; k < 3; k++) { strcpy(m[k].name, nm[k]); mem_more(&m[k], 100 + 50 * (uint64_t)k); }
    for (int turn = 0; turn < 3; turn++) for (int k = 0; k < 3; k++) {
        char *a = vdb_address(pc, "main", nm[k]);
        if (turn) { m[k].n = 0; mem_more(&m[k], 1 + rnd() % 400); }
        if ((k + turn) % 2) OK(!mem_do(&m[k], NULL, m[k].n, a, &w, 2, NULL), "'%s', turn %d", nm[k], turn);
        else {
            W5StreamOpt so = {.mode = W5SW_NEW};
            W5StreamWriter *sw = w5sw_open_opt(a, &w, &so, e, sizeof e);
            OK(sw != NULL, "a stream");
            for (uint64_t at = 0; sw && at < m[k].n; at += 60) {
                Mem x = m[k]; x.id += at; x.word += at; x.n = m[k].n - at < 60 ? m[k].n - at : 60;
                W5In in[2]; uint8_t *t; uint64_t *en; int64_t *id;
                mem_in(&x, NULL, x.n, in, &t, &en, &id);
                OK(!w5sw_push(sw, in, 2, e, sizeof e), "push");
                free(t); free(en); free(id);
            }
            if (sw) OK(!w5sw_finish(sw, NULL, e, sizeof e), "'%s', turn %d, a stream", nm[k], turn);
        }
        for (int q = 0; q < (turn ? 3 : k + 1); q++) OK(mem_same(&m[q]), "turn %d, '%s' written, then '%s'", turn, nm[k], nm[q]);
        free(a);
    }
    char *a = vdb_address(pc, "other", "x");
    OK(mem_do(&m[0], NULL, 5, a, &w, 2, NULL), "a plain file has only main");
    free(a);
    /* the commands */
    char q[3000], all[600], dir[600], one[700]; WJBuf o = {0};
    name_of(all, "packed.vcol"); name_of(dir, "folder"); v9_unlink(all);
    snprintf(q, sizeof q, "{\"do\":\"list\",\"path\":\"%s\"}", pc);
    OK(!say(q, &o) && strstr((char *)o.p, "\"named\":true") && strstr((char *)o.p, "\"name\":\"b\",\"id\":1"), "%s", (char *)o.p);
    snprintf(q, sizeof q, "{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s\",\"replace\":true}", pc, dir);
    OK(!say(q, &o) && strstr((char *)o.p, "/c.vcol"), "%s", (char *)o.p);
    snprintf(q, sizeof q, "{\"do\":\"pack\",\"path\":\"%s\",\"files\":[\"%s/a.vcol\",{\"path\":\"%s\",\"table\":\"b\",\"name\":\"b:b?\"}]}", all, dir, pc);
    OK(!say(q, &o), "pack"); OK(say(q, &o) == VU_E_EXISTS, "once");
    snprintf(q, sizeof q, "{\"do\":\"pack\",\"path\":\"%s\",\"append\":true,\"files\":[\"%s/c.vcol\",\"%s/a.vcol\"]}", all, dir, dir);
    OK(say(q, &o) == VU_E_EXISTS, "a name twice");
    snprintf(q, sizeof q, "{\"do\":\"list\",\"path\":\"%s\"}", all);
    OK(!say(q, &o) && !strstr((char *)o.p, "\"c\""), "and nothing of it: %s", (char *)o.p);
    snprintf(q, sizeof q, "{\"do\":\"pack\",\"path\":\"%s\",\"append\":true,\"files\":[\"%s/c.vcol\"]}", all, dir);
    OK(!say(q, &o), "append");
    snprintf(q, sizeof q, "{\"do\":\"pack\",\"path\":\"%s\",\"append\":true,\"files\":[{\"path\":\"%s/c.vcol\",\"name\":\"c2\"},{\"path\":\"%s/b.vcol\",\"name\":\"b2\"},{\"path\":\"%s/a.vcol\",\"name\":\"a2\"}]}", all, dir, dir, dir);
    OK(!say(q, &o), "three more");
    static const char *const three[3] = {"a2", "b2", "c2"};
    { char was[600]; strcpy(was, pc); strcpy(pc, all); for (int k = 0; k < 3; k++) { Mem x = m[k]; strcpy(x.name, three[k]); OK(mem_same(&x), "%s", three[k]); } strcpy(pc, was); }
    snprintf(q, sizeof q, "{\"do\":\"rename\",\"path\":\"%s\",\"table\":\"b:b?\",\"to\":\"con\"}", all); OK(!say(q, &o), "rename");
    snprintf(q, sizeof q, "{\"do\":\"add\",\"path\":\"%s\",\"table\":\"A\",\"rows\":[{\"x\":1},{\"x\":2}]}", all); OK(!say(q, &o) && strstr((char *)o.p, "\"rows\":2"), "add");
    snprintf(q, sizeof q, "{\"do\":\"unpack\",\"path\":\"%s\",\"to\":\"%s/more\",\"replace\":true}", all, dir);
    OK(!say(q, &o) && strstr((char *)o.p, "/_con.vcol") && strstr((char *)o.p, "/A-2.vcol"), "%s", (char *)o.p);
    snprintf(q, sizeof q, "{\"do\":\"drop\",\"path\":\"%s\",\"table\":\"A\"}", all); OK(!say(q, &o), "drop"); OK(say(q, &o) == VU_E_NOTFOUND, "gone");
    snprintf(q, sizeof q, "{\"do\":\"dance\",\"path\":\"%s\"}", all); OK(say(q, &o) == VU_E_ARG, "no such word");
    strcpy(one, pc); strcpy(pc, all);
    strcpy(m[1].name, "con");
    for (int k = 0; k < 3; k++) OK(mem_same(&m[k]), "packed: '%s'", m[k].name);
    /* a database of it, with the same tables */
    OK(!vdb_init(all, NULL, e, sizeof e), "a database");
    for (int k = 0; k < 3; k++) OK(mem_same(&m[k]), "in a database: '%s'", m[k].name);
    strcpy(pc, one);
    free(o.p);
    for (int k = 0; k < 3; k++) { free(m[k].id); free(m[k].word); }
}

/* files that had one table: one image, several segments, with changes; the same as before after a second table came */
/* a program that stays idle after it deleted rows: the clean-up runs beside it, takes the old values out and lets go of the file */
static void t_idle(void) {
    char p[600]; name_of(p, "idle.vcol"); v9_unlink(p);
    Mem m; memset(&m, 0, sizeof m); W5In in[2]; uint8_t *t; uint64_t *en; int64_t *id;
    for (int k = 0; k < 2; k++) { mem_more(&m, 5000); mem_in(&m, NULL, m.n, in, &t, &en, &id); OK(!w5file_table_add(p, k ? "b" : "a", in, 2, NULL, e, sizeof e), "a table"); free(t); free(en); free(id); m.n = 0; }
    char *a = vdb_address(p, NULL, "a"); W5Write w; w5_write_defaults(&w); uint64_t *rows = malloc(4000 * 8); for (uint64_t k = 0; k < 4000; k++) rows[k] = k;
    OK(!w5_delete_rows(a, rows, 4000, &w, e, sizeof e), "rows go");
    V9Stat was, now; OK(!v9_stat(p, &was), "the file"); now = was;
    for (int k = 0; k < 200 && now.st_size >= was.st_size; k++) { struct timespec s = {0, 50000000}; nanosleep(&s, NULL); (void)v9_stat(p, &now); }
    OK(now.st_size < was.st_size, "the old values are gone while the program is idle: %lld bytes, %lld before", (long long)now.st_size, (long long)was.st_size);
    OK(!w5_delete_rows(a, rows, 10, &w, e, sizeof e), "and the next change goes on");
    W5Many *s = w5set_open(a, 2, e, sizeof e); OK(s && w5set_rows(s) == 990, "its rows"); if (s) w5set_close(s);
    /* all rows go while the table is open for that, then some come: the image without rows and the next one begin at the same row */
    OK(!w5_delete(a, 0, 990, &w, e, sizeof e), "every row goes");
    for (int k = 0; k < 2; k++) { mem_more(&m, 5); mem_in(&m, NULL, m.n, in, &t, &en, &id); OK(!w5_append(a, in, 2, &w, NULL, e, sizeof e), "rows come back"); free(t); free(en); free(id); m.n = 0; }
    { uint64_t g, r; uint32_t sg; OK(!w5box_verify_chain(p, &g, &sg, &r, e, sizeof e), "the chain"); } s = w5set_open(a, 2, e, sizeof e); OK(s && w5set_rows(s) == 10, "ten rows"); if (s) w5set_close(s);
    free(a); free(rows); free(m.id); free(m.word); v9_unlink(p);
}
static void t_second(void) {
    for (int kind = 0; kind < 4; kind++) {
        Mem m[2]; W5In in[2]; uint8_t *t; uint64_t *en; int64_t *id;
        memset(m, 0, sizeof m);
        name_of(pc, "second.vcol"); v9_unlink(pc);
        strcpy(m[0].name, "tables-second"); strcpy(m[1].name, "two");
        mem_more(&m[0], 50); mem_more(&m[1], 20);
        W5Write w; w5_write_defaults(&w); w.safe = kind == 3;
        mem_in(&m[0], NULL, 50, in, &t, &en, &id);
        OK(!w5_write(pc, in, 2, &w, e, sizeof e), "kind %d", kind);
        free(t); free(en); free(id); w.safe = 0;
        if (kind == 1 || kind == 2) { Mem x = m[0]; mem_more(&m[0], 30); x = m[0]; x.id += 50; x.word += 50; OK(!mem_do(&x, NULL, 30, pc, &w, 0, NULL), "kind %d, more", kind); }
        if (kind == 2) { const uint64_t r = 7; m[0].id[7] = 1; m[0].word[7] = 2; OK(!mem_do(&m[0], &r, 1, pc, &w, 1, &r), "kind %d, a change", kind); }
        OK(!mem_do(&m[1], NULL, 20, NULL, &w, 3, NULL), "kind %d, the second", kind);
        uint64_t g, r; uint32_t s;
        for (int k = 0; k < 2; k++) OK(mem_same(&m[k]), "kind %d, '%s'", kind, m[k].name);
        OK(!w5box_verify_chain(pc, &g, &s, &r, e, sizeof e) && r == m[0].n + 20, "kind %d, the chain", kind);
        OK(!w5_compact(pc, &w, e, sizeof e), "kind %d, fold", kind);
        for (int k = 0; k < 2; k++) OK(mem_same(&m[k]), "kind %d, '%s' folded", kind, m[k].name);
        for (int k = 0; k < 2; k++) { free(m[k].id); free(m[k].word); }
    }
}

/* every file as one of the tables of a large one, and in small groups */
static void t_types(char **files, int n) {
    if (!n) return;
    Src *s = (Src *)calloc((size_t)n, sizeof *s);
    W5TableIn *t = (W5TableIn *)calloc((size_t)n, sizeof *t);
    char p[600], one[600];
    int have = 0;
    for (int k = 0; k < n; k++) {
        const int bad = src_of(&s[have], files[k]);
        OK(!bad, "%s", files[k]);
        if (bad) { src_free(&s[have]); continue; }
        t[have] = (W5TableIn){s[have].name, s[have].in, s[have].n, NULL, 0};
        have++;
    }
    name_of(p, "types.vcol"); name_of(one, "one.vcol");
    W5Write w;
    w5_write_defaults(&w);
    for (int turn = 0, from = 0; turn < 1 + (have + 4) / 5; turn++) {      /* all of them, then by five */
        const int step = !turn ? have : have - from < 5 ? have - from : 5;
        const int bad = w5_write_tables(p, t + from, (uint32_t)step, &w, e, sizeof e);
        OK(!bad, "write from %d, %d tables", from, step);
        OK(!t_checker(p), "the checker, from %d, %d tables", from, step);
        W5FileTables l;
        const int bl = w5file_tables(p, &l, e, sizeof e);
        OK(!bl && l.named && (int)l.n == step, "the list");
        for (int k = 0; k < step && !bl; k++) {
            OK(!strcmp(l.t[k].name, t[from + k].name) && l.t[k].id == (uint32_t)k && l.t[k].rows == w5set_rows(s[from + k].m), "entry %d", k);
            W5Many *m = w5set_open_table(p, "main", t[from + k].name, 2, e, sizeof e);
            OK(m, "open %s", t[from + k].name);
            /* what a file of its own holds: a form that a type takes only when it is written is the same there */
            W5Write alone = w; alone.partition_rows = 1ull << 31;      /* the checker reads one image */
            const int bo = w5_write(one, t[from + k].in, t[from + k].n, &alone, e, sizeof e);
            if (!bo) OK(!t_checker(one), "the checker, %s alone", t[from + k].name);
            W5Many *o = bo ? NULL : w5set_open(one, 2, e, sizeof e);
            OK(o && t_same(m, o), "the values of %s", t[from + k].name);
            OK(m && !w5r_verify(w5set_file(m, 0, NULL), e, sizeof e), "verify %s", t[from + k].name);
            w5set_close(m); w5set_close(o);
        }
        if (!bl) w5file_tables_free(&l);
        if (!bad && step > 1) {                                      /* the first one goes, so the others leave the image they shared; then one is emptied and filled again */
            OK(!w5file_table_drop(p, t[from].name, e, sizeof e), "drop %s", t[from].name);
            uint64_t g; uint32_t sg; uint64_t rw;
            OK(!w5box_verify_chain(p, &g, &sg, &rw, e, sizeof e), "after the drop, from %d", from);
            for (int k = 1; k < step; k++) {
                char *a = vdb_address(p, "main", t[from + k].name);
                W5Many *o = w5_write(one, t[from + k].in, t[from + k].n, &w, e, sizeof e) ? NULL : w5set_open(one, 2, e, sizeof e), *m = w5set_open(a, 2, e, sizeof e);
                OK(o && m && t_same(m, o), "%s apart", t[from + k].name);
                w5set_close(m);
                if (turn) {
                    OK(!w5_delete(a, 0, w5set_rows(o), &w, e, sizeof e), "%s emptied", t[from + k].name);
                    m = w5set_open(a, 2, e, sizeof e);
                    int like = m && w5set_rows(m) == 0 && w5set_ncols(m) == w5set_ncols(o);
                    for (uint32_t c = 0; like && c < w5set_ncols(o); c++) like = w5set_col_dtype(m, c) == w5set_col_dtype(o, c);
                    VuSchema x = {0}, y = {0};
                    OK(like && !vu_schema_of(m, &x, e, sizeof e) && !vu_schema_of(o, &y, e, sizeof e) && x.n == y.n, "%s without rows", t[from + k].name);
                    for (uint32_t c = 0; c < x.n && c < y.n; c++) OK(vu_same_type(&x.f[c], &y.f[c]), "%s without rows: column %u", t[from + k].name, c);
                    vu_schema_free(&x); vu_schema_free(&y);
                    w5set_close(m);
                    OK(!w5_append(a, t[from + k].in, t[from + k].n, &w, NULL, e, sizeof e), "%s filled again", t[from + k].name);
                    m = w5set_open(a, 2, e, sizeof e);
                    OK(m && t_same(m, o), "%s as it was", t[from + k].name);
                    w5set_close(m);
                }
                w5set_close(o); free(a);
            }
            OK(!w5box_verify_chain(p, &g, &sg, &rw, e, sizeof e), "at the end, from %d", from);
        }
        if (turn) from += step;
    }
    for (int k = 0; k < have; k++) src_free(&s[k]);
    free(s); free(t);
}

/* sizes, a sorted table between others, events, records, directories of values, error correction */
static void t_made(void) {
    char p[600], one[600];
    name_of(p, "made.vcol"); name_of(one, "one.vcol");
    for (int round = 0; round < 30; round++) {
        const uint32_t n = round == 0 ? 300 : 1 + (uint32_t)(rnd() % 6);
        TMade *m = (TMade *)calloc(n, sizeof *m);
        W5TableIn *t = (W5TableIn *)calloc(n, sizeof *t);
        W5Write *w = (W5Write *)calloc(n, sizeof *w), all;
        char (*nm)[24] = (char (*)[24])calloc(n, 24);
        const char *dirs[] = {"word"};
        W5Event ev[2] = {{3, 1, 0x40, 0x43, 7, (const uint8_t *)"x", 1, 0}, {9, 1, 0x43, 0x63, 8, (const uint8_t *)"x", 1, 0}};
        W5Ext xt = {(const uint8_t *)"my.note", 7, -1, 0, 0, (const uint8_t *)"hello", 5, 0};
        w5_write_defaults(&all);
        if (round % 5 == 1) all.fec_pct = 5;
        if (round % 7 == 2) all.optimize = 1;
        all.partition_rows = 1000 + rnd() % 3000;
        for (uint32_t k = 0; k < n; k++) {
            made_new(&m[k], round == 0 ? rnd() % 20 : rnd() % 9 == 0 ? 0 : rnd() % 9000);
            snprintf(nm[k], 24, k % 3 == 1 ? "Tabelle %u" : k % 3 ? "tabelle %u" : "\xC3\xA4 %u", k / 3);
            if (rnd() % 2) { w[k].cluster_by = (const uint8_t *)"id"; w[k].cluster_len = 2; w[k].forget_order = (int)(rnd() % 2); }
            if (rnd() % 3 == 0) { w[k].hash_dir = dirs; w[k].nhash_dir = 1; }
            if (rnd() % 3 == 0) { w[k].events = ev; w[k].nevents = 2; }
            if (rnd() % 3 == 0) { w[k].ext = &xt; w[k].next = 1; }
            t[k] = (W5TableIn){nm[k], m[k].in, 3, rnd() % 5 ? &w[k] : NULL, 0};
        }
        OK(!w5_write_tables(p, t, n, &all, e, sizeof e), "write %u tables", n);
        OK(!t_checker(p), "the checker, round %d", round);
        for (uint32_t k = 0; k < n; k++) {
            W5Many *a = w5set_open_table(p, "main", nm[k], 2, e, sizeof e), *b = NULL;
            W5Write o = all;
            if (t[k].w) { o.cluster_by = w[k].cluster_by; o.cluster_len = w[k].cluster_len; o.forget_order = w[k].forget_order; o.hash_dir = w[k].hash_dir; o.nhash_dir = w[k].nhash_dir; o.events = w[k].events; o.nevents = w[k].nevents; o.ext = w[k].ext; o.next = w[k].next; }
            OK(!w5_write(one, m[k].in, 3, &o, e, sizeof e) && (b = w5set_open(one, 2, e, sizeof e)), "alone");
            OK(t_same(a, b), "table %s, round %d", nm[k], round);
            if (a && b) {
                W5R *x = w5set_file(a, 0, NULL), *y = w5set_file(b, 0, NULL);
                WJBuf h = {0}, i = {0};
                OK(w5r_next(x) == w5r_next(y) && w5r_cluster(x) == w5r_cluster(y) && w5r_mode(x) == w5r_mode(y), "records %u %u", w5r_next(x), w5r_next(y));
                OK(!w5r_history(x, &h, e, sizeof e) && !w5r_history(y, &i, e, sizeof e) && h.n == i.n && !memcmp(h.p, i.p, h.n), "history");
                free(h.p); free(i.p);
                uint64_t *ra = w5r_original_rows(x, e, sizeof e), *rb = w5r_original_rows(y, e, sizeof e);
                OK(!ra == !rb && (!ra || !memcmp(ra, rb, 8 * w5r_rows(x))), "the order that it had");
                free(ra); free(rb);
            }
            w5set_close(a); w5set_close(b);
        }
        for (uint32_t k = 0; k < n; k++) made_free(&m[k]);
        free(m); free(t); free(w); free(nm);
    }
}

/* names that cannot be, wrong calls */
static void t_wrong(void) {
    char p[600];
    name_of(p, "wrong.vcol");
    TMade m;
    made_new(&m, 100);
    static const char *bad[][2] = {{"a", "a"}, {"", "b"}, {"a\nb", "b"}, {"\xFF", "b"}, {"a\x7F", "b"}};
    W5Write w;
    w5_write_defaults(&w);
    for (size_t k = 0; k < sizeof bad / sizeof *bad; k++) {
        W5TableIn t[2] = {{bad[k][0], m.in, 3, NULL, 0}, {bad[k][1], m.in, 3, NULL, 0}};
        V9Stat st;
        OK(w5_write_tables(p, t, 2, &w, e, sizeof e) && *e && v9_stat(p, &st), "names %u", (unsigned)k);
    }
    char longest[1002];
    memset(longest, 'n', 1001); longest[1001] = 0;
    W5TableIn t[3] = {{"a", m.in, 3, NULL, 0}, {"A", m.in, 2, NULL, 0}, {longest, m.in, 1, NULL, 0}};
    OK(w5_write_tables(p, t, 3, &w, e, sizeof e), "1001 bytes");
    longest[1000] = 0;
    OK(!w5_write_tables(p, t, 3, &w, e, sizeof e) && !t_checker(p), "1000 bytes, a and A");
    w.safe = 1;
    OK(w5_write_tables(p, t, 2, &w, e, sizeof e) && strstr(e, "safe"), "safe");
    OK(!w5set_open(p, 2, e, sizeof e) && strstr(e, "'a', 'A'"), "without a name");
    OK(!w5set_open_table(p, "main", "b", 2, e, sizeof e) && *e, "a table that is not there");
    OK(!w5set_open_table(p, "other", "a", 2, e, sizeof e) && *e, "a database that is not there");
    W5Many *s = w5set_open_table(p, "main", "A", 2, e, sizeof e);
    OK(s && w5set_ncols(s) == 2, "A is not a");
    w5set_close(s);
    made_free(&m);
}

/* ---- damage. mend: sums and digests that fit what is written there now, so that only the rules can refuse it */
static void mend(uint8_t *b, uint64_t n) {
    const uint32_t B = vcol_hdr_at(b);
    const uint64_t hlen = hdr_g64(b + B), start = hdr_g64(b + hlen + 24);
    uint8_t *md = b + hlen + 72, dg[32];
    const uint64_t ml = start - hlen - 72;
    const uint32_t k = md[6];
    if (n < start || 16 + 32ull * k > ml) return;
    for (uint32_t q = 0; q < k; q++) { uint8_t *d = md + 16 + 32 * q; const uint64_t o = hdr_g64(d + 8), l = hdr_g64(d + 16); if (o <= ml && l <= ml - o) { const uint32_t c = v5_crc(0, md + o, l); memcpy(d + 24, &c, 4); } }
    const uint32_t c = v5_crc(v5_crc(0, md, 8), md + 16, 32ull * k);
    memcpy(md + 8, &c, 4);
    v9_sha256(md, ml, dg);
    memcpy(b + B + VCOL_B_META_SHA, dg, 32); memcpy(b + VCOL_OFF_META_SHA, dg, 32);
    hdr_digest(b, hlen, dg);
    memcpy(b + VCOL_OFF_HDR_SHA, dg, 32);
}
static int both(const uint8_t *b, uint64_t n, int *lib) {             /* 1: they agree */
    char x[200] = "", y[200] = "";
    V5File *f = v5_open_buf(b, n, 2 | V5_KNOWS, x, sizeof x);
    V5cFile *g = v5c_open_buf(b, n, 2 | V5C_KNOWS, y, sizeof y);
    const int one = !f == !g;
    *lib = f != NULL;
    if (!one) snprintf(e, sizeof e, "library: %s; checker: %s", f ? "reads it" : x, g ? "reads it" : y);
    v5_close(f); v5c_close(g);
    return one;
}
static void t_damage(void) {
    char p[600];
    name_of(p, "damage.vcol");
    TMade m[3];
    W5TableIn t[3];
    W5Write w, own;
    W5Event ev = {3, 1, 0x40, 0x43, 7, (const uint8_t *)"x", 1, 0};
    W5Ext xt = {(const uint8_t *)"my.note", 7, -1, 0, 0, (const uint8_t *)"hello", 5, 0};
    static const char *nm[] = {"first", "second", "third"};
    w5_write_defaults(&w); w5_write_defaults(&own);
    own.cluster_by = (const uint8_t *)"id"; own.cluster_len = 2; own.events = &ev; own.nevents = 1; own.ext = &xt; own.next = 1;
    for (int k = 0; k < 3; k++) { made_new(&m[k], 200 + 100 * (uint64_t)k); t[k] = (W5TableIn){nm[k], m[k].in, 3, k == 2 ? NULL : &own, 0}; }
    OK(!w5_write_tables(p, t, 3, &w, e, sizeof e), "write");
    uint64_t n;
    uint8_t *b = t_get(p, &n), *x = (uint8_t *)malloc(n);
    const uint64_t B = vcol_hdr_at(b), hlen = hdr_g64(b + B), start = hdr_g64(b + hlen + 24);
    int reads, refused = 0, total = 0;
    memcpy(x, b, n); mend(x, n);
    OK(!memcmp(x, b, n) && both(x, n, &reads) && reads, "mending a whole file changes nothing");
    /* one byte of the header or the metadata after the other, three ways each */
    for (uint64_t at = B + VCOL_B_BODY; at < start; at++) {
        if (at >= hlen && at < hlen + 72) continue;
        if (at >= B + VCOL_B_META_SHA && at < B + VCOL_B_TABLES) continue;
        for (int how = 0; how < 3; how++) {
            memcpy(x, b, start);
            memcpy(x + start, b + start, n - start);
            x[at] = how == 0 ? x[at] ^ 1 : how == 1 ? (uint8_t)(x[at] + 128) : (uint8_t)rnd();
            if (x[at] == b[at]) continue;
            mend(x, n);
            OK(both(x, n, &reads), "byte %llu (header ends at %llu), way %d: %u for %u", (unsigned long long)at, (unsigned long long)hlen, how, x[at], b[at]);
            refused += !reads; total++;
        }
    }
    /* two fields of the table list changed together */
    const uint64_t list = B + VCOL_B_TABLES;
    OK(!memcmp(b + list, "TTB5", 4) && b[B + 117] == 1, "a table list");
    for (int k = 0; k < 6000; k++) {
        memcpy(x, b, n);
        for (int q = 0; q < 2; q++) { uint8_t *y = x + list + 4 + rnd() % (12 + 3 * 21); *y = rnd() % 3 ? (uint8_t)(rnd() % 12) : (uint8_t)rnd(); }
        if (!memcmp(x, b, n)) continue;
        mend(x, n);
        OK(both(x, n, &reads), "two fields");
        refused += !reads; total++;
    }
    /* cut short */
    for (int k = 0; k < 300; k++) { const uint64_t l = rnd() % n; OK(both(b, l, &reads) && !reads, "%llu of %llu bytes", (unsigned long long)l, (unsigned long long)n); }
    printf("damage: %d files, %d refused by both\n", total, refused);
    OK(refused > total / 2, "too few are refused");
    free(b); free(x);
    for (int k = 0; k < 3; k++) made_free(&m[k]);
}

int main(int argc, char **argv) {
    const char *t = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s", t && *t ? t : ".");
    const int part = getenv("PART") ? atoi(getenv("PART")) : 0;       /* 0: all; 1 to 4 can run at the same time, each with a folder of its own */
#define PART(n_) (!part || part == (n_))
    if (PART(1)) { t_types(argv + 1, argc - 1); t_made(); t_sql(); }
    if (getenv("BLIND")) mark_blind = 1;                              /* the whole run on such a system */
    if (PART(2)) { mark_blind ^= 1; t_idle(); t_changes(60); mark_blind ^= 1; t_idle(); t_second(); t_by_address(); t_changes(getenv("STEPS") ? atoi(getenv("STEPS")) : 300); }
    if (PART(3)) { t_wrong(); t_damage(); }
#ifndef _WIN32
    if (PART(4)) { mark_blind ^= 1; t_killed(40, 3); mark_blind ^= 1; t_killed(120, 5); }
#endif
    printf("tables: %llu checks, %llu failed\n", (unsigned long long)checks, (unsigned long long)failed);
    return failed ? 1 : 0;
}
