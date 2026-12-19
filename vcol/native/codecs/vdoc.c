/* Document store for unstructured data (JSON; YAML arrives already converted): partitioned, chunked, shredded, hashed.
 *
 * Every path of the documents is a node of one tree (object keys, "element of" for arrays). Inside a chunk each node has its
 * own streams: value tags, object shapes / array lengths, integers (zigzag deltas), strings and other numbers (their source
 * text, newline separated, which JSON text cannot contain). Streams are grouped by top level field, so reading one field
 * decompresses its group and the root group only. Text of strings and numbers is kept as given: a document comes back exactly,
 * without the insignificant white space.
 *
 * With a key field, rows are placed by hash(key): partition = hash % nparts, rows sorted by hash, each chunk keeps a 16 bit
 * fingerprint per row. Without one, rows stay in input order.
 *
 * "VDC1" | u32 nparts | u64 ndocs | u64 dir_off | u64 dir_len | u64 dir_hash | chunks | directory (entropy blob).
 * The hashes (FNV-1a) catch damage, not tampering. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "entropy.h"

#define API __attribute__((visibility("default")))
#define VD_OK 0
#define VD_ARG (-1)
#define VD_MEM (-2)
#define VD_FORMAT (-3)
#define VD_JSON (-4)
#define VD_DUP (-5)
#define VD_MISSING (-6)
#define MAXDEPTH 64
#define MAXNODES (1u << 18)
#define MAXOUT ((size_t)1 << 30)
#define HEADER 40

enum { T_NULL, T_FALSE, T_TRUE, T_INT, T_NUM, T_STR, T_ARR, T_OBJ };
enum { S_TAG, S_VAR, S_INT, S_TEXT, S_NUM, NKIND };

typedef struct { uint8_t *p; size_t n, cap; } Buf;
static int put(Buf *b, const void *src, size_t n) {
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 64; while (cap < b->n + n) cap *= 2;
        uint8_t *p = realloc(b->p, cap); if (!p) return VD_MEM;
        b->p = p; b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, src, n);
    b->n += n; return VD_OK;
}
static int put8(Buf *b, uint8_t v) { return put(b, &v, 1); }
static int putv(Buf *b, uint64_t v) {
    uint8_t t[10]; int n = 0;
    do { t[n] = v & 127; v >>= 7; if (v) t[n] |= 128; n++; } while (v);
    return put(b, t, (size_t)n);
}
typedef struct { const uint8_t *p, *end; } Cur;
static int getv(Cur *c, uint64_t *out) {
    uint64_t v = 0;
    for (int shift = 0; shift < 64 && c->p < c->end; shift += 7) {
        uint8_t b = *c->p++;
        v |= (uint64_t)(b & 127) << shift;
        if (!(b & 128)) { *out = v; return VD_OK; }
    }
    return VD_FORMAT;
}

static uint64_t fnv(const void *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 1099511628211ull;
    return h;
}
/* a stored hash matches (the fuzz build accepts any, so that mutations get further) */
static int intact(const uint8_t *p, size_t n, uint64_t want) {
#ifdef VDOC_FUZZ
    (void)p; (void)n; (void)want; return 1;
#else
    return fnv(p, n) == want;
#endif
}
static uint64_t key_hash(const uint8_t *p, size_t n) { uint64_t h = fnv(p, n); return h ^ (h >> 29); }

/* ---------- the path tree ---------- */

typedef struct { uint32_t parent, group, keylen; uint8_t elem; uint8_t *key; } Node;
typedef struct { Node *v; uint32_t n, cap; uint32_t *slot; uint32_t nslot; } Tree;

static uint64_t node_hash(uint32_t parent, int elem, const uint8_t *key, size_t len) { return fnv(key, len) * 31 + parent * 2654435761u + (unsigned)elem; }

static int tree_init(Tree *t) {
    memset(t, 0, sizeof(*t));
    t->cap = 64; t->nslot = 256;
    t->v = calloc(t->cap, sizeof(Node)); t->slot = calloc(t->nslot, 4);
    if (!t->v || !t->slot) return VD_MEM;
    t->n = 1;                                             /* node 0: the document itself */
    return VD_OK;
}
static void tree_free(Tree *t) { for (uint32_t i = 0; t->v && i < t->n; i++) free(t->v[i].key); free(t->v); free(t->slot); }

/* the child of parent for a key (or for "element"); added when new. slot holds id, 0 = empty (the root is never a child) */
static int64_t tree_child(Tree *t, uint32_t parent, int elem, const uint8_t *key, size_t len) {
    uint32_t i = (uint32_t)node_hash(parent, elem, key, len) & (t->nslot - 1);
    for (; t->slot[i]; i = (i + 1) & (t->nslot - 1)) {
        Node *n = &t->v[t->slot[i]];
        if (n->parent == parent && n->elem == elem && n->keylen == len && (!len || !memcmp(n->key, key, len))) return t->slot[i];
    }
    if (t->n >= MAXNODES || len > 65536) return VD_JSON;
    if (t->n == t->cap) {
        Node *v = realloc(t->v, (size_t)t->cap * 2 * sizeof(Node)); if (!v) return VD_MEM;
        t->v = v; t->cap *= 2;
    }
    Node *n = &t->v[t->n];
    n->parent = parent; n->elem = (uint8_t)elem; n->keylen = (uint32_t)len;
    n->group = parent == 0 ? t->n : t->v[parent].group;   /* the top level ancestor */
    n->key = malloc(len ? len : 1); if (!n->key) return VD_MEM;
    if (len) memcpy(n->key, key, len);
    t->slot[i] = t->n++;
    if (t->n * 2 > t->nslot) {
        uint32_t ns = t->nslot * 2, *slot = calloc(ns, 4); if (!slot) return VD_MEM;
        for (uint32_t id = 1; id < t->n; id++) {
            Node *m = &t->v[id]; uint32_t j = (uint32_t)node_hash(m->parent, m->elem, m->key, m->keylen) & (ns - 1);
            while (slot[j]) j = (j + 1) & (ns - 1);
            slot[j] = id;
        }
        free(t->slot); t->slot = slot; t->nslot = ns;
    }
    return t->n - 1;
}

