/* parser.c: the index of an archive, see archive.h part 7. To be included by vcol.c after db/db.c and before archive.c; compiled by itself it is empty.
 * Part of vcol.c; archive.c calls it.
 *
 * WHAT IT TRUSTS: nothing that comes from the file. Types, ids, offsets, sizes and names are tested before the caller sees them (vax_check). A change is tested in the same way, as a
 *   whole and in memory, before a byte of it is written.
 * ONE STATE: everything is read inside one transaction (that of the caller, or a short one). The table "archive" has one row, with a number that rises with each commit. An index that
 *   was read in pieces has to come from one such number, and vax_commit refuses an index with another one. Every commit changes this row, so two writers always notice each other.
 * MEMORY: the index lies in memory, sorted. Texts are copied with a zero behind them and belong to VaxIndex.hold.
 * NOT HERE: which contents are needed no more, and what to pack (archive.c); what programs, recipes and patches mean (codec/, algo/). */
#ifndef VCOL_UTILS_INSIDE
typedef int vax_parser_part_of_vcol_c;
#else
#include "archive.h"

#define VAX_DB "archive"                                              /* the database, and in it the table with one row */
#define VAX_COLS 10
#define VAX_BATCH 65536u                                              /* rows read at a time */
#define VAX_ID_MOST (1ull << 62)
#define VAX_MEMORY (8ull << 30)                                       /* for an index, when the caller names no limit */
#define VAX_COLUMNS_MOST 65536u                                       /* contents that one part of the kind VAX_P_COLUMNS puts together */
#define VAX_BAD(...) vu_fail(err, errlen, VU_E_CORRUPT, __VA_ARGS__)
#define VAX_ARG(...) vu_fail(err, errlen, VU_E_ARG, __VA_ARGS__)

/* ================================================================ the tables */

typedef struct { const char *name; char k; int null; } VaxCol;        /* k: 'u' u64, 'i' i64, 'b' bytes. null: may be missing in a row */
typedef struct { const char *name; const char *storage; VaxCol col[VAX_COLS + 1]; } VaxTab;
enum { VAX_T_HEAD, VAX_T_FOLDERS, VAX_T_FILES, VAX_T_CONTENTS, VAX_T_PARTS, VAX_T_GROUPS, VAX_T_DATA, VAX_T_RECIPES, VAX_T_DICTS, VAX_TABS };
/* the places of the columns below */
enum { VAX_HE_VERSION, VAX_HE_CHANGE, VAX_HE_FOLDER, VAX_HE_CONTENT, VAX_HE_GROUP, VAX_HE_RECIPE, VAX_HE_DICT };
enum { VAX_FO_ID, VAX_FO_PARENT, VAX_FO_NAME, VAX_FO_MODE, VAX_FO_MTIME };
enum { VAX_FI_FOLDER, VAX_FI_NAME, VAX_FI_KIND, VAX_FI_CONTENT, VAX_FI_TARGET, VAX_FI_MODE, VAX_FI_MTIME, VAX_FI_UID, VAX_FI_GID, VAX_FI_XATTR };
enum { VAX_CO_ID, VAX_CO_SIZE, VAX_CO_CHECK, VAX_CO_SHAPE, VAX_CO_SHA };
enum { VAX_PA_CONTENT, VAX_PA_POS, VAX_PA_KIND, VAX_PA_A, VAX_PA_B, VAX_PA_OFF, VAX_PA_LEN };
enum { VAX_GR_ID, VAX_GR_RAW, VAX_GR_PACKED, VAX_GR_DICT, VAX_GR_PROGRAM, VAX_GR_CRC, VAX_GR_ENTRIES };
enum { VAX_DA_GROUP, VAX_DA_BYTES };
enum { VAX_RE_ID, VAX_RE_KIND, VAX_RE_DATA };
enum { VAX_DI_ID, VAX_DI_KIND, VAX_DI_RAW, VAX_DI_DATA };

/* names and targets are bytes and not texts: Linux allows names that are no UTF-8 */
static const VaxTab vax_tab[VAX_TABS] = {
    [VAX_T_HEAD] = {VAX_DB, NULL, {{"version", 'u', 0}, {"change", 'u', 0}, {"folder", 'u', 0}, {"content", 'u', 0}, {"group", 'u', 0}, {"recipe", 'u', 0}, {"dict", 'u', 0}}},
    [VAX_T_FOLDERS] = {"folders", NULL, {{"id", 'u', 0}, {"parent", 'u', 0}, {"name", 'b', 0}, {"mode", 'u', 0}, {"mtime", 'i', 0}}},
    [VAX_T_FILES] = {"files", NULL, {{"folder", 'u', 0}, {"name", 'b', 0}, {"kind", 'u', 0}, {"content", 'u', 0}, {"target", 'b', 1}, {"mode", 'u', 0}, {"mtime", 'i', 0},
                                     {"uid", 'i', 1}, {"gid", 'i', 1}, {"xattr", 'b', 1}}},
    [VAX_T_CONTENTS] = {"contents", NULL, {{"id", 'u', 0}, {"size", 'u', 0}, {"check", 'u', 0}, {"shape", 'u', 0}, {"sha256", 'b', 1}}},
    [VAX_T_PARTS] = {"parts", NULL, {{"content", 'u', 0}, {"pos", 'u', 0}, {"kind", 'u', 0}, {"a", 'u', 0}, {"b", 'u', 0}, {"off", 'u', 0}, {"len", 'u', 0}}},
    [VAX_T_GROUPS] = {"groups", NULL, {{"id", 'u', 0}, {"raw", 'u', 0}, {"packed", 'u', 0}, {"dict", 'u', 0}, {"program", 'b', 0}, {"crc", 'u', 0}, {"entries", 'b', 1}}},
    /* a partition for each group, named data#<id>: the steps of a range begin at 0 and are 1 wide */
    [VAX_T_DATA] = {"data", "{\"layout\":\"partitioned\",\"by\":\"group\",\"kind\":\"range\",\"step\":1}", {{"group", 'i', 0}, {"bytes", 'b', 0}}},
    [VAX_T_RECIPES] = {"recipes", NULL, {{"id", 'u', 0}, {"kind", 'u', 0}, {"data", 'b', 0}}},
    [VAX_T_DICTS] = {"dicts", NULL, {{"id", 'u', 0}, {"kind", 'u', 0}, {"raw", 'u', 0}, {"data", 'b', 0}}},
};
static uint32_t vax_ncols(const VaxTab *t) { uint32_t n = 0; while (t->col[n].name) n++; return n; }

/* ================================================================ small things */

static VacLimits vax_limits(const VacLimits *l) {
    VacLimits r = {0};
    if (l) r = *l;
    if (!r.total) r.total = 1ull << 40;
    if (!r.file) r.file = 1ull << 40;
    if (!r.files) r.files = 100000000ull;
    if (!r.memory) r.memory = VAX_MEMORY;
    return r;
}
static inline uint32_t vax_g32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void vax_p32(uint8_t *p, uint32_t v) { for (int k = 0; k < 4; k++) p[k] = (uint8_t)(v >> 8 * k); }

/* ---- the memory under an index */
typedef struct { void **p; uint64_t n, cap; uint64_t *by_name; } VaxHold;      /* by_name: the places of the folders, by parent, then by name */
static VaxHold *vax_hold(VaxIndex *ix) { if (!ix->hold) ix->hold = box_xcalloc(sizeof(VaxHold)); return (VaxHold *)ix->hold; }
static void vax_hold_add(VaxHold *h, void *p) {
    if (h->n == h->cap) {
        const uint64_t cap = h->cap ? 2 * h->cap : 16;
        void **q = (void **)box_xmalloc((size_t)cap * sizeof *q);
        if (h->n) memcpy(q, h->p, (size_t)h->n * sizeof *q);
        free(h->p);
        h->p = q; h->cap = cap;
    }
    h->p[h->n++] = p;
}
static void *vax_keep(VaxIndex *ix, uint64_t n) { void *p = box_xmalloc((size_t)n); vax_hold_add(vax_hold(ix), p); return p; }
static void vax_hold_free(VaxHold *h) {
    if (!h) return;
    for (uint64_t k = 0; k < h->n; k++) free(h->p[k]);
    free(h->p); free(h->by_name); free(h);
}
/* what `from` holds belongs to `to` afterwards. by_name goes along when from has one */
static void vax_hold_move(VaxIndex *to, VaxIndex *from) {
    VaxHold *a = vax_hold(to), *b = (VaxHold *)from->hold;
    if (!b) return;
    for (uint64_t k = 0; k < b->n; k++) vax_hold_add(a, b->p[k]);
    if (b->by_name) { free(a->by_name); a->by_name = b->by_name; }
    free(b->p); free(b);
    from->hold = NULL;
}
static void vax_arrays_free(VaxIndex *ix) {
    free(ix->folder); free(ix->file); free(ix->content); free(ix->part); free(ix->group); free(ix->recipe); free(ix->dict);
}
void vax_free(VaxIndex *ix) {
    if (!ix) return;
    vax_arrays_free(ix);
    vax_hold_free((VaxHold *)ix->hold);
    memset(ix, 0, sizeof *ix);
}

/* ---- order and search. Every row with an id begins with it */
static inline uint64_t vax_id_at(const void *rows, size_t width, uint64_t k) { uint64_t v; memcpy(&v, (const char *)rows + k * width, 8); return v; }
static int vax_cmp_id(const void *a, const void *b) { const uint64_t x = vax_id_at(a, 0, 0), y = vax_id_at(b, 0, 0); return x < y ? -1 : x > y; }
static uint64_t vax_seek(const void *rows, uint64_t n, size_t width, uint64_t id) {      /* -> the place, VAC_NONE */
    uint64_t lo = 0, hi = n;
    while (lo < hi) { const uint64_t m = lo + (hi - lo) / 2; if (vax_id_at(rows, width, m) < id) lo = m + 1; else hi = m; }
    return lo < n && vax_id_at(rows, width, lo) == id ? lo : VAC_NONE;
}
static void vax_sort_ids(void *rows, uint64_t n, size_t width) {      /* mostly they are in order already */
    for (uint64_t k = 1; k < n; k++) if (vax_id_at(rows, width, k - 1) > vax_id_at(rows, width, k)) { qsort(rows, (size_t)n, width, vax_cmp_id); return; }
}
static int vax_cmp_file(const void *a, const void *b) {
    const VaxFile *x = (const VaxFile *)a, *y = (const VaxFile *)b;
    return x->folder < y->folder ? -1 : x->folder > y->folder ? 1 : strcmp(x->name, y->name);
}
static void vax_sort_files(VaxFile *f, uint64_t n) { for (uint64_t k = 1; k < n; k++) if (vax_cmp_file(&f[k - 1], &f[k]) > 0) { qsort(f, (size_t)n, sizeof *f, vax_cmp_file); return; } }
static int vax_cmp_text(const char *name, const char *p, uint64_t n) { const int c = strncmp(name, p, (size_t)n); return c ? c : name[n] != 0; }      /* p has n bytes and no zero */

