/* diff.c: what is different between two states of a dataset, the diff file, and versions laid together for reading (design: .dmp/.versions/02-version-files.md). Part of vcol.c, before
 * versioning.c; compiled by itself it is empty.
 *
 * STATE of a dataset = its tables with their columns and rules (VvdState). CHAIN = the complete file of a version and the diffs over it, in order (VvdChain); a file alone is a chain without diffs.
 *
 * A DIFF FILE is a database file with byte 51 bits 2 and 3 set. In its database "main":
 *     vcol.diff      one column "bytes" (u8, a row per byte): the record VER5 | length of the note u64 | the note, JSON: the state it leads to | the list, DIF5
 *     t<k>.rows      new rows of table k of the note: every column that the version below has too
 *     t<k>.c<j>      new values of column j of table k: of the changed cells, or (when the column is new or mostly new) of all rows
 *     t<k>.e<j>      in place of t<k>.c<j>, when that is smaller: what changed inside of each cell, byte by byte (removals, additions, updates: table/versioning.c, form 2)
 *                    Two columns: "changes", where and how much, stored as it is, and "added", all bytes that come in as one group, compressed (numbers and arrays: only "changes")
 *     t<k>.new       all rows of a table that is new
 *   What is taken away is a place and a number of rows, never a value.
 *
 * READING lays a W5Over over the complete file, as table/versioning.c does for changes inside one file: runs of rows, and cells with their image. So filters, scans, SQL and Arrow work as on any
 *   table, and nothing is unpacked. New rows whose columns fit become further data segments of the base, else rows that are only in an image.
 * WHICH ROW IS WHICH: rows that both states take from the same stored segment are the same row. Others are matched by a seeded 128-bit hash of all values, what is left by the key column, or by
 *   their place when a gap has the same number of rows on both sides; the rest was taken away and added.
 *
 * A diff is not trusted: every number of the list is tested against the tables before anything is laid over; one mistake and the whole diff is refused. */
#ifndef VCOL_UTILS_INSIDE
typedef int vvd_diff_part_of_vcol_c;
#else
#include "versioning.h"
#include "lookups/lookups.h"

#define VVD_CELLS_MOST (8ull << 20)                                   /* cells (32 bytes each in memory) laid over one version: a commit that would need more makes a complete version */
#define VVD_CELLS_READ (1ull << 28)                                   /* what a reader takes from files of others */
#define VVD_BATCH 65536u
#define VVD_GHOST (1ull << 62)                                        /* numbers of rows that are only in an image begin here */
#define VVD_NOTE_MOST (256ull << 20)
#define VVD_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
#define VVD_U(x) ((unsigned long long)(x))
#define VVD_NAME "vcol.diff"

/* ================================================================ states */

enum { VVD_SAME = 0, VVD_CHANGED, VVD_NEW, VVD_EMPTY };               /* where the rows of a table are: in the version below | changed by this diff | t<k>.new | it has none */
typedef struct { char *name; uint32_t dtype, from; } VvdCol;          /* from: number of the column in the version below, VVL_NONE32: its values are all new */
typedef struct {
    char *db, *name;                                                  /* a dataset of one table: "" and "" */
    char *was_db, *was_name;                                          /* in the version below; NULL: it is new */
    char *uid;                                                        /* of a table in a database file: stays when it is renamed */
    char *rules, *storage;                                            /* JSON, or NULL */
    char *fields;                                                     /* the columns with their types as JSON, for a table that has no rows to show them; NULL: not known */
    int form, outer, inner, how, parts;                               /* parts: it is partitioned; its rows are in the tables "name#.." that stand behind it */
    uint64_t rows;
    VvdCol *col; uint32_t ncol;
    uint64_t rows_in, rows_out, cells; uint32_t cols_in, cols_out, flags;      /* what the diff changed; flags: VVL_C_* */
} VvdTab;
typedef struct { VvdTab *t; uint32_t n; char **db; uint32_t ndb; } VvdState;

static void vvd_tab_free(VvdTab *t) {
    for (uint32_t c = 0; c < t->ncol; c++) free(t->col[c].name);
    free(t->col); free(t->db); free(t->name); free(t->was_db); free(t->was_name); free(t->uid); free(t->rules); free(t->storage); free(t->fields);
    memset(t, 0, sizeof *t);
}
static void vvd_state_free(VvdState *s) {
    for (uint32_t k = 0; k < s->n; k++) vvd_tab_free(&s->t[k]);
    for (uint32_t k = 0; k < s->ndb; k++) free(s->db[k]);
    free(s->t); free(s->db); memset(s, 0, sizeof *s);
}
static VvdTab *vvd_tab_add(VvdState *s) {
    s->t = (VvdTab *)conv_xrealloc(s->t, ((size_t)s->n + 1) * sizeof *s->t);
    memset(&s->t[s->n], 0, sizeof *s->t);
    return &s->t[s->n++];
}
static void vvd_col_add(VvdTab *t, const uint8_t *name, uint32_t nl, uint32_t dtype, uint32_t from) {
    t->col = (VvdCol *)conv_xrealloc(t->col, ((size_t)t->ncol + 1) * sizeof *t->col);
    t->col[t->ncol].name = vu_dup(name, nl); t->col[t->ncol].dtype = dtype; t->col[t->ncol++].from = from;
}
static void vvd_db_add(VvdState *s, const char *name) {
    s->db = (char **)conv_xrealloc(s->db, ((size_t)s->ndb + 1) * sizeof *s->db);
    s->db[s->ndb++] = v9_strdup(name);
}
static int64_t vvd_tab_find(const VvdState *s, const char *db, const char *name) {
    for (uint32_t k = 0; k < s->n; k++) if (!strcmp(s->t[k].db, db) && !strcmp(s->t[k].name, name)) return k;
    return -1;
}
static int64_t vvd_col_find(const VvdTab *t, const char *name) { for (uint32_t c = 0; c < t->ncol; c++) if (!strcmp(t->col[c].name, name)) return c; return -1; }
static char *vvd_json_dup(const WJDoc *d, int64_t x) {                /* any value as JSON text; NULL: none, or null */
    if (x < 0 || d->node[x].t == WJ_NULL) return NULL;
    WJBuf b = {0};
    if (wj_dump(d, (uint64_t)x, 0, &b)) { free(b.p); return NULL; }
    char *o = vu_dup(b.p, (size_t)b.n);
    free(b.p);
    return o;
}

/* the note: a state as JSON */
static void vvd_note_put(const VvdState *s, WJBuf *o) {
    vu_s(o, "{\"form\":1,\"databases\":[");
    for (uint32_t k = 0; k < s->ndb; k++) { if (k) vu_s(o, ","); vu_q(o, s->db[k]); }
    vu_s(o, "],\"tables\":[");
    for (uint32_t k = 0; k < s->n; k++) {
        const VvdTab *t = &s->t[k];
        vu_s(o, k ? ",{\"db\":" : "{\"db\":"); vu_q(o, t->db); vu_s(o, ",\"name\":"); vu_q(o, t->name);
        if (t->was_name) { vu_s(o, ",\"was\":["); vu_q(o, t->was_db); vu_s(o, ","); vu_q(o, t->was_name); vu_s(o, "]"); }
        if (t->uid) { vu_s(o, ",\"uid\":"); vu_q(o, t->uid); }
        vu_f(o, ",\"how\":%d,\"rows\":%llu", t->how, VVD_U(t->rows));
        if (t->form) vu_f(o, ",\"shape\":[%d,%d,%d]", t->form, t->outer, t->inner);
        if (t->parts) vu_s(o, ",\"parts\":true");
        if (t->rules) { vu_s(o, ",\"rules\":"); vu_s(o, t->rules); }
        if (t->storage) { vu_s(o, ",\"storage\":"); vu_s(o, t->storage); }
        if (t->fields && !t->rows) { vu_s(o, ",\"fields\":"); vu_s(o, t->fields); }
        vu_f(o, ",\"changed\":[%llu,%llu,%llu,%u,%u,%u],\"columns\":[", VVD_U(t->rows_in), VVD_U(t->rows_out), VVD_U(t->cells), t->cols_in, t->cols_out, t->flags);
        for (uint32_t c = 0; c < t->ncol; c++) {
            vu_s(o, c ? ",[" : "["); vu_q(o, t->col[c].name); vu_f(o, ",%u", t->col[c].dtype);
            if (t->col[c].from != VVL_NONE32) vu_f(o, ",%u", t->col[c].from);
            vu_s(o, "]");
        }
        vu_s(o, "]}");
    }
    vu_s(o, "]}");
}
static uint64_t vvd_at(const WJDoc *d, uint64_t arr, uint32_t k) { uint64_t c = arr + 1; while (k--) c = wj_next(d, c); return c; }
static int vvd_u64(const WJDoc *d, int64_t x, uint64_t *v) { if (x < 0 || d->node[x].t != WJ_INT || d->node[x].v.i < 0) return -1; *v = (uint64_t)d->node[x].v.i; return 0; }
static int vvd_text_ok(const char *s) { return s != NULL; }
static int vvd_note_get(const uint8_t *p, uint64_t n, VvdState *s, char *err, size_t errlen) {
    WJDoc d; wj_init(&d);
    memset(s, 0, sizeof *s);
    int rc = VU_OK;
    uint64_t v;
    const int64_t r = wj_parse(&d, p, n), dbs = ov_get(&d, r, "databases"), ts = ov_get(&d, r, "tables");
    if (r < 0 || dbs < 0 || ts < 0 || d.node[dbs].t != WJ_ARR || d.node[ts].t != WJ_ARR) { rc = VVD_BAD("the note of a diff is not readable"); goto out; }
    if (vvd_u64(&d, ov_get(&d, r, "form"), &v) || v != 1) { rc = vu_fail(err, errlen, VU_E_UNSUPPORTED, "the note of a diff has a form this program does not know"); goto out; }
    { uint64_t c = (uint64_t)dbs + 1; for (uint32_t k = 0; k < d.node[dbs].n; k++, c = wj_next(&d, c)) { char *x = vj_dup(&d, (int64_t)c); if (!vvd_text_ok(x)) { rc = VVD_BAD("the note of a diff: a database without a name"); goto out; } vvd_db_add(s, x); free(x); } }
    uint64_t c = (uint64_t)ts + 1;
    for (uint32_t k = 0; k < d.node[ts].n && !rc; k++, c = wj_next(&d, c)) {
        VvdTab *t = vvd_tab_add(s);
        const int64_t o = (int64_t)c, was = ov_get(&d, o, "was"), cols = ov_get(&d, o, "columns"), ch = ov_get(&d, o, "changed"), sh = ov_get(&d, o, "shape");
        uint64_t how = 0;
        t->db = vj_dup(&d, ov_get(&d, o, "db")); t->name = vj_dup(&d, ov_get(&d, o, "name")); t->uid = vj_dup(&d, ov_get(&d, o, "uid"));
        t->rules = vvd_json_dup(&d, ov_get(&d, o, "rules")); t->storage = vvd_json_dup(&d, ov_get(&d, o, "storage")); t->fields = vvd_json_dup(&d, ov_get(&d, o, "fields"));
        t->parts = ov_get(&d, o, "parts") >= 0;
        if (was >= 0 && d.node[was].t == WJ_ARR && d.node[was].n == 2) { t->was_db = vj_dup(&d, (int64_t)vvd_at(&d, (uint64_t)was, 0)); t->was_name = vj_dup(&d, (int64_t)vvd_at(&d, (uint64_t)was, 1)); }
        if (sh >= 0 && d.node[sh].t == WJ_ARR && d.node[sh].n == 3) { uint64_t q[3] = {0}; for (uint32_t j = 0; j < 3; j++) if (vvd_u64(&d, (int64_t)vvd_at(&d, (uint64_t)sh, j), &q[j]) || q[j] > 3) rc = -1; t->form = (int)q[0]; t->outer = (int)q[1]; t->inner = (int)q[2]; }
        if (rc || !t->db || !t->name || (was >= 0 && (!t->was_db || !t->was_name)) || cols < 0 || d.node[cols].t != WJ_ARR || vvd_u64(&d, ov_get(&d, o, "rows"), &t->rows) || vvd_u64(&d, ov_get(&d, o, "how"), &how) || how > VVD_EMPTY ||
            ((how == VVD_SAME || how == VVD_CHANGED) && !t->was_name) || (how == VVD_EMPTY && t->rows) || vvd_tab_find(s, t->db, t->name) != (int64_t)k) { rc = VVD_BAD("the note of a diff: table %u is not right", k); break; }
        t->how = (int)how;
        if (ch >= 0 && d.node[ch].t == WJ_ARR && d.node[ch].n == 6) {
            uint64_t q[6] = {0};
            for (uint32_t j = 0; j < 6; j++) (void)vvd_u64(&d, (int64_t)vvd_at(&d, (uint64_t)ch, j), &q[j]);
            t->rows_in = q[0]; t->rows_out = q[1]; t->cells = q[2]; t->cols_in = (uint32_t)q[3]; t->cols_out = (uint32_t)q[4]; t->flags = (uint32_t)q[5] & VVL_C_KNOWN;
        }
        uint64_t x = (uint64_t)cols + 1;
        for (uint32_t j = 0; j < d.node[cols].n; j++, x = wj_next(&d, x)) {
            uint64_t dt = 0, from = VVL_NONE32;
            char *nm = d.node[x].t == WJ_ARR && d.node[x].n >= 2 && d.node[x].n <= 3 ? vj_dup(&d, (int64_t)vvd_at(&d, x, 0)) : NULL;
            if (!nm || vvd_u64(&d, (int64_t)vvd_at(&d, x, 1), &dt) || dt > 0xFFFFFFFFu || (d.node[x].n == 3 && (vvd_u64(&d, (int64_t)vvd_at(&d, x, 2), &from) || from >= VVL_NONE32)))
                { free(nm); rc = VVD_BAD("the note of a diff: column %u of table %u is not right", j, k); break; }
            vvd_col_add(t, (const uint8_t *)nm, (uint32_t)strlen(nm), (uint32_t)dt, (uint32_t)from);
            free(nm);
        }
    }
out:
    wj_free(&d);
    if (rc) vvd_state_free(s);
    return rc;
}

/* ================================================================ the state of a file */

