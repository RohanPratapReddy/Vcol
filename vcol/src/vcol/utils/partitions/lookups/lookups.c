/* lookups.c: the searches in an open lookup file, see lookups.h (layout sections 5 .. 12). To be included by vcol.c after parser.c and before partitions/partitions.c;
 * compiled by itself it is empty.
 * STATE: written 2026-12-25, part of vcol.c, never compiled, nobody calls it yet.
 *
 * Everything here stands on a file that plk_open checked (section 16): every index names a row that is there, the tiles of a column set touch and do not overlap. So the
 * searches do not check again; they only look. What they need besides the rows (tiles by column set, tables and columns by id, zones and places in order) is made at the
 * first search and dropped by every change (plk_commit, plk_rewrite). A Plk belongs to one thread at a time. */
#ifndef VCOL_UTILS_INSIDE
typedef int plk_lookups_part_of_vcol_c;
#else
#include "lookups.h"

/* one stretch of row ids of a column set: a plain tile or a whole group */
typedef struct { uint64_t first, n, live, before; uint32_t idx, group; } PlkUnit;      /* before: live rows of the set in front of it. group: PLK_NONE32 = tile idx */
typedef struct {
    PlkUnit *unit; uint64_t *unit_at;                                 /* per set: its units by first row id, unit_at[set] .. unit_at[set + 1] */
    uint32_t *tiles; uint64_t *tiles_at;                              /* per set: plain tiles by row id, then group tiles by group and slot */
    PlkKey4 *tables, *columns;                                        /* (id) -> row; (table row, id) -> row */
    uint32_t *zones, *places;                                         /* zone rows by (tile, column); place rows by (tile, column, first local id) */
    uint64_t ntables, ncolumns, nzones, nplaces, nsets;
} PlkIx;

static void plk_ix_free(void *v) {
    PlkIx *x = (PlkIx *)v;
    if (!x) return;
    free(x->unit); free(x->unit_at); free(x->tiles); free(x->tiles_at); free(x->tables); free(x->columns); free(x->zones); free(x->places);
    free(x);
}
static const PlkZone *plk_qz;                                         /* for the sorting of zones and places: the rows of the Plk that is indexed */
static const PlkPlace *plk_qp;
static int plk_cmp_unit(const void *a, const void *b) {
    const PlkUnit *x = (const PlkUnit *)a, *y = (const PlkUnit *)b;
    return x->first < y->first ? -1 : x->first > y->first;
}
static int plk_cmp_zone(const void *a, const void *b) {
    const PlkZone *x = &plk_qz[*(const uint32_t *)a], *y = &plk_qz[*(const uint32_t *)b];
    if (x->tile != y->tile) return x->tile < y->tile ? -1 : 1;
    return x->column < y->column ? -1 : x->column > y->column;
}
static int plk_cmp_place(const void *a, const void *b) {
    const PlkPlace *x = &plk_qp[*(const uint32_t *)a], *y = &plk_qp[*(const uint32_t *)b];
    if (x->tile != y->tile) return x->tile < y->tile ? -1 : 1;
    if (x->column != y->column) return x->column < y->column ? -1 : 1;
    return x->first_local < y->first_local ? -1 : x->first_local > y->first_local;
}
static pthread_mutex_t plk_sort_mu = PTHREAD_MUTEX_INITIALIZER;      /* qsort has no argument for the rows: one sorting at a time */