typedef struct { uint64_t parent, at; const char *name; } VaxByName;
static int vax_cmp_name(const void *a, const void *b) {
    const VaxByName *x = (const VaxByName *)a, *y = (const VaxByName *)b;
    return x->parent < y->parent ? -1 : x->parent > y->parent ? 1 : strcmp(x->name, y->name);
}
static uint64_t *vax_by_name(const VaxIndex *ix) {
    VaxByName *t = (VaxByName *)box_xmalloc((size_t)ix->nfolder * sizeof *t);
    uint64_t *r = (uint64_t *)box_xmalloc((size_t)ix->nfolder * sizeof *r);
    for (uint64_t k = 0; k < ix->nfolder; k++) t[k] = (VaxByName){ix->folder[k].parent, k, ix->folder[k].name};
    qsort(t, (size_t)ix->nfolder, sizeof *t, vax_cmp_name);
    for (uint64_t k = 0; k < ix->nfolder; k++) r[k] = t[k].at;
    free(t);
    return r;
}
/* the folder of that name in the folder parent -> its place in ix->folder, VAC_NONE */
static uint64_t vax_sub(const VaxIndex *ix, const uint64_t *by, uint64_t parent, const char *p, uint64_t n) {
    uint64_t lo = 0, hi = ix->nfolder;
    while (lo < hi) {
        const uint64_t m = lo + (hi - lo) / 2;
        const VaxFolder *f = &ix->folder[by[m]];
        const int c = f->parent < parent ? -1 : f->parent > parent ? 1 : vax_cmp_text(f->name, p, n);
        if (!c) return by[m];
        if (c < 0) lo = m + 1; else hi = m;
    }
    return VAC_NONE;
}
static uint64_t vax_file_in(const VaxIndex *ix, uint64_t folder, const char *p, uint64_t n) {
    uint64_t lo = 0, hi = ix->nfile;
    while (lo < hi) {
        const uint64_t m = lo + (hi - lo) / 2;
        const VaxFile *f = &ix->file[m];
        const int c = f->folder < folder ? -1 : f->folder > folder ? 1 : vax_cmp_text(f->name, p, n);
        if (!c) return m;
        if (c < 0) lo = m + 1; else hi = m;
    }
    return VAC_NONE;
}

#define VAX_FIND(T, f, nf) const uint64_t k = ix ? vax_seek(ix->f, ix->nf, sizeof(T), id) : VAC_NONE; return k == VAC_NONE ? NULL : &ix->f[k]
const VaxFolder *vax_folder(const VaxIndex *ix, uint64_t id) { VAX_FIND(VaxFolder, folder, nfolder); }
const VaxContent *vax_content(const VaxIndex *ix, uint64_t id) { VAX_FIND(VaxContent, content, ncontent); }
const VaxGroup *vax_group(const VaxIndex *ix, uint64_t id) { VAX_FIND(VaxGroup, group, ngroup); }
const VaxRecipe *vax_recipe(const VaxIndex *ix, uint64_t id) { VAX_FIND(VaxRecipe, recipe, nrecipe); }
const VaxDict *vax_dict(const VaxIndex *ix, uint64_t id) { VAX_FIND(VaxDict, dict, ndict); }

/* ================================================================ names and paths */

int vax_name_ok(const char *name, uint64_t len) {
    if (!name || !len || len > VAC_NAME_MOST) return 0;
    if (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.'))) return 0;
    return !memchr(name, '/', (size_t)len) && !memchr(name, 0, (size_t)len);
}
int vax_name_here(const char *name, uint64_t len) {
    if (!vax_name_ok(name, len)) return 0;
#ifdef _WIN32
    static const char *const no[] = {"CON", "PRN", "AUX", "NUL", "COM", "LPT"};
    if (!wj_utf8((const uint8_t *)name, len) || name[len - 1] == '.' || name[len - 1] == ' ') return 0;
    for (uint64_t k = 0; k < len; k++) if ((unsigned char)name[k] < 32 || strchr("<>:\"|?*\\", name[k])) return 0;
    uint64_t stem = 0;
    while (stem < len && name[stem] != '.') stem++;
    while (stem && name[stem - 1] == ' ') stem--;                     /* "CON .txt" is CON too */
    for (int k = 0; k < 6; k++) {
        const uint64_t n = k < 4 ? 3 : 4;
        if (stem != n || (n == 4 && !(name[3] >= '1' && name[3] <= '9'))) continue;
        int same = 1;
        for (int q = 0; q < 3; q++) { char c = name[q]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); same &= c == no[k][q]; }
        if (same) return 0;
    }
#endif
    return 1;
}
/* by: the folders by name */
static int vax_walk(const VaxIndex *ix, const uint64_t *by, const char *path, uint64_t *folder, uint64_t *file, char *err, size_t errlen) {
    uint64_t in = 1;
    *folder = 1; *file = VAC_NONE;
    if (!*path) return VU_OK;
    if (strlen(path) > VAC_PATH_MOST) return VAX_ARG("a path of more than %u bytes", VAC_PATH_MOST);
    for (const char *p = path;;) {
        const char *e = strchr(p, '/');
        const uint64_t n = e ? (uint64_t)(e - p) : strlen(p);
        if (!vax_name_ok(p, n)) return VAX_ARG("'%s' is no path inside an archive: names divided by '/', none in front or at the end, no '.' or '..'", path);
        const uint64_t k = vax_sub(ix, by, in, p, n);
        if (k != VAC_NONE) in = ix->folder[k].id;
        else {
            const uint64_t f = e ? VAC_NONE : vax_file_in(ix, in, p, n);
            if (f == VAC_NONE) return vu_fail(err, errlen, VU_E_NOTFOUND, "'%s' is not in the archive", path);
            *folder = in; *file = f;
            return VU_OK;
        }
        if (!e) { *folder = in; return VU_OK; }
        p = e + 1;
    }
}
int vax_path(const VaxIndex *ix, const char *path, uint64_t *folder, uint64_t *file, char *err, size_t errlen) {
    VU_ERR;
    uint64_t a, b;
    if (!ix || !path || !(ix->have & VAX_NAMES)) return VAX_ARG("no path, or the names were not read");
    const VaxHold *h = (const VaxHold *)ix->hold;
    uint64_t *own = h && h->by_name ? NULL : vax_by_name(ix);
    const int rc = vax_walk(ix, own ? own : h->by_name, path, folder ? folder : &a, file ? file : &b, err, errlen);
    free(own);
    return rc;
}
char *vax_path_of(const VaxIndex *ix, uint64_t folder, const char *name) {
    uint64_t len = name ? strlen(name) : 0, n = 0;
    const VaxFolder *up[VAC_DEPTH_MOST + 1];
    for (uint64_t id = folder; id != 1;) {
        const VaxFolder *f = vax_folder(ix, id);
        if (!f || n > VAC_DEPTH_MOST) return NULL;                    /* vax_check does not let such an index through */
        up[n++] = f;
        len += strlen(f->name) + 1;
        id = f->parent;
    }
    char *r = (char *)malloc((size_t)len + 1), *q = r;
    if (!r) return NULL;
    while (n--) { const size_t m = strlen(up[n]->name); memcpy(q, up[n]->name, m); q += m; if (n || name) *q++ = '/'; }
    if (name) { const size_t m = strlen(name); memcpy(q, name, m); q += m; }
    *q = 0;
    return r;
}

/* ================================================================ reading a table in batches */

typedef struct {
    W5Many *s;                                                        /* NULL: no rows */
    const VaxTab *t;
    uint32_t n, want;                                                 /* columns; a bit for each that is read */
    uint32_t col[VAX_COLS];
    W5Val v[VAX_COLS];
    char *text[VAX_COLS];                                             /* the values of a column of bytes, each with a zero behind it: value i begins at ends[i - 1] + i */
    uint64_t rows, at, got;                                           /* got rows from `at` on are in v */
} VaxRead;

static void vax_read_drop(VaxRead *r) { for (uint32_t c = 0; c < r->n; c++) { w5v_free(&r->v[c]); memset(&r->v[c], 0, sizeof r->v[c]); r->text[c] = NULL; } }
static void vax_read_end(VaxRead *r) { vax_read_drop(r); if (r->s) w5set_close(r->s); r->s = NULL; }
static int vax_read_begin(Vdb *d, int table, uint32_t want, VaxRead *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    r->t = &vax_tab[table]; r->n = vax_ncols(r->t); r->want = want;
    err[0] = 0;
    r->s = vdb_table(d, r->t->name, err, errlen);
    if (!r->s) return err[0] ? vu_classify(0, err) : VU_OK;
    r->rows = w5set_rows(r->s);
    for (uint32_t c = 0; c < r->n; c++) {
        if (!(want >> c & 1)) continue;
        const int64_t k = w5set_find_name(r->s, (const uint8_t *)r->t->col[c].name, (uint32_t)strlen(r->t->col[c].name));
        if (k < 0) { vax_read_end(r); return vu_fail(err, errlen, VU_E_SCHEMA, "archive: table '%s' has no column '%s'", r->t->name, r->t->col[c].name); }
        r->col[c] = (uint32_t)k;
    }
    return VU_OK;
}
/* the next rows -> 1, 0: there are no more, < 0: error. keep: texts go into its memory; NULL: they are not copied (vax_raw reads them). used, most: bytes of memory so far, and the limit */
static int vax_read_next(VaxRead *r, VaxIndex *keep, uint64_t *used, uint64_t most, char *err, size_t errlen) {
    r->at += r->got; r->got = 0;
    vax_read_drop(r);
    if (r->at >= r->rows) return 0;
    const uint64_t n = r->rows - r->at < VAX_BATCH ? r->rows - r->at : VAX_BATCH;
    for (uint32_t c = 0; c < r->n; c++) {
        if (!(r->want >> c & 1)) continue;
        const VaxCol *w = &r->t->col[c];
        W5Val *v = &r->v[c];
        if (w5set_values(r->s, r->col[c], r->at, n, v, err, errlen)) return vu_classify(0, err);
        const int ok = v->rows == n && (w->k == 'b' ? v->kind == W5V_BYTES && !v->json : v->kind == W5V_NUMBERS && v->k == w->k && v->w == 8);
        if (!ok) return vu_fail(err, errlen, VU_E_SCHEMA, "archive: column '%s' of table '%s' has another type", w->name, r->t->name);
        if (!w->null && v->valid) for (uint64_t i = 0; i < n; i++) if (!v->valid[i]) return VAX_BAD("archive: row %llu of table '%s' has no '%s'", VU_U(r->at + i), r->t->name, w->name);
        if (w->k != 'b' || !keep) continue;
        const uint64_t bytes = v->ends[n - 1];
        *used += bytes + n;
        if (*used > most) return vu_fail(err, errlen, VU_E_LIMIT, "the index of the archive needs more than %llu bytes of memory", VU_U(most));
        char *q = r->text[c] = (char *)vax_keep(keep, bytes + n);
        for (uint64_t i = 0, a = 0; i < n; a = v->ends[i++]) { const uint64_t m = v->ends[i] - a; if (m) memcpy(q, v->bytes + a, (size_t)m); q[m] = 0; q += m + 1; }
    }
    r->got = n;
    return 1;
}
static inline uint64_t vax_u(const VaxRead *r, int c, uint64_t i) { uint64_t x; memcpy(&x, r->v[c].data + 8 * i, 8); return x; }
static inline int64_t vax_i(const VaxRead *r, int c, uint64_t i) { int64_t x; memcpy(&x, r->v[c].data + 8 * i, 8); return x; }
static inline int vax_there(const VaxRead *r, int c, uint64_t i) { return !r->v[c].valid || r->v[c].valid[i]; }
static inline const uint8_t *vax_raw(const VaxRead *r, int c, uint64_t i, uint64_t *n) { const uint64_t a = i ? r->v[c].ends[i - 1] : 0; *n = r->v[c].ends[i] - a; return r->v[c].bytes + a; }
static inline const char *vax_text(const VaxRead *r, int c, uint64_t i, uint64_t *n) { const uint64_t a = i ? r->v[c].ends[i - 1] : 0; *n = r->v[c].ends[i] - a; return r->text[c] + a + i; }