/* ---------- JSON reading: slices of the source, nothing is rewritten ---------- */

static void space(Cur *c) { while (c->p < c->end && (*c->p == ' ' || *c->p == '\n' || *c->p == '\t' || *c->p == '\r')) c->p++; }

/* at an opening quote: the text between the quotes, escapes left as written */
static int json_string(Cur *c, const uint8_t **s, size_t *n) {
    if (c->p >= c->end || *c->p != '"') return VD_JSON;
    const uint8_t *start = ++c->p;
    while (c->p < c->end) {
        uint8_t ch = *c->p;
        if (ch == '"') { *s = start; *n = (size_t)(c->p++ - start); return VD_OK; }
        if (ch < 0x20) return VD_JSON;
        if (ch == '\\') {
            if (c->end - c->p < 2 || !c->p[1] || !strchr("\"\\/bfnrtu", c->p[1])) return VD_JSON;
            if (c->p[1] == 'u') {
                if (c->end - c->p < 6) return VD_JSON;
                for (int i = 2; i < 6; i++) if (!c->p[i] || !strchr("0123456789abcdefABCDEF", c->p[i])) return VD_JSON;
                c->p += 4;
            }
            c->p++;
        }
        c->p++;
    }
    return VD_JSON;
}

static int digits(Cur *c) { const uint8_t *s = c->p; while (c->p < c->end && *c->p >= '0' && *c->p <= '9') c->p++; return c->p > s; }

/* kind: T_INT when it is a plain integer that fits int64 and prints back the same */
static int json_number(Cur *c, const uint8_t **s, size_t *n, int *kind, int64_t *value) {
    const uint8_t *start = c->p; int plain = 1, neg = c->p < c->end && *c->p == '-';
    if (neg) c->p++;
    const uint8_t *first = c->p;
    if (!digits(c) || (*first == '0' && c->p - first > 1)) return VD_JSON;
    const uint8_t *last = c->p;
    if (c->p < c->end && *c->p == '.') { plain = 0; c->p++; if (!digits(c)) return VD_JSON; }
    if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) { plain = 0; c->p++; if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++; if (!digits(c)) return VD_JSON; }
    *s = start; *n = (size_t)(c->p - start); *kind = T_NUM;
    if (plain && last - first <= 18 && !(neg && *first == '0')) {
        int64_t v = 0; for (const uint8_t *p = first; p < last; p++) v = v * 10 + (*p - '0');
        *value = neg ? -v : v; *kind = T_INT;
    }
    return VD_OK;
}

/* ---------- writer ---------- */

typedef struct { uint32_t n, *id; } Shape;
typedef struct {
    Tree *tree;
    Buf *st;                 /* nodes_cap x NKIND */
    int64_t *last;           /* previous integer of each node */
    uint32_t nodes_cap;
    uint32_t *touched, ntouched;
    Shape *shape; uint32_t nshape, shape_cap, *sslot, nsslot;
} Chunk;

static int chunk_grow(Chunk *k) {
    if (k->tree->n <= k->nodes_cap) return VD_OK;
    uint32_t cap = k->nodes_cap ? k->nodes_cap : 64; while (cap < k->tree->n) cap *= 2;
    Buf *st = realloc(k->st, (size_t)cap * NKIND * sizeof(Buf)); if (!st) return VD_MEM; k->st = st;
    int64_t *last = realloc(k->last, (size_t)cap * 8); if (!last) return VD_MEM; k->last = last;
    uint32_t *touched = realloc(k->touched, (size_t)cap * 4); if (!touched) return VD_MEM; k->touched = touched;
    memset(k->st + (size_t)k->nodes_cap * NKIND, 0, (size_t)(cap - k->nodes_cap) * NKIND * sizeof(Buf));
    memset(k->last + k->nodes_cap, 0, (size_t)(cap - k->nodes_cap) * 8);
    k->nodes_cap = cap; return VD_OK;
}
static Buf *stream(Chunk *k, uint32_t node, int kind) { return &k->st[(size_t)node * NKIND + kind]; }

static void chunk_reset(Chunk *k) {
    for (uint32_t i = 0; i < k->ntouched; i++) { uint32_t id = k->touched[i]; for (int s = 0; s < NKIND; s++) stream(k, id, s)->n = 0; k->last[id] = 0; }
    k->ntouched = 0;
    for (uint32_t i = 0; i < k->nshape; i++) free(k->shape[i].id);
    k->nshape = 0;
    if (k->sslot) memset(k->sslot, 0, (size_t)k->nsslot * 4);
}
static void chunk_free(Chunk *k) {
    chunk_reset(k);
    for (size_t i = 0; i < (size_t)k->nodes_cap * NKIND; i++) free(k->st[i].p);
    free(k->st); free(k->last); free(k->touched); free(k->shape); free(k->sslot);
}