static int vvd_cols_of(const W5Many *s, VvdTab *t) {
    for (uint32_t c = 0; c < w5set_ncols(s); c++) { uint32_t nl; const uint8_t *nm = w5set_col_name(s, c, &nl); vvd_col_add(t, nm, nl, w5set_col_dtype(s, c), c); }
    t->rows = w5set_rows(s);
    return 0;
}
/* a table that has no rows gives its columns only as JSON */
static void vvd_cols_json(const WJDoc *d, int64_t cols, VvdTab *t) {
    if (cols < 0 || d->node[cols].t != WJ_ARR) return;
    uint64_t x = (uint64_t)cols + 1;
    for (uint32_t j = 0; j < d->node[cols].n; j++, x = wj_next(d, x)) { char *nm = vj_dup(d, ov_get(d, (int64_t)x, "name")); if (nm) vvd_col_add(t, (const uint8_t *)nm, (uint32_t)strlen(nm), 0, j); free(nm); }
}
static int vvd_word(const WJDoc *d, int64_t x, const char *const *w, int n) { for (int k = 1; k < n; k++) if (ov_is(d, x, w[k])) return k; return 0; }
/* d: an open database file, NULL: path is one table */
static int vvd_state_read(const char *path, Vdb *d, VvdState *s, char *err, size_t errlen) {
    memset(s, 0, sizeof *s);
    if (!d) {
        W5Many *m = w5set_open(path, 2, err, errlen);
        if (!m) return vpt_w5(err, VU_E_CORRUPT);
        VvdTab *t = vvd_tab_add(s);
        t->db = v9_strdup(""); t->name = v9_strdup("");
        vvd_cols_of(m, t);
        w5set_close(m);
        return VU_OK;
    }
    static const char *const forms[] = {"", "sql", "nosql"}, *const outers[] = {"", "table", "stream"}, *const inners[] = {"", "structured", "unstructured", "both"};
    WJBuf b = {0}, tb = {0}, pb = {0};
    WJDoc j, e, q;
    wj_init(&j); wj_init(&e); wj_init(&q);
    char *was = v9_strdup(vdb_using(d) ? vdb_using(d) : "");
    int rc = vdb_db_list(d, &b, err, errlen);
    const int64_t r = rc ? -1 : wj_parse(&j, b.p, b.n);
    if (!rc && (r < 0 || j.node[r].t != WJ_ARR)) rc = VVD_BAD("%s: its list of databases is not readable", path);
    uint64_t x = (uint64_t)r + 1;
    for (uint32_t k = 0; !rc && k < j.node[r].n; k++, x = wj_next(&j, x)) {
        char *db = vj_dup(&j, ov_get(&j, (int64_t)x, "name"));
        if (!db) { rc = VVD_BAD("%s: a database without a name", path); break; }
        vvd_db_add(s, db);
        tb.n = 0;
        if (!(rc = vdb_use(d, db, err, errlen))) rc = vdb_tables(d, &tb, err, errlen);
        wj_clear(&e);
        const int64_t l = rc ? -1 : wj_parse(&e, tb.p, tb.n);
        uint64_t y = (uint64_t)l + 1;
        for (uint32_t z = 0; !rc && l >= 0 && z < e.node[l].n; z++, y = wj_next(&e, y)) {
            const int64_t o = (int64_t)y;
            VvdTab *t = vvd_tab_add(s);
            t->db = v9_strdup(db); t->name = vj_dup(&e, ov_get(&e, o, "name")); t->uid = vj_dup(&e, ov_get(&e, o, "id"));
            t->rules = vvd_json_dup(&e, ov_get(&e, o, "rules")); t->storage = vvd_json_dup(&e, ov_get(&e, o, "storage"));
            { const int64_t f = ov_get(&e, o, "columns"); if (f >= 0 && e.node[f].t == WJ_ARR && e.node[f].n) t->fields = vvd_json_dup(&e, f); }
            t->form = vvd_word(&e, ov_get(&e, o, "form"), forms, 3); t->outer = vvd_word(&e, ov_get(&e, o, "outer"), outers, 3); t->inner = vvd_word(&e, ov_get(&e, o, "inner"), inners, 4);
            if (!t->name) { rc = VVD_BAD("%s: a table without a name", path); break; }
            if (ov_int(&e, o, "partitions") || ov_is(&e, ov_get(&e, ov_get(&e, o, "storage"), "layout"), "partitioned")) {      /* also one that has no partition yet, or none any more */
                t->parts = 1; t->rows = 0;
                vvd_cols_json(&e, ov_get(&e, o, "columns"), t);
                char *name = v9_strdup(t->name);                      /* t moves when tables are added */
                pb.n = 0;
                rc = vdb_parts(d, name, &pb, err, errlen);
                free(name);
                wj_clear(&q);
                const int64_t pl = rc ? -1 : wj_parse(&q, pb.p, pb.n);
                uint64_t w = (uint64_t)pl + 1;
                for (uint32_t g = 0; !rc && pl >= 0 && g < q.node[pl].n; g++, w = wj_next(&q, w)) {
                    VvdTab *u = vvd_tab_add(s);
                    u->db = v9_strdup(db); u->name = vj_dup(&q, ov_get(&q, (int64_t)w, "name"));
                    if (!u->name) { rc = VVD_BAD("%s: a partition without a name", path); break; }
                    W5Many *m = vdb_table(d, u->name, err, errlen);
                    if (m) { vvd_cols_of(m, u); w5set_close(m); } else if (err[0]) rc = vpt_w5(err, VU_E_CORRUPT);
                }
                continue;
            }
            W5Many *m = vdb_table(d, t->name, err, errlen);
            if (m) { vvd_cols_of(m, t); w5set_close(m); }
            else if (err[0]) rc = vpt_w5(err, VU_E_CORRUPT);
            else vvd_cols_json(&e, ov_get(&e, o, "columns"), t);
        }
        free(db);
    }
    if (!rc && was[0]) { char e2[200]; (void)vdb_use(d, was, e2, sizeof e2); }
    free(was); free(b.p); free(tb.p); free(pb.p); wj_free(&j); wj_free(&e); wj_free(&q);
    if (rc) vvd_state_free(s);
    return rc;
}

/* ================================================================ the record VER5 */

typedef struct { uint32_t flags; uint64_t number, parent, second; uint8_t below[64]; int64_t time; char *branch, *author, *note; } VvdVer;
static void vvd_ver_free(VvdVer *v) { free(v->branch); free(v->author); free(v->note); memset(v, 0, sizeof *v); }
static void vvd_ver_put(const VvdVer *v, VptBuf *o) {
    uint8_t h[120] = {0};
    const size_t b = strlen(v->branch), a = strlen(v->author), n = strlen(v->note);
    memcpy(h, "VER5", 4); plk_p32(h + 4, v->flags); pgen_put64(h + 8, v->number); pgen_put64(h + 16, v->parent); pgen_put64(h + 24, v->second); memcpy(h + 32, v->below, 64);
    pgen_put64(h + 96, (uint64_t)v->time); plk_p32(h + 104, (uint32_t)b); plk_p32(h + 108, (uint32_t)a); plk_p32(h + 112, (uint32_t)n);
    vpt_buf_add(o, h, sizeof h); vpt_buf_add(o, v->branch, b); vpt_buf_add(o, v->author, a); vpt_buf_add(o, v->note, n);
}
static int vvd_ver_get(const uint8_t *p, uint64_t n, VvdVer *v, uint64_t *used, char *err, size_t errlen) {
    memset(v, 0, sizeof *v);
    if (n < 120 || memcmp(p, "VER5", 4)) return VVD_BAD("a version file without its record");
    const uint64_t b = plk_g32(p + 104), a = plk_g32(p + 108), t = plk_g32(p + 112);
    v->flags = plk_g32(p + 4);
    if ((v->flags & ~35u) || plk_g32(p + 116)) return vu_fail(err, errlen, VU_E_UNSUPPORTED, "the record of a version has flags this program does not know");
    if (b + a + t > n - 120 || !plk_text_ok(p + 120, b + a + t)) return VVD_BAD("the record of a version is cut off");
    v->number = pgen_get64(p + 8); v->parent = pgen_get64(p + 16); v->second = pgen_get64(p + 24); memcpy(v->below, p + 32, 64); v->time = (int64_t)pgen_get64(p + 96);
    v->branch = vu_dup(p + 120, (size_t)b); v->author = vu_dup(p + 120 + b, (size_t)a); v->note = vu_dup(p + 120 + b + a, (size_t)t);
    *used = 120 + b + a + t;
    return VU_OK;
}

/* ================================================================ the list DIF5 */

typedef struct { uint64_t part, chunk, row, n; } VvdEnt;
typedef struct { uint8_t sign, what, pw, levels, rw, nw; uint16_t file; uint32_t table, col; VvdEnt *e; uint64_t n, cap; } VvdGroup;
typedef struct { VvdGroup *g; uint32_t n; } VvdList;
enum { VVD_ROWS = 1, VVD_CELLS, VVD_COLUMN, VVD_TABLE, VVD_EDITS };      /* EDITS: as CELLS, only with sign 0: the values are changes of those below */
static void vvd_list_free(VvdList *l) { for (uint32_t k = 0; k < l->n; k++) free(l->g[k].e); free(l->g); memset(l, 0, sizeof *l); }
static VvdGroup *vvd_group(VvdList *l, int sign, int what, uint32_t file, uint32_t table, uint32_t col) {      /* that group, made when it is not there */
    for (uint32_t k = l->n; k-- > 0;) { VvdGroup *g = &l->g[k]; if (g->sign == sign && g->what == what && g->file == file && g->table == table && g->col == col) return g; if (g->table != table) break; }
    l->g = (VvdGroup *)conv_xrealloc(l->g, ((size_t)l->n + 1) * sizeof *l->g);
    VvdGroup *g = &l->g[l->n++];
    memset(g, 0, sizeof *g);
    g->sign = (uint8_t)sign; g->what = (uint8_t)what; g->file = (uint16_t)file; g->table = table; g->col = col;
    return g;
}
static void vvd_ent(VvdGroup *g, uint64_t part, uint64_t chunk, uint64_t row, uint64_t n) {
    if (g->n == g->cap) { g->cap = g->cap * 2 + 16; g->e = (VvdEnt *)conv_xrealloc(g->e, (size_t)g->cap * sizeof *g->e); }
    g->e[g->n++] = (VvdEnt){part, chunk, row, n};
}
static int vvd_width(uint64_t most) { return most <= 0xFF ? 1 : most <= 0xFFFF ? 2 : most <= 0xFFFFFFFFu ? 4 : 8; }
static void vvd_field(VptBuf *o, const VvdGroup *g, int what, int w) {      /* one field of all entries, padded to 8 */
    static const uint8_t zero[8];
    const uint64_t at = o->n;
    for (uint64_t k = 0; w && k < g->n; k++) {
        const VvdEnt *e = &g->e[k];
        uint8_t b[8];
        pgen_put64(b, what == 0 ? e->part : what == 2 ? e->row : e->n);
        if (what == 1) for (int j = 0; j < w; j++) b[j] = (uint8_t)(e->chunk >> 8 * (w - 1 - j));      /* highest level first */
        vpt_buf_add(o, b, (uint64_t)w);
    }
    vpt_buf_add(o, zero, (8 - (o->n - at) % 8) % 8);
}
static int vvd_cmp_group(const void *x, const void *y) {
    const VvdGroup *a = (const VvdGroup *)x, *b = (const VvdGroup *)y;
    if (a->sign != b->sign) return a->sign > b->sign ? -1 : 1;        /* what is taken away stands first */
    if (a->table != b->table) return a->table < b->table ? -1 : 1;
    if (a->what != b->what) return a->what < b->what ? -1 : 1;
    if (a->col != b->col) return a->col < b->col ? -1 : 1;
    return (a->file > b->file) - (a->file < b->file);
}
static int vvd_cmp_ent(const void *x, const void *y) {
    const VvdEnt *a = (const VvdEnt *)x, *b = (const VvdEnt *)y;
    if (a->part != b->part) return a->part < b->part ? -1 : 1;
    if (a->chunk != b->chunk) return a->chunk < b->chunk ? -1 : 1;
    return a->row < b->row ? -1 : a->row > b->row;
}
static void vvd_list_put(VvdList *l, VptBuf *o) {
    uint8_t h[24];
    if (l->n) qsort(l->g, l->n, sizeof *l->g, vvd_cmp_group);
    memcpy(h, "DIF5", 4); plk_p32(h + 4, l->n);
    vpt_buf_add(o, h, 8);
    for (uint32_t k = 0; k < l->n; k++) {
        VvdGroup *g = &l->g[k];
        uint64_t p = 0, c = 0, r = 0, n = 0;
        if (g->sign && g->n) qsort(g->e, (size_t)g->n, sizeof *g->e, vvd_cmp_ent);
        for (uint64_t q = 0; q < g->n; q++) { if (g->e[q].part > p) p = g->e[q].part; if (g->e[q].chunk > c) c = g->e[q].chunk; if (g->e[q].row > r) r = g->e[q].row; if (g->e[q].n > n) n = g->e[q].n; }
        g->pw = p ? (uint8_t)vvd_width(p) : 0;
        g->levels = 0; while (g->levels < 4 && c >> 8 * g->levels) g->levels++;
        g->rw = (uint8_t)vvd_width(r); g->nw = (uint8_t)vvd_width(n);
        memset(h, 0, sizeof h);
        h[0] = g->sign; h[1] = g->what; h[2] = g->pw; h[3] = g->levels; h[4] = g->rw; h[5] = g->nw; plk_p16(h + 6, g->file); plk_p32(h + 8, g->table); plk_p32(h + 12, g->col); pgen_put64(h + 16, g->n);
        vpt_buf_add(o, h, 24);
        vvd_field(o, g, 0, g->pw); vvd_field(o, g, 1, g->levels); vvd_field(o, g, 2, g->rw); vvd_field(o, g, 3, g->nw);
    }
}
static uint64_t vvd_num(const uint8_t *p, int w) { uint64_t v = 0; for (int k = w - 1; k >= 0; k--) v = v << 8 | p[k]; return v; }
static int vvd_list_get(const uint8_t *p, uint64_t n, uint32_t files, const VvdState *st, VvdList *l, char *err, size_t errlen) {
    memset(l, 0, sizeof *l);
    if (n < 8 || memcmp(p, "DIF5", 4)) return VVD_BAD("a diff without its list");
    const uint32_t ng = plk_g32(p + 4);
    uint64_t at = 8;
    int added = 0;
    for (uint32_t k = 0; k < ng; k++) {
        if (n - at < 24) goto bad;
        const uint8_t *h = p + at;
        const uint32_t file = (uint32_t)h[6] | (uint32_t)h[7] << 8, table = plk_g32(h + 8), col = plk_g32(h + 12);
        const uint64_t m = pgen_get64(h + 16), w[4] = {h[2], h[3], h[4], h[5]};
        at += 24;
        if (h[0] > 1 || !h[1] || h[1] > VVD_EDITS || (h[0] && h[1] == VVD_EDITS) || (h[2] & (h[2] - 1)) || h[2] > 8 || h[3] > 4 || !h[4] || (h[4] & (h[4] - 1)) || h[4] > 8 || !h[5] || (h[5] & (h[5] - 1)) || h[5] > 8) goto bad;
        if (h[0] ? added : (added = 1, h[2] || h[3])) goto bad;       /* taken away first; a place in the new version has no partition and no levels */
        if ((!h[0] || h[1] != VVD_TABLE) && table >= st->n) goto bad;
        if (h[0] && file >= files) goto bad;
        const uint64_t each = w[0] + w[1] + w[2] + w[3];
        if (m > (n - at) / each) goto bad;
        uint64_t size[4], sum = 0;
        for (int f = 0; f < 4; f++) sum += size[f] = (m * w[f] + 7) & ~7ull;
        if (sum > n - at) goto bad;
        VvdGroup *g = vvd_group(l, h[0], h[1], file, table, col);
        if (g != &l->g[l->n - 1] || g->n) goto bad;                   /* the same group twice */
        g->e = (VvdEnt *)malloc((size_t)(m + 1) * sizeof *g->e);
        if (!g->e) { vvd_list_free(l); return vu_fail(err, errlen, VU_E_FULL, "out of memory"); }
        g->cap = m + 1;
        const uint8_t *f0 = p + at, *f1 = f0 + size[0], *f2 = f1 + size[1], *f3 = f2 + size[2];
        for (uint64_t q = 0; q < m; q++) {
            uint64_t c = 0;
            for (uint64_t j = 0; j < w[1]; j++) c = c << 8 | f1[q * w[1] + j];
            g->e[q] = (VvdEnt){vvd_num(f0 + q * w[0], (int)w[0]), c, vvd_num(f2 + q * w[2], (int)w[2]), vvd_num(f3 + q * w[3], (int)w[3])};
            if (!g->e[q].n || g->e[q].row > UINT64_MAX - g->e[q].n) goto bad;
        }
        g->n = m;
        at += sum;
    }
    if (at == n) return VU_OK;
bad:
    vvd_list_free(l);
    return VVD_BAD("the list of a diff is damaged");
}

