/* algo/deflate.c: packed streams inside zip, docx, xlsx, jar, gz, png and pdf: found, unpacked, and later packed again to exactly the same bytes (design section 6; archive.h part 8). To
 * be included by vcol.c before archive.c; compiled by itself it is empty.
 * STATE: compiled and tested 2026-12-25 in .dmp/.compressions/archive_test. Part of vcol.c since 2026-12-26, not compiled there yet; archive.c calls it. The settings gave the bytes of zlib 1.3.1 in more than 60,000 made cases; all 334 streams of office files, all 3,000 of
 *   PNG files and 26 files of gzip, pigz, 7-Zip and zopfli came back by choices.
 *
 * WHY A PACKER OF ITS OWN and not deflate() of zlib: a recipe is only a few settings, and what they give has to be the same in ten years and on every machine. But zlib-ng (Fedora and
 *   others), the zlib of Apple, Cloudflare and Intel give other bytes for the same settings. With them an archive could not be unpacked again. So the packer below is part of the format: it
 *   makes the bytes that zlib 1.3.1 makes when it gets the whole input at once and is finished once. It must never change, not even to pack better. Unpacking has one right result, so
 *   inflate() of whatever zlib is there is good enough.
 *
 * ALTERED SOURCE: the parts "the packer" below are an altered version of deflate.c and trees.c of zlib 1.3.1, rewritten for Vcol in 2026 for an input that lies in memory as a whole. They
 * are not the original software. The notice of zlib, word for word (also in the file NOTICE):
 *
 *   Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler
 *
 *   This software is provided 'as-is', without any express or implied
 *   warranty.  In no event will the authors be held liable for any damages
 *   arising from the use of this software.
 *
 *   Permission is granted to anyone to use this software for any purpose,
 *   including commercial applications, and to alter it and redistribute it
 *   freely, subject to the following restrictions:
 *
 *   1. The origin of this software must not be misrepresented; you must not
 *      claim that you wrote the original software. If you use this software
 *      in a product, an acknowledgment in the product documentation would be
 *      appreciated but is not required.
 *   2. Altered source versions must be plainly marked as such, and must not be
 *      misrepresented as being the original software.
 *   3. This notice may not be removed or altered from any source distribution.
 *
 *   Jean-loup Gailly        Mark Adler
 *   jloup@gzip.org          madler@alumni.caltech.edu
 *
 * TWO WAYS to make a stream again. Both begin with u8 wrapper (VAZ_RAW, VAZ_ZLIB, VAZ_IDAT).
 *   settings (VAX_P_DEFLATE)  u8 level 1-9, u8 memory 1-9, u8 strategy 0-4, u8 window 9-15. Hardly any bytes, but every copy is searched for again, and only streams of zlib have settings
 *   choices (VAX_P_CHOICES)   what the packer decided, see "choices" below. Some bytes, no search, and it works for the streams of all packers
 *   Between: with ZLIB and IDAT the 2 bytes of the header as they were; the checksum at the end is computed again. With IDAT then varint bytes that follow, and in them for the chunks varint
 *   pairs: how many, bytes in each. The stream of a PNG is cut into chunks with a length, a name and a CRC each; those are made again too.
 * vaz_open looks inside what it is given, not inside what it opened: the caller gives it that again. What it returns was made again and compared. */
#ifndef VCOL_UTILS_INSIDE
typedef int vaz_deflate_part_of_vcol_c;
#else
#include "../archive.h"

enum { VAZ_RAW, VAZ_ZLIB, VAZ_IDAT };
#define VAZ_LEAST 128u                                                /* packed bytes: a smaller stream is not worth a content of its own */
#define VAZ_CHUNK_MOST 0x7FFFFFFFu                                    /* of a PNG */

/* ================================================================ the packer: codes and blocks (trees.c) */

#define VAZ_LCODES 286
#define VAZ_DCODES 30
#define VAZ_BCODES 19
#define VAZ_HEAP (2 * VAZ_LCODES + 1)
#define VAZ_EOB 256

typedef struct { uint16_t freq, code, dad, len; } VazNode;
typedef struct { VazNode *t; const VazNode *fixed; const uint8_t *extra; int base, elems, most, max; } VazTree;
typedef struct {
    /* input. win: where the window begins; start, match and the entries of head and prev count from there; 0 is "nothing" as well */
    const uint8_t *in, *win;
    uint64_t n;
    uint32_t w, start, ahead;
    int64_t block;                                                    /* where the block begins; < 0: it left the window */
    uint32_t hbits, hshift, hmask;
    uint32_t match, match_len, before, before_len;                    /* the match here, the one a byte before */
    uint32_t good, lazy, nice, chain, strategy;
    uint32_t nsym, sym_end;
    /* output. want: only compared with that */
    uint8_t *out; const uint8_t *want;
    uint64_t at, cap, acc;
    uint32_t nacc;
    int bad;
    /* codes */
    uint32_t opt, fix;                                                /* bits of the block with its own codes, with the fixed ones. Modulo 2^32 on the way */
    VazTree l, d, b;
    VazNode lt[VAZ_HEAP], dt[2 * VAZ_DCODES + 1], bt[2 * VAZ_BCODES + 1], fl[288], fd[VAZ_DCODES];
    uint16_t count[16];
    int heap[VAZ_HEAP], nheap, top;
    uint8_t depth[VAZ_HEAP];
    uint8_t lcode[256], dcode[512];
    uint16_t lbase[29], dbase[30];
    uint16_t dist[1u << 15];                                          /* 0: a letter */
    uint8_t lc[1u << 15];
    uint16_t *head, *prev;                                            /* for a search only: 2^16 and 2^15 */
} VazPacker;

