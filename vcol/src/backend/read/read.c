/* read/read.c: reading a version 5 file: every number in it is checked before use. Part of vcol.c, which includes it. */

/* Reading a version 5 file: see w5read.h. A file is untrusted: every number in it is checked before use. */

enum { VALUES, VALID, ENDS, UNITS, INDEX, UNIQUE, PATH, SKELETON, SHAPE, ORDER, KEYS, BASE, DELTA, STEP, FORMAT, LINK, REACH, KIND, SLOT, KEY, NODES, EDGES, SOURCE, TARGET, OUTS, INS, BACK, DIRECTED, MEMBERS, NODE, SIDE, DEPTH, PARTS, REF, RUNS = 37,
       EVENTS = 47, FUNCTIONS, VARIABLES, IS, ENTER, STAY, EXIT, RULE, EVENT, VALUE, AFTER, GUARD, ACTION, PRIORITY, INTERNAL, ABOUT, FOR,
       NROLES = W5R_INNER + 1, NFAST = LINK };                       /* from 64 on: utils/graphs/code.c, by their names in vcol.h */
#define T_TEXT 0x90
#define T_JSON 0xEA
#define T_YAML 0xEB
#define T_AV 0xE7
#define T_TABLE 0xEC
#define T_TREE 0xED
#define T_GRAPH 0xEE
#define T_MACHINE 0xEF
#define T_CODE 0xF0
#define T_DEC 0xC0004000u

typedef struct { uint8_t *lb; uint64_t *le; uint8_t *ok; uint32_t n; int done; uint8_t *state; int64_t *number; } Levels;      /* state, number: only of an enum; number NULL: it has none */
struct W5R {
    V5File *f;
    uint64_t rows; int mode;
    uint32_t ncol, nsp;
    V5Col *c;
    uint64_t (*sp)[3];
    int32_t *rd_kid;                  /* rd_kid[i * NFAST + role]: the first child of column i with that role, -1; roles from NFAST on are looked for */
    uint32_t *kids, *kstart;       /* children of column i: kids[kstart[i] .. kstart[i + 1]) */
    uint32_t *named, nnamed;
    struct FindKeep *keep; uint64_t kept;      /* what a search has unpacked, by stored column, and how large it is */
    W5Map names;                   /* the names of a table with many of them, else empty */
    int64_t cluster, order;
    Levels *lv;
    uint32_t next;
    const V5Table *tab;            /* in a file with a table list: the table that this handle reads. rows, named, cluster, order, mode and the records are those of the table, the columns those of the file */
    const uint8_t *xtn; uint64_t xlen;
    uint32_t *xmap;                /* the numbers of the records of tab, or NULL: all */
    uint8_t *bytes;                /* its image, when it is not read from a file */
    int judge;                     /* a safe file that is read in parts: what one piece of it cannot show is checked on the values */
    uint8_t *lepton;               /* columns whose JPEG files may be Lepton files (extension vcol.lepton), or NULL */
    uint8_t *jpeg;                 /* columns in which an older Vcol may have packed JPEG files (extension vcol.jpeg), or NULL */
};

static inline int rd_fail(char *err, size_t errlen, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (err && errlen) vsnprintf(err, errlen, f, a);
    va_end(a);
    return -1;
}
#define NEED(ok, msg) do { if (!(ok)) return rd_fail(err, errlen, "%s", msg); } while (0)
static inline void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *xcalloc(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }
static inline void *xrealloc(void *q, size_t n) { void *p = realloc(q, n ? n : 1); if (!p) { fputs("vcol: out of memory\n", stderr); abort(); } return p; }

static inline int is_media(uint32_t d) { return d >= 0xE1 && d <= 0xE6; }
/* the number of a format, as W5Val.formats has it */
static uint8_t file_form(uint32_t d, const uint8_t *p, uint64_t n) { if (d != W5T_VCOL) return w5_format_of(p, n); const uint8_t use = hdr_use(p, n, NULL); return use ? (uint8_t)(W5_USE + use) : 255; }
static inline int rd_kid(const W5R *r, uint32_t i, int role) {
    if (role < NFAST) return r->rd_kid[(uint64_t)i * NFAST + role];
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) if (r->c[r->kids[q]].role == role) return (int)r->kids[q];
    return -1;
}
static inline const uint8_t *label_of(const W5R *r, uint32_t i, uint32_t *n) {
    const V5Col *c = &r->c[i];
    uint32_t s = c->name_len;
    while (s && c->name[s - 1]) s--;
    *n = c->name_len - s;
    return c->name + s;
}
static inline const uint8_t *tail_of(const W5R *r, uint32_t i, uint32_t *n) {
    const V5Col *c = &r->c[i];
    *n = c->extra_len - 4 * c->rank;
    return c->extra + 4 * c->rank;
}
static inline uint32_t rd_shape_of(const W5R *r, uint32_t i, uint32_t *s) {
    const V5Col *c = &r->c[i];
    for (uint32_t k = 0; k < c->rank && k < 8; k++) memcpy(&s[k], c->extra + 4 * k, 4);
    return c->rank;
}
/* the settings of a column (its tail as a JSON object) into d -> root node, -1 none, -2 bad */
static inline int64_t meta(const W5R *r, uint32_t i, WJDoc *d) {
    uint32_t n;
    const uint8_t *t = tail_of(r, i, &n);
    if (!n) return -1;
    int64_t x = wj_parse(d, t, n);
    if (x < 0 || d->node[x].t != WJ_OBJ) return -2;
    return x;
}
static inline int64_t meta_get(const WJDoc *d, int64_t o, const char *key) {
    if (o < 0) return -1;
    uint64_t *k, *v;
    uint32_t m = wj_items(d, (uint64_t)o, &k, &v);
    int64_t got = -1;
    size_t kl = strlen(key);
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == kl && !memcmp(d->text + d->node[k[j]].v.s.a, key, kl)) got = (int64_t)v[j];
    free(k); free(v);
    return got;
}
static inline int elem_info(uint32_t e, int *w, char *k) {
    switch (e) {
    case 0x30: *w = 1; *k = 'b'; return 1;
    case 0x40: *w = 1; *k = 'i'; return 1; case 0x41: *w = 2; *k = 'i'; return 1; case 0x42: *w = 4; *k = 'i'; return 1; case 0x43: *w = 8; *k = 'i'; return 1;
    case 0x50: *w = 1; *k = 'u'; return 1; case 0x51: *w = 2; *k = 'u'; return 1; case 0x52: *w = 4; *k = 'u'; return 1; case 0x53: *w = 8; *k = 'u'; return 1;
    case 0x61: *w = 2; *k = 'f'; return 1; case 0x62: *w = 4; *k = 'f'; return 1; case 0x63: *w = 8; *k = 'f'; return 1;
    case 0x70: *w = 1; *k = 'u'; return 1; case 0x71: *w = 2; *k = 'u'; return 1; case 0x72: *w = 4; *k = 'u'; return 1;
    }
    return 0;
}
static inline uint64_t get_u(const uint8_t *p, int w) { uint64_t v = 0; memcpy(&v, p, (size_t)w); return v; }

/* ---------------------------------------------------------------- opening */

