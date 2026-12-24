/* codec/words.c: vocabularies learned from texts. Part of vcol.c, which includes it. */

/* Vocabularies: see v5words.h.
 * Learning goes from characters upwards, in rounds: count all pairs of neighbours, rank them by the bits that one entry for both saves over all uses, uses x log2(p(ab) / (p(a) p(b))),
 * minus what the entry itself costs in the file, and merge the best ones that do not touch each other. Then the texts are split again in the cheapest way, and entries that no longer
 * pay are dropped. Last, the entries get classes, so that the class of an entry tells which classes come next: p(entry | entry before) = p(class | class before) x p(entry | class).
 * Every step runs in several threads and gives the same result for any number of them. */

#define NONE 0xFFFFFFFFu
#define FULL (1ull << 32)                                                     /* states are 2^32 to 2^64 */
#define LONGEST 65535u
#define SLOTS (1u << 20)
static inline uint32_t g16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t g32(const uint8_t *p) { return g16(p) | g16(p + 2) << 16; }
static inline uint64_t g64(const uint8_t *p) { return g32(p) | (uint64_t)g32(p + 4) << 32; }
static inline void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void p32(uint8_t *p, uint32_t v) { p16(p, v & 65535); p16(p + 2, v >> 16); }

/* ------------------------------------------------------------------------------------------------ chances */

#define CODES 64
static inline uint64_t spread64(uint64_t k) { k *= 0x9E3779B97F4A7C15ull; return k ^ k >> 32; }
static inline uint32_t weight(unsigned q) { return q < 4 ? q : (4 + (q & 3)) << ((q >> 2) - 1); }       /* 0 1 2 3 4 5 6 7 8 10 12 14 16 20 ... 114688: steps of 12 to 25 % */
/* weights of n symbols -> whole frequencies, each at least 1, that sum to 2^bits; what rounding leaves goes to the first of the largest. -1: no room or a bad code */
static inline int shares(const uint8_t *code, uint32_t n, unsigned bits, uint32_t *f) {
    uint64_t sum = 0; uint32_t top = 0, left = 1u << bits;
    if (!n || n > left) return -1;
    for (uint32_t k = 0; k < n; k++) { if (code[k] >= CODES) return -1; sum += weight(code[k]); if (code[k] > code[top]) top = k; }
    uint64_t room = left - n;
    for (uint32_t k = 0; k < n; k++) { f[k] = 1 + (sum ? (uint32_t)(weight(code[k]) * room / sum) : 0); left -= f[k]; }
    f[top] += left;
    return 0;
}
int v5w_shares(const uint8_t *code, uint32_t n, unsigned bits, uint32_t *f) { return shares(code, n, bits, f); }

/* ------------------------------------------------------------------------------------------------ decoders */

/* model: entries n u32, classes K u8 (1..128), precision of the classes u8 (7..14), 2 zero bytes; precision of every class u8 x K (0..16); entries of every class u32 x K;
 * weights of class b after class a u8 x K x K; weights of the entries u8 x n; lengths u16 x n; the texts. Entries are in the order of their classes */
int v5w_open(const uint8_t *m, uint64_t len, V5Words *w) {
    memset(w, 0, sizeof *w);
    if (len < 8) return -1;
    uint32_t n = g32(m), K = m[4], cb = m[5], slots = 0, *f = NULL; uint64_t at = 0, head = 8 + 5ull * K + (uint64_t)K * K;
    if (!K || K > 128 || cb < 7 || cb > 14 || m[6] || m[7] || n < K || n > 65536 || len < head + 3ull * n) return -1;
    const uint8_t *bits = m + 8, *many = bits + K, *row = many + 4ull * K, *code = m + head;
    w->count = n; w->classes = K; w->bits = cb; w->len = code + n; w->text = w->len + 2ull * n;
    uint64_t room = len - head - 3ull * n;
    for (uint32_t c = 0; c < K; c++) if (bits[c] > 16 || (slots += 1u << bits[c]) > SLOTS) return -1;
    w->at = (uint32_t *)malloc(4ull * n + 4); w->near = (uint8_t *)calloc(n, 16); w->slot = (V5Slot *)malloc(sizeof(V5Slot) * slots); f = (uint32_t *)malloc(4ull * (n > K ? n : K));
    w->freq = (uint32_t *)malloc(4ull * n); w->cum = (uint32_t *)malloc(4ull * n); w->of = (uint8_t *)malloc(n); w->next = (uint8_t *)malloc((uint64_t)K << cb); w->row = (uint32_t *)malloc(4ull * K * K);
    if (!w->at || !w->near || !w->slot || !f || !w->freq || !w->cum || !w->of || !w->next || !w->row) goto bad;
    for (uint32_t c = 0, e = 0, s = 0; c < K; c++) {
        uint32_t q = g32(many + 4 * c), sum = 0;
        if (!q || q > n - e || (c + 1 == K && q != n - e) || shares(code + e, q, bits[c], w->freq + e)) goto bad;
        w->in[c] = (V5Class){s, bits[c]};
        for (uint32_t k = e; k < e + q; k++) {
            w->of[k] = (uint8_t)c; w->cum[k] = sum;
            for (uint32_t j = 0; j < w->freq[k]; j++) w->slot[s + sum + j] = (V5Slot){(uint16_t)k, (uint16_t)(w->freq[k] - 1), (uint16_t)j};
            sum += w->freq[k];
        }
        e += q; s += sum; sum = 0;
        if (shares(row + (uint64_t)K * c, K, cb, f)) goto bad;
        for (uint32_t k = 0; k < K; k++) { w->row[K * c + k] = f[k] | sum << 16; memset(w->next + ((uint64_t)c << cb) + sum, (int)k, f[k]); sum += f[k]; }
    }
    for (uint32_t k = 0; k < n; k++) {
        uint32_t l = g16(w->len + 2 * k);
        if (!l || l > room - at) goto bad;
        w->at[k] = (uint32_t)at; memcpy(w->near + 16ull * k, w->text + at, l < 16 ? l : 16);
        at += l;
    }
    if (at != room || room > 0xFFFFFFFFu) goto bad;
    free(f);
    return 0;
bad:
    free(f); v5w_close(w);
    return -1;
}
void v5w_close(V5Words *w) { free(w->at); free(w->near); free(w->slot); free(w->freq); free(w->cum); free(w->of); free(w->next); free(w->row); memset(w, 0, sizeof *w); }

/* Four states, each with a quarter of the entries (the last one also has the rest), in turn. An entry is two steps: its class, with the chances after the class before (class 0 at the
 * start of a quarter), then the entry within its class; both together take at most 30 bits, so one look at the next word is enough. No state waits for another one: a processor works on
 * all four at once. */
int v5w_symbols(const V5Words *w, const uint8_t *p, uint64_t len, uint8_t *out, uint64_t n) {
    if (len < 32 || len % 4) return -1;
    const uint8_t *e = p + len; uint32_t cb = w->bits, mask = (1u << cb) - 1, K = w->classes; const V5Slot *slot = w->slot; const uint8_t *next = w->next; const uint32_t *row = w->row; const V5Class *in = w->in;
    uint64_t x0 = g64(p), x1 = g64(p + 8), x2 = g64(p + 16), x3 = g64(p + 24), q = n / 4, i = 0; uint32_t c0 = 0, c1 = 0, c2 = 0, c3 = 0;
    if (x0 < FULL || x1 < FULL || x2 < FULL || x3 < FULL) return -1;
    p += 32;
    uint8_t *o0 = out, *o1 = out + 2 * q, *o2 = out + 4 * q, *o3 = out + 6 * q;
#define STEP(x, c, o, MORE) { \
        uint32_t s_ = (uint32_t)x & mask, a_ = next[(c << cb) + s_], r_ = row[c * K + a_]; \
        uint64_t v_ = (r_ & 65535) * (x >> cb) + s_ - (r_ >> 16); V5Slot t_ = slot[in[a_].at + ((uint32_t)v_ & ((1u << in[a_].bits) - 1))]; \
        v_ = (t_.less + 1ull) * (v_ >> in[a_].bits) + t_.into; MORE \
        x = v_; c = a_; p16(o + 2 * i, t_.id); }
#define FAST { uint64_t f_ = v_ << 32 | g32(p); uint32_t few_ = v_ < FULL; v_ = few_ ? f_ : v_; p += 4 * few_; }
#define SAFE if (v_ < FULL) { if (p == e) return -1; v_ = v_ << 32 | g32(p); p += 4; }
    for (; i < q && e - p >= 16; i++) { STEP(x0, c0, o0, FAST) STEP(x1, c1, o1, FAST) STEP(x2, c2, o2, FAST) STEP(x3, c3, o3, FAST) }
    for (; i < q; i++) { STEP(x0, c0, o0, SAFE) STEP(x1, c1, o1, SAFE) STEP(x2, c2, o2, SAFE) STEP(x3, c3, o3, SAFE) }
    for (; i < n - 3 * q; i++) STEP(x3, c3, o3, SAFE)
    return p == e && x0 == FULL && x1 == FULL && x2 == FULL && x3 == FULL ? 0 : -1;
}

