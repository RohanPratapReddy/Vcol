/* keys.c: commands on keys, a table with key, type, expires, value; see nosql.h. db.c includes it after doc.c.
 * Keys are held decoded in memory, a change marks its key, and marked keys are written with the next commit. An append-only file is imported by running its commands here. */
typedef int vdb_keys_part_of_vcol_c;

/* ================================================================ 1. containers */

typedef struct { uint8_t *p; uint32_t n, h; } RH;                    /* a name with its hash: the first member of whatever is looked up */
typedef struct { uint32_t *t, mask; } RT;                            /* number + 1 of the entry, 0: free. No table while there are few */
typedef struct { const uint8_t *p; uint64_t n; } RA;
typedef struct { uint64_t ms, no; } RId;
typedef struct { RH a; uint8_t *b; uint64_t bn; double s; } RI;       /* a: member, field, element; b: value of a hash; s: score, or when a field of a hash goes, in ms, 0: never */
typedef struct { RId id; uint8_t *b; uint64_t bn; } RX;               /* b: fields and values, each behind its length */
typedef struct { RId id; uint32_t c; int64_t t; uint64_t times; } RPend;
typedef struct { uint8_t *name; uint64_t n; int64_t seen, active; } RCons;
typedef struct { uint8_t *name; uint64_t n; RId last; int64_t read; RCons *c; uint32_t nc; RPend *p; uint64_t np, cap; } RGrp;      /* read: entries read, -1 unknown. p: by id */
typedef struct { RX *x; uint64_t from, n, cap; RId last, gone; uint64_t added; RGrp *g; uint32_t ng; } RStr;
typedef struct { int type; RI *it; uint32_t from, n, cap, timed; RT t; uint32_t *ord, *ob, ocap; WJBuf str; RStr *x; } RV;      /* ob: the memory in which ord stands, with room on both sides. ord: the items of a sorted set by score and member, once somebody has asked */
enum { RD_VAL = 1, RD_EXP = 2 };                                     /* dirty: all of the key, or only when it expires */
typedef struct { RH k; RV *v; int64_t exp; uint64_t row, ver; uint32_t size, mark; uint8_t type, dirty; } RK;      /* v NULL: not read yet. row: in the table, UINT64_MAX: none */
typedef struct { int no; RK *k; uint32_t n, cap; RT t; uint64_t gen, *gone, ngone, cgone, rows; uint32_t mark, clean, *mk, nmk, cmk; uint8_t loaded, table; } RD;      /* mk: places of keys that were marked; some of them may have been moved or written since. gone: rows to be deleted */

static uint64_t rh_seed;                                              /* once for the program: maps that exist would not find their keys with another one. Not to be guessed, or somebody sends keys that all meet */
static pthread_once_t rh_once = PTHREAD_ONCE_INIT;
static void rh_first(void) { uint64_t x = 0; if (v9_random_bytes((uint8_t *)&x, 8)) x = v9_random_seed(); rh_seed = x | 1; }
static uint32_t rh_of(const uint8_t *p, uint64_t n) {
    uint64_t h = rh_seed ^ (n * 0x9E3779B97F4A7C15ull), w;
    for (; n >= 8; p += 8, n -= 8) { memcpy(&w, p, 8); h = (h ^ w) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; }
    w = 0; if (n) memcpy(&w, p, (size_t)n);
    h = (h ^ w) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull;
    return (uint32_t)(h >> 32);
}
#define RT_AT(base, w, i) ((const RH *)(const void *)((const uint8_t *)(base) + (size_t)(i) * (w)))
#define RT_FEW 12
static int64_t rt_get(const RT *t, const void *base, size_t w, uint32_t n, const uint8_t *p, uint64_t len) {
    if (!n) return -1;
    uint32_t h = rh_of(p, len);
    if (!t->t) { for (uint32_t k = 0; k < n; k++) { const RH *e = RT_AT(base, w, k); if (e->h == h && e->n == len && !memcmp(e->p, p, (size_t)len)) return k; } return -1; }
    for (uint32_t s = h & t->mask; t->t[s]; s = (s + 1) & t->mask) { const RH *e = RT_AT(base, w, t->t[s] - 1); if (e->h == h && e->n == len && !memcmp(e->p, p, (size_t)len)) return t->t[s] - 1; }
    return -1;
}
static void rt_put(RT *t, const void *base, size_t w, uint32_t i) {  /* entry i, the last one, has been added */
    if (!t->t ? i < RT_FEW : ((uint64_t)i + 2) * 4 <= 3 * ((uint64_t)t->mask + 1)) { if (!t->t) return; uint32_t s = RT_AT(base, w, i)->h & t->mask; while (t->t[s]) s = (s + 1) & t->mask; t->t[s] = i + 1; return; }
    uint64_t c = 32; while (c * 3 < ((uint64_t)i + 2) * 6) c *= 2;
    free(t->t); t->t = (uint32_t *)edit_xcalloc((size_t)c * 4); t->mask = (uint32_t)(c - 1);
    for (uint32_t k = 0; k <= i; k++) { uint32_t s = RT_AT(base, w, k)->h & t->mask; while (t->t[s]) s = (s + 1) & t->mask; t->t[s] = k + 1; }
}
static uint32_t rt_slot(const RT *t, const void *base, size_t w, uint32_t i) { uint32_t s = RT_AT(base, w, i)->h & t->mask; while (t->t[s] != i + 1) s = (s + 1) & t->mask; return s; }
static void rt_out(RT *t, const void *base, size_t w, uint32_t i, uint32_t last) {      /* entry i goes, the last one takes its place: call it before they are moved */
    if (!t->t) return;
    uint32_t s = rt_slot(t, base, w, i), z = s;
    if (i != last) { uint32_t q = rt_slot(t, base, w, last); t->t[q] = i + 1; }
    /* the hash of entry i belongs to the one that goes; the moved one is told by q */
    t->t[s] = 0;
    for (;;) {
        z = (z + 1) & t->mask;
        if (!t->t[z]) break;
        uint32_t e = t->t[z] - 1, home = RT_AT(base, w, e == i ? last : e)->h & t->mask;
        if (((z - home) & t->mask) >= ((z - s) & t->mask)) { t->t[s] = t->t[z]; t->t[z] = 0; s = z; }
    }
}
static uint8_t *rb_dup(const uint8_t *p, uint64_t n) { uint8_t *o = (uint8_t *)edit_xmalloc((size_t)n + 1); if (n) memcpy(o, p, (size_t)n); o[n] = 0; return o; }
static int rb_cmp(const uint8_t *a, uint64_t an, const uint8_t *b, uint64_t bn) { uint64_t n = an < bn ? an : bn; int c = n ? memcmp(a, b, (size_t)n) : 0; return c ? c : (an > bn) - (an < bn); }

/* ================================================================ 2. values */

static void rs_free(RStr *x) {
    if (!x) return;
    for (uint64_t k = 0; k < x->n; k++) free(x->x[x->from + k].b);
    for (uint32_t k = 0; k < x->ng; k++) { for (uint32_t c = 0; c < x->g[k].nc; c++) free(x->g[k].c[c].name); free(x->g[k].c); free(x->g[k].p); free(x->g[k].name); }
    free(x->x); free(x->g); free(x);
}
static void rv_empty(RV *v) {
    for (uint32_t k = 0; k < v->n; k++) { free(v->it[v->from + k].a.p); free(v->it[v->from + k].b); }
    free(v->it); free(v->t.t); free(v->ob); free(v->str.p); rs_free(v->x);
    int t = v->type; memset(v, 0, sizeof *v); v->type = t;
}
static void rv_free(RV *v) { if (v) { rv_empty(v); free(v); } }
static RV *rv_new(int type) { RV *v = (RV *)edit_xcalloc(sizeof *v); v->type = type; if (type == RD_STREAM) v->x = (RStr *)edit_xcalloc(sizeof *v->x); return v; }
static int rv_none(const RV *v) { return v->type != RD_STRING && v->type != RD_STREAM && !v->n; }
static RI *rv_at(const RV *v, uint32_t k) { return v->it + v->from + k; }
static RI *rv_push(RV *v, int left) {                                /* an item with nothing in it */
    if (left && !v->from) {                                          /* room in front, as much as there is behind */
        uint32_t gap = v->n + 8;
        RI *n = (RI *)edit_xmalloc(((size_t)gap + v->n + 8) * sizeof *n);
        if (v->n) memcpy(n + gap, v->it, (size_t)v->n * sizeof *n);
        free(v->it); v->it = n; v->from = gap; v->cap = gap + v->n + 8;
    }
    if (!left && v->from + v->n == v->cap) {
        if (v->from > v->n) { memmove(v->it, v->it + v->from, (size_t)v->n * sizeof *v->it); v->from = 0; }      /* a queue that moves along */
        else { v->it = (RI *)conv_xrealloc(v->it, (size_t)(v->cap = v->cap + v->cap / 2 + 4) * sizeof *v->it); }
    }
    RI *i = left ? &v->it[--v->from] : &v->it[v->from + v->n];
    memset(i, 0, sizeof *i); v->n++;
    return i;
}
static void rv_item(RV *v, int left, const uint8_t *p, uint64_t n) { RI *i = rv_push(v, left); i->a.p = rb_dup(p, n); i->a.n = (uint32_t)n; }
static int64_t rv_find(const RV *v, const uint8_t *p, uint64_t n) { return rt_get(&v->t, v->it, sizeof(RI), v->n, p, n); }
static uint32_t rv_add(RV *v, const uint8_t *p, uint64_t n) {        /* a member that is not there yet */
    RI *i = rv_push(v, 0);
    i->a.p = rb_dup(p, n); i->a.n = (uint32_t)n; i->a.h = rh_of(p, n);
    rt_put(&v->t, v->it, sizeof(RI), v->n - 1);
    return v->n - 1;
}
static int zo_cmp(const RI *i, double s, const uint8_t *p, uint64_t n) { return i->s < s ? -1 : i->s > s ? 1 : rb_cmp(i->a.p, i->a.n, p, n); }
static __thread const RI *zo_it;
static int zo_two(const void *a, const void *b) { const RI *x = &zo_it[*(const uint32_t *)a], *y = &zo_it[*(const uint32_t *)b]; return zo_cmp(x, y->s, y->a.p, y->a.n); }
static void zo_room(RV *v, uint32_t n) {                             /* the first n of ord go into new memory, in the middle of it */
    const uint32_t cap = v->n + v->n / 2 + 16, from = (cap - v->n) / 2;
    uint32_t *b = (uint32_t *)edit_xmalloc((size_t)cap * 4);
    if (n) memcpy(b + from, v->ord, (size_t)n * 4);
    free(v->ob); v->ob = b; v->ocap = cap; v->ord = b + from;
}
static uint32_t *zo_all(RV *v) {
    if (!v->ord) { zo_room(v, 0); for (uint32_t k = 0; k < v->n; k++) v->ord[k] = k; zo_it = v->it; qsort(v->ord, v->n, 4, zo_two); }
    return v->ord;
}
static uint32_t zo_pos(const RV *v, uint32_t n, double s, const uint8_t *p, uint64_t len) {      /* how many of the first n in order stand before it */
    uint32_t lo = 0, hi = n;
    while (lo < hi) { uint32_t m = lo + (hi - lo) / 2; if (zo_cmp(&v->it[v->ord[m]], s, p, len) < 0) lo = m + 1; else hi = m; }
    return lo;
}
static void zo_out(RV *v, uint32_t i) { uint32_t at = zo_pos(v, v->n, v->it[i].s, v->it[i].a.p, v->it[i].a.n); if (at < v->n / 2) { memmove(v->ord + 1, v->ord, (size_t)at * 4); v->ord++; } else memmove(v->ord + at, v->ord + at + 1, (size_t)(v->n - at - 1) * 4); }      /* the shorter side moves */
static void zo_in(RV *v, uint32_t i) { uint32_t at = zo_pos(v, v->n - 1, v->it[i].s, v->it[i].a.p, v->it[i].a.n);
    const uint32_t have = v->n - 1; const int front = at < have / 2;
    if (front ? v->ord == v->ob : v->ord + have == v->ob + v->ocap) zo_room(v, have);      /* a quarter of n is then free on this side */
    if (front) { v->ord--; memmove(v->ord, v->ord + 1, (size_t)at * 4); } else memmove(v->ord + at + 1, v->ord + at, (size_t)(have - at) * 4);
    v->ord[at] = i;
}
static void rv_score(RV *v, uint32_t i, double s) { if (v->it[i].s == s) return; if (v->ord) zo_out(v, i); v->it[i].s = s; if (v->ord) zo_in(v, i); }
static uint32_t rv_zadd(RV *v, const uint8_t *p, uint64_t n, double s) { uint32_t i = rv_add(v, p, n); v->it[i].s = s; if (v->ord) zo_in(v, i); return i; }
static void rv_del(RV *v, uint32_t i) {                              /* a member of a set, sorted set or hash; the last one takes its place */
    uint32_t last = v->n - 1;
    if (v->ord) { zo_out(v, i); if (i != last) v->ord[zo_pos(v, last, v->it[last].s, v->it[last].a.p, v->it[last].a.n)] = i; }
    rt_out(&v->t, v->it, sizeof(RI), i, last);
    if (v->type == RD_HASH && v->it[i].s != 0) v->timed--;
    free(v->it[i].a.p); free(v->it[i].b);
    if (i != last) v->it[i] = v->it[last];
    v->n--;
}
static void rv_cut(RV *v, uint32_t at, uint32_t n) {                 /* elements of a list */
    RI *i = v->it + v->from + at;
    for (uint32_t k = 0; k < n; k++) free(i[k].a.p);
    if (!at) v->from += n; else memmove(i, i + n, (size_t)(v->n - at - n) * sizeof *i);
    v->n -= n;
    if (!v->n) v->from = 0;
}
static void rv_val(RI *i, const uint8_t *p, uint64_t n) { uint8_t *b = rb_dup(p, n); free(i->b); i->b = b; i->bn = n; }
static uint32_t rv_hset(RV *v, const uint8_t *f, uint64_t fn, const uint8_t *p, uint64_t n) { int64_t i = rv_find(v, f, fn); if (i < 0) i = rv_add(v, f, fn); rv_val(&v->it[i], p, n); return (uint32_t)i; }      /* a time that it has stays */

/* ---- streams */

static int ri_cmp(RId a, RId b) { return a.ms != b.ms ? (a.ms > b.ms ? 1 : -1) : (a.no > b.no) - (a.no < b.no); }
static const RId ri_most = {UINT64_MAX, UINT64_MAX}, ri_zero = {0, 0};
static RId ri_next(RId a) { if (++a.no == 0) a.ms++; return a; }
static RId ri_prev(RId a) { if (a.no-- == 0) a.ms--; return a; }
static uint64_t rs_low(const RStr *x, RId id) { uint64_t lo = 0, hi = x->n; while (lo < hi) { uint64_t m = lo + (hi - lo) / 2; if (ri_cmp(x->x[x->from + m].id, id) < 0) lo = m + 1; else hi = m; } return lo; }      /* entries before id */
static RX *rs_push(RStr *x, RId id) {
    if (x->from + x->n == x->cap) {
        if (x->from > x->n) { memmove(x->x, x->x + x->from, (size_t)x->n * sizeof *x->x); x->from = 0; }
        else x->x = (RX *)conv_xrealloc(x->x, (size_t)(x->cap = x->cap + x->cap / 2 + 8) * sizeof *x->x);
    }
    RX *i = &x->x[x->from + x->n++]; memset(i, 0, sizeof *i); i->id = id;
    return i;
}
static void rs_cut(RStr *x, uint64_t at, uint64_t n) {
    RX *i = x->x + x->from + at;
    if (!n) return;
    for (uint64_t k = 0; k < n; k++) { if (ri_cmp(i[k].id, x->gone) > 0) x->gone = i[k].id; free(i[k].b); }
    if (!at) x->from += n; else memmove(i, i + n, (size_t)(x->n - at - n) * sizeof *i);
    x->n -= n; if (!x->n) x->from = 0;
}
static RGrp *rs_group(RStr *x, const uint8_t *p, uint64_t n) { for (uint32_t k = 0; k < x->ng; k++) if (!rb_cmp(x->g[k].name, x->g[k].n, p, n)) return &x->g[k]; return NULL; }
static RGrp *rs_group_new(RStr *x, const uint8_t *p, uint64_t n) { x->g = (RGrp *)conv_xrealloc(x->g, ((size_t)x->ng + 1) * sizeof *x->g); uint32_t at = 0; while (at < x->ng && rb_cmp(x->g[at].name, x->g[at].n, p, n) < 0) at++; RGrp *g = &x->g[at]; memmove(g + 1, g, (size_t)(x->ng++ - at) * sizeof *g); memset(g, 0, sizeof *g); g->name = rb_dup(p, n); g->n = n; g->read = -1; return g; }
static int64_t rg_cons(RGrp *g, const uint8_t *p, uint64_t n, int64_t now, int make) {
    for (uint32_t k = 0; k < g->nc; k++) if (!rb_cmp(g->c[k].name, g->c[k].n, p, n)) return k;
    if (!make) return -1;
    g->c = (RCons *)conv_xrealloc(g->c, ((size_t)g->nc + 1) * sizeof *g->c);
    g->c[g->nc] = (RCons){rb_dup(p, n), n, now, -1};
    return g->nc++;
}
static uint32_t *rg_names(const RGrp *g) {                           /* the consumers by name */
    uint32_t *o = (uint32_t *)edit_xmalloc(((size_t)g->nc + 1) * 4);
    for (uint32_t k = 0; k < g->nc; k++) { uint32_t z = k; for (; z && rb_cmp(g->c[o[z - 1]].name, g->c[o[z - 1]].n, g->c[k].name, g->c[k].n) > 0; z--) o[z] = o[z - 1]; o[z] = k; }
    return o;
}
static uint64_t rg_low(const RGrp *g, RId id) { uint64_t lo = 0, hi = g->np; while (lo < hi) { uint64_t m = lo + (hi - lo) / 2; if (ri_cmp(g->p[m].id, id) < 0) lo = m + 1; else hi = m; } return lo; }
static RPend *rg_pend(RGrp *g, RId id, int make) {
    uint64_t at = rg_low(g, id);
    if (at < g->np && !ri_cmp(g->p[at].id, id)) return &g->p[at];
    if (!make) return NULL;
    if (g->np == g->cap) g->p = (RPend *)conv_xrealloc(g->p, (size_t)(g->cap = g->cap * 2 + 8) * sizeof *g->p);
    memmove(g->p + at + 1, g->p + at, (size_t)(g->np++ - at) * sizeof *g->p);
    g->p[at] = (RPend){id, 0, 0, 0};
    return &g->p[at];
}
static void rg_acked(RGrp *g, RPend *p) { uint64_t at = (uint64_t)(p - g->p); memmove(p, p + 1, (size_t)(--g->np - at) * sizeof *p); }
static int ri_read(const uint8_t *p, uint64_t n, uint64_t dflt, RId *o) {      /* 5-1, or 5 with this second part. 2: 5-* */
    char t[48]; char *e; unsigned long long a, b = dflt;
    if (!n || n > 42 || p[0] < '0' || p[0] > '9') return -1;
    memcpy(t, p, (size_t)n); t[n] = 0;
    errno = 0; a = strtoull(t, &e, 10);
    if (errno) return -1;
    if (*e == '-') { if (e[1] == '*' && !e[2]) { o->ms = a; o->no = 0; return 2; } if (e[1] < '0' || e[1] > '9') return -1; b = strtoull(e + 1, &e, 10); }
    if (*e || errno) return -1;
    o->ms = a; o->no = b;
    return 0;
}
static uint32_t ri_text(RId i, char t[48]) { return (uint32_t)snprintf(t, 48, "%llu-%llu", VU_U(i.ms), VU_U(i.no)); }

/* ---- as JSON in the table, and back */

static void rj_id(RId i, WJBuf *o) { char t[48]; ri_text(i, t); vu_f(o, "\"%s\"", t); }
static void rv_json(const RV *v, WJBuf *o) {
    int first = 1, pairs = 0;
    if (v->type == RD_STRING) { rd_json(v->str.p ? v->str.p : (const uint8_t *)"", v->str.n, o); return; }
    if (v->type == RD_STREAM) {
        const RStr *x = v->x;
        int more = x->ng || x->added != x->n || ri_cmp(x->gone, ri_zero) || ri_cmp(x->last, x->n ? x->x[x->from + x->n - 1].id : ri_zero);
        vu_s(o, more ? "{\"items\":[" : "[");
        for (uint64_t k = 0; k < x->n; k++) {
            const RX *i = &x->x[x->from + k];
            vu_s(o, k ? ",[" : "["); rj_id(i->id, o); vu_s(o, ",[");
            for (uint64_t at = 0; at < i->bn;) { uint64_t m = box_g64(i->b + at); if (at) vu_s(o, ","); rd_json(i->b + at + 8, m, o); at += 8 + m; }
            vu_s(o, "]]");
        }
        vu_s(o, "]");
        if (!more) return;
        vu_s(o, ",\"last\":"); rj_id(x->last, o); vu_f(o, ",\"added\":%llu,\"deleted\":", VU_U(x->added)); rj_id(x->gone, o); vu_s(o, ",\"groups\":[");
        for (uint32_t k = 0; k < x->ng; k++) {
            const RGrp *g = &x->g[k];
            vu_s(o, k ? ",{\"name\":" : "{\"name\":"); rd_json(g->name, g->n, o); vu_s(o, ",\"last\":"); rj_id(g->last, o); vu_f(o, ",\"read\":%lld,\"consumers\":[", (long long)g->read);
            for (uint32_t c = 0; c < g->nc; c++) { vu_s(o, c ? ",[" : "["); rd_json(g->c[c].name, g->c[c].n, o); vu_f(o, ",%lld,%lld]", (long long)g->c[c].seen, (long long)g->c[c].active); }
            vu_s(o, "],\"pending\":[");
            for (uint64_t p = 0; p < g->np; p++) { vu_s(o, p ? ",[" : "["); rj_id(g->p[p].id, o); vu_f(o, ",%u,%lld,%llu]", g->p[p].c, (long long)g->p[p].t, VU_U(g->p[p].times)); }
            vu_s(o, "]}");
        }
        vu_s(o, "]}");
        return;
    }
    pairs = v->type == RD_HASH && v->timed;
    if (v->type == RD_HASH) for (uint32_t k = 0; k < v->n && !pairs; k++) pairs = !wj_utf8(rv_at(v, k)->a.p, rv_at(v, k)->a.n);
    int obj = v->type == RD_HASH && !pairs;
    vu_s(o, obj ? "{" : "[");
    for (uint32_t k = 0; k < v->n; k++, first = 0) {
        const RI *i = rv_at(v, k);
        if (!first) vu_s(o, ",");
        if (v->type == RD_LIST || v->type == RD_SET) { rd_json(i->a.p, i->a.n, o); continue; }
        if (!obj) vu_s(o, "[");
        rd_json(i->a.p, i->a.n, o);
        vu_s(o, obj ? ":" : ",");
        if (v->type == RD_HASH) rd_json(i->b ? i->b : (const uint8_t *)"", i->bn, o);
        else if (isfinite(i->s)) wj_float(i->s, o); else vu_s(o, i->s < 0 ? "\"-inf\"" : "\"inf\"");
        if (v->type == RD_HASH && i->s != 0) vu_f(o, ",%lld", (long long)i->s);      /* [field, value, when it goes] */
        if (!obj) vu_s(o, "]");
    }
    vu_s(o, obj ? "}" : "]");
}
static int rj_int(const WJDoc *d, uint64_t x, WJBuf *t, int64_t *v) { return rd_raw(d, x, t) || !as_int(t->p, t->n, v) ? -1 : 0; }
static int rj_rid(const WJDoc *d, int64_t x, WJBuf *t, RId *v) { return x < 0 || rd_raw(d, (uint64_t)x, t) || ri_read(t->p, t->n, 0, v) ? -1 : 0; }
static int rj_stream(RStr *x, const WJDoc *d, uint64_t at, WJBuf *t) {
    int obj = d->node[at].t == WJ_OBJ; int64_t it = obj ? ov_get(d, (int64_t)at, "items") : (int64_t)at, v;
    if (it < 0 || d->node[it].t != WJ_ARR) return -1;
    uint64_t c = (uint64_t)it + 1;
    for (uint32_t k = 0; k < d->node[it].n; k++, c = wj_next(d, c)) {
        RId id;
        if (d->node[c].t != WJ_ARR || d->node[c].n != 2 || rj_rid(d, (int64_t)c + 1, t, &id) || (x->n && ri_cmp(id, x->last) <= 0)) return -1;
        uint64_t f = wj_next(d, c + 1), q = f + 1; WJBuf b = {0};
        if (d->node[f].t != WJ_ARR) return -1;
        for (uint32_t z = 0; z < d->node[f].n; z++, q = wj_next(d, q)) { if (rd_raw(d, q, t)) { free(b.p); return -1; } bs_p64(&b, t->n); wjb_put(&b, t->p, t->n); }
        RX *i = rs_push(x, id); i->b = b.p; i->bn = b.n; x->last = id;
    }
    x->added = x->n;
    if (!obj) return 0;
    int64_t ad = ov_get(d, (int64_t)at, "added"), gr = ov_get(d, (int64_t)at, "groups");
    if (rj_rid(d, ov_get(d, (int64_t)at, "last"), t, &x->last) || rj_rid(d, ov_get(d, (int64_t)at, "deleted"), t, &x->gone) || ad < 0 || rj_int(d, (uint64_t)ad, t, &v)) return -1;
    x->added = (uint64_t)v;
    if (gr < 0 || d->node[gr].t != WJ_ARR) return -1;
    c = (uint64_t)gr + 1;
    for (uint32_t k = 0; k < d->node[gr].n; k++, c = wj_next(d, c)) {
        int64_t nm = ov_get(d, (int64_t)c, "name"), rd = ov_get(d, (int64_t)c, "read"), co = ov_get(d, (int64_t)c, "consumers"), pe = ov_get(d, (int64_t)c, "pending");
        if (nm < 0 || rd < 0 || co < 0 || pe < 0 || d->node[co].t != WJ_ARR || d->node[pe].t != WJ_ARR || rd_raw(d, (uint64_t)nm, t)) return -1;
        RGrp *g = rs_group_new(x, t->p, t->n);
        if (rj_int(d, (uint64_t)rd, t, &g->read) || rj_rid(d, ov_get(d, (int64_t)c, "last"), t, &g->last)) return -1;
        uint64_t q = (uint64_t)co + 1;
        for (uint32_t z = 0; z < d->node[co].n; z++, q = wj_next(d, q)) {
            if (d->node[q].t != WJ_ARR || d->node[q].n != 3 || rd_raw(d, q + 1, t)) return -1;
            uint64_t a = wj_next(d, q + 1); int64_t cw = rg_cons(g, t->p, t->n, 0, 1); RCons *w = g->c + cw;
            if (rj_int(d, a, t, &w->seen) || rj_int(d, wj_next(d, a), t, &w->active)) return -1;
        }
        q = (uint64_t)pe + 1;
        for (uint32_t z = 0; z < d->node[pe].n; z++, q = wj_next(d, q)) {
            RId id; int64_t w[3];
            if (d->node[q].t != WJ_ARR || d->node[q].n != 4 || rj_rid(d, (int64_t)q + 1, t, &id)) return -1;
            uint64_t a = wj_next(d, q + 1);
            for (int y = 0; y < 3; y++, a = wj_next(d, a)) if (rj_int(d, a, t, &w[y])) return -1;
            if (w[0] < 0 || (uint64_t)w[0] >= g->nc) return -1;
            RPend *p = rg_pend(g, id, 1); p->c = (uint32_t)w[0]; p->t = w[1]; p->times = (uint64_t)w[2];
        }
    }
    return 0;
}
static int rv_read(RV *v, const uint8_t *p, uint64_t n) {            /* -1: not what was written */
    WJDoc d; WJBuf t = {0}, u = {0}; wj_init(&d);
    int64_t x = wj_parse(&d, p, n); int rc = 0; double s;
    if (x < 0) rc = -1;
    else if (v->type == RD_STRING) rc = rd_raw(&d, (uint64_t)x, &v->str);
    else if (v->type == RD_STREAM) rc = rj_stream(v->x, &d, (uint64_t)x, &t);
    else {
        int obj = d.node[x].t == WJ_OBJ; uint64_t *kk = NULL, *vv = NULL, c = (uint64_t)x + 1; uint32_t m = d.node[x].n;
        if (obj ? v->type != RD_HASH : d.node[x].t != WJ_ARR) rc = -1;
        else if (obj) m = wj_items(&d, (uint64_t)x, &kk, &vv);
        for (uint32_t k = 0; k < m && !rc; k++, c = obj ? c : wj_next(&d, c)) {
            if (v->type == RD_LIST) { if (!(rc = rd_raw(&d, c, &t))) rv_item(v, 0, t.p, t.n); continue; }
            if (v->type == RD_SET) { if (!(rc = rd_raw(&d, c, &t)) && rv_find(v, t.p, t.n) < 0) rv_add(v, t.p, t.n); continue; }
            const int three = !obj && v->type == RD_HASH && d.node[c].t == WJ_ARR && d.node[c].n == 3;
            if (!obj && !three && (d.node[c].t != WJ_ARR || d.node[c].n != 2)) { rc = -1; break; }
            if (rd_raw(&d, obj ? kk[k] : c + 1, &t) || rd_raw(&d, obj ? vv[k] : wj_next(&d, c + 1), &u)) { rc = -1; break; }
            if (v->type == RD_HASH) { const uint32_t i = rv_hset(v, t.p, t.n, u.p, u.n); int64_t at; if (three) { if (rj_int(&d, wj_next(&d, wj_next(&d, c + 1)), &t, &at) || at <= 0) rc = -1; else { v->timed += v->it[i].s == 0; v->it[i].s = (double)at; } } }
            else if (!as_float(u.p, u.n, &s) || isnan(s) || rv_find(v, t.p, t.n) >= 0) rc = -1;
            else rv_zadd(v, t.p, t.n, s);
        }
        free(kk); free(vv);
    }
    wj_free(&d); free(t.p); free(u.p);
    return rc;
}

/* ================================================================ 3. keys, the table, sessions */

typedef struct { uint8_t *p; uint64_t n; } ROwn;
typedef struct { ROwn key; int db, hit; uint64_t gen, ver, sum[2]; } RWatch;      /* hit: a command here has touched it, even when it is again as it was */
typedef struct { uint32_t n; ROwn *a; } RQueued;
typedef struct ClMap ClMap; typedef struct ClLink ClLink; typedef struct { ClLink *l; VdbKeyConn *c; } ClFar;      /* cluster.c */
struct VdbKeys {
    ClMap *map; ClLink *link; uint8_t map_hash[32]; char map_me[33]; int64_t map_at, rep_at; int map_ok, rep, apart;      /* map_ok: it is approved here; apart: commands of a program, they stay in this file */
    Vdb *d; VdbKeyOpt o; RD *db; uint32_t ndb; uint64_t clock, used, max; int64_t now;
    pthread_mutex_t mu; VdbKeyConn *c; uint64_t ids, seen, nrun, hits, misses, expired; int64_t began;
    uint32_t handq, handk, nwatch;                                    /* where the last search for a value to drop has ended; watched keys of all connections */
    int inside, file, writes, lease, holds; int64_t due, saved;               /* file: values may be read from the table now; writes: this command may change something. due: when the oldest change has to be written */
    char *label; int keep; int rc; char err[400];                     /* rc: what went wrong with the file during a command */
    WJBuf *out; uint32_t nout; VdbKeyConn **outc; uint32_t cout;      /* messages, for when the command has worked */
    Cv *cv;                                                           /* an import */
};
struct VdbKeyConn {
    int raw, ro; ClFar *far; uint32_t nfar;                          /* CL_HERE, CL_MOVE; ro: reads from a live copy are fine */
    VdbKeys *st; VdbKeyConn *next; uint64_t id; int db, proto, multi, bad, again; int64_t until; ROwn name;
    char *user; RQueued *q; uint32_t nq; RWatch *w; uint32_t nw; ROwn *ch, *pat; uint32_t nch, npat; WJBuf mail; RId *xid; uint32_t nxid;
};
typedef struct { VdbKeys *st; VdbKeyConn *c; RD *db; const RA *a; uint32_t n; WJBuf *o; int64_t now; int bad, wait, late, in_exec; int64_t ms; const char *cmd; } RQ;      /* wait: nothing there yet, ms: how long */