/* ================================================================ the row of the table "archive" */

typedef struct { uint64_t change; VaxNext next; } VaxHead;
static int vax_head(Vdb *d, VaxHead *o, char *err, size_t errlen) {
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_HEAD, 0x7F, &r, err, errlen);
    if (rc == VU_E_NOTFOUND) return vu_fail(err, errlen, VU_E_SCHEMA, "this database file is no archive");
    if (rc) return rc;
    if (r.rows != 1) rc = VAX_BAD("archive: its head has %llu rows", VU_U(r.rows));
    else if ((rc = vax_read_next(&r, NULL, NULL, 0, err, errlen)) > 0) {
        const uint64_t version = vax_u(&r, VAX_HE_VERSION, 0);
        o->change = vax_u(&r, VAX_HE_CHANGE, 0);
        o->next = (VaxNext){vax_u(&r, VAX_HE_FOLDER, 0), vax_u(&r, VAX_HE_CONTENT, 0), vax_u(&r, VAX_HE_GROUP, 0), vax_u(&r, VAX_HE_RECIPE, 0), vax_u(&r, VAX_HE_DICT, 0)};
        rc = !version || version > VAC_VERSION ? vu_fail(err, errlen, VU_E_UNSUPPORTED, "an archive of version %llu; this library knows version %u", VU_U(version), VAC_VERSION) : VU_OK;
    }
    vax_read_end(&r);
    return rc;
}
static int vax_use(Vdb *d, char *err, size_t errlen) {
    if (!d) return VAX_ARG("no archive is open");
    const int rc = vdb_use(d, VAX_DB, err, errlen);
    return rc == VU_E_NOTFOUND ? vu_fail(err, errlen, VU_E_SCHEMA, "this database file is no archive") : rc;
}

/* ================================================================ tables -> index */

static int vax_u32(uint64_t v, uint64_t most, uint32_t *o) { *o = (uint32_t)v; return v <= most; }
/* room for all rows of a table */
static int vax_room(const VaxRead *r, size_t width, uint64_t *used, uint64_t most, void **out, char *err, size_t errlen) {
    if (*used > most || r->rows > (most - *used) / width) return vu_fail(err, errlen, VU_E_LIMIT, "table '%s' of the archive has %llu rows: more than the limit for memory", r->t->name, VU_U(r->rows));
    *used += r->rows * width;
    *out = box_xmalloc((size_t)r->rows * width);
    return VU_OK;
}
#define VAX_ROW(c) VAX_BAD("archive: a wrong '%s' in row %llu of table '%s'", r.t->col[c].name, VU_U(r.at + i), r.t->name)

static int vax_load_names(Vdb *d, const VacLimits *l, VaxIndex *ix, uint64_t *used, char *err, size_t errlen) {
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_FOLDERS, ~0u, &r, err, errlen);
    if (rc) return rc;
    if (r.rows > l->files) rc = vu_fail(err, errlen, VU_E_LIMIT, "%llu folders: more than the limit", VU_U(r.rows));
    if (!rc) rc = vax_room(&r, sizeof *ix->folder, used, l->memory, (void **)&ix->folder, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxFolder *f = &ix->folder[ix->nfolder++];
            uint64_t n;
            f->id = vax_u(&r, VAX_FO_ID, i); f->parent = vax_u(&r, VAX_FO_PARENT, i); f->mtime = vax_i(&r, VAX_FO_MTIME, i);
            f->name = vax_text(&r, VAX_FO_NAME, i, &n);
            if (strlen(f->name) != n) rc = VAX_ROW(VAX_FO_NAME);
            else if (!vax_u32(vax_u(&r, VAX_FO_MODE, i), 07777, &f->mode)) rc = VAX_ROW(VAX_FO_MODE);
        }
    }
    vax_read_end(&r);
    if (rc || (rc = vax_read_begin(d, VAX_T_FILES, ~0u, &r, err, errlen))) return rc;
    if (r.rows > l->files - ix->nfolder) rc = vu_fail(err, errlen, VU_E_LIMIT, "%llu files: more than the limit", VU_U(r.rows));
    if (!rc) rc = vax_room(&r, sizeof *ix->file, used, l->memory, (void **)&ix->file, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxFile *f = &ix->file[ix->nfile++];
            uint64_t n, kind = vax_u(&r, VAX_FI_KIND, i);
            memset(f, 0, sizeof *f);
            f->folder = vax_u(&r, VAX_FI_FOLDER, i); f->content = vax_u(&r, VAX_FI_CONTENT, i); f->mtime = vax_i(&r, VAX_FI_MTIME, i);
            f->kind = kind == VAC_FILE || kind == VAC_SYMLINK || kind == VAC_HARDLINK ? (int)kind : 0;
            f->uid = vax_there(&r, VAX_FI_UID, i) ? vax_i(&r, VAX_FI_UID, i) : -1;
            f->gid = vax_there(&r, VAX_FI_GID, i) ? vax_i(&r, VAX_FI_GID, i) : -1;
            f->name = vax_text(&r, VAX_FI_NAME, i, &n);
            if (strlen(f->name) != n) { rc = VAX_ROW(VAX_FI_NAME); break; }
            if (vax_there(&r, VAX_FI_TARGET, i)) { f->target = vax_text(&r, VAX_FI_TARGET, i, &n); if (strlen(f->target) != n) { rc = VAX_ROW(VAX_FI_TARGET); break; } }
            if (vax_there(&r, VAX_FI_XATTR, i)) f->xattr = (const uint8_t *)vax_text(&r, VAX_FI_XATTR, i, &f->nxattr);
            if (!f->kind) rc = VAX_ROW(VAX_FI_KIND);
            else if (!vax_u32(vax_u(&r, VAX_FI_MODE, i), 07777, &f->mode)) rc = VAX_ROW(VAX_FI_MODE);
        }
    }
    vax_read_end(&r);
    if (rc) return rc;
    vax_sort_ids(ix->folder, ix->nfolder, sizeof *ix->folder);
    vax_sort_files(ix->file, ix->nfile);
    vax_hold(ix)->by_name = vax_by_name(ix);
    return VU_OK;
}

typedef struct { uint64_t content, pos; VaxPart p; } VaxPartRow;
static int vax_cmp_part(const void *a, const void *b) {
    const VaxPartRow *x = (const VaxPartRow *)a, *y = (const VaxPartRow *)b;
    return x->content != y->content ? (x->content < y->content ? -1 : 1) : x->pos != y->pos ? (x->pos < y->pos ? -1 : 1) : 0;
}
static int vax_load_contents(Vdb *d, const VacLimits *l, VaxIndex *ix, uint64_t *used, char *err, size_t errlen) {
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_CONTENTS, ~0u, &r, err, errlen);
    if (rc) return rc;
    rc = vax_room(&r, sizeof *ix->content, used, l->memory, (void **)&ix->content, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxContent *c = &ix->content[ix->ncontent++];
            uint64_t n;
            memset(c, 0, sizeof *c);
            c->id = vax_u(&r, VAX_CO_ID, i); c->size = vax_u(&r, VAX_CO_SIZE, i); c->check = vax_u(&r, VAX_CO_CHECK, i);
            if (!vax_u32(vax_u(&r, VAX_CO_SHAPE, i), VAX_S_COLUMN, &c->shape)) c->shape = VAX_S_OTHER;      /* a hint: one that is not known does no harm */
            if (vax_there(&r, VAX_CO_SHA, i)) { c->sha256 = (const uint8_t *)vax_text(&r, VAX_CO_SHA, i, &n); if (n != 32) rc = VAX_ROW(VAX_CO_SHA); }
        }
    }
    vax_read_end(&r);
    if (rc || (rc = vax_read_begin(d, VAX_T_PARTS, ~0u, &r, err, errlen))) return rc;
    VaxPartRow *t = NULL;
    uint64_t n = 0, twice = 0;
    rc = vax_room(&r, sizeof *t + sizeof *ix->part, used, l->memory, (void **)&t, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            const uint64_t kind = vax_u(&r, VAX_PA_KIND, i);
            VaxPartRow *p = &t[n++];
            p->content = vax_u(&r, VAX_PA_CONTENT, i); p->pos = vax_u(&r, VAX_PA_POS, i);
            p->p = (VaxPart){(int)kind, vax_u(&r, VAX_PA_A, i), vax_u(&r, VAX_PA_B, i), vax_u(&r, VAX_PA_OFF, i), vax_u(&r, VAX_PA_LEN, i)};
            if (kind > VAX_P_LEPTON) rc = VAX_ROW(VAX_PA_KIND);
            twice |= n > 1 && vax_cmp_part(&t[n - 2], p) > 0;
        }
    }
    vax_read_end(&r);
    if (!rc) {
        if (twice) qsort(t, (size_t)n, sizeof *t, vax_cmp_part);
        vax_sort_ids(ix->content, ix->ncontent, sizeof *ix->content);
        ix->part = (VaxPart *)box_xmalloc((size_t)n * sizeof *ix->part);
        uint64_t at = 0;
        for (uint64_t k = 0; k < ix->ncontent && !rc; k++) {
            VaxContent *c = &ix->content[k];
            for (c->first = at; at < n && t[at].content == c->id && !rc; at++) {
                if (t[at].pos != at - c->first || at - c->first >= UINT32_MAX) rc = VAX_BAD("archive: part %llu of content %llu is missing or there twice", VU_U(at - c->first), VU_U(c->id));
                ix->part[at] = t[at].p;
            }
            c->nparts = (uint32_t)(at - c->first);
        }
        if (!rc && at != n) rc = VAX_BAD("archive: a part of content %llu, which is not there or there twice", VU_U(t[at].content));
        ix->npart = n;
    }
    free(t);
    return rc;
}