static int tree_rules(W5R *r, uint32_t i, char *err, size_t errlen);         /* utils/graphs/tree.c */
static int tree_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
static int graph_rules(W5R *r, uint32_t i, char *err, size_t errlen);        /* utils/graphs/graph.c */
static int machine_rules(W5R *r, uint32_t i, char *err, size_t errlen);      /* utils/statemachine/statemachine.c */
static int machine_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
static int graph_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
static int code_rules(W5R *r, uint32_t i, char *err, size_t errlen);         /* utils/graphs/code.c */
static int struct_rules(W5R *r, uint32_t i, char *err, size_t errlen);       /* table/structs.c */
static int struct_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
static int enum_levels(const uint8_t *b, uint32_t n, Levels *l, char *err, size_t errlen);
static int code_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);
/* parts, runs and ref: all three, below a column with one value per row of the nodes, edges or parts of a tree, a graph or a state machine (or below its validity or index column) */
static const char *run_rules(const W5R *r, uint32_t i) {
    const V5Col *c = &r->c[i];
    uint32_t at = i, tl;
    if (c->role == VALID || c->role == INDEX) at = c->parent;
    const uint32_t up = at == V5_NONE ? V5_NONE : r->c[at].parent;
    if (up == V5_NONE || r->c[at].role == VALID || r->c[at].role == ENDS || (r->c[up].dtype != T_TREE && !(r->c[up].dtype == T_TABLE && (r->c[up].role == NODES || r->c[up].role == EDGES || r->c[up].role == MEMBERS || (r->c[up].role >= EVENTS && r->c[up].role <= VARIABLES)))))
        return "runs in a column that cannot have them";
    if (r->c[at].space != c->space || !c->elem || c->rank || c->parts) return "runs in a column that cannot have them";
    const int part = rd_kid(r, i, PARTS), run = rd_kid(r, i, RUNS), ref = rd_kid(r, i, REF);
    if (part < 0 || run < 0 || ref < 0) return "runs need parts, runs and ref";
    const int all[3] = {part, run, ref};
    for (int z = 0; z < 3; z++) {
        const V5Col *k = &r->c[all[z]];
        (void)tail_of(r, (uint32_t)all[z], &tl);
        if (k->dtype != k->elem || k->rank || tl || k->nulls || r->kstart[all[z]] != r->kstart[all[z] + 1] || k->space >= r->nsp || r->sp[k->space][0] != c->space || (z ? k->elem != 0x52 && k->elem != 0x53 : k->elem != c->elem)) return "bad runs of a column";
    }
    return r->c[run].space != r->c[ref].space || (c->rows && !r->c[run].rows) ? "bad runs of a column" : NULL;
}
static inline int check_col(W5R *r, uint32_t i, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    uint32_t d = c->dtype, by[NROLES] = {0};
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) by[r->c[r->kids[q]].role < NROLES ? r->c[r->kids[q]].role : 0]++;
    static const int once[] = {VALID, ENDS, INDEX, UNIQUE, SKELETON, SHAPE, KEYS, BASE, DELTA, STEP, FORMAT, PARTS, RUNS, REF};
    for (unsigned j = 0; j < sizeof once / sizeof *once; j++) NEED(by[once[j]] <= 1, "a column has two children of one kind");
    int64_t space_of = -1;
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        uint32_t n = r->kids[q];
        const V5Col *k = &r->c[n];
        switch (k->role) {
        case ENDS: {
            NEED((k->elem == 0x53 && !k->rank && k->space == c->space) || c->role == KEYS, "bad ends column");
            int64_t found = -1; int many = 0;
            for (uint32_t s = 0; s < r->nsp; s++) if (r->sp[s][2] == n) { if (found >= 0) many = 1; found = s; }
            NEED(found >= 0 && !many && k->elem == 0x53 && !k->rank, "bad ends column");
            space_of = found;
            break;
        }
        case VALID: NEED(k->elem == 0x50 && !k->rank && k->space == c->space, "bad validity column"); break;
        case FORMAT: NEED(k->elem == 0x50 && !k->rank && k->space == c->space && (is_media(d) || d == W5T_VCOL) && !c->elem, "bad format column"); break;
        case INDEX: NEED((k->elem == 0x50 || k->elem == 0x51 || k->elem == 0x52) && !k->rank && k->space == c->space, "bad index column"); break;
        case BASE: case DELTA: case STEP: {
            int base = rd_kid(r, i, BASE);
            NEED(k->elem == (k->role == STEP ? 0x40u : 0x52u) && !k->rank && k->space < r->nsp && r->sp[k->space][0] == c->space && by[UNIQUE] && by[BASE] && by[DELTA] && by[STEP]
                 && base >= 0 && k->space == r->c[base].space, "bad patch column");
            break;
        }
        case SHAPE: NEED(k->elem == 0x52 && k->rank == 1 && k->space == c->space, "bad shape column"); break;
        case PATH: case SKELETON: case KEYS: NEED(k->space == c->space, "bad document column"); break;
        }
    }
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
        const V5Col *k = &r->c[r->kids[q]];
        if (k->role == UNITS) NEED(space_of >= 0 ? k->space == (uint64_t)space_of : (k->space < r->nsp && r->sp[k->space][0] == c->space), "units are in the wrong row space");
    }
    NEED(by[INDEX] == by[UNIQUE], "an index needs unique values");
    if (d == T_TREE) return tree_rules(r, i, err, errlen);
    if (d == T_GRAPH) return graph_rules(r, i, err, errlen);
    if (d == T_MACHINE) return machine_rules(r, i, err, errlen);
    if (d == T_CODE) return code_rules(r, i, err, errlen);
    if (d == T_TABLE && (c->role == NODES || c->role == EDGES || c->role == MEMBERS || (c->role >= EVENTS && c->role <= VARIABLES) || (c->role >= W5R_METHODS && c->role <= W5R_CONSTANTS))) return 0;      /* its graph, machine or code looks at it */
    if (by[PARTS] || by[RUNS] || by[REF]) { const char *no = run_rules(r, i); if (no) return rd_fail(err, errlen, "%s", no); }
    for (int q = LINK; q < NROLES; q++) NEED(!by[q] || q == PARTS || q == RUNS || q == REF, "a part of a tree, a graph or a machine outside of one");
    int stored = c->width && (c->parts || !c->rows || by[RUNS]);
    if (W5T_IS_STRUCT(d)) return struct_rules(r, i, err, errlen);
    if (d == W5T_BYTE) {
        const V5Col *u = by[UNIQUE] ? &r->c[rd_kid(r, i, UNIQUE)] : c;
        NEED(c->elem == 0x50 && c->rank <= 1 && c->width && c->width <= 1 << 24 && !by[ENDS] && !by[UNITS] && !by[BASE], "bad column of bytes");
        NEED(by[UNIQUE] ? !c->parts && u->dtype == W5T_BYTE && u->elem == 0x50 && u->rank == c->rank && u->width == c->width && r->sp[u->space][0] == c->space : stored, "bad column of bytes");
        return 0;
    }
    if (d == W5T_ENUM) { NEED(stored && !c->rank && c->elem >= 0x50 && c->elem <= 0x52 && !by[INDEX], "bad column of an enum"); return 0; }
    int simple = (d < 0xE0 && d != T_TEXT && d != W5T_BYTES) || d >= T_DEC || d == 0xE8 || d == 0xE9;
    if (simple && c->role != KEYS && !(d == 0x43 && by[INDEX] && by[UNIQUE])) {
        NEED(stored, "a column has no data");
        NEED(d == 0xE8 || d == 0xE9 ? c->elem == 0x50 || c->elem == 0x51 : c->elem == (d >= T_DEC ? 0x43 : d), "a column does not hold the type its column table says");
    }
    NEED(d < T_DEC || !c->rank, "bad decimal column");
    return 0;
}

