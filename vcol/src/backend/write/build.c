/* write/build.c: the columns a user gives, as stored columns and row spaces. Part of vcol.c, which includes it. */

/* Helpers of the version 5 writer that only look at values: documents -> skeletons and paths, equal strings, marks of near rows. Nothing here reads a stored file. */

typedef struct { uint8_t *p; uint64_t n, cap; } mk_Buf;
static inline int room(mk_Buf *b, uint64_t more) {
    if (b->cap - b->n >= more) return 0;
    uint64_t cap = b->cap * 2 > b->n + more ? b->cap * 2 : b->n + more + 64;
    uint8_t *p = (uint8_t *)realloc(b->p, cap);
    if (!p) return -1;
    b->p = p; b->cap = cap;
    return 0;
}
static inline int mk_put(mk_Buf *b, const void *x, uint64_t n) { if (room(b, n)) return -1; if (n) memcpy(b->p + b->n, x, n); b->n += n; return 0; }
static inline uint64_t few(const uint8_t *p, uint64_t n) {                             /* 1 to 7 bytes as a number, without a call of memcpy */
    if (n < 4) return (uint64_t)p[0] | (uint64_t)p[n / 2] << (8 * (n / 2)) | (uint64_t)p[n - 1] << (8 * (n - 1));
    uint32_t a, b; memcpy(&a, p, 4); memcpy(&b, p + n - 4, 4);
    return (uint64_t)a | (uint64_t)b << (8 * (n - 4));
}
static inline int equal_bytes(const uint8_t *a, const uint8_t *b, uint64_t n) {
    if (n < 8) return !n || few(a, n) == few(b, n);
    uint64_t x, y;
    for (uint64_t k = 0; k + 8 < n; k += 8) { memcpy(&x, a + k, 8); memcpy(&y, b + k, 8); if (x != y) return 0; }
    memcpy(&x, a + n - 8, 8); memcpy(&y, b + n - 8, 8);
    return x == y;
}
static inline uint64_t hash(const uint8_t *p, uint64_t n, uint64_t h) {                /* only finds candidates: equality is always decided by comparing */
    h ^= n * 0x9E3779B97F4A7C15ull;
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; }
    if (n) { const uint64_t v = few(p, n); h = (h ^ v) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; }
    h *= 0xD6E8FEB86659FD93ull;
    return h ^ h >> 32;
}

/* ------------------------------------------------------------------ equal strings */

enum { UNIQUE_AHEAD = 32 };
/* string k lies at ends[k - 1] .. ends[k]. number[k]: the number of its value in the order of first use; first[j]: where value j is first. -> values, or -1; stops when there are more than most */
int64_t v5_unique(const uint8_t *s, const uint64_t *ends, uint64_t n, uint64_t most, uint32_t *number, uint32_t *first) {
    uint64_t size = 1024, used = 0;
    if (n >= 1ull << 32) return -1;
    uint32_t *tab = (uint32_t *)calloc(size, 4); uint32_t *tag = (uint32_t *)malloc((most + 1) * 4);
    if (!tab || !tag) { free(tab); free(tag); return -1; }
    uint64_t ahead[UNIQUE_AHEAD];                                       /* hashes; the places in the table, and then the values there, are in the cache when their turn comes */
    for (uint64_t k = 0; k < n; k++) {
        if (k % UNIQUE_AHEAD == 0) {
            const uint64_t m = n - k < UNIQUE_AHEAD ? n - k : UNIQUE_AHEAD;
            for (uint64_t q = 0; q < m; q++) { const uint64_t a = k + q ? ends[k + q - 1] : 0; ahead[q] = hash(s + a, ends[k + q] - a, 1); __builtin_prefetch(&tab[ahead[q] & (size - 1)]); }
            for (uint64_t q = 0; q < m; q++) { const uint32_t j = tab[ahead[q] & (size - 1)]; if (j) { __builtin_prefetch(&tag[j - 1]); __builtin_prefetch(&first[j - 1]); } }
        }
        uint64_t a = k ? ends[k - 1] : 0, l = ends[k] - a, h = ahead[k % UNIQUE_AHEAD], at = h & (size - 1); uint32_t t = (uint32_t)(h >> 32);
        for (;; at = (at + 1) & (size - 1)) {
            uint32_t j = tab[at];
            if (!j) {
                if (used == most) { free(tab); free(tag); return (int64_t)used + 1; }
                tab[at] = (uint32_t)++used; tag[used - 1] = t; first[used - 1] = (uint32_t)k; number[k] = (uint32_t)used - 1;
                break;
            }
            if (tag[j - 1] == t) { uint64_t f = first[j - 1], b = f ? ends[f - 1] : 0; if (ends[f] - b == l && equal_bytes(s + a, s + b, l)) { number[k] = j - 1; break; } }
        }
        if (2 * used > size) {                                            /* a table twice as large */
            uint32_t *big = (uint32_t *)calloc(2 * size, 4);
            if (!big) { free(tab); free(tag); return -1; }
            size *= 2;
            for (uint32_t j = 0; j < used; j++) { uint64_t f = first[j], b = f ? ends[f - 1] : 0, to = hash(s + b, ends[f] - b, 1) & (size - 1); while (big[to]) to = (to + 1) & (size - 1); big[to] = j + 1; }
            free(tab); tab = big;
        }
    }
    free(tab); free(tag);
    return (int64_t)used;
}

/* the same with several threads and for many strings: equal ones have equal hashes, so the strings are dealt out by 6 bits of theirs and every pile is searched alone, in a table that
 * fits the cache. What it finds is the first string that is equal; the numbers are given at the end, in order */
enum { PILES = 64, PILE_LEAST = 1 << 15, PILE_PIECE = 1 << 15 };
typedef struct {
    const uint8_t *s; const uint64_t *ends; uint64_t n, most, pieces;
    uint64_t *h; uint32_t *row, *number; uint32_t (*at)[PILES];      /* hashes; rows by pile; where each piece puts its rows of a pile, then where the piles end */
    uint64_t start[PILES + 1], used, bad;                            /* used, bad: atomic */
} Piles;
static inline void pile_hash(uint64_t p, void *ctx) {
    Piles *u = (Piles *)ctx;
    const uint64_t a = p * PILE_PIECE, b = u->n - a < PILE_PIECE ? u->n : a + PILE_PIECE;
    uint32_t c[PILES] = {0};
    for (uint64_t k = a, from = a ? u->ends[a - 1] : 0; k < b; from = u->ends[k++]) { const uint64_t h = u->h[k] = hash(u->s + from, u->ends[k] - from, 1); c[h >> 58]++; }
    memcpy(u->at[p], c, sizeof c);
}
static inline void pile_deal(uint64_t p, void *ctx) {
    Piles *u = (Piles *)ctx;
    const uint64_t a = p * PILE_PIECE, b = u->n - a < PILE_PIECE ? u->n : a + PILE_PIECE;
    for (uint64_t k = a; k < b; k++) u->row[u->at[p][u->h[k] >> 58]++] = (uint32_t)k;
}
static inline void pile_search(uint64_t p, void *ctx) {
    Piles *u = (Piles *)ctx;
    typedef struct { uint32_t tag, row; } Place;                     /* row: 1 more than it is, 0: free */
    const uint32_t *row = u->row + u->start[p]; const uint64_t n = u->start[p + 1] - u->start[p];
    uint64_t size = 1024, used = 0, told = 0;
    if (!n || v9_atomic_load_u64(&u->used) > u->most) return;
    Place *t = (Place *)calloc(size, sizeof *t);
    if (!t) { v9_atomic_fetch_add_u64(&u->bad, 1); return; }
    for (uint64_t i = 0; i < n; i++) {
        const uint32_t k = row[i]; const uint64_t h = u->h[k], a = k ? u->ends[k - 1] : 0, l = u->ends[k] - a; const uint32_t tag = (uint32_t)(h >> 26);
        if (i + 8 < n) __builtin_prefetch(&t[u->h[row[i + 8]] & (size - 1)]);
        for (uint64_t at = h & (size - 1);; at = (at + 1) & (size - 1)) {
            if (!t[at].row) { t[at].tag = tag; t[at].row = k + 1; u->number[k] = k; used++; break; }
            if (t[at].tag == tag) { const uint32_t f = t[at].row - 1; const uint64_t b = f ? u->ends[f - 1] : 0; if (u->ends[f] - b == l && equal_bytes(u->s + a, u->s + b, l)) { u->number[k] = f; break; } }
        }
        if (used - told == 4096) { told = used; if (v9_atomic_fetch_add_u64(&u->used, 4096) + 4096 > u->most) { free(t); return; } }      /* too many already: nobody goes on */
        if (2 * used > size) {
            Place *big = (Place *)calloc(2 * size, sizeof *t);
            if (!big) { free(t); v9_atomic_fetch_add_u64(&u->bad, 1); return; }
            for (uint64_t j = 0; j < size; j++) if (t[j].row) { uint64_t to = u->h[t[j].row - 1] & (2 * size - 1); while (big[to].row) to = (to + 1) & (2 * size - 1); big[to] = t[j]; }
            free(t); t = big; size *= 2;
        }
    }
    v9_atomic_fetch_add_u64(&u->used, used - told);
    free(t);
}
static inline int64_t unique_by_piles(int threads, const uint8_t *s, const uint64_t *ends, uint64_t n, uint64_t most, uint32_t *number, uint32_t *first) {
    if (n < PILE_LEAST || n >= UINT32_MAX) return v5_unique(s, ends, n, most, number, first);
    Piles u = {.s = s, .ends = ends, .n = n, .most = most, .pieces = (n + PILE_PIECE - 1) / PILE_PIECE, .number = number};
    u.h = (uint64_t *)malloc(n * 8); u.row = (uint32_t *)malloc(n * 4); u.at = (uint32_t (*)[PILES])malloc(u.pieces * sizeof *u.at);
    int64_t used = -1;
    if (u.h && u.row && u.at) {
        w5_map(threads, u.pieces, pile_hash, &u);
        uint32_t sum = 0;
        for (uint32_t p = 0; p < PILES; p++) { u.start[p] = sum; for (uint64_t q = 0; q < u.pieces; q++) { const uint32_t c = u.at[q][p]; u.at[q][p] = sum; sum += c; } }
        u.start[PILES] = sum;
        w5_map(threads, u.pieces, pile_deal, &u);
        w5_map(threads, PILES, pile_search, &u);
        if (u.used > most) used = (int64_t)most + 1;
        else if (!u.bad) { uint32_t m = 0; for (uint64_t k = 0; k < n; k++) { if (number[k] == k) { first[m] = (uint32_t)k; number[k] = m++; } else number[k] = number[number[k]]; } used = m; }
    }
    free(u.h); free(u.row); free(u.at);
    return used;
}

/* all texts, nulls apart, are UTF-8. In one run of bytes that is UTF-8, a text is not when it begins inside a character */
enum { TEXT_PIECE = 1 << 15 };
typedef struct { const W5In *in; uint64_t bad; } Texts;              /* bad: atomic */
static inline void texts_check(uint64_t p, void *ctx) {
    Texts *t = (Texts *)ctx; const W5In *in = t->in;
    const uint64_t a = p * TEXT_PIECE, b = in->rows - a < TEXT_PIECE ? in->rows : a + TEXT_PIECE, from = a ? in->ends[a - 1] : 0, to = in->ends[b - 1];
    if (v9_atomic_load_u64(&t->bad)) return;
    uint64_t back = 0, at = from; unsigned inside = 0;
    for (uint64_t r = a; r < b; r++) { back |= in->ends[r] < at; at = in->ends[r]; }
    if (!back) {
        for (uint64_t r = a; r < b; r++) { const uint64_t x = r ? in->ends[r - 1] : 0; if (x < to) inside |= (in->bytes[x] & 0xC0) == 0x80; }
        if (!inside && wj_utf8(in->bytes + from, to - from)) return;
    }
    v9_atomic_fetch_add_u64(&t->bad, 1);                             /* or a null has other bytes: who asked looks at them one by one */
}

/* ------------------------------------------------------------------ marks of near rows */

/* per row 17 sums: the whole row; then for each of 8 pieces the piece as it is and without its first value (0: all its values are the same). Equal rows have equal sums */
void v5_marks(const uint8_t *x, uint64_t rows, uint64_t items, uint32_t w, uint64_t *out) {
#define MARKS(T) for (uint64_t r = 0; r < rows; r++, out += 17) { \
        uint64_t all = 0, m = 0x9E3779B97F4A7C15ull; \
        for (unsigned k = 0; k < 8; k++) { \
            uint64_t a = k * items / 8, b = (k + 1) * items / 8, s = 0, t = 0; T f = 0, any = 0; \
            if (a < b) memcpy(&f, x + a * sizeof f, sizeof f); \
            for (uint64_t i = a; i < b; i++) { T v; memcpy(&v, x + i * sizeof v, sizeof v); any |= (T)(v ^ f); s += (uint64_t)v * m; t += (uint64_t)(T)(v - f) * m; m = m * 0xD1342543DE82EF95ull + 2; } \
            all = (all ^ s) * 0xD6E8FEB86659FD93ull; \
            out[1 + 2 * k] = any ? s | 1 : 0; out[2 + 2 * k] = any ? t | 1 : 0; \
        } \
        out[0] = all; x += items * sizeof(T); \
    }
    if (w == 1) { MARKS(uint8_t) } else if (w == 2) { MARKS(uint16_t) } else if (w == 4) { MARKS(uint32_t) } else { MARKS(uint64_t) }
}

/* ------------------------------------------------------------------ documents */

enum { KI, KF, KS, KB, KN, KINDS };
static const char LETTER[KINDS + 1] = "ifsbn";
typedef struct { uint32_t parent; uint64_t key, klen, text, tlen, path, plen; uint32_t number[KINDS]; uint32_t items; } mk_Node;     /* one place in the documents; offsets into names */
typedef struct { uint32_t node; uint8_t kind; mk_Buf rows, values, ends; } Path;
struct V5Shred {
    mk_Buf names, skel, sends, number, nodes, paths;
    uint32_t *ntab, *stab; uint64_t nsize, ssize, nnodes, npaths, nskel;
    const uint8_t *p, *end; uint32_t row, depth;
};
#define NODE(s, i) ((mk_Node *)(void *)(s)->nodes.p + (i))
#define PATHS(s, i) ((Path *)(void *)(s)->paths.p + (i))

void v5_shred_free(V5Shred *s) {
    if (!s) return;
    for (uint64_t k = 0; k < s->npaths; k++) { free(PATHS(s, k)->rows.p); free(PATHS(s, k)->values.p); free(PATHS(s, k)->ends.p); }
    free(s->names.p); free(s->skel.p); free(s->sends.p); free(s->number.p); free(s->nodes.p); free(s->paths.p); free(s->ntab); free(s->stab); free(s);
}
static inline uint32_t mk_r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* a string as json.dumps writes it. -1: not UTF-8 that Python can encode */
static inline int quoted(mk_Buf *b, const uint8_t *k, uint64_t n) {
    static const char hex[] = "0123456789abcdef";
    if (room(b, 6 * n + 2)) return -1;
    uint8_t *o = b->p + b->n; *o++ = '"';
    for (uint64_t i = 0; i < n;) {
        uint32_t c = k[i++]; unsigned more = c < 0x80 ? 0 : c >> 5 == 6 ? 1 : c >> 4 == 14 ? 2 : c >> 3 == 30 ? 3 : 9;
        if (more > n - i) return -1;
        if (more) { c &= 0x3Fu >> more; while (more--) c = c << 6 | (k[i++] & 63); }
        if (c >= 0xD800 && c < 0xE000) return -1;
        const char *two = c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\r' ? "\\r" : c == '\t' ? "\\t" : c == '\f' ? "\\f" : c == '\b' ? "\\b" : NULL;
        if (two) { *o++ = (uint8_t)two[0]; *o++ = (uint8_t)two[1]; continue; }
        if (c >= 32 && c < 127) { *o++ = (uint8_t)c; continue; }
        uint32_t u[2] = {c, 0}; unsigned parts = 1;
        if (c > 0xFFFF) { u[0] = 0xD800 + ((c - 0x10000) >> 10); u[1] = 0xDC00 + ((c - 0x10000) & 1023); parts = 2; }
        for (unsigned j = 0; j < parts; j++) { *o++ = '\\'; *o++ = 'u'; for (int q = 12; q >= 0; q -= 4) *o++ = (uint8_t)hex[u[j] >> q & 15]; }
    }
    *o++ = '"'; b->n = (uint64_t)(o - b->p);
    return 0;
}
/* the place below `parent` with this key; klen = UINT64_MAX: the items of a list. -> its number, or -1 */
static inline int64_t below(V5Shred *s, uint32_t parent, const uint8_t *key, uint64_t klen) {
    int list = klen == UINT64_MAX;
    if (list && NODE(s, parent)->items) return NODE(s, parent)->items;
    uint64_t at = 0;
    if (!list) for (at = hash(key, klen, parent) & (s->nsize - 1); s->ntab[at]; at = (at + 1) & (s->nsize - 1)) {
        const mk_Node *q = NODE(s, s->ntab[at]);
        if (q->parent == parent && q->klen == klen && (!klen || !memcmp(s->names.p + q->key, key, klen))) return s->ntab[at];
    }
    mk_Node q = {0};
    q.parent = parent; q.klen = klen;
    mk_Node up = *NODE(s, parent);
    if (!list) {
        q.key = s->names.n; if (mk_put(&s->names, key, klen)) return -1;
        q.text = s->names.n; if (quoted(&s->names, key, klen) || mk_put(&s->names, ":", 1)) return -1;
        q.tlen = s->names.n - q.text;
    }
    q.path = s->names.n;
    if (room(&s->names, up.plen + 1 + (list ? 2 : klen + q.tlen))) return -1;
    if (mk_put(&s->names, s->names.p + up.path, up.plen)) return -1;
    if (list) { if (mk_put(&s->names, "[]", 2)) return -1; }
    else {
        int odd = !klen;                                                 /* a name that could be taken for a path is quoted */
        for (uint64_t i = 0; i < klen; i++) odd |= key[i] == '.' || key[i] == '"' || key[i] == '[' || !key[i];
        if ((up.plen && mk_put(&s->names, ".", 1)) || (odd ? mk_put(&s->names, s->names.p + q.text, q.tlen - 1) : mk_put(&s->names, s->names.p + q.key, klen))) return -1;
    }
    q.plen = s->names.n - q.path;
    if (s->nnodes >= 1u << 24 || mk_put(&s->nodes, &q, sizeof q)) return -1;
    uint32_t no = (uint32_t)s->nnodes++;
    if (list) { NODE(s, parent)->items = no; return no; }
    s->ntab[at] = no;
    if (2 * s->nnodes > s->nsize) {
        uint32_t *big = (uint32_t *)calloc(2 * s->nsize, 4);
        if (!big) return -1;
        s->nsize *= 2;
        for (uint32_t i = 1; i < s->nnodes; i++) { const mk_Node *z = NODE(s, i); if (z->klen == UINT64_MAX) continue; uint64_t to = hash(s->names.p + z->key, z->klen, z->parent) & (s->nsize - 1); while (big[to]) to = (to + 1) & (s->nsize - 1); big[to] = i; }
        free(s->ntab); s->ntab = big;
    }
    return no;
}
static inline Path *path_of(V5Shred *s, uint32_t node, int kind, uint32_t *no) {
    if (!NODE(s, node)->number[kind]) {
        Path q; memset(&q, 0, sizeof q); q.node = node; q.kind = (uint8_t)kind;
        if (mk_put(&s->paths, &q, sizeof q)) return NULL;
        NODE(s, node)->number[kind] = (uint32_t)++s->npaths;
    }
    *no = NODE(s, node)->number[kind] - 1;
    return PATHS(s, *no);
}
static inline int put_decimal(mk_Buf *b, uint32_t v, char before, char after) {
    uint8_t t[16]; int k = 16;
    t[--k] = (uint8_t)after; do t[--k] = (uint8_t)('0' + v % 10); while (v /= 10); if (before) t[--k] = (uint8_t)before;
    return mk_put(b, t + k, (uint64_t)(16 - k));
}
/* reads one plain value: its kind, 8 bytes of it, or a string. KINDS: not a plain value (nothing is read) or one that only Python handles */
static inline int scalar(V5Shred *s, uint64_t *v, const uint8_t **str) {
    const uint8_t *p = s->p; uint64_t left = (uint64_t)(s->end - p);
    if (!left) return KINDS;
    switch (*p) {
    case 'i': if (left < 5) return KINDS; *v = (uint64_t)(int64_t)(int32_t)mk_r32(p + 1); s->p += 5; return KI;
    case 'T': case 'F': *v = *p == 'T'; s->p++; return KB;
    case 'g': { if (left < 9) return KINDS; memcpy(v, p + 1, 8); if ((*v >> 52 & 2047) == 2047) return KINDS; s->p += 9; return KF; }
    case 'l': {                                                          /* digits of 15 bits */
        if (left < 5) return KINDS;
        int32_t n = (int32_t)mk_r32(p + 1); uint32_t m = n < 0 ? 0u - (uint32_t)n : (uint32_t)n; uint64_t x = 0;
        if (!m || m > 5 || left < 5 + 2 * (uint64_t)m) return KINDS;
        for (uint32_t k = m; k--;) { uint32_t d = p[5 + 2 * k] | (uint32_t)p[6 + 2 * k] << 8; if (x >> 49) return KINDS; x = x << 15 | d; }
        if (x > (n < 0 ? 1ull << 63 : (1ull << 63) - 1)) return KINDS;
        *v = n < 0 ? 0 - x : x; s->p += 5 + 2 * m; return KI;
    }
    case 'u': {
        if (left < 5 || mk_r32(p + 1) > left - 5) return KINDS;
        *v = mk_r32(p + 1); *str = p + 5; s->p += 5 + *v; return KS;
    }
    }
    return KINDS;
}
static inline int lone(const uint8_t *p, uint64_t n) { for (uint64_t i = 0; i + 1 < n; i++) if (p[i] == 0xED && p[i + 1] >= 0xA0) return 1; return 0; }
static inline int keep(V5Shred *s, Path *q, int kind, uint64_t v, const uint8_t *str) {
    if (mk_put(&q->rows, &s->row, 4)) return -1;
    if (kind == KB) { uint8_t b = (uint8_t)v; return mk_put(&q->values, &b, 1); }
    if (kind == KN) { uint32_t b = (uint32_t)v; return mk_put(&q->values, &b, 4); }
    if (kind != KS) return mk_put(&q->values, &v, 8);
    if (lone(str, v) || mk_put(&q->values, str, v)) return -1;
    return mk_put(&q->ends, &q->values.n, 8);
}
static inline int walk(V5Shred *s, uint32_t node) {
    uint64_t v = 0; const uint8_t *str = NULL; uint32_t no;
    int kind = scalar(s, &v, &str), rc = -1;
    if (kind < KINDS) {
        Path *q = path_of(s, node, kind, &no);
        return !q || keep(s, q, kind, v, str) ? -1 : put_decimal(&s->skel, no, 1, ';');
    }
    if (s->p == s->end || ++s->depth > 500) return -1;
    uint8_t tag = *s->p++;
    if (tag == 'N') rc = mk_put(&s->skel, "null", 4);
    else if (tag == '{') {
        if (mk_put(&s->skel, "{", 1)) return -1;
        for (int more = 0;; more = 1) {
            if (s->p == s->end) return -1;
            if (*s->p == '0') { s->p++; break; }
            if (scalar(s, &v, &str) != KS) return -1;
            int64_t to = below(s, node, str, v);
            if (to < 0 || (more && mk_put(&s->skel, ",", 1)) || mk_put(&s->skel, s->names.p + NODE(s, to)->text, NODE(s, to)->tlen) || walk(s, (uint32_t)to)) return -1;
        }
        rc = mk_put(&s->skel, "}", 1);
    } else if (tag == '[' || tag == '(') {
        if (s->end - s->p < 4) return -1;
        uint32_t n = mk_r32(s->p); const uint8_t *start = s->p += 4; int first = KINDS;
        int64_t items = below(s, node, NULL, UINT64_MAX);
        if (items < 0) return -1;
        for (uint32_t k = 0; k < n; k++) { int q = scalar(s, &v, &str); if (!k) first = q; if (q != first || q == KINDS) { first = KINDS; break; } }
        s->p = start;
        if (n && first < KINDS) {                                        /* plain values of one kind */
            uint32_t count, vals;
            Path *q = path_of(s, (uint32_t)items, KN, &count);
            if (!q || keep(s, q, KN, n, NULL) || !path_of(s, (uint32_t)items, first, &vals) || put_decimal(&s->skel, count, 2, ',') || put_decimal(&s->skel, vals, 0, ';')) return -1;
            for (uint32_t k = 0; k < n; k++) { scalar(s, &v, &str); if (keep(s, PATHS(s, vals), first, v, str)) return -1; }
            rc = 0;
        } else {
            if (mk_put(&s->skel, "[", 1)) return -1;
            for (uint32_t k = 0; k < n; k++) if ((k && mk_put(&s->skel, ",", 1)) || walk(s, (uint32_t)items)) return -1;
            rc = mk_put(&s->skel, "]", 1);
        }
    }
    s->depth--;
    return rc;
}
/* m: marshal.dumps(list of documents, 2). NULL: something in it needs the Python code, or no memory */
V5Shred *v5_shred(const uint8_t *m, uint64_t len) {
    V5Shred *s = (V5Shred *)calloc(1, sizeof *s);
    mk_Node root = {0};
    if (!s) return NULL;
    s->nsize = s->ssize = 1024; s->ntab = (uint32_t *)calloc(1024, 4); s->stab = (uint32_t *)calloc(1024, 4);
    if (!s->ntab || !s->stab || len < 5 || m[0] != '[' || mk_put(&s->nodes, &root, sizeof root)) goto bad;
    s->nnodes = 1;
    uint32_t n = mk_r32(m + 1);
    s->p = m + 5; s->end = m + len;
    if (room(&s->number, 4ull * n + 4)) goto bad;
    for (s->row = 0; s->row < n; s->row++) {
        uint64_t from = s->skel.n;
        if (s->p == s->end) goto bad;
        s->depth = 0;
        if (*s->p == 'N') s->p++; else if (walk(s, 0)) goto bad;
        uint64_t l = s->skel.n - from, at = hash(s->skel.p ? s->skel.p + from : m, l, 2) & (s->ssize - 1); uint64_t *e;
        for (;; at = (at + 1) & (s->ssize - 1)) {                        /* the same skeleton is kept once */
            uint32_t j = s->stab[at]; e = (uint64_t *)(void *)s->sends.p;
            if (!j) { s->stab[at] = (uint32_t)++s->nskel; if (mk_put(&s->sends, &s->skel.n, 8)) goto bad; j = (uint32_t)s->nskel; mk_put(&s->number, &(uint32_t){j - 1}, 4); break; }
            uint64_t b = j > 1 ? e[j - 2] : 0;
            if (e[j - 1] - b == l && (!l || !memcmp(s->skel.p + b, s->skel.p + from, l))) { s->skel.n = from; mk_put(&s->number, &(uint32_t){j - 1}, 4); break; }
        }
        if (2 * s->nskel > s->ssize) {
            uint32_t *big = (uint32_t *)calloc(2 * s->ssize, 4);
            if (!big) goto bad;
            s->ssize *= 2; e = (uint64_t *)(void *)s->sends.p;
            for (uint32_t j = 0; j < s->nskel; j++) { uint64_t b = j ? e[j - 1] : 0, to = hash(s->skel.p + b, e[j] - b, 2) & (s->ssize - 1); while (big[to]) to = (to + 1) & (s->ssize - 1); big[to] = j + 1; }
            free(s->stab); s->stab = big;
        }
    }
    if (s->p == s->end) return s;
bad:
    v5_shred_free(s);
    return NULL;
}
/* what 0: skeletons (bytes, size, ends, how many; number per document) | 1 + k: path k (name, its length, values, their bytes, rows, how many, ends, letter). -> how many paths */
uint64_t v5_shred_get(const V5Shred *s, uint64_t what, uint64_t o[8]) {
    memset(o, 0, 64);
    if (!what) { o[0] = (uint64_t)(uintptr_t)s->skel.p; o[1] = s->skel.n; o[2] = (uint64_t)(uintptr_t)s->sends.p; o[3] = s->nskel; o[4] = (uint64_t)(uintptr_t)s->number.p; }
    else if (what <= s->npaths) {
        const Path *q = PATHS(s, what - 1); const mk_Node *n = NODE(s, q->node);
        o[0] = (uint64_t)(uintptr_t)(s->names.p + n->path); o[1] = n->plen; o[2] = (uint64_t)(uintptr_t)q->values.p; o[3] = q->values.n;
        o[4] = (uint64_t)(uintptr_t)q->rows.p; o[5] = q->rows.n / 4; o[6] = (uint64_t)(uintptr_t)q->ends.p; o[7] = (uint64_t)LETTER[q->kind];
    }
    return s->npaths;
}
#undef MARKS
#undef NODE
#undef PATHS