static int vax_load_groups(Vdb *d, const VacLimits *l, VaxIndex *ix, uint64_t *used, char *err, size_t errlen) {
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_GROUPS, ~0u, &r, err, errlen);
    if (rc) return rc;
    rc = vax_room(&r, sizeof *ix->group, used, l->memory, (void **)&ix->group, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxGroup *g = &ix->group[ix->ngroup++];
            uint64_t n;
            memset(g, 0, sizeof *g);
            g->id = vax_u(&r, VAX_GR_ID, i); g->dict = vax_u(&r, VAX_GR_DICT, i);
            g->program = (const uint8_t *)vax_text(&r, VAX_GR_PROGRAM, i, &n);
            if (!vax_u32(n, 1u << 20, &g->nprogram)) { rc = VAX_ROW(VAX_GR_PROGRAM); break; }
            if (!vax_u32(vax_u(&r, VAX_GR_RAW, i), VAC_GROUP_MOST, &g->raw)) { rc = VAX_ROW(VAX_GR_RAW); break; }
            if (!vax_u32(vax_u(&r, VAX_GR_PACKED, i), VAC_GROUP_MOST, &g->packed)) { rc = VAX_ROW(VAX_GR_PACKED); break; }
            if (!vax_u32(vax_u(&r, VAX_GR_CRC, i), UINT32_MAX, &g->crc)) { rc = VAX_ROW(VAX_GR_CRC); break; }
            if (!vax_there(&r, VAX_GR_ENTRIES, i)) continue;
            const uint8_t *q = (const uint8_t *)vax_text(&r, VAX_GR_ENTRIES, i, &n);
            if (n % 12 || n / 12 > VAC_GROUP_MOST) { rc = VAX_ROW(VAX_GR_ENTRIES); break; }
            if (!n) continue;
            VaxEntry *e = (VaxEntry *)vax_keep(ix, n / 12 * sizeof *e);
            for (uint64_t k = 0; k < n / 12; k++, q += 12) e[k] = (VaxEntry){vax_g32(q), vax_g32(q + 4), vax_g32(q + 8)};
            g->entry = e; g->nentry = (uint32_t)(n / 12);
        }
    }
    vax_read_end(&r);
    if (!rc) vax_sort_ids(ix->group, ix->ngroup, sizeof *ix->group);
    return rc;
}

static int vax_load_helpers(Vdb *d, const VacLimits *l, VaxIndex *ix, uint64_t *used, char *err, size_t errlen) {
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_RECIPES, ~0u, &r, err, errlen);
    if (rc) return rc;
    rc = vax_room(&r, sizeof *ix->recipe, used, l->memory, (void **)&ix->recipe, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxRecipe *x = &ix->recipe[ix->nrecipe++];
            const uint64_t kind = vax_u(&r, VAX_RE_KIND, i);
            x->id = vax_u(&r, VAX_RE_ID, i); x->kind = (int)kind;
            x->p = (const uint8_t *)vax_text(&r, VAX_RE_DATA, i, &x->n);
            if (!kind || kind > VAX_R_LINES) rc = VAX_ROW(VAX_RE_KIND);
        }
    }
    vax_read_end(&r);
    if (rc || (rc = vax_read_begin(d, VAX_T_DICTS, ~0u, &r, err, errlen))) return rc;
    rc = vax_room(&r, sizeof *ix->dict, used, l->memory, (void **)&ix->dict, err, errlen);
    while (!rc && (rc = vax_read_next(&r, ix, used, l->memory, err, errlen)) > 0) {
        rc = VU_OK;
        for (uint64_t i = 0; i < r.got && !rc; i++) {
            VaxDict *x = &ix->dict[ix->ndict++];
            const uint64_t kind = vax_u(&r, VAX_DI_KIND, i);
            x->id = vax_u(&r, VAX_DI_ID, i); x->kind = (int)kind;
            x->p = (const uint8_t *)vax_text(&r, VAX_DI_DATA, i, &x->n);
            if (!kind || kind > VAX_D_VOCAB) rc = VAX_ROW(VAX_DI_KIND);
            else if (!vax_u32(vax_u(&r, VAX_DI_RAW, i), VAC_DICT_MOST, &x->raw)) rc = VAX_ROW(VAX_DI_RAW);
        }
    }
    vax_read_end(&r);
    if (!rc) { vax_sort_ids(ix->recipe, ix->nrecipe, sizeof *ix->recipe); vax_sort_ids(ix->dict, ix->ndict, sizeof *ix->dict); }
    return rc;
}

/* what is in a and in b, seen as one. They never have the same pieces. Nothing is copied; hold is that of the one with the names */
static VaxIndex vax_both(const VaxIndex *a, const VaxIndex *b) {
    VaxIndex r = *a;
    r.have |= b->have;
    if (b->have & VAX_NAMES) { r.folder = b->folder; r.nfolder = b->nfolder; r.file = b->file; r.nfile = b->nfile; r.hold = b->hold; }
    if (b->have & VAX_CONTENTS) { r.content = b->content; r.ncontent = b->ncontent; r.part = b->part; r.npart = b->npart; }
    if (b->have & VAX_GROUPS) { r.group = b->group; r.ngroup = b->ngroup; }
    if (b->have & VAX_HELPERS) { r.recipe = b->recipe; r.nrecipe = b->nrecipe; r.dict = b->dict; r.ndict = b->ndict; }
    r.next = b->next; r.change = b->change;
    return r;
}
int vax_load(Vdb *d, int want, const VacLimits *limits, VaxIndex *ix, char *err, size_t errlen) {
    VU_ERR;
    if (!ix || (want & ~VAX_ALL)) return VAX_ARG("no index, or a piece of it that is not known");
    int rc = vax_use(d, err, errlen);
    if (rc) return rc;
    if (!(want &= ~ix->have)) return VU_OK;
    const VacLimits l = vax_limits(limits);
    const int own = !d->in;                                           /* else the caller has a state open: that one is read */
    if (own && (rc = vdb_begin(d, 0, err, errlen))) return rc;
    VaxIndex t;
    VaxHead h;
    uint64_t used = 0;
    memset(&t, 0, sizeof t);
    rc = vax_head(d, &h, err, errlen);
    if (!rc && ix->have && ix->change != h.change) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the archive was changed since its index was read");
    if (!rc && want & VAX_NAMES) rc = vax_load_names(d, &l, &t, &used, err, errlen);
    if (!rc && want & VAX_CONTENTS) rc = vax_load_contents(d, &l, &t, &used, err, errlen);
    if (!rc && want & VAX_GROUPS) rc = vax_load_groups(d, &l, &t, &used, err, errlen);
    if (!rc && want & VAX_HELPERS) rc = vax_load_helpers(d, &l, &t, &used, err, errlen);
    if (own) vdb_rollback(d, NULL, NULL, 0);                          /* nothing was changed */
    if (!rc) {
        t.have = want; t.next = h.next; t.change = h.change;
        VaxIndex all = vax_both(ix, &t);
        if (!(rc = vax_check(&all, &l, err, errlen))) {
            all.hold = ix->hold;
            vax_hold_move(&all, &t);
            *ix = all;
            return VU_OK;
        }
    }
    vax_free(&t);
    return rc;
}

/* ================================================================ the tests */