static PlkIx *plk_ix(Plk *p) {
    if (p->ix) return (PlkIx *)p->ix;
    const PlkState *s = &p->st;
    const PlkTile *ti = PLK_ROWS(s, PLK_SEC_TILES, PlkTile);
    const PlkGroup *gr = PLK_ROWS(s, PLK_SEC_GROUPS, PlkGroup);
    const PlkTable *t = PLK_ROWS(s, PLK_SEC_TABLES, PlkTable);
    const PlkColumn *c = PLK_ROWS(s, PLK_SEC_COLUMNS, PlkColumn);
    const uint64_t ns = s->sec[PLK_SEC_SETS].rows, nti = s->sec[PLK_SEC_TILES].rows, ng = s->sec[PLK_SEC_GROUPS].rows;
    PlkIx *x = (PlkIx *)box_xcalloc(sizeof *x);
    x->nsets = ns;
    /* units and tiles per set, by counting */
    x->unit_at = (uint64_t *)box_xcalloc((size_t)(ns + 2) * 8);
    x->tiles_at = (uint64_t *)box_xcalloc((size_t)(ns + 2) * 8);
    for (uint64_t i = 0; i < nti; i++) { x->tiles_at[ti[i].set + 1]++; if (ti[i].group == PLK_NONE32) x->unit_at[ti[i].set + 1]++; }
    for (uint64_t i = 0; i < ng; i++) x->unit_at[gr[i].set + 1]++;
    for (uint64_t k = 0; k < ns; k++) { x->unit_at[k + 1] += x->unit_at[k]; x->tiles_at[k + 1] += x->tiles_at[k]; }
    x->unit = (PlkUnit *)box_xmalloc((size_t)(x->unit_at[ns] + 1) * sizeof *x->unit);
    x->tiles = (uint32_t *)box_xmalloc((size_t)(nti + 1) * 4);
    uint64_t *fill = (uint64_t *)box_xmalloc((size_t)(ns + 1) * 8), *tfill = (uint64_t *)box_xmalloc((size_t)(ns + 1) * 8);
    memcpy(fill, x->unit_at, (size_t)ns * 8); memcpy(tfill, x->tiles_at, (size_t)ns * 8);
    for (uint64_t i = 0; i < nti; i++)                                /* plain tiles first, in the order of the file; sorted below */
        if (ti[i].group == PLK_NONE32) {
            x->unit[fill[ti[i].set]++] = (PlkUnit){ti[i].first_row, ti[i].row_ids, ti[i].rows, 0, (uint32_t)i, PLK_NONE32};
            x->tiles[tfill[ti[i].set]++] = (uint32_t)i;
        }
    for (uint64_t i = 0; i < ng; i++) {
        x->unit[fill[gr[i].set]++] = (PlkUnit){gr[i].first_row, gr[i].n, gr[i].rows, 0, gr[i].first_tile, (uint32_t)i};
    }
    for (uint64_t k = 0; k < ns; k++) {
        PlkUnit *u = x->unit + x->unit_at[k];
        const uint64_t n = x->unit_at[k + 1] - x->unit_at[k];
        qsort(u, (size_t)n, sizeof *u, plk_cmp_unit);
        uint64_t before = 0;
        for (uint64_t j = 0; j < n; j++) { u[j].before = before; before += u[j].live; }
        /* the tile list: plain tiles in row id order (those of the units), then the tiles of its groups, group by group in row id order, slot by slot */
        uint64_t o = x->tiles_at[k];
        for (uint64_t j = 0; j < n; j++) if (u[j].group == PLK_NONE32) x->tiles[o++] = u[j].idx;
        for (uint64_t j = 0; j < n; j++) if (u[j].group != PLK_NONE32) for (uint32_t q = 0; q < gr[u[j].group].files; q++) x->tiles[o++] = gr[u[j].group].first_tile + q;
    }
    free(fill); free(tfill);
    /* tables by id, columns by (table row, id) */
    x->ntables = s->sec[PLK_SEC_TABLES].rows; x->ncolumns = s->sec[PLK_SEC_COLUMNS].rows;
    x->tables = (PlkKey4 *)box_xmalloc((size_t)(x->ntables + 1) * sizeof *x->tables);
    x->columns = (PlkKey4 *)box_xmalloc((size_t)(x->ncolumns + 1) * sizeof *x->columns);
    for (uint64_t i = 0; i < x->ntables; i++) x->tables[i] = (PlkKey4){t[i].id, 0, 0, 0, (uint32_t)i};
    for (uint64_t i = 0; i < x->ncolumns; i++) x->columns[i] = (PlkKey4){c[i].table, c[i].id, 0, 0, (uint32_t)i};
    qsort(x->tables, (size_t)x->ntables, sizeof *x->tables, plk_cmp4);
    qsort(x->columns, (size_t)x->ncolumns, sizeof *x->columns, plk_cmp4);
    /* zones and places in order */
    x->nzones = s->sec[PLK_SEC_ZONES].rows; x->nplaces = s->sec[PLK_SEC_PLACES].rows;
    x->zones = (uint32_t *)box_xmalloc((size_t)(x->nzones + 1) * 4);
    x->places = (uint32_t *)box_xmalloc((size_t)(x->nplaces + 1) * 4);
    for (uint64_t i = 0; i < x->nzones; i++) x->zones[i] = (uint32_t)i;
    for (uint64_t i = 0; i < x->nplaces; i++) x->places[i] = (uint32_t)i;
    pthread_mutex_lock(&plk_sort_mu);
    plk_qz = PLK_ROWS(s, PLK_SEC_ZONES, PlkZone); plk_qp = PLK_ROWS(s, PLK_SEC_PLACES, PlkPlace);
    if (x->nzones > 1) qsort(x->zones, (size_t)x->nzones, 4, plk_cmp_zone);
    if (x->nplaces > 1) qsort(x->places, (size_t)x->nplaces, 4, plk_cmp_place);
    plk_qz = NULL; plk_qp = NULL;
    pthread_mutex_unlock(&plk_sort_mu);
    p->ix = x; p->ix_free = plk_ix_free;
    return x;
}