/* ================================================================ chains */

typedef struct { char *path; VvdVer ver; VvdState st; VvdList list; } VvdDiff;
typedef struct {
    int kind;                                                         /* VVR_TABLE, VVR_DATABASE */
    char *path;                                                       /* the complete file */
    Vdb *d;                                                           /* it, when it is a database file: the caller's, or `mine` */
    int mine;
    VvdState st;                                                      /* its state */
    VvdDiff *f; uint32_t nf;
} VvdChain;
static void vvd_chain_free(VvdChain *c) {
    char e[200];
    for (uint32_t k = 0; k < c->nf; k++) { free(c->f[k].path); vvd_ver_free(&c->f[k].ver); vvd_state_free(&c->f[k].st); vvd_list_free(&c->f[k].list); }
    free(c->f); vvd_state_free(&c->st); free(c->path);
    if (c->mine && c->d) vdb_close(c->d, e, sizeof e);
    memset(c, 0, sizeof *c);
}
static const VvdState *vvd_top(const VvdChain *c) { return c->nf ? &c->f[c->nf - 1].st : &c->st; }
/* the bytes of table vcol.diff of a diff file; free(*out) */
static int vvd_head_read(const char *path, uint8_t **out, uint64_t *n, char *err, size_t errlen) {
    *out = NULL; *n = 0;
    W5Many *s = w5set_open_table(path, "main", VVD_NAME, 2, err, errlen);
    if (!s) return err[0] ? vpt_w5(err, VU_E_CORRUPT) : VVD_BAD("%s: no diff", path);
    W5Val v;
    int rc = VU_OK;
    if (w5set_ncols(s) != 1 || w5set_rows(s) > VVD_NOTE_MOST) rc = VVD_BAD("%s: its record is not that of a diff", path);
    else if (w5set_values(s, 0, 0, w5set_rows(s), &v, err, errlen)) rc = vpt_w5(err, VU_E_CORRUPT);
    else {
        if (v.kind != W5V_NUMBERS || v.w != 1 || v.k != 'u' || v.valid) rc = VVD_BAD("%s: its record is not that of a diff", path);
        else { *out = v.data; *n = v.rows; v.data = NULL; }
        w5v_free(&v);
    }
    w5set_close(s);
    return rc;
}
/* only the record VER5: for rebuild and verify */
static int vvd_ver_read(const char *path, VvdVer *v, char *err, size_t errlen) {
    uint8_t *b; uint64_t n, used;
    int rc = vvd_head_read(path, &b, &n, err, errlen);
    if (!rc) rc = vvd_ver_get(b, n, v, &used, err, errlen);
    free(b);
    return rc;
}
static int vvd_diff_read(const char *path, uint32_t files, VvdDiff *f, char *err, size_t errlen) {
    uint8_t *b; uint64_t n, at = 0;
    memset(f, 0, sizeof *f);
    int rc = vvd_head_read(path, &b, &n, err, errlen);
    if (!rc) rc = vvd_ver_get(b, n, &f->ver, &at, err, errlen);
    if (!rc && (n - at < 8 || pgen_get64(b + at) > n - at - 8)) rc = VVD_BAD("%s: its note is cut off", path);
    if (!rc) {
        const uint64_t m = pgen_get64(b + at);
        if (!(rc = vvd_note_get(b + at + 8, m, &f->st, err, errlen))) rc = vvd_list_get(b + at + 8 + m, n - at - 8 - m, files, &f->st, &f->list, err, errlen);
    }
    free(b);
    f->path = v9_strdup(path);
    return rc;
}
/* paths[0]: the complete file, then its diffs. d: paths[0], open, or NULL */
static int vvd_chain_open(const char *const *paths, uint32_t n, Vdb *d, VvdChain *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    c->path = v9_strdup(paths[0]);
    const int db = d || vdb_is(paths[0]) == 1;
    int rc = VU_OK;
    c->kind = db ? VVR_DATABASE : VVR_TABLE; c->d = d;
    if (db && !d) { VdbOpt o = {.read_only = 1}; rc = vdb_open(paths[0], &o, &c->d, err, errlen); c->mine = !rc; }
    if (!rc) rc = vvd_state_read(paths[0], c->d, &c->st, err, errlen);
    if (!rc && n > 1) c->f = (VvdDiff *)box_xcalloc((size_t)(n - 1) * sizeof *c->f);
    for (uint32_t k = 1; !rc && k < n; k++) { c->nf = k; rc = vvd_diff_read(paths[k], k, &c->f[k - 1], err, errlen); }
    if (rc) vvd_chain_free(c);
    return rc;
}

/* ================================================================ a table of a chain, laid together */

/* where the numbers of rows (OvRun.phys) come from: rows phys .. phys + n are rows 0 .. n of a table of file `file` (0: the complete one, k: the k-th diff) */
typedef struct { uint64_t phys, n; uint32_t file; W5R **r; uint64_t *first; uint32_t nr; uint64_t *pfirst; uint32_t *pchunk; uint32_t np; int map; } VvdPiece;
typedef struct { VvdPiece *p; uint32_t n; } VvdLay;
static void vvd_lay_free(VvdLay *l) { for (uint32_t k = 0; k < l->n; k++) { free(l->p[k].r); free(l->p[k].first); free(l->p[k].pfirst); free(l->p[k].pchunk); } free(l->p); memset(l, 0, sizeof *l); }
static VvdPiece *vvd_lay_add(VvdLay *l, uint32_t file, uint64_t phys, uint64_t n) {
    l->p = (VvdPiece *)conv_xrealloc(l->p, ((size_t)l->n + 1) * sizeof *l->p);
    VvdPiece *p = &l->p[l->n++];
    memset(p, 0, sizeof *p);
    p->file = file; p->phys = phys; p->n = n;
    return p;
}
static void vvd_piece_seg(VvdPiece *p, W5R *r, uint64_t first) {
    p->r = (W5R **)conv_xrealloc(p->r, ((size_t)p->nr + 1) * sizeof *p->r); p->first = (uint64_t *)conv_xrealloc(p->first, ((size_t)p->nr + 1) * 8);
    p->r[p->nr] = r; p->first[p->nr++] = first;
}
/* its partitions: those of the first stored column, counted over all segments. map: one of them has its rows in another order (or no chunks): then places have no levels */
static int vvd_parts_of(VvdPiece *p, char *err, size_t errlen) {
    if (p->np) return VU_OK;
    for (uint32_t s = 0; s < p->nr; s++) {
        W5R *r = p->r[s];
        const uint32_t i = w5r_named(r, 0), np = r->c[i].parts;
        p->pfirst = (uint64_t *)conv_xrealloc(p->pfirst, ((size_t)p->np + np + 1) * 8); p->pchunk = (uint32_t *)conv_xrealloc(p->pchunk, ((size_t)p->np + np + 1) * 4);
        if (!np) { p->pfirst[p->np] = p->first[s]; p->pchunk[p->np++] = 0; p->map = 1; continue; }      /* a column that is made of others has none of its own */
        for (uint32_t k = 0; k < np; k++) {
            V5Part x;
            if (v5_part(w5r_core(r), i, k, &x, err, errlen)) return vpt_w5(err, VU_E_CORRUPT);
            p->pfirst[p->np] = p->first[s] + x.first; p->pchunk[p->np++] = x.chunk;
            p->map |= x.grain != 0 || !x.chunk;
        }
    }
    return p->np ? VU_OK : VVD_BAD("a table without partitions");
}
static uint32_t vvd_part_at(const VvdPiece *p, uint64_t row) { uint32_t lo = 0, hi = p->np; while (hi - lo > 1) { const uint32_t m = lo + (hi - lo) / 2; if (p->pfirst[m] <= row) lo = m; else hi = m; } return lo; }
/* rows phys .. phys + n into the list, as taken away */
static int vvd_take(VvdLay *l, VvdList *out, int what, uint32_t table, uint32_t col, uint64_t phys, uint64_t n, char *err, size_t errlen) {
    while (n) {
        VvdPiece *p = NULL;
        for (uint32_t k = 0; k < l->n; k++) if (phys >= l->p[k].phys && phys - l->p[k].phys < l->p[k].n) p = &l->p[k];
        if (!p) return vu_fail(err, errlen, VU_E_OTHER, "a row that belongs to no file");
        const uint64_t row = phys - p->phys, m = n < p->n - row ? n : p->n - row;
        int rc = vvd_parts_of(p, err, errlen);
        if (rc) return rc;
        const uint32_t k = vvd_part_at(p, row);
        const uint64_t x = row - p->pfirst[k];
        vvd_ent(vvd_group(out, 1, what, p->file, table, col), k, p->map ? 0 : x / p->pchunk[k], p->map ? x : x % p->pchunk[k], m);
        phys += m; n -= m;
    }
    return VU_OK;
}
/* the other way: an entry -> phys */
static int vvd_place(VvdPiece *p, const VvdGroup *g, const VvdEnt *e, uint64_t *phys, char *err, size_t errlen) {
    int rc = vvd_parts_of(p, err, errlen);
    if (rc) return rc;
    if (e->part >= p->np || (p->map && g->levels)) return VVD_BAD("a diff names a partition or chunk that is not there");
    const uint64_t end = e->part + 1 < p->np ? p->pfirst[e->part + 1] : p->n, chunk = p->map ? 1 : p->pchunk[e->part], room = end - p->pfirst[e->part];
    if (e->chunk > room / chunk) return VVD_BAD("a diff names a chunk that is not there");
    const uint64_t x = e->chunk * chunk;
    if ((!p->map && e->row >= chunk) || e->row >= room - x) return VVD_BAD("a diff names a row that is not there");
    const uint64_t row = p->pfirst[e->part] + x + e->row;
    if (e->n > p->n - row) return VVD_BAD("a diff takes more rows away than there are");
    *phys = p->phys + row;
    return VU_OK;
}

typedef struct { uint64_t at, n; } VvdIv;
static int vvd_cmp_iv(const void *x, const void *y) { const VvdIv *a = (const VvdIv *)x, *b = (const VvdIv *)y; return a->at < b->at ? -1 : a->at > b->at; }
/* rows with these numbers go. All of them must be there */
static int vvd_runs_cut(W5Over *o, VvdIv *v, uint64_t nv, char *err, size_t errlen) {
    if (!nv) return VU_OK;
    qsort(v, (size_t)nv, sizeof *v, vvd_cmp_iv);
    uint64_t want = 0, gone = 0, nr = 0, cap = 0;
    for (uint64_t k = 0; k < nv; k++) { if (k && v[k].at < v[k - 1].at + v[k - 1].n) return VVD_BAD("a diff takes a row away twice"); want += v[k].n; }
    OvRun *r = NULL;
    for (uint64_t k = 0; k < o->nrun; k++) {
        uint64_t at = o->run[k].phys, end = at + o->run[k].n, lo = 0, hi = nv;
        while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (v[m].at + v[m].n <= at) lo = m + 1; else hi = m; }
        for (; lo < nv && v[lo].at < end; lo++) {
            const uint64_t a = v[lo].at > at ? v[lo].at : at, b = v[lo].at + v[lo].n < end ? v[lo].at + v[lo].n : end;
            ov_run_put(&r, &nr, &cap, at, a - at);
            gone += b - a; at = b;
        }
        ov_run_put(&r, &nr, &cap, at, end - at);
    }
    if (gone != want) { free(r); return VVD_BAD("a diff takes rows away that are not there"); }
    free(o->run); o->run = r; o->nrun = nr; o->rows -= gone;
    return VU_OK;
}
/* new rows at these places of the longer table (e: rising), numbered from phys on */
static int vvd_runs_put(W5Over *o, const VvdEnt *e, uint64_t ne, uint64_t total, uint64_t phys, char *err, size_t errlen) {
    OvRun *r = NULL;
    uint64_t nr = 0, cap = 0, k = 0, used = 0, at = 0, sum = 0;
    for (uint64_t q = 0; q <= ne; q++) {
        uint64_t to = q < ne ? e[q].row : o->rows + total;
        if (to < at) goto bad;
        for (uint64_t left = to - at; left;) {
            if (k == o->nrun) goto bad;
            const uint64_t m = o->run[k].n - used < left ? o->run[k].n - used : left;
            ov_run_put(&r, &nr, &cap, o->run[k].phys + used, m);
            used += m; left -= m;
            if (used == o->run[k].n) { k++; used = 0; }
        }
        if (q == ne) break;
        if (e[q].n > total - sum) goto bad;
        ov_run_put(&r, &nr, &cap, phys + sum, e[q].n);
        sum += e[q].n; at = to + e[q].n;
    }
    if (sum != total || k != o->nrun) goto bad;
    free(o->run); o->run = r; o->nrun = nr; o->rows += total;
    return VU_OK;
bad:
    free(r);
    return VVD_BAD("a diff puts rows in places that are not there");
}
/* a table of a diff file becomes part of o: its segments are images first .. first + number, and its handle lives as long as o */
static int vvd_own(W5Over *o, W5Many *m, uint32_t *first, uint32_t *n, int image, W5R ***segs, char *err, size_t errlen) {
    if (m->ov || m->ngroups != 1) { w5set_close(m); return VVD_BAD("a table of a diff was changed after it was written"); }
    const uint32_t gn = m->gn[0];
    for (uint32_t k = 0; k < gn; k++) if (!w5set_at(m, 0, k, err, errlen)) { w5set_close(m); return vpt_w5(err, VU_E_CORRUPT); }
    if (image) {
        o->xr = (W5R **)conv_xrealloc(o->xr, ((size_t)o->nx + gn + 1) * sizeof *o->xr);
        *first = o->nx; *n = gn;
        for (uint32_t k = 0; k < gn; k++) o->xr[o->nx++] = m->gf[0][k];
    } else {
        *segs = (W5R **)box_xmalloc(((size_t)gn + 1) * sizeof **segs);
        memcpy(*segs, m->gf[0], gn * sizeof **segs); *n = gn;
    }
    memset(m->gf[0], 0, gn * sizeof *m->gf[0]);                       /* closed by who has them now */
    o->own = (W5Many **)conv_xrealloc(o->own, ((size_t)o->nown + 1) * sizeof *o->own);
    o->own[o->nown++] = m;
    return VU_OK;
}
/* cells of column c for rows numbered phys[..], from rows 0 .. of the images first .. */
typedef struct { uint32_t seg, last; uint64_t at; } VvdWalk;          /* the next row of a table of a diff */
/* lc with OV_OLD: a change of the value that the cell had before, which is the one laid over before it, or the stored one: exactly what ov_newer finds here, where the older cell comes first */
static void vvd_cell(W5Over *o, OvCol *c, uint64_t phys, uint32_t lc, VvdWalk *w) {
    while (w->seg <= w->last && w->at >= w5r_rows(o->xr[w->seg])) { w->seg++; w->at = 0; }
    ov_cell(c, phys, w->seg, lc, w->at++);
}
static W5Many *vvd_table_of(const char *path, uint32_t table, const char *what, uint32_t col, char *err, size_t errlen) {      /* a table inside a diff file */
    char name[48];
    if (col == VVL_NONE32) snprintf(name, sizeof name, "t%u.%s", table, what); else snprintf(name, sizeof name, "t%u.%s%u", table, what, col);
    W5Many *s = w5set_open_table(path, "main", name, 2, err, errlen);
    if (!s && !err[0]) (void)VVD_BAD("%s: table %s is not there", path, name);
    return s;
}
static uint64_t vvd_cells_of(const W5Many *s) { uint64_t n = 0; if (s->ov) for (uint32_t c = 0; c < s->ov->ncol; c++) n += s->ov->col[c].n; return n; }