/* ids rise, none twice, all from 1 on and below next */
static int vax_check_ids(const void *rows, uint64_t n, size_t width, uint64_t next, const char *what, char *err, size_t errlen) {
    if (!next || next > VAX_ID_MOST) return VAX_BAD("archive: the next %s cannot have the id %llu", what, VU_U(next));
    for (uint64_t k = 0; k < n; k++) {
        const uint64_t id = vax_id_at(rows, width, k);
        if (!id || id >= next || (k && vax_id_at(rows, width, k - 1) >= id)) return VAX_BAD("archive: the id %llu of a %s is there twice or was never given", VU_U(id), what);
    }
    return VU_OK;
}
static int vax_check_names(const VaxIndex *ix, const VacLimits *l, char *err, size_t errlen) {
    int rc = vax_check_ids(ix->folder, ix->nfolder, sizeof *ix->folder, ix->next.folder, "folder", err, errlen);
    if (rc) return rc;
    if (ix->nfolder > l->files || ix->nfile > l->files - ix->nfolder) return vu_fail(err, errlen, VU_E_LIMIT, "%llu files and folders: more than the limit", VU_U(ix->nfolder + ix->nfile));
    if (!ix->nfolder || ix->folder[0].id != 1 || ix->folder[0].parent || ix->folder[0].name[0]) return VAX_BAD("archive: it has no root");

    /* every folder reaches the root. deep: how many steps it is below it + 1, 0: not known yet */
    uint32_t *deep = (uint32_t *)box_xcalloc((size_t)ix->nfolder * sizeof *deep);
    uint64_t *way = (uint64_t *)box_xmalloc((VAC_DEPTH_MOST + 1) * sizeof *way);
    deep[0] = 1;
    for (uint64_t k = 1; k < ix->nfolder && !rc; k++) {
        uint64_t at = k;
        uint32_t n = 0;
        while (!deep[at]) {
            if (n > VAC_DEPTH_MOST - 1) { rc = VAX_BAD("archive: folder %llu lies in itself, or more than %u deep", VU_U(ix->folder[k].id), VAC_DEPTH_MOST); break; }
            way[n++] = at;
            const uint64_t up = vax_seek(ix->folder, ix->nfolder, sizeof *ix->folder, ix->folder[at].parent);
            if (up == VAC_NONE) { rc = VAX_BAD("archive: folder %llu lies in a folder that is not there", VU_U(ix->folder[at].id)); break; }
            at = up;
        }
        if (rc) break;
        uint32_t m = deep[at];
        while (n) deep[way[--n]] = ++m;
        if (deep[k] > VAC_DEPTH_MOST + 1) rc = VAX_BAD("archive: folder %llu is more than %u deep", VU_U(ix->folder[k].id), VAC_DEPTH_MOST);
    }
    free(way); free(deep);
    if (rc) return rc;

    const VaxHold *h = (const VaxHold *)ix->hold;
    uint64_t *own = h && h->by_name ? NULL : vax_by_name(ix);
    const uint64_t *by = own ? own : h->by_name;
    for (uint64_t k = 0; k < ix->nfolder && !rc; k++) {
        const VaxFolder *f = &ix->folder[by[k]], *p = k ? &ix->folder[by[k - 1]] : NULL;
        if (f->mode > 07777) rc = VAX_BAD("archive: folder %llu has wrong rights", VU_U(f->id));
        else if (f->id != 1 && !vax_name_ok(f->name, strlen(f->name))) rc = VAX_BAD("archive: folder %llu has a name that is not allowed", VU_U(f->id));
        else if (p && p->parent == f->parent && !strcmp(p->name, f->name)) rc = VAX_BAD("archive: two folders have the same place and name (%llu and %llu)", VU_U(p->id), VU_U(f->id));
    }
    for (uint64_t k = 0; k < ix->nfile && !rc; k++) {
        const VaxFile *f = &ix->file[k];
        const uint64_t n = strlen(f->name);
        if (vax_seek(ix->folder, ix->nfolder, sizeof *ix->folder, f->folder) == VAC_NONE) rc = VAX_BAD("archive: a file lies in folder %llu, which is not there", VU_U(f->folder));
        else if (!vax_name_ok(f->name, n)) rc = VAX_BAD("archive: a file in folder %llu has a name that is not allowed", VU_U(f->folder));
        else if (f->mode > 07777) rc = VAX_BAD("archive: a file in folder %llu has wrong rights", VU_U(f->folder));
        else if (k && !vax_cmp_file(f - 1, f)) rc = VAX_BAD("archive: a name is there twice in folder %llu", VU_U(f->folder));
        else if (vax_sub(ix, by, f->folder, f->name, n) != VAC_NONE) rc = VAX_BAD("archive: a file and a folder have the same name in folder %llu", VU_U(f->folder));
        else if (f->kind == VAC_FILE) { if (!f->content || f->target) rc = VAX_BAD("archive: a file in folder %llu without a content, or with the target of a link", VU_U(f->folder)); }
        else if (!f->target || !f->target[0] || strlen(f->target) > VAC_PATH_MOST) rc = VAX_BAD("archive: a link in folder %llu without a good target", VU_U(f->folder));
        else if (f->kind == VAC_SYMLINK) { if (f->content) rc = VAX_BAD("archive: a symbolic link in folder %llu with a content", VU_U(f->folder)); }
        else if (f->kind == VAC_HARDLINK) {                           /* the first file has to be a plain one with the same content */
            char why[64];
            uint64_t in, at;
            if (vax_walk(ix, by, f->target, &in, &at, why, sizeof why) || at == VAC_NONE || ix->file[at].kind != VAC_FILE || ix->file[at].content != f->content)
                rc = VAX_BAD("archive: a hard link in folder %llu to something that is not the same file", VU_U(f->folder));
        } else rc = VAX_BAD("archive: a file in folder %llu of an unknown kind", VU_U(f->folder));
    }
    free(own);
    return rc;
}
static int vax_check_groups(const VaxIndex *ix, char *err, size_t errlen) {
    int rc = vax_check_ids(ix->group, ix->ngroup, sizeof *ix->group, ix->next.group, "group", err, errlen);
    for (uint64_t k = 0; k < ix->ngroup && !rc; k++) {
        const VaxGroup *g = &ix->group[k];
        if (!g->raw || g->raw > VAC_GROUP_MOST || !g->packed || g->packed > g->raw || (!g->nprogram && g->packed != g->raw)) rc = VAX_BAD("archive: group %llu has wrong sizes", VU_U(g->id));
        for (uint32_t e = 0; e < g->nentry && !rc; e++) {
            const VaxEntry *x = &g->entry[e];
            if (x->raw >= g->raw || x->packed >= g->packed || (e ? x->raw <= x[-1].raw || x->packed <= x[-1].packed : x->raw || x->packed)) rc = VAX_BAD("archive: the entry points of group %llu are wrong", VU_U(g->id));
        }
        if (!rc && ix->have & VAX_HELPERS && g->dict && !vax_dict(ix, g->dict)) rc = VAX_BAD("archive: group %llu needs dictionary %llu, which is not there", VU_U(g->id), VU_U(g->dict));
    }
    return rc;
}
static int vax_check_helpers(const VaxIndex *ix, char *err, size_t errlen) {
    int rc = vax_check_ids(ix->recipe, ix->nrecipe, sizeof *ix->recipe, ix->next.recipe, "recipe", err, errlen);
    if (!rc) rc = vax_check_ids(ix->dict, ix->ndict, sizeof *ix->dict, ix->next.dict, "dictionary", err, errlen);
    for (uint64_t k = 0; k < ix->nrecipe && !rc; k++) {
        const VaxRecipe *x = &ix->recipe[k];
        if (x->kind < VAX_R_ZLIB || x->kind > VAX_R_LINES || !x->n || (x->kind == VAX_R_LINES && x->n < 4)) rc = VAX_BAD("archive: recipe %llu is damaged", VU_U(x->id));
    }
    for (uint64_t k = 0; k < ix->ndict && !rc; k++) {
        const VaxDict *x = &ix->dict[k];
        if (x->kind < VAX_D_BYTES || x->kind > VAX_D_VOCAB || !x->n || !x->raw || x->raw > VAC_DICT_MOST) rc = VAX_BAD("archive: dictionary %llu is damaged", VU_U(x->id));
    }
    return rc;
}
/* one part of content c. steps: of the contents before it; *deep: at least so many has c */
static int vax_check_part(const VaxIndex *ix, const VaxContent *c, const VaxPart *p, const uint8_t *steps, uint32_t *deep, char *err, size_t errlen) {
#define VAX_PART(...) return VAX_BAD("archive: content %llu: " __VA_ARGS__)
    const VaxContent *a = NULL, *b = NULL;
    if (!p->len) VAX_PART("a part without bytes", VU_U(c->id));
    if (p->kind != VAX_P_GROUP && p->kind != VAX_P_ZEROS) {           /* it names one or two others, with smaller ids: so there are no circles */
        if (p->a >= c->id || !(a = vax_content(ix, p->a))) VAX_PART("it needs content %llu, which is not there or comes later", VU_U(c->id), VU_U(p->a));
        if (steps[a - ix->content] + 1u > *deep) *deep = steps[a - ix->content] + 1u;
    }
    if (p->kind != VAX_P_GROUP && p->kind != VAX_P_CONTENT && p->off) VAX_PART("a part with an offset that means nothing", VU_U(c->id));
    switch (p->kind) {
    case VAX_P_GROUP: {
        if (p->b) VAX_PART("a part with a number that means nothing", VU_U(c->id));
        if (!(ix->have & VAX_GROUPS)) break;
        const VaxGroup *g = vax_group(ix, p->a);
        if (!g || p->off > g->raw || p->len > g->raw - p->off) VAX_PART("a part outside of group %llu", VU_U(c->id), VU_U(p->a));
        break;
    }
    case VAX_P_CONTENT:
        if (p->b || p->off > a->size || p->len > a->size - p->off) VAX_PART("a part outside of content %llu", VU_U(c->id), VU_U(p->a));
        break;
    case VAX_P_ZEROS:
        if (p->a || p->b) VAX_PART("zeros with a number that means nothing", VU_U(c->id));
        break;
    case VAX_P_DEFLATE:
        if (a->size / VAC_GROW_MOST > p->len) VAX_PART("a stream that grows more than %u times", VU_U(c->id), VAC_GROW_MOST);
        if (ix->have & VAX_HELPERS) { const VaxRecipe *r = vax_recipe(ix, p->b); if (!r || r->kind == VAX_R_LINES) VAX_PART("recipe %llu is not there or is another kind", VU_U(c->id), VU_U(p->b)); }
        break;
    case VAX_P_LEPTON:
        if (p->len > W5_LEPTON_MOST) VAX_PART("a JPEG that is too large", VU_U(c->id));
        if (p->b) VAX_PART("a JPEG with a number that means nothing", VU_U(c->id));
        break;
    case VAX_P_JPEG:
        if (p->b) VAX_PART("a JPEG with a number that means nothing", VU_U(c->id));
        break;
    case VAX_P_PATCH: case VAX_P_CHOICES:
        if (p->kind == VAX_P_CHOICES && a->size / VAC_GROW_MOST > p->len) VAX_PART("a stream that grows more than %u times", VU_U(c->id), VAC_GROW_MOST);
        if (p->b >= c->id || !(b = vax_content(ix, p->b))) VAX_PART("it needs content %llu, which is not there or comes later", VU_U(c->id), VU_U(p->b));
        if (steps[b - ix->content] + 1u > *deep) *deep = steps[b - ix->content] + 1u;
        break;
    case VAX_P_COLUMNS: {
        if (!(ix->have & VAX_HELPERS)) break;
        const VaxRecipe *r = vax_recipe(ix, p->b);
        if (!r || r->kind != VAX_R_LINES || r->n < 4) VAX_PART("recipe %llu is not there or is another kind", VU_U(c->id), VU_U(p->b));
        const uint32_t n = vax_g32(r->p);
        if (!n || n > VAX_COLUMNS_MOST || p->a + n > c->id) VAX_PART("a wrong number of columns", VU_U(c->id));
        const uint64_t at = (uint64_t)(a - ix->content);
        for (uint32_t k = 0; k < n; k++) {                            /* ids without a gap: the next ones in the array */
            if (at + k >= ix->ncontent || ix->content[at + k].id != p->a + k) VAX_PART("column %u is not there", VU_U(c->id), k);
            if (steps[at + k] + 1u > *deep) *deep = steps[at + k] + 1u;
        }
        break;
    }
    default: VAX_PART("a part of an unknown kind", VU_U(c->id));
    }
    return VU_OK;
#undef VAX_PART
}
static int vax_check_contents(const VaxIndex *ix, const VacLimits *l, char *err, size_t errlen) {
    int rc = vax_check_ids(ix->content, ix->ncontent, sizeof *ix->content, ix->next.content, "content", err, errlen);
    if (rc) return rc;
    uint8_t *steps = (uint8_t *)box_xcalloc((size_t)ix->ncontent);
    for (uint64_t k = 0; k < ix->ncontent && !rc; k++) {
        const VaxContent *c = &ix->content[k];
        uint64_t left = c->size;
        uint32_t deep = 1;
        if (c->size > l->file) rc = vu_fail(err, errlen, VU_E_LIMIT, "content %llu has %llu bytes: more than the limit for a file", VU_U(c->id), VU_U(c->size));
        else if (c->first > ix->npart || c->nparts > ix->npart - c->first) rc = VAX_BAD("archive: content %llu has parts that are not there", VU_U(c->id));
        for (uint32_t q = 0; q < c->nparts && !rc; q++) {
            const VaxPart *p = &ix->part[c->first + q];
            if (p->len > left) rc = VAX_BAD("archive: the parts of content %llu are longer than it is", VU_U(c->id));
            else { left -= p->len; rc = vax_check_part(ix, c, p, steps, &deep, err, errlen); }
        }
        if (!rc && left) rc = VAX_BAD("archive: the parts of content %llu are shorter than it is", VU_U(c->id));
        if (!rc && deep > VAC_STEPS_MOST) rc = VAX_BAD("archive: content %llu is more than %u steps deep", VU_U(c->id), VAC_STEPS_MOST);
        steps[k] = (uint8_t)deep;
    }
    free(steps);
    return rc;
}
int vax_check(const VaxIndex *ix, const VacLimits *limits, char *err, size_t errlen) {
    VU_ERR;
    if (!ix) return VAX_ARG("no index");
    const VacLimits l = vax_limits(limits);
    int rc = VU_OK;
    if (ix->have & VAX_HELPERS) rc = vax_check_helpers(ix, err, errlen);
    if (!rc && ix->have & VAX_GROUPS) rc = vax_check_groups(ix, err, errlen);
    if (!rc && ix->have & VAX_CONTENTS) rc = vax_check_contents(ix, &l, err, errlen);
    if (!rc && ix->have & VAX_NAMES) rc = vax_check_names(ix, &l, err, errlen);
    if (!rc && (ix->have & (VAX_NAMES | VAX_CONTENTS)) == (VAX_NAMES | VAX_CONTENTS)) {
        uint64_t total = 0;
        for (uint64_t k = 0; k < ix->nfile && !rc; k++) {             /* a file that is there ten times counts ten times: so much is written when all is taken out */
            const VaxFile *f = &ix->file[k];
            if (f->kind == VAC_SYMLINK) continue;
            const VaxContent *c = vax_content(ix, f->content);
            if (!c) rc = VAX_BAD("archive: a file in folder %llu needs content %llu, which is not there", VU_U(f->folder), VU_U(f->content));
            else if (f->kind == VAC_FILE && (c->size > l.total || total > l.total - c->size)) rc = vu_fail(err, errlen, VU_E_LIMIT, "all files together have more than %llu bytes, the limit", VU_U(l.total));
            else if (f->kind == VAC_FILE) total += c->size;
        }
    }
    return rc;
}

