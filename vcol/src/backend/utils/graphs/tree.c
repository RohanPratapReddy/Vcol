/* utils/graphs/tree.c: trees as values of a column (SPEC 19.16): from the arrays of a caller to stored columns, and back. Part of vcol.c, which includes it after the writer
 * and the reader. Nothing here calls itself: a chain of a million nodes is a tree like any other. */
#include "graph.h"

#define TREE_TOP (1ull << 40)                                          /* a tree has fewer nodes */
#define TREE_CHUNK 65536                                               /* up to here a tree is read whole and has depth; above it link and reach */
static int tree_text(char out[80], int bfs, int many) { return snprintf(out, 80, "{\"tree\": 1, \"order\": \"%s\", \"roots\": \"%s\"}", bfs ? "bfs" : "dfs", many ? "many" : "one"); }

/* ---------------------------------------------------------------- writing */

typedef struct { const W5In *c; } TreeKeys;
static int tree_key_cmp(const W5In *c, uint64_t a, uint64_t b) {
    if (c->kind != W5I_TEXT) return memcmp((const uint8_t *)c->values + 8 * a, (const uint8_t *)c->values + 8 * b, 8);
    uint64_t sa = a ? c->ends[a - 1] : 0, sb = b ? c->ends[b - 1] : 0, la = c->ends[a] - sa, lb = c->ends[b] - sb;
    return la != lb ? (la < lb ? -1 : 1) : la ? memcmp(c->bytes + sa, c->bytes + sb, la) : 0;
}
static int tree_key_sort(const void *x, const void *y, void *p) { return tree_key_cmp(((const TreeKeys *)p)->c, *(const uint64_t *)x, *(const uint64_t *)y); }
static int tree_slot_sort(const void *x, const void *y, void *p) {
    const uint64_t *s = (const uint64_t *)p, a = *(const uint64_t *)x, b = *(const uint64_t *)y;
    return s[a] != s[b] ? (s[a] < s[b] ? -1 : 1) : (a > b) - (a < b);
}
/* one of the columns with the shape of the tree, in the smallest type that holds it */
static void tree_part(W5B *b, uint32_t i, uint32_t space, const char *label, uint8_t role, const uint64_t *v, uint64_t n) {
    uint64_t top = 0;
    for (uint64_t k = 0; k < n; k++) if (v[k] > top) top = v[k];
    int w = top < 256 ? 1 : top < 65536 ? 2 : top <= UINT32_MAX ? 4 : 8;
    W5A x = owned(b, n, w, 'u');
    for (uint64_t k = 0; k < n; k++) memcpy(x.p + k * (uint64_t)w, &v[k], (size_t)w);
    uint32_t nl;
    const uint8_t *nm = kid(b, i, label, (uint32_t)strlen(label), &nl);
    add_data(b, nm, nl, w == 8 ? 0x53 : (uint32_t)width_code(w), i, space, role, x);
}

/* kinds, keys and fields: what nodes and edges have beside their place in a tree or a graph. what: "node" or "edge" */
static int part_inputs(W5B *b, const W5In *in, const char *what, const W5In *kind, const W5In *key, const W5In *fields, uint32_t nfields, uint64_t total) {
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    if (nfields && !fields) return bld_fail(b, "column '%.*s': no fields given", cl, in->name);
    if (kind) {
        if (kind->kind != W5I_LABELS || kind->rows != total) return bld_fail(b, "column '%.*s': the kinds of %ss are labels, one for each %s", cl, in->name, what, what);
        for (uint64_t k = 0; kind->valid && k < total; k++) if (!kind->valid[k]) return bld_fail(b, "column '%.*s': %s %llu has no kind", cl, in->name, what, (unsigned long long)k);
    }
    if (key && (key->rows != total || !(key->kind == W5I_TEXT || (key->kind == W5I_NUMBERS && key->nw == 8 && (key->nk == 'i' || key->nk == 'u')))))
        return bld_fail(b, "column '%.*s': the keys of %ss are 64 bit whole numbers or texts, one for each %s", cl, in->name, what, what);
    for (uint32_t j = 0; j < nfields; j++) {
        const W5In *f = &fields[j];
        if (f->rows != total) return bld_fail(b, "column '%.*s': a field has %llu rows for %llu %ss", cl, in->name, (unsigned long long)f->rows, (unsigned long long)total, what);
        if (!f->name_len || f->name_len > 60000 || memchr(f->name, 0, f->name_len) || !wj_utf8(f->name, f->name_len)) return bld_fail(b, "column '%.*s': bad name of a field", cl, in->name);
        for (uint32_t q = 0; q < j; q++) if (fields[q].name_len == f->name_len && !memcmp(fields[q].name, f->name, f->name_len)) return bld_fail(b, "column '%.*s': a field is given twice", cl, in->name);
    }
    return 0;
}
/* 1: two of rows a .. a + m have one key: *x < *y. sort: room for m numbers */
static int part_twice(const W5In *key, uint64_t a, uint64_t m, uint64_t *sort, uint64_t *x, uint64_t *y) {
    TreeKeys c = {key};
    uint64_t n = 0;
    for (uint64_t i = 0; i < m; i++) if (!key->valid || key->valid[a + i]) sort[n++] = a + i;
    v9_qsort_r(sort, n, 8, tree_key_sort, &c);
    for (uint64_t i = 1; i < n; i++) if (!tree_key_cmp(key, sort[i - 1], sort[i])) { const uint64_t p = sort[i - 1], q = sort[i]; *x = p < q ? p : q; *y = p < q ? q : p; return 1; }
    return 0;
}
/* the columns of these. old: the row of the caller that each row was, or NULL */
static int part_columns(W5B *b, uint32_t i, uint32_t space, const W5In *kind, const W5In *key, const W5In *fields, uint32_t nfields, const uint64_t *old, const uint64_t *ends, uint64_t rows, int find) {
    for (uint32_t j = 0; j < nfields + 2; j++) {
        const W5In *f = j == 0 ? kind : j == 1 ? key : &fields[j - 2];
        if (!f) continue;
        W5In x = *f;
        At a;
        if (old && w5b_permute(f, old, &x, &b->bld_keep, b->err, b->errlen)) return -1;
        a.name = j == 0 ? kid(b, i, "kind", 4, &a.nl) : j == 1 ? kid(b, i, "key", 3, &a.nl) : kid(b, i, (const char *)f->name, f->name_len, &a.nl);
        a.parent = i; a.space = space; a.role = j == 0 ? W5R_KIND : j == 1 ? W5R_KEY : W5R_VALUES;
        x.name = a.name; x.name_len = a.nl;
        if (column_in(b, &x, &a) < 0 || (j == 1 && ids_write(b, i, &x, ends, rows, find))) return -1;
    }
    runs_in(b, i, space);
    return 0;
}