/* one diff over s. ti: the table in it; k: the number of the file, from 1; vis: visible columns -> columns of the overlay, replaced by those of the new version */
static int vvd_lay_over(W5Many *s, const VvdDiff *f, uint32_t ti, uint32_t k, VvdLay *lay, uint32_t **vis, uint32_t *nvis, uint64_t *ghosts, char *err, size_t errlen) {
    W5Over *o = s->ov;
    const VvdTab *t = &f->st.t[ti];
    int rc = VU_OK;
    uint64_t nv = 0, cut_cells = 0, put_cells = 0, cells = vvd_cells_of(s);
    VvdIv *iv = NULL;
    const VvdGroup *in = NULL;
    W5Many *m = NULL;
    uint32_t first = 0, nseg = 0, *nw = (uint32_t *)box_xmalloc(((size_t)t->ncol + 1) * 4);
    /* columns */
    for (uint32_t c = 0; c < t->ncol; c++) {
        nw[c] = VVL_NONE32;
        if (t->col[c].from == VVL_NONE32) continue;
        if (t->col[c].from >= *nvis) { rc = VVD_BAD("%s: a column that is not in the version below", f->path); goto out; }
        nw[c] = (*vis)[t->col[c].from];
        uint32_t nl; const uint8_t *nm = ov_col_name(s, &o->col[nw[c]], &nl);
        if (nl != strlen(t->col[c].name) || memcmp(nm, t->col[c].name, nl)) { rc = VVD_BAD("%s: column '%s' is another one in the version below", f->path, t->col[c].name); goto out; }
        for (uint32_t q = 0; q < c; q++) if (nw[q] == nw[c]) { rc = VVD_BAD("%s: one column stands there twice", f->path); goto out; }
    }
    /* rows that go, rows that come */
    for (uint32_t g = 0; g < f->list.n && !rc; g++) {
        const VvdGroup *x = &f->list.g[g];
        if (x->table != ti || x->what == VVD_TABLE) continue;
        if (x->what == VVD_CELLS || x->what == VVD_EDITS) { for (uint64_t q = 0; q < x->n; q++) if (x->sign) cut_cells += x->e[q].n; else put_cells += x->e[q].n; continue; }
        if (x->what != VVD_ROWS) continue;
        if (!x->sign) { in = x; continue; }
        VvdPiece *p = NULL;
        for (uint32_t q = 0; q < lay->n; q++) if (lay->p[q].file == x->file) p = &lay->p[q];
        if (!p) { rc = VVD_BAD("%s: it names a file that has no rows of this table", f->path); break; }
        iv = (VvdIv *)conv_xrealloc(iv, (size_t)(nv + x->n + 1) * sizeof *iv);
        for (uint64_t q = 0; q < x->n && !rc; q++) { iv[nv].n = x->e[q].n; rc = vvd_place(p, x, &x->e[q], &iv[nv].at, err, errlen); nv++; }
    }
    if (!rc && cut_cells != put_cells) rc = VVD_BAD("%s: it changes other cells than it has values for", f->path);
    if (!rc) rc = vvd_runs_cut(o, iv, nv, err, errlen);
    if (!rc && in) {
        if (!(m = vvd_table_of(f->path, ti, "rows", VVL_NONE32, err, errlen))) { rc = vpt_w5(err, VU_E_CORRUPT); goto out; }
        const uint64_t n = w5set_rows(m);
        int fits = s->ngroups == 1 && w5set_ncols(m) == w5r_ncols(s->gf[0][0]) && !m->ov && m->ngroups == 1;      /* further data segments: only when they have exactly the stored columns */
        for (uint32_t c = 0; fits && c < w5set_ncols(m); c++) {
            uint32_t a, b;
            const uint8_t *x = w5set_col_name(m, c, &a), *y = w5r_name(s->gf[0][0], c, &b);
            fits = a == b && !memcmp(x, y, a) && w5set_col_dtype(m, c) == w5r_dtype(s->gf[0][0], c);
        }
        VvdPiece *p;
        if (fits) {
            W5R **seg = NULL;
            const uint64_t phys = s->prows;
            if ((rc = vvd_own(o, m, NULL, &nseg, 0, &seg, err, errlen))) goto out;
            const uint32_t gn = s->gn[0];
            s->gf[0] = (W5R **)conv_xrealloc(s->gf[0], ((size_t)gn + nseg + 1) * sizeof *s->gf[0]);
            s->gfirst[0] = (uint64_t *)conv_xrealloc(s->gfirst[0], ((size_t)gn + nseg + 1) * 8);
            if (s->gseg) { s->gseg[0] = (W5Seg *)conv_xrealloc(s->gseg[0], ((size_t)gn + nseg + 1) * sizeof *s->gseg[0]); memset(s->gseg[0] + gn, 0, nseg * sizeof *s->gseg[0]); }
            p = vvd_lay_add(lay, k, phys, n);
            for (uint32_t q = 0; q < nseg; q++) {
                const uint64_t rows = w5r_rows(seg[q]);
                s->gf[0][gn + q] = seg[q];
                if (s->gseg) { s->gseg[0][gn + q].row_start = s->prows; s->gseg[0][gn + q].nrows = rows; }
                vvd_piece_seg(p, seg[q], s->prows - phys);
                s->prows += rows;
                s->gfirst[0][gn + q + 1] = s->prows;
            }
            free(seg);
            s->gn[0] = gn + nseg; s->f = s->gf[0]; s->first = s->gfirst[0]; s->n = s->gn[0];
            o->prows = s->prows;
            rc = vvd_runs_put(o, in->e, in->n, n, phys, err, errlen);
        } else {
            const uint64_t phys = VVD_GHOST + *ghosts;
            const uint32_t nc = w5set_ncols(m);
            if (n > VVD_GHOST - *ghosts || (nc && n > (VVD_CELLS_READ - cells) / nc)) { w5set_close(m); rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: too many new rows for one diff", f->path); goto out; }
            uint32_t *at = (uint32_t *)box_xmalloc(((size_t)t->ncol + 1) * 4);
            for (uint32_t c = 0; c < t->ncol && !rc; c++) {
                const int64_t x = nw[c] == VVL_NONE32 ? -2 : w5set_find_name(m, (const uint8_t *)t->col[c].name, (uint32_t)strlen(t->col[c].name));
                if (x == -1) rc = VVD_BAD("%s: its new rows have no column '%s'", f->path, t->col[c].name);
                at[c] = x < 0 ? VVL_NONE32 : (uint32_t)x;
            }
            if (rc) { free(at); w5set_close(m); goto out; }
            if ((rc = vvd_own(o, m, &first, &nseg, 1, NULL, err, errlen))) { free(at); goto out; }
            *ghosts += n;
            p = vvd_lay_add(lay, k, phys, n);
            for (uint64_t q = 0, sum = 0; q < nseg; sum += w5r_rows(o->xr[first + q++])) vvd_piece_seg(p, o->xr[first + q], sum);
            for (uint32_t c = 0; c < t->ncol; c++) {
                if (at[c] == VVL_NONE32) continue;
                VvdWalk w = {first, first + nseg - 1, 0};
                for (uint64_t q = 0; q < n; q++) vvd_cell(o, &o->col[nw[c]], phys + q, at[c], &w);
            }
            free(at);
            rc = vvd_runs_put(o, in->e, in->n, n, phys, err, errlen);
        }
    }
    if (rc) goto out;
    if (o->rows != t->rows) { rc = VVD_BAD("%s: it leads to %llu rows, its note says %llu", f->path, VVD_U(o->rows), VVD_U(t->rows)); goto out; }
    /* changed cells, new columns */
    for (uint32_t c = 0; c < t->ncol && !rc; c++) {
        const VvdGroup *g = NULL;
        for (uint32_t q = 0; q < f->list.n && !rc; q++) {
            const VvdGroup *x = &f->list.g[q];
            if (x->sign || x->table != ti || (x->what != VVD_CELLS && x->what != VVD_EDITS) || x->col != c) continue;
            if (g) rc = VVD_BAD("%s: it changes column '%s' twice", f->path, t->col[c].name);
            g = x;
        }
        if (rc) break;
        const int edits = g && g->what == VVD_EDITS;
        const int whole = nw[c] == VVL_NONE32;
        if (!g && !whole) continue;
        if (g && whole) { rc = VVD_BAD("%s: column '%s' is new and changed", f->path, t->col[c].name); break; }
        uint64_t want = 0;
        const VvdEnt all = {0, 0, 0, t->rows}, *e = g ? g->e : &all;
        const uint64_t ne = g ? g->n : t->rows != 0;
        for (uint64_t q = 0; q < ne; q++) { if (e[q].row > t->rows || e[q].n > t->rows - e[q].row || (q && e[q].row < e[q - 1].row + e[q - 1].n)) rc = VVD_BAD("%s: it changes cells that are not there", f->path); want += e[q].n; }
        if (!rc && want > VVD_CELLS_READ - vvd_cells_of(s)) rc = vu_fail(err, errlen, VU_E_LIMIT, "%s: too many changed cells for one diff", f->path);
        if (rc) break;
        if (!(m = vvd_table_of(f->path, ti, edits ? "e" : "c", c, err, errlen))) { rc = vpt_w5(err, VU_E_CORRUPT); break; }
        if (w5set_rows(m) != want || (w5set_ncols(m) != 1 && !(edits && w5set_ncols(m) == 2))) { w5set_close(m); rc = VVD_BAD("%s: column '%s' has values for other rows", f->path, t->col[c].name); break; }
        if ((rc = vvd_own(o, m, &first, &nseg, 1, NULL, err, errlen))) break;
        if (whole) {
            uint32_t nl; const uint8_t *nm = w5r_name(o->xr[first], 0, &nl);
            if (nl != strlen(t->col[c].name) || memcmp(nm, t->col[c].name, nl)) { rc = VVD_BAD("%s: the values of column '%s' have another name", f->path, t->col[c].name); break; }
            OvCol *x = ov_new_col(o);
            x->grp = OV_NOGROUP; x->hseg = first; x->hlc = 0;
            nw[c] = o->ncol - 1;
        }
        VvdWalk w = {first, first + nseg - 1, 0};
        for (uint64_t q = 0; q < ne; q++) {
            uint64_t row = e[q].row, left = e[q].n;
            for (uint64_t r = ov_run_of(o, row); left; r++) {
                const uint64_t off = row - o->run[r].view, n = o->run[r].n - off < left ? o->run[r].n - off : left;
                for (uint64_t z = 0; z < n; z++) vvd_cell(o, &o->col[nw[c]], o->run[r].phys + off + z, edits ? OV_OLD : 0, &w);
                row += n; left -= n;
            }
        }
    }
    if (!rc) { free(*vis); *vis = nw; *nvis = t->ncol; nw = NULL; }
out:
    free(nw); free(iv);
    return rc;
}

/* the table `ti` of the top of a chain. *out NULL: it has no rows. address: its name for w5set_open, taken over as s->path (more handles on it are opened by that name); NULL: read by one thread
 * alone. lay (may be NULL): where its rows come from, vvd_lay_free */
static int vvd_open_table(const VvdChain *c, uint32_t ti, const char *address, W5Many **out, VvdLay *lay, char *err, size_t errlen) {
    VvdLay none = {0};
    *out = NULL;
    if (lay) memset(lay, 0, sizeof *lay); else lay = &none;
    uint32_t *ix = (uint32_t *)box_xmalloc(((size_t)c->nf + 1) * 4), from = c->nf, *vis = NULL, nvis = 0;
    int rc = VU_OK, fresh = 0;
    W5Many *s = NULL;
    /* down to where its rows are stored */
    uint32_t at = ti;
    for (; from; from--) {
        const VvdTab *t = &c->f[from - 1].st.t[at];
        ix[from] = at;
        if (t->how == VVD_EMPTY || t->parts) goto out;
        if (t->how == VVD_NEW) { fresh = 1; break; }
        const VvdState *u = from > 1 ? &c->f[from - 2].st : &c->st;
        const int64_t b = vvd_tab_find(u, t->was_db, t->was_name);
        if (b < 0) { rc = VVD_BAD("%s: table '%s' is not in the version below", c->f[from - 1].path, t->was_name); goto out; }
        at = (uint32_t)b;
    }
    if (fresh) s = vvd_table_of(c->f[from - 1].path, at, "new", VVL_NONE32, err, errlen);
    else {
        const VvdTab *t = &c->st.t[at];
        if (!t->rows || t->parts) goto out;
        if (c->kind == VVR_TABLE) s = w5set_open(c->path, 2, err, errlen);
        else if (!(rc = vdb_use(c->d, t->db, err, errlen))) s = vdb_table(c->d, t->name, err, errlen);
    }
    if (!s) { if (!rc) rc = err[0] ? vpt_w5(err, VU_E_CORRUPT) : VVD_BAD("table '%s' has no rows any more", c->st.n > at ? c->st.t[at].name : ""); goto out; }
    if (lay != &none || from < c->nf) {
        VvdPiece *p = vvd_lay_add(lay, fresh ? from : 0, 0, s->prows);
        for (uint32_t k = 0; k < s->gn[0]; k++) { W5R *r = w5set_at(s, 0, k, err, errlen); if (!r) { rc = vpt_w5(err, VU_E_CORRUPT); goto out; } vvd_piece_seg(p, r, s->gfirst[0][k]); }
    }
    if (from == c->nf) goto out;
    int touched = 0;
    for (uint32_t k = from + 1; k <= c->nf; k++) touched |= c->f[k - 1].st.t[ix[k]].how == VVD_CHANGED;
    if (!touched) goto named;
    if (s->ov) { rc = VVD_BAD("%s: a version file was changed after it was written", c->path); goto out; }
    /* the overlay */
    W5Over *o = s->ov = (W5Over *)box_xcalloc(sizeof *o);
    uint64_t cap = 0, ghosts = 0;
    o->prows = o->nphys = s->prows;
    ov_run_put(&o->run, &o->nrun, &cap, 0, s->prows); o->rows = s->prows;
    for (uint32_t g = 0; g < s->ngroups; g++) ov_add_group(o, s, g);
    nvis = o->ncol;
    vis = (uint32_t *)box_xmalloc(((size_t)nvis + 1) * 4);
    for (uint32_t q = 0; q < nvis; q++) vis[q] = q;
    for (uint32_t k = from + 1; k <= c->nf && !rc; k++) if (c->f[k - 1].st.t[ix[k]].how == VVD_CHANGED) rc = vvd_lay_over(s, &c->f[k - 1], ix[k], k, lay, &vis, &nvis, &ghosts, err, errlen);
    if (rc) goto out;
    {   /* its columns in the order of the version; those that are gone go */
        OvCol *col = (OvCol *)box_xcalloc(((size_t)nvis + 1) * sizeof *col);
        for (uint32_t q = 0; q < nvis; q++) { col[q] = o->col[vis[q]]; memset(&o->col[vis[q]], 0, sizeof *o->col); }
        for (uint32_t q = 0; q < o->ncol; q++) { free(o->col[q].c); free(o->col[q].all); }
        free(o->col); o->col = col; o->ncol = nvis;
        for (uint32_t q = 0; q < nvis; q++) ov_settle(&o->col[q], 0);
        if (o->nrun > 0xFFFFFFFEu) { rc = vu_fail(err, errlen, VU_E_LIMIT, "too many changes"); goto out; }
        o->inv = (uint32_t *)box_xmalloc((size_t)(o->nrun + 1) * 4);
        for (uint64_t q = 0; q < o->nrun; q++) o->inv[q] = (uint32_t)q;
        VCOL_LOCK(&ov_sort_lock, "sort");
        g_ov_sort = o->run;
        qsort(o->inv, (size_t)o->nrun, 4, cmp_inv);
        VCOL_UNLOCK(&ov_sort_lock);
        s->rows = o->rows;
        free(s->col_group); free(s->col_local); free(s->name_col); free(s->ov_col); w5map_free(&s->names);
        s->ov_col = NULL;
        w5set_build_colmap(s);
    }
named:
    free(s->path);
    s->path = address ? v9_strdup(address) : NULL;                    /* without a name every column is read by the calling thread */
out:
    free(ix); free(vis);
    vvd_lay_free(&none);
    if (rc) { w5set_close(s); s = NULL; if (lay != &none) vvd_lay_free(lay); }
    if (s && !s->rows) { w5set_close(s); s = NULL; }
    *out = s;
    return rc;
}

/* ================================================================ two states of a table compared */

enum { VVD_EQUAL = 0, VVD_STORED = 1, VVD_PAIRED = 2 };               /* rows with equal values | rows from the same stored rows | rows that stand for each other: to be compared */
typedef struct { uint64_t a, b, n; int how; } VvdRun;
typedef struct { uint32_t ca, cb; uint64_t *pa, *pb, n, cap; } VvdDCol;      /* rows pa[k] of a and pb[k] of b are one row and differ in this column. ca VVL_NONE32: the column is new */
typedef struct {
    VvdRun *r; uint64_t n, cap;                                       /* rows of both, rising in a and in b */
    uint64_t rows_a, rows_b, in, out;
    VvdDCol *col; uint32_t ncol;                                      /* one for every column of b */
    uint32_t *gone; uint32_t ngone;                                   /* columns of a that b has not */
} VvdDelta;
static void vvd_delta_free(VvdDelta *d) { for (uint32_t c = 0; c < d->ncol; c++) { free(d->col[c].pa); free(d->col[c].pb); } free(d->col); free(d->r); free(d->gone); memset(d, 0, sizeof *d); }
static void vvd_run(VvdDelta *d, uint64_t a, uint64_t b, uint64_t n, int how) {
    if (!n) return;
    if (d->n == d->cap) { d->cap = d->cap * 2 + 32; d->r = (VvdRun *)conv_xrealloc(d->r, (size_t)d->cap * sizeof *d->r); }
    d->r[d->n++] = (VvdRun){a, b, n, how};
}
static int vvd_cmp_run(const void *x, const void *y) { const VvdRun *a = (const VvdRun *)x, *b = (const VvdRun *)y; return a->a < b->a ? -1 : a->a > b->a; }

static inline void vvd_mix(uint64_t h[2], const uint64_t seed[2], const void *p, uint64_t n) {
    h[0] = mix64(h[0] * 0x9E3779B97F4A7C15ull ^ w5map_hash(seed[0], (const uint8_t *)p, n));
    h[1] = mix64(h[1] * 0xC2B2AE3D27D4EB4Full ^ w5map_hash(seed[1], (const uint8_t *)p, n));
}
#define VVD_SLICE 8192u
typedef struct { const W5Val *v; const uint64_t *seed, *st; uint64_t *h; } VvdHash;
static void vvd_hash_slice(uint64_t k, void *arg) {
    static const uint8_t none[9] = "no value";
    const VvdHash *j = (const VvdHash *)arg;
    const W5Val *v = j->v;
    const uint64_t *seed = j->seed, *st = j->st, end = v->rows - k * VVD_SLICE < VVD_SLICE ? v->rows : (k + 1) * VVD_SLICE;
    uint64_t *h = j->h;
    for (uint64_t r = k * VVD_SLICE; r < end; r++) {
        uint64_t *x = h + 2 * r;
        if (v->valid && !v->valid[r]) { vvd_mix(x, seed, none, 9); continue; }
        switch (v->kind) {
        case W5V_CLIPS: break;
        case W5V_BYTES: { const uint64_t a = r ? v->ends[r - 1] : 0; vvd_mix(x, seed, v->bytes + a, v->ends[r] - a); break; }
        case W5V_LABELS: { uint32_t c; memcpy(&c, v->data + 4 * r, 4); if (c >= v->nlevels) { vvd_mix(x, seed, none, 9); break; } const uint64_t a = c ? v->lends[c - 1] : 0; vvd_mix(x, seed, v->lbytes + a, v->lends[c] - a); break; }
        case W5V_ARRAY: vvd_mix(x, seed, v->fixed ? v->shape : v->shapes + r * v->ndim, v->ndim * 4ull); vvd_mix(x, seed, v->data + st[r] * (uint64_t)v->w, (st[r + 1] - st[r]) * (uint64_t)v->w); break;
        case W5V_CHAR: vvd_mix(x, seed, v->data + 4 * r, 4); break;
        default: vvd_mix(x, seed, v->data + r * (uint64_t)v->w, (uint64_t)v->w);
        }
    }
}
/* the values of v into h[2 * row] */
static void vvd_hash_val(const W5Val *v, const uint64_t seed[2], uint64_t *h) {
    uint64_t *st = v->kind == W5V_ARRAY ? varr_starts(v) : NULL;
    if (v->kind == W5V_CLIPS) { vvd_hash_val(v->video, seed, h); vvd_hash_val(v->audio, seed, h); }
    VvdHash j = {v, seed, st, h};
    if (v->rows) w5_map(v->rows < 4 * VVD_SLICE ? 1 : threads_for(0), (v->rows - 1) / VVD_SLICE + 1, vvd_hash_slice, &j);
    free(st);
}
static int vvd_hash(W5Many *s, const uint32_t *cols, uint32_t nc, uint64_t start, uint64_t n, const uint64_t seed[2], uint64_t *h, char *err, size_t errlen) {
    { V9Part *const tell = v9_part_here(); if (tell && !strcmp(tell->step, "comparing")) v9_part_add(tell, n); }
    memset(h, 0, (size_t)n * 16);
    for (uint64_t at = 0; at < n;) {
        const uint64_t m = n - at < VVD_BATCH ? n - at : VVD_BATCH;
        for (uint32_t c = 0; c < nc; c++) {
            W5Val v;
            if (w5set_values(s, cols[c], start + at, m, &v, err, errlen)) return vpt_w5(err, VU_E_CORRUPT);
            vvd_hash_val(&v, seed, h + 2 * at);
            w5v_free(&v);
        }
        at += m;
    }
    return VU_OK;
}
typedef struct { uint64_t h0, h1, i; } VvdKey;
static int vvd_cmp_key(const void *x, const void *y) {
    const VvdKey *a = (const VvdKey *)x, *b = (const VvdKey *)y;
    return a->h0 != b->h0 ? (a->h0 < b->h0 ? -1 : 1) : a->h1 != b->h1 ? (a->h1 < b->h1 ? -1 : 1) : a->i < b->i ? -1 : a->i > b->i;
}
static VvdKey *vvd_keys(const uint64_t *h, uint64_t n) {
    VvdKey *k = (VvdKey *)box_xmalloc((size_t)(n + 1) * sizeof *k);
    for (uint64_t q = 0; q < n; q++) k[q] = (VvdKey){h[2 * q], h[2 * q + 1], q};
    if (n < 4096) { qsort(k, (size_t)n, sizeof *k, vvd_cmp_key); return k; }
    VvdKey *a = k, *b = (VvdKey *)box_xmalloc((size_t)(n + 1) * sizeof *b);      /* by the highest 33 bits, in three rounds that keep the order; hashes are even */
    for (int sh = 31; sh < 64; sh += 11) {
        uint64_t c[2048] = {0}, at = 0;
        for (uint64_t q = 0; q < n; q++) c[a[q].h0 >> sh & 2047]++;
        for (int q = 0; q < 2048; q++) { const uint64_t m = c[q]; c[q] = at; at += m; }
        for (uint64_t q = 0; q < n; q++) b[c[a[q].h0 >> sh & 2047]++] = a[q];
        VvdKey *t = a; a = b; b = t;
    }
    free(b);
    for (uint64_t q = 0, e; q < n; q = e) {                           /* equal rows stand in order already */
        int sorted = 1;
        for (e = q + 1; e < n && a[e].h0 >> 31 == a[q].h0 >> 31; e++) sorted &= vvd_cmp_key(&a[e - 1], &a[e]) < 0;
        if (!sorted) qsort(a + q, (size_t)(e - q), sizeof *a, vvd_cmp_key);
    }
    return a;
}
static int vvd_same_key(const VvdKey *a, const VvdKey *b) { return a->h0 == b->h0 && a->h1 == b->h1; }
/* hashes that stand exactly once on both sides, of them the longest list that rises on both, every match grown over equal rows around it. Rows are given out from a0, b0 */
static void vvd_anchor(VvdDelta *d, const uint64_t *ha, uint64_t na, const uint64_t *hb, uint64_t nb, uint64_t a0, uint64_t b0, int how) {
    VvdKey *x = vvd_keys(ha, na), *y = vvd_keys(hb, nb);
    uint64_t *to = (uint64_t *)box_xmalloc((size_t)(na + 1) * 8), len = 0;
    for (uint64_t q = 0; q < na; q++) to[q] = VVL_NONE;
    for (uint64_t i = 0, j = 0; i < na && j < nb;) {
        uint64_t i2 = i + 1, j2 = j + 1;
        while (i2 < na && vvd_same_key(&x[i], &x[i2])) i2++;
        while (j2 < nb && vvd_same_key(&y[j], &y[j2])) j2++;
        if (vvd_same_key(&x[i], &y[j])) { if (i2 == i + 1 && j2 == j + 1) to[x[i].i] = y[j].i; i = i2; j = j2; }
        else if (x[i].h0 < y[j].h0 || (x[i].h0 == y[j].h0 && x[i].h1 < y[j].h1)) i = i2; else j = j2;
    }
    free(x); free(y);
    uint64_t *tail = (uint64_t *)box_xmalloc((size_t)(na + 1) * 8), *prev = (uint64_t *)box_xmalloc((size_t)(na + 1) * 8);      /* tail[k]: the row with the smallest end of a list of k + 1 */
    for (uint64_t q = 0; q < na; q++) {
        if (to[q] == VVL_NONE) continue;
        uint64_t lo = 0, hi = len;
        while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (to[tail[m]] < to[q]) lo = m + 1; else hi = m; }
        prev[q] = lo ? tail[lo - 1] : VVL_NONE;
        tail[lo] = q;
        if (lo == len) len++;
    }
    uint64_t *list = (uint64_t *)box_xmalloc((size_t)(len + 1) * 8);
    if (len) for (uint64_t q = tail[len - 1], k = len; k-- > 0; q = prev[q]) list[k] = q;
    uint64_t ea = 0, eb = 0;                                          /* up to here everything is given out */
    for (uint64_t k = 0; k < len; k++) {
        uint64_t a = list[k], b = to[a], n = 1;
        if (a < ea) continue;                                         /* inside the match before */
        while (a > ea && b > eb && ha[2 * (a - 1)] == hb[2 * (b - 1)] && ha[2 * (a - 1) + 1] == hb[2 * (b - 1) + 1]) { a--; b--; n++; }
        while (a + n < na && b + n < nb && ha[2 * (a + n)] == hb[2 * (b + n)] && ha[2 * (a + n) + 1] == hb[2 * (b + n) + 1]) n++;
        vvd_run(d, a0 + a, b0 + b, n, how);
        ea = a + n; eb = b + n;
        while (k + 1 < len && list[k + 1] >= ea && to[list[k + 1]] < eb) k++;      /* a longer match has passed it on one side */
    }
    free(to); free(tail); free(prev); free(list);
}
typedef struct { W5Many *a, *b; const uint32_t *ca, *cb; uint32_t nc; int64_t ka, kb; uint64_t seed[2]; } VvdCmp;      /* ca, cb: the columns both have; ka, kb: the key column, -1 */
/* what is left between two matches: by the key, or by place */
static int vvd_gap(VvdDelta *d, const VvdCmp *c, uint64_t a, uint64_t na, uint64_t b, uint64_t nb, char *err, size_t errlen) {
    if (!na || !nb) return VU_OK;
    if (c->ka < 0) { if (na == nb) vvd_run(d, a, b, na, VVD_PAIRED); return VU_OK; }
    uint64_t *ha = (uint64_t *)box_xmalloc((size_t)na * 16), *hb = (uint64_t *)box_xmalloc((size_t)nb * 16);
    const uint32_t ka = (uint32_t)c->ka, kb = (uint32_t)c->kb;
    int rc = vvd_hash(c->a, &ka, 1, a, na, c->seed, ha, err, errlen);
    if (!rc) rc = vvd_hash(c->b, &kb, 1, b, nb, c->seed, hb, err, errlen);
    if (!rc) vvd_anchor(d, ha, na, hb, nb, a, b, VVD_PAIRED);
    free(ha); free(hb);
    return rc;
}
/* rows a .. a + na and b .. b + nb, of which nothing is known */
static int vvd_between(VvdDelta *d, const VvdCmp *c, uint64_t a, uint64_t na, uint64_t b, uint64_t nb, char *err, size_t errlen) {
    int rc = VU_OK;
    if (!na || !nb) return VU_OK;
    if (!c->nc) return vvd_gap(d, c, a, na, b, nb, err, errlen);
    const uint64_t room = na < nb ? na : nb, bm = room < VVD_BATCH ? room : VVD_BATCH;
    uint64_t *x = (uint64_t *)box_xmalloc((size_t)bm * 16), *y = (uint64_t *)box_xmalloc((size_t)bm * 16), pre = 0, suf = 0;
    for (int more = 1; more && pre < room && !rc;) {                  /* equal rows at the begin, then at the end: only a batch in memory */
        const uint64_t m = room - pre < bm ? room - pre : bm;
        uint64_t q = 0;
        if ((rc = vvd_hash(c->a, c->ca, c->nc, a + pre, m, c->seed, x, err, errlen)) || (rc = vvd_hash(c->b, c->cb, c->nc, b + pre, m, c->seed, y, err, errlen))) break;
        while (q < m && x[2 * q] == y[2 * q] && x[2 * q + 1] == y[2 * q + 1]) q++;
        pre += q; more = q == m;
    }
    for (int more = 1; more && suf < room - pre && !rc;) {
        const uint64_t m = room - pre - suf < bm ? room - pre - suf : bm;
        uint64_t q = 0;
        if ((rc = vvd_hash(c->a, c->ca, c->nc, a + na - suf - m, m, c->seed, x, err, errlen)) || (rc = vvd_hash(c->b, c->cb, c->nc, b + nb - suf - m, m, c->seed, y, err, errlen))) break;
        while (q < m && x[2 * (m - 1 - q)] == y[2 * (m - 1 - q)] && x[2 * (m - 1 - q) + 1] == y[2 * (m - 1 - q) + 1]) q++;
        suf += q; more = q == m;
    }
    free(x); free(y);
    if (rc) return rc;
    vvd_run(d, a, b, pre, VVD_EQUAL);
    vvd_run(d, a + na - suf, b + nb - suf, suf, VVD_EQUAL);
    a += pre; b += pre; na -= pre + suf; nb -= pre + suf;
    if (!na || !nb) return VU_OK;
    uint64_t *ha = (uint64_t *)malloc((size_t)na * 16), *hb = (uint64_t *)malloc((size_t)nb * 16);
    if (!ha || !hb) { free(ha); free(hb); return vu_fail(err, errlen, VU_E_FULL, "out of memory: %llu and %llu rows to compare", VVD_U(na), VVD_U(nb)); }
    if (!(rc = vvd_hash(c->a, c->ca, c->nc, a, na, c->seed, ha, err, errlen))) rc = vvd_hash(c->b, c->cb, c->nc, b, nb, c->seed, hb, err, errlen);
    const uint64_t from = d->n;
    if (!rc) vvd_anchor(d, ha, na, hb, nb, a, b, VVD_EQUAL);
    free(ha); free(hb);
    const uint64_t to = d->n;
    uint64_t ea = a, eb = b;
    for (uint64_t k = from; k <= to && !rc; k++) {
        const uint64_t na2 = k < to ? d->r[k].a : a + na, nb2 = k < to ? d->r[k].b : b + nb, next_a = k < to ? na2 + d->r[k].n : na2, next_b = k < to ? nb2 + d->r[k].n : nb2;
        rc = vvd_gap(d, c, ea, na2 - ea, eb, nb2 - eb, err, errlen);
        ea = next_a; eb = next_b;
    }
    return rc;
}
/* how many of the first stored rows of both are the same bytes: segments with the same header, which has the hash of its data */
static uint64_t vvd_common(const W5Many *a, const W5Many *b, const char *pa, const char *pb) {
    if (a->ngroups != b->ngroups || !pa || !pb) return 0;
    char *fa = vt_is(pa) ? vt_file(pa) : v9_strdup(pa), *fb = vt_is(pb) ? vt_file(pb) : v9_strdup(pb), e[200];
    const int x = v9_open(fa, (O_RDONLY | O_CLOEXEC) | O_BINARY), y = v9_open(fb, (O_RDONLY | O_CLOEXEC) | O_BINARY);
    uint64_t rows = 0;
    int ok = x >= 0 && y >= 0;
    for (uint32_t k = 0; ok && k < a->gn[0] && k < b->gn[0]; k++) {
        const W5Seg *p = a->gseg ? &a->gseg[0][k] : NULL, *q = b->gseg ? &b->gseg[0][k] : NULL;
        uint8_t h[32], i[32];
        if ((p && (p->reserved || !p->len)) || (q && (q->reserved || !q->len))) break;      /* in a write-ahead log, or a segment of a diff */
        const uint64_t n = a->gfirst[0][k + 1] - a->gfirst[0][k];
        if (n != b->gfirst[0][k + 1] - b->gfirst[0][k] || vpt_image_hash(x, fa, p ? p->off : 0, h, e, sizeof e) || vpt_image_hash(y, fb, q ? q->off : 0, i, e, sizeof e) || memcmp(h, i, 32)) break;
        rows += n;
    }
    if (x >= 0) v9_close_fd(x);
    if (y >= 0) v9_close_fd(y);
    free(fa); free(fb);
    return rows;
}
static uint64_t vvd_phys(const W5Many *s, uint64_t row) { return s->ov ? ov_phys(s->ov, row) : row; }
static void vvd_differ(VvdDCol *x, uint64_t a, uint64_t b) {
    if (x->n == x->cap) { x->cap = x->cap * 2 + 64; x->pa = (uint64_t *)conv_xrealloc(x->pa, (size_t)x->cap * 8); x->pb = (uint64_t *)conv_xrealloc(x->pb, (size_t)x->cap * 8); }
    x->pa[x->n] = a; x->pb[x->n++] = b;
}
/* the candidates that do differ */
static int vvd_test(W5Many *a, W5Many *b, VvdDCol *x, const uint64_t *ra, const uint64_t *rb, uint64_t n, const uint64_t seed[2], char *err, size_t errlen) {
    for (uint64_t at = 0; at < n;) {
        const uint64_t m = n - at < VVD_BATCH ? n - at : VVD_BATCH;
        W5Val va = {0}, vb = {0};
        if (w5set_take(a, &x->ca, 1, ra + at, m, &va, err, errlen) || w5set_take(b, &x->cb, 1, rb + at, m, &vb, err, errlen)) { w5v_free(&va); w5v_free(&vb); return vpt_w5(err, VU_E_CORRUPT); }
        uint64_t *h = (uint64_t *)box_xcalloc((size_t)m * 32);
        vvd_hash_val(&va, seed, h); vvd_hash_val(&vb, seed, h + 2 * m);
        for (uint64_t q = 0; q < m; q++) if (va.kind != vb.kind || h[2 * q] != h[2 * (m + q)] || h[2 * q + 1] != h[2 * (m + q) + 1]) vvd_differ(x, ra[at + q], rb[at + q]);
        free(h); w5v_free(&va); w5v_free(&vb);
        at += m;
    }
    return VU_OK;
}
static int vvd_dtype_same(uint32_t a, uint32_t b) { return a == b || (a >= 0x70 && a <= 0x72 && b >= 0x70 && b <= 0x72); }      /* labels: only the width of their numbers differs */
/* a or b NULL: a table without rows. pa, pb: their files, to see that they stand on the same stored rows; NULL: not known. key: name of the key column, NULL */
static int vvd_delta(W5Many *a, W5Many *b, const char *pa, const char *pb, const char *key, VvdDelta *d, char *err, size_t errlen) {
    memset(d, 0, sizeof *d);
    d->rows_a = a ? w5set_rows(a) : 0; d->rows_b = b ? w5set_rows(b) : 0;
    d->in = d->rows_b; d->out = d->rows_a;
    if (!a || !b) return VU_OK;
    const uint32_t nca = w5set_ncols(a), ncb = w5set_ncols(b);
    uint32_t *ca = (uint32_t *)box_xmalloc(((size_t)ncb + 1) * 4), *cb = (uint32_t *)box_xmalloc(((size_t)ncb + 1) * 4), nc = 0;
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)nca + 1);
    uint64_t *ra = NULL, *rb = NULL, nr = 0, cap = 0;
    int rc = VU_OK;
    d->col = (VvdDCol *)box_xcalloc(((size_t)ncb + 1) * sizeof *d->col); d->ncol = ncb;
    for (uint32_t c = 0; c < ncb; c++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(b, c, &nl);
        const int64_t x = w5set_find_name(a, nm, nl);
        d->col[c].cb = c; d->col[c].ca = VVL_NONE32;
        if (x < 0 || used[x] || !vvd_dtype_same(w5set_col_dtype(a, (uint32_t)x), w5set_col_dtype(b, c))) continue;
        used[x] = 1; d->col[c].ca = (uint32_t)x;
        ca[nc] = (uint32_t)x; cb[nc++] = c;
    }
    d->gone = (uint32_t *)box_xmalloc(((size_t)nca + 1) * 4);
    for (uint32_t c = 0; c < nca; c++) if (!used[c]) d->gone[d->ngone++] = c;
    VvdCmp cmp = {a, b, ca, cb, nc, -1, -1, {0, 0}};
    uint8_t r[16];
    if ((rc = pgen_random(r, 16, err, errlen))) goto out;
    memcpy(cmp.seed, r, 16);
    if (key) { cmp.ka = w5set_find_name(a, (const uint8_t *)key, (uint32_t)strlen(key)); cmp.kb = w5set_find_name(b, (const uint8_t *)key, (uint32_t)strlen(key)); if (cmp.ka < 0 || cmp.kb < 0) cmp.ka = cmp.kb = -1; }
    /* rows from the same stored rows; between them the rest */
    const uint64_t common = vvd_common(a, b, pa, pb);
    if (common) {
        const OvRun wa = {0, a->rows, 0}, wb = {0, b->rows, 0}, *x = a->ov ? a->ov->run : &wa, *y = b->ov ? b->ov->run : &wb;
        const uint64_t nx = a->ov ? a->ov->nrun : 1, ny = b->ov ? b->ov->nrun : 1;
        uint64_t last = 0;
        int rising = 1;                                               /* stored rows stay in their order; if a file does not, nothing is known */
        for (uint64_t k = 0; k < nx; k++) if (x[k].phys < common) { rising &= x[k].phys >= last; last = x[k].phys + x[k].n; }
        last = 0;
        for (uint64_t k = 0; k < ny; k++) if (y[k].phys < common) { rising &= y[k].phys >= last; last = y[k].phys + y[k].n; }
        for (uint64_t i = 0, j = 0; rising && i < nx && j < ny;) {
            if (x[i].phys >= common) { i++; continue; }
            if (y[j].phys >= common) { j++; continue; }
            const uint64_t ex = x[i].phys + x[i].n < common ? x[i].phys + x[i].n : common, ey = y[j].phys + y[j].n < common ? y[j].phys + y[j].n : common;
            const uint64_t lo = x[i].phys > y[j].phys ? x[i].phys : y[j].phys, hi = ex < ey ? ex : ey;
            if (lo < hi) vvd_run(d, x[i].view + (lo - x[i].phys), y[j].view + (lo - y[j].phys), hi - lo, VVD_STORED);
            if (ex <= ey) i++; else j++;
        }
    }
    {
        const uint64_t to = d->n;
        uint64_t ea = 0, eb = 0;
        for (uint64_t k = 0; k <= to && !rc; k++) {
            const uint64_t xa = k < to ? d->r[k].a : a->rows, xb = k < to ? d->r[k].b : b->rows, n = k < to ? d->r[k].n : 0;
            rc = vvd_between(d, &cmp, ea, xa - ea, eb, xb - eb, err, errlen);
            ea = xa + n; eb = xb + n;
        }
        if (rc) goto out;
        if (d->n) qsort(d->r, (size_t)d->n, sizeof *d->r, vvd_cmp_run);
        for (uint64_t k = 0; k < d->n; k++) { d->in -= d->r[k].n; d->out -= d->r[k].n; }
    }
    /* the cells of rows that are not known to be equal */
