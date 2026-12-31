/* utils/partitions/sets.c: sets of partition files for everybody: one command as JSON, one answer as JSON. The task "partitions", the program ("vcol partitions") and all packages come here;
 * what a command may hold is written in sets.h. Part of vcol.c, which includes it behind porting/tools/logs/logs.c (lp_). The set itself: partitions.c */

#include "sets.h"

#define VPQ_NAMES " do path table from from_table from_database sheet rows columns column_sets split start count ids to level limit_rows limit_bytes ecc file depth folders database safe replace files where match sort "
#define VPQ_SPLIT " by rows sizes files seed column unit most "
enum { VPQ_WINDOW = 1 << 18 };                                       /* rows that are in memory at once when a table is written to a file */

typedef struct { LpOpt *o; char *err; size_t errlen; VptSet *s; WJBuf *out; } Vpq;

static void vpq_n(WJBuf *b, const char *key, uint64_t v) { char t[80]; snprintf(t, sizeof t, ",\"%s\":%llu", key, (unsigned long long)v); vu_s(b, t); }
static uint64_t vpq_num(Vpq *p, const char *key, uint64_t none) { return (uint64_t)lp_in(p->o, p->o->x, key, (int64_t)none, 0, INT64_MAX); }
static int vpq_text(const VptSet *s, uint64_t off, uint32_t len, WJBuf *b) { const uint8_t *t = NULL; if (plk_text(s->p, off, len, &t)) return -1; wj_quote(t, len, 0, b); return 0; }

/* ---------------------------------------------------------------- rows that come in */

static int vpq_from(Vpq *p, VuBatch *b) {                            /* from: a file; or rows: [{..}, ..] */
    const char *from = lp_text(p->o, "from"), *tab = lp_text(p->o, "from_table"), *db = lp_text(p->o, "from_database"), *sheet = lp_text(p->o, "sheet");
    const int64_t x = ov_get(&p->o->d, p->o->x, "rows");
    if (p->o->rc) return p->o->rc;
    const int given = x >= 0 && p->o->d.node[x].t != WJ_NULL;
    if (given == (from != NULL)) return lp_bad(p->o, "rows", "given, or 'from' (one of them)");
    int r = 0;
    if (given) {
        const WJNode *l = &p->o->d.node[x]; WJBuf t = {0};
        if (l->t != WJ_ARR || !l->n) return lp_bad(p->o, "rows", "a list with something in it");
        uint64_t at = (uint64_t)x + 1;
        for (uint32_t k = 0; k < l->n; k++, at = wj_next(&p->o->d, at)) { if (p->o->d.node[at].t != WJ_OBJ) { free(t.p); return lp_bad(p->o, "rows", "a list of objects"); } wj_dump(&p->o->d, at, 0, &t); vu_s(&t, "\n"); }
        r = jsonl_rows("rows", t.p, t.n, &b->in, &b->n, &b->keep, p->err, p->errlen);
        free(t.p);
    } else {
        const char *dot = strrchr(from, '.');
        if (!tab && dot && (!v9_strcasecmp(dot, ".xlsx") || !v9_strcasecmp(dot, ".xlsm"))) { W5XlsxRead how; memset(&how, 0, sizeof how); how.sheet = sheet; r = w5_read_xlsx(from, &how, &b->in, &b->n, &b->keep, p->err, p->errlen); }
        else if (!tab && dot && !v9_strcasecmp(dot, ".csv")) r = w5_read_csv(from, &b->in, &b->n, &b->keep, p->err, p->errlen);
        else if (!tab && dot && !v9_strcasecmp(dot, ".jsonl")) r = w5_read_jsonl(from, &b->in, &b->n, &b->keep, p->err, p->errlen);
        else {                                                       /* a table of Vcol: every type as it is */
            char *at = tab ? vdb_address(from, db, tab) : v9_strdup(from);
            if (!at) return vu_fail(p->err, p->errlen, VU_E_ARG, "'%.200s' is no table", tab);
            W5Many *m = w5set_open(at, 2, p->err, p->errlen);
            free(at);
            if (!m) return vu_classify(0, p->err);
            b->n = w5set_ncols(m); b->in = (W5In *)edit_kept(&b->keep, edit_xcalloc((b->n + 1ull) * sizeof *b->in));
            for (uint32_t k = 0; k < b->n && !r; k++) r = w5_column_in(m, k, &b->in[k], &b->keep, p->err, p->errlen);
            w5set_close(m);
        }
    }
    if (r < 0) return vu_classify(0, p->err);
    b->rows = b->n ? b->in[0].rows : 0;
    return b->rows ? VU_OK : vu_fail(p->err, p->errlen, VU_E_DATA, "there are no rows in it");
}
/* any file that holds rows of a column set; NULL: none does. db, table: as in its tile */
static VptH *vpq_home(Vpq *p, uint32_t set) {
    uint64_t nt; const PlkTile *t = vpt_trows(p->s, &nt); VptH *h = NULL; char e[300];
    for (uint64_t k = 0; k < nt; k++) if (t[k].set == set && t[k].rows && t[k].file < p->s->nf && !vpt_handle(p->s, t[k].file, t[k].db, t[k].table, &h, e, sizeof e)) return h;
    return NULL;
}
/* texts and numbers of JSON, CSV and Excel take the types that the table has */
static int vpq_fit(Vpq *p, const PlkTable *t, VuBatch *b) {
    VuSchema q; int rc = VU_OK; memset(&q, 0, sizeof q);
    q.f = (VuField *)edit_xcalloc((b->n + 1ull) * sizeof *q.f);
    VuSchema *own = (VuSchema *)edit_xcalloc((t->sets + 1ull) * sizeof *own);
    for (uint32_t k = 0; k < t->sets && !rc; k++) {
        VptH *h = vpq_home(p, t->first_set + k);
        if (!h || (rc = vu_schema_read(h->addr, &own[k], p->err, p->errlen))) continue;
        for (uint32_t c = 0; c < own[k].n; c++) for (uint32_t z = 0; z < b->n && q.n < b->n; z++) if (b->in[z].name_len == own[k].f[c].name_len && !memcmp(b->in[z].name, own[k].f[c].name, own[k].f[c].name_len)) { q.f[q.n] = own[k].f[c]; q.f[q.n++].nullable = 1; break; }
    }
    if (!rc && q.n == b->n) rc = vu_coerce(b, &q, 1, VU_BAD_FAIL, NULL, NULL, p->err, p->errlen);      /* else a name is wrong, and the change itself says which */
    for (uint32_t k = 0; k < t->sets; k++) vu_schema_free(&own[k]);
    free(own); free(q.f);
    return rc;
}

/* ---------------------------------------------------------------- how a new table is cut */