/* "3 tables, name one of them: 'a', 'b', 'c'" */
static void tables_say(const V5File *f, char *out, size_t cap) {
    const V5Table *t;
    const uint32_t n = v5_tables(f, &t);
    size_t at = (size_t)snprintf(out, cap, "%u tables, name one of them:", n);
    for (uint32_t k = 0; k < n && at < cap; k++) {
        if (k == 12 || at + t[k].name_len + 12 > cap) { snprintf(out + at, cap - at, " .."); return; }
        at += (size_t)snprintf(out + at, cap - at, "%s '%.*s'", k ? "," : "", (int)t[k].name_len, t[k].name);
    }
}
/* want: the id of a table, -1: the only one */
static inline W5R *opened(V5File *f, int64_t want, char *err, size_t errlen) {
    if (!f) return NULL;
    const V5Table *tabs, *tab = NULL;
    const uint32_t ntab = v5_tables(f, &tabs);
    for (uint32_t k = 0; k < ntab; k++) {
        if (!wj_utf8(tabs[k].name, tabs[k].name_len)) { rd_fail(err, errlen, "the name of a table is not UTF-8"); v5_close(f); return NULL; }
        if (tabs[k].id == want || (want < 0 && ntab == 1)) tab = &tabs[k];
    }
    if (!tab && (ntab || want >= 0)) {
        char say[400];
        tables_say(f, say, sizeof say);
        if (want >= 0) rd_fail(err, errlen, "there is no table with the number %lld in the file", (long long)want);
        else rd_fail(err, errlen, "the file holds %s", say);
        v5_close(f);
        return NULL;
    }
    const uint32_t lo = tab ? tab->first : 0, hi = tab ? tab->first + tab->ncols : V5_NONE;
    W5R *r = (W5R *)xcalloc(sizeof *r);
    r->f = f;
    uint64_t in[8];
    v5_info(f, in);
    r->tab = tab;
    if (tab) { in[0] = tab->rows; in[5] = tab->content; in[6] = tab->cluster; in[7] = tab->order; }
    r->rows = in[0]; r->ncol = (uint32_t)in[1]; r->nsp = (uint32_t)in[3]; r->mode = (int)in[5];
    r->c = (V5Col *)xcalloc((r->ncol + 1) * sizeof *r->c);
    r->sp = (uint64_t(*)[3])xcalloc((r->nsp + 1) * sizeof *r->sp);
    for (uint32_t i = 0; i < r->ncol; i++) v5_col(f, i, &r->c[i]);
    for (uint32_t s = 0; s < r->nsp; s++) v5_space(f, s, r->sp[s]);
    r->rd_kid = (int32_t *)xmalloc(((uint64_t)r->ncol * NFAST + 1) * 4);
    memset(r->rd_kid, 0xFF, ((uint64_t)r->ncol * NFAST + 1) * 4);
    r->kstart = (uint32_t *)xcalloc(((uint64_t)r->ncol + 2) * 4);
    r->kids = (uint32_t *)xcalloc(((uint64_t)r->ncol + 1) * 4);
    for (uint32_t i = 0; i < r->ncol; i++) if (r->c[i].parent != V5_NONE) r->kstart[r->c[i].parent + 1]++;
    for (uint32_t i = 0; i < r->ncol; i++) r->kstart[i + 1] += r->kstart[i];
    uint32_t *at = (uint32_t *)xcalloc(((uint64_t)r->ncol + 1) * 4);
    for (uint32_t i = 0; i < r->ncol; i++) {
        uint32_t p = r->c[i].parent;
        if (p == V5_NONE) continue;
        r->kids[r->kstart[p] + at[p]++] = i;
        if (r->c[i].role < NFAST && r->rd_kid[(uint64_t)p * NFAST + r->c[i].role] < 0) r->rd_kid[(uint64_t)p * NFAST + r->c[i].role] = (int32_t)i;
    }
    free(at);
    r->named = (uint32_t *)xcalloc(((uint64_t)r->ncol + 1) * 4);
    r->lv = (Levels *)xcalloc(((uint64_t)r->ncol + 1) * sizeof *r->lv);
    r->cluster = in[6] == V5_NONE ? -1 : (int64_t)in[6];
    r->order = in[7] == V5_NONE ? -1 : (int64_t)in[7];
    uint32_t given = 0;
    for (uint32_t i = lo; i < r->ncol && i < hi; i++) given += r->c[i].name_len && r->c[i].name[0];
    const int many = given >= W5_MANY_NAMES;
    if (many) w5map_init(&r->names);
    for (uint32_t i = 0; i < r->ncol; i++) {
        const V5Col *c = &r->c[i];
        if (c->name_len && c->name[0]) {
            if (!(r->sp[c->space][0] == V5_NONE && c->parent == V5_NONE && c->role == VALUES)) { rd_fail(err, errlen, "bad column metadata"); goto bad; }
            if (i < lo || i >= hi) { if (!wj_utf8(c->name, c->name_len)) { rd_fail(err, errlen, "a column name is not UTF-8"); goto bad; } if (check_col(r, i, err, errlen)) goto bad; continue; }      /* of another table */
            if (many) { int added; w5map_put(&r->names, c->name, c->name_len, &added); if (!added) { rd_fail(err, errlen, "duplicate column name"); goto bad; } }
            for (uint32_t j = 0; j < r->nnamed && !many; j++) {
                const V5Col *o = &r->c[r->named[j]];
                if (o->name_len == c->name_len && !memcmp(o->name, c->name, c->name_len)) { rd_fail(err, errlen, "duplicate column name"); goto bad; }
            }
            if (!wj_utf8(c->name, c->name_len)) { rd_fail(err, errlen, "a column name is not UTF-8"); goto bad; }
            r->named[r->nnamed++] = i;
        } else if (c->parent == V5_NONE && c->role != ORDER) { rd_fail(err, errlen, "a hidden column has no parent"); goto bad; }
        if (check_col(r, i, err, errlen)) goto bad;
    }
    r->xtn = v5_extra(f, 6, &r->xlen);
    if (r->xtn) {
        uint32_t n;
        memcpy(&n, r->xtn + 4, 4);
        r->next = n;
        if (tab) { r->xmap = (uint32_t *)xmalloc(4ull * n); r->next = 0; }
        for (uint32_t k = 0; k < n; k++) {
            uint32_t flags, of;
            memcpy(&of, r->xtn + 16 + 24 * k, 4); memcpy(&flags, r->xtn + 16 + 24 * k + 4, 4);
            if (tab && (flags & 4 ? of == tab->id : of >= lo && of < hi)) r->xmap[r->next++] = k;
            uint32_t no, nl, col, at, len;
            const uint8_t *rec = r->xtn + 16 + 24 * k, *base = r->xtn + 16 + 24 * n;
            memcpy(&col, rec, 4); memcpy(&no, rec + 8, 4); memcpy(&nl, rec + 12, 4); memcpy(&at, rec + 16, 4); memcpy(&len, rec + 20, 4);
            if (nl == 9 && !memcmp(base + no, "vcol.jpeg", 9)) {
                if (col >= r->ncol || r->c[col].dtype != 0xE1 || r->c[col].elem || rd_kid(r, col, FORMAT) < 0 || len != 1 || base[at] != 1) { rd_fail(err, errlen, "bad or newer vcol.jpeg extension"); goto bad; }
                if (!r->jpeg) r->jpeg = (uint8_t *)xcalloc(r->ncol);
                r->jpeg[col] = 1;
                continue;
            }
            if (nl == 11 && !memcmp(base + no, "vcol.lepton", 11)) {
                if (col >= r->ncol || r->c[col].dtype != 0xE1 || r->c[col].elem || rd_kid(r, col, FORMAT) < 0 || len != 1 || base[at] != 1) { rd_fail(err, errlen, "bad or newer vcol.lepton extension"); goto bad; }
                if (!vcol_lepton_here()) { rd_fail(err, errlen, "the file has JPEG files packed with Lepton, and this library was built without it"); goto bad; }
                if (!r->lepton) r->lepton = (uint8_t *)xcalloc(r->ncol);
                r->lepton[col] = 1;
                continue;
            }
            if (flags & 1) {                                        /* this program knows no other critical extension */
                rd_fail(err, errlen, "the file needs the extension '%.*s', which this program does not know", (int)nl, r->xtn + 16 + 24 * n + no);
                goto bad;
            }
        }
    }
    if (r->cluster >= 0) {
        int found = 0;
        for (uint32_t j = 0; j < r->nnamed; j++) found |= r->named[j] == (uint64_t)r->cluster;
        if (!found) { rd_fail(err, errlen, "bad cluster column"); goto bad; }
    }
    return r;
bad:
    w5r_close(r);
    return NULL;
}
W5R *w5r_open(const char *path, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    return opened(v5_open(path, off, len, profile | V5_KNOWS, err, errlen), -1, err, errlen);
}
W5R *w5r_open_table(const char *path, uint64_t off, uint64_t len, uint32_t id, int profile, char *err, size_t errlen) {
    return opened(v5_open(path, off, len, profile | V5_KNOWS, err, errlen), id, err, errlen);
}
/* a segment. table: 1 + the id of its table, 0: there is no list. A segment may be an image of that table alone, without a list of its own */
static W5R *seg_opened(V5File *f, uint32_t table, char *err, size_t errlen) { return opened(f, table && f && v5_tables(f, NULL) ? (int64_t)table - 1 : -1, err, errlen); }
static W5R *w5r_open_part(int fd, const uint8_t *all, uint64_t size, uint64_t off, uint64_t len, uint32_t table, int profile, char *err, size_t errlen) {
    return seg_opened(v5_open_part(fd, all, size, off, len, profile | V5_KNOWS, err, errlen), table, err, errlen);
}
static W5R *w5r_open_seg(const char *path, uint64_t off, uint64_t len, uint32_t table, int profile, char *err, size_t errlen) {
    return seg_opened(v5_open(path, off, len, profile | V5_KNOWS, err, errlen), table, err, errlen);
}
W5R *w5r_open_buf(const uint8_t *buf, uint64_t len, int profile, char *err, size_t errlen) {
    return opened(v5_open_buf(buf, len, profile | V5_KNOWS, err, errlen), -1, err, errlen);
}
W5R *w5r_open_io(const W5IO *io, uint64_t off, uint64_t len, int profile, char *err, size_t errlen) {
    return opened(v5_open_io(io, off, len, profile | V5_KNOWS, err, errlen), -1, err, errlen);
}
static void find_forget(W5R *r);
void w5r_close(W5R *r) {
    if (!r) return;
    find_forget(r);
    v5_close(r->f);
    for (uint32_t i = 0; i < r->ncol; i++) { free(r->lv[i].lb); free(r->lv[i].le); free(r->lv[i].ok); free(r->lv[i].state); free(r->lv[i].number); }
    free(r->lv); free(r->c); free(r->sp); free(r->rd_kid); free(r->kids); free(r->kstart); free(r->named); w5map_free(&r->names); free(r->lepton); free(r->jpeg); free(r->bytes); free(r->xmap);
    free(r);
}
V5File *w5r_core(W5R *r) { return r->f; }
uint64_t w5r_rows(const W5R *r) { return r->rows; }
int w5r_mode(const W5R *r) { return r->mode; }
uint32_t w5r_ncols(const W5R *r) { return r->nnamed; }
const uint8_t *w5r_name(const W5R *r, uint32_t k, uint32_t *len) { *len = r->c[r->named[k]].name_len; return r->c[r->named[k]].name; }
int64_t w5r_find_name(const W5R *r, const uint8_t *name, uint32_t len) {
    if (r->names.n) return w5map_get(&r->names, name, len);
    for (uint32_t k = 0; k < r->nnamed; k++) { const V5Col *c = &r->c[r->named[k]]; if (c->name_len == len && !memcmp(c->name, name, len)) return k; }
    return -1;
}
uint32_t w5r_dtype(const W5R *r, uint32_t k) { return r->c[r->named[k]].dtype; }
int64_t w5r_cluster(const W5R *r) {
    for (uint32_t k = 0; k < r->nnamed; k++) if ((int64_t)r->named[k] == r->cluster) return k;
    return -1;
}
const char *w5r_type_name(uint32_t d) {
    if (d >= T_DEC) return "decimal";
    switch (d) {
    case 0x30: return "bool";
    case 0x40: return "i1"; case 0x41: return "i2"; case 0x42: return "i4"; case 0x43: return "i8";
    case 0x50: return "u1"; case 0x51: return "u2"; case 0x52: return "u4"; case 0x53: return "u8";
    case 0x61: return "f2"; case 0x62: return "f4"; case 0x63: return "f8";
    case 0x70: case 0x71: case 0x72: return "char";
    case 0x80: case 0x99: return "bytes"; case 0xF1: return "struct"; case 0xF2: return "enum"; case 0xF3: return "vcol";
    case 0xA1: case 0xA2: case 0xA3: case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF: return "complex"; case 0xB0: case 0xB1: case 0xB2: case 0xB3: return "fraction";
    case 0x90: return "text"; case 0xE1: return "image"; case 0xE2: return "video"; case 0xE3: return "audio"; case 0xE4: return "vector"; case 0xE5: return "matrix";
    case 0xE6: return "tensor"; case 0xE7: return "av"; case 0xE8: return "nominal"; case 0xE9: return "ordinal"; case 0xEA: return "json"; case 0xEB: return "yaml"; case 0xEC: return "table"; case 0xED: return "tree"; case 0xEE: return "graph"; case 0xEF: return "machine"; case 0xF0: return "code";
    }
    return "unknown";
}