#define VVD_CAND(x_, y_) do { if (nr == cap) { cap = cap * 2 + 1024; ra = (uint64_t *)conv_xrealloc(ra, (size_t)cap * 8); rb = (uint64_t *)conv_xrealloc(rb, (size_t)cap * 8); } ra[nr] = (x_); rb[nr++] = (y_); } while (0)
    for (uint32_t c = 0; c < ncb && !rc; c++) {
        VvdDCol *x = &d->col[c];
        if (x->ca == VVL_NONE32) continue;
        const OvCol *oa = a->ov ? &a->ov->col[a->ov_col[x->ca]] : NULL, *ob = b->ov ? &b->ov->col[b->ov_col[c]] : NULL;
        const int known = a->col_group[x->ca] == 0 && b->col_group[c] == 0 && a->col_local[x->ca] == b->col_local[c];      /* the same stored column: only cells that were laid over can differ */
        nr = 0;
        for (uint64_t k = 0; k < d->n && !rc; k++) {
            const VvdRun *q = &d->r[k];
            if (q->how == VVD_EQUAL) continue;
            if (q->how == VVD_PAIRED || !known) for (uint64_t z = 0; z < q->n; z++) VVD_CAND(q->a + z, q->b + z);
            else {
                const uint64_t p = vvd_phys(a, q->a), e = p + q->n;
                uint64_t i = oa ? ov_cell_from(oa, p) : 0, j = ob ? ov_cell_from(ob, p) : 0;
                for (;;) {
                    const uint64_t u = oa && i < oa->n && oa->c[i].phys < e ? oa->c[i].phys : VVL_NONE, v = ob && j < ob->n && ob->c[j].phys < e ? ob->c[j].phys : VVL_NONE, w = u < v ? u : v;
                    if (w == VVL_NONE) break;
                    VVD_CAND(q->a + (w - p), q->b + (w - p));
                    i += u == w; j += v == w;
                }
            }
            if (nr >= (1u << 20)) { rc = vvd_test(a, b, x, ra, rb, nr, cmp.seed, err, errlen); nr = 0; }
        }
        if (!rc) rc = vvd_test(a, b, x, ra, rb, nr, cmp.seed, err, errlen);
    }
