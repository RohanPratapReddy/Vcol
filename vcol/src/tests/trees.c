/* Trees (SPEC 19.16): random ones and special ones there and back in every form of input and storage, one bad file for every rule (made from stored columns by hand, so that all
 * checksums are right), and many damaged at random the same way. The library and the independent checker must give the same verdict.
 *   trees [HOW_MANY [SEED [PART]]]      PART r: rules, inputs and special ones, t: random ones, l: large ones, d: damaged ones; else all */
#include "../backend/vcol.h"
#include "../backend/utils/utils.h"
#include "../backend/utils/statemachine/statemachine.h"
#include "../backend/utils/checks/check.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int bad_, good_;
#define CHECK(ok, ...) do { if (ok) good_++; else { bad_++; if (bad_ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rng(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static char path[300];
static char er[400];
#define LEN(s) (const uint8_t *)(s), (uint32_t)strlen(s)

/* a set of random trees in the hand of the caller */
typedef struct {
    uint64_t rows, total; uint8_t *valid; uint64_t *ends;
    int64_t *parent, *key, *num; uint64_t *slot; uint32_t *code; uint8_t *text; uint64_t *tend; uint8_t *nval;
    W5In kind, keys, f[2], in; W5TreeIn t;
} Set;
static void set_free(Set *s) { free(s->valid); free(s->ends); free(s->parent); free(s->key); free(s->num); free(s->slot); free(s->code); free(s->text); free(s->tend); free(s->nval); }
/* shape 0: any parent, 1: chain, 2: star, 3: deep. mixed: the nodes of a tree in any order */
static void set_make(Set *s, uint64_t rows, uint64_t most, int shape, int mixed, int many, int bfs) {
    static const uint8_t labels[] = "dirfilelink"; static const uint64_t lends[] = {3, 7, 11};
    memset(s, 0, sizeof *s);
    s->rows = rows; s->valid = malloc(rows + 1); s->ends = malloc(rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) { s->valid[r] = rng() % 8 != 0; uint64_t n = !s->valid[r] || rng() % 9 == 0 ? 0 : 1 + rng() % most; if (rows == 1) { s->valid[r] = 1; n = most; } s->ends[r] = s->total += n; }
    uint64_t n = s->total;
    s->parent = malloc(n * 8 + 8); s->key = malloc(n * 8 + 8); s->num = malloc(n * 8 + 8); s->slot = malloc(n * 8 + 8); s->code = malloc(n * 4 + 4); s->text = malloc(n * 12 + 1); s->tend = malloc(n * 8 + 8); s->nval = malloc(n + 1);
    uint64_t *mix = malloc(n * 8 + 8), tb = 0;
    for (uint64_t r = 0, a = 0; r < rows; a = s->ends[r++]) {
        uint64_t m = s->ends[r] - a;
        for (uint64_t i = 0; i < m; i++) mix[i] = i;
        for (uint64_t i = m; mixed && i > 1; i--) { uint64_t j = rng() % i, x = mix[i - 1]; mix[i - 1] = mix[j]; mix[j] = x; }
        for (uint64_t i = 0; i < m; i++) {
            uint64_t p = shape == 1 ? i - 1 : shape == 2 ? 0 : shape == 3 ? i - 1 - rng() % (i < 4 ? i ? i : 1 : 4) : i ? rng() % i : 0;
            s->parent[a + mix[i]] = !i || (many && rng() % 5 == 0) ? -1 : (int64_t)mix[p];
            s->slot[a + mix[i]] = 3 * mix[i] + rng() % 3;
        }
    }
    free(mix);
    for (uint64_t i = 0; i < n; i++) {
        s->key[i] = (int64_t)(i * 7919) - 5000; s->num[i] = (int64_t)(rng() % 100000); s->code[i] = (uint32_t)(rng() % 3); s->nval[i] = rng() % 6 != 0;
        if (s->nval[i]) tb += (uint64_t)sprintf((char *)s->text + tb, "n%llu", (unsigned long long)(rng() % 100000));
        s->tend[i] = tb;
    }
    s->kind = (W5In){.name = (const uint8_t *)"kind", .name_len = 4, .kind = W5I_LABELS, .rows = n, .codes = s->code, .lbytes = labels, .lends = lends, .nlevels = 3};
    s->keys = (W5In){.name = (const uint8_t *)"key", .name_len = 3, .kind = W5I_NUMBERS, .rows = n, .values = s->key, .nw = 8, .nk = 'i'};
    s->f[0] = (W5In){.name = (const uint8_t *)"size", .name_len = 4, .kind = W5I_NUMBERS, .rows = n, .values = s->num, .nw = 8, .nk = 'i'};
    s->f[1] = (W5In){.name = (const uint8_t *)"label", .name_len = 5, .kind = W5I_TEXT, .rows = n, .valid = s->nval, .bytes = s->text, .ends = s->tend};
    s->t = (W5TreeIn){.given = W5TREE_PARENT, .parent = s->parent, .kind = &s->kind, .key = &s->keys, .fields = s->f, .nfields = 2, .many = many, .bfs = bfs};
    s->in = (W5In){.name = (const uint8_t *)"tree", .name_len = 4, .kind = W5I_TREE, .rows = rows, .valid = s->valid, .ends = s->ends, .tree = &s->t};
}
static int put(const W5In *in, uint32_t n, int level) { W5Write w = {.level = level, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20}; remove(path); er[0] = 0; return w5_write(path, in, n, &w, er, sizeof er); }

