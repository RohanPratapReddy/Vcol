/* Byte stream entropy coding: stored, zstd, a Huffman tree and Markov chains. vent_compress picks the smallest of what it may try.
 *
 * Blob: u8 method | u64 raw_len | payload.
 *   huffman: 128 bytes of 4 bit code lengths (canonical code, at most 12 bits), then the code bits, lowest bit first.
 *   palette: u8 unit width (1..4) | u8 units - 1 | the distinct units | one index per unit, 0..8 bits each, lowest bit first
 *   | the raw_len % width tail bytes. For data with at most 256 distinct units (flat bitmaps, silence, padding).
 *   markov1 / markov2: a binary range coder whose probabilities come from a Markov chain over the previous one or two bytes
 *   (two bytes are hashed into 4096 states). The model is learned while coding, so there are no tables to store. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>
#include "entropy.h"

#define API __attribute__((visibility("default")))
#define HEAD 9
#define HBITS 12

/* ---------- Huffman ---------- */

/* code lengths from a Huffman tree; counts are flattened until no code is longer than HBITS */
static void huff_lengths(const uint64_t freq[256], uint8_t len[256]) {
    uint64_t f[256]; memcpy(f, freq, sizeof(f));
    for (;;) {
        uint64_t w[511]; int parent[511], heap[256], n = 0, nodes = 256;
        memset(len, 0, 256);
        for (int s = 0; s < 256; s++) {
            if (!f[s]) continue;
            w[s] = f[s];
            int i = n++;
            while (i && w[heap[(i - 1) / 2]] > w[s]) { heap[i] = heap[(i - 1) / 2]; i = (i - 1) / 2; }
            heap[i] = s;
        }
        if (n == 0) return;
        if (n == 1) { len[heap[0]] = 1; return; }
        while (n > 1) {
            int two[2];
            for (int k = 0; k < 2; k++) {      /* pop the lightest node */
                two[k] = heap[0];
                int last = heap[--n], i = 0;
                for (;;) {
                    int c = 2 * i + 1;
                    if (c >= n) break;
                    if (c + 1 < n && w[heap[c + 1]] < w[heap[c]]) c++;
                    if (w[heap[c]] >= w[last]) break;
                    heap[i] = heap[c]; i = c;
                }
                if (n) heap[i] = last;
            }
            w[nodes] = w[two[0]] + w[two[1]]; parent[two[0]] = parent[two[1]] = nodes;
            int i = n++;
            while (i && w[heap[(i - 1) / 2]] > w[nodes]) { heap[i] = heap[(i - 1) / 2]; i = (i - 1) / 2; }
            heap[i] = nodes++;
        }
        int deepest = 0;
        for (int s = 0; s < 256; s++) {
            if (!f[s]) continue;
            int d = 0; for (int at = s; at != nodes - 1; at = parent[at]) d++;
            len[s] = (uint8_t)d; if (d > deepest) deepest = d;
        }
        if (deepest <= HBITS) return;
        for (int s = 0; s < 256; s++) if (f[s]) f[s] = (f[s] + 1) / 2;
    }
}

/* canonical codes, bit reversed for an LSB first stream; -1 if the lengths over-fill the code space */
static int huff_codes(const uint8_t len[256], uint16_t code[256]) {
    uint32_t count[HBITS + 1] = {0}, next[HBITS + 1] = {0}, c = 0, space = 0;
    for (int s = 0; s < 256; s++) { if (len[s] > HBITS) return -1; if (len[s]) { count[len[s]]++; space += 1u << (HBITS - len[s]); } }
    if (space > (1u << HBITS)) return -1;
    for (int b = 1; b <= HBITS; b++) { c = (c + count[b - 1]) << 1; next[b] = c; }
    for (int s = 0; s < 256; s++) {
        if (!len[s]) continue;
        uint32_t v = next[len[s]]++, r = 0;
        for (int b = 0; b < len[s]; b++) r |= ((v >> b) & 1u) << (len[s] - 1 - b);
        code[s] = (uint16_t)r;
    }
    return 0;
}