/* The columns a user gives -> stored columns and row spaces, see w5build.h. */

#define FEW 64
#define SMALL 16384

typedef struct { uint32_t col; char name[32]; uint32_t name_len; uint8_t *data; uint64_t len; int critical; } DocExt;
struct W5B {
    W5Col *cols; uint32_t ncols, capcols;
    W5Space *spaces; uint32_t nspaces, capspaces;
    uint32_t root;                                     /* the row space of the table that is being built */
    int has_rows;                                      /* its rows are known */
    W5Keep bld_keep;                                       /* memory the columns point to */
    const W5Opt *opt;
    const W5In *in; uint32_t nin; uint32_t *number, nnumber;      /* in: of the table that is being built; number: of all tables, one after the other */
    uint8_t seed[16]; int has_seed;
    int content;
    uint32_t max_shred_cols;
    DocExt *doc_exts; uint32_t ndoc_exts, capdoc_exts;
    char *err; size_t errlen;
    WJDoc doc;
    WJDoc pool[64]; uint32_t depth;                  /* one parse buffer per level of nesting */
    const uint8_t *hide; uint32_t hide_space;        /* inside a struct: where it is null, for the columns in its rows. table/structs.c */
    int plain;                                       /* the column that is being written is a list as it is (W5In.plain): equal cells stand there as often as they come */
    int once;                                        /* the different structs of a column are being written: no index below an index */
};
static inline void w5b_add_ext(W5B *b, uint32_t col, const char *name, uint8_t *data, uint64_t len) {
    if (b->ndoc_exts == b->capdoc_exts) {
        b->capdoc_exts = b->capdoc_exts ? b->capdoc_exts * 2 : 8;
        b->doc_exts = (DocExt *)w5_realloc(b->doc_exts, b->capdoc_exts * sizeof *b->doc_exts);
    }
    DocExt *e = &b->doc_exts[b->ndoc_exts++];
    e->col = col;
    e->name_len = (uint32_t)strlen(name);
    if (e->name_len >= sizeof e->name) e->name_len = sizeof e->name - 1;
    memcpy(e->name, name, e->name_len);
    e->name[e->name_len] = 0;
    e->data = data;
    e->len = len;
    e->critical = 0;
}

static inline void *bld_keep(W5B *b, void *p) {
    W5Keep *k = &b->bld_keep;
    if (k->n == k->cap) { k->cap = k->cap * 2 + 16; k->p = (void **)w5_realloc(k->p, k->cap * sizeof *k->p); }
    k->p[k->n++] = p;
    return p;
}
void w5b_keep_free(W5Keep *k) { for (uint32_t i = 0; i < k->n; i++) free(k->p[i]); free(k->p); memset(k, 0, sizeof *k); }
static inline int bld_fail(W5B *b, const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (b->err && !b->err[0]) vsnprintf(b->err, b->errlen, f, a);
    va_end(a);
    return -1;
}
static inline W5A owned(W5B *b, uint64_t n, int w, char k) { W5A x = w5a_new(n, w, k); bld_keep(b, x.p); x.own = 0; return x; }

/* ---------------------------------------------------------------- stored columns */

typedef struct { uint32_t elem; int has_elem; const uint32_t *shape; uint32_t nshape; int has_shape; const uint8_t *tail; uint32_t tail_len; uint8_t order, quality; double target; } Kw;
static inline uint32_t bld_add(W5B *b, const uint8_t *name, uint32_t nl, uint32_t dtype, uint32_t parent, uint32_t space, uint8_t role, const W5A *data, const uint32_t *dims, uint32_t ndims, const Kw *kw) {
    if (b->ncols == b->capcols) { b->capcols = b->capcols * 2 + 16; b->cols = (W5Col *)w5_realloc(b->cols, b->capcols * sizeof *b->cols); }
    W5Col *c = &b->cols[b->ncols];
    memset(c, 0, sizeof *c);
    c->name = (uint8_t *)name; c->name_len = nl;
    c->dtype = dtype; c->parent = parent; c->space = space; c->role = role;
    c->beside = -1;
    c->elem = kw && kw->has_elem ? kw->elem : 0;
    if (data) {
        c->data = *data; c->has_data = 1;
        c->ndims = ndims;
        for (uint32_t k = 0; k < ndims; k++) c->dims[k] = dims[k];
        if (!(kw && kw->has_elem)) c->elem = dtype;
        if (!(kw && kw->has_shape)) { c->nshape = ndims; for (uint32_t k = 0; k < ndims; k++) c->shape[k] = dims[k]; }
    }
    if (kw && kw->has_shape) { c->nshape = kw->nshape; for (uint32_t k = 0; k < kw->nshape; k++) c->shape[k] = kw->shape[k]; }
    if (kw) { c->tail = (uint8_t *)kw->tail; c->tail_len = kw->tail_len; c->order = kw->order; c->quality = kw->quality; c->target = kw->target; }
    return b->ncols++;
}
static inline uint32_t add_data(W5B *b, const uint8_t *name, uint32_t nl, uint32_t dtype, uint32_t parent, uint32_t space, uint8_t role, W5A data) {
    return bld_add(b, name, nl, dtype, parent, space, role, &data, NULL, 0, NULL);
}
/* the hidden name of a child: NUL, the parent's name, NUL, label */
static inline const uint8_t *kid(W5B *b, uint32_t parent, const char *label, uint32_t ll, uint32_t *nl) {
    const W5Col *c = &b->cols[parent];
    int nul = c->name_len && c->name[0] == 0;
    uint32_t n = (nul ? 0 : 1) + c->name_len + 1 + ll;
    uint8_t *o = (uint8_t *)bld_keep(b, w5_alloc(n + 1)), *q = o;
    if (!nul) *q++ = 0;
    memcpy(q, c->name, c->name_len); q += c->name_len;
    *q++ = 0;
    memcpy(q, label, ll);
    *nl = n;
    return o;
}
#define KID(b, p, lit, nl) kid(b, p, lit, sizeof lit - 1, nl)
static inline uint32_t space_of(W5B *b, uint32_t parent, uint64_t rows) {
    if (b->nspaces == b->capspaces) { b->capspaces = b->capspaces * 2 + 8; b->spaces = (W5Space *)w5_realloc(b->spaces, b->capspaces * sizeof *b->spaces); }
    b->spaces[b->nspaces].parent = parent; b->spaces[b->nspaces].rows = rows; b->spaces[b->nspaces].ends = W5_NONE;
    return b->nspaces++;
}
static inline void valid_col(W5B *b, uint32_t parent, uint32_t space, const uint8_t *present, uint64_t n) {
    if (!present) return;
    uint64_t nulls = 0;
    for (uint64_t k = 0; k < n; k++) nulls += !present[k];
    if (!nulls) return;
    if (b->hide && b->hide_space == space) {                          /* nulls that only come from the struct around it are said there */
        uint64_t own = 0;
        for (uint64_t k = 0; k < n; k++) own += !present[k] && b->hide[k];
        if (!own) return;
    }
    b->cols[parent].nulls = nulls;
    W5A v = owned(b, n, 1, 'u');
    for (uint64_t k = 0; k < n; k++) v.p[k] = present[k] ? 1 : 0;
    uint32_t nl;
    const uint8_t *nm = KID(b, parent, "valid", &nl);
    add_data(b, nm, nl, 0x50, parent, space, W5R_VALID, v);
}
/* an ends column and the row space of the items -> that space */
static inline uint32_t ends_col(W5B *b, uint32_t parent, uint32_t space, const uint64_t *counts, uint64_t n) {
    W5A e = owned(b, n, 8, 'u');
    uint64_t t = 0;
    for (uint64_t k = 0; k < n; k++) { t += counts[k]; memcpy(e.p + 8 * k, &t, 8); }
    uint32_t s = space_of(b, space, t), nl;
    const uint8_t *nm = KID(b, parent, "ends", &nl);
    b->spaces[s].ends = add_data(b, nm, nl, 0x53, parent, space, W5R_ENDS, e);
    return s;
}
static inline int width_code(int w) { return w == 1 ? 0x50 : w == 2 ? 0x51 : 0x52; }
static inline int digits3(uint64_t n) { return n < 256 ? 1 : n < 65536 ? 2 : 4; }

/* strings back to back (string k ends at ends[k]): unique values and an index when values repeat, else ends and bytes.
 * found: number per string and the first string of every value, when known */
static inline void packed(W5B *b, uint32_t i, uint32_t space, const uint8_t *data, const uint64_t *ends, uint64_t n, uint32_t *number, const uint32_t *first, uint64_t m) {
    uint32_t *num = number, *fst = (uint32_t *)first;
    int own = 0;
    if (!num && n > 1 && !b->opt->safe && !b->plain) {
        uint64_t most = (uint64_t)(.6 * (double)n);
        num = (uint32_t *)w5_alloc(n * 4 + 4);
        fst = (uint32_t *)w5_alloc((most + 1) * 4 + 4);
        int64_t got = unique_by_piles(threads_for(b->opt->threads), data, ends, n, most, num, fst);
        own = 1;
        m = got >= 0 && (uint64_t)got <= most ? (uint64_t)got : UINT64_MAX;
    }
    if (num && n > 1 && m != UINT64_MAX && (double)m <= .6 * (double)n) {
        int by_value = m <= 65536, w = digits3(m - 1), kind = by_value ? 1 : 2;
        uint64_t size = 0;
        for (uint64_t j = 0; j < m; j++) size += ends[fst[j]] - (fst[j] ? ends[fst[j] - 1] : 0);
        uint8_t *out = (uint8_t *)bld_keep(b, w5_alloc(size + 1));
        uint64_t *stop = (uint64_t *)bld_keep(b, w5_alloc(m * 8 + 8));
        uint32_t *nb = (uint32_t *)w5_alloc(n * 4 + 4);
        memcpy(nb, num, n * 4);
        if (v5_text_sort(data, ends, nb, n, fst, m, kind, stop, out) < 0) { fputs("vcol writer: out of memory\n", stderr); abort(); }
        W5A idx = owned(b, n, w, 'u');
        vk()->resize(idx.p, (unsigned)w, (const uint8_t *)nb, n, 4);
        free(nb);
        uint32_t nl;
        const uint8_t *nm = KID(b, i, "index", &nl);
        Kw kw = {0}; kw.order = (uint8_t)kind;
        bld_add(b, nm, nl, (uint32_t)width_code(w), i, space, W5R_INDEX, &idx, NULL, 0, &kw);
        uint32_t s = space_of(b, space, m);
        nm = KID(b, i, "unique", &nl);
        uint32_t u = bld_add(b, nm, nl, b->cols[i].dtype, i, s, W5R_UNIQUE, NULL, NULL, 0, &kw);
        space = s; i = u; data = out; ends = stop; n = m;
    }
    if (own) { free(num); free(fst); }
    uint64_t total = n ? ends[n - 1] : 0;
    uint32_t s = space_of(b, space, total), nl;
    W5A e = w5a(ends, n, 8, 'u');
    const uint8_t *nm = KID(b, i, "ends", &nl);
    b->spaces[s].ends = add_data(b, nm, nl, 0x53, i, space, W5R_ENDS, e);
    nm = KID(b, i, "units", &nl);
    add_data(b, nm, nl, 0x50, i, s, W5R_UNITS, w5a(data, total, 1, 'u'));
}
/* texts given as bytes and ends; null rows (valid 0) become empty */
static inline void strings(W5B *b, uint32_t i, uint32_t space, const uint8_t *data, const uint64_t *ends, uint64_t n, const uint8_t *valid) {
    if (valid) {
        uint64_t total = 0;
        for (uint64_t k = 0; k < n; k++) if (valid[k]) total += ends[k] - (k ? ends[k - 1] : 0);
        uint8_t *d = (uint8_t *)bld_keep(b, w5_alloc(total + 1));
        uint64_t *e = (uint64_t *)bld_keep(b, w5_alloc(n * 8 + 8)), at = 0;
        for (uint64_t k = 0; k < n; k++) {
            if (valid[k]) { uint64_t a = k ? ends[k - 1] : 0; memcpy(d + at, data + a, ends[k] - a); at += ends[k] - a; }
            e[k] = at;
        }
        data = d; ends = e;
    }
    packed(b, i, space, data, ends, n, NULL, NULL, 0);
}

/* ---------------------------------------------------------------- rows */

/* JPEG files of a column as Lepton files, each only where that is smaller. 0: none is, and nothing was stored */
typedef struct { const W5In *in; const W5Opt *o; uint8_t **z; int64_t *n; } JpegJob;
static void jpeg_job(uint64_t r, void *ctx) {
    JpegJob *j = (JpegJob *)ctx;
    const uint64_t a = r ? j->in->ends[r - 1] : 0, len = j->in->ends[r] - a;
    if ((j->in->valid && !j->in->valid[r]) || w5_format_of(j->in->bytes + a, len) != 2 || w5_late(j->o)) return;
    j->n[r] = w5_lepton_pack(j->in->bytes + a, len, &j->z[r]);
}
/* what zstd leaves of n bytes, quickly. No room: as if nothing were left out */
static uint64_t jpeg_left(const uint8_t *p, uint64_t n) {
    const size_t cap = ZSTD_compressBound((size_t)n);
    uint8_t *z = (uint8_t *)malloc(cap + 1);
    const size_t m = z ? ZSTD_compress(z, cap, p, (size_t)n, 1) : (size_t)n;
    free(z);
    return ZSTD_isError(m) || m > n ? n : m;
}
static int jpeg_files(W5B *b, uint32_t i, uint32_t space, const W5In *in, uint64_t n) {
    const W5Opt *o = b->opt;
    if (!n || in->arr.code != 0xE1 || !o->lepton) return 0;
    JpegJob j = {in, o, (uint8_t **)w5_zalloc(n * sizeof *j.z), (int64_t *)w5_zalloc(n * 8)};
    w5_map(o->threads, n, jpeg_job, &j);
    uint64_t total = 0, some = 0, at = 0;
    for (uint64_t r = 0; r < n; r++) { some += j.z[r] != NULL; total += j.z[r] ? (uint64_t)j.n[r] : in->valid && !in->valid[r] ? 0 : in->ends[r] - (r ? in->ends[r - 1] : 0); }
    if (some) {
        uint8_t *d = (uint8_t *)bld_keep(b, w5_alloc(total + 1)); uint64_t *e = (uint64_t *)bld_keep(b, w5_alloc(n * 8 + 8));
        for (uint64_t r = 0; r < n; r++) {
            const uint64_t a = r ? in->ends[r - 1] : 0, len = j.z[r] ? (uint64_t)j.n[r] : in->valid && !in->valid[r] ? 0 : in->ends[r] - a;
            if (len) memcpy(d + at, j.z[r] ? j.z[r] : in->bytes + a, len);
            e[r] = at += len;
            free(j.z[r]); j.z[r] = NULL;
        }
        /* small pictures share their headers, which the common compression takes out of plain files but cannot see in packed ones: the first 16 MiB decide for the column */
        uint64_t k = 0;
        while (k < n && in->ends[k] <= 16u << 20) k++;
        if (k && jpeg_left(d, e[k - 1]) >= jpeg_left(in->bytes, in->ends[k - 1])) { free(j.z); free(j.n); return 0; }
        strings(b, i, space, d, e, n, in->valid);
        uint8_t *one = (uint8_t *)w5_alloc(1); one[0] = 1;
        w5b_add_ext(b, i, "vcol.lepton", one, 1);
        b->doc_exts[b->ndoc_exts - 1].critical = 1;
    }
    free(j.z); free(j.n);
    return some != 0;
}

static inline int count(W5B *b, uint32_t space, uint64_t n, const uint8_t *name, uint32_t nl) {
    if (space == b->root && !b->has_rows) { b->spaces[space].rows = n; b->has_rows = 1; }
    if (b->spaces[space].rows != n) return bld_fail(b, "column '%.*s' has %llu rows, expected %llu", (int)(nl > 200 ? 200 : nl), name, (unsigned long long)n, (unsigned long long)b->spaces[space].rows);
    return 0;
}

static inline uint32_t number_code(char k, int w) {
    if (k == 'b') return 0x30;
    if (k == 'f') return w == 2 ? 0x61 : w == 4 ? 0x62 : 0x63;
    int base = k == 'i' ? 0x40 : 0x50;
    return (uint32_t)(base + (w == 1 ? 0 : w == 2 ? 1 : w == 4 ? 2 : 3));
}

/* ---------------------------------------------------------------- arrays */

typedef struct { const uint8_t *name; uint32_t nl; uint32_t parent, space; uint8_t role; } At;
static inline uint32_t add_at(W5B *b, const At *a, uint32_t dtype, const W5A *data, const uint32_t *dims, uint32_t ndims, const Kw *kw) {
    return bld_add(b, a->name, a->nl, dtype, a->parent, a->space, a->role, data, dims, ndims, kw);
}

/* an array as tiles [k, *tile, *rest]; the tiles at the edges are filled up with the last line. -> number of tiles, out: their bytes */
static inline uint64_t cut(const uint8_t *a, const uint32_t *shape, uint32_t ndim, const uint32_t *tile, uint32_t nt, int w, uint8_t **out) {
    uint64_t m[8], tiles = 1, rest = (uint64_t)w, tsize = 1;
    for (uint32_t k = 0; k < nt; k++) { m[k] = (shape[k] + tile[k] - 1) / tile[k]; tiles *= m[k]; tsize *= tile[k]; }
    for (uint32_t k = nt; k < ndim; k++) rest *= shape[k];
    for (uint32_t k = 0; k < nt; k++) if (!shape[k]) tiles = 0;
    uint8_t *o = (uint8_t *)w5_alloc(tiles * tsize * rest + 1);
    uint64_t stride[8];
    stride[nt ? nt - 1 : 0] = rest;
    for (int k = (int)nt - 2; k >= 0; k--) stride[k] = stride[k + 1] * shape[k + 1];
    uint64_t at = 0;
    uint64_t ti[8] = {0}, ii[8];
    for (uint64_t t = 0; t < tiles; t++) {
        for (uint32_t k = 0; k < nt; k++) ii[k] = 0;
        for (uint64_t e = 0; e < tsize; e++) {
            uint64_t off = 0;
            for (uint32_t k = 0; k < nt; k++) { uint64_t x = ti[k] * tile[k] + ii[k]; if (x >= shape[k]) x = shape[k] - 1; off += x * stride[k]; }
            memcpy(o + at, a + off, rest);
            at += rest;
            for (int k = (int)nt - 1; k >= 0; k--) { if (++ii[k] < tile[k]) break; ii[k] = 0; }
        }
        for (int k = (int)nt - 1; k >= 0; k--) { if (++ti[k] < m[k]) break; ti[k] = 0; }
    }
    *out = o;
    return tiles;
}