static int64_t shape_id(Chunk *k, const uint32_t *id, uint32_t n) {
    if (k->nshape * 2 >= k->nsslot) {
        uint32_t ns = k->nsslot ? k->nsslot * 2 : 64, *slot = calloc(ns, 4); if (!slot) return VD_MEM;
        for (uint32_t s = 0; s < k->nshape; s++) {
            uint32_t j = (uint32_t)fnv(k->shape[s].id, k->shape[s].n * 4) & (ns - 1);
            while (slot[j]) j = (j + 1) & (ns - 1);
            slot[j] = s + 1;
        }
        free(k->sslot); k->sslot = slot; k->nsslot = ns;
    }
    uint32_t j = (uint32_t)fnv(id, n * 4) & (k->nsslot - 1);
    for (; k->sslot[j]; j = (j + 1) & (k->nsslot - 1)) {
        Shape *s = &k->shape[k->sslot[j] - 1];
        if (s->n == n && (!n || !memcmp(s->id, id, n * 4))) return k->sslot[j] - 1;
    }
    if (k->nshape == k->shape_cap) {
        uint32_t cap = k->shape_cap ? k->shape_cap * 2 : 32; Shape *v = realloc(k->shape, (size_t)cap * sizeof(Shape));
        if (!v) return VD_MEM;
        k->shape = v; k->shape_cap = cap;
    }
    Shape *s = &k->shape[k->nshape];
    s->n = n; s->id = malloc(n ? (size_t)n * 4 : 1); if (!s->id) return VD_MEM;
    if (n) memcpy(s->id, id, (size_t)n * 4);
    k->sslot[j] = ++k->nshape;
    return k->nshape - 1;
}

static int shred(Chunk *k, Cur *c, uint32_t node, int depth);

static int tag(Chunk *k, uint32_t node, int t) {
    Buf *b = stream(k, node, S_TAG);
    if (!b->n) k->touched[k->ntouched++] = node;
    return put8(b, (uint8_t)t);
}

static int shred(Chunk *k, Cur *c, uint32_t node, int depth) {
    int rc;
    space(c);
    if (c->p >= c->end || depth > MAXDEPTH) return VD_JSON;
    uint8_t ch = *c->p;
    if (ch == '"') {
        const uint8_t *s; size_t n;
        if ((rc = json_string(c, &s, &n))) return rc;
        if ((rc = tag(k, node, T_STR)) || (rc = put(stream(k, node, S_TEXT), s, n))) return rc;
        return put8(stream(k, node, S_TEXT), '\n');
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
        const uint8_t *s; size_t n; int kind; int64_t v = 0;
        if ((rc = json_number(c, &s, &n, &kind, &v))) return rc;
        if ((rc = tag(k, node, kind))) return rc;
        if (kind == T_INT) {
            uint64_t d = (uint64_t)v - (uint64_t)k->last[node]; k->last[node] = v;
            return putv(stream(k, node, S_INT), (d << 1) ^ (uint64_t)((int64_t)d >> 63));
        }
        if ((rc = put(stream(k, node, S_NUM), s, n))) return rc;
        return put8(stream(k, node, S_NUM), '\n');
    }
    static const char *const word[3] = {"null", "false", "true"};
    for (int t = 0; t < 3; t++) {
        size_t n = strlen(word[t]);
        if ((size_t)(c->end - c->p) >= n && !memcmp(c->p, word[t], n)) { c->p += n; return tag(k, node, t); }
    }
    if (ch == '[') {
        c->p++;
        if ((rc = tag(k, node, T_ARR))) return rc;
        int64_t elem = tree_child(k->tree, node, 1, NULL, 0); if (elem < 0) return (int)elem;
        if ((rc = chunk_grow(k))) return rc;
        uint64_t n = 0;
        space(c);
        if (c->p < c->end && *c->p == ']') c->p++;
        else for (;;) {
            if ((rc = shred(k, c, (uint32_t)elem, depth + 1))) return rc;
            n++; space(c);
            if (c->p >= c->end) return VD_JSON;
            if (*c->p == ']') { c->p++; break; }
            if (*c->p++ != ',') return VD_JSON;
        }
        return putv(stream(k, node, S_VAR), n);
    }
    if (ch == '{') {
        c->p++;
        if ((rc = tag(k, node, T_OBJ))) return rc;
        uint32_t small[32], *id = small, n = 0, cap = 32;
        space(c);
        rc = VD_OK;
        if (c->p < c->end && *c->p == '}') c->p++;
        else for (;;) {
            const uint8_t *key; size_t len;
            space(c);
            if ((rc = json_string(c, &key, &len))) break;
            space(c);
            if (c->p >= c->end || *c->p++ != ':') { rc = VD_JSON; break; }
            int64_t child = tree_child(k->tree, node, 0, key, len);
            if (child < 0) { rc = (int)child; break; }
            if ((rc = chunk_grow(k))) break;
            if (n == cap) {
                uint32_t *bigger = malloc((size_t)cap * 8); if (!bigger) { rc = VD_MEM; break; }
                memcpy(bigger, id, (size_t)cap * 4); if (id != small) free(id);
                id = bigger; cap *= 2;
            }
            id[n++] = (uint32_t)child;
            if ((rc = shred(k, c, (uint32_t)child, depth + 1))) break;
            space(c);
            if (c->p >= c->end) { rc = VD_JSON; break; }
            if (*c->p == '}') { c->p++; break; }
            if (*c->p++ != ',') { rc = VD_JSON; break; }
        }
        if (!rc) { int64_t s = shape_id(k, id, n); rc = s < 0 ? (int)s : putv(stream(k, node, S_VAR), (uint64_t)s); }
        if (id != small) free(id);
        return rc;
    }
    return VD_JSON;
}