/* returns the payload size, or 0 if it would not be under cap */
static size_t huff_encode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    uint64_t freq[256] = {0}; uint8_t len[256]; uint16_t code[256];
    for (size_t i = 0; i < n; i++) freq[src[i]]++;
    huff_lengths(freq, len);
    huff_codes(len, code);
    uint64_t bits = 0; for (int s = 0; s < 256; s++) bits += freq[s] * len[s];
    size_t need = 128 + (size_t)((bits + 7) / 8);
    if (need >= cap) return 0;
    for (int s = 0; s < 128; s++) dst[s] = (uint8_t)(len[2 * s] | (len[2 * s + 1] << 4));
    uint8_t *p = dst + 128; uint64_t acc = 0; int fill = 0;
    for (size_t i = 0; i < n; i++) {
        acc |= (uint64_t)code[src[i]] << fill; fill += len[src[i]];
        while (fill >= 8) { *p++ = (uint8_t)acc; acc >>= 8; fill -= 8; }
    }
    if (fill) *p++ = (uint8_t)acc;
    return need;
}

static int huff_decode(const uint8_t *src, size_t n, uint8_t *out, size_t raw) {
    uint8_t len[256]; uint16_t code[256], table[1 << HBITS];
    if (n < 128) return VENT_FORMAT;
    for (int s = 0; s < 128; s++) { len[2 * s] = src[s] & 15; len[2 * s + 1] = src[s] >> 4; }
    if (huff_codes(len, code)) return VENT_FORMAT;
    memset(table, 0, sizeof(table));                       /* entry = symbol << 4 | length; 0 = no such code */
    for (int s = 0; s < 256; s++)
        if (len[s]) for (uint32_t v = code[s]; v < (1u << HBITS); v += 1u << len[s]) table[v] = (uint16_t)((s << 4) | len[s]);
    const uint8_t *p = src + 128, *end = src + n; uint64_t acc = 0; int fill = 0;
    for (size_t i = 0; i < raw; i++) {
        while (fill <= 56 && p < end) { acc |= (uint64_t)*p++ << fill; fill += 8; }
        uint16_t e = table[acc & ((1u << HBITS) - 1)];
        int l = e & 15;
        if (!l || l > fill) return VENT_FORMAT;
        out[i] = (uint8_t)(e >> 4); acc >>= l; fill -= l;
    }
    return p == end && fill < 8 ? VENT_OK : VENT_FORMAT;
}

/* ---------- palette: distinct units and one small index each ---------- */

static int index_bits(unsigned n) { int b = 0; while ((1u << b) < n) b++; return b; }

static size_t palette_encode(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    size_t best = 0;
    uint8_t *ids = malloc(n ? n : 1), *out = malloc(cap ? cap : 1);
    if (!ids || !out) { free(ids); free(out); return 0; }
    for (unsigned w = 1; w <= 4; w++) {
        size_t units = n / w, tail = n % w;
        if (!units) break;
        uint32_t values[256], keys[1024]; int slot[1024]; unsigned count = 0; size_t i;
        memset(slot, -1, sizeof(slot));
        for (i = 0; i < units; i++) {
            uint32_t v = 0; memcpy(&v, src + i * w, w);
            unsigned h = (v * 2654435761u) >> 22;
            while (slot[h] >= 0 && keys[h] != v) h = (h + 1) & 1023;
            if (slot[h] < 0) { if (count == 256) break; keys[h] = v; values[count] = v; slot[h] = (int)count++; }
            ids[i] = (uint8_t)slot[h];
        }
        if (i < units) continue;                       /* more than 256 distinct units of this width */
        int bits = index_bits(count);
        size_t need = 2 + (size_t)count * w + (units * (size_t)bits + 7) / 8 + tail;
        if (need >= cap || (best && need >= best)) continue;
        uint8_t *p = out;
        *p++ = (uint8_t)w; *p++ = (uint8_t)(count - 1);
        for (unsigned k = 0; k < count; k++, p += w) memcpy(p, &values[k], w);
        uint32_t acc = 0; int fill = 0;
        for (i = 0; i < units; i++) {
            acc |= (uint32_t)ids[i] << fill; fill += bits;
            while (fill >= 8) { *p++ = (uint8_t)acc; acc >>= 8; fill -= 8; }
        }
        if (fill) *p++ = (uint8_t)acc;
        memcpy(p, src + units * w, tail);
        memcpy(dst, out, need); best = need;
    }
    free(ids); free(out);
    return best;
}

static int palette_decode(const uint8_t *src, size_t n, uint8_t *out, size_t raw) {
    if (n < 2 || src[0] < 1 || src[0] > 4) return VENT_FORMAT;
    size_t w = src[0], count = (size_t)src[1] + 1, units = raw / w, tail = raw % w;
    int bits = index_bits((unsigned)count);
    if (n != 2 + count * w + (units * (size_t)bits + 7) / 8 + tail) return VENT_FORMAT;
    const uint8_t *values = src + 2, *p = values + count * w;
    uint32_t acc = 0; int fill = 0;
    for (size_t i = 0; i < units; i++) {
        while (fill < bits) { acc |= (uint32_t)*p++ << fill; fill += 8; }
        uint32_t id = acc & ((1u << bits) - 1);
        if (id >= count) return VENT_FORMAT;
        memcpy(out + i * w, values + id * w, w);
        acc >>= bits; fill -= bits;
    }
    memcpy(out + units * w, src + n - tail, tail);
    return VENT_OK;
}