/* ================================================================ 5. the hash table: 64 bytes -> file index */

/* the files on the way from the first slot of a number: f(arg, file index) -> 1 to stop there */
static int plk_probe(Plk *p, uint64_t number, int (*f)(void *, const PlkFile *, uint64_t), void *arg, uint64_t *file) {
    const PlkState *s = &p->st;
    const PlkFile *fl = PLK_ROWS(s, PLK_SEC_FILES, PlkFile);
    const uint64_t n = s->sec[PLK_SEC_SLOTS].rows;
    if (!n) return VU_E_NOTFOUND;
    uint64_t k = ptn_slot_first(number, s->head.h);
    for (uint64_t step = 0; step < n; step++, k = (k + 1) & (n - 1)) {
        const uint64_t v = plk_slot_rd(s->sec[PLK_SEC_SLOTS].p, s->head.width, k);
        if (!v) break;                                                /* an empty slot: no file of this number further on */
        if (f(arg, &fl[v - 1], v - 1)) { *file = v - 1; return VU_OK; }
    }
    return VU_E_NOTFOUND;
}
static int plk_is_key(void *arg, const PlkFile *f, uint64_t i) { (void)i; return !memcmp(f->hash, arg, 64); }      /* hash and id stand back to back */
typedef struct { const uint8_t *id; uint32_t k, seen; uint64_t number; } PlkById;
static int plk_is_id(void *arg, const PlkFile *f, uint64_t i) { PlkById *b = (PlkById *)arg; (void)i; return !memcmp(f->id, b->id, 32) && b->seen++ == b->k; }
static int plk_is_number(void *arg, const PlkFile *f, uint64_t i) { (void)i; return !(f->flags & PLK_FILE_COPY) && plk_number_of(f) == *(const uint64_t *)arg; }

int plk_find_key(Plk *p, const uint8_t key[64], uint64_t *file) { return plk_probe(p, pgen_get64(key + 32), plk_is_key, (void *)(uintptr_t)key, file); }
int plk_find_id(Plk *p, const uint8_t id[32], uint32_t k, uint64_t *file) {
    PlkById b = {id, k, 0, 0};
    return plk_probe(p, pgen_get64(id), plk_is_id, &b, file) == VU_OK;
}
uint64_t plk_find_number(Plk *p, uint64_t number) {
    uint64_t f;
    return plk_probe(p, number, plk_is_number, &number, &f) == VU_OK ? f : PLK_NONE64;
}

/* ================================================================ 7. tables and columns by id */