#define ID(k) (width == 1 ? ids[k] : g16(ids + 2 * (k)))
int64_t v5w_size(const V5Words *w, const uint8_t *ids, uint64_t n, unsigned width, uint64_t most) {
    uint64_t size = 0;
    for (uint64_t k = 0; k < n; k++) { uint32_t q = ID(k); if (q >= w->count || (size += g16(w->len + 2 * q)) > most) return -1; }
    return (int64_t)size;
}
void v5w_text(const V5Words *w, const uint8_t *ids, uint64_t n, unsigned width, uint8_t *out, uint64_t size) {
    uint8_t *e = out + size; uint64_t k = 0;
    for (; k < n && e - out >= 16; k++) {                                     /* most entries are short: 16 bytes at once */
        uint32_t q = ID(k), l = g16(w->len + 2 * q);
        if (l <= 16) memcpy(out, w->near + 16ull * q, 16); else memcpy(out, w->text + w->at[q], l);
        out += l;
    }
    for (; k < n; k++) { uint32_t q = ID(k), l = g16(w->len + 2 * q); memcpy(out, w->text + w->at[q], l); out += l; }
}

/* ------------------------------------------------------------------------------------------------ threads */

typedef struct { void (*fn)(void *, uint32_t, int); void *arg; uint32_t next, parts; } Work;
typedef struct { Work *w; int me; } Hand;
static inline void *hand(void *p) { Hand *h = (Hand *)p; uint32_t k; while ((k = v9_atomic_fetch_add_u32(&h->w->next, 1)) < h->w->parts) h->w->fn(h->w->arg, k, h->me); return NULL; }
#define MOST 64
/* fn(arg, part, thread) for every part; threads that cannot start leave their work to the others */
static inline void spread_work(int threads, uint32_t parts, void (*fn)(void *, uint32_t, int), void *arg) {
    Work w = {fn, arg, 0, parts}; Hand h[MOST]; pthread_t t[MOST]; int n = threads > MOST ? MOST : threads, up[MOST];
    if ((uint32_t)n > parts) n = (int)parts;
    for (int k = 0; k < n; k++) { h[k] = (Hand){&w, k}; up[k] = k && !pthread_create(&t[k], NULL, hand, &h[k]); }
    if (n) hand(&h[0]);
    for (int k = 1; k < n; k++) if (up[k]) pthread_join(t[k], NULL);
}

/* ------------------------------------------------------------------------------------------------ the cheapest split of a text */

typedef struct { uint32_t key, node; } Edge;                                  /* key: node << 8 | byte, never 0; nodes stay below 2^24 */
typedef struct { uint32_t *entry, *two, nodes, room, mask, used, first[256]; Edge *edge; } Trie;       /* entry of a node: number + 1; two: node of the first two bytes */
static inline uint32_t spread(uint32_t k) { k *= 0x9E3779B1u; return k ^ k >> 15; }
static inline void trie_free(Trie *t) { free(t->entry); free(t->edge); free(t->two); memset(t, 0, sizeof *t); }
static inline int trie_open(Trie *t, uint32_t hint) {
    memset(t, 0, sizeof *t);
    uint32_t m = 1024; while (m < 2 * hint && m < 1u << 26) m *= 2;
    t->mask = m - 1; t->room = 1024; t->nodes = 1;
    return (t->two = (uint32_t *)calloc(65536, 4)) && (t->edge = (Edge *)calloc(m, sizeof(Edge))) && (t->entry = (uint32_t *)calloc(t->room, 4)) ? 0 : -1;
}
static inline uint32_t step(const Trie *t, uint32_t node, uint8_t c) {
    if (!node) return t->first[c];
    uint32_t key = node << 8 | c, h = spread(key) & t->mask;
    while (t->edge[h].key) { if (t->edge[h].key == key) return t->edge[h].node; h = (h + 1) & t->mask; }
    return 0;
}
static inline int trie_add(Trie *t, const uint8_t *s, uint32_t len, uint32_t id) {
    uint32_t node = 0;
    for (uint32_t k = 0; k < len; k++) {
        uint32_t to = k == 1 ? t->two[(uint32_t)s[0] << 8 | s[1]] : step(t, node, s[k]);
        if (!to) {
            if (t->nodes >= (1u << 24) - 1) return -1;
            if (t->nodes == t->room) { uint32_t *q = (uint32_t *)realloc(t->entry, 8ull * t->room); if (!q) return -1; memset(q + t->room, 0, 4ull * t->room); t->entry = q; t->room *= 2; }
            to = t->nodes++;
            if (!node) t->first[s[k]] = to;
            else if (k == 1) t->two[(uint32_t)s[0] << 8 | s[1]] = to;
            else {
                if (2 * ++t->used > t->mask) {
                    Edge *old = t->edge; uint32_t m = t->mask + 1;
                    if (!(t->edge = (Edge *)calloc(2ull * m, sizeof(Edge)))) { t->edge = old; return -1; }
                    t->mask = 2 * m - 1;
                    for (uint32_t j = 0; j < m; j++) if (old[j].key) { uint32_t h = spread(old[j].key) & t->mask; while (t->edge[h].key) h = (h + 1) & t->mask; t->edge[h] = old[j]; }
                    free(old);
                }
                uint32_t key = node << 8 | s[k], h = spread(key) & t->mask;
                while (t->edge[h].key) h = (h + 1) & t->mask;
                t->edge[h] = (Edge){key, to};
            }
        }
        node = to;
    }
    t->entry[node] = id + 1;
    return 0;
}

static inline void trie_drop(Trie *t, const uint8_t *s, uint32_t len) { uint32_t node = 0; for (uint32_t k = 0; k < len; k++) node = k == 1 ? t->two[(uint32_t)s[0] << 8 | s[1]] : step(t, node, s[k]); t->entry[node] = 0; }

/* node of a text, or 0 */
static inline uint32_t trie_find(const Trie *t, const uint8_t *s, uint32_t len) {
    uint32_t node = 0;
    for (uint32_t k = 0; k < len; k++) if (!(node = k == 1 ? t->two[(uint32_t)s[0] << 8 | s[1]] : step(t, node, s[k]))) return 0;
    return node;
}
/* All entries that begin at some neighbouring places of a text. Most of the time goes into waiting for memory, so the walks take turns: each asks for its next place, and by the time it
 * is its turn again, the place is there. node: where a walk stands after STEPS bytes, 0: it ended before */
#define LANES 16
#define STEPS 24
typedef struct { uint32_t node, hits, entry[STEPS]; uint8_t len[STEPS]; } Walk;
static inline void walks(const Trie *t, const uint8_t *s, uint64_t n, Walk *w) {
    uint32_t key[LANES], at[LANES], live = 0; uint8_t who[LANES];
#define MEET(w, end) { uint32_t q_ = t->entry[(w)->node]; (w)->entry[(w)->hits] = q_ - 1; (w)->len[(w)->hits] = (uint8_t)(end); (w)->hits += q_ != 0; }
#define ASK(i, end) { key[i] = w[i].node << 8 | s[(i) + (end)]; at[i] = spread(key[i]) & t->mask; V9_PREFETCH(&t->edge[at[i]]); }
    for (uint32_t i = 0; i < LANES && i < n; i++) {
        w[i].hits = 0; w[i].node = t->first[s[i]];
        if (!w[i].node) continue;
        MEET(&w[i], 1)
        w[i].node = i + 1 < n ? t->two[(uint32_t)s[i] << 8 | s[i + 1]] : 0;
        if (!w[i].node) continue;
        MEET(&w[i], 2)
        if (i + 2 < n) { ASK(i, 2) who[live++] = (uint8_t)i; } else w[i].node = 0;
    }
    for (uint32_t done = 3; live && done <= STEPS; done++) {
        uint32_t left = 0;
        for (uint32_t a = 0; a < live; a++) {
            uint32_t i = who[a], h = at[i];
            while (t->edge[h].key != key[i] && t->edge[h].key) h = (h + 1) & t->mask;
            if (!t->edge[h].key) { w[i].node = 0; continue; }
            w[i].node = t->edge[h].node;
            MEET(&w[i], done)
            if (i + done >= n) { w[i].node = 0; continue; }
            if (done < STEPS) ASK(i, done)
            who[left++] = (uint8_t)i;
        }
        live = left;
    }
}

/* what entries cost: bits[k], plus row[K x class before + class] when there are classes */
typedef struct { const Trie *t; const float *bits, *row; const uint8_t *of; uint32_t classes; } Price;
/* work: n + 1 of each. without: an entry that may not be used, before: the class before the text -> cost in bits, or < 0: no way. from[k]: the entry that ends at k */
static inline float cheapest(const Price *p, const uint8_t *s, uint64_t n, float *cost, uint32_t *from, uint32_t without, uint32_t before) {
    const Trie *t = p->t; const float *bits = p->bits;
    cost[0] = 0;
    for (uint64_t k = 1; k <= n; k++) cost[k] = INFINITY;
    Walk all[LANES];
    for (uint64_t k = 0; k < n; k++) {
        const Walk *w = &all[k % LANES]; float c = cost[k];
        if (k % LANES == 0) walks(t, s + k, n - k, all);
        if (c == INFINITY) continue;
        const float *row = p->row ? p->row + p->classes * (k ? p->of[from[k]] : before) : NULL;
#define TAKE(q, end) if ((q) != without) { float v = c + bits[q] + (row ? row[p->of[q]] : 0); if (v < cost[end]) { cost[end] = v; from[end] = q; } }
        for (uint32_t h = 0; h < w->hits; h++) TAKE(w->entry[h], k + w->len[h])
        uint32_t node = w->node;                                              /* a long one goes on alone */
        for (uint64_t j = k + STEPS; node && j < n;) {
            if (!(node = step(t, node, s[j++]))) break;
            uint32_t q = t->entry[node];
            if (q) TAKE(q - 1, j)
        }
    }
    return cost[n] == INFINITY ? -1 : cost[n];
}