#undef VVD_CAND
out:
    free(ca); free(cb); free(used); free(ra); free(rb);
    if (rc) vvd_delta_free(d);
    return rc;
}
static int vvd_delta_any(const VvdDelta *d) {
    if (d->in || d->out || d->ngone) return 1;
    for (uint32_t c = 0; c < d->ncol; c++) if (d->col[c].n || d->col[c].ca != c) return 1;      /* also another order of the columns */
    return 0;
}

/* ================================================================ writing rows into a table */

/* rows pos[0 .. n) (NULL: start ..) of these columns of s as input of the writer */
static int vvd_input(W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *pos, uint64_t start, uint64_t n, InList *l, char *err, size_t errlen) {
    uint64_t *p = NULL;
    int rc = VU_OK;
    if (!pos) { p = (uint64_t *)box_xmalloc((size_t)(n + 1) * 8); for (uint64_t q = 0; q < n; q++) p[q] = start + q; pos = p; }
    for (uint32_t c = 0; c < nc && !rc; c++) {
        uint32_t nl; const uint8_t *nm = w5set_col_name(s, cols[c], &nl);
        if (old_values(s, cols[c], pos, n, l, err, errlen)) { rc = vpt_w5(err, VU_E_CORRUPT); break; }
        W5In *x = &l->c[l->n - 1];
        x->name = (const uint8_t *)kdup(&l->keep, nm, nl); x->name_len = nl;
        x->key = NULL; x->key_len = 0; if (x->mode == 2) x->mode = 0;  /* a document column by a key column needs that one beside it */
    }
    free(p);
    return rc;
}
/* how many rows of s go into one batch: about 64 MiB */
static uint64_t vvd_batch(W5Many *s) {
    W5FileStats st;
    char e[160];
    const uint64_t rows = w5set_rows(s);
    if (!rows || w5set_stats(s, &st, e, sizeof e) || !st.logical_bytes) return VVD_BATCH;
    const uint64_t each = st.logical_bytes / rows + 1, n = (64ull << 20) / each;
    return n < 1 ? 1 : n > (1ull << 20) ? 1ull << 20 : n;
}
/* the next rows of a new table in an open database file */
static int vvd_push(Vdb *d, const char *addr, const char *name, int first, uint64_t blocks, W5StreamWriter **w, const InList *l, char *err, size_t errlen) {
    char how[48];
    snprintf(how, sizeof how, "{\"chunk_bytes\":%llu}", (unsigned long long)blocks);
    if (first) { VdbTable t = {.name = name, .cols = l->c, .ncols = l->n, .storage = blocks ? how : NULL}; return vdb_create(d, &t, err, errlen); }      /* the first rows say what its columns are */
    if (!*w) { W5Write o; w5_write_defaults(&o); o.chunk_bytes = blocks; W5StreamOpt so = {.mode = W5SW_APPEND}; if (!(*w = w5sw_open_opt(addr, &o, &so, err, errlen))) return vpt_w5(err, VU_E_IO); }
    return w5sw_push(*w, l->c, l->n, err, errlen) ? vpt_w5(err, VU_E_IO) : VU_OK;
}
static int vvd_push_end(W5StreamWriter *w, int rc, char *err, size_t errlen) {
    if (w) { if (rc) w5sw_abort(w); else if (w5sw_finish(w, NULL, err, errlen)) rc = vpt_w5(err, VU_E_IO); }
    return rc;
}
/* the changed cells of a column as changes of the bytes that stand below. *put 0: whole values are as small, or this type has no such form. All of it is tried first and each cell is made back
 * and compared (old_diff), so nothing has to be taken out of the file again */