#define TREE_NO(...) do { bld_fail(b, __VA_ARGS__); goto out; } while (0)
#define AT_ROW "column '%.*s', row %llu, node %llu: "
#define WHERE(i_) cl, in->name, (unsigned long long)r, (unsigned long long)(i_)
static int tree_col(W5B *b, const W5In *in, const At *at) {
    const W5TreeIn *t = in->tree;
    const int cl = (int)(in->name_len > 200 ? 200 : in->name_len);
    const uint64_t rows = in->rows, none = UINT64_MAX;
    if (!t || (rows && !in->ends)) return bld_fail(b, "column '%.*s': no trees given", cl, in->name);
    uint64_t total = 0, big = 0;
    for (uint64_t r = 0; r < rows; r++) {
        if (in->ends[r] < total) return bld_fail(b, "column '%.*s': ends go back", cl, in->name);
        uint64_t m = in->ends[r] - total;
        if (m && in->valid && !in->valid[r]) return bld_fail(b, "column '%.*s', row %llu: a null has nodes", cl, in->name, (unsigned long long)r);
        if (m >= TREE_TOP) return bld_fail(b, "column '%.*s', row %llu: too many nodes", cl, in->name, (unsigned long long)r);
        if (m > big) big = m;
        total = in->ends[r];
    }
    if (t->given < W5TREE_PARENT || t->given > W5TREE_CHILDREN || (total && (t->given == W5TREE_PARENT ? !t->parent : t->given == W5TREE_DEPTH ? !t->depth : !t->left || !t->right)))
        return bld_fail(b, "column '%.*s': parent, depth or left and right must say what the trees are", cl, in->name);
    if (t->given == W5TREE_CHILDREN && t->slot) return bld_fail(b, "column '%.*s': left and right are the slots already", cl, in->name);
    if (t->structure < W5TREE_AUTO || t->structure > W5TREE_LEVELS || (t->structure == W5TREE_LEVELS && (t->bfs || t->reach > 0)))
        return bld_fail(b, "column '%.*s': depth goes with trees that are stored depth first and without the jump table", cl, in->name);
    if (part_inputs(b, in, "node", t->kind, t->key, t->fields, t->nfields, total)) return -1;

    int rc = -1, moved = 0;
    const int slots = t->slot || t->given == W5TREE_CHILDREN;
    uint64_t *old = (uint64_t *)w5_alloc(total * 8 + 8), *num = (uint64_t *)w5_alloc(big * 8 + 8), *first = (uint64_t *)w5_alloc((big + 1) * 8), *next = (uint64_t *)w5_alloc(big * 8 + 8);      /* old: by new row, the row it was */
    int64_t *par = (int64_t *)w5_alloc(big * 8 + 8);
    uint64_t *link = (uint64_t *)w5_alloc(total * 8 + 8), *depth = (uint64_t *)w5_alloc(total * 8 + 8), *reach = NULL, *sort = NULL, *slot = NULL, *tmp = NULL;
    if (slots || t->key) sort = (uint64_t *)w5_alloc(big * 8 + 8);
    if (slots) slot = (uint64_t *)w5_alloc(big * 8 + 8);
    for (uint64_t r = 0, a = 0; r < rows; a = in->ends[r++]) {
        const uint64_t m = in->ends[r] - a;
        if (!m) continue;
        /* the parent of every node */
        if (t->given == W5TREE_PARENT) {
            for (uint64_t i = 0; i < m; i++) {
                int64_t p = t->parent[a + i];
                if (p < -1 || (p >= 0 && (uint64_t)p >= m)) TREE_NO(AT_ROW "there is no parent %lld", WHERE(i), (long long)p);
                par[i] = p;
            }
        } else if (t->given == W5TREE_DEPTH) {                          /* first[d]: the last node with depth d */
            for (uint64_t i = 0; i < m; i++) {
                uint64_t d = t->depth[a + i];
                if (d > (i ? (uint64_t)t->depth[a + i - 1] + 1 : 0)) TREE_NO(AT_ROW "depth %llu has no parent before it", WHERE(i), (unsigned long long)d);
                par[i] = d ? (int64_t)first[d - 1] : -1;
                first[d] = i;
            }
        } else {
            for (uint64_t i = 0; i < m; i++) { par[i] = -1; slot[i] = 0; }
            for (uint64_t i = 0; i < m; i++) for (int s = 0; s < 2; s++) {
                int64_t c = (s ? t->right : t->left)[a + i];
                if (c == -1) continue;
                if (c < -1 || (uint64_t)c >= m) TREE_NO(AT_ROW "there is no child %lld", WHERE(i), (long long)c);
                if (par[c] != -1) TREE_NO(AT_ROW "it has two parents", WHERE(c));
                par[c] = (int64_t)i; slot[c] = (uint64_t)s;
            }
            for (uint64_t i = 0, k = 0; i < m; i++) if (par[i] < 0) slot[i] = k++;
        }
        if (t->slot) {
            memcpy(slot, t->slot + a, m * 8);
            for (uint64_t i = 0; i < m; i++) if (slot[i] == none) TREE_NO(AT_ROW "the slot is too large", WHERE(i));
        }
        /* children in order: lists, filled from the back. first[m]: the roots */
        for (uint64_t i = 0; i <= m; i++) first[i] = none;
        if (slots) { for (uint64_t i = 0; i < m; i++) sort[i] = i; v9_qsort_r(sort, m, 8, tree_slot_sort, slot); }
        for (uint64_t k = m; k--;) {
            uint64_t i = slots ? sort[k] : k, p = par[i] < 0 ? m : (uint64_t)par[i];
            next[i] = first[p]; first[p] = i;
            if (slots && next[i] != none && slot[next[i]] == slot[i]) TREE_NO(AT_ROW "another child of its parent has the same slot", WHERE(i));
        }
        if (first[m] == none) TREE_NO(AT_ROW "the tree has no root", WHERE(0));
        if (!t->many && next[first[m]] != none) TREE_NO(AT_ROW "a second root; allow several (many) if it is meant", WHERE(next[first[m]]));
        /* their new numbers */
        uint64_t k = 0;
        if (t->bfs) {
            uint64_t *q = old + a;                                     /* the queue is the answer */
            for (uint64_t i = first[m]; i != none; i = next[i]) q[k++] = i;
            for (uint64_t h = 0; h < k; h++) for (uint64_t i = first[q[h]]; i != none; i = next[i]) q[k++] = i;
        } else {
            for (uint64_t i = first[m]; i != none;) {
                old[a + k++] = i;
                if (first[i] != none) { i = first[i]; continue; }
                while (next[i] == none && par[i] >= 0) i = (uint64_t)par[i];
                i = next[i];
            }
        }
        if (k != m) {                                                  /* the rest hangs on itself */
            memset(num, 0, m * 8);
            for (uint64_t i = 0; i < k; i++) num[old[a + i]] = 1;
            uint64_t i = 0;
            while (num[i]) i++;
            TREE_NO(AT_ROW "its parents go round in a circle", WHERE(i));
        }
        for (uint64_t i = 0; i < m; i++) { num[old[a + i]] = i; moved |= old[a + i] != i; }
        for (uint64_t i = 0; i < m; i++) {
            int64_t p = par[old[a + i]];
            link[a + i] = p < 0 ? 0 : i - num[p];
            depth[a + i] = p < 0 ? 0 : depth[a + num[p]] + 1;
        }
        uint64_t x, y;
        if (t->key && part_twice(t->key, a, m, sort, &x, &y)) TREE_NO(AT_ROW "it has the key of node %llu", WHERE(y - a), (unsigned long long)(x - a));
    }

    const int levels = !t->bfs && (t->structure == W5TREE_LEVELS || (t->structure == W5TREE_AUTO && big <= TREE_CHUNK && t->reach <= 0));
    char text[80];
    Kw kw = {0};
    tree_text(text, t->bfs, t->many);
    kw.tail = text_of(b, text, &kw.tail_len);
    const uint32_t i = add_at(b, at, W5T_TREE, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    tmp = (uint64_t *)w5_alloc((total > rows ? total : rows) * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) tmp[r] = in->ends[r] - (r ? in->ends[r - 1] : 0);
    const uint32_t s = ends_col(b, i, at->space, tmp, rows);
    tree_part(b, i, s, levels ? "depth" : "link", levels ? W5R_DEPTH : W5R_LINK, levels ? depth : link, total);
    if (!levels && t->reach >= 0 && (t->reach || big > TREE_CHUNK)) {
        reach = (uint64_t *)w5_alloc(total * 8 + 8);
        for (uint64_t r = 0, a = 0; r < rows; a = in->ends[r++]) {
            const uint64_t m = in->ends[r] - a;
            uint64_t *x = reach + a, *l = link + a;
            for (uint64_t k = 0; k < m; k++) x[k] = !t->bfs;
            if (t->bfs) {
                uint64_t c = 0;
                for (uint64_t k = 0; k < m; k++) if (l[k]) x[k - l[k]]++; else c++;
                for (uint64_t k = 0; k < m; k++) x[k] = c += x[k];
            } else for (uint64_t k = m; k--;) if (l[k]) x[k - l[k]] += x[k];
        }
        tree_part(b, i, s, "reach", W5R_REACH, reach, total);
    }
    if (slots) {
        for (uint64_t r = 0, a = 0; r < rows; a = in->ends[r++]) {
            const uint64_t m = in->ends[r] - a;
            uint64_t root = 0;
            if (t->slot) for (uint64_t k = 0; k < m; k++) tmp[a + k] = t->slot[a + old[a + k]];
            else {
                for (uint64_t k = 0; k < m; k++) tmp[a + k] = link[a + k] ? 1 : root++;
                for (uint64_t k = 0; k < m; k++) if (link[a + k]) { int64_t p = (int64_t)old[a + k - link[a + k]]; if (t->left[a + (uint64_t)p] == (int64_t)old[a + k]) tmp[a + k] = 0; }
            }
        }
        tree_part(b, i, s, "slot", W5R_SLOT, tmp, total);
    }
    if (moved && !t->forget_order) tree_part(b, i, s, "order", W5R_ORDER, old, total);
    for (uint64_t r = 0, a = 0; moved && r < rows; a = in->ends[r++]) for (uint64_t k = a; k < in->ends[r]; k++) old[k] += a;      /* rows of all nodes */
    if (part_columns(b, i, s, t->kind, t->key, t->fields, t->nfields, moved ? old : NULL, in->ends, rows, t->find)) goto out;
    rc = (int)i;
out:
    free(old); free(num); free(first); free(next); free(par); free(link); free(depth); free(reach); free(sort); free(slot); free(tmp);
    return rc;
}
#undef TREE_NO
#undef AT_ROW
#undef WHERE

/* rows o[0 .. n) of the trees */
static int tree_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    const W5TreeIn *t = c->tree;
    uint64_t total = 0, was = 0;
    if (!t || (c->rows && !c->ends)) { snprintf(err, errlen, "no trees given"); return -1; }
    for (uint64_t r = 0; r < c->rows; r++) { if (c->ends[r] < was) { snprintf(err, errlen, "ends of trees go back"); return -1; } was = c->ends[r]; }
    uint64_t *e = (uint64_t *)kept(k, w5_alloc(n * 8 + 8));
    for (uint64_t r = 0; r < n; r++) e[r] = total += c->ends[o[r]] - (o[r] ? c->ends[o[r] - 1] : 0);
    uint64_t *at = (uint64_t *)kept(k, w5_alloc(total * 8 + 8)), m = 0;
    for (uint64_t r = 0; r < n; r++) for (uint64_t x = o[r] ? c->ends[o[r] - 1] : 0; x < c->ends[o[r]]; x++) at[m++] = x;
    W5TreeIn *q = (W5TreeIn *)kept(k, w5_alloc(sizeof *q));
    *q = *t;
    q->parent = (const int64_t *)perm_fixed(k, t->parent, total, 8, at); q->depth = (const uint32_t *)perm_fixed(k, t->depth, total, 4, at);
    q->left = (const int64_t *)perm_fixed(k, t->left, total, 8, at); q->right = (const int64_t *)perm_fixed(k, t->right, total, 8, at);
    q->slot = (const uint64_t *)perm_fixed(k, t->slot, total, 8, at);
    W5In *x = (W5In *)kept(k, w5_alloc((t->nfields + 2) * sizeof *x));
    for (uint32_t j = 0; j < t->nfields + 2; j++) {
        const W5In *f = j == 0 ? t->kind : j == 1 ? t->key : &t->fields[j - 2];
        if (f && f->rows != was) { snprintf(err, errlen, "a column of nodes has the wrong number of rows"); return -1; }
        if (f && in_pick(f, at, total, &x[j], k, err, errlen)) return -1;
    }
    q->kind = t->kind ? &x[0] : NULL; q->key = t->key ? &x[1] : NULL; q->fields = x + 2;
    out->ends = e; out->tree = q;
    return 0;
}