/* the raw text of a top level field of one document (quotes kept for strings) */
static int find_key(const uint8_t *doc, size_t len, const uint8_t *name, size_t namelen, const uint8_t **out, size_t *out_len) {
    Cur c = {doc, doc + len};
    space(&c);
    if (c.p >= c.end || *c.p++ != '{') return VD_MISSING;
    for (;;) {
        const uint8_t *k, *s; size_t kn, sn;
        space(&c);
        if (json_string(&c, &k, &kn)) return VD_MISSING;
        space(&c);
        if (c.p >= c.end || *c.p++ != ':') return VD_MISSING;
        space(&c);
        const uint8_t *start = c.p;
        int depth = 0;                                   /* step over the value */
        while (c.p < c.end) {
            if (*c.p == '"') { if (json_string(&c, &s, &sn)) return VD_JSON; if (!depth) break; continue; }
            if (*c.p == '{' || *c.p == '[') depth++;
            else if (*c.p == '}' || *c.p == ']') { if (!depth) break; depth--; if (!depth) { c.p++; break; } }
            else if (*c.p == ',' && !depth) break;
            c.p++;
        }
        const uint8_t *end = c.p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\n' || end[-1] == '\t' || end[-1] == '\r')) end--;
        if (kn == namelen && !memcmp(k, name, kn)) { if (end == start || *start == '{' || *start == '[') return VD_MISSING; *out = start; *out_len = (size_t)(end - start); return VD_OK; }
        space(&c);
        if (c.p >= c.end || *c.p++ != ',') return VD_MISSING;
    }
}

typedef struct { uint64_t hash; uint32_t part, doc, klen; const uint8_t *key; } Row;
static int row_order(const void *a, const void *b) {
    const Row *x = a, *y = b;
    if (x->part != y->part) return x->part < y->part ? -1 : 1;
    if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
    int c = x->klen == y->klen ? memcmp(x->key, y->key, x->klen) : x->klen < y->klen ? -1 : 1;
    return c ? c : x->doc < y->doc ? -1 : 1;
}

static int compress_into(Buf *out, const Buf *raw, int coder, int level, uint64_t *complen) {
    uint8_t *blob; size_t n;
    if (vent_compress(raw->p, raw->n, coder, level, &blob, &n)) return VD_MEM;
    int rc = put(out, blob, n); *complen = n; vent_free(blob);
    return rc;
}

/* one chunk: header, fingerprints, then the root group (shapes + streams) and one group per top level field */
static int chunk_write(Chunk *k, const Row *rows, uint32_t nrows, int keyed, int coder, int level, Buf *out) {
    Buf head = {0}, blobs = {0}, raw = {0};
    int rc = VD_OK;
    uint32_t n = k->tree->n, ngroups = 0;
    uint8_t *has = calloc(n, 1);
    if (!has) return VD_MEM;
    has[0] = 1;
    for (uint32_t i = 0; i < k->ntouched; i++) has[k->tree->v[k->touched[i]].group] = 1;
    for (uint32_t g = 0; g < n; g++) ngroups += has[g];
    rc = putv(&head, nrows);
    if (!rc) rc = putv(&head, ngroups);
    for (uint32_t g = 0; g < n && !rc; g++) {
        if (!has[g]) continue;
        raw.n = 0;
        if (g == 0) {
            rc = putv(&raw, k->nshape);
            for (uint32_t s = 0; s < k->nshape && !rc; s++) { rc = putv(&raw, k->shape[s].n); for (uint32_t i = 0; i < k->shape[s].n && !rc; i++) rc = putv(&raw, k->shape[s].id[i]); }
        }
        for (uint32_t id = 0; id < n && id < k->nodes_cap && !rc; id++) {
            if (k->tree->v[id].group != g) continue;
            for (int s = 0; s < NKIND && !rc; s++) {
                Buf *b = stream(k, id, s);
                if (!b->n) continue;
                if ((rc = putv(&raw, (uint64_t)id * NKIND + s)) || (rc = putv(&raw, b->n))) break;
                rc = put(&raw, b->p, b->n);
            }
        }
        uint64_t len = 0;
        if (!rc) rc = compress_into(&blobs, &raw, coder, level, &len);
        if (!rc) rc = putv(&head, g);
        if (!rc) rc = putv(&head, len);
    }
    for (uint32_t r = 0; r < nrows && !rc && keyed; r++) { uint16_t fp = (uint16_t)rows[r].hash; rc = put(&head, &fp, 2); }
    if (!rc) rc = put(out, head.p, head.n);
    if (!rc) rc = put(out, blobs.p, blobs.n);
    free(has); free(head.p); free(blobs.p); free(raw.p);
    return rc;
}

API void vdoc_free(void *p) { free(p); }

/* docs: ndocs JSON texts in one buffer, document i is [ends[i-1], ends[i]). key: name of a unique top level scalar field, or
 * keylen 0. *bad receives the index of the document that failed */