/* equal rows of column i once, and rows near another one as base + step x difference. 0: not worth it, nothing was added */
static inline uint64_t zlen1(const uint8_t *p, uint64_t n) {
    uint64_t cap = n + n / 128 + 1024;
    uint8_t *z = (uint8_t *)w5_alloc(cap);
    int64_t k = v5_zstd(z, cap, p, n, 1, NULL, 0);
    free(z);
    return k < 0 ? n : (uint64_t)k;
}
typedef struct { uint64_t key[2]; int64_t v; } HE;
typedef struct { HE *e; uint64_t cap, n; } HMap;
static inline int64_t *hget(HMap *m, const uint64_t key[2]) {
    if (!m->cap) return NULL;
    for (uint64_t at = key[0] & (m->cap - 1);; at = (at + 1) & (m->cap - 1)) {
        if (m->e[at].key[0] == 0 && m->e[at].key[1] == 0 && m->e[at].v == INT64_MIN) return NULL;
        if (m->e[at].key[0] == key[0] && m->e[at].key[1] == key[1]) return &m->e[at].v;
    }
}
static inline void hput(HMap *m, const uint64_t key[2], int64_t v) {
    if (2 * (m->n + 1) > m->cap) {
        HMap big = {(HE *)w5_alloc((m->cap ? m->cap * 2 : 64) * sizeof(HE)), m->cap ? m->cap * 2 : 64, 0};
        for (uint64_t k = 0; k < big.cap; k++) { big.e[k].key[0] = big.e[k].key[1] = 0; big.e[k].v = INT64_MIN; }
        for (uint64_t k = 0; k < m->cap; k++) if (!(m->e[k].key[0] == 0 && m->e[k].key[1] == 0 && m->e[k].v == INT64_MIN)) hput(&big, m->e[k].key, m->e[k].v);
        free(m->e);
        *m = big;
    }
    int64_t *q = hget(m, key);
    if (q) { *q = v; return; }
    for (uint64_t at = key[0] & (m->cap - 1);; at = (at + 1) & (m->cap - 1))
        if (m->e[at].key[0] == 0 && m->e[at].key[1] == 0 && m->e[at].v == INT64_MIN) { m->e[at].key[0] = key[0]; m->e[at].key[1] = key[1]; m->e[at].v = v; m->n++; return; }
}
static inline void name16(const uint8_t *p, uint64_t n, uint64_t out[2]) {
    uint8_t h[16];
    w5_blake2b(h, 16, NULL, 0, p, n);
    memcpy(out, h, 16);
    if (!out[0] && !out[1]) out[1] = 1;                                /* (0, 0) marks an empty slot */
}
static inline int bld_cmp_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static inline int64_t sx(const uint8_t *p, int w) { switch (w) { case 1: return (int8_t)p[0]; case 2: { int16_t v; memcpy(&v, p, 2); return v; } case 4: { int32_t v; memcpy(&v, p, 4); return v; } default: { int64_t v; memcpy(&v, p, 8); return v; } } }
static inline void put_w(uint8_t *p, int w, uint64_t v) { memcpy(p, &v, (size_t)w); }
static inline int64_t bld_gcd64(int64_t a, int64_t b) { if (a < 0) a = -a; if (b < 0) b = -b; while (b) { int64_t t = a % b; a = b; b = t; } return a; }

static int alike(W5B *b, uint32_t i, uint32_t space, const uint8_t *data, uint64_t n, uint64_t items, int w, char kind, uint32_t elem, const uint32_t *dims, uint32_t ndims,
                 int has_sim, double similarity) {
    double limit = has_sim ? similarity : .5;
    uint64_t rowb = items * (uint64_t)w;
    uint64_t *signs = (uint64_t *)w5_alloc(n * 17 * 8 + 8);
    v5_marks(data, n, items, (uint32_t)w, signs);
    int near_too = limit != 0 && items >= 64;
    if (n < 1u << 20) {
        uint64_t *s0 = (uint64_t *)w5_alloc(n * 8 + 8);
        for (uint64_t r = 0; r < n; r++) s0[r] = signs[r * 17];
        qsort(s0, n, 8, bld_cmp_u64);
        uint64_t u = 0;
        for (uint64_t r = 0; r < n; r++) u += !r || s0[r] != s0[r - 1];
        int none = u == n;
        if (none && near_too) {
            for (int k = 1; k <= 16 && none; k++) {
                uint64_t m = 0;
                for (uint64_t r = 0; r < n; r++) if (signs[r * 17 + k]) s0[m++] = signs[r * 17 + k];
                qsort(s0, m, 8, bld_cmp_u64);
                for (uint64_t j = 1; j < m; j++) if (s0[j] == s0[j - 1]) { none = 0; break; }
            }
        }
        free(s0);
        if (none) { free(signs); return 0; }
    }
    HMap first = {0}, known = {0}, pieces = {0};
    const uint8_t **plain = (const uint8_t **)w5_alloc((n + 1) * sizeof *plain);
    uint8_t **made = (uint8_t **)w5_zalloc((n + 1) * sizeof *made);     /* differences, owned */
    uint64_t nplain = 0, npatch = 0;
    int64_t *kindr = (int64_t *)w5_alloc(n * 8 + 8);
    uint32_t *pbase = (uint32_t *)w5_alloc(n * 4 + 4), *pdelta = (uint32_t *)w5_alloc(n * 4 + 4);
    int8_t *pstep = (int8_t *)w5_alloc(n + 1);
    uint8_t *d = (uint8_t *)w5_alloc(rowb + 8);
    for (uint64_t r = 0; r < n; r++) {
        const uint8_t *x = data + r * rowb;
        uint64_t nm[2];
        name16(x, rowb, nm);
        int64_t *kn = hget(&known, nm);
        if (kn) { kindr[r] = *kn; continue; }
        uint64_t marks[16]; int nmk = 0;
        if (near_too) for (int k = 0; k < 16; k++) if (signs[r * 17 + 1 + k]) marks[nmk++] = signs[r * 17 + 1 + k];
        int64_t cand[16]; uint64_t cnt[16]; int nc = 0;                  /* Counter(pieces[m]).most_common(2) */
        for (int k = 0; k < nmk; k++) {
            uint64_t key[2] = {marks[k], 0x5157};
            int64_t *pc = hget(&pieces, key);
            if (!pc) continue;
            int j;
            for (j = 0; j < nc; j++) if (cand[j] == *pc) break;
            if (j == nc) { cand[nc] = *pc; cnt[nc] = 0; nc++; }
            cnt[j]++;
        }
        int top[2], nt = 0;
        for (int t = 0; t < 2 && t < nc; t++) {
            int best = -1;
            for (int j = 0; j < nc; j++) { int used = 0; for (int u = 0; u < nt; u++) used |= top[u] == j; if (!used && (best < 0 || cnt[j] > cnt[best])) best = j; }
            top[nt++] = best;
        }
        int64_t *fp = hget(&first, nm);
        kindr[r] = fp ? *fp : (int64_t)nplain;
        hput(&known, nm, kindr[r]);
        int has = 0; uint64_t bcost = 0; int64_t bbase = 0, bstep = 1; uint64_t bkey[2]; uint8_t *bd = NULL;
        for (int t = 0; t < nt; t++) {
            int64_t base = cand[top[t]];
            const uint8_t *y = plain[base];
            for (uint64_t e = 0; e < items; e++) put_w(d + e * w, w, (uint64_t)sx(x + e * w, w) - (uint64_t)sx(y + e * w, w));
            int64_t step = 1;
            if (kind == 'i' || kind == 'u') {
                int64_t g = 0, firstnz = 0;
                for (uint64_t e = 0; e < items; e++) { int64_t v = sx(d + e * w, w); g = bld_gcd64(g, v); if (!firstnz && v) firstnz = v; }
                if (g >= 1 && g <= 127) {
                    step = firstnz > 0 ? g : -g;
                    for (uint64_t e = 0; e < items; e++) {
                        int64_t v = sx(d + e * w, w), q = v / step;
                        if ((v % step != 0) && ((v < 0) != (step < 0))) q--;      /* floor division */
                        put_w(d + e * w, w, (uint64_t)q);
                    }
                }
            }
            uint64_t key[2];
            name16(d, rowb, key);
            uint64_t cost = hget(&first, key) ? 12 : 12 + zlen1(d, rowb);
            if (!has || cost < bcost) {
                has = 1; bcost = cost; bbase = base; bstep = step; bkey[0] = key[0]; bkey[1] = key[1];
                if (!bd) bd = (uint8_t *)w5_alloc(rowb + 8);
                memcpy(bd, d, rowb);
            }
        }
        if (has) {
            uint64_t a = zlen1(x, rowb);
            uint8_t *df = (uint8_t *)w5_alloc(rowb + 8);
            for (uint64_t e = 0; e < items; e++) put_w(df + e * w, w, (uint64_t)sx(x + e * w, w) - (uint64_t)(e ? sx(x + (e - 1) * w, w) : sx(x, w)));
            uint64_t bb = zlen1(df, rowb);
            free(df);
            if ((double)bcost < limit * (double)(a < bb ? a : bb)) {
                kindr[r] = -1 - (int64_t)npatch;
                hput(&known, nm, kindr[r]);
                int64_t *at = hget(&first, bkey);
                int64_t dn;
                if (at) dn = *at;
                else { dn = (int64_t)nplain; hput(&first, bkey, dn); made[nplain] = bd; plain[nplain++] = bd; bd = NULL; }
                pbase[npatch] = (uint32_t)bbase; pdelta[npatch] = (uint32_t)dn; pstep[npatch] = (int8_t)bstep; npatch++;
                free(bd);
                continue;
            }
        }
        free(bd);
        int64_t at;
        int64_t *f = hget(&first, nm);
        if (f) at = *f; else { at = (int64_t)nplain; hput(&first, nm, at); plain[nplain++] = x; }
        for (int k = 0; k < nmk; k++) { uint64_t key[2] = {marks[k], 0x5157}; if (!hget(&pieces, key)) hput(&pieces, key, at); }
    }
    free(d); free(signs);
    int ok = (double)nplain < .9 * (double)n;
    if (ok) {
        uint64_t total = nplain + npatch;
        int iw = digits3(total - 1);
        W5A ids = owned(b, n, iw, 'u');
        for (uint64_t r = 0; r < n; r++) w5a_set(ids, r, (uint64_t)(kindr[r] < 0 ? (int64_t)nplain - 1 - kindr[r] : kindr[r]));
        uint32_t nl;
        const uint8_t *nmc = KID(b, i, "index", &nl);
        add_data(b, nmc, nl, (uint32_t)width_code(iw), i, space, W5R_INDEX, ids);
        W5A u = owned(b, nplain * items, w, kind == 'b' ? 'u' : kind);
        for (uint64_t k = 0; k < nplain; k++) memcpy(u.p + k * rowb, plain[k], rowb);
        Kw kw = {0}; kw.elem = elem; kw.has_elem = 1;
        u.n = nplain * items;
        nmc = KID(b, i, "unique", &nl);
        W5A uu = w5a(u.p, nplain, (int)rowb, 'u');
        (void)uu;
        bld_add(b, nmc, nl, b->cols[i].dtype, i, space_of(b, space, nplain), W5R_UNIQUE, &u, dims, ndims, &kw);
        b->cols[b->ncols - 1].data.n = nplain * items;
        if (npatch) {
            uint32_t s = space_of(b, space, npatch);
            W5A ba = owned(b, npatch, 4, 'u'), de = owned(b, npatch, 4, 'u'), st = owned(b, npatch, 1, 'i');
            memcpy(ba.p, pbase, npatch * 4); memcpy(de.p, pdelta, npatch * 4); memcpy(st.p, pstep, npatch);
            nmc = KID(b, i, "base", &nl); add_data(b, nmc, nl, 0x52, i, s, W5R_BASE, ba);
            nmc = KID(b, i, "delta", &nl); add_data(b, nmc, nl, 0x52, i, s, W5R_DELTA, de);
            nmc = KID(b, i, "step", &nl); add_data(b, nmc, nl, 0x40, i, s, W5R_STEP, st);
        }
    }
    for (uint64_t k = 0; k < nplain; k++) free(made[k]);
    free(made); free(plain); free(kindr); free(pbase); free(pdelta); free(pstep);
    free(first.e); free(known.e); free(pieces.e);
    return ok;
}

static inline void tile_text(char *t, size_t n, const uint32_t *tile, uint32_t nt) {      /* json.dumps({"tile": tile}) */
    size_t k = (size_t)snprintf(t, n, "{\"tile\": [");
    for (uint32_t j = 0; j < nt; j++) k += (size_t)snprintf(t + k, n - k, "%s%u", j ? ", " : "", tile[j]);
    snprintf(t + k, n - k, "]}");
}
static inline const uint8_t *text_of(W5B *b, const char *t, uint32_t *n) { *n = (uint32_t)strlen(t); return (const uint8_t *)bld_keep(b, v9_strdup(t)); }

/* arrays: one row per array when all have one shape and are small; else units: elements along the first axis (vectors, sound) or tiles */
static inline int array_col(W5B *b, const At *at, const W5In *in, const W5Arr *a, uint64_t n, const uint8_t *valid) {
    int code = a->code, w = a->ew;
    uint32_t ndim = a->ndim, elem = number_code(a->ek, w);
    if (code < 0xE1 || code > 0xE6) return bld_fail(b, "column '%.*s': 0x%X is no type of arrays (0xE1 image .. 0xE6 tensor)", (int)in->name_len, in->name, (unsigned)code);
    int nd_ok = code == 0xE4 ? ndim == 1 : code == 0xE5 ? ndim == 2 : code == 0xE6 ? ndim >= 1 && ndim <= 8 : code == 0xE1 ? ndim == 2 || ndim == 3 : code == 0xE2 ? ndim == 4 : ndim == 1 || ndim == 2;
    if (!nd_ok || a->ek == 'b') return bld_fail(b, "column '%.*s': element type with %u dimensions does not fit this column type", (int)in->name_len, in->name, ndim);
    if (a->lossy && (!(a->max_rmse > 0) || elem == 0x61)) return bld_fail(b, "column '%.*s': max_rmse must be positive, and half floats have no lossy codec", (int)in->name_len, in->name);
    if (a->has_similarity && !(a->similarity >= 0)) return bld_fail(b, "similarity is a part >= 0");
    /* the shape of every row, and whether all are one */
    const uint32_t *fixed = a->shape;
    uint32_t one[8];
    int list = a->shapes != NULL;
    if (list) {
        fixed = NULL;
        int any = 0, same = 1;
        for (uint64_t r = 0; r < n; r++) {
            if (valid && !valid[r]) continue;
            if (!any) { memcpy(one, a->shapes + r * ndim, ndim * 4); any = 1; }
            else if (memcmp(one, a->shapes + r * ndim, ndim * 4)) same = 0;
        }
        if (any && same) fixed = one;
        if (fixed && ndim == 1 && fixed[0] == 0) fixed = NULL;          /* only empty vectors or sounds: rows without items */
    }
    if (count(b, at->space, n, in->name, in->name_len)) return -1;
    if (fixed) for (uint32_t k = 0; k < ndim; k++) if (!fixed[k]) return bld_fail(b, "column '%.*s': an axis of length 0", (int)in->name_len, in->name);
    uint64_t items = 1;
    if (fixed) for (uint32_t k = 0; k < ndim; k++) items *= fixed[k];
    uint64_t size = fixed ? items * (uint64_t)w : 0;
    Kw kw = {0};
    kw.elem = elem; kw.has_elem = 1;
    if (a->lossy) { kw.quality = 2; kw.target = a->max_rmse; }
    /* where row r starts in a->data */
    uint64_t *start = (uint64_t *)w5_alloc((n + 1) * 8);
    {
        uint64_t s = 0;
        for (uint64_t r = 0; r < n; r++) {
            start[r] = s;
            if (list) { if (!valid || valid[r]) { uint64_t m = 1; for (uint32_t k = 0; k < ndim; k++) m *= a->shapes[r * ndim + k]; s += m * (uint64_t)w; } }
            else s += size;
        }
        start[n] = s;
    }
    const uint8_t *src = (const uint8_t *)a->data;
    if (b->opt->safe && (list && !fixed)) { free(start); return bld_fail(b, "column '%.*s': in a safe file all arrays of a column have one shape", (int)in->name_len, in->name); }
    if (b->opt->safe && size > 1u << 24) { free(start); return bld_fail(b, "column '%.*s': a row of a safe file has at most 16 MiB", (int)in->name_len, in->name); }
    if (fixed && (size <= 1u << 16 || b->opt->safe)) {
        W5A data;
        if (!list && !valid) data = w5a(src, n * items, w, a->ek);
        else {
            data = owned(b, n * items, w, a->ek);
            for (uint64_t r = 0; r < n; r++) if (!valid || valid[r]) memcpy(data.p + r * size, src + start[r], size);
        }
        int al = !a->lossy && size >= 256 && n > 1 && ndim > 1 && code != 0xE2 && !b->opt->safe;
        if (a->has_similarity && !al) { free(start); return bld_fail(b, "column '%.*s': similarity is for lossless pictures, matrices and tensors", (int)in->name_len, in->name); }
        kw.shape = fixed; kw.nshape = ndim; kw.has_shape = 1;
        uint32_t i = add_at(b, at, (uint32_t)code, NULL, NULL, 0, &kw);
        valid_col(b, i, at->space, valid, n);
        if (!al || !alike(b, i, at->space, data.p, n, items, w, a->ek, elem, fixed, ndim, a->has_similarity, a->similarity)) {
            b->cols[i].data = data; b->cols[i].has_data = 1;
            b->cols[i].ndims = ndim;
            for (uint32_t k = 0; k < ndim; k++) b->cols[i].dims[k] = fixed[k];
        }
        free(start);
        return (int)i;
    }
    int line = code == 0xE4 || code == 0xE3 || ndim == 1;               /* a tensor of one axis is stored as a vector is */
    if (a->has_similarity && (a->lossy || line)) { free(start); return bld_fail(b, "column '%.*s': similarity is for lossless pictures, matrices and tensors", (int)in->name_len, in->name); }
    uint32_t tile[8], nt;
    const uint32_t *first_shape = NULL;
    for (uint64_t r = 0; r < n && !first_shape; r++) if (!valid || valid[r]) first_shape = list ? a->shapes + r * ndim : a->shape;
    if (line) { tile[0] = 1; nt = 1; }
    else {
        uint32_t h = code == 0xE1 ? 0 : code == 0xE2 ? 1 : ndim - 2;
        nt = ndim;
        for (uint32_t k = 0; k < ndim; k++) tile[k] = (h <= k && k < h + 2) ? 64 : (k == 0 && code == 0xE2) ? 8 : 1;
        if ((code == 0xE1 || code == 0xE2) && ndim > h + 2) nt = h + 2;
        if (code == 0xE2 && first_shape) {
            int same = 1;
            for (uint64_t r = 0; r < n && same; r++) if (!valid || valid[r]) { const uint32_t *s = list ? a->shapes + r * ndim : a->shape; same = !memcmp(s + 1, first_shape + 1, (ndim - 1) * 4); }
            if (same) {                                               /* up to 32 whole frames, at most 1 MiB */
                uint64_t frame = (uint64_t)w;
                for (uint32_t k = 1; k < ndim; k++) frame *= first_shape[k];
                uint64_t m = (1u << 20) / (frame ? frame : 1);
                if (m > 32) m = 32;
                if (m > 1) { tile[0] = (uint32_t)m; tile[1] = first_shape[1]; tile[2] = first_shape[2]; nt = 3; }
            }
        }
    }
    char tt[160];
    tile_text(tt, sizeof tt, tile, nt);
    kw.tail = text_of(b, tt, &kw.tail_len);
    kw.shape = fixed; kw.nshape = fixed ? ndim : 0; kw.has_shape = 1;
    Kw kw0 = kw;
    kw0.quality = 0; kw0.target = 0;
    if (a->lossy) { kw0.quality = 0; }
    uint32_t i = add_at(b, at, (uint32_t)code, NULL, NULL, 0, &kw0);
    b->cols[i].quality = 0;
    valid_col(b, i, at->space, valid, n);
    uint32_t rest[8], nrest = 0;
    if (!fixed) {
        W5A sh = owned(b, n * ndim, 4, 'u');
        for (uint64_t r = 0; r < n; r++) for (uint32_t k = 0; k < ndim; k++) { uint32_t v = (!valid || valid[r]) ? a->shapes[r * ndim + k] : 0; memcpy(sh.p + (r * ndim + k) * 4, &v, 4); }
        uint32_t nl, dims1[1] = {ndim};
        const uint8_t *nm = KID(b, i, "shape", &nl);
        bld_add(b, nm, nl, 0x52, i, at->space, W5R_SHAPE, &sh, dims1, 1, NULL);
        for (uint64_t r = 0; r < n; r++)
            if ((!valid || valid[r]) && memcmp(a->shapes + r * ndim + nt, first_shape + nt, (ndim - nt) * 4)) { free(start); return bld_fail(b, "column '%.*s': the last axes must be equal in all rows", (int)in->name_len, in->name); }
    }
    if (first_shape) for (uint32_t k = nt; k < ndim; k++) rest[nrest++] = first_shape[k];
    else for (uint32_t k = nt; k < ndim; k++) rest[nrest++] = 0;
    uint64_t restn = 1; (void)restn;
    for (uint32_t k = 0; k < nrest; k++) restn *= rest[k];
    uint64_t unit = (line ? 1 : 1) * restn * (uint64_t)w;
    if (!line) for (uint32_t k = 0; k < nt; k++) unit *= tile[k];
    uint64_t *counts = (uint64_t *)w5_alloc(n * 8 + 8), total = 0;
    uint8_t **parts = (uint8_t **)w5_zalloc((n + 1) * sizeof *parts);
    for (uint64_t r = 0; r < n; r++) {
        int present = !valid || valid[r];
        const uint32_t *s = list ? a->shapes + r * ndim : a->shape;
        if (!present && !fixed) { counts[r] = 0; continue; }
        if (line) {
            counts[r] = present ? s[0] : fixed[0];
            total += counts[r];
            continue;
        }
        uint8_t *t = NULL;
        if (present) counts[r] = cut(src + start[r], s, ndim, tile, nt, w, &t);
        else {
            uint8_t *z = (uint8_t *)w5_zalloc(size + 1);
            counts[r] = cut(z, fixed, ndim, tile, nt, w, &t);
            free(z);
        }
        parts[r] = t;
        total += counts[r];
    }
    W5A data = owned(b, total * (unit / (uint64_t)w), w, a->ek);
    uint64_t o = 0;
    for (uint64_t r = 0; r < n; r++) {
        uint64_t len = counts[r] * unit;
        int present = !valid || valid[r];
        if (line) { if (present) memcpy(data.p + o, src + start[r], len); else memset(data.p + o, 0, len); }
        else if (parts[r]) { memcpy(data.p + o, parts[r], len); free(parts[r]); }
        o += len;
    }
    free(parts);
    uint32_t s = fixed ? space_of(b, at->space, total) : ends_col(b, i, at->space, counts, n);
    free(counts);
    uint32_t udims[9], nud = 0;
    if (!line) for (uint32_t k = 0; k < nt; k++) udims[nud++] = tile[k];
    for (uint32_t k = 0; k < nrest; k++) udims[nud++] = rest[k];
    Kw ku = {0};
    ku.elem = elem; ku.has_elem = 1; ku.shape = udims; ku.nshape = nud; ku.has_shape = 1;
    if (a->lossy) { ku.quality = 2; ku.target = a->max_rmse; }
    uint32_t nl;
    const uint8_t *nm = KID(b, i, "units", &nl);
    uint32_t u = bld_add(b, nm, nl, (uint32_t)code, i, s, W5R_UNITS, NULL, NULL, 0, &ku);
    uint64_t uitems = unit / (uint64_t)w;
    if (line || a->lossy || total < 2 || !alike(b, u, s, data.p, total, uitems, w, a->ek, elem, udims, nud, a->has_similarity, a->similarity)) {
        b->cols[u].data = data; b->cols[u].has_data = 1;
        b->cols[u].ndims = nud;
        for (uint32_t k = 0; k < nud; k++) b->cols[u].dims[k] = udims[k];
    }
    free(start);
    return (int)i;
}