/* ---------------------------------------------------------------- reading */

typedef struct { const uint8_t *p; uint32_t n; } TreeName;
static int tree_name_cmp(const void *x, const void *y) { const TreeName *a = (const TreeName *)x, *b = (const TreeName *)y; return a->n != b->n ? (a->n < b->n ? -1 : 1) : memcmp(a->p, b->p, a->n); }
static int64_t tree_space(const W5R *r, uint32_t i) { int e = rd_kid(r, i, ENDS); return e < 0 ? -1 : w5r_space_of_ends(r, (uint32_t)e); }
static int tree_kind_of(const W5R *r, uint32_t i, int *bfs, int *many) {     /* the settings: one of four texts */
    uint32_t n;
    const uint8_t *t = tail_of(r, i, &n);
    for (int k = 0; k < 4; k++) { char x[80]; int l = tree_text(x, k & 1, k >> 1); if ((uint32_t)l == n && !memcmp(x, t, n)) { *bfs = k & 1; *many = k >> 1; return 0; } }
    return -1;
}
#define NEED(ok, msg) do { if (!(ok)) return rd_fail(err, errlen, "%s", msg); } while (0)
/* the children of a column whose own space is c->space and whose nodes or edges are space s: roles, types, names of the fields. allowed: one bit per role; by: how many of each. -> NULL, or what is wrong */
static const char *part_rules(const W5R *r, uint32_t i, int64_t s, uint64_t allowed, uint32_t by[NROLES]) {
    const V5Col *c = &r->c[i];
    const uint32_t a = r->kstart[i], n = r->kstart[i + 1] - a;
    TreeName *names = (TreeName *)xmalloc((n + 1) * sizeof *names);
    uint32_t nn = 0;
    const char *bad = NULL;
    memset(by, 0, NROLES * sizeof *by);
    for (uint32_t q = 0; q < n && !bad; q++) {
        const uint32_t j = r->kids[a + q];
        const V5Col *k = &r->c[j];
        uint32_t tl;
        (void)tail_of(r, j, &tl);
        if (k->role >= 64 || !(allowed >> k->role & 1)) { bad = "a part that a tree or a graph does not have there"; break; }
        by[k->role]++;
        const int plain = k->dtype == k->elem && k->elem >= 0x50 && k->elem <= 0x53 && !k->rank && !tl && !k->nulls && (r->kstart[j] == r->kstart[j + 1] || (rd_kid(r, j, RUNS) >= 0 && k->role != VALID && k->role != ENDS));
        switch (k->role) {
        case VALID: case ENDS: if (!plain || k->space != c->space) bad = "a bad part of a tree or a graph"; break;
        case KIND: if (k->space != (uint64_t)s || (k->dtype != 0xE8 && k->dtype != 0xE9) || k->nulls) bad = "a bad column of kinds in a tree or a graph"; break;
        case KEY: if (k->space != (uint64_t)s || (k->dtype != 0x43 && k->dtype != 0x53 && k->dtype != W5T_TEXT) || tl || k->rank || (k->dtype != W5T_TEXT && k->elem != k->dtype)) bad = "a bad column of keys in a tree or a graph"; break;
        case VALUES: {
            TreeName *x = &names[nn++];
            x->p = label_of(r, j, &x->n);
            if (k->space != (uint64_t)s || !x->n || x->n == k->name_len || !wj_utf8(x->p, x->n)) bad = "a bad field of a tree or a graph";
            break;
        }
        case KEYS: { IdsCol o; if (k->space != c->space) bad = "a bad index of ids"; else bad = ids_rules(r, j, s, &o); break; }
        case MEMBERS: if (k->space != (uint64_t)s || k->dtype != W5T_TABLE || k->elem || k->rank || tl || k->nulls) bad = "bad members of the edges of a graph"; break;
        case VALUE: if (k->space != (uint64_t)s) bad = "a bad part of a state machine"; break;
        case ABOUT: if (k->space != (uint64_t)s || k->dtype != W5T_JSON) bad = "a bad part of a state machine"; break;
        case NODES: case EDGES: case EVENTS: case FUNCTIONS: case VARIABLES: if (k->space != c->space || k->dtype != W5T_TABLE || k->elem || k->rank || tl || k->nulls) bad = "bad nodes or edges of a graph, or bad parts of a state machine"; break;
        default: if (!plain || k->space != (uint64_t)s) bad = "a bad part of a tree or a graph";
        }
    }
    if (!bad) for (int q = 1; q < NROLES; q++) if (by[q] > 1) bad = "a column has two children of one kind";
    if (!bad && by[KEYS] && !by[KEY]) bad = "an index of ids without ids";
    if (!bad && nn > 1) {
        qsort(names, nn, sizeof *names, tree_name_cmp);
        for (uint32_t q = 1; q < nn; q++) if (!tree_name_cmp(&names[q - 1], &names[q])) bad = "two fields of a tree or a graph have one name";
    }
    free(names);
    return bad;
}
#define BIT(x) (1ull << (x))
#define PART_DATA (BIT(VALUES) | BIT(KIND) | BIT(KEY))
/* what a file says about a tree column, when it is opened. Ends and validity were looked at by check_col */
static int tree_rules(W5R *r, uint32_t i, char *err, size_t errlen) {
    const V5Col *c = &r->c[i];
    int bfs = 0, many = 0;
    uint32_t by[NROLES];
    int64_t s = tree_space(r, i);
    NEED(!c->elem && !c->rank && !tree_kind_of(r, i, &bfs, &many), "a tree with settings that this program does not know");
    NEED(s >= 0 && r->sp[s][0] == c->space, "a tree without nodes of its own");
    const char *bad = part_rules(r, i, s, PART_DATA | BIT(KEYS) | BIT(VALID) | BIT(ENDS) | BIT(LINK) | BIT(REACH) | BIT(SLOT) | BIT(ORDER) | BIT(DEPTH), by);
    if (bad) return rd_fail(err, errlen, "%s", bad);
    NEED(by[LINK] + by[DEPTH] == 1 && (!by[REACH] || by[LINK]), "a tree needs link or depth");
    NEED(!by[DEPTH] || (!bfs && r->c[rd_kid(r, i, DEPTH)].elem != 0x53), "a bad part of a tree");
    return 0;
}
#undef NEED