struct V5Splitter { V5Words w; Trie t; float *bits, *row; uint8_t *raw; };
static inline Price price_of(const V5Splitter *s) { return (Price){&s->t, s->bits, s->w.classes > 1 ? s->row : NULL, s->w.of, s->w.classes}; }
void v5_words_close(V5Splitter *s) { if (!s) return; v5w_close(&s->w); trie_free(&s->t); free(s->bits); free(s->row); free(s->raw); free(s); }
V5Splitter *v5_words_open(const uint8_t *m, uint64_t len) {
    V5Splitter *s = (V5Splitter *)calloc(1, sizeof *s);
    if (!s) return NULL;
    if (!(s->raw = (uint8_t *)malloc(len ? len : 1))) goto bad;
    memcpy(s->raw, m, len);
    if (v5w_open(s->raw, len, &s->w)) goto bad;
    uint32_t n = s->w.count, K = s->w.classes;
    if (!(s->bits = (float *)malloc(4ull * n)) || !(s->row = (float *)malloc(4ull * K * K)) || trie_open(&s->t, n)) goto bad;
    for (uint32_t k = 0; k < K * K; k++) s->row[k] = (float)(s->w.bits - log2(s->w.row[k] & 65535));
    for (uint32_t k = 0; k < n; k++) {
        s->bits[k] = (float)(s->w.in[s->w.of[k]].bits - log2(s->w.freq[k]));
        if (trie_add(&s->t, s->w.text + s->w.at[k], g16(s->w.len + 2 * k), k)) goto bad;
    }
    return s;
bad:
    v5_words_close(s);
    return NULL;
}

#define PIECE 65536u
#define WORK ((PIECE > LONGEST ? PIECE : LONGEST) + 1)
int64_t v5_words_split(const V5Splitter *s, const uint8_t *src, uint64_t n, uint16_t *ids) {
    uint64_t some = (n < PIECE ? n : PIECE) + 1, out = 0; float *cost = (float *)malloc(4 * some); uint32_t *from = (uint32_t *)malloc(4 * some); Price price = price_of(s);
    if (!cost || !from) { free(cost); free(from); return -2; }
    for (uint64_t at = 0; at < n;) {                                          /* pieces of 64 KiB; the end of a piece is split again with the next one */
        uint64_t m = n - at < PIECE ? n - at : PIECE, k = m, c = 0;
        if (cheapest(&price, src + at, m, cost, from, NONE, out ? s->w.of[ids[out - 1]] : 0) < 0) { free(cost); free(from); return -1; }
        while (k) { ids[out + c++] = (uint16_t)from[k]; k -= g16(s->w.len + 2 * from[k]); }
        for (uint64_t a = 0, b = c; a + 1 < b; a++) { b--; uint16_t x = ids[out + a]; ids[out + a] = ids[out + b]; ids[out + b] = x; }
        if (at + m < n) {
            uint64_t back = 0;
            while (c > 1 && back < 256) { uint32_t l = g16(s->w.len + 2 * ids[out + c - 1]); if (back + l > m / 2) break; back += l; c--; }
            m -= back;
        }
        out += c; at += m;
    }
    free(cost); free(from);
    return (int64_t)out;
}

int64_t v5_words_code(const V5Splitter *s, const uint16_t *ids, uint64_t n, uint8_t *dst, uint64_t cap) {
    if (cap < 36 + 4 * n || n > 0xFFFFFFFFu) return -1;
    const V5Words *w = &s->w; uint8_t *q = dst + cap; uint64_t x[4] = {FULL, FULL, FULL, FULL}, part = n / 4; uint32_t cb = w->bits, K = w->classes;
#define BACK(lane, i, first) { \
        uint32_t id = ids[i], a = w->of[id], b = w->in[a].bits, r = w->row[K * ((first) ? 0 : w->of[ids[(i) - 1]]) + a], f = w->freq[id], g = r & 65535; uint64_t v = x[lane]; \
        if (v >> (64 - cb - b) >= (uint64_t)f * g) { q -= 4; p32(q, (uint32_t)v); v >>= 32; } \
        v = (v / f << b) + v % f + w->cum[id]; \
        x[lane] = (v / g << cb) + v % g + (r >> 16); }
    for (uint64_t i = n; i-- > 4 * part;) BACK(3, i, i == 3 * part)
    for (uint64_t i = part; i-- > 0;) for (int k = 4; k-- > 0;) BACK(k, k * part + i, !i)
    uint64_t words = (uint64_t)(dst + cap - q);
    memmove(dst + 36, q, words);
    p32(dst, (uint32_t)n);
    for (int k = 0; k < 4; k++) { p32(dst + 4 + 8 * k, (uint32_t)x[k]); p32(dst + 8 + 8 * k, (uint32_t)(x[k] >> 32)); }
    return (int64_t)(36 + words);
}

/* ------------------------------------------------------------------------------------------------ long copies, for texts whose rest is written with a vocabulary */

/* repetitions of at least `least` bytes, the first found that is longest -> the four inputs of COPY: literals, their runs, lengths, distance codes. count: literals, copies. 0 or -1 */
int v5_long(const uint8_t *s, uint32_t n, uint32_t least, uint8_t *lit, uint32_t *run, uint32_t *len, uint32_t *code, uint32_t count[2]) {
    uint32_t m = 1u << 10, from = 0, lits = 0, k = 0, i = 0, last[3] = {1, 4, 8};
    while (m < n && m < 1u << 22) m *= 2;
    uint32_t *head = (uint32_t *)malloc(4ull * m), *before = (uint32_t *)malloc(4ull * n + 4);
    if (!head || !before || least < 8) { free(head); free(before); return -1; }
    memset(head, 255, 4ull * m);
#define SEEN(i) { uint32_t h_ = (uint32_t)(spread64(g64(s + (i))) >> 32) & (m - 1); before[i] = head[h_]; head[h_] = i; }
    while (n >= 8 && i <= n - 8) {
        uint32_t best = 0, far = 0, tries = 32;
        for (uint32_t j = head[(uint32_t)(spread64(g64(s + i)) >> 32) & (m - 1)]; j != NONE && tries; j = before[j], tries--) {
            uint32_t l = 0;
            if (best && (i + best >= n || s[j + best] != s[i + best])) continue;
            while (i + l < n && s[j + l] == s[i + l]) l++;
            if (l > best) { best = l; far = i - j; }
        }
        if (best < least) { SEEN(i) i++; continue; }
        uint32_t at = i, end = i + best;
        while (at > from && at > far && s[at - 1] == s[at - 1 - far]) at--;
        memcpy(lit + lits, s + from, at - from); lits += at - from;
        uint32_t c = 0;
        while (c < 3 && last[c] != far) c++;
        run[k] = at - from; len[k] = end - at; code[k++] = c < 3 ? c : far + 2;
        if (c) { if (c != 1) last[2] = last[1]; last[1] = last[0]; last[0] = far; }
        for (; i < end && i <= n - 8; i++) SEEN(i)
        i = from = end;
    }
    memcpy(lit + lits, s + from, n - from); lits += n - from;
    count[0] = lits; count[1] = k;
    free(head); free(before);
    return 0;
}

/* ------------------------------------------------------------------------------------------------ models */

typedef struct { const uint8_t *s; uint32_t len; double uses; uint8_t of, code; } Entry;
static inline int by_rank(const void *a, const void *b) {                            /* class, then the most used first, then by text: equal weights stand together, and the model packs well */
    const Entry *x = (const Entry *)a, *y = (const Entry *)b;
    if (x->of != y->of) return x->of < y->of ? -1 : 1;
    if (x->code != y->code) return x->code > y->code ? -1 : 1;
    int c = memcmp(x->s, y->s, x->len < y->len ? x->len : y->len);
    return c ? c : x->len < y->len ? -1 : x->len > y->len;
}
static inline uint8_t code_of(double part) {                                         /* part of the largest -> the nearest weight */
    double v = part * weight(CODES - 1), best = 1e300; uint8_t at = 1;
    if (v <= 0) return 0;
    int e = v < 4 ? 0 : 4 * ((int)log2(v) - 1);
    for (int q = e > 2 ? e - 1 : 1; q < CODES && q < e + 6; q++) { double d = fabs(log2(weight((unsigned)q) / v)); if (d < best) { best = d; at = (uint8_t)q; } }
    return at;
}
uint8_t v5w_code_of(double part) { return code_of(part); }
/* what the frequencies cost in bits, for uses of symbols */
static inline double spent(const double *uses, uint32_t n, const uint32_t *f, unsigned bits) { double s = 0; for (uint32_t k = 0; k < n; k++) if (uses[k] > 0) s += uses[k] * (bits - log2(f[k])); return s; }