/* by "value" and "hash": the file of every row from what stands in one column */
static int vpq_owner(Vpq *p, const VuBatch *b, const char *column, const char *unit, int hash, uint32_t *files, uint64_t most, uint32_t **owner) {
    const W5In *c = NULL;
    for (uint32_t k = 0; k < b->n; k++) if (b->in[k].name_len == strlen(column) && !memcmp(b->in[k].name, column, b->in[k].name_len)) c = &b->in[k];
    if (!c) return vu_fail(p->err, p->errlen, VU_E_NOTFOUND, "split: there is no column '%.100s'", column);
    size_t cut = 0;
    if (unit) {
        cut = !strcmp(unit, "year") ? 4 : !strcmp(unit, "month") ? 7 : !strcmp(unit, "day") ? 10 : 0;
        if (!cut) return vu_fail(p->err, p->errlen, VU_E_ARG, "split: 'unit' is year, month or day");
        if (c->kind != W5I_DATETIME) return vu_fail(p->err, p->errlen, VU_E_ARG, "split: column '%.100s' has no dates, so it has no '%s'", column, unit);
    }
    uint32_t *o = (uint32_t *)edit_xmalloc((size_t)b->rows * 4 + 4); W5Map m; WJBuf t = {0}; int rc = VU_OK; uint32_t n = 0; w5map_init(&m);
    for (uint64_t r = 0; r < b->rows && !rc; r++) {
        t.n = 0;
        if (vu_null(c, r)) vu_s(&t, "null"); else if (vu_cell_json(c, r, &t)) { rc = vu_fail(p->err, p->errlen, VU_E_UNSUPPORTED, "split: rows cannot be told apart by the values of '%.100s'", column); break; }
        if (cut && t.n > cut + 1 && *t.p == '"') t.n = cut + 1;
        if (hash) { uint64_t h = 0xcbf29ce484222325ull; for (uint64_t k = 0; k < t.n; k++) h = (h ^ t.p[k]) * 0x100000001b3ull; o[r] = (uint32_t)((h ^ h >> 32) % *files); continue; }
        int add; const uint64_t at = w5map_put(&m, t.p, t.n, &add);
        if (add && ++n > most) rc = vu_fail(p->err, p->errlen, VU_E_LIMIT, "split: '%.100s' has more than %llu different values. Take a unit, by \"hash\", or a larger \"most\"", column, (unsigned long long)most);
        o[r] = (uint32_t)at;
    }
    if (!rc && !hash) *files = n;
    if (!rc && hash) {                                               /* a file without rows cannot be: the numbers that are used move together */
        uint32_t *to = (uint32_t *)edit_xcalloc((size_t)*files * 4 + 4), k = 0;
        for (uint64_t r = 0; r < b->rows; r++) to[o[r]] = 1;
        for (uint32_t f = 0; f < *files; f++) if (to[f]) to[f] = k++;
        for (uint64_t r = 0; r < b->rows; r++) o[r] = to[o[r]];
        *files = k; free(to);
    }
    w5map_free(&m); free(t.p);
    if (rc) free(o); else *owner = o;
    return rc;
}
typedef struct { VptCut c; uint64_t *sizes; uint32_t *owner, *set_of; } VpqCut;
static void vpq_cut_free(VpqCut *c) { free(c->sizes); free(c->owner); free(c->set_of); }
static int vpq_cut(Vpq *p, const VuBatch *b, VpqCut *q) {
    LpOpt *o = p->o; memset(q, 0, sizeof *q); q->c.cut = -1; q->c.db = lp_flag(o, "database");
    const int64_t s = ov_get(&o->d, o->x, "split"), cs = ov_get(&o->d, o->x, "column_sets");
    if (s >= 0 && o->d.node[s].t != WJ_NULL) {
        if (o->d.node[s].t != WJ_OBJ) return lp_bad(o, "split", "an object: {\"by\": ..}");
        if (lp_known(o, s, VPQ_SPLIT)) return o->rc;
        const WJNode *w = lp_get(o, s, "by"), *cn = lp_get(o, s, "column"), *un = lp_get(o, s, "unit"); const char *by = w ? lp_node_text(o, w, "by") : "rows", *col = cn ? lp_node_text(o, cn, "column") : NULL, *unit = un ? lp_node_text(o, un, "unit") : NULL;
        const uint32_t files = (uint32_t)lp_in(o, s, "files", 0, 1, 1 << 20);
        if (o->rc) return o->rc;
        if (!strcmp(by, "rows")) { q->c.rows = VPT_ROWS_EVEN; q->c.rows_per_file = (uint64_t)lp_in(o, s, "rows", 0, 1, INT64_MAX); if (files && !q->c.rows_per_file) q->c.rows_per_file = (b->rows + files - 1) / files; }
        else if (!strcmp(by, "sizes")) {
            const int64_t z = ov_get(&o->d, s, "sizes"); uint64_t at = (uint64_t)z + 1;
            if (z < 0 || o->d.node[z].t != WJ_ARR || !o->d.node[z].n) return lp_bad(o, "sizes", "a list of numbers of rows");
            q->c.rows = VPT_ROWS_SIZES; q->c.nsizes = o->d.node[z].n; q->sizes = (uint64_t *)edit_xcalloc((q->c.nsizes + 1ull) * 8); q->c.sizes = q->sizes;
            for (uint32_t k = 0; k < q->c.nsizes; k++, at = wj_next(&o->d, at)) { if (o->d.node[at].t != WJ_INT || o->d.node[at].v.i < 1) return lp_bad(o, "sizes", "a list of numbers of rows"); q->sizes[k] = (uint64_t)o->d.node[at].v.i; }
        } else if (!strcmp(by, "shuffle")) { q->c.rows = VPT_ROWS_SHUFFLED; q->c.files = files; q->c.seed = (uint64_t)lp_in(o, s, "seed", 0, 0, INT64_MAX); if (!files) return lp_bad(o, "files", "given: how many files"); }
        else if (!strcmp(by, "value") || !strcmp(by, "hash")) {
            const int hash = *by == 'h'; uint32_t n = files;
            if (!col) return lp_bad(o, "column", "given: the column that decides");
            if (hash && !files) return lp_bad(o, "files", "given: how many files");
            const int rc = vpq_owner(p, b, col, unit, hash, &n, (uint64_t)lp_in(o, s, "most", 1000, 1, 1 << 20), &q->owner);
            if (rc || o->rc) return rc ? rc : o->rc;
            q->c.rows = VPT_ROWS_MAP; q->c.files = n; q->c.owner = q->owner;
        } else return lp_bad(o, "by", "rows, sizes, shuffle, value or hash");
        if (o->rc) return o->rc;
    } else q->c.rows = VPT_ROWS_EVEN;
    if (cs >= 0 && o->d.node[cs].t != WJ_NULL) {                     /* [["id", "name"], ["photo"]]: columns that nobody names come together in one more */
        const WJNode *l = &o->d.node[cs]; uint64_t at = (uint64_t)cs + 1;
        if (l->t != WJ_ARR || !l->n) return lp_bad(o, "column_sets", "a list of lists of columns");
        q->set_of = (uint32_t *)edit_xmalloc((b->n + 1ull) * 4); for (uint32_t k = 0; k < b->n; k++) q->set_of[k] = UINT32_MAX;
        for (uint32_t k = 0; k < l->n; k++) {
            const uint64_t end = wj_next(&o->d, at);
            if (o->d.node[at].t != WJ_ARR || !o->d.node[at].n) return lp_bad(o, "column_sets", "a list of lists of columns");
            for (uint64_t z = at + 1; z < end; z = wj_next(&o->d, z)) {
                const char *nm = lp_node_text(o, &o->d.node[z], "column_sets"); uint32_t c = 0; if (!nm) return o->rc;
                while (c < b->n && (b->in[c].name_len != strlen(nm) || memcmp(b->in[c].name, nm, b->in[c].name_len))) c++;
                if (c == b->n) return vu_fail(p->err, p->errlen, VU_E_NOTFOUND, "column_sets: there is no column '%.100s'", nm);
                if (q->set_of[c] != UINT32_MAX) return vu_fail(p->err, p->errlen, VU_E_ARG, "column_sets: '%.100s' is there twice", nm);
                q->set_of[c] = k;
            }
            at = end;
        }
        q->c.nsets = l->n; int more = 0;
        for (uint32_t k = 0; k < b->n; k++) if (q->set_of[k] == UINT32_MAX) { q->set_of[k] = l->n; more = 1; }
        q->c.nsets += (uint32_t)more; q->c.set_of = q->set_of;
    }
    return VU_OK;
}