static void part_free(W5NodeData *d) {
    w5v_free(&d->kind); w5v_free(&d->key);
    for (uint32_t j = 0; j < d->nfields; j++) w5v_free(&d->fields[j]);
    free(d->fields); free(d->names); free(d->name_len);
    memset(d, 0, sizeof *d);
}
void w5t_free(W5Tree *t) {
    if (!t) return;
    free(t->valid); free(t->ends); free(t->parent); free(t->depth); free(t->slot); free(t->order);
    part_free(&t->d);
    memset(t, 0, sizeof *t);
}
/* a column with whole numbers as u64; NULL with err */
static uint64_t *tree_numbers(W5R *r, int c, uint64_t first, uint64_t n, char *err, size_t errlen) {
    uint64_t *o = (uint64_t *)malloc(n * 8 + 8);
    if (!o) { rd_fail(err, errlen, "out of memory"); return NULL; }
    if (!n) return o;
    uint8_t *x = raw1(r, (uint32_t)c, first, n, err, errlen);
    if (!x) { free(o); return NULL; }
    const int w = (int)r->c[c].width;
    for (uint64_t k = 0; k < n; k++) o[k] = get_u(x + k * (uint64_t)w, w);
    free(x);
    return o;
}
enum { TREE_DATA = 1, TREE_NAMES = 2, TREE_ALL = 4 };                  /* fields; kind and key; what verify looks at, too */
/* kinds, keys and fields below column i, rows first .. first + total. With TREE_ALL no key may stand twice between two of the ends */
static int part_load(W5R *r, uint32_t i, uint64_t first, uint64_t total, const uint64_t *ends, uint64_t count, int what, W5NodeData *d, char *err, size_t errlen) {
    const int kk = rd_kid(r, i, KIND), yk = rd_kid(r, i, KEY);
    if ((what & TREE_NAMES) && kk >= 0) { if (rd_values(r, (uint32_t)kk, first, total, &d->kind, err, errlen)) return -1; d->has_kind = 1; }
    if ((what & TREE_NAMES) && yk >= 0) { if (rd_values(r, (uint32_t)yk, first, total, &d->key, err, errlen)) return -1; d->has_key = 1; }
    if ((what & TREE_ALL) && d->has_key) {
        W5In x = {.kind = d->key.kind == W5V_BYTES ? W5I_TEXT : W5I_NUMBERS, .values = d->key.data, .bytes = d->key.bytes, .ends = d->key.ends, .valid = d->key.valid};
        uint64_t *sort = (uint64_t *)malloc(total * 8 + 8), p, q;
        int twice = 0;
        if (!sort) return rd_fail(err, errlen, "out of memory");
        for (uint64_t k = 0, a = 0; k < count && !twice; a = ends[k++]) twice = part_twice(&x, a, ends[k] - a, sort, &p, &q);
        free(sort);
        if (twice) return rd_fail(err, errlen, "a key stands twice in a tree or a graph");
    }
    if (what & TREE_DATA) {
        const uint32_t nk = r->kstart[i + 1] - r->kstart[i];
        d->fields = (W5Val *)xcalloc((nk + 1) * sizeof *d->fields); d->names = (const uint8_t **)xcalloc((nk + 1) * sizeof *d->names); d->name_len = (uint32_t *)xcalloc((nk + 1) * 4);
        for (uint32_t q = 0; q < nk; q++) {
            const uint32_t j = r->kids[r->kstart[i] + q];
            if (r->c[j].role != VALUES) continue;
            const uint32_t f = d->nfields++;
            d->names[f] = label_of(r, j, &d->name_len[f]);
            if (rd_values(r, j, first, total, &d->fields[f], err, errlen)) return -1;
        }
    }
    return 0;
}
/* the rules of SPEC 19.16 for one tree. num: link or depth of its nodes; last: room for n + 1 numbers. -> NULL, or what is wrong */
static const char *tree_check(const uint64_t *num, int levels, int bfs, int many, uint64_t n, int64_t *parent, uint32_t *depth, uint64_t *last) {
    for (uint64_t i = 0; i < n; i++) {
        const uint64_t v = num[i];
        if (levels) {
            if (v > (i ? (uint64_t)depth[i - 1] + 1 : 0)) return "a node without a parent in a tree";
            parent[i] = v ? (int64_t)last[v - 1] : -1;
            depth[i] = (uint32_t)v; last[v] = i;
        } else {
            if (v > i) return "a node without a parent in a tree";
            const uint64_t p = i - v;
            parent[i] = v ? (int64_t)p : -1;
            if (v && depth[p] == UINT32_MAX) return "a tree that is too deep";
            depth[i] = v ? depth[p] + 1 : 0;
            if (bfs) {
                if (i && (v ? parent[i - 1] > (int64_t)p : parent[i - 1] >= 0)) return "the nodes of a tree are not breadth first";
            } else {                                                   /* the parent is the last node at its depth */
                if (v && (depth[p] > depth[i - 1] || last[depth[p]] != p)) return "the nodes of a tree are not depth first";
                last[depth[i]] = i;
            }
        }
        if (i && parent[i] < 0 && !many) return "a second root in a tree";
    }
    return NULL;
}
static int tree_load(W5R *r, uint32_t i, uint64_t start, uint64_t count, int what, W5Tree *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    if (start > r->c[i].rows || count > r->c[i].rows - start) return rd_fail(err, errlen, "rows out of range");
    uint64_t *b = NULL, *n = NULL, *num = NULL, *reach = NULL, *last = NULL;
    int bad = 0, rc = -1;
    if (tree_kind_of(r, i, &o->bfs, &o->many)) return rd_fail(err, errlen, "not a tree");
    if (spans(r, i, start, count, &b, &n, err, errlen)) return -1;
    o->rows = count;
    o->valid = valid_of(r, i, start, count, err, errlen, &bad);
    if (bad) goto out;
    o->ends = (uint64_t *)xmalloc(count * 8 + 8);
    uint64_t total = 0, big = 0;
    const uint64_t first = count ? b[0] : 0;
    for (uint64_t q = 0; q < count; q++) {
        if (n[q] >= TREE_TOP) { rd_fail(err, errlen, "a tree with too many nodes"); goto out; }
        if (n[q] && o->valid && !o->valid[q]) { rd_fail(err, errlen, "a null has nodes"); goto out; }
        if (n[q] > big) big = n[q];
        o->ends[q] = total += n[q];
    }
    if (total > default_limit() / 32) { rd_fail(err, errlen, "the trees are larger than the limit: read fewer rows at once"); goto out; }      /* parent, depth and what is needed on the way */
    const int lk = rd_kid(r, i, LINK), dp = rd_kid(r, i, DEPTH), rk = rd_kid(r, i, REACH), sk = rd_kid(r, i, SLOT), ok = rd_kid(r, i, ORDER);
    if (!(num = tree_numbers(r, lk >= 0 ? lk : dp, first, total, err, errlen))) goto out;
    o->parent = (int64_t *)malloc(total * 8 + 8); o->depth = (uint32_t *)malloc(total * 4 + 4); last = (uint64_t *)malloc((big + 1) * 8);
    if (!o->parent || !o->depth || !last) { rd_fail(err, errlen, "out of memory"); goto out; }
    if (sk >= 0 && !(o->slot = tree_numbers(r, sk, first, total, err, errlen))) goto out;
    if (ok >= 0 && !(o->order = tree_numbers(r, ok, first, total, err, errlen))) goto out;
    if (rk >= 0 && (what & TREE_ALL) && !(reach = tree_numbers(r, rk, first, total, err, errlen))) goto out;
    for (uint64_t q = 0, a = 0; q < count; a = o->ends[q++]) {
        const uint64_t m = n[q];
        const int64_t *p = o->parent + a;
        const char *no = tree_check(num + a, lk < 0, o->bfs, o->many, m, o->parent + a, o->depth + a, last);
        if (!no && o->slot) {                                          /* last[k]: 1 + slot of the last child of node k, 0: none yet. last[m]: of the roots */
            memset(last, 0, (m + 1) * 8);
            for (uint64_t k = 0; k < m && !no; k++) { uint64_t *x = &last[p[k] < 0 ? m : (uint64_t)p[k]], v = o->slot[a + k]; if (v == UINT64_MAX || v + 1 <= *x) no = "slots of a tree that do not rise"; *x = v + 1; }
        }
        if (!no && o->order) {
            memset(last, 0, (m + 1) * 8);
            for (uint64_t k = 0; k < m && !no; k++) { uint64_t v = o->order[a + k]; if (v >= m || last[v]) no = "the old numbers of the nodes of a tree are wrong"; else last[v] = 1; }
        }
        if (!no && reach) {
            memset(last, 0, (m + 1) * 8);
            if (o->bfs) {
                uint64_t c = 0;
                for (uint64_t k = 0; k < m; k++) if (p[k] < 0) c++; else last[p[k]]++;
                for (uint64_t k = 0; k < m && !no; k++) { c += last[k]; if (reach[a + k] != c) no = "the jump table of a tree is wrong"; }
            } else for (uint64_t k = m; k-- && !no;) { last[k]++; if (reach[a + k] != last[k]) no = "the jump table of a tree is wrong"; if (p[k] >= 0) last[p[k]] += last[k]; }
        }
        if (no) { rd_fail(err, errlen, "%s", no); goto out; }
    }
    if (part_load(r, i, first, total, o->ends, count, what, &o->d, err, errlen)) goto out;
    rc = 0;
out:
    free(b); free(n); free(num); free(reach); free(last);
    if (rc) w5t_free(o);
    return rc;
}
static int tree_named(W5R *r, uint32_t k, char *err, size_t errlen) {
    if (!r || k >= r->nnamed || r->c[r->named[k]].dtype != W5T_TREE) { rd_fail(err, errlen, "not a column of trees"); return -1; }
    return (int)r->named[k];
}
int w5t_read(W5R *r, uint32_t k, uint64_t start, uint64_t count, int with_fields, W5Tree *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    int i = tree_named(r, k, err, errlen);
    return i < 0 ? -1 : tree_load(r, (uint32_t)i, start, count, with_fields ? TREE_DATA | TREE_NAMES : 0, o, err, errlen);
}
int w5t_nodes(W5R *r, uint32_t k, uint64_t row, uint64_t *first, uint64_t *n, char *err, size_t errlen) {
    uint64_t *b = NULL, *m = NULL;
    int i = tree_named(r, k, err, errlen);
    if (i < 0) return -1;
    if (row >= r->c[i].rows) return rd_fail(err, errlen, "rows out of range");
    if (spans(r, (uint32_t)i, row, 1, &b, &m, err, errlen)) return -1;
    *first = b[0]; *n = m[0];
    free(b); free(m);
    return 0;
}
static int64_t tree_field(const W5R *r, uint32_t i, uint32_t j) {
    for (uint32_t q = r->kstart[i]; q < r->kstart[i + 1]; q++) if (r->c[r->kids[q]].role == VALUES && !j--) return r->kids[q];
    return -1;
}
uint32_t w5t_fields(W5R *r, uint32_t k) { int i = tree_named(r, k, NULL, 0); uint32_t n = 0; if (i >= 0) while (tree_field(r, (uint32_t)i, n) >= 0) n++; return n; }
const uint8_t *w5t_field_name(W5R *r, uint32_t k, uint32_t j, uint32_t *len) {
    int i = tree_named(r, k, NULL, 0);
    int64_t c = i < 0 ? -1 : tree_field(r, (uint32_t)i, j);
    *len = 0;
    return c < 0 ? NULL : label_of(r, (uint32_t)c, len);
}
int w5t_field(W5R *r, uint32_t k, uint32_t j, uint64_t first, uint64_t n, W5Val *o, char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    int i = tree_named(r, k, err, errlen);
    if (i < 0) return -1;
    int64_t c = tree_field(r, (uint32_t)i, j);
    return c < 0 ? rd_fail(err, errlen, "the tree has no such field") : rd_values(r, (uint32_t)c, first, n, o, err, errlen);
}
uint64_t w5t_subtree(const W5Tree *t, uint64_t q, uint64_t i) {
    if (!t || t->bfs || q >= t->rows) return 0;
    const uint64_t a = q ? t->ends[q - 1] : 0, n = t->ends[q] - a;
    if (i >= n) return 0;
    uint64_t e = i + 1;
    while (e < n && t->depth[a + e] > t->depth[a + i]) e++;
    return e - i;
}
uint64_t w5t_children(const W5Tree *t, uint64_t q, uint64_t i, uint64_t *out, uint64_t cap) {
    if (!t || q >= t->rows) return 0;
    const uint64_t a = q ? t->ends[q - 1] : 0, n = t->ends[q] - a, root = UINT64_MAX;
    if (i >= n && i != root) return 0;
    uint64_t m = 0;
    for (uint64_t k = i == root ? 0 : i + 1; k < n; k++) {
        if (t->parent[a + k] == (i == root ? -1 : (int64_t)i)) { if (m < cap) out[m] = k; m++; }
        else if (i != root && (t->bfs ? t->parent[a + k] > (int64_t)i : t->depth[a + k] <= t->depth[a + i])) break;
    }
    return m;
}