/* entries with classes and uses -> the model. pairs: K x K uses of class after class -> size, 0: cannot be written, -1: no memory. */
static inline int64_t put_model(Entry *e, uint32_t n, uint32_t K, const double *pairs, uint8_t **out) {
    uint32_t many[128] = {0}, *f = NULL; double top[128] = {0}, *uses = NULL; uint64_t chars = 0, head = 8 + 5ull * K + (uint64_t)K * K; int64_t size = -1; uint8_t *m, *codes = NULL; float cost[128][17]; uint64_t slots = 0;
    if (!n || n > 65536) return 0;
    for (uint32_t k = 0; k < n; k++) { many[e[k].of]++; chars += e[k].len; if (e[k].uses > top[e[k].of]) top[e[k].of] = e[k].uses; }
    for (uint32_t c = 0; c < K; c++) if (!many[c]) return 0;
    for (uint32_t k = 0; k < n; k++) e[k].code = code_of(e[k].uses / top[e[k].of]);
    qsort(e, n, sizeof *e, by_rank);
    f = (uint32_t *)malloc(4ull * n + 1024); uses = (double *)malloc(8ull * n); codes = (uint8_t *)malloc(n); m = *out = (uint8_t *)calloc(1, head + 3ull * n + chars);
    if (!f || !uses || !codes || !m) goto done;
    p32(m, n); m[4] = (uint8_t)K; m[5] = 12;
    for (uint32_t k = 0; k < n; k++) { codes[k] = e[k].code; uses[k] = e[k].uses; }
    for (uint32_t c = 0, a = 0; c < K; a += many[c++]) {                      /* the least precision that is as good as more, up to 0.02 bits per use */
        double least = 1e300, N = 0; unsigned bits;
        for (uint32_t k = 0; k < many[c]; k++) N += uses[a + k];
        for (bits = 0; bits <= 16; bits++) { cost[c][bits] = many[c] <= 1u << bits && !shares(codes + a, many[c], bits, f) ? (float)spent(uses + a, many[c], f, bits) : INFINITY; if (cost[c][bits] < least) least = cost[c][bits]; }
        for (bits = 0; bits < 16 && cost[c][bits] > least + .02 * N; bits++) ;
        m[8 + c] = (uint8_t)bits; slots += 1u << bits; p32(m + 8 + K + 4 * c, many[c]);
        double most = 0;
        for (uint32_t k = 0; k < K; k++) if (pairs[K * c + k] > most) most = pairs[K * c + k];
        for (uint32_t k = 0; k < K; k++) m[8 + 5 * K + K * c + k] = pairs[K * c + k] > 0 ? code_of(pairs[K * c + k] / most) : 0;
    }
    while (slots > SLOTS) {                                                    /* the tables of all classes have a limit: less precision where a place saved costs the fewest bits. n <= 65536, so there is always a way */
        uint32_t pick = K; double least = INFINITY;
        for (uint32_t c = 0; c < K; c++) {
            unsigned b = m[8 + c]; double d;
            if (b && cost[c][b - 1] < INFINITY && (d = (cost[c][b - 1] - cost[c][b]) / (1u << (b - 1))) < least) { least = d; pick = c; }
        }
        if (pick == K) goto done;
        slots -= 1u << --m[8 + pick];
    }
    memcpy(m + head, codes, n);
    uint8_t *q = m + head + 3ull * n;
    for (uint32_t k = 0; k < n; k++) { p16(m + head + n + 2 * k, e[k].len); memcpy(q, e[k].s, e[k].len); q += e[k].len; }
    size = (int64_t)(head + 3ull * n + chars);
done:
    free(f); free(uses); free(codes);
    if (size < 0) { free(*out); *out = NULL; }
    return size;
}
static inline int64_t put_plain(Entry *e, uint32_t n, uint8_t **out) { double one = 1; for (uint32_t k = 0; k < n; k++) e[k].of = 0; return put_model(e, n, 1, &one, out); }

static inline int by_key(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }

/* ------------------------------------------------------------------------------------------------ classes */

#define FEW 16384                                                             /* x log2 x of whole numbers below this comes from a table, which stays in the cache */
static inline double nl(double x) { return x > 1 ? x * log2(x) : 0; }
static inline double *nl_table(void) { double *f = (double *)malloc(8 * (FEW + 1)); if (f) for (int k = 0; k <= FEW; k++) f[k] = nl(k); return f; }
static inline double table_nl(const double *f, double x) { return x < FEW ? f[(int)(x + .5)] : x * log2(x); }

typedef struct { uint32_t id; float uses; } Next;
typedef struct {
    uint32_t n, K, from, to; uint64_t pairs; const uint32_t *order, *rows, *cols; const Next *after, *before;      /* after[rows[t]..rows[t + 1]]: what follows entry t; before: what comes before it */
    uint8_t *of, *want; double *N, *R, *C, *local[MOST], *f; float *W, *V, *g, lr[128], lc[128]; int exact;
} Classes;
static inline double fl(const Classes *q, double x) { return table_nl(q->f, x); }
static inline double some_log(const Classes *q, double x) { return x <= 0 ? q->g[0] : x < FEW ? q->g[(int)(x + .5)] : log2(x + .1); }      /* log2(x + .1) */
static inline void neighbours(const Classes *q, uint32_t t, float *o, float *in, double *self) {
    memset(o, 0, 4 * q->K); memset(in, 0, 4 * q->K); *self = 0;
    for (uint32_t i = q->rows[t]; i < q->rows[t + 1]; i++) if (q->after[i].id == t) *self = q->after[i].uses; else o[q->of[q->after[i].id]] += q->after[i].uses;
    for (uint32_t i = q->cols[t]; i < q->cols[t + 1]; i++) if (q->before[i].id != t) in[q->of[q->before[i].id]] += q->before[i].uses;
}
static inline void put(const Classes *q, double *N, double *R, double *C, uint32_t c, const float *o, const float *in, double self, double sign) {
    double a = self, b = self; uint32_t K = q->K;
    for (uint32_t k = 0; k < K; k++) { N[K * c + k] += sign * o[k]; N[K * k + c] += sign * in[k]; a += o[k]; b += in[k]; }
    N[K * c + c] += sign * self; R[c] += sign * a; C[c] += sign * b;
}
/* bits saved when an entry that is in no class joins class c: the mutual information of neighbouring classes, counted exactly */
static inline double joins(const Classes *q, const double *N, const double *R, const double *C, uint32_t c, const float *o, const float *in, double self, const uint32_t *nz, uint32_t nn) {
    uint32_t K = q->K; double g = 0, a = self, b = self;
    for (uint32_t j = 0; j < nn; j++) {
        uint32_t k = nz[j]; a += o[k]; b += in[k];
        if (k == c) continue;
        if (o[k] > 0) g += fl(q, N[K * c + k] + o[k]) - fl(q, N[K * c + k]);
        if (in[k] > 0) g += fl(q, N[K * k + c] + in[k]) - fl(q, N[K * k + c]);
    }
    double d = N[K * c + c];
    return g + fl(q, d + o[c] + in[c] + self) - fl(q, d) - fl(q, R[c] + a) + fl(q, R[c]) - fl(q, C[c] + b) + fl(q, C[c]);
}
#define STRIDE 32
#define WIDE 128                                                              /* room of a row: the most classes */
#define TRIES 6
#if defined(__GNUC__) || defined(__clang__)
typedef float F4 __attribute__((vector_size(16)));                            /* four at once, on any processor */
typedef int32_t I4 __attribute__((vector_size(16)));
static inline void add_row(float *g, const float *m, float v, uint32_t K) {
    F4 x, y, f = {v, v, v, v};
    for (uint32_t c = 0; c < K; c += 4) { memcpy(&x, g + c, 16); memcpy(&y, m + c, 16); x += y * f; memcpy(g + c, &x, 16); }
}
static inline float highest(const float *g, uint32_t K) {                     /* g has room up to the next multiple of 4, filled with the lowest values */
    F4 x, top; memcpy(&top, g, 16);
    for (uint32_t c = 4; c < K; c += 4) { memcpy(&x, g + c, 16); I4 more = x > top; top = (F4)((more & (I4)x) | (~more & (I4)top)); }
    float a = top[0] > top[1] ? top[0] : top[1], b = top[2] > top[3] ? top[2] : top[3];
    return a > b ? a : b;
}
#else
static inline void add_row(float *g, const float *m, float v, uint32_t K) {
    for (uint32_t c = 0; c < K; c++) g[c] += m[c] * v;
}
static inline float highest(const float *g, uint32_t K) {
    float top = g[0];
    for (uint32_t c = 1; c < K; c++) if (g[c] > top) top = g[c];
    return top;
}
#endif
static inline uint32_t place_of(const float *g, float v) { uint32_t c = 0; while (g[c] != v) c++; return c; }
static inline void class_part(void *arg, uint32_t part, int me) {
    Classes *q = (Classes *)arg; uint32_t K = q->K, a = q->from + STRIDE * part, z = a + STRIDE < q->to ? a + STRIDE : q->to, nz[128]; float o[128], in[128], g[128]; double self;
    double *N = q->local[me], *R = N + K * K, *C = R + K;
    for (uint32_t j = a; j < z; j++) {
        uint32_t t = q->order[j], x = q->of[t], best = x, nn = 0;
        neighbours(q, t, o, in, &self);
        double so = self, si = self, own = 0;
        memset(g, 0, sizeof g);
        for (uint32_t k = 0; k < K; k++) {
            if (o[k] > 0) { add_row(g, q->W + WIDE * k, o[k], K); so += o[k]; }
            if (in[k] > 0) { add_row(g, q->V + WIDE * k, in[k], K); si += in[k]; }
        }
        for (uint32_t k = 0; k < K && !q->exact; k++) {                       /* where it is now, its own uses do not count */
            if (o[k] > 0) own += o[k] * some_log(q, q->N[K * x + k] - o[k]);
            if (in[k] > 0) own += in[k] * some_log(q, q->N[K * k + x] - in[k]);
        }
        if (!q->exact) own -= (so - self) * log2(fmax(q->R[x] - so, 0) + .1 * K) + (si - self) * log2(fmax(q->C[x] - si, 0) + .1 * K);
        g[x] = q->exact ? -INFINITY : (float)own;
        for (uint32_t k = K; k % 4; k++) g[k] = -INFINITY;
        if (!q->exact) { float top = highest(g, K); if (top > g[x]) best = place_of(g, top); }
        else {                                                                /* the exact gain, for the classes that look best */
            for (uint32_t k = 0; k < K; k++) if (o[k] > 0 || in[k] > 0) nz[nn++] = k;
            put(q, N, R, C, x, o, in, self, -1);
            double top = joins(q, N, R, C, x, o, in, self, nz, nn) + 1e-6;
            for (int k = 0; k < TRIES; k++) {
                float most = highest(g, K);
                if (most == -INFINITY) break;
                uint32_t c = place_of(g, most);
                g[c] = -INFINITY;
                double v = joins(q, N, R, C, c, o, in, self, nz, nn);
                if (v > top) { top = v; best = c; }
            }
            put(q, N, R, C, x, o, in, self, 1);
        }
        q->want[j] = (uint8_t)best;
    }
}
static inline void log_part(void *arg, uint32_t part, int me) {
    Classes *q = (Classes *)arg; uint32_t K = q->K; (void)me;
    for (uint32_t k = 16 * part; k < K && k < 16 * part + 16; k++)
        for (uint32_t c = 0; c < K; c++) { q->W[WIDE * k + c] = (float)(some_log(q, q->N[K * c + k]) - q->lr[c]); q->V[WIDE * k + c] = (float)(some_log(q, q->N[K * k + c]) - q->lc[c]); }
}