/* ---------------------------------------------------------------- stored rows */

/* rows of column i, several ranges one after the other -> malloc'ed bytes (rows x width) */
static inline uint8_t *raw(W5R *r, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, uint64_t *got, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    int w; char k;
    if (!c->width || !elem_info(c->elem, &w, &k)) { rd_fail(err, errlen, "a column has no data"); return NULL; }
    uint64_t rows = 0;
    for (uint64_t j = 0; j < n; j++) {
        if (count[j] > c->rows || start[j] > c->rows - count[j]) { rd_fail(err, errlen, "rows out of range"); return NULL; }
        rows += count[j];
    }
    if (rows && c->width > (UINT64_MAX >> 1) / rows) { rd_fail(err, errlen, "too many values"); return NULL; }
    uint64_t len = rows * c->width;
    uint8_t *out = (uint8_t *)big_alloc(len + 8);
    if (!out) { rd_fail(err, errlen, "out of memory"); return NULL; }
    if (len && v5_read(r->f, i, start, count, n, out, len, err, errlen)) { free(out); return NULL; }
    if (got) *got = rows;
    return out;
}
static inline uint8_t *raw1(W5R *r, uint32_t i, uint64_t start, uint64_t count, char *err, size_t errlen) { return raw(r, i, &start, &count, 1, NULL, err, errlen); }

static inline int cmp64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
/* the sorted distinct values of ids, and where each id is in them */
static inline uint64_t rd_distinct(const uint64_t *ids, uint64_t n, uint64_t **out, uint64_t **back) {
    uint64_t *s = (uint64_t *)xmalloc(n * 8 + 8);
    memcpy(s, ids, n * 8);
    qsort(s, n, 8, cmp64);
    uint64_t m = 0;
    for (uint64_t k = 0; k < n; k++) if (!k || s[k] != s[m - 1]) s[m++] = s[k];
    uint64_t *b = (uint64_t *)xmalloc(n * 8 + 8);
    for (uint64_t k = 0; k < n; k++) {
        uint64_t lo = 0, hi = m;
        while (lo < hi) { uint64_t mid = (lo + hi) / 2; if (s[mid] < ids[k]) lo = mid + 1; else hi = mid; }
        b[k] = lo;
    }
    *out = s; *back = b;
    return m;
}
/* sorted distinct rows as ranges */
static inline uint64_t ranges(const uint64_t *ids, uint64_t m, uint64_t **st, uint64_t **ct) {
    uint64_t *s = (uint64_t *)xcalloc(m * 8 + 8), *c = (uint64_t *)xcalloc(m * 8 + 8), n = 0;
    for (uint64_t k = 0; k < m; k++) {
        if (n && s[n - 1] + c[n - 1] == ids[k]) c[n - 1]++;
        else { s[n] = ids[k]; c[n] = 1; n++; }
    }
    *st = s; *ct = c;
    return n;
}
static inline uint8_t *read_rows(W5R *r, uint32_t i, const uint64_t *ids, uint64_t m, char *err, size_t errlen) {
    uint64_t *s, *c, n = ranges(ids, m, &s, &c);
    uint8_t *x = raw(r, i, s, c, n, NULL, err, errlen);
    free(s); free(c);
    return x;
}
/* stored values of an index column as numbers */
static inline uint64_t *numbers_of(W5R *r, uint32_t i, uint64_t start, uint64_t count, char *err, size_t errlen) {
    uint8_t *x = raw1(r, i, start, count, err, errlen);
    if (!x) return NULL;
    int w = (int)r->c[i].width;
    uint64_t *o = (uint64_t *)xmalloc(count * 8 + 8);
    for (uint64_t k = 0; k < count; k++) o[k] = get_u(x + k * w, w);
    free(x);
    return o;
}

/* like raw, for a column that may be an index into unique rows (with patches: base + step x delta) */
static inline uint8_t *rd_rows_of(W5R *r, uint32_t i, uint64_t start, uint64_t count, uint64_t *width, char *err, size_t errlen) {
    int x = rd_kid(r, i, INDEX);
    if (x < 0) { *width = r->c[i].width; return raw1(r, i, start, count, err, errlen); }
    int u = rd_kid(r, i, UNIQUE), b = rd_kid(r, i, BASE);
    uint64_t *idx = numbers_of(r, (uint32_t)x, start, count, err, errlen);
    if (!idx) return NULL;
    uint64_t *ids, *back, m = rd_distinct(idx, count, &ids, &back);
    free(idx);
    const V5Col *uc = &r->c[u];
    uint64_t n = uc->rows, w = uc->width;
    *width = w;
    uint8_t *out = NULL;
    if (b < 0 || !m || ids[m - 1] < n) {
        if (m && ids[m - 1] >= n) { free(ids); free(back); rd_fail(err, errlen, "an index is out of range"); return NULL; }
        uint8_t *rows = read_rows(r, (uint32_t)u, ids, m, err, errlen);
        if (rows) {
            out = (uint8_t *)xmalloc(count * w + 8);
            for (uint64_t k = 0; k < count; k++) memcpy(out + k * w, rows + back[k] * w, w);
            free(rows);
        }
        free(ids); free(back);
        return out;
    }
    uint64_t near = 0;
    while (near < m && ids[near] < n) near++;
    uint64_t far = m - near;
    uint64_t *fr = (uint64_t *)xmalloc(far * 8 + 8);
    for (uint64_t k = 0; k < far; k++) fr[k] = ids[near + k] - n;
    int dl = rd_kid(r, i, DELTA), st = rd_kid(r, i, STEP);
    uint8_t *base = NULL, *delta = NULL, *step = NULL;
    if (fr[far - 1] >= r->c[b].rows) { rd_fail(err, errlen, "an index is out of range"); goto done; }
    base = read_rows(r, (uint32_t)b, fr, far, err, errlen);
    delta = base ? read_rows(r, (uint32_t)dl, fr, far, err, errlen) : NULL;
    step = delta ? read_rows(r, (uint32_t)st, fr, far, err, errlen) : NULL;
    if (!step) goto done;
    /* base and delta of the far ones are stored rows: they are rows of u */
    {
        uint64_t all = near + 2 * far;
        uint64_t *want = (uint64_t *)xmalloc(all * 8 + 8);
        memcpy(want, ids, near * 8);
        for (uint64_t k = 0; k < far; k++) { uint32_t v; memcpy(&v, base + 4 * k, 4); want[near + k] = v; memcpy(&v, delta + 4 * k, 4); want[near + far + k] = v; }
        uint64_t *wu, *wb, wm = rd_distinct(want, all, &wu, &wb);
        if (wm && wu[wm - 1] >= n) { free(want); free(wu); free(wb); rd_fail(err, errlen, "a patch points to nothing"); goto done; }
        uint8_t *rows = read_rows(r, (uint32_t)u, wu, wm, err, errlen);
        if (rows) {
            int ew; char ek;
            if (!elem_info(uc->elem, &ew, &ek)) ew = 1;
            uint8_t *vals = (uint8_t *)xmalloc(m * w + 8);              /* the value of every distinct id */
            for (uint64_t k = 0; k < near; k++) memcpy(vals + k * w, rows + wb[k] * w, w);
            for (uint64_t k = 0; k < far; k++) {
                const uint8_t *a = rows + wb[near + k] * w, *d = rows + wb[near + far + k] * w;
                uint64_t s = (uint64_t)(int64_t)(int8_t)step[k];
                uint8_t *o = vals + (near + k) * w;
                for (uint64_t e = 0; e + (uint64_t)ew <= w; e += (uint64_t)ew) {
                    uint64_t v = get_u(a + e, ew) + get_u(d + e, ew) * s;
                    memcpy(o + e, &v, (size_t)ew);
                }
            }
            out = (uint8_t *)xmalloc(count * w + 8);
            for (uint64_t k = 0; k < count; k++) memcpy(out + k * w, vals + back[k] * w, w);
            free(vals); free(rows);
        }
        free(want); free(wu); free(wb);
    }
done:
    free(base); free(delta); free(step); free(fr); free(ids); free(back);
    return out;
}