/* file formats: the format id of every file, 0 for a missing one */
uint8_t w5_format_of(const uint8_t *d, uint64_t n);
uint8_t w5_format_of(const uint8_t *d, uint64_t n) {
    uint64_t m = n < 512 ? n : 512;
#define STARTS(s) (m >= sizeof s - 1 && !memcmp(d, s, sizeof s - 1))
    if (STARTS("\x89PNG\r\n\x1a\n")) return 1;
    if (STARTS("\xff\xd8\xff")) return 2;
    if (STARTS("GIF87a") || STARTS("GIF89a")) return 7;
    if (STARTS("BM")) return 6;
    if (STARTS("II*\0") || STARTS("MM\0*")) return 10;
    if (STARTS("\xff\x0a") || STARTS("\0\0\0\x0cJXL \r\n")) return 4;
    if (STARTS("RIFF")) { if (m >= 12 && !memcmp(d + 8, "WEBP", 4)) return 3; if (m >= 12 && !memcmp(d + 8, "WAVE", 4)) return 32; if (m >= 12 && !memcmp(d + 8, "AVI ", 4)) return 20; return 255; }
    if (STARTS("FORM") && m >= 12 && (!memcmp(d + 8, "AIFF", 4) || !memcmp(d + 8, "AIFC", 4))) return 38;
    if (m >= 8 && !memcmp(d + 4, "ftyp", 4)) {
        const uint8_t *br = d + 8;
        uint64_t bl = m >= 12 ? 4 : m - 8;
        if (bl == 4 && (!memcmp(br, "avif", 4) || !memcmp(br, "avis", 4))) return 5;
        if (bl == 4 && (!memcmp(br, "heic", 4) || !memcmp(br, "heix", 4) || !memcmp(br, "mif1", 4) || !memcmp(br, "msf1", 4))) return 9;
        return bl == 4 && !memcmp(br, "qt  ", 4) ? 19 : 16;
    }
    if (STARTS("\x1a\x45\xdf\xa3")) return v9_memmem(d, m < 64 ? m : 64, "webm", 4) ? 18 : 17;
    if (STARTS("fLaC")) return 33;
    if (STARTS("OggS")) return v9_memmem(d, m < 64 ? m : 64, "OpusHead", 8) ? 34 : 37;
    if (STARTS("\xff\xf1") || STARTS("\xff\xf9")) return 36;
    if (STARTS("ID3") || (m > 1 && d[0] == 0xFF && (d[1] == 0xFB || d[1] == 0xFA || d[1] == 0xF3 || d[1] == 0xF2))) return 35;
#undef STARTS
    uint64_t k = 0;
    if (m >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) k = 3;
    while (k < m && (d[k] == ' ' || d[k] == '\t' || d[k] == '\r' || d[k] == '\n' || d[k] == 0xEF || d[k] == 0xBB || d[k] == 0xBF)) k++;
    if (m - k >= 4 && !memcmp(d + k, "<svg", 4)) return 8;
    if ((m - k >= 5 && !memcmp(d + k, "<?xml", 5)) || (m - k >= 4 && !memcmp(d + k, "<!--", 4))) if (v9_memmem(d, n < 65536 ? n : 65536, "<svg", 4)) return 8;
    return 255;
}

/* ---------------------------------------------------------------- documents and values from JSON */

typedef struct { int64_t *v; uint64_t n; } Nodes;                     /* node index per row, -1 = null */
static int column_nodes(W5B *b, const At *at, const WJDoc *dd, int64_t decl, const int64_t *nodes, uint64_t n);
static int column_in(W5B *b, const W5In *in, const At *at);
static int documents(W5B *b, const W5In *in, const At *at);
static int table_col(W5B *b, const W5In *in, const At *at);
static inline int64_t decl_get(const WJDoc *d, int64_t obj, const char *key) {
    if (obj < 0 || d->node[obj].t != WJ_OBJ) return -1;
    uint64_t *k, *v;
    uint32_t m = wj_items(d, (uint64_t)obj, &k, &v);
    int64_t got = -1;
    size_t kl = strlen(key);
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == kl && !memcmp(d->text + d->node[k[j]].v.s.a, key, kl)) got = (int64_t)v[j];
    free(k); free(v);
    return got;
}
static inline int decl_is(const WJDoc *d, int64_t node, const char *s) { size_t l = strlen(s); return node >= 0 && d->node[node].t == WJ_STR && d->node[node].v.s.b == l && !memcmp(d->text + d->node[node].v.s.a, s, l); }

/* -------- shredding: documents -> skeletons with holes and one list of values per path and kind */

enum { SK_I, SK_F, SK_S, SK_B, SK_N, SK_T };
static const char SK_LETTER[] = "ifsbnT";
typedef struct { uint8_t *path; uint32_t plen; int kind; int lifted; uint64_t *rows; uint64_t nrows, caprows; uint8_t *vals; uint64_t nv, capv; uint64_t *ends; uint64_t ne, cape; int64_t *nodes; } SPath;
typedef struct { uint8_t *raw; uint32_t len; uint32_t count; } DocPoolEnt;
typedef struct { DocPoolEnt *e; uint32_t n, cap; int32_t *ht; uint32_t hm; } DocPool;
typedef struct {
    W5B *b; const WJDoc *d; int64_t types;                         /* types: object node of the typed paths, or -1 */
    SPath *p; uint32_t np, capp;
    uint32_t max_cols;
    DocPool dpool;
    WJBuf out; uint64_t row;
    uint8_t **names; uint32_t *nlens; uint32_t nnames, capnames;  /* not used: keys are made on the way */
} Shred;