static void rd_note(RD *d, uint32_t i) {
    if (d->nmk == d->cmk && d->nmk > 2 * (uint64_t)d->n + 64) {      /* full of old ones: made anew */
        d->nmk = 0;
        for (uint32_t k = 0; k < d->n; k++) if (d->k[k].dirty && k != i) d->mk[d->nmk++] = k;
    }
    if (d->nmk == d->cmk) d->mk = (uint32_t *)conv_xrealloc(d->mk, (size_t)(d->cmk = d->cmk + d->cmk / 2 + 64) * 4);
    d->mk[d->nmk++] = i;
}
static void rk_mark(RD *d, RK *k, int how) { if (!k->dirty) rd_note(d, (uint32_t)(k - d->k)); k->dirty |= (uint8_t)how; }
static int rk_u32(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return (x > y) - (x < y); }
static void rd_marks(RD *d) {                                        /* mk: each marked key once, in order */
    uint32_t m = 0;
    if (d->nmk > 1) qsort(d->mk, d->nmk, 4, rk_u32);
    for (uint32_t k = 0; k < d->nmk; k++) if (d->mk[k] < d->n && d->k[d->mk[k]].dirty && (!m || d->mk[m - 1] != d->mk[k])) d->mk[m++] = d->mk[k];
    d->nmk = m;
}
static void rk_drop_at(VdbKeys *s, RD *d, uint32_t i, int file) {   /* file: its row goes too */
    RK *k = &d->k[i]; uint32_t last = d->n - 1;
    if (file && k->row != UINT64_MAX) { if (d->ngone == d->cgone) d->gone = (uint64_t *)conv_xrealloc(d->gone, (size_t)(d->cgone = d->cgone * 2 + 16) * 8); d->gone[d->ngone++] = k->row; }
    s->used -= k->size < s->used ? k->size : s->used;
    rt_out(&d->t, d->k, sizeof(RK), i, last);
    free(k->k.p); rv_free(k->v);
    if (i != last) { d->k[i] = d->k[last]; if (d->k[i].dirty) rd_note(d, i); }
    d->n--;
    s->clock++;
}
static RK *rk_new(RD *d, const uint8_t *p, uint64_t n) {
    if (d->n == d->cap) d->k = (RK *)conv_xrealloc(d->k, (size_t)(d->cap = d->cap + d->cap / 2 + 16) * sizeof *d->k);
    RK *k = &d->k[d->n++]; memset(k, 0, sizeof *k);
    k->k.p = rb_dup(p, n); k->k.n = (uint32_t)n; k->k.h = rh_of(p, n); k->exp = INT64_MIN; k->row = UINT64_MAX;
    rt_put(&d->t, d->k, sizeof(RK), d->n - 1);
    return k;
}
static void rd_wipe(RD *d) { for (uint32_t k = 0; k < d->n; k++) { free(d->k[k].k.p); rv_free(d->k[k].v); } free(d->k); free(d->t.t); free(d->gone); free(d->mk); int no = d->no, tb = d->table; memset(d, 0, sizeof *d); d->no = no; d->table = (uint8_t)tb; }
static void rs_forget(VdbKeys *s) { for (uint32_t k = 0; k < s->ndb; k++) rd_wipe(&s->db[k]); s->used = 0; s->clock++; s->seen = 0; }
static RD *rs_db(VdbKeys *s, int no) {                              /* pointers to others may move */
    for (uint32_t k = 0; k < s->ndb; k++) if (s->db[k].no == no) return &s->db[k];
    s->db = (RD *)conv_xrealloc(s->db, ((size_t)s->ndb + 1) * sizeof *s->db);
    RD *d = &s->db[s->ndb++]; memset(d, 0, sizeof *d); d->no = no;
    return d;
}
static int rs_no(VdbKeys *s, int rc) { if (!s->rc) { s->rc = rc < 0 ? rc : VU_E_OTHER; if (!s->err[0]) snprintf(s->err, sizeof s->err, "the file could not be read"); } return -1; }
static int rs_tab(VdbKeys *s, RD *d, VrTab **t, W5Many **w) {       /* inside vdb_begin. 1: no such table */
    char db[24]; VrDb *b; int rc; const VSnap *was = vt_snap;
    snprintf(db, sizeof db, "db%d", d->no);
    if (!s->d->use || strcmp(s->d->use, db)) { free(s->d->use); s->d->use = v9_strdup(db); }
    rc = vr_need(s->d->was, db, "keys", &b, t, s->err, sizeof s->err);
    if (!rc) { vt_snap = &s->d->snap; rc = vr_head(s->d->was, *t, s->err, sizeof s->err); vt_snap = was; }
    if (rc == VU_E_NOTFOUND) { s->err[0] = 0; vt_code = 0; return 1; }
    if (rc) return rs_no(s, rc);
    if (w && !(*w = vdb_table(s->d, "keys", s->err, sizeof s->err))) { if (s->err[0]) return rs_no(s, vu_classify(0, s->err)); return 1; }
    return 0;
}
static int rs_cols(VdbKeys *s, W5Many *w, uint32_t col[4]) {
    static const char *const nm[] = {"key", "type", "expires", "value"};
    for (int k = 0; k < 4; k++) { int64_t c = w5set_find_name(w, (const uint8_t *)nm[k], (uint32_t)strlen(nm[k])); if (c < 0) { snprintf(s->err, sizeof s->err, "the table 'keys' has no column '%s'", nm[k]); return rs_no(s, VU_E_SCHEMA); } col[k] = (uint32_t)c; }
    return 0;
}
static int rs_text(const W5Val *v, uint64_t k, const uint8_t **p, uint64_t *n) {      /* a text, or the name of a label */
    if (v->valid && !v->valid[k]) return -1;
    if (v->kind == W5V_LABELS) { uint32_t c; memcpy(&c, v->data + 4 * k, 4); if (c >= v->nlevels) return -1; uint64_t a = c ? v->lends[c - 1] : 0; *p = v->lbytes + a; *n = v->lends[c] - a; return 0; }
    if (v->kind != W5V_BYTES) return -1;
    uint64_t a = k ? v->ends[k - 1] : 0; *p = v->bytes + a; *n = v->ends[k] - a;
    return 0;
}
static int rk_name(const uint8_t *p, uint64_t n, WJBuf *o) {         /* a key as it stands in the table */
    o->n = 0;
    if (n > 8 && !memcmp(p, "{\"$b64\":", 8)) { WJDoc d; wj_init(&d); int64_t x = wj_parse(&d, p, n); int rc = x < 0 ? -1 : rd_raw(&d, (uint64_t)x, o); wj_free(&d); return rc; }
    wjb_put(o, p, n); return 0;
}
static int rd_load(VdbKeys *s, RD *d) {                             /* names, types and expiry of all keys; values that may be old are thrown away */
    VrTab *t; W5Many *w = NULL; W5Val v[3]; uint32_t col[4]; WJBuf nm = {0}; int rc = rs_tab(s, d, &t, NULL);
    if (rc < 0) return -1;
    d->table = !rc;
    if (!rc && d->loaded && t->gen == d->gen) return 0;
    d->mark++; d->gen = rc ? 0 : t->gen; d->rows = 0;
    if (!rc && (rc = rs_tab(s, d, &t, &w)) < 0) return -1;
    if (w && rs_cols(s, w, col)) { w5set_close(w); return -1; }
    uint64_t rows = w ? w5set_rows(w) : 0;
    rc = 0;
    if (rows > UINT32_MAX / 2) { snprintf(s->err, sizeof s->err, "more keys than can be held"); rc = rs_no(s, VU_E_LIMIT); }
    for (uint64_t a = 0; a < rows && !rc; a += 65536) {
        uint64_t n = rows - a < 65536 ? rows - a : 65536; memset(v, 0, sizeof v);
        if (w5set_read_columns(w, col, 3, a, n, 1, v, s->err, sizeof s->err)) rc = rs_no(s, vu_classify(0, s->err));
        for (uint64_t k = 0; k < n && !rc; k++) {
            const uint8_t *p; uint64_t m; int type = 0;
            if (rs_text(&v[1], k, &p, &m)) type = -1; else for (int q = RD_STRING; q <= RD_STREAM; q++) if (m == strlen(rd_word[q]) && !memcmp(p, rd_word[q], (size_t)m)) type = q;
            if (type <= 0 || rs_text(&v[0], k, &p, &m) || rk_name(p, m, &nm)) { snprintf(s->err, sizeof s->err, "table 'keys' of db%d, row %llu: no key of this kind", d->no, VU_U(a + k)); rc = rs_no(s, VU_E_DATA); break; }
            int64_t at = rt_get(&d->t, d->k, sizeof(RK), d->n, nm.p, nm.n); RK *e = at < 0 ? rk_new(d, nm.p, nm.n) : &d->k[at];
            if (e->v) { rv_free(e->v); e->v = NULL; s->used -= e->size < s->used ? e->size : s->used; e->size = 0; }
            e->type = (uint8_t)type; e->dirty = 0; e->row = a + k; e->mark = d->mark; e->ver = 0; e->exp = INT64_MIN;
            if (!(v[2].valid && !v[2].valid[k]) && v[2].kind == W5V_DATETIME) memcpy(&e->exp, v[2].data + 8 * k, 8);
        }
        for (int k = 0; k < 3; k++) w5v_free(&v[k]);
    }
    if (w) w5set_close(w);
    free(nm.p);
    if (rc) { rd_wipe(d); return -1; }
    for (uint32_t k = d->n; k-- > 0;) if (d->k[k].mark != d->mark) rk_drop_at(s, d, k, 0);
    d->rows = rows; d->ngone = 0; d->loaded = 1; s->clock++;
    return 0;
}
static int rs_open(VdbKeys *s, int *own) {                          /* values are read inside a transaction, which holds the state still */
    *own = 0;
    if (s->d->in) return 0;
    if (!s->holds) { snprintf(s->err, sizeof s->err, "once more"); s->rc = 1; return -1; }      /* others may have written since: vdb_key_run begins again, and looks */
    int rc = vdb_begin(s->d, 0, s->err, sizeof s->err);
    if (rc) return rs_no(s, rc);
    *own = 1;
    return 0;
}
static void rs_shut(VdbKeys *s, int own) { char e[8]; if (own) vdb_rollback(s->d, NULL, e, sizeof e); vt_code = 0; }
static RD *rs_use(VdbKeys *s, int no) {                             /* with its keys, NULL: s->rc */
    RD *d = rs_db(s, no); int own;
    if (s->cv || (d->loaded && (s->holds || !s->file || d->clean == (uint32_t)s->nrun))) return d;
    if (rs_open(s, &own)) return NULL;
    int rc = rd_load(s, d);
    rs_shut(s, own); d->clean = (uint32_t)s->nrun;
    return rc ? NULL : d;
}
static int rk_load(VdbKeys *s, RD *d, RK *k) {                      /* its value, and those of its neighbours while there is room */
    VrTab *t; W5Many *w = NULL; W5Val v[2]; uint32_t col[4]; int own, rc; WJBuf nm = {0};
    if (k->v) return 0;
    if (rs_open(s, &own)) return -1;
    if ((rc = rs_tab(s, d, &t, &w)) || rs_cols(s, w, col)) { if (w) w5set_close(w); rs_shut(s, own); if (rc > 0) { snprintf(s->err, sizeof s->err, "the table 'keys' of db%d is gone", d->no); rs_no(s, VU_E_NOTFOUND); } return -1; }
    uint64_t rows = w5set_rows(w), a = k->row & ~(uint64_t)255, n = rows - a < 256 ? rows - a : 256; uint32_t two[2] = {col[0], col[3]}; uint64_t want = k->row;
    memset(v, 0, sizeof v);
    if (want >= rows) { snprintf(s->err, sizeof s->err, "a key without its row"); rc = rs_no(s, VU_E_CORRUPT); }
    else if (w5set_read_columns(w, two, 2, a, n, 1, v, s->err, sizeof s->err)) rc = rs_no(s, vu_classify(0, s->err));
    for (uint64_t q = 0; q < n && !rc; q++) {
        const uint8_t *p; uint64_t m; int64_t at; int me = a + q == want;
        if (rs_text(&v[0], q, &p, &m) || rk_name(p, m, &nm) || (at = rt_get(&d->t, d->k, sizeof(RK), d->n, nm.p, nm.n)) < 0) { if (me) rc = -1; continue; }
        RK *e = &d->k[at];
        if (e->v || e->row != a + q || rs_text(&v[1], q, &p, &m) || (!me && s->used > s->max / 2)) { if (me && !e->v) rc = -1; continue; }
        RV *z = rv_new(e->type);
        if (rv_read(z, p, m)) { rv_free(z); if (me) rc = -1; continue; }
        e->v = z; e->size = m > UINT32_MAX / 4 ? UINT32_MAX : (uint32_t)(3 * m + 200); s->used += e->size;
    }
    if (rc) { if (!s->rc) snprintf(s->err, sizeof s->err, "table 'keys' of db%d, row %llu: the value cannot be read", d->no, VU_U(want)); rs_no(s, VU_E_CORRUPT); }
    w5v_free(&v[0]); w5v_free(&v[1]); w5set_close(w); free(nm.p);
    rs_shut(s, own);
    return rc ? -1 : 0;
}
static void rs_room(VdbKeys *s) {                                   /* values that are in the table as they are can be read again */
    if (s->used <= s->max || s->cv) return;
    uint64_t left = 0;
    for (uint32_t q = 0; q < s->ndb; q++) left += s->db[q].n;
    for (uint32_t turns = 0; left && s->ndb && turns <= 2 * s->ndb && s->used > s->max / 4 * 3;) {      /* once around, from where the last search has ended */
        if (s->handq >= s->ndb) s->handq = 0;
        RD *d = &s->db[s->handq];
        if (s->handk >= d->n) { s->handk = 0; s->handq++; turns++; continue; }
        RK *e = &d->k[s->handk++]; left--; if (!e->v || e->dirty || e->row == UINT64_MAX) continue; rv_free(e->v); e->v = NULL; s->used -= e->size < s->used ? e->size : s->used; e->size = 0; }
}

/* ---- writing */

static int rs_changed(const RD *d) { if (d->ngone) return 1; for (uint32_t k = d->nmk; k-- > 0;) if (d->mk[k] < d->n && d->k[d->mk[k]].dirty) return 1; return 0; }
static int rs_dirty(const VdbKeys *s) { for (uint32_t q = 0; q < s->ndb; q++) if (rs_changed(&s->db[q])) return 1; return 0; }
static int rs_make(VdbKeys *s, int no, char *err, size_t errlen) {  /* the table as an import makes it. Outside of a transaction */
    static const char *const nm[] = {"key", "type", "expires", "value"}, *const ty[] = {"text", "nominal", "datetime", "json"};
    char db[24]; VuField f[4]; VuBuild b[4]; W5In in[4]; W5Keep keep = {0}; WJBuf body = {0};
    snprintf(db, sizeof db, "db%d", no);
    int rc = vdb_db_create(s->d, db, NULL, err, errlen);
    if (rc == VU_E_EXISTS) rc = VU_OK;
    if (rc || (rc = vdb_use(s->d, db, err, errlen))) return rc;
    memset(f, 0, sizeof f); memset(b, 0, sizeof b); memset(in, 0, sizeof in);
    for (int k = 0; k < 4; k++) { f[k].name = (char *)(uintptr_t)nm[k]; f[k].name_len = (uint32_t)strlen(nm[k]); strcpy(f[k].type, ty[k]); if (k == 2) f[k].unit = 7; vu_build_done(&b[k], &f[k], &in[k], &keep); }
    static const uint32_t none[1]; static const uint64_t ends[] = {6, 10, 13, 17, 21, 27};      /* a column of labels, not one without a type yet */
    W5In lab = {.name = in[1].name, .name_len = in[1].name_len, .kind = W5I_LABELS, .codes = none, .nlevels = 6, .lends = ends, .lbytes = (const uint8_t *)"stringlistsetzsethashstream"}; in[1] = lab;
    vu_s(&body, "{\"columns\":{\"key\":{\"not_null\":true},\"type\":{\"not_null\":true,\"values\":[\"string\",\"list\",\"set\",\"zset\",\"hash\",\"stream\"]},\"value\":{\"as\":\"keys\"}},\"key\":[\"key\"]}");
    VdbTable t; memset(&t, 0, sizeof t); t.name = "keys"; t.cols = in; t.ncols = 4;
    t.block.form = VDB_NOSQL; t.block.outer = VDB_TABLE; t.block.inner = VDB_BOTH; t.block.body = (char *)body.p; t.block.len = body.n;
    rc = vdb_create(s->d, &t, err, errlen);
    if (rc == VU_E_EXISTS) { rc = VU_OK; if (errlen) err[0] = 0; }
    w5b_keep_free(&keep); free(body.p);
    return rc;
}
static int rk_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return (x > y) - (x < y); }
typedef struct { XVal *v; uint64_t *row, n; uint32_t *who; } RPut;
static XVal rx_text(XMem *m, const WJBuf *b, int t) { char *p = (char *)xm_get(m, b->n + 1); if (!p) return xv_null(); if (b->n) memcpy(p, b->p, (size_t)b->n); p[b->n] = 0; return xv_bytes(t, p, b->n); }
static int rd_ops(VdbKeys *s, RD *d, char *err, size_t errlen) {    /* the changes of one database as one vdb_change */
    XMem mem = {0}; QRun run, *r = &run; memset(r, 0, sizeof *r); mem.max = UINT64_MAX / 2;
    r->d = s->d; r->mem = &mem; r->now = vu_now_ms() * 1000; r->err = err; r->errlen = errlen;
    QTab t; memset(&t, 0, sizeof t); RPut put[3]; memset(put, 0, sizeof put);      /* 0: new, 1: changed, 2: only when it expires */
    uint32_t nd[3] = {0}; W5Op op[4]; W5In in[8]; uint32_t no = 0, nin = 0; W5Keep keep = {0}; WJBuf b = {0}; int rc = VU_OK;
    memset(op, 0, sizeof op);
    rd_marks(d);
    for (uint32_t y = 0; y < d->nmk; y++) { const RK *k = &d->k[d->mk[y]]; nd[k->row == UINT64_MAX ? 0 : k->dirty & RD_VAL ? 1 : 2]++; }
    if (!nd[0] && !nd[1] && !nd[2] && !d->ngone) return VU_OK;
    char db[24]; snprintf(db, sizeof db, "db%d", d->no); const VSnap *was = vt_snap;
    if ((rc = vdb_use(s->d, db, err, errlen)) || (rc = vr_need(s->d->was, s->d->use, "keys", &t.b, &t.t, err, errlen))) return rc;
    vt_snap = &s->d->snap;
    if (!(rc = vr_head(s->d->was, t.t, err, errlen)) && !(rc = vt_rules(s->d->was, t.t, &t.ru, err, errlen))) rc = vt_fields(s->d->file, s->d->was, t.b, t.t, &t.c, err, errlen);
    vt_snap = was;
    t.db = s->d->use; t.name = "keys";
    int64_t at[4]; static const char *const nm[] = {"key", "type", "expires", "value"};
    for (int k = 0; k < 4 && !rc; k++) if ((at[k] = vu_schema_find(&t.c, nm[k], strlen(nm[k]))) < 0) rc = vu_fail(err, errlen, VU_E_SCHEMA, "the table 'keys' has no column '%s'", nm[k]);
    for (int g = 0; g < 3; g++) if (nd[g]) { put[g].v = (XVal *)xm_get(&mem, (uint64_t)nd[g] * 4 * sizeof(XVal)); put[g].row = (uint64_t *)xm_get(&mem, (uint64_t)nd[g] * 8); put[g].who = (uint32_t *)xm_get(&mem, (uint64_t)nd[g] * 4); }
    uint64_t *ord = (uint64_t *)edit_xmalloc(((size_t)nd[0] + nd[1] + nd[2] + 1) * 16), no2 = 0;      /* rows go up */
    for (uint32_t y = 0; y < d->nmk; y++) { ord[2 * no2] = d->k[d->mk[y]].row; ord[2 * no2++ + 1] = d->mk[y]; }
    if (no2 > 1) qsort(ord, (size_t)no2, 16, rk_u64);
    for (uint64_t z = 0; z < no2 && !rc; z++) {
        RK *e = &d->k[ord[2 * z + 1]]; int g = e->row == UINT64_MAX ? 0 : e->dirty & RD_VAL ? 1 : 2; RPut *p = &put[g]; XVal *x = p->v + 4 * p->n; p->who[p->n] = (uint32_t)ord[2 * z + 1]; p->row[p->n++] = e->row;
        b.n = 0; if (!wj_utf8(e->k.p, e->k.n) || (e->k.n > 8 && !memcmp(e->k.p, "{\"$b64\":", 8))) { vu_s(&b, "{\"$b64\":"); b64(e->k.p, e->k.n, &b); vu_s(&b, "}"); } else wjb_put(&b, e->k.p, e->k.n);
        x[0] = rx_text(&mem, &b, XV_TEXT);
        b.n = 0; vu_s(&b, rd_word[e->type]); x[1] = rx_text(&mem, &b, XV_TEXT);
        x[2] = xv_null(); if (e->exp != INT64_MIN) { b.n = 0; w5_iso(e->exp, 7, &b); x[2] = rx_text(&mem, &b, XV_TEXT); }
        if (g == 2) continue;
        b.n = 0; rv_json(e->v, &b); x[3] = rx_text(&mem, &b, XV_JSON);
        uint32_t was_size = e->size; e->size = b.n > UINT32_MAX / 4 ? UINT32_MAX : (uint32_t)(3 * b.n + 200); s->used += e->size; s->used -= was_size < s->used ? was_size : s->used;
    }
    free(ord);
#define RD_IN(g, c) (rc = rc ? rc : qw_in(r, &t, (uint32_t)at[c], put[g].v + (c), 4, put[g].n, &in[nin++], &keep))
    if (!rc && put[1].n) { op[no].op = W5OP_UPDATE; op[no].rows = put[1].row; op[no].nrows = put[1].n; op[no].in = &in[nin]; op[no++].ncols = 3; RD_IN(1, 1); RD_IN(1, 2); RD_IN(1, 3); }
    if (!rc && put[2].n) { op[no].op = W5OP_UPDATE; op[no].rows = put[2].row; op[no].nrows = put[2].n; op[no].in = &in[nin]; op[no++].ncols = 1; RD_IN(2, 2); }
    if (!rc && d->ngone) { qsort(d->gone, (size_t)d->ngone, 8, rk_u64); op[no].op = W5OP_DELETE; op[no].rows = d->gone; op[no++].nrows = d->ngone; }
    if (!rc && put[0].n) { op[no].op = W5OP_APPEND; op[no].in = &in[nin]; op[no++].ncols = 4; RD_IN(0, 0); RD_IN(0, 1); RD_IN(0, 2); RD_IN(0, 3); }
#undef RD_IN
    QCmd kc; memset(&kc, 0, sizeof kc); kc.keep = s->keep; kc.label = s->label;
    if (!rc) rc = qw_send(r, &kc, s->d->use, "keys", op, no);
    if (!rc) for (uint64_t k = 0; k < put[0].n; k++) d->k[put[0].who[k]].mark = (uint32_t)k;      /* where it will stand among the new ones */
    vu_schema_free(&t.c); w5b_keep_free(&keep); xm_free(&mem); free(b.p);
    return rc;
}
static void rd_written(RD *d) {                                      /* the rows as they are now */
    uint64_t left = d->rows - d->ngone, more = 0;
    const int some = !d->ngone;                                      /* no row has gone: the numbers of the others stay */
    for (uint32_t y = 0; y < (some ? d->nmk : d->n); y++) {
        RK *e = &d->k[some ? d->mk[y] : y];
        if (e->row == UINT64_MAX) { e->row = left + e->mark; more++; }
        else if (d->ngone) { uint64_t lo = 0, hi = d->ngone; while (lo < hi) { uint64_t m = lo + (hi - lo) / 2; if (d->gone[m] < e->row) lo = m + 1; else hi = m; } e->row -= lo; }
        e->dirty = 0; e->mark = d->mark;
    }
    d->rows = left + more; d->ngone = 0; d->nmk = 0;
}
static int rs_send(VdbKeys *s, char *err, size_t errlen) {          /* inside vdb_begin: everything that is marked, and the commit. 1: a table is missing */
    int rc = VU_OK; char db[24];
    uint8_t *did = (uint8_t *)edit_xcalloc((size_t)s->ndb + 1);
    for (uint32_t q = 0; q < s->ndb && !rc; q++) if (rs_changed(&s->db[q])) { if (!s->db[q].table) rc = 1; else { did[q] = 1; rc = rd_ops(s, &s->db[q], err, errlen); } }
    if (!rc) rc = vdb_commit(s->d, err, errlen);
    if (!rc) for (uint32_t q = 0; q < s->ndb; q++) if (did[q]) {
        rd_written(&s->db[q]); snprintf(db, sizeof db, "db%d", s->db[q].no);
        if (s->d->nest) continue;                                    /* a program writes in its own transaction: what is in memory is what it sees */
        s->db[q].gen = 0; for (uint32_t k = 0; k < s->d->ndid; k++) if (!strcmp(s->d->did[k].db, db)) s->db[q].gen = s->d->did[k].gen;
    }
    free(did);
    if (!rc || (rc == VU_E_UNSUPPORTED && s->keep)) { s->keep = 0; free(s->label); s->label = NULL; }      /* a version that cannot be kept is said once, it does not stop everything after it */
    if (!rc) { s->due = 0; s->saved = vu_now_ms(); }
    return rc;
}
static int rs_flush_go(VdbKeys *s, char *err, size_t errlen);
static int rs_flush(VdbKeys *s, char *err, size_t errlen) { s->d->sys++; const int rc = rs_flush_go(s, err, errlen); s->d->sys--; return rc; }
static int rs_flush_go(VdbKeys *s, char *err, size_t errlen) {
    int rc = VU_OK; char e[8];
    if (!rs_dirty(s)) { s->due = 0; return VU_OK; }
    for (uint32_t q = 0; q < s->ndb && !rc; q++) if (!s->db[q].table && rs_changed(&s->db[q]) && !(rc = rs_make(s, s->db[q].no, err, errlen))) s->db[q].table = 1;
    for (int k = 0; !rc; k++) {
        if ((rc = vdb_begin(s->d, k > 3, err, errlen))) break;
        rc = rs_send(s, err, errlen);
        if (s->d->in) vdb_rollback(s->d, NULL, e, sizeof e);
        if (rc != VU_E_CONFLICT || k > 6) break;
        rc = VU_OK; err[0] = 0;
    }
    vt_code = 0;
    return rc > 0 ? VU_E_OTHER : rc;
}

/* ================================================================ 4. answers, arguments, keys */