/* ---------- content defined chunking ---------- */

API size_t vent_cut(const uint8_t *src, size_t n, size_t min_size, size_t avg_size, size_t max_size, uint64_t *ends) {
    uint64_t gear[256], x = 0x9E3779B97F4A7C15ull, mask = 1;
    for (int i = 0; i < 256; i++) { x += 0x9E3779B97F4A7C15ull; uint64_t z = x; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; gear[i] = z ^ (z >> 31); }
    if (min_size < 64) min_size = 64;
    if (max_size < min_size) max_size = min_size;
    while (mask < avg_size && mask < (1ull << 40)) mask <<= 1;
    mask = (mask - 1) << 24;                            /* high bits: they depend on the last 40 or more bytes */
    size_t count = 0, start = 0;
    while (start < n) {
        size_t end = n - start > max_size ? start + max_size : n, i = start;
        uint64_t h = 0;
        while (i < end) { h = (h << 1) + gear[src[i++]]; if (i - start >= min_size && !(h & mask)) break; }
        ends[count++] = i; start = i;
    }
    return count;
}

/* ---------- Markov chain + binary range coder ---------- */

#define STATES1 256
#define STATES2 4096

static uint32_t markov_state(int order, uint8_t p1, uint8_t p2) {
    return order == 1 ? p1 : (uint32_t)(((uint32_t)p1 | ((uint32_t)p2 << 8)) * 2654435761u) >> 20;
}

/* each state holds a tree of 255 bit probabilities (chance of a 0, out of 65536) */
static uint16_t *markov_new(int order) {
    size_t n = (size_t)(order == 1 ? STATES1 : STATES2) * 256;
    uint16_t *p = malloc(n * sizeof(uint16_t));
    if (p) for (size_t i = 0; i < n; i++) p[i] = 32768;
    return p;
}

typedef struct { uint64_t low; uint32_t range; uint8_t cache; uint64_t pending; uint8_t *p, *end; int full; } Enc;

static void enc_shift(Enc *e) {
    if ((uint32_t)e->low < 0xFF000000u || (e->low >> 32)) {
        uint8_t byte = e->cache;
        do {
            if (e->p < e->end) *e->p++ = (uint8_t)(byte + (e->low >> 32)); else e->full = 1;
            byte = 0xFF;
        } while (--e->pending);
        e->cache = (uint8_t)(e->low >> 24);
    }
    e->pending++;
    e->low = (e->low << 8) & 0xFFFFFFFFu;
}

/* adaptation is fast while a state is new and slower once it has seen data */
static inline void adapt(uint16_t *p, int bit) {
    int d = (int)((bit ? 0 : 65535) - *p);
    int shift = *p > 4096 && *p < 61440 ? 4 : 6;
    *p = (uint16_t)(*p + d / (1 << shift));
    if (*p < 32) *p = 32;
    if (*p > 65503) *p = 65503;
}

static size_t markov_encode(const uint8_t *src, size_t n, int order, uint8_t *dst, size_t cap) {
    uint16_t *prob = markov_new(order);
    if (!prob) return 0;
    Enc e = {0, 0xFFFFFFFFu, 0, 1, dst, dst + cap, 0};
    uint8_t p1 = 0, p2 = 0;
    for (size_t i = 0; i < n && !e.full; i++) {
        uint16_t *tree = prob + (size_t)markov_state(order, p1, p2) * 256;
        unsigned node = 1;
        for (int b = 7; b >= 0; b--) {
            int bit = (src[i] >> b) & 1;
            uint32_t bound = (e.range >> 16) * tree[node];
            if (bit) { e.low += bound; e.range -= bound; } else e.range = bound;
            adapt(&tree[node], bit);
            node = 2 * node + (unsigned)bit;
            while (e.range < (1u << 24)) { e.range <<= 8; enc_shift(&e); }
        }
        p2 = p1; p1 = src[i];
    }
    for (int i = 0; i < 5; i++) enc_shift(&e);
    free(prob);
    return e.full || e.p >= e.end ? 0 : (size_t)(e.p - dst);
}