static int64_t plk_key_find(const PlkKey4 *k, uint64_t n, uint64_t a, uint64_t b) {
    uint64_t lo = 0, hi = n;
    while (lo < hi) {
        const uint64_t m = lo + (hi - lo) / 2;
        if (k[m].a < a || (k[m].a == a && k[m].b < b)) lo = m + 1; else hi = m;
    }
    return lo < n && k[lo].a == a && k[lo].b == b ? (int64_t)k[lo].i : -1;
}
int64_t plk_table(Plk *p, uint32_t table_id) { const PlkIx *x = plk_ix(p); return plk_key_find(x->tables, x->ntables, table_id, 0); }
int64_t plk_column(Plk *p, uint32_t table_id, uint32_t column_id) {
    const PlkIx *x = plk_ix(p);
    const int64_t t = plk_key_find(x->tables, x->ntables, table_id, 0);
    return t < 0 ? -1 : plk_key_find(x->columns, x->ncolumns, (uint64_t)t, column_id);
}
uint64_t plk_set_tiles(Plk *p, uint32_t set, const uint32_t **out) {
    const PlkIx *x = plk_ix(p);
    if (set >= x->nsets) { *out = NULL; return 0; }
    *out = x->tiles + x->tiles_at[set];
    return x->tiles_at[set + 1] - x->tiles_at[set];
}

/* ================================================================ 9, 10. where a row is */