static void ro_s(RQ *q, const char *t) { vu_f(q->o, "+%s\r\n", t); }
#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
static void ro_err(RQ *q, const char *f, ...) {                      /* the first one counts */
    char t[600]; va_list a;
    if (q->bad) return;
    q->bad = 1;
    va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
    for (char *p = t; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    vu_f(q->o, "-%s\r\n", t);
}
static void ro_i(RQ *q, int64_t v) { vu_f(q->o, ":%lld\r\n", (long long)v); }
static void ro_b(RQ *q, const void *p, uint64_t n) { vu_f(q->o, "$%llu\r\n", VU_U(n)); if (n) wjb_put(q->o, p, n); vu_s(q->o, "\r\n"); }
static void ro_z(RQ *q, const char *t) { ro_b(q, t, strlen(t)); }
static int ro_3(const RQ *q) { return q->c && q->c->proto == 3; }
static void ro_nil(RQ *q) { vu_s(q->o, ro_3(q) ? "_\r\n" : "$-1\r\n"); }
static void ro_none(RQ *q) { vu_s(q->o, ro_3(q) ? "_\r\n" : "*-1\r\n"); }
static void ro_a(RQ *q, uint64_t n) { vu_f(q->o, "*%llu\r\n", VU_U(n)); }
static void ro_m(RQ *q, uint64_t n) { if (ro_3(q)) vu_f(q->o, "%%%llu\r\n", VU_U(n)); else ro_a(q, 2 * n); }
static void ro_set(RQ *q, uint64_t n) { vu_f(q->o, "%c%llu\r\n", ro_3(q) ? '~' : '*', VU_U(n)); }
static void ro_len(RQ *q, uint64_t at, char sign, uint64_t n) {      /* how many there are is known at the end: its line goes in at this place */
    char t[32]; int m = snprintf(t, sizeof t, "%c%llu\r\n", sign, VU_U(n)); uint64_t was = q->o->n;
    wjb_put(q->o, t, (uint64_t)m); memmove(q->o->p + at + m, q->o->p + at, (size_t)(was - at)); memcpy(q->o->p + at, t, (size_t)m);
}
static void rx_dbl(double x, WJBuf *o) {                             /* the shortest text that reads as the same number */
    char t[40], dg[24]; int p, nd = 0, neg;
    if (isnan(x)) { vu_s(o, "nan"); return; }
    if (isinf(x)) { vu_s(o, x < 0 ? "-inf" : "inf"); return; }
    if (x == 0) { vu_s(o, signbit(x) ? "-0" : "0"); return; }
    if (fabs(x) < 4503599627370496.0 && x == (double)(int64_t)x) { vu_f(o, "%lld", (long long)x); return; }
    for (p = 1; p <= 17; p++) { snprintf(t, sizeof t, "%.*e", p - 1, x); if (strtod(t, NULL) == x) break; }
    neg = t[0] == '-'; const char *c = t + neg;
    for (; *c && *c != 'e'; c++) if (*c >= '0' && *c <= '9') dg[nd++] = *c;
    int e = atoi(c + 1); while (nd > 1 && dg[nd - 1] == '0') nd--;
    int K = e - nd + 1, ae = e < 0 ? -e : e;
    if (neg) vu_s(o, "-");
    if (K >= 0 && ae < nd + 7) { wjb_put(o, dg, (uint64_t)nd); for (int k = 0; k < K; k++) vu_s(o, "0"); return; }
    if (K < 0 && (K > -7 || ae < 4)) {
        if (e < 0) { vu_s(o, "0."); for (int k = 0; k < -e - 1; k++) vu_s(o, "0"); wjb_put(o, dg, (uint64_t)nd); }
        else { wjb_put(o, dg, (uint64_t)e + 1); vu_s(o, "."); wjb_put(o, dg + e + 1, (uint64_t)(nd - e - 1)); }
        return;
    }
    wjb_put(o, dg, 1); if (nd > 1) { vu_s(o, "."); wjb_put(o, dg + 1, (uint64_t)nd - 1); }
    vu_f(o, "e%c%d", e < 0 ? '-' : '+', ae);
}
static void ro_d(RQ *q, double x) { WJBuf b = {0}; rx_dbl(x, &b); if (ro_3(q)) { vu_s(q->o, ","); wjb_put(q->o, b.p, b.n); vu_s(q->o, "\r\n"); } else ro_b(q, b.p, b.n); free(b.p); }
static const char RE_INT[] = "ERR value is not an integer or out of range", RE_SYN[] = "ERR syntax error", RE_TYPE[] = "WRONGTYPE Operation against a key holding the wrong kind of value", RE_KEY[] = "ERR no such key", RE_FLT[] = "ERR value is not a valid float";

static int ra_is(RA a, const char *w) { return ieq(a.p, a.n, w); }
static int ra_same(RA a, RA b) { return a.n == b.n && !memcmp(a.p, b.p, (size_t)a.n); }
static int rx_int(const uint8_t *p, uint64_t n, int64_t *v) {        /* only as a number is written, no 007 and no +1 */
    if (!n || n > 20 || (p[0] == '0' && n > 1) || (p[0] == '-' && (n < 2 || p[1] < '1' || p[1] > '9')) || (p[0] != '-' && (p[0] < '0' || p[0] > '9'))) return 0;
    return as_int(p, n, v);
}
static int ra_int(RQ *q, RA a, int64_t *v) { if (rx_int(a.p, a.n, v)) return 0; ro_err(q, "%s", RE_INT); return -1; }
static int ra_num(RA a, double *v) { char *e, t[128]; if (!a.n || a.n > 127 || a.p[0] == ' ' || (a.p[0] >= 9 && a.p[0] <= 13)) return -1; memcpy(t, a.p, (size_t)a.n); t[a.n] = 0; *v = strtod(t, &e); return *e || strlen(t) != a.n || isnan(*v) ? -1 : 0; }
static int ra_big(const uint8_t *p, uint64_t n, long double *v) { char *e, t[256]; if (!n || n > 255 || p[0] == ' ' || (p[0] >= 9 && p[0] <= 13)) return -1; memcpy(t, p, (size_t)n); t[n] = 0; *v = strtold(t, &e); return *e || strlen(t) != n || isnan((double)*v) ? -1 : 0; }
#ifdef __MINGW32__
#define RX_PRINT __mingw_snprintf                /* the one of Windows knows no long double */
#else
#define RX_PRINT snprintf
#endif
static void rx_big(long double v, WJBuf *o) { char t[5200]; int n = 0;
    if (LDBL_MANT_DIG > 53) n = RX_PRINT(t, sizeof t, "%.17Lf", v);
    else for (int d = 0; d <= 17; d++) { n = snprintf(t, sizeof t, "%.*f", d, (double)v); if (strtod(t, NULL) == (double)v) break; }      /* no more bits than a double: the fewest digits that say it */
    if (n > 0 && strchr(t, '.')) { while (n > 1 && t[n - 1] == '0') n--; if (t[n - 1] == '.') n--; } t[n] = 0; o->n = 0; vu_s(o, !strcmp(t, "-0") ? "0" : t); }
static int rx_glob(const uint8_t *p, uint64_t n, const uint8_t *s, uint64_t m, int *budget) {      /* * ? [a-c] [^a] \x. budget: a pattern of many * does not run for ever */
    while (n && m) {
        if (--*budget < 0) return 0;
        if (*p == '*') {
            while (n > 1 && p[1] == '*') { p++; n--; }
            if (n == 1) return 1;
            for (; ; s++, m--) { if (rx_glob(p + 1, n - 1, s, m, budget)) return 1; if (!m || *budget < 0) return 0; }
        }
        if (*p == '[') {
            int not = 0, hit = 0; p++; n--;
            if (n && *p == '^') { not = 1; p++; n--; }
            for (;;) {
                if (!n) { p--; n++; break; }
                if (*p == '\\' && n >= 2) { p++; n--; hit |= *p == *s; }
                else if (*p == ']') break;
                else if (n >= 3 && p[1] == '-') { uint8_t a = p[0], b = p[2]; if (a > b) { uint8_t t = a; a = b; b = t; } p += 2; n -= 2; hit |= *s >= a && *s <= b; }
                else hit |= *p == *s;
                p++; n--;
            }
            if (hit == not) return 0;
        } else {
            if (*p == '\\' && n >= 2) { p++; n--; if (*p != *s) return 0; }
            else if (*p != '?' && *p != *s) return 0;
        }
        s++; m--; p++; n--;
    }
    if (!m) while (n && *p == '*') { p++; n--; }
    return !n && !m;
}
static int ra_glob(RA pat, const uint8_t *s, uint64_t m) { int b = 1000000; return rx_glob(pat.p, pat.n, s, m, &b); }

static int rk_late(const RQ *q, const RK *k) { return k->exp != INT64_MIN && q->now && k->exp <= q->now; }
static RK *rk_of(RQ *q, RD *d, RA a) {                               /* a key that is there; pointers last until keys come or go */
    int64_t at = rt_get(&d->t, d->k, sizeof(RK), d->n, a.p, a.n); VdbKeys *s = q->st;
    if (at < 0) return NULL;
    if (!rk_late(q, &d->k[at])) return &d->k[at];
    if (s->writes || s->holds) { rk_drop_at(s, d, (uint32_t)at, 1); s->expired++; if (!s->due) s->due = q->now + 1000; }
    return NULL;
}
static RV *rk_val(RQ *q, RD *d, RK *k) { if (!k->v && rk_load(q->st, d, k)) { q->bad = 1; return NULL; } return k->v; }
static void kt(RQ *q, RA a);
static int kd(RQ *q, RA a);
static RV *kv_there(RQ *q, RA a) { RK *k = rk_of(q, q->db, a); return k && k->v && !rv_none(k->v) ? k->v : NULL; }
static RV *kv(RQ *q, RA a, int type) {                               /* NULL: not there, or q->bad. type 0: any */
    RK *k = rk_of(q, q->db, a);
    if (!k) { q->st->misses++; return NULL; }
    q->st->hits++;
    if (type && k->type != type) { ro_err(q, "%s", RE_TYPE); return NULL; }
    RV *v = rk_val(q, q->db, k);
    if (v && v->type == RD_HASH && !v->n) { if (q->st->writes || q->st->holds) kd(q, a); return NULL; }      /* its last field went while it was only read */
    if (v && v->timed && q->now) {                                    /* fields whose time is over */
        uint32_t did = 0; for (uint32_t i = v->n; v->timed && i-- > 0;) if (v->it[i].s != 0 && v->it[i].s <= (double)q->now) { rv_del(v, i); did++; }
        if (did) { q->st->expired += did; if (q->st->writes || q->st->holds) kt(q, a); else if (v->n) return v; return kv_there(q, a); }
    }
    return v;
}
static void rq_touch(RQ *q, const RD *d, RA a) { if (q->st->nwatch) for (VdbKeyConn *c = q->st->c; c; c = c->next) for (uint32_t k = 0; k < c->nw; k++) if (c->w[k].db == d->no && !rb_cmp(c->w[k].key.p, c->w[k].key.n, a.p, a.n)) c->w[k].hit = 1; }
static void kt_in(RQ *q, RD *d, RA a) {                              /* the value of this key has changed; one with nothing in it goes */
    VdbKeys *s = q->st; int64_t at = rt_get(&d->t, d->k, sizeof(RK), d->n, a.p, a.n);
    if (at < 0) return;
    if (!s->due) s->due = q->now + 1000;
    RK *k = &d->k[at]; rq_touch(q, d, a);
    if (k->v && rv_none(k->v)) { rk_drop_at(s, d, (uint32_t)at, 1); return; }
    rk_mark(d, k, RD_VAL); k->ver = ++s->clock;
}
static void kt(RQ *q, RA a) { kt_in(q, q->db, a); }
static RV *km(RQ *q, RA a, int type) {                               /* made when it is not there; kt has to follow */
    RV *v = kv(q, a, type);
    if (v || q->bad) return v;
    RK *k = rk_new(q->db, a.p, a.n); k->type = (uint8_t)type; rk_mark(q->db, k, RD_VAL); k->ver = ++q->st->clock;
    return k->v = rv_new(type);
}
static int kd_in(RQ *q, RD *d, RA a) { RK *k = rk_of(q, d, a); if (!k) return 0; rq_touch(q, d, a); rk_drop_at(q->st, d, (uint32_t)(k - d->k), 1); if (!q->st->due) q->st->due = q->now + 1000; return 1; }
static int kd(RQ *q, RA a) { return kd_in(q, q->db, a); }
static void kp(RQ *q, RD *d, RA a, RV *v, int64_t exp) {             /* this value takes the place of what was there; the row stays the same one */
    RK *k = rk_of(q, d, a); VdbKeys *s = q->st;
    if (rv_none(v)) { rv_free(v); if (k) kd_in(q, d, a); return; }
    rq_touch(q, d, a);
    if (!k) k = rk_new(d, a.p, a.n); else rv_free(k->v);
    k->v = v; k->type = (uint8_t)v->type; k->exp = exp; rk_mark(d, k, RD_VAL); k->dirty = RD_VAL; k->ver = ++s->clock;
    if (!s->due) s->due = q->now + 1000;
}
static void kx(RQ *q, RK *k, int64_t exp) { if (k->exp == exp) return; rq_touch(q, q->db, (RA){k->k.p, k->k.n}); k->exp = exp; rk_mark(q->db, k, RD_EXP); k->ver = ++q->st->clock; if (!q->st->due) q->st->due = q->now + 1000; }
static int rq_wait(RQ *q, RA t) {                                    /* 0: now it waits, or it has waited long enough */
    double x;
    if (ra_num(t, &x) || x > 1e15) { ro_err(q, "ERR timeout is not a float or out of range"); return -1; }
    if (x < 0) { ro_err(q, "ERR timeout is negative"); return -1; }
    if (q->in_exec || q->late) return 1;
    q->wait = 1; q->ms = (int64_t)ceil(x * 1000);
    return 0;
}
static uint64_t rq_random(void) { static __thread uint64_t s; if (!s) { uint8_t r[8]; if (!v9_random_bytes(r, 8)) memcpy(&s, r, 8); s |= 1; } s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s * 0x2545F4914F6CDD1Dull; }

/* ================================================================ 5. commands: strings and bits */

static const uint8_t *rs_str(const RV *v, uint64_t *n) { *n = v ? v->str.n : 0; return v && v->str.p ? v->str.p : (const uint8_t *)""; }
static void ro_str(RQ *q, const RV *v) { uint64_t n; const uint8_t *p = rs_str(v, &n); if (v) ro_b(q, p, n); else ro_nil(q); }
static RV *rs_val(const uint8_t *p, uint64_t n) { RV *v = rv_new(RD_STRING); wjb_put(&v->str, p, n); return v; }
static int rq_exp(RQ *q, RA unit, RA a, int64_t *exp) {              /* EX, PX, EXAT, PXAT. -1: said why */
    int64_t v; int sec = ra_is(unit, "ex") || ra_is(unit, "exat"), rel = ra_is(unit, "ex") || ra_is(unit, "px");
    if (ra_int(q, a, &v)) return -1;
    if (v <= 0 || (sec && v > INT64_MAX / 1000) || (rel && v * (sec ? 1000 : 1) > INT64_MAX - q->now)) { char w[24]; snprintf(w, sizeof w, "%.*s", (int)(q->a[0].n < 23 ? q->a[0].n : 23), (const char *)q->a[0].p); for (char *p = w; *p; p++) *p = (char)tolower((uint8_t)*p); ro_err(q, "ERR invalid expire time in '%s' command", w); return -1; }
    if (sec) v *= 1000;
    if (rel) { if (!q->now) { ro_err(q, "ERR an expiry counted from a moment that the file does not say"); return -1; } v += q->now; }
    *exp = v;
    return 0;
}
static void rc_set(RQ *q) {
    int nx = 0, xx = 0, get = 0, keep = 0, has = 0; int64_t exp = INT64_MIN;
    for (uint32_t k = 3; k < q->n; k++) {
        RA a = q->a[k];
        if (ra_is(a, "nx") && !xx) nx = 1; else if (ra_is(a, "xx") && !nx) xx = 1; else if (ra_is(a, "get")) get = 1; else if (ra_is(a, "keepttl") && !has) keep = 1;
        else if (!has && !keep && k + 1 < q->n && (ra_is(a, "ex") || ra_is(a, "px") || ra_is(a, "exat") || ra_is(a, "pxat"))) { has = 1; if (rq_exp(q, a, q->a[++k], &exp)) return; }
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    RV *old = NULL; RK *e = rk_of(q, q->db, q->a[1]);
    if (get) { old = kv(q, q->a[1], RD_STRING); if (q->bad) return; ro_str(q, old); e = rk_of(q, q->db, q->a[1]); }
    if ((nx && e) || (xx && !e)) { if (!get) ro_nil(q); return; }
    if (keep && e) exp = e->exp;
    if (exp != INT64_MIN && q->now && exp <= q->now) { kd(q, q->a[1]); if (!get) ro_s(q, "OK"); return; }
    kp(q, q->db, q->a[1], rs_val(q->a[2].p, q->a[2].n), exp);
    if (!get) ro_s(q, "OK");
}
static void rc_setex(RQ *q) { RA u = {(const uint8_t *)(tolower(q->a[0].p[0]) == 'p' ? "px" : "ex"), 2}; int64_t exp; if (rq_exp(q, u, q->a[2], &exp)) return; kp(q, q->db, q->a[1], rs_val(q->a[3].p, q->a[3].n), exp); ro_s(q, "OK"); }
static void rc_setnx(RQ *q) { if (rk_of(q, q->db, q->a[1])) { ro_i(q, 0); return; } kp(q, q->db, q->a[1], rs_val(q->a[2].p, q->a[2].n), INT64_MIN); ro_i(q, 1); }
static void rc_get(RQ *q) { RV *v = kv(q, q->a[1], RD_STRING); if (!q->bad) ro_str(q, v); }
static void rc_getset(RQ *q) { RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return; ro_str(q, v); kp(q, q->db, q->a[1], rs_val(q->a[2].p, q->a[2].n), INT64_MIN); }
static void rc_getdel(RQ *q) { RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return; ro_str(q, v); if (v) kd(q, q->a[1]); }
static void rc_getex(RQ *q) {
    int64_t exp = 0; int has = 0;
    if (q->n == 3 && ra_is(q->a[2], "persist")) { has = 1; exp = INT64_MIN; }
    else if (q->n == 4 && (ra_is(q->a[2], "ex") || ra_is(q->a[2], "px") || ra_is(q->a[2], "exat") || ra_is(q->a[2], "pxat"))) { has = 1; if (rq_exp(q, q->a[2], q->a[3], &exp)) return; }
    else if (q->n != 2) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    ro_str(q, v);
    if (v && has) { if (exp != INT64_MIN && exp <= q->now) kd(q, q->a[1]); else kx(q, rk_of(q, q->db, q->a[1]), exp); }
}
static void rc_mget(RQ *q) { ro_a(q, q->n - 1); for (uint32_t k = 1; k < q->n && !q->bad; k++) { RK *e = rk_of(q, q->db, q->a[k]); if (!e || e->type != RD_STRING) ro_nil(q); else { RV *v = rk_val(q, q->db, e); if (v) ro_str(q, v); } } }
static void rc_mset(RQ *q) {
    int nx = q->a[0].n == 6;
    if (q->n % 2 == 0) { ro_err(q, "ERR wrong number of arguments for '%s' command", nx ? "msetnx" : "mset"); return; }
    if (nx) for (uint32_t k = 1; k < q->n; k += 2) if (rk_of(q, q->db, q->a[k])) { ro_i(q, 0); return; }
    for (uint32_t k = 1; k < q->n; k += 2) kp(q, q->db, q->a[k], rs_val(q->a[k + 1].p, q->a[k + 1].n), INT64_MIN);
    if (nx) ro_i(q, 1); else ro_s(q, "OK");
}
#define RQ_MOST (512ull << 20)
static uint64_t rq_most(const RQ *q) { if (q->st->cv) return q->st->cv->max_value; uint64_t m = q->st->d->mem_max; return m && m / 4 < RQ_MOST ? m / 4 : RQ_MOST; }      /* a value is there more than once while it is written */
static void rc_append(RQ *q) { RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return; if ((v ? v->str.n : 0) + q->a[2].n > rq_most(q)) { ro_err(q, "ERR string exceeds maximum allowed size (proto-max-bulk-len)"); return; } if (!v) v = km(q, q->a[1], RD_STRING); wjb_put(&v->str, q->a[2].p, q->a[2].n); ro_i(q, (int64_t)v->str.n); kt(q, q->a[1]); }
static void rc_strlen(RQ *q) { RV *v = kv(q, q->a[1], RD_STRING); if (!q->bad) ro_i(q, v ? (int64_t)v->str.n : 0); }
static int rs_long(RQ *q, RV *v, uint64_t n) { static const uint8_t z[256]; if (n > rq_most(q)) { ro_err(q, "ERR string exceeds maximum allowed size (proto-max-bulk-len)"); return -1; } while (v->str.n < n) wjb_put(&v->str, z, n - v->str.n > 256 ? 256 : n - v->str.n); return 0; }
static void rc_setrange(RQ *q) {
    int64_t at; RA w = q->a[3];
    if (ra_int(q, q->a[2], &at)) return;
    if (at < 0) { ro_err(q, "ERR offset is out of range"); return; }
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    if (!w.n) { ro_i(q, v ? (int64_t)v->str.n : 0); return; }
    if ((uint64_t)at + w.n > rq_most(q)) { ro_err(q, "ERR string exceeds maximum allowed size (proto-max-bulk-len)"); return; }
    if (!v) v = km(q, q->a[1], RD_STRING);
    rs_long(q, v, (uint64_t)at + w.n); memcpy(v->str.p + at, w.p, (size_t)w.n);
    ro_i(q, (int64_t)v->str.n); kt(q, q->a[1]);
}
static int rx_range(int64_t *a, int64_t *b, uint64_t n) {            /* from .. to, both counted, from the end when negative. 0: nothing */
    int64_t m = (int64_t)n;
    if (*a < 0) *a = *a + m < 0 ? 0 : *a + m;
    if (*b < 0) *b += m;
    if (*b >= m) *b = m - 1;
    return *a <= *b && *a < m && *b >= 0;
}
static int rx_srange(int64_t *a, int64_t *b, uint64_t n) {           /* the same in a text: an end before its first byte is its first byte */
    if (*b < 0 && *b < -(int64_t)n) *b = n ? 0 : -1;
    return rx_range(a, b, n);
}
static void rc_getrange(RQ *q) { int64_t a, b; uint64_t n; if (ra_int(q, q->a[2], &a) || ra_int(q, q->a[3], &b)) return; RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return; const uint8_t *p = rs_str(v, &n); if (!(a < 0 && b < 0 && a > b) && rx_srange(&a, &b, n)) ro_b(q, p + a, (uint64_t)(b - a + 1)); else ro_b(q, "", 0); }
static void rq_incr(RQ *q, int64_t by) {
    RV *v = kv(q, q->a[1], RD_STRING); int64_t x = 0; if (q->bad) return;
    if (v && !rx_int(v->str.p, v->str.n, &x)) { ro_err(q, "%s", RE_INT); return; }
    if (__builtin_add_overflow(x, by, &x)) { ro_err(q, "ERR increment or decrement would overflow"); return; }
    if (!v) v = km(q, q->a[1], RD_STRING);
    v->str.n = 0; vu_f(&v->str, "%lld", (long long)x); ro_i(q, x); kt(q, q->a[1]);
}
static void rc_incr(RQ *q) { rq_incr(q, 1); }
static void rc_decr(RQ *q) { rq_incr(q, -1); }
static void rc_incrby(RQ *q) { int64_t v; if (!ra_int(q, q->a[2], &v)) rq_incr(q, v); }
static void rc_decrby(RQ *q) { int64_t v; if (ra_int(q, q->a[2], &v)) return; if (v == INT64_MIN) { ro_err(q, "ERR decrement would overflow"); return; } rq_incr(q, -v); }
static void rc_incrbyfloat(RQ *q) {
    long double x = 0, y; RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    if ((v && ra_big(v->str.p, v->str.n, &x)) || ra_big(q->a[2].p, q->a[2].n, &y)) { ro_err(q, "%s", RE_FLT); return; }
    x += y; if (isnan(x) || isinf(x)) { ro_err(q, "ERR increment would produce NaN or Infinity"); return; }
    if (!v) v = km(q, q->a[1], RD_STRING);
    rx_big(x, &v->str); ro_str(q, v); kt(q, q->a[1]);
}
static int ra_bit(RQ *q, RA a, uint64_t *o) { int64_t v; if (!rx_int(a.p, a.n, &v) || v < 0 || (uint64_t)v >= rq_most(q) * 8) { ro_err(q, "ERR bit offset is not an integer or out of range"); return -1; } *o = (uint64_t)v; return 0; }
static void rc_setbit(RQ *q) {
    uint64_t at; if (ra_bit(q, q->a[2], &at)) return;
    if (q->a[3].n != 1 || (q->a[3].p[0] | 1) != '1') { ro_err(q, "ERR bit is not an integer or out of range"); return; }
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    int on = q->a[3].p[0] == '1'; uint64_t was_n = v ? v->str.n : 0; int fresh = !v;
    if (fresh) v = km(q, q->a[1], RD_STRING);
    rs_long(q, v, at / 8 + 1);
    uint8_t *b = &v->str.p[at / 8], m = (uint8_t)(128 >> (at & 7)); int was = (*b & m) != 0;
    if (on) *b |= m; else *b = (uint8_t)(*b & ~m);
    ro_i(q, was); if (was != on || fresh || v->str.n != was_n) kt(q, q->a[1]);
}
static void rc_getbit(RQ *q) { uint64_t at, n; if (ra_bit(q, q->a[2], &at)) return; RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return; const uint8_t *p = rs_str(v, &n); ro_i(q, at / 8 < n && (p[at / 8] & (128 >> (at & 7)))); }
static int rx_bitrange(RQ *q, uint32_t k, uint64_t n, int64_t *a, int64_t *b, int *bit) {      /* [from [to [BYTE|BIT]]], as bits. 0: nothing in it, -1 */
    *a = 0; *b = -1; *bit = 0;
    if (k < q->n && ra_int(q, q->a[k], a)) return -1;
    if (k + 1 < q->n && ra_int(q, q->a[k + 1], b)) return -1;
    if (k + 2 < q->n) { if (ra_is(q->a[k + 2], "bit")) *bit = 1; else if (!ra_is(q->a[k + 2], "byte")) { ro_err(q, "%s", RE_SYN); return -1; } }
    if (!rx_srange(a, b, *bit ? n * 8 : n)) return 0;
    if (!*bit) { *a *= 8; *b = *b * 8 + 7; }
    return 1;
}
static void rc_bitcount(RQ *q) {
    int64_t a, b, c = 0; int bit; uint64_t n;
    if (q->n == 3 || q->n > 5) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    const uint8_t *p = rs_str(v, &n); int r = rx_bitrange(q, 2, n, &a, &b, &bit); if (r < 0) return;
    if (q->n > 3) { int64_t x, y; if (ra_int(q, q->a[2], &x) || ra_int(q, q->a[3], &y)) return; if (x < 0 && y < 0 && x > y) r = 0; }
    if (r) { while (a <= b && (a & 7)) { c += (p[a / 8] >> (7 - (a & 7))) & 1; a++; } while (a + 7 <= b) { c += __builtin_popcount(p[a / 8]); a += 8; } while (a <= b) { c += (p[a / 8] >> (7 - (a & 7))) & 1; a++; } }
    ro_i(q, c);
}
static void rc_bitpos(RQ *q) {
    int64_t a, b; int bit, one; uint64_t n;
    if (q->a[2].n != 1 || (q->a[2].p[0] | 1) != '1') { ro_err(q, "ERR The bit argument must be 1 or 0."); return; }
    if (q->n > 6) { ro_err(q, "%s", RE_SYN); return; }
    one = q->a[2].p[0] == '1';
    RV *v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
    const uint8_t *p = rs_str(v, &n); int r = rx_bitrange(q, 3, n, &a, &b, &bit); if (r < 0) return;
    if (!v) { ro_i(q, one ? -1 : 0); return; }
    if (r) for (; a <= b; ) { if (!(a & 7) && a + 7 <= b && p[a / 8] == (one ? 0 : 255)) { a += 8; continue; } if (((p[a / 8] >> (7 - (a & 7))) & 1) == one) { ro_i(q, a); return; } a++; }
    ro_i(q, r && !one && q->n < 5 ? (int64_t)n * 8 : -1);            /* a 0 stands behind the end, when no end was named */
}
static void rc_bitop(RQ *q) {
    int op = ra_is(q->a[1], "and") ? 1 : ra_is(q->a[1], "or") ? 2 : ra_is(q->a[1], "xor") ? 3 : ra_is(q->a[1], "not") ? 4 : 0; uint64_t most = 0, n;
    if (!op) { ro_err(q, "%s", RE_SYN); return; }
    if (op == 4 && q->n != 4) { ro_err(q, "ERR BITOP NOT must be called with a single source key."); return; }
    RV *o = rv_new(RD_STRING);
    for (uint32_t k = 3; k < q->n; k++) { RV *v = kv(q, q->a[k], RD_STRING); if (q->bad) { rv_free(o); return; } rs_str(v, &n); if (n > most) most = n; }
    rs_long(q, o, most);
    for (uint32_t k = 3; k < q->n; k++) {
        RV *v = kv(q, q->a[k], RD_STRING); const uint8_t *p = rs_str(v, &n);
        for (uint64_t z = 0; z < most; z++) { uint8_t x = z < n ? p[z] : 0; o->str.p[z] = op == 4 ? (uint8_t)~x : k == 3 ? x : op == 1 ? o->str.p[z] & x : op == 2 ? o->str.p[z] | x : o->str.p[z] ^ x; }
    }
    if (most) kp(q, q->db, q->a[2], o, INT64_MIN); else { rv_free(o); kd(q, q->a[2]); }
    ro_i(q, (int64_t)most);
}
static int rb_type(RQ *q, RA a, int *sign, int *w) { int64_t v; if (a.n < 2 || ((a.p[0] | 32) != 'i' && (a.p[0] | 32) != 'u') || !rx_int(a.p + 1, a.n - 1, &v) || v < 1 || v > ((a.p[0] | 32) == 'i' ? 64 : 63)) { ro_err(q, "ERR Invalid bitfield type. Use something like i16 u8. Note that u64 is not supported but i64 is."); return -1; } *sign = (a.p[0] | 32) == 'i'; *w = (int)v; return 0; }
static void rc_bitfield(RQ *q) {
    int ro = q->a[0].n > 8, over = 0, chg = 0; uint64_t nop = 0, most = 0;      /* over: 0 wrap, 1 sat, 2 fail */
    for (int pass = 0; pass < 2; pass++) {
        RV *v = NULL;
        if (pass) {
            v = kv(q, q->a[1], RD_STRING); if (q->bad) return;
            ro_a(q, nop); over = 0;
            if (most && (!v || v->str.n < most)) { if (!v) v = km(q, q->a[1], RD_STRING); rs_long(q, v, most); chg = 1; }      /* also when the change itself then fails */
        }
        for (uint32_t k = 2; k < q->n;) {
            RA c = q->a[k]; int get = ra_is(c, "get"), set = ra_is(c, "set"), inc = ra_is(c, "incrby"), sign, w; int64_t at, by = 0; uint64_t n;
            if (ra_is(c, "overflow") && k + 1 < q->n) { if (ra_is(q->a[k + 1], "wrap")) over = 0; else if (ra_is(q->a[k + 1], "sat")) over = 1; else if (ra_is(q->a[k + 1], "fail")) over = 2; else { ro_err(q, "ERR Invalid OVERFLOW type specified"); return; } k += 2; continue; }
            if ((!get && !set && !inc) || k + (get ? 2u : 3u) >= q->n) { ro_err(q, "%s", RE_SYN); return; }
            if (rb_type(q, q->a[k + 1], &sign, &w)) return;
            RA o = q->a[k + 2]; int mul = o.n && o.p[0] == '#'; if (mul) { o.p++; o.n--; }
            if (!rx_int(o.p, o.n, &at) || at < 0 || (mul && at > INT64_MAX / 64) || (uint64_t)(at = mul ? at * w : at) + (uint64_t)w > rq_most(q) * 8) { ro_err(q, "ERR bit offset is not an integer or out of range"); return; }
            if (!get && ra_int(q, q->a[k + 3], &by)) return;
            if (!get && ro) { ro_err(q, "ERR BITFIELD_RO only supports the GET subcommand"); return; }
            k += get ? 3 : 4;
            if (!pass) { nop++; if (!get && ((uint64_t)at + (uint64_t)w + 7) / 8 > most) most = ((uint64_t)at + (uint64_t)w + 7) / 8; continue; }
            const uint8_t *p = rs_str(v, &n); uint64_t u = 0;
            for (int z = 0; z < w; z++) { uint64_t b = (uint64_t)at + (uint64_t)z; u = u << 1 | (b / 8 < n ? (p[b / 8] >> (7 - (b & 7))) & 1 : 0); }
            int64_t old = sign && w < 64 && (u >> (w - 1) & 1) ? (int64_t)(u | ~0ull << w) : (int64_t)u, now = by; int fail = 0;
            if (get) { ro_i(q, old); continue; }
            __int128 want = inc ? (__int128)old + by : sign ? (__int128)by : by < 0 ? (__int128)(uint64_t)by : (__int128)by, lo = sign ? -((__int128)1 << (w - 1)) : 0, hi = sign ? ((__int128)1 << (w - 1)) - 1 : ((__int128)1 << w) - 1;
            if (want < lo || want > hi) { if (over == 1) want = want < lo ? lo : hi; else if (over == 2) fail = 1; }
            u = (uint64_t)want; if (w < 64) u &= (1ull << w) - 1;
            now = sign && w < 64 && (u >> (w - 1) & 1) ? (int64_t)(u | ~0ull << w) : (int64_t)u;
            if (fail) { ro_nil(q); continue; }
            chg = 1;
            for (int z = 0; z < w; z++) { uint64_t b = (uint64_t)at + (uint64_t)z; uint8_t m = (uint8_t)(128 >> (b & 7)); if (u >> (w - 1 - z) & 1) v->str.p[b / 8] |= m; else v->str.p[b / 8] = (uint8_t)(v->str.p[b / 8] & ~m); }
            ro_i(q, set ? old : now);
        }
    }
    if (chg) kt(q, q->a[1]);
}

/* ================================================================ 6. commands: keys */

static void rc_del(RQ *q) { int64_t n = 0; for (uint32_t k = 1; k < q->n; k++) n += kd(q, q->a[k]); ro_i(q, n); }
/* is it there? A hash may have lost its last field a moment ago: that is seen when it is read */
static RK *rk_real(RQ *q, RA a) { RK *k = rk_of(q, q->db, a); if (!k || k->type != RD_HASH) return k; return kv(q, a, 0) ? rk_of(q, q->db, a) : NULL; }
static void rc_exists(RQ *q) { int64_t n = 0; for (uint32_t k = 1; k < q->n; k++) n += rk_real(q, q->a[k]) != NULL; if (!q->bad) ro_i(q, n); }
static void rc_type(RQ *q) { RK *k = rk_real(q, q->a[1]); if (!q->bad) ro_s(q, k ? rd_word[k->type] : "none"); }
static void rc_dbsize(RQ *q) { ro_i(q, q->db->n); }
static void rc_keys(RQ *q) { uint64_t at = q->o->n, n = 0; for (uint32_t k = 0; k < q->db->n; k++) { RK *e = &q->db->k[k]; if (!rk_late(q, e) && ra_glob(q->a[1], e->k.p, e->k.n)) { ro_b(q, e->k.p, e->k.n); n++; } } ro_len(q, at, '*', n); }
static void rc_randomkey(RQ *q) { for (int z = 0; q->db->n && z < 100; z++) { RK *e = &q->db->k[rq_random() % q->db->n]; if (rk_late(q, e)) continue; ro_b(q, e->k.p, e->k.n); return; } ro_nil(q); }
static void rc_expire(RQ *q) {                                       /* EXPIRE, PEXPIRE, EXPIREAT, PEXPIREAT */
    int p = tolower(q->a[0].p[0]) == 'p', at = tolower(q->a[0].p[q->a[0].n - 1]) == 't', nx = 0, xx = 0, gt = 0, lt = 0; int64_t v;
    if (ra_int(q, q->a[2], &v)) return;
    for (uint32_t k = 3; k < q->n; k++) { if (ra_is(q->a[k], "nx")) nx = 1; else if (ra_is(q->a[k], "xx")) xx = 1; else if (ra_is(q->a[k], "gt")) gt = 1; else if (ra_is(q->a[k], "lt")) lt = 1; else { ro_err(q, "ERR Unsupported option %.*s", (int)(q->a[k].n < 40 ? q->a[k].n : 40), (const char *)q->a[k].p); return; } }
    if (nx && (xx || gt || lt)) { ro_err(q, "ERR NX and XX, GT or LT options at the same time are not compatible"); return; }
    if (gt && lt) { ro_err(q, "ERR GT and LT options at the same time are not compatible"); return; }
    if ((!p && (v > INT64_MAX / 1000 || v < INT64_MIN / 1000)) || (!at && (p ? v : v * 1000) > INT64_MAX - q->now)) { char w[16]; uint64_t z = 0; for (; z < q->a[0].n && z < 15; z++) w[z] = (char)tolower(q->a[0].p[z]); w[z] = 0; ro_err(q, "ERR invalid expire time in '%s' command", w); return; }
    if (!p) v *= 1000;
    if (!at) v += q->now;
    RK *k = rk_of(q, q->db, q->a[1]);
    if (!k) { ro_i(q, 0); return; }
    int has = k->exp != INT64_MIN;
    if ((nx && has) || (xx && !has) || (gt && (!has || v <= k->exp)) || (lt && has && v >= k->exp)) { ro_i(q, 0); return; }
    if (q->now && v <= q->now) kd(q, q->a[1]); else kx(q, k, v);
    ro_i(q, 1);
}
static void rc_ttl(RQ *q) {                                          /* TTL, PTTL, EXPIRETIME, PEXPIRETIME */
    int p = tolower(q->a[0].p[0]) == 'p', at = tolower(q->a[0].p[q->a[0].n - 1]) == 'e'; RK *k = rk_of(q, q->db, q->a[1]);
    if (!k || k->exp == INT64_MIN) { ro_i(q, k ? -1 : -2); return; }
    int64_t v = at ? k->exp : k->exp - q->now; ro_i(q, p ? v : (v + 500) / 1000);
}
static void rc_persist(RQ *q) { RK *k = rk_of(q, q->db, q->a[1]); if (!k || k->exp == INT64_MIN) { ro_i(q, 0); return; } kx(q, k, INT64_MIN); ro_i(q, 1); }
static RV *rv_copy(const RV *v) { WJBuf b = {0}; rv_json(v, &b); RV *o = rv_new(v->type); if (rv_read(o, b.p, b.n)) { rv_free(o); o = NULL; } free(b.p); return o; }
static void rc_rename(RQ *q) {
    int nx = q->a[0].n > 6; RK *k = rk_of(q, q->db, q->a[1]);
    if (!k) { ro_err(q, "%s", RE_KEY); return; }
    if (ra_same(q->a[1], q->a[2])) { if (nx) ro_i(q, 0); else ro_s(q, "OK"); return; }
    if (nx && rk_of(q, q->db, q->a[2])) { ro_i(q, 0); return; }
    if (!(k = rk_of(q, q->db, q->a[1])) || !rk_val(q, q->db, k)) return;
    RV *v = k->v; int64_t exp = k->exp; k->v = NULL;
    kd(q, q->a[1]); kp(q, q->db, q->a[2], v, exp);
    if (nx) ro_i(q, 1); else ro_s(q, "OK");
}
static int rq_dbno(RQ *q, RA a, int *no) { int64_t v; if (!rx_int(a.p, a.n, &v)) { ro_err(q, "%s", RE_INT); return -1; } if (v < 0 || v >= 1 << 20) { ro_err(q, "ERR DB index is out of range"); return -1; } *no = (int)v; return 0; }
/* the rights of who sent it on the keys of a database. The library itself is at work here with all rights (sys), so that is left out for the question */
static int rq_right(RQ *q, int no, uint32_t need) {                  /* no < 0: on all of the file */
    Vdb *d = q->st->d; char db[24], e[400] = ""; if (q->st->cv) return 0;
    const int own = q->st->inside, code = vt_code; snprintf(db, sizeof db, "db%d", no); d->sys -= own;
    const int rc = no < 0 ? rg_ask(d, q->c ? q->c->user : NULL, NULL, NULL, NULL, 0, need, NULL, e, sizeof e) : rg_keys(d, q->c ? q->c->user : NULL, db, need, e, sizeof e);
    d->sys += own; vt_code = code; if (!rc) return 0;
    ro_err(q, "NOPERM %s", e); q->bad = 1;
    return 1;
}
static RD *rq_other(RQ *q, int no) { if (rq_right(q, no, RG_SELECT | RG_INSERT | RG_UPDATE | RG_DELETE)) return NULL; int me = q->db->no; RD *d = rs_use(q->st, no); q->db = rs_db(q->st, me); if (!d) q->bad = 1; return d ? rs_db(q->st, no) : NULL; }
static void rc_move(RQ *q) {                                         /* MOVE key db, COPY key to [DB n] [REPLACE] */
    int copy = tolower(q->a[0].p[0]) == 'c', no = q->db->no, rep = 0; RA to = copy ? q->a[2] : q->a[1];
    if (!copy) { if (rq_dbno(q, q->a[2], &no)) return; }
    else for (uint32_t k = 3; k < q->n; k++) { if (ra_is(q->a[k], "replace")) rep = 1; else if (ra_is(q->a[k], "db") && k + 1 < q->n) { if (rq_dbno(q, q->a[++k], &no)) return; } else { ro_err(q, "%s", RE_SYN); return; } }
    if (no == q->db->no && (!copy || ra_same(q->a[1], to))) { ro_err(q, "ERR source and destination objects are the same"); return; }
    RD *d = rq_other(q, no); if (!d) return;
    RK *k = rk_of(q, q->db, q->a[1]);
    if (!k || (!rep && rk_of(q, d, to))) { ro_i(q, 0); return; }
    if (!(k = rk_of(q, q->db, q->a[1])) || !rk_val(q, q->db, k)) return;
    RV *v; int64_t exp = k->exp;
    if (copy) { v = rv_copy(k->v); if (!v) { ro_err(q, "ERR the value cannot be copied"); return; } } else { v = k->v; k->v = NULL; kd(q, q->a[1]); }
    kp(q, d, to, v, exp); ro_i(q, 1);
}
static void rq_wipe(RQ *q, RD *d) { if (d->n && !q->st->due) q->st->due = q->now + 1000; for (uint32_t k = d->n; k-- > 0;) rk_drop_at(q->st, d, k, 1); }
static void rc_flushdb(RQ *q) {
    if (q->n > 2 || (q->n == 2 && !ra_is(q->a[1], "sync") && !ra_is(q->a[1], "async"))) { ro_err(q, "%s", RE_SYN); return; }
    if (q->a[0].n == 7) rq_wipe(q, q->db);
    else {
        VdbKeys *s = q->st;
        int own = 0, *all = NULL; uint32_t n = 0;                    /* also those that nobody has used yet */
        if (!s->cv) {
            if (rs_open(s, &own)) { q->bad = 1; return; }
            all = (int *)edit_xmalloc(((size_t)s->d->was->ndb + 1) * sizeof *all);
            for (uint32_t k = 0; k < s->d->was->ndb; k++) { char *e; if (vr_db_in(s->d->was, &s->d->was->db[k], s->err, sizeof s->err)) { rs_no(s, VU_E_CORRUPT); free(all); rs_shut(s, own); q->bad = 1; return; } const char *nm = s->d->was->db[k].name; if (!strncmp(nm, "db", 2) && nm[2]) { long no = strtol(nm + 2, &e, 10); if (!*e && no >= 0 && no < 1 << 20) all[n++] = (int)no; } }
            rs_shut(s, own);
        }
        for (uint32_t k = 0; k < n; k++) if (!rq_other(q, all[k])) { free(all); return; }
        free(all);
        for (uint32_t k = 0; k < s->ndb; k++) rq_wipe(q, &s->db[k]);
        q->db = rs_db(s, q->db->no);
    }
    ro_s(q, "OK");
}
typedef struct { uint64_t at, count; RA pat; int has, type, bare; } RScan;
static int rq_cursor(RQ *q, RA a, uint64_t *at) {
    char t[24], *e = t;
    if (a.n && a.n <= 20 && a.p[0] >= '0' && a.p[0] <= '9') { memcpy(t, a.p, (size_t)a.n); t[a.n] = 0; errno = 0; *at = strtoull(t, &e, 10); if (!*e && !errno && e == t + a.n) return 0; }
    ro_err(q, "ERR invalid cursor"); return -1;
}
static int rq_scan(RQ *q, uint32_t k, RScan *c) {                    /* k: where the cursor stands */
    int64_t v;
    memset(c, 0, sizeof *c); c->count = 10; c->type = 0;
    if (rq_cursor(q, q->a[k], &c->at)) return -1;
    for (k++; k < q->n; k++) {
        if (ra_is(q->a[k], "novalues") && tolower(q->a[0].p[0]) == 'h') { c->bare = 1; continue; }
        if (k + 1 >= q->n) { ro_err(q, "%s", RE_SYN); return -1; }
        if (ra_is(q->a[k], "match")) { c->pat = q->a[++k]; c->has = 1; }
        else if (ra_is(q->a[k], "count")) { if (ra_int(q, q->a[++k], &v)) return -1; if (v < 1) { ro_err(q, "%s", RE_SYN); return -1; } c->count = (uint64_t)v; }
        else if (ra_is(q->a[k], "type") && q->a[0].n == 4) { k++; c->type = -1; for (int z = RD_STRING; z <= RD_STREAM; z++) if (ra_is(q->a[k], rd_word[z])) c->type = z; }
        else { ro_err(q, "%s", RE_SYN); return -1; }
    }
    return 0;
}
/* from the end down: what goes away is replaced by the last one, which has been given already. So nothing that stays is left out */
static void rc_scan(RQ *q) {
    RScan c; if (rq_scan(q, 1, &c)) return;
    uint64_t at = c.at && c.at < q->db->n ? c.at : q->db->n, to = at > c.count ? at - c.count : 0, n = 0; char t[24];
    snprintf(t, sizeof t, "%llu", VU_U(to)); ro_a(q, 2); ro_z(q, t); uint64_t head = q->o->n;
    while (at-- > to) { RK *e = &q->db->k[at]; if (rk_late(q, e) || (c.type && e->type != c.type) || (c.has && !ra_glob(c.pat, e->k.p, e->k.n))) continue; ro_b(q, e->k.p, e->k.n); n++; }
    ro_len(q, head, '*', n);
}
static void rq_scan_in(RQ *q, int type) {
    RScan c; char t[24]; uint64_t at0; if (rq_cursor(q, q->a[2], &at0)) return;
    RV *v = kv(q, q->a[1], type); if (q->bad) return;
    if (!v) { ro_a(q, 2); ro_z(q, "0"); ro_a(q, 0); return; }
    if (rq_scan(q, 2, &c)) return;
    uint64_t len = v ? v->n : 0; if (len <= 128) c.count = 128;
    uint64_t at = c.at && c.at < len ? c.at : len, to = at > c.count ? at - c.count : 0, n = 0;
    snprintf(t, sizeof t, "%llu", VU_U(to)); ro_a(q, 2); ro_z(q, t); uint64_t head = q->o->n;
    while (at-- > to) {
        RI *i = &v->it[at]; if (c.has && !ra_glob(c.pat, i->a.p, i->a.n)) continue;
        ro_b(q, i->a.p, i->a.n); n++;
        if (type == RD_HASH && !c.bare) { ro_b(q, i->b, i->bn); n++; }
        if (type == RD_ZSET) { WJBuf b = {0}; rx_dbl(i->s, &b); ro_b(q, b.p, b.n); free(b.p); n++; }
    }
    ro_len(q, head, '*', n);
}
static void rc_sscan(RQ *q) { rq_scan_in(q, RD_SET); }
static void rc_hscan(RQ *q) { rq_scan_in(q, RD_HASH); }
static void rc_zscan(RQ *q) { rq_scan_in(q, RD_ZSET); }
static void rc_object(RQ *q) {
    if (q->n == 2 && ra_is(q->a[1], "help")) { ro_a(q, 1); ro_s(q, "OBJECT ENCODING|REFCOUNT|IDLETIME key"); return; }
    if (q->n != 3) { ro_err(q, "ERR wrong number of arguments for 'object' command"); return; }
    RK *k = rk_of(q, q->db, q->a[2]); int64_t x;
    if (!k) { ro_nil(q); return; }
    if (ra_is(q->a[1], "refcount")) ro_i(q, 1);
    else if (ra_is(q->a[1], "idletime")) ro_i(q, 0);
    else if (ra_is(q->a[1], "encoding")) { RV *v = rk_val(q, q->db, k); if (!v) return; int small = v->n <= 128; ro_z(q, v->type == RD_STRING ? rx_int(v->str.p, v->str.n, &x) ? "int" : v->str.n <= 44 ? "embstr" : "raw" : v->type == RD_LIST ? (small ? "listpack" : "quicklist") : v->type == RD_STREAM ? "stream" : small ? "listpack" : v->type == RD_ZSET ? "skiplist" : "hashtable"); }
    else ro_err(q, "ERR unknown subcommand '%.*s'. Try OBJECT HELP.", (int)(q->a[1].n < 40 ? q->a[1].n : 40), (const char *)q->a[1].p);
}

/* ---- SORT */

typedef struct { const uint8_t *p; uint64_t n; double s; uint32_t at; } RSort;
static __thread int rt_alpha, rt_desc;
static int rt_two(const void *a, const void *b) { const RSort *x = (const RSort *)a, *y = (const RSort *)b; int c = rt_alpha ? rb_cmp(x->p, x->n, y->p, y->n) : (x->s > y->s) - (x->s < y->s); if (!c) return (x->at > y->at) - (x->at < y->at); return rt_desc ? -c : c; }
static int rq_by(RQ *q, RA pat, const RI *i, RA *o) {                /* weight_*->field. 0: nothing there. Values may be read meanwhile, none is dropped */
    const uint8_t *star = (const uint8_t *)memchr(pat.p, '*', (size_t)pat.n), *arrow = NULL; WJBuf b = {0}; int got = 0;
    if (pat.n == 1 && *pat.p == '#') { *o = (RA){i->a.p, i->a.n}; return 1; }
    if (!star) return 0;
    for (const uint8_t *p = star; p + 2 < pat.p + pat.n && !arrow; p++) if (p[0] == '-' && p[1] == '>') arrow = p;
    const uint8_t *end = arrow ? arrow : pat.p + pat.n;
    wjb_put(&b, pat.p, (uint64_t)(star - pat.p)); wjb_put(&b, i->a.p, i->a.n); wjb_put(&b, star + 1, (uint64_t)(end - star - 1));
    RK *k = rk_of(q, q->db, (RA){b.p, b.n}); RV *v = k && k->type == (arrow ? RD_HASH : RD_STRING) ? rk_val(q, q->db, k) : NULL;
    if (v && arrow) { int64_t f = rv_find(v, arrow + 2, (uint64_t)(pat.p + pat.n - arrow - 2)); if (f >= 0) { *o = (RA){v->it[f].b, v->it[f].bn}; got = 1; } }
    else if (v) { o->p = rs_str(v, &o->n); got = 1; }
    free(b.p);
    return got;
}
static void rc_sort(RQ *q) {
    int alpha = 0, desc = 0, lim = 0, noby = 0; int64_t off = 0, cnt = -1; RA by = {NULL, 0}, dst = {NULL, 0}; uint32_t ngets = 0; RA gets[16];
    for (uint32_t k = 2; k < q->n; k++) {
        RA a = q->a[k];
        if (ra_is(a, "asc")) desc = 0; else if (ra_is(a, "desc")) desc = 1; else if (ra_is(a, "alpha")) alpha = 1;
        else if (ra_is(a, "limit") && k + 2 < q->n) { if (ra_int(q, q->a[k + 1], &off) || ra_int(q, q->a[k + 2], &cnt)) return; k += 2; lim = 1; }
        else if (ra_is(a, "by") && k + 1 < q->n) { by = q->a[++k]; if (!memchr(by.p, '*', (size_t)by.n)) noby = 1; }
        else if (ra_is(a, "get") && k + 1 < q->n && ngets < 16) gets[ngets++] = q->a[++k];
        else if (ra_is(a, "store") && k + 1 < q->n && q->a[0].n == 4) dst = q->a[++k];
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    RV *v = kv(q, q->a[1], 0); if (q->bad) return;
    if (v && v->type != RD_LIST && v->type != RD_SET && v->type != RD_ZSET) { ro_err(q, "%s", RE_TYPE); return; }
    uint32_t n = v ? v->n : 0; RSort *s = (RSort *)edit_xcalloc(((size_t)n + 1) * sizeof *s);
    for (uint32_t k = 0; k < n && !q->bad; k++) {
        const RI *i = v->type == RD_ZSET ? &v->it[zo_all(v)[k]] : rv_at(v, k); RA w = {i->a.p, i->a.n}; s[k].at = k;
        if (noby) continue;
        if (by.p && !rq_by(q, by, i, &w)) w = (RA){(const uint8_t *)"", 0};
        s[k].p = w.p; s[k].n = w.n;
        if (!alpha && w.n && ra_num(w, &s[k].s)) ro_err(q, "ERR One or more scores can't be converted into double");
    }
    if (q->bad) { free(s); return; }
    rt_alpha = alpha; rt_desc = desc;
    if (!noby) qsort(s, n, sizeof *s, rt_two); else if (desc && v && v->type == RD_ZSET) for (uint32_t k = 0; k < n / 2; k++) { RSort t = s[k]; s[k] = s[n - 1 - k]; s[n - 1 - k] = t; }
    int64_t a = lim && off > 0 ? off : 0, b = lim && cnt >= 0 && cnt < (int64_t)n - a ? a + cnt : n; if (a > b) a = b;
    RV *o = dst.p ? rv_new(RD_LIST) : NULL;
    if (!o) ro_a(q, (uint64_t)(b - a) * (ngets ? ngets : 1));
    for (int64_t k = a; k < b && !q->bad; k++) {
        const RI *i = v->type == RD_ZSET ? &v->it[v->ord[s[k].at]] : rv_at(v, s[k].at);
        for (uint32_t g = 0; g < (ngets ? ngets : 1) && !q->bad; g++) { RA w = {i->a.p, i->a.n}; int got = ngets ? rq_by(q, gets[g], i, &w) : 1; if (o) rv_item(o, 0, got ? w.p : (const uint8_t *)"", got ? w.n : 0); else if (got) ro_b(q, w.p, w.n); else if (!q->bad) ro_nil(q); }
    }
    free(s);
    if (o && q->bad) rv_free(o); else if (o) { ro_i(q, o->n); kp(q, q->db, dst, o, INT64_MIN); }
}

/* ================================================================ 7. commands: hashes, lists, sets */

static void rc_hset(RQ *q) {
    int m = q->a[0].n == 5; int64_t add = 0;
    if (q->n % 2) { ro_err(q, "ERR wrong number of arguments for '%s' command", m ? "hmset" : "hset"); return; }
    RV *v = km(q, q->a[1], RD_HASH); if (!v) return;
    for (uint32_t k = 2; k < q->n; k += 2) { uint32_t was = v->n; const uint32_t i = rv_hset(v, q->a[k].p, q->a[k].n, q->a[k + 1].p, q->a[k + 1].n); if (v->it[i].s != 0) { v->it[i].s = 0; v->timed--; } add += v->n - was; }
    kt(q, q->a[1]); if (m) ro_s(q, "OK"); else ro_i(q, add);
}
static void rc_hsetnx(RQ *q) { RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return; if (v && rv_find(v, q->a[2].p, q->a[2].n) >= 0) { ro_i(q, 0); return; } v = km(q, q->a[1], RD_HASH); rv_hset(v, q->a[2].p, q->a[2].n, q->a[3].p, q->a[3].n); kt(q, q->a[1]); ro_i(q, 1); }
static void rc_hget(RQ *q) {                                         /* HGET, HMGET */
    int m = q->a[0].n == 5; RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    if (m) ro_a(q, q->n - 2);
    for (uint32_t k = 2; k < q->n; k++) { int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) ro_nil(q); else ro_b(q, v->it[i].b, v->it[i].bn); }
}
static void rc_hgetall(RQ *q) {                                      /* HGETALL, HKEYS, HVALS */
    char w = (char)tolower(q->a[0].p[1]); RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    uint32_t n = v ? v->n : 0; if (w == 'g') ro_m(q, n); else ro_a(q, n);
    for (uint32_t k = 0; k < n; k++) { if (w != 'v') ro_b(q, v->it[k].a.p, v->it[k].a.n); if (w != 'k') ro_b(q, v->it[k].b, v->it[k].bn); }
}
static void rq_count(RQ *q, int type) { RV *v = kv(q, q->a[1], type); if (!q->bad) ro_i(q, v ? v->n : 0); }
static void rc_hlen(RQ *q) { rq_count(q, RD_HASH); }
static void rc_llen(RQ *q) { rq_count(q, RD_LIST); }
static void rc_scard(RQ *q) { rq_count(q, RD_SET); }
static void rc_zcard(RQ *q) { rq_count(q, RD_ZSET); }
static void rc_hstrlen(RQ *q) { RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return; int64_t i = v ? rv_find(v, q->a[2].p, q->a[2].n) : -1; ro_i(q, i < 0 ? 0 : (int64_t)v->it[i].bn); }
static void rq_has(RQ *q, int type) { RV *v = kv(q, q->a[1], type); if (!q->bad) ro_i(q, v && rv_find(v, q->a[2].p, q->a[2].n) >= 0); }
static void rc_hexists(RQ *q) { rq_has(q, RD_HASH); }
static void rc_sismember(RQ *q) { rq_has(q, RD_SET); }
static void rq_rem(RQ *q, int type) {                                /* HDEL, SREM, ZREM */
    RV *v = kv(q, q->a[1], type); int64_t n = 0; if (q->bad) return;
    for (uint32_t k = 2; v && k < q->n; k++) { int64_t i = rv_find(v, q->a[k].p, q->a[k].n); if (i >= 0) { rv_del(v, (uint32_t)i); n++; } }
    if (n) kt(q, q->a[1]);
    ro_i(q, n);
}
static void rc_hdel(RQ *q) { rq_rem(q, RD_HASH); }
static void rc_srem(RQ *q) { rq_rem(q, RD_SET); }
static void rc_zrem(RQ *q) { rq_rem(q, RD_ZSET); }
static void rc_hincrby(RQ *q) {
    int64_t by, x = 0; if (ra_int(q, q->a[3], &by)) return;
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    int64_t i = v ? rv_find(v, q->a[2].p, q->a[2].n) : -1;
    if (i >= 0 && !rx_int(v->it[i].b, v->it[i].bn, &x)) { ro_err(q, "ERR hash value is not an integer"); return; }
    if (__builtin_add_overflow(x, by, &x)) { ro_err(q, "ERR increment or decrement would overflow"); return; }
    char t[24]; int n = snprintf(t, sizeof t, "%lld", (long long)x);
    v = km(q, q->a[1], RD_HASH); rv_hset(v, q->a[2].p, q->a[2].n, (const uint8_t *)t, (uint64_t)n); kt(q, q->a[1]); ro_i(q, x);
}
static void rc_hincrbyfloat(RQ *q) {
    long double x = 0, by; if (ra_big(q->a[3].p, q->a[3].n, &by)) { ro_err(q, "%s", RE_FLT); return; }
    RV *v = kv(q, q->a[1], RD_HASH); if (q->bad) return;
    int64_t i = v ? rv_find(v, q->a[2].p, q->a[2].n) : -1;
    if (i >= 0 && ra_big(v->it[i].b, v->it[i].bn, &x)) { ro_err(q, "ERR hash value is not a float"); return; }
    x += by; if (isnan(x) || isinf(x)) { ro_err(q, "ERR increment would produce NaN or Infinity"); return; }
    WJBuf b = {0}; rx_big(x, &b); v = km(q, q->a[1], RD_HASH); rv_hset(v, q->a[2].p, q->a[2].n, b.p, b.n); kt(q, q->a[1]); ro_b(q, b.p, b.n); free(b.p);
}
static void rq_some(RQ *q, int type) {                               /* SRANDMEMBER, HRANDFIELD, ZRANDMEMBER */
    int64_t c = 1; int with = 0, many = q->n > 2;
    if (many && ra_int(q, q->a[2], &c)) return;
    if (q->n > 3) { if (q->n > 4 || type == RD_SET || !ra_is(q->a[3], type == RD_HASH ? "withvalues" : "withscores")) { ro_err(q, "%s", RE_SYN); return; } with = 1; }
    if (c < INT64_MIN / 4 || c > INT64_MAX / 4 || (c < 0 && -c > 1 << 28)) { ro_err(q, "ERR value is out of range"); return; }
    RV *v = kv(q, q->a[1], type); if (q->bad) return;
    if (!many) { if (!v) ro_nil(q); else { RI *i = &v->it[rq_random() % v->n]; ro_b(q, i->a.p, i->a.n); } return; }
    uint64_t n = !v ? 0 : c < 0 ? (uint64_t)-c : (uint64_t)c < v->n ? (uint64_t)c : v->n; uint32_t *p = NULL; int pair = with && ro_3(q);
    if (c > 0 && n) { p = (uint32_t *)edit_xmalloc((size_t)v->n * 4); for (uint32_t k = 0; k < v->n; k++) p[k] = k; if (n < v->n) for (uint32_t k = 0; k < n; k++) { uint32_t z = k + (uint32_t)(rq_random() % (v->n - k)), t = p[k]; p[k] = p[z]; p[z] = t; } }
    ro_a(q, with && !pair ? 2 * n : n);
    for (uint64_t k = 0; k < n; k++) { RI *i = &v->it[p ? p[k] : rq_random() % v->n]; if (pair) ro_a(q, 2); ro_b(q, i->a.p, i->a.n); if (with) { if (type == RD_HASH) ro_b(q, i->b, i->bn); else ro_d(q, i->s); } }
    free(p);
}
static void rc_hrandfield(RQ *q) { rq_some(q, RD_HASH); }
static void rc_srandmember(RQ *q) { if (q->n > 3) ro_err(q, "%s", RE_SYN); else rq_some(q, RD_SET); }
static void rc_zrandmember(RQ *q) { rq_some(q, RD_ZSET); }
static void rc_hgetdel(RQ *q) {                                      /* HGETDEL key FIELDS n f.. */
    int64_t n; if (!ra_is(q->a[2], "fields") || ra_int(q, q->a[3], &n) || n < 1 || (uint64_t)n != q->n - 4) { ro_err(q, "ERR The `numfields` parameter must match the number of arguments"); return; }
    RV *v = kv(q, q->a[1], RD_HASH); int did = 0; if (q->bad) return;
    ro_a(q, (uint64_t)n);
    for (uint32_t k = 4; k < q->n; k++) { int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) { ro_nil(q); continue; } ro_b(q, v->it[i].b, v->it[i].bn); rv_del(v, (uint32_t)i); did = 1; }
    if (did) kt(q, q->a[1]);
}

static void rc_push(RQ *q) {                                         /* LPUSH, RPUSH, LPUSHX, RPUSHX */
    int left = tolower(q->a[0].p[0]) == 'l'; RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    if (!v) { if (q->a[0].n == 6) { ro_i(q, 0); return; } v = km(q, q->a[1], RD_LIST); }
    for (uint32_t k = 2; k < q->n; k++) rv_item(v, left, q->a[k].p, q->a[k].n);
    ro_i(q, v->n); kt(q, q->a[1]);
}
static void rq_pop(RQ *q, RV *v, int left, uint32_t n) { for (uint32_t k = 0; k < n; k++) { RI *i = rv_at(v, left ? k : v->n - 1 - k); ro_b(q, i->a.p, i->a.n); } if (n) rv_cut(v, left ? 0 : v->n - n, n); }
static void rc_pop(RQ *q) {
    int left = tolower(q->a[0].p[0]) == 'l'; int64_t n = 1;
    if (q->n > 3) { ro_err(q, "ERR wrong number of arguments for '%s' command", left ? "lpop" : "rpop"); return; }
    if (q->n == 3 && (!rx_int(q->a[2].p, q->a[2].n, &n) || n < 0)) { ro_err(q, "ERR value is out of range, must be positive"); return; }
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    if (!v) { if (q->n == 3) ro_none(q); else ro_nil(q); return; }
    if ((uint64_t)n > v->n) n = v->n;
    if (q->n == 3) ro_a(q, (uint64_t)n);
    rq_pop(q, v, left, (uint32_t)n); if (n) kt(q, q->a[1]);
}
static int rq_wait_ok(RQ *q, RA t) { int e = q->in_exec; q->in_exec = 1; int r = rq_wait(q, t); q->in_exec = e; return r > 0; }      /* the time is looked at before anything else */
static void rc_bpop(RQ *q) {                                         /* BLPOP, BRPOP key.. timeout */
    if (!rq_wait_ok(q, q->a[q->n - 1])) return;
    for (uint32_t k = 1; k + 1 < q->n; k++) { RV *v = kv(q, q->a[k], RD_LIST); if (q->bad) return; if (v) { ro_a(q, 2); ro_b(q, q->a[k].p, q->a[k].n); rq_pop(q, v, tolower(q->a[0].p[1]) == 'l', 1); kt(q, q->a[k]); return; } }
    if (rq_wait(q, q->a[q->n - 1]) > 0) ro_none(q);
}
static int ra_side(RQ *q, RA a) { if (ra_is(a, "left")) return 1; if (ra_is(a, "right")) return 0; ro_err(q, "%s", RE_SYN); return -1; }
static int rq_move(RQ *q, int from, int to) {                        /* 0: nothing to move */
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return 0;
    if (!v) return 0;
    kv(q, q->a[2], RD_LIST); if (q->bad) return 0;
    RI *i = rv_at(v, from ? 0 : v->n - 1); uint64_t n = i->a.n; uint8_t *p = rb_dup(i->a.p, n);
    rv_cut(v, from ? 0 : v->n - 1, 1);
    if (!ra_same(q->a[1], q->a[2])) kt(q, q->a[1]);
    v = km(q, q->a[2], RD_LIST); rv_item(v, to, p, n); kt(q, q->a[2]);
    ro_b(q, p, n); free(p);
    return 1;
}
static void rc_lmove(RQ *q) {                                        /* RPOPLPUSH, LMOVE, BRPOPLPUSH, BLMOVE */
    int b = tolower(q->a[0].p[0]) == 'b', old = q->a[0].n > 6, from = 0, to = 1;
    if (!old && ((from = ra_side(q, q->a[3])) < 0 || (to = ra_side(q, q->a[4])) < 0)) return;
    if (b && !rq_wait_ok(q, q->a[q->n - 1])) return;
    if (rq_move(q, from, to) || q->bad) return;
    if (!b || rq_wait(q, q->a[q->n - 1]) > 0) ro_nil(q);
}
static int rq_mpop(RQ *q, uint32_t *k, int64_t *nk, int64_t *count) {      /* numkeys key.. ; k: behind the keys */
    if (!rx_int(q->a[*k].p, q->a[*k].n, nk) || *nk < 1) { ro_err(q, "ERR numkeys should be greater than 0"); return -1; }
    if (*nk > (int64_t)q->n - *k - 2) { ro_err(q, "%s", RE_SYN); return -1; }
    *k += 1 + (uint32_t)*nk; *count = 1;
    if (*k + 1 < q->n) { if (*k + 3 != q->n || !ra_is(q->a[*k + 1], "count")) { ro_err(q, "%s", RE_SYN); return -1; } if (!rx_int(q->a[*k + 2].p, q->a[*k + 2].n, count) || *count < 1) { ro_err(q, "ERR count should be greater than 0"); return -1; } }
    return 0;
}
static void rc_lmpop(RQ *q) {                                        /* LMPOP, BLMPOP */
    int b = tolower(q->a[0].p[0]) == 'b', left; uint32_t k = 1 + (uint32_t)b, k0 = k + 1; int64_t nk, n;
    if ((b && !rq_wait_ok(q, q->a[1])) || rq_mpop(q, &k, &nk, &n) || (left = ra_side(q, q->a[k])) < 0) return;
    for (int64_t z = 0; z < nk; z++) { RA a = q->a[k0 + z]; RV *v = kv(q, a, RD_LIST); if (q->bad) return; if (!v) continue; uint32_t m = (uint64_t)n < v->n ? (uint32_t)n : v->n; ro_a(q, 2); ro_b(q, a.p, a.n); ro_a(q, m); rq_pop(q, v, left, m); kt(q, a); return; }
    if (!b || rq_wait(q, q->a[1]) > 0) ro_none(q);
}
static void rc_lrange(RQ *q) { int64_t a, b; if (ra_int(q, q->a[2], &a) || ra_int(q, q->a[3], &b)) return; RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return; if (!v || !rx_range(&a, &b, v->n)) { ro_a(q, 0); return; } ro_a(q, (uint64_t)(b - a + 1)); for (; a <= b; a++) { RI *i = rv_at(v, (uint32_t)a); ro_b(q, i->a.p, i->a.n); } }
static void rc_lindex(RQ *q) { int64_t a; RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return; if (!v) { ro_nil(q); return; } if (ra_int(q, q->a[2], &a)) return; if (v && a < 0) a += v->n; if (!v || a < 0 || a >= v->n) { ro_nil(q); return; } RI *i = rv_at(v, (uint32_t)a); ro_b(q, i->a.p, i->a.n); }
static void rc_lset(RQ *q) { int64_t a; RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return; if (!v) { ro_err(q, "%s", RE_KEY); return; } if (ra_int(q, q->a[2], &a)) return; if (a < 0) a += v->n; if (a < 0 || a >= v->n) { ro_err(q, "ERR index out of range"); return; } RI *i = rv_at(v, (uint32_t)a); free(i->a.p); i->a.p = rb_dup(q->a[3].p, q->a[3].n); i->a.n = (uint32_t)q->a[3].n; kt(q, q->a[1]); ro_s(q, "OK"); }
static int ri_is(const RI *i, RA a) { return i->a.n == a.n && !memcmp(i->a.p, a.p, (size_t)a.n); }
static void rc_linsert(RQ *q) {
    int after = ra_is(q->a[2], "after"); uint32_t at = 0;
    if (!after && !ra_is(q->a[2], "before")) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    if (!v) { ro_i(q, 0); return; }
    while (at < v->n && !ri_is(rv_at(v, at), q->a[3])) at++;
    if (at == v->n) { ro_i(q, -1); return; }
    at += (uint32_t)after; rv_item(v, 0, q->a[4].p, q->a[4].n);
    RI x = *rv_at(v, v->n - 1); memmove(rv_at(v, at) + 1, rv_at(v, at), (size_t)(v->n - 1 - at) * sizeof x); *rv_at(v, at) = x;
    ro_i(q, v->n); kt(q, q->a[1]);
}
static void rc_lrem(RQ *q) {
    int64_t c, n = 0; if (ra_int(q, q->a[2], &c)) return;
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    if (!v) { ro_i(q, 0); return; }
    uint64_t most = c < 0 ? 0 - (uint64_t)c : c ? (uint64_t)c : UINT64_MAX; uint32_t w = 0;      /* one pass: what stays moves together */
    if (c >= 0) { for (uint32_t k = 0; k < v->n; k++) { RI *i = rv_at(v, k); if (most && ri_is(i, q->a[3])) { free(i->a.p); most--; n++; } else *rv_at(v, w++) = *i; } v->n = w; }
    else { w = v->n; for (uint32_t k = v->n; k-- > 0;) { RI *i = rv_at(v, k); if (most && ri_is(i, q->a[3])) { free(i->a.p); most--; n++; } else *rv_at(v, --w) = *i; } v->from += w; v->n -= w; }
    if (!v->n) v->from = 0;
    if (n) kt(q, q->a[1]);
    ro_i(q, n);
}
static void rc_ltrim(RQ *q) {
    int64_t a, b; if (ra_int(q, q->a[2], &a) || ra_int(q, q->a[3], &b)) return;
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    if (v) { uint32_t n = v->n; if (!rx_range(&a, &b, n)) rv_cut(v, 0, n); else { if ((uint32_t)b + 1 < n) rv_cut(v, (uint32_t)b + 1, n - 1 - (uint32_t)b); if (a) rv_cut(v, 0, (uint32_t)a); } if (v->n != n) kt(q, q->a[1]); }
    ro_s(q, "OK");
}
static void rc_lpos(RQ *q) {
    int64_t rank = 1, count = -1, most = 0;
    for (uint32_t k = 3; k < q->n; k += 2) {
        if (k + 1 >= q->n) { ro_err(q, "%s", RE_SYN); return; }
        if (ra_is(q->a[k], "rank")) { if (ra_int(q, q->a[k + 1], &rank)) return; if (!rank) { ro_err(q, "ERR RANK can't be zero: use 1 to start from the first match, 2 from the second ... or use negative to start from the end of the list"); return; } if (rank == INT64_MIN) { ro_err(q, "ERR value is out of range, value must between -9223372036854775807 and 9223372036854775807"); return; } }
        else if (ra_is(q->a[k], "count")) { if (!rx_int(q->a[k + 1].p, q->a[k + 1].n, &count) || count < 0) { ro_err(q, "ERR COUNT can't be negative"); return; } }
        else if (ra_is(q->a[k], "maxlen")) { if (!rx_int(q->a[k + 1].p, q->a[k + 1].n, &most) || most < 0) { ro_err(q, "ERR MAXLEN can't be negative"); return; } }
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    RV *v = kv(q, q->a[1], RD_LIST); if (q->bad) return;
    uint64_t head = q->o->n, got = 0; int64_t skip = (rank < 0 ? -rank : rank) - 1; uint32_t n = v ? v->n : 0;
    for (uint32_t k = 0; k < n && (!most || k < most) && (count <= 0 || got < (uint64_t)count); k++) { uint32_t at = rank < 0 ? n - 1 - k : k; if (!ri_is(rv_at(v, at), q->a[2])) continue; if (skip) { skip--; continue; } ro_i(q, at); got++; if (count < 0) return; }
    if (count < 0) ro_nil(q); else ro_len(q, head, '*', got);
}

static void rc_sadd(RQ *q) { RV *v = km(q, q->a[1], RD_SET); int64_t n = 0; if (!v) return; for (uint32_t k = 2; k < q->n; k++) if (rv_find(v, q->a[k].p, q->a[k].n) < 0) { rv_add(v, q->a[k].p, q->a[k].n); n++; } if (n) kt(q, q->a[1]); ro_i(q, n); }
static void rc_smembers(RQ *q) { RV *v = kv(q, q->a[1], RD_SET); if (q->bad) return; ro_set(q, v ? v->n : 0); for (uint32_t k = 0; v && k < v->n; k++) ro_b(q, v->it[k].a.p, v->it[k].a.n); }
static void rc_smismember(RQ *q) { RV *v = kv(q, q->a[1], RD_SET); if (q->bad) return; ro_a(q, q->n - 2); for (uint32_t k = 2; k < q->n; k++) ro_i(q, v && rv_find(v, q->a[k].p, q->a[k].n) >= 0); }
static void rc_spop(RQ *q) {
    int64_t n = 1; if (q->n > 3) { ro_err(q, "%s", RE_SYN); return; }
    if (q->n == 3 && (!rx_int(q->a[2].p, q->a[2].n, &n) || n < 0)) { ro_err(q, "ERR value is out of range, must be positive"); return; }
    RV *v = kv(q, q->a[1], RD_SET); if (q->bad) return;
    if (!v) { if (q->n == 3) ro_set(q, 0); else ro_nil(q); return; }
    if ((uint64_t)n > v->n) n = v->n;
    if (q->n == 3) ro_set(q, (uint64_t)n);
    for (int64_t k = 0; k < n; k++) { uint32_t i = (uint32_t)(rq_random() % v->n); ro_b(q, v->it[i].a.p, v->it[i].a.n); rv_del(v, i); }
    if (n) kt(q, q->a[1]);
}
static void rc_smove(RQ *q) {
    RV *v = kv(q, q->a[1], RD_SET); if (q->bad) return;
    if (!v) { ro_i(q, 0); return; }
    kv(q, q->a[2], RD_SET); if (q->bad) return;
    int64_t i = rv_find(v, q->a[3].p, q->a[3].n);
    if (i < 0 || ra_same(q->a[1], q->a[2])) { ro_i(q, i >= 0); return; }
    rv_del(v, (uint32_t)i); kt(q, q->a[1]);
    v = km(q, q->a[2], RD_SET); if (rv_find(v, q->a[3].p, q->a[3].n) < 0) rv_add(v, q->a[3].p, q->a[3].n);
    kt(q, q->a[2]); ro_i(q, 1);
}
/* SINTER, SUNION, SDIFF, ZINTER, ZUNION, ZDIFF of the values in v (NULL: empty); w: weights; agg: 0 sum, 1 min, 2 max */
static double rx_agg(double a, double b, int agg) { double s = agg == 1 ? (a < b ? a : b) : agg == 2 ? (a > b ? a : b) : a + b; return isnan(s) ? 0 : s; }
static RV *rq_sets(RV *const *v, uint32_t n, char op, int type, const double *w, int agg, uint64_t most) {
    RV *o = rv_new(type); uint32_t first = 0;
    if (op == 'i') for (uint32_t k = 0; k < n; k++) { if (!v[k]) return o; if (v[k]->n < v[first]->n) first = k; }
#define RQ_W(z, s) (type != RD_ZSET ? 0 : (v[z]->type == RD_ZSET ? (s) : 1.0) * (w ? w[z] : 1.0))
    for (uint32_t z = op == 'u' ? 0 : first; z < (op == 'u' ? n : first + 1); z++) for (uint32_t k = 0; v[z] && k < v[z]->n; k++) {
        const RI *i = &v[z]->it[k]; double s = RQ_W(z, i->s); int ok = 1; if (isnan(s)) s = 0;
        if (op == 'u') { int64_t at = rv_find(o, i->a.p, i->a.n); if (at >= 0) { if (type == RD_ZSET) rv_score(o, (uint32_t)at, rx_agg(o->it[at].s, s, agg)); continue; } }
        else for (uint32_t y = 0; y < n && ok; y++) { if (y == z) continue; int64_t at = v[y] ? rv_find(v[y], i->a.p, i->a.n) : -1; if ((at >= 0) == (op == 'd')) ok = 0; else if (op == 'i' && type == RD_ZSET) s = rx_agg(s, RQ_W(y, v[y]->it[at].s), agg); }
        if (ok) rv_zadd(o, i->a.p, i->a.n, s);
        if (most && o->n >= most) return o;
    }
#undef RQ_W
    return o;
}
static RV **rq_vals(RQ *q, uint32_t from, uint32_t n, int zset) {    /* sets, and for zset sorted sets too */
    RV **v = (RV **)edit_xcalloc(((size_t)n + 1) * sizeof *v);
    for (uint32_t k = 0; k < n; k++) { v[k] = kv(q, q->a[from + k], zset ? 0 : RD_SET); if (!q->bad && v[k] && v[k]->type != RD_SET && !(zset && v[k]->type == RD_ZSET)) ro_err(q, "%s", RE_TYPE); if (q->bad) { free(v); return NULL; } }
    return v;
}
static void rc_sop(RQ *q) {                                          /* SINTER, SUNION, SDIFF and .. STORE */
    int st = tolower(q->a[0].p[q->a[0].n - 1]) == 'e'; char op = (char)tolower(q->a[0].p[1]); uint32_t from = st ? 2 : 1; RV **v = rq_vals(q, from, q->n - from, 0); if (!v) return;
    RV *o = rq_sets(v, q->n - from, op, RD_SET, NULL, 0, 0); free(v);
    if (st) { ro_i(q, o->n); kp(q, q->db, q->a[1], o, INT64_MIN); return; }
    ro_set(q, o->n); for (uint32_t k = 0; k < o->n; k++) ro_b(q, o->it[k].a.p, o->it[k].a.n);
    rv_free(o);
}
static void rc_intercard(RQ *q) {                                    /* SINTERCARD, ZINTERCARD numkeys key.. [LIMIT n] */
    int64_t n, lim = 0;
    if (tolower(q->a[0].p[0]) == 'z') { if (ra_int(q, q->a[1], &n)) return; if (n < 1) { ro_err(q, "ERR at least 1 input key is needed for 'zintercard' command"); return; } if (n > (int64_t)q->n - 2) { ro_err(q, "%s", RE_SYN); return; } }
    if (!rx_int(q->a[1].p, q->a[1].n, &n) || n < 1) { ro_err(q, "ERR numkeys should be greater than 0"); return; }
    if (n > (int64_t)q->n - 2) { ro_err(q, "ERR Number of keys can't be greater than number of args"); return; }
    if (n + 2 != q->n) { if (n + 4 != q->n || !ra_is(q->a[n + 2], "limit")) { ro_err(q, "%s", RE_SYN); return; } if (!rx_int(q->a[n + 3].p, q->a[n + 3].n, &lim) || lim < 0) { ro_err(q, "ERR LIMIT can't be negative"); return; } }
    int z = tolower(q->a[0].p[0]) == 'z'; RV **v = rq_vals(q, 2, (uint32_t)n, z); if (!v) return;
    RV *o = rq_sets(v, (uint32_t)n, 'i', RD_SET, NULL, 0, (uint64_t)lim); free(v); ro_i(q, o->n); rv_free(o);
}

/* ================================================================ 8. commands: sorted sets */

static void ro_ms(RQ *q, const RI *i, int with, int pair) { if (with && pair) ro_a(q, 2); ro_b(q, i->a.p, i->a.n); if (with) ro_d(q, i->s); }
static void rc_zadd(RQ *q) {
    int nx = 0, xx = 0, gt = 0, lt = 0, ch = 0, incr = 0; uint32_t k = 2; int64_t add = 0, chg = 0; double last = 0; int none = 0;
    for (; k < q->n; k++) { RA a = q->a[k]; if (ra_is(a, "nx")) nx = 1; else if (ra_is(a, "xx")) xx = 1; else if (ra_is(a, "gt")) gt = 1; else if (ra_is(a, "lt")) lt = 1; else if (ra_is(a, "ch")) ch = 1; else if (ra_is(a, "incr")) incr = 1; else break; }
    if (k >= q->n || (q->n - k) % 2) { ro_err(q, "%s", RE_SYN); return; }
    if (nx && xx) { ro_err(q, "ERR XX and NX options at the same time are not compatible"); return; }
    if ((gt && lt) || (nx && (gt || lt))) { ro_err(q, "ERR GT, LT, and/or NX options at the same time are not compatible"); return; }
    if (incr && q->n - k > 2) { ro_err(q, "ERR INCR option supports a single increment-element pair"); return; }
    uint32_t np = (q->n - k) / 2; double *s = (double *)edit_xmalloc((size_t)np * 8);
    for (uint32_t z = 0; z < np; z++) if (ra_num(q->a[k + 2 * z], &s[z])) { ro_err(q, "%s", RE_FLT); free(s); return; }
    RV *v = kv(q, q->a[1], RD_ZSET);
    if (!q->bad && !v && !xx) v = km(q, q->a[1], RD_ZSET);
    if (q->bad) { free(s); return; }
    if (!v) { if (incr) ro_nil(q); else ro_i(q, 0); free(s); return; }
    for (uint32_t z = 0; z < np; z++) {
        RA m = q->a[k + 2 * z + 1]; int64_t i = rv_find(v, m.p, m.n); double x = s[z]; none = 1;
        if (i < 0) { if (xx) continue; rv_zadd(v, m.p, m.n, x); add++; last = x; none = 0; continue; }
        if (nx) continue;
        double was = v->it[i].s;
        if (incr) { x += was; if (isnan(x)) { ro_err(q, "ERR resulting score is not a number (NaN)"); break; } }
        if ((gt && x <= was) || (lt && x >= was)) continue;
        if (x != was) { rv_score(v, (uint32_t)i, x); chg++; }
        last = x; none = 0;
    }
    free(s);
    if (add || chg || !v->n) kt(q, q->a[1]);
    if (q->bad) return;
    if (incr) { if (none) ro_nil(q); else ro_d(q, last); } else ro_i(q, ch ? add + chg : add);
}
static void rc_zincrby(RQ *q) {
    double by, x; if (ra_num(q->a[2], &by)) { ro_err(q, "%s", RE_FLT); return; }
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    int64_t i = v ? rv_find(v, q->a[3].p, q->a[3].n) : -1; x = by;
    if (i >= 0) { x += v->it[i].s; if (isnan(x)) { ro_err(q, "ERR resulting score is not a number (NaN)"); return; } rv_score(v, (uint32_t)i, x); }
    else { v = km(q, q->a[1], RD_ZSET); rv_zadd(v, q->a[3].p, q->a[3].n, x); }
    kt(q, q->a[1]); ro_d(q, x);
}
static void rc_zscore(RQ *q) {                                       /* ZSCORE, ZMSCORE */
    int m = q->a[0].n == 7; RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    if (m) ro_a(q, q->n - 2);
    for (uint32_t k = 2; k < q->n; k++) { int64_t i = v ? rv_find(v, q->a[k].p, q->a[k].n) : -1; if (i < 0) ro_nil(q); else ro_d(q, v->it[i].s); }
}
static void rc_zrank(RQ *q) {
    int rev = q->a[0].n == 8, with = 0;
    if (q->n > 4 || (q->n == 4 && !(with = ra_is(q->a[3], "withscore")))) { ro_err(q, "%s", RE_SYN); return; }
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    int64_t i = v ? rv_find(v, q->a[2].p, q->a[2].n) : -1;
    if (i < 0) { if (with) ro_none(q); else ro_nil(q); return; }
    zo_all(v); uint32_t at = zo_pos(v, v->n, v->it[i].s, v->it[i].a.p, v->it[i].a.n); if (rev) at = v->n - 1 - at;
    if (with) ro_a(q, 2);
    ro_i(q, at); if (with) ro_d(q, v->it[i].s);
}
typedef struct { double s; RA m; int open, inf; } RBound;            /* open: this one itself is not in it. inf: -1 before all, 1 after all */
static int rb_score(RQ *q, RA a, RBound *b) { b->open = a.n && a.p[0] == '('; if (b->open) { a.p++; a.n--; } if (!a.n) { b->s = 0; return 0; } if (ra_num(a, &b->s)) { ro_err(q, "ERR min or max is not a float"); return -1; } return 0; }
static int rb_lex(RQ *q, RA a, RBound *b) {
    memset(b, 0, sizeof *b);
    if (a.n == 1 && (*a.p == '-' || *a.p == '+')) { b->inf = *a.p == '-' ? -1 : 1; return 0; }
    if (!a.n || (*a.p != '(' && *a.p != '[')) { ro_err(q, "ERR min or max not valid string range item"); return -1; }
    b->open = *a.p == '('; b->m = (RA){a.p + 1, a.n - 1};
    return 0;
}
static uint32_t zo_bound(RV *v, const RBound *b, int lex, int upper) {      /* how many stand before the range begins, or (upper) before it has ended */
    uint32_t lo = 0, hi = v->n; const uint32_t *o = zo_all(v); int with = upper ? !b->open : b->open;
    if (lex && b->inf) return b->inf < 0 ? 0 : v->n;
    while (lo < hi) { uint32_t m = lo + (hi - lo) / 2; const RI *i = &v->it[o[m]]; int c = lex ? rb_cmp(i->a.p, i->a.n, b->m.p, b->m.n) : (i->s > b->s) - (i->s < b->s); if (c < 0 || (!c && with)) lo = m + 1; else hi = m; }
    return lo;
}
enum { RZ_RANK, RZ_SCORE, RZ_LEX };
static int zo_range(RQ *q, RV *v, int by, int rev, RA lo, RA hi, uint32_t *a, uint32_t *b) {      /* places a .. b in order. The bounds are looked at also when there is nothing */
    if (by == RZ_RANK) { int64_t x, y; if (ra_int(q, lo, &x) || ra_int(q, hi, &y)) return -1; *a = *b = 0; uint32_t n = v ? v->n : 0; if (rx_range(&x, &y, n)) { *a = (uint32_t)(rev ? n - 1 - y : x); *b = (uint32_t)(rev ? n - x : y + 1); } return 0; }
    RBound x, y; int (*f)(RQ *, RA, RBound *) = by == RZ_LEX ? rb_lex : rb_score;
    if (f(q, lo, &x) || f(q, hi, &y)) return -1;
    *a = v ? zo_bound(v, &x, by == RZ_LEX, 0) : 0; *b = v ? zo_bound(v, &y, by == RZ_LEX, 1) : 0; if (*a > *b) *a = *b;
    return 0;
}
static void rc_zcount(RQ *q) { uint32_t a, b; int lex = q->a[0].n == 9; RBound x; if (lex ? rb_lex(q, q->a[2], &x) || rb_lex(q, q->a[3], &x) : rb_score(q, q->a[2], &x) || rb_score(q, q->a[3], &x)) return; RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad || zo_range(q, v, lex ? RZ_LEX : RZ_SCORE, 0, q->a[2], q->a[3], &a, &b)) return; ro_i(q, b - a); }
/* ZRANGE, ZREVRANGE, ZRANGEBYSCORE, ZREVRANGEBYSCORE, ZRANGEBYLEX, ZREVRANGEBYLEX, ZRANGESTORE */
static void rc_zrange(RQ *q) {
    char w[24]; uint64_t z = 0; for (; z < q->a[0].n && z < 23; z++) w[z] = (char)tolower(q->a[0].p[z]);
    w[z] = 0;
    int st = !strcmp(w, "zrangestore"), rev = w[1] == 'r' && w[2] == 'e', by = strstr(w, "score") ? RZ_SCORE : strstr(w, "lex") ? RZ_LEX : RZ_RANK, plain = st || !strcmp(w, "zrange"), with = 0, lim = 0; uint32_t k0 = st ? 2 : 1; int64_t off = 0, cnt = -1;
    for (uint32_t k = k0 + 3; k < q->n; k++) {
        if (!st && ra_is(q->a[k], "withscores")) with = 1;
        else if (ra_is(q->a[k], "limit") && k + 2 < q->n) { if (ra_int(q, q->a[k + 1], &off) || ra_int(q, q->a[k + 2], &cnt)) return; k += 2; lim = 1; }
        else if (plain && ra_is(q->a[k], "rev")) rev = 1; else if (plain && ra_is(q->a[k], "byscore")) by = RZ_SCORE; else if (plain && ra_is(q->a[k], "bylex")) by = RZ_LEX;
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    if (lim && by == RZ_RANK) { ro_err(q, "ERR syntax error, LIMIT is only supported in combination with either BYSCORE or BYLEX"); return; }
    if (with && by == RZ_LEX) { if (plain) ro_err(q, "ERR syntax error, WITHSCORES not supported in combination with BYLEX"); else ro_err(q, "%s", RE_SYN); return; }
    uint32_t a = 0, b = 0; RA lo = q->a[k0 + 1], hi = q->a[k0 + 2]; if (rev && by != RZ_RANK) { RA t = lo; lo = hi; hi = t; }
    if (zo_range(q, NULL, by, rev, lo, hi, &a, &b)) return;
    RV *v = kv(q, q->a[k0], RD_ZSET); if (q->bad) return;
    zo_range(q, v, by, rev, lo, hi, &a, &b);
    if (lim) { uint32_t n = b - a, sk = off < 0 || off > n ? n : (uint32_t)off, m = n - sk; if (cnt >= 0 && cnt < m) m = (uint32_t)cnt; if (rev) { b -= sk; a = b - m; } else { a += sk; b = a + m; } }
    RV *o = st ? rv_new(RD_ZSET) : NULL;
    if (v) zo_all(v);
    if (!o) ro_a(q, (uint64_t)(b - a) * (with && !ro_3(q) ? 2 : 1));
    for (uint32_t k = 0; k < b - a; k++) { const RI *i = &v->it[v->ord[rev ? b - 1 - k : a + k]]; if (o) rv_zadd(o, i->a.p, i->a.n, i->s); else ro_ms(q, i, with, ro_3(q)); }
    if (o) { ro_i(q, o->n); kp(q, q->db, q->a[1], o, INT64_MIN); }
}
static void rq_zdel(RV *v, uint32_t a, uint32_t b) { while (b > a) rv_del(v, v->ord[--b]); }
static void rc_zremrange(RQ *q) {                                    /* ZREMRANGEBYRANK, .. BYSCORE, .. BYLEX */
    int by = q->a[0].n == 14 ? RZ_LEX : tolower(q->a[0].p[11]) == 'r' ? RZ_RANK : RZ_SCORE; uint32_t a, b;
    if (zo_range(q, NULL, by, 0, q->a[2], q->a[3], &a, &b)) return;
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad || zo_range(q, v, by, 0, q->a[2], q->a[3], &a, &b)) return;
    if (b > a) { zo_all(v); rq_zdel(v, a, b); kt(q, q->a[1]); }
    ro_i(q, b - a);
}
static void rq_zpop(RQ *q, RV *v, int max, uint32_t n, int pair) { zo_all(v); for (uint32_t k = 0; k < n; k++) { uint32_t i = v->ord[max ? v->n - 1 : 0]; ro_ms(q, &v->it[i], 1, pair); rv_del(v, i); } }
static void rc_zpop(RQ *q) {                                         /* ZPOPMIN, ZPOPMAX */
    int64_t n = 1; if (q->n > 3) { ro_err(q, "%s", RE_SYN); return; }
    if (q->n == 3 && (!rx_int(q->a[2].p, q->a[2].n, &n) || n < 0)) { ro_err(q, "ERR value is out of range, must be positive"); return; }
    RV *v = kv(q, q->a[1], RD_ZSET); if (q->bad) return;
    if (!v) { ro_a(q, 0); return; }
    if ((uint64_t)n > v->n) n = v->n;
    int pair = ro_3(q) && q->n == 3; ro_a(q, pair ? (uint64_t)n : 2 * (uint64_t)n);
    rq_zpop(q, v, tolower(q->a[0].p[5]) == 'a', (uint32_t)n, pair); if (n) kt(q, q->a[1]);
}
static void rc_bzpop(RQ *q) {
    if (!rq_wait_ok(q, q->a[q->n - 1])) return;
    for (uint32_t k = 1; k + 1 < q->n; k++) { RV *v = kv(q, q->a[k], RD_ZSET); if (q->bad) return; if (v) { ro_a(q, 3); ro_b(q, q->a[k].p, q->a[k].n); rq_zpop(q, v, tolower(q->a[0].p[6]) == 'a', 1, 0); kt(q, q->a[k]); return; } }
    if (rq_wait(q, q->a[q->n - 1]) > 0) ro_none(q);
}
static void rc_zmpop(RQ *q) {                                        /* ZMPOP, BZMPOP */
    int b = tolower(q->a[0].p[0]) == 'b'; uint32_t k = 1 + (uint32_t)b, k0 = k + 1; int64_t nk, n;
    if ((b && !rq_wait_ok(q, q->a[1])) || rq_mpop(q, &k, &nk, &n)) return;
    int max = ra_is(q->a[k], "max"); if (!max && !ra_is(q->a[k], "min")) { ro_err(q, "%s", RE_SYN); return; }
    for (int64_t z = 0; z < nk; z++) { RA a = q->a[k0 + z]; RV *v = kv(q, a, RD_ZSET); if (q->bad) return; if (!v) continue; uint32_t m = (uint64_t)n < v->n ? (uint32_t)n : v->n; ro_a(q, 2); ro_b(q, a.p, a.n); ro_a(q, m); rq_zpop(q, v, max, m, 1); kt(q, a); return; }
    if (!b || rq_wait(q, q->a[1]) > 0) ro_none(q);
}
static void rc_zop(RQ *q) {                                          /* ZUNION, ZINTER, ZDIFF and .. STORE */
    int st = tolower(q->a[0].p[q->a[0].n - 1]) == 'e', with = 0, agg = 0; char op = (char)tolower(q->a[0].p[1]); uint32_t k = st ? 2 : 1; int64_t n; double *w = NULL;
    if (ra_int(q, q->a[k], &n)) return;
    if (n < 1) { ro_err(q, "ERR at least 1 input key is needed for '%s' command", q->cmd); return; }
    if (n > (int64_t)q->n - k - 1) { ro_err(q, "%s", RE_SYN); return; }
    uint32_t from = k + 1; k = from + (uint32_t)n;
    w = (double *)edit_xmalloc((size_t)n * 8); for (int64_t z = 0; z < n; z++) w[z] = 1;
    for (; k < q->n && !q->bad; k++) {
        if (op != 'd' && ra_is(q->a[k], "weights") && k + n < q->n) { for (int64_t z = 0; z < n; z++) if (ra_num(q->a[++k], &w[z])) { ro_err(q, "ERR weight value is not a float"); break; } }
        else if (op != 'd' && ra_is(q->a[k], "aggregate") && k + 1 < q->n) { k++; if (ra_is(q->a[k], "sum")) agg = 0; else if (ra_is(q->a[k], "min")) agg = 1; else if (ra_is(q->a[k], "max")) agg = 2; else ro_err(q, "%s", RE_SYN); }
        else if (!st && ra_is(q->a[k], "withscores")) with = 1;
        else ro_err(q, "%s", RE_SYN);
    }
    RV **v = q->bad ? NULL : rq_vals(q, from, (uint32_t)n, 1);
    if (!v) { free(w); return; }
    RV *o = rq_sets(v, (uint32_t)n, op, RD_ZSET, w, agg, 0); free(v); free(w);
    if (st) { ro_i(q, o->n); kp(q, q->db, q->a[1], o, INT64_MIN); return; }
    zo_all(o); ro_a(q, (uint64_t)o->n * (with && !ro_3(q) ? 2 : 1));
    for (uint32_t z = 0; z < o->n; z++) ro_ms(q, &o->it[o->ord[z]], with, ro_3(q));
    rv_free(o);
}

/* ================================================================ 9. commands: streams */

static const char RE_ID[] = "ERR Invalid stream ID specified as stream command argument";
static int rq_id(RQ *q, RA a, uint64_t dflt, RId *o) { if (a.n == 1 && *a.p == '-') { *o = ri_zero; return 0; } if (a.n == 1 && *a.p == '+') { *o = ri_most; return 0; } if (ri_read(a.p, a.n, dflt, o)) { ro_err(q, "%s", RE_ID); return -1; } return 0; }
static void ro_id(RQ *q, RId i) { char t[48]; ri_text(i, t); ro_z(q, t); }
static void ro_x(RQ *q, const RX *i) { uint64_t n = 0; ro_a(q, 2); ro_id(q, i->id); for (uint64_t at = 0; at < i->bn; at += 8 + box_g64(i->b + at)) n++; ro_a(q, n); for (uint64_t at = 0; at < i->bn;) { uint64_t m = box_g64(i->b + at); ro_b(q, i->b + at + 8, m); at += 8 + m; } }
static RId rs_first(const RStr *x) { return x->n ? x->x[x->from].id : ri_zero; }
static int64_t rs_seen(const RStr *x, RId id) {                      /* how many entries there ever were up to this one, -1: cannot be told */
    if (!x->added) return 0;
    int c = ri_cmp(id, x->last);
    if (!x->n && c < 1) return (int64_t)x->added;
    if (c == 0) return (int64_t)x->added;
    if (c > 0) return -1;
    if (!ri_cmp(x->gone, ri_zero) || ri_cmp(x->gone, rs_first(x)) < 0) { int f = ri_cmp(id, rs_first(x)); if (f < 0) return (int64_t)(x->added - x->n); if (!f) return (int64_t)(x->added - x->n + 1); }
    return -1;
}
static int rs_holes(const RStr *x, RId from) { return x->n && ri_cmp(x->gone, ri_zero) && ri_cmp(rs_first(x), x->gone) <= 0 && ri_cmp(from, x->gone) <= 0; }
typedef struct { int by; uint64_t len; RId id; } RTrim;              /* by: 0 none, 1 MAXLEN, 2 MINID */
static int rq_trim(RQ *q, uint32_t *k, RTrim *t) {                   /* at MAXLEN or MINID */
    int64_t v; int by = ra_is(q->a[*k], "maxlen") ? 1 : 2, about = 0;
    if (t->by) { ro_err(q, "ERR syntax error, MAXLEN and MINID options at the same time are not compatible"); return -1; }
    if (++*k < q->n && (ra_is(q->a[*k], "=") || ra_is(q->a[*k], "~"))) { about = *q->a[*k].p == '~'; ++*k; }
    if (*k >= q->n) { ro_err(q, "%s", RE_SYN); return -1; }
    if (by == 1) { if (ra_int(q, q->a[*k], &v)) return -1; if (v < 0) { ro_err(q, "ERR The MAXLEN argument must be >= 0."); return -1; } t->len = (uint64_t)v; } else if (rq_id(q, q->a[*k], 0, &t->id)) return -1;
    t->by = by;
    if (*k + 2 < q->n && ra_is(q->a[*k + 1], "limit")) { if (!about && !q->st->cv) { ro_err(q, "ERR syntax error, LIMIT cannot be used without the special ~ option"); return -1; } *k += 2; if (ra_int(q, q->a[*k], &v)) return -1; if (v < 0) { ro_err(q, "ERR The LIMIT argument must be >= 0."); return -1; } }
    return 0;
}
static uint64_t rs_trim(RStr *x, const RTrim *t) { uint64_t n = t->by == 1 ? (x->n > t->len ? x->n - t->len : 0) : t->by ? rs_low(x, t->id) : 0; RId g = x->gone; rs_cut(x, 0, n); x->gone = g; return n; }      /* cutting off the front leaves no hole */
static void rc_xadd(RQ *q) {
    RTrim t = {0, 0, {0, 0}}; int make = 1, way = 0; uint32_t k = 2; RId id = ri_zero;      /* way: 1 for *, 2 for ms-* */
    for (; k < q->n; k++) { if (ra_is(q->a[k], "nomkstream")) make = 0; else if (ra_is(q->a[k], "maxlen") || ra_is(q->a[k], "minid")) { if (rq_trim(q, &k, &t)) return; } else if (!ra_is(q->a[k], "keepref")) break; }
    if (k < q->n && !(q->a[k].n == 1 && *q->a[k].p == '*') && ri_read(q->a[k].p, q->a[k].n, 0, &id) < 0) { ro_err(q, "%s", RE_ID); return; }
    if (k >= q->n || q->n - k < 3 || (q->n - k) % 2 == 0) { ro_err(q, "ERR wrong number of arguments for 'xadd' command"); return; }
    RA a = q->a[k];
    if (a.n == 1 && *a.p == '*') way = 1; else { int r = ri_read(a.p, a.n, 0, &id); if (r < 0) { ro_err(q, "%s", RE_ID); return; } way = r; }
    if (!way && !id.ms && !id.no) { ro_err(q, "ERR The ID specified in XADD must be greater than 0-0"); return; }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    if (!v && !make) { ro_nil(q); return; }
    RId last = v ? v->x->last : ri_zero;
    if (way == 1) { id.ms = (uint64_t)q->now; id.no = 0; if (ri_cmp(id, last) <= 0) id = ri_next(last); }
    else if (way == 2) { if (id.ms == last.ms) id.no = last.no + 1; if (!id.ms && !id.no) id.no = 1; }
    if (ri_cmp(id, last) <= 0) { ro_err(q, "ERR The ID specified in XADD is equal or smaller than the target stream top item"); return; }
    if (!v) v = km(q, q->a[1], RD_STREAM);
    RX *i = rs_push(v->x, id); WJBuf b = {0};
    for (k++; k < q->n; k++) { bs_p64(&b, q->a[k].n); wjb_put(&b, q->a[k].p, q->a[k].n); }
    i->b = b.p; i->bn = b.n; v->x->last = id; v->x->added++;
    rs_trim(v->x, &t); kt(q, q->a[1]); ro_id(q, id);
}
static void rc_xlen(RQ *q) { RV *v = kv(q, q->a[1], RD_STREAM); if (!q->bad) ro_i(q, v ? (int64_t)v->x->n : 0); }
static void rc_xtrim(RQ *q) { RTrim t = {0, 0, {0, 0}}; uint32_t k = 2; if (!ra_is(q->a[2], "maxlen") && !ra_is(q->a[2], "minid")) { ro_err(q, "%s", RE_SYN); return; } if (rq_trim(q, &k, &t)) return; if (k + 1 != q->n) { ro_err(q, "%s", RE_SYN); return; } RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return; uint64_t n = v ? rs_trim(v->x, &t) : 0; if (n) kt(q, q->a[1]); ro_i(q, (int64_t)n); }
static void rc_xdel(RQ *q) {
    RId id; int64_t n = 0; RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    for (uint32_t k = 2; v && k < q->n; k++) if (ri_read(q->a[k].p, q->a[k].n, 0, &id)) { ro_err(q, "%s", RE_ID); return; }
    for (uint32_t k = 2; v && k < q->n; k++) { ri_read(q->a[k].p, q->a[k].n, 0, &id); uint64_t at = rs_low(v->x, id); if (at < v->x->n && !ri_cmp(v->x->x[v->x->from + at].id, id)) { rs_cut(v->x, at, 1); n++; } }
    if (n) kt(q, q->a[1]);
    ro_i(q, n);
}
static int rq_xrange(RQ *q, RA lo, RA hi, RId *a, RId *b) {          /* with ( for an open end */
    int ol = lo.n > 1 && *lo.p == '(', oh = hi.n > 1 && *hi.p == '(';
    if (ol) { lo.p++; lo.n--; }
    if (oh) { hi.p++; hi.n--; }
    if (rq_id(q, lo, 0, a) || rq_id(q, hi, UINT64_MAX, b)) return -1;
    if (ol) { if (!ri_cmp(*a, ri_most)) { ro_err(q, "ERR invalid start ID for the interval"); return -1; } *a = ri_next(*a); }
    if (oh) { if (!ri_cmp(*b, ri_zero)) { ro_err(q, "ERR invalid end ID for the interval"); return -1; } *b = ri_prev(*b); }
    return 0;
}
static uint64_t rs_upto(const RStr *x, RId b) { return !ri_cmp(b, ri_most) ? x->n : rs_low(x, ri_next(b)); }
static void rc_xrange(RQ *q) {                                       /* XRANGE, XREVRANGE */
    int rev = q->a[0].n == 9; RId a, b; int64_t c = -1;
    if (rq_xrange(q, q->a[rev ? 3 : 2], q->a[rev ? 2 : 3], &a, &b)) return;
    if (q->n != 4) { if (q->n != 6 || !ra_is(q->a[4], "count")) { ro_err(q, "%s", RE_SYN); return; } if (ra_int(q, q->a[5], &c)) return; if (c < 0) c = 0; }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    if (!c) { if (v) ro_none(q); else ro_a(q, 0); return; }
    uint64_t i = v ? rs_low(v->x, a) : 0, j = v ? rs_upto(v->x, b) : 0, n = j > i ? j - i : 0; if (c > 0 && (uint64_t)c < n) n = (uint64_t)c;
    ro_a(q, n); for (uint64_t k = 0; k < n; k++) ro_x(q, &v->x->x[v->x->from + (rev ? j - 1 - k : i + k)]);
}
/* XREAD [COUNT n] [BLOCK ms] STREAMS key.. id..; XREADGROUP GROUP g c [..] [NOACK] */
static void rc_xread(RQ *q) {
    int grp = q->a[0].n > 5, noack = 0, block = 0; int64_t count = 0, ms = 0; RA g = {NULL, 0}, c = {NULL, 0}; uint32_t k = 1; VdbKeyConn *me = q->c;
    for (; k < q->n && !ra_is(q->a[k], "streams"); k++) {
        if (ra_is(q->a[k], "count") && k + 1 < q->n) { if (ra_int(q, q->a[++k], &count)) return; if (count < 0) count = 0; }
        else if (ra_is(q->a[k], "block") && k + 1 < q->n) { k++; if (!rx_int(q->a[k].p, q->a[k].n, &ms)) { ro_err(q, "ERR timeout is not an integer or out of range"); return; } if (ms < 0) { ro_err(q, "ERR timeout is negative"); return; } block = 1; }
        else if (grp && ra_is(q->a[k], "group") && k + 2 < q->n) { g = q->a[k + 1]; c = q->a[k + 2]; k += 2; }
        else if (grp && ra_is(q->a[k], "noack")) noack = 1;
        else { ro_err(q, "%s", RE_SYN); return; }
    }
    if (++k > q->n) { ro_err(q, "%s", RE_SYN); return; }
    if (k == q->n || (q->n - k) % 2) { ro_err(q, "ERR Unbalanced '%s' list of streams: for each stream key an ID%s must be specified.", grp ? "xreadgroup" : "xread", grp ? " or '>'" : ", '+', or '$'"); return; }
    if (grp && !g.p) { ro_err(q, "ERR Missing GROUP option for XREADGROUP"); return; }
    uint32_t n = (q->n - k) / 2, got = 0; RId *id = (RId *)edit_xcalloc((size_t)n * sizeof *id); uint8_t *way = (uint8_t *)edit_xcalloc(n);      /* way: 1 for >, 2 for + */
    int again = me && me->again && me->nxid == n;                     /* $ stays what it was when the waiting began */
    for (uint32_t z = 0; z < n && !q->bad; z++) {
        RA a = q->a[k + n + z]; RV *v = kv(q, q->a[k + z], RD_STREAM); if (q->bad) break;
        if (grp && (!v || !rs_group(v->x, g.p, g.n))) { ro_err(q, "NOGROUP No such key '%.*s' or consumer group '%.*s' in XREADGROUP with GROUP option", (int)(q->a[k + z].n < 100 ? q->a[k + z].n : 100), (const char *)q->a[k + z].p, (int)(g.n < 100 ? g.n : 100), (const char *)g.p); break; }
        if (a.n == 1 && *a.p == '$') { if (grp) { ro_err(q, "ERR The $ ID is meaningless in the context of XREADGROUP: you want to read the history of this consumer by specifying a proper ID, or use the > ID to get new messages. The $ ID would just return an empty result set."); break; } id[z] = v ? v->x->last : ri_zero; }
        else if (a.n == 1 && *a.p == '+' && !grp) { way[z] = 2; id[z] = v ? v->x->last : ri_zero; }
        else if (a.n == 1 && *a.p == '>') { if (!grp) { ro_err(q, "ERR The > ID can be specified only when calling XREADGROUP using the GROUP <group> <consumer> option."); break; } way[z] = 1; }
        else if (ri_read(a.p, a.n, 0, &id[z])) ro_err(q, "%s", RE_ID);
    }
    if (q->bad) { free(id); free(way); return; }
    if (again) { memcpy(id, me->xid, (size_t)n * sizeof *id); for (uint32_t z = 0; z < n; z++) if (way[z] == 2) way[z] = 0; }
    uint64_t head = q->o->n;
    for (uint32_t z = 0; z < n && !q->bad; z++) {
        RA key = q->a[k + z]; RV *v = kv(q, key, RD_STREAM); RStr *x; if (!v) continue;
        x = v->x; RGrp *G = grp ? rs_group(x, g.p, g.n) : NULL; int64_t C = -1;
        if (G) { uint32_t was = G->nc; C = rg_cons(G, c.p, c.n, q->now, 1); if (G->c[C].seen != q->now || G->nc != was) { G->c[C].seen = q->now; kt(q, key); } }
        if (G && way[z] != 1) {                                      /* what this one has got and not confirmed */
            if (!ro_3(q)) ro_a(q, 2);
            ro_b(q, key.p, key.n); uint64_t h2 = q->o->n, m = 0; got++;
            for (uint64_t p = !ri_cmp(id[z], ri_most) ? G->np : rg_low(G, ri_next(id[z])); p < G->np && (!count || m < (uint64_t)count); p++) {
                if (G->p[p].c != (uint32_t)C) continue;
                uint64_t at = rs_low(x, G->p[p].id); m++;
                if (at < x->n && !ri_cmp(x->x[x->from + at].id, G->p[p].id)) ro_x(q, &x->x[x->from + at]); else { ro_a(q, 2); ro_id(q, G->p[p].id); ro_none(q); }
            }
            ro_len(q, h2, '*', m);
            continue;
        }
        RId from = G ? G->last : id[z]; uint64_t at = way[z] == 2 ? (x->n ? x->n - 1 : 0) : !ri_cmp(from, ri_most) ? x->n : rs_low(x, ri_next(from)), m = x->n - at;
        if (count && m > (uint64_t)count) m = (uint64_t)count;
        if (!m) continue;
        got++; if (!ro_3(q)) ro_a(q, 2);
        ro_b(q, key.p, key.n); ro_a(q, m);
        for (uint64_t p = 0; p < m; p++) {
            const RX *i = &x->x[x->from + at + p]; ro_x(q, i);
            if (!G) continue;
            if (G->read >= 0 && ri_cmp(G->last, rs_first(x)) >= 0 && !rs_holes(x, G->last)) G->read++; else if (x->added) G->read = rs_seen(x, i->id);
            G->last = i->id;
            if (!noack) { RPend *e = rg_pend(G, i->id, 1); e->c = (uint32_t)C; e->t = q->now; e->times = 1; }
        }
        if (G) { G->c[C].active = q->now; kt(q, key); }
    }
    free(way);
    if (got) { if (ro_3(q)) ro_len(q, head, '%', got); else ro_len(q, head, '*', got); free(id); return; }
    if (block && !q->in_exec && !q->late) { q->wait = 1; q->ms = ms; if (me) { free(me->xid); me->xid = id; me->nxid = n; id = NULL; } }
    else ro_none(q);
    free(id);
}
static void rq_nogroup(RQ *q, RA k, RA g) { ro_err(q, "NOGROUP No such consumer group '%.*s' for key name '%.*s'", (int)(g.n < 100 ? g.n : 100), (const char *)g.p, (int)(k.n < 100 ? k.n : 100), (const char *)k.p); }
static void rq_sub(RQ *q, const char *of) { char w[24]; uint64_t z = 0; for (; z < q->a[1].n && z < 23; z++) w[z] = (char)tolower(q->a[1].p[z]); w[z] = 0; ro_err(q, "ERR wrong number of arguments for '%s|%s' command", of, w); }
static void rc_xgroup(RQ *q) {
    RA w = q->a[1]; int cr = ra_is(w, "create"), se = ra_is(w, "setid"), de = ra_is(w, "destroy"), cc = ra_is(w, "createconsumer"), dc = ra_is(w, "delconsumer"), mk = 0; int64_t read = -1;
    if (ra_is(w, "help")) { ro_a(q, 1); ro_s(q, "XGROUP CREATE|SETID|DESTROY|CREATECONSUMER|DELCONSUMER"); return; }
    if ((cr || se || de || cc || dc) && (q->n < (de ? 4u : 5u) || (de && q->n != 4) || ((cc || dc) && q->n != 5))) { rq_sub(q, "xgroup"); return; }
    if (!cr && !se && !de && !cc && !dc) { ro_err(q, "ERR unknown subcommand '%.*s'. Try XGROUP HELP.", (int)(w.n < 40 ? w.n : 40), (const char *)w.p); return; }
    for (uint32_t k = 5; k < q->n; k++) { if (cr && ra_is(q->a[k], "mkstream")) mk = 1; else if (ra_is(q->a[k], "entriesread") && k + 1 < q->n) { if (ra_int(q, q->a[++k], &read)) return; if (read < -1) { ro_err(q, "ERR value for ENTRIESREAD must be positive or -1"); return; } } else { ro_err(q, "%s", RE_SYN); return; } }
    RV *v = kv(q, q->a[2], RD_STREAM); if (q->bad) return;
    if (!v && !mk) { ro_err(q, "ERR The XGROUP subcommand requires the key to exist. Note that for CREATE you may want to use the MKSTREAM option to create an empty stream automatically."); return; }
    RGrp *g = v ? rs_group(v->x, q->a[3].p, q->a[3].n) : NULL; RId id = ri_zero;
    if (cr || se) { RA a = q->a[4]; if (a.n == 1 && *a.p == '$') id = v ? v->x->last : ri_zero; else if (rq_id(q, a, 0, &id)) return; }
    if (cr) {
        if (g) { ro_err(q, "BUSYGROUP Consumer Group name already exists"); return; }
        if (!v) v = km(q, q->a[2], RD_STREAM);
        g = rs_group_new(v->x, q->a[3].p, q->a[3].n); g->last = id; g->read = read; kt(q, q->a[2]); ro_s(q, "OK"); return;
    }
    if (!g && !de) { rq_nogroup(q, q->a[2], q->a[3]); return; }
    if (se) { g->last = id; g->read = read; kt(q, q->a[2]); ro_s(q, "OK"); return; }
    if (de) { if (g) { RStr *x = v->x; for (uint32_t c = 0; c < g->nc; c++) free(g->c[c].name); free(g->c); free(g->p); free(g->name); memmove(g, g + 1, (size_t)(x->g + x->ng - g - 1) * sizeof *g); x->ng--; kt(q, q->a[2]); } ro_i(q, g != NULL); return; }
    int64_t c = rg_cons(g, q->a[4].p, q->a[4].n, q->now, 0);
    if (cc) { if (c < 0) { rg_cons(g, q->a[4].p, q->a[4].n, q->now, 1); kt(q, q->a[2]); } ro_i(q, c < 0); return; }
    if (c < 0) { ro_i(q, 0); return; }
    uint64_t left = 0, was = g->np;
    for (uint64_t p = 0; p < g->np; p++) { if (g->p[p].c == (uint32_t)c) continue; g->p[left] = g->p[p]; if (g->p[left].c > (uint32_t)c) g->p[left].c--; left++; }
    g->np = left; free(g->c[c].name); memmove(g->c + c, g->c + c + 1, (size_t)(g->nc - 1 - (uint32_t)c) * sizeof *g->c); g->nc--;
    kt(q, q->a[2]); ro_i(q, (int64_t)(was - left));
}
static void rc_xack(RQ *q) {
    RId id; int64_t n = 0; for (uint32_t k = 3; k < q->n; k++) if (ri_read(q->a[k].p, q->a[k].n, 0, &id)) { ro_err(q, "%s", RE_ID); return; }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    RGrp *g = v ? rs_group(v->x, q->a[2].p, q->a[2].n) : NULL;
    for (uint32_t k = 3; g && k < q->n; k++) { ri_read(q->a[k].p, q->a[k].n, 0, &id); RPend *p = rg_pend(g, id, 0); if (p) { rg_acked(g, p); n++; } }
    if (n) kt(q, q->a[1]);
    ro_i(q, n);
}
static void rc_xpending(RQ *q) {
    uint32_t k = 3; int64_t idle = 0, count = 0, C = -1; RId a = ri_zero, b = ri_most;
    if (q->n > 3) {
        if (ra_is(q->a[3], "idle")) { if (q->n < 5 || ra_int(q, q->a[4], &idle)) { ro_err(q, "%s", RE_SYN); return; } k = 5; }
        if (q->n < k + 3 || q->n > k + 4) { ro_err(q, "%s", RE_SYN); return; }
        if (ra_int(q, q->a[k + 2], &count) || rq_xrange(q, q->a[k], q->a[k + 1], &a, &b)) return;
        if (count < 0) count = 0;
    }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    RGrp *g = v ? rs_group(v->x, q->a[2].p, q->a[2].n) : NULL;
    if (!g) { ro_err(q, "NOGROUP No such key '%.*s' or consumer group '%.*s'", (int)(q->a[1].n < 100 ? q->a[1].n : 100), (const char *)q->a[1].p, (int)(q->a[2].n < 100 ? q->a[2].n : 100), (const char *)q->a[2].p); return; }
    if (q->n == 3) {
        ro_a(q, 4); ro_i(q, (int64_t)g->np);
        if (!g->np) { ro_nil(q); ro_nil(q); ro_none(q); return; }
        ro_id(q, g->p[0].id); ro_id(q, g->p[g->np - 1].id); uint64_t head = q->o->n, n = 0;
        uint32_t *by = rg_names(g);
        for (uint32_t y = 0; y < g->nc; y++) { uint32_t c = by[y]; uint64_t m = 0; for (uint64_t p = 0; p < g->np; p++) m += g->p[p].c == c; if (!m) continue; char t[24]; snprintf(t, sizeof t, "%llu", VU_U(m)); ro_a(q, 2); ro_b(q, g->c[c].name, g->c[c].n); ro_z(q, t); n++; }
        free(by);
        ro_len(q, head, '*', n);
        return;
    }
    if (q->n == k + 4 && (C = rg_cons(g, q->a[k + 3].p, q->a[k + 3].n, 0, 0)) < 0) { ro_a(q, 0); return; }
    uint64_t head = q->o->n, n = 0;
    for (uint64_t p = rg_low(g, a); p < g->np && n < (uint64_t)count && ri_cmp(g->p[p].id, b) <= 0; p++) {
        const RPend *e = &g->p[p]; int64_t t = q->now - e->t; if (t < 0) t = 0;
        if ((C >= 0 && e->c != (uint32_t)C) || t < idle) continue;
        ro_a(q, 4); ro_id(q, e->id); ro_b(q, g->c[e->c].name, g->c[e->c].n); ro_i(q, t); ro_i(q, (int64_t)e->times); n++;
    }
    ro_len(q, head, '*', n);
}
static int64_t rs_find(const RStr *x, RId id) { uint64_t at = rs_low(x, id); return at < x->n && !ri_cmp(x->x[x->from + at].id, id) ? (int64_t)at : -1; }
static void rc_xclaim(RQ *q) {                                       /* key group consumer min-idle id.. [IDLE ms] [TIME ms] [RETRYCOUNT n] [FORCE] [JUSTID] [LASTID id] */
    int64_t min, t = -1, times = -1; int force = 0, just = 0; uint32_t ids = 5; RId last = ri_zero, id;
    if (!rx_int(q->a[4].p, q->a[4].n, &min)) { ro_err(q, "ERR Invalid min-idle-time argument for XCLAIM"); return; }
    if (min < 0) min = 0;
    while (ids < q->n && !ri_read(q->a[ids].p, q->a[ids].n, 0, &id)) ids++;
    for (uint32_t k = ids; k < q->n; k++) {
        int more = k + 1 < q->n;
        if (ra_is(q->a[k], "force")) force = 1; else if (ra_is(q->a[k], "justid")) just = 1;
        else if (ra_is(q->a[k], "idle") && more) { if (ra_int(q, q->a[++k], &t)) return; t = q->now - t; }
        else if (ra_is(q->a[k], "time") && more) { if (ra_int(q, q->a[++k], &t)) return; }
        else if (ra_is(q->a[k], "retrycount") && more) { if (ra_int(q, q->a[++k], &times)) return; if (times < 0) { ro_err(q, "ERR Invalid RETRYCOUNT option argument for XCLAIM"); return; } }
        else if (ra_is(q->a[k], "lastid") && more) { if (rq_id(q, q->a[++k], 0, &last)) return; }
        else { ro_err(q, "ERR Unrecognized XCLAIM option '%.*s'", (int)(q->a[k].n < 40 ? q->a[k].n : 40), (const char *)q->a[k].p); return; }
    }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    RGrp *g = v ? rs_group(v->x, q->a[2].p, q->a[2].n) : NULL;
    if (!g) { ro_err(q, "NOGROUP No such key '%.*s' or consumer group '%.*s'", (int)(q->a[1].n < 100 ? q->a[1].n : 100), (const char *)q->a[1].p, (int)(q->a[2].n < 100 ? q->a[2].n : 100), (const char *)q->a[2].p); return; }
    if (t < 0 || (q->now && t > q->now)) t = q->now;
    if (ri_cmp(last, g->last) > 0) g->last = last;
    int64_t C = rg_cons(g, q->a[3].p, q->a[3].n, q->now, 1); g->c[C].seen = q->now; uint64_t head = q->o->n, n = 0;
    for (uint32_t k = 5; k < ids; k++) {
        ri_read(q->a[k].p, q->a[k].n, 0, &id); RPend *p = rg_pend(g, id, 0); int64_t at = rs_find(v->x, id);
        if (at < 0) { if (p) rg_acked(g, p); if (!q->st->cv || !force) continue; }
        if (!p) { if (!force) continue; p = rg_pend(g, id, 1); } else if (min && q->now - p->t < min) continue;
        p->c = (uint32_t)C; p->t = t; if (times >= 0) p->times = (uint64_t)times; else if (!just) p->times++;
        g->c[C].active = q->now; n++;
        if (just || at < 0) ro_id(q, id); else ro_x(q, &v->x->x[v->x->from + (uint64_t)at]);
    }
    ro_len(q, head, '*', n); kt(q, q->a[1]);
}
static void rc_xautoclaim(RQ *q) {                                   /* key group consumer min-idle start [COUNT n] [JUSTID] */
    int64_t min, count = 100; int just = 0; RId a, b;
    if (!rx_int(q->a[4].p, q->a[4].n, &min)) { ro_err(q, "ERR Invalid min-idle-time argument for XAUTOCLAIM"); return; }
    if (min < 0) min = 0;
    if (rq_xrange(q, q->a[5], (RA){(const uint8_t *)"+", 1}, &a, &b)) return;
    for (uint32_t k = 6; k < q->n; k++) { if (ra_is(q->a[k], "justid")) just = 1; else if (ra_is(q->a[k], "count") && k + 1 < q->n) { k++; if (!rx_int(q->a[k].p, q->a[k].n, &count) || count < 1) { ro_err(q, "ERR COUNT must be > 0"); return; } } else { ro_err(q, "%s", RE_SYN); return; } }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    RGrp *g = v ? rs_group(v->x, q->a[2].p, q->a[2].n) : NULL;
    if (!g) { ro_err(q, "NOGROUP No such key '%.*s' or consumer group '%.*s'", (int)(q->a[1].n < 100 ? q->a[1].n : 100), (const char *)q->a[1].p, (int)(q->a[2].n < 100 ? q->a[2].n : 100), (const char *)q->a[2].p); return; }
    int64_t C = rg_cons(g, q->a[3].p, q->a[3].n, q->now, 1), tries = count > INT64_MAX / 10 ? INT64_MAX : count * 10; g->c[C].seen = q->now;
    WJBuf del = {0}; uint64_t p = rg_low(g, a), n = 0, nd = 0, head; RId next = ri_zero; WJBuf *o = q->o, list = {0};
    q->o = &list;
    while (p < g->np && count && tries--) {
        RPend *e = &g->p[p]; int64_t at = rs_find(v->x, e->id);
        if (at < 0) { q->o = &del; ro_id(q, e->id); q->o = &list; nd++; count--; rg_acked(g, e); continue; }
        if (min && q->now - e->t < min) { p++; continue; }
        e->c = (uint32_t)C; e->t = q->now; if (!just) e->times++;
        g->c[C].active = q->now; if (just) ro_id(q, e->id); else ro_x(q, &v->x->x[v->x->from + (uint64_t)at]);
        n++; count--; p++;
    }
    q->o = o; if (p < g->np) next = g->p[p].id;
    ro_a(q, 3); ro_id(q, next); head = q->o->n; (void)head;
    ro_a(q, n); wjb_put(q->o, list.p, list.n); ro_a(q, nd); wjb_put(q->o, del.p, del.n);
    free(list.p); free(del.p); kt(q, q->a[1]);
}
static void rc_xsetid(RQ *q) {
    RId id, gone = ri_zero; int64_t add = -1; int has = 0;
    if (rq_id(q, q->a[2], 0, &id)) return;
    for (uint32_t k = 3; k < q->n; k++) { if (k + 1 < q->n && ra_is(q->a[k], "entriesadded")) { if (ra_int(q, q->a[++k], &add)) return; if (add < 0) { ro_err(q, "ERR entries_added must be positive"); return; } } else if (k + 1 < q->n && ra_is(q->a[k], "maxdeletedid")) { if (rq_id(q, q->a[++k], 0, &gone)) return; has = 1; if (ri_cmp(id, gone) < 0) { ro_err(q, "ERR The ID specified in XSETID is smaller than the provided max_deleted_entry_id"); return; } } else { ro_err(q, "%s", RE_SYN); return; } }
    RV *v = kv(q, q->a[1], RD_STREAM); if (q->bad) return;
    if (!v) { ro_err(q, "%s", RE_KEY); return; }
    RStr *x = v->x;
    if (!has && ri_cmp(id, x->gone) < 0) { ro_err(q, "ERR The ID specified in XSETID is smaller than current max_deleted_entry_id"); return; }
    if (x->n && ri_cmp(id, x->x[x->from + x->n - 1].id) < 0) { ro_err(q, "ERR The ID specified in XSETID is smaller than the target stream top item"); return; }
    if (add >= 0 && (uint64_t)add < x->n) { ro_err(q, "ERR The entries_added specified in XSETID is smaller than the target stream length"); return; }
    x->last = id; if (add >= 0) x->added = (uint64_t)add;
    if (has && ri_cmp(gone, ri_zero)) x->gone = gone;
    kt(q, q->a[1]); ro_s(q, "OK");
}
static void ro_lag(RQ *q, const RStr *x, const RGrp *g) {
    if (!x->added || !x->n) { ro_i(q, 0); return; }
    if (x->n && ri_cmp(g->last, rs_first(x)) < 0 && ri_cmp(x->gone, rs_first(x)) < 0) { ro_i(q, (int64_t)x->n); return; }      /* all that is left is still to come */
    if (g->read >= 0 && !rs_holes(x, g->last)) { ro_i(q, (int64_t)x->added - g->read); return; }
    int64_t s = rs_seen(x, g->last); if (s < 0) ro_nil(q); else ro_i(q, (int64_t)x->added - s);
}
static void rc_xinfo(RQ *q) {
    RA w = q->a[1]; int st = ra_is(w, "stream"), gr = ra_is(w, "groups"), co = ra_is(w, "consumers");
    if (st || gr || co) {
        if (q->n != (co ? 4u : 3u)) { rq_sub(q, "xinfo"); return; }
        RV *v = kv(q, q->a[2], RD_STREAM); if (q->bad) return;
        if (!v) { ro_err(q, "%s", RE_KEY); return; }
        RStr *x = v->x;
        if (st) {
            ro_m(q, 10); ro_z(q, "length"); ro_i(q, (int64_t)x->n); ro_z(q, "radix-tree-keys"); ro_i(q, 1); ro_z(q, "radix-tree-nodes"); ro_i(q, 2);
            ro_z(q, "last-generated-id"); ro_id(q, x->last); ro_z(q, "max-deleted-entry-id"); ro_id(q, x->gone); ro_z(q, "entries-added"); ro_i(q, (int64_t)x->added); ro_z(q, "recorded-first-entry-id"); ro_id(q, rs_first(x)); ro_z(q, "groups"); ro_i(q, x->ng);
            ro_z(q, "first-entry"); if (x->n) ro_x(q, &x->x[x->from]); else ro_nil(q);
            ro_z(q, "last-entry"); if (x->n) ro_x(q, &x->x[x->from + x->n - 1]); else ro_nil(q);
            return;
        }
        if (gr) {
            ro_a(q, x->ng);
            for (uint32_t k = 0; k < x->ng; k++) { const RGrp *g = &x->g[k]; ro_m(q, 6); ro_z(q, "name"); ro_b(q, g->name, g->n); ro_z(q, "consumers"); ro_i(q, g->nc); ro_z(q, "pending"); ro_i(q, (int64_t)g->np); ro_z(q, "last-delivered-id"); ro_id(q, g->last); ro_z(q, "entries-read"); if (g->read < 0) ro_nil(q); else ro_i(q, g->read); ro_z(q, "lag"); ro_lag(q, x, g); }
            return;
        }
        RGrp *g = rs_group(x, q->a[3].p, q->a[3].n); if (!g) { rq_nogroup(q, q->a[2], q->a[3]); return; }
        ro_a(q, g->nc);
        uint32_t *by = rg_names(g);
        for (uint32_t y = 0; y < g->nc; y++) { uint32_t c = by[y]; uint64_t m = 0; for (uint64_t p = 0; p < g->np; p++) m += g->p[p].c == c; ro_m(q, 4); ro_z(q, "name"); ro_b(q, g->c[c].name, g->c[c].n); ro_z(q, "pending"); ro_i(q, (int64_t)m); ro_z(q, "idle"); ro_i(q, q->now - g->c[c].seen); ro_z(q, "inactive"); ro_i(q, g->c[c].active < 0 ? -1 : q->now - g->c[c].active); }
        free(by);
        return;
    }
    ro_err(q, "ERR unknown subcommand '%.*s'. Try XINFO HELP.", (int)(w.n < 40 ? w.n : 40), (const char *)w.p);
}

#include "keys2.c"

/* ================================================================ 10. sessions, messages, the server's own commands */

static ROwn ow_dup(const uint8_t *p, uint64_t n) { ROwn o = {rb_dup(p, n), n}; return o; }
static void rq_drop(VdbKeyConn *c) { for (uint32_t k = 0; k < c->nq; k++) { for (uint32_t z = 0; z < c->q[k].n; z++) free(c->q[k].a[z].p); free(c->q[k].a); } free(c->q); c->q = NULL; c->nq = 0; c->multi = c->bad = 0; }
static void rq_unwatch(VdbKeyConn *c) { for (uint32_t k = 0; k < c->nw; k++) free(c->w[k].key.p); free(c->w); c->st->nwatch -= c->nw; c->w = NULL; c->nw = 0; }
static int rw_state(RQ *q, RWatch *w) {                              /* what the key is like: how often it was changed here, and, after others have written, what is in it */
    RD *d = w->db == q->db->no ? q->db : rq_other(q, w->db); if (!d) return -1;
    RK *k = rk_of(q, d, (RA){w->key.p, w->key.n}); w->ver = 0; w->gen = d->gen; memset(w->sum, 0, sizeof w->sum);
    if (!k) return 0;
    w->ver = k->ver + 1;
    if (q->st->holds) return 0;                                       /* nobody else writes */
    WJBuf b = {0}; if (!rk_val(q, d, k)) return -1;
    rv_json(k->v, &b); bs_p64(&b, (uint64_t)k->exp); bs_p64(&b, k->type); w5_blake2b((uint8_t *)w->sum, 16, NULL, 0, b.p, b.n); free(b.p);
    return 0;
}
static void rc_watch(RQ *q) {
    if (!q->c) { ro_s(q, "OK"); return; }
    if (q->in_exec || q->c->multi) { ro_err(q, "ERR WATCH inside MULTI is not allowed"); return; }
    for (uint32_t k = 1; k < q->n; k++) { VdbKeyConn *c = q->c; int have = 0; for (uint32_t z = 0; z < c->nw; z++) have |= c->w[z].db == q->db->no && !rb_cmp(c->w[z].key.p, c->w[z].key.n, q->a[k].p, q->a[k].n); if (have) continue; c->w = (RWatch *)conv_xrealloc(c->w, ((size_t)c->nw + 1) * sizeof *c->w); RWatch *w = &c->w[c->nw]; memset(w, 0, sizeof *w); w->key = ow_dup(q->a[k].p, q->a[k].n); w->db = q->db->no; c->nw++; q->st->nwatch++; if (rw_state(q, w)) return; }
    ro_s(q, "OK");
}
static void rc_unwatch(RQ *q) { if (q->c) rq_unwatch(q->c); ro_s(q, "OK"); }
static int rw_moved(RQ *q) {                                         /* has a watched key changed? */
    for (uint32_t k = 0; k < q->c->nw; k++) { RWatch now = q->c->w[k], *w = &q->c->w[k]; if (w->hit) return 1; if (rw_state(q, &now)) return -1; if (q->st->holds ? now.ver != w->ver : memcmp(now.sum, w->sum, sizeof now.sum) != 0) return 1; }
    return 0;
}
static void rx_mail(VdbKeys *s, VdbKeyConn *to, const WJBuf *m) {      /* goes out when the command has been written */
    if (s->nout == s->cout) { uint32_t n = s->cout * 2 + 8; s->out = (WJBuf *)conv_xrealloc(s->out, n * sizeof *s->out); s->outc = (VdbKeyConn **)conv_xrealloc(s->outc, n * sizeof *s->outc); s->cout = n; }
    WJBuf b = {0}; wjb_put(&b, m->p, m->n); s->out[s->nout] = b; s->outc[s->nout++] = to;
}
static int64_t rq_publish(RQ *q, RA ch, RA m) {
    int64_t n = 0; WJBuf b = {0}, *o = q->o; VdbKeyConn *me = q->c;
    for (VdbKeyConn *c = q->st->c; c; c = c->next) {
        q->c = c;
        for (uint32_t k = 0; k < c->nch; k++) if (!rb_cmp(c->ch[k].p, c->ch[k].n, ch.p, ch.n)) { b.n = 0; q->o = &b; vu_s(&b, c->proto == 3 ? ">3\r\n" : "*3\r\n"); ro_z(q, "message"); ro_b(q, ch.p, ch.n); ro_b(q, m.p, m.n); rx_mail(q->st, c, &b); n++; }
        for (uint32_t k = 0; k < c->npat; k++) if (ra_glob((RA){c->pat[k].p, c->pat[k].n}, ch.p, ch.n)) { b.n = 0; q->o = &b; vu_s(&b, c->proto == 3 ? ">4\r\n" : "*4\r\n"); ro_z(q, "pmessage"); ro_b(q, c->pat[k].p, c->pat[k].n); ro_b(q, ch.p, ch.n); ro_b(q, m.p, m.n); rx_mail(q->st, c, &b); n++; }
    }
    q->o = o; q->c = me; free(b.p);
    return n;
}
static void rc_publish(RQ *q) { ro_i(q, rq_publish(q, q->a[1], q->a[2])); }
static void rc_subscribe(RQ *q) {                                    /* SUBSCRIBE, UNSUBSCRIBE, PSUBSCRIBE, PUNSUBSCRIBE */
    int p = tolower(q->a[0].p[0]) == 'p', un = tolower(q->a[0].p[p]) == 'u'; VdbKeyConn *c = q->c; ROwn **l = p ? &c->pat : &c->ch; uint32_t *n = p ? &c->npat : &c->nch; const char *w = p ? (un ? "punsubscribe" : "psubscribe") : un ? "unsubscribe" : "subscribe";
    if (un && q->n == 1) {
        if (!*n) { vu_s(q->o, ro_3(q) ? ">3\r\n" : "*3\r\n"); ro_z(q, w); ro_nil(q); ro_i(q, c->nch + c->npat); return; }
        while (*n) { ROwn x = (*l)[--*n]; vu_s(q->o, ro_3(q) ? ">3\r\n" : "*3\r\n"); ro_z(q, w); ro_b(q, x.p, x.n); ro_i(q, c->nch + c->npat); free(x.p); }
        return;
    }
    for (uint32_t k = 1; k < q->n; k++) {
        uint32_t z = 0; while (z < *n && rb_cmp((*l)[z].p, (*l)[z].n, q->a[k].p, q->a[k].n)) z++;
        if (un && z < *n) { free((*l)[z].p); (*l)[z] = (*l)[--*n]; }
        if (!un && z == *n) { *l = (ROwn *)conv_xrealloc(*l, ((size_t)*n + 1) * sizeof **l); (*l)[(*n)++] = ow_dup(q->a[k].p, q->a[k].n); }
        vu_s(q->o, ro_3(q) ? ">3\r\n" : "*3\r\n"); ro_z(q, w); ro_b(q, q->a[k].p, q->a[k].n); ro_i(q, c->nch + c->npat);
    }
}
static void rc_pubsub(RQ *q) {
    if (ra_is(q->a[1], "numpat")) { int64_t n = 0; for (VdbKeyConn *c = q->st->c; c; c = c->next) n += c->npat; ro_i(q, n); return; }
    if (ra_is(q->a[1], "numsub")) { ro_a(q, 2 * ((uint64_t)q->n - 2)); for (uint32_t k = 2; k < q->n; k++) { int64_t n = 0; for (VdbKeyConn *c = q->st->c; c; c = c->next) for (uint32_t z = 0; z < c->nch; z++) n += !rb_cmp(c->ch[z].p, c->ch[z].n, q->a[k].p, q->a[k].n); ro_b(q, q->a[k].p, q->a[k].n); ro_i(q, n); } return; }
    if (ra_is(q->a[1], "channels") && q->n < 4) {
        RV *seen = rv_new(RD_SET);
        for (VdbKeyConn *c = q->st->c; c; c = c->next) for (uint32_t z = 0; z < c->nch; z++) if ((q->n == 2 || ra_glob(q->a[2], c->ch[z].p, c->ch[z].n)) && rv_find(seen, c->ch[z].p, c->ch[z].n) < 0) rv_add(seen, c->ch[z].p, c->ch[z].n);
        ro_a(q, seen->n); for (uint32_t k = 0; k < seen->n; k++) ro_b(q, seen->it[k].a.p, seen->it[k].a.n);
        rv_free(seen); return;
    }
    ro_err(q, "ERR unknown subcommand or wrong number of arguments for '%.*s'. Try PUBSUB HELP.", (int)(q->a[1].n < 40 ? q->a[1].n : 40), (const char *)q->a[1].p);
}
static void rc_ping(RQ *q) {
    if (q->n > 2) { ro_err(q, "ERR wrong number of arguments for 'ping' command"); return; }
    if (q->c && q->c->proto == 2 && q->c->nch + q->c->npat) { ro_a(q, 2); ro_z(q, "pong"); if (q->n == 2) ro_b(q, q->a[1].p, q->a[1].n); else ro_z(q, ""); return; }
    if (q->n == 2) ro_b(q, q->a[1].p, q->a[1].n); else ro_s(q, "PONG");
}
static void rc_echo(RQ *q) { ro_b(q, q->a[1].p, q->a[1].n); }
static void rc_ok(RQ *q) { ro_s(q, "OK"); }
static void rc_select(RQ *q) { int no; if (rq_dbno(q, q->a[1], &no)) return; RD *d = rs_use(q->st, no); if (!d) { q->bad = 1; return; } q->db = d; if (q->c) q->c->db = no; ro_s(q, "OK"); }
static int rx_name_ok(RA a) { for (uint64_t k = 0; k < a.n; k++) if (a.p[k] < '!' || a.p[k] > '~') return 0; return 1; }
static void rq_name(VdbKeyConn *c, RA a) { free(c->name.p); c->name = ow_dup(a.p, a.n); }
static void rc_auth(RQ *q);
static int rq_shared(RQ *q);                                          /* the keys are shared out over several files */
static void rc_hello(RQ *q) {
    int64_t v = q->c->proto; uint32_t k = 1;
    if (q->n > 1) { if (!rx_int(q->a[1].p, q->a[1].n, &v)) { ro_err(q, "ERR Protocol version is not an integer or out of range"); return; } if (v < 2 || v > 3) { ro_err(q, "NOPROTO unsupported protocol version"); return; } k = 2; }
    for (; k < q->n; k++) { if (ra_is(q->a[k], "auth") && k + 2 < q->n) { RQ x = *q; WJBuf o = {0}; x.a = q->a + k; x.n = 3; x.o = &o; x.bad = 0; if (rg_logins(q->st->d)) rc_auth(&x); const int no = o.n && *o.p == '-'; if (no) wjb_put(q->o, o.p, o.n); free(o.p); if (no) { q->bad = 1; return; } k += 2; } else if (ra_is(q->a[k], "setname") && k + 1 < q->n) { if (!rx_name_ok(q->a[++k])) { ro_err(q, "ERR Client names cannot contain spaces, newlines or special characters."); return; } rq_name(q->c, q->a[k]); } else { ro_err(q, "ERR Syntax error in HELLO option '%.*s'", (int)(q->a[k].n < 40 ? q->a[k].n : 40), (const char *)q->a[k].p); return; } }
    q->c->proto = (int)v;
    ro_m(q, 7); ro_z(q, "server"); ro_z(q, "vcol"); ro_z(q, "version"); ro_z(q, VCOL_RELEASE); ro_z(q, "proto"); ro_i(q, v); ro_z(q, "id"); ro_i(q, (int64_t)q->c->id); ro_z(q, "mode"); ro_z(q, rq_shared(q) ? "cluster" : "standalone"); ro_z(q, "role"); ro_z(q, "master"); ro_z(q, "modules"); ro_a(q, 0);
}
static void rq_client(const VdbKeyConn *c, WJBuf *b) { vu_f(b, "id=%llu name=", VU_U(c->id)); wjb_put(b, c->name.p, c->name.n); vu_f(b, " db=%d sub=%u psub=%u multi=%d watch=%u resp=%d\n", c->db, c->nch, c->npat, c->multi ? (int)c->nq : -1, c->nw, c->proto); }
static void rc_client(RQ *q) {
    RA w = q->a[1];
    if (ra_is(w, "id")) ro_i(q, (int64_t)q->c->id);
    else if (ra_is(w, "getname")) { if (q->c->name.n) ro_b(q, q->c->name.p, q->c->name.n); else ro_nil(q); }
    else if (ra_is(w, "setname") && q->n == 3) { if (!rx_name_ok(q->a[2])) { ro_err(q, "ERR Client names cannot contain spaces, newlines or special characters."); return; } rq_name(q->c, q->a[2]); ro_s(q, "OK"); }
    else if (ra_is(w, "setinfo") || ra_is(w, "no-evict") || ra_is(w, "no-touch")) ro_s(q, "OK");
    else if (ra_is(w, "help")) { static const char *const t[] = {"CLIENT ID", "CLIENT GETNAME | SETNAME name", "CLIENT INFO", "CLIENT LIST [ID id ..]", "CLIENT SETINFO | NO-EVICT | NO-TOUCH: taken, nothing follows"}; ro_a(q, 5); for (int k = 0; k < 5; k++) ro_s(q, t[k]); }
    else if (ra_is(w, "list") && q->n > 3 && ra_is(q->a[2], "id")) { WJBuf b = {0}; int64_t v; for (uint32_t k = 3; k < q->n; k++) { if (ra_int(q, q->a[k], &v)) { free(b.p); return; } for (VdbKeyConn *c = q->st->c; c; c = c->next) if (c->id == (uint64_t)v) rq_client(c, &b); } ro_b(q, b.p, b.n); free(b.p); }
    else if (q->n > 2) ro_err(q, "%s", RE_SYN);
    else if (ra_is(w, "info") || ra_is(w, "list")) { WJBuf b = {0}; if (ra_is(w, "info")) rq_client(q->c, &b); else for (VdbKeyConn *c = q->st->c; c; c = c->next) rq_client(c, &b); ro_b(q, b.p, b.n); free(b.p); }
    else ro_err(q, "ERR unknown subcommand '%.*s'. Try CLIENT HELP.", (int)(w.n < 40 ? w.n : 40), (const char *)w.p);
}
static const char *const rs_sync[] = {"each", "always", "everysec", "no"};
static void rc_config(RQ *q) {
    static const char *const nm[] = {"appendfsync", "appendonly", "save", "databases", "maxmemory", "maxmemory-policy", "proto-max-bulk-len", "timeout"}; char m[24];
    if (ra_is(q->a[1], "get") && q->n > 2) {
        uint64_t at = q->o->n, n = 0; snprintf(m, sizeof m, "%llu", VU_U(q->st->max));
        for (int k = 0; k < 8; k++) { int hit = 0; for (uint32_t z = 2; z < q->n; z++) hit |= ra_glob(q->a[z], (const uint8_t *)nm[k], strlen(nm[k])); if (!hit) continue; ro_z(q, nm[k]); ro_z(q, k == 0 ? rs_sync[q->st->o.sync] : k == 1 ? "yes" : k == 2 ? "" : k == 3 ? "1048576" : k == 4 ? m : k == 5 ? "noeviction" : k == 6 ? "536870912" : "0"); n++; }
        if (ro_3(q)) ro_len(q, at, '%', n); else ro_len(q, at, '*', 2 * n);
        return;
    }
    if (ra_is(q->a[1], "set") && q->n == 4 && ra_is(q->a[2], "appendfsync")) { for (int k = 1; k < 4; k++) if (ra_is(q->a[3], rs_sync[k])) { if (!q->st->holds) { ro_err(q, "ERR this file is shared with other writers: every command is written at once"); return; } q->st->o.sync = k; ro_s(q, "OK"); return; } }
    if (ra_is(q->a[1], "resetstat")) { q->st->hits = q->st->misses = q->st->expired = 0; ro_s(q, "OK"); return; }
    if (ra_is(q->a[1], "set") && q->n == 4 && ra_is(q->a[2], "maxmemory")) {      /* what may be held of the values; those of the file are read again */
        RA a = q->a[3]; int64_t v, by = 1; static const struct { const char *w; int64_t by; } u[] = {{"kb", 1024}, {"mb", 1048576}, {"gb", 1073741824}, {"k", 1000}, {"m", 1000000}, {"g", 1000000000}};
        for (int k = 0; k < 6; k++) { const size_t n = strlen(u[k].w); if (a.n > n && ieq(a.p + a.n - n, n, u[k].w)) { a.n -= n; by = u[k].by; break; } }
        if (!rx_int(a.p, a.n, &v) || v < 1 || v > INT64_MAX / by || v * by < 1048576) { ro_err(q, "ERR CONFIG SET failed - maxmemory has to be at least 1mb"); return; }
        q->st->max = (uint64_t)(v * by); ro_s(q, "OK"); return;
    }
    if (ra_is(q->a[1], "help")) { ro_a(q, 3); ro_s(q, "CONFIG GET pattern .."); ro_s(q, "CONFIG SET appendfsync always|everysec|no, CONFIG SET maxmemory size"); ro_s(q, "CONFIG RESETSTAT"); return; }
    ro_err(q, "ERR CONFIG: GET, RESETSTAT, SET appendfsync and SET maxmemory are known here");
}
static void rc_info(RQ *q) {
    VdbKeys *s = q->st; WJBuf b = {0}; uint64_t nc = 0; for (VdbKeyConn *c = s->c; c; c = c->next) nc++;
    int all = q->n < 2 || ra_is(q->a[1], "all") || ra_is(q->a[1], "everything") || ra_is(q->a[1], "default");
#define RI_S(w, t) if (all || ra_is(q->a[1], w)) { vu_s(&b, b.n ? "\r\n# " t "\r\n" : "# " t "\r\n");
    RI_S("server", "Server") vu_f(&b, "server:vcol\r\nversion:" VCOL_RELEASE "\r\nmode:standalone\r\nprocess_id:%ld\r\nuptime_in_seconds:%lld\r\n", (long)getpid(), (long long)((q->now - s->began) / 1000)); }
    RI_S("clients", "Clients") vu_f(&b, "connected_clients:%llu\r\n", VU_U(nc)); }
    RI_S("memory", "Memory") vu_f(&b, "used_memory:%llu\r\nmaxmemory:%llu\r\n", VU_U(s->used), VU_U(s->max)); }
    RI_S("persistence", "Persistence") vu_f(&b, "loading:0\r\naof_enabled:1\r\nappendfsync:%s\r\nrdb_last_save_time:%lld\r\naof_last_write_status:%s\r\n", rs_sync[s->o.sync], (long long)(s->saved / 1000), s->rc ? "err" : "ok"); }
    RI_S("stats", "Stats") vu_f(&b, "total_commands_processed:%llu\r\nkeyspace_hits:%llu\r\nkeyspace_misses:%llu\r\nexpired_keys:%llu\r\n", VU_U(s->nrun), VU_U(s->hits), VU_U(s->misses), VU_U(s->expired)); }
    RI_S("replication", "Replication") vu_s(&b, "role:master\r\nconnected_slaves:0\r\n"); }
    RI_S("keyspace", "Keyspace") for (uint32_t k = 0; k < s->ndb; k++) { const RD *d = &s->db[k]; uint32_t e = 0; for (uint32_t z = 0; z < d->n; z++) e += d->k[z].exp != INT64_MIN; if (d->n) vu_f(&b, "db%d:keys=%u,expires=%u,avg_ttl=0\r\n", d->no, d->n, e); } }