/* ================================================================ rows for the tables */

typedef struct { W5In in[VAX_COLS]; uint32_t n; uint64_t rows; uint8_t *num[VAX_COLS], *valid[VAX_COLS]; uint64_t *ends[VAX_COLS]; WJBuf text[VAX_COLS]; } VaxRows;

static void vax_rows_new(VaxRows *c, int table, uint64_t rows) {
    const VaxTab *t = &vax_tab[table];
    memset(c, 0, sizeof *c);
    c->n = vax_ncols(t); c->rows = rows;
    for (uint32_t k = 0; k < c->n; k++) {
        W5In *in = &c->in[k];
        in->name = (const uint8_t *)t->col[k].name; in->name_len = (uint32_t)strlen(t->col[k].name); in->rows = rows;
        if (t->col[k].k == 'b') { in->kind = W5I_FILES; in->arr.code = 0xE1; in->ends = c->ends[k] = (uint64_t *)box_xcalloc((size_t)rows * 8); in->bytes = (const uint8_t *)""; }      /* 0xE1: any bytes */
        else { in->kind = W5I_NUMBERS; in->nk = t->col[k].k; in->nw = 8; in->values = c->num[k] = (uint8_t *)box_xcalloc((size_t)rows * 8); }
        if (t->col[k].null) in->valid = c->valid[k] = (uint8_t *)box_xcalloc((size_t)rows);      /* 0: missing, until a value comes */
    }
}
static void vax_rows_free(VaxRows *c) { for (uint32_t k = 0; k < c->n; k++) { free(c->num[k]); free(c->valid[k]); free(c->ends[k]); free(c->text[k].p); } memset(c, 0, sizeof *c); }
static void vax_set_u(VaxRows *c, int k, uint64_t r, uint64_t v) { memcpy(c->num[k] + 8 * r, &v, 8); if (c->valid[k]) c->valid[k][r] = 1; }
static void vax_set_i(VaxRows *c, int k, uint64_t r, int64_t v) { memcpy(c->num[k] + 8 * r, &v, 8); if (c->valid[k]) c->valid[k][r] = 1; }
/* every row of a column of bytes once, in order. p NULL: missing where that is allowed, else empty */
static void vax_set_b(VaxRows *c, int k, uint64_t r, const void *p, uint64_t n) {
    if (p && n) wjb_put(&c->text[k], p, n);
    if (p && c->valid[k]) c->valid[k][r] = 1;
    c->ends[k][r] = c->text[k].n;
    if (c->text[k].p) c->in[k].bytes = c->text[k].p;
}
/* takes rows out (by number, as the table is before) and puts new ones in, as one change */
static int vax_write_rows(Vdb *d, int table, const uint64_t *no, uint64_t nno, VaxRows *c, char *err, size_t errlen) {
    W5Op op[2];
    uint32_t n = 0;
    memset(op, 0, sizeof op);
    if (nno) { op[n].op = W5OP_DELETE; op[n].rows = no; op[n++].nrows = nno; }
    if (c && c->rows) { op[n].op = W5OP_APPEND; op[n].in = c->in; op[n++].ncols = c->n; }
    return n ? vdb_change(d, vax_tab[table].name, op, n, err, errlen) : VU_OK;
}

static void vax_rows_head(VaxRows *c, uint64_t change, const VaxNext *n) {
    vax_rows_new(c, VAX_T_HEAD, 1);
    vax_set_u(c, VAX_HE_VERSION, 0, VAC_VERSION); vax_set_u(c, VAX_HE_CHANGE, 0, change);
    vax_set_u(c, VAX_HE_FOLDER, 0, n->folder); vax_set_u(c, VAX_HE_CONTENT, 0, n->content); vax_set_u(c, VAX_HE_GROUP, 0, n->group);
    vax_set_u(c, VAX_HE_RECIPE, 0, n->recipe); vax_set_u(c, VAX_HE_DICT, 0, n->dict);
}
static void vax_rows_folders(VaxRows *c, const VaxFolder *f, uint64_t n) {
    vax_rows_new(c, VAX_T_FOLDERS, n);
    for (uint64_t r = 0; r < n; r++, f++) {
        vax_set_u(c, VAX_FO_ID, r, f->id); vax_set_u(c, VAX_FO_PARENT, r, f->parent); vax_set_b(c, VAX_FO_NAME, r, f->name, strlen(f->name));
        vax_set_u(c, VAX_FO_MODE, r, f->mode); vax_set_i(c, VAX_FO_MTIME, r, f->mtime);
    }
}
static void vax_rows_files(VaxRows *c, const VaxFile *f, uint64_t n) {
    vax_rows_new(c, VAX_T_FILES, n);
    for (uint64_t r = 0; r < n; r++, f++) {
        vax_set_u(c, VAX_FI_FOLDER, r, f->folder); vax_set_b(c, VAX_FI_NAME, r, f->name, strlen(f->name)); vax_set_u(c, VAX_FI_KIND, r, (uint64_t)f->kind);
        vax_set_u(c, VAX_FI_CONTENT, r, f->content); vax_set_b(c, VAX_FI_TARGET, r, f->target, f->target ? strlen(f->target) : 0);
        vax_set_u(c, VAX_FI_MODE, r, f->mode); vax_set_i(c, VAX_FI_MTIME, r, f->mtime);
        if (f->uid >= 0) vax_set_i(c, VAX_FI_UID, r, f->uid);
        if (f->gid >= 0) vax_set_i(c, VAX_FI_GID, r, f->gid);
        vax_set_b(c, VAX_FI_XATTR, r, f->xattr, f->nxattr);
    }
}
static void vax_rows_contents(VaxRows *c, const VaxContent *x, uint64_t n) {
    vax_rows_new(c, VAX_T_CONTENTS, n);
    for (uint64_t r = 0; r < n; r++, x++) {
        vax_set_u(c, VAX_CO_ID, r, x->id); vax_set_u(c, VAX_CO_SIZE, r, x->size); vax_set_u(c, VAX_CO_CHECK, r, x->check); vax_set_u(c, VAX_CO_SHAPE, r, x->shape);
        vax_set_b(c, VAX_CO_SHA, r, x->sha256, 32);
    }
}
static void vax_rows_parts(VaxRows *c, const VaxContent *x, uint64_t n, const VaxPart *part) {
    uint64_t rows = 0, r = 0;
    for (uint64_t k = 0; k < n; k++) rows += x[k].nparts;
    vax_rows_new(c, VAX_T_PARTS, rows);
    for (uint64_t k = 0; k < n; k++) for (uint32_t q = 0; q < x[k].nparts; q++, r++) {
        const VaxPart *p = &part[x[k].first + q];
        vax_set_u(c, VAX_PA_CONTENT, r, x[k].id); vax_set_u(c, VAX_PA_POS, r, q); vax_set_u(c, VAX_PA_KIND, r, (uint64_t)p->kind);
        vax_set_u(c, VAX_PA_A, r, p->a); vax_set_u(c, VAX_PA_B, r, p->b); vax_set_u(c, VAX_PA_OFF, r, p->off); vax_set_u(c, VAX_PA_LEN, r, p->len);
    }
}
static void vax_rows_groups(VaxRows *c, const VaxGroup *g, uint64_t n) {
    vax_rows_new(c, VAX_T_GROUPS, n);
    for (uint64_t r = 0; r < n; r++, g++) {
        uint8_t *e = NULL;
        if (g->nentry) { e = (uint8_t *)box_xmalloc((size_t)g->nentry * 12); for (uint32_t k = 0; k < g->nentry; k++) { vax_p32(e + 12 * (size_t)k, g->entry[k].raw); vax_p32(e + 12 * (size_t)k + 4, g->entry[k].packed); vax_p32(e + 12 * (size_t)k + 8, g->entry[k].crc); } }
        vax_set_u(c, VAX_GR_ID, r, g->id); vax_set_u(c, VAX_GR_RAW, r, g->raw); vax_set_u(c, VAX_GR_PACKED, r, g->packed); vax_set_u(c, VAX_GR_DICT, r, g->dict);
        vax_set_b(c, VAX_GR_PROGRAM, r, g->program, g->nprogram); vax_set_u(c, VAX_GR_CRC, r, g->crc); vax_set_b(c, VAX_GR_ENTRIES, r, e, (uint64_t)g->nentry * 12);
        free(e);
    }
}
static void vax_rows_recipes(VaxRows *c, const VaxRecipe *x, uint64_t n) {
    vax_rows_new(c, VAX_T_RECIPES, n);
    for (uint64_t r = 0; r < n; r++, x++) { vax_set_u(c, VAX_RE_ID, r, x->id); vax_set_u(c, VAX_RE_KIND, r, (uint64_t)x->kind); vax_set_b(c, VAX_RE_DATA, r, x->p, x->n); }
}
static void vax_rows_dicts(VaxRows *c, const VaxDict *x, uint64_t n) {
    vax_rows_new(c, VAX_T_DICTS, n);
    for (uint64_t r = 0; r < n; r++, x++) { vax_set_u(c, VAX_DI_ID, r, x->id); vax_set_u(c, VAX_DI_KIND, r, (uint64_t)x->kind); vax_set_u(c, VAX_DI_RAW, r, x->raw); vax_set_b(c, VAX_DI_DATA, r, x->p, x->n); }
}

/* the tables, each with its columns. "archive" comes last: a file in which a crash left only some of them is no archive */
int vax_init(Vdb *d, char *err, size_t errlen) {
    VU_ERR;
    if (!d) return VAX_ARG("no database file is open");
    int rc = vdb_use(d, VAX_DB, err, errlen);
    if (rc == VU_E_NOTFOUND && !(rc = vdb_db_create(d, VAX_DB, NULL, err, errlen))) rc = vdb_use(d, VAX_DB, err, errlen);
    const VaxFolder root = {1, 0, "", 0755, 0};
    const VaxNext next = {2, 1, 1, 1, 1};
    for (int k = VAX_TABS - 1; k >= 0 && !rc; k--) {
        VaxRows c;
        if (k == VAX_T_FOLDERS) vax_rows_folders(&c, &root, 1);
        else if (k == VAX_T_HEAD) vax_rows_head(&c, 1, &next);
        else vax_rows_new(&c, k, 0);
        VdbTable t;
        memset(&t, 0, sizeof t);
        t.name = vax_tab[k].name; t.cols = c.in; t.ncols = c.n; t.storage = vax_tab[k].storage;
        t.block.form = VDB_SQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH;
        rc = vdb_create(d, &t, err, errlen);
        vax_rows_free(&c);
    }
    return rc;
}