/* every tree of the file with its fields, in pieces of about a million nodes; and the number of nulls */
static int trees_verify(W5R *r, char *err, size_t errlen) {
    for (uint32_t i = 0; i < r->ncol; i++) {
        if (r->c[i].dtype != W5T_TREE) continue;
        uint64_t nulls = 0;
        for (uint64_t at = 0; at < r->c[i].rows;) {
            uint64_t *b, *n, m = r->c[i].rows - at < 65536 ? r->c[i].rows - at : 65536;
            if (spans(r, i, at, m, &b, &n, err, errlen)) return -1;
            int rc = 0;
            for (uint64_t q = 0; q < m && !rc;) {
                uint64_t z = q, sum = 0;
                while (z < m && (z == q || sum + n[z] <= 1u << 20)) sum += n[z++];
                W5Tree t;
                rc = tree_load(r, i, at + q, z - q, TREE_DATA | TREE_NAMES | TREE_ALL, &t, err, errlen);
                if (!rc) { for (uint64_t x = 0; t.valid && x < z - q; x++) nulls += !t.valid[x]; w5t_free(&t); }
                q = z;
            }
            const uint64_t end = b[m - 1] + n[m - 1];
            free(b); free(n);
            if (rc) return -1;
            at += m;
            if (at == r->c[i].rows && end != r->sp[tree_space(r, i)][1]) return rd_fail(err, errlen, "nodes that are in no tree");
        }
        if (nulls != r->c[i].nulls) return rd_fail(err, errlen, "wrong null count of a column of trees");
        if (ids_verify(r, i, err, errlen)) return -1;
    }
    return 0;
}