/* ---------------------------------------------------------------- rows that go out */

typedef struct { uint32_t file, db, table; uint64_t pos, at; } VpqAt;
static int vpq_at_cmp(const void *x, const void *y) {
    const VpqAt *a = (const VpqAt *)x, *b = (const VpqAt *)y;
    return a->file != b->file ? (a->file < b->file ? -1 : 1) : a->db != b->db ? (a->db < b->db ? -1 : 1) : a->table != b->table ? (a->table < b->table ? -1 : 1) : a->pos < b->pos ? -1 : a->pos > b->pos;
}
/* the rows with these ids as columns, in the order of the ids and with their exact types. Deleted ones are left out: ids and *n become those that are there. col: rows of 'columns' of the lookup file */
static int vpq_take(Vpq *p, const PlkTable *t, const uint64_t *col, uint32_t nc, uint64_t *ids, uint64_t *n, VuBatch *b) {
    uint64_t nr, m = *n; const PlkColumn *c = (const PlkColumn *)plk_rows(p->s->p, PLK_SEC_COLUMNS, &nr); int rc = VU_OK, first = 1;
    memset(b, 0, sizeof *b); b->n = nc; b->in = (W5In *)edit_kept(&b->keep, edit_xcalloc((nc + 1ull) * sizeof *b->in));
    PlkAt *w = (PlkAt *)edit_xmalloc((size_t)m * sizeof *w + 8); uint64_t *pos = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8), *back = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8), *local = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
    VpqAt *a = (VpqAt *)edit_xmalloc((size_t)m * sizeof *a + 8); uint8_t *did = (uint8_t *)edit_xcalloc(nc + 1ull); uint32_t *which = (uint32_t *)edit_xmalloc((nc + 1ull) * 4), *in = (uint32_t *)edit_xmalloc((nc + 1ull) * 4);
    for (uint32_t k0 = 0; k0 < nc && !rc; k0++) {                    /* one column set after the other */
        if (did[k0]) continue;
        uint32_t nw = 0; for (uint32_t k = k0; k < nc; k++) if (c[col[k]].set == c[col[k0]].set) { did[k] = 1; which[nw++] = k; }
        if ((rc = vpt_locate(p->s, t->id, c[col[k0]].id, ids, m, w, pos, p->err, p->errlen))) break;
        uint64_t live = 0;
        for (uint64_t k = 0; k < m; k++) if (pos[k] != PLK_NONE64) { if (first) ids[live] = ids[k]; a[live] = (VpqAt){(uint32_t)w[k].file, w[k].db, w[k].table, pos[k], live}; live++; }
        if (first) *n = m = live; else if (live != m) { rc = vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the files of one table do not have the same rows"); break; }
        first = 0;
        if (!m) break;
        int sorted = 1; for (uint64_t k = 1; k < m && sorted; k++) sorted = vpq_at_cmp(&a[k - 1], &a[k]) < 0;
        if (!sorted) qsort(a, (size_t)m, sizeof *a, vpq_at_cmp);
        uint64_t parts = 0; for (uint64_t k = 0; k < m; k++) parts += !k || a[k].file != a[k - 1].file || a[k].db != a[k - 1].db || a[k].table != a[k - 1].table;
        VRows *v = (VRows *)edit_xcalloc((size_t)parts * sizeof *v); uint64_t z = 0;
        for (uint64_t k = 0, e; k < m && !rc; k = e, z++) {
            for (e = k; e < m && a[e].file == a[k].file && a[e].db == a[k].db && a[e].table == a[k].table; e++) local[e - k] = a[e].pos;
            W5Many *f = NULL;
            if ((rc = vpt_file_open(p->s, a[k].file, a[k].db, a[k].table, &f, p->err, p->errlen))) break;
            for (uint32_t q = 0; q < nw && !rc; q++) { const uint8_t *nm = NULL; const PlkColumn *x = &c[col[which[q]]]; const int64_t at = plk_text(p->s->p, x->name_off, x->name_len, &nm) ? -1 : w5set_find_name(f, nm, x->name_len); if (at < 0) rc = vu_fail(p->err, p->errlen, VU_E_CORRUPT, "a file of the set does not have the column '%.*s'", nm ? (int)x->name_len : 0, nm ? (const char *)nm : ""); else in[q] = (uint32_t)at; }
            if (!rc && vt_rows_get(f, in, nw, local[e - k - 1] - local[0] == e - k - 1 ? NULL : local, local[0], e - k, &v[z], p->err, p->errlen)) rc = vu_classify(0, p->err);
        }
        for (uint64_t k = 0; k < m; k++) back[a[k].at] = k;
        for (uint32_t q = 0; q < nw && !rc; q++) {
            edit_Piece *e = (edit_Piece *)edit_xcalloc((size_t)parts * sizeof *e); W5In all, *to = &b->in[which[q]]; int bad = 0; memset(&all, 0, sizeof all);
            for (uint64_t k = 0; k < parts; k++) e[k] = (edit_Piece){&v[k].in[q], 0, v[k].rows};
            bad = join_in(e, (uint32_t)parts, &all, &b->keep, p->err, p->errlen);
            if (!bad && sorted) *to = all; else if (!bad) bad = in_pick(&all, back, m, to, &b->keep, p->err, p->errlen);
            const PlkColumn *x = &c[col[which[q]]]; const uint8_t *nm = NULL;
            if (!bad && !plk_text(p->s->p, x->name_off, x->name_len, &nm)) { uint8_t *o = (uint8_t *)edit_kept(&b->keep, edit_xmalloc(x->name_len + 1ull)); memcpy(o, nm, x->name_len); to->name = o; to->name_len = x->name_len; }
            if (bad) rc = vu_classify(0, p->err);
            free(e);
        }
        /* what join_in left where it was belongs to the batch from now on */
        for (uint64_t k = 0; k < parts; k++) { for (uint32_t x = 0; x < v[k].keep.n; x++) edit_kept(&b->keep, v[k].keep.p[x]); v[k].keep.n = 0; vt_rows_free(&v[k]); }
        free(v);
    }
    free(w); free(pos); free(back); free(local); free(a); free(did); free(which); free(in);
    b->rows = rc ? 0 : *n; for (uint32_t k = 0; k < nc && !rc; k++) b->in[k].rows = *n;
    if (rc) vu_batch_free(b);
    return rc;
}
static int vpq_columns(Vpq *p, const PlkTable *t, uint64_t **out, uint32_t *n) {
    uint32_t m; const char *const *name = lp_texts(p->o, "columns", &m); int rc = p->o->rc;
    if (rc) return rc;
    *n = name ? m : t->columns; *out = (uint64_t *)edit_xmalloc((*n + 1ull) * 8);
    for (uint32_t k = 0; k < *n && !rc; k++) {
        const int64_t r = name ? vpt_col_row(p->s, t, (const uint8_t *)name[k], (uint32_t)strlen(name[k])) : (int64_t)(t->first_column + k);
        if (r < 0) rc = vu_fail(p->err, p->errlen, VU_E_NOTFOUND, "the table has no column '%.200s'", name[k]);
        (*out)[k] = (uint64_t)r;
    }
    free((void *)(uintptr_t)name);
    if (rc) { free(*out); *out = NULL; }
    return rc;
}
/* "ids": [..], or "start" and "count" in row numbers, as a person counts */
static int vpq_ids(Vpq *p, const PlkTable *t, int need, uint64_t **out, uint64_t *n) {
    LpOpt *o = p->o; const int64_t x = ov_get(&o->d, o->x, "ids"); *out = NULL; *n = 0;
    if (x >= 0 && o->d.node[x].t != WJ_NULL) {
        if (o->d.node[x].t != WJ_ARR) return lp_bad(o, "ids", "a list of row ids");
        uint64_t at = (uint64_t)x + 1; *n = o->d.node[x].n; *out = (uint64_t *)edit_xmalloc((size_t)*n * 8 + 8);
        for (uint64_t k = 0; k < *n; k++, at = wj_next(&o->d, at)) { const WJNode *v = &o->d.node[at]; if (v->t != WJ_INT || v->v.i < 0) { free(*out); *out = NULL; return lp_bad(o, "ids", "a list of row ids"); } (*out)[k] = (uint64_t)v->v.i; }
        return VU_OK;
    }
    if (need && !lp_get(o, o->x, "count")) return lp_bad(o, "ids", "given, or 'start' and 'count'");
    const uint64_t start = vpq_num(p, "start", 0), most = vpq_num(p, "count", 1000), have = start < t->rows ? t->rows - start : 0, m = most < have ? most : have;
    if (o->rc) return o->rc;
    uint64_t *id = (uint64_t *)edit_xmalloc((size_t)m * 8 + 8);
    if (t->rows == t->next_row) for (uint64_t k = 0; k < m; k++) id[k] = start + k;      /* nothing was deleted: the number is the id */
    else if (m) {
        VptRead r; uint64_t nc, at = 0; const PlkColumn *c = (const PlkColumn *)plk_rows(p->s->p, PLK_SEC_COLUMNS, &nc); const uint8_t *nm = NULL; char *name; memset(&r, 0, sizeof r);
        if (plk_text(p->s->p, c[t->first_column].name_off, c[t->first_column].name_len, &nm)) { free(id); return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the names of the set cannot be read"); }
        name = vu_dup((const char *)nm, c[t->first_column].name_len); const char *one = name;
        const int rc = vpt_read_numbers(p->s, t->id, &one, 1, start, m, 0, &r, p->err, p->errlen); free(name);
        if (rc) { free(id); return rc; }
        for (uint64_t k = 0; k < r.n; k++) for (uint64_t q = 0; q < r.piece[k].n && at < m; q++) id[at++] = r.piece[k].ids ? r.piece[k].ids[q] : r.piece[k].first_id + q;
        vpt_read_free(&r);
        if (at != m) { free(id); return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "%llu of %llu rows were found", (unsigned long long)at, (unsigned long long)m); }
        qsort(id, (size_t)m, 8, bld_cmp_u64);
    }
    *out = id; *n = m;
    return VU_OK;
}
/* ---- the rows that fit, in an order: only their keys are read, and only from the files that have those columns */
typedef struct VpqBits { struct VpqBits *next; uint32_t db, table, test; uint64_t rows; uint8_t *bit; } VpqBits;      /* which rows of one file pass one test */
typedef struct { VuTest *test; uint64_t *col; uint32_t n; int any; VpqBits **file; uint64_t nfile; char **own; uint32_t nown; } VpqTests;      /* col: rows of 'columns' of the lookup file */
static void vpq_tests_free(VpqTests *q) {
    for (uint64_t k = 0; k < q->nfile; k++) for (VpqBits *b = q->file[k], *z; b; b = z) { z = b->next; free(b->bit); free(b); }
    for (uint32_t k = 0; k < q->nown; k++) free(q->own[k]);
    free(q->own); free(q->file); free(q->test); free(q->col); memset(q, 0, sizeof *q);
}
static const char *vpq_value(Vpq *p, VpqTests *q, int64_t x, const char *key) {      /* a text as it is, a number as it is written */
    const int64_t v = ov_get(&p->o->d, x, key); WJBuf b = {0};
    if (v < 0 || p->o->d.node[v].t == WJ_NULL) return NULL;
    const WJNode *n = &p->o->d.node[v];
    if (n->t == WJ_STR) return lp_node_text(p->o, n, key);
    if (n->t == WJ_ARR || n->t == WJ_OBJ) { lp_bad(p->o, key, "a text or a number"); return NULL; }
    wj_dump(&p->o->d, (uint64_t)v, 0, &b); wjb_put(&b, "", 1);
    q->own = (char **)conv_xrealloc(q->own, (q->nown + 1ull) * sizeof *q->own); q->own[q->nown++] = (char *)b.p;
    return (const char *)b.p;
}
static int vpq_tests(Vpq *p, const PlkTable *t, VpqTests *q) {
    static const char *const ops[] = {"=", "!=", "<", "<=", ">", ">=", "between", "null", "not-null", "^="};      /* W5_OP_ */
    LpOpt *o = p->o; const int64_t x = ov_get(&o->d, o->x, "where"); const char *match = lp_text(o, "match");
    memset(q, 0, sizeof *q);
    if (match && strcmp(match, "all") && strcmp(match, "any")) return lp_bad(o, "match", "all or any");
    q->any = match && *match == 'a' && match[1] == 'n';
    if (o->rc || x < 0 || o->d.node[x].t == WJ_NULL) return o->rc;
    if (o->d.node[x].t != WJ_ARR) return lp_bad(o, "where", "a list of conditions");
    const uint32_t n = o->d.node[x].n; uint64_t at = (uint64_t)x + 1; int rc = VU_OK;
    q->test = (VuTest *)edit_xcalloc((n + 1ull) * sizeof *q->test); q->col = (uint64_t *)edit_xcalloc((n + 1ull) * 8);
    q->nfile = p->s->nf; q->file = (VpqBits **)edit_xcalloc((size_t)(q->nfile + 1) * sizeof *q->file);
    for (uint32_t k = 0; k < n && !rc; k++, at = wj_next(&o->d, at)) {
        if (o->d.node[at].t != WJ_OBJ) { rc = lp_bad(o, "where", "a list of objects"); break; }
        if ((rc = lp_known(o, (int64_t)at, " column op value to "))) break;
        const char *col = vpq_value(p, q, (int64_t)at, "column"), *op = vpq_value(p, q, (int64_t)at, "op"); VuTest *u = &q->test[k];
        u->col = col; u->op = -1; u->val = vpq_value(p, q, (int64_t)at, "value"); u->val2 = vpq_value(p, q, (int64_t)at, "to");
        for (int z = 0; z < 10 && op; z++) if (!strcmp(op, ops[z])) u->op = z;
        if ((rc = o->rc)) break;
        if (!col || u->op < 0) { rc = lp_bad(o, "where", "a list of {\"column\", \"op\", \"value\"} with an op of = != < <= > >= ^= between null not-null"); break; }
        if (u->op != W5_OP_IS_NULL && u->op != W5_OP_IS_NOT_NULL && (!u->val || (u->op == W5_OP_BETWEEN && !u->val2))) { rc = lp_bad(o, "value", "given (between: value and to)"); break; }
        const int64_t c = vpt_col_row(p->s, t, (const uint8_t *)col, (uint32_t)strlen(col));
        if (c < 0) rc = vu_fail(p->err, p->errlen, VU_E_NOTFOUND, "the table has no column '%.200s'", col); else q->col[k] = (uint64_t)c;
        q->n++;
    }
    return rc;
}
static int vpq_bits(Vpq *p, VpqTests *q, uint32_t test, const PlkAt *a, VpqBits **out) {
    if (a->file >= q->nfile) return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the set names a file that it does not have");
    for (VpqBits *b = q->file[a->file]; b; b = b->next) if (b->test == test && b->db == a->db && b->table == a->table) { *out = b; return VU_OK; }
    W5Many *f = NULL; uint64_t nr, *hit = NULL, n = 0; const PlkColumn *c = (const PlkColumn *)plk_rows(p->s->p, PLK_SEC_COLUMNS, &nr) + q->col[test]; const uint8_t *nm = NULL; const VuTest *t = &q->test[test];
    int rc = vpt_file_open(p->s, a->file, a->db, a->table, &f, p->err, p->errlen);
    if (rc) return rc;
    const int64_t at = plk_text(p->s->p, c->name_off, c->name_len, &nm) ? -1 : w5set_find_name(f, nm, c->name_len);
    if (at < 0) return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "a file of the set does not have the columns of the table");
    const W5Pred w = {(uint32_t)at, (uint8_t)t->op, (const uint8_t *)t->val, t->val ? strlen(t->val) : 0, (const uint8_t *)t->val2, t->val2 ? strlen(t->val2) : 0};
    if (w5set_filter(f, &w, 1, 1, &hit, &n, p->err, p->errlen)) return vu_classify(0, p->err);
    VpqBits *b = (VpqBits *)edit_xcalloc(sizeof *b);
    *b = (VpqBits){q->file[a->file], a->db, a->table, test, w5set_rows(f), NULL};
    b->bit = (uint8_t *)edit_xcalloc((size_t)(b->rows / 8) + 1);
    for (uint64_t k = 0; k < n; k++) b->bit[hit[k] / 8] |= (uint8_t)(1u << hit[k] % 8);
    free(hit); q->file[a->file] = b; *out = b;
    return VU_OK;
}
static int vpq_find(Vpq *p, const PlkTable *t, uint64_t **out, uint64_t *n, uint64_t *found) {
    const char *sort = lp_text(p->o, "sort"); const uint64_t skip = vpq_num(p, "start", 0), most = vpq_num(p, "count", 1000), end = most > UINT64_MAX - skip ? UINT64_MAX : skip + most;
    if (lp_get(p->o, p->o->x, "ids")) return lp_bad(p->o, "ids", "possible together with where or sort");
    FndKeys keys = {0}; FndSort so; VpqTests q; uint64_t nr, cap = 0; const PlkColumn *c = (const PlkColumn *)plk_rows(p->s->p, PLK_SEC_COLUMNS, &nr);
    memset(&so, 0, sizeof so); *out = NULL; *n = *found = 0;
    int rc = vpq_tests(p, t, &q);
    if (!rc && sort && *sort) rc = fnd_keys(sort, &keys, p->err, p->errlen);
    if (!rc) rc = p->o->rc;
    uint64_t *kc = (uint64_t *)edit_xmalloc((keys.n + 1ull) * 8);
    for (uint32_t k = 0; k < keys.n && !rc; k++) { const int64_t x = vpt_col_row(p->s, t, (const uint8_t *)keys.name[k], (uint32_t)strlen(keys.name[k])); if (x < 0) rc = vu_fail(p->err, p->errlen, VU_E_NOTFOUND, "the table has no column '%.200s'", keys.name[k]); kc[k] = (uint64_t)x; }
    so.nk = keys.n; so.down = keys.down; so.most = most ? end : 0;
    uint64_t *id = (uint64_t *)edit_xmalloc((size_t)FND_WINDOW * 8), *pos = (uint64_t *)edit_xmalloc((size_t)FND_WINDOW * 8); PlkAt *w = (PlkAt *)edit_xmalloc((size_t)FND_WINDOW * sizeof *w); uint8_t *yes = (uint8_t *)edit_xmalloc(FND_WINDOW);
    V9Part tell; v9_part_begin(&tell, "searching", rc ? 0 : t->next_row);
    for (uint64_t at = 0; at < t->next_row && !rc; at += FND_WINDOW) {
        const uint64_t m = t->next_row - at < FND_WINDOW ? t->next_row - at : FND_WINDOW; uint64_t live = 0;
        for (uint64_t k = 0; k < m; k++) id[k] = at + k;
        memset(yes, q.n && q.any ? 0 : 1, (size_t)m);
        for (uint32_t z = 0; z < (q.n ? q.n : 1) && !rc; z++) {
            VpqBits *b = NULL; const PlkAt *was = NULL;
            if ((rc = vpt_locate(p->s, t->id, c[q.n ? q.col[z] : t->first_column].id, id, m, w, pos, p->err, p->errlen))) break;
            for (uint64_t k = 0; k < m && !rc; k++) {
                if (pos[k] == PLK_NONE64) { yes[k] = 2; continue; }      /* deleted */
                if (!q.n) continue;
                if (!was || was->file != w[k].file || was->db != w[k].db || was->table != w[k].table) { if ((rc = vpq_bits(p, &q, z, &w[k], &b))) break; was = &w[k]; }
                const int fits = pos[k] < b->rows && (b->bit[pos[k] / 8] >> pos[k] % 8 & 1);
                if (q.any) yes[k] |= (uint8_t)fits; else yes[k] &= (uint8_t)fits;
            }
        }
        for (uint64_t k = 0; k < m && !rc; k++) if (yes[k] == 1) id[live++] = at + k;
        if (!rc && keys.n && live && most) {
            VuBatch b; uint64_t have = live;
            if (!(rc = vpq_take(p, t, kc, keys.n, id, &have, &b))) { for (uint64_t k = 0; k < have && !rc; k++) rc = fnd_push(&so, b.in, k, id[k], p->err, p->errlen); vu_batch_free(&b); }
        } else for (uint64_t k = 0; k < live && !rc; k++) {
            if (*found + k < skip || *found + k >= end) continue;
            if (*n == cap) *out = (uint64_t *)conv_xrealloc(*out, (size_t)(cap = cap ? 2 * cap : 1024) * 8);
            (*out)[(*n)++] = id[k];
        }
        *found += live; v9_part_add(&tell, m);
        if (!rc && wk_stopped()) rc = vu_fail(p->err, p->errlen, WK_GONE, "cancelled");
    }
    v9_part_end(&tell);
    if (!rc && keys.n) { fnd_order(&so); *out = (uint64_t *)edit_xmalloc((size_t)so.n * 8 + 8); for (uint64_t k = skip; k < so.n; k++) (*out)[(*n)++] = so.no[k]; }
    if (!rc && !*out) *out = (uint64_t *)edit_xmalloc(8);
    free(id); free(pos); free(w); free(yes); free(kc); fnd_free(&so); fnd_keys_free(&keys); vpq_tests_free(&q);
    if (rc) { free(*out); *out = NULL; *n = 0; }
    return rc;
}
static int vpq_read(Vpq *p, const PlkTable *t) {
    uint64_t *col = NULL, *id = NULL, n = 0; uint32_t nc = 0; VuBatch b; memset(&b, 0, sizeof b);
    int rc = vpq_columns(p, t, &col, &nc);
    uint64_t found = 0; const int find = lp_get(p->o, p->o->x, "where") || lp_get(p->o, p->o->x, "sort");
    if (!rc) rc = find ? vpq_find(p, t, &id, &n, &found) : vpq_ids(p, t, 0, &id, &n);
    if (!rc) rc = vpq_take(p, t, col, nc, id, &n, &b);
    if (!rc) {
        WJBuf *o = p->out; vu_s(o, "{\"rows\":"); wj_uint(t->rows, o); if (find) vpq_n(o, "found", found); vu_s(o, ",\"ids\":["); for (uint64_t k = 0; k < n; k++) { if (k) vu_s(o, ","); wj_uint(id[k], o); } vu_s(o, "],\"data\":[");
        for (uint64_t r = 0; r < n && !rc; r++) { if (r) vu_s(o, ","); rc = fnd_row(b.in, nc, r, o, p->err, p->errlen); }
        vu_s(o, "]}");
    }
    vu_batch_free(&b); free(col); free(id);
    return rc;
}
static int vpq_export(Vpq *p, const PlkTable *t) {                   /* a plain file with all rows, or those of start and count (row ids) */
    const char *to = lp_text(p->o, "to"); uint64_t *col = NULL, done = 0; uint32_t nc = 0; VuWriter *w = NULL; VuWriteOpt wo; W5Write opt; memset(&wo, 0, sizeof wo); w5_write_defaults(&opt);
    wo.mode = lp_flag(p->o, "replace") ? VU_REPLACE : VU_CREATE; wo.w = &opt; opt.level = (int)lp_in(p->o, p->o->x, "level", opt.level, 1, 22);
    const uint64_t end = t->next_row;
    if (p->o->rc) return p->o->rc;
    if (!to || !*to) return lp_bad(p->o, "to", "given: the new file");
    int rc = vpq_columns(p, t, &col, &nc);
    if (!rc) rc = vu_writer_open(to, &wo, &w, p->err, p->errlen);
    uint64_t *id = (uint64_t *)edit_xmalloc((size_t)VPQ_WINDOW * 8);
    V9Part tell; v9_part_begin(&tell, "reading", end);
    for (uint64_t at = 0; at < end && !rc; at += VPQ_WINDOW) {
        uint64_t n = end - at < VPQ_WINDOW ? end - at : VPQ_WINDOW; VuBatch b; memset(&b, 0, sizeof b);
        for (uint64_t k = 0; k < n; k++) id[k] = at + k;
        if (!(rc = vpq_take(p, t, col, nc, id, &n, &b)) && n) { rc = vu_writer_push(w, &b, p->err, p->errlen); done += n; }
        vu_batch_free(&b); v9_part_add(&tell, end - at < VPQ_WINDOW ? end - at : VPQ_WINDOW);
        if (!rc && wk_stopped()) rc = vu_fail(p->err, p->errlen, WK_GONE, "cancelled");
    }
    v9_part_end(&tell); free(id); free(col);
    if (w) { if (rc) vu_writer_abort(w); else rc = vu_writer_finish(w, NULL, p->err, p->errlen); }
    if (!rc) { vu_s(p->out, "{\"rows\":"); wj_uint(done, p->out); vu_s(p->out, "}"); }
    return rc;
}