/* where the items of rows [start, start + count) lie in the child space: begin and number per row */
static inline int spans(W5R *r, uint32_t i, uint64_t start, uint64_t count, uint64_t **begin, uint64_t **num, char *err, size_t errlen) {
    int e = rd_kid(r, i, ENDS);
    *begin = *num = NULL;
    NEED(e >= 0, "a column has no ends");
    uint64_t lead = start > 0, *x = numbers_of(r, (uint32_t)e, start - lead, count + lead, err, errlen);
    if (!x) return -1;
    uint64_t room = 0;
    for (uint32_t s = 0; s < r->nsp; s++) if (r->sp[s][2] == (uint64_t)e) room = r->sp[s][1];
    uint64_t *b = (uint64_t *)xmalloc(count * 8 + 8), *n = (uint64_t *)xmalloc(count * 8 + 8), prev = lead ? x[0] : 0;
    for (uint64_t k = 0; k < count; k++) {
        uint64_t stop = x[k + lead];
        if (stop < prev || stop > room) { free(x); free(b); free(n); return rd_fail(err, errlen, "bad ends column"); }
        b[k] = prev; n[k] = stop - prev; prev = stop;
    }
    free(x);
    *begin = b; *num = n;
    return 0;
}

static inline uint8_t *valid_of(W5R *r, uint32_t i, uint64_t start, uint64_t count, char *err, size_t errlen, int *bad) {
    *bad = 0;
    int v = rd_kid(r, i, VALID);
    if (v < 0) return NULL;
    uint8_t *x = raw1(r, (uint32_t)v, start, count, err, errlen);
    if (!x) { *bad = 1; return NULL; }
    for (uint64_t k = 0; k < count; k++) if (x[k] > 1) { free(x); *bad = 1; rd_fail(err, errlen, "validity value is not 0 or 1"); return NULL; }
    return x;
}

void w5v_free(W5Val *v) {
    if (!v) return;
    free(v->valid); free(v->data); free(v->bytes); free(v->ends); free(v->shapes); free(v->formats);
    if (v->video) { w5v_free(v->video); free(v->video); }
    if (v->audio) { w5v_free(v->audio); free(v->audio); }
    memset(v, 0, sizeof *v);
}

/* byte strings (texts, files, skeletons) of rows, with the validity of the column */
static inline int rd_strings(W5R *r, uint32_t i, uint64_t start, uint64_t count, int utf8, W5Val *o, char *err, size_t errlen) {
    if (text_rows(r->f, i, start, count, utf8, &o->bytes, &o->ends, &o->valid, err, errlen)) return -1;
    o->kind = W5V_BYTES; o->rows = count;
    return 0;
}

/* ---------------------------------------------------------------- arrays */

/* units [n, *tile, *rest] -> the array of one row of shape `shape`, cut at its edges */
static inline void join(const uint8_t *units, const uint32_t *shape, uint32_t ndim, const uint32_t *tile, uint32_t nt, int w, uint8_t *out) {
    uint64_t m[8], rest = (uint64_t)w, tsize = 1, stride[8];
    for (uint32_t k = 0; k < nt; k++) { m[k] = (shape[k] + tile[k] - 1) / tile[k]; tsize *= tile[k]; }
    for (uint32_t k = nt; k < ndim; k++) rest *= shape[k];
    stride[nt - 1] = rest;
    for (int k = (int)nt - 2; k >= 0; k--) stride[k] = stride[k + 1] * shape[k + 1];
    uint64_t tiles = 1;
    for (uint32_t k = 0; k < nt; k++) tiles *= m[k];
    uint64_t ti[8] = {0}, ii[8], at = 0;
    const uint32_t z = nt - 1;                                      /* along the last axis a tile is one piece */
    const uint64_t piece = tile[z] * rest;
    for (uint64_t t = 0; t < tiles; t++) {
        const uint64_t from = ti[z] * tile[z], run = (shape[z] - from < tile[z] ? shape[z] - from : tile[z]) * rest;
        for (uint32_t k = 0; k < nt; k++) ii[k] = 0;
        for (uint64_t e = 0; e < tsize; e += tile[z], at += piece) {
            uint64_t off = from * stride[z]; int inside = 1;
            for (uint32_t k = 0; k < z; k++) { const uint64_t x = ti[k] * tile[k] + ii[k]; if (x >= shape[k]) inside = 0; off += x * stride[k]; }
            if (inside) memcpy(out + off, units + at, run);
            for (int k = (int)z - 1; k >= 0; k--) { if (++ii[k] < tile[k]) break; ii[k] = 0; }
        }
        for (int k = (int)nt - 1; k >= 0; k--) { if (++ti[k] < m[k]) break; ti[k] = 0; }
    }
}

static inline int arrays(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    int w; char k;
    NEED(elem_info(c->elem, &w, &k) && k != 'b', "bad array column");
    o->kind = W5V_ARRAY; o->rows = count; o->w = w; o->k = k;
    int units = rd_kid(r, i, UNITS), s = rd_kid(r, i, SHAPE);
    if (units < 0) {
        NEED(s < 0, "bad array column");
        uint64_t width;
        o->data = rd_rows_of(r, i, start, count, &width, err, errlen);
        if (!o->data) return -1;
        o->ndim = rd_shape_of(r, i, o->shape); o->fixed = 1;
        return 0;
    }
    WJDoc d; wj_init(&d);
    int64_t m = meta(r, i, &d), tl = m >= 0 ? meta_get(&d, m, "tile") : -1;
    uint32_t tile[8], nt = 0;
    int ok = tl >= 0 && d.node[tl].t == WJ_ARR && d.node[tl].n >= 1 && d.node[tl].n <= 8;
    if (ok) { uint64_t q = (uint64_t)tl + 1; for (uint32_t j = 0; j < d.node[tl].n; j++) { ok &= d.node[q].t == WJ_INT && d.node[q].v.i > 0 && d.node[q].v.i < 1 << 20; if (ok) tile[nt++] = (uint32_t)d.node[q].v.i; q = d.node[q].end; } }
    wj_free(&d);
    NEED(ok, "bad tiles");
    const V5Col *u = &r->c[units];
    int line = nt == 1 && tile[0] == 1;
    uint32_t us[8], un = rd_shape_of(r, (uint32_t)units, us), rest[8], nr = 0;
    NEED(u->elem == c->elem && (line || (un >= nt && !memcmp(us, tile, nt * 4))), "bad tiles");
    for (uint32_t j = line ? 0 : nt; j < un; j++) rest[nr++] = us[j];
    uint32_t lead = line ? 1 : nt;                                    /* axes made of units */
    uint64_t *begin = NULL, *n = NULL;
    uint64_t restn = 1; (void)restn;
    for (uint32_t j = 0; j < nr; j++) restn *= rest[j];
    if (s < 0) {
        uint32_t fx[8], nf = rd_shape_of(r, i, fx);
        NEED(nf >= lead && nf == lead + nr && !memcmp(fx + lead, rest, nr * 4), "bad tiles");
        uint64_t per = 1;
        for (uint32_t j = 0; j < lead; j++) per *= line ? fx[0] : (fx[j] + tile[j] - 1) / tile[j];
        NEED(per && u->rows / per == c->rows && u->rows % per == 0, "bad tiles");
        begin = (uint64_t *)xmalloc(count * 8 + 8); n = (uint64_t *)xmalloc(count * 8 + 8);
        for (uint64_t q = 0; q < count; q++) { begin[q] = (start + q) * per; n[q] = per; }
        o->ndim = nf; memcpy(o->shape, fx, nf * 4); o->fixed = 1;
    } else {
        int clip = rd_kid(r, i, ENDS) < 0;                              /* picture and sound of a clip share units: one of them may need fewer */
        NEED(!clip || (c->parent != V5_NONE && r->c[c->parent].dtype == T_AV && rd_kid(r, c->parent, ENDS) >= 0), "bad shapes");
        uint8_t *sh = raw1(r, (uint32_t)s, start, count, err, errlen);
        if (!sh) return -1;
        uint32_t nd = (uint32_t)(r->c[s].width / 4);
        NEED(nd >= 1 && nd <= 8, "bad shapes");
        if (spans(r, clip ? c->parent : i, start, count, &begin, &n, err, errlen)) { free(sh); return -1; }
        o->ndim = nd; o->fixed = 0;
        o->shapes = (uint32_t *)xmalloc(count * nd * 4 + 4);
        memcpy(o->shapes, sh, count * nd * 4);
        free(sh);
        for (uint64_t q = 0; q < count; q++) {
            const uint32_t *a = o->shapes + q * nd;
            int any = 0;
            for (uint32_t j = 0; j < nd; j++) any |= a[j] != 0;
            if (any) {
                if (!(nd == lead + nr && !memcmp(a + lead, rest, nr * 4))) { free(begin); free(n); return rd_fail(err, errlen, "bad shapes"); }
                uint64_t need = 1;
                for (uint32_t j = 0; j < lead && need; j++) {
                    uint64_t x = line ? a[0] : (a[j] + tile[j] - 1) / tile[j];
                    need = x && need > UINT64_MAX / x ? UINT64_MAX : need * x;
                }
                if (!(need == n[q] || (clip && need < n[q]))) { free(begin); free(n); return rd_fail(err, errlen, "bad shapes"); }
                n[q] = need;
            } else {
                if (!(n[q] == 0 || clip)) { free(begin); free(n); return rd_fail(err, errlen, "bad shapes"); }
                n[q] = 0;
            }
        }
    }
    /* the units of all rows; as in rows_of (an index of unique units) but over several ranges */
    uint64_t total = 0, unit = u->width;
    for (uint64_t q = 0; q < count; q++) total += n[q];
    uint8_t *data;
    if (rd_kid(r, (uint32_t)units, INDEX) < 0) data = raw(r, (uint32_t)units, begin, n, count, NULL, err, errlen);
    else {
        data = (uint8_t *)xmalloc(total * unit + 8);
        uint64_t at = 0, wd;
        for (uint64_t q = 0; q < count && data; q++) {
            if (!n[q]) continue;
            uint8_t *x = rd_rows_of(r, (uint32_t)units, begin[q], n[q], &wd, err, errlen);
            if (!x) { free(data); data = NULL; break; }
            memcpy(data + at, x, n[q] * unit); at += n[q] * unit;
            free(x);
        }
    }
    if (!data) { free(begin); free(n); return -1; }
    /* every row in C order */
    uint64_t size = 0;
    for (uint64_t q = 0; q < count; q++) {
        const uint32_t *a = o->fixed ? o->shape : o->shapes + q * o->ndim;
        uint64_t e = n[q] ? 1 : 0;
        if (n[q]) for (uint32_t j = 0; j < o->ndim; j++) e *= a[j];
        size += e * (uint64_t)w;
    }
    o->data = (uint8_t *)xmalloc(size + 8);
    uint64_t at = 0, from = 0;
    for (uint64_t q = 0; q < count; q++) {
        const uint32_t *a = o->fixed ? o->shape : o->shapes + q * o->ndim;
        if (!n[q]) continue;
        uint64_t e = 1;
        for (uint32_t j = 0; j < o->ndim; j++) e *= a[j];
        if (line) memcpy(o->data + at, data + from, e * (uint64_t)w);
        else join(data + from, a, o->ndim, tile, nt, w, o->data + at);
        at += e * (uint64_t)w; from += n[q] * unit;
    }
    free(data); free(begin); free(n);
    return 0;
}

