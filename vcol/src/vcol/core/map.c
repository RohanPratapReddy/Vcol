/* core/map.c: a hash map of byte keys, for names, values and rows. Part of vcol.c, which includes it. */

/* ---------------------------------------------------------------- a seeded hash map of byte keys
 * Entries are numbered 0, 1, 2 ... in the order they were added; the map keeps its own copy of every key.
 * The seed is random, so keys from a file or a user cannot be chosen to fall into one chain; a hash only finds
 * candidates, equality is always decided by comparing the bytes. Open addressing, power-of-two table, load <= 0.65. */
typedef struct {
    uint64_t seed, cap, n;           /* cap: slots (0 or a power of two) */
    uint64_t *sh; uint32_t *si;      /* per slot: hash | 1 (0 = empty), entry number */
    uint8_t *kb; uint64_t kn, kcap;  /* the bytes of all keys */
    uint64_t *ko; uint64_t ocap;     /* entry e is kb[ko[e] .. ko[e + 1]) */
} W5Map;
static inline uint64_t w5map_hash(uint64_t seed, const uint8_t *p, uint64_t n) {
    uint64_t h = mix64(seed ^ (n * 0x9E3779B97F4A7C15ull)), i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, p + i, 8); h = mix64(h ^ w); }
    if (i < n) { uint64_t w = 0; memcpy(&w, p + i, (size_t)(n - i)); h = mix64(h ^ w ^ 0xFF51AFD7ED558CCDull); }
    return mix64(h ^ seed) | 1;
}
static inline void w5map_init(W5Map *m) {
    memset(m, 0, sizeof *m);
    uint8_t r[8];
    if (v9_random_bytes(r, 8) == 0) memcpy(&m->seed, r, 8);
    else m->seed = mix64((uint64_t)(uintptr_t)m ^ (uint64_t)time(NULL));   /* no random bytes: still not known in advance */
}
static inline void w5map_free(W5Map *m) { free(m->sh); free(m->si); free(m->kb); free(m->ko); memset(m, 0, sizeof *m); }
static inline int64_t w5map_find_h(const W5Map *m, const uint8_t *k, uint64_t n, uint64_t h) {
    if (!m->cap) return -1;
    for (uint64_t at = h & (m->cap - 1); m->sh[at]; at = (at + 1) & (m->cap - 1))
        if (m->sh[at] == h) { uint32_t e = m->si[at]; uint64_t l = m->ko[e + 1] - m->ko[e]; if (l == n && (!n || !memcmp(m->kb + m->ko[e], k, (size_t)n))) return e; }
    return -1;
}
static inline int64_t w5map_get(const W5Map *m, const void *k, uint64_t n) { return m->n ? w5map_find_h(m, (const uint8_t *)k, n, w5map_hash(m->seed, (const uint8_t *)k, n)) : -1; }
/* the entry of key k, added when it is not there (*added = 1) */
static inline uint64_t w5map_put(W5Map *m, const void *key, uint64_t n, int *added) {
    const uint8_t *k = (const uint8_t *)key;
    uint64_t h = w5map_hash(m->seed, k, n);
    int64_t e = w5map_find_h(m, k, n, h);
    if (added) *added = e < 0;
    if (e >= 0) return (uint64_t)e;
    if (m->n >= 0xFFFFFFFEu) abort();                       /* entry numbers are 32 bits */
    if ((m->n + 1) * 20 > m->cap * 13) {                    /* keep the load at or below 0.65 */
        uint64_t nc = m->cap ? m->cap * 2 : 64;
        uint64_t *sh = (uint64_t *)calloc((size_t)nc, 8); uint32_t *si = (uint32_t *)malloc((size_t)nc * 4);
        if (!sh || !si) abort();
        for (uint64_t s = 0; s < m->cap; s++) if (m->sh[s]) { uint64_t at = m->sh[s] & (nc - 1); while (sh[at]) at = (at + 1) & (nc - 1); sh[at] = m->sh[s]; si[at] = m->si[s]; }
        free(m->sh); free(m->si); m->sh = sh; m->si = si; m->cap = nc;
    }
    if (m->kn + n > m->kcap) { m->kcap = (m->kn + n) * 2 + 256; m->kb = (uint8_t *)realloc(m->kb, (size_t)m->kcap); if (!m->kb) abort(); }
    if (m->n + 2 > m->ocap) { m->ocap = (m->n + 2) * 2; m->ko = (uint64_t *)realloc(m->ko, (size_t)m->ocap * 8); if (!m->ko) abort(); }
    if (!m->n) m->ko[0] = 0;
    if (n) memcpy(m->kb + m->kn, k, (size_t)n);
    m->kn += n; m->ko[m->n + 1] = m->kn;
    uint64_t at = h & (m->cap - 1);
    while (m->sh[at]) at = (at + 1) & (m->cap - 1);
    m->sh[at] = h; m->si[at] = (uint32_t)m->n;
    return m->n++;
}
#define W5_MANY_NAMES 128                                            /* with fewer names it is quicker to compare them all */