/* ---------------------------------------------------------------- what there is */

static const char *vpq_type(const Vpq *p, const VuSchema *s, const PlkColumn *c) {
    const uint8_t *nm = NULL;
    if (!plk_text(p->s->p, c->name_off, c->name_len, &nm)) for (uint32_t k = 0; k < s->n; k++) if (s->f[k].name_len == c->name_len && !memcmp(s->f[k].name, nm, c->name_len)) return s->f[k].type;
    return w5r_type_name(c->dtype);
}
static int vpq_list(Vpq *p) {
    static const char *const cuts[] = {"order", "range", "list", "hash", "shuffle", "map"}, *const states[] = {"good", "rotating", "missing", "ahead", "conflict", "removed", "copy"};
    WJBuf *o = p->out; const VptSet *s = p->s; uint64_t nt, nc, nl, nf; const PlkTable *t = (const PlkTable *)plk_rows(s->p, PLK_SEC_TABLES, &nt); const PlkColumn *c = (const PlkColumn *)plk_rows(s->p, PLK_SEC_COLUMNS, &nc); const PlkTile *l = vpt_trows(s, &nl); const PlkFile *f = vpt_frows(s, &nf);
    const PlkHead *h = plk_head(s->p); static const char hex[] = "0123456789abcdef";
    vu_s(o, "{\"set\":\""); for (int k = 0; k < 16; k++) { const char x[2] = {hex[h->set[k] >> 4], hex[h->set[k] & 15]}; wjb_put(o, x, 2); } vu_s(o, "\"");
    vpq_n(o, "state", h->state); vpq_n(o, "limit_rows", h->limit_rows); vpq_n(o, "limit_bytes", h->limit_bytes); vpq_n(o, "ecc", h->ecc); vu_s(o, ",\"tables\":[");
    for (uint64_t k = 0; k < nt; k++) {
        vu_s(o, k ? ",{\"name\":" : "{\"name\":"); if (vpq_text(s, t[k].name_off, t[k].name_len, o)) return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the names of the set cannot be read");
        vpq_n(o, "id", t[k].id); vpq_n(o, "rows", t[k].rows); vpq_n(o, "next_id", t[k].next_row); vu_s(o, ",\"split\":"); vu_q(o, t[k].cut < PLK_CUT_KINDS ? cuts[t[k].cut] : "?"); vu_s(o, ",\"columns\":[");
        VuSchema *own = (VuSchema *)edit_xcalloc((t[k].sets + 1ull) * sizeof *own); char e[300];
        for (uint32_t q = 0; q < t[k].sets; q++) { VptH *home = vpq_home(p, t[k].first_set + q); if (home) (void)vu_schema_read(home->addr, &own[q], e, sizeof e); }      /* the files know the types better: the lookup file has only codes */
        for (uint32_t q = 0; q < t[k].columns; q++) { const PlkColumn *x = &c[t[k].first_column + q]; vu_s(o, q ? ",{\"name\":" : "{\"name\":"); if (vpq_text(s, x->name_off, x->name_len, o)) return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the names of the set cannot be read"); vu_s(o, ",\"type\":"); vu_q(o, vpq_type(p, &own[x->set - t[k].first_set], x)); vpq_n(o, "set", x->set - t[k].first_set); vu_s(o, "}"); }
        for (uint32_t q = 0; q < t[k].sets; q++) vu_schema_free(&own[q]);
        free(own); vu_s(o, "],\"files\":["); int any = 0;
        for (uint64_t q = 0; q < nl; q++) if (l[q].set >= t[k].first_set && l[q].set < t[k].first_set + t[k].sets && l[q].row_ids) { vu_s(o, any++ ? ",{\"file\":" : "{\"file\":"); wj_uint(l[q].file, o); vpq_n(o, "set", l[q].set - t[k].first_set); vpq_n(o, "rows", l[q].rows); if (l[q].group == PLK_NONE32) vpq_n(o, "first_id", l[q].first_row); if (l[q].table != PLK_NONE32 && l[q].db == PLK_NONE32) vpq_n(o, "inside", l[q].table); vu_s(o, "}"); }
        vu_s(o, "]}");
    }
    vu_s(o, "],\"files\":["); int any = 0;
    for (uint64_t k = 0; k < s->nf && k < nf; k++) {
        const int st = vpt_file_state(s, k); if (st == VPT_F_REMOVED) continue;
        vu_s(o, any++ ? ",{\"file\":" : "{\"file\":"); wj_uint(k, o); vu_s(o, ",\"state\":"); vu_q(o, st >= 0 && st <= VPT_F_COPY ? states[st] : "?"); vu_s(o, ",\"name\":"); if (vpq_text(s, f[k].name_off, f[k].name_len, o)) return vu_fail(p->err, p->errlen, VU_E_CORRUPT, "the names of the set cannot be read");
        vpq_n(o, "bytes", f[k].size); if (f[k].flags & PLK_FILE_MAPS) vu_s(o, ",\"map\":true"); if (f[k].flags & PLK_FILE_DB) vu_s(o, ",\"database\":true"); vu_s(o, "}");
    }
    vu_s(o, "],\"warnings\":["); for (uint32_t k = 0; vpt_warning(s, k); k++) { if (k) vu_s(o, ","); vu_q(o, vpt_warning(s, k)); } vu_s(o, "]}");
    return VU_OK;
}
static int vpq_where(Vpq *p, const PlkTable *t) {
    uint64_t *col = NULL, *id = NULL, n = 0, nr; uint32_t nc = 0; int rc = vpq_columns(p, t, &col, &nc); const PlkColumn *c = (const PlkColumn *)plk_rows(p->s->p, PLK_SEC_COLUMNS, &nr); WJBuf *o = p->out;
    if (!rc) rc = vpq_ids(p, t, 1, &id, &n);
    PlkAt *w = (PlkAt *)edit_xmalloc((size_t)n * sizeof *w + 8); uint64_t *pos = (uint64_t *)edit_xmalloc((size_t)n * 8 + 8);
    vu_s(o, "{\"cells\":["); int any = 0;
    for (uint32_t k = 0; k < nc && !rc; k++) {
        if ((rc = vpt_locate(p->s, t->id, c[col[k]].id, id, n, w, pos, p->err, p->errlen))) break;
        for (uint64_t r = 0; r < n; r++) { vu_s(o, any++ ? ",{\"id\":" : "{\"id\":"); wj_uint(id[r], o); vu_s(o, ",\"column\":"); (void)vpq_text(p->s, c[col[k]].name_off, c[col[k]].name_len, o); if (pos[r] == PLK_NONE64) vu_s(o, ",\"file\":null,\"row\":null"); else { vpq_n(o, "file", w[r].file); vpq_n(o, "row", pos[r]); } vu_s(o, "}"); }
    }
    vu_s(o, "]}"); free(w); free(pos); free(col); free(id);
    return rc;
}