enum { VVD_BOTH, VVD_TRY, VVD_WRITE, VVD_LONG = 64 };                    /* how: try and write; only try, for cells of at least 64 bytes on average (d, path, name: not used); only write, it was tried */
static int vvd_put_edits(Vdb *d, const char *path, const char *name, W5Many *a, W5Many *b, const VvdDCol *q, int how, int *put, char *err, size_t errlen) {
    const uint64_t step = vvd_batch(b);
    char *addr = how == VVD_TRY ? NULL : vdb_address(path, "main", name);
    W5StreamWriter *w = NULL;
    double whole = 0, small = 0;
    uint64_t bytes = 0, blocks = 0;
    int rc = VU_OK, ok = 1;
    *put = 0;
    for (int go = how == VVD_WRITE; go < (how == VVD_TRY ? 1 : 2) && ok && !rc; go++) {
        for (uint64_t at = 0; at < q->n && ok && !rc;) {
            const uint64_t m = q->n - at < step ? q->n - at : step;
            InList l = {0};
            W5Val va = {0}, vb = {0};
            W5In e;
            if (!(rc = vvd_input(b, &q->cb, 1, q->pb + at, 0, m, &l, err, errlen))) {
                const W5In *c = &l.c[0];
                ok = c->kind != W5I_LABELS && !c->lossless_yaml && !nested_kind(c->kind);
                if (ok && (w5set_take(a, &q->ca, 1, q->pa + at, m, &va, err, errlen) || w5set_take(b, &q->cb, 1, q->pb + at, m, &vb, err, errlen))) rc = vpt_w5(err, VU_E_CORRUPT);
                if (ok && !rc) ok = old_diff(c, &vb, &va, &e, &l.keep);
                if (ok && !rc && !go) { const double x = form_size(c), y = diff_size(&e); ok = x >= 0 && y >= 0; whole += x; small += y; bytes += in_bytes(c); if (how == VVD_TRY && !at) ok = ok && bytes / m >= VVD_LONG; }
                if (ok && !rc && go) {
                    W5In add;
                    e.name = (const uint8_t *)"changes"; e.name_len = 7;
                    const int two = old_split(&e, &add, "added", 5, &l.keep);
                    l.c[0] = e; if (two) *in_add(&l) = add;
                    if (!at) blocks = old_blocks(l.c, l.n);
                    rc = vvd_push(d, addr, name, !at, blocks, &w, &l, err, errlen); }
            }
            w5v_free(&va); w5v_free(&vb); in_free(&l);
            at += m;
        }
        if (!go) ok = ok && bytes > OLD_SMALL && small < whole;
        else if (!ok && !rc) rc = vu_fail(err, errlen, VU_E_DATA, "%s: a change could not be told a second time", name);
    }
    rc = vvd_push_end(w, rc, err, errlen);
    *put = ok && !rc;
    free(addr);
    return rc;
}
/* a new table in an open database file, its rows from s in batches. pos NULL: all rows */
static int vvd_put(Vdb *d, const char *path, const char *db, const char *name, W5Many *s, const uint32_t *cols, uint32_t nc, const uint64_t *pos, uint64_t n, char *err, size_t errlen) {
    const uint64_t step = vvd_batch(s);
    char *addr = vdb_address(path, db, name);
    int rc = VU_OK;
    W5StreamWriter *w = NULL;
    for (uint64_t at = 0; at < n && !rc;) {
        const uint64_t m = n - at < step ? n - at : step;
        InList l = {0};
        if (!(rc = vvd_input(s, cols, nc, pos ? pos + at : NULL, at, m, &l, err, errlen))) rc = vvd_push(d, addr, name, !at, 0, &w, &l, err, errlen);
        in_free(&l);
        at += m;
    }
    rc = vvd_push_end(w, rc, err, errlen);
    free(addr);
    return rc;
}

/* ================================================================ a diff file is made */

static char *vvd_key_of(const VvdTab *t) {                            /* the key column in its rules, when it is one; free() */
    if (!t->rules) return NULL;
    WJDoc d; wj_init(&d);
    const int64_t r = wj_parse(&d, (const uint8_t *)t->rules, strlen(t->rules)), k = ov_get(&d, r, "key");
    char *o = NULL;
    if (k >= 0 && d.node[k].t == WJ_STR) o = vj_dup(&d, k);
    else if (k >= 0 && d.node[k].t == WJ_ARR && d.node[k].n == 1) o = vj_dup(&d, k + 1);
    wj_free(&d);
    return o;
}
static int vvd_str_same(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }
/* the table of `s` that t is, or was: by its id in the database file, else by name */
static int64_t vvd_was(const VvdState *s, const VvdTab *t) {
    if (t->uid) for (uint32_t k = 0; k < s->n; k++) if (s->t[k].uid && !strcmp(s->t[k].uid, t->uid)) return k;
    const int64_t k = vvd_tab_find(s, t->db, t->name);
    return k;
}
static void vvd_views(const VvdDelta *d, int b, uint64_t **out, uint64_t *n) {      /* the rows that have no partner, as numbers */
    uint64_t *p = (uint64_t *)box_xmalloc((size_t)((b ? d->in : d->out) + 1) * 8), m = 0, at = 0;
    for (uint64_t k = 0; k <= d->n; k++) {
        const uint64_t to = k < d->n ? (b ? d->r[k].b : d->r[k].a) : b ? d->rows_b : d->rows_a;
        while (at < to) p[m++] = at++;
        if (k < d->n) at = to + d->r[k].n;
    }
    *out = p; *n = m;
}
/* rows of the version below, rising, into the list as taken away */
static int vvd_away(const W5Many *a, VvdLay *lay, VvdList *l, int what, uint32_t ti, uint32_t col, const uint64_t *rows, uint64_t n, char *err, size_t errlen) {
    int rc = VU_OK;
    for (uint64_t q = 0, z; q < n && !rc; q = z) {
        const uint64_t p = vvd_phys(a, rows[q]);
        for (z = q + 1; z < n && rows[z] == rows[q] + (z - q) && vvd_phys(a, rows[z]) == p + (z - q); z++) { }
        rc = vvd_take(lay, l, what, ti, col, p, z - q, err, errlen);
    }
    return rc;
}
static void vvd_come(VvdList *l, int what, uint32_t ti, uint32_t col, const uint64_t *rows, uint64_t n) {
    for (uint64_t q = 0, z; q < n; q = z) { for (z = q + 1; z < n && rows[z] == rows[q] + (z - q); z++) { } vvd_ent(vvd_group(l, 0, what, 0, ti, col), 0, 0, rows[q], z - q); }
}
enum { VVD_NOTHING = 1, VVD_TOO_MUCH = 2 };
/* what leads from the top of a to the top of b: into a new diff file at path (NULL: only counted). *to: the state of b, with what changed; vvd_state_free. stamp: its id; bytes 256 .. 319.
 * -> VU_OK, VVD_NOTHING: there is no difference, VVD_TOO_MUCH: more than should be laid over: make a complete version. force: also when nothing is different */
static int vvd_make_go(const VvdChain *a, const VvdChain *b, const char *path, const uint8_t stamp[VCOL_PART_ID_LEN], const VvdVer *ver, int force, VvdState *to, char *err, size_t errlen) {
    const VvdState *sa = vvd_top(a), *sb = vvd_top(b);
    VvdList list = {0};
    Vdb *out = NULL;
    int rc = VU_OK, any = sa->ndb != sb->ndb, big = 0;
    uint8_t *used = (uint8_t *)box_xcalloc((size_t)sa->n + 1);
    memset(to, 0, sizeof *to);
    for (uint32_t k = 0; k < sb->ndb; k++) { vvd_db_add(to, sb->db[k]); if (!any && strcmp(sa->db[k], sb->db[k])) any = 1; }
    if (path) { VdbOpt o = {0}; if (!(rc = vdb_init_version(path, "main", stamp, 1, err, errlen))) rc = vdb_open(path, &o, &out, err, errlen); }
    for (uint32_t k = 0; k < sb->n && !rc && !big; k++) {
        const VvdTab *y = &sb->t[k];
        VvdTab *t = vvd_tab_add(to);
        const int64_t w = vvd_was(sa, y);
        const VvdTab *x = w >= 0 && !used[w] ? &sa->t[w] : NULL;
        t->db = v9_strdup(y->db); t->name = v9_strdup(y->name);
        if (y->uid) t->uid = v9_strdup(y->uid);
        if (y->rules) t->rules = v9_strdup(y->rules);
        if (y->fields) t->fields = v9_strdup(y->fields);
        if (y->storage) t->storage = v9_strdup(y->storage);
        t->form = y->form; t->outer = y->outer; t->inner = y->inner; t->parts = y->parts; t->rows = y->rows;
        if (x) {
            used[w] = 1; t->was_db = v9_strdup(x->db); t->was_name = v9_strdup(x->name);
            if (strcmp(x->db, y->db) || strcmp(x->name, y->name)) t->flags |= VVL_C_RENAMED;
            if (!vvd_str_same(x->rules, y->rules) || !vvd_str_same(x->storage, y->storage) || x->form != y->form || x->outer != y->outer || x->inner != y->inner) t->flags |= VVL_C_RULES;
        } else t->flags |= VVL_C_NEW;
        W5Many *ma = NULL, *mb = NULL;
        VvdLay lay = {0};
        VvdDelta d = {0};
        char *key = vvd_key_of(y), nm[48];
        if (y->rows && !y->parts) rc = vvd_open_table(b, k, NULL, &mb, NULL, err, errlen);
        if (!rc && x && x->rows && !x->parts && mb) rc = vvd_open_table(a, (uint32_t)w, NULL, &ma, &lay, err, errlen);
        if (!mb) {
            t->how = VVD_EMPTY;
            for (uint32_t c = 0; c < y->ncol; c++) vvd_col_add(t, (const uint8_t *)y->col[c].name, (uint32_t)strlen(y->col[c].name), y->col[c].dtype, VVL_NONE32);
            t->rows_out = x ? x->rows : 0;
        } else if (!rc && !ma) {
            t->how = VVD_NEW; t->rows_in = y->rows;
            for (uint32_t c = 0; c < y->ncol; c++) vvd_col_add(t, (const uint8_t *)y->col[c].name, (uint32_t)strlen(y->col[c].name), y->col[c].dtype, VVL_NONE32);
            uint32_t *all = (uint32_t *)box_xmalloc(((size_t)y->ncol + 1) * 4);
            for (uint32_t c = 0; c < y->ncol; c++) all[c] = c;
            snprintf(nm, sizeof nm, "t%u.new", k);
            if (out) rc = vvd_put(out, path, "main", nm, mb, all, w5set_ncols(mb), NULL, w5set_rows(mb), err, errlen);
            free(all);
        } else if (!rc && !(rc = vvd_delta(ma, mb, a->nf || a->d ? NULL : a->path, b->nf || b->d ? NULL : b->path, key, &d, err, errlen))) {
            const int differs = vvd_delta_any(&d);
            uint64_t *p = NULL, n = 0, cells = vvd_cells_of(ma);
            uint32_t *old = (uint32_t *)box_xmalloc(((size_t)d.ncol + 1) * 4), nold = 0;
            uint8_t *known = (uint8_t *)box_xcalloc((size_t)d.ncol + 1);      /* 1: the bytes that changed are smaller, found already */
            t->how = differs ? VVD_CHANGED : VVD_SAME;
            t->rows_in = d.in; t->rows_out = d.out; t->cols_out = d.ngone;
            for (uint32_t c = 0; c < d.ncol; c++) {
                VvdDCol *q = &d.col[c];
                const int most = q->ca != VVL_NONE32 && q->n > d.rows_b / 2 && q->n > 1024;
                if (most && out && !rc) { int yes = 0; rc = vvd_put_edits(NULL, NULL, NULL, ma, mb, q, VVD_TRY, &yes, err, errlen); known[c] = (uint8_t)yes; }      /* a few bytes in most of the long values */
                if (most && !known[c]) { t->cells += q->n; q->ca = VVL_NONE32; q->n = 0; }      /* mostly new: kept whole, without a place for every cell */
                else if (q->ca == VVL_NONE32) t->cols_in++;
                t->cells += q->n;
                cells += q->ca == VVL_NONE32 ? d.rows_b : q->n;
                vvd_col_add(t, (const uint8_t *)y->col[c].name, (uint32_t)strlen(y->col[c].name), y->col[c].dtype, q->ca);
                if (q->ca != VVL_NONE32) old[nold++] = c;
            }
            int fits = ma->ngroups == 1 && nold == w5r_ncols(ma->gf[0][0]);      /* as in vvd_lay_over */
            for (uint32_t c = 0; fits && c < nold; c++) { uint32_t u, v; const uint8_t *g = w5r_name(ma->gf[0][0], c, &u), *h = w5set_col_name(mb, old[c], &v); fits = u == v && !memcmp(g, h, u) && w5r_dtype(ma->gf[0][0], c) == w5set_col_dtype(mb, old[c]); }
            if (!fits) cells += d.in * nold;
            if (cells > VVD_CELLS_MOST) big = 1;
            if (differs && !big && d.out) { vvd_views(&d, 0, &p, &n); rc = vvd_away(ma, &lay, &list, VVD_ROWS, k, VVL_NONE32, p, n, err, errlen); free(p); p = NULL; }
            if (differs && !big && !rc && d.in && nold) {
                vvd_views(&d, 1, &p, &n);
                vvd_come(&list, VVD_ROWS, k, VVL_NONE32, p, n);
                snprintf(nm, sizeof nm, "t%u.rows", k);
                if (out) rc = vvd_put(out, path, "main", nm, mb, old, nold, p, n, err, errlen);
                free(p);
            }
            for (uint32_t c = 0; c < d.ngone && !rc && !big; c++) (void)vvd_group(&list, 1, VVD_COLUMN, 0, k, d.gone[c]);
            for (uint32_t c = 0; c < d.ncol && !rc && !big && differs; c++) {
                VvdDCol *q = &d.col[c];
                snprintf(nm, sizeof nm, "t%u.c%u", k, c);
                if (q->ca == VVL_NONE32) { (void)vvd_group(&list, 0, VVD_COLUMN, 0, k, c); if (out) rc = vvd_put(out, path, "main", nm, mb, &c, 1, NULL, d.rows_b, err, errlen); }
                else if (q->n) {
                    rc = vvd_away(ma, &lay, &list, VVD_CELLS, k, q->ca, q->pa, q->n, err, errlen);
                    int edits = 0;
                    if (!rc && out) { char ne[48]; snprintf(ne, sizeof ne, "t%u.e%u", k, c); rc = vvd_put_edits(out, path, ne, ma, mb, q, known[c] ? VVD_WRITE : VVD_BOTH, &edits, err, errlen); }
                    vvd_come(&list, edits ? VVD_EDITS : VVD_CELLS, k, c, q->pb, q->n);
                    if (!rc && out && !edits) rc = vvd_put(out, path, "main", nm, mb, &c, 1, q->pb, q->n, err, errlen);
                }
            }
            free(old); free(known);
        }
        if (x && t->how == VVD_EMPTY && !x->rows && x->ncol == y->ncol) { int s = 1; for (uint32_t c = 0; c < y->ncol; c++) s &= !strcmp(x->col[c].name, y->col[c].name); if (!s) any = 1; }
        any |= t->flags || t->how == VVD_CHANGED || t->how == VVD_NEW || t->rows_out;
        vvd_delta_free(&d); vvd_lay_free(&lay); free(key);
        w5set_close(ma); w5set_close(mb);
    }
    for (uint32_t k = 0; k < sa->n && !rc; k++) if (!used[k]) { any = 1; (void)vvd_group(&list, 1, VVD_TABLE, 0, k, VVL_NONE32); }
    if (!rc && !big && out && (any || force)) {
        VptBuf h = {0};
        WJBuf note = {0};
        uint8_t len[8];
        vvd_ver_put(ver, &h); vvd_note_put(to, &note);
        pgen_put64(len, note.n);
        vpt_buf_add(&h, len, 8); vpt_buf_add(&h, note.p, note.n);
        vvd_list_put(&list, &h);
        if (h.n > VVD_NOTE_MOST) big = 1;
        else {
            W5In c;
            memset(&c, 0, sizeof c);
            c.name = (const uint8_t *)"bytes"; c.name_len = 5; c.kind = W5I_NUMBERS; c.rows = h.n; c.nk = 'u'; c.nw = 1; c.values = h.p; c.plain = 1;
            VdbTable t = {.name = VVD_NAME, .cols = &c, .ncols = 1};
            rc = vdb_create(out, &t, err, errlen);
        }
        free(h.p); free(note.p);
    }
    if (out) { char e[300] = ""; const int c = vdb_close(out, e, sizeof e); if (c && !rc) rc = vu_fail(err, errlen, c, "%s", e); }
    vvd_list_free(&list); free(used);
    if (rc) vvd_state_free(to);
    return rc ? rc : big ? VVD_TOO_MUCH : any || force ? VU_OK : VVD_NOTHING;
}
static uint64_t vvd_rows_of(const VvdState *s) { uint64_t n = 0; for (uint32_t k = 0; k < s->n; k++) if (!s->t[k].parts) n += s->t[k].rows; return n; }
static int vvd_make(const VvdChain *a, const VvdChain *b, const char *path, const uint8_t stamp[VCOL_PART_ID_LEN], const VvdVer *ver, int force, VvdState *to, char *err, size_t errlen) {
    V9Part tell; v9_part_begin(&tell, "comparing", vvd_rows_of(vvd_top(a)) + vvd_rows_of(vvd_top(b)));
    const int rc = vvd_make_go(a, b, path, stamp, ver, force, to, err, errlen);
    v9_part_end(&tell);
    return rc;
}