/* what the library has against a column of any type, and the checker does not look at: it knows the core and the trees. Only these; a tree rule is never among them */
static const char *const OTHER[] = {"validity value is not 0 or 1", "a label that is not in the table", "bad ends column", "bad text column", "units are in the wrong row space", "bad column metadata", "bad label table",
    "bad validity column", "bad patch column", "two children of one kind", "an index needs unique values", "bad format column", "an index is out of range", "bad shape column", "bad index column", "bad document column"};
static uint64_t others;
/* both readers on a file. -> 1 both accept, 0 both refuse, -1 they differ */
/* the file at path through Arrow and written again: all rows at once, or as a stream of batches. ways: 1 whole, else rows of a batch */
static int through_arrow(uint64_t batch) {
    char q[600]; W5Write w = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    int rc = -1;
    snprintf(q, sizeof q, "%s.arrow", path); remove(q); er[0] = 0;
    if (batch == 1) {
        struct ArrowSchema sc; struct ArrowArray a;
        W5Many *s = w5set_open(path, 2, er, sizeof er);
        if (!s) return -1;
        rc = w5set_export_arrow(s, NULL, 0, 0, w5set_rows(s), &sc, &a, er, sizeof er);
        w5set_close(s);
        if (rc) return -1;
        rc = w5_write_arrow(q, &sc, &a, &w, er, sizeof er);
        sc.release(&sc); a.release(&a);
    } else {
        W5ScanOpt o = {.batch_rows = batch}; W5StreamOpt so = {.mode = W5SW_NEW}; struct ArrowArrayStream st;
        if (w5_arrow_stream(path, 2, 0, &o, 0, &st, er, sizeof er)) return -1;
        W5StreamWriter *sw = w5sw_open_opt(q, &w, &so, er, sizeof er);
        if (sw) { rc = w5sw_push_arrow_stream(sw, &st, er, sizeof er); if (!rc) rc = w5sw_finish(sw, NULL, er, sizeof er); else w5sw_abort(sw); }
        st.release(&st);
    }
    if (rc) return -1;
    remove(path);                                                      /* Windows renames nothing onto a file that is there */
    return rename(q, path);
}
static int both(const char *what, char *why) {
    char a[400] = "", b[400] = "";
    W5R *r = w5r_open(path, 0, 0, 2, a, sizeof a);
    int x = r && !w5r_verify(r, a, sizeof a);
    if (r) w5r_close(r);
    V5cFile *f = v5c_open(path, 0, 0, 2 | V5C_KNOWS, b, sizeof b);
    int y = f && !v5c_verify(f, b, sizeof b) && v5c_trees(f, b, sizeof b) >= 0;
    if (f) v5c_close(f);
    for (size_t k = 0; !x && y && k < sizeof OTHER / sizeof *OTHER; k++) if (strstr(a, OTHER[k])) { others++; return 0; }
    CHECK(x == y, "%s: library %s, checker %s", what, x ? "accepts" : a, y ? "accepts" : b);
    if (why) snprintf(why, 400, "%.180s | %.180s", a, b);
    return x == y ? x : -1;
}
/* what comes back is what went in */
static void same(const char *what, const Set *s, uint64_t start, uint64_t count) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    CHECK(r != NULL, "%s: %s", what, er);
    if (!r) return;
    W5Tree t;
    int rc = w5t_read(r, 0, start, count, 1, &t, er, sizeof er);
    CHECK(!rc, "%s: %s", what, er);
    if (rc) { w5r_close(r); return; }
    CHECK(t.rows == count && t.d.nfields == 2 && t.d.has_kind && t.d.has_key && t.bfs == s->t.bfs && t.many == s->t.many, "%s: form", what);
    const uint64_t base = start ? s->ends[start - 1] : 0;
    int ok = 1, shape = 1, data = 1, walk = 1;
    for (uint64_t q = 0, a = 0; q < count && ok; a = t.ends[q++]) {
        uint64_t f = start + q ? s->ends[start + q - 1] : 0, m = s->ends[start + q] - f;
        ok = t.ends[q] == s->ends[start + q] - base && (!t.valid || t.valid[q] == s->valid[start + q]);
        if (!ok) break;
        for (uint64_t i = 0; i < m; i++) {
            uint64_t o = t.order ? t.order[a + i] : i; int64_t p = t.parent[a + i];
            if (o >= m) { shape = 0; break; }
            shape &= s->parent[f + o] == (p < 0 ? -1 : t.order ? (int64_t)t.order[a + (uint64_t)p] : p) && t.depth[a + i] == (p < 0 ? 0 : t.depth[a + (uint64_t)p] + 1) && (!t.slot || t.slot[a + i] == s->slot[f + o]);
            data &= ((int64_t *)t.d.key.data)[a + i] == s->key[f + o] && ((int64_t *)t.d.fields[0].data)[a + i] == s->num[f + o] && (t.d.fields[1].valid ? t.d.fields[1].valid[a + i] : 1) == s->nval[f + o];
            uint64_t x = a + i ? t.d.fields[1].ends[a + i - 1] : 0, y = f + o ? s->tend[f + o - 1] : 0, l = t.d.fields[1].ends[a + i] - x;
            data &= l == s->tend[f + o] - y && !memcmp(t.d.fields[1].bytes + x, s->text + y, l);
        }
        if (m && m < 300) {                                           /* the steps: children of all nodes are all nodes but the roots, and the subtree holds them */
            uint64_t kids[300], sum = w5t_children(&t, q, UINT64_MAX, kids, 300);
            for (uint64_t i = 0; i < m; i++) {
                uint64_t c = w5t_children(&t, q, i, kids, 300), z = t.bfs ? 1 : 1;
                for (uint64_t k = 0; k < c; k++) { walk &= t.parent[a + kids[k]] == (int64_t)i; z += w5t_subtree(&t, q, kids[k]); }
                sum += c;
                walk &= t.bfs || z == w5t_subtree(&t, q, i);
            }
            walk &= sum == m;
        }
    }
    CHECK(ok && shape && data && walk, "%s: ends %d shape %d data %d steps %d", what, ok, shape, data, walk);
    w5t_free(&t);
    W5Val v;
    rc = w5r_values(r, 0, start, count, &v, er, sizeof er);           /* as JSON */
    CHECK(!rc && v.json, "%s: JSON: %s", what, er);
    if (!rc) w5v_free(&v);
    w5r_close(r);
}