/* ================================================================ the packed bytes */

int vax_bytes(Vdb *d, const VaxGroup *g, uint8_t *out, char *err, size_t errlen) {
    VU_ERR;
    if (!g || !out) return VAX_ARG("no group, or no room for it");
    int rc = vax_use(d, err, errlen);
    if (rc) return rc;
    char name[40];
    snprintf(name, sizeof name, "%s#%llu", vax_tab[VAX_T_DATA].name, VU_U(g->id));
    err[0] = 0;
    W5Many *s = vdb_table(d, name, err, errlen);
    if (!s) {
        rc = err[0] ? vu_classify(0, err) : VU_E_NOTFOUND;
        return rc == VU_E_NOTFOUND ? VAX_BAD("archive: the bytes of group %llu are not there", VU_U(g->id)) : rc;
    }
    const VaxCol *w = &vax_tab[VAX_T_DATA].col[VAX_DA_BYTES];
    const int64_t col = w5set_find_name(s, (const uint8_t *)w->name, (uint32_t)strlen(w->name));
    W5Val v;
    memset(&v, 0, sizeof v);
    if (col < 0 || w5set_rows(s) != 1) rc = VAX_BAD("archive: the table of group %llu is damaged", VU_U(g->id));
    else if (w5set_values(s, (uint32_t)col, 0, 1, &v, err, errlen)) rc = vu_classify(0, err);
    else if (v.kind != W5V_BYTES || v.rows != 1 || (v.valid && !v.valid[0]) || v.ends[0] != g->packed) rc = VAX_BAD("archive: group %llu does not have the size that the index says", VU_U(g->id));
    else if (crc32_of(v.bytes, g->packed) != g->crc) rc = VAX_BAD("archive: the bytes of group %llu are damaged", VU_U(g->id));
    else memcpy(out, v.bytes, g->packed);
    w5v_free(&v);
    w5set_close(s);
    return rc;
}

/* ================================================================ changes */

typedef struct { uint64_t *id, n; } VaxIds;                           /* sorted, none twice */
static void vax_ids_sort(VaxIds *s) {
    qsort(s->id, (size_t)s->n, 8, vax_cmp_id);
    uint64_t m = 0;
    for (uint64_t k = 0; k < s->n; k++) if (!m || s->id[m - 1] != s->id[k]) s->id[m++] = s->id[k];
    s->n = m;
}
static inline int vax_has(const VaxIds *s, uint64_t id) { return vax_seek(s->id, s->n, 8, id) != VAC_NONE; }
/* which rows of one table go: those named, and those that new ones replace. next: ids below it that are not there were given before, and are not given again */
static int vax_gone(const void *now, uint64_t nnow, const void *add, uint64_t nadd, size_t width, const uint64_t *no, uint64_t nno, int replace, uint64_t next, const char *what, VaxIds *o,
                    char *err, size_t errlen) {
    o->id = (uint64_t *)box_xmalloc((size_t)(nno + nadd) * 8); o->n = 0;
    for (uint64_t k = 0; k < nno; k++) {
        if (vax_seek(now, nnow, width, no[k]) == VAC_NONE) return VAX_ARG("%s %llu cannot go: it is not there", what, VU_U(no[k]));
        o->id[o->n++] = no[k];
    }
    for (uint64_t k = 0; k < nadd; k++) {
        const uint64_t id = vax_id_at(add, width, k);
        if (vax_seek(now, nnow, width, id) == VAC_NONE) { if (id < next) return VAX_ARG("a new %s has the id %llu, which was given before", what, VU_U(id)); }
        else if (!replace) return VAX_ARG("%s %llu is there already, and such a thing never changes", what, VU_U(id));
        else o->id[o->n++] = id;
    }
    vax_ids_sort(o);
    return VU_OK;
}
/* the numbers of the rows whose id (column 0) goes. every: each id has exactly one row */
static int vax_rows_of(Vdb *d, int table, const VaxIds *gone, int every, uint64_t **out, uint64_t *n, char *err, size_t errlen) {
    *out = NULL; *n = 0;
    if (!gone->n) return VU_OK;
    VaxRead r;
    int rc = vax_read_begin(d, table, 1, &r, err, errlen);
    if (rc) return rc;
    uint64_t *o = (uint64_t *)box_xmalloc((size_t)r.rows * 8);
    while ((rc = vax_read_next(&r, NULL, NULL, 0, err, errlen)) > 0) for (uint64_t i = 0; i < r.got; i++) if (vax_has(gone, vax_u(&r, 0, i))) o[(*n)++] = r.at + i;
    vax_read_end(&r);
    if (!rc && every && *n != gone->n) rc = VAX_BAD("archive: table '%s' is not as its index says", vax_tab[table].name);
    if (rc) { free(o); return rc; }
    *out = o;
    return VU_OK;
}
static int vax_rows_of_files(Vdb *d, const VaxFile *gone, uint64_t ngone, uint64_t **out, uint64_t *n, char *err, size_t errlen) {
    *out = NULL; *n = 0;
    if (!ngone) return VU_OK;
    VaxRead r;
    int rc = vax_read_begin(d, VAX_T_FILES, 1u << VAX_FI_FOLDER | 1u << VAX_FI_NAME, &r, err, errlen);
    if (rc) return rc;
    const VaxIndex g = {.file = (VaxFile *)(uintptr_t)gone, .nfile = ngone};      /* only searched */
    uint64_t *o = (uint64_t *)box_xmalloc((size_t)ngone * 8);
    while ((rc = vax_read_next(&r, NULL, NULL, 0, err, errlen)) > 0) {
        for (uint64_t i = 0; i < r.got; i++) {
            uint64_t len;
            const uint8_t *p = vax_raw(&r, VAX_FI_NAME, i, &len);
            if (vax_file_in(&g, vax_u(&r, VAX_FI_FOLDER, i), (const char *)p, len) == VAC_NONE) continue;
            if (*n == ngone) { rc = VAX_BAD("archive: a name is there twice"); break; }
            o[(*n)++] = r.at + i;
        }
        if (rc < 0) break;
    }
    vax_read_end(&r);
    if (!rc && *n != ngone) rc = VAX_BAD("archive: table 'files' is not as its index says");
    if (rc) { free(o); return rc; }
    *out = o;
    return VU_OK;
}

static const uint8_t *vax_dup(VaxIndex *t, const void *p, uint64_t n) { uint8_t *q; if (!p) return NULL; q = (uint8_t *)vax_keep(t, n + 1); if (n) memcpy(q, p, (size_t)n); q[n] = 0; return q; }
static const char *vax_dups(VaxIndex *t, const char *p) { return p ? (const char *)vax_dup(t, p, strlen(p)) : NULL; }

/* the rows of a table that stay, then the new ones: t.f. Those from `from` on are new */
#define VAX_JOIN(T, f, nf, gone, from) \
    do { \
        t->f = (T *)box_xmalloc((size_t)(now->nf + c->add.nf) * sizeof(T)); \
        for (uint64_t k = 0; k < now->nf; k++) if (!vax_has(gone, now->f[k].id)) t->f[t->nf++] = now->f[k]; \
        from = t->nf; \
        for (uint64_t k = 0; k < c->add.nf; k++) t->f[t->nf++] = c->add.f[k]; \
    } while (0)
typedef struct { VaxIds folder, content, group, recipe, dict; VaxFile *file; uint64_t nfile; } VaxGone;
static void vax_gone_free(VaxGone *g) { free(g->folder.id); free(g->content.id); free(g->group.id); free(g->recipe.id); free(g->dict.id); free(g->file); }

#define VAX_NEXT(f, nf) do { if (c->add.next.f > t->next.f) t->next.f = c->add.next.f; for (uint64_t k = 0; k < c->add.nf; k++) if (c->add.f[k].id >= t->next.f) t->next.f = c->add.f[k].id + 1; } while (0)
/* the index as it will be: arrays of its own, texts of `now` and copies of the new ones in its own memory */
static int vax_then(const VaxIndex *now, const VaxChange *c, VaxGone *g, VaxIndex *t, char *err, size_t errlen) {
    int rc = vax_gone(now->folder, now->nfolder, c->add.folder, c->add.nfolder, sizeof(VaxFolder), c->no_folder, c->nno_folder, 1, now->next.folder, "folder", &g->folder, err, errlen);
    if (!rc) rc = vax_gone(now->content, now->ncontent, c->add.content, c->add.ncontent, sizeof(VaxContent), c->no_content, c->nno_content, 1, now->next.content, "content", &g->content, err, errlen);
    if (!rc) rc = vax_gone(now->group, now->ngroup, c->add.group, c->add.ngroup, sizeof(VaxGroup), c->no_group, c->nno_group, 0, now->next.group, "group", &g->group, err, errlen);
    if (!rc) rc = vax_gone(now->recipe, now->nrecipe, c->add.recipe, c->add.nrecipe, sizeof(VaxRecipe), c->no_recipe, c->nno_recipe, 0, now->next.recipe, "recipe", &g->recipe, err, errlen);
    if (!rc) rc = vax_gone(now->dict, now->ndict, c->add.dict, c->add.ndict, sizeof(VaxDict), c->no_dict, c->nno_dict, 0, now->next.dict, "dictionary", &g->dict, err, errlen);
    if (rc) return rc;

    /* files have no id: folder and name */
    g->file = (VaxFile *)box_xmalloc((size_t)(c->nno_file + c->add.nfile) * sizeof *g->file);
    for (uint64_t k = 0; k < c->nno_file; k++) {
        if (vax_file_in(now, c->no_file[k].folder, c->no_file[k].name, strlen(c->no_file[k].name)) == VAC_NONE) return VAX_ARG("'%s' in folder %llu cannot go: it is not there", c->no_file[k].name, VU_U(c->no_file[k].folder));
        g->file[g->nfile++] = c->no_file[k];
    }
    for (uint64_t k = 0; k < c->add.nfile; k++) if (vax_file_in(now, c->add.file[k].folder, c->add.file[k].name, strlen(c->add.file[k].name)) != VAC_NONE) g->file[g->nfile++] = c->add.file[k];
    vax_sort_files(g->file, g->nfile);
    uint64_t m = 0;
    for (uint64_t k = 0; k < g->nfile; k++) if (!m || vax_cmp_file(&g->file[m - 1], &g->file[k])) g->file[m++] = g->file[k];
    g->nfile = m;

    uint64_t a;
    t->have = VAX_ALL; t->change = now->change + 1; t->next = now->next;
    VAX_NEXT(folder, nfolder); VAX_NEXT(content, ncontent); VAX_NEXT(group, ngroup); VAX_NEXT(recipe, nrecipe); VAX_NEXT(dict, ndict);
    VAX_JOIN(VaxFolder, folder, nfolder, &g->folder, a);
    for (uint64_t k = a; k < t->nfolder; k++) t->folder[k].name = vax_dups(t, t->folder[k].name);
    VAX_JOIN(VaxGroup, group, ngroup, &g->group, a);
    for (uint64_t k = a; k < t->ngroup; k++) {
        VaxGroup *x = &t->group[k];
        x->program = vax_dup(t, x->program ? (const void *)x->program : "", x->nprogram);
        if (x->nentry) { VaxEntry *e = (VaxEntry *)vax_keep(t, (uint64_t)x->nentry * sizeof *e); memcpy(e, x->entry, (size_t)x->nentry * sizeof *e); x->entry = e; }
    }
    VAX_JOIN(VaxRecipe, recipe, nrecipe, &g->recipe, a);
    for (uint64_t k = a; k < t->nrecipe; k++) t->recipe[k].p = vax_dup(t, t->recipe[k].p, t->recipe[k].n);
    VAX_JOIN(VaxDict, dict, ndict, &g->dict, a);
    for (uint64_t k = a; k < t->ndict; k++) t->dict[k].p = vax_dup(t, t->dict[k].p, t->dict[k].n);

    t->file = (VaxFile *)box_xmalloc((size_t)(now->nfile + c->add.nfile) * sizeof *t->file);
    for (uint64_t k = 0, q = 0; k < now->nfile; k++) {                /* both are sorted */
        while (q < g->nfile && vax_cmp_file(&g->file[q], &now->file[k]) < 0) q++;
        if (q == g->nfile || vax_cmp_file(&g->file[q], &now->file[k])) t->file[t->nfile++] = now->file[k];
    }
    for (uint64_t k = 0; k < c->add.nfile; k++) {
        VaxFile *f = &t->file[t->nfile++];
        *f = c->add.file[k];
        f->name = vax_dups(t, f->name); f->target = vax_dups(t, f->target); f->xattr = vax_dup(t, f->xattr, f->nxattr);
    }

    /* contents, and their parts in the same order. New ones are marked in `first` until the parts are copied */
    const uint64_t mark = 1ull << 63;
    VAX_JOIN(VaxContent, content, ncontent, &g->content, a);
    uint64_t parts = 0;
    for (uint64_t k = a; k < t->ncontent; k++) {
        VaxContent *x = &t->content[k];
        if (x->first > c->add.npart || x->nparts > c->add.npart - x->first) return VAX_ARG("content %llu has parts that are not given", VU_U(x->id));
        x->first |= mark;
        x->sha256 = vax_dup(t, x->sha256, 32);
    }
    vax_sort_ids(t->folder, t->nfolder, sizeof *t->folder); vax_sort_ids(t->content, t->ncontent, sizeof *t->content); vax_sort_ids(t->group, t->ngroup, sizeof *t->group);
    vax_sort_ids(t->recipe, t->nrecipe, sizeof *t->recipe); vax_sort_ids(t->dict, t->ndict, sizeof *t->dict); vax_sort_files(t->file, t->nfile);
    for (uint64_t k = 0; k < t->ncontent; k++) parts += t->content[k].nparts;
    t->part = (VaxPart *)box_xmalloc((size_t)parts * sizeof *t->part);
    for (uint64_t k = 0; k < t->ncontent; k++) {
        VaxContent *x = &t->content[k];
        const VaxPart *p = x->first & mark ? c->add.part : now->part;
        if (x->nparts) memcpy(t->part + t->npart, p + (x->first & ~mark), (size_t)x->nparts * sizeof *p);
        x->first = t->npart;
        t->npart += x->nparts;
    }
    vax_hold(t)->by_name = vax_by_name(t);
    return VU_OK;
}