static const uint8_t vaz_lextra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint8_t vaz_dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static const uint8_t vaz_bextra[19] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 7};
static const uint8_t vaz_border[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
/* good, lazy, nice, chain for the levels */
static const uint16_t vaz_level[10][4] = {{0, 0, 0, 0}, {4, 4, 8, 4}, {4, 5, 16, 8}, {4, 6, 32, 32}, {4, 4, 16, 16}, {8, 16, 32, 32}, {8, 16, 128, 128}, {8, 32, 128, 256},
                                          {32, 128, 258, 1024}, {32, 258, 258, 4096}};

static inline void vaz_byte(VazPacker *s, uint8_t c) {
    if (s->at >= s->cap) { s->bad = 1; return; }
    if (s->want) { if (s->want[s->at] != c) s->bad = 1; } else s->out[s->at] = c;
    s->at++;
}
static inline void vaz_bits(VazPacker *s, uint32_t v, uint32_t n) {
    s->acc |= (uint64_t)v << s->nacc;
    for (s->nacc += n; s->nacc >= 8; s->nacc -= 8, s->acc >>= 8) vaz_byte(s, (uint8_t)s->acc);
}
static void vaz_align(VazPacker *s) { if (s->nacc) vaz_byte(s, (uint8_t)s->acc); s->acc = 0; s->nacc = 0; }

static uint16_t vaz_turn(uint32_t code, int len) { uint32_t r = 0; for (; len > 0; len--, code >>= 1) r = r << 1 | (code & 1); return (uint16_t)r; }
static void vaz_codes(VazNode *t, int max, const uint16_t *count) {
    uint16_t next[16];
    uint32_t code = 0;
    next[0] = 0;
    for (int k = 1; k <= 15; k++) { code = (code + count[k - 1]) << 1; next[k] = (uint16_t)code; }
    for (int k = 0; k <= max; k++) if (t[k].len) t[k].code = vaz_turn(next[t[k].len]++, t[k].len);
}
static void vaz_block_new(VazPacker *s) {
    for (int k = 0; k < VAZ_LCODES; k++) s->lt[k].freq = 0;
    for (int k = 0; k < VAZ_DCODES; k++) s->dt[k].freq = 0;
    for (int k = 0; k < VAZ_BCODES; k++) s->bt[k].freq = 0;
    s->lt[VAZ_EOB].freq = 1;
    s->opt = s->fix = 0;
    s->nsym = 0;
}
static VazPacker *vaz_packer(void) {
    VazPacker *s = (VazPacker *)box_xcalloc(sizeof *s);
    uint32_t n = 0;
    for (int c = 0; c < 28; c++) { s->lbase[c] = (uint16_t)n; for (uint32_t k = 0; k < 1u << vaz_lextra[c]; k++) s->lcode[n++] = (uint8_t)c; }
    s->lcode[255] = 28; s->lbase[28] = 255;                           /* length 258 has a code of its own */
    n = 0;
    for (int c = 0; c < 16; c++) { s->dbase[c] = (uint16_t)n; for (uint32_t k = 0; k < 1u << vaz_dextra[c]; k++) s->dcode[n++] = (uint8_t)c; }
    n >>= 7;
    for (int c = 16; c < 30; c++) { s->dbase[c] = (uint16_t)(n << 7); for (uint32_t k = 0; k < 1u << (vaz_dextra[c] - 7); k++) s->dcode[256 + n++] = (uint8_t)c; }
    uint16_t count[16] = {0};
    for (int k = 0; k < 288; k++) count[s->fl[k].len = (uint16_t)(k < 144 ? 8 : k < 256 ? 9 : k < 280 ? 7 : 8)]++;
    vaz_codes(s->fl, 287, count);
    for (int k = 0; k < VAZ_DCODES; k++) { s->fd[k].len = 5; s->fd[k].code = vaz_turn((uint32_t)k, 5); }
    s->l = (VazTree){s->lt, s->fl, vaz_lextra, 257, VAZ_LCODES, 15, 0};
    s->d = (VazTree){s->dt, s->fd, vaz_dextra, 0, VAZ_DCODES, 15, 0};
    s->b = (VazTree){s->bt, NULL, vaz_bextra, 0, VAZ_BCODES, 7, 0};
    return s;
}
static void vaz_packer_free(VazPacker *s) { if (s) { free(s->head); free(s->prev); free(s); } }
static inline uint32_t vaz_dcode(const VazPacker *s, uint32_t d) { return d < 256 ? s->dcode[d] : s->dcode[256 + (d >> 7)]; }

static inline int vaz_less(const VazPacker *s, const VazNode *t, int n, int m) { return t[n].freq < t[m].freq || (t[n].freq == t[m].freq && s->depth[n] <= s->depth[m]); }
static void vaz_sift(VazPacker *s, const VazNode *t, int k) {
    const int v = s->heap[k];
    for (int j = k << 1; j <= s->nheap; j <<= 1) {
        if (j < s->nheap && vaz_less(s, t, s->heap[j + 1], s->heap[j])) j++;
        if (vaz_less(s, t, v, s->heap[j])) break;
        s->heap[k] = s->heap[j];
        k = j;
    }
    s->heap[k] = v;
}
static void vaz_lengths(VazPacker *s, const VazTree *x) {
    VazNode *t = x->t;
    int over = 0, h;
    memset(s->count, 0, sizeof s->count);
    t[s->heap[s->top]].len = 0;
    for (h = s->top + 1; h < VAZ_HEAP; h++) {
        const int n = s->heap[h];
        int bits = t[t[n].dad].len + 1;
        if (bits > x->most) { bits = x->most; over++; }
        t[n].len = (uint16_t)bits;
        if (n > x->max) continue;                                     /* not a leaf */
        s->count[bits]++;
        const uint32_t extra = n >= x->base ? x->extra[n - x->base] : 0, f = t[n].freq;
        s->opt += f * ((uint32_t)bits + extra);
        if (x->fixed) s->fix += f * (x->fixed[n].len + extra);
    }
    if (!over) return;
    do {
        int bits = x->most - 1;
        while (!s->count[bits]) bits--;
        s->count[bits]--;
        s->count[bits + 1] = (uint16_t)(s->count[bits + 1] + 2);
        s->count[x->most]--;
        over -= 2;
    } while (over > 0);
    for (int bits = x->most; bits; bits--) {
        for (int n = s->count[bits]; n;) {
            const int m = s->heap[--h];
            if (m > x->max) continue;
            if (t[m].len != bits) { s->opt += ((uint32_t)bits - t[m].len) * t[m].freq; t[m].len = (uint16_t)bits; }
            n--;
        }
    }
}
static void vaz_tree(VazPacker *s, VazTree *x) {
    VazNode *t = x->t;
    int max = -1, node = x->elems;
    s->nheap = 0; s->top = VAZ_HEAP;
    for (int n = 0; n < x->elems; n++) { if (t[n].freq) { s->heap[++s->nheap] = max = n; s->depth[n] = 0; } else t[n].len = 0; }
    while (s->nheap < 2) {                                            /* two codes at least */
        const int n = s->heap[++s->nheap] = max < 2 ? ++max : 0;
        t[n].freq = 1; s->depth[n] = 0;
        s->opt--;
        if (x->fixed) s->fix -= x->fixed[n].len;
    }
    x->max = max;
    for (int n = s->nheap / 2; n >= 1; n--) vaz_sift(s, t, n);
    do {
        const int n = s->heap[1];
        s->heap[1] = s->heap[s->nheap--];
        vaz_sift(s, t, 1);
        const int m = s->heap[1];
        s->heap[--s->top] = n; s->heap[--s->top] = m;
        t[node].freq = (uint16_t)(t[n].freq + t[m].freq);
        s->depth[node] = (uint8_t)((s->depth[n] >= s->depth[m] ? s->depth[n] : s->depth[m]) + 1);
        t[n].dad = t[m].dad = (uint16_t)node;
        s->heap[1] = node++;
        vaz_sift(s, t, 1);
    } while (s->nheap >= 2);
    s->heap[--s->top] = s->heap[1];
    vaz_lengths(s, x);
    vaz_codes(t, max, s->count);
}
static inline void vaz_bcode(VazPacker *s, int c, int send) { if (send) vaz_bits(s, s->bt[c].code, s->bt[c].len); else s->bt[c].freq++; }
/* the lengths of the codes of a tree, repeats shortened. send 0: only counted, for the codes of the lengths */
static void vaz_tree_out(VazPacker *s, const VazTree *x, int send) {
    int before = -1, next = x->t[0].len, count = 0, most = next ? 7 : 138, least = next ? 4 : 3;
    for (int n = 0; n <= x->max; n++) {
        const int len = next;
        next = n < x->max ? x->t[n + 1].len : 0xFFFF;                 /* a guard: equal to nothing */
        if (++count < most && len == next) continue;
        if (count < least) do vaz_bcode(s, len, send); while (--count);
        else if (len) {
            if (len != before) { vaz_bcode(s, len, send); count--; }
            vaz_bcode(s, 16, send);
            if (send) vaz_bits(s, (uint32_t)count - 3, 2);
        } else if (count <= 10) { vaz_bcode(s, 17, send); if (send) vaz_bits(s, (uint32_t)count - 3, 3); }
        else { vaz_bcode(s, 18, send); if (send) vaz_bits(s, (uint32_t)count - 11, 7); }
        count = 0; before = len;
        if (!next) { most = 138; least = 3; }
        else if (len == next) { most = 6; least = 3; }
        else { most = 7; least = 4; }
    }
}
/* the letters and copies of a block. dist 0: the letter lc, else a copy of lc + 3 bytes */
static void vaz_symbols(VazPacker *s, const VazNode *l, const VazNode *d, const uint16_t *dists, const uint8_t *lcs, uint64_t n) {
    uint64_t k = 0;
    if (!s->want && !s->bad) {                                        /* up to 48 bits a symbol: they go out 8 bytes at a time while there is room for that */
        uint64_t acc = s->acc, at = s->at;
        uint32_t nacc = s->nacc, lbits[256], lcode[256];
        uint8_t llen[256];
        for (uint32_t q = 0; q < 256; q++) lcode[q] = (uint32_t)l[q].code;
        if (n > 512) for (uint32_t q = 0; q < 256; q++) {             /* the code of a length with its extra bits */
            const uint32_t c = s->lcode[q];
            lbits[q] = l[257 + c].code | (q - s->lbase[c]) << l[257 + c].len;
            llen[q] = (uint8_t)(l[257 + c].len + vaz_lextra[c]);
        }
        for (; k < n && s->cap - at >= 16; k++) {
            const uint32_t lc = lcs[k];
            uint32_t dist = dists[k];
            if (!dist) { acc |= (uint64_t)lcode[lc] << nacc; nacc += l[lc].len; }
            else {
                if (n > 512) { acc |= (uint64_t)lbits[lc] << nacc; nacc += llen[lc]; }
                else { const uint32_t c = s->lcode[lc]; acc |= (uint64_t)(l[257 + c].code | (lc - s->lbase[c]) << l[257 + c].len) << nacc; nacc += l[257 + c].len + (uint32_t)vaz_lextra[c]; }
                const uint32_t c = vaz_dcode(s, --dist);
                acc |= (uint64_t)(d[c].code | (dist - s->dbase[c]) << d[c].len) << nacc;
                nacc += d[c].len + (uint32_t)vaz_dextra[c];
            }
            uint8_t *const o = s->out + at;
            for (int q = 0; q < 8; q++) o[q] = (uint8_t)(acc >> 8 * q);      /* one store */
            at += nacc >> 3; acc >>= nacc & 56; nacc &= 7;
        }
        s->acc = acc; s->at = at; s->nacc = nacc;
    }
    for (; k < n && !s->bad; k++) {
        const uint32_t lc = lcs[k];
        uint32_t dist = dists[k];
        if (!dist) { vaz_bits(s, l[lc].code, l[lc].len); continue; }
        uint32_t c = s->lcode[lc];
        vaz_bits(s, l[257 + c].code, l[257 + c].len);
        if (vaz_lextra[c]) vaz_bits(s, lc - s->lbase[c], vaz_lextra[c]);
        c = vaz_dcode(s, --dist);
        vaz_bits(s, d[c].code, d[c].len);
        if (vaz_dextra[c]) vaz_bits(s, dist - s->dbase[c], vaz_dextra[c]);
    }
    vaz_bits(s, l[VAZ_EOB].code, l[VAZ_EOB].len);
}
/* the codes of a block from how often everything is used (freq) -> how many lengths of the third tree are written, less 1 */
static int vaz_plan(VazPacker *s) {
    int k = 18;
    vaz_tree(s, &s->l);
    vaz_tree(s, &s->d);
    vaz_tree_out(s, &s->l, 0);
    vaz_tree_out(s, &s->d, 0);
    vaz_tree(s, &s->b);
    while (k >= 3 && !s->bt[vaz_border[k]].len) k--;
    return k;
}
static void vaz_header(VazPacker *s, int k) {
    vaz_bits(s, (uint32_t)s->l.max - 256, 5); vaz_bits(s, (uint32_t)s->d.max, 5); vaz_bits(s, (uint32_t)k - 3, 4);
    for (int q = 0; q <= k; q++) vaz_bits(s, s->bt[vaz_border[q]].len, 3);
    vaz_tree_out(s, &s->l, 1);
    vaz_tree_out(s, &s->d, 1);
}
/* writes the block that ends at start: as it is, with the fixed codes or with its own */
static void vaz_flush(VazPacker *s, uint32_t last) {
    const uint64_t raw = (uint64_t)((int64_t)s->start - s->block);
    const int k = vaz_plan(s);
    s->opt += 3 * ((uint32_t)k + 1) + 14;
    uint32_t opt = (s->opt + 10) >> 3;
    const uint32_t fix = (s->fix + 10) >> 3;
    if (fix <= opt || s->strategy == 4) opt = fix;
    if (raw + 4 <= opt && s->block >= 0) {
        vaz_bits(s, last, 3);
        vaz_align(s);
        if (raw > 65535) s->bad = 1;                                  /* cannot be: so many bytes are never longer when packed in one block */
        vaz_byte(s, (uint8_t)raw); vaz_byte(s, (uint8_t)(raw >> 8)); vaz_byte(s, (uint8_t)~raw); vaz_byte(s, (uint8_t)(~raw >> 8));
        for (uint64_t q = 0; q < raw && !s->bad; q++) vaz_byte(s, s->win[(uint64_t)s->block + q]);
    } else if (fix == opt) {
        vaz_bits(s, 2 + last, 3);
        vaz_symbols(s, s->fl, s->fd, s->dist, s->lc, s->nsym);
    } else {
        vaz_bits(s, 4 + last, 3);
        vaz_header(s, k);
        vaz_symbols(s, s->lt, s->dt, s->dist, s->lc, s->nsym);
    }
    vaz_block_new(s);
    if (last) vaz_align(s);
    s->block = s->start;
}

/* ================================================================ the packer: matches (deflate.c) */

#define VAZ_AHEAD 262u                                                /* 258 + 3 + 1 */
static inline int vaz_letter(VazPacker *s, uint8_t c) { s->dist[s->nsym] = 0; s->lc[s->nsym++] = c; s->lt[c].freq++; return s->nsym == s->sym_end; }      /* 1: the block is full */
static inline int vaz_copy(VazPacker *s, uint32_t dist, uint32_t len) {
    s->dist[s->nsym] = (uint16_t)dist; s->lc[s->nsym++] = (uint8_t)(len - 3);
    s->lt[257 + s->lcode[len - 3]].freq++; s->dt[vaz_dcode(s, dist - 1)].freq++;
    return s->nsym == s->sym_end;
}
/* the window of zlib is a buffer of two windows; when it is nearly used up it moves on by one. What was at its very beginning is lost then: that has to be the same here */
static void vaz_fill(VazPacker *s) {
    const uint32_t w = s->w;
    if (s->start >= w + w - VAZ_AHEAD) {
        s->win += w; s->start -= w; s->match -= w; s->block -= w;     /* match may wrap: it is only used in differences */
        for (uint32_t k = 0; k <= s->hmask; k++) s->head[k] = (uint16_t)(s->head[k] >= w ? s->head[k] - w : 0);
        for (uint32_t k = 0; k < w; k++) s->prev[k] = (uint16_t)(s->prev[k] >= w ? s->prev[k] - w : 0);
    }
    const uint64_t left = s->n - (uint64_t)(s->win - s->in) - s->start - s->ahead;
    const uint32_t room = 2 * w - s->start - s->ahead;
    s->ahead += left < room ? (uint32_t)left : room;
}
static inline uint32_t vaz_insert(VazPacker *s, uint32_t at) {        /* -> the place before with the same hash, 0: none */
    const uint8_t *p = s->win + at;
    const uint32_t h = ((uint32_t)p[0] << 2 * s->hshift ^ (uint32_t)p[1] << s->hshift ^ p[2]) & s->hmask, was = s->head[h];
    s->prev[at & (s->w - 1)] = (uint16_t)was;
    s->head[h] = (uint16_t)at;
    return was;
}
static uint32_t vaz_longest(VazPacker *s, uint32_t cur) {
    const uint8_t *const p = s->win + s->start;
    const uint32_t far = s->w - VAZ_AHEAD, limit = s->start > far ? s->start - far : 0, most = s->ahead < 258 ? s->ahead : 258, nice = s->nice < s->ahead ? s->nice : s->ahead;
    uint32_t best = s->before_len, chain = s->before_len >= s->good ? s->chain >> 2 : s->chain;
    if (best >= s->ahead) return s->ahead;                            /* nothing can be longer; the match before is taken */
    do {
        const uint8_t *const m = s->win + cur;
        if (m[best] != p[best] || m[best - 1] != p[best - 1] || m[0] != p[0] || m[1] != p[1]) continue;
        uint32_t len = 2;
        while (len + 8 <= most && !memcmp(m + len, p + len, 8)) len += 8;
        while (len < most && m[len] == p[len]) len++;
        if (len > best) {
            s->match = cur;
            best = len;
            if (len >= nice) break;                                   /* also when len is `most`: so best stays below ahead and below 258 */
        }
    } while ((cur = s->prev[cur & (s->w - 1)]) > limit && --chain);
    return best;
}
static void vaz_fast(VazPacker *s) {                                  /* levels 1 to 3 */
    while (!s->bad) {
        if (s->ahead < VAZ_AHEAD) { vaz_fill(s); if (!s->ahead) break; }
        const uint32_t h = s->ahead >= 3 ? vaz_insert(s, s->start) : 0;
        int full;
        if (h && s->start - h <= s->w - VAZ_AHEAD) s->match_len = vaz_longest(s, h);
        if (s->match_len >= 3) {
            full = vaz_copy(s, s->start - s->match, s->match_len);
            s->ahead -= s->match_len;
            if (s->match_len <= s->lazy && s->ahead >= 3) { while (--s->match_len) vaz_insert(s, ++s->start); s->start++; }
            else { s->start += s->match_len; s->match_len = 0; }
        } else { full = vaz_letter(s, s->win[s->start]); s->ahead--; s->start++; }
        if (full) vaz_flush(s, 0);
    }
}
static void vaz_slow(VazPacker *s) {                                  /* levels 4 to 9: a match is taken when the next byte has no better one */
    int waits = 0;                                                    /* the byte before is not written yet */
    while (!s->bad) {
        if (s->ahead < VAZ_AHEAD) { vaz_fill(s); if (!s->ahead) break; }
        const uint32_t h = s->ahead >= 3 ? vaz_insert(s, s->start) : 0;
        s->before_len = s->match_len; s->before = s->match;
        s->match_len = 2;
        if (h && s->before_len < s->lazy && s->start - h <= s->w - VAZ_AHEAD) {
            s->match_len = vaz_longest(s, h);
            if (s->match_len <= 5 && (s->strategy == 1 || (s->match_len == 3 && s->start - s->match > 4096))) s->match_len = 2;
        }
        if (s->before_len >= 3 && s->match_len <= s->before_len) {
            const uint32_t end = s->start + s->ahead - 3;
            const int full = vaz_copy(s, s->start - 1 - s->before, s->before_len);
            s->ahead -= s->before_len - 1;
            for (uint32_t k = s->before_len - 2; k; k--) if (++s->start <= end) vaz_insert(s, s->start);
            waits = 0; s->match_len = 2; s->start++;
            if (full) vaz_flush(s, 0);
        } else {
            if (waits && vaz_letter(s, s->win[s->start - 1])) vaz_flush(s, 0);      /* before start moves on: the byte here is not part of the block */
            waits = 1; s->start++; s->ahead--;
        }
    }
    if (waits) vaz_letter(s, s->win[s->start - 1]);                   /* may fill the block: the last one is written now in any case */
}
static void vaz_runs(VazPacker *s, int runs) {                        /* strategy 3: only repeats of one byte; 2: only letters */
    while (!s->bad) {
        if (runs ? s->ahead <= 258 : !s->ahead) { vaz_fill(s); if (!s->ahead) break; }
        const uint8_t *const p = s->win + s->start;
        uint32_t len = 0;
        int full;
        if (runs && s->ahead >= 3 && s->start) { const uint32_t most = s->ahead < 258 ? s->ahead : 258; while (len < most && p[len] == p[-1]) len++; }
        if (len >= 3) full = vaz_copy(s, 1, len);
        else { full = vaz_letter(s, *p); len = 1; }
        s->ahead -= len; s->start += len;
        if (full) vaz_flush(s, 0);
    }
}

typedef struct { uint8_t level, mem, strategy, window; } VazSet;
static int vaz_set_ok(const VazSet *x) { return x->level >= 1 && x->level <= 9 && x->mem >= 1 && x->mem <= 9 && x->strategy <= 4 && x->window >= 9 && x->window <= 15; }
/* packs in into out, or compares with want: exactly cap bytes. 1: so it is */
static int vaz_pack(VazPacker *s, const uint8_t *in, uint64_t n, const VazSet *x, uint8_t *out, const uint8_t *want, uint64_t cap) {
    s->in = s->win = in; s->n = n;
    s->w = 1u << x->window; s->start = s->ahead = 0; s->block = 0;
    s->hbits = x->mem + 7u; s->hshift = (s->hbits + 2) / 3; s->hmask = (1u << s->hbits) - 1;
    s->match = s->before = 0; s->match_len = s->before_len = 2;
    s->good = vaz_level[x->level][0]; s->lazy = vaz_level[x->level][1]; s->nice = vaz_level[x->level][2]; s->chain = vaz_level[x->level][3];
    s->strategy = x->strategy;
    s->sym_end = (1u << (x->mem + 6)) - 1;
    s->out = out; s->want = want; s->at = 0; s->cap = cap; s->acc = 0; s->nacc = 0; s->bad = 0;
    if (!s->head) { s->head = (uint16_t *)box_xmalloc(sizeof(uint16_t) << 16); s->prev = (uint16_t *)box_xmalloc(sizeof(uint16_t) << 15); }
    memset(s->head, 0, (size_t)(s->hmask + 1) * 2); memset(s->prev, 0, (size_t)s->w * 2);
    vaz_block_new(s);
    if (x->strategy == 2 || x->strategy == 3) vaz_runs(s, x->strategy == 3);
    else if (x->level <= 3) vaz_fast(s);
    else vaz_slow(s);
    if (!s->bad) vaz_flush(s, 1);
    return !s->bad && s->at == cap;
}

static void vaz_put(WJBuf *b, uint64_t v) {
    uint8_t t[10];
    uint32_t n = 0;
    for (; v > 127; v >>= 7) t[n++] = (uint8_t)(v | 128);
    t[n++] = (uint8_t)v;
    wjb_put(b, t, n);
}
static int vaz_get(const uint8_t **p, const uint8_t *end, uint64_t *v) {      /* 1: read */
    *v = 0;
    for (uint32_t s = 0; s < 63 && *p < end; s += 7) { const uint8_t c = *(*p)++; *v |= (uint64_t)(c & 127) << s; if (c < 128) return 1; }
    return 0;
}

/* ================================================================ choices: what a packer decided
 * Every packer leaves blocks, codes, and copies with a length and a distance. All of it can be written down, whoever made the stream; then nothing is searched when it is made again. To make
 * it small the bytes that are there already say most of it. A table holds where three equal bytes stood before, the newest first (VazPast). Where there is no such place the packer had no
 * copy to make, and nothing is written down. Else one byte:
 *   0           a letter
 *   1 .. 127    a copy from the 1st, 2nd .. place of the list, as long as the bytes are equal (258 at most)
 *   128         a copy from a place that is not among them: 2 bytes for the distance less 1 follow in `far`, and the length less 3 in `len`
 *   129 .. 255  like 1 .. 127, but shorter: the length less 3 follows in `len`
 * SECTIONS: after VAZ_SECTION bytes the next block begins a new one. The bytes are all there before, so every section can be made alone: the list for its first letter follows from the 32 KiB in
 *   front of it, and where its bits begin is written down.
 * BODY: varint sections; for each varints: blocks, raw bytes, packed bits, then its bytes of block, codes, pick, len, far, extra. Then these six, each for all sections together.
 *   block   for each: u8 kind (0 stored, 1 fixed codes, 2 own codes as zlib makes them from the letters and copies, 3 own codes that stand in `codes`), varint how many letters and copies
 *           (kind 0: bytes)
 *   codes   the head of such a block bit by bit, filled up to a byte
 *   extra   copies where the list says that there can be none (it is cut off after VAZ_LOOK places): varint letters and copies since the last one or since the section began; distance and length as for 128 */
#define VAZ_LOOK 32u
#define VAZ_SECTION (1u << 20)
enum { VAZ_C_BLOCK, VAZ_C_CODES, VAZ_C_PICK, VAZ_C_LEN, VAZ_C_FAR, VAZ_C_EXTRA, VAZ_C_ALL };
typedef struct { uint32_t *head; uint16_t *prev; uint32_t mask, shift; } VazPast;      /* head: places + 1, 0: none. prev: how far back the next one is, 0: none within reach */
/* the sizes follow from n alone and are part of the format: which places share a list depends on them */
static void vaz_past_new(VazPast *t, uint64_t n) {
    uint32_t bits = 8;
    while (bits < 15 && 1ull << bits < n) bits++;
    t->head = (uint32_t *)box_xcalloc((size_t)6 << bits); t->prev = (uint16_t *)(void *)(t->head + ((size_t)1 << bits));
    t->mask = (1u << bits) - 1; t->shift = 32 - bits;
}

static inline uint32_t vaz_mix3(const VazPast *t, const uint8_t *p) { return (((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16) * 0x9E3779B1u) >> t->shift; }
static inline void vaz_past1(const VazPast *t, const uint8_t *raw, uint64_t at) {      /* the byte there is done; two more follow it */
    uint32_t *const h = &t->head[vaz_mix3(t, raw + at)];
    const uint32_t me = (uint32_t)at + 1, far = me - *h;
    t->prev[at & t->mask] = (uint16_t)(far <= 32768 ? far : 0);       /* without an older one it leads to place 0, which is none as well */
    *h = me;
}
static inline void vaz_past(const VazPast *t, const uint8_t *raw, uint64_t n, uint64_t at, uint32_t len) {      /* the bytes at .. at + len - 1 are done */
    for (const uint64_t end = at + len < n - 2 ? at + len : n - 2; at < end; at++) vaz_past1(t, raw, at);
}
static inline uint32_t vaz_older(const VazPast *t, uint64_t at, uint32_t c) {      /* the place before c in the list, 0: none that a copy can reach */
    const uint32_t far = t->prev[(c - 1) & t->mask], q = c - far;
    return far && (uint32_t)at + 1 - q <= 32768 ? q : 0;
}
static inline uint32_t vaz_newest(const VazPast *t, const uint8_t *raw, uint64_t at) {
    uint32_t c = t->head[vaz_mix3(t, raw + at)];
    if (!c || at + 1 - c > 32768) return 0;
    for (uint32_t k = 0; c && k < VAZ_LOOK; k++, c = vaz_older(t, at, c)) { const uint8_t *const m = raw + c - 1; if (m[0] == raw[at] && m[1] == raw[at + 1] && m[2] == raw[at + 2]) return c; }
    return 0;
}
static inline uint32_t vaz_equal(const uint8_t *a, const uint8_t *b, uint64_t most) {
    uint32_t n = 0;
    if (most > 258) most = 258;
    while (n + 8 <= most) {
        uint64_t x, y;
        memcpy(&x, a + n, 8); memcpy(&y, b + n, 8);
        if (x != y) break;
        n += 8;
    }
    while (n < most && a[n] == b[n]) n++;
    return n;
}

/* ---- reading a stream */
typedef struct { const uint8_t *p; uint64_t n, at, acc; uint32_t nacc; int bad; } VazBits;
static inline void vaz_need(VazBits *b) { while (b->nacc <= 48 && b->at < b->n) { b->acc |= (uint64_t)b->p[b->at++] << b->nacc; b->nacc += 8; } }
static inline uint32_t vaz_read(VazBits *b, uint32_t n) {            /* up to 16 */
    if (b->nacc < n) { vaz_need(b); if (b->nacc < n) { b->bad = 1; return 0; } }
    const uint32_t v = (uint32_t)b->acc & ((1u << n) - 1);
    b->acc >>= n; b->nacc -= n;
    return v;
}
/* t: for each 15 bits the symbol * 16 + how many bits it has; 0: there is none */
static int vaz_table(uint16_t *t, const VazNode *x, int n) {
    uint32_t sum = 0;
    memset(t, 0, sizeof(uint16_t) << 15);
    for (int k = 0; k < n; k++) if (x[k].len) { sum += 1u << (15 - x[k].len); if (sum > 1u << 15) return 0; for (uint32_t q = x[k].code; q < 1u << 15; q += 1u << x[k].len) t[q] = (uint16_t)(k << 4 | x[k].len); }
    return 1;
}
static inline int vaz_symbol(VazBits *b, const uint16_t *t) {
    vaz_need(b);
    const uint32_t x = t[b->acc & 32767];
    if (!x || (x & 15) > b->nacc) { b->bad = 1; return 0; }
    b->acc >>= x & 15; b->nacc -= x & 15;
    return (int)(x >> 4);
}
static void vaz_count(VazNode *t, int n) { uint16_t count[16] = {0}; for (int k = 0; k < n; k++) count[t[k].len]++; count[0] = 0; vaz_codes(t, n - 1, count); }
/* the head of a block with its own codes -> the codes in lt and dt. table: room for 2^15 */
static int vaz_read_codes(VazPacker *s, VazBits *b, uint16_t *table) {
    const int nl = (int)vaz_read(b, 5) + 257, nd = (int)vaz_read(b, 5) + 1, nb = (int)vaz_read(b, 4) + 4;
    uint8_t len[VAZ_LCODES + VAZ_DCODES] = {0};
    if (nl > VAZ_LCODES || nd > VAZ_DCODES) return 0;
    for (int k = 0; k < VAZ_BCODES; k++) s->bt[vaz_border[k]].len = (uint16_t)(k < nb ? vaz_read(b, 3) : 0);
    vaz_count(s->bt, VAZ_BCODES);
    if (!vaz_table(table, s->bt, VAZ_BCODES)) return 0;
    for (int k = 0; k < nl + nd && !b->bad;) {
        const int c = vaz_symbol(b, table);
        if (c < 16) { len[k++] = (uint8_t)c; continue; }
        int many = c == 16 ? 3 + (int)vaz_read(b, 2) : c == 17 ? 3 + (int)vaz_read(b, 3) : 11 + (int)vaz_read(b, 7);
        if ((c == 16 && !k) || many > nl + nd - k) return 0;
        for (const uint8_t v = c == 16 ? len[k - 1] : 0; many; many--) len[k++] = v;
    }
    for (int k = 0; k < VAZ_LCODES; k++) s->lt[k].len = k < nl ? len[k] : 0;
    for (int k = 0; k < VAZ_DCODES; k++) s->dt[k].len = k < nd ? len[nl + k] : 0;
    vaz_count(s->lt, VAZ_LCODES); vaz_count(s->dt, VAZ_DCODES);
    return !b->bad;
}

/* a stream -> its choices, as a body. 0: it cannot be written down. raw: what it unpacks to */
static int vaz_choose(VazPacker *s, const uint8_t *z, uint64_t nz, const uint8_t *raw, uint64_t n, WJBuf *body) {
    if (n >= UINT32_MAX) return 0;
    WJBuf o[VAZ_C_ALL];
    VazPast past, *const t = &past;
    vaz_past_new(t, n);
    uint16_t *lt = (uint16_t *)box_xmalloc(sizeof(uint16_t) << 15), *dt = (uint16_t *)box_xmalloc(sizeof(uint16_t) << 15);
    VazBits b = {z, nz, 0, 0, 0, 0};
    uint64_t blocks = 0, at = 0, since = 0, many_sections = 0, from_raw = 0, from_bit = 0, from_o[VAZ_C_ALL] = {0};
    WJBuf sections = {0};
    uint32_t last = 0;
    int ok = 1;
    memset(o, 0, sizeof o);
    while (ok && !last) {
        last = vaz_read(&b, 1);
        uint32_t kind = vaz_read(&b, 2);
        uint64_t many = 0;
        blocks++;
        if (!kind) {
            if (vaz_read(&b, b.nacc & 7)) ok = 0;                     /* the bits up to the next byte are 0 for every packer that is known */
            const uint32_t size = vaz_read(&b, 16);
            if ((vaz_read(&b, 16) ^ size) != 0xFFFF || size > n - at) ok = 0;
            for (many = 0; ok && many < size; many++) ok = raw[at + many] == vaz_read(&b, 8);
            if (ok && n > 2) vaz_past(t, raw, n, at, size);
            at += many;
        } else {
            WJBuf head = {0};
            uint64_t bits = 0;
            if (kind == 1) ok = vaz_table(lt, s->fl, 288) && vaz_table(dt, s->fd, VAZ_DCODES);
            else if (kind == 2) {
                const uint64_t from = 8 * b.at - b.nacc;
                ok = vaz_read_codes(s, &b, lt) && vaz_table(lt, s->lt, VAZ_LCODES) && vaz_table(dt, s->dt, VAZ_DCODES);
                bits = 8 * b.at - b.nacc - from;
                VazBits q = {z, nz, from / 8, 0, 0, 0};
                (void)vaz_read(&q, from & 7);
                for (uint64_t k = 0; ok && k < bits; k += 8) { const uint8_t c = (uint8_t)vaz_read(&q, bits - k < 8 ? (uint32_t)(bits - k) : 8); wjb_put(&head, &c, 1); }
            } else ok = 0;
            vaz_block_new(s);
            while (ok) {
                int c = vaz_symbol(&b, lt);
                uint32_t len = 1, dist = 0;
                if (b.bad || c > 285) { ok = 0; break; }
                if (c == VAZ_EOB) break;                              /* counted once from the start */
                if (many < 65535) s->lt[c].freq++;                    /* with more than 65534 the codes are written down, so nothing overflows */
                if (c > VAZ_EOB) {
                    c -= 257;
                    len = 3u + s->lbase[c] + vaz_read(&b, vaz_lextra[c]);
                    c = vaz_symbol(&b, dt);
                    if (b.bad || c >= VAZ_DCODES) { ok = 0; break; }
                    if (many < 65535) s->dt[c].freq++;
                    dist = 1u + s->dbase[c] + vaz_read(&b, vaz_dextra[c]);
                }
                if (b.bad || len > n - at || dist > at) { ok = 0; break; }
                const uint32_t first = n - at >= 3 ? vaz_newest(t, raw, at) : 0;
                const uint8_t l3 = (uint8_t)(len - 3), far[2] = {(uint8_t)(dist - 1), (uint8_t)((dist - 1) >> 8)};
                if (first) {
                    uint32_t p = 0;
                    if (dist) {
                        uint32_t x = first;
                        for (p = 1; p < 128 && x && at + 1 - x != dist; p++) x = vaz_older(t, at, x);
                        if (p == 128 || !x) { p = 128; wjb_put(&o[VAZ_C_FAR], far, 2); wjb_put(&o[VAZ_C_LEN], &l3, 1); }
                        else if (vaz_equal(raw + at - dist, raw + at, n - at) != len) { p += 128; wjb_put(&o[VAZ_C_LEN], &l3, 1); }
                    }
                    const uint8_t pick = (uint8_t)p;
                    wjb_put(&o[VAZ_C_PICK], &pick, 1);
                } else if (dist) { vaz_put(&o[VAZ_C_EXTRA], since); wjb_put(&o[VAZ_C_FAR], far, 2); wjb_put(&o[VAZ_C_LEN], &l3, 1); since = 0; }
                since++;
                if (n > 2) vaz_past(t, raw, n, at, len);
                at += len; many++;
            }
            if (ok && kind == 2) {                                    /* does zlib make the same codes? */
                uint8_t own[1024];
                kind = 3;
                if (many < 65535) {
                    s->out = own; s->want = NULL; s->at = 0; s->cap = sizeof own; s->acc = 0; s->nacc = 0; s->bad = 0;
                    vaz_header(s, vaz_plan(s));
                    const uint64_t have = 8 * s->at + s->nacc;
                    vaz_align(s);
                    if (!s->bad && have == bits && !memcmp(own, head.p, (size_t)head.n)) kind = 2;
                }
                if (kind == 3) wjb_put(&o[VAZ_C_CODES], head.p, head.n);
            }
            free(head.p);
        }
        const uint8_t k = (uint8_t)kind;
        wjb_put(&o[VAZ_C_BLOCK], &k, 1);
        vaz_put(&o[VAZ_C_BLOCK], many);
        if (last && ok && vaz_read(&b, b.nacc & 7)) ok = 0;           /* filled up to a byte with 0 */
        if (b.bad) ok = 0;
        if (last || at - from_raw >= VAZ_SECTION) {
            const uint64_t bit = 8 * b.at - b.nacc;
            vaz_put(&sections, blocks); vaz_put(&sections, at - from_raw); vaz_put(&sections, bit - from_bit);
            for (int q = 0; q < VAZ_C_ALL; q++) { vaz_put(&sections, o[q].n - from_o[q]); from_o[q] = o[q].n; }
            many_sections++; blocks = 0; from_raw = at; from_bit = bit; since = 0;
        }
    }
    if (ok && (at != n || from_bit != 8 * nz)) ok = 0;
    if (ok) {
        vaz_put(body, many_sections);
        wjb_put(body, sections.p, sections.n);
        for (int k = 0; k < VAZ_C_ALL; k++) if (o[k].n) wjb_put(body, o[k].p, o[k].n);
    }
    for (int k = 0; k < VAZ_C_ALL; k++) free(o[k].p);
    free(sections.p); free(t->head); free(lt); free(dt);
    return ok;
}
typedef struct { uint64_t blocks, raw, bits, at, bit; const uint8_t *p[VAZ_C_ALL], *stop[VAZ_C_ALL]; uint8_t rest; int ok; } VazSection;      /* rest: the bits of a last byte that is not full */
typedef struct { const uint8_t *raw; uint64_t n; uint8_t *out; VazSection *s; uint64_t ns; } VazReplay;
static void vaz_section(uint64_t me, void *ctx) {
    const VazReplay *const j = (const VazReplay *)ctx;
    VazSection *const x = &j->s[me];
    const uint8_t *const raw = j->raw, **const p = x->p, *const *const stop = x->stop;
    const uint64_t n = x->at + x->raw;                                /* no copy goes on into the next section */
    const uint64_t whole = j->n;                                      /* but the list looks at the two bytes behind the end */
    uint64_t blocks = x->blocks, at = x->at, room = 0, next = UINT64_MAX;
    if (p[VAZ_C_EXTRA] < stop[VAZ_C_EXTRA] && !vaz_get(&p[VAZ_C_EXTRA], stop[VAZ_C_EXTRA], &next)) return;
    VazPacker *const s = vaz_packer();
    VazPast past, *const t = &past;
    vaz_past_new(t, whole);
    if (at) { const uint64_t from = at > 32768 ? at - 32768 : 0; vaz_past(t, raw, whole, from, (uint32_t)(at - from)); }
    uint16_t *dists = NULL, *table = NULL;
    uint8_t *lcs = NULL;
    int ok = 1;
    /* it writes full bytes only; its first byte may begin with bits of the section before, which are put in at the end */
    s->out = j->out + x->bit / 8; s->nacc = x->bit & 7; s->cap = (x->bit + x->bits) / 8 - x->bit / 8;
    for (; blocks && ok; blocks--) {
        const uint32_t last = blocks == 1 && me + 1 == j->ns;
        uint64_t many;
        if (p[VAZ_C_BLOCK] == stop[VAZ_C_BLOCK]) { ok = 0; break; }
        const uint8_t kind = *p[VAZ_C_BLOCK]++;
        if (kind > 3 || !vaz_get(&p[VAZ_C_BLOCK], stop[VAZ_C_BLOCK], &many) || many > n - at || (!kind && many > 65535)) { ok = 0; break; }
        if (!kind) {
            vaz_bits(s, last, 3);
            vaz_align(s);
            vaz_byte(s, (uint8_t)many); vaz_byte(s, (uint8_t)(many >> 8)); vaz_byte(s, (uint8_t)~many); vaz_byte(s, (uint8_t)(~many >> 8));
            if (s->bad || many > s->cap - s->at) { ok = 0; break; }
            if (many) memcpy(s->out + s->at, raw + at, (size_t)many);
            if (whole > 2) vaz_past(t, raw, whole, at, (uint32_t)many);
            s->at += many; at += many;
            continue;
        }
        if (many > room) { room = many < 32768 ? 32768 : many; free(dists); free(lcs); dists = (uint16_t *)box_xmalloc((size_t)room * 2); lcs = (uint8_t *)box_xmalloc((size_t)room); }
        vaz_block_new(s);
        const int count = kind == 2;
        if (count && many >= 65535) { ok = 0; break; }
        const uint8_t *pick = p[VAZ_C_PICK], *const pick_end = stop[VAZ_C_PICK];
        for (uint64_t k = 0; k < many; k++, next--) {
            const uint32_t first = whole - at >= 3 ? vaz_newest(t, raw, at) : 0;
            uint32_t len, dist;
            if (at >= n) { ok = 0; break; }
            if (first ? pick < pick_end && !*pick : next != 0) {      /* a letter */
                pick += first != 0;
                dists[k] = 0; lcs[k] = raw[at];
                if (count) s->lt[raw[at]].freq++;
                if (at + 3 <= whole) vaz_past1(t, raw, at);
                at++;
                continue;
            }
            if (first && pick == pick_end) { ok = 0; break; }
            const uint32_t w = first ? *pick++ : 128;
            if (w == 128) {
                if (stop[VAZ_C_FAR] - p[VAZ_C_FAR] < 2) { ok = 0; break; }
                dist = 1u + p[VAZ_C_FAR][0] + ((uint32_t)p[VAZ_C_FAR][1] << 8);
                p[VAZ_C_FAR] += 2;
                if (!first) { next = UINT64_MAX; if (p[VAZ_C_EXTRA] < stop[VAZ_C_EXTRA] && (!vaz_get(&p[VAZ_C_EXTRA], stop[VAZ_C_EXTRA], &next) || !next)) { ok = 0; break; } }
            } else {
                uint32_t x = first;
                for (uint32_t y = (w & 127) - 1; y && x; y--) x = vaz_older(t, at, x);
                if (!x) { ok = 0; break; }
                dist = (uint32_t)(at + 1 - x);
            }
            if (dist > at || dist > 32768) { ok = 0; break; }
            if (w >= 128) { if (p[VAZ_C_LEN] == stop[VAZ_C_LEN]) { ok = 0; break; } len = 3u + *p[VAZ_C_LEN]++; }
            else len = vaz_equal(raw + at - dist, raw + at, whole - at);
            if (len < 3 || len > n - at) { ok = 0; break; }
            dists[k] = (uint16_t)dist; lcs[k] = (uint8_t)(len - 3);
            if (count) { s->lt[257 + s->lcode[len - 3]].freq++; s->dt[vaz_dcode(s, dist - 1)].freq++; }
            vaz_past(t, raw, whole, at, len);
            at += len;
        }
        p[VAZ_C_PICK] = pick;
        if (!ok) break;
        vaz_bits(s, (kind == 1 ? 2 : 4) + last, 3);
        if (kind == 2) vaz_header(s, vaz_plan(s));
        else if (kind == 3) {
            VazBits b = {p[VAZ_C_CODES], (uint64_t)(stop[VAZ_C_CODES] - p[VAZ_C_CODES]), 0, 0, 0, 0};
            if (!table) table = (uint16_t *)box_xmalloc(sizeof(uint16_t) << 15);
            if (!vaz_read_codes(s, &b, table)) { ok = 0; break; }
            const uint64_t bits = 8 * b.at - b.nacc;
            for (uint64_t k = 0; k < bits; k += 8, p[VAZ_C_CODES]++) { const uint32_t m = bits - k < 8 ? (uint32_t)(bits - k) : 8; vaz_bits(s, *p[VAZ_C_CODES] & ((1u << m) - 1), m); }
        }
        if (kind == 1) vaz_symbols(s, s->fl, s->fd, dists, lcs, many);
        else vaz_symbols(s, s->lt, s->dt, dists, lcs, many);
        ok = !s->bad;
    }
    if (ok && me + 1 == j->ns) vaz_align(s);
    ok = ok && !s->bad && at == n && s->at == s->cap && s->nacc == ((x->bit + x->bits) & 7);
    for (int k = 0; k < VAZ_C_ALL; k++) if (p[k] != stop[k]) ok = 0;
    x->rest = (uint8_t)s->acc;
    x->ok = ok;
    free(t->head); free(dists); free(lcs); free(table);
    vaz_packer_free(s);
}
/* the stream again, by up to `threads` threads. 1: exactly cap bytes. Trusts nothing in the body */
static int vaz_replay(const uint8_t *raw, uint64_t n, const uint8_t *q, const uint8_t *end, int threads, uint8_t *out, uint64_t cap) {
    VazReplay j = {raw, n, out, NULL, 0};
    uint64_t size[VAZ_C_ALL] = {0}, part, at = 0, bit = 0;
    if (n >= UINT32_MAX || cap > UINT64_MAX / 8 || !vaz_get(&q, end, &j.ns) || !j.ns || j.ns > (uint64_t)(end - q) / 9) return 0;
    j.s = (VazSection *)box_xcalloc((size_t)j.ns * sizeof *j.s);
    const uint8_t *const list = q;
    int ok = 1;
    for (uint64_t k = 0; k < j.ns && ok; k++) {
        VazSection *const x = &j.s[k];
        ok = vaz_get(&q, end, &x->blocks) && vaz_get(&q, end, &x->raw) && vaz_get(&q, end, &x->bits) && x->blocks && x->raw <= n - at && x->bits <= 8 * cap - bit;
        x->at = at; x->bit = bit;
        at += x->raw; bit += x->bits;
        for (int c = 0; ok && c < VAZ_C_ALL; c++) { ok = vaz_get(&q, end, &part) && part <= (uint64_t)(end - q); size[c] += ok ? part : 0; ok = ok && size[c] <= (uint64_t)(end - q); }
    }
    ok = ok && at == n && bit == 8 * cap;
    const uint8_t *p[VAZ_C_ALL];
    for (int c = 0; c < VAZ_C_ALL && ok; c++) { ok = size[c] <= (uint64_t)(end - q); p[c] = q; if (ok) q += size[c]; }
    ok = ok && q == end;
    if (ok) {
        q = list;
        for (uint64_t k = 0; k < j.ns; k++) {                         /* the same numbers again: now it is known where the six begin */
            VazSection *const x = &j.s[k];
            (void)vaz_get(&q, end, &part); (void)vaz_get(&q, end, &part); (void)vaz_get(&q, end, &part);
            for (int c = 0; c < VAZ_C_ALL; c++) { (void)vaz_get(&q, end, &part); x->p[c] = p[c]; x->stop[c] = p[c] += part; }
        }
        w5_map(threads, j.ns, vaz_section, &j);
        for (uint64_t k = 0; k < j.ns; k++) ok &= j.s[k].ok;
        for (uint64_t k = 0; ok && k + 1 < j.ns; k++) if ((j.s[k].bit + j.s[k].bits) & 7) out[(j.s[k].bit + j.s[k].bits) / 8] |= j.s[k].rest;
    }
    free(j.s);
    return ok;
}

/* ================================================================ packing again */

static uint32_t vaz_adler(const uint8_t *p, uint64_t n) {
    uLong a = adler32(0, NULL, 0);
    for (; n; ) { const uInt k = n < 1u << 30 ? (uInt)n : 1u << 30; a = adler32(a, p, k); p += k; n -= k; }
    return (uint32_t)a;
}
static inline void vaz_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline uint32_t vaz_get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
typedef struct { VazPacker *s; const uint8_t *raw; uint64_t nraw; VazSet set; const uint8_t *body, *end; int threads; } VazHow;      /* body NULL: by the settings */
static int vaz_inner(const VazHow *h, uint8_t *out, uint64_t n) { return h->body ? vaz_replay(h->raw, h->nraw, h->body, h->end, h->threads, out, n) : vaz_pack(h->s, h->raw, h->nraw, &h->set, out, NULL, n); }
/* header, stream, checksum: exactly n bytes. 1: so it is */
static int vaz_zlib(const VazHow *h, const uint8_t *header, uint8_t *out, uint64_t n) {
    if (n < 6 || !vaz_inner(h, out + 2, n - 6)) return 0;
    out[0] = header[0]; out[1] = header[1];
    vaz_be32(out + n - 4, vaz_adler(h->raw, h->nraw));
    return 1;
}
static int vaz_make(VazPacker *s, const uint8_t *raw, uint64_t nraw, int kind, const uint8_t *recipe, uint64_t nrecipe, int threads, uint8_t *out, uint64_t n, char *err, size_t errlen) {
    const uint8_t *q = recipe, *const end = recipe + nrecipe, *header = NULL, *runs = NULL, *runs_end = NULL;
    VazHow h = {s, raw, nraw, {0, 0, 0, 0}, NULL, NULL, threads};
    uint64_t v = 0;
    if (nrecipe < 5) goto damaged;
    const uint8_t wrap = *q++;
    if (wrap > VAZ_IDAT) goto damaged;
    if (kind == VAX_P_DEFLATE) { h.set = (VazSet){q[0], q[1], q[2], q[3]}; q += 4; if (!vaz_set_ok(&h.set)) goto damaged; }
    if (wrap != VAZ_RAW) { if (end - q < 2) goto damaged; header = q; q += 2; }
    if (wrap == VAZ_IDAT) { if (!vaz_get(&q, end, &v) || !v || v > (uint64_t)(end - q)) goto damaged; runs = q; runs_end = q += v; }
    if (kind == VAX_P_CHOICES) { h.body = q; h.end = end; } else if (q != end) goto damaged;
    int ok;
    if (wrap == VAZ_RAW) ok = vaz_inner(&h, out, n);
    else if (wrap == VAZ_ZLIB) ok = vaz_zlib(&h, header, out, n);
    else {
        uint64_t many, size, left = n, nz = 0;
        for (q = runs; q < runs_end;) {                               /* do the chunks fill n bytes? */
            if (!vaz_get(&q, runs_end, &many) || !vaz_get(&q, runs_end, &size) || !many || size > VAZ_CHUNK_MOST || many > left / (size + 12)) goto damaged;
            left -= many * (size + 12);
            nz += many * size;
        }
        if (left) goto damaged;
        uint8_t *z = (uint8_t *)box_xmalloc((size_t)nz + 1), *o = out;
        const uint8_t *from = z;
        ok = vaz_zlib(&h, header, z, nz);
        for (q = runs; ok && q < runs_end;) {
            (void)vaz_get(&q, runs_end, &many); (void)vaz_get(&q, runs_end, &size);
            for (; many; many--) {
                vaz_be32(o, (uint32_t)size);
                memcpy(o + 4, "IDAT", 4);
                if (size) memcpy(o + 8, from, (size_t)size);
                vaz_be32(o + 8 + size, crc32_of(o + 4, size + 4));
                o += size + 12; from += size;
            }
        }
        free(z);
    }
    return ok ? VU_OK : vu_fail(err, errlen, VU_E_CORRUPT, "packed again, a stream does not have %llu bytes, or its choices are damaged", VU_U(n));
damaged:
    return vu_fail(err, errlen, VU_E_CORRUPT, "the recipe of a packed stream is damaged");
}
int vaz_again(const uint8_t *raw, uint64_t nraw, int kind, const uint8_t *recipe, uint64_t nrecipe, int threads, uint8_t *out, uint64_t n, char *err, size_t errlen) {
    VU_ERR;
    if ((nraw && !raw) || !recipe || !out) return vu_fail(err, errlen, VU_E_ARG, "no bytes, no recipe, or no place for the stream");
    if (kind != VAX_P_DEFLATE && kind != VAX_P_CHOICES) return vu_fail(err, errlen, VU_E_ARG, "a packed stream is made again by settings or by choices, not by %d", kind);
    VazPacker *s = kind == VAX_P_DEFLATE ? vaz_packer() : NULL;       /* each section has one of its own */
    const int rc = vaz_make(s, nraw ? raw : (const uint8_t *)"", nraw, kind, recipe, nrecipe, threads_for(threads), out, n, err, errlen);
    vaz_packer_free(s);
    return rc;
}

/* ================================================================ finding streams */

typedef struct {
    const uint8_t *p; uint64_t n;
    uint64_t left;                                                    /* raw bytes that may still be opened */
    uint64_t waste;                                                   /* and bytes that may still be unpacked for nothing: a file made to be slow ends here */
    VazStream *s; uint64_t ns, cap;
    VazPacker *packer;
    int kind;                                                         /* VAX_P_DEFLATE: settings when there are some; VAX_P_CHOICES: always choices */
    VazSet last;                                                      /* that worked: most files have one packer for all of their streams */
} VazFind;

/* unpacks what begins at p. 1: a whole stream of *used bytes. A checksum of zlib is tested by inflate */
static int vaz_unpack(VazFind *f, const uint8_t *p, uint64_t n, int bits, WJBuf *raw, uint64_t *used) {
    enum { STEP = 1 << 16 };
    z_stream z;
    memset(&z, 0, sizeof z);
    if (inflateInit2(&z, bits) != Z_OK) return 0;
    uint8_t *t = (uint8_t *)box_xmalloc(STEP);
    uint64_t left = n;
    int r = Z_OK;
    while (r == Z_OK) {
        if (!z.avail_in && left) { z.next_in = (Bytef *)(uintptr_t)(p + (n - left)); z.avail_in = left < 1u << 30 ? (uInt)left : 1u << 30; left -= z.avail_in; }
        z.next_out = t; z.avail_out = STEP;
        r = inflate(&z, Z_NO_FLUSH);
        const uint64_t got = STEP - z.avail_out;
        if (raw->n + got > f->left || raw->n + got > f->waste) { r = Z_MEM_ERROR; break; }
        if ((r == Z_OK || r == Z_STREAM_END) && got) wjb_put(raw, t, got);
    }
    *used = n - left - z.avail_in;
    inflateEnd(&z);
    free(t);
    return r == Z_STREAM_END;
}
/* which settings give these packed bytes? Trying ends at the first wrong byte, so a wrong setting costs one block or a little more */
static int vaz_search(VazFind *f, const uint8_t *raw, uint64_t nraw, const uint8_t *z, uint64_t nz, int window, VazSet *o) {
    static const uint8_t level[9] = {6, 9, 1, 5, 2, 3, 4, 7, 8}, strategy[5] = {0, 1, 4, 3, 2};
    if (f->last.level && vaz_pack(f->packer, raw, nraw, &f->last, NULL, z, nz)) { *o = f->last; return 1; }
    for (int w = 0; w < 2; w++) {                                     /* 15 is what nearly all use. libpng writes a smaller one into the header than it used */
        if (w && (window == 15 || nraw <= (1u << window) - VAZ_AHEAD)) break;      /* the window makes no difference to so few bytes */
        for (int s = 0; s < 5; s++) for (uint8_t mem = 8; mem <= 9; mem++) for (int l = 0; l < (strategy[s] == 2 || strategy[s] == 3 ? 1 : 9); l++) {
            const VazSet x = {level[l], mem, strategy[s], (uint8_t)(w ? window : 15)};
            if (vaz_pack(f->packer, raw, nraw, &x, NULL, z, nz)) { *o = f->last = x; return 1; }
        }
    }
    return 0;
}
/* a stream was found: bytes at .. at + packed - 1 of the file. z: the stream with its wrapper but without chunks; runs: the chunks of a PNG. Takes raw over */
static void vaz_found(VazFind *f, uint8_t wrap, uint64_t at, uint64_t packed, const uint8_t *z, uint64_t nz, WJBuf *raw, const WJBuf *runs) {
    const uint32_t front = wrap == VAZ_RAW ? 0 : 2, back = wrap == VAZ_RAW ? 0 : 4;
    VazSet x = {0, 0, 0, 0};
    WJBuf r = {0};
    int kind = 0, ok = packed >= VAZ_LEAST && nz > front + back && raw->n && raw->n / VAC_GROW_MOST < packed;
    if (ok && !f->packer) f->packer = vaz_packer();
    if (ok) {
        const int set = f->kind == VAX_P_DEFLATE && vaz_search(f, raw->p, raw->n, z + front, nz - front - back, front ? (z[0] >> 4) + 8 > 9 ? (z[0] >> 4) + 8 : 9 : 15, &x);
        kind = set ? VAX_P_DEFLATE : VAX_P_CHOICES;
        wjb_put(&r, &wrap, 1);
        if (set) { const uint8_t b[4] = {x.level, x.mem, x.strategy, x.window}; wjb_put(&r, b, 4); }
        if (front) wjb_put(&r, z, 2);
        if (runs) { vaz_put(&r, runs->n); wjb_put(&r, runs->p, runs->n); }
        if (!set) ok = vaz_choose(f->packer, z + front, nz - front - back, raw->p, raw->n, &r);
    }
    if (ok) {
        char why[64];                                                 /* the whole way back, as it will be when the archive is read */
        uint8_t *t = (uint8_t *)box_xmalloc((size_t)packed);
        ok = !vaz_make(f->packer, raw->p, raw->n, kind, r.p, r.n, 1, t, packed, why, sizeof why) && !memcmp(t, f->p + at, (size_t)packed);
        free(t);
    }
    if (!ok) { f->waste -= raw->n < f->waste ? raw->n : f->waste; free(raw->p); free(r.p); memset(raw, 0, sizeof *raw); return; }
    if (f->ns == f->cap) {
        const uint64_t cap = f->cap ? 2 * f->cap : 16;
        VazStream *q = (VazStream *)box_xmalloc((size_t)cap * sizeof *q);
        if (f->ns) memcpy(q, f->s, (size_t)f->ns * sizeof *q);
        free(f->s);
        f->s = q; f->cap = cap;
    }
    f->left -= raw->n;
    f->s[f->ns++] = (VazStream){at, packed, raw->p, raw->n, kind, r.p, r.n};
    memset(raw, 0, sizeof *raw);
}
/* a raw stream or one of zlib at `at` -> where to look on, 0: there is none */
static uint64_t vaz_one(VazFind *f, uint8_t wrap, uint64_t at) {
    WJBuf raw = {0};
    uint64_t used = 0;
    if (at >= f->n) return 0;
    if (!vaz_unpack(f, f->p + at, f->n - at, wrap == VAZ_RAW ? -15 : 15, &raw, &used)) {
        const uint64_t lost = raw.n + used + 1024;
        f->waste -= lost < f->waste ? lost : f->waste;
        free(raw.p);
        return 0;
    }
    vaz_found(f, wrap, at, used, f->p + at, used, &raw, NULL);
    return at + used;                                                 /* also when it stays packed: there is nothing to find in packed bytes */
}
static int vaz_zlib_head(const uint8_t *p) { return (p[0] & 15) == 8 && p[0] >> 4 <= 7 && !(((uint32_t)p[0] << 8 | p[1]) % 31) && !(p[1] & 32); }

static uint64_t vaz_zip(VazFind *f, uint64_t at) {
    const uint8_t *p = f->p + at;
    if (f->n - at < 30 || memcmp(p, "PK\3\4", 4) || p[6] & 1 || p[8] != 8 || p[9]) return 0;      /* encrypted, or another method */
    return vaz_one(f, VAZ_RAW, at + 30 + (p[26] | (uint32_t)p[27] << 8) + (p[28] | (uint32_t)p[29] << 8));
}
static uint64_t vaz_gz(VazFind *f, uint64_t at) {
    const uint8_t *const p = f->p, *z;
    if (f->n - at < 18 || p[at] != 0x1F || p[at + 1] != 0x8B || p[at + 2] != 8 || p[at + 3] & 0xE0) return 0;
    const uint8_t flags = p[at + 3];
    at += 10;
    if (flags & 4) { if (f->n - at < 2) return 0; at += 2 + (uint64_t)(p[at] | (uint32_t)p[at + 1] << 8); }
    for (int k = 8; k <= 16; k *= 2) {                                /* the name, the comment */
        if (!(flags & k)) continue;
        if (at >= f->n || !(z = (const uint8_t *)memchr(p + at, 0, (size_t)(f->n - at)))) return 0;
        at = (uint64_t)(z - p) + 1;
    }
    return vaz_one(f, VAZ_RAW, at + (flags & 2));
}
static uint64_t vaz_pdf(VazFind *f, uint64_t at) {
    if (f->n - at < 10 || memcmp(f->p + at, "stream", 6)) return 0;
    at += 6;
    if (f->p[at] == '\r') at++;
    return f->p[at] == '\n' && vaz_zlib_head(f->p + at + 1) ? vaz_one(f, VAZ_ZLIB, at + 1) : 0;
}
static uint64_t vaz_png(VazFind *f, uint64_t at) {
    static const uint8_t sign[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    const uint8_t *const p = f->p;
    if (f->n - at < 8 || memcmp(p + at, sign, 8)) return 0;
    uint64_t q = at + 8, first = 0, many = 0, size = 0, used = 0;
    WJBuf z = {0}, runs = {0}, raw = {0};
    while (f->n - q >= 12) {
        const uint64_t len = vaz_get32(p + q);
        if (len > VAZ_CHUNK_MOST || len > f->n - q - 12) break;
        if (!memcmp(p + q + 4, "IDAT", 4)) {
            if (vaz_get32(p + q + 8 + len) != crc32_of(p + q + 4, len + 4)) { first = 0; break; }      /* it could not be made again */
            if (!first) first = q;
            if (many && len != size) { vaz_put(&runs, many); vaz_put(&runs, size); many = 0; }
            many++; size = len;
            if (len) wjb_put(&z, p + q + 8, len);
        } else if (first) break;                                      /* they follow each other */
        q += len + 12;
    }
    uint64_t next = 0;
    if (first && z.n > 6 && vaz_zlib_head(z.p)) {
        vaz_put(&runs, many); vaz_put(&runs, size);
        if (vaz_unpack(f, z.p, z.n, 15, &raw, &used) && used == z.n) { vaz_found(f, VAZ_IDAT, first, q - first, z.p, z.n, &raw, &runs); next = q; }
        else { const uint64_t lost = raw.n + z.n; f->waste -= lost < f->waste ? lost : f->waste; }
    }
    free(z.p); free(runs.p); free(raw.p);
    return next;
}

void vaz_free(VazStream *s, uint64_t n) {
    if (!s) return;
    for (uint64_t k = 0; k < n; k++) { free(s[k].raw); free(s[k].recipe); }
    free(s);
}
int vaz_open(const uint8_t *p, uint64_t n, uint64_t most, int kind, VazStream **out, uint64_t *count, char *err, size_t errlen) {
    VU_ERR;
    if (out) *out = NULL;
    if (count) *count = 0;
    if (!out || !count || (n && !p)) return vu_fail(err, errlen, VU_E_ARG, "no bytes, or no place for the streams");
    if (kind != VAX_P_DEFLATE && kind != VAX_P_CHOICES) return vu_fail(err, errlen, VU_E_ARG, "streams are opened with settings or with choices, not with %d", kind);
    if (n < VAZ_LEAST) return VU_OK;
    VazFind f;
    memset(&f, 0, sizeof f);
    f.p = p; f.n = n; f.left = most; f.kind = kind;
    f.waste = n < 1ull << 50 ? 16 * n + (256ull << 20) : UINT64_MAX;
    for (uint64_t at = 0; at < n && f.waste && f.left;) {             /* the marks may stand anywhere: a PNG in a docx, a zip behind a program */
        uint64_t next = 0;
        switch (p[at]) {
        case 'P': next = vaz_zip(&f, at); break;
        case 0x1F: next = vaz_gz(&f, at); break;
        case 's': next = vaz_pdf(&f, at); break;
        case 0x89: next = vaz_png(&f, at); break;
        default: break;
        }
        at = next > at ? next : at + 1;
    }
    vaz_packer_free(f.packer);
    *out = f.s; *count = f.ns;
    return VU_OK;
}
#endif