/* ================================================================ a chain as one complete ordinary file */

/* rules without references to other tables: those come when all tables are there. *late: the whole rules are needed again */
static char *vvd_rules_early(const char *rules, int *late) {
    WJDoc d; wj_init(&d);
    const int64_t r = wj_parse(&d, (const uint8_t *)rules, strlen(rules));
    uint64_t *k = NULL, *v = NULL;
    WJBuf o = {0};
    const uint32_t n = r >= 0 && d.node[r].t == WJ_OBJ ? wj_items(&d, (uint64_t)r, &k, &v) : 0;
    vu_s(&o, "{");
    for (uint32_t q = 0, put = 0; q < n; q++) {
        if (ov_is(&d, (int64_t)k[q], "foreign")) { *late = 1; continue; }
        if (put++) vu_s(&o, ",");
        wj_dump(&d, k[q], 0, &o); vu_s(&o, ":"); wj_dump(&d, v[q], 0, &o);
    }
    vu_s(&o, "}");
    free(k); free(v); wj_free(&d);
    char *s = vu_dup(o.p, (size_t)o.n);
    free(o.p);
    return s;
}
/* where the rows of a new table come from: a table, or two versions of it mixed (merge.c) */
typedef struct VvmMix VvmMix;
typedef struct { W5Many *s; VvmMix *mix; uint64_t rows; } VvdSrc;       /* all empty: a table without rows */
static int vvm_rows(VvmMix *m, uint64_t at, uint64_t n, InList *l, char *err, size_t errlen);
static uint64_t vvm_step(const VvmMix *m);
static int vvd_src_rows(const VvdSrc *x, uint64_t at, uint64_t n, InList *l, char *err, size_t errlen) {
    if (x->mix) return vvm_rows(x->mix, at, n, l, err, errlen);
    const uint32_t nc = w5set_ncols(x->s);
    uint32_t *all = (uint32_t *)box_xmalloc(((size_t)nc + 1) * 4);
    for (uint32_t c = 0; c < nc; c++) all[c] = c;
    const int rc = vvd_input(x->s, all, nc, NULL, at, n, l, err, errlen);
    free(all);
    return rc;
}
static void vvd_src_free(VvdSrc *x) { if (!x->mix) w5set_close(x->s); memset(x, 0, sizeof *x); }      /* a mix belongs to its plan */
/* all rows of x behind what is at addr (a plain file: a new one) */
static int vvd_pour(const VvdSrc *x, const char *addr, int append, char *err, size_t errlen) {
    W5Write o; w5_write_defaults(&o);
    W5StreamOpt so = {.mode = append ? W5SW_APPEND : W5SW_NEW};
    const uint64_t step = x->mix ? vvm_step(x->mix) : vvd_batch(x->s);
    W5StreamWriter *w = w5sw_open_opt(addr, &o, &so, err, errlen);
    int rc = w ? VU_OK : vpt_w5(err, VU_E_IO);
    for (uint64_t at = 0; at < x->rows && !rc;) {
        const uint64_t m = x->rows - at < step ? x->rows - at : step;
        InList l = {0};
        if (!(rc = vvd_src_rows(x, at, m, &l, err, errlen)) && w5sw_push(w, l.c, l.n, err, errlen)) rc = vpt_w5(err, VU_E_IO);
        in_free(&l);
        at += m;
        { V9Part *const tell = v9_part_here(); if (tell && !strcmp(tell->step, "writing")) v9_part_add(tell, m); }
    }
    if (w) { if (rc) w5sw_abort(w); else if (w5sw_finish(w, NULL, err, errlen)) rc = vpt_w5(err, VU_E_IO); }
    return rc;
}
/* the same into a partitioned table of d, whose database is in use: it finds the partition of every row */
static int vvd_pour_parted(const VvdSrc *x, Vdb *d, const char *table, char *err, size_t errlen) {
    const uint64_t step = x->mix ? vvm_step(x->mix) : vvd_batch(x->s); int rc = VU_OK;
    for (uint64_t at = 0; at < x->rows && !rc;) {
        const uint64_t m = x->rows - at < step ? x->rows - at : step; InList l = {0};
        if (!(rc = vvd_src_rows(x, at, m, &l, err, errlen))) { const W5Op op = {.op = W5OP_APPEND, .in = l.c, .ncols = l.n}; rc = vdb_change(d, table, &op, 1, err, errlen); }
        in_free(&l); at += m;
    }
    return rc;
}
/* the empty table t under this name, with the columns of x (NULL: none). It keeps the id of the table it is a copy of, by which a renamed table is known. *late: vvd_rules_early */
static int vvd_shell(Vdb *d, const VvdTab *t, const char *name, const VvdSrc *x, int *late, char *err, size_t errlen) {
    char *rules = t->rules ? vvd_rules_early(t->rules, late) : NULL;
    InList first = {0};
    int rc = x && x->rows ? vvd_src_rows(x, 0, 0, &first, err, errlen) : VU_OK;
    VdbTable y = {.name = name, .cols = first.c, .ncols = first.n, .storage = t->storage};
    y.block.form = t->form ? t->form : VDB_SQL; y.block.outer = t->outer ? t->outer : VDB_TABLE; y.block.inner = t->inner ? t->inner : VDB_BOTH;
    y.block.body = rules; y.block.len = rules ? strlen(rules) : 0;
    uint8_t id[16];
    int hex = t->uid && strlen(t->uid) == 32;
    for (int k = 0; hex && k < 16; k++) { unsigned b; if (sscanf(t->uid + 2 * k, "%2x", &b) != 1) hex = 0; else id[k] = (uint8_t)b; }
    if (hex) vr_give_id = id;
    if (!y.ncols) vr_give_cols = t->fields;
    if (!rc) rc = vdb_create(d, &y, err, errlen);
    vr_give_id = NULL; vr_give_cols = NULL;
    in_free(&first); free(rules);
    return rc;
}
/* table k of a dataset that is written */
typedef int (*VvdOpen)(void *ctx, uint32_t k, VvdSrc *out, char *err, size_t errlen);
static int vvd_open_src(void *ctx, uint32_t k, VvdSrc *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    const int rc = vvd_open_table((const VvdChain *)ctx, k, NULL, &out->s, NULL, err, errlen);
    out->rows = out->s ? w5set_rows(out->s) : 0;
    return rc;
}
/* table k of the top (not partitioned) under this name in the open database file at path. *late: its references to other tables are not in its rules yet */
static int vvd_table_new(const VvdChain *c, Vdb *d, const char *path, uint32_t k, const char *name, int *late, char *err, size_t errlen) {
    const VvdTab *t = &vvd_top(c)->t[k];
    VvdSrc x = {0};
    int rc = t->rows ? vvd_open_src((void *)c, k, &x, err, errlen) : VU_OK;
    VvdTab own = *t;
    own.uid = NULL;                                                   /* the table it will replace is still there: one id cannot stand twice in a file */
    if (!rc) rc = vvd_shell(d, &own, name, &x, late, err, errlen);
    if (!rc && x.rows) { char *addr = vdb_address(path, t->db, name); rc = vvd_pour(&x, addr, 1, err, errlen); free(addr); }
    vvd_src_free(&x);
    return rc;
}
/* path must not be there. of: a file whose kind it has: an archive stays one */
static int vvd_flatten_go(int kind, const VvdState *st, VvdOpen open, void *ctx, const char *of, const char *path, char *err, size_t errlen) {
    int rc = VU_OK;
    VvdSrc x = {0};
    if (kind == VVR_TABLE) {
        if (!st->n) return VVD_BAD("a version without a table");
        if (!(rc = open(ctx, 0, &x, err, errlen)) && !x.rows) rc = vu_fail(err, errlen, VU_E_ARG, "this version has no rows: a file of one table cannot be empty");
        if (!rc) rc = vvd_pour(&x, path, 0, err, errlen);
        vvd_src_free(&x);
        return rc;
    }
    Vdb *d = NULL;
    VdbOpt o = {0};
    if (!st->ndb) return VVD_BAD("a version without a database");
    VHead was; const int is = hdr_head(of, &was); if (is < 0) return VU_SYS(of);
    const VHead what = {.flags = is ? was.flags & (VCOL_F_ARCHIVE | VCOL_F_FS) : 0, .may = VCOL_MAY_ALL, .ident = 1};
    if ((rc = vdb_init_head(path, st->db[0], &what, err, errlen)) || (rc = vdb_open(path, &o, &d, err, errlen))) return rc;
    for (uint32_t k = 1; k < st->ndb && !rc; k++) rc = vdb_db_create(d, st->db[k], NULL, err, errlen);
    uint8_t *late = (uint8_t *)box_xcalloc((size_t)st->n + 1);
    uint32_t parent = VVL_NONE32;
    for (uint32_t k = 0; k < st->n && !rc; k++) {
        const VvdTab *t = &st->t[k];
        const int part = strchr(t->name, '#') != NULL;                /* '#' stands only in names of partitions, which follow their table */
        if (t->parts) parent = k;
        if ((rc = vdb_use(d, t->db, err, errlen))) break;
        if (t->rows && !t->parts && (rc = open(ctx, k, &x, err, errlen))) break;
        const VvdTab *own = part && parent != VVL_NONE32 ? &st->t[parent] : t;
        if (part && parent == VVL_NONE32) rc = VVD_BAD("a partition without its table");
        if (!rc && !(part && late[parent] & 2) && !t->parts && (x.rows || !part)) {      /* a partitioned table is made with the first partition that has rows, for its columns */
            int l = 0;
            rc = vvd_shell(d, own, own->name, &x, &l, err, errlen);
            late[part ? parent : k] |= (uint8_t)(l | 2);
        }
        if (!rc && x.rows && part) rc = vvd_pour_parted(&x, d, own->name, err, errlen);
        else if (!rc && x.rows) { char *addr = vdb_address(path, t->db, own->name); rc = vvd_pour(&x, addr, 1, err, errlen); free(addr); }
        vvd_src_free(&x);
    }
    for (uint32_t k = 0; k < st->n && !rc; k++) {
        const VvdTab *t = &st->t[k];
        if (t->parts && !late[k]) {                                   /* no partition had rows */
            VdbTable y = {.name = t->name, .storage = t->storage};
            y.block.form = t->form ? t->form : VDB_SQL; y.block.outer = t->outer ? t->outer : VDB_TABLE; y.block.inner = t->inner ? t->inner : VDB_BOTH; y.block.body = t->rules; y.block.len = t->rules ? strlen(t->rules) : 0;
            vr_give_cols = t->fields;
            if (!(rc = vdb_use(d, t->db, err, errlen))) rc = vdb_create(d, &y, err, errlen);
            vr_give_cols = NULL;
        } else if (late[k] & 1) {
            VdbBlock y = {.form = t->form, .outer = t->outer, .inner = t->inner, .body = t->rules, .len = strlen(t->rules)};
            if (!(rc = vdb_use(d, t->db, err, errlen))) rc = vdb_alter(d, t->name, &y, 0, err, errlen);
        }
    }
    free(late);
    { char e[300] = ""; const int q = vdb_close(d, e, sizeof e); if (q && !rc) rc = vu_fail(err, errlen, q, "%s", e); }
    return rc;
}
static int vvd_flatten_as(int kind, const VvdState *st, VvdOpen open, void *ctx, const char *of, const char *path, char *err, size_t errlen) {
    uint64_t all = 0;
    for (uint32_t k = 0; k < st->n; k++) if (!st->t[k].parts) all += st->t[k].rows;
    V9Part tell; v9_part_begin(&tell, "writing", all);
    const int rc = vvd_flatten_go(kind, st, open, ctx, of, path, err, errlen);
    v9_part_end(&tell);
    return rc;
}
static int vvd_flatten(const VvdChain *c, const char *path, char *err, size_t errlen) { return vvd_flatten_as(c->kind, vvd_top(c), vvd_open_src, (void *)c, c->path, path, err, errlen); }
/* takes waiting changes and internal versions out of a complete version file, so that every table is stored plain: diffs count its stored rows */
static int vvd_plain(const char *path, char *err, size_t errlen) {
    W5Write w; w5_write_defaults(&w);
    w.purge = W5_PURGE_NOW;
    VvdState st;
    Vdb *d = NULL;
    VdbOpt o = {0};
    int rc = VU_OK;
    const int db = vdb_is(path) == 1;
    if (db && ((rc = vdb_open(path, &o, &d, err, errlen)) || (rc = vdb_checkpoint(d, err, errlen)))) goto out;
    if ((rc = vvd_state_read(path, d, &st, err, errlen))) goto out;
    for (uint32_t k = 0; k < st.n && !rc; k++) {
        const VvdTab *t = &st.t[k];
        if (!t->rows || t->parts) continue;
        char *a = db ? vdb_address(path, t->db, t->name) : v9_strdup(path);
        W5Many *s = w5set_open(a, 2, err, errlen);
        const int over = s && s->ov, bad = !s;
        w5set_close(s);
        if (bad) rc = vpt_w5(err, VU_E_CORRUPT);
        else if (over) {
            W5VersionInfo *v = NULL; uint32_t n = 0;
            if (w5_versions(a, &v, &n, err, errlen) || (n && w5_versions_drop(a, v[n - 1].version + 1, &w, err, errlen)) || w5_compact(a, &w, err, errlen)) rc = vpt_w5(err, VU_E_IO);
            w5_versions_free(v, n);
        }
        free(a);
    }
    vvd_state_free(&st);
out:
    if (d) { char e[300] = ""; const int q = vdb_close(d, e, sizeof e); if (q && !rc) rc = vu_fail(err, errlen, q, "%s", e); }
    return rc;
}
#endif