#undef RI_S
    ro_b(q, b.p, b.n); free(b.p);
}
static void rc_time(RQ *q) { char t[24]; int64_t us = vu_now_ms() * 1000; ro_a(q, 2); snprintf(t, sizeof t, "%lld", (long long)(us / 1000000)); ro_z(q, t); snprintf(t, sizeof t, "%lld", (long long)(us % 1000000)); ro_z(q, t); }
static void rc_wait(RQ *q) { ro_i(q, 0); }
static void rc_lastsave(RQ *q) { ro_i(q, q->st->saved / 1000); }
static void rc_role(RQ *q) { ro_a(q, 3); ro_z(q, "master"); ro_i(q, 0); ro_a(q, 0); }
static void rc_auth(RQ *q) {
    if (q->n == 3) { char *n = vu_dup((const char *)q->a[1].p, q->a[1].n), *p = vu_dup((const char *)q->a[2].p, q->a[2].n), e[400] = ""; const int rc = rg_login(q->st->d, n, p, e, sizeof e); vt_code = 0; if (rc) ro_err(q, "%s %s", rc == VU_E_PERM ? "WRONGPASS" : "ERR", e); else { free(q->c->user); q->c->user = v9_strdup(n); ro_s(q, "OK"); } memset(p, 0, strlen(p)); free(p); free(n); return; }
    if (q->n > 3) { ro_err(q, "%s", RE_SYN); return; }
    ro_err(q, "ERR AUTH <password> called without any password configured for the default user. Are you sure your configuration is correct?"); }