/* ---- files made by hand from the stored columns */
typedef struct { W5B *b; W5Col *c; uint32_t n; W5Space *s; uint32_t ns; } Hand;
static int hand_open(Hand *h, const Set *s) {
    W5Opt o; w5_options(&o, 3, 100, 0, 0, 1, 0);
    memset(h, 0, sizeof *h);
    if (!(h->b = w5b_build(&s->in, 1, &o, NULL, 0, er, sizeof er))) return -1;
    h->c = w5b_cols(h->b, &h->n); h->s = w5b_spaces(h->b, &h->ns);
    return 0;
}
static int hand_write(Hand *h) {
    W5Opt o; w5_options(&o, 1, 100, 0, 0, 1, 0);
    remove(path);
    W5Enc *e = w5_enc_new(h->c, h->n, h->s, h->ns, &o, 1, 1u << 20);
    int rc = w5_enc_run(e) || w5_assemble(e, w5b_rows(h->b), w5b_content(h->b), NULL, 0, 0, NULL, 0, NULL, NULL, NULL, 0, path, er, sizeof er);
    w5_enc_free(e);
    return rc;
}
static W5Col *part(Hand *h, int role) { for (uint32_t i = 0; i < h->n; i++) if (h->c[i].parent == 0 && h->c[i].role == role) return &h->c[i]; return NULL; }
static uint64_t get(const W5Col *c, uint64_t i) { uint64_t v = 0; memcpy(&v, c->data.p + i * c->data.w, c->data.w); return v; }
static void set(W5Col *c, uint64_t i, uint64_t v) { memcpy(c->data.p + i * c->data.w, &v, c->data.w); }