/* order: entries, most used first. of: classes -> bits saved by them, < 0: no memory. N: K x K, what follows what */
static inline double classify(Classes *q, int threads) {
    uint32_t n = q->n, K = q->K, nz[128]; double saved = -1, self; float o[128], in[128]; size_t all = K * K + 2 * K; int hands = threads > MOST ? MOST : threads < 1 ? 1 : threads;
    q->f = nl_table(); q->g = (float *)malloc(4 * (FEW + 1)); q->W = (float *)calloc(4, WIDE * K); q->V = (float *)calloc(4, WIDE * K); q->want = (uint8_t *)malloc(n);
    for (int k = 0; k < hands; k++) q->local[k] = NULL;
    if (!q->f || !q->g || !q->W || !q->V || !q->want) goto done;
    for (int k = 0; k <= FEW; k++) q->g[k] = (float)log2(k + .1);
    for (int k = 0; k < hands; k++) if (!(q->local[k] = (double *)malloc(8 * all))) goto done;
    q->R = q->N + K * K; q->C = q->R + K;
    memset(q->N, 0, 8 * all);
    for (uint32_t j = 0; j < n; j++) q->of[q->order[j]] = (uint8_t)(j % K);
    for (uint32_t t = 0; t < n; t++) for (uint32_t i = q->rows[t]; i < q->rows[t + 1]; i++) { double u = q->after[i].uses; uint32_t a = q->of[t], b = q->of[q->after[i].id]; q->N[K * a + b] += u; q->R[a] += u; q->C[b] += u; }
    for (int round = 0; round < 8; round++) {                                  /* first with the chances of the classes as they are, then with the exact gain, which is slower */
        uint32_t block = n / (round < 5 ? 8 : 12) + 64, moved = 0;
        q->exact = round >= 5;
        for (q->from = 0; q->from < n; q->from = q->to) {
            q->to = q->from + block < n ? q->from + block : n;
            if (q->exact) for (int k = 0; k < hands; k++) memcpy(q->local[k], q->N, 8 * all);
            for (uint32_t c = 0; c < K; c++) { q->lr[c] = (float)log2(q->R[c] + .1 * K); q->lc[c] = (float)log2(q->C[c] + .1 * K); }
            spread_work(threads, (K + 15) / 16, log_part, q);
            spread_work(threads, (q->to - q->from + STRIDE - 1) / STRIDE, class_part, q);
            for (uint32_t j = q->from; j < q->to; j++) {
                uint32_t t = q->order[j], x = q->of[t], y = q->want[j], nn = 0;
                if (x == y) continue;
                neighbours(q, t, o, in, &self);
                put(q, q->N, q->R, q->C, x, o, in, self, -1);
                if (q->exact) {                                                /* others have moved since: is it still better? */
                    for (uint32_t k = 0; k < K; k++) if (o[k] > 0 || in[k] > 0) nz[nn++] = k;
                    if (joins(q, q->N, q->R, q->C, y, o, in, self, nz, nn) <= joins(q, q->N, q->R, q->C, x, o, in, self, nz, nn)) y = x;
                }
                put(q, q->N, q->R, q->C, y, o, in, self, 1);
                q->of[t] = (uint8_t)y; moved += x != y;
            }
        }
        if (!moved && q->exact) break;
    }
    saved = 0;
    for (uint32_t k = 0; k < K * K; k++) saved += nl(q->N[k]);
    for (uint32_t k = 0; k < K; k++) saved -= nl(q->R[k]) + nl(q->C[k]);
    double N = 0;
    for (uint32_t k = 0; k < K; k++) N += q->R[k];
    saved += nl(N);
done:
    for (int k = 0; k < hands; k++) free(q->local[k]);
    free(q->f); free(q->g); free(q->W); free(q->V); free(q->want);
    q->f = NULL;
    return saved;
}

/* ------------------------------------------------------------------------------------------------ counting: the chances of a vocabulary over more text, and its classes */

typedef struct { const V5Splitter *s; const uint8_t *text; const uint64_t *ends; uint16_t *ids; int64_t *got; } Splits;
static inline void split_part(void *arg, uint32_t k, int me) { Splits *q = (Splits *)arg; uint64_t a = k ? q->ends[k - 1] : 0; (void)me; q->got[k] = v5_words_split(q->s, q->text + a, q->ends[k] - a, q->ids + a); }