API int vdoc_build(const uint8_t *docs, const uint64_t *ends, uint64_t ndocs, const uint8_t *key, size_t keylen, uint32_t nparts,
                   uint32_t chunk_rows, int coder, int level, uint8_t **out, size_t *out_len, uint64_t *bad) {
    if ((!docs && ndocs) || !ends || !out || !out_len || !bad || ndocs > (1u << 30) || nparts < 1 || nparts > 4096 || chunk_rows < 1 ||
        chunk_rows > (1u << 20) || keylen > 1024 || coder < VENT_AUTO || coder > VENT_PALETTE) return VD_ARG;
    Tree tree; Chunk k = {0}; Buf body = {0}, dir = {0};
    Row *rows = malloc(ndocs ? ndocs * sizeof(Row) : 1);
    int rc = rows ? tree_init(&tree) : VD_MEM;
    if (!rows) memset(&tree, 0, sizeof(tree));
    k.tree = &tree;
    *bad = 0;
    for (uint64_t i = 0; i < ndocs && !rc; i++) {
        uint64_t a = i ? ends[i - 1] : 0;
        rows[i] = (Row){0, 0, (uint32_t)i, 0, docs};
        if (keylen) {
            const uint8_t *v; size_t vn;
            if (find_key(docs + a, ends[i] - a, key, keylen, &v, &vn) || vn > 1u << 20) { rc = VD_MISSING; *bad = i; break; }
            rows[i].key = v; rows[i].klen = (uint32_t)vn; rows[i].hash = key_hash(v, vn); rows[i].part = (uint32_t)(rows[i].hash % nparts);
        }
    }
    if (!keylen) nparts = 1;
    if (!rc && keylen) {
        qsort(rows, ndocs, sizeof(Row), row_order);
        for (uint64_t i = 1; i < ndocs; i++)
            if (rows[i].klen == rows[i - 1].klen && !memcmp(rows[i].key, rows[i - 1].key, rows[i].klen)) { rc = VD_DUP; *bad = rows[i].doc; break; }
    }
    if (!rc) rc = chunk_grow(&k);
    uint8_t zero[HEADER] = {0};
    if (!rc) rc = put(&body, zero, HEADER);
    Buf parts = {0};
    for (uint64_t p = 0, at = 0; p < nparts && !rc; p++) {
        uint64_t stop = at; while (stop < ndocs && rows[stop].part == p) stop++;
        rc = putv(&parts, (stop - at + chunk_rows - 1) / chunk_rows);
        while (at < stop && !rc) {
            uint32_t nr = stop - at < chunk_rows ? (uint32_t)(stop - at) : chunk_rows;
            chunk_reset(&k);
            for (uint32_t r = 0; r < nr && !rc; r++) {
                uint32_t d = rows[at + r].doc; uint64_t a = d ? ends[d - 1] : 0;
                Cur c = {docs + a, docs + ends[d]};
                rc = shred(&k, &c, 0, 0);
                if (!rc) { space(&c); if (c.p != c.end) rc = VD_JSON; }
                if (rc) *bad = d;
            }
            size_t start = body.n;
            if (!rc) rc = chunk_write(&k, rows + at, nr, keylen != 0, coder, level, &body);
            if (!rc) {
                uint64_t h = fnv(body.p + start, body.n - start);
                rc = putv(&parts, body.n - start); if (!rc) rc = putv(&parts, nr);
                if (!rc) rc = put(&parts, &rows[at].hash, 8);
                if (!rc) rc = put(&parts, &h, 8);
            }
            at += nr;
        }
    }
    if (!rc) rc = putv(&dir, keylen);
    if (!rc) rc = put(&dir, key, keylen);
    if (!rc) rc = putv(&dir, tree.n);
    for (uint32_t i = 1; !rc && i < tree.n; i++) {
        Node *n = &tree.v[i];
        if (!(rc = putv(&dir, n->parent)) && !(rc = put8(&dir, n->elem)) && !(rc = putv(&dir, n->keylen))) rc = put(&dir, n->key, n->keylen);
    }
    if (!rc) rc = put(&dir, parts.p, parts.n);
    uint64_t dlen = 0, doff = body.n;
    if (!rc) rc = compress_into(&body, &dir, VENT_ZSTD, level, &dlen);
    if (!rc) {
        uint64_t h = fnv(body.p + doff, dlen);
        memcpy(body.p, "VDC1", 4); memcpy(body.p + 4, &nparts, 4); memcpy(body.p + 8, &ndocs, 8);
        memcpy(body.p + 16, &doff, 8); memcpy(body.p + 24, &dlen, 8); memcpy(body.p + 32, &h, 8);
        *out = body.p; *out_len = body.n; body.p = NULL;
    }
    free(parts.p); free(dir.p); free(body.p); free(rows); chunk_free(&k); tree_free(&tree);
    return rc;
}

/* ---------- reader ---------- */

typedef struct { uint64_t off, len, first_hash, hash, first_row; uint32_t rows; } Entry;
typedef struct {
    const uint8_t *buf;
    uint32_t nparts, nchunks;
    uint64_t ndocs;
    Tree tree;
    uint8_t *key; size_t keylen;
    Entry *chunk; uint32_t *part_first;   /* nparts + 1 */
    uint32_t *elem;                       /* the element node of each node, 0 = none */
} Store;

API void vdoc_close(Store *s) { if (s) { tree_free(&s->tree); free(s->key); free(s->chunk); free(s->part_first); free(s->elem); free(s); } }

static uint8_t *expand(const uint8_t *blob, size_t len, size_t *out_len) {
    uint64_t raw;
    if (vent_size(blob, len, &raw) || raw > MAXOUT) return NULL;
    uint8_t *p = malloc(raw ? raw : 1);
    if (p && vent_decompress(blob, len, p, raw)) { free(p); return NULL; }
    *out_len = raw;
    return p;
}