static int markov_decode(const uint8_t *src, size_t n, int order, uint8_t *out, size_t raw) {
    if (n < 5 || src[0] != 0) return VENT_FORMAT;
    uint16_t *prob = markov_new(order);
    if (!prob) return VENT_MEM;
    const uint8_t *p = src + 1, *end = src + n;
    uint32_t code = 0, range = 0xFFFFFFFFu; int over = 0;
    for (int i = 0; i < 4; i++) code = (code << 8) | *p++;
    uint8_t p1 = 0, p2 = 0;
    for (size_t i = 0; i < raw && !over; i++) {
        uint16_t *tree = prob + (size_t)markov_state(order, p1, p2) * 256;
        unsigned node = 1;
        while (node < 256) {
            uint32_t bound = (range >> 16) * tree[node];
            int bit = code >= bound;
            if (bit) { code -= bound; range -= bound; } else range = bound;
            adapt(&tree[node], bit);
            node = 2 * node + (unsigned)bit;
            while (range < (1u << 24)) {
                range <<= 8;
                if (p < end) code = (code << 8) | *p++; else over = 1;
            }
        }
        p2 = p1; p1 = out[i] = (uint8_t)node;
    }
    free(prob);
    return !over && p == end ? VENT_OK : VENT_FORMAT;
}

/* ---------- container ---------- */

API void vent_free(void *p) { free(p); }

API int vent_compress(const uint8_t *src, size_t n, int method, int level, uint8_t **out, size_t *out_len) {
    if ((!src && n) || !out || !out_len || method < VENT_AUTO || method > VENT_PALETTE || n > ((size_t)1 << 32)) return VENT_ARG;
    size_t cap = n + HEAD + 1;
    uint8_t *best = malloc(cap), *tmp = malloc(cap);
    if (!best || !tmp) { free(best); free(tmp); return VENT_MEM; }
    size_t size = n; int chosen = VENT_STORED;                 /* stored is always available */
    if (n) memcpy(best + HEAD, src, n);
    for (int m = VENT_ZSTD; m <= VENT_PALETTE && n; m++) {   /* a tie keeps the earlier, faster method */
        if (method != VENT_AUTO && method != m) continue;
        size_t got = 0;
        if (m == VENT_ZSTD) { got = ZSTD_compress(tmp + HEAD, n, src, n, level <= 0 ? 9 : level > 19 ? 19 : level); if (ZSTD_isError(got)) got = 0; }
        else if (m == VENT_HUFFMAN) got = huff_encode(src, n, tmp + HEAD, n);
        else if (m == VENT_PALETTE) got = palette_encode(src, n, tmp + HEAD, n);
        else got = markov_encode(src, n, m == VENT_MARKOV1 ? 1 : 2, tmp + HEAD, n);
        if (got && got < size) { uint8_t *t = best; best = tmp; tmp = t; size = got; chosen = m; }
    }
    uint64_t raw = n;
    best[0] = (uint8_t)chosen; memcpy(best + 1, &raw, 8);
    free(tmp);
    *out = best; *out_len = HEAD + size;
    return VENT_OK;
}

API int vent_size(const uint8_t *blob, size_t len, uint64_t *raw) {
    if (!blob || len < HEAD || blob[0] < VENT_STORED || blob[0] > VENT_PALETTE) return VENT_FORMAT;
    memcpy(raw, blob + 1, 8);
    return VENT_OK;
}

/* out_len must equal the blob's raw length */
API int vent_decompress(const uint8_t *blob, size_t len, uint8_t *out, size_t out_len) {
    uint64_t raw;
    if (vent_size(blob, len, &raw) || raw != out_len || (!out && out_len)) return VENT_FORMAT;
    const uint8_t *p = blob + HEAD; size_t n = len - HEAD;
    if (!raw) return n == 0 && blob[0] == VENT_STORED ? VENT_OK : VENT_FORMAT;
    switch (blob[0]) {
    case VENT_STORED: if (n != raw) return VENT_FORMAT; memcpy(out, p, n); return VENT_OK;
    case VENT_ZSTD: return ZSTD_getFrameContentSize(p, n) == raw && ZSTD_decompress(out, out_len, p, n) == raw ? VENT_OK : VENT_FORMAT;
    case VENT_HUFFMAN: return huff_decode(p, n, out, out_len);
    case VENT_MARKOV1: return markov_decode(p, n, 1, out, out_len);
    case VENT_MARKOV2: return markov_decode(p, n, 2, out, out_len);
    default: return palette_decode(p, n, out, out_len);
    }
}