/* a tree of 6 nodes: 0(1(2,3),4(5)). depth 0 1 2 2 1 2, link 0 1 1 2 4 1; breadth first: 0 1 4 2 3 5, link 0 1 2 2 3 3 */
static void small(Set *s, int bfs, int many, int structure, int reach, int slots) {
    static const int64_t up[6] = {-1, 0, 1, 1, 0, 4}; static const uint64_t sl[6] = {0, 2, 5, 9, 7, 1};
    set_make(s, 1, 6, 0, 0, many, bfs);
    memcpy(s->parent, up, sizeof up); memcpy(s->slot, sl, sizeof sl);
    s->t.structure = structure; s->t.reach = reach; if (slots) s->t.slot = s->slot;
}
enum { NOTHING, NUMBER, ROLE, SPACE, TAIL, TWICE, ELEM, DROP_NODES, LEVEL };
static void rule(const char *what, int bfs, int many, int structure, int reach, int slots, int how, int role, uint64_t at, uint64_t v, int want) {
    Set s; Hand h; char why[400];
    small(&s, bfs, many, structure, reach, slots);
    if (hand_open(&h, &s)) { CHECK(0, "%s: %s", what, er); set_free(&s); return; }
    W5Col *c = role < 0 ? &h.c[0] : part(&h, role);
    if (!c) CHECK(0, "%s: the part is not there", what);
    else {
        if (how == NUMBER) set(c, at, v);
        if (how == ROLE) c->role = (uint8_t)v;
        if (how == SPACE) c->space = (uint32_t)v;
        if (how == TAIL) c->tail[at] = (uint8_t)v;
        if (how == ELEM) { c->elem = c->dtype = (uint32_t)v; }
        if (hand_write(&h)) CHECK(want == 0, "%s: %s", what, er);      /* the writer itself does not take it */
        else { int got = both(what, why); CHECK(got == want, "%s: %s", what, got ? "accepted" : why); }
    }
    w5b_free(h.b); set_free(&s);
}
static void rules(void) {
    const int D = W5TREE_LEVELS, L = W5TREE_LINK;
    rule("whole, depth", 0, 0, D, 0, 1, NOTHING, -1, 0, 0, 1);
    rule("whole, link", 0, 0, L, 1, 1, NOTHING, -1, 0, 0, 1);
    rule("whole, bfs", 1, 0, L, 1, 1, NOTHING, -1, 0, 0, 1);
    rule("first node not a root", 0, 0, D, 0, 0, NUMBER, W5R_DEPTH, 0, 1, 0);
    rule("depth jumps", 0, 0, D, 0, 0, NUMBER, W5R_DEPTH, 1, 2, 0);
    rule("depth: second root", 0, 0, D, 0, 0, NUMBER, W5R_DEPTH, 4, 0, 0);
    rule("depth: second root allowed", 0, 1, D, 0, 0, NUMBER, W5R_DEPTH, 5, 0, 1);
    rule("link before the tree", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 1, 2, 0);
    rule("link of the first", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 0, 1, 0);
    rule("link: second root", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 4, 0, 0);
    rule("link: second root allowed", 0, 1, L, -1, 0, NUMBER, W5R_LINK, 4, 0, 1);
    rule("link to a closed node", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 5, 3, 0);
    rule("link to a closed leaf", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 4, 2, 0);
    rule("link to an open node", 0, 0, L, -1, 0, NUMBER, W5R_LINK, 5, 5, 1);
    rule("bfs: parents fall", 1, 0, L, -1, 0, NUMBER, W5R_LINK, 5, 5, 0);
    rule("bfs: root late", 1, 1, L, -1, 0, NUMBER, W5R_LINK, 3, 0, 0);
    rule("bfs: two roots first", 1, 1, L, -1, 0, NUMBER, W5R_LINK, 1, 0, 1);
    rule("reach too large", 0, 0, L, 1, 0, NUMBER, W5R_REACH, 1, 4, 0);
    rule("reach too small", 0, 0, L, 1, 0, NUMBER, W5R_REACH, 5, 0, 0);
    rule("bfs: reach", 1, 0, L, 1, 0, NUMBER, W5R_REACH, 3, 5, 0);
    rule("slots equal", 0, 0, D, 0, 1, NUMBER, W5R_SLOT, 3, 5, 0);
    rule("slots fall", 0, 0, D, 0, 1, NUMBER, W5R_SLOT, 4, 1, 0);
    rule("slots with a gap", 0, 0, D, 0, 1, NUMBER, W5R_SLOT, 4, 200, 1);
    rule("old number twice", 1, 0, L, 0, 0, NUMBER, W5R_ORDER, 2, 1, 0);
    rule("old number too large", 1, 0, L, 0, 0, NUMBER, W5R_ORDER, 2, 6, 0);
    rule("a key twice", 0, 0, D, 0, 0, NUMBER, W5R_KEY, 3, (uint64_t)-5000, 0);
    rule("nodes in no tree", 0, 0, D, 0, 0, NUMBER, W5R_ENDS, 0, 5, 0);
    rule("more nodes than there are", 0, 0, D, 0, 0, NUMBER, W5R_ENDS, 0, 7, 0);
    rule("settings: version", 0, 0, D, 0, 0, TAIL, -1, 9, '2', 0);
    rule("settings: order", 0, 0, D, 0, 0, TAIL, -1, 22, 'x', 0);
    rule("bfs with depth", 0, 0, D, 0, 0, TAIL, -1, 22, 'b', 0);
    rule("no link", 0, 0, L, -1, 0, ROLE, W5R_LINK, 0, W5R_SLOT, 0);
    rule("reach beside depth", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, W5R_REACH, 0);
    rule("link and depth", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, W5R_LINK, 0);
    rule("a part a tree has not: units", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, W5R_UNITS, 0);
    rule("a part a tree has not: shape", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, W5R_SHAPE, 0);
    rule("a role nobody knows", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, 20, 0);
    rule("a number as a kind", 0, 0, D, 0, 1, ROLE, W5R_SLOT, 0, W5R_KIND, 0);
    rule("kind twice", 0, 0, D, 0, 1, ROLE, W5R_KEY, 0, W5R_KIND, 0);
    rule("signed depth", 0, 0, D, 0, 0, ELEM, W5R_DEPTH, 0, 0x40, 0);
    rule("not a tree: parts of one elsewhere", 0, 0, D, 0, 0, ELEM, -1, 0, 0, 0);
}
/* any number of any part, any role: the two must agree, and nothing may break */
static void damaged(uint64_t many) {
    uint64_t taken = 0;
    char why[400], name[60];
    for (uint64_t k = 0; k < many; k++) {
        Set s; Hand h;
        const int bfs = rng() % 3 == 0, link = bfs || rng() % 2;
        set_make(&s, 1 + rng() % 6, 1 + rng() % 40, (int)(rng() % 4), (int)(rng() % 2), rng() % 2, bfs);
        if (rng() % 2) s.t.slot = s.slot;
        if (rng() % 3 == 0) s.t.key = &s.f[1], s.f[1].valid = s.nval;
        s.t.structure = link ? W5TREE_LINK : W5TREE_LEVELS; s.t.reach = link && rng() % 2;
        if (hand_open(&h, &s)) { set_free(&s); continue; }              /* texts that stand twice: no keys */
        for (int z = 1 + (int)(rng() % 2); z--;) {
            W5Col *c = &h.c[rng() % h.n];
            for (int g = 0; g < 4 && c->parent; g++) c = &h.c[rng() % h.n];      /* a part of the tree more often than one of its fields */
            const uint64_t what = rng() % 24;
            if (what == 0) c->role = (uint8_t)(rng() % 34);
            else if (what == 1) {                                      /* another space; the writer needs a row of data for each of its rows */
                const uint32_t v = (uint32_t)(rng() % h.ns);
                if (h.s[v].rows <= h.s[c->space].rows && !c->ndims) { c->space = v; c->rows = h.s[v].rows; if (c->has_data) c->data.n = c->rows; }
            }
            else if (what == 2 && c->tail_len) c->tail[rng() % c->tail_len] ^= (uint8_t)(1u << rng() % 7);
            else if (what == 3) c->nulls = rng() % 2;
            else if (what == 4 && c->parent != W5_NONE) c->parent = (uint32_t)(rng() % (uint64_t)(c - h.c));
            else if (c->has_data && c->data.n) { uint64_t at = rng() % c->data.n, v = get(c, at); set(c, at, rng() % 3 == 0 ? rng() % 50 : rng() % 2 ? v + 1 : v - 1); }
        }
        snprintf(name, sizeof name, "damaged %llu", (unsigned long long)k);
        if (!hand_write(&h)) {
            int got = both(name, why);
            taken += got == 1;
            if (got == 1) { W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Val v; if (r && !w5r_values(r, 0, 0, w5r_rows(r), &v, er, sizeof er)) w5v_free(&v); if (r) w5r_close(r); }
        }
        w5b_free(h.b); set_free(&s);
    }
    printf("damaged: %llu, still whole trees: %llu, refused for something else than its trees: %llu\n", (unsigned long long)many, (unsigned long long)taken, (unsigned long long)others);
}
static void refused(const char *what, Set *s, const char *why) {
    int rc = put(&s->in, 1, 1);
    CHECK(rc && strstr(er, why), "%s: %s", what, rc ? er : "accepted");
}
static void inputs(void) {
    Set s;
    small(&s, 0, 0, 0, 0, 0); s.parent[2] = 3; s.parent[3] = 2; refused("a circle", &s, "circle"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.parent[2] = 2; refused("its own parent", &s, "circle"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.parent[0] = 5; refused("no root", &s, "no root"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.parent[3] = -1; refused("two roots", &s, "second root"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.parent[3] = 6; refused("parent outside", &s, "no parent 6"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.parent[3] = -2; refused("parent -2", &s, "no parent -2"); set_free(&s);
    small(&s, 0, 0, 0, 0, 1); s.slot[2] = 9; refused("slot twice", &s, "same slot"); set_free(&s);
    small(&s, 0, 0, 0, 0, 1); s.slot[2] = UINT64_MAX; refused("slot too large", &s, "too large"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.key[4] = s.key[1]; refused("key twice", &s, "key of node 1"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.f[1].name = s.f[0].name; s.f[1].name_len = 4; refused("field twice", &s, "twice"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.f[1].rows = 5; refused("field too short", &s, "5 rows for 6 nodes"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0); s.valid[0] = 0; refused("null with nodes", &s, "a null has nodes"); set_free(&s);
    small(&s, 1, 0, W5TREE_LEVELS, 0, 0); refused("depth breadth first", &s, "depth first"); set_free(&s);
    small(&s, 0, 0, 0, 0, 0);
    W5Write w = {.level = -1, .safe = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    CHECK(w5_write(path, &s.in, 1, &w, er, sizeof er) && strstr(er, "trees"), "a safe file with trees: %s", er);
    set_free(&s);
}
static void json(const char *what, const char *want) {
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er);
    W5Val v;
    int rc = !r || w5r_values(r, 0, 0, 1, &v, er, sizeof er);
    CHECK(!rc, "%s: %s", what, er);
    if (!rc) { CHECK(v.ends[0] == strlen(want) && !memcmp(v.bytes, want, v.ends[0]), "%s: %.*s", what, (int)v.ends[0], (const char *)v.bytes); w5v_free(&v); }
    if (r) w5r_close(r);
}
static void special(void) {
    Set s;
    small(&s, 0, 0, 0, 0, 0);
    s.t.key = NULL; s.t.nfields = 1; for (int i = 0; i < 6; i++) { s.num[i] = i; s.code[i] = i < 2; }
    s.f[0].name = (const uint8_t *)"kind"; s.f[0].name_len = 4;         /* a field with the name of a part */
    CHECK(!put(&s.in, 1, 3), "small: %s", er); CHECK(both("small", NULL) == 1, "small");
    json("small", "{\"$kind\":\"file\",\"kind\":0,\"children\":[{\"$kind\":\"file\",\"kind\":1,\"children\":[{\"$kind\":\"dir\",\"kind\":2},{\"$kind\":\"dir\",\"kind\":3}]},{\"$kind\":\"dir\",\"kind\":4,\"children\":[{\"$kind\":\"dir\",\"kind\":5}]}]}");
    /* a tree in a tree: every node of the outer one has one */
    Set o; small(&o, 1, 0, 0, 0, 0);
    uint64_t in_ends[6] = {6, 6, 6, 6, 6, 6}; uint8_t in_ok[6] = {1, 0, 1, 1, 1, 1};
    W5In inner = s.in; inner.name = (const uint8_t *)"inner"; inner.name_len = 5; inner.rows = 6; inner.ends = in_ends; inner.valid = in_ok;
    o.t.kind = o.t.key = NULL; o.t.fields = &inner; o.t.nfields = 1;
    CHECK(!put(&o.in, 1, 3), "tree in a tree: %s", er); CHECK(both("tree in a tree", NULL) == 1, "tree in a tree");
    json("tree in a tree", "{\"inner\":{\"$kind\":\"file\",\"kind\":0,\"children\":[{\"$kind\":\"file\",\"kind\":1,\"children\":[{\"$kind\":\"dir\",\"kind\":2},{\"$kind\":\"dir\",\"kind\":3}]},{\"$kind\":\"dir\",\"kind\":4,\"children\":[{\"$kind\":\"dir\",\"kind\":5}]}]},"
         "\"children\":[{\"inner\":null,\"children\":[{\"inner\":[]},{\"inner\":[]}]},{\"inner\":[],\"children\":[{\"inner\":[]}]}]}");
    set_free(&o); set_free(&s);
    /* two children: 0(-, 1(2, 3)) */
    small(&s, 0, 0, 0, 0, 0);
    s.ends[0] = 4; for (int j = 0; j < 2; j++) s.f[j].rows = 4;
    s.keys.rows = s.kind.rows = 4;
    int64_t left[4] = {-1, 2, -1, -1}, right[4] = {1, 3, -1, -1};
    s.t.given = W5TREE_CHILDREN; s.t.left = left; s.t.right = right; s.t.kind = NULL; s.t.nfields = 0; for (int i = 0; i < 4; i++) s.key[i] = 10 + i;
    CHECK(!put(&s.in, 1, 3), "left and right: %s", er); CHECK(both("left and right", NULL) == 1, "left and right");
    json("left and right", "{\"id\":10,\"slot\":0,\"children\":[{\"id\":11,\"slot\":1,\"children\":[{\"id\":12,\"slot\":0},{\"id\":13,\"slot\":1}]}]}");
    right[2] = 3; refused("two parents", &s, "two parents");
    set_free(&s);
    /* no rows at all; no nodes at all */
    set_make(&s, 0, 1, 0, 0, 0, 0); CHECK(!put(&s.in, 1, 3), "no rows: %s", er); CHECK(both("no rows", NULL) == 1, "no rows"); set_free(&s);
    set_make(&s, 3, 1, 0, 0, 0, 0); for (int i = 0; i < 3; i++) { s.ends[i] = 0; s.valid[i] = i != 1; } s.kind.rows = s.keys.rows = s.f[0].rows = s.f[1].rows = 0;
    CHECK(!put(&s.in, 1, 3), "no nodes: %s", er); CHECK(both("no nodes", NULL) == 1, "no nodes"); json("no nodes", "[]"); set_free(&s);
    /* sorted by another column: the trees go along; and changes are refused with a clear word */
    set_make(&s, 50, 20, 0, 1, 0, 0);
    int64_t *k = malloc(50 * 8); for (int i = 0; i < 50; i++) k[i] = 50 - i;
    W5In two[2] = {s.in, {.name = (const uint8_t *)"n", .name_len = 1, .kind = W5I_NUMBERS, .rows = 50, .values = k, .nw = 8, .nk = 'i'}};
    W5Write w = {.level = 3, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20, .cluster_by = (const uint8_t *)"n", .cluster_len = 1};
    remove(path); CHECK(!w5_write(path, two, 2, &w, er, sizeof er), "clustered: %s", er); CHECK(both("clustered", NULL) == 1, "clustered");
    W5R *r = w5r_open(path, 0, 0, 2, er, sizeof er); W5Tree t;
    if (r && !w5t_read(r, 0, 0, 50, 1, &t, er, sizeof er)) { int ok = 1; for (int q = 0; q < 50; q++) ok &= t.ends[q] - (q ? t.ends[q - 1] : 0) == s.ends[49 - q] - (q < 49 ? s.ends[48 - q] : 0); CHECK(ok, "clustered: order"); w5t_free(&t); }
    else CHECK(0, "clustered: %s", er);
    if (r) w5r_close(r);
    free(k);
    /* more rows and changes; changes.c looks at them closely */
    CHECK(!put(&s.in, 1, 1), "before changes: %s", er);
    W5Write ap = {.level = 1, .threads = 1, .read_speed = 100, .partition_rows = 1u << 20};
    CHECK(!w5_append(path, &s.in, 1, &ap, NULL, er, sizeof er), "append: %s", er);
    Set one; set_make(&one, 1, 5, 0, 0, 0, 0);
    CHECK(!w5_update(path, 3, &one.in, 1, &ap, er, sizeof er), "update: %s", er);
    set_free(&one);
    W5Many *m = w5set_open(path, 2, er, sizeof er);
    W5Val v;
    CHECK(m && !w5set_verify(m, er, sizeof er) && w5set_rows(m) == 100, "after changes: %s", er);
    if (m && !w5set_values(m, 0, 40, 60, &v, er, sizeof er)) { CHECK(v.rows == 60 && v.json, "rows of two pieces"); w5v_free(&v); } else CHECK(0, "rows of two pieces: %s", er);
    if (m) w5set_close(m);
    CHECK(!w5_delete(path, 0, 1, &ap, er, sizeof er), "delete: %s", er);
    CHECK(!w5_compact(path, &ap, er, sizeof er), "compact: %s", er);
    VuReport rep;
    CHECK(!vu_validate(path, NULL, NULL, &rep, er, sizeof er) && rep.ok && rep.rows == 99, "validate: %s", rep.json.p ? (const char *)rep.json.p : er);      /* what vcol verify asks; it reads in batches */
    vu_report_free(&rep);
    set_free(&s);
}
#ifndef TREES_NO_MAIN
static void large(const char *what, uint64_t n, int shape, int bfs, int mixed) {
    Set s;
    set_make(&s, 1, n, shape, mixed, 0, bfs);
    CHECK(!put(&s.in, 1, 1), "%s: %s", what, er);
    CHECK(both(what, NULL) == 1, "%s", what);
    same(what, &s, 0, 1);
    set_free(&s);
}
int main(int n, char **a) {
    const uint64_t many = n > 1 ? strtoull(a[1], NULL, 0) : 1500;
    if (n > 2) rs = strtoull(a[2], NULL, 0) * 2654435761u + 1;
    snprintf(path, sizeof path, "%s/trees_%d.vcol", getenv("TMPDIR") ? getenv("TMPDIR") : ".", (int)getpid());
    const char *of = n > 3 ? a[3] : "rtld";
    if (strchr(of, 'r')) { rules(); CHECK(!others, "a rule that the checker did not see"); inputs(); special(); }
    for (uint64_t k = 0; strchr(of, 't') && k < many / 5; k++) {
        Set s; char what[80];
        const int bfs = (int)(k % 2), st = bfs ? 0 : (int)(k / 2 % 3);
        set_make(&s, 1 + rng() % 60, 1 + rng() % 60, (int)(k % 4), (int)(k / 4 % 2), (int)(k / 8 % 2), bfs);
        if (k / 16 % 2) s.t.slot = s.slot;
        s.t.structure = st; s.t.reach = st == W5TREE_LEVELS ? 0 : (int)(k / 3 % 3) - 1;
        snprintf(what, sizeof what, "random %llu", (unsigned long long)k);
        CHECK(!put(&s.in, 1, k % 7 ? 1 : 9), "%s: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s", what);
        same(what, &s, 0, s.rows);
        uint64_t at = rng() % s.rows;
        same(what, &s, at, 1 + rng() % (s.rows - at));
        CHECK(!through_arrow(1 + k % 5 * 7), "%s, through Arrow: %s", what, er);
        CHECK(both(what, NULL) == 1, "%s, through Arrow", what);
        same(what, &s, 0, s.rows);
        set_free(&s);
    }
    if (strchr(of, 'l')) {
    large("a chain", 1000000, 1, 0, 0); large("a chain, breadth first", 300000, 1, 1, 0); large("a star", 300000, 2, 0, 1); large("any", 300000, 0, 0, 1); large("any, breadth first", 300000, 0, 1, 1); large("deep", 65536, 3, 0, 1);
    }
    if (strchr(of, 'd')) damaged(many);
    remove(path);
    printf("trees: %d checks, %d failed\n", good_ + bad_, bad_);
    return bad_ != 0;
}
#endif