static void plk_at_tile(const Plk *p, uint32_t tile, PlkAt *at) {
    const PlkTile *y = &PLK_ROWS(&p->st, PLK_SEC_TILES, PlkTile)[tile];
    at->file = y->file; at->tile = tile; at->set = y->set; at->db = y->db; at->table = y->table;
    at->image_off = y->image_off; at->image_len = y->image_len;
    at->slot = y->slot;
}
/* the tile of a group that holds place y: binary search over its slots, whose places touch from 0 (section 16) */
static uint32_t plk_slot_of_place(const Plk *p, const PlkGroup *g, uint64_t y) {
    const PlkTile *ti = PLK_ROWS(&p->st, PLK_SEC_TILES, PlkTile);
    uint32_t lo = 0, hi = g->files;
    while (hi - lo > 1) {
        const uint32_t m = lo + (hi - lo) / 2;
        if (ti[g->first_tile + m].first_row <= y) lo = m; else hi = m;
    }
    return g->first_tile + lo;
}
/* the column set of (table id, column id); -1 none */
static int64_t plk_set_of(Plk *p, uint32_t table, uint32_t column) {
    const int64_t c = plk_column(p, table, column);
    return c < 0 ? -1 : (int64_t)PLK_ROWS(&p->st, PLK_SEC_COLUMNS, PlkColumn)[c].set;
}
/* the unit of a set that holds row id r; NULL none */
static const PlkUnit *plk_unit_of(const PlkIx *x, uint64_t set, uint64_t r) {
    const PlkUnit *u = x->unit + x->unit_at[set];
    uint64_t lo = 0, hi = x->unit_at[set + 1] - x->unit_at[set];
    if (!hi || u[0].first > r) return NULL;
    while (hi - lo > 1) {                                             /* the last unit that begins at or before r */
        const uint64_t m = lo + (hi - lo) / 2;
        if (u[m].first <= r) lo = m; else hi = m;
    }
    return r - u[lo].first < u[lo].n ? &u[lo] : NULL;
}
/* row id r inside a unit -> at */
static int plk_at_unit(Plk *p, const PlkUnit *u, uint64_t r, PlkAt *at) {
    const PlkState *s = &p->st;
    at->x = r - u->first;
    at->local = PLK_NONE64;
    if (u->group == PLK_NONE32) {
        const PlkTile *y = &PLK_ROWS(s, PLK_SEC_TILES, PlkTile)[u->idx];
        plk_at_tile(p, u->idx, at);
        at->group = PLK_NONE32;
        at->local = y->first_local + at->x;
        return PLK_AT_ROW;
    }
    const PlkGroup *g = &PLK_ROWS(s, PLK_SEC_GROUPS, PlkGroup)[u->group];
    at->group = u->group;
    if (g->kind == PLK_GROUP_MAP) {                                   /* owner[x] stands in the map file: the caller reads it, then plk_at_map */
        at->file = PLK_NONE64; at->tile = PLK_NONE32; at->set = g->set; at->slot = PLK_NONE32;
        at->db = at->table = PLK_NONE32; at->image_off = at->image_len = 0;
        return PLK_AT_MAP;
    }
    PtnShuffle sh;
    char e[80];
    if (ptn_shuffle_init(&sh, g->seed, g->n, e, sizeof e)) return VU_E_CORRUPT;      /* n >= 1 was checked */
    const uint64_t y = ptn_shuffle(&sh, at->x);
    const uint32_t tile = plk_slot_of_place(p, g, y);
    const PlkTile *t = &PLK_ROWS(s, PLK_SEC_TILES, PlkTile)[tile];
    plk_at_tile(p, tile, at);
    at->local = t->first_local + (y - t->first_row);
    return PLK_AT_ROW;
}
int plk_at(Plk *p, uint32_t table, uint64_t row_id, uint32_t column, PlkAt *at) {
    memset(at, 0, sizeof *at);
    const int64_t set = plk_set_of(p, table, column);
    if (set < 0) return VU_E_NOTFOUND;
    const PlkUnit *u = plk_unit_of(plk_ix(p), (uint64_t)set, row_id);
    if (!u) return VU_E_NOTFOUND;
    at->k = PLK_NONE64;
    return plk_at_unit(p, u, row_id, at);
}
int plk_at_map(Plk *p, PlkAt *at, uint32_t slot, uint64_t before, uint64_t rank) {
    const PlkState *s = &p->st;
    if (at->group >= s->sec[PLK_SEC_GROUPS].rows) return VU_E_ARG;
    const PlkGroup *g = &PLK_ROWS(s, PLK_SEC_GROUPS, PlkGroup)[at->group];
    if (slot >= g->files) return VU_E_CORRUPT;                        /* the map file names a slot the group does not have */
    const uint32_t tile = g->first_tile + slot;
    const PlkTile *t = &PLK_ROWS(s, PLK_SEC_TILES, PlkTile)[tile];
    if (before > t->row_ids || rank >= t->row_ids - before) return VU_E_CORRUPT;
    const uint64_t x = at->x, k = at->k;
    plk_at_tile(p, tile, at);
    at->x = x; at->k = k;
    at->local = t->first_local + before + rank;
    return PLK_AT_ROW;
}
int plk_at_number(Plk *p, uint32_t table, uint64_t row_number, uint32_t column, PlkAt *at) {
    memset(at, 0, sizeof *at);
    const int64_t set = plk_set_of(p, table, column);
    if (set < 0) return VU_E_NOTFOUND;
    const PlkIx *x = plk_ix(p);
    const PlkUnit *u = x->unit + x->unit_at[set];
    uint64_t lo = 0, hi = x->unit_at[set + 1] - x->unit_at[set];
    while (lo < hi) {                                                 /* the first unit whose live rows reach beyond row_number */
        const uint64_t m = lo + (hi - lo) / 2;
        if (u[m].before + u[m].live <= row_number) lo = m + 1; else hi = m;
    }
    if (lo == x->unit_at[set + 1] - x->unit_at[set]) return VU_E_NOTFOUND;
    const PlkUnit *w = &u[lo];
    const uint64_t k = row_number - w->before;
    if (w->group == PLK_NONE32) {                                     /* the k-th live row of the tile: the file knows which one (row of its first local id + k) */
        plk_at_tile(p, w->idx, at);
        at->group = PLK_NONE32;
        at->local = PLK_NONE64; at->k = k; at->x = PLK_NONE64;
        return PLK_AT_ROW;
    }
    if (w->live != w->n) {                                            /* a group with deleted rows: which row is the k-th, the 'blocks' of its map say */
        at->group = w->group; at->k = k;
        at->file = PLK_NONE64; at->tile = PLK_NONE32; at->set = (uint32_t)set; at->slot = PLK_NONE32; at->x = PLK_NONE64; at->local = PLK_NONE64;
        at->db = at->table = PLK_NONE32;
        return PLK_AT_MAP;
    }
    const int rc = plk_at_unit(p, w, w->first + k, at);               /* no row deleted: the k-th row is x = k */
    at->k = k;
    return rc;
}
uint64_t plk_row_id(Plk *p, uint32_t tile, uint64_t local) {
    const PlkState *s = &p->st;
    if (tile >= s->sec[PLK_SEC_TILES].rows) return PLK_NONE64;
    const PlkTile *t = &PLK_ROWS(s, PLK_SEC_TILES, PlkTile)[tile];
    if (local < t->first_local || local - t->first_local >= t->row_ids) return PLK_NONE64;
    if (t->group == PLK_NONE32) return t->first_row + (local - t->first_local);
    const PlkGroup *g = &PLK_ROWS(s, PLK_SEC_GROUPS, PlkGroup)[t->group];
    if (g->kind != PLK_GROUP_FORMULA) return PLK_NONE64;              /* a map: only the map file knows */
    PtnShuffle sh;
    char e[80];
    if (ptn_shuffle_init(&sh, g->seed, g->n, e, sizeof e)) return PLK_NONE64;
    const uint64_t x = ptn_unshuffle(&sh, t->first_row + (local - t->first_local));      /* place -> x, backwards */
    return x == UINT64_MAX ? PLK_NONE64 : g->first_row + x;
}