static int vpq_pack(Vpq *p, const char *path, const W5Write *w);      /* db/tables.c, where files are taken apart into tables */

/* ---------------------------------------------------------------- all of it */

/* 0: only reads, 1: changes the set; -1: no such command */
static int vpq_changes(const char *what) {
    static const char *const reads[] = {"list", "read", "export", "where"}, *const writes[] = {"create", "write", "append", "update", "delete", "clean", "rotate", "limits", "rebuild", "pack"};
    for (size_t k = 0; what && k < sizeof reads / sizeof *reads; k++) if (!strcmp(what, reads[k])) return 0;
    for (size_t k = 0; what && k < sizeof writes / sizeof *writes; k++) if (!strcmp(what, writes[k])) return 1;
    return -1;
}
static int vpq_do(LpOpt *o, WJBuf *out, char *err, size_t errlen) {
    Vpq p = {o, err, errlen, NULL, out}; const uint64_t was = out->n; int rc; o->err = err; o->errlen = errlen;
    const char *what = lp_text(o, "do"), *path = lp_text(o, "path"), *name = lp_text(o, "table");
    const int change = vpq_changes(what); W5Write w; w5_write_defaults(&w);
    rc = o->rc;
    if (!rc && change < 0) rc = lp_bad(o, "do", "list, read, export, where, create, write, pack, append, update, delete, limits, clean, rotate or rebuild");
    if (!rc && (!path || !*path)) rc = lp_bad(o, "path", "given: the lookup file of the set, NAME" PLK_EXT);
    if (!rc && !plk_is_name(path)) rc = vu_fail(err, errlen, VU_E_ARG, "%.300s: the lookup file of a set is called NAME" PLK_EXT, path);
    if (rc) return rc;
#define VPQ_IS(t_) (!strcmp(what, t_))
    const uint32_t ecc = (uint32_t)lp_in(o, o->x, "ecc", 50, 0, 80); const int table = VPQ_IS("write") || VPQ_IS("append") || VPQ_IS("update") || VPQ_IS("delete") || VPQ_IS("read") || VPQ_IS("export") || VPQ_IS("where");
    w.level = (int)lp_in(o, o->x, "level", w.level, 1, 22); w.safe = lp_flag(o, "safe");
    if (!o->rc && ecc != 0 && ecc != 20 && ecc != 50 && ecc != 80) lp_bad(o, "ecc", "0, 20, 50 or 80");
    VptNew nw; memset(&nw, 0, sizeof nw); nw.limit_rows = vpq_num(&p, "limit_rows", 0); nw.limit_bytes = vpq_num(&p, "limit_bytes", 0); nw.ecc = ecc;
    if (!o->rc && table && (!name || !*name)) lp_bad(o, "table", "given");
    rc = o->rc;
    if (!rc && VPQ_IS("rebuild")) {
        VptRebuild r; memset(&r, 0, sizeof r); r.limit_rows = nw.limit_rows; r.limit_bytes = nw.limit_bytes; r.ecc = ecc; r.depth = (uint32_t)lp_in(o, o->x, "folders", 0, 0, 64);
        if (!(rc = o->rc)) rc = vpt_rebuild(path, &r, err, errlen);
    }
    const int fresh = VPQ_IS("create") || ((VPQ_IS("write") || VPQ_IS("pack")) && vu_exists(path) == 0); VuBatch b; memset(&b, 0, sizeof b);
    if (!rc && (VPQ_IS("write") || VPQ_IS("append") || VPQ_IS("update"))) rc = vpq_from(&p, &b);      /* before the set is opened: a mistake there makes no set */
    if (!rc && !VPQ_IS("rebuild")) {
        if (fresh) rc = vpt_create(path, &nw, &p.s, err, errlen);
        else { VptOpen vo; memset(&vo, 0, sizeof vo); vo.flags = change ? VPT_WRITE : 0; vo.depth = (uint32_t)lp_in(o, o->x, "folders", 0, 0, 64); if (!(rc = o->rc)) rc = vpt_open(path, &vo, &p.s, err, errlen); }
    }
    if (!rc && p.s) {
        const int64_t id = name ? vpt_table(p.s, name) : -1; uint64_t row; const PlkTable *t = id >= 0 ? vpt_tab(p.s, (uint32_t)id, &row) : NULL; PlkTable now; if (t) { now = *t; t = &now; }
        if (table && !VPQ_IS("write") && !t) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no table '%.200s'", name);
        else if (VPQ_IS("write")) { VpqCut c; uint32_t at = 0; if (!(rc = vpq_cut(&p, &b, &c))) rc = vpt_write_table(p.s, name, b.in, b.n, &c.c, &w, &at, err, errlen); vpq_cut_free(&c); if (!rc) { vu_s(out, "{\"rows\":"); wj_uint(b.rows, out); vpq_n(out, "id", at); vu_s(out, "}"); } }
        else if (VPQ_IS("pack")) rc = vpq_pack(&p, path, &w);
        else if (VPQ_IS("append")) { if (!(rc = vpq_fit(&p, t, &b))) rc = vpt_append(p.s, t->id, b.in, b.n, &w, err, errlen); if (!rc) { vu_s(out, "{\"rows\":"); wj_uint(b.rows, out); vpq_n(out, "first_id", t->next_row); vu_s(out, "}"); } }
        else if (VPQ_IS("update")) { const uint64_t first = vpq_num(&p, "start", 0); if (!lp_get(o, o->x, "start")) lp_bad(o, "start", "given: the id of the first row"); if (!(rc = o->rc) && !(rc = vpq_fit(&p, t, &b))) rc = vpt_update(p.s, t->id, first, b.in, b.n, &w, err, errlen); if (!rc) { vu_s(out, "{\"rows\":"); wj_uint(b.rows, out); vu_s(out, "}"); } }
        else if (VPQ_IS("delete")) { uint64_t *ids = NULL, m = 0; if (!(rc = vpq_ids(&p, t, 1, &ids, &m)) && m) rc = vpt_delete(p.s, t->id, ids, m, &w, err, errlen); free(ids); if (!rc) { const PlkTable *z = vpt_tab(p.s, (uint32_t)id, &row); vu_s(out, "{\"rows\":"); wj_uint(z ? now.rows - z->rows : 0, out); vu_s(out, "}"); } }
        else if (VPQ_IS("read")) rc = vpq_read(&p, t);
        else if (VPQ_IS("export")) rc = vpq_export(&p, t);
        else if (VPQ_IS("where")) rc = vpq_where(&p, t);
        else if (VPQ_IS("list")) rc = vpq_list(&p);
        else if (VPQ_IS("clean")) rc = vpt_clean(p.s, err, errlen);
        else if (VPQ_IS("limits")) { PlkLog l; plk_log_init(&l); plk_log_head(&l, plk_head(p.s->p)->next_part, lp_get(o, o->x, "limit_bytes") ? nw.limit_bytes : plk_head(p.s->p)->limit_bytes, lp_get(o, o->x, "limit_rows") ? nw.limit_rows : plk_head(p.s->p)->limit_rows); rc = vpt_commit(p.s, &l, err, errlen); plk_log_free(&l); }
        else if (VPQ_IS("rotate")) { const int64_t f = lp_in(o, o->x, "file", -1, 0, INT64_MAX); rc = o->rc; for (uint64_t k = 0; k < vpt_files(p.s) && !rc; k++) if ((f < 0 || (uint64_t)f == k) && vpt_file_state(p.s, k) == VPT_F_GOOD) rc = vpt_rotate(p.s, k, err, errlen); if (!rc && f >= 0 && ((uint64_t)f >= vpt_files(p.s) || vpt_file_state(p.s, (uint64_t)f) != VPT_F_GOOD)) rc = vu_fail(err, errlen, VU_E_NOTFOUND, "the set has no file %lld that is whole", (long long)f); }
    }
    if (p.s) vpt_close(p.s);
    if (rc && fresh && !VPQ_IS("create") && p.s) (void)v9_unlink(path);      /* the set came only for this table */
#undef VPQ_IS
    vu_batch_free(&b);
    if (!rc && out->n == was) vu_s(out, "{}");
    if (rc) out->n = was;
    return rc;
}
int vcol_partitions(const char *options, uint64_t n, WJBuf *out, char *err, size_t errlen) {
    VU_ERR;
    LpOpt o; int rc = lp_open(&o, options, n, VPQ_NAMES, err, errlen);
    if (!rc) rc = vpq_do(&o, out, err, errlen);
    lp_close(&o);
    return rc;
}