/* a tree as JSON: {"kind": .., "id": .., "slot": .., fields .., "children": [..]} */
static _Thread_local int text_uniform;                                /* V5_UNIFORM, while one of the texts below is made */
static void tree_member(WJBuf *o, int *any, const W5NodeData *d, const char *name) {
    const size_t n = strlen(name);
    if (text_uniform) { if ((*any)++) wjb_put(o, ",", 1); wjb_put(o, "\"\1", 2); wjb_put(o, name, n); wjb_put(o, "\":", 2); return; }
    size_t taken = 0;                                                   /* one $ more than any field with this name has */
    for (uint32_t j = 0; j < d->nfields; j++) {
        const size_t l = d->name_len[j];
        size_t q = 0;
        if (l < n || memcmp(d->names[j] + l - n, name, n)) continue;
        while (q < l - n && d->names[j][q] == '$') q++;
        if (q == l - n && q + 1 > taken) taken = q + 1;
    }
    if ((*any)++) wjb_put(o, ",", 1);
    wjb_put(o, "\"", 1);
    while (taken--) wjb_put(o, "$", 1);
    wjb_put(o, name, n); wjb_put(o, "\":", 2);
}
/* the value of a member that began at `at`: none, when it is null and nulls are left out */
static int part_json_value(WJBuf *o, int *any, uint64_t at, const W5Val *v, uint64_t x) {
    const uint64_t from = o->n;
    const int rc = w5v_json(v, x, 0, o);
    if (text_uniform && o->n - from == 4 && !memcmp(o->p + from, "null", 4)) { o->n = at; --*any; }
    return rc;
}
static int part_json_names(WJBuf *o, int *any, const W5NodeData *d, uint64_t x) {
    int rc = 0;
    if (d->has_kind) { const uint64_t at = o->n; tree_member(o, any, d, "kind"); rc |= part_json_value(o, any, at, &d->kind, x); }
    if (d->has_key) { const uint64_t at = o->n; tree_member(o, any, d, "id"); rc |= part_json_value(o, any, at, &d->key, x); }
    return rc;
}
static int part_json_fields(WJBuf *o, int *any, const W5NodeData *d, uint64_t x) {
    int rc = 0;
    for (uint32_t j = 0; j < d->nfields; j++) {
        const uint64_t at = o->n;
        if ((*any)++) wjb_put(o, ",", 1);
        if (text_uniform) wjb_put(o, "\2", 1);                         /* before the quotation mark: whatever the name is, this is no part of it */
        wj_quote(d->names[j], d->name_len[j], 0, o); wjb_put(o, ":", 1);
        rc |= part_json_value(o, any, at, &d->fields[j], x);
    }
    return rc;
}
static void tree_number(WJBuf *o, uint64_t v) { char z[24]; int l = snprintf(z, sizeof z, "%llu", (unsigned long long)v); wjb_put(o, z, (uint64_t)l); }
static int tree_json(W5R *r, uint32_t i, uint64_t start, uint64_t count, W5Val *o, char *err, size_t errlen) {
    W5Tree t;
    if (tree_load(r, i, start, count, TREE_DATA | TREE_NAMES, &t, err, errlen)) return -1;
    WJBuf out = {0};
    uint64_t total = count ? t.ends[count - 1] : 0, *ends = (uint64_t *)xmalloc(count * 8 + 8), *first = (uint64_t *)xmalloc(total * 8 + 8), *next = (uint64_t *)xmalloc(total * 8 + 8);
    const uint64_t none = UINT64_MAX;
    int rc = 0;
    text_uniform = r->f->uniform;
    for (uint64_t q = 0, a = 0; q < count && !rc; a = t.ends[q++]) {
        const uint64_t m = t.ends[q] - a;
        const int64_t *p = t.parent + a;
        uint64_t roots = none;
        if (t.valid && !t.valid[q]) { ends[q] = out.n; continue; }
        for (uint64_t k = 0; k < m; k++) first[k] = none;
        for (uint64_t k = m; k--;) { uint64_t *h = p[k] < 0 ? &roots : &first[p[k]]; next[k] = *h; *h = k; }
        const int list = t.many || !m || text_uniform;
        if (list) wjb_put(&out, "[", 1);
        for (uint64_t k = roots; k != none && !rc;) {
            const uint64_t x = a + k;
            int any = 0;
            wjb_put(&out, "{", 1);
            rc |= part_json_names(&out, &any, &t.d, x);
            if (t.slot) { tree_member(&out, &any, &t.d, "slot"); tree_number(&out, t.slot[x]); }
            rc |= part_json_fields(&out, &any, &t.d, x);
            if (first[k] != none) { tree_member(&out, &any, &t.d, "children"); wjb_put(&out, "[", 1); k = first[k]; continue; }
            wjb_put(&out, "}", 1);
            while (next[k] == none && p[k] >= 0) { wjb_put(&out, "]}", 2); k = (uint64_t)p[k]; }
            k = next[k];
            if (k != none) wjb_put(&out, ",", 1);
        }
        if (list) wjb_put(&out, "]", 1);
        ends[q] = out.n;
    }
    text_uniform = 0;
    free(first); free(next);
    if (rc) { rd_fail(err, errlen, "a value JSON cannot hold"); free(out.p); free(ends); }
    else {
        o->kind = W5V_BYTES; o->json = 1; o->rows = count; o->ends = ends;
        o->bytes = out.p ? out.p : (uint8_t *)xmalloc(1);
    }
    w5t_free(&t);
    return rc ? -1 : 0;
}