int64_t v5_words_count(const uint8_t *m, uint64_t len, const uint8_t *text, const uint64_t *ends, uint64_t pieces, double share, uint32_t K, int threads, uint8_t **out) {
    uint64_t n = pieces ? ends[pieces - 1] : 0, tokens = 0; int64_t size = -1; V5Splitter *s = NULL; uint8_t *raw = NULL; Entry *e = NULL; Classes q = {0};
    uint16_t *ids = (uint16_t *)malloc(2 * n + 2); int64_t *got = (int64_t *)malloc(8 * pieces + 8); double *uses = NULL, *one = NULL; uint32_t *to = NULL, *rows = NULL, *cols = NULL, *order = NULL, *seq = NULL, *tmp = NULL; Next *after = NULL, *before = NULL;
    *out = NULL;
    if (!ids || !got) goto done;
    for (int pass = 0; pass < 2; pass++) {                                     /* classes first; then everything is split with them and counted again */
        v5_words_close(s);
        if (!(s = v5_words_open(pass ? raw : m, pass ? (uint64_t)size : len))) { size = pass ? -1 : 0; goto done; }
        size = -1;
        Splits job = {s, text, ends, ids, got};
        spread_work(threads, (uint32_t)pieces, split_part, &job);
        uint32_t N = s->w.count, live = 0;
        free(uses); free(e); free(to); e = NULL; to = NULL;
        if (!(uses = (double *)calloc(N, 8)) || !(e = (Entry *)malloc(N * sizeof *e)) || !(to = (uint32_t *)malloc(4ull * N))) goto done;
        tokens = 0;
        for (uint64_t k = 0; k < pieces; k++) { if (got[k] == -2) goto done; const uint16_t *p = ids + (k ? ends[k - 1] : 0); for (int64_t j = 0; j < got[k]; j++) uses[p[j]]++; tokens += got[k] > 0 ? (uint64_t)got[k] : 0; }
        for (uint32_t k = 0; k < N; k++) {                                    /* entries that (almost) nothing uses go, except single bytes */
            uint32_t l = g16(s->w.len + 2 * k);
            to[k] = NONE;
            if (l == 1 || uses[k] * share > 2.5) { to[k] = live; e[live++] = (Entry){s->w.text + s->w.at[k], l, uses[k] > 0 ? uses[k] : .01, pass ? s->w.of[k] : 0, 0}; }
        }
        if (!pass && K > 1) {
            uint32_t M = live; uint64_t np = 0, bi = 0;
            uint32_t fit = 8;                                                 /* a class needs enough uses to pay for its row of chances */
            while (fit < K && 50.0 * fit * fit < (double)tokens * share) fit *= 2;
            if (K > fit) K = fit;
            if (M < 4 * K) K = M / 4;
            if (K < 2) { size = put_plain(e, live, out); goto done; }
            /* neighbours, counted: sorted by the second entry, then by the first */
            if (!(seq = (uint32_t *)malloc(8 * tokens + 8)) || !(tmp = (uint32_t *)malloc(8 * tokens + 8)) || !(rows = (uint32_t *)calloc(M + 2ull, 4)) || !(cols = (uint32_t *)calloc(M + 2ull, 4)) || !(order = (uint32_t *)malloc(4ull * M)) || !(after = (Next *)malloc(sizeof(Next) * (tokens + 1))) || !(before = (Next *)malloc(sizeof(Next) * (tokens + 1)))) goto done;
            for (uint64_t k = 0; k < pieces; k++) { const uint16_t *p = ids + (k ? ends[k - 1] : 0); for (int64_t j = 1; j < got[k]; j++) { uint32_t a = to[p[j - 1]], b = to[p[j]]; if (a != NONE && b != NONE) { seq[2 * np] = a; seq[2 * np++ + 1] = b; cols[b + 1]++; rows[a + 1]++; } } }
            for (uint32_t k = 0; k < M; k++) { cols[k + 1] += cols[k]; rows[k + 1] += rows[k]; }
            for (uint64_t k = 0; k < np; k++) { uint32_t at = cols[seq[2 * k + 1]]++; tmp[2 * at] = seq[2 * k]; tmp[2 * at + 1] = seq[2 * k + 1]; }
            for (uint64_t k = 0; k < np; k++) { uint32_t at = rows[tmp[2 * k]]++; seq[2 * at] = tmp[2 * k]; seq[2 * at + 1] = tmp[2 * k + 1]; }
            memset(rows, 0, 4 * (M + 2ull)); memset(cols, 0, 4 * (M + 2ull));
            for (uint64_t k = 0; k < np; k++) {
                if (k && seq[2 * k] == seq[2 * k - 2] && seq[2 * k + 1] == seq[2 * k - 1]) { after[bi - 1].uses++; continue; }
                after[bi++] = (Next){seq[2 * k + 1], 1}; rows[seq[2 * k] + 1]++; cols[seq[2 * k + 1] + 1]++;
            }
            for (uint32_t k = 0; k < M; k++) { cols[k + 1] += cols[k]; rows[k + 1] += rows[k]; }
            memcpy(tmp, cols, 4ull * M);
            for (uint32_t a = 0; a < M; a++) for (uint32_t i = rows[a]; i < rows[a + 1]; i++) before[tmp[after[i].id]++] = (Next){a, after[i].uses};
            uint64_t *rank = (uint64_t *)malloc(8ull * M);                    /* most used first */
            if (!rank) goto done;
            for (uint32_t k = 0; k < M; k++) rank[k] = (uint64_t)(0xFFFFFFFFu - (uint32_t)e[k].uses) << 32 | k;
            qsort(rank, M, 8, by_key);
            for (uint32_t k = 0; k < M; k++) order[k] = (uint32_t)rank[k];
            free(rank);
            q = (Classes){.n = M, .K = K, .order = order, .rows = rows, .cols = cols, .after = after, .before = before};
            if (!(q.of = (uint8_t *)malloc(M)) || !(q.N = one = (double *)malloc(8 * (K * K + 2ull * K)))) goto done;
            if (classify(&q, threads) < 0) goto done;
            uint32_t full[128] = {0}, name[128], left = 0;                     /* classes that stayed empty go; the one used most comes first */
            for (uint32_t k = 0; k < M; k++) full[q.of[k]]++;
            uint32_t by[128];
            for (uint32_t c = 0; c < K; c++) if (full[c]) { uint32_t j = left++; while (j && q.C[by[j - 1]] < q.C[c]) { by[j] = by[j - 1]; j--; } by[j] = c; }
            double *N2 = (double *)malloc(8ull * left * left);
            if (!N2) goto done;
            for (uint32_t a = 0; a < left; a++) { name[by[a]] = a; for (uint32_t b = 0; b < left; b++) N2[left * a + b] = q.N[K * by[a] + by[b]]; }
            for (uint32_t k = 0; k < M; k++) e[k].of = (uint8_t)name[q.of[k]];
            K = left; free(one); one = N2;
        } else if (!pass) { size = put_plain(e, live, out); goto done; }
        else {
            memset(one, 0, 8ull * K * K);
            for (uint64_t k = 0; k < pieces; k++) { const uint16_t *p = ids + (k ? ends[k - 1] : 0); for (int64_t j = 0; j < got[k]; j++) one[K * (j ? s->w.of[p[j - 1]] : 0) + s->w.of[p[j]]]++; }
            uint32_t full[128] = {0};                                         /* a class whose entries all went: the first pass stays */
            for (uint32_t k = 0; k < live; k++) full[e[k].of]++;
            for (uint32_t c = 0; c < K; c++) if (!full[c]) { *out = raw; size = (int64_t)len; raw = NULL; goto done; }
        }
        uint8_t *made = NULL;
        size = put_model(e, live, K, one, &made);
        if (size <= 0) goto done;
        if (pass) *out = made; else { raw = made; len = (uint64_t)size; }
    }
done:
    v5_words_close(s); free(raw); free(ids); free(got); free(uses); free(e); free(to); free(rows); free(cols); free(order); free(seq); free(tmp); free(after); free(before); free(q.of); free(one);
    return size;
}

/* ------------------------------------------------------------------------------------------------ learning */

typedef struct { uint64_t key; int32_t count; } Pair;                         /* key: a << 32 | b, + 1 */
typedef struct { uint64_t *at, n, room; } News;                               /* pairs that came (+) or went (highest bit) */
typedef struct { double score; uint64_t key; } Cand;
typedef struct { Pair *pair; uint64_t mask, used; Cand *cand; uint64_t cands, room, sum; double top; uint32_t *hits; News news[MOST]; int failed; } Side;       /* what one thread counts; news: one list per part of the pairs */
#define SHARDS 64
#define LOST 4096
#define END 0x80000000u                                                       /* the last entry of a text */
typedef struct {
    uint32_t *sym, from[SHARDS], n[SHARDS], shards; int threads;
    double *uses, *f, *lost, total, share; uint32_t *len;                     /* lost[n]: what the sum of all uses gives when it falls by n */
    Side side[MOST]; Cand *best; uint32_t batch, base, *find, find_mask; uint8_t *left;      /* left: entries that begin a pair which is merged in this round */
} Learn;

static inline double entry_bits(uint32_t len) { return 14 + 3.2 * (len < 24 ? len : 24) + 1.2 * (len > 24 ? len - 24 : 0); }   /* what an entry takes in the packed model, measured */
/* bits saved in all texts when the pair becomes one entry: quantity (uses) x quality (log2 of the lift), counted exactly, minus the entry */
static inline double worth(const Learn *l, uint64_t key, uint32_t count) {
    uint32_t a = (uint32_t)((key - 1) >> 32), b = (uint32_t)(key - 1); double n = count, N = l->total;
    if (count < 2 || l->len[a] + l->len[b] > LONGEST) return 0;
    double g = (count < LOST ? l->lost[count] : nl(N) - nl(N - n)) + table_nl(l->f, n), x = l->uses[a], y = l->uses[b];
    if (a == b) { n = floor(n / 2) < 1 ? 1 : n; g -= table_nl(l->f, x) - table_nl(l->f, x - 2 * n > 0 ? x - 2 * n : 0); }
    else g -= table_nl(l->f, x) - table_nl(l->f, x - n) + table_nl(l->f, y) - table_nl(l->f, y - n);
    return g * l->share - entry_bits(l->len[a] + l->len[b]);
}
static inline int better(const void *a, const void *b) { const Cand *x = (const Cand *)a, *y = (const Cand *)b; return x->score != y->score ? (x->score > y->score ? -1 : 1) : x->key < y->key ? -1 : x->key > y->key; }

#define RANKS 512
/* the first 6 bits after the leading one and the exponent, counted down from the best score */
static inline uint32_t rank_of(double g, double top) { uint64_t a, b; memcpy(&a, &g, 8); memcpy(&b, &top, 8); a = (b >> 46) - (a >> 46); return a < RANKS ? (uint32_t)a : RANKS - 1; }