/* ---------------------------------------------------------------- labels */

static inline int levels(W5R *r, uint32_t i, char *err, size_t errlen) {
    Levels *l = &r->lv[i];
    if (l->done) return 0;
    uint32_t n;
    const uint8_t *b = tail_of(r, i, &n);
    if (r->c[i].dtype == W5T_ENUM) return enum_levels(b, n, l, err, errlen);
    NEED(n >= 12 && !memcmp(b, "CLB4", 4) && !memcmp(b + n - 4, "clb4", 4) && (b[4] == 1 || b[4] == 2) && (b[5] == 1 || b[5] == 2 || b[5] == 4), "bad label table");
    uint32_t o = 8, cap = 0, m = 0;
    uint64_t *lab = NULL;
    uint8_t *lb = NULL;
    uint64_t *le = NULL, used = 0;
    while (o < n - 4) {
        if (o + b[4] + b[5] > n - 4) { free(lab); free(lb); free(le); return rd_fail(err, errlen, "bad label table"); }
        uint64_t label = get_u(b + o, b[4]), len = get_u(b + o + b[4], b[5]);
        o += b[4] + b[5];
        if (o + len > n - 4 || !wj_utf8(b + o, len)) { free(lab); free(lb); free(le); return rd_fail(err, errlen, "bad label table"); }
        for (uint32_t j = 0; j < m; j++) if (lab[j] == label) { free(lab); free(lb); free(le); return rd_fail(err, errlen, "bad label table"); }
        if (m == cap) { cap = cap * 2 + 16; lab = (uint64_t *)xrealloc(lab, cap * 8); }
        lab[m++] = label;
        o += (uint32_t)len;
    }
    /* names by code: code -> name; codes without a name stay empty and are refused when a row holds them */
    uint64_t top = 0;
    for (uint32_t j = 0; j < m; j++) if (lab[j] + 1 > top) top = lab[j] + 1;
    l->n = (uint32_t)top;
    le = (uint64_t *)xcalloc(top * 8 + 8);
    uint64_t *at = (uint64_t *)xcalloc(top * 8 + 8), *ln = (uint64_t *)xcalloc(top * 8 + 8);
    uint8_t *has = (uint8_t *)xcalloc(top + 1);
    o = 8;
    for (uint32_t j = 0; j < m; j++) { uint64_t len = get_u(b + o + b[4], b[5]); o += b[4] + b[5]; at[lab[j]] = o; ln[lab[j]] = len; has[lab[j]] = 1; o += (uint32_t)len; used += len; }
    lb = (uint8_t *)xmalloc(used + 8);
    uint64_t e = 0;
    for (uint64_t q = 0; q < top; q++) { memcpy(lb + e, b + at[q], ln[q]); e += ln[q]; le[q] = e; }
    free(at); free(ln); free(lab);
    l->lb = lb; l->le = le; l->ok = has; l->done = 1;
    return 0;
}

/* ---------------------------------------------------------------- values */

int w5_documents(W5R *r, uint32_t i, uint64_t start, uint64_t count, const uint8_t *valid, W5Val *o, char *err, size_t errlen);
int w5_tables(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen);