static void rc_reset(RQ *q) { VdbKeyConn *c = q->c; free(c->user); c->user = NULL; rq_drop(c); rq_unwatch(c); while (c->nch) free(c->ch[--c->nch].p); while (c->npat) free(c->pat[--c->npat].p); c->db = 0; c->proto = 2; free(c->name.p); c->name = (ROwn){NULL, 0}; ro_s(q, "RESET"); }
static void rc_memory(RQ *q) {
    if (ra_is(q->a[1], "purge") && q->n == 2) { const uint64_t m = q->st->max; q->st->max = 0; rs_room(q->st); q->st->max = m; ro_s(q, "OK"); return; }
    if (ra_is(q->a[1], "stats") && q->n == 2) { uint64_t n = 0, held = 0; for (uint32_t k = 0; k < q->st->ndb; k++) { n += q->st->db[k].n; for (uint32_t z = 0; z < q->st->db[k].n; z++) held += q->st->db[k].k[z].v != NULL; } ro_m(q, 4); ro_z(q, "total.allocated"); ro_i(q, (int64_t)q->st->used); ro_z(q, "maxmemory"); ro_i(q, (int64_t)q->st->max); ro_z(q, "keys.count"); ro_i(q, (int64_t)n); ro_z(q, "keys.held"); ro_i(q, (int64_t)held); return; }
    if (ra_is(q->a[1], "help")) { ro_a(q, 3); ro_s(q, "MEMORY USAGE key"); ro_s(q, "MEMORY STATS"); ro_s(q, "MEMORY PURGE"); return; }
    if (q->n < 3 || !ra_is(q->a[1], "usage")) { ro_err(q, "ERR MEMORY USAGE key, STATS and PURGE are known here"); return; } RK *k = rk_of(q, q->db, q->a[2]); if (!k) { ro_nil(q); return; } RV *v = rk_val(q, q->db, k); if (!v) return; WJBuf b = {0}; rv_json(v, &b); ro_i(q, (int64_t)(b.n + k->k.n + sizeof(RK))); free(b.p); }