static inline uint32_t dp_fnv(const uint8_t *p, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static inline uint32_t dp_intern(DocPool *dp, const uint8_t *raw, uint32_t len) {
    if (!dp->ht || (dp->n + 1) * 2 > dp->hm) {
        uint32_t nm = dp->hm ? dp->hm * 2 : 64;
        free(dp->ht); dp->ht = (int32_t *)w5_alloc(nm * 4);
        memset(dp->ht, -1, nm * 4); dp->hm = nm;
        for (uint32_t i = 0; i < dp->n; i++) {
            uint32_t p = dp_fnv(dp->e[i].raw, dp->e[i].len) & (nm - 1);
            while (dp->ht[p] >= 0) p = (p + 1) & (nm - 1);
            dp->ht[p] = (int32_t)i;
        }
    }
    uint32_t p = dp_fnv(raw, len) & (dp->hm - 1);
    while (dp->ht[p] >= 0) {
        uint32_t id = (uint32_t)dp->ht[p];
        if (dp->e[id].len == len && !memcmp(dp->e[id].raw, raw, len)) { dp->e[id].count++; return id; }
        p = (p + 1) & (dp->hm - 1);
    }
    if (dp->n == dp->cap) { dp->cap = dp->cap ? dp->cap * 2 : 32; dp->e = (DocPoolEnt *)w5_realloc(dp->e, dp->cap * sizeof *dp->e); }
    uint32_t id = dp->n++;
    dp->e[id].raw = (uint8_t *)w5_alloc(len + 1);
    memcpy(dp->e[id].raw, raw, len);
    dp->e[id].len = len;
    dp->e[id].count = 1;
    dp->ht[p] = (int32_t)id;
    return id;
}
static inline void dp_free(DocPool *dp) {
    for (uint32_t i = 0; i < dp->n; i++) free(dp->e[i].raw);
    free(dp->e); free(dp->ht);
    memset(dp, 0, sizeof *dp);
}
static inline void dp_put_uleb(WJBuf *b, uint32_t v) {
    do { uint8_t by = (uint8_t)(v & 0x7Fu); v >>= 7; if (v) by |= 0x80u; wjb_put(b, &by, 1); } while (v);
}
static inline int dp_get_uleb(const uint8_t *p, uint64_t len, uint64_t *at, uint32_t *out) {
    uint32_t v = 0, sh = 0;
    for (;;) {
        if (*at >= len || sh > 28) return -1;
        uint8_t by = p[(*at)++];
        v |= (uint32_t)(by & 0x7Fu) << sh;
        if (!(by & 0x80u)) { *out = v; return 0; }
        sh += 7;
    }
}
static inline int shred_is_hex(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static inline int shred_is_dynamic_key(const uint8_t *k, uint64_t n) {
    if (n == 36 && k[8] == '-' && k[13] == '-' && k[18] == '-' && k[23] == '-') {
        int ok = 1;
        for (uint64_t i = 0; i < 36 && ok; i++) if (i != 8 && i != 13 && i != 18 && i != 23) ok = shred_is_hex(k[i]);
        if (ok) return 1;
    }
    if (n >= 16) {
        int all_hex = 1, has_alpha = 0, has_digit = 0;
        for (uint64_t i = 0; i < n && all_hex; i++) {
            if (!shred_is_hex(k[i])) all_hex = 0;
            else if (k[i] >= '0' && k[i] <= '9') has_digit = 1;
            else has_alpha = 1;
        }
        if (all_hex && ((has_alpha && has_digit) || n >= 24)) return 1;
    }
    if (n >= 6) {
        int all_d = 1;
        for (uint64_t i = 0; i < n && all_d; i++) all_d = (k[i] >= '0' && k[i] <= '9');
        if (all_d) return 1;
    }
    return 0;
}
static inline int typed(Shred *s, const uint8_t *path, uint32_t pl) {
    if (s->types < 0 || !path) return 0;
    const WJDoc *d = s->d;
    uint64_t i = (uint64_t)s->types + 1;
    for (uint32_t k = 0; k < d->node[s->types].n / 2; k++) {
        const WJNode *q = &d->node[i];
        if (q->v.s.b == pl && !memcmp(d->text + q->v.s.a, path, pl)) return 1;
        i = d->node[i + 1].end;
    }
    return 0;
}
static inline int64_t typed_decl(Shred *s, const uint8_t *path, uint32_t pl) {
    const WJDoc *d = s->d;
    uint64_t *k, *v;
    uint32_t m = wj_items(d, (uint64_t)s->types, &k, &v);
    int64_t got = -1;
    for (uint32_t j = 0; j < m; j++) if (d->node[k[j]].v.s.b == pl && !memcmp(d->text + d->node[k[j]].v.s.a, path, pl)) got = (int64_t)v[j];
    free(k); free(v);
    return got;
}
static inline SPath *bld_path_of(Shred *s, const uint8_t *path, uint32_t pl, int kind, uint32_t *no) {
    for (uint32_t k = 0; k < s->np; k++) if (s->p[k].kind == kind && s->p[k].plen == pl && !memcmp(s->p[k].path, path, pl)) { *no = k; return &s->p[k]; }
    if (s->np == s->capp) { s->capp = s->capp * 2 + 16; s->p = (SPath *)w5_realloc(s->p, s->capp * sizeof *s->p); }
    SPath *q = &s->p[s->np];
    memset(q, 0, sizeof *q);
    q->path = (uint8_t *)w5_alloc(pl + 1); memcpy(q->path, path, pl); q->plen = pl; q->kind = kind;
    *no = s->np++;
    return q;
}
static inline void sp_row(SPath *q, uint64_t row) {
    if (q->nrows == q->caprows) { q->caprows = q->caprows * 2 + 16; q->rows = (uint64_t *)w5_realloc(q->rows, q->caprows * 8); q->nodes = q->kind == SK_T ? (int64_t *)w5_realloc(q->nodes, q->caprows * 8) : q->nodes; }
    q->rows[q->nrows++] = row;
}
static inline void bld_sp_val(SPath *q, const void *p, uint64_t n) {
    if (q->nv + n > q->capv) { q->capv = (q->nv + n) * 2 + 64; q->vals = (uint8_t *)w5_realloc(q->vals, q->capv); }
    if (n) memcpy(q->vals + q->nv, p, n);
    q->nv += n;
    if (q->kind == SK_S) { if (q->ne == q->cape) { q->cape = q->cape * 2 + 16; q->ends = (uint64_t *)w5_realloc(q->ends, q->cape * 8); } q->ends[q->ne++] = q->nv; }
}
/* the kind of a plain value, -1 for one that stays in the skeleton */
static inline int kind_of(const WJDoc *d, uint64_t i) {
    const WJNode *q = &d->node[i];
    switch (q->t) {
    case WJ_INT: return SK_I;
    case WJ_FLOAT: return isfinite(q->v.f) ? SK_F : -1;
    case WJ_STR: return wj_lone(d->text + q->v.s.a, q->v.s.b) ? -1 : SK_S;
    case WJ_TRUE: case WJ_FALSE: return SK_B;
    }
    return -1;
}
static inline void put_value(Shred *s, SPath *q, uint64_t i) {
    const WJNode *n = &s->d->node[i];
    sp_row(q, s->row);
    switch (q->kind) {
    case SK_I: bld_sp_val(q, &n->v.i, 8); break;
    case SK_F: bld_sp_val(q, &n->v.f, 8); break;
    case SK_B: { uint8_t v = n->t == WJ_TRUE; bld_sp_val(q, &v, 1); break; }
    case SK_S: bld_sp_val(q, s->d->text + n->v.s.a, n->v.s.b); break;
    }
}
static inline void hole(Shred *s, char kind, uint32_t a, int has_b, uint32_t bb) {
    char t[32];
    int k = has_b ? snprintf(t, sizeof t, "\x02%u,%u;", a, bb) : snprintf(t, sizeof t, "%c%u;", kind, a);
    wjb_put(&s->out, t, (uint64_t)k);
}
static inline int shred_emit_residual(Shred *s, uint64_t x) {
    WJBuf tmp = {0};
    if (wj_dump(s->d, x, 1, &tmp)) { free(tmp.p); return bld_fail(s->b, "a document holds a number that is not finite"); }
    if (tmp.n >= 32 && s->dpool.n < 65536) {
        uint32_t pid = dp_intern(&s->dpool, tmp.p, (uint32_t)tmp.n);
        char h[24];
        int hn = snprintf(h, sizeof h, "\x03%u;", pid);
        wjb_put(&s->out, h, (uint64_t)hn);
    } else {
        wjb_put(&s->out, tmp.p, tmp.n);
    }
    free(tmp.p);
    return 0;
}
static inline int bld_find_path(const Shred *s, const uint8_t *path, uint32_t pl, int kind) {
    for (uint32_t k = 0; k < s->np; k++) if (s->p[k].kind == kind && s->p[k].plen == pl && !memcmp(s->p[k].path, path, pl)) return (int)k;
    return -1;
}
static inline int bld_walk(Shred *s, uint64_t x, const uint8_t *path, uint32_t pl, int has_path) {
    const WJDoc *d = s->d;
    if (!has_path) {                                                  /* below a name that is not UTF-8: kept in the skeleton */
        return shred_emit_residual(s, x);
    }
    if (typed(s, path, pl)) {
        if (d->node[x].t == WJ_NULL) { wjb_put(&s->out, "null", 4); return 0; }
        uint32_t no;
        SPath *q = bld_path_of(s, path, pl, SK_T, &no);
        sp_row(q, s->row);
        q->nodes[q->nrows - 1] = (int64_t)x;
        hole(s, '\x01', no, 0, 0);
        return 0;
    }
    const WJNode *n = &d->node[x];
    if (n->t == WJ_OBJ) {
        uint64_t *keys, *vals;
        uint32_t m = wj_items(d, x, &keys, &vals);
        /* Schema-churn guard: if object has any dynamic/high-entropy key, keep whole subtree in residual/docpool */
        int has_dyn = 0;
        for (uint32_t k = 0; k < m && !has_dyn; k++) {
            const uint8_t *kp = d->text + d->node[keys[k]].v.s.a;
            uint64_t kn = d->node[keys[k]].v.s.b;
            if (shred_is_dynamic_key(kp, kn)) has_dyn = 1;
        }
        if (has_dyn) {
            free(keys); free(vals);
            return shred_emit_residual(s, x);
        }
        wjb_put(&s->out, "{", 1);
        for (uint32_t k = 0; k < m; k++) {
            const uint8_t *kp = d->text + d->node[keys[k]].v.s.a;
            uint64_t kn = d->node[keys[k]].v.s.b;
            if (k) wjb_put(&s->out, ",", 1);
            wj_quote(kp, kn, 1, &s->out);
            wjb_put(&s->out, ":", 1);
            int lone = wj_lone(kp, kn);
            uint8_t *below = NULL;
            uint32_t bl = 0;
            if (!lone) {
                int odd = !kn;
                for (uint64_t j = 0; j < kn; j++) odd |= kp[j] == '.' || kp[j] == '"' || kp[j] == '[' || !kp[j];
                WJBuf t = {0};
                if (pl) { wjb_put(&t, path, pl); wjb_put(&t, ".", 1); }
                if (odd) wj_quote(kp, kn, 1, &t); else wjb_put(&t, kp, kn);
                below = t.p; bl = (uint32_t)t.n;
            }
            int rc = bld_walk(s, vals[k], below, bl, !lone);
            free(below);
            if (rc) { free(keys); free(vals); return -1; }
        }
        free(keys); free(vals);
        wjb_put(&s->out, "}", 1);
        return 0;
    }
    if (n->t == WJ_ARR) {
        WJBuf t = {0};
        wjb_put(&t, path, pl); wjb_put(&t, "[]", 2);
        int kind = -2;
        uint64_t c = x + 1;
        for (uint32_t k = 0; k < n->n; k++) { int q = kind_of(d, c); if (kind == -2) kind = q; else if (kind != q) kind = -1; c = d->node[c].end; }
        if (n->n && kind >= 0 && !typed(s, t.p, (uint32_t)t.n) && (bld_find_path(s, t.p, (uint32_t)t.n, SK_N) >= 0 || s->np + 2 <= s->max_cols)) {
            uint32_t a, v;
            SPath *qa = bld_path_of(s, t.p, (uint32_t)t.n, SK_N, &a);
            sp_row(qa, s->row);
            uint32_t len = n->n;
            bld_sp_val(qa, &len, 4);
            SPath *qv = bld_path_of(s, t.p, (uint32_t)t.n, kind, &v);
            qa = &s->p[a];
            c = x + 1;
            for (uint32_t k = 0; k < n->n; k++) { put_value(s, qv, c); c = d->node[c].end; }
            hole(s, 0, a, 1, v);
            free(t.p);
            return 0;
        }
        /* Uniform object-array lifting ("TableRef" hole \x04<len>,<f0>,<f1>,...;) */
        if (n->n >= 2 && !typed(s, t.p, (uint32_t)t.n)) {
            int lift = 1;
            uint32_t nf = 0;
            uint64_t *k0 = NULL, *v0 = NULL;
            int fkinds[32];
            c = x + 1;
            if (d->node[c].t != WJ_OBJ) lift = 0;
            else {
                nf = wj_items(d, c, &k0, &v0);
                if (nf < 1 || nf > 32) lift = 0;
                for (uint32_t j = 0; j < nf && lift; j++) {
                    const uint8_t *kp = d->text + d->node[k0[j]].v.s.a;
                    uint64_t kn = d->node[k0[j]].v.s.b;
                    int odd = !kn;
                    for (uint64_t z = 0; z < kn; z++) odd |= kp[z] == '.' || kp[z] == '"' || kp[z] == '[' || !kp[z];
                    if (odd || wj_lone(kp, kn) || shred_is_dynamic_key(kp, kn)) lift = 0;
                    fkinds[j] = kind_of(d, v0[j]);
                    if (fkinds[j] < 0) lift = 0;
                }
            }
            for (uint32_t e = 1; e < n->n && lift; e++) {
                c = d->node[c].end;
                if (d->node[c].t != WJ_OBJ) { lift = 0; break; }
                uint64_t *ke = NULL, *ve = NULL;
                uint32_t m = wj_items(d, c, &ke, &ve);
                if (m != nf) lift = 0;
                for (uint32_t j = 0; j < nf && lift; j++) {
                    uint64_t ka = d->node[k0[j]].v.s.a, kb = d->node[k0[j]].v.s.b;
                    uint64_t ea = d->node[ke[j]].v.s.a, eb = d->node[ke[j]].v.s.b;
                    if (kb != eb || memcmp(d->text + ka, d->text + ea, kb) || kind_of(d, ve[j]) != fkinds[j]) lift = 0;
                }
                free(ke); free(ve);
            }
            uint32_t need_new = 0;
            if (lift) {
                if (bld_find_path(s, t.p, (uint32_t)t.n, SK_N) < 0) need_new++;
                for (uint32_t j = 0; j < nf; j++) {
                    WJBuf fp = {0};
                    wjb_put(&fp, t.p, t.n); wjb_put(&fp, ".", 1);
                    wjb_put(&fp, d->text + d->node[k0[j]].v.s.a, d->node[k0[j]].v.s.b);
                    if (typed(s, fp.p, (uint32_t)fp.n)) lift = 0;
                    if (bld_find_path(s, fp.p, (uint32_t)fp.n, fkinds[j]) < 0) need_new++;
                    free(fp.p);
                }
                if (s->np + need_new > s->max_cols) lift = 0;
            }
            if (lift) {
                uint32_t len_id, fids[32];
                SPath *ql = bld_path_of(s, t.p, (uint32_t)t.n, SK_N, &len_id);
                ql->lifted = 1;
                sp_row(ql, s->row);
                uint32_t len = n->n;
                bld_sp_val(ql, &len, 4);
                for (uint32_t j = 0; j < nf; j++) {
                    WJBuf fp = {0};
                    wjb_put(&fp, t.p, t.n); wjb_put(&fp, ".", 1);
                    wjb_put(&fp, d->text + d->node[k0[j]].v.s.a, d->node[k0[j]].v.s.b);
                    SPath *qf = bld_path_of(s, fp.p, (uint32_t)fp.n, fkinds[j], &fids[j]);
                    qf->lifted = 1;
                    free(fp.p);
                }
                c = x + 1;
                for (uint32_t e = 0; e < n->n; e++) {
                    uint64_t *ke = NULL, *ve = NULL;
                    wj_items(d, c, &ke, &ve);
                    for (uint32_t j = 0; j < nf; j++) put_value(s, &s->p[fids[j]], ve[j]);
                    free(ke); free(ve);
                    c = d->node[c].end;
                }
                char tmp[40];
                int hn = snprintf(tmp, sizeof tmp, "\x04%u", len_id);
                wjb_put(&s->out, tmp, (uint64_t)hn);
                for (uint32_t j = 0; j < nf; j++) {
                    hn = snprintf(tmp, sizeof tmp, ",%u", fids[j]);
                    wjb_put(&s->out, tmp, (uint64_t)hn);
                }
                wjb_put(&s->out, ";", 1);
                free(k0); free(v0); free(t.p);
                return 0;
            }
            free(k0); free(v0);
        }
        wjb_put(&s->out, "[", 1);
        c = x + 1;
        for (uint32_t k = 0; k < n->n; k++) {
            if (k) wjb_put(&s->out, ",", 1);
            if (bld_walk(s, c, t.p, (uint32_t)t.n, 1)) { free(t.p); return -1; }
            c = d->node[c].end;
        }
        wjb_put(&s->out, "]", 1);
        free(t.p);
        return 0;
    }
    int k = kind_of(d, x);
    if (k < 0) { if (wj_dump(d, x, 1, &s->out)) return bld_fail(s->b, "a document holds a number that is not finite"); return 0; }
    if (bld_find_path(s, path, pl, k) < 0 && s->np >= s->max_cols) {
        if (wj_dump(d, x, 1, &s->out)) return bld_fail(s->b, "a document holds a number that is not finite");
        return 0;
    }
    uint32_t no;
    SPath *q = bld_path_of(s, path, pl, k, &no);
    put_value(s, q, x);
    hole(s, '\x01', no, 0, 0);
    return 0;
}
static inline void shred_free(Shred *s) {
    for (uint32_t k = 0; k < s->np; k++) { free(s->p[k].path); free(s->p[k].rows); free(s->p[k].vals); free(s->p[k].ends); free(s->p[k].nodes); }
    dp_free(&s->dpool);
    free(s->p); free(s->out.p);
}

/* the size of the values of a path, as _rare counts it */
static inline uint64_t vbytes(const SPath *q) { return q->kind == SK_S ? q->nv : q->nv; }
/* paths that cost more than they are good for: their values go into the skeletons as JSON text */
static inline void rare(Shred *s, uint64_t rows, uint8_t *out) {
    memset(out, 0, s->np);
    uint8_t *done = (uint8_t *)w5_zalloc(s->np + 1);
    for (uint32_t g = 0; g < s->np; g++) {
        if (done[g]) continue;
        uint32_t members[8], nm = 0;
        for (uint32_t k = g; k < s->np; k++) if (!done[k] && s->p[k].plen == s->p[g].plen && !memcmp(s->p[k].path, s->p[g].path, s->p[g].plen)) { done[k] = 1; if (nm < 8) members[nm++] = k; }
        int ok = 1;
        uint64_t total = 0, distinct = 0;
        for (uint32_t j = 0; j < nm; j++) { if (s->p[members[j]].lifted || s->p[members[j]].kind == SK_T || s->p[members[j]].nrows > SMALL) ok = 0; total += vbytes(&s->p[members[j]]); }
        if (!ok) continue;
        uint64_t all = 0;
        for (uint32_t j = 0; j < nm; j++) all += s->p[members[j]].nrows;
        uint64_t *r = (uint64_t *)w5_alloc(all * 8 + 8), m = 0;
        for (uint32_t j = 0; j < nm; j++) { memcpy(r + m, s->p[members[j]].rows, s->p[members[j]].nrows * 8); m += s->p[members[j]].nrows; }
        qsort(r, m, 8, bld_cmp_u64);
        for (uint64_t j = 0; j < m; j++) distinct += !j || r[j] != r[j - 1];
        free(r);
        uint64_t least = rows / 16 > 8 ? rows / 16 : 8;
        if (distinct < least && total < SMALL) for (uint32_t j = 0; j < nm; j++) out[members[j]] = 1;
    }
    free(done);
}
/* the skeletons with the values of rare paths put in, and the other paths numbered again */
static inline uint64_t read_num(const uint8_t *p, uint64_t *at, uint64_t n) { uint64_t v = 0; while (*at < n && p[*at] >= '0' && p[*at] <= '9') v = v * 10 + (uint64_t)(p[(*at)++] - '0'); return v; }
static inline void value_text(const Shred *s, const SPath *q, uint64_t k, WJBuf *o) {
    char t[32];
    switch (q->kind) {
    case SK_I: { int64_t v; memcpy(&v, q->vals + 8 * k, 8); int n = snprintf(t, sizeof t, "%lld", (long long)v); wjb_put(o, t, (uint64_t)n); break; }
    case SK_F: { double v; memcpy(&v, q->vals + 8 * k, 8); wj_float(v, o); break; }
    case SK_B: if (q->vals[k]) wjb_put(o, "true", 4); else wjb_put(o, "false", 5); break;
    case SK_S: { uint64_t a = k ? q->ends[k - 1] : 0; wj_quote(q->vals + a, q->ends[k] - a, 1, o); break; }
    }
    (void)s;
}
static inline void inline_rare(Shred *s, uint8_t **texts, uint64_t *lens, uint64_t rows, const uint8_t *israre) {
    uint32_t *now = (uint32_t *)w5_alloc(s->np * 4 + 4), left = 0;
    for (uint32_t k = 0; k < s->np; k++) now[k] = israre[k] ? UINT32_MAX : left++;
    uint64_t *feed = (uint64_t *)w5_zalloc(s->np * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        const uint8_t *t = texts[r];
        uint64_t n = lens[r], at = 0;
        WJBuf o = {0};
        while (at < n) {
            uint8_t c = t[at];
            if (c != 1 && c != 2 && c != 3 && c != 4) { uint64_t e = at; while (e < n && t[e] != 1 && t[e] != 2 && t[e] != 3 && t[e] != 4) e++; wjb_put(&o, t + at, e - at); at = e; continue; }
            if (c == 3) {
                uint64_t q = at + 1;
                while (q < n && t[q] != ';') q++;
                if (q < n) q++;
                wjb_put(&o, t + at, q - at);
                at = q;
                continue;
            }
            if (c == 4) {
                uint64_t q = at + 1;
                wjb_put(&o, "\x04", 1);
                int first = 1;
                while (q < n && t[q] != ';') {
                    if (!first) { wjb_put(&o, ",", 1); if (t[q] == ',') q++; }
                    uint32_t idx = (uint32_t)read_num(t, &q, n);
                    char tmp[24];
                    int k = snprintf(tmp, sizeof tmp, "%u", now[idx]);
                    wjb_put(&o, tmp, (uint64_t)k);
                    first = 0;
                }
                if (q < n && t[q] == ';') q++;
                wjb_put(&o, ";", 1);
                at = q;
                continue;
            }
            uint64_t q = at + 1;
            uint32_t a = (uint32_t)read_num(t, &q, n), bb = 0;
            if (c == 2) { q++; bb = (uint32_t)read_num(t, &q, n); }
            q++;                                                      /* ; */
            char tmp[40];
            if (c == 1) {
                if (israre[a]) value_text(s, &s->p[a], feed[a]++, &o);
                else { int k = snprintf(tmp, sizeof tmp, "\x01%u;", now[a]); wjb_put(&o, tmp, (uint64_t)k); }
            } else if (israre[a]) {
                uint32_t len;
                memcpy(&len, s->p[a].vals + 4 * feed[a]++, 4);
                wjb_put(&o, "[", 1);
                for (uint32_t j = 0; j < len; j++) { if (j) wjb_put(&o, ",", 1); value_text(s, &s->p[bb], feed[bb]++, &o); }
                wjb_put(&o, "]", 1);
            } else { int k = snprintf(tmp, sizeof tmp, "\x02%u,%u;", now[a], now[bb]); wjb_put(&o, tmp, (uint64_t)k); }
            at = q;
        }
        texts[r] = (uint8_t *)bld_keep(s->b, o.p ? o.p : w5_alloc(1));
        lens[r] = o.n;
    }
    uint32_t m = 0;
    for (uint32_t k = 0; k < s->np; k++) {
        if (israre[k]) { free(s->p[k].path); free(s->p[k].rows); free(s->p[k].vals); free(s->p[k].ends); free(s->p[k].nodes); continue; }
        s->p[m++] = s->p[k];
    }
    s->np = m;
    free(now); free(feed);
}

/* key index: bucket = top bits of the hash -> ends -> (1 byte of the hash, row). The seed is random, so nobody can fill one bucket on purpose */
static inline uint64_t key_hash(const uint8_t *seed, int text, const uint8_t *p, uint64_t n, int64_t v) {
    uint8_t buf[17], h[8];
    if (text) {
        uint8_t *t = (uint8_t *)w5_alloc(n + 1);
        t[0] = 's'; memcpy(t + 1, p, n);
        w5_blake2b(h, 8, seed, 16, t, n + 1);
        free(t);
    } else {
        buf[0] = 'i';
        for (int k = 0; k < 16; k++) buf[1 + k] = (uint8_t)(k < 8 ? (uint64_t)v >> (8 * k) : (v < 0 ? 0xFF : 0));
        w5_blake2b(h, 8, seed, 16, buf, 17);
    }
    uint64_t r;
    memcpy(&r, h, 8);
    return r;
}
static inline int keys_col(W5B *b, uint32_t parent, uint32_t space, const W5In *kc) {
    uint64_t n = kc->rows;
    uint8_t *seed = (uint8_t *)bld_keep(b, w5_alloc(17));
    if (b->has_seed) memcpy(seed, b->seed, 16);
    else if (v9_random_bytes(seed, 16) != 0) return bld_fail(b, "no random bytes for the key index");
    int bits = 0;
    { int bl = 0; uint64_t x = n; while (x) { bl++; x >>= 1; } bits = bl - 2 > 0 ? bl - 2 : 0; }
    seed[16] = (uint8_t)bits;
    uint64_t *h = (uint64_t *)w5_alloc(n * 8 + 8);
    for (uint64_t r = 0; r < n; r++) {
        if (kc->kind == W5I_TEXT) { uint64_t a = r ? kc->ends[r - 1] : 0; h[r] = key_hash(seed, 1, kc->bytes + a, kc->ends[r] - a, 0); }
        else { W5A x = w5a(kc->values, n, kc->nw, kc->nk == 'u' ? 'u' : 'i'); h[r] = key_hash(seed, 0, NULL, 0, x.k == 'u' ? (int64_t)w5a_u(x, r) : w5a_i(x, r)); }
    }
    uint64_t nb = 1ull << bits;
    uint64_t *cnt = (uint64_t *)w5_zalloc(nb * 8 + 8), *pos = (uint64_t *)w5_zalloc(nb * 8 + 8);
    for (uint64_t r = 0; r < n; r++) cnt[bits ? h[r] >> (64 - bits) : 0]++;
    for (uint64_t k = 1; k < nb; k++) pos[k] = pos[k - 1] + cnt[k - 1];
    W5A mark = owned(b, n, 1, 'u'), row = owned(b, n, 4, 'u');
    for (uint64_t r = 0; r < n; r++) {
        uint64_t k = bits ? h[r] >> (64 - bits) : 0, at = pos[k]++;
        mark.p[at] = (uint8_t)(h[r] & 255);
        uint32_t rr = (uint32_t)r;
        memcpy(row.p + 4 * at, &rr, 4);
    }
    free(h); free(pos);
    uint32_t nl;
    const uint8_t *nm = KID(b, parent, "keys", &nl);
    Kw kw = {0}; kw.tail = seed; kw.tail_len = 17;
    uint32_t i = bld_add(b, nm, nl, 0x53, parent, space, W5R_KEYS, NULL, NULL, 0, &kw);
    uint32_t bs = space_of(b, space, nb);
    uint32_t s = ends_col(b, i, bs, cnt, nb);
    free(cnt);
    nm = KID(b, i, "mark", &nl); add_data(b, nm, nl, 0x50, i, s, W5R_UNITS, mark);
    nm = KID(b, i, "row", &nl); add_data(b, nm, nl, 0x52, i, s, W5R_UNITS, row);
    return 0;
}

/* a column of plain values of one kind from a path */
static inline int path_values(W5B *b, const At *at, const Shred *s, SPath *q) {
    if (q->vals) { bld_keep(b, q->vals); }                               /* the stored columns point into these */
    if (q->ends) { bld_keep(b, q->ends); }
    W5In in;
    memset(&in, 0, sizeof in);
    in.name = at->name; in.name_len = at->nl; in.rows = q->nrows;
    if (q->kind == SK_S) { in.kind = W5I_TEXT; in.bytes = q->vals ? q->vals : (const uint8_t *)""; in.ends = q->ends; }
    else if (q->kind == SK_T) return column_nodes(b, at, s->d, typed_decl((Shred *)s, q->path, q->plen), q->nodes, q->nrows);
    else { in.kind = W5I_NUMBERS; in.values = q->vals; in.nk = q->kind == SK_I ? 'i' : q->kind == SK_F ? 'f' : q->kind == SK_B ? 'b' : 'u'; in.nw = q->kind == SK_B ? 1 : q->kind == SK_N ? 4 : 8; }
    return column_in(b, &in, at);
}

static inline const W5In *find_in(W5B *b, const uint8_t *name, uint32_t nl) {
    for (uint32_t k = 0; k < b->nin; k++) if (b->in[k].name_len == nl && !memcmp(b->in[k].name, name, nl)) return &b->in[k];
    return NULL;
}

static inline int documents_in(W5B *b, const W5In *in, const At *at, WJDoc *d) {
    uint64_t rows = in->rows;
    uint32_t code = in->yaml ? W5T_YAML : W5T_JSON;
    wj_clear(d);
    int64_t types = -1;
    if (in->types && in->types_len) {
        types = wj_parse(d, in->types, in->types_len);
        if (types < 0 || d->node[types].t != WJ_OBJ) return bld_fail(b, "column '%.*s': types must be a JSON object", (int)in->name_len, in->name);
    }
    int has_types = types >= 0 && d->node[types].n > 0;
    if (in->mode == 0) {
        if (has_types || in->key) return bld_fail(b, "typed paths and keys need mode 'shredded' or 'hashed'");
        Kw kw = {0}; kw.tail = (const uint8_t *)"{\"mode\":\"text\"}"; kw.tail_len = 15;
        uint32_t i = add_at(b, at, code, NULL, NULL, 0, &kw);
        valid_col(b, i, at->space, in->valid, rows);
        uint8_t *data;
        uint64_t *ends = (uint64_t *)bld_keep(b, w5_alloc(rows * 8 + 8));
        WJBuf all = {0};
        for (uint64_t r = 0; r < rows; r++) {
            if (!in->valid || in->valid[r]) {
                uint64_t a = r ? in->ends[r - 1] : 0, len = in->ends[r] - a;
                if (in->yaml) {
                    wj_clear(d);
                    if (wy_parse(d, in->bytes + a, len) < 0) { free(all.p); return bld_fail(b, "column '%.*s', row %llu: %s", (int)in->name_len, in->name, (unsigned long long)r, d->err); }
                    if (!wj_utf8(in->bytes + a, len)) { free(all.p); return bld_fail(b, "column '%.*s': text is not UTF-8", (int)in->name_len, in->name); }
                    wjb_put(&all, in->bytes + a, len);
                } else {
                    wj_clear(d);
                    int64_t x = wj_parse(d, in->bytes + a, len);
                    if (x < 0) { free(all.p); return bld_fail(b, "column '%.*s', row %llu: %s", (int)in->name_len, in->name, (unsigned long long)r, d->err); }
                    if (wj_dump(d, (uint64_t)x, 0, &all)) { free(all.p); return bld_fail(b, "column '%.*s', row %llu: a value JSON cannot keep", (int)in->name_len, in->name, (unsigned long long)r); }
                }
            }
            ends[r] = all.n;
        }
        data = (uint8_t *)bld_keep(b, all.p ? all.p : w5_alloc(1));
        packed(b, i, at->space, data, ends, rows, NULL, NULL, 0);
        return (int)i;
    }
    if (in->mode != 1 && in->mode != 2) return bld_fail(b, "mode is 'text', 'shredded' or 'hashed'");
    const W5In *kc = NULL;
    if (in->mode == 2) {
        if (!in->key || !(kc = find_in(b, in->key, in->key_len))) return bld_fail(b, "hashed documents need key= naming a column of the table");
        if ((kc->kind != W5I_TEXT && !(kc->kind == W5I_NUMBERS && (kc->nk == 'i' || kc->nk == 'u'))) || kc->valid) return bld_fail(b, "the key column must be unique and never null");
        /* unique */
        uint64_t n = kc->rows;
        uint64_t *h = (uint64_t *)w5_alloc(n * 16 + 16);
        for (uint64_t r = 0; r < n; r++) {
            uint64_t k2[2];
            if (kc->kind == W5I_TEXT) { uint64_t a = r ? kc->ends[r - 1] : 0; uint8_t *t = (uint8_t *)w5_alloc(kc->ends[r] - a + 2); t[0] = 's'; memcpy(t + 1, kc->bytes + a, kc->ends[r] - a); name16(t, kc->ends[r] - a + 1, k2); free(t); }
            else { W5A x = w5a(kc->values, n, kc->nw, kc->nk); int64_t v = kc->nk == 'u' ? (int64_t)w5a_u(x, r) : w5a_i(x, r); uint8_t t[9] = {'i'}; memcpy(t + 1, &v, 8); name16(t, 9, k2); }
            h[2 * r] = k2[0]; h[2 * r + 1] = k2[1];
        }
        HMap m = {0};
        int dup = 0;
        for (uint64_t r = 0; r < n && !dup; r++) { if (hget(&m, h + 2 * r)) dup = 1; else hput(&m, h + 2 * r, 1); }
        free(m.e); free(h);
        if (dup) return bld_fail(b, "the key column must be unique and never null");
    }
    /* tail: {"mode": ..., "key": ..., "types": ...} as json.dumps writes it (", " and ": ") */
    WJBuf tl = {0};
    wjb_put(&tl, "{\"mode\": \"", 10);
    wjb_put(&tl, in->mode == 1 ? "shredded" : "hashed", in->mode == 1 ? 8 : 6);
    wjb_put(&tl, "\", \"key\": ", 10);
    if (kc) wj_quote(in->key, in->key_len, 1, &tl); else wjb_put(&tl, "null", 4);
    wjb_put(&tl, ", \"types\": ", 11);
    if (types >= 0) {                                                 /* json.dumps with its default separators */
        WJBuf t = {0};
        wj_dump(d, (uint64_t)types, 1, &t);
        /* ", " and ": " outside of strings */
        int instr = 0;
        for (uint64_t k = 0; k < t.n; k++) {
            uint8_t c = t.p[k];
            wjb_put(&tl, &c, 1);
            if (instr) { if (c == '\\') { k++; wjb_put(&tl, &t.p[k], 1); } else if (c == '"') instr = 0; continue; }
            if (c == '"') instr = 1;
            else if (c == ',' || c == ':') wjb_put(&tl, " ", 1);
        }
        free(t.p);
    } else wjb_put(&tl, "{}", 2);
    wjb_put(&tl, "}", 1);
    Kw kw = {0}; kw.tail = (const uint8_t *)bld_keep(b, tl.p); kw.tail_len = (uint32_t)tl.n;
    uint32_t i = add_at(b, at, code, NULL, NULL, 0, &kw);
    valid_col(b, i, at->space, in->valid, rows);
    uint32_t nl;
    const uint8_t *nm = KID(b, i, "skeleton", &nl);
    uint32_t k = bld_add(b, nm, nl, W5T_TEXT, i, at->space, W5R_SKELETON, NULL, NULL, 0, NULL);
    Shred s;
    memset(&s, 0, sizeof s);
    s.b = b; s.d = d; s.types = has_types ? types : -1;
    s.max_cols = b->max_shred_cols ? b->max_shred_cols : 256;
    uint8_t **texts = (uint8_t **)w5_alloc(rows * sizeof *texts + 8);
    uint64_t *lens = (uint64_t *)w5_alloc(rows * 8 + 8);
    for (uint64_t r = 0; r < rows; r++) {
        texts[r] = NULL; lens[r] = 0;
        if (in->valid && !in->valid[r]) continue;
        uint64_t a = r ? in->ends[r - 1] : 0, len = in->ends[r] - a;
        int64_t x = in->yaml ? wy_parse(d, in->bytes + a, len) : wj_parse(d, in->bytes + a, len);
        if (x < 0) { shred_free(&s); free(texts); free(lens); return bld_fail(b, "column '%.*s', row %llu: %s", (int)in->name_len, in->name, (unsigned long long)r, d->err); }
        if (d->node[x].t == WJ_NULL) continue;                       /* a null document is an empty skeleton */
        if (has_types && d->node[x].t != WJ_OBJ) { shred_free(&s); free(texts); free(lens); return bld_fail(b, "typed paths need documents that are objects"); }
        s.row = r;
        uint64_t from = s.out.n;
        if (bld_walk(&s, (uint64_t)x, (const uint8_t *)"", 0, 1)) { shred_free(&s); free(texts); free(lens); return -1; }
        texts[r] = (uint8_t *)(uintptr_t)from;
        lens[r] = s.out.n - from;
    }
    uint8_t *base = (uint8_t *)bld_keep(b, s.out.p ? s.out.p : w5_alloc(1));
    s.out.p = NULL;
    for (uint64_t r = 0; r < rows; r++) texts[r] = base + (uintptr_t)texts[r];
    if (s.np > FEW) {
        uint8_t *israre = (uint8_t *)w5_alloc(s.np + 1);
        rare(&s, rows, israre);
        int any = 0;
        for (uint32_t j = 0; j < s.np; j++) any |= israre[j];
        if (any) inline_rare(&s, texts, lens, rows, israre);
        free(israre);
    }
    /* Finalize DPL5 subtree deduplication pool: keep entries used >= 2 times, inline singletons */
    if (s.dpool.n > 0) {
        int32_t *remap = (int32_t *)w5_alloc(s.dpool.n * 4);
        uint32_t nkept = 0;
        for (uint32_t p = 0; p < s.dpool.n; p++) remap[p] = s.dpool.e[p].count >= 2 ? (int32_t)nkept++ : -1;
        for (uint64_t r = 0; r < rows; r++) {
            const uint8_t *t = texts[r];
            uint64_t n = lens[r], at = 0;
            if (!memchr(t, 3, n)) continue;
            WJBuf o = {0};
            while (at < n) {
                if (t[at] != 3) { uint64_t e = at; while (e < n && t[e] != 3) e++; wjb_put(&o, t + at, e - at); at = e; continue; }
                uint64_t q = at + 1;
                uint32_t pid = (uint32_t)read_num(t, &q, n);
                if (q < n && t[q] == ';') q++;
                if (pid < s.dpool.n && remap[pid] >= 0) {
                    char tmp[24];
                    int kn = snprintf(tmp, sizeof tmp, "\x03%d;", remap[pid]);
                    wjb_put(&o, tmp, (uint64_t)kn);
                } else if (pid < s.dpool.n) {
                    wjb_put(&o, s.dpool.e[pid].raw, s.dpool.e[pid].len);
                }
                at = q;
            }
            texts[r] = (uint8_t *)bld_keep(b, o.p ? o.p : w5_alloc(1));
            lens[r] = o.n;
        }
        if (nkept > 0) {
            WJBuf raw = {0};
            for (uint32_t p = 0; p < s.dpool.n; p++) {
                if (remap[p] < 0) continue;
                dp_put_uleb(&raw, s.dpool.e[p].len);
                wjb_put(&raw, s.dpool.e[p].raw, s.dpool.e[p].len);
            }
            size_t zcap = ZSTD_compressBound(raw.n);
            uint8_t *zbuf = (uint8_t *)w5_alloc(zcap);
            size_t zn = ZSTD_compress(zbuf, zcap, raw.p, raw.n, 3);
            int use_z = !ZSTD_isError(zn) && zn < raw.n;
            WJBuf hdr = {0};
            wjb_put(&hdr, "DPL5", 4);
            uint8_t ver = 1, fl = use_z ? 1 : 0;
            uint16_t res = 0;
            uint32_t rlen = (uint32_t)raw.n;
            wjb_put(&hdr, &ver, 1); wjb_put(&hdr, &fl, 1); wjb_put(&hdr, &res, 2);
            wjb_put(&hdr, &rlen, 4); wjb_put(&hdr, &nkept, 4);
            if (use_z) wjb_put(&hdr, zbuf, zn);
            else wjb_put(&hdr, raw.p, raw.n);
            free(zbuf); free(raw.p);
            w5b_add_ext(b, i, "vcol.docpool", hdr.p, hdr.n);
        }
        free(remap);
    }
    /* Optional lossless YAML sidecar ("vcol.rawyaml" / RYM5) */
    if (in->yaml && in->lossless_yaml) {
        WJBuf raw = {0};
        uint64_t r64 = rows;
        wjb_put(&raw, &r64, 8);
        wjb_put(&raw, in->ends, rows * 8);
        uint64_t total_y = rows ? in->ends[rows - 1] : 0;
        if (total_y) wjb_put(&raw, in->bytes, total_y);
        size_t zcap = ZSTD_compressBound(raw.n);
        uint8_t *zbuf = (uint8_t *)w5_alloc(zcap);
        size_t zn = ZSTD_compress(zbuf, zcap, raw.p, raw.n, 3);
        int use_z = !ZSTD_isError(zn) && zn < raw.n;
        WJBuf hdr = {0};
        wjb_put(&hdr, "RYM5", 4);
        uint8_t ver = 1, fl = use_z ? 1 : 0;
        uint16_t res = 0;
        uint32_t rlen = (uint32_t)raw.n;
        wjb_put(&hdr, &ver, 1); wjb_put(&hdr, &fl, 1); wjb_put(&hdr, &res, 2);
        wjb_put(&hdr, &rlen, 4);
        if (use_z) wjb_put(&hdr, zbuf, zn);
        else wjb_put(&hdr, raw.p, raw.n);
        free(zbuf); free(raw.p);
        w5b_add_ext(b, i, "vcol.rawyaml", hdr.p, hdr.n);
    }
    uint64_t total = 0;
    for (uint64_t r = 0; r < rows; r++) total += lens[r];
    uint8_t *data = (uint8_t *)bld_keep(b, w5_alloc(total + 1));
    uint64_t *ends = (uint64_t *)bld_keep(b, w5_alloc(rows * 8 + 8)), o = 0;
    for (uint64_t r = 0; r < rows; r++) { memcpy(data + o, texts[r], lens[r]); o += lens[r]; ends[r] = o; }
    free(texts); free(lens);
    packed(b, k, at->space, data, ends, rows, NULL, NULL, 0);
    for (uint32_t j = 0; j < s.np; j++) {
        SPath *q = &s.p[j];
        uint32_t ll = 1 + q->plen;
        char *label = (char *)w5_alloc(ll + 1);
        label[0] = SK_LETTER[q->kind];
        memcpy(label + 1, q->path, q->plen);
        int every = q->nrows == rows;
        for (uint64_t r = 0; r < q->nrows && every; r++) every = q->rows[r] == r;
        At a2;
        if (every) {
            a2.name = kid(b, i, label, ll, &a2.nl); a2.parent = i; a2.space = at->space; a2.role = W5R_PATH;
            free(label);
            if (path_values(b, &a2, &s, q) < 0) { for (uint32_t z = 0; z <= j; z++) s.p[z].vals = NULL, s.p[z].ends = NULL; shred_free(&s); return -1; }
            continue;
        }
        uint32_t pnl;
        const uint8_t *pn = kid(b, i, label, ll, &pnl);
        free(label);
        uint32_t p = bld_add(b, pn, pnl, W5T_JSON, i, at->space, W5R_PATH, NULL, NULL, 0, NULL);
        uint64_t *cnt = (uint64_t *)w5_zalloc(rows * 8 + 8);
        for (uint64_t r = 0; r < q->nrows; r++) cnt[q->rows[r]]++;
        uint32_t t = ends_col(b, p, at->space, cnt, rows);
        free(cnt);
        a2.name = KID(b, p, "units", &a2.nl); a2.parent = p; a2.space = t; a2.role = W5R_UNITS;
        if (path_values(b, &a2, &s, q) < 0) { for (uint32_t z = 0; z <= j; z++) s.p[z].vals = NULL, s.p[z].ends = NULL; shred_free(&s); return -1; }
    }
    for (uint32_t j = 0; j < s.np; j++) s.p[j].vals = NULL, s.p[j].ends = NULL;     /* kept by the columns */
    shred_free(&s);
    if (kc && keys_col(b, i, at->space, kc)) return -1;
    return (int)i;
}

/* ---------------------------------------------------------------- columns of JSON values (tables, typed paths) */

static inline int64_t infer(const WJDoc *d, const int64_t *nodes, uint64_t n, char *t) {         /* -> type name in t */
    int ints = 0;
    for (uint64_t k = 0; k < n; k++) {
        if (nodes[k] < 0 || d->node[nodes[k]].t == WJ_NULL) continue;
        switch (d->node[nodes[k]].t) {
        case WJ_TRUE: case WJ_FALSE: strcpy(t, "bool"); return 0;
        case WJ_INT: case WJ_BIG: ints = 1; continue;
        case WJ_FLOAT: strcpy(t, "f8"); return 0;
        case WJ_STR: strcpy(t, "string"); return 0;
        default: strcpy(t, "json"); return 0;
        }
    }
    strcpy(t, ints ? "i8" : "string");
    return 0;
}
static inline int is_null(const WJDoc *d, int64_t x) { return x < 0 || d->node[x].t == WJ_NULL; }
int64_t w5_parse_datetime(const uint8_t *s, uint64_t n, int unit, int *ok);
static inline int unit_of(const uint8_t *s, uint64_t n) {
    static const char *u[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
    for (int k = 0; k < 10; k++) if (strlen(u[k]) == n && !memcmp(u[k], s, n)) return k;
    return -1;
}
static inline int column_nodes(W5B *b, const At *at, const WJDoc *d, int64_t decl, const int64_t *nodes, uint64_t n) {
    char t[24];
    const uint8_t *tn = NULL;
    uint64_t tl = 0;
    int64_t tnode = decl_get(d, decl, "t");
    if (tnode >= 0 && d->node[tnode].t == WJ_STR) { tn = d->text + d->node[tnode].v.s.a; tl = d->node[tnode].v.s.b; }
    else if (decl < 0) { infer(d, nodes, n, t); tn = (const uint8_t *)t; tl = strlen(t); }
    else return bld_fail(b, "a type needs \"t\"");
    if (tl >= sizeof t) return bld_fail(b, "unknown type");
    memmove(t, tn, tl); t[tl] = 0;
    uint8_t *valid = (uint8_t *)bld_keep(b, w5_alloc(n + 1));
    int all = 1;
    for (uint64_t k = 0; k < n; k++) { valid[k] = !is_null(d, nodes[k]); all &= valid[k]; }
    W5In in;
    memset(&in, 0, sizeof in);
    in.name = at->name; in.name_len = at->nl; in.rows = n; in.valid = all ? NULL : valid;
    int w = 0; char k = 0;
    if (!strcmp(t, "bool")) { k = 'b'; w = 1; }
    else if (strlen(t) == 2 && (t[0] == 'i' || t[0] == 'u' || t[0] == 'f') && (t[1] == '1' || t[1] == '2' || t[1] == '4' || t[1] == '8') && !(t[0] == 'f' && t[1] == '1')) { k = t[0]; w = t[1] - '0'; }
    if (k) {
        uint8_t *v = (uint8_t *)bld_keep(b, w5_zalloc(n * (uint64_t)w + 8));
        W5A a = w5a(v, n, w, k == 'b' ? 'u' : k);
        for (uint64_t r = 0; r < n; r++) {
            if (!valid[r]) continue;
            const WJNode *q = &d->node[nodes[r]];
            double f; int64_t iv; int isf = 0;
            if (q->t == WJ_INT) iv = q->v.i; else if (q->t == WJ_TRUE || q->t == WJ_FALSE) iv = q->t == WJ_TRUE; else if (q->t == WJ_FLOAT) { f = q->v.f; isf = 1; } else return bld_fail(b, "a value does not fit %s", t);
            if (k == 'f') { double x = isf ? f : (double)iv; if (w == 8) memcpy(v + 8 * r, &x, 8); else if (w == 4) { float y = (float)x; memcpy(v + 4 * r, &y, 4); } else { _Float16 y = (_Float16)x; memcpy(v + 2 * r, &y, 2); } }
            else if (k == 'b') v[r] = isf ? f != 0 : iv != 0;
            else {
                if (isf) { if (f != trunc(f) || !(fabs(f) < 9.3e18)) return bld_fail(b, "%s does not fit %s", "a value", t); iv = (int64_t)f; }
                w5a_set(a, r, (uint64_t)iv);
                int64_t back = k == 'u' ? (int64_t)w5a_u(a, r) : w5a_i(a, r);
                if (back != iv || (k == 'u' && iv < 0)) return bld_fail(b, "%lld does not fit %s", (long long)iv, t);
            }
        }
        in.kind = W5I_NUMBERS; in.nk = k; in.nw = w; in.values = v;
        return column_in(b, &in, at);
    }
    if (!strcmp(t, "string") || !strcmp(t, "char")) {
        WJBuf all = {0};
        uint64_t *ends = (uint64_t *)bld_keep(b, w5_alloc(n * 8 + 8));
        uint32_t *cps = !strcmp(t, "char") ? (uint32_t *)bld_keep(b, w5_zalloc(n * 4 + 4)) : NULL;
        int any = 0;
        for (uint64_t r = 0; r < n; r++) {
            if (valid[r]) {
                const WJNode *q = &d->node[nodes[r]];
                if (q->t != WJ_STR) { free(all.p); return bld_fail(b, "column '%.*s' mixes text and other values", (int)at->nl, at->name); }
                if (wj_lone(d->text + q->v.s.a, q->v.s.b)) { free(all.p); return bld_fail(b, "text is not UTF-8"); }
                wjb_put(&all, d->text + q->v.s.a, q->v.s.b);
                any = 1;
                if (cps) {
                    const uint8_t *p = d->text + q->v.s.a;
                    uint64_t len = q->v.s.b;
                    int m = len ? (p[0] < 0x80 ? 1 : p[0] >> 5 == 6 ? 2 : p[0] >> 4 == 14 ? 3 : 4) : 0;
                    if (!len || (uint64_t)m != len) { free(all.p); return bld_fail(b, "column '%.*s': a char is one character", (int)at->nl, at->name); }
                    uint32_t c = m == 1 ? p[0] : (p[0] & (0x3Fu >> (m - 1)));
                    for (int j = 1; j < m; j++) c = c << 6 | (p[j] & 63);
                    cps[r] = c;
                }
            }
            ends[r] = all.n;
        }
        if (!cps && !any && decl >= 0) { free(all.p); return bld_fail(b, "a string column that is all null is not supported"); }
        if (cps) { free(all.p); in.kind = W5I_CHAR; in.codes = cps; return column_in(b, &in, at); }
        in.kind = W5I_TEXT; in.bytes = (const uint8_t *)bld_keep(b, all.p ? all.p : w5_alloc(1)); in.ends = ends;
        return column_in(b, &in, at);
    }
    if (!strcmp(t, "datetime")) {
        int64_t un = decl_get(d, decl, "unit");
        int unit = un >= 0 && d->node[un].t == WJ_STR ? unit_of(d->text + d->node[un].v.s.a, d->node[un].v.s.b) : 7;
        if (unit < 0) return bld_fail(b, "unsupported datetime unit");
        int64_t *v = (int64_t *)bld_keep(b, w5_alloc(n * 8 + 8));
        for (uint64_t r = 0; r < n; r++) {
            if (!valid[r]) { v[r] = INT64_MIN; continue; }
            const WJNode *q = &d->node[nodes[r]];
            if (q->t == WJ_INT) v[r] = q->v.i;
            else if (q->t == WJ_STR) { int ok; v[r] = w5_parse_datetime(d->text + q->v.s.a, q->v.s.b, unit, &ok); if (!ok) return bld_fail(b, "not a date: '%.*s'", (int)(q->v.s.b > 64 ? 64 : q->v.s.b), d->text + q->v.s.a); }
            else return bld_fail(b, "not a date");
        }
        in.kind = W5I_DATETIME; in.values = v; in.unit = unit; in.valid = NULL;
        return column_in(b, &in, at);
    }
    if (!strcmp(t, "decimal")) {
        int64_t pn = decl_get(d, decl, "places");
        int places = pn >= 0 && d->node[pn].t == WJ_INT ? (int)d->node[pn].v.i : 0;
        if (places < 0 || places > 18) return bld_fail(b, "decimal places must be 0 to 18");
        int64_t *v = (int64_t *)bld_keep(b, w5_zalloc(n * 8 + 8));
        for (uint64_t r = 0; r < n; r++) {
            if (!valid[r]) continue;
            const WJNode *q = &d->node[nodes[r]];
            WJBuf tx = {0};
            if (q->t == WJ_STR) wjb_put(&tx, d->text + q->v.s.a, q->v.s.b); else if (q->t == WJ_INT || q->t == WJ_BIG) wj_dump(d, (uint64_t)nodes[r], 1, &tx); else if (q->t == WJ_FLOAT) wj_float(q->v.f, &tx); else return bld_fail(b, "not a decimal");
            /* digits . digits [e exp] -> integer * 10^places exactly */
            int neg = 0, seen = 0, frac = 0, exp10 = 0, bad = 0, dot = 0;
            __int128 m = 0;
            for (uint64_t j = 0; j < tx.n && !bad; j++) {
                uint8_t c = tx.p[j];
                if (j == 0 && (c == '-' || c == '+')) { neg = c == '-'; continue; }
                if (c >= '0' && c <= '9') { if (m < ((__int128)1 << 100)) m = m * 10 + (c - '0'); else bad = 1; seen = 1; if (dot) frac++; continue; }
                if (c == '.' && !dot) { dot = 1; continue; }
                if ((c == 'e' || c == 'E') && seen) { exp10 = atoi((const char *)tx.p + j + 1 < (const char *)tx.p + tx.n ? (char *)tx.p + j + 1 : "0"); break; }
                bad = 1;
            }
            int shift = places + exp10 - frac;
            if (shift < 0) { for (int j = 0; j < -shift; j++) { if (m % 10) bad = 1; m /= 10; } }
            else for (int j = 0; j < shift && !bad; j++) { m *= 10; if (m > ((__int128)1 << 100)) bad = 1; }
            free(tx.p);
            if (bad || !seen || m > (__int128)INT64_MAX) return bld_fail(b, "a value has more than %d decimal places", places);
            v[r] = neg ? -(int64_t)m : (int64_t)m;
        }
        in.kind = W5I_DECIMAL; in.values = v; in.places = places;
        return column_in(b, &in, at);
    }
    if (!strcmp(t, "nominal") || !strcmp(t, "ordinal")) {
        int64_t lv = decl_get(d, decl, "levels");
        int ordered = !strcmp(t, "ordinal");
        if (ordered && lv < 0) return bld_fail(b, "an ordinal type needs levels");
        WJBuf lb = {0};
        uint64_t *le = NULL;
        uint32_t nlv = 0;
        uint32_t *codes = (uint32_t *)bld_keep(b, w5_zalloc(n * 4 + 4));
        /* the levels: given, or the values in order of first appearance */
        int64_t *ln = NULL;
        if (lv >= 0) {
            if (d->node[lv].t != WJ_ARR) return bld_fail(b, "levels must be a list");
            nlv = d->node[lv].n;
            ln = (int64_t *)w5_alloc((nlv + 1) * 8);
            uint64_t c = (uint64_t)lv + 1;
            for (uint32_t j = 0; j < nlv; j++) { ln[j] = (int64_t)c; c = d->node[c].end; }
        } else {
            ln = (int64_t *)w5_alloc((n + 1) * 8);
            for (uint64_t r = 0; r < n; r++) {
                if (!valid[r]) continue;
                int seen = 0;
                for (uint32_t j = 0; j < nlv && !seen; j++) { const WJNode *a = &d->node[ln[j]], *q = &d->node[nodes[r]]; seen = a->t == q->t && a->v.s.b == q->v.s.b && !memcmp(d->text + a->v.s.a, d->text + q->v.s.a, q->v.s.b); }
                if (!seen) ln[nlv++] = nodes[r];
            }
        }
        le = (uint64_t *)bld_keep(b, w5_alloc((nlv + 1) * 8));
        for (uint32_t j = 0; j < nlv; j++) { const WJNode *q = &d->node[ln[j]]; if (q->t != WJ_STR) { free(ln); free(lb.p); return bld_fail(b, "levels are texts"); } wjb_put(&lb, d->text + q->v.s.a, q->v.s.b); le[j] = lb.n; }
        for (uint64_t r = 0; r < n; r++) {
            if (!valid[r]) continue;
            const WJNode *q = &d->node[nodes[r]];
            uint32_t j;
            for (j = 0; j < nlv; j++) { const WJNode *a = &d->node[ln[j]]; if (q->t == WJ_STR && a->v.s.b == q->v.s.b && !memcmp(d->text + a->v.s.a, d->text + q->v.s.a, q->v.s.b)) break; }
            if (j == nlv) { free(ln); free(lb.p); return bld_fail(b, "a value is not one of the levels"); }
            codes[r] = j;
        }
        free(ln);
        in.kind = W5I_LABELS; in.codes = codes; in.lbytes = (const uint8_t *)bld_keep(b, lb.p ? lb.p : w5_alloc(1)); in.lends = le; in.nlevels = nlv; in.ordered = ordered;
        return column_in(b, &in, at);
    }
    if (!strcmp(t, "json") || !strcmp(t, "yaml") || !strcmp(t, "table")) {
        int table = !strcmp(t, "table");
        WJBuf all = {0};
        uint64_t *ends = (uint64_t *)bld_keep(b, w5_alloc(n * 8 + 8));
        for (uint64_t r = 0; r < n; r++) { if (valid[r] && wj_dump(d, (uint64_t)nodes[r], 0, &all)) { free(all.p); return bld_fail(b, "a value JSON cannot keep"); } ends[r] = all.n; }
        in.bytes = (const uint8_t *)bld_keep(b, all.p ? all.p : w5_alloc(1)); in.ends = ends;
        int64_t sub = decl_get(d, decl, table ? "columns" : "types");
        if (sub >= 0) { WJBuf tb = {0}; wj_dump(d, (uint64_t)sub, 0, &tb); in.types = (const uint8_t *)bld_keep(b, tb.p); in.types_len = tb.n; }
        if (table) in.kind = W5I_TABLE;
        else {
            int64_t mo = decl_get(d, decl, "mode");
            in.kind = W5I_DOCS; in.yaml = 0; in.mode = 0;                         /* a YAML value from JSON is kept as JSON text */
            if (mo >= 0) { if (decl_is(d, mo, "shredded")) in.mode = 1; else if (decl_is(d, mo, "hashed")) return bld_fail(b, "typed paths and keys need mode 'shredded' or 'hashed'"); else if (!decl_is(d, mo, "text")) return bld_fail(b, "mode is 'text', 'shredded' or 'hashed'"); }
            if (!strcmp(t, "yaml")) return bld_fail(b, "a yaml value inside a document is not supported");
        }
        return column_in(b, &in, at);
    }
    static const struct { const char *t; int code; const char *elem; } kinds[] = {
        {"vector", 0xE4, "f4"}, {"matrix", 0xE5, "f4"}, {"tensor", 0xE6, "f4"}, {"image", 0xE1, "u1"}, {"video", 0xE2, "u1"}, {"audio", 0xE3, "i2"}};
    for (int j = 0; j < 6; j++) {
        if (strcmp(t, kinds[j].t)) continue;
        int64_t el = decl_get(d, decl, "elem"), mr = decl_get(d, decl, "max_rmse");
        char e[4] = {0};
        if (el >= 0 && d->node[el].t == WJ_STR && d->node[el].v.s.b == 2) memcpy(e, d->text + d->node[el].v.s.a, 2); else strcpy(e, kinds[j].elem);
        char ek = e[0]; int ew = e[1] - '0';
        if ((ek != 'i' && ek != 'u' && ek != 'f') || (ew != 1 && ew != 2 && ew != 4 && ew != 8)) return bld_fail(b, "unknown element type");
        /* nested lists -> shapes and values */
        uint32_t ndim = 0;
        for (uint64_t r = 0; r < n && !ndim; r++) if (valid[r]) { uint64_t c = (uint64_t)nodes[r]; while (d->node[c].t == WJ_ARR) { ndim++; if (!d->node[c].n) break; c = c + 1; } }
        if (!ndim || ndim > 8) return bld_fail(b, "column '%.*s': an array value is a list of numbers", (int)at->nl, at->name);
        uint32_t *shapes = (uint32_t *)bld_keep(b, w5_zalloc(n * ndim * 4 + 4));
        WJBuf vals = {0};
        for (uint64_t r = 0; r < n; r++) {
            if (!valid[r]) continue;
            uint64_t c = (uint64_t)nodes[r];
            for (uint32_t k2 = 0; k2 < ndim; k2++) { if (d->node[c].t != WJ_ARR) { free(vals.p); return bld_fail(b, "arrays of one row need one number of dimensions"); } shapes[r * ndim + k2] = d->node[c].n; if (!d->node[c].n) break; c = c + 1; }
            /* the leaves in order, checking a regular shape */
            uint64_t total = 1;
            for (uint32_t k2 = 0; k2 < ndim; k2++) total *= shapes[r * ndim + k2];
            uint64_t got = 0, end = d->node[nodes[r]].end;
            for (uint64_t q = (uint64_t)nodes[r]; q < end; q++) {
                const WJNode *x = &d->node[q];
                if (x->t == WJ_ARR) continue;
                double f = x->t == WJ_FLOAT ? x->v.f : x->t == WJ_INT ? (double)x->v.i : x->t == WJ_TRUE ? 1 : x->t == WJ_FALSE ? 0 : NAN;
                if (isnan(f) && x->t != WJ_FLOAT) { free(vals.p); return bld_fail(b, "an array holds a value that is not a number"); }
                uint8_t o[8];
                if (ek == 'f') { if (ew == 8) memcpy(o, &f, 8); else if (ew == 4) { float y = (float)f; memcpy(o, &y, 4); } else { _Float16 y = (_Float16)f; memcpy(o, &y, 2); } }
                else { int64_t iv = x->t == WJ_INT ? x->v.i : (int64_t)f; memcpy(o, &iv, (size_t)ew); }
                wjb_put(&vals, o, (uint64_t)ew);
                got++;
            }
            if (got != total) { free(vals.p); return bld_fail(b, "column '%.*s': ragged array", (int)at->nl, at->name); }
        }
        in.kind = W5I_ARRAY;
        in.arr.code = kinds[j].code; in.arr.ek = ek; in.arr.ew = ew; in.arr.data = bld_keep(b, vals.p ? vals.p : w5_alloc(1)); in.arr.ndim = ndim; in.arr.shapes = shapes;
        if (mr >= 0 && (d->node[mr].t == WJ_FLOAT || d->node[mr].t == WJ_INT)) { in.arr.lossy = 1; in.arr.max_rmse = d->node[mr].t == WJ_FLOAT ? d->node[mr].v.f : (double)d->node[mr].v.i; }
        return column_in(b, &in, at);
    }
    return bld_fail(b, "unknown type '%s'", t);
}

/* nested tables: one JSON array of objects per row */
static inline int table_in(W5B *b, const W5In *in, const At *at, WJDoc *d) {
    uint64_t rows = in->rows;
    wj_clear(d);
    int64_t decls = -1;
    if (in->types && in->types_len) { decls = wj_parse(d, in->types, in->types_len); if (decls < 0 || d->node[decls].t != WJ_OBJ) return bld_fail(b, "column '%.*s': columns must be a JSON object", (int)in->name_len, in->name); }
    int64_t *tabs = (int64_t *)w5_alloc(rows * 8 + 8);
    uint64_t *counts = (uint64_t *)w5_zalloc(rows * 8 + 8), nflat = 0;
    for (uint64_t r = 0; r < rows; r++) {
        tabs[r] = -1;
        if (in->valid && !in->valid[r]) continue;
        uint64_t a = r ? in->ends[r - 1] : 0;
        int64_t x = wj_parse(d, in->bytes + a, in->ends[r] - a);
        if (x < 0) { free(tabs); free(counts); return bld_fail(b, "column '%.*s', row %llu: %s", (int)in->name_len, in->name, (unsigned long long)r, d->err); }
        if (d->node[x].t == WJ_NULL) continue;
        if (d->node[x].t != WJ_ARR) { free(tabs); free(counts); return bld_fail(b, "column '%.*s': a row is a list of objects", (int)in->name_len, in->name); }
        uint64_t c = (uint64_t)x + 1;
        for (uint32_t k = 0; k < d->node[x].n; k++) { if (d->node[c].t != WJ_OBJ) { free(tabs); free(counts); return bld_fail(b, "column '%.*s': a row is a list of objects", (int)in->name_len, in->name); } c = d->node[c].end; }
        tabs[r] = x; counts[r] = d->node[x].n; nflat += counts[r];
    }
    uint8_t *present = (uint8_t *)bld_keep(b, w5_alloc(rows + 1));
    for (uint64_t r = 0; r < rows; r++) present[r] = tabs[r] >= 0;
    uint32_t i = add_at(b, at, W5T_TABLE, NULL, NULL, 0, NULL);
    valid_col(b, i, at->space, present, rows);
    uint32_t s = ends_col(b, i, at->space, counts, rows);
    /* the flat rows, and the column names: declared first, then as found */
    uint64_t *flat = (uint64_t *)w5_alloc(nflat * 8 + 8), m = 0;
    for (uint64_t r = 0; r < rows; r++) if (tabs[r] >= 0) { uint64_t c = (uint64_t)tabs[r] + 1; for (uint32_t k = 0; k < d->node[tabs[r]].n; k++) { flat[m++] = c; c = d->node[c].end; } }
    uint64_t *names = NULL; uint32_t nn = 0, capn = 0;
#define PUTNAME(nd_) do { const WJNode *q_ = &d->node[nd_]; int seen_ = 0; for (uint32_t j_ = 0; j_ < nn && !seen_; j_++) { const WJNode *o_ = &d->node[names[j_]]; seen_ = o_->v.s.b == q_->v.s.b && !memcmp(d->text + o_->v.s.a, d->text + q_->v.s.a, q_->v.s.b); } \
        if (!seen_) { if (nn == capn) { capn = capn * 2 + 16; names = (uint64_t *)w5_realloc(names, capn * 8); } names[nn++] = (nd_); } } while (0)
    if (decls >= 0) { uint64_t *k, *v; uint32_t mm = wj_items(d, (uint64_t)decls, &k, &v); for (uint32_t j = 0; j < mm; j++) PUTNAME(k[j]); free(k); free(v); }
    for (uint64_t j = 0; j < nflat; j++) { uint64_t *k, *v; uint32_t mm = wj_items(d, flat[j], &k, &v); for (uint32_t q = 0; q < mm; q++) PUTNAME(k[q]); free(k); free(v); }
#undef PUTNAME
    int64_t *vals = (int64_t *)w5_alloc(nflat * 8 + 8);
    int rc = 0;
    for (uint32_t c = 0; c < nn && !rc; c++) {
        const WJNode *nq = &d->node[names[c]];
        const uint8_t *np = d->text + nq->v.s.a;
        uint64_t nlen = nq->v.s.b;
        if (!nlen || memchr(np, 0, nlen) || nlen > 60000) { rc = bld_fail(b, "bad column name"); break; }
        for (uint64_t j = 0; j < nflat; j++) {
            uint64_t *k, *v;
            uint32_t mm = wj_items(d, flat[j], &k, &v);
            vals[j] = -1;
            for (uint32_t q = 0; q < mm; q++) if (d->node[k[q]].v.s.b == nlen && !memcmp(d->text + d->node[k[q]].v.s.a, np, nlen)) vals[j] = (int64_t)v[q];
            free(k); free(v);
        }
        int64_t decl = -1;
        if (decls >= 0) { uint64_t *k, *v; uint32_t mm = wj_items(d, (uint64_t)decls, &k, &v); for (uint32_t q = 0; q < mm; q++) if (d->node[k[q]].v.s.b == nlen && !memcmp(d->text + d->node[k[q]].v.s.a, np, nlen)) decl = (int64_t)v[q]; free(k); free(v); }
        At a2;
        a2.name = kid(b, i, (const char *)np, (uint32_t)nlen, &a2.nl); a2.parent = i; a2.space = s; a2.role = W5R_VALUES;
        int any = 0;
        for (uint64_t j = 0; j < nflat && !any; j++) any = !is_null(d, vals[j]);
        if (any) rc = column_nodes(b, &a2, d, decl, vals, nflat) < 0 ? -1 : 0;
        else {                                                         /* only nulls: a text column of nulls */
            W5In e;
            memset(&e, 0, sizeof e);
            e.kind = W5I_TEXT; e.name = a2.name; e.name_len = a2.nl; e.rows = nflat;
            uint8_t *v0 = (uint8_t *)bld_keep(b, w5_zalloc(nflat + 1));
            e.valid = nflat ? v0 : NULL;
            e.bytes = (const uint8_t *)""; e.ends = (uint64_t *)bld_keep(b, w5_zalloc(nflat * 8 + 8));
            rc = column_in(b, &e, &a2) < 0 ? -1 : 0;
        }
    }
    free(vals); free(names); free(flat); free(tabs); free(counts);
    return rc ? -1 : (int)i;
}

/* ---------------------------------------------------------------- clips: video and sound cut at the same moments */

static inline int clips(W5B *b, const W5In *in, uint32_t i, uint32_t space) {
    const W5Arr *v = &in->arr, *s = &in->audio;
    uint64_t n = in->rows;
    const uint8_t *valid = in->valid;
    if (v->ndim < 3 || v->ndim > 4 || s->ndim < 1 || s->ndim > 2 || v->ek == 'b' || s->ek == 'b') return 0;
    if (!v->shapes || !s->shapes) {                                   /* one shape for all: still clips */
    }
    uint32_t vs[8], ss[8];
    int any = 0;
    for (uint64_t r = 0; r < n; r++) {
        if (valid && !valid[r]) continue;
        const uint32_t *a = v->shapes ? v->shapes + r * v->ndim : v->shape, *c = s->shapes ? s->shapes + r * s->ndim : s->shape;
        for (uint32_t k = 0; k < v->ndim; k++) if (!a[k]) return 0;
        for (uint32_t k = 0; k < s->ndim; k++) if (!c[k]) return 0;
        if (!any) { memcpy(vs, a, v->ndim * 4); memcpy(ss, c, s->ndim * 4); any = 1; }
        else if (memcmp(vs + 1, a + 1, (v->ndim - 1) * 4) || memcmp(ss + 1, c + 1, (s->ndim - 1) * 4)) return 0;
    }
    if (!any) return 0;
    uint64_t frame = (uint64_t)v->ew;
    for (uint32_t k = 1; k < v->ndim; k++) frame *= vs[k];
    uint64_t g = (1u << 20) / (frame ? frame : 1);
    if (g > 32) g = 32;
    if (g <= 1) return 0;
    uint32_t tile[3] = {(uint32_t)g, vs[1], vs[2]};
    uint64_t *nunits = (uint64_t *)w5_zalloc(n * 8 + 8), sum = 0, most = 0, slen = 0;
    for (uint64_t r = 0; r < n; r++) {
        if (valid && !valid[r]) continue;
        const uint32_t *a = v->shapes ? v->shapes + r * v->ndim : v->shape, *c = s->shapes ? s->shapes + r * s->ndim : s->shape;
        nunits[r] = (a[0] + g - 1) / g;
        sum += nunits[r];
        uint64_t per = (c[0] + nunits[r] - 1) / nunits[r];
        if (per > most) most = per;
        slen += c[0];
    }
    uint64_t span = (most + 255) / 256 * 256;
    if (span >= 1u << 20 || (double)(sum * span) > 1.5 * (double)slen + 256.0 * (double)(valid ? 0 : 0) + 256.0 * (double)(n - 0)) {
        uint64_t present = 0;
        for (uint64_t r = 0; r < n; r++) present += !valid || valid[r];
        if (span >= 1u << 20 || (double)(sum * span) > 1.5 * (double)slen + 256.0 * (double)present) { free(nunits); return 0; }
    }
    uint32_t s2 = ends_col(b, i, space, nunits, n);
    uint32_t units[2];
    for (int k = 0; k < 2; k++) {
        const W5Arr *x = k ? s : v;
        uint32_t code = k ? 0xE3 : 0xE2, elem = number_code(x->ek, x->ew);
        char tt[160];
        uint32_t sp1[1] = {(uint32_t)span};
        tile_text(tt, sizeof tt, k ? sp1 : tile, k ? 1 : 3);
        Kw kw = {0}; kw.elem = elem; kw.has_elem = 1; kw.tail = text_of(b, tt, &kw.tail_len);
        uint32_t nl;
        const uint8_t *nm = k ? KID(b, i, "audio", &nl) : KID(b, i, "video", &nl);
        uint32_t c = bld_add(b, nm, nl, code, i, space, W5R_VALUES, NULL, NULL, 0, &kw);
        uint32_t nd = x->ndim;
        W5A sh = owned(b, n * nd, 4, 'u');
        for (uint64_t r = 0; r < n; r++) for (uint32_t j = 0; j < nd; j++) { uint32_t val = (!valid || valid[r]) ? (x->shapes ? x->shapes[r * nd + j] : x->shape[j]) : 0; memcpy(sh.p + (r * nd + j) * 4, &val, 4); }
        uint32_t d1[1] = {nd};
        nm = KID(b, c, "shape", &nl);
        bld_add(b, nm, nl, 0x52, c, space, W5R_SHAPE, &sh, d1, 1, NULL);
        /* units: tiles of frames, or stretches of `span` samples */
        uint64_t rest = (uint64_t)x->ew;
        const uint32_t *f = k ? ss : vs;
        uint32_t ud[8], nud = 0;
        if (k) { ud[nud++] = (uint32_t)span; for (uint32_t j = 1; j < nd; j++) { ud[nud++] = f[j]; rest *= f[j]; } }
        else { ud[nud++] = tile[0]; ud[nud++] = tile[1]; ud[nud++] = tile[2]; for (uint32_t j = 3; j < nd; j++) { ud[nud++] = f[j]; rest *= f[j]; } }
        uint64_t ub = rest * (k ? span : (uint64_t)tile[0] * tile[1] * tile[2]);
        W5A data = owned(b, sum * (ub / (uint64_t)x->ew), x->ew, x->ek);
        uint64_t o = 0, start = 0;
        for (uint64_t r = 0; r < n; r++) {
            const uint32_t *a = x->shapes ? x->shapes + r * nd : x->shape;
            uint64_t sz = (uint64_t)x->ew;
            for (uint32_t j = 0; j < nd; j++) sz *= a[j];
            if (valid && !valid[r]) { if (x->shapes) continue; start += sz; continue; }
            const uint8_t *p = (const uint8_t *)x->data + start;
            start += sz;
            uint8_t *t = NULL;
            uint32_t ct[1] = {(uint32_t)span};
            uint64_t m = cut(p, a, nd, k ? ct : tile, k ? 1 : 3, x->ew, &t);
            memcpy(data.p + o, t, m * ub);
            free(t);
            o += nunits[r] * ub;
        }
        nm = KID(b, c, "units", &nl);
        Kw ku = {0}; ku.elem = elem; ku.has_elem = 1;
        units[k] = bld_add(b, nm, nl, code, c, s2, W5R_UNITS, &data, ud, nud, &ku);
    }
    b->cols[units[0]].beside = (int32_t)units[1];
    free(nunits);
    return 1;
}

/* a whole number as an integer, else as Python writes a float */
static inline void number_text(double x, WJBuf *o) {
    if (x == trunc(x) && fabs(x) < 1e15) { char t[32]; int k = snprintf(t, sizeof t, "%.0f", x); wjb_put(o, t, (uint64_t)k); }
    else wj_float(x, o);
}

static inline int nested(W5B *b, const W5In *in, const At *at, int (*f)(W5B *, const W5In *, const At *, WJDoc *)) {
    if (b->depth == 64) return bld_fail(b, "column '%.*s': nested too deep", (int)in->name_len, in->name);
    WJDoc *d = &b->pool[b->depth++];
    wj_clear(d);
    int r = f(b, in, at, d);
    b->depth--;
    return r;
}
static inline int documents(W5B *b, const W5In *in, const At *at) { return nested(b, in, at, documents_in); }
static inline int table_col(W5B *b, const W5In *in, const At *at) { return nested(b, in, at, table_in); }

/* ---------------------------------------------------------------- one column of any type */

static int tree_col(W5B *b, const W5In *in, const At *at);                       /* utils/graphs/tree.c */
static int graph_col(W5B *b, const W5In *in, const At *at);                      /* utils/graphs/graph.c */
static int code_col(W5B *b, const W5In *in, const At *at);                       /* utils/graphs/code.c */
static int machine_col(W5B *b, const W5In *in, const At *at);                    /* utils/statemachine/statemachine.c */
static int struct_col(W5B *b, const W5In *in, const At *at);                     /* table/structs.c */
static int complex_col(W5B *b, const W5In *in, const At *at);
static int fraction_col(W5B *b, const W5In *in, const At *at);
static int bytes_col(W5B *b, const W5In *in, const At *at);
static int enum_col(W5B *b, const W5In *in, const At *at);
static inline int column_in(W5B *b, const W5In *in, const At *at) {
    uint64_t n = in->rows;
    const uint8_t *nm = in->name;
    uint32_t nl = in->name_len;
    switch (in->kind) {
    case W5I_NUMBERS: {
        if (count(b, at->space, n, nm, nl)) return -1;
        if ((in->nk != 'i' && in->nk != 'u' && in->nk != 'f' && in->nk != 'b') || (in->nk == 'f' && in->nw == 1)) return bld_fail(b, "column '%.*s': unsupported type", (int)nl, nm);
        W5A x = w5a(in->values, n, in->nw, in->nk == 'b' ? 'u' : in->nk);
        if (in->valid) {                                              /* the value under a null is 0 */
            W5A y = owned(b, n, in->nw, x.k);
            for (uint64_t r = 0; r < n; r++) if (in->valid[r]) memcpy(y.p + r * in->nw, x.p + r * in->nw, (size_t)in->nw);
            x = y;
        }
        if (in->nk == 'b') { W5A y = owned(b, n, 1, 'u'); for (uint64_t r = 0; r < n; r++) y.p[r] = x.p[r] != 0; x = y; }
        uint32_t i = add_at(b, at, number_code(in->nk, in->nw), &x, NULL, 0, NULL);
        valid_col(b, i, at->space, in->valid, n);
        return (int)i;
    }
    case W5I_DATETIME: {
        if (count(b, at->space, n, nm, nl)) return -1;
        static const char *u[] = {"Y", "M", "W", "D", "h", "m", "s", "ms", "us", "ns"};
        if (in->unit < 0 || in->unit > 9) return bld_fail(b, "column '%.*s': unsupported datetime unit", (int)nl, nm);
        int use_tree = n > 0 && !b->opt->safe;
        W5DateTime *dts = use_tree ? (W5DateTime *)w5_alloc(n * sizeof *dts) : NULL;
        uint8_t *vld = use_tree ? (uint8_t *)w5_alloc(n) : NULL;
        uint64_t nat = 0;
        for (uint64_t r = 0; r < n; r++) {
            int64_t val = ((const int64_t *)in->values)[r];
            if (val == INT64_MIN) { nat++; if (vld) vld[r] = 0; continue; }
            if (vld) vld[r] = 1;
            if (use_tree && w5_epoch_to_dt(val, in->unit, &dts[r])) use_tree = 0;
        }
        if (use_tree) {
            uint8_t *tbuf = NULL; uint64_t tlen = 0;
            uint32_t *ids = (uint32_t *)w5_alloc(n * 4);
            uint32_t U = 0; int has_nat = 0;
            char te[128] = "";
            int tree = !w5tt_build(dts, n, nat ? vld : NULL, in->unit, &tbuf, &tlen, ids, &U, &has_nat, te, sizeof te) && U < UINT32_MAX - 1;
            if (tree && n >= 1024) {                                 /* like any other codec: only where it is not larger */
                uint64_t flat = about_size(in->values, n * 8), delta = about_size_delta(in->values, n);
                tree = about_size(tbuf, tlen) + about_size(ids, n * 4) <= (flat < delta ? flat : delta);
            }
            if (tree) {
                char t[64];
                snprintf(t, sizeof t, "{\"datetime\": \"%s\", \"timetree\": 1}", u[in->unit]);
                Kw kw = {0}; kw.tail = text_of(b, t, &kw.tail_len);
                uint32_t i = add_at(b, at, 0x43, NULL, NULL, 0, &kw);
                b->cols[i].nulls = nat;
                uint64_t card = (uint64_t)U + (uint64_t)(has_nat ? 1 : 0);
                int iw = card <= 256 ? 1 : card <= 65536 ? 2 : 4;
                W5A ix = owned(b, n, iw, 'u');
                for (uint64_t r = 0; r < n; r++) w5a_set(ix, r, ids[r]);
                uint32_t inl, unl;
                const uint8_t *inm = KID(b, i, "index", &inl);
                add_data(b, inm, inl, (uint32_t)width_code(iw), i, at->space, W5R_INDEX, ix);
                uint32_t usp = space_of(b, at->space, tlen);
                uint8_t *tkeep = (uint8_t *)bld_keep(b, tbuf);
                W5A ux = w5a(tkeep, tlen, 1, 'u');
                const uint8_t *unm = KID(b, i, "unique", &unl);
                add_data(b, unm, unl, 0x50, i, usp, W5R_UNIQUE, ux);
                free(ids); free(dts); free(vld);
                return (int)i;
            }
            free(tbuf); free(ids);
        }
        free(dts); free(vld);
        char t[40];
        snprintf(t, sizeof t, "{\"datetime\": \"%s\"}", u[in->unit]);
        Kw kw = {0}; kw.tail = text_of(b, t, &kw.tail_len);
        W5A x = w5a(in->values, n, 8, 'i');
        uint32_t i = add_at(b, at, 0x43, &x, NULL, 0, &kw);
        b->cols[i].nulls = nat;
        return (int)i;
    }
    case W5I_TEXT:
    case W5I_URL:
    case W5I_EMAIL:
    case W5I_PHONE: {
        if (count(b, at->space, n, nm, nl)) return -1;
        Texts seen = {in, 0};
        w5_map(threads_for(b->opt->threads), (n + TEXT_PIECE - 1) / TEXT_PIECE, texts_check, &seen);
        for (uint64_t r = 0; seen.bad && r < n; r++) {
            uint64_t a = r ? in->ends[r - 1] : 0;
            if (in->ends[r] < a) return bld_fail(b, "column '%.*s': ends go back", (int)nl, nm);
            if ((!in->valid || in->valid[r]) && !wj_utf8(in->bytes + a, in->ends[r] - a)) return bld_fail(b, "column '%.*s': text is not UTF-8", (int)nl, nm);
        }
        const uint8_t form = in->kind == W5I_URL ? VCOL_T_URL : in->kind == W5I_EMAIL ? VCOL_T_EMAIL : in->kind == W5I_PHONE ? VCOL_T_PHONE : 0;      /* what the caller called it */
        int sk = b->opt->safe ? 0 : (in->kind == W5I_TEXT) ? sem_detect_kind(in->bytes, in->ends, n, in->valid) : in->kind;
        if (sk && n > 0) {
            uint8_t *blob = NULL; uint64_t blen = 0;
            uint32_t *ids = (uint32_t *)w5_alloc(n * 4);
            uint32_t U = 0; int has_nat = 0;
            int rc = -1;
            if (sk == W5I_URL) rc = sem_url_build(in->bytes, in->ends, n, in->valid, &blob, &blen, ids, &U, &has_nat);
            else if (sk == W5I_EMAIL) rc = sem_eml_build(in->bytes, in->ends, n, in->valid, &blob, &blen, ids, &U, &has_nat);
            else if (sk == W5I_PHONE) rc = sem_phn_build(in->bytes, in->ends, n, in->valid, &blob, &blen, ids, &U, &has_nat);
            int split = !rc && U < UINT32_MAX - 1;
            if (split && in->kind == W5I_TEXT && n >= 1024) split = about_size(blob, blen) + about_size(ids, n * 4) <= about_size_text(in->bytes, in->ends, n, in->valid);      /* found by itself, not asked for: only where it is not larger */
            if (split) {
                uint32_t i = add_at(b, at, W5T_TEXT, NULL, NULL, 0, NULL);
                valid_col(b, i, at->space, in->valid, n);
                uint64_t card = (uint64_t)U + (uint64_t)(has_nat ? 1 : 0);
                int iw = card <= 256 ? 1 : card <= 65536 ? 2 : 4;
                W5A ix = owned(b, n, iw, 'u');
                for (uint64_t r = 0; r < n; r++) w5a_set(ix, r, ids[r]);
                uint32_t inl, unl;
                const uint8_t *inm = KID(b, i, "index", &inl);
                add_data(b, inm, inl, (uint32_t)width_code(iw), i, at->space, W5R_INDEX, ix);
                uint32_t usp = space_of(b, at->space, blen);
                uint8_t *bkeep = (uint8_t *)bld_keep(b, blob);
                W5A ux = w5a(bkeep, blen, 1, 'u');
                const uint8_t *unm = KID(b, i, "unique", &unl);
                add_data(b, unm, unl, 0x50, i, usp, W5R_UNIQUE, ux);
                b->cols[i].form = form;
                free(ids);
                return (int)i;
            }
            free(blob); free(ids);
        }
        uint32_t i = add_at(b, at, W5T_TEXT, NULL, NULL, 0, NULL);
        b->cols[i].form = form;
        valid_col(b, i, at->space, in->valid, n);
        strings(b, i, at->space, in->bytes, in->ends, n, in->valid);
        return (int)i;
    }
    case W5I_CHAR: {
        uint32_t top = 0;
        for (uint64_t r = 0; r < n; r++) {
            uint32_t c = in->valid && !in->valid[r] ? 0 : in->codes[r];
            if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return bld_fail(b, "column '%.*s': a char is one character", (int)nl, nm);
            if (c > top) top = c;
        }
        int k = top <= 0x7F ? 0 : top <= 0xFFFF ? 1 : 2, w = k == 0 ? 1 : k == 1 ? 2 : 4;
        if (count(b, at->space, n, nm, nl)) return -1;
        W5A x = owned(b, n, w, 'u');
        for (uint64_t r = 0; r < n; r++) w5a_set(x, r, in->valid && !in->valid[r] ? 0 : in->codes[r]);
        uint32_t i = add_at(b, at, (uint32_t)(0x70 + k), &x, NULL, 0, NULL);
        valid_col(b, i, at->space, in->valid, n);
        return (int)i;
    }
    case W5I_DECIMAL: {
        if (in->places < 0 || in->places > 18) return bld_fail(b, "decimal places must be 0 to 18");
        if (count(b, at->space, n, nm, nl)) return -1;
        W5A x = w5a(in->values, n, 8, 'i');
        if (in->valid) {                                              /* what lay under a null stays out of the file */
            x = owned(b, n, 8, 'i');
            for (uint64_t r = 0; r < n; r++) if (in->valid[r]) memcpy(x.p + r * 8, (const uint8_t *)in->values + r * 8, 8);
        }
        Kw kw = {0}; kw.elem = 0x43; kw.has_elem = 1;
        uint32_t i = add_at(b, at, W5T_DECIMAL | (uint32_t)in->places, &x, NULL, 0, &kw);
        valid_col(b, i, at->space, in->valid, n);
        return (int)i;
    }
    case W5I_LABELS: {
        uint32_t m = in->nlevels;
        if (!m || m > 65536) return bld_fail(b, "a label column needs 1 to 65536 levels");
        uint64_t longest = 0;
        for (uint32_t j = 0; j < m; j++) {
            uint64_t a = j ? in->lends[j - 1] : 0, len = in->lends[j] - a;
            if (!wj_utf8(in->lbytes + a, len)) return bld_fail(b, "column '%.*s': a level is not UTF-8", (int)nl, nm);
            if (len > longest) longest = len;
            for (uint32_t q = 0; q < j; q++) { uint64_t qa = q ? in->lends[q - 1] : 0; if (in->lends[q] - qa == len && !memcmp(in->lbytes + qa, in->lbytes + a, len)) return bld_fail(b, "column '%.*s': duplicate level", (int)nl, nm); }
        }
        for (uint64_t r = 0; r < n; r++) if ((!in->valid || in->valid[r]) && in->codes[r] >= m) return bld_fail(b, "column '%.*s': a code is not one of the levels", (int)nl, nm);
        if (count(b, at->space, n, nm, nl)) return -1;
        int lw = m <= 256 ? 1 : 2, nlw = longest < 256 ? 1 : longest < 65536 ? 2 : 4;
        WJBuf t = {0};
        wjb_put(&t, "CLB4", 4);
        uint8_t hd[4] = {(uint8_t)lw, (uint8_t)nlw, 0, 0};
        wjb_put(&t, hd, 4);
        for (uint32_t j = 0; j < m; j++) { uint64_t a = j ? in->lends[j - 1] : 0, len = in->lends[j] - a; wjb_put(&t, &j, (uint64_t)lw); wjb_put(&t, &len, (uint64_t)nlw); wjb_put(&t, in->lbytes + a, len); }
        wjb_put(&t, "clb4", 4);
        W5A x = owned(b, n, lw, 'u');
        for (uint64_t r = 0; r < n; r++) w5a_set(x, r, in->valid && !in->valid[r] ? 0 : in->codes[r]);
        Kw kw = {0}; kw.elem = lw == 1 ? 0x50 : 0x51; kw.has_elem = 1; kw.tail = (const uint8_t *)bld_keep(b, t.p); kw.tail_len = (uint32_t)t.n;
        uint32_t i = add_at(b, at, in->ordered ? 0xE9 : 0xE8, &x, NULL, 0, &kw);
        valid_col(b, i, at->space, in->valid, n);
        return (int)i;
    }
    case W5I_DOCS:
        if (count(b, at->space, n, nm, nl)) return -1;
        return documents(b, in, at);
    case W5I_TABLE:
        if (count(b, at->space, n, nm, nl)) return -1;
        return table_col(b, in, at);
    case W5I_TREE: case W5I_GRAPH: case W5I_MACHINE: case W5I_CODE:
        if (count(b, at->space, n, nm, nl)) return -1;
        if (b->depth == 64) return bld_fail(b, "column '%.*s': nested too deep", (int)(nl > 200 ? 200 : nl), nm);
        b->depth++;
        { int i = in->kind == W5I_TREE ? tree_col(b, in, at) : in->kind == W5I_GRAPH ? graph_col(b, in, at) : in->kind == W5I_MACHINE ? machine_col(b, in, at) : code_col(b, in, at); b->depth--; return i; }
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION:
        if (count(b, at->space, n, nm, nl)) return -1;
        if (b->depth == 64) return bld_fail(b, "column '%.*s': nested too deep", (int)(nl > 200 ? 200 : nl), nm);
        b->depth++;
        { int i = in->kind == W5I_STRUCT ? struct_col(b, in, at) : in->kind == W5I_COMPLEX ? complex_col(b, in, at) : fraction_col(b, in, at); b->depth--; return i; }
    case W5I_BYTES:
        return count(b, at->space, n, nm, nl) ? -1 : bytes_col(b, in, at);
    case W5I_ENUM:
        return count(b, at->space, n, nm, nl) ? -1 : enum_col(b, in, at);
    case W5I_ARRAY:
        return array_col(b, at, in, &in->arr, n, in->valid);
    case W5I_FILES: {
        const int whole = in->arr.code == W5T_VCOL;
        if (in->arr.code != 0xE1 && in->arr.code != 0xE2 && in->arr.code != 0xE3 && !whole) return bld_fail(b, "column '%.*s': files are images, videos, sound or Vcol files", (int)nl, nm);
        uint64_t large = 0;                                            /* bytes of files from 1 MiB on: they are compressed already, and are opened where they stand */
        for (uint64_t r = 0; whole && r < n; r++) {
            const uint64_t a = r ? in->ends[r - 1] : 0, len = in->ends[r] - a; char why[400] = "";
            if (in->valid && !in->valid[r]) continue;
            if (nested_right(in->bytes + a, len, why, sizeof why)) return bld_fail(b, "column '%.*s', row %llu: %s", (int)nl, nm, (unsigned long long)r, why);
            if (len >= 1u << 20) large += len;
        }
        if (count(b, at->space, n, nm, nl)) return -1;
        uint32_t i = add_at(b, at, (uint32_t)in->arr.code, NULL, NULL, 0, NULL);
        valid_col(b, i, at->space, in->valid, n);
        if (b->opt->safe) { strings(b, i, at->space, in->bytes, in->ends, n, in->valid); return (int)i; }
        const uint32_t was = b->ncols;
        if (b->plain || whole || !jpeg_files(b, i, at->space, in, n)) strings(b, i, at->space, in->bytes, in->ends, n, in->valid);
        if (whole && n && large > in->ends[n - 1] / 2) for (uint32_t j = was; j < b->ncols; j++) if (b->cols[j].role == W5R_UNITS || b->cols[j].role == W5R_UNIQUE) b->cols[j].plain = 1;
        W5A f = owned(b, n, 1, 'u');
        for (uint64_t r = 0; r < n; r++) { uint64_t a = r ? in->ends[r - 1] : 0; f.p[r] = in->valid && !in->valid[r] ? 0 : whole ? hdr_use(in->bytes + a, in->ends[r] - a, NULL) : w5_format_of(in->bytes + a, in->ends[r] - a); }
        uint32_t fl;
        const uint8_t *fnm = KID(b, i, "format", &fl);
        add_data(b, fnm, fl, 0x50, i, at->space, W5R_FORMAT, f);
        return (int)i;
    }
    case W5I_CLIPS: {
        if (count(b, at->space, n, nm, nl)) return -1;
        char t[160];
        WJBuf tx = {0};
        wjb_put(&tx, "{\"fps\": ", 8);
        if (in->has_fps) number_text(in->fps, &tx); else wjb_put(&tx, "null", 4);
        wjb_put(&tx, ", \"sample_rate\": ", 17);
        if (in->has_rate) number_text(in->sample_rate, &tx); else wjb_put(&tx, "null", 4);
        wjb_put(&tx, "}", 1);
        (void)t;
        Kw kw = {0}; kw.tail = (const uint8_t *)bld_keep(b, tx.p); kw.tail_len = (uint32_t)tx.n;
        uint32_t i = add_at(b, at, W5T_AV, NULL, NULL, 0, &kw);
        valid_col(b, i, at->space, in->valid, n);
        if (clips(b, in, i, at->space)) return (int)i;
        W5In v = *in, s = *in;
        v.kind = W5I_ARRAY; v.arr.code = 0xE2; s.kind = W5I_ARRAY; s.arr = in->audio; s.arr.code = 0xE3;
        At av, aa;
        av.name = KID(b, i, "video", &av.nl); av.parent = i; av.space = at->space; av.role = W5R_VALUES;
        aa.name = KID(b, i, "audio", &aa.nl); aa.parent = i; aa.space = at->space; aa.role = W5R_VALUES;
        v.name = av.name; v.name_len = av.nl; s.name = aa.name; s.name_len = aa.nl;
        if (column_in(b, &v, &av) < 0 || column_in(b, &s, &aa) < 0) return -1;
        return (int)i;
    }
    }
    return bld_fail(b, "unknown column kind");
}

/* ---------------------------------------------------------------- the table */

static W5B *w5b_new(const W5Opt *o, const uint8_t *seed, char *err, size_t errlen) {
    W5B *b = (W5B *)w5_zalloc(sizeof *b);
    b->opt = o; b->err = err; b->errlen = errlen;
    if (err && errlen) err[0] = 0;
    if (seed) { memcpy(b->seed, seed, 16); b->has_seed = 1; }
    wj_init(&b->doc);
    for (int k = 0; k < 64; k++) wj_init(&b->pool[k]);
    return b;
}
/* one more table behind those that are there, with a row space of its own. Its columns have the numbers from w5b_number(b, *from) on */
static int w5b_table(W5B *b, const W5In *in, uint32_t n, int collection, uint32_t max_shred_cols, uint32_t *from) {
    const uint32_t first = b->ncols;
    b->in = in; b->nin = n; b->max_shred_cols = max_shred_cols; b->has_rows = 0;
    b->root = space_of(b, W5_NONE, 0);
    *from = b->nnumber;
    b->number = (uint32_t *)w5_realloc(b->number, (b->nnumber + n + 1ull) * 4);
    if (!n) return bld_fail(b, "empty table");
    W5Map names; w5map_init(&names);
    for (uint32_t k = 0; k < n; k++) {
        const W5In *c = &in[k];
        if (!c->name_len || memchr(c->name, 0, c->name_len) || c->name_len > 60000 || !wj_utf8(c->name, c->name_len)) { w5map_free(&names); return bld_fail(b, "bad column name"); }
        int added = 1;
        if (n >= W5_MANY_NAMES) w5map_put(&names, c->name, c->name_len, &added);
        else for (uint32_t j = 0; j < k && added; j++) added = in[j].name_len != c->name_len || memcmp(in[j].name, c->name, c->name_len);
        if (!added) { w5map_free(&names); return bld_fail(b, "column '%.*s' is given twice", (int)c->name_len, c->name); }
        At at = {c->name, c->name_len, W5_NONE, b->root, W5R_VALUES};
        const uint32_t was = b->ncols;
        b->plain = c->plain || (c->kind == W5I_FILES && c->name_len > 9 && !memcmp(c->name, "vcol.old.", 9));      /* differences of old values, also those of older files */
        int i = column_in(b, c, &at);
        if (b->plain) for (uint32_t j = was; j < b->ncols; j++) b->cols[j].plain = b->cols[j].role != W5R_FORMAT && b->cols[j].role != W5R_VALID;      /* these two undo nothing */
        b->plain = 0;
        if (i >= 0 && v9_step(0, 0)) i = bld_fail(b, "stopped");
        if (i < 0) { w5map_free(&names); return -1; }
        b->number[b->nnumber++] = (uint32_t)i;
    }
    w5map_free(&names);
    int docs = 0;
    for (uint32_t k = first; k < b->ncols; k++) docs |= (b->cols[k].dtype == W5T_JSON || b->cols[k].dtype == W5T_YAML) && b->cols[k].role == W5R_VALUES;
    b->content = docs ? (!collection ? 1 : n == 2 ? 2 : 3) : 0;
    return 0;
}
W5B *w5b_build(const W5In *in, uint32_t n, const W5Opt *o, const uint8_t *seed, int collection, char *err, size_t errlen) {
    W5B *b = w5b_new(o, seed, err, errlen);
    uint32_t from;
    if (w5b_table(b, in, n, collection, 0, &from)) { w5b_free(b); return NULL; }
    return b;
}
W5Col *w5b_cols(W5B *b, uint32_t *n) { *n = b->ncols; return b->cols; }
W5Space *w5b_spaces(W5B *b, uint32_t *n) { *n = b->nspaces; return b->spaces; }
uint64_t w5b_rows(W5B *b) { return b->spaces[b->root].rows; }
int w5b_content(W5B *b) { return b->content; }
uint32_t w5b_number(W5B *b, uint32_t i) { return b->number[i]; }
uint32_t w5b_add_u8(W5B *b, const char *name, uint32_t nl, uint32_t dtype, uint8_t role, W5A data) {
    uint8_t *nm = (uint8_t *)bld_keep(b, w5_alloc(nl + 1));
    memcpy(nm, name, nl);
    return add_data(b, nm, nl, dtype, W5_NONE, b->root, role, data);
}
void w5b_free(W5B *b) {
    if (!b) return;
    w5b_keep_free(&b->bld_keep);
    for (uint32_t k = 0; k < b->ndoc_exts; k++) free(b->doc_exts[k].data);
    free(b->doc_exts);
    free(b->cols); free(b->spaces); free(b->number);
    wj_free(&b->doc);
    for (int k = 0; k < 64; k++) wj_free(&b->pool[k]);
    free(b);
}

/* ---------------------------------------------------------------- dates in text: YYYY[-MM[-DD[THH[:MM[:SS[.fff]]]]]] */

static inline int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
int64_t w5_parse_datetime(const uint8_t *s, uint64_t n, int unit, int *ok) {
    *ok = 0;
    if (n == 3 && !memcmp(s, "NaT", 3)) { *ok = 1; return INT64_MIN; }
    uint64_t i = 0;
    int neg = 0;
    if (i < n && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
    int64_t f[7] = {0, 1, 1, 0, 0, 0, 0};
    int parts = 0, fd = 0;
    static const char sep[] = "--T::.";
    for (int k = 0; k < 7; k++) {
        if (k) { if (i >= n) break; char c = (char)s[i]; if (!(c == sep[k - 1] || (k == 3 && c == ' '))) return 0; i++; }
        uint64_t st = i;
        int64_t v = 0;
        while (i < n && s[i] >= '0' && s[i] <= '9' && i - st < 18) v = v * 10 + (s[i++] - '0');
        if (i == st) return 0;
        if (k == 6) { fd = (int)(i - st); }
        f[k] = v;
        parts = k + 1;
    }
    if (i != n) return 0;
    if (neg) f[0] = -f[0];
    if (f[1] < 1 || f[1] > 12 || f[2] < 1 || f[2] > 31 || f[3] > 23 || f[4] > 59 || f[5] > 60) return 0;
    static const uint8_t most[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (f[2] > most[f[1] - 1] || (f[1] == 2 && f[2] == 29 && (f[0] % 4 || (!(f[0] % 100) && f[0] % 400)))) return 0;      /* a day the month does not have */
    int64_t days = days_from_civil(f[0], (unsigned)f[1], (unsigned)f[2]);
    __int128 ns = ((__int128)days * 86400 + f[3] * 3600 + f[4] * 60 + f[5]) * 1000000000;
    if (parts == 7) { int64_t frac = f[6]; for (int k = fd; k < 9; k++) frac *= 10; for (int k = 9; k < fd; k++) frac /= 10; ns += frac; }
    int64_t v;
    switch (unit) {
    case 0: v = f[0] - 1970; break;
    case 1: v = (f[0] - 1970) * 12 + f[1] - 1; break;
    case 2: v = (days >= 0 ? days : days - 6) / 7; break;
    case 3: v = days; break;
    default: {
        static const int64_t per[] = {0, 0, 0, 0, 3600000000000LL, 60000000000LL, 1000000000LL, 1000000LL, 1000LL, 1LL};
        __int128 q = ns / per[unit];
        if (ns % per[unit] < 0) q--;
        v = (int64_t)q;
    }
    }
    *ok = 1;
    return v;
}

/* ---------------------------------------------------------------- sorting by a column */

typedef struct { const W5In *c; } Ord;
static inline int text_cmp(const W5In *c, uint64_t a, uint64_t b) {
    uint64_t sa = a ? c->ends[a - 1] : 0, sb = b ? c->ends[b - 1] : 0, la = c->ends[a] - sa, lb = c->ends[b] - sb;
    int r = memcmp(c->bytes + sa, c->bytes + sb, la < lb ? la : lb);         /* UTF-8 bytes sort as code points */
    return r ? r : (la > lb) - (la < lb);
}
/* numbers as np.ma.argsort(kind="stable") sorts them: a masked value counts as the largest value of its type, NaN after everything */
static inline int num_cmp(const W5In *c, uint64_t a, uint64_t b) {
    W5A x = w5a(c->values, c->rows, c->nw, c->nk == 'b' ? 'u' : c->nk);
    int ma = c->valid && !c->valid[a], mb = c->valid && !c->valid[b];
    if (c->nk == 'f') {
        double u = ma ? INFINITY : w5a_f(x, a), v = mb ? INFINITY : w5a_f(x, b);
        int un = isnan(u) != 0, vn = isnan(v) != 0;      /* it is -1 on Windows (MinGW) */
        return un != vn ? un - vn : (u > v) - (u < v);
    }
    if (c->nk == 'i') {
        int64_t top = c->nw == 8 ? INT64_MAX : (int64_t)((1ull << (8 * c->nw - 1)) - 1);
        int64_t u = ma ? top : w5a_i(x, a), v = mb ? top : w5a_i(x, b);
        return (u > v) - (u < v);
    }
    uint64_t top = c->nk == 'b' ? 1 : c->nw == 8 ? UINT64_MAX : (1ull << (8 * c->nw)) - 1;
    uint64_t u = ma ? top : (c->nk == 'b' ? w5a_u(x, a) != 0 : w5a_u(x, a)), v = mb ? top : (c->nk == 'b' ? w5a_u(x, b) != 0 : w5a_u(x, b));
    return (u > v) - (u < v);
}
static int part_cmp(const W5In *c, uint64_t a, uint64_t b);
static inline int ord_cmp(const void *x, const void *y, void *p) {
    uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y;
    const int r = part_cmp(((const Ord *)p)->c, a, b);
    return r ? r : (a > b) - (a < b);                                 /* stable */
}
static int part_cmp(const W5In *c, uint64_t a, uint64_t b) {
    int r = 0;
    if (c->kind == W5I_STRUCT || c->kind == W5I_FRACTION) {              /* nulls last; then field by field; fractions by their value, exactly */
        const int na = c->valid && !c->valid[a], nb = c->valid && !c->valid[b];
        if (na || nb) return na - nb;
        if (c->kind == W5I_STRUCT) { for (uint32_t k = 0; k < c->nfield && !r; k++) r = part_cmp(&c->field[k], a, b); return r; }
        const W5In *f = c->field;
        const int w = f[1].nw;
#define PART(k, i) w5a_u(w5a(f[k].values, c->rows, (k) ? w : 1, 'u'), i)
        const uint64_t xn = PART(1, a), xd = PART(2, a), yn = PART(1, b), yd = PART(2, b);
        const int xs = xn && PART(0, a), ys = yn && PART(0, b);
#undef PART
        const unsigned __int128 u = (unsigned __int128)xn * yd, v = (unsigned __int128)yn * xd;
        if (xs != ys) return ys - xs;
        r = (u > v) - (u < v);
        return xs ? -r : r;
    }
    if (c->kind == W5I_NUMBERS) r = num_cmp(c, a, b);
    else if (c->kind == W5I_DATETIME || c->kind == W5I_DECIMAL) {           /* NaT last; a decimal sorts by its value even under a null */
        int64_t u = ((const int64_t *)c->values)[a], v = ((const int64_t *)c->values)[b];
        int na = c->kind == W5I_DATETIME && u == INT64_MIN, nb = c->kind == W5I_DATETIME && v == INT64_MIN;
        r = na != nb ? na - nb : (u > v) - (u < v);
    } else {
        int na = c->valid && !c->valid[a], nb = c->valid && !c->valid[b];
        if (na != nb) return na - nb;
        if (!na) {
            if (c->kind == W5I_BYTES && c->nw) r = memcmp((const uint8_t *)c->values + a * (uint64_t)c->nw, (const uint8_t *)c->values + b * (uint64_t)c->nw, (size_t)c->nw);
            else if (c->ends) r = text_cmp(c, a, b);
            else if (c->kind == W5I_ENUM && c->numbers) r = (c->numbers[c->codes[a]] > c->numbers[c->codes[b]]) - (c->numbers[c->codes[a]] < c->numbers[c->codes[b]]);
            else r = (c->codes[a] > c->codes[b]) - (c->codes[a] < c->codes[b]);
        }
    }
    return r;
}
static int can_order(const W5In *c) {
    if (c->kind == W5I_STRUCT) { for (uint32_t k = 0; k < c->nfield; k++) if (!can_order(&c->field[k])) return 0; return 1; }
    return c->kind == W5I_NUMBERS || c->kind == W5I_DATETIME || c->kind == W5I_TEXT || c->kind == W5I_URL || c->kind == W5I_EMAIL || c->kind == W5I_PHONE || c->kind == W5I_CHAR || c->kind == W5I_DECIMAL || c->kind == W5I_LABELS
        || c->kind == W5I_BYTES || c->kind == W5I_ENUM || c->kind == W5I_FRACTION;
}
uint64_t *w5b_order(const W5In *c, char *err, size_t errlen) {
    if (!can_order(c)) { snprintf(err, errlen, "cluster_by needs a column of single values, or a struct of them"); return NULL; }
    uint64_t *o = (uint64_t *)w5_alloc(c->rows * 8 + 8);
    for (uint64_t k = 0; k < c->rows; k++) o[k] = k;
    Ord p = {c};
    v9_qsort_r(o, c->rows, 8, ord_cmp, &p);
    return o;
}
static inline void *kept(W5Keep *k, void *p) { if (k->n == k->cap) { k->cap = k->cap * 2 + 16; k->p = (void **)w5_realloc(k->p, k->cap * sizeof *k->p); } k->p[k->n++] = p; return p; }
static inline const void *perm_fixed(W5Keep *k, const void *v, uint64_t n, uint64_t w, const uint64_t *o) {
    if (!v) return NULL;
    uint8_t *q = (uint8_t *)kept(k, w5_alloc(n * w + 1));
    for (uint64_t r = 0; r < n; r++) memcpy(q + r * w, (const uint8_t *)v + o[r] * w, w);
    return q;
}
static inline void perm_var(W5Keep *k, const uint8_t *bytes, const uint64_t *ends, uint64_t all, uint64_t n, uint64_t unit, const uint64_t *o, const uint8_t **ob, const uint64_t **oe) {
    uint64_t total = 0;                                                  /* not ends[all - 1]: a row may be picked more than once */
    (void)all;
    for (uint64_t r = 0; r < n; r++) total += ends[o[r]] - (o[r] ? ends[o[r] - 1] : 0);
    uint8_t *q = (uint8_t *)kept(k, w5_alloc(total * unit + 1));
    uint64_t *e = (uint64_t *)kept(k, w5_alloc(n * 8 + 8)), at = 0;
    for (uint64_t r = 0; r < n; r++) { uint64_t a = o[r] ? ends[o[r] - 1] : 0, len = ends[o[r]] - a; memcpy(q + at * unit, bytes + a * unit, len * unit); at += len; e[r] = at; }
    *ob = q; *oe = e;
}
static inline void perm_arr(W5Keep *k, W5Arr *a, uint64_t n, uint64_t picked, const uint8_t *valid, const uint64_t *o) {
    uint64_t *start = (uint64_t *)w5_alloc((n + 1) * 8), s = 0, item = 1;
    if (!a->shapes) for (uint32_t j = 0; j < a->ndim; j++) item *= a->shape[j];
    for (uint64_t r = 0; r < n; r++) {
        start[r] = s;
        if (a->shapes) { if (!valid || valid[r]) { uint64_t m = 1; for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[r * a->ndim + j]; s += m * (uint64_t)a->ew; } }
        else s += item * (uint64_t)a->ew;
    }
    start[n] = s;
    s = 0;
    for (uint64_t r = 0; r < picked; r++) s += start[o[r] + 1] - start[o[r]];
    uint8_t *q = (uint8_t *)kept(k, w5_alloc(s + 1));
    uint64_t at = 0;
    for (uint64_t r = 0; r < picked; r++) {
        uint64_t m = item * (uint64_t)a->ew;
        if (a->shapes) { m = 1; for (uint32_t j = 0; j < a->ndim; j++) m *= a->shapes[o[r] * a->ndim + j]; m *= (uint64_t)a->ew; if (valid && !valid[o[r]]) m = 0; }
        memcpy(q + at, (const uint8_t *)a->data + start[o[r]], m);
        at += m;
    }
    free(start);
    a->data = q;
    if (a->shapes) a->shapes = (const uint32_t *)perm_fixed(k, a->shapes, picked, a->ndim * 4ull, o);
}
/* rows o[0 .. n) of a column, none of them twice */
static int tree_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen);       /* utils/graphs/tree.c */
static int code_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen);
static int machine_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen);
static int graph_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen);
static int struct_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen);     /* table/structs.c */
static int in_pick(const W5In *c, const uint64_t *o, uint64_t n, W5In *out, W5Keep *k, char *err, size_t errlen) {
    *out = *c;
    out->rows = n;
    out->valid = (const uint8_t *)perm_fixed(k, c->valid, n, 1, o);
    if (c->text) perm_var(k, c->text, c->text_ends, c->rows, n, 1, o, &out->text, &out->text_ends);
    switch (c->kind) {
    case W5I_NUMBERS: out->values = perm_fixed(k, c->values, n, (uint64_t)c->nw, o); break;
    case W5I_DATETIME: case W5I_DECIMAL: out->values = perm_fixed(k, c->values, n, 8, o); break;
    case W5I_STRUCT: case W5I_COMPLEX: case W5I_FRACTION: return struct_pick(c, o, n, out, k, err, errlen);
    case W5I_BYTES:
        if (c->nw) out->values = perm_fixed(k, c->values, n, (uint64_t)c->nw, o);
        else perm_var(k, c->bytes, c->ends, c->rows, n, 1, o, &out->bytes, &out->ends);
        break;
    case W5I_CHAR: case W5I_LABELS: case W5I_ENUM: out->codes = (const uint32_t *)perm_fixed(k, c->codes, n, 4, o); break;
    case W5I_TEXT: case W5I_URL: case W5I_EMAIL: case W5I_PHONE: case W5I_DOCS: case W5I_TABLE: case W5I_FILES: perm_var(k, c->bytes, c->ends, c->rows, n, 1, o, &out->bytes, &out->ends); break;
    case W5I_ARRAY: perm_arr(k, &out->arr, c->rows, n, c->valid, o); break;
    case W5I_CLIPS: perm_arr(k, &out->arr, c->rows, n, c->valid, o); perm_arr(k, &out->audio, c->rows, n, c->valid, o); break;
    case W5I_TREE: return tree_pick(c, o, n, out, k, err, errlen);
    case W5I_GRAPH: return graph_pick(c, o, n, out, k, err, errlen);
    case W5I_MACHINE: return machine_pick(c, o, n, out, k, err, errlen);
    case W5I_CODE: return code_pick(c, o, n, out, k, err, errlen);
    default: snprintf(err, errlen, "cannot reorder this column"); return -1;
    }
    return 0;
}
int w5b_permute(const W5In *c, const uint64_t *o, W5In *out, W5Keep *k, char *err, size_t errlen) { return in_pick(c, o, c->rows, out, k, err, errlen); }
#undef FEW
#undef SMALL
#undef KID
#undef STARTS
#undef PUTNAME