/* the JPEG files of o that are stored as Lepton files, as they were */
typedef struct { const W5Val *o; const uint64_t *ends; uint8_t *out; int bad; } JpegBack;
static inline int jpeg_small(const W5Val *o, uint64_t r) { const uint64_t a = r ? o->ends[r - 1] : 0; return o->formats[r] == 2 && (!o->valid || o->valid[r]) && w5_lepton_is(o->bytes + a, o->ends[r] - a); }
static void jpeg_back_job(uint64_t r, void *ctx) {
    JpegBack *j = (JpegBack *)ctx;
    const uint64_t a = r ? j->o->ends[r - 1] : 0, len = j->o->ends[r] - a, b = r ? j->ends[r - 1] : 0;
    if (!jpeg_small(j->o, r)) { if (len) memcpy(j->out + b, j->o->bytes + a, len); }
    else if (w5_lepton_unpack(j->o->bytes + a, len, j->out + b, j->ends[r] - b)) v9_atomic_store_i32(&j->bad, 1);
}
static int jpeg_back(W5R *r, W5Val *o, char *err, size_t errlen) {
    const uint64_t n = o->rows, limit = default_limit();
    uint64_t at = 0, some = 0;
    uint64_t *e = (uint64_t *)xmalloc(n * 8 + 8);
    for (uint64_t k = 0; k < n; k++) {
        const uint64_t a = k ? o->ends[k - 1] : 0;
        uint64_t len = o->ends[k] - a;
        if (jpeg_small(o, k)) { some++; if (w5_lepton_size(o->bytes + a, len, &len)) { free(e); return rd_fail(err, errlen, "a damaged JPEG file"); } }
        if (len > limit - at) { free(e); return rd_fail(err, errlen, "the files are larger than the limit"); }
        e[k] = at += len;
    }
    if (!some) { free(e); return 0; }
    if (r->f->profile < 2) { free(e); return rd_fail(err, errlen, "the file uses decoders above this profile"); }
    uint8_t *out = (uint8_t *)malloc(at + 1);
    if (!out) { free(e); return rd_fail(err, errlen, "out of memory"); }
    JpegBack j = {o, e, out, 0};
    w5_map(some < 2 ? 1 : threads_for(0), n, jpeg_back_job, &j);
    if (j.bad) { free(e); free(out); return rd_fail(err, errlen, "a damaged JPEG file"); }
    free(o->bytes); free(o->ends);
    o->bytes = out; o->ends = e;
    return 0;
}
/* until 2026-12-28 JPEG files could be stored in a smaller form. This version cannot unpack them: it says so, and reads everything else in the file */
static int jpeg_stays(const W5Val *o, char *err, size_t errlen) {
    for (uint64_t r = 0; r < o->rows; r++) {
        const uint64_t a = r ? o->ends[r - 1] : 0;
        if (o->formats[r] == 2 && (!o->valid || o->valid[r]) && o->ends[r] > a && o->bytes[a] == 'J')
            return rd_fail(err, errlen, "a JPEG file was packed by an older Vcol, and this version cannot unpack it: read it with the version that wrote it");
    }
    return 0;
}
static inline int rd_values(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    const V5Col *c = &r->c[i];
    uint32_t d = c->dtype;
    o->dtype = d; o->rows = count;
    NEED(start <= c->rows && count <= c->rows - start, "rows out of range");
    int bad;
    if ((d == T_JSON || d == T_YAML) && rd_kid(r, i, SKELETON) >= 0) {
        o->valid = valid_of(r, i, start, count, err, errlen, &bad);
        if (bad) return -1;
        return w5_documents(r, i, start, count, o->valid, o, err, errlen);
    }
    if (d == T_TEXT) {
        int xc = rd_kid(r, i, INDEX), uc = rd_kid(r, i, UNIQUE);
        if (xc >= 0 && uc >= 0 && r->c[uc].dtype == 0x50 && r->c[uc].rows >= 8) {
            uint8_t *ubuf = raw1(r, (uint32_t)uc, 0, r->c[uc].rows, err, errlen);
            if (!ubuf) return -1;
            if (sem_is_magic(ubuf, r->c[uc].rows)) {
                SemTable st;
                if (sem_table_open(ubuf, r->c[uc].rows, &st)) { free(ubuf); return rd_fail(err, errlen, "bad semantic string table"); }
                free(ubuf);
                o->valid = valid_of(r, i, start, count, err, errlen, &bad);
                if (bad) { sem_table_free(&st); return -1; }
                uint8_t *ib = raw1(r, (uint32_t)xc, start, count, err, errlen);
                if (!ib) { sem_table_free(&st); return -1; }
                int iw = (int)r->c[xc].width;
                uint64_t total = 0;
                uint64_t *ends = (uint64_t *)xmalloc(count * 8 + 8);
                for (uint64_t q = 0; q < count; q++) {
                    if (o->valid && !o->valid[q]) { ends[q] = total; continue; }
                    uint64_t id = get_u(ib + q * (uint64_t)iw, iw);
                    if (id == st.U && st.has_nat) { ends[q] = total; continue; }
                    if (id >= st.U) { free(ends); free(ib); sem_table_free(&st); return rd_fail(err, errlen, "semantic string index out of range"); }
                    total += st.strs[id].n;
                    ends[q] = total;
                }
                uint8_t *bytes = (uint8_t *)xmalloc(total + 1);
                uint64_t pos = 0;
                for (uint64_t q = 0; q < count; q++) {
                    if (o->valid && !o->valid[q]) continue;
                    uint64_t id = get_u(ib + q * (uint64_t)iw, iw);
                    if (id == st.U && st.has_nat) continue;
                    uint32_t sn = st.strs[id].n;
                    if (sn) memcpy(bytes + pos, st.strs[id].s, sn);
                    pos += sn;
                }
                free(ib); sem_table_free(&st);
                o->kind = W5V_BYTES; o->json = 0; o->bytes = bytes; o->ends = ends; o->rows = count; o->dtype = d;
                return 0;
            }
            free(ubuf);
        }
    }
    if (d == T_TEXT || d == T_JSON || d == T_YAML) { o->json = d == T_JSON; return rd_strings(r, i, start, count, 1, o, err, errlen); }
    if (d == W5T_BYTES) return rd_strings(r, i, start, count, 0, o, err, errlen);
    if ((is_media(d) || d == W5T_VCOL) && !c->elem) {
        if (rd_strings(r, i, start, count, 0, o, err, errlen)) return -1;
        o->formats = (uint8_t *)xmalloc(count + 1);
        int f = rd_kid(r, i, FORMAT);
        if (f >= 0) {
            uint8_t *x = raw1(r, (uint32_t)f, start, count, err, errlen);
            if (!x) return -1;
            memcpy(o->formats, x, count); free(x);
            if (d == W5T_VCOL) { for (uint64_t k = 0; k < count; k++) { NEED(o->formats[k] <= 6, "a Vcol file of a use that this release does not know"); if (o->formats[k]) o->formats[k] += W5_USE; } return 0; }
            if (r->lepton && r->lepton[i]) return jpeg_back(r, o, err, errlen);
            if (r->jpeg && r->jpeg[i]) return jpeg_stays(o, err, errlen);
        } else
            for (uint64_t k = 0; k < count; k++) o->formats[k] = o->valid && !o->valid[k] ? 0 : file_form(d, o->bytes + (k ? o->ends[k - 1] : 0), o->ends[k] - (k ? o->ends[k - 1] : 0));
        return 0;
    }
    o->valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (bad) return -1;
    if (W5T_IS_STRUCT(d)) return struct_json(r, i, start, count, o, err, errlen);
    if (d == T_MACHINE) return machine_json(r, i, start, count, o, err, errlen);
    if (d == T_CODE) return code_json(r, i, start, count, o, err, errlen);
    if (d == T_GRAPH) return graph_json(r, i, start, count, o, err, errlen);
    if (d == T_TREE) return tree_json(r, i, start, count, o, err, errlen);
    if (d == T_TABLE) return w5_tables(r, i, start, count, o, err, errlen);
    if (d == T_AV) {
        int a = -1, b = -1;
        for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) {
            uint32_t k = r->kids[q], nl;
            if (r->c[k].role != VALUES) continue;
            const uint8_t *l = label_of(r, k, &nl);
            if (nl == 5 && !memcmp(l, "video", 5) && a < 0) a = (int)k;
            if (nl == 5 && !memcmp(l, "audio", 5) && b < 0) b = (int)k;
        }
        NEED(a >= 0 && b >= 0 && is_media(r->c[a].dtype) && is_media(r->c[b].dtype), "bad clip column");
        o->kind = W5V_CLIPS;
        o->video = (W5Val *)xcalloc(sizeof *o->video); o->audio = (W5Val *)xcalloc(sizeof *o->audio);
        return rd_values(r, (uint32_t)a, start, count, o->video, err, errlen) || rd_values(r, (uint32_t)b, start, count, o->audio, err, errlen) ? -1 : 0;
    }
    if (is_media(d)) return arrays(r, i, start, count, o, err, errlen);
    if (d == 0x43 && rd_kid(r, i, INDEX) >= 0 && rd_kid(r, i, UNIQUE) >= 0) {
        int xc = rd_kid(r, i, INDEX), uc = rd_kid(r, i, UNIQUE);
        WJDoc dd; wj_init(&dd);
        int64_t m = meta(r, i, &dd);
        if (m == -2) { wj_free(&dd); return rd_fail(err, errlen, "bad column settings"); }
        int64_t u = meta_get(&dd, m, "datetime");
        static const char *units[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
        int unit = -1;
        if (u >= 0) for (int q = 0; q < 10; q++) if (dd.node[u].t == WJ_STR && dd.node[u].v.s.b == strlen(units[q]) && !memcmp(dd.text + dd.node[u].v.s.a, units[q], dd.node[u].v.s.b)) unit = q;
        wj_free(&dd);
        NEED(unit >= 0, "bad datetime unit");
        uint8_t *tbuf = raw1(r, (uint32_t)uc, 0, r->c[uc].rows, err, errlen);
        if (!tbuf) return -1;
        W5TimeTree *tt = w5tt_open(tbuf, r->c[uc].rows, err, errlen);
        free(tbuf);
        if (!tt) return -1;
        uint32_t U = w5tt_count(tt);
        uint8_t *ib = raw1(r, (uint32_t)xc, start, count, err, errlen);
        if (!ib) { w5tt_close(tt); return -1; }
        int64_t *vals = (int64_t *)xmalloc(count * 8 + 8);
        int iw = (int)r->c[xc].width;
        int64_t *cache = NULL;
        if (U && count > U / 4) {
            cache = (int64_t *)xmalloc((uint64_t)U * 8);
            for (uint32_t q = 0; q < U; q++) {
                W5DateTime dt;
                if (w5tt_reverse(tt, q, &dt) || w5_dt_to_epoch(&dt, unit, &cache[q])) { free(cache); free(vals); free(ib); w5tt_close(tt); return rd_fail(err, errlen, "bad time tree entry"); }
            }
        }
        for (uint64_t q = 0; q < count; q++) {
            uint64_t id = get_u(ib + q * (uint64_t)iw, iw);
            if (id == U && w5tt_has_nat(tt)) { vals[q] = INT64_MIN; continue; }
            if (id >= U) { free(cache); free(vals); free(ib); w5tt_close(tt); return rd_fail(err, errlen, "datetime index out of range"); }
            if (cache) vals[q] = cache[id];
            else {
                W5DateTime dt;
                if (w5tt_reverse(tt, (uint32_t)id, &dt) || w5_dt_to_epoch(&dt, unit, &vals[q])) { free(cache); free(vals); free(ib); w5tt_close(tt); return rd_fail(err, errlen, "bad time tree entry"); }
            }
        }
        free(cache); free(ib); w5tt_close(tt);
        o->kind = W5V_DATETIME; o->unit = unit; o->data = (uint8_t *)vals; o->w = 8; o->k = 'i'; o->rows = count; o->dtype = d;
        return 0;
    }
    uint64_t width;
    o->data = rd_rows_of(r, i, start, count, &width, err, errlen);
    if (!o->data) return -1;
    if (d == W5T_BYTE) {                                              /* as many for every row */
        o->kind = W5V_BYTES; o->bytes = o->data; o->data = NULL;
        o->ends = (uint64_t *)xmalloc(count * 8 + 8);
        for (uint64_t q = 0; q < count; q++) o->ends[q] = (q + 1) * width;
        return 0;
    }
    int w; char k;
    NEED(elem_info(c->elem, &w, &k) && width == (uint64_t)w, "bad column");
    o->w = w; o->k = k;
    if (d == 0xE8 || d == 0xE9 || d == W5T_ENUM) {
        if (levels(r, i, err, errlen)) return -1;
        Levels *l = &r->lv[i];
        uint32_t *codes = (uint32_t *)xmalloc(count * 4 + 4);
        for (uint64_t q = 0; q < count; q++) {
            uint64_t v = get_u(o->data + q * w, w);
            if ((!o->valid || o->valid[q]) && (v >= l->n || !l->ok[v])) { free(codes); return rd_fail(err, errlen, "a row holds a label that is not in the table"); }
            codes[q] = (uint32_t)v;
        }
        free(o->data);
        o->data = (uint8_t *)codes; o->w = 4; o->k = 'u';
        o->kind = W5V_LABELS; o->lbytes = l->lb; o->lends = l->le; o->nlevels = l->n; o->states = l->state; o->numbers = l->number;
        return 0;
    }
    if (d >= 0x70 && d <= 0x72) {
        uint32_t *cp = (uint32_t *)xmalloc(count * 4 + 4);
        for (uint64_t q = 0; q < count; q++) {
            uint64_t v = get_u(o->data + q * w, w);
            if (v >= 0x110000 || (v >= 0xD800 && v <= 0xDFFF)) { free(cp); return rd_fail(err, errlen, "bad character"); }
            cp[q] = (uint32_t)v;
        }
        free(o->data);
        o->data = (uint8_t *)cp; o->w = 4; o->k = 'u'; o->kind = W5V_CHAR;
        return 0;
    }
    if (d >= T_DEC) { o->kind = W5V_DECIMAL; o->places = (int)(d - T_DEC); NEED(o->places <= 18, "bad decimal column"); return 0; }
    o->kind = W5V_NUMBERS;
    if (d == 0x30) { for (uint64_t q = 0; q < count; q++) NEED(o->data[q] <= 1, "a bool is not 0 or 1"); return 0; }
    if (d == 0x43) {
        WJDoc dd; wj_init(&dd);
        int64_t m = meta(r, i, &dd);
        if (m == -2) { wj_free(&dd); return rd_fail(err, errlen, "bad column settings"); }
        int64_t u = meta_get(&dd, m, "datetime");
        if (u >= 0) {
            static const char *units[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
            int unit = -1;
            for (int q = 0; q < 10; q++) if (dd.node[u].t == WJ_STR && dd.node[u].v.s.b == strlen(units[q]) && !memcmp(dd.text + dd.node[u].v.s.a, units[q], dd.node[u].v.s.b)) unit = q;
            wj_free(&dd);
            NEED(unit >= 0, "bad datetime unit");
            o->kind = W5V_DATETIME; o->unit = unit;
            return 0;
        }
        wj_free(&dd);
    }
    return 0;
}
/* a null has the value 0 or no bytes, and every text is UTF-8 (SPEC-SAFE.md 3) */
static int judged(const V5Col *c, const W5Val *o, char *err, size_t errlen) {
    if (o->kind == W5V_BYTES) {
        for (uint64_t q = 0; q < o->rows; q++) {
            uint64_t a = q ? o->ends[q - 1] : 0, n = o->ends[q] - a;
            NEED(!n || !o->valid || o->valid[q] || (c->dtype == W5T_BYTE && zero(o->bytes + a, n)), "3: a value under a null");
            NEED(c->dtype != 0x90 || wj_utf8(o->bytes + a, n), "3: text that is not UTF-8");
        }
    } else if (o->valid && o->data && o->kind != W5V_DATETIME) {
        uint64_t w = (uint64_t)o->w;
        for (uint32_t d = 0; o->kind == W5V_ARRAY && d < o->ndim; d++) w *= o->shape[d];
        for (uint64_t q = 0; q < o->rows; q++) NEED(o->valid[q] || zero(o->data + q * w, w), "3: a value under a null");
    }
    return 0;
}
int w5r_col_values(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen) {
    int rc = rd_values(r, i, start, count, out, err, errlen);
    if (!rc && r->judge) rc = judged(&r->c[i], out, err, errlen);
    if (rc) w5v_free(out);
    return rc;
}
int w5r_values(W5R *r, uint32_t k, uint64_t start, uint64_t count, W5Val *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    if (k >= r->nnamed) return rd_fail(err, errlen, "no such column");
    if (start > r->rows || count > r->rows - start) return rd_fail(err, errlen, "rows out of range");
    return w5r_col_values(r, r->named[k], start, count, out, err, errlen);
}

/* the same for a column of plain numbers, straight to their place in a larger result; like: what w5r_values says of the column. -> 1, 0: not such a column, nothing was read, -1.
 * *valid is malloc'ed, NULL: no nulls */
int w5r_values_to(W5R *r, uint32_t k, uint64_t start, uint64_t count, const W5Val *like, uint8_t *to, uint8_t **valid, char *err, size_t errlen) {
    *valid = NULL;
    if (k >= r->nnamed || r->judge || start > r->rows || count > r->rows - start) return 0;
    const uint32_t i = r->named[k];
    const V5Col *c = &r->c[i];
    const uint32_t d = c->dtype;
    int bad, w; char e;
    if (!((d >= 0x40 && d <= 0x43) || (d >= 0x50 && d <= 0x53) || (d >= 0x61 && d <= 0x63) || d >= T_DEC) || rd_kid(r, i, INDEX) >= 0) return 0;
    if (!elem_info(c->elem, &w, &e) || c->width != (uint64_t)w || like->w != w || start > c->rows || count > c->rows - start) return 0;
    *valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (!bad && count && v5_read(r->f, i, &start, &count, 1, to, count * (uint64_t)w, err, errlen)) bad = 1;
    if (bad) { free(*valid); *valid = NULL; return -1; }
    return 1;
}

int w5r_shape(W5R *r, uint32_t k, int64_t row, uint32_t shape[8], char *err, size_t errlen) {
    uint32_t i = r->named[k];
    const V5Col *c = &r->c[i];
    if (!is_media(c->dtype) || !c->elem) return 0;
    int s = rd_kid(r, i, SHAPE);
    if (s < 0) return (int)rd_shape_of(r, i, shape);
    if (row < 0) return 0;
    if ((uint64_t)row >= c->rows) return rd_fail(err, errlen, "row out of range");
    uint8_t *x = raw1(r, (uint32_t)s, (uint64_t)row, 1, err, errlen);
    if (!x) return -1;
    uint32_t nd = (uint32_t)(r->c[s].width / 4);
    memcpy(shape, x, nd * 4);
    free(x);
    return (int)nd;
}

/* for w5read2.c */
const V5Col *w5r_cols(const W5R *r, uint32_t *n) { *n = r->ncol; return r->c; }
int w5r_kid(const W5R *r, uint32_t i, int role) { return rd_kid(r, i, role); }
void w5r_kids(const W5R *r, uint32_t i, const uint32_t **k, uint32_t *n) { *k = r->kids + r->kstart[i]; *n = r->kstart[i + 1] - r->kstart[i]; }
uint32_t w5r_named(const W5R *r, uint32_t k) { return r->named[k]; }
const uint8_t *w5r_label(const W5R *r, uint32_t i, uint32_t *n) { return label_of(r, i, n); }
const uint8_t *w5r_tail(const W5R *r, uint32_t i, uint32_t *n) { return tail_of(r, i, n); }
int64_t w5r_meta(const W5R *r, uint32_t i, WJDoc *d) { return meta(r, i, d); }
uint8_t *w5r_raw(W5R *r, uint32_t i, const uint64_t *start, const uint64_t *count, uint64_t n, char *err, size_t errlen) { return raw(r, i, start, count, n, NULL, err, errlen); }
int w5r_spans(W5R *r, uint32_t i, uint64_t start, uint64_t count, uint64_t **b, uint64_t **n, char *err, size_t errlen) { return spans(r, i, start, count, b, n, err, errlen); }
int w5r_levels(W5R *r, uint32_t i, const uint8_t **lb, const uint64_t **le, const uint8_t **ok, uint32_t *n, char *err, size_t errlen) {
    if (levels(r, i, err, errlen)) return -1;
    *lb = r->lv[i].lb; *le = r->lv[i].le; *ok = r->lv[i].ok; *n = r->lv[i].n;
    return 0;
}
int64_t w5r_space_of_ends(const W5R *r, uint32_t e) { for (uint32_t s = 0; s < r->nsp; s++) if (r->sp[s][2] == e) return s; return -1; }
int64_t w5r_order_col(const W5R *r) { return r->order; }
const V5Table *w5r_table(const W5R *r) { return r->tab; }
const uint8_t *w5r_xtn(const W5R *r, uint64_t *len) { *len = r->xlen; return r->xtn; }
static uint32_t w5r_xtn_count(const W5R *r) { return r->next; }
static uint32_t w5r_xtn_at(const W5R *r, uint32_t k) { return r->xmap ? r->xmap[k] : k; }
#undef T_TEXT
#undef T_JSON
#undef T_YAML
#undef T_AV
#undef T_TABLE
#undef T_TREE
#undef T_GRAPH
#undef T_MACHINE
#undef T_CODE
#undef T_DEC
#undef NEED