static void rc_multi(RQ *q) { if (!q->c) return; if (q->c->multi) { ro_err(q, "ERR MULTI calls can not be nested"); return; } q->c->multi = 1; ro_s(q, "OK"); }
static void rc_discard(RQ *q) { if (!q->c) return; if (!q->c->multi) { ro_err(q, "ERR DISCARD without MULTI"); return; } rq_drop(q->c); rq_unwatch(q->c); ro_s(q, "OK"); }
static void rc_exec(RQ *q);
static void rc_command(RQ *q);
static void rc_vcol(RQ *q);

/* ================================================================ 11. the list of commands, and running one */

enum { RF_W = 1, RF_C = 2, RF_NOTX = 4, RF_SUB = 8, RF_FILE = 16, RF_AOF = 32 };      /* W: may change keys. C: needs a session. SUB: also while subscribed. FILE: works on the file, not on keys */
typedef struct { const char *name; void (*f)(RQ *); int arity, flags, first, last, step; } RCmd;
static void rc_cluster(RQ *q);
static void rc_readonly(RQ *q);
static const RCmd rc_all[] = {
    {"append", rc_append, 3, RF_W, 1, 1, 1}, {"asking", rc_ok, 1, 0, 0, 0, 0}, {"auth", rc_auth, -2, RF_C, 0, 0, 0}, {"bgrewriteaof", rc_ok, 1, 0, 0, 0, 0}, {"bgsave", rc_ok, -1, 0, 0, 0, 0}, {"bitcount", rc_bitcount, -2, 0, 1, 1, 1}, {"bitfield", rc_bitfield, -2, RF_W, 1, 1, 1},
    {"bitfield_ro", rc_bitfield, -2, 0, 1, 1, 1}, {"bitop", rc_bitop, -4, RF_W, 2, -1, 1}, {"bitpos", rc_bitpos, -3, 0, 1, 1, 1}, {"blmove", rc_lmove, 6, RF_W, 1, 2, 1}, {"blmpop", rc_lmpop, -5, RF_W, 0, 0, 0}, {"blpop", rc_bpop, -3, RF_W, 1, -2, 1},
    {"brpop", rc_bpop, -3, RF_W, 1, -2, 1}, {"brpoplpush", rc_lmove, 4, RF_W, 1, 2, 1}, {"bzmpop", rc_zmpop, -5, RF_W, 0, 0, 0}, {"bzpopmax", rc_bzpop, -3, RF_W, 1, -2, 1}, {"bzpopmin", rc_bzpop, -3, RF_W, 1, -2, 1}, {"client", rc_client, -2, RF_C, 0, 0, 0},
    {"cluster", rc_cluster, -2, RF_C | RF_FILE, 0, 0, 0}, {"command", rc_command, -1, 0, 0, 0, 0}, {"config", rc_config, -2, 0, 0, 0, 0}, {"copy", rc_move, -3, RF_W, 1, 2, 1}, {"dbsize", rc_dbsize, 1, 0, 0, 0, 0}, {"decr", rc_decr, 2, RF_W, 1, 1, 1}, {"decrby", rc_decrby, 3, RF_W, 1, 1, 1},
    {"del", rc_del, -2, RF_W, 1, -1, 1}, {"discard", rc_discard, 1, RF_C, 0, 0, 0}, {"dump", rc_dump, 2, 0, 1, 1, 1}, {"echo", rc_echo, 2, 0, 0, 0, 0}, {"exec", rc_exec, 1, RF_C, 0, 0, 0}, {"exists", rc_exists, -2, 0, 1, -1, 1},
    {"expire", rc_expire, -3, RF_W, 1, 1, 1}, {"expireat", rc_expire, -3, RF_W, 1, 1, 1}, {"expiretime", rc_ttl, 2, 0, 1, 1, 1}, {"flushall", rc_flushdb, -1, RF_W, 0, 0, 0}, {"flushdb", rc_flushdb, -1, RF_W, 0, 0, 0}, {"geoadd", rc_geoadd, -5, RF_W, 1, 1, 1},
    {"geodist", rc_geodist, -4, 0, 1, 1, 1}, {"geohash", rc_geopos, -2, 0, 1, 1, 1}, {"geopos", rc_geopos, -2, 0, 1, 1, 1}, {"georadius", rc_geosearch, -6, RF_W, 1, 1, 1}, {"georadius_ro", rc_geosearch, -6, 0, 1, 1, 1}, {"georadiusbymember", rc_geosearch, -5, RF_W, 1, 1, 1},
    {"georadiusbymember_ro", rc_geosearch, -5, 0, 1, 1, 1}, {"geosearch", rc_geosearch, -7, 0, 1, 1, 1}, {"geosearchstore", rc_geosearch, -8, RF_W, 1, 2, 1}, {"get", rc_get, 2, 0, 1, 1, 1}, {"getbit", rc_getbit, 3, 0, 1, 1, 1}, {"getdel", rc_getdel, 2, RF_W, 1, 1, 1},
    {"getex", rc_getex, -2, RF_W, 1, 1, 1}, {"getrange", rc_getrange, 4, 0, 1, 1, 1}, {"getset", rc_getset, 3, RF_W, 1, 1, 1}, {"hdel", rc_hdel, -3, RF_W, 1, 1, 1}, {"hello", rc_hello, -1, RF_C, 0, 0, 0}, {"hexists", rc_hexists, 3, 0, 1, 1, 1},
    {"hexpire", rc_hexpire, -6, RF_W, 1, 1, 1}, {"hexpireat", rc_hexpire, -6, RF_W, 1, 1, 1}, {"hexpiretime", rc_httl, -5, 0, 1, 1, 1}, {"hget", rc_hget, 3, 0, 1, 1, 1}, {"hgetall", rc_hgetall, 2, 0, 1, 1, 1}, {"hgetdel", rc_hgetdel, -5, RF_W, 1, 1, 1},
    {"hgetex", rc_hgetex, -5, RF_W, 1, 1, 1}, {"hincrby", rc_hincrby, 4, RF_W, 1, 1, 1}, {"hincrbyfloat", rc_hincrbyfloat, 4, RF_W, 1, 1, 1}, {"hkeys", rc_hgetall, 2, 0, 1, 1, 1}, {"hlen", rc_hlen, 2, 0, 1, 1, 1}, {"hmget", rc_hget, -3, 0, 1, 1, 1},
    {"hmset", rc_hset, -4, RF_W, 1, 1, 1}, {"hpersist", rc_httl, -5, RF_W, 1, 1, 1}, {"hpexpire", rc_hexpire, -6, RF_W, 1, 1, 1}, {"hpexpireat", rc_hexpire, -6, RF_W, 1, 1, 1}, {"hpexpiretime", rc_httl, -5, 0, 1, 1, 1}, {"hpttl", rc_httl, -5, 0, 1, 1, 1},
    {"hrandfield", rc_hrandfield, -2, 0, 1, 1, 1}, {"hscan", rc_hscan, -3, 0, 1, 1, 1}, {"hset", rc_hset, -4, RF_W, 1, 1, 1}, {"hsetex", rc_hsetex, -6, RF_W, 1, 1, 1}, {"hsetnx", rc_hsetnx, 4, RF_W, 1, 1, 1}, {"hstrlen", rc_hstrlen, 3, 0, 1, 1, 1},
    {"httl", rc_httl, -5, 0, 1, 1, 1}, {"hvals", rc_hgetall, 2, 0, 1, 1, 1}, {"incr", rc_incr, 2, RF_W, 1, 1, 1}, {"incrby", rc_incrby, 3, RF_W, 1, 1, 1}, {"incrbyfloat", rc_incrbyfloat, 3, RF_W, 1, 1, 1}, {"info", rc_info, -1, 0, 0, 0, 0},
    {"keys", rc_keys, 2, 0, 0, 0, 0}, {"lastsave", rc_lastsave, 1, 0, 0, 0, 0}, {"lcs", rc_lcs, -3, 0, 1, 2, 1}, {"lindex", rc_lindex, 3, 0, 1, 1, 1}, {"linsert", rc_linsert, 5, RF_W, 1, 1, 1}, {"llen", rc_llen, 2, 0, 1, 1, 1},
    {"lmove", rc_lmove, 5, RF_W, 1, 2, 1}, {"lmpop", rc_lmpop, -4, RF_W, 0, 0, 0}, {"lpop", rc_pop, -2, RF_W, 1, 1, 1}, {"lpos", rc_lpos, -3, 0, 1, 1, 1}, {"lpush", rc_push, -3, RF_W, 1, 1, 1}, {"lpushx", rc_push, -3, RF_W, 1, 1, 1},
    {"lrange", rc_lrange, 4, 0, 1, 1, 1}, {"lrem", rc_lrem, 4, RF_W, 1, 1, 1}, {"lset", rc_lset, 4, RF_W, 1, 1, 1}, {"ltrim", rc_ltrim, 4, RF_W, 1, 1, 1}, {"memory", rc_memory, -2, 0, 0, 0, 0}, {"mget", rc_mget, -2, 0, 1, -1, 1},
    {"move", rc_move, 3, RF_W, 1, 1, 1}, {"mset", rc_mset, -3, RF_W, 1, -1, 2}, {"msetnx", rc_mset, -3, RF_W, 1, -1, 2}, {"multi", rc_multi, 1, RF_C, 0, 0, 0}, {"object", rc_object, -2, 0, 2, 2, 1}, {"persist", rc_persist, 2, RF_W, 1, 1, 1},
    {"pexpire", rc_expire, -3, RF_W, 1, 1, 1}, {"pexpireat", rc_expire, -3, RF_W, 1, 1, 1}, {"pexpiretime", rc_ttl, 2, 0, 1, 1, 1}, {"pfadd", rc_pfadd, -2, RF_W, 1, 1, 1}, {"pfcount", rc_pfcount, -2, 0, 1, -1, 1}, {"pfmerge", rc_pfcount, -2, RF_W, 1, -1, 1},
    {"ping", rc_ping, -1, RF_SUB, 0, 0, 0}, {"psetex", rc_setex, 4, RF_W, 1, 1, 1}, {"psubscribe", rc_subscribe, -2, RF_C | RF_SUB | RF_NOTX, 0, 0, 0}, {"pttl", rc_ttl, 2, 0, 1, 1, 1}, {"publish", rc_publish, 3, 0, 0, 0, 0}, {"pubsub", rc_pubsub, -2, 0, 0, 0, 0},
    {"punsubscribe", rc_subscribe, -1, RF_C | RF_SUB | RF_NOTX, 0, 0, 0}, {"quit", rc_ok, -1, RF_SUB, 0, 0, 0}, {"randomkey", rc_randomkey, 1, 0, 0, 0, 0}, {"readonly", rc_readonly, 1, RF_C, 0, 0, 0}, {"readwrite", rc_readonly, 1, RF_C, 0, 0, 0}, {"rename", rc_rename, 3, RF_W, 1, 2, 1}, {"renamenx", rc_rename, 3, RF_W, 1, 2, 1}, {"replconf", rc_ok, -1, RF_AOF, 0, 0, 0},
    {"reset", rc_reset, 1, RF_C | RF_SUB | RF_NOTX, 0, 0, 0}, {"restore", rc_restore, -4, RF_W, 1, 1, 1}, {"role", rc_role, 1, 0, 0, 0, 0}, {"rpop", rc_pop, -2, RF_W, 1, 1, 1}, {"rpoplpush", rc_lmove, 3, RF_W, 1, 2, 1}, {"rpush", rc_push, -3, RF_W, 1, 1, 1},
    {"rpushx", rc_push, -3, RF_W, 1, 1, 1}, {"sadd", rc_sadd, -3, RF_W, 1, 1, 1}, {"save", rc_ok, 1, RF_FILE, 0, 0, 0}, {"scan", rc_scan, -2, 0, 0, 0, 0}, {"scard", rc_scard, 2, 0, 1, 1, 1}, {"sdiff", rc_sop, -2, 0, 1, -1, 1},
    {"sdiffstore", rc_sop, -3, RF_W, 1, -1, 1}, {"select", rc_select, 2, 0, 0, 0, 0}, {"set", rc_set, -3, RF_W, 1, 1, 1}, {"setbit", rc_setbit, 4, RF_W, 1, 1, 1}, {"setex", rc_setex, 4, RF_W, 1, 1, 1}, {"setnx", rc_setnx, 3, RF_W, 1, 1, 1},
    {"setrange", rc_setrange, 4, RF_W, 1, 1, 1}, {"sinter", rc_sop, -2, 0, 1, -1, 1}, {"sintercard", rc_intercard, -3, 0, 0, 0, 0}, {"sinterstore", rc_sop, -3, RF_W, 1, -1, 1}, {"sismember", rc_sismember, 3, 0, 1, 1, 1}, {"smembers", rc_smembers, 2, 0, 1, 1, 1},
    {"smismember", rc_smismember, -3, 0, 1, 1, 1}, {"smove", rc_smove, 4, RF_W, 1, 2, 1}, {"sort", rc_sort, -2, RF_W, 1, 1, 1}, {"sort_ro", rc_sort, -2, 0, 1, 1, 1}, {"spop", rc_spop, -2, RF_W, 1, 1, 1}, {"spublish", rc_publish, 3, RF_AOF, 0, 0, 0},
    {"srandmember", rc_srandmember, -2, 0, 1, 1, 1}, {"srem", rc_srem, -3, RF_W, 1, 1, 1}, {"sscan", rc_sscan, -3, 0, 1, 1, 1}, {"strlen", rc_strlen, 2, 0, 1, 1, 1}, {"subscribe", rc_subscribe, -2, RF_C | RF_SUB | RF_NOTX, 0, 0, 0}, {"substr", rc_getrange, 4, 0, 1, 1, 1},
    {"sunion", rc_sop, -2, 0, 1, -1, 1}, {"sunionstore", rc_sop, -3, RF_W, 1, -1, 1}, {"swapdb", rc_swapdb, 3, RF_W, 0, 0, 0}, {"time", rc_time, 1, 0, 0, 0, 0}, {"touch", rc_exists, -2, 0, 1, -1, 1}, {"ttl", rc_ttl, 2, 0, 1, 1, 1},
    {"type", rc_type, 2, 0, 1, 1, 1}, {"unlink", rc_del, -2, RF_W, 1, -1, 1}, {"unsubscribe", rc_subscribe, -1, RF_C | RF_SUB | RF_NOTX, 0, 0, 0}, {"unwatch", rc_unwatch, 1, 0, 0, 0, 0}, {"vcol.copy", rc_vcol, -3, RF_FILE, 0, 0, 0}, {"vcol.diff", rc_vcol, -2, RF_FILE, 0, 0, 0},
    {"vcol.dropversions", rc_vcol, 1, RF_FILE, 0, 0, 0}, {"vcol.export", rc_vcol, -2, RF_FILE, 0, 0, 0}, {"vcol.import", rc_vcol, -2, RF_FILE, 0, 0, 0}, {"vcol.keep", rc_vcol, -1, RF_FILE, 0, 0, 0}, {"vcol.restore", rc_vcol, 2, RF_FILE, 0, 0, 0}, {"vcol.scope", rc_vcol, -2, RF_FILE, 0, 0, 0},
    {"vcol.versions", rc_vcol, 1, RF_FILE, 0, 0, 0}, {"wait", rc_wait, 3, 0, 0, 0, 0}, {"watch", rc_watch, -2, RF_C, 1, -1, 1}, {"xack", rc_xack, -4, RF_W, 1, 1, 1}, {"xadd", rc_xadd, -5, RF_W, 1, 1, 1}, {"xautoclaim", rc_xautoclaim, -6, RF_W, 1, 1, 1},
    {"xclaim", rc_xclaim, -6, RF_W, 1, 1, 1}, {"xdel", rc_xdel, -3, RF_W, 1, 1, 1}, {"xgroup", rc_xgroup, -2, RF_W, 2, 2, 1}, {"xinfo", rc_xinfo, -2, 0, 2, 2, 1}, {"xlen", rc_xlen, 2, 0, 1, 1, 1}, {"xpending", rc_xpending, -3, 0, 1, 1, 1},
    {"xrange", rc_xrange, -4, 0, 1, 1, 1}, {"xread", rc_xread, -4, 0, 0, 0, 0}, {"xreadgroup", rc_xread, -7, RF_W, 0, 0, 0}, {"xrevrange", rc_xrange, -4, 0, 1, 1, 1}, {"xsetid", rc_xsetid, -3, RF_W, 1, 1, 1}, {"xtrim", rc_xtrim, -4, RF_W, 1, 1, 1},
    {"zadd", rc_zadd, -4, RF_W, 1, 1, 1}, {"zcard", rc_zcard, 2, 0, 1, 1, 1}, {"zcount", rc_zcount, 4, 0, 1, 1, 1}, {"zdiff", rc_zop, -3, 0, 0, 0, 0}, {"zdiffstore", rc_zop, -4, RF_W, 1, 1, 1}, {"zincrby", rc_zincrby, 4, RF_W, 1, 1, 1},
    {"zinter", rc_zop, -3, 0, 0, 0, 0}, {"zintercard", rc_intercard, -3, 0, 0, 0, 0}, {"zinterstore", rc_zop, -4, RF_W, 1, 1, 1}, {"zlexcount", rc_zcount, 4, 0, 1, 1, 1}, {"zmpop", rc_zmpop, -4, RF_W, 0, 0, 0}, {"zmscore", rc_zscore, -3, 0, 1, 1, 1},
    {"zpopmax", rc_zpop, -2, RF_W, 1, 1, 1}, {"zpopmin", rc_zpop, -2, RF_W, 1, 1, 1}, {"zrandmember", rc_zrandmember, -2, 0, 1, 1, 1}, {"zrange", rc_zrange, -4, 0, 1, 1, 1}, {"zrangebylex", rc_zrange, -4, 0, 1, 1, 1}, {"zrangebyscore", rc_zrange, -4, 0, 1, 1, 1},
    {"zrangestore", rc_zrange, -5, RF_W, 1, 2, 1}, {"zrank", rc_zrank, -3, 0, 1, 1, 1}, {"zrem", rc_zrem, -3, RF_W, 1, 1, 1}, {"zremrangebylex", rc_zremrange, 4, RF_W, 1, 1, 1}, {"zremrangebyrank", rc_zremrange, 4, RF_W, 1, 1, 1}, {"zremrangebyscore", rc_zremrange, 4, RF_W, 1, 1, 1},
    {"zrevrange", rc_zrange, -4, 0, 1, 1, 1}, {"zrevrangebylex", rc_zrange, -4, 0, 1, 1, 1}, {"zrevrangebyscore", rc_zrange, -4, 0, 1, 1, 1}, {"zrevrank", rc_zrank, -3, 0, 1, 1, 1}, {"zscan", rc_zscan, -3, 0, 1, 1, 1}, {"zscore", rc_zscore, 3, 0, 1, 1, 1},
    {"zunion", rc_zop, -3, 0, 0, 0, 0}, {"zunionstore", rc_zop, -4, RF_W, 1, 1, 1},
};
#define RC_N (sizeof rc_all / sizeof *rc_all)
static const RCmd *rc_find(RA a) {                                   /* they stand in order */
    char w[24]; size_t lo = 0, hi = RC_N;
    if (!a.n || a.n >= sizeof w) return NULL;
    for (uint64_t k = 0; k < a.n; k++) w[k] = (char)tolower(a.p[k]);
    w[a.n] = 0;
    while (lo < hi) { size_t m = lo + (hi - lo) / 2; int c = strcmp(rc_all[m].name, w); if (!c) return &rc_all[m]; if (c < 0) lo = m + 1; else hi = m; }
    return NULL;
}
static void ro_cmd(RQ *q, const RCmd *c) { ro_a(q, 6); ro_z(q, c->name); ro_i(q, c->arity); ro_set(q, 1); ro_s(q, c->flags & RF_W ? "write" : "readonly"); ro_i(q, c->first); ro_i(q, c->last); ro_i(q, c->step); }
static void rc_command(RQ *q) {
    if (q->n == 1) { ro_a(q, RC_N); for (size_t k = 0; k < RC_N; k++) ro_cmd(q, &rc_all[k]); return; }
    if (ra_is(q->a[1], "count")) ro_i(q, (int64_t)RC_N);
    else if (ra_is(q->a[1], "list")) { ro_set(q, RC_N); for (size_t k = 0; k < RC_N; k++) ro_z(q, rc_all[k].name); }
    else if (ra_is(q->a[1], "info")) { ro_a(q, q->n - 2); for (uint32_t k = 2; k < q->n; k++) { const RCmd *c = rc_find(q->a[k]); if (c) ro_cmd(q, c); else ro_none(q); } }
    else if (ra_is(q->a[1], "docs")) {
        uint64_t at = q->o->n, n = 0;
        for (size_t k = 0; k < RC_N; k++) { int hit = q->n == 2; for (uint32_t z = 2; z < q->n; z++) hit |= ra_is(q->a[z], rc_all[k].name); if (!hit) continue; const RCmd *c = &rc_all[k]; ro_z(q, c->name); ro_m(q, 3); ro_z(q, "arity"); ro_i(q, c->arity); ro_z(q, "changes"); ro_z(q, c->flags & RF_W ? "yes" : "no"); ro_z(q, "keys"); ro_i(q, c->first); n++; }
        if (ro_3(q)) ro_len(q, at, '%', n); else ro_len(q, at, '*', 2 * n);
    } else if (ra_is(q->a[1], "getkeys")) {
        const RCmd *c = q->n > 2 ? rc_find(q->a[2]) : NULL; const uint32_t n = q->n - 2; int64_t many; uint32_t k0;
        if (!c || (c->arity > 0 ? n != (uint32_t)c->arity : n < (uint32_t)-c->arity)) { ro_err(q, "ERR Invalid command specified, or an invalid number of arguments"); return; }
        if (c->first) { const int last = c->last < 0 ? (int)n + c->last : c->last; ro_a(q, (uint64_t)((last - c->first) / c->step + 1)); for (int k = c->first; k <= last; k += c->step) ro_b(q, q->a[2 + k].p, q->a[2 + k].n); return; }
        for (k0 = 1; k0 < n; k0++) if (rx_int(q->a[2 + k0].p, q->a[2 + k0].n, &many) && (c->name[0] == 'z' || c->name[0] == 's' || c->name[0] == 'l' || k0 == 2) && many > 0 && many <= n - k0 - 1 && strcmp(c->name, "select") && strcmp(c->name, "swapdb")) { ro_a(q, (uint64_t)many); for (int64_t k = 0; k < many; k++) ro_b(q, q->a[3 + k0 + k].p, q->a[3 + k0 + k].n); return; }      /* numkeys key .. */
        ro_err(q, "ERR The command has no key arguments");
    }
    else ro_err(q, "ERR unknown subcommand '%.*s'. Try COMMAND HELP.", (int)(q->a[1].n < 40 ? q->a[1].n : 40), (const char *)q->a[1].p);
}
/* may who sent it do this? Commands that say nothing about keys are free */
static int cl_reads(RA w);
static int rq_may(RQ *q, const RCmd *f, int no) {
    static const char *const free_[] = {"auth", "hello", "ping", "echo", "quit", "reset", "select", "client", "command", "multi", "exec", "discard", "unwatch", "wait", "lastsave", "bgsave", "bgrewriteaof", "time", "lolwut", "readonly", "readwrite", "unsubscribe", "punsubscribe"};
    for (size_t k = 0; k < sizeof free_ / sizeof *free_; k++) if (!strcmp(f->name, free_[k])) return 1;
    if (!strcmp(f->name, "flushall") || !strcmp(f->name, "config") || !strcmp(f->name, "info")) return !rq_right(q, -1, strcmp(f->name, "flushall") ? RG_ANY : RG_DELETE);
    if (!strcmp(f->name, "cluster")) return !rq_right(q, -1, cl_reads(q->a[1]) || (q->n == 2 && (ra_is(q->a[1], "mode") || ra_is(q->a[1], "hide"))) || (q->c && q->c->raw == 2 && ra_is(q->a[1], "map")) ? RG_ANY : RG_GRANT);
    if (f->flags & RF_FILE) return !rq_right(q, no, !strcmp(f->name, "vcol.versions") ? RG_SELECT : RG_SELECT | RG_ALTER);
    return !rq_right(q, no, f->flags & RF_W ? RG_SELECT | RG_INSERT | RG_UPDATE | RG_DELETE : RG_SELECT);
}
static int vk_reads(const char *w, uint64_t n) { const RCmd *c = rc_find((RA){(const uint8_t *)w, n}); return c && !(c->flags & (RF_W | RF_C | RF_FILE | RF_SUB | RF_AOF)); }
static int vk_writes(const char *w, uint64_t n) { const RCmd *c = rc_find((RA){(const uint8_t *)w, n}); return c && (c->flags & RF_W) && !(c->flags & (RF_C | RF_FILE | RF_NOTX)); }
static const RCmd *cl_find(RA a);
static int cl_reads(RA w);
static const RCmd *rq_look(RQ *q) {                                  /* the command, or it is said why not */
    const RCmd *c = rc_find(q->a[0]); if (!c && q->c && q->c->raw == 2) c = cl_find(q->a[0]);
    if (!c || ((c->flags & RF_AOF) && !q->st->cv)) {
        static const char *const no[] = {"eval", "evalsha", "fcall", "function", "script", "module", "replicaof", "slaveof", "psync", "sync", "debug", "migrate", "monitor", "acl", "ssubscribe", "sunsubscribe", "spublish", "shutdown", "failover", "latency", "slowlog"};
        for (size_t k = 0; k < sizeof no / sizeof *no; k++) if (ra_is(q->a[0], no[k])) { ro_err(q, "ERR '%s' is not supported by vcol", no[k]); return NULL; }
        WJBuf b = {0}; for (uint32_t k = 1; k < q->n && b.n < 128; k++) { vu_s(&b, "'"); wjb_put(&b, q->a[k].p, q->a[k].n < 128 - b.n ? q->a[k].n : 128 - b.n); vu_s(&b, "' "); }
        wjb_put(&b, "", 1); ro_err(q, "ERR unknown command '%.*s', with args beginning with: %s", (int)(q->a[0].n < 128 ? q->a[0].n : 128), (const char *)q->a[0].p, (const char *)b.p); free(b.p);
        return NULL;
    }
    if (c->arity > 0 ? q->n != (uint32_t)c->arity : q->n < (uint32_t)-c->arity) { ro_err(q, "ERR wrong number of arguments for '%s' command", c->name); return NULL; }
    q->cmd = c->name;
    return c;
}
static void rc_exec(RQ *q) {
    VdbKeyConn *c = q->c; if (!c) return;
    if (!c->multi) { ro_err(q, "ERR EXEC without MULTI"); return; }
    int moved = rw_moved(q); if (moved < 0) { q->bad = 1; return; }
    if (moved) { ro_none(q); return; }
    ro_a(q, c->nq);
    for (uint32_t k = 0; k < c->nq && !q->st->rc; k++) {
        RQ x = *q; RA *a = (RA *)edit_xmalloc(((size_t)c->q[k].n + 1) * sizeof *a); x.a = a; x.n = c->q[k].n; x.bad = x.wait = 0; x.in_exec = 1; x.db = rs_use(q->st, c->db);
        for (uint32_t z = 0; z < x.n; z++) a[z] = (RA){c->q[k].a[z].p, c->q[k].a[z].n};
        const RCmd *f = x.db ? rq_look(&x) : NULL;
        if (f && rq_may(&x, f, x.db->no)) f->f(&x);
        free(a);
    }
}
/* VCOL.*: versions, dumps and care of the file, by the words of SQL */
static void rx_lit(WJBuf *o, RA a) { vu_s(o, "'"); for (uint64_t k = 0; k < a.n; k++) { if (a.p[k] == '\'') vu_s(o, "'"); wjb_put(o, a.p + k, 1); } vu_s(o, "'"); }
static void rx_ident(WJBuf *o, RA a) { vu_s(o, "\""); for (uint64_t k = 0; k < a.n; k++) { if (a.p[k] == '"') vu_s(o, "\""); wjb_put(o, a.p + k, 1); } vu_s(o, "\""); }
static void rc_vcol(RQ *q) {
    VdbKeys *s = q->st; RA w = {q->a[0].p + 5, q->a[0].n - 5}; WJBuf b = {0}; char db[24]; VdbResult *r = NULL; int forget = 0;
    snprintf(db, sizeof db, "db%d", q->c ? q->c->db : 0);
    if (ra_is(w, "keep")) { if (q->n > 1 && (!wj_utf8(q->a[1].p, q->a[1].n) || memchr(q->a[1].p, 0, (size_t)q->a[1].n))) { ro_err(q, "ERR the label of a version has to be UTF-8"); return; } free(s->label); s->label = NULL; s->keep = 1; if (q->n > 1) s->label = (char *)rb_dup(q->a[1].p, q->a[1].n); ro_s(q, "OK"); return; }
    if (ra_is(w, "versions")) vu_s(&b, "SHOW VERSIONS FROM \"keys\"");
    else if (ra_is(w, "diff")) { int64_t v; if (ra_int(q, q->a[1], &v) || (q->n > 2 && ra_int(q, q->a[2], &v))) return; vu_s(&b, "DIFF TABLE \"keys\" FROM "); wjb_put(&b, q->a[1].p, q->a[1].n); if (q->n > 2) { vu_s(&b, " TO "); wjb_put(&b, q->a[2].p, q->a[2].n); } }
    else if (ra_is(w, "restore")) { int64_t v; if (ra_int(q, q->a[1], &v)) return; vu_f(&b, "RESTORE TABLE \"keys\" TO VERSION %lld", (long long)v); forget = 1; }
    else if (ra_is(w, "dropversions")) vu_s(&b, "DROP VERSIONS OF \"keys\"");
    else if (ra_is(w, "scope") && q->n == 2 && ra_is(q->a[1], "list")) vu_s(&b, "SHOW SCOPES FROM \"keys\"");
    else if (ra_is(w, "scope") && q->n == 3 && ra_is(q->a[1], "drop")) { vu_s(&b, "DROP SCOPE "); rx_ident(&b, q->a[2]); vu_s(&b, " ON \"keys\""); }
    else if (ra_is(w, "scope") && q->n == 4 && ra_is(q->a[1], "create")) {      /* the keys of a pattern: one key, name* or * */
        RA p = q->a[3]; uint64_t m = 0; while (m < p.n && !memchr("*?[\\", p.p[m], 4)) m++;
        if (m < p.n && (p.p[m] != '*' || m + 1 != p.n)) { ro_err(q, "ERR a scope takes one key, or all keys that begin alike: name*"); return; }
        vu_s(&b, "CREATE SCOPE "); rx_ident(&b, q->a[2]); vu_s(&b, " ON \"keys\" (\"value\")");
        if (m == p.n) { vu_s(&b, " WHERE \"key\" = "); rx_lit(&b, p); }
        else if (m) {
            if (p.p[m - 1] >= 0x7E) { ro_err(q, "ERR the last character before the * has to be a plain one"); free(b.p); return; }
            uint8_t *u = rb_dup(p.p, m); u[m - 1]++;
            vu_s(&b, " WHERE \"key\" >= "); rx_lit(&b, (RA){p.p, m}); vu_s(&b, " AND \"key\" < "); rx_lit(&b, (RA){u, m}); free(u);
        }
    }
    else if (ra_is(w, "copy") && q->n == 3 && ra_is(q->a[1], "to")) { vu_f(&b, "COPY DATABASE %s TO ", db); rx_lit(&b, q->a[2]); }
    else if (ra_is(w, "copy") && q->n == 4 && ra_is(q->a[1], "from")) { vu_f(&b, "COPY DATABASE "); rx_ident(&b, q->a[3]); vu_s(&b, " FROM "); rx_lit(&b, q->a[2]); vu_f(&b, " AS %s", db); forget = 1; }
    else if (ra_is(w, "export")) { vu_f(&b, "EXPORT DATABASE %s TO ", db); rx_lit(&b, q->a[1]); vu_s(&b, " FOR redis"); }
    else if (ra_is(w, "import")) { vu_s(&b, "IMPORT DUMP "); rx_lit(&b, q->a[1]); forget = 1; }
    else { ro_err(q, "%s", RE_SYN); return; }
    wjb_put(&b, "", 1);
    int rc = vdb_use(s->d, db, s->err, sizeof s->err);
    if (rc == VU_E_NOTFOUND && forget) { rc = VU_OK; s->err[0] = 0; }
    if (!rc) rc = vdb_exec(s->d, (const char *)b.p, NULL, 0, NULL, &r, s->err, sizeof s->err);
    free(b.p);
    if (rc) { ro_err(q, "ERR %s", s->err); s->err[0] = 0; }
    else {
        uint32_t nc = r ? vdb_result_cols(r) : 0; uint64_t nr = r ? vdb_result_rows(r) : 0;
        if (!nc) ro_s(q, "OK");
        else { ro_a(q, nr); for (uint64_t k = 0; k < nr; k++) { ro_m(q, nc); for (uint32_t c = 0; c < nc; c++) { ro_z(q, vdb_result_name(r, c)); const VdbCell *x = vdb_result_cell(r, k, c); if (!x || x->type == VDB_T_NULL) ro_nil(q); else if (x->type == VDB_T_INT || x->type == VDB_T_BOOL) ro_i(q, x->i); else if (x->type == VDB_T_FLOAT) ro_d(q, x->f); else ro_b(q, x->p, x->n); } } }
    }
    vdb_result_free(r); vt_code = 0;
    if (forget) rs_forget(s);
}