#define GONE (1ull << 63)
static inline uint32_t part_of(uint64_t h, uint32_t parts) { return (uint32_t)(((h & 0xFFFFFFFFu) * parts) >> 32); }
static inline int refill(Side *s) {                                                  /* pairs that no longer occur are left out */
    Pair *old = s->pair; uint64_t m = s->mask + 1, live = 0, to = 8192;
    for (uint64_t j = 0; j < m; j++) live += old[j].count != 0;
    while (to < 3 * live + 16) to *= 2;
    if (!(s->pair = (Pair *)calloc(to, sizeof(Pair)))) { s->pair = old; return -1; }
    s->mask = to - 1; s->used = live;
    for (uint64_t j = 0; j < m; j++) if (old[j].count) { uint64_t g = spread64(old[j].key) >> 32 & s->mask; while (s->pair[g].key) g = (g + 1) & s->mask; s->pair[g] = old[j]; }
    free(old);
    return 0;
}
static inline void add_pair(Side *s, uint64_t key, uint64_t h, int32_t d) {
    h = h >> 32 & s->mask;
    while (s->pair[h].key && s->pair[h].key != key) h = (h + 1) & s->mask;
    if (s->pair[h].key) { s->pair[h].count += d; return; }
    s->pair[h] = (Pair){key, d};
    if (2 * ++s->used > s->mask && refill(s)) s->failed = 1;
}
/* part k holds the pairs whose hash belongs to it, of all texts: no table is shared and nothing has to be put together. First all are counted, later only what the merges changed */
static inline void count_part(void *arg, uint32_t k, int me) {
    Learn *l = (Learn *)arg; Side *s = &l->side[k]; uint32_t parts = (uint32_t)l->threads; (void)me;
    if (l->base == 256 && !l->batch) for (uint32_t d = 0; d < l->shards; d++) {
        const uint32_t *y = l->sym + l->from[d], n = l->n[d];
        for (uint32_t i = 0; i + 1 < n && !s->failed; i++) {
            if (y[i] & END) continue;
            uint64_t key = ((uint64_t)y[i] << 32 | (y[i + 1] & ~END)) + 1, h = spread64(key);
            if (part_of(h, parts) == k) add_pair(s, key, h, 1);
        }
    } else for (uint32_t j = 0; j < parts; j++) {
        const News *q = &l->side[j].news[k];
        for (uint64_t i = 0; i < q->n && !s->failed; i++) { uint64_t key = q->at[i] & ~GONE; add_pair(s, key, spread64(key), q->at[i] & GONE ? -1 : 1); }
    }
    s->cands = s->sum = 0; s->top = 0;
    for (uint64_t h = 0; h <= s->mask && !s->failed; h++) if (s->pair[h].count > 1) {
        double g = worth(l, s->pair[h].key, (uint32_t)s->pair[h].count);
        if (g <= 0) continue;
        if (s->cands == s->room) { Cand *q = (Cand *)realloc(s->cand, 2 * s->room * sizeof(Cand)); if (!q) { s->failed = 1; return; } s->cand = q; s->room *= 2; }
        s->cand[s->cands++] = (Cand){g, s->pair[h].key}; s->sum += (uint64_t)(g * 16);      /* whole numbers: the same sum in any order */
        if (g > s->top) s->top = g;
    }
}
static inline void lrn_tell(Learn *l, Side *s, uint32_t a, uint32_t b, uint64_t gone) {
    if (a == NONE || a & END) return;
    uint64_t key = ((uint64_t)a << 32 | (b & ~END)) + 1; News *q = &s->news[part_of(spread64(key), (uint32_t)l->threads)];
    if (q->n == q->room) { uint64_t m = q->room ? 2 * q->room : 1024, *at = (uint64_t *)realloc(q->at, 8 * m); if (!at) { s->failed = 1; return; } q->at = at; q->room = m; }
    q->at[q->n++] = key | gone;
}
static inline uint32_t *place(const Learn *l, uint64_t key) { uint32_t h = (uint32_t)(spread64(key) >> 32) & l->find_mask; while (l->find[h] != NONE && l->best[l->find[h]].key != key) h = (h + 1) & l->find_mask; return &l->find[h]; }
static inline void merge_part(void *arg, uint32_t d, int me) {                       /* from left to right: "aaa" is (aa)a */
    Learn *l = (Learn *)arg; Side *s = &l->side[me]; uint32_t *y = l->sym + l->from[d], n = l->n[d], w = 0, last = NONE; int fresh = 0;      /* last: what stood before, NONE after a merge, which has told of it */
    for (uint32_t i = 0; i < n; w++) {
        uint32_t a = y[i];
        if (!(a & END) && i + 1 < n && l->left[a]) {
            uint32_t b = y[i + 1], k = *place(l, ((uint64_t)a << 32 | (b & ~END)) + 1);
            if (k != NONE) {
                lrn_tell(l, s, last, a, GONE); lrn_tell(l, s, a, b, GONE);
                if (i + 2 < n) lrn_tell(l, s, b, y[i + 2], GONE);
                y[w] = (l->base + k) | (b & END); i += 2; s->hits[k]++; last = NONE; fresh = 1;
                if (w) lrn_tell(l, s, y[w - 1], y[w], 0);
                continue;
            }
        }
        last = y[w] = a; i++;
        if (w && fresh) lrn_tell(l, s, y[w - 1], a, 0);
        fresh = 0;
    }
    l->n[d] = w;
}

#define ROUNDS 4
typedef struct {
    const uint8_t *text; const uint64_t *ends; uint64_t *cut; uint32_t parts, many; const Price *p; float *cost[MOST]; uint32_t *from[MOST], *uses[MOST]; const uint32_t *len; const uint64_t *off; const uint8_t *pool;
    const double *now; double share; Cand *gain; int failed;
} Again;
static inline void again_part(void *arg, uint32_t d, int me) {                       /* the cheapest split of some texts, counted */
    Again *q = (Again *)arg; float *cost = q->cost[me]; uint32_t *from = q->from[me], *uses = q->uses[me];
    for (uint64_t r = q->cut[d]; r < q->cut[d + 1]; r++) for (uint64_t at = r ? q->ends[r - 1] : 0; at < q->ends[r];) {
        uint64_t m = q->ends[r] - at < PIECE ? q->ends[r] - at : PIECE, k = m;
        if (cheapest(q->p, q->text + at, m, cost, from, NONE, 0) < 0) { v9_atomic_store_i32(&q->failed, 1); return; }
        while (k) { uses[from[k]]++; k -= q->len[from[k]]; }
        at += m;
    }
}
static inline double gain_of(const Again *q, uint32_t k, int me) {                   /* bits that entry k saves, compared with the cheapest way to write it with others */
    return q->now[k] * q->share * (cheapest(q->p, q->pool + q->off[k], q->len[k], q->cost[me], q->from[me], k, 0) - q->p->bits[k]) - entry_bits(q->len[k]);
}
static inline void gain_part(void *arg, uint32_t d, int me) {
    Again *q = (Again *)arg;
    for (uint32_t k = 256 + 64 * d; k < q->many && k < 320 + 64 * d; k++) if (q->now[k] >= 0) q->gain[k].score = -gain_of(q, k, me);
}