API int vdoc_open(const uint8_t *buf, size_t len, Store **out) {
    if (!buf || !out || len < HEADER || memcmp(buf, "VDC1", 4)) return VD_FORMAT;
    Store *s = calloc(1, sizeof(*s));
    if (!s) return VD_MEM;
    uint64_t doff, dlen, dhash;
    s->buf = buf;
    memcpy(&s->nparts, buf + 4, 4); memcpy(&s->ndocs, buf + 8, 8); memcpy(&doff, buf + 16, 8); memcpy(&dlen, buf + 24, 8); memcpy(&dhash, buf + 32, 8);
    int rc = s->nparts < 1 || s->nparts > 4096 || doff < HEADER || doff > len || dlen != len - doff || !intact(buf + doff, dlen, dhash) ? VD_FORMAT : tree_init(&s->tree);
    uint8_t *dir = NULL; size_t n = 0;
    if (!rc && !(dir = expand(buf + doff, dlen, &n))) rc = VD_FORMAT;
    Cur c = {dir, dir ? dir + n : NULL};
    uint64_t v, nodes = 0;
    if (!rc && (getv(&c, &v) || v > (uint64_t)(c.end - c.p) || v > 1024)) rc = VD_FORMAT;
    if (!rc) { s->keylen = v; if (!(s->key = malloc(v ? v : 1))) rc = VD_MEM; else { memcpy(s->key, c.p, v); c.p += v; } }
    if (!rc && (getv(&c, &nodes) || nodes < 1 || nodes > MAXNODES)) rc = VD_FORMAT;
    for (uint64_t i = 1; !rc && i < nodes; i++) {
        uint64_t parent, kl; uint8_t elem;
        if (getv(&c, &parent) || parent >= i || c.p >= c.end) { rc = VD_FORMAT; break; }
        elem = *c.p++;
        if (elem > 1 || getv(&c, &kl) || kl > (uint64_t)(c.end - c.p)) { rc = VD_FORMAT; break; }
        if (tree_child(&s->tree, (uint32_t)parent, elem, c.p, kl) != (int64_t)i) rc = VD_FORMAT;   /* no repeated nodes */
        c.p += kl;
    }
    if (!rc && !(s->part_first = calloc((size_t)s->nparts + 1, 4))) rc = VD_MEM;
    if (!rc && !(s->elem = calloc(s->tree.n, 4))) rc = VD_MEM;
    for (uint32_t i = 1; !rc && i < s->tree.n; i++) if (s->tree.v[i].elem) s->elem[s->tree.v[i].parent] = i;
    uint64_t at = HEADER, row = 0; uint32_t cap = 0;
    for (uint32_t p = 0; !rc && p < s->nparts; p++) {
        uint64_t count;
        if (getv(&c, &count) || count > (uint64_t)(c.end - c.p) / 18) { rc = VD_FORMAT; break; }
        for (uint64_t i = 0; !rc && i < count; i++) {
            Entry e; uint64_t rows;
            if (getv(&c, &e.len) || getv(&c, &rows) || (size_t)(c.end - c.p) < 16 || rows < 1 || rows > (1u << 20) || e.len > doff - at) { rc = VD_FORMAT; break; }
            memcpy(&e.first_hash, c.p, 8); memcpy(&e.hash, c.p + 8, 8); c.p += 16;
            e.off = at; e.rows = (uint32_t)rows; e.first_row = row; at += e.len; row += rows;
            if (s->nchunks == cap) {
                cap = cap ? cap * 2 : 16; Entry *v2 = realloc(s->chunk, (size_t)cap * sizeof(Entry));
                if (!v2) { rc = VD_MEM; break; }
                s->chunk = v2;
            }
            s->chunk[s->nchunks++] = e;
        }
        s->part_first[p + 1] = s->nchunks;
    }
    if (!rc && (c.p != c.end || at != doff || row != s->ndocs)) rc = VD_FORMAT;
    free(dir);
    if (rc) { vdoc_close(s); return rc; }
    *out = s;
    return VD_OK;
}

typedef struct {
    const Store *s;
    uint32_t rows;
    const uint8_t *fp;               /* 2 bytes per row, unaligned */
    uint8_t **group; uint32_t ngroup;
    Cur *st;                         /* nodes x NKIND */
    int64_t *last;
    uint8_t *loaded;                 /* per node: its group is decompressed */
    Cur shapes_raw; uint32_t nshape; const uint8_t **shape;
} Open;

static void open_free(Open *o) {
    for (uint32_t i = 0; i < o->ngroup; i++) free(o->group[i]);
    free(o->group); free(o->st); free(o->last); free(o->loaded); free(o->shape);
}