/* ================================================================ 12. zones and places */

/* the zone rows of (tile, column): -> the first place in x->zones, *n of them */
static uint64_t plk_zones_of(const Plk *p, const PlkIx *x, uint32_t tile, uint32_t column, uint64_t *n) {
    const PlkZone *z = PLK_ROWS(&p->st, PLK_SEC_ZONES, PlkZone);
    uint64_t lo = 0, hi = x->nzones;
    while (lo < hi) {
        const uint64_t m = lo + (hi - lo) / 2;
        const PlkZone *q = &z[x->zones[m]];
        if (q->tile < tile || (q->tile == tile && q->column < column)) lo = m + 1; else hi = m;
    }
    uint64_t e = lo;
    while (e < x->nzones && z[x->zones[e]].tile == tile && z[x->zones[e]].column == column) e++;
    *n = e - lo;
    return lo;
}
static int plk_le(uint32_t kind, uint64_t a, uint64_t b) { return plk_zone_order(kind, a, b); }
int plk_zone_may_range(Plk *p, uint32_t tile, uint32_t column, uint32_t kind, uint64_t least, uint64_t most) {
    const PlkIx *x = plk_ix(p);
    const PlkZone *z = PLK_ROWS(&p->st, PLK_SEC_ZONES, PlkZone);
    uint64_t n;
    const uint64_t at = plk_zones_of(p, x, tile, column, &n);
    if (!n) return 1;                                                 /* no zone: the file is read */
    if (kind == PLK_ZONE_F64) {                                       /* NaN: maybe */
        double a, b;
        memcpy(&a, &least, 8); memcpy(&b, &most, 8);
        if (a != a || b != b) return 1;
    }
    for (uint64_t k = 0; k < n; k++) {
        const PlkZone *q = &z[x->zones[at + k]];
        if (q->kind != kind) return 1;                                /* another kind of value: no judgement */
        if (kind == PLK_ZONE_F64) { double a, b; memcpy(&a, &q->least, 8); memcpy(&b, &q->most, 8); if (a != a || b != b) return 1; }
        if (plk_le(kind, q->least, most) && plk_le(kind, least, q->most)) return 1;      /* the two ranges meet */
    }
    return 0;
}
int plk_zone_may(Plk *p, uint32_t tile, uint32_t column, uint32_t kind, uint64_t value) { return plk_zone_may_range(p, tile, column, kind, value, value); }
int plk_place(Plk *p, uint32_t tile, uint32_t column, uint64_t local, const PlkPlace **out) {
    const PlkIx *x = plk_ix(p);
    const PlkPlace *pl = PLK_ROWS(&p->st, PLK_SEC_PLACES, PlkPlace);
    *out = NULL;
    uint64_t lo = 0, hi = x->nplaces;
    while (lo < hi) {                                                 /* the first place behind (tile, column, local) */
        const uint64_t m = lo + (hi - lo) / 2;
        const PlkPlace *q = &pl[x->places[m]];
        if (q->tile < tile || (q->tile == tile && (q->column < column || (q->column == column && q->first_local <= local)))) lo = m + 1; else hi = m;
    }
    if (!lo) return VU_E_NOTFOUND;
    const PlkPlace *q = &pl[x->places[lo - 1]];                       /* the last block that begins at or before local */
    if (q->tile != tile || q->column != column) return VU_E_NOTFOUND;
    *out = q;
    return VU_OK;
}