int64_t v5_words_learn(const uint8_t *text, const uint64_t *ends, uint64_t rows, double share, const uint8_t seen[256], uint32_t most, int threads, const uint8_t *const *models, const uint64_t *sizes, const double *parts, uint32_t given, uint8_t **out) {
    uint64_t n = rows ? ends[rows - 1] : 0, *off = NULL, *cut = NULL; int64_t size = -1; Learn L = {0}, *l = &L; Again G = {0}, *g = &G;
    uint32_t *from_a = NULL, *from_b = NULL, count = 256; uint8_t *pool = NULL, *right = NULL; float *bits = NULL; Entry *e = NULL; Trie t = {0}; Cand *all = NULL, *gain = NULL; uint64_t room = 0;
    *out = NULL;
    if (n < 2 || n >= 1u << 28 || most < 256) return 0;
    if (most > 65536) most = 65536;
    threads = threads < 1 ? 1 : threads > MOST ? MOST : threads;
    if (n < 1u << 14) threads = 1;
    uint64_t wide = 256;
    for (uint32_t k = 0; k < given; k++) { if (sizes[k] < 8) return 0; wide += g32(models[k]); }
    if (given > 64 || wide > 1u << 23) return 0;
    uint32_t grow = given ? (uint32_t)wide : 2 * most + 256;                                           /* more than wanted: the split drops those that other entries replace */
    l->share = share; l->threads = threads; l->total = (double)n; l->base = 256;
#define MAKE(p, type, count) if (!((p) = (type *)malloc((count) * sizeof(type)))) goto done
    MAKE(l->sym, uint32_t, n); MAKE(l->uses, double, grow); MAKE(l->len, uint32_t, grow); MAKE(from_a, uint32_t, grow); MAKE(from_b, uint32_t, grow); MAKE(l->left, uint8_t, grow); MAKE(right, uint8_t, grow);
    MAKE(l->find, uint32_t, 1u << 18); MAKE(l->best, Cand, 1u << 16); MAKE(cut, uint64_t, SHARDS + 1);
    for (int k = 0; k < threads; k++) { Side *s = &l->side[k]; s->mask = (1u << 13) - 1; s->room = 1024; if (!(s->pair = (Pair *)calloc(s->mask + 1, sizeof(Pair)))) goto done; MAKE(s->cand, Cand, s->room); MAKE(s->hits, uint32_t, 1u << 16); }
    for (uint32_t k = 0; k < 256; k++) { l->uses[k] = 0; l->len[k] = 1; }
    for (uint64_t r = 0, i = 0; r < rows; r++) { for (; i < ends[r]; i++) { l->sym[i] = text[i]; l->uses[text[i]]++; } if (i) l->sym[i - 1] |= END; }
    l->shards = n < SHARDS ? 1 : SHARDS; cut[0] = 0;
    for (uint32_t d = 0; d < l->shards; d++) {                                /* equal parts of the text; for the split, whole rows */
        l->from[d] = (uint32_t)(n * d / l->shards); l->n[d] = (uint32_t)(n * (d + 1) / l->shards) - l->from[d];
        uint64_t a = cut[d], z = rows, want = n * (d + 1) / l->shards;
        while (a < z) { uint64_t mid = (a + z) / 2; if (ends[mid] < want) a = mid + 1; else z = mid; }
        cut[d + 1] = d + 1 == l->shards ? rows : a < rows ? a + 1 : rows;
    }
    if (!(l->f = nl_table())) goto done;
    MAKE(l->lost, double, LOST);
    while (!given && count < grow) {
        uint64_t sum = 0, have = 0, at[RANKS + 1] = {0}; double top = 0, least;
        for (uint32_t k = 0; k < LOST; k++) l->lost[k] = nl(l->total) - nl(l->total - k);
        spread_work(threads, (uint32_t)threads, count_part, l);
        for (int k = 0; k < threads; k++) for (int j = 0; j < threads; j++) l->side[k].news[j].n = 0;
        for (int k = 0; k < threads; k++) { if (l->side[k].failed) goto done; sum += l->side[k].sum; if (l->side[k].top > top) top = l->side[k].top; }
        if (!sum || (double)sum < .032 * l->total * share) break;             /* all that is left saves next to nothing */
        least = (n < 1u << 18 ? .1 : .03) * top;
        /* into ranks by score; each is sorted only when its turn comes, and most never do */
        for (int k = 0; k < threads; k++) for (uint64_t j = 0; j < l->side[k].cands; j++) { double g = l->side[k].cand[j].score; if (g > least) at[rank_of(g, top) + 1]++; }
        for (int k = 0; k < RANKS; k++) at[k + 1] += at[k];
        have = at[RANKS];
        if (have > room) { free(all); room = 2 * have; MAKE(all, Cand, room); }
        for (int k = 0; k < threads; k++) for (uint64_t j = 0; j < l->side[k].cands; j++) { Cand c = l->side[k].cand[j]; if (c.score > least) all[at[rank_of(c.score, top)]++] = c; }      /* now at[k] is where rank k ends */
        memset(l->left, 0, count); memset(right, 0, count);
        uint32_t limit = count / 8 + 8;
        if (limit > grow - count) limit = grow - count;
        if (limit > 1u << 16) limit = 1u << 16;
        l->batch = 0; l->base = count;
        for (uint64_t k = 0, rank = 0, sorted = 0; k < have && l->batch < limit; k++) {       /* an entry is the left or the right side of merges in one round, never both, so no two of them want the same place */
            while (k >= sorted) { if (at[rank] > sorted) { qsort(all + sorted, at[rank] - sorted, sizeof(Cand), better); sorted = at[rank]; } rank++; }
            uint32_t a = (uint32_t)((all[k].key - 1) >> 32), b = (uint32_t)(all[k].key - 1);
            if (right[a] || l->left[b] || (a == b && (l->left[a] || right[a]))) continue;
            l->left[a] = 1; right[b] = 1;
            l->best[l->batch++] = all[k];
        }
        for (l->find_mask = 63; l->find_mask < 3 * l->batch; l->find_mask = 2 * l->find_mask + 1) ;
        memset(l->find, 255, 4ull * (l->find_mask + 1));
        for (uint32_t k = 0; k < l->batch; k++) *place(l, l->best[k].key) = k;
        for (int k = 0; k < threads; k++) memset(l->side[k].hits, 0, 4ull * l->batch);
        spread_work(threads, l->shards, merge_part, l);
        for (int k = 0; k < threads; k++) if (l->side[k].failed) goto done;
        for (uint32_t k = 0; k < l->batch; k++) {
            uint32_t a = (uint32_t)((l->best[k].key - 1) >> 32), b = (uint32_t)(l->best[k].key - 1); double hits = 0;
            for (int j = 0; j < threads; j++) hits += l->side[j].hits[k];
            from_a[count] = a; from_b[count] = b; l->len[count] = l->len[a] + l->len[b]; l->uses[count++] = hits; l->uses[a] -= hits; l->uses[b] -= hits; l->total -= hits;
        }
    }
    uint64_t total = 0;
    if (given) {                                                              /* the entries of other vocabularies instead of merges: each once, as often used as in all of them together */
        for (uint32_t k = 0; k < given; k++) total += sizes[k];
        MAKE(pool, uint8_t, total + 257); MAKE(off, uint64_t, grow + 1ull);
        if (trie_open(&t, grow)) goto done;
        for (uint32_t k = 0; k < 256; k++) { pool[k] = (uint8_t)k; off[k] = k; l->uses[k] = 0; if (trie_add(&t, pool + k, 1, k)) goto done; }
        total = 256;
        for (uint32_t j = 0; j < given; j++) {
            V5Words w;
            if (v5w_open(models[j], sizes[j], &w)) { size = 0; goto done; }
            for (uint32_t k = 0; k < w.count; k++) {
                const uint8_t *s = w.text + w.at[k]; uint32_t m = g16(w.len + 2 * k), node = trie_find(&t, s, m); double u = parts[j] * n * w.freq[k] / (1u << w.in[w.of[k]].bits);
                if (node && t.entry[node]) { l->uses[t.entry[node] - 1] += u; continue; }
                memcpy(pool + total, s, m); off[count] = total; total += m; l->len[count] = m; l->uses[count] = u;
                if (trie_add(&t, s, m, count++)) { v5w_close(&w); goto done; }
            }
            v5w_close(&w);
        }
    }
    if (count == 256) { size = 0; goto done; }

    uint32_t many = count;                                                    /* the text of every entry */
    if (!given) {
        MAKE(off, uint64_t, many + 1ull);
        for (uint32_t k = 0; k < many; k++) { off[k] = total; total += l->len[k]; }
        if (total > 1u << 26) { size = 0; goto done; }
        MAKE(pool, uint8_t, total + 1);
        for (uint32_t k = 0; k < many; k++) {
            if (k < 256) { pool[off[k]] = (uint8_t)k; continue; }
            memcpy(pool + off[k], pool + off[from_a[k]], l->len[from_a[k]]); memcpy(pool + off[k] + l->len[from_a[k]], pool + off[from_b[k]], l->len[from_b[k]]);
        }
    }
    MAKE(bits, float, many); MAKE(e, Entry, many); MAKE(gain, Cand, many);
    for (int k = 0; k < threads; k++) { MAKE(g->cost[k], float, WORK); MAKE(g->from[k], uint32_t, WORK); MAKE(g->uses[k], uint32_t, many); }
    for (uint32_t k = 0; k < many; k++) {
        if (k < 256 && !seen[k]) l->uses[k] = -1;                             /* < 0: not an entry */
        else if (k >= 256 && l->uses[k] <= 0) l->uses[k] = .3;                /* a part of longer ones; the split may find uses for it */
    }
    Price price = {&t, bits, NULL, NULL, 1};
    g->text = text; g->ends = ends; g->cut = cut; g->many = many; g->p = &price; g->len = l->len; g->off = off; g->pool = pool; g->now = l->uses; g->share = share; g->gain = gain;
    for (int round = 0; round < ROUNDS; round++) {
        double N = 0; uint32_t live = 0;
        for (uint32_t k = 0; k < many; k++) if (l->uses[k] >= 0) { N += l->uses[k] > .3 ? l->uses[k] : .3; live++; }
        trie_free(&t);
        if (trie_open(&t, live)) goto done;
        for (uint32_t k = 0; k < many; k++) if (l->uses[k] >= 0) { bits[k] = (float)log2(N / (l->uses[k] > .3 ? l->uses[k] : .3)); if (trie_add(&t, pool + off[k], l->len[k], k)) goto done; }
        if (round) {                                                          /* entries that save less than they cost go, the least useful first; what used them uses their parts from then on */
            uint32_t m = 0, gone = 0, left = live;
            spread_work(threads, (many - 256 + 63) / 64, gain_part, g);
            for (uint32_t k = 256; k < many; k++) if (l->uses[k] >= 0) gain[m++] = (Cand){gain[k].score, k};
            qsort(gain, m, sizeof *gain, better);
            for (uint32_t j = 0; j < m; j++) {
                uint32_t k = (uint32_t)gain[j].key; int over = left > most;
                if (gain[j].score < 0 && !over) { if (round > 1) break; continue; }
                double now = gain_of(g, k, 0);
                if (!over && now > 0) continue;                               /* it took over from one that is gone */
                for (uint32_t q = l->len[k], *from = g->from[0]; q; q -= l->len[from[q]]) l->uses[from[q]] += l->uses[k];
                trie_drop(&t, pool + off[k], l->len[k]);
                l->uses[k] = -1; gone++; left--;
            }
            if (round == ROUNDS - 1 && !gone) break;
        }
        for (int k = 0; k < threads; k++) memset(g->uses[k], 0, 4ull * many);
        spread_work(threads, l->shards, again_part, g);
        if (g->failed) goto done;
        for (uint32_t k = 0; k < many; k++) if (l->uses[k] >= 0) { l->uses[k] = 0; for (int j = 0; j < threads; j++) l->uses[k] += g->uses[j][k]; }
    }
    uint32_t live = 0;
    for (uint32_t k = 0; k < many; k++) if (l->uses[k] > 0 || (k < 256 && l->uses[k] >= 0)) e[live++] = (Entry){pool + off[k], l->len[k], l->uses[k] > .01 ? l->uses[k] : .01, 0, 0};
    size = put_plain(e, live, out);
done:
    for (int k = 0; k < threads; k++) { free(l->side[k].pair); free(l->side[k].cand); free(l->side[k].hits); for (int j = 0; j < threads; j++) free(l->side[k].news[j].at); free(g->cost[k]); free(g->from[k]); free(g->uses[k]); }
    free(l->sym); free(l->f); free(l->lost); free(l->uses); free(l->len); free(l->left); free(l->find); free(l->best); free(right); free(from_a); free(from_b); free(cut); free(all); free(gain);
    free(off); free(pool); free(bits); free(e); trie_free(&t);
    return size;
}
#undef NONE
#undef FULL
#undef LONGEST
#undef SLOTS
#undef CODES
#undef STEP
#undef FAST
#undef SAFE
#undef ID
#undef MOST
#undef LANES
#undef STEPS
#undef MEET
#undef ASK
#undef TAKE
#undef PIECE
#undef WORK
#undef BACK
#undef SEEN
#undef FEW
#undef STRIDE
#undef WIDE
#undef TRIES
#undef SHARDS
#undef LOST
#undef END
#undef RANKS
#undef GONE
#undef ROUNDS
#undef MAKE