/* ---- one command, from the outside */

int vdb_key_open(Vdb *d, const VdbKeyOpt *o, VdbKeys **out, char *err, size_t errlen) {
    static const VdbKeyOpt none;
    VD_BEGIN(d);
    if (!out) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    if (!o) o = &none;
    if (o->sync < VDB_R_EACH || o->sync > VDB_R_NO) return vu_fail(err, errlen, VU_E_ARG, "sync is one of VDB_R_");
    VdbKeys *s = (VdbKeys *)edit_xcalloc(sizeof *s);
    s->d = d; s->o = *o; s->max = o->max_memory ? o->max_memory : 256ull << 20; s->lease = -1; s->began = s->saved = vu_now_ms();
    pthread_once(&rh_once, rh_first);
    if (o->sync != VDB_R_EACH) { int rc = vd_lease(d, &s->lease, err, errlen); if (rc) { free(s); return rc; } s->holds = 1; }
    pthread_mutex_init(&s->mu, NULL);
    *out = s;
    return VU_OK;
}
static void vdb_key_apart(VdbKeys *s) { s->apart = 1; }
int vdb_key_flush(VdbKeys *s, char *err, size_t errlen) { VU_ERR; if (!s) return VU_OK; VCOL_LOCK(&s->mu, "keys"); int rc = s->holds ? rs_flush(s, err, errlen) : VU_OK; VCOL_UNLOCK(&s->mu); return rc; }
int vdb_key_close(VdbKeys *s, char *err, size_t errlen) {         /* what could not be written stays, and so does s: try again, or give it up with vdb_key_abandon */
    int rc = vdb_key_flush(s, err, errlen);
    if (!rc) vdb_key_abandon(s);
    return rc;
}
static void cl_links_free(VdbKeys *s);
static void cl_leave(VdbKeyConn *c);
void vdb_key_abandon(VdbKeys *s) {
    if (!s) return;
    while (s->c) vdb_key_leave(s->c);
    cl_links_free(s); rs_forget(s); free(s->db); vd_release(s->d, s->lease); free(s->label); free(s->out); free(s->outc);
    pthread_mutex_destroy(&s->mu); free(s);
}
VdbKeyConn *vdb_key_connect(VdbKeys *s) { VdbKeyConn *c = (VdbKeyConn *)edit_xcalloc(sizeof *c); c->st = s; c->proto = 2; VCOL_LOCK(&s->mu, "keys"); c->id = ++s->ids; c->next = s->c; s->c = c; VCOL_UNLOCK(&s->mu); return c; }
void vdb_key_leave(VdbKeyConn *c) {
    if (!c) return;
    VdbKeys *s = c->st; cl_leave(c); VCOL_LOCK(&s->mu, "keys");
    for (VdbKeyConn **p = &s->c; *p; p = &(*p)->next) if (*p == c) { *p = c->next; break; }
    rq_unwatch(c);                                                   /* it counts for all connections */
    VCOL_UNLOCK(&s->mu);
    rq_drop(c); while (c->nch) free(c->ch[--c->nch].p); while (c->npat) free(c->pat[--c->npat].p);
    free(c->ch); free(c->pat); free(c->mail.p); free(c->name.p); free(c->user); free(c->xid); free(c);
}
int vdb_key_mail(VdbKeyConn *c, WJBuf *o) { VCOL_LOCK(&c->st->mu, "keys"); int any = c->mail.n != 0; if (any) { wjb_put(o, c->mail.p, c->mail.n); c->mail.n = 0; } VCOL_UNLOCK(&c->st->mu); return any; }
int64_t vdb_key_until(const VdbKeyConn *c) { return c->until; }
int vdb_key_tick(VdbKeys *s, char *err, size_t errlen) {          /* now and then: expired keys go in small batches, changes that are due are written */
    VU_ERR; int rc = VU_OK; VCOL_LOCK(&s->mu, "keys");
    int64_t now = vu_now_ms();
    if (s->holds) {
        for (uint32_t q = 0; q < s->ndb; q++) { RD *d = &s->db[q]; for (int z = 0, hit = 1; z < 100 && d->n && hit; z++) { hit = 0; for (int y = 0; y < 20 && d->n; y++) { uint32_t k = (uint32_t)(rq_random() % d->n); if (d->k[k].exp != INT64_MIN && d->k[k].exp <= now) { rk_drop_at(s, d, k, 1); s->expired++; hit = 1; if (!s->due) s->due = now + 1000; } } } }
        if (s->due && s->o.sync == VDB_R_EVERYSEC && now >= s->due) rc = rs_flush(s, err, errlen);
        s->rc = rc;
    }
    VCOL_UNLOCK(&s->mu);
    return rc;
}
static int cl_since(VdbKeyConn *c, const uint8_t was[32]);              /* the map was changed */
static uint64_t vr_stamp(const VReg *r) { return r ? (r->gen << 24) + ((r->wal_end >> 3) & 0xFFFFFF) : 0; }      /* as vdb_data_version */
static int rq_known(RQ *q, const RCmd *f) {                          /* XGROUP and XINFO: the second word is looked at before it is put aside */
    static const struct { const char *c, *w; uint32_t lo, hi; } S[] = {{"xgroup", "create", 5, 0}, {"xgroup", "setid", 5, 0}, {"xgroup", "destroy", 4, 4}, {"xgroup", "createconsumer", 5, 5}, {"xgroup", "delconsumer", 5, 5}, {"xinfo", "stream", 3, 0}, {"xinfo", "groups", 3, 3}, {"xinfo", "consumers", 4, 4}, {"xgroup", "help", 2, 2}, {"xinfo", "help", 2, 2}};
    if (strcmp(f->name, "xgroup") && strcmp(f->name, "xinfo")) return 1;
    for (size_t k = 0; k < sizeof S / sizeof *S; k++) if (!strcmp(f->name, S[k].c) && ra_is(q->a[1], S[k].w)) { if (q->n >= S[k].lo && (!S[k].hi || q->n <= S[k].hi)) return 1; rq_sub(q, f->name); return 0; }
    ro_err(q, "ERR unknown subcommand '%.*s'. Try %s HELP.", (int)(q->a[1].n < 40 ? q->a[1].n : 40), (const char *)q->a[1].p, *f->name == 'x' && f->name[1] == 'g' ? "XGROUP" : "XINFO"); return 0;
}
static int rq_queue(RQ *q, const RCmd *f) {                          /* between MULTI and EXEC */
    VdbKeyConn *c = q->c;
    if (!f) { c->bad = 1; return 1; }
    if (!strcmp(f->name, "exec") || !strcmp(f->name, "discard") || !strcmp(f->name, "multi") || !strcmp(f->name, "watch") || !strcmp(f->name, "reset") || !strcmp(f->name, "quit")) return 0;
    if (f->flags & (RF_NOTX | RF_FILE)) { ro_err(q, "ERR Command not allowed inside a transaction"); c->bad = 1; return 1; }
    if (!rq_known(q, f)) { c->bad = 1; return 1; }
    c->q = (RQueued *)conv_xrealloc(c->q, ((size_t)c->nq + 1) * sizeof *c->q); RQueued *x = &c->q[c->nq++]; x->n = q->n; x->a = (ROwn *)edit_xmalloc((size_t)q->n * sizeof *x->a);
    for (uint32_t k = 0; k < q->n; k++) x->a[k] = ow_dup(q->a[k].p, q->a[k].n);
    ro_s(q, "QUEUED");
    return 1;
}
static void rs_mailed(VdbKeys *s, int send) { for (uint32_t k = 0; k < s->nout; k++) { if (send) wjb_put(&s->outc[k]->mail, s->out[k].p, s->out[k].n); free(s->out[k].p); } s->nout = 0; }
static int rq_go(VdbKeyConn *c, const RCmd *f, const RA *a, uint32_t n, WJBuf *o, int late, int64_t *ms) {      /* s->rc: the file */
    VdbKeys *s = c->st; RQ q; uint64_t at = o->n;
    int exec = f->f == rc_exec, wr = (f->flags & RF_W) != 0; char e[8];
    if (exec) for (uint32_t k = 0; k < c->nq; k++) { const RCmd *g = rc_find((RA){c->q[k].a[0].p, c->q[k].a[0].n}); wr |= g && (g->flags & RF_W); }
    int db0 = c->db; uint8_t map[32]; memcpy(map, s->map_hash, 32);
    vt_gone = 0;
    for (int turn = 0;; turn++) {
        memset(&q, 0, sizeof q); q.st = s; q.c = c; q.a = a; q.n = n; q.o = o; q.now = vu_now_ms(); q.late = late; q.cmd = f->name;
        s->rc = 0; s->err[0] = 0; vt_code = 0; s->nrun++; s->writes = wr; o->n = at; c->db = db0; rs_mailed(s, 0);
        if (f->flags & RF_FILE) { if (s->holds) { int rc = rs_flush(s, s->err, sizeof s->err); if (rc) { rs_no(s, rc); break; } } else s->seen = 0; f->f(&q); break; }
        s->file = 0;
        if (!s->holds) {                                             /* others write too: a change is made with their lock, reading looks whether they have */
            if (wr || turn || !s->seen || vdb_data_version(s->d) != s->seen) { int rc = vdb_begin(s->d, wr, s->err, sizeof s->err); if (rc) { rs_no(s, rc); break; } s->file = 1;
                if (wr && cl_since(c, map)) { ro_err(&q, "TRYAGAIN the slots have changed"); break; } }
        }
        q.db = rs_use(s, c->db);
        if (q.db && !s->rc) f->f(&q);
        if (s->rc == 1 && !s->file && turn < 3) continue;             /* something has to be read after all */
        if (s->file && !s->rc) {
            if (!wr) s->seen = vr_stamp(s->d->was);
            else if (!rs_dirty(s)) s->seen = vr_stamp(s->d->was);
            else {
                int no = -1, rc = rs_send(s, s->err, sizeof s->err); s->seen = 0;
                if (rc == 1) for (uint32_t k = 0; k < s->ndb && no < 0; k++) if (!s->db[k].table && rs_changed(&s->db[k])) no = s->db[k].no;
                if (rc) { if (s->d->in) vdb_rollback(s->d, NULL, e, sizeof e); rs_forget(s); }
                if (rc == 1 && turn < 40) { s->err[0] = 0; if (!(rc = rs_make(s, no, s->err, sizeof s->err))) continue; }      /* the first key: now there is a table, and it is done again */
                if (rc) rs_no(s, rc);
            }
        } else if (s->file && s->rc) {
            rs_forget(s);
            if (vt_gone && !wr && turn < 40) { if (s->d->in) vdb_rollback(s->d, NULL, e, sizeof e); vt_gone = 0; v9_sleep_ms(1); continue; }      /* the file was rewritten since it was opened: look at the new one */
        }
        if (s->d->in) vdb_rollback(s->d, NULL, e, sizeof e);
        break;
    }
    if (s->d->in) vdb_rollback(s->d, NULL, e, sizeof e);
    vt_code = 0;
    if (s->rc) { o->n = at; q.bad = 0; q.wait = 0; ro_err(&q, "ERR %s", s->err[0] ? s->err : "the file"); c->db = db0; rs_mailed(s, 0); return 0; }
    rs_mailed(s, 1);
    *ms = q.ms;
    if (q.wait) o->n = at;
    return q.wait;
}
#include "cluster.c"
static int rq_shared(RQ *q) { ClMap *m; char e[300]; const int yes = !cl_map(q->st, &m, e, sizeof e) && m; vt_code = 0; return yes; }
/* the name of a command for the log, never its arguments */
static const char *rs_shape(const char *s, uint64_t n, char *out, size_t cap) {
    if (!s || !n || n >= cap) return NULL;
    for (uint64_t k = 0; k < n; k++) { if (!isalpha((unsigned char)s[k])) return NULL; out[k] = (char)toupper((unsigned char)s[k]); }
    out[n] = 0;
    return out;
}
static int vdb_key_run_go(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, int late, char *err, size_t errlen) {
    VU_ERR;
    if (!c || !argc || !argv || !reply) return vu_fail(err, errlen, VU_E_ARG, "invalid argument");
    VdbKeys *s = c->st; RA few[16], *a = argc > 16 ? (RA *)edit_xmalloc((size_t)argc * sizeof *a) : few; uint64_t size = 0; int64_t ms = 0; int rc = 0;
    for (uint32_t k = 0; k < argc; k++) { a[k] = (RA){(const uint8_t *)argv[k], len ? len[k] : strlen(argv[k])}; size += a[k].n; }
    VCOL_LOCK(&s->mu, "keys");
    RQ q; memset(&q, 0, sizeof q); q.st = s; q.c = c; q.a = a; q.n = argc; q.o = reply; q.now = vu_now_ms();
    if (size > UINT32_MAX / 2) ro_err(&q, "ERR a command is too large");
    const RCmd *f = q.bad ? NULL : rq_look(&q);
    s->inside = 1; s->d->sys++; uint32_t node = 0, slot = 0; int to = 0;                                      /* what the library does for a command is not asked for; what the command is, here */
    if (f && !rq_may(&q, f, c->db)) { if (c->multi) c->bad = 1; f = NULL; }
    else if (f && !(c->multi && f->f == rc_exec) && (to = cl_where(&q, f, &node, &slot)) && (to < 0 || c->multi || !strcmp(f->name, "watch"))) { if (to > 0) cl_moved(&q, s->map, node, slot); if (c->multi) c->bad = 1; f = NULL; }
    else if (c->multi && rq_queue(&q, f)) f = NULL;
    else if (f && c->multi && f->f == rc_exec) for (uint32_t k = 0; k < c->nq && !c->bad; k++) {      /* the slots may have moved since they were queued */
        WJBuf no = {0}; RQ x = q; RA *b = (RA *)edit_xmalloc(((size_t)c->q[k].n + 1) * sizeof *b); for (uint32_t z = 0; z < c->q[k].n; z++) b[z] = (RA){c->q[k].a[z].p, c->q[k].a[z].n};
        x.a = b; x.n = c->q[k].n; x.o = &no; const RCmd *g = rc_find(b[0]); if (g && cl_where(&x, g, &node, &slot)) c->bad = 1;
        free(b); free(no.p);
    }
    if (f && c->proto == 2 && c->nch + c->npat && !(f->flags & RF_SUB)) { ro_err(&q, "ERR Can't execute '%s': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context", f->name); f = NULL; }
    if (f && c->multi && f->f == rc_exec && c->bad) { ro_err(&q, "EXECABORT Transaction discarded because of previous errors."); rq_drop(c); rq_unwatch(c); f = NULL; }
    if (f && to > 0) {                                               /* another node has the key */
        const int w = cl_go(&q, f, node, slot, late, &ms);
        if (w == 1) { if (!c->again) { c->again = 1; c->until = ms >= 0 ? vu_now_ms() + ms : 0; } rc = 1; } else c->again = 0;
        if (w != 2) f = NULL;
    }
    if (f) {
        int exec = f->f == rc_exec && c->multi;
        if (f->flags & RF_W || exec) { s->used += size; if (s->holds && s->used > s->max && rs_dirty(s)) { rs_flush(s, s->err, sizeof s->err); s->err[0] = 0; } }
        int w = rq_go(c, f, a, argc, reply, late, &ms);
        if (exec) { rq_drop(c); rq_unwatch(c); }
        if (w) { if (!c->again) { c->again = 1; c->until = ms ? q.now + ms : 0; } rc = 1; } else c->again = 0;
        if (s->rc) rc = vu_fail(err, errlen, s->rc < 0 ? s->rc : VU_E_OTHER, "%s", s->err);
        else if (s->holds && s->due && s->o.sync == VDB_R_EVERYSEC && q.now >= s->due) { if ((rc = rs_flush(s, err, errlen))) s->due = q.now + 1000; else rc = w; }
        rs_room(s);
    }
    s->inside = 0; s->d->sys--;
    VCOL_UNLOCK(&s->mu);
    if (a != few) free(a);
    return rc;
}
int vdb_key_run(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, int late, char *err, size_t errlen) {
    VlogHook c_ = vlog_in(VCOL_OP_STATEMENT, VCOL_SUB_KEY, err, errlen);
    int rc_ = vdb_key_run_go(c, argc, argv, len, reply, late, err, errlen);
    char shape[24];
    if (c_.on && !c_.was && argc && argv) c_.what = rs_shape(argv[0], len ? len[0] : strlen(argv[0]), shape, sizeof shape);
    VLOG_DONE(c_, rc_, c && c->st && c->st->d ? c->st->d->file : NULL, 0);
    return rc_;
}
static uint64_t rs_moved(VdbKeys *s) { if (!s->holds) return vdb_data_version(s->d); VCOL_LOCK(&s->mu, "keys"); uint64_t v = s->clock; VCOL_UNLOCK(&s->mu); return v; }
static int vdb_key_go(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, char *err, size_t errlen) {
    VdbKeys *s = c ? c->st : NULL; uint64_t was = 0; int64_t look = 0; int rc; uint32_t nap = 1;
    if (s) was = rs_moved(s);
    rc = vdb_key_run(c, argc, argv, len, reply, 0, err, errlen);
    while (rc == 1) {
        int64_t left = c->until ? c->until - vu_now_ms() : 1000;
        if (left <= 0 || v9_told(c->st->d->stop)) return vdb_key_run(c, argc, argv, len, reply, 1, err, errlen);
        v9_sleep_ms(left < nap ? (uint32_t)left : nap); if (nap < 20) nap *= 2;
        uint64_t v = rs_moved(s); int64_t now = vu_now_ms();
        if (v == was && now < look) continue;          /* nothing was written since */
        was = v; look = now + 250;
        rc = vdb_key_run(c, argc, argv, len, reply, 0, err, errlen);
    }
    if (rc >= 0 && c->st->holds && c->st->o.sync == VDB_R_ALWAYS) rc = vdb_key_flush(c->st, err, errlen);
    return rc;
}
int vdb_key(VdbKeyConn *c, uint32_t argc, const char *const *argv, const uint64_t *len, WJBuf *reply, char *err, size_t errlen) {
    if (vd_gate && argc && argv && argv[0]) {                          /* the name and the word behind it: no name is longer */
        char w[132]; size_t m = 0;
        for (uint32_t k = 0; k < 2 && k < argc && argv[k]; k++) { size_t z = len ? (size_t)len[k] : strlen(argv[k]); if (k) w[m++] = ' '; if (z > 64) z = 64; memcpy(w + m, argv[k], z); m += z; }
        const int no = vd_gate(3, w, m, err, errlen); if (no) return no;
    }
    VlogHook c_ = vlog_in(VCOL_OP_STATEMENT, VCOL_SUB_KEY, err, errlen);
    HST_ENTER(c && c->st ? c->st->d : NULL, NULL, 'K');
    int rc_ = vdb_key_go(c, argc, argv, len, reply, err, errlen);
    HST_LEAVE();
    char shape[24];
    if (c_.on && !c_.was && argc && argv) c_.what = rs_shape(argv[0], len ? len[0] : strlen(argv[0]), shape, sizeof shape);
    VLOG_DONE(c_, rc_, c && c->st && c->st->d ? c->st->d->file : NULL, 0);
    return rc_;
}