/* ================================================================ 14. where new rows go */

/* the local ids of one table of a file reach up to here */
static uint64_t plk_local_end(const Plk *p, uint32_t file, uint32_t db, uint32_t table) {
    const PlkTile *ti = PLK_ROWS(&p->st, PLK_SEC_TILES, PlkTile);
    uint64_t end = 0;
    for (uint64_t i = 0; i < p->st.sec[PLK_SEC_TILES].rows; i++)
        if (ti[i].file == file && ti[i].db == db && ti[i].table == table && ti[i].first_local + ti[i].row_ids > end) end = ti[i].first_local + ti[i].row_ids;
    return end;
}
void plk_new_tile(Plk *p, uint32_t set, uint64_t file, uint64_t first_local, uint64_t n, PlkTile *tile) {
    const PlkState *s = &p->st;
    memset(tile, 0, sizeof *tile);
    tile->file = (uint32_t)file; tile->set = set;
    tile->first_row = set < s->sec[PLK_SEC_SETS].rows ? PLK_ROWS(s, PLK_SEC_TABLES, PlkTable)[PLK_ROWS(s, PLK_SEC_SETS, PlkSet)[set].table].next_row : 0;
    tile->row_ids = n; tile->rows = n; tile->first_local = first_local;
    tile->db = tile->table = PLK_NONE32;
    tile->group = tile->slot = PLK_NONE32;
}
int plk_append_where(Plk *p, uint32_t set, uint64_t n, uint64_t bytes, PlkTile *tile, int *extend, uint64_t *row) {
    const PlkState *s = &p->st;
    *extend = 0; *row = PLK_NONE64;
    if (set >= s->sec[PLK_SEC_SETS].rows || !n) return 0;
    const PlkIx *x = plk_ix(p);
    const uint64_t nu = x->unit_at[set + 1] - x->unit_at[set];
    if (!nu) return 0;
    const PlkUnit *u = &x->unit[x->unit_at[set] + nu - 1];           /* the last stretch of row ids */
    if (u->group != PLK_NONE32) return 0;                             /* rows appended behind a group are a tile of their own, in a file the caller picks */
    const PlkTile *t = &PLK_ROWS(s, PLK_SEC_TILES, PlkTile)[u->idx];
    const PlkFile *f = &PLK_ROWS(s, PLK_SEC_FILES, PlkFile)[t->file];
    const PlkTable *tb = &PLK_ROWS(s, PLK_SEC_TABLES, PlkTable)[PLK_ROWS(s, PLK_SEC_SETS, PlkSet)[set].table];
    if (f->flags & (PLK_FILE_SEALED | PLK_FILE_REMOVED | PLK_FILE_COPY)) return 0;
    if (s->head.limit_bytes && (f->size > s->head.limit_bytes || bytes > s->head.limit_bytes - f->size)) return 0;
    if (s->head.limit_rows) {
        const PlkTile *ti = PLK_ROWS(s, PLK_SEC_TILES, PlkTile);
        uint64_t rows = 0;
        for (uint64_t i = 0; i < s->sec[PLK_SEC_TILES].rows; i++) if (ti[i].file == t->file && ti[i].set == set) rows += ti[i].row_ids;
        if (rows > s->head.limit_rows || n > s->head.limit_rows - rows) return 0;
    }
    const uint64_t lend = plk_local_end(p, t->file, t->db, t->table);
    if (t->first_row + t->row_ids == tb->next_row && t->first_local + t->row_ids == lend) {      /* right behind the last tile, in rows and in local ids: it grows */
        *tile = *t;
        tile->row_ids += n; tile->rows += n;
        *extend = 1; *row = u->idx;
        return 1;
    }
    plk_new_tile(p, set, t->file, lend, n, tile);
    tile->db = t->db; tile->table = t->table;
    return 1;
}

#undef PLK_ROWS
#undef PLK_UP8
#undef PLK_CEIL
#undef PLK_BIG_ENDIAN
#endif