/* the rows that go and those that come, table by table. A transaction is open */
static int vax_write_all(Vdb *d, const VaxIndex *t, const VaxChange *c, const VaxGone *g, char *err, size_t errlen) {
    uint64_t *no, n;
    VaxRows w;
    int rc = VU_OK;
#define VAX_PUT(table, rows_of, make) \
    if (!rc && !(rc = rows_of)) { make; rc = vax_write_rows(d, table, no, n, &w, err, errlen); vax_rows_free(&w); free(no); }
    VAX_PUT(VAX_T_FOLDERS, vax_rows_of(d, VAX_T_FOLDERS, &g->folder, 1, &no, &n, err, errlen), vax_rows_folders(&w, c->add.folder, c->add.nfolder))
    VAX_PUT(VAX_T_FILES, vax_rows_of_files(d, g->file, g->nfile, &no, &n, err, errlen), vax_rows_files(&w, c->add.file, c->add.nfile))
    VAX_PUT(VAX_T_CONTENTS, vax_rows_of(d, VAX_T_CONTENTS, &g->content, 1, &no, &n, err, errlen), vax_rows_contents(&w, c->add.content, c->add.ncontent))
    VAX_PUT(VAX_T_PARTS, vax_rows_of(d, VAX_T_PARTS, &g->content, 0, &no, &n, err, errlen), vax_rows_parts(&w, c->add.content, c->add.ncontent, c->add.part))
    VAX_PUT(VAX_T_GROUPS, vax_rows_of(d, VAX_T_GROUPS, &g->group, 1, &no, &n, err, errlen), vax_rows_groups(&w, c->add.group, c->add.ngroup))
    VAX_PUT(VAX_T_RECIPES, vax_rows_of(d, VAX_T_RECIPES, &g->recipe, 1, &no, &n, err, errlen), vax_rows_recipes(&w, c->add.recipe, c->add.nrecipe))
    VAX_PUT(VAX_T_DICTS, vax_rows_of(d, VAX_T_DICTS, &g->dict, 1, &no, &n, err, errlen), vax_rows_dicts(&w, c->add.dict, c->add.ndict))
#undef VAX_PUT
    for (uint64_t k = 0; k < c->add.ngroup && !rc; k++) {             /* one by one: each goes into a table of its own */
        vax_rows_new(&w, VAX_T_DATA, 1);
        vax_set_i(&w, VAX_DA_GROUP, 0, (int64_t)c->add.group[k].id);
        w.ends[VAX_DA_BYTES][0] = c->add.group[k].packed;             /* not copied here: vdb_change does that */
        w.in[VAX_DA_BYTES].bytes = c->bytes[k];
        rc = vax_write_rows(d, VAX_T_DATA, NULL, 0, &w, err, errlen);
        vax_rows_free(&w);
    }
    if (!rc) {                                                        /* the row that every commit changes */
        static const uint64_t row = 0;
        vax_rows_head(&w, t->change, &t->next);
        W5Op op;
        memset(&op, 0, sizeof op);
        op.op = W5OP_UPDATE; op.rows = &row; op.nrows = 1; op.in = w.in; op.ncols = w.n;
        rc = vdb_change(d, vax_tab[VAX_T_HEAD].name, &op, 1, err, errlen);
        vax_rows_free(&w);
    }
    return rc;
}
int vax_commit(Vdb *d, VaxIndex *now, const VaxChange *c, char *err, size_t errlen) {
    VU_ERR;
    static const VacLimits none = {VAC_NONE, VAC_NONE, VAC_NONE, VAC_NONE};      /* limits are for reading what others made */
    if (!now || !c || (now->have & VAX_ALL) != VAX_ALL) return VAX_ARG("a change needs the whole index");
    if (c->add.ngroup && !c->bytes) return VAX_ARG("new groups without their bytes");
    for (uint64_t k = 0; k < c->add.ngroup; k++) {                    /* the last look before they are written */
        const VaxGroup *g = &c->add.group[k];
        if (!c->bytes[k] || crc32_of(c->bytes[k], g->packed) != g->crc) return VAX_ARG("the bytes of the new group %llu do not have its checksum", VU_U(g->id));
    }
    int rc = vax_use(d, err, errlen);
    if (rc) return rc;
    if (d->in) return VAX_ARG("a transaction is open already");
    VaxIndex t;
    VaxGone g;
    VaxHead h;
    memset(&t, 0, sizeof t); memset(&g, 0, sizeof g);
    rc = vax_then(now, c, &g, &t, err, errlen);                       /* all of this before the lock */
    if (!rc && (rc = vax_check(&t, &none, err, errlen)) == VU_E_CORRUPT) rc = VU_E_ARG;      /* not the file is wrong but the change */
    if (!rc && !(rc = vdb_begin(d, 1, err, errlen))) {
        rc = vax_head(d, &h, err, errlen);
        if (!rc && h.change != now->change) rc = vu_fail(err, errlen, VU_E_CONFLICT, "the archive was changed since its index was read");
        if (!rc) rc = vax_write_all(d, &t, c, &g, err, errlen);
        if (!rc) rc = vdb_commit(d, err, errlen);
        if (d->in) vdb_rollback(d, NULL, NULL, 0);                    /* what failed leaves nothing behind; err still says why */
    }
    vax_gone_free(&g);
    if (rc) { vax_free(&t); return rc; }
    vax_arrays_free(now);
    void *hold = now->hold;                                           /* the rows that stay still point into it */
    VaxIndex moved = t;
    moved.hold = hold;
    vax_hold_move(&moved, &t);
    *now = moved;
    return VU_OK;
}

int vax_drop(Vdb *d, const VaxIndex *now, char *err, size_t errlen) {
    VU_ERR;
    if (!now || !(now->have & VAX_GROUPS)) return VAX_ARG("the groups were not read");
    int rc = vax_use(d, err, errlen);
    if (rc) return rc;
    if (d->in) return VAX_ARG("tables cannot be dropped inside a transaction");
    const char *table = vax_tab[VAX_T_DATA].name;
    const size_t n = strlen(table);
    WJBuf o = {0};
    if ((rc = vdb_parts(d, table, &o, err, errlen))) { free(o.p); return rc < 0 ? rc : VU_E_OTHER; }
    WJDoc j;
    wj_init(&j);
    const int64_t x = wj_parse(&j, o.p, o.n);
    if (x < 0 || j.node[x].t != WJ_ARR) rc = vu_fail(err, errlen, VU_E_OTHER, "the list of the groups cannot be read");
    uint64_t at = (uint64_t)x + 1;
    for (uint32_t k = 0; !rc && k < j.node[x].n; k++, at = wj_next(&j, at)) {
        const int64_t q = ov_get(&j, (int64_t)at, "name");
        char name[64];
        if (q < 0 || j.node[q].t != WJ_STR || j.node[q].v.s.b >= sizeof name || j.node[q].v.s.b < n + 2) continue;
        memcpy(name, j.text + j.node[q].v.s.a, (size_t)j.node[q].v.s.b);
        name[j.node[q].v.s.b] = 0;
        if (memcmp(name, table, n) || name[n] != '#') continue;
        uint64_t id = 0;
        int ok = 1;
        for (const char *p = name + n + 1; *p && ok; p++) { ok = *p >= '0' && *p <= '9' && id < VAX_ID_MOST; id = 10 * id + (uint64_t)(*p - '0'); }
        /* an id from next on is that of a writer who came after `now` was read: its group is alive. One below it that the index does not name never comes back */
        if (!ok || !id || id >= now->next.group || vax_group(now, id)) continue;
        rc = vdb_drop(d, name, err, errlen);
        if (rc == VU_E_NOTFOUND) { rc = VU_OK; err[0] = 0; }          /* somebody else was faster */
    }
    wj_free(&j);
    free(o.p);
    return rc;
}
#endif