/* ================================================================ 12. an append-only file, by running it */

typedef struct { Cv *c; VdbKeys s; RD *use; int multi; int64_t now; WJBuf *arg; uint32_t argc, acap; uint64_t ncmd, expired; } Rd;
#define RD_NO(code, ...) vu_fail(r->c->err, r->c->errlen, (code), __VA_ARGS__)
static void rd_init(Rd *r, Cv *c) { memset(r, 0, sizeof *r); r->c = c; r->s.cv = c; r->s.holds = 1; r->s.max = UINT64_MAX; pthread_once(&rh_once, rh_first); }
static void rd_free(Rd *r) { rs_forget(&r->s); free(r->s.db); for (uint32_t k = 0; k < r->acap; k++) free(r->arg[k].p); free(r->arg); }
static void rd_lost(Rd *r, const char *what) {
    Cv *c = r->c;
    if (c->pass != 1) return;
    c->nother++;
    vu_s(&c->other, "-- "); vu_s(&c->other, what); vu_s(&c->other, ":");
    for (uint32_t k = 0; k < r->argc && k < 6; k++) { vu_s(&c->other, " "); uint64_t n = r->arg[k].n > 60 ? 60 : r->arg[k].n; if (wj_utf8(r->arg[k].p, n)) wj_quote(r->arg[k].p, n, 0, &c->other); else vu_s(&c->other, "?"); }
    vu_s(&c->other, "\n");
}
static int rd_run(Rd *r) {                                           /* one command, as the server wrote it down after it had worked */
    RA few[16], *a = r->argc > 16 ? (RA *)edit_xmalloc((size_t)r->argc * sizeof *a) : few; WJBuf o = {0}; int rc = VU_OK;
    for (uint32_t k = 0; k < r->argc; k++) a[k] = (RA){r->arg[k].p, r->arg[k].n};
    if (ra_is(a[0], "multi")) r->multi = 1; else if (ra_is(a[0], "exec")) r->multi = 0;
    else if (ra_is(a[0], "function") || ra_is(a[0], "script")) rd_lost(r, "not carried over");
    else {
        RQ q; memset(&q, 0, sizeof q); q.st = &r->s; q.db = rs_db(&r->s, r->use ? r->use->no : 0); q.a = a; q.n = r->argc; q.o = &o; q.now = r->now; q.in_exec = 1;
        const RCmd *f = rq_look(&q);
        if (f && !(f->flags & (RF_C | RF_FILE))) {
            if (f->flags & RF_W || f->f == rc_select || f->f == rc_publish || f->f == rc_ping || f->f == rc_ok) { r->s.writes = 1; if (f->f != rc_publish) f->f(&q); }
            r->use = rs_db(&r->s, q.db->no);
        } else if (!o.n) ro_err(&q, "ERR unknown command");
        if (q.bad) {
            int n = 0; while ((uint64_t)n < o.n && o.p[n] != '\r') n++;
            if (n > 40 && !memcmp(o.p, "-ERR an expiry counted", 22)) { rd_lost(r, "an expiry counted from a moment that the file does not say"); if (ra_is(a[0], "set") || ra_is(a[0], "setex") || ra_is(a[0], "psetex")) kp(&q, q.db, a[1], rs_val(a[ra_is(a[0], "set") ? 2 : 3].p, a[ra_is(a[0], "set") ? 2 : 3].n), INT64_MIN); }
            else if (!f) rc = RD_NO(VU_E_UNSUPPORTED, "command %llu, '%.*s', is not known here. BGREWRITEAOF, with aof-use-rdb-preamble set to no, makes a file of simple commands", VU_U(r->ncmd), (int)(a[0].n > 30 ? 30 : a[0].n), a[0].p);
            else rc = RD_NO(VU_E_DATA, "command %llu, '%s', does not fit what came before it: %.*s", VU_U(r->ncmd), f->name, n > 5 ? n - 5 : 0, (const char *)o.p + (n > 5 ? 5 : 0));
        }
    }
    if (a != few) free(a);
    free(o.p);
    return rc;
}
static int rd_line(CvIn *in, char sign, int64_t *v) {                /* *3\r\n */
    char b[24]; int n = 0, c = cv_get(in);
    if (c != sign) return -1;
    while ((c = cv_get(in)) >= 0 && c != '\r') { if (n == 23) return -1; b[n++] = (char)c; }
    return c != '\r' || cv_get(in) != '\n' || !n || !as_int((const uint8_t *)b, (uint64_t)n, v) ? -1 : 0;
}
static int rd_read(Rd *r, const char *path) {
    CvIn in;
    int rc = cv_open(&in, path, r->c->err, r->c->errlen);
    if (rc) return rc;
    while (!rc && cv_peek(&in, 0) >= 0) {
        int64_t n, m;
        r->ncmd++;
        if (cv_peek(&in, 0) == '#') {                                /* #TS:1700000000: when the next commands ran */
            char b[40]; int k = 0, c;
            while ((c = cv_get(&in)) >= 0 && c != '\n') if (k < 39 && c != '\r') b[k++] = (char)c;
            b[k] = 0;
            if (k > 4 && !strncmp(b, "#TS:", 4) && as_int((const uint8_t *)b + 4, (uint64_t)k - 4, &n) && n > 0 && n < INT64_MAX / 2000) r->now = n * 1000;
            r->ncmd--;
            continue;
        }
        if (rd_line(&in, '*', &n) || n < 1 || n > (64 << 20)) { rc = RD_NO(VU_E_CORRUPT, "%s: command %llu cannot be read (byte %llu)", path, VU_U(r->ncmd), VU_U(in.total)); break; }
        r->argc = 0;
        for (int64_t k = 0; k < n && !rc; k++) {
            if (r->argc == r->acap) { uint32_t c = r->acap * 2 + 16; r->arg = (WJBuf *)conv_xrealloc(r->arg, (size_t)c * sizeof *r->arg); memset(r->arg + r->acap, 0, (size_t)(c - r->acap) * sizeof *r->arg); r->acap = c; }
            WJBuf *a = &r->arg[r->argc++];
            a->n = 0;
            if (rd_line(&in, '$', &m) || m < 0) { rc = RD_NO(VU_E_CORRUPT, "%s: command %llu cannot be read (byte %llu)", path, VU_U(r->ncmd), VU_U(in.total)); break; }
            if ((uint64_t)m > r->c->max_value) { rc = RD_NO(VU_E_LIMIT, "%s: command %llu has a value of %lld bytes", path, VU_U(r->ncmd), (long long)m); break; }
            while (a->n < (uint64_t)m && cv_peek(&in, 0) >= 0) { uint64_t t = in.n - in.at < (uint64_t)m - a->n ? in.n - in.at : (uint64_t)m - a->n; wjb_put(a, in.p + in.at, t); in.at += t; in.total += t; }
            if (a->n < (uint64_t)m || cv_get(&in) != '\r' || cv_get(&in) != '\n') rc = RD_NO(VU_E_CORRUPT, "%s: it ends inside command %llu (redis-check-aof --fix cuts such a file)", path, VU_U(r->ncmd));
            wjb_put(a, "", 1); a->n--;                               /* never NULL */
        }
        if (!rc) rc = rd_run(r);
    }
    if (!rc && r->multi) rc = RD_NO(VU_E_CORRUPT, "%s: it ends inside a transaction (redis-check-aof --fix cuts such a file)", path);
    if (!rc && in.bad) rc = RD_NO(VU_E_CORRUPT, "%s: the compressed file is damaged or cut short", path);
    cv_close(&in);
    return rc;
}
/* key, type, expires, value of every key that is left. A key that is not UTF-8 is written as {"$b64":".."}, and so is one that looks like that */
static int rd_pass(Rd *r) {
    Cv *c = r->c;
    int rc = VU_OK;
    WJBuf name = {0}, v = {0}, e = {0};
    int64_t now = vu_now_ms();
    if (c->pass == 1) r->now = now; else now = r->now;               /* both passes leave out the same keys */
    for (uint32_t y = 0; y < r->s.ndb && !rc; y++) for (uint32_t q = 0; q < r->s.db[y].n && !rc; q++) {
        const RK *k = &r->s.db[y].k[q];
        char db[24];
        if (k->exp != INT64_MIN && k->exp <= now) { r->expired += c->pass == 1; continue; }
        snprintf(db, sizeof db, "db%d", r->s.db[y].no);
        if (!c->db || strcmp(c->db, db)) cv_db(c, db);
        CvTab *t = cv_tab(c, "keys");
        if (!t) {
            if (!(t = cv_new_tab(c, "keys"))) { rc = VU_E_DATA; break; }
            t->form = VDB_NOSQL;
            CvCol *x = cv_new_col(t, "key", "text", 0); x->not_null = 1;
            x = cv_new_col(t, "type", "nominal", 0); x->how = CC_LABEL; x->not_null = 1;
            for (int z = RD_STRING; z <= RD_STREAM; z++) cv_level(x, rd_word[z]);
            cv_new_col(t, "expires", "datetime", 7);
            x = cv_new_col(t, "value", "json", 0); x->as = v9_strdup("keys");
            vu_s(&t->key, "[\"key\"]");
        }
        name.n = v.n = e.n = 0;
        if (!wj_utf8(k->k.p, k->k.n) || (k->k.n > 8 && !memcmp(k->k.p, "{\"$b64\":", 8))) { vu_s(&name, "{\"$b64\":"); b64(k->k.p, k->k.n, &name); vu_s(&name, "}"); } else wjb_put(&name, k->k.p, k->k.n);
        rv_json(k->v, &v);
        if (k->exp != INT64_MIN) w5_iso(k->exp, 7, &e);
        if (t->skip) { t->rows += c->pass == 1; continue; }
        if ((rc = cv_cell(c, t, &t->c[0], CV_TEXT, name.p ? name.p : (const uint8_t *)"", name.n)) || (rc = cv_cell(c, t, &t->c[1], CV_TEXT, (const uint8_t *)rd_word[k->type], strlen(rd_word[k->type])))
            || (rc = cv_cell(c, t, &t->c[2], e.n ? CV_TEXT : CV_NULL, e.p, e.n)) || (rc = cv_cell(c, t, &t->c[3], CV_TEXT, v.p, v.n))) break;
        rc = cv_row_done(c, t);
    }
    r->expired += c->pass == 1 ? r->s.expired : 0;
    if (c->pass == 1 && r->expired) { c->nother++; vu_f(&c->other, "-- %llu keys had expired and were left out\n", VU_U(r->expired)); }
    free(name.p); free(v.p); free(e.p);
    return rc;
}