/* decompress the root group and, when only != 0, just that top level group */
static int open_chunk(const Store *s, const Entry *e, uint32_t only, Open *o) {
    memset(o, 0, sizeof(*o));
    o->s = s;
    const uint8_t *base = s->buf + e->off;
    if (!intact(base, e->len, e->hash)) return VD_FORMAT;
    Cur c = {base, base + e->len};
    uint64_t rows, ngroups;
    uint32_t nodes = s->tree.n;
    if (getv(&c, &rows) || rows != e->rows || getv(&c, &ngroups) || ngroups < 1 || ngroups > nodes) return VD_FORMAT;
    o->rows = (uint32_t)rows;
    o->st = calloc((size_t)nodes * NKIND, sizeof(Cur)); o->last = calloc(nodes, 8); o->loaded = calloc(nodes, 1);
    o->group = calloc(ngroups, sizeof(*o->group));
    uint64_t *gid = malloc(ngroups * 8), *glen = malloc(ngroups * 8);
    int rc = o->st && o->last && o->loaded && o->group && gid && glen ? VD_OK : VD_MEM;
    for (uint64_t i = 0; !rc && i < ngroups; i++)
        if (getv(&c, &gid[i]) || getv(&c, &glen[i]) || gid[i] >= nodes || (i == 0) != (gid[i] == 0) || (i && gid[i] <= gid[i - 1]) || s->tree.v[gid[i]].group != gid[i]) rc = VD_FORMAT;
    if (!rc && s->keylen) { if ((size_t)(c.end - c.p) < rows * 2) rc = VD_FORMAT; else { o->fp = c.p; c.p += rows * 2; } }
    size_t total = 0;
    for (uint64_t i = 0; !rc && i < ngroups; i++) {
        if (glen[i] > (uint64_t)(c.end - c.p)) { rc = VD_FORMAT; break; }
        const uint8_t *blob = c.p; c.p += glen[i];
        if (only && gid[i] && gid[i] != only) continue;
        size_t n = 0;
        uint8_t *raw = expand(blob, glen[i], &n);
        if (!raw || (total += n) > MAXOUT) { free(raw); rc = VD_FORMAT; break; }
        o->group[o->ngroup++] = raw;
        for (uint32_t id = 0; id < nodes; id++) if (s->tree.v[id].group == gid[i]) o->loaded[id] = 1;
        Cur g = {raw, raw + n};
        if (gid[i] == 0) {
            uint64_t ns;
            if (getv(&g, &ns) || ns > n) { rc = VD_FORMAT; break; }
            if (!(o->shape = malloc(ns ? ns * sizeof(*o->shape) : 1))) { rc = VD_MEM; break; }
            o->nshape = (uint32_t)ns;
            for (uint64_t k = 0; !rc && k < ns; k++) {
                o->shape[k] = g.p;
                uint64_t cnt, v;
                if (getv(&g, &cnt) || cnt > (uint64_t)(g.end - g.p)) { rc = VD_FORMAT; break; }
                for (uint64_t j = 0; j < cnt; j++) if (getv(&g, &v) || v >= nodes || v == 0) { rc = VD_FORMAT; break; }
            }
            o->shapes_raw = (Cur){raw, g.p};
        }
        while (!rc && g.p < g.end) {
            uint64_t tagid, slen;
            if (getv(&g, &tagid) || getv(&g, &slen) || tagid / NKIND >= nodes || slen > (uint64_t)(g.end - g.p) || s->tree.v[tagid / NKIND].group != gid[i]) { rc = VD_FORMAT; break; }
            o->st[tagid] = (Cur){g.p, g.p + slen};
            g.p += slen;
        }
    }
    if (!rc && !only && c.p != c.end) rc = VD_FORMAT;
    free(gid); free(glen);
    if (rc) open_free(o);
    return rc;
}

static int line(Cur *c, const uint8_t **s, size_t *n) {
    const uint8_t *e = c->p < c->end ? memchr(c->p, '\n', (size_t)(c->end - c->p)) : NULL;
    if (!e) return VD_FORMAT;
    *s = c->p; *n = (size_t)(e - c->p); c->p = e + 1;
    return VD_OK;
}

/* consume the next value of a node, appending its JSON text to out (out == NULL: skip it) */
static int value(Open *o, uint32_t node, Buf *out, int depth) {
    Cur *st = o->st + (size_t)node * NKIND;
    if (depth > MAXDEPTH || st[S_TAG].p >= st[S_TAG].end || (out && out->n > MAXOUT)) return VD_FORMAT;
    int t = *st[S_TAG].p++, rc = VD_OK;
    const uint8_t *s; size_t n; uint64_t v;
    static const char *const word[3] = {"null", "false", "true"};
    if (t <= T_TRUE) return out ? put(out, word[t], strlen(word[t])) : VD_OK;
    if (t == T_INT) {
        if (getv(&st[S_INT], &v)) return VD_FORMAT;
        o->last[node] = (int64_t)((uint64_t)o->last[node] + ((v >> 1) ^ (0 - (v & 1))));
        if (!out) return VD_OK;
        char tmp[24]; int len = 0; int64_t x = o->last[node]; uint64_t m = x < 0 ? 0 - (uint64_t)x : (uint64_t)x;
        do { tmp[23 - len++] = (char)('0' + m % 10); m /= 10; } while (m);
        if (x < 0) tmp[23 - len++] = '-';
        return put(out, tmp + 24 - len, (size_t)len);
    }
    if (t == T_NUM) { if (line(&st[S_NUM], &s, &n)) return VD_FORMAT; return out ? put(out, s, n) : VD_OK; }
    if (t == T_STR) {
        if (line(&st[S_TEXT], &s, &n)) return VD_FORMAT;
        if (!out) return VD_OK;
        if ((rc = put8(out, '"')) || (rc = put(out, s, n))) return rc;
        return put8(out, '"');
    }
    if (t == T_ARR) {
        if (getv(&st[S_VAR], &v)) return VD_FORMAT;
        uint32_t elem = o->s->elem[node];
        if (v && !elem) return VD_FORMAT;
        if (out && (rc = put8(out, '['))) return rc;
        for (uint64_t i = 0; i < v && !rc; i++) {
            if (out && i) rc = put8(out, ',');
            if (!rc) rc = value(o, elem, out, depth + 1);     /* each element consumes a tag: v is bounded by them */
        }
        if (!rc && out) rc = put8(out, ']');
        return rc;
    }
    if (t != T_OBJ || getv(&st[S_VAR], &v) || v >= o->nshape) return VD_FORMAT;
    Cur sh = {o->shape[v], o->shapes_raw.end};
    uint64_t cnt, child; int first = 1;
    if (getv(&sh, &cnt)) return VD_FORMAT;
    if (out && (rc = put8(out, '{'))) return rc;
    for (uint64_t i = 0; i < cnt && !rc; i++) {
        if (getv(&sh, &child) || child >= o->s->tree.n || o->s->tree.v[child].parent != node || o->s->tree.v[child].elem) return VD_FORMAT;
        if (!o->loaded[child]) continue;               /* a top level field that was not asked for */
        const Node *nd = &o->s->tree.v[child];
        if (out) {
            if (!first) rc = put8(out, ',');
            if (!rc) rc = put8(out, '"');
            if (!rc) rc = put(out, nd->key, nd->keylen);
            if (!rc) rc = put(out, "\":", 2);
            first = 0;
        }
        if (!rc) rc = value(o, (uint32_t)child, out, depth + 1);
    }
    if (!rc && out) rc = put8(out, '}');
    return rc;
}

static uint32_t field_node(const Store *s, const uint8_t *name, size_t n) {
    for (uint32_t i = 1; i < s->tree.n; i++) {
        const Node *d = &s->tree.v[i];
        if (d->parent == 0 && !d->elem && d->keylen == n && (!n || !memcmp(d->key, name, n))) return i;
    }
    return 0;
}

API int vdoc_info(const Store *s, uint64_t *ndocs, uint32_t *nparts, uint32_t *nchunks, uint32_t *nnodes, const uint8_t **key, size_t *keylen) {
    *ndocs = s->ndocs; *nparts = s->nparts; *nchunks = s->nchunks; *nnodes = s->tree.n; *key = s->key; *keylen = s->keylen;
    return VD_OK;
}

/* the documents of one chunk as lines of JSON */
API int vdoc_chunk(const Store *s, uint32_t id, uint8_t **out, size_t *out_len) {
    if (id >= s->nchunks) return VD_ARG;
    Open o; int rc = open_chunk(s, &s->chunk[id], 0, &o);
    if (rc) return rc;
    Buf b = {0};
    for (uint32_t r = 0; r < o.rows && !rc; r++) { rc = value(&o, 0, &b, 0); if (!rc) rc = put8(&b, '\n'); }
    for (size_t i = 0; i < (size_t)s->tree.n * NKIND && !rc; i++) if (o.st[i].p != o.st[i].end) rc = VD_FORMAT;   /* every value used */
    open_free(&o);
    if (rc) { free(b.p); return rc; }
    *out = b.p; *out_len = b.n;
    return VD_OK;
}

static int row_of_chunk(Open *o, uint32_t row, Buf *b) {
    int rc = VD_OK;
    for (uint32_t r = 0; r < row && !rc; r++) rc = value(o, 0, NULL, 0);
    return rc ? rc : value(o, 0, b, 0);
}

/* key: the JSON text of the key value; with keylen == 0 on an unkeyed store, `row` selects the document.
 * field: a top level name (only its group is read; the result is its value) or NULL for the whole document */
API int vdoc_get(const Store *s, const uint8_t *key, size_t keylen, uint64_t row, const uint8_t *field, size_t fieldlen,
                 uint8_t **out, size_t *out_len) {
    uint32_t only = 0;
    if (field && !(only = field_node(s, field, fieldlen))) return VD_MISSING;
    uint32_t keynode = s->keylen ? field_node(s, s->key, s->keylen) : 0;
    uint64_t h = 0; uint32_t lo, hi;
    if (s->keylen) {
        if (!key) return VD_ARG;
        if (!keynode) return VD_MISSING;
        h = key_hash(key, keylen);
        uint32_t p = (uint32_t)(h % s->nparts);
        lo = s->part_first[p]; hi = s->part_first[p + 1];
        while (hi - lo > 1) { uint32_t mid = (lo + hi) / 2; if (s->chunk[mid].first_hash < h) lo = mid; else hi = mid; }
        hi = s->part_first[p + 1];
    } else {
        if (row >= s->ndocs) return VD_MISSING;
        lo = 0; hi = s->nchunks;
        while (hi - lo > 1) { uint32_t mid = (lo + hi) / 2; if (s->chunk[mid].first_row <= row) lo = mid; else hi = mid; }
        hi = lo + 1;
    }
    for (uint32_t id = lo; id < hi; id++) {
        const Entry *e = &s->chunk[id];
        if (s->keylen && id > lo && e->first_hash > h) break;
        Open o; int rc;
        uint32_t found = UINT32_MAX;
        if (!s->keylen) found = (uint32_t)(row - e->first_row);
        else {
            /* candidates by fingerprint, confirmed by decoding the key column */
            uint16_t want = (uint16_t)h, fp;
            if ((rc = open_chunk(s, e, keynode, &o))) return rc;
            Buf k = {0};
            for (uint32_t r = 0; r < o.rows && !rc && found == UINT32_MAX; r++) {
                memcpy(&fp, o.fp + 2 * (size_t)r, 2);
                k.n = 0;
                rc = value(&o, 0, fp == want ? &k : NULL, 0);
                if (!rc && fp == want) {
                    /* k is {...,"key":value,...} restricted to the key field */
                    const uint8_t *v; size_t vn;
                    if (!find_key(k.p, k.n, s->key, s->keylen, &v, &vn) && vn == keylen && !memcmp(v, key, keylen)) found = r;
                }
            }
            free(k.p); open_free(&o);
            if (rc) return rc;
            if (found == UINT32_MAX) continue;
        }
        if ((rc = open_chunk(s, e, only, &o))) return rc;
        Buf b = {0};
        rc = row_of_chunk(&o, found, &b);
        open_free(&o);
        if (!rc && only) {                 /* cut the field's value out of {"field":value} */
            size_t skip = fieldlen + 4;
            if (b.n <= skip) rc = VD_MISSING;
            else { memmove(b.p, b.p + skip, b.n - skip - 1); b.n -= skip + 1; }
        }
        if (rc) { free(b.p); return rc; }
        *out = b.p; *out_len = b.n;
        return VD_OK;
    }
    return VD_MISSING;
}
